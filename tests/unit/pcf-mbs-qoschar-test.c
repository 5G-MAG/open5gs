/*
 * Unit tests of the explicitly signalled MBS QoS characteristics that the PCF provisions for a dynamically assigned 5QI, of
 * the values that it gives a standardized 5QI instead of those of the table, and of the ARP that it gives a reservation
 * priority (src/pcf/mbs-policy.c, the pcf.mbsPolicy.qosChar, qosOverride and sdfResPrio sections of pcf.yaml). They need no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test pcf-mbs-qoschar`. A test carries the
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

/* The characteristics of two dynamically assigned 5QIs: 130 is a GBR one, 131 a non-GBR one */
#define QOS_CHAR_YAML \
    "pcf:\n" \
    "  mbsPolicy:\n" \
    "    qosChar:\n" \
    "      - 5qi: 130\n" \
    "        resourceType: NON_CRITICAL_GBR\n" \
    "        priorityLevel: 20\n" \
    "        packetDelayBudget: 100\n" \
    "        packetErrorRate: 1E-3\n" \
    "        averWindow: 1500\n" \
    "        maxDataBurstVol: 1000\n" \
    "      - 5qi: 131\n" \
    "        resourceType: NON_GBR\n" \
    "        priorityLevel: 80\n" \
    "        packetDelayBudget: 300\n" \
    "        packetErrorRate: 1E-6\n" \
    "        maxDataBurstVol: 4000\n"

/* The pcf.mbsPolicy section of a pcf.yaml given as text: what pcf_mbs_policy_parse_config() answers for it */
static int parse_mbs_policy(const char *text)
{
    yaml_parser_t parser;
    yaml_document_t document;
    ogs_yaml_iter_t root, pcf;
    int rv = OGS_ERROR;

    if (!yaml_parser_initialize(&parser)) return OGS_ERROR;
    yaml_parser_set_input_string(&parser, (const unsigned char *)text, strlen(text));
    if (!yaml_parser_load(&parser, &document)) {
        yaml_parser_delete(&parser);
        return OGS_ERROR;
    }
    ogs_yaml_iter_init(&root, &document);
    while (ogs_yaml_iter_next(&root)) {
        if (strcmp(ogs_yaml_iter_key(&root), "pcf")) continue;
        ogs_yaml_iter_recurse(&root, &pcf);
        while (ogs_yaml_iter_next(&pcf))
            if (!strcmp(ogs_yaml_iter_key(&pcf), "mbsPolicy")) rv = pcf_mbs_policy_parse_config(&pcf);
    }
    yaml_document_delete(&document);
    yaml_parser_delete(&parser);
    return rv;
}

static void configure(const char *text)
{
    pcf_mbs_config_default(pcf_mbs_config());
    CHECK_INT(OGS_OK, parse_mbs_policy(text));
}

static OpenAPI_mbs_policy_ctxt_data_t *ctxt(const char *json)
{
    cJSON *item = cJSON_Parse(json);
    OpenAPI_mbs_policy_ctxt_data_t *data;

    if (!item) exit(2);
    data = OpenAPI_mbs_policy_ctxt_data_parseFromJSON(item);
    cJSON_Delete(item);
    if (!data) exit(2);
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

static OpenAPI_mbs_app_session_ctxt_t *app_req(const char *json)
{
    cJSON *item = cJSON_Parse(json);
    OpenAPI_mbs_app_session_ctxt_t *data;

    if (!item) exit(2);
    data = OpenAPI_mbs_app_session_ctxt_parseFromJSON(item);
    cJSON_Delete(item);
    if (!data) exit(2);
    return data;
}

static OpenAPI_map_t *map_get(OpenAPI_list_t *list, const char *key)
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

static uint64_t bps(const char *s) { return s ? ogs_sbi_bitrate_from_string((char *)s) : 0; }

/* The MBS QoS decision of the media component number "num" */
static OpenAPI_mbs_qos_dec_t *qos_dec(OpenAPI_mbs_policy_decision_t *decision, int num)
{
    char key[32];
    OpenAPI_map_t *kv;

    snprintf(key, sizeof(key), "qos-%d", num);
    kv = decision ? map_get(decision->mbs_qos_decs, key) : NULL;
    return kv ? kv->value : NULL;
}

static pcf_mbs_policy_t *create_ok(const char *json, pcf_mbs_answer_t *answer)
{
    OpenAPI_mbs_policy_ctxt_data_t *req = ctxt(json);

    memset(answer, 0, sizeof(*answer));
    pcf_mbs_policy_create(req, answer);
    OpenAPI_mbs_policy_ctxt_data_free(req);
    return answer->policy;
}

static void remove_policy(const char *id)
{
    pcf_mbs_answer_t answer;

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_delete(id, &answer);
    pcf_mbs_answer_clear(&answer);
}

/* A media component that asks for the 5QI of its mbsQoSReq */
#define QOS_COMP(num, qi, extra) \
    "\"" #num "\":{\"mbsMedCompNum\":" #num "," FLOW ",\"mbsQoSReq\":{\"5qi\":" #qi extra "}}"

#define AUDIO_COMP(num, bw) \
    "\"" #num "\":{\"mbsMedCompNum\":" #num "," FLOW ",\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\",\"maxReqMbsBwDl\":\"" bw "\"}}"

/*
 * TS 29.537 V19.4.0 clause 5.2.3.2.3: “- if the PCF needs to provision dynamically assigned 5QI value(s) (from the non-standardized and non-preconfigured value range) and the associated set(s) of MBS QoS Characteristics, the PCF shall include within the MbsPolicyDecision data structure representing the related MBS Policy Decision the "mbsQosChars" map attribute containing one or more set(s) of MBS QoS Characteristics, with each one of them encoded using the MbsQosChar data structure as specified in clause 5.2.3.1.3.” (case 24b463b8fdcb)
 * TS 29.537 V19.4.0 clause 5.2.3.2.3: “- when the PCF provisions a dynamically assigned 5QI value (from the non-standardized and non-preconfigured value range) for the MBS PCC rule within the referred MBS QoS Decision instance, then the "5qi" attribute of the corresponding MbsQosDec data structure shall be set to the value of the dynamically assigned 5QI which points to the MBS QoS Characteristics instance containing the related QoS parameters;” (case 8657fc1801d6)
 * TS 29.537 V19.4.0 clause 6.1.6.2.9: the 5qi, resourceType, priorityLevel, packetDelayBudget, packetErrorRate, averWindow and mbsMaxDataBurstVol of the MbsQosChar (cases 4afd4632b9fe, 9d446b2e3bbe, 4371871280b9, 51b362253b4b, 64b314a1ab1a, 9684f8ef9ef6, 84f682027a24)
 * TS 29.537 V19.4.0 clause 6.1.6.2.3: “Map of QoS characteristics for non-standard 5QIs and non-preconfigured 5QIs. The key of the map is the 5QI value within the "5qi" attribute of the corresponding MbsQosChar instance.” (case 54e4c5e12ea5)
 * TS 29.537 V19.4.0 clause 6.1.6.2.3: “This attribute shall not be removed if it was provisioned.” (the NOTE of mbsQosChars)
 */
static void test_qos_chars_provisioned_24b463b8fdcb_1f777de59f55_c4eee7cfe32a(void)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_policy_t *policy;
    OpenAPI_map_t *kv;
    OpenAPI_mbs_qos_char_t *chr;
    OpenAPI_mbs_qos_dec_t *dec;
    char *id;

    configure(QOS_CHAR_YAML);
    policy = create_ok("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{"
            QOS_COMP(1, 130, ",\"guarBitRate\":\"1 Mbps\",\"maxBitRate\":\"2 Mbps\"") ","
            QOS_COMP(2, 131, ",\"maxBitRate\":\"3 Mbps\"") ","
            QOS_COMP(3, 5, ",\"maxBitRate\":\"1 Mbps\"") "}}}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(policy != NULL);
    if (!policy || !answer.data || !answer.data->mbs_policies) { pcf_mbs_answer_clear(&answer); return; }
    id = ogs_strdup(policy->id);

    /* a set of characteristics for each dynamically assigned 5QI in use, none for a standardized one, keyed by the 5QI */
    CHECK_INT(2, map_count(answer.data->mbs_policies->mbs_qos_chars));
    kv = map_get(answer.data->mbs_policies->mbs_qos_chars, "130");
    chr = kv ? kv->value : NULL;
    CHECK(chr != NULL);
    if (chr) {
        CHECK_INT(130, chr->_5qi);
        CHECK_INT(OpenAPI_qos_resource_type_NON_CRITICAL_GBR, chr->resource_type);
        CHECK_INT(20, chr->priority_level);
        CHECK_INT(100, chr->packet_delay_budget);
        CHECK_STR("1E-3", chr->packet_error_rate);
        CHECK(chr->is_aver_window);
        CHECK_INT(1500, chr->aver_window);
        CHECK_INT(1000, chr->mbs_max_data_burst_vol);
    }
    kv = map_get(answer.data->mbs_policies->mbs_qos_chars, "131");
    chr = kv ? kv->value : NULL;
    CHECK(chr != NULL);
    if (chr) {
        CHECK_INT(131, chr->_5qi);
        CHECK_INT(OpenAPI_qos_resource_type_NON_GBR, chr->resource_type);
        CHECK_INT(80, chr->priority_level);
        CHECK_INT(300, chr->packet_delay_budget);
        CHECK_STR("1E-6", chr->packet_error_rate);
        CHECK(!chr->is_aver_window);        /* only a GBR or a delay critical GBR QoS flow has an averaging window */
        CHECK_INT(4000, chr->mbs_max_data_burst_vol);
    }
    CHECK(map_get(answer.data->mbs_policies->mbs_qos_chars, "5") == NULL);

    /* the MBS QoS decision names the dynamically assigned 5QI, and the guaranteed rate follows the resource type of it */
    dec = qos_dec(answer.data->mbs_policies, 1);
    CHECK(dec && dec->is__5qi);
    if (dec) {
        CHECK_INT(130, dec->_5qi);
        CHECK_INT(1000000, bps(dec->gbr_dl));
        CHECK_INT(2000000, bps(dec->mbr_dl));
    }
    dec = qos_dec(answer.data->mbs_policies, 2);
    CHECK(dec && dec->is__5qi);
    if (dec) {
        CHECK_INT(131, dec->_5qi);
        CHECK(dec->gbr_dl == NULL);
        CHECK_INT(3000000, bps(dec->mbr_dl));
    }
    dec = qos_dec(answer.data->mbs_policies, 3);
    CHECK(dec && dec->is__5qi);
    if (dec) CHECK_INT(5, dec->_5qi);
    kv = map_get(answer.data->mbs_policies->mbs_pcc_rules, "rule-1");
    CHECK(kv != NULL);
    if (kv) {
        OpenAPI_mbs_pcc_rule_t *rule = kv->value;

        CHECK(rule->ref_mbs_qos_dec && rule->ref_mbs_qos_dec->count == 1 &&
                !strcmp(rule->ref_mbs_qos_dec->first->data, "qos-1"));
    }
    pcf_mbs_answer_clear(&answer);

    /* the retrieval of the Individual MBS Policy gives the same sets */
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_get(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->mbs_policies);
    if (answer.data && answer.data->mbs_policies) CHECK_INT(2, map_count(answer.data->mbs_policies->mbs_qos_chars));
    pcf_mbs_answer_clear(&answer);

    remove_policy(id);
    ogs_free(id);
}

/* The 5QI that the operator maps a media type to is dynamically assigned as well: the characteristics go with it */
static void test_operator_5qi_is_dynamic_8657fc1801d6(void)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_policy_t *policy;
    OpenAPI_mbs_qos_dec_t *dec;
    char *id;

    configure(QOS_CHAR_YAML "    qi:\n      audio: 130\n");
    policy = create_ok("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{" AUDIO_COMP(1, "2 Mbps") "}}}", &answer);
    CHECK(policy != NULL);
    if (!policy || !answer.data || !answer.data->mbs_policies) { pcf_mbs_answer_clear(&answer); return; }
    id = ogs_strdup(policy->id);
    dec = qos_dec(answer.data->mbs_policies, 1);
    CHECK(dec && dec->is__5qi);
    if (dec) {
        CHECK_INT(130, dec->_5qi);
        CHECK_INT(2000000, bps(dec->gbr_dl));       /* a GBR 5QI: the guaranteed rate is the maximum one */
    }
    CHECK_INT(1, map_count(answer.data->mbs_policies->mbs_qos_chars));
    CHECK(map_get(answer.data->mbs_policies->mbs_qos_chars, "130") != NULL);
    pcf_mbs_answer_clear(&answer);
    remove_policy(id);
    ogs_free(id);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.3.2.3: “The PCF shall not update nor remove previously provisioned set(s) of MBS QoS Characteristics during the lifetime of the concerned MBS Policy Association;” (case 24b463b8fdcb)
 * An update provisions only the sets that are new for the association, and the sets of a 5QI that is no longer in use stay with it.
 */
static void test_qos_chars_not_updated_nor_removed_24b463b8fdcb(void)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_policy_t *policy;
    OpenAPI_mbs_policy_ctxt_data_update_t *up;
    char *id;

    configure(QOS_CHAR_YAML);
    policy = create_ok("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{" QOS_COMP(1, 130, ",\"maxBitRate\":\"2 Mbps\"") "}}}", &answer);
    CHECK(policy != NULL);
    if (!policy) { pcf_mbs_answer_clear(&answer); return; }
    id = ogs_strdup(policy->id);
    CHECK_INT(1, answer.data && answer.data->mbs_policies ? map_count(answer.data->mbs_policies->mbs_qos_chars) : -1);
    pcf_mbs_answer_clear(&answer);

    /* the same service information again: no set is provisioned again */
    up = update_req("{\"mbsServInfo\":{\"mbsMediaComps\":{" QOS_COMP(1, 130, ",\"maxBitRate\":\"2 Mbps\"") "}}}");
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_update(id, up, &answer);
    OpenAPI_mbs_policy_ctxt_data_update_free(up);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && (!answer.data->mbs_policies || !map_count(answer.data->mbs_policies->mbs_qos_chars)));
    pcf_mbs_answer_clear(&answer);

    /* a second dynamically assigned 5QI: only its set is in the update, and nothing removes the first one */
    up = update_req("{\"mbsServInfo\":{\"mbsMediaComps\":{" QOS_COMP(1, 130, ",\"maxBitRate\":\"2 Mbps\"") ","
            QOS_COMP(2, 131, ",\"maxBitRate\":\"1 Mbps\"") "}}}");
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_update(id, up, &answer);
    OpenAPI_mbs_policy_ctxt_data_update_free(up);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->mbs_policies);
    if (answer.data && answer.data->mbs_policies) {
        CHECK_INT(1, map_count(answer.data->mbs_policies->mbs_qos_chars));
        CHECK(map_get(answer.data->mbs_policies->mbs_qos_chars, "131") != NULL);
        CHECK(map_get(answer.data->mbs_policies->mbs_qos_chars, "130") == NULL);
    }
    pcf_mbs_answer_clear(&answer);

    /* the component of the first 5QI goes away: the set is not removed (no null entry) and the retrieval still gives both */
    up = update_req("{\"mbsServInfo\":{\"mbsMediaComps\":{" QOS_COMP(2, 131, ",\"maxBitRate\":\"1 Mbps\"") "}}}");
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_update(id, up, &answer);
    OpenAPI_mbs_policy_ctxt_data_update_free(up);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && (!answer.data->mbs_policies || !map_count(answer.data->mbs_policies->mbs_qos_chars)));
    pcf_mbs_answer_clear(&answer);
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_get(id, &answer);
    CHECK(answer.data && answer.data->mbs_policies);
    if (answer.data && answer.data->mbs_policies) {
        CHECK_INT(2, map_count(answer.data->mbs_policies->mbs_qos_chars));
        CHECK(map_get(answer.data->mbs_policies->mbs_qos_chars, "130") != NULL);
        CHECK(map_get(answer.data->mbs_policies->mbs_qos_chars, "131") != NULL);
    }
    pcf_mbs_answer_clear(&answer);

    remove_policy(id);
    ogs_free(id);
}

/*
 * TS 29.537 V19.4.0 clause 5.3.2.2.2: “the PCF shall store the generated MBS policies for the MBS session together with the corresponding MBS session ID”
 * The sets of characteristics of the policies that an MBS Application Session Context derived go with them to a later MBS Policy Association of the session. (case 04d19b73dd9a)
 */
static void test_qos_chars_of_an_application_context_04d19b73dd9a(void)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_policy_t *policy;
    OpenAPI_mbs_app_session_ctxt_t *app;
    char *app_id, *id;

    configure(QOS_CHAR_YAML);
    app = app_req("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{" QOS_COMP(1, 131, ",\"maxBitRate\":\"1 Mbps\"") "}}}");
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_create(app, &answer);
    OpenAPI_mbs_app_session_ctxt_free(app);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(answer.appctx != NULL);
    if (!answer.appctx) { pcf_mbs_answer_clear(&answer); return; }
    app_id = ogs_strdup(answer.appctx->id);
    pcf_mbs_answer_clear(&answer);

    policy = create_ok("{" SESSION "}", &answer);
    CHECK(policy != NULL);
    if (policy && answer.data && answer.data->mbs_policies) {
        id = ogs_strdup(policy->id);
        CHECK_INT(1, map_count(answer.data->mbs_policies->mbs_qos_chars));
        CHECK(map_get(answer.data->mbs_policies->mbs_qos_chars, "131") != NULL);
        pcf_mbs_answer_clear(&answer);
        remove_policy(id);
        ogs_free(id);
    } else {
        pcf_mbs_answer_clear(&answer);
    }
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_delete(app_id, &answer);
    pcf_mbs_answer_clear(&answer);
    ogs_free(app_id);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.3.2.3: “the PCF shall include this MBS QoS Decision instance as a map entry within the "mbsQosDecs" attribute of the MbsPolicyDecision data structure of the corresponding MBS Policy Decision, as specified in clause 5.2.3.1.2, and include the reference to this MBS QoS Decision instance within the "refMbsQosDec" attribute of the MbsPccRule data structure representing the corresponding MBS PCC rule;” (case 6dd2c5d7564b)
 * A 5QI that has no set of characteristics (a standardized one, or a preconfigured one) is derived as before, with no set provisioned.
 */
static void test_no_chars_for_a_standardized_5qi_6dd2c5d7564b(void)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_policy_t *policy;
    OpenAPI_map_t *rule;
    OpenAPI_mbs_qos_dec_t *dec;
    char *id;

    configure(QOS_CHAR_YAML "    qi:\n      audio: 141\n");
    policy = create_ok("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{" AUDIO_COMP(1, "2 Mbps") ","
            QOS_COMP(2, 5, ",\"maxBitRate\":\"1 Mbps\"") "}}}", &answer);
    CHECK(policy != NULL);
    if (!policy || !answer.data || !answer.data->mbs_policies) { pcf_mbs_answer_clear(&answer); return; }
    id = ogs_strdup(policy->id);
    CHECK(answer.data->mbs_policies->mbs_qos_chars == NULL);
    CHECK_INT(2, map_count(answer.data->mbs_policies->mbs_qos_decs));
    dec = qos_dec(answer.data->mbs_policies, 1);
    CHECK(dec && dec->is__5qi && dec->_5qi == 141);
    dec = qos_dec(answer.data->mbs_policies, 2);
    CHECK(dec && dec->is__5qi && dec->_5qi == 5);
    rule = map_get(answer.data->mbs_policies->mbs_pcc_rules, "rule-2");
    CHECK(rule != NULL);
    if (rule) {
        OpenAPI_mbs_pcc_rule_t *r = rule->value;

        CHECK(r->ref_mbs_qos_dec && r->ref_mbs_qos_dec->count == 1 && !strcmp(r->ref_mbs_qos_dec->first->data, "qos-2"));
    }
    pcf_mbs_answer_clear(&answer);
    remove_policy(id);
    ogs_free(id);
}

/*
 * The operator's sets of characteristics are for 5QIs that are not standardized (TS 23.501 V19.9.0 table 5.7.4-1), with the
 * values of TS 29.571 V19.8.0 clause 5.5.2 for their attributes.
 * TS 29.537 V19.4.0 clause 6.1.6.2.9: “This attribute shall be present only for a GBR QoS flow or a Delay Critical GBR QoS flow.” (case 9684f8ef9ef6)
 */
static void test_config_of_qos_chars_4afd4632b9fe(void)
{
    pcf_mbs_config_t *config = pcf_mbs_config();

    configure(QOS_CHAR_YAML);
#ifndef STANDIN
    CHECK_INT(2, config->num_qos_char);
    if (config->num_qos_char == 2) {
        CHECK_INT(130, config->qos_char[0].qi);
        CHECK_INT(131, config->qos_char[1].qi);
        CHECK_STR("1E-3", config->qos_char[0].packet_error_rate);
    }
#endif

#define BAD(text) do { \
    pcf_mbs_config_default(config); \
    CHECK_INT(OGS_ERROR, parse_mbs_policy("pcf:\n  mbsPolicy:\n    qosChar:\n" text)); \
    pcf_mbs_config_default(config); \
} while (0)

    /* a standardized 5QI has its characteristics in the table already */
    BAD("      - 5qi: 1\n        resourceType: NON_CRITICAL_GBR\n        priorityLevel: 20\n        packetDelayBudget: 100\n        packetErrorRate: 1E-2\n        maxDataBurstVol: 1000\n");
    BAD("      - 5qi: 9\n        resourceType: NON_GBR\n        priorityLevel: 90\n        packetDelayBudget: 300\n        packetErrorRate: 1E-6\n        maxDataBurstVol: 1000\n");
    /* a mandatory attribute of the MbsQosChar is missing */
    BAD("      - 5qi: 140\n        priorityLevel: 20\n        packetDelayBudget: 100\n        packetErrorRate: 1E-2\n        maxDataBurstVol: 1000\n");
    BAD("      - 5qi: 140\n        resourceType: NON_GBR\n        packetDelayBudget: 100\n        packetErrorRate: 1E-2\n        maxDataBurstVol: 1000\n");
    BAD("      - 5qi: 140\n        resourceType: NON_GBR\n        priorityLevel: 20\n        packetErrorRate: 1E-2\n        maxDataBurstVol: 1000\n");
    BAD("      - 5qi: 140\n        resourceType: NON_GBR\n        priorityLevel: 20\n        packetDelayBudget: 100\n        maxDataBurstVol: 1000\n");
    BAD("      - 5qi: 140\n        resourceType: NON_GBR\n        priorityLevel: 20\n        packetDelayBudget: 100\n        packetErrorRate: 1E-2\n");
    BAD("      - resourceType: NON_GBR\n        priorityLevel: 20\n        packetDelayBudget: 100\n        packetErrorRate: 1E-2\n        maxDataBurstVol: 1000\n");
    /* a value outside the range of its data type */
    BAD("      - 5qi: 140\n        resourceType: NON_GBR\n        priorityLevel: 128\n        packetDelayBudget: 100\n        packetErrorRate: 1E-2\n        maxDataBurstVol: 1000\n");
    BAD("      - 5qi: 140\n        resourceType: NON_GBR\n        priorityLevel: 0\n        packetDelayBudget: 100\n        packetErrorRate: 1E-2\n        maxDataBurstVol: 1000\n");
    BAD("      - 5qi: 140\n        resourceType: NON_GBR\n        priorityLevel: 20\n        packetDelayBudget: 0\n        packetErrorRate: 1E-2\n        maxDataBurstVol: 1000\n");
    BAD("      - 5qi: 140\n        resourceType: NON_GBR\n        priorityLevel: 20\n        packetDelayBudget: 100\n        packetErrorRate: 10E-2\n        maxDataBurstVol: 1000\n");
    BAD("      - 5qi: 140\n        resourceType: NON_GBR\n        priorityLevel: 20\n        packetDelayBudget: 100\n        packetErrorRate: 1E-2\n        maxDataBurstVol: 2000001\n");
    BAD("      - 5qi: 140\n        resourceType: NON_CRITICAL_GBR\n        priorityLevel: 20\n        packetDelayBudget: 100\n        packetErrorRate: 1E-2\n        averWindow: 4096\n        maxDataBurstVol: 1000\n");
    BAD("      - 5qi: 256\n        resourceType: NON_GBR\n        priorityLevel: 20\n        packetDelayBudget: 100\n        packetErrorRate: 1E-2\n        maxDataBurstVol: 1000\n");
    BAD("      - 5qi: 140\n        resourceType: GBR\n        priorityLevel: 20\n        packetDelayBudget: 100\n        packetErrorRate: 1E-2\n        maxDataBurstVol: 1000\n");
    /* the averaging window is for a GBR or a delay critical GBR QoS flow only */
    BAD("      - 5qi: 140\n        resourceType: NON_GBR\n        priorityLevel: 20\n        packetDelayBudget: 100\n        packetErrorRate: 1E-2\n        averWindow: 2000\n        maxDataBurstVol: 1000\n");
    /* one set for a 5QI */
    BAD("      - 5qi: 140\n        resourceType: NON_GBR\n        priorityLevel: 20\n        packetDelayBudget: 100\n        packetErrorRate: 1E-2\n        maxDataBurstVol: 1000\n"
        "      - 5qi: 140\n        resourceType: NON_GBR\n        priorityLevel: 30\n        packetDelayBudget: 100\n        packetErrorRate: 1E-2\n        maxDataBurstVol: 1000\n");
    BAD("      - 5qi: 140\n        unknownKey: 1\n        resourceType: NON_GBR\n        priorityLevel: 20\n        packetDelayBudget: 100\n        packetErrorRate: 1E-2\n        maxDataBurstVol: 1000\n");
#undef BAD

    /* a 5QI that has no set is a preconfigured one, which the operator may map a media type to */
    pcf_mbs_config_default(config);
    CHECK_INT(OGS_OK, parse_mbs_policy("pcf:\n  mbsPolicy:\n    qosChar:\n"
            "      - 5qi: 140\n        resourceType: NON_GBR\n        priorityLevel: 20\n        packetDelayBudget: 100\n"
            "        packetErrorRate: 1E-2\n        maxDataBurstVol: 1000\n    qi:\n      audio: 141\n"));
#ifndef STANDIN
    CHECK_INT(1, config->num_qos_char);
#endif
    CHECK_INT(141, config->qi_audio);
    pcf_mbs_config_default(config);
}


#define OVERRIDE_YAML \
    "pcf:\n" \
    "  mbsPolicy:\n" \
    "    qosOverride:\n" \
    "      - 5qi: 2\n" \
    "        priorityLevel: 35\n" \
    "        averWindow: 3000\n" \
    "      - 5qi: 9\n" \
    "        priorityLevel: 95\n" \
    "        maxDataBurstVol: 5000\n"

/*
 * TS 29.537 V19.4.0 clause 5.2.3.2.3: “- when the PCF provisions a standardized 5QI value, but the Priority Level, the Averaging Window and/or the Maximum Data Burst Volume shall be different from the standardized values defined in the table 5.7.4-1 of 3GPP TS 23.501 [2], the PCF shall include within the corresponding MbsQosDec data structure the required Priority Level within the "priorityLevel" attribute, the Averaging Window within the "averWindow" attribute and/or the MBS Maximum Data Burst Volume within the "mbsMaxDataBurstVol" attribute;” (case 985268913721)
 */
static void test_standardized_5qi_with_other_values_985268913721_c4eee7cfe32a(void)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_policy_t *policy;
    OpenAPI_mbs_qos_dec_t *dec;
    char *id;

    pcf_mbs_config_default(pcf_mbs_config());
    CHECK_INT(OGS_OK, parse_mbs_policy(OVERRIDE_YAML));
    policy = create_ok("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{"
            QOS_COMP(1, 2, ",\"maxBitRate\":\"3 Mbps\"") ","
            QOS_COMP(2, 9, ",\"maxBitRate\":\"1 Mbps\"") ","
            QOS_COMP(3, 1, ",\"maxBitRate\":\"1 Mbps\"") ","
            QOS_COMP(4, 2, ",\"maxBitRate\":\"1 Mbps\",\"averWindow\":1000") "}}}", &answer);
    CHECK(policy != NULL);
    if (!policy || !answer.data || !answer.data->mbs_policies) { pcf_mbs_answer_clear(&answer); return; }
    id = ogs_strdup(policy->id);

    /* 5QI 2: the priority level and the averaging window of the operator, no burst volume */
    dec = qos_dec(answer.data->mbs_policies, 1);
    CHECK(dec && dec->is__5qi && dec->_5qi == 2);
    if (dec) {
        CHECK(dec->is_priority_level);
        CHECK_INT(35, dec->priority_level);
        CHECK(dec->is_aver_window);
        CHECK_INT(3000, dec->aver_window);
        CHECK(!dec->is_mbs_max_data_burst_vol);
    }
    /* 5QI 9: the priority level and the burst volume, and no averaging window for a non-GBR 5QI */
    dec = qos_dec(answer.data->mbs_policies, 2);
    CHECK(dec && dec->is__5qi && dec->_5qi == 9);
    if (dec) {
        CHECK(dec->is_priority_level);
        CHECK_INT(95, dec->priority_level);
        CHECK(!dec->is_aver_window);
        CHECK(dec->is_mbs_max_data_burst_vol);
        CHECK_INT(5000, dec->mbs_max_data_burst_vol);
    }
    /* 5QI 1: the values of the table, nothing in the decision */
    dec = qos_dec(answer.data->mbs_policies, 3);
    CHECK(dec && dec->is__5qi && dec->_5qi == 1);
    if (dec) {
        CHECK(!dec->is_priority_level);
        CHECK(!dec->is_aver_window);
        CHECK(!dec->is_mbs_max_data_burst_vol);
    }
    /* the averaging window that the request gives stays */
    dec = qos_dec(answer.data->mbs_policies, 4);
    CHECK(dec && dec->is__5qi && dec->_5qi == 2);
    if (dec) {
        CHECK(dec->is_aver_window);
        CHECK_INT(1000, dec->aver_window);
        CHECK(dec->is_priority_level);
        CHECK_INT(35, dec->priority_level);
    }
    CHECK(answer.data->mbs_policies->mbs_qos_chars == NULL);
    pcf_mbs_answer_clear(&answer);
    remove_policy(id);
    ogs_free(id);
}

/* The values of qosOverride are those of the MbsQosDec of TS 29.537 V19.4.0 clause 6.1.6.2.8, for a standardized 5QI only */
static void test_a3929cdfcd5d_config_of_qos_override_985268913721(void)
{
    pcf_mbs_config_t *config = pcf_mbs_config();

    pcf_mbs_config_default(config);
    CHECK_INT(OGS_OK, parse_mbs_policy(OVERRIDE_YAML));
#ifndef STANDIN
    CHECK_INT(2, config->num_qos_override);
    if (config->num_qos_override == 2) {
        CHECK_INT(2, config->qos_override[0].qi);
        CHECK_INT(95, config->qos_override[1].priority_level);
    }
#endif

#define BAD(text) do { \
    pcf_mbs_config_default(config); \
    CHECK_INT(OGS_ERROR, parse_mbs_policy("pcf:\n  mbsPolicy:\n    qosOverride:\n" text)); \
    pcf_mbs_config_default(config); \
} while (0)

    /* a dynamically assigned 5QI has its values in its set */
    BAD("      - 5qi: 130\n        priorityLevel: 20\n");
    /* no 5QI, no value */
    BAD("      - priorityLevel: 20\n");
    BAD("      - 5qi: 2\n");
    /* a value outside the range of its data type */
    BAD("      - 5qi: 2\n        priorityLevel: 128\n");
    BAD("      - 5qi: 2\n        priorityLevel: 0\n");
    BAD("      - 5qi: 2\n        averWindow: 4096\n");
    BAD("      - 5qi: 2\n        averWindow: 0\n");
    BAD("      - 5qi: 9\n        maxDataBurstVol: 2000001\n");
    BAD("      - 5qi: 9\n        maxDataBurstVol: 0\n");
    /* the averaging window is for a GBR or a delay critical GBR 5QI only */
    BAD("      - 5qi: 9\n        averWindow: 2000\n");
    /* one entry for a 5QI, and no key that is not known */
    BAD("      - 5qi: 2\n        priorityLevel: 35\n      - 5qi: 2\n        priorityLevel: 36\n");
    BAD("      - 5qi: 2\n        priorityLevel: 35\n        packetDelayBudget: 100\n");
#undef BAD
    pcf_mbs_config_default(config);
}

#define SDF_RES_PRIO_YAML \
    "pcf:\n" \
    "  mbsPolicy:\n" \
    "    sdfResPrio:\n" \
    "      - resPrio: 12\n" \
    "        priorityLevel: 3\n" \
    "        preemptCap: MAY_PREEMPT\n" \
    "        preemptVuln: NOT_PREEMPTABLE\n" \
    "      - resPrio: 5\n" \
    "        priorityLevel: 11\n" \
    "        preemptCap: NOT_PREEMPT\n" \
    "        preemptVuln: PREEMPTABLE\n"

/* The ARP of the QoS decision that the PCF gives the component number 1 of a service information, for the service information text */
static void check_arp(const char *serv_info, int level, int cap, int vuln)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_policy_t *policy;
    OpenAPI_mbs_qos_dec_t *dec;
    char *id;

    policy = create_ok(serv_info, &answer);
    CHECK(policy != NULL);
    if (!policy) { pcf_mbs_answer_clear(&answer); return; }
    id = ogs_strdup(policy->id);
    dec = qos_dec(answer.data->mbs_policies, 1);
    CHECK(dec && dec->arp);
    if (dec && dec->arp) {
        CHECK_INT(level, dec->arp->priority_level);
        CHECK_INT(cap, dec->arp->preempt_cap);
        CHECK_INT(vuln, dec->arp->preempt_vuln);
    }
    pcf_mbs_answer_clear(&answer);
    remove_policy(id);
    ogs_free(id);
}

/*
 * TS 29.513 V19.7.0 clause 7.5.2: “ELSE IF mbsSdfResPrio is received and it demands application specific ARP handling THEN ARP:= as defined by application specific algorithm;” (case 8d95ab8d151a)
 * TS 29.571 V19.8.0 clause 5.9.4.17: “When present, the value of this attribute shall apply for the MBS service data flow(s) identified by this MBS Media Component. It shall take precedence over the value of the same attribute within the parent MbsServiceInfo data structure.”
 * The algorithm is the operator's table pcf.mbsPolicy.sdfResPrio; a priority with no entry keeps the operator's ARP, and the reqMbsArp of the request stays first.
 */
static void test_sdf_res_prio_gives_the_arp_8d95ab8d151a(void)
{
    pcf_mbs_config_t *config = pcf_mbs_config();
    const int level = 3, may = OpenAPI_preemption_capability_MAY_PREEMPT, not_vuln = OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE;

    configure(SDF_RES_PRIO_YAML);
#ifndef STANDIN
    CHECK(config->sdf_res_prio[12].set && config->sdf_res_prio[5].set && !config->sdf_res_prio[7].set);
#endif

    /* the reservation priority of the component */
    check_arp("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW ",\"mbsSdfResPrio\":\"PRIO_12\","
            "\"mbsQoSReq\":{\"5qi\":9,\"maxBitRate\":\"1 Mbps\"}}}}}", level, may, not_vuln);
    /* that of the MBS service information when the component has none */
    check_arp("{" SESSION ",\"mbsServInfo\":{\"mbsSdfResPrio\":\"PRIO_5\",\"mbsMediaComps\":{" QOS_COMP(1, 9, ",\"maxBitRate\":\"1 Mbps\"")
            "}}}", 11, OpenAPI_preemption_capability_NOT_PREEMPT, OpenAPI_preemption_vulnerability_PREEMPTABLE);
    /* the one of the component takes precedence over it */
    check_arp("{" SESSION ",\"mbsServInfo\":{\"mbsSdfResPrio\":\"PRIO_5\",\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW
            ",\"mbsSdfResPrio\":\"PRIO_12\",\"mbsQoSReq\":{\"5qi\":9,\"maxBitRate\":\"1 Mbps\"}}}}}", level, may, not_vuln);
    /* a media information component is derived the same way */
    check_arp("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW ",\"mbsSdfResPrio\":\"PRIO_12\","
            "\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\",\"maxReqMbsBwDl\":\"1 Mbps\"}}}}}", level, may, not_vuln);
    /* the reqMbsArp of the request is first */
    check_arp("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW ",\"mbsSdfResPrio\":\"PRIO_12\","
            "\"mbsQoSReq\":{\"5qi\":9,\"maxBitRate\":\"1 Mbps\",\"reqMbsArp\":{\"priorityLevel\":7,"
            "\"preemptCap\":\"NOT_PREEMPT\",\"preemptVuln\":\"PREEMPTABLE\"}}}}}}", 7, OpenAPI_preemption_capability_NOT_PREEMPT,
            OpenAPI_preemption_vulnerability_PREEMPTABLE);
    /* a priority without an entry, and no priority at all: the ARP of the operator */
    check_arp("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW ",\"mbsSdfResPrio\":\"PRIO_7\","
            "\"mbsQoSReq\":{\"5qi\":9,\"maxBitRate\":\"1 Mbps\"}}}}}", config->arp_priority_level, config->arp_preempt_cap,
            config->arp_preempt_vuln);
    check_arp("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{" QOS_COMP(1, 9, ",\"maxBitRate\":\"1 Mbps\"") "}}}",
            config->arp_priority_level, config->arp_preempt_cap, config->arp_preempt_vuln);
    pcf_mbs_config_default(config);
}

/* The entries of sdfResPrio: PRIO_1 to PRIO_16, an ArpPriorityLevel, and both pre-emption values */
static void test_config_of_sdf_res_prio_8d95ab8d151a(void)
{
    pcf_mbs_config_t *config = pcf_mbs_config();

#define BAD(text) do { \
    pcf_mbs_config_default(config); \
    CHECK_INT(OGS_ERROR, parse_mbs_policy("pcf:\n  mbsPolicy:\n    sdfResPrio:\n" text)); \
    pcf_mbs_config_default(config); \
} while (0)
#define OK_ENTRY "        priorityLevel: 3\n        preemptCap: MAY_PREEMPT\n        preemptVuln: PREEMPTABLE\n"

    pcf_mbs_config_default(config);
    CHECK_INT(OGS_OK, parse_mbs_policy("pcf:\n  mbsPolicy:\n    sdfResPrio:\n      - resPrio: 16\n" OK_ENTRY
            "      - resPrio: 1\n" OK_ENTRY));
#ifndef STANDIN
    CHECK(config->sdf_res_prio[16].set && config->sdf_res_prio[1].set && !config->sdf_res_prio[2].set);
    CHECK_INT(3, config->sdf_res_prio[16].priority_level);
#endif
    BAD("      - resPrio: 0\n" OK_ENTRY);
    BAD("      - resPrio: 17\n" OK_ENTRY);
    BAD("      - resPrio: 4\n        priorityLevel: 16\n        preemptCap: MAY_PREEMPT\n        preemptVuln: PREEMPTABLE\n");
    BAD("      - resPrio: 4\n        priorityLevel: 0\n        preemptCap: MAY_PREEMPT\n        preemptVuln: PREEMPTABLE\n");
    BAD("      - resPrio: 4\n        priorityLevel: 3\n        preemptCap: MAYBE\n        preemptVuln: PREEMPTABLE\n");
    BAD("      - resPrio: 4\n        priorityLevel: 3\n        preemptCap: MAY_PREEMPT\n        preemptVuln: SOMETIMES\n");
    /* each of the four is needed, none twice, and no other key */
    BAD("      - priorityLevel: 3\n        preemptCap: MAY_PREEMPT\n        preemptVuln: PREEMPTABLE\n");
    BAD("      - resPrio: 4\n        preemptCap: MAY_PREEMPT\n        preemptVuln: PREEMPTABLE\n");
    BAD("      - resPrio: 4\n        priorityLevel: 3\n        preemptVuln: PREEMPTABLE\n");
    BAD("      - resPrio: 4\n        priorityLevel: 3\n        preemptCap: MAY_PREEMPT\n");
    BAD("      - resPrio: 4\n" OK_ENTRY "      - resPrio: 4\n" OK_ENTRY);
    BAD("      - resPrio: 4\n" OK_ENTRY "        precedence: 1\n");
#undef OK_ENTRY
#undef BAD
    pcf_mbs_config_default(config);
}

int main(void)
{
    char dir[] = "/tmp/pcf-mbs-qoschar-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "pcf-mbs-qoschar", "-c", path, NULL };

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
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);

    test_qos_chars_provisioned_24b463b8fdcb_1f777de59f55_c4eee7cfe32a();
    test_operator_5qi_is_dynamic_8657fc1801d6();
    test_qos_chars_not_updated_nor_removed_24b463b8fdcb();
    test_qos_chars_of_an_application_context_04d19b73dd9a();
    test_no_chars_for_a_standardized_5qi_6dd2c5d7564b();
    test_config_of_qos_chars_4afd4632b9fe();
    test_standardized_5qi_with_other_values_985268913721_c4eee7cfe32a();
    test_a3929cdfcd5d_config_of_qos_override_985268913721();
    test_sdf_res_prio_gives_the_arp_8d95ab8d151a();
    test_config_of_sdf_res_prio_8d95ab8d151a();

    pcf_mbs_policy_final();
    printf("pcf-mbs-qoschar: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
