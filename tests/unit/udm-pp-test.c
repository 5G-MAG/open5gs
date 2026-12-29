/*
 * Unit test of the Nudm_ParameterProvision service of the UDM (src/udm/nudm-pp.c): the PpData of a UE (resource pp-data) and the
 * Parameter Provisioning Data Entry of an AF (resource pp-data-store), with the notes of the PpData type of TS 29.503 clause 6.5.6.2.2:
 * NOTE 1 (the Steering of Roaming information that the UDM cannot convey is discarded), NOTE 4 (one static IP address assignment per
 * DNN and S-NSSAI), NOTE 5 (CAG provision information for the HPLMN only) and NOTE 6 (PpDataEntry for multiple AFs).
 * Self-contained (its own main): `meson test udm-pp`.
 *
 * Case of board 84: cf9f3035a308.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "nudm-pp.h"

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

/* What the UDM answered on the stream */
static struct {
    int answers;
    int status;
    char *location;
    char *body;
    char *cause;
} sent;

static void sent_clear(void)
{
    if (sent.location) ogs_free(sent.location);
    if (sent.body) ogs_free(sent.body);
    if (sent.cause) ogs_free(sent.cause);
    memset(&sent, 0, sizeof(sent));
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream);
char *__wrap_ogs_sbi_server_uri(ogs_sbi_server_t *server, ogs_sbi_header_t *h);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *location = response->http.headers ?
        ogs_hash_get(response->http.headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING) : NULL;

    (void)stream;
    sent_clear();
    sent.answers++;
    sent.status = response->status;
    sent.location = location ? ogs_strdup(location) : NULL;
    sent.body = response->http.content ? ogs_strdup(response->http.content) : NULL;
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)stream;
    (void)message;
    (void)title;
    (void)detail;
    sent_clear();
    sent.answers++;
    sent.status = status;
    sent.cause = cause ? ogs_strdup(cause) : NULL;
    return true;
}

static ogs_sbi_server_t fake_server;

ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream)
{
    (void)stream;
    return &fake_server;
}

char *__wrap_ogs_sbi_server_uri(ogs_sbi_server_t *server, ogs_sbi_header_t *h)
{
    int i;
    char *uri = ogs_msprintf("http://udm.test/%s/%s", h->service.name, h->api.version);

    (void)server;
    for (i = 0; i < OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT && h->resource.component[i]; i++) {
        char *next = ogs_msprintf("%s/%s", uri, h->resource.component[i]);

        ogs_free(uri);
        uri = next;
    }
    return uri;
}

static char stream_dummy[16];

static const char *const UE = "imsi-001010000000001";       /* served by an AMF of the HPLMN */
static const char *const UE_ROAMING = "imsi-001010000000002"; /* served by an AMF of a VPLMN */
static const char *const UE_DETACHED = "imsi-001010000000003";    /* no AMF */

/* A request of an NF service consumer on the Nudm_ParameterProvision API: \p method on \p path (after the API version) with \p body */
static void request_pp_query(const char *method, const char *path, const char *body, const char *af, const char *mtc)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_msprintf("/nudm-pp/v1/%s", path);
    if (af)
        ogs_hash_set(request->http.params, ogs_strdup("af-instance-id"), OGS_HASH_KEY_STRING, ogs_strdup(af));
    if (mtc)
        ogs_hash_set(request->http.params, ogs_strdup("mtc-provider-information"), OGS_HASH_KEY_STRING, ogs_strdup(mtc));
    if (body) {
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
    }
    CHECK(udm_nudm_pp_is_request(request->h.uri));
    CHECK_INT(OGS_OK, ogs_sbi_parse_header(&message, &request->h));
    sent_clear();
    udm_nudm_pp_handle_request((ogs_sbi_stream_t *)&stream_dummy, &message, request);
    ogs_sbi_message_free(&message);
    ogs_sbi_request_free(request);
}

static void request_pp(const char *method, const char *path, const char *body)
{
    request_pp_query(method, path, body, NULL, NULL);
}

/* The PpData of \p ue as the UDM holds it, as a JSON object (the caller deletes it) */
static cJSON *pp_data_of(const char *ue)
{
    char *path = ogs_msprintf("%s/pp-data", ue);
    cJSON *doc;

    request_pp("GET", path, NULL);
    ogs_free(path);
    CHECK_INT(200, sent.status);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(doc != NULL);
    return doc ? doc : cJSON_CreateObject();
}

static bool has_member(const char *ue, const char *name)
{
    cJSON *doc = pp_data_of(ue);
    bool has = cJSON_HasObjectItem(doc, name);

    cJSON_Delete(doc);
    return has;
}

static void patch_pp(const char *ue, const char *body)
{
    char *path = ogs_msprintf("%s/pp-data", ue);

    request_pp("PATCH", path, body);
    ogs_free(path);
}

static udm_ue_t *add_ue(const char *supi, int mcc, int mnc)
{
    udm_ue_t *udm_ue = udm_ue_add((char *)supi);

    ogs_assert(udm_ue);
    if (mcc)
        ogs_plmn_id_build(&udm_ue->guami.plmn_id, mcc, mnc, 2);
    return udm_ue;
}

/*
 * The note 1 on the PpData type:
 * TS 29.503 V19.7.0 clause 6.5.6.2.2: "If the UDM is not able to immediately (after conducting integrity
 * protection with the AUSF) convey the received Steering of Roaming information to the concerned UE for any reason (e.g. no AMF
 * registered for the UE), it shall discard it."
 */
static void test_cf9f3035a308_note_1_the_steering_of_roaming_information_is_discarded(void)
{
    cJSON *doc;

    /* the part of the request that is no Steering of Roaming information is applied, the rest is discarded */
    patch_pp(UE, "{\"stnSr\":\"41790000000\",\"sorInfo\":{\"steeringContainer\":\"AAAA\",\"ackInd\":true}}");
    CHECK_INT(204, sent.status);
    doc = pp_data_of(UE);
    CHECK_STR("41790000000", cJSON_GetStringValue(cJSON_GetObjectItem(doc, "stnSr")));
    CHECK(!cJSON_HasObjectItem(doc, "sorInfo"));
    cJSON_Delete(doc);

    /* a request that has nothing else is refused, and nothing is kept; the UE that an AMF serves is not detached */
    patch_pp(UE, "{\"sorInfo\":{\"steeringContainer\":\"AAAA\",\"ackInd\":true}}");
    CHECK_INT(403, sent.status);
    CHECK_STR("MODIFICATION_NOT_ALLOWED", sent.cause);
    CHECK(!has_member(UE, "sorInfo"));

    /* no AMF registered for the UE */
    patch_pp(UE_DETACHED, "{\"sorInfo\":{\"steeringContainer\":\"AAAA\",\"ackInd\":true}}");
    CHECK_INT(403, sent.status);
    CHECK_STR("DETACHED_USER", sent.cause);
    CHECK(!has_member(UE_DETACHED, "sorInfo"));

    /* the helper takes it out of the instructions and tells whether there was some */
    {
        cJSON *patch = cJSON_Parse("{\"sorInfo\":{},\"stnSr\":\"1\"}");

        CHECK(udm_pp_discard_sor(patch));
        CHECK(!cJSON_HasObjectItem(patch, "sorInfo"));
        CHECK(cJSON_HasObjectItem(patch, "stnSr"));
        CHECK(!udm_pp_discard_sor(patch));
        cJSON_Delete(patch);
    }
}

/*
 * The note 4 on the PpData type:
 * TS 29.503 V19.7.0 clause 6.5.6.2.2: "In the staticUeIpAddressParams array, there shall be at most one entry
 * for a given DNN and S-NSSAI pair."
 */
static void test_cf9f3035a308_note_4_one_static_ip_entry_per_dnn_and_snssai(void)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *patch;
    cJSON *doc, *params;

    /* two entries for the same DNN and S-NSSAI (the second has another address) */
    patch_pp(UE, "{\"staticUeIpAddressParams\":["
            "{\"dnn\":\"internet\",\"snssai\":{\"sst\":1,\"sd\":\"000001\"},\"ipv4Addr\":\"10.0.0.1\"},"
            "{\"dnn\":\"iptv\",\"snssai\":{\"sst\":1,\"sd\":\"000001\"},\"ipv4Addr\":\"10.0.0.2\"},"
            "{\"dnn\":\"internet\",\"snssai\":{\"sst\":1,\"sd\":\"000001\"},\"ipv4Addr\":\"10.0.0.3\"}]}");
    CHECK_INT(400, sent.status);
    CHECK(!has_member(UE, "staticUeIpAddressParams"));

    /* the DNN, the SST and the SD tell the pairs apart */
    patch_pp(UE, "{\"staticUeIpAddressParams\":["
            "{\"dnn\":\"internet\",\"snssai\":{\"sst\":1,\"sd\":\"000001\"},\"ipv4Addr\":\"10.0.0.1\"},"
            "{\"dnn\":\"iptv\",\"snssai\":{\"sst\":1,\"sd\":\"000001\"},\"ipv4Addr\":\"10.0.0.2\"},"
            "{\"dnn\":\"internet\",\"snssai\":{\"sst\":2,\"sd\":\"000001\"},\"ipv4Addr\":\"10.0.0.3\"},"
            "{\"dnn\":\"internet\",\"snssai\":{\"sst\":1,\"sd\":\"000002\"},\"ipv4Addr\":\"10.0.0.4\"},"
            "{\"dnn\":\"internet\",\"snssai\":{\"sst\":1},\"ipv4Addr\":\"10.0.0.5\"}]}");
    CHECK_INT(204, sent.status);
    doc = pp_data_of(UE);
    params = cJSON_GetObjectItem(doc, "staticUeIpAddressParams");
    CHECK_INT(5, cJSON_GetArraySize(params));
    cJSON_Delete(doc);

    /* the same pair twice with no SD */
    patch = cJSON_Parse("{\"staticUeIpAddressParams\":["
            "{\"dnn\":\"a\",\"snssai\":{\"sst\":1}},{\"dnn\":\"a\",\"snssai\":{\"sst\":1}}]}");
    CHECK_INT(400, udm_pp_check_patch(patch, &detail, &cause));
    CHECK_STR("staticUeIpAddressParams", detail);
    cJSON_Delete(patch);

    /* the pair of the first and of the last entry */
    patch = cJSON_Parse("{\"staticUeIpAddressParams\":["
            "{\"dnn\":\"a\",\"snssai\":{\"sst\":1}},{\"dnn\":\"b\",\"snssai\":{\"sst\":1}},{\"dnn\":\"c\",\"snssai\":{\"sst\":1}},"
            "{\"dnn\":\"a\",\"snssai\":{\"sst\":1}}]}");
    CHECK_INT(400, udm_pp_check_patch(patch, &detail, &cause));
    cJSON_Delete(patch);

    /* an entry that names no DNN or S-NSSAI cannot be told apart: the body is not a StaticUeIpAddressParams array */
    patch_pp(UE_DETACHED, "{\"staticUeIpAddressParams\":[{\"ipv4Addr\":\"10.0.0.1\"}]}");
    CHECK_INT(400, sent.status);
}

/*
 * The note 5 on the PpData type:
 * TS 29.503 V19.7.0 clause 6.5.6.2.2: "In this release, the provision of CAG information is only applicable
 * to non-roaming scenario, i.e. the CAG provision information is only applied to HPLMN."
 */
static void test_cf9f3035a308_note_5_the_cag_information_is_for_the_hplmn_only(void)
{
    ogs_plmn_id_t home, visited;

    ogs_plmn_id_build(&home, 1, 1, 2);
    ogs_plmn_id_build(&visited, 999, 99, 2);

    CHECK(udm_pp_cag_applies(NULL));
    CHECK(udm_pp_cag_applies(&home));
    CHECK(!udm_pp_cag_applies(&visited));

    /* a UE that an AMF of a VPLMN serves: the CAG information is not applied, the rest is */
    patch_pp(UE_ROAMING, "{\"stnSr\":\"1\",\"cagProvisionInfo\":{\"cagInfoList\":[]}}");
    CHECK_INT(204, sent.status);
    CHECK(has_member(UE_ROAMING, "stnSr"));
    CHECK(!has_member(UE_ROAMING, "cagProvisionInfo"));
    patch_pp(UE_ROAMING, "{\"cagProvisionInfo\":{\"cagInfoList\":[]}}");
    CHECK_INT(403, sent.status);
    CHECK_STR("MODIFICATION_NOT_ALLOWED", sent.cause);
    CHECK(!has_member(UE_ROAMING, "cagProvisionInfo"));

    /* the UE of the HPLMN and the UE that no AMF serves */
    patch_pp(UE, "{\"cagProvisionInfo\":{\"cagInfoList\":[]}}");
    CHECK_INT(204, sent.status);
    CHECK(has_member(UE, "cagProvisionInfo"));
    patch_pp(UE_DETACHED, "{\"cagProvisionInfo\":{\"cagInfoList\":[]}}");
    CHECK_INT(204, sent.status);
    CHECK(has_member(UE_DETACHED, "cagProvisionInfo"));
}

/*
 * The note 6 on the PpData type:
 * TS 29.503 V19.7.0 clause 6.5.6.2.2: "If multiple AFs from different MTC providers are expected to provision
 * this information for a given UE, PpDataEntry shall be used for such provisioning."
 */
static void test_cf9f3035a308_note_6_the_entry_of_an_af_has_its_own_resource(void)
{
    const char *entry1 = "{\"communicationCharacteristics\":{\"ppSubsRegTimer\":{\"subsRegTimer\":100,\"afInstanceId\":\"af-1\"}}}";
    const char *entry1b = "{\"expectedUeBehaviour\":{\"stationaryIndication\":\"STATIONARY\"}}";
    const char *entry2 = "{\"communicationCharacteristics\":{\"ppSubsRegTimer\":{\"subsRegTimer\":200,\"afInstanceId\":\"af-2\"}}}";
    cJSON *doc;

    /* a new entry is created: 201 with the entry and its Location */
    request_pp("PUT", "imsi-001010000000009/pp-data-store/af-1", entry1);
    CHECK_INT(201, sent.status);
    CHECK_STR("http://udm.test/nudm-pp/v1/imsi-001010000000009/pp-data-store/af-1", sent.location);
    CHECK_STR(entry1, sent.body);

    /* the entry that exists is replaced: 204 */
    request_pp("PUT", "imsi-001010000000009/pp-data-store/af-1", entry1b);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    request_pp("GET", "imsi-001010000000009/pp-data-store/af-1", NULL);
    CHECK_INT(200, sent.status);
    CHECK_STR(entry1b, sent.body);

    /* the other AF has its own entry, and the first is not changed by it */
    request_pp("PUT", "imsi-001010000000009/pp-data-store/af-2", entry2);
    CHECK_INT(201, sent.status);
    request_pp("GET", "imsi-001010000000009/pp-data-store/af-1", NULL);
    CHECK_STR(entry1b, sent.body);
    request_pp("GET", "imsi-001010000000009/pp-data-store/af-2", NULL);
    CHECK_STR(entry2, sent.body);

    /* the entries of another UE are not those of this one */
    request_pp("GET", "imsi-001010000000008/pp-data-store/af-2", NULL);
    CHECK_INT(404, sent.status);

    /* the entry is deleted: 204, and it is gone */
    request_pp("DELETE", "imsi-001010000000009/pp-data-store/af-1", NULL);
    CHECK_INT(204, sent.status);
    request_pp("GET", "imsi-001010000000009/pp-data-store/af-1", NULL);
    CHECK_INT(404, sent.status);
    request_pp("DELETE", "imsi-001010000000009/pp-data-store/af-1", NULL);
    CHECK_INT(404, sent.status);
    request_pp("GET", "imsi-001010000000009/pp-data-store/af-2", NULL);
    CHECK_INT(200, sent.status);

    /* information that conflicts with what the other way of provisioning holds is refused: PpData over an entry ... */
    patch_pp("imsi-001010000000009", "{\"communicationCharacteristics\":{\"ppSubsRegTimer\":{\"subsRegTimer\":5,\"afInstanceId\":\"af-3\"}}}");
    CHECK_INT(403, sent.status);
    CHECK_STR("CONFLICTING_INFORMATION", sent.cause);
    CHECK(!has_member("imsi-001010000000009", "communicationCharacteristics"));
    /* ... what is no communication characteristics is no conflict */
    patch_pp("imsi-001010000000009", "{\"stnSr\":\"1\"}");
    CHECK_INT(204, sent.status);

    /* ... and an entry over the PpData */
    patch_pp("imsi-001010000000007", "{\"communicationCharacteristics\":{\"ppSubsRegTimer\":{\"subsRegTimer\":5,\"afInstanceId\":\"af-3\"}}}");
    CHECK_INT(204, sent.status);
    request_pp("PUT", "imsi-001010000000007/pp-data-store/af-1", entry1);
    CHECK_INT(403, sent.status);
    CHECK_STR("CONFLICTING_INFORMATION", sent.cause);
    request_pp("GET", "imsi-001010000000007/pp-data-store/af-1", NULL);
    CHECK_INT(404, sent.status);
    request_pp("PUT", "imsi-001010000000007/pp-data-store/af-1", entry1b);
    CHECK_INT(201, sent.status);

    /* the entry of a UE whose identity starts with that of another is no entry of the other */
    request_pp("PUT", "imsi-0010100000000051/pp-data-store/af-1", entry1);
    CHECK_INT(201, sent.status);
    patch_pp("imsi-001010000000005", "{\"communicationCharacteristics\":{\"ppSubsRegTimer\":{\"subsRegTimer\":5,\"afInstanceId\":\"af-3\"}}}");
    CHECK_INT(204, sent.status);

    /* the entry is no part of the PpData of the UE */
    doc = pp_data_of("imsi-001010000000009");
    CHECK(!cJSON_HasObjectItem(doc, "expectedUeBehaviour"));
    cJSON_Delete(doc);
}

/* The PpData of a UE is changed with a JSON Merge Patch and read back whole */
static void test_cf9f3035a308_the_pp_data_is_merged_and_read(void)
{
    cJSON *doc, *lcs;

    doc = pp_data_of("imsi-001010000000006");
    CHECK(doc->child == NULL);     /* nothing held: {} */
    cJSON_Delete(doc);

    patch_pp("imsi-001010000000006", "{\"lcsPrivacy\":{\"afInstanceId\":\"af-1\",\"lpi\":{\"locationPrivacyInd\":\"LOCATION_ALLOWED\"}},\"stnSr\":\"1\"}");
    CHECK_INT(204, sent.status);
    patch_pp("imsi-001010000000006", "{\"lcsPrivacy\":{\"afInstanceId\":null,\"mtcProviderInformation\":\"mtc\"},\"stnSr\":null}");
    CHECK_INT(204, sent.status);
    doc = pp_data_of("imsi-001010000000006");
    lcs = cJSON_GetObjectItem(doc, "lcsPrivacy");
    CHECK(lcs != NULL);
    CHECK(!cJSON_HasObjectItem(lcs, "afInstanceId"));
    CHECK_STR("mtc", cJSON_GetStringValue(cJSON_GetObjectItem(lcs, "mtcProviderInformation")));
    CHECK(cJSON_HasObjectItem(lcs, "lpi"));
    CHECK(!cJSON_HasObjectItem(doc, "stnSr"));
    cJSON_Delete(doc);
}

/*
 * The check is configured with the AFs and the MTC providers that are allowed (udm.pp_authorization):
 * TS 29.503 V19.7.0 clause 5.6.2.2.2: “if configured to perform AF authorization check and if AF Instance ID is received in the request, the UDM shall check whether the AF is allowed to perform this operation for the UE; otherwise, the UDM shall skip the AF authorization check;”
 */
static void test_cf9f3035a308_the_configuration_gives_the_allowed_afs_and_mtc_providers(void)
{
    const char *cause = NULL;

    CHECK_INT(OGS_OK, udm_context_parse_config());
    CHECK_INT(0, udm_pp_authorize("af-7", "mtc-7", &cause));
    CHECK_INT(0, udm_pp_authorize("af-8", NULL, &cause));
    CHECK_INT(0, udm_pp_authorize(NULL, NULL, &cause));
    CHECK_INT(403, udm_pp_authorize("af-9", "mtc-7", &cause));
    CHECK_STR("AF_NOT_ALLOWED", cause);
    CHECK_INT(403, udm_pp_authorize("af-7", "mtc-8", &cause));
    CHECK_STR("MTC_PROVIDER_NOT_ALLOWED", cause);
    udm_pp_authorization_reset();
    CHECK_INT(0, udm_pp_authorize("af-9", "mtc-8", &cause));
}

/*
 * The check of the AF and of the MTC provider:
 * TS 29.503 V19.7.0 clause 5.6.2.2.2: “if configured to perform AF authorization check and if AF Instance ID is received in the request, the UDM shall check whether the AF is allowed to perform this operation for the UE; otherwise, the UDM shall skip the AF authorization check;”
 * TS 29.503 V19.7.0 clause 5.6.2.2.2: “if configured to perform MTC Provider authorization check and if MTC Provider information is received in the request, the UDM shall check whether the MTC Provider is allowed to perform this operation for the UE; otherwise, the UDM shall skip the MTC Provider authorization check.”
 * TS 29.503 V19.7.0 clause 5.6.2.2.2: “If MTC Provider or AF are not allowed to perform this operation for the UE, HTTP status code "403 Forbidden" shall be returned including additional error information in the response body (in the "ProblemDetails" element).”
 * TS 29.503 V19.7.0 clause 6.5.7.3: “This AF is not allowed to perform external provisioning or 5G VN Group creation.”
 * TS 29.503 V19.7.0 clause 6.5.7.3: “MTC Provider not authorized to perform external provisioning or 5G VN Group creation.”
 * The lists of the AFs and of the MTC providers that are allowed are for every UE (assumption: the UDM has no data per UE for them).
 */
static void test_cf9f3035a308_the_af_and_the_mtc_provider_are_authorized(void)
{
    const char *entry = "{\"stnSr\":\"1\"}";
    const char *entry_mtc2 = "{\"stnSr\":\"1\",\"mtcProviderInformation\":\"mtc-2\"}";
    const char *entry_mtc1 = "{\"stnSr\":\"1\",\"mtcProviderInformation\":\"mtc-1\"}";
    const char *patch = "{\"stnSr\":\"2\"}";
    const char *path = "imsi-001010000000010/pp-data";
    const char *entry_af9 = "imsi-001010000000010/pp-data-store/af-9";
    const char *entry_af1 = "imsi-001010000000010/pp-data-store/af-1";

    /* not configured to check: no AF and no MTC provider is refused */
    request_pp_query("PATCH", path, patch, "af-9", "mtc-9");
    CHECK_INT(204, sent.status);
    request_pp("PUT", entry_af9, entry_mtc2);
    CHECK_INT(201, sent.status);

    /* configured to check the AFs: af-1 is allowed */
    CHECK(udm_pp_authorize_af_configure("af-1"));
    CHECK(!udm_pp_authorize_af_configure("af-1"));
    request_pp_query("PATCH", path, patch, "af-1", NULL);
    CHECK_INT(204, sent.status);
    request_pp_query("PATCH", path, patch, "af-9", NULL);
    CHECK_INT(403, sent.status);
    CHECK_STR("AF_NOT_ALLOWED", sent.cause);
    /* a request that does not name the AF skips the check */
    request_pp("PATCH", path, patch);
    CHECK_INT(204, sent.status);
    /* the entry of an AF that is allowed is made, read and deleted; that of another is refused in each of the three */
    request_pp("PUT", entry_af1, entry);
    CHECK_INT(201, sent.status);
    request_pp("GET", entry_af1, NULL);
    CHECK_INT(200, sent.status);
    request_pp("PUT", entry_af9, entry);
    CHECK_INT(403, sent.status);
    CHECK_STR("AF_NOT_ALLOWED", sent.cause);
    request_pp("GET", entry_af9, NULL);
    CHECK_INT(403, sent.status);
    CHECK_STR("AF_NOT_ALLOWED", sent.cause);
    request_pp("DELETE", entry_af9, NULL);
    CHECK_INT(403, sent.status);
    CHECK_STR("AF_NOT_ALLOWED", sent.cause);
    request_pp("DELETE", entry_af1, NULL);
    CHECK_INT(204, sent.status);

    /* the MTC provider is not checked while the UDM is not configured to; configured, mtc-1 is allowed and mtc-2 is not */
    request_pp_query("PATCH", path, patch, "af-1", "mtc-2");
    CHECK_INT(204, sent.status);
    CHECK(udm_pp_authorize_mtc_provider_configure("mtc-1"));
    request_pp_query("PATCH", path, patch, "af-1", "mtc-1");
    CHECK_INT(204, sent.status);
    request_pp_query("PATCH", path, patch, "af-1", "mtc-2");
    CHECK_INT(403, sent.status);
    CHECK_STR("MTC_PROVIDER_NOT_ALLOWED", sent.cause);
    request_pp_query("PATCH", path, patch, NULL, "mtc-2");
    CHECK_INT(403, sent.status);
    CHECK_STR("MTC_PROVIDER_NOT_ALLOWED", sent.cause);
    request_pp_query("PATCH", path, patch, "af-1", NULL);
    CHECK_INT(204, sent.status);
    request_pp("PUT", entry_af1, entry_mtc1);
    CHECK_INT(201, sent.status);
    request_pp("PUT", entry_af1, entry_mtc2);
    CHECK_INT(403, sent.status);
    CHECK_STR("MTC_PROVIDER_NOT_ALLOWED", sent.cause);
    request_pp("PUT", entry_af1, entry);
    CHECK_INT(204, sent.status);
    /* the AF is refused first when both are not allowed */
    request_pp("PUT", entry_af9, entry_mtc2);
    CHECK_INT(403, sent.status);
    CHECK_STR("AF_NOT_ALLOWED", sent.cause);

    /* the check on with an empty list: no AF that names itself is allowed */
    udm_pp_authorization_reset();
    CHECK(!udm_pp_authorize_af_configure(NULL));
    CHECK(!udm_pp_authorize_mtc_provider_configure(""));
    request_pp_query("PATCH", path, patch, "af-1", NULL);
    CHECK_INT(403, sent.status);
    request_pp_query("PATCH", path, patch, NULL, "mtc-1");
    CHECK_INT(403, sent.status);
    request_pp("PATCH", path, patch);
    CHECK_INT(204, sent.status);

    /* after a reset the check is off again */
    udm_pp_authorization_reset();
    request_pp_query("PATCH", path, patch, "af-9", "mtc-9");
    CHECK_INT(204, sent.status);
}

/* The resources, the methods and the bodies that the service takes */
static void test_cf9f3035a308_the_requests_that_the_service_does_not_take(void)
{
    request_pp("PUT", "imsi-001010000000006/pp-data", "{}");
    CHECK_INT(405, sent.status);
    request_pp("PATCH", "imsi-001010000000006/pp-data", "not json");
    CHECK_INT(400, sent.status);
    request_pp("PATCH", "imsi-001010000000006/pp-data", "[1]");
    CHECK_INT(400, sent.status);
    request_pp("PUT", "imsi-001010000000006/pp-data-store/af-9", "not json");
    CHECK_INT(400, sent.status);
    request_pp("GET", "imsi-001010000000006/pp-data-store/af-9", NULL);
    CHECK_INT(404, sent.status);
    request_pp("GET", "imsi-001010000000006/unknown", NULL);
    CHECK_INT(404, sent.status);
    request_pp("PATCH", "imsi-001010000000006", "{}");
    CHECK_INT(404, sent.status);

    request_pp("PUT", "imsi-001010000000006/pp-data-store/af-9", "{\"stnSr\":\"1\"}");
    CHECK_INT(201, sent.status);
    request_pp("PATCH", "imsi-001010000000006/pp-data-store/af-9", "{}");
    CHECK_INT(405, sent.status);

    CHECK(udm_nudm_pp_is_request("/nudm-pp/v1/x/pp-data"));
    CHECK(udm_nudm_pp_is_request("http://127.0.0.12:7777/nudm-pp/v1/x/pp-data?af-instance-id=a"));
    CHECK(!udm_nudm_pp_is_request("/nudm-sdm/v2/x"));
    CHECK(!udm_nudm_pp_is_request("/nudm-ppx/v1/x"));
    CHECK(!udm_nudm_pp_is_request(NULL));
}

int main(void)
{
    char dir[96] = "/tmp/udm-pp-test-XXXXXX";
    char path[128];
    FILE *fp;
    const char *argv[] = { "udm-pp", "-c", path, NULL };
    const char *tmp = getenv("TMPDIR");

    if (tmp && strlen(tmp) < 40) snprintf(dir, sizeof(dir), "%s/udm-pp-XXXXXX", tmp);
    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/udm.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\nudm:\n  sbi:\n    server:\n      - address: 127.0.0.12\n        port: 7777\n"
          "  pp_authorization:\n    af_instance_ids:\n      - af-7\n      - af-8\n    mtc_providers:\n      - mtc-7\n", fp);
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

    /* the PLMN of the UDM is 001 01; one UE is served by an AMF of that PLMN, one by an AMF of the VPLMN 999 99, one by none */
    ogs_local_conf()->num_of_serving_plmn_id = 1;
    ogs_plmn_id_build(&ogs_local_conf()->serving_plmn_id[0], 1, 1, 2);
    add_ue(UE, 1, 1);
    add_ue(UE_ROAMING, 999, 99);
    add_ue(UE_DETACHED, 0, 0);

    test_cf9f3035a308_note_1_the_steering_of_roaming_information_is_discarded();
    test_cf9f3035a308_note_4_one_static_ip_entry_per_dnn_and_snssai();
    test_cf9f3035a308_note_5_the_cag_information_is_for_the_hplmn_only();
    test_cf9f3035a308_note_6_the_entry_of_an_af_has_its_own_resource();
    test_cf9f3035a308_the_pp_data_is_merged_and_read();
    test_cf9f3035a308_the_requests_that_the_service_does_not_take();
    test_cf9f3035a308_the_configuration_gives_the_allowed_afs_and_mtc_providers();
    test_cf9f3035a308_the_af_and_the_mtc_provider_are_authorized();

    sent_clear();
    ogs_sbi_message_final();
    udm_context_final();
    printf("udm-pp: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
