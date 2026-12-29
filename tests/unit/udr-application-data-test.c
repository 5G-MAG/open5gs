/*
 * 5G-MAG Reference Tools
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * The IPTV configurations and the subscriptions to the application data of the Nudr_DataRepository service (TS 29.519 V19.9.0 clauses 6.2.11
 * to 6.2.14), with a database in memory
 */
#include "sbi-path.h"
#include "udr-sm.h"

#include "bounded.h"
#include "sbi-peer.h"
#include "udr-database.h"

#define CONFIG \
    "logger:\n" \
    "  level: fatal\n" \
    "global:\n" \
    "  max:\n" \
    "    ue: 64\n" \
    "udr:\n" \
    "  sbi:\n" \
    "    server:\n" \
    "      - address: 127.0.0.20\n" \
    "        port: 7777\n" \
    "    client:\n" \
    "      nrf:\n" \
    "        - uri: http://127.0.0.10:7777\n"

#define ROOT "http://127.0.0.20:7777/"
#define CONFIGS "nudr-dr/v1/application-data/iptvConfigData"
#define SUBS "nudr-dr/v1/application-data/subs-to-notify"
#define UE_1 "\"supi\":\"imsi-001010000000001\""
#define UE_2 "\"supi\":\"imsi-001010000000002\""
#define GROUP "\"interGroupId\":\"00000001-001-01-0a\""
#define APP "\"afAppId\":\"tv\""
#define CONTROL(__key, __group, __status) \
    "\"" __key "\":{\"multicastV4Addr\":\"" __group "\",\"accStatus\":\"" __status "\"}"
#define NEWS CONTROL("news", "239.1.1.1", "FULLY_ALLOWED")
#define FILM CONTROL("film", "239.1.1.2", "NO_ALLOWED")
#define DATA(__who, __controls) "{" __who "," APP ",\"multiAccCtrls\":{" __controls "}}"
#define DATA_IN(__who, __dnn, __sst, __controls) \
    "{" __who "," APP ",\"dnn\":\"" __dnn "\",\"snssai\":{\"sst\":" __sst ",\"sd\":\"00000a\"},\"multiAccCtrls\":{" __controls "}}"

/* === The notifications === */

static struct {
    char uri[200];
    cJSON *body;
    ogs_sbi_client_cb_f answered;
    void *context;
} sent[8];
static int num_of_sent;

bool __wrap_ogs_sbi_send_request_to_client(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data);
bool __wrap_ogs_sbi_send_request_to_client(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data)
{
    const char *user_agent = ogs_sbi_header_get(request->http.headers, "User-Agent");

    ogs_assert(client && num_of_sent < (int)OGS_ARRAY_SIZE(sent));
    CHECK(!strcmp(request->h.method, "POST"));
    CHECK(user_agent && !strcmp(user_agent, "UDR"));
    snprintf(sent[num_of_sent].uri, sizeof(sent[0].uri), "%s", request->h.uri);
    sent[num_of_sent].body = cJSON_Parse(request->http.content);
    sent[num_of_sent].answered = client_cb;
    sent[num_of_sent].context = data;
    num_of_sent++;
    return true;
}

/* The consumers answer the notifications with \p status, or do not answer if it is 0 */
static void answer_notifications(int status)
{
    int i;

    for (i = 0; i < num_of_sent; i++) {
        ogs_sbi_response_t *response = NULL;

        if (status) {
            response = ogs_sbi_response_new();
            ogs_assert(response);
            response->status = status;
        }
        sent[i].answered(status ? OGS_OK : OGS_ERROR, response, sent[i].context);
        cJSON_Delete(sent[i].body);
    }
    num_of_sent = 0;
}

/* === IPTV configurations === */

static void check_error(int status, const char *cause)
{
    CHECK(answer.status == status);
    CHECK(is_text(answer.body, "cause", cause));
}

static void put(const char *id, const char *body, int status)
{
    char path[100];

    snprintf(path, sizeof(path), CONFIGS "/%s", id);
    request("PUT", path, body);
    CHECK(answer.status == status);
}

static void test_configuration(void)
{
    database_set("{}");
    put("a", DATA(UE_1, NEWS), 201);
    CHECK(!strcmp(answer.location, ROOT CONFIGS "/a"));
    CHECK(is_json(answer.body, "", DATA(UE_1, NEWS)));
    put("a", DATA(UE_1, FILM), 200);
    CHECK(!answer.location[0] && is_json(answer.body, "", DATA(UE_1, FILM)));

    /* a modification has access controls by their key: they are added, replaced or removed */
    request("PATCH", CONFIGS "/a", "{\"multiAccCtrls\":{" NEWS "},\"supi\":\"imsi-1\"}");
    CHECK(answer.status == 200 && is_json(answer.body, "", DATA(UE_1, FILM "," NEWS)));
    request("PATCH", CONFIGS "/a", "{\"multiAccCtrls\":{\"film\":null}}");
    CHECK(answer.status == 200 && is_json(answer.body, "", DATA(UE_1, NEWS)));
    request("PATCH", CONFIGS "/a", "{\"multiAccCtrls\":{\"news\":null}}");
    check_error(400, "INVALID_MSG_FORMAT");
    request("PATCH", CONFIGS "/b", "{\"multiAccCtrls\":{" NEWS "}}");
    check_error(404, "DATA_NOT_FOUND");

    request_with_query("GET", CONFIGS, "config-ids=a,b", NULL, NULL);
    CHECK(answer.status == 200 && cJSON_GetArraySize(answer.body) == 1);
    CHECK(is_text(answer.body, "0.resUri", ROOT CONFIGS "/a") && is_text(answer.body, "0.afAppId", "tv"));

    request("DELETE", CONFIGS "/a", NULL);
    CHECK(answer.status == 204);
    request("DELETE", CONFIGS "/a", NULL);
    check_error(404, "DATA_NOT_FOUND");
    request("POST", CONFIGS, DATA(UE_1, NEWS));
    CHECK(answer.status == 405);
    request("GET", CONFIGS "/a", NULL);
    CHECK(answer.status == 405);
    request("GET", "nudr-dr/v1/application-data/pfds", NULL);
    CHECK(answer.status == 404);
}

static bool put_the_same_nested_data(void)
{
    char *data = ogs_msprintf("{\"unknown\":%s,%s", nested(60), DATA(UE_1, NEWS) + 1);

    database_set("{}");
    put("a", data, 201);
    put("a", data, 200);
    return !failures;
}

static void test_configuration_not_valid(void)
{
    static const char *const bodies[] = {
        "[]",
        "{" APP ",\"multiAccCtrls\":{" NEWS "}}",
        "{" UE_1 "," GROUP "," APP ",\"multiAccCtrls\":{" NEWS "}}",
        "{\"supi\":\"\"," APP ",\"multiAccCtrls\":{" NEWS "}}",
        "{" UE_1 ",\"multiAccCtrls\":{" NEWS "}}",
        DATA(UE_1, ""),
        "{" UE_1 "," APP "}",
        DATA(UE_1, CONTROL("a", "192.0.2.1", "FULLY_ALLOWED")),
        DATA(UE_1, CONTROL("a", "239.1.1", "FULLY_ALLOWED")),
        DATA(UE_1, CONTROL("$a", "239.1.1.1", "FULLY_ALLOWED")),
        DATA(UE_1, "\"a\":{\"multicastV4Addr\":\"239.1.1.1\"}"),
        DATA(UE_1, "\"a\":{\"accStatus\":\"NO_ALLOWED\"}"),
        DATA(UE_1, "\"a\":{\"multicastV6Addr\":\"2001:db8::1\",\"accStatus\":\"NO_ALLOWED\"}"),
        DATA(UE_1, "\"a\":{\"multicastV4Addr\":\"239.1.1.1\",\"srcIpv6Addr\":\"2001:db8::1\",\"accStatus\":\"NO_ALLOWED\"}"),
        DATA(UE_1, "\"a\":{\"multicastV4Addr\":\"239.1.1.1\",\"srcIpv4Addr\":\"239.1.1.2\",\"accStatus\":\"NO_ALLOWED\"}"),
        "{" UE_1 "," APP ",\"dnn\":7,\"multiAccCtrls\":{" NEWS "}}",
        "{" UE_1 "," APP ",\"snssai\":{\"sst\":1,\"sd\":\"1\"},\"multiAccCtrls\":{" NEWS "}}",
    };
    int i;

    database_set("{}");
    for (i = 0; i < (int)OGS_ARRAY_SIZE(bodies); i++) {
        put("a", bodies[i], 400);
        if (answer.status != 400)
            fprintf(stderr, "    %s\n", bodies[i]);
    }
    /* both families in one access control, and a status of another release */
    put("a", DATA(UE_1, "\"a\":{\"multicastV4Addr\":\"232.1.1.1\",\"srcIpv4Addr\":\"192.0.2.1\",\"multicastV6Addr\":\"ff3e::1\","
                "\"srcIpv6Addr\":\"2001:db8::1\",\"accStatus\":\"OTHER\"}"), 201);
    database_down = true;
    put("a", DATA(UE_1, NEWS), 500);
    request_with_query("GET", CONFIGS, "config-ids=a", NULL, NULL);
    check_error(500, "SYSTEM_FAILURE");
    database_down = false;
}

/* The configurations that a query gives, by the last character of their URI */
static void check_found(const char *query, const char *expected)
{
    char found[10] = "";
    int i;

    request_with_query("GET", CONFIGS, query, NULL, NULL);
    CHECK(answer.status == 200);
    for (i = 0; i < cJSON_GetArraySize(answer.body) && i < 9; i++) {
        const char *uri = at(cJSON_GetArrayItem(answer.body, i), "resUri")->valuestring;

        found[i] = uri[strlen(uri) - 1];
        found[i + 1] = 0;
    }
    CHECK(!strcmp(found, expected));
    if (strcmp(found, expected))
        fprintf(stderr, "    %s: %s instead of %s\n", query, found, expected);
}

static void test_query(void)
{
    database_set("{}");
    put("a", DATA_IN(UE_1, "iptv", "1", NEWS), 201);
    put("b", DATA_IN(UE_2, "iptv", "2", NEWS), 201);
    put("c", DATA_IN(GROUP, "internet", "1", NEWS), 201);
    put("d", DATA(UE_1, NEWS), 201);

    check_found("supis=imsi-001010000000001", "ad");
    check_found("supis=imsi-001010000000001,imsi-001010000000002", "abd");
    check_found("inter-group-ids=00000001-001-01-0a", "c");
    check_found("dnns=IPTV,other", "ab");
    check_found("snssais=[{\"sst\":1,\"sd\":\"00000A\"}]", "ac");
    check_found("snssais=[{\"sst\":1}]", "");
    check_found("config-ids=b,d", "bd");
    check_found("supis=imsi-9", "");

    request("GET", CONFIGS, NULL);
    check_error(400, "MANDATORY_QUERY_PARAM_MISSING");
    request_with_query("GET", CONFIGS, "snssais=1", NULL, NULL);
    CHECK(answer.status == 400);
}

/* === Subscriptions === */

/* The path of the last subscription */
static char subscription[200];

static void subscribe(const char *body)
{
    request("POST", SUBS, body);
    CHECK(answer.status == 201 && !strncmp(answer.location, ROOT SUBS "/", strlen(ROOT SUBS "/")));
    snprintf(subscription, sizeof(subscription), "%s", answer.location + strlen(ROOT));
}

#define FILTER(__more) "\"dataFilters\":[{\"dataInd\":\"PFD\"},{\"dataInd\":\"IPTV\"" __more "}]"
#define URI "\"notificationUri\":\"http://127.0.0.13:7777/notify\""

static void test_subscription(void)
{
    static const char *const bodies[] = {
        "{}", "{\"notificationUri\":\"/notify\"}", "{" URI ",\"dataFilters\":[]}", "{" URI ",\"dataFilters\":[{}]}",
        "{" URI "," FILTER(",\"supis\":[]") "}", "{" URI ",\"expiry\":7}"
    };
    int i;

    database_set("{}");
    for (i = 0; i < (int)OGS_ARRAY_SIZE(bodies); i++) {
        request("POST", SUBS, bodies[i]);
        check_error(400, "INVALID_MSG_FORMAT");
    }
    subscribe("{" URI ",\"supportedFeatures\":\"0\",\"notifId\":\"n\"," FILTER("") "}");
    CHECK(is_json(answer.body, "", "{" URI ",\"supportedFeatures\":\"0\"," FILTER("") "}"));
    request("GET", subscription, NULL);
    CHECK(answer.status == 200 && is_json(answer.body, "", "{" URI ",\"supportedFeatures\":\"0\"," FILTER("") "}"));
    request("PUT", subscription, "{" URI "," FILTER(",\"supis\":[\"imsi-1\",\"imsi-2\"]") "}");
    CHECK(answer.status == 200 && is_text(answer.body, "dataFilters.1.supis.0", "imsi-1"));

    request("GET", SUBS, NULL);
    CHECK(answer.status == 200 && cJSON_GetArraySize(answer.body) == 1);
    request_with_query("GET", SUBS, "data-filter={\"dataInd\":\"IPTV\",\"supis\":[\"imsi-2\"]}", NULL, NULL);
    CHECK(answer.status == 200 && cJSON_GetArraySize(answer.body) == 1);
    request_with_query("GET", SUBS, "data-filter={\"dataInd\":\"PFD\",\"supis\":[\"imsi-2\"]}", NULL, NULL);
    CHECK(answer.status == 200 && cJSON_GetArraySize(answer.body) == 0);
    request_with_query("GET", SUBS, "data-filter=1", NULL, NULL);
    check_error(400, "OPTIONAL_QUERY_PARAM_INCORRECT");

    request("DELETE", subscription, NULL);
    CHECK(answer.status == 204);
    request("DELETE", subscription, NULL);
    check_error(404, "SUBSCRIPTION_NOT_FOUND");
    request("PATCH", subscription, "{}");
    CHECK(answer.status == 405);
}

static void test_notification(void)
{
    database_set("{}");
    subscribe("{" URI "," FILTER(",\"supis\":[\"imsi-001010000000001\"]") "}");
    put("a", DATA(UE_1, NEWS), 201);
    CHECK(num_of_sent == 1 && !strcmp(sent[0].uri, "http://127.0.0.13:7777/notify"));
    CHECK(is_json(sent[0].body, "", "[{\"resUri\":\"" ROOT CONFIGS "/a\",\"iptvConfigData\":" DATA(UE_1, NEWS) "}]"));
    answer_notifications(204);
    /* nothing changes */
    put("a", DATA(UE_1, NEWS), 200);
    /* another UE */
    put("b", DATA(UE_2, NEWS), 201);
    CHECK(num_of_sent == 0);

    request("PATCH", CONFIGS "/a", "{\"multiAccCtrls\":{" FILM "}}");
    CHECK(num_of_sent == 1 && is_json(sent[0].body, "0.iptvConfigData", DATA(UE_1, NEWS "," FILM)));
    answer_notifications(0);
    /* it matched the filter before the change, and not after it */
    put("a", DATA(UE_2, NEWS), 200);
    CHECK(num_of_sent == 1 && is_json(sent[0].body, "0.iptvConfigData", DATA(UE_2, NEWS)));
    answer_notifications(500);
    put("a", DATA(UE_1, NEWS), 200);
    answer_notifications(204);
    request("DELETE", CONFIGS "/a", NULL);
    CHECK(answer.status == 204);
    CHECK(num_of_sent == 1 && is_json(sent[0].body, "", "[{\"resUri\":\"" ROOT CONFIGS "/a\"}]"));

    /* a consumer that does not know the subscription */
    answer_notifications(404);
    request("GET", subscription, NULL);
    CHECK(answer.status == 404);
}

static void test_notification_filters(void)
{
    database_set("{}");
    subscribe("{" URI "}");
    subscribe("{" URI "," FILTER(",\"dnns\":[\"iptv\"],\"snssais\":[{\"sst\":1,\"sd\":\"00000a\"}]") "}");
    subscribe("{" URI "," FILTER(",\"internalGroupIds\":[\"00000001-001-01-0A\"],\"appIds\":[\"tv\"]") "}");
    subscribe("{" URI ",\"dataFilters\":[{\"dataInd\":\"PFD\"}]}");
    subscribe("{" URI ",\"expiry\":\"2020-01-01T00:00:00Z\"}");
    CHECK(cJSON_GetArraySize(at(database, "application_data_subscriptions")) == 5);
    request("GET", subscription, NULL);
    CHECK(answer.status == 404);
    /* the feature number 78, that the consumer supports */
    subscribe("{" URI ",\"notifId\":\"n\",\"supportedFeatures\":\"200000000000000000FF\",\"expiry\":\"2999-01-01T00:00:00Z\"}");
    CHECK(is_text(answer.body, "supportedFeatures", "20000000000000000000"));

    put("a", DATA_IN(GROUP, "iptv", "1", NEWS), 201);
    CHECK(num_of_sent == 4 && !at(sent[0].body, "0.notifId") && is_text(sent[3].body, "0.notifId", "n"));
    answer_notifications(204);
    put("b", DATA_IN(GROUP, "iptv", "2", NEWS), 201);
    CHECK(num_of_sent == 3);
    answer_notifications(204);
    put("c", DATA(UE_1, NEWS), 201);
    CHECK(num_of_sent == 2);
    answer_notifications(204);
}

int main(void)
{
    if (configure("udr", CONFIG) != OGS_OK) {
        fprintf(stderr, "cannot read the configuration\n");
        return 1;
    }
    ogs_sbi_context_init(OpenAPI_nf_type_UDR);
    udr_context_init();
    ogs_assert(ogs_sbi_context_parse_config("udr", "nrf", "scp") == OGS_OK);
    peer_init("127.0.0.20", (ogs_fsm_handler_t)udr_state_operational);

    test_configuration();
    CHECK(is_bounded(put_the_same_nested_data));
    test_configuration_not_valid();
    test_query();
    test_subscription();
    test_notification();
    test_notification_filters();

    printf("udr-application-data: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
