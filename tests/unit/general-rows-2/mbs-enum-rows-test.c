/*
 * Unit test of the enumerations of the Npcf_MBSPolicyControl API that the SBI library reads and writes in the bodies that the PCF and
 * the MB-SMF exchange (TS 29.537 clause 6.1.6.3): the MbsPcrt of the MbsPolicyCtxtDataUpdate, and the MbsPccRuleStatus and the
 * MbsFailureCode of the MbsReport. The entry points are the parse and the build of the data types that carry them, as the PCF and the
 * MB-SMF call them for the bodies.
 * Self-contained (its own main): it runs on its own with `meson test mbs-enum-rows`.
 *
 * Rows of board 84 (card 799): the id of each is in the name of its test.
 */

#include <stdio.h>
#include <string.h>

#include "ogs-sbi.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_STR(expected, actual) do { \
    const char *a_ = (actual); \
    checks++; \
    if (!a_ || strcmp((expected), a_) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
} while (0)

/* The MbsReport that the consumer sends in the report of a failure, as the library parses it from the body and writes it again */
static OpenAPI_mbs_report_t *report_from(const char *status, const char *code, char **written)
{
    char *text = ogs_msprintf("{\"mbsPccRuleIds\":[\"rule-1\"],\"mbsPccRuleStatus\":\"%s\",\"failureCode\":\"%s\"}", status, code);
    cJSON *json = cJSON_Parse(text);
    OpenAPI_mbs_report_t *report = json ? OpenAPI_mbs_report_parseFromJSON(json) : NULL;
    cJSON *again = report ? OpenAPI_mbs_report_convertToJSON(report) : NULL;

    *written = again ? cJSON_PrintUnformatted(again) : NULL;
    cJSON_Delete(again);
    cJSON_Delete(json);
    ogs_free(text);

    return report;
}

/*
 * TS 29.537 V19.4.0 clause 6.1.6.3.4: “The enumeration MbsFailureCode represents the reason behind the MBS Policy Decision failure. It shall comply with the provisions of table 6.1.6.3.4-1.”
 * TS 29.537 V19.4.0 Table 6.1.6.3.4-1: “NF_MALFUNCTION | Indicates that the MBS PCC rule could not be successfully installed due to MB-SMF/MB-UPF malfunction. |”
 * TS 29.537 V19.4.0 Table 6.1.6.3.4-1: “NF_RESOURCES_UNAVAILABLE | Indicates that the MBS PCC rule could not be successfully installed due to resources unavailable at the MB-SMF/MB-UPF. |”
 * TS 29.537 V19.4.0 Table 6.1.6.3.4-1: “MBS_QOS_VALIDATION_FAILURE | Indicate that MBS QoS validation has failed. |”
 * TS 29.537 V19.4.0 Table 6.1.6.3.4-1: “NO_MBS_QOS_FLOW | Indicates that there is no MBS QoS flow to which the MB-SMF can bind the MBS PCC rule(s). |”
 * TS 29.537 V19.4.0 Table 6.1.6.3.4-1: “MBS_QOS_DECISION_ERROR | Indicates failure in the provisioning of MBS QoS Decision data. |”
 * TS 29.537 V19.4.0 Table 6.1.6.3.4-1: “MBS_POLICY_PARAM_ERROR | Indicates that the information related to the provisioned MBS policy parameter(s) is incorrect, incomplete or inconsistent. |”
 * Each of the seven reasons of the table is read from the body of a report as the value of the failure code and written back with
 * the same name; a name that the table does not have is not one of the values (it reads as none and is not written back as a value).
 */
static void test_82940422722c_the_mbs_failure_code_has_the_values_of_the_table(void)
{
    static const struct { const char *name; OpenAPI_mbs_failure_code_e value; } codes[] = {
        { "NF_MALFUNCTION", OpenAPI_mbs_failure_code_NF_MALFUNCTION },
        { "NF_RESOURCES_UNAVAILABLE", OpenAPI_mbs_failure_code_NF_RESOURCES_UNAVAILABLE },
        { "RESOURCE_ALLOCATION_FAILURE", OpenAPI_mbs_failure_code_RESOURCE_ALLOCATION_FAILURE },
        { "MBS_QOS_VALIDATION_FAILURE", OpenAPI_mbs_failure_code_MBS_QOS_VALIDATION_FAILURE },
        { "NO_MBS_QOS_FLOW", OpenAPI_mbs_failure_code_NO_MBS_QOS_FLOW },
        { "MBS_QOS_DECISION_ERROR", OpenAPI_mbs_failure_code_MBS_QOS_DECISION_ERROR },
        { "MBS_POLICY_PARAM_ERROR", OpenAPI_mbs_failure_code_MBS_POLICY_PARAM_ERROR },
    };
    size_t i;

    for (i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
        char *written = NULL, *member = NULL;
        OpenAPI_mbs_report_t *report = report_from("INACTIVE", codes[i].name, &written);

        CHECK(report != NULL);
        if (report) {
            CHECK(report->failure_code == codes[i].value);
            CHECK_STR(codes[i].name, OpenAPI_mbs_failure_code_ToString(report->failure_code));
            member = ogs_msprintf("\"failureCode\":\"%s\"", codes[i].name);
            CHECK(written && strstr(written, member));
            ogs_free(member);
            OpenAPI_mbs_report_free(report);
        }
        if (written)
            cJSON_free(written);
    }
    CHECK(sizeof(codes) / sizeof(codes[0]) == 7);

    /* a name of a later version is none of the values of the table */
    {
        char *written = NULL;
        OpenAPI_mbs_report_t *report = report_from("INACTIVE", "FUTURE_FAILURE", &written);

        CHECK(report == NULL || report->failure_code == OpenAPI_mbs_failure_code_NULL);
        if (report)
            OpenAPI_mbs_report_free(report);
        CHECK(written == NULL || strstr(written, "FUTURE_FAILURE") == NULL);
        if (written)
            cJSON_free(written);
    }
}

/*
 * TS 29.537 V19.4.0 clause 6.1.6.3.5: “The enumeration MbsPccRuleStatus represents the status of an MBS PCC rule. It shall comply with the provisions of table 6.1.6.3.5-1.”
 * TS 29.537 V19.4.0 Table 6.1.6.3.5-1: “ACTIVE | Indicates that the MBS PCC rule(s) are successfully installed. |”
 * TS 29.537 V19.4.0 Table 6.1.6.3.5-1: “INACTIVE | Indicates that the MBS PCC rule(s) are removed. |”
 * The two statuses of the table are read from the body of a report as the status of the rules and written back with the same name.
 */
static void test_f796565f485d_the_mbs_pcc_rule_status_has_the_values_of_the_table(void)
{
    static const struct { const char *name; OpenAPI_mbs_pcc_rule_status_e value; } statuses[] = {
        { "ACTIVE", OpenAPI_mbs_pcc_rule_status_ACTIVE }, { "INACTIVE", OpenAPI_mbs_pcc_rule_status_INACTIVE },
    };
    size_t i;

    for (i = 0; i < sizeof(statuses) / sizeof(statuses[0]); i++) {
        char *written = NULL, *member = NULL;
        OpenAPI_mbs_report_t *report = report_from(statuses[i].name, "NF_MALFUNCTION", &written);

        CHECK(report != NULL);
        if (report) {
            CHECK(report->mbs_pcc_rule_status == statuses[i].value);
            CHECK_STR(statuses[i].name, OpenAPI_mbs_pcc_rule_status_ToString(report->mbs_pcc_rule_status));
            member = ogs_msprintf("\"mbsPccRuleStatus\":\"%s\"", statuses[i].name);
            CHECK(written && strstr(written, member));
            ogs_free(member);
            OpenAPI_mbs_report_free(report);
        }
        if (written)
            cJSON_free(written);
    }

    /* a status of a later version is none of the values of the table */
    {
        char *written = NULL;
        OpenAPI_mbs_report_t *report = report_from("SUSPENDED", "NF_MALFUNCTION", &written);

        CHECK(report == NULL || report->mbs_pcc_rule_status == OpenAPI_mbs_pcc_rule_status_NULL);
        if (report)
            OpenAPI_mbs_report_free(report);
        CHECK(written == NULL || strstr(written, "SUSPENDED") == NULL);
        if (written)
            cJSON_free(written);
    }
}

/*
 * TS 29.537 V19.4.0 clause 6.1.6.3.3: “The enumeration MbsPcrt represents the MBS Policy Control Request Triggers. It shall comply with the provisions defined in table 6.1.6.3.3-1.”
 * TS 29.537 V19.4.0 Table 6.1.6.3.3-1: “MBS_SESSION_UPDATE | Indicates the MBS Session Update policy control request trigger. This MBS Policy Control Request Trigger is implicitly subscribed by the PCF, i.e. pre-configured at the NF service consumer (MB-SMF). |”
 * The trigger of the table is read from the body of an Update (the MbsPolicyCtxtDataUpdate) as an item of the list of the triggers
 * and written back with the same name; a trigger of a later version is not one of the values.
 */
static void test_68c6bee28fb5_the_mbs_pcrt_has_the_value_of_the_table(void)
{
    cJSON *json = cJSON_Parse("{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}");
    OpenAPI_mbs_policy_ctxt_data_update_t *update = json ? OpenAPI_mbs_policy_ctxt_data_update_parseFromJSON(json) : NULL;
    cJSON *again = NULL;
    char *written = NULL;

    CHECK(update != NULL);
    if (update) {
        CHECK(update->mbs_pcrts != NULL && update->mbs_pcrts->count == 1);
        if (update->mbs_pcrts && update->mbs_pcrts->count == 1) {
            OpenAPI_mbs_pcrt_e value = (OpenAPI_mbs_pcrt_e)(intptr_t)update->mbs_pcrts->first->data;

            CHECK(value == OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE);
            CHECK_STR("MBS_SESSION_UPDATE", OpenAPI_mbs_pcrt_ToString(value));
        }
        again = OpenAPI_mbs_policy_ctxt_data_update_convertToJSON(update);
        written = again ? cJSON_PrintUnformatted(again) : NULL;
        CHECK(written && strstr(written, "\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]"));
        if (written)
            cJSON_free(written);
        cJSON_Delete(again);
        OpenAPI_mbs_policy_ctxt_data_update_free(update);
    }
    cJSON_Delete(json);

    /* a trigger of a later version is none of the values of the table */
    json = cJSON_Parse("{\"mbsPcrts\":[\"FUTURE_TRIGGER\"]}");
    update = json ? OpenAPI_mbs_policy_ctxt_data_update_parseFromJSON(json) : NULL;
    if (update) {
        CHECK(update->mbs_pcrts == NULL || update->mbs_pcrts->count == 0 ||
                (OpenAPI_mbs_pcrt_e)(intptr_t)update->mbs_pcrts->first->data == OpenAPI_mbs_pcrt_NULL);
        again = OpenAPI_mbs_policy_ctxt_data_update_convertToJSON(update);
        written = again ? cJSON_PrintUnformatted(again) : NULL;
        CHECK(written == NULL || strstr(written, "FUTURE_TRIGGER") == NULL);
        if (written)
            cJSON_free(written);
        cJSON_Delete(again);
        OpenAPI_mbs_policy_ctxt_data_update_free(update);
    }
    cJSON_Delete(json);
}

int main(void)
{
    test_82940422722c_the_mbs_failure_code_has_the_values_of_the_table();
    test_f796565f485d_the_mbs_pcc_rule_status_has_the_values_of_the_table();
    test_68c6bee28fb5_the_mbs_pcrt_has_the_value_of_the_table();

    printf("mbs-enum-rows: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
