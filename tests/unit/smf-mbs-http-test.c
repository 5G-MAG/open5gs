/*
 * Unit tests of the protocol errors that the MB-SMF generates for a request of Nmbsmf_MBSSession or Nmbsmf_TMGI (src/smf/mbs-http.c):
 * the request is checked before its body is parsed, and what the MB-SMF answers is caught at the server.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-http`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "smf-sm.h"
#include "sbi-path.h"
#include "nmbsmf-handler.h"
#include "mbs-http.h"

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
    "    ue: 1024\n"
    "smf:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "        port: 7777\n"
    "  pfcp:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "    client:\n"
    "      upf:\n"
    "        - address: 127.0.0.7\n"
    "  gtpc:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  gtpu:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  session:\n"
    "    - subnet: 10.45.0.0/16\n"
    "      gateway: 10.45.0.1\n"
    "  dns:\n"
    "    - 8.8.8.8\n"
    "  info:\n"
    "    - s_nssai:\n"
    "        - sst: 1\n"
    "          sd: 1\n"
    "          dnn:\n"
    "            - internet\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 001\n"
    "            mnc: 01\n"
    "          tac: 1\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-mbs-http-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-mbs-http", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/smf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("smf") != OGS_OK) return OGS_ERROR;
    ogs_gtp_context_init(ogs_app()->pool.nf * OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    smf_context_init();
    if (ogs_gtp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_sbi_context_parse_config("smf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (smf_context_parse_config() != OGS_OK) return OGS_ERROR;

    {
        ogs_socknode_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_list);
        if (!node) return OGS_ERROR;
        ogs_pfcp_self()->pfcp_addr = node->addr;
    }
    return OGS_OK;
}

/*
 * What the MB-SMF answers is caught at the server: the status, the cause of the ProblemDetails, the invalid parameter and the
 * header fields that matter.
 */
typedef struct answer_s {
    bool answered;
    int status;
    char *cause;
    char *param;
    char *allow;
    char *retry_after;
    char *accept_patch;
} answer_t;

static answer_t answer;

static void answer_clear(void)
{
    ogs_free(answer.cause);
    ogs_free(answer.param);
    ogs_free(answer.allow);
    ogs_free(answer.retry_after);
    ogs_free(answer.accept_patch);
    memset(&answer, 0, sizeof(answer));
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
bool __wrap_ogs_sbi_server_send_invalid_param(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause, const char *param, const char *reason);
bool __wrap_ogs_sbi_server_send_method_not_allowed(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, const char *allow);

static char *header_copy(ogs_hash_t *headers, const char *name)
{
    const char *value = ogs_sbi_oauth2_header_get(headers, name);

    return value ? ogs_strdup(value) : NULL;
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    (void)stream;
    answer_clear();
    answer.answered = true;
    answer.status = response->status;
    answer.allow = header_copy(response->http.headers, "Allow");
    answer.retry_after = header_copy(response->http.headers, "Retry-After");
    answer.accept_patch = header_copy(response->http.headers, "Accept-Patch");
    if (response->http.content) {
        cJSON *json = cJSON_Parse(response->http.content);
        cJSON *cause = json ? cJSON_GetObjectItemCaseSensitive(json, "cause") : NULL;

        if (cause && cJSON_IsString(cause))
            answer.cause = ogs_strdup(cause->valuestring);
        cJSON_Delete(json);
    }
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
    answer_clear();
    answer.answered = true;
    answer.status = status;
    answer.cause = cause ? ogs_strdup(cause) : NULL;
    return true;
}

bool __wrap_ogs_sbi_server_send_invalid_param(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause, const char *param, const char *reason)
{
    (void)reason;
    __wrap_ogs_sbi_server_send_error(stream, status, message, title, detail, cause);
    answer.param = param ? ogs_strdup(param) : NULL;
    return true;
}

bool __wrap_ogs_sbi_server_send_method_not_allowed(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, const char *allow)
{
    (void)stream;
    (void)message;
    answer_clear();
    answer.answered = true;
    answer.status = OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED;
    answer.allow = ogs_strdup(allow);
    return true;
}

static int fake_stream;     /* only its address is used */

/* A request of a client: \p body is NULL for none; \p content_length is what the Content-Length header says (NULL for no header) */
static ogs_sbi_request_t *request_new(const char *method, const char *uri, const char *content_type, const char *body,
        const char *content_length)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup(uri);
    if (content_type)
        ogs_sbi_header_set(request->http.headers, "content-type", content_type);
    if (content_length)
        ogs_sbi_header_set(request->http.headers, "content-length", content_length);
    if (body) {
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
    }
    return request;
}

static bool rejected(ogs_sbi_request_t *request)
{
    bool result;

    answer_clear();
    result = smf_mbs_http_reject_at((ogs_sbi_stream_t *)&fake_stream, request, 1000);
    CHECK(result == answer.answered);
    ogs_sbi_request_free(request);
    return result;
}

#define SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"
#define TMGI "/nmbsmf-tmgi/v1/tmgi"
#define JSON "application/json"
#define BODY "{}"
#define SESSIONS_V2 "/nmbsmf-mbssession/v2/mbs-sessions"
#define TMGI_V3 "/nmbsmf-tmgi/v3/tmgi"
#define MEDIA_JSON_PATCH "application/json-patch+json"
#define MEDIA_MERGE_PATCH "application/merge-patch+json"
#define MEDIA_MULTIPART "multipart/related; boundary=x"
#define CAUSE_INCORRECT_LENGTH "INCORRECT_LENGTH"
#define CAUSE_INBOUND_SERVER_ERROR "INBOUND_SERVER_ERROR"
#define TITLE_BAD_GATEWAY "Bad Gateway"
#define CAUSE_MAX_JSON_SIZE_EXCEEDED "MAX_JSON_SIZE_EXCEEDED"
#define MAX_JSON_SIZE 16000000
#define CAUSE_NF_SERVICE_CONGESTION "NF_SERVICE_CONGESTION"
#define CAUSE_RESOURCE_URI_STRUCTURE_NOT_FOUND "RESOURCE_URI_STRUCTURE_NOT_FOUND"
#define CAUSE_SUBSCRIPTION_NOT_FOUND "SUBSCRIPTION_NOT_FOUND"
#define CAUSE_INVALID_MSG_FORMAT "INVALID_MSG_FORMAT"
#define NOT_JSON "{bad"
#define SVC_TMGI "nmbsmf-tmgi"
#define SVC_SESSION "nmbsmf-mbssession"
#define SM_CONTEXTS "/nsmf-pdusession/v1/sm-contexts"
#define BODY_REPEATED_NAME "{\"serviceType\":\"MULTICAST\",\"serviceType\":\"BROADCAST\"}"
#define BODY_REPEATED_NAME_NESTED "{\"mbsSession\":{\"mbsServiceArea\":{\"taiList\":[]},\"mbsServiceArea\":{}}}"
#define BODY_REPEATED_NAME_IN_ARRAY "{\"list\":[{\"a\":1},{\"b\":1,\"b\":2}]}"
#define BODY_SAME_NAME_IN_OBJECTS "{\"a\":{\"x\":1},\"b\":{\"x\":2},\"c\":[{\"x\":1},{\"x\":2}]}"
#define BODY_PATCH_REPEATED_NAME "[{\"op\":\"replace\",\"path\":\"/a\",\"path\":\"/b\",\"value\":1}]"
#define BODY_PATCH_OK "[{\"op\":\"replace\",\"path\":\"/a\",\"value\":1},{\"op\":\"replace\",\"path\":\"/b\",\"value\":2}]"
#define MULTIPART_BOUNDARY "----boundary"

/* Case c589b1b78d9e: what the MB-SMF accepts passes the check and is left to the handlers. */
static void test_c589b1b78d9e_requests_that_are_in_order_pass(void)
{
    ogs_sbi_request_t *request;

    CHECK(!rejected(request_new("POST", SESSIONS, JSON, BODY, "2")));
    CHECK(!rejected(request_new("POST", SESSIONS, JSON "; charset=UTF-8", BODY, NULL)));
    CHECK(!rejected(request_new("PATCH", SESSIONS "/ref-1", "application/json-patch+json", "[]", "2")));
    CHECK(!rejected(request_new("DELETE", SESSIONS "/ref-1", NULL, NULL, NULL)));
    /* the ContextUpdate has opaque N2 information in a multipart message: TS 29.532 V19.3.0 clause 6.2.2.4 */
    CHECK(!rejected(request_new("POST", SESSIONS "/contexts/update", "multipart/related; boundary=x; type=\"application/json\"",
            BODY, NULL)));
    CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    /* DELETE of the TMGI API has the query parameter tmgi-list */
    request = request_new("DELETE", TMGI, NULL, NULL, NULL);
    ogs_sbi_header_set(request->http.params, "tmgi-list", "[]");
    CHECK(!rejected(request));
    /* a request of another API is not for this check */
    CHECK(!rejected(request_new("PUT", "/nsmf-pdusession/v1/sm-contexts", "text/plain", "x", "99")));
    CHECK(!rejected(request_new("POST", "/nsmf-pdusession/v2/sm-contexts", JSON, BODY, NULL)));
}

/* Case c589b1b78d9e: INVALID_API.
 * TS 29.500 V19.7.1 table 5.2.7.2-1: "The HTTP request contains an unsupported API name or API version in the URI." */
static void test_c589b1b78d9e_unsupported_api_version(void)
{
    CHECK(rejected(request_new("POST", SESSIONS_V2, JSON, BODY, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("INVALID_API", answer.cause);
    CHECK(rejected(request_new("DELETE", TMGI_V3, NULL, NULL, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("INVALID_API", answer.cause);
}

/* Case c589b1b78d9e: 411.
 * TS 29.500 V19.7.1 table 5.2.7.2-1: "The request is rejected due to incorrect value of a Content-length header field." */
static void test_c589b1b78d9e_incorrect_content_length(void)
{
    CHECK(rejected(request_new("POST", SESSIONS, JSON, BODY, "7")));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_LENGTH_REQUIRED);
    CHECK_STR(CAUSE_INCORRECT_LENGTH, answer.cause);
    CHECK(rejected(request_new("PATCH", SESSIONS "/ref-1", MEDIA_JSON_PATCH, "[]", "abc")));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_LENGTH_REQUIRED);
    CHECK(rejected(request_new("POST", TMGI, JSON, BODY, "-1")));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_LENGTH_REQUIRED);
}

/* Case c589b1b78d9e: 415.
 * TS 29.500 V19.7.1 clause 5.2.7.2: “If the received HTTP request contains unsupported content format, the NF shall reject the HTTP request with the HTTP status code "415 Unsupported Media Type".”
 * The answer to a PATCH names the JSON Patch in its Accept-Patch header field, as the API defines the JSON Patch only. */
static void test_c589b1b78d9e_unsupported_media_type(void)
{
    CHECK(rejected(request_new("POST", SESSIONS, "text/plain", BODY, "2")));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE);
    CHECK(answer.accept_patch == NULL);
    CHECK(rejected(request_new("POST", SESSIONS, NULL, BODY, "2")));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE);
    CHECK(rejected(request_new("POST", TMGI, MEDIA_MULTIPART, BODY, "2")));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE);
    CHECK(rejected(request_new("PATCH", SESSIONS "/ref-1", MEDIA_MULTIPART, BODY, "2")));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE);
    CHECK(rejected(request_new("PATCH", SESSIONS "/ref-1", MEDIA_MERGE_PATCH, BODY, "2")));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE);
    CHECK_STR(MEDIA_JSON_PATCH, answer.accept_patch);
    CHECK(rejected(request_new("PATCH", SESSIONS "/ref-1", JSON, "[]", "2")));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE);
    CHECK_STR(MEDIA_JSON_PATCH, answer.accept_patch);
}

/* Case c589b1b78d9e: 501 and 406.
 * TS 29.500 V19.7.1 clause 5.2.7.2: “A request using an HTTP method which is not supported by any resource of a given 5GC SBI API shall be rejected with the HTTP status code "501 Not Implemented".”
 * A GET that asks for a representation the MB-SMF cannot give is 406 (table 5.2.7.1-1 has the code for GET only). */
static void test_c589b1b78d9e_method_not_implemented_and_not_acceptable(void)
{
    ogs_sbi_request_t *request;

    CHECK(rejected(request_new("GET", SESSIONS "/ref-1", NULL, NULL, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED);
    CHECK(rejected(request_new("PUT", TMGI, JSON, BODY, "2")));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED);
    CHECK(rejected(request_new("OPTIONS", TMGI, NULL, NULL, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED);

    request = request_new("GET", SESSIONS "/ref-1", NULL, NULL, NULL);
    ogs_sbi_header_set(request->http.headers, "accept", "text/html");
    CHECK(rejected(request));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_ACCEPTABLE);
    request = request_new("GET", SESSIONS "/ref-1", NULL, NULL, NULL);
    ogs_sbi_header_set(request->http.headers, "accept", "text/html, application/problem+json;q=0.5");
    CHECK(rejected(request));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED);
    request = request_new("GET", SESSIONS "/ref-1", NULL, NULL, NULL);
    ogs_sbi_header_set(request->http.headers, "accept", "*/*");
    CHECK(rejected(request));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED);
}

/* Case c589b1b78d9e: 405 with the Allow header field.
 * TS 29.500 V19.7.1 clause 5.2.7.2: “the NF shall reject the request with the HTTP status code "405 Method Not Allowed" and shall include in the response an Allow header field containing the supported method(s) for that resource.” */
static void test_c589b1b78d9e_method_not_allowed_has_allow(void)
{
    ogs_sbi_message_t message;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)"PATCH";
    answer_clear();
    smf_mbs_http_method_not_allowed((ogs_sbi_stream_t *)&fake_stream, &message, "POST");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED);
    CHECK_STR("POST", answer.allow);
    answer_clear();
}

/* Case c589b1b78d9e: INVALID_QUERY_PARAM.
 * TS 29.500 V19.7.1 clause 5.2.9: "reject the request with a 400 Bad Request including a ProblemDetails IE with:" the cause INVALID_QUERY_PARAM and the invalidParams that name the query parameter, for a non-safe method. */
static void test_c589b1b78d9e_unsupported_query_parameter(void)
{
    ogs_sbi_request_t *request;

    request = request_new("POST", SESSIONS, JSON, BODY, "2");
    ogs_sbi_header_set(request->http.params, "foo", "1");
    CHECK(rejected(request));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("INVALID_QUERY_PARAM", answer.cause);
    CHECK_STR("query: foo", answer.param);

    /* tmgi-list is the parameter of the Deallocate only */
    request = request_new("POST", TMGI, JSON, BODY, "2");
    ogs_sbi_header_set(request->http.params, "tmgi-list", "[]");
    CHECK(rejected(request));
    CHECK_STR("INVALID_QUERY_PARAM", answer.cause);
    request = request_new("DELETE", TMGI, NULL, NULL, NULL);
    ogs_sbi_header_set(request->http.params, "tmgi-list", "[]");
    ogs_sbi_header_set(request->http.params, "other", "x");
    CHECK(rejected(request));
    CHECK_STR("query: other", answer.param);
}

/* Case c589b1b78d9e: 429, when smf.mbsRateLimit is set.
 * TS 29.500 V19.7.1 table 5.2.7.2-1: "The request is rejected due to excessive traffic which, if continued over time, may lead to (or may increase) an overload situation of the NF service instance." */
static void test_c589b1b78d9e_too_many_requests(void)
{
    int i;

    /* without the limit nothing is refused for the number of requests */
    for (i = 0; i < 20; i++)
        CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));

    CHECK(smf_mbs_http_configure_rate_limit(3, 10));
    for (i = 0; i < 3; i++)
        CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK(rejected(request_new("POST", SESSIONS, JSON, BODY, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS);
    CHECK_STR("NF_SERVICE_CONGESTION_RISK", answer.cause);
    CHECK(answer.retry_after != NULL);

    /* the window ends: the next request is served */
    answer_clear();
    {
        ogs_sbi_request_t *request = request_new("POST", TMGI, JSON, BODY, NULL);

        CHECK(!smf_mbs_http_reject_at((ogs_sbi_stream_t *)&fake_stream, request, 1011));
        ogs_sbi_request_free(request);
    }

    CHECK(!smf_mbs_http_configure_rate_limit(0, 1));
    CHECK(!smf_mbs_http_configure_rate_limit(5, 0));
    smf_mbs_http_reset();
}

/* Case 49820d437860: 502, when an inbound server answers with a 5xx or a 429.
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “The request is rejected due to the receipt of an 5xx error from an inbound server that the NF Service Producer accessed while attempting to fulfil the request (see clause 6.4.2.1).”
 * TS 29.500 V19.7.1 clause 6.4.2.1: “the former NF Service Producer shall reject the service request from the NF Service Consumer with a 502 Bad Gateway HTTP error response including the "problemDetails" with the "cause" attribute set to "INBOUND_SERVER_ERROR".” */
static void test_49820d437860_an_inbound_server_error_is_a_502(void)
{
    static const int inbound_errors[] = { 429, 500, 501, 502, 503, 504, 599 };
    static const int no_inbound_errors[] = { 200, 201, 204, 307, 308, 400, 403, 404, 409, 428, 430 };
    size_t i;

    for (i = 0; i < sizeof(inbound_errors) / sizeof(inbound_errors[0]); i++) {
        int status = 0;
        const char *cause = NULL, *title = NULL;

        CHECK(smf_mbs_http_inbound_server_error(inbound_errors[i], &status, &cause, &title));
        CHECK(status == SMF_MBS_HTTP_STATUS_BAD_GATEWAY);
        CHECK_STR(CAUSE_INBOUND_SERVER_ERROR, cause);
        CHECK_STR(TITLE_BAD_GATEWAY, title);
    }
    for (i = 0; i < sizeof(no_inbound_errors) / sizeof(no_inbound_errors[0]); i++) {
        int status = 0;
        const char *cause = NULL, *title = NULL;

        CHECK(!smf_mbs_http_inbound_server_error(no_inbound_errors[i], &status, &cause, &title));
        CHECK(status == 0 && cause == NULL && title == NULL);
    }
}

/* A request with a body of \p length octets (no Content-Length header field) */
static ogs_sbi_request_t *request_with_body_of(const char *method, const char *uri, const char *content_type, size_t length)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup(uri);
    ogs_sbi_header_set(request->http.headers, "content-type", content_type);
    request->http.content = ogs_malloc(length + 1);
    memset(request->http.content, 'a', length);
    request->http.content[length] = '\0';
    request->http.content_length = length;
    return request;
}

/* A multipart/related body whose JSON part has \p json_length octets, and one binary part of \p binary_length octets */
static ogs_sbi_request_t *multipart_request_with(size_t json_length, size_t binary_length)
{
    static const char json_head[] = "--" MULTIPART_BOUNDARY "\r\nContent-Type: application/json\r\n\r\n";
    static const char binary_head[] = "\r\n--" MULTIPART_BOUNDARY "\r\nContent-Type: application/vnd.3gpp.ngap\r\n"
            "Content-Id: n2\r\n\r\n";
    static const char tail[] = "\r\n--" MULTIPART_BOUNDARY "--\r\n";
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    size_t length = strlen(json_head) + json_length + strlen(binary_head) + binary_length + strlen(tail);
    char *p;

    request->h.method = ogs_strdup("POST");
    request->h.uri = ogs_strdup(SESSIONS "/contexts/update");
    ogs_sbi_header_set(request->http.headers, "content-type", "multipart/related; boundary=" MULTIPART_BOUNDARY);
    request->http.content = ogs_malloc(length + 1);
    p = request->http.content;
    memcpy(p, json_head, strlen(json_head));
    p += strlen(json_head);
    memset(p, 'a', json_length);
    p += json_length;
    memcpy(p, binary_head, strlen(binary_head));
    p += strlen(binary_head);
    memset(p, 'b', binary_length);
    p += binary_length;
    memcpy(p, tail, strlen(tail));
    p += strlen(tail);
    *p = '\0';
    request->http.content_length = length;
    return request;
}

/* Case 49820d437860: 413, for a JSON body of more than 16 million octets.
 * TS 29.500 V19.7.1 clause 5.2.7.2: “If the received HTTP request contains content larger than the NF is able to process, the NF shall reject the HTTP request with the HTTP status code "413 Content Too Large".”
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “The request is rejected because the JSON payload size exceeds the allowed maximum size (see clause 6.2 of TS 29.501 [5]).”
 * TS 29.501 V19.5.0 clause 6.2: “The maximum size of the JSON body of any HTTP request/response shall not exceed 16 million octets before compression is applied, if any.” */
static void test_49820d437860_a_json_body_of_more_than_16_million_octets_is_a_413(void)
{
    /* the largest body is in order */
    CHECK(!rejected(request_with_body_of("POST", SESSIONS, JSON, MAX_JSON_SIZE)));
    CHECK(!rejected(request_with_body_of("PATCH", SESSIONS "/ref-1", MEDIA_JSON_PATCH, MAX_JSON_SIZE)));

    /* one octet more is not, for the three methods that have a body and for both APIs */
    CHECK(rejected(request_with_body_of("POST", SESSIONS, JSON, MAX_JSON_SIZE + 1)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_PAYLOAD_TOO_LARGE);
    CHECK_STR(CAUSE_MAX_JSON_SIZE_EXCEEDED, answer.cause);
    CHECK(rejected(request_with_body_of("POST", TMGI, JSON, MAX_JSON_SIZE + 1)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_PAYLOAD_TOO_LARGE);
    CHECK(rejected(request_with_body_of("PATCH", SESSIONS "/ref-1", MEDIA_JSON_PATCH, MAX_JSON_SIZE + 1)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_PAYLOAD_TOO_LARGE);
    CHECK_STR(CAUSE_MAX_JSON_SIZE_EXCEEDED, answer.cause);

    /* a body of another content format is still a 415 */
    CHECK(rejected(request_with_body_of("POST", SESSIONS, "text/plain", MAX_JSON_SIZE + 1)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE);

    /* the ContextUpdate: the limit is the one of its JSON part, the binary part of the N2 information is not JSON */
    CHECK(!rejected(multipart_request_with(100, MAX_JSON_SIZE)));
    CHECK(!rejected(multipart_request_with(MAX_JSON_SIZE, 100)));
    CHECK(rejected(multipart_request_with(MAX_JSON_SIZE + 1, 100)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_PAYLOAD_TOO_LARGE);
    CHECK_STR(CAUSE_MAX_JSON_SIZE_EXCEEDED, answer.cause);
}

/* Case 49820d437860: 503, when smf.mbsOverload is set and more requests arrive than it allows.
 * TS 29.500 V19.7.1 clause 6.4.2.2: “This status code should be sent when the NF Service Producer undergoes an overload situation, and it needs to reject HTTP requests.”
 * TS 29.500 V19.7.1 clause 6.4.2.2: “Also, the HTTP header field "Retry-After" may be added in the response to convey an estimated time (in number of seconds) for the recovery of the service.”
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “The NF service instance experiences congestion and performs overload control, which does not allow the request to be processed.” */
static void test_49820d437860_overload_is_a_503(void)
{
    ogs_sbi_request_t *request;
    int i;

    /* without the setting nothing is refused for the number of requests */
    for (i = 0; i < 20; i++)
        CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));

    CHECK(smf_mbs_http_configure_overload(5, 10));
    for (i = 0; i < 5; i++)
        CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    /* the requests over the limit are refused, whichever the API and the method, and still count */
    CHECK(rejected(request_new("POST", SESSIONS, JSON, BODY, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE);
    CHECK_STR(CAUSE_NF_SERVICE_CONGESTION, answer.cause);
    CHECK(answer.retry_after != NULL);
    CHECK(rejected(request_new("DELETE", TMGI, NULL, NULL, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE);

    /* a request of no Nmbsmf API is not counted and not refused */
    CHECK(!rejected(request_new("POST", "/nsmf-pdusession/v1/sm-contexts", JSON, BODY, NULL)));

    /* the window ends: the next request is served */
    answer_clear();
    request = request_new("POST", TMGI, JSON, BODY, NULL);
    CHECK(!smf_mbs_http_reject_at((ogs_sbi_stream_t *)&fake_stream, request, 1011));
    ogs_sbi_request_free(request);

    /* with smf.mbsRateLimit too: the 429 comes first, the 503 above it */
    smf_mbs_http_reset();
    CHECK(smf_mbs_http_configure_rate_limit(3, 10));
    CHECK(smf_mbs_http_configure_overload(5, 10));
    for (i = 0; i < 3; i++)
        CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    for (i = 0; i < 2; i++) {
        CHECK(rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS);
    }
    CHECK(rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE);
    CHECK_STR(CAUSE_NF_SERVICE_CONGESTION, answer.cause);

    CHECK(!smf_mbs_http_configure_overload(0, 1));
    CHECK(!smf_mbs_http_configure_overload(5, 0));
    smf_mbs_http_reset();
}

#define CAUSE_NF_FAILOVER "NF_FAILOVER"
#define CAUSE_NF_SERVICE_FAILOVER "NF_SERVICE_FAILOVER"

/* Case c589b1b78d9e: 500 NF_FAILOVER and NF_SERVICE_FAILOVER, when smf.mbsUnavailable puts the MB-SMF or one of its services out of service.
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “The request is rejected due to the unavailability of the NF, and the requester may trigger an immediate re-selection of an alternative NF based on this information.”
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “The request is rejected due to the unavailability of the NF service, and the requester may trigger an immediate re-selection of an alternative NF service based on this information.”
 * No clause says when an NF that still answers is unavailable: the operator says it, with smf.mbsUnavailable (nothing when absent). */
static void test_c589b1b78d9e_an_nf_or_a_service_that_is_out_of_service_answers_a_500_with_its_failover_cause(void)
{
    /* without the setting nothing is refused for the availability */
    CHECK(!rejected(request_new("POST", SESSIONS, JSON, BODY, NULL)));
    CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));

    /* the NF is out of service: every request of the two APIs, whatever the method, the version and the state of the body */
    CHECK(smf_mbs_http_configure_unavailable("nf"));
    CHECK(rejected(request_new("POST", SESSIONS, JSON, BODY, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK_STR(CAUSE_NF_FAILOVER, answer.cause);
    CHECK(rejected(request_new("DELETE", TMGI, NULL, NULL, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK_STR(CAUSE_NF_FAILOVER, answer.cause);
    CHECK(rejected(request_new("PATCH", SESSIONS "/ref-1", "text/plain", "x", "99")));
    CHECK_STR(CAUSE_NF_FAILOVER, answer.cause);
    CHECK(rejected(request_new("POST", SESSIONS_V2, JSON, BODY, NULL)));
    CHECK_STR(CAUSE_NF_FAILOVER, answer.cause);
    /* a request of no API of the MB-SMF is not for this check */
    CHECK(!rejected(request_new("POST", SM_CONTEXTS, JSON, BODY, NULL)));

    /* one service is out of service: its requests are answered with NF_SERVICE_FAILOVER and those of the other are served */
    CHECK(smf_mbs_http_configure_unavailable(SVC_TMGI));
    CHECK(rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK_STR(CAUSE_NF_SERVICE_FAILOVER, answer.cause);
    CHECK(!rejected(request_new("POST", SESSIONS, JSON, BODY, NULL)));
    CHECK(smf_mbs_http_configure_unavailable(SVC_SESSION));
    CHECK(rejected(request_new("POST", SESSIONS, JSON, BODY, NULL)));
    CHECK_STR(CAUSE_NF_SERVICE_FAILOVER, answer.cause);
    CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));

    /* both services, separated by a comma or by blanks, and the NF: the NF is the cause that comes first */
    CHECK(smf_mbs_http_configure_unavailable(SVC_SESSION "," SVC_TMGI));
    CHECK(rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK_STR(CAUSE_NF_SERVICE_FAILOVER, answer.cause);
    CHECK(rejected(request_new("POST", SESSIONS, JSON, BODY, NULL)));
    CHECK_STR(CAUSE_NF_SERVICE_FAILOVER, answer.cause);
    CHECK(smf_mbs_http_configure_unavailable("  " SVC_TMGI " nf "));
    CHECK(rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK_STR(CAUSE_NF_FAILOVER, answer.cause);

    /* the answer comes before the other checks of a request: the rate limit and the overload do not count what it refuses */
    smf_mbs_http_reset();
    CHECK(smf_mbs_http_configure_overload(1, 10));
    CHECK(smf_mbs_http_configure_unavailable("nf"));
    CHECK(rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK(rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK_STR(CAUSE_NF_FAILOVER, answer.cause);
    CHECK(smf_mbs_http_configure_unavailable(""));
    CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));

    /* a name that is neither nf nor a service of the MB-SMF is refused and leaves what was set */
    smf_mbs_http_reset();
    CHECK(smf_mbs_http_configure_unavailable(SVC_TMGI));
    CHECK(!smf_mbs_http_configure_unavailable("nmbsf-mbs-us"));
    CHECK(!smf_mbs_http_configure_unavailable(SVC_SESSION " bogus"));
    CHECK(!smf_mbs_http_configure_unavailable(NULL));
    CHECK(rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK_STR(CAUSE_NF_SERVICE_FAILOVER, answer.cause);
    CHECK(!rejected(request_new("POST", SESSIONS, JSON, BODY, NULL)));

    /* the reset of the tests drops it */
    smf_mbs_http_reset();
    CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
}

/* Case c589b1b78d9e: the 404 of a resource that does not exist, and of a subscription that is not found.
 * TS 29.500 V19.7.1 clause 5.2.7.2: “If the specified target resource does not exist, the NF shall reject the HTTP method with the HTTP status code "404 Not Found".”
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “neither matches the format of an expected known variable part nor matches the name of an expected fixed part, and therefore is not found in the NF.”
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “The request for modification or deletion of a subscription, or the notification request, is rejected because the subscription is not found in the NF.” */
static void test_c589b1b78d9e_a_resource_that_does_not_exist_is_a_404(void)
{
    ogs_sbi_message_t message;

    memset(&message, 0, sizeof(message));
    message.h.resource.component[0] = (char *)"nosuchresource";

    answer_clear();
    smf_mbs_http_resource_not_found((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR(CAUSE_RESOURCE_URI_STRUCTURE_NOT_FOUND, answer.cause);

    /* a segment after the ones of a resource is a part that no resource has */
    {
        static const struct {
            const char *service, *c0, *c1, *c2, *c3;
            bool extra;
        } paths[] = {
            { SVC_TMGI, "tmgi", NULL, NULL, NULL, false },
            { SVC_TMGI, "tmgi", "x", NULL, NULL, true },
            { SVC_SESSION, "mbs-sessions", NULL, NULL, NULL, false },
            { SVC_SESSION, "mbs-sessions", "ref-1", NULL, NULL, false },
            { SVC_SESSION, "mbs-sessions", "ref-1", "x", NULL, true },
            { SVC_SESSION, "mbs-sessions", "subscriptions", NULL, NULL, false },
            { SVC_SESSION, "mbs-sessions", "subscriptions", "id-1", NULL, false },
            { SVC_SESSION, "mbs-sessions", "subscriptions", "id-1", "x", true },
            { SVC_SESSION, "mbs-sessions", "contexts", "update", NULL, false },
            { SVC_SESSION, "mbs-sessions", "contexts", "subscriptions", "id-1", false },
            { SVC_TMGI, "nosuchresource", NULL, NULL, NULL, false },
            { "nsmf-pdusession", "sm-contexts", "ref", "x", "y", false },
        };
        size_t i;

        for (i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
            ogs_sbi_message_t probe;

            memset(&probe, 0, sizeof(probe));
            probe.h.service.name = (char *)paths[i].service;
            probe.h.resource.component[0] = (char *)paths[i].c0;
            probe.h.resource.component[1] = (char *)paths[i].c1;
            probe.h.resource.component[2] = (char *)paths[i].c2;
            probe.h.resource.component[3] = (char *)paths[i].c3;
            CHECK(smf_mbs_http_resource_uri_has_extra_segment(&probe) == paths[i].extra);
        }
    }

    answer_clear();
    smf_mbs_http_subscription_not_found((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR(CAUSE_SUBSCRIPTION_NOT_FOUND, answer.cause);
    answer_clear();
}

#define TITLE_MANDATORY_IE_MISSING "Mandatory IE missing"
#define TITLE_BAD_REQUEST "Bad Request"
#define DETAIL_NO_TMGI_NUMBER "no tmgiNumber"
#define DETAIL_NO_TMGI_LIST "no tmgi-list"
#define CAUSE_MANDATORY_IE_MISSING "MANDATORY_IE_MISSING"
#define CAUSE_MANDATORY_QUERY_PARAM_MISSING "MANDATORY_QUERY_PARAM_MISSING"
#define PARAM_TMGI_NUMBER "/tmgiNumber"
#define PARAM_QUERY_TMGI_LIST "query: tmgi-list"

/* Case c589b1b78d9e: the IE or the query parameter of an error is in invalidParams.
 * TS 29.571 V19.8.0 table 5.2.4.6-1: “If the invalid parameter is an attribute in a JSON body, this IE shall contain the attribute's name and shall be encoded as a JSON Pointer.”
 * TS 29.571 V19.8.0 table 5.2.4.6-1: “If the invalid parameter is a query parameter, this IE shall be formatted as the concatenation of the string "query: " plus the name of such query parameter.” */
static void test_c589b1b78d9e_an_error_of_an_ie_names_it(void)
{
    answer_clear();
    CHECK(smf_mbs_http_send_ie_error((ogs_sbi_stream_t *)&fake_stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL,
                TITLE_MANDATORY_IE_MISSING, DETAIL_NO_TMGI_NUMBER, CAUSE_MANDATORY_IE_MISSING, PARAM_TMGI_NUMBER));
    CHECK(answer.answered && answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR(CAUSE_MANDATORY_IE_MISSING, answer.cause);
    CHECK_STR(PARAM_TMGI_NUMBER, answer.param);

    answer_clear();
    CHECK(smf_mbs_http_send_ie_error((ogs_sbi_stream_t *)&fake_stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL,
                TITLE_BAD_REQUEST, DETAIL_NO_TMGI_LIST, CAUSE_MANDATORY_QUERY_PARAM_MISSING, PARAM_QUERY_TMGI_LIST));
    CHECK_STR(CAUSE_MANDATORY_QUERY_PARAM_MISSING, answer.cause);
    CHECK_STR(PARAM_QUERY_TMGI_LIST, answer.param);
    answer_clear();
}

/* Case c589b1b78d9e: a name that occurs twice in an object of a JSON body.
 * TS 29.501 V19.5.0 clause 6.2: “The occurrence of the same name (or key) twice within such a structure shall be an error and the message shall be rejected.”
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “The HTTP request has an invalid format.” */
static void test_c589b1b78d9e_a_name_that_occurs_twice_is_an_invalid_format(void)
{
    /* the name twice in an object: at the top, nested, in an object of an array, in a JSON Patch */
    CHECK(rejected(request_new("POST", SESSIONS, JSON, BODY_REPEATED_NAME, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR(CAUSE_INVALID_MSG_FORMAT, answer.cause);
    CHECK(rejected(request_new("POST", SESSIONS, JSON, BODY_REPEATED_NAME_NESTED, NULL)));
    CHECK_STR(CAUSE_INVALID_MSG_FORMAT, answer.cause);
    CHECK(rejected(request_new("POST", TMGI, JSON, BODY_REPEATED_NAME_IN_ARRAY, NULL)));
    CHECK_STR(CAUSE_INVALID_MSG_FORMAT, answer.cause);
    CHECK(rejected(request_new("PATCH", SESSIONS "/ref-1", MEDIA_JSON_PATCH, BODY_PATCH_REPEATED_NAME, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR(CAUSE_INVALID_MSG_FORMAT, answer.cause);

    /* the same name in different objects is in order, and so is what is not JSON (the parser answers that) */
    CHECK(!rejected(request_new("POST", SESSIONS, JSON, BODY_SAME_NAME_IN_OBJECTS, NULL)));
    CHECK(!rejected(request_new("PATCH", SESSIONS "/ref-1", MEDIA_JSON_PATCH, BODY_PATCH_OK, NULL)));
    CHECK(!rejected(request_new("POST", SESSIONS, JSON, NOT_JSON, NULL)));
}

/* Case c589b1b78d9e: the 400 of a body that cannot be parsed.
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “The HTTP request has an invalid format.” */
static void test_c589b1b78d9e_a_body_that_cannot_be_parsed_has_an_invalid_format(void)
{
    ogs_sbi_request_t *request;

    request = request_new("POST", SESSIONS, JSON, NOT_JSON, NULL);
    answer_clear();
    CHECK(smf_mbs_http_answer_unparsable((ogs_sbi_stream_t *)&fake_stream, request));
    CHECK(answer.answered && answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR(CAUSE_INVALID_MSG_FORMAT, answer.cause);
    ogs_sbi_request_free(request);

    request = request_new("POST", TMGI, JSON, NOT_JSON, NULL);
    answer_clear();
    CHECK(smf_mbs_http_answer_unparsable((ogs_sbi_stream_t *)&fake_stream, request));
    CHECK_STR(CAUSE_INVALID_MSG_FORMAT, answer.cause);
    ogs_sbi_request_free(request);

    /* a request of an API that is not Nmbsmf is left to the caller */
    request = request_new("POST", SM_CONTEXTS, JSON, NOT_JSON, NULL);
    answer_clear();
    CHECK(!smf_mbs_http_answer_unparsable((ogs_sbi_stream_t *)&fake_stream, request));
    CHECK(!answer.answered);
    ogs_sbi_request_free(request);
}

/* A request of the client of the time \p sent_sec (seconds, as the clock of the test is) that waits \p max_ms milliseconds for the answer */
static ogs_sbi_request_t *timed_request_to(const char *uri, int64_t sent_sec, int sent_ms, const char *max_ms)
{
    ogs_sbi_request_t *request = request_new("POST", uri, JSON, BODY, NULL);
    char stamp[OGS_SBI_RFC7231_DATE_LEN + 1];

    CHECK(ogs_sbi_rfc7231_string(stamp, ogs_time_from_sec(sent_sec) + ogs_time_from_msec(sent_ms)) == OGS_OK);
    ogs_sbi_header_set(request->http.headers, "3gpp-Sbi-Sender-Timestamp", stamp);
    if (max_ms)
        ogs_sbi_header_set(request->http.headers, "3gpp-Sbi-Max-Rsp-Time", max_ms);
    return request;
}

static ogs_sbi_request_t *timed_request(int64_t sent_sec, int sent_ms, const char *max_ms)
{
    return timed_request_to(TMGI, sent_sec, sent_ms, max_ms);
}

#define CAUSE_TIMED_OUT_REQUEST "TIMED_OUT_REQUEST"
#define CAUSE_NF_CONGESTION "NF_CONGESTION"
#define CAUSE_NF_CONGESTION_RISK "NF_CONGESTION_RISK"
#define CAUSE_NF_SERVICE_CONGESTION_RISK "NF_SERVICE_CONGESTION_RISK"

/* Case c589b1b78d9e: 504 TIMED_OUT_REQUEST, for a request whose client does not wait for the answer any more.
 * TS 29.500 V19.7.1 clause 6.11.2.2: “Upon receipt of a request which contains the 3gpp-Sbi-Sender-Timestamp and the 3gpp-Sbi-Max-Rsp-Time headers, the HTTP server should check that the request has not already timed out at the originating HTTP client.”
 * TS 29.500 V19.7.1 clause 6.11.2.2: “Based on local configuration, the HTTP server may reject a request that is known to have timed out with the HTTP status code "504 Gateway Timeout" and the protocol error "TIMED_OUT_REQUEST"; it may alternatively drop the request.”
 * The test clock is 1000 s. */
static void test_c589b1b78d9e_a_request_that_has_timed_out_at_its_client_is_a_504_timed_out_request(void)
{
    /* sent at 990 s, waited for 5000 ms: the client gave up at 995 s */
    CHECK(rejected(timed_request(990, 0, "5000")));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT);
    CHECK_STR(CAUSE_TIMED_OUT_REQUEST, answer.cause);

    /* sent at 998 s, waited for 5000 ms: the client waits until 1003 s */
    CHECK(!rejected(timed_request(998, 250, "5000")));
    /* a request that has neither header, or only one, or unreadable ones, is served */
    CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK(!rejected(timed_request(990, 0, NULL)));
    CHECK(!rejected(timed_request(990, 0, "five")));
    {
        ogs_sbi_request_t *request = request_new("POST", TMGI, JSON, BODY, NULL);

        ogs_sbi_header_set(request->http.headers, "3gpp-Sbi-Sender-Timestamp", "yesterday");
        ogs_sbi_header_set(request->http.headers, "3gpp-Sbi-Max-Rsp-Time", "1");
        CHECK(!rejected(request));
    }

    /* it is checked before the limits, which it does not count against */
    CHECK(smf_mbs_http_configure_rate_limit(1, 10));
    CHECK(rejected(timed_request(990, 0, "5000")));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT);
    CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    smf_mbs_http_reset();

    /* a request of no Nmbsmf API is not this MB-SMF's to reject */
    CHECK(!rejected(timed_request_to("/nsmf-pdusession/v1/sm-contexts", 990, 0, "5000")));
}

/* Case c589b1b78d9e: the congestion that the 429 and the 503 stand for is that of the NF instance when the operator says so.
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “The request is rejected due to excessive traffic which, if continued over time, may lead to (or may increase) an overload situation of the NF instance.”
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “The NF instance experiences congestion and performs overload control, which does not allow the request to be processed.”
 * No clause says which congestion an MB-SMF has: the operator says it, with smf.mbsCongestionScope (the service instance by default). */
static void test_c589b1b78d9e_the_congestion_of_the_nf_instance_has_its_own_causes(void)
{
    CHECK(!smf_mbs_http_configure_congestion_scope("both"));
    CHECK(!smf_mbs_http_configure_congestion_scope(NULL));

    CHECK(smf_mbs_http_configure_rate_limit(1, 10));
    CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK(rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS);
    CHECK_STR(CAUSE_NF_SERVICE_CONGESTION_RISK, answer.cause);
    smf_mbs_http_reset();

    CHECK(smf_mbs_http_configure_congestion_scope("nf"));
    CHECK(smf_mbs_http_configure_rate_limit(1, 10));
    CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK(rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS);
    CHECK_STR(CAUSE_NF_CONGESTION_RISK, answer.cause);
    CHECK(answer.retry_after != NULL);
    smf_mbs_http_reset();

    CHECK(smf_mbs_http_configure_congestion_scope("nf"));
    CHECK(smf_mbs_http_configure_overload(1, 10));
    CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK(rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE);
    CHECK_STR(CAUSE_NF_CONGESTION, answer.cause);
    CHECK(answer.retry_after != NULL);
    /* the reset takes the scope back to the service instance */
    smf_mbs_http_reset();
    CHECK(smf_mbs_http_configure_overload(1, 10));
    CHECK(!rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK(rejected(request_new("POST", TMGI, JSON, BODY, NULL)));
    CHECK_STR(CAUSE_NF_SERVICE_CONGESTION, answer.cause);
    smf_mbs_http_reset();
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_c589b1b78d9e_requests_that_are_in_order_pass();
    test_c589b1b78d9e_unsupported_api_version();
    test_c589b1b78d9e_incorrect_content_length();
    test_c589b1b78d9e_unsupported_media_type();
    test_c589b1b78d9e_method_not_implemented_and_not_acceptable();
    test_c589b1b78d9e_method_not_allowed_has_allow();
    test_c589b1b78d9e_unsupported_query_parameter();
    test_c589b1b78d9e_too_many_requests();
    test_49820d437860_an_inbound_server_error_is_a_502();
    test_49820d437860_a_json_body_of_more_than_16_million_octets_is_a_413();
    test_49820d437860_overload_is_a_503();
    test_c589b1b78d9e_an_nf_or_a_service_that_is_out_of_service_answers_a_500_with_its_failover_cause();
    test_c589b1b78d9e_a_resource_that_does_not_exist_is_a_404();
    test_c589b1b78d9e_a_name_that_occurs_twice_is_an_invalid_format();
    test_c589b1b78d9e_a_body_that_cannot_be_parsed_has_an_invalid_format();
    test_c589b1b78d9e_an_error_of_an_ie_names_it();
    test_c589b1b78d9e_a_request_that_has_timed_out_at_its_client_is_a_504_timed_out_request();
    test_c589b1b78d9e_the_congestion_of_the_nf_instance_has_its_own_causes();

    answer_clear();
    printf("smf-mbs-http: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
