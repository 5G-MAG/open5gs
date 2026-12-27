/*
 * Unit tests of what the PCF does with the failures that the MB-SMF reports in the "mbsErrorReport" of an MBS Policy Association
 * Update (src/pcf/mbs-policy.c, pcf.mbsPolicy.failureAction). They need no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test pcf-mbs-failure`. A test carries the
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

#define TMGI "{\"tmgi\":{\"mbsServiceId\":\"000003\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}"
#define FLOW "\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 224.0.0.1 5004\"]"
#define AUDIO_COMP(num, bw) \
    "\"" #num "\":{\"mbsMedCompNum\":" #num "," FLOW ",\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\",\"maxReqMbsBwDl\":\"" bw "\"}}"
#define VIDEO_COMP(num, bw) \
    "\"" #num "\":{\"mbsMedCompNum\":" #num ",\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 224.0.0.1 5006\"]," \
    "\"mbsMediaInfo\":{\"mbsMedType\":\"VIDEO\",\"maxReqMbsBwDl\":\"" bw "\"}}"
#define SERV_INFO(comps) "\"mbsServInfo\":{\"mbsMediaComps\":{" comps "}}"

/* an error report of one failure code, for the rules that the second argument lists (a JSON array body, empty for a report of the
 * decision as a whole) */
#define REPORT(code, ids) \
    "{\"mbsErrorReport\":{\"mbsReports\":[{\"failureCode\":\"" code "\"" ids ",\"mbsPccRuleStatus\":\"INACTIVE\"}]}}"
#define RULES(list) ",\"mbsPccRuleIds\":[" list "]"
#define NO_RULES ""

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

static OpenAPI_map_t *entry(OpenAPI_list_t *list, const char *key)
{
    OpenAPI_lnode_t *node;

    if (!list || !key) return NULL;
    OpenAPI_list_for_each(list, node) {
        OpenAPI_map_t *kv = node->data;
        if (kv->key && !strcmp(kv->key, key)) return kv;
    }
    return NULL;
}

/* The key of the n-th MBS PCC rule that an answer carries (0 is the first) */
static char *rule_key(const pcf_mbs_answer_t *answer, int n)
{
    OpenAPI_lnode_t *node;

    if (!answer->data || !answer->data->mbs_policies) return NULL;
    OpenAPI_list_for_each(answer->data->mbs_policies->mbs_pcc_rules, node)
        if (n-- == 0) return ogs_strdup(((OpenAPI_map_t *)node->data)->key);
    return NULL;
}

static int rule_count(const pcf_mbs_answer_t *answer)
{
    return (answer->data && answer->data->mbs_policies && answer->data->mbs_policies->mbs_pcc_rules) ?
        (int)answer->data->mbs_policies->mbs_pcc_rules->count : 0;
}

static int qos_dec_count(const pcf_mbs_answer_t *answer)
{
    return (answer->data && answer->data->mbs_policies && answer->data->mbs_policies->mbs_qos_decs) ?
        (int)answer->data->mbs_policies->mbs_qos_decs->count : 0;
}

/* The rule of an answer that is given with its key, not removed */
static bool rule_given(const pcf_mbs_answer_t *answer, const char *key)
{
    OpenAPI_map_t *kv = (answer->data && answer->data->mbs_policies) ?
        entry(answer->data->mbs_policies->mbs_pcc_rules, key) : NULL;

    return kv && kv->value;
}

/* The rule of an answer that is removed: its key is present with the value null */
static bool rule_removed(const pcf_mbs_answer_t *answer, const char *key)
{
    OpenAPI_map_t *kv = (answer->data && answer->data->mbs_policies) ?
        entry(answer->data->mbs_policies->mbs_pcc_rules, key) : NULL;

    return kv && !kv->value;
}

static bool nothing_changed(const pcf_mbs_answer_t *answer)
{
    return !answer->data || !answer->data->mbs_policies;
}

/* A policy with two rules (an audio and a video component), as the MB-SMF installs them */
static char *two_rules(pcf_mbs_answer_t *answer)
{
    char *id = create("{\"mbsSessionId\":" TMGI "," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "4 Mbps")) "}", answer);

    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer->status);
    CHECK_INT(2, rule_count(answer));
    pcf_mbs_answer_clear(answer);
    return id;
}

static void set_action(OpenAPI_mbs_failure_code_e code, int action)
{
    pcf_mbs_config()->failure_action[code] = action;
}

/*
 * TS 29.537 V19.4.0 clause 5.2.4.1: “Depending on the value of the "failureCode" attribute, the PCF may decide on the necessary updates to be applied to the MBS Policy Decision, if any, including whether to retain, re-install, modify or remove the existing MBS PCC rule(s), or any other action applies.” (case 25c7735ddf37)
 */
static void test_failure_is_retained_unless_configured_25c7735ddf37(void)
{
    pcf_mbs_answer_t answer, reported, got;
    char *id, *key;

    pcf_mbs_config_default(pcf_mbs_config());
    id = two_rules(&answer);
    CHECK(id != NULL);

    /* no action configured: the rules are retained, the answer has nothing to change */
    update(id, REPORT("RESOURCE_ALLOCATION_FAILURE", RULES("\"x\"")), &reported);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reported.status);
    CHECK(nothing_changed(&reported));
    pcf_mbs_answer_clear(&reported);

    /* the same for a failure of the decision as a whole, and for a report that has no failure code */
    update(id, REPORT("MBS_QOS_DECISION_ERROR", NO_RULES), &reported);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reported.status);
    CHECK(nothing_changed(&reported));
    pcf_mbs_answer_clear(&reported);
    update(id, "{\"mbsErrorReport\":{\"mbsReports\":[{\"mbsPccRuleStatus\":\"INACTIVE\"}]}}", &reported);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reported.status);
    CHECK(nothing_changed(&reported));
    pcf_mbs_answer_clear(&reported);

    /* the policy still holds both rules */
    memset(&got, 0, sizeof(got));
    pcf_mbs_policy_get(id, &got);
    CHECK_INT(2, rule_count(&got));
    key = rule_key(&got, 0);
    CHECK(key != NULL);
    if (key) ogs_free(key);
    pcf_mbs_answer_clear(&got);
    remove_policy(id);
}

static void test_failure_reinstalls_the_reported_rule_25c7735ddf37(void)
{
    pcf_mbs_answer_t answer, reported;
    char *id, *first, *second;
    char ids[128];

    pcf_mbs_config_default(pcf_mbs_config());
    set_action(OpenAPI_mbs_failure_code_RESOURCE_ALLOCATION_FAILURE, PCF_MBS_FAILURE_REINSTALL);

    id = create("{\"mbsSessionId\":" TMGI "," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "4 Mbps")) "}", &answer);
    first = rule_key(&answer, 0);
    second = rule_key(&answer, 1);
    CHECK(first && second);
    pcf_mbs_answer_clear(&answer);
    if (!first || !second) exit(2);

    /* the rule that failed is provisioned again with the MBS QoS decision that it refers to, and the other one is left alone */
    snprintf(ids, sizeof(ids), "\"%s\"", second);
    {
        char body[512];

        snprintf(body, sizeof(body), REPORT("RESOURCE_ALLOCATION_FAILURE", RULES("%s")), ids);
        update(id, body, &reported);
    }
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reported.status);
    CHECK_INT(1, rule_count(&reported));
    CHECK(rule_given(&reported, second));
    CHECK(!rule_given(&reported, first));
    CHECK(qos_dec_count(&reported) >= 1);
    pcf_mbs_answer_clear(&reported);

    /* a failure code that has no action is retained */
    update(id, REPORT("NF_MALFUNCTION", NO_RULES), &reported);
    CHECK(nothing_changed(&reported));
    pcf_mbs_answer_clear(&reported);

    /* a report of the decision as a whole reaches every rule of it */
    update(id, REPORT("RESOURCE_ALLOCATION_FAILURE", NO_RULES), &reported);
    CHECK_INT(2, rule_count(&reported));
    CHECK(rule_given(&reported, first) && rule_given(&reported, second));
    pcf_mbs_answer_clear(&reported);

    /* a rule that the policy does not hold is nothing to provision */
    update(id, REPORT("RESOURCE_ALLOCATION_FAILURE", RULES("\"unknown\"")), &reported);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reported.status);
    CHECK(nothing_changed(&reported));
    pcf_mbs_answer_clear(&reported);

    ogs_free(first);
    ogs_free(second);
    remove_policy(id);
    pcf_mbs_config_default(pcf_mbs_config());
}

static void test_failure_removes_the_reported_rule_25c7735ddf37(void)
{
    pcf_mbs_answer_t answer, reported, got;
    char *id, *first, *second;
    char body[512];

    pcf_mbs_config_default(pcf_mbs_config());
    set_action(OpenAPI_mbs_failure_code_NO_MBS_QOS_FLOW, PCF_MBS_FAILURE_REMOVE);

    id = create("{\"mbsSessionId\":" TMGI "," SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "4 Mbps")) "}", &answer);
    first = rule_key(&answer, 0);
    second = rule_key(&answer, 1);
    CHECK(first && second);
    pcf_mbs_answer_clear(&answer);
    if (!first || !second) exit(2);

    /* the rule is removed: its key goes with the value null, and so does the MBS QoS decision that no other rule refers to */
    snprintf(body, sizeof(body), REPORT("NO_MBS_QOS_FLOW", RULES("\"%s\"")), first);
    update(id, body, &reported);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reported.status);
    CHECK_INT(1, rule_count(&reported));
    CHECK(rule_removed(&reported, first));
    CHECK(reported.data && reported.data->mbs_policies && reported.data->mbs_policies->mbs_qos_decs &&
            reported.data->mbs_policies->mbs_qos_decs->count == 1 &&
            !((OpenAPI_map_t *)reported.data->mbs_policies->mbs_qos_decs->first->data)->value);
    pcf_mbs_answer_clear(&reported);

    /* the policy that a Retrieve shows has the other rule only */
    memset(&got, 0, sizeof(got));
    pcf_mbs_policy_get(id, &got);
    CHECK_INT(1, rule_count(&got));
    CHECK(rule_given(&got, second));
    CHECK(!rule_given(&got, first));
    pcf_mbs_answer_clear(&got);

    /* reported again, the rule is gone and there is nothing to remove */
    update(id, body, &reported);
    CHECK(nothing_changed(&reported));
    pcf_mbs_answer_clear(&reported);

    /* a failure of the decision as a whole removes what is left of it */
    snprintf(body, sizeof(body), REPORT("NO_MBS_QOS_FLOW", NO_RULES));
    update(id, body, &reported);
    CHECK_INT(1, rule_count(&reported));
    CHECK(rule_removed(&reported, second));
    pcf_mbs_answer_clear(&reported);

    /* what the service information gives is derived again with the next update of it */
    update(id, "{" SERV_INFO(AUDIO_COMP(1, "1 Mbps") "," VIDEO_COMP(2, "4 Mbps")) "}", &reported);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, reported.status);
    CHECK_INT(2, rule_count(&reported));
    CHECK(rule_given(&reported, first) && rule_given(&reported, second));
    pcf_mbs_answer_clear(&reported);

    ogs_free(first);
    ogs_free(second);
    remove_policy(id);
    pcf_mbs_config_default(pcf_mbs_config());
}

/* A reinstall that fails again is reported again: the PCF gives up after the number of reinstalls in a row that the operator set */
static void test_reinstalls_in_a_row_are_limited_25c7735ddf37(void)
{
    pcf_mbs_config_t *config = pcf_mbs_config();
    pcf_mbs_answer_t answer, reported;
    char *id;
    int i;

    pcf_mbs_config_default(config);
    CHECK_INT(PCF_MBS_FAILURE_RETRIES_DEFAULT, config->failure_retries);
    set_action(OpenAPI_mbs_failure_code_RESOURCE_ALLOCATION_FAILURE, PCF_MBS_FAILURE_REINSTALL);
    config->failure_retries = 2;
    id = two_rules(&answer);

    for (i = 0; i < 2; i++) {
        update(id, REPORT("RESOURCE_ALLOCATION_FAILURE", NO_RULES), &reported);
        CHECK_INT(2, rule_count(&reported));
        pcf_mbs_answer_clear(&reported);
    }
    update(id, REPORT("RESOURCE_ALLOCATION_FAILURE", NO_RULES), &reported);
    CHECK(nothing_changed(&reported));
    pcf_mbs_answer_clear(&reported);

    /* an update that reports no failure ends the series: the next failure is handled again */
    update(id, "{}", &reported);
    pcf_mbs_answer_clear(&reported);
    update(id, REPORT("RESOURCE_ALLOCATION_FAILURE", NO_RULES), &reported);
    CHECK_INT(2, rule_count(&reported));
    pcf_mbs_answer_clear(&reported);

    /* no reinstall at all with a limit of zero */
    config->failure_retries = 0;
    update(id, "{}", &reported);
    pcf_mbs_answer_clear(&reported);
    update(id, REPORT("RESOURCE_ALLOCATION_FAILURE", NO_RULES), &reported);
    CHECK(nothing_changed(&reported));
    pcf_mbs_answer_clear(&reported);

    remove_policy(id);
    pcf_mbs_config_default(config);
}

/* pcf.mbsPolicy.failureAction is a map from an MbsFailureCode value to retain, reinstall or remove */
static int parse_policy_yaml(const char *body)
{
    yaml_parser_t parser;
    yaml_document_t document;
    ogs_yaml_iter_t root, pcf;
    char text[512];
    int rv = OGS_ERROR;

    snprintf(text, sizeof(text), "pcf:\n  mbsPolicy:\n%s", body);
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

static void test_failure_configuration(void)
{
    pcf_mbs_config_t *config = pcf_mbs_config();

    pcf_mbs_config_default(config);
    CHECK_INT(PCF_MBS_FAILURE_RETAIN, config->failure_action[OpenAPI_mbs_failure_code_NF_MALFUNCTION]);
    CHECK_INT(PCF_MBS_FAILURE_RETAIN, config->failure_action[OpenAPI_mbs_failure_code_MBS_POLICY_PARAM_ERROR]);

    CHECK_INT(OGS_OK, parse_policy_yaml(
                "    failureAction:\n"
                "      RESOURCE_ALLOCATION_FAILURE: reinstall\n"
                "      MBS_QOS_DECISION_ERROR: remove\n"
                "      NF_MALFUNCTION: retain\n"
                "    failureRetries: 5\n"));
    CHECK_INT(PCF_MBS_FAILURE_REINSTALL, config->failure_action[OpenAPI_mbs_failure_code_RESOURCE_ALLOCATION_FAILURE]);
    CHECK_INT(PCF_MBS_FAILURE_REMOVE, config->failure_action[OpenAPI_mbs_failure_code_MBS_QOS_DECISION_ERROR]);
    CHECK_INT(PCF_MBS_FAILURE_RETAIN, config->failure_action[OpenAPI_mbs_failure_code_NF_MALFUNCTION]);
    CHECK_INT(5, config->failure_retries);

    /* a code that the enumeration does not have, an action that is not one of the three, a limit that is not a number */
    CHECK_INT(OGS_ERROR, parse_policy_yaml("    failureAction:\n      NO_SUCH_FAILURE: remove\n"));
    CHECK_INT(OGS_ERROR, parse_policy_yaml("    failureAction:\n      NF_MALFUNCTION: modify\n"));
    CHECK_INT(OGS_ERROR, parse_policy_yaml("    failureAction:\n      NULL: remove\n"));
    CHECK_INT(OGS_ERROR, parse_policy_yaml("    failureRetries: many\n"));
    CHECK_INT(OGS_ERROR, parse_policy_yaml("    failureRetries: -1\n"));
    pcf_mbs_config_default(config);
}

int main(void)
{
    char dir[] = "/tmp/pcf-mbs-failure-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "pcf-mbs-failure", "-c", path, NULL };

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

    test_failure_is_retained_unless_configured_25c7735ddf37();
    test_failure_reinstalls_the_reported_rule_25c7735ddf37();
    test_failure_removes_the_reported_rule_25c7735ddf37();
    test_reinstalls_in_a_row_are_limited_25c7735ddf37();
    test_failure_configuration();

    pcf_mbs_policy_final();
    printf("pcf-mbs-failure: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
