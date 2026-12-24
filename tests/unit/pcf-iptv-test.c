/*
 * Unit test of the IPTV service of the PCF (src/pcf/iptv.c): the PCC rules that the Multicast Access Control information of the UDR
 * becomes (TS 29.512 V19.7.0 clause C.3.6.1). The functions need no peer.
 * Cases of board 84: 619770dd815c, de53adca5fd8, e2f2aed58394 and f5f5372ff6e1. Runs on its own with `meson test pcf-iptv`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "iptv.h"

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
    fputs("logger:\n  level: error\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);

    test_rules_619770dd815c_de53adca5fd8();
    test_traffic_control_e2f2aed58394_f5f5372ff6e1();
    test_conflicting_entries();
    test_entries();
    test_many_channels();
    test_removed_rules();

    ogs_sbi_message_final();
    printf("pcf-iptv: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
