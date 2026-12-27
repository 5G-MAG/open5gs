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

#define ALT_ROOT "https://pcf2.example.org:7777"
#define ALT_ID "54804518-4191-46b3-955c-ac631f953ed8"
#define ALT_URI_OF_UNKNOWN ALT_ROOT "/npcf-mbspolicycontrol/v1/mbs-policies/unknown"
#define ALT_TARGET "nfinst=" ALT_ID
#define SESSION_OF_A_POLICY \
    "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000003\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}," \
    "\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\"," \
    "\"maxReqMbsBwDl\":\"1 Mbps\"}}}}}"

/*
 * A GET of an Individual MBS Policy that this PCF does not hold is answered with a redirect to the alternative PCF instance that
 * the operator configured (pcf.mbsPolicy.alternative): 307 for a temporary and 308 for a permanent one, with the URI of the
 * resource at that instance as Location and its instance ID in the 3gpp-Sbi-Target-Nf-Id header. (case 0e039720a134)
 * TS 29.537 V19.4.0 Table 6.1.3.3.3.1-4: “Contains an alternative URI of the resource located in an alternative PCF (service) instance towards which the request is redirected.”
 * TS 29.537 V19.4.0 Table 6.1.3.3.3.1-4: “Identifier of the target PCF (service) instance towards which the request is redirected.”
 */
static void test_get_of_an_unknown_policy_is_redirected_0e039720a134(void)
{
    pcf_mbs_answer_t answer;
    pcf_mbs_config_t *config = pcf_mbs_config();
    ogs_sbi_response_t *response;
    cJSON *item;
    OpenAPI_mbs_policy_ctxt_data_t *request;
    char *id;

    /* no alternative instance: the policy is not found, as before */
    pcf_mbs_policy_get("unknown", &answer);
    CHECK_INT(404, answer.status);
    CHECK(answer.location == NULL && answer.target_nf_id == NULL);
    pcf_mbs_answer_clear(&answer);

    /* a temporary alternative, the apiRoot without the slash that ends it */
    CHECK(pcf_mbs_config_set_alternative(config, ALT_ROOT "/", ALT_ID, false));
    pcf_mbs_policy_get("unknown", &answer);
    CHECK_INT(307, answer.status);
    CHECK_STR(ALT_URI_OF_UNKNOWN, answer.location);
    CHECK_STR(ALT_TARGET, answer.target_nf_id);
    response = pcf_mbs_redirect_response(&answer);
    CHECK(response != NULL);
    if (response) {
        CHECK_INT(307, response->status);
        CHECK_STR(ALT_URI_OF_UNKNOWN, ogs_sbi_header_get(response->http.headers, "Location"));
        CHECK_STR(ALT_TARGET, ogs_sbi_header_get(response->http.headers, "3gpp-Sbi-Target-Nf-Id"));
        ogs_sbi_response_free(response);
    }
    pcf_mbs_answer_clear(&answer);

    /* a permanent one, without an instance ID: the Location alone */
    CHECK(pcf_mbs_config_set_alternative(config, ALT_ROOT, NULL, true));
    pcf_mbs_policy_get("unknown", &answer);
    CHECK_INT(308, answer.status);
    CHECK_STR(ALT_URI_OF_UNKNOWN, answer.location);
    CHECK(answer.target_nf_id == NULL);
    pcf_mbs_answer_clear(&answer);

    /* a policy that this PCF holds is returned and not redirected */
    item = json_or_die(SESSION_OF_A_POLICY);
    request = OpenAPI_mbs_policy_ctxt_data_parseFromJSON(item);
    cJSON_Delete(item);
    CHECK(request != NULL);
    if (request) {
        memset(&answer, 0, sizeof(answer));
        pcf_mbs_policy_create(request, &answer);
        OpenAPI_mbs_policy_ctxt_data_free(request);
        id = answer.policy ? ogs_strdup(answer.policy->id) : NULL;
        pcf_mbs_answer_clear(&answer);
        CHECK(id != NULL);
        if (id) {
            pcf_mbs_policy_get(id, &answer);
            CHECK_INT(200, answer.status);
            CHECK(answer.location == NULL);
            pcf_mbs_answer_clear(&answer);
            ogs_free(id);
        }
    }

    /* a value that is no instance of a PCF is refused and the configuration stays */
    CHECK(!pcf_mbs_config_set_alternative(config, "pcf2.example.org", NULL, false));
    CHECK(!pcf_mbs_config_set_alternative(config, "ftp://pcf2.example.org", NULL, false));
    CHECK(!pcf_mbs_config_set_alternative(config, ALT_ROOT, "not-an-instance-id", false));
    pcf_mbs_policy_get("unknown", &answer);
    CHECK_INT(308, answer.status);
    pcf_mbs_answer_clear(&answer);

    /* none again */
    CHECK(pcf_mbs_config_set_alternative(config, NULL, NULL, false));
    pcf_mbs_policy_get("unknown", &answer);
    CHECK_INT(404, answer.status);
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
    test_get_of_an_unknown_policy_is_redirected_0e039720a134();

    ogs_sbi_message_final();
    pcf_mbs_policy_final();
    printf("pcf-mbs-redirect: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
