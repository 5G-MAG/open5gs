/*
 * Unit tests of the 308 answer that redirects a Create of an MBS Policy Association to the PCF that already serves the MBS
 * session (src/pcf/mbs-sbi.c, src/pcf/nmbspolicycontrol-handler.c): the Location header and the 3gpp-Sbi-Target-Nf-Id header. They need
 * no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test pcf-mbs-redirect`. A test carries the board
 * case id of the sentence it checks in its name.
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "mbs-sbi.h"
#include "nmbspolicycontrol-handler.h"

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

static cJSON *json_or_die(const char *json)
{
    cJSON *item = cJSON_Parse(json);

    if (!item) {
        fprintf(stderr, "bad test JSON: %s\n", json);
        exit(2);
    }
    return item;
}

/*
 * TS 23.247 V19.3.0 clause 9.2.2.2: “In the case of Failure, indication that another PCF shall be contacted and an ID of that other PCF.” (case 8d716228fd70)
 * TS 29.537 V19.4.0 Table 6.1.3.2.3.1-5: “3gpp-Sbi-Target-Nf-Id | string | O | 0..1 | Contains the identifier of the PCF (service) instance towards which the request is redirected.” (case a0521dda3a9b)
 * TS 29.500 V19.7.1 clause 5.2.3.2.13: “Sbi-Target-Nf-Id-Header = "3gpp-Sbi-Target-Nf-Id:" OWS "nfinst=" nfinst [ ";" OWS "nfservinst=" nfservinst ] OWS”
 * The identifier is the pcfId that the PCF registered at the BSF and that the BSF names in its answer for the existing binding.
 */
static void test_target_nf_id_of_the_binding_8d716228fd70(void)
{
    cJSON *existing;
    char *value;

    existing = json_or_die("{\"pcfFqdn\":\"pcf.example.org\",\"pcfId\":\"54804518-4191-46b3-955c-ac631f953ed8\"}");
    value = pcf_mbs_binding_target_nf_id(existing);
    CHECK(value != NULL);
    if (value) CHECK_STR("nfinst=54804518-4191-46b3-955c-ac631f953ed8", value);
    ogs_free(value);
    cJSON_Delete(existing);

    /* the identifier is optional in the binding: no header without it */
    existing = json_or_die("{\"pcfFqdn\":\"pcf.example.org\"}");
    CHECK(pcf_mbs_binding_target_nf_id(existing) == NULL);
    cJSON_Delete(existing);
    existing = json_or_die("{\"pcfFqdn\":\"pcf.example.org\",\"pcfId\":\"\"}");
    CHECK(pcf_mbs_binding_target_nf_id(existing) == NULL);
    cJSON_Delete(existing);
    existing = json_or_die("{\"pcfFqdn\":\"pcf.example.org\",\"pcfId\":7}");
    CHECK(pcf_mbs_binding_target_nf_id(existing) == NULL);
    cJSON_Delete(existing);
    CHECK(pcf_mbs_binding_target_nf_id(NULL) == NULL);
}

/*
 * TS 29.537 V19.4.0 Table 6.1.3.2.3.1-5: “Location | string | M | 1 | Contains the URI (i.e. "apiRoot") of the PCF currently handling the MBS Session and towards which the request is redirected.” (case cb82a00bb674)
 * TS 29.500 V19.7.1 clause 6.10.9.1: “the NF (service) instance ID of the target NF (service) instance towards which the request is redirected should be indicated in the 3gpp-Sbi-Target-Nf-Id header of the 307 Temporary Redirect or 308 Permanent Redirect response” (case 8d716228fd70)
 */
static void test_redirect_response_carries_the_target_8d716228fd70(void)
{
    pcf_mbs_answer_t answer;
    ogs_sbi_response_t *response;

    memset(&answer, 0, sizeof(answer));
    answer.status = OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT;
    answer.location = ogs_strdup("https://pcf.example.org");
    answer.target_nf_id = ogs_strdup("nfinst=54804518-4191-46b3-955c-ac631f953ed8");
    response = pcf_mbs_redirect_response(&answer);
    CHECK(response != NULL);
    if (response) {
        CHECK_INT(308, response->status);
        CHECK_STR("https://pcf.example.org", ogs_sbi_header_get(response->http.headers, "Location"));
        CHECK_STR("nfinst=54804518-4191-46b3-955c-ac631f953ed8",
                ogs_sbi_header_get(response->http.headers, "3gpp-Sbi-Target-Nf-Id"));
        ogs_sbi_response_free(response);
    }
    pcf_mbs_answer_clear(&answer);

    /* no instance ID from the BSF: the Location alone */
    memset(&answer, 0, sizeof(answer));
    answer.status = OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT;
    answer.location = ogs_strdup("https://pcf.example.org");
    response = pcf_mbs_redirect_response(&answer);
    CHECK(response != NULL);
    if (response) {
        CHECK_INT(308, response->status);
        CHECK_STR("https://pcf.example.org", ogs_sbi_header_get(response->http.headers, "Location"));
        CHECK(ogs_sbi_header_get(response->http.headers, "3gpp-Sbi-Target-Nf-Id") == NULL);
        ogs_sbi_response_free(response);
    }
    pcf_mbs_answer_clear(&answer);
}

int main(void)
{
    char dir[] = "/tmp/pcf-mbs-redirect-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "pcf-mbs-redirect", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/pcf.yaml", dir);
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

    pcf_mbs_policy_init();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);

    test_target_nf_id_of_the_binding_8d716228fd70();
    test_redirect_response_carries_the_target_8d716228fd70();

    ogs_sbi_message_final();
    pcf_mbs_policy_final();
    printf("pcf-mbs-redirect: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
