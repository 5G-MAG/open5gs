/*
 * Unit test of the provisioned parameter data of the UDR (src/udr/pp-data.c): the pp-data resource of the
 * Nudr_DataRepository service, TS 29.505 clause 5.2.14 (GET and PATCH). The UEs and their data are kept in memory here; the
 * database store (assumption A-D9) has the same interface.
 *
 * It backs the cases of card 426 (board 84) about the MBS Session Assistance Information in PpData: 1e57a2f42964 (the
 * attribute mbsAssistanceInfo), 36e261c8f12c (its mbsSessionId) and 5a753e69c674 (its assistanceInfo); 26e08bac20a4 (attribute
 * 5mbsAuthorizationInfo) and 48e1e59a5ffd (its 5mbsSessionIds).
 *
 * Self-contained (its own main): `meson test udr-pp-data`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "pp-data.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static const char *UE1 = "msisdn-41790000001";
static const char *UE2 = "imsi-001010000000002";
static const char *UNKNOWN = "msisdn-41790009999";

static udr_pp_data_store_t *store;
static udr_mbs_group_answer_t answer;
static ogs_sbi_message_t message;

static void call(const char *method, const char *ue_id, const char *body)
{
    udr_mbs_group_answer_clear(&answer);
    memset(&message, 0, sizeof(message));
    message.h.service.name = (char *)"nudr-dr";
    message.h.api.version = (char *)"v1";
    message.h.method = (char *)method;
    message.h.resource.component[0] = (char *)"subscription-data";
    message.h.resource.component[1] = (char *)ue_id;
    message.h.resource.component[2] = (char *)"pp-data";
    udr_pp_data_route(store, &message, body, &answer);
}

static cJSON *content(void)
{
    return answer.content ? cJSON_Parse(answer.content) : NULL;
}

static const char *SESSION = "{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}";

static char *add_info(const char *info_json)
{
    return ogs_msprintf("[{\"op\":\"add\",\"path\":\"/mbsAssistanceInfo\",\"value\":%s}]", info_json);
}

static void patch_ok(const char *ue, const char *info_json)
{
    char *body = add_info(info_json);

    call("PATCH", ue, body);
    ogs_free(body);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
}

/* The PpData that GET gives for the UE (NULL when it is not a 200) */
static cJSON *get(const char *ue)
{
    call("GET", ue, NULL);
    return answer.status == OGS_SBI_HTTP_STATUS_OK ? content() : NULL;
}

/*
 * TS 29.505 V19.6.0 clause 5.2.14.3.1: “Upon success, a response body is returned containing the provisioned data of the GPSI.”
 */
static void test_get(void)
{
    cJSON *data = get(UE1);

    CHECK(cJSON_IsObject(data) && !data->child);        /* a UE without provisioned data: the empty PpData */
    cJSON_Delete(data);

    call("GET", UNKNOWN, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(answer.cause && !strcmp(answer.cause, "USER_NOT_FOUND"));
}

/*
 * Case 1e57a2f42964 (card 426, shall).
 * TS 29.503 V19.7.0 clause 6.5.6.2.2: “When present, this IE contains the MBS Session Assistance Information for a MBS session.”
 * TS 29.505 V19.6.0 clause 5.2.14.3.2: “Upon successful modification there is no body in the response message.”
 */
static void test_1e57a2f42964_mbs_assistance_info_in_pp_data(void)
{
    cJSON *data, *info;
    char *body = ogs_msprintf("{\"mbsSessionId\":%s,\"assistanceInfo\":[\"%s\"]}", SESSION, UE1);

    patch_ok(UE1, body);
    ogs_free(body);
    CHECK(!answer.content);

    data = get(UE1);
    info = data ? cJSON_GetObjectItemCaseSensitive(data, "mbsAssistanceInfo") : NULL;
    CHECK(cJSON_IsObject(info));
    CHECK(info && cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(info, "assistanceInfo")));
    cJSON_Delete(data);

    /* another UE is not touched */
    data = get(UE2);
    CHECK(cJSON_IsObject(data) && !cJSON_GetObjectItemCaseSensitive(data, "mbsAssistanceInfo"));
    cJSON_Delete(data);

    /* the attribute can be replaced and removed */
    body = ogs_msprintf("{\"mbsSessionId\":%s,\"assistanceInfo\":[\"%s\",\"%s\"]}", SESSION, UE1, UE2);
    patch_ok(UE1, body);
    ogs_free(body);
    data = get(UE1);
    info = data ? cJSON_GetObjectItemCaseSensitive(data, "mbsAssistanceInfo") : NULL;
    CHECK(info && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(info, "assistanceInfo")) == 2);
    cJSON_Delete(data);

    call("PATCH", UE1, "[{\"op\":\"remove\",\"path\":\"/mbsAssistanceInfo\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    data = get(UE1);
    CHECK(cJSON_IsObject(data) && !cJSON_GetObjectItemCaseSensitive(data, "mbsAssistanceInfo"));
    cJSON_Delete(data);
}

/*
 * Case 36e261c8f12c (card 426, shall).
 * TS 29.503 V19.7.0 clause 6.5.6.2.27: “The IE shall contain the MBS session id of the MBS session for which the MBS Session Assistance Information is applicable.”
 * TS 29.571 V19.7.0 clause 5.9.4.1: “At least one of the tmgi IE and ssm IE shall be present.”
 * TS 29.505 V19.6.0 clause 5.2.14.3.2: “The request cannot be processed due to semantic errors when trying to process a patch method.”
 */
static void test_36e261c8f12c_mbs_session_id_is_mandatory(void)
{
    char *body = add_info("{\"assistanceInfo\":[\"msisdn-41790000001\"]}");
    cJSON *data;

    call("PATCH", UE1, body);
    ogs_free(body);
    CHECK(answer.status == UDR_PP_DATA_STATUS_UNPROCESSABLE);
    CHECK(answer.cause && !strcmp(answer.cause, "UNPROCESSABLE_REQUEST"));
    data = get(UE1);
    CHECK(cJSON_IsObject(data) && !cJSON_GetObjectItemCaseSensitive(data, "mbsAssistanceInfo"));
    cJSON_Delete(data);

    /* an MBS session id that is not one */
    body = add_info("{\"mbsSessionId\":\"x\"}");
    call("PATCH", UE1, body);
    ogs_free(body);
    CHECK(answer.status == UDR_PP_DATA_STATUS_UNPROCESSABLE);

    /* an MBS session id with neither a TMGI nor an SSM */
    body = add_info("{\"mbsSessionId\":{}}");
    call("PATCH", UE1, body);
    ogs_free(body);
    CHECK(answer.status == UDR_PP_DATA_STATUS_UNPROCESSABLE);
    data = get(UE1);
    CHECK(cJSON_IsObject(data) && !cJSON_GetObjectItemCaseSensitive(data, "mbsAssistanceInfo"));
    cJSON_Delete(data);
}

/*
 * Case 5a753e69c674 (card 426, shall for the list when it is present).
 * TS 29.503 V19.7.0 clause 6.5.6.2.27: “The IE shall be present to contain a list of UEs eligible for MBS Session assistance for the MBS session except for the case when all UEs in the external group are eligible for MBS Session assistance.”
 */
static void test_5a753e69c674_assistance_info_is_a_list_of_gpsis(void)
{
    char *body;
    cJSON *data, *info;

    /* a list of one or more GPSIs; without it the whole group is meant, which a PpData can say */
    body = ogs_msprintf("{\"mbsSessionId\":%s}", SESSION);
    patch_ok(UE2, body);
    ogs_free(body);
    data = get(UE2);
    info = data ? cJSON_GetObjectItemCaseSensitive(data, "mbsAssistanceInfo") : NULL;
    CHECK(info && !cJSON_GetObjectItemCaseSensitive(info, "assistanceInfo"));
    cJSON_Delete(data);

    /* the list is 1..N: an empty list, a list of what is not a string */
    body = ogs_msprintf("{\"mbsSessionId\":%s,\"assistanceInfo\":[]}", SESSION);
    call("PATCH", UE2, "[]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);        /* array(PatchItem) is 1..N */
    {
        char *b = add_info(body);
        call("PATCH", UE2, b);
        ogs_free(b);
    }
    CHECK(answer.status == UDR_PP_DATA_STATUS_UNPROCESSABLE);
    ogs_free(body);

    body = ogs_msprintf("{\"mbsSessionId\":%s,\"assistanceInfo\":[1,2]}", SESSION);
    {
        char *b = add_info(body);
        call("PATCH", UE2, b);
        ogs_free(b);
    }
    CHECK(answer.status == UDR_PP_DATA_STATUS_UNPROCESSABLE);
    ogs_free(body);
}

/*
 * Cases 26e08bac20a4 (card 422, shall: the attribute 5mbsAuthorizationInfo) and 48e1e59a5ffd (shall: its 5mbsSessionIds, 1..N).
 * TS 29.503 V19.7.0 clause 6.5.6.2.2: “When present, this IE shall include the 5MBS Session Authorization Information as specified in TS 23.247 [59]”
 * TS 29.503 V19.7.0 clause 6.5.6.2.22: “5MBS Session Identifiers (TMGI or SSM)”
 */
static void test_26e08bac20a4_48e1e59a5ffd_5mbs_authorization_info(void)
{
    cJSON *data, *info, *ids;
    char *body = ogs_msprintf("[{\"op\":\"add\",\"path\":\"/5mbsAuthorizationInfo\",\"value\":{\"5mbsSessionIds\":[%s]}}]", SESSION);

    call("PATCH", UE1, body);
    ogs_free(body);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    data = get(UE1);
    info = data ? cJSON_GetObjectItemCaseSensitive(data, "5mbsAuthorizationInfo") : NULL;
    ids = info ? cJSON_GetObjectItemCaseSensitive(info, "5mbsSessionIds") : NULL;
    CHECK(cJSON_IsArray(ids) && cJSON_GetArraySize(ids) == 1);
    cJSON_Delete(data);

    /* the list is mandatory and 1..N, each member has a TMGI or an SSM */
    call("PATCH", UE2, "[{\"op\":\"add\",\"path\":\"/5mbsAuthorizationInfo\",\"value\":{}}]");
    CHECK(answer.status == UDR_PP_DATA_STATUS_UNPROCESSABLE);
    call("PATCH", UE2, "[{\"op\":\"add\",\"path\":\"/5mbsAuthorizationInfo\",\"value\":{\"5mbsSessionIds\":[]}}]");
    CHECK(answer.status == UDR_PP_DATA_STATUS_UNPROCESSABLE);
    call("PATCH", UE2, "[{\"op\":\"add\",\"path\":\"/5mbsAuthorizationInfo\",\"value\":{\"5mbsSessionIds\":[{}]}}]");
    CHECK(answer.status == UDR_PP_DATA_STATUS_UNPROCESSABLE);
    call("PATCH", UE2, "[{\"op\":\"add\",\"path\":\"/5mbsAuthorizationInfo\",\"value\":{\"5mbsSessionIds\":[\"x\"]}}]");
    CHECK(answer.status == UDR_PP_DATA_STATUS_UNPROCESSABLE);
    data = get(UE2);
    CHECK(cJSON_IsObject(data) && !cJSON_GetObjectItemCaseSensitive(data, "5mbsAuthorizationInfo"));
    cJSON_Delete(data);

    call("PATCH", UE1, "[{\"op\":\"remove\",\"path\":\"/5mbsAuthorizationInfo\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    data = get(UE1);
    CHECK(cJSON_IsObject(data) && !cJSON_GetObjectItemCaseSensitive(data, "5mbsAuthorizationInfo"));
    cJSON_Delete(data);
}

/* The patch is applied as a whole or not at all; what is not a patch, or not an operation of one, is refused */
static void test_patch_is_all_or_nothing_and_checked(void)
{
    cJSON *data;
    char *body = ogs_msprintf("[{\"op\":\"add\",\"path\":\"/mbsAssistanceInfo\",\"value\":{\"mbsSessionId\":%s}},"
            "{\"op\":\"replace\",\"path\":\"/stnSr\",\"value\":\"x\"}]", SESSION);

    call("PATCH", UE1, "[{\"op\":\"remove\",\"path\":\"/mbsAssistanceInfo\"}]");
    call("PATCH", UE1, body);
    ogs_free(body);
    CHECK(answer.status == UDR_PP_DATA_STATUS_UNPROCESSABLE);   /* replace of a member that is not there */
    data = get(UE1);
    CHECK(cJSON_IsObject(data) && !cJSON_GetObjectItemCaseSensitive(data, "mbsAssistanceInfo"));
    cJSON_Delete(data);

    call("PATCH", UE1, "{\"op\":\"add\"}");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    call("PATCH", UE1, "not json");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    call("PATCH", UE1, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    call("PATCH", UE1, "[{\"op\":\"move\",\"from\":\"/a\",\"path\":\"/b\"}]");
    CHECK(answer.status == UDR_PP_DATA_STATUS_UNPROCESSABLE);
    call("PATCH", UNKNOWN, "[{\"op\":\"remove\",\"path\":\"/mbsAssistanceInfo\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    call("PUT", UE1, "{}");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED);
    call("DELETE", UE1, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED);
}

/* The request as the SBI server hands it to the UDR: read by the sbi library (ogs_sbi_parse_request()), the body kept as it came */
static void test_the_requests_are_read_by_the_sbi_library(void)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_sbi_message_t parsed;
    char *body = add_info("{\"mbsSessionId\":" "{\"tmgi\":{\"mbsServiceId\":\"000002\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}}");
    cJSON *data;

    request->h.method = ogs_strdup("PATCH");
    request->h.uri = ogs_strdup("/nudr-dr/v1/subscription-data/msisdn-41790000001/pp-data");
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_PATCH_TYPE);
    request->http.content = ogs_strdup(body);
    request->http.content_length = strlen(body);
    memset(&parsed, 0, sizeof(parsed));
    CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
    CHECK(parsed.h.service.name && !strcmp("nudr-dr", parsed.h.service.name));
    CHECK(parsed.h.resource.component[0] && !strcmp("subscription-data", parsed.h.resource.component[0]));
    CHECK(parsed.h.resource.component[1] && !strcmp(UE1, parsed.h.resource.component[1]));
    CHECK(parsed.h.resource.component[2] && !strcmp("pp-data", parsed.h.resource.component[2]));
    udr_mbs_group_answer_clear(&answer);
    udr_pp_data_route(store, &parsed, request->http.content, &answer);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);
    ogs_free(body);

    data = get(UE1);
    CHECK(cJSON_IsObject(data) && cJSON_GetObjectItemCaseSensitive(data, "mbsAssistanceInfo"));
    cJSON_Delete(data);
    call("PATCH", UE1, "[{\"op\":\"remove\",\"path\":\"/mbsAssistanceInfo\"}]");
}

int main(void)
{
    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_FATAL);
    ogs_sbi_message_init(8, 8);

    store = udr_pp_data_store_memory();
    CHECK(store);
    if (store) {
        udr_pp_data_store_memory_add_ue(store, UE1);
        udr_pp_data_store_memory_add_ue(store, UE2);

        test_get();
        test_1e57a2f42964_mbs_assistance_info_in_pp_data();
        test_36e261c8f12c_mbs_session_id_is_mandatory();
        test_5a753e69c674_assistance_info_is_a_list_of_gpsis();
        test_26e08bac20a4_48e1e59a5ffd_5mbs_authorization_info();
        test_patch_is_all_or_nothing_and_checked();
        test_the_requests_are_read_by_the_sbi_library();
        udr_pp_data_store_memory_final(store);
    }

    udr_mbs_group_answer_clear(&answer);
    ogs_sbi_message_final();
    ogs_core_terminate();
    printf("udr-pp-data: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
