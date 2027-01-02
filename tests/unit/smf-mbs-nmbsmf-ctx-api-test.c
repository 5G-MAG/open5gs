/*
 * Row tests of the MB-SMF (src/smf) for the subscriptions to the events of the contexts of multicast MBS sessions (the
 * ContextStatusSubscribe and ContextStatusUnsubscribe operations of the Nmbsmf_MBSSession API, TS 29.532).
 *
 * The requests enter where an SBI server hands them to the SMF: smf_state_operational() with an SBI server event that
 * carries a real HTTP request (method, path, query parameters, headers, body) on a fake stream. The answer is what
 * the SBI server would send: status, headers and body. What the MB-SMF sends to a subscriber is caught where the
 * request goes to the client.
 *
 * Every test name carries the 12-hex id of the requirement row of board 84 that it proves.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-nmbsmf-ctx-api`.
 */

#include <ctype.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "smf-sm.h"
#include "sbi-path.h"
#include "pfcp-path.h"
#include "nmbsmf-handler.h"
#include "mbs-subsc.h"
#include "mbs-pcf.h"
#include "mbs-http.h"
#include "mbs-ctxsubsc.h"
#include "metrics.h"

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
    "    mbs:\n"
    "      mbs_sessions: 1024\n"
    "smf:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "        port: 7777\n"
    "  pfcp:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "    client:\n"
    "      upf:\n"
    "        - address: 127.0.0.7\n"
    "  gtpc:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  gtpu:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  session:\n"
    "    - subnet: 10.45.0.0/16\n"
    "      gateway: 10.45.0.1\n"
    "  dns:\n"
    "    - 8.8.8.8\n"
    "  mbsTmgiValidity: 600\n"
    "  nid: 0123456789A\n"
    "  info:\n"
    "    - s_nssai:\n"
    "        - sst: 1\n"
    "          sd: 1\n"
    "          dnn:\n"
    "            - internet\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 001\n"
    "            mnc: 01\n"
    "          tac: 1\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-mbs-nmbsmf-ctx-api-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-mbs-nmbsmf-ctx-api", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/smf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("smf") != OGS_OK) return OGS_ERROR;
    ogs_gtp_context_init(ogs_app()->pool.nf * OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    smf_context_init();
    if (ogs_gtp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_sbi_context_parse_config("smf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (smf_context_parse_config() != OGS_OK) return OGS_ERROR;
    {
        ogs_socknode_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_list);
        if (!node) return OGS_ERROR;
        ogs_pfcp_self()->pfcp_addr = node->addr;
    }
    return OGS_OK;
}

/* ---- the fake SBI stream: the requests go to smf_state_operational(), the answers are kept ---- */

typedef struct {
    ogs_sbi_stream_common_t common;
    bool open;
} fake_stream_t;

#define MAX_STREAMS 256
static fake_stream_t fake_streams[MAX_STREAMS];
static int num_streams;
static ogs_sbi_server_t *fake_server;
static ogs_sbi_server_actions_t fake_actions;

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    if (id < 1 || id > (ogs_pool_id_t)num_streams || !fake_streams[id - 1].open)
        return NULL;
    return &fake_streams[id - 1];
}

typedef struct {
    int status;                 /* 0: no answer */
    char *location;
    char *allow;
    char *content_type;
    char *body;
    int count;                  /* answers sent on the stream */
} answer_t;
static answer_t answer;

static void answer_clear(void)
{
    ogs_free(answer.location);
    ogs_free(answer.allow);
    ogs_free(answer.content_type);
    ogs_free(answer.body);
    memset(&answer, 0, sizeof(answer));
}

static bool fake_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *v;

    (void)stream;
    answer_clear();
    answer.status = response->status;
    if ((v = ogs_sbi_header_get(response->http.headers, OGS_SBI_LOCATION))) answer.location = ogs_strdup(v);
    if ((v = ogs_sbi_header_get(response->http.headers, OGS_SBI_ALLOW))) answer.allow = ogs_strdup(v);
    if ((v = ogs_sbi_header_get(response->http.headers, OGS_SBI_CONTENT_TYPE))) answer.content_type = ogs_strdup(v);
    if (response->http.content) answer.body = ogs_strdup(response->http.content);
    answer.count++;
    ogs_sbi_response_free(response);
    return true;
}

/* The request as an SBI server hands it over: path and query parameters apart, as the client of the consumer built them */
static void drive(const char *method, const char *path, const char *content_type, const char *body,
        const char *param_name, const char *param_value)
{
    fake_stream_t *stream = &fake_streams[num_streams];
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    smf_event_t e;
    ogs_fsm_t fsm;

    ogs_assert(num_streams < MAX_STREAMS);
    memset(stream, 0, sizeof(*stream));
    stream->common.id = ++num_streams;
    stream->common.server = fake_server;
    stream->open = true;

    answer_clear();
    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup(path);
    if (param_name)
        ogs_sbi_header_set(request->http.params, param_name, param_value);
    if (body) {
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, content_type ? content_type : OGS_SBI_CONTENT_JSON_TYPE);
    }

    memset(&e, 0, sizeof(e));
    memset(&fsm, 0, sizeof(fsm));
    e.h.id = OGS_EVENT_SBI_SERVER;
    e.h.sbi.request = request;
    e.h.sbi.data = OGS_UINT_TO_POINTER(stream->common.id);
    smf_state_operational(&fsm, &e);
    ogs_sbi_request_free(request);
}

static cJSON *answer_json(void)
{
    return answer.body ? cJSON_Parse(answer.body) : NULL;
}

static const char *json_cause(void)
{
    static char cause[64];
    cJSON *json = answer_json();
    cJSON *item = json ? cJSON_GetObjectItem(json, "cause") : NULL;

    cause[0] = 0;
    if (item && cJSON_IsString(item))
        ogs_cpystrn(cause, item->valuestring, sizeof(cause));
    if (json) cJSON_Delete(json);
    return cause;
}

/* ---- what the MB-SMF sends to a subscriber is caught ---- */

#define MAX_SENT 16
typedef struct {
    char *method;
    char *uri;
    char *content;
} notified_t;
static notified_t notified[MAX_SENT];
static int num_notified;

static void notified_clear(void)
{
    int i;

    for (i = 0; i < num_notified && i < MAX_SENT; i++) {
        ogs_free(notified[i].method);
        ogs_free(notified[i].uri);
        ogs_free(notified[i].content);
    }
    memset(notified, 0, sizeof(notified));
    num_notified = 0;
}

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data);
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    (void)client;
    (void)client_cb;
    (void)data;
    if (num_notified < MAX_SENT) {
        notified[num_notified].method = request->h.method ? ogs_strdup(request->h.method) : NULL;
        notified[num_notified].uri = request->h.uri ? ogs_strdup(request->h.uri) : NULL;
        notified[num_notified].content = request->http.content ? ogs_strdup(request->http.content) : NULL;
        num_notified++;
    }
    /* the request stays with the caller, as it does when it goes to the client */
    return true;
}

/* ---- Nmbsmf_MBSSession: the subscriptions to the events of the contexts of multicast MBS sessions ---- */

#define SESSIONS_PATH "/nmbsmf-mbssession/v1/mbs-sessions"
#define CTX_SUBSCS_PATH SESSIONS_PATH "/contexts/subscriptions"
#define NOTIFY_URI "http://127.0.91.50:9000/notify"
#define PLMN_MEMBER "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define CONSUMER_INSTANCE_ID "2f0d1d6c-9b5e-4a43-8c9e-6a3f4a0c1b11"

/* A multicast MBS session as the Create handler leaves it */
static smf_mbs_sess_t *new_multicast_session(void)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    smf_mbs_sess_t *mbs_sess;

    ogs_free(expiration);
    if (!tmgi) return NULL;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "MULTICAST", NULL, NULL, false, NULL);
    if (!mbs_sess) return NULL;
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    smf_mbs_sess_create_mbs_data_forwarding(mbs_sess);
    return mbs_sess;
}

/* The ContextStatusSubscribeReqData for the session of \p service_id with the events \p events (JSON) and \p extra members of the subscription */
static char *ctx_subscribe_body(const char *service_id, const char *events, const char *extra)
{
    return ogs_msprintf("{\"subscription\":{\"nfcInstanceId\":\"" CONSUMER_INSTANCE_ID "\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\","
            PLMN_MEMBER "}},\"eventList\":[%s],\"notifyUri\":\"" NOTIFY_URI "\"%s}}", service_id, events, extra ? extra : "");
}

static const char *location_id(void)
{
    const char *last = answer.location ? strrchr(answer.location, '/') : NULL;

    return last ? last + 1 : NULL;
}

static smf_mbs_ctx_subsc_t *ctx_subscribe(smf_mbs_sess_t *mbs_sess, const char *events, const char *extra)
{
    char *body = ctx_subscribe_body(mbs_sess->tmgi->mbs_service_id, events, extra);

    drive("POST", CTX_SUBSCS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    return answer.status == OGS_SBI_HTTP_STATUS_CREATED && location_id() ? smf_mbs_ctx_subsc_find_by_id(location_id()) : NULL;
}

/*
- TS 29.532 V19.3.0 clause 6.2.3.6.1: "This resource represents the collection of the individual subscriptions for MBS contexts created in the MB-SMF."
- TS 29.532 V19.3.0 Table 6.2.3.6.3.1-2: "ContextStatusSubscribeReqData | M | 1 | Data within the ContextStatusSubscribe Request"
- TS 29.532 V19.3.0 clause 5.3.2.9.2: “2a. On success, the MB-SMF shall return a "201 Created" response, with an HTTP Location header providing the URI of the newly created resource. The content of the POST response (ContextStatusSubscribeRspData structure) shall include a representation of the created subscription. If the NF Service Consumer has included more than one event in the subscription creation request and some of the events cannot be subscribed, the MB-SMF shall accept the request and indicate the successfully subscribed event(s) in the response.”
- TS 29.532 V19.3.0 Table 6.2.3.6.3.1-5: "Location | string | M | 1 | Contains the URI of the newly created resource, according to the structure: {apiRoot}/nmbsmf-mbssession/<apiVersion>/mbs-sessions/contexts/subscriptions/{subscriptionId}"
- TS 29.532 V19.3.0 clause 6.2.3.7.2: "This resource shall support the resource URI variables defined in table 6.2.3.7.2-1."
- TS 29.532 V19.3.0 Table 6.2.3.7.2-1: "subscriptionId | string | Subscription identifier assigned by the MB-SMF during the creation of the subscription"
 * A POST on the collection of the context subscriptions creates one: 201 Created, the Location holds the URI of the new
 * subscription under the apiRoot, with the subscriptionId that the MB-SMF assigned, and the content is the ContextStatusSubscribeRspData
 * with the representation of the subscription.
 */
static void test_19ed7e78d24f_2534804cf62e_1f7b5c672ae2_574980276ffe_post_creates_a_subscription_and_answers_201_with_its_location_and_representation(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    cJSON *json, *sub, *events, *event;
    char *expected;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", ",\"notifyCorrelationId\":\"corr-1\"");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(subsc != NULL);
    if (!subsc) return;
    expected = ogs_msprintf("http://127.0.0.4:7777" CTX_SUBSCS_PATH "/%s", subsc->id);
    CHECK_STR(expected, answer.location);
    ogs_free(expected);
    CHECK_STR(NOTIFY_URI, subsc->notify_uri);

    json = answer_json();
    sub = json ? cJSON_GetObjectItemCaseSensitive(json, "subscription") : NULL;
    CHECK(sub != NULL);
    if (sub) {
        events = cJSON_GetObjectItemCaseSensitive(sub, "eventList");
        event = events ? cJSON_GetArrayItem(events, 0) : NULL;
        CHECK(events && cJSON_GetArraySize(events) == 1);
        CHECK(event && cJSON_GetObjectItemCaseSensitive(event, "eventType") &&
                strcmp(cJSON_GetObjectItemCaseSensitive(event, "eventType")->valuestring, "STATUS_INFO") == 0);
        CHECK_STR(NOTIFY_URI, cJSON_GetObjectItemCaseSensitive(sub, "notifyUri") ?
                cJSON_GetObjectItemCaseSensitive(sub, "notifyUri")->valuestring : NULL);
        CHECK_STR("corr-1", cJSON_GetObjectItemCaseSensitive(sub, "notifyCorrelationId") ?
                cJSON_GetObjectItemCaseSensitive(sub, "notifyCorrelationId")->valuestring : NULL);
    }
    if (json) cJSON_Delete(json);
}

/*
- TS 29.532 V19.3.0 Table 6.2.3.6.3.1-3: “ProblemDetails | O | 0..1 | 404 Not Found | When used to represent an unsuccessful subscription to MBS session context, the "cause" attribute of the "ProblemDetails" may be used to include one of the following application error codes: - UNKNOWN_MBS_SESSION, if indicated the MBS session is not found in the MB-SMF.”
- TS 29.532 V19.3.0 Table 6.2.3.6.3.1-1: "n/a | | | | |"
 * The cause UNKNOWN_MBS_SESSION is that of a session that the MB-SMF does not hold or that is not a multicast one; the POST has
 * no query parameter, and the collection offers the POST only.
 */
static void test_2eace716cebd_661113dd9a63_5cd65694c1fd_the_subscribe_refusals_and_the_collection_have_the_documented_form(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    char *body;
    int subscriptions;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subscriptions = ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list);

    body = ctx_subscribe_body("ABCDEF", "{\"eventType\":\"STATUS_INFO\"}", NULL);
    drive("POST", CTX_SUBSCS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_MBS_SESSION", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list) == subscriptions);

    body = ctx_subscribe_body(mbs_sess->tmgi->mbs_service_id, "{\"eventType\":\"STATUS_INFO\"}", NULL);
    drive("POST", CTX_SUBSCS_PATH, NULL, body, "no-such-parameter", "1");
    ogs_free(body);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("INVALID_QUERY_PARAM", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list) == subscriptions);

    drive("PATCH", CTX_SUBSCS_PATH, "application/json-patch+json", "[]", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED);
}

/*
- TS 29.532 V19.3.0 clause 5.3.2.9.2: "If the NF Service Consumer has requested One-time Reporting and if the MB-SMF has included the current status of the events subscribed in the response, then the MB-SMF shall not do any subsequent event notification for the subscribed events."
- TS 29.532 V19.3.0 clause 5.3.2.9.2: "- the GTP-U Common TEID (C-TEID, see 3GPP TS 29.281 [17]) and the related IP multicast source address of the MB-UPF, for data reception over N19mb using multicast transport, if IP multicast transport may apply over N19mb;"
- TS 29.532 V19.3.0 clause 5.3.2.9.2: "- Expiry time after which the subscription becomes invalid, determined based on operator policies and taking into account the expiry time included in the request if any. If an expiry time was included in the request, then the expiry time returned in the response should be less than or equal to that value. The NF Service Consumer may update the subscription before the Expiry time to extend the subscription lifetime. Once the subscription expires, if the NF Service Consumer wants to keep receiving notifications, it shall create a new subscription in the MB-SMF. If the expiry time is not included in the response, the NF Service Consumer shall consider the subscription to be valid without an expiry time."
 * A One-time Reporting subscription with an Immediate Report gets the current status in the response and no later notification of
 * that event, while a continuous subscription of it is notified; the response also holds the C-TEID and the multicast source of
 * the MB-UPF when the session has them, and the expiry time that is returned is the one of the request or an earlier one.
 */
static void test_252ca921d000_f35a9b4b3bd1_a15c946635dc_584179b2c3d0_f6ddbf8950a6_a_one_time_subscription_with_an_immediate_report_is_not_notified_again(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *once, *always;
    cJSON *json, *list, *info, *sub, *expiry;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.dest_ip_addr.len = OGS_IPV4_LEN;
    mbs_sess->ll_ssm.dest_ip_addr.addr = inet_addr("232.1.1.1");
    mbs_sess->ll_ssm.src_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.src_ip_addr.len = OGS_IPV4_LEN;
    mbs_sess->ll_ssm.src_ip_addr.addr = inet_addr("10.20.30.1");
    mbs_sess->c_teid = 0x1234;

    once = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\",\"reportingMode\":\"ONE_TIME\",\"immediateReportInd\":true}",
            ",\"expiryTime\":\"2099-01-01T00:00:00Z\"");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && once != NULL);
    json = answer_json();
    list = json ? cJSON_GetObjectItemCaseSensitive(json, "reportList") : NULL;
    info = json ? cJSON_GetObjectItemCaseSensitive(json, "mbsContextInfo") : NULL;
    sub = json ? cJSON_GetObjectItemCaseSensitive(json, "subscription") : NULL;
    expiry = sub ? cJSON_GetObjectItemCaseSensitive(sub, "expiryTime") : NULL;
    /* the current status of the event is in the response */
    CHECK(list != NULL && cJSON_GetArraySize(list) == 1);
    /* the C-TEID and the multicast source address of the MB-UPF */
    CHECK(info != NULL && cJSON_GetObjectItemCaseSensitive(info, "cTeid") != NULL &&
            (int)cJSON_GetObjectItemCaseSensitive(info, "cTeid")->valuedouble == 4660);
    CHECK(info != NULL && cJSON_GetObjectItemCaseSensitive(info, "llSsm") != NULL);
    /* the expiry time of the response is not later than the one of the request */
    CHECK(expiry != NULL && cJSON_IsString(expiry) && strcmp(expiry->valuestring, "2099-01-01T00:00:00Z") <= 0);
    if (json) cJSON_Delete(json);

    always = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && always != NULL);

    notified_clear();
    smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_STATUS_INFO, NULL);
    CHECK(num_notified == 1);
    if (num_notified >= 1) {
        CHECK_STR("POST", notified[0].method);
        CHECK_STR(NOTIFY_URI, notified[0].uri);
    }
}

/*
- TS 29.532 V19.3.0 Table 6.2.3.7.3.1-3: "ContextStatusSubscription | M | 1 | 200 OK | Upon success, a response body shall be returned containing the updated Context Status Subscription."
- TS 29.532 V19.3.0 Table 6.2.3.7.3.1-2: "array(PatchItem) | M | 1 | It shall contain the list of changes to be made to the Context Status Subscription (i.e. ContextStatusSubscription data type), according to the JSON PATCH format specified in IETF RFC 6902 [16]."
 * The PATCH of an individual subscription modifies it: 200 OK with the updated ContextStatusSubscription; the MBS session ID
 * is not modifiable.
 */
static void test_5dd1b2a32923_1635abaae8b0_7de797d30c62_bb93fcbba261_28df517a528b_a_patch_of_the_subscription_answers_200_with_the_updated_subscription(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    cJSON *json;
    char *path;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", NULL);
    CHECK(subsc != NULL);
    if (!subsc) return;
    path = ogs_msprintf(CTX_SUBSCS_PATH "/%s", subsc->id);

    drive("PATCH", path, "application/json-patch+json",
            "[{\"op\":\"replace\",\"path\":\"/notifyUri\",\"value\":\"http://127.0.91.53:9300/x\"}]", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK_STR("http://127.0.91.53:9300/x", subsc->notify_uri);
    json = answer_json();
    CHECK(json != NULL && cJSON_GetObjectItemCaseSensitive(json, "notifyUri") != NULL &&
            strcmp(cJSON_GetObjectItemCaseSensitive(json, "notifyUri")->valuestring, "http://127.0.91.53:9300/x") == 0);
    CHECK(json != NULL && cJSON_GetObjectItemCaseSensitive(json, "eventList") != NULL);
    if (json) cJSON_Delete(json);

    drive("PATCH", path, "application/json-patch+json",
            "[{\"op\":\"replace\",\"path\":\"/mbsSessionId\",\"value\":{\"tmgi\":{\"mbsServiceId\":\"123456\"," PLMN_MEMBER "}}}]", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    ogs_free(path);
}

/*
- TS 29.532 V19.3.0 clause 6.2.3.7.3.2: "This method deletes an individual subscription resource for an MBS context in the MB-SMF."
- TS 29.532 V19.3.0 Table 6.2.3.7.3.2-3: "n/a | | | 204 No Content | Successful deletion"
 * The DELETE of an individual subscription ends it: 204 No Content, and the subscription is gone.
 */
static void test_761b4ac5f0b6_4f1e10ce6e1f_a87ad67a443a_db52ed9ed387_a_delete_of_the_subscription_answers_204_and_ends_it(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    char *path, *id;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", NULL);
    CHECK(subsc != NULL);
    if (!subsc) return;
    id = ogs_strdup(subsc->id);
    path = ogs_msprintf(CTX_SUBSCS_PATH "/%s", id);
    drive("DELETE", path, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && answer.body == NULL);
    CHECK(smf_mbs_ctx_subsc_find_by_id(id) == NULL);
    drive("DELETE", path, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    ogs_free(path);
    ogs_free(id);
}

/*
- TS 29.532 V19.3.0 Table 6.2.3.1-1: "Subscriptions collection for MBS contexts | /mbs-sessions/contexts/subscriptions | POST | ContextStatusSubscribe (to create a subscription) (NOTE 2)"
- TS 29.532 V19.3.0 Table 6.2.3.1-1: "Individual subscription for an MBS context | /mbs-sessions/contexts/subscriptions/{subscriptionId} | DELETE | ContextStatusUnsubscribe"
 * The resource URI structure of the Nmbsmf_MBSSession API: besides the resources of the MBS sessions and of their status
 * subscriptions, the context update operation, the subscriptions collection for MBS contexts and the individual subscription for an
 * MBS context are served under {apiRoot}/nmbsmf-mbssession/{apiVersion}/mbs-sessions.
 */
static void test_51bc6c2cf70b_436839373930_the_resource_uri_structure_has_the_context_subscriptions_besides_the_others(void)
{
    /* each request reaches the handler of its resource: the refusal that only that handler gives names it */
    drive("POST", SESSIONS_PATH, NULL, "{\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"snssai\":{\"sst\":1}}}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("ERROR_INPUT_PARAMETERS", json_cause());
    drive("POST", SESSIONS_PATH "/contexts/update", NULL,
            "{\"nfcInstanceId\":\"" CONSUMER_INSTANCE_ID "\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"123456\","
            PLMN_MEMBER "}}}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_TMGI", json_cause());
    drive("POST", SESSIONS_PATH "/subscriptions", NULL, "{}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    {
        char *body = ctx_subscribe_body("ABCDEF", "{\"eventType\":\"STATUS_INFO\"}", NULL);

        drive("POST", CTX_SUBSCS_PATH, NULL, body, NULL, NULL);
        ogs_free(body);
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
        CHECK_STR("UNKNOWN_MBS_SESSION", json_cause());
    }
    drive("PATCH", SESSIONS_PATH "/no-such-reference", "application/json-patch+json", "[]", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND && strcmp(json_cause(), "UNKNOWN_MBS_SESSION") == 0);
    drive("PATCH", SESSIONS_PATH "/subscriptions/no-such-id", "application/json-patch+json", "[]", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    drive("PATCH", CTX_SUBSCS_PATH "/no-such-id", "application/json-patch+json", "[]", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND && answer.body && strstr(answer.body, "context subscription") != NULL);
    drive("DELETE", CTX_SUBSCS_PATH "/no-such-id", NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND && answer.body && strstr(answer.body, "context subscription") != NULL);
}

/*
- TS 29.500 V19.7.1 clause 5.2.7.2: “If the NF supports the HTTP method for several resources in the API, but not for the target resource of a given HTTP request, the NF shall reject the request with the HTTP status code "405 Method Not Allowed" and shall include in the response an Allow header field containing the supported method(s) for that resource.”
- TS 29.532 V19.3.0 Table 6.2.3.1-1: "Individual subscription for an MBS context | /mbs-sessions/contexts/subscriptions/{subscriptionId} | PATCH | ContextStatusSubscribe (to update or renew a subscription)"
- TS 29.532 V19.3.0 Table 6.2.3.1-1: "Individual subscription for an MBS context | /mbs-sessions/contexts/subscriptions/{subscriptionId} | DELETE | ContextStatusUnsubscribe"
 * A method that the individual subscription for an MBS context does not have is refused with 405 and the Allow header field
 * lists the methods that it has, PATCH and DELETE (not POST, which is the method of the collection).
 */
static void test_a_method_that_the_individual_context_subscription_does_not_have_is_refused_with_its_methods_in_allow(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    char *path;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", NULL);
    CHECK(subsc != NULL);
    if (!subsc) return;
    path = ogs_msprintf(CTX_SUBSCS_PATH "/%s", subsc->id);
    drive("POST", path, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED);
    CHECK_STR("PATCH, DELETE", answer.allow);
    ogs_free(path);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }
    smf_metrics_init();

    memset(&fake_actions, 0, sizeof(fake_actions));
    fake_actions.send_response = fake_send_response;
    fake_server = ogs_list_first(&ogs_sbi_self()->server_list);
    ogs_assert(fake_server);
    fake_server->actions = &fake_actions;

    test_19ed7e78d24f_2534804cf62e_1f7b5c672ae2_574980276ffe_post_creates_a_subscription_and_answers_201_with_its_location_and_representation();
    test_2eace716cebd_661113dd9a63_5cd65694c1fd_the_subscribe_refusals_and_the_collection_have_the_documented_form();
    test_252ca921d000_f35a9b4b3bd1_a15c946635dc_584179b2c3d0_f6ddbf8950a6_a_one_time_subscription_with_an_immediate_report_is_not_notified_again();
    test_5dd1b2a32923_1635abaae8b0_7de797d30c62_bb93fcbba261_28df517a528b_a_patch_of_the_subscription_answers_200_with_the_updated_subscription();
    test_761b4ac5f0b6_4f1e10ce6e1f_a87ad67a443a_db52ed9ed387_a_delete_of_the_subscription_answers_204_and_ends_it();
    test_51bc6c2cf70b_436839373930_the_resource_uri_structure_has_the_context_subscriptions_besides_the_others();
    test_a_method_that_the_individual_context_subscription_does_not_have_is_refused_with_its_methods_in_allow();

    answer_clear();
    notified_clear();
    printf("smf-mbs-nmbsmf-ctx-api: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
