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
static void test_ee4761073b59_the_charging_decision_is_a_map_by_the_charging_id(void)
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
static void test_827398ac649a_the_charging_data_carries_the_rating_group_of_the_operator(void)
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
static void test_5507b9c8dd6a_the_charging_data_carries_the_metering_method_of_the_operator(void)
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
static void test_8ab4daaaf76c_every_rule_refers_to_the_charging_data_instance_of_the_decision(void)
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
    char *cause;
} reply_t;
static reply_t reply;
static int dummy_stream;

static void reply_clear(void)
{
    if (reply.content) ogs_free(reply.content);
    if (reply.location) ogs_free(reply.location);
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
static void test_f4ec926f1f0d_the_rule_has_the_qos_of_its_service_data_flows(void)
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
 * The maximum bitrate (DL) of the rule is the mbrDl of its MBS QoS decision: the rate that the component asks for, and the
 * operator's default rate for a component that asks for none.
 */
static void test_27b9fd05e9db_the_maximum_bitrate_is_the_mbr_dl_of_the_qos_decision(void)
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
static void test_7376cb61dc73_the_create_with_an_error_is_answered_with_the_problem_details(void)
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
    test_ee4761073b59_the_charging_decision_is_a_map_by_the_charging_id();
    test_827398ac649a_the_charging_data_carries_the_rating_group_of_the_operator();
    test_5507b9c8dd6a_the_charging_data_carries_the_metering_method_of_the_operator();
    test_8ab4daaaf76c_every_rule_refers_to_the_charging_data_instance_of_the_decision();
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
    test_f4ec926f1f0d_the_rule_has_the_qos_of_its_service_data_flows();
    test_27b9fd05e9db_the_maximum_bitrate_is_the_mbr_dl_of_the_qos_decision();
    test_587340f0c086_the_create_with_service_information_is_authorized_within_the_udr_data();
    test_7376cb61dc73_the_create_with_an_error_is_answered_with_the_problem_details();
    test_a4327059b63a_the_create_that_is_not_authorized_or_not_allowed_is_rejected();
    test_2bffa7ecdf31_the_update_that_is_denied_or_of_an_unknown_association_is_rejected();
    test_3712e5f79e8f_the_update_with_a_flow_description_that_cannot_be_handled_is_rejected();
    test_122fe38c3670_the_authorized_modification_gives_the_updated_policies();
    test_12517e03058e_the_modification_that_is_not_authorized_is_rejected();
    test_16644bed0caf_the_modification_with_an_error_is_answered_with_the_problem_details();
    test_326a888e0d77_the_deletion_with_an_error_is_answered_with_the_problem_details();
    test_c44dce5802f4_the_registration_at_the_bsf_is_the_pcf_mbs_binding();

    reply_clear();
    ogs_sbi_message_final();
    pcf_mbs_policy_final();
    printf("pcf-mbs-rows: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
