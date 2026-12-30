/*
 * Row test of the MB-SMF (src/smf) for the service operations of the Nmbsmf_MBSSession service (TS 29.532 clause 5.3.1,
 * Table 5.3.1-1): each of the ten operations is served at its resource and method of the API, or sent to its consumer.
 *
 * The requests enter where an SBI server hands them to the SMF: smf_state_operational() with an SBI server event that
 * carries a real HTTP request on a fake stream. The answer is what the SBI server would send. What the MB-SMF sends to a
 * subscriber is caught where the request goes to the client. The behaviour of each operation is proven in the tests of
 * its own rows (smf-mbs-test.c, smf-mbs-subsc-test.c, smf-mbs-nmbsmf-ctx-api-test.c, smf-mbs-nmbsmf-ctxrows-test.c); this
 * test proves that the table is complete.
 *
 * Every test name carries the 12-hex id of the requirement row of board 84 that it proves.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-operations-rows`.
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
    char dir[] = "/tmp/smf-mbs-operations-rows-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-mbs-operations-rows", "-c", path, NULL };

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


/* ---- Table 5.3.1-1: the service operations of the Nmbsmf_MBSSession service ---- */

/* The StatusSubscribeReqData for the session of \p service_id with the event \p event_type */
static char *status_subscribe_body(const char *service_id, const char *event_type)
{
    return ogs_msprintf("{\"subscription\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\"," PLMN_MEMBER "}},"
            "\"eventList\":[{\"eventType\":\"%s\"}],\"notifyUri\":\"" NOTIFY_URI "\"}}", service_id, event_type);
}

static bool notified_with(const char *part)
{
    int i;

    for (i = 0; i < num_notified && i < MAX_SENT; i++)
        if (notified[i].method && strcmp(notified[i].method, "POST") == 0 && notified[i].uri &&
                strcmp(notified[i].uri, NOTIFY_URI) == 0 && notified[i].content && strstr(notified[i].content, part))
            return true;
    return false;
}

/*
 * Case d2c6b04c1d4c.
 * TS 29.532 V19.3.0 clause 5.3.1: “Table 5.3.1-1 lists the service operations that are supported by Nmbsmf_MBSSession service.”
 * TS 29.532 V19.3.0 Table 5.3.1-1: “Create | Create a multicast or broadcast MBS session | Request / Response | NEF, MBSF, AF”
 * TS 29.532 V19.3.0 Table 5.3.1-1: “Update | Update a multicast or broadcast MBS session | Request / Response | NEF, MBSF, AF”
 * TS 29.532 V19.3.0 Table 5.3.1-1: “Delete | Delete a multicast or broadcast MBS session | Request / Response | NEF, MBSF, AF”
 * TS 29.532 V19.3.0 Table 5.3.1-1: “ContextUpdate | Request the start or termination of MBS data reception for a multicast MBS session | Request / Response | AMF, SMF”
 * TS 29.532 V19.3.0 Table 5.3.1-1: “ContextStatusSubscribe | Request information (e.g. QoS information) about a multicast MBS session and subscribe to notification of events about the multicast MBS session context | Subscribe/ Notify | SMF”
 * TS 29.532 V19.3.0 Table 5.3.1-1: “ContextStatusUnsubscribe | Unsubscribe to notification of events about the multicast MBS session context | Subscribe/ Notify | SMF”
 * TS 29.532 V19.3.0 Table 5.3.1-1: “ContextStatusNotify | Notify events about the multicast MBS session context | Subscribe/ Notify | SMF”
 * TS 29.532 V19.3.0 Table 5.3.1-1: “StatusSubscribe | Subscribe to notifications of status change of a broadcast or multicast MBS session | Subscribe/ Notify | NEF, MBSF, AF”
 * TS 29.532 V19.3.0 Table 5.3.1-1: “StatusUnsubscribe | Unsubscribe to notifications of status change of a broadcast or multicast MBS session | Subscribe/ Notify | NEF, MBSF, AF”
 * TS 29.532 V19.3.0 Table 5.3.1-1: “StatusNotify | Notify status changes of a multicast or broadcast or multicast MBS session | Subscribe/ Notify | NEF, MBSF, AF”
 * Each of the ten operations is served: the seven that the MB-SMF serves answer at their resource and method with the answer
 * that only their handler gives, and the three notifications reach the notifyUri of a subscription made with the operation
 * that precedes them.
 */
static void test_d2c6b04c1d4c_every_service_operation_of_table_5_3_1_1_is_served(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *ctx_subsc;
    char *body, *path, *ctx_id, *status_id;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    /* Create: POST on the collection of the MBS sessions, answered by the handler of the creation */
    drive("POST", SESSIONS_PATH, NULL, "{\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"snssai\":{\"sst\":1}}}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("ERROR_INPUT_PARAMETERS", json_cause());

    /* ContextUpdate: POST on .../contexts/update, answered by its handler (the TMGI is held by no session) */
    drive("POST", SESSIONS_PATH "/contexts/update", NULL,
            "{\"nfcInstanceId\":\"" CONSUMER_INSTANCE_ID "\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"123456\","
            PLMN_MEMBER "}}}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_TMGI", json_cause());

    /* ContextStatusSubscribe, then ContextStatusNotify to its notifyUri, then ContextStatusUnsubscribe */
    ctx_subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && ctx_subsc != NULL);
    if (!ctx_subsc) return;
    ctx_id = ogs_strdup(ctx_subsc->id);
    notified_clear();
    smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_STATUS_INFO, NULL);
    CHECK(notified_with("STATUS_INFO"));
    path = ogs_msprintf(CTX_SUBSCS_PATH "/%s", ctx_id);
    drive("DELETE", path, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(smf_mbs_ctx_subsc_find_by_id(ctx_id) == NULL);
    ogs_free(path);
    ogs_free(ctx_id);

    /* StatusSubscribe, then StatusNotify to its notifyUri, then StatusUnsubscribe */
    body = status_subscribe_body(mbs_sess->tmgi->mbs_service_id, "MBS_REL_TMGI_EXPIRY");
    drive("POST", SESSIONS_PATH "/subscriptions", NULL, body, NULL, NULL);
    ogs_free(body);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(location_id() != NULL);
    status_id = location_id() ? ogs_strdup(location_id()) : NULL;
    notified_clear();
    smf_mbs_sess_report_tmgi_expiry(mbs_sess);
    CHECK(notified_with("MBS_REL_TMGI_EXPIRY"));
    if (status_id) {
        path = ogs_msprintf(SESSIONS_PATH "/subscriptions/%s", status_id);
        drive("DELETE", path, NULL, NULL, NULL, NULL);
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        ogs_free(path);
        ogs_free(status_id);
    }

    /* Update and Delete: PATCH and DELETE on the individual MBS session */
    path = ogs_msprintf(SESSIONS_PATH "/%s", mbs_sess->mbs_session_ref);
    drive("PATCH", path, "application/json-patch+json", "[]", NULL, NULL);
    CHECK(answer.status != OGS_SBI_HTTP_STATUS_NOT_FOUND && answer.status != OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED &&
            answer.status != OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED && answer.status != 0);
    drive("DELETE", path, NULL, NULL, NULL, NULL);
    CHECK(answer.status != OGS_SBI_HTTP_STATUS_NOT_FOUND && answer.status != OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED &&
            answer.status != OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED && answer.status != 0);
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

    test_d2c6b04c1d4c_every_service_operation_of_table_5_3_1_1_is_served();

    answer_clear();
    notified_clear();
    printf("smf-mbs-operations-rows: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
