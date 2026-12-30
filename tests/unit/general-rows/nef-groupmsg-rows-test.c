/*
 * Unit tests of the MBSGroupMsgDelivery API of the NEF (TS 29.522 V19.7.0 clause 5.29, src/nef/nnef-groupmsg.c): the resources and
 * the methods an AF has, what each method takes and answers, the attributes of the data types, the Location header, the failure
 * cases, and the notification of the status of the delivery that the NEF sends to the AF. The AF requests and the answers of the MBSF
 * go through the real entry points of the NEF (nef_groupmsg_handle_request(), nef_groupmsg_handle_response() and
 * nef_groupmsg_handle_notification()); what leaves the NEF is caught where the server and the clients are.
 *
 * Cases of the board (ProjectTrackers board 84, cards 738 and 470 of function "general"): the id of each is in the name of its test.
 * Self-contained (its own main): `meson test nef-groupmsg-rows`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "relay.h"
#include "nnef-groupmsg.h"
#include "nnef-area.h"
#include "nnef-request.h"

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

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
    "nef:\n"
    "  af_list:\n"
    "    - af-1\n"
    "  external_areas:\n"
    "    - name: Geneva\n"
    "      civic:\n"
    "        country: CH\n"
    "        A1: GE\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 999\n"
    "            mnc: 70\n"
    "          tac: 1\n"
    "  group_msg_delivery:\n"
    "    service_id_prefix: \"urn:example:group:\"\n"
    "    service_class: urn:example:class\n"
    "    service_name: Group messages\n"
    "    service_language: en\n"
    "    service_announcement_modes:\n"
    "      - PASSED_BACK\n"
    "    max_content_bit_rate: 1 Mbps\n"
    "    object_server:\n"
    "      address: 127.77.0.17\n"
    "      port: 7778\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.16\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.10:7777\n";

static int nef_setup(void)
{
    const char *tmp = getenv("TMPDIR");
    char dir[256], path[300];
    FILE *fp;
    const char *argv[] = { "nef-groupmsg-rows", "-c", path, NULL };

    snprintf(dir, sizeof(dir), "%s/nef-groupmsg-rows-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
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
    nef_request_set(true, 0);
    return OGS_OK;
}

/* What was sent to the AF on the stream */
static struct {
    int status;
    char *location;
    char *content_type;
    char *allow;
    char *body;
    char *title;
    char *detail;
    char *cause;
    int answers;
} sent;

/* The last request that the NEF sent to the MBSF, and what it is for */
static struct {
    char *method;
    char *uri;
    char *body;
    nef_res_t *res;
    int requests;
} mbsf;

/* The last notification that the NEF sent to an AF */
static struct {
    char *method;
    char *uri;
    char *body;
    ogs_sbi_client_cb_f cb;
    int requests;
} af_notif;

static void sent_clear(void)
{
    if (sent.location) ogs_free(sent.location);
    if (sent.content_type) ogs_free(sent.content_type);
    if (sent.allow) ogs_free(sent.allow);
    if (sent.body) ogs_free(sent.body);
    if (sent.title) ogs_free(sent.title);
    if (sent.detail) ogs_free(sent.detail);
    if (sent.cause) ogs_free(sent.cause);
    memset(&sent, 0, sizeof(sent));
}

static void mbsf_clear(void)
{
    if (mbsf.method) ogs_free(mbsf.method);
    if (mbsf.uri) ogs_free(mbsf.uri);
    if (mbsf.body) ogs_free(mbsf.body);
    memset(&mbsf, 0, sizeof(mbsf));
}

static void af_notif_clear(void)
{
    if (af_notif.method) ogs_free(af_notif.method);
    if (af_notif.uri) ogs_free(af_notif.uri);
    if (af_notif.body) ogs_free(af_notif.body);
    memset(&af_notif, 0, sizeof(af_notif));
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
bool __wrap_ogs_sbi_server_send_invalid_param(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause, const char *pointer, const char *reason);
ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream);
char *__wrap_ogs_sbi_server_uri(ogs_sbi_server_t *server, ogs_sbi_header_t *h);
int __wrap_nef_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data), nef_res_t *res, ogs_sbi_stream_t *stream, void *data);
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request,
        void *data);
ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *location = response->http.headers ?
        ogs_hash_get(response->http.headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING) : NULL;
    const char *type = response->http.headers ?
        ogs_hash_get(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_HASH_KEY_STRING) : NULL;
    const char *allow = response->http.headers ? ogs_hash_get(response->http.headers, "Allow", OGS_HASH_KEY_STRING) : NULL;

    (void)stream;
    sent_clear();
    sent.answers++;
    sent.status = response->status;
    sent.location = location ? ogs_strdup(location) : NULL;
    sent.content_type = type ? ogs_strdup(type) : NULL;
    sent.allow = allow ? ogs_strdup(allow) : NULL;
    sent.body = response->http.content ? ogs_strndup(response->http.content, response->http.content_length) : NULL;
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)stream;
    (void)message;
    sent_clear();
    sent.answers++;
    sent.status = status;
    sent.title = title ? ogs_strdup(title) : NULL;
    sent.detail = detail ? ogs_strdup(detail) : NULL;
    sent.cause = cause ? ogs_strdup(cause) : NULL;
    return true;
}

bool __wrap_ogs_sbi_server_send_invalid_param(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause, const char *pointer, const char *reason)
{
    (void)pointer;
    (void)reason;
    return __wrap_ogs_sbi_server_send_error(stream, status, message, title, detail, cause);
}

static ogs_sbi_server_t fake_server;

ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream)
{
    (void)stream;
    return &fake_server;
}

char *__wrap_ogs_sbi_server_uri(ogs_sbi_server_t *server, ogs_sbi_header_t *h)
{
    char *uri = ogs_msprintf("http://nef.test/%s/%s", h->service.name, h->api.version);
    int i;

    (void)server;
    for (i = 0; i < OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT && h->resource.component[i]; i++) {
        char *next = ogs_msprintf("%s/%s", uri, h->resource.component[i]);

        ogs_free(uri);
        uri = next;
    }
    return uri;
}

/* the request to the MBSF is built where the NEF has it on its stack: what is of it for the test is kept */
int __wrap_nef_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data), nef_res_t *res, ogs_sbi_stream_t *stream, void *data)
{
    ogs_sbi_request_t *request = build(res, data);
    int requests = mbsf.requests + 1;

    (void)service_name;
    (void)discovery_option;
    (void)stream;
    mbsf_clear();
    mbsf.requests = requests;
    mbsf.res = res;
    mbsf.method = ogs_strdup(request->h.method);
    mbsf.uri = ogs_msprintf("%s/%s/%s%s%s", request->h.service.name, request->h.api.version, request->h.resource.component[0],
            request->h.resource.component[1] ? "/" : "", request->h.resource.component[1] ? request->h.resource.component[1] : "");
    mbsf.body = request->http.content ? ogs_strdup(request->http.content) : NULL;
    ogs_sbi_request_free(request);
    return OGS_OK;
}

/* The notification to the AF: the real client of the notification URI is not sent anything, the request is kept */
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request,
        void *data)
{
    int requests = af_notif.requests + 1;

    (void)client;
    (void)data;
    af_notif_clear();
    af_notif.requests = requests;
    af_notif.method = ogs_strdup(request->h.method);
    af_notif.uri = ogs_strdup(request->h.uri);
    af_notif.body = request->http.content ? ogs_strndup(request->http.content, request->http.content_length) : NULL;
    af_notif.cb = client_cb;
    return true;
}

static int stream_dummy;

ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream)
{
    (void)stream;
    return 7;
}

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    return id == 7 ? (void *)&stream_dummy : NULL;
}

static ogs_sbi_stream_t *stream_of(void)
{
    return (ogs_sbi_stream_t *)&stream_dummy;      /* never read: the sending is caught */
}

/* A request of the AF on the MBSGroupMsgDelivery API: \p method with \p id of the delivery (NULL for the collection) and \p body */
static void af_request_on(const char *method, const char *resource, const char *id, const char *extra, const char *body)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup("/3gpp-mbs-group-msg/v1/deliveries");
    if (body) {
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
    }
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)method;
    message.h.uri = request->h.uri;
    message.h.service.name = (char *)NEF_API_NAME_MBS_GROUP_MSG;
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)resource;
    message.h.resource.component[1] = (char *)id;
    message.h.resource.component[2] = (char *)extra;
    sent_clear();
    nef_groupmsg_handle_request(stream_of(), &message, request);
    ogs_sbi_request_free(request);
}

static void af_request(const char *method, const char *id, const char *body)
{
    af_request_on(method, NEF_RESOURCE_NAME_DELIVERIES, id, NULL, body);
}

/* The answer of the MBSF to the request that the NEF made last */
static void mbsf_answers(int status, const char *location, const char *body)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();
    nef_res_t *res = mbsf.res;

    ogs_assert(response);
    ogs_assert(res);
    response->status = status;
    if (location)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_LOCATION, location);
    if (body) {
        response->http.content = ogs_strdup(body);
        response->http.content_length = strlen(body);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }
    sent_clear();
    nef_groupmsg_handle_response(res, stream_of(), response);
    ogs_sbi_response_free(response);
}

/* A notification of the MBSF at the callback URI of the NEF for the delivery \p id */
static void mbsf_notifies(const char *id, const char *body)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    ogs_assert(request);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->http.content = ogs_strdup(body);
    request->http.content_length = strlen(body);
    memset(&message, 0, sizeof(message));
    message.h.method = request->h.method;
    message.h.resource.component[0] = (char *)NEF_CALLBACK_RESOURCE_GROUP_STATUS;
    message.h.resource.component[1] = (char *)id;
    sent_clear();
    nef_groupmsg_handle_notification(stream_of(), &message, request);
    ogs_sbi_request_free(request);
}

#define AF_REQUEST "{\"afId\":\"af-1\",\"extGroupId\":\"extgid-1@example.com\",\"payload\":\"aGVsbG8=\"," \
    "\"mbsServArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}," \
    "\"startTime\":\"2030-01-01T10:00:00Z\",\"endTime\":\"2030-01-01T11:00:00Z\",\"notifUri\":\"http://127.0.0.9:9/notif\"}"

#define US_URI      "http://mbsf.test/nmbsf-mbs-us/v1/mbs-user-services/us-1"
#define ING_URI     "http://mbsf.test/nmbsf-mbs-ud-ingest/v1/mbs-ing-sessions/ing-1"
#define SUB_URI     "http://mbsf.test/nmbsf-mbs-ud-ingest/v1/subscriptions/sub-1"
#define ING_ANSWER  "{\"mbsIngSessionId\":\"ing-1\",\"mbsUserServId\":\"us-1\"}"

static bool has(const char *text, const char *part)
{
    return text && strstr(text, part) != NULL;
}

static int num_deliveries(void)
{
    return ogs_list_count(&nef_self()->res_list[NEF_RES_GROUP_MSG]);
}

static cJSON *sent_body(void)
{
    return sent.body ? cJSON_Parse(sent.body) : NULL;
}

static const char *str_of(cJSON *doc, const char *name)
{
    cJSON *v = doc ? cJSON_GetObjectItemCaseSensitive(doc, name) : NULL;

    return cJSON_IsString(v) ? v->valuestring : NULL;
}

/* The AF creates a delivery and the MBSF takes each step: the delivery, answered 201 to the AF */
static nef_res_t *create_delivery(const char *request)
{
    nef_res_t *res = NULL;

    mbsf_clear();
    af_request("POST", NULL, request);
    res = mbsf.res;
    ogs_assert(res);
    mbsf_answers(201, US_URI, "{\"mbsUserServId\":\"us-1\"}");
    mbsf_answers(201, ING_URI, ING_ANSWER);
    mbsf_answers(201, SUB_URI, NULL);
    ogs_assert(sent.status == 201);
    return res;
}

/* The AF deletes the delivery and the MBSF takes the two steps */
static void delete_delivery(const char *id)
{
    af_request("DELETE", id, NULL);
    mbsf_answers(204, NULL, NULL);
    mbsf_answers(204, NULL, NULL);
}

/*
 * The data types are written by the AF as JSON of its own and read by the NEF; the check of a creation request names the attribute
 * that fails. A request that misses one of the attributes whose cardinality is 1 is refused 400, whatever it is, and it is accepted
 * with all of them.
 */
static void attribute_is_mandatory(const char *name)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc = cJSON_Parse(AF_REQUEST), *copy = NULL;

    CHECK(nef_gm_check_create(doc, &detail, &cause) == 0);
    copy = cJSON_Duplicate(doc, 1);
    cJSON_DeleteItemFromObjectCaseSensitive(copy, name);
    CHECK(nef_gm_check_create(copy, &detail, &cause) == 400);
    CHECK_STR(name, detail);
    CHECK_STR("MANDATORY_IE_MISSING", cause);
    cJSON_Delete(copy);
    cJSON_Delete(doc);

    /* the same on the wire: the AF is answered 400 and no step of the MBSF is made */
    mbsf_clear();
    copy = cJSON_Parse(AF_REQUEST);
    cJSON_DeleteItemFromObjectCaseSensitive(copy, name);
    {
        char *text = cJSON_PrintUnformatted(copy);

        af_request("POST", NULL, text);
        cJSON_free(text);
    }
    cJSON_Delete(copy);
    CHECK_INT(400, sent.status);
    CHECK_STR(name, sent.detail);
    CHECK_INT(0, mbsf.requests);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.5.2.3-1: “extGroupId | ExternalGroupId | M | 1 | Contains the identifier of the targeted group of UEs. |”
 */
static void test_a32c0b4b069d_extgroupid_is_mandatory_in_a_delivery(void)
{
    attribute_is_mandatory("extGroupId");
}

/*
 * TS 29.522 V19.7.0 Table 5.29.5.2.3-1: “payload | Bytes | M | 1 | Contains the payload of the requested MBS Group Message Delivery. |”
 */
static void test_8e454c52c222_payload_is_mandatory_in_a_delivery_and_is_bytes(void)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc = cJSON_Parse(AF_REQUEST);

    attribute_is_mandatory("payload");
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "payload", cJSON_CreateString("not base64!"));
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("payload", detail);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);
    cJSON_Delete(doc);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.5.2.3-1: “mbsServArea | MbsServArea | M | 1 | Contains the targeted MBS Service Area. |”
 */
static void test_fb7e939025e4_mbsservarea_is_mandatory_in_a_delivery(void)
{
    attribute_is_mandatory("mbsServArea");
}

/*
 * TS 29.522 V19.7.0 Table 5.29.5.2.3-1: “startTime | DateTime | M | 1 | Contains the start time of the MBS Group Message Delivery. |”
 */
static void test_e1bd1cc1160a_starttime_is_mandatory_in_a_delivery_and_is_a_date_time(void)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc = cJSON_Parse(AF_REQUEST);

    attribute_is_mandatory("startTime");
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "startTime", cJSON_CreateString("tomorrow"));
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("startTime", detail);
    cJSON_Delete(doc);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.5.2.3-1: “endTime | DateTime | M | 1 | Contains the end time of the MBS Group Message Delivery. |”
 */
static void test_0e5b0828dc92_endtime_is_mandatory_in_a_delivery_and_is_a_date_time(void)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc = cJSON_Parse(AF_REQUEST);

    attribute_is_mandatory("endTime");
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "endTime", cJSON_CreateString("tomorrow"));
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("endTime", detail);
    cJSON_Delete(doc);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.5.2.3-1: “notifUri | Uri | M | 1 | Contains the notification URI via which the AF desires to receive notifications on the status of this MBS Group Message Delivery. |”
 */
static void test_b37761057776_notifuri_is_mandatory_in_a_delivery(void)
{
    attribute_is_mandatory("notifUri");
}

/*
 * A modification names the attributes that change, each of them optional: a patch with one of them alone is accepted, and the
 * representation that the NEF keeps has that attribute changed and every other as it was.
 */
static void attribute_is_optional_in_patch(const char *name, const char *new_value_json)
{
    const char *detail = NULL, *cause = NULL;
    char *patch_text = ogs_msprintf("{\"%s\":%s}", name, new_value_json), *stored = NULL, *patched = NULL;
    cJSON *af = cJSON_Parse(AF_REQUEST), *patch = cJSON_Parse(patch_text), *before = NULL, *after = NULL, *member = NULL;

    stored = nef_gm_stored(af);
    CHECK(nef_gm_check_patch(patch, &detail, &cause) == 0);
    patched = nef_gm_stored_patched(stored, patch);
    before = cJSON_Parse(stored);
    after = cJSON_Parse(patched);
    CHECK(cJSON_Compare(cJSON_GetObjectItemCaseSensitive(after, name), cJSON_GetObjectItemCaseSensitive(patch, name), 1));
    CHECK(!cJSON_Compare(cJSON_GetObjectItemCaseSensitive(before, name), cJSON_GetObjectItemCaseSensitive(after, name), 1));
    cJSON_ArrayForEach(member, before) {
        if (strcmp(member->string, name))
            CHECK(cJSON_Compare(member, cJSON_GetObjectItemCaseSensitive(after, member->string), 1));
    }
    cJSON_Delete(before);
    cJSON_Delete(after);
    cJSON_Delete(patch);
    cJSON_Delete(af);
    cJSON_free(stored);
    cJSON_free(patched);
    ogs_free(patch_text);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.5.2.5-1: “payload | Bytes | O | 0..1 | Contains the updated payload of the requested MBS Group Message Delivery. |”
 */
static void test_a04606e2c2bc_payload_is_optional_in_a_modification(void)
{
    attribute_is_optional_in_patch("payload", "\"d29ybGQ=\"");
}

/*
 * TS 29.522 V19.7.0 Table 5.29.5.2.5-1: “startTime | DateTime | O | 0..1 | Contains the updated start time of the MBS Group Message Delivery. |”
 */
static void test_191f50728f53_starttime_is_optional_in_a_modification(void)
{
    attribute_is_optional_in_patch("startTime", "\"2030-01-01T09:00:00Z\"");
}

/*
 * TS 29.522 V19.7.0 Table 5.29.5.2.5-1: “endTime | DateTime | O | 0..1 | Contains the updated end time of the MBS Group Message Delivery. |”
 */
static void test_897e09951815_endtime_is_optional_in_a_modification(void)
{
    attribute_is_optional_in_patch("endTime", "\"2030-01-01T12:00:00Z\"");
}

/*
 * TS 29.522 V19.7.0 Table 5.29.5.2.5-1: “notifUri | Uri | O | 0..1 | Contains the updated notification URI via which the AF desires to receive notifications on the status of this MBS Group Message Delivery. |”
 */
static void test_2c5daf0a44b5_notifuri_is_optional_in_a_modification(void)
{
    attribute_is_optional_in_patch("notifUri", "\"http://127.0.0.9:9/other\"");
}

/*
 * TS 29.522 V19.7.0 Table 5.29.5.2.5-1: “mbsServArea | MbsServArea | O | 0..1 | Contains the updated MBS Service Area. |”
 */
static void test_0fb0d21aff62_mbsservarea_is_optional_in_a_modification_and_replaces_the_former(void)
{
    attribute_is_optional_in_patch("mbsServArea", "{\"ncgiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},"
            "\"nrCellIds\":[\"000000001\"]}]}");
}

/*
 * TS 29.522 V19.7.0 clause 5.29.2.3.3.2: “Table 5.29.2.3.3.2-2: Data structures supported by the PATCH Request Body on this resource”
 * TS 29.522 V19.7.0 Table 5.29.2.3.3.2-2: “MbsGroupMsgDelPatch | M | 1 | Contains the parameters to request the modification of the "Individual MBS Group Message Delivery" resource.”
 */
static void test_46464e4b1e3b_a_modification_has_a_body_of_the_type_mbsgroupmsgdelpatch(void)
{
    nef_res_t *res = create_delivery(AF_REQUEST);
    char *id = ogs_strdup(res->res_id);
    int before = mbsf.requests;

    /* no body, or a body that is not an object, is no MbsGroupMsgDelPatch */
    af_request("PATCH", id, NULL);
    CHECK_INT(400, sent.status);
    CHECK_STR("MbsGroupMsgDelPatch", sent.detail);
    af_request("PATCH", id, "[1]");
    CHECK_INT(400, sent.status);
    CHECK_INT(before, mbsf.requests);

    /* an MbsGroupMsgDelPatch with a change of the times goes to the MBSF */
    af_request("PATCH", id, "{\"endTime\":\"2030-01-01T12:00:00Z\"}");
    CHECK_INT(before + 1, mbsf.requests);
    CHECK_STR("PATCH", mbsf.method);
    mbsf_answers(200, NULL, "{}");
    CHECK_INT(200, sent.status);
    delete_delivery(id);
    ogs_free(id);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.2.3.3.2-3: “MbsGroupMsgDel | M | 1 | 200 OK | Successful case. The concerned "Individual MBS Group Message Delivery" resource is successfully modified and a representation of the updated resource is returned in the response body.”
 * TS 29.522 V19.7.0 Table 5.29.2.1-1: “Individual MBS Group Message Delivery | /deliveries/{delRef} | PATCH | Request the modification of a previously submitted MBS Group Message Delivery.”
 */
static void test_457c305900bd_ece70848d0e8_fd2f87ec601c_a_modification_is_answered_200_with_the_updated_delivery(void)
{
    nef_res_t *res = create_delivery(AF_REQUEST);
    char *id = ogs_strdup(res->res_id);
    cJSON *rep = NULL;

    af_request("PATCH", id, "{\"endTime\":\"2030-01-01T12:00:00Z\",\"notifUri\":\"http://127.0.0.9:9/other\"}");
    CHECK_STR("PATCH", mbsf.method);
    CHECK(has(mbsf.uri, "sessions/ing-1"));
    CHECK(has(mbsf.body, "2030-01-01T12:00:00Z"));
    mbsf_answers(200, NULL, "{}");
    CHECK_INT(200, sent.status);
    rep = sent_body();
    CHECK_STR("2030-01-01T12:00:00Z", str_of(rep, "endTime"));
    CHECK_STR("http://127.0.0.9:9/other", str_of(rep, "notifUri"));
    CHECK_STR("2030-01-01T10:00:00Z", str_of(rep, "startTime"));
    CHECK_STR("extgid-1@example.com", str_of(rep, "extGroupId"));
    cJSON_Delete(rep);

    /* the representation of the resource is the updated one */
    af_request("GET", id, NULL);
    rep = sent_body();
    CHECK_INT(200, sent.status);
    CHECK_STR("2030-01-01T12:00:00Z", str_of(rep, "endTime"));
    cJSON_Delete(rep);
    delete_delivery(id);
    ogs_free(id);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.2.1-1: “Individual MBS Group Message Delivery | /deliveries/{delRef} | DELETE | Request the deletion of a previously submitted MBS Group Message Delivery.”
 */
static void test_43767dfec15f_the_deletion_of_a_delivery_is_answered_204_and_removes_it(void)
{
    nef_res_t *res = create_delivery(AF_REQUEST);
    char *id = ogs_strdup(res->res_id);

    CHECK_INT(1, num_deliveries());
    af_request("DELETE", id, NULL);
    CHECK_STR("DELETE", mbsf.method);
    CHECK(has(mbsf.uri, "sessions/ing-1"));
    mbsf_answers(204, NULL, NULL);
    CHECK_STR("DELETE", mbsf.method);
    CHECK(has(mbsf.uri, "mbs-user-services/us-1"));
    mbsf_answers(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK_INT(0, num_deliveries());
    af_request("GET", id, NULL);
    CHECK_INT(404, sent.status);
    ogs_free(id);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.2.1-1: “MBS Group Message Deliveries | /deliveries | POST | Request the creation of a new MBS Group Message Delivery.”
 * TS 29.522 V19.7.0 clause 5.29.2.2.3.2: “This method enables an AF to request the creation of an MBS Group Message Delivery at the NEF.”
 */
static void test_1254ee6f50e5_the_post_on_the_collection_creates_a_delivery(void)
{
    nef_res_t *res = NULL;
    char *id = NULL;

    CHECK_INT(0, num_deliveries());
    mbsf_clear();
    af_request("POST", NULL, AF_REQUEST);
    res = mbsf.res;
    CHECK(res != NULL);
    /* the NEF provisions the MBSF; the AF waits for the answer */
    CHECK_INT(1, mbsf.requests);
    CHECK_STR("POST", mbsf.method);
    CHECK_INT(0, sent.answers);
    mbsf_answers(201, US_URI, "{\"mbsUserServId\":\"us-1\"}");
    mbsf_answers(201, ING_URI, ING_ANSWER);
    mbsf_answers(201, SUB_URI, NULL);
    CHECK_INT(201, sent.status);
    CHECK_INT(1, num_deliveries());
    id = ogs_strdup(res->res_id);
    delete_delivery(id);
    ogs_free(id);
}

/*
 * TS 29.522 V19.7.0 clause 5.29.2.2.3.2: “This operation shall support the request and response data structures and response codes specified in table 5.29.2.2.3.2-2 and table 5.29.2.2.3.2-3.”
 * TS 29.522 V19.7.0 Table 5.29.2.2.3.2-2: “MbsGroupMsgDel | M | 1 | Represents the Group Message Delivery to be created at the NEF.”
 * TS 29.522 V19.7.0 Table 5.29.2.2.3.2-3: “ProblemDetails | O | 0..1 | 403 Forbidden | (NOTE 2)”
 */
static void test_f08452ffe3ec_1f273ad7edc1_the_post_takes_an_mbsgroupmsgdel_and_answers_201_or_403(void)
{
    nef_res_t *res = NULL;
    char *id = NULL;
    cJSON *doc = cJSON_Parse(AF_REQUEST);
    char *text = NULL;

    /* the request data structure is the MbsGroupMsgDel; without a body of that type there is no delivery */
    af_request("POST", NULL, NULL);
    CHECK_INT(400, sent.status);
    CHECK_INT(0, num_deliveries());

    /* 201 for one that the NEF takes */
    res = create_delivery(AF_REQUEST);
    id = ogs_strdup(res->res_id);
    delete_delivery(id);
    ogs_free(id);

    /* 403 for an area that the NEF cannot translate, with the application error of clause 5.29.7.3 */
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "mbsServArea", cJSON_Parse("{\"civicAddressList\":[{\"country\":\"XX\"}]}"));
    text = cJSON_PrintUnformatted(doc);
    mbsf_clear();
    af_request("POST", NULL, text);
    CHECK_INT(403, sent.status);
    CHECK_STR("MBS_SERVICE_AREA_NOT_SUPPORTED", sent.cause);
    CHECK_INT(0, mbsf.requests);
    cJSON_free(text);
    cJSON_Delete(doc);
    CHECK_INT(0, num_deliveries());
}

/*
 * TS 29.522 V19.7.0 Table 5.29.2.2.3.2-3: “MbsGroupMsgDel | M | 1 | 201 Created | Successful case: A representation of the created "Individual MBS Group Message Delivery" resource is returned in the response body. An HTTP "Location" header that contains the URI of the created "Individual MBS Group Messge Delivery" resource shall also be included.”
 */
static void test_11b079032a37_the_201_has_the_representation_of_the_delivery_and_a_location_header(void)
{
    nef_res_t *res = create_delivery(AF_REQUEST);
    char *id = ogs_strdup(res->res_id);
    cJSON *rep = sent_body();

    CHECK_INT(201, sent.status);
    CHECK(sent.location != NULL);
    CHECK_STR("application/json", sent.content_type);
    /* the representation is the MbsGroupMsgDel that the AF gave, without what only the NEF knows */
    CHECK_STR("extgid-1@example.com", str_of(rep, "extGroupId"));
    CHECK_STR("aGVsbG8=", str_of(rep, "payload"));
    CHECK_STR("2030-01-01T10:00:00Z", str_of(rep, "startTime"));
    CHECK_STR("2030-01-01T11:00:00Z", str_of(rep, "endTime"));
    CHECK_STR("http://127.0.0.9:9/notif", str_of(rep, "notifUri"));
    CHECK(cJSON_GetObjectItemCaseSensitive(rep, "mbsServArea") != NULL);
    cJSON_Delete(rep);
    delete_delivery(id);
    ogs_free(id);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.2.2.3.2-4: “Location | string | M | 1 | Contains the URI of the newly created resource, according to the structure: {apiRoot}/3gpp-mbs-group-msg/v1/deliveries/{delRef}”
 */
static void test_a845cff118ec_the_location_is_the_uri_of_the_new_delivery(void)
{
    nef_res_t *res = create_delivery(AF_REQUEST);
    char *id = ogs_strdup(res->res_id), *expected = ogs_msprintf("http://nef.test/3gpp-mbs-group-msg/v1/deliveries/%s", id);

    CHECK_STR(expected, sent.location);
    ogs_free(expected);
    /* the Location is the structure of the resource: the delivery is there under the delRef it ends with */
    af_request("GET", id, NULL);
    CHECK_INT(200, sent.status);
    delete_delivery(id);
    ogs_free(id);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.2.3.2-1: “delRef | string | Contains the identifier of the "Individual MBS Group Message Delivery" resource assigned by the NEF.”
 * TS 29.522 V19.7.0 clause 5.29.2.2.2: “This resource shall support the resource URI variables defined in table 5.29.2.2.2-1.”
 */
static void test_485b77d993fa_c33e8ede632f_delref_identifies_the_delivery_and_the_collection_has_no_variable(void)
{
    nef_res_t *res = create_delivery(AF_REQUEST), *second = NULL;
    char *first_id = ogs_strdup(res->res_id), *second_id = NULL;
    cJSON *rep = NULL;

    second = create_delivery("{\"afId\":\"af-1\",\"extGroupId\":\"other@example.com\",\"payload\":\"aGVsbG8=\","
            "\"mbsServArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]},"
            "\"startTime\":\"2030-01-01T10:00:00Z\",\"endTime\":\"2030-01-01T11:00:00Z\",\"notifUri\":\"http://127.0.0.9:9/notif\"}");
    second_id = ogs_strdup(second->res_id);
    CHECK(strcmp(first_id, second_id) != 0);

    /* the delRef of each names its own delivery */
    af_request("GET", first_id, NULL);
    rep = sent_body();
    CHECK_STR("extgid-1@example.com", str_of(rep, "extGroupId"));
    cJSON_Delete(rep);
    af_request("GET", second_id, NULL);
    rep = sent_body();
    CHECK_STR("other@example.com", str_of(rep, "extGroupId"));
    cJSON_Delete(rep);

    /* the URI of the collection is given with no variable but the apiRoot: it lists both */
    af_request("GET", NULL, NULL);
    rep = sent_body();
    CHECK(cJSON_IsArray(rep));
    CHECK_INT(2, cJSON_GetArraySize(rep));
    cJSON_Delete(rep);
    delete_delivery(first_id);
    delete_delivery(second_id);
    ogs_free(first_id);
    ogs_free(second_id);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.2.1-1: “MBS Group Message Deliveries | /deliveries | GET | Retrieve the existing MBS Group Message Deliveries.”
 */
static void test_b7085f84380e_the_get_on_the_collection_lists_the_deliveries_and_the_other_methods_are_refused(void)
{
    nef_res_t *res = NULL;
    char *id = NULL;
    cJSON *rep = NULL;

    af_request("GET", NULL, NULL);
    rep = sent_body();
    CHECK_INT(200, sent.status);
    CHECK(cJSON_IsArray(rep) && cJSON_GetArraySize(rep) == 0);
    cJSON_Delete(rep);

    res = create_delivery(AF_REQUEST);
    id = ogs_strdup(res->res_id);
    af_request("GET", NULL, NULL);
    rep = sent_body();
    CHECK_INT(200, sent.status);
    CHECK_INT(1, cJSON_GetArraySize(rep));
    CHECK_STR("extgid-1@example.com", str_of(cJSON_GetArrayItem(rep, 0), "extGroupId"));
    cJSON_Delete(rep);

    /* the collection has the methods GET and POST only */
    af_request("DELETE", NULL, NULL);
    CHECK_INT(405, sent.status);
    CHECK_STR("GET, POST", sent.allow);
    af_request("PUT", NULL, AF_REQUEST);
    CHECK_INT(405, sent.status);
    delete_delivery(id);
    ogs_free(id);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.2.1-1: “Individual MBS Group Message Delivery | /deliveries/{delRef} | GET | Retrieve a previously submitted MBS Group Message Delivery.”
 */
static void test_15ec0c4b2042_the_get_on_a_delivery_gives_it_and_an_unknown_one_is_not_found(void)
{
    nef_res_t *res = create_delivery(AF_REQUEST);
    char *id = ogs_strdup(res->res_id);
    cJSON *rep = NULL;

    af_request("GET", id, NULL);
    rep = sent_body();
    CHECK_INT(200, sent.status);
    CHECK_STR("extgid-1@example.com", str_of(rep, "extGroupId"));
    CHECK_STR("aGVsbG8=", str_of(rep, "payload"));
    cJSON_Delete(rep);

    af_request("GET", "no-such-delivery", NULL);
    CHECK_INT(404, sent.status);
    /* the resource has the methods GET, PATCH and DELETE only */
    af_request("POST", id, AF_REQUEST);
    CHECK_INT(405, sent.status);
    CHECK_STR("GET, PATCH, DELETE", sent.allow);
    delete_delivery(id);
    ogs_free(id);
}

/*
 * TS 29.522 V19.7.0 clause 5.29.2.1: “Table 5.29.2.1-1 provides an overview of the resources and applicable HTTP methods.”
 */
static void test_fae5b8592f3c_4a2db22a41ea_the_resources_are_the_deliveries_and_one_delivery(void)
{
    /* the two resources of figure 5.29.2.1-1 */
    CHECK_STR("3gpp-mbs-group-msg", NEF_API_NAME_MBS_GROUP_MSG);
    CHECK_STR("deliveries", NEF_RESOURCE_NAME_DELIVERIES);
    CHECK(nef_uri_is_northbound("/3gpp-mbs-group-msg/v1/deliveries"));
    CHECK(nef_uri_is_northbound("/3gpp-mbs-group-msg/v1/deliveries/abc"));
    CHECK(nef_gm_route("deliveries", NULL, NULL) == NEF_GM_ROUTE_DELIVERIES);
    CHECK(nef_gm_route("deliveries", "abc", NULL) == NEF_GM_ROUTE_DELIVERY);
    /* nothing is below an individual delivery, and no other resource is in the API */
    CHECK(nef_gm_route("deliveries", "abc", "x") == NEF_GM_ROUTE_NONE);
    CHECK(nef_gm_route("other", NULL, NULL) == NEF_GM_ROUTE_NONE);

    af_request_on("GET", "other", NULL, NULL, NULL);
    CHECK_INT(404, sent.status);
    CHECK_STR("RESOURCE_URI_STRUCTURE_NOT_FOUND", sent.cause);
    af_request_on("GET", NEF_RESOURCE_NAME_DELIVERIES, "abc", "x", NULL);
    CHECK_INT(404, sent.status);
    CHECK_STR("RESOURCE_URI_STRUCTURE_NOT_FOUND", sent.cause);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.5.4.1-1: “MbsServiceArea | 0..1 | Represents the internal MBS Service Area (i.e., in the form of a list of cell ID(s) and/or list of TAI(s)). |”
 */
static void test_045193c4dc39_the_internal_form_of_the_service_area_is_a_list_of_cells_and_tais(void)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *area = cJSON_Parse("{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}"), *internal = NULL;
    cJSON *doc = cJSON_Parse(AF_REQUEST);

    CHECK(nef_area_form(area) == NEF_AREA_FORM_INTERNAL);
    internal = nef_area_internal(area);
    CHECK(internal != NULL);
    CHECK(cJSON_Compare(internal, area, 1));
    cJSON_Delete(internal);
    cJSON_Delete(area);

    area = cJSON_Parse("{\"ncgiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"nrCellIds\":[\"000000001\"]}]}");
    CHECK(nef_area_form(area) == NEF_AREA_FORM_INTERNAL);
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "mbsServArea", area);
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 0);
    CHECK(nef_gm_check_area(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.5.4.1-1: “ExternalMbsServiceArea | 0..1 | Represents the external MBS Service Area (i.e., in the form of geographical area(s) or civic address(es)). |”
 */
static void test_6e55d5fdd957_the_external_form_of_the_service_area_is_translated_to_the_internal_one(void)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *area = cJSON_Parse("{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"}]}"), *internal = NULL, *tais = NULL;
    cJSON *doc = cJSON_Parse(AF_REQUEST);

    CHECK(nef_area_form(area) == NEF_AREA_FORM_EXTERNAL);
    internal = nef_area_internal(area);
    CHECK(internal != NULL);
    tais = internal ? cJSON_GetObjectItemCaseSensitive(internal, "taiList") : NULL;
    CHECK(cJSON_IsArray(tais) && cJSON_GetArraySize(tais) == 1);
    CHECK_STR("000001", str_of(cJSON_GetArrayItem(tais, 0), "tac"));
    cJSON_Delete(internal);
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "mbsServArea", area);
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 0);
    CHECK(nef_gm_check_area(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);

    /* the two forms are alternatives: an area in both is no MbsServArea */
    area = cJSON_Parse("{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}],"
            "\"civicAddressList\":[{\"country\":\"CH\"}]}");
    CHECK(nef_area_form(area) == NEF_AREA_FORM_INVALID);
    cJSON_Delete(area);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.7.3-1: “MBS_SERVICE_AREA_NOT_SUPPORTED | 403 Forbidden | The MBS Group Message Delivery creation/update request is rejected because the requested MBS Service Area is not supported by the 3GPP Core Network. |”
 */
static void test_81ee67cdfc93_an_area_that_is_not_supported_is_refused_403_with_the_application_error(void)
{
    nef_res_t *res = create_delivery(AF_REQUEST);
    char *id = ogs_strdup(res->res_id);
    const char *detail = NULL, *cause = NULL;
    cJSON *patch = cJSON_Parse("{\"mbsServArea\":{\"civicAddressList\":[{\"country\":\"XX\"}]}}");

    CHECK(nef_gm_check_area(patch, &detail, &cause) == 403);
    CHECK_STR("MBS_SERVICE_AREA_NOT_SUPPORTED", cause);
    cJSON_Delete(patch);

    /* an update request is refused the same way, and nothing is sent to the MBSF */
    mbsf_clear();
    af_request("PATCH", id, "{\"mbsServArea\":{\"civicAddressList\":[{\"country\":\"XX\"}]}}");
    CHECK_INT(403, sent.status);
    CHECK_STR("MBS_SERVICE_AREA_NOT_SUPPORTED", sent.cause);
    CHECK_INT(0, mbsf.requests);
    delete_delivery(id);
    ogs_free(id);
}

/*
 * TS 29.522 V19.7.0 clause 5.29.6: “The optional features listed in table 5.29.6-1 are defined for the MBSGroupMsgDelivery API. They shall be negotiated using the extensibility mechanism defined in clause 5.2.7 of 3GPP TS 29.122 [4].”
 */
static void test_ad448933d887_the_features_of_the_api_are_negotiated_with_supp_feat(void)
{
    cJSON *doc = cJSON_Parse(AF_REQUEST), *rep = NULL;
    char *text = NULL;
    nef_res_t *res = NULL;
    char *id = NULL;

    /* an AF that names a feature is answered with the supported features, and the API has none */
    cJSON_AddStringToObject(doc, "suppFeat", "7");
    text = cJSON_PrintUnformatted(doc);
    res = create_delivery(text);
    id = ogs_strdup(res->res_id);
    rep = sent_body();
    CHECK_STR("0", str_of(rep, "suppFeat"));
    cJSON_Delete(rep);
    delete_delivery(id);
    ogs_free(id);
    cJSON_free(text);
    cJSON_Delete(doc);

    /* an AF that names none is told none: the negotiation takes place when the AF starts it */
    res = create_delivery(AF_REQUEST);
    id = ogs_strdup(res->res_id);
    rep = sent_body();
    CHECK(cJSON_GetObjectItemCaseSensitive(rep, "suppFeat") == NULL);
    cJSON_Delete(rep);
    delete_delivery(id);
    ogs_free(id);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.5.2.3-1: “delStatus | boolean | C | 0..1 | Indicates the status of this MBS Group Message Delivery. - "true": Successful delivery. - "false": Failed delivery. This attribute shall be present only in MBS Group Message Delivery creation/modification responses. |”
 */
static void test_81033e11d922_the_delivery_status_is_not_taken_from_the_af_nor_given_by_get(void)
{
    cJSON *doc = cJSON_Parse(AF_REQUEST), *rep = NULL;
    char *text = NULL, *id = NULL;
    nef_res_t *res = NULL;

    cJSON_AddBoolToObject(doc, "delStatus", true);
    text = cJSON_PrintUnformatted(doc);
    res = create_delivery(text);
    id = ogs_strdup(res->res_id);
    /* the AF is not the source of the status: what it sent is not in the representation kept, and a GET does not carry it */
    af_request("GET", id, NULL);
    rep = sent_body();
    CHECK(cJSON_GetObjectItemCaseSensitive(rep, "delStatus") == NULL);
    cJSON_Delete(rep);
    af_request("GET", NULL, NULL);
    rep = sent_body();
    CHECK(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(rep, 0), "delStatus") == NULL);
    cJSON_Delete(rep);
    delete_delivery(id);
    ogs_free(id);
    cJSON_free(text);
    cJSON_Delete(doc);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.5.2.6-1: “delStatus | boolean | M | 1 | Indicate the status of Group Message Delivery. - "true": Successful delivery. - "false": Failed delivery. |”
 */
static void test_c760e39235e2_the_status_notification_has_the_boolean_delstatus(void)
{
    char *ok = nef_gm_af_notif(true), *failed = nef_gm_af_notif(false);
    cJSON *a = cJSON_Parse(ok), *b = cJSON_Parse(failed);

    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(a, "delStatus")));
    CHECK(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(b, "delStatus")));
    CHECK_INT(1, cJSON_GetArraySize(a));
    cJSON_Delete(a);
    cJSON_Delete(b);
    cJSON_free(ok);
    cJSON_free(failed);
}

/*
 * TS 29.522 V19.7.0 clause 5.29.4.2.3: “This method shall support the request data structures specified in table 5.29.4.2.3-1 and the response data structures and response codes specified in table 5.29.4.2.3-2.”
 * TS 29.522 V19.7.0 Table 5.29.4.2.3-1: “MbsGroupMsgDelStatusNotif | M | 1 | Represents the MBS Group Message Delivery Notification.”
 * TS 29.522 V19.7.0 Table 5.29.4.2.3-2: “n/a | | | 204 No Content | Successful case. The notification is successfully received and acknowledged.”
 */
static void test_1393aea1e64d_d00aff736a82_801097649e41_3be2f86cb24d_bd4182e35c51_the_status_is_posted_to_the_notification_uri_of_the_af(void)
{
    nef_res_t *res = create_delivery(AF_REQUEST);
    char *id = ogs_strdup(res->res_id);
    ogs_sbi_response_t *ack = NULL;
    cJSON *doc = NULL;

    af_notif_clear();
    /* the MBSF tells that the ingest session ended: the NEF acknowledges it and tells the AF at its notification URI */
    mbsf_notifies(id, "{\"eventNotifs\":[{\"statusEvent\":\"USER_DATA_ING_SESS_TERMINATED\"}]}");
    CHECK_INT(204, sent.status);
    CHECK_INT(1, af_notif.requests);
    CHECK_STR("POST", af_notif.method);
    CHECK_STR("http://127.0.0.9:9/notif", af_notif.uri);
    doc = af_notif.body ? cJSON_Parse(af_notif.body) : NULL;
    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(doc, "delStatus")));
    cJSON_Delete(doc);

    /* the AF accepts it with 204 No Content */
    ack = ogs_sbi_response_new();
    ack->status = 204;
    CHECK(af_notif.cb != NULL);
    CHECK_INT(OGS_OK, af_notif.cb ? af_notif.cb(OGS_OK, ack, NULL) : OGS_ERROR);
    CHECK_INT(1, af_notif.requests);

    /* a failure of the delivery is a notification with the status false, once */
    mbsf_notifies(id, "{\"eventNotifs\":[{\"statusEvent\":\"DATA_INGEST_FAILURE\"}]}");
    CHECK_INT(2, af_notif.requests);
    doc = af_notif.body ? cJSON_Parse(af_notif.body) : NULL;
    CHECK(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(doc, "delStatus")));
    cJSON_Delete(doc);
    mbsf_notifies(id, "{\"eventNotifs\":[{\"statusEvent\":\"DATA_INGEST_FAILURE\"}]}");
    CHECK_INT(2, af_notif.requests);
    af_notif_clear();
    delete_delivery(id);
    ogs_free(id);
}

/*
 * TS 29.522 V19.7.0 clause 5.29.5.1: “This clause specifies the application data model supported by the MBSGroupMsgDelivery API. Table 5.29.5.1-1 specifies the data types defined for the MBSGroupMsgDelivery API.”
 * TS 29.522 V19.7.0 clause 5.29.5.1: “Table 5.29.5.1-2 specifies data types re-used by the MBSGroupMsgDelivery API from other specifications, including a reference to their respective specifications, and when needed, a short description of their use within the MBSGroupMsgDelivery API.”
 */
static void test_785bda37c1fd_85271b3d9664_8e950949ade1_the_data_types_of_the_api_are_used_as_defined(void)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc = cJSON_Parse(AF_REQUEST), *patch = cJSON_Parse("{\"endTime\":\"2030-01-01T12:00:00Z\"}");
    char *notif = nef_gm_af_notif(true), *stored = NULL, *rep = NULL;
    cJSON *notif_doc = cJSON_Parse(notif), *rep_doc = NULL;

    /* MbsGroupMsgDel: the attributes of table 5.29.5.2.3-1 that the AF gives are kept; the NR RedCap UE information is a string */
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 0);
    cJSON_AddStringToObject(doc, "nrRedCapUeInfo", "NR_REDCAP_UE_ONLY");
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 0);
    stored = nef_gm_stored(doc);
    /* MbsGroupMsgDelPatch: table 5.29.5.2.5-1 */
    CHECK(nef_gm_check_patch(patch, &detail, &cause) == 0);
    /* MbsGroupMsgDelStatusNotif: table 5.29.5.2.6-1 */
    CHECK(cJSON_IsBool(cJSON_GetObjectItemCaseSensitive(notif_doc, "delStatus")));
    /* UserServiceDescription (reused): the announcement of the MBSF is in the representation as mbsUserServAnmt */
    rep = nef_gm_af_representation(stored, "{\"mbsUserServiceAnmt\":{\"name\":\"a\"}}");
    rep_doc = cJSON_Parse(rep);
    CHECK(cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(rep_doc, "mbsUserServAnmt")));
    CHECK_STR("NR_REDCAP_UE_ONLY", str_of(rep_doc, "nrRedCapUeInfo"));
    cJSON_Delete(rep_doc);
    cJSON_Delete(notif_doc);
    cJSON_Delete(patch);
    cJSON_Delete(doc);
    cJSON_free(notif);
    cJSON_free(stored);
    cJSON_free(rep);
}

/*
 * TS 29.522 V19.7.0 Table 5.29.2.2.3.2-3: “NOTE 1: The mandatory HTTP error status codes for the HTTP POST method listed in table 5.2.6-1 of 3GPP TS 29.122 [4] shall also apply. NOTE 2: Failure cases are described in clause 5.29.7.”
 * TS 29.122 V19.8.0 Table 5.2.6-1: “Response body | ProblemDetails | 1 | 400 Bad Request | Incorrect parameters were passed in the request. | GET, POST PUT, PATCH, DELETE”
 * TS 29.522 V19.7.0 Table 5.29.2.3.3.2-3: “NOTE 1: The mandatory HTTP error status codes for the HTTP PATCH method listed in table 5.2.6-1 of 3GPP TS 29.122 [4] shall also apply. NOTE 2: Failure cases are described in clause 5.29.7.”
 */
static void test_dd6a021c6120_3d64ef183105_the_mandatory_error_codes_of_the_post_and_the_patch_apply(void)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_sbi_response_t *response = NULL;
    nef_res_t *res = create_delivery(AF_REQUEST);
    char *id = ogs_strdup(res->res_id);
    int64_t now = 5000;

    /* 400: a body that is no MbsGroupMsgDel or MbsGroupMsgDelPatch */
    af_request("POST", NULL, "{\"extGroupId\":\"x\"}");
    CHECK_INT(400, sent.status);
    af_request("PATCH", id, "{\"endTime\":null}");
    CHECK_INT(400, sent.status);

    /* 403: an AF that the NEF does not know, for the POST */
    {
        cJSON *doc = cJSON_Parse(AF_REQUEST);
        char *text = NULL;

        cJSON_ReplaceItemInObjectCaseSensitive(doc, "afId", cJSON_CreateString("af-2"));
        text = cJSON_PrintUnformatted(doc);
        af_request("POST", NULL, text);
        CHECK_INT(403, sent.status);
        cJSON_free(text);
        cJSON_Delete(doc);
    }

    /* 404: a delivery that is not there, for the PATCH */
    af_request("PATCH", "no-such-delivery", "{\"endTime\":\"2030-01-01T12:00:00Z\"}");
    CHECK_INT(404, sent.status);

    /* 411: a body without a Content-Length header, for the POST and the PATCH */
    request->h.method = ogs_strdup("POST");
    request->h.uri = ogs_strdup("/3gpp-mbs-group-msg/v1/deliveries");
    request->http.content = ogs_strdup("{}");
    request->http.content_length = 2;
    response = nef_request_check(request, now);
    CHECK(response != NULL && response->status == 411);
    if (response) ogs_sbi_response_free(response);
    ogs_free(request->h.method);
    request->h.method = ogs_strdup("PATCH");
    response = nef_request_check(request, now);
    CHECK(response != NULL && response->status == 411);
    if (response) ogs_sbi_response_free(response);

    /* 415: a body of another media type than the API takes, for the POST and the PATCH */
    ogs_sbi_request_free(request);
    request = ogs_sbi_request_new();
    request->h.method = ogs_strdup("POST");
    request->h.uri = ogs_strdup("/3gpp-mbs-group-msg/v1/deliveries");
    request->http.content = ogs_strdup("{}");
    request->http.content_length = 2;
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, "text/plain");
    response = nef_media_type_check(request, NEF_API_NAME_MBS_GROUP_MSG, NEF_RESOURCE_NAME_DELIVERIES);
    CHECK(response != NULL && response->status == 415);
    if (response) ogs_sbi_response_free(response);
    ogs_free(request->h.method);
    request->h.method = ogs_strdup("PATCH");
    response = nef_media_type_check(request, NEF_API_NAME_MBS_GROUP_MSG, NEF_RESOURCE_NAME_DELIVERIES);
    CHECK(response != NULL && response->status == 415);
    if (response) ogs_sbi_response_free(response);
    ogs_sbi_request_free(request);

    /* 429: more requests in a second than the limit, for any method */
    nef_request_set(true, 1);
    request = ogs_sbi_request_new();
    request->h.method = ogs_strdup("POST");
    request->h.uri = ogs_strdup("/3gpp-mbs-group-msg/v1/deliveries");
    request->http.content_length = 0;
    response = nef_request_check(request, now + 10);
    CHECK(response == NULL);
    response = nef_request_check(request, now + 10);
    CHECK(response != NULL && response->status == 429);
    if (response) ogs_sbi_response_free(response);
    ogs_sbi_request_free(request);
    nef_request_set(true, 0);

    /* 500: the API is out of service, with the cause that tells the AF to select another NEF service */
    CHECK_INT(OGS_OK, nef_request_parse_unavailable("3gpp-mbs-group-msg"));
    request = ogs_sbi_request_new();
    request->h.method = ogs_strdup("PATCH");
    request->h.uri = ogs_strdup("/3gpp-mbs-group-msg/v1/deliveries/x");
    response = nef_request_check(request, now + 20);
    CHECK(response != NULL && response->status == 500);
    CHECK(response && response->http.content && strstr(response->http.content, "NF_SERVICE_FAILOVER"));
    if (response) ogs_sbi_response_free(response);
    ogs_sbi_request_free(request);
    nef_request_set_unavailable(false, 0);

    delete_delivery(id);
    ogs_free(id);
}

int main(void)
{
    if (nef_setup() != OGS_OK) {
        fprintf(stderr, "setup failed\n");
        return 2;
    }

    test_fae5b8592f3c_4a2db22a41ea_the_resources_are_the_deliveries_and_one_delivery();
    test_1254ee6f50e5_the_post_on_the_collection_creates_a_delivery();
    test_f08452ffe3ec_1f273ad7edc1_the_post_takes_an_mbsgroupmsgdel_and_answers_201_or_403();
    test_11b079032a37_the_201_has_the_representation_of_the_delivery_and_a_location_header();
    test_a845cff118ec_the_location_is_the_uri_of_the_new_delivery();
    test_485b77d993fa_c33e8ede632f_delref_identifies_the_delivery_and_the_collection_has_no_variable();
    test_b7085f84380e_the_get_on_the_collection_lists_the_deliveries_and_the_other_methods_are_refused();
    test_15ec0c4b2042_the_get_on_a_delivery_gives_it_and_an_unknown_one_is_not_found();
    test_457c305900bd_ece70848d0e8_fd2f87ec601c_a_modification_is_answered_200_with_the_updated_delivery();
    test_46464e4b1e3b_a_modification_has_a_body_of_the_type_mbsgroupmsgdelpatch();
    test_43767dfec15f_the_deletion_of_a_delivery_is_answered_204_and_removes_it();
    test_a32c0b4b069d_extgroupid_is_mandatory_in_a_delivery();
    test_8e454c52c222_payload_is_mandatory_in_a_delivery_and_is_bytes();
    test_fb7e939025e4_mbsservarea_is_mandatory_in_a_delivery();
    test_e1bd1cc1160a_starttime_is_mandatory_in_a_delivery_and_is_a_date_time();
    test_0e5b0828dc92_endtime_is_mandatory_in_a_delivery_and_is_a_date_time();
    test_b37761057776_notifuri_is_mandatory_in_a_delivery();
    test_a04606e2c2bc_payload_is_optional_in_a_modification();
    test_191f50728f53_starttime_is_optional_in_a_modification();
    test_897e09951815_endtime_is_optional_in_a_modification();
    test_2c5daf0a44b5_notifuri_is_optional_in_a_modification();
    test_0fb0d21aff62_mbsservarea_is_optional_in_a_modification_and_replaces_the_former();
    test_045193c4dc39_the_internal_form_of_the_service_area_is_a_list_of_cells_and_tais();
    test_6e55d5fdd957_the_external_form_of_the_service_area_is_translated_to_the_internal_one();
    test_81ee67cdfc93_an_area_that_is_not_supported_is_refused_403_with_the_application_error();
    test_ad448933d887_the_features_of_the_api_are_negotiated_with_supp_feat();
    test_81033e11d922_the_delivery_status_is_not_taken_from_the_af_nor_given_by_get();
    test_c760e39235e2_the_status_notification_has_the_boolean_delstatus();
    test_1393aea1e64d_d00aff736a82_801097649e41_3be2f86cb24d_bd4182e35c51_the_status_is_posted_to_the_notification_uri_of_the_af();
    test_785bda37c1fd_85271b3d9664_8e950949ade1_the_data_types_of_the_api_are_used_as_defined();
    test_dd6a021c6120_3d64ef183105_the_mandatory_error_codes_of_the_post_and_the_patch_apply();

    printf("nef-groupmsg-rows: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
