/*
 * Unit test of the Namf_EventExposure service of the AMF (src/amf/namf-evts.c), which the SMF uses to learn that a UE has
 * moved in or out of the Area Of Interest (the MBS service areas of a location dependent or local MBS session, TS 23.247
 * clauses 7.2.4.2 and 7.2.4.3): the Subscribe (POST and PATCH), Unsubscribe (DELETE) and Notify operations for the events
 * PRESENCE_IN_AOI_REPORT and LOCATION_REPORT.
 *
 * The consumer's streams are stand-ins (the handlers are given them, and what they answer is caught by wrapping the sending
 * of responses, ld --wrap); the notifications of the AMF to the consumer are caught the same way, and answered with the
 * status that the test chooses. The UEs are UE contexts of the AMF with a location, as the registration, the service
 * request and the path switch leave them, and the AMF is told that their location changed as those procedures tell it.
 *
 * The AMF serves two Registration Areas: the TACs 1 and 2 (the first), and the TAC 3 (the second).
 *
 * Cases of board 84: f2b787b28880 (the Additional ULI of a UE served by an MBSR), df7fdd4acc3f (the AMF producer of the subscription and notification for the UE moving in or out of an
 * Area Of Interest), 6179cbcf8a36 (all the MBS service areas of a session as Areas Of Interest), 53d6ccf59810,
 * 553684edf290, 9667a8e870c4 (the UE that moves out of the areas, as the AMF reports it), 796bb3472840 (the unsubscription
 * after the handover out of a service area), 839e599f4fa3 (the move inside the NG-RAN node), 935f09030f9e (the
 * registration and the service request that reveal the location).
 *
 * Self-contained (its own main): `meson test amf-evts`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "event.h"
#include "amf-sm.h"
#include "gmm-handler.h"
#include "ngap-handler.h"
#include "namf-evts.h"
#include "namf-handler.h"
#include "metrics.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
    "amf:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.5\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.201:7777\n"
    "  ngap:\n"
    "    server:\n"
    "      - address: 127.0.0.5\n"
    "  guami:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      amf_id:\n"
    "        region: 2\n"
    "        set: 1\n"
    "  tai:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      tac: [1, 2]\n"
    "  plmn_support:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      s_nssai:\n"
    "        - sst: 1\n"
    "  security:\n"
    "    integrity_order : [ NIA2, NIA1, NIA0 ]\n"
    "    ciphering_order : [ NEA0, NEA1, NEA2 ]\n"
    "  network_name:\n"
    "    full: Open5GS\n"
    "    short: Next\n"
    "  amf_name: open5gs-amf-test\n"
    "  time:\n"
    "    t3512:\n"
    "      value: 540\n";

/*
 * The tai list of the configuration is one Registration Area (the AMF sends the TAIs of an entry of served_tai to the UE as
 * its TAI list), so the second one, the TAI 3 alone, is added here.
 */
static void add_second_registration_area(void)
{
    ogs_5gs_tai2_list_t *list2;

    ogs_assert(amf_self()->num_of_served_tai == 1);
    list2 = &amf_self()->served_tai[1].list2;
    list2->type = OGS_TAI2_TYPE;
    list2->num = 1;
    ogs_plmn_id_build(&list2->tai[0].plmn_id, 999, 70, 2);
    list2->tai[0].tac.v = 3;
    amf_self()->num_of_served_tai = 2;
}

static int amf_context_setup(void)
{
    char dir[] = "/tmp/amf-evts-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-evts", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/amf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("amf") != OGS_OK) return OGS_ERROR;
    amf_metrics_init();
    ogs_sbi_context_init(OpenAPI_nf_type_AMF);
    amf_context_init();
    if (ogs_sbi_context_parse_config("amf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (amf_context_parse_config() != OGS_OK) return OGS_ERROR;
    add_second_registration_area();
    return OGS_OK;
}

/* The streams of the consumer: a stream is open until the response is sent on it */
#define NUM_STREAMS 256

typedef struct fake_stream_s {
    ogs_sbi_stream_common_t common;     /* must come first: the SBI code reads the stream as this */
    bool open;
    int status;                         /* of the response, 0 until there is one */
    char *content;
    char *location;
    char *title;                        /* of the ProblemDetails of a failure */
    char *detail;
    char *cause;
} fake_stream_t;

static fake_stream_t streams[NUM_STREAMS];
static int num_streams;

static fake_stream_t *new_stream(void)
{
    fake_stream_t *stream;

    ogs_assert(num_streams < NUM_STREAMS);
    stream = &streams[num_streams];
    memset(stream, 0, sizeof(*stream));
    stream->common.id = ++num_streams;
    stream->common.server = ogs_list_first(&ogs_sbi_self()->server_list);
    ogs_assert(stream->common.server);
    stream->open = true;
    return stream;
}

static void stream_answered(fake_stream_t *stream, int status, const char *content, size_t content_len,
        const char *location, const char *title, const char *detail, const char *cause)
{
    stream->open = false;
    stream->status = status;
    stream->content = NULL;
    if (content) {
        stream->content = ogs_malloc(content_len + 1);
        memcpy(stream->content, content, content_len);
        stream->content[content_len] = '\0';
    }
    stream->location = location ? ogs_strdup(location) : NULL;
    stream->title = title ? ogs_strdup(title) : NULL;
    stream->detail = detail ? ogs_strdup(detail) : NULL;
    stream->cause = cause ? ogs_strdup(cause) : NULL;
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data);

ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream)
{
    return ((fake_stream_t *)stream)->common.id;
}

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    if (id < 1 || id > (ogs_pool_id_t)num_streams || !streams[id - 1].open)
        return NULL;
    return &streams[id - 1];
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    ogs_hash_t *headers = response->http.headers;

    stream_answered((fake_stream_t *)stream, response->status, response->http.content, response->http.content_length,
            headers ? ogs_hash_get(headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING) : NULL, NULL, NULL, NULL);
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)message;
    stream_answered((fake_stream_t *)stream, status, NULL, 0, NULL, title, detail, cause);
    return true;
}

/* The notifications of the AMF to the consumer: caught, and answered with the status the test sets */
#define NUM_NOTIFIED 64
static char *notified[NUM_NOTIFIED];
static char *notified_method[NUM_NOTIFIED];
static char *notified_uri[NUM_NOTIFIED];
static int num_notified;
static int notify_answer = 204;

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    ogs_sbi_response_t *response;

    (void)client;
    if (num_notified < NUM_NOTIFIED) {
        size_t len = request->http.content ? request->http.content_length : 0;
        char *copy = ogs_malloc(len + 1);

        if (len)
            memcpy(copy, request->http.content, len);
        copy[len] = '\0';
        notified[num_notified] = copy;
        notified_method[num_notified] = request->h.method ? ogs_strdup(request->h.method) : NULL;
        notified_uri[num_notified] = request->h.uri ? ogs_strdup(request->h.uri) : NULL;
        num_notified++;
    }
    /* the answer of the consumer reaches the callback as it would from the client */
    response = ogs_sbi_response_new();
    response->status = notify_answer;
    client_cb(OGS_OK, response, data);
    return true;
}

/*
 * What a JSON body holds: the value at a path such as "reportList[0].areaList[1].presenceInfo.presenceState"
 */
static cJSON *jpath(cJSON *root, const char *path)
{
    char *copy = ogs_strdup(path), *save = NULL, *token;
    cJSON *node = root;

    for (token = strtok_r(copy, ".", &save); token && node; token = strtok_r(NULL, ".", &save)) {
        char *bracket = strchr(token, '[');
        int index = -1;

        if (bracket) {
            *bracket = '\0';
            index = atoi(bracket + 1);
        }
        if (*token)
            node = cJSON_GetObjectItemCaseSensitive(node, token);
        if (node && index >= 0)
            node = cJSON_GetArrayItem(node, index);
    }
    ogs_free(copy);
    return node;
}

static const char *jstr(cJSON *root, const char *path)
{
    cJSON *node = jpath(root, path);

    return node && cJSON_IsString(node) ? node->valuestring : NULL;
}

static bool jis(cJSON *root, const char *path, const char *value)
{
    const char *got = jstr(root, path);

    return got && !strcmp(got, value);
}

static int jnum(cJSON *root, const char *path, int missing)
{
    cJSON *node = jpath(root, path);

    return node && cJSON_IsNumber(node) ? node->valueint : missing;
}

static bool jbool(cJSON *root, const char *path, bool missing)
{
    cJSON *node = jpath(root, path);

    return node && cJSON_IsBool(node) ? cJSON_IsTrue(node) : missing;
}

static int jcount(cJSON *root, const char *path)
{
    cJSON *node = jpath(root, path);

    return node && cJSON_IsArray(node) ? cJSON_GetArraySize(node) : 0;
}

static cJSON *body_of(fake_stream_t *stream)
{
    return stream->content ? cJSON_Parse(stream->content) : NULL;
}

static cJSON *notification(int i)
{
    return i < num_notified ? cJSON_Parse(notified[i]) : NULL;
}

/* The texts that fmt() makes live until the end of the run (the cases build the requests once and use them again) */
#define NUM_TEXTS 4096
static char *texts[NUM_TEXTS];
static int num_texts;

static char *fmt(const char *format, ...)
{
    va_list ap;
    char *text;

    ogs_assert(num_texts < NUM_TEXTS);
    va_start(ap, format);
    text = ogs_malloc(4096);
    ogs_assert(text);
    vsnprintf(text, 4096, format, ap);
    va_end(ap);
    texts[num_texts++] = text;
    return text;
}

static void texts_free(void)
{
    while (num_texts > 0)
        ogs_free(texts[--num_texts]);
}

/*
 * The UEs: a UE of the AMF that is registered with a location, in the first TAI (the first Registration Area) unless told
 * otherwise, as the registration leaves it
 */
static amf_gnb_t *gnb;
static uint64_t next_ran_ue_ngap_id;
#define GNB_ID 0x100
#define CELL(n) ((((uint64_t)GNB_ID) << 14) | (n))

static ran_ue_t *ran_ue_of(amf_ue_t *amf_ue)
{
    return ran_ue_find_by_id(amf_ue->ran_ue_id);
}

static void ue_location(amf_ue_t *amf_ue, uint32_t tac, uint64_t cell)
{
    ogs_plmn_id_build(&amf_ue->nr_tai.plmn_id, 999, 70, 2);
    amf_ue->nr_tai.tac.v = tac;
    ogs_plmn_id_build(&amf_ue->nr_cgi.plmn_id, 999, 70, 2);
    amf_ue->nr_cgi.cell_id = cell;
    amf_ue->nr_cgi_gnb_id_length = 22;
    amf_ue->ue_location_timestamp = ogs_time_now();
}

/* The Additional ULI that the NG-RAN node gave with the User Location Information of the UE (the TAI and the cell of the
 * IAB-MT, TS 23.501 V19.9.0 clause 5.35A.6) */
static void ue_additional_uli(amf_ue_t *amf_ue, bool present, uint32_t tac, uint64_t cell)
{
    memset(&amf_ue->additional_uli, 0, sizeof(amf_ue->additional_uli));
    amf_ue->additional_uli.present = present;
    ogs_plmn_id_build(&amf_ue->additional_uli.tai.plmn_id, 999, 70, 2);
    amf_ue->additional_uli.tai.tac.v = tac;
    ogs_plmn_id_build(&amf_ue->additional_uli.cgi.plmn_id, 999, 70, 2);
    amf_ue->additional_uli.cgi.cell_id = cell;
}

static amf_ue_t *add_ue(const char *supi, uint32_t tac, uint64_t cell, const char *pei)
{
    ran_ue_t *ran_ue = ran_ue_add(gnb, ++next_ran_ue_ngap_id);
    amf_ue_t *amf_ue;

    ogs_assert(ran_ue);
    ogs_plmn_id_build(&ran_ue->saved.nr_tai.plmn_id, 999, 70, 2);
    ran_ue->saved.nr_tai.tac.v = tac;
    ogs_plmn_id_build(&ran_ue->saved.nr_cgi.plmn_id, 999, 70, 2);
    ran_ue->saved.nr_cgi.cell_id = cell;
    ran_ue->saved.nr_cgi_gnb_id_length = 22;
    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    amf_ue_set_supi(amf_ue, (char *)supi);
    if (pei)
        amf_ue->pei = ogs_strdup(pei);
    ue_location(amf_ue, tac, cell);
    return amf_ue;
}

/* The UE changes its location (the registration, the service request, the path switch or the handover tell the AMF) */
static void ue_moves(amf_ue_t *amf_ue, uint32_t tac, uint64_t cell)
{
    ue_location(amf_ue, tac, cell);
    amf_evts_ue_location_changed(amf_ue);
}

/* The UE goes CM-IDLE, as when its NG connection is released */
static void ue_goes_idle(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_of(amf_ue);

    ogs_assert(ran_ue);
    amf_ue_deassociate_ran_ue(amf_ue, ran_ue);
}

static void ue_reconnects(amf_ue_t *amf_ue, uint32_t tac, uint64_t cell)
{
    ran_ue_t *ran_ue = ran_ue_add(gnb, ++next_ran_ue_ngap_id);

    ogs_assert(ran_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    ue_moves(amf_ue, tac, cell);
}

static void reset(void)
{
    int i;

    ran_ue_t *ran_ue = NULL, *next = NULL;

    amf_evts_final();
    amf_ue_remove_all();
    ogs_list_for_each_safe(&gnb->ran_ue_list, next, ran_ue)
        ran_ue_remove(ran_ue);
    for (i = 0; i < num_streams; i++) {
        ogs_free(streams[i].content);
        ogs_free(streams[i].location);
        ogs_free(streams[i].title);
        ogs_free(streams[i].detail);
        ogs_free(streams[i].cause);
    }
    memset(streams, 0, sizeof(streams));
    num_streams = 0;
    for (i = 0; i < num_notified; i++) {
        ogs_free(notified[i]);
        ogs_free(notified_method[i]);
        ogs_free(notified_uri[i]);
    }
    num_notified = 0;
    notify_answer = 204;
}

/*
 * The requests of the consumer, as JSON the way it sends them
 */
#define NOTIFY_URI "http://127.0.0.10:7777/notify/1"
#define SUPI1 "imsi-999700000000001"
#define SUPI2 "imsi-999700000000002"

static char *tai_json(uint32_t tac)
{
    return fmt("{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"%06x\"}", tac);
}

/* An AmfEventArea of the TAIs */
static char *area_json(const char *pra_id, uint32_t tac_a, uint32_t tac_b)
{
    char *a = tai_json(tac_a), *b = tac_b ? tai_json(tac_b) : NULL;

    return fmt("{\"presenceInfo\":{\"praId\":\"%s\",\"trackingAreaList\":[%s%s%s]}}", pra_id, a, b ? "," : "", b ? b : "");
}

static char *presence_event(bool immediate, const char *areas, const char *extra)
{
    return fmt("{\"type\":\"PRESENCE_IN_AOI_REPORT\",%s\"areaList\":[%s]%s%s}",
            immediate ? "\"immediateFlag\":true," : "", areas, extra ? "," : "", extra ? extra : "");
}

static char *location_event(bool immediate, const char *filters)
{
    return fmt("{\"type\":\"LOCATION_REPORT\",%s\"locationFilterList\":[%s]}", immediate ? "\"immediateFlag\":true," : "",
            filters ? filters : "");
}

static char *request_json(const char *events, const char *target, const char *options, const char *features)
{
    return fmt("{\"subscription\":{\"eventList\":[%s],\"eventNotifyUri\":\"" NOTIFY_URI "\","
            "\"notifyCorrelationId\":\"corr-1\",\"nfId\":\"4ba2c3c4-6b47-41ef-9d2c-3b1a0e2c8f01\",%s%s%s}%s%s}",
            events, target, options ? ",\"options\":" : "", options ? options : "",
            features ? ",\"supportedFeatures\":" : "", features ? features : "");
}

static fake_stream_t *subscribe(const char *json)
{
    ogs_sbi_message_t message;
    fake_stream_t *stream = new_stream();
    cJSON *root = cJSON_Parse(json);

    CHECK(root != NULL);
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.AmfCreateEventSubscription = root ? OpenAPI_amf_create_event_subscription_parseFromJSON(root) : NULL;
    CHECK(message.AmfCreateEventSubscription != NULL);
    cJSON_Delete(root);
    if (message.AmfCreateEventSubscription) {
        amf_namf_evts_handle_subscribe((ogs_sbi_stream_t *)stream, &message);
        OpenAPI_amf_create_event_subscription_free(message.AmfCreateEventSubscription);
    }
    return stream;
}

/* The identifier of the subscription that the Location header of a 201 names */
static char *subscription_id(fake_stream_t *stream)
{
    char *slash = stream->location ? strrchr(stream->location, '/') : NULL;

    return slash ? ogs_strdup(slash + 1) : NULL;
}

static fake_stream_t *modify(const char *id, const char *patch_json)
{
    ogs_sbi_message_t message;
    fake_stream_t *stream = new_stream();
    cJSON *array = cJSON_Parse(patch_json), *item;

    CHECK(array != NULL);
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_PATCH;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS;
    message.h.resource.component[1] = (char *)id;
    message.PatchItemList = OpenAPI_list_create();
    cJSON_ArrayForEach(item, array)
        OpenAPI_list_add(message.PatchItemList, OpenAPI_patch_item_parseFromJSON(item));
    cJSON_Delete(array);
    amf_namf_evts_handle_modify((ogs_sbi_stream_t *)stream, &message);
    {
        OpenAPI_lnode_t *node;

        OpenAPI_list_for_each(message.PatchItemList, node)
            OpenAPI_patch_item_free(node->data);
        OpenAPI_list_free(message.PatchItemList);
    }
    return stream;
}

static fake_stream_t *unsubscribe(const char *id)
{
    ogs_sbi_message_t message;
    fake_stream_t *stream = new_stream();

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_DELETE;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS;
    message.h.resource.component[1] = (char *)id;
    amf_namf_evts_handle_unsubscribe((ogs_sbi_stream_t *)stream, &message);
    return stream;
}

/* A request of the consumer as the SBI server hands it to the state machine of the AMF */
static fake_stream_t *consumer_sends(const char *method, const char *path, const char *content_type, const char *body)
{
    fake_stream_t *stream = new_stream();
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    amf_event_t e;
    ogs_fsm_t fsm;

    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_msprintf("/namf-evts/v1%s", path);
    if (body) {
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, content_type);
    }
    memset(&e, 0, sizeof(e));
    memset(&fsm, 0, sizeof(fsm));
    e.h.id = OGS_EVENT_SBI_SERVER;
    e.h.sbi.request = request;
    e.h.sbi.data = OGS_UINT_TO_POINTER(stream->common.id);
    amf_state_operational(&fsm, &e);
    ogs_sbi_request_free(request);
    return stream;
}

static bool problem(fake_stream_t *stream, int status, const char *cause)
{
    return stream->status == status && stream->cause && !strcmp(stream->cause, cause);
}

/* The notification that the AMF sent: a POST to the notification URI of the subscription with the correlation ID */
static bool is_notification(int i, const char *correlation_id)
{
    cJSON *root = notification(i);
    bool ok = root && notified_method[i] && !strcmp(notified_method[i], "POST") && notified_uri[i] &&
        !strcmp(notified_uri[i], NOTIFY_URI) && jis(root, "notifyCorrelationId", correlation_id);

    cJSON_Delete(root);
    return ok;
}

#define SUBSCRIBED "\"supi\":\"" SUPI1 "\""
#define CONTINUOUS "{\"trigger\":\"CONTINUOUS\",\"maxReports\":10}"

/* The UE CONTEXT RELEASE COMPLETE of \p ran_ue, with the location of the UE \p age seconds ago */
static void release_complete(ran_ue_t *ran_ue, uint32_t tac, uint64_t cell, int age)
{
    ogs_ngap_message_t pdu;
    NGAP_UEContextReleaseComplete_t *message = ogs_calloc(1, sizeof(*message));
    NGAP_UEContextReleaseComplete_IEs_t *ie = NULL;
    NGAP_UserLocationInformationNR_t *nr = ogs_calloc(1, sizeof(*nr));
    ogs_nr_cgi_t cgi;
    ogs_5gs_tai_t tai;

    memset(&cgi, 0, sizeof(cgi));
    ogs_plmn_id_build(&cgi.plmn_id, 999, 70, 2);
    cgi.cell_id = cell;
    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&tai.plmn_id, 999, 70, 2);
    tai.tac.v = tac;
    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome = ogs_calloc(1, sizeof(NGAP_SuccessfulOutcome_t));
    pdu.choice.successfulOutcome->procedureCode = NGAP_ProcedureCode_id_UEContextRelease;
    pdu.choice.successfulOutcome->value.present = NGAP_SuccessfulOutcome__value_PR_UEContextReleaseComplete;
    pdu.choice.successfulOutcome->value.choice.UEContextReleaseComplete = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_UEContextReleaseComplete);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->value.present = NGAP_UEContextReleaseComplete_IEs__value_PR_AMF_UE_NGAP_ID;
    ie->value.choice.AMF_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_AMF_UE_NGAP_ID_t));
    asn_uint642INTEGER(ie->value.choice.AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_UserLocationInformation;
    ie->value.present = NGAP_UEContextReleaseComplete_IEs__value_PR_UserLocationInformation;
    ie->value.choice.UserLocationInformation = ogs_calloc(1, sizeof(NGAP_UserLocationInformation_t));
    ie->value.choice.UserLocationInformation->present = NGAP_UserLocationInformation_PR_userLocationInformationNR;
    ie->value.choice.UserLocationInformation->choice.userLocationInformationNR = nr;
    nr->nR_CGI = ogs_calloc(1, sizeof(*nr->nR_CGI));
    ogs_ngap_nr_cgi_to_ASN(&cgi, nr->nR_CGI);
    nr->tAI = ogs_calloc(1, sizeof(*nr->tAI));
    ogs_ngap_5gs_tai_to_ASN(&tai, nr->tAI);
    if (age) {
        uint32_t seconds = htobe32(ogs_time_ntp32_now() - age);

        nr->timeStamp = ogs_calloc(1, sizeof(*nr->timeStamp));
        ogs_asn_buffer_to_OCTET_STRING(&seconds, sizeof(seconds), nr->timeStamp);
    }

    ngap_handle_ue_context_release_complete(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

/*
 * The presence of a UE in an Area Of Interest of the TAI 1, as the Subscribe operation reports it at once
 */

/*
 * TS 29.518 V19.8.0 clause 5.3.2.2.2: “On success, the request is accepted, the AMF shall include a HTTP Location header to
 * provide the location of a newly created resource (subscription) together with the status code 201 indicating the
 * requested resource is created in the response message.”
 *
 * TS 29.518 V19.8.0 clause 5.3.2.2.2: “If the NF Service Consumer has included the immediateFlag with value as "true" in
 * the event subscription, the AMF shall include the current status of the events subscribed, if available”
 */
static void test_df7fdd4acc3f_subscribe_answers_201_with_the_location_and_the_immediate_presence(void)
{
    fake_stream_t *stream;
    cJSON *body;
    char *id;

    reset();
    add_ue(SUPI1, 1, CELL(5), NULL);

    stream = subscribe(request_json(presence_event(true, area_json("area-1", 1, 0), NULL), SUBSCRIBED, CONTINUOUS,
                "\"108\""));
    CHECK(stream->status == 201);
    CHECK(stream->location && strstr(stream->location, "/namf-evts/v1/subscriptions/") != NULL);
    id = subscription_id(stream);
    CHECK(id && *id);
    body = body_of(stream);
    CHECK(body != NULL);
    /* the subscription as accepted, its identifier as the absolute URI of the resource, the features that both support */
    CHECK(jis(body, "subscriptionId", stream->location));
    CHECK(jis(body, "subscription.eventNotifyUri", NOTIFY_URI));
    CHECK(jis(body, "subscription.eventList[0].type", "PRESENCE_IN_AOI_REPORT"));
    CHECK(jis(body, "supportedFeatures", "108"));
    /* the current presence of the UE, in the response */
    CHECK(jcount(body, "reportList") == 1);
    CHECK(jis(body, "reportList[0].type", "PRESENCE_IN_AOI_REPORT"));
    CHECK(jis(body, "reportList[0].supi", SUPI1));
    CHECK(jis(body, "reportList[0].areaList[0].presenceInfo.praId", "area-1"));
    CHECK(jis(body, "reportList[0].areaList[0].presenceInfo.presenceState", "IN_AREA"));
    CHECK(jbool(body, "reportList[0].state.active", false));
    CHECK(jstr(body, "reportList[0].timeStamp") != NULL);
    /* nothing else is notified: the report is in the response */
    CHECK(num_notified == 0);
    CHECK(amf_evts_num_of_subscriptions() == 1);
    cJSON_Delete(body);
    ogs_free(id);
}

/*
 * TS 29.518 V19.8.0 clause 5.3.1.2: “In subsequent notifications, the AMF shall only report the UE(s) whose presence status
 * has changed compared to the previous notification sent by the AMF.”
 *
 * TS 29.518 V19.8.0 clause 5.3.2.4.1: “The AMF shall use the HTTP method POST, using the notification URI received in the
 * subscription creation as specified in clause 5.3.2.2.2”
 */
static void test_df7fdd4acc3f_the_ue_moving_out_and_in_of_the_area_of_interest_is_notified(void)
{
    amf_ue_t *ue;
    cJSON *root;

    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    CHECK(subscribe(request_json(presence_event(true, area_json("area-1", 1, 0), NULL), SUBSCRIBED, CONTINUOUS, NULL))
            ->status == 201);
    CHECK(num_notified == 0);

    /* a move inside the area changes nothing: no notification */
    ue_moves(ue, 1, CELL(6));
    CHECK(num_notified == 0);

    /* the move out: the TAI 3 is outside the area, the UE is CM-CONNECTED */
    ue_moves(ue, 3, CELL(7));
    CHECK(num_notified == 1);
    CHECK(is_notification(0, "corr-1"));
    root = notification(0);
    CHECK(jcount(root, "reportList") == 1);
    CHECK(jis(root, "reportList[0].type", "PRESENCE_IN_AOI_REPORT"));
    CHECK(jis(root, "reportList[0].supi", SUPI1));
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.praId", "area-1"));
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.presenceState", "OUT_OF_AREA"));
    CHECK(jbool(root, "reportList[0].state.active", false));
    cJSON_Delete(root);

    /* another move out of the area is no change */
    ue_moves(ue, 2, CELL(8));
    CHECK(num_notified == 1);

    /* and back in */
    ue_moves(ue, 1, CELL(9));
    CHECK(num_notified == 2);
    root = notification(1);
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.presenceState", "IN_AREA"));
    cJSON_Delete(root);
}

/*
 * TS 29.518 V19.8.0 clause 5.3.1.2: “Otherwise, if the immediateFlag is not set or if the AMF cannot determine the current
 * UE presence state in the AoI at the time of the subscription, the AMF sends a subsequent notification with the requested
 * information as soon as the AMF can determine the current UE presence state in the AoI.”
 */
static void test_df7fdd4acc3f_without_the_immediate_flag_the_first_report_is_a_notification(void)
{
    fake_stream_t *stream;
    cJSON *body, *root;
    amf_ue_t *ue;

    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);

    stream = subscribe(request_json(presence_event(false, area_json("area-1", 1, 0), NULL), SUBSCRIBED, CONTINUOUS,
                NULL));
    CHECK(stream->status == 201);
    body = body_of(stream);
    CHECK(body && jpath(body, "reportList") == NULL);
    cJSON_Delete(body);
    /* the notification follows the response */
    CHECK(num_notified == 1);
    root = notification(0);
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.presenceState", "IN_AREA"));
    cJSON_Delete(root);

    /* a UE whose presence cannot be determined (the UE is CM-IDLE in a Registration Area that holds a part of the area) is
     * reported when it can be: the UE reconnects in the TAI 3, outside the area */
    reset();
    ue = add_ue(SUPI1, 2, CELL(5), NULL);
    ue_goes_idle(ue);
    stream = subscribe(request_json(presence_event(true, area_json("area-1", 1, 0), NULL), SUBSCRIBED, CONTINUOUS,
                NULL));
    CHECK(stream->status == 201);
    body = body_of(stream);
    CHECK(body && jpath(body, "reportList") == NULL);
    cJSON_Delete(body);
    CHECK(num_notified == 0);
    ue_reconnects(ue, 3, CELL(7));
    CHECK(num_notified == 1);
    root = notification(0);
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.presenceState", "OUT_OF_AREA"));
    cJSON_Delete(root);
}

/*
 * TS 23.502 V19.10.0 clause D.1: “if the UE is inside the Area Of Interest service area and if the UE is in CM-CONNECTED
 * state; or”
 *
 * TS 23.502 V19.10.0 clause D.1: “if the UE is inside a Registration Area which is contained within the Area Of Interest.”
 *
 * TS 23.502 V19.10.0 clause D.1: “if UE is inside a Registration Area which does not contain any part of Area Of Interest.”
 *
 * TS 23.502 V19.10.0 clause D.1: “if the Parameter Type with value "Adjust AoI based on RA" is included and the UE is
 * inside a Registration Area which contains at least one Tracking Area that is contained within the Area Of Interest; or”
 *
 * TS 23.502 V19.10.0 clause D.1: “if none of above conditions for IN or OUT is met.”
 *
 * One case: the UE of the TAC \p tac, CM-IDLE or not, and the presence that the subscription to the area reports at once
 * (none when the AMF cannot tell).
 */
static void presence_of(const char *areas, const char *extra, uint32_t tac, bool idle, const char *expected, int line)
{
    amf_ue_t *ue;
    fake_stream_t *stream;
    cJSON *body;
    const char *state;

    reset();
    ue = add_ue(SUPI1, tac, CELL(5), NULL);
    if (idle)
        ue_goes_idle(ue);
    stream = subscribe(request_json(presence_event(true, areas, extra), SUBSCRIBED, CONTINUOUS, NULL));
    CHECK(stream->status == 201);
    body = body_of(stream);
    state = body ? jstr(body, "reportList[0].areaList[0].presenceInfo.presenceState") : NULL;
    checks++;
    if (expected ? !(state && !strcmp(state, expected)) : state != NULL) {
        failures++;
        fprintf(stderr, "FAIL %s:%d: TAC %u %s expected %s got %s\n", __FILE__, line, tac, idle ? "idle" : "connected",
                expected ? expected : "no report", state ? state : "no report");
    }
    cJSON_Delete(body);
}

static void test_df7fdd4acc3f_the_presence_of_an_ue_follows_the_registration_area(void)
{
    /* the area is the TAI 1; the first Registration Area has the TACs 1 and 2, the second the TAC 3 */
    char *tai1 = area_json("a", 1, 0), *tai12 = area_json("a", 1, 2);

    presence_of(tai1, NULL, 1, false, "IN_AREA", __LINE__);
    presence_of(tai1, NULL, 2, false, "OUT_OF_AREA", __LINE__);
    presence_of(tai1, NULL, 3, false, "OUT_OF_AREA", __LINE__);
    presence_of(tai1, NULL, 3, true, "OUT_OF_AREA", __LINE__);
    /* inside the area but CM-IDLE, or in a Registration Area that holds a part of the area: not known */
    presence_of(tai1, NULL, 1, true, NULL, __LINE__);
    presence_of(tai1, NULL, 2, true, NULL, __LINE__);
    /* the Registration Area is contained within the area */
    presence_of(tai12, NULL, 2, true, "IN_AREA", __LINE__);
    presence_of(tai12, NULL, 1, true, "IN_AREA", __LINE__);
    presence_of(tai12, NULL, 3, true, "OUT_OF_AREA", __LINE__);
    /* the area adjusted to the Registration Area */
    presence_of(tai1, "\"adjustAoIOnRa\":true", 2, true, "IN_AREA", __LINE__);
    presence_of(tai1, "\"adjustAoIOnRa\":true", 2, false, "IN_AREA", __LINE__);
    presence_of(tai1, "\"adjustAoIOnRa\":true", 3, false, "OUT_OF_AREA", __LINE__);
}

/*
 * TS 23.502 V19.10.0 clause D.1: “In the case the UE is served by a MBSR, the AMF may consider the additional ULI provided by
 * the NG-RAN node (as defined in clause 5.35A.6 of TS 23.501 [2]) when determining the UE presence in Area of Interest.”
 *
 * TS 23.501 V19.9.0 clause 5.35A.6: “The 'Additional ULI' is the ULI of the IAB-UE.”
 *
 * TS 23.502 V19.10.0 clause D.1: “if the UE is inside the Area Of Interest service area and if the UE is in CM-CONNECTED
 * state; or”
 *
 * The UE is served by a cell of an MBSR, which is the TAC 3 and a cell that no area has; the IAB-MT of the MBSR is in the
 * TAC 1 and the cell 5, as the Additional ULI tells.
 */
static void presence_with_additional_uli(const char *areas, bool additional, uint32_t additional_tac, uint64_t additional_cell,
        uint64_t cell, const char *expected, int line)
{
    amf_ue_t *ue;
    fake_stream_t *stream;
    cJSON *body;
    const char *state;

    reset();
    ue = add_ue(SUPI1, 3, cell, NULL);
    ue_additional_uli(ue, additional, additional_tac, additional_cell);
    stream = subscribe(request_json(presence_event(true, areas, NULL), SUBSCRIBED, CONTINUOUS, NULL));
    CHECK(stream->status == 201);
    body = body_of(stream);
    state = body ? jstr(body, "reportList[0].areaList[0].presenceInfo.presenceState") : NULL;
    checks++;
    if (!(state && !strcmp(state, expected))) {
        failures++;
        fprintf(stderr, "FAIL %s:%d: expected %s got %s\n", __FILE__, line, expected, state ? state : "no report");
    }
    cJSON_Delete(body);
}

static void test_f2b787b28880_the_additional_uli_is_considered_for_the_presence_in_the_area_of_interest(void)
{
    char *tai1 = area_json("a", 1, 0);
    char *cells = fmt("{\"presenceInfo\":{\"praId\":\"cells\",\"ncgiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},"
            "\"nrCellId\":\"%09llx\"}]}}", (unsigned long long)CELL(5));
    amf_ue_t *ue;
    fake_stream_t *stream;
    cJSON *body, *root;

    /* the AMF considers it unless it is configured not to */
    CHECK(amf_self()->mbsr.additional_uli);

    /* the TAI of the area: only the Additional ULI is inside */
    presence_with_additional_uli(tai1, false, 0, 0, CELL(9), "OUT_OF_AREA", __LINE__);
    presence_with_additional_uli(tai1, true, 1, CELL(7), CELL(9), "IN_AREA", __LINE__);
    presence_with_additional_uli(tai1, true, 2, CELL(7), CELL(9), "OUT_OF_AREA", __LINE__);
    /* the cell of the area: only the cell of the Additional ULI is it */
    presence_with_additional_uli(cells, true, 2, CELL(5), CELL(9), "IN_AREA", __LINE__);
    presence_with_additional_uli(cells, true, 2, CELL(6), CELL(9), "OUT_OF_AREA", __LINE__);
    presence_with_additional_uli(cells, false, 2, CELL(5), CELL(9), "OUT_OF_AREA", __LINE__);

    /* the AMF is configured not to consider it */
    amf_self()->mbsr.additional_uli = false;
    presence_with_additional_uli(tai1, true, 1, CELL(7), CELL(9), "OUT_OF_AREA", __LINE__);
    presence_with_additional_uli(cells, true, 2, CELL(5), CELL(9), "OUT_OF_AREA", __LINE__);
    amf_self()->mbsr.additional_uli = true;

    /* the MBSR moves: the Additional ULI of the N2 message makes the UE move in, and its absence out of the area */
    reset();
    ue = add_ue(SUPI1, 3, CELL(9), NULL);
    stream = subscribe(request_json(presence_event(true, tai1, NULL), SUBSCRIBED, CONTINUOUS, NULL));
    body = body_of(stream);
    CHECK(jis(body, "reportList[0].areaList[0].presenceInfo.presenceState", "OUT_OF_AREA"));
    cJSON_Delete(body);
    ue_additional_uli(ue, true, 1, CELL(7));
    amf_evts_ue_location_changed(ue);
    CHECK(num_notified == 1);
    root = notification(0);
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.presenceState", "IN_AREA"));
    cJSON_Delete(root);
    ue_additional_uli(ue, false, 0, 0);
    amf_evts_ue_location_changed(ue);
    CHECK(num_notified == 2);
    root = notification(1);
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.presenceState", "OUT_OF_AREA"));
    cJSON_Delete(root);
}

/*
 * TS 29.518 V19.8.0 clause 5.3.2.2.2: “If the subscription creation request targets a specific UE and this UE is not served
 * by the AMF (i.e. it is not known to the AMF), the AMF shall reject the request with a 403 Forbidden response and the
 * application error "UE_NOT_SERVED_BY_AMF"”
 */
static void test_df7fdd4acc3f_a_subscription_that_the_amf_cannot_serve_is_refused(void)
{
    char *event;
    fake_stream_t *stream;
    cJSON *body;

    reset();
    add_ue(SUPI1, 1, CELL(5), "imeisv-4370816125816151");
    event = presence_event(true, area_json("area-1", 1, 0), NULL);

    stream = subscribe(request_json(event, "\"supi\":\"" SUPI2 "\"", CONTINUOUS, NULL));
    CHECK(problem(stream, 403, "UE_NOT_SERVED_BY_AMF"));
    /* the AMF keeps no GPSI of a UE */
    stream = subscribe(request_json(event, "\"gpsi\":\"msisdn-41227175000\"", CONTINUOUS, NULL));
    CHECK(problem(stream, 403, "UE_NOT_SERVED_BY_AMF"));
    /* a group of UEs: the AMF knows no group */
    stream = subscribe(request_json(event, "\"groupId\":\"group-1\"", CONTINUOUS, NULL));
    CHECK(problem(stream, 403, "UNSPECIFIED"));
    /* the periodic trigger is not offered */
    stream = subscribe(request_json(event, SUBSCRIBED, "{\"trigger\":\"PERIODIC\",\"repPeriod\":30}", NULL));
    CHECK(problem(stream, 403, "UNSPECIFIED"));
    /* two targets, and none */
    stream = subscribe(request_json(event, SUBSCRIBED ",\"groupId\":\"group-1\"", CONTINUOUS, NULL));
    CHECK(stream->status == 400);
    stream = subscribe(request_json(event, "\"nfId\":\"4ba2c3c4-6b47-41ef-9d2c-3b1a0e2c8f01\"", CONTINUOUS, NULL));
    CHECK(stream->status == 400);
    CHECK(amf_evts_num_of_subscriptions() == 0);

    /* the UE known by its PEI is served */
    stream = subscribe(request_json(event, "\"pei\":\"imeisv-4370816125816151\"", CONTINUOUS, NULL));
    CHECK(stream->status == 201);
    CHECK(amf_evts_num_of_subscriptions() == 1);

    /* an event that the AMF does not support is not subscribed, and when none is left the request is refused with 501 */
    reset();
    add_ue(SUPI1, 1, CELL(5), NULL);
    stream = subscribe(request_json("{\"type\":\"CONNECTIVITY_STATE_REPORT\"}", SUBSCRIBED, CONTINUOUS, NULL));
    CHECK(problem(stream, 501, "UNSUPPORTED_EVENT_TYPE"));
    stream = subscribe(request_json(fmt("{\"type\":\"CONNECTIVITY_STATE_REPORT\"},%s", event), SUBSCRIBED, CONTINUOUS,
                NULL));
    CHECK(stream->status == 201);
    body = body_of(stream);
    CHECK(jcount(body, "subscription.eventList") == 1);
    CHECK(jis(body, "subscription.eventList[0].type", "PRESENCE_IN_AOI_REPORT"));
    cJSON_Delete(body);
}

/*
 * TS 29.518 V19.8.0 clause 5.3.1.2: “when the event subscription is targeting any UE, the AMF shall only report the UEs
 * that are "IN" the Area of Interest (AOI); if no UE is currently "IN" the Area of Interest (AOI), the AMF shall generate a
 * report only including the AnyUe indication (without any UE ID) and the subscribed AOI with the presence status set to
 * "IN".”
 */
static void test_df7fdd4acc3f_any_ue_reports_the_ues_in_the_area_or_the_anyue_indication(void)
{
    fake_stream_t *stream;
    cJSON *body, *root;
    amf_ue_t *a, *b;

    reset();
    /* no UE is IN the area: a report with the AnyUe indication and the area IN, and no UE ID */
    add_ue(SUPI2, 3, CELL(5), NULL);
    stream = subscribe(request_json(presence_event(true, area_json("area-1", 1, 0), NULL), "\"anyUE\":true", CONTINUOUS,
                NULL));
    CHECK(stream->status == 201);
    body = body_of(stream);
    CHECK(jcount(body, "reportList") == 1);
    CHECK(jbool(body, "reportList[0].anyUe", false));
    CHECK(jpath(body, "reportList[0].supi") == NULL);
    CHECK(jis(body, "reportList[0].areaList[0].presenceInfo.presenceState", "IN_AREA"));
    cJSON_Delete(body);

    /* the UEs that are IN are reported, the others are not */
    reset();
    a = add_ue(SUPI1, 1, CELL(5), NULL);
    b = add_ue(SUPI2, 3, CELL(6), NULL);
    stream = subscribe(request_json(presence_event(true, area_json("area-1", 1, 0), NULL), "\"anyUE\":true", CONTINUOUS,
                NULL));
    CHECK(stream->status == 201);
    body = body_of(stream);
    CHECK(jcount(body, "reportList") == 1);
    CHECK(jis(body, "reportList[0].supi", SUPI1));
    CHECK(jpath(body, "reportList[0].anyUe") == NULL);
    cJSON_Delete(body);

    /* afterwards the UEs whose presence changes: the second enters, the first leaves */
    ue_moves(b, 2, CELL(7));            /* still OUT (CM-CONNECTED outside the area): no change */
    CHECK(num_notified == 0);
    ue_moves(b, 1, CELL(7));
    CHECK(num_notified == 1);
    root = notification(0);
    CHECK(jcount(root, "reportList") == 1);
    CHECK(jis(root, "reportList[0].supi", SUPI2));
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.presenceState", "IN_AREA"));
    cJSON_Delete(root);
    ue_moves(a, 3, CELL(8));
    CHECK(num_notified == 2);
    root = notification(1);
    CHECK(jis(root, "reportList[0].supi", SUPI1));
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.presenceState", "OUT_OF_AREA"));
    cJSON_Delete(root);
}

/*
 * TS 23.247 V19.3.0 clause 7.2.4.2.1: “The SMF supplies all MBS service areas of the location dependent MBS session as Area
 * Of Interest.”
 *
 * TS 29.518 V19.8.0 clause 6.2.6.2.5: “When present, this IE represents the specified Area(s) of Interest the UE is
 * currently IN / OUT / UNKNOWN.”
 */
static void test_6179cbcf8a36_all_the_service_areas_are_areas_of_interest(void)
{
    char *areas;
    fake_stream_t *stream;
    cJSON *body;
    amf_ue_t *ue;

    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    areas = fmt("%s,%s", area_json("sa-1", 1, 0), area_json("sa-2", 3, 0));
    stream = subscribe(request_json(presence_event(true, areas, NULL), SUBSCRIBED, CONTINUOUS, NULL));
    CHECK(stream->status == 201);
    body = body_of(stream);
    CHECK(jcount(body, "reportList[0].areaList") == 2);
    CHECK(jis(body, "reportList[0].areaList[0].presenceInfo.praId", "sa-1"));
    CHECK(jis(body, "reportList[0].areaList[0].presenceInfo.presenceState", "IN_AREA"));
    CHECK(jis(body, "reportList[0].areaList[1].presenceInfo.praId", "sa-2"));
    CHECK(jis(body, "reportList[0].areaList[1].presenceInfo.presenceState", "OUT_OF_AREA"));
    cJSON_Delete(body);

    /* the UE moves from the first service area to the second: one notification that names both */
    ue_moves(ue, 3, CELL(7));
    CHECK(num_notified == 1);
    body = notification(0);
    CHECK(jis(body, "reportList[0].areaList[0].presenceInfo.presenceState", "OUT_OF_AREA"));
    CHECK(jis(body, "reportList[0].areaList[1].presenceInfo.presenceState", "IN_AREA"));
    cJSON_Delete(body);
}

/*
 * TS 29.518 V19.8.0 clause 6.2.6.2.3: “Map of PRA Information, the "praId" attribute within the PresenceInfo data type shall
 * also be the key of the map.”
 *
 * TS 29.518 V19.8.0 clause 6.2.8: “Support of this feature implies support of map type presenceInfoList during subscription
 * creation”
 */
static void test_6179cbcf8a36_the_pra_map_of_the_mpra_feature(void)
{
    fake_stream_t *stream;
    cJSON *body;
    char *event = fmt("{\"type\":\"PRESENCE_IN_AOI_REPORT\",\"immediateFlag\":true,\"presenceInfoList\":{"
            "\"sa-1\":{\"praId\":\"sa-1\",\"trackingAreaList\":[%s]},"
            "\"sa-2\":{\"praId\":\"sa-2\",\"trackingAreaList\":[%s]}}}", tai_json(1), tai_json(3));

    reset();
    add_ue(SUPI1, 3, CELL(5), NULL);
    stream = subscribe(request_json(event, SUBSCRIBED, CONTINUOUS, "\"100\""));
    CHECK(stream->status == 201);
    body = body_of(stream);
    CHECK(jis(body, "supportedFeatures", "100"));
    CHECK(jcount(body, "reportList[0].areaList") == 2);
    CHECK(jis(body, "reportList[0].areaList[0].presenceInfo.praId", "sa-1"));
    CHECK(jis(body, "reportList[0].areaList[0].presenceInfo.presenceState", "OUT_OF_AREA"));
    CHECK(jis(body, "reportList[0].areaList[1].presenceInfo.praId", "sa-2"));
    CHECK(jis(body, "reportList[0].areaList[1].presenceInfo.presenceState", "IN_AREA"));
    CHECK(jpath(body, "subscription.eventList[0].presenceInfoList.sa-1") != NULL);
    cJSON_Delete(body);

    /* a feature that the AMF does not support is not in the response */
    reset();
    add_ue(SUPI1, 3, CELL(5), NULL);
    stream = subscribe(request_json(event, SUBSCRIBED, CONTINUOUS, "\"fffffff\""));
    CHECK(stream->status == 201);
    body = body_of(stream);
    CHECK(jis(body, "supportedFeatures", "108"));
    cJSON_Delete(body);
}

/*
 * The UE that moves out of the service areas, as the AMF reports it to the SMF (TS 23.247 V19.3.0 clauses 7.2.4.2.3,
 * 7.2.4.2.6 and 7.2.4.3.3: the SMF learns that the UE is outside all the areas).
 *
 * TS 29.518 V19.8.0 clause 5.3.1.2: “In subsequent notifications, the AMF shall only report the UE(s) whose presence status
 * has changed compared to the previous notification sent by the AMF.”
 */
static void test_53d6ccf59810_553684edf290_9667a8e870c4_the_ue_that_moves_out_of_all_areas_is_reported_out_of_each(void)
{
    amf_ue_t *ue;
    char *areas;
    cJSON *root;

    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    areas = fmt("%s,%s", area_json("sa-1", 1, 0), area_json("sa-2", 3, 0));
    CHECK(subscribe(request_json(presence_event(true, areas, NULL), SUBSCRIBED, CONTINUOUS, NULL))->status == 201);

    /* the TAI 2 is in none of the areas, and the UE is CM-CONNECTED: OUT of both */
    ue_moves(ue, 2, CELL(5));
    CHECK(num_notified == 1);
    root = notification(0);
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.presenceState", "OUT_OF_AREA"));
    CHECK(jis(root, "reportList[0].areaList[1].presenceInfo.presenceState", "OUT_OF_AREA"));
    cJSON_Delete(root);

    /* it enters the second area: the report names that one IN */
    ue_moves(ue, 3, CELL(6));
    CHECK(num_notified == 2);
    root = notification(1);
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.presenceState", "OUT_OF_AREA"));
    CHECK(jis(root, "reportList[0].areaList[1].presenceInfo.presenceState", "IN_AREA"));
    cJSON_Delete(root);
}

/*
 * TS 23.247 V19.3.0 clause 7.2.4.3.5: “When the UE is removed from the local MBS session, the SMF also unsubscribes to the
 * AMF from the notifications about the "UE moving in or out of a subscribed "Area Of Interest"" event.”
 *
 * TS 29.518 V19.8.0 clause 5.3.2.3.1: “On success, the request is accepted, the AMF shall reply with the status code 204
 * indicating the resource identified by subscription ID is successfully deleted in the response message.”
 */
static void test_796bb3472840_the_unsubscription_ends_the_notifications(void)
{
    fake_stream_t *stream;
    amf_ue_t *ue;
    char *id;

    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    stream = subscribe(request_json(presence_event(true, area_json("area-1", 1, 0), NULL), SUBSCRIBED, CONTINUOUS, NULL));
    id = subscription_id(stream);
    CHECK(id != NULL);

    stream = unsubscribe(id);
    CHECK(stream->status == 204);
    CHECK(amf_evts_num_of_subscriptions() == 0);
    ue_moves(ue, 3, CELL(6));
    CHECK(num_notified == 0);

    /* the subscription is no more: 404 with the application error SUBSCRIPTION_NOT_FOUND */
    stream = unsubscribe(id);
    CHECK(problem(stream, 404, "SUBSCRIPTION_NOT_FOUND"));
    ogs_free(id);
}

/*
 * The Area Of Interest of cells, and of an NG-RAN node: the UE that changes its cell in the same NG-RAN node (TS 23.247
 * V19.3.0 clause 7.2.4.2.5).
 *
 * TS 23.502 V19.10.0 clause D.1: “if the UE is inside the Area Of Interest service area and if the UE is in CM-CONNECTED
 * state; or”
 */
static void test_839e599f4fa3_a_move_between_cells_of_the_ng_ran_node(void)
{
    char *cells = fmt("{\"presenceInfo\":{\"praId\":\"cells\",\"ncgiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},"
            "\"nrCellId\":\"%09llx\"}]}}", (unsigned long long)CELL(5));
    char *node = fmt("{\"presenceInfo\":{\"praId\":\"node\",\"globalRanNodeIdList\":[{\"plmnId\":{\"mcc\":\"999\","
            "\"mnc\":\"70\"},\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"%06x\"}}]}}", GNB_ID);
    amf_ue_t *ue;
    fake_stream_t *stream;
    cJSON *body, *root;

    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    stream = subscribe(request_json(presence_event(true, cells, NULL), SUBSCRIBED, CONTINUOUS, NULL));
    CHECK(stream->status == 201);
    body = body_of(stream);
    CHECK(jis(body, "reportList[0].areaList[0].presenceInfo.presenceState", "IN_AREA"));
    cJSON_Delete(body);

    ue_moves(ue, 1, CELL(6));
    CHECK(num_notified == 1);
    root = notification(0);
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.presenceState", "OUT_OF_AREA"));
    cJSON_Delete(root);
    ue_moves(ue, 1, CELL(5));
    CHECK(num_notified == 2);

    /* when the UE is CM-IDLE the cell is not known: the presence is UNKNOWN */
    ue_goes_idle(ue);
    CHECK(num_notified == 3);
    root = notification(2);
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.presenceState", "UNKNOWN"));
    cJSON_Delete(root);

    /* the area is the NG-RAN node: all of its cells are in it */
    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    stream = subscribe(request_json(presence_event(true, node, NULL), SUBSCRIBED, CONTINUOUS, NULL));
    body = body_of(stream);
    CHECK(jis(body, "reportList[0].areaList[0].presenceInfo.praId", "node"));
    CHECK(jis(body, "reportList[0].areaList[0].presenceInfo.presenceState", "IN_AREA"));
    cJSON_Delete(body);
    ue_moves(ue, 1, CELL(9));
    CHECK(num_notified == 0);
}

/*
 * TS 38.413 V19.4.0 clause 8.3.3.2: “If the User Location Information IE is included in the UE CONTEXT RELEASE COMPLETE message, the AMF shall handle this information as specified in TS 23.502 [10].”
 */
static void test_the_location_of_the_ue_context_release_complete_is_the_location_of_the_ue(void)
{
    amf_ue_t *ue;
    ran_ue_t *ran_ue, *old_ran_ue;
    cJSON *root;

    /* the UE is released from a cell of the TAI 2, outside the area of interest of the TAI 1 */
    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    ran_ue = ran_ue_of(ue);
    CHECK(subscribe(request_json(presence_event(true, area_json("area-1", 1, 0), NULL), SUBSCRIBED, CONTINUOUS, NULL))
            ->status == 201);
    CHECK(num_notified == 0);
    ran_ue->ue_ctx_rel_action = NGAP_UE_CTX_REL_NG_REMOVE_AND_UNLINK;
    release_complete(ran_ue, 2, CELL(9), 0);
    CHECK(ue->ran_ue_id == OGS_INVALID_POOL_ID);
    CHECK(ue->nr_tai.tac.v == 2 && ue->nr_cgi.cell_id == CELL(9));
    CHECK(num_notified >= 1);
    root = notification(0);
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.presenceState", "OUT_OF_AREA"));
    cJSON_Delete(root);

    /* the last known location, of an hour ago, with its time */
    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    ran_ue = ran_ue_of(ue);
    ran_ue->ue_ctx_rel_action = NGAP_UE_CTX_REL_NG_REMOVE_AND_UNLINK;
    release_complete(ran_ue, 2, CELL(9), 3600);
    CHECK(ue->nr_cgi.cell_id == CELL(9));
    CHECK(ogs_time_now() - ue->ue_location_timestamp >= ogs_time_from_sec(3599) &&
            ogs_time_now() - ue->ue_location_timestamp <= ogs_time_from_sec(3602));

    /* a TAI that the AMF does not serve: the location stays and the release goes on */
    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    ran_ue = ran_ue_of(ue);
    ran_ue->ue_ctx_rel_action = NGAP_UE_CTX_REL_NG_REMOVE_AND_UNLINK;
    release_complete(ran_ue, 0x777, CELL(9), 0);
    CHECK(ue->ran_ue_id == OGS_INVALID_POOL_ID);
    CHECK(ue->nr_tai.tac.v == 1 && ue->nr_cgi.cell_id == CELL(5));

    /* the NG connection that the UE has left is not where it is */
    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    old_ran_ue = ran_ue_add(gnb, ++next_ran_ue_ngap_id);
    ogs_assert(old_ran_ue);
    old_ran_ue->amf_ue_id = ue->id;
    old_ran_ue->ue_ctx_rel_action = NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE;
    release_complete(old_ran_ue, 2, CELL(9), 0);
    CHECK(ue->nr_tai.tac.v == 1 && ue->nr_cgi.cell_id == CELL(5));
}

/*
 * TS 29.518 V19.8.0 clause 6.1.6.2.25: “When present, this IE shall contain the DRX parameter of the UE.”
 */
static void test_the_transferred_context_has_the_drx(void)
{
    amf_ue_t *ue;
    ogs_sbi_message_t message;
    OpenAPI_ue_context_transfer_req_data_t request;
    fake_stream_t *stream;
    cJSON *root;

    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    ue->drx.value = 2;
    ue->nas.access_type = OpenAPI_access_type_3GPP_ACCESS;

    memset(&message, 0, sizeof(message));
    memset(&request, 0, sizeof(request));
    request.reason = OpenAPI_transfer_reason_MOBI_REG;
    request.access_type = OpenAPI_access_type_3GPP_ACCESS;
    message.h.resource.component[1] = (char *)SUPI1;
    message.UeContextTransferReqData = &request;
    stream = new_stream();
    CHECK(amf_namf_comm_handle_ue_context_transfer_request((ogs_sbi_stream_t *)stream, &message) == OGS_OK);
    CHECK(stream->status == 200);
    root = body_of(stream);
    CHECK(root != NULL);
    CHECK(jis(root, "ueContext.drxParameter", "UQEC"));      /* 51 01 02 */
    cJSON_Delete(root);

    /* a UE without DRX has none in the context */
    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    ue->nas.access_type = OpenAPI_access_type_3GPP_ACCESS;
    message.h.resource.component[1] = (char *)SUPI1;
    stream = new_stream();
    CHECK(amf_namf_comm_handle_ue_context_transfer_request((ogs_sbi_stream_t *)stream, &message) == OGS_OK);
    root = body_of(stream);
    CHECK(root != NULL && !jpath(root, "ueContext.drxParameter"));
    cJSON_Delete(root);
}

/* An array index of a JSON Pointer (RFC 6901) is 0, or digits that do not start with 0. The AMF does not cut a number that does not fit in
 * an int to another index, and it answers 400 to an index that the list has not and 403 to a path that is not an event of it */
static void test_the_index_of_the_event_list_in_a_patch_is_a_valid_index(void)
{
    static const char *const not_in_the_list[] = { "4294967295", "4294967296", "99999999999999999999", "1" };
    static const char *const not_an_index[] = { "00", "01", "", "1x", "-1" };
    fake_stream_t *stream;
    char *id, *event;
    int i;

    reset();
    add_ue(SUPI1, 1, CELL(5), NULL);
    stream = subscribe(request_json(presence_event(true, area_json("area-1", 1, 0), NULL), SUBSCRIBED, CONTINUOUS, NULL));
    CHECK(stream->status == 201);
    id = subscription_id(stream);
    event = presence_event(true, area_json("area-2", 1, 0), NULL);
    for (i = 0; i < (int)OGS_ARRAY_SIZE(not_in_the_list); i++) {
        CHECK(modify(id, fmt("[{\"op\":\"replace\",\"path\":\"/eventList/%s\",\"value\":%s}]", not_in_the_list[i], event))
                ->status == 400);
        CHECK(modify(id, fmt("[{\"op\":\"remove\",\"path\":\"/eventList/%s\"}]", not_in_the_list[i]))->status == 400);
    }
    for (i = 0; i < (int)OGS_ARRAY_SIZE(not_an_index); i++) {
        CHECK(modify(id, fmt("[{\"op\":\"replace\",\"path\":\"/eventList/%s\",\"value\":%s}]", not_an_index[i], event))
                ->status == 403);
        CHECK(modify(id, fmt("[{\"op\":\"remove\",\"path\":\"/eventList/%s\"}]", not_an_index[i]))->status == 403);
    }
    CHECK(modify(id, fmt("[{\"op\":\"replace\",\"path\":\"/eventList/0\",\"value\":%s}]", event))->status == 200);
}

/*
 * The procedures that reveal the location of the UE tell the event exposure of the AMF: the registration, the release of
 * the NG connection and its re-establishment, and the removal of the UE context.
 *
 * TS 23.247 V19.3.0 clause 7.2.4.3.5: “When the SMF receives a notification about a UE location change or is becoming aware
 * of a UE location change (e.g. during handover, Mobility Registration Update and Service Request procedures), the SMF
 * checks whether the new UE location is inside or outside the MBS service area of the MBS session.”
 */
static void test_935f09030f9e_the_procedures_that_reveal_the_location_are_evaluated(void)
{
    amf_ue_t *ue;
    ran_ue_t *ran_ue;
    ogs_nas_5gs_registration_request_t request;
    ogs_nas_security_header_type_t h;
    ogs_nas_5gs_mobile_identity_guti_t guti;
    cJSON *root;

    reset();
    /* any UE: the registration of a UE in the area is reported (a UE of the area is "IN") */
    CHECK(subscribe(request_json(presence_event(true, area_json("area-1", 1, 0), NULL), "\"anyUE\":true", CONTINUOUS, NULL))
            ->status == 201);
    CHECK(num_notified == 0);

    ran_ue = ran_ue_add(gnb, ++next_ran_ue_ngap_id);
    ogs_plmn_id_build(&ran_ue->saved.nr_tai.plmn_id, 999, 70, 2);
    ran_ue->saved.nr_tai.tac.v = 1;
    ogs_plmn_id_build(&ran_ue->saved.nr_cgi.plmn_id, 999, 70, 2);
    ran_ue->saved.nr_cgi.cell_id = CELL(5);
    ran_ue->saved.nr_cgi_gnb_id_length = 22;
    ue = amf_ue_add(ran_ue);
    amf_ue_associate_ran_ue(ue, ran_ue);
    amf_ue_set_supi(ue, SUPI1);
    memset(&request, 0, sizeof(request));
    memset(&h, 0, sizeof(h));
    memset(&guti, 0, sizeof(guti));
    guti.h.type = OGS_NAS_5GS_MOBILE_IDENTITY_GUTI;
    request.registration_type.value = OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL;
    request.registration_type.ksi = OGS_NAS_KSI_NO_KEY_IS_AVAILABLE;
    request.mobile_identity.length = sizeof(guti);
    request.mobile_identity.buffer = &guti;
    request.presencemask |= OGS_NAS_5GS_REGISTRATION_REQUEST_UE_SECURITY_CAPABILITY_PRESENT;
    request.ue_security_capability.length = 2;
    request.ue_security_capability.nr_ea = 0xe0;
    request.ue_security_capability.nr_ia = 0x60;
    CHECK(gmm_handle_registration_request(ue, h, NGAP_ProcedureCode_id_InitialUEMessage, &request) ==
            OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    CHECK(num_notified == 1);
    root = notification(0);
    CHECK(jis(root, "reportList[0].supi", SUPI1));
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.presenceState", "IN_AREA"));
    cJSON_Delete(root);

    /* the NG connection is released (CM-IDLE, in the area but not known to be IN): UNKNOWN */
    ue_goes_idle(ue);
    CHECK(num_notified == 2);
    root = notification(1);
    CHECK(jis(root, "reportList[0].areaList[0].presenceInfo.presenceState", "UNKNOWN"));
    cJSON_Delete(root);

    /* the service request in the same cell: CM-CONNECTED again, IN */
    ue_reconnects(ue, 1, CELL(5));
    CHECK(num_notified == 3);

    /* the context is removed: nothing more is kept of the UE, the subscription stays */
    amf_ue_remove(ue);
    CHECK(amf_evts_num_of_subscriptions() == 1);
}

/*
 * TS 29.518 V19.8.0 clause 5.3.2.2.2: “If the NF Service Consumer has set the event reporting option as ONE_TIME and if the
 * AMF has included the current status of the events subscribed in the response, then the AMF shall not do any subsequent
 * event notification for the events given in the AmfCreateEventSubscription parameter.”
 *
 * TS 29.518 V19.8.0 clause 6.2.6.2.2: “The absence of this IE, when creating an AMF event subscription or when
 * transferring the UE context to another AMF, shall be interpreted as a "ONE_TIME" AMF event trigger.”
 */
static void test_df7fdd4acc3f_a_one_time_subscription_ends_with_its_report(void)
{
    amf_ue_t *ue;
    fake_stream_t *stream;
    cJSON *body;

    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    stream = subscribe(request_json(presence_event(true, area_json("area-1", 1, 0), NULL), SUBSCRIBED, NULL, NULL));
    CHECK(stream->status == 201);
    body = body_of(stream);
    CHECK(jcount(body, "reportList") == 1);
    CHECK(jis(body, "reportList[0].areaList[0].presenceInfo.presenceState", "IN_AREA"));
    CHECK(!jbool(body, "reportList[0].state.active", true));
    CHECK(jstr(body, "subscription.options.expiry") != NULL);
    cJSON_Delete(body);
    ue_moves(ue, 3, CELL(6));
    CHECK(num_notified == 0);
    CHECK(amf_evts_num_of_subscriptions() == 0);

    /* without the immediate flag the one report is the notification, then the subscription ends */
    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    CHECK(subscribe(request_json(presence_event(false, area_json("area-1", 1, 0), NULL), SUBSCRIBED,
                    "{\"trigger\":\"ONE_TIME\"}", NULL))->status == 201);
    CHECK(num_notified == 1);
    ue_moves(ue, 3, CELL(6));
    CHECK(num_notified == 1);
    CHECK(amf_evts_num_of_subscriptions() == 0);
}

/*
 * TS 29.518 V19.8.0 clause 6.2.6.2.3: “When present, this IE describes the maximum number of reports that can be generated
 * by the subscribed event.”
 *
 * TS 29.518 V19.8.0 clause 5.3.2.2.2: “Maximum Number of Reports, defines the maximum number of reports after which the
 * event subscription ceases to exist;”
 */
static void test_df7fdd4acc3f_the_subscription_ends_with_the_maximum_number_of_reports(void)
{
    amf_ue_t *ue;
    cJSON *root;

    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    CHECK(subscribe(request_json(presence_event(false, area_json("area-1", 1, 0), NULL), SUBSCRIBED,
                    "{\"trigger\":\"CONTINUOUS\",\"maxReports\":3}", NULL))->status == 201);
    CHECK(num_notified == 1);
    root = notification(0);
    CHECK(jnum(root, "reportList[0].state.remainReports", -1) == 2);
    CHECK(jbool(root, "reportList[0].state.active", false));
    cJSON_Delete(root);
    ue_moves(ue, 3, CELL(6));
    CHECK(num_notified == 2);
    ue_moves(ue, 1, CELL(7));
    CHECK(num_notified == 3);
    root = notification(2);
    CHECK(jnum(root, "reportList[0].state.remainReports", -1) == 0);
    CHECK(!jbool(root, "reportList[0].state.active", true));
    cJSON_Delete(root);
    CHECK(amf_evts_num_of_subscriptions() == 0);
    ue_moves(ue, 3, CELL(8));
    CHECK(num_notified == 3);
}

/*
 * TS 29.518 V19.8.0 clause 5.3.2.4.1: “When the AMF received the following response code (and application error), the AMF
 * should consider the subscription is no longer valid and terminate the subscription:”
 */
static void test_df7fdd4acc3f_a_consumer_that_does_not_know_the_subscription_ends_it(void)
{
    amf_ue_t *ue;

    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    CHECK(subscribe(request_json(presence_event(true, area_json("area-1", 1, 0), NULL), SUBSCRIBED, CONTINUOUS, NULL))
            ->status == 201);
    notify_answer = 404;
    ue_moves(ue, 3, CELL(6));
    CHECK(num_notified == 1);
    CHECK(amf_evts_num_of_subscriptions() == 0);

    /* another status leaves the subscription */
    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    CHECK(subscribe(request_json(presence_event(true, area_json("area-1", 1, 0), NULL), SUBSCRIBED, CONTINUOUS, NULL))
            ->status == 201);
    notify_answer = 500;
    ue_moves(ue, 3, CELL(6));
    CHECK(num_notified == 1);
    CHECK(amf_evts_num_of_subscriptions() == 1);
}

/*
 * TS 29.518 V19.8.0 clause 5.3.1.2: “A NF subscribes to this event to receive the Last Known Location (if the immediateFlag
 * is set) or the Current Location (if the immediateFlag is not set) of a UE or a group of UEs or any UE, and Updated
 * Location of any of these UEs when AMF becomes aware of a location change of any of these UEs with the granularity as
 * requested.”
 */
static void test_df7fdd4acc3f_the_location_report_gives_the_location_and_its_changes(void)
{
    amf_ue_t *ue;
    fake_stream_t *stream;
    cJSON *body, *root;

    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    stream = subscribe(request_json(location_event(true, "\"TAI\""), SUBSCRIBED, CONTINUOUS, NULL));
    CHECK(stream->status == 201);
    body = body_of(stream);
    CHECK(jis(body, "reportList[0].type", "LOCATION_REPORT"));
    CHECK(jis(body, "reportList[0].location.nrLocation.tai.tac", "000001"));
    CHECK(jnum(body, "reportList[0].location.nrLocation.ageOfLocationInformation", -1) == 0);
    cJSON_Delete(body);

    /* the filter is the TAI: a move to another cell of the TAI is not a change */
    ue_moves(ue, 1, CELL(6));
    CHECK(num_notified == 0);
    ue_moves(ue, 2, CELL(6));
    CHECK(num_notified == 1);
    root = notification(0);
    CHECK(jis(root, "reportList[0].type", "LOCATION_REPORT"));
    CHECK(jis(root, "reportList[0].location.nrLocation.tai.tac", "000002"));
    cJSON_Delete(root);

    /* the UE is CM-IDLE: what the AMF gives is the last known location, not the current one */
    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    ue_goes_idle(ue);
    ue->ue_location_timestamp = ogs_time_now() - ogs_time_from_sec(600);
    CHECK(subscribe(request_json(location_event(false, "\"CELL_ID\""), SUBSCRIBED, CONTINUOUS, NULL))->status == 201);
    /* without the immediateFlag the first report is the notification */
    CHECK(num_notified == 1);
    root = notification(0);
    CHECK(jnum(root, "reportList[0].location.nrLocation.ageOfLocationInformation", 0) >= 10);
    cJSON_Delete(root);
    /* with the filter CELL_ID a new cell is a change */
    ue_reconnects(ue, 1, CELL(6));
    CHECK(num_notified == 2);
}

/*
 * TS 29.518 V19.8.0 clause 5.3.2.2.3: “The NF Service Consumer shall modify the subscription by using HTTP method PATCH with
 * the URI of the individual subscription resource (see clauses 6.2.3.3 and 6.2.3.5) to be modified.”
 *
 * TS 29.518 V19.8.0 clause 5.3.2.2.3: “On success, the request is accepted, the AMF shall return the representation of the
 * modified subscription resource or its sub-resource together with the status code 200 OK.”
 */
static void test_df7fdd4acc3f_the_modification_changes_the_events_of_the_subscription(void)
{
    amf_ue_t *ue;
    fake_stream_t *stream;
    cJSON *body, *root;
    char *id;

    reset();
    ue = add_ue(SUPI1, 1, CELL(5), NULL);
    stream = subscribe(request_json(presence_event(true, area_json("area-1", 1, 0), NULL), SUBSCRIBED, CONTINUOUS, NULL));
    id = subscription_id(stream);

    /* a location event is added: with the immediateFlag its report is in the response */
    stream = modify(id, fmt("[{\"op\":\"add\",\"path\":\"/eventList/-\",\"value\":%s}]", location_event(true, "\"TAI\"")));
    CHECK(stream->status == 200);
    body = body_of(stream);
    CHECK(jcount(body, "subscription.eventList") == 2);
    CHECK(jcount(body, "reportList") == 1);
    CHECK(jis(body, "reportList[0].type", "LOCATION_REPORT"));
    cJSON_Delete(body);
    ue_moves(ue, 3, CELL(6));
    CHECK(num_notified == 1);
    root = notification(0);
    CHECK(jcount(root, "reportList") == 2);
    cJSON_Delete(root);

    /* the presence event is removed: only the location event is left */
    stream = modify(id, "[{\"op\":\"remove\",\"path\":\"/eventList/0\"}]");
    CHECK(stream->status == 200);
    body = body_of(stream);
    CHECK(jcount(body, "subscription.eventList") == 1);
    CHECK(jis(body, "subscription.eventList[0].type", "LOCATION_REPORT"));
    cJSON_Delete(body);
    ue_moves(ue, 1, CELL(7));
    CHECK(num_notified == 2);
    root = notification(1);
    CHECK(jcount(root, "reportList") == 1);
    CHECK(jis(root, "reportList[0].type", "LOCATION_REPORT"));
    cJSON_Delete(root);

    /* the last event cannot be removed, the expiry is replaced, an unknown subscription and an unknown path are refused */
    stream = modify(id, "[{\"op\":\"remove\",\"path\":\"/eventList/0\"}]");
    CHECK(stream->status == 400);
    CHECK(modify(id, "[{\"op\":\"replace\",\"path\":\"/options/expiry\",\"value\":\"2099-01-01T00:00:00Z\"}]")->status == 200);
    CHECK(problem(modify("no-such-subscription", "[{\"op\":\"remove\",\"path\":\"/eventList/0\"}]"), 404,
                "SUBSCRIPTION_NOT_FOUND"));
    CHECK(problem(modify(id, "[{\"op\":\"replace\",\"path\":\"/options/trigger\",\"value\":\"ONE_TIME\"}]"), 403,
                "UNSPECIFIED"));
    CHECK(amf_evts_num_of_subscriptions() == 1);
    ogs_free(id);
}

/*
 * TS 29.518 V19.8.0 clause 6.2.1: “The <apiName> shall be "namf-evts".”
 *
 * TS 29.518 V19.8.0 clause 6.2.1: “The <apiVersion> shall be "v1".”
 *
 * The Subscribe (POST, and PATCH of the subscription) and Unsubscribe (DELETE) operations are served on the resource of
 * clause 6.2.3, as the SBI server hands the requests to the AMF.
 */
static void test_df7fdd4acc3f_the_operations_are_served_on_the_subscriptions_resource_of_namf_evts(void)
{
    fake_stream_t *stream;
    cJSON *body;
    char *id, *path;

    reset();
    add_ue(SUPI1, 1, CELL(5), NULL);

    stream = consumer_sends("POST", "/subscriptions", OGS_SBI_CONTENT_JSON_TYPE,
            request_json(presence_event(true, area_json("area-1", 1, 0), NULL), SUBSCRIBED, CONTINUOUS, "\"108\""));
    CHECK(stream->status == 201);
    body = body_of(stream);
    CHECK(jis(body, "reportList[0].areaList[0].presenceInfo.presenceState", "IN_AREA"));
    cJSON_Delete(body);
    id = subscription_id(stream);
    CHECK(id != NULL);
    path = ogs_msprintf("/subscriptions/%s", id);

    stream = consumer_sends("PATCH", path, "application/json-patch+json",
            "[{\"op\":\"replace\",\"path\":\"/options/expiry\",\"value\":\"2099-01-01T00:00:00Z\"}]");
    CHECK(stream->status == 200);
    body = body_of(stream);
    CHECK(jis(body, "subscription.options.expiry", "2099-01-01T00:00:00Z"));
    cJSON_Delete(body);

    CHECK(consumer_sends("PUT", path, NULL, NULL)->status == 403);
    CHECK(consumer_sends("DELETE", path, NULL, NULL)->status == 204);
    CHECK(problem(consumer_sends("DELETE", path, NULL, NULL), 404, "SUBSCRIPTION_NOT_FOUND"));
    CHECK(consumer_sends("POST", "/unknown", OGS_SBI_CONTENT_JSON_TYPE, "{}")->status == 400);
    ogs_free(path);
    ogs_free(id);
}

int main(void)
{
    ogs_sockaddr_t *addr;

    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    addr = ogs_calloc(1, sizeof(*addr));
    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(3100);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 2;
    ogs_plmn_id_build(&gnb->plmn_id, 999, 70, 2);
    CHECK(amf_gnb_set_gnb_id(gnb, GNB_ID, 22) == OGS_OK);

    test_df7fdd4acc3f_the_operations_are_served_on_the_subscriptions_resource_of_namf_evts();
    test_df7fdd4acc3f_subscribe_answers_201_with_the_location_and_the_immediate_presence();
    test_df7fdd4acc3f_the_ue_moving_out_and_in_of_the_area_of_interest_is_notified();
    test_df7fdd4acc3f_without_the_immediate_flag_the_first_report_is_a_notification();
    test_df7fdd4acc3f_the_presence_of_an_ue_follows_the_registration_area();
    test_f2b787b28880_the_additional_uli_is_considered_for_the_presence_in_the_area_of_interest();
    test_df7fdd4acc3f_a_subscription_that_the_amf_cannot_serve_is_refused();
    test_df7fdd4acc3f_any_ue_reports_the_ues_in_the_area_or_the_anyue_indication();
    test_6179cbcf8a36_all_the_service_areas_are_areas_of_interest();
    test_6179cbcf8a36_the_pra_map_of_the_mpra_feature();
    test_53d6ccf59810_553684edf290_9667a8e870c4_the_ue_that_moves_out_of_all_areas_is_reported_out_of_each();
    test_796bb3472840_the_unsubscription_ends_the_notifications();
    test_839e599f4fa3_a_move_between_cells_of_the_ng_ran_node();
    test_the_transferred_context_has_the_drx();
    test_the_index_of_the_event_list_in_a_patch_is_a_valid_index();
    test_935f09030f9e_the_procedures_that_reveal_the_location_are_evaluated();
    test_the_location_of_the_ue_context_release_complete_is_the_location_of_the_ue();
    test_df7fdd4acc3f_a_one_time_subscription_ends_with_its_report();
    test_df7fdd4acc3f_the_subscription_ends_with_the_maximum_number_of_reports();
    test_df7fdd4acc3f_a_consumer_that_does_not_know_the_subscription_ends_it();
    test_df7fdd4acc3f_the_location_report_gives_the_location_and_its_changes();
    test_df7fdd4acc3f_the_modification_changes_the_events_of_the_subscription();

    reset();
    texts_free();
    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-evts: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
