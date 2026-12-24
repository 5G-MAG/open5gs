/*
 * Unit test of the MBS sessions a subscriber may join as read from a subscriber document (lib/dbi/subscription.c),
 * without a database. Runs on its own with `meson test dbi-mbs`.
 */

#include "ogs-core.h"
#include "ogs-dbi.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* A subscriber document whose mbs_allowed_session_id array has n entries, entry i of MBS Service ID 0000<i> */
static bson_t *subscriber_with_allowed_sessions(int n)
{
    bson_t *document = bson_new();
    bson_t array, entry;
    char key[16], service_id[16];
    const char *key_string;
    int i;

    bson_append_array_begin(document, OGS_MBS_ALLOWED_SESSION_ID_STRING, -1, &array);
    for (i = 0; i < n; i++) {
        bson_uint32_to_string(i, &key_string, key, sizeof(key));
        snprintf(service_id, sizeof(service_id), "0000%02X", i & 0xff);
        bson_append_document_begin(&array, key_string, -1, &entry);
        BSON_APPEND_UTF8(&entry, OGS_MBS_SERVICE_ID_STRING, service_id);
        BSON_APPEND_UTF8(&entry, OGS_MCC_STRING, "001");
        BSON_APPEND_UTF8(&entry, OGS_MNC_STRING, "01");
        bson_append_document_end(&array, &entry);
    }
    bson_append_array_end(document, &array);
    return document;
}

static int read_allowed_sessions(int n, ogs_subscription_data_t *subscription_data)
{
    bson_t *document = subscriber_with_allowed_sessions(n);
    bson_iter_t iter;

    memset(subscription_data, 0, sizeof(*subscription_data));
    if (bson_iter_init_find(&iter, document, OGS_MBS_ALLOWED_SESSION_ID_STRING))
        ogs_dbi_read_mbs_allowed_session_id(&iter, subscription_data);
    bson_destroy(document);
    return subscription_data->num_of_mbs_allowed_session_id;
}

/* Each entry is read; a subscriber with more entries than the subscription data holds is read up to that room, and
 * the reading goes on */
static void test_allowed_sessions_are_read_up_to_the_room(void)
{
    static ogs_subscription_data_t subscription_data;
    int last = OGS_MAX_NUM_OF_MBS_ALLOWED_SESSION_ID - 1;

    CHECK(read_allowed_sessions(2, &subscription_data) == 2);
    CHECK(!strcmp(subscription_data.mbs_allowed_session_id[1].mbs_service_id, "000001"));
    CHECK(!strcmp(subscription_data.mbs_allowed_session_id[1].mcc, "001"));
    CHECK(!strcmp(subscription_data.mbs_allowed_session_id[1].mnc, "01"));

    CHECK(read_allowed_sessions(OGS_MAX_NUM_OF_MBS_ALLOWED_SESSION_ID, &subscription_data) ==
            OGS_MAX_NUM_OF_MBS_ALLOWED_SESSION_ID);

    CHECK(read_allowed_sessions(OGS_MAX_NUM_OF_MBS_ALLOWED_SESSION_ID + 1, &subscription_data) ==
            OGS_MAX_NUM_OF_MBS_ALLOWED_SESSION_ID);
    CHECK(!strcmp(subscription_data.mbs_allowed_session_id[last].mbs_service_id, "000013"));
    CHECK(!strcmp(subscription_data.mbs_allowed_session_id[last].mnc, "01"));

    CHECK(read_allowed_sessions(255, &subscription_data) == OGS_MAX_NUM_OF_MBS_ALLOWED_SESSION_ID);
}

/* An entry of the array that is not a document is left out, and the entries after it are read */
static void test_an_entry_that_is_not_a_document_is_left_out(void)
{
    static ogs_subscription_data_t subscription_data;
    bson_t *document = bson_new();
    bson_t array, entry;
    bson_iter_t iter;

    bson_append_array_begin(document, OGS_MBS_ALLOWED_SESSION_ID_STRING, -1, &array);
    bson_append_document_begin(&array, "0", -1, &entry);
    BSON_APPEND_UTF8(&entry, OGS_MBS_SERVICE_ID_STRING, "000001");
    bson_append_document_end(&array, &entry);
    BSON_APPEND_INT32(&array, "1", 7);
    bson_append_document_begin(&array, "2", -1, &entry);
    BSON_APPEND_UTF8(&entry, OGS_MBS_SERVICE_ID_STRING, "000003");
    bson_append_document_end(&array, &entry);
    bson_append_array_end(document, &array);

    memset(&subscription_data, 0, sizeof(subscription_data));
    CHECK(bson_iter_init_find(&iter, document, OGS_MBS_ALLOWED_SESSION_ID_STRING));
    ogs_dbi_read_mbs_allowed_session_id(&iter, &subscription_data);
    CHECK(subscription_data.num_of_mbs_allowed_session_id == 2);
    CHECK(!strcmp(subscription_data.mbs_allowed_session_id[0].mbs_service_id, "000001"));
    CHECK(!strcmp(subscription_data.mbs_allowed_session_id[1].mbs_service_id, "000003"));
    bson_destroy(document);
}

int main(void)
{
    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_dbi_domain, "dbi", OGS_LOG_ERROR);

    test_allowed_sessions_are_read_up_to_the_room();
    test_an_entry_that_is_not_a_document_is_left_out();

    printf("dbi-mbs: %d checks, %d failures\n", checks, failures);
    ogs_core_terminate();
    return failures ? 1 : 0;
}
