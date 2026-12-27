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


/* The MBS data of the UDM (TS 29.503): the Nudm_ParameterProvision service, and the notification of the changes to the subscribers */
#include "sbi-path.h"
#include "udm-sm.h"
#include "mbs-data.h"

#include "sbi-peer.h"

#define CONFIG \
    "logger:\n" \
    "  level: fatal\n" \
    "global:\n" \
    "  max:\n" \
    "    ue: 64\n" \
    "udm:\n" \
    "  mbs_group:\n" \
    "    plmn_id:\n" \
    "      mcc: 001\n" \
    "      mnc: 01\n" \
    "    group_service_id: 10\n" \
    "  sbi:\n" \
    "    server:\n" \
    "      - address: 127.0.0.12\n" \
    "        port: 7777\n" \
    "    client:\n" \
    "      nrf:\n" \
    "        - uri: http://127.0.0.10:7777\n"

#define SUPI "imsi-001010000000001"
#define GPSI "msisdn-34600000001"
#define GROUP "extgroupid-a@example.com"
#define PP "nudm-pp/v1/"
#define NUDM_SDM "nudm-sdm/v2/"
#define MEMBERSHIP PP "mbs-group-membership/" GROUP
#define UDR "/nudr-dr/v1/subscription-data/"
#define TMGI(__id) "{\"tmgi\":{\"mbsServiceId\":\"" __id "\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}"
#define AUTHORIZATION "{\"5mbsAuthorizationInfo\":{\"5mbsSessionIds\":[" TMGI("000001") "]}}"
#define PROBLEM(__cause) "{\"status\":400,\"cause\":\"" __cause "\",\"detail\":\"from the UDR\"}"

/* === The subscribers: their HTTP client is not used === */

static struct {
    char uri[256];
    cJSON *body;
    ogs_sbi_client_cb_f cb;
    void *data;
} notified[8];
static int num_of_notified;

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f cb, ogs_sbi_request_t *request, void *data);
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f cb, ogs_sbi_request_t *request, void *data)
{
    int n = num_of_notified++;

    ogs_assert(n < (int)OGS_ARRAY_SIZE(notified));
    snprintf(notified[n].uri, sizeof(notified[n].uri), "%s", request->h.uri);
    notified[n].body = cJSON_Parse(request->http.content);
    notified[n].cb = cb;
    notified[n].data = data;
    return true;
}

/* The answer of the subscriber to the first notification; 0 if there is none */
static void answer_notified(int status, const char *location)
{
    ogs_sbi_response_t *response = status ? ogs_sbi_response_new() : NULL;
    ogs_sbi_client_cb_f cb = notified[0].cb;
    void *data = notified[0].data;

    ogs_assert(num_of_notified);
    if (response) {
        response->status = status;
        if (location)
            ogs_sbi_header_set(response->http.headers, "Location", location);
    }
    cJSON_Delete(notified[0].body);
    num_of_notified--;
    memmove(&notified[0], &notified[1], num_of_notified * sizeof(notified[0]));
    notified[num_of_notified].body = NULL;
    cb(status ? OGS_OK : OGS_ERROR, response, data);
}

/* === Requests === */

static bool asks(const char *method, const char *path)
{
    const char *uri = num_of_asked ? strstr(asked[0].uri, UDR) : NULL;
    char *decoded = uri ? ogs_sbi_url_decode(uri + strlen(UDR)) : NULL;
    bool same = decoded && !strcmp(asked[0].method, method) && !strcmp(decoded, path);

    if (!same)
        fprintf(stderr, "asked %s %s\n", num_of_asked ? asked[0].method : "nothing", decoded ? decoded : "");
    if (decoded)
        ogs_free(decoded);
    return same;
}

static void check_error(int status, const char *cause)
{
    CHECK(answer.status == status);
    CHECK(is_text(answer.body, "cause", cause));
}

static void test_provision_a_ue(void)
{
    request("PATCH", PP GPSI "/pp-data", AUTHORIZATION);
    CHECK(answer.status == 0 && num_of_asked == 1 && asks("PATCH", GPSI "/pp-data"));
    CHECK(is_json(asked[0].body, "", "[{\"op\":\"add\",\"path\":\"/5mbsAuthorizationInfo\",\"value\":{\"5mbsSessionIds\":["
            TMGI("000001") "]}}]"));
    answer_asked(204, NULL, NULL);
    CHECK(answer.status == 204 && !answer.body && num_of_asked == 0);

    request("PATCH", PP SUPI "/pp-data", "{\"5mbsAuthorizationInfo\":null,\"mbsAssistanceInfo\":{\"mbsSessionId\":" TMGI("000002") "}}");
    CHECK(asks("PATCH", SUPI "/pp-data") && cJSON_GetArraySize(asked[0].body) == 2);
    CHECK(is_text(asked[0].body, "0.op", "add") && cJSON_IsNull(at(asked[0].body, "0.value")));
    answer_asked(404, NULL, PROBLEM("USER_NOT_FOUND"));
    check_error(404, "USER_NOT_FOUND");

    request("PATCH", PP GROUP "/pp-data", AUTHORIZATION);
    CHECK(asks("PATCH", GROUP "/pp-data"));
    answer_asked(400, NULL, PROBLEM("X"));
    check_error(400, "INVALID_MSG_FORMAT");
    CHECK(is_text(answer.body, "detail", "from the UDR"));

    request("GET", PP GPSI "/pp-data", NULL);
    CHECK(asks("GET", GPSI "/pp-data") && !asked[0].body);
    answer_asked(200, NULL, AUTHORIZATION);
    CHECK(answer.status == 200 && is_json(answer.body, "", AUTHORIZATION));
}

/* What the UDM does not provision is not accepted in silence */
static void test_other_parameters(void)
{
    #define MIXED "{\"communicationCharacteristics\":{},\"5mbsAuthorizationInfo\":null}"
    request("PATCH", PP GPSI "/pp-data", MIXED);
    check_error(403, "MODIFICATION_NOT_ALLOWED");
    request_with_query("PATCH", PP GPSI "/pp-data", "supported-features=1", "application/merge-patch+json",
            "{\"communicationCharacteristics\":{}}");
    check_error(403, "MODIFICATION_NOT_ALLOWED");
    CHECK(num_of_asked == 0);
    request_with_query("PATCH", PP GPSI "/pp-data", "supported-features=1", "application/merge-patch+json", MIXED);
    CHECK(num_of_asked == 1 && cJSON_GetArraySize(asked[0].body) == 1);
    answer_asked(204, NULL, NULL);
    CHECK(answer.status == 200 && cJSON_GetArraySize(at(answer.body, "report")) == 1);
    CHECK(is_text(answer.body, "report.0.path", "/communicationCharacteristics"));

    request("PATCH", PP GPSI "/pp-data", "{}");
    check_error(400, "INVALID_MSG_FORMAT");
    request("PATCH", PP GPSI "/pp-data", "[]");
    check_error(400, "INVALID_MSG_FORMAT");
    request("DELETE", PP GPSI "/pp-data", NULL);
    CHECK(answer.status == 405);
    request("PUT", PP "5g-vn-groups/" GROUP, "{}");
    check_error(404, "RESOURCE_URI_STRUCTURE_NOT_FOUND");
}

static void test_who_provisions(void)
{
    const char *query = "af-instance-id=af1";
    #define ALLOWED "{\"allowedMtcProviders\":{\"ALL\":[{\"afId\":\"af0\"},{\"afId\":\"af1\",\"mtcProviderInformation\":\"m\"}]}}"

    request_with_query("PATCH", PP GPSI "/pp-data", query, "application/merge-patch+json", AUTHORIZATION);
    CHECK(asks("GET", GPSI "/pp-profile-data") && !asked[0].body);
    answer_asked(200, NULL, ALLOWED);
    CHECK(answer.status == 0 && asks("PATCH", GPSI "/pp-data"));
    answer_asked(204, NULL, NULL);
    CHECK(answer.status == 204);

    request_with_query("PATCH", PP GPSI "/pp-data", query, "application/merge-patch+json", AUTHORIZATION);
    answer_asked(200, NULL, "{\"allowedMtcProviders\":{\"TRACE\":[{\"afId\":\"af1\"}],\"ALL\":[{\"afId\":\"af2\"}]}}");
    check_error(403, "AF_NOT_ALLOWED");
    CHECK(num_of_asked == 0);
    request_with_query("GET", PP GPSI "/pp-data", "mtc-provider-information=n", NULL, NULL);
    answer_asked(200, NULL, ALLOWED);
    check_error(403, "MTC_PROVIDER_NOT_ALLOWED");
    request_with_query("GET", PP GPSI "/pp-data", query, NULL, NULL);
    answer_asked(200, NULL, "{}");
    CHECK(asks("GET", GPSI "/pp-data"));
    answer_asked(200, NULL, "{}");
    CHECK(answer.status == 200);
    request_with_query("GET", PP GPSI "/pp-data", query, NULL, NULL);
    answer_asked(404, NULL, PROBLEM("USER_NOT_FOUND"));
    check_error(404, "USER_NOT_FOUND");

    request_with_query("PATCH", PP GROUP "/pp-data", query, "application/merge-patch+json", AUTHORIZATION);
    CHECK(asks("GET", "group-data/mbs-group-membership/pp-profile-data") && !strcmp(asked[0].query, "ext-group-ids=" GROUP "&"));
    answer_asked(200, NULL, "{\"allowedMbsInfos\":{\"" GROUP "\":[{\"afId\":\"af1\"}],\"ALL\":[]}}");
    CHECK(asks("PATCH", GROUP "/pp-data"));
    answer_asked(204, NULL, NULL);
    CHECK(answer.status == 204);
}

#define GROUP_PATH "group-data/mbs-group-membership/" GROUP

static void test_groups(void)
{
    char first[64] = "";

    request("PUT", MEMBERSHIP, "{\"multicastGroupMemb\":[\"" GPSI "\"]}");
    CHECK(asks("PUT", GROUP_PATH) && is_json(asked[0].body, "multicastGroupMemb", "[\"" GPSI "\"]"));
    CHECK(at(asked[0].body, "internalGroupIdentifier"));
    if (at(asked[0].body, "internalGroupIdentifier"))
        snprintf(first, sizeof(first), "%s", at(asked[0].body, "internalGroupIdentifier")->valuestring);
    CHECK(!strncmp(first, "0000000a-001-01-", 16) && strlen(first) == 36);
    answer_asked(201, NULL, "{\"multicastGroupMemb\":[\"" GPSI "\"]}");
    CHECK(answer.status == 201 && !answer.body);

    request("PUT", MEMBERSHIP, "{\"multicastGroupMemb\":[\"" GPSI "\"],\"afInstanceId\":\"af1\"}");
    CHECK(asks("GET", "group-data/mbs-group-membership/pp-profile-data"));
    answer_asked(200, NULL, "{}");
    CHECK(asks("PUT", GROUP_PATH) && !is_text(asked[0].body, "internalGroupIdentifier", first));
    CHECK(is_text(asked[0].body, "afInstanceId", "af1"));
    answer_asked(403, NULL, PROBLEM("X"));
    check_error(403, "CREATION_NOT_ALLOWED");
    request("PUT", MEMBERSHIP, "{\"multicastGroupMemb\":[\"" GPSI "\"],\"afInstanceId\":\"af1\"}");
    answer_asked(200, NULL, "{\"allowedMbsInfos\":{\"ALL\":[{\"afId\":\"af2\"}]}}");
    check_error(403, "AF_NOT_ALLOWED");
    request("PUT", MEMBERSHIP, "{\"afInstanceId\":\"af1\"}");
    check_error(400, "INVALID_MSG_FORMAT");
    request("PUT", PP "mbs-group-membership/a@example.com", "{\"multicastGroupMemb\":[\"" GPSI "\"]}");
    check_error(404, "GROUP_IDENTIFIER_NOT_FOUND");

    request("PATCH", MEMBERSHIP, "{\"multicastGroupMemb\":[\"msisdn-2\"]}");
    CHECK(asks("PATCH", GROUP_PATH));
    CHECK(is_json(asked[0].body, "", "[{\"op\":\"add\",\"path\":\"/multicastGroupMemb\",\"value\":[\"msisdn-2\"]}]"));
    answer_asked(204, NULL, NULL);
    CHECK(answer.status == 204);
    request("PATCH", MEMBERSHIP, "{\"multicastGroupMemb\":[\"msisdn-2\"],\"internalGroupIdentifier\":\"0000000a-001-01-0a\"}");
    check_error(403, "MODIFICATION_NOT_ALLOWED");

    request("GET", MEMBERSHIP, NULL);
    CHECK(asks("GET", GROUP_PATH));
    answer_asked(200, NULL, "{\"multicastGroupMemb\":[\"msisdn-2\"],\"internalGroupIdentifier\":\"0000000a-001-01-0a\"}");
    CHECK(answer.status == 200 && is_json(answer.body, "", "{\"multicastGroupMemb\":[\"msisdn-2\"]}"));

    request_with_query("DELETE", MEMBERSHIP, "af-id=af1", NULL, NULL);
    CHECK(asks("GET", "group-data/mbs-group-membership/pp-profile-data"));
    answer_asked(200, NULL, "{}");
    CHECK(asks("DELETE", GROUP_PATH));
    answer_asked(404, NULL, PROBLEM("GROUP_IDENTIFIER_NOT_FOUND"));
    check_error(404, "GROUP_IDENTIFIER_NOT_FOUND");
}

/* The translation of the identities of a UE and of a group (TS 29.503 V19.7.0 clauses 5.2.2.2.10 and 5.2.2.2.14) */
static void test_identities(void)
{
    request("GET", NUDM_SDM GPSI "/id-translation-result", NULL);
    CHECK(answer.status == 0 && asks("GET", GPSI "/identity-data"));
    answer_asked(200, NULL, "{\"supiList\":[\"" SUPI "\"]}");
    CHECK(answer.status == 200 && is_json(answer.body, "", "{\"supi\":\"" SUPI "\"}"));
    request("GET", NUDM_SDM SUPI "/id-translation-result", NULL);
    answer_asked(200, NULL, "{\"gpsiList\":[\"" GPSI "\",\"msisdn-2\"]}");
    CHECK(answer.status == 200 && is_json(answer.body, "", "{\"supi\":\"" SUPI "\",\"gpsi\":\"" GPSI "\"}"));
    request("GET", NUDM_SDM SUPI "/id-translation-result", NULL);
    answer_asked(200, NULL, "{}");
    check_error(404, "DATA_NOT_FOUND");
    request("GET", NUDM_SDM GPSI "/id-translation-result", NULL);
    answer_asked(404, NULL, PROBLEM("USER_NOT_FOUND"));
    check_error(404, "USER_NOT_FOUND");
    request_with_query("GET", NUDM_SDM GPSI "/id-translation-result", "af-id=af1", NULL, NULL);
    answer_asked(200, NULL, "{\"supiList\":[\"" SUPI "\"],\"allowedAfIds\":[\"af2\"]}");
    check_error(403, "AF_NOT_ALLOWED");
    request_with_query("GET", NUDM_SDM GPSI "/id-translation-result", "af-id=af2", NULL, NULL);
    answer_asked(200, NULL, "{\"supiList\":[\"" SUPI "\"],\"allowedAfIds\":[\"af2\"]}");
    CHECK(answer.status == 200);

    request_with_query("GET", NUDM_SDM "group-data/group-identifiers", "ext-group-id=" GROUP, NULL, NULL);
    CHECK(asks("GET", "group-data/group-identifiers") && !strcmp(asked[0].query, "ext-group-id=" GROUP "&"));
    answer_asked(200, NULL, "{\"intGroupId\":\"0000000a-001-01-0a\",\"allowedAfIds\":[\"af2\"]}");
    CHECK(answer.status == 200 && is_json(answer.body, "", "{\"intGroupId\":\"0000000a-001-01-0a\"}"));
    request_with_query("GET", NUDM_SDM "group-data/group-identifiers", "int-group-id=0000000a-001-01-0a&ue-id-ind=true", NULL, NULL);
    CHECK(strstr(asked[0].query, "int-group-id=0000000a-001-01-0a&") && strstr(asked[0].query, "ue-id-ind=true&"));
    answer_asked(404, NULL, PROBLEM("GROUP_IDENTIFIER_NOT_FOUND"));
    check_error(404, "GROUP_IDENTIFIER_NOT_FOUND");
    request("GET", NUDM_SDM "group-data/group-identifiers", NULL);
    check_error(400, "MANDATORY_QUERY_PARAM_MISSING");
    request("DELETE", NUDM_SDM GPSI "/id-translation-result", NULL);
    CHECK(answer.status == 405 && num_of_asked == 0);

    peer_unreachable = true;
    request("GET", NUDM_SDM GPSI "/id-translation-result", NULL);
    CHECK(answer.status == 504);
    peer_unreachable = false;
}

static void test_no_udr(void)
{
    peer_unreachable = true;
    request("GET", PP GPSI "/pp-data", NULL);
    CHECK(answer.status == 504);
    peer_unreachable = false;

    set_wait_time(1);
    request("GET", PP GPSI "/pp-data", NULL);
    CHECK(num_of_asked == 1 && answer.status == 0);
    expire_timers();
    take_events();
    CHECK(answer.status == 504);
    /* the answer that comes late is not for any request */
    answer.status = 0;
    answer_asked(200, NULL, "{}");
    CHECK(answer.status == 0);

    /* the answer comes when the time has ended and before the UDM knows it */
    request_with_query("GET", PP GPSI "/pp-data", "af-instance-id=af1", NULL, NULL);
    expire_timers();
    set_wait_time(0);
    answer_asked(200, NULL, "{}");
    take_events();
    CHECK(num_of_asked == 1 && answer.status == 0);
    answer_asked(200, NULL, "{}");
    CHECK(answer.status == 200);
}

/* === Subscriptions === */

#define SDM "nudm-sdm/v2/" SUPI
#define DATA(__sessions) "{\"mbsAllowed\":true,\"mbsSessionIdList\":[" __sessions "]}"

static void subscribe(const char *callback, const char *resource, char *id, size_t size)
{
    char body[512];

    snprintf(body, sizeof(body), "{\"nfInstanceId\":\"a\",\"callbackReference\":\"%s\",\"monitoredResourceUris\":[\"%s\"]}",
            callback, resource);
    request("POST", SDM "/sdm-subscriptions", body);
    CHECK(answer.status == 201 && strrchr(answer.location, '/'));
    snprintf(id, size, "%s", strrchr(answer.location, '/') ? strrchr(answer.location, '/') + 1 : "");
}

/* A provisioning that the UDR accepts; what the UDM asks then is left for the test */
static void provision(void)
{
    request("PATCH", PP GPSI "/pp-data", AUTHORIZATION);
    answer_asked_number(num_of_asked - 1, 204, NULL, NULL);
    CHECK(answer.status == 204);
}

static void test_notification(void)
{
    char id[64], other[64], path[256];

    request("GET", SDM "/5mbs-data", NULL);
    CHECK(asks("GET", SUPI "/5mbs-data"));
    answer_asked(200, NULL, "{\"mbsAllowed\":true}");
    CHECK(answer.status == 200 && is_json(answer.body, "", "{\"mbsAllowed\":true}"));
    subscribe("http://127.0.0.4:7777/cb/1", "/" SUPI "/5mbs-data", id, sizeof(id));
    subscribe("http://127.0.0.4:7777/cb/2", "/" SUPI "/sm-data", other, sizeof(other));
    CHECK(num_of_asked == 0);

    provision();
    CHECK(num_of_asked == 1 && asks("GET", SUPI "/5mbs-data"));
    answer_asked(200, NULL, DATA(TMGI("000001")));
    CHECK(num_of_notified == 1 && !strcmp(notified[0].uri, "http://127.0.0.4:7777/cb/1"));
    CHECK(is_text(notified[0].body, "subscriptionId", id));
    CHECK(is_json(notified[0].body, "notifyItems", "[{\"resourceId\":\"/" SUPI "/5mbs-data\",\"changes\":[{\"op\":\"ADD\","
            "\"path\":\"/mbsSessionIdList\",\"newValue\":[" TMGI("000001") "]}]}]"));
    answer_notified(204, NULL);

    /* no change, no notification */
    provision();
    answer_asked(200, NULL, DATA(TMGI("000001")));
    CHECK(num_of_notified == 0);

    /* a change while the data is read: it is read again */
    provision();
    provision();
    CHECK(num_of_asked == 1);
    answer_asked(200, NULL, DATA(TMGI("000001") "," TMGI("000002")));
    CHECK(num_of_notified == 1 && num_of_asked == 1);
    CHECK(is_json(notified[0].body, "notifyItems.0.changes", "[{\"op\":\"REPLACE\",\"path\":\"/mbsSessionIdList\",\"origValue\":["
            TMGI("000001") "],\"newValue\":[" TMGI("000001") "," TMGI("000002") "]}]"));
    answer_notified(204, NULL);
    answer_asked(200, NULL, "{\"mbsAllowed\":true,\"ueMbsAssistanceInfo\":[" TMGI("000002") "]}");
    CHECK(num_of_notified == 1 && cJSON_GetArraySize(at(notified[0].body, "notifyItems.0.changes")) == 2);
    CHECK(is_text(notified[0].body, "notifyItems.0.changes.0.op", "REMOVE") &&
            is_json(notified[0].body, "notifyItems.0.changes.0.origValue", "[" TMGI("000001") "," TMGI("000002") "]"));
    CHECK(is_text(notified[0].body, "notifyItems.0.changes.1.path", "/ueMbsAssistanceInfo"));

    /* the subscriber did not get it: the next one has everything */
    answer_notified(0, NULL);
    provision();
    answer_asked(200, NULL, DATA(TMGI("000003")));
    CHECK(is_json(notified[0].body, "notifyItems.0.changes", "[{\"op\":\"REPLACE\",\"path\":\"\",\"newValue\":" DATA(TMGI("000003")) "}]"));
    answer_notified(307, "http://127.0.0.5:7777/cb/9");
    CHECK(num_of_notified == 1 && !strcmp(notified[0].uri, "http://127.0.0.5:7777/cb/9"));
    CHECK(is_json(notified[0].body, "notifyItems.0.changes.0.newValue", DATA(TMGI("000003"))));
    answer_notified(204, NULL);

    /* what another consumer reads is known too */
    request("GET", SDM "/5mbs-data", NULL);
    answer_asked(200, NULL, "{\"mbsAllowed\":false}");
    CHECK(num_of_notified == 1 && is_text(notified[0].body, "notifyItems.0.changes.0.path", "/mbsAllowed"));

    /* the subscriber does not have the UE any more */
    answer_notified(404, NULL);
    snprintf(path, sizeof(path), SDM "/sdm-subscriptions/%s", id);
    request("DELETE", path, NULL);
    CHECK(answer.status == 404);
    provision();
    CHECK(num_of_asked == 0 && num_of_notified == 0);
}

/* A consumer that subscribes without reading first */
static void test_subscription_without_data(void)
{
    char id[64], path[256];

    udm_ue_remove_all();
    subscribe("http://127.0.0.4:7777/cb/3", "http://127.0.0.12:7777/nudm-sdm/v2/" SUPI "/5mbs-data", id, sizeof(id));
    CHECK(num_of_asked == 1 && asks("GET", SUPI "/5mbs-data"));
    answer_asked(200, NULL, "{\"mbsAllowed\":true}");
    CHECK(num_of_notified == 0);
    provision();
    answer_asked(200, NULL, "{\"mbsAllowed\":false}");
    CHECK(num_of_notified == 1 && is_text(notified[0].body, "notifyItems.0.resourceId",
            "http://127.0.0.12:7777/nudm-sdm/v2/" SUPI "/5mbs-data"));
    CHECK(is_json(notified[0].body, "notifyItems.0.changes", "[{\"op\":\"REPLACE\",\"path\":\"/mbsAllowed\",\"origValue\":true,"
            "\"newValue\":false}]"));
    snprintf(path, sizeof(path), SDM "/sdm-subscriptions/%s", id);
    request("DELETE", path, NULL);
    CHECK(answer.status == 204);
    answer_notified(500, NULL);
    provision();
    CHECK(num_of_asked == 0);
}

static void test_data_sets(void)
{
    request_with_query("GET", SDM, "dataset-names=MBS", NULL, NULL);
    CHECK(num_of_asked == 1);
    answer_asked(200, NULL, "{\"mbsSubscriptionData\":" DATA(TMGI("000001")) "}");
    CHECK(answer.status == 200 && is_json(answer.body, "mbsData.mbsSessionIdList", "[" TMGI("000001") "]"));
    CHECK(!at(answer.body, "mbsSubscriptionData"));

    request("GET", SDM "/5mbs-data", NULL);
    answer_asked(404, NULL, PROBLEM("USER_NOT_FOUND"));
    check_error(404, "USER_NOT_FOUND");
}

static void test_configuration(void)
{
    static const char *const wrong[] = {
        "mbs_group: {plmn_id: {mcc: 1, mnc: 01}}", "mbs_group: {plmn_id: {mcc: 001}}", "mbs_group: {group_service_id: 5}",
        "mbs_group: {plmn_id: {mcc: 001, mnc: 01}, group_service_id: 4294967296}", "mbs_group: {plmn_id: {mcc: 001, mnc: 01}, other: 5}"
    };
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(wrong); i++) {
        yaml_parser_t parser;
        yaml_document_t document;
        ogs_yaml_iter_t iter;

        ogs_assert(yaml_parser_initialize(&parser));
        yaml_parser_set_input_string(&parser, (const unsigned char *)wrong[i], strlen(wrong[i]));
        ogs_assert(yaml_parser_load(&parser, &document));
        ogs_yaml_iter_init(&iter, &document);
        ogs_assert(ogs_yaml_iter_next(&iter));
        CHECK(udm_mbs_parse_config(&iter) == OGS_ERROR);
        yaml_document_delete(&document);
        yaml_parser_delete(&parser);
    }
}

int main(void)
{
    if (configure("udm", CONFIG) != OGS_OK) {
        fprintf(stderr, "cannot read the configuration\n");
        return 1;
    }
    ogs_sbi_context_init(OpenAPI_nf_type_UDM);
    udm_context_init();
    ogs_assert(ogs_sbi_context_parse_config("udm", "nrf", "scp") == OGS_OK);
    ogs_assert(udm_context_parse_config() == OGS_OK);
    peer_init("127.0.0.12", (ogs_fsm_handler_t)udm_state_operational);

    test_provision_a_ue();
    test_other_parameters();
    test_who_provisions();
    test_groups();
    test_identities();
    test_no_udr();
    test_notification();
    test_subscription_without_data();
    test_data_sets();
    test_configuration();

    printf("udm-mbs: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
