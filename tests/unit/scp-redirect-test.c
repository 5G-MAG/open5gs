/*
 * Unit test of the redirection of a service request to a different SCP (src/scp/redirect.c): the SCP answers 307 or 308 with a
 * RedirectResponse whose cause is SCP_REDIRECTION and whose targetScp is the apiRoot of the other SCP, when scp.redirect names one.
 * Self-contained (its own main): `meson test scp-redirect`.
 *
 * Cases of board 84: 1138ffada283 (307) and 8ac927b5a5c7 (308), card 431 (the RedirectResponse of the 307 and 308 answers to the
 * creation of an MBS session, that "may be inserted by an SCP").
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "model/redirect_response.h"
#include "redirect.h"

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

#define OTHER_SCP   "http://127.0.0.200:7777"
#define SESSIONS    "/nmbsmf-mbssession/v1/mbs-sessions"

static ogs_sbi_request_t *request_of(const char *uri, const char *param, const char *value)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    ogs_assert(request);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_strdup(uri);
    if (param)
        ogs_sbi_header_set(request->http.params, param, value);
    return request;
}

/* The RedirectResponse in the body of \p response: its cause and targetScp (new strings), or NULLs */
static void body_of(ogs_sbi_response_t *response, char **cause, char **target_scp)
{
    OpenAPI_redirect_response_t *redirect = NULL;
    cJSON *json = NULL;

    *cause = *target_scp = NULL;
    if (!response->http.content)
        return;
    json = cJSON_ParseWithLength(response->http.content, response->http.content_length);
    if (!json)
        return;
    redirect = OpenAPI_redirect_response_parseFromJSON(json);
    cJSON_Delete(json);
    if (!redirect)
        return;
    if (redirect->cause)
        *cause = ogs_strdup(redirect->cause);
    if (redirect->target_scp)
        *target_scp = ogs_strdup(redirect->target_scp);
    OpenAPI_redirect_response_free(redirect);
}

/*
 * TS 29.532 V19.3.0 clause 6.1.3.2.3.1: “RedirectResponse may be inserted by an SCP, see clause 6.10.9.1 of 3GPP TS 29.500 [4].”
 * (the NOTE 2 of the 307 and 308 rows of the POST response on the MBS Sessions collection). In that clause of the TS 29.500 V19.7.1
 * clause 6.10.9.1: “An SCP may redirect an HTTP request towards a different SCP by sending a 307 Temporary Redirect or 308 Permanent
 * Redirect response to the HTTP client including a RedirectResponse data structure (see TS 29.571 [13]) with the cause attribute set
 * to "SCP_REDIRECTION" and with the targetScp attribute indicating the apiRoot of the SCP towards which the request is redirected.”
 * Also in TS 29.500 V19.7.1 clause 6.10.9.1: “In this scenario, the 307 Temporary Redirect or 308 Permanent Redirect response shall
 * include a Location header field where the content of the Location header field is implementation specific.” (cases
 * 1138ffada283 and 8ac927b5a5c7).
 */
static void test_the_307_and_the_308_have_the_redirect_response_of_the_scp(void)
{
    ogs_sbi_request_t *request = request_of(SESSIONS, "dnn", "internet");
    ogs_sbi_response_t *response;
    char *cause, *target;

    /* the SCP redirects only when it is set to */
    CHECK(!scp_redirect_is_enabled());
    CHECK(scp_redirect_response(request) == NULL);

    /* the values that cannot be used are refused, and leave it off */
    CHECK(!scp_redirect_configure(NULL, NULL));
    CHECK(!scp_redirect_configure("scp.example", NULL));
    CHECK(!scp_redirect_configure(OTHER_SCP "/nscp", NULL));
    CHECK(!scp_redirect_configure(OTHER_SCP, "302"));
    CHECK(!scp_redirect_is_enabled());

    /* 307 is the default; the apiRoot may end in a "/" */
    CHECK(scp_redirect_configure(OTHER_SCP "/", NULL));
    CHECK(scp_redirect_is_enabled());
    response = scp_redirect_response(request);
    CHECK(response != NULL);
    if (response) {
        CHECK(response->status == OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT);
        CHECK_STR(OTHER_SCP SESSIONS "?dnn=internet", ogs_hash_get(response->http.headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING));
        CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, ogs_hash_get(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_HASH_KEY_STRING));
        body_of(response, &cause, &target);
        CHECK_STR("SCP_REDIRECTION", cause);
        CHECK_STR(OTHER_SCP, target);
        if (cause) ogs_free(cause);
        if (target) ogs_free(target);
        ogs_sbi_response_free(response);
    }

    /* 308 when it says so, and a request without a query has none on the Location */
    CHECK(scp_redirect_configure(OTHER_SCP, "308"));
    ogs_sbi_request_free(request);
    request = request_of(SESSIONS, NULL, NULL);
    response = scp_redirect_response(request);
    CHECK(response != NULL);
    if (response) {
        CHECK(response->status == OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT);
        CHECK_STR(OTHER_SCP SESSIONS, ogs_hash_get(response->http.headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING));
        body_of(response, &cause, &target);
        CHECK_STR("SCP_REDIRECTION", cause);
        CHECK_STR(OTHER_SCP, target);
        if (cause) ogs_free(cause);
        if (target) ogs_free(target);
        ogs_sbi_response_free(response);
    }

    scp_redirect_reset();
    CHECK(!scp_redirect_is_enabled());
    ogs_sbi_request_free(request);
}

#define POLICY_URI  "/npcf-mbspolicycontrol/v1/mbs-policies/0e0e0e0e-0e0e-0e0e-0e0e-0e0e0e0e0e0e"

/* A DELETE of the Individual MBS Policy resource that the SCP redirects with the status that it is set to */
static void check_policy_delete_redirect(const char *status, int expected)
{
    ogs_sbi_request_t *request = request_of(POLICY_URI, NULL, NULL);
    ogs_sbi_response_t *response;
    char *cause, *target;

    ogs_free(request->h.method);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_DELETE);
    CHECK(scp_redirect_configure(OTHER_SCP, status));
    response = scp_redirect_response(request);
    CHECK(response != NULL);
    if (response) {
        CHECK(response->status == expected);
        CHECK_STR(OTHER_SCP POLICY_URI, ogs_hash_get(response->http.headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING));
        body_of(response, &cause, &target);
        CHECK_STR("SCP_REDIRECTION", cause);
        CHECK_STR(OTHER_SCP, target);
        if (cause) ogs_free(cause);
        if (target) ogs_free(target);
        ogs_sbi_response_free(response);
    }
    scp_redirect_reset();
    ogs_sbi_request_free(request);
}

/*
 * TS 29.537 V19.3.0 Table 6.1.3.3.3.2-3: “RedirectResponse | O | 0..1 | 307 Temporary Redirect | Temporary redirection. (NOTE 3)” (case 4abf0004b5a1)
 * The DELETE of an Individual MBS Policy that the SCP redirects is answered with the 307 status code and the RedirectResponse
 * data structure, which names the other SCP, and the Location header has the request URI at that SCP.
 */
static void test_4abf0004b5a1_the_delete_of_an_individual_mbs_policy_is_redirected_with_the_307(void)
{
    check_policy_delete_redirect(NULL, OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT);
}

/*
 * TS 29.537 V19.3.0 Table 6.1.3.3.3.2-3: “RedirectResponse | O | 0..1 | 308 Permanent Redirect | Permanent redirection. (NOTE 3)” (case 988e7ff0a398)
 * The same for the 308 status code: the SCP that is set to a permanent redirection answers the DELETE with it.
 */
static void test_988e7ff0a398_the_delete_of_an_individual_mbs_policy_is_redirected_with_the_308(void)
{
    check_policy_delete_redirect("308", OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT);
}

int main(void)
{
    const char *tmp = getenv("TMPDIR");
    char dir[256];
    char path[300];
    FILE *fp;
    const char *argv[] = { "scp-redirect", "-c", path, NULL };

    snprintf(dir, sizeof(dir), "%s/scp-redirect-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/scp.yaml", dir);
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

    test_the_307_and_the_308_have_the_redirect_response_of_the_scp();
    test_4abf0004b5a1_the_delete_of_an_individual_mbs_policy_is_redirected_with_the_307();
    test_988e7ff0a398_the_delete_of_an_individual_mbs_policy_is_redirected_with_the_308();

    ogs_sbi_message_final();
    printf("scp-redirect: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
