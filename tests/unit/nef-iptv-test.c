/*
 * Unit test of the IPTVConfiguration API of the NEF (src/nef/nnef-iptv.c): the check of the IptvConfigData and the
 * IptvConfigDataPatch of the AF, and the requests that the NEF makes to the UDM and the UDR for the operations of the AF.
 * Self-contained (its own main): `meson test nef-iptv`.
 *
 * Cases of board 84, card 810: a62ffb101689 and db714e32e48f (multiAccCtrls), 30ffe3ec6a7f and 4da542c71938 (the source addresses),
 * c7501750b8ba and 2210fec630f4 (the multicast addresses) and 435f298ea780 (at least one of them), b0ab299b26ee (accStatus).
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "relay.h"
#include "nnef-iptv.h"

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

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
    "nef:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.16\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.10:7777\n";

static int nef_setup(void)
{
    const char *tmp = getenv("TMPDIR");
    char dir[256], path[300];
    FILE *fp;
    const char *argv[] = { "nef-iptv", "-c", path, NULL };

    snprintf(dir, sizeof(dir), "%s/nef-iptv-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/nef.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("nef") != OGS_OK) return OGS_ERROR;
    ogs_sbi_context_init(OpenAPI_nf_type_NEF);
    nef_context_init();
    if (ogs_sbi_context_parse_config("nef", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (nef_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

/* What was sent to the AF on the stream */
static struct {
    int status;
    char *location;
    char *body;
    char *cause;
    char *detail;
    int answers;
} sent;

/* The request the NEF asked to send to a producer, and what it is for */
static struct {
    OpenAPI_service_name_e service;
    ogs_sbi_request_t *(*build)(nef_res_t *res, void *data);
    nef_res_t *res;
    void *data;
    int requests;
} discovered;

static void sent_clear(void)
{
    if (sent.location) ogs_free(sent.location);
    if (sent.body) ogs_free(sent.body);
    if (sent.cause) ogs_free(sent.cause);
    if (sent.detail) ogs_free(sent.detail);
    memset(&sent, 0, sizeof(sent));
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
bool __wrap_ogs_sbi_server_send_invalid_param(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause, const char *pointer, const char *reason);
ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream);
char *__wrap_ogs_sbi_server_uri(ogs_sbi_server_t *server, ogs_sbi_header_t *h);
int __wrap_nef_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data), nef_res_t *res, ogs_sbi_stream_t *stream, void *data);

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
    sent_clear();
    sent.answers++;
    sent.status = status;
    sent.cause = cause ? ogs_strdup(cause) : NULL;
    sent.detail = detail ? ogs_strdup(detail) : NULL;
    return true;
}

bool __wrap_ogs_sbi_server_send_invalid_param(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause, const char *pointer, const char *reason)
{
    (void)pointer;
    (void)reason;
    return __wrap_ogs_sbi_server_send_error(stream, status, message, title, detail, cause);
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
    char *uri = ogs_msprintf("http://nef.test/%s/%s", h->service.name, h->api.version);

    (void)server;
    for (i = 0; i < OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT && h->resource.component[i]; i++) {
        char *next = ogs_msprintf("%s/%s", uri, h->resource.component[i]);

        ogs_free(uri);
        uri = next;
    }
    return uri;
}

int __wrap_nef_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data), nef_res_t *res, ogs_sbi_stream_t *stream, void *data)
{
    (void)discovery_option;
    (void)stream;
    discovered.service = service_name;
    discovered.build = build;
    discovered.res = res;
    discovered.data = data;
    discovered.requests++;
    return OGS_OK;
}

static ogs_sbi_stream_t *stream_of(void)
{
    static int dummy;

    return (ogs_sbi_stream_t *)&dummy;      /* never read: the sending is caught */
}

/* A request of the AF: \p method on \p path below /3gpp-iptvconfiguration/v1 with \p body */
static void af_request(const char *method, const char *af, const char *id, const char *body)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup("/3gpp-iptvconfiguration/v1");
    if (body) {
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
    }
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)method;
    message.h.uri = request->h.uri;
    message.h.service.name = (char *)NEF_API_NAME_IPTV;
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)af;
    message.h.resource.component[1] = (char *)NEF_RESOURCE_NAME_IPTV_CONFIGURATIONS;
    message.h.resource.component[2] = (char *)id;
    sent_clear();
    discovered.requests = 0;
    nef_iptv_handle_request(stream_of(), &message, request);
    ogs_sbi_request_free(request);
}

/* The answer of a producer to the request the NEF made */
static void producer_answers(int status, const char *body)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    ogs_assert(response);
    response->status = status;
    if (body) {
        response->http.content = ogs_strdup(body);
        response->http.content_length = strlen(body);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }
    sent_clear();
    discovered.requests = 0;
    nef_iptv_handle_response(discovered.res, stream_of(), response);
    ogs_sbi_response_free(response);
}

static cJSON *json_of(const char *text)
{
    cJSON *doc = cJSON_Parse(text ? text : "");

    CHECK(doc != NULL);
    return doc;
}

#define GOOD "{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"iptv-1\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c1\":{" \
    "\"multicastV4Addr\":\"232.1.1.1\",\"accStatus\":\"FULLY_ALLOWED\"}}}"

/* 0 when the data of \p text is served, else the status; the detail and the cause are given back */
static int check(const char *text, const char **detail, const char **cause)
{
    cJSON *doc = json_of(text);
    int status = nef_iptv_check_data(doc, detail, cause);

    cJSON_Delete(doc);
    return status;
}

/*
 * TS 29.522 V19.7.0 clause 5.9.2.3.2: “Identifies a list of multicast address access control information. Any string value can be
 * used as a key of the map.” The attribute multiAccCtrls of the IptvConfigData is mandatory with the cardinality 1..N (case
 * a62ffb101689), and the one of the IptvConfigDataPatch is optional (case db714e32e48f): a patch without it modifies nothing, a
 * null takes an entry away, and the data a patch leads to is checked as a whole.
 */
static void test_a62ffb101689_and_db714e32e48f_multiaccctrls(void)
{
    const char *detail, *cause;
    cJSON *patch;
    char *merged;
    cJSON *doc;

    CHECK(check(GOOD, &detail, &cause) == 0);
    /* any string is a key */
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"any key 1\":{"
                "\"multicastV6Addr\":\"ff3e::1\",\"accStatus\":\"NO_ALLOWED\"}}}", &detail, &cause) == 0);
    /* mandatory: missing, or an empty map */
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\"}", &detail, &cause) == 400);
    CHECK_STR("multiAccCtrls", detail);
    CHECK_STR("MANDATORY_IE_MISSING", cause);
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{}}", &detail, &cause) == 400);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":[]}", &detail, &cause) == 400);

    /* the patch */
    patch = json_of("{}");
    CHECK(nef_iptv_check_patch(patch, &detail, &cause) == 0);
    cJSON_Delete(patch);
    patch = json_of("{\"multiAccCtrls\":{\"c1\":null,\"c2\":{\"multicastV4Addr\":\"232.1.1.2\",\"accStatus\":\"PREVIEW_ALLOWED\"}}}");
    CHECK(nef_iptv_check_patch(patch, &detail, &cause) == 0);
    merged = nef_iptv_apply_patch(GOOD, patch);
    CHECK(merged != NULL);
    doc = json_of(merged);
    CHECK(nef_iptv_check_data(doc, &detail, &cause) == 0);
    CHECK(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "multiAccCtrls"), "c1") == NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "multiAccCtrls"), "c2") != NULL);
    cJSON_Delete(doc);
    if (merged) ogs_free(merged);
    cJSON_Delete(patch);
    patch = json_of("{\"multiAccCtrls\":{\"c1\":null}}");
    CHECK(nef_iptv_check_patch(patch, &detail, &cause) == 0);
    merged = nef_iptv_apply_patch(GOOD, patch);
    doc = json_of(merged);
    CHECK(nef_iptv_check_data(doc, &detail, &cause) == 400);     /* no entry is left */
    cJSON_Delete(doc);
    if (merged) ogs_free(merged);
    cJSON_Delete(patch);
    patch = json_of("{\"multiAccCtrls\":3}");
    CHECK(nef_iptv_check_patch(patch, &detail, &cause) == 400);
    cJSON_Delete(patch);
}

/*
 * TS 29.522 V19.7.0 clause 5.9.2.3.3: “Identifies the source IPv4 address of IPTV multicast channel.” (case 30ffe3ec6a7f).
 * TS 29.522 V19.7.0 clause 5.9.2.3.3: “Identifies the source IPv6 address of IPTV multicast channel.” (case 4da542c71938).
 * Both are optional and, when given, are the addresses of their types.
 */
static void test_30ffe3ec6a7f_and_4da542c71938_the_source_addresses(void)
{
    const char *detail, *cause;

    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c\":{\"srcIpv4Addr\":"
                "\"10.0.0.1\",\"srcIpv6Addr\":\"2001:db8::1\",\"multicastV4Addr\":\"232.1.1.1\",\"accStatus\":\"FULLY_ALLOWED\"}}}",
                &detail, &cause) == 0);
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c\":{\"srcIpv4Addr\":"
                "\"10.0.0\",\"multicastV4Addr\":\"232.1.1.1\",\"accStatus\":\"FULLY_ALLOWED\"}}}", &detail, &cause) == 400);
    CHECK_STR("multiAccCtrls.c.srcIpv4Addr", detail);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c\":{\"srcIpv6Addr\":"
                "\"10.0.0.1\",\"multicastV4Addr\":\"232.1.1.1\",\"accStatus\":\"FULLY_ALLOWED\"}}}", &detail, &cause) == 400);
    CHECK_STR("multiAccCtrls.c.srcIpv6Addr", detail);
}

/*
 * TS 29.522 V19.7.0 clause 5.9.2.3.3: “Identifies the multicast IPv4 address of IPTV multicast channel.” (case c7501750b8ba).
 * TS 29.522 V19.7.0 clause 5.9.2.3.3: “Identifies the multicast IPv6 address of IPTV multicast channel.” (case 2210fec630f4).
 * TS 29.522 V19.7.0 clause 5.9.2.3.3: “At least one of the "multicastV4Addr" or "multicastV6Addr" attribute shall be provided.”
 * (the NOTE of the table, case 435f298ea780).
 */
static void test_c7501750b8ba_2210fec630f4_and_435f298ea780_the_multicast_addresses(void)
{
    const char *detail, *cause;

    /* each alone, and both */
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c\":{\"multicastV4Addr\":"
                "\"232.1.1.1\",\"accStatus\":\"FULLY_ALLOWED\"}}}", &detail, &cause) == 0);
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c\":{\"multicastV6Addr\":"
                "\"ff3e::8000:1\",\"accStatus\":\"FULLY_ALLOWED\"}}}", &detail, &cause) == 0);
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c\":{\"multicastV4Addr\":"
                "\"232.1.1.1\",\"multicastV6Addr\":\"ff3e::8000:1\",\"accStatus\":\"FULLY_ALLOWED\"}}}", &detail, &cause) == 0);
    /* none of them */
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c\":{\"srcIpv4Addr\":"
                "\"10.0.0.1\",\"accStatus\":\"FULLY_ALLOWED\"}}}", &detail, &cause) == 400);
    CHECK_STR("MANDATORY_IE_MISSING", cause);
    CHECK_STR("multiAccCtrls.c.multicastV4Addr", detail);
    /* addresses of the wrong type */
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c\":{\"multicastV4Addr\":"
                "\"ff3e::1\",\"accStatus\":\"FULLY_ALLOWED\"}}}", &detail, &cause) == 400);
    CHECK_STR("multiAccCtrls.c.multicastV4Addr", detail);
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c\":{\"multicastV6Addr\":"
                "\"232.1.1.1\",\"accStatus\":\"FULLY_ALLOWED\"}}}", &detail, &cause) == 400);
    CHECK_STR("multiAccCtrls.c.multicastV6Addr", detail);
}

/*
 * TS 29.522 V19.7.0 clause 5.9.2.3.3: “Represents access right status of the multicast channel.” The attribute is mandatory (case
 * b0ab299b26ee) and has one of the values of the enumeration AccessRightStatus of clause 5.9.2.4.3.
 */
static void test_b0ab299b26ee_accstatus(void)
{
    const char *detail, *cause;

    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c\":{\"multicastV4Addr\":"
                "\"232.1.1.1\",\"accStatus\":\"PREVIEW_ALLOWED\"}}}", &detail, &cause) == 0);
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c\":{\"multicastV4Addr\":"
                "\"232.1.1.1\"}}}", &detail, &cause) == 400);
    CHECK_STR("MANDATORY_IE_MISSING", cause);
    CHECK_STR("multiAccCtrls.c.accStatus", detail);
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c\":{\"multicastV4Addr\":"
                "\"232.1.1.1\",\"accStatus\":\"MAYBE\"}}}", &detail, &cause) == 400);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);
}

/* Only one of the "gpsi" or "exterGroupId" attribute shall be provided, and the other mandatory attributes */
static void test_the_identity_and_the_other_mandatory_attributes(void)
{
    const char *detail, *cause;

    CHECK(check("{\"exterGroupId\":\"extgroupid-g1@example.com\",\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c\":{"
                "\"multicastV4Addr\":\"232.1.1.1\",\"accStatus\":\"NO_ALLOWED\"}}}", &detail, &cause) == 0);
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"exterGroupId\":\"extgroupid-g1@example.com\",\"afAppId\":\"a\",\"suppFeat\":\"0\","
                "\"multiAccCtrls\":{\"c\":{\"multicastV4Addr\":\"232.1.1.1\",\"accStatus\":\"NO_ALLOWED\"}}}", &detail, &cause) == 400);
    CHECK(check("{\"afAppId\":\"a\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c\":{\"multicastV4Addr\":\"232.1.1.1\","
                "\"accStatus\":\"NO_ALLOWED\"}}}", &detail, &cause) == 400);
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"suppFeat\":\"0\",\"multiAccCtrls\":{\"c\":{\"multicastV4Addr\":\"232.1.1.1\","
                "\"accStatus\":\"NO_ALLOWED\"}}}", &detail, &cause) == 400);
    CHECK_STR("afAppId", detail);
    CHECK(check("{\"gpsi\":\"msisdn-3361234567\",\"afAppId\":\"a\",\"multiAccCtrls\":{\"c\":{\"multicastV4Addr\":\"232.1.1.1\","
                "\"accStatus\":\"NO_ALLOWED\"}}}", &detail, &cause) == 400);
    CHECK_STR("suppFeat", detail);
}

/* The path that the client builds from the parts of the request */
static const char *uri_of(const ogs_sbi_request_t *request)
{
    static char uri[512];
    int i, n;

    n = snprintf(uri, sizeof(uri), "/%s/%s", request->h.service.name, request->h.api.version);
    for (i = 0; i < OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT && request->h.resource.component[i] && n < (int)sizeof(uri); i++)
        n += snprintf(uri + n, sizeof(uri) - n, "/%s", request->h.resource.component[i]);
    return uri;
}

/* The body that the NEF built for a producer and the URI it names */
static ogs_sbi_request_t *built(void)
{
    ogs_sbi_request_t *request;

    CHECK(discovered.requests == 1);
    request = discovered.build(discovered.res, discovered.data);
    CHECK(request != NULL);
    return request;
}

/*
 * TS 23.316 V19.2.0 clause 7.7.1.1.4: “The NEF stores the AF request information in the UDR (Data Set = Application Data; Data Subset
 * = IPTV_configuration, Data Key = AF Transaction Internal ID, S-NSSAI and DNN and/or SUPI/Internal-Group-Id).” The NEF maps the
 * GPSI to the SUPI (or the external group identifier to the internal group identifier) at the UDM, stores the configuration at the
 * UDR, and answers the AF with the individual resource.
 */
static void test_the_operations_of_the_af_go_through_the_udm_and_the_udr(void)
{
    ogs_sbi_request_t *request;
    nef_res_t *res;
    cJSON *doc, *maps;
    char id[64];

    /* POST: the UDM maps the GPSI */
    af_request(OGS_SBI_HTTP_METHOD_POST, "af-1", NULL, GOOD);
    CHECK(sent.answers == 0);
    CHECK(discovered.service == OpenAPI_service_name_nudm_sdm);
    request = built();
    if (request) {
        CHECK_STR(OGS_SBI_HTTP_METHOD_GET, request->h.method);
        CHECK_STR("/nudm-sdm/v2/msisdn-3361234567/id-translation-result", uri_of(request));
        ogs_sbi_request_free(request);
    }
    res = discovered.res;
    /* the UDM does not know the UE: that is the answer of the NEF, and nothing is stored */
    producer_answers(404, "{\"title\":\"Not found\",\"status\":404,\"cause\":\"USER_NOT_FOUND\"}");
    CHECK(sent.status == 404);
    af_request(OGS_SBI_HTTP_METHOD_GET, "af-1", NULL, NULL);
    CHECK(sent.status == 200);
    CHECK_STR("[]", sent.body);
    /* again; the UDM answers with the SUPI and the UDR is asked to store the configuration */
    af_request(OGS_SBI_HTTP_METHOD_POST, "af-1", NULL, GOOD);
    res = discovered.res;
    producer_answers(200, "{\"supi\":\"imsi-001010000000001\",\"gpsi\":\"msisdn-3361234567\"}");
    CHECK(sent.answers == 0);
    CHECK(discovered.service == OpenAPI_service_name_nudr_dr);
    request = built();
    if (request) {
        snprintf(id, sizeof(id), "%s", res->res_id);
        CHECK_STR(OGS_SBI_HTTP_METHOD_PUT, request->h.method);
        CHECK(strstr(uri_of(request), "/nudr-dr/v1/application-data/iptvConfigData/") == uri_of(request));
        CHECK_STR(id, strrchr(uri_of(request), '/') + 1);
        doc = json_of(request->http.content);
        CHECK_STR("imsi-001010000000001", cJSON_GetObjectItemCaseSensitive(doc, "supi") ?
                cJSON_GetObjectItemCaseSensitive(doc, "supi")->valuestring : NULL);
        CHECK(cJSON_GetObjectItemCaseSensitive(doc, "gpsi") == NULL);
        CHECK_STR("iptv-1", cJSON_GetObjectItemCaseSensitive(doc, "afAppId") ?
                cJSON_GetObjectItemCaseSensitive(doc, "afAppId")->valuestring : NULL);
        CHECK(cJSON_GetObjectItemCaseSensitive(doc, "multiAccCtrls") != NULL);
        cJSON_Delete(doc);
        ogs_sbi_request_free(request);
    }
    /* the UDR stored it: 201 with the URI of the resource */
    producer_answers(201, "{}");
    CHECK(sent.status == 201);
    CHECK(sent.location && strstr(sent.location, "http://nef.test/3gpp-iptvconfiguration/v1/af-1/configurations/") == sent.location);
    CHECK_STR(id, sent.location ? strrchr(sent.location, '/') + 1 : NULL);
    doc = json_of(sent.body);
    CHECK_STR("msisdn-3361234567", cJSON_GetObjectItemCaseSensitive(doc, "gpsi") ?
            cJSON_GetObjectItemCaseSensitive(doc, "gpsi")->valuestring : NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "multiAccCtrls") != NULL);
    cJSON_Delete(doc);

    /* GET of the AF: the configuration has the "self" link; another AF has none */
    af_request(OGS_SBI_HTTP_METHOD_GET, "af-1", NULL, NULL);
    doc = json_of(sent.body);
    CHECK(cJSON_GetArraySize(doc) == 1);
    CHECK(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(doc, 0), "self") != NULL);
    cJSON_Delete(doc);
    af_request(OGS_SBI_HTTP_METHOD_GET, "af-2", NULL, NULL);
    CHECK_STR("[]", sent.body);
    af_request(OGS_SBI_HTTP_METHOD_GET, "af-1", id, NULL);
    CHECK(sent.status == 200);
    af_request(OGS_SBI_HTTP_METHOD_GET, "af-2", id, NULL);
    CHECK(sent.status == 404);

    /* PATCH: the data it leads to is checked; the UDR modifies the entries */
    af_request(OGS_SBI_HTTP_METHOD_PATCH, "af-1", id, "{\"multiAccCtrls\":{\"c1\":null}}");
    CHECK(sent.status == 400);
    af_request(OGS_SBI_HTTP_METHOD_PATCH, "af-1", id,
            "{\"multiAccCtrls\":{\"c2\":{\"multicastV4Addr\":\"232.1.1.2\",\"accStatus\":\"NO_ALLOWED\"}}}");
    CHECK(sent.answers == 0);
    CHECK(discovered.service == OpenAPI_service_name_nudr_dr);
    request = built();
    if (request) {
        CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, request->h.method);
        CHECK(strstr(uri_of(request), id) != NULL);
        CHECK(strstr(request->http.content, "232.1.1.2") != NULL);
        ogs_sbi_request_free(request);
    }
    /* a request while the UDR has not answered is not taken */
    af_request(OGS_SBI_HTTP_METHOD_DELETE, "af-1", id, NULL);
    CHECK(sent.status == 503);
    producer_answers(200, "{}");
    CHECK(sent.status == 200);
    doc = json_of(sent.body);
    maps = cJSON_GetObjectItemCaseSensitive(doc, "multiAccCtrls");
    CHECK(cJSON_GetObjectItemCaseSensitive(maps, "c1") != NULL && cJSON_GetObjectItemCaseSensitive(maps, "c2") != NULL);
    cJSON_Delete(doc);

    /* PUT with a group: the UDM gives the internal group identifier */
    af_request(OGS_SBI_HTTP_METHOD_PUT, "af-1", id, "{\"exterGroupId\":\"extgroupid-g1@example.com\",\"afAppId\":\"iptv-2\","
            "\"suppFeat\":\"0\",\"multiAccCtrls\":{\"x\":{\"multicastV4Addr\":\"232.9.9.9\",\"accStatus\":\"NO_ALLOWED\"}}}");
    CHECK(discovered.service == OpenAPI_service_name_nudm_sdm);
    request = built();
    if (request) {
        CHECK_STR("/nudm-sdm/v2/group-data/group-identifiers", uri_of(request));
        CHECK_STR("extgroupid-g1@example.com", ogs_hash_get(request->http.params, "ext-group-id", OGS_HASH_KEY_STRING));
        ogs_sbi_request_free(request);
    }
    producer_answers(200, "{\"extGroupId\":\"extgroupid-g1@example.com\",\"intGroupId\":\"8d4f0c6c-0a3c-4e5c-8b6d-8c0f4f3a0b11\"}");
    request = built();
    if (request) {
        CHECK_STR(OGS_SBI_HTTP_METHOD_PUT, request->h.method);
        doc = json_of(request->http.content);
        CHECK_STR("8d4f0c6c-0a3c-4e5c-8b6d-8c0f4f3a0b11", cJSON_GetObjectItemCaseSensitive(doc, "interGroupId") ?
                cJSON_GetObjectItemCaseSensitive(doc, "interGroupId")->valuestring : NULL);
        CHECK(cJSON_GetObjectItemCaseSensitive(doc, "supi") == NULL);
        cJSON_Delete(doc);
        ogs_sbi_request_free(request);
    }
    /* the UDR refuses: its answer is the AF's and the configuration stays as it was */
    producer_answers(400, "{\"title\":\"Invalid\",\"status\":400,\"cause\":\"MANDATORY_IE_INCORRECT\"}");
    CHECK(sent.status == 400);
    af_request(OGS_SBI_HTTP_METHOD_GET, "af-1", id, NULL);
    doc = json_of(sent.body);
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "gpsi") != NULL);
    cJSON_Delete(doc);

    /* DELETE: the UDR deletes it, the AF has 204 and the configuration is gone */
    af_request(OGS_SBI_HTTP_METHOD_DELETE, "af-1", id, NULL);
    CHECK(discovered.service == OpenAPI_service_name_nudr_dr);
    request = built();
    if (request) {
        CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, request->h.method);
        ogs_sbi_request_free(request);
    }
    producer_answers(204, NULL);
    CHECK(sent.status == 204);
    af_request(OGS_SBI_HTTP_METHOD_GET, "af-1", id, NULL);
    CHECK(sent.status == 404);

    /* the other answers of the NEF */
    af_request(OGS_SBI_HTTP_METHOD_POST, "af-1", NULL, "{\"afAppId\":\"a\"}");
    CHECK(sent.status == 400);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    af_request(OGS_SBI_HTTP_METHOD_DELETE, "af-1", NULL, NULL);
    CHECK(sent.status == 405);
    af_request(OGS_SBI_HTTP_METHOD_POST, "af-1", id, GOOD);
    CHECK(sent.status == 405);
    (void)res;
}

int main(void)
{
    if (nef_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set the NEF up\n");
        return 2;
    }

    test_a62ffb101689_and_db714e32e48f_multiaccctrls();
    test_30ffe3ec6a7f_and_4da542c71938_the_source_addresses();
    test_c7501750b8ba_2210fec630f4_and_435f298ea780_the_multicast_addresses();
    test_b0ab299b26ee_accstatus();
    test_the_identity_and_the_other_mandatory_attributes();
    test_the_operations_of_the_af_go_through_the_udm_and_the_udr();

    sent_clear();
    printf("nef-iptv: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
