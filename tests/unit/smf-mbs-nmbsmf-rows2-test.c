/*
 * Row tests of the MB-SMF (src/smf), second set: the resources and methods of the Nmbsmf_MBSSession API for the MBS sessions
 * and their status subscriptions (TS 29.532 clause 6.2.3), the data types and application errors of its tables (clauses
 * 6.2.6 and 6.2.7), and the N4mb requests of the MB-SMF to the MB-UPF (TS 29.244 as clause 5.34 of TS 23.501 and TS 29.244 use them).
 *
 * The requests enter where an SBI server hands them to the SMF: smf_state_operational() with an SBI server event that
 * carries a real HTTP request (method, path, query parameters, headers, body) on a fake stream. The answer is what
 * the SBI server would send: status, headers and body. What the MB-SMF sends to an MB-UPF (PFCP) and to a subscriber
 * (HTTP) is caught where the message leaves.
 *
 * Every test name carries the 12-hex id of the requirement row of board 84 that it proves.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-nmbsmf-rows2`.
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
#include "n4mb-handler.h"
#include "ngap-build.h"
#include "asn_internal.h"
#include "mbs-legs.h"
#include "mbs-charging.h"
#include "mbs-n3mb.h"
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
    char dir[] = "/tmp/smf-mbs-nmbsmf-rows2-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-mbs-nmbsmf-rows2", "-c", path, NULL };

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
    size_t body_len;            /* the bytes of the body (a multipart body holds NUL bytes) */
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
    if (response->http.content) {
        answer.body_len = response->http.content_length ? response->http.content_length : strlen(response->http.content);
        answer.body = ogs_malloc(answer.body_len + 1);
        memcpy(answer.body, response->http.content, answer.body_len);
        answer.body[answer.body_len] = 0;
    }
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

/* ---- what the MB-SMF sends out is caught: the PFCP requests to an MB-UPF and the StatusNotify to a subscriber ---- */

#define MAX_SENT 16
typedef struct {
    ogs_pfcp_node_t *node;
    uint8_t type;
    uint64_t seid;              /* the SEID of the header: that of the MB-UPF */
    ogs_pool_id_t stream_id;    /* the SBI stream that waits for the answer of the MB-UPF */
    uint8_t *body;              /* the message as it goes on the wire, without its header */
    size_t body_len;
} sent_t;
static sent_t sent[MAX_SENT];
static int num_sent;

typedef struct {
    char *method;
    char *uri;
    char *content;
} notified_t;
static notified_t notified[MAX_SENT];
static int num_notified;

static void sent_clear(void)
{
    int i;

    for (i = 0; i < num_notified && i < MAX_SENT; i++) {
        ogs_free(notified[i].method);
        ogs_free(notified[i].uri);
        ogs_free(notified[i].content);
    }
    memset(notified, 0, sizeof(notified));
    for (i = 0; i < num_sent && i < MAX_SENT; i++)
        if (sent[i].body) ogs_free(sent[i].body);
    memset(sent, 0, sizeof(sent));
    num_sent = 0;
    num_notified = 0;
}

ogs_pfcp_xact_t *__wrap_ogs_pfcp_xact_local_create(ogs_pfcp_node_t *node, void (*cb)(ogs_pfcp_xact_t *, void *), void *data);
int __wrap_ogs_pfcp_xact_update_tx(ogs_pfcp_xact_t *xact, ogs_pfcp_header_t *hdesc, ogs_pkbuf_t *pkbuf);
int __wrap_ogs_pfcp_xact_commit(ogs_pfcp_xact_t *xact);
void __wrap_smf_mbs_nrf_session_created(smf_mbs_sess_t *mbs_sess);
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data);

ogs_pfcp_xact_t *__wrap_ogs_pfcp_xact_local_create(ogs_pfcp_node_t *node, void (*cb)(ogs_pfcp_xact_t *, void *), void *data)
{
    ogs_pfcp_xact_t *xact = ogs_calloc(1, sizeof(*xact));

    (void)cb;
    (void)data;
    xact->node = node;
    return xact;
}

int __wrap_ogs_pfcp_xact_update_tx(ogs_pfcp_xact_t *xact, ogs_pfcp_header_t *hdesc, ogs_pkbuf_t *pkbuf)
{
    sent_t *s = &sent[num_sent < MAX_SENT ? num_sent : MAX_SENT - 1];

    s->node = xact->node;
    s->type = hdesc->type;
    s->seid = hdesc->seid;
    s->stream_id = xact->assoc_stream_id;
    if (s->body) ogs_free(s->body);
    s->body = ogs_memdup(pkbuf->data, pkbuf->len);
    s->body_len = pkbuf->len;
    num_sent++;
    ogs_pkbuf_free(pkbuf);
    return OGS_OK;
}

int __wrap_ogs_pfcp_xact_commit(ogs_pfcp_xact_t *xact)
{
    (void)xact;
    return OGS_OK;
}

/* the profile of the MB-SMF at the NRF is not under test (this MB-SMF has none) */
void __wrap_smf_mbs_nrf_session_created(smf_mbs_sess_t *mbs_sess)
{
    (void)mbs_sess;
}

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

/* ---- Nmbsmf_TMGI ---- */

#define TMGI_PATH "/nmbsmf-tmgi/v1/tmgi"

static void cleanup_tmgis(void)
{
    smf_tmgi_deallocate_all();
}

#define SUBSCS_PATH "/nmbsmf-mbssession/v1/mbs-sessions/subscriptions"
#define NOTIFY_URI "http://127.0.91.50:9000/notify"

/* A broadcast MBS session as the Create handler leaves it, for the requests that name it by its TMGI */
static smf_mbs_sess_t *new_session(void)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    smf_mbs_sess_t *mbs_sess;

    ogs_free(expiration);
    if (!tmgi) return NULL;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    if (!mbs_sess) return NULL;
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    smf_mbs_sess_create_mbs_data_forwarding(mbs_sess);
    return mbs_sess;
}

/* The StatusSubscribeReqData for \p mbs_sess; a member is left out when its name is \p drop */
static char *subscribe_body(smf_mbs_sess_t *mbs_sess, const char *drop)
{
    char *id = ogs_msprintf("{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}",
            mbs_sess->tmgi->mbs_service_id);
    char *body = ogs_msprintf("{\"subscription\":{%s%s,%s%s}}",
            drop && !strcmp(drop, "mbsSessionId") ? "" : "\"mbsSessionId\":",
            drop && !strcmp(drop, "mbsSessionId") ? "\"x\":1" : id,
            drop && !strcmp(drop, "eventList") ? "\"x\":2," : "\"eventList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}],",
            drop && !strcmp(drop, "notifyUri") ? "\"x\":3" : "\"notifyUri\":\"" NOTIFY_URI "\",\"nfcInstanceId\":\"2f0d1d6c-9b5e-4a43-8c9e-6a3f4a0c1b11\"");

    ogs_free(id);
    return body;
}

/* the id of the subscription that the Location of the 201 names */
static const char *location_id(void)
{
    const char *last = answer.location ? strrchr(answer.location, '/') : NULL;

    return last ? last + 1 : NULL;
}

static smf_mbs_subsc_t *subscribe_ok(smf_mbs_sess_t *mbs_sess)
{
    char *body = subscribe_body(mbs_sess, NULL);

    drive("POST", SUBSCS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    return answer.status == OGS_SBI_HTTP_STATUS_CREATED && location_id() ? smf_mbs_subsc_find_by_id(location_id()) : NULL;
}

#define SESSIONS_PATH "/nmbsmf-mbssession/v1/mbs-sessions"

static ogs_mbs_service_area_t *area_of_tacs(const char *tac1, const char *tac2)
{
    ogs_mbs_service_area_t *area = ogs_calloc(1, sizeof(*area));
    const char *tacs[2] = { tac1, tac2 };
    int i;

    area->tai_list = ogs_calloc(1, sizeof(*area->tai_list));
    for (i = 0; i < 2; i++) {
        ogs_tai_t *tai;
        if (!tacs[i]) continue;
        tai = ogs_calloc(1, sizeof(*tai));
        ogs_plmn_id_build(&tai->plmn_id, 1, 1, 2);
        tai->tac = ogs_strdup(tacs[i]);
        ogs_list_add(area->tai_list, tai);
    }
    return area;
}

static int session_tai_count(const smf_mbs_sess_t *mbs_sess)
{
    return mbs_sess->mbs_service_area && mbs_sess->mbs_service_area->tai_list ?
        ogs_list_count(mbs_sess->mbs_service_area->tai_list) : 0;
}

#define PATCH_ADD_AREA "[{\"op\":\"add\",\"path\":\"/mbsServiceArea\",\"value\":{\"taiList\":[" \
    "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"1\"}]}}]"
#define PATCH_ADD_TAI(tac) "[{\"op\":\"add\",\"path\":\"/mbsServiceArea/taiList/-\",\"value\":" \
    "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"" tac "\"}}]"

#define PLMN_MEMBER "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define CONSUMER_INSTANCE_ID "2f0d1d6c-9b5e-4a43-8c9e-6a3f4a0c1b11"
#define CONTEXT_UPDATE_PATH SESSIONS_PATH "/contexts/update"

static void pfcp_peers_associate(void)
{
    ogs_pfcp_node_t *node;

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node)
        node->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
}

/* The answer of the MB-UPF to the N4mb Session Establishment Request: accepted, with its SEID and its ingress tunnel address */
static void establishment_answer(smf_mbs_sess_t *s, ogs_pool_id_t stream_id, const char *ingress, uint64_t upf_seid)
{
    ogs_pfcp_session_establishment_response_t rsp;
    ogs_pfcp_f_seid_t f_seid;
    ogs_pfcp_local_ingress_tunnel_t lit;
    ogs_pfcp_xact_t xact;
    smf_mbs_leg_scope_t scope;
    uint64_t smf_seid = s->smf_n4mb_seid;

    memset(&rsp, 0, sizeof(rsp));
    memset(&xact, 0, sizeof(xact));
    memset(&f_seid, 0, sizeof(f_seid));
    memset(&lit, 0, sizeof(lit));
    xact.assoc_stream_id = stream_id;
    xact.local_seid = smf_seid;

    rsp.cause.presence = 1;
    rsp.cause.u8 = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    f_seid.ipv4 = 1;
    f_seid.seid = htobe64(upf_seid);
    f_seid.addr = inet_addr("127.0.9.9");
    rsp.up_f_seid.presence = 1;
    rsp.up_f_seid.data = &f_seid;
    rsp.up_f_seid.len = 1 + 8 + 4;
    lit.ipv4 = 1;
    lit.port = htons(5000);
    lit.addr = inet_addr(ingress);
    rsp.created_traffic_endpoint.presence = 1;
    rsp.created_traffic_endpoint.local_ingress_tunnel.presence = 1;
    rsp.created_traffic_endpoint.local_ingress_tunnel.data = &lit;
    rsp.created_traffic_endpoint.local_ingress_tunnel.len = 1 + 2 + 4;

    smf_mbs_leg_scope_begin(&scope, s, smf_seid);
    smf_n4mb_handle_session_establishment_response(s, &xact, &rsp);
    smf_mbs_leg_scope_end(&scope);
}

static void deletion_answer(smf_mbs_sess_t *s)
{
    ogs_pfcp_session_deletion_response_t rsp;
    ogs_pfcp_xact_t xact;
    smf_mbs_leg_scope_t scope;
    uint64_t smf_seid = s->smf_n4mb_seid;

    memset(&rsp, 0, sizeof(rsp));
    memset(&xact, 0, sizeof(xact));
    rsp.cause.presence = 1;
    rsp.cause.u8 = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;

    smf_mbs_leg_scope_begin(&scope, s, smf_seid);
    smf_n4mb_handle_session_deletion_response(s, &xact, &rsp);
    smf_mbs_leg_scope_end(&scope);
}

/* A session that no MB-UPF holds any more is released as it is */
static void release_quietly(smf_mbs_sess_t *mbs_sess)
{
    mbs_sess->upf_n4mb_seid = 0;
    smf_mbs_sess_release(mbs_sess);
}

/* The Create request as the consumer sends it: \p members are the members of mbsSession besides the service type */
static void post_create(const char *service_type, const char *members)
{
    char *body = ogs_msprintf("{\"mbsSession\":{\"serviceType\":\"%s\",%s}}", service_type, members);

    pfcp_peers_associate();
    sent_clear();
    drive("POST", SESSIONS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
}

/* A multicast MBS session created through the API, as far as the MB-SMF goes before the MB-UPF answers: the N4mb Session
 * Establishment Request is out. NULL when the Create was refused. */
static smf_mbs_sess_t *create_waiting(const char *members)
{
    int before = ogs_list_count(&smf_self()->smf_mbs_sess_list);

    post_create("MULTICAST", members);
    if (ogs_list_count(&smf_self()->smf_mbs_sess_list) != before + 1)
        return NULL;
    return ogs_list_last(&smf_self()->smf_mbs_sess_list);
}

/* ... and the answer of the MB-UPF, which answers the Create */
static smf_mbs_sess_t *create_answered(const char *members)
{
    smf_mbs_sess_t *mbs_sess = create_waiting(members);

    if (!mbs_sess || num_sent != 1)
        return NULL;
    establishment_answer(mbs_sess, sent[0].stream_id, "10.20.30.1", 0x111);
    return mbs_sess;
}

/* ---- Nmbsmf_MBSSession: the individual subscription and the individual MBS session (TS 29.532 clauses 6.2.3.3 to 6.2.3.5) ---- */

#define PATCH_JSON(path, body) drive("PATCH", (path), "application/json-patch+json", (body), NULL, NULL)

static cJSON *jget(cJSON *object, const char *name)
{
    return object ? cJSON_GetObjectItemCaseSensitive(object, name) : NULL;
}

static const char *jstr(cJSON *object, const char *name)
{
    cJSON *item = jget(object, name);

    return item && cJSON_IsString(item) ? item->valuestring : NULL;
}

/* the path of a Location header: what follows the apiRoot */
static const char *path_of_location(const char *location)
{
    const char *p = location ? strstr(location, "/nmbsmf-mbssession/") : NULL;

    return p ? p : "";
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.3.5.1: "This resource represents an individual subscription for an MBS session in the MB-SMF, which are updated with StatusSubscribe service operation, or are deleted with StatusUnsubscribe service operation."
 * - TS 29.532 V19.3.0 clause 6.2.3.5.3.1: "This method updates an individual subscription resource for an MBS session in the MB-SMF with StatusSubscribe service operation for the subscription update (see clause 5.3.2.6.3)."
 * - TS 29.532 V19.3.0 clause 6.2.3.5.3.2: "This method deletes an individual subscription resource for an MBS session in the MB-SMF with StatusUnsubscribe service operation."
 * The individual subscription is updated by a PATCH (StatusSubscribe) and deleted by a DELETE (StatusUnsubscribe); once
 * deleted it is not there to be updated, and the resource offers no other method.
 */
static void test_969f7a090f1f_27eedb7b4bab_the_individual_subscription_is_updated_with_patch_and_deleted_with_delete(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    char *path, *id;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = subscribe_ok(mbs_sess);
    CHECK(subsc != NULL);
    if (!subsc) return;
    id = ogs_strdup(subsc->id);
    path = ogs_msprintf(SUBSCS_PATH "/%s", id);

    PATCH_JSON(path, "[{\"op\":\"add\",\"path\":\"/expiryTime\",\"value\":\"2099-01-01T00:00:00Z\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    subsc = smf_mbs_subsc_find_by_id(id);
    CHECK(subsc && subsc->expiry_time && !strcmp(subsc->expiry_time, "2099-01-01T00:00:00Z"));

    drive("POST", path, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED);
    CHECK(answer.allow && strstr(answer.allow, "PATCH") && strstr(answer.allow, "DELETE"));

    drive("DELETE", path, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(smf_mbs_subsc_find_by_id(id) == NULL);
    PATCH_JSON(path, "[{\"op\":\"add\",\"path\":\"/expiryTime\",\"value\":\"2099-01-01T00:00:00Z\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    ogs_free(path);
    ogs_free(id);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.5.3.1-3: "MbsSessionSubscription | M | 1 | 200 OK | Upon success, a response body shall be returned containing the updated Status Subscription."
 * The answer to the PATCH of a subscription is a 200 with the MbsSessionSubscription of TS29571_CommonData.yaml as it is
 * after the change: the event list is the one that the PATCH set, the expiry time is the new one, the MBS session ID names
 * the session, and every event of the list has its eventType.
 */
static void test_9967244a62c6_2a2ad6b9a864_the_patch_of_a_subscription_is_answered_with_the_updated_mbs_session_subscription(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    cJSON *json, *list, *event, *id;
    char *path;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = subscribe_ok(mbs_sess);
    CHECK(subsc != NULL);
    if (!subsc) return;
    path = ogs_msprintf(SUBSCS_PATH "/%s", subsc->id);
    PATCH_JSON(path,
            "[{\"op\":\"replace\",\"path\":\"/eventList\",\"value\":[{\"eventType\":\"MBS_REL_TMGI_EXPIRY\"}]},"
            "{\"op\":\"add\",\"path\":\"/expiryTime\",\"value\":\"2099-02-03T04:05:06Z\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    json = answer_json();
    CHECK(json != NULL);
    if (json) {
        list = jget(json, "eventList");
        event = list ? cJSON_GetArrayItem(list, 0) : NULL;
        CHECK(list && cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
        CHECK_STR("MBS_REL_TMGI_EXPIRY", jstr(event, "eventType"));
        CHECK_STR("2099-02-03T04:05:06Z", jstr(json, "expiryTime"));
        id = jget(jget(json, "mbsSessionId"), "tmgi");
        CHECK(id != NULL);
        if (id)
            CHECK(strcasecmp(mbs_sess->tmgi->mbs_service_id, jstr(id, "mbsServiceId") ? jstr(id, "mbsServiceId") : "") == 0);
        cJSON_Delete(json);
    }
    ogs_free(path);
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.3.3.3.2: "This method deletes an individual MBS session resource in the MB-SMF."
 * - TS 29.532 V19.3.0 Table 6.2.3.3.3.2-3: "n/a | | | 204 No Content | Successful response"
 * The DELETE of the individual MBS session deletes it: the MB-UPF is told to delete the N4mb session, the answer is a 204
 * with no body, and once the MB-UPF has confirmed the MB-SMF holds the session no more, so that a second DELETE finds none.
 */
static void test_a10d93dc23ae_6a639a20341c_the_delete_deletes_the_individual_mbs_session_resource(void)
{
    smf_mbs_sess_t *mbs_sess = create_answered("\"tmgiAllocReq\":true");
    ogs_pool_id_t id;
    char *path;

    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (!mbs_sess) return;
    id = mbs_sess->id;
    path = ogs_msprintf(SESSIONS_PATH "/%s", mbs_sess->mbs_session_ref);

    sent_clear();
    drive("DELETE", path, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && answer.body == NULL);
    CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_DELETION_REQUEST_TYPE);
    deletion_answer(mbs_sess);
    CHECK(smf_mbs_sess_find_by_id(id) == NULL);

    drive("DELETE", path, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_MBS_SESSION", json_cause());
    ogs_free(path);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.4.3.1-2: "StatusSubscribeReqData | M | 1 | Data within the StatusSubscribe Request"
 * The request body of the POST on the subscriptions is the StatusSubscribeReqData and it is mandatory: a POST without a
 * body, or with a body that has no subscription, creates nothing and is answered 400; with it a subscription is created.
 */
static void test_a1c8e1131b27_the_status_subscribe_request_data_is_mandatory_in_the_post_on_the_subscriptions(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    char *body;
    int before;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    before = ogs_list_count(&smf_self()->smf_mbs_subsc_list);

    drive("POST", SUBSCS_PATH, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    drive("POST", SUBSCS_PATH, NULL, "{}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    drive("POST", SUBSCS_PATH, NULL, "{\"x\":1}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_subsc_list) == before);

    body = subscribe_body(mbs_sess, NULL);
    drive("POST", SUBSCS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_subsc_list) == before + 1);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.7-1: "subscription | MbsSessionSubscription | M | 1 | MbsSession Status subscription to be created |"
 * The subscription member of the StatusSubscribeReqData is the subscription to create: what it holds (the MBS session,
 * the events, the notification URI, the correlation ID and the expiry time) is what the MB-SMF keeps, and the answer
 * represents that subscription.
 */
static void test_98c156fdbe50_the_subscription_of_the_request_is_the_subscription_that_is_created(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    char *body;
    cJSON *json, *sub;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    body = ogs_msprintf("{\"subscription\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
            "\"eventList\":[{\"eventType\":\"INGRESS_TUNNEL_ADD_CHANGE\"},{\"eventType\":\"MBS_REL_TMGI_EXPIRY\"}],"
            "\"notifyUri\":\"" NOTIFY_URI "\",\"notifyCorrelationId\":\"corr-98c\",\"expiryTime\":\"2099-03-04T05:06:07Z\"}}",
            mbs_sess->tmgi->mbs_service_id);
    drive("POST", SUBSCS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    subsc = location_id() ? smf_mbs_subsc_find_by_id(location_id()) : NULL;
    CHECK(subsc != NULL);
    if (subsc) {
        CHECK(subsc->mbs_sess_id == mbs_sess->id);
        CHECK_STR(NOTIFY_URI, subsc->notify_uri);
        CHECK_STR("corr-98c", subsc->notify_correlation_id);
        CHECK_STR("2099-03-04T05:06:07Z", subsc->expiry_time);
        CHECK(subsc->events == (SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_INGRESS_TUNNEL_ADD_CHANGE) |
                    SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_MBS_REL_TMGI_EXPIRY)));
    }
    json = answer_json();
    sub = jget(json, "subscription");
    CHECK(sub != NULL);
    if (sub) {
        cJSON *list = jget(sub, "eventList");

        CHECK(list && cJSON_GetArraySize(list) == 2);
        CHECK_STR("2099-03-04T05:06:07Z", jstr(sub, "expiryTime"));
    }
    if (json) cJSON_Delete(json);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.3.3.1-2: "array(PatchItem) | M | 1 | List of changes to be made to the MBS session resource (i.e. ExtMbsSession data type), according to the JSON PATCH format specified in IETF RFC 6902 [16]."
 * The PATCH of the individual MBS session carries the list of PatchItem and it is mandatory: a PATCH without a body, or
 * with a body that is no array of PatchItem, changes nothing and is answered 400; the list is applied as RFC 6902 says.
 */
static void test_afed2fc84204_the_patch_of_the_individual_mbs_session_takes_a_list_of_patch_items(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    char *path;

    CHECK(mbs_sess != NULL && mbs_sess->mbs_session_ref != NULL);
    if (!mbs_sess || !mbs_sess->mbs_session_ref) return;
    path = ogs_msprintf(SESSIONS_PATH "/%s", mbs_sess->mbs_session_ref);

    drive("PATCH", path, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    PATCH_JSON(path, "{\"op\":\"add\",\"path\":\"/mbsServiceArea\",\"value\":{}}");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(session_tai_count(mbs_sess) == 0);

    PATCH_JSON(path, PATCH_ADD_AREA);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(session_tai_count(mbs_sess) == 1);
    PATCH_JSON(path, PATCH_ADD_TAI("7"));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(session_tai_count(mbs_sess) == 2);
    ogs_free(path);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.4.3.1-5: "Location | string | M | 1 | Contains the URI of the newly created resource, according to the structure: {apiRoot}/nmbsmf-mbssession/<apiVersion>/mbs-sessions/subscriptions/{subscriptionId}"
 * The Location of the 201 is the URI of the new resource, {apiRoot}/nmbsmf-mbssession/<apiVersion>/mbs-sessions/subscriptions/{subscriptionId}:
 * what follows the apiRoot is the resource path of the subscription, so that a request to it reaches that subscription.
 */
static void test_c15726092f33_59f6cacbe11d_the_location_of_the_201_is_the_uri_of_the_new_subscription(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    char *prefix, *expected;
    const char *path;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = subscribe_ok(mbs_sess);
    CHECK(subsc != NULL);
    if (!subsc) return;
    prefix = ogs_msprintf("http://127.0.0.4:7777/nmbsmf-mbssession/v1/mbs-sessions/subscriptions/");
    CHECK(answer.location && !strncmp(answer.location, prefix, strlen(prefix)));
    expected = ogs_msprintf("%s%s", prefix, subsc->id);
    CHECK_STR(expected, answer.location);
    path = path_of_location(answer.location);
    PATCH_JSON(path, "[{\"op\":\"add\",\"path\":\"/notifyCorrelationId\",\"value\":\"via-location\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK_STR("via-location", subsc->notify_correlation_id);
    ogs_free(prefix);
    ogs_free(expected);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.5.3.1-2: "array(PatchItem) | M | 1 | It shall contain the list of changes to be made to the Status Subscription (i.e. MbsSessionSubscription data type), according to the JSON PATCH format specified in IETF RFC 6902 [16]."
 * The PATCH of the subscription takes the list of PatchItem as RFC 6902 describes it (add, replace and remove here) and
 * applies it to the subscription; a path that the consumer may not change is refused with 403, one that the MbsSessionSubscription
 * does not have with 400, and a body that is no list with 400; a refused list changes nothing.
 */
static void test_c27b087de5bb_2a2ad6b9a864_the_patch_of_the_subscription_takes_a_list_of_patch_items(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    char *path;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = subscribe_ok(mbs_sess);
    CHECK(subsc != NULL);
    if (!subsc) return;
    path = ogs_msprintf(SUBSCS_PATH "/%s", subsc->id);

    PATCH_JSON(path,
            "[{\"op\":\"add\",\"path\":\"/expiryTime\",\"value\":\"2099-01-01T00:00:00Z\"},"
            "{\"op\":\"add\",\"path\":\"/notifyCorrelationId\",\"value\":\"c-1\"},"
            "{\"op\":\"replace\",\"path\":\"/notifyUri\",\"value\":\"http://127.0.91.54:9400/n\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK_STR("2099-01-01T00:00:00Z", subsc->expiry_time);
    CHECK_STR("c-1", subsc->notify_correlation_id);
    CHECK_STR("http://127.0.91.54:9400/n", subsc->notify_uri);

    PATCH_JSON(path, "[{\"op\":\"remove\",\"path\":\"/expiryTime\"},{\"op\":\"remove\",\"path\":\"/notifyCorrelationId\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(subsc->expiry_time == NULL && subsc->notify_correlation_id == NULL);

    PATCH_JSON(path, "[{\"op\":\"replace\",\"path\":\"/notifyUri\",\"value\":\"http://127.0.91.55:9500/n\"},"
            "{\"op\":\"replace\",\"path\":\"/mbsSessionId\",\"value\":{}}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK_STR("http://127.0.91.54:9400/n", subsc->notify_uri);
    PATCH_JSON(path, "[{\"op\":\"replace\",\"path\":\"/noSuchMember\",\"value\":1}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    PATCH_JSON(path, "{\"op\":\"replace\",\"path\":\"/notifyUri\",\"value\":\"http://127.0.91.55:9500/n\"}");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("http://127.0.91.54:9400/n", subsc->notify_uri);
    ogs_free(path);
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.3.5.3.2: "This method shall support the URI query parameters specified in table 6.2.3.5.3.2-1."
 * - TS 29.532 V19.3.0 Table 6.2.3.5.3.2-1: "n/a | | | | |"
 * The DELETE of a subscription has no query parameter: one that comes with it is refused with 400 INVALID_QUERY_PARAM and
 * the subscription stays; without any the DELETE succeeds.
 */
static void test_dbe3205c8330_the_delete_of_a_subscription_has_no_query_parameter(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    char *path, *id;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = subscribe_ok(mbs_sess);
    CHECK(subsc != NULL);
    if (!subsc) return;
    id = ogs_strdup(subsc->id);
    path = ogs_msprintf(SUBSCS_PATH "/%s", id);

    drive("DELETE", path, NULL, NULL, "no-such-parameter", "1");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("INVALID_QUERY_PARAM", json_cause());
    CHECK(smf_mbs_subsc_find_by_id(id) != NULL);
    drive("DELETE", path, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(smf_mbs_subsc_find_by_id(id) == NULL);
    ogs_free(path);
    ogs_free(id);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.3.3.2-3: “ProblemDetails | O | 0..1 | 404 Not Found | When used to represent an unsuccessful MBS session delete, the "cause" attribute of the "ProblemDetails" may be used to include one of the following application error codes: - UNKNOWN_MBS_SESSION, if the indicated MBS session is not found in the MB-SMF.”
 * The DELETE of an MBS session that the MB-SMF does not hold is a 404 with a ProblemDetails (content type problem+json) whose
 * status is 404 and whose cause is UNKNOWN_MBS_SESSION; no session is touched.
 */
static void test_dc6f8bbc4e3c_c0b9dd3ea6d8_the_delete_of_an_unknown_mbs_session_is_a_404_with_unknown_mbs_session(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    int sessions = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    cJSON *json;

    CHECK(mbs_sess != NULL);
    drive("DELETE", SESSIONS_PATH "/no-such-reference", NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_MBS_SESSION", json_cause());
    CHECK(answer.content_type && !strncmp(answer.content_type, "application/problem+json", 24));
    json = answer_json();
    CHECK(json && jget(json, "status") && jget(json, "status")->valueint == 404);
    if (json) cJSON_Delete(json);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == sessions);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.3.3.1-3: “ProblemDetails | O | 0..1 | 404 Not Found | When used to represent an unsuccessful MBS session update, the "cause" attribute of the "ProblemDetails" may be used to include one of the following application error codes: - UNKNOWN_MBS_SESSION, if the indicated MBS session is not found in the MB-SMF. - UNKNOWN_MBS_SERVICE_AREA, if the indicated MBS Area Session ID is not found for a location dependent MBS session.”
 * The PATCH of an MBS session that the MB-SMF does not hold is a 404 with a ProblemDetails (content type problem+json) whose
 * status is 404 and whose cause is UNKNOWN_MBS_SESSION, whatever the patch list is; the other session is not changed.
 */
static void test_de0315bdec6d_a6faa62d75f4_the_patch_of_an_unknown_mbs_session_is_a_404_with_unknown_mbs_session(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    cJSON *json;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    PATCH_JSON(SESSIONS_PATH "/no-such-reference", PATCH_ADD_AREA);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_MBS_SESSION", json_cause());
    CHECK(answer.content_type && !strncmp(answer.content_type, "application/problem+json", 24));
    json = answer_json();
    CHECK(json && jget(json, "status") && jget(json, "status")->valueint == 404);
    if (json) cJSON_Delete(json);
    CHECK(session_tai_count(mbs_sess) == 0);
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.3.3.1: "This resource represents an individual MBS session created in the MB-SMF."
 * The individual MBS session resource is the session that the Create made: the Location of the 201 names it, a PATCH or a
 * DELETE on that path reaches that session and no other, a path with another reference is not found, and the resource has
 * no other method.
 */
static void test_eb9e8991ff2b_the_individual_resource_is_the_session_that_the_create_made(void)
{
    smf_mbs_sess_t *first = create_answered("\"tmgiAllocReq\":true");
    smf_mbs_sess_t *second;
    char *first_path, *second_path;

    CHECK(first != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (!first) return;
    first_path = ogs_strdup(path_of_location(answer.location));
    CHECK_STR(first->mbs_session_ref, strrchr(first_path, '/') ? strrchr(first_path, '/') + 1 : "");
    second = create_answered("\"tmgiAllocReq\":true");
    CHECK(second != NULL && second != first);
    if (!second) { release_quietly(first); ogs_free(first_path); return; }
    second_path = ogs_strdup(path_of_location(answer.location));
    CHECK(strcmp(first_path, second_path) != 0);

    PATCH_JSON(first_path, PATCH_ADD_AREA);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(session_tai_count(first) == 1 && session_tai_count(second) == 0);
    drive("POST", first_path, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED);
    CHECK(answer.allow && strstr(answer.allow, "DELETE") && strstr(answer.allow, "PATCH"));
    PATCH_JSON(SESSIONS_PATH "/no-such-reference", PATCH_ADD_AREA);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    release_quietly(first);
    release_quietly(second);
    ogs_free(first_path);
    ogs_free(second_path);
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.3.5.2: "This resource shall support the resource URI variables defined in table 6.2.3.5.2-1."
 * - TS 29.532 V19.3.0 Table 6.2.3.5.2-1: "subscriptionId | string | Subscription identifier assigned by the MB-SMF during the creation of the subscription"
 * The resource URI variables are the apiRoot and the subscriptionId that the MB-SMF assigned at the creation: two subscriptions
 * get two ids, each id finds its own subscription, and an id that the MB-SMF did not assign finds none (404).
 */
static void test_f411e0f67be8_the_individual_subscription_is_found_by_the_subscription_id_that_the_mb_smf_assigned(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *a, *b;
    char *path_a, *path_b;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    a = subscribe_ok(mbs_sess);
    b = subscribe_ok(mbs_sess);
    CHECK(a != NULL && b != NULL && a != b);
    if (!a || !b) return;
    CHECK(strcmp(a->id, b->id) != 0);
    path_a = ogs_msprintf(SUBSCS_PATH "/%s", a->id);
    path_b = ogs_msprintf(SUBSCS_PATH "/%s", b->id);

    PATCH_JSON(path_a, "[{\"op\":\"add\",\"path\":\"/notifyCorrelationId\",\"value\":\"only-a\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK_STR("only-a", a->notify_correlation_id);
    CHECK(b->notify_correlation_id == NULL);
    PATCH_JSON(SUBSCS_PATH "/not-an-id-of-the-mb-smf", "[{\"op\":\"add\",\"path\":\"/notifyCorrelationId\",\"value\":\"x\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    ogs_free(path_a);
    ogs_free(path_b);
}

/* ---- Nmbsmf_MBSSession: the notification of the events, the Create data types and the application errors (TS 29.532 clause 6.2.6) ---- */

/* A subscription of \p mbs_sess to the events \p events (JSON members of the event list), with the extra members \p extra */
static smf_mbs_subsc_t *subscribe_events(smf_mbs_sess_t *mbs_sess, const char *events, const char *extra)
{
    char *body = ogs_msprintf("{\"subscription\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
            "\"eventList\":[%s],\"notifyUri\":\"" NOTIFY_URI "\"%s}}", mbs_sess->tmgi->mbs_service_id, events, extra ? extra : "");

    drive("POST", SUBSCS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    return answer.status == OGS_SBI_HTTP_STATUS_CREATED && location_id() ? smf_mbs_subsc_find_by_id(location_id()) : NULL;
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.5.1-1: "Status Notification | {notifUri} | POST | StatusNotify"
 * The StatusNotify notification is sent by the MB-SMF with a POST to the notification URI of the subscription, to the
 * consumer that subscribed to the event: a session that has an event that the subscription lists is reported, one that has
 * none is not, a subscription to another event type is not told, and a deleted subscription is not told.
 */
static void test_0bfa43d35729_the_event_notification_reports_the_observed_event_to_the_subscribed_consumer(void)
{
    smf_mbs_sess_t *subscribed = new_session(), *other = new_session();
    smf_mbs_subsc_t *subsc, *expiry_only;
    char *path;

    CHECK(subscribed != NULL && other != NULL);
    if (!subscribed || !other) return;
    subsc = subscribe_events(subscribed, "{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}", NULL);
    CHECK(subsc != NULL);
    if (!subsc) return;

    sent_clear();
    smf_mbs_sess_report_broadcast_delivery_status(subscribed, OpenAPI_broadcast_delivery_status_STARTED);
    CHECK(num_notified == 1);
    if (num_notified == 1) {
        CHECK_STR("POST", notified[0].method);
        CHECK_STR(NOTIFY_URI, notified[0].uri);
    }

    /* a session that nobody subscribed to, and an event that the subscriber did not ask for, are not reported */
    sent_clear();
    smf_mbs_sess_report_broadcast_delivery_status(other, OpenAPI_broadcast_delivery_status_STARTED);
    CHECK(num_notified == 0);
    expiry_only = subscribe_events(other, "{\"eventType\":\"MBS_REL_TMGI_EXPIRY\"}", NULL);
    CHECK(expiry_only != NULL);
    smf_mbs_sess_report_broadcast_delivery_status(other, OpenAPI_broadcast_delivery_status_STARTED);
    CHECK(num_notified == 0);
    smf_mbs_sess_report_tmgi_expiry(other);
    CHECK(num_notified == 1);

    /* the consumer that unsubscribed is not told */
    path = ogs_msprintf(SUBSCS_PATH "/%s", subsc->id);
    drive("DELETE", path, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_free(path);
    sent_clear();
    smf_mbs_sess_report_broadcast_delivery_status(subscribed, OpenAPI_broadcast_delivery_status_TERMINATED);
    CHECK(num_notified == 0);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.11-1: "eventList | MbsSessionEventReportList | M | 1 | Reported MBS session events |"
 * The StatusNotifyReqData has the eventList, a MbsSessionEventReportList (TS29571_CommonData.yaml: eventReportList of one or
 * more reports, each with its eventType; notifyCorrelationId): the report names the event that happened, with its status and
 * its time, and the list carries the correlation ID of the subscription.
 */
static void test_49b5c3978c9e_d52e98d19cba_the_status_notify_carries_the_event_list_with_the_reported_event(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    cJSON *json, *list, *reports, *report;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = subscribe_events(mbs_sess, "{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}", ",\"notifyCorrelationId\":\"corr-49b\"");
    CHECK(subsc != NULL);
    if (!subsc) return;
    sent_clear();
    smf_mbs_sess_report_broadcast_delivery_status(mbs_sess, OpenAPI_broadcast_delivery_status_STARTED);
    CHECK(num_notified == 1);
    if (num_notified != 1) return;

    json = notified[0].content ? cJSON_Parse(notified[0].content) : NULL;
    list = jget(json, "eventList");
    reports = jget(list, "eventReportList");
    report = reports ? cJSON_GetArrayItem(reports, 0) : NULL;
    CHECK(list != NULL);
    CHECK(reports && cJSON_IsArray(reports) && cJSON_GetArraySize(reports) >= 1);
    CHECK_STR("BROADCAST_DELIVERY_STATUS", jstr(report, "eventType"));
    CHECK_STR("STARTED", jstr(report, "broadcastDelStatus"));
    CHECK(jstr(report, "timeStamp") && smf_is_date_time(jstr(report, "timeStamp")));
    CHECK_STR("corr-49b", jstr(list, "notifyCorrelationId"));
    if (json) cJSON_Delete(json);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.5.2.3.1-1: "StatusNotifyReqData | M | 1 | Data within the StatusNotify Request"
 * The body of the POST to the notification URI is the StatusNotifyReqData and nothing else (TS29532_Nmbsmf_MBSSession.yaml:
 * the eventList is its only property, and required); it is JSON.
 */
static void test_ce3a26c70ad3_d52e98d19cba_d6c8acddd633_the_post_to_the_notification_uri_carries_the_status_notify_req_data(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    cJSON *json, *member;
    int members = 0;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = subscribe_events(mbs_sess, "{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}", NULL);
    CHECK(subsc != NULL);
    if (!subsc) return;
    sent_clear();
    smf_mbs_sess_report_broadcast_delivery_status(mbs_sess, OpenAPI_broadcast_delivery_status_TERMINATED);
    CHECK(num_notified == 1);
    if (num_notified != 1) return;

    CHECK_STR("POST", notified[0].method);
    json = notified[0].content ? cJSON_Parse(notified[0].content) : NULL;
    CHECK(json && cJSON_IsObject(json));
    CHECK(jget(json, "eventList") != NULL);
    cJSON_ArrayForEach(member, json)
        members++;
    CHECK(members == 1);
    if (json) cJSON_Delete(json);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.8-1: "subscription | MbsSessionSubscription | M | 1 | MBS Session Status subscription created |"
 * The StatusSubscribeRspData of the 201 has the subscription that was created: the MBS session it is about and the events
 * that were subscribed (TS29532_Nmbsmf_MBSSession.yaml: subscription is required).
 */
static void test_49672d8e738c_the_status_subscribe_rsp_data_carries_the_subscription_created(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    smf_mbs_subsc_t *subsc;
    cJSON *json, *sub, *list, *tmgi;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = subscribe_events(mbs_sess,
            "{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"},{\"eventType\":\"INGRESS_TUNNEL_ADD_CHANGE\"}", NULL);
    CHECK(subsc != NULL);
    json = answer_json();
    sub = jget(json, "subscription");
    CHECK(sub != NULL);
    if (sub) {
        list = jget(sub, "eventList");
        tmgi = jget(jget(sub, "mbsSessionId"), "tmgi");
        CHECK(list && cJSON_GetArraySize(list) == 2);
        CHECK(tmgi && jstr(tmgi, "mbsServiceId") && strcasecmp(jstr(tmgi, "mbsServiceId"), mbs_sess->tmgi->mbs_service_id) == 0);
    }
    if (json) cJSON_Delete(json);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.2-1: "mbsSession | ExtMbsSession | M | 1 | MBS session to be created |"
 * The CreateReqData has the mbsSession and it is mandatory: a body of the Create without it creates nothing and is answered
 * 400, a body with it is taken in and the N4mb session is asked of the MB-UPF.
 */
static void test_ad13c4cec2d8_the_create_req_data_needs_the_mbs_session(void)
{
    int before = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    smf_mbs_sess_t *mbs_sess;

    pfcp_peers_associate();
    sent_clear();
    drive("POST", SESSIONS_PATH, NULL, "{\"supportedFeatures\":\"0\"}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before);
    CHECK(num_sent == 0);

    mbs_sess = create_waiting("\"tmgiAllocReq\":true");
    CHECK(mbs_sess != NULL);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before + 1);
    CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.3-1: "mbsSession | ExtMbsSession | M | 1 | Representation of the created MBS session |"
 * The CreateRspData of the 201 has the mbsSession, the representation of the session that was created: it names the session
 * by the TMGI that was allocated for it, and gives its service type.
 */
static void test_29f25dded3c8_the_create_rsp_data_carries_the_representation_of_the_created_session(void)
{
    smf_mbs_sess_t *mbs_sess = create_answered("\"tmgiAllocReq\":true");
    cJSON *json, *session, *tmgi;

    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (!mbs_sess) return;
    json = answer_json();
    session = jget(json, "mbsSession");
    CHECK(session != NULL);
    tmgi = jget(jget(session, "mbsSessionId"), "tmgi");
    CHECK(tmgi != NULL);
    if (tmgi)
        CHECK(jstr(tmgi, "mbsServiceId") && strcasecmp(jstr(tmgi, "mbsServiceId"), mbs_sess->tmgi->mbs_service_id) == 0);
    CHECK_STR("MULTICAST", jstr(session, "serviceType"));
    if (json) cJSON_Delete(json);
    release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.6.4.1: "MbsSession | 1 | MbsSession common data type"
 * - TS 29.532 V19.3.0 clause 6.2.6.4.1: "MbsSessionExtension | 1 | Extensions to the MbsSession common data type"
 * - TS 29.532 V19.3.0 Table 6.2.6.2.4-1: "areaSessionPolicyId | AreaSessionPolicyId | C | 0..1 | This IE shall be present for a location-dependent MBS session if the AF/NEF/MBSF has obtained the Area Session Policy ID from the PCF (see clause 7.1.1.3 of 3GPP TS 23.247 [14]). When present, it shall contain the Area Session Policy ID assigned by the PCF to the location-dependent MBS session. |"
 * The ExtMbsSession has the members of the MbsSession and those of the MbsSessionExtension in one object: a JSON object with
 * a member of each is read into one ExtMbsSession that has both, and written back with both.
 */
static void test_c5975ab60e51_c86ccf99bd2b_the_ext_mbs_session_holds_the_mbs_session_and_its_extension(void)
{
    cJSON *json = cJSON_Parse("{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"00AB12\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
            "\"serviceType\":\"BROADCAST\",\"locationDependent\":true,\"ingressTunAddrReq\":true,"
            "\"contactPcfInd\":true,\"areaSessionPolicyId\":7}"), *back;
    OpenAPI_ext_mbs_session_t *session = json ? OpenAPI_ext_mbs_session_parseFromJSON(json) : NULL;

    if (json) cJSON_Delete(json);
    CHECK(session != NULL);
    if (!session) return;
    /* the members of the MbsSession */
    CHECK(session->mbs_session_id && session->mbs_session_id->tmgi);
    CHECK(session->service_type == OpenAPI_mbs_service_type_BROADCAST);
    CHECK(session->is_location_dependent && session->location_dependent);
    CHECK(session->is_ingress_tun_addr_req && session->ingress_tun_addr_req);
    /* the members of the MbsSessionExtension */
    CHECK(session->is_contact_pcf_ind && session->contact_pcf_ind);
    CHECK(session->is_area_session_policy_id && session->area_session_policy_id == 7);

    back = OpenAPI_ext_mbs_session_convertToJSON(session);
    CHECK(back != NULL);
    if (back) {
        CHECK(jget(back, "mbsSessionId") && jget(back, "serviceType") && jget(back, "locationDependent"));
        CHECK(jget(back, "contactPcfInd") && jget(back, "areaSessionPolicyId"));
        CHECK(cJSON_IsTrue(jget(back, "contactPcfInd")) && jget(back, "areaSessionPolicyId")->valueint == 7);
        cJSON_Delete(back);
    }
    OpenAPI_ext_mbs_session_free(session);
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.6.4.1: "MbsSession | 1 | MbsSession common data type"
 * The Create reads the members of the MbsSession of its ExtMbsSession: the service type, the data network name, the S-NSSAI,
 * the request for an ingress tunnel address and the MBS service area of the request are what the session has.
 */
static void test_59f35e4d1755_the_create_takes_the_members_of_the_mbs_session_of_the_ext_mbs_session(void)
{
    smf_mbs_sess_t *mbs_sess = create_waiting("\"tmgiAllocReq\":true,\"dnn\":\"internet\",\"snssai\":{\"sst\":1,\"sd\":\"000001\"},"
            "\"ingressTunAddrReq\":true,\"mbsServiceArea\":{\"taiList\":[{" PLMN_MEMBER ",\"tac\":\"1\"}]}");

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK_STR("MULTICAST", mbs_sess->service_type);
    CHECK_STR("internet", mbs_sess->dnn);
    CHECK(mbs_sess->ingress_tun_addr_req);
    CHECK(session_tai_count(mbs_sess) == 1);
    CHECK(mbs_sess->tmgi_alloc_req);
    release_quietly(mbs_sess);
    cleanup_tmgis();
}

static char *context_update_body(const char *service_id, const char *extra)
{
    return ogs_msprintf("{\"nfcInstanceId\":\"" CONSUMER_INSTANCE_ID "\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\"," PLMN_MEMBER "}}%s}",
            service_id, extra ? extra : "");
}

/* ---- the data types of the answers and the application errors (TS 29.532 clauses 6.2.6 and 6.2.7) ---- */

/* A stream that no request came on, for the functions that answer on a stream they are given */
static ogs_sbi_stream_t *new_fake_stream(void)
{
    fake_stream_t *stream = &fake_streams[num_streams];

    ogs_assert(num_streams < MAX_STREAMS);
    memset(stream, 0, sizeof(*stream));
    stream->common.id = ++num_streams;
    stream->common.server = fake_server;
    stream->open = true;
    answer_clear();
    return (ogs_sbi_stream_t *)stream;
}

#define AREA_OF_TAC(tac) "\"mbsServiceArea\":{\"taiList\":[{" PLMN_MEMBER ",\"tac\":\"" tac "\"}]}"

/* the member mbsSessionId of a Create request that names a TMGI */
static char *tmgi_member(const char *mbs_service_id)
{
    return ogs_msprintf("\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\"," PLMN_MEMBER "}}", mbs_service_id);
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.3.3.3.1: "This method updates an individual MBS session resource in the MB-SMF."
 * The PATCH on the individual MBS session resource updates that resource and no other: the service area of the session that
 * the URI names is added and replaced by the patch items, its removal is refused for a broadcast session, and the other
 * session is left as it was.
 */
static void test_2c64b3c2a516_the_patch_updates_the_individual_mbs_session_resource_it_names(void)
{
    smf_mbs_sess_t *mbs_sess = new_session(), *other = new_session();
    char *path, *other_path;
    const char *tac;

    CHECK(mbs_sess != NULL && other != NULL);
    if (!mbs_sess || !other) return;
    path = ogs_msprintf(SESSIONS_PATH "/%s", mbs_sess->mbs_session_ref);
    other_path = ogs_msprintf(SESSIONS_PATH "/%s", other->mbs_session_ref);

    PATCH_JSON(path, PATCH_ADD_AREA);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(session_tai_count(mbs_sess) == 1 && session_tai_count(other) == 0);

    PATCH_JSON(path, "[{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":{\"taiList\":["
            "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"2\"}]}}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(session_tai_count(mbs_sess) == 1);
    tac = session_tai_count(mbs_sess) ? ((ogs_tai_t *)ogs_list_first(mbs_sess->mbs_service_area->tai_list))->tac : NULL;
    CHECK_STR("2", tac);

    /* a broadcast session keeps an MBS service area, and the MB-SMF here has none to give it */
    PATCH_JSON(path, "[{\"op\":\"remove\",\"path\":\"/mbsServiceArea\"}]");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK(session_tai_count(mbs_sess) == 1 && session_tai_count(other) == 0);

    PATCH_JSON(other_path, PATCH_ADD_AREA);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(session_tai_count(other) == 1 && session_tai_count(mbs_sess) == 1);
    tac = session_tai_count(mbs_sess) ? ((ogs_tai_t *)ogs_list_first(mbs_sess->mbs_service_area->tai_list))->tac : NULL;
    CHECK_STR("2", tac);
    ogs_free(path);
    ogs_free(other_path);
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.3.2.3.1: "This method creates an individual MBS session resource in the MB-SMF."
 * - TS 29.532 V19.3.0 Table 6.2.3.2.3.1-3: "CreateRspData | M | 1 | 201 Created | Successful creation of an MBS session"
 * - TS 29.532 V19.3.0 Table 6.2.3.2.3.1-5: "Location | string | M | 1 | Contains the URI of the newly created resource, according to the structure: {apiRoot}/nmbsmf-mbssession/<apiVersion>/mbs-sessions/{mbsSessionRef}"
 * The POST on the collection creates one individual MBS session resource: it is answered 201, the session is there once, and
 * the Location header is the URI of the new resource as the table gives it (apiRoot, then nmbsmf-mbssession, the API version,
 * mbs-sessions and the reference of the session). That URI finds the resource: a PATCH on it is the update of the session
 * that was created, where the same URI before the Create finds none.
 */
static void test_7843c3ec94c6_the_post_creates_the_individual_resource_and_the_location_is_its_uri(void)
{
    int before = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    smf_mbs_sess_t *mbs_sess;
    char *expected_tail, *uri;
    const char *at;

    PATCH_JSON(SESSIONS_PATH "/not-yet-created", PATCH_ADD_AREA);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    mbs_sess = create_answered("\"tmgiAllocReq\":true");
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.count == 1);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before + 1);
    CHECK(answer.location != NULL);
    expected_tail = ogs_msprintf("/nmbsmf-mbssession/v1/mbs-sessions/%s", mbs_sess->mbs_session_ref);
    at = answer.location ? strstr(answer.location, expected_tail) : NULL;
    CHECK(at != NULL);
    /* the apiRoot is what comes before; the URI ends with the reference of the session */
    CHECK(at != NULL && at > answer.location && strcmp(at, expected_tail) == 0);
    CHECK(answer.location != NULL && strncmp(answer.location, "http", 4) == 0);

    uri = ogs_strdup(path_of_location(answer.location));
    PATCH_JSON(uri, PATCH_ADD_AREA);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(session_tai_count(mbs_sess) == 1);
    ogs_free(uri);
    ogs_free(expected_tail);
    release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.6.4.2: "ProblemDetails | 1 | Details of the encountered problem, as defined in 3GPP TS 29.571 [18]."
 * - TS 29.532 V19.3.0 clause 6.2.6.4.2: "ProblemDetailsExtension | 1 | Extensions to the ProblemDetails common data type"
 * - TS 29.532 V19.3.0 Table 6.2.6.2.23-1: "accMbsServiceInfo | AcceptableMbsServInfo | O | 0..1 | MBS Service Information that can be accepted by the PCF |"
 * The ExtProblemDetails is the ProblemDetails and the ProblemDetailsExtension combined in one object: an answer that carries the
 * acceptable MBS service information of the PCF has the members of the ProblemDetails (status, title, detail and cause) and the
 * member accMbsServiceInfo next to them, in a body of the content type of a problem; without that information, the object has
 * the ProblemDetails alone and no accMbsServiceInfo (it is optional).
 */
static void test_3ecb42fcd695_the_problem_details_extension_adds_the_acceptable_service_information(void)
{
    smf_mbs_pcf_answer_t reject;
    cJSON *acceptable = cJSON_Parse("{\"accMbsServInfo\":{\"1\":{\"mbsMedCompNum\":1,\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 232.1.1.1 5000\"]}}}");
    cJSON *json, *member;

    memset(&reject, 0, sizeof(reject));
    reject.outcome = SMF_MBS_PCF_OUTCOME_REJECT;
    reject.status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
    reject.cause = "MBS_SERVICE_INFO_NOT_AUTHORIZED";
    reject.title = "Forbidden";
    CHECK(acceptable != NULL);

    smf_mbs_pcf_send_error(new_fake_stream(), &reject, "the service information is not authorized", acceptable);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK_STR(OGS_SBI_CONTENT_PROBLEM_TYPE, answer.content_type);
    json = answer_json();
    CHECK(json != NULL);
    /* the members of the ProblemDetails ... */
    member = jget(json, "status");
    CHECK(member && cJSON_IsNumber(member) && member->valueint == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK_STR("Forbidden", jstr(json, "title"));
    CHECK_STR("the service information is not authorized", jstr(json, "detail"));
    CHECK_STR("MBS_SERVICE_INFO_NOT_AUTHORIZED", jstr(json, "cause"));
    /* ... and the member of the extension, whole */
    member = jget(json, "accMbsServiceInfo");
    CHECK(member != NULL && acceptable != NULL && cJSON_Compare(member, acceptable, 1));
    if (json) cJSON_Delete(json);

    smf_mbs_pcf_send_error(new_fake_stream(), &reject, "the service information is not authorized", NULL);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    json = answer_json();
    CHECK(json != NULL);
    CHECK_STR("MBS_SERVICE_INFO_NOT_AUTHORIZED", jstr(json, "cause"));
    CHECK(jget(json, "accMbsServiceInfo") == NULL);
    if (json) cJSON_Delete(json);
    if (acceptable) cJSON_Delete(acceptable);
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.6.4.2: "ProblemDetails | 1 | Details of the encountered problem, as defined in 3GPP TS 29.571 [18]."
 * The errors that the handlers answer are ProblemDetails as TS 29.571 defines it (TS29571_CommonData.yaml, schema
 * ProblemDetails): the body is a JSON object whose members are those of the schema, the status is an integer equal to the HTTP
 * status, the title, detail and cause are strings, and the content type is that of a problem. Three refusals of three kinds
 * (a 404 of the update, a 403 of the create, a 405 of the method) are checked.
 */
static void test_7ee05703080d_the_errors_are_problem_details_of_ts_29_571(void)
{
    static const char *schema_members[] = { "type", "title", "status", "detail", "instance", "cause", "invalidParams",
        "supportedFeatures", "accessTokenError", "accessTokenRequest", "nrfId", "supportedApiVersions",
        "noProfileMatchInfo", NULL };
    smf_mbs_sess_t *first = create_answered("\"tmgiAllocReq\":true");
    char *tmgi_id, *members;
    int round;

    CHECK(first != NULL);
    if (!first) return;
    tmgi_id = ogs_strdup(first->tmgi->mbs_service_id);
    for (round = 0; round < 3; round++) {
        cJSON *json, *member;
        int expected_status;

        switch (round) {
        case 0:
            PATCH_JSON(SESSIONS_PATH "/no-such-reference", PATCH_ADD_AREA);
            expected_status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
            break;
        case 1:
            members = tmgi_member(tmgi_id);
            post_create("MULTICAST", members);
            ogs_free(members);
            expected_status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
            break;
        default:
            members = ogs_msprintf(SESSIONS_PATH "/%s", first->mbs_session_ref);
            drive("POST", members, NULL, NULL, NULL, NULL);
            ogs_free(members);
            expected_status = OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED;
            break;
        }
        CHECK(answer.count == 1 && answer.status == expected_status);
        CHECK_STR(OGS_SBI_CONTENT_PROBLEM_TYPE, answer.content_type);
        json = answer_json();
        CHECK(json != NULL && cJSON_IsObject(json));
        if (!json) continue;
        for (member = json->child; member; member = member->next) {
            int known = 0, i;

            for (i = 0; schema_members[i]; i++)
                if (member->string && strcmp(member->string, schema_members[i]) == 0) known = 1;
            CHECK(known);
        }
        member = jget(json, "status");
        CHECK(member && cJSON_IsNumber(member) && member->valueint == expected_status);
        member = jget(json, "title");
        CHECK(member && cJSON_IsString(member) && member->valuestring[0]);
        member = jget(json, "detail");
        CHECK(member && cJSON_IsString(member) && member->valuestring[0]);
        if (round < 2) {
            member = jget(json, "cause");
            CHECK(member && cJSON_IsString(member) && member->valuestring[0]);
        }
        cJSON_Delete(json);
    }
    ogs_free(tmgi_id);
    release_quietly(first);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.7.3-1: "MBS_SESSION_ALREADY_CREATED | 403 Forbidden | This error indicates an unsuccessful of MBS session creation, if the MBS session to be created has already been created in the MB-SMF. For a location dependent MBS session, this error shall be used if the MBS session associated to the indicated MBS session identifier and MBS service area has already been created in the MB-SMF. For non location dependent MBS session, this error shall be used if the MBS session indicated by the MBS session identifier has been created in the MB-SMF."
 * A Create request whose mbsSessionId names a session that the MB-SMF holds, and that is not a part of a location dependent
 * MBS session, is refused 403 with MBS_SESSION_ALREADY_CREATED: no second session is made, and no N4mb request goes out.
 */
static void test_8be39d57a0c3_a_create_of_a_session_that_is_already_created_is_403_with_mbs_session_already_created(void)
{
    smf_mbs_sess_t *first = create_answered("\"tmgiAllocReq\":true");
    int before = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    char *members, *same_tmgi;

    CHECK(first != NULL);
    if (!first) return;
    members = tmgi_member(first->tmgi->mbs_service_id);
    post_create("MULTICAST", members);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK_STR("MBS_SESSION_ALREADY_CREATED", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before);
    CHECK(num_sent == 0);
    ogs_free(members);
    /* a location dependent part of the same TMGI is no way round it: the session of that TMGI is not location dependent */
    same_tmgi = tmgi_member(first->tmgi->mbs_service_id);
    members = ogs_msprintf("%s,\"locationDependent\":true," AREA_OF_TAC("1"), same_tmgi);
    ogs_free(same_tmgi);
    post_create("MULTICAST", members);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK_STR("MBS_SESSION_ALREADY_CREATED", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before);
    ogs_free(members);
    release_quietly(first);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.7.3-1: "MBS_SESSION_ALREADY_CREATED | 403 Forbidden | This error indicates an unsuccessful of MBS session creation, if the MBS session to be created has already been created in the MB-SMF. For a location dependent MBS session, this error shall be used if the MBS session associated to the indicated MBS session identifier and MBS service area has already been created in the MB-SMF. For non location dependent MBS session, this error shall be used if the MBS session indicated by the MBS session identifier has been created in the MB-SMF."
 * For a location dependent MBS session the session identifier and the service area together make the session: a second Create
 * with the same TMGI and the same area is refused 403 with MBS_SESSION_ALREADY_CREATED, and the same TMGI with another area
 * (a disjoint one) is the next part of the MBS session and is taken in.
 */
static void test_42d158e42cd7_2974c51d4a51_a_location_dependent_create_of_the_same_tmgi_and_area_is_403_with_mbs_session_already_created(void)
{
    smf_mbs_sess_t *first = create_answered("\"tmgiAllocReq\":true,\"locationDependent\":true," AREA_OF_TAC("1")), *second;
    int before = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    char *same_tmgi, *members;

    CHECK(first != NULL && first->location_dependent);
    if (!first) return;
    same_tmgi = tmgi_member(first->tmgi->mbs_service_id);

    members = ogs_msprintf("%s,\"locationDependent\":true," AREA_OF_TAC("1"), same_tmgi);
    post_create("MULTICAST", members);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK_STR("MBS_SESSION_ALREADY_CREATED", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before && num_sent == 0);
    ogs_free(members);

    members = ogs_msprintf("%s,\"locationDependent\":true," AREA_OF_TAC("2"), same_tmgi);
    second = create_waiting(members);
    CHECK(second != NULL && second->location_dependent);
    CHECK(second == NULL || second->tmgi == first->tmgi || strcmp(second->tmgi->mbs_service_id, first->tmgi->mbs_service_id) == 0);
    ogs_free(members);

    /* the area of the second part is taken as well */
    members = ogs_msprintf("%s,\"locationDependent\":true," AREA_OF_TAC("2"), same_tmgi);
    post_create("MULTICAST", members);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK_STR("MBS_SESSION_ALREADY_CREATED", json_cause());
    ogs_free(members);

    ogs_free(same_tmgi);
    if (second) release_quietly(second);
    release_quietly(first);
    cleanup_tmgis();
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.7.3-1: "UNKNOWN_TMGI | 404 Not Found | This error indicates an unsuccessful of MBS session creation, if the TMGI provided in the request does not exist in the MB-SMF. This application error shall not apply to a location dependent broadcast MBS session if, based on operator's policy, the MB-SMF shall accept a TMGI value allocated by another MB-SMF."
 * A Create that names a TMGI that this MB-SMF did not allocate is refused 404 with UNKNOWN_TMGI, except for a location dependent
 * broadcast MBS session when the operator's policy accepts the TMGI of another MB-SMF: that one is taken in with the TMGI as
 * it came. With the policy off, or for a broadcast session that is not location dependent, or for a multicast one, the TMGI
 * is unknown.
 */
static void test_7d79bc735684_the_tmgi_of_another_mb_smf_is_accepted_for_a_location_dependent_broadcast_session_by_policy(void)
{
    int before = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    char *foreign = tmgi_member("C0FFEE"), *members;
    smf_mbs_sess_t *mbs_sess;

    CHECK(smf_mbs_foreign_tmgi_configure("true"));
    members = ogs_msprintf("%s,\"locationDependent\":true," AREA_OF_TAC("1"), foreign);
    post_create("BROADCAST", members);
    CHECK(answer.status != OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before + 1);
    mbs_sess = ogs_list_count(&smf_self()->smf_mbs_sess_list) == before + 1 ? ogs_list_last(&smf_self()->smf_mbs_sess_list) : NULL;
    CHECK(mbs_sess != NULL && mbs_sess->tmgi != NULL);
    if (mbs_sess && mbs_sess->tmgi)
        CHECK(strcasecmp(mbs_sess->tmgi->mbs_service_id, "C0FFEE") == 0);
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();
    ogs_free(members);

    /* a broadcast session that is not location dependent: the exception does not apply */
    members = ogs_msprintf("%s," AREA_OF_TAC("1"), foreign);
    post_create("BROADCAST", members);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_TMGI", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before);
    ogs_free(members);

    /* a location dependent multicast session: nor does it */
    members = ogs_msprintf("%s,\"locationDependent\":true," AREA_OF_TAC("1"), foreign);
    post_create("MULTICAST", members);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_TMGI", json_cause());
    ogs_free(members);

    /* the operator's policy does not accept it: the TMGI is unknown again */
    CHECK(smf_mbs_foreign_tmgi_configure("false"));
    members = ogs_msprintf("%s,\"locationDependent\":true," AREA_OF_TAC("1"), foreign);
    post_create("BROADCAST", members);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_TMGI", json_cause());
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before);
    ogs_free(members);
    CHECK(smf_mbs_foreign_tmgi_configure("true"));
    ogs_free(foreign);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.24-1: "mbsSession | ExtMbsSession | M | 1 | Representation of the updated MBS session if the MB-SMF has reduced the MBS service area to be within the MB-SMF service area (see clause 5.3.2.3.1), the MB-SMF shall provide in the response the representation of the updated MBS session including the reduced MBS service area in the redMbsServArea attribute. |"
 * The UpdateRspData has the mbsSession, the representation of the updated session, when the MB-SMF has reduced the service area
 * to be within its own: the 200 body reads as an UpdateRspData whose mbsSession is an ExtMbsSession that names the session
 * by its TMGI, gives its service type (both are what the ExtMbsSession needs) and carries the reduced service area in
 * redMbsServArea, and not in extRedMbsServArea (the schema allows one of the two).
 */
static void test_59c9cd34dca2_the_update_rsp_data_carries_the_updated_session_with_the_reduced_service_area(void)
{
    smf_mbs_sess_t *mbs_sess = new_session();
    ogs_mbs_service_area_t *saved = smf_self()->mbs_service_area;
    OpenAPI_update_rsp_data_t *rsp = NULL;
    cJSON *json;
    char *path;

    CHECK(mbs_sess != NULL && mbs_sess->mbs_session_ref != NULL);
    if (!mbs_sess || !mbs_sess->mbs_session_ref) return;
    path = ogs_msprintf(SESSIONS_PATH "/%s", mbs_sess->mbs_session_ref);
    PATCH_JSON(path, PATCH_ADD_AREA);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);

    smf_self()->mbs_service_area = area_of_tacs("1", NULL);
    PATCH_JSON(path, PATCH_ADD_TAI("9"));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    json = answer_json();
    rsp = json ? OpenAPI_update_rsp_data_parseFromJSON(json) : NULL;
    CHECK(rsp != NULL && rsp->mbs_session != NULL);
    if (rsp && rsp->mbs_session) {
        OpenAPI_ext_mbs_session_t *session = rsp->mbs_session;
        OpenAPI_lnode_t *node;
        int count = 0;

        CHECK(session->mbs_session_id && session->mbs_session_id->tmgi && session->mbs_session_id->tmgi->mbs_service_id);
        if (session->mbs_session_id && session->mbs_session_id->tmgi && session->mbs_session_id->tmgi->mbs_service_id)
            CHECK(strcasecmp(session->mbs_session_id->tmgi->mbs_service_id, mbs_sess->tmgi->mbs_service_id) == 0);
        CHECK(session->service_type == OpenAPI_mbs_service_type_BROADCAST);
        CHECK(session->red_mbs_serv_area != NULL && session->ext_red_mbs_serv_area == NULL);
        if (session->red_mbs_serv_area && session->red_mbs_serv_area->tai_list) {
            OpenAPI_list_for_each(session->red_mbs_serv_area->tai_list, node) {
                OpenAPI_tai_t *tai = node->data;

                count++;
                CHECK(tai && tai->tac && strcmp(tai->tac, "1") == 0);
            }
        }
        CHECK(count == 1);
    }
    if (rsp) OpenAPI_update_rsp_data_free(rsp);
    if (json) cJSON_Delete(json);
    smf_self()->mbs_service_area = saved;
    ogs_free(path);
}

/* ---- the parts of a multipart/related body ---- */

typedef struct {
    const char *headers;        /* not terminated */
    size_t headers_len;
    const char *data;
    size_t data_len;
} mpart_t;

/* Splits a multipart body at its boundary (the boundary parameter of \p content_type); the parts that it finds are put in
 * \p parts, their number is returned */
static int multipart_split(const char *content_type, const char *body, size_t len, mpart_t *parts, int max)
{
    char delim[96];
    const char *b = content_type ? strstr(content_type, "boundary=") : NULL;
    const char *p, *end = body + len, *next;
    size_t dlen;
    int n = 0;

    if (!b) return 0;
    b += strlen("boundary=");
    if (*b == '"') b++;
    snprintf(delim, sizeof(delim), "--");
    dlen = 2;
    while (*b && *b != '"' && *b != ';' && dlen < sizeof(delim) - 1)
        delim[dlen++] = *b++;
    delim[dlen] = 0;

    p = memmem(body, len, delim, dlen);
    while (p && n < max) {
        const char *part_end, *separator;

        p += dlen;
        if (p + 2 <= end && p[0] == '-' && p[1] == '-') break;          /* the closing delimiter */
        if (p + 2 <= end && p[0] == '\r' && p[1] == '\n') p += 2;
        next = memmem(p, end - p, delim, dlen);
        if (!next) break;
        part_end = next - 2 >= p ? next - 2 : next;                      /* the CRLF before the delimiter is no part of it */
        separator = memmem(p, part_end - p, "\r\n\r\n", 4);
        if (!separator) break;
        parts[n].headers = p;
        parts[n].headers_len = separator - p;
        parts[n].data = separator + 4;
        parts[n].data_len = part_end - (separator + 4);
        n++;
        p = next;
    }
    return n;
}

static bool part_header_has(const mpart_t *part, const char *text)
{
    char *copy = ogs_strndup(part->headers, part->headers_len);
    bool has = copy && strcasestr(copy, text) != NULL;

    ogs_free(copy);
    return has;
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.9-1: "ngapData | RefToBinaryData | M | 1 | This IE shall contain the reference to the binary data part carrying the NGAP data. See clause 6.2.6.5.2 for details. |"
 * - TS 29.532 V19.3.0 Table 6.2.6.2.9-1: "ngapIeType | NgapIeType | M | 1 | This IE shall indicate the NGAP IE type of the ngapData as specified in clause 6.2.6.3.6. |"
 * - TS 29.532 V19.3.0 Table 6.5.6.3.6-1: “"MBS_DIS_SETUP_RSP" | MBS Distribution Setup Response Transfer”
 * - TS 29.532 V19.3.0 Table 6.5.6.4.2-1: "MBS Distribution Setup Response Transfer | 9.3.5.8 | DISTRIBUTION SETUP RESPONSE"
 * The ContextUpdate answer 200 is a multipart body whose first part is the ContextUpdateRspData and whose second part is the
 * NGAP data. Its n2MbsSmInfo is an N2MbsSmInfo with both its mandatory members: ngapIeType, MBS_DIS_SETUP_RSP (the MBS
 * Distribution Setup Response Transfer), and ngapData, a RefToBinaryData whose contentId is the Content-Id of the second part;
 * that part is of the content type vnd.3gpp.ngap and holds the transfer that the type says it is, as the MB-SMF builds it for
 * the session.
 */
static void test_852ae49f8f1c_9b18fe24aad6_620d6892f17e_4b56fc23639c_1adae972d618_ac33c50d558f_6bbb16f18691_f17506bd1d98_f35d3650be86_cd7f2d4fa261_f4afaf2a9a16_4b7f1d7aa6c7_the_n2_mbs_sm_info_names_its_ie_type_and_refers_to_the_part_that_holds_the_ngap_data(void)
{
    smf_mbs_sess_t *mbs_sess = create_answered("\"tmgiAllocReq\":true");
    mpart_t parts[4];
    ogs_pkbuf_t *expected;
    cJSON *json, *info, *data;
    char *body, *json_text, *wanted;
    int n;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.dest_ip_addr.len = OGS_IPV4_LEN;
    mbs_sess->ll_ssm.dest_ip_addr.addr = inet_addr("232.1.1.1");
    mbs_sess->ll_ssm.src_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.src_ip_addr.len = OGS_IPV4_LEN;
    mbs_sess->ll_ssm.src_ip_addr.addr = inet_addr("10.20.30.1");
    mbs_sess->c_teid = 0x1234;
    body = context_update_body(mbs_sess->tmgi->mbs_service_id, NULL);
    drive("POST", CONTEXT_UPDATE_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(answer.content_type && strncasecmp(answer.content_type, "multipart/related", 17) == 0);
    /* the "type" parameter of the multipart content type is the media type of the root body part */
    CHECK(answer.content_type && strstr(answer.content_type, "type=\"application/json\"") != NULL);

    n = answer.body ? multipart_split(answer.content_type, answer.body, answer.body_len, parts, 4) : 0;
    CHECK(n == 2);
    if (n == 2) {
        /* the JSON body part is the first body part, the root; the binary body part follows it */
        CHECK(part_header_has(&parts[0], "application/json") && !part_header_has(&parts[0], "vnd.3gpp.ngap"));
        json_text = ogs_strndup(parts[0].data, parts[0].data_len);
        json = json_text ? cJSON_Parse(json_text) : NULL;
        ogs_free(json_text);
        info = jget(json, "n2MbsSmInfo");
        CHECK(info != NULL);
        /* both members that the data type needs, the type of the NGAP IE and the reference to its data */
        CHECK(jget(info, "ngapIeType") != NULL && jget(info, "ngapData") != NULL);
        CHECK_STR("MBS_DIS_SETUP_RSP", jstr(info, "ngapIeType"));
        data = jget(info, "ngapData");
        CHECK(data != NULL && jstr(data, "contentId") != NULL);
        if (data && jstr(data, "contentId")) {
            wanted = ogs_msprintf("Content-Id: %s", jstr(data, "contentId"));
            CHECK(part_header_has(&parts[1], wanted));
            ogs_free(wanted);
        }
        CHECK(part_header_has(&parts[1], "application/vnd.3gpp.ngap"));
        /* the type says MBS Distribution Setup Response Transfer: the data is that transfer of this session */
        expected = ngap_build_distribution_setup_response_transfer(mbs_sess, false);
        CHECK(expected != NULL && expected->len > 0);
        CHECK(expected != NULL && parts[1].data_len == expected->len && memcmp(parts[1].data, expected->data, expected->len) == 0);
        if (expected) ogs_pkbuf_free(expected);
        if (json) cJSON_Delete(json);
    }
    release_quietly(mbs_sess);
}

/* ---- the N4mb requests of the MB-SMF to the MB-UPF (TS 29.244 clauses 5.34.2 and 7.5) ---- */

/* The PFCP message that the MB-SMF sent as number \p i since sent_clear(), parsed. It is kept until the next call. */
static ogs_pfcp_message_t *parse_sent(int i)
{
    static ogs_pfcp_message_t *message;
    static ogs_pkbuf_t *pkbuf;
    ogs_pfcp_header_t h;

    if (message) { ogs_pfcp_message_free(message); message = NULL; }
    if (pkbuf) { ogs_pkbuf_free(pkbuf); pkbuf = NULL; }
    if (i >= num_sent || i >= MAX_SENT || !sent[i].body) return NULL;

    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.seid_presence = 1;
    h.type = sent[i].type;
    h.length = htobe16(sent[i].body_len + OGS_PFCP_HEADER_LEN - 4);
    h.seid = htobe64(sent[i].seid);
    pkbuf = ogs_pkbuf_alloc(NULL, OGS_PFCP_HEADER_LEN + sent[i].body_len);
    ogs_assert(pkbuf);
    ogs_pkbuf_put_data(pkbuf, &h, OGS_PFCP_HEADER_LEN);
    ogs_pkbuf_put_data(pkbuf, sent[i].body, sent[i].body_len);
    message = ogs_pfcp_parse_msg(pkbuf);
    return message;
}

/* The N4mb Session Establishment Request that the builder makes for \p mbs_sess, parsed (kept until the next call) */
static ogs_pfcp_message_t *build_and_parse_establishment(smf_mbs_sess_t *mbs_sess)
{
    static ogs_pfcp_message_t *message;
    static ogs_pkbuf_t *pkbuf;
    ogs_pfcp_xact_t xact;
    ogs_pfcp_header_t h;

    if (message) { ogs_pfcp_message_free(message); message = NULL; }
    if (pkbuf) { ogs_pkbuf_free(pkbuf); pkbuf = NULL; }
    memset(&xact, 0, sizeof(xact));
    pkbuf = smf_n4mb_build_session_establishment_request(mbs_sess, &xact);
    if (!pkbuf) return NULL;
    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.seid_presence = 1;
    h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
    h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
    message = ogs_pfcp_parse_msg(pkbuf);
    return message;
}

#define EST(msg) ((msg)->pfcp_session_establishment_request)
#define MODR(msg) ((msg)->pfcp_session_modification_request)
#define N4MB_CTL(msg) (EST(msg).mbs_session_n4mb_control_information)
#define SSM_MEMBER(dest, src) "\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"" src "\"},\"destIpAddr\":{\"ipv4Addr\":\"" dest "\"}}"
#define FLOW_COMP(n, qos) "\"" #n "\":{\"mbsMedCompNum\":" #n ",\"mbsQoSReq\":{" qos "}}"
#define MBS_FLOWS(comps) "\"mbsServInfo\":{\"mbsMediaComps\":{" comps "}}"

/* the flags octet of the MBSN4mbReq-Flags IE of an Establishment Request (TS 29.244 clause 8.2.208) */
static int n4mb_flags_of(const ogs_pfcp_message_t *msg)
{
    const ogs_tlv_octet_t *flags = &N4MB_CTL(msg).mbsn4mbreq_flags;

    return flags->presence && flags->len >= 1 ? *(const uint8_t *)flags->data : -1;
}
#define N4MB_PLLSSM 0x01
#define N4MB_JMBSSM 0x02
#define N4MB_RESTI  0x04
#define PFCPSMREQ_QAURR 0x04   /* TS 29.244 clause 8.2.31: bit 3 */

/* the MB-UPFs that the sessions use set MBSCH, so that the charging URR is provisioned when it is configured */
static void mb_upfs_support_charging(bool on)
{
    ogs_pfcp_node_t *node;

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node)
        node->up_function_features.mbsch = on ? 1 : 0;
}

/*
 * - TS 29.244 V19.6.0 clause 5.34.2.2: "- the Area Session ID, for a location dependent MBS service;"
 * - TS 29.244 V19.6.0 clause 5.34.2.2: “The MBS Session Identifier, Area Session ID (for a location dependent MBS service) and the MBSN4mbReq-Flags are included in the group IE "MBS Session N4mb Control Information" at the PFCP message level.”
 * The Area Session ID goes in the MBS Session N4mb Control Information of the Establishment Request of a part of a location
 * dependent MBS session, as the 2 octets of the Area Session ID that the MB-SMF gave the part; the Establishment Request of a
 * session that is not location dependent has none.
 */
static void test_4959d77ed35a_the_establishment_request_of_a_location_dependent_part_has_its_area_session_id(void)
{
    smf_mbs_sess_t *part = create_waiting("\"tmgiAllocReq\":true,\"locationDependent\":true," AREA_OF_TAC("1")), *plain;
    ogs_pfcp_message_t *msg;
    const ogs_tlv_octet_t *id;

    CHECK(part != NULL && part->location_dependent && part->area_session_id != 0);
    if (!part) return;
    CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    msg = parse_sent(0);
    CHECK(msg != NULL);
    if (msg) {
        id = &N4MB_CTL(msg).area_session_id;
        CHECK(N4MB_CTL(msg).presence && id->presence && id->len == 2);
        CHECK(id->presence && id->len == 2 &&
                (((const uint8_t *)id->data)[0] << 8 | ((const uint8_t *)id->data)[1]) == part->area_session_id);
    }
    release_quietly(part);
    cleanup_tmgis();

    plain = create_waiting("\"tmgiAllocReq\":true");
    CHECK(plain != NULL && !plain->location_dependent);
    msg = plain ? parse_sent(0) : NULL;
    CHECK(msg != NULL);
    if (msg)
        CHECK(N4MB_CTL(msg).presence && !N4MB_CTL(msg).area_session_id.presence);
    if (plain) release_quietly(plain);
    cleanup_tmgis();
}

/*
 * - TS 29.244 V19.6.0 clause 5.34.2.1: "This clause specifies N4mb specific requirements to support 5G Multicast and Broadcast Service. For a location dependent MBS service (see clause 6.2.3 of TS 23.247 [72]), the MB-SMF shall establish one PFCP session per MBS session and MBS Session Area, following the requirements specified in clause 5.34.2.2."
 * Each area of a location dependent MBS session is a PFCP session of its own: two Creates of the same TMGI for two areas send
 * two Establishment Requests, with their own CP F-SEID (SEID) and their own Area Session ID, and the same MBS Session Identifier.
 */
static void test_9edafe9b08dd_2974c51d4a51_each_area_of_a_location_dependent_session_has_its_own_pfcp_session(void)
{
    smf_mbs_sess_t *first = create_waiting("\"tmgiAllocReq\":true,\"locationDependent\":true," AREA_OF_TAC("1")), *second;
    ogs_pfcp_message_t *msg;
    char *same_tmgi, *members;
    uint64_t first_seid = 0, second_seid = 0;
    uint16_t first_area = 0, second_area = 0;
    uint8_t first_tmgi[7] = { 0 }, second_tmgi[7] = { 0 };

    CHECK(first != NULL);
    if (!first) return;
    msg = parse_sent(0);
    CHECK(msg != NULL);
    if (msg) {
        const ogs_pfcp_f_seid_t *seid = EST(msg).cp_f_seid.data;

        first_seid = be64toh(seid->seid);
        first_area = (((const uint8_t *)N4MB_CTL(msg).area_session_id.data)[0] << 8) |
                ((const uint8_t *)N4MB_CTL(msg).area_session_id.data)[1];
        memcpy(first_tmgi, N4MB_CTL(msg).mbs_session_identifier.data, 7);
    }
    same_tmgi = tmgi_member(first->tmgi->mbs_service_id);
    members = ogs_msprintf("%s,\"locationDependent\":true," AREA_OF_TAC("2"), same_tmgi);
    second = create_waiting(members);
    ogs_free(same_tmgi);
    ogs_free(members);
    CHECK(second != NULL && second != first);
    if (second) {
        msg = parse_sent(0);
        CHECK(msg != NULL && num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
        if (msg) {
            const ogs_pfcp_f_seid_t *seid = EST(msg).cp_f_seid.data;

            second_seid = be64toh(seid->seid);
            second_area = (((const uint8_t *)N4MB_CTL(msg).area_session_id.data)[0] << 8) |
                    ((const uint8_t *)N4MB_CTL(msg).area_session_id.data)[1];
            memcpy(second_tmgi, N4MB_CTL(msg).mbs_session_identifier.data, 7);
        }
        /* one MBS session, two areas: two PFCP sessions (a SEID each), two Area Session IDs, one TMGI */
        CHECK(first_seid != 0 && second_seid != 0 && first_seid != second_seid);
        CHECK(first_area != 0 && second_area != 0 && first_area != second_area);
        CHECK(memcmp(first_tmgi, second_tmgi, 7) == 0);
        release_quietly(second);
    }
    release_quietly(first);
    cleanup_tmgis();
}

/*
 * - TS 29.244 V19.6.0 clause 5.34.2.2: "- the MBS Session Identifier identifying the MBS session (i.e. TMGI or SSM address);"
 * - TS 29.244 V19.6.0 clause 8.2.206: "The TMGI field shall be encoded as octets 3 to octet 8 in the figure 10.5.154 of TS 24.008 [5]."
 * The MBS Session Identifier IE of the Establishment Request identifies the session by its TMGI (the TMGI flag, the MBS
 * Service ID of 3 octets and the PLMN of 3 octets as TS 24.008 codes them); a NID sets its flag and adds its 6 octets, and
 * the SSM address that the AF gave sets the SSM flag with its two addresses.
 */
static void test_bc3350e29b5a_the_establishment_request_identifies_the_session_by_its_tmgi_and_nid_and_ssm(void)
{
    smf_mbs_sess_t *mbs_sess = create_waiting("\"tmgiAllocReq\":true");
    ogs_pfcp_message_t *msg;
    ogs_pfcp_mbs_session_identifier_t id;
    uint32_t service_id;
    static const uint8_t plmn_001_01[3] = { 0x00, 0xF1, 0x10 };
    static const uint8_t nid[6] = { 0x01, 0x23, 0x45, 0x67, 0x89, 0xA0 };

    /* the session of a TMGI that the MB-SMF allocated: the TMGI, and the NID of the (SNPN) MB-SMF, with the SSM flag clear */
    CHECK(mbs_sess != NULL && mbs_sess->mbs_session_id.is_tmgi && mbs_sess->mbs_session_id.nid != NULL);
    if (!mbs_sess) return;
    msg = parse_sent(0);
    CHECK(msg != NULL);
    if (msg) {
        memset(&id, 0, sizeof(id));
        CHECK(N4MB_CTL(msg).mbs_session_identifier.presence);
        CHECK(ogs_pfcp_parse_mbs_session_identifier(&id, &N4MB_CTL(msg).mbs_session_identifier) > 0);
        CHECK(id.tmgif && !id.ssmif && id.nidif);
        service_id = (id.tmgi.mbs_service_id[0] << 16) | (id.tmgi.mbs_service_id[1] << 8) | id.tmgi.mbs_service_id[2];
        CHECK(service_id == (uint32_t)strtoul(mbs_sess->tmgi->mbs_service_id, NULL, 16));
        CHECK(memcmp(id.tmgi.plmn_id, plmn_001_01, 3) == 0);
        CHECK(memcmp(id.nid, nid, 6) == 0);
    }

    /* without a NID the identifier has no NID field and the NID flag is clear */
    ogs_free(mbs_sess->mbs_session_id.nid);
    mbs_sess->mbs_session_id.nid = NULL;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        memset(&id, 0, sizeof(id));
        CHECK(ogs_pfcp_parse_mbs_session_identifier(&id, &N4MB_CTL(msg).mbs_session_identifier) > 0);
        CHECK(id.tmgif && !id.nidif);
        CHECK(N4MB_CTL(msg).mbs_session_identifier.len == 7);
    }
    release_quietly(mbs_sess);
    cleanup_tmgis();

    /* the session that the AF gave an SSM address: it is identified by that SSM (the group and the source) */
    mbs_sess = create_waiting("\"tmgiAllocReq\":true," SSM_MEMBER("232.1.2.3", "10.0.0.9"));
    CHECK(mbs_sess != NULL);
    msg = mbs_sess ? parse_sent(0) : NULL;
    CHECK(msg != NULL);
    if (msg) {
        memset(&id, 0, sizeof(id));
        CHECK(ogs_pfcp_parse_mbs_session_identifier(&id, &N4MB_CTL(msg).mbs_session_identifier) > 0);
        CHECK(id.ssmif && id.tmgif == (mbs_sess->mbs_session_id.is_tmgi ? 1 : 0));
        CHECK(id.ssm.ip_multicast_distribution_address.address_type == 0 &&
                id.ssm.ip_multicast_distribution_address.ipv4_addr == inet_addr("232.1.2.3"));
        CHECK(id.ssm.ip_source_address.address_type == 0 && id.ssm.ip_source_address.ipv4_addr == inet_addr("10.0.0.9"));
    }
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.244 V19.6.0 clause 5.34.2.2: "- for each MBS QoS flow:"
 * - TS 29.244 V19.6.0 clause 5.34.2.2: “- a Create QER IE to provision a QER (associated with the PDR including the above PDI or Traffic EndPoint ID) instructing the MB-UPF to insert the QFI of the MBS QoS flow in user plane packets and possibly requesting the MB-UPF to apply specific QoS treatments; the IQFISN (Insert DL MBS QFI Sequence Number) flag in the Create QER IE shall be set to "1" to request the MB-UPF to insert the DL MBS QFI Sequence Number in the PDU session container in user plane packets;”
 * Each MBS QoS flow of the session has a Create PDR, a Create QER and a Create FAR in the Establishment Request: the QER holds
 * the QFI of its flow and the IQFISN flag (bit 1 of the QER Indications), and the PDR names it.
 */
static void test_669391b6f2cf_each_flow_has_a_create_qer_with_its_qfi_and_the_iqfisn_flag(void)
{
    smf_mbs_sess_t *mbs_sess = create_waiting("\"tmgiAllocReq\":true," MBS_FLOWS(FLOW_COMP(1, "\"5qi\":9") "," FLOW_COMP(2, "\"5qi\":5") "," FLOW_COMP(3, "\"5qi\":6")));
    ogs_pfcp_message_t *msg;
    smf_mbs_qos_flow_t *flow;
    int i = 0;

    CHECK(mbs_sess != NULL && ogs_list_count(&mbs_sess->mbs_qos_flow_list) == 3);
    if (!mbs_sess) return;
    msg = parse_sent(0);
    CHECK(msg != NULL);
    if (msg) {
        ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow) {
            const ogs_pfcp_tlv_create_qer_t *qer = &EST(msg).create_qer[i];

            CHECK(EST(msg).create_pdr[i].presence && EST(msg).create_far[i].presence && qer->presence);
            CHECK(qer->qos_flow_identifier.presence && qer->qos_flow_identifier.u8 == flow->qfi);
            CHECK(qer->qer_indications.presence && qer->qer_indications.len == 1 &&
                    (*(const uint8_t *)qer->qer_indications.data & 0x01));
            CHECK(EST(msg).create_pdr[i].qer_id[0].presence && qer->qer_id.presence &&
                    EST(msg).create_pdr[i].qer_id[0].u32 == qer->qer_id.u32);
            i++;
        }
        CHECK(i == 3 && !EST(msg).create_qer[3].presence);
    }
    release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.244 V19.6.0 clause 5.34.2.2: "- an IP Multicast Addressing Info IE to request the MB-UPF to retrieve the MBS session data from the IP Multicast Address, when using multicast transport over N6mb."
 * When the AF gave an SSM address (multicast transport over N6mb) every downlink PDR of the Establishment Request has an IP
 * Multicast Addressing Info IE with the multicast address and the source address; without an SSM address it has none.
 */
static void test_bc3ff41be15e_c3b7888f535c_2806b0f0bb2f_265f657e562b_59c40244b8ca_the_downlink_pdr_has_the_ip_multicast_addressing_info_of_the_ssm_address(void)
{
    smf_mbs_sess_t *mbs_sess = create_waiting("\"tmgiAllocReq\":true," SSM_MEMBER("232.1.2.3", "10.0.0.9") ","
            MBS_FLOWS(FLOW_COMP(1, "\"5qi\":9") "," FLOW_COMP(2, "\"5qi\":5")));
    ogs_pfcp_message_t *msg;
    int i;
    static const uint8_t group[5] = { 0x02, 232, 1, 2, 3 }, source[5] = { 0x02, 10, 0, 0, 9 };

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    msg = parse_sent(0);
    CHECK(msg != NULL);
    if (msg) {
        for (i = 0; i < 2; i++) {
            const ogs_pfcp_tlv_ip_multicast_addressing_info_within_pfcp_session_establishment_request_t *info =
                &EST(msg).create_pdr[i].pdi.ip_multicast_addressing_info[0];

            CHECK(EST(msg).create_pdr[i].presence && info->presence);
            CHECK(info->ip_multicast_address.presence && info->ip_multicast_address.len == 5 &&
                    memcmp(info->ip_multicast_address.data, group, 5) == 0);
            CHECK(info->source_ip_address[0].presence && info->source_ip_address[0].len == 5 &&
                    memcmp(info->source_ip_address[0].data, source, 5) == 0);
        }
    }
    release_quietly(mbs_sess);
    cleanup_tmgis();

    mbs_sess = create_waiting("\"tmgiAllocReq\":true");
    CHECK(mbs_sess != NULL);
    msg = mbs_sess ? parse_sent(0) : NULL;
    CHECK(msg != NULL);
    if (msg)
        CHECK(EST(msg).create_pdr[0].presence && !EST(msg).create_pdr[0].pdi.ip_multicast_addressing_info[0].presence);
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.244 V19.6.0 Table 7.5.2.1-4: “MBSN4mbReq-Flags | C | This IE shall be included if at least one of the flags is set to "1". - PLLSSM (Provide Lower Layer SSM): the MB-SMF shall set this flag to "1" to request the MB-UPF to allocate a LL SSM (i.e. multicast destination address and related source IP address) and a GTP-U Common Tunnel EndPoint Identifier (C-TEID), if multicast transport is used over N3mb and/or N19mb. See clause 5.34.2.2. - JMBSSM (Join MBS Session SSM): the MB-SMF shall set this flag to "1" to request the MB-UPF to join the multicast tree towards the Source Specific Multicast (SSM) address information provided by AF/AS for the MBS Session, if multicast transport is used over N6mb. - MBS RESTI (MBS Restoration Indication): this bit shall be set to "1" if the MB-SMF re-establishes an existing PFCP session. (NOTE) | - | - | - | - | X | MBSN4mbReq-Flags”
 * - TS 29.244 V19.6.0 clause 5.34.2.1A: "- JMBSSM (Join MBS Session SSM) flag in the MBS Session N4mb Control Information IE in the PFCP Session Establishment Request. If set, the MB-UPF shall join the multicast tree towards the Source Specific Multicast (SSM) address information (provided by AF/AS or MBSTF for the MBS Session) indicated in the IP Multicast Addressing Info IE in the downlink PDR."
 * JMBSSM (bit 2 of the MBSN4mbReq-Flags) is set when the AF gave an SSM address and no ingress tunnel is asked for (the data
 * comes by multicast over N6mb), and is not set when there is no SSM address, or when an ingress tunnel is asked for (the
 * data comes in a unicast tunnel). MBS RESTI (bit 3) is set when the MB-SMF establishes the PFCP session again to restore an
 * existing MBS session, and not otherwise.
 */
static void test_66355bc704c6_101daf8dc266_the_jmbssm_flag_is_set_for_an_ssm_address_without_a_tunnel_and_resti_for_a_restoration(void)
{
    smf_mbs_sess_t *mbs_sess = create_waiting("\"tmgiAllocReq\":true," SSM_MEMBER("232.1.2.3", "10.0.0.9"));
    ogs_pfcp_message_t *msg;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    msg = parse_sent(0);
    CHECK(msg != NULL && n4mb_flags_of(msg) >= 0);
    if (msg) {
        CHECK(n4mb_flags_of(msg) & N4MB_JMBSSM);
        CHECK(!(n4mb_flags_of(msg) & N4MB_RESTI));
    }
    /* the same session established again to restore it */
    mbs_sess->restoring = true;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL && n4mb_flags_of(msg) >= 0);
    if (msg) {
        CHECK(n4mb_flags_of(msg) & N4MB_RESTI);
        CHECK(n4mb_flags_of(msg) & N4MB_JMBSSM);
    }
    mbs_sess->restoring = false;
    release_quietly(mbs_sess);
    cleanup_tmgis();

    /* an ingress tunnel is asked for: the data does not come by multicast */
    mbs_sess = create_waiting("\"tmgiAllocReq\":true,\"ingressTunAddrReq\":true," SSM_MEMBER("232.1.2.3", "10.0.0.9"));
    CHECK(mbs_sess != NULL);
    msg = mbs_sess ? parse_sent(0) : NULL;
    CHECK(msg != NULL && n4mb_flags_of(msg) >= 0);
    if (msg)
        CHECK(!(n4mb_flags_of(msg) & N4MB_JMBSSM));
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();

    /* no SSM address */
    mbs_sess = create_waiting("\"tmgiAllocReq\":true");
    CHECK(mbs_sess != NULL);
    msg = mbs_sess ? parse_sent(0) : NULL;
    CHECK(msg != NULL && n4mb_flags_of(msg) >= 0);
    if (msg)
        CHECK(!(n4mb_flags_of(msg) & N4MB_JMBSSM));
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.244 V19.6.0 clause 5.34.2.2: "- the PLLSSM (Provide Low Layer Source Specific Multicast address) indication, if MBS data delivery using multicast transport is used over the N3mb and/or N19mb interface to request the MB-UPF to provide a LLSSM address and C-TEID (see clause 5.34.2.1A). During the restoration procedure for an MB-UPF restart however the MB-SMF shall not set the PLLSSM flag (see clause 8.2.2 in TS 23.527 [40]);"
 * The Establishment Request asks the MB-UPF for a low layer SSM address and a C-TEID with the PLLSSM flag (bit 1), and does
 * not set it when the request restores the PFCP session after an MB-UPF restart: the MB-SMF then gives the LL SSM address
 * and the C-TEID that were in use (the Multicast Transport Information IE of the control information).
 */
static void test_d96f568ca60b_the_pllssm_flag_is_set_and_is_not_set_when_the_session_is_restored(void)
{
    smf_mbs_sess_t *mbs_sess = create_waiting("\"tmgiAllocReq\":true");
    ogs_pfcp_message_t *msg;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    msg = parse_sent(0);
    CHECK(msg != NULL && n4mb_flags_of(msg) >= 0);
    if (msg) {
        CHECK(n4mb_flags_of(msg) & N4MB_PLLSSM);
        CHECK(!N4MB_CTL(msg).multicast_transport_information_for_n3mb_and_or_n19mb.presence);
    }

    mbs_sess->restoring = true;
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.dest_ip_addr.len = OGS_IPV4_LEN;
    mbs_sess->ll_ssm.dest_ip_addr.addr = inet_addr("232.9.9.9");
    mbs_sess->ll_ssm.src_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.src_ip_addr.len = OGS_IPV4_LEN;
    mbs_sess->ll_ssm.src_ip_addr.addr = inet_addr("10.20.30.1");
    mbs_sess->c_teid = 0x1234;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL && n4mb_flags_of(msg) >= 0);
    if (msg) {
        ogs_pfcp_multicast_transport_information_t info;

        CHECK(!(n4mb_flags_of(msg) & N4MB_PLLSSM));
        CHECK(N4MB_CTL(msg).multicast_transport_information_for_n3mb_and_or_n19mb.presence);
        memset(&info, 0, sizeof(info));
        CHECK(ogs_pfcp_parse_multicast_transport_information(&info,
                    &N4MB_CTL(msg).multicast_transport_information_for_n3mb_and_or_n19mb) > 0);
        CHECK(be32toh(info.c_teid) == 0x1234 && info.ip_multicast_distribution_address.ipv4_addr == inet_addr("232.9.9.9"));
    }
    mbs_sess->restoring = false;
    release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.244 V19.6.0 clause 5.34.2.2: "- a Create FAR IE to provision a FAR (associated with the PDR including the above PDI or Traffic EndPoint ID) with the Apply Action set to:"
 * - TS 29.244 V19.6.0 clause 5.34.2.2: “- "FSSM", if multicast transport is used over N3mb or N19mb, with an MBS Multicast Parameters IE; and/or”
 * The Create FAR of each flow in the Establishment Request has the FSSM flag in its Apply Action and an MBS Multicast
 * Parameters IE with the Destination Interface Access and an Outer Header Creation that asks for the low layer SSM address and
 * the C-TEID (the Outer Header Creation with the low layer SSM flag, which has no TEID, address or port).
 */
static void test_08fc5ab1fe49_a10c430ccf3d_the_create_far_forwards_to_the_low_layer_ssm_with_the_mbs_multicast_parameters(void)
{
    smf_mbs_sess_t *mbs_sess = create_waiting("\"tmgiAllocReq\":true," MBS_FLOWS(FLOW_COMP(1, "\"5qi\":9") "," FLOW_COMP(2, "\"5qi\":5")));
    ogs_pfcp_message_t *msg;
    int i;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    msg = parse_sent(0);
    CHECK(msg != NULL);
    if (msg) {
        for (i = 0; i < 2; i++) {
            const ogs_pfcp_tlv_create_far_t *far = &EST(msg).create_far[i];
            const ogs_pfcp_outer_header_creation_t *ohc = far->mbs_multicast_parameters.outer_header_creation.data;

            CHECK(far->presence && far->apply_action.presence && (far->apply_action.u16 & OGS_PFCP_APPLY_ACTION_FSSM));
            CHECK(far->mbs_multicast_parameters.presence);
            CHECK(far->mbs_multicast_parameters.destination_interface.presence &&
                    far->mbs_multicast_parameters.destination_interface.u8 == OGS_PFCP_INTERFACE_ACCESS);
            CHECK(far->mbs_multicast_parameters.outer_header_creation.presence && ohc != NULL);
            CHECK(ohc != NULL && ohc->ssm_c_teid && !ohc->gtpu4 && !ohc->gtpu6);
            CHECK(far->mbs_multicast_parameters.outer_header_creation.len == 2);
        }
    }
    release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.244 V19.6.0 clause 5.34.2.2: “- a "Local Ingress Tunnel" IE with the CHOOSE bit set to "1"to request the MB-UPF to allocate an ingress tunnel for Nmb9, or for N6mb if unicast transport is used over N6mb (the MB-UPF shall assign a single ingress tunnel address, regardless of the number of MBS QoS flows); if the Create PDR IE contains SDF Filter(s), these SDF Filter(s) shall relate to the inner IP layer within the unicast tunnel. or”
 * When the AF asked for an ingress tunnel address, the Establishment Request has one Create Traffic Endpoint with a Local
 * Ingress Tunnel whose CHOOSE bit is set (no address or port), however many flows the session has, and the downlink PDR of
 * every flow refers to that endpoint; without the request there is no endpoint.
 */
static void test_ed0e810f055a_the_ingress_tunnel_is_one_traffic_endpoint_with_the_choose_bit_for_all_flows(void)
{
    smf_mbs_sess_t *mbs_sess = create_waiting("\"tmgiAllocReq\":true,\"ingressTunAddrReq\":true,"
            MBS_FLOWS(FLOW_COMP(1, "\"5qi\":9") "," FLOW_COMP(2, "\"5qi\":5") "," FLOW_COMP(3, "\"5qi\":6")));
    ogs_pfcp_message_t *msg;
    int i;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    msg = parse_sent(0);
    CHECK(msg != NULL);
    if (msg) {
        const ogs_pfcp_tlv_create_traffic_endpoint_t *endpoint = &EST(msg).create_traffic_endpoint;
        const ogs_pfcp_local_ingress_tunnel_t *tunnel = endpoint->local_ingress_tunnel.data;

        CHECK(endpoint->presence && endpoint->traffic_endpoint_id.presence);
        CHECK(endpoint->local_ingress_tunnel.presence && tunnel != NULL && tunnel->choose);
        CHECK(endpoint->local_ingress_tunnel.len == 1);       /* the flags only: no port and no address */
        for (i = 0; i < 3; i++)
            CHECK(EST(msg).create_pdr[i].presence && EST(msg).create_pdr[i].pdi.traffic_endpoint_id.presence &&
                    *(const uint8_t *)EST(msg).create_pdr[i].pdi.traffic_endpoint_id.data ==
                    *(const uint8_t *)endpoint->traffic_endpoint_id.data);
    }
    release_quietly(mbs_sess);
    cleanup_tmgis();

    mbs_sess = create_waiting("\"tmgiAllocReq\":true");
    CHECK(mbs_sess != NULL);
    msg = mbs_sess ? parse_sent(0) : NULL;
    CHECK(msg != NULL);
    if (msg)
        CHECK(!EST(msg).create_traffic_endpoint.presence);
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.244 V19.6.0 clause 5.34.2.2: “For an MBS session using unicast transport over N3mb or N19mb, when one or more NG-RAN node(s) and/or PSA UPF(s) provides a downlink GTP-U F-TEID (i.e. IP address and tunnel endpoint identifier) to receive the MBS session data, the MB-SMF shall send a PFCP Session Modification Request to change the FAR by setting the Apply Action to "MBSU", together with one or more Add MBS Unicast Parameters to instruct the MB-UPF to forward and replicate MBS Session data towards the one or more GTP-U DL tunnels terminating at the NG-RAN(s) and/or PSA UPF(s).”
 * - TS 29.244 V19.6.0 clause 5.34.2.1A: "- MBSU (Forward and replicate MBS data using Unicast transport) flag in the Apply Action IE of the Update FAR IE in the PFCP Session Modification Request or in the Create FAR IE in the PFCP Session Establishment Request. If set, the MB-UPF shall either forward, or replicate and forward the MBS Session data towards the one or more GTP-U DL tunnels terminating at the NG-RAN nodes and/or PSA UPFs. The MB-SMF provides the MB-UPF with one or more DL GTP-U F-TEIDs (i.e. IP address and tunnel endpoint identifier)."
 * When an NG-RAN node gives a downlink GTP-U F-TEID the MB-SMF sends a Session Modification Request whose Update FAR has the
 * MBSU flag in its Apply Action (and not the DROP flag: the Apply Action has one of DROP and FORW, FSSM or MBSU) and an Add
 * MBS Unicast Parameters IE with the Destination Interface Access, the MBS Unicast Parameters ID and the Outer Header Creation
 * of GTP-U/UDP/IPv4 with the TEID and the address that the node gave.
 */
static void test_20cbf204d832_ed01a72a92bb_a_downlink_f_teid_makes_the_mbsu_apply_action_with_the_add_mbs_unicast_parameters(void)
{
    smf_mbs_sess_t *mbs_sess = create_answered("\"tmgiAllocReq\":true");
    smf_mbs_tunnel_changes_t changes;
    ogs_pfcp_message_t *msg;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    memset(&changes, 0, sizeof(changes));
    changes.count = 1;
    changes.change[0].has_add = true;
    changes.change[0].add_addr.ipv4 = 1;
    changes.change[0].add_addr.len = OGS_IPV4_LEN;
    changes.change[0].add_addr.addr = inet_addr("10.9.8.7");
    changes.change[0].add_teid = 0x5001;
    changes.change[0].add_id = 1;
    pfcp_peers_associate();
    sent_clear();
    CHECK(smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes) == 0);
    CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
    msg = parse_sent(0);
    CHECK(msg != NULL);
    if (msg) {
        const ogs_pfcp_tlv_update_far_t *far = &MODR(msg).update_far[0];
        const ogs_pfcp_tlv_add_mbs_unicast_parameters_t *add = &far->add_mbs_unicast_parameters[0];
        const ogs_pfcp_outer_header_creation_t *ohc = add->outer_header_creation.data;

        CHECK(far->presence && far->apply_action.presence);
        CHECK(far->apply_action.u16 & OGS_PFCP_APPLY_ACTION_MBSU);
        CHECK(!(far->apply_action.u16 & OGS_PFCP_APPLY_ACTION_DROP));
        CHECK(add->presence && add->destination_interface.presence && add->destination_interface.u8 == OGS_PFCP_INTERFACE_ACCESS);
        CHECK(add->mbs_unicast_parameters_id.presence && add->mbs_unicast_parameters_id.len == 2 &&
                (((const uint8_t *)add->mbs_unicast_parameters_id.data)[0] << 8 |
                 ((const uint8_t *)add->mbs_unicast_parameters_id.data)[1]) == 1);
        CHECK(add->outer_header_creation.presence && ohc != NULL && ohc->gtpu4);
        CHECK(add->outer_header_creation.len == 2 + 4 + OGS_IPV4_LEN);
        CHECK(ohc != NULL && be32toh(ohc->teid) == 0x5001 && ohc->addr == inet_addr("10.9.8.7"));
    }
    release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.244 V19.6.0 clause 5.34.2.2: “- "DROP", if only unicast transport is used over N3mb or N19mb and N3mb/N19mb DL F-TEIDs are not known yet.”
 * A session whose MB-UPF gave no low layer SSM address is delivered by unicast only, and until an NG-RAN node gives a downlink
 * F-TEID its FARs have the Apply Action DROP and nothing else (the Update FAR tells the MB-UPF); when the first F-TEID comes
 * MBSU takes the place of DROP. A session that has a low layer SSM address is not made to drop.
 */
static void test_b72589447128_the_apply_action_is_drop_until_a_downlink_f_teid_is_known(void)
{
    smf_mbs_sess_t *mbs_sess = create_answered("\"tmgiAllocReq\":true");
    smf_mbs_tunnel_changes_t changes;
    ogs_pfcp_message_t *msg;
    ogs_pfcp_far_t *far;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    pfcp_peers_associate();
    smf_mbs_sess_drop_until_dl_tunnels(mbs_sess);
    ogs_list_for_each(&mbs_sess->pfcp.far_list, far)
        CHECK(far->apply_action == OGS_PFCP_APPLY_ACTION_DROP);
    sent_clear();
    CHECK(smf_mbs_sess_send_apply_action(mbs_sess) == OGS_OK);
    msg = num_sent == 1 ? parse_sent(0) : NULL;
    CHECK(msg != NULL);
    if (msg)
        CHECK(MODR(msg).update_far[0].apply_action.presence && MODR(msg).update_far[0].apply_action.u16 == OGS_PFCP_APPLY_ACTION_DROP);

    memset(&changes, 0, sizeof(changes));
    changes.count = 1;
    changes.change[0].has_add = true;
    changes.change[0].add_addr.ipv4 = 1;
    changes.change[0].add_addr.len = OGS_IPV4_LEN;
    changes.change[0].add_addr.addr = inet_addr("10.9.8.7");
    changes.change[0].add_teid = 0x5001;
    changes.change[0].add_id = 1;
    sent_clear();
    CHECK(smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes) == 0);
    msg = num_sent == 1 ? parse_sent(0) : NULL;
    CHECK(msg != NULL);
    if (msg)
        CHECK(MODR(msg).update_far[0].apply_action.presence && MODR(msg).update_far[0].apply_action.u16 == OGS_PFCP_APPLY_ACTION_MBSU);

    /* a session that has the low layer SSM address of its MB-UPF does not drop */
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.dest_ip_addr.len = OGS_IPV4_LEN;
    mbs_sess->ll_ssm.dest_ip_addr.addr = inet_addr("232.9.9.9");
    ogs_list_for_each(&mbs_sess->pfcp.far_list, far)
        far->apply_action = OGS_PFCP_APPLY_ACTION_FSSM;
    CHECK(!smf_mbs_sess_drop_until_dl_tunnels(mbs_sess));
    ogs_list_for_each(&mbs_sess->pfcp.far_list, far)
        CHECK(far->apply_action == OGS_PFCP_APPLY_ACTION_FSSM);
    release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.244 V19.6.0 clause 5.34.2.2: “- "MBSU", if unicast transport is used over N3mb or N19mb and N3mb/N19mb DL F-TEIDs are already known, e.g. during an MBS restoration for MB-UPF failure with or without restart procedure, together with one or more Add MBS Unicast Parameters to instruct the MB-UPF to forward and replicate MBS Session data towards the one or more GTP-U DL tunnels terminating at the NG-RAN(s) and/or PSA UPF(s);”
 * When the session is restored and the downlink F-TEIDs of the NG-RAN nodes are known, the Create FAR of the Establishment
 * Request has the Apply Action MBSU and an Add MBS Unicast Parameters IE for each tunnel (Destination Interface Access, the
 * MBS Unicast Parameters ID and the Outer Header Creation with the TEID and address of the tunnel).
 */
static void test_c618e8a690f5_96f3cf5f30c8_0601075c5dd0_the_restoration_gives_the_known_downlink_tunnels_in_the_create_far(void)
{
    smf_mbs_sess_t *mbs_sess = create_answered("\"tmgiAllocReq\":true");
    smf_mbs_dl_tunnel_t *tunnel[2];
    ogs_pfcp_message_t *msg;
    ogs_pfcp_far_t *far;
    int i;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    for (i = 0; i < 2; i++) {
        tunnel[i] = ogs_calloc(1, sizeof(*tunnel[i]));
        tunnel[i]->addr.ipv4 = 1;
        tunnel[i]->addr.len = OGS_IPV4_LEN;
        tunnel[i]->addr.addr = inet_addr(i ? "10.9.8.8" : "10.9.8.7");
        tunnel[i]->teid = 0x6000 + i;
        tunnel[i]->unicast_params_id = i + 1;
        ogs_list_add(&mbs_sess->dl_tunnel_list, tunnel[i]);
    }
    ogs_list_for_each(&mbs_sess->pfcp.far_list, far)
        far->apply_action = OGS_PFCP_APPLY_ACTION_MBSU;
    mbs_sess->restoring = true;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        const ogs_pfcp_tlv_create_far_t *create = &EST(msg).create_far[0];

        CHECK(create->presence && create->apply_action.presence && (create->apply_action.u16 & OGS_PFCP_APPLY_ACTION_MBSU));
        for (i = 0; i < 2; i++) {
            const ogs_pfcp_tlv_add_mbs_unicast_parameters_t *add = &create->add_mbs_unicast_parameters[i];
            const ogs_pfcp_outer_header_creation_t *ohc = add->outer_header_creation.data;

            CHECK(add->presence && add->destination_interface.presence && add->destination_interface.u8 == OGS_PFCP_INTERFACE_ACCESS);
            CHECK(add->mbs_unicast_parameters_id.presence && add->mbs_unicast_parameters_id.len == 2 &&
                    ((const uint8_t *)add->mbs_unicast_parameters_id.data)[1] == i + 1);
            CHECK(add->outer_header_creation.presence && ohc != NULL && ohc->gtpu4);
            CHECK(ohc != NULL && be32toh(ohc->teid) == (uint32_t)(0x6000 + i));
            CHECK(ohc != NULL && ohc->addr == inet_addr(i ? "10.9.8.8" : "10.9.8.7"));
        }
        CHECK(!create->add_mbs_unicast_parameters[2].presence);
    }
    mbs_sess->restoring = false;
    for (i = 0; i < 2; i++) {
        ogs_list_remove(&mbs_sess->dl_tunnel_list, tunnel[i]);
        ogs_free(tunnel[i]);
    }
    release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.244 V19.6.0 clause 5.34.2.5: "When MBS charging is supported, the MB-SMF shall support MBS session charging. The MB-UPF shall set the MBSCH feature flag in the UP Function Features IE (see clause 8.2.25) if it supports MBS charging."
 * - TS 29.244 V19.6.0 clause 5.34.2.5: "If the MB-SMF and the MB-UPF supports MBS charging, the MB-SMF may request the MB-UPF to measure and report the volume of MBS data transmitted for the entire MBS session (or location dependent part of the MBS session, for a location dependent MBS service) , for a broadcast or a multicast MBS session, as specified in TS 32.279 [87]."
 * - TS 29.244 V19.6.0 clause 5.34.2.5: "- Only volume-based measurement shall be used for MBS data usage reporting over N4mb (i.e. no time nor event based measurement)."
 * With MBS charging configured and an MB-UPF that sets MBSCH the Establishment Request has a Create URR that measures the
 * volume of the session (volume method, no time or event method, no quota); the MB-UPF that does not set MBSCH is not asked,
 * and with charging not configured there is no URR.
 */
static void test_b4202221f659_f4b61aff5278_the_establishment_request_provisions_the_volume_urr_when_the_mb_upf_supports_mbs_charging(void)
{
    smf_mbs_sess_t *mbs_sess;
    ogs_pfcp_message_t *msg;

    CHECK(smf_mbs_charging_configure("true", "1000000", "60"));
    mb_upfs_support_charging(true);
    mbs_sess = create_waiting("\"tmgiAllocReq\":true");
    CHECK(mbs_sess != NULL);
    msg = mbs_sess ? parse_sent(0) : NULL;
    CHECK(msg != NULL);
    if (msg) {
        const ogs_pfcp_tlv_create_urr_t *urr = &EST(msg).create_urr[0];

        CHECK(urr->presence && urr->urr_id.presence && urr->measurement_method.presence);
        CHECK(urr->measurement_method.u8 == OGS_PFCP_MEASUREMENT_METHOD_VOLUME);
        CHECK(!urr->volume_quota.presence && !urr->time_quota.presence && !urr->event_quota.presence);
        CHECK(urr->volume_threshold.presence && urr->measurement_period.presence);
        CHECK(!EST(msg).create_urr[1].presence);
    }
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();

    mb_upfs_support_charging(false);
    mbs_sess = create_waiting("\"tmgiAllocReq\":true");
    CHECK(mbs_sess != NULL);
    msg = mbs_sess ? parse_sent(0) : NULL;
    CHECK(msg != NULL);
    if (msg)
        CHECK(!EST(msg).create_urr[0].presence);
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();

    mb_upfs_support_charging(true);
    CHECK(smf_mbs_charging_configure("false", NULL, NULL));
    mbs_sess = create_waiting("\"tmgiAllocReq\":true");
    CHECK(mbs_sess != NULL);
    msg = mbs_sess ? parse_sent(0) : NULL;
    CHECK(msg != NULL);
    if (msg)
        CHECK(!EST(msg).create_urr[0].presence);
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();
    mb_upfs_support_charging(false);
}

/*
 * - TS 29.244 V19.6.0 clause 5.34.2.5: "The MB-SMF may request the MB-UPF, in a PFCP Session Modification Request, to report its ongoing volume measurement for one or multiple URRs of the PFCP session, by including one or more Query URR IEs or by setting the QAURR (Query All URRs) flag, as defined in clause 5.2.2.3.1, when a chargeable event requiring to close the counts and starts new counts occurs at the MB-SMF (see Table 5.2.1.2-2 of TS 32.279 [87]), e.g. upon the occurrence of the Connection established with NG-RAN event."
 * The Session Modification Request that gives the MB-UPF the downlink tunnel of an NG-RAN node (the connection established with
 * the NG-RAN) has the QAURR flag in its PFCPSMReq-Flags when the session has the charging URR, so that the MB-UPF reports the
 * volume measured so far; a session without the charging URR does not ask.
 */
static void test_06edd0c2b44f_the_modification_for_a_new_ng_ran_connection_sets_the_qaurr_flag_for_a_charged_session(void)
{
    smf_mbs_tunnel_changes_t changes;
    smf_mbs_sess_t *mbs_sess;
    ogs_pfcp_message_t *msg;
    int round;

    memset(&changes, 0, sizeof(changes));
    changes.count = 1;
    changes.change[0].has_add = true;
    changes.change[0].add_addr.ipv4 = 1;
    changes.change[0].add_addr.len = OGS_IPV4_LEN;
    changes.change[0].add_addr.addr = inet_addr("10.9.8.7");
    changes.change[0].add_teid = 0x5001;
    changes.change[0].add_id = 1;

    for (round = 0; round < 2; round++) {
        CHECK(smf_mbs_charging_configure(round == 0 ? "true" : "false", round == 0 ? "1000000" : NULL, round == 0 ? "60" : NULL));
        mb_upfs_support_charging(true);
        mbs_sess = create_answered("\"tmgiAllocReq\":true");
        CHECK(mbs_sess != NULL);
        if (!mbs_sess) continue;
        pfcp_peers_associate();
        sent_clear();
        CHECK(smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes) == 0);
        msg = num_sent == 1 ? parse_sent(0) : NULL;
        CHECK(msg != NULL);
        if (msg) {
            if (round == 0)
                CHECK(MODR(msg).pfcpsmreq_flags.presence && (MODR(msg).pfcpsmreq_flags.u8 & PFCPSMREQ_QAURR));
            else
                CHECK(!MODR(msg).pfcpsmreq_flags.presence || !(MODR(msg).pfcpsmreq_flags.u8 & PFCPSMREQ_QAURR));
        }
        release_quietly(mbs_sess);
        cleanup_tmgis();
    }
    mb_upfs_support_charging(false);
}

/*
 * - TS 23.247 V19.3.0 clause 6.6: "For MBS services, the network shall support QoS control per MBS session."
 * The QoS flows are those of the MBS session: two sessions with their own QoS requirements get their own flows and their own
 * QERs in their own Establishment Requests, a GBR flow with its guaranteed and maximum bit rates and a non-GBR flow without
 * them, each session numbering its QFIs from 1.
 */
static void test_5cadd0c984db_the_qos_flows_and_the_qers_are_those_of_each_mbs_session(void)
{
    smf_mbs_sess_t *gbr = create_waiting("\"tmgiAllocReq\":true," MBS_FLOWS(FLOW_COMP(1, "\"5qi\":1,\"guarBitRate\":\"1 Mbps\",\"maxBitRate\":\"2 Mbps\"")));
    ogs_pfcp_message_t *msg;
    smf_mbs_qos_flow_t *flow;
    bool gbr_has_rates = false, plain_has_rates = true;
    smf_mbs_sess_t *plain;

    CHECK(gbr != NULL);
    if (!gbr) return;
    msg = parse_sent(0);
    CHECK(msg != NULL);
    if (msg) {
        CHECK(EST(msg).create_qer[0].presence && !EST(msg).create_qer[1].presence);
        gbr_has_rates = EST(msg).create_qer[0].guaranteed_bitrate.presence && EST(msg).create_qer[0].maximum_bitrate.presence;
        CHECK(EST(msg).create_qer[0].qos_flow_identifier.presence && EST(msg).create_qer[0].qos_flow_identifier.u8 == 1);
    }
    CHECK(gbr_has_rates);
    flow = ogs_list_first(&gbr->mbs_qos_flow_list);
    CHECK(flow != NULL && flow->five_qi == 1 && flow->gbr != 0);

    plain = create_waiting("\"tmgiAllocReq\":true," MBS_FLOWS(FLOW_COMP(1, "\"5qi\":9") "," FLOW_COMP(2, "\"5qi\":8")));
    CHECK(plain != NULL && plain != gbr);
    if (plain) {
        msg = parse_sent(0);
        CHECK(msg != NULL);
        if (msg) {
            CHECK(EST(msg).create_qer[0].presence && EST(msg).create_qer[1].presence && !EST(msg).create_qer[2].presence);
            plain_has_rates = EST(msg).create_qer[0].guaranteed_bitrate.presence || EST(msg).create_qer[1].guaranteed_bitrate.presence;
            CHECK(EST(msg).create_qer[0].qos_flow_identifier.u8 == 1 && EST(msg).create_qer[1].qos_flow_identifier.u8 == 2);
        }
        CHECK(!plain_has_rates);
        CHECK(ogs_list_count(&plain->mbs_qos_flow_list) == 2 && ogs_list_count(&gbr->mbs_qos_flow_list) == 1);
        release_quietly(plain);
    }
    release_quietly(gbr);
    cleanup_tmgis();
}


/* ---- NR RedCap UE information (TS 23.247 clause 6.19, 7.3.1; TS 38.413 clause 9.3.5.3) ---- */

/* The Supported UE Types of the MBS Session Setup or Modification Request Transfer of a session; -1 when the transfer has no
 * Supported UE Type List, else the number of types in it. */
static int supported_ue_types_of(smf_mbs_sess_t *mbs_sess, long *types, int max)
{
    ogs_pkbuf_t *pkbuf = ngap_build_mbs_session_setup_or_modification_request_transfer(mbs_sess);
    NGAP_MBSSessionSetupOrModRequestTransfer_t message;
    int i, count = -1;

    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return -1;
    memset(&message, 0, sizeof(message));
    CHECK(ogs_asn_decode(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &message, sizeof(message), pkbuf) == OGS_OK);
    for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
        NGAP_MBSSessionSetupOrModRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_SupportedUETypeList) {
            int n;

            count = ie->value.choice.SupportedUETypeList->list.count;
            for (n = 0; n < count && n < max; n++)
                types[n] = *ie->value.choice.SupportedUETypeList->list.array[n];
        }
    }
    ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &message);
    ogs_pkbuf_free(pkbuf);
    return count;
}

/* The Create request of a broadcast session with the nrRedCapUeInfo \p info (NULL: none); the session it made */
static smf_mbs_sess_t *broadcast_with_red_cap_info(const char *info)
{
    int before = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    char *members = ogs_msprintf("\"tmgiAllocReq\":true," AREA_OF_TAC("1") "%s%s%s", info ? ",\"nrRedCapUeInfo\":\"" : "", info ? info : "",
            info ? "\"" : "");
    smf_mbs_sess_t *mbs_sess;

    post_create("BROADCAST", members);
    ogs_free(members);
    if (ogs_list_count(&smf_self()->smf_mbs_sess_list) != before + 1)
        return NULL;
    mbs_sess = ogs_list_last(&smf_self()->smf_mbs_sess_list);
    return mbs_sess;
}

/*
 * - TS 23.247 V19.3.0 clause 7.3.1: “If the MB-SMF receives the "NR RedCap UE Information" parameter (as defined in clause 6.19) from the AF (which may be via NEF/MBSF), the MB-SMF includes the "NR RedCap UE Information" parameter in N2 SM information.”
 * - TS 23.247 V19.3.0 clause 6.19: “The "NR RedCap UE information" parameter comprises an indication for a broadcast MBS session that can take the following values: "MBS session expected to be received only by (e)RedCap UEs", "MBS session expected to be received by any kind of UEs", or "MBS session expected to be received only by UEs that are neither RedCap UEs nor eRedCap UEs".”
 * - TS 38.413 V19.4.0 clause 9.3.5.3: ">Supported UE Type | M | | ENUMERATED (Non-(e)RedCap UE, (e)RedCap UE, ...) | | - |"
 * The Create request of a broadcast session may carry the NR RedCap UE information, as one of the three values of the
 * NrRedCapUeInfo type of TS 29.571. The MB-SMF keeps it with the session and gives it in the N2 SM information of the MBS
 * Session Setup or Modification Request Transfer, as the Supported UE Type List: the UEs that are only (e)RedCap UEs give
 * the (e)RedCap UE type, the UEs that are neither give the Non-(e)RedCap UE type, any kind of UEs gives both (the reading
 * of the three values; no clause lists the mapping). A Create request without the information gives no list.
 */
static void test_dc4465d40523_the_nr_red_cap_ue_information_of_the_create_goes_into_the_n2_sm_information(void)
{
    static const struct {
        const char *value;
        int expected_enum;
        int count;
        long types[2];
    } cases[] = {
        { "NR_REDCAP_UE_ONLY", SMF_MBS_NR_RED_CAP_UE_ONLY, 1, { NGAP_SupportedUEType_redCap_eRedCap_UE, 0 } },
        { "BOTH_NR_REDCAP_UE_AND_NON_REDCAP_UE", SMF_MBS_NR_RED_CAP_BOTH, 2,
            { NGAP_SupportedUEType_non_RedCap_eRedCap_UE, NGAP_SupportedUEType_redCap_eRedCap_UE } },
        { "NON_REDCAP_UE_ONLY", SMF_MBS_NR_RED_CAP_NON_REDCAP_UE_ONLY, 1, { NGAP_SupportedUEType_non_RedCap_eRedCap_UE, 0 } },
    };
    size_t i;
    smf_mbs_sess_t *mbs_sess;
    long types[4] = { -1, -1, -1, -1 };

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int n, k;

        mbs_sess = broadcast_with_red_cap_info(cases[i].value);
        CHECK(mbs_sess != NULL);
        if (!mbs_sess)
            continue;
        CHECK(mbs_sess->nr_red_cap_ue_info == (int)cases[i].expected_enum);
        n = supported_ue_types_of(mbs_sess, types, 4);
        CHECK(n == cases[i].count);
        for (k = 0; k < n && k < 2; k++)
            CHECK(types[k] == cases[i].types[k]);
        release_quietly(mbs_sess);
        cleanup_tmgis();
    }

    mbs_sess = broadcast_with_red_cap_info(NULL);
    CHECK(mbs_sess != NULL);
    if (mbs_sess) {
        CHECK(mbs_sess->nr_red_cap_ue_info == SMF_MBS_NR_RED_CAP_NONE);
        CHECK(supported_ue_types_of(mbs_sess, types, 4) == -1);
        release_quietly(mbs_sess);
        cleanup_tmgis();
    }
}


/* ---- the discovery of an MB-SMF by MBS session (TS 29.510 clause 6.2.3.2.3.1) ---- */

/*
 * - TS 29.510 V19.8.0 Table 6.2.3.2.3.1-1: “mbs-session-id-list | array(MbsSessionId) | O | 1..N | This IE may be present if the target NF type is "MB-SMF". When present, it shall contain the list of MBS Session ID(s) for which MB-SMF(s) are to be discovered. When present, for each mbs-session-id in the list, the NRF shall determine whether an MB-SMF supporting the mbs-session-id and complying with the other query parameters (if any) exists. An MB-SMF shall be considered to support the mbs-session-id if: - the mbs-session-id contains a TMGI that is part of a TMGI range (see tmgiRangeList attribute in clause 6.1.6.2.85) registered by the MB-SMF and, if the tai query parameter is present: - if the TAI indicated in the tai query parameter can be served by the MB-SMF (see taiList and taiRangeList attributes in clause 6.1.6.2.85); or - the mbs-session-id contains a TMGI or an SSM address, that is part of the list of MBS sessions currently served by the MB-SMF (see mbsSessionList attribute in clause 6.1.6.2.85) and, if the tai query parameter is present and the MBS session is registered with an MBS Service Area (see mbsServiceArea specified in TS 29.571 [7]): - if the TAI indicated in the tai query parameter is supported by the MBS Service Area of the MBS session. If so, the NRF shall return the profile of this MB-SMF. If no MB-SMF supporting the mbs-session-id and complying with the other query parameters exists, the NRF shall return an empty response. See clause 7.1.2 of TS 23.247 [43]. | Query-MBS”
 * The discovery query of an NF service consumer names the MBS sessions to discover an MB-SMF for by the mbs-session-id-list, a JSON
 * array of MbsSessionId that is built into the query of the request to the NRF and read from it again; the NRF finds the MB-SMF
 * profile that supports one of the sessions of the list (here, one whose TMGI is in a TMGI range that the MB-SMF registered), and
 * not the one that supports none; a list that is not an array of MbsSessionId is refused.
 */
static void test_1c4b98f12197_the_mbs_session_id_list_of_the_discovery_finds_the_mb_smf_that_supports_a_session(void)
{
    static const char *const in_range =
        "[{\"tmgi\":{\"mbsServiceId\":\"000123\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}]";
    static const char *const out_of_range =
        "[{\"tmgi\":{\"mbsServiceId\":\"000223\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}]";
    ogs_sbi_nf_instance_t *mbsmf = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_info_t *nf_info;
    ogs_sbi_discovery_option_t *option;
    ogs_sbi_request_t *request;
    ogs_sbi_message_t parsed;

    CHECK(mbsmf != NULL);
    if (!mbsmf)
        return;
    ogs_sbi_nf_instance_set_id(mbsmf, (char *)"3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c1c4");
    ogs_sbi_nf_instance_set_type(mbsmf, OpenAPI_nf_type_MB_SMF);
    ogs_sbi_nf_instance_set_status(mbsmf, OpenAPI_nf_status_REGISTERED);
    nf_info = ogs_sbi_nf_info_add(&mbsmf->nf_info_list, OpenAPI_nf_type_MB_SMF);
    CHECK(nf_info != NULL);
    if (!nf_info) {
        ogs_sbi_nf_instance_remove(mbsmf);
        return;
    }
    nf_info->mb_smf.num_of_tmgi_range = 1;
    nf_info->mb_smf.tmgi_range[0].start.v = 0x000100;
    nf_info->mb_smf.tmgi_range[0].end.v = 0x0001ff;
    ogs_plmn_id_build(&nf_info->mb_smf.tmgi_range[0].plmn_id, 1, 1, 2);

    /* the list is an array of MbsSessionId, each with a TMGI or an SSM address */
    option = ogs_sbi_discovery_option_new();
    CHECK(!ogs_sbi_discovery_option_set_mbs_session_id_list(option, "not json"));
    CHECK(!ogs_sbi_discovery_option_set_mbs_session_id_list(option, "{\"tmgi\":{}}"));
    CHECK(!ogs_sbi_discovery_option_set_mbs_session_id_list(option, "[]"));
    CHECK(!ogs_sbi_discovery_option_set_mbs_session_id_list(option, "[{}]"));
    CHECK(option->mbs_session_id_list == NULL);
    CHECK(ogs_sbi_discovery_option_set_mbs_session_id_list(option, in_range));

    /* the query of the request has it, and the NRF reads it again from there */
    request = ogs_nnrf_disc_build_discover(OpenAPI_nf_type_MB_SMF, OpenAPI_nf_type_SMF, option);
    CHECK(request != NULL);
    if (request) {
        const char *value = ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_MBS_SESSION_ID_LIST);

        CHECK(value != NULL && strstr(value, "000123") != NULL);
        if (!request->h.uri)
            request->h.uri = ogs_strdup("/nnrf-disc/v1/nf-instances");
        memset(&parsed, 0, sizeof(parsed));
        CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
        CHECK(parsed.param.discovery_option != NULL);
        if (parsed.param.discovery_option) {
            CHECK_STR(option->mbs_session_id_list, parsed.param.discovery_option->mbs_session_id_list);
            /* what was read finds the MB-SMF whose TMGI range has the session */
            CHECK(ogs_sbi_discovery_option_is_matched(mbsmf, OpenAPI_nf_type_SMF, parsed.param.discovery_option));
        }
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(request);
    }
    ogs_sbi_discovery_option_free(option);

    /* a session that no TMGI range of the MB-SMF has is not the MB-SMF's */
    option = ogs_sbi_discovery_option_new();
    CHECK(ogs_sbi_discovery_option_set_mbs_session_id_list(option, out_of_range));
    CHECK(!ogs_sbi_discovery_option_is_matched(mbsmf, OpenAPI_nf_type_SMF, option));
    ogs_sbi_discovery_option_free(option);
    ogs_sbi_nf_instance_remove(mbsmf);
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

    test_969f7a090f1f_27eedb7b4bab_the_individual_subscription_is_updated_with_patch_and_deleted_with_delete();
    test_9967244a62c6_2a2ad6b9a864_the_patch_of_a_subscription_is_answered_with_the_updated_mbs_session_subscription();
    test_a10d93dc23ae_6a639a20341c_the_delete_deletes_the_individual_mbs_session_resource();
    test_a1c8e1131b27_the_status_subscribe_request_data_is_mandatory_in_the_post_on_the_subscriptions();
    test_98c156fdbe50_the_subscription_of_the_request_is_the_subscription_that_is_created();
    test_afed2fc84204_the_patch_of_the_individual_mbs_session_takes_a_list_of_patch_items();
    test_c15726092f33_59f6cacbe11d_the_location_of_the_201_is_the_uri_of_the_new_subscription();
    test_c27b087de5bb_2a2ad6b9a864_the_patch_of_the_subscription_takes_a_list_of_patch_items();
    test_dbe3205c8330_the_delete_of_a_subscription_has_no_query_parameter();
    test_dc6f8bbc4e3c_c0b9dd3ea6d8_the_delete_of_an_unknown_mbs_session_is_a_404_with_unknown_mbs_session();
    test_de0315bdec6d_a6faa62d75f4_the_patch_of_an_unknown_mbs_session_is_a_404_with_unknown_mbs_session();
    test_eb9e8991ff2b_the_individual_resource_is_the_session_that_the_create_made();
    test_f411e0f67be8_the_individual_subscription_is_found_by_the_subscription_id_that_the_mb_smf_assigned();
    test_0bfa43d35729_the_event_notification_reports_the_observed_event_to_the_subscribed_consumer();
    test_49b5c3978c9e_d52e98d19cba_the_status_notify_carries_the_event_list_with_the_reported_event();
    test_ce3a26c70ad3_d52e98d19cba_d6c8acddd633_the_post_to_the_notification_uri_carries_the_status_notify_req_data();
    test_49672d8e738c_the_status_subscribe_rsp_data_carries_the_subscription_created();
    test_ad13c4cec2d8_the_create_req_data_needs_the_mbs_session();
    test_29f25dded3c8_the_create_rsp_data_carries_the_representation_of_the_created_session();
    test_c5975ab60e51_c86ccf99bd2b_the_ext_mbs_session_holds_the_mbs_session_and_its_extension();
    test_59f35e4d1755_the_create_takes_the_members_of_the_mbs_session_of_the_ext_mbs_session();

    test_2c64b3c2a516_the_patch_updates_the_individual_mbs_session_resource_it_names();
    test_7843c3ec94c6_the_post_creates_the_individual_resource_and_the_location_is_its_uri();
    test_3ecb42fcd695_the_problem_details_extension_adds_the_acceptable_service_information();
    test_7ee05703080d_the_errors_are_problem_details_of_ts_29_571();
    test_8be39d57a0c3_a_create_of_a_session_that_is_already_created_is_403_with_mbs_session_already_created();
    test_42d158e42cd7_2974c51d4a51_a_location_dependent_create_of_the_same_tmgi_and_area_is_403_with_mbs_session_already_created();
    test_7d79bc735684_the_tmgi_of_another_mb_smf_is_accepted_for_a_location_dependent_broadcast_session_by_policy();
    test_59c9cd34dca2_the_update_rsp_data_carries_the_updated_session_with_the_reduced_service_area();
    test_852ae49f8f1c_9b18fe24aad6_620d6892f17e_4b56fc23639c_1adae972d618_ac33c50d558f_6bbb16f18691_f17506bd1d98_f35d3650be86_cd7f2d4fa261_f4afaf2a9a16_4b7f1d7aa6c7_the_n2_mbs_sm_info_names_its_ie_type_and_refers_to_the_part_that_holds_the_ngap_data();

    test_4959d77ed35a_the_establishment_request_of_a_location_dependent_part_has_its_area_session_id();
    test_9edafe9b08dd_2974c51d4a51_each_area_of_a_location_dependent_session_has_its_own_pfcp_session();
    test_bc3350e29b5a_the_establishment_request_identifies_the_session_by_its_tmgi_and_nid_and_ssm();
    test_669391b6f2cf_each_flow_has_a_create_qer_with_its_qfi_and_the_iqfisn_flag();
    test_bc3ff41be15e_c3b7888f535c_2806b0f0bb2f_265f657e562b_59c40244b8ca_the_downlink_pdr_has_the_ip_multicast_addressing_info_of_the_ssm_address();
    test_66355bc704c6_101daf8dc266_the_jmbssm_flag_is_set_for_an_ssm_address_without_a_tunnel_and_resti_for_a_restoration();
    test_d96f568ca60b_the_pllssm_flag_is_set_and_is_not_set_when_the_session_is_restored();
    test_08fc5ab1fe49_a10c430ccf3d_the_create_far_forwards_to_the_low_layer_ssm_with_the_mbs_multicast_parameters();
    test_ed0e810f055a_the_ingress_tunnel_is_one_traffic_endpoint_with_the_choose_bit_for_all_flows();
    test_20cbf204d832_ed01a72a92bb_a_downlink_f_teid_makes_the_mbsu_apply_action_with_the_add_mbs_unicast_parameters();
    test_b72589447128_the_apply_action_is_drop_until_a_downlink_f_teid_is_known();
    test_c618e8a690f5_96f3cf5f30c8_0601075c5dd0_the_restoration_gives_the_known_downlink_tunnels_in_the_create_far();
    test_b4202221f659_f4b61aff5278_the_establishment_request_provisions_the_volume_urr_when_the_mb_upf_supports_mbs_charging();
    test_06edd0c2b44f_the_modification_for_a_new_ng_ran_connection_sets_the_qaurr_flag_for_a_charged_session();
    test_5cadd0c984db_the_qos_flows_and_the_qers_are_those_of_each_mbs_session();
    test_dc4465d40523_the_nr_red_cap_ue_information_of_the_create_goes_into_the_n2_sm_information();
    test_1c4b98f12197_the_mbs_session_id_list_of_the_discovery_finds_the_mb_smf_that_supports_a_session();

    answer_clear();
    printf("smf-mbs-nmbsmf-rows2: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
