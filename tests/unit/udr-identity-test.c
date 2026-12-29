/*
 * Unit tests of the identity data and the group identifiers that the UDR holds for the UDM (src/udr/identity.c and the message
 * handling of lib/sbi): the resources IdentityData and GroupIdentifiers of TS 29.505 clauses 5.2.23 and 5.2.33 and the data types
 * of clauses 5.4.2.7 and 5.4.2.35. The subscriber database is replaced by a table, the rest needs no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test udr-identity`.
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

/* The subscriber database: a subscriber with an MSISDN, and one without */
int __wrap_ogs_dbi_msisdn_data(char *imsi_or_msisdn_bcd, ogs_msisdn_data_t *msisdn_data);

int __wrap_ogs_dbi_msisdn_data(char *imsi_or_msisdn_bcd, ogs_msisdn_data_t *msisdn_data)
{
    memset(msisdn_data, 0, sizeof(*msisdn_data));
    if (!strcmp(imsi_or_msisdn_bcd, "001010000000001") || !strcmp(imsi_or_msisdn_bcd, "33612345678")) {
        strcpy(msisdn_data->imsi.bcd, "001010000000001");
        strcpy(msisdn_data->msisdn[0].bcd, "33612345678");
        msisdn_data->num_of_msisdn = 1;
        return OGS_OK;
    }
    if (!strcmp(imsi_or_msisdn_bcd, "001010000000002")) {
        strcpy(msisdn_data->imsi.bcd, "001010000000002");
        return OGS_OK;
    }
    return OGS_ERROR;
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

static const char *mapped(const OpenAPI_list_t *map, const char *key)
{
    OpenAPI_lnode_t *node = NULL;

    if (!map) return NULL;
    OpenAPI_list_for_each((OpenAPI_list_t *)map, node) {
        OpenAPI_map_t *item = node->data;

        if (item && !strcmp(item->key, key)) return item->value;
    }
    return NULL;
}

/*
 * TS 29.505 V19.6.0 clause 5.2.23.1: “It is queried by the UDM by GPSI or SUPI.”
 * TS 29.505 V19.6.0 clause 5.4.2.7: “Gpsi list corresponding to the provided supi ueId.”
 * TS 29.505 V19.6.0 clause 5.4.2.7: “Zero or one MSISDN and/or zero or more external Identifiers may be included.”
 * The identity data of a SUPI has the GPSIs of the subscriber: the MSISDN that the subscriber database holds, and the external
 * identifiers that the operator provisions in the udr.yaml section identityData.
 */
static void test_the_identity_data_of_a_supi_has_its_gpsis(void)
{
    udr_identity_answer_t answer;

    udr_identity_data_query("imsi-001010000000001", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.identity_data && answer.identity_data->supi_list == NULL);
    if (answer.identity_data) {
        CHECK_INT(1, count_of(answer.identity_data->gpsi_list));
        CHECK_STR("msisdn-33612345678", at(answer.identity_data->gpsi_list, 0));
        CHECK(answer.identity_data->allowed_af_ids == NULL);
    }
    udr_identity_answer_clear(&answer);

    udr_identity_data_query("imsi-001010000000003", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    if (answer.identity_data) {
        CHECK_INT(1, count_of(answer.identity_data->gpsi_list));
        CHECK_STR("extid-ue3@example.com", at(answer.identity_data->gpsi_list, 0));
        CHECK_STR("extid-ue3-af1@example.com", mapped(answer.identity_data->af_id_gpsis, "af-1"));
    }
    udr_identity_answer_clear(&answer);
}

/*
 * TS 29.505 V19.6.0 clause 5.4.2.7: “Supi list corresponding to the provided gpsi ueId.”
 * TS 29.505 V19.6.0 clause 5.4.2.7: “The absence of this IE indicates that any AF is allowed to retrieve them.”
 * The identity data of a GPSI has the SUPIs of the subscriber, and the AFs that are allowed to get them when the operator names
 * them.
 */
static void test_the_identity_data_of_a_gpsi_has_its_supis_and_the_allowed_afs(void)
{
    udr_identity_answer_t answer;

    udr_identity_data_query("msisdn-33612345678", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    if (answer.identity_data) {
        CHECK_INT(1, count_of(answer.identity_data->supi_list));
        CHECK_STR("imsi-001010000000001", at(answer.identity_data->supi_list, 0));
        CHECK(answer.identity_data->gpsi_list == NULL && answer.identity_data->allowed_af_ids == NULL);
    }
    udr_identity_answer_clear(&answer);

    udr_identity_data_query("extid-ue3@example.com", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    if (answer.identity_data) {
        CHECK_STR("imsi-001010000000003", at(answer.identity_data->supi_list, 0));
        CHECK_INT(1, count_of(answer.identity_data->allowed_af_ids));
        CHECK_STR("af-1", at(answer.identity_data->allowed_af_ids, 0));
    }
    udr_identity_answer_clear(&answer);

    /* the AF identifier of an AF specific GPSI finds the UE too */
    udr_identity_data_query("extid-ue3-af1@example.com", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.identity_data && count_of(answer.identity_data->supi_list) == 1);
    udr_identity_answer_clear(&answer);
}

/*
 * TS 29.505 V19.6.0 clause 5.2.23.3.1: “If the ueId does not exist, a response code of 404 Not Found shall be returned.”
 * The ueId that no subscriber has is USER_NOT_FOUND; the subscriber that has no identity to give is DATA_NOT_FOUND.
 */
static void test_an_unknown_ue_id_is_not_found(void)
{
    udr_identity_answer_t answer;

    udr_identity_data_query("imsi-001010000099999", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    CHECK_STR("USER_NOT_FOUND", answer.cause);
    CHECK(answer.identity_data == NULL);
    udr_identity_answer_clear(&answer);

    udr_identity_data_query("extid-nobody@example.com", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    CHECK_STR("USER_NOT_FOUND", answer.cause);
    udr_identity_answer_clear(&answer);

    udr_identity_data_query("imsi-001010000000002", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    CHECK_STR("DATA_NOT_FOUND", answer.cause);
    udr_identity_answer_clear(&answer);
}

/*
 * TS 29.505 V19.6.0 clause 5.4.2.35: “This IE shall contain the Internal Group ID associated to the provided External Group ID..”
 * TS 29.505 V19.6.0 clause 5.4.2.35: “This IE shall contain a list of the UE identifiers that belong to the provided Internal/External Group ID if they are required.”
 * TS 29.505 V19.6.0 clause 5.2.33.3.1: “Upon success, a response body containing the group identifier(s) shall be returned.”
 * The group that the External Group ID names answers with its Internal Group ID; the members come with it when they are
 * required.
 */
static void test_the_group_identifiers_of_a_group(void)
{
    udr_identity_answer_t answer;
    OpenAPI_ue_id_t *ue = NULL;

    udr_group_identifiers_query("extgroupid-g1@example.com", NULL, false, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.group_identifiers != NULL);
    if (answer.group_identifiers) {
        CHECK_STR("8d4f0c6c-0a3c-4e5c-8b6d-8c0f4f3a0b11", answer.group_identifiers->int_group_id);
        CHECK(answer.group_identifiers->ue_id_list == NULL);
        CHECK_STR("af-1", at(answer.group_identifiers->allowed_af_ids, 0));
    }
    udr_identity_answer_clear(&answer);

    udr_group_identifiers_query(NULL, "8d4f0c6c-0a3c-4e5c-8b6d-8c0f4f3a0b11", true, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    if (answer.group_identifiers) {
        CHECK_STR("extgroupid-g1@example.com", answer.group_identifiers->ext_group_id);
        CHECK_INT(2, count_of(answer.group_identifiers->ue_id_list));
        ue = (OpenAPI_ue_id_t *)answer.group_identifiers->ue_id_list->first->data;
        CHECK(ue && ue->supi && !strcmp(ue->supi, "imsi-001010000000001"));
    }
    udr_identity_answer_clear(&answer);
}

/*
 * TS 29.505 V19.6.0 clause 5.2.33.3.1: “If the ueId does not exist, a response code of 404 Not Found shall be returned.”
 * A group that the UDR does not hold is GROUP_IDENTIFIER_NOT_FOUND.
 */
static void test_an_unknown_group_is_not_found(void)
{
    udr_identity_answer_t answer;

    udr_group_identifiers_query("extgroupid-none@example.com", NULL, false, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    CHECK_STR("GROUP_IDENTIFIER_NOT_FOUND", answer.cause);
    udr_identity_answer_clear(&answer);

    /* both identifiers have to name the same group */
    udr_group_identifiers_query("extgroupid-g1@example.com", "another-group", false, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    udr_identity_answer_clear(&answer);
}

/* The udr.yaml entries that are not identity data or group identifiers are refused */
static void test_the_entries_that_are_not_the_data_types_are_refused(void)
{
    CHECK(!udr_identity_add("{\"gpsiList\":[\"msisdn-1\"]}"));
    CHECK(!udr_identity_add("{\"supi\":\"imsi-001010000000009\",\"gpsiList\":[1]}"));
    CHECK(!udr_identity_add("{\"supi\":\"imsi-001010000000009\",\"afIdGpsis\":[\"x\"]}"));
    CHECK(!udr_identity_add("[]"));
    CHECK(!udr_group_identifiers_add("{\"ueIdList\":[{\"supi\":\"imsi-001010000000001\"}]}"));
    CHECK(!udr_group_identifiers_add("{\"extGroupId\":\"g\",\"ueIdList\":[{\"gpsiList\":[\"msisdn-1\"]}]}"));
    CHECK(udr_group_identifiers_add("{\"extGroupId\":\"g-ok\"}"));
}

/*
 * TS 29.505 V19.6.0 clause 5.2.23.2: “Resource URI: {apiRoot}/nudr-dr/<apiVersion>/subscription-data/{ueId}/identity-data”
 * TS 29.505 V19.6.0 clause 5.2.33.2: “Resource URI: {apiRoot}/nudr-dr/<apiVersion>/subscription-data/group-data/group-identifiers”
 * The two resources are on the wire as the UDM asks for them: the path, the query parameters (the table 5.2.33.3.1-1 prints
 * ext-groud-id, the OpenAPI document says ext-group-id, and the UDR takes both), and the answers.
 */
static void test_the_resources_are_on_the_wire(void)
{
    ogs_sbi_message_t message, parsed;
    ogs_sbi_request_t *request;
    ogs_sbi_response_t *response;
    udr_identity_answer_t answer;

    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);

    /* GET {apiRoot}/nudr-dr/v1/subscription-data/{ueId}/identity-data */
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_SUBSCRIPTION_DATA;
    message.h.resource.component[1] = (char *)"msisdn-33612345678";
    message.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_IDENTITY_DATA;
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    if (request) {
        ogs_sbi_header_free(&request->h);
        memset(&request->h, 0, sizeof(request->h));
        request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
        request->h.uri = ogs_strdup("/nudr-dr/v1/subscription-data/msisdn-33612345678/identity-data");
        CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
        CHECK_STR("subscription-data", parsed.h.resource.component[0]);
        CHECK_STR("msisdn-33612345678", parsed.h.resource.component[1]);
        CHECK_STR("identity-data", parsed.h.resource.component[2]);
        udr_identity_data_query(parsed.h.resource.component[1], &answer);
        CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
        memset(&message, 0, sizeof(message));
        message.IdentityData = answer.identity_data;
        response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_OK);
        CHECK(response != NULL);
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(request);
        if (response) {
            /* the UDM reads it */
            response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
            response->h.uri = ogs_strdup("http://udr.example/nudr-dr/v1/subscription-data/msisdn-33612345678/identity-data");
            CHECK_INT(OGS_OK, ogs_sbi_parse_response(&parsed, response));
            CHECK(parsed.IdentityData && count_of(parsed.IdentityData->supi_list) == 1);
            ogs_sbi_message_free(&parsed);
            ogs_sbi_response_free(response);
        }
        udr_identity_answer_clear(&answer);
    }

    /* GET {apiRoot}/nudr-dr/v1/subscription-data/group-data/group-identifiers?ext-group-id=...&ue-id-ind=true */
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_SUBSCRIPTION_DATA;
    message.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_GROUP_DATA;
    message.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_GROUP_IDENTIFIERS;
    message.param.ext_group_id = (char *)"extgroupid-g1@example.com";
    message.param.ue_id_ind = (char *)"true";
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("extgroupid-g1@example.com", ogs_hash_get(request->http.params, "ext-group-id", OGS_HASH_KEY_STRING));
        ogs_sbi_header_free(&request->h);
        memset(&request->h, 0, sizeof(request->h));
        request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
        request->h.uri = ogs_strdup("/nudr-dr/v1/subscription-data/group-data/group-identifiers");
        CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
        CHECK_STR("group-data", parsed.h.resource.component[1]);
        CHECK_STR("group-identifiers", parsed.h.resource.component[2]);
        CHECK_STR("extgroupid-g1@example.com", parsed.param.ext_group_id);
        CHECK_STR("true", parsed.param.ue_id_ind);
        udr_group_identifiers_query(parsed.param.ext_group_id, parsed.param.int_group_id, true, &answer);
        CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(request);
        memset(&message, 0, sizeof(message));
        message.GroupIdentifiers = answer.group_identifiers;
        response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_OK);
        CHECK(response != NULL);
        if (response) {
            response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
            response->h.uri = ogs_strdup("http://udr.example/nudr-dr/v1/subscription-data/group-data/group-identifiers");
            CHECK_INT(OGS_OK, ogs_sbi_parse_response(&parsed, response));
            CHECK(parsed.GroupIdentifiers && count_of(parsed.GroupIdentifiers->ue_id_list) == 2);
            CHECK(parsed.GroupIdentifiers && count_of(parsed.GroupIdentifiers->allowed_af_ids) == 1);
            ogs_sbi_message_free(&parsed);
            ogs_sbi_response_free(response);
        }
        udr_identity_answer_clear(&answer);
    }

    /* the name of the table: ext-groud-id */
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_SUBSCRIPTION_DATA;
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    if (request) {
        ogs_sbi_header_set(request->http.params, "ext-groud-id", "extgroupid-g1@example.com");
        ogs_sbi_header_set(request->http.params, "int-group-id", "x");
        ogs_sbi_header_free(&request->h);
        memset(&request->h, 0, sizeof(request->h));
        request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
        request->h.uri = ogs_strdup("/nudr-dr/v1/subscription-data/group-data/group-identifiers");
        CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
        CHECK_STR("extgroupid-g1@example.com", parsed.param.ext_group_id);
        CHECK_STR("x", parsed.param.int_group_id);
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(request);
    }
}

int main(void)
{
    char dir[96] = "/tmp/udr-identity-test-XXXXXX";
    char path[128];
    FILE *fp;
    const char *argv[] = { "udr-identity", "-c", path, NULL };
    const char *tmp = getenv("TMPDIR");

    if (tmp && strlen(tmp) < 40) snprintf(dir, sizeof(dir), "%s/udr-identity-XXXXXX", tmp);
    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/udr.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\nudr:\n  sbi:\n    server:\n      - address: 127.0.0.20\n        port: 7777\n"
            "  identityData:\n    - supi: imsi-001010000000003\n      gpsiList:\n        - extid-ue3@example.com\n"
            "      allowedAfIds:\n        - af-1\n      afIdGpsis:\n        af-1: extid-ue3-af1@example.com\n"
            "  groupIdentifiers:\n    - extGroupId: extgroupid-g1@example.com\n"
            "      intGroupId: 8d4f0c6c-0a3c-4e5c-8b6d-8c0f4f3a0b11\n      allowedAfIds:\n        - af-1\n"
            "      ueIdList:\n        - supi: imsi-001010000000001\n        - supi: imsi-001010000000003\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    udr_context_init();
    if (udr_context_parse_config() != OGS_OK) {
        fprintf(stderr, "FAIL: the UDR configuration is not accepted\n");
        return 2;
    }
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);

    test_the_identity_data_of_a_supi_has_its_gpsis();
    test_the_identity_data_of_a_gpsi_has_its_supis_and_the_allowed_afs();
    test_an_unknown_ue_id_is_not_found();
    test_the_group_identifiers_of_a_group();
    test_an_unknown_group_is_not_found();
    test_the_entries_that_are_not_the_data_types_are_refused();
    test_the_resources_are_on_the_wire();

    udr_identity_clear();
    ogs_sbi_message_final();
    udr_context_final();
    printf("udr-identity: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
