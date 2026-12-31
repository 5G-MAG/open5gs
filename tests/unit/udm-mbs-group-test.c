/*
 * Unit test of the 5G MBS Group provisioning of the UDM (src/udm/mbs-group.c): the Nudm_ParameterProvision resource
 * .../nudm-pp/v1/mbs-group-membership/{extGroupId} of TS 29.503 clauses 5.6.2.2.6, 5.6.2.3.4, 5.6.2.4.4, 5.6.2.5.4 and 6.5.3.5.
 * The checks of a request, the request that goes to the UDR, the Internal Group ID that the UDM assigns, the AF authorization and
 * the response from the response of the UDR are tested as functions on strings; the SBI glue (src/udm/mbs-group-handler.c) only
 * moves them between the streams.
 *
 * Cases of board 84 (card 854 shall unless noted): 82272c06470e (the Internal Group ID of a new group), 3a38cf0fe2d4 (PATCH),
 * b02b56ed682a (PUT), 46e9f5be9e72 (DELETE), 7624797f82ef and e6708811dc45 (GET, card 422); card 422: e7cd22d9a870 (the
 * internalGroupIdentifier), 2a9a50f6c2b2 (multicastGroupMemb), 708adb2cf943 (af-id), ed857b8c5e65 and ab987886f277 (causes).
 *
 * Self-contained (its own main): `meson test udm-mbs-group`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "mbs-group.h"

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

static const char *EXT = "extgroupid-1001@example.com";
static const char *JSON = "application/json";
static const char *MERGE = "application/merge-patch+json";

static udm_mbs_group_config_t config;
static udm_mbs_group_nudr_request_t nudr;
static udm_mbs_group_answer_t answer;

static void config_set(const char *mcc, const char *mnc, uint32_t service_id)
{
    udm_mbs_group_config_clear(&config);
    snprintf(config.mcc, sizeof(config.mcc), "%s", mcc);
    snprintf(config.mnc, sizeof(config.mnc), "%s", mnc);
    config.group_service_id = service_id;
}

static void config_add_af(const char *af)
{
    config.allowed_af = ogs_realloc(config.allowed_af, (config.num_of_allowed_af + 1) * sizeof(char *));
    config.allowed_af[config.num_of_allowed_af++] = ogs_strdup(af);
}

/* the request goes on to the UDR (true) or is answered at once (false) */
static bool request(const char *method, const char *ext, const char *content_type, const char *body, const char *af_id)
{
    bool ok;

    udm_mbs_group_nudr_request_clear(&nudr);
    udm_mbs_group_answer_clear(&answer);
    ok = udm_mbs_group_pp_request(&config, method, ext, content_type, body, af_id, &nudr, &answer);
    return ok;
}

static cJSON *nudr_content(void)
{
    return nudr.content ? cJSON_Parse(nudr.content) : NULL;
}

static const char *text(cJSON *item, const char *name)
{
    cJSON *v = item ? cJSON_GetObjectItemCaseSensitive(item, name) : NULL;

    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static void respond(const char *method, int status, const char *content)
{
    udm_mbs_group_answer_clear(&answer);
    udm_mbs_group_pp_response(method, status, content, &answer);
}

/*
 * TS 23.247 V19.3.0 clause 7.2.9: “If a new multicast MBS group is created, the UDM shall assign a unique Internal Group ID for the multicast MBS group and include the newly assigned Internal Group ID in the Nudr_DM_Create Request message.”
 * TS 29.503 V19.7.0 clause 6.5.6.2.23: “Shall be present in successful PUT requests and GET responses on Nudr; otherwise shall be absent.”
 * Case 82272c06470e, e7cd22d9a870 (PUT).
 */
static void test_c6a3f01b5a6a_23a06822a324_fe99fe1b3bf6_put_creates_the_group_with_an_internal_group_id(void)
{
    cJSON *content, *members;

    config_set("999", "70", 1001);
    CHECK(request("PUT", EXT, JSON, "{\"multicastGroupMemb\":[\"msisdn-41790000001\",\"msisdn-41790000002\"],\"afInstanceId\":\"af-1\"}", NULL));
    CHECK_STR("PUT", nudr.method);
    CHECK_STR("application/json", nudr.content_type);
    content = nudr_content();
    CHECK(content != NULL);
    if (content) {
        members = cJSON_GetObjectItemCaseSensitive(content, "multicastGroupMemb");
        CHECK(cJSON_GetArraySize(members) == 2);
        CHECK_STR("msisdn-41790000002", cJSON_GetArrayItem(members, 1) ? cJSON_GetArrayItem(members, 1)->valuestring : NULL);
        CHECK_STR("af-1", text(content, "afInstanceId"));
        CHECK(udm_mbs_group_internal_group_id_is_valid(text(content, "internalGroupIdentifier")));
        CHECK(strncmp(text(content, "internalGroupIdentifier") ? text(content, "internalGroupIdentifier") : "", "000003e9-999-70-", 16) == 0);
        cJSON_Delete(content);
    }

    /* without an AF */
    CHECK(request("PUT", EXT, JSON, "{\"multicastGroupMemb\":[\"msisdn-41790000001\"]}", NULL));
    content = nudr_content();
    CHECK(content && text(content, "afInstanceId") == NULL && text(content, "internalGroupIdentifier") != NULL);
    if (content) cJSON_Delete(content);
}

/*
 * TS 23.003 V19.9.0 clause 19.9: “1) Group Service Identifier, identifies the service (4 Octets) for which the IMSI-Group Identifier is valid.”
 * TS 23.003 V19.9.0 clause 19.9: “Two different IMSI-Group Identifier values, with the same Group Service Identifier and with MCC/MNC values that point to the same PLMN, shall have two different Local Group Ids.”
 * TS 29.571 V19.7.0 clause 5.3.3.1: “Values greater than 1000 are reserved for home operator specific use.”
 */
static void test_the_internal_group_ids_are_unique_and_of_the_plmn(void)
{
    char *ids[200];
    int i, j, same = 0;
    bool valid = true, plmn = true;

    config_set("001", "01", UDM_MBS_GROUP_DEFAULT_SERVICE_ID);
    CHECK(config.group_service_id > 1000);
    for (i = 0; i < 200; i++) {
        ids[i] = udm_mbs_group_internal_group_id_new(&config);
        if (!ids[i] || !udm_mbs_group_internal_group_id_is_valid(ids[i])) valid = false;
        if (!ids[i] || strncmp(ids[i], "000003e9-001-01-", 15) != 0) plmn = false;
    }
    CHECK(valid);
    CHECK(plmn);
    for (i = 0; i < 200; i++)
        for (j = i + 1; j < 200; j++)
            if (ids[i] && ids[j] && strcmp(ids[i], ids[j]) == 0) same++;
    CHECK(same == 0);
    for (i = 0; i < 200; i++) if (ids[i]) ogs_free(ids[i]);

    config_set("310", "260", 1500);                                 /* a service value and a three digit MNC of the operator */
    ids[0] = udm_mbs_group_internal_group_id_new(&config);
    CHECK(ids[0] && strncmp(ids[0], "000005dc-310-260-", 17) == 0 && udm_mbs_group_internal_group_id_is_valid(ids[0]));
    if (ids[0]) ogs_free(ids[0]);

    /* no PLMN configured: no Internal Group ID, and a group is not created */
    udm_mbs_group_config_clear(&config);
    CHECK(udm_mbs_group_internal_group_id_new(&config) == NULL);
    CHECK(!request("PUT", EXT, JSON, "{\"multicastGroupMemb\":[\"msisdn-41790000001\"]}", NULL));
    CHECK(answer.status == 500);
    CHECK_STR("SYSTEM_FAILURE", answer.cause);
}

/*
 * TS 29.503 V19.7.0 clause 6.5.6.2.23: “Shall be present in successful PUT requests and GET responses on Nudr; otherwise shall be absent.”
 * TS 29.503 V19.7.0 clause 6.5.6.2.23: “When present, this IE shall indicate a list of multicast group members, each member is identified by GPSI.”
 * Case e7cd22d9a870, 2a9a50f6c2b2.
 */
static void test_4073416fe05a_89a777e4d8dd_the_body_is_a_multicast_mbs_group_memb(void)
{
    config_set("999", "70", 1001);
    CHECK(!request("PUT", EXT, JSON, "{\"multicastGroupMemb\":[\"msisdn-1\"],\"internalGroupIdentifier\":\"00000001-001-01-0a0b0c0d\"}", NULL));
    CHECK(answer.status == 400);
    CHECK_STR("OPTIONAL_IE_INCORRECT", answer.cause);
    CHECK(!request("PATCH", EXT, MERGE, "{\"multicastGroupMemb\":[\"msisdn-1\"],\"internalGroupIdentifier\":\"00000001-001-01-0a0b0c0d\"}", NULL));
    CHECK(answer.status == 400);

    CHECK(!request("PUT", EXT, JSON, "{\"afInstanceId\":\"af-1\"}", NULL));
    CHECK(answer.status == 400);
    CHECK_STR("MANDATORY_IE_MISSING", answer.cause);
    CHECK(!request("PUT", EXT, JSON, "{\"multicastGroupMemb\":[]}", NULL));
    CHECK(answer.status == 400);
    CHECK_STR("MANDATORY_IE_INCORRECT", answer.cause);
    CHECK(!request("PUT", EXT, JSON, "{\"multicastGroupMemb\":[\"msisdn-1\",7]}", NULL));
    CHECK(answer.status == 400);
    CHECK(!request("PUT", EXT, JSON, "{\"multicastGroupMemb\":\"msisdn-1\"}", NULL));
    CHECK(answer.status == 400);
    CHECK(!request("PUT", EXT, JSON, "{\"multicastGroupMemb\":[\"msisdn-1\"],\"afInstanceId\":5}", NULL));
    CHECK(answer.status == 400);
    CHECK_STR("OPTIONAL_IE_INCORRECT", answer.cause);
    CHECK(!request("PUT", EXT, JSON, "not json", NULL));
    CHECK(answer.status == 400);
    CHECK(!request("PUT", EXT, JSON, NULL, NULL));
    CHECK(answer.status == 400);
    CHECK(!request("PUT", EXT, "text/plain", "{\"multicastGroupMemb\":[\"msisdn-1\"]}", NULL));
    CHECK(answer.status == 415);
}

/*
 * TS 29.503 V19.7.0 clause 6.5.3.5.2: “Represents the external Identifier of the 5G MBS group pattern: "^extgroupid-[^@]+@[^@]+$"”
 * Case 204857b42dd8.
 */
static void test_the_ext_group_id_has_its_pattern(void)
{
    const char *body = "{\"multicastGroupMemb\":[\"msisdn-1\"]}";

    CHECK(udm_mbs_group_ext_group_id_is_valid("extgroupid-1@a"));
    CHECK(!udm_mbs_group_ext_group_id_is_valid("extgroupid-@a"));
    CHECK(!udm_mbs_group_ext_group_id_is_valid("extgroupid-1@"));
    CHECK(!udm_mbs_group_ext_group_id_is_valid("extgroupid-1"));
    CHECK(!udm_mbs_group_ext_group_id_is_valid("extgroupid-1@a@b"));
    CHECK(!udm_mbs_group_ext_group_id_is_valid("1@a"));
    CHECK(!udm_mbs_group_ext_group_id_is_valid(NULL));
    CHECK(!request("PUT", "extgroupid-1001", JSON, body, NULL));
    CHECK(answer.status == 400);
    CHECK(!request("GET", "group-1@example.com", NULL, NULL, NULL));
    CHECK(answer.status == 400);
    CHECK(!request("DELETE", "extgroupid-@example.com", NULL, NULL, NULL));
    CHECK(answer.status == 400);
    CHECK(!request("PATCH", "extgroupid-1@@example.com", MERGE, body, NULL));
    CHECK(answer.status == 400);
}

/*
 * TS 29.503 V19.7.0 clause 5.6.2.3.4: “If AF ID are received in the request, the UDM shall check whether the AF is allowed to perform this operation for the UE; otherwise, the UDM shall skip the AF authorization check.”
 * TS 29.503 V19.7.0 clause 5.6.2.3.4: “2b. If the creation can't be accepted (e.g. AF are not allowed to perform this operation for the UE), HTTP status code "403 Forbidden" should be returned including additional error information in the response body (in the "ProblemDetails" element).”
 * TS 29.503 V19.7.0 clause 6.5.3.5.3.1: “The "cause" attribute may be used to indicate one of the following application errors: - CREATION_NOT_ALLOWED - AF_NOT_ALLOWED”
 * Case b02b56ed682a, ed857b8c5e65.
 */
static void test_6e2d6d2ddd27_put_checks_the_af(void)
{
    const char *body = "{\"multicastGroupMemb\":[\"msisdn-1\"],\"afInstanceId\":\"af-2\"}";

    config_set("999", "70", 1001);
    config_add_af("af-1");

    CHECK(!request("PUT", EXT, JSON, body, NULL));                  /* af-2 is not listed */
    CHECK(answer.status == 403);
    CHECK_STR("AF_NOT_ALLOWED", answer.cause);
    CHECK(request("PUT", EXT, JSON, "{\"multicastGroupMemb\":[\"msisdn-1\"],\"afInstanceId\":\"af-1\"}", NULL));
    CHECK(request("PUT", EXT, JSON, "{\"multicastGroupMemb\":[\"msisdn-1\"]}", NULL));   /* no AF ID: the check is skipped */

    config_add_af("af-2");
    CHECK(request("PUT", EXT, JSON, body, NULL));

    udm_mbs_group_config_clear(&config);
    config_set("999", "70", 1001);                                  /* none listed: the AF authorization is not required */
    CHECK(request("PUT", EXT, JSON, body, NULL));
    CHECK(udm_mbs_group_af_is_allowed(&config, "af-9"));
    CHECK(udm_mbs_group_af_is_allowed(&config, NULL));
}

/*
 * TS 29.503 V19.7.0 clause 5.6.2.2.6: “1. The NF service consumer sends a PATCH request to the resource that represents a 5G MBS Group. If AF ID are received in the request, the UDM shall check whether the AF is allowed to perform this operation for the UE; otherwise, the UDM shall skip the AF authorization check.”
 * TS 29.503 V19.7.0 clause 6.5.3.5.3.3: “Contains the modification instruction”
 * TS29503_Nudm_PP.yaml (V19.7.0): the PATCH body is application/merge-patch+json of MulticastMbsGroupMemb; the UDR takes the instructions as a JSON Patch.
 * Case 3a38cf0fe2d4, 4f8f0735df47.
 */
static void test_6b22b00e0c58_df1129a19051_58986ff48b96_c36dbf0dbc4e_patch_goes_to_the_udr_as_instructions(void)
{
    cJSON *patch, *op;

    config_set("999", "70", 1001);
    CHECK(request("PATCH", EXT, MERGE, "{\"multicastGroupMemb\":[\"msisdn-1\",\"msisdn-2\"],\"afInstanceId\":\"af-1\"}", NULL));
    CHECK_STR("PATCH", nudr.method);
    CHECK_STR("application/json-patch+json", nudr.content_type);
    patch = nudr_content();
    CHECK(cJSON_IsArray(patch) && cJSON_GetArraySize(patch) == 2);
    if (cJSON_IsArray(patch) && cJSON_GetArraySize(patch) == 2) {
        op = cJSON_GetArrayItem(patch, 0);
        CHECK_STR("replace", text(op, "op"));
        CHECK_STR("/multicastGroupMemb", text(op, "path"));
        CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(op, "value")) == 2);
        op = cJSON_GetArrayItem(patch, 1);
        CHECK_STR("add", text(op, "op"));
        CHECK_STR("/afInstanceId", text(op, "path"));
        CHECK_STR("af-1", text(op, "value"));
    }
    if (patch) cJSON_Delete(patch);

    /* the members alone; the AF alone; "null" removes the AF */
    CHECK(request("PATCH", EXT, MERGE, "{\"multicastGroupMemb\":[\"msisdn-3\"]}", NULL));
    patch = nudr_content();
    CHECK(cJSON_IsArray(patch) && cJSON_GetArraySize(patch) == 1);
    if (patch) cJSON_Delete(patch);
    CHECK(request("PATCH", EXT, MERGE, "{\"afInstanceId\":\"af-2\"}", NULL));
    patch = nudr_content();
    CHECK(cJSON_IsArray(patch) && cJSON_GetArraySize(patch) == 1 && strcmp(text(cJSON_GetArrayItem(patch, 0), "path"), "/afInstanceId") == 0);
    if (patch) cJSON_Delete(patch);
    CHECK(request("PATCH", EXT, MERGE, "{\"afInstanceId\":null}", NULL));
    patch = nudr_content();
    CHECK(cJSON_IsArray(patch) && cJSON_GetArraySize(patch) == 1);
    CHECK_STR("remove", text(cJSON_GetArrayItem(patch, 0), "op"));
    if (patch) cJSON_Delete(patch);

    /* nothing to modify; a list without a member; the wrong media type */
    CHECK(!request("PATCH", EXT, MERGE, "{}", NULL));
    CHECK(answer.status == 400);
    CHECK(!request("PATCH", EXT, MERGE, "{\"multicastGroupMemb\":[]}", NULL));
    CHECK(answer.status == 400);
    CHECK(!request("PATCH", EXT, MERGE, "{\"multicastGroupMemb\":null}", NULL));
    CHECK(answer.status == 400);
    CHECK(!request("PATCH", EXT, JSON, "{\"multicastGroupMemb\":[\"msisdn-1\"]}", NULL));
    CHECK(answer.status == 415);

    /* the AF of the PATCH is checked */
    config_add_af("af-1");
    CHECK(!request("PATCH", EXT, MERGE, "{\"afInstanceId\":\"af-9\"}", NULL));
    CHECK(answer.status == 403);
    CHECK_STR("AF_NOT_ALLOWED", answer.cause);
    CHECK(request("PATCH", EXT, MERGE, "{\"multicastGroupMemb\":[\"msisdn-1\"]}", NULL));
}

/*
 * TS 29.503 V19.7.0 clause 6.5.3.5.3.2: “The af-Id contains the AF ID that originates 5G-MBS-Group deletion, it is used by the UDM to check whether the AF is allowed to perform this operation for the UE if the AF authorization is required. It is formatted as described in the definition of type MonitoringConfiguration.”
 * TS 29.503 V19.7.0 clause 5.6.2.4.4: “2c. If AF are not allowed to perform this operation for the UE, HTTP status code "403 Forbidden" shall be returned including additional error information in the response body (in the "ProblemDetails" element).”
 * Case 708adb2cf943, 46e9f5be9e72.
 */
static void test_ecba0ae25e13_b86a4b0dbf6b_58986ff48b96_352856bf4b0c_delete_checks_the_af_of_the_query(void)
{
    config_set("999", "70", 1001);
    CHECK(request("DELETE", EXT, NULL, NULL, NULL));
    CHECK_STR("DELETE", nudr.method);
    CHECK(nudr.content == NULL);

    config_add_af("af-1");
    CHECK(request("DELETE", EXT, NULL, NULL, "af-1"));
    CHECK(request("DELETE", EXT, NULL, NULL, NULL));                /* no AF ID: the check is skipped */
    CHECK(!request("DELETE", EXT, NULL, NULL, "af-7"));
    CHECK(answer.status == 403);
    CHECK_STR("AF_NOT_ALLOWED", answer.cause);
}

/* TS 29.503 V19.7.0 clause 5.6.2.5.4: “1. The NF service consumer sends a GET request to the resource .../mbs-group-membership/{extGroupId}, to get the 5G MBS Group identified by the external group id.” Case 7624797f82ef. */
static void test_8189adf34746_get_goes_to_the_udr(void)
{
    config_set("999", "70", 1001);
    config_add_af("af-1");                                          /* a GET carries no AF ID: nothing to check */
    CHECK(request("GET", EXT, NULL, NULL, NULL));
    CHECK_STR("GET", nudr.method);
    CHECK(nudr.content == NULL);
    CHECK(!request("POST", EXT, JSON, "{}", NULL));
    CHECK(answer.status == 405);
}

/*
 * TS 29.503 V19.7.0 clause 5.6.2.3.4: “2a. On success the UDM responds with "201 Created".”
 * TS 29.503 V19.7.0 clause 6.5.3.5.3.1: “Upon success, an empty response shall be returned.”
 * TS 29.503 V19.7.0 clause 5.6.2.3.4: “2b. If the creation can't be accepted (e.g. AF are not allowed to perform this operation for the UE), HTTP status code "403 Forbidden" should be returned including additional error information in the response body (in the "ProblemDetails" element).”
 * Case b02b56ed682a, ed857b8c5e65.
 */
static void test_ec75fb547f1e_put_response(void)
{
    respond("PUT", 201, "{\"multicastGroupMemb\":[\"msisdn-1\"],\"internalGroupIdentifier\":\"00000001-001-01-0a0b0c0d\"}");
    CHECK(answer.status == 201);
    CHECK(answer.content == NULL);

    respond("PUT", 403, "{\"status\":403,\"title\":\"The 5G MBS group exists\"}");
    CHECK(answer.status == 403);
    CHECK_STR("CREATION_NOT_ALLOWED", answer.cause);

    /* the Internal Group ID of the UDM is taken: not the fault of the request */
    respond("PUT", 403, "{\"status\":403,\"cause\":\"INTERNAL_GROUP_ID_NOT_UNIQUE\"}");
    CHECK(answer.status == 500);
    CHECK_STR("SYSTEM_FAILURE", answer.cause);

    respond("PUT", 500, NULL);
    CHECK(answer.status == 500);
    respond("PUT", 400, "{\"status\":400}");
    CHECK(answer.status == 500);
}

/*
 * TS 29.503 V19.7.0 clause 5.6.2.2.6: “2a. On success, the UDM responds with "204 No Content".”
 * TS 29.503 V19.7.0 clause 5.6.2.2.6: “2b. If the external group id does not exist in the UDM, HTTP status code "404 Not Found" shall be returned including additional error information in the response body (in the "ProblemDetails" element).”
 * TS 29.503 V19.7.0 clause 6.5.3.5.3.3: “The "cause" attribute may be used to indicate one of the following application errors: - MODIFICATION_NOT_ALLOWED - AF_NOT_ALLOWED”
 * Case 43b84b86e0ee, ab987886f277.
 */
static void test_df1129a19051_patch_response(void)
{
    respond("PATCH", 204, NULL);
    CHECK(answer.status == 204);
    CHECK(answer.content == NULL);
    respond("PATCH", 404, "{\"status\":404,\"cause\":\"GROUP_IDENTIFIER_NOT_FOUND\"}");
    CHECK(answer.status == 404);
    CHECK_STR("GROUP_IDENTIFIER_NOT_FOUND", answer.cause);
    respond("PATCH", 403,
            "{\"status\":403,\"cause\":\"MODIFICATION_NOT_ALLOWED\",\"invalidParams\":[{\"param\":\"/multicastGroupMemb\"}]}");
    CHECK(answer.status == 403);
    CHECK_STR("MODIFICATION_NOT_ALLOWED", answer.cause);
    CHECK_STR("/multicastGroupMemb", answer.invalid_param);
    respond("PATCH", 403, NULL);
    CHECK(answer.status == 403);
    CHECK_STR("MODIFICATION_NOT_ALLOWED", answer.cause);
}

/*
 * TS 29.503 V19.7.0 clause 5.6.2.4.4: “2a. On success, the UDM responds with "204 No Content".”
 * TS 29.503 V19.7.0 clause 6.5.3.5.3.2: “Upon success, an empty response body shall be returned”
 * TS 29.503 V19.7.0 clause 5.6.2.4.4: “2b. If the external group id does not exist in the UDM, HTTP status code "404 Not Found" shall be returned including additional error information in the response body (in the "ProblemDetails" element).”
 * Case 46e9f5be9e72.
 */
static void test_delete_response(void)
{
    respond("DELETE", 204, NULL);
    CHECK(answer.status == 204);
    CHECK(answer.content == NULL);
    respond("DELETE", 404, "{\"status\":404,\"cause\":\"GROUP_IDENTIFIER_NOT_FOUND\"}");
    CHECK(answer.status == 404);
    CHECK_STR("GROUP_IDENTIFIER_NOT_FOUND", answer.cause);
    respond("DELETE", 200, NULL);                                   /* the UDR does not answer 200 to a DELETE */
    CHECK(answer.status == 500);
}

/*
 * TS 29.503 V19.7.0 clause 5.6.2.5.4: “2a. On success, the UDM responds with "200 Ok" with the MBS Group Information”
 * TS 29.503 V19.7.0 clause 6.5.6.2.23: “Shall be present in successful PUT requests and GET responses on Nudr; otherwise shall be absent.”
 * TS 29.503 V19.7.0 clause 5.6.2.5.4: “2b. If the external group id does not exist in the UDM, HTTP status code "404 Not Found" shall be returned including additional error information in the response body (in the "ProblemDetails" element).”
 * Case e6708811dc45, b94fb96337ac, e7cd22d9a870.
 */
static void test_7cb2700d3510_get_response(void)
{
    cJSON *group;

    respond("GET", 200,
            "{\"multicastGroupMemb\":[\"msisdn-1\",\"msisdn-2\"],\"afInstanceId\":\"af-1\",\"internalGroupIdentifier\":\"00000001-001-01-0a0b0c0d\"}");
    CHECK(answer.status == 200);
    group = answer.content ? cJSON_Parse(answer.content) : NULL;
    CHECK(group != NULL);
    if (group) {
        CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(group, "multicastGroupMemb")) == 2);
        CHECK_STR("af-1", text(group, "afInstanceId"));
        CHECK(cJSON_GetObjectItemCaseSensitive(group, "internalGroupIdentifier") == NULL);
        cJSON_Delete(group);
    }
    respond("GET", 200, "not json");
    CHECK(answer.status == 500);
    respond("GET", 404, "{\"status\":404,\"cause\":\"GROUP_IDENTIFIER_NOT_FOUND\"}");
    CHECK(answer.status == 404);
    CHECK_STR("GROUP_IDENTIFIER_NOT_FOUND", answer.cause);
    respond("GET", 204, NULL);
    CHECK(answer.status == 500);
}

/* The ProblemDetails of the answers: status, title, cause and the JSON pointer in invalidParams */
static void test_the_problem_details(void)
{
    ogs_sbi_message_t message;
    cJSON *problem, *invalid;
    char *json;

    memset(&message, 0, sizeof(message));
    message.h.service.name = (char *)"nudm-pp";
    message.h.api.version = (char *)"v1";
    respond("PATCH", 403, "{\"cause\":\"MODIFICATION_NOT_ALLOWED\",\"invalidParams\":[{\"param\":\"/multicastGroupMemb\"}]}");
    json = udm_mbs_group_problem_json(&message, &answer);
    problem = cJSON_Parse(json);
    CHECK(problem != NULL);
    if (problem) {
        CHECK(cJSON_GetObjectItemCaseSensitive(problem, "status") && cJSON_GetObjectItemCaseSensitive(problem, "status")->valueint == 403);
        CHECK_STR("MODIFICATION_NOT_ALLOWED", text(problem, "cause"));
        CHECK_STR("/nudm-pp/v1", text(problem, "type"));
        invalid = cJSON_GetObjectItemCaseSensitive(problem, "invalidParams");
        CHECK(cJSON_GetArraySize(invalid) == 1);
        CHECK_STR("/multicastGroupMemb", text(cJSON_GetArrayItem(invalid, 0), "param"));
        cJSON_Delete(problem);
    }
    ogs_free(json);
}

/* The configuration of the UDM: "udm: mbs_group:" with the PLMN, the Group Service Identifier and the AFs */
static void test_the_configuration(void)
{
    static const char *yaml_text =
        "mbs_group:\n"
        "  plmn_id:\n"
        "    mcc: 310\n"
        "    mnc: 260\n"
        "  group_service_id: 2001\n"
        "  allowed_af:\n"
        "    - af-1\n"
        "    - af-2\n";
    yaml_parser_t parser;
    yaml_document_t document;
    ogs_yaml_iter_t iter;
    udm_mbs_group_config_t *self = udm_mbs_group_config();

    CHECK(yaml_parser_initialize(&parser));
    yaml_parser_set_input_string(&parser, (const unsigned char *)yaml_text, strlen(yaml_text));
    CHECK(yaml_parser_load(&parser, &document));
    ogs_yaml_iter_init(&iter, &document);
    CHECK(ogs_yaml_iter_next(&iter));
    CHECK_STR("mbs_group", ogs_yaml_iter_key(&iter));
    CHECK(udm_mbs_group_config_parse(&iter) == OGS_OK);
    CHECK_STR("310", self->mcc);
    CHECK_STR("260", self->mnc);
    CHECK(self->group_service_id == 2001);
    CHECK(self->num_of_allowed_af == 2);
    CHECK(udm_mbs_group_af_is_allowed(self, "af-2") && !udm_mbs_group_af_is_allowed(self, "af-3"));
    udm_mbs_group_config_clear(self);
    CHECK(self->group_service_id == UDM_MBS_GROUP_DEFAULT_SERVICE_ID && self->num_of_allowed_af == 0 && !self->mcc[0]);
    yaml_document_delete(&document);
    yaml_parser_delete(&parser);
}

int main(void)
{
    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_FATAL);
    ogs_sbi_message_init(8, 8);

    test_c6a3f01b5a6a_23a06822a324_fe99fe1b3bf6_put_creates_the_group_with_an_internal_group_id();
    test_the_internal_group_ids_are_unique_and_of_the_plmn();
    test_4073416fe05a_89a777e4d8dd_the_body_is_a_multicast_mbs_group_memb();
    test_the_ext_group_id_has_its_pattern();
    test_6e2d6d2ddd27_put_checks_the_af();
    test_6b22b00e0c58_df1129a19051_58986ff48b96_c36dbf0dbc4e_patch_goes_to_the_udr_as_instructions();
    test_ecba0ae25e13_b86a4b0dbf6b_58986ff48b96_352856bf4b0c_delete_checks_the_af_of_the_query();
    test_8189adf34746_get_goes_to_the_udr();
    test_ec75fb547f1e_put_response();
    test_df1129a19051_patch_response();
    test_delete_response();
    test_7cb2700d3510_get_response();
    test_the_problem_details();
    test_the_configuration();

    udm_mbs_group_nudr_request_clear(&nudr);
    udm_mbs_group_answer_clear(&answer);
    udm_mbs_group_config_clear(&config);
    ogs_sbi_message_final();
    ogs_core_terminate();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
