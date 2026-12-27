/*
 * Unit test of the IPTV service of the PCF (src/pcf/iptv.c): the PCC rules that the Multicast Access Control information of the UDR
 * becomes (TS 29.512 V19.7.0 clause C.3.6.1). The functions need no peer.
 * Cases of board 84: 619770dd815c, de53adca5fd8, e2f2aed58394, f5f5372ff6e1, 09df40b7b66a, 30970a21aa0e,
 * a3215d6fdbca, 24e8a3c3fc24, 609d84cfb49f, 0ea970d349a4, dbe478b01730, 7f3fde23f542 and 0687bfce040f. Runs on its own with `meson test pcf-iptv`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "iptv.h"
#include "nudr-build.h"
#include "npcf-handler.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_INT(expected, actual) do { \
    long e_ = (long)(expected), a_ = (long)(actual); \
    checks++; \
    if (e_ != a_) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected %ld got %ld\n", __FILE__, __LINE__, e_, a_); \
    } \
} while (0)

#define CHECK_STR(expected, actual) do { \
    const char *a_ = (actual); \
    checks++; \
    if (!a_ || strcmp((expected), a_) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", \
                __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
} while (0)

/* A list of IptvConfigData from the text of one or more of them, a JSON array */
static OpenAPI_list_t *configs_from(const char *json)
{
    cJSON *array = cJSON_Parse(json), *item = NULL;
    OpenAPI_list_t *list = OpenAPI_list_create();

    if (!array || !list) {
        fprintf(stderr, "bad test JSON: %s\n", json);
        exit(2);
    }
    cJSON_ArrayForEach(item, array) {
        OpenAPI_iptv_config_data_t *data = OpenAPI_iptv_config_data_parseFromJSON(item);

        if (!data) {
            fprintf(stderr, "test JSON is not an IptvConfigData\n");
            exit(2);
        }
        OpenAPI_list_add(list, data);
    }
    cJSON_Delete(array);
    return list;
}

static void configs_free(OpenAPI_list_t *list)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(list, node)
        OpenAPI_iptv_config_data_free(node->data);
    OpenAPI_list_free(list);
}

#define CONFIG(entries) \
    "[{\"supi\":\"imsi-001010000000001\",\"afAppId\":\"iptv\",\"suppFeat\":\"0\",\"multiAccCtrls\":{" entries "}}]"

/* The decision of the rules as JSON, and the cleanup of what the call put into it */
static cJSON *decision_json(const pcf_iptv_rules_t *rules, const pcf_iptv_rules_t *old)
{
    OpenAPI_sm_policy_decision_t decision;
    OpenAPI_list_t *pcc_rules = OpenAPI_list_create();
    OpenAPI_lnode_t *node = NULL;
    cJSON *json = NULL;

    memset(&decision, 0, sizeof(decision));
    pcf_iptv_rules_to_decision(rules, old, pcc_rules, &decision);
    decision.pcc_rules = pcc_rules;
    json = OpenAPI_sm_policy_decision_convertToJSON(&decision);
    if (!json) {
        fprintf(stderr, "the decision has no JSON\n");
        exit(2);
    }
    OpenAPI_list_for_each(pcc_rules, node) {
        OpenAPI_map_t *map = node->data;

        if (map->value)
            ogs_sbi_free_pcc_rule(map->value);
        ogs_free(map);
    }
    OpenAPI_list_free(pcc_rules);
    ogs_sbi_decision_free_traffic_control(&decision);
    return json;
}

static int rule_index(const pcf_iptv_rules_t *rules, bool allowed, int nth)
{
    int i;

    for (i = 0; i < rules->num_of_rule; i++)
        if (rules->rule[i].allowed == allowed && nth-- == 0)
            return i;
    return -1;
}

/*
 * TS 29.512 V19.7.0 clause C.3.6.1: “for the multicast channel(s) which is allowed indicated in the Multicast Access Control information, the PCF shall include the corresponding multicast address(es) within the "flowInfos" attribute of the PCC rule and include the "mulAccCtrl" attribute set to "ALLOWED" within a Traffic Control Data instance which the PCC rule refers to.”
 * TS 29.512 V19.7.0 clause C.3.6.1: “for the multicast channel(s) which is not allowed indicated in the Multicast Access Control information, the PCF shall include the corresponding multicast address(es) within the "flowInfos" attribute of the PCC rule and include the "mulAccCtrl" attribute set to "NOT_ALLOWED" within a Traffic Control Data instance which the PCC rule refers to.”
 * TS 29.512 V19.7.0 clause C.3.6.1: “NOTE 2: Separate PCC Rules are used to convey the information related to allowed and not allowed multicast channel(s).”
 * TS 29.512 V19.7.0 clause C.3.6.1: “NOTE 1: The "flowStatus" attribute is not included in this Traffic Control Data instance.”
 * TS 29.512 V19.7.0 clause 5.6.2.6: “It shall be included if the "flowInfos" attribute is included or may be included if the "appId" attribute is included when the PCF initially provisions the PCC rule.”
 */
static void test_rules_619770dd815c_de53adca5fd8(void)
{
    OpenAPI_list_t *configs = configs_from(CONFIG(
        "\"a\":{\"srcIpv4Addr\":\"10.0.0.1\",\"multicastV4Addr\":\"232.1.1.1\",\"accStatus\":\"FULLY_ALLOWED\"},"
        "\"b\":{\"multicastV4Addr\":\"239.1.1.2\",\"accStatus\":\"FULLY_ALLOWED\"},"
        "\"c\":{\"multicastV4Addr\":\"239.1.1.3\",\"accStatus\":\"NO_ALLOWED\"},"
        "\"d\":{\"multicastV4Addr\":\"239.1.1.4\",\"accStatus\":\"PREVIEW_ALLOWED\"},"
        "\"e\":{\"srcIpv6Addr\":\"2001:db8::1\",\"multicastV6Addr\":\"ff3e::8000:1\",\"accStatus\":\"FULLY_ALLOWED\"}"));
    pcf_iptv_rules_t rules;
    cJSON *json, *pcc, *rule, *flows, *tcs, *tc, *refs;
    int allowed, denied;

    memset(&rules, 0, sizeof(rules));
    pcf_iptv_rules_from_config(&rules, configs);

    /* the channels that are allowed and those that are not are in separate rules */
    CHECK_INT(2, rules.num_of_rule);
    allowed = rule_index(&rules, true, 0);
    denied = rule_index(&rules, false, 0);
    CHECK(allowed >= 0 && denied >= 0);
    if (allowed >= 0 && denied >= 0) {
        CHECK_INT(3, rules.rule[allowed].num_of_flow);
        CHECK_INT(2, rules.rule[denied].num_of_flow);
        CHECK(strcmp(rules.rule[allowed].id, rules.rule[denied].id) != 0);
        CHECK_STR("permit out ip from 10.0.0.1 to 232.1.1.1", rules.rule[allowed].flow[0]);
        CHECK_STR("permit out ip from any to 239.1.1.2", rules.rule[allowed].flow[1]);
        CHECK_STR("permit out ip from 2001:db8::1 to ff3e::8000:1", rules.rule[allowed].flow[2]);
        CHECK_STR("permit out ip from any to 239.1.1.3", rules.rule[denied].flow[0]);
        CHECK_STR("permit out ip from any to 239.1.1.4", rules.rule[denied].flow[1]);
    }

    json = decision_json(&rules, NULL);
    pcc = cJSON_GetObjectItem(json, "pccRules");
    tcs = cJSON_GetObjectItem(json, "traffContDecs");
    CHECK(pcc && cJSON_GetArraySize(pcc) == 2);
    CHECK(tcs && cJSON_GetArraySize(tcs) == 2);
    if (allowed >= 0 && denied >= 0 && pcc && tcs) {
        /* the allowed channels: flowInfos and a Traffic Control Data instance with mulAccCtrl ALLOWED */
        rule = cJSON_GetObjectItem(pcc, rules.rule[allowed].id);
        flows = cJSON_GetObjectItem(rule, "flowInfos");
        CHECK(flows && cJSON_GetArraySize(flows) == 3);
        CHECK_STR("permit out ip from 10.0.0.1 to 232.1.1.1", cJSON_GetObjectItem(cJSON_GetArrayItem(flows, 0), "flowDescription")->valuestring);
        CHECK_STR("DOWNLINK", cJSON_GetObjectItem(cJSON_GetArrayItem(flows, 0), "flowDirection")->valuestring);
        CHECK(cJSON_GetObjectItem(rule, "precedence") && cJSON_GetObjectItem(rule, "precedence")->valueint == PCF_IPTV_PRECEDENCE_ALLOWED);
        CHECK(!cJSON_GetObjectItem(rule, "refQosData"));
        refs = cJSON_GetObjectItem(rule, "refTcData");
        CHECK(refs && cJSON_GetArraySize(refs) == 1);
        CHECK_STR(rules.rule[allowed].id, cJSON_GetArrayItem(refs, 0)->valuestring);
        tc = cJSON_GetObjectItem(tcs, rules.rule[allowed].id);
        CHECK(tc != NULL);
        CHECK_STR("ALLOWED", cJSON_GetObjectItem(tc, "mulAccCtrl")->valuestring);
        CHECK(!cJSON_GetObjectItem(tc, "flowStatus"));

        /* the channels that are not allowed (and the one of a preview, which is not allowed before it starts) */
        rule = cJSON_GetObjectItem(pcc, rules.rule[denied].id);
        flows = cJSON_GetObjectItem(rule, "flowInfos");
        CHECK(flows && cJSON_GetArraySize(flows) == 2);
        CHECK(cJSON_GetObjectItem(rule, "precedence") && cJSON_GetObjectItem(rule, "precedence")->valueint == PCF_IPTV_PRECEDENCE_NOT_ALLOWED);
        refs = cJSON_GetObjectItem(rule, "refTcData");
        CHECK(refs && cJSON_GetArraySize(refs) == 1);
        CHECK_STR(rules.rule[denied].id, cJSON_GetArrayItem(refs, 0)->valuestring);
        tc = cJSON_GetObjectItem(tcs, rules.rule[denied].id);
        CHECK(tc != NULL);
        CHECK_STR("NOT_ALLOWED", cJSON_GetObjectItem(tc, "mulAccCtrl")->valuestring);
        CHECK(!cJSON_GetObjectItem(tc, "flowStatus"));
    }
    cJSON_Delete(json);
    pcf_iptv_rules_clear(&rules);
    configs_free(configs);
}

/*
 * TS 29.512 V19.7.0 clause 5.6.2.10: “Indicates whether the service data flow, corresponding to the service data flow template, is allowed or not allowed.”
 * TS 29.512 V19.7.0 clause 5.6.2.10: “The default value "NOT_ALLOWED" applies, if the attribute is not present and has not been supplied previously.”
 * The PCF gives mulAccCtrl in every Traffic Control Data instance of the service, so the default is never what a rule is read by.
 */
static void test_traffic_control_e2f2aed58394_f5f5372ff6e1(void)
{
    OpenAPI_list_t *configs = configs_from(CONFIG(
        "\"a\":{\"multicastV4Addr\":\"232.1.1.1\",\"accStatus\":\"FULLY_ALLOWED\"},"
        "\"b\":{\"multicastV4Addr\":\"232.1.1.2\",\"accStatus\":\"NO_ALLOWED\"}"));
    pcf_iptv_rules_t rules;
    cJSON *json, *tcs, *tc;
    int i;

    memset(&rules, 0, sizeof(rules));
    pcf_iptv_rules_from_config(&rules, configs);
    json = decision_json(&rules, NULL);
    tcs = cJSON_GetObjectItem(json, "traffContDecs");
    CHECK(tcs && cJSON_GetArraySize(tcs) == rules.num_of_rule);
    for (i = 0; i < rules.num_of_rule; i++) {
        tc = cJSON_GetObjectItem(tcs, rules.rule[i].id);
        CHECK(tc && cJSON_GetObjectItem(tc, "mulAccCtrl"));
        if (tc && cJSON_GetObjectItem(tc, "mulAccCtrl"))
            CHECK_STR(rules.rule[i].allowed ? "ALLOWED" : "NOT_ALLOWED", cJSON_GetObjectItem(tc, "mulAccCtrl")->valuestring);
    }
    cJSON_Delete(json);
    pcf_iptv_rules_clear(&rules);
    configs_free(configs);
}

/*
 * TS 29.519 V19.9.0 clause 6.2.11.3.1: “When the request query contains more than one optional query parameters defined as an array, the UDR shall return the Individual IPTV Configuration resources for each matching combination of the values of the provided query parameters.”
 * The configurations of a SUPI, of a group and of a DNN and slice can name the same channel: one that any of them does not allow is not allowed.
 */
static void test_conflicting_entries(void)
{
    OpenAPI_list_t *configs = configs_from(
        "[{\"supi\":\"imsi-001010000000001\",\"afAppId\":\"iptv\",\"suppFeat\":\"0\",\"multiAccCtrls\":{"
            "\"a\":{\"multicastV4Addr\":\"232.1.1.1\",\"accStatus\":\"FULLY_ALLOWED\"},"
            "\"b\":{\"multicastV4Addr\":\"232.1.1.2\",\"accStatus\":\"FULLY_ALLOWED\"}}},"
         "{\"interGroupId\":\"group-1\",\"afAppId\":\"iptv\",\"suppFeat\":\"0\",\"multiAccCtrls\":{"
            "\"a\":{\"multicastV4Addr\":\"232.1.1.1\",\"accStatus\":\"NO_ALLOWED\"},"
            "\"b\":{\"multicastV4Addr\":\"232.1.1.2\",\"accStatus\":\"FULLY_ALLOWED\"}}}]");
    pcf_iptv_rules_t rules;
    bool allowed = true;

    memset(&rules, 0, sizeof(rules));
    pcf_iptv_rules_from_config(&rules, configs);
    CHECK(pcf_iptv_rules_find(&rules, NULL, "232.1.1.1", &allowed) && !allowed);
    CHECK(pcf_iptv_rules_find(&rules, NULL, "232.1.1.2", &allowed) && allowed);
    CHECK(!pcf_iptv_rules_find(&rules, NULL, "232.1.1.3", &allowed));
    /* a channel with its source is another channel than the group alone */
    CHECK(!pcf_iptv_rules_find(&rules, "10.0.0.1", "232.1.1.2", &allowed));
    pcf_iptv_rules_clear(&rules);
    configs_free(configs);
}

/* An entry with the IPv4 and the IPv6 address of a channel gives a flow of each; one with no address gives none; no configuration gives no rule */
static void test_entries(void)
{
    OpenAPI_list_t *configs = configs_from(CONFIG(
        "\"a\":{\"multicastV4Addr\":\"232.1.1.1\",\"multicastV6Addr\":\"ff3e::1\",\"accStatus\":\"FULLY_ALLOWED\"},"
        "\"b\":{\"srcIpv4Addr\":\"10.0.0.1\",\"accStatus\":\"FULLY_ALLOWED\"}"));
    pcf_iptv_rules_t rules;
    OpenAPI_list_t *none = OpenAPI_list_create();

    memset(&rules, 0, sizeof(rules));
    pcf_iptv_rules_from_config(&rules, configs);
    CHECK_INT(1, rules.num_of_rule);
    if (rules.num_of_rule == 1) {
        CHECK(rules.rule[0].allowed);
        CHECK_INT(2, rules.rule[0].num_of_flow);
    }
    pcf_iptv_rules_clear(&rules);
    configs_free(configs);

    pcf_iptv_rules_from_config(&rules, none);
    CHECK_INT(0, rules.num_of_rule);
    pcf_iptv_rules_from_config(&rules, NULL);
    CHECK_INT(0, rules.num_of_rule);
    OpenAPI_list_free(none);
}

/* More channels than the flows of a PCC rule go to more rules of the same status */
static void test_many_channels(void)
{
    char json[8192] = "[{\"supi\":\"imsi-001010000000001\",\"afAppId\":\"iptv\",\"suppFeat\":\"0\",\"multiAccCtrls\":{";
    OpenAPI_list_t *configs;
    pcf_iptv_rules_t rules;
    int i, total = 0, rules_allowed = 0;

    for (i = 0; i < 20; i++) {
        char entry[128];

        snprintf(entry, sizeof(entry), "%s\"k%d\":{\"multicastV4Addr\":\"232.1.2.%d\",\"accStatus\":\"FULLY_ALLOWED\"}",
                i ? "," : "", i, i + 1);
        strcat(json, entry);
    }
    strcat(json, "}}]");
    configs = configs_from(json);
    memset(&rules, 0, sizeof(rules));
    pcf_iptv_rules_from_config(&rules, configs);
    for (i = 0; i < rules.num_of_rule; i++) {
        CHECK(rules.rule[i].allowed);
        CHECK(rules.rule[i].num_of_flow >= 1 && rules.rule[i].num_of_flow <= OGS_MAX_NUM_OF_FLOW_IN_PCC_RULE);
        total += rules.rule[i].num_of_flow;
        rules_allowed++;
    }
    CHECK_INT(20, total);
    CHECK_INT((20 + OGS_MAX_NUM_OF_FLOW_IN_PCC_RULE - 1) / OGS_MAX_NUM_OF_FLOW_IN_PCC_RULE, rules_allowed);
    pcf_iptv_rules_clear(&rules);
    configs_free(configs);
}

/*
 * A rule that an earlier decision had and this one has not any more is removed (a null value of the PCC rule and of its Traffic
 * Control Data), so that the SMF does not keep a channel that the PCF no longer lists.
 * TS 29.512 V19.7.0 clause 4.2.6.2.1: “For deactivating or removing a PCC rule, the map entry value shall be set to "NULL".”
 */
static void test_removed_rules(void)
{
    OpenAPI_list_t *before = configs_from(CONFIG(
        "\"a\":{\"multicastV4Addr\":\"232.1.1.1\",\"accStatus\":\"FULLY_ALLOWED\"},"
        "\"b\":{\"multicastV4Addr\":\"232.1.1.2\",\"accStatus\":\"NO_ALLOWED\"}"));
    OpenAPI_list_t *after = configs_from(CONFIG(
        "\"b\":{\"multicastV4Addr\":\"232.1.1.2\",\"accStatus\":\"NO_ALLOWED\"}"));
    pcf_iptv_rules_t old, now;
    cJSON *json, *pcc, *tcs, *item;
    int allowed;

    memset(&old, 0, sizeof(old));
    memset(&now, 0, sizeof(now));
    pcf_iptv_rules_from_config(&old, before);
    pcf_iptv_rules_from_config(&now, after);
    allowed = rule_index(&old, true, 0);
    CHECK(allowed >= 0);

    json = decision_json(&now, &old);
    pcc = cJSON_GetObjectItem(json, "pccRules");
    tcs = cJSON_GetObjectItem(json, "traffContDecs");
    CHECK(pcc && tcs);
    if (pcc && tcs && allowed >= 0) {
        item = cJSON_GetObjectItem(pcc, old.rule[allowed].id);
        CHECK(item && cJSON_IsNull(item));
        item = cJSON_GetObjectItem(tcs, old.rule[allowed].id);
        CHECK(item && cJSON_IsNull(item));
    }
    cJSON_Delete(json);
    pcf_iptv_rules_clear(&old);
    pcf_iptv_rules_clear(&now);
    configs_free(before);
    configs_free(after);
}

/* A PDU session of the PCF for the SUPI, with the features that the SMF offered */
static pcf_sess_t *make_session(const char *supi, bool wwc_offered)
{
    pcf_ue_sm_t *ue = pcf_ue_sm_find_by_supi((char *)supi);
    pcf_sess_t *sess = NULL;

    if (!ue)
        ue = pcf_ue_sm_add((char *)supi);
    ogs_assert(ue);
    sess = pcf_sess_add(ue, 5);
    ogs_assert(sess);
    sess->dnn = ogs_strdup("iptv");
    sess->s_nssai.sst = 1;
    sess->s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    if (!wwc_offered)
        sess->smpolicycontrol_features &= ~(1ULL << (OGS_SBI_NPCF_SMPOLICYCONTROL_WWC - 1));
    return sess;
}

/*
 * TS 29.512 V19.7.0 clause C.3.2.2: “If the PCF fetches the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15], the PCF shall authorize a PCC rule as defined in Annex C.3.6.1 and provision it to the SMF in the HTTP response message.”
 * TS 29.512 V19.7.0 clause C.3.6.1: “If the "WWC" feature is supported by the SMF and PCF as defined in clause 5.8, when the PCF fetches the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15] applicable for a SUPI or Internal Group Id during the PDU session establishment or receives the notification of the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15] applicable for a SUPI(s) and/or Internal Group Id(s) and/or DNN/S-NSSAI combination(s) during the PDU session modification, the PCF authorizes the Multicast Access Control information.”
 * TS 29.519 V19.9.0 clause 6.2.11.3.1: “Each element identifies a SUPI. The UDR shall return only Individual IPTV Configuration resource(s) that match one of the provided SUPI(s).”
 * TS 29.519 V19.9.0 clause 6.2.11.3.1: “Each element identifies a group of users. The UDR shall return only Individual IPTV Configuration resource(s) that match one of the provided internal group ID(s).”
 * The PCF fetches the IPTV Configurations of the SUPI, and those of the Internal Group Ids that the SMF named, when the WWC feature is
 * negotiated, and not otherwise.
 */
static void test_fetch_09df40b7b66a(void)
{
    pcf_sess_t *sess = make_session("imsi-001010000000001", true);
    OpenAPI_list_t *groups = OpenAPI_list_create();
    ogs_sbi_request_t *request = NULL;
    ogs_sbi_message_t message;

    CHECK(pcf_iptv_is_wanted(sess));
    CHECK_INT(PCF_IPTV_QUERY_SUPI, pcf_iptv_sess_next_query(sess));
    CHECK_INT(PCF_IPTV_QUERY_NONE, pcf_iptv_sess_next_query(sess));

    request = pcf_nudr_dr_build_query_iptv_config(sess, (void *)(intptr_t)PCF_IPTV_QUERY_SUPI);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("GET", request->h.method);
        CHECK_STR("nudr-dr", request->h.service.name);
        CHECK_STR("application-data", request->h.resource.component[0]);
        CHECK_STR("iptvConfigData", request->h.resource.component[1]);
        CHECK(request->h.resource.component[2] == NULL);
        CHECK_STR("imsi-001010000000001", ogs_sbi_header_get(request->http.params, "supis"));
        CHECK(ogs_sbi_header_get(request->http.params, "inter-group-ids") == NULL);
        ogs_sbi_request_free(request);
    }

    /* the Internal Group Ids of the SMF: a query of their own after the one of the SUPI */
    OpenAPI_list_add(groups, ogs_strdup("group-1"));
    OpenAPI_list_add(groups, ogs_strdup("group-2"));
    pcf_iptv_sess_set_groups(sess, groups);
    CHECK_STR("group-1,group-2", sess->iptv.inter_grp_ids);
    CHECK_INT(PCF_IPTV_QUERY_GROUPS, pcf_iptv_sess_next_query(sess));
    CHECK_INT(PCF_IPTV_QUERY_NONE, pcf_iptv_sess_next_query(sess));
    request = pcf_nudr_dr_build_query_iptv_config(sess, (void *)(intptr_t)PCF_IPTV_QUERY_GROUPS);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("group-1,group-2", ogs_sbi_header_get(request->http.params, "inter-group-ids"));
        CHECK(ogs_sbi_header_get(request->http.params, "supis") == NULL);
        ogs_sbi_request_free(request);
    }
    OpenAPI_clear_and_free_string_list(groups);
    memset(&message, 0, sizeof(message));
    pcf_sess_remove(sess);

    /* without the WWC feature of the SMF there is no query */
    sess = make_session("imsi-001010000000002", false);
    CHECK(!pcf_iptv_is_wanted(sess));
    CHECK_INT(PCF_IPTV_QUERY_NONE, pcf_iptv_sess_next_query(sess));
    pcf_sess_remove(sess);
}

/*
 * TS 29.512 V19.7.0 clause C.3.6.1: “For each impacted PDU Session that corresponds to the Multicast Access Control information, the PCF shall determine the PCC rule(s) that are generated based on the Multicast Access Control information as follows:”
 * A configuration that names a DNN or an S-NSSAI is for the PDU sessions of that DNN or S-NSSAI; one that names neither is for all.
 */
static void test_rules_of_the_session_619770dd815c(void)
{
    pcf_sess_t *sess = make_session("imsi-001010000000003", true);
    OpenAPI_list_t *configs = configs_from(
        "[{\"supi\":\"imsi-001010000000003\",\"afAppId\":\"iptv\",\"suppFeat\":\"0\",\"multiAccCtrls\":{"
            "\"a\":{\"multicastV4Addr\":\"232.1.1.1\",\"accStatus\":\"FULLY_ALLOWED\"}}},"
         "{\"supi\":\"imsi-001010000000003\",\"dnn\":\"other\",\"afAppId\":\"iptv\",\"suppFeat\":\"0\",\"multiAccCtrls\":{"
            "\"a\":{\"multicastV4Addr\":\"232.1.1.2\",\"accStatus\":\"FULLY_ALLOWED\"}}},"
         "{\"supi\":\"imsi-001010000000003\",\"dnn\":\"iptv\",\"snssai\":{\"sst\":1},\"afAppId\":\"iptv\",\"suppFeat\":\"0\",\"multiAccCtrls\":{"
            "\"a\":{\"multicastV4Addr\":\"232.1.1.3\",\"accStatus\":\"NO_ALLOWED\"}}},"
         "{\"supi\":\"imsi-001010000000003\",\"snssai\":{\"sst\":2},\"afAppId\":\"iptv\",\"suppFeat\":\"0\",\"multiAccCtrls\":{"
            "\"a\":{\"multicastV4Addr\":\"232.1.1.4\",\"accStatus\":\"FULLY_ALLOWED\"}}}]");
    OpenAPI_list_t *triggers = OpenAPI_list_create();
    OpenAPI_sm_policy_decision_t decision;
    OpenAPI_list_t *pcc_rules = OpenAPI_list_create();
    OpenAPI_lnode_t *node = NULL;
    bool allowed = false;
    int joins = 0, leaves = 0;

    pcf_iptv_sess_add_configs(sess, configs);
    configs_free(configs);
    pcf_iptv_sess_make_rules(sess);
    CHECK(pcf_iptv_rules_find(&sess->iptv.rules, NULL, "232.1.1.1", &allowed) && allowed);
    CHECK(pcf_iptv_rules_find(&sess->iptv.rules, NULL, "232.1.1.3", &allowed) && !allowed);
    CHECK(!pcf_iptv_rules_find(&sess->iptv.rules, NULL, "232.1.1.2", &allowed));
    CHECK(!pcf_iptv_rules_find(&sess->iptv.rules, NULL, "232.1.1.4", &allowed));
    CHECK(sess->iptv.configs == NULL);

    /* the response to the creation has the rules, and arms the reports of the joins and the leaves */
    memset(&decision, 0, sizeof(decision));
    pcf_iptv_sess_to_decision(sess, pcc_rules, &decision, triggers);
    CHECK_INT(2, pcc_rules->count);
    CHECK(decision.traff_cont_decs && decision.traff_cont_decs->count == 2);
    OpenAPI_list_for_each(triggers, node) {
        if ((OpenAPI_policy_control_request_trigger_e)(intptr_t)node->data == OpenAPI_policy_control_request_trigger__5G_RG_JOIN)
            joins++;
        if ((OpenAPI_policy_control_request_trigger_e)(intptr_t)node->data == OpenAPI_policy_control_request_trigger__5G_RG_LEAVE)
            leaves++;
    }
    CHECK_INT(1, joins);
    CHECK_INT(1, leaves);
    OpenAPI_list_for_each(pcc_rules, node) {
        OpenAPI_map_t *map = node->data;

        ogs_sbi_free_pcc_rule(map->value);
        ogs_free(map);
    }
    OpenAPI_list_free(pcc_rules);
    ogs_sbi_decision_free_traffic_control(&decision);
    OpenAPI_list_free(triggers);
    pcf_sess_remove(sess);

    /* a session with no rule has no PCC rule and no trigger of the service */
    sess = make_session("imsi-001010000000004", true);
    triggers = OpenAPI_list_create();
    pcc_rules = OpenAPI_list_create();
    memset(&decision, 0, sizeof(decision));
    pcf_iptv_sess_make_rules(sess);
    pcf_iptv_sess_to_decision(sess, pcc_rules, &decision, triggers);
    CHECK_INT(0, pcc_rules->count);
    CHECK_INT(0, triggers->count);
    CHECK(decision.traff_cont_decs == NULL);
    OpenAPI_list_free(pcc_rules);
    OpenAPI_list_free(triggers);
    pcf_sess_remove(sess);
}

/* The SmPolicyUpdateContextData of the text, and the report of the PCF on it */
static pcf_iptv_report_e report_of(pcf_sess_t *sess, const char *json)
{
    cJSON *item = cJSON_Parse(json);
    OpenAPI_sm_policy_update_context_data_t *update = item ? OpenAPI_sm_policy_update_context_data_parseFromJSON(item) : NULL;
    pcf_iptv_report_e report;

    if (!update) {
        fprintf(stderr, "test JSON is not an SmPolicyUpdateContextData: %s\n", json);
        exit(2);
    }
    cJSON_Delete(item);
    report = pcf_iptv_sess_report(sess, update);
    OpenAPI_sm_policy_update_context_data_free(update);
    return report;
}

#define JOIN(infos) "{\"repPolicyCtrlReqTriggers\":[\"5G_RG_JOIN\"],\"mulAddrInfos\":[" infos "]}"
#define LEAVE(infos) "{\"repPolicyCtrlReqTriggers\":[\"5G_RG_LEAVE\"],\"mulAddrInfos\":[" infos "]}"

/*
 * TS 29.512 V19.7.0 clause 5.6.2.19: “Contains the IP multicast address information.”
 * TS 29.512 V19.7.0 clause 5.6.2.46: “Indicates the destination IPv4 multicast address of the DL multicast flow.”
 * TS 29.512 V19.7.0 clause 5.6.2.46: “Indicates the destination IPv6 multicast address of the DL multicast flow.”
 * TS 29.512 V19.7.0 clause 5.6.2.46: “Indicates the source IPv4 address of the DL multicast flow. Maybe included if the "ipv4MulAddr" attribute is included.”
 * TS 29.512 V19.7.0 clause 5.6.2.46: “Indicates the source IPv6 address of the DL multicast flow. Maybe included if the "ipv6MulAddr" attribute is included.”
 * TS 29.512 V19.7.0 clause 5.6.3.6: “If the "WWC" feature is supported and "5G_RG_JOIN" is provisioned and when the NF service consumer detects a 5G-RG has joined to an IP Multicast Group, the NF service consumer shall include the "5G_RG_JOIN" within the "repPolicyCtrlReqTriggers" attribute and the IP multicast addressing information within the "mulAddrInfos" attribute.”
 * TS 29.512 V19.7.0 clause 5.6.3.6: “If the "WWC" feature is supported and "5G_RG_LEAVE" is provisioned and when the NF service consumer detects a 5G-RG has left an IP Multicast Group, the NF service consumer shall include the "5G_RG_LEAVE" within the "repPolicyCtrlReqTriggers" attribute and the IP multicast addressing information within the "mulAddrInfos" attribute.”
 * The PCF reads the IP multicast address information of an update and keeps the groups that the 5G-RG has joined: the IPv4 and the IPv6 flows
 * with their destination and their source, a leave that takes the group away.
 */
static void test_reports_30970a21aa0e_a3215d6fdbca_24e8a3c3fc24_609d84cfb49f_0ea970d349a4(void)
{
    pcf_sess_t *sess = make_session("imsi-001010000000005", true);

    CHECK_INT(PCF_IPTV_REPORT_OK, report_of(sess, JOIN(
        "{\"ipv4MulAddr\":\"232.1.1.1\",\"srcIpv4Addr\":\"10.0.0.1\"},"
        "{\"ipv4MulAddr\":\"239.1.1.2\"},"
        "{\"ipv6MulAddr\":\"ff3e::8000:1\",\"srcIpv6Addr\":\"2001:db8::1\"}")));
    CHECK(pcf_iptv_sess_has_joined(sess, "10.0.0.1", "232.1.1.1"));
    CHECK(!pcf_iptv_sess_has_joined(sess, NULL, "232.1.1.1"));
    CHECK(pcf_iptv_sess_has_joined(sess, NULL, "239.1.1.2"));
    CHECK(pcf_iptv_sess_has_joined(sess, "2001:db8::1", "ff3e::8000:1"));

    /* the same join again changes nothing; a leave takes the group away, the others stay */
    CHECK_INT(PCF_IPTV_REPORT_OK, report_of(sess, JOIN("{\"ipv4MulAddr\":\"239.1.1.2\"}")));
    CHECK_INT(PCF_IPTV_REPORT_OK, report_of(sess, LEAVE("{\"ipv4MulAddr\":\"239.1.1.2\"}")));
    CHECK(!pcf_iptv_sess_has_joined(sess, NULL, "239.1.1.2"));
    CHECK(pcf_iptv_sess_has_joined(sess, "10.0.0.1", "232.1.1.1"));
    CHECK_INT(PCF_IPTV_REPORT_OK, report_of(sess, LEAVE("{\"ipv4MulAddr\":\"239.1.1.2\"}")));

    /* a flow with a source of the other family: the source is not the one of the destination, it is left out */
    CHECK_INT(PCF_IPTV_REPORT_OK, report_of(sess, JOIN("{\"ipv4MulAddr\":\"239.1.1.3\",\"srcIpv6Addr\":\"2001:db8::2\"}")));
    CHECK(pcf_iptv_sess_has_joined(sess, NULL, "239.1.1.3"));

    /* an update with no report, or with a trigger of another kind */
    CHECK_INT(PCF_IPTV_REPORT_NONE, report_of(sess, "{\"repPolicyCtrlReqTriggers\":[\"AC_TY_CH\"]}"));
    CHECK_INT(PCF_IPTV_REPORT_NONE, report_of(sess, "{\"mulAddrInfos\":[{\"ipv4MulAddr\":\"239.1.1.9\"}]}"));
    CHECK(!pcf_iptv_sess_has_joined(sess, NULL, "239.1.1.9"));
    pcf_sess_remove(sess);

    /* without the WWC feature the information is not read */
    sess = make_session("imsi-001010000000006", false);
    CHECK_INT(PCF_IPTV_REPORT_NONE, report_of(sess, JOIN("{\"ipv4MulAddr\":\"232.1.1.1\"}")));
    CHECK(!pcf_iptv_sess_has_joined(sess, NULL, "232.1.1.1"));
    pcf_sess_remove(sess);
}

/*
 * TS 29.512 V19.7.0 clause 5.6.2.46: “NOTE: Either "ipv4MulAddr" attribute or "ipv6MulAddr" attribute shall be included.”
 * TS 29.500 V19.7.1 clause 5.2.7.2: “A mandatory IE (within the JSON body or within the variable part of an "apiSpecificResourceUriPart" or within an HTTP header), or conditional IE but mandatory required, for an HTTP method is not included in the request.”
 * TS 29.500 V19.7.1 clause 5.2.7.2: “An optional IE (within the JSON body or within an HTTP header) for an HTTP method was received with a semantically incorrect value that prevents successful processing of the service request.”
 * A flow with no destination address is refused, and so is one whose address is not an IP multicast address or whose source is not an address;
 * the PCF notes nothing of a request that it refuses.
 */
static void test_refused_reports_dbe478b01730(void)
{
    pcf_sess_t *sess = make_session("imsi-001010000000007", true);

    /* neither of the two destinations (the source alone is not a flow) */
    CHECK_INT(PCF_IPTV_REPORT_INCOMPLETE, report_of(sess, JOIN("{\"srcIpv4Addr\":\"10.0.0.1\"}")));
    CHECK_INT(PCF_IPTV_REPORT_INCOMPLETE, report_of(sess, JOIN("{}")));
    /* one good flow and one without a destination: none is noted */
    CHECK_INT(PCF_IPTV_REPORT_INCOMPLETE, report_of(sess, JOIN("{\"ipv4MulAddr\":\"232.1.1.1\"},{\"srcIpv4Addr\":\"10.0.0.1\"}")));
    CHECK(!pcf_iptv_sess_has_joined(sess, NULL, "232.1.1.1"));
    /* an address that is not of the kind */
    CHECK_INT(PCF_IPTV_REPORT_INVALID, report_of(sess, JOIN("{\"ipv4MulAddr\":\"10.0.0.1\"}")));
    CHECK_INT(PCF_IPTV_REPORT_INVALID, report_of(sess, JOIN("{\"ipv4MulAddr\":\"not-an-address\"}")));
    CHECK_INT(PCF_IPTV_REPORT_INVALID, report_of(sess, JOIN("{\"ipv6MulAddr\":\"2001:db8::1\"}")));
    CHECK_INT(PCF_IPTV_REPORT_INVALID, report_of(sess, JOIN("{\"ipv4MulAddr\":\"232.1.1.1\",\"srcIpv4Addr\":\"300.1.1.1\"}")));
    CHECK(!pcf_iptv_sess_has_joined(sess, NULL, "232.1.1.1"));
    pcf_sess_remove(sess);
}

/* The ApplicationDataChangeNotif of the text, a notification of the UDR */
static OpenAPI_application_data_change_notif_t *notif_of(const char *json)
{
    cJSON *item = cJSON_Parse(json);
    OpenAPI_application_data_change_notif_t *notif = item ? OpenAPI_application_data_change_notif_parseFromJSON(item) : NULL;

    if (!notif) {
        fprintf(stderr, "test JSON is not an ApplicationDataChangeNotif: %s\n", json);
        exit(2);
    }
    cJSON_Delete(item);
    return notif;
}

#define RES_C1 "http://udr.example/nudr-dr/v1/application-data/iptvConfigData/c1"
#define RES_C2 "http://udr.example/nudr-dr/v1/application-data/iptvConfigData/c2"
#define RES_C3 "http://udr.example/nudr-dr/v1/application-data/iptvConfigData/c3"
#define CHANNEL(group, status) "\"a\":{\"multicastV4Addr\":\"" group "\",\"accStatus\":\"" status "\"}"
#define UPDATE(who, res, entries) "{\"resUri\":\"" res "\",\"iptvConfigData\":{" who ",\"afAppId\":\"iptv\",\"multiAccCtrls\":{" entries "}}}"
#define OF_USER "\"supi\":\"imsi-001010000000001\""

/* An established session of the user with the configuration c1: the channel 232.1.1.1 is allowed */
static pcf_sess_t *established_session(const char *supi, const char *groups)
{
    pcf_sess_t *sess = make_session(supi, true);
    OpenAPI_list_t *configs = configs_from("[{\"supi\":\"imsi-001010000000001\",\"afAppId\":\"iptv\",\"resUri\":\"" RES_C1 "\","
            "\"multiAccCtrls\":{" CHANNEL("232.1.1.1", "FULLY_ALLOWED") "}}]");
    OpenAPI_sm_policy_decision_t decision;
    OpenAPI_list_t *pcc_rules = OpenAPI_list_create(), *triggers = OpenAPI_list_create();
    OpenAPI_lnode_t *node = NULL;

    if (groups) {
        OpenAPI_list_t *list = OpenAPI_list_create();

        OpenAPI_list_add(list, ogs_strdup(groups));
        pcf_iptv_sess_set_groups(sess, list);
        OpenAPI_list_for_each(list, node)
            ogs_free(node->data);
        OpenAPI_list_free(list);
    }
    pcf_iptv_sess_add_configs(sess, configs);
    configs_free(configs);
    pcf_iptv_sess_make_rules(sess);
    memset(&decision, 0, sizeof(decision));
    pcf_iptv_sess_to_decision(sess, pcc_rules, &decision, triggers);
    OpenAPI_list_for_each(pcc_rules, node) {
        OpenAPI_map_t *map = node->data;

        if (map->value)
            ogs_sbi_free_pcc_rule(map->value);
        ogs_free(map);
    }
    OpenAPI_list_free(pcc_rules);
    OpenAPI_list_free(triggers);
    ogs_sbi_decision_free_traffic_control(&decision);
    return sess;
}

/* The change of the notification of the text for the session: whether the rules changed, and the decision that tells it (as JSON) */
static bool change_of(pcf_sess_t *sess, const char *json, cJSON **decision)
{
    OpenAPI_application_data_change_notif_t *notif = notif_of(json);
    pcf_iptv_rules_t old;
    bool changed = pcf_iptv_sess_change(sess, notif, &old);

    if (decision)
        *decision = changed ? decision_json(&sess->iptv.rules, &old) : NULL;
    pcf_iptv_rules_clear(&old);
    OpenAPI_application_data_change_notif_free(notif);
    return changed;
}

static cJSON *pcc_rule_of(const cJSON *decision, const char *id)
{
    return cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive((cJSON *)decision, "pccRules"), id);
}

/*
 * TS 29.512 V19.7.0 clause C.3.3.2: “If the PCF fetches the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15], for each impacted PDU session, the PCF shall authorize a PCC rule as defined in Annex C.3.6.1 and provision it to the SMF in the HTTP POST message.”
 * TS 29.512 V19.7.0 clause C.3.6.1: “receives the notification of the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15] applicable for a SUPI(s) and/or Internal Group Id(s) and/or DNN/S-NSSAI combination(s) during the PDU session modification, the PCF authorizes the Multicast Access Control information.”
 * TS 29.512 V19.7.0 clause 4.2.6.2.1: “For deactivating or removing a PCC rule, the map entry value shall be set to "NULL".”
 * A notified change of an IPTV configuration is authorized again for the sessions that it is for (the SUPI, a group of the user, the
 * DNN and the S-NSSAI of the session): the session gets the PCC rules of the information that remains, the rules that go are removed,
 * and a change that leaves the rules as they are, or is for another user, another group or another DNN, tells nothing.
 */
static void test_notification_7f3fde23f542(void)
{
    pcf_sess_t *sess = established_session("imsi-001010000000001", "group-1");
    cJSON *decision = NULL;
    OpenAPI_list_t *triggers = OpenAPI_list_create();

    CHECK_INT(1, sess->iptv.rules.num_of_rule);

    /* a channel is added, one that the user may not receive: the allowed rule is as before, a rule for the others comes */
    CHECK(change_of(sess, UPDATE(OF_USER, RES_C1, CHANNEL("232.1.1.1", "FULLY_ALLOWED") ",\"b\":{\"multicastV4Addr\":\"232.1.1.2\",\"accStatus\":\"NO_ALLOWED\"}"), &decision));
    CHECK_INT(2, sess->iptv.rules.num_of_rule);
    CHECK(decision && pcc_rule_of(decision, "iptv-allowed-1") && pcc_rule_of(decision, "iptv-notallowed-1"));
    if (decision) cJSON_Delete(decision);
    pcf_iptv_sess_change_triggers(sess, triggers);
    CHECK_INT(2, triggers->count);
    OpenAPI_list_free(triggers);

    /* the same data again, and the data with something else changed: the rules are the same, nothing is told */
    CHECK(!change_of(sess, UPDATE(OF_USER, RES_C1, CHANNEL("232.1.1.1", "FULLY_ALLOWED") ",\"b\":{\"multicastV4Addr\":\"232.1.1.2\",\"accStatus\":\"NO_ALLOWED\"}"), NULL));
    CHECK_INT(2, sess->iptv.rules.num_of_rule);

    /* a channel that the user may receive no more: the rule of the allowed channels goes (its value is NULL) */
    CHECK(change_of(sess, UPDATE(OF_USER, RES_C1, CHANNEL("232.1.1.1", "NO_ALLOWED")), &decision));
    CHECK_INT(1, sess->iptv.rules.num_of_rule);
    CHECK(decision && pcc_rule_of(decision, "iptv-allowed-1") && cJSON_IsNull(pcc_rule_of(decision, "iptv-allowed-1")));
    CHECK(decision && pcc_rule_of(decision, "iptv-notallowed-1") && cJSON_IsObject(pcc_rule_of(decision, "iptv-notallowed-1")));
    if (decision) cJSON_Delete(decision);

    /* a configuration of the group of the user comes in: its channel is allowed */
    CHECK(change_of(sess, UPDATE("\"interGroupId\":\"group-1\"", RES_C2, CHANNEL("232.9.9.9", "FULLY_ALLOWED")), &decision));
    CHECK_INT(2, sess->iptv.rules.num_of_rule);
    CHECK(decision && cJSON_IsObject(pcc_rule_of(decision, "iptv-allowed-1")));
    if (decision) cJSON_Delete(decision);

    /* the data of other users and groups, and of another DNN or S-NSSAI, is not for the session */
    CHECK(!change_of(sess, UPDATE("\"supi\":\"imsi-001010000000099\"", "http://udr.example/x/c3", CHANNEL("232.7.7.7", "FULLY_ALLOWED")), NULL));
    CHECK(!change_of(sess, UPDATE("\"interGroupId\":\"group-9\"", "http://udr.example/x/c4", CHANNEL("232.7.7.8", "FULLY_ALLOWED")), NULL));
    CHECK(!change_of(sess, UPDATE(OF_USER ",\"dnn\":\"other\"", "http://udr.example/x/c5", CHANNEL("232.7.7.9", "FULLY_ALLOWED")), NULL));
    CHECK(!change_of(sess, UPDATE(OF_USER ",\"snssai\":{\"sst\":2}", "http://udr.example/x/c6", CHANNEL("232.7.7.9", "FULLY_ALLOWED")), NULL));
    CHECK_INT(2, sess->iptv.rules.num_of_rule);

    /* a deletion has the resUri alone: the configurations that the session has under it are gone, and the rules with them */
    CHECK(change_of(sess, "{\"resUri\":\"" RES_C2 "\"}", &decision));
    CHECK_INT(1, sess->iptv.rules.num_of_rule);
    CHECK(decision && cJSON_IsNull(pcc_rule_of(decision, "iptv-allowed-1")));
    if (decision) cJSON_Delete(decision);
    CHECK(change_of(sess, "{\"resUri\":\"" RES_C1 "\"}", &decision));
    CHECK_INT(0, sess->iptv.rules.num_of_rule);
    CHECK(decision && cJSON_IsNull(pcc_rule_of(decision, "iptv-notallowed-1")));
    if (decision) cJSON_Delete(decision);
    CHECK(!change_of(sess, "{\"resUri\":\"" RES_C1 "\"}", NULL));
    pcf_sess_remove(sess);

    /* a session that is not established yet, and one without the WWC feature, are not told */
    sess = make_session("imsi-001010000000001", true);
    CHECK(!change_of(sess, UPDATE(OF_USER, RES_C1, CHANNEL("232.1.1.1", "FULLY_ALLOWED")), NULL));
    pcf_sess_remove(sess);
    sess = make_session("imsi-001010000000001", false);
    CHECK(!pcf_iptv_is_wanted(sess));
    CHECK(!change_of(sess, UPDATE(OF_USER, RES_C1, CHANNEL("232.1.1.1", "FULLY_ALLOWED")), NULL));
    pcf_sess_remove(sess);
}

/*
 * TS 29.512 V19.7.0 clause C.3.6.1: “receives the notification of the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15] applicable for a SUPI(s) and/or Internal Group Id(s) and/or DNN/S-NSSAI combination(s) during the PDU session modification, the PCF authorizes the Multicast Access Control information.”
 * TS 29.512 V19.7.0 clause C.3.3.2: “If the PCF fetches the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15], for each impacted PDU session, the PCF shall authorize a PCC rule as defined in Annex C.3.6.1 and provision it to the SMF in the HTTP POST message.”
 * A change that the UDR notifies while the response to the creation of the association is not sent yet (the configurations are
 * still fetched, or the registration at the BSF is made) is not dropped: the response has the rules of the information that
 * results, so the session does not start with the rules of an older fetch.
 */
static void test_notification_during_establishment_7f3fde23f542_0687bfce040f(void)
{
    pcf_sess_t *sess;
    OpenAPI_list_t *configs;
    OpenAPI_sm_policy_decision_t decision;
    OpenAPI_list_t *pcc_rules, *triggers;
    OpenAPI_lnode_t *node = NULL;
    cJSON *json;
    int i;

    /* the notification comes after the subscription and before the answer to the query: the fetched data is the older, the change goes over it */
    sess = make_session("imsi-001010000000001", true);
    CHECK(!change_of(sess, UPDATE(OF_USER, RES_C1, CHANNEL("232.1.1.1", "NO_ALLOWED")), NULL));
    CHECK(!change_of(sess, UPDATE(OF_USER, RES_C2, CHANNEL("232.2.2.2", "FULLY_ALLOWED")), NULL));
    configs = configs_from("[{\"supi\":\"imsi-001010000000001\",\"afAppId\":\"iptv\",\"resUri\":\"" RES_C1 "\","
            "\"multiAccCtrls\":{" CHANNEL("232.1.1.1", "FULLY_ALLOWED") "}}]");
    pcf_iptv_sess_add_configs(sess, configs);
    configs_free(configs);
    pcf_iptv_sess_make_rules(sess);

    /* 232.1.1.1 is not allowed any more, 232.2.2.2 is allowed: one rule of each kind, and the allowed rule is the one of 232.2.2.2 */
    CHECK_INT(2, sess->iptv.rules.num_of_rule);
    i = rule_index(&sess->iptv.rules, true, 0);
    CHECK(i >= 0 && sess->iptv.rules.rule[i].num_of_flow == 1 && strstr(sess->iptv.rules.rule[i].flow[0], "232.2.2.2"));
    i = rule_index(&sess->iptv.rules, false, 0);
    CHECK(i >= 0 && sess->iptv.rules.rule[i].num_of_flow == 1 && strstr(sess->iptv.rules.rule[i].flow[0], "232.1.1.1"));

    /* a change while the registration at the BSF is made, before the response: the rules are made again, nothing is sent */
    CHECK(!change_of(sess, "{\"resUri\":\"" RES_C2 "\"}", NULL));
    CHECK_INT(1, sess->iptv.rules.num_of_rule);
    CHECK(rule_index(&sess->iptv.rules, true, 0) < 0);

    /* the response to the creation gives the rules of the information that resulted */
    memset(&decision, 0, sizeof(decision));
    pcc_rules = OpenAPI_list_create();
    triggers = OpenAPI_list_create();
    pcf_iptv_sess_to_decision(sess, pcc_rules, &decision, triggers);
    CHECK_INT(1, pcc_rules->count);
    CHECK_INT(2, triggers->count);
    json = decision_json(&sess->iptv.rules, NULL);
    CHECK(json && cJSON_IsObject(pcc_rule_of(json, "iptv-notallowed-1")));
    if (json) cJSON_Delete(json);
    OpenAPI_list_for_each(pcc_rules, node) {
        OpenAPI_map_t *map = node->data;

        if (map->value)
            ogs_sbi_free_pcc_rule(map->value);
        ogs_free(map);
    }
    OpenAPI_list_free(pcc_rules);
    OpenAPI_list_free(triggers);
    ogs_sbi_decision_free_traffic_control(&decision);

    /* from now on the session is told, as before */
    CHECK(change_of(sess, UPDATE(OF_USER, RES_C3, CHANNEL("232.3.3.3", "FULLY_ALLOWED")), NULL));
    pcf_sess_remove(sess);

    /* a deletion before the answer to the query removes what that answer then returns */
    sess = make_session("imsi-001010000000001", true);
    CHECK(!change_of(sess, "{\"resUri\":\"" RES_C1 "\"}", NULL));
    configs = configs_from("[{\"supi\":\"imsi-001010000000001\",\"afAppId\":\"iptv\",\"resUri\":\"" RES_C1 "\","
            "\"multiAccCtrls\":{" CHANNEL("232.1.1.1", "FULLY_ALLOWED") "}}]");
    pcf_iptv_sess_add_configs(sess, configs);
    configs_free(configs);
    pcf_iptv_sess_make_rules(sess);
    CHECK_INT(0, sess->iptv.rules.num_of_rule);
    pcf_sess_remove(sess);
}

/*
 * TS 29.519 V19.9.0 clause 6.2.13.3.1: “ApplicationDataSubs | M | 1 | Identifies the subscription to notification of application data modification.”
 * TS 29.519 V19.9.0 clause 6.4.2.10: “URI provided by the NF service consumer indicating where to receive the subscribed notifications from the UDR.”
 * TS 29.519 V19.9.0 clause 6.4.2.12: “Indicate the type of application data.”
 * TS 29.519 V19.9.0 clause 6.3.4: “Notification of application data changes.”
 * The PCF subscribes once, when the first association that needs it is established (the next one tries again when the UDR did not
 * create it): a POST of an ApplicationDataSubs with the data filter of the IPTV data and the URI at which the PCF receives the
 * notifications; the notification comes as a POST with an array of ApplicationDataChangeNotif.
 */
static void test_subscription_0687bfce040f(void)
{
    pcf_sess_t *sess = make_session("imsi-001010000000001", true), *no_wwc = make_session("imsi-001010000000002", false);
    ogs_sbi_request_t *request = NULL;
    ogs_sbi_message_t parsed;
    char *uri = NULL;

    CHECK(!pcf_iptv_subs_needed(no_wwc));
    CHECK(!pcf_iptv_subs_is_active());
    CHECK(pcf_iptv_subs_needed(sess));
    CHECK(!pcf_iptv_subs_needed(sess));                 /* it is being made */
    pcf_iptv_subs_failed();
    CHECK(pcf_iptv_subs_needed(sess));                  /* the UDR did not create it: again */
    pcf_iptv_subs_done("http://udr.example/nudr-dr/v1/application-data/subs-to-notify/1");
    CHECK(pcf_iptv_subs_is_active());
    CHECK(!pcf_iptv_subs_needed(sess));

    uri = pcf_iptv_subs_notification_uri();
    CHECK(uri != NULL);
    if (uri) {
        CHECK(strstr(uri, "/npcf-callback/v1/application-data-notify") != NULL);
        ogs_free(uri);
    }

    request = pcf_nudr_dr_build_subscribe_iptv_config(sess, NULL);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("POST", request->h.method);
        CHECK_STR("nudr-dr", request->h.service.name);
        CHECK_STR("application-data", request->h.resource.component[0]);
        CHECK_STR("subs-to-notify", request->h.resource.component[1]);
        CHECK(request->http.content && strstr(request->http.content, "\"dataInd\":\"IPTV\""));
        CHECK(request->http.content && strstr(request->http.content, "/npcf-callback/v1/application-data-notify"));
        ogs_sbi_request_free(request);
    }

    /* the notification, as the UDR sends it, is read as the array of ApplicationDataChangeNotif */
    request = ogs_sbi_request_new();
    ogs_assert(request);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_strdup("/npcf-callback/v1/application-data-notify");
    request->http.content = ogs_strdup("[{\"resUri\":\"" RES_C1 "\"},{" "\"resUri\":\"" RES_C2 "\",\"iptvConfigData\":{" OF_USER
            ",\"afAppId\":\"iptv\",\"multiAccCtrls\":{" CHANNEL("232.1.1.1", "FULLY_ALLOWED") "}}}]");
    request->http.content_length = strlen(request->http.content);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
    CHECK_STR("npcf-callback", parsed.h.service.name);
    CHECK_STR("application-data-notify", parsed.h.resource.component[0]);
    CHECK(parsed.ApplicationDataChangeNotifList && parsed.ApplicationDataChangeNotifList->count == 2);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    pcf_sess_remove(no_wwc);
    pcf_sess_remove(sess);
    pcf_iptv_subs_final();
}

/*
 * TS 29.513 V19.7.0 clause 5.2.1: “the PCF invokes the Nudr_DataRepository_Query service operation to retrieve the stored IPTV configuration from the UDR” (case e33c72f39aa5)
 * The PCF of a PDU session whose SMF supports the WWC feature queries the UDR for the IPTV configuration: a GET on the IPTV
 * configuration data of the Nudr_DataRepository service, by the SUPI; without the feature it does not query. (The Multicast
 * Access Control information that the answer gives is turned into PCC rules by the tests above.)
 */
static void test_e33c72f39aa5_the_pcf_queries_the_udr_for_the_iptv_configuration_with_the_wwc_feature(void)
{
    pcf_sess_t *sess = make_session("imsi-001010000000003", true);
    ogs_sbi_request_t *request;

    CHECK(pcf_iptv_is_wanted(sess));
    CHECK_INT(PCF_IPTV_QUERY_SUPI, pcf_iptv_sess_next_query(sess));
    request = pcf_nudr_dr_build_query_iptv_config(sess, (void *)(intptr_t)PCF_IPTV_QUERY_SUPI);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("GET", request->h.method);
        CHECK_STR("nudr-dr", request->h.service.name);
        CHECK_STR("iptvConfigData", request->h.resource.component[1]);
        CHECK_STR("imsi-001010000000003", ogs_sbi_header_get(request->http.params, "supis"));
        ogs_sbi_request_free(request);
    }
    pcf_sess_remove(sess);

    sess = make_session("imsi-001010000000004", false);
    CHECK(!pcf_iptv_is_wanted(sess));
    pcf_sess_remove(sess);
}

/* The answer that the PCF gives, as the server of the SBI is told it */
static int reply_status;
static char *reply_content;

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_send_response(ogs_sbi_stream_t *stream, int status);

/* a status without a body, as 204 */
bool __wrap_ogs_sbi_send_response(ogs_sbi_stream_t *stream, int status)
{
    (void)stream;
    if (reply_content) {
        ogs_free(reply_content);
        reply_content = NULL;
    }
    reply_status = status;
    return true;
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    (void)stream;
    if (reply_content)
        ogs_free(reply_content);
    reply_status = response->status;
    reply_content = response->http.content ? ogs_strdup(response->http.content) : NULL;
    ogs_sbi_response_free(response);
    return true;
}

/*
 * TS 29.512 V19.8.0 clause 4.2.4.2: “An empty SmPolicyDecision data structure is included in the "200 OK" response when the PCF decides not to update policies.”
 * An update of the SM policy association that changes no policy is answered with 200 and an empty SmPolicyDecision, and not with 204.
 */
static void test_an_update_without_new_policies_is_answered_with_an_empty_decision(void)
{
    pcf_sess_t *sess = make_session("imsi-001010000000011", true);
    int dummy_stream = 0;
    ogs_sbi_message_t message;
    cJSON *item = cJSON_Parse("{}"), *body;

    CHECK(item != NULL);
    memset(&message, 0, sizeof(message));
    message.SmPolicyUpdateContextData = OpenAPI_sm_policy_update_context_data_parseFromJSON(item);
    cJSON_Delete(item);
    CHECK(message.SmPolicyUpdateContextData != NULL);

    reply_status = 0;
    CHECK(pcf_npcf_smpolicycontrol_handle_update(sess, (ogs_sbi_stream_t *)&dummy_stream, &message, NULL));
    CHECK(reply_status == OGS_SBI_HTTP_STATUS_OK);
    body = reply_content ? cJSON_Parse(reply_content) : NULL;
    CHECK(cJSON_IsObject(body) && !body->child);
    cJSON_Delete(body);

    OpenAPI_sm_policy_update_context_data_free(message.SmPolicyUpdateContextData);
    pcf_sess_remove(sess);
}

int main(void)
{
    char dir[] = "/tmp/pcf-iptv-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "pcf-iptv", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/pcf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\npcf:\n  sbi:\n    server:\n      - address: 127.0.0.13\n        port: 7777\n"
          "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    if (ogs_app_parse_local_conf("pcf") != OGS_OK) {
        fprintf(stderr, "FAIL: the local configuration is not accepted\n");
        return 2;
    }
    ogs_local_conf()->time.message.duration = ogs_time_from_msec(10000);
    ogs_sbi_context_init(OpenAPI_nf_type_PCF);
    ogs_sbi_message_init(32, 32);
    pcf_context_init();
    if (ogs_sbi_context_parse_config("pcf", "nrf", "scp") != OGS_OK || pcf_context_parse_config() != OGS_OK) {
        fprintf(stderr, "FAIL: the PCF configuration is not accepted\n");
        return 2;
    }

    test_rules_619770dd815c_de53adca5fd8();
    test_traffic_control_e2f2aed58394_f5f5372ff6e1();
    test_conflicting_entries();
    test_entries();
    test_many_channels();
    test_removed_rules();
    test_fetch_09df40b7b66a();
    test_e33c72f39aa5_the_pcf_queries_the_udr_for_the_iptv_configuration_with_the_wwc_feature();
    test_rules_of_the_session_619770dd815c();
    test_reports_30970a21aa0e_a3215d6fdbca_24e8a3c3fc24_609d84cfb49f_0ea970d349a4();
    test_refused_reports_dbe478b01730();
    test_notification_7f3fde23f542();
    test_notification_during_establishment_7f3fde23f542_0687bfce040f();
    test_subscription_0687bfce040f();
    test_an_update_without_new_policies_is_answered_with_an_empty_decision();

    pcf_context_final();
    ogs_sbi_context_final();
    printf("pcf-iptv: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
