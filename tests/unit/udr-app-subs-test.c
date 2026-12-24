/*
 * Unit tests of the subscriptions to notification of application data modification that the UDR holds (src/udr/app-subs.c and the
 * message handling of lib/sbi): the resources Application Data Subscriptions and Individual Application Data Subscription of TS 29.519
 * clauses 6.2.13 and 6.2.14, the data types ApplicationDataSubs, DataFilter and ApplicationDataChangeNotif of clauses 6.4.2.10 to
 * 6.4.2.12, and the notification of clause 6.3.4 for the IPTV configuration data. They need no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test udr-app-subs`. A test carries the board case id of
 * the sentence it prepares in its name: the subscription is what the PCF needs for 7f3fde23f542 and 0687bfce040f.
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "iptv-config.h"
#include "app-subs.h"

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

#define MAC_V4(group) "{\"multicastV4Addr\":\"" group "\",\"accStatus\":\"FULLY_ALLOWED\"}"
#define CONFIG(who, extra) "{" who "," extra "\"afAppId\":\"iptv-app\",\"multiAccCtrls\":{\"1\":" MAC_V4("232.1.1.1") "}}"
#define URI_A "http://pcf.example/npcf-callback/v1/a"
#define URI_B "http://pcf.example/npcf-callback/v1/b"

static OpenAPI_application_data_subs_t *subs_of(const char *text)
{
    cJSON *json = cJSON_Parse(text);
    OpenAPI_application_data_subs_t *data = json ? OpenAPI_application_data_subs_parseFromJSON(json) : NULL;

    if (json) cJSON_Delete(json);
    CHECK(data != NULL);
    return data;
}

static OpenAPI_data_filter_t *filter_of(const char *text)
{
    cJSON *json = cJSON_Parse(text);
    OpenAPI_data_filter_t *data = json ? OpenAPI_data_filter_parseFromJSON(json) : NULL;

    if (json) cJSON_Delete(json);
    CHECK(data != NULL);
    return data;
}

static OpenAPI_iptv_config_data_t *config_of(const char *text)
{
    cJSON *json = cJSON_Parse(text);
    OpenAPI_iptv_config_data_t *data = json ? OpenAPI_iptv_config_data_parseFromJSON(json) : NULL;

    if (json) cJSON_Delete(json);
    CHECK(data != NULL);
    return data;
}

static int create(const char *text, udr_app_subs_answer_t *answer)
{
    OpenAPI_application_data_subs_t *data = subs_of(text);

    if (!data) {
        memset(answer, 0, sizeof(*answer));
        return 0;
    }
    udr_app_subs_create(data, answer);
    OpenAPI_application_data_subs_free(data);
    return answer->status;
}

/* The notification URIs of the subscriptions that the change of an IPTV configuration (the texts of the data before and after,
 * NULL for none) matches, in the order of the subscriptions, joined by a space */
static const char *targets_of(const char *before, const char *after)
{
    static char text[512];
    OpenAPI_iptv_config_data_t *b = before ? config_of(before) : NULL, *a = after ? config_of(after) : NULL;
    OpenAPI_list_t *targets = udr_app_subs_iptv_targets(b, a);
    OpenAPI_lnode_t *node;

    text[0] = '\0';
    OpenAPI_list_for_each(targets, node) {
        udr_app_subs_target_t *target = node->data;

        strncat(text, text[0] ? " " : "", sizeof(text) - strlen(text) - 1);
        strncat(text, target->notification_uri, sizeof(text) - strlen(text) - 1);
    }
    udr_app_subs_targets_free(targets);
    if (b) OpenAPI_iptv_config_data_free(b);
    if (a) OpenAPI_iptv_config_data_free(a);
    return text;
}

/* Deletes the subscriptions that the test made */
static void clear_all(void)
{
    udr_app_subs_final();
    udr_app_subs_init();
}

/*
 * TS 29.519 V19.9.0 clause 6.2.13.3.1: “Upon success, a response body containing a representation of each Individual subscription resource shall be returned. The HTTP response shall include a "Location" HTTP header that contains the resource URI of the created resource.”
 * TS 29.519 V19.9.0 clause 6.4.2.10: “URI provided by the NF service consumer indicating where to receive the subscribed notifications from the UDR.”
 * TS 29.519 V19.9.0 clause 6.2.14.3.1: “The individual subscription resource was updated successfully.”
 * TS 29.519 V19.9.0 clause 6.2.14.3.2: “Upon success, an empty response body shall be returned.”
 * A POST creates a subscription (201, its subsId, the data as stored), a GET returns it, a PUT replaces it and a DELETE removes
 * it; the one that does not exist is 404, and a subscription without notificationUri or with a data filter without dataInd is refused.
 */
static void test_7f3fde23f542_a_subscription_is_created_read_replaced_and_deleted(void)
{
    udr_app_subs_answer_t answer;
    OpenAPI_application_data_subs_t *data;
    char *id;

    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, create("{\"notificationUri\":\"" URI_A "\",\"supportedFeatures\":\"1\","
                "\"dataFilters\":[{\"dataInd\":\"IPTV\",\"supis\":[\"imsi-001010000000001\"]}]}", &answer));
    CHECK(answer.id && answer.id[0]);
    CHECK(answer.data && answer.data->notification_uri && !strcmp(answer.data->notification_uri, URI_A));
    CHECK(answer.data && answer.data->data_filters && answer.data->data_filters->count == 1);
    CHECK(answer.data && answer.data->supported_features);
    id = ogs_strdup(answer.id);
    udr_app_subs_answer_clear(&answer);

    udr_app_subs_get(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && !strcmp(answer.data->notification_uri, URI_A));
    udr_app_subs_answer_clear(&answer);

    data = subs_of("{\"notificationUri\":\"" URI_B "\"}");
    udr_app_subs_put(id, data, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && !strcmp(answer.data->notification_uri, URI_B) && !answer.data->data_filters);
    udr_app_subs_answer_clear(&answer);
    udr_app_subs_put("no-such-id", data, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    udr_app_subs_answer_clear(&answer);
    OpenAPI_application_data_subs_free(data);

    udr_app_subs_delete(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, answer.status);
    CHECK(!answer.data && !answer.list);
    udr_app_subs_answer_clear(&answer);
    udr_app_subs_delete(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    udr_app_subs_get(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    ogs_free(id);

    /* refused: no notificationUri (the model of the wire refuses it too, so the data is made by hand), a filter without dataInd,
     * an expiry that is not a date */
    data = subs_of("{\"notificationUri\":\"" URI_A "\",\"dataFilters\":[{\"dataInd\":\"IPTV\"}]}");
    ogs_free(data->notification_uri);
    data->notification_uri = NULL;
    udr_app_subs_create(data, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK(answer.cause && !strcmp(answer.cause, "MANDATORY_IE_MISSING"));
    OpenAPI_application_data_subs_free(data);
    data = subs_of("{\"notificationUri\":\"" URI_A "\",\"dataFilters\":[{\"dataInd\":\"IPTV\"}]}");
    ((OpenAPI_data_filter_t *)((OpenAPI_lnode_t *)data->data_filters->first)->data)->data_ind = OpenAPI_data_ind_NULL;
    udr_app_subs_create(data, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK(answer.cause && !strcmp(answer.cause, "MANDATORY_IE_MISSING"));
    OpenAPI_application_data_subs_free(data);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, create("{\"notificationUri\":\"" URI_A "\",\"expiry\":\"tomorrow\"}", &answer));
    clear_all();
}

/*
 * TS 29.519 V19.9.0 clause 6.4.2.12: “Each element identifies a DNN. When used in subscription procedures, the UDR shall notify only about changes of application data of type "dataInd" that contain at least one of the DNNs included in the array, and match also the filters indicated in the rest of the attributes of DataFilter (if any).”
 * TS 29.519 V19.9.0 clause 6.4.2.12: “Each element identifies a slice. When used in subscription procedures, the UDR shall notify only about changes of application data of type "dataInd" that contain at least one of the S-NSSAIs included in the array, and match also the filters indicated in the rest of the attributes of DataFilter (if any).”
 * TS 29.519 V19.9.0 clause 6.4.2.12: “Each element identifies a group of users. When used in subscription procedures, the UDR shall notify only about changes of application data of type "dataInd" that contain at least one of the Group IDs included in the array, and match also the filters indicated in the rest of the attributes of DataFilter (if any).”
 * TS 29.519 V19.9.0 clause 6.4.2.12: “Each element identifies the user. When used in subscription procedures, the UDR shall notify only about changes of application data of type "dataInd" that contain at least one of the SUPIs included in the array, and match also the filters indicated in the rest of the attributes of DataFilter (if any).”
 * TS 29.519 V19.9.0 clause 6.4.2.10: “Each element identifies a data filter for subscription to data change.notification. If absent, the subscription applies to all data change notification except Traffic Influence data and UE Id Mapping Info data.”
 * A subscription is for the IPTV configurations whose SUPI, group, DNN, S-NSSAI and application are among the values of an entry of
 * its data filters, with all the attributes of the entry given; one without data filters is for all of them, one for another kind of data for none.
 */
static void test_7f3fde23f542_the_data_filters_select_the_iptv_configurations(void)
{
    udr_app_subs_answer_t answer;

    /* 1: the SUPI of a user, 2: a group, 3: a DNN and a slice, 4: all, 5: PFD data, 6: the user and a DNN, 7: the application */
    CHECK_INT(201, create("{\"notificationUri\":\"http://s/1\",\"dataFilters\":[{\"dataInd\":\"IPTV\",\"supis\":[\"imsi-001010000000001\",\"imsi-001010000000002\"]}]}", &answer));
    udr_app_subs_answer_clear(&answer);
    CHECK_INT(201, create("{\"notificationUri\":\"http://s/2\",\"dataFilters\":[{\"dataInd\":\"IPTV\",\"internalGroupIds\":[\"group-1\"]}]}", &answer));
    udr_app_subs_answer_clear(&answer);
    CHECK_INT(201, create("{\"notificationUri\":\"http://s/3\",\"dataFilters\":[{\"dataInd\":\"IPTV\",\"dnns\":[\"iptv\"],\"snssais\":[{\"sst\":1,\"sd\":\"000001\"}]}]}", &answer));
    udr_app_subs_answer_clear(&answer);
    CHECK_INT(201, create("{\"notificationUri\":\"http://s/4\"}", &answer));
    udr_app_subs_answer_clear(&answer);
    CHECK_INT(201, create("{\"notificationUri\":\"http://s/5\",\"dataFilters\":[{\"dataInd\":\"PFD\"}]}", &answer));
    udr_app_subs_answer_clear(&answer);
    CHECK_INT(201, create("{\"notificationUri\":\"http://s/6\",\"dataFilters\":[{\"dataInd\":\"IPTV\",\"supis\":[\"imsi-001010000000001\"],\"dnns\":[\"other\"]}]}", &answer));
    udr_app_subs_answer_clear(&answer);
    CHECK_INT(201, create("{\"notificationUri\":\"http://s/7\",\"dataFilters\":[{\"dataInd\":\"IPTV\",\"appIds\":[\"iptv-app\"]},{\"dataInd\":\"BDT\"}]}", &answer));
    udr_app_subs_answer_clear(&answer);

    /* a configuration of the user: 1, the ones for all, and the one for the application */
    CHECK_STR("http://s/1 http://s/4 http://s/7", targets_of(NULL, CONFIG("\"supi\":\"imsi-001010000000001\"", "")));
    CHECK_STR("http://s/1 http://s/4 http://s/7", targets_of(NULL, CONFIG("\"supi\":\"imsi-001010000000002\"", "")));
    /* a configuration of another user matches no SUPI filter */
    CHECK_STR("http://s/4 http://s/7", targets_of(NULL, CONFIG("\"supi\":\"imsi-001010000000009\"", "")));
    /* a group; a configuration without a DNN is not the one of a filter that names DNNs */
    CHECK_STR("http://s/2 http://s/4 http://s/7", targets_of(NULL, CONFIG("\"interGroupId\":\"group-1\"", "")));
    CHECK_STR("http://s/4 http://s/7", targets_of(NULL, CONFIG("\"interGroupId\":\"group-2\"", "")));
    /* the DNN and the slice both have to be there, in the filter of subscription 3 */
    CHECK_STR("http://s/3 http://s/4 http://s/7", targets_of(NULL, CONFIG("\"interGroupId\":\"group-2\"", "\"dnn\":\"iptv\",\"snssai\":{\"sst\":1,\"sd\":\"000001\"},")));
    CHECK_STR("http://s/4 http://s/7", targets_of(NULL, CONFIG("\"interGroupId\":\"group-2\"", "\"dnn\":\"iptv\",\"snssai\":{\"sst\":1,\"sd\":\"000002\"},")));
    CHECK_STR("http://s/4 http://s/7", targets_of(NULL, CONFIG("\"interGroupId\":\"group-2\"", "\"dnn\":\"iptv\",")));
    /* the SUPI and the DNN of subscription 6 */
    CHECK_STR("http://s/1 http://s/4 http://s/6 http://s/7", targets_of(NULL, CONFIG("\"supi\":\"imsi-001010000000001\"", "\"dnn\":\"other\",")));
    clear_all();
}

/*
 * TS 29.519 V19.9.0 clause 6.4.2.12: “NOTE 2: At application datat changes, subscriptions to changes based on attributes of this table are considered to be matched, and the corresponding notifications are sent, no matter if the matching application data matches the provided values before the change, after the change, or both before and after the change.”
 * TS 29.519 V19.9.0 clause 6.4.2.11: “Identifies the resource in the corresponding data change. For notifying deletion, only resUri shall be provided in the ApplicationDataChangeNotif data type.”
 * TS 29.519 V19.9.0 clause 6.4.2.11: “Only one among those attributes shall be provided in notifying data creation or update and in immediate reports.”
 * A change that moves a configuration from one user to another is notified to the subscriptions of both, a deletion to those that
 * matched the configuration, and its notification has the resUri alone; a creation and an update have the data.
 */
static void test_7f3fde23f542_a_change_is_notified_to_the_subscriptions_that_it_matches_before_or_after(void)
{
    udr_app_subs_answer_t answer;
    OpenAPI_application_data_change_notif_t *notif;
    OpenAPI_iptv_config_data_t *data;

    CHECK_INT(201, create("{\"notificationUri\":\"http://s/1\",\"notifId\":\"n-1\",\"dataFilters\":[{\"dataInd\":\"IPTV\",\"supis\":[\"imsi-001010000000001\"]}]}", &answer));
    udr_app_subs_answer_clear(&answer);
    CHECK_INT(201, create("{\"notificationUri\":\"http://s/2\",\"dataFilters\":[{\"dataInd\":\"IPTV\",\"supis\":[\"imsi-001010000000002\"]}]}", &answer));
    udr_app_subs_answer_clear(&answer);

    CHECK_STR("http://s/1 http://s/2", targets_of(CONFIG("\"supi\":\"imsi-001010000000001\"", ""), CONFIG("\"supi\":\"imsi-001010000000002\"", "")));
    CHECK_STR("http://s/1", targets_of(CONFIG("\"supi\":\"imsi-001010000000001\"", ""), NULL));
    CHECK_STR("http://s/2", targets_of(NULL, CONFIG("\"supi\":\"imsi-001010000000002\"", "")));
    CHECK_STR("", targets_of(NULL, NULL));

    /* the notification of an update has the data and the resUri; the correlation identifier of the subscription is in it */
    data = config_of(CONFIG("\"supi\":\"imsi-001010000000001\"", ""));
    notif = udr_app_subs_iptv_notif(data, "http://udr.example/nudr-dr/v1/application-data/iptvConfigData/c1", "n-1");
    CHECK(notif && notif->iptv_config_data && !notif->iptv_config_data->res_uri);
    CHECK(notif && notif->res_uri && !strcmp(notif->res_uri, "http://udr.example/nudr-dr/v1/application-data/iptvConfigData/c1"));
    CHECK(notif && notif->notif_id && !strcmp(notif->notif_id, "n-1"));
    CHECK(notif && !notif->pfd_data && !notif->bdt_policy_data && !notif->am_influ_data);
    if (notif) OpenAPI_application_data_change_notif_free(notif);
    OpenAPI_iptv_config_data_free(data);

    /* that of a deletion has the resUri alone */
    notif = udr_app_subs_iptv_notif(NULL, "http://udr.example/nudr-dr/v1/application-data/iptvConfigData/c1", NULL);
    CHECK(notif && !notif->iptv_config_data && notif->res_uri && !notif->notif_id);
    if (notif) OpenAPI_application_data_change_notif_free(notif);
    clear_all();
}

/*
 * TS 29.519 V19.9.0 clause 6.2.13.3.2: “If the values of the "dataFilters" entry match the values provided in the "data-filter" query parameter, then the entry is considered to be a match even if it contains further attributes, for which no value was provided in the "data-filter" query parameter.”
 * TS 29.519 V19.9.0 clause 6.2.13.3.2: “The subscription information as request in the request URI query parameter(s) are returned.”
 * A query with a data filter returns the subscriptions that have an entry with its values (and perhaps more); a query without one returns all.
 */
static void test_7f3fde23f542_a_query_returns_the_subscriptions_that_have_the_data_filter(void)
{
    udr_app_subs_answer_t answer;
    OpenAPI_data_filter_t *filter;

    CHECK_INT(201, create("{\"notificationUri\":\"http://s/1\",\"dataFilters\":[{\"dataInd\":\"IPTV\",\"supis\":[\"imsi-001010000000001\"],\"dnns\":[\"iptv\"]}]}", &answer));
    udr_app_subs_answer_clear(&answer);
    CHECK_INT(201, create("{\"notificationUri\":\"http://s/2\",\"dataFilters\":[{\"dataInd\":\"IPTV\",\"supis\":[\"imsi-001010000000002\"]}]}", &answer));
    udr_app_subs_answer_clear(&answer);
    CHECK_INT(201, create("{\"notificationUri\":\"http://s/3\",\"dataFilters\":[{\"dataInd\":\"PFD\"}]}", &answer));
    udr_app_subs_answer_clear(&answer);

    udr_app_subs_query(NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.list && answer.list->count == 3);
    udr_app_subs_answer_clear(&answer);

    filter = filter_of("{\"dataInd\":\"IPTV\",\"supis\":[\"imsi-001010000000001\"]}");
    udr_app_subs_query(filter, &answer);
    CHECK(answer.list && answer.list->count == 1);
    if (answer.list && answer.list->count == 1) {
        OpenAPI_application_data_subs_t *subs = ((OpenAPI_lnode_t *)answer.list->first)->data;

        CHECK_STR("http://s/1", subs->notification_uri);
    }
    udr_app_subs_answer_clear(&answer);
    OpenAPI_data_filter_free(filter);

    filter = filter_of("{\"dataInd\":\"IPTV\"}");
    udr_app_subs_query(filter, &answer);
    CHECK(answer.list && answer.list->count == 2);
    udr_app_subs_answer_clear(&answer);
    OpenAPI_data_filter_free(filter);

    filter = filter_of("{\"dataInd\":\"IPTV\",\"dnns\":[\"other\"]}");
    udr_app_subs_query(filter, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.list && answer.list->count == 0);
    udr_app_subs_answer_clear(&answer);
    OpenAPI_data_filter_free(filter);
    clear_all();
}

/*
 * TS 29.519 V19.9.0 clause 6.4.2.10: “This attribute indicates the expiry time of the subscription.”
 * TS 29.519 V19.9.0 clause 6.4.2.10: “In Subscribe response messages this attribute may be included to confirm a time after which the subscription becomes invalid.”
 * A subscription whose expiry time has passed is gone: it is not notified and cannot be read.
 */
static void test_7f3fde23f542_a_subscription_that_has_expired_is_gone(void)
{
    udr_app_subs_answer_t answer;
    char *id;

    CHECK_INT(201, create("{\"notificationUri\":\"http://s/1\",\"expiry\":\"2000-01-01T00:00:00Z\"}", &answer));
    id = ogs_strdup(answer.id);
    udr_app_subs_answer_clear(&answer);
    CHECK_INT(201, create("{\"notificationUri\":\"http://s/2\",\"expiry\":\"2999-01-01T00:00:00Z\"}", &answer));
    CHECK(answer.data && answer.data->expiry);
    udr_app_subs_answer_clear(&answer);

    CHECK_STR("http://s/2", targets_of(NULL, CONFIG("\"supi\":\"imsi-001010000000001\"", "")));
    udr_app_subs_get(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    ogs_free(id);
    clear_all();
}

/*
 * TS 29.519 V19.9.0 clause 6.3.4: “The POST method shall be used for application data change notification and the URI shall be provided during the subscription procedure.”
 * TS 29.519 V19.9.0 clause 6.3.4: “Notification of application data changes.”
 * TS 29.519 V19.9.0 clause 6.2.13.3.1: “Upon success, a response body containing a representation of each Individual subscription resource shall be returned.”
 * The requests and the responses of the resources and the notification are on the wire: a POST with an ApplicationDataSubs body is
 * read as one by the UDR, its 201 is read by the consumer, the answer of a query is an array, and the notification is a POST to the
 * notificationUri with an array of ApplicationDataChangeNotif as body.
 */
static void test_7f3fde23f542_the_resources_and_the_notification_are_on_the_wire(void)
{
    ogs_sbi_message_t message, parsed;
    ogs_sbi_request_t *request;
    ogs_sbi_response_t *response;
    OpenAPI_application_data_subs_t *subs;
    OpenAPI_application_data_change_notif_t *notif;
    OpenAPI_list_t *list;
    udr_app_subs_answer_t answer;

    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);

    /* POST {apiRoot}/nudr-dr/v1/application-data/subs-to-notify */
    subs = subs_of("{\"notificationUri\":\"" URI_A "\",\"dataFilters\":[{\"dataInd\":\"IPTV\",\"internalGroupIds\":[\"group-1\"]}]}");
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_APPLICATION_DATA;
    message.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_SUBS_TO_NOTIFY;
    message.ApplicationDataSubs = subs;
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    OpenAPI_application_data_subs_free(subs);
    if (!request) return;
    CHECK(request->http.content && strstr(request->http.content, "\"notificationUri\""));
    ogs_sbi_header_free(&request->h);
    memset(&request->h, 0, sizeof(request->h));
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_strdup("/nudr-dr/v1/application-data/subs-to-notify");
    CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
    CHECK_STR("application-data", parsed.h.resource.component[0]);
    CHECK_STR("subs-to-notify", parsed.h.resource.component[1]);
    CHECK(parsed.h.resource.component[2] == NULL);
    CHECK(parsed.ApplicationDataSubs != NULL);
    if (parsed.ApplicationDataSubs) {
        udr_app_subs_create(parsed.ApplicationDataSubs, &answer);
        CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);

        /* the 201 and its reading by the consumer */
        ogs_sbi_message_free(&parsed);
        memset(&message, 0, sizeof(message));
        message.ApplicationDataSubs = answer.data;
        response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_CREATED);
        CHECK(response != NULL);
        if (response) {
            response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
            response->h.uri = ogs_strdup("http://udr.example/nudr-dr/v1/application-data/subs-to-notify");
            CHECK_INT(OGS_OK, ogs_sbi_parse_response(&parsed, response));
            CHECK(parsed.ApplicationDataSubs != NULL);
            CHECK(parsed.ApplicationDataSubs && !strcmp(parsed.ApplicationDataSubs->notification_uri, URI_A));
            ogs_sbi_response_free(response);
        }
        udr_app_subs_answer_clear(&answer);
    }
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    /* the answer of a query is an array */
    udr_app_subs_query(NULL, &answer);
    memset(&message, 0, sizeof(message));
    message.ApplicationDataSubsList = answer.list;
    response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_OK);
    CHECK(response != NULL);
    if (response) {
        CHECK(response->http.content && response->http.content[0] == '[');
        response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
        response->h.uri = ogs_strdup("http://udr.example/nudr-dr/v1/application-data/subs-to-notify");
        CHECK_INT(OGS_OK, ogs_sbi_parse_response(&parsed, response));
        CHECK(parsed.ApplicationDataSubsList && parsed.ApplicationDataSubsList->count == 1);
        ogs_sbi_message_free(&parsed);
        ogs_sbi_response_free(response);
    }
    udr_app_subs_answer_clear(&answer);

    /* the notification: POST {notificationUri} with array(ApplicationDataChangeNotif) */
    notif = udr_app_subs_iptv_notif(NULL, "http://udr.example/nudr-dr/v1/application-data/iptvConfigData/c1", NULL);
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, notif);
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = (char *)URI_A;
    message.ApplicationDataChangeNotifList = list;
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    OpenAPI_list_free(list);
    if (request) {
        CHECK(request->http.content && request->http.content[0] == '[');
        CHECK(request->http.content && strstr(request->http.content, "\"resUri\":\"http://udr.example/nudr-dr/v1/application-data/iptvConfigData/c1\""));
        CHECK(request->http.content && !strstr(request->http.content, "iptvConfigData\":{"));
        ogs_sbi_request_free(request);
    }
    OpenAPI_application_data_change_notif_free(notif);
    clear_all();
}

int main(void)
{
    char dir[] = "/tmp/udr-app-subs-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "udr-app-subs", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/udr.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\nudr:\n  sbi:\n    server:\n      - address: 127.0.0.20\n        port: 7777\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    udr_context_init();
    if (udr_context_parse_config() != OGS_OK) {
        fprintf(stderr, "FAIL: the UDR configuration is not accepted\n");
        return 2;
    }
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);

    test_7f3fde23f542_a_subscription_is_created_read_replaced_and_deleted();
    test_7f3fde23f542_the_data_filters_select_the_iptv_configurations();
    test_7f3fde23f542_a_change_is_notified_to_the_subscriptions_that_it_matches_before_or_after();
    test_7f3fde23f542_a_query_returns_the_subscriptions_that_have_the_data_filter();
    test_7f3fde23f542_a_subscription_that_has_expired_is_gone();
    test_7f3fde23f542_the_resources_and_the_notification_are_on_the_wire();

    ogs_sbi_message_final();
    udr_context_final();
    printf("udr-app-subs: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
