/*
 * Unit test of the MBSR Operation allowed indication that the UDR gives in the Access and Mobility Subscription data of a UE: it is read
 * from the subscriber document (lib/dbi/subscription.c) and made an MbsrOperationAllowed of the data (src/udr/nudr-handler.c). It needs
 * neither a database nor a peer. It is self-contained (its own main): it runs on its own with `meson test udr-mbsr-operation-allowed`.
 *
 * Case 746a1d429dd8 of board 84 (card 703).
 *
 * TS 23.502 V19.10.0 clause 4.2.2.2.2: “The UDM also provides the IAB-Operation allowed indication or MBSR Operation allowed indication to AMF as part of the Access and Mobility Subscription data.”
 * TS 29.503 V19.7.0 clause 6.1.6.2.4: “Indicates whether the UE is allowed for MBSR operation (i.e. to operate as MBSR) as specified in clause 5.35A.4 of TS 23.501 [2], optionally, with corresponding location and time period.”
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "ogs-dbi.h"
#include "context.h"
#include "nudr-handler.h"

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

/* The text of the MbsrOperationAllowed that the document of a subscriber holds under the key of the indication, NULL if the document has none */
static char *read_from_document(bson_t *document)
{
    bson_iter_t iter;

    if (!bson_iter_init_find(&iter, document, OGS_MBSR_OPERATION_ALLOWED_STRING))
        return NULL;
    return ogs_dbi_read_json_document(&iter);
}

static void test_read_document_746a1d429dd8(void)
{
    bson_t *document = bson_new(), child, window, windows;
    char *json = NULL;
    cJSON *parsed = NULL;

    /* { mbsr_operation_allowed: { mbsrOperationAllowedInd: true } } */
    BSON_APPEND_DOCUMENT_BEGIN(document, OGS_MBSR_OPERATION_ALLOWED_STRING, &child);
    BSON_APPEND_BOOL(&child, "mbsrOperationAllowedInd", true);
    bson_append_document_end(document, &child);

    json = read_from_document(document);
    CHECK(json != NULL);
    parsed = json ? cJSON_Parse(json) : NULL;
    CHECK(parsed != NULL);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(parsed, "mbsrOperationAllowedInd")));
    if (parsed) cJSON_Delete(parsed);
    if (json) ogs_free(json);
    bson_destroy(document);

    /* the key holds something that is not a document: nothing is read */
    document = bson_new();
    BSON_APPEND_UTF8(document, OGS_MBSR_OPERATION_ALLOWED_STRING, "true");
    json = read_from_document(document);
    CHECK(json == NULL);
    bson_destroy(document);

    /* the members of the time information are kept */
    document = bson_new();
    BSON_APPEND_DOCUMENT_BEGIN(document, OGS_MBSR_OPERATION_ALLOWED_STRING, &child);
    BSON_APPEND_BOOL(&child, "mbsrOperationAllowedInd", true);
    BSON_APPEND_DOCUMENT_BEGIN(&child, "mbsrTimeInfo", &window);
    BSON_APPEND_ARRAY_BEGIN(&window, "mbsrTimeWindow", &windows);
    {
        bson_t period;

        BSON_APPEND_DOCUMENT_BEGIN(&windows, "0", &period);
        BSON_APPEND_UTF8(&period, "startTime", "2026-12-24T10:00:00Z");
        BSON_APPEND_UTF8(&period, "endTime", "2026-12-24T18:00:00Z");
        bson_append_document_end(&windows, &period);
    }
    bson_append_array_end(&window, &windows);
    bson_append_document_end(&child, &window);
    bson_append_document_end(document, &child);
    json = read_from_document(document);
    CHECK(json != NULL);
    if (json) {
        OpenAPI_mbsr_operation_allowed_t *allowed = udr_mbsr_operation_allowed("imsi-001010000000001", json);

        CHECK(allowed != NULL);
        if (allowed) {
            CHECK(allowed->is_mbsr_operation_allowed_ind && allowed->mbsr_operation_allowed_ind);
            CHECK(allowed->mbsr_time_info != NULL);
            if (allowed->mbsr_time_info) {
                OpenAPI_valid_time_period_t *period = NULL;

                CHECK(allowed->mbsr_time_info->mbsr_time_window &&
                        allowed->mbsr_time_info->mbsr_time_window->count == 1);
                if (allowed->mbsr_time_info->mbsr_time_window && allowed->mbsr_time_info->mbsr_time_window->first)
                    period = allowed->mbsr_time_info->mbsr_time_window->first->data;
                CHECK(period != NULL);
                if (period) {
                    CHECK_STR("2026-12-24T10:00:00Z", period->start_time);
                    CHECK_STR("2026-12-24T18:00:00Z", period->end_time);
                }
            }
            CHECK(allowed->mbsr_location_info == NULL);
            OpenAPI_mbsr_operation_allowed_free(allowed);
        }
        ogs_free(json);
    }
    bson_destroy(document);
}

static void test_udr_data_746a1d429dd8(void)
{
    OpenAPI_mbsr_operation_allowed_t *allowed = NULL;

    /* allowed */
    allowed = udr_mbsr_operation_allowed("imsi-001010000000001", "{\"mbsrOperationAllowedInd\":true}");
    CHECK(allowed != NULL);
    if (allowed) {
        CHECK(allowed->is_mbsr_operation_allowed_ind && allowed->mbsr_operation_allowed_ind);
        CHECK(allowed->mbsr_time_info == NULL && allowed->mbsr_location_info == NULL);
        OpenAPI_mbsr_operation_allowed_free(allowed);
    }

    /* not allowed: the indication false is given as it is */
    allowed = udr_mbsr_operation_allowed("imsi-001010000000001", "{\"mbsrOperationAllowedInd\":false}");
    CHECK(allowed != NULL);
    if (allowed) {
        CHECK(allowed->is_mbsr_operation_allowed_ind && !allowed->mbsr_operation_allowed_ind);
        OpenAPI_mbsr_operation_allowed_free(allowed);
    }

    /* none, or not an MbsrOperationAllowed: no data */
    CHECK(udr_mbsr_operation_allowed("imsi-001010000000001", NULL) == NULL);
    CHECK(udr_mbsr_operation_allowed("imsi-001010000000001", "not json") == NULL);
    CHECK(udr_mbsr_operation_allowed("imsi-001010000000001", "{\"mbsrOperationAllowedInd\":\"yes\"}") == NULL);
    CHECK(udr_mbsr_operation_allowed("imsi-001010000000001", "[true]") == NULL);

    /* the data of the answer: the indication is in the JSON of the Access and Mobility Subscription data */
    {
        OpenAPI_access_and_mobility_subscription_data_t data;
        cJSON *json = NULL, *item = NULL;

        memset(&data, 0, sizeof(data));
        data.mbsr_operation_allowed = udr_mbsr_operation_allowed("imsi-001010000000001", "{\"mbsrOperationAllowedInd\":true}");
        CHECK(data.mbsr_operation_allowed != NULL);
        json = OpenAPI_access_and_mobility_subscription_data_convertToJSON(&data);
        CHECK(json != NULL);
        item = json ? cJSON_GetObjectItem(json, "mbsrOperationAllowed") : NULL;
        CHECK(item != NULL);
        CHECK(cJSON_IsTrue(cJSON_GetObjectItem(item, "mbsrOperationAllowedInd")));
        if (json) cJSON_Delete(json);
        if (data.mbsr_operation_allowed)
            OpenAPI_mbsr_operation_allowed_free(data.mbsr_operation_allowed);
    }
}

int main(void)
{
    char dir[] = "/tmp/udr-mbsr-operation-allowed-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "udr-mbsr-operation-allowed", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/udr.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\nudr:\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    ogs_log_install_domain(&__udr_log_domain, "udr", OGS_LOG_FATAL);

    test_read_document_746a1d429dd8();
    test_udr_data_746a1d429dd8();

    ogs_app_terminate();

    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
