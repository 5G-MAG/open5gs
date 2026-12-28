/*
 * Unit test of the answer of the NRF to a discovery request: the profiles that it returns do not tell who may access the NF.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test nrf-discovery-answer`.
 */

#include <unistd.h>

#include "context.h"
#include "nnrf-handler.h"
#include "sbi-path.h"

static int failed = 0;
static int checks = 0;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s:%d: %s\n", __func__, __LINE__, #cond); \
        failed++; \
    } \
} while (0)

/* --- Doubles --- */

static int last_status = 0;
static OpenAPI_search_result_t *last_result = NULL;

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    last_status = response->status;
    if (last_result)
        OpenAPI_search_result_free(last_result);
    last_result = NULL;
    if (response->http.content) {
        cJSON *item = cJSON_Parse(response->http.content);

        if (item && cJSON_GetObjectItem(item, "nfInstances"))
            last_result = OpenAPI_search_result_parseFromJSON(item);
        cJSON_Delete(item);
    }
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    last_status = status;
    return true;
}

/* --- Helpers --- */

#define STREAM ((ogs_sbi_stream_t *)&checks)

#define MB_SMF_ID "11111111-1111-4111-8111-111111111111"
#define PLMN "{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define TMGI(id) "{\"tmgi\":{\"mbsServiceId\":\"" id "\",\"plmnId\":" PLMN "}}"

static ogs_sbi_nf_instance_t *register_nf(const char *id, const char *type, const char *attributes)
{
    char *json = ogs_msprintf("{\"nfInstanceId\":\"%s\",\"nfType\":\"%s\",\"nfStatus\":\"REGISTERED\","
            "\"ipv4Addresses\":[\"127.0.0.1\"]%s%s}", id, type, *attributes ? "," : "", attributes);
    cJSON *item = cJSON_Parse(json);
    OpenAPI_nf_profile_t *profile = NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_assert(item);
    profile = OpenAPI_nf_profile_parseFromJSON(item);
    ogs_assert(profile);
    nf_instance = ogs_sbi_nf_instance_add();
    ogs_assert(nf_instance);
    ogs_sbi_nf_instance_set_id(nf_instance, (char *)id);
    ogs_assert(ogs_nnrf_nfm_handle_nf_profile(nf_instance, profile) == true);
    OpenAPI_nf_profile_free(profile);
    cJSON_Delete(item);
    ogs_free(json);
    return nf_instance;
}

/* The number of profiles that the NRF returns for the query, which goes as the NF would send it */
static int discover(OpenAPI_nf_type_e target, const char *query)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_sbi_message_t message;
    cJSON *object = cJSON_Parse(query), *item = NULL;
    int count = -1;

    ogs_assert(object);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
    request->h.uri = ogs_strdup("/nnrf-disc/v1/nf-instances");
    ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_TARGET_NF_TYPE, OpenAPI_nf_type_ToString(target));
    ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_REQUESTER_NF_TYPE, "SMF");
    cJSON_ArrayForEach(item, object) {
        char *value = cJSON_IsString(item) ? ogs_strdup(item->valuestring) : cJSON_PrintUnformatted(item);

        ogs_sbi_header_set(request->http.params, item->string, value);
        ogs_free(value);
    }

    last_status = 0;
    if (ogs_sbi_parse_request(&message, request) == OGS_OK) {
        nrf_nnrf_handle_nf_discover(STREAM, &message);
        count = last_result && last_result->nf_instances ? last_result->nf_instances->count : 0;
        ogs_sbi_message_free(&message);
    }
    ogs_sbi_request_free(request);
    cJSON_Delete(object);
    return count;
}

/* --- Tests --- */

/* TS 23.247 V19.3.0 clause 6.5.2: “In SNPN (Stand-alone Non-Public Network), TMGI is used together with NID (Network Identifier) defined in TS 23.003 [12]
 * to identify an MBS Session.” */
static void test_mb_smf_is_discovered_by_the_nid_of_the_session(void)
{
#define SNPN_ID(id, nid) "{\"tmgi\":{\"mbsServiceId\":\"" id "\",\"plmnId\":" PLMN "},\"nid\":\"" nid "\"}"
#define BY(session) "{\"mbs-session-id-list\":[" session "]}"
    ogs_sbi_nf_instance_t *mb_smf = register_nf(MB_SMF_ID, "MB_SMF",
            "\"mbSmfInfoList\":{\"1\":{\"tmgiRangeList\":{\"1\":{\"mbsServiceIdStart\":\"000100\",\"mbsServiceIdEnd\":\"0001FF\","
            "\"plmnId\":" PLMN ",\"nid\":\"123456789ab\"}},\"mbsSessionList\":{\"a\":{\"mbsSessionId\":" SNPN_ID("000001", "123456789ab") "}}}}");

    CHECK(discover(OpenAPI_nf_type_MB_SMF, BY(SNPN_ID("000150", "123456789AB"))) == 1 && discover(OpenAPI_nf_type_MB_SMF, BY(SNPN_ID("000001", "123456789AB"))) == 1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, BY(SNPN_ID("000150", "123456789ac"))) == 0 && discover(OpenAPI_nf_type_MB_SMF, BY(SNPN_ID("000001", "123456789ac"))) == 0);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, BY(TMGI("000150"))) == 0 && discover(OpenAPI_nf_type_MB_SMF, BY(TMGI("000001"))) == 0);
    ogs_sbi_nf_instance_remove(mb_smf);

    /* The one of the PLMN does not have the sessions of an SNPN */
    mb_smf = register_nf(MB_SMF_ID, "MB_SMF",
            "\"mbSmfInfoList\":{\"1\":{\"tmgiRangeList\":{\"1\":{\"mbsServiceIdStart\":\"000100\",\"mbsServiceIdEnd\":\"0001FF\",\"plmnId\":" PLMN "}},"
            "\"mbsSessionList\":{\"a\":{\"mbsSessionId\":" TMGI("000001") "}}}}");
    CHECK(discover(OpenAPI_nf_type_MB_SMF, BY(SNPN_ID("000150", "123456789ab"))) == 0 && discover(OpenAPI_nf_type_MB_SMF, BY(SNPN_ID("000001", "123456789ab"))) == 0);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, BY(TMGI("000150"))) == 1 && discover(OpenAPI_nf_type_MB_SMF, BY(TMGI("000001"))) == 1);
    ogs_sbi_nf_instance_remove(mb_smf);
}

/*
 * The profiles in the answer to a discovery do not carry the authorization attributes of the NF instances.
 *
 * TS 29.510 V19.8.0 table 6.2.6.2.2-1: “NF instance profiles included in this IE shall not contain authorization attributes (such as the "allowedXXX" attributes of the NFProfile or NFService data types).”
 */
static void test_discovery_does_not_tell_the_authorization(void)
{
    ogs_sbi_nf_instance_t *nef = register_nf("55555555-5555-4555-8555-555555555555", "NEF",
            "\"allowedNfTypes\":[\"SMF\",\"AF\"],\"allowedNssais\":[{\"sst\":1}],"
            "\"nfServiceList\":{\"1\":{\"serviceInstanceId\":\"1\",\"serviceName\":\"nnef-pfdmanagement\",\"scheme\":\"http\","
            "\"nfServiceStatus\":\"REGISTERED\",\"allowedNfTypes\":[\"SMF\"],"
            "\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}]}}");
    static const char *service_map[] = { "{}", "{\"requester-features\":\"20\"}" };
    unsigned int i;

    for (i = 0; i < OGS_ARRAY_SIZE(service_map); i++) {
        OpenAPI_nf_profile_t *profile = NULL;
        OpenAPI_nf_service_t *service = NULL;

        CHECK(discover(OpenAPI_nf_type_NEF, service_map[i]) == 1);
        if (!last_result || !last_result->nf_instances || !last_result->nf_instances->first)
            continue;
        profile = last_result->nf_instances->first->data;
        CHECK(!profile->allowed_nf_types && !profile->allowed_nssais);
        CHECK(!!profile->nf_services != !!profile->nf_service_list);
        if (profile->nf_services)
            service = profile->nf_services->first->data;
        else if (profile->nf_service_list)
            service = ((OpenAPI_map_t *)profile->nf_service_list->first->data)->value;
        CHECK(service && !service->allowed_nf_types);
    }
    /* the NRF keeps them */
    CHECK(nef->num_of_allowed_nf_type == 2 && nef->num_of_allowed_nssai == 1);
    ogs_sbi_nf_instance_remove(nef);
}

static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 16\n    peer: 16\n"
    "nrf:\n  serving:\n    - plmn_id:\n        mcc: 001\n        mnc: 01\n"
    "  sbi:\n    server:\n      - address: 127.0.0.10\n        port: 7777\n";

static int nrf_context_setup(void)
{
    char path[] = "/tmp/nrf-discovery-answer-test-XXXXXX";
    const char *argv[] = { "nrf-discovery-answer", "-c", path, NULL };
    int fd = mkstemp(path);
    int rv;

    if (fd < 0 || write(fd, test_config, strlen(test_config)) != (ssize_t)strlen(test_config))
        return OGS_ERROR;
    close(fd);
    rv = ogs_app_initialize(NULL, path, argv);
    unlink(path);
    if (rv != OGS_OK || ogs_app_parse_local_conf("nrf") != OGS_OK)
        return OGS_ERROR;
    ogs_sbi_context_init(OpenAPI_nf_type_NRF);
    nrf_context_init();
    return ogs_sbi_context_parse_config("nrf", NULL, "scp");
}

int main(void)
{
    if (nrf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NRF context\n");
        return 2;
    }

    test_mb_smf_is_discovered_by_the_nid_of_the_session();
    test_discovery_does_not_tell_the_authorization();

    printf("nrf-discovery-answer: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
