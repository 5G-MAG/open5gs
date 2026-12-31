/*
 * Row tests of the MB-SMF (src/smf), second set, for the subscriptions to the events of the contexts of multicast MBS sessions
 * (the ContextStatusSubscribe operation and the ContextStatusNotify notification of the Nmbsmf_MBSSession API, TS 29.532): the
 * resources, and the data types of clause 6.2.6.2 (ContextStatusSubscription, ContextStatusEvent, ContextStatusSubscribeRspData,
 * MbsContextInfo, ContextStatusEventReport, QosInfo, QosFlowAddModifyRequestItem, QosFlowProfile,
 * MulticastTransportAddressChangeInfo) as the MB-SMF builds them.
 *
 * The requests enter where an SBI server hands them to the SMF: smf_state_operational() with an SBI server event that
 * carries a real HTTP request (method, path, query parameters, headers, body) on a fake stream. The answer is what
 * the SBI server would send: status, headers and body. What the MB-SMF sends to a subscriber is caught where the
 * request goes to the client.
 *
 * Every test name carries the 12-hex id of the requirement row of board 84 that it proves.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-nmbsmf-ctxrows`.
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
    char dir[] = "/tmp/smf-mbs-nmbsmf-ctxrows-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-mbs-nmbsmf-ctxrows", "-c", path, NULL };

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


/* ---- what the schemas of TS29532_Nmbsmf_MBSSession.yaml and TS29571_CommonData.yaml say of the members of a data type ---- */

static cJSON *jget(cJSON *object, const char *name)
{
    return object ? cJSON_GetObjectItemCaseSensitive(object, name) : NULL;
}

static const char *jstr(cJSON *object, const char *name)
{
    cJSON *member = jget(object, name);

    return cJSON_IsString(member) ? member->valuestring : NULL;
}

/* An object that has no member that the schema of its type lacks, and every member the schema requires */
static bool members_conform(cJSON *object, const char *const *allowed, const char *const *required)
{
    cJSON *member;
    int i;

    if (!cJSON_IsObject(object))
        return false;
    cJSON_ArrayForEach(member, object) {
        bool known = false;

        for (i = 0; allowed[i]; i++)
            if (member->string && strcmp(member->string, allowed[i]) == 0)
                known = true;
        if (!known) {
            fprintf(stderr, "member [%s] is not in the schema\n", member->string ? member->string : "?");
            return false;
        }
    }
    for (i = 0; required[i]; i++)
        if (!jget(object, required[i])) {
            fprintf(stderr, "member [%s] is required by the schema\n", required[i]);
            return false;
        }
    return true;
}

static const char *const CONTEXT_STATUS_SUBSCRIPTION[] = { "nfcInstanceId", "mbsSessionId", "eventList", "notifyUri",
    "notifyCorrelationId", "expiryTime", NULL };
static const char *const CONTEXT_STATUS_SUBSCRIPTION_REQUIRED[] = { "nfcInstanceId", "mbsSessionId", "eventList", "notifyUri", NULL };
static const char *const CONTEXT_STATUS_EVENT[] = { "eventType", "immediateReportInd", "reportingMode", NULL };
static const char *const CONTEXT_STATUS_EVENT_REQUIRED[] = { "eventType", NULL };
static const char *const CONTEXT_STATUS_SUBSCRIBE_RSP_DATA[] = { "subscription", "reportList", "mbsContextInfo", NULL };
static const char *const CONTEXT_STATUS_SUBSCRIBE_RSP_DATA_REQUIRED[] = { "subscription", NULL };
static const char *const MBS_CONTEXT_INFO[] = { "startTime", "anyUeInd", "llSsm", "cTeid", "mbsServiceArea",
    "mbsServiceAreaInfoList", NULL };
static const char *const NO_MEMBERS[] = { NULL };
static const char *const CONTEXT_STATUS_EVENT_REPORT[] = { "eventType", "timeStamp", "qosInfo", "statusInfo", "mbsServiceArea",
    "mbsServiceAreaInfoList", "multicastTransAddInfo", "mbsSecurityContext", NULL };
static const char *const CONTEXT_STATUS_EVENT_REPORT_REQUIRED[] = { "eventType", "timeStamp", NULL };
static const char *const QOS_INFO[] = { "qosFlowsAddModRequestList", "qosFlowsRelRequestList", NULL };
static const char *const QOS_FLOW_ADD_MODIFY_REQUEST_ITEM[] = { "qfi", "qosFlowProfile", NULL };
static const char *const QOS_FLOW_ADD_MODIFY_REQUEST_ITEM_REQUIRED[] = { "qfi", NULL };
static const char *const QOS_FLOW_PROFILE[] = { "5qi", "nonDynamic5Qi", "dynamic5Qi", "arp", "gbrQosFlowInfo", NULL };
static const char *const QOS_FLOW_PROFILE_REQUIRED[] = { "5qi", NULL };
static const char *const MULTICAST_TRANSPORT_ADDRESS_CHANGE_INFO[] = { "llSsm", "cTeid", "areaSessionId", NULL };
static const char *const MULTICAST_TRANSPORT_ADDRESS_CHANGE_INFO_REQUIRED[] = { "llSsm", "cTeid", NULL };
static const char *const CONTEXT_STATUS_NOTIFY_REQ_DATA[] = { "reportList", "notifyCorrelationId", NULL };
static const char *const CONTEXT_STATUS_NOTIFY_REQ_DATA_REQUIRED[] = { "reportList", NULL };

/* ---- sessions and subscriptions the tests make ---- */

static void give_multicast_transport(smf_mbs_sess_t *mbs_sess)
{
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.dest_ip_addr.len = OGS_IPV4_LEN;
    mbs_sess->ll_ssm.dest_ip_addr.addr = inet_addr("232.1.1.1");
    mbs_sess->ll_ssm.src_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.src_ip_addr.len = OGS_IPV4_LEN;
    mbs_sess->ll_ssm.src_ip_addr.addr = inet_addr("10.20.30.1");
    mbs_sess->c_teid = 0x1234;
}

#define AREA_JSON(tac) "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"" tac "\"}]}"

/* A flow of the session as the Create or the Update leaves it */
static smf_mbs_qos_flow_t *add_flow(smf_mbs_sess_t *mbs_sess, uint8_t qfi, uint8_t five_qi, bool with_arp)
{
    smf_mbs_qos_flow_t *flow = ogs_calloc(1, sizeof(*flow));

    ogs_assert(flow);
    flow->qfi = qfi;
    flow->five_qi = five_qi;
    flow->arp_present = with_arp;
    if (with_arp)
        flow->arp_priority_level = 5;
    ogs_list_add(&mbs_sess->mbs_qos_flow_list, flow);
    return flow;
}

/* The ContextStatusSubscribe request without the member \p drop of the subscription (NULL: with all of them) */
static char *subscribe_body_without(const char *service_id, const char *drop)
{
    char *full = ctx_subscribe_body(service_id, "{\"eventType\":\"STATUS_INFO\"}", ",\"notifyCorrelationId\":\"corr\"");
    cJSON *json = cJSON_Parse(full);
    char *text, *copy;

    ogs_free(full);
    if (drop)
        cJSON_DeleteItemFromObjectCaseSensitive(jget(json, "subscription"), drop);
    text = cJSON_PrintUnformatted(json);
    copy = ogs_strdup(text);
    cJSON_free(text);
    cJSON_Delete(json);
    return copy;
}

/* The notification that left for the notification URI as the n-th one: the ContextStatusNotifyReqData it carries (to delete) */
static cJSON *notification(int n)
{
    return n < num_notified && notified[n].content ? cJSON_Parse(notified[n].content) : NULL;
}

/* The one report of the n-th notification */
static cJSON *report_of_notification(cJSON *data)
{
    return cJSON_GetArrayItem(jget(data, "reportList"), 0);
}

/* The session reports the event to the subscription and the notification is caught: the report of it (in \p *data, to delete) */
static cJSON *report_event(smf_mbs_sess_t *mbs_sess, OpenAPI_context_status_event_type_e type, const smf_mbs_ctx_qos_snapshot_t *before,
        cJSON **data)
{
    notified_clear();
    smf_mbs_ctx_report_event(mbs_sess, type, before);
    *data = notification(0);
    return report_of_notification(*data);
}

static smf_mbs_ctx_subsc_t *subscribe_all_events(smf_mbs_sess_t *mbs_sess)
{
    return ctx_subscribe(mbs_sess,
            "{\"eventType\":\"QOS_INFO\"},{\"eventType\":\"STATUS_INFO\"},{\"eventType\":\"SERVICE_AREA_INFO\"},"
            "{\"eventType\":\"SESSION_RELEASE\"},{\"eventType\":\"MULT_TRANS_ADD_CHANGE\"},{\"eventType\":\"SECURITY_INFO\"}",
            ",\"notifyCorrelationId\":\"corr-all\"");
}

#define PATCH_CTX(path, body) drive("PATCH", (path), "application/json-patch+json", (body), NULL, NULL)

/* ---- Nmbsmf_MBSSession: the resources of the context subscriptions (TS 29.532 clauses 6.2.3.6 and 6.2.3.7) ---- */

/*
 * - TS 29.532 V19.3.0 clause 6.2.3.6.2: "This resource shall support the resource URI variables defined in table 6.2.3.6.2-1."
 * - TS 29.532 V19.3.0 Table 6.2.3.6.2-1: "apiRoot | string | See clause 6.2.1"
 * - TS 29.532 V19.3.0 Table 6.2.3.6.3.1-5: "Location | string | M | 1 | Contains the URI of the newly created resource, according to the structure: {apiRoot}/nmbsmf-mbssession/<apiVersion>/mbs-sessions/contexts/subscriptions/{subscriptionId}"
 * The subscriptions collection for MBS contexts is served under the apiRoot of the MB-SMF, the service name nmbsmf-mbssession and its
 * API version: a POST there creates the subscription and its Location is the URI of the individual resource under the same root,
 * while the same path under another API version is not the resource of this service.
 */
static void test_9ceacefc7efd_the_collection_is_served_under_the_api_root_and_version_and_the_location_is_under_it(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    char *body, *expected;
    int subscriptions;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && subsc != NULL);
    if (subsc) {
        expected = ogs_msprintf("http://127.0.0.4:7777/nmbsmf-mbssession/v1/mbs-sessions/contexts/subscriptions/%s", subsc->id);
        CHECK_STR(expected, answer.location);
        ogs_free(expected);
    }

    subscriptions = ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list);
    body = ctx_subscribe_body(mbs_sess->tmgi->mbs_service_id, "{\"eventType\":\"STATUS_INFO\"}", NULL);
    drive("POST", "/nmbsmf-mbssession/v2/mbs-sessions/contexts/subscriptions", NULL, body, NULL, NULL);
    CHECK(answer.status != OGS_SBI_HTTP_STATUS_CREATED && answer.status >= 400);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list) == subscriptions);
    drive("POST", "/nmbsmf-other/v1/mbs-sessions/contexts/subscriptions", NULL, body, NULL, NULL);
    CHECK(answer.status != OGS_SBI_HTTP_STATUS_CREATED && answer.status >= 400);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list) == subscriptions);
    ogs_free(body);
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.3.7.1: "This resource represents an individual subscription for an MBS context created in the MB-SMF."
 * - TS 29.532 V19.3.0 Table 6.2.3.7.2-1: "subscriptionId | string | Subscription identifier assigned by the MB-SMF during the creation of the subscription"
 * An individual subscription is held under the subscription id that the MB-SMF assigned, and the request names it in the URI: the
 * PATCH of one subscription changes that one and not another, and an id the MB-SMF did not assign is not found.
 */
static void test_9e0b8e8e6bcc_an_individual_subscription_is_the_one_whose_id_is_in_the_uri(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *first, *second;
    char *path, *first_id, *second_id;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    first = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", NULL);
    CHECK(first != NULL);
    if (!first) return;
    first_id = ogs_strdup(first->id);
    second = ctx_subscribe(mbs_sess, "{\"eventType\":\"QOS_INFO\"}", NULL);
    CHECK(second != NULL && second != first);
    if (!second) { ogs_free(first_id); return; }
    second_id = ogs_strdup(second->id);
    CHECK(strcmp(first_id, second_id) != 0);
    CHECK(smf_mbs_ctx_subsc_find_by_id(first_id) == first && smf_mbs_ctx_subsc_find_by_id(second_id) == second);

    path = ogs_msprintf(CTX_SUBSCS_PATH "/%s", second_id);
    PATCH_CTX(path, "[{\"op\":\"add\",\"path\":\"/notifyCorrelationId\",\"value\":\"of-the-second\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(second->notify_correlation_id && strcmp(second->notify_correlation_id, "of-the-second") == 0);
    CHECK(first->notify_correlation_id == NULL);
    ogs_free(path);

    PATCH_CTX(CTX_SUBSCS_PATH "/an-id-that-was-not-assigned",
            "[{\"op\":\"add\",\"path\":\"/notifyCorrelationId\",\"value\":\"x\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(first->notify_correlation_id == NULL);
    ogs_free(first_id);
    ogs_free(second_id);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.6.3.1-2: "ContextStatusSubscribeReqData | M | 1 | Data within the ContextStatusSubscribe Request"
 * The ContextStatusSubscribeReqData of the POST is mandatory and holds the subscription: a POST without a body, or with a body that
 * has no subscription, is refused with a 400 and creates nothing, and the same request with the subscription is created.
 */
static void test_d4296bad0039_the_post_needs_the_context_status_subscribe_req_data_with_its_subscription(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    int subscriptions;
    char *body;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subscriptions = ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list);

    drive("POST", CTX_SUBSCS_PATH, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    drive("POST", CTX_SUBSCS_PATH, NULL, "{}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    drive("POST", CTX_SUBSCS_PATH, NULL, "{\"subscription\":null}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list) == subscriptions);

    body = subscribe_body_without(mbs_sess->tmgi->mbs_service_id, NULL);
    drive("POST", CTX_SUBSCS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list) == subscriptions + 1);
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.3.6.3.1: "This method creates an individual subscription resource for an MBS context in the MB-SMF."
 * The POST creates the individual subscription for the context of the multicast MBS session it names: the subscription is about
 * that session, is found by the id of the Location, and the MB-SMF holds one more subscription; a session that is not held, or one
 * that has no multicast context (a broadcast session), gets none.
 */
static void test_ed9321938869_67d3534502a8_the_post_creates_an_individual_subscription_for_the_context_of_a_multicast_session(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session(), *broadcast = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    int subscriptions;
    char *body;

    CHECK(mbs_sess != NULL && broadcast != NULL);
    if (!mbs_sess || !broadcast) return;
    ogs_free(broadcast->service_type);
    broadcast->service_type = ogs_strdup("BROADCAST");

    subscriptions = ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list);
    subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && subsc != NULL);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list) == subscriptions + 1);
    CHECK(subsc && smf_mbs_ctx_subsc_is_about(subsc, mbs_sess) && !smf_mbs_ctx_subsc_is_about(subsc, broadcast));
    CHECK(subsc && subsc->events == SMF_MBS_CTX_EVENT(OpenAPI_context_status_event_type_STATUS_INFO));

    subscriptions = ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list);
    body = ctx_subscribe_body(broadcast->tmgi->mbs_service_id, "{\"eventType\":\"STATUS_INFO\"}", NULL);
    drive("POST", CTX_SUBSCS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_MBS_SESSION", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list) == subscriptions);
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.3.7.3.1: "This method shall support the URI query parameters specified in table 6.2.3.7.3.1-1."
 * - TS 29.532 V19.3.0 Table 6.2.3.7.3.1-1: "n/a | | | | |"
 * The PATCH of an individual subscription has no query parameter: the request without any is served, and a method of the API that
 * the resource does not have (a POST) is answered 405.
 */
static void test_f87e51c7b376_the_patch_of_an_individual_subscription_has_no_query_parameter(void)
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

    PATCH_CTX(path, "[{\"op\":\"add\",\"path\":\"/notifyCorrelationId\",\"value\":\"no-query\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(subsc->notify_correlation_id && strcmp(subsc->notify_correlation_id, "no-query") == 0);

    drive("POST", path, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED);
    CHECK(smf_mbs_ctx_subsc_find_by_id(subsc->id) == subsc);
    ogs_free(path);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.7.3.1-2: "array(PatchItem) | M | 1 | It shall contain the list of changes to be made to the Context Status Subscription (i.e. ContextStatusSubscription data type), according to the JSON PATCH format specified in IETF RFC 6902 [16]."
 * - TS 29.532 V19.3.0 Table 6.2.3.7.3.1-3: "ContextStatusSubscription | M | 1 | 200 OK | Upon success, a response body shall be returned containing the updated Context Status Subscription."
 * The body of the PATCH is the array of PatchItem, with the changes to the ContextStatusSubscription: the items are applied in the
 * subscription (the notification URI, the correlation id and the expiry time here) and the 200 returns the updated one; a body that
 * is not an array, an item without path and op, and a change of the MBS session id (which the subscription is about) are refused.
 */
static void test_fa728761c90c_28df517a528b_436839373930_d1a006095ed2_the_patch_body_is_the_array_of_patch_items_for_the_context_status_subscription(void)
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

    PATCH_CTX(path, "[{\"op\":\"replace\",\"path\":\"/notifyUri\",\"value\":\"http://127.0.91.52:9000/other\"},"
            "{\"op\":\"add\",\"path\":\"/notifyCorrelationId\",\"value\":\"patched\"},"
            "{\"op\":\"add\",\"path\":\"/expiryTime\",\"value\":\"2099-01-01T00:00:00Z\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    json = answer_json();
    CHECK(members_conform(json, CONTEXT_STATUS_SUBSCRIPTION, CONTEXT_STATUS_SUBSCRIPTION_REQUIRED));
    CHECK_STR("http://127.0.91.52:9000/other", jstr(json, "notifyUri"));
    CHECK_STR("patched", jstr(json, "notifyCorrelationId"));
    CHECK_STR("2099-01-01T00:00:00Z", jstr(json, "expiryTime"));
    if (json) cJSON_Delete(json);
    CHECK_STR("http://127.0.91.52:9000/other", subsc->notify_uri);
    CHECK(subsc->notify_correlation_id && strcmp(subsc->notify_correlation_id, "patched") == 0);
    CHECK(subsc->expiry_time && strcmp(subsc->expiry_time, "2099-01-01T00:00:00Z") == 0);

    PATCH_CTX(path, "{\"op\":\"replace\",\"path\":\"/notifyCorrelationId\",\"value\":\"not-an-array\"}");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    PATCH_CTX(path, "[{\"value\":\"no-path-and-no-op\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    PATCH_CTX(path, "[{\"op\":\"replace\",\"path\":\"/mbsSessionId\",\"value\":{}}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK(subsc->notify_correlation_id && strcmp(subsc->notify_correlation_id, "patched") == 0);
    ogs_free(path);
}

/* ---- ContextStatusSubscription, ContextStatusEvent, ContextStatusSubscribeRspData (TS 29.532 clauses 6.2.6.2.13 to 6.2.6.2.15) ---- */

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.13-1: "nfcInstanceId | NfInstanceId | M | 1 | NF Instance ID of the NF Service Consumer |"
 * - TS 29.532 V19.3.0 Table 6.2.6.2.13-1: "mbsSessionId | MbsSessionId | M | 1 | MBS Session Identifier (i.e. TMGI or source specific IP multicast address) |"
 * - TS 29.532 V19.3.0 Table 6.2.6.2.13-1: "eventList | array(ContextStatusEvent) | M | 1..N | Events subscribed |"
 * - TS 29.532 V19.3.0 Table 6.2.6.2.13-1: "notifyUri | Uri | M | 1 | URI where to send event notifications |"
 * The four mandatory members of the ContextStatusSubscription: the consumer, the MBS session (by its TMGI or its source specific
 * multicast address), the events (at least one) and the URI for the notifications. A request that lacks one is refused with a 400 and
 * creates nothing; the one that has them all creates the subscription, and the representation in the 201 has them with what the
 * request gave.
 */
static void test_97864c910c69_1a9e66bf8b62_c921d119766f_2c2800c289c7_the_mandatory_members_of_the_subscription(void)
{
    static const char *const mandatory[] = { "nfcInstanceId", "mbsSessionId", "eventList", "notifyUri", NULL };
    smf_mbs_sess_t *mbs_sess = new_multicast_session(), *by_ssm = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    cJSON *json, *sub, *id;
    char *body;
    int i, subscriptions;

    CHECK(mbs_sess != NULL && by_ssm != NULL);
    if (!mbs_sess || !by_ssm) return;
    subscriptions = ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list);
    for (i = 0; mandatory[i]; i++) {
        body = subscribe_body_without(mbs_sess->tmgi->mbs_service_id, mandatory[i]);
        drive("POST", CTX_SUBSCS_PATH, NULL, body, NULL, NULL);
        ogs_free(body);
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
        CHECK(ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list) == subscriptions);
    }
    /* at least one event */
    body = ogs_strdup("{\"subscription\":{\"nfcInstanceId\":\"" CONSUMER_INSTANCE_ID "\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"ABCDEF\","
            PLMN_MEMBER "}},\"eventList\":[],\"notifyUri\":\"" NOTIFY_URI "\"}}");
    drive("POST", CTX_SUBSCS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list) == subscriptions);

    subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"},{\"eventType\":\"QOS_INFO\"}", NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && subsc != NULL);
    json = answer_json();
    sub = jget(json, "subscription");
    CHECK(members_conform(sub, CONTEXT_STATUS_SUBSCRIPTION, CONTEXT_STATUS_SUBSCRIPTION_REQUIRED));
    CHECK_STR(CONSUMER_INSTANCE_ID, jstr(sub, "nfcInstanceId"));
    CHECK_STR(NOTIFY_URI, jstr(sub, "notifyUri"));
    id = jget(jget(sub, "mbsSessionId"), "tmgi");
    CHECK_STR(mbs_sess->tmgi->mbs_service_id, jstr(id, "mbsServiceId"));
    CHECK(jget(sub, "eventList") && cJSON_GetArraySize(jget(sub, "eventList")) == 2);
    if (json) cJSON_Delete(json);

    /* the session named by its source specific multicast address */
    by_ssm->ssm = ogs_calloc(1, sizeof(*by_ssm->ssm));
    by_ssm->ssm->src_ip_addr.ipv4 = 1;
    by_ssm->ssm->src_ip_addr.len = OGS_IPV4_LEN;
    by_ssm->ssm->src_ip_addr.addr = inet_addr("10.0.0.7");
    by_ssm->ssm->dest_ip_addr.ipv4 = 1;
    by_ssm->ssm->dest_ip_addr.len = OGS_IPV4_LEN;
    by_ssm->ssm->dest_ip_addr.addr = inet_addr("232.0.0.7");
    body = ogs_strdup("{\"subscription\":{\"nfcInstanceId\":\"" CONSUMER_INSTANCE_ID "\",\"mbsSessionId\":{\"ssm\":"
            "{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.7\"},\"destIpAddr\":{\"ipv4Addr\":\"232.0.0.7\"}}},"
            "\"eventList\":[{\"eventType\":\"STATUS_INFO\"}],\"notifyUri\":\"" NOTIFY_URI "\"}}");
    drive("POST", CTX_SUBSCS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    json = answer_json();
    id = jget(jget(jget(json, "subscription"), "mbsSessionId"), "ssm");
    CHECK(id != NULL && jget(id, "sourceIpAddr") && jget(id, "destIpAddr"));
    if (json) cJSON_Delete(json);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.13-1: "notifyCorrelationId | string | O | 0..1 | Notification Correlation ID |"
 * - TS 29.532 V19.3.0 clause 5.3.2.11.1: "- Notification Correlation ID, if available in the subscription;"
 * The notification correlation id is optional: when the subscription has one it is in the representation of the subscription and
 * in every notification, and when it has none the notification has none.
 */
static void test_b890c759de98_the_notify_correlation_id_is_in_the_subscription_and_in_the_notifications(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *with, *without;
    cJSON *json, *data;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    with = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", ",\"notifyCorrelationId\":\"corr-b890\"");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && with != NULL);
    json = answer_json();
    CHECK_STR("corr-b890", jstr(jget(json, "subscription"), "notifyCorrelationId"));
    if (json) cJSON_Delete(json);

    notified_clear();
    smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_STATUS_INFO, NULL);
    CHECK(num_notified == 1);
    data = notification(0);
    CHECK(members_conform(data, CONTEXT_STATUS_NOTIFY_REQ_DATA, CONTEXT_STATUS_NOTIFY_REQ_DATA_REQUIRED));
    CHECK_STR("corr-b890", jstr(data, "notifyCorrelationId"));
    if (data) cJSON_Delete(data);

    /* none given: none in the representation and none in the notification */
    smf_mbs_ctx_subsc_remove(with);
    without = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", NULL);
    CHECK(without != NULL);
    json = answer_json();
    CHECK(jget(jget(json, "subscription"), "notifyCorrelationId") == NULL);
    if (json) cJSON_Delete(json);
    notified_clear();
    smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_STATUS_INFO, NULL);
    CHECK(num_notified == 1);
    data = notification(0);
    CHECK(data != NULL && jget(data, "notifyCorrelationId") == NULL && jget(data, "reportList") != NULL);
    if (data) cJSON_Delete(data);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.13-1: "expiryTime | DateTime | O | 0..1 | When present in a subscription creation or modification request, it shall indicate the time (in UTC) up to which the subscription is desired to be kept active and after which the subscribed events shall stop generating notifications. When present in a subscription or modification response, it shall indicate the expiry time after which the subscription becomes invalid. |"
 * The expiry time is optional: one that the request gave comes back in the representation of the subscription, no later than the one
 * asked for; the events of a subscription whose time has passed are not notified (and the subscription is gone); a value that is
 * not a date-time is refused with a 400.
 */
static void test_f8bf852d22f8_the_expiry_time_ends_the_notifications_of_the_subscription(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *live, *past;
    char *past_id, *body;
    cJSON *json;
    int subscriptions;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    live = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", ",\"expiryTime\":\"2099-06-01T12:00:00Z\"");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && live != NULL);
    json = answer_json();
    CHECK(jstr(jget(json, "subscription"), "expiryTime") != NULL &&
            strcmp(jstr(jget(json, "subscription"), "expiryTime"), "2099-06-01T12:00:00Z") <= 0);
    if (json) cJSON_Delete(json);

    subscriptions = ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list);
    body = ogs_msprintf("{\"subscription\":{\"nfcInstanceId\":\"" CONSUMER_INSTANCE_ID "\","
            "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\"," PLMN_MEMBER "}},\"eventList\":[{\"eventType\":\"STATUS_INFO\"}],"
            "\"notifyUri\":\"" NOTIFY_URI "\",\"expiryTime\":\"tomorrow\"}}", mbs_sess->tmgi->mbs_service_id);
    drive("POST", CTX_SUBSCS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list) == subscriptions);

    past = smf_mbs_ctx_subsc_add(mbs_sess->tmgi, NULL, SMF_MBS_CTX_EVENT(OpenAPI_context_status_event_type_STATUS_INFO), 0,
            "http://127.0.91.53:9000/expired", NULL, "2000-01-01T00:00:00Z", CONSUMER_INSTANCE_ID);
    CHECK(past != NULL && smf_mbs_ctx_subsc_is_expired(past));
    if (!past) return;
    past_id = ogs_strdup(past->id);
    notified_clear();
    smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_STATUS_INFO, NULL);
    /* the subscription that has not expired is notified, the one that has is not and ends */
    CHECK(num_notified == 1);
    CHECK(num_notified >= 1 && notified[0].uri && strcmp(notified[0].uri, NOTIFY_URI) == 0);
    CHECK(smf_mbs_ctx_subsc_find_by_id(past_id) == NULL);
    CHECK(smf_mbs_ctx_subsc_find_by_id(live->id) == live);
    ogs_free(past_id);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.14-1: "eventType | ContextStatusEventType | M | 1 | MBS session context status event type (NOTE) |"
 * The eventType of a ContextStatusEvent is mandatory: an event without it is refused; the six event types of the
 * ContextStatusEventType are accepted in one subscription and the representation lists each of them, a ContextStatusEvent as the
 * schema has it.
 */
static void test_1df4f676d7c2_the_event_type_of_a_context_status_event_is_mandatory(void)
{
    static const char *const types[] = { "QOS_INFO", "STATUS_INFO", "SERVICE_AREA_INFO", "SESSION_RELEASE", "MULT_TRANS_ADD_CHANGE",
        "SECURITY_INFO", NULL };
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    cJSON *json, *list, *event;
    int i, subscriptions;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subscriptions = ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list);
    subsc = ctx_subscribe(mbs_sess, "{\"immediateReportInd\":true}", NULL);
    CHECK(subsc == NULL && answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_ctx_subsc_list) == subscriptions);

    subsc = subscribe_all_events(mbs_sess);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && subsc != NULL);
    json = answer_json();
    list = jget(jget(json, "subscription"), "eventList");
    CHECK(list != NULL && cJSON_GetArraySize(list) == 6);
    for (i = 0; types[i]; i++) {
        bool found = false;

        cJSON_ArrayForEach(event, list) {
            CHECK(members_conform(event, CONTEXT_STATUS_EVENT, CONTEXT_STATUS_EVENT_REQUIRED));
            if (jstr(event, "eventType") && strcmp(jstr(event, "eventType"), types[i]) == 0)
                found = true;
        }
        CHECK(found);
    }
    if (json) cJSON_Delete(json);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.14-1: "reportingMode | ReportingMode | O | 0..1 | When present, it shall indicate whether the events shall be reported continuously or one time only. (NOTE) |"
 * The reporting mode of an event says how it is reported: with CONTINUOUS (and with none) every occurrence is notified, with ONE_TIME
 * the first is and the later ones are not, and the representation of the subscription gives the mode of each event.
 */
static void test_0b655c07d09b_the_reporting_mode_says_whether_the_event_is_reported_continuously_or_one_time_only(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    cJSON *json, *list, *event;
    int status_info = 0, service_area = 0, release = 0;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\",\"reportingMode\":\"ONE_TIME\"},"
            "{\"eventType\":\"SESSION_RELEASE\",\"reportingMode\":\"CONTINUOUS\"},{\"eventType\":\"SERVICE_AREA_INFO\"}", NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && subsc != NULL);
    json = answer_json();
    list = jget(jget(json, "subscription"), "eventList");
    cJSON_ArrayForEach(event, list) {
        const char *type = jstr(event, "eventType"), *mode = jstr(event, "reportingMode");

        if (type && strcmp(type, "STATUS_INFO") == 0) {
            CHECK_STR("ONE_TIME", mode);
            status_info++;
        } else if (type && strcmp(type, "SESSION_RELEASE") == 0) {
            CHECK_STR("CONTINUOUS", mode);
            release++;
        } else if (type && strcmp(type, "SERVICE_AREA_INFO") == 0) {
            CHECK_STR("CONTINUOUS", mode);
            service_area++;
        }
    }
    CHECK(status_info == 1 && release == 1 && service_area == 1);
    if (json) cJSON_Delete(json);

    /* ONE_TIME: the first occurrence is notified, the next is not */
    notified_clear();
    smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_STATUS_INFO, NULL);
    CHECK(num_notified == 1);
    smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_STATUS_INFO, NULL);
    CHECK(num_notified == 1);
    /* CONTINUOUS, given or by default: every occurrence */
    mbs_sess->mbs_service_area_json = ogs_strdup(AREA_JSON("000001"));
    notified_clear();
    smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_SERVICE_AREA_INFO, NULL);
    smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_SERVICE_AREA_INFO, NULL);
    CHECK(num_notified == 2);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.14-1: "immediateReportInd | boolean | O | 0..1 | Immediate Report Indication When present, it shall be set as follows: - true: an immediate report is requested - false (default): no immediate report is requested |"
 * The immediate report indication of an event, when true, has the MB-SMF return the current status of the event in the response
 * to the subscription (the reportList); with false, or with none, the response has no report.
 */
static void test_ca1e800a1d4e_a0778141bf86_the_immediate_report_indication_asks_for_the_current_status_in_the_response(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    cJSON *json, *report;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\",\"immediateReportInd\":true}", NULL) != NULL);
    json = answer_json();
    report = cJSON_GetArrayItem(jget(json, "reportList"), 0);
    CHECK(report != NULL);
    CHECK_STR("STATUS_INFO", jstr(report, "eventType"));
    if (json) cJSON_Delete(json);

    CHECK(ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\",\"immediateReportInd\":false}", NULL) != NULL);
    json = answer_json();
    CHECK(json != NULL && jget(json, "reportList") == NULL);
    if (json) cJSON_Delete(json);

    CHECK(ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", NULL) != NULL);
    json = answer_json();
    CHECK(json != NULL && jget(json, "reportList") == NULL);
    if (json) cJSON_Delete(json);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.15-1: "subscription | ContextStatusSubscription | M | 1 | Representation of the Context Status Subscription resource that has been created. |"
 * - TS 29.532 V19.3.0 Table 6.2.6.2.15-1: "reportList | Array(ContextStatusEventReport) | C | 1..N | Immediate event reports, if requested in the request and if corresponding information is available. |"
 * - TS 29.532 V19.3.0 Table 6.2.6.2.15-1: "mbsContextInfo | MbsContextInfo | O | 0..1 | MBS context information |"
 * The ContextStatusSubscribeRspData has the subscription that was created, always; the reportList only when an immediate report was
 * asked for and the information is there (one report at least, so no empty list: a service area event for a session that has no
 * service area, and the MULT_TRANS_ADD_CHANGE event, which has no immediate report, give none), and the MBS context information.
 */
static void test_1d8ea0f22967_e86753e594cd_9d5e04bdd158_5e15a986b5f0_the_subscribe_response_has_the_subscription_the_reports_and_the_context(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    cJSON *json, *list, *report;
    smf_mbs_ctx_subsc_t *subsc;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    give_multicast_transport(mbs_sess);
    subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\",\"immediateReportInd\":true},"
            "{\"eventType\":\"QOS_INFO\",\"immediateReportInd\":true}", NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && subsc != NULL);
    json = answer_json();
    CHECK(members_conform(json, CONTEXT_STATUS_SUBSCRIBE_RSP_DATA, CONTEXT_STATUS_SUBSCRIBE_RSP_DATA_REQUIRED));
    CHECK(members_conform(jget(json, "subscription"), CONTEXT_STATUS_SUBSCRIPTION, CONTEXT_STATUS_SUBSCRIPTION_REQUIRED));
    list = jget(json, "reportList");
    CHECK(list != NULL && cJSON_GetArraySize(list) == 2);
    cJSON_ArrayForEach(report, list)
        CHECK(members_conform(report, CONTEXT_STATUS_EVENT_REPORT, CONTEXT_STATUS_EVENT_REPORT_REQUIRED));
    CHECK(members_conform(jget(json, "mbsContextInfo"), MBS_CONTEXT_INFO, NO_MEMBERS));
    if (json) cJSON_Delete(json);

    /* nothing to report for the events asked: no reportList, and not an empty one; the response still has the other two */
    subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"SERVICE_AREA_INFO\",\"immediateReportInd\":true},"
            "{\"eventType\":\"MULT_TRANS_ADD_CHANGE\",\"immediateReportInd\":true},"
            "{\"eventType\":\"SECURITY_INFO\",\"immediateReportInd\":true}", NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && subsc != NULL);
    json = answer_json();
    CHECK(members_conform(json, CONTEXT_STATUS_SUBSCRIBE_RSP_DATA, CONTEXT_STATUS_SUBSCRIBE_RSP_DATA_REQUIRED));
    CHECK(jget(json, "reportList") == NULL);
    CHECK(jget(json, "subscription") != NULL && jget(json, "mbsContextInfo") != NULL);
    if (json) cJSON_Delete(json);
}

/* ---- MbsContextInfo (TS 29.532 clause 6.2.6.2.16) ---- */

/* The MBS context information that the answer to a subscription to the context of \p mbs_sess carries (to delete with the answer) */
static cJSON *context_info_of(smf_mbs_sess_t *mbs_sess, cJSON **json)
{
    smf_mbs_ctx_subsc_t *subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", NULL);

    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && subsc != NULL);
    *json = answer_json();
    return jget(*json, "mbsContextInfo");
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.16-1: "anyUeInd | boolean | O | 0..1 | Indication that the multicast MBS session allows any UE to join. When present, it shall be set as follows: - true: any UE may join - false (default): the MBS session is not open to any UE |"
 * - TS 29.532 V19.3.0 clause 5.3.2.9.2: "- MBS session authorization information (i.e. indication whether the multicast MBS session allows any UE to join);"
 * The anyUeInd of the MBS context information is the indication that the session allows any UE to join: true for a session that
 * does, false for one that does not.
 */
static void test_3f0eba81abc4_the_any_ue_indication_is_that_of_the_session(void)
{
    smf_mbs_sess_t *open_session = new_multicast_session(), *closed_session = new_multicast_session();
    cJSON *json, *info, *any_ue;

    CHECK(open_session != NULL && closed_session != NULL);
    if (!open_session || !closed_session) return;
    open_session->any_ue_ind = true;
    closed_session->any_ue_ind = false;

    info = context_info_of(open_session, &json);
    CHECK(members_conform(info, MBS_CONTEXT_INFO, NO_MEMBERS));
    any_ue = jget(info, "anyUeInd");
    CHECK(cJSON_IsTrue(any_ue));
    if (json) cJSON_Delete(json);

    info = context_info_of(closed_session, &json);
    any_ue = jget(info, "anyUeInd");
    CHECK(any_ue == NULL || cJSON_IsFalse(any_ue));
    if (json) cJSON_Delete(json);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.16-1: "startTime | DateTime | O | 0..1 | Start time (in UTC) of the multicast MBS session |"
 * - TS 29.532 V19.3.0 clause 5.3.2.9.2: "- start time of the multicast MBS session;"
 * The startTime of the MBS context information is the start time of the session, as a date-time, when the session has one, and
 * is left out when it has none.
 */
static void test_c044e084ef9f_the_start_time_is_that_of_the_multicast_session(void)
{
    smf_mbs_sess_t *timed = new_multicast_session(), *untimed = new_multicast_session();
    cJSON *json, *info;

    CHECK(timed != NULL && untimed != NULL);
    if (!timed || !untimed) return;
    timed->start_time = ogs_strdup("2099-03-04T05:06:07Z");

    info = context_info_of(timed, &json);
    CHECK_STR("2099-03-04T05:06:07Z", jstr(info, "startTime"));
    CHECK(smf_is_date_time(jstr(info, "startTime")));
    if (json) cJSON_Delete(json);

    info = context_info_of(untimed, &json);
    CHECK(info != NULL && jget(info, "startTime") == NULL);
    if (json) cJSON_Delete(json);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.16-1: "mbsServiceArea | MbsServiceArea | C | 0..1 | This IE shall be present for a Local MBS session. |"
 * - TS 29.532 V19.3.0 clause 5.3.2.9.2: "- the MBS Service Area, for a local MBS session."
 * The mbsServiceArea of the MBS context information is present for a local MBS session, with the service area of the session, and
 * the list of service areas by Area Session ID is not given with it.
 */
static void test_26ae3332b627_the_mbs_service_area_is_present_for_a_local_mbs_session(void)
{
    smf_mbs_sess_t *local = new_multicast_session();
    cJSON *json, *info, *area, *tai;

    CHECK(local != NULL);
    if (!local) return;
    local->mbs_service_area_json = ogs_strdup(AREA_JSON("000005"));

    info = context_info_of(local, &json);
    area = jget(info, "mbsServiceArea");
    CHECK(area != NULL && jget(info, "mbsServiceAreaInfoList") == NULL);
    tai = cJSON_GetArrayItem(jget(area, "taiList"), 0);
    CHECK(tai != NULL);
    CHECK_STR("000005", jstr(tai, "tac"));
    CHECK_STR("001", jstr(jget(tai, "plmnId"), "mcc"));
    if (json) cJSON_Delete(json);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.16-1: "mbsServiceAreaInfoList | map(MbsServiceAreaInfo) | C | 1..N | This IE shall be present for a location dependent MBS service. When present, one map entry shall be provided for each MBS Service Area served by the MBS session. The key of the map shall be the areaSessionId. |"
 * - TS 29.532 V19.3.0 clause 5.3.2.9.2: "- the MBS Service Areas and their respective Area Session IDs, for a location dependent MBS session; or"
 * The mbsServiceAreaInfoList of the MBS context information is present for a location dependent session, with one map entry for
 * each MBS service area that the session serves (each part of it) and the Area Session ID as the key, and has the service area and
 * the Area Session ID in each; such a session has no mbsServiceArea.
 */
static void test_91e045ce7a52_the_service_area_info_list_has_an_entry_for_each_area_of_a_location_dependent_session(void)
{
    smf_mbs_sess_t *part_1 = new_multicast_session(), *part_2 = new_multicast_session();
    cJSON *json, *info, *list, *entry;

    CHECK(part_1 != NULL && part_2 != NULL);
    if (!part_1 || !part_2) return;
    ogs_free(part_2->tmgi->mbs_service_id);
    part_2->tmgi->mbs_service_id = ogs_strdup(part_1->tmgi->mbs_service_id);
    part_2->tmgi->plmn_id = part_1->tmgi->plmn_id;
    part_1->location_dependent = true;
    part_1->area_session_id = 1;
    part_1->mbs_service_area_json = ogs_strdup(AREA_JSON("000001"));
    part_2->location_dependent = true;
    part_2->area_session_id = 2;
    part_2->mbs_service_area_json = ogs_strdup(AREA_JSON("000002"));

    info = context_info_of(part_1, &json);
    CHECK(members_conform(info, MBS_CONTEXT_INFO, NO_MEMBERS));
    list = jget(info, "mbsServiceAreaInfoList");
    CHECK(jget(info, "mbsServiceArea") == NULL);
    CHECK(list != NULL && cJSON_GetArraySize(list) == 2);
    entry = jget(list, "1");
    CHECK(entry != NULL && jget(entry, "areaSessionId") && jget(entry, "areaSessionId")->valueint == 1);
    CHECK_STR("000001", jstr(cJSON_GetArrayItem(jget(jget(entry, "mbsServiceArea"), "taiList"), 0), "tac"));
    entry = jget(list, "2");
    CHECK(entry != NULL && jget(entry, "areaSessionId") && jget(entry, "areaSessionId")->valueint == 2);
    CHECK_STR("000002", jstr(cJSON_GetArrayItem(jget(jget(entry, "mbsServiceArea"), "taiList"), 0), "tac"));
    if (json) cJSON_Delete(json);
}

/* ---- ContextStatusNotify and ContextStatusEventReport (TS 29.532 clauses 6.2.5 and 6.2.6.2.17) ---- */

/* Whether the member is the only one of the conditional members of the report that is there (or none is, with \p only NULL) */
static bool only_conditional_member(cJSON *report, const char *only)
{
    static const char *const conditional[] = { "qosInfo", "statusInfo", "mbsServiceArea", "mbsServiceAreaInfoList",
        "multicastTransAddInfo", "mbsSecurityContext", NULL };
    int i;

    for (i = 0; conditional[i]; i++) {
        bool present = jget(report, conditional[i]) != NULL;

        if (present != (only && strcmp(only, conditional[i]) == 0))
            return false;
    }
    return true;
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.5.1-1: "Context Status Notification | {notifUri} | POST | ContextStatusNotify"
 * - TS 29.532 V19.3.0 Table 6.2.5.3.3.1-1: "ContextStatusNotifyReqData | M | 1 | Data within the ContextStatusNotify Request"
 * The MB-SMF notifies the events of the context by a POST to the notification URI of the subscription, whose body is the
 * ContextStatusNotifyReqData with the report of the event (and the correlation id of the subscription): one POST for the event, to
 * the URI that the subscription gave and not to another one.
 */
static void test_08c7177705c8_cc9bf5e1c498_28ee368059a8_the_context_status_notify_is_a_post_to_the_notification_uri_of_the_subscription(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    cJSON *data, *report;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", ",\"notifyCorrelationId\":\"corr-08c7\"");
    CHECK(subsc != NULL);

    report = report_event(mbs_sess, OpenAPI_context_status_event_type_STATUS_INFO, NULL, &data);
    CHECK(num_notified == 1);
    CHECK_STR("POST", notified[0].method);
    CHECK_STR(NOTIFY_URI, notified[0].uri);
    CHECK(members_conform(data, CONTEXT_STATUS_NOTIFY_REQ_DATA, CONTEXT_STATUS_NOTIFY_REQ_DATA_REQUIRED));
    CHECK(cJSON_GetArraySize(jget(data, "reportList")) == 1);
    CHECK_STR("corr-08c7", jstr(data, "notifyCorrelationId"));
    CHECK_STR("STATUS_INFO", jstr(report, "eventType"));
    if (data) cJSON_Delete(data);

    /* an event that the subscription is not about is not notified */
    notified_clear();
    smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_QOS_INFO, NULL);
    CHECK(num_notified == 0);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.17-1: "eventType | ContextStatusEventType | M | 1 | MBS session context status event type |"
 * - TS 29.532 V19.3.0 Table 6.2.6.2.17-1: "timeStamp | DateTime | M | 1 | This IE shall contain the time (in UTC) at which the event is generated. |"
 * Every report has the eventType of the event that occurred and the timeStamp of it: a date-time in UTC, of the time the event
 * is generated.
 */
static void test_77fc2a01d076_d9d0741ff5fd_each_report_has_its_event_type_and_the_time_in_utc_of_the_event(void)
{
    static const OpenAPI_context_status_event_type_e types[] = { OpenAPI_context_status_event_type_QOS_INFO,
        OpenAPI_context_status_event_type_STATUS_INFO, OpenAPI_context_status_event_type_SERVICE_AREA_INFO,
        OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE, OpenAPI_context_status_event_type_SESSION_RELEASE };
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    smf_mbs_ctx_qos_snapshot_t before;
    size_t i;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    give_multicast_transport(mbs_sess);
    mbs_sess->mbs_service_area_json = ogs_strdup(AREA_JSON("000001"));
    subsc = subscribe_all_events(mbs_sess);
    CHECK(subsc != NULL);
    memset(&before, 0, sizeof(before));
    for (i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        cJSON *data, *report = report_event(mbs_sess, types[i], &before, &data);
        const char *stamp = jstr(report, "timeStamp");
        ogs_time_t time = 0;

        CHECK(report != NULL);
        CHECK(members_conform(report, CONTEXT_STATUS_EVENT_REPORT, CONTEXT_STATUS_EVENT_REPORT_REQUIRED));
        CHECK_STR(OpenAPI_context_status_event_type_ToString(types[i]), jstr(report, "eventType"));
        CHECK(stamp != NULL && smf_is_date_time(stamp) && stamp[strlen(stamp) - 1] == 'Z');
        CHECK(stamp != NULL && ogs_sbi_time_from_string(&time, (char *)stamp));
        CHECK(time != 0 && llabs((long long)(ogs_time_now() - time)) < 60 * 1000000LL);
        if (data) cJSON_Delete(data);
        if (types[i] == OpenAPI_context_status_event_type_SESSION_RELEASE)
            break;
    }
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.17-1: “qosInfo | QosInfo | C | 0..1 | This IE shall be present if the eventType IE indicates "QOS_INFO". |”
 * - TS 29.532 V19.3.0 Table 6.2.6.2.19-1: “qosFlowsAddModRequestList | array(QosFlowAddModifyRequestItem) | C | 1..N | This IE shall be present if the eventType IE indicates "QOS_INFO" and MBS QoS flows are requested to be established or modified. |”
 * - TS 29.532 V19.3.0 Table 6.2.6.2.19-1: “qosFlowsRelRequestList | array(Qfi) | C | 1..N | This IE shall be present if the eventType IE indicates "QOS_INFO" and MBS QoS flows are requested to be released. When present, it shall indicate the MBS QoS flows to be released. |”
 * - TS 29.532 V19.3.0 Table 6.2.6.2.20-1: "qfi | Qfi | M | 1 | This IE shall contain the MBS QoS Flow Identifier. |"
 * - TS 29.532 V19.3.0 Table 6.2.6.2.21-1: "5qi | 5Qi | M | 1 | This IE shall contain the 5G QoS Identifier (5QI) of the MBS QoS flow."
 * The report of a QOS_INFO event has the qosInfo, and no other of the conditional members. The qosInfo lists the flows to add or
 * modify, each as an item with the QFI of the flow and its profile, which has the 5QI, and the flows to release by their QFIs; a
 * list that would be empty is left out; a change of nothing is no report.
 */
static void test_7901a6a17957_b7f064e3aeb5_8e772d35eb1a_53d5695b44de_f63608cf0d44_the_qos_info_lists_the_flows_to_add_modify_and_release(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    smf_mbs_ctx_qos_snapshot_t before;
    smf_mbs_qos_flow_t *flow, *second;
    cJSON *data, *report, *info, *item;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"QOS_INFO\"}", NULL);
    CHECK(subsc != NULL);
    flow = ogs_list_first(&mbs_sess->mbs_qos_flow_list);
    CHECK(flow != NULL);
    if (!flow) return;

    /* a flow is added: the flow to add and no flow to release */
    smf_mbs_ctx_qos_snapshot(mbs_sess, &before);
    second = add_flow(mbs_sess, 2, 8, true);
    report = report_event(mbs_sess, OpenAPI_context_status_event_type_QOS_INFO, &before, &data);
    CHECK(report != NULL && only_conditional_member(report, "qosInfo"));
    info = jget(report, "qosInfo");
    CHECK(members_conform(info, QOS_INFO, NO_MEMBERS));
    CHECK(cJSON_GetArraySize(jget(info, "qosFlowsAddModRequestList")) == 1 && jget(info, "qosFlowsRelRequestList") == NULL);
    item = cJSON_GetArrayItem(jget(info, "qosFlowsAddModRequestList"), 0);
    CHECK(members_conform(item, QOS_FLOW_ADD_MODIFY_REQUEST_ITEM, QOS_FLOW_ADD_MODIFY_REQUEST_ITEM_REQUIRED));
    CHECK(jget(item, "qfi") && jget(item, "qfi")->valueint == 2);
    CHECK(members_conform(jget(item, "qosFlowProfile"), QOS_FLOW_PROFILE, QOS_FLOW_PROFILE_REQUIRED));
    CHECK(jget(jget(item, "qosFlowProfile"), "5qi") && jget(jget(item, "qosFlowProfile"), "5qi")->valueint == 8);
    if (data) cJSON_Delete(data);

    /* a flow changes: it is to modify, and only that one */
    smf_mbs_ctx_qos_snapshot(mbs_sess, &before);
    flow->five_qi = 7;
    report = report_event(mbs_sess, OpenAPI_context_status_event_type_QOS_INFO, &before, &data);
    info = jget(report, "qosInfo");
    CHECK(cJSON_GetArraySize(jget(info, "qosFlowsAddModRequestList")) == 1 && jget(info, "qosFlowsRelRequestList") == NULL);
    item = cJSON_GetArrayItem(jget(info, "qosFlowsAddModRequestList"), 0);
    CHECK(jget(item, "qfi") && jget(item, "qfi")->valueint == 1);
    CHECK(jget(jget(item, "qosFlowProfile"), "5qi") && jget(jget(item, "qosFlowProfile"), "5qi")->valueint == 7);
    if (data) cJSON_Delete(data);

    /* a flow goes: its QFI is to release, and there is nothing to add */
    smf_mbs_ctx_qos_snapshot(mbs_sess, &before);
    ogs_list_remove(&mbs_sess->mbs_qos_flow_list, second);
    ogs_free(second);
    report = report_event(mbs_sess, OpenAPI_context_status_event_type_QOS_INFO, &before, &data);
    info = jget(report, "qosInfo");
    CHECK(members_conform(info, QOS_INFO, NO_MEMBERS));
    CHECK(jget(info, "qosFlowsAddModRequestList") == NULL);
    CHECK(cJSON_GetArraySize(jget(info, "qosFlowsRelRequestList")) == 1);
    CHECK(cJSON_GetArrayItem(jget(info, "qosFlowsRelRequestList"), 0) &&
            cJSON_GetArrayItem(jget(info, "qosFlowsRelRequestList"), 0)->valueint == 2);
    if (data) cJSON_Delete(data);

    /* nothing changed: nothing to report */
    smf_mbs_ctx_qos_snapshot(mbs_sess, &before);
    notified_clear();
    smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_QOS_INFO, &before);
    CHECK(num_notified == 0);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.17-1: “statusInfo | MbsSessionActivityStatus | C | 0..1 | This IE shall be present if the eventType IE indicates "STATUS_INFO". |”
 * The report of a STATUS_INFO event has the statusInfo, with the activity status of the session (active when the session was
 * created without one, inactive when it was deactivated), and no other of the conditional members.
 */
static void test_cb47efd53734_the_report_of_a_status_info_event_has_the_status_info(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    cJSON *data, *report;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"STATUS_INFO\"}", NULL);
    CHECK(subsc != NULL);

    report = report_event(mbs_sess, OpenAPI_context_status_event_type_STATUS_INFO, NULL, &data);
    CHECK(report != NULL && only_conditional_member(report, "statusInfo"));
    CHECK_STR("ACTIVE", jstr(report, "statusInfo"));
    if (data) cJSON_Delete(data);

    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_INACTIVE;
    report = report_event(mbs_sess, OpenAPI_context_status_event_type_STATUS_INFO, NULL, &data);
    CHECK(report != NULL && only_conditional_member(report, "statusInfo"));
    CHECK_STR("INACTIVE", jstr(report, "statusInfo"));
    if (data) cJSON_Delete(data);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.17-1: “mbsServiceArea | MbsServiceArea | C | 0..1 | This IE shall be present for a Local MBS session if the eventType IE indicates "SERVICE_AREA_INFO". The receiver of this IE shall overwrite any previously stored value with the value received in this IE. |”
 * The report of a SERVICE_AREA_INFO event of a local MBS session has the mbsServiceArea of the session, and no other of the
 * conditional members; for a session that has no service area there is no report.
 */
static void test_764ccd784269_the_report_of_a_service_area_info_event_of_a_local_session_has_its_service_area(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    cJSON *data, *report;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"SERVICE_AREA_INFO\"}", NULL);
    CHECK(subsc != NULL);

    notified_clear();
    smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_SERVICE_AREA_INFO, NULL);
    CHECK(num_notified == 0);

    mbs_sess->mbs_service_area_json = ogs_strdup(AREA_JSON("000009"));
    report = report_event(mbs_sess, OpenAPI_context_status_event_type_SERVICE_AREA_INFO, NULL, &data);
    CHECK(report != NULL && only_conditional_member(report, "mbsServiceArea"));
    CHECK_STR("000009", jstr(cJSON_GetArrayItem(jget(jget(report, "mbsServiceArea"), "taiList"), 0), "tac"));
    if (data) cJSON_Delete(data);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.17-1: “mbsServiceAreaInfoList | map(MbsServiceAreaInfo) | C | 1..N | This IE shall be present for a location dependent MBS service if the eventType IE indicates "SERVICE_AREA_INFO". When present, one map entry shall be provided for each MBS Service Area served by the MBS session. The key of the map shall be the areaSessionId. The receiver of this IE shall overwrite any previously stored value with the value received in this IE. |”
 * The report of a SERVICE_AREA_INFO event of a location dependent session has the mbsServiceAreaInfoList, one entry for each service
 * area of the session with its Area Session ID as the key, and no mbsServiceArea nor another of the conditional members.
 */
static void test_1519343e7ed7_the_report_of_a_service_area_info_event_of_a_location_dependent_session_has_the_service_area_info_list(void)
{
    smf_mbs_sess_t *part_1 = new_multicast_session(), *part_2 = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    cJSON *data, *report, *list;

    CHECK(part_1 != NULL && part_2 != NULL);
    if (!part_1 || !part_2) return;
    ogs_free(part_2->tmgi->mbs_service_id);
    part_2->tmgi->mbs_service_id = ogs_strdup(part_1->tmgi->mbs_service_id);
    part_2->tmgi->plmn_id = part_1->tmgi->plmn_id;
    part_1->location_dependent = true;
    part_1->area_session_id = 4;
    part_1->mbs_service_area_json = ogs_strdup(AREA_JSON("000004"));
    part_2->location_dependent = true;
    part_2->area_session_id = 5;
    part_2->mbs_service_area_json = ogs_strdup(AREA_JSON("000005"));
    subsc = ctx_subscribe(part_1, "{\"eventType\":\"SERVICE_AREA_INFO\"}", NULL);
    CHECK(subsc != NULL);

    report = report_event(part_2, OpenAPI_context_status_event_type_SERVICE_AREA_INFO, NULL, &data);
    CHECK(report != NULL && only_conditional_member(report, "mbsServiceAreaInfoList"));
    list = jget(report, "mbsServiceAreaInfoList");
    CHECK(list != NULL && cJSON_GetArraySize(list) == 2);
    CHECK(jget(jget(list, "4"), "areaSessionId") && jget(jget(list, "4"), "areaSessionId")->valueint == 4);
    CHECK(jget(jget(list, "5"), "areaSessionId") && jget(jget(list, "5"), "areaSessionId")->valueint == 5);
    CHECK_STR("000005", jstr(cJSON_GetArrayItem(jget(jget(jget(list, "5"), "mbsServiceArea"), "taiList"), 0), "tac"));
    if (data) cJSON_Delete(data);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.17-1: “multicastTransAddInfo | MulticastTransportAddressChangeInfo | C | 0..1 | Multicast Transport Address Change Information This IE shall be present if the eventType IE indicates "MULT_TRANS_ADD_CHANGE". |”
 * - TS 29.532 V19.3.0 Table 6.2.6.2.18-1: "llSsm | Ssm | M | 1 | This IE shall indicate the new multicast transport address (i.e. source IP address and destination multicast address) allocated by the MB-UPF to receive the MBS session data over the N19mb reference point. |"
 * - TS 29.532 V19.3.0 Table 6.2.6.2.18-1: "cTeid | Uint32 | M | 1 | This IE shall contain the new Common TEID allocated by the MB-UPF to receive the MBS session data over the N19mb reference point. |"
 * The report of a MULT_TRANS_ADD_CHANGE event has the multicastTransAddInfo, with the low layer SSM and the common TEID that the
 * MB-UPF allocated, and no other of the conditional members; when the session has no multicast transport there is nothing to report.
 */
static void test_6fa5e9d45515_the_report_of_a_multicast_transport_change_has_the_new_address_and_teid(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_subsc_t *subsc;
    cJSON *data, *report, *info;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = ctx_subscribe(mbs_sess, "{\"eventType\":\"MULT_TRANS_ADD_CHANGE\"}", NULL);
    CHECK(subsc != NULL);

    notified_clear();
    smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE, NULL);
    CHECK(num_notified == 0);

    give_multicast_transport(mbs_sess);
    report = report_event(mbs_sess, OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE, NULL, &data);
    CHECK(report != NULL && only_conditional_member(report, "multicastTransAddInfo"));
    info = jget(report, "multicastTransAddInfo");
    CHECK(members_conform(info, MULTICAST_TRANSPORT_ADDRESS_CHANGE_INFO, MULTICAST_TRANSPORT_ADDRESS_CHANGE_INFO_REQUIRED));
    CHECK_STR("10.20.30.1", jstr(jget(jget(info, "llSsm"), "sourceIpAddr"), "ipv4Addr"));
    CHECK_STR("232.1.1.1", jstr(jget(jget(info, "llSsm"), "destIpAddr"), "ipv4Addr"));
    CHECK(jget(info, "cTeid") && (int)jget(info, "cTeid")->valuedouble == 0x1234);
    if (data) cJSON_Delete(data);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.18-1: "areaSessionId | AreaSessionId | C | 0..1 | This IE shall be present for a location dependent MBS session. When present, it shall indicate the Area Session ID of the part of the location dependent MBS session for which the new multicast transport address is provided. |"
 * The multicast transport change of a part of a location dependent MBS session carries the Area Session ID of that part, the one
 * that the new address is for; that of a session that is not location dependent has none.
 */
static void test_a339f19cc860_the_transport_change_of_a_part_of_a_location_dependent_session_has_its_area_session_id(void)
{
    smf_mbs_sess_t *part = new_multicast_session(), *plain = new_multicast_session();
    cJSON *data, *report, *info;

    CHECK(part != NULL && plain != NULL);
    if (!part || !plain) return;
    give_multicast_transport(part);
    give_multicast_transport(plain);
    part->location_dependent = true;
    part->area_session_id = 6;
    CHECK(ctx_subscribe(part, "{\"eventType\":\"MULT_TRANS_ADD_CHANGE\"}", NULL) != NULL);
    CHECK(ctx_subscribe(plain, "{\"eventType\":\"MULT_TRANS_ADD_CHANGE\"}", NULL) != NULL);

    report = report_event(part, OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE, NULL, &data);
    info = jget(report, "multicastTransAddInfo");
    CHECK(info != NULL && jget(info, "areaSessionId") && jget(info, "areaSessionId")->valueint == 6);
    if (data) cJSON_Delete(data);

    report = report_event(plain, OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE, NULL, &data);
    info = jget(report, "multicastTransAddInfo");
    CHECK(info != NULL && jget(info, "areaSessionId") == NULL);
    if (data) cJSON_Delete(data);
}

/* ---- QosFlowProfile (TS 29.532 clause 6.2.6.2.21) ---- */

/* The QosFlowProfile of the flow with the QFI \p qfi in the QOS_INFO report, NULL when the flow is not in it */
static cJSON *profile_in_report(cJSON *report, int qfi)
{
    cJSON *item;

    cJSON_ArrayForEach(item, jget(jget(report, "qosInfo"), "qosFlowsAddModRequestList"))
        if (jget(item, "qfi") && jget(item, "qfi")->valueint == qfi)
            return jget(item, "qosFlowProfile");
    return NULL;
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.21-1: "arp | Arp | C | 0..1 | This IE shall be present when establishing an MBS QoS flow; it may be present when modifying an MBS QoS flow. When present, this IE shall contain the Allocation and Retention Priority (ARP) assigned to the MBS QoS flow."
 * The qosFlowProfile of a flow that is established has the arp, the allocation and retention priority assigned to the flow: that
 * which the flow was given when it has one, and that which the MB-SMF gives the NG-RAN node for a flow that was given none (priority
 * level 8, not able to pre-empt, not pre-emptable), so that both tell the same.
 */
static void test_0f7fe34a10a2_the_profile_of_an_established_flow_has_the_arp_assigned_to_the_flow(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_qos_flow_t *with_arp;
    cJSON *data, *report, *profile, *arp;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(ctx_subscribe(mbs_sess, "{\"eventType\":\"QOS_INFO\"}", NULL) != NULL);
    with_arp = add_flow(mbs_sess, 2, 8, true);
    with_arp->arp_priority_level = 3;
    with_arp->arp_may_preempt = true;
    with_arp->arp_preemptable = false;

    report = report_event(mbs_sess, OpenAPI_context_status_event_type_QOS_INFO, NULL, &data);
    CHECK(report != NULL);

    /* the flow that was given an ARP (QFI 2) */
    profile = profile_in_report(report, 2);
    arp = jget(profile, "arp");
    CHECK(arp != NULL);
    CHECK(jget(arp, "priorityLevel") && jget(arp, "priorityLevel")->valueint == 3);
    CHECK_STR("MAY_PREEMPT", jstr(arp, "preemptCap"));
    CHECK_STR("NOT_PREEMPTABLE", jstr(arp, "preemptVuln"));

    /* the one that was given none (the default flow, QFI 1) */
    profile = profile_in_report(report, 1);
    CHECK(profile != NULL);
    arp = jget(profile, "arp");
    CHECK(arp != NULL);
    CHECK(jget(arp, "priorityLevel") && jget(arp, "priorityLevel")->valueint == 8);
    CHECK_STR("NOT_PREEMPT", jstr(arp, "preemptCap"));
    CHECK_STR("NOT_PREEMPTABLE", jstr(arp, "preemptVuln"));
    if (data) cJSON_Delete(data);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.21-1: "nonDynamic5Qi | NonDynamic5Qi | C | 0..1 | When present, this IE shall indicate the QoS Characteristics for a standardized or pre-configured 5QI for downlink. (NOTE)"
 * The nonDynamic5Qi of the profile of a flow with a standardized or pre-configured 5QI has the QoS characteristics of the flow that
 * differ from those of the 5QI (the priority level and the averaging window here) and is left out when there are none.
 */
static void test_3d042419c5b3_the_non_dynamic_5qi_has_the_characteristics_of_a_standardized_5qi_that_differ(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_qos_flow_t *tuned;
    cJSON *data, *report, *profile, *non_dynamic;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(ctx_subscribe(mbs_sess, "{\"eventType\":\"QOS_INFO\"}", NULL) != NULL);
    tuned = add_flow(mbs_sess, 2, 1, true);
    tuned->gbr = true;
    tuned->mfbr = 4000000;
    tuned->gfbr = 2000000;
    tuned->has_priority_level = true;
    tuned->priority_level = 20;
    tuned->has_aver_window = true;
    tuned->aver_window = 1500;

    report = report_event(mbs_sess, OpenAPI_context_status_event_type_QOS_INFO, NULL, &data);
    profile = profile_in_report(report, 2);
    non_dynamic = jget(profile, "nonDynamic5Qi");
    CHECK(non_dynamic != NULL && jget(profile, "dynamic5Qi") == NULL);
    CHECK(jget(non_dynamic, "priorityLevel") && jget(non_dynamic, "priorityLevel")->valueint == 20);
    CHECK(jget(non_dynamic, "averWindow") && jget(non_dynamic, "averWindow")->valueint == 1500);
    /* the default flow has no characteristic of its own */
    profile = profile_in_report(report, 1);
    CHECK(profile != NULL && jget(profile, "nonDynamic5Qi") == NULL);
    if (data) cJSON_Delete(data);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.21-1: "NOTE: Either the nonDynamic5Qi IE or the dynamic5Qi IE may be present when establishing a QoS flow. Either the nonDynamic5Qi IE or the dynamic5Qi IE may be present when modifying a QoS flow; when present, the received nonDynamic5Qi IE or dynamic5Qi IE shall replace any value received previously for this IE."
 * A profile has either the nonDynamic5Qi or the dynamic5Qi and not both, when a flow is established and when it is modified: a flow
 * with a dynamically assigned 5QI has the dynamic5Qi, and when a flow that had the nonDynamic5Qi is modified to a dynamically
 * assigned 5QI the profile that replaces it has the dynamic5Qi only.
 */
static void test_6d128e734ad8_a_profile_has_the_non_dynamic_5qi_or_the_dynamic_5qi_and_the_new_one_replaces_the_old(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    smf_mbs_ctx_qos_snapshot_t before;
    smf_mbs_qos_flow_t *flow;
    cJSON *data, *report, *profile;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(ctx_subscribe(mbs_sess, "{\"eventType\":\"QOS_INFO\"}", NULL) != NULL);
    flow = add_flow(mbs_sess, 2, 9, true);
    flow->has_priority_level = true;
    flow->priority_level = 30;

    report = report_event(mbs_sess, OpenAPI_context_status_event_type_QOS_INFO, NULL, &data);
    profile = profile_in_report(report, 2);
    CHECK(jget(profile, "nonDynamic5Qi") != NULL && jget(profile, "dynamic5Qi") == NULL);
    if (data) cJSON_Delete(data);

    /* the flow is modified to a dynamically assigned 5QI */
    smf_mbs_ctx_qos_snapshot(mbs_sess, &before);
    flow->five_qi = 128;
    flow->dynamic_5qi = true;
    flow->packet_delay_budget = 50;
    flow->per_scalar = 1;
    flow->per_exponent = 3;
    report = report_event(mbs_sess, OpenAPI_context_status_event_type_QOS_INFO, &before, &data);
    profile = profile_in_report(report, 2);
    CHECK(profile != NULL && jget(profile, "dynamic5Qi") != NULL && jget(profile, "nonDynamic5Qi") == NULL);
    CHECK(jget(jget(profile, "dynamic5Qi"), "packetDelayBudget") &&
            jget(jget(profile, "dynamic5Qi"), "packetDelayBudget")->valueint == 50);
    CHECK_STR("1E-3", jstr(jget(profile, "dynamic5Qi"), "packetErrRate"));
    CHECK(jget(profile, "5qi") && jget(profile, "5qi")->valueint == 128);
    if (data) cJSON_Delete(data);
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

    test_9ceacefc7efd_the_collection_is_served_under_the_api_root_and_version_and_the_location_is_under_it();
    test_9e0b8e8e6bcc_an_individual_subscription_is_the_one_whose_id_is_in_the_uri();
    test_d4296bad0039_the_post_needs_the_context_status_subscribe_req_data_with_its_subscription();
    test_ed9321938869_67d3534502a8_the_post_creates_an_individual_subscription_for_the_context_of_a_multicast_session();
    test_f87e51c7b376_the_patch_of_an_individual_subscription_has_no_query_parameter();
    test_fa728761c90c_28df517a528b_436839373930_d1a006095ed2_the_patch_body_is_the_array_of_patch_items_for_the_context_status_subscription();
    test_97864c910c69_1a9e66bf8b62_c921d119766f_2c2800c289c7_the_mandatory_members_of_the_subscription();
    test_b890c759de98_the_notify_correlation_id_is_in_the_subscription_and_in_the_notifications();
    test_f8bf852d22f8_the_expiry_time_ends_the_notifications_of_the_subscription();
    test_1df4f676d7c2_the_event_type_of_a_context_status_event_is_mandatory();
    test_0b655c07d09b_the_reporting_mode_says_whether_the_event_is_reported_continuously_or_one_time_only();
    test_ca1e800a1d4e_a0778141bf86_the_immediate_report_indication_asks_for_the_current_status_in_the_response();
    test_1d8ea0f22967_e86753e594cd_9d5e04bdd158_5e15a986b5f0_the_subscribe_response_has_the_subscription_the_reports_and_the_context();
    test_3f0eba81abc4_the_any_ue_indication_is_that_of_the_session();
    test_c044e084ef9f_the_start_time_is_that_of_the_multicast_session();
    test_26ae3332b627_the_mbs_service_area_is_present_for_a_local_mbs_session();
    test_91e045ce7a52_the_service_area_info_list_has_an_entry_for_each_area_of_a_location_dependent_session();
    test_08c7177705c8_cc9bf5e1c498_28ee368059a8_the_context_status_notify_is_a_post_to_the_notification_uri_of_the_subscription();
    test_77fc2a01d076_d9d0741ff5fd_each_report_has_its_event_type_and_the_time_in_utc_of_the_event();
    test_7901a6a17957_b7f064e3aeb5_8e772d35eb1a_53d5695b44de_f63608cf0d44_the_qos_info_lists_the_flows_to_add_modify_and_release();
    test_cb47efd53734_the_report_of_a_status_info_event_has_the_status_info();
    test_764ccd784269_the_report_of_a_service_area_info_event_of_a_local_session_has_its_service_area();
    test_1519343e7ed7_the_report_of_a_service_area_info_event_of_a_location_dependent_session_has_the_service_area_info_list();
    test_6fa5e9d45515_the_report_of_a_multicast_transport_change_has_the_new_address_and_teid();
    test_a339f19cc860_the_transport_change_of_a_part_of_a_location_dependent_session_has_its_area_session_id();
    test_0f7fe34a10a2_the_profile_of_an_established_flow_has_the_arp_assigned_to_the_flow();
    test_3d042419c5b3_the_non_dynamic_5qi_has_the_characteristics_of_a_standardized_5qi_that_differ();
    test_6d128e734ad8_a_profile_has_the_non_dynamic_5qi_or_the_dynamic_5qi_and_the_new_one_replaces_the_old();

    answer_clear();
    notified_clear();
    printf("smf-mbs-nmbsmf-ctxrows: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
