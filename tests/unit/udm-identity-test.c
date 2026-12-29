/*
 * Unit tests of the Nudm_SDM operations that translate the identifiers (src/udm/identity.c): the Identifier Translation of
 * TS 29.503 clause 5.2.2.2.10 (resource id-translation-result, clause 6.1.3.12) and the group identifiers (resource
 * group-identifiers, clause 6.1.3.20). The UDM answers from the data of the UDR (TS 29.505 clauses 5.2.23 and 5.2.33), which these
 * tests give as arguments; they need no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test udm-identity`.
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "identity.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_INT(expected, actual) do { \
    long e_ = (long)(expected), a_ = (long)(actual); \
    checks++; \
    if (e_ != a_) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected %ld got %ld\n", __FILE__, __LINE__, e_, a_); \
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

static OpenAPI_identity_data_t *identity_data_of(const char *text)
{
    cJSON *json = cJSON_Parse(text);
    OpenAPI_identity_data_t *data = json ? OpenAPI_identity_data_parseFromJSON(json) : NULL;

    if (json) cJSON_Delete(json);
    CHECK(data != NULL);
    return data;
}

static OpenAPI_group_identifiers_t *group_of(const char *text)
{
    cJSON *json = cJSON_Parse(text);
    OpenAPI_group_identifiers_t *data = json ? OpenAPI_group_identifiers_parseFromJSON(json) : NULL;

    if (json) cJSON_Delete(json);
    CHECK(data != NULL);
    return data;
}

static int count_of(const OpenAPI_list_t *list)
{
    return list ? (int)list->count : 0;
}

static const char *at(const OpenAPI_list_t *list, int index)
{
    OpenAPI_lnode_t *node = NULL;
    int i = 0;

    if (!list) return NULL;
    OpenAPI_list_for_each((OpenAPI_list_t *)list, node)
        if (i++ == index) return node->data;
    return NULL;
}

/*
 * TS 29.503 V19.7.0 clause 5.2.2.2.10: “The request contains the UE's identity (/{ueId}) which shall be a SUPI or GPSI and the type of the requested information (/id-translation-result).”
 * TS 29.503 V19.7.0 clause 6.1.3.12.3.1: “Upon success, a response body containing the SUPI and optionally the MSISDN shall be returned.”
 * The UDM answers the GPSI with the SUPI that the UDR has for it, and the other SUPIs of the UE as additional SUPIs.
 */
static void test_a_gpsi_is_translated_to_the_supi(void)
{
    OpenAPI_identity_data_t *data = identity_data_of("{\"supiList\":[\"imsi-001010000000001\",\"imsi-001010000000002\"]}");
    udm_identity_answer_t answer;

    udm_identity_translate("msisdn-33612345678", NULL, NULL, data, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.result != NULL);
    if (answer.result) {
        CHECK_STR("imsi-001010000000001", answer.result->supi);
        CHECK(answer.result->gpsi == NULL);
        CHECK_INT(1, count_of(answer.result->additional_supis));
        CHECK_STR("imsi-001010000000002", at(answer.result->additional_supis, 0));
    }
    udm_identity_answer_clear(&answer);
    OpenAPI_identity_data_free(data);

    /* the data of the UDR has no SUPI: nothing to answer with */
    data = identity_data_of("{\"gpsiList\":[\"msisdn-1\"]}");
    udm_identity_translate("msisdn-33612345678", NULL, NULL, data, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    CHECK_STR("DATA_NOT_FOUND", answer.cause);
    udm_identity_answer_clear(&answer);
    OpenAPI_identity_data_free(data);
}

/*
 * TS 29.503 V19.7.0 clause 5.2.2.2.10: “If the expected result of identifier translation is GPSI and the AF specific query parameters (e.g. af-id, app-port-id, mtc-provider-info, etc) are provided, the UDM shall take the provided AF specific information into account to determine the GPSI to be returned for the UE.”
 * TS 29.503 V19.7.0 clause 6.1.3.12.3.1: “Indicates the requested GPSI type, and it may be included when the ueId variable in the resource URI is a SUPI.”
 * The SUPI is answered with the GPSI of the AF when the UDR has one for the AF, else with the MSISDN, and the other GPSIs of the
 * requested type as additional GPSIs.
 */
static void test_a_supi_is_translated_to_the_gpsi_of_the_af(void)
{
    OpenAPI_identity_data_t *data = identity_data_of("{\"gpsiList\":[\"msisdn-33612345678\",\"extid-a@example.com\","
            "\"extid-b@example.com\"],\"afIdGpsis\":{\"af-2\":\"extid-for-af2@example.com\"}}");
    udm_identity_answer_t answer;

    udm_identity_translate("imsi-001010000000001", NULL, NULL, data, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    if (answer.result) {
        CHECK_STR("imsi-001010000000001", answer.result->supi);
        CHECK_STR("msisdn-33612345678", answer.result->gpsi);
        CHECK_INT(2, count_of(answer.result->additional_gpsis));
    }
    udm_identity_answer_clear(&answer);

    udm_identity_translate("imsi-001010000000001", "af-2", NULL, data, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.result != NULL);
    if (answer.result) {
        CHECK_STR("extid-for-af2@example.com", answer.result->gpsi);
        CHECK_INT(3, count_of(answer.result->additional_gpsis));
    }
    udm_identity_answer_clear(&answer);

    udm_identity_translate("imsi-001010000000001", NULL, "EXT_ID", data, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    if (answer.result) {
        CHECK_STR("extid-a@example.com", answer.result->gpsi);
        CHECK_INT(1, count_of(answer.result->additional_gpsis));
    }
    udm_identity_answer_clear(&answer);
    OpenAPI_identity_data_free(data);

    /* no GPSI of the requested type */
    data = identity_data_of("{\"gpsiList\":[\"msisdn-33612345678\"]}");
    udm_identity_translate("imsi-001010000000001", NULL, "EXT_ID", data, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    udm_identity_answer_clear(&answer);
    OpenAPI_identity_data_free(data);
}

/*
 * TS 29.503 V19.7.0 clause 5.2.2.2.10: “If the AF included in the request is not allowed to perform this operation for the UE, HTTP status code "403 Forbidden" shall be returned including additional error information in the response body (in the "ProblemDetails" element).”
 * TS 29.503 V19.7.0 clause 6.1.3.12.3.1: “If not present, additional authorization on AF indentifier is not required (see TS 23.502 [3] clause 4.15.6.8)”
 * TS 29.505 V19.6.0 clause 5.4.2.7: “The absence of this IE indicates that any AF is allowed to retrieve them.”
 * The AF that the UDR does not list is AF_NOT_ALLOWED; a request without af-id and a UE without a list are not restricted.
 */
static void test_an_af_that_is_not_allowed_is_refused(void)
{
    OpenAPI_identity_data_t *data = identity_data_of("{\"supiList\":[\"imsi-001010000000001\"],\"allowedAfIds\":[\"af-1\"]}");
    udm_identity_answer_t answer;

    udm_identity_translate("extid-ue@example.com", "af-9", NULL, data, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK_STR("AF_NOT_ALLOWED", answer.cause);
    CHECK(answer.result == NULL);
    udm_identity_answer_clear(&answer);

    udm_identity_translate("extid-ue@example.com", "af-1", NULL, data, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    udm_identity_answer_clear(&answer);

    udm_identity_translate("extid-ue@example.com", NULL, NULL, data, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    udm_identity_answer_clear(&answer);
    OpenAPI_identity_data_free(data);

    data = identity_data_of("{\"supiList\":[\"imsi-001010000000001\"]}");
    udm_identity_translate("extid-ue@example.com", "af-9", NULL, data, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    udm_identity_answer_clear(&answer);
    OpenAPI_identity_data_free(data);
}

/*
 * TS 29.503 V19.7.0 clause 6.1.3.20.3.1: “Upon success, a response body containing the group identifier(s) shall be returned.”
 * TS 29.503 V19.7.0 clause 6.1.3.20.3.1: “If not present, additional authorization on AF indentifier is not required (see TS 23.502 [3] clause 4.15.6.8)”
 * The UDM answers the group with the identifiers that the UDR has for it and keeps the AFs of the UDR to itself; an AF that the
 * UDR does not list is AF_NOT_ALLOWED.
 */
static void test_the_group_identifiers_are_answered_to_an_allowed_af(void)
{
    udm_identity_answer_t answer;
    OpenAPI_group_identifiers_t *group = group_of("{\"extGroupId\":\"extgroupid-g1@example.com\","
            "\"intGroupId\":\"8d4f0c6c-0a3c-4e5c-8b6d-8c0f4f3a0b11\",\"allowedAfIds\":[\"af-1\"],"
            "\"ueIdList\":[{\"supi\":\"imsi-001010000000001\"}]}");

    udm_group_identifiers_answer("af-1", group, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.group != NULL);
    if (answer.group) {
        CHECK_STR("8d4f0c6c-0a3c-4e5c-8b6d-8c0f4f3a0b11", answer.group->int_group_id);
        CHECK(answer.group->allowed_af_ids == NULL);
        CHECK_INT(1, count_of(answer.group->ue_id_list));
    }
    udm_identity_answer_clear(&answer);

    group = group_of("{\"extGroupId\":\"extgroupid-g1@example.com\",\"intGroupId\":\"x\",\"allowedAfIds\":[\"af-1\"]}");
    udm_group_identifiers_answer("af-9", group, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK_STR("AF_NOT_ALLOWED", answer.cause);
    udm_identity_answer_clear(&answer);

    group = group_of("{\"extGroupId\":\"extgroupid-g1@example.com\",\"intGroupId\":\"x\",\"allowedAfIds\":[\"af-1\"]}");
    udm_group_identifiers_answer(NULL, group, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    udm_identity_answer_clear(&answer);
}

static void parse_get(ogs_sbi_message_t *parsed, const char *uri, const char *name, const char *value, const char *name2,
        const char *value2)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudm_sdm);
    message.h.api.version = (char *)OGS_SBI_API_V2;
    message.h.resource.component[0] = (char *)"x";
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    if (!request) {
        memset(parsed, 0, sizeof(*parsed));
        return;
    }
    if (name) ogs_sbi_header_set(request->http.params, name, value);
    if (name2) ogs_sbi_header_set(request->http.params, name2, value2);
    ogs_sbi_header_free(&request->h);
    memset(&request->h, 0, sizeof(request->h));
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
    request->h.uri = ogs_strdup(uri);
    CHECK_INT(OGS_OK, ogs_sbi_parse_request(parsed, request));
    ogs_sbi_request_free(request);
}

/*
 * TS 29.503 V19.7.0 clause 6.1.3.12.2: “Resource URI: {apiRoot}/nudm-sdm/<apiVersion>/{ueId}/id-translation-result”
 * TS 29.503 V19.7.0 clause 6.1.3.20.3.1: “Either ext-group-id or int-group-id shall be present in the request.”
 * The requests are told from the others of the service, a GPSI as {ueId} included, and the query parameters are the request that
 * the UDM keeps until the UDR has answered; a request that cannot be answered is refused.
 */
static void test_the_requests_of_the_identifiers(void)
{
    ogs_sbi_message_t parsed;
    udm_identity_t *identity;
    int status = 0;
    const char *title = NULL, *cause = NULL;

    parse_get(&parsed, "/nudm-sdm/v2/msisdn-33612345678/id-translation-result", "af-id", "af-1", "requested-gpsi-type", "EXT_ID");
    CHECK(udm_identity_is_request(&parsed));
    identity = udm_identity_new(&parsed, &status, &title, &cause);
    CHECK(identity != NULL);
    if (identity) {
        CHECK(!identity->group);
        CHECK_STR("msisdn-33612345678", identity->ue_id);
        CHECK_STR("af-1", identity->af_id);
        CHECK_STR("EXT_ID", identity->requested_gpsi_type);
        udm_identity_free(identity);
    }
    ogs_sbi_message_free(&parsed);

    parse_get(&parsed, "/nudm-sdm/v2/group-data/group-identifiers", "ext-group-id", "extgroupid-g1@example.com", "ue-id-ind", "true");
    CHECK(udm_identity_is_request(&parsed));
    identity = udm_identity_new(&parsed, &status, &title, &cause);
    CHECK(identity != NULL);
    if (identity) {
        CHECK(identity->group && identity->ue_id == NULL && identity->ue_id_ind);
        CHECK_STR("extgroupid-g1@example.com", identity->ext_group_id);
        udm_identity_free(identity);
    }
    ogs_sbi_message_free(&parsed);

    parse_get(&parsed, "/nudm-sdm/v2/group-data/group-identifiers", NULL, NULL, NULL, NULL);
    CHECK(udm_identity_is_request(&parsed));
    identity = udm_identity_new(&parsed, &status, &title, &cause);
    CHECK(identity == NULL);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, status);
    CHECK_STR("MANDATORY_QUERY_PARAM_MISSING", cause);
    ogs_sbi_message_free(&parsed);

    parse_get(&parsed, "/nudm-sdm/v2/imsi-001010000000001/id-translation-result", "requested-gpsi-type", "OTHER", NULL, NULL);
    identity = udm_identity_new(&parsed, &status, &title, &cause);
    CHECK(identity == NULL);
    CHECK_STR("INVALID_QUERY_PARAM", cause);
    ogs_sbi_message_free(&parsed);

    /* the other resources of the service are not these requests */
    parse_get(&parsed, "/nudm-sdm/v2/imsi-001010000000001/am-data", NULL, NULL, NULL, NULL);
    CHECK(!udm_identity_is_request(&parsed));
    ogs_sbi_message_free(&parsed);
}

/*
 * TS 29.505 V19.6.0 clause 5.2.23.1: “It is queried by the UDM by GPSI or SUPI.”
 * TS 29.505 V19.6.0 clause 5.2.33.3.1: “Either the ext-group-id or the int-group-id shall be present in the request.”
 * The UDM queries the UDR with the identifier of the request as {ueId} of the identity data, and with the group of the request.
 */
static void test_the_udm_queries_the_udr(void)
{
    ogs_sbi_message_t parsed;
    udm_ue_t carrier;
    ogs_sbi_request_t *request;
    int status = 0;
    const char *title = NULL, *cause = NULL;

    memset(&carrier, 0, sizeof(carrier));

    parse_get(&parsed, "/nudm-sdm/v2/extid-ue3@example.com/id-translation-result", NULL, NULL, NULL, NULL);
    carrier.identity = udm_identity_new(&parsed, &status, &title, &cause);
    ogs_sbi_message_free(&parsed);
    CHECK(carrier.identity != NULL);
    request = carrier.identity ? udm_nudr_dr_build_query_identity_data(&carrier, NULL) : NULL;
    CHECK(request != NULL);
    if (request) {
        CHECK_STR(OGS_SBI_HTTP_METHOD_GET, request->h.method);
        CHECK_STR("nudr-dr", request->h.service.name);
        CHECK_STR("v1", request->h.api.version);
        CHECK_STR("subscription-data", request->h.resource.component[0]);
        CHECK_STR("extid-ue3@example.com", request->h.resource.component[1]);
        CHECK_STR("identity-data", request->h.resource.component[2]);
        ogs_sbi_request_free(request);
    }
    if (carrier.identity) udm_identity_free(carrier.identity);

    parse_get(&parsed, "/nudm-sdm/v2/group-data/group-identifiers", "ext-group-id", "extgroupid-g1@example.com", "ue-id-ind", "true");
    carrier.identity = udm_identity_new(&parsed, &status, &title, &cause);
    ogs_sbi_message_free(&parsed);
    CHECK(carrier.identity != NULL);
    request = carrier.identity ? udm_nudr_dr_build_query_group_identifiers(&carrier, NULL) : NULL;
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("group-data", request->h.resource.component[1]);
        CHECK_STR("group-identifiers", request->h.resource.component[2]);
        CHECK_STR("extgroupid-g1@example.com", ogs_hash_get(request->http.params, "ext-group-id", OGS_HASH_KEY_STRING));
        CHECK_STR("true", ogs_hash_get(request->http.params, "ue-id-ind", OGS_HASH_KEY_STRING));
        ogs_sbi_request_free(request);
    }
    if (carrier.identity) udm_identity_free(carrier.identity);
}

/* The context that carries a request is not a UE of the UDM: no SUPI finds it, and it goes with its request */
static void test_the_context_of_a_request_goes_with_the_request(void)
{
    ogs_sbi_message_t parsed;
    udm_identity_t *identity;
    udm_ue_t *carrier;
    ogs_pool_id_t id;
    int status = 0;
    const char *title = NULL, *cause = NULL;

    parse_get(&parsed, "/nudm-sdm/v2/msisdn-33612345678/id-translation-result", NULL, NULL, NULL, NULL);
    identity = udm_identity_new(&parsed, &status, &title, &cause);
    ogs_sbi_message_free(&parsed);
    CHECK(identity != NULL);
    if (!identity) return;
    carrier = udm_ue_add_identity(identity);
    CHECK(carrier != NULL);
    if (!carrier) {
        udm_identity_free(identity);
        return;
    }
    id = carrier->id;
    CHECK(udm_ue_find_by_id(id) == carrier);
    CHECK(udm_ue_find_by_supi(carrier->supi) == NULL);
    udm_ue_remove(carrier);
    CHECK(udm_ue_find_by_id(id) == NULL);
}

int main(void)
{
    char dir[96] = "/tmp/udm-identity-test-XXXXXX";
    char path[128];
    FILE *fp;
    const char *argv[] = { "udm-identity", "-c", path, NULL };
    const char *tmp = getenv("TMPDIR");

    if (tmp && strlen(tmp) < 40) snprintf(dir, sizeof(dir), "%s/udm-identity-XXXXXX", tmp);
    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/udm.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\nudm:\n  sbi:\n    server:\n      - address: 127.0.0.12\n        port: 7777\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    udm_context_init();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);
    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);

    test_a_gpsi_is_translated_to_the_supi();
    test_a_supi_is_translated_to_the_gpsi_of_the_af();
    test_an_af_that_is_not_allowed_is_refused();
    test_the_group_identifiers_are_answered_to_an_allowed_af();
    test_the_requests_of_the_identifiers();
    test_the_udm_queries_the_udr();
    test_the_context_of_a_request_goes_with_the_request();

    ogs_sbi_message_final();
    udm_context_final();
    printf("udm-identity: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
