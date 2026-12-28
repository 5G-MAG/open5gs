/*
 * Unit test of the discovery the NEF runs to select the MB-SMF a request is sent to: the creation request that carries the NR
 * RedCap UE information selects an MB-SMF that supports the feature REDCAP of the Nmbsmf_MBSSession API.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test nef-session-discovery`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "nnef-session.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/*
 * The NEF puts the feature REDCAP (the bit 0x2) in the supportedFeatures of the creation request when the session has the
 * nrRedCapUeInfo, and asks the NRF for an MB-SMF whose Nmbsmf_MBSSession service supports it; a request without the feature is
 * sent to any MB-SMF (no option of its own).
 *
 * TS 29.532 V19.3.0 clause 6.2.8: “The NF service consumer may use the feature for selecting an MB-SMF supporting the NrRedCapUeInfo (as defined in 3GPP TS 29.571 [18]) and communicating the same to the NG-RAN.”
 */
static void test_956c70198c7d_the_nef_selects_an_mb_smf_that_supports_redcap(void)
{
    ogs_sbi_discovery_option_t *option;
    cJSON *af, *create;
    char *body;

    af = cJSON_Parse(
        "{\"suppFeat\":\"1\",\"mbsSession\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"0a0001\","
        "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},\"nrRedCapUeInfo\":\"NR_REDCAP_UE_ONLY\"}}");
    CHECK(af != NULL);
    if (!af)
        return;

    /* the creation request the NEF sends carries the feature */
    body = nef_session_build_create(af, NULL, NULL, NULL);
    CHECK(body != NULL);
    option = nef_session_discovery_option(body);
    CHECK(option != NULL);
    if (option) {
        CHECK(option->num_of_service_names == 1);
        CHECK(option->num_of_service_names == 1 && option->service_names[0] == OpenAPI_service_name_nmbsmf_mbssession);
        CHECK(option->supported_features == 0x2);
        ogs_sbi_discovery_option_free(option);
    }
    if (body)
        cJSON_free(body);

    /* without the NR RedCap UE information the request does not carry it, and any MB-SMF is selected */
    create = cJSON_GetObjectItemCaseSensitive(af, "mbsSession");
    cJSON_DeleteItemFromObjectCaseSensitive(create, "nrRedCapUeInfo");
    body = nef_session_build_create(af, NULL, NULL, NULL);
    CHECK(body != NULL);
    CHECK(nef_session_discovery_option(body) == NULL);
    if (body)
        cJSON_free(body);

    /* a body that is not a JSON object, or has no features */
    CHECK(nef_session_discovery_option(NULL) == NULL);
    CHECK(nef_session_discovery_option("not json") == NULL);
    CHECK(nef_session_discovery_option("{\"supportedFeatures\":\"0\"}") == NULL);
    CHECK(nef_session_discovery_option("{\"supportedFeatures\":\"4\"}") == NULL);

    cJSON_Delete(af);
}

/*
 * Case 7bf88402f632: the NEF puts the feature MOCNS (the bit 0x1) in the supportedFeatures of the creation request when the session has
 * the associatedSessionId, and asks the NRF for an MB-SMF whose Nmbsmf_MBSSession service supports it; with both the Associated Session
 * ID and the NR RedCap UE information it asks for both; a request that has neither is sent to any MB-SMF.
 *
 * TS 29.532 V19.3.0 clause 6.2.8: “The NF service consumer may use the feature for selecting an MB-SMF supporting MOCN function, e.g. support of receiving the associatedSessionId attribute in the MbsSession data type (as defined in 3GPP TS 29.571 [18]) and communicating the same to the NG-RAN.”
 */
static void test_7bf88402f632_the_nef_selects_an_mb_smf_that_supports_mocns(void)
{
    ogs_sbi_discovery_option_t *option;
    cJSON *af, *create;
    char *body;

    af = cJSON_Parse(
        "{\"suppFeat\":\"1\",\"mbsSession\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"0a0001\","
        "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},\"associatedSessionId\":\"mocn-1\"}}");
    CHECK(af != NULL);
    if (!af)
        return;

    /* the creation request the NEF sends carries the Associated Session ID, and so the feature MOCNS only */
    body = nef_session_build_create(af, NULL, NULL, NULL);
    CHECK(body != NULL);
    option = nef_session_discovery_option(body);
    CHECK(option != NULL);
    if (option) {
        CHECK(option->num_of_service_names == 1 && option->service_names[0] == OpenAPI_service_name_nmbsmf_mbssession);
        CHECK(option->supported_features == 0x1);
        ogs_sbi_discovery_option_free(option);
    }
    if (body)
        cJSON_free(body);

    /* with the NR RedCap UE information too: both features are asked for */
    create = cJSON_GetObjectItemCaseSensitive(af, "mbsSession");
    cJSON_AddStringToObject(create, "nrRedCapUeInfo", "NR_REDCAP_UE_ONLY");
    body = nef_session_build_create(af, NULL, NULL, NULL);
    CHECK(body != NULL);
    option = nef_session_discovery_option(body);
    CHECK(option != NULL);
    if (option) {
        CHECK(option->supported_features == 0x3);
        ogs_sbi_discovery_option_free(option);
    }
    if (body)
        cJSON_free(body);

    /* with neither the request carries no feature, and any MB-SMF is selected */
    cJSON_DeleteItemFromObjectCaseSensitive(create, "associatedSessionId");
    cJSON_DeleteItemFromObjectCaseSensitive(create, "nrRedCapUeInfo");
    body = nef_session_build_create(af, NULL, NULL, NULL);
    CHECK(body != NULL);
    CHECK(nef_session_discovery_option(body) == NULL);
    if (body)
        cJSON_free(body);

    cJSON_Delete(af);
}

int main(void)
{
    ogs_core_initialize();

    test_956c70198c7d_the_nef_selects_an_mb_smf_that_supports_redcap();
    test_7bf88402f632_the_nef_selects_an_mb_smf_that_supports_mocns();

    ogs_core_terminate();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
