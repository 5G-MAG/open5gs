/*
 * Unit tests of the MBS policy control of the PCF (src/pcf/mbs-policy.c): the MBS Policy Association service
 * operations of TS 29.537 clause 5.2.2 and the MBS policy derivation of TS 29.513 clause 7.5.2. They need no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test pcf-mbs-policy`. A test carries the
 * board case id of the sentence it checks in its name.
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "mbs-policy.h"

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

#define SESSION "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}"
#define FLOW "\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 224.0.0.1 5004\"]"

static OpenAPI_mbs_policy_ctxt_data_t *ctxt(const char *json)
{
    cJSON *item = cJSON_Parse(json);
    OpenAPI_mbs_policy_ctxt_data_t *data;

    if (!item) {
        fprintf(stderr, "bad test JSON: %s\n", json);
        exit(2);
    }
    data = OpenAPI_mbs_policy_ctxt_data_parseFromJSON(item);
    cJSON_Delete(item);
    if (!data) {
        fprintf(stderr, "test JSON is not an MbsPolicyCtxtData: %s\n", json);
        exit(2);
    }
    return data;
}

static OpenAPI_mbs_policy_ctxt_data_update_t *update_req(const char *json)
{
    cJSON *item = cJSON_Parse(json);
    OpenAPI_mbs_policy_ctxt_data_update_t *data;

    if (!item) exit(2);
    data = OpenAPI_mbs_policy_ctxt_data_update_parseFromJSON(item);
    cJSON_Delete(item);
    if (!data) exit(2);
    return data;
}

static void *map_get(OpenAPI_list_t *list, const char *key)
{
    OpenAPI_lnode_t *node;

    if (!list) return NULL;
    OpenAPI_list_for_each(list, node) {
        OpenAPI_map_t *kv = node->data;
        if (kv->key && !strcmp(kv->key, key)) return kv;
    }
    return NULL;
}

static int map_count(OpenAPI_list_t *list) { return list ? list->count : 0; }

/* The single MBS PCC rule of a decision and the MBS QoS decision it refers to */
static OpenAPI_mbs_pcc_rule_t *first_rule(OpenAPI_mbs_policy_decision_t *d, char **key)
{
    OpenAPI_map_t *kv;

    if (!d || !d->mbs_pcc_rules || !d->mbs_pcc_rules->count) return NULL;
    kv = d->mbs_pcc_rules->first->data;
    if (key) *key = kv->key;
    return kv->value;
}

static OpenAPI_mbs_qos_dec_t *qos_of(OpenAPI_mbs_policy_decision_t *d, OpenAPI_mbs_pcc_rule_t *rule)
{
    OpenAPI_map_t *kv;

    if (!d || !rule || !rule->ref_mbs_qos_dec || !rule->ref_mbs_qos_dec->count) return NULL;
    kv = map_get(d->mbs_qos_decs, rule->ref_mbs_qos_dec->first->data);
    return kv ? kv->value : NULL;
}

static uint64_t bps(const char *s) { return s ? ogs_sbi_bitrate_from_string((char *)s) : 0; }

static pcf_mbs_policy_t *create_ok(const char *json, pcf_mbs_answer_t *answer)
{
    OpenAPI_mbs_policy_ctxt_data_t *req = ctxt(json);

    memset(answer, 0, sizeof(*answer));
    pcf_mbs_policy_create(req, answer);
    OpenAPI_mbs_policy_ctxt_data_free(req);
    return answer->policy;
}

static void create_fails(const char *json, int status, const char *cause)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_policy_ctxt_data_t *req = ctxt(json);

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_create(req, &answer);
    OpenAPI_mbs_policy_ctxt_data_free(req);
    CHECK_INT(status, answer.status);
    CHECK(answer.cause != NULL);
    if (answer.cause) CHECK_STR(cause, answer.cause);
    CHECK(answer.data == NULL);
    pcf_mbs_answer_clear(&answer);
}

/* An audio component: TS 29.513 V19.7.0 clause 7.5.2 table 7.5.2-1 */
#define AUDIO_COMP(num, bw) \
    "\"" #num "\":{\"mbsMedCompNum\":" #num "," FLOW ",\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\",\"maxReqMbsBwDl\":\"" bw "\"}}"

/*
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “the PCF shall then perform MBS policy authorization based on the received MBS Service Information, the operator policies that are pre-configured at the PCF and the MBS Session policy control data retrieved from the UDR, if any;” (case ee7638a3f1a9)
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “if MBS policy authorization is successful, the PCF shall derive the required MBS policies (e.g., QoS parameters) and determine whether they are allowed or not;” (case 284a7608beb6)
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “the PCF shall store the generated MBS policies for the MBS session together with the corresponding MBS session ID, and if the "AreaSessPolicy" feature is supported and the MBS session is an instance of a location-dependent MBS service, the corresponding Area Session Policy ID; and” (case d5fba81c1b4a)
 * The 201 Created body is MbsPolicyData with the input in mbsPolicyCtxtData and the Policy Decision in mbsPolicies.
 */
static void test_create_derives_and_stores_ee7638a3f1a9(void)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_policy_t *policy;
    OpenAPI_mbs_pcc_rule_t *rule;
    OpenAPI_mbs_qos_dec_t *qos;
    OpenAPI_map_t *kv;
    char *key = NULL;

    policy = create_ok("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{" AUDIO_COMP(1, "2 Mbps") "}}}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(policy != NULL);
    CHECK(answer.data != NULL);
    if (!policy || !answer.data) { pcf_mbs_answer_clear(&answer); return; }

    CHECK(policy->id != NULL);
    CHECK(pcf_mbs_policy_find(policy->id) == policy);
    CHECK(answer.data->mbs_policy_ctxt_data != NULL);
    CHECK(answer.data->mbs_policy_ctxt_data->mbs_session_id != NULL);
    CHECK(answer.data->mbs_policies != NULL);

    rule = first_rule(answer.data->mbs_policies, &key);
    CHECK(rule != NULL);
    if (rule) {
        /* TS 29.537 V19.4.0 clause 5.2.3.2.2: “The corresponding map key shall be set to the value of the "mbsPccRuleId" attribute of the MbsPccRule data structure.” */
        CHECK_STR(key, rule->mbs_pcc_rule_id);
        CHECK(rule->mbs_dl_ip_flow_info && rule->mbs_dl_ip_flow_info->count == 1);
        qos = qos_of(answer.data->mbs_policies, rule);
        CHECK(qos != NULL);
        if (qos) {
            CHECK(qos->is__5qi);
            CHECK_INT(1, qos->_5qi);                       /* audio: 5QI 1 (table 7.5.2-1) */
            CHECK_INT(2000000, bps(qos->mbr_dl));          /* maxReqMbsBwDl */
            CHECK(qos->arp != NULL);
        }
    }
    kv = map_get(answer.data->mbs_policies->mbs_qos_decs, rule && rule->ref_mbs_qos_dec->first ?
            rule->ref_mbs_qos_dec->first->data : "-");
    CHECK(kv != NULL);

    CHECK(pcf_mbs_policy_find_by_session(policy->session_key) == policy);
    pcf_mbs_answer_clear(&answer);
    pcf_mbs_policy_delete(policy->id, &answer);
    pcf_mbs_answer_clear(&answer);
}

/*
 * TS 29.513 V19.7.0 clause 7.5.2: “from an MB-SMF that interacts with the PCF via the Npcf_MBSPolicyControl service.” (case d0eee2044f2f)
 * TS 29.513 V19.7.0 clause 7.5.2: “NOTE 5: Authorized Guaranteed Data Rate DL shall not be derived for non-GBR 5QI values.” (case 6aa079b5f910)
 * Table 7.5.2-1 for the 5QI: audio 5QI 1, video 5QI 2, a mbsQoSReq 5qi as given, anything else 5QI 9.
 */
static void test_derivation_5qi_and_rates_b8049c4f6eb6(void)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_policy_t *policy;
    OpenAPI_mbs_qos_dec_t *qos;
    OpenAPI_mbs_pcc_rule_t *rule;

    /* video, GBR 5QI 2: the maximum rate is maxReqMbsBwDl, the guaranteed rate minReqMbsBwDl */
    policy = create_ok("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW
            ",\"mbsMediaInfo\":{\"mbsMedType\":\"VIDEO\",\"maxReqMbsBwDl\":\"5 Mbps\",\"minReqMbsBwDl\":\"3 Mbps\"}}}}}", &answer);
    CHECK(policy != NULL);
    rule = policy ? first_rule(answer.data->mbs_policies, NULL) : NULL;
    qos = qos_of(policy ? answer.data->mbs_policies : NULL, rule);
    CHECK(qos != NULL);
    if (qos) {
        CHECK_INT(2, qos->_5qi);
        CHECK_INT(5000000, bps(qos->mbr_dl));
        CHECK_INT(3000000, bps(qos->gbr_dl));
    }
    if (policy) { pcf_mbs_answer_clear(&answer); pcf_mbs_policy_delete(policy->id, &answer); }
    pcf_mbs_answer_clear(&answer);

    /* a GBR 5QI without minReqMbsBwDl: the guaranteed rate is the maximum rate (table 7.5.2-1) */
    policy = create_ok("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{" AUDIO_COMP(1, "1 Mbps") "}}}", &answer);
    rule = policy ? first_rule(answer.data->mbs_policies, NULL) : NULL;
    qos = qos_of(policy ? answer.data->mbs_policies : NULL, rule);
    CHECK(qos != NULL);
    if (qos) CHECK_INT(1000000, bps(qos->gbr_dl));
    if (policy) { pcf_mbs_answer_clear(&answer); pcf_mbs_policy_delete(policy->id, &answer); }
    pcf_mbs_answer_clear(&answer);

    /* mbsQosReq with a non-GBR 5QI and a guarBitRate: no guaranteed rate is derived (NOTE 5) */
    policy = create_ok("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW
            ",\"mbsQoSReq\":{\"5qi\":9,\"maxBitRate\":\"4 Mbps\",\"guarBitRate\":\"2 Mbps\"}}}}}", &answer);
    rule = policy ? first_rule(answer.data->mbs_policies, NULL) : NULL;
    qos = qos_of(policy ? answer.data->mbs_policies : NULL, rule);
    CHECK(qos != NULL);
    if (qos) {
        CHECK_INT(9, qos->_5qi);
        CHECK_INT(4000000, bps(qos->mbr_dl));
        CHECK(qos->gbr_dl == NULL);
    }
    if (policy) { pcf_mbs_answer_clear(&answer); pcf_mbs_policy_delete(policy->id, &answer); }
    pcf_mbs_answer_clear(&answer);

    /* a component with a QoS reference only: the operator's values (5QI of qosRef, default maximum rate) */
    policy = create_ok("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW
            ",\"qosRef\":\"ref1\"}}}}", &answer);
    rule = policy ? first_rule(answer.data->mbs_policies, NULL) : NULL;
    qos = qos_of(policy ? answer.data->mbs_policies : NULL, rule);
    CHECK(qos != NULL);
    if (qos) {
        CHECK_INT(pcf_mbs_config()->qi_qos_ref, qos->_5qi);
        CHECK_INT((long)pcf_mbs_config()->default_max_bitrate, (long)bps(qos->mbr_dl));
    }
    if (policy) { pcf_mbs_answer_clear(&answer); pcf_mbs_policy_delete(policy->id, &answer); }
    pcf_mbs_answer_clear(&answer);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.3.1.1: “The authorized Allocation and Retention Priority for the MBS service data flow, consisting of the priority level, the pre-emption capability and the pre-emption vulnerability.” (case fa4e18da8d66)
 * The value is the reqMbsArp of the request when it has one (TS 29.513 V19.7.0 clause 7.5.2: “ARP:= reqMbsArp value;”), the operator's ARP otherwise.
 */
static void test_derivation_arp_fa4e18da8d66(void)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_policy_t *policy;
    OpenAPI_mbs_qos_dec_t *qos;
    OpenAPI_mbs_pcc_rule_t *rule;

    policy = create_ok("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW
            ",\"mbsQoSReq\":{\"5qi\":9,\"maxBitRate\":\"1 Mbps\",\"reqMbsArp\":{\"priorityLevel\":3,"
            "\"preemptCap\":\"MAY_PREEMPT\",\"preemptVuln\":\"PREEMPTABLE\"}}}}}}", &answer);
    rule = policy ? first_rule(answer.data->mbs_policies, NULL) : NULL;
    qos = qos_of(policy ? answer.data->mbs_policies : NULL, rule);
    CHECK(qos && qos->arp);
    if (qos && qos->arp) {
        CHECK_INT(3, qos->arp->priority_level);
        CHECK_INT(OpenAPI_preemption_capability_MAY_PREEMPT, qos->arp->preempt_cap);
        CHECK_INT(OpenAPI_preemption_vulnerability_PREEMPTABLE, qos->arp->preempt_vuln);
    }
    if (policy) { pcf_mbs_answer_clear(&answer); pcf_mbs_policy_delete(policy->id, &answer); }
    pcf_mbs_answer_clear(&answer);

    policy = create_ok("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{" AUDIO_COMP(1, "1 Mbps") "}}}", &answer);
    rule = policy ? first_rule(answer.data->mbs_policies, NULL) : NULL;
    qos = qos_of(policy ? answer.data->mbs_policies : NULL, rule);
    CHECK(qos && qos->arp);
    if (qos && qos->arp) CHECK_INT(pcf_mbs_config()->arp_priority_level, qos->arp->priority_level);
    if (policy) { pcf_mbs_answer_clear(&answer); pcf_mbs_policy_delete(policy->id, &answer); }
    pcf_mbs_answer_clear(&answer);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “if MBS Service Information is provided but is invalid, incorrect or insufficient for the PCF to perform MBS policy authorization, the PCF shall reject the request with an HTTP "400 Bad Request" response message including the ProblemDetails data structure with the "cause" attribute set to "INVALID_MBS_SERVICE_INFO";” (case eca89b394327)
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “if MBS Service Information is provided, but the MBS IP flow(s) description provided within the MBS Service Information cannot be handled by the PCF because the restrictions defined in clause 5.3.8 of 3GPP TS 29.214 [19] are not respected, the PCF shall reject the request with an HTTP "400 Bad Request" status code including the ProblemDetails data structure with the "cause" attribute set to "FILTER_RESTRICTIONS_NOT_RESPECTED";” (case a78a2b764076)
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “if from an application level point of view, the provided set of input parameters is incomplete, erroneous or missing necessary information for the PCF to perform MBS policy control, the PCF shall reject the request with an HTTP "400 Bad Request" response message including the ProblemDetails data structure with the "cause" attribute set to "ERROR_INPUT_PARAMETERS";” (case 90fbe40154a1)
 */
static void test_create_rejections_400_eca89b394327(void)
{
    /* no media component: insufficient */
    create_fails("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{}}}", OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            "INVALID_MBS_SERVICE_INFO");
    /* a component with nothing to derive the QoS from: insufficient */
    create_fails("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW "}}}}",
            OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MBS_SERVICE_INFO");
    /* a map key that is not the component number: incorrect */
    create_fails("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{\"7\":{\"mbsMedCompNum\":1," FLOW
            ",\"qosRef\":\"r\"}}}}", OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MBS_SERVICE_INFO");
    /* a flow description that is not a permit out filter (TS 29.214 clause 5.3.8) */
    create_fails("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,"
            "\"mbsFlowDescs\":[\"permit in 17 from 10.0.0.1 to 224.0.0.1 5004\"],\"qosRef\":\"r\"}}}}",
            OGS_SBI_HTTP_STATUS_BAD_REQUEST, "FILTER_RESTRICTIONS_NOT_RESPECTED");
    create_fails("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,"
            "\"mbsFlowDescs\":[\"this is not a filter\"],\"qosRef\":\"r\"}}}}",
            OGS_SBI_HTTP_STATUS_BAD_REQUEST, "FILTER_RESTRICTIONS_NOT_RESPECTED");
    /* an MBS Session ID with neither a TMGI nor a source specific multicast address: erroneous input */
    create_fails("{\"mbsSessionId\":{}}", OGS_SBI_HTTP_STATUS_BAD_REQUEST, "ERROR_INPUT_PARAMETERS");

    /* a body that lacks mbsSessionId altogether does not parse; the Create and the Update of an association answer it with
     * the cause of incomplete input, and no other request of the PCF is given that cause */
    CHECK_STR("ERROR_INPUT_PARAMETERS", pcf_mbs_unparsed_cause("POST", "/npcf-mbspolicycontrol/v1/mbs-policies"));
    CHECK_STR("ERROR_INPUT_PARAMETERS", pcf_mbs_unparsed_cause("POST", "/npcf-mbspolicycontrol/v1/mbs-policies/1/update"));
    CHECK(pcf_mbs_unparsed_cause("PATCH", "/npcf-mbspolicycontrol/v1/mbs-policies/1") == NULL);
    CHECK(pcf_mbs_unparsed_cause("POST", "/npcf-mbspolicyauth/v1/contexts") == NULL);
    CHECK(pcf_mbs_unparsed_cause("DELETE", "/npcf-mbspolicycontrol/v1/mbs-policies/1") == NULL);
    CHECK(pcf_mbs_unparsed_cause("POST", "/npcf-am-policy-control/v1/policies") == NULL);
    CHECK(pcf_mbs_unparsed_cause(NULL, NULL) == NULL);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “if MBS Service Information is provided but is not authorized, the PCF shall reject the request with an HTTP "403 Forbidden" status code including the MbsExtProblemDetails data structure that shall contain:” (case 403 not authorized)
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “if the PCF denies the creation of the "Individual MBS Policy" resource based on local configuration and/or operator policies, the PCF shall reject the request within an HTTP "403 Forbidden" status code including the "cause" attribute of the ProblemDetails data structure set to "MBS_POLICY_CONTEXT_DENIED".” (case e7c15ec621f0)
 * The acceptable set (accMaxMbsBw) is the operator ceiling.
 */
static void test_create_rejections_403_e7c15ec621f0(void)
{
    pcf_mbs_config_t saved = *pcf_mbs_config();
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_policy_ctxt_data_t *req;
    cJSON *member;

    pcf_mbs_config()->max_bitrate = 3000000;
    req = ctxt("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{" AUDIO_COMP(1, "5 Mbps") "}}}");
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_create(req, &answer);
    OpenAPI_mbs_policy_ctxt_data_free(req);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK(answer.cause && !strcmp(answer.cause, "MBS_SERVICE_INFO_NOT_AUTHORIZED"));
    CHECK(answer.policy == NULL);
    CHECK(answer.acceptable != NULL);
    member = answer.acceptable ? cJSON_GetObjectItemCaseSensitive(answer.acceptable, "accMaxMbsBw") : NULL;
    CHECK(member && cJSON_IsString(member));
    if (member && cJSON_IsString(member)) CHECK_INT(3000000, bps(member->valuestring));
    pcf_mbs_answer_clear(&answer);
    *pcf_mbs_config() = saved;
    pcf_mbs_config()->session_ambr = saved.session_ambr;

    pcf_mbs_config()->deny = true;
    create_fails("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{" AUDIO_COMP(1, "1 Mbps") "}}}",
            OGS_SBI_HTTP_STATUS_FORBIDDEN, "MBS_POLICY_CONTEXT_DENIED");
    pcf_mbs_config()->deny = false;
}

/*
 * TS 29.537 V19.4.0 clause 5.2.2.3.2: “if updated MBS policies are derived and allowed, the PCF shall store the generated updated MBS policies for the MBS session together with the corresponding MBS session ID; and” (case 9c1802dedae5)
 * TS 29.537 V19.4.0 clause 5.2.2.3.2: “respond to the NF service consumer with an HTTP "200 OK" status code with the response body including the MbsPolicyData data structure that shall contain:” (case 200 OK)
 * TS 29.537 V19.4.0 clause 5.2.3.2.2: “For removing a previously provisioned MBS PCC rule, the corresponding map entry value shall be set to "NULL" and map key to the value of the "mbsPccRuleId" attribute of the MbsPccRule data structure representing the targeted MBS PCC rule.” (case eebfb7bae525)
 */
static void test_update_changes_and_removes_39009dd066ee(void)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_policy_t *policy;
    OpenAPI_mbs_policy_ctxt_data_update_t *up;
    OpenAPI_map_t *kv;
    OpenAPI_mbs_pcc_rule_t *rule;
    OpenAPI_mbs_qos_dec_t *qos;
    char *id, *rule_key;

    policy = create_ok("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{" AUDIO_COMP(1, "1 Mbps") "," AUDIO_COMP(2, "2 Mbps") "}}}", &answer);
    CHECK(policy != NULL);
    if (!policy) { pcf_mbs_answer_clear(&answer); return; }
    CHECK_INT(2, map_count(answer.data->mbs_policies->mbs_pcc_rules));
    id = ogs_strdup(policy->id);
    pcf_mbs_answer_clear(&answer);

    /* component 1 gets 4 Mbps, component 2 goes away */
    up = update_req("{\"mbsServInfo\":{\"mbsMediaComps\":{" AUDIO_COMP(1, "4 Mbps") "}},\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}");
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_update(id, up, &answer);
    OpenAPI_mbs_policy_ctxt_data_update_free(up);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.cause == NULL);
    CHECK(answer.data && answer.data->mbs_policy_ctxt_data && answer.data->mbs_policy_ctxt_data->mbs_serv_info);
    CHECK(answer.data && answer.data->mbs_policies);
    if (answer.data && answer.data->mbs_policies) {
        OpenAPI_lnode_t *node;
        int nulls = 0, values = 0;

        OpenAPI_list_for_each(answer.data->mbs_policies->mbs_pcc_rules, node) {
            kv = node->data;
            if (kv->value) values++; else nulls++;
        }
        CHECK_INT(1, nulls);        /* the rule of component 2 is removed */
        CHECK_INT(1, values);       /* the rule of component 1 is provisioned again with the new rate */
        rule = NULL; rule_key = NULL;
        OpenAPI_list_for_each(answer.data->mbs_policies->mbs_pcc_rules, node) {
            kv = node->data;
            if (kv->value) { rule = kv->value; rule_key = kv->key; }
        }
        CHECK(rule && rule_key && !strcmp(rule_key, rule->mbs_pcc_rule_id));
        qos = qos_of(answer.data->mbs_policies, rule);
        CHECK(qos != NULL);
        if (qos) CHECK_INT(4000000, bps(qos->mbr_dl));
    }
    pcf_mbs_answer_clear(&answer);

    /* an update that changes nothing provisions nothing */
    up = update_req("{\"mbsServInfo\":{\"mbsMediaComps\":{" AUDIO_COMP(1, "4 Mbps") "}}}");
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_update(id, up, &answer);
    OpenAPI_mbs_policy_ctxt_data_update_free(up);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && (!answer.data->mbs_policies || !map_count(answer.data->mbs_policies->mbs_pcc_rules)));
    pcf_mbs_answer_clear(&answer);

    /* an update with an invalid service information is refused and leaves the association as it was */
    up = update_req("{\"mbsServInfo\":{\"mbsMediaComps\":{}}}");
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_update(id, up, &answer);
    OpenAPI_mbs_policy_ctxt_data_update_free(up);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK(answer.cause && !strcmp(answer.cause, "INVALID_MBS_SERVICE_INFO"));
    pcf_mbs_answer_clear(&answer);

    pcf_mbs_policy_delete(id, &answer);
    pcf_mbs_answer_clear(&answer);
    ogs_free(id);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.2.3.2: “if the targeted "Individual MBS Policy" resource does not exist, the PCF shall reject the request with an HTTP "404 Not Found" status code including the ProblemDetails data structure with the "cause" attribute set to "MBS_POLICY_ASSOCIATION_NOT_FOUND".” (case 4250fa98b225)
 * TS 29.537 V19.4.0 clause 5.2.2.4.2: “the PCF shall respond to the NF service consumer (e.g., MB-SMF) with an HTTP "204 No Content" status code.” (case d52e25e5f31f)
 * A deletion of a resource that does not exist: TS 29.537 V19.4.0 clause 5.2.2.4.2: “If the targeted "Individual MBS Policy" resource does not exist, the PCF shall reject the request with an HTTP "404 Not Found" status code including the ProblemDetails data structure with the "cause" attribute set to "MBS_POLICY_ASSOCIATION_NOT_FOUND".”
 */
static void test_update_delete_not_found_4250fa98b225(void)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_policy_t *policy;
    OpenAPI_mbs_policy_ctxt_data_update_t *up;
    char *id;

    up = update_req("{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}");
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_update("no-such-policy", up, &answer);
    OpenAPI_mbs_policy_ctxt_data_update_free(up);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    CHECK(answer.cause && !strcmp(answer.cause, "MBS_POLICY_ASSOCIATION_NOT_FOUND"));
    pcf_mbs_answer_clear(&answer);

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_delete("no-such-policy", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    CHECK(answer.cause && !strcmp(answer.cause, "MBS_POLICY_ASSOCIATION_NOT_FOUND"));
    pcf_mbs_answer_clear(&answer);

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_get("no-such-policy", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    pcf_mbs_answer_clear(&answer);

    policy = create_ok("{" SESSION "}", &answer);
    CHECK(policy != NULL);
    id = policy ? ogs_strdup(policy->id) : NULL;
    pcf_mbs_answer_clear(&answer);
    if (!id) return;

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_get(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->mbs_policy_ctxt_data);
    pcf_mbs_answer_clear(&answer);

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_delete(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, answer.status);
    CHECK(answer.cause == NULL);
    CHECK(pcf_mbs_policy_find(id) == NULL);
    pcf_mbs_answer_clear(&answer);

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_delete(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    pcf_mbs_answer_clear(&answer);
    ogs_free(id);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “otherwise, when MBS Service Information is not present within the "mbsServInfo" attribute and the PCF has previously derived the necessary MBS policies for the MBS session using the procedure defined in clause 5.3.2.2, the PCF shall provide these MBS policies in the response message returned to the NF service consumer (e.g., MB-SMF) as described below;” (case 25fb42268d40)
 * (the policies are those that an MBS Application Session Context left for the MBS session), and a Create without service information and without such policies provisions none.
 */
static void test_create_without_service_info_25fb42268d40(void)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_policy_t *policy;
    OpenAPI_mbs_policy_decision_t *decision = NULL;
    OpenAPI_mbs_policy_ctxt_data_t *req;
    OpenAPI_mbs_service_info_t *info;
    cJSON *item;
    char *key;

    policy = create_ok("{" SESSION "}", &answer);
    CHECK(policy != NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(answer.data && answer.data->mbs_policies == NULL);
    if (policy) {
        char *id = ogs_strdup(policy->id);
        pcf_mbs_answer_clear(&answer);
        pcf_mbs_policy_delete(id, &answer);
        ogs_free(id);
    }
    pcf_mbs_answer_clear(&answer);

    /* what an MBS Application Session Context derived for the session */
    item = cJSON_Parse("{\"mbsMediaComps\":{" AUDIO_COMP(1, "2 Mbps") "}}");
    info = OpenAPI_mbs_service_info_parseFromJSON(item);
    cJSON_Delete(item);
    CHECK(info != NULL);
    CHECK_INT(PCF_MBS_OK, pcf_mbs_policy_authorize(info, NULL, &decision, NULL));
    OpenAPI_mbs_service_info_free(info);
    CHECK(decision != NULL);

    req = ctxt("{" SESSION "}");
    key = pcf_mbs_session_key(req->mbs_session_id, false, 0);
    pcf_mbs_authorized_decision_set(key, decision);
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_create(req, &answer);
    OpenAPI_mbs_policy_ctxt_data_free(req);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(answer.data && answer.data->mbs_policies);
    if (answer.data && answer.data->mbs_policies) {
        OpenAPI_mbs_pcc_rule_t *rule = first_rule(answer.data->mbs_policies, NULL);
        OpenAPI_mbs_qos_dec_t *qos = qos_of(answer.data->mbs_policies, rule);
        CHECK(qos != NULL);
        if (qos) CHECK_INT(2000000, bps(qos->mbr_dl));
    }
    if (answer.policy) {
        char *id = ogs_strdup(answer.policy->id);
        pcf_mbs_answer_clear(&answer);
        pcf_mbs_policy_delete(id, &answer);
        ogs_free(id);
    }
    pcf_mbs_answer_clear(&answer);
    pcf_mbs_authorized_decision_set(key, NULL);
    ogs_free(key);
}

/*
 * TS 29.537 V19.4.0 clause 6.1.8: “They shall be negotiated using the extensibility mechanism defined in clause 6.6 of 3GPP TS 29.500 [4].” (case 1b2ece09d0b4)
 * The PCF answers with the features that it supports out of those of the request: AreaSessPolicy (feature 1) is supported, 5MBS2 (feature 2) is not yet.
 */
static void test_feature_negotiation_1b2ece09d0b4(void)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_policy_t *policy;
    char *id;

    policy = create_ok("{" SESSION ",\"suppFeat\":\"3\"}", &answer);
    CHECK(policy != NULL);
    CHECK(answer.data && answer.data->supp_feat != NULL);
    if (answer.data && answer.data->supp_feat) CHECK_STR("1", answer.data->supp_feat);
    id = policy ? ogs_strdup(policy->id) : NULL;
    pcf_mbs_answer_clear(&answer);
    if (id) { pcf_mbs_policy_delete(id, &answer); pcf_mbs_answer_clear(&answer); ogs_free(id); }

    /* no features in the request: none in the response */
    policy = create_ok("{" SESSION "}", &answer);
    CHECK(policy != NULL);
    CHECK(answer.data && answer.data->supp_feat == NULL);
    id = policy ? ogs_strdup(policy->id) : NULL;
    pcf_mbs_answer_clear(&answer);
    if (id) { pcf_mbs_policy_delete(id, &answer); pcf_mbs_answer_clear(&answer); ogs_free(id); }
}

int main(void)
{
    char dir[] = "/tmp/pcf-mbs-policy-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "pcf-mbs-policy", "-c", path, NULL };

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

    pcf_mbs_policy_init();

    test_create_derives_and_stores_ee7638a3f1a9();
    test_derivation_5qi_and_rates_b8049c4f6eb6();
    test_derivation_arp_fa4e18da8d66();
    test_create_rejections_400_eca89b394327();
    test_create_rejections_403_e7c15ec621f0();
    test_update_changes_and_removes_39009dd066ee();
    test_update_delete_not_found_4250fa98b225();
    test_create_without_service_info_25fb42268d40();
    test_feature_negotiation_1b2ece09d0b4();

    pcf_mbs_policy_final();
    printf("pcf-mbs-policy: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
