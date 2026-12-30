/*
 * Unit tests of the MBS Policy Control Request Triggers that the PCF provisions to the MB-SMF with the "mbsPcrts" attribute of the
 * MbsPolicyDecision (src/pcf/mbs-policy.c, pcf.mbsPolicy.triggers). They need no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test pcf-mbs-triggers`. A test carries the
 * board case ids of the sentences it checks in its name or its comment.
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

#define TMGI "{\"tmgi\":{\"mbsServiceId\":\"000003\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}"
#define FLOW "\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 224.0.0.1 5004\"]"
#define AUDIO_COMP(num, bw) \
    "\"" #num "\":{\"mbsMedCompNum\":" #num "," FLOW ",\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\",\"maxReqMbsBwDl\":\"" bw "\"}}"
#define SERV_INFO(comps) "\"mbsServInfo\":{\"mbsMediaComps\":{" comps "}}"

#define PCRT_SESSION_UPDATE (1u << OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE)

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
    if (!data) exit(2);
    return data;
}

static OpenAPI_mbs_policy_ctxt_data_update_t *update_req(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_policy_ctxt_data_update_t *data = OpenAPI_mbs_policy_ctxt_data_update_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) exit(2);
    return data;
}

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

static void update(const char *id, const char *json, pcf_mbs_answer_t *answer)
{
    OpenAPI_mbs_policy_ctxt_data_update_t *request = update_req(json);

    memset(answer, 0, sizeof(*answer));
    pcf_mbs_policy_update(id, request, answer);
    OpenAPI_mbs_policy_ctxt_data_update_free(request);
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

/* The "mbsPolicies" of an answer in its wire form */
static char *policies_text(const pcf_mbs_answer_t *answer)
{
    cJSON *json;
    char *text;

    if (!answer->data || !answer->data->mbs_policies) return NULL;
    json = OpenAPI_mbs_policy_decision_convertToJSON(answer->data->mbs_policies);
    text = json ? cJSON_PrintUnformatted(json) : NULL;
    if (json) cJSON_Delete(json);
    return text;
}

static bool pcrts_has(const pcf_mbs_answer_t *answer, OpenAPI_mbs_pcrt_e trigger)
{
    OpenAPI_lnode_t *node;

    if (!answer->data || !answer->data->mbs_policies || !answer->data->mbs_policies->mbs_pcrts) return false;
    OpenAPI_list_for_each(answer->data->mbs_policies->mbs_pcrts, node)
        if ((OpenAPI_mbs_pcrt_e)(intptr_t)node->data == trigger) return true;
    return false;
}

static bool no_pcrts(const pcf_mbs_answer_t *answer)
{
    return !answer->data || !answer->data->mbs_policies ||
        (!answer->data->mbs_policies->mbs_pcrts && !answer->data->mbs_policies->is_mbs_pcrts_null);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.3.2.5: “The PCF may provision one or more MBS Policy Control Request Triggers(s) to the NF service consumer (MB-SMF). In order to do so, the PCF shall include the "mbsPcrts" attribute containing one or more MBS Policy Control Request Triggers(s) within the MbsPolicyDecision data structure.” (cases f4c11585093f, 939ed49bdd38)
 * TS 29.537 V19.3.0 Table 6.1.6.2.3-1: “mbsPcrts | array(MbsPcrt) | O | 1..N | The MBS Policy Control Request Triggers(s) that the PCF requests to subscribe to. |” (case 40f92f7c71fb)
 * The PCF subscribes the triggers of the operator in the mbsPcrts attribute of the decision (one or more of them), and the answer
 * that has none when the operator set none.
 */
static void test_40f92f7c71fb_triggers_provisioned_in_the_decision_f4c11585093f(void)
{
    pcf_mbs_config_t *config = pcf_mbs_config();
    pcf_mbs_answer_t answer;
    char *id, *text;

    /* the operator subscribes the trigger: the decision of the Create carries it */
    config->pcrts = PCRT_SESSION_UPDATE;
    id = create("{\"mbsSessionId\":" TMGI "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(pcrts_has(&answer, OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE));
    CHECK(answer.data && answer.data->mbs_policies && answer.data->mbs_policies->mbs_pcrts &&
            answer.data->mbs_policies->mbs_pcrts->count == 1);
    text = policies_text(&answer);
    CHECK(text && strstr(text, "\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]"));
    if (text) cJSON_free(text);
    pcf_mbs_answer_clear(&answer);

    /* a Retrieve of the resource shows what the consumer was given */
    {
        pcf_mbs_answer_t got;

        memset(&got, 0, sizeof(got));
        if (id) pcf_mbs_policy_get(id, &got);
        CHECK(pcrts_has(&got, OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE));
        pcf_mbs_answer_clear(&got);
    }
    remove_policy(id);

    /* a Create that has no service information has nothing else to provision, and still carries the trigger */
    id = create("{\"mbsSessionId\":" TMGI "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(pcrts_has(&answer, OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE));
    CHECK(answer.data && answer.data->mbs_policies && !answer.data->mbs_policies->mbs_pcc_rules);
    pcf_mbs_answer_clear(&answer);
    remove_policy(id);

    /* with no trigger configured the PCF provisions none */
    config->pcrts = 0;
    id = create("{\"mbsSessionId\":" TMGI "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(no_pcrts(&answer));
    pcf_mbs_answer_clear(&answer);
    remove_policy(id);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.3.2.5: “MBS Policy Control Request Triggers(s) may also be pre-configured at the NF service consumer as specified in clause 5.2.3.1.5. In such case, the PCF is implicitly subscribed and does not need to explicitly subscribe to these MBS Policy Control Request Triggers(s) towards the NF service consumer (MB-SMF). A combination of pre-configured MBS Policy Control Request Triggers(s) and explicitly subscribed MBS Policy Control Request Triggers(s) may be present for an MBS Policy Association.” (case 3e802a64af25)
 */
static void test_triggers_combine_with_preconfigured_ones_3e802a64af25(void)
{
    pcf_mbs_config_t *config = pcf_mbs_config();
    pcf_mbs_answer_t answer, changed;
    char *id;

    /* the PCF does not subscribe what is implicit: the default is no explicit subscription at all */
    pcf_mbs_config_default(config);
    CHECK_INT(0, config->pcrts);
    id = create("{\"mbsSessionId\":" TMGI "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    CHECK(no_pcrts(&answer));
    pcf_mbs_answer_clear(&answer);

    /* an explicit subscription is added later: the answer of the Update has it next to the policies it updates */
    config->pcrts = PCRT_SESSION_UPDATE;
    update(id, "{" SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}", &changed);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, changed.status);
    CHECK(pcrts_has(&changed, OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE));
    CHECK(changed.data && changed.data->mbs_policies && changed.data->mbs_policies->mbs_pcc_rules);
    pcf_mbs_answer_clear(&changed);

    /* the set the consumer holds is not sent again while it is the same */
    update(id, "{" SERV_INFO(AUDIO_COMP(1, "3 Mbps")) "}", &changed);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, changed.status);
    CHECK(no_pcrts(&changed));
    pcf_mbs_answer_clear(&changed);
    update(id, "{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}", &changed);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, changed.status);
    CHECK(no_pcrts(&changed));
    pcf_mbs_answer_clear(&changed);

    remove_policy(id);
    config->pcrts = 0;
}

/*
 * TS 29.537 V19.4.0 clause 5.2.3.2.5: “- In order to update a previously subscribed set of MBS Policy Control Request Triggers(s), the PCF shall provide the complete list of the subscribed MBS Policy Control Request Triggers(s) within the "mbsPcrts" attribute of the MbsPolicyDecision data structure.” (case bc05838ce4d6)
 * TS 29.537 V19.4.0 clause 5.2.3.2.5: “- In order to remove all the previously subscribed MBS Policy Control Request Triggers(s), the PCF shall provide the "mbsPcrts" attribute set to the value "NULL" within the MbsPolicyDecision data structure. Upon reception of a "NULL" value within the "mbsPcrts" attribute, the NF service consumer (MB-SMF) shall only trigger the MBS Policy Association Update procedure for the pre-configured MBS Policy Control Request Triggers(s), i.e. the ones implicitly subscribed by the PCF.” (case fda5448da06f)
 */
static void test_triggers_updated_and_removed_bc05838ce4d6(void)
{
    pcf_mbs_config_t *config = pcf_mbs_config();
    pcf_mbs_answer_t answer, changed;
    char *id, *text;

    config->pcrts = PCRT_SESSION_UPDATE;
    id = create("{\"mbsSessionId\":" TMGI "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}", &answer);
    CHECK(pcrts_has(&answer, OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE));
    pcf_mbs_answer_clear(&answer);

    /* all of them are removed: the attribute is null, and only that changes */
    config->pcrts = 0;
    update(id, "{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}", &changed);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, changed.status);
    CHECK(changed.data && changed.data->mbs_policies);
    CHECK(changed.data && changed.data->mbs_policies && changed.data->mbs_policies->is_mbs_pcrts_null);
    CHECK(changed.data && changed.data->mbs_policies && !changed.data->mbs_policies->mbs_pcrts);
    text = policies_text(&changed);
    CHECK(text && strstr(text, "\"mbsPcrts\":null"));
    if (text) cJSON_free(text);
    pcf_mbs_answer_clear(&changed);

    /* it is not sent again, and the resource now shows none */
    update(id, "{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}", &changed);
    CHECK(no_pcrts(&changed));
    pcf_mbs_answer_clear(&changed);
    {
        pcf_mbs_answer_t got;

        memset(&got, 0, sizeof(got));
        pcf_mbs_policy_get(id, &got);
        CHECK(no_pcrts(&got));
        pcf_mbs_answer_clear(&got);
    }

    /* the set is subscribed again: the update gives the complete list */
    config->pcrts = PCRT_SESSION_UPDATE;
    update(id, "{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}", &changed);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, changed.status);
    CHECK(pcrts_has(&changed, OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE));
    CHECK(changed.data && changed.data->mbs_policies && changed.data->mbs_policies->mbs_pcrts &&
            changed.data->mbs_policies->mbs_pcrts->count == 1);
    CHECK(changed.data && changed.data->mbs_policies && !changed.data->mbs_policies->is_mbs_pcrts_null);
    text = policies_text(&changed);
    CHECK(text && strstr(text, "\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]"));
    if (text) cJSON_free(text);
    pcf_mbs_answer_clear(&changed);

    remove_policy(id);
    config->pcrts = 0;
}

/* pcf.mbsPolicy.triggers is a list of MbsPcrt values; one that is not a value of the enumeration stops the configuration load */
static int parse_triggers(const char *value)
{
    yaml_parser_t parser;
    yaml_document_t document;
    ogs_yaml_iter_t root, pcf;
    char text[256];
    int rv = OGS_ERROR;

    snprintf(text, sizeof(text), "pcf:\n  mbsPolicy:\n    triggers: %s\n", value);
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

static void test_triggers_configuration(void)
{
    pcf_mbs_config_t *config = pcf_mbs_config();

    pcf_mbs_config_default(config);
    CHECK_INT(OGS_OK, parse_triggers("MBS_SESSION_UPDATE"));
    CHECK_INT(PCRT_SESSION_UPDATE, config->pcrts);
    CHECK_INT(OGS_OK, parse_triggers("\"MBS_SESSION_UPDATE, MBS_SESSION_UPDATE\""));
    CHECK_INT(PCRT_SESSION_UPDATE, config->pcrts);
    CHECK_INT(OGS_OK, parse_triggers("\"\""));
    CHECK_INT(0, config->pcrts);
    CHECK_INT(OGS_ERROR, parse_triggers("MBS_SESSION_CHANGE"));
    CHECK_INT(OGS_ERROR, parse_triggers("NULL"));
    pcf_mbs_config_default(config);
}

int main(void)
{
    char dir[] = "/tmp/pcf-mbs-triggers-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "pcf-mbs-triggers", "-c", path, NULL };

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

    test_40f92f7c71fb_triggers_provisioned_in_the_decision_f4c11585093f();
    test_triggers_combine_with_preconfigured_ones_3e802a64af25();
    test_triggers_updated_and_removed_bc05838ce4d6();
    test_triggers_configuration();

    pcf_mbs_policy_final();
    printf("pcf-mbs-triggers: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
