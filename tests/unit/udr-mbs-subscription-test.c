/*
 * Unit test of the MBS subscription data of the UDR (src/udr/mbs-subscription.c): the MbsSubscriptionData of TS 29.503
 * clause 6.1.6.2.84 that the 5mbs-data resource (TS 29.505 clause 5.2.46) and the data set "MBS" of the provisioned data
 * (TS 29.505 clause 5.4.2.8) give. The subscriber record is filled in memory here; the database library fills it from the
 * subscriber document in the same way (assumption A-D8: the MBS subscription data is an element of the subscriber document).
 *
 * It backs the cases of card 426 (board 84), for example a9dc8787e6f7 (shall): ueMbsAssistanceInfo of MbsSubscriptionData.
 *
 * Self-contained (its own main): `meson test udr-mbs-subscription`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "mbs-subscription.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static void set_id(ogs_mbs_allowed_session_id_t *id, const char *service_id, const char *mcc, const char *mnc)
{
    memset(id, 0, sizeof(*id));
    ogs_cpystrn(id->mbs_service_id, service_id, sizeof(id->mbs_service_id));
    ogs_cpystrn(id->mcc, mcc, sizeof(id->mcc));
    ogs_cpystrn(id->mnc, mnc, sizeof(id->mnc));
}

/* The JSON of the data as it goes on the SBI; the caller deletes it */
static cJSON *json_of(OpenAPI_mbs_subscription_data_t *data)
{
    return data ? OpenAPI_mbs_subscription_data_convertToJSON(data) : NULL;
}

static bool is_tmgi(cJSON *item, const char *service_id, const char *mcc, const char *mnc)
{
    cJSON *tmgi = cJSON_GetObjectItemCaseSensitive(item, "tmgi");
    cJSON *sid = cJSON_GetObjectItemCaseSensitive(tmgi, "mbsServiceId");
    cJSON *plmn = cJSON_GetObjectItemCaseSensitive(tmgi, "plmnId");
    cJSON *c = cJSON_GetObjectItemCaseSensitive(plmn, "mcc");
    cJSON *n = cJSON_GetObjectItemCaseSensitive(plmn, "mnc");

    return cJSON_IsString(sid) && !strcmp(sid->valuestring, service_id) &&
        cJSON_IsString(c) && !strcmp(c->valuestring, mcc) &&
        cJSON_IsString(n) && !strcmp(n->valuestring, mnc);
}

/*
 * TS 29.503 V19.7.0 clause 6.1.6.2.84: “This IE indicates whether the UE is authorized to receive multicast MBS session data.”
 * TS 29.503 V19.7.0 clause 6.1.6.2.84: “If present, this IE identifies the MBS Session(s) that the UE is allowed to join.”
 */
static void test_mbs_allowed_and_session_ids(void)
{
    ogs_subscription_data_t sd;
    OpenAPI_mbs_subscription_data_t *data;
    cJSON *json, *list;

    memset(&sd, 0, sizeof(sd));
    sd.mbs_allowed = true;
    set_id(&sd.mbs_allowed_session_id[0], "000001", "001", "01");
    set_id(&sd.mbs_allowed_session_id[1], "000002", "001", "01");
    sd.num_of_mbs_allowed_session_id = 2;

    data = udr_mbs_subscription_data_build(&sd);
    CHECK(data);
    json = json_of(data);
    CHECK(json);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "mbsAllowed")));
    list = cJSON_GetObjectItemCaseSensitive(json, "mbsSessionIdList");
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 2);
    CHECK(list && is_tmgi(cJSON_GetArrayItem(list, 0), "000001", "001", "01"));
    CHECK(list && is_tmgi(cJSON_GetArrayItem(list, 1), "000002", "001", "01"));
    /* no assistance list in the record: none on the SBI */
    CHECK(!cJSON_GetObjectItemCaseSensitive(json, "ueMbsAssistanceInfo"));
    cJSON_Delete(json);
    udr_mbs_subscription_data_free(data);

    /* a UE that is not allowed: mbsAllowed is given as false, not left out */
    memset(&sd, 0, sizeof(sd));
    data = udr_mbs_subscription_data_build(&sd);
    json = json_of(data);
    CHECK(json && cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(json, "mbsAllowed")));
    CHECK(json && !cJSON_GetObjectItemCaseSensitive(json, "mbsSessionIdList"));
    cJSON_Delete(json);
    udr_mbs_subscription_data_free(data);
}

/*
 * Case a9dc8787e6f7 (card 426, shall).
 * TS 29.503 V19.7.0 clause 6.1.6.2.84: “When present, this IE shall contain a list of MBS session Ids which are eligible for MBS assistance as specified in TS 23.247 [59].”
 */
static void test_a9dc8787e6f7_ue_mbs_assistance_info(void)
{
    ogs_subscription_data_t sd;
    OpenAPI_mbs_subscription_data_t *data;
    cJSON *json, *list;

    memset(&sd, 0, sizeof(sd));
    sd.mbs_allowed = true;
    set_id(&sd.mbs_allowed_session_id[0], "000001", "001", "01");
    sd.num_of_mbs_allowed_session_id = 1;
    set_id(&sd.ue_mbs_assistance_info[0], "00000a", "999", "70");
    set_id(&sd.ue_mbs_assistance_info[1], "00000b", "999", "70");
    sd.num_of_ue_mbs_assistance_info = 2;

    data = udr_mbs_subscription_data_build(&sd);
    json = json_of(data);
    CHECK(json);
    list = cJSON_GetObjectItemCaseSensitive(json, "ueMbsAssistanceInfo");
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 2);
    CHECK(list && is_tmgi(cJSON_GetArrayItem(list, 0), "00000a", "999", "70"));
    CHECK(list && is_tmgi(cJSON_GetArrayItem(list, 1), "00000b", "999", "70"));
    /* the two lists are independent: the allowed sessions are unchanged */
    list = cJSON_GetObjectItemCaseSensitive(json, "mbsSessionIdList");
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
    CHECK(list && is_tmgi(cJSON_GetArrayItem(list, 0), "000001", "001", "01"));
    cJSON_Delete(json);
    udr_mbs_subscription_data_free(data);

    /* a UE that is not allowed to join can still have sessions that are eligible for assistance */
    sd.mbs_allowed = false;
    sd.num_of_mbs_allowed_session_id = 0;
    data = udr_mbs_subscription_data_build(&sd);
    json = json_of(data);
    list = json ? cJSON_GetObjectItemCaseSensitive(json, "ueMbsAssistanceInfo") : NULL;
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 2);
    cJSON_Delete(json);
    udr_mbs_subscription_data_free(data);
}


/*
 * Case 6b45069f2105 (card 422, shall): the MBS subscription data goes in the ProvisionedDataSets as mbsSubscriptionData.
 * TS 29.505 V19.6.0 clause 5.4.2.8: “mbsSubscriptionData | MbsSubscriptionData | O | 0..1 | 5MBS Subscription Data”
 */
static void test_6b45069f2105_provisioned_data_sets_member(void)
{
    ogs_subscription_data_t sd;
    OpenAPI_mbs_subscription_data_1_t *data;
    cJSON *json, *list;

    memset(&sd, 0, sizeof(sd));
    sd.mbs_allowed = true;
    set_id(&sd.mbs_allowed_session_id[0], "000001", "001", "01");
    sd.num_of_mbs_allowed_session_id = 1;
    set_id(&sd.ue_mbs_assistance_info[0], "00000a", "999", "70");
    sd.num_of_ue_mbs_assistance_info = 1;

    data = udr_mbs_subscription_data_1_build(&sd);
    CHECK(data);
    json = data ? OpenAPI_mbs_subscription_data_1_convertToJSON(data) : NULL;
    CHECK(json && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "mbsAllowed")));
    list = json ? cJSON_GetObjectItemCaseSensitive(json, "mbsSessionIdList") : NULL;
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
    CHECK(list && is_tmgi(cJSON_GetArrayItem(list, 0), "000001", "001", "01"));
    list = json ? cJSON_GetObjectItemCaseSensitive(json, "ueMbsAssistanceInfo") : NULL;
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
    CHECK(list && is_tmgi(cJSON_GetArrayItem(list, 0), "00000a", "999", "70"));
    cJSON_Delete(json);
    udr_mbs_subscription_data_1_free(data);
}

/*
 * TS 29.505 V19.6.0 clause 5.2.26.3.1: “If not included, all provisioned data sets shall be returned.”
 */
static void test_6b45069f2105_all_provisioned_data_sets(void)
{
    ogs_subscription_data_t sd;

    memset(&sd, 0, sizeof(sd));
    CHECK(!udr_mbs_subscription_data_provisioned(&sd));

    sd.mbs_allowed = true;
    CHECK(udr_mbs_subscription_data_provisioned(&sd));

    sd.mbs_allowed = false;
    set_id(&sd.mbs_allowed_session_id[0], "000001", "001", "01");
    sd.num_of_mbs_allowed_session_id = 1;
    CHECK(udr_mbs_subscription_data_provisioned(&sd));

    memset(&sd, 0, sizeof(sd));
    set_id(&sd.ue_mbs_assistance_info[0], "00000a", "999", "70");
    sd.num_of_ue_mbs_assistance_info = 1;
    CHECK(udr_mbs_subscription_data_provisioned(&sd));
}

int main(void)
{
    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_FATAL);

    test_mbs_allowed_and_session_ids();
    test_a9dc8787e6f7_ue_mbs_assistance_info();
    test_6b45069f2105_provisioned_data_sets_member();
    test_6b45069f2105_all_provisioned_data_sets();

    ogs_core_terminate();
    printf("udr-mbs-subscription: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
