/*
 * Unit tests of the MBSUserService API and the MBSUserDataIngestSession API of the NEF (TS 29.522 V19.7.0 clauses 5.26 and 5.27,
 * src/nef/nnef-relay-api.c): the NEF serves the two services of the MBSF to an AF outside the trusted DN, relays the requests of the
 * AF and the answers of the MBSF, negotiates the features separately with each side, and passes the errors on with their
 * ProblemDetails. The AF requests and the answers of the MBSF go through the real entry points nef_api_handle_request() and
 * nef_api_handle_response(); what leaves the NEF is caught where the server and the clients are.
 *
 * Cases of the board (ProjectTrackers board 84, cards 267, 441, 470, 741 and 775): the id of each is in the name of its test.
 * Self-contained (its own main): `meson test nef-relay-rows`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "relay.h"
#include "nnef-relay-api.h"
#include "nnef-request.h"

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
    const char *argv[] = { "nef-relay-rows", "-c", path, NULL };

    snprintf(dir, sizeof(dir), "%s/nef-relay-rows-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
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
    char *content_type;
    char *allow;
    char *body;
    char *title;
    char *detail;
    char *cause;
    int answers;
} sent;

/* The last request that the NEF sent to the MBSF */
static struct {
    char *method;
    char *uri;
    char *body;
    char *content_type;
    nef_res_t *res;
    int requests;
} mbsf;

static void sent_clear(void)
{
    if (sent.location) ogs_free(sent.location);
    if (sent.content_type) ogs_free(sent.content_type);
    if (sent.allow) ogs_free(sent.allow);
    if (sent.body) ogs_free(sent.body);
    if (sent.title) ogs_free(sent.title);
    if (sent.detail) ogs_free(sent.detail);
    if (sent.cause) ogs_free(sent.cause);
    memset(&sent, 0, sizeof(sent));
}

static void mbsf_clear(void)
{
    if (mbsf.method) ogs_free(mbsf.method);
    if (mbsf.uri) ogs_free(mbsf.uri);
    if (mbsf.body) ogs_free(mbsf.body);
    if (mbsf.content_type) ogs_free(mbsf.content_type);
    memset(&mbsf, 0, sizeof(mbsf));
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
    const char *type = response->http.headers ?
        ogs_hash_get(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_HASH_KEY_STRING) : NULL;
    const char *allow = response->http.headers ? ogs_hash_get(response->http.headers, "Allow", OGS_HASH_KEY_STRING) : NULL;

    (void)stream;
    sent_clear();
    sent.answers++;
    sent.status = response->status;
    sent.location = location ? ogs_strdup(location) : NULL;
    sent.content_type = type ? ogs_strdup(type) : NULL;
    sent.allow = allow ? ogs_strdup(allow) : NULL;
    sent.body = response->http.content ? ogs_strndup(response->http.content, response->http.content_length) : NULL;
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)stream;
    (void)message;
    sent_clear();
    sent.answers++;
    sent.status = status;
    sent.title = title ? ogs_strdup(title) : NULL;
    sent.detail = detail ? ogs_strdup(detail) : NULL;
    sent.cause = cause ? ogs_strdup(cause) : NULL;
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
    char *uri = ogs_msprintf("http://nef.test/%s/%s", h->service.name, h->api.version);
    int i;

    (void)server;
    for (i = 0; i < OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT && h->resource.component[i]; i++) {
        char *next = ogs_msprintf("%s/%s", uri, h->resource.component[i]);

        ogs_free(uri);
        uri = next;
    }
    return uri;
}

/* the request to the MBSF is built where the NEF has it on its stack: what is of it for the test is kept */
int __wrap_nef_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data), nef_res_t *res, ogs_sbi_stream_t *stream, void *data)
{
    ogs_sbi_request_t *request = build(res, data);
    const char *type = ogs_sbi_header_get(request->http.headers, OGS_SBI_CONTENT_TYPE);
    int requests = mbsf.requests + 1;

    (void)service_name;
    (void)discovery_option;
    (void)stream;
    mbsf_clear();
    mbsf.requests = requests;
    mbsf.res = res;
    mbsf.method = ogs_strdup(request->h.method);
    mbsf.uri = ogs_msprintf("%s/%s/%s%s%s", request->h.service.name, request->h.api.version, request->h.resource.component[0],
            request->h.resource.component[1] ? "/" : "", request->h.resource.component[1] ? request->h.resource.component[1] : "");
    mbsf.body = request->http.content ? ogs_strdup(request->http.content) : NULL;
    mbsf.content_type = type ? ogs_strdup(type) : NULL;
    ogs_sbi_request_free(request);
    return OGS_OK;
}

static int stream_dummy;

static ogs_sbi_stream_t *stream_of(void)
{
    return (ogs_sbi_stream_t *)&stream_dummy;      /* never read: the sending is caught */
}

/* A request of the AF on the API \p api: \p method with \p id of the resource (NULL for the collection) and \p body */
static void af_request(const nef_api_t *api, const char *method, const char *id, const char *body)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_msprintf("/%s/v1/%s%s%s", api->nbi_name, api->collection, id ? "/" : "", id ? id : "");
    if (body) {
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
    }
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)method;
    message.h.uri = request->h.uri;
    message.h.service.name = (char *)api->nbi_name;
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)api->collection;
    message.h.resource.component[1] = (char *)id;
    sent_clear();
    nef_api_handle_request(api, stream_of(), &message, request);
    ogs_sbi_request_free(request);
}

/* The answer of the MBSF to the request that the NEF made last: \p method is that of the request it answers */
static void mbsf_answers(const nef_api_t *api, const char *method, int status, const char *location, const char *body)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();
    nef_res_t *res = mbsf.res;

    ogs_assert(response);
    ogs_assert(res);
    response->status = status;
    response->h.method = ogs_strdup(method);
    if (location)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_LOCATION, location);
    if (body) {
        response->http.content = ogs_strdup(body);
        response->http.content_length = strlen(body);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }
    sent_clear();
    nef_api_handle_response(api, res, stream_of(), response);
    ogs_sbi_response_free(response);
}

#define US_BODY "{\"extServiceIds\":[\"urn:example:us\"],\"servType\":\"BROADCAST\",\"servClass\":\"urn:example:class\"," \
    "\"servAnnModes\":[\"PASSED_BACK\"],\"servNameDescs\":[{\"language\":\"en\",\"servName\":\"Service\"}]}"
#define US_URI  "http://mbsf.test/nmbsf-mbs-us/v1/mbs-user-services/us-77"
#define ING_URI "http://mbsf.test/nmbsf-mbs-ud-ingest/v1/sessions/ing-9"

static bool has(const char *text, const char *part)
{
    return text && strstr(text, part) != NULL;
}

static const char *str_of(cJSON *doc, const char *name)
{
    cJSON *v = doc ? cJSON_GetObjectItemCaseSensitive(doc, name) : NULL;

    return cJSON_IsString(v) ? v->valuestring : NULL;
}

/* The AF creates an MBS User Service at the NEF and the MBSF answers 201; the id the NEF assigned is returned (a copy) */
static char *create_user_service(void)
{
    char *id = NULL;

    mbsf_clear();
    af_request(&nef_api_mbs_us, "POST", NULL, US_BODY);
    ogs_assert(mbsf.res);
    mbsf_answers(&nef_api_mbs_us, "POST", 201, US_URI, US_BODY);
    ogs_assert(sent.status == 201);
    id = ogs_strdup(mbsf.res->res_id);
    return id;
}

/* The AF creates an ingest session of the user service \p us_id and the MBSF answers 201 */
static char *create_ingest_session(const char *us_id)
{
    char *body = ogs_msprintf("{\"mbsUserServId\":\"%s\",\"mbsDisSessInfos\":{\"k1\":{\"distrMethod\":\"OBJECT\","
            "\"maxContBitRate\":\"1 Mbps\"}}}", us_id), *id = NULL;

    mbsf_clear();
    af_request(&nef_api_mbs_ingest_session, "POST", NULL, body);
    ogs_assert(mbsf.res);
    mbsf_answers(&nef_api_mbs_ingest_session, "POST", 201, ING_URI, body);
    ogs_assert(sent.status == 201);
    id = ogs_strdup(mbsf.res->res_id);
    ogs_free(body);
    return id;
}

/*
 * TS 26.502 V19.6.0 Table 7.2-1: “NOTE: To support MBS Application Providers (AF/AS) outside the trusted DN, these services shall be exposed via the NEF (N33+Nmb5) as Nnef_MBSUserService and Nnef_MBSUserDataIngestSession respectively, as specified in clauses 4.4.29.5 and 4.4.29.6 respectively of TS 29.522 [15]. In this case, the NEF performs any necessary mapping between external parameters and internal 5GC parameters (e.g., translating externally formatted target service area identification to Tracking Area Identifier (TAI) list and/or Cell ID list).”
 * TS 29.522 V19.7.0 clause 4.4.29.5.1: “The procedures described in the clauses below are used by an external/untrusted AF (e.g. MBS Application Provider that lies outside the trusted DN) to manage MBS User Services via the NEF, i.e. create, retrieve, update and delete an MBS User Service, as defined in 3GPP TS 26.502 [65].”
 */
static void test_34ad08ed0ae4_the_nef_exposes_both_services_to_the_af_and_relays_them_to_the_mbsf(void)
{
    char *us_id = NULL;

    /* the two APIs of the AF are those of the NEF; each is relayed to the service of the MBSF of the same data types */
    CHECK(nef_api_find("3gpp-mbs-us", "mbs-user-services") == &nef_api_mbs_us);
    CHECK(nef_api_find("3gpp-mbs-ud-ingest", "sessions") == &nef_api_mbs_ingest_session);
    CHECK_STR("nmbsf-mbs-us", nef_api_mbs_us.sbi_name);
    CHECK_STR("nmbsf-mbs-ud-ingest", nef_api_mbs_ingest_session.sbi_name);

    mbsf_clear();
    af_request(&nef_api_mbs_us, "POST", NULL, US_BODY);
    CHECK_INT(1, mbsf.requests);
    CHECK_STR("POST", mbsf.method);
    CHECK_STR("nmbsf-mbs-us/v1/mbs-user-services", mbsf.uri);
    mbsf_answers(&nef_api_mbs_us, "POST", 201, US_URI, US_BODY);
    CHECK_INT(201, sent.status);
    us_id = ogs_strdup(mbsf.res->res_id);

    af_request(&nef_api_mbs_ingest_session, "POST", NULL,
            "{\"mbsUserServId\":\"x\",\"mbsDisSessInfos\":{\"k1\":{\"distrMethod\":\"OBJECT\",\"maxContBitRate\":\"1 Mbps\"}}}");
    CHECK_STR("nmbsf-mbs-ud-ingest/v1/sessions", mbsf.uri);
    mbsf_answers(&nef_api_mbs_ingest_session, "POST", 201, ING_URI, "{\"mbsUserServId\":\"us-77\",\"mbsDisSessInfos\":{}}");
    ogs_free(us_id);
    nef_res_remove_all();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.6.1: “The procedures described in the clauses below are used by an external/untrusted AF (e.g. MBS Application Provider that lies outside the trusted DN) to manage an MBS User Data Ingest Session along with its subordinate MBS Distribution Session(s) via the NEF, i.e. create, retrieve, update/modify and delete an MBS User Data Ingest Session, create, retrieve, update/modify and delete an MBS User Data Ingest Session Status subscription, and manage the related MBS User Data Ingest Session Status subscriptions/notifications, as defined in 3GPP TS 26.502 [65].”
 */
static void test_5b90ff93596a_the_af_manages_an_ingest_session_through_the_nef(void)
{
    char *us_id = create_user_service(), *ing_id = NULL;
    cJSON *rep = NULL;

    /* create: the user service of the body is named by the id of the NEF and known to the MBSF by its own */
    mbsf_clear();
    {
        char *body = ogs_msprintf("{\"mbsUserServId\":\"%s\",\"mbsDisSessInfos\":{\"k1\":{\"distrMethod\":\"OBJECT\","
                "\"maxContBitRate\":\"1 Mbps\"}}}", us_id);

        af_request(&nef_api_mbs_ingest_session, "POST", NULL, body);
        ogs_free(body);
    }
    CHECK_STR("POST", mbsf.method);
    CHECK(has(mbsf.body, "\"mbsUserServId\":\"us-77\""));
    mbsf_answers(&nef_api_mbs_ingest_session, "POST", 201, ING_URI, mbsf.body);
    CHECK_INT(201, sent.status);
    CHECK(has(sent.location, "/3gpp-mbs-ud-ingest/v1/sessions/"));
    rep = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK_STR(us_id, str_of(rep, "mbsUserServId"));
    cJSON_Delete(rep);
    ing_id = ogs_strdup(mbsf.res->res_id);

    /* retrieve */
    af_request(&nef_api_mbs_ingest_session, "GET", ing_id, NULL);
    CHECK_STR("GET", mbsf.method);
    CHECK_STR("nmbsf-mbs-ud-ingest/v1/sessions/ing-9", mbsf.uri);
    mbsf_answers(&nef_api_mbs_ingest_session, "GET", 200, NULL, "{\"mbsUserServId\":\"us-77\",\"mbsDisSessInfos\":{}}");
    CHECK_INT(200, sent.status);
    rep = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK_STR(us_id, str_of(rep, "mbsUserServId"));
    cJSON_Delete(rep);

    /* update/modify */
    af_request(&nef_api_mbs_ingest_session, "PATCH", ing_id, "{\"actPeriods\":[{\"startTime\":\"2030-01-01T10:00:00Z\"}]}");
    CHECK_STR("PATCH", mbsf.method);
    mbsf_answers(&nef_api_mbs_ingest_session, "PATCH", 200, NULL, "{\"mbsUserServId\":\"us-77\",\"mbsDisSessInfos\":{}}");
    CHECK_INT(200, sent.status);

    /* delete */
    af_request(&nef_api_mbs_ingest_session, "DELETE", ing_id, NULL);
    CHECK_STR("DELETE", mbsf.method);
    mbsf_answers(&nef_api_mbs_ingest_session, "DELETE", 204, NULL, NULL);
    CHECK_INT(204, sent.status);
    af_request(&nef_api_mbs_ingest_session, "GET", ing_id, NULL);
    CHECK_INT(404, sent.status);

    ogs_free(ing_id);
    ogs_free(us_id);
    nef_res_remove_all();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.6: “The table below defines the features applicable to the MBSUserDataIngestSession API. Those features are negotiated as described in clause 5.2.7 of 3GPP TS 29.122 [4].”
 * TS 29.522 V19.7.0 Table 5.27.6-1: “3 | 5MBS2 | This feature indicates the support of the Rel-18 enhancements to the 5G Multicast/Broadcast services. The following functionalities are supported: - Support the provisioning of the Associated Session Identifier to enable 5MBS MOCN Network Sharing scenarios (e.g., MOCN with multiple broadcast MBS sessions transmitting the same content via different Core Networks). - Support NR RedCap UE Information provisioning during MBS Distribution Session creation/update. - Support the possibility for the active periods of an MBS User Data Ingest Session to be expressed in the form of a repetition rule.”
 * TS 29.522 V19.7.0 Table 5.27.6-1: “5 | MBSPatchEnh | This feature indicates the support of the enhancements to the PATCH method on the "Individual MBS User Data Ingest Session" resource to support individual map elements removal.”
 */
static void test_543764302cff_the_features_of_the_ingest_session_api_are_negotiated_by_number_with_each_side(void)
{
    char *us_id = create_user_service();
    char *body = ogs_msprintf("{\"mbsUserServId\":\"%s\",\"mbsDisSessInfos\":{\"k1\":{\"distrMethod\":\"OBJECT\","
            "\"maxContBitRate\":\"1 Mbps\"}},\"suppFeat\":\"14\"}", us_id);
    cJSON *sent_to_mbsf = NULL, *rep = NULL;

    /* the table: 5MBS2 is feature 3 and MBSPatchEnh feature 5 of the API of the NEF, features 1 and 4 of the API of the MBSF */
    CHECK(nef_api_mbs_ingest_session.features != NULL);
    CHECK_INT(0x1, nef_features_to_producer(nef_api_mbs_ingest_session.features, 0x4));
    CHECK_INT(0x8, nef_features_to_producer(nef_api_mbs_ingest_session.features, 0x10));
    CHECK_INT(0x4, nef_features_from_producer(nef_api_mbs_ingest_session.features, 0x1));
    CHECK_INT(0x10, nef_features_from_producer(nef_api_mbs_ingest_session.features, 0x8));

    /* the AF names the features 3 and 5 (0x14): the MBSF is told those that are its features 1 and 4 (0x9) */
    mbsf_clear();
    af_request(&nef_api_mbs_ingest_session, "POST", NULL, body);
    sent_to_mbsf = mbsf.body ? cJSON_Parse(mbsf.body) : NULL;
    CHECK_STR("9", str_of(sent_to_mbsf, "suppFeat"));
    cJSON_Delete(sent_to_mbsf);

    /* the MBSF supports 1 and 4 and 3 (0xd): the AF is told the features it named that all support, in its own numbers (0x14) */
    mbsf_answers(&nef_api_mbs_ingest_session, "POST", 201, ING_URI,
            "{\"mbsUserServId\":\"us-77\",\"mbsDisSessInfos\":{},\"suppFeat\":\"d\"}");
    CHECK_INT(201, sent.status);
    rep = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK_STR("14", str_of(rep, "suppFeat"));
    cJSON_Delete(rep);

    ogs_free(body);
    ogs_free(us_id);
    nef_res_remove_all();
}

/*
 * TS 29.522 V19.7.0 clause 5.26.6: “The table below defines the features applicable to the MBSUserService API. Those features are negotiated as described in clause 5.2.7 of 3GPP TS 29.122 [4].”
 * TS 29.522 V19.7.0 Table 5.26.6-1: “Feature number | Feature Name | Description”
 */
static void test_523a2189c036_the_user_service_api_has_no_feature_and_answers_none(void)
{
    cJSON *rep = NULL;

    /* no feature of the table is supported: whatever the AF names, the MBSF is told none, and the AF is answered none */
    CHECK(nef_api_mbs_us.features != NULL);
    CHECK_INT(0, nef_features_to_producer(nef_api_mbs_us.features, 0xffffffff));
    CHECK_INT(0, nef_features_from_producer(nef_api_mbs_us.features, 0xffffffff));
    mbsf_clear();
    {
        cJSON *doc = cJSON_Parse(US_BODY);
        char *text = NULL;

        cJSON_AddStringToObject(doc, "suppFeat", "7");
        text = cJSON_PrintUnformatted(doc);
        af_request(&nef_api_mbs_us, "POST", NULL, text);
        cJSON_free(text);
        cJSON_Delete(doc);
    }
    rep = mbsf.body ? cJSON_Parse(mbsf.body) : NULL;
    CHECK_STR("0", str_of(rep, "suppFeat"));
    cJSON_Delete(rep);
    mbsf_answers(&nef_api_mbs_us, "POST", 201, US_URI, "{\"extServiceIds\":[\"urn:example:us\"],\"suppFeat\":\"3\"}");
    rep = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK_STR("0", str_of(rep, "suppFeat"));
    cJSON_Delete(rep);
    nef_res_remove_all();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.3.3.3: “This method shall support the request data structures specified in table 5.27.2.3.3.3-2 and the response data structures and response codes specified in table 5.27.2.3.3.3-3.”
 * TS 29.522 V19.7.0 Table 5.27.2.3.3.3-2: “MBSUserDataIngSessionPatch | C | 0..1 | Contains the parameters to request the modification of the "Individual MBS User Data Ingest Session" resource. When the "MBSPatchEnh" feature is supported, this data type is deprecated as a representation of this HTTP PATCH request body and the MBSUserDataIngSessionPatchEnh should be used instead.”
 */
static void test_1da556d5a6bc_the_patch_body_of_an_ingest_session_is_relayed_as_a_json_merge_patch(void)
{
    char *us_id = create_user_service(), *ing_id = create_ingest_session(us_id);

    af_request(&nef_api_mbs_ingest_session, "PATCH", ing_id, NULL);
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    af_request(&nef_api_mbs_ingest_session, "PATCH", ing_id, "[1]");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", sent.cause);

    mbsf_clear();
    af_request(&nef_api_mbs_ingest_session, "PATCH", ing_id, "{\"actPeriods\":[{\"startTime\":\"2030-01-01T10:00:00Z\"}]}");
    CHECK_INT(1, mbsf.requests);
    CHECK_STR("PATCH", mbsf.method);
    CHECK_STR("nmbsf-mbs-ud-ingest/v1/sessions/ing-9", mbsf.uri);
    CHECK_STR("application/merge-patch+json", mbsf.content_type);
    CHECK(has(mbsf.body, "\"actPeriods\":[{\"startTime\":\"2030-01-01T10:00:00Z\"}]"));
    ogs_free(ing_id);
    ogs_free(us_id);
    nef_res_remove_all();
}

/*
 * TS 29.522 V19.7.0 Table 5.27.2.3.3.3-2: “MBSUserDataIngSessionPatchEnh | C | 0..1 | Contains the parameters to request the modification of an existing "Individual MBS User Data Ingest Session" resource.”
 */
static void test_1f68e326bb41_the_enhanced_patch_removes_a_map_element_with_null(void)
{
    char *us_id = create_user_service(), *ing_id = create_ingest_session(us_id);

    /* the feature MBSPatchEnh is the support of the removal of individual map elements: null removes one, and the MBSF is told so */
    mbsf_clear();
    af_request(&nef_api_mbs_ingest_session, "PATCH", ing_id, "{\"mbsDisSessInfos\":{\"k1\":null}}");
    CHECK_STR("PATCH", mbsf.method);
    CHECK_STR("application/merge-patch+json", mbsf.content_type);
    CHECK(has(mbsf.body, "\"mbsDisSessInfos\":{\"k1\":null}"));
    mbsf_answers(&nef_api_mbs_ingest_session, "PATCH", 204, NULL, NULL);
    CHECK_INT(204, sent.status);

    /* the NEF keeps the representation without the element, and with the others */
    {
        nef_res_t *res = nef_res_find(NEF_RES_MBS_INGEST_SESSION, ing_id);
        cJSON *kept = res && res->body ? cJSON_Parse(res->body) : NULL;
        cJSON *infos = kept ? cJSON_GetObjectItemCaseSensitive(kept, "mbsDisSessInfos") : NULL;

        CHECK(res != NULL);
        CHECK(cJSON_IsObject(infos));
        CHECK(cJSON_GetObjectItemCaseSensitive(infos, "k1") == NULL);
        CHECK(str_of(kept, "mbsUserServId") != NULL);
        cJSON_Delete(kept);
    }
    ogs_free(ing_id);
    ogs_free(us_id);
    nef_res_remove_all();
}

/*
 * A request that the NEF rejects is answered with the status and the ProblemDetails that name what is wrong; an answer of the MBSF
 * that rejects it is passed on with its status and its ProblemDetails.
 */
static void relayed_problem(const nef_api_t *api, const char *method, int status, const char *cause)
{
    char *problem = ogs_msprintf("{\"status\":%d,\"cause\":\"%s\",\"title\":\"from the MBSF\"}", status, cause);
    cJSON *rep = NULL;

    mbsf_answers(api, method, status, NULL, problem);
    CHECK_INT(status, sent.status);
    rep = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK_STR(cause, str_of(rep, "cause"));
    CHECK_STR("from the MBSF", str_of(rep, "title"));
    cJSON_Delete(rep);
    ogs_free(problem);
}

/*
 * TS 29.522 V19.7.0 Table 5.27.2.2.3.2-3: “ProblemDetailsMBS | O | 0..1 | 400 Bad Request | (NOTE 2)”
 */
static void test_377f6e9f81fa_a_bad_request_is_answered_400_and_the_400_of_the_mbsf_is_passed_on(void)
{
    mbsf_clear();
    af_request(&nef_api_mbs_ingest_session, "POST", NULL, NULL);
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    af_request(&nef_api_mbs_ingest_session, "POST", NULL, "{\"mbsDisSessInfos\":{}}");
    CHECK_INT(400, sent.status);
    CHECK_STR("mbsUserServId", sent.detail);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_INT(0, mbsf.requests);

    af_request(&nef_api_mbs_ingest_session, "POST", NULL, "{\"mbsUserServId\":\"x\",\"mbsDisSessInfos\":{}}");
    CHECK_INT(1, mbsf.requests);
    relayed_problem(&nef_api_mbs_ingest_session, "POST", 400, "MANDATORY_IE_INCORRECT");
    nef_res_remove_all();
}

/*
 * TS 29.522 V19.7.0 Table 5.27.2.2.3.2-3: “ProblemDetailsMBS | O | 0..1 | 403 Forbidden | (NOTE 2)”
 */
static void test_030dbf026407_the_403_of_the_mbsf_is_passed_on_with_its_problem_details(void)
{
    mbsf_clear();
    af_request(&nef_api_mbs_ingest_session, "POST", NULL, "{\"mbsUserServId\":\"x\",\"mbsDisSessInfos\":{}}");
    CHECK_INT(1, mbsf.requests);
    relayed_problem(&nef_api_mbs_ingest_session, "POST", 403, "UNAUTHORIZED_SERVICE_AREA");
    CHECK_STR("application/json", sent.content_type);
    nef_res_remove_all();
}

/*
 * TS 29.522 V19.7.0 Table 5.27.2.2.3.2-3: “ProblemDetailsMBS | O | 0..1 | 404 Not Found | (NOTE 2)”
 */
static void test_40f0c696e390_an_unknown_session_is_not_found_and_the_404_of_the_mbsf_is_passed_on(void)
{
    char *us_id = create_user_service(), *ing_id = create_ingest_session(us_id);

    af_request(&nef_api_mbs_ingest_session, "GET", "no-such-session", NULL);
    CHECK_INT(404, sent.status);
    af_request(&nef_api_mbs_ingest_session, "GET", ing_id, NULL);
    CHECK(mbsf.requests > 0);
    relayed_problem(&nef_api_mbs_ingest_session, "GET", 404, "SESSION_NOT_FOUND");
    ogs_free(ing_id);
    ogs_free(us_id);
    nef_res_remove_all();
}

/*
 * TS 29.580 V19.6.0 clause A.3: “The request is rejected by the NEF and more details (along with ProblemDetails) may”
 */
static void test_43e2428eb978_a_request_rejected_by_the_nef_carries_the_details_of_the_problem(void)
{
    mbsf_clear();
    af_request(&nef_api_mbs_ingest_session, "POST", NULL, "{\"mbsDisSessInfos\":{}}");
    CHECK_INT(400, sent.status);
    CHECK(sent.title != NULL);
    CHECK_STR("mbsUserServId", sent.detail);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);

    af_request(&nef_api_mbs_us, "POST", NULL, "{\"servType\":\"BROADCAST\"}");
    CHECK_INT(400, sent.status);
    CHECK(sent.title != NULL);
    CHECK(sent.detail != NULL);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);

    af_request(&nef_api_mbs_us, "GET", "no-such-service", NULL);
    CHECK_INT(404, sent.status);
    CHECK(sent.title != NULL);
    CHECK_INT(0, mbsf.requests);
}

/*
 * TS 29.522 V19.7.0 clause 5.26.7.3: “The application errors defined for the MBSUserService API are listed in table 5.26.7.3-1.”
 */
static void test_0ef2bf610932_f128f90357c9_an_error_of_the_mbsf_reaches_the_af_with_its_status_and_problem_details(void)
{
    char *us_id = create_user_service();

    /* the table of application errors of the API is empty: what the MBSF says of an error is what the AF gets */
    af_request(&nef_api_mbs_us, "DELETE", us_id, NULL);
    CHECK_STR("DELETE", mbsf.method);
    relayed_problem(&nef_api_mbs_us, "DELETE", 409, "MBS_USER_SERVICE_IN_USE");
    af_request(&nef_api_mbs_us, "DELETE", us_id, NULL);
    relayed_problem(&nef_api_mbs_us, "DELETE", 500, "UNSPECIFIED_NF_FAILURE");
    ogs_free(us_id);
    nef_res_remove_all();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.7.2: “In this Release of the specification, there are no additional protocol errors applicable for the MBSUserDataIngestSession API.”
 */
static void test_00b68860a31d_the_errors_of_the_ingest_session_api_are_the_general_protocol_errors(void)
{
    static const char *const general[] = {
        "MANDATORY_IE_MISSING", "MANDATORY_IE_INCORRECT", "RESOURCE_URI_STRUCTURE_NOT_FOUND", "INVALID_API", "UNSPECIFIED_NF_FAILURE",
        NULL
    };
    int i, ok;

    mbsf_clear();
    af_request(&nef_api_mbs_ingest_session, "POST", NULL, NULL);
    CHECK_INT(400, sent.status);
    for (ok = 0, i = 0; sent.cause && general[i]; i++)
        ok |= !strcmp(general[i], sent.cause);
    CHECK(ok);

    af_request(&nef_api_mbs_ingest_session, "POST", NULL, "[]");
    CHECK_INT(400, sent.status);
    for (ok = 0, i = 0; sent.cause && general[i]; i++)
        ok |= !strcmp(general[i], sent.cause);
    CHECK(ok);

    /* an unknown session and a method the resource has not are answered with the status of TS 29.500 and no cause of the API */
    af_request(&nef_api_mbs_ingest_session, "GET", "no-such-session", NULL);
    CHECK_INT(404, sent.status);
    CHECK(sent.cause == NULL);
    af_request(&nef_api_mbs_ingest_session, "DELETE", NULL, NULL);
    CHECK_INT(405, sent.status);
    CHECK_STR("GET, POST", sent.allow);
}

/*
 * TS 29.522 V19.7.0 clause 5.26.2.2.3.1: “This method allows an AF to retrieve all the active MBS User Service resources at the NEF.”
 */
static void test_3d665348a5d8_the_collection_of_user_services_is_got_without_a_query_parameter(void)
{
    char *us_id = NULL;
    cJSON *rep = NULL;

    af_request(&nef_api_mbs_us, "GET", NULL, NULL);
    CHECK_INT(200, sent.status);
    rep = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(cJSON_IsArray(rep) && cJSON_GetArraySize(rep) == 0);
    cJSON_Delete(rep);

    us_id = create_user_service();
    af_request(&nef_api_mbs_us, "GET", NULL, NULL);
    CHECK_INT(200, sent.status);
    rep = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK_INT(1, cJSON_GetArraySize(rep));
    CHECK_STR("urn:example:class", str_of(cJSON_GetArrayItem(rep, 0), "servClass"));
    cJSON_Delete(rep);
    ogs_free(us_id);
    nef_res_remove_all();
}

int main(void)
{
    if (nef_setup() != OGS_OK) {
        fprintf(stderr, "setup failed\n");
        return 2;
    }

    test_34ad08ed0ae4_the_nef_exposes_both_services_to_the_af_and_relays_them_to_the_mbsf();
    test_5b90ff93596a_the_af_manages_an_ingest_session_through_the_nef();
    test_543764302cff_the_features_of_the_ingest_session_api_are_negotiated_by_number_with_each_side();
    test_523a2189c036_the_user_service_api_has_no_feature_and_answers_none();
    test_1da556d5a6bc_the_patch_body_of_an_ingest_session_is_relayed_as_a_json_merge_patch();
    test_1f68e326bb41_the_enhanced_patch_removes_a_map_element_with_null();
    test_377f6e9f81fa_a_bad_request_is_answered_400_and_the_400_of_the_mbsf_is_passed_on();
    test_030dbf026407_the_403_of_the_mbsf_is_passed_on_with_its_problem_details();
    test_40f0c696e390_an_unknown_session_is_not_found_and_the_404_of_the_mbsf_is_passed_on();
    test_43e2428eb978_a_request_rejected_by_the_nef_carries_the_details_of_the_problem();
    test_0ef2bf610932_f128f90357c9_an_error_of_the_mbsf_reaches_the_af_with_its_status_and_problem_details();
    test_00b68860a31d_the_errors_of_the_ingest_session_api_are_the_general_protocol_errors();
    test_3d665348a5d8_the_collection_of_user_services_is_got_without_a_query_parameter();

    printf("nef-relay-rows: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
