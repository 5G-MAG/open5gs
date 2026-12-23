/*
 * Unit test of the 5G MBS Group data of the UDR (src/udr/mbs-group.c): the group-data resources of the Nudr_DataRepository
 * service for a multicast MBS group, TS 29.505 clauses 5.2.54 (the collection), 5.2.55 (one group) and 5.2.56 (the view by
 * Internal Group ID). The groups are kept in memory here; the database store (assumption A-D7) has the same interface.
 *
 * It backs the cases of the UDM that store the group in the UDR, for example 82272c06470e (board 84, card 854, shall): the UDM
 * includes the Internal Group ID that it assigned in the Nudr_DM_Create Request.
 *
 * Self-contained (its own main): `meson test udr-mbs-group`.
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

static const char *EXT1 = "extgroupid-1001@example.com";
static const char *EXT2 = "extgroupid-1002@example.com";
static const char *INT1 = "00000001-001-01-0a0b0c0d";
static const char *INT2 = "00000001-001-01-0a0b0c0e";
static const char *UE1 = "msisdn-41790000001";
static const char *UE2 = "msisdn-41790000002";
static const char *UE3 = "msisdn-41790000003";

static udr_mbs_group_store_t *store;
static udr_mbs_group_answer_t answer;
static ogs_sbi_message_t message;

/* The operation as the SBI server hands it to the UDR: method and resource components */
static void call(const char *method, const char *id, const char *gpsis, const char *internal_ids, const char *body)
{
    udr_mbs_group_answer_clear(&answer);
    memset(&message, 0, sizeof(message));
    message.h.service.name = (char *)"nudr-dr";
    message.h.api.version = (char *)"v1";
    message.h.method = (char *)method;
    message.h.resource.component[0] = (char *)"subscription-data";
    message.h.resource.component[1] = (char *)"group-data";
    message.h.resource.component[2] = (char *)"mbs-group-membership";
    message.h.resource.component[3] = (char *)id;
    udr_mbs_group_route(store, &message, gpsis, internal_ids, body, &answer);
}

static char *put_body(const char *internal, const char *af, const char *ue_a, const char *ue_b)
{
    char *members = ue_b ? ogs_msprintf("\"%s\",\"%s\"", ue_a, ue_b) : ogs_msprintf("\"%s\"", ue_a);
    char *af_part = af ? ogs_msprintf(",\"afInstanceId\":\"%s\"", af) : ogs_strdup("");
    char *internal_part = internal ? ogs_msprintf(",\"internalGroupIdentifier\":\"%s\"", internal) : ogs_strdup("");
    char *body = ogs_msprintf("{\"multicastGroupMemb\":[%s]%s%s}", members, af_part, internal_part);

    ogs_free(members);
    ogs_free(af_part);
    ogs_free(internal_part);
    return body;
}

static cJSON *content(void)
{
    return answer.content ? cJSON_Parse(answer.content) : NULL;
}

static bool has_member(cJSON *group, const char *gpsi)
{
    cJSON *members = cJSON_GetObjectItemCaseSensitive(group, "multicastGroupMemb"), *m;

    cJSON_ArrayForEach(m, members)
        if (cJSON_IsString(m) && strcmp(m->valuestring, gpsi) == 0) return true;
    return false;
}

static int num_members(cJSON *group)
{
    return cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(group, "multicastGroupMemb"));
}

static const char *text(cJSON *item, const char *name)
{
    cJSON *v = cJSON_GetObjectItemCaseSensitive(item, name);

    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static bool text_is(cJSON *item, const char *name, const char *expected)
{
    const char *v = item ? text(item, name) : NULL;

    return v && strcmp(v, expected) == 0;
}

static void put_group(const char *ext, const char *internal, const char *ue_a, const char *ue_b)
{
    char *body = put_body(internal, "af-1", ue_a, ue_b);

    call("PUT", ext, NULL, NULL, body);
    ogs_free(body);
}

/*
 * TS 29.505 V19.6.0 clause 5.2.55.3.1: “Upon success, a representation of the created resource shall be returned.”
 * TS 29.505 V19.6.0 clause 5.2.55.3.4: “Upon success, a response body containing the group configuration of the individual 5G MBS Group shall be returned.”
 */
static void test_put_creates_the_group(void)
{
    cJSON *group;

    put_group(EXT1, INT1, UE1, UE2);
    CHECK(answer.status == 201);
    group = content();
    CHECK(group != NULL);
    if (group) {
        CHECK(num_members(group) == 2);
        CHECK(has_member(group, UE1) && has_member(group, UE2));
        CHECK_STR(INT1, text(group, "internalGroupIdentifier"));
        CHECK_STR("af-1", text(group, "afInstanceId"));
        cJSON_Delete(group);
    }

    call("GET", EXT1, NULL, NULL, NULL);
    CHECK(answer.status == 200);
    group = content();
    CHECK(group != NULL);
    if (group) {
        CHECK(num_members(group) == 2 && has_member(group, UE2));
        CHECK_STR(INT1, text(group, "internalGroupIdentifier"));
        cJSON_Delete(group);
    }
}

/* TS 29.505 V19.6.0 clause 5.2.55.3.1: “If the resource already exists, a response code of 403 Forbidden shall be returned.” */
static void test_put_on_an_existing_group_is_forbidden(void)
{
    cJSON *group;

    put_group(EXT1, INT2, UE3, NULL);
    CHECK(answer.status == 403);
    CHECK(answer.content == NULL);
    put_group(EXT1, INT1, UE3, NULL);                               /* with its own Internal Group ID as well */
    CHECK(answer.status == 403);
    CHECK(answer.cause == NULL);

    /* the group is as it was */
    call("GET", EXT1, NULL, NULL, NULL);
    group = content();
    CHECK(group && num_members(group) == 2 && !has_member(group, UE3));
    CHECK(text_is(group, "internalGroupIdentifier", INT1));
    if (group) cJSON_Delete(group);
}

/*
 * TS 23.247 V19.3.0 clause 7.2.9: “If a new multicast MBS group is created, the UDM shall assign a unique Internal Group ID for the multicast MBS group and include the newly assigned Internal Group ID in the Nudr_DM_Create Request message.”
 * TS 29.504 V19.8.0 clause 6.1.6: “The internal group ID allocated by the UDM for a newly created 5G VN Group already exists in the UDR.”
 */
static void test_put_with_an_internal_group_id_of_another_group_is_forbidden(void)
{
    put_group(EXT2, INT1, UE3, NULL);
    CHECK(answer.status == 403);
    CHECK_STR("INTERNAL_GROUP_ID_NOT_UNIQUE", answer.cause);
    call("GET", EXT2, NULL, NULL, NULL);
    CHECK(answer.status == 404);
}

/* TS 29.503 V19.7.0 clause 6.5.6.2.23: “Shall be present in successful PUT requests and GET responses on Nudr; otherwise shall be absent.” */
static void test_put_without_the_internal_group_id_is_a_bad_request(void)
{
    char *body = put_body(NULL, NULL, UE3, NULL);

    call("PUT", EXT2, NULL, NULL, body);
    ogs_free(body);
    CHECK(answer.status == 400);
    call("GET", EXT2, NULL, NULL, NULL);
    CHECK(answer.status == 404);
}

/*
 * TS 29.503 V19.7.0 clause 6.5.6.2.23: “When present, this IE shall indicate a list of multicast group members, each member is identified by GPSI.”
 * TS 29.571 V19.7.0 clause 5.3.2: “String representing External Group Identifier that identifies a group made up of one or more subscriptions associated to a group of IMSIs, as specified in clause 19.7.3 of TS 23.003 [7]. Pattern: "^extgroupid-[^@]+@[^@]+$"”
 * TS 29.571 V19.7.0 clause 5.3.2: “Pattern: '^[A-Fa-f0-9]{8}-[0-9]{3}-[0-9]{2,3}-([A-Fa-f0-9][A-Fa-f0-9]){1,10}$'.”
 */
static void test_put_checks_the_identifiers_and_the_members(void)
{
    char *body = put_body(INT2, NULL, UE3, NULL);

    call("PUT", "extgroupid-1002", NULL, NULL, body);               /* no "@" */
    CHECK(answer.status == 400);
    call("PUT", "extgroupid-@example.com", NULL, NULL, body);       /* nothing before the "@" */
    CHECK(answer.status == 400);
    call("PUT", "extgroupid-1002@exa@mple.com", NULL, NULL, body);  /* a second "@" */
    CHECK(answer.status == 400);
    call("PUT", "group-1002@example.com", NULL, NULL, body);        /* no prefix */
    CHECK(answer.status == 400);
    ogs_free(body);

    call("PUT", EXT2, NULL, NULL, "{\"multicastGroupMemb\":[],\"internalGroupIdentifier\":\"00000001-001-01-0a0b0c0e\"}");
    CHECK(answer.status == 400);                                    /* 1..N members */
    call("PUT", EXT2, NULL, NULL, "{\"internalGroupIdentifier\":\"00000001-001-01-0a0b0c0e\"}");
    CHECK(answer.status == 400);                                    /* the members are mandatory */
    call("PUT", EXT2, NULL, NULL, "{\"multicastGroupMemb\":[\"msisdn-1\"],\"internalGroupIdentifier\":\"0001-001-01-0a\"}");
    CHECK(answer.status == 400);                                    /* not a GroupId */
    call("PUT", EXT2, NULL, NULL, "{\"multicastGroupMemb\":[\"msisdn-1\"],\"internalGroupIdentifier\":\"00000001-001-01-0a0\"}");
    CHECK(answer.status == 400);                                    /* an odd number of hex digits */
    call("PUT", EXT2, NULL, NULL, "not json");
    CHECK(answer.status == 400);
    call("PUT", EXT2, NULL, NULL, NULL);
    CHECK(answer.status == 400);

    CHECK(udr_mbs_group_internal_group_id_is_valid("DEADBEEF-999-001-0102030405060708090a"));
    CHECK(!udr_mbs_group_internal_group_id_is_valid("DEADBEEF-99-001-0102"));
    CHECK(!udr_mbs_group_internal_group_id_is_valid("DEADBEEF-999-0001-0102"));
    CHECK(!udr_mbs_group_internal_group_id_is_valid("DEADBEEF-999-01-0102030405060708090a0b"));
    CHECK(!udr_mbs_group_internal_group_id_is_valid("DEADBEEG-999-01-0102"));
    CHECK(!udr_mbs_group_internal_group_id_is_valid(NULL));
}

/*
 * TS 29.504 V19.8.0 clause 6.1.6: “The group identifier does not exist.”
 * TS 29.500 V19.7.1 clause 5.2.7.2: “If the specified target resource does not exist, the NF shall reject the HTTP method with the HTTP status code "404 Not Found".”
 */
static void test_a_group_that_does_not_exist_is_not_found(void)
{
    const char *unknown = "extgroupid-9999@example.com";

    call("GET", unknown, NULL, NULL, NULL);
    CHECK(answer.status == 404);
    CHECK_STR("GROUP_IDENTIFIER_NOT_FOUND", answer.cause);
    call("DELETE", unknown, NULL, NULL, NULL);
    CHECK(answer.status == 404);
    CHECK_STR("GROUP_IDENTIFIER_NOT_FOUND", answer.cause);
    call("PATCH", unknown, NULL, NULL, "[{\"op\":\"add\",\"path\":\"/multicastGroupMemb/-\",\"value\":\"msisdn-1\"}]");
    CHECK(answer.status == 404);
    CHECK_STR("GROUP_IDENTIFIER_NOT_FOUND", answer.cause);
}

/*
 * TS 29.505 V19.6.0 clause 5.2.55.3.3: “Upon successful modification, there is no body in the response message.”
 * TS 29.505 V19.6.0 clause 5.2.55.3.3: “If all the modification instructions in the PATCH request have been implemented, the UDR shall respond with 204 No Content response”
 */
static void test_patch_modifies_the_members_and_the_af(void)
{
    cJSON *group;

    call("PATCH", EXT1, NULL, NULL, "[{\"op\":\"add\",\"path\":\"/multicastGroupMemb/-\",\"value\":\"msisdn-41790000003\"}]");
    CHECK(answer.status == 204);
    CHECK(answer.content == NULL);
    call("GET", EXT1, NULL, NULL, NULL);
    group = content();
    CHECK(group && num_members(group) == 3 && has_member(group, UE3));
    if (group) cJSON_Delete(group);

    call("PATCH", EXT1, NULL, NULL,
            "[{\"op\":\"remove\",\"path\":\"/multicastGroupMemb/0\"},"
            "{\"op\":\"replace\",\"path\":\"/afInstanceId\",\"value\":\"af-2\"}]");
    CHECK(answer.status == 204);
    call("GET", EXT1, NULL, NULL, NULL);
    group = content();
    CHECK(group && num_members(group) == 2 && !has_member(group, UE1) && has_member(group, UE2) && has_member(group, UE3));
    CHECK(text_is(group, "afInstanceId", "af-2"));
    CHECK(text_is(group, "internalGroupIdentifier", INT1));
    if (group) cJSON_Delete(group);

    call("PATCH", EXT1, NULL, NULL, "[{\"op\":\"remove\",\"path\":\"/afInstanceId\"}]");
    CHECK(answer.status == 204);
    call("GET", EXT1, NULL, NULL, NULL);
    group = content();
    CHECK(group && text(group, "afInstanceId") == NULL);
    if (group) cJSON_Delete(group);
}

/*
 * TS 29.505 V19.6.0 clause 5.2.55.3.3: “If one or more attributes are not allowed to be modified according to e.g. policy or local configuration, then the invalidParams attribute shall contain the JSON pointers of attributes which are not allowed to be modified, and the cause attribute shall be set to "MODIFICATION_NOT_ALLOWED", see TS 29.500 [8] table 5.2.7.2-1”
 */
static void test_patch_of_what_cannot_be_modified_is_forbidden(void)
{
    cJSON *group, *problem, *invalid;
    char *json;

    /* the Internal Group ID is assigned once; the instruction before it is not applied either */
    call("PATCH", EXT1, NULL, NULL,
            "[{\"op\":\"add\",\"path\":\"/multicastGroupMemb/-\",\"value\":\"msisdn-41790000009\"},"
            "{\"op\":\"replace\",\"path\":\"/internalGroupIdentifier\",\"value\":\"00000001-001-01-0a0b0c0f\"}]");
    CHECK(answer.status == 403);
    CHECK_STR("MODIFICATION_NOT_ALLOWED", answer.cause);
    CHECK_STR("/internalGroupIdentifier", answer.invalid_param);

    json = udr_mbs_group_problem_json(&message, &answer);
    problem = cJSON_Parse(json);
    CHECK(problem != NULL);
    if (problem) {
        invalid = cJSON_GetObjectItemCaseSensitive(problem, "invalidParams");
        CHECK(cJSON_GetArraySize(invalid) == 1);
        CHECK_STR("/internalGroupIdentifier", text(cJSON_GetArrayItem(invalid, 0), "param"));
        CHECK_STR("MODIFICATION_NOT_ALLOWED", text(problem, "cause"));
        CHECK(cJSON_GetObjectItemCaseSensitive(problem, "status") &&
                cJSON_GetObjectItemCaseSensitive(problem, "status")->valueint == 403);
        cJSON_Delete(problem);
    }
    ogs_free(json);

    call("GET", EXT1, NULL, NULL, NULL);
    group = content();
    CHECK(group && num_members(group) == 2 && !has_member(group, "msisdn-41790000009"));
    CHECK(text_is(group, "internalGroupIdentifier", INT1));
    if (group) cJSON_Delete(group);

    call("PATCH", EXT1, NULL, NULL, "[{\"op\":\"replace\",\"path\":\"/somethingElse\",\"value\":\"x\"}]");
    CHECK(answer.status == 403);
    CHECK_STR("/somethingElse", answer.invalid_param);

    /* a group has at least one member (1..N) */
    call("PATCH", EXT1, NULL, NULL,
            "[{\"op\":\"remove\",\"path\":\"/multicastGroupMemb/0\"},{\"op\":\"remove\",\"path\":\"/multicastGroupMemb/0\"}]");
    CHECK(answer.status == 403);
    call("GET", EXT1, NULL, NULL, NULL);
    group = content();
    CHECK(group && num_members(group) == 2);
    if (group) cJSON_Delete(group);

    call("PATCH", EXT1, NULL, NULL, "{\"op\":\"add\"}");
    CHECK(answer.status == 400);
}

/*
 * TS 29.505 V19.6.0 clause 5.2.54.3.1: “Only those group's data are retrieved of which at least one of the GPSIs is a member”
 * TS 29.505 V19.6.0 clause 5.2.54.3.1: “If the resource does not contain any keys, the response consists of an empty JSON object (empty map).”
 */
static void test_the_collection_is_read_by_gpsi(void)
{
    cJSON *map;
    char *gpsis;

    put_group(EXT2, INT2, UE3, NULL);
    CHECK(answer.status == 201);

    call("GET", NULL, NULL, NULL, NULL);                            /* no filter: every group */
    map = content();
    CHECK(map && cJSON_GetArraySize(map) == 2);
    CHECK(map && cJSON_GetObjectItemCaseSensitive(map, EXT1) && cJSON_GetObjectItemCaseSensitive(map, EXT2));
    if (map) cJSON_Delete(map);

    call("GET", NULL, UE3, NULL, NULL);
    CHECK(answer.status == 200);
    map = content();
    CHECK(map && cJSON_GetArraySize(map) == 2);                     /* UE3 is in both groups since the PATCH above */
    if (map) cJSON_Delete(map);

    call("GET", NULL, UE2, NULL, NULL);
    map = content();
    CHECK(map && cJSON_GetArraySize(map) == 1 && cJSON_GetObjectItemCaseSensitive(map, EXT1));
    CHECK(map && cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(map, EXT1), "multicastGroupMemb"));
    CHECK(map && text_is(cJSON_GetObjectItemCaseSensitive(map, EXT1), "internalGroupIdentifier", INT1));
    if (map) cJSON_Delete(map);

    gpsis = ogs_msprintf("%s,%s", UE1, "msisdn-41790000077");       /* "style: form, explode: false": a comma separated list */
    call("GET", NULL, gpsis, NULL, NULL);
    CHECK(answer.status == 200);
    CHECK_STR("{}", answer.content);                                /* UE1 was removed from the group, no other */
    ogs_free(gpsis);

    gpsis = ogs_msprintf("%s,%s", UE1, UE2);
    call("GET", NULL, gpsis, NULL, NULL);
    map = content();
    CHECK(map && cJSON_GetArraySize(map) == 1 && cJSON_GetObjectItemCaseSensitive(map, EXT1));
    if (map) cJSON_Delete(map);
    ogs_free(gpsis);
}

/*
 * TS 29.505 V19.6.0 clause 5.2.56.3.1: “Return those 5G MBS groups whose Internal Group ID corresponds with any of the Group IDs in this list.”
 */
static void test_the_groups_are_read_by_internal_group_id(void)
{
    cJSON *map;
    char *ids;

    call("GET", "internal", NULL, INT2, NULL);
    CHECK(answer.status == 200);
    map = content();
    CHECK(map && cJSON_GetArraySize(map) == 1 && cJSON_GetObjectItemCaseSensitive(map, EXT2));
    if (map) cJSON_Delete(map);

    ids = ogs_msprintf("%s,%s", INT1, INT2);
    call("GET", "internal", NULL, ids, NULL);
    map = content();
    CHECK(map && cJSON_GetArraySize(map) == 2);
    if (map) cJSON_Delete(map);
    ogs_free(ids);

    call("GET", "internal", NULL, "00000001-001-01-ffffffff", NULL);
    CHECK(answer.status == 200);
    CHECK_STR("{}", answer.content);

    /* internal-group-ids is mandatory (1..N) and its values are GroupId */
    call("GET", "internal", NULL, NULL, NULL);
    CHECK(answer.status == 400);
    call("GET", "internal", NULL, "not-a-group-id", NULL);
    CHECK(answer.status == 400);
}

/* TS 29.505 V19.6.0 clause 5.2.55.3.2: “Upon success, an empty response body shall be returned.” */
static void test_delete_removes_the_group(void)
{
    call("DELETE", EXT1, NULL, NULL, NULL);
    CHECK(answer.status == 204);
    CHECK(answer.content == NULL);
    call("GET", EXT1, NULL, NULL, NULL);
    CHECK(answer.status == 404);
    call("DELETE", EXT1, NULL, NULL, NULL);
    CHECK(answer.status == 404);

    /* its Internal Group ID is free again */
    put_group(EXT1, INT1, UE1, NULL);
    CHECK(answer.status == 201);
}

/*
 * TS 29.505 V19.6.0 clause 5.2.54.2: “Resource URI: {apiRoot}/nudr-dr/<apiVersion>/subscription-data/group-data/mbs-group-membership”
 * TS 29.505 V19.6.0 clause 5.2.56.2: “Resource URI: {apiRoot}/nudr-dr/<apiVersion>/subscription-data/group-data/mbs-group-membership/internal”
 */
static void test_the_resources_and_methods(void)
{
    call("PUT", NULL, NULL, NULL, "{}");                            /* the collection has GET only */
    CHECK(answer.status == 405);
    call("DELETE", "internal", NULL, NULL, NULL);
    CHECK(answer.status == 405);
    call("POST", EXT1, NULL, NULL, "{}");
    CHECK(answer.status == 405);
    call("GET", "pp-profile-data", NULL, NULL, NULL);               /* clause 5.2.57: not kept here */
    CHECK(answer.status == 501);

    udr_mbs_group_answer_clear(&answer);
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)"GET";
    message.h.resource.component[0] = (char *)"subscription-data";
    message.h.resource.component[1] = (char *)"imsi-001010000000001";
    message.h.resource.component[2] = (char *)"mbs-group-membership";
    udr_mbs_group_route(store, &message, NULL, NULL, NULL, &answer);
    CHECK(answer.status == 404);                                    /* "group-data" is the fixed part of the path */
}

/* The request as the SBI server hands it to the UDR: read by the sbi library (ogs_sbi_parse_request()), the body kept as it came */
static void test_the_requests_are_read_by_the_sbi_library(void)
{
    ogs_sbi_request_t *request;
    ogs_sbi_message_t parsed;
    const char *uri = "/nudr-dr/v1/subscription-data/group-data/mbs-group-membership/extgroupid-1003@example.com";
    const char *body = "{\"multicastGroupMemb\":[\"msisdn-41790000004\"],\"internalGroupIdentifier\":\"00000001-001-01-0a0b0c10\"}";
    const char *patch = "[{\"op\":\"add\",\"path\":\"/multicastGroupMemb/-\",\"value\":\"msisdn-41790000005\"}]";
    cJSON *group;

    request = ogs_sbi_request_new();
    request->h.method = ogs_strdup("PUT");
    request->h.uri = ogs_strdup(uri);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    request->http.content = ogs_strdup(body);
    request->http.content_length = strlen(body);
    memset(&parsed, 0, sizeof(parsed));
    CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
    CHECK_STR("nudr-dr", parsed.h.service.name);
    CHECK_STR("subscription-data", parsed.h.resource.component[0]);
    CHECK_STR("group-data", parsed.h.resource.component[1]);
    CHECK_STR("mbs-group-membership", parsed.h.resource.component[2]);
    CHECK_STR("extgroupid-1003@example.com", parsed.h.resource.component[3]);
    udr_mbs_group_answer_clear(&answer);
    udr_mbs_group_route(store, &parsed, NULL, NULL, request->http.content, &answer);
    CHECK(answer.status == 201);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    request = ogs_sbi_request_new();
    request->h.method = ogs_strdup("PATCH");
    request->h.uri = ogs_strdup(uri);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_PATCH_TYPE);
    request->http.content = ogs_strdup(patch);
    request->http.content_length = strlen(patch);
    memset(&parsed, 0, sizeof(parsed));
    CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
    udr_mbs_group_answer_clear(&answer);
    udr_mbs_group_route(store, &parsed, NULL, NULL, request->http.content, &answer);
    CHECK(answer.status == 204);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    request = ogs_sbi_request_new();
    request->h.method = ogs_strdup("GET");
    request->h.uri = ogs_strdup("/nudr-dr/v1/subscription-data/group-data/mbs-group-membership");
    ogs_sbi_header_set(request->http.params, "gpsis", "msisdn-41790000005");
    memset(&parsed, 0, sizeof(parsed));
    CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
    udr_mbs_group_answer_clear(&answer);
    udr_mbs_group_route(store, &parsed, ogs_hash_get(request->http.params, "gpsis", OGS_HASH_KEY_STRING), NULL, NULL, &answer);
    CHECK(answer.status == 200);
    group = content();
    CHECK(group && cJSON_GetArraySize(group) == 1 && cJSON_GetObjectItemCaseSensitive(group, "extgroupid-1003@example.com"));
    if (group) cJSON_Delete(group);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    call("DELETE", "extgroupid-1003@example.com", NULL, NULL, NULL);
    CHECK(answer.status == 204);
}

int main(void)
{
    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_FATAL);
    ogs_sbi_message_init(8, 8);
    store = udr_mbs_group_store_memory();

    test_put_creates_the_group();
    test_put_on_an_existing_group_is_forbidden();
    test_put_with_an_internal_group_id_of_another_group_is_forbidden();
    test_put_without_the_internal_group_id_is_a_bad_request();
    test_put_checks_the_identifiers_and_the_members();
    test_a_group_that_does_not_exist_is_not_found();
    test_patch_modifies_the_members_and_the_af();
    test_patch_of_what_cannot_be_modified_is_forbidden();
    test_the_collection_is_read_by_gpsi();
    test_the_groups_are_read_by_internal_group_id();
    test_delete_removes_the_group();
    test_the_resources_and_methods();
    test_the_requests_are_read_by_the_sbi_library();

    udr_mbs_group_answer_clear(&answer);
    udr_mbs_group_store_memory_final(store);
    ogs_sbi_message_final();
    ogs_core_terminate();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
