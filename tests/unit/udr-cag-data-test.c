/*
 * Unit test of the CAG information that the UDR gives in the Access and Mobility Subscription data of a UE: it is read from the
 * subscriber document (lib/dbi/subscription.c, key cag_data) and made a CagData of the data (src/udr/nudr-handler.c). It needs
 * neither a database nor a peer. It is self-contained (its own main): it runs on its own with `meson test udr-cag-data`.
 *
 * Case 93b28d4a5e21 of board 84 (card 776): the Allowed CAG list of the UE, with its time validity, has to come from the
 * subscription for the AMF to enforce it (TS 23.501 clause 5.35A.7).
 *
 * TS 23.501 V19.9.0 clause 5.30.3.3: “To use CAG, the UE, that supports CAG as indicated as part of the UE 5GMM Core Network Capability, may be pre-configured or (re)configured with the following CAG information, included in the subscription as part of the Mobility Restrictions:”
 * TS 29.503 V19.7.0 clause 6.1.6.2.4: “Closed Access Group Data.”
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

/* The first value of the map entry \p key of \p list, NULL if there is none */
static void *map_value(OpenAPI_list_t *list, const char *key)
{
    OpenAPI_lnode_t *node = NULL;

    if (!list)
        return NULL;
    OpenAPI_list_for_each(list, node) {
        OpenAPI_map_t *map = node->data;

        if (map && map->key && !strcmp(map->key, key))
            return map->value;
    }
    return NULL;
}

/* The text of the CagData that the document of a subscriber holds under the key of the CAG information, NULL if it has none */
static char *read_from_document(bson_t *document)
{
    bson_iter_t iter;

    if (!bson_iter_init_find(&iter, document, OGS_CAG_DATA_STRING))
        return NULL;
    return ogs_dbi_read_json_document(&iter);
}

static void test_93b28d4a5e21_the_cag_data_of_the_subscriber_document_is_read(void)
{
    bson_t *document = bson_new(), infos, info, list, conditional, cinfo, specific, periods, period;
    char *json = NULL;
    cJSON *parsed = NULL;

    /* { cag_data: { cagInfos: { '999-70': { allowedCagList: ['0000000a'], cagOnlyIndicator: true } },
     *               conditionalCagInfos: { '999-70': { allowedCagList: ['0000000b'], cagSpecificValidTimePeriodList: {
     *                    '0000000b': [ { startTime, endTime } ] } } }, provisioningTime } } */
    BSON_APPEND_DOCUMENT_BEGIN(document, OGS_CAG_DATA_STRING, &info);
    BSON_APPEND_DOCUMENT_BEGIN(&info, "cagInfos", &infos);
    BSON_APPEND_DOCUMENT_BEGIN(&infos, "999-70", &list);
    {
        bson_t ids;

        BSON_APPEND_ARRAY_BEGIN(&list, "allowedCagList", &ids);
        BSON_APPEND_UTF8(&ids, "0", "0000000a");
        bson_append_array_end(&list, &ids);
    }
    BSON_APPEND_BOOL(&list, "cagOnlyIndicator", true);
    bson_append_document_end(&infos, &list);
    bson_append_document_end(&info, &infos);
    BSON_APPEND_DOCUMENT_BEGIN(&info, "conditionalCagInfos", &conditional);
    BSON_APPEND_DOCUMENT_BEGIN(&conditional, "999-70", &cinfo);
    {
        bson_t ids;

        BSON_APPEND_ARRAY_BEGIN(&cinfo, "allowedCagList", &ids);
        BSON_APPEND_UTF8(&ids, "0", "0000000b");
        bson_append_array_end(&cinfo, &ids);
    }
    BSON_APPEND_DOCUMENT_BEGIN(&cinfo, "cagSpecificValidTimePeriodList", &specific);
    BSON_APPEND_ARRAY_BEGIN(&specific, "0000000b", &periods);
    BSON_APPEND_DOCUMENT_BEGIN(&periods, "0", &period);
    BSON_APPEND_UTF8(&period, "startTime", "2026-12-24T10:00:00Z");
    BSON_APPEND_UTF8(&period, "endTime", "2026-12-24T18:00:00Z");
    bson_append_document_end(&periods, &period);
    bson_append_array_end(&specific, &periods);
    bson_append_document_end(&cinfo, &specific);
    bson_append_document_end(&conditional, &cinfo);
    bson_append_document_end(&info, &conditional);
    BSON_APPEND_UTF8(&info, "provisioningTime", "2026-12-24T09:00:00Z");
    bson_append_document_end(document, &info);

    json = read_from_document(document);
    CHECK(json != NULL);
    parsed = json ? cJSON_Parse(json) : NULL;
    CHECK(parsed != NULL);
    CHECK(cJSON_IsObject(cJSON_GetObjectItem(parsed, "cagInfos")));
    CHECK(cJSON_IsObject(cJSON_GetObjectItem(parsed, "conditionalCagInfos")));
    CHECK_STR("2026-12-24T09:00:00Z", cJSON_GetStringValue(cJSON_GetObjectItem(parsed, "provisioningTime")));
    if (parsed) cJSON_Delete(parsed);
    if (json) ogs_free(json);
    bson_destroy(document);

    /* the key holds something that is not a document: nothing is read */
    document = bson_new();
    BSON_APPEND_UTF8(document, OGS_CAG_DATA_STRING, "none");
    json = read_from_document(document);
    CHECK(json == NULL);
    bson_destroy(document);
}

static void test_93b28d4a5e21_the_cag_data_of_the_access_and_mobility_subscription_data(void)
{
    OpenAPI_cag_data_t *data = NULL;
    OpenAPI_cag_info_t *info = NULL;
    OpenAPI_conditional_cag_info_t *conditional = NULL;

    data = udr_cag_data("imsi-001010000000001",
            "{\"cagInfos\":{\"999-70\":{\"allowedCagList\":[\"0000000a\",\"0000000d\"],\"cagOnlyIndicator\":true}},"
            "\"conditionalCagInfos\":{\"999-70\":{\"allowedCagList\":[\"0000000b\"],\"cagSpecificValidTimePeriodList\":"
            "{\"0000000b\":[{\"startTime\":\"2026-12-24T10:00:00Z\",\"endTime\":\"2026-12-24T18:00:00Z\"}]}}},"
            "\"provisioningTime\":\"2026-12-24T09:00:00Z\"}");
    CHECK(data != NULL);
    if (data) {
        CHECK_STR("2026-12-24T09:00:00Z", data->provisioning_time);
        info = map_value(data->cag_infos, "999-70");
        CHECK(info != NULL);
        if (info) {
            CHECK(info->allowed_cag_list && info->allowed_cag_list->count == 2);
            CHECK(info->is_cag_only_indicator && info->cag_only_indicator);
        }
        conditional = map_value(data->conditional_cag_infos, "999-70");
        CHECK(conditional != NULL);
        if (conditional) {
            CHECK(conditional->allowed_cag_list && conditional->allowed_cag_list->count == 1);
            CHECK(map_value(conditional->cag_specific_valid_time_period_list, "0000000b") != NULL);
        }
        OpenAPI_cag_data_free(data);
    }

    /* none, or not a CagData: no data */
    CHECK(udr_cag_data("imsi-001010000000001", NULL) == NULL);
    CHECK(udr_cag_data("imsi-001010000000001", "not json") == NULL);
    CHECK(udr_cag_data("imsi-001010000000001", "[1]") == NULL);
    /* an entry that is not a CagInfo gives no CAG Identifier */
    data = udr_cag_data("imsi-001010000000001", "{\"cagInfos\":{\"999-70\":{\"allowedCagList\":\"0000000a\"}}}");
    CHECK(data == NULL || map_value(data->cag_infos, "999-70") == NULL);
    if (data)
        OpenAPI_cag_data_free(data);

    /* the data of the answer: the CAG information is in the JSON of the Access and Mobility Subscription data */
    {
        OpenAPI_access_and_mobility_subscription_data_t am;
        cJSON *json = NULL, *item = NULL;

        memset(&am, 0, sizeof(am));
        am.cag_data = udr_cag_data("imsi-001010000000001",
                "{\"cagInfos\":{\"999-70\":{\"allowedCagList\":[\"0000000a\"]}}}");
        CHECK(am.cag_data != NULL);
        json = OpenAPI_access_and_mobility_subscription_data_convertToJSON(&am);
        CHECK(json != NULL);
        item = json ? cJSON_GetObjectItem(json, "cagData") : NULL;
        CHECK(item != NULL);
        CHECK(cJSON_IsObject(cJSON_GetObjectItem(item, "cagInfos")));
        if (json) cJSON_Delete(json);
        if (am.cag_data)
            OpenAPI_cag_data_free(am.cag_data);
    }
}

int main(void)
{
    const char *tmp = getenv("TMPDIR");
    char dir[256];
    char path[300];
    FILE *fp;
    const char *argv[] = { "udr-cag-data", "-c", path, NULL };

    snprintf(dir, sizeof(dir), "%s/udr-cag-data-XXXXXX", tmp ? tmp : "/tmp");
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

    test_93b28d4a5e21_the_cag_data_of_the_subscriber_document_is_read();
    test_93b28d4a5e21_the_cag_data_of_the_access_and_mobility_subscription_data();

    ogs_app_terminate();

    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
