/*
 * Row tests of the MB-SMF (src/smf): the data types of the Nmbsmf_MBSSession API (TS 29.532 clauses 5.9 and 6.2.6) as the
 * Create request reads them and the 201 writes them.
 *
 * The requests enter where an SBI server hands them to the SMF: smf_state_operational() with an SBI server event that
 * carries a real HTTP request on a fake stream. The answer is what the SBI server would send: status, headers and body.
 * What the MB-SMF sends to an MB-UPF (PFCP) and to a subscriber (HTTP) is caught where the message leaves.
 *
 * Every test name carries the 12-hex id of the requirement row of board 84 that it proves.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-nmbsmf-type-rows`.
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
    char dir[] = "/tmp/smf-nmbsmf-type-rows-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-nmbsmf-type-rows", "-c", path, NULL };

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

#define SESSIONS_PATH "/nmbsmf-mbssession/v1/mbs-sessions"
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

static cJSON *jget(cJSON *object, const char *name)
{
    return object ? cJSON_GetObjectItemCaseSensitive(object, name) : NULL;
}

static const char *jstr(cJSON *object, const char *name)
{
    cJSON *item = jget(object, name);

    return item && cJSON_IsString(item) ? item->valuestring : NULL;
}


#define SSM_MEMBER(dest, src) "\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"" src "\"},\"destIpAddr\":{\"ipv4Addr\":\"" dest "\"}}"


/* ---- helpers of these tests ---- */

static char *context_update_body(const char *service_id, const char *extra)
{
    return ogs_msprintf("{\"nfcInstanceId\":\"" CONSUMER_INSTANCE_ID "\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\"," PLMN_MEMBER "}}%s}",
            service_id, extra ? extra : "");
}


/* the member mbsSessionId of a Create request that names a TMGI */
static char *tmgi_member(const char *mbs_service_id)
{
    return ogs_msprintf("\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\"," PLMN_MEMBER "}}", mbs_service_id);
}

/* The Create request with the members \p members in its mbsSession (the service type is among them, or it is not) */
static void post_session(const char *members)
{
    char *body = ogs_msprintf("{\"mbsSession\":{%s}}", members);

    pfcp_peers_associate();
    sent_clear();
    drive("POST", SESSIONS_PATH, NULL, body, NULL, NULL);
    ogs_free(body);
}

/* The Create is refused as a bad request and nothing was made: no session, no N4mb request */
static void refused_at(int line, const char *members)
{
    int before = ogs_list_count(&smf_self()->smf_mbs_sess_list);

    post_session(members);
    checks++;
    if (answer.status != OGS_SBI_HTTP_STATUS_BAD_REQUEST) {
        failures++;
        fprintf(stderr, "FAIL line %d: the Create is answered %d, not 400: %s\n", line, answer.status, members);
    }
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before);
    CHECK(num_sent == 0);
    cleanup_tmgis();
}
#define expect_refused(members) refused_at(__LINE__, (members))

/* The Create is taken in: a session was made and the N4mb request is out */
static smf_mbs_sess_t *taken_at(int line, const char *members)
{
    int before = ogs_list_count(&smf_self()->smf_mbs_sess_list);

    post_session(members);
    checks++;
    if (ogs_list_count(&smf_self()->smf_mbs_sess_list) != before + 1 || num_sent != 1) {
        failures++;
        fprintf(stderr, "FAIL line %d: the Create is answered %d, %d sessions made, %d N4mb requests: %s\n", line,
                answer.status, ogs_list_count(&smf_self()->smf_mbs_sess_list) - before, num_sent, members);
    }
    if (ogs_list_count(&smf_self()->smf_mbs_sess_list) != before + 1)
        return NULL;
    return ogs_list_last(&smf_self()->smf_mbs_sess_list);
}
#define expect_taken(members) taken_at(__LINE__, (members))

/* The session of the 201 of \p mbs_sess_members, answered by the MB-UPF; the JSON is kept in \p *json (to delete) */
static cJSON *session_of_201(cJSON **json)
{
    *json = answer_json();
    return jget(*json, "mbsSession");
}

/*
 * - TS 29.571 V19.8.0 Table 5.9.4.6-1: "serviceType | MbsServiceType | M | 1 | MBS Service Type (either multicast or broadcast service) Write-Only: true"
 * - TS 29.571 V19.8.0 clause 5.9.3.1: "The enumeration MbsServiceType indicates the type of MBS session. It shall comply with the provisions defined in Table 5.9.3.1-1."
 * The service type is mandatory in the MbsSession and has one of the two values of the enumeration: a Create without it, with
 * the value of another service, or with a value that is not a string, makes nothing and is answered 400; MULTICAST makes a
 * session of that type; the enumeration of the data model has MULTICAST and BROADCAST and no other value.
 */
static void test_1f2c9f3ff46c_9786ac080200_the_service_type_is_mandatory_and_is_multicast_or_broadcast(void)
{
    smf_mbs_sess_t *mbs_sess;
    cJSON *json;
    OpenAPI_ext_mbs_session_t *parsed;

    expect_refused("\"tmgiAllocReq\":true");
    expect_refused("\"serviceType\":\"UNICAST\",\"tmgiAllocReq\":true");
    expect_refused("\"serviceType\":\"\",\"tmgiAllocReq\":true");
    expect_refused("\"serviceType\":7,\"tmgiAllocReq\":true");

    mbs_sess = expect_taken("\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":true");
    CHECK(mbs_sess != NULL);
    if (mbs_sess) {
        CHECK_STR("MULTICAST", mbs_sess->service_type);
        release_quietly(mbs_sess);
    }
    cleanup_tmgis();

    CHECK(OpenAPI_mbs_service_type_FromString("MULTICAST") == OpenAPI_mbs_service_type_MULTICAST);
    CHECK(OpenAPI_mbs_service_type_FromString("BROADCAST") == OpenAPI_mbs_service_type_BROADCAST);
    CHECK(OpenAPI_mbs_service_type_FromString("UNICAST") == OpenAPI_mbs_service_type_NULL);
    CHECK(OpenAPI_mbs_service_type_MULTICAST != OpenAPI_mbs_service_type_BROADCAST);
    json = cJSON_Parse("{\"serviceType\":\"BROADCAST\"}");
    parsed = json ? OpenAPI_ext_mbs_session_parseFromJSON(json) : NULL;
    CHECK(parsed != NULL && parsed->service_type == OpenAPI_mbs_service_type_BROADCAST);
    if (parsed) OpenAPI_ext_mbs_session_free(parsed);
    if (json) cJSON_Delete(json);
}

/*
 * - TS 29.571 V19.8.0 Table 5.9.4.6-1: “tmgi | Tmgi | C | 0..1 | This IE shall be present in an MBS session creation response if the tmgiAllocReq IE was present and set to "true" in the MBS session creation request. When present, it shall indicate the TMGI allocated to the MBS session. Read-Only: true”
 * - TS 29.571 V19.8.0 Table 5.9.4.6-1: “expirationTime | DateTime | C | 0..1 | This IE shall be present in an MBS session creation response if the tmgiAllocReq IE was present and set to "true" in the in the MBS session creation request. When present, it shall indicate the expiration time for the TMGI allocated to the MBS session. Read-Only: true”
 * - TS 29.571 V19.8.0 Table 5.9.4.2-1: "mbsServiceId | string | M | 1 | MBS Service ID consisting of a 6-digit fixed-length hexadecimal number between 000000 and FFFFFF."
 * - TS 29.571 V19.8.0 Table 5.9.4.2-1: "plmnId | PlmnId | M | 1 | PLMN ID"
 * The 201 of a Create with tmgiAllocReq true carries the TMGI that was allocated (its MBS service ID of six hexadecimal digits
 * and the PLMN ID of the MB-SMF) and the expiration time of that TMGI, a date-time in UTC of the validity of the MB-SMF; the
 * TMGI of the answer is the one that the session holds. A TMGI of a request without its PLMN ID, or without its MBS service
 * ID, is not taken in.
 */
static void test_d28c91c48b42_ec53ce1a1c1a_beb92e9e2064_fdb84dc345e0_the_201_carries_the_allocated_tmgi_and_its_expiration_time(void)
{
    smf_mbs_sess_t *mbs_sess = create_answered("\"tmgiAllocReq\":true");
    cJSON *json = NULL, *session, *tmgi, *plmn;
    const char *id;
    ogs_time_t expiry = 0, wanted;
    size_t i;

    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (!mbs_sess) return;
    wanted = ogs_time_now() + ogs_time_from_sec(600);
    session = session_of_201(&json);
    tmgi = jget(session, "tmgi");
    CHECK(tmgi != NULL);
    id = jstr(tmgi, "mbsServiceId");
    CHECK(id != NULL && strlen(id) == 6);
    for (i = 0; id && i < strlen(id); i++)
        CHECK(isxdigit((unsigned char)id[i]));
    CHECK(id && strcasecmp(id, mbs_sess->tmgi->mbs_service_id) == 0);
    plmn = jget(tmgi, "plmnId");
    CHECK_STR("001", jstr(plmn, "mcc"));
    CHECK_STR("01", jstr(plmn, "mnc"));
    CHECK(jstr(session, "expirationTime") != NULL);
    CHECK(jstr(session, "expirationTime") && smf_is_date_time(jstr(session, "expirationTime")));
    CHECK(jstr(session, "expirationTime") && ogs_sbi_time_from_string(&expiry, jstr(session, "expirationTime")));
    CHECK(expiry > wanted - ogs_time_from_sec(3) && expiry < wanted + ogs_time_from_sec(3));
    if (json) cJSON_Delete(json);
    release_quietly(mbs_sess);
    cleanup_tmgis();

    expect_refused("\"serviceType\":\"MULTICAST\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"00AB12\"}}");
    expect_refused("\"serviceType\":\"MULTICAST\",\"mbsSessionId\":{\"tmgi\":{" PLMN_MEMBER "}}");
}

#define AREA_OF_TAC(tac) "\"mbsServiceArea\":{\"taiList\":[{" PLMN_MEMBER ",\"tac\":\"" tac "\"}]}"

/*
 * - TS 29.571 V19.8.0 Table 5.9.4.2-1: “mbsServiceId | string | M | 1 | MBS Service ID consisting of a 6-digit fixed-length hexadecimal number between 000000 and FFFFFF. Each character in the string shall take a value of "0" to "9", "a" to "f" or "A" to "F" and shall represent 4 bits.”
 * A TMGI of another MB-SMF, which the MB-SMF takes in for a location dependent broadcast session by policy, is read by its MBS
 * service ID: one that is not six hexadecimal digits (five digits, seven digits, a character that is not a hexadecimal digit,
 * none) is not taken in and is answered 400; one of six hexadecimal digits, in capitals or not, is the TMGI of the session.
 */
static void test_fdb84dc345e0_the_mbs_service_id_of_a_tmgi_is_six_hexadecimal_digits(void)
{
    static const char *const bad[] = { "C0FFE", "C0FFEE1", "C0FFEG", "", "C0 FEE" };
    static const char *const good[] = { "C0FFEE", "c0ffee", "012AbC" };
    int before = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    smf_mbs_sess_t *mbs_sess;
    char *members, *tmgi;
    size_t i;

    CHECK(smf_mbs_foreign_tmgi_configure("true"));
    for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        tmgi = tmgi_member(bad[i]);
        members = ogs_msprintf("%s,\"locationDependent\":true," AREA_OF_TAC("1"), tmgi);
        post_create("BROADCAST", members);
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
        CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before);
        ogs_free(members);
        ogs_free(tmgi);
        cleanup_tmgis();
    }
    for (i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        tmgi = tmgi_member(good[i]);
        members = ogs_msprintf("%s,\"locationDependent\":true," AREA_OF_TAC("1"), tmgi);
        post_create("BROADCAST", members);
        CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before + 1);
        mbs_sess = ogs_list_count(&smf_self()->smf_mbs_sess_list) == before + 1 ? ogs_list_last(&smf_self()->smf_mbs_sess_list) : NULL;
        CHECK(mbs_sess != NULL && mbs_sess->tmgi != NULL);
        if (mbs_sess && mbs_sess->tmgi)
            CHECK(strcasecmp(mbs_sess->tmgi->mbs_service_id, good[i]) == 0);
        if (mbs_sess) release_quietly(mbs_sess);
        ogs_free(members);
        ogs_free(tmgi);
        cleanup_tmgis();
    }
}

/*
 * - TS 29.571 V19.8.0 Table 5.9.4.6-1: “ingressTunAddr | array(TunnelAddress) | C | 1..N | Ingress tunnel address (UDP/IP tunnel). This IE shall be present in an MBS session creation response if the ingressTunAddrReq IE was present and set to "true" in the corresponding MBS session creation request. When present, it shall indicate the allocated ingress tunnel address(es). Read-Only: true (NOTE 2)”
 * The 201 of a Create with ingressTunAddrReq true has the ingressTunAddr, an array of one or more tunnel addresses (an IP
 * address and a UDP port): the address that the MB-UPF allocated and gave in its answer.
 */
static void test_34aa05b3c018_the_201_carries_the_ingress_tunnel_addresses_that_were_asked_for(void)
{
    smf_mbs_sess_t *mbs_sess = create_answered("\"tmgiAllocReq\":true,\"ingressTunAddrReq\":true," SSM_MEMBER("232.1.2.3", "10.0.0.9"));
    cJSON *json = NULL, *session, *addrs, *addr;

    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (!mbs_sess) return;
    session = session_of_201(&json);
    addrs = jget(session, "ingressTunAddr");
    CHECK(addrs != NULL && cJSON_IsArray(addrs) && cJSON_GetArraySize(addrs) >= 1);
    addr = addrs ? cJSON_GetArrayItem(addrs, 0) : NULL;
    CHECK_STR("10.20.30.1", jstr(addr, "ipv4Addr"));
    CHECK(jget(addr, "portNumber") && jget(addr, "portNumber")->valueint == 5000);
    if (json) cJSON_Delete(json);
    release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.571 V19.8.0 Table 5.9.4.6-1: "tmgiAllocReq | boolean | C | 0..1 | TMGI allocation request indication. This IE shall be present if the mbsSessionId IE is absent. This IE may also be present if the mbsSessionId IE is present and it does not contain a TMGI. When present, it shall be set as follows: - true: a TMGI is requested to be allocated - false (default): no TMGI is requested to be allocated Write-Only: true"
 * With tmgiAllocReq true the MB-SMF allocates one TMGI for the session and the session holds it; with it false the request
 * has no TMGI allocated (it brings its own as the MBS session ID, and no other one is allocated); a request with neither the
 * mbsSessionId nor a tmgiAllocReq of true has no TMGI to use and makes no session.
 */
static void test_724a38f8d79b_the_tmgi_is_allocated_for_a_true_tmgi_alloc_req_and_for_no_other(void)
{
    smf_mbs_sess_t *mbs_sess, *second;
    int tmgis_before = smf_tmgi_count();
    char *members, *tmgi_part, *expiration;
    ogs_tmgi_t *tmgi;

    mbs_sess = create_waiting("\"tmgiAllocReq\":true");
    CHECK(mbs_sess != NULL && mbs_sess->tmgi != NULL);
    CHECK(smf_tmgi_count() == tmgis_before + 1);
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();

    /* false: the TMGI is the one that the request brings, which the Nmbsmf_TMGI service allocated, and no other is allocated */
    expiration = smf_tmgi_gen_expiration_time(60);
    tmgi = smf_tmgi_allocate(expiration);
    ogs_free(expiration);
    CHECK(tmgi != NULL);
    if (!tmgi) return;
    tmgis_before = smf_tmgi_count();
    tmgi_part = tmgi_member(tmgi->mbs_service_id);
    members = ogs_msprintf("\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":false,%s,%s", tmgi_part,
            SSM_MEMBER("232.1.2.3", "10.0.0.9"));
    second = expect_taken(members);
    ogs_free(members);
    ogs_free(tmgi_part);
    CHECK(smf_tmgi_count() == tmgis_before);
    if (second) {
        CHECK(second->tmgi == tmgi);
        release_quietly(second);
    }
    cleanup_tmgis();

    /* neither a TMGI nor the request for one */
    expect_refused("\"serviceType\":\"MULTICAST\"");
    expect_refused("\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":false");
}

/*
 * - TS 29.571 V19.8.0 Table 5.9.4.3-1: "sourceIpAddr | IpAddr | M | 1 | IP unicast address used as source address in IP packets for identifying the source of the multicast service (e.g. AF/AS)."
 * - TS 29.571 V19.8.0 Table 5.9.4.3-1: "destIpAddr | IpAddr | M | 1 | IP multicast address used as destination address in related IP packets for identifying the multicast service associated with the source."
 * An SSM of a Create has its source address and its destination address, both mandatory: one without either of them is not
 * taken in and makes no session; one with both is the SSM of the session (the source address that the AF gave and the
 * multicast address that identifies the service).
 */
static void test_a8efefdba7d1_fff8cd08cc5c_the_ssm_has_its_source_and_its_destination_address(void)
{
    smf_mbs_sess_t *mbs_sess;

    expect_refused("\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":true,\"ssm\":{\"destIpAddr\":{\"ipv4Addr\":\"232.1.2.3\"}}");
    expect_refused("\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":true,\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.9\"}}");
    expect_refused("\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":true,\"ssm\":{}");

    mbs_sess = expect_taken("\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":true," SSM_MEMBER("232.1.2.3", "10.0.0.9"));
    CHECK(mbs_sess != NULL && mbs_sess->ssm != NULL);
    if (mbs_sess && mbs_sess->ssm) {
        CHECK(mbs_sess->ssm->src_ip_addr.ipv4 && mbs_sess->ssm->src_ip_addr.addr == inet_addr("10.0.0.9"));
        CHECK(mbs_sess->ssm->dest_ip_addr.ipv4 && mbs_sess->ssm->dest_ip_addr.addr == inet_addr("232.1.2.3"));
    }
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();
}

#define TAI_MEMBER(tac) "{" PLMN_MEMBER ",\"tac\":\"" tac "\"}"
#define CELL_MEMBER(cell) "{" PLMN_MEMBER ",\"nrCellId\":\"" cell "\"}"
#define SESSION_WITH_AREA(area) "\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":true,\"mbsServiceArea\":{" area "}"

/*
 * - TS 29.571 V19.8.0 Table 5.9.4.5-1: "tai | Tai | M | 1 | TAI of the cells in cellList (NOTE)"
 * - TS 29.571 V19.8.0 Table 5.9.4.5-1: "cellList | array(Ncgi) | M | 1..N | List of NR cell ids"
 * An NcgiTai of the MBS service area has its TAI and its list of cells: an entry without either is not taken in and makes no
 * session; an entry with both is held by the session with the TAI and the NR cell IDs of its cells.
 */
static void test_73714d7e2826_e757e0ed3865_the_ncgi_tai_has_its_tai_and_its_cell_list(void)
{
    smf_mbs_sess_t *mbs_sess;
    ogs_ncgi_tai_t *ncgi_tai = NULL;
    ogs_ncgi_t *cell;

    expect_refused(SESSION_WITH_AREA("\"ncgiList\":[{\"cellList\":[" CELL_MEMBER("000000001") "]}]"));
    expect_refused(SESSION_WITH_AREA("\"ncgiList\":[{\"tai\":" TAI_MEMBER("000001") "}]"));
    expect_refused(SESSION_WITH_AREA("\"ncgiList\":[{\"tai\":{" PLMN_MEMBER "},\"cellList\":[" CELL_MEMBER("000000001") "]}]"));

    mbs_sess = expect_taken(SESSION_WITH_AREA("\"ncgiList\":[{\"tai\":" TAI_MEMBER("000001") ",\"cellList\":["
                CELL_MEMBER("000000001") "," CELL_MEMBER("000000002") "]}]"));
    CHECK(mbs_sess != NULL && mbs_sess->mbs_service_area != NULL && mbs_sess->mbs_service_area->ncgi_tai_list != NULL);
    if (mbs_sess && mbs_sess->mbs_service_area && mbs_sess->mbs_service_area->ncgi_tai_list) {
        CHECK(ogs_list_count(mbs_sess->mbs_service_area->ncgi_tai_list) == 1);
        ncgi_tai = ogs_list_first(mbs_sess->mbs_service_area->ncgi_tai_list);
    }
    CHECK(ncgi_tai != NULL);
    if (ncgi_tai) {
        CHECK(ncgi_tai->tai.tac != NULL && strtoul(ncgi_tai->tai.tac, NULL, 16) == 1);
        CHECK(ogs_list_count(&ncgi_tai->cell_list) == 2);
        cell = ogs_list_first(&ncgi_tai->cell_list);
        CHECK(cell != NULL && cell->nr_cell_id != NULL && strtoul(cell->nr_cell_id, NULL, 16) == 1);
        cell = cell ? ogs_list_next(cell) : NULL;
        CHECK(cell != NULL && cell->nr_cell_id != NULL && strtoul(cell->nr_cell_id, NULL, 16) == 2);
    }
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();
}

/* an MBS service area of the request, the TAI of which the MB-SMF serves */
#define OWN_AREA_MEMBER "\"mbsServiceArea\":{\"taiList\":[" TAI_MEMBER("000001") "]}"

/*
 * - TS 29.571 V19.8.0 Table 5.9.4.11-1: "geographicAreaList | array(GeographicArea) | C | 1..N | Identifies a list of geographic area specified by different shapes."
 * - TS 29.571 V19.8.0 Table 5.9.4.11-1: "civicAddressList | array(CivicAddress) | C | 1..N | Identifies a list of civic address."
 * The ExternalMbsServiceArea of a Create holds the list of geographic areas, the list of civic addresses, or both: the
 * session holds each list that the request had, with its entries, and no list that the request did not have.
 */
static void test_7297b0907d34_b16324a0ed13_the_external_service_area_has_its_geographic_and_its_civic_address_lists(void)
{
    static const char geographic[] = "\"geographicAreaList\":[{\"shape\":\"POINT\",\"point\":{\"lon\":6.14,\"lat\":46.20}}]";
    static const char civic[] = "\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"},{\"country\":\"FR\"}]";
    smf_mbs_sess_t *mbs_sess;
    char *members;

    /* the Create has an MBS service area of its own besides: the external one alone is no area for this interface */
    members = ogs_msprintf("\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":true,\"extMbsServiceArea\":{%s,%s}", geographic, civic);
    expect_refused(members);
    ogs_free(members);

    members = ogs_msprintf("\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":true," OWN_AREA_MEMBER ",\"extMbsServiceArea\":{%s,%s}", geographic, civic);
    mbs_sess = expect_taken(members);
    ogs_free(members);
    CHECK(mbs_sess != NULL && mbs_sess->ext_mbs_service_area != NULL);
    if (mbs_sess && mbs_sess->ext_mbs_service_area) {
        CHECK(mbs_sess->ext_mbs_service_area->geographic_area_list &&
                ogs_list_count(mbs_sess->ext_mbs_service_area->geographic_area_list) == 1);
        CHECK(mbs_sess->ext_mbs_service_area->civic_address_list &&
                ogs_list_count(mbs_sess->ext_mbs_service_area->civic_address_list) == 2);
    }
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();

    members = ogs_msprintf("\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":true," OWN_AREA_MEMBER ",\"extMbsServiceArea\":{%s}", civic);
    mbs_sess = expect_taken(members);
    ogs_free(members);
    CHECK(mbs_sess != NULL && mbs_sess->ext_mbs_service_area != NULL);
    if (mbs_sess && mbs_sess->ext_mbs_service_area) {
        CHECK(mbs_sess->ext_mbs_service_area->civic_address_list &&
                ogs_list_count(mbs_sess->ext_mbs_service_area->civic_address_list) == 2);
        CHECK(!mbs_sess->ext_mbs_service_area->geographic_area_list);
    }
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();

    members = ogs_msprintf("\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":true," OWN_AREA_MEMBER ",\"extMbsServiceArea\":{%s}", geographic);
    mbs_sess = expect_taken(members);
    ogs_free(members);
    CHECK(mbs_sess != NULL && mbs_sess->ext_mbs_service_area != NULL);
    if (mbs_sess && mbs_sess->ext_mbs_service_area) {
        CHECK(mbs_sess->ext_mbs_service_area->geographic_area_list &&
                ogs_list_count(mbs_sess->ext_mbs_service_area->geographic_area_list) == 1);
        CHECK(!mbs_sess->ext_mbs_service_area->civic_address_list);
    }
    if (mbs_sess) release_quietly(mbs_sess);
    cleanup_tmgis();
}

#define NOTIFY_URI "http://127.0.91.50:9000/notify"
#define SUBSC_MEMBER(events) "\"mbsSessionSubsc\":{\"eventList\":[" events "],\"notifyUri\":\"" NOTIFY_URI "\",\"nfcInstanceId\":\"" CONSUMER_INSTANCE_ID "\"}"

/*
 * - TS 29.571 V19.8.0 Table 5.9.4.7-1: "mbsSessionSubscUri | Uri | C | 0..1 | This IE shall be present in the response to an MBS session creation request that includes a subscription to events about the MBS session and the subscription was created successfully. When present, it shall contain the URI of the individual subscription resource. Read-Only: true"
 * The 201 of a Create that includes a subscription has the subscription in its mbsSession with the mbsSessionSubscUri, the
 * URI of the individual subscription resource: the subscription that the MB-SMF made is found by the identifier at its end;
 * the notification URI of the request, which is write-only, is not in it.
 */
static void test_24f50b3d3433_the_201_of_a_create_with_a_subscription_has_the_uri_of_the_subscription(void)
{
    smf_mbs_sess_t *mbs_sess = create_answered("\"tmgiAllocReq\":true," SUBSC_MEMBER("{\"eventType\":\"INGRESS_TUNNEL_ADD_CHANGE\"}"));
    cJSON *json = NULL, *session, *subsc;
    const char *uri, *last;

    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (!mbs_sess) return;
    session = session_of_201(&json);
    subsc = jget(session, "mbsSessionSubsc");
    CHECK(subsc != NULL);
    uri = jstr(subsc, "mbsSessionSubscUri");
    CHECK(uri != NULL && strstr(uri, "/nmbsmf-mbssession/v1/mbs-sessions/subscriptions/") != NULL);
    last = uri ? strrchr(uri, '/') : NULL;
    CHECK(last != NULL && smf_mbs_subsc_find_by_id(last + 1) != NULL);
    CHECK(jget(subsc, "notifyUri") == NULL);
    CHECK(jget(subsc, "eventList") != NULL);
    if (json) cJSON_Delete(json);
    release_quietly(mbs_sess);
    cleanup_tmgis();

    /* no subscription in the request: none in the answer */
    mbs_sess = create_answered("\"tmgiAllocReq\":true");
    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (!mbs_sess) return;
    session = session_of_201(&json);
    CHECK(session != NULL && jget(session, "mbsSessionSubsc") == NULL);
    if (json) cJSON_Delete(json);
    release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.571 V19.8.0 Table 5.9.4.14-1: "ingressTunAddr | array(TunnelAddress) | M | 1..N | Ingress Tunnel Address(es) to use to send MBS session data over N6mb/Nmb9 and that replace any earlier provided Ingress Tunnel Address(es)."
 * The report of the ingress tunnel event has the IngressTunAddrInfo with the ingressTunAddr, an array of one or more tunnel
 * addresses (the IP address and the UDP port of the ingress tunnel that the session has now).
 */
static void test_6c49815b82cb_the_ingress_tunnel_report_has_the_ingress_tun_addr_of_the_ingress_tun_addr_info(void)
{
    smf_mbs_sess_t *mbs_sess = create_answered("\"tmgiAllocReq\":true,\"ingressTunAddrReq\":true," SSM_MEMBER("232.1.2.3", "10.0.0.9") ","
            SUBSC_MEMBER("{\"eventType\":\"INGRESS_TUNNEL_ADD_CHANGE\"}"));
    cJSON *json, *reports, *report, *info, *addrs, *addr;

    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (!mbs_sess) return;
    sent_clear();
    smf_mbs_sess_report_ingress_tunnel_change(mbs_sess);
    CHECK(num_notified == 1);
    if (num_notified == 1) {
        json = notified[0].content ? cJSON_Parse(notified[0].content) : NULL;
        reports = jget(jget(json, "eventList"), "eventReportList");
        report = reports ? cJSON_GetArrayItem(reports, 0) : NULL;
        CHECK_STR("INGRESS_TUNNEL_ADD_CHANGE", jstr(report, "eventType"));
        info = jget(report, "ingressTunAddrInfo");
        CHECK(info != NULL);
        addrs = jget(info, "ingressTunAddr");
        CHECK(addrs != NULL && cJSON_IsArray(addrs) && cJSON_GetArraySize(addrs) >= 1);
        addr = addrs ? cJSON_GetArrayItem(addrs, 0) : NULL;
        CHECK_STR("10.20.30.1", jstr(addr, "ipv4Addr"));
        CHECK(jget(addr, "portNumber") && jget(addr, "portNumber")->valueint == 5000);
        if (json) cJSON_Delete(json);
    }
    release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.571 V19.8.0 clause 5.9.3.2: "The enumeration MbsSessionActivityStatus indicates the MBS session's activity status. It shall comply with the provisions defined in Table 5.9.3.2-1."
 * The activity status of a Create has one of the two values of the enumeration, ACTIVE and INACTIVE, and the session has
 * the one that the request gave (ACTIVE when it gave none), which the 201 tells; the enumeration of the data model has these
 * two values and no other one.
 */
static void test_605a2bdfda17_the_activity_status_is_active_or_inactive_as_the_request_gave_it(void)
{
    smf_mbs_sess_t *mbs_sess;
    cJSON *json = NULL, *session;

    mbs_sess = create_answered("\"tmgiAllocReq\":true,\"activityStatus\":\"INACTIVE\"");
    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (mbs_sess) {
        CHECK(mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE);
        session = session_of_201(&json);
        CHECK_STR("INACTIVE", jstr(session, "activityStatus"));
        if (json) cJSON_Delete(json);
        release_quietly(mbs_sess);
    }
    cleanup_tmgis();

    mbs_sess = create_answered("\"tmgiAllocReq\":true,\"activityStatus\":\"ACTIVE\"");
    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (mbs_sess) {
        CHECK(mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_ACTIVE);
        session = session_of_201(&json);
        CHECK_STR("ACTIVE", jstr(session, "activityStatus"));
        if (json) cJSON_Delete(json);
        release_quietly(mbs_sess);
    }
    cleanup_tmgis();

    CHECK(OpenAPI_mbs_session_activity_status_FromString("ACTIVE") == OpenAPI_mbs_session_activity_status_ACTIVE);
    CHECK(OpenAPI_mbs_session_activity_status_FromString("INACTIVE") == OpenAPI_mbs_session_activity_status_INACTIVE);
    CHECK(OpenAPI_mbs_session_activity_status_FromString("PAUSED") == OpenAPI_mbs_session_activity_status_NULL);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.5-1: "nfcInstanceId | NfInstanceId | M | 1 | NF Instance ID of the NF Service Consumer (e.g. AMF or SMF)"
 * The ContextUpdateReqData has the NF instance ID of the consumer, mandatory: a ContextUpdate without it is answered 400 (the
 * message cannot be read as a ContextUpdateReqData); the same request with it is judged on its session (an unknown one is
 * answered 404).
 */
static void test_9c4d2188e5a6_the_context_update_needs_the_nf_instance_id_of_the_consumer(void)
{
    drive("POST", CONTEXT_UPDATE_PATH, NULL, "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"00AB12\"," PLMN_MEMBER "}}}", NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(strcmp(json_cause(), "MANDATORY_IE_MISSING") == 0 || strcmp(json_cause(), "INVALID_MSG_FORMAT") == 0);

    {
        char *body = context_update_body("00AB12", NULL);

        drive("POST", CONTEXT_UPDATE_PATH, NULL, body, NULL, NULL);
        ogs_free(body);
    }
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
}

/*
 * - TS 29.532 V19.3.0 clause 6.2.2.2.2: “- JSON, as defined in IETF RFC 8259 [12], shall be used as content type of the HTTP bodies specified in the present specification as specified in clause 5.4 of 3GPP TS 29.500 [4]. The use of the JSON format shall be signalled by the content type "application/json".”
 * The JSON bodies that the MB-SMF sends in the Nmbsmf_MBSSession API are signalled by the content type application/json: the
 * 201 of a Create and the 201 of a status subscription have it, and have a body that is JSON.
 */
static void test_291021da3325_the_json_bodies_of_the_answers_are_signalled_by_application_json(void)
{
    smf_mbs_sess_t *mbs_sess = create_answered("\"tmgiAllocReq\":true");
    cJSON *json;
    char *body;

    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (!mbs_sess) return;
    CHECK_STR("application/json", answer.content_type);
    json = answer_json();
    CHECK(json != NULL && cJSON_IsObject(json));
    if (json) cJSON_Delete(json);

    body = ogs_msprintf("{\"subscription\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\"," PLMN_MEMBER "}},"
            "\"eventList\":[{\"eventType\":\"INGRESS_TUNNEL_ADD_CHANGE\"}],\"notifyUri\":\"" NOTIFY_URI "\"}}", mbs_sess->tmgi->mbs_service_id);
    drive("POST", SESSIONS_PATH "/subscriptions", NULL, body, NULL, NULL);
    ogs_free(body);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK_STR("application/json", answer.content_type);
    json = answer_json();
    CHECK(json != NULL && cJSON_IsObject(json));
    if (json) cJSON_Delete(json);
    release_quietly(mbs_sess);
    cleanup_tmgis();
}

/*
 * - TS 29.571 V19.8.0 Table 5.9.4.6-1: "redMbsServArea | MbsServiceArea | C | 0..1 | This attribute shall be present if the requested MBS service area is not entirely contained within the service area of a single MB-SMF. When present, it shall contain the reduced MBS Service Area in which the MBS session has been created. Read-Only: true"
 * A Create whose MBS service area is not entirely within the service area of the MB-SMF is taken in with the part that is
 * within, and the 201 has the redMbsServArea with that part; a request that is within the service area gets no
 * redMbsServArea.
 */
static void test_f18c6948fcf9_the_201_has_the_reduced_service_area_when_the_requested_one_is_not_within_the_mb_smf(void)
{
    ogs_mbs_service_area_t *saved = smf_self()->mbs_service_area;
    smf_mbs_sess_t *mbs_sess;
    cJSON *json = NULL, *session, *area, *tais;

    smf_self()->mbs_service_area = ogs_calloc(1, sizeof(*smf_self()->mbs_service_area));
    smf_self()->mbs_service_area->tai_list = ogs_calloc(1, sizeof(*smf_self()->mbs_service_area->tai_list));
    {
        ogs_tai_t *tai = ogs_calloc(1, sizeof(*tai));

        ogs_plmn_id_build(&tai->plmn_id, 1, 1, 2);
        tai->tac = ogs_strdup("1");
        ogs_list_add(smf_self()->mbs_service_area->tai_list, tai);
    }

    mbs_sess = create_answered("\"tmgiAllocReq\":true,\"mbsServiceArea\":{\"taiList\":[" TAI_MEMBER("1") "," TAI_MEMBER("9") "]}");
    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (mbs_sess) {
        session = session_of_201(&json);
        area = jget(session, "redMbsServArea");
        tais = jget(area, "taiList");
        CHECK(tais != NULL && cJSON_GetArraySize(tais) == 1);
        CHECK(tais && cJSON_GetArraySize(tais) == 1 && jstr(cJSON_GetArrayItem(tais, 0), "tac") &&
                strcmp(jstr(cJSON_GetArrayItem(tais, 0), "tac"), "1") == 0);
        if (json) cJSON_Delete(json);
        release_quietly(mbs_sess);
    }
    cleanup_tmgis();

    mbs_sess = create_answered("\"tmgiAllocReq\":true,\"mbsServiceArea\":{\"taiList\":[" TAI_MEMBER("1") "]}");
    CHECK(mbs_sess != NULL && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (mbs_sess) {
        session = session_of_201(&json);
        CHECK(session != NULL && jget(session, "redMbsServArea") == NULL);
        if (json) cJSON_Delete(json);
        release_quietly(mbs_sess);
    }
    cleanup_tmgis();

    ogs_mbs_service_area_free(smf_self()->mbs_service_area);
    smf_self()->mbs_service_area = saved;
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

    test_1f2c9f3ff46c_9786ac080200_the_service_type_is_mandatory_and_is_multicast_or_broadcast();
    test_d28c91c48b42_ec53ce1a1c1a_beb92e9e2064_fdb84dc345e0_the_201_carries_the_allocated_tmgi_and_its_expiration_time();
    test_fdb84dc345e0_the_mbs_service_id_of_a_tmgi_is_six_hexadecimal_digits();
    test_34aa05b3c018_the_201_carries_the_ingress_tunnel_addresses_that_were_asked_for();
    test_724a38f8d79b_the_tmgi_is_allocated_for_a_true_tmgi_alloc_req_and_for_no_other();
    test_a8efefdba7d1_fff8cd08cc5c_the_ssm_has_its_source_and_its_destination_address();
    test_73714d7e2826_e757e0ed3865_the_ncgi_tai_has_its_tai_and_its_cell_list();
    test_7297b0907d34_b16324a0ed13_the_external_service_area_has_its_geographic_and_its_civic_address_lists();
    test_24f50b3d3433_the_201_of_a_create_with_a_subscription_has_the_uri_of_the_subscription();
    test_6c49815b82cb_the_ingress_tunnel_report_has_the_ingress_tun_addr_of_the_ingress_tun_addr_info();
    test_605a2bdfda17_the_activity_status_is_active_or_inactive_as_the_request_gave_it();
    test_9c4d2188e5a6_the_context_update_needs_the_nf_instance_id_of_the_consumer();
    test_291021da3325_the_json_bodies_of_the_answers_are_signalled_by_application_json();
    test_f18c6948fcf9_the_201_has_the_reduced_service_area_when_the_requested_one_is_not_within_the_mb_smf();

    printf("smf-nmbsmf-type-rows: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
