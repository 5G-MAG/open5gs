/*
 * Unit test of the update of the provisioned parameter data of the UDM (src/udm/pp-data.c): the Nudm_ParameterProvision resource
 * .../nudm-pp/v1/{ueId}/pp-data of TS 29.503 clauses 5.6.2.2.2 and 6.5.3.2.3.1, for the attributes mbsAssistanceInfo and
 * 5mbsAuthorizationInfo of PpData. The checks of a request, the requests that the UDM makes to the pp-data of each UE at the UDR
 * and the answer from the responses of the UDR are tested as functions on strings; the SBI glue (src/udm/mbs-group-handler.c)
 * only moves them between the streams.
 *
 * Cases of board 84 (card 426 unless noted): 1e57a2f42964 (attribute mbsAssistanceInfo), 36e261c8f12c (its mbsSessionId),
 * 5a753e69c674 (its assistanceInfo); card 422: 26e08bac20a4 (attribute 5mbsAuthorizationInfo), 48e1e59a5ffd (its 5mbsSessionIds).
 *
 * Self-contained (its own main): `meson test udm-pp-data`.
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

#define CHECK_STR(expected, actual) do { \
    const char *a_ = (actual); \
    checks++; \
    if (!a_ || strcmp((expected), a_) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", \
                __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
} while (0)

static const char *MERGE = "application/merge-patch+json";
static const char *UE1 = "msisdn-41790000001";
static const char *UE2 = "msisdn-41790000002";
static const char *UE3 = "msisdn-41790000003";
static const char *GROUP = "extgroupid-1001@example.com";
#define SESSION "{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}"

static udm_mbs_group_config_t config;
static udm_pp_data_plan_t plan;
static udm_mbs_group_answer_t answer;

static bool request(const char *method, const char *ue, const char *content_type, const char *body, const char *af)
{
    udm_pp_data_plan_clear(&plan);
    udm_mbs_group_answer_clear(&answer);
    return udm_pp_data_request(&config, method, ue, content_type, body, af, &plan, &answer);
}

static bool patch_request(const char *ue, const char *body)
{
    return request("PATCH", ue, MERGE, body, NULL);
}

/* the request is refused with the status and the cause (and the first invalid parameter, when it is given) */
static bool refused(int status, const char *cause, const char *param)
{
    return answer.status == status &&
            (cause ? answer.cause && !strcmp(answer.cause, cause) : true) &&
            (param ? answer.invalid_param && !strcmp(answer.invalid_param, param) : true);
}

/* the op, path and (when given) the value of the JSON Patch of the item, as one string "op path" */
static char *item_summary(int i)
{
    cJSON *patch = plan.num_of_items > i ? cJSON_Parse(plan.items[i].patch) : NULL, *op, *op_name, *path;
    char *summary = NULL;

    op = patch ? cJSON_GetArrayItem(patch, 0) : NULL;
    op_name = op ? cJSON_GetObjectItemCaseSensitive(op, "op") : NULL;
    path = op ? cJSON_GetObjectItemCaseSensitive(op, "path") : NULL;
    if (cJSON_IsString(op_name) && cJSON_IsString(path) && cJSON_GetArraySize(patch) == 1)
        summary = ogs_msprintf("%s %s %s", plan.items[i].ue_id, op_name->valuestring, path->valuestring);
    cJSON_Delete(patch);
    return summary;
}

static bool item_is(int i, const char *expected)
{
    char *summary = item_summary(i);
    bool same = summary && !strcmp(summary, expected);

    if (summary) ogs_free(summary);
    return same;
}

static void config_add_af(const char *af)
{
    config.allowed_af = ogs_realloc(config.allowed_af, (config.num_of_allowed_af + 1) * sizeof(char *));
    config.allowed_af[config.num_of_allowed_af++] = ogs_strdup(af);
}

/* the response of the UDR (the status) goes through the step, and the next action is the one that is expected */
static bool step_update(int nudr_status, udm_pp_data_action_e expected)
{
    udm_mbs_group_answer_clear(&answer);
    return udm_pp_data_updated(&plan, nudr_status, NULL, &answer) == expected;
}

/*
 * Case 1e57a2f42964.
 * TS 29.503 V19.7.0 clause 6.5.6.2.2: “When present, this IE contains the MBS Session Assistance Information for a MBS session.”
 * TS 29.503 V19.7.0 clause 6.5.3.2.3.1: “Upon success, an empty response body shall be returned.”
 */
static void test_1e57a2f42964_the_update_of_a_ue(void)
{
    udm_pp_data_action_e action;
    cJSON *patch, *op, *value;

    CHECK(patch_request(UE1, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION ",\"assistanceInfo\":[\"msisdn-41790000001\"]}}"));
    CHECK(plan.ue_id && !plan.group_id);
    udm_mbs_group_answer_clear(&answer);
    action = udm_pp_data_first(&plan, &answer);
    CHECK(action == UDM_PP_DATA_UPDATE);
    CHECK_STR(UE1, udm_pp_data_item_ue_id(&plan));
    patch = udm_pp_data_item_patch(&plan) ? cJSON_Parse(udm_pp_data_item_patch(&plan)) : NULL;
    op = patch ? cJSON_GetArrayItem(patch, 0) : NULL;
    value = op ? cJSON_GetObjectItemCaseSensitive(op, "value") : NULL;
    CHECK(cJSON_IsArray(patch) && cJSON_GetArraySize(patch) == 1);
    CHECK(item_is(0, "msisdn-41790000001 add /mbsAssistanceInfo"));
    CHECK(cJSON_IsObject(value) && cJSON_GetObjectItemCaseSensitive(value, "mbsSessionId") &&
            cJSON_GetObjectItemCaseSensitive(value, "assistanceInfo"));
    cJSON_Delete(patch);

    /* the update is done: an empty 204 */
    CHECK(step_update(OGS_SBI_HTTP_STATUS_NO_CONTENT, UDM_PP_DATA_ANSWER));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && !answer.content);
    CHECK(udm_pp_data_item_ue_id(&plan) == NULL);

    /* a null removes the attribute; the removal of what the UE does not have is no failure */
    CHECK(patch_request(UE1, "{\"mbsAssistanceInfo\":null}"));
    udm_mbs_group_answer_clear(&answer);
    CHECK(udm_pp_data_first(&plan, &answer) == UDM_PP_DATA_UPDATE);
    CHECK(item_is(0, "msisdn-41790000001 remove /mbsAssistanceInfo"));
    CHECK(step_update(422, UDM_PP_DATA_ANSWER));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);

    /* the same 422 for an add is a failure of the UDM, not of the request */
    CHECK(patch_request(UE1, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION "}}"));
    udm_mbs_group_answer_clear(&answer);
    CHECK(udm_pp_data_first(&plan, &answer) == UDM_PP_DATA_UPDATE);
    CHECK(step_update(422, UDM_PP_DATA_ANSWER));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
}

/*
 * Case 36e261c8f12c.
 * TS 29.503 V19.7.0 clause 6.5.6.2.27: “The IE shall contain the MBS session id of the MBS session for which the MBS Session Assistance Information is applicable.”
 * TS 29.571 V19.7.0 clause 5.9.4.1: “At least one of the tmgi IE and ssm IE shall be present.”
 */
static void test_36e261c8f12c_mbs_session_id(void)
{
    CHECK(!patch_request(UE1, "{\"mbsAssistanceInfo\":{\"assistanceInfo\":[\"msisdn-41790000001\"]}}"));
    CHECK(refused(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_MISSING", "/mbsAssistanceInfo/mbsSessionId"));
    CHECK(!patch_request(UE1, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":{}}}"));
    CHECK(refused(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_INCORRECT", "/mbsAssistanceInfo/mbsSessionId"));
    CHECK(!patch_request(UE1, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":\"x\"}}"));
    CHECK(refused(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_INCORRECT", "/mbsAssistanceInfo/mbsSessionId"));
    CHECK(!patch_request(UE1, "{\"mbsAssistanceInfo\":\"x\"}"));
    CHECK(refused(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_INCORRECT", "/mbsAssistanceInfo"));
    CHECK(patch_request(UE1, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":{\"ssm\":{\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}}}"));
}

/*
 * Case 5a753e69c674.
 * TS 29.503 V19.7.0 clause 6.5.6.2.27: “The IE shall be present to contain a list of UEs eligible for MBS Session assistance for the MBS session except for the case when all UEs in the external group are eligible for MBS Session assistance.”
 */
static void test_5a753e69c674_assistance_info(void)
{
    CHECK(!patch_request(UE1, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION ",\"assistanceInfo\":[]}}"));
    CHECK(refused(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "OPTIONAL_IE_INCORRECT", "/mbsAssistanceInfo/assistanceInfo"));
    CHECK(!patch_request(UE1, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION ",\"assistanceInfo\":[1]}}"));
    CHECK(refused(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "OPTIONAL_IE_INCORRECT", "/mbsAssistanceInfo/assistanceInfo"));
    /* a GPSI goes into the path of the request to the UDR: nothing in it changes the path */
    CHECK(!patch_request(UE1, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION ",\"assistanceInfo\":[\"msisdn-1/../x\"]}}"));
    CHECK(refused(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "OPTIONAL_IE_INCORRECT", NULL));
    CHECK(!patch_request(UE1, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION ",\"assistanceInfo\":[\"\"]}}"));

    /* a group with a list: the UEs of the list, not all the members (the group is read first, it shall be selected) */
    CHECK(patch_request(GROUP, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION ",\"assistanceInfo\":[\"msisdn-41790000001\",\"msisdn-41790000003\"]}}"));
    CHECK(plan.group_id && !plan.ue_id);
    udm_mbs_group_answer_clear(&answer);
    CHECK(udm_pp_data_first(&plan, &answer) == UDM_PP_DATA_READ_GROUP);
    CHECK(udm_pp_data_group_read(&plan, OGS_SBI_HTTP_STATUS_OK,
                "{\"multicastGroupMemb\":[\"msisdn-41790000001\",\"msisdn-41790000002\",\"msisdn-41790000003\"],\"internalGroupIdentifier\":\"x\"}",
                &answer) == UDM_PP_DATA_UPDATE);
    CHECK(plan.num_of_items == 2);
    CHECK(item_is(0, "msisdn-41790000001 add /mbsAssistanceInfo"));
    CHECK(item_is(1, "msisdn-41790000003 add /mbsAssistanceInfo"));
    CHECK(step_update(OGS_SBI_HTTP_STATUS_NO_CONTENT, UDM_PP_DATA_UPDATE));
    CHECK_STR(UE3, udm_pp_data_item_ue_id(&plan));
    CHECK(step_update(OGS_SBI_HTTP_STATUS_NO_CONTENT, UDM_PP_DATA_ANSWER));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);

    /* a group without the list: all the UEs of the group, whatever the members are */
    CHECK(patch_request(GROUP, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION "}}"));
    udm_mbs_group_answer_clear(&answer);
    CHECK(udm_pp_data_first(&plan, &answer) == UDM_PP_DATA_READ_GROUP);
    CHECK(udm_pp_data_group_read(&plan, OGS_SBI_HTTP_STATUS_OK,
                "{\"multicastGroupMemb\":[\"msisdn-41790000001\",\"msisdn-41790000002\"]}", &answer) == UDM_PP_DATA_UPDATE);
    CHECK(plan.num_of_items == 2);
    CHECK(item_is(0, "msisdn-41790000001 add /mbsAssistanceInfo"));
    CHECK(item_is(1, "msisdn-41790000002 add /mbsAssistanceInfo"));
}

/*
 * Cases 26e08bac20a4 and 48e1e59a5ffd.
 * TS 29.503 V19.7.0 clause 6.5.6.2.2: “When present, this IE shall include the 5MBS Session Authorization Information as specified in TS 23.247 [59]”
 * TS 29.503 V19.7.0 clause 6.5.6.2.22: “5MBS Session Identifiers (TMGI or SSM)”
 * TS 23.247 V19.3.0 clause 7.2.9: “A group of UEs identified by an External Group ID.”
 */
static void test_26e08bac20a4_48e1e59a5ffd_5mbs_authorization_info(void)
{
    CHECK(patch_request(UE1, "{\"5mbsAuthorizationInfo\":{\"5mbsSessionIds\":[" SESSION "]}}"));
    udm_mbs_group_answer_clear(&answer);
    CHECK(udm_pp_data_first(&plan, &answer) == UDM_PP_DATA_UPDATE);
    CHECK(item_is(0, "msisdn-41790000001 add /5mbsAuthorizationInfo"));

    CHECK(!patch_request(UE1, "{\"5mbsAuthorizationInfo\":{}}"));
    CHECK(refused(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_MISSING", "/5mbsAuthorizationInfo/5mbsSessionIds"));
    CHECK(!patch_request(UE1, "{\"5mbsAuthorizationInfo\":{\"5mbsSessionIds\":[]}}"));
    CHECK(refused(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_INCORRECT", "/5mbsAuthorizationInfo/5mbsSessionIds"));
    CHECK(!patch_request(UE1, "{\"5mbsAuthorizationInfo\":{\"5mbsSessionIds\":[{}]}}"));
    CHECK(refused(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_INCORRECT", "/5mbsAuthorizationInfo/5mbsSessionIds"));
    CHECK(!patch_request(UE1, "{\"5mbsAuthorizationInfo\":[]}"));
    CHECK(refused(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_INCORRECT", "/5mbsAuthorizationInfo"));

    /* a group: the authorization is for every member, the assistance for the UEs of its list */
    CHECK(patch_request(GROUP, "{\"5mbsAuthorizationInfo\":{\"5mbsSessionIds\":[" SESSION "]},"
                "\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION ",\"assistanceInfo\":[\"msisdn-41790000002\"]}}"));
    udm_mbs_group_answer_clear(&answer);
    CHECK(udm_pp_data_first(&plan, &answer) == UDM_PP_DATA_READ_GROUP);
    CHECK(udm_pp_data_group_read(&plan, OGS_SBI_HTTP_STATUS_OK,
                "{\"multicastGroupMemb\":[\"msisdn-41790000001\",\"msisdn-41790000002\"]}", &answer) == UDM_PP_DATA_UPDATE);
    CHECK(plan.num_of_items == 3);
    CHECK(item_is(0, "msisdn-41790000002 add /mbsAssistanceInfo"));
    CHECK(item_is(1, "msisdn-41790000001 add /5mbsAuthorizationInfo"));
    CHECK(item_is(2, "msisdn-41790000002 add /5mbsAuthorizationInfo"));

    /* one UE with both: its two requests, one after the other; the removal of one */
    CHECK(patch_request(UE2, "{\"5mbsAuthorizationInfo\":null,\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION "}}"));
    udm_mbs_group_answer_clear(&answer);
    CHECK(udm_pp_data_first(&plan, &answer) == UDM_PP_DATA_UPDATE);
    CHECK(plan.num_of_items == 2);
    CHECK(item_is(0, "msisdn-41790000002 add /mbsAssistanceInfo"));
    CHECK(item_is(1, "msisdn-41790000002 remove /5mbsAuthorizationInfo"));
}

/*
 * What the UDM answers on its own, before and after the UDR.
 * TS 29.503 V19.7.0 clause 5.6.2.2.2: “if configured to perform AF authorization check and if AF Instance ID is received in the request, the UDM shall check whether the AF is allowed to perform this operation for the UE; otherwise, the UDM shall skip the AF authorization check;”
 * TS 29.503 V19.7.0 clause 5.6.2.2.2: “If MTC Provider or AF are not allowed to perform this operation for the UE, HTTP status code”
 * TS 29.503 V19.7.0 clause 6.5.6.2.2: “Before the mbsAssistanceInfo for a MBS session can be provisioned using the external group id, an external group shall be selected by the AF/NEF.”
 */
static void test_8bc7085d4777_1d925d82e9bc_the_request_and_the_answers(void)
{
    const char *body = "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION "}}";

    /* the AF: skipped without an AF Instance ID, and when no AF is listed; checked otherwise */
    udm_mbs_group_config_clear(&config);
    config_add_af("af-1");
    CHECK(request("PATCH", UE1, MERGE, body, NULL));
    CHECK(request("PATCH", UE1, MERGE, body, "af-1"));
    CHECK(!request("PATCH", UE1, MERGE, body, "af-2"));
    CHECK(refused(OGS_SBI_HTTP_STATUS_FORBIDDEN, "AF_NOT_ALLOWED", NULL));
    udm_mbs_group_config_clear(&config);
    CHECK(request("PATCH", UE1, MERGE, body, "af-2"));

    /* the method, the content type, the body, the ueId */
    CHECK(!request("GET", UE1, MERGE, body, NULL));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED);
    CHECK(!request("PATCH", UE1, "application/json", body, NULL));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE);
    CHECK(!request("PATCH", UE1, NULL, body, NULL));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE);
    CHECK(!patch_request(UE1, "not json"));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(!patch_request(UE1, NULL));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(!patch_request(UE1, "[]"));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(!patch_request(UE1, "{}"));
    CHECK(refused(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_MISSING", NULL));
    CHECK(!patch_request("msisdn-1/x", body));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(!patch_request("", body));
    CHECK(!patch_request(NULL, body));

    /* an attribute of PpData that this UDM does not update: the whole request is refused */
    CHECK(!patch_request(UE1, "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION "},\"stnSr\":\"x\"}"));
    CHECK(refused(OGS_SBI_HTTP_STATUS_FORBIDDEN, "MODIFICATION_NOT_ALLOWED", "/stnSr"));

    /* the UDR does not know the UE, or the group: a user that is not found */
    CHECK(patch_request(UE1, body));
    udm_mbs_group_answer_clear(&answer);
    CHECK(udm_pp_data_first(&plan, &answer) == UDM_PP_DATA_UPDATE);
    CHECK(step_update(OGS_SBI_HTTP_STATUS_NOT_FOUND, UDM_PP_DATA_ANSWER));
    CHECK(refused(OGS_SBI_HTTP_STATUS_NOT_FOUND, "USER_NOT_FOUND", NULL));
    CHECK(patch_request(UE1, body));
    udm_mbs_group_answer_clear(&answer);
    CHECK(udm_pp_data_first(&plan, &answer) == UDM_PP_DATA_UPDATE);
    CHECK(step_update(OGS_SBI_HTTP_STATUS_FORBIDDEN, UDM_PP_DATA_ANSWER));
    CHECK(refused(OGS_SBI_HTTP_STATUS_FORBIDDEN, "MODIFICATION_NOT_ALLOWED", NULL));
    CHECK(patch_request(UE1, body));
    udm_mbs_group_answer_clear(&answer);
    CHECK(udm_pp_data_first(&plan, &answer) == UDM_PP_DATA_UPDATE);
    CHECK(step_update(503, UDM_PP_DATA_ANSWER));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);

    CHECK(patch_request(GROUP, body));
    udm_mbs_group_answer_clear(&answer);
    CHECK(udm_pp_data_first(&plan, &answer) == UDM_PP_DATA_READ_GROUP);
    CHECK(udm_pp_data_group_read(&plan, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, &answer) == UDM_PP_DATA_ANSWER);
    CHECK(refused(OGS_SBI_HTTP_STATUS_NOT_FOUND, "USER_NOT_FOUND", NULL));
    CHECK(patch_request(GROUP, body));
    CHECK(udm_pp_data_group_read(&plan, OGS_SBI_HTTP_STATUS_OK, "{}", &answer) == UDM_PP_DATA_ANSWER);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(patch_request(GROUP, body));
    CHECK(udm_pp_data_group_read(&plan, OGS_SBI_HTTP_STATUS_OK, "{\"multicastGroupMemb\":[\"a/b\"]}", &answer) == UDM_PP_DATA_ANSWER);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(patch_request(GROUP, body));
    CHECK(udm_pp_data_group_read(&plan, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL, &answer) == UDM_PP_DATA_ANSWER);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);

    /* a group without members: nothing to update, the request is done */
    CHECK(patch_request(GROUP, body));
    CHECK(udm_pp_data_group_read(&plan, OGS_SBI_HTTP_STATUS_OK, "{\"multicastGroupMemb\":[]}", &answer) == UDM_PP_DATA_ANSWER);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);

    /* a failure on a later UE stops the update; the answer is the failure */
    CHECK(patch_request(GROUP, body));
    CHECK(udm_pp_data_group_read(&plan, OGS_SBI_HTTP_STATUS_OK,
                "{\"multicastGroupMemb\":[\"msisdn-41790000001\",\"msisdn-41790000002\"]}", &answer) == UDM_PP_DATA_UPDATE);
    CHECK(step_update(OGS_SBI_HTTP_STATUS_NO_CONTENT, UDM_PP_DATA_UPDATE));
    CHECK(step_update(OGS_SBI_HTTP_STATUS_NOT_FOUND, UDM_PP_DATA_ANSWER));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
}

/* The request as the SBI server hands it to the UDM: read by the sbi library (ogs_sbi_parse_request()), the body kept as it came */
static void test_the_requests_are_read_by_the_sbi_library(void)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_sbi_message_t parsed;
    const char *body = "{\"mbsAssistanceInfo\":{\"mbsSessionId\":" SESSION "}}";

    request->h.method = ogs_strdup("PATCH");
    request->h.uri = ogs_strdup("/nudm-pp/v1/extgroupid-1001@example.com/pp-data");
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, "application/merge-patch+json");
    ogs_sbi_header_set(request->http.params, "af-instance-id", "af-1");
    request->http.content = ogs_strdup(body);
    request->http.content_length = strlen(body);
    memset(&parsed, 0, sizeof(parsed));
    CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
    CHECK_STR("nudm-pp", parsed.h.service.name);
    CHECK_STR(GROUP, parsed.h.resource.component[0]);
    CHECK_STR("pp-data", parsed.h.resource.component[1]);
    CHECK_STR("PATCH", parsed.h.method);
    CHECK(request->http.content && !strcmp(request->http.content, body));
    CHECK(udm_pp_data_request(&config, parsed.h.method, parsed.h.resource.component[0], parsed.http.content_type,
                request->http.content, ogs_hash_get(request->http.params, "af-instance-id", OGS_HASH_KEY_STRING), &plan, &answer));
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    /* a resource that is neither pp-data nor the group is not read */
    request = ogs_sbi_request_new();
    request->h.method = ogs_strdup("PATCH");
    request->h.uri = ogs_strdup("/nudm-pp/v1/msisdn-41790000001/other");
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, "application/merge-patch+json");
    request->http.content = ogs_strdup(body);
    request->http.content_length = strlen(body);
    memset(&parsed, 0, sizeof(parsed));
    CHECK(ogs_sbi_parse_request(&parsed, request) != OGS_OK);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);
}

int main(void)
{
    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_FATAL);
    ogs_sbi_message_init(8, 8);

    test_1e57a2f42964_the_update_of_a_ue();
    test_36e261c8f12c_mbs_session_id();
    test_5a753e69c674_assistance_info();
    test_26e08bac20a4_48e1e59a5ffd_5mbs_authorization_info();
    test_8bc7085d4777_1d925d82e9bc_the_request_and_the_answers();
    test_the_requests_are_read_by_the_sbi_library();

    udm_pp_data_plan_clear(&plan);
    udm_mbs_group_answer_clear(&answer);
    udm_mbs_group_config_clear(&config);
    ogs_sbi_message_final();
    ogs_core_terminate();

    fprintf(stderr, "udm-pp-data: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
