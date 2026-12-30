/*
 * Unit test of the enumerations of the MBS policy control API that the generated code of the SBI library handles (TS 29.537 Annex A):
 * the code encodes the values that the present version defines and nothing else.
 * Self-contained (its own main): `meson test openapi-enum-rows`.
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

/*
 * The enumerations MbsPcrt and MbsPccRuleStatus have a second type, a string that provides forward-compatibility with future
 * extensions; it is not used to encode content that the present version defines. A string that is none of the defined values is
 * not content of the present version: it reads as the null value, and the values that are encoded are those of the list only.
 *
 * TS 29.537 V19.3.0 clause A.2: “- MBS_SESSION_UPDATE: Indicates the MBS Session Update policy control request trigger.”
 * TS 29.537 V19.3.0 clause A.2: “- ACTIVE: Indicates that the MBS PCC rule(s) are successfully installed.”
 * TS 29.537 V19.3.0 clause A.2: “- INACTIVE: Indicates that the MBS PCC rule(s) are removed.”
 * TS 29.537 V19.3.0 clause A.2: “and is not used to encode content defined in the present version of this API.”
 */
static void test_850b4c0d5530_the_enumerations_encode_the_values_of_the_present_version_only(void)
{
    /* the defined values are read and written as the list of the Annex has them */
    CHECK(OpenAPI_mbs_pcrt_FromString((char *)"MBS_SESSION_UPDATE") == OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE);
    CHECK_STR("MBS_SESSION_UPDATE", OpenAPI_mbs_pcrt_ToString(OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE));
    CHECK(OpenAPI_mbs_pcc_rule_status_FromString((char *)"ACTIVE") == OpenAPI_mbs_pcc_rule_status_ACTIVE);
    CHECK(OpenAPI_mbs_pcc_rule_status_FromString((char *)"INACTIVE") == OpenAPI_mbs_pcc_rule_status_INACTIVE);
    CHECK_STR("ACTIVE", OpenAPI_mbs_pcc_rule_status_ToString(OpenAPI_mbs_pcc_rule_status_ACTIVE));
    CHECK_STR("INACTIVE", OpenAPI_mbs_pcc_rule_status_ToString(OpenAPI_mbs_pcc_rule_status_INACTIVE));

    /* a string of a later version is no value of this one: it reads as the null value, which the code never encodes as a value */
    CHECK(OpenAPI_mbs_pcrt_FromString((char *)"FUTURE_TRIGGER") == OpenAPI_mbs_pcrt_NULL);
    CHECK(OpenAPI_mbs_pcrt_FromString((char *)"mbs_session_update") == OpenAPI_mbs_pcrt_NULL);
    CHECK(OpenAPI_mbs_pcc_rule_status_FromString((char *)"FUTURE_STATUS") == OpenAPI_mbs_pcc_rule_status_NULL);
    CHECK(OpenAPI_mbs_pcc_rule_status_FromString((char *)"Active") == OpenAPI_mbs_pcc_rule_status_NULL);

    /* nothing beyond the list can be written: a value out of the range has no string of the present version */
    CHECK_STR("Unknown", OpenAPI_mbs_pcrt_ToString((OpenAPI_mbs_pcrt_e)(OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE + 1)));
    CHECK_STR("Unknown", OpenAPI_mbs_pcc_rule_status_ToString((OpenAPI_mbs_pcc_rule_status_e)(OpenAPI_mbs_pcc_rule_status_INACTIVE + 1)));
}

int main(void)
{
    test_850b4c0d5530_the_enumerations_encode_the_values_of_the_present_version_only();

    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
