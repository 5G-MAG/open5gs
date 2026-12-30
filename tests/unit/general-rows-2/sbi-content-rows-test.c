/*
 * Unit test of the media types of the bodies of the SBI messages that the library of the core network functions builds and parses
 * (lib/sbi/message.c, lib/sbi/server.c), which the PCF, the NEF, the MB-SMF and the AMF use for the bodies of the MBS APIs
 * (Npcf_MBSPolicyControl, Nmbsmf_TMGI): the entry points are ogs_sbi_parse_request(), ogs_sbi_build_request(),
 * ogs_sbi_parse_response(), ogs_sbi_build_response() and ogs_sbi_server_send_error(). A body of an MBS API goes in as a request or
 * a response of the peer and comes out of the library with the media type that the specification gives it.
 * Self-contained (its own main): it runs on its own with `meson test sbi-content-rows`.
 *
 * Rows of board 84 (cards 796 and 812): the id of each is in the name of its test.
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"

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
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
} while (0)

#define CHECK_JSON(expected, actual) do { \
    const char *a_ = (actual); \
    cJSON *e_ = cJSON_Parse(expected), *x_ = a_ ? cJSON_Parse(a_) : NULL; \
    checks++; \
    if (!e_ || !x_ || !cJSON_Compare(e_, x_, 1)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected %s got %s\n", __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
    cJSON_Delete(e_); \
    cJSON_Delete(x_); \
} while (0)

#define TMGI_URI "http://mbsmf.test/nmbsmf-tmgi/v1/tmgi"
#define ALLOCATE "{\"tmgiNumber\":1}"
#define ALLOCATED "{\"tmgiList\":[{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}]," \
    "\"expirationTime\":\"2030-01-01T00:00:00Z\"}"

/* The request of a peer as the server receives it: the method, the URI, the body and its media type */
static ogs_sbi_request_t *request_of(const char *method, const char *uri, const char *content_type, const char *body)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup(uri);
    if (content_type)
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, content_type);
    if (body) {
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
    }

    return request;
}

/* The response of a peer as the client receives it */
static ogs_sbi_response_t *response_of(int status, const char *method, const char *uri, const char *content_type, const char *body)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    ogs_assert(response);
    response->status = status;
    response->h.method = ogs_strdup(method);
    response->h.uri = ogs_strdup(uri);
    if (content_type)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, content_type);
    if (body) {
        response->http.content = ogs_strdup(body);
        response->http.content_length = strlen(body);
    }

    return response;
}

static const char *content_type_of(ogs_sbi_http_message_t *http)
{
    return ogs_sbi_header_get(http->headers, OGS_SBI_CONTENT_TYPE);
}

/*
 * TS 29.532 V19.3.0 clause 6.1.2.2.2: “JSON, IETF RFC 8259 [12], shall be used as content type of the HTTP bodies specified in the present specification as specified in clause 5.4 of 3GPP TS 29.500 [4]. The use of the JSON format shall be signalled by the content type "application/json".”
 * TS 29.537 V19.4.0 clause 6.1.2.2.2: “JSON, IETF RFC 8259 [12], shall be used as content type of the HTTP bodies specified in the present specification as specified in clause 5.4 of 3GPP TS 29.500 [4]. The use of the JSON format shall be signalled by the content type "application/json".”
 * The body of an MBS API that the library sends, in a request (the TMGI allocation of the Nmbsmf_TMGI API) and in a response (the
 * allocated TMGIs), is JSON and is signalled by the content type application/json; a request and a response of the peer with the
 * JSON body and that content type are parsed into the data type of the API, and what the library builds from it is the same JSON.
 */
static void test_9d2944453fd3_d7e6f6e77c53_7c0bdb115a27_deb71058a6cd_the_json_bodies_are_signalled_by_application_json(void)
{
    ogs_sbi_message_t parsed;
    ogs_sbi_request_t *received = request_of(OGS_SBI_HTTP_METHOD_POST, TMGI_URI, OGS_SBI_CONTENT_JSON_TYPE, ALLOCATE), *built = NULL;
    ogs_sbi_response_t *answer = response_of(200, OGS_SBI_HTTP_METHOD_POST, TMGI_URI, OGS_SBI_CONTENT_JSON_TYPE, ALLOCATED), *sent = NULL;

    /* the request of the consumer */
    CHECK(ogs_sbi_parse_request(&parsed, received) == OGS_OK);
    CHECK(parsed.TmgiAllocate != NULL);
    CHECK(parsed.TmgiAllocate && parsed.TmgiAllocate->tmgi_number == 1);
    parsed.http.content_type = NULL;    /* the NF builds the request of its own: no media type is given, the library sets it */
    built = ogs_sbi_build_request(&parsed);
    CHECK(built != NULL);
    if (built) {
        CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, content_type_of(&built->http));
        CHECK_STR("application" "/json", content_type_of(&built->http));
        CHECK_JSON(ALLOCATE, built->http.content);
        ogs_sbi_request_free(built);
    }
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(received);

    /* the response of the producer */
    CHECK(ogs_sbi_parse_response(&parsed, answer) == OGS_OK);
    CHECK(parsed.TmgiAllocated != NULL);
    parsed.http.content_type = NULL;    /* the NF answers by a message of its own: no media type is given, the library sets it */
    sent = ogs_sbi_build_response(&parsed, 200);
    CHECK(sent != NULL);
    if (sent) {
        CHECK_STR("application" "/json", content_type_of(&sent->http));
        CHECK_JSON(ALLOCATED, sent->http.content);
        ogs_sbi_response_free(sent);
    }
    ogs_sbi_message_free(&parsed);
    ogs_sbi_response_free(answer);

    /* a body that is not signalled as JSON is none of the API: it is not parsed into its data type */
    answer = response_of(200, OGS_SBI_HTTP_METHOD_POST, TMGI_URI, NULL, ALLOCATED);
    CHECK(ogs_sbi_parse_response(&parsed, answer) != OGS_OK);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_response_free(answer);
}

/*
 * TS 29.532 V19.3.0 clause 6.1.2.2.2: “"Problem Details" JSON object shall be used to indicate additional details of the error in a HTTP response body and shall be signalled by the content type "application/problem+json", as defined in IETF RFC 9457 [13].”
 * TS 29.537 V19.4.0 clause 6.1.2.2.2: “The "Problem Details" JSON object shall be used to indicate additional details of the error in a HTTP response body and shall be signalled by the content type "application/problem+json", as defined in IETF RFC 9457 [13].”
 * The error that the library answers has the ProblemDetails as its JSON body with the content type application/problem+json, and
 * not application/json; the peer that gets such a response reads the body as the ProblemDetails of the error, with the status, the
 * title and the cause that were sent.
 */
static struct {
    ogs_sbi_stream_common_t common;
} test_stream;
static ogs_sbi_server_t test_server;
static ogs_sbi_server_actions_t test_actions;
static int answer_status;
static char *answer_type, *answer_body;

static bool test_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *type = content_type_of(&response->http);

    answer_status = response->status;
    answer_type = type ? ogs_strdup(type) : NULL;
    answer_body = response->http.content ? ogs_strdup(response->http.content) : NULL;
    ogs_sbi_response_free(response);

    return true;
}

static void test_a2c349e13051_902fbbcb945b_13306f119f91_8443e003382a_b8609b30f369_the_problem_details_are_signalled_by_application_problem_json(void)
{
    ogs_sbi_message_t parsed;
    ogs_sbi_response_t *received = NULL;

    memset(&test_actions, 0, sizeof(test_actions));
    test_actions.send_response = test_send_response;
    memset(&test_server, 0, sizeof(test_server));
    test_server.actions = &test_actions;
    memset(&test_stream, 0, sizeof(test_stream));
    test_stream.common.server = &test_server;

    CHECK(ogs_sbi_server_send_error((ogs_sbi_stream_t *)&test_stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL,
            "Not found", "the TMGI", "UNKNOWN_TMGI"));
    CHECK(answer_status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("application" "/problem+json", answer_type);
    CHECK_JSON("{\"status\":404,\"title\":\"Not found\",\"detail\":\"the TMGI\",\"cause\":\"UNKNOWN_TMGI\"}", answer_body);

    received = response_of(OGS_SBI_HTTP_STATUS_NOT_FOUND, OGS_SBI_HTTP_METHOD_POST, TMGI_URI, answer_type, answer_body);
    CHECK(ogs_sbi_parse_response(&parsed, received) == OGS_OK);
    CHECK(parsed.ProblemDetails != NULL);
    if (parsed.ProblemDetails) {
        CHECK(parsed.ProblemDetails->is_status && parsed.ProblemDetails->status == 404);
        CHECK_STR("Not found", parsed.ProblemDetails->title);
        CHECK_STR("UNKNOWN_TMGI", parsed.ProblemDetails->cause);
    }
    ogs_sbi_message_free(&parsed);
    ogs_sbi_response_free(received);

    /* the same body with the content type of the data of the API is not read as the ProblemDetails */
    received = response_of(OGS_SBI_HTTP_STATUS_NOT_FOUND, OGS_SBI_HTTP_METHOD_POST, TMGI_URI, OGS_SBI_CONTENT_JSON_TYPE, answer_body);
    parsed.ProblemDetails = NULL;
    (void)ogs_sbi_parse_response(&parsed, received);
    CHECK(parsed.ProblemDetails == NULL);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_response_free(received);

    ogs_free(answer_type);
    ogs_free(answer_body);
    answer_type = answer_body = NULL;
}

int main(void)
{
    char dir[] = "/tmp/sbi-content-rows-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "sbi-content-rows", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/nf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);
    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);

    test_9d2944453fd3_d7e6f6e77c53_7c0bdb115a27_deb71058a6cd_the_json_bodies_are_signalled_by_application_json();
    test_a2c349e13051_902fbbcb945b_13306f119f91_8443e003382a_b8609b30f369_the_problem_details_are_signalled_by_application_problem_json();

    ogs_sbi_message_final();
    printf("sbi-content-rows: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
