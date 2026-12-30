/*
 * Row tests of the MB-SMF (src/smf), the requests of the Nmbsmf_MBSSession and Nmbsmf_TMGI services that the audit lists as
 * sentences that introduce a list (the NF service consumer sends a POST request ... that shall contain), and what the MB-SMF
 * sends to an AMF for a broadcast MBS session.
 *
 * The requests enter where an SBI server hands them to the SMF: smf_state_operational() with an SBI server event that
 * carries a real HTTP request (method, path, query parameters, headers, body) on a fake stream. The answer is what
 * the SBI server would send: status, headers and body. What the MB-SMF sends to an MB-UPF (PFCP), to a subscriber (HTTP)
 * and to an AMF (the request that its builder makes for the discovered NF) is caught where the message leaves.
 *
 * Every test name carries the 12-hex id of the requirement row of board 84 that it proves.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-routed`.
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

static void discovered_clear(void);

static void sent_clear(void)
{
    int i;

    discovered_clear();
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
int __wrap_ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact);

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


static void cleanup_tmgis(void)
{
    smf_tmgi_deallocate_all();
}

#define SUBSCS_PATH "/nmbsmf-mbssession/v1/mbs-sessions/subscriptions"
#define NOTIFY_URI "http://127.0.91.50:9000/notify"

/* the id of the subscription that the Location of the 201 names */
static const char *location_id(void)
{
    const char *last = answer.location ? strrchr(answer.location, '/') : NULL;

    return last ? last + 1 : NULL;
}

#define SESSIONS_PATH "/nmbsmf-mbssession/v1/mbs-sessions"

static int session_tai_count(const smf_mbs_sess_t *mbs_sess)
{
    return mbs_sess->mbs_service_area && mbs_sess->mbs_service_area->tai_list ?
        ogs_list_count(mbs_sess->mbs_service_area->tai_list) : 0;
}

#define PATCH_ADD_TAI(tac) "[{\"op\":\"add\",\"path\":\"/mbsServiceArea/taiList/-\",\"value\":" \
    "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"" tac "\"}}]"

#define PLMN_MEMBER "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"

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


/* ---- the helpers of these tests ---- */

#define PATCH_JSON(path, body) drive("PATCH", (path), "application/json-patch+json", (body), NULL, NULL)
#define AREA_OF_TAC(tac) "\"mbsServiceArea\":{\"taiList\":[{" PLMN_MEMBER ",\"tac\":\"" tac "\"}]}"
#define MBS_SESSION_ID_SSM(dest, src) "\"mbsSessionId\":{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"" src "\"},\"destIpAddr\":{\"ipv4Addr\":\"" dest "\"}}}"
#define NOTIFY_URI_MEMBER "\"notifyUri\":\"" NOTIFY_URI "\""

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

/* the JSON part of a body that is JSON or multipart/related with the JSON as its first part */
static cJSON *json_of_content(const char *content)
{
    const char *brace = content ? strchr(content, '{') : NULL;
    const char *end = brace ? strstr(brace, "\r\n--") : NULL;
    char *text;
    cJSON *json;

    if (!brace) return NULL;
    text = end ? ogs_strndup(brace, end - brace) : ogs_strdup(brace);
    json = cJSON_Parse(text);
    ogs_free(text);
    return json;
}

/* the members of \p json are in \p allowed (the members of the schema of the type), and each member of \p required is there */
static bool json_fits(cJSON *json, const char *const *required, const char *const *allowed)
{
    cJSON *member;
    int i;

    if (!json || !cJSON_IsObject(json)) return false;
    for (i = 0; required[i]; i++)
        if (!jget(json, required[i])) return false;
    cJSON_ArrayForEach(member, json) {
        bool known = false;

        for (i = 0; allowed[i]; i++)
            if (member->string && !strcmp(member->string, allowed[i])) known = true;
        if (!known) return false;
    }
    return true;
}

/* ---- what the MB-SMF sends to an AMF: the request that the builder of the transaction made for the NF that is discovered ---- */

#define MAX_DISCOVERED 8
typedef struct {
    OpenAPI_service_name_e service_name;
    char *method;
    char *service;
    char *component[3];
    char *content;
} discovered_t;
static discovered_t discovered[MAX_DISCOVERED];
static int num_discovered;

static void discovered_clear(void)
{
    int i, j;

    for (i = 0; i < num_discovered && i < MAX_DISCOVERED; i++) {
        ogs_free(discovered[i].method);
        ogs_free(discovered[i].service);
        for (j = 0; j < 3; j++)
            ogs_free(discovered[i].component[j]);
        ogs_free(discovered[i].content);
    }
    memset(discovered, 0, sizeof(discovered));
    num_discovered = 0;
}

int __wrap_ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact)
{
    /* the transaction has the request that its builder made for the NF that is to be discovered: it is taken here, and the
     * transaction ends (no NF is discovered, nothing goes out) */
    if (num_discovered < MAX_DISCOVERED) {
        discovered_t *d = &discovered[num_discovered++];
        ogs_sbi_request_t *request = xact->request;
        int i;

        d->service_name = xact->service_name;
        d->method = request && request->h.method ? ogs_strdup(request->h.method) : NULL;
        d->service = request && request->h.service.name ? ogs_strdup(request->h.service.name) : NULL;
        for (i = 0; i < 3; i++)
            d->component[i] = request && request->h.resource.component[i] ? ogs_strdup(request->h.resource.component[i]) : NULL;
        d->content = request && request->http.content ? ogs_strdup(request->http.content) : NULL;
    }
    ogs_sbi_xact_remove(xact);
    return OGS_OK;
}

/* the request of the AMF of the namf-mbs-bc service whose last resource component is \p last, NULL when none was built */
static discovered_t *discovered_of_context(const char *component1, const char *component2)
{
    int i;

    for (i = 0; i < num_discovered; i++) {
        discovered_t *d = &discovered[i];

        if (d->service_name != OpenAPI_service_name_namf_mbs_bc) continue;
        if ((!component1 && d->component[1]) || (component1 && (!d->component[1] || strcmp(component1, d->component[1])))) continue;
        if ((!component2 && d->component[2]) || (component2 && (!d->component[2] || strcmp(component2, d->component[2])))) continue;
        return d;
    }
    return NULL;
}

/* ---- the Create of a broadcast or a multicast session through the API ---- */

static smf_mbs_sess_t *create_waiting_as(const char *service_type, const char *members)
{
    int before = ogs_list_count(&smf_self()->smf_mbs_sess_list);

    post_create(service_type, members);
    if (ogs_list_count(&smf_self()->smf_mbs_sess_list) != before + 1)
        return NULL;
    return ogs_list_last(&smf_self()->smf_mbs_sess_list);
}

/* ... and the answer of the MB-UPF, which makes the MB-SMF answer the Create */
static smf_mbs_sess_t *create_answered_as(const char *service_type, const char *members)
{
    smf_mbs_sess_t *mbs_sess = create_waiting_as(service_type, members);

    if (!mbs_sess || num_sent != 1)
        return NULL;
    establishment_answer(mbs_sess, sent[0].stream_id, "10.20.30.1", 0x111);
    return mbs_sess;
}

static void done_with(smf_mbs_sess_t *mbs_sess)
{
    release_quietly(mbs_sess);
    cleanup_tmgis();
    discovered_clear();
}

/* A subscription of \p mbs_sess to the events \p events (JSON members of the event list), with the extra members \p extra */
static smf_mbs_subsc_t *subscribe_events(smf_mbs_sess_t *mbs_sess, const char *events, const char *extra)
{
    char *body = ogs_msprintf("{\"subscription\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
            "\"eventList\":[%s]," NOTIFY_URI_MEMBER "%s}}", mbs_sess->tmgi->mbs_service_id, events, extra ? extra : "");

    drive("POST", SUBSCS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
    return answer.status == OGS_SBI_HTTP_STATUS_CREATED && location_id() ? smf_mbs_subsc_find_by_id(location_id()) : NULL;
}

/* ---- Nmbsmf_MBSSession: the Create ---- */

/*
 * - TS 29.532 V19.3.0 clause 5.3.2.2.1: "1. The NF Service Consumer shall send a POST request (CreateReqData structure) targeting the MBS Sessions collection resource of the MB-SMF. The content of the POST request shall contain the following information:"
 * - TS 29.532 V19.3.0 clause 5.3.2.2.1: "- MBS Session ID (source specific IP multicast address or TMGI) and/or TMGI allocation request indication;"
 * - TS 29.532 V19.3.0 clause 5.3.2.2.1: "- MBS service type (either multicast or broadcast service);"
 * A POST of the CreateReqData on the collection of the MBS sessions creates the MBS session that it describes: its service type,
 * its MBS Session ID (a TMGI that the MB-SMF allocates when the request asks for one, or the SSM address that it gives) and its
 * MBS service area are those of the request, and the MB-SMF asks the MB-UPF for the ingress resources before it answers. A request
 * with no CreateReqData creates nothing.
 */
static void test_27b61eab25b2_a_post_of_the_create_req_data_on_the_mbs_sessions_collection_creates_the_mbs_session(void)
{
    int before = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    smf_mbs_sess_t *bc, *mc;

    drive("POST", SESSIONS_PATH, NULL, NULL, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before);

    /* a broadcast session that asks for a TMGI, with the area it is for */
    bc = create_waiting_as("BROADCAST", "\"tmgiAllocReq\":true," AREA_OF_TAC("1"));
    CHECK(bc != NULL);
    if (!bc) return;
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before + 1);
    CHECK_STR("BROADCAST", bc->service_type);
    CHECK(bc->tmgi_alloc_req && bc->tmgi != NULL && bc->tmgi->mbs_service_id != NULL);
    CHECK(session_tai_count(bc) == 1);
    CHECK(answer.count == 0);
    CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    done_with(bc);

    /* a multicast session that the SSM address names, with the TMGI that it asks for */
    mc = create_waiting_as("MULTICAST", "\"tmgiAllocReq\":true," MBS_SESSION_ID_SSM("232.9.9.9", "10.9.9.9"));
    CHECK(mc != NULL);
    if (!mc) return;
    CHECK_STR("MULTICAST", mc->service_type);
    CHECK(mc->tmgi_alloc_req && mc->tmgi != NULL && mc->tmgi->mbs_service_id != NULL);
    CHECK(mc->mbs_session_id.is_ssm && mc->mbs_session_id.ssm != NULL);
    if (mc->mbs_session_id.is_ssm && mc->mbs_session_id.ssm) {
        CHECK(mc->mbs_session_id.ssm->dest_ip_addr.ipv4 && mc->mbs_session_id.ssm->dest_ip_addr.addr == inet_addr("232.9.9.9"));
        CHECK(mc->mbs_session_id.ssm->src_ip_addr.ipv4 && mc->mbs_session_id.ssm->src_ip_addr.addr == inet_addr("10.9.9.9"));
    }
    done_with(mc);
}

/*
 * - TS 23.247 V19.3.0 clause 7.1.1.2: "If requested to do so, or if a source specific multicast is provided as MBS Session ID in step 11, the MB-SMF allocates a TMGI."
 * - TS 29.532 V19.3.0 clause 5.3.2.2.1: "- MBS Session ID (source specific IP multicast address or TMGI) and/or TMGI allocation request indication;"
 * A Create of a multicast MBS session whose MBS Session ID is a source specific IP multicast address creates the session and has a TMGI allocated for it,
 * without a TMGI allocation request in the CreateReqData, and the CreateRspData has that TMGI.
 */
static void test_27b61eab25b2_a_multicast_create_with_an_ssm_as_the_mbs_session_id_has_a_tmgi_allocated(void)
{
    smf_mbs_sess_t *mc = create_waiting_as("MULTICAST", MBS_SESSION_ID_SSM("232.9.8.7", "10.9.8.7"));

    CHECK(mc != NULL);
    if (!mc) return;
    CHECK(mc->mbs_session_id.is_ssm && mc->mbs_session_id.ssm != NULL);
    CHECK(mc->tmgi != NULL && mc->tmgi->mbs_service_id != NULL && mc->tmgi_allocated);
    done_with(mc);
}

/*
 * - TS 29.532 V19.3.0 clause 5.3.2.2.1: “2a. On success, the MB-SMF shall reserve ingress resources for the MBS session and shall return a "201 Created" response. The "Location" header shall be present and shall contain the URI of the created resource. The content of the POST response (CreateRspData structure) shall contain a representation of the created MBS session, including the following parameters:”
 * - TS 29.532 V19.3.0 clause 5.3.2.2.1: "- the TMGI allocated to the MBS session and its expiration time, if the request included a TMGI allocation request;"
 * - TS 29.532 V19.3.0 clause 5.3.2.2.1: "- MB-UPF tunnel information used between MB-UPF and MBSTF over Nmb9, or between MB-UPF and AF/AS if unicast transport is used over N6mb;"
 * The MB-SMF reserves the ingress resources at the MB-UPF (the N4mb Session Establishment Request goes out, and the consumer is not
 * answered before the MB-UPF has accepted it), and then answers 201 Created: the Location is the URI of the created MBS session, and
 * the CreateRspData has its representation, with the TMGI that was allocated and its expiration time, and the ingress tunnel
 * address that the MB-UPF gave. A Create that the MB-UPF rejects is not answered with a 201.
 */
static void test_ffe2c5b37c43_the_create_reserves_the_ingress_resources_and_is_answered_201_with_the_create_rsp_data(void)
{
    smf_mbs_sess_t *mbs_sess = create_waiting_as("BROADCAST", "\"tmgiAllocReq\":true,\"ingressTunAddrReq\":true," AREA_OF_TAC("1"));
    cJSON *json, *session, *tmgi, *tunnel;
    char *expected_tail;
    static const char *const required[] = { "mbsSession", NULL };
    static const char *const allowed[] = { "mbsSession", "eventList", "supportedFeatures", NULL };

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    CHECK(answer.status == 0 && answer.count == 0);

    establishment_answer(mbs_sess, sent[0].stream_id, "10.20.30.1", 0x111);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.count == 1);
    expected_tail = ogs_msprintf("/nmbsmf-mbssession/v1/mbs-sessions/%s", mbs_sess->mbs_session_ref);
    CHECK(answer.location != NULL && strcmp(path_of_location(answer.location), expected_tail) == 0);
    ogs_free(expected_tail);

    json = answer_json();
    CHECK(json_fits(json, required, allowed));
    session = jget(json, "mbsSession");
    CHECK(session != NULL);
    tmgi = jget(session, "tmgi");
    CHECK(tmgi != NULL);
    if (tmgi)
        CHECK(jstr(tmgi, "mbsServiceId") && strcasecmp(jstr(tmgi, "mbsServiceId"), mbs_sess->tmgi->mbs_service_id) == 0);
    CHECK(jstr(session, "expirationTime") != NULL);
    if (jstr(session, "expirationTime") && mbs_sess->tmgi->expiration_time)
        CHECK_STR(mbs_sess->tmgi->expiration_time, jstr(session, "expirationTime"));
    tunnel = jget(session, "ingressTunAddr");
    CHECK(tunnel && cJSON_IsArray(tunnel) && cJSON_GetArraySize(tunnel) == 1);
    if (tunnel && cJSON_GetArraySize(tunnel) == 1) {
        cJSON *address = cJSON_GetArrayItem(tunnel, 0);

        CHECK_STR("10.20.30.1", jstr(address, "ipv4Addr"));
        CHECK(jget(address, "portNumber") && jget(address, "portNumber")->valueint == 5000);
    }
    if (json) cJSON_Delete(json);
    done_with(mbs_sess);

    /* the MB-UPF that does not accept the request: no 201 */
    mbs_sess = create_waiting_as("BROADCAST", "\"tmgiAllocReq\":true," AREA_OF_TAC("1"));
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    {
        ogs_pfcp_session_establishment_response_t rsp;
        ogs_pfcp_xact_t xact;

        memset(&rsp, 0, sizeof(rsp));
        memset(&xact, 0, sizeof(xact));
        xact.assoc_stream_id = sent[0].stream_id;
        rsp.cause.presence = 1;
        rsp.cause.u8 = OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
        smf_n4mb_handle_session_establishment_response(mbs_sess, &xact, &rsp);
    }
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(answer.location == NULL);
    cleanup_tmgis();
    discovered_clear();
}

/*
 * - TS 29.532 V19.3.0 clause 5.3.2.2.1: "The POST response may also contain:"
 * - TS 29.532 V19.3.0 clause 5.3.2.2.1: "- a list of event reports, if corresponding information is available."
 * A Create that carries a status subscription to the ingress tunnel address event is answered with the event report of it, as the
 * MbsSessionEventReportList of TS 29.571 holds it: the type of the event, and the ingress tunnel address that the MB-UPF has given;
 * the Notification Correlation ID of the subscription is in the list. A Create with no subscription is answered with no list.
 */
static void test_21e070d25492_the_post_response_of_the_create_may_contain_a_list_of_event_reports(void)
{
    smf_mbs_sess_t *mbs_sess = create_answered_as("BROADCAST", "\"tmgiAllocReq\":true,\"ingressTunAddrReq\":true," AREA_OF_TAC("1"));
    cJSON *json, *list, *report, *info, *address;
    static const char *const list_required[] = { "eventReportList", NULL };
    static const char *const list_allowed[] = { "eventReportList", "notifyCorrelationId", NULL };

    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (!mbs_sess) return;
    json = answer_json();
    CHECK(jget(json, "eventList") == NULL);
    if (json) cJSON_Delete(json);
    done_with(mbs_sess);

    mbs_sess = create_answered_as("BROADCAST", "\"tmgiAllocReq\":true,\"ingressTunAddrReq\":true," AREA_OF_TAC("1") ","
            "\"mbsSessionSubsc\":{\"eventList\":[{\"eventType\":\"INGRESS_TUNNEL_ADD_CHANGE\"}]," NOTIFY_URI_MEMBER
            ",\"notifyCorrelationId\":\"corr-21e\"}");
    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (!mbs_sess) return;
    json = answer_json();
    list = jget(json, "eventList");
    CHECK(json_fits(list, list_required, list_allowed));
    CHECK_STR("corr-21e", jstr(list, "notifyCorrelationId"));
    report = list ? cJSON_GetArrayItem(jget(list, "eventReportList"), 0) : NULL;
    CHECK(report != NULL && cJSON_GetArraySize(jget(list, "eventReportList")) == 1);
    CHECK_STR("INGRESS_TUNNEL_ADD_CHANGE", jstr(report, "eventType"));
    info = jget(report, "ingressTunAddrInfo");
    address = info ? cJSON_GetArrayItem(jget(info, "ingressTunAddr"), 0) : NULL;
    CHECK(address != NULL);
    CHECK_STR("10.20.30.1", jstr(address, "ipv4Addr"));
    CHECK(jget(address, "portNumber") && jget(address, "portNumber")->valueint == 5000);
    if (json) cJSON_Delete(json);
    done_with(mbs_sess);
}

/* ---- Nmbsmf_MBSSession: a subscription during the Create, or separately ---- */

/*
 * - TS 29.532 V19.3.0 Table 6.2.3.1-1: "NOTE 1: A subscription to an MBS session may be performed after the MBS session is created using the POST method on this resource, or alternatively during the creation of the MBS session. NOTE 2: The StatusNotify and ContextStatusNotify service operations are defined in clause 6.2.6.1."
 * A Create that carries the mbsSessionSubsc creates the subscription of the session (the notification URI, the events and the
 * Notification Correlation ID are those of the request), and the 201 names it with the mbsSessionSubscUri, the URI of the
 * individual subscription, which is the resource that a PATCH reaches; a subscription made by a POST on the subscriptions
 * collection after the Create is one more subscription of the session.
 */
static void test_8fb69f1669f8_a_subscription_may_be_made_during_the_create_or_separately(void)
{
    int before = ogs_list_count(&smf_self()->smf_mbs_subsc_list);
    smf_mbs_sess_t *mbs_sess = create_answered_as("BROADCAST", "\"tmgiAllocReq\":true," AREA_OF_TAC("1") ","
            "\"mbsSessionSubsc\":{\"eventList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}]," NOTIFY_URI_MEMBER
            ",\"notifyCorrelationId\":\"corr-8fb\"}");
    smf_mbs_subsc_t *subsc, *own = NULL, *separate;
    cJSON *json, *subscription;
    const char *uri;
    char *expected;

    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (!mbs_sess) return;

    /* during the Create: the subscription is there when the consumer is answered */
    CHECK(ogs_list_count(&smf_self()->smf_mbs_subsc_list) == before + 1);
    ogs_list_for_each(&smf_self()->smf_mbs_subsc_list, subsc)
        if (subsc->mbs_sess_id == mbs_sess->id)
            own = subsc;
    CHECK(own != NULL);
    if (own) {
        CHECK_STR(NOTIFY_URI, own->notify_uri);
        CHECK_STR("corr-8fb", own->notify_correlation_id);
        CHECK(own->events == SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS));
    }
    json = answer_json();
    subscription = jget(jget(json, "mbsSession"), "mbsSessionSubsc");
    CHECK(subscription != NULL);
    uri = jstr(subscription, "mbsSessionSubscUri");
    CHECK(uri != NULL && own != NULL);
    if (uri && own) {
        expected = ogs_msprintf("/nmbsmf-mbssession/v1/mbs-sessions/subscriptions/%s", own->id);
        CHECK_STR(expected, path_of_location(uri));
        ogs_free(expected);
        PATCH_JSON(path_of_location(uri), "[{\"op\":\"add\",\"path\":\"/notifyCorrelationId\",\"value\":\"patched-8fb\"}]");
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
        CHECK_STR("patched-8fb", own->notify_correlation_id);
    }
    if (json) cJSON_Delete(json);

    /* separately: the POST on the collection, after the Create */
    separate = subscribe_events(mbs_sess, "{\"eventType\":\"MBS_REL_TMGI_EXPIRY\"}", NULL);
    CHECK(separate != NULL && separate != own);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_subsc_list) == before + 2);
    if (separate)
        CHECK(separate->mbs_sess_id == mbs_sess->id);
    done_with(mbs_sess);
}

/* ---- Namf_MBSBroadcast: what the MB-SMF sends to the AMF ---- */

/*
 * - TS 29.518 V19.8.0 clause 5.6.2.2: "1. The NF Service Consumer shall send a POST request targeting the Broadcast MBS session contexts collection resource of the AMF. The content of the POST request shall contain the following information:"
 * - TS 29.518 V19.8.0 clause 5.6.2.2: "- MBS Session ID (i.e. TMGI, or TMGI and NID for an MBS session in an SNPN);"
 * - TS 29.518 V19.8.0 clause 5.6.2.2: "- MBS service area, for a Local broadcast MBS session;"
 * - TS 29.518 V19.8.0 clause 5.6.2.2: "- N2 MBS Session Management container (see MBS Session Setup or Modification Request Transfer IE in TS 38.413 [12]);"
 * - TS 29.518 V19.8.0 clause 5.6.2.2: "- Notification URI where to be notified about the status change of the broadcast MBS session context; and"
 * - TS 29.518 V19.8.0 clause 5.6.2.2: "- SNSSAI."
 * When the MB-UPF has accepted the N4mb session of a broadcast MBS session, the MB-SMF asks the AMF for the context: a POST of the
 * namf-mbs-bc service on the collection of the broadcast MBS session contexts (no context reference in the path) whose body is the
 * ContextCreateReqData of TS29518_Namf_MBSBroadcast.yaml (no member that the schema does not have, the required ones there) and has
 * the TMGI of the session, its service area, the N2 MBS Session Management container (the MBS Session Setup or Modification Request
 * Transfer, which the second part of the request carries), the URI that the AMF notifies the status changes at (it names the
 * entry of this AMF), and the S-NSSAI of the session.
 */
static void test_9f3b967b34bf_the_mb_smf_sends_a_post_to_the_broadcast_contexts_collection_of_the_amf(void)
{
    static const char *const required[] = { "mbsSessionId", "n2MbsSmInfo", "notifyUri", "snssai", NULL };
    static const char *const allowed[] = { "mbsSessionId", "mbsServiceAreaInfoList", "mbsServiceArea", "n2MbsSmInfo", "notifyUri",
        "maxResponseTime", "snssai", "mbsmfId", "mbsmfServiceInstId", "associatedSessionId", NULL };
    smf_mbs_sess_t *mbs_sess = create_answered_as("BROADCAST",
            "\"tmgiAllocReq\":true," AREA_OF_TAC("1") ",\"snssai\":{\"sst\":2,\"sd\":\"00000A\"}");
    discovered_t *d;
    cJSON *json, *tmgi, *tai, *n2, *snssai;
    smf_mbs_amf_t *amf;
    char *mcc, *tail;
    const char *uri;
    int creates = 0, i;

    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (!mbs_sess) return;
    for (i = 0; i < num_discovered; i++)
        if (discovered[i].service_name == OpenAPI_service_name_namf_mbs_bc)
            creates++;
    CHECK(creates == 1);
    d = discovered_of_context(NULL, NULL);
    CHECK(d != NULL);
    amf = ogs_list_first(&mbs_sess->amf_list);
    CHECK(amf != NULL);
    if (!d || !amf) { done_with(mbs_sess); return; }

    CHECK_STR("POST", d->method);
    CHECK_STR(OGS_SBI_SERVICE_NAME_NAMF_MBS_BC, d->service);
    CHECK_STR(OGS_SBI_RESOURCE_NAME_MBS_CONTEXTS, d->component[0]);
    CHECK(d->component[1] == NULL && d->component[2] == NULL);

    json = json_of_content(d->content);
    CHECK(json_fits(json, required, allowed));
    tmgi = jget(jget(json, "mbsSessionId"), "tmgi");
    CHECK(tmgi != NULL);
    mcc = ogs_plmn_id_mcc_string(&mbs_sess->tmgi->plmn_id);
    CHECK(jstr(tmgi, "mbsServiceId") && strcasecmp(jstr(tmgi, "mbsServiceId"), mbs_sess->tmgi->mbs_service_id) == 0);
    CHECK_STR(mcc, jstr(jget(tmgi, "plmnId"), "mcc"));
    ogs_free(mcc);

    CHECK(jget(json, "mbsServiceAreaInfoList") == NULL);
    tai = jget(jget(json, "mbsServiceArea"), "taiList");
    CHECK(tai && cJSON_IsArray(tai) && cJSON_GetArraySize(tai) == 1);
    if (tai && cJSON_GetArraySize(tai) == 1) {
        ogs_tai_t *own = ogs_list_first(mbs_sess->mbs_service_area->tai_list);

        CHECK(own && own->tac && jstr(cJSON_GetArrayItem(tai, 0), "tac") &&
                strcasecmp(own->tac, jstr(cJSON_GetArrayItem(tai, 0), "tac")) == 0);
    }

    n2 = jget(json, "n2MbsSmInfo");
    CHECK_STR("MBS_SES_REQ", jstr(n2, "ngapIeType"));
    CHECK_STR(OGS_SBI_CONTENT_NGAP_SM_ID, jstr(jget(n2, "ngapData"), "contentId"));
    CHECK(strstr(d->content, "Content-Id: " OGS_SBI_CONTENT_NGAP_SM_ID) != NULL);

    uri = jstr(json, "notifyUri");
    tail = ogs_msprintf("/" OGS_SBI_RESOURCE_NAME_MBS_CONTEXT_STATUS_NOTIFY "/%u", amf->id);
    CHECK(uri != NULL && strncmp(uri, "http", 4) == 0 && strlen(uri) > strlen(tail) &&
            strcmp(uri + strlen(uri) - strlen(tail), tail) == 0);
    ogs_free(tail);

    snssai = jget(json, "snssai");
    CHECK(snssai && jget(snssai, "sst") && jget(snssai, "sst")->valueint == 2);
    CHECK(jstr(snssai, "sd") && strcasecmp(jstr(snssai, "sd"), "00000A") == 0);
    if (json) cJSON_Delete(json);
    done_with(mbs_sess);
}

/*
 * - TS 29.518 V19.8.0 clause 5.6.2.3: "1. The NF Service Consumer shall send a POST request targeting the individual Broadcast MBS session context resource to be updated in the AMF. The content of the POST request may contain the following information:"
 * - TS 29.518 V19.8.0 clause 5.6.2.3: "- N2 MBS Session Management container (see MBS Session Setup or Modification Request Transfer IE in TS 38.413 [12]);"
 * - TS 29.518 V19.8.0 clause 5.6.2.3: "- updated MBS service area, for a Local broadcast MBS session;"
 * A change of the MBS service area of a broadcast MBS session whose context the AMF holds makes the MB-SMF send the update to that
 * context: a POST of the custom operation update on the individual context (the context reference that the AMF gave, then update),
 * whose body is the ContextUpdateReqData of TS29518_Namf_MBSBroadcast.yaml (members of the schema, never the two area members
 * together) and has the updated MBS service area and the N2 MBS Session Management container for the NG-RANs.
 */
static void test_e944d0c06bd2_the_mb_smf_sends_a_post_to_the_individual_context_update_operation_of_the_amf(void)
{
    static const char *const none[] = { NULL };
    static const char *const allowed[] = { "mbsServiceArea", "mbsServiceAreaInfoList", "n2MbsSmInfo", "ranIdList", "noNgapSignallingInd",
        "notifyUri", "maxResponseTime", "n2MbsInfoChangeInd", NULL };
    smf_mbs_sess_t *mbs_sess = create_answered_as("BROADCAST", "\"tmgiAllocReq\":true," AREA_OF_TAC("1"));
    smf_mbs_amf_t *amf;
    discovered_t *d;
    cJSON *json, *tai;
    char *path;

    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (!mbs_sess) return;
    amf = ogs_list_first(&mbs_sess->amf_list);
    CHECK(amf != NULL);
    if (!amf) { done_with(mbs_sess); return; }
    /* the AMF has created the context and has given its reference */
    amf->mbs_context_ref = ogs_strdup("5");
    discovered_clear();

    path = ogs_msprintf(SESSIONS_PATH "/%s", mbs_sess->mbs_session_ref);
    PATCH_JSON(path, PATCH_ADD_TAI("9"));
    ogs_free(path);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(session_tai_count(mbs_sess) == 2);

    d = discovered_of_context("5", OGS_SBI_RESOURCE_NAME_UPDATE);
    CHECK(d != NULL);
    if (!d) { done_with(mbs_sess); return; }
    CHECK_STR("POST", d->method);
    CHECK_STR(OGS_SBI_SERVICE_NAME_NAMF_MBS_BC, d->service);
    CHECK_STR(OGS_SBI_RESOURCE_NAME_MBS_CONTEXTS, d->component[0]);

    json = json_of_content(d->content);
    CHECK(json_fits(json, none, allowed));
    CHECK(jget(json, "mbsServiceAreaInfoList") == NULL);
    tai = jget(jget(json, "mbsServiceArea"), "taiList");
    CHECK(tai && cJSON_IsArray(tai) && cJSON_GetArraySize(tai) == 2);
    CHECK_STR("MBS_SES_REQ", jstr(jget(json, "n2MbsSmInfo"), "ngapIeType"));
    CHECK(strstr(d->content, "Content-Id: " OGS_SBI_CONTENT_NGAP_SM_ID) != NULL);
    if (json) cJSON_Delete(json);
    done_with(mbs_sess);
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

    test_27b61eab25b2_a_post_of_the_create_req_data_on_the_mbs_sessions_collection_creates_the_mbs_session();
    test_27b61eab25b2_a_multicast_create_with_an_ssm_as_the_mbs_session_id_has_a_tmgi_allocated();
    test_ffe2c5b37c43_the_create_reserves_the_ingress_resources_and_is_answered_201_with_the_create_rsp_data();
    test_21e070d25492_the_post_response_of_the_create_may_contain_a_list_of_event_reports();
    test_8fb69f1669f8_a_subscription_may_be_made_during_the_create_or_separately();
    test_9f3b967b34bf_the_mb_smf_sends_a_post_to_the_broadcast_contexts_collection_of_the_amf();
    test_e944d0c06bd2_the_mb_smf_sends_a_post_to_the_individual_context_update_operation_of_the_amf();

    sent_clear();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
