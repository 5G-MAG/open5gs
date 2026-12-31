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
static void test_6af983d2bb41_870b601d7317_mbs_allowed_and_session_ids(void)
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

/* The MbsrOperationAllowed that the record gives, as the JSON that goes on the SBI (NULL when none is given) */
static cJSON *mbsr(const char *json)
{
    OpenAPI_mbsr_operation_allowed_t *data = udr_mbsr_operation_allowed_build("imsi-001010000000001", json);
    cJSON *out = data ? OpenAPI_mbsr_operation_allowed_convertToJSON(data) : NULL;

    if (data)
        OpenAPI_mbsr_operation_allowed_free(data);
    return out;
}

static const char *TAI = "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000001\"}";
static const char *WINDOW = "{\"startTime\":\"2026-12-24T00:00:00Z\",\"endTime\":\"2026-12-25T00:00:00Z\"}";

static char *allowed_with(const char *location, const char *time)
{
    char *l = location ? ogs_msprintf(",\"mbsrLocationInfo\":%s", location) : ogs_strdup("");
    char *t = time ? ogs_msprintf(",\"mbsrTimeInfo\":%s", time) : ogs_strdup("");
    char *json = ogs_msprintf("{\"mbsrOperationAllowedInd\":true%s%s}", l, t);

    ogs_free(l);
    ogs_free(t);
    return json;
}

/*
 * Cases bee19f397abe and e1785ed48e2b (card 426, shall for the indication).
 * TS 29.503 V19.7.0 clause 6.1.6.2.4: “Indicates whether the UE is allowed for MBSR operation (i.e. to operate as MBSR) as specified in clause 5.35A.4 of TS 23.501 [2], optionally, with corresponding location and time period.”
 * TS 29.503 V19.7.0 clause 6.1.6.2.103: “This IE shall be present if the UE is allowed for MBSR operation. It may be present otherwise.”
 */
static void test_bee19f397abe_e1785ed48e2b_mbsr_operation_allowed(void)
{
    cJSON *out;

    out = mbsr("{\"mbsrOperationAllowedInd\":true}");
    CHECK(out);
    CHECK(out && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(out, "mbsrOperationAllowedInd")));
    CHECK(out && !cJSON_GetObjectItemCaseSensitive(out, "mbsrLocationInfo"));
    CHECK(out && !cJSON_GetObjectItemCaseSensitive(out, "mbsrTimeInfo"));
    cJSON_Delete(out);

    /* the indication may say that the UE is not allowed */
    out = mbsr("{\"mbsrOperationAllowedInd\":false}");
    CHECK(out && cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(out, "mbsrOperationAllowedInd")));
    cJSON_Delete(out);

    /* no data, no text, or text that is not an MbsrOperationAllowed: nothing is given, and so no MBSR operation */
    CHECK(!mbsr(NULL));
    CHECK(!mbsr(""));
    CHECK(!mbsr("not json"));
    CHECK(!mbsr("[1,2]"));
    CHECK(!mbsr("{\"mbsrOperationAllowedInd\":\"yes\"}"));
}

/*
 * Cases f09606f43062 and 0699adc02ddd (card 426, may and shall).
 * TS 29.503 V19.7.0 clause 6.1.6.2.103: “This IE may be present when MBSR operation is allowed. When present, this IE indicates MBSR operation is restricted within the location provided (see TS 23.502 [3] clause 5.2.3.3.1).”
 * TS 29.503 V19.7.0 clause 6.1.6.2.109: “mbsrLocation shall be present if and only if mbsrLocationAreas is absent.”
 * TS 29.503 V19.7.0 clause 6.1.6.2.109: “mbsrLocationAreas shall be present if and only if mbsrLocation is absent.”
 */
static void test_f09606f43062_0699adc02ddd_mbsr_location(void)
{
    char *json;
    cJSON *out, *info, *list;

    /* a list of TAIs */
    json = allowed_with("{\"mbsrLocation\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000001\"},"
            "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000002\"}]}", NULL);
    out = mbsr(json);
    ogs_free(json);
    info = out ? cJSON_GetObjectItemCaseSensitive(out, "mbsrLocationInfo") : NULL;
    list = info ? cJSON_GetObjectItemCaseSensitive(info, "mbsrLocation") : NULL;
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 2);
    CHECK(info && !cJSON_GetObjectItemCaseSensitive(info, "mbsrLocationAreas"));
    cJSON_Delete(out);

    /* a list of area codes */
    json = allowed_with("{\"mbsrLocationAreas\":[\"area-1\",\"area-2\"]}", NULL);
    out = mbsr(json);
    ogs_free(json);
    info = out ? cJSON_GetObjectItemCaseSensitive(out, "mbsrLocationInfo") : NULL;
    list = info ? cJSON_GetObjectItemCaseSensitive(info, "mbsrLocationAreas") : NULL;
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 2);
    CHECK(info && !cJSON_GetObjectItemCaseSensitive(info, "mbsrLocation"));
    cJSON_Delete(out);

    /* both: not valid, so the UE is not given MBSR operation (it is not given a wider area than the operator meant) */
    json = ogs_msprintf("{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocation\":[%s],\"mbsrLocationAreas\":[\"area-1\"]}}", TAI);
    CHECK(!mbsr(json));
    ogs_free(json);

    /* neither */
    json = allowed_with("{}", NULL);
    CHECK(!mbsr(json));
    ogs_free(json);

    /* an empty list is not a list of 1..N */
    json = allowed_with("{\"mbsrLocation\":[]}", NULL);
    CHECK(!mbsr(json));
    ogs_free(json);
    json = allowed_with("{\"mbsrLocationAreas\":[]}", NULL);
    CHECK(!mbsr(json));
    ogs_free(json);

    /* a restriction is given only when the UE is allowed */
    json = ogs_msprintf("{\"mbsrOperationAllowedInd\":false,\"mbsrLocationInfo\":{\"mbsrLocation\":[%s]}}", TAI);
    out = mbsr(json);
    ogs_free(json);
    CHECK(out && cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(out, "mbsrOperationAllowedInd")));
    CHECK(out && !cJSON_GetObjectItemCaseSensitive(out, "mbsrLocationInfo"));
    cJSON_Delete(out);
}

/*
 * Cases 354b5c1b5e5d, c00e023bf5cd and 1a39798c7aaf (card 426, may).
 * TS 29.503 V19.7.0 clause 6.1.6.2.103: “This IE may be present when MBSR operation is allowed. When present, this IE indicates MBSR operation is restricted within the time provided (see TS 23.502 [3] clause 5.2.3.3.1).”
 * TS 29.503 V19.7.0 clause 6.1.6.2.110: “When present, this IE indicates the starting time and ending time for MBSR operation.”
 * TS 29.503 V19.7.0 clause 6.1.6.2.110: “When present, this IE indicates the recurring time period for MBSR operation.”
 */
static void test_354b5c1b5e5d_c00e023bf5cd_1a39798c7aaf_mbsr_time(void)
{
    char *time, *json;
    cJSON *out, *info, *list;

    time = ogs_msprintf("{\"mbsrTimeWindow\":[%s,%s],\"mbsrRecurTime\":[{\"recurTimeWindow\":%s,\"recurType\":\"DAILY\"}]}",
            WINDOW, WINDOW, WINDOW);
    json = allowed_with(NULL, time);
    out = mbsr(json);
    ogs_free(json);
    ogs_free(time);
    info = out ? cJSON_GetObjectItemCaseSensitive(out, "mbsrTimeInfo") : NULL;
    CHECK(cJSON_IsObject(info));
    list = info ? cJSON_GetObjectItemCaseSensitive(info, "mbsrTimeWindow") : NULL;
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 2);
    list = info ? cJSON_GetObjectItemCaseSensitive(info, "mbsrRecurTime") : NULL;
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
    cJSON_Delete(out);

    /* each of the two is optional */
    time = ogs_msprintf("{\"mbsrTimeWindow\":[%s]}", WINDOW);
    json = allowed_with(NULL, time);
    out = mbsr(json);
    ogs_free(json);
    ogs_free(time);
    info = out ? cJSON_GetObjectItemCaseSensitive(out, "mbsrTimeInfo") : NULL;
    CHECK(info && cJSON_GetObjectItemCaseSensitive(info, "mbsrTimeWindow"));
    CHECK(info && !cJSON_GetObjectItemCaseSensitive(info, "mbsrRecurTime"));
    cJSON_Delete(out);

    /* empty lists are not 1..N */
    json = allowed_with(NULL, "{\"mbsrTimeWindow\":[]}");
    CHECK(!mbsr(json));
    ogs_free(json);
    json = allowed_with(NULL, "{\"mbsrRecurTime\":[]}");
    CHECK(!mbsr(json));
    ogs_free(json);

    /* a time restriction is given only when the UE is allowed */
    time = ogs_msprintf("{\"mbsrOperationAllowedInd\":false,\"mbsrTimeInfo\":{\"mbsrTimeWindow\":[%s]}}", WINDOW);
    out = mbsr(time);
    ogs_free(time);
    CHECK(out && !cJSON_GetObjectItemCaseSensitive(out, "mbsrTimeInfo"));
    cJSON_Delete(out);

    /* both restrictions together */
    time = ogs_msprintf("{\"mbsrTimeWindow\":[%s]}", WINDOW);
    json = allowed_with("{\"mbsrLocationAreas\":[\"area-1\"]}", time);
    out = mbsr(json);
    ogs_free(json);
    ogs_free(time);
    CHECK(out && cJSON_GetObjectItemCaseSensitive(out, "mbsrLocationInfo"));
    CHECK(out && cJSON_GetObjectItemCaseSensitive(out, "mbsrTimeInfo"));
    cJSON_Delete(out);
}

/* A record of the UE whose GPSI is msisdn-41790000001, with the PpData that is in its subscriber document */
static void record_with_pp_data(ogs_subscription_data_t *sd, const char *pp_data)
{
    memset(sd, 0, sizeof(*sd));
    sd->num_of_msisdn = 1;
    ogs_cpystrn(sd->msisdn[0].bcd, "41790000001", sizeof(sd->msisdn[0].bcd));
    sd->pp_data = (char *)pp_data;
}

/* The ueMbsAssistanceInfo of the 5MBS subscription data of the record, as a JSON array (NULL when there is none) */
static cJSON *assistance_of(ogs_subscription_data_t *sd)
{
    OpenAPI_mbs_subscription_data_t *data = udr_mbs_subscription_data_build(sd);
    cJSON *json = data ? OpenAPI_mbs_subscription_data_convertToJSON(data) : NULL;
    cJSON *list = json ? cJSON_DetachItemFromObjectCaseSensitive(json, "ueMbsAssistanceInfo") : NULL;

    cJSON_Delete(json);
    udr_mbs_subscription_data_free(data);
    return list;
}

#define SESSION_A "{\"tmgi\":{\"mbsServiceId\":\"00000a\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}"

/*
 * Cases 1e57a2f42964 and 5a753e69c674: the assistance that was provisioned in the PpData of the UE is part of its MBS
 * subscription data.
 * TS 23.247 V19.3.0 clause 7.2.9: “If the AF is authorised by the UDM to provision the UE list MBS Assistance information, the UDM resolves the GPSI to SUPI, and requests to create, update or delete the provisioned UE list MBS Assistance information as part of the MBS subscription data for each SUPI.”
 * TS 29.503 V19.7.0 clause 6.5.6.2.27: “The IE shall be present to contain a list of UEs eligible for MBS Session assistance for the MBS session except for the case when all UEs in the external group are eligible for MBS Session assistance.”
 */
static void test_ue_mbs_assistance_info_follows_the_pp_data(void)
{
    ogs_subscription_data_t sd;
    cJSON *list;

    /* the UE is in the list of the PpData */
    record_with_pp_data(&sd, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION_A ",\"assistanceInfo\":[\"msisdn-41790000009\",\"msisdn-41790000001\"]}}");
    list = assistance_of(&sd);
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
    CHECK(list && is_tmgi(cJSON_GetArrayItem(list, 0), "00000a", "999", "70"));
    cJSON_Delete(list);

    /* another UE is the one in the list: the session is not given for this UE */
    record_with_pp_data(&sd, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION_A ",\"assistanceInfo\":[\"msisdn-41790000009\"]}}");
    list = assistance_of(&sd);
    CHECK(!list);

    /* no list: all the UEs of the group that the data is provisioned for are eligible, this one too */
    record_with_pp_data(&sd, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION_A "}}");
    list = assistance_of(&sd);
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
    cJSON_Delete(list);

    /* a session that the subscriber document lists as well is given once */
    record_with_pp_data(&sd, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION_A "}}");
    set_id(&sd.ue_mbs_assistance_info[0], "00000a", "999", "70");
    set_id(&sd.ue_mbs_assistance_info[1], "00000b", "999", "70");
    sd.num_of_ue_mbs_assistance_info = 2;
    list = assistance_of(&sd);
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 2);
    cJSON_Delete(list);

    /* no PpData, a PpData without the attribute, a PpData that is not JSON: what the record lists, nothing else */
    record_with_pp_data(&sd, NULL);
    CHECK(!assistance_of(&sd));
    record_with_pp_data(&sd, "{\"stnSr\":\"x\"}");
    CHECK(!assistance_of(&sd));
    record_with_pp_data(&sd, "not json");
    CHECK(!assistance_of(&sd));
}

/* The mbsSessionIdList of the 5MBS subscription data of the record, as a JSON array (NULL when there is none) */
static cJSON *allowed_sessions_of(ogs_subscription_data_t *sd)
{
    OpenAPI_mbs_subscription_data_t *data = udr_mbs_subscription_data_build(sd);
    cJSON *json = data ? OpenAPI_mbs_subscription_data_convertToJSON(data) : NULL;
    cJSON *list = json ? cJSON_DetachItemFromObjectCaseSensitive(json, "mbsSessionIdList") : NULL;

    cJSON_Delete(json);
    udr_mbs_subscription_data_free(data);
    return list;
}

/*
 * Cases 26e08bac20a4 and 48e1e59a5ffd: the MBS Session Authorization information that was provisioned in the PpData of the UE
 * is part of its MBS subscription data (the sessions that the UE is allowed to join).
 * TS 23.247 V19.3.0 clause 7.2.9: “If the AF is authorised by the UDM to provision the MBS Session Authorization information, the UDM resolves the GPSI of each MBS session group member to SUPI, and requests to create, update or delete the provisioned MBS Session Authorization information as part of the MBS subscription data for each SUPI via Nudr_DM_Create/Update/Delete Request message, and the message includes the provisioned MBS Session Authorization information.”
 * TS 29.503 V19.7.0 clause 6.1.6.2.84: “If present, this IE identifies the MBS Session(s) that the UE is allowed to join.”
 */
static void test_mbs_session_id_list_follows_the_pp_data(void)
{
    ogs_subscription_data_t sd;
    cJSON *list;

    record_with_pp_data(&sd, "{\"5mbsAuthorizationInfo\":{\"5mbsSessionIds\":[" SESSION_A "]}}");
    sd.mbs_allowed = true;
    list = allowed_sessions_of(&sd);
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
    CHECK(list && is_tmgi(cJSON_GetArrayItem(list, 0), "00000a", "999", "70"));
    cJSON_Delete(list);

    /* a session that the subscriber document lists as well is given once, the other one is added */
    record_with_pp_data(&sd, "{\"5mbsAuthorizationInfo\":{\"5mbsSessionIds\":[" SESSION_A "]}}");
    sd.mbs_allowed = true;
    set_id(&sd.mbs_allowed_session_id[0], "00000a", "999", "70");
    set_id(&sd.mbs_allowed_session_id[1], "00000b", "999", "70");
    sd.num_of_mbs_allowed_session_id = 2;
    list = allowed_sessions_of(&sd);
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 2);
    cJSON_Delete(list);

    /* no PpData, a PpData without the attribute, a PpData that is not JSON: what the record lists, nothing else */
    record_with_pp_data(&sd, NULL);
    CHECK(!allowed_sessions_of(&sd));
    record_with_pp_data(&sd, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION_A "}}");
    CHECK(!allowed_sessions_of(&sd));
    record_with_pp_data(&sd, "not json");
    CHECK(!allowed_sessions_of(&sd));
}

int main(void)
{
    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_FATAL);

    test_6af983d2bb41_870b601d7317_mbs_allowed_and_session_ids();
    test_a9dc8787e6f7_ue_mbs_assistance_info();
    test_6b45069f2105_provisioned_data_sets_member();
    test_6b45069f2105_all_provisioned_data_sets();
    test_bee19f397abe_e1785ed48e2b_mbsr_operation_allowed();
    test_f09606f43062_0699adc02ddd_mbsr_location();
    test_354b5c1b5e5d_c00e023bf5cd_1a39798c7aaf_mbsr_time();
    test_ue_mbs_assistance_info_follows_the_pp_data();
    test_mbs_session_id_list_follows_the_pp_data();

    ogs_core_terminate();
    printf("udr-mbs-subscription: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
