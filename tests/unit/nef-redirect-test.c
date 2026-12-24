/*
 * Unit test of the redirection of the northbound APIs of the NEF (src/nef/nnef-redirect.c, relay.c): the NEF answers 307 or
 * 308 with the Location of the alternative NEF that nef.redirect names, for a resource it does not hold or for every request.
 * Self-contained (its own main): `meson test nef-redirect`.
 *
 * Cases of board 84: a9276082be9f (307) and 7050c958047d (308), card 864.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "relay.h"
#include "nnef-redirect.h"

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

#define REDIRECT_URI        "http://127.0.0.17:7777"
#define REDIRECT_NF_ID      "3f1b2c3e-0000-4000-8000-000000000017"
#define SESSION_URI         "/3gpp-mbs-session/v1/mbs-sessions/abc"

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
    "nef:\n"
    "  redirect:\n"
    "    uri: " REDIRECT_URI "/\n"
    "    nf_instance_id: " REDIRECT_NF_ID "\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.16\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.10:7777\n";

static int nef_setup(void)
{
    char dir[] = "/tmp/nef-redirect-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "nef-redirect", "-c", path, NULL };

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

/* What was sent on the stream: a response, or an error */
static struct {
    int status;
    char *location;
    char *target_nf_id;
    char *cause;
    int answers;
} sent;

static void sent_clear(void)
{
    if (sent.location) ogs_free(sent.location);
    if (sent.target_nf_id) ogs_free(sent.target_nf_id);
    if (sent.cause) ogs_free(sent.cause);
    memset(&sent, 0, sizeof(sent));
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *location = response->http.headers ?
        ogs_hash_get(response->http.headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING) : NULL;
    const char *target = response->http.headers ?
        ogs_hash_get(response->http.headers, OGS_SBI_CUSTOM_TARGET_NF_ID, OGS_HASH_KEY_STRING) : NULL;

    (void)stream;
    sent_clear();
    sent.answers = 1;
    sent.status = response->status;
    sent.location = location ? ogs_strdup(location) : NULL;
    sent.target_nf_id = target ? ogs_strdup(target) : NULL;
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
    sent.answers = 1;
    sent.status = status;
    sent.cause = cause ? ogs_strdup(cause) : NULL;
    return true;
}

static ogs_sbi_request_t *request_of(const char *uri, const char *param, const char *value)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    ogs_assert(request);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
    request->h.uri = ogs_strdup(uri);
    if (param)
        ogs_sbi_header_set(request->http.params, param, value);
    return request;
}

/*
 * TS 29.522 V19.7.0 table 5.20.2.3.3.3-3 (DELETE of an Individual MBS Session): “Temporary redirection. The response
 * shall include a Location header field containing an alternative target URI located in an alternative NEF.” The
 * status of the answer is 307 (case a9276082be9f), or 308 when nef.redirect says so (case 7050c958047d).
 */
static void test_a9276082be9f_the_307_has_the_location_of_the_alternative_nef(void)
{
    ogs_sbi_request_t *request = request_of(SESSION_URI, "af", "af-1");
    ogs_sbi_response_t *response;
    ogs_sbi_stream_t *stream = (ogs_sbi_stream_t *)request;      /* never read: the sending is caught */

    /* the configuration of the NEF was read */
    CHECK(nef_redirect_is_enabled());

    /* a request for a resource this NEF does not hold goes to the alternative NEF: its path and its query follow the apiRoot */
    nef_redirect_begin(request);
    response = nef_redirect_response(false);
    CHECK(response != NULL);
    if (response) {
        const char *location = ogs_hash_get(response->http.headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING);
        const char *target = ogs_hash_get(response->http.headers, OGS_SBI_CUSTOM_TARGET_NF_ID, OGS_HASH_KEY_STRING);

        CHECK(response->status == OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT);
        CHECK_STR(REDIRECT_URI SESSION_URI "?af=af-1", location);
        CHECK_STR("nfinst=" REDIRECT_NF_ID, target);
        ogs_sbi_response_free(response);
    }

    /* a resource that this NEF holds is not redirected, with the default when */
    CHECK(nef_redirect_response(true) == NULL);

    /* the handlers answer 404 for the resource they do not find: that is the redirection; the error of a path is not */
    sent_clear();
    CHECK(nef_relay_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Not found", SESSION_URI, NULL));
    CHECK(sent.status == OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT);
    CHECK_STR(REDIRECT_URI SESSION_URI "?af=af-1", sent.location);
    sent_clear();
    CHECK(nef_relay_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Not found", SESSION_URI,
            "MBS_SESSION_CONTEXT_NOT_FOUND"));
    CHECK(sent.status == OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT);
    sent_clear();
    CHECK(nef_relay_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Invalid resource name", "x",
            "RESOURCE_URI_STRUCTURE_NOT_FOUND"));
    CHECK(sent.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("RESOURCE_URI_STRUCTURE_NOT_FOUND", sent.cause);
    sent_clear();
    CHECK(nef_relay_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, NULL, "AF not authorized", NULL, NULL));
    CHECK(sent.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);

    /* only the request that is being dispatched is redirected: an answer that comes later is not */
    nef_redirect_end();
    CHECK(nef_redirect_response(false) == NULL);
    sent_clear();
    CHECK(nef_relay_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Not found", SESSION_URI, NULL));
    CHECK(sent.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    sent_clear();
    ogs_sbi_request_free(request);
}

static void test_7050c958047d_the_308_and_the_request_for_every_resource(void)
{
    ogs_sbi_request_t *request = request_of(SESSION_URI, NULL, NULL);
    ogs_sbi_response_t *response;

    /* values that are not acceptable change nothing */
    CHECK(!nef_redirect_configure(NULL, NULL, NULL, NULL));
    CHECK(!nef_redirect_configure("ftp://127.0.0.17", NULL, NULL, NULL));
    CHECK(!nef_redirect_configure("http://127.0.0.17:7777/path", NULL, NULL, NULL));
    CHECK(!nef_redirect_configure(REDIRECT_URI, NULL, "301", NULL));
    CHECK(!nef_redirect_configure(REDIRECT_URI, NULL, NULL, "sometimes"));
    CHECK(!nef_redirect_configure(REDIRECT_URI, "", NULL, NULL));
    CHECK(nef_redirect_is_enabled());

    /* 308, for every request, and no NF instance ID */
    CHECK(nef_redirect_configure(REDIRECT_URI, NULL, "308", "always"));
    nef_redirect_begin(request);
    response = nef_redirect_response(true);
    CHECK(response != NULL);
    if (response) {
        CHECK(response->status == OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT);
        CHECK_STR(REDIRECT_URI SESSION_URI, ogs_hash_get(response->http.headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING));
        CHECK(ogs_hash_get(response->http.headers, OGS_SBI_CUSTOM_TARGET_NF_ID, OGS_HASH_KEY_STRING) == NULL);
        ogs_sbi_response_free(response);
    }
    CHECK(nef_redirect_answer((ogs_sbi_stream_t *)request, true));
    CHECK(sent.status == OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT);
    nef_redirect_end();

    /* without the configuration the NEF never redirects */
    nef_redirect_reset();
    CHECK(!nef_redirect_is_enabled());
    nef_redirect_begin(request);
    CHECK(nef_redirect_response(false) == NULL);
    nef_redirect_end();

    sent_clear();
    ogs_sbi_request_free(request);
}

#define NEF_REDIRECT_NF_ID_UPPER "3F1B2C3E-0000-4000-8000-00000000001A"

/* Cases a9276082be9f and 7050c958047d: the 3gpp-Sbi-Target-Nf-Id header of the redirection has the parameter nfinst, and the NF
 * instance ID that nef.redirect gives has the form that nfinst has.
 * TS 29.500 V19.7.1 clause 5.2.3.2.13: “Sbi-Target-Nf-Id-Header = "3gpp-Sbi-Target-Nf-Id:" OWS "nfinst=" nfinst [ ";" OWS "nfservinst=" nfservinst ] OWS”
 * TS 29.500 V19.7.1 clause 5.2.3.2.8: “nfinst = 8HEXDIG "-" 4HEXDIG "-" 4HEXDIG "-" 4HEXDIG "-" 12HEXDIG” */
static void test_a9276082be9f_the_target_nf_id_header_has_the_nfinst_parameter(void)
{
    ogs_sbi_request_t *request = request_of(SESSION_URI, NULL, NULL);
    ogs_sbi_response_t *response;

    /* a value that is not an NF instance ID is not acceptable, and leaves the redirection as it was */
    CHECK(!nef_redirect_configure(REDIRECT_URI, "nef-2", NULL, NULL));
    CHECK(!nef_redirect_configure(REDIRECT_URI, "nfinst=" REDIRECT_NF_ID, NULL, NULL));
    CHECK(!nef_redirect_configure(REDIRECT_URI, "3f1b2c3e-0000-4000-8000-00000000001", NULL, NULL));
    CHECK(!nef_redirect_configure(REDIRECT_URI, "3f1b2c3e-0000-4000-8000-0000000000174", NULL, NULL));
    CHECK(!nef_redirect_configure(REDIRECT_URI, "3f1b2c3g-0000-4000-8000-000000000017", NULL, NULL));

    /* the hexadecimal digits of either case */
    CHECK(nef_redirect_configure(REDIRECT_URI, NEF_REDIRECT_NF_ID_UPPER, NULL, NULL));
    nef_redirect_begin(request);
    response = nef_redirect_response(false);
    CHECK(response != NULL);
    if (response) {
        CHECK_STR("nfinst=" NEF_REDIRECT_NF_ID_UPPER,
                ogs_hash_get(response->http.headers, OGS_SBI_CUSTOM_TARGET_NF_ID, OGS_HASH_KEY_STRING));
        ogs_sbi_response_free(response);
    }
    nef_redirect_end();
    ogs_sbi_request_free(request);
}

int main(void)
{
    if (nef_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NEF context\n");
        return 2;
    }

    test_a9276082be9f_the_307_has_the_location_of_the_alternative_nef();
    test_7050c958047d_the_308_and_the_request_for_every_resource();
    test_a9276082be9f_the_target_nf_id_header_has_the_nfinst_parameter();

    nef_redirect_reset();
    nef_context_final();
    ogs_sbi_context_final();
    ogs_app_terminate();

    printf("nef-redirect: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
