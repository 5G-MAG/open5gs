/*
 * Unit test of the SubscriptionDataSets of the UDM (src/udm/subscription-data-sets.c): the answer of the Nudm_SDM service
 * to a GET of the subscription data with dataset-names, made from the ProvisionedDataSets that the UDR gives (TS 29.505).
 * The ProvisionedDataSets is read here from JSON, as the UDR sends it.
 *
 * It backs the cases 6b45069f2105 (board 84, card 422, shall: mbsData of SubscriptionDataSets) and 2718bd799cba (card 854,
 * shall: the MBS subscription data retrieved along with the Session Management Subscription data).
 *
 * Self-contained (its own main): `meson test udm-subscription-data-sets`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "subscription-data-sets.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/*
 * What the UDR sends for dataset-names=AM,SM,MBS (the members are those of TS 29.505 clause 5.4.2.8). The session management data
 * is in the form that the generated model of SmSubsData reads and writes.
 */
static const char *PROVISIONED =
    "{\"amData\":{\"gpsis\":[\"msisdn-41790000001\"],\"subscribedUeAmbr\":{\"uplink\":\"1 Gbps\",\"downlink\":\"2 Gbps\"}},"
    "\"smData\":{\"SessionManagementSubscriptionDataList\":[{\"singleNssai\":{\"sst\":1},\"dnnConfigurations\":{\"internet\":{\"pduSessionTypes\":"
    "{\"defaultSessionType\":\"IPV4\",\"allowedSessionTypes\":[\"IPV4\"]},\"sscModes\":{\"defaultSscMode\":\"SSC_MODE_1\"}}}}]},"
    "\"mbsSubscriptionData\":{\"mbsAllowed\":true,\"mbsSessionIdList\":[{\"tmgi\":{\"mbsServiceId\":\"000001\","
    "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}],\"ueMbsAssistanceInfo\":[{\"tmgi\":{\"mbsServiceId\":\"00000a\","
    "\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}]}}";

static cJSON *map(const char *provisioned_json)
{
    cJSON *in = cJSON_Parse(provisioned_json);
    OpenAPI_provisioned_data_sets_t *provisioned = in ? OpenAPI_provisioned_data_sets_parseFromJSON(in) : NULL;
    OpenAPI_subscription_data_sets_t *sets = NULL;
    cJSON *out = NULL;

    cJSON_Delete(in);
    if (!provisioned)
        return NULL;
    sets = udm_subscription_data_sets_from_provisioned(provisioned);
    if (sets) {
        out = OpenAPI_subscription_data_sets_convertToJSON(sets);
        OpenAPI_subscription_data_sets_free(sets);
    }
    OpenAPI_provisioned_data_sets_free(provisioned);
    return out;
}

/*
 * Case 6b45069f2105.
 * TS 29.503 V19.7.0 clause 6.1.6.2.15: “mbsData | MbsSubscriptionData | O | 0..1 | 5MBS Subscription Data”
 * TS 29.505 V19.6.0 clause 5.4.2.8: “mbsSubscriptionData | MbsSubscriptionData | O | 0..1 | 5MBS Subscription Data”
 */
static void test_6b45069f2105_60d28e111b05_f42a0ad94bd9_mbs_data_of_the_subscription_data_sets(void)
{
    cJSON *out = map(PROVISIONED);
    cJSON *mbs, *list;

    CHECK(out);
    mbs = out ? cJSON_GetObjectItemCaseSensitive(out, "mbsData") : NULL;
    CHECK(cJSON_IsObject(mbs));
    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(mbs, "mbsAllowed")));
    list = cJSON_GetObjectItemCaseSensitive(mbs, "mbsSessionIdList");
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
    list = cJSON_GetObjectItemCaseSensitive(mbs, "ueMbsAssistanceInfo");
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
    /* the name of the Nudr type does not leak to the Nudm answer */
    CHECK(out && !cJSON_GetObjectItemCaseSensitive(out, "mbsSubscriptionData"));
    cJSON_Delete(out);
}

/*
 * Case 2718bd799cba.
 * TS 23.247 V19.3.0 clause 7.2.1.2: “The MBS subscription data can also be retrieved along with the Session Management Subscription data, i.e. with additional input parameter for MBS subscription data in the Nudm_SDM services.”
 * TS 29.503 V19.7.0 clause 6.1.3.11.3.1: “Upon success, a response body containing the requested data sets shall be returned.”
 */
static void test_2718bd799cba_mbs_data_along_with_the_session_management_data(void)
{
    cJSON *out = map(PROVISIONED);
    cJSON *sm, *am;

    CHECK(out);
    /* the data sets that were there before are given as before */
    sm = out ? cJSON_GetObjectItemCaseSensitive(out, "smData") : NULL;
    sm = sm ? cJSON_GetObjectItemCaseSensitive(sm, "SessionManagementSubscriptionDataList") : NULL;
    CHECK(cJSON_IsArray(sm) && cJSON_GetArraySize(sm) == 1);
    am = out ? cJSON_GetObjectItemCaseSensitive(out, "amData") : NULL;
    CHECK(cJSON_IsObject(am));
    CHECK(cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(am, "gpsis")));
    CHECK(cJSON_GetObjectItemCaseSensitive(out, "mbsData"));
    cJSON_Delete(out);
}

/* a request without the data set MBS gets no mbsData */
static void test_no_mbs_data_when_the_udr_gave_none(void)
{
    cJSON *out = map("{\"amData\":{\"gpsis\":[\"msisdn-41790000001\"]}}");

    CHECK(out);
    CHECK(out && cJSON_GetObjectItemCaseSensitive(out, "amData"));
    CHECK(out && !cJSON_GetObjectItemCaseSensitive(out, "mbsData"));
    cJSON_Delete(out);
}

int main(void)
{
    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_FATAL);

    test_6b45069f2105_60d28e111b05_f42a0ad94bd9_mbs_data_of_the_subscription_data_sets();
    test_2718bd799cba_mbs_data_along_with_the_session_management_data();
    test_no_mbs_data_when_the_udr_gave_none();

    ogs_core_terminate();
    printf("udm-subscription-data-sets: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
