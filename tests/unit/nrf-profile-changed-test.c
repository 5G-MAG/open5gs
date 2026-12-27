/*
 * Test of what the NRF tells about the change of a profile: an NF registers when it was (re)started (recoveryTime), the NRF takes
 * a change of that time or of the status of the profile as one that the subscribed NFs are told about (NF_PROFILE_CHANGED, with
 * the profile), and an NF that receives that event takes the profile as the one of the NF instance.
 *
 * Self-contained (its own main): `meson test nrf-profile-changed`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "nnrf-handler.h"
#include "nnrf-build.h"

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
    "nrf:\n"
    "  serving:\n"
    "    - plmn_id:\n"
    "        mcc: 001\n"
    "        mnc: 01\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.10\n"
    "        port: 7777\n";

static int setup(void)
{
    char dir[] = "/tmp/nrf-profile-changed-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "nrf-profile-changed", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/nrf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);
    if (ogs_app_parse_local_conf("nrf") != OGS_OK) return OGS_ERROR;
    ogs_sbi_context_init(OpenAPI_nf_type_NRF);
    nrf_context_init();
    if (ogs_sbi_context_parse_config("nrf", NULL, NULL) != OGS_OK) return OGS_ERROR;
    if (nrf_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

static ogs_sbi_nf_instance_t *new_nf(const char *id)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_add();

    ogs_assert(nf_instance);
    ogs_sbi_nf_instance_set_id(nf_instance, (char *)id);
    ogs_sbi_nf_instance_set_type(nf_instance, OpenAPI_nf_type_NEF);
    ogs_sbi_nf_instance_set_status(nf_instance, OpenAPI_nf_status_REGISTERED);
    return nf_instance;
}

/*
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “Timestamp when the NF was (re)started (NOTE 5) (NOTE 6)”
 * An NF registers the time it was started: the profile of the NF itself has it, and the NRF keeps it as registered and returns it
 * with the profile.
 */
static void test_the_recovery_time_is_registered_and_kept(void)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance, *source = new_nf("0a1b2c3d-0000-4000-8000-0000000000a0"), *stored;
    OpenAPI_nf_profile_t *profile, *parsed = NULL, *again;
    cJSON *json;
    char *text;

    /* the time the process of an NF started is its recovery time, in the text of a DateTime */
    CHECK(self->recovery_time != NULL);
    CHECK(self->recovery_time != NULL && strlen(self->recovery_time) > 19 && self->recovery_time[10] == 'T');

    source->recovery_time = ogs_strdup("2026-12-25T01:00:00.000000+01:00");
    profile = ogs_nnrf_nfm_build_nf_profile(source, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL);
    if (!profile)
        return;
    CHECK_STR("2026-12-25T01:00:00.000000+01:00", profile->recovery_time);

    json = OpenAPI_nf_profile_convertToJSON(profile);
    text = json ? cJSON_PrintUnformatted(json) : NULL;
    if (json)
        cJSON_Delete(json);
    CHECK(text != NULL && strstr(text, "\"recoveryTime\"") != NULL);
    if (text) {
        json = cJSON_Parse(text);
        parsed = json ? OpenAPI_nf_profile_parseFromJSON(json) : NULL;
        if (json)
            cJSON_Delete(json);
        cJSON_free(text);
    }
    CHECK(parsed != NULL);
    stored = new_nf("0a1b2c3d-0000-4000-8000-0000000000a1");
    if (parsed) {
        CHECK(ogs_nnrf_nfm_handle_nf_profile(stored, parsed) == true);
        CHECK_STR("2026-12-25T01:00:00.000000+01:00", stored->recovery_time);
        again = ogs_nnrf_nfm_build_nf_profile(stored, OpenAPI_service_name_NULL, NULL, false);
        CHECK(again != NULL);
        if (again) {
            CHECK_STR("2026-12-25T01:00:00.000000+01:00", again->recovery_time);
            ogs_nnrf_nfm_free_nf_profile(again);
        }
        OpenAPI_nf_profile_free(parsed);
    }
    ogs_nnrf_nfm_free_nf_profile(profile);
    ogs_sbi_nf_instance_remove(stored);
    ogs_sbi_nf_instance_remove(source);
}

/*
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “The NRF shall notify NFs subscribed to receiving notifications of changes of the NF profile, if the NF recoveryTime or the nfStatus is changed.”
 */
static void test_a_change_of_the_status_or_of_the_recovery_time_is_a_change(void)
{
    ogs_sbi_nf_instance_t *nf = new_nf("0a1b2c3d-0000-4000-8000-0000000000a2");

    nf->recovery_time = ogs_strdup("2026-12-25T01:00:00.000000+01:00");

    CHECK(nrf_nnrf_profile_has_changed(OpenAPI_nf_status_REGISTERED, "2026-12-25T01:00:00.000000+01:00", nf) == false);
    CHECK(nrf_nnrf_profile_has_changed(OpenAPI_nf_status_SUSPENDED, "2026-12-25T01:00:00.000000+01:00", nf) == true);
    CHECK(nrf_nnrf_profile_has_changed(OpenAPI_nf_status_REGISTERED, "2026-12-24T23:00:00.000000+01:00", nf) == true);
    /* the NF had no recovery time and has one, or had one and has none */
    CHECK(nrf_nnrf_profile_has_changed(OpenAPI_nf_status_REGISTERED, NULL, nf) == true);
    ogs_free(nf->recovery_time);
    nf->recovery_time = NULL;
    CHECK(nrf_nnrf_profile_has_changed(OpenAPI_nf_status_REGISTERED, "2026-12-25T01:00:00.000000+01:00", nf) == true);
    CHECK(nrf_nnrf_profile_has_changed(OpenAPI_nf_status_REGISTERED, NULL, nf) == false);

    ogs_sbi_nf_instance_remove(nf);
}

/*
 * TS 29.510 V19.8.0 clause 6.1.6.2.17: “If "event" attribute takes the value "NF_PROFILE_CHANGED", then one and only one of the "nfProfile", "profileChanges" or "completeNfProfile" attributes shall be present.”
 * The notification of the change has the event and the profile of the NF instance, with its status and its recovery time.
 */
static void test_the_notification_has_the_event_and_the_profile(void)
{
    ogs_sbi_nf_instance_t *nf = new_nf("0a1b2c3d-0000-4000-8000-0000000000a3");
    ogs_sbi_subscription_data_t *subscription_data = ogs_sbi_subscription_data_add();
    ogs_sbi_request_t *request;
    cJSON *json, *item;

    nf->recovery_time = ogs_strdup("2026-12-25T01:00:00.000000+01:00");
    ogs_sbi_nf_instance_set_status(nf, OpenAPI_nf_status_SUSPENDED);
    subscription_data->notification_uri = ogs_strdup("http://127.0.0.20:7777/nnrf-nfm/v1/nf-status-notify");

    request = nrf_nnrf_nfm_build_nf_status_notify(subscription_data, OpenAPI_notification_event_type_NF_PROFILE_CHANGED, nf);
    CHECK(request != NULL);
    if (request) {
        json = request->http.content ? cJSON_Parse(request->http.content) : NULL;
        CHECK(json != NULL);
        if (json) {
            CHECK_STR("NF_PROFILE_CHANGED", cJSON_GetObjectItemCaseSensitive(json, "event") ?
                    cJSON_GetObjectItemCaseSensitive(json, "event")->valuestring : NULL);
            item = cJSON_GetObjectItemCaseSensitive(json, "nfProfile");
            CHECK(item != NULL);
            if (item) {
                CHECK_STR("SUSPENDED", cJSON_GetObjectItemCaseSensitive(item, "nfStatus") ?
                        cJSON_GetObjectItemCaseSensitive(item, "nfStatus")->valuestring : NULL);
                CHECK_STR("2026-12-25T01:00:00.000000+01:00", cJSON_GetObjectItemCaseSensitive(item, "recoveryTime") ?
                        cJSON_GetObjectItemCaseSensitive(item, "recoveryTime")->valuestring : NULL);
            }
            cJSON_Delete(json);
        }
        ogs_sbi_request_free(request);
    }
    ogs_sbi_subscription_data_remove(subscription_data);
    ogs_sbi_nf_instance_remove(nf);
}

int main(void)
{
    if (setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NRF context\n");
        return 2;
    }

    test_the_recovery_time_is_registered_and_kept();
    test_a_change_of_the_status_or_of_the_recovery_time_is_a_change();
    test_the_notification_has_the_event_and_the_profile();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
