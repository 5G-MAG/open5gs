/*
 * Unit tests of the MBS policy control of the PCF (src/pcf/mbs-policy.c, src/pcf/mbs-sbi.c and the handlers of the Npcf_MBSPolicyControl
 * and Npcf_MBSPolicyAuthorization services): the MBS Policy Association and MBS Application Session Context service operations of
 * TS 29.537, the MBS policy derivation of TS 29.513 clause 7.5.2 and the PCC rule authorization of its clause 6.5. They need no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test pcf-mbs-rows`. A test carries the board case id of
 * the sentence it checks in its name.
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "mbs-policy.h"
#include "mbs-sbi.h"
#include "nmbspolicycontrol-handler.h"
#include "nmbspolicyauth-handler.h"

static int checks, failures;
extern int __pcf_log_domain;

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

#define PLMN "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define TMGI(service) "{\"tmgi\":{\"mbsServiceId\":\"" service "\"," PLMN "}}"
#define SESSION(service) "\"mbsSessionId\":" TMGI(service)
#define FLOW "\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 224.0.0.1 5004\"]"
#define MEDIA_COMP(num, type, bw) \
    "\"" #num "\":{\"mbsMedCompNum\":" #num "," FLOW ",\"mbsMediaInfo\":{\"mbsMedType\":\"" type "\",\"maxReqMbsBwDl\":\"" bw "\"}}"
#define AUDIO_COMP(num, bw) MEDIA_COMP(num, "AUDIO", bw)
#define VIDEO_COMP(num, bw) MEDIA_COMP(num, "VIDEO", bw)
#define SERV_INFO(comps) "\"mbsServInfo\":{\"mbsMediaComps\":{" comps "}}"

static cJSON *json_or_die(const char *json)
{
    cJSON *item = cJSON_Parse(json);

    if (!item) {
        fprintf(stderr, "bad test JSON: %s\n", json);
        exit(2);
    }
    return item;
}

static OpenAPI_mbs_policy_ctxt_data_t *policy_ctxt(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_policy_ctxt_data_t *data = OpenAPI_mbs_policy_ctxt_data_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) { fprintf(stderr, "test JSON is not an MbsPolicyCtxtData: %s\n", json); exit(2); }
    return data;
}

static OpenAPI_mbs_policy_ctxt_data_update_t *policy_update(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_policy_ctxt_data_update_t *data = OpenAPI_mbs_policy_ctxt_data_update_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) { fprintf(stderr, "test JSON is not an MbsPolicyCtxtDataUpdate: %s\n", json); exit(2); }
    return data;
}

static OpenAPI_mbs_app_session_ctxt_t *app_ctxt(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_app_session_ctxt_t *data = OpenAPI_mbs_app_session_ctxt_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) { fprintf(stderr, "test JSON is not an MbsAppSessionCtxt: %s\n", json); exit(2); }
    return data;
}

static OpenAPI_mbs_app_session_ctxt_patch_t *app_patch(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_app_session_ctxt_patch_t *data = OpenAPI_mbs_app_session_ctxt_patch_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) { fprintf(stderr, "test JSON is not an MbsAppSessionCtxtPatch: %s\n", json); exit(2); }
    return data;
}

static OpenAPI_mbs_sess_pol_ctrl_data_t *udr_data(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_sess_pol_ctrl_data_t *data = OpenAPI_mbs_sess_pol_ctrl_data_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) { fprintf(stderr, "test JSON is not an MbsSessPolCtrlData: %s\n", json); exit(2); }
    return data;
}

static void *map_get(OpenAPI_list_t *list, const char *key)
{
    OpenAPI_lnode_t *node;

    if (!list) return NULL;
    OpenAPI_list_for_each(list, node) {
        OpenAPI_map_t *kv = node->data;
        if (kv->key && !strcmp(kv->key, key)) return kv->value;
    }
    return NULL;
}

static int map_count(OpenAPI_list_t *list) { return list ? list->count : 0; }

static OpenAPI_mbs_pcc_rule_t *rule_of(const OpenAPI_mbs_policy_decision_t *decision, int index)
{
    OpenAPI_lnode_t *node;
    int i = 0;

    if (!decision || !decision->mbs_pcc_rules) return NULL;
    OpenAPI_list_for_each(decision->mbs_pcc_rules, node)
        if (i++ == index) return ((OpenAPI_map_t *)node->data)->value;
    return NULL;
}

/* An MBS Policy Association is created; the id is kept for the tests that go on with it, and the answer stays in *answer */
static char *create_policy(const char *json, pcf_mbs_answer_t *answer)
{
    OpenAPI_mbs_policy_ctxt_data_t *request = policy_ctxt(json);
    char *id;

    memset(answer, 0, sizeof(*answer));
    pcf_mbs_policy_create(request, answer);
    OpenAPI_mbs_policy_ctxt_data_free(request);
    id = answer->policy ? ogs_strdup(answer->policy->id) : NULL;
    return id;
}

static void drop_policy(char *id)
{
    pcf_mbs_answer_t answer;

    if (!id) return;
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_delete(id, &answer);
    pcf_mbs_answer_clear(&answer);
    ogs_free(id);
}

static char *create_appctx(const char *json, pcf_mbs_answer_t *answer)
{
    OpenAPI_mbs_app_session_ctxt_t *request = app_ctxt(json);
    char *id;

    memset(answer, 0, sizeof(*answer));
    pcf_mbs_appctx_create(request, answer);
    OpenAPI_mbs_app_session_ctxt_free(request);
    id = answer->appctx ? ogs_strdup(answer->appctx->id) : NULL;
    return id;
}

static void drop_appctx(char *id)
{
    pcf_mbs_answer_t answer;

    if (!id) return;
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_delete(id, &answer);
    pcf_mbs_answer_clear(&answer);
    ogs_free(id);
}

static void charging_on(OpenAPI_metering_method_e method)
{
    pcf_mbs_config_t *config = pcf_mbs_config();

    config->charging = true;
    config->charging_rating_group = 7000;
    config->charging_metering = method;
}

static void config_reset(void)
{
    pcf_mbs_config_default(pcf_mbs_config());
}

/*
 * TS 29.513 V19.7.0 clause 6.5.2: “Using the authorization process, the PCF determines whether the broadcast and multicast service is authorized. If so, the MBS PCC rules are created, modified and/or removed. If the received MBS service information is not authorized, the PCF shall reject the request with an appropriate error status code .” (case 572a45b68aa2)
 * The service information above what the operator allows is rejected with 403 and the cause MBS_SERVICE_INFO_NOT_AUTHORIZED, and
 * the PCF creates no policy for the session.
 */
static void test_572a45b68aa2_not_authorized_service_information_is_rejected_without_a_policy(void)
{
    pcf_mbs_answer_t answer;
    char *id;
    char *key;
    OpenAPI_mbs_session_id_t *session;

    pcf_mbs_config()->max_bitrate = 1000000;
    id = create_policy("{" SESSION("000201") "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK_STR("MBS_SERVICE_INFO_NOT_AUTHORIZED", answer.cause);
    CHECK(id == NULL && answer.policy == NULL && answer.data == NULL);
    {
        cJSON *item = json_or_die(TMGI("000201"));

        session = OpenAPI_mbs_session_id_parseFromJSON(item);
        cJSON_Delete(item);
    }
    key = pcf_mbs_session_key(session, false, 0);
    CHECK(pcf_mbs_policy_find_by_session(key) == NULL);
    ogs_free(key);
    OpenAPI_mbs_session_id_free(session);
    pcf_mbs_answer_clear(&answer);
    config_reset();
}

/*
 * TS 29.537 V19.3.0 Table 6.1.6.2.7-1: “NOTE 1: The "precedence" attribute is used to specify the precedence of the MBS PCC rule” (case 998b8f693769)
 * The PCF sets the precedence of every MBS PCC rule (an integer from 0 to 255), and the rules of one decision have different values.
 */
static void test_998b8f693769_the_pcf_sets_the_precedence_of_every_rule(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000202") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "2 Mbps") "," AUDIO_COMP(3, "1 Mbps")) "}", &answer);
    int i, j;

    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(answer.data && answer.data->mbs_policies && map_count(answer.data->mbs_policies->mbs_pcc_rules) == 3);
    for (i = 0; answer.data && i < 3; i++) {
        OpenAPI_mbs_pcc_rule_t *rule = rule_of(answer.data->mbs_policies, i);

        CHECK(rule != NULL);
        if (!rule) continue;
        CHECK(rule->is_precedence);
        CHECK(rule->precedence >= 0 && rule->precedence <= 255);
        for (j = 0; j < i; j++)
            CHECK(rule_of(answer.data->mbs_policies, j)->precedence != rule->precedence);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

#define ALT_ROOT "https://pcf2.example.org:7777"
#define ALT_ID "54804518-4191-46b3-955c-ac631f953ed8"

/*
 * TS 29.537 V19.3.0 Table 6.1.3.3.3.1-4: “Location | string | M | 1 | Contains an alternative URI of the resource located in an alternative PCF (service) instance towards which the request is redirected. For the case where the request is redirected to the same target via a different SCP, refer to clause 6.10.9.1 of 3GPP TS 29.500 [4].” (case 9d1c34276144)
 * The redirect answer carries the Location header with the URI of the resource at the alternative PCF, and the identifier of
 * that PCF instance in the 3gpp-Sbi-Target-Nf-Id header when it is known.
 */
static void test_9d1c34276144_the_redirect_has_the_location_of_the_resource_at_the_alternative_pcf(void)
{
    pcf_mbs_answer_t answer;
    ogs_sbi_response_t *response;

    CHECK(pcf_mbs_config_set_alternative(pcf_mbs_config(), ALT_ROOT, ALT_ID, false));
    pcf_mbs_policy_get("0e0e0e0e-0e0e-0e0e-0e0e-0e0e0e0e0e0e", &answer);
    response = pcf_mbs_redirect_response(&answer);
    CHECK(response != NULL);
    if (response) {
        CHECK_STR(ALT_ROOT "/npcf-mbspolicycontrol/v1/mbs-policies/0e0e0e0e-0e0e-0e0e-0e0e-0e0e0e0e0e0e",
                ogs_sbi_header_get(response->http.headers, "Location"));
        CHECK_STR("nfinst=" ALT_ID, ogs_sbi_header_get(response->http.headers, "3gpp-Sbi-Target-Nf-Id"));
        ogs_sbi_response_free(response);
    }
    pcf_mbs_answer_clear(&answer);
    CHECK(pcf_mbs_config_set_alternative(pcf_mbs_config(), NULL, NULL, false));
}

/*
 * TS 29.537 V19.3.0 Table 6.1.3.3.3.1-3: “RedirectResponse | O | 0..1 | 308 Permanent Redirect | Permanent redirection. (NOTE 2)” (case 4c8cba647643)
 * A GET of an Individual MBS Policy that this PCF does not hold is answered 308 when the alternative PCF is configured as permanent.
 */
static void test_4c8cba647643_a_get_of_an_unknown_policy_is_redirected_permanently(void)
{
    pcf_mbs_answer_t answer;

    CHECK(pcf_mbs_config_set_alternative(pcf_mbs_config(), ALT_ROOT, ALT_ID, true));
    pcf_mbs_policy_get("0e0e0e0e-0e0e-0e0e-0e0e-0e0e0e0e0e0e", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT, answer.status);
    CHECK(answer.location != NULL);
    pcf_mbs_answer_clear(&answer);
    CHECK(pcf_mbs_config_set_alternative(pcf_mbs_config(), NULL, NULL, false));
    pcf_mbs_policy_get("0e0e0e0e-0e0e-0e0e-0e0e-0e0e0e0e0e0e", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    pcf_mbs_answer_clear(&answer);
}

/*
 * TS 29.537 V19.3.0 Table 6.1.3.3.3.1-3: “RedirectResponse | O | 0..1 | 307 Temporary Redirect | Temporary redirection. (NOTE 2)” (case d9ea4ad702cd)
 * A GET of an Individual MBS Policy that this PCF does not hold is answered 307 when the alternative PCF is configured as temporary.
 */
static void test_d9ea4ad702cd_a_get_of_an_unknown_policy_is_redirected_temporarily(void)
{
    pcf_mbs_answer_t answer;

    CHECK(pcf_mbs_config_set_alternative(pcf_mbs_config(), ALT_ROOT, NULL, false));
    pcf_mbs_policy_get("0e0e0e0e-0e0e-0e0e-0e0e-0e0e0e0e0e0e", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT, answer.status);
    CHECK(answer.location != NULL && answer.target_nf_id == NULL);
    pcf_mbs_answer_clear(&answer);
    CHECK(pcf_mbs_config_set_alternative(pcf_mbs_config(), NULL, NULL, false));
}

/*
 * TS 29.537 V19.3.0 Table 6.1.6.2.3-1: “mbsChargingData | map(MbsChargingData) | O | 1..N | Contains the MBS Charging Decision consisting of the MBS Charging Data instance(s) applicable for the MBS Session. The key of the map shall be set to the value of the "mbsChgId" attribute of the corresponding map value encoded using the MbsChargingData data structure. | 5MBS2” (case ee4761073b59)
 * The MBS Charging Decision is the mbsChargingData map of the policy decision, and the key of an instance is its mbsChgId.
 */
static void test_ee4761073b59_b118c386d477_fd5a58374e7b_the_charging_decision_is_a_map_by_the_charging_id(void)
{
    pcf_mbs_answer_t answer;
    char *id;
    OpenAPI_lnode_t *node;

    charging_on(OpenAPI_metering_method_VOLUME);
    id = create_policy("{" SESSION("000203") ",\"suppFeat\":\"3\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    CHECK(answer.data && answer.data->mbs_policies);
    CHECK_INT(1, answer.data ? map_count(answer.data->mbs_policies->mbs_charging_data) : 0);
    if (answer.data && answer.data->mbs_policies && answer.data->mbs_policies->mbs_charging_data) {
        OpenAPI_list_for_each(answer.data->mbs_policies->mbs_charging_data, node) {
            OpenAPI_map_t *kv = node->data;
            OpenAPI_mbs_charging_data_t *chg = kv->value;

            CHECK(chg != NULL);
            CHECK_STR(kv->key, chg ? chg->mbs_chg_id : NULL);
        }
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();
}

/*
 * TS 29.537 V19.3.0 Table 5.2.3.1.1-1: “Charging key | The MBS charging key is used to determine the tariff to apply to the MBS service data flow. | Optional” (case 827398ac649a)
 * The rating group of the operator is the charging key: the MBS Charging Data carries it as mbsRatingGrp.
 */
static void test_827398ac649a_c5d73c54dfb6_the_charging_data_carries_the_rating_group_of_the_operator(void)
{
    pcf_mbs_answer_t answer;
    char *id;
    OpenAPI_mbs_charging_data_t *chg;

    charging_on(OpenAPI_metering_method_VOLUME);
    id = create_policy("{" SESSION("000204") ",\"suppFeat\":\"3\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    chg = answer.data && answer.data->mbs_policies && answer.data->mbs_policies->mbs_charging_data ?
        ((OpenAPI_map_t *)answer.data->mbs_policies->mbs_charging_data->first->data)->value : NULL;
    CHECK(chg != NULL);
    CHECK(chg && chg->is_mbs_rating_grp);
    CHECK_INT(7000, chg ? chg->mbs_rating_grp : 0);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();
}

/*
 * TS 29.537 V19.3.0 Table 5.2.3.1.1-1: “Measurement method | Indicates whether the MBS service data flow data volume, duration, combined volume/duration or event shall be measured. | Optional” (case 5507b9c8dd6a)
 * The metering method of the operator (volume, duration, combined volume and duration, or event) is that of the MBS Charging Data.
 */
static void test_5507b9c8dd6a_9773b3d64fbd_the_charging_data_carries_the_metering_method_of_the_operator(void)
{
    static const OpenAPI_metering_method_e methods[] = { OpenAPI_metering_method_VOLUME, OpenAPI_metering_method_DURATION,
        OpenAPI_metering_method_DURATION_VOLUME, OpenAPI_metering_method_EVENT };
    char session[8];
    size_t i;

    for (i = 0; i < sizeof(methods) / sizeof(methods[0]); i++) {
        pcf_mbs_answer_t answer;
        char *id, *json;
        OpenAPI_mbs_charging_data_t *chg;

        charging_on(methods[i]);
        snprintf(session, sizeof(session), "00021%d", (int)i);
        json = ogs_msprintf("{" SESSION("%s") ",\"suppFeat\":\"3\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", session);
        id = create_policy(json, &answer);
        ogs_free(json);
        chg = answer.data && answer.data->mbs_policies && answer.data->mbs_policies->mbs_charging_data ?
            ((OpenAPI_map_t *)answer.data->mbs_policies->mbs_charging_data->first->data)->value : NULL;
        CHECK(chg != NULL);
        CHECK(chg && chg->metering_method == methods[i]);
        pcf_mbs_answer_clear(&answer);
        drop_policy(id);
    }
    config_reset();
}

/*
 * TS 29.537 V19.3.0 clause 5.2.3.1.1: “An MBS PCC rule is encoded via the MbsPccRule data structure defined in clause 6.1.6.2.7 and is composed of the following information:” (case 8ab4daaaf76c)
 * With the 5MBS2 feature negotiated every MBS PCC rule refers to the MBS Charging Data instance of the decision.
 */
static void test_8ab4daaaf76c_9eec63620190_every_rule_refers_to_the_charging_data_instance_of_the_decision(void)
{
    pcf_mbs_answer_t answer;
    char *id;
    int i;

    charging_on(OpenAPI_metering_method_VOLUME);
    id = create_policy("{" SESSION("000220") ",\"suppFeat\":\"3\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "2 Mbps")) "}", &answer);
    CHECK(answer.data && answer.data->mbs_policies && map_count(answer.data->mbs_policies->mbs_pcc_rules) == 2);
    for (i = 0; answer.data && i < 2; i++) {
        OpenAPI_mbs_pcc_rule_t *rule = rule_of(answer.data->mbs_policies, i);

        CHECK(rule && rule->ref_mbs_chg_data && rule->ref_mbs_chg_data->count == 1);
        CHECK(rule && rule->ref_mbs_chg_data &&
                map_get(answer.data->mbs_policies->mbs_charging_data, rule->ref_mbs_chg_data->first->data) != NULL);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();
}

/*
 * TS 29.537 V19.3.0 Table 6.1.6.2.7-1: “refMbsChgData | array(string) | O | 1..N | Contains one or several reference(s) to the MBS Charging Data instance(s) to be applied for this MBS PCC Rule. Each array element contains a string that corresponds to the value of the "mbsChgId" attribute of the MbsChargingData data type encoding the referenced MBS Charging Data. (NOTE 2, NOTE 4) | 5MBS2” (case b260fe7c891d)
 * Without the 5MBS2 feature a rule has no refMbsChgData; with it the array has one string, the mbsChgId of the instance.
 */
static void test_b260fe7c891d_the_rule_has_the_charging_references_only_with_the_feature(void)
{
    pcf_mbs_answer_t answer;
    char *id;
    OpenAPI_mbs_pcc_rule_t *rule;

    charging_on(OpenAPI_metering_method_VOLUME);
    id = create_policy("{" SESSION("000221") ",\"suppFeat\":\"1\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    rule = answer.data ? rule_of(answer.data->mbs_policies, 0) : NULL;
    CHECK(rule != NULL && rule->ref_mbs_chg_data == NULL);
    CHECK(answer.data && answer.data->mbs_policies && answer.data->mbs_policies->mbs_charging_data == NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    id = create_policy("{" SESSION("000222") ",\"suppFeat\":\"3\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    rule = answer.data ? rule_of(answer.data->mbs_policies, 0) : NULL;
    CHECK(rule != NULL && rule->ref_mbs_chg_data != NULL && rule->ref_mbs_chg_data->count == 1);
    CHECK_STR("chg-1", rule && rule->ref_mbs_chg_data ? rule->ref_mbs_chg_data->first->data : NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();
}

/*
 * TS 29.537 V19.3.0 Table 6.1.8-1: “1 | AreaSessPolicy | This feature indicates the support of the Area Session Policy ID related handling for location-dependent MBS services. The following functionalities are supported: - Support the provisioning of the Area Session Policy ID to the PCF for MBS Sessions that are instances of a location-dependent MBS service.” (case bbe5162ff881)
 * The PCF offers the 5MBS2 feature, MBS Charging Data provisioning within the MBS PCC rules, when it is configured to charge: it is
 * negotiated when the consumer offers it, and not when the PCF has no charging to provision.
 */
static void test_bbe5162ff881_the_5mbs2_feature_is_offered_when_charging_is_configured(void)
{
    pcf_mbs_answer_t answer;
    char *id;

    id = create_policy("{" SESSION("000223") ",\"suppFeat\":\"3\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    CHECK_STR("1", answer.data ? answer.data->supp_feat : NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    charging_on(OpenAPI_metering_method_VOLUME);
    id = create_policy("{" SESSION("000224") ",\"suppFeat\":\"3\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    CHECK_STR("3", answer.data ? answer.data->supp_feat : NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();
}

/*
 * TS 29.537 V19.3.0 clause 5.2.3.2.6: “During the lifetime of the MBS Policy Association, the PCF may update and/or remove previously provisioned MBS Charging Data instance(s).” (case a21f03841e6d)
 * The PCF provisions the MBS Charging Data with the first decision and in each answer to an update of the association it still names
 * the instance that the rules refer to, so the consumer is never left with a rule that refers to nothing.
 */
static void test_a21f03841e6d_the_charging_data_of_an_update_answer_is_consistent_with_its_rules(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_policy_ctxt_data_update_t *update;
    char *id;
    int i;

    charging_on(OpenAPI_metering_method_VOLUME);
    id = create_policy("{" SESSION("000225") ",\"suppFeat\":\"3\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    CHECK_INT(1, answer.data ? map_count(answer.data->mbs_policies->mbs_charging_data) : 0);
    pcf_mbs_answer_clear(&answer);

    update = policy_update("{" SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "2 Mbps")) "}");
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_update(id, update, &answer);
    OpenAPI_mbs_policy_ctxt_data_update_free(update);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->mbs_policies);
    for (i = 0; answer.data && answer.data->mbs_policies && i < map_count(answer.data->mbs_policies->mbs_pcc_rules); i++) {
        OpenAPI_mbs_pcc_rule_t *rule = rule_of(answer.data->mbs_policies, i);

        if (!rule || !rule->ref_mbs_chg_data) continue;
        CHECK(map_get(answer.data->mbs_policies->mbs_charging_data, rule->ref_mbs_chg_data->first->data) != NULL);
    }
    pcf_mbs_answer_clear(&answer);

    /* a retrieval gives the complete policy: both rules, and the one instance that they refer to */
    pcf_mbs_policy_get(id, &answer);
    CHECK(answer.data && answer.data->mbs_policies && map_count(answer.data->mbs_policies->mbs_charging_data) == 1);
    CHECK(answer.data && answer.data->mbs_policies && map_count(answer.data->mbs_policies->mbs_pcc_rules) == 2);
    for (i = 0; answer.data && answer.data->mbs_policies && i < map_count(answer.data->mbs_policies->mbs_pcc_rules); i++) {
        OpenAPI_mbs_pcc_rule_t *rule = rule_of(answer.data->mbs_policies, i);

        CHECK(rule && rule->ref_mbs_chg_data && rule->ref_mbs_chg_data->count == 1);
        if (rule && rule->ref_mbs_chg_data && rule->ref_mbs_chg_data->count)
            CHECK(map_get(answer.data->mbs_policies->mbs_charging_data, rule->ref_mbs_chg_data->first->data) != NULL);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();
}

/* What the BSF side or the SBI would have taken: the handler sends its answer here */
typedef struct reply_s {
    int answers;
    int status;
    char *content;
    char *location;
    char *target;
    char *cause;
} reply_t;
static reply_t reply;
static int dummy_stream;

static void reply_clear(void)
{
    if (reply.content) ogs_free(reply.content);
    if (reply.location) ogs_free(reply.location);
    if (reply.target) ogs_free(reply.target);
    if (reply.cause) ogs_free(reply.cause);
    memset(&reply, 0, sizeof(reply));
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream);
char *__wrap_ogs_sbi_server_uri(ogs_sbi_server_t *server, ogs_sbi_header_t *h);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *value;

    (void)stream;
    reply_clear();
    reply.answers = 1;
    reply.status = response->status;
    if (response->http.content) reply.content = ogs_strdup(response->http.content);
    if ((value = ogs_sbi_header_get(response->http.headers, "Location"))) reply.location = ogs_strdup(value);
    if ((value = ogs_sbi_header_get(response->http.headers, "3gpp-Sbi-Target-Nf-Id"))) reply.target = ogs_strdup(value);
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)stream; (void)message; (void)title; (void)detail;
    reply_clear();
    reply.answers = 1;
    reply.status = status;
    if (cause) reply.cause = ogs_strdup(cause);
    return true;
}

ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream)
{
    return (ogs_sbi_server_t *)stream;
}

char *__wrap_ogs_sbi_server_uri(ogs_sbi_server_t *server, ogs_sbi_header_t *h)
{
    (void)server;
    return ogs_msprintf("http://pcf.example:7777/%s/%s/%s/%s", h->service.name, h->api.version, h->resource.component[0],
            h->resource.component[1]);
}

/* One request to the mbs-policies resources as the SBI hands it to the handler: built as a consumer builds it and parsed */
static void policy_call(const char *method, const char *id, const char *operation, const char *body)
{
    ogs_sbi_message_t message, parsed;
    ogs_sbi_request_t *request;
    cJSON *item = NULL;
    char *uri;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)method;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_npcf_mbspolicycontrol);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_POLICIES;
    message.h.resource.component[1] = (char *)id;
    message.h.resource.component[2] = (char *)operation;
    if (body && !operation) {
        item = json_or_die(body);
        message.MbsPolicyCtxtData = OpenAPI_mbs_policy_ctxt_data_parseFromJSON(item);
    } else if (body) {
        item = json_or_die(body);
        message.MbsPolicyCtxtDataUpdate = OpenAPI_mbs_policy_ctxt_data_update_parseFromJSON(item);
    }
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    if (item) cJSON_Delete(item);
    if (message.MbsPolicyCtxtData) OpenAPI_mbs_policy_ctxt_data_free(message.MbsPolicyCtxtData);
    if (message.MbsPolicyCtxtDataUpdate) OpenAPI_mbs_policy_ctxt_data_update_free(message.MbsPolicyCtxtDataUpdate);
    if (!request) exit(2);

    uri = id ? (operation ? ogs_msprintf("/npcf-mbspolicycontrol/v1/mbs-policies/%s/%s", id, operation) :
                ogs_msprintf("/npcf-mbspolicycontrol/v1/mbs-policies/%s", id)) :
        ogs_strdup("/npcf-mbspolicycontrol/v1/mbs-policies");
    ogs_sbi_header_free(&request->h);
    memset(&request->h, 0, sizeof(request->h));
    request->h.method = ogs_strdup(method);
    request->h.uri = uri;
    CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
    reply_clear();
    pcf_nmbspolicycontrol_handle((ogs_sbi_stream_t *)&dummy_stream, &parsed);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);
}

/*
 * TS 29.537 V19.3.0 clause 6.1.3.1: “Table 6.1.3.1-1 provides an overview of the resources and applicable HTTP methods defined for the Npcf_MBSPolicyControl API.” (case d3972c70f107)
 * The overview of the resources: POST on the MBS Policies collection creates, GET and DELETE on the Individual MBS Policy resource
 * retrieve and delete, and the custom operation update (POST) of it updates. The requests are handled as the SBI hands them over.
 */
static void test_d3972c70f107_the_resources_and_methods_of_the_overview_are_handled(void)
{
    char *id;
    cJSON *body;

    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000230") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    CHECK(reply.location && strstr(reply.location, "/npcf-mbspolicycontrol/v1/mbs-policies/"));
    id = reply.location ? ogs_strdup(strrchr(reply.location, '/') + 1) : NULL;
    CHECK(id != NULL);
    if (!id) return;

    policy_call(OGS_SBI_HTTP_METHOD_GET, id, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply.content ? cJSON_Parse(reply.content) : NULL;
    CHECK(body != NULL && cJSON_GetObjectItemCaseSensitive(body, "mbsPolicyCtxtData") != NULL);
    if (body) cJSON_Delete(body);

    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{" SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);

    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    policy_call(OGS_SBI_HTTP_METHOD_GET, id, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, reply.status);
    ogs_free(id);
}

/* The second group of tests: the MBS policy derivation, the binding of the MBS session and the error cases of the PCF */

static bool map_has(OpenAPI_list_t *list, const char *key)
{
    OpenAPI_lnode_t *node;

    if (!list) return false;
    OpenAPI_list_for_each(list, node) {
        OpenAPI_map_t *kv = node->data;
        if (kv->key && !strcmp(kv->key, key)) return true;
    }
    return false;
}

static OpenAPI_mbs_qos_dec_t *qos_n(const OpenAPI_mbs_policy_decision_t *decision, int num)
{
    char key[16];

    snprintf(key, sizeof(key), "qos-%d", num);
    return decision ? map_get(decision->mbs_qos_decs, key) : NULL;
}

static OpenAPI_mbs_pcc_rule_t *rule_n(const OpenAPI_mbs_policy_decision_t *decision, int num)
{
    char key[16];

    snprintf(key, sizeof(key), "rule-%d", num);
    return decision ? map_get(decision->mbs_pcc_rules, key) : NULL;
}

static uint64_t rate(const char *text)
{
    return text ? ogs_sbi_bitrate_from_string((char *)text) : 0;
}

static char *session_key_of(const char *tmgi_json, bool area, int area_id)
{
    cJSON *item = json_or_die(tmgi_json);
    OpenAPI_mbs_session_id_t *session = OpenAPI_mbs_session_id_parseFromJSON(item);
    char *key = pcf_mbs_session_key(session, area, area_id);

    cJSON_Delete(item);
    OpenAPI_mbs_session_id_free(session);
    return key;
}

/* A service information update of an Individual MBS Policy; the answer is left in *answer */
static void update_policy(const char *id, const char *json, pcf_mbs_answer_t *answer)
{
    OpenAPI_mbs_policy_ctxt_data_update_t *request = policy_update(json);

    memset(answer, 0, sizeof(*answer));
    pcf_mbs_policy_update(id, request, answer);
    OpenAPI_mbs_policy_ctxt_data_update_free(request);
}

/* A modification of the service information of an Individual MBS Application Session Context */
static void patch_appctx(const char *id, const char *json, pcf_mbs_answer_t *answer)
{
    OpenAPI_mbs_app_session_ctxt_patch_t *request = app_patch(json);

    memset(answer, 0, sizeof(*answer));
    pcf_mbs_appctx_update(id, request, answer);
    OpenAPI_mbs_app_session_ctxt_patch_free(request);
}

/*
 * TS 23.247 V19.3.0 clause 9.2.2.1: “- When the PCF has created the "MBS Policy Association", the PCF may provide policy information as defined above.” (case 002302b75472)
 * The PCF that has created the MBS Policy Association provides the policy information in the answer of the creation: the
 * association exists and the answer carries the MBS PCC rule and the MBS QoS decision of the media component.
 */
static void test_002302b75472_the_created_association_provides_the_policy_information(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000301") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);

    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(id != NULL && pcf_mbs_policy_find(id) != NULL);
    CHECK(answer.data && answer.data->mbs_policies);
    if (answer.data && answer.data->mbs_policies) {
        CHECK(rule_n(answer.data->mbs_policies, 1) != NULL);
        CHECK(qos_n(answer.data->mbs_policies, 1) != NULL);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

static bool members_within(const cJSON *object, const char *const *allowed, int count)
{
    const cJSON *member;

    for (member = object ? object->child : NULL; member; member = member->next) {
        int i;
        bool found = false;

        for (i = 0; i < count; i++)
            if (member->string && !strcmp(member->string, allowed[i])) found = true;
        if (!found) return false;
    }
    return true;
}

/*
 * TS 23.247 V19.3.0 clause 9.2.2.1: “As part of this service, the PCF may provide the NF Service Consumer, e.g. MB-SMF, with policy information for the MBS Session that may contain (the details are defined in clause 6.10):” (case 90ab1c0f8e88)
 * The policy information is conveyed in MbsPolicyData.mbsPolicies, and its members are the members of the MbsPolicyDecision,
 * the MbsPccRule and the MbsQosDec data types of the pinned OpenAPI file (TS29537_Npcf_MBSPolicyControl.yaml, V19.4.0).
 */
static void test_90ab1c0f8e88_the_policy_information_has_the_members_of_the_openapi_types(void)
{
    static const char *const decision_members[] = { "mbsPccRules", "mbsQosDecs", "mbsQosChars", "authMbsSessAmbr", "mbsPcrts",
        "mbsChargingData" };
    static const char *const rule_members[] = { "mbsPccRuleId", "mbsDlIpFlowInfo", "precedence", "refMbsQosDec", "refMbsChgData" };
    static const char *const qos_members[] = { "mbsQosId", "5qi", "priorityLevel", "mbrDl", "gbrDl", "arp", "averWindow",
        "mbsMaxDataBurstVol" };
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000302") ",\"mbsServInfo\":{\"mbsSessionAmbr\":\"5 Mbps\",\"mbsMediaComps\":{"
            AUDIO_COMP(1, "1 Mbps") "}}}", &answer);
    cJSON *json = answer.data ? OpenAPI_mbs_policy_data_convertToJSON(answer.data) : NULL;
    const cJSON *policies = json ? cJSON_GetObjectItemCaseSensitive(json, "mbsPolicies") : NULL;
    const cJSON *rules = policies ? cJSON_GetObjectItemCaseSensitive(policies, "mbsPccRules") : NULL;
    const cJSON *decs = policies ? cJSON_GetObjectItemCaseSensitive(policies, "mbsQosDecs") : NULL;

    CHECK(policies != NULL);
    CHECK(members_within(policies, decision_members, 6));
    CHECK(cJSON_GetObjectItemCaseSensitive(policies, "mbsPccRules") != NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(policies, "mbsQosDecs") != NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(policies, "authMbsSessAmbr") != NULL);
    CHECK(rules && members_within(rules->child, rule_members, 5));
    CHECK(decs && members_within(decs->child, qos_members, 8));
    if (json) cJSON_Delete(json);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 23.247 V19.3.0 clause 9.2.2.1: “- PCC rule information.” (case 16f275876d59)
 * The policy information has the MBS PCC rules: one rule for each media component, with the flow descriptions of the component
 * and the reference to the MBS QoS decision of the component.
 */
static void test_16f275876d59_the_policy_information_has_one_pcc_rule_for_each_media_component(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000303") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "2 Mbps")) "}", &answer);
    int num;

    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(answer.data && answer.data->mbs_policies && map_count(answer.data->mbs_policies->mbs_pcc_rules) == 2);
    for (num = 1; answer.data && num <= 2; num++) {
        OpenAPI_mbs_pcc_rule_t *rule = rule_n(answer.data->mbs_policies, num);
        char ref[16];

        CHECK(rule != NULL);
        if (!rule) continue;
        snprintf(ref, sizeof(ref), "qos-%d", num);
        CHECK(rule->mbs_dl_ip_flow_info && rule->mbs_dl_ip_flow_info->count == 1);
        if (rule->mbs_dl_ip_flow_info && rule->mbs_dl_ip_flow_info->count)
            CHECK_STR("permit out 17 from 10.0.0.1 to 224.0.0.1 5004", rule->mbs_dl_ip_flow_info->first->data);
        CHECK(rule->ref_mbs_qos_dec && rule->ref_mbs_qos_dec->count == 1);
        if (rule->ref_mbs_qos_dec && rule->ref_mbs_qos_dec->count)
            CHECK_STR(ref, rule->ref_mbs_qos_dec->first->data);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 23.247 V19.3.0 clause 9.2.2.1: “- Policy information applicable for an entire MBS Session.” (case 55681ee9dfe9)
 * The policy information of the entire MBS session is the authorized MBS Session-AMBR: the one of the service information, and
 * the one of the operator when the operator configured it.
 */
static void test_55681ee9dfe9_the_policy_information_has_the_session_ambr_of_the_entire_session(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000304") ",\"mbsServInfo\":{\"mbsSessionAmbr\":\"5 Mbps\",\"mbsMediaComps\":{"
            AUDIO_COMP(1, "1 Mbps") "}}}", &answer);
    char *id2;

    CHECK(answer.data && answer.data->mbs_policies);
    CHECK_STR("5 Mbps", answer.data && answer.data->mbs_policies ? answer.data->mbs_policies->auth_mbs_sess_ambr : NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    pcf_mbs_config()->session_ambr = ogs_strdup("3 Mbps");
    id2 = create_policy("{" SESSION("000305") ",\"mbsServInfo\":{\"mbsSessionAmbr\":\"5 Mbps\",\"mbsMediaComps\":{"
            AUDIO_COMP(1, "1 Mbps") "}}}", &answer);
    CHECK_STR("3 Mbps", answer.data && answer.data->mbs_policies ? answer.data->mbs_policies->auth_mbs_sess_ambr : NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id2);
    config_reset();
}

/*
 * TS 23.247 V19.3.0 clause 9.2.2.1: “When a Policy Control Request Trigger condition is met the NF Service Consumer, e.g. MB-SMF, requests the update of the MBS Policy Association by providing information on the condition(s) that have been met using Npcf_MBSPolicyControl_Update. The PCF may provide updated policy information for the MBS session to the NF Service Consumer.” (case e45704a88e97)
 * An update of the MBS service information that changes the policy gives the consumer the updated policy information (the MBS QoS
 * decision with the new rate), and an update that changes nothing gives it none.
 */
static void test_e45704a88e97_the_updated_policy_information_is_provided_to_the_consumer(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000306") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);

    pcf_mbs_answer_clear(&answer);
    update_policy(id, "{" SERV_INFO(AUDIO_COMP(1, "3 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->mbs_policies);
    if (answer.data && answer.data->mbs_policies)
        CHECK_INT(3000000, rate(qos_n(answer.data->mbs_policies, 1) ? qos_n(answer.data->mbs_policies, 1)->mbr_dl : NULL));
    pcf_mbs_answer_clear(&answer);

    update_policy(id, "{" SERV_INFO(AUDIO_COMP(1, "3 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->mbs_policies == NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 23.247 V19.3.0 clause 7.1.1.3: “23. If the PCF is not handling the MBS Session ID, the PCF uses the BSF Register service to check whether there is already a PCF serving the MBS session. If so, the PCF skips steps 24 to 26 and indicates in step 27 that the PCF serving the MBS session shall be contacted.” (case 25f47111cf46)
 * The PCF that does not handle the MBS session ID checks the BSF (the Create has no service information and this PCF has no
 * association for the session), the PCF that handles it does not, and the PCF that the BSF names is the one to contact: its
 * apiRoot and its instance identifier are taken from the binding that the BSF returns.
 */
static void test_25f47111cf46_the_pcf_that_does_not_handle_the_session_checks_the_bsf(void)
{
    OpenAPI_mbs_policy_ctxt_data_t *plain = policy_ctxt("{" SESSION("000307") "}");
    pcf_mbs_answer_t answer;
    char *base = session_key_of(TMGI("000307"), false, 0);
    char *id, *root, *target;
    cJSON *existing;

    CHECK(!pcf_mbs_session_in_use(base));
    CHECK(pcf_mbs_bsf_check_wanted(plain, PCF_MBS_FEATURE_AREA_SESS_POLICY, pcf_mbs_session_in_use(base), false));

    id = create_policy("{" SESSION("000307") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    pcf_mbs_answer_clear(&answer);
    CHECK(pcf_mbs_session_in_use(base));
    CHECK(!pcf_mbs_bsf_check_wanted(plain, PCF_MBS_FEATURE_AREA_SESS_POLICY, pcf_mbs_session_in_use(base), false));
    drop_policy(id);

    existing = json_or_die("{\"pcfFqdn\":\"pcf2.example.org\",\"pcfId\":\"" ALT_ID "\"}");
    root = pcf_mbs_binding_api_root("https", existing);
    target = pcf_mbs_binding_target_nf_id(existing);
    CHECK_STR("https://pcf2.example.org", root);
    CHECK_STR("nfinst=" ALT_ID, target);
    if (root) ogs_free(root);
    if (target) ogs_free(target);
    cJSON_Delete(existing);
    ogs_free(base);
    OpenAPI_mbs_policy_ctxt_data_free(plain);
}

/*
 * TS 23.247 V19.3.0 clause 7.1.1.3: “If PCF receives MBS Service Information from the MB-SMF, the PCF performs the subsequent steps 23 to 26. If the PCF does not receive MBS Service Information from the MB-SMF, but has previously determined policy information for the MBS session (see step 16) corresponding to the MBS Session ID (and Area Session Policy ID for location dependent MBS) received from the MB-SMF, the PCF continues with step 27.” (case 046979b75c65)
 * TS 23.247 V19.3.0 clause 7.1.1.3: “15. [Optional] The PCF may retrieve authorization information for the MBS session from the UDR (see clause 6.10.2) and takes it into account for the subsequent authorization and QoS allowance check.” (case 046979b75c65)
 * A Create without service information gets the policy information that the PCF determined for the session before (the answer
 * has it), and the authorization information of the UDR is taken into account for the QoS allowance check of a Create with it.
 */
static void test_046979b75c65_the_create_without_service_information_takes_the_policy_determined_before(void)
{
    pcf_mbs_answer_t answer;
    char *app = create_appctx("{" SESSION("000308") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    char *id;
    OpenAPI_mbs_sess_pol_ctrl_data_t *udr = udr_data("{\"5qis\":[2]}");
    OpenAPI_mbs_policy_ctxt_data_t *request;

    pcf_mbs_answer_clear(&answer);
    id = create_policy("{" SESSION("000308") "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(answer.data && answer.data->mbs_policies && rule_n(answer.data->mbs_policies, 1) != NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    drop_appctx(app);

    /* the data of the UDR allow the 5QI 2 only, and the audio component has the 5QI 1 */
    request = policy_ctxt("{" SESSION("000309") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    pcf_mbs_policy_create_with(request, udr, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK_STR("MBS_SERVICE_INFO_NOT_AUTHORIZED", answer.cause);
    pcf_mbs_answer_clear(&answer);
    OpenAPI_mbs_policy_ctxt_data_free(request);
    request = policy_ctxt("{" SESSION("000309") "," SERV_INFO(VIDEO_COMP(1, "1 Mbps")) "}");
    pcf_mbs_policy_create_with(request, udr, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    id = answer.policy ? ogs_strdup(answer.policy->id) : NULL;
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    OpenAPI_mbs_policy_ctxt_data_free(request);
    OpenAPI_mbs_sess_pol_ctrl_data_free(udr);
}

/*
 * TS 23.247 V19.3.0 clause 7.1.1.3: “15. [Optional] The PCF may retrieve authorization information for the MBS session from the UDR (see clause 6.10.2) and takes it into account for the subsequent authorization and QoS allowance check.” (case 5d47bc7e9103)
 * The same for the Create of an MBS Application Session Context of the AF, NEF or MBSF: the data of the UDR bound the authorization.
 */
static void test_5d47bc7e9103_the_udr_data_bound_the_authorization_of_the_application_session_context(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_sess_pol_ctrl_data_t *udr = udr_data("{\"5qis\":[2]}");
    OpenAPI_mbs_app_session_ctxt_t *request = app_ctxt("{" SESSION("000310") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    char *id;

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_create_with(request, udr, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK_STR("MBS_SERVICE_INFO_NOT_AUTHORIZED", answer.cause);
    CHECK(answer.appctx == NULL);
    pcf_mbs_answer_clear(&answer);
    OpenAPI_mbs_app_session_ctxt_free(request);

    request = app_ctxt("{" SESSION("000310") "," SERV_INFO(VIDEO_COMP(1, "1 Mbps")) "}");
    pcf_mbs_appctx_create_with(request, udr, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    id = answer.appctx ? ogs_strdup(answer.appctx->id) : NULL;
    pcf_mbs_answer_clear(&answer);
    drop_appctx(id);
    OpenAPI_mbs_app_session_ctxt_free(request);
    OpenAPI_mbs_sess_pol_ctrl_data_free(udr);
}

/*
 * TS 23.247 V19.3.0 clause 7.1.1.7: “the PCF derives the update for the QoS parameters based on the received MBS Service Information and determines whether this new QoS is allowed.” (case 337a6e8b39e7)
 * TS 23.247 V19.3.0 clause 7.1.1.7: “If the policy information for the MBS session has changed, the PCF shall provide an indication that the PCF has to be contacted.” (case 337a6e8b39e7)
 * TS 29.537 V19.4.0 clause 5.3.2.3.2: “- the PCF shall update the associated "Individual MBS Application Session Context" resource accordingly and respond to the NF service consumer with either an HTTP "200 OK" status code with the response body containing a representation of the updated resource within the MbsAppSessionCtxt data structure, or an HTTP "204 No Content" status code; and” (case df747dc03d1f)
 * TS 29.537 V19.4.0 clause 5.3.2.3.2: “- if the authorized MBS policies have been changed, the PCF shall include the "contactPcfInd" attribute set to "true" within the returned MbsAppSessionCtxt data structure to indicate that the PCF shall be contacted, i.e. to indicate to the NF service consumer (e.g., MB-SMF) that it needs to trigger the MBS Policy Association Update procedure, as defined in clause 5.2.2.3, to receive updated MBS policies from the PCF;” (case df747dc03d1f)
 * An authorized update that changes the policy gets the contactPcfInd with the value true, an update that changes nothing does not,
 * and an update whose QoS is not allowed is rejected and leaves the policy as it was.
 */
static void test_337a6e8b39e7_df747dc03d1f_the_changed_policy_has_the_indication_that_the_pcf_has_to_be_contacted(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_appctx("{" SESSION("000311") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    char *key = session_key_of(TMGI("000311"), false, 0);
    const OpenAPI_mbs_policy_decision_t *held;

    pcf_mbs_answer_clear(&answer);
    patch_appctx(id, "{" SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.app_data && answer.app_data->is_contact_pcf_ind && answer.app_data->contact_pcf_ind);
    held = pcf_mbs_authorized_decision(key);
    CHECK_INT(2000000, rate(qos_n(held, 1) ? qos_n(held, 1)->mbr_dl : NULL));
    pcf_mbs_answer_clear(&answer);

    patch_appctx(id, "{" SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, answer.status);
    CHECK(answer.app_data == NULL);
    pcf_mbs_answer_clear(&answer);

    pcf_mbs_config()->max_bitrate = 1000000;
    patch_appctx(id, "{" SERV_INFO(AUDIO_COMP(1, "5 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK_STR("MBS_SERVICE_INFO_NOT_AUTHORIZED", answer.cause);
    held = pcf_mbs_authorized_decision(key);
    CHECK_INT(2000000, rate(qos_n(held, 1) ? qos_n(held, 1)->mbr_dl : NULL));
    pcf_mbs_answer_clear(&answer);
    config_reset();
    ogs_free(key);
    drop_appctx(id);
}

/*
 * TS 23.247 V19.3.0 clause 6.10.1: “The PCF shall perform the session binding based on the MBS Session ID” (case 1297ac909598)
 * TS 23.247 V19.3.0 clause 6.10.1: “Area Session Policy ID is used together with MBS Session ID to associate the AF Session information with the location dependent MBS Session in a specific MBS service area.” (case 1297ac909598)
 * The AF session information of a location-dependent MBS session is bound to the MBS session with the Area Session Policy ID that
 * the PCF assigned together with the MBS Session ID: a Create with both gets it, one with another ID or with none does not.
 */
static void test_1297ac909598_the_binding_uses_the_session_id_with_the_area_session_policy_id(void)
{
    pcf_mbs_answer_t answer;
    char *app = create_appctx("{" SESSION("000312") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) ",\"reqForLocDepMbs\":true,\"suppFeat\":\"1\"}", &answer);
    int area = answer.app_data && answer.app_data->is_area_sess_pol_id ? answer.app_data->area_sess_pol_id : -1;
    char body[256], *id;

    CHECK(area > 0);
    pcf_mbs_answer_clear(&answer);

    snprintf(body, sizeof(body), "{" SESSION("000312") ",\"areaSessPolId\":%d,\"suppFeat\":\"1\"}", area);
    id = create_policy(body, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(answer.data && answer.data->mbs_policies && rule_n(answer.data->mbs_policies, 1) != NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    snprintf(body, sizeof(body), "{" SESSION("000312") ",\"areaSessPolId\":%d,\"suppFeat\":\"1\"}", area + 1000);
    id = create_policy(body, &answer);
    CHECK(answer.data && answer.data->mbs_policies == NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    id = create_policy("{" SESSION("000312") "}", &answer);
    CHECK(answer.data && answer.data->mbs_policies == NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    drop_appctx(app);
}

/*
 * TS 29.513 V19.7.0 clause 6.5.1: “The PCF shall perform MBS session binding based on the MBS Session ID.” (case 883d9c5a1496)
 * The binding of a Create that has no service information is by the MBS session ID: each MBS session gets the policy of its own
 * application session context, and a session that has none gets none.
 */
static void test_883d9c5a1496_the_binding_is_by_the_mbs_session_id(void)
{
    pcf_mbs_answer_t answer;
    char *audio = create_appctx("{" SESSION("000313") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    char *video;
    char *id;

    pcf_mbs_answer_clear(&answer);
    video = create_appctx("{" SESSION("000314") "," SERV_INFO(VIDEO_COMP(1, "3 Mbps")) "}", &answer);
    pcf_mbs_answer_clear(&answer);

    id = create_policy("{" SESSION("000314") "}", &answer);
    CHECK(answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1) != NULL);
    if (answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1)) {
        CHECK_INT(2, qos_n(answer.data->mbs_policies, 1)->_5qi);
        CHECK_INT(3000000, rate(qos_n(answer.data->mbs_policies, 1)->mbr_dl));
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    id = create_policy("{" SESSION("000313") "}", &answer);
    CHECK(answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1) != NULL);
    if (answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1))
        CHECK_INT(1, qos_n(answer.data->mbs_policies, 1)->_5qi);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    id = create_policy("{" SESSION("000315") "}", &answer);
    CHECK(answer.data && answer.data->mbs_policies == NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    drop_appctx(audio);
    drop_appctx(video);
}

/*
 * TS 29.513 V19.7.0 clause 6.5.1: “the PCF shall perform MBS session binding and associate the MBS session with the existing IP data flows within the AF session information” (case fecf4686ea8b)
 * The Create and the Update of the MB-SMF without service information are associated with the AF session information of the MBS
 * session: the Create gets its policies, and the Update gets the changes that the AF made after it.
 */
static void test_fecf4686ea8b_the_request_without_service_information_is_associated_with_the_af_session(void)
{
    pcf_mbs_answer_t answer;
    char *app = create_appctx("{" SESSION("000316") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    char *id;

    pcf_mbs_answer_clear(&answer);
    id = create_policy("{" SESSION("000316") "}", &answer);
    CHECK(answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1) != NULL);
    if (answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1))
        CHECK_INT(1000000, rate(qos_n(answer.data->mbs_policies, 1)->mbr_dl));
    pcf_mbs_answer_clear(&answer);

    patch_appctx(app, "{" SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}", &answer);
    pcf_mbs_answer_clear(&answer);
    update_policy(id, "{}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1) != NULL);
    if (answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1))
        CHECK_INT(2000000, rate(qos_n(answer.data->mbs_policies, 1)->mbr_dl));
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    drop_appctx(app);
}

/*
 * TS 29.513 V19.7.0 clause 6.5.2: “- When the MBS Service Information is received from the MB-SMF. In this case, no session binding is performed.” (case 3810fcc15571)
 * The service information that the MB-SMF gives is authorized as it is: the policy of the answer is derived from it and not
 * from the AF session information of the same MBS session, which stays as it was.
 */
static void test_3810fcc15571_the_service_information_of_the_mb_smf_is_not_bound_to_the_af_session(void)
{
    pcf_mbs_answer_t answer;
    char *app = create_appctx("{" SESSION("000317") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    char *key = session_key_of(TMGI("000317"), false, 0);
    char *id;
    const OpenAPI_mbs_policy_decision_t *held;

    pcf_mbs_answer_clear(&answer);
    id = create_policy("{" SESSION("000317") "," SERV_INFO(VIDEO_COMP(1, "2 Mbps")) "}", &answer);
    CHECK(answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1) != NULL);
    if (answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1)) {
        CHECK_INT(2, qos_n(answer.data->mbs_policies, 1)->_5qi);
        CHECK_INT(2000000, rate(qos_n(answer.data->mbs_policies, 1)->mbr_dl));
    }
    held = pcf_mbs_authorized_decision(key);
    CHECK(qos_n(held, 1) != NULL);
    if (qos_n(held, 1)) CHECK_INT(1, qos_n(held, 1)->_5qi);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    drop_appctx(app);
    ogs_free(key);
}

/*
 * TS 29.513 V19.7.0 clause 6.5.2: “- When the MBS Service Information is received from the AF/NEF/MBSF. In this case, the MBS PCC rule authorization occurs at the reception of the information from the AF/NEF/MBSF.” (case 370bb934b23f)
 * The service information of the AF is authorized when it is received: that of the Create beyond what the operator allows is
 * rejected and no context is made, and the authorized policies of the one that is allowed are held for the MBS session.
 */
static void test_370bb934b23f_the_service_information_of_the_af_is_authorized_when_it_is_received(void)
{
    pcf_mbs_answer_t answer;
    char *key = session_key_of(TMGI("000318"), false, 0);
    char *id;

    pcf_mbs_config()->max_bitrate = 1000000;
    id = create_appctx("{" SESSION("000318") "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK_STR("MBS_SERVICE_INFO_NOT_AUTHORIZED", answer.cause);
    CHECK(id == NULL && answer.appctx == NULL);
    CHECK(pcf_mbs_authorized_decision(key) == NULL);
    pcf_mbs_answer_clear(&answer);
    config_reset();

    id = create_appctx("{" SESSION("000318") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(rule_n(pcf_mbs_authorized_decision(key), 1) != NULL);
    pcf_mbs_answer_clear(&answer);
    drop_appctx(id);
    ogs_free(key);
}

/*
 * TS 29.513 V19.7.0 clause 6.5.2: “For the authorization of an MBS PCC rule, the PCF shall consider any 5GC specific restrictions, the MBS service information and other information available to the PCF (e.g. MBS Policy Control Data, operator policies). The PCF assigns an appropriate set of 5G QoS parameters (e.g. 5QI, QoS characteristics, ARP, GBR, MBR), that can be supported by the access network, to each MBS PCC rule.” (case 6780d97f75a3)
 * The authorization considers the restrictions of the network (the flow description that the PCF cannot handle is rejected), the
 * MBS service information (the rate it asks for) and the other information of the PCF: the policy of the operator and the MBS
 * Session policy control data.
 */
static void test_6780d97f75a3_the_authorization_considers_the_restrictions_the_information_and_the_policies(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_sess_pol_ctrl_data_t *udr = udr_data("{\"maxMbsSessionAmbr\":\"1 Mbps\",\"maxGbr\":\"1 Mbps\"}");
    OpenAPI_mbs_policy_ctxt_data_t *request;
    char *id;

    /* the restriction of the network: only a "permit out" flow description is handled */
    id = create_policy("{" SESSION("000319") ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,"
            "\"mbsFlowDescs\":[\"deny in 17 from any to any\"],\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\","
            "\"maxReqMbsBwDl\":\"1 Mbps\"}}}}}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK_STR("FILTER_RESTRICTIONS_NOT_RESPECTED", answer.cause);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    /* the policy of the operator */
    pcf_mbs_config()->max_bitrate = 1000000;
    id = create_policy("{" SESSION("000319") "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();

    /* the MBS Session policy control data of the UDR: the guaranteed rate of 2 Mbps is above the 1 Mbps that they allow */
    request = policy_ctxt("{" SESSION("000319") "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}");
    pcf_mbs_policy_create_with(request, udr, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    pcf_mbs_answer_clear(&answer);
    OpenAPI_mbs_policy_ctxt_data_free(request);

    /* what is within all of them is authorized */
    request = policy_ctxt("{" SESSION("000319") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    pcf_mbs_policy_create_with(request, udr, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    id = answer.policy ? ogs_strdup(answer.policy->id) : NULL;
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    OpenAPI_mbs_policy_ctxt_data_free(request);
    OpenAPI_mbs_sess_pol_ctrl_data_free(udr);
}

/*
 * TS 29.513 V19.7.0 clause 6.5.3: “The PCF shall supply the MBS PCC rule(s) to be installed, modified, or removed to the MB-SMF. The MB-SMF shall evaluate whether it is possible to use the existing MBS QoS flows or not, and if applicable.” (case 9873377f9bf1)
 * The update gives the rules to install (a new component), to modify (a component with another rate) and to remove (a component that
 * is gone: its key with no value).
 */
static void test_9873377f9bf1_the_pcf_supplies_the_rules_to_install_modify_and_remove(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000320") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "2 Mbps")) "}", &answer);
    const OpenAPI_mbs_policy_decision_t *delta;

    pcf_mbs_answer_clear(&answer);
    /* component 1 has another rate, component 2 is gone, component 3 is new */
    update_policy(id, "{" SERV_INFO(AUDIO_COMP(1, "3 Mbps") "," VIDEO_COMP(3, "2 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    delta = answer.data ? answer.data->mbs_policies : NULL;
    CHECK(delta != NULL);
    CHECK(map_has(delta ? delta->mbs_pcc_rules : NULL, "rule-3") && rule_n(delta, 3) != NULL);
    CHECK(map_has(delta ? delta->mbs_pcc_rules : NULL, "rule-1") && rule_n(delta, 1) != NULL);
    CHECK(map_has(delta ? delta->mbs_pcc_rules : NULL, "rule-2") && rule_n(delta, 2) == NULL);
    CHECK(qos_n(delta, 1) != NULL && rate(qos_n(delta, 1)->mbr_dl) == 3000000);
    CHECK(map_has(delta ? delta->mbs_qos_decs : NULL, "qos-2") && qos_n(delta, 2) == NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

static char *decision_text(const OpenAPI_mbs_policy_decision_t *decision)
{
    cJSON *json = decision ? OpenAPI_mbs_policy_decision_convertToJSON((OpenAPI_mbs_policy_decision_t *)decision) : NULL;
    char *text = json ? cJSON_PrintUnformatted(json) : NULL;
    char *copy = text ? ogs_strdup(text) : NULL;

    if (text) cJSON_free(text);
    if (json) cJSON_Delete(json);
    return copy;
}

/*
 * TS 23.247 V19.3.0 clause 6.10.1: “- The PCF should provision the same MBS policy information for all MBS service areas of a location dependent MBS Session.” (case 9a3c9e6512b8)
 * The service information of the instances of a location-dependent MBS session that is the same gets the same MBS policy
 * information, whatever the area (the Area Session Policy IDs differ and the policies do not).
 */
static void test_9a3c9e6512b8_the_service_areas_of_a_location_dependent_session_get_the_same_policy_information(void)
{
    pcf_mbs_answer_t answer;
    char *first, *second;
    int area_first = 0, area_second = 0;
    char *key_first, *key_second, *text_first, *text_second;
    char *info = (char *)"{" SESSION("000321") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "2 Mbps"))
            ",\"reqForLocDepMbs\":true,\"suppFeat\":\"1\"}";

    first = create_appctx(info, &answer);
    if (answer.app_data && answer.app_data->is_area_sess_pol_id) area_first = answer.app_data->area_sess_pol_id;
    pcf_mbs_answer_clear(&answer);
    second = create_appctx(info, &answer);
    if (answer.app_data && answer.app_data->is_area_sess_pol_id) area_second = answer.app_data->area_sess_pol_id;
    pcf_mbs_answer_clear(&answer);

    CHECK(area_first > 0 && area_second > 0 && area_first != area_second);
    key_first = session_key_of(TMGI("000321"), true, area_first);
    key_second = session_key_of(TMGI("000321"), true, area_second);
    text_first = decision_text(pcf_mbs_authorized_decision(key_first));
    text_second = decision_text(pcf_mbs_authorized_decision(key_second));
    CHECK(text_first != NULL && text_second != NULL);
    if (text_first && text_second) CHECK_STR(text_first, text_second);
    if (text_first) ogs_free(text_first);
    if (text_second) ogs_free(text_second);
    ogs_free(key_first);
    ogs_free(key_second);
    drop_appctx(first);
    drop_appctx(second);
}

/*
 * TS 29.513 V19.7.0 clause 7.5.2: “The PCF should per ongoing MBS session store the Authorized QoS parameters for each service data flow (as described within a mbsMedComps attribute).” (case a4d2aa4e83f3)
 * The PCF holds the authorized QoS parameters of each media component of the session: a retrieval of the policy returns them,
 * and an update changes what it holds.
 */
static void test_a4d2aa4e83f3_the_pcf_stores_the_authorized_qos_of_each_service_data_flow(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000322") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "2 Mbps")) "}", &answer);

    pcf_mbs_answer_clear(&answer);
    pcf_mbs_policy_get(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->mbs_policies);
    if (answer.data && answer.data->mbs_policies) {
        CHECK(qos_n(answer.data->mbs_policies, 1) && qos_n(answer.data->mbs_policies, 2));
        if (qos_n(answer.data->mbs_policies, 1) && qos_n(answer.data->mbs_policies, 2)) {
            CHECK_INT(1, qos_n(answer.data->mbs_policies, 1)->_5qi);
            CHECK_INT(1000000, rate(qos_n(answer.data->mbs_policies, 1)->mbr_dl));
            CHECK_INT(2, qos_n(answer.data->mbs_policies, 2)->_5qi);
            CHECK_INT(2000000, rate(qos_n(answer.data->mbs_policies, 2)->mbr_dl));
        }
    }
    pcf_mbs_answer_clear(&answer);

    update_policy(id, "{" SERV_INFO(AUDIO_COMP(1, "4 Mbps") "," VIDEO_COMP(2, "2 Mbps")) "}", &answer);
    pcf_mbs_answer_clear(&answer);
    pcf_mbs_policy_get(id, &answer);
    CHECK(answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1) != NULL);
    if (answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1))
        CHECK_INT(4000000, rate(qos_n(answer.data->mbs_policies, 1)->mbr_dl));
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 29.513 V19.7.0 Table 7.5.2-1: “NOTE 8: The PCF shall assign an Authorized Guaranteed Data Rate DL value within the limit supported by the serving network.” (case b34e57cbdc00)
 * The guaranteed rate that the PCF assigns is never above the maximum rate, whether the request asks for a minimum above it or the
 * operator's value for the guaranteed rate is above it.
 */
static void test_b34e57cbdc00_the_guaranteed_rate_is_within_the_limit_of_the_network(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000323") ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW ","
            "\"mbsMediaInfo\":{\"mbsMedType\":\"VIDEO\",\"maxReqMbsBwDl\":\"2 Mbps\",\"minReqMbsBwDl\":\"5 Mbps\"}}}}}", &answer);
    OpenAPI_mbs_qos_dec_t *dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;

    CHECK(dec != NULL && dec->gbr_dl != NULL);
    if (dec && dec->gbr_dl) CHECK_INT(2000000, rate(dec->gbr_dl));
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    pcf_mbs_config()->gbr_bitrate = 8000000;
    id = create_policy("{" SESSION("000324") "," SERV_INFO(VIDEO_COMP(1, "3 Mbps")) "}", &answer);
    dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;
    CHECK(dec != NULL && dec->gbr_dl != NULL);
    if (dec && dec->gbr_dl) CHECK_INT(3000000, rate(dec->gbr_dl));
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();
}

/*
 * TS 29.513 V19.7.0 Table 7.5.2-1: “Averaging Window may also be derived from averWindow attribute when mbsQosReq is received in the PCF.” (case e4bb244170a3)
 * The component that has the QoS requirement gets the averaging window of the requirement in its MBS QoS decision.
 */
static void test_e4bb244170a3_the_averaging_window_is_derived_from_the_qos_requirement(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000325") ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW ","
            "\"mbsQoSReq\":{\"5qi\":2,\"guarBitRate\":\"1 Mbps\",\"maxBitRate\":\"2 Mbps\",\"averWindow\":2000}}}}}", &answer);
    OpenAPI_mbs_qos_dec_t *dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;

    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(dec != NULL);
    if (dec) {
        CHECK_INT(2, dec->_5qi);
        CHECK(dec->is_aver_window);
        CHECK_INT(2000, dec->aver_window);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/* a video component that has the codec information (the specific algorithm of a codec is optional for the PCF) */
#define CODEC_COMP(max, min) \
    "\"1\":{\"mbsMedCompNum\":1," FLOW ",\"mbsMediaInfo\":{\"mbsMedType\":\"VIDEO\",\"codecs\":[\"downlink\\noffer\\nm=video 5004 RTP/AVP 96\"]," \
    "\"maxReqMbsBwDl\":\"" max "\",\"minReqMbsBwDl\":\"" min "\"}}"

/*
 * TS 29.513 V19.7.0 Table 7.5.2-1: “NOTE 4: The support of any codec specific algorithm in the PCF is optional.” (case 25bcf5e13341)
 * Implementation choice, the specification is silent on the algorithm: the PCF has no codec specific algorithm, so the 5QI of a
 * component that has codec information is the one of its media type.
 */
static void test_25bcf5e13341_the_5qi_of_a_component_with_codec_information_is_that_of_its_media_type(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000326") "," SERV_INFO(CODEC_COMP("4 Mbps", "3 Mbps")) "}", &answer);
    OpenAPI_mbs_qos_dec_t *dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;

    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(dec != NULL);
    if (dec) CHECK_INT(pcf_mbs_config()->qi_video, dec->_5qi);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 29.513 V19.7.0 Table 7.5.2-1: “NOTE 4: The support of any codec specific algorithm in the PCF is optional.” (case b646aa934013)
 * Implementation choice, the specification is silent on the algorithm: the maximum rate of a component that has codec information
 * is the maxReqMbsBwDl value that it asks for.
 */
static void test_b646aa934013_the_maximum_rate_of_a_component_with_codec_information_is_the_requested_one(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000327") "," SERV_INFO(CODEC_COMP("4 Mbps", "3 Mbps")) "}", &answer);
    OpenAPI_mbs_qos_dec_t *dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;

    CHECK(dec != NULL);
    if (dec) CHECK_INT(4000000, rate(dec->mbr_dl));
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 29.513 V19.7.0 Table 7.5.2-1: “NOTE 4: The support of any codec specific algorithm in the PCF is optional.” (case b9fb809ada23)
 * Implementation choice, the specification is silent on the algorithm: the guaranteed rate of a component that has codec
 * information is the minReqMbsBwDl value that it asks for.
 */
static void test_b9fb809ada23_the_guaranteed_rate_of_a_component_with_codec_information_is_the_requested_one(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000328") "," SERV_INFO(CODEC_COMP("4 Mbps", "3 Mbps")) "}", &answer);
    OpenAPI_mbs_qos_dec_t *dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;

    CHECK(dec != NULL && dec->gbr_dl != NULL);
    if (dec && dec->gbr_dl) CHECK_INT(3000000, rate(dec->gbr_dl));
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 29.513 V19.7.0 Table 7.5.2-1: “NOTE 1: When audio or video IP flow(s) are removed from a session, the 5QI shall keep the originally assigned value.” (case df52f9742809)
 * A component that stays when another is removed keeps the 5QI that it was assigned, also when the 5QI that the operator gives for
 * the media type has changed since (the delta has the removed rule only).
 */
static void test_df52f9742809_the_5qi_keeps_the_originally_assigned_value_when_a_flow_is_removed(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000329") "," SERV_INFO(MEDIA_COMP(1, "APPLICATION", "1 Mbps") "," AUDIO_COMP(2, "1 Mbps")) "}", &answer);
    OpenAPI_mbs_qos_dec_t *dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;
    const OpenAPI_mbs_policy_decision_t *delta;

    CHECK(dec != NULL);
    if (dec) CHECK_INT(pcf_mbs_config()->qi_application, dec->_5qi);
    pcf_mbs_answer_clear(&answer);

    pcf_mbs_config()->qi_application = 1;
    update_policy(id, "{" SERV_INFO(MEDIA_COMP(1, "APPLICATION", "1 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    delta = answer.data ? answer.data->mbs_policies : NULL;
    CHECK(delta != NULL);
    CHECK(map_has(delta ? delta->mbs_pcc_rules : NULL, "rule-2") && rule_n(delta, 2) == NULL);
    CHECK(!map_has(delta ? delta->mbs_pcc_rules : NULL, "rule-1"));
    CHECK(!map_has(delta ? delta->mbs_qos_decs : NULL, "qos-1"));
    pcf_mbs_answer_clear(&answer);
    config_reset();
    drop_policy(id);
}

/*
 * TS 29.513 V19.7.0 Table 7.5.2-1: “NOTE 2: When audio or video IP flow(s) are added to a session, the PCF shall derive the 5QI taking into account the already existing media IP flow(s) within the session.” (case 4cf0e1dbf1e7)
 * Implementation choice, the specification is silent on how the existing flows weigh: the flows that exist are not changed by the
 * flow that is added (the delta has the new rule only), and an application flow takes the 5QI of the flows of the session that
 * the table allows (1 or 2), not the one of the operator for the application type.
 */
static void test_4cf0e1dbf1e7_the_5qi_of_an_added_flow_takes_the_existing_flows_into_account(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000330") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    const OpenAPI_mbs_policy_decision_t *delta;

    pcf_mbs_answer_clear(&answer);
    pcf_mbs_config()->qi_application = 2;
    update_policy(id, "{" SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," MEDIA_COMP(2, "APPLICATION", "1 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    delta = answer.data ? answer.data->mbs_policies : NULL;
    CHECK(delta != NULL);
    CHECK(!map_has(delta ? delta->mbs_qos_decs : NULL, "qos-1"));
    CHECK(qos_n(delta, 2) != NULL);
    if (qos_n(delta, 2)) CHECK_INT(1, qos_n(delta, 2)->_5qi);
    pcf_mbs_answer_clear(&answer);
    config_reset();
    drop_policy(id);
}

/*
 * TS 29.513 V19.7.0 clause 7.5.2: “If the PCF provides a QoS information associated to an MBS PCC rule it may apply the rules in table 7.5.2-2 to combine the Authorized QoS per service data flow (as derived according to table 7.5.2-1) for all service data flows described by the corresponding MBS PCC rule.” (case f4ec926f1f0d)
 * The QoS information of an MBS PCC rule is that of the service data flows that it describes: the rule of a component refers to
 * one MBS QoS decision that has the rates and the 5QI of the component, for the flow descriptions of the rule together.
 */
static void test_f4ec926f1f0d_2b5d81416550_the_rule_has_the_qos_of_its_service_data_flows(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000331") ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,"
            "\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 224.0.0.1 5004\",\"permit out 17 from 10.0.0.1 to 224.0.0.1 5006\"],"
            "\"mbsMediaInfo\":{\"mbsMedType\":\"VIDEO\",\"maxReqMbsBwDl\":\"3 Mbps\",\"minReqMbsBwDl\":\"2 Mbps\"}}}}}", &answer);
    OpenAPI_mbs_pcc_rule_t *rule = answer.data ? rule_n(answer.data->mbs_policies, 1) : NULL;
    OpenAPI_mbs_qos_dec_t *dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;

    CHECK(rule != NULL && dec != NULL);
    if (rule && dec) {
        CHECK(rule->mbs_dl_ip_flow_info && rule->mbs_dl_ip_flow_info->count == 2);
        CHECK(rule->ref_mbs_qos_dec && rule->ref_mbs_qos_dec->count == 1);
        CHECK_INT(2, dec->_5qi);
        CHECK_INT(3000000, rate(dec->mbr_dl));
        CHECK_INT(2000000, rate(dec->gbr_dl));
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 29.537 V19.3.0 Table 5.2.3.1.1-1: “MBR – Maximum BitRate (DL) | The downlink maximum bitrate authorized for the MBS service data flow. | Optional” (case 27b9fd05e9db)
 * TS 29.537 V19.3.0 Table 6.1.6.2.8-1: “mbrDl | BitRate | O | 0..1 | Indicates the maximum bandwidth in downlink. |” (case e9a9b5eb8260)
 * The maximum bitrate (DL) of the rule is the mbrDl of its MBS QoS decision: the rate that the component asks for, and the
 * operator's default rate for a component that asks for none.
 */
static void test_27b9fd05e9db_e9a9b5eb8260_the_maximum_bitrate_is_the_mbr_dl_of_the_qos_decision(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000332") "," SERV_INFO(AUDIO_COMP(1, "3 Mbps") "," MEDIA_COMP(2, "APPLICATION", "6 Mbps")) "}", &answer);

    CHECK(answer.data && qos_n(answer.data->mbs_policies, 1) && qos_n(answer.data->mbs_policies, 2));
    if (answer.data && qos_n(answer.data->mbs_policies, 1) && qos_n(answer.data->mbs_policies, 2)) {
        CHECK_INT(3000000, rate(qos_n(answer.data->mbs_policies, 1)->mbr_dl));
        CHECK_INT(6000000, rate(qos_n(answer.data->mbs_policies, 2)->mbr_dl));
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    id = create_policy("{" SESSION("000333") ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW ","
            "\"mbsMediaInfo\":{\"mbsMedType\":\"VIDEO\"}}}}}", &answer);
    CHECK(answer.data && qos_n(answer.data->mbs_policies, 1) != NULL);
    if (answer.data && qos_n(answer.data->mbs_policies, 1))
        CHECK_INT((long)pcf_mbs_config()->default_max_bitrate, rate(qos_n(answer.data->mbs_policies, 1)->mbr_dl));
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “- the PCF may interact with the UDR to retrieve MBS Session policy control data for the MBS session, as specified in 3GPP TS 29.519 [20];” (case 587340f0c086)
 * The Create with service information is authorized within the MBS Session policy control data that the UDR returns: the data
 * are an input of the authorization (a maximum bit rate of the GBR flows below the rate that the service information needs).
 */
static void test_587340f0c086_the_create_with_service_information_is_authorized_within_the_udr_data(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_sess_pol_ctrl_data_t *udr = udr_data("{\"maxGbr\":\"1 Mbps\"}");
    OpenAPI_mbs_policy_ctxt_data_t *request = policy_ctxt("{" SESSION("000334") "," SERV_INFO(VIDEO_COMP(1, "2 Mbps")) "}");
    char *id;

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_create_with(request, udr, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK_STR("MBS_SERVICE_INFO_NOT_AUTHORIZED", answer.cause);
    pcf_mbs_answer_clear(&answer);
    OpenAPI_mbs_policy_ctxt_data_free(request);

    request = policy_ctxt("{" SESSION("000334") "," SERV_INFO(VIDEO_COMP(1, "1 Mbps")) "}");
    pcf_mbs_policy_create_with(request, udr, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    id = answer.policy ? ogs_strdup(answer.policy->id) : NULL;
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    OpenAPI_mbs_policy_ctxt_data_free(request);
    OpenAPI_mbs_sess_pol_ctrl_data_free(udr);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “- if errors occur when processing the HTTP POST request, the PCF shall apply the error handling procedures specified in clause 6.1.7;” (case 7376cb61dc73)
 * A Create that has an MBS Session ID that cannot be handled is answered with the 400 status code and the cause
 * ERROR_INPUT_PARAMETERS of the ProblemDetails, and no association is made.
 */
static void test_7376cb61dc73_9d9499dccbe5_the_create_with_an_error_is_answered_with_the_problem_details(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"01\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}}", &answer);

    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK_STR("ERROR_INPUT_PARAMETERS", answer.cause);
    CHECK(id == NULL && answer.policy == NULL && answer.data == NULL);
    pcf_mbs_answer_clear(&answer);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “- if MBS policy authorization is not successful or the required MBS policies are not allowed, the PCF shall reject the request with an appropriate error response as specified below in this clause;” (case a4327059b63a)
 * A Create whose service information is not authorized, and one whose policies are not allowed, are rejected with the 403 status
 * code and no association is made.
 */
static void test_a4327059b63a_the_create_that_is_not_authorized_or_not_allowed_is_rejected(void)
{
    pcf_mbs_answer_t answer;
    char *id;

    id = create_policy("{" SESSION("000335") ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsFlowDescs\":"
            "[\"deny in 17 from any to any\"],\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\"}}}}}", &answer);
    CHECK(answer.status >= 400 && answer.status < 500);
    CHECK(id == NULL);
    pcf_mbs_answer_clear(&answer);

    pcf_mbs_config()->max_bitrate = 1000000;
    id = create_policy("{" SESSION("000335") "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK(id == NULL);
    pcf_mbs_answer_clear(&answer);
    config_reset();

    pcf_mbs_config()->deny = true;
    id = create_policy("{" SESSION("000335") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK_STR("MBS_POLICY_CONTEXT_DENIED", answer.cause);
    CHECK(id == NULL);
    pcf_mbs_answer_clear(&answer);
    config_reset();
}

/*
 * TS 29.537 V19.4.0 clause 5.2.2.3.2: “if the PCF denies the update of the” (case 2bffa7ecdf31)
 * An update that the operator policy denies is rejected with the 403 status code and the cause MBS_POLICY_CONTEXT_DENIED, and an
 * update of an association that does not exist with the 404 status code and the cause MBS_POLICY_ASSOCIATION_NOT_FOUND.
 */
static void test_2bffa7ecdf31_the_update_that_is_denied_or_of_an_unknown_association_is_rejected(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000336") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);

    pcf_mbs_answer_clear(&answer);
    pcf_mbs_config()->deny = true;
    update_policy(id, "{" SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK_STR("MBS_POLICY_CONTEXT_DENIED", answer.cause);
    pcf_mbs_answer_clear(&answer);
    config_reset();

    update_policy("0e0e0e0e-0e0e-0e0e-0e0e-0e0e0e0e0e0e", "{" SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    CHECK_STR("MBS_POLICY_ASSOCIATION_NOT_FOUND", answer.cause);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.2.3.2: “- if updated MBS Service Information is provided, but the MBS IP flow(s) description provided within the MBS Service Information cannot be handled by the PCF because the restrictions defined in clause 5.3.8 of 3GPP TS 29.214 [19] are not respected, the PCF shall reject the request with an HTTP "400 Bad Request" status code including the ProblemDetails data structure with the "cause" attribute set to "FILTER_RESTRICTIONS_NOT_RESPECTED";” (case 3712e5f79e8f)
 * An update whose flow description cannot be handled is rejected with the 400 status code and the cause
 * FILTER_RESTRICTIONS_NOT_RESPECTED, and the policy that the PCF holds stays as it was.
 */
static void test_3712e5f79e8f_the_update_with_a_flow_description_that_cannot_be_handled_is_rejected(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_policy("{" SESSION("000337") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);

    pcf_mbs_answer_clear(&answer);
    update_policy(id, "{\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsFlowDescs\":[\"deny in 17 from any to any\"],"
            "\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\",\"maxReqMbsBwDl\":\"9 Mbps\"}}}}}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK_STR("FILTER_RESTRICTIONS_NOT_RESPECTED", answer.cause);
    pcf_mbs_answer_clear(&answer);

    pcf_mbs_policy_get(id, &answer);
    CHECK(answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1) != NULL);
    if (answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1))
        CHECK_INT(1000000, rate(qos_n(answer.data->mbs_policies, 1)->mbr_dl));
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 29.537 V19.4.0 clause 5.3.2.3.2: “- if MBS policy authorization of the requested modifications to the MBS Service Information is successful, the PCF shall derive the required updated MBS policies (e.g., QoS parameters), if any, and determine whether they are allowed or not;” (case 122fe38c3670)
 * The modifications of the service information that are authorized give the updated MBS policies (the new rate in the MBS QoS
 * decision that the PCF holds), and those policies are checked for what is allowed.
 */
static void test_122fe38c3670_the_authorized_modification_gives_the_updated_policies(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_appctx("{" SESSION("000338") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    char *key = session_key_of(TMGI("000338"), false, 0);

    pcf_mbs_answer_clear(&answer);
    patch_appctx(id, "{" SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(qos_n(pcf_mbs_authorized_decision(key), 1) != NULL);
    if (qos_n(pcf_mbs_authorized_decision(key), 1))
        CHECK_INT(2000000, rate(qos_n(pcf_mbs_authorized_decision(key), 1)->mbr_dl));
    pcf_mbs_answer_clear(&answer);
    ogs_free(key);
    drop_appctx(id);
}

/*
 * TS 29.537 V19.4.0 clause 5.3.2.3.2: “- otherwise, when MBS policy authorization is not successful or the required updated MBS policies are not allowed, the PCF shall reject the request with an appropriate error response as specified below in this clause;” (case 12517e03058e)
 * A modification that is not authorized is rejected with the 403 status code and the cause MBS_SERVICE_INFO_NOT_AUTHORIZED, and the
 * policies that the PCF holds stay as they were.
 */
static void test_12517e03058e_the_modification_that_is_not_authorized_is_rejected(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_appctx("{" SESSION("000339") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    char *key = session_key_of(TMGI("000339"), false, 0);

    pcf_mbs_answer_clear(&answer);
    pcf_mbs_config()->max_bitrate = 1000000;
    patch_appctx(id, "{" SERV_INFO(AUDIO_COMP(1, "4 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK_STR("MBS_SERVICE_INFO_NOT_AUTHORIZED", answer.cause);
    CHECK(qos_n(pcf_mbs_authorized_decision(key), 1) != NULL);
    if (qos_n(pcf_mbs_authorized_decision(key), 1))
        CHECK_INT(1000000, rate(qos_n(pcf_mbs_authorized_decision(key), 1)->mbr_dl));
    pcf_mbs_answer_clear(&answer);
    config_reset();
    ogs_free(key);
    drop_appctx(id);
}

/*
 * TS 29.537 V19.4.0 clause 5.3.2.3.2: “- if errors occur when processing the HTTP PATCH request, the PCF shall apply the error handling procedures specified in clause 6.2.7;” (case 16644bed0caf)
 * A modification of a context that does not exist is answered with the 404 status code and the cause
 * MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND, and one with a flow description that cannot be handled with the 400 status code.
 */
static void test_16644bed0caf_the_modification_with_an_error_is_answered_with_the_problem_details(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_appctx("{" SESSION("000340") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);

    pcf_mbs_answer_clear(&answer);
    patch_appctx("0e0e0e0e-0e0e-0e0e-0e0e-0e0e0e0e0e0e", "{" SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    CHECK_STR("MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND", answer.cause);
    pcf_mbs_answer_clear(&answer);

    patch_appctx(id, "{\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsFlowDescs\":[\"deny in 17 from any to any\"],"
            "\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\",\"maxReqMbsBwDl\":\"1 Mbps\"}}}}}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK_STR("FILTER_RESTRICTIONS_NOT_RESPECTED", answer.cause);
    pcf_mbs_answer_clear(&answer);
    drop_appctx(id);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.2.4.2: “If errors occur when processing the HTTP DELETE request, the PCF shall apply the error handling procedures specified in clause 6.1.7.” (case 326a888e0d77)
 * A deletion of an association or of a context that does not exist is answered with the 404 status code and the cause of its
 * resource: MBS_POLICY_ASSOCIATION_NOT_FOUND or MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND.
 */
static void test_326a888e0d77_the_deletion_with_an_error_is_answered_with_the_problem_details(void)
{
    pcf_mbs_answer_t answer;

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_delete("0e0e0e0e-0e0e-0e0e-0e0e-0e0e0e0e0e0e", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    CHECK_STR("MBS_POLICY_ASSOCIATION_NOT_FOUND", answer.cause);
    pcf_mbs_answer_clear(&answer);
    pcf_mbs_appctx_delete("0e0e0e0e-0e0e-0e0e-0e0e-0e0e0e0e0e0e", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    CHECK_STR("MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND", answer.cause);
    pcf_mbs_answer_clear(&answer);
}

/*
 * TS 29.513 V19.7.0 clause 5.7.2: “8. If the request is authorized and the PCF is not already handling the MBS Session, the PCF may register at the BSF as the PCF handling the MBS session by sending an HTTP POST request to the "PCF for an MBS Session Bindings" resource using the Nbsf_Management_Register service operation, as described in clause 4.2.2.4 of 3GPP TS 29.521 [22].” (case c44dce5802f4)
 * The registration at the BSF has the MBS session ID, the identifier and the FQDN or the IP end point of the PCF, and the
 * recovery time, as the PcfMbsBinding data type of the pinned OpenAPI file (TS29521_Nbsf_Management.yaml, V19.7.0) has them.
 */
static void test_c44dce5802f4_the_registration_at_the_bsf_is_the_pcf_mbs_binding(void)
{
    cJSON *item = json_or_die(TMGI("000341"));
    OpenAPI_mbs_session_id_t *session = OpenAPI_mbs_session_id_parseFromJSON(item);
    OpenAPI_pcf_mbs_binding_t *binding;
    cJSON *json;
    static const char *const allowed[] = { "mbsSessionId", "pcfFqdn", "pcfIpEndPoints", "pcfId", "pcfSetId", "bindLevel",
        "recoveryTime", "suppFeat" };

    binding = pcf_mbs_binding_build(session, ALT_ID, "pcf1.example.org", NULL, "2026-12-29T00:00:00Z");
    json = OpenAPI_pcf_mbs_binding_convertToJSON(binding);
    CHECK(json != NULL);
    CHECK(json && cJSON_GetObjectItemCaseSensitive(json, "mbsSessionId") != NULL);
    CHECK_STR("pcf1.example.org", json && cJSON_GetObjectItemCaseSensitive(json, "pcfFqdn") ?
            cJSON_GetObjectItemCaseSensitive(json, "pcfFqdn")->valuestring : NULL);
    CHECK_STR(ALT_ID, json && cJSON_GetObjectItemCaseSensitive(json, "pcfId") ?
            cJSON_GetObjectItemCaseSensitive(json, "pcfId")->valuestring : NULL);
    CHECK_STR("2026-12-29T00:00:00Z", json && cJSON_GetObjectItemCaseSensitive(json, "recoveryTime") ?
            cJSON_GetObjectItemCaseSensitive(json, "recoveryTime")->valuestring : NULL);
    CHECK(json && members_within(json, allowed, 8));
    if (json) cJSON_Delete(json);
    OpenAPI_pcf_mbs_binding_free(binding);
    OpenAPI_mbs_session_id_free(session);
    cJSON_Delete(item);
}

/* The rows of the MBS PCC rule, the MBS QoS decision and the Npcf_MBSPolicyControl resources */

static cJSON *jget(const cJSON *object, const char *name)
{
    return object ? cJSON_GetObjectItemCaseSensitive((cJSON *)object, name) : NULL;
}

static const char *jtext(const cJSON *object, const char *name)
{
    const cJSON *item = jget(object, name);

    return cJSON_IsString(item) ? item->valuestring : NULL;
}

/* The values that the operator gives the standardized 5QI qi instead of those of the table of TS 23.501 */
static void qos_override(int qi, bool has_priority, int priority, bool has_window, int window, bool has_burst, int burst)
{
    pcf_mbs_config_t *config = pcf_mbs_config();
    pcf_mbs_qos_override_t *over = &config->qos_override[0];

    memset(over, 0, sizeof(*over));
    over->qi = qi;
    over->has_priority_level = has_priority;
    over->priority_level = priority;
    over->has_aver_window = has_window;
    over->aver_window = window;
    over->has_max_data_burst_vol = has_burst;
    over->max_data_burst_vol = burst;
    config->num_qos_override = 1;
}

/* The MBS QoS decision of the media component num in the answer of a Create or an Update, as JSON of the wire */
static cJSON *qos_json(const pcf_mbs_answer_t *answer, int num)
{
    OpenAPI_mbs_qos_dec_t *dec = answer->data ? qos_n(answer->data->mbs_policies, num) : NULL;

    return dec ? OpenAPI_mbs_qos_dec_convertToJSON(dec) : NULL;
}

#define QOS_REQ_COMP(num, qos) \
    "\"" #num "\":{\"mbsMedCompNum\":" #num "," FLOW ",\"mbsQoSReq\":{" qos "}}"

/*
 * TS 29.537 V19.3.0 Table 5.2.3.1.1-1: “Averaging Window | Represents the duration over which the guaranteed and maximum bitrates shall be calculated. | Optional” (case 941b53207a03)
 * TS 29.537 V19.3.0 Table 6.1.6.2.8-1: “averWindow | AverWindow | O | 0..1 | Represents the duration over which the guaranteed and maximum bitrates shall be calculated. (NOTE 1) |” (case 096959089a7a)
 * The averaging window that the operator sets for a standardized 5QI is in the MBS QoS decision as averWindow, the window of the
 * request is the one that stays when both exist, and with neither the attribute is left out.
 */
static void test_941b53207a03_096959089a7a_6c51ccb4d713_the_averaging_window_is_in_the_qos_decision(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_qos_dec_t *dec;
    cJSON *json;
    char *id;

    id = create_policy("{" SESSION("000601") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;
    CHECK(dec != NULL);
    if (dec) CHECK(!dec->is_aver_window);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    qos_override(1, false, 0, true, 4000, false, 0);
    id = create_policy("{" SESSION("000602") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;
    CHECK(dec != NULL);
    if (dec) {
        CHECK(dec->is_aver_window);
        CHECK_INT(4000, dec->aver_window);
    }
    json = qos_json(&answer, 1);
    CHECK(json != NULL && jget(json, "averWindow") != NULL);
    if (json) {
        CHECK_INT(4000, jget(json, "averWindow") ? jget(json, "averWindow")->valueint : 0);
        cJSON_Delete(json);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    qos_override(2, false, 0, true, 4000, false, 0);
    id = create_policy("{" SESSION("000603") ",\"mbsServInfo\":{\"mbsMediaComps\":{"
            QOS_REQ_COMP(1, "\"5qi\":2,\"guarBitRate\":\"1 Mbps\",\"maxBitRate\":\"2 Mbps\",\"averWindow\":2000") "}}}", &answer);
    dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;
    CHECK(dec != NULL);
    if (dec) {
        CHECK(dec->is_aver_window);
        CHECK_INT(2000, dec->aver_window);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();
}

/*
 * TS 29.537 V19.3.0 Table 5.2.3.1.1-1: “Maximum Data Burst Volume | Denotes the largest amount of data that is required to be transferred within a period of 5G-AN PDB. | Optional” (case acb8aee26fc9)
 * TS 29.537 V19.3.0 Table 6.1.6.2.8-1: “mbsMaxDataBurstVol | MbsMaxDataBurstVol | O | 0..1 | Denotes the largest amount of data that is required to be transferred within a period. (NOTE 1) |” (case 1b71e20a1d04)
 * The maximum data burst volume that the operator sets for a standardized 5QI is in the MBS QoS decision as mbsMaxDataBurstVol,
 * and without one of the operator the attribute is left out.
 */
static void test_acb8aee26fc9_1b71e20a1d04_the_max_data_burst_volume_is_in_the_qos_decision(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_qos_dec_t *dec;
    cJSON *json;
    char *id;

    id = create_policy("{" SESSION("000604") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;
    CHECK(dec != NULL);
    if (dec) CHECK(!dec->is_mbs_max_data_burst_vol);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    qos_override(1, false, 0, false, 0, true, 1500);
    id = create_policy("{" SESSION("000605") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;
    CHECK(dec != NULL);
    if (dec) {
        CHECK(dec->is_mbs_max_data_burst_vol);
        CHECK_INT(1500, dec->mbs_max_data_burst_vol);
    }
    json = qos_json(&answer, 1);
    CHECK(json != NULL && jget(json, "mbsMaxDataBurstVol") != NULL);
    if (json) {
        CHECK_INT(1500, jget(json, "mbsMaxDataBurstVol") ? jget(json, "mbsMaxDataBurstVol")->valueint : 0);
        cJSON_Delete(json);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();
}

/*
 * TS 29.537 V19.3.0 Table 5.2.3.1.1-1: “Priority Level | Indicates the level of priority in scheduling resources among MBS QoS flows. | Optional” (case dcda2e1d4bad)
 * TS 29.537 V19.3.0 Table 6.1.6.2.8-1: “priorityLevel | 5QiPriorityLevel | O | 0..1 | Indicates a priority in scheduling resources among MBS QoS flows. (NOTE 1) |” (case 9dc0bc98be4a)
 * The priority level that the operator sets for a standardized 5QI is in the MBS QoS decision as priorityLevel, and without one of
 * the operator the attribute is left out.
 */
static void test_dcda2e1d4bad_9dc0bc98be4a_the_priority_level_is_in_the_qos_decision(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_qos_dec_t *dec;
    cJSON *json;
    char *id;

    id = create_policy("{" SESSION("000606") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;
    CHECK(dec != NULL);
    if (dec) CHECK(!dec->is_priority_level);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    qos_override(1, true, 20, false, 0, false, 0);
    id = create_policy("{" SESSION("000607") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;
    CHECK(dec != NULL);
    if (dec) {
        CHECK(dec->is_priority_level);
        CHECK_INT(20, dec->priority_level);
    }
    json = qos_json(&answer, 1);
    CHECK(json != NULL && jget(json, "priorityLevel") != NULL);
    if (json) {
        CHECK_INT(20, jget(json, "priorityLevel") ? jget(json, "priorityLevel")->valueint : 0);
        cJSON_Delete(json);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();
}

/*
 * TS 29.537 V19.3.0 Table 5.2.3.1.1-1: “The downlink guaranteed bitrate authorized for the MBS service data flow.” (case de88d12ad7b0)
 * TS 29.537 V19.3.0 Table 6.1.6.2.8-1: “gbrDl | BitRate | O | 0..1 | Indicates the guaranteed bandwidth in downlink. |” (case ad4a74bf0893)
 * A component of a GBR 5QI gets the downlink guaranteed bandwidth (gbrDl) that it asks for, never above its maximum bandwidth, and a
 * component of a non-GBR 5QI gets none.
 */
static void test_de88d12ad7b0_ad4a74bf0893_the_guaranteed_bitrate_is_in_the_qos_decision_of_a_gbr_5qi(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_qos_dec_t *dec;
    cJSON *json;
    char *id;

    id = create_policy("{" SESSION("000608") ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW ","
            "\"mbsMediaInfo\":{\"mbsMedType\":\"VIDEO\",\"maxReqMbsBwDl\":\"4 Mbps\",\"minReqMbsBwDl\":\"3 Mbps\"}}}}}", &answer);
    dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;
    CHECK(dec != NULL && dec->gbr_dl != NULL);
    if (dec && dec->gbr_dl) {
        CHECK_INT(3000000, rate(dec->gbr_dl));
        CHECK(rate(dec->gbr_dl) <= rate(dec->mbr_dl));
    }
    json = qos_json(&answer, 1);
    CHECK(json != NULL && jtext(json, "gbrDl") != NULL);
    if (json) cJSON_Delete(json);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    pcf_mbs_config()->qi_application = 9;
    id = create_policy("{" SESSION("000609") "," SERV_INFO(MEDIA_COMP(1, "APPLICATION", "2 Mbps")) "}", &answer);
    dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;
    CHECK(dec != NULL);
    if (dec) {
        CHECK_INT(9, dec->_5qi);
        CHECK(dec->gbr_dl == NULL);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();
}

/*
 * TS 29.537 V19.3.0 Table 5.2.3.1.1-1: “Precedence | Determines the order in which the MBS service data flow template of the MBS PCC rule is applied relative to the MBS service data flow templates of the other MBS PCC rules of the MBS session, during MBS service data flow detection and policy enforcement. | Mandatory” (case b1105485617c)
 * TS 29.537 V19.3.0 Table 6.1.6.2.7-1: “NOTE 1: The "precedence" attribute is used to specify the precedence of the MBS PCC rule among all MBS PCC rules associated to an MBS session. It includes an integer value in the range of 0 to 255 (decimal).” (case b6f98c17029c)
 * Each MBS PCC rule carries the precedence of the number of its media component, so that the order of the components is the order
 * of the rules, and the value stays in the range of 0 to 255 also for a component number that is above it.
 */
static void test_b1105485617c_b6f98c17029c_the_precedence_is_the_number_of_the_media_component(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_pcc_rule_t *rule;
    char *id;

    id = create_policy("{" SESSION("000610") "," SERV_INFO(AUDIO_COMP(3, "1 Mbps") "," VIDEO_COMP(7, "2 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    rule = answer.data ? rule_n(answer.data->mbs_policies, 3) : NULL;
    CHECK(rule != NULL);
    if (rule) {
        CHECK(rule->is_precedence);
        CHECK_INT(3, rule->precedence);
    }
    rule = answer.data ? rule_n(answer.data->mbs_policies, 7) : NULL;
    CHECK(rule != NULL);
    if (rule) {
        CHECK(rule->is_precedence);
        CHECK_INT(7, rule->precedence);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    id = create_policy("{" SESSION("000611") "," SERV_INFO(AUDIO_COMP(300, "1 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    rule = answer.data ? rule_n(answer.data->mbs_policies, 300) : NULL;
    CHECK(rule != NULL);
    if (rule) {
        CHECK(rule->is_precedence);
        CHECK(rule->precedence >= 0 && rule->precedence <= 255);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 29.537 V19.3.0 Table 5.2.3.1.1-1: “Uniquely identifies the MBS PCC rule, within an MBS Session.” (case b5d8537d2991)
 * TS 29.537 V19.3.0 Table 6.1.6.2.7-1: “mbsPccRuleId | string | M | 1 | Univocally identifies the MBS PCC rule within the related MBS session. |” (case f1fd7920f58c)
 * TS 29.537 V19.3.0 Table 6.1.6.2.3-1: “mbsPccRules | map(MbsPccRule) | O | 1..N | A map of MBS PCC rule(s) with the content being the MbsPccRule as described in clause 6.1.6.2.7. The key used in this map for each entry is the "mbsPccRuleId" attribute of the corresponding MbsPccRule instance. |” (case 869bfb67e526)
 * Each MBS PCC rule has an identifier that is its own within the session, the key of the rule in the mbsPccRules map is that
 * identifier, and the removal of a rule in an update names it by that key.
 */
static void test_b5d8537d2991_f1fd7920f58c_869bfb67e526_the_rule_id_is_unique_and_is_the_map_key(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_lnode_t *node, *other;
    cJSON *json, *policies, *rules, *child;
    char *id;
    int count = 0;

    id = create_policy("{" SESSION("000612") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "2 Mbps") "," AUDIO_COMP(3, "1 Mbps")) "}",
            &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(answer.data && answer.data->mbs_policies && map_count(answer.data->mbs_policies->mbs_pcc_rules) == 3);
    if (answer.data && answer.data->mbs_policies && answer.data->mbs_policies->mbs_pcc_rules) {
        OpenAPI_list_for_each(answer.data->mbs_policies->mbs_pcc_rules, node) {
            OpenAPI_map_t *kv = node->data;
            OpenAPI_mbs_pcc_rule_t *rule = kv->value;

            CHECK(rule != NULL && rule->mbs_pcc_rule_id != NULL);
            if (!rule || !rule->mbs_pcc_rule_id) continue;
            CHECK_STR(kv->key, rule->mbs_pcc_rule_id);
            count++;
            OpenAPI_list_for_each(answer.data->mbs_policies->mbs_pcc_rules, other) {
                OpenAPI_map_t *kv2 = other->data;

                if (kv2 != kv) CHECK(strcmp(kv2->key, kv->key) != 0);
            }
        }
    }
    CHECK_INT(3, count);

    /* the same on the wire: the member name of each rule is its mbsPccRuleId */
    json = answer.data ? OpenAPI_mbs_policy_data_convertToJSON(answer.data) : NULL;
    policies = jget(json, "mbsPolicies");
    rules = jget(policies, "mbsPccRules");
    CHECK(rules != NULL && cJSON_IsObject(rules));
    count = 0;
    for (child = rules ? rules->child : NULL; child; child = child->next) {
        CHECK_STR(child->string, jtext(child, "mbsPccRuleId"));
        count++;
    }
    CHECK_INT(3, count);
    if (json) cJSON_Delete(json);
    pcf_mbs_answer_clear(&answer);

    /* an update that takes the third component away removes the rule by its key */
    update_policy(id, "{" SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "2 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->mbs_policies && map_has(answer.data->mbs_policies->mbs_pcc_rules, "rule-3"));
    CHECK(answer.data && answer.data->mbs_policies && rule_n(answer.data->mbs_policies, 3) == NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 29.537 V19.3.0 Table 6.1.6.2.8-1: “mbsQosId | string | M | 1 | Univocally identifies the MBS QoS Decision within the related MBS session. |” (case 1a56bde1a9e7)
 * TS 29.537 V19.3.0 Table 6.1.6.2.3-1: “mbsQosDecs | map(MbsQosDec) | O | 1..N | Map of MBS QoS Decision(s). The key used in this map for each entry is the "mbsQosId" attribute of the corresponding MbsQosDec instance. (NOTE) |” (case 987c320e6a85)
 * Each MBS QoS decision has an mbsQosId that is its own within the session, the key of the decision in the mbsQosDecs map is that
 * identifier, and every rule refers to a decision that the map has.
 */
static void test_987c320e6a85_1a56bde1a9e7_the_qos_decision_id_is_unique_and_is_the_map_key(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_lnode_t *node, *other;
    cJSON *json, *policies, *decs, *child;
    char *id;
    int count = 0;

    id = create_policy("{" SESSION("000613") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "2 Mbps") "," AUDIO_COMP(3, "1 Mbps")) "}",
            &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(answer.data && answer.data->mbs_policies && map_count(answer.data->mbs_policies->mbs_qos_decs) == 3);
    if (answer.data && answer.data->mbs_policies && answer.data->mbs_policies->mbs_qos_decs) {
        OpenAPI_list_for_each(answer.data->mbs_policies->mbs_qos_decs, node) {
            OpenAPI_map_t *kv = node->data;
            OpenAPI_mbs_qos_dec_t *dec = kv->value;

            CHECK(dec != NULL && dec->mbs_qos_id != NULL);
            if (!dec || !dec->mbs_qos_id) continue;
            CHECK_STR(kv->key, dec->mbs_qos_id);
            count++;
            OpenAPI_list_for_each(answer.data->mbs_policies->mbs_qos_decs, other) {
                OpenAPI_map_t *kv2 = other->data;

                if (kv2 != kv) CHECK(strcmp(kv2->key, kv->key) != 0);
            }
        }
    }
    CHECK_INT(3, count);

    json = answer.data ? OpenAPI_mbs_policy_data_convertToJSON(answer.data) : NULL;
    policies = jget(json, "mbsPolicies");
    decs = jget(policies, "mbsQosDecs");
    CHECK(decs != NULL && cJSON_IsObject(decs));
    count = 0;
    for (child = decs ? decs->child : NULL; child; child = child->next) {
        CHECK_STR(child->string, jtext(child, "mbsQosId"));
        count++;
    }
    CHECK_INT(3, count);
    if (json) cJSON_Delete(json);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 29.537 V19.3.0 Table 5.2.3.1.1-1: “5QI | Identifier of the authorized set of QoS parameters for the MBS service data flow. | Mandatory” (case d7dba46d3727)
 * TS 29.537 V19.3.0 Table 6.1.6.2.8-1: “5qi | 5Qi | O | 0..1 | Contains the identifier of the authorized QoS parameters for the MBS service data flow. (NOTE 2) |” (case c41d5548681f)
 * The 5QI of the MBS QoS decision of a component is the one that the operator gives for its media type, or the 5QI of the QoS
 * requirement that the component has, and the decision carries it as 5qi.
 */
static void test_d7dba46d3727_c41d5548681f_the_5qi_of_the_qos_decision_is_derived_for_its_component(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_qos_dec_t *dec;
    cJSON *json;
    char *id;

    id = create_policy("{" SESSION("000614") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "2 Mbps")) "}", &answer);
    CHECK(answer.data && qos_n(answer.data->mbs_policies, 1) && qos_n(answer.data->mbs_policies, 2));
    if (answer.data && qos_n(answer.data->mbs_policies, 1) && qos_n(answer.data->mbs_policies, 2)) {
        CHECK(qos_n(answer.data->mbs_policies, 1)->is__5qi);
        CHECK_INT(pcf_mbs_config()->qi_audio, qos_n(answer.data->mbs_policies, 1)->_5qi);
        CHECK(qos_n(answer.data->mbs_policies, 2)->is__5qi);
        CHECK_INT(pcf_mbs_config()->qi_video, qos_n(answer.data->mbs_policies, 2)->_5qi);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    /* the 5QI is the operator's, not a fixed value */
    pcf_mbs_config()->qi_audio = 6;
    pcf_mbs_config()->qi_video = 8;
    id = create_policy("{" SESSION("000615") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "2 Mbps")) "}", &answer);
    CHECK(answer.data && qos_n(answer.data->mbs_policies, 1) && qos_n(answer.data->mbs_policies, 2));
    if (answer.data && qos_n(answer.data->mbs_policies, 1) && qos_n(answer.data->mbs_policies, 2)) {
        CHECK_INT(6, qos_n(answer.data->mbs_policies, 1)->_5qi);
        CHECK_INT(8, qos_n(answer.data->mbs_policies, 2)->_5qi);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();

    /* the requirement of the component names its 5QI */
    id = create_policy("{" SESSION("000616") ",\"mbsServInfo\":{\"mbsMediaComps\":{"
            QOS_REQ_COMP(1, "\"5qi\":5,\"maxBitRate\":\"2 Mbps\"") "}}}", &answer);
    dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;
    CHECK(dec != NULL);
    if (dec) {
        CHECK(dec->is__5qi);
        CHECK_INT(5, dec->_5qi);
    }
    json = qos_json(&answer, 1);
    CHECK(json != NULL && jget(json, "5qi") != NULL);
    if (json) {
        CHECK_INT(5, jget(json, "5qi") ? jget(json, "5qi")->valueint : 0);
        cJSON_Delete(json);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 29.537 V19.3.0 Table 5.2.3.1.1-1: “MBS Service Data Flow Template | The list of MBS service data flow filter(s) for the detection of the MBS service data flow. | Mandatory” (case d91b07c49b8f)
 * TS 29.537 V19.3.0 Table 6.1.6.2.7-1: “mbsDlIpFlowInfo | array(FlowDescription) | C | 1..N | Contains the MBS downlink IP flow packet filter(s) information. (NOTE 3) |” (case 35d229160b4f)
 * The flow descriptions of a media component are the MBS service data flow template of its MBS PCC rule: the rule has them in
 * mbsDlIpFlowInfo, each one as the component has it and in its order.
 */
static void test_d91b07c49b8f_35d229160b4f_the_flow_template_of_the_rule_is_that_of_its_component(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_pcc_rule_t *rule;
    cJSON *json, *flows;
    char *id;

    id = create_policy("{" SESSION("000617") ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,"
            "\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 224.0.0.1 5004\",\"permit out 17 from 10.0.0.1 to 224.0.0.1 5006\"],"
            "\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\",\"maxReqMbsBwDl\":\"1 Mbps\"}}}}}", &answer);
    rule = answer.data ? rule_n(answer.data->mbs_policies, 1) : NULL;
    CHECK(rule != NULL && rule->mbs_dl_ip_flow_info != NULL && rule->mbs_dl_ip_flow_info->count == 2);
    if (rule && rule->mbs_dl_ip_flow_info && rule->mbs_dl_ip_flow_info->count == 2) {
        CHECK_STR("permit out 17 from 10.0.0.1 to 224.0.0.1 5004", rule->mbs_dl_ip_flow_info->first->data);
        CHECK_STR("permit out 17 from 10.0.0.1 to 224.0.0.1 5006", rule->mbs_dl_ip_flow_info->first->next->data);
    }
    json = rule ? OpenAPI_mbs_pcc_rule_convertToJSON(rule) : NULL;
    flows = jget(json, "mbsDlIpFlowInfo");
    CHECK(flows != NULL && cJSON_GetArraySize(flows) == 2);
    if (json) cJSON_Delete(json);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 29.537 V19.3.0 Table 6.1.6.2.7-1: “refMbsQosDec | array(string) | C | 1..N | A reference to the MbsQosDec policy decision type. It contains the value of the "mbsQosId" attribute of the referred MbsQosDec policy decision defined in clause 6.1.6.2.8. (NOTE 2, NOTE 3) |” (case b5f43b125e72)
 * Each MBS PCC rule refers to its MBS QoS decision with one entry of refMbsQosDec, the mbsQosId of a decision that the same
 * decision holds.
 */
static void test_b5f43b125e72_the_rule_refers_to_its_qos_decision(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_pcc_rule_t *rule;
    cJSON *json, *refs;
    int num;
    char *id;

    id = create_policy("{" SESSION("000618") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "2 Mbps")) "}", &answer);
    for (num = 1; num <= 2; num++) {
        char key[16];

        snprintf(key, sizeof(key), "qos-%d", num);
        rule = answer.data ? rule_n(answer.data->mbs_policies, num) : NULL;
        CHECK(rule != NULL && rule->ref_mbs_qos_dec != NULL && rule->ref_mbs_qos_dec->count == 1);
        if (rule && rule->ref_mbs_qos_dec && rule->ref_mbs_qos_dec->count == 1) {
            CHECK_STR(key, rule->ref_mbs_qos_dec->first->data);
            CHECK(map_get(answer.data->mbs_policies->mbs_qos_decs, rule->ref_mbs_qos_dec->first->data) != NULL);
        }
        json = rule ? OpenAPI_mbs_pcc_rule_convertToJSON(rule) : NULL;
        refs = jget(json, "refMbsQosDec");
        CHECK(refs != NULL && cJSON_GetArraySize(refs) == 1);
        if (json) cJSON_Delete(json);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 29.537 V19.3.0 Table 6.1.6.2.8-1: “arp | Arp | O | 0..1 | Indicates the allocation and retention priority. |” (case c042cf412447)
 * Each MBS QoS decision has an ARP: the one that the request asks for, else the one that the operator gives for the reservation
 * priority of the component, else the default of the operator.
 */
static void test_c042cf412447_the_qos_decision_has_the_arp(void)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_config_t *config = pcf_mbs_config();
    OpenAPI_mbs_qos_dec_t *dec;
    cJSON *json;
    char *id;

    id = create_policy("{" SESSION("000619") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;
    CHECK(dec != NULL && dec->arp != NULL);
    if (dec && dec->arp) {
        CHECK_INT(config->arp_priority_level, dec->arp->priority_level);
        CHECK_INT(config->arp_preempt_cap, dec->arp->preempt_cap);
        CHECK_INT(config->arp_preempt_vuln, dec->arp->preempt_vuln);
    }
    json = qos_json(&answer, 1);
    CHECK(json != NULL && jget(json, "arp") != NULL && jget(jget(json, "arp"), "priorityLevel") != NULL);
    if (json) cJSON_Delete(json);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    config->sdf_res_prio[2].set = true;
    config->sdf_res_prio[2].priority_level = 4;
    config->sdf_res_prio[2].preempt_cap = OpenAPI_preemption_capability_MAY_PREEMPT;
    config->sdf_res_prio[2].preempt_vuln = OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE;
    id = create_policy("{" SESSION("000620") ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW ","
            "\"mbsSdfResPrio\":\"PRIO_2\",\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\",\"maxReqMbsBwDl\":\"1 Mbps\"}}}}}", &answer);
    dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;
    CHECK(dec != NULL && dec->arp != NULL);
    if (dec && dec->arp) {
        CHECK_INT(4, dec->arp->priority_level);
        CHECK_INT(OpenAPI_preemption_capability_MAY_PREEMPT, dec->arp->preempt_cap);
        CHECK_INT(OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE, dec->arp->preempt_vuln);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();

    id = create_policy("{" SESSION("000621") ",\"mbsServInfo\":{\"mbsMediaComps\":{" QOS_REQ_COMP(1,
            "\"5qi\":2,\"maxBitRate\":\"2 Mbps\",\"reqMbsArp\":{\"priorityLevel\":3,\"preemptCap\":\"MAY_PREEMPT\","
            "\"preemptVuln\":\"NOT_PREEMPTABLE\"}") "}}}", &answer);
    dec = answer.data ? qos_n(answer.data->mbs_policies, 1) : NULL;
    CHECK(dec != NULL && dec->arp != NULL);
    if (dec && dec->arp) {
        CHECK_INT(3, dec->arp->priority_level);
        CHECK_INT(OpenAPI_preemption_capability_MAY_PREEMPT, dec->arp->preempt_cap);
        CHECK_INT(OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE, dec->arp->preempt_vuln);
    }
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/*
 * TS 29.537 V19.3.0 Table 6.1.6.2.3-1: “authMbsSessAmbr | BitRate | O | 0..1 | The Authorized MBS Session-AMBR. |” (case d31d9090c11e)
 * The authorized MBS Session-AMBR is the operator's value, or else the one of the service information, and an update provisions it
 * again only when it changed.
 */
static void test_d31d9090c11e_the_authorized_session_ambr_is_sent_again_only_when_it_changed(void)
{
    pcf_mbs_answer_t answer;
    char *id;

    id = create_policy("{" SESSION("000622") ",\"mbsServInfo\":{\"mbsSessionAmbr\":\"5 Mbps\",\"mbsMediaComps\":{"
            AUDIO_COMP(1, "1 Mbps") "}}}", &answer);
    CHECK_STR("5 Mbps", answer.data && answer.data->mbs_policies ? answer.data->mbs_policies->auth_mbs_sess_ambr : NULL);
    pcf_mbs_answer_clear(&answer);

    /* the same session AMBR with a changed component: not given again */
    update_policy(id, "{\"mbsServInfo\":{\"mbsSessionAmbr\":\"5 Mbps\",\"mbsMediaComps\":{" AUDIO_COMP(1, "2 Mbps") "}}}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->mbs_policies);
    CHECK(answer.data && answer.data->mbs_policies && answer.data->mbs_policies->auth_mbs_sess_ambr == NULL);
    pcf_mbs_answer_clear(&answer);

    /* another value: given */
    update_policy(id, "{\"mbsServInfo\":{\"mbsSessionAmbr\":\"6 Mbps\",\"mbsMediaComps\":{" AUDIO_COMP(1, "2 Mbps") "}}}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK_STR("6 Mbps", answer.data && answer.data->mbs_policies ? answer.data->mbs_policies->auth_mbs_sess_ambr : NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);

    /* the operator's value wins over the one of the service information */
    pcf_mbs_config()->session_ambr = ogs_strdup("3 Mbps");
    id = create_policy("{" SESSION("000623") ",\"mbsServInfo\":{\"mbsSessionAmbr\":\"5 Mbps\",\"mbsMediaComps\":{"
            AUDIO_COMP(1, "1 Mbps") "}}}", &answer);
    CHECK_STR("3 Mbps", answer.data && answer.data->mbs_policies ? answer.data->mbs_policies->auth_mbs_sess_ambr : NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();
}

/*
 * TS 29.537 V19.3.0 Table 6.1.6.2.3-1: “NOTE: This attribute shall not be removed if it was provisioned.” (case ea9f28054a95)
 * The MBS Charging Data that the PCF provisioned is never removed by a later update: an update that takes a component away does
 * not give mbsChargingData as removed, and a retrieval of the policy still has it.
 */
static void test_ea9f28054a95_the_charging_data_is_not_removed_once_it_is_provisioned(void)
{
    pcf_mbs_answer_t answer;
    char *id;

    charging_on(OpenAPI_metering_method_VOLUME);
    id = create_policy("{" SESSION("000624") ",\"suppFeat\":\"3\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "2 Mbps")) "}", &answer);
    CHECK_INT(1, answer.data && answer.data->mbs_policies ? map_count(answer.data->mbs_policies->mbs_charging_data) : 0);
    pcf_mbs_answer_clear(&answer);

    update_policy(id, "{" SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->mbs_policies);
    CHECK(answer.data && answer.data->mbs_policies && !answer.data->mbs_policies->is_mbs_charging_data_null);
    CHECK(answer.data && answer.data->mbs_policies && !map_has(answer.data->mbs_policies->mbs_charging_data, "chg-1"));
    pcf_mbs_answer_clear(&answer);

    pcf_mbs_policy_get(id, &answer);
    CHECK(answer.data && answer.data->mbs_policies && map_get(answer.data->mbs_policies->mbs_charging_data, "chg-1") != NULL);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
    config_reset();
}

/*
 * TS 29.537 V19.3.0 clause 5.2.3.2.2: “The PCF provisions/updates/removes MBS PCC rule(s) via the "mbsPccRules" attribute of the MbsPolicyDecision data structure as part of the provisioning/update/removal of an MBS Policy Decision (cf. clause 5.2.3.2.1).” (case d820e1722b4a)
 * TS 29.537 V19.3.0 clause 5.2.3.2.2: “For provisioning or modifying a dynamic PCF-provisioned MBS PCC rule, the corresponding MbsPccRule data structure shall be provided as a map entry value of the "mbsPccRules" attribute within the MbsPolicyDecision data structure representing the related MBS Policy Decision.” (case d820e1722b4a)
 * An update returns the MBS PCC rules and the MBS QoS decisions that are new or changed, with the key of each rule as the key of
 * the map entry, and a null value for the rule and the decision that it removes. What did not change is not returned.
 */
static void test_d820e1722b4a_the_update_provisions_what_is_new_or_changed_and_removes_with_null(void)
{
    pcf_mbs_answer_t answer;
    const OpenAPI_mbs_policy_decision_t *delta;
    cJSON *json, *rules;
    char *id;

    id = create_policy("{" SESSION("000625") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "2 Mbps") "," AUDIO_COMP(3, "1 Mbps")) "}", &answer);
    pcf_mbs_answer_clear(&answer);

    /* component 1 stays, component 2 changes its rate, component 3 goes, component 4 is new */
    update_policy(id, "{" SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "3 Mbps") "," AUDIO_COMP(4, "1 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    delta = answer.data ? answer.data->mbs_policies : NULL;
    CHECK(delta != NULL);
    if (delta) {
        CHECK(!map_has(delta->mbs_pcc_rules, "rule-1") && !map_has(delta->mbs_qos_decs, "qos-1"));
        CHECK(rule_n(delta, 2) != NULL && qos_n(delta, 2) != NULL);
        if (qos_n(delta, 2)) CHECK_INT(3000000, rate(qos_n(delta, 2)->mbr_dl));
        CHECK(rule_n(delta, 4) != NULL && qos_n(delta, 4) != NULL);
        CHECK(map_has(delta->mbs_pcc_rules, "rule-3") && rule_n(delta, 3) == NULL);
        CHECK(map_has(delta->mbs_qos_decs, "qos-3") && qos_n(delta, 3) == NULL);
    }
    json = answer.data ? OpenAPI_mbs_policy_data_convertToJSON(answer.data) : NULL;
    rules = jget(jget(json, "mbsPolicies"), "mbsPccRules");
    CHECK(rules != NULL && jget(rules, "rule-3") != NULL && cJSON_IsNull(jget(rules, "rule-3")));
    CHECK(rules != NULL && jget(rules, "rule-1") == NULL);
    if (json) cJSON_Delete(json);
    pcf_mbs_answer_clear(&answer);
    drop_policy(id);
}

/* The Npcf_MBSPolicyControl resources and methods, as the SBI hands the requests to the PCF */

static cJSON *reply_json(void)
{
    return reply.content ? cJSON_Parse(reply.content) : NULL;
}

/* The identifier of the resource that a 201 answer names in its Location header */
static char *location_id(void)
{
    const char *slash = reply.location ? strrchr(reply.location, '/') : NULL;

    return slash ? ogs_strdup(slash + 1) : NULL;
}

/* The status, the title and the cause that the ProblemDetails of the last answer carries */
static void check_problem(int status, const char *cause)
{
    cJSON *body = reply_json();

    CHECK_INT(status, reply.status);
    CHECK(body != NULL);
    CHECK_INT(status, jget(body, "status") ? jget(body, "status")->valueint : 0);
    CHECK_STR(cause, jtext(body, "cause"));
    CHECK(jtext(body, "title") != NULL);
    if (body) cJSON_Delete(body);
}

/* An Individual MBS Policy that the wire creates; the id is the one of the Location header */
static char *wire_policy(const char *service)
{
    char *body = ogs_msprintf("{\"mbsSessionId\":" TMGI("%s") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", service);
    char *id;

    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, body);
    ogs_free(body);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    id = location_id();
    CHECK(id != NULL);
    return id;
}

#define UNKNOWN_ID "0e0e0e0e-0e0e-0e0e-0e0e-0e0e0e0e0e0e"

/*
 * TS 29.537 V19.3.0 clause 6.1.3.2.3.1: “This method shall support the URI query parameters specified in table 6.1.3.2.3.1-1.” (case 04feb13b99da)
 * TS 29.537 V19.3.0 clause 6.1.3.3.3.2: “This method shall support the URI query parameters specified in table 6.1.3.3.3.2-1.” (case 20d15c893e5c)
 * TS 29.537 V19.3.0 clause 6.1.3.3.3.1: “This method shall support the URI query parameters specified in table 6.1.3.3.3.1-1.” (case 9f4ba59490f4)
 * The tables name no URI query parameter for these methods: the Create, the retrieval and the deletion are served with none, and
 * a POST of the Individual MBS Policy that is not its update operation is refused and changes nothing.
 */
static void test_04feb13b99da_20d15c893e5c_9f4ba59490f4_the_requests_need_no_query_parameter(void)
{
    char *id = wire_policy("000701");

    if (!id) return;
    policy_call(OGS_SBI_HTTP_METHOD_GET, id, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);

    policy_call(OGS_SBI_HTTP_METHOD_POST, id, NULL, "{" SESSION("000701") "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}");
    CHECK(reply.status >= 400 && reply.status < 500);
    CHECK(pcf_mbs_policy_find(id) != NULL);

    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    CHECK(pcf_mbs_policy_find(id) == NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 Table 6.1.3.2.3.1-4: “Location | string | M | 1 | Contains the URI of the newly created resource, according to the structure: {apiRoot}/npcf-mbspolicycontrol/<apiVersion>/mbs-policies/{mbsPolicyId}” (case 0bf94a61f9ff)
 * The 201 answer has the Location header with the URI of the new resource: the apiRoot, the service npcf-mbspolicycontrol, its
 * version, mbs-policies and the policy id, which is the id of the policy that the PCF holds. Other answers have none.
 */
static void test_0bf94a61f9ff_ae0fb77ef096_the_201_has_the_location_of_the_new_policy(void)
{
    char *id = wire_policy("000702");
    char *expected;

    if (!id) return;
    expected = ogs_msprintf("http://pcf.example:7777/npcf-mbspolicycontrol/v1/mbs-policies/%s", id);
    CHECK_STR(expected, reply.location);
    ogs_free(expected);
    CHECK(pcf_mbs_policy_find(id) != NULL);

    policy_call(OGS_SBI_HTTP_METHOD_GET, id, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK(reply.location == NULL);
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    CHECK(reply.location == NULL);
    ogs_free(id);

    pcf_mbs_config()->max_bitrate = 1000000;
    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000702") "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, reply.status);
    CHECK(reply.location == NULL);
    config_reset();
}

/*
 * TS 29.537 V19.3.0 clause 6.1.3.2.3.1: “This method shall support the request data structures specified in table 6.1.3.2.3.1-2 and the response data structures and response codes specified in table 6.1.3.2.3.1-3.” (case 1f7ce1929fdc)
 * TS 29.537 V19.3.0 Table 6.1.3.2.3.1-3: “MbsPolicyData | M | 1 | 201 Created | Successful case. An Individual MBS Policy resource is successfully created.” (case 98459236ee60)
 * TS 29.537 V19.3.0 Table 6.1.6.2.4-1: “mbsPolicyCtxtData | MbsPolicyCtxtData | M | 1 | Contains the parameters used to request MBS Policy Association creation/update. |” (case 4d661251d302)
 * TS 29.537 V19.3.0 Table 6.1.6.2.4-1: “mbsPolicies | MbsPolicyDecision | C | 0..1 | Contains the provisioned MBS Policy Decision containing the MBS policies authorized by the PCF. This attribute shall be present in the response to a request to create an MBS Policy Association or a request to retrieve the properties of an existing MBS Policy Association, and may be present in the response to a request to update an existing MBS Policy Association. |” (case b2af6039e028)
 * TS 29.537 V19.3.0 Table 6.1.6.2.4-1: “suppFeat | SupportedFeatures | C | 0..1 | Contains the list of negotiated supported features defined in clause 6.1.8. This attribute shall be provided by the PCF in the response to a request in which the NF service consumer provided the list of features that it supports. |” (case 98159be45a89)
 * The Create takes the MbsPolicyCtxtData and a success is the 201 with the MbsPolicyData: the context data of the association,
 * the policy decision that the PCF authorized, and the negotiated features when the request had a list of them.
 */
static void test_1f7ce1929fdc_98459236ee60_4d661251d302_b2af6039e028_98159be45a89_7d95f4a29b45_c68f2008e264_the_201_body_is_the_mbs_policy_data(void)
{
    cJSON *body, *ctxt, *policies;
    char *id;

    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL,
            "{" SESSION("000703") ",\"dnn\":\"mbs\",\"suppFeat\":\"1\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    body = reply_json();
    CHECK(body != NULL);
    ctxt = jget(body, "mbsPolicyCtxtData");
    CHECK(ctxt != NULL);
    CHECK(jget(ctxt, "mbsSessionId") != NULL);
    CHECK_STR("mbs", jtext(ctxt, "dnn"));
    CHECK(jget(ctxt, "mbsServInfo") != NULL);
    policies = jget(body, "mbsPolicies");
    CHECK(policies != NULL && jget(policies, "mbsPccRules") != NULL && jget(policies, "mbsQosDecs") != NULL);
    CHECK_STR("1", jtext(body, "suppFeat"));
    if (body) cJSON_Delete(body);
    id = location_id();
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    ogs_free(id);

    /* no list of features in the request: none in the answer */
    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000704") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    body = reply_json();
    CHECK(body != NULL && jget(body, "mbsPolicyCtxtData") != NULL && jget(body, "mbsPolicies") != NULL);
    CHECK(jget(body, "suppFeat") == NULL);
    if (body) cJSON_Delete(body);
    id = location_id();
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 Table 6.1.3.2.3.1-2: “MbsPolicyCtxtData | M | 1 | Contains the parameters to request the creation of an MBS Policy Association.” (case 4f7926d630bc)
 * TS 29.537 V19.3.0 Table 6.1.3.3.4.2.2-1: “MbsPolicyCtxtDataUpdate | M | 1 | Contains the parameters to request the update of the Individual MBS Policy resource.” (case a1f711be688a)
 * The body is mandatory: a Create without the MbsPolicyCtxtData and an Update without the MbsPolicyCtxtDataUpdate are refused with
 * the 400 status code and the cause ERROR_INPUT_PARAMETERS, and the association that the Update names stays as it was.
 */
static void test_4f7926d630bc_a1f711be688a_the_post_without_its_body_is_refused_with_error_input_parameters(void)
{
    char *id;

    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    CHECK_STR("ERROR_INPUT_PARAMETERS", reply.cause);

    id = wire_policy("000705");
    if (!id) return;
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    CHECK_STR("ERROR_INPUT_PARAMETERS", reply.cause);
    CHECK(pcf_mbs_policy_find(id) != NULL);
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 Table 6.1.3.2.3.1-3: “ProblemDetails | O | 0..1 | 400 Bad Request | (NOTE 2)” (case bbcbf6ead5d9)
 * TS 29.537 V19.3.0 Table 6.1.3.2.3.1-3: “ProblemDetails | O | 0..1 | 403 Forbidden | (NOTE 2)” (case ba4c37b6f6b7)
 * The errors of the POST requests are answered with the ProblemDetails (status, title and cause): 400 for input that is wrong,
 * service information that is invalid and flow descriptions that are not respected, 403 for service information that is not
 * authorized and for a context that is denied, and 404 for an Update of an association that does not exist.
 */
static void test_bbcbf6ead5d9_ba4c37b6f6b7_0680aa5b3690_the_errors_of_a_post_are_problem_details(void)
{
    char *id;

    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"01\"," PLMN "}}}");
    check_problem(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "ERROR_INPUT_PARAMETERS");
    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000706") ",\"mbsServInfo\":{\"mbsMediaComps\":{\"2\":{\"mbsMedCompNum\":1," FLOW
            ",\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\"}}}}}");
    check_problem(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MBS_SERVICE_INFO");
    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000706") ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,"
            "\"mbsFlowDescs\":[\"deny in 17 from any to any\"],\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\"}}}}}");
    check_problem(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "FILTER_RESTRICTIONS_NOT_RESPECTED");

    pcf_mbs_config()->max_bitrate = 1000000;
    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000706") "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}");
    check_problem(OGS_SBI_HTTP_STATUS_FORBIDDEN, "MBS_SERVICE_INFO_NOT_AUTHORIZED");
    config_reset();
    pcf_mbs_config()->deny = true;
    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000706") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    check_problem(OGS_SBI_HTTP_STATUS_FORBIDDEN, "MBS_POLICY_CONTEXT_DENIED");
    config_reset();

    /* the Update: an association that does not exist, and service information that is invalid */
    policy_call(OGS_SBI_HTTP_METHOD_POST, UNKNOWN_ID, "update", "{" SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}");
    check_problem(OGS_SBI_HTTP_STATUS_NOT_FOUND, "MBS_POLICY_ASSOCIATION_NOT_FOUND");
    id = wire_policy("000707");
    if (!id) return;
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{\"mbsServInfo\":{\"mbsMediaComps\":{\"2\":{\"mbsMedCompNum\":1," FLOW
            ",\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\"}}}}}");
    check_problem(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MBS_SERVICE_INFO");
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 Table 6.1.3.2.3.1-3: “MbsExtProblemDetails | O | 0..1 | 403 Forbidden | (NOTE 2)” (case d6e5eb6acdd7)
 * The 403 for service information that is not authorized is the ProblemDetails together with the acceptable MBS service
 * information, which is the maximum acceptable bandwidth (accMaxMbsBw) of the whole session when the operator limits it. The
 * 403 of a denied context has none.
 */
static void test_d6e5eb6acdd7_the_403_carries_the_acceptable_service_information(void)
{
    cJSON *body;
    char *id;

    pcf_mbs_config()->max_bitrate = 1000000;
    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000708") "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}");
    check_problem(OGS_SBI_HTTP_STATUS_FORBIDDEN, "MBS_SERVICE_INFO_NOT_AUTHORIZED");
    body = reply_json();
    CHECK(body != NULL && jtext(body, "accMaxMbsBw") != NULL);
    if (body && jtext(body, "accMaxMbsBw")) CHECK_INT(1000000, rate(jtext(body, "accMaxMbsBw")));
    CHECK(body != NULL && jget(body, "accMbsServInfo") == NULL);
    if (body) cJSON_Delete(body);

    config_reset();
    id = wire_policy("000709");
    if (!id) return;
    pcf_mbs_config()->max_bitrate = 1000000;
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{" SERV_INFO(AUDIO_COMP(1, "3 Mbps")) "}");
    check_problem(OGS_SBI_HTTP_STATUS_FORBIDDEN, "MBS_SERVICE_INFO_NOT_AUTHORIZED");
    body = reply_json();
    CHECK(body != NULL && jtext(body, "accMaxMbsBw") != NULL);
    if (body) cJSON_Delete(body);
    config_reset();

    pcf_mbs_config()->deny = true;
    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000708") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    check_problem(OGS_SBI_HTTP_STATUS_FORBIDDEN, "MBS_POLICY_CONTEXT_DENIED");
    body = reply_json();
    CHECK(body != NULL && jget(body, "accMaxMbsBw") == NULL && jget(body, "accMbsServInfo") == NULL);
    if (body) cJSON_Delete(body);
    config_reset();
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 clause 6.1.3.3.3.2: “This method shall support the request data structures specified in table 6.1.3.3.3.2-2 and the response data structures and response codes specified in table 6.1.3.3.3.2-3.” (case e4803224de41)
 * TS 29.537 V19.3.0 Table 6.1.3.3.3.2-3: “n/a | | | 204 No Content | Successful response. The Individual MBS Policy resource was successfully deleted.” (case 82f0ef2c284f)
 * TS 29.537 V19.3.0 Table 6.1.3.3.3.2-3: “ProblemDetails | O | 0..1 | 404 Not Found | (NOTE 2)” (case 9aec2662b3ca)
 * The deletion has no request body, a success is the 204 status code with no body and the association is gone, and one of an
 * association that does not exist is the 404 status code with the ProblemDetails.
 */
static void test_e4803224de41_82f0ef2c284f_9aec2662b3ca_71eccff5801b_the_delete_answers_204_without_body_or_404_with_problem_details(void)
{
    char *id = wire_policy("000710");

    if (!id) return;
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    CHECK(reply.content == NULL);
    CHECK(pcf_mbs_policy_find(id) == NULL);

    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    check_problem(OGS_SBI_HTTP_STATUS_NOT_FOUND, "MBS_POLICY_ASSOCIATION_NOT_FOUND");
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 Table 6.1.3.3.3.1-3: “MbsPolicyData | M | 1 | 200 OK | Successful case. The requested Individual MBS Policy resource is successfully returned in the response body.” (case ca888bdd5a50)
 * TS 29.537 V19.3.0 clause 6.1.3.3.3.1: “This method shall support the request data structures specified in table 6.1.3.3.3.1-2 and the response data structures and response codes specified in table 6.1.3.3.3.1-3.” (case 4d3f73546a28)
 * The retrieval has no request body and a success is the 200 status code with the MbsPolicyData that holds the policies that the
 * PCF keeps, and the triggers that the consumer holds; an association that this PCF does not hold is the 404 status code with the
 * ProblemDetails, or the redirect to the alternative PCF when the operator named one.
 */
static void test_4d3f73546a28_ca888bdd5a50_7f6e3d1e7e6a_the_get_answers_the_policy_data_or_a_problem_or_a_redirect(void)
{
    cJSON *body, *decision;
    char *id;

    pcf_mbs_config()->pcrts = 1u << OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE;
    id = wire_policy("000711");
    if (!id) return;
    policy_call(OGS_SBI_HTTP_METHOD_GET, id, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK(body != NULL && jget(body, "mbsPolicyCtxtData") != NULL);
    decision = jget(body, "mbsPolicies");
    CHECK(decision != NULL && jget(decision, "mbsPccRules") != NULL && jget(decision, "mbsQosDecs") != NULL);
    CHECK(decision != NULL && jget(decision, "mbsPcrts") != NULL && cJSON_GetArraySize(jget(decision, "mbsPcrts")) == 1);
    if (body) cJSON_Delete(body);
    config_reset();

    policy_call(OGS_SBI_HTTP_METHOD_GET, UNKNOWN_ID, NULL, NULL);
    check_problem(OGS_SBI_HTTP_STATUS_NOT_FOUND, "MBS_POLICY_ASSOCIATION_NOT_FOUND");

    CHECK(pcf_mbs_config_set_alternative(pcf_mbs_config(), ALT_ROOT, ALT_ID, true));
    policy_call(OGS_SBI_HTTP_METHOD_GET, UNKNOWN_ID, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT, reply.status);
    CHECK_STR(ALT_ROOT "/npcf-mbspolicycontrol/v1/mbs-policies/" UNKNOWN_ID, reply.location);
    CHECK_STR("nfinst=" ALT_ID, reply.target);
    /* a policy that the PCF holds is not redirected */
    policy_call(OGS_SBI_HTTP_METHOD_GET, id, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    CHECK(pcf_mbs_config_set_alternative(pcf_mbs_config(), NULL, NULL, false));

    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 clause 6.1.3.3.4.2.2: “This operation shall support the request data structures specified in table 6.1.3.3.4.2.2-1 and the response data structure and response codes specified in table 6.1.3.3.4.2.2-2.” (case df09011644b3)
 * TS 29.537 V19.3.0 Table 6.1.3.3.4.2.2-2: “MbsPolicyData | M | 1 | 200 OK | Successful case. The targeted Individual MBS Policy resource is successfully updated.” (case e569ad9bcc59)
 * The Update takes the MbsPolicyCtxtDataUpdate and a success is the 200 status code with the MbsPolicyData: the context data, and
 * the delta of the policies when something changed (the changed rule and its MBS QoS decision only), and none when nothing did.
 */
static void test_df09011644b3_e569ad9bcc59_9d6a97e8728b_a9857bd94132_the_update_answers_200_with_the_policy_data_delta(void)
{
    cJSON *body, *decision, *rules;
    char *id = wire_policy("000712");

    if (!id) return;
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{" SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK(body != NULL && jget(body, "mbsPolicyCtxtData") != NULL);
    decision = jget(body, "mbsPolicies");
    CHECK(decision != NULL);
    rules = jget(decision, "mbsPccRules");
    CHECK(rules != NULL && jget(rules, "rule-1") != NULL);
    CHECK(decision != NULL && jget(jget(decision, "mbsQosDecs"), "qos-1") != NULL);
    CHECK_INT(2000000, rate(jtext(jget(jget(decision, "mbsQosDecs"), "qos-1"), "mbrDl")));
    if (body) cJSON_Delete(body);

    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{" SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK(body != NULL && jget(body, "mbsPolicyCtxtData") != NULL);
    CHECK(body != NULL && jget(body, "mbsPolicies") == NULL);
    if (body) cJSON_Delete(body);
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 Table 6.1.3.3.4.1-1: “Update | /mbs-policies/{mbsPolicyId}/update | Update (POST) | Request the update of an existing MBS Policy Association.” (case 7fadbae3253b)
 * The Update is the custom operation update (POST) of the Individual MBS Policy: it is served at the path of the policy with
 * update, of a policy that the PCF holds, and one for a policy that it does not hold is the 404 status code.
 */
static void test_7fadbae3253b_2196cc41f061_fe1c496166d7_the_update_operation_is_served_at_the_update_path_of_the_individual_policy(void)
{
    pcf_mbs_answer_t answer;
    char *id = wire_policy("000713");

    if (!id) return;
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{" SERV_INFO(AUDIO_COMP(1, "3 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_get(id, &answer);
    CHECK(answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1) != NULL);
    if (answer.data && answer.data->mbs_policies && qos_n(answer.data->mbs_policies, 1))
        CHECK_INT(3000000, rate(qos_n(answer.data->mbs_policies, 1)->mbr_dl));
    pcf_mbs_answer_clear(&answer);

    policy_call(OGS_SBI_HTTP_METHOD_POST, UNKNOWN_ID, "update", "{" SERV_INFO(AUDIO_COMP(1, "3 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, reply.status);
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 clause 6.1.3.2.1: “This resource represents the collection of "Individual MBS Policy" resources managed by the PCF.” (case ae5ac0a44d2e)
 * TS 29.537 V19.3.0 Table 6.1.3.1-1: “MBS Policies | /mbs-policies | POST | Request the creation of a new Individual MBS Policy resource.” (case a31bdaca6bdc)
 * TS 29.537 V19.3.0 clause 6.1.3.2.2: “This resource shall support the resource URI variables defined in table 6.1.3.2.2-1.” (case f627f2180f9c)
 * TS 29.537 V19.3.0 clause 6.1.3.1: “This clause describes the structure for the resource URIs and the resources and methods used for the Npcf_MBSPolicyControl service.” (case 22e80fea95c9)
 * TS 29.537 V19.3.0 clause 6.1.3.1: “Figure 6.1.3.1-1 depicts the resource URIs structure for the Npcf_MBSPolicyControl API.” (case b79906fceb4b)
 * The collection of the Individual MBS Policies is served at mbs-policies, under the apiRoot (its only URI variable), the service
 * npcf-mbspolicycontrol and its version: the POST of it creates a policy, and no other method is served on it.
 */
static void test_ae5ac0a44d2e_a31bdaca6bdc_f627f2180f9c_22e80fea95c9_b79906fceb4b_the_collection_of_policies_is_served_at_mbs_policies(void)
{
    char *id = wire_policy("000714");

    if (!id) return;
    CHECK(reply.location != NULL && !strncmp(reply.location, "http://pcf.example:7777/npcf-mbspolicycontrol/v1/mbs-policies/",
                sizeof("http://pcf.example:7777/npcf-mbspolicycontrol/v1/mbs-policies/") - 1));
    CHECK(pcf_mbs_policy_find(id) != NULL);

    policy_call(OGS_SBI_HTTP_METHOD_GET, NULL, NULL, NULL);
    CHECK(reply.status >= 400 && reply.status < 500);
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL, NULL);
    CHECK(reply.status >= 400 && reply.status < 500);
    CHECK(pcf_mbs_policy_find(id) != NULL);
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 clause 6.1.3.3.1: “This resource represents an "Individual MBS Policy" resource managed by the PCF.” (case 8f1ed62fa0bf)
 * TS 29.537 V19.3.0 clause 6.1.3.3.2: “This resource shall support the resource URI variables defined in table 6.1.3.3.2-1.” (case 25f7dfdd7b46)
 * TS 29.537 V19.3.0 Table 6.1.3.1-1: “Individual MBS Policy | /mbs-policies/{mbsPolicyId} | GET | Request the retrieval of an existing Individual MBS Policy resource.” (case 126830fbba4e)
 * TS 29.537 V19.3.0 Table 6.1.3.1-1: “Individual MBS Policy | /mbs-policies/{mbsPolicyId} | DELETE | Request the deletion of an existing Individual MBS Policy resource.” (case b2023df9d51f)
 * TS 29.537 V19.3.0 Table 6.1.3.1-1: “Individual MBS Policy | /mbs-policies/{mbsPolicyId} | Update (POST) | Request the update of an existing Individual MBS Policy resource.” (case d503ff71263d)
 * An Individual MBS Policy is served at mbs-policies and its identifier, which is unique to it: the policies of two sessions have
 * two identifiers, and a GET, the Update and a DELETE of one reach that one only. A PATCH of it is not served.
 */
static void test_8f1ed62fa0bf_25f7dfdd7b46_126830fbba4e_b2023df9d51f_d503ff71263d_489e6ecf9900_7700e7c27226_9d317e24b2e8_the_individual_policy_is_served_at_its_id(void)
{
    char *first = wire_policy("000715");
    char *second = wire_policy("000716");
    cJSON *body;

    if (!first || !second) return;
    CHECK(strcmp(first, second) != 0);

    policy_call(OGS_SBI_HTTP_METHOD_POST, second, "update", "{" SERV_INFO(AUDIO_COMP(1, "4 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    policy_call(OGS_SBI_HTTP_METHOD_GET, first, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK(body != NULL);
    CHECK_STR("000715", jtext(jget(jget(jget(body, "mbsPolicyCtxtData"), "mbsSessionId"), "tmgi"), "mbsServiceId"));
    CHECK_INT(1000000, rate(jtext(jget(jget(jget(body, "mbsPolicies"), "mbsQosDecs"), "qos-1"), "mbrDl")));
    if (body) cJSON_Delete(body);

    policy_call(OGS_SBI_HTTP_METHOD_PATCH, first, NULL, NULL);
    CHECK(reply.status >= 400 && reply.status < 500);
    CHECK(pcf_mbs_policy_find(first) != NULL);

    policy_call(OGS_SBI_HTTP_METHOD_DELETE, first, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    CHECK(pcf_mbs_policy_find(first) == NULL && pcf_mbs_policy_find(second) != NULL);
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, second, NULL, NULL);
    ogs_free(first);
    ogs_free(second);
}

/* The Npcf_MBSPolicyAuthorization resources and methods, as the SBI hands the requests to the PCF */

/* One request to the contexts resources as the SBI hands it to the handler: built as a consumer builds it and parsed */
static void auth_call(const char *method, const char *id, const char *body)
{
    ogs_sbi_message_t message, parsed;
    ogs_sbi_request_t *request;
    cJSON *item = NULL;
    char *uri;
    bool patch = !strcmp(method, OGS_SBI_HTTP_METHOD_PATCH);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)method;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_npcf_mbspolicyauth);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_CONTEXTS;
    message.h.resource.component[1] = (char *)id;
    if (body) {
        item = json_or_die(body);
        if (patch) {
            message.MbsAppSessionCtxtPatch = OpenAPI_mbs_app_session_ctxt_patch_parseFromJSON(item);
            message.http.content_type = (char *)OGS_SBI_CONTENT_MERGE_PATCH_TYPE;
        } else {
            message.MbsAppSessionCtxt = OpenAPI_mbs_app_session_ctxt_parseFromJSON(item);
        }
    }
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    if (item) cJSON_Delete(item);
    if (message.MbsAppSessionCtxt) OpenAPI_mbs_app_session_ctxt_free(message.MbsAppSessionCtxt);
    if (message.MbsAppSessionCtxtPatch) OpenAPI_mbs_app_session_ctxt_patch_free(message.MbsAppSessionCtxtPatch);
    if (!request) exit(2);

    uri = id ? ogs_msprintf("/npcf-mbspolicyauth/v1/contexts/%s", id) : ogs_strdup("/npcf-mbspolicyauth/v1/contexts");
    ogs_sbi_header_free(&request->h);
    memset(&request->h, 0, sizeof(request->h));
    request->h.method = ogs_strdup(method);
    request->h.uri = uri;
    CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
    reply_clear();
    pcf_nmbspolicyauth_handle((ogs_sbi_stream_t *)&dummy_stream, &parsed);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);
}

/* A context that the wire creates for the session of the service id, with the members of extra (a JSON text that starts with a comma) */
static char *wire_context(const char *service, const char *extra)
{
    char *body = ogs_msprintf("{" SESSION("%s") "%s," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", service, extra);
    char *id;

    auth_call(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    ogs_free(body);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    id = location_id();
    CHECK(id != NULL);
    return id;
}

/* The maximum bandwidth of the MBS QoS decision of component 1 that the policy of the session holds */
static uint64_t held_rate(const char *tmgi_json)
{
    char *key = session_key_of(tmgi_json, false, 0);
    const OpenAPI_mbs_policy_decision_t *decision = pcf_mbs_authorized_decision(key);
    OpenAPI_mbs_qos_dec_t *dec = qos_n(decision, 1);
    uint64_t value = dec ? rate(dec->mbr_dl) : 0;

    ogs_free(key);
    return value;
}

#define PATCH_BW(bw) "{" SERV_INFO(AUDIO_COMP(1, bw)) "}"

/*
 * TS 29.537 V19.3.0 clause 6.2.3.2.3.1: “This method shall support the URI query parameters specified in table 6.2.3.2.3.1-1.” (case 0eb130b21f5a)
 * TS 29.537 V19.3.0 clause 6.2.3.3.3.1: “This method shall support the URI query parameters specified in table 6.2.3.3.3.1-1.” (case 0f5d938a2071)
 * TS 29.537 V19.3.0 clause 6.2.3.3.3.3: “This method shall support the URI query parameters specified in table 6.2.3.3.3.3-1.” (case 2b43174da517)
 * TS 29.537 V19.3.0 clause 6.2.3.3.3.2: “This method shall support the URI query parameters specified in table 6.2.3.3.3.2-1.” (case f42b7271ade5)
 * The tables name no URI query parameter for the Create, the retrieval, the modification and the deletion of an MBS Application
 * Session Context: each is served with none.
 */
static void test_0eb130b21f5a_0f5d938a2071_2b43174da517_f42b7271ade5_the_requests_need_no_query_parameter(void)
{
    char *id = wire_context("000801", "");

    if (!id) return;
    auth_call(OGS_SBI_HTTP_METHOD_GET, id, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    auth_call(OGS_SBI_HTTP_METHOD_PATCH, id, PATCH_BW("2 Mbps"));
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    CHECK(pcf_mbs_appctx_find(id) == NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 clause 6.2.3.2.3.1: “This method shall support the request data structures specified in table 6.2.3.2.3.1-2 and the response data structures and response codes specified in table 6.2.3.2.3.1-3.” (case 330498aada5c)
 * TS 29.537 V19.3.0 clause 6.2.3.3.3.1: “This method shall support the request data structures specified in table 6.2.3.3.3.1-2 and the response data structures and response codes specified in table 6.2.3.3.3.1-3.” (case c712129f6715)
 * TS 29.537 V19.3.0 clause 6.2.3.3.3.3: “This method shall support the request data structures specified in table 6.2.3.3.3.3-2 and the response data structures and response codes specified in table 6.2.3.3.3.3-3.” (case 504409a18910)
 * TS 29.537 V19.3.0 clause 6.2.3.3.3.2: “This method shall support the request data structures specified in table 6.2.3.3.3.2-2 and the response data structures and response codes specified in table 6.2.3.3.3.2-3.” (case ba46811336bc)
 * The Create takes the MbsAppSessionCtxt and answers 201 with it, the retrieval answers 200 with it, the modification takes the
 * MbsAppSessionCtxtPatch and answers 200 with it or 204, and the deletion answers 204 with no body. A context that does not
 * exist is the 404 with the ProblemDetails, and the body that the request has to have is mandatory.
 */
static void test_330498aada5c_c712129f6715_504409a18910_ba46811336bc_the_operations_take_and_answer_their_data_structures(void)
{
    cJSON *body;
    char *id;

    auth_call(OGS_SBI_HTTP_METHOD_POST, NULL, "{" SESSION("000802") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    body = reply_json();
    CHECK(body != NULL && jget(body, "mbsSessionId") != NULL && jget(body, "mbsServInfo") != NULL);
    if (body) cJSON_Delete(body);
    id = location_id();
    if (!id) return;

    auth_call(OGS_SBI_HTTP_METHOD_GET, id, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK(body != NULL && jget(body, "mbsSessionId") != NULL && jget(body, "mbsServInfo") != NULL);
    if (body) cJSON_Delete(body);

    auth_call(OGS_SBI_HTTP_METHOD_PATCH, id, PATCH_BW("2 Mbps"));
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK(body != NULL && jget(body, "mbsSessionId") != NULL);
    if (body) cJSON_Delete(body);
    CHECK_INT(2000000, held_rate(TMGI("000802")));
    auth_call(OGS_SBI_HTTP_METHOD_PATCH, id, PATCH_BW("2 Mbps"));
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    CHECK(reply.content == NULL);

    auth_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    CHECK(reply.content == NULL);

    auth_call(OGS_SBI_HTTP_METHOD_GET, id, NULL);
    check_problem(OGS_SBI_HTTP_STATUS_NOT_FOUND, "MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND");
    auth_call(OGS_SBI_HTTP_METHOD_PATCH, id, PATCH_BW("2 Mbps"));
    check_problem(OGS_SBI_HTTP_STATUS_NOT_FOUND, "MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND");
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL);
    check_problem(OGS_SBI_HTTP_STATUS_NOT_FOUND, "MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND");

    /* the bodies that are mandatory */
    auth_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    CHECK_STR("MANDATORY_IE_MISSING", reply.cause);
    ogs_free(id);
    id = wire_context("000802", "");
    if (!id) return;
    auth_call(OGS_SBI_HTTP_METHOD_PATCH, id, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, reply.status);
    CHECK_STR("MANDATORY_IE_MISSING", reply.cause);
    CHECK(pcf_mbs_appctx_find(id) != NULL);
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 clause 6.2.3.2.1: “This resource represents the collection of "Individual MBS Application Session Context" resources managed by the PCF.” (case b012c190d960)
 * TS 29.537 V19.3.0 clause 6.2.3.2.2: “This resource shall support the resource URI variables defined in table 6.2.3.2.2-1.” (case 4a90e6e7121e)
 * The collection of the contexts is served at contexts, under the apiRoot (its only URI variable), the service
 * npcf-mbspolicyauth and its version: the POST of it creates a context, and no other method is served on it.
 */
static void test_b012c190d960_4a90e6e7121e_the_collection_of_contexts_is_served_at_contexts(void)
{
    char *id = wire_context("000803", "");

    if (!id) return;
    CHECK(reply.location != NULL && !strncmp(reply.location, "http://pcf.example:7777/npcf-mbspolicyauth/v1/contexts/",
                sizeof("http://pcf.example:7777/npcf-mbspolicyauth/v1/contexts/") - 1));
    CHECK(pcf_mbs_appctx_find(id) != NULL);

    auth_call(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK(reply.status >= 400 && reply.status < 500);
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL);
    CHECK(reply.status >= 400 && reply.status < 500);
    auth_call(OGS_SBI_HTTP_METHOD_PATCH, NULL, PATCH_BW("2 Mbps"));
    CHECK(reply.status >= 400 && reply.status < 500);
    CHECK(pcf_mbs_appctx_find(id) != NULL && held_rate(TMGI("000803")) == 1000000);
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 clause 6.2.3.3.1: “This resource represents an "Individual MBS Application Session Context" resource managed by the PCF.” (case f2c0d57fda4a)
 * TS 29.537 V19.3.0 clause 6.2.3.3.2: “This resource shall support the resource URI variables defined in table 6.2.3.3.2-1.” (case 6f299dac9fba)
 * An Individual MBS Application Session Context is served at contexts and its identifier, which is unique to it: the contexts of
 * two sessions have two identifiers, and a retrieval, a modification and a deletion of one reach that one only. A POST of it is
 * not served.
 */
static void test_f2c0d57fda4a_6f299dac9fba_the_individual_context_is_served_at_its_id(void)
{
    char *first = wire_context("000804", "");
    char *second = wire_context("000805", "");
    cJSON *body;

    if (!first || !second) return;
    CHECK(strcmp(first, second) != 0);

    auth_call(OGS_SBI_HTTP_METHOD_PATCH, second, PATCH_BW("4 Mbps"));
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    auth_call(OGS_SBI_HTTP_METHOD_GET, first, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK(body != NULL);
    CHECK_STR("000804", jtext(jget(jget(body, "mbsSessionId"), "tmgi"), "mbsServiceId"));
    if (body) cJSON_Delete(body);
    CHECK_INT(1000000, held_rate(TMGI("000804")));
    CHECK_INT(4000000, held_rate(TMGI("000805")));

    auth_call(OGS_SBI_HTTP_METHOD_POST, first, "{" SESSION("000804") "," SERV_INFO(AUDIO_COMP(1, "9 Mbps")) "}");
    CHECK(reply.status >= 400 && reply.status < 500);
    CHECK_INT(1000000, held_rate(TMGI("000804")));

    auth_call(OGS_SBI_HTTP_METHOD_DELETE, first, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    CHECK(pcf_mbs_appctx_find(first) == NULL && pcf_mbs_appctx_find(second) != NULL);
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, second, NULL);
    ogs_free(first);
    ogs_free(second);
}

/*
 * TS 29.537 V19.3.0 Table 6.2.6.2.2-1: “mbsSessionId | MbsSessionId | M | 1 | Represents the identifier of the corresponding MBS Session. |” (case 60a233256ddb)
 * The context is that of the MBS session that the mbsSessionId names (a TMGI or a source specific multicast address), and the
 * policies are held for that session; an mbsSessionId that names no session is refused with the 400 status code and the cause
 * MANDATORY_IE_INCORRECT, and creates no context.
 */
static void test_60a233256ddb_the_context_is_that_of_the_session_of_its_mbs_session_id(void)
{
    char *id = wire_context("000806", "");
    char *key = session_key_of(TMGI("000806"), false, 0);
    cJSON *body;

    if (!id) return;
    CHECK(pcf_mbs_authorized_decision(key) != NULL);
    auth_call(OGS_SBI_HTTP_METHOD_GET, id, NULL);
    body = reply_json();
    CHECK_STR("000806", jtext(jget(jget(body, "mbsSessionId"), "tmgi"), "mbsServiceId"));
    if (body) cJSON_Delete(body);
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL);
    CHECK(pcf_mbs_authorized_decision(key) == NULL);
    ogs_free(id);
    ogs_free(key);

    auth_call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":" "{\"tmgi\":{\"mbsServiceId\":\"01\"," PLMN "}}" "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    check_problem(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_INCORRECT");

    /* a source specific multicast address names a session too */
    auth_call(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsSessionId\":{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.7\"},"
            "\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.7\"}}}," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    id = location_id();
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 Table 6.2.6.2.2-1: “contactPcfInd | boolean | O | 0..1 | Indicates whether the PCF shall be contacted or not, i.e.: - "true" means that the PCF shall be contacted. - "false" means that the PCF shall not be contacted. - When this attribute is not present, the default value is "false". This attribute may be present only in the response to an MBS Application Session Context update request. |” (case 1a927ecbbf84)
 * The contactPcfInd is in the answer to a modification that changed the policies, as true, and in no other body: not in the
 * answer to the Create or to the retrieval, and a modification that changed nothing has the 204 and no body.
 */
static void test_1a927ecbbf84_the_contact_pcf_indication_is_in_the_answer_to_an_update_only(void)
{
    cJSON *body;
    char *id = wire_context("000807", "");

    if (!id) return;
    body = reply_json();
    CHECK(body != NULL && jget(body, "mbsSessionId") != NULL && jget(body, "contactPcfInd") == NULL);
    if (body) cJSON_Delete(body);
    auth_call(OGS_SBI_HTTP_METHOD_GET, id, NULL);
    body = reply_json();
    CHECK(body != NULL && jget(body, "contactPcfInd") == NULL);
    if (body) cJSON_Delete(body);

    auth_call(OGS_SBI_HTTP_METHOD_PATCH, id, PATCH_BW("3 Mbps"));
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK(body != NULL && jget(body, "contactPcfInd") != NULL && cJSON_IsTrue(jget(body, "contactPcfInd")));
    if (body) cJSON_Delete(body);

    auth_call(OGS_SBI_HTTP_METHOD_GET, id, NULL);
    body = reply_json();
    CHECK(body != NULL && jget(body, "contactPcfInd") == NULL);
    if (body) cJSON_Delete(body);
    auth_call(OGS_SBI_HTTP_METHOD_PATCH, id, PATCH_BW("3 Mbps"));
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    CHECK(reply.content == NULL);
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 clause 5.3.2.2.2: “- the "request for location-dependent MBS session" indication within the "reqForLocDepMbs" attribute, if the "AreaSessPolicy" feature is supported and the request corresponds to an MBS Session that is an instance of a location-dependent MBS service.” (case a31c2332c26b)
 * TS 29.537 V19.3.0 Table 6.2.8-1: “Support the provisioning of the "request for location dependent MBS session" indication to the PCF for MBS Sessions that are instances of a location-dependent MBS service. - Support that the PCF assigns and returns to the NF service consumer an Area Session Policy ID for an MBS Session that is an instance of a location-dependent MBS service.” (case a5221eb0fa19)
 * A request for a location-dependent MBS session (reqForLocDepMbs true) with the AreaSessPolicy feature in the supported
 * features gets an Area Session Policy ID in the 201, a different one for each instance of the service; a request without the
 * indication, with it false, or without the feature gets none.
 */
static void test_a31c2332c26b_a5221eb0fa19_the_request_for_a_location_dependent_session_gets_an_area_session_policy_id(void)
{
    cJSON *body;
    char *first, *second, *third;
    int area_first, area_second;

    first = wire_context("000808", ",\"suppFeat\":\"1\",\"reqForLocDepMbs\":true");
    body = reply_json();
    CHECK(body != NULL && jget(body, "areaSessPolId") != NULL);
    area_first = body && jget(body, "areaSessPolId") ? jget(body, "areaSessPolId")->valueint : 0;
    CHECK(body != NULL && jget(body, "reqForLocDepMbs") == NULL);
    if (body) cJSON_Delete(body);
    second = wire_context("000808", ",\"suppFeat\":\"1\",\"reqForLocDepMbs\":true");
    body = reply_json();
    area_second = body && jget(body, "areaSessPolId") ? jget(body, "areaSessPolId")->valueint : 0;
    if (body) cJSON_Delete(body);
    CHECK(area_first > 0 && area_second > 0 && area_first != area_second);

    third = wire_context("000809", ",\"suppFeat\":\"1\",\"reqForLocDepMbs\":false");
    body = reply_json();
    CHECK(body != NULL && jget(body, "areaSessPolId") == NULL);
    if (body) cJSON_Delete(body);
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, third, NULL);
    ogs_free(third);
    third = wire_context("000809", ",\"reqForLocDepMbs\":true");
    body = reply_json();
    CHECK(body != NULL && jget(body, "areaSessPolId") == NULL);
    if (body) cJSON_Delete(body);
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, third, NULL);
    ogs_free(third);

    auth_call(OGS_SBI_HTTP_METHOD_DELETE, first, NULL);
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, second, NULL);
    ogs_free(first);
    ogs_free(second);
}

/*
 * TS 29.537 V19.3.0 Table 6.1.8-1: “Support the provisioning of the Area Session Policy ID to the PCF for MBS Sessions that are instances of a location-dependent MBS service.” (case 7234fbdea372)
 * With the AreaSessPolicy feature negotiated, the Area Session Policy ID of the MBS Policy Association is part of what names
 * the MBS session, so the associations of one TMGI with two Area Session Policy IDs are two sessions; without the feature the
 * Area Session Policy ID is not used.
 */
static void test_7234fbdea372_the_area_session_policy_id_of_an_association_names_its_session(void)
{
    char *first, *second, *plain;
    char *key_first = session_key_of(TMGI("000813"), true, 5);
    char *key_second = session_key_of(TMGI("000813"), true, 6);
    char *key_base = session_key_of(TMGI("000813"), false, 0);

    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000813") ",\"suppFeat\":\"1\",\"areaSessPolId\":5,"
            SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    first = location_id();
    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000813") ",\"suppFeat\":\"1\",\"areaSessPolId\":6,"
            SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    second = location_id();
    CHECK(first && second && strcmp(first, second) != 0);
    CHECK(pcf_mbs_policy_find_by_session(key_first) == pcf_mbs_policy_find(first));
    CHECK(pcf_mbs_policy_find_by_session(key_second) == pcf_mbs_policy_find(second));
    CHECK(pcf_mbs_policy_find_by_session(key_first) != NULL && pcf_mbs_policy_find_by_session(key_second) != NULL);
    CHECK(pcf_mbs_policy_find_by_session(key_base) == NULL);

    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000813") ",\"areaSessPolId\":7," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    plain = location_id();
    CHECK(pcf_mbs_policy_find_by_session(key_base) == pcf_mbs_policy_find(plain));
    CHECK(pcf_mbs_policy_find_by_session(key_base) != NULL);

    policy_call(OGS_SBI_HTTP_METHOD_DELETE, first, NULL, NULL);
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, second, NULL, NULL);
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, plain, NULL, NULL);
    ogs_free(first);
    ogs_free(second);
    ogs_free(plain);
    ogs_free(key_first);
    ogs_free(key_second);
    ogs_free(key_base);
}

/*
 * TS 29.537 V19.3.0 clause 6.1.8: “The optional features listed in table 6.1.8-1 are defined for the Npcf_MBSPolicyControl API. They shall be negotiated using the extensibility mechanism defined in clause 6.6 of 3GPP TS 29.500 [4].” (case 3b463aa7604c)
 * The features of the Npcf_MBSPolicyControl API are AreaSessPolicy (1) and 5MBS2 (2): the PCF answers the intersection of the
 * list that the consumer sent and the list that it supports, which has 5MBS2 only when the operator configured the charging.
 */
static void test_3b463aa7604c_the_control_features_are_negotiated_from_the_list_of_the_consumer(void)
{
    cJSON *body;
    char *id;

    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000814") ",\"suppFeat\":\"3\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    body = reply_json();
    CHECK_STR("1", jtext(body, "suppFeat"));
    if (body) cJSON_Delete(body);
    id = location_id();
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    ogs_free(id);

    charging_on(OpenAPI_metering_method_VOLUME);
    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000814") ",\"suppFeat\":\"3\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    body = reply_json();
    CHECK_STR("3", jtext(body, "suppFeat"));
    if (body) cJSON_Delete(body);
    id = location_id();
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    ogs_free(id);
    config_reset();
}

/*
 * TS 29.537 V19.3.0 clause 6.2.8: “The optional features listed in table 6.2.8-1 are defined for the Npcf_MBSPolicyAuthorization API. They shall be negotiated using the extensibility mechanism defined in clause 6.6 of 3GPP TS 29.500 [4].” (case 7d20d0c05958)
 * The feature of the Npcf_MBSPolicyAuthorization API is AreaSessPolicy (1) only: the answer to a list that names 5MBS2 too has
 * AreaSessPolicy only, whatever the charging of the operator.
 */
static void test_7d20d0c05958_the_authorization_feature_is_area_sess_policy_only(void)
{
    cJSON *body;
    char *id;

    charging_on(OpenAPI_metering_method_VOLUME);
    id = wire_context("000815", ",\"suppFeat\":\"3\"");
    body = reply_json();
    CHECK_STR("1", jtext(body, "suppFeat"));
    if (body) cJSON_Delete(body);
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL);
    ogs_free(id);
    config_reset();
}

/*
 * TS 29.537 V19.3.0 clause 5.3.2.2.2: “- if errors occur when processing the HTTP POST request, the PCF shall apply the error handling procedures specified in clause 6.2.7;” (case 66eda20a4696)
 * TS 29.537 V19.3.0 clause 5.3.2.2.2: “- otherwise, when MBS policy authorization is not successful or the required MBS policies are not allowed, the PCF shall reject the request with an appropriate error response as specified below in this clause;” (case fc03c237b84b)
 * The Create that is not authorized, that has invalid service information or flow descriptions that the PCF cannot handle, is
 * rejected with the 400 or 403 status code and the ProblemDetails with the cause of the failure, and no context is created
 * for the session.
 */
static void test_66eda20a4696_fc03c237b84b_the_create_that_fails_is_rejected_with_a_problem_and_creates_no_context(void)
{
    char *key = session_key_of(TMGI("000816"), false, 0);

    auth_call(OGS_SBI_HTTP_METHOD_POST, NULL, "{" SESSION("000816") ",\"mbsServInfo\":{\"mbsMediaComps\":{\"2\":{\"mbsMedCompNum\":1," FLOW
            ",\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\"}}}}}");
    check_problem(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MBS_SERVICE_INFO");
    auth_call(OGS_SBI_HTTP_METHOD_POST, NULL, "{" SESSION("000816") ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,"
            "\"mbsFlowDescs\":[\"deny in 17 from any to any\"],\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\"}}}}}");
    check_problem(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "FILTER_RESTRICTIONS_NOT_RESPECTED");
    pcf_mbs_config()->max_bitrate = 1000000;
    auth_call(OGS_SBI_HTTP_METHOD_POST, NULL, "{" SESSION("000816") "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}");
    check_problem(OGS_SBI_HTTP_STATUS_FORBIDDEN, "MBS_SERVICE_INFO_NOT_AUTHORIZED");
    config_reset();

    CHECK(pcf_mbs_authorized_decision(key) == NULL);
    CHECK(!pcf_mbs_session_in_use(key));
    ogs_free(key);
}

/*
 * TS 29.537 V19.3.0 clause 5.3.2.4.2: “If errors occur when processing the HTTP DELETE request, the PCF shall apply the error handling procedures specified in clause 6.2.7.” (case 5c6cae52479a)
 * A deletion that fails, of a context that the PCF does not hold, is the 404 status code with the ProblemDetails (cause
 * MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND), and it changes nothing of the other contexts.
 */
static void test_5c6cae52479a_the_delete_that_fails_is_answered_with_the_problem_details(void)
{
    char *kept = wire_context("000817", "");
    char *gone = wire_context("000818", "");

    if (!kept || !gone) return;
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, gone, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, reply.status);
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, gone, NULL);
    check_problem(OGS_SBI_HTTP_STATUS_NOT_FOUND, "MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND");
    CHECK(pcf_mbs_appctx_find(kept) != NULL);
    CHECK_INT(1000000, held_rate(TMGI("000817")));
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, kept, NULL);
    ogs_free(kept);
    ogs_free(gone);
}

/*
 * TS 29.537 V19.3.0 Table 6.2.6.4.1-1: “ProblemDetails | 1 | Contains the details of the encountered problem, as defined in 3GPP TS 29.571 [15]. |” (case f7bc94ec092a)
 * TS 29.537 V19.3.0 Table 6.2.6.4.1-1: “AcceptableMbsServInfo | 0..1 | Contains the MBS Service Information that can be accepted by the PCF. |” (case 09b3aaded138)
 * TS 29.537 V19.3.0 Table 6.2.6.4.1-1: “AcceptableMbsServInfo | 0..1 | Contains the MBS Service Information that can be accepted by the PCF. |” (case 0a052b1b5c27)
 * TS 29.537 V19.3.0 Table 6.2.6.2.4-1: “accMaxMbsBw | BitRate | C | 0..1 | Contains the maximum acceptable bandwidth. (NOTE) |” (case b68cce3e4a47)
 * TS 29.537 V19.3.0 Table 6.2.6.2.4-1: “NOTE: When the acceptable MBS bandwidth is per MBS media component, only the "accMbsServInfo" attribute shall be present. When the acceptable MBS bandwidth applies to all the MBS media components, only the "accMaxMbsBw" attribute shall be present.” (case 9f3666cffd90)
 * The 403 for service information that is not authorized is the MbsExtProblemDetails: the ProblemDetails (status, title and
 * cause) and the AcceptableMbsServInfo, which here is the maximum acceptable bandwidth of the whole session (accMaxMbsBw) as the
 * operator limits the session as a whole, and then no accMbsServInfo. The Create and the modification are answered so.
 */
static void test_f7bc94ec092a_09b3aaded138_0a052b1b5c27_b68cce3e4a47_9f3666cffd90_the_403_is_the_problem_details_with_the_acceptable_bandwidth(void)
{
    cJSON *body;
    char *id;

    pcf_mbs_config()->max_bitrate = 1000000;
    auth_call(OGS_SBI_HTTP_METHOD_POST, NULL, "{" SESSION("000819") "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}");
    check_problem(OGS_SBI_HTTP_STATUS_FORBIDDEN, "MBS_SERVICE_INFO_NOT_AUTHORIZED");
    body = reply_json();
    CHECK(body != NULL && jtext(body, "accMaxMbsBw") != NULL);
    if (body && jtext(body, "accMaxMbsBw")) CHECK_INT(1000000, rate(jtext(body, "accMaxMbsBw")));
    CHECK(body != NULL && jget(body, "accMbsServInfo") == NULL);
    if (body) cJSON_Delete(body);
    config_reset();

    id = wire_context("000819", "");
    if (!id) return;
    pcf_mbs_config()->max_bitrate = 1000000;
    auth_call(OGS_SBI_HTTP_METHOD_PATCH, id, PATCH_BW("3 Mbps"));
    check_problem(OGS_SBI_HTTP_STATUS_FORBIDDEN, "MBS_SERVICE_INFO_NOT_AUTHORIZED");
    body = reply_json();
    CHECK(body != NULL && jtext(body, "accMaxMbsBw") != NULL && jget(body, "accMbsServInfo") == NULL);
    if (body) cJSON_Delete(body);
    config_reset();
    CHECK_INT(1000000, held_rate(TMGI("000819")));
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL);
    ogs_free(id);
}

/* The Update of an MBS Policy Association: what the PCF takes, rejects and answers */

/*
 * TS 29.537 V19.3.0 clause 5.2.2.3.2: “- if the MBS Policy Control Request Trigger "MBS_SESSION_UPDATE" is triggered and no updated MBS Service Information is provided, then the PCF may identify whether there are any updated MBS policies that need to be applied” (case 597556afc838)
 * An Update with no service information is answered with the policies that the MBS Application Session Context of the AF side
 * holds for the session now, as the difference to those of the association; when there is none, the answer has no policies.
 */
static void test_597556afc838_the_update_without_service_information_takes_the_policies_of_the_af_side_context(void)
{
    cJSON *body, *qos;
    char *context, *id;

    context = wire_context("000820", "");
    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000820") "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    id = location_id();
    body = reply_json();
    qos = jget(jget(jget(body, "mbsPolicies"), "mbsQosDecs"), "qos-1");
    CHECK(qos != NULL);
    CHECK_INT(1000000, rate(jtext(qos, "mbrDl")));
    if (body) cJSON_Delete(body);
    if (!context || !id) return;

    auth_call(OGS_SBI_HTTP_METHOD_PATCH, context, PATCH_BW("5 Mbps"));
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    qos = jget(jget(jget(body, "mbsPolicies"), "mbsQosDecs"), "qos-1");
    CHECK(qos != NULL);
    CHECK_INT(5000000, rate(jtext(qos, "mbrDl")));
    if (body) cJSON_Delete(body);

    /* nothing new on the AF side: nothing to apply */
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK(body != NULL && jget(body, "mbsPolicies") == NULL);
    if (body) cJSON_Delete(body);

    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    auth_call(OGS_SBI_HTTP_METHOD_DELETE, context, NULL);
    ogs_free(id);
    ogs_free(context);
}

/*
 * TS 29.537 V19.3.0 clause 5.2.2.3.2: “- if MBS policy authorization is not successful or the required updated MBS policies, if any, are not allowed, the PCF shall reject the request with an appropriate error response as specified below in this clause;” (case 68ed4afdf987)
 * An Update whose service information is not authorized, or whose context is denied, is rejected with the 403 status code and
 * its cause, an Update of an association that does not exist with the 404, and the association keeps the policies that it had.
 */
static void test_68ed4afdf987_the_update_that_is_not_authorized_is_rejected_and_the_policies_stay(void)
{
    cJSON *body;
    char *id = wire_policy("000821");

    if (!id) return;
    pcf_mbs_config()->max_bitrate = 1000000;
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{" SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}");
    check_problem(OGS_SBI_HTTP_STATUS_FORBIDDEN, "MBS_SERVICE_INFO_NOT_AUTHORIZED");
    config_reset();
    pcf_mbs_config()->deny = true;
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{" SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    check_problem(OGS_SBI_HTTP_STATUS_FORBIDDEN, "MBS_POLICY_CONTEXT_DENIED");
    config_reset();

    policy_call(OGS_SBI_HTTP_METHOD_GET, id, NULL, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK_INT(1000000, rate(jtext(jget(jget(jget(body, "mbsPolicies"), "mbsQosDecs"), "qos-1"), "mbrDl")));
    if (body) cJSON_Delete(body);

    policy_call(OGS_SBI_HTTP_METHOD_POST, UNKNOWN_ID, "update", "{" SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    check_problem(OGS_SBI_HTTP_STATUS_NOT_FOUND, "MBS_POLICY_ASSOCIATION_NOT_FOUND");
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 clause 5.2.2.3.2: “- if updated MBS Service Information is provided but is invalid, incorrect or insufficient for the PCF to perform MBS policy authorization, the PCF shall reject the request with an HTTP "400 Bad Request" response message” (case f513f6d7ec65)
 * Updated service information that is invalid (a key of the media components that is not the number of the component),
 * or insufficient (a component with nothing to derive its QoS from) is rejected with the 400 status code and the cause
 * INVALID_MBS_SERVICE_INFO, and the association keeps the policies that it had.
 */
static void test_f513f6d7ec65_the_update_with_invalid_service_information_is_rejected_with_400(void)
{
    cJSON *body;
    char *id = wire_policy("000822");

    if (!id) return;
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{\"mbsServInfo\":{\"mbsMediaComps\":{\"2\":{\"mbsMedCompNum\":1," FLOW
            ",\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\"}}}}}");
    check_problem(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MBS_SERVICE_INFO");
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW "}}}}");
    check_problem(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MBS_SERVICE_INFO");

    policy_call(OGS_SBI_HTTP_METHOD_GET, id, NULL, NULL);
    body = reply_json();
    CHECK_INT(1000000, rate(jtext(jget(jget(jget(body, "mbsPolicies"), "mbsQosDecs"), "qos-1"), "mbrDl")));
    if (body) cJSON_Delete(body);
    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    ogs_free(id);
}

/*
 * TS 29.537 V19.3.0 clause 5.2.2.3.2: “If the PCF determines that the received HTTP POST request needs to be redirected, the PCF shall respond with an HTTP redirect response, as specified in clause 6.10.9 of 3GPP TS 29.500 [4].” (case c7fc10fa16dd)
 * TS 29.537 V19.3.0 clause 5.2.2.4.2: “If the PCF determines that the received HTTP DELETE request needs to be redirected, the PCF shall respond with an HTTP redirect response, as specified in clause 6.10.9 of 3GPP TS 29.500 [4].” (case 3d6a01aa7139)
 * The redirect that the PCF determines is answered as an HTTP redirect: the 307 or the 308 status code, the Location header with
 * the apiRoot of the PCF that serves the session, and the 3gpp-Sbi-Target-Nf-Id header with its instance. This is the answer
 * that the service builds for any of its requests (here for the Create and for the DELETE). The cases in which the PCF
 * determines a redirect are those of the BSF binding and of the alternative PCF that the operator names; the specification
 * does not say more about the determination.
 */
static void test_c7fc10fa16dd_3d6a01aa7139_the_redirect_is_answered_as_an_http_redirect_with_location_and_target(void)
{
    cJSON *existing = cJSON_Parse("{\"pcfFqdn\":\"pcf2.example.org\",\"pcfId\":\"" ALT_ID "\"}");
    pcf_mbs_answer_t answer;

    CHECK(existing != NULL);
    memset(&answer, 0, sizeof(answer));
    answer.status = OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT;
    answer.location = pcf_mbs_binding_api_root("https", existing);
    answer.target_nf_id = pcf_mbs_binding_target_nf_id(existing);
    reply_clear();
    pcf_mbs_send_answer((ogs_sbi_stream_t *)&dummy_stream, NULL, &answer, OpenAPI_service_name_npcf_mbspolicycontrol,
            OGS_SBI_RESOURCE_NAME_MBS_POLICIES, NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT, reply.status);
    CHECK_STR("https://pcf2.example.org", reply.location);
    CHECK_STR("nfinst=" ALT_ID, reply.target);

    memset(&answer, 0, sizeof(answer));
    answer.status = OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT;
    answer.location = ogs_strdup("https://pcf2.example.org/npcf-mbspolicycontrol/v1/mbs-policies/" UNKNOWN_ID);
    answer.target_nf_id = ogs_strdup("nfinst=" ALT_ID);
    reply_clear();
    pcf_mbs_send_answer((ogs_sbi_stream_t *)&dummy_stream, NULL, &answer, OpenAPI_service_name_npcf_mbspolicycontrol,
            OGS_SBI_RESOURCE_NAME_MBS_POLICIES, UNKNOWN_ID);
    CHECK_INT(OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT, reply.status);
    CHECK_STR("https://pcf2.example.org/npcf-mbspolicycontrol/v1/mbs-policies/" UNKNOWN_ID, reply.location);
    CHECK_STR("nfinst=" ALT_ID, reply.target);
    if (existing) cJSON_Delete(existing);
}

/*
 * TS 29.537 V19.3.0 clause 5.2.2.3.2: “- if MBS error reporting is present in the request and contains a set of MBS Policy Decision installation and/or enforcement failure(s), the PCF may take it into account when deriving the required updated MBS policies as specified in clause 5.2.4.1;” (case 7412f4283890)
 * TS 29.537 V19.3.0 Table 6.1.6.2.12-1: “mbsPccRuleIds | array(string) | C | 1..N | Contains the identifier(s) of the affected MBS PCC rule(s). This attribute shall be present if the reported failure is related to the MBS PCC rule(s) installation. (NOTE) |” (case 31dc1fcbd3e1)
 * TS 29.537 V19.3.0 Table 6.1.6.2.12-1: “failureCode | MbsFailureCode | C | 0..1 | Indicates the reason of the failure of the MBS Policy Decision or the MBS PCC rule(s) identified by the "mbsPccRuleIds" attribute. This attribute shall be present when available. (NOTE) |” (case 6f3cefa54659)
 * TS 29.537 V19.3.0 Table 6.1.6.2.12-1: “mbsPccRuleStatus | MbsPccRuleStatus | C | 0..1 | Indicates the status of the MBS PCC rule(s) identified by the "mbsPccRuleIds" attribute. This attribute shall be present only if the "mbsPccRuleIds" attribute is present. |” (case c7b38a131706)
 * TS 29.537 V19.3.0 Table 6.1.6.2.12-1: “NOTE: If the reported failure is due to MBS Policy Decision failure, then the "mbsPccRuleIds" attribute shall not be present and the "failureCode" attribute indicates the appropriate failure cause illustrating the MBS Policy Decision failure that occurred.” (case f28e823a6c65)
 * The PCF takes the error report of an Update into account: the failure code of a report selects the action that the operator
 * configured for it (here to provision the rules again), the rules that the report names (mbsPccRuleIds) are the ones that
 * it acts on, a report of a failure of the decision as a whole (no rule ids) reaches all the rules, a report whose failure
 * code has no action, or that has no failure code, changes nothing, and so does one that names a rule that the policy does not
 * hold. The PCF takes the status of a rule in its stride: the specification leaves what to do with it to the PCF.
 */
static void test_7412f4283890_31dc1fcbd3e1_6f3cefa54659_c7b38a131706_f28e823a6c65_the_error_report_is_acted_on_by_failure_code_and_rule_ids(void)
{
    cJSON *body, *rules;
    char *id;

    pcf_mbs_config()->failure_action[OpenAPI_mbs_failure_code_RESOURCE_ALLOCATION_FAILURE] = PCF_MBS_FAILURE_REINSTALL;
    policy_call(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{" SESSION("000826") "," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "4 Mbps")) "}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, reply.status);
    id = location_id();
    if (!id) return;

    /* the rule that the report names, with its status, is provisioned again, and the other is left alone */
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{\"mbsErrorReport\":{\"mbsReports\":[{\"failureCode\":\"RESOURCE_ALLOCATION_FAILURE\","
            "\"mbsPccRuleIds\":[\"rule-2\"],\"mbsPccRuleStatus\":\"INACTIVE\"}]}}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    rules = jget(jget(body, "mbsPolicies"), "mbsPccRules");
    CHECK(rules != NULL && jget(rules, "rule-2") != NULL && jget(rules, "rule-1") == NULL);
    if (body) cJSON_Delete(body);

    /* a failure of the decision as a whole names no rule and reaches all of them */
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{\"mbsErrorReport\":{\"mbsReports\":[{\"failureCode\":\"RESOURCE_ALLOCATION_FAILURE\"}]}}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    rules = jget(jget(body, "mbsPolicies"), "mbsPccRules");
    CHECK(rules != NULL && jget(rules, "rule-1") != NULL && jget(rules, "rule-2") != NULL);
    if (body) cJSON_Delete(body);

    /* a failure code with no action, a report with no failure code, and a rule that is not held: nothing changes */
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{\"mbsErrorReport\":{\"mbsReports\":[{\"failureCode\":\"NF_MALFUNCTION\","
            "\"mbsPccRuleIds\":[\"rule-2\"]}]}}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK(body != NULL && jget(body, "mbsPolicies") == NULL);
    if (body) cJSON_Delete(body);
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{\"mbsErrorReport\":{\"mbsReports\":[{\"mbsPccRuleIds\":[\"rule-2\"],"
            "\"mbsPccRuleStatus\":\"INACTIVE\"}]}}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK(body != NULL && jget(body, "mbsPolicies") == NULL);
    if (body) cJSON_Delete(body);
    policy_call(OGS_SBI_HTTP_METHOD_POST, id, "update", "{\"mbsErrorReport\":{\"mbsReports\":[{\"failureCode\":\"RESOURCE_ALLOCATION_FAILURE\","
            "\"mbsPccRuleIds\":[\"rule-9\"]}]}}");
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reply.status);
    body = reply_json();
    CHECK(body != NULL && jget(body, "mbsPolicies") == NULL);
    if (body) cJSON_Delete(body);

    policy_call(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    ogs_free(id);
    config_reset();
}

int main(void)
{
    char dir[] = "/tmp/pcf-mbs-rows-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "pcf-mbs-rows", "-c", path, NULL };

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
    ogs_log_install_domain(&__pcf_log_domain, "pcf", OGS_LOG_FATAL);
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);
    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);

    test_572a45b68aa2_not_authorized_service_information_is_rejected_without_a_policy();
    test_998b8f693769_the_pcf_sets_the_precedence_of_every_rule();
    test_9d1c34276144_the_redirect_has_the_location_of_the_resource_at_the_alternative_pcf();
    test_4c8cba647643_a_get_of_an_unknown_policy_is_redirected_permanently();
    test_d9ea4ad702cd_a_get_of_an_unknown_policy_is_redirected_temporarily();
    test_ee4761073b59_b118c386d477_fd5a58374e7b_the_charging_decision_is_a_map_by_the_charging_id();
    test_827398ac649a_c5d73c54dfb6_the_charging_data_carries_the_rating_group_of_the_operator();
    test_5507b9c8dd6a_9773b3d64fbd_the_charging_data_carries_the_metering_method_of_the_operator();
    test_8ab4daaaf76c_9eec63620190_every_rule_refers_to_the_charging_data_instance_of_the_decision();
    test_b260fe7c891d_the_rule_has_the_charging_references_only_with_the_feature();
    test_bbe5162ff881_the_5mbs2_feature_is_offered_when_charging_is_configured();
    test_a21f03841e6d_the_charging_data_of_an_update_answer_is_consistent_with_its_rules();
    test_d3972c70f107_the_resources_and_methods_of_the_overview_are_handled();

    test_002302b75472_the_created_association_provides_the_policy_information();
    test_90ab1c0f8e88_the_policy_information_has_the_members_of_the_openapi_types();
    test_16f275876d59_the_policy_information_has_one_pcc_rule_for_each_media_component();
    test_55681ee9dfe9_the_policy_information_has_the_session_ambr_of_the_entire_session();
    test_e45704a88e97_the_updated_policy_information_is_provided_to_the_consumer();
    test_25f47111cf46_the_pcf_that_does_not_handle_the_session_checks_the_bsf();
    test_046979b75c65_the_create_without_service_information_takes_the_policy_determined_before();
    test_5d47bc7e9103_the_udr_data_bound_the_authorization_of_the_application_session_context();
    test_337a6e8b39e7_df747dc03d1f_the_changed_policy_has_the_indication_that_the_pcf_has_to_be_contacted();
    test_1297ac909598_the_binding_uses_the_session_id_with_the_area_session_policy_id();
    test_883d9c5a1496_the_binding_is_by_the_mbs_session_id();
    test_fecf4686ea8b_the_request_without_service_information_is_associated_with_the_af_session();
    test_3810fcc15571_the_service_information_of_the_mb_smf_is_not_bound_to_the_af_session();
    test_370bb934b23f_the_service_information_of_the_af_is_authorized_when_it_is_received();
    test_6780d97f75a3_the_authorization_considers_the_restrictions_the_information_and_the_policies();
    test_9873377f9bf1_the_pcf_supplies_the_rules_to_install_modify_and_remove();
    test_9a3c9e6512b8_the_service_areas_of_a_location_dependent_session_get_the_same_policy_information();
    test_a4d2aa4e83f3_the_pcf_stores_the_authorized_qos_of_each_service_data_flow();
    test_b34e57cbdc00_the_guaranteed_rate_is_within_the_limit_of_the_network();
    test_e4bb244170a3_the_averaging_window_is_derived_from_the_qos_requirement();
    test_25bcf5e13341_the_5qi_of_a_component_with_codec_information_is_that_of_its_media_type();
    test_b646aa934013_the_maximum_rate_of_a_component_with_codec_information_is_the_requested_one();
    test_b9fb809ada23_the_guaranteed_rate_of_a_component_with_codec_information_is_the_requested_one();
    test_df52f9742809_the_5qi_keeps_the_originally_assigned_value_when_a_flow_is_removed();
    test_4cf0e1dbf1e7_the_5qi_of_an_added_flow_takes_the_existing_flows_into_account();
    test_f4ec926f1f0d_2b5d81416550_the_rule_has_the_qos_of_its_service_data_flows();
    test_27b9fd05e9db_e9a9b5eb8260_the_maximum_bitrate_is_the_mbr_dl_of_the_qos_decision();
    test_587340f0c086_the_create_with_service_information_is_authorized_within_the_udr_data();
    test_7376cb61dc73_9d9499dccbe5_the_create_with_an_error_is_answered_with_the_problem_details();
    test_a4327059b63a_the_create_that_is_not_authorized_or_not_allowed_is_rejected();
    test_2bffa7ecdf31_the_update_that_is_denied_or_of_an_unknown_association_is_rejected();
    test_3712e5f79e8f_the_update_with_a_flow_description_that_cannot_be_handled_is_rejected();
    test_122fe38c3670_the_authorized_modification_gives_the_updated_policies();
    test_12517e03058e_the_modification_that_is_not_authorized_is_rejected();
    test_16644bed0caf_the_modification_with_an_error_is_answered_with_the_problem_details();
    test_326a888e0d77_the_deletion_with_an_error_is_answered_with_the_problem_details();
    test_c44dce5802f4_the_registration_at_the_bsf_is_the_pcf_mbs_binding();

    test_941b53207a03_096959089a7a_6c51ccb4d713_the_averaging_window_is_in_the_qos_decision();
    test_acb8aee26fc9_1b71e20a1d04_the_max_data_burst_volume_is_in_the_qos_decision();
    test_dcda2e1d4bad_9dc0bc98be4a_the_priority_level_is_in_the_qos_decision();
    test_de88d12ad7b0_ad4a74bf0893_the_guaranteed_bitrate_is_in_the_qos_decision_of_a_gbr_5qi();
    test_b1105485617c_b6f98c17029c_the_precedence_is_the_number_of_the_media_component();
    test_b5d8537d2991_f1fd7920f58c_869bfb67e526_the_rule_id_is_unique_and_is_the_map_key();
    test_987c320e6a85_1a56bde1a9e7_the_qos_decision_id_is_unique_and_is_the_map_key();
    test_d7dba46d3727_c41d5548681f_the_5qi_of_the_qos_decision_is_derived_for_its_component();
    test_d91b07c49b8f_35d229160b4f_the_flow_template_of_the_rule_is_that_of_its_component();
    test_b5f43b125e72_the_rule_refers_to_its_qos_decision();
    test_c042cf412447_the_qos_decision_has_the_arp();
    test_d31d9090c11e_the_authorized_session_ambr_is_sent_again_only_when_it_changed();
    test_ea9f28054a95_the_charging_data_is_not_removed_once_it_is_provisioned();
    test_d820e1722b4a_the_update_provisions_what_is_new_or_changed_and_removes_with_null();
    test_04feb13b99da_20d15c893e5c_9f4ba59490f4_the_requests_need_no_query_parameter();
    test_0bf94a61f9ff_ae0fb77ef096_the_201_has_the_location_of_the_new_policy();
    test_1f7ce1929fdc_98459236ee60_4d661251d302_b2af6039e028_98159be45a89_7d95f4a29b45_c68f2008e264_the_201_body_is_the_mbs_policy_data();
    test_4f7926d630bc_a1f711be688a_the_post_without_its_body_is_refused_with_error_input_parameters();
    test_bbcbf6ead5d9_ba4c37b6f6b7_0680aa5b3690_the_errors_of_a_post_are_problem_details();
    test_d6e5eb6acdd7_the_403_carries_the_acceptable_service_information();
    test_e4803224de41_82f0ef2c284f_9aec2662b3ca_71eccff5801b_the_delete_answers_204_without_body_or_404_with_problem_details();
    test_4d3f73546a28_ca888bdd5a50_7f6e3d1e7e6a_the_get_answers_the_policy_data_or_a_problem_or_a_redirect();
    test_df09011644b3_e569ad9bcc59_9d6a97e8728b_a9857bd94132_the_update_answers_200_with_the_policy_data_delta();
    test_7fadbae3253b_2196cc41f061_fe1c496166d7_the_update_operation_is_served_at_the_update_path_of_the_individual_policy();
    test_ae5ac0a44d2e_a31bdaca6bdc_f627f2180f9c_22e80fea95c9_b79906fceb4b_the_collection_of_policies_is_served_at_mbs_policies();
    test_8f1ed62fa0bf_25f7dfdd7b46_126830fbba4e_b2023df9d51f_d503ff71263d_489e6ecf9900_7700e7c27226_9d317e24b2e8_the_individual_policy_is_served_at_its_id();
    test_0eb130b21f5a_0f5d938a2071_2b43174da517_f42b7271ade5_the_requests_need_no_query_parameter();
    test_330498aada5c_c712129f6715_504409a18910_ba46811336bc_the_operations_take_and_answer_their_data_structures();
    test_b012c190d960_4a90e6e7121e_the_collection_of_contexts_is_served_at_contexts();
    test_f2c0d57fda4a_6f299dac9fba_the_individual_context_is_served_at_its_id();
    test_60a233256ddb_the_context_is_that_of_the_session_of_its_mbs_session_id();
    test_1a927ecbbf84_the_contact_pcf_indication_is_in_the_answer_to_an_update_only();
    test_a31c2332c26b_a5221eb0fa19_the_request_for_a_location_dependent_session_gets_an_area_session_policy_id();
    test_7234fbdea372_the_area_session_policy_id_of_an_association_names_its_session();
    test_3b463aa7604c_the_control_features_are_negotiated_from_the_list_of_the_consumer();
    test_7d20d0c05958_the_authorization_feature_is_area_sess_policy_only();
    test_66eda20a4696_fc03c237b84b_the_create_that_fails_is_rejected_with_a_problem_and_creates_no_context();
    test_5c6cae52479a_the_delete_that_fails_is_answered_with_the_problem_details();
    test_f7bc94ec092a_09b3aaded138_0a052b1b5c27_b68cce3e4a47_9f3666cffd90_the_403_is_the_problem_details_with_the_acceptable_bandwidth();
    test_597556afc838_the_update_without_service_information_takes_the_policies_of_the_af_side_context();
    test_68ed4afdf987_the_update_that_is_not_authorized_is_rejected_and_the_policies_stay();
    test_f513f6d7ec65_the_update_with_invalid_service_information_is_rejected_with_400();
    test_c7fc10fa16dd_3d6a01aa7139_the_redirect_is_answered_as_an_http_redirect_with_location_and_target();
    test_7412f4283890_31dc1fcbd3e1_6f3cefa54659_c7b38a131706_f28e823a6c65_the_error_report_is_acted_on_by_failure_code_and_rule_ids();

    reply_clear();
    ogs_sbi_message_final();
    pcf_mbs_policy_final();
    printf("pcf-mbs-rows: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
