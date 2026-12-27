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
 * The IPTV of the PCF (TS 29.512 V19.8.0 clause C.3): what it reads at the UDR, the notifications of the UDR, and the PCC rules that the SMF
 * gets in the creation of the SM policy association and in its updates
 */
#include "iptv.h"
#include "sbi-path.h"
#include "pcf-sm.h"

#include "sbi-peer.h"

#define CONFIG \
    "logger:\n" \
    "  level: fatal\n" \
    "global:\n" \
    "  max:\n" \
    "    ue: 64\n" \
    "pcf:\n" \
    "  sbi:\n" \
    "    server:\n" \
    "      - address: 127.0.0.13\n" \
    "        port: 7777\n" \
    "    client:\n" \
    "      nrf:\n" \
    "        - uri: http://127.0.0.10:7777\n" \
    "  iptv:\n" \
    "    enabled: true\n" \
    "    preview_duration: 1\n" \
    "  policy:\n" \
    "    - supi_range:\n" \
    "        - 001010000000001-001010000000099\n" \
    "      slice:\n" \
    "        - sst: 1\n" \
    "          default_indicator: true\n" \
    "          session:\n" \
    "            - name: iptv\n" \
    "              type: 3\n" \
    "              ambr:\n" \
    "                downlink:\n" \
    "                  value: 1\n" \
    "                  unit: 3\n" \
    "                uplink:\n" \
    "                  value: 1\n" \
    "                  unit: 3\n" \
    "              qos:\n" \
    "                index: 9\n" \
    "                arp:\n" \
    "                  priority_level: 8\n" \
    "                  pre_emption_vulnerability: 1\n" \
    "                  pre_emption_capability: 1\n" \
    "              pcc_rule:\n" \
    "                - qos:\n" \
    "                    index: 5\n" \
    "                    arp:\n" \
    "                      priority_level: 1\n" \
    "                      pre_emption_vulnerability: 1\n" \
    "                      pre_emption_capability: 1\n" \
    "                  flow:\n" \
    "                    - direction: 2\n" \
    "                      description: \"permit out icmp from any to assigned\"\n"

#define UDR "http://127.0.0.20:7777/nudr-dr/v1/application-data/"
#define POLICIES "npcf-smpolicycontrol/v1/sm-policies"
#define GROUP "00000001-001-01-0a"
#define WWC "\"suppFeat\":\"400000\""

/* === The updates that the SMF gets === */

static int num_of_update;
static cJSON *update;           /* the last SmPolicyDecision */

bool __wrap_ogs_sbi_send_request_to_client(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data);
bool __wrap_ogs_sbi_send_request_to_client(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data)
{
    cJSON *body = cJSON_Parse(request->http.content);

    CHECK(!strcmp(request->h.uri, "http://127.0.0.4:7777/nsmf-callback/v1/sm-policy-notify/1/update"));
    cJSON_Delete(update);
    update = cJSON_DetachItemFromObjectCaseSensitive(body, "smPolicyDecision");
    ogs_assert(update);
    cJSON_Delete(body);
    num_of_update++;
    return true;
}

/* The channels of the PCC rule: the flow descriptions, without what is the same in all of them */
static const char *channels_of(cJSON *decision, const char *id)
{
    static char text[2000];
    const cJSON *rule = ogs_sbi_json_get(at(decision, "pccRules"), id), *flow = NULL;

    text[0] = 0;
    if (!rule)
        return "NO RULE";
    if (cJSON_IsNull(rule))
        return "REMOVED";
    cJSON_ArrayForEach(flow, ogs_sbi_json_get(rule, "flowInfos")) {
        const char *description = ogs_sbi_json_get_string(flow, "flowDescription");

        CHECK(!strcmp(ogs_sbi_json_get_string(flow, "flowDirection"), "DOWNLINK"));
        CHECK(!strncmp(description, "permit out ip from ", strlen("permit out ip from ")));
        snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s%s", text[0] ? "," : "",
                description + strlen("permit out ip from "));
    }
    return text;
}

#define CHECK_CHANNELS(decision, id, expected) do { \
    const char *channels = channels_of(decision, id); \
    CHECK(!strcmp(channels, expected)); \
    if (strcmp(channels, expected)) \
        fprintf(stderr, "    '%s'\n    instead of '%s'\n", channels, expected); \
} while (0)

/* === SM policy associations === */

/* The path of the SM policy association */
static char policy[100];

/* The NRF knows no UDR when the IPTV configurations are to be read */
static bool no_udr;

/* The SMF creates one, up to the answer of the BSF */
static void start(const char *ue, const char *features, const char *more)
{
    char body[1000];

    snprintf(body, sizeof(body), "{\"supi\":\"imsi-0010100000000%s\",\"pduSessionId\":5,\"pduSessionType\":\"IPV4V6\",\"dnn\":\"iptv\","
            "\"notificationUri\":\"http://127.0.0.4:7777/nsmf-callback/v1/sm-policy-notify/1\",\"ipv4Address\":\"10.45.0.1%s\","
            "\"sliceInfo\":{\"sst\":1},\"servingNetwork\":{\"mcc\":\"001\",\"mnc\":\"01\"}%s%s%s}", ue, ue, features[0] ? "," : "", features, more);
    num_of_update = 0;
    answer.num = 0;
    request("POST", POLICIES, body);
    CHECK(num_of_asked == 1 && asked[0].service == OpenAPI_service_name_nudr_dr);
    answer_asked(200, NULL, "{\"smPolicySnssaiData\":{\"1\":{\"snssai\":{\"sst\":1}}}}");
    CHECK(num_of_asked == 1 && asked[0].service == OpenAPI_service_name_nbsf_management);
    peer_unreachable = no_udr;
    answer_asked(201, "http://127.0.0.15:7777/nbsf-management/v1/pcfBindings/1", "{\"snssai\":{\"sst\":1},\"dnn\":\"iptv\"}");
    peer_unreachable = false;
}

static void check_created(void)
{
    CHECK(answer.num == 1 && answer.status == 201);
    snprintf(policy, sizeof(policy), "%s", strstr(answer.location, "npcf-") ? strstr(answer.location, "npcf-") : "none");
}

static void end_without_subscription(void)
{
    char path[120];

    snprintf(path, sizeof(path), "%s/delete", policy);
    request("POST", path, "{}");
    CHECK(num_of_asked == 1 && asked[0].service == OpenAPI_service_name_nbsf_management);
    answer_asked(204, NULL, NULL);
}

/* The SMF ends the SM policy association; the PCF ends its subscription */
static void end(void)
{
    char path[120];

    snprintf(path, sizeof(path), "%s/delete", policy);
    request("POST", path, "{}");
    CHECK(num_of_asked == 2 && !strcmp(asked[0].method, "DELETE") && !strcmp(asked[0].uri, UDR "subs-to-notify/s1"));
    answer_asked(204, NULL, NULL);
    CHECK(num_of_asked == 1 && asked[0].service == OpenAPI_service_name_nbsf_management);
    answer_asked(204, NULL, NULL);
    CHECK(num_of_asked == 0);
}

#define CONFIGURATION(uri, who, more, controls) \
    "{\"resUri\":\"" UDR "iptvConfigData/" uri "\"," who ",\"afAppId\":\"tv\"" more ",\"multiAccCtrls\":{" controls "}}"
#define FOR_UE "\"supi\":\"imsi-001010000000001\""
#define FOR_GROUP "\"interGroupId\":\"" GROUP "\""
#define CONTROL(key, group, status) "\"" key "\":{\"multicastV4Addr\":\"" group "\",\"accStatus\":\"" status "\"}"
#define CONTROL_SSM(key, source, group, status) \
    "\"" key "\":{\"srcIpv4Addr\":\"" source "\",\"multicastV4Addr\":\"" group "\",\"accStatus\":\"" status "\"}"

/* What the UDR notifies: the configuration has its URI inside as in CONFIGURATION() */
static void notify(const char *uri, const char *configuration, int status)
{
    char path[120], *body;
    const char *id = strrchr(policy, '/');

    snprintf(path, sizeof(path), "npcf-smpolicycontrol/v1/application-data-notify%s", id);
    body = configuration ? ogs_msprintf("[{\"resUri\":\"" UDR "iptvConfigData/%s\",\"iptvConfigData\":%s}]", uri, configuration) :
        ogs_msprintf("[{\"resUri\":\"" UDR "iptvConfigData/%s\"}]", uri);
    num_of_update = 0;
    cJSON_Delete(update);
    update = NULL;
    request("POST", path, body);
    CHECK(answer.status == status);
    ogs_free(body);
}

/* The creation with a subscription and the configurations of the UE */
static void create(const char *configurations)
{
    start("01", WWC, "");
    CHECK(answer.num == 0 && num_of_asked == 1);
    answer_asked(201, UDR "subs-to-notify/s1", "{}");
    CHECK(num_of_asked == 1 && !strcmp(asked[0].query, "supis=imsi-001010000000001&"));
    answer_asked(200, NULL, configurations);
    check_created();
}

/* === The tests === */

static void test_creation(void)
{
    start("01", WWC, ",\"interGrpIds\":[\"" GROUP "\",\"00000001-001-01-0b\"]");
    /* the answer waits for the UDR */
    CHECK(answer.num == 0 && num_of_asked == 1);
    CHECK(!strcmp(asked[0].method, "POST") && !strcmp(asked[0].uri, "http://peer/nudr-dr/v1/application-data/subs-to-notify"));
    CHECK(is_json(asked[0].body, "dataFilters", "[{\"dataInd\":\"IPTV\",\"supis\":[\"imsi-001010000000001\"]},"
            "{\"dataInd\":\"IPTV\",\"internalGroupIds\":[\"" GROUP "\",\"00000001-001-01-0b\"]}]"));
    CHECK(!strncmp(at(asked[0].body, "notificationUri")->valuestring, "http://127.0.0.13:7777/npcf-smpolicycontrol/v1/application-data-notify/",
            strlen("http://127.0.0.13:7777/npcf-smpolicycontrol/v1/application-data-notify/")));
    answer_asked(201, UDR "subs-to-notify/s1", "{}");
    CHECK(num_of_asked == 1 && !strcmp(asked[0].method, "GET") && !strcmp(asked[0].uri, "http://peer/nudr-dr/v1/application-data/iptvConfigData"));
    CHECK(!strcmp(asked[0].query, "supis=imsi-001010000000001&"));
    answer_asked(200, NULL, "["
            CONFIGURATION("a", FOR_UE, "", CONTROL("1", "239.1.1.1", "FULLY_ALLOWED") "," CONTROL("2", "239.1.1.2", "NO_ALLOWED") ","
                CONTROL_SSM("3", "192.0.2.1", "232.1.1.1", "FULLY_ALLOWED") ","
                "\"4\":{\"multicastV6Addr\":\"FF1E:0::1\",\"accStatus\":\"FULLY_ALLOWED\"}") ","
            CONFIGURATION("b", FOR_UE, ",\"dnn\":\"internet\"", CONTROL("1", "239.1.1.3", "FULLY_ALLOWED")) ","
            CONFIGURATION("c", FOR_UE, ",\"dnn\":\"IPTV\",\"snssai\":{\"sst\":1}", CONTROL("1", "239.1.1.4", "FULLY_ALLOWED")) ","
            CONFIGURATION("d", FOR_UE, ",\"snssai\":{\"sst\":1,\"sd\":\"000001\"}", CONTROL("1", "239.1.1.5", "FULLY_ALLOWED")) "]");
    CHECK(answer.num == 0 && num_of_asked == 1);
    CHECK(!strcmp(asked[0].query, "inter-group-ids=" GROUP ",00000001-001-01-0b&"));
    /* that of the UE goes before that of the group, and of two of the group, the most restrictive */
    answer_asked(200, NULL, "["
            CONFIGURATION("e", FOR_GROUP, "", CONTROL("1", "239.1.1.1", "NO_ALLOWED") "," CONTROL("2", "239.1.1.6", "NO_ALLOWED")) ","
            CONFIGURATION("f", FOR_GROUP, "", CONTROL("1", "239.1.1.6", "FULLY_ALLOWED") "," CONTROL("2", "239.1.1.7", "OTHER")) "]");
    check_created();
    CHECK_CHANNELS(answer.body, "iptv-allowed-1", "any to 239.1.1.1,any to 239.1.1.4,any to ff1e::1");
    CHECK_CHANNELS(answer.body, "iptv-allowed-source-1", "192.0.2.1 to 232.1.1.1");
    CHECK_CHANNELS(answer.body, "iptv-not-allowed-1", "any to 239.1.1.2,any to 239.1.1.6,any to 239.1.1.7");
    CHECK_CHANNELS(answer.body, "iptv-not-allowed-source-1", "NO RULE");
    CHECK(is_value(answer.body, "pccRules.iptv-allowed-1.precedence", 1001) && is_value(answer.body, "pccRules.iptv-allowed-source-1.precedence", 1000));
    CHECK(is_json(answer.body, "pccRules.iptv-allowed-1.refTcData", "[\"iptv-allowed\"]"));
    CHECK(is_json(answer.body, "pccRules.iptv-not-allowed-1.refTcData", "[\"iptv-not-allowed\"]"));
    CHECK(is_json(answer.body, "traffContDecs", "{\"iptv-allowed\":{\"tcId\":\"iptv-allowed\",\"mulAccCtrl\":\"ALLOWED\"},"
            "\"iptv-not-allowed\":{\"tcId\":\"iptv-not-allowed\",\"mulAccCtrl\":\"NOT_ALLOWED\"}}"));
    /* with the PCC rule of the subscriber */
    CHECK(cJSON_GetArraySize(at(answer.body, "pccRules")) == 4 && cJSON_GetArraySize(at(answer.body, "qosDecs")) == 1);
    CHECK(is_json(answer.body, "policyCtrlReqTriggers", "[\"5G_RG_JOIN\"]"));
    end();
    /* nothing remains */
    notify("a", NULL, 404);
}

static void test_changes(void)
{
    char *body, path[120];
    int i;

    create("[]");
    CHECK(cJSON_GetArraySize(at(answer.body, "pccRules")) == 1 && !at(answer.body, "traffContDecs"));

    notify("a", CONFIGURATION("a", FOR_UE, "", CONTROL("1", "239.1.1.1", "FULLY_ALLOWED")), 204);
    CHECK(num_of_update == 1 && !at(update, "policyCtrlReqTriggers"));
    CHECK_CHANNELS(update, "iptv-allowed-1", "any to 239.1.1.1");
    CHECK(at(update, "traffContDecs.iptv-allowed") != NULL);
    /* the same again */
    notify("a", CONFIGURATION("a", FOR_UE, "", CONTROL("1", "239.1.1.1", "FULLY_ALLOWED")), 204);
    CHECK(num_of_update == 0);
    notify("b", CONFIGURATION("b", FOR_UE, "", CONTROL("1", "239.1.1.1", "NO_ALLOWED")), 204);
    CHECK_CHANNELS(update, "iptv-allowed-1", "REMOVED");
    CHECK_CHANNELS(update, "iptv-not-allowed-1", "any to 239.1.1.1");
    CHECK(cJSON_IsNull(at(update, "traffContDecs.iptv-allowed")));
    notify("b", NULL, 204);
    CHECK_CHANNELS(update, "iptv-allowed-1", "any to 239.1.1.1");
    /* it is for another UE now */
    notify("a", CONFIGURATION("a", "\"supi\":\"imsi-001010000000002\"", "", CONTROL("1", "239.1.1.1", "FULLY_ALLOWED")), 204);
    CHECK_CHANNELS(update, "iptv-allowed-1", "REMOVED");
    notify("z", NULL, 204);
    CHECK(num_of_update == 0);

    /* more channels than those of a PCC rule; the new rules come with what they refer to */
    notify("a", CONFIGURATION("a", FOR_UE, "", CONTROL("1", "239.1.1.1", "FULLY_ALLOWED")), 204);
    body = ogs_strdup("{\"supi\":\"imsi-001010000000001\",\"multiAccCtrls\":{");
    for (i = 0; i < 32; i++)
        body = ogs_mstrcatf(body, "%s\"%d\":{\"multicastV4Addr\":\"239.1.1.%d\",\"accStatus\":\"FULLY_ALLOWED\"}", i ? "," : "", i, i + 100);
    body = ogs_mstrcatf(body, "}}");
    notify("a", body, 204);
    ogs_free(body);
    CHECK(cJSON_GetArraySize(at(update, "pccRules")) == 3);
    CHECK(is_json(update, "traffContDecs", "{\"iptv-allowed\":{\"tcId\":\"iptv-allowed\",\"mulAccCtrl\":\"ALLOWED\"}}"));
    CHECK(cJSON_GetArraySize(at(update, "pccRules.iptv-allowed-1.flowInfos")) == 15);
    CHECK_CHANNELS(update, "iptv-allowed-3", "any to 239.1.1.130,any to 239.1.1.131");

    snprintf(path, sizeof(path), "npcf-smpolicycontrol/v1/application-data-notify%s", strrchr(policy, '/'));
    request("POST", path, "{}");
    CHECK(answer.status == 400);
    request("POST", path, "[{}]");
    CHECK(answer.status == 400);
    request("GET", path, NULL);
    CHECK(answer.status == 405);
    end();
}

/* A change that is notified while the configurations are read is more recent than what is read */
static void test_change_while_reading(void)
{
    start("01", WWC, "");
    answer_asked(201, UDR "subs-to-notify/s1", "{}");
    snprintf(policy, sizeof(policy), "%s", "/0");
    {
        pcf_sess_t *sess = pcf_sess_find_by_psi(pcf_ue_sm_find_by_supi("imsi-001010000000001"), 5);

        ogs_assert(sess);
        snprintf(policy, sizeof(policy), "/%s", sess->sm_policy_id);
    }
    notify("a", CONFIGURATION("a", FOR_UE, "", CONTROL("1", "239.1.1.2", "FULLY_ALLOWED")), 204);
    notify("b", NULL, 204);
    CHECK(num_of_update == 0 && num_of_asked == 1);
    answer.num = 0;
    answer_asked(200, NULL, "[" CONFIGURATION("a", FOR_UE, "", CONTROL("1", "239.1.1.1", "FULLY_ALLOWED")) ","
            CONFIGURATION("b", FOR_UE, "", CONTROL("1", "239.1.1.3", "FULLY_ALLOWED")) "]");
    check_created();
    CHECK_CHANNELS(answer.body, "iptv-allowed-1", "any to 239.1.1.2");
    end();
}

/* The SM policy association is created if the UDR fails; the configurations are read when one of them changes */
static void test_failures_of_the_udr(void)
{
    start("01", WWC, "");
    answer_asked(201, UDR "subs-to-notify/s1", "{}");
    answer_asked(500, NULL, NULL);
    check_created();
    CHECK(cJSON_GetArraySize(at(answer.body, "pccRules")) == 1);
    notify("a", CONFIGURATION("a", FOR_UE, "", CONTROL("1", "239.1.1.1", "FULLY_ALLOWED")), 204);
    CHECK(num_of_update == 0 && num_of_asked == 1 && !strcmp(asked[0].method, "GET"));
    answer_asked(200, NULL, "[" CONFIGURATION("a", FOR_UE, "", CONTROL("1", "239.1.1.1", "FULLY_ALLOWED")) ","
            CONFIGURATION("b", FOR_UE, "", CONTROL("1", "239.1.1.2", "FULLY_ALLOWED")) "]");
    CHECK_CHANNELS(update, "iptv-allowed-1", "any to 239.1.1.1,any to 239.1.1.2");
    end();

    /* it does not answer: neither the subscription nor the reading */
    set_wait_time(1);
    start("01", WWC, "");
    expire_timers();
    take_events();
    num_of_asked = 1;
    CHECK(answer.num == 0);
    expire_timers();
    take_events();
    set_wait_time(0);
    check_created();
    num_of_asked = 0;
    end_without_subscription();

    no_udr = true;
    start("01", WWC, "");
    no_udr = false;
    CHECK(num_of_asked == 0);
    check_created();
    CHECK(cJSON_GetArraySize(at(answer.body, "pccRules")) == 1);
    end_without_subscription();
}

/* The SMF ends the SM policy association while the PCF subscribes: the subscription is deleted when it is known */
static void test_end_while_subscribing(void)
{
    char path[120];

    start("02", WWC, "");
    CHECK(num_of_asked == 1);
    snprintf(path, sizeof(path), POLICIES "/%s/delete", pcf_sess_find_by_psi(pcf_ue_sm_find_by_supi("imsi-001010000000002"), 5)->sm_policy_id);
    request("POST", path, "{}");
    CHECK(num_of_asked == 2);
    answer_asked_number(1, 204, NULL, NULL);
    CHECK(num_of_asked == 1 && !pcf_ue_sm_find_by_supi("imsi-001010000000002"));
    answer_asked(201, UDR "subs-to-notify/s2", "{}");
    CHECK(num_of_asked == 1 && !strcmp(asked[0].method, "DELETE") && !strcmp(asked[0].uri, UDR "subs-to-notify/s2"));
    answer_asked(404, NULL, NULL);
    CHECK(num_of_asked == 0);
}

static void join(const char *trigger, const char *address)
{
    char path[120], body[300];

    snprintf(path, sizeof(path), "%s/update", policy);
    snprintf(body, sizeof(body), "{\"repPolicyCtrlReqTriggers\":[\"%s\"],\"mulAddrInfos\":[%s]}", trigger, address);
    request("POST", path, body);
    CHECK(answer.status == 200 && cJSON_IsObject(answer.body) && !answer.body->child);
}

static void wait_for_previews(int ms)
{
    num_of_update = 0;
    cJSON_Delete(update);
    update = NULL;
    ogs_usleep(ms * 1000);
    ogs_timer_mgr_expire(ogs_app()->timer_mgr);
    take_events();
}

static void test_preview(void)
{
    create("[" CONFIGURATION("a", FOR_UE, "", CONTROL("1", "239.1.1.1", "PREVIEW_ALLOWED") "," CONTROL("2", "239.1.1.2", "PREVIEW_ALLOWED") ","
                CONTROL_SSM("3", "192.0.2.1", "232.1.1.1", "PREVIEW_ALLOWED")) "]");
    CHECK_CHANNELS(answer.body, "iptv-preview-239.1.1.1", "any to 239.1.1.1");
    CHECK_CHANNELS(answer.body, "iptv-preview-239.1.1.2", "any to 239.1.1.2");
    CHECK_CHANNELS(answer.body, "iptv-preview-232.1.1.1 192.0.2.1", "192.0.2.1 to 232.1.1.1");

    /* it does not start before the UE joins the channel */
    join("5G_RG_LEAVE", "{\"ipv4MulAddr\":\"239.1.1.1\"}");
    wait_for_previews(1050);
    CHECK(num_of_update == 0);
    join("5G_RG_JOIN", "{\"ipv4MulAddr\":\"239.1.1.1\"},{\"ipv4MulAddr\":\"232.1.1.1\",\"srcIpv4Addr\":\"192.0.2.1\"},"
            "{\"ipv4MulAddr\":\"239.9.9.9\"}");
    wait_for_previews(600);
    CHECK(num_of_update == 0);
    /* another join does not make it longer */
    join("5G_RG_JOIN", "{\"ipv4MulAddr\":\"239.1.1.1\"}");
    wait_for_previews(450);
    CHECK(num_of_update == 1 && cJSON_GetArraySize(at(update, "pccRules")) == 2);
    CHECK_CHANNELS(update, "iptv-preview-239.1.1.1", "REMOVED");
    CHECK_CHANNELS(update, "iptv-preview-232.1.1.1 192.0.2.1", "REMOVED");

    /* another join after its end, or a change of other channels, does not give another preview */
    join("5G_RG_JOIN", "{\"ipv4MulAddr\":\"239.1.1.1\"}");
    notify("b", CONFIGURATION("b", FOR_UE, "", CONTROL("1", "239.1.1.4", "FULLY_ALLOWED")), 204);
    CHECK_CHANNELS(update, "iptv-preview-239.1.1.1", "NO RULE");
    CHECK_CHANNELS(update, "iptv-allowed-1", "any to 239.1.1.4");
    /* the UE has the full right now */
    notify("a", CONFIGURATION("a", FOR_UE, "", CONTROL("1", "239.1.1.1", "FULLY_ALLOWED")), 204);
    CHECK_CHANNELS(update, "iptv-preview-239.1.1.2", "REMOVED");
    CHECK_CHANNELS(update, "iptv-allowed-1", "any to 239.1.1.1,any to 239.1.1.4");
    end();
}

/* An SMF without the feature, and the feature that is offered only with IPTV */
static void test_without_iptv(void)
{
    start("03", "\"suppFeat\":\"0\"", "");
    check_created();
    CHECK(num_of_asked == 0 && !at(answer.body, "policyCtrlReqTriggers") && cJSON_GetArraySize(at(answer.body, "pccRules")) == 1);

    pcf_iptv_final();
    start("04", WWC, "");
    check_created();
    CHECK(num_of_asked == 0 && !at(answer.body, "suppFeat"));
}

int main(void)
{
    if (configure("pcf", CONFIG) != OGS_OK) {
        fprintf(stderr, "cannot read the configuration\n");
        return 1;
    }
    pcf_metrics_init();
    ogs_sbi_context_init(OpenAPI_nf_type_PCF);
    pcf_context_init();
    ogs_assert(ogs_sbi_context_parse_config("pcf", "nrf", "scp") == OGS_OK);
    ogs_assert(pcf_context_parse_config() == OGS_OK);
    ogs_sbi_nf_instance_build_default(ogs_sbi_self()->nf_instance);
    ogs_assert(ogs_sbi_nf_service_build_default(ogs_sbi_self()->nf_instance, OpenAPI_service_name_npcf_smpolicycontrol));
    /* what the binding tells to the BSF */
    ogs_assert(ogs_sbi_nf_service_build_default(ogs_sbi_self()->nf_instance, OpenAPI_service_name_npcf_policyauthorization));
    peer_init("127.0.0.13", (ogs_fsm_handler_t)pcf_state_operational);

    test_creation();
    test_changes();
    test_change_while_reading();
    test_failures_of_the_udr();
    test_end_while_subscribing();
    test_preview();
    test_without_iptv();

    printf("pcf-iptv: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
