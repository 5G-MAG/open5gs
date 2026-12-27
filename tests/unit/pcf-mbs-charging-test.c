/*
 * Unit tests of the MBS Charging Data that the PCF provisions with the 5MBS2 feature of Npcf_MBSPolicyControl
 * (src/pcf/mbs-policy.c). They need no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test pcf-mbs-charging`. A test carries the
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

#define SSM "{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}"
#define TMGI "{\"tmgi\":{\"mbsServiceId\":\"000002\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}"
#define FLOW "\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 232.1.1.1 5004\"]"
#define AUDIO_COMP(num, bw) \
    "\"" #num "\":{\"mbsMedCompNum\":" #num "," FLOW ",\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\",\"maxReqMbsBwDl\":\"" bw "\"}}"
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
    if (!data) {
        fprintf(stderr, "test JSON is not an MbsPolicyCtxtData: %s\n", json);
        exit(2);
    }
    return data;
}


static OpenAPI_mbs_pcc_rule_t *first_rule(const OpenAPI_mbs_policy_decision_t *decision)
{
    OpenAPI_lnode_t *node;

    if (!decision || !decision->mbs_pcc_rules) return NULL;
    /* a rule that an update removes is in the list with no value */
    OpenAPI_list_for_each(decision->mbs_pcc_rules, node)
        if (((OpenAPI_map_t *)node->data)->value) return ((OpenAPI_map_t *)node->data)->value;
    return NULL;
}

/* a policy association is created and answers with the features of the answer */
static char *create(const char *json, pcf_mbs_answer_t *answer)
{
    OpenAPI_mbs_policy_ctxt_data_t *request = policy_ctxt(json);
    char *id;

    memset(answer, 0, sizeof(*answer));
    pcf_mbs_policy_create(request, answer);
    OpenAPI_mbs_policy_ctxt_data_free(request);
    id = answer->policy ? ogs_strdup(answer->policy->id) : NULL;
    return id;
}

static void remove_policy(char *id)
{
    pcf_mbs_answer_t answer;

    if (!id) return;
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_policy_delete(id, &answer);
    pcf_mbs_answer_clear(&answer);
    ogs_free(id);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.3.2.6: “If the "5MBS2" feature is supported, the PCF may provision the MBS Charging Data to support MBS Charging. In order to do so, the PCF shall:” (case b471a9b3287b)
 * TS 29.537 V19.4.0 clause 5.2.3.2.6: “- include the MBS Charging Decision within "mbsChargingData" attribute containing the MBS Charging Data instance(s) within the MbsPolicyDecision data structure; and” (case bdc86dd69258)
 * TS 29.537 V19.4.0 clause 5.2.3.2.6: “- in order to provision the applicable MBS Charging Data for an MBS PCC Rule, include the "refMbsChgData" attribute within the MbsPccRule data structure to indicate the MBS Charging Data instance(s) to be applied for the MBS PCC Rule.” (case 1367b408b2a4)
 * TS 29.537 V19.4.0 Table 6.1.6.2.13-1: “mbsChgId | string | M | 1 | Contains the unique identifier of the MBS Charging Data within the related MBS Session. |” (case e50c3ab93ad0)
 * TS 29.537 V19.4.0 Table 6.1.6.2.13-1: “mbsRatingGrp | RatingGroup | C | 0..1 | Contains the identifier of the applicable rating group. This attribute shall be present when the MbsChargingData policy decision is initially provisioned. |” (case b46bd9937ecd)
 */
static void test_charging_data_provisioned_b471a9b3287b(void)
{
    pcf_mbs_config_t *config = pcf_mbs_config();
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_pcc_rule_t *rule;
    OpenAPI_map_t *kv;
    char *id;

    config->charging = true;
    config->charging_rating_group = 5000;
    config->charging_metering = OpenAPI_metering_method_VOLUME;

    /* the consumer offers 5MBS2 and the PCF has the data: the feature is negotiated and the data is provisioned */
    id = create("{\"mbsSessionId\":" SSM ",\"suppFeat\":\"3\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," AUDIO_COMP(2, "2 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(answer.data != NULL);
    if (answer.data) {
        CHECK(answer.data->supp_feat != NULL);
        if (answer.data->supp_feat) CHECK_STR("3", answer.data->supp_feat);
        CHECK(answer.data->mbs_policies != NULL);
        if (answer.data->mbs_policies) {
            CHECK(answer.data->mbs_policies->mbs_charging_data != NULL);
            if (answer.data->mbs_policies->mbs_charging_data) {
                CHECK_INT(1, answer.data->mbs_policies->mbs_charging_data->count);
                kv = answer.data->mbs_policies->mbs_charging_data->first->data;
                CHECK_STR("chg-1", kv->key);
                if (kv->value) {
                    OpenAPI_mbs_charging_data_t *chg = kv->value;

                    CHECK_STR("chg-1", chg->mbs_chg_id);
                    CHECK(chg->is_mbs_rating_grp);
                    CHECK_INT(5000, chg->mbs_rating_grp);
                    CHECK_INT(OpenAPI_metering_method_VOLUME, chg->metering_method);
                }
            }
            /* every rule refers to it */
            {
                OpenAPI_lnode_t *node;
                int rules = 0;

                OpenAPI_list_for_each(answer.data->mbs_policies->mbs_pcc_rules, node) {
                    rule = ((OpenAPI_map_t *)node->data)->value;
                    rules++;
                    CHECK(rule->ref_mbs_chg_data != NULL);
                    if (rule->ref_mbs_chg_data && rule->ref_mbs_chg_data->count)
                        CHECK_STR("chg-1", rule->ref_mbs_chg_data->first->data);
                }
                CHECK_INT(2, rules);
            }
        }
    }
    pcf_mbs_answer_clear(&answer);

    /* the wire form carries both attributes */
    {
        pcf_mbs_answer_t got;
        cJSON *json;
        char *text;

        memset(&got, 0, sizeof(got));
        if (id) pcf_mbs_policy_get(id, &got);
        CHECK(got.data != NULL);
        json = got.data ? OpenAPI_mbs_policy_data_convertToJSON(got.data) : NULL;
        text = json ? cJSON_PrintUnformatted(json) : NULL;
        CHECK(text && strstr(text, "\"mbsChargingData\":{\"chg-1\":{\"mbsChgId\":\"chg-1\",\"mbsRatingGrp\":5000,\"meteringMethod\":\"VOLUME\"}}"));
        CHECK(text && strstr(text, "\"refMbsChgData\":[\"chg-1\"]"));
        if (text) cJSON_free(text);
        if (json) cJSON_Delete(json);
        pcf_mbs_answer_clear(&got);
    }

    /* a rule that an update provisions again carries the reference, and the data comes with it */
    if (id) {
        cJSON *item = json_or_die("{" SERV_INFO(AUDIO_COMP(1, "3 Mbps")) "}");
        OpenAPI_mbs_policy_ctxt_data_update_t *update = OpenAPI_mbs_policy_ctxt_data_update_parseFromJSON(item);
        pcf_mbs_answer_t changed;

        cJSON_Delete(item);
        CHECK(update != NULL);
        if (update) {
            memset(&changed, 0, sizeof(changed));
            pcf_mbs_policy_update(id, update, &changed);
            CHECK_INT(OGS_SBI_HTTP_STATUS_OK, changed.status);
            if (changed.data && changed.data->mbs_policies) {
                rule = first_rule(changed.data->mbs_policies);
                CHECK(rule && rule->ref_mbs_chg_data && rule->ref_mbs_chg_data->count == 1);
                CHECK(changed.data->mbs_policies->mbs_charging_data != NULL);
            } else {
                CHECK(0);
            }
            pcf_mbs_answer_clear(&changed);
            OpenAPI_mbs_policy_ctxt_data_update_free(update);
        }
    }
    remove_policy(id);

    /* the consumer does not offer 5MBS2: no charging data, and the feature is not in the answer */
    id = create("{\"mbsSessionId\":" SSM ",\"suppFeat\":\"1\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    if (answer.data && answer.data->mbs_policies) {
        CHECK(answer.data->mbs_policies->mbs_charging_data == NULL);
        rule = first_rule(answer.data->mbs_policies);
        CHECK(rule && rule->ref_mbs_chg_data == NULL);
        CHECK(answer.data->supp_feat != NULL && !strcmp(answer.data->supp_feat, "1"));
    }
    pcf_mbs_answer_clear(&answer);
    remove_policy(id);

    /* the operator set no charging: 5MBS2 is not negotiated even when it is offered */
    config->charging = false;
    id = create("{\"mbsSessionId\":" SSM ",\"suppFeat\":\"3\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    if (answer.data && answer.data->mbs_policies) {
        CHECK(answer.data->mbs_policies->mbs_charging_data == NULL);
        CHECK(answer.data->supp_feat != NULL && !strcmp(answer.data->supp_feat, "1"));
    }
    pcf_mbs_answer_clear(&answer);
    remove_policy(id);
    config->charging_rating_group = 0;
    config->charging_metering = 0;
}

/* A rating group is a Uint32: the PCF gives the upper half of its values as they are.
 * TS 29.571 V19.8.0 clause 5.8.2: “Identifier of a Rating Group” */
static void test_rating_group_above_2147483647(void)
{
    pcf_mbs_config_t *config = pcf_mbs_config();
    pcf_mbs_answer_t answer;
    char *id;

    config->charging = true;
    config->charging_rating_group = 4294967295L;
    config->charging_metering = OpenAPI_metering_method_VOLUME;
    id = create("{\"mbsSessionId\":" SSM ",\"suppFeat\":\"3\"," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(answer.data && answer.data->mbs_policies && answer.data->mbs_policies->mbs_charging_data &&
            answer.data->mbs_policies->mbs_charging_data->count == 1);
    if (answer.data && answer.data->mbs_policies && answer.data->mbs_policies->mbs_charging_data &&
            answer.data->mbs_policies->mbs_charging_data->count == 1) {
        OpenAPI_map_t *kv = answer.data->mbs_policies->mbs_charging_data->first->data;
        OpenAPI_mbs_charging_data_t *chg = kv->value;

        CHECK(chg && chg->is_mbs_rating_grp && chg->mbs_rating_grp == 4294967295L);
    }
    pcf_mbs_answer_clear(&answer);
    remove_policy(id);
    config->charging_rating_group = 0;
    config->charging_metering = 0;
    config->charging = false;
}

int main(void)
{
    char dir[] = "/tmp/pcf-mbs-charging-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "pcf-mbs-charging", "-c", path, NULL };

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

    test_charging_data_provisioned_b471a9b3287b();
    test_rating_group_above_2147483647();

    ogs_sbi_message_final();
    pcf_mbs_policy_final();
    printf("pcf-mbs-charging: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
