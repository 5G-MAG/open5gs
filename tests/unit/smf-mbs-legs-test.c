/*
 * Unit tests of the MB-UPFs of an MBS session (src/smf/mbs-legs.c): an MBS session whose MBS service area no single MB-UPF serves has an N4mb
 * session at each of the MB-UPFs that together serve it. The PFCP requests that the SMF sends are caught (no socket is open), the answers of
 * the MB-UPFs are given to the handlers, and what the consumer is told is read back.
 *
 * TS 29.571 V19.8.0, clause 5.9.4.6: "In a scenario where an MB-UPF covers a small service area (i.e. a list of TAIs that is a subset of the MBS
 * service area), the MB-SMF needs to find other MB-UPF(s) to cover the whole MBS service area for the MBS session."
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-legs`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "smf-sm.h"
#include "sbi-path.h"
#include "pfcp-path.h"
#include "n4mb-handler.h"
#include "mbs-legs.h"
#include "mbs-tmgi.h"
#include "mbs-subsc.h"
#include "mbs-n3mb.h"
#include "mbs-update.h"
#include "mbs-restore.h"
#include "namf-build.h"
#include "nmbsmf-handler.h"
#include "mbs-ctxsubsc.h"
#include "asn1c/util/conv.h"
#include "asn_internal.h"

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
    "    ue: 1024\n"
    "    mbs:\n"
    "      mbs_sessions: 48\n"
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
    const char *tmp = getenv("TMPDIR");
    char dir[256];
    char path[300];
    FILE *fp;
    const char *argv[] = { "smf-mbs-legs", "-c", path, NULL };

    snprintf(dir, sizeof(dir), "%s/smf-mbs-legs-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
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

/*
 * What the SMF sends is caught: the PFCP requests (the transaction layer is replaced) and the answers to the consumer.
 */
#define MAX_SENT 16
typedef struct sent_s {
    ogs_pfcp_node_t *node;
    uint8_t type;
    uint64_t seid;              /* the SEID of the header: that of the MB-UPF */
    uint64_t local_seid;        /* that of the SMF */
    uint64_t cp_f_seid;         /* of an establishment: the CP F-SEID of the body */
    /* of a modification: the first Update FAR of the body */
    bool has_apply_action;
    uint16_t apply_action;
    int added, removed;         /* its Add MBS Unicast Parameters and Remove MBS Unicast Parameters */
    uint16_t added_id;          /* the MBS Unicast Parameters ID of the first one added */
} sent_t;
static sent_t sent[MAX_SENT];
static int num_sent;

typedef struct answer_s {
    int count;
    int status;
    char *content;
    char *detail;
} answer_t;
static answer_t answer;
static int fake_stream;                 /* only its address is used */
#define FAKE_STREAM_ID 0x1234

static void answer_clear(void)
{
    ogs_free(answer.content);
    ogs_free(answer.detail);
    memset(&answer, 0, sizeof(answer));
}

ogs_pfcp_xact_t *__wrap_ogs_pfcp_xact_local_create(ogs_pfcp_node_t *node, void (*cb)(ogs_pfcp_xact_t *, void *), void *data);
int __wrap_ogs_pfcp_xact_update_tx(ogs_pfcp_xact_t *xact, ogs_pfcp_header_t *hdesc, ogs_pkbuf_t *pkbuf);
int __wrap_ogs_pfcp_xact_commit(ogs_pfcp_xact_t *xact);
bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream);
ogs_sbi_stream_t *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);
ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream);
void __wrap_smf_mbs_nrf_session_created(smf_mbs_sess_t *mbs_sess);
int __real_smf_sbi_send_mbs_broadcast_context_update_all(smf_mbs_sess_t *mbs_sess, bool service_area, bool n2_info_changed);
int __wrap_smf_sbi_send_mbs_broadcast_context_update_all(smf_mbs_sess_t *mbs_sess, bool service_area, bool n2_info_changed);
void __real_smf_mbs_sess_report_ingress_tunnel_change(smf_mbs_sess_t *mbs_sess);
void __wrap_smf_mbs_sess_report_ingress_tunnel_change(smf_mbs_sess_t *mbs_sess);
int __real_ogs_asn_ip_to_BIT_STRING(ogs_ip_t *ip, BIT_STRING_t *bit_string);
int __wrap_ogs_asn_ip_to_BIT_STRING(ogs_ip_t *ip, BIT_STRING_t *bit_string);

/* What an Update tells the AMFs of a broadcast session (the ContextUpdate to each of them) and the subscribers of the session */
static int context_updates;
static bool context_update_area, context_update_n2;
static int ingress_reports;

int __wrap_smf_sbi_send_mbs_broadcast_context_update_all(smf_mbs_sess_t *mbs_sess, bool service_area, bool n2_info_changed)
{
    context_updates++;
    context_update_area = service_area;
    context_update_n2 = n2_info_changed;
    return __real_smf_sbi_send_mbs_broadcast_context_update_all(mbs_sess, service_area, n2_info_changed);
}

void __wrap_smf_mbs_sess_report_ingress_tunnel_change(smf_mbs_sess_t *mbs_sess)
{
    ingress_reports++;
    __real_smf_mbs_sess_report_ingress_tunnel_change(mbs_sess);
}

/* the IP addresses that the N2 containers are built with, in order */
#define MAX_IPS 8
static uint32_t ips[MAX_IPS];
static int num_ips;

int __wrap_ogs_asn_ip_to_BIT_STRING(ogs_ip_t *ip, BIT_STRING_t *bit_string)
{
    if (ip->ipv4 && num_ips < MAX_IPS)
        ips[num_ips++] = ip->addr;
    return __real_ogs_asn_ip_to_BIT_STRING(ip, bit_string);
}

/* the profile of the MB-SMF at the NRF is not under test (this SMF has none) */
void __wrap_smf_mbs_nrf_session_created(smf_mbs_sess_t *mbs_sess)
{
    (void)mbs_sess;
}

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

    memset(s, 0, sizeof(*s));
    s->node = xact->node;
    s->type = hdesc->type;
    s->seid = hdesc->seid;
    s->local_seid = xact->local_seid;
    if (hdesc->type == OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE) {
        ogs_pfcp_header_t h;
        ogs_pfcp_message_t *message;

        memset(&h, 0, sizeof(h));
        h.version = 1;
        h.seid_presence = 1;
        h.type = hdesc->type;
        h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
        ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
        memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
        message = ogs_pfcp_parse_msg(pkbuf);
        if (message) {
            ogs_pfcp_tlv_update_far_t *far = &message->pfcp_session_modification_request.update_far[0];
            int k;

            if (far->presence && far->apply_action.presence) {
                s->has_apply_action = true;
                s->apply_action = far->apply_action.u16;
            }
            for (k = 0; far->presence && k < 8; k++) {
                if (far->add_mbs_unicast_parameters[k].presence) {
                    if (!s->added)
                        s->added_id = (((uint8_t *)far->add_mbs_unicast_parameters[k].mbs_unicast_parameters_id.data)[0] << 8) |
                                ((uint8_t *)far->add_mbs_unicast_parameters[k].mbs_unicast_parameters_id.data)[1];
                    s->added++;
                }
                if (far->remove_mbs_unicast_parameters[k].presence)
                    s->removed++;
            }
            ogs_pfcp_message_free(message);
        }
    }
    if (hdesc->type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE) {
        ogs_pfcp_header_t h;
        ogs_pfcp_message_t *message;

        memset(&h, 0, sizeof(h));
        h.version = 1;
        h.seid_presence = 1;
        h.type = hdesc->type;
        h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
        ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
        memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
        message = ogs_pfcp_parse_msg(pkbuf);
        if (message && message->pfcp_session_establishment_request.cp_f_seid.presence)
            s->cp_f_seid = be64toh(((ogs_pfcp_f_seid_t *)message->pfcp_session_establishment_request.cp_f_seid.data)->seid);
        if (message && message->pfcp_session_establishment_request.create_far[0].presence) {
            ogs_pfcp_tlv_create_far_t *far = &message->pfcp_session_establishment_request.create_far[0];
            int k;

            if (far->apply_action.presence) {
                s->has_apply_action = true;
                s->apply_action = far->apply_action.u16;
            }
            for (k = 0; k < 8; k++) {
                if (!far->add_mbs_unicast_parameters[k].presence)
                    continue;
                if (!s->added)
                    s->added_id = (((uint8_t *)far->add_mbs_unicast_parameters[k].mbs_unicast_parameters_id.data)[0] << 8) |
                            ((uint8_t *)far->add_mbs_unicast_parameters[k].mbs_unicast_parameters_id.data)[1];
                s->added++;
            }
        }
        if (message)
            ogs_pfcp_message_free(message);
    }
    num_sent++;
    ogs_pkbuf_free(pkbuf);
    return OGS_OK;
}

int __wrap_ogs_pfcp_xact_commit(ogs_pfcp_xact_t *xact)
{
    (void)xact;
    return OGS_OK;
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    (void)stream;
    answer_clear();
    answer.count++;
    answer.status = response->status;
    if (response->http.content) {
        answer.content = ogs_malloc(response->http.content_length + 1);
        memcpy(answer.content, response->http.content, response->http.content_length);
        answer.content[response->http.content_length] = '\0';
    }
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    int count = answer.count;

    (void)stream; (void)message; (void)title; (void)cause;
    answer_clear();
    answer.count = count + 1;
    answer.status = status;
    answer.detail = detail ? ogs_strdup(detail) : NULL;
    return true;
}

ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream)
{
    (void)stream;
    return ogs_list_first(&ogs_sbi_self()->server_list);
}

ogs_sbi_stream_t *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    return id == FAKE_STREAM_ID ? (ogs_sbi_stream_t *)&fake_stream : NULL;
}

ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream)
{
    return stream == (ogs_sbi_stream_t *)&fake_stream ? FAKE_STREAM_ID : OGS_INVALID_POOL_ID;
}

/* The MB-UPFs: the first serves TAC 1 and 2, the second TAC 3, the third and the fourth TAC 9 (they serve nothing of the area) */
static ogs_pfcp_node_t nodes[4];
static const char *node_ip[4] = { "127.0.1.1", "127.0.1.2", "127.0.1.3", "127.0.1.4" };

static void nodes_add(void)
{
    int i;

    memset(nodes, 0, sizeof(nodes));
    for (i = 0; i < 4; i++) {
        nodes[i].sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
        ogs_assert(OGS_OK == ogs_addaddrinfo(&nodes[i].addr_list, AF_INET, node_ip[i], 8805, 0));
        ogs_list_add(&ogs_pfcp_self()->pfcp_peer_list, &nodes[i]);
    }
    nodes[0].num_of_tac = 2; nodes[0].tac[0] = 1; nodes[0].tac[1] = 2;
    nodes[1].num_of_tac = 1; nodes[1].tac[0] = 3;
    nodes[2].num_of_tac = 1; nodes[2].tac[0] = 9;
    nodes[3].num_of_tac = 1; nodes[3].tac[0] = 9;
}

static void nodes_remove(void)
{
    int i;

    for (i = 0; i < 4; i++) {
        ogs_list_remove(&ogs_pfcp_self()->pfcp_peer_list, &nodes[i]);
        ogs_freeaddrinfo(nodes[i].addr_list);
    }
}

static const char *area_1_2_3 = "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"1\"},"
    "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"2\"},{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"3\"}]}";

/* A multicast MBS session with the service area TAC 1, 2 and 3, set up as the Create does it (the MB-UPF selected, the rules made) */
static smf_mbs_sess_t *new_session_in(const char *type, const char *area_text)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    smf_mbs_sess_t *s;
    cJSON *json;
    OpenAPI_mbs_service_area_t *api_area;

    ogs_free(expiration);
    if (!tmgi) return NULL;
    s = smf_mbs_sess_create(tmgi, true, NULL, type, NULL, NULL, false, NULL);
    if (!s) return NULL;
    ogs_list_init(&s->mbs_qos_flow_list);
    ogs_list_init(&s->mbs_fsa_id_list);

    json = cJSON_Parse(area_text);
    api_area = OpenAPI_mbs_service_area_parseFromJSON(json);
    /* the representation the consumer holds, which an Update patches */
    s->mbs_service_area_json = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    CHECK(api_area != NULL && smf_mbs_service_area_from_openapi(api_area, &s->mbs_service_area));
    OpenAPI_mbs_service_area_free(api_area);

    ogs_pfcp_self()->pfcp_node = NULL;
    smf_mbs_sess_create_mbs_data_forwarding(s);
    return s;
}

static smf_mbs_sess_t *new_session_of_type(const char *type)
{
    return new_session_in(type, area_1_2_3);
}

static smf_mbs_sess_t *new_session(void)
{
    return new_session_of_type("MULTICAST");
}

/* The answer of an MB-UPF to the establishment: accepted, with its SEID and its ingress tunnel address */
static void establishment_answer(smf_mbs_sess_t *s, uint64_t smf_seid, uint8_t cause, uint64_t upf_seid, const char *ingress)
{
    ogs_pfcp_session_establishment_response_t rsp;
    ogs_pfcp_f_seid_t f_seid;
    ogs_pfcp_local_ingress_tunnel_t lit;
    ogs_pfcp_xact_t xact;
    smf_mbs_leg_scope_t scope;

    memset(&rsp, 0, sizeof(rsp));
    memset(&xact, 0, sizeof(xact));
    memset(&f_seid, 0, sizeof(f_seid));
    memset(&lit, 0, sizeof(lit));
    xact.assoc_stream_id = FAKE_STREAM_ID;
    xact.local_seid = smf_seid;

    rsp.cause.presence = 1;
    rsp.cause.u8 = cause;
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

    /* what the PFCP state machine does: the leg of the SEID is in hand while the answer is handled */
    smf_mbs_leg_scope_begin(&scope, s, smf_seid);
    smf_n4mb_handle_session_establishment_response(s, &xact, &rsp);
    smf_mbs_leg_scope_end(&scope);
}

static void deletion_answer(smf_mbs_sess_t *s, uint64_t smf_seid)
{
    ogs_pfcp_session_deletion_response_t rsp;
    ogs_pfcp_xact_t xact;
    smf_mbs_leg_scope_t scope;
    ogs_pool_id_t id = s->id;

    memset(&rsp, 0, sizeof(rsp));
    memset(&xact, 0, sizeof(xact));
    rsp.cause.presence = 1;
    rsp.cause.u8 = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;

    smf_mbs_leg_scope_begin(&scope, s, smf_seid);
    smf_n4mb_handle_session_deletion_response(s, &xact, &rsp);
    smf_mbs_leg_scope_end(&scope);
    (void)id;
}

static int count_in(const char *text, const char *what)
{
    int n = 0;
    const char *p = text;

    while (p && (p = strstr(p, what)) != NULL) {
        n++;
        p += strlen(what);
    }
    return n;
}

static smf_mbs_leg_t *first_leg(smf_mbs_sess_t *s)
{
    return ogs_list_first(&s->leg_list);
}

/*
 * Case 7ba40fb27217, the legs: the MB-UPFs that together serve the MBS service area each have an N4mb session of the session. The MB-UPF
 * that serves TAC 1 and 2 and the one that serves TAC 3 are the two; the one that serves TAC 9 is none of them.
 */
static void test_7ba40fb27217_the_session_has_an_n4mb_session_at_each_mb_upf(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    ogs_pfcp_node_t *own;
    uint64_t own_seid, leg_seid = 0;
    ogs_5gs_tai_t tai;

    nodes_add();
    s = new_session();
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }

    /* the session has its own MB-UPF and one leg: the other of the two that serve the area; the third is no part of it */
    CHECK(smf_mbs_sess_num_n4mb(s) == 2);
    leg = first_leg(s);
    CHECK(leg != NULL);
    if (!leg) goto done;
    own = s->pfcp_node;
    CHECK(own == &nodes[0] || own == &nodes[1]);
    CHECK(leg->pfcp_node != own && (leg->pfcp_node == &nodes[0] || leg->pfcp_node == &nodes[1]));

    /* the tracking areas of the leg are those of its MB-UPF: TAC 1 and 2, or TAC 3 */
    CHECK(leg->num_tai == (leg->pfcp_node == &nodes[0] ? 2 : 1));
    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&tai.plmn_id, 1, 1, 2);
    tai.tac = ogs_uint24_from_string_hexadecimal((char *)"3");
    CHECK((smf_mbs_sess_leg_of_tai(s, &tai) == leg) == (leg->pfcp_node == &nodes[1]));
    tai.tac = ogs_uint24_from_string_hexadecimal((char *)"1");
    CHECK((smf_mbs_sess_leg_of_tai(s, &tai) == leg) == (leg->pfcp_node == &nodes[0]));
    tai.tac = ogs_uint24_from_string_hexadecimal((char *)"9");
    CHECK(smf_mbs_sess_leg_of_tai(s, &tai) == NULL);

    /* the leg has a SEID of its own, which finds the session; the session's own SEID is no leg's */
    own_seid = s->smf_n4mb_seid;
    leg_seid = leg->smf_n4mb_seid;
    CHECK(leg_seid != 0 && leg_seid != own_seid);
    CHECK(smf_mbs_sess_find_by_seid(leg_seid) == s && smf_mbs_sess_find_by_seid(own_seid) == s);
    CHECK(smf_mbs_sess_leg_find_by_seid(s, leg_seid) == leg && smf_mbs_sess_leg_find_by_seid(s, own_seid) == NULL);

    /* with the leg in hand the fields of the session are the leg's, and out again they are the session's */
    smf_mbs_sess_leg_enter(s, leg);
    CHECK(s->smf_n4mb_seid == leg_seid && s->pfcp_node != own && s->leg == leg);
    smf_mbs_sess_leg_leave(s);
    CHECK(s->smf_n4mb_seid == own_seid && s->pfcp_node == own && s->leg == NULL);

    /* a session whose MB-UPF serves the whole area has no leg */
    nodes[0].num_of_tac = 3; nodes[0].tac[2] = 3;
    {
        smf_mbs_sess_t *whole = new_session();

        CHECK(whole != NULL && smf_mbs_sess_num_n4mb(whole) == 1);
        if (whole) smf_mbs_sess_release(whole);
    }
    nodes[0].num_of_tac = 2;

done:
    smf_mbs_sess_release(s);
    CHECK(smf_mbs_sess_find_by_seid(leg_seid) == NULL);
    nodes_remove();
}

/*
 * The N4mb Session Establishment Request goes to every MB-UPF, each with the SMF SEID of its own N4mb session; the consumer of the Create
 * is answered when the last MB-UPF has answered, and is given the ingress tunnel address of each.
 */
static void test_7ba40fb27217_the_create_is_answered_when_every_mb_upf_has_answered(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    ogs_pfcp_node_t *own;
    uint64_t own_seid, leg_seid;
    int i, to_own = -1, to_leg = -1;

    nodes_add();
    s = new_session();
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    leg = first_leg(s);
    CHECK(leg != NULL);
    if (!leg) { smf_mbs_sess_release(s); nodes_remove(); return; }
    own = s->pfcp_node;
    own_seid = s->smf_n4mb_seid;
    leg_seid = leg->smf_n4mb_seid;

    num_sent = 0;
    answer_clear();
    CHECK(smf_5gc_pfcp_n4mb_send_session_establishment_request(s, 0, (ogs_sbi_stream_t *)&fake_stream) == OGS_OK);
    CHECK(num_sent == 2);
    for (i = 0; i < num_sent; i++) {
        CHECK(sent[i].type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE && sent[i].seid == 0);
        if (sent[i].node == own) to_own = i;
        if (sent[i].node == leg->pfcp_node) to_leg = i;
    }
    CHECK(to_own >= 0 && to_leg >= 0);
    if (to_own >= 0 && to_leg >= 0) {
        /* the SEID of the transaction and the CP F-SEID of the body are those of the N4mb session of the MB-UPF */
        CHECK(sent[to_own].local_seid == own_seid && sent[to_own].cp_f_seid == own_seid);
        CHECK(sent[to_leg].local_seid == leg_seid && sent[to_leg].cp_f_seid == leg_seid);
    }
    CHECK(s->est_pending == 2 && s->leg == NULL);

    /* the MB-UPF of the session answers first: the consumer waits for the other */
    establishment_answer(s, own_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x111, "10.20.30.1");
    CHECK(answer.count == 0 && s->est_pending == 1);
    CHECK(s->upf_n4mb_seid == 0x111 && leg->upf_n4mb_seid == 0 && s->leg == NULL);

    /* the other answers: 201 Created, with the ingress tunnel address of both MB-UPFs */
    establishment_answer(s, leg_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x222, "10.20.30.2");
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_CREATED && s->est_pending == 0);
    CHECK(answer.content != NULL && count_in(answer.content, "\"ingressTunAddr\"") == 1);
    CHECK(answer.content != NULL && strstr(answer.content, "10.20.30.1") != NULL && strstr(answer.content, "10.20.30.2") != NULL);
    CHECK(s->leg == NULL && s->upf_n4mb_seid == 0x111 && leg->upf_n4mb_seid == 0x222);
    {
        ogs_sockaddr_t *addrs[SMF_MBS_MAX_UPF_PARTS];

        CHECK(smf_mbs_sess_ingress_tun_addrs(s, addrs, SMF_MBS_MAX_UPF_PARTS) == 2);
    }

    /* the answer of the MB-UPF of the leg first, then the other (the order does not matter) */
    {
        smf_mbs_sess_t *t;

        answer_clear();
        t = new_session();
        CHECK(t != NULL && first_leg(t) != NULL);
        if (t && first_leg(t)) {
            uint64_t t_own = t->smf_n4mb_seid, t_leg = first_leg(t)->smf_n4mb_seid;

            CHECK(smf_5gc_pfcp_n4mb_send_session_establishment_request(t, 0, (ogs_sbi_stream_t *)&fake_stream) == OGS_OK);
            establishment_answer(t, t_leg, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x333, "10.20.30.4");
            CHECK(answer.count == 0);
            establishment_answer(t, t_own, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x444, "10.20.30.3");
            CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
            CHECK(answer.content != NULL && strstr(answer.content, "10.20.30.3") != NULL && strstr(answer.content, "10.20.30.4") != NULL);
            CHECK(t->upf_n4mb_seid == 0x444 && first_leg(t)->upf_n4mb_seid == 0x333);
        }
        if (t) {
            t->upf_n4mb_seid = 0;
            if (first_leg(t)) first_leg(t)->upf_n4mb_seid = 0;
            smf_mbs_sess_release(t);
        }
    }

    s->upf_n4mb_seid = 0;
    leg->upf_n4mb_seid = 0;
    smf_mbs_sess_release(s);
    nodes_remove();
}

/*
 * An MB-UPF that does not accept the request fails the Create: the consumer is told at once, once; the MB-UPF that accepted it is told to
 * delete the session when the last answer is in.
 */
static void test_7ba40fb27217_a_leg_that_fails_the_create(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    uint64_t own_seid, leg_seid;
    ogs_pool_id_t id;

    nodes_add();
    s = new_session();
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    leg = first_leg(s);
    CHECK(leg != NULL);
    if (!leg) { smf_mbs_sess_release(s); nodes_remove(); return; }
    id = s->id;
    own_seid = s->smf_n4mb_seid;
    leg_seid = leg->smf_n4mb_seid;

    num_sent = 0;
    answer_clear();
    CHECK(smf_5gc_pfcp_n4mb_send_session_establishment_request(s, 0, (ogs_sbi_stream_t *)&fake_stream) == OGS_OK);

    /* the MB-UPF of the leg refuses: the consumer is told, and the session is kept for the answer that is due */
    num_sent = 0;
    establishment_answer(s, leg_seid, OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE, 0, "10.20.30.2");
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(smf_mbs_sess_find_by_id(id) == s && num_sent == 0 && s->est_failed);

    /* the other accepts: it is not given to the consumer, and the session it holds is deleted */
    establishment_answer(s, own_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x555, "10.20.30.1");
    CHECK(answer.count == 1);
    CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_DELETION_REQUEST_TYPE && sent[0].seid == 0x555 && sent[0].node == s->pfcp_node);
    CHECK(smf_mbs_sess_find_by_id(id) == s);

    /* its answer releases the session, with the SEID of the leg */
    deletion_answer(s, own_seid);
    CHECK(smf_mbs_sess_find_by_id(id) == NULL && smf_mbs_sess_find_by_seid(leg_seid) == NULL);
    nodes_remove();
}

/*
 * The change of the QoS flows and the Apply Action are the session's: every MB-UPF that holds it is told, each with the SEID that it gave. What
 * is of one MB-UPF only (the answer of the leg, an N3mb DL tunnel) goes to that one.
 */
static void test_7ba40fb27217_a_change_of_the_session_goes_to_every_mb_upf(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    smf_n4mb_modification_t mod;
    smf_mbs_tunnel_change_t tunnel;
    ogs_pfcp_node_t *own;
    int i, found_own = 0, found_leg = 0;

    nodes_add();
    s = new_session();
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    leg = first_leg(s);
    CHECK(leg != NULL);
    if (!leg) { smf_mbs_sess_release(s); nodes_remove(); return; }
    own = s->pfcp_node;

    /* the MB-UPF of the leg has not answered the establishment: there is nothing to modify there */
    s->upf_n4mb_seid = 0x111;
    num_sent = 0;
    CHECK(smf_mbs_sess_send_apply_action(s) == OGS_OK);
    CHECK(num_sent == 1 && sent[0].node == own && sent[0].seid == 0x111 && sent[0].type == OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);

    /* both hold the session: the Apply Action goes to both, with the SEID of each */
    leg->upf_n4mb_seid = 0x222;
    num_sent = 0;
    CHECK(smf_mbs_sess_send_apply_action(s) == OGS_OK);
    CHECK(num_sent == 2 && s->leg == NULL && s->upf_n4mb_seid == 0x111 && leg->upf_n4mb_seid == 0x222);
    for (i = 0; i < num_sent; i++) {
        if (sent[i].node == own && sent[i].seid == 0x111 && sent[i].local_seid == s->smf_n4mb_seid) found_own++;
        if (sent[i].node == leg->pfcp_node && sent[i].seid == 0x222 && sent[i].local_seid == leg->smf_n4mb_seid) found_leg++;
    }
    CHECK(found_own == 1 && found_leg == 1);

    /* with the leg in hand (the answer of its MB-UPF) it is the leg's MB-UPF alone */
    {
        smf_mbs_leg_scope_t scope;

        smf_mbs_leg_scope_begin(&scope, s, leg->smf_n4mb_seid);
        num_sent = 0;
        CHECK(smf_mbs_sess_send_apply_action(s) == OGS_OK);
        smf_mbs_leg_scope_end(&scope);
        CHECK(num_sent == 1 && sent[0].node == leg->pfcp_node && sent[0].seid == 0x222 && s->leg == NULL);
    }

    /* an N3mb DL tunnel goes to the MB-UPF in hand, not to both */
    memset(&mod, 0, sizeof(mod));
    memset(&tunnel, 0, sizeof(tunnel));
    tunnel.has_remove = true;
    tunnel.remove_id = 1;
    mod.tunnel = &tunnel;
    num_sent = 0;
    CHECK(smf_5gc_pfcp_n4mb_send_session_modification_request(s, &mod) == OGS_OK);
    CHECK(num_sent == 1 && sent[0].node == own);

    s->upf_n4mb_seid = 0;
    leg->upf_n4mb_seid = 0;
    smf_mbs_sess_release(s);
    nodes_remove();
}

/*
 * The session is deleted at every MB-UPF that holds one, and released when the last answer is in.
 */
static void test_7ba40fb27217_the_session_is_deleted_at_every_mb_upf(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    ogs_pool_id_t id;
    uint64_t own_seid, leg_seid;
    int i, found_own = 0, found_leg = 0;

    nodes_add();
    s = new_session();
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    leg = first_leg(s);
    CHECK(leg != NULL);
    if (!leg) { smf_mbs_sess_release(s); nodes_remove(); return; }
    id = s->id;
    own_seid = s->smf_n4mb_seid;
    leg_seid = leg->smf_n4mb_seid;
    s->upf_n4mb_seid = 0x111;
    leg->upf_n4mb_seid = 0x222;

    num_sent = 0;
    CHECK(smf_5gc_pfcp_n4mb_send_session_deletion_request(s) == OGS_OK);
    CHECK(num_sent == 2 && s->del_pending == 2);
    for (i = 0; i < num_sent; i++) {
        CHECK(sent[i].type == OGS_PFCP_SESSION_DELETION_REQUEST_TYPE);
        if (sent[i].seid == 0x111 && sent[i].local_seid == own_seid) found_own++;
        if (sent[i].seid == 0x222 && sent[i].local_seid == leg_seid) found_leg++;
    }
    CHECK(found_own == 1 && found_leg == 1);

    /* the first answer leaves the session, the last releases it */
    deletion_answer(s, leg_seid);
    CHECK(smf_mbs_sess_find_by_id(id) == s && s->del_pending == 1 && s->leg == NULL);
    deletion_answer(s, own_seid);
    CHECK(smf_mbs_sess_find_by_id(id) == NULL);
    CHECK(smf_mbs_sess_find_by_seid(own_seid) == NULL && smf_mbs_sess_find_by_seid(leg_seid) == NULL);
    nodes_remove();
}

/*
 * The TMGI of an MBS session expires while its Create is under way: the MB-UPFs have not answered the N4mb Session Establishment Requests,
 * so the session has no UP F-SEID at them yet. The release waits for the answers and then deletes the session at each MB-UPF with the SEID
 * that it gave; a deletion with SEID 0 is never sent.
 *
 * TS 29.244 V19.6.0 clause 7.5.6: “The PFCP Header for Session Related Messages shall contain the F-SEID identifying the PFCP session (see clause 6.3.4.2).”
 */
static void test_a_tmgi_expiry_during_the_create_waits_for_the_up_f_seids(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    ogs_pool_id_t id;
    uint64_t own_seid, leg_seid;
    int i, found_own = 0, found_leg = 0, deletions_with_seid_0 = 0;

    nodes_add();
    s = new_session();
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    leg = first_leg(s);
    CHECK(leg != NULL);
    if (!leg) { smf_mbs_sess_release(s); nodes_remove(); return; }
    id = s->id;
    own_seid = s->smf_n4mb_seid;
    leg_seid = leg->smf_n4mb_seid;

    num_sent = 0;
    answer_clear();
    CHECK(smf_5gc_pfcp_n4mb_send_session_establishment_request(s, 0, (ogs_sbi_stream_t *)&fake_stream) == OGS_OK);
    CHECK(num_sent == 2);

    /* the TMGI expires before any MB-UPF has answered: nothing is sent, the session is not released */
    ogs_free(s->tmgi->expiration_time);
    s->tmgi->expiration_time = ogs_strdup("2020-01-01T00:00:00Z");
    num_sent = 0;
    smf_tmgi_expiry_expired();
    for (i = 0; i < num_sent; i++)
        if (sent[i].type == OGS_PFCP_SESSION_DELETION_REQUEST_TYPE && sent[i].seid == 0)
            deletions_with_seid_0++;
    CHECK(deletions_with_seid_0 == 0);
    CHECK(num_sent == 0 && smf_mbs_sess_find_by_id(id) == s && !s->release_triggered);
    CHECK(smf_tmgi_expiry_scheduled());

    /* one MB-UPF has answered, the other has not: still waiting */
    establishment_answer(s, own_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x111, "10.20.30.1");
    num_sent = 0;
    smf_tmgi_expiry_expired();
    CHECK(num_sent == 0 && smf_mbs_sess_find_by_id(id) == s && !s->release_triggered);

    /* both have answered: the consumer has its answer, and the next expiry releases the session at both with their SEIDs */
    establishment_answer(s, leg_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x222, "10.20.30.2");
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    num_sent = 0;
    smf_tmgi_expiry_expired();
    CHECK(s->release_triggered && num_sent == 2 && s->del_pending == 2);
    for (i = 0; i < num_sent; i++) {
        CHECK(sent[i].type == OGS_PFCP_SESSION_DELETION_REQUEST_TYPE);
        if (sent[i].seid == 0x111 && sent[i].local_seid == own_seid) found_own++;
        if (sent[i].seid == 0x222 && sent[i].local_seid == leg_seid) found_leg++;
    }
    CHECK(found_own == 1 && found_leg == 1);

    deletion_answer(s, leg_seid);
    deletion_answer(s, own_seid);
    CHECK(smf_mbs_sess_find_by_id(id) == NULL);
    nodes_remove();
}

/*
 * No N4mb Session Deletion Request goes to an MB-UPF that has not given a UP F-SEID: the session of an MB-UPF that has not answered its
 * establishment is left out, and the one that has answered is deleted with its SEID.
 *
 * TS 29.244 V19.6.0 clause 6.3.4.2: “send a PFCP Session Deletion Request with the F-SEID identifying the PFCP session.”
 */
static void test_no_deletion_goes_to_an_mb_upf_without_up_f_seid(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    uint64_t leg_seid;
    int i;

    nodes_add();
    s = new_session();
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    leg = first_leg(s);
    CHECK(leg != NULL);
    if (!leg) { smf_mbs_sess_release(s); nodes_remove(); return; }
    leg_seid = leg->smf_n4mb_seid;

    /* the session's own MB-UPF has not answered, the leg's has */
    s->upf_n4mb_seid = 0;
    leg->upf_n4mb_seid = 0x222;
    num_sent = 0;
    CHECK(smf_5gc_pfcp_n4mb_send_session_deletion_request(s) == OGS_OK);
    CHECK(num_sent == 1 && s->del_pending == 1);
    for (i = 0; i < num_sent; i++)
        CHECK(sent[i].type == OGS_PFCP_SESSION_DELETION_REQUEST_TYPE && sent[i].seid == 0x222 && sent[i].local_seid == leg_seid);

    /* neither has: nothing is sent, and the caller is told */
    leg->upf_n4mb_seid = 0;
    num_sent = 0;
    CHECK(smf_5gc_pfcp_n4mb_send_session_deletion_request(s) == OGS_ERROR);
    CHECK(num_sent == 0 && s->del_pending == 0);

    smf_mbs_sess_release(s);
    nodes_remove();
}

/*
 * The MBS Session Information Request Transfer that an AMF is given is of the MB-UPF that serves the TAI the AMF was discovered for: the low
 * layer SSM of that MB-UPF.
 * TS 29.571 V19.8.0 Table 5.9.4.6-1: "an AMF in an AMF set shall receive only one MBS Session Information Request Transfer for an MBS session in the MBS Session Context Create/Update Request message".
 */
static void test_7ba40fb27217_an_amf_is_given_the_transfer_of_the_mb_upf_of_its_tracking_area(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    smf_mbs_amf_t amf;
    ogs_sbi_request_t *request;
    ogs_5gs_tai_t tai;

    nodes_add();
    s = new_session_of_type("BROADCAST");
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    leg = first_leg(s);
    CHECK(leg != NULL);
    if (!leg) { smf_mbs_sess_release(s); nodes_remove(); return; }

    /* the low layer SSM that each MB-UPF gave: 239.1.1.1 the session's own, 239.2.2.2 the leg's */
    s->ll_ssm.dest_ip_addr.ipv4 = 1; s->ll_ssm.dest_ip_addr.len = 4; s->ll_ssm.dest_ip_addr.addr = inet_addr("239.1.1.1");
    s->ll_ssm.src_ip_addr.ipv4 = 1; s->ll_ssm.src_ip_addr.len = 4; s->ll_ssm.src_ip_addr.addr = inet_addr("10.1.1.1");
    leg->ll_ssm.dest_ip_addr.ipv4 = 1; leg->ll_ssm.dest_ip_addr.len = 4; leg->ll_ssm.dest_ip_addr.addr = inet_addr("239.2.2.2");
    leg->ll_ssm.src_ip_addr.ipv4 = 1; leg->ll_ssm.src_ip_addr.len = 4; leg->ll_ssm.src_ip_addr.addr = inet_addr("10.2.2.2");

    memset(&amf, 0, sizeof(amf));
    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&tai.plmn_id, 1, 1, 2);
    amf.has_tai = true;

    /* an AMF discovered for a TAI of the leg: the leg's address, and the session's own is not in the transfer */
    tai.tac = leg->tai[0].tac;
    amf.tai = tai;
    num_ips = 0;
    request = smf_namf_build_mbs_broadcast_context_create_request(s, &amf);
    CHECK(request != NULL && s->leg == NULL);
    if (request) ogs_sbi_request_free(request);
    {
        int i, own = 0, other = 0;

        for (i = 0; i < num_ips; i++) {
            if (ips[i] == inet_addr("239.2.2.2")) other++;
            if (ips[i] == inet_addr("239.1.1.1")) own++;
        }
        CHECK(other >= 1 && own == 0);
    }

    /* an AMF discovered for a TAI of the session's own MB-UPF, and one without a TAI: the session's own */
    {
        const ogs_5gs_tai_t *own_tai = NULL;
        ogs_5gs_tai_t t = tai;
        int i;

        /* the TAC 1 to 3 that the leg does not serve */
        for (i = 1; i <= 3 && !own_tai; i++) {
            t.tac = ogs_uint24_from_string_hexadecimal((char *)(i == 1 ? "1" : i == 2 ? "2" : "3"));
            if (smf_mbs_sess_leg_of_tai(s, &t) == NULL)
                own_tai = &t;
        }
        CHECK(own_tai != NULL);
        if (own_tai) {
            amf.tai = *own_tai;
            num_ips = 0;
            request = smf_namf_build_mbs_broadcast_context_create_request(s, &amf);
            CHECK(request != NULL);
            if (request) ogs_sbi_request_free(request);
            for (i = 0; i < num_ips; i++)
                CHECK(ips[i] != inet_addr("239.2.2.2"));
            CHECK(num_ips >= 1);
        }
    }
    num_ips = 0;
    request = smf_namf_build_mbs_broadcast_context_create_request(s, NULL);
    CHECK(request != NULL);
    if (request) ogs_sbi_request_free(request);
    CHECK(num_ips >= 1 && ips[0] != inet_addr("239.2.2.2"));

    smf_mbs_sess_release(s);
    nodes_remove();
}

/* The N2 containers of an NG-RAN node in the answer of an AMF: the MBS Session Setup or Modification Response Transfer with a shared
 * unicast tunnel (TS 38.413 V19.1.0, clause 9.3.5.5), and the Failure Transfer (clause 9.3.5.6) */
static const char *ran_text_a = "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000001\"}}";
static const char *ran_text_b = "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000002\"}}";
static const char *ran_text_c = "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000003\"}}";
static const char *ran_text_d = "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000004\"}}";

static ogs_pkbuf_t *encode_response_transfer(const char *addr, uint32_t teid)
{
    NGAP_MBSSessionSetupOrModResponseTransfer_t transfer;
    NGAP_MBS_SessionTNLInfoNGRAN_t *tnl = CALLOC(1, sizeof(*tnl));
    NGAP_UPTransportLayerInformation_t *up = CALLOC(1, sizeof(*up));
    NGAP_GTPTunnel_t *gtp = CALLOC(1, sizeof(*gtp));
    ogs_ip_t ip;
    struct in_addr a4;

    memset(&transfer, 0, sizeof(transfer));
    memset(&ip, 0, sizeof(ip));
    inet_pton(AF_INET, addr, &a4);
    ip.ipv4 = 1;
    ip.addr = a4.s_addr;
    ip.len = OGS_IPV4_LEN;
    ogs_asn_ip_to_BIT_STRING(&ip, &gtp->transportLayerAddress);
    ogs_asn_uint32_to_OCTET_STRING(teid, &gtp->gTP_TEID);
    up->present = NGAP_UPTransportLayerInformation_PR_gTPTunnel;
    up->choice.gTPTunnel = gtp;
    tnl->present = NGAP_MBS_SessionTNLInfoNGRAN_PR_locationindependent;
    tnl->choice.locationindependent = up;
    transfer.mBS_SessionTNLInfoNGRAN = tnl;
    /* the encoder frees what it encoded */
    return ogs_asn_encode(&asn_DEF_NGAP_MBSSessionSetupOrModResponseTransfer, &transfer);
}

static ogs_pkbuf_t *encode_failure_transfer(void)
{
    NGAP_MBSSessionSetupOrModFailureTransfer_t transfer;

    memset(&transfer, 0, sizeof(transfer));
    transfer.cause = CALLOC(1, sizeof(*transfer.cause));
    transfer.cause->present = NGAP_Cause_PR_radioNetwork;
    transfer.cause->choice.radioNetwork = NGAP_CauseRadioNetwork_unspecified;
    return ogs_asn_encode(&asn_DEF_NGAP_MBSSessionSetupOrModFailureTransfer, &transfer);
}

/* The AMF \p amf answers with the container of the NG-RAN node \p ran_text: its tunnel (\p addr not NULL) or its failure. Returns the
 * number of tunnel changes the MB-SMF took from it, which are in \p changes. */
static int ngran_answers(smf_mbs_sess_t *s, smf_mbs_amf_t *amf, const char *ran_text, const char *addr, uint32_t teid,
        smf_mbs_tunnel_changes_t *changes)
{
    ogs_sbi_message_t message;
    OpenAPI_list_t *list = OpenAPI_list_create();
    OpenAPI_lnode_t *node;
    cJSON *json = cJSON_Parse(ran_text);
    OpenAPI_global_ran_node_id_t *ran = OpenAPI_global_ran_node_id_parseFromJSON(json);
    int n;

    cJSON_Delete(json);
    memset(&message, 0, sizeof(message));
    message.part[0].pkbuf = addr ? encode_response_transfer(addr, teid) : encode_failure_transfer();
    message.part[0].content_id = (char *)"n2-x";
    message.num_of_part = 1;
    OpenAPI_list_add(list, OpenAPI_n2_mbs_sm_info_create(
            addr ? OpenAPI_ngap_ie_type_MBS_SES_RSP : OpenAPI_ngap_ie_type_MBS_SES_FAIL,
            OpenAPI_ref_to_binary_data_create(ogs_strdup("n2-x")), ran));
    n = smf_mbs_sess_take_amf_answer(s, amf, OpenAPI_operation_status_NULL, list, &message, changes);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);
    ogs_pkbuf_free(message.part[0].pkbuf);
    return n;
}

/* The AMF \p amf answers with the release of the MBS session by the NG-RAN node \p ran_text: the tunnel of the node goes. Returns the
 * number of tunnel changes the MB-SMF took from it, which are in \p changes. */
static int ngran_releases(smf_mbs_sess_t *s, smf_mbs_amf_t *amf, const char *ran_text, smf_mbs_tunnel_changes_t *changes)
{
    ogs_sbi_message_t message;
    OpenAPI_list_t *list = OpenAPI_list_create();
    OpenAPI_lnode_t *node;
    cJSON *json = cJSON_Parse(ran_text);
    OpenAPI_global_ran_node_id_t *ran = OpenAPI_global_ran_node_id_parseFromJSON(json);
    int n;

    cJSON_Delete(json);
    memset(&message, 0, sizeof(message));
    OpenAPI_list_add(list, OpenAPI_n2_mbs_sm_info_create(OpenAPI_ngap_ie_type_MBS_SES_REL_RSP, NULL, ran));
    n = smf_mbs_sess_take_amf_answer(s, amf, OpenAPI_operation_status_NULL, list, &message, changes);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);
    return n;
}

/* An AMF entry that was discovered for \p tac of the MBS service area */
static void amf_for_tac(smf_mbs_amf_t *amf, uint32_t id, const char *tac)
{
    memset(amf, 0, sizeof(*amf));
    amf->id = id;
    amf->has_tai = true;
    ogs_plmn_id_build(&amf->tai.plmn_id, 1, 1, 2);
    amf->tai.tac = ogs_uint24_from_string_hexadecimal((char *)tac);
}

/* The TAC of the service area (1, 2 or 3) that the MB-UPF of the session itself serves (\p own) or that the leg serves */
static const char *tac_served_by(smf_mbs_sess_t *s, bool own)
{
    static const char *tacs[3] = { "1", "2", "3" };
    int i;

    for (i = 0; i < 3; i++) {
        ogs_5gs_tai_t t;

        memset(&t, 0, sizeof(t));
        ogs_plmn_id_build(&t.plmn_id, 1, 1, 2);
        t.tac = ogs_uint24_from_string_hexadecimal((char *)tacs[i]);
        if ((smf_mbs_sess_leg_of_tai(s, &t) == NULL) == own)
            return tacs[i];
    }
    return NULL;
}

/*
 * Case 7ba40fb27217, the N3mb DL tunnels of the legs: an NG-RAN node that gives its DL tunnel through an AMF has it given to the MB-UPF that
 * serves the AMF, with the Apply Action of the FAR of that MB-UPF's PFCP session, which the other MB-UPFs do not share.
 * TS 29.571 V19.8.0 Table 5.9.4.6-1: "an AMF in an AMF set shall receive only one MBS Session Information Request Transfer for an MBS session in the MBS Session Context Create/Update Request message".
 * TS 29.244 V19.6.0 clause 5.34.2.2: “the MB-SMF shall send a PFCP Session Modification Request to change the FAR by setting the Apply Action to "MBSU", together with one or more Add MBS Unicast Parameters to instruct the MB-UPF to forward and replicate MBS Session data towards the one or more GTP-U DL tunnels terminating at the NG-RAN(s) and/or PSA UPF(s).”
 */
static void test_7ba40fb27217_the_dl_tunnel_of_an_ng_ran_goes_to_the_mb_upf_of_its_amf(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    smf_mbs_amf_t amf_own, amf_leg;
    smf_mbs_tunnel_changes_t ch;
    ogs_pfcp_node_t *own;
    const char *own_tac, *leg_tac;
    int i, found_own = 0, found_leg = 0;

    nodes_add();
    s = new_session_of_type("BROADCAST");
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    leg = first_leg(s);
    CHECK(leg != NULL);
    if (!leg) { smf_mbs_sess_release(s); nodes_remove(); return; }
    own = s->pfcp_node;
    own_tac = tac_served_by(s, true);
    leg_tac = tac_served_by(s, false);
    CHECK(own_tac && leg_tac);
    if (!own_tac || !leg_tac) { smf_mbs_sess_release(s); nodes_remove(); return; }
    amf_for_tac(&amf_own, 1, own_tac);
    amf_for_tac(&amf_leg, 2, leg_tac);

    /* both MB-UPFs hold the N4mb session and gave no low layer SSM: the FARs of each drop until a tunnel is given */
    s->upf_n4mb_seid = 0x111;
    leg->upf_n4mb_seid = 0x222;
    CHECK(smf_mbs_sess_drop_until_dl_tunnels(s));
    smf_mbs_sess_leg_enter(s, leg);
    CHECK(smf_mbs_sess_drop_until_dl_tunnels(s));
    smf_mbs_sess_leg_leave(s);

    /* the NG-RAN of the AMF of the session's own MB-UPF: the tunnel goes to that MB-UPF, with the Apply Action MBSU */
    num_sent = 0;
    CHECK(ngran_answers(s, &amf_own, ran_text_a, "10.50.0.1", 0xa1, &ch) == 1 && ch.count == 1 && ch.change[0].has_add);
    CHECK(smf_mbs_sess_send_tunnel_changes(s, &ch) == 0);
    CHECK(num_sent == 1 && sent[0].node == own && sent[0].seid == 0x111 && sent[0].added == 1);
    CHECK(sent[0].has_apply_action && sent[0].apply_action == OGS_PFCP_APPLY_ACTION_MBSU);

    /* the NG-RAN of the AMF of the leg: to the leg's MB-UPF, whose FAR still drops, so it is set to MBSU there */
    num_sent = 0;
    CHECK(ngran_answers(s, &amf_leg, ran_text_b, "10.50.0.2", 0xb1, &ch) == 1 && ch.count == 1 && ch.change[0].has_add);
    CHECK(smf_mbs_sess_send_tunnel_changes(s, &ch) == 0);
    CHECK(num_sent == 1 && sent[0].node == leg->pfcp_node && sent[0].seid == 0x222 && sent[0].added == 1);
    CHECK(sent[0].has_apply_action && sent[0].apply_action == OGS_PFCP_APPLY_ACTION_MBSU);
    CHECK(s->leg == NULL && s->upf_n4mb_seid == 0x111);

    /* a second NG-RAN of the leg's AMF: the tunnel is added, the Apply Action is MBSU there already */
    num_sent = 0;
    CHECK(ngran_answers(s, &amf_leg, ran_text_c, "10.50.0.3", 0xc1, &ch) == 1);
    CHECK(smf_mbs_sess_send_tunnel_changes(s, &ch) == 0);
    CHECK(num_sent == 1 && sent[0].node == leg->pfcp_node && sent[0].added == 1 && !sent[0].has_apply_action);

    /* a node that fails to modify its session has it as it was: its tunnel stays (TS 38.413 V19.4.0 clause 8.17.2.3: "If the NG-RAN node
     * fails to update any requested modification, the NG-RAN node shall send the BROADCAST SESSION MODIFICATION FAILURE message.") */
    CHECK(ngran_answers(s, &amf_leg, ran_text_b, NULL, 0, &ch) == 0 && ch.count == 0);

    /* both NG-RAN nodes of the leg are gone: the FAR of the leg drops (no tunnel of it is left, and it has no low layer SSM), the other
     * MB-UPF keeps the tunnel it has */
    CHECK(ngran_releases(s, &amf_leg, ran_text_b, &ch) == 1);
    CHECK(smf_mbs_sess_send_tunnel_changes(s, &ch) == 0);
    num_sent = 0;
    CHECK(ngran_releases(s, &amf_leg, ran_text_c, &ch) == 1 && ch.count == 1 && ch.change[0].has_remove);
    CHECK(smf_mbs_sess_send_tunnel_changes(s, &ch) == 0);
    CHECK(num_sent == 1 && sent[0].node == leg->pfcp_node && sent[0].seid == 0x222 && sent[0].removed == 1);
    CHECK(sent[0].has_apply_action && sent[0].apply_action == OGS_PFCP_APPLY_ACTION_DROP);

    /* the Apply Action that each MB-UPF is told in its turn is its own: MBSU at the session's, DROP at the leg's */
    num_sent = 0;
    CHECK(smf_mbs_sess_send_apply_action(s) == OGS_OK);
    CHECK(num_sent == 2);
    for (i = 0; i < num_sent; i++) {
        CHECK(sent[i].has_apply_action);
        if (sent[i].node == own && sent[i].apply_action == OGS_PFCP_APPLY_ACTION_MBSU) found_own++;
        if (sent[i].node == leg->pfcp_node && sent[i].apply_action == OGS_PFCP_APPLY_ACTION_DROP) found_leg++;
    }
    CHECK(found_own == 1 && found_leg == 1);

    /* an NG-RAN node that comes under the AMF of the other MB-UPF: its tunnel is given to that MB-UPF and taken from the first */
    CHECK(ngran_answers(s, &amf_leg, ran_text_c, "10.50.0.3", 0xc1, &ch) == 1);
    CHECK(smf_mbs_sess_send_tunnel_changes(s, &ch) == 0);
    num_sent = 0;
    CHECK(ngran_answers(s, &amf_own, ran_text_c, "10.50.0.3", 0xc1, &ch) == 1 && ch.count == 2);
    CHECK(smf_mbs_sess_send_tunnel_changes(s, &ch) == 0 && num_sent == 2);
    for (i = 0, found_own = found_leg = 0; i < num_sent; i++) {
        if (sent[i].node == own && sent[i].added == 1 && sent[i].removed == 0)
            found_own++;
        if (sent[i].node == leg->pfcp_node && sent[i].removed == 1 && sent[i].added == 0 && sent[i].has_apply_action &&
                sent[i].apply_action == OGS_PFCP_APPLY_ACTION_DROP)
            found_leg++;
    }
    CHECK(found_own == 1 && found_leg == 1);

    /*
     * The PFCP session of the leg's MB-UPF is being restored: the changes for it wait, the other MB-UPF is told of its own.
     * TS 23.527 V19.5.0 clause 8.2.2: "the MB-SMF may start restoring the PFCP sessions of the affected MBS sessions in the MB-UPF".
     */
    leg->restoring = true;
    num_sent = 0;
    CHECK(ngran_answers(s, &amf_leg, ran_text_b, "10.50.0.2", 0xb2, &ch) == 1);
    CHECK(smf_mbs_sess_send_tunnel_changes(s, &ch) == 0);
    CHECK(num_sent == 0 && leg->deferred_tunnel_changes.count == 1 && leg->deferred_tunnel_changes.change[0].has_add);
    CHECK(smf_mbs_sess_restoring_any(s) && !s->restoring && s->deferred_tunnel_changes.count == 0);
    CHECK(ngran_answers(s, &amf_own, ran_text_c, "10.50.0.3", 0xc2, &ch) == 1);
    CHECK(smf_mbs_sess_send_tunnel_changes(s, &ch) == 0);
    CHECK(num_sent == 1 && sent[0].node == own && sent[0].added == 1 && s->deferred_tunnel_changes.count == 0);
    leg->restoring = false;
    CHECK(!smf_mbs_sess_restoring_any(s));

    smf_mbs_sess_release(s);
    nodes_remove();
}

/* The answer of an MB-UPF to the establishment of the restoration of a PFCP session (the PFCP state machine hands it over with the leg
 * of the SEID in hand) */
static void restoration_answer(smf_mbs_sess_t *s, uint64_t smf_seid, uint8_t cause, uint64_t upf_seid)
{
    ogs_pfcp_session_establishment_response_t rsp;
    ogs_pfcp_f_seid_t f_seid;
    ogs_pfcp_xact_t xact;
    smf_mbs_leg_scope_t scope;

    memset(&rsp, 0, sizeof(rsp));
    memset(&xact, 0, sizeof(xact));
    memset(&f_seid, 0, sizeof(f_seid));
    xact.local_seid = smf_seid;
    rsp.cause.presence = 1;
    rsp.cause.u8 = cause;
    f_seid.ipv4 = 1;
    f_seid.seid = htobe64(upf_seid);
    f_seid.addr = inet_addr("127.0.9.9");
    rsp.up_f_seid.presence = 1;
    rsp.up_f_seid.data = &f_seid;
    rsp.up_f_seid.len = 1 + 8 + 4;

    smf_mbs_leg_scope_begin(&scope, s, smf_seid);
    if (s->restoring || s->relocating)
        smf_n4mb_handle_session_restoration_response(s, &xact, &rsp);
    smf_mbs_leg_scope_end(&scope);
}

/* A broadcast session with the MB-UPFs of two nodes (the session's own and one leg) whose NG-RAN nodes A (of the session's own MB-UPF)
 * and B (of the leg) gave their tunnels through their AMFs, which hold a context of the session */
typedef struct two_upfs_s {
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    ogs_pfcp_node_t *own;
    uint64_t own_seid, leg_seid;
    smf_mbs_amf_t *amf_own, *amf_leg;
} two_upfs_t;

static bool two_upfs_setup(two_upfs_t *t)
{
    smf_mbs_tunnel_changes_t ch;
    const char *own_tac, *leg_tac;

    memset(t, 0, sizeof(*t));
    t->s = new_session_of_type("BROADCAST");
    CHECK(t->s != NULL);
    if (!t->s)
        return false;
    t->leg = first_leg(t->s);
    CHECK(t->leg != NULL);
    own_tac = tac_served_by(t->s, true);
    leg_tac = tac_served_by(t->s, false);
    if (!t->leg || !own_tac || !leg_tac) {
        smf_mbs_sess_release(t->s);
        return false;
    }
    t->own = t->s->pfcp_node;
    t->own_seid = t->s->smf_n4mb_seid;
    t->leg_seid = t->leg->smf_n4mb_seid;
    t->s->upf_n4mb_seid = 0x111;
    t->leg->upf_n4mb_seid = 0x222;

    t->amf_own = smf_mbs_sess_amf_add(t->s);
    t->amf_own->mbs_context_ref = ogs_strdup("ctx-own");
    t->amf_own->has_tai = true;
    ogs_plmn_id_build(&t->amf_own->tai.plmn_id, 1, 1, 2);
    t->amf_own->tai.tac = ogs_uint24_from_string_hexadecimal((char *)own_tac);
    t->amf_leg = smf_mbs_sess_amf_add(t->s);
    t->amf_leg->mbs_context_ref = ogs_strdup("ctx-leg");
    t->amf_leg->has_tai = true;
    ogs_plmn_id_build(&t->amf_leg->tai.plmn_id, 1, 1, 2);
    t->amf_leg->tai.tac = ogs_uint24_from_string_hexadecimal((char *)leg_tac);

    CHECK(smf_mbs_sess_drop_until_dl_tunnels(t->s));
    smf_mbs_sess_leg_enter(t->s, t->leg);
    CHECK(smf_mbs_sess_drop_until_dl_tunnels(t->s));
    smf_mbs_sess_leg_leave(t->s);
    ngran_answers(t->s, t->amf_own, ran_text_a, "10.50.0.1", 0xa1, &ch);
    smf_mbs_sess_send_tunnel_changes(t->s, &ch);
    ngran_answers(t->s, t->amf_leg, ran_text_b, "10.50.0.2", 0xb1, &ch);
    smf_mbs_sess_send_tunnel_changes(t->s, &ch);
    return true;
}

static uint16_t tunnel_id_at(smf_mbs_sess_t *s, int mb_upf)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL;

    ogs_list_for_each(&s->dl_tunnel_list, tunnel)
        if (tunnel->mb_upf == mb_upf)
            return tunnel->unicast_params_id;
    return 0;
}

/*
 * Case 7ba40fb27217, the restoration of a leg: the MB-UPF of a leg restarts. Its PFCP session is restored there, with the DL tunnels that
 * its NG-RAN nodes gave, and the MB-UPF of the session's own is left alone; the changes that come while the restoration is pending wait.
 * TS 23.527 V19.5.0 clause 8.2.2: “Immediately after the re-establishment of a PFCP association between the MB-SMF and the MB-UPF, the MB-SMF may start restoring the PFCP sessions of the affected MBS sessions in the MB-UPF”.
 */
static void test_7ba40fb27217_the_pfcp_session_of_a_leg_is_restored_after_the_restart_of_its_mb_upf(void)
{
    two_upfs_t t;
    smf_mbs_tunnel_changes_t ch;
    ogs_pfcp_node_t *own_node;

    nodes_add();
    if (!two_upfs_setup(&t)) { nodes_remove(); return; }
    own_node = t.own;

    /* the restart of the leg's MB-UPF: its N4mb session alone is restored, with the SEID of the SMF it has and the tunnel of NG-RAN B */
    num_sent = 0;
    CHECK(smf_mbs_node_restarted(t.leg->pfcp_node) == 1);
    CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE && sent[0].node == t.leg->pfcp_node);
    CHECK(sent[0].seid == 0 && sent[0].local_seid == t.leg_seid && sent[0].cp_f_seid == t.leg_seid);
    CHECK(sent[0].added == 1 && sent[0].added_id == tunnel_id_at(t.s, 1) && sent[0].has_apply_action &&
            sent[0].apply_action == OGS_PFCP_APPLY_ACTION_MBSU);
    CHECK(t.leg->restoring && !t.leg->relocating && !t.s->restoring && !t.s->relocating && t.s->leg == NULL);
    CHECK(t.leg->upf_n4mb_seid == 0 && t.s->upf_n4mb_seid == 0x111 && smf_mbs_sess_restoring_any(t.s));

    /* a tunnel of the leg's MB-UPF waits for it, one of the session's own is sent at once */
    num_sent = 0;
    CHECK(ngran_answers(t.s, t.amf_leg, ran_text_c, "10.50.0.3", 0xc1, &ch) == 1);
    CHECK(smf_mbs_sess_send_tunnel_changes(t.s, &ch) == 0 && num_sent == 0 && t.leg->deferred_tunnel_changes.count == 1);
    CHECK(ngran_answers(t.s, t.amf_own, ran_text_d, "10.50.0.4", 0xd1, &ch) == 1);
    CHECK(smf_mbs_sess_send_tunnel_changes(t.s, &ch) == 0 && num_sent == 1 && sent[0].node == own_node && sent[0].seid == 0x111);

    /* the answer: the session is restored, and the change that waited is given to that MB-UPF with its new SEID */
    num_sent = 0;
    restoration_answer(t.s, t.leg_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x333);
    CHECK(!t.leg->restoring && !smf_mbs_sess_restoring_any(t.s) && t.leg->upf_n4mb_seid == 0x333 && t.s->upf_n4mb_seid == 0x111);
    CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE && sent[0].node == t.leg->pfcp_node &&
            sent[0].seid == 0x333 && sent[0].added == 1);
    CHECK(t.leg->deferred_tunnel_changes.count == 0 && t.s->leg == NULL);

    /* the restart of the session's own MB-UPF: that one alone */
    num_sent = 0;
    CHECK(smf_mbs_node_restarted(own_node) == 1);
    CHECK(num_sent == 1 && sent[0].node == own_node && sent[0].local_seid == t.own_seid && t.s->restoring && !t.leg->restoring);
    restoration_answer(t.s, t.own_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x444);
    CHECK(!t.s->restoring && t.s->upf_n4mb_seid == 0x444 && t.leg->upf_n4mb_seid == 0x333);

    smf_mbs_sess_release(t.s);
    nodes_remove();
}

/*
 * Case 7ba40fb27217, the restoration of a leg: the MB-UPF of a leg fails without restart. The PFCP session is established at an alternative
 * MB-UPF that serves the tracking areas of the leg (and not at the MB-UPF of the session's own, nor one that serves none of the area), and
 * the session's own MB-UPF is left alone.
 * TS 23.527 V19.5.0 clause 8.2.3: “Upon detecting that an MB-UPF fails without restart, the MB-SMF may restore the MBS sessions that were served by the failed MB-UPF by selecting an alternative MB-UPF and by restoring the PFCP sessions of the MBS sessions in the alternative MB-UPF”.
 */
static void test_7ba40fb27217_the_pfcp_session_of_a_leg_goes_to_an_alternative_mb_upf_when_its_mb_upf_fails(void)
{
    two_upfs_t t;
    ogs_pfcp_node_t *failed, *own_node;
    int i;

    nodes_add();
    if (!two_upfs_setup(&t)) { nodes_remove(); return; }
    failed = t.leg->pfcp_node;
    own_node = t.own;

    /* the fourth MB-UPF serves the tracking areas of the leg, the third (which is before it) serves none of the area */
    nodes[3].num_of_tac = failed->num_of_tac;
    for (i = 0; i < failed->num_of_tac; i++)
        nodes[3].tac[i] = failed->tac[i];
    t.s->ll_ssm.dest_ip_addr.ipv4 = 1; t.s->ll_ssm.dest_ip_addr.len = 4; t.s->ll_ssm.dest_ip_addr.addr = inet_addr("239.1.1.1");
    t.leg->ll_ssm.dest_ip_addr.ipv4 = 1; t.leg->ll_ssm.dest_ip_addr.len = 4; t.leg->ll_ssm.dest_ip_addr.addr = inet_addr("239.2.2.2");

    num_sent = 0;
    CHECK(smf_mbs_node_failed(failed) == 1);
    CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE && sent[0].node == &nodes[3]);
    CHECK(sent[0].seid == 0 && sent[0].local_seid == t.leg_seid);
    CHECK(t.leg->pfcp_node == &nodes[3] && t.leg->relocating && !t.s->relocating && t.s->pfcp_node == own_node && t.s->leg == NULL);
    /* what the failed MB-UPF gave is forgotten, what the session's own MB-UPF gave is kept */
    CHECK(!t.leg->ll_ssm.dest_ip_addr.ipv4 && t.leg->upf_n4mb_seid == 0);
    CHECK(t.s->ll_ssm.dest_ip_addr.ipv4 && t.s->upf_n4mb_seid == 0x111);

    /* it is not asked again while it is pending, and the answer ends it */
    num_sent = 0;
    CHECK(smf_mbs_node_failed(failed) == 0 && num_sent == 0);
    restoration_answer(t.s, t.leg_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x555);
    CHECK(!t.leg->relocating && t.leg->upf_n4mb_seid == 0x555 && !smf_mbs_sess_restoring_any(t.s));

    smf_mbs_sess_release(t.s);
    nodes_remove();
}

static int path_failure_calls;
static smf_mbs_amf_t *path_failure_amf;
static bool path_failure_n2_changed, path_failure_no_change_ind, path_failure_n3mb;

static int test_context_update_sender(smf_mbs_sess_t *s, smf_namf_context_update_param_t *param)
{
    (void)s;
    path_failure_calls++;
    path_failure_amf = param->amf;
    path_failure_n2_changed = param->n2_info_changed;
    path_failure_no_change_ind = param->no_n2_info_change_ind;
    path_failure_n3mb = param->n3mb_path_failure;
    return OGS_OK;
}

/*
 * Case 7ba40fb27217, the legs: the N3mb path failure that an MB-UPF reports towards an NG-RAN node is of the sessions whose tunnel to that
 * NG-RAN node the MB-UPF holds: the one of the leg that serves the AMF of the NG-RAN node, not the one of the session's own.
 * TS 23.527 V19.5.0 clause 8.5 has the MB-SMF determine the NG-RAN affected “based on the IP address of the remote GTP-U peer”.
 */
static void test_7ba40fb27217_an_n3mb_path_failure_is_of_the_mb_upf_that_sends_to_the_ng_ran(void)
{
    two_upfs_t t;
    ogs_ip_t peer;

    nodes_add();
    if (!two_upfs_setup(&t)) { nodes_remove(); return; }
    memset(&peer, 0, sizeof(peer));
    peer.ipv4 = 1;
    peer.addr = inet_addr("10.50.0.2");     /* NG-RAN B of the leg's MB-UPF */
    peer.len = OGS_IPV4_LEN;
    smf_mbs_set_context_update_sender(test_context_update_sender);

    path_failure_calls = 0;
    CHECK(smf_mbs_node_report_path_failure(t.leg->pfcp_node, &peer) == 1);
    CHECK(path_failure_calls == 1 && path_failure_amf == t.amf_leg);
    /* TS 29.518 V19.8.0 clause 5.6.2.3: n2MbsInfoChangeInd “true” tells the AMF that the container is new: the node that holds the session is
     * modified, and it is not set up as for the restoration of a node, which has none */
    CHECK(path_failure_n3mb && path_failure_n2_changed && !path_failure_no_change_ind);
    path_failure_calls = 0;
    CHECK(smf_mbs_node_report_path_failure(t.own, &peer) == 0 && path_failure_calls == 0);
    CHECK(smf_mbs_node_has_sessions(t.own) && smf_mbs_node_has_sessions(t.leg->pfcp_node) && !smf_mbs_node_has_sessions(&nodes[3]));

    smf_mbs_set_context_update_sender(NULL);
    smf_mbs_sess_release(t.s);
    nodes_remove();
}

/*
 * Case 7ba40fb27217, the legs: a ContextUpdate of the AMF of a tracking area of a leg has the MBS Session Modification Request Transfer of the
 * MB-UPF that serves it (its low layer SSM), as the ContextCreate has.
 * TS 29.571 V19.8.0 Table 5.9.4.6-1: “an AMF in an AMF set shall receive only one MBS Session Information Request Transfer for an MBS session in the MBS Session Context Create/Update Request message”.
 */
static void test_7ba40fb27217_a_context_update_has_the_transfer_of_the_mb_upf_of_the_amf(void)
{
    two_upfs_t t;
    smf_namf_context_update_param_t param;
    ogs_sbi_request_t *request;
    int i, own = 0, other = 0;

    nodes_add();
    if (!two_upfs_setup(&t)) { nodes_remove(); return; }
    t.s->ll_ssm.dest_ip_addr.ipv4 = 1; t.s->ll_ssm.dest_ip_addr.len = 4; t.s->ll_ssm.dest_ip_addr.addr = inet_addr("239.1.1.1");
    t.s->ll_ssm.src_ip_addr.ipv4 = 1; t.s->ll_ssm.src_ip_addr.len = 4; t.s->ll_ssm.src_ip_addr.addr = inet_addr("10.1.1.1");
    t.leg->ll_ssm.dest_ip_addr.ipv4 = 1; t.leg->ll_ssm.dest_ip_addr.len = 4; t.leg->ll_ssm.dest_ip_addr.addr = inet_addr("239.2.2.2");
    t.leg->ll_ssm.src_ip_addr.ipv4 = 1; t.leg->ll_ssm.src_ip_addr.len = 4; t.leg->ll_ssm.src_ip_addr.addr = inet_addr("10.2.2.2");

    memset(&param, 0, sizeof(param));
    param.amf = t.amf_leg;
    param.n2_info_changed = true;
    num_ips = 0;
    request = smf_namf_build_mbs_broadcast_context_update_request(t.s, &param);
    CHECK(request != NULL && t.s->leg == NULL);
    if (request) ogs_sbi_request_free(request);
    for (i = 0; i < num_ips; i++) {
        if (ips[i] == inet_addr("239.2.2.2")) other++;
        if (ips[i] == inet_addr("239.1.1.1")) own++;
    }
    CHECK(other >= 1 && own == 0);

    param.amf = t.amf_own;
    num_ips = 0;
    request = smf_namf_build_mbs_broadcast_context_update_request(t.s, &param);
    CHECK(request != NULL);
    if (request) ogs_sbi_request_free(request);
    own = other = 0;
    for (i = 0; i < num_ips; i++) {
        if (ips[i] == inet_addr("239.2.2.2")) other++;
        if (ips[i] == inet_addr("239.1.1.1")) own++;
    }
    CHECK(own >= 1 && other == 0);

    smf_mbs_sess_release(t.s);
    nodes_remove();
}

/*
 * Case 7ba40fb27217, the legs, the multicast context: the multicast transport that a consumer of the context is given (the low layer SSM and
 * the common TEID, and the multicast tunnel of the MBS Distribution Setup Response Transfer an AMF relays to its NG-RAN node) is that of the
 * MB-UPF that serves the tracking areas of the consumer, which its NF profile names. The ContextUpdate carries no TAI, the NF profile is the
 * only place that the MB-SMF can read the area of the AMF or of the SMF from.
 *
 * TS 23.247 V19.3.0 clause 6.2.3: "different MB-UPF may be assigned for different MBS service areas within the same MB-SMF Service Area for an MBS session."
 * TS 29.532 V19.3.0 clause 6.2.6.2.6: "When present, it shall contain the Low Layer Source Specific Multicast Address allocated by the MB-UPF."
 */
static ogs_sbi_nf_instance_t *consumer_add(const char *id, OpenAPI_nf_type_e type, uint32_t tac)
{
    ogs_sbi_nf_instance_t *nf = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_info_t *info = NULL;
    ogs_5gs_tai_t *tai = NULL;

    ogs_sbi_nf_instance_set_id(nf, (char *)id);
    ogs_sbi_nf_instance_set_type(nf, type);
    info = ogs_sbi_nf_info_add(&nf->nf_info_list, type);
    if (tac) {
        if (type == OpenAPI_nf_type_AMF) {
            info->amf.num_of_nr_tai = 1;
            tai = &info->amf.nr_tai[0];
        } else {
            info->smf.num_of_nr_tai = 1;
            tai = &info->smf.nr_tai[0];
        }
        ogs_plmn_id_build(&tai->plmn_id, 1, 1, 2);
        tai->tac.v = tac;
    }
    return nf;
}

/* The ContextUpdate of the consumer \p nf_id for the session: an AMF names an NG-RAN node, an SMF the action START and no DL tunnel */
static bool context_update_of(smf_mbs_sess_t *s, const char *nf_id, bool smf)
{
    OpenAPI_nmbsmf_context_update_req_data_t *request;
    OpenAPI_global_ran_node_id_t *ran = NULL;
    ogs_sbi_message_t message;
    cJSON *json;
    bool rv;

    if (!smf) {
        json = cJSON_Parse("{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000001\"}}");
        ran = OpenAPI_global_ran_node_id_parseFromJSON(json);
        cJSON_Delete(json);
    }
    request = OpenAPI_nmbsmf_context_update_req_data_create(ogs_strdup(nf_id),
            OpenAPI_mbs_session_id_create(ogs_sbi_build_tmgi(s->tmgi), NULL, NULL), false, 0,
            smf ? OpenAPI_context_update_action_START : OpenAPI_context_update_action_NULL, NULL, NULL, ran, false, 0);
    memset(&message, 0, sizeof(message));
    message.h.service.name = (char *)"nmbsmf-mbssession";
    message.h.api.version = (char *)"v1";
    message.h.resource.component[0] = (char *)"mbs-sessions";
    message.h.resource.component[1] = (char *)"contexts";
    message.NmbsmfContextUpdateReqData = request;

    answer_clear();
    num_ips = 0;
    rv = smf_nmbsmf_handle_mbs_session_context_update((ogs_sbi_stream_t *)&fake_stream, &message);
    OpenAPI_nmbsmf_context_update_req_data_free(request);
    return rv;
}

static void ssm_set(ogs_ssm_t *ssm, const char *group, const char *source)
{
    memset(ssm, 0, sizeof(*ssm));
    ssm->dest_ip_addr.ipv4 = 1; ssm->dest_ip_addr.len = 4; ssm->dest_ip_addr.addr = inet_addr(group);
    ssm->src_ip_addr.ipv4 = 1; ssm->src_ip_addr.len = 4; ssm->src_ip_addr.addr = inet_addr(source);
}

/* The answer has the low layer SSM and the common TEID of the MB-UPF whose group is \p group, and not the other's */
static bool answer_is_of(const char *group, const char *other_group, int c_teid)
{
    char teid[32];

    snprintf(teid, sizeof(teid), "\"cTeid\":%d", c_teid);
    return answer.status == 200 && count_in(answer.content, group) >= 1 && count_in(answer.content, other_group) == 0 &&
            count_in(answer.content, teid) == 1;
}

static void test_7ba40fb27217_a_multicast_context_update_has_the_transport_of_the_mb_upf_of_the_consumer(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    smf_mbs_qos_flow_t *flow;
    ogs_sbi_nf_instance_t *amf_leg, *amf_own, *amf_any, *smf_leg, *smf_own;
    ogs_5gs_tai_t t;
    uint32_t leg_tac = 0, own_tac = 0;
    int i, own_ips, other_ips;

    nodes_add();
    s = new_session();
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    leg = first_leg(s);
    CHECK(leg != NULL);
    if (!leg) { smf_mbs_sess_release(s); nodes_remove(); return; }

    flow = ogs_calloc(1, sizeof(*flow));
    flow->qfi = 1;
    flow->five_qi = 9;
    ogs_list_add(&s->mbs_qos_flow_list, flow);

    /* what each MB-UPF gave: 239.1.1.1 and the common TEID 0x1001 the session's own, 239.2.2.2 and 0x2002 the leg's */
    ssm_set(&s->ll_ssm, "239.1.1.1", "10.1.1.1");
    s->c_teid = 0x1001;
    ssm_set(&leg->ll_ssm, "239.2.2.2", "10.2.2.2");
    leg->c_teid = 0x2002;

    leg_tac = leg->tai[0].tac.v;
    memset(&t, 0, sizeof(t));
    ogs_plmn_id_build(&t.plmn_id, 1, 1, 2);
    for (i = 1; i <= 3 && !own_tac; i++) {
        t.tac.v = i;
        if (smf_mbs_sess_leg_of_tai(s, &t) == NULL)
            own_tac = i;
    }
    CHECK(leg_tac != 0 && own_tac != 0);

    amf_leg = consumer_add("amf-of-leg", OpenAPI_nf_type_AMF, leg_tac);
    amf_own = consumer_add("amf-of-own", OpenAPI_nf_type_AMF, own_tac);
    amf_any = consumer_add("amf-without-tai", OpenAPI_nf_type_AMF, 0);
    smf_leg = consumer_add("smf-of-leg", OpenAPI_nf_type_SMF, leg_tac);
    smf_own = consumer_add("smf-of-own", OpenAPI_nf_type_SMF, own_tac);

    /* the AMF of a tracking area of the leg: the transport of the leg, in the answer and in the N2 transfer the AMF relays */
    CHECK(context_update_of(s, "amf-of-leg", false));
    CHECK(answer_is_of("239.2.2.2", "239.1.1.1", 0x2002));
    own_ips = other_ips = 0;
    for (i = 0; i < num_ips; i++) {
        if (ips[i] == inet_addr("239.2.2.2")) other_ips++;
        if (ips[i] == inet_addr("239.1.1.1")) own_ips++;
    }
    CHECK(other_ips >= 1 && own_ips == 0);
    /* the session is as it was: its own transport, no leg in hand */
    CHECK(s->leg == NULL && s->c_teid == 0x1001 && s->ll_ssm.dest_ip_addr.addr == inet_addr("239.1.1.1"));
    CHECK(leg->c_teid == 0x2002 && leg->ll_ssm.dest_ip_addr.addr == inet_addr("239.2.2.2"));

    /* the AMF of a tracking area of the session's own MB-UPF, an AMF whose profile names no tracking area, and an AMF that is not known:
     * the session's own */
    CHECK(context_update_of(s, "amf-of-own", false));
    CHECK(answer_is_of("239.1.1.1", "239.2.2.2", 0x1001));
    own_ips = other_ips = 0;
    for (i = 0; i < num_ips; i++) {
        if (ips[i] == inet_addr("239.2.2.2")) other_ips++;
        if (ips[i] == inet_addr("239.1.1.1")) own_ips++;
    }
    CHECK(own_ips >= 1 && other_ips == 0);
    CHECK(context_update_of(s, "amf-without-tai", false));
    CHECK(answer_is_of("239.1.1.1", "239.2.2.2", 0x1001));
    CHECK(context_update_of(s, "amf-not-known", false));
    CHECK(answer_is_of("239.1.1.1", "239.2.2.2", 0x1001));

    /* the SMF that starts the reception by multicast transport is answered the same way */
    CHECK(context_update_of(s, "smf-of-leg", true));
    CHECK(answer_is_of("239.2.2.2", "239.1.1.1", 0x2002));
    CHECK(context_update_of(s, "smf-of-own", true));
    CHECK(answer_is_of("239.1.1.1", "239.2.2.2", 0x1001));
    CHECK(context_update_of(s, "smf-not-known", true));
    CHECK(answer_is_of("239.1.1.1", "239.2.2.2", 0x1001));
    CHECK(s->leg == NULL && s->c_teid == 0x1001);

    ogs_sbi_nf_instance_remove(amf_leg);
    ogs_sbi_nf_instance_remove(amf_own);
    ogs_sbi_nf_instance_remove(amf_any);
    ogs_sbi_nf_instance_remove(smf_leg);
    ogs_sbi_nf_instance_remove(smf_own);
    smf_mbs_sess_release(s);
    nodes_remove();
}

/* The subscription of the consumer \p nf_id to the change of the multicast transport, as the MB-SMF is asked for it */
static bool subscribe_of(smf_mbs_sess_t *s, const char *nf_id)
{
    OpenAPI_context_status_subscribe_req_data_t *request;
    OpenAPI_list_t *events = OpenAPI_list_create();
    ogs_sbi_message_t message;
    bool rv;

    OpenAPI_list_add(events, OpenAPI_context_status_event_create(OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE, false, 0,
            OpenAPI_reporting_mode_CONTINUOUS));
    request = OpenAPI_context_status_subscribe_req_data_create(OpenAPI_context_status_subscription_create(ogs_strdup(nf_id),
            OpenAPI_mbs_session_id_create(ogs_sbi_build_tmgi(s->tmgi), NULL, NULL), events, ogs_strdup("http://127.0.0.1:9/notify"),
            ogs_strdup("c1"), NULL));
    memset(&message, 0, sizeof(message));
    message.h.service.name = (char *)"nmbsmf-mbssession";
    message.h.api.version = (char *)"v1";
    message.h.resource.component[0] = (char *)"mbs-sessions";
    message.h.resource.component[1] = (char *)"contexts";
    message.h.resource.component[2] = (char *)"subscriptions";
    message.ContextStatusSubscribeReqData = request;

    answer_clear();
    rv = smf_nmbsmf_handle_context_status_subscribe((ogs_sbi_stream_t *)&fake_stream, &message);
    OpenAPI_context_status_subscribe_req_data_free(request);
    return rv;
}

static void subscriptions_remove(void)
{
    smf_mbs_ctx_subsc_t *subsc = NULL, *next = NULL;

    ogs_list_for_each_safe(&smf_self()->smf_mbs_ctx_subsc_list, next, subsc)
        smf_mbs_ctx_subsc_remove(subsc);
}

/* The context of the session that a subscriber is told, in the answer of its subscription and in the report of a change of the multicast
 * transport, has the transport of the MB-UPF of its tracking areas.
 * TS 29.532 V19.3.0 clause 6.2.6.2.6: "When present, it shall contain the Low Layer Source Specific Multicast Address allocated by the MB-UPF." */
static void test_7ba40fb27217_a_context_subscriber_has_the_transport_of_the_mb_upf_of_its_tracking_areas(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    ogs_sbi_nf_instance_t *amf_leg, *smf_own;
    ogs_5gs_tai_t t;
    OpenAPI_context_status_event_report_t *report;
    uint32_t leg_tac = 0, own_tac = 0;
    int i;

    nodes_add();
    s = new_session();
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    leg = first_leg(s);
    CHECK(leg != NULL);
    if (!leg) { smf_mbs_sess_release(s); nodes_remove(); return; }

    ssm_set(&s->ll_ssm, "239.1.1.1", "10.1.1.1");
    s->c_teid = 0x1001;
    ssm_set(&leg->ll_ssm, "239.2.2.2", "10.2.2.2");
    leg->c_teid = 0x2002;

    leg_tac = leg->tai[0].tac.v;
    memset(&t, 0, sizeof(t));
    ogs_plmn_id_build(&t.plmn_id, 1, 1, 2);
    for (i = 1; i <= 3 && !own_tac; i++) {
        t.tac.v = i;
        if (smf_mbs_sess_leg_of_tai(s, &t) == NULL)
            own_tac = i;
    }
    amf_leg = consumer_add("amf-of-leg", OpenAPI_nf_type_AMF, leg_tac);
    smf_own = consumer_add("smf-of-own", OpenAPI_nf_type_SMF, own_tac);

    /* the answer of the subscription */
    CHECK(subscribe_of(s, "amf-of-leg"));
    CHECK(answer.status == 201 && count_in(answer.content, "239.2.2.2") >= 1 && count_in(answer.content, "239.1.1.1") == 0);
    subscriptions_remove();
    CHECK(subscribe_of(s, "smf-of-own"));
    CHECK(answer.status == 201 && count_in(answer.content, "239.1.1.1") >= 1 && count_in(answer.content, "239.2.2.2") == 0);
    subscriptions_remove();

    /* the report of the change of the transport, for each subscriber */
    report = smf_mbs_ctx_event_report_build_for(s, OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE, NULL, "amf-of-leg");
    CHECK(report && report->multicast_trans_add_info && report->multicast_trans_add_info->c_teid == 0x2002 &&
            report->multicast_trans_add_info->ll_ssm && report->multicast_trans_add_info->ll_ssm->dest_ip_addr &&
            strcmp(report->multicast_trans_add_info->ll_ssm->dest_ip_addr->ipv4_addr, "239.2.2.2") == 0);
    if (report) OpenAPI_context_status_event_report_free(report);
    report = smf_mbs_ctx_event_report_build_for(s, OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE, NULL, "smf-of-own");
    CHECK(report && report->multicast_trans_add_info && report->multicast_trans_add_info->c_teid == 0x1001 &&
            report->multicast_trans_add_info->ll_ssm && report->multicast_trans_add_info->ll_ssm->dest_ip_addr &&
            strcmp(report->multicast_trans_add_info->ll_ssm->dest_ip_addr->ipv4_addr, "239.1.1.1") == 0);
    if (report) OpenAPI_context_status_event_report_free(report);
    CHECK(s->leg == NULL && s->c_teid == 0x1001);

    ogs_sbi_nf_instance_remove(amf_leg);
    ogs_sbi_nf_instance_remove(smf_own);
    smf_mbs_sess_release(s);
    nodes_remove();
}


/*
 * Case F08, the MB-UPFs follow the MBS service area of an Update. The MB-UPF that serves TAC 1 and 2 (node 0), the one that serves TAC 3
 * (node 1) and the one that serves TAC 9 (node 2) are the ones of these tests.
 *
 * TS 23.247 V19.3.0 clause 7.1.3: “The selection and reselection of the MB-UPF are performed by the MB-SMF by considering MB-UPF deployment. For the local Broadcast/Multicast MBS session and location dependent MBS session, the service area is taken into consideration for MB-UPF selection.”
 */
static const char *area_1_2 = "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"1\"},"
    "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"2\"}]}";
static const char *area_1_2_9 = "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"1\"},"
    "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"2\"},{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"9\"}]}";

/* The Update that replaces the MBS service area, handled as the consumer's request: returns what the handler returns; the answer is in \p answer */
static bool patch_area_to(smf_mbs_sess_t *s, const char *area_text)
{
    OpenAPI_list_t *items = OpenAPI_list_create();
    cJSON *value = cJSON_Parse(area_text);
    OpenAPI_any_type_t *any = OpenAPI_any_type_create(value);
    OpenAPI_lnode_t *node;
    ogs_sbi_message_t message;
    bool rv;

    cJSON_Delete(value);
    OpenAPI_list_add(items, OpenAPI_patch_item_create(OpenAPI_patch_operation_replace, ogs_strdup("/mbsServiceArea"), NULL, false, any));
    memset(&message, 0, sizeof(message));
    message.PatchItemList = items;
    answer_clear();
    context_updates = ingress_reports = 0;
    rv = smf_nmbsmf_handle_mbs_session_patch(s, (ogs_sbi_stream_t *)&fake_stream, &message);
    OpenAPI_list_for_each(items, node)
        OpenAPI_patch_item_free(node->data);
    OpenAPI_list_free(items);
    return rv;
}

/* The Update of \p area_text together with the MBS service information of \p comps media components, more than the QERs of a PFCP session
 * have: the Update is accepted by the check and refused when it is applied */
static bool patch_area_and_too_many_flows(smf_mbs_sess_t *s, const char *area_text, int comps)
{
    OpenAPI_list_t *items = OpenAPI_list_create();
    cJSON *value = cJSON_Parse(area_text), *info = cJSON_CreateObject(), *map = cJSON_CreateObject();
    OpenAPI_any_type_t *any_area = OpenAPI_any_type_create(value), *any_info = NULL;
    OpenAPI_lnode_t *node;
    ogs_sbi_message_t message;
    bool rv;
    int i;

    cJSON_Delete(value);
    for (i = 1; i <= comps; i++) {
        char key[16];
        cJSON *comp = cJSON_CreateObject(), *qos = cJSON_CreateObject();

        snprintf(key, sizeof(key), "%d", i);
        cJSON_AddNumberToObject(comp, "mbsMedCompNum", i);
        cJSON_AddNumberToObject(qos, "5qi", 9);
        cJSON_AddItemToObject(comp, "mbsQoSReq", qos);
        cJSON_AddItemToObject(map, key, comp);
    }
    cJSON_AddItemToObject(info, "mbsMediaComps", map);
    any_info = OpenAPI_any_type_create(info);
    cJSON_Delete(info);
    OpenAPI_list_add(items, OpenAPI_patch_item_create(OpenAPI_patch_operation_replace, ogs_strdup("/mbsServiceArea"), NULL, false, any_area));
    OpenAPI_list_add(items, OpenAPI_patch_item_create(OpenAPI_patch_operation_add, ogs_strdup("/mbsServInfo"), NULL, false, any_info));
    memset(&message, 0, sizeof(message));
    message.PatchItemList = items;
    answer_clear();
    rv = smf_nmbsmf_handle_mbs_session_patch(s, (ogs_sbi_stream_t *)&fake_stream, &message);
    OpenAPI_list_for_each(items, node)
        OpenAPI_patch_item_free(node->data);
    OpenAPI_list_free(items);
    return rv;
}

static ogs_5gs_tai_t tai_of_tac(const char *tac)
{
    ogs_5gs_tai_t tai;

    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&tai.plmn_id, 1, 1, 2);
    tai.tac = ogs_uint24_from_string_hexadecimal((char *)tac);
    return tai;
}

/* The session of the area \p area_text, whose MB-UPFs hold a session of it (their UP F-SEIDs are given): the own is 0x111, the legs' 0x222, 0x333 */
static smf_mbs_sess_t *established_session(const char *area_text)
{
    smf_mbs_sess_t *s = new_session_in("BROADCAST", area_text);
    smf_mbs_leg_t *leg = NULL;
    uint64_t seid = 0x222;

    if (!s)
        return NULL;
    s->upf_n4mb_seid = 0x111;
    ogs_list_for_each(&s->leg_list, leg) {
        leg->upf_n4mb_seid = seid;
        seid += 0x111;
    }
    return s;
}

static int requests_of_type(uint8_t type, const ogs_pfcp_node_t *node)
{
    int i, n = 0;

    for (i = 0; i < num_sent && i < MAX_SENT; i++)
        if (sent[i].type == type && (!node || sent[i].node == node))
            n++;
    return n;
}

/* Releases a session of the tests: no MB-UPF holds a session of it, so nothing is deleted */
static void session_drop(smf_mbs_sess_t *s)
{
    smf_mbs_leg_t *leg = NULL;

    s->upf_n4mb_seid = 0;
    ogs_list_for_each(&s->leg_list, leg)
        leg->upf_n4mb_seid = 0;
    smf_mbs_sess_release(s);
}

/*
 * An Update whose MBS service area grows beyond the MB-UPFs of the session asks the MB-UPF that serves the new part to take the session, and
 * waits: nothing of the Update is applied before the answer, another Update or a release is refused meanwhile, and with the answer the Update
 * is applied and the MB-UPF is the session's leg for the tracking area.
 */
static void test_f08_an_area_that_grows_has_the_mb_upf_of_its_new_part_establish_first(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    ogs_5gs_tai_t tai;
    ogs_sbi_message_t message;
    uint64_t leg_seid;

    nodes_add();
    s = established_session(area_1_2);
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    CHECK(s->pfcp_node == &nodes[0] && smf_mbs_sess_num_n4mb(s) == 1);

    num_sent = 0;
    CHECK(patch_area_to(s, area_1_2_3));
    /* the MB-UPF of TAC 3 is asked to establish the N4mb session, the consumer is not answered, and the area is still the old one */
    CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE && sent[0].node == &nodes[1] && sent[0].seid == 0);
    CHECK(answer.count == 0 && s->add_pending == 1 && s->add_patch_json != NULL);
    CHECK(strstr(s->mbs_service_area_json, "\"tac\":\"3\"") == NULL);
    leg = first_leg(s);
    CHECK(leg != NULL && leg->added && leg->pfcp_node == &nodes[1] && leg->upf_n4mb_seid == 0);
    if (!leg) { session_drop(s); nodes_remove(); return; }
    leg_seid = leg->smf_n4mb_seid;
    CHECK(sent[0].local_seid == leg_seid && sent[0].cp_f_seid == leg_seid);

    /* another Update and a release are refused while the MB-UPF has not answered */
    CHECK(!patch_area_to(s, area_1_2_9));
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(s->add_pending == 1 && smf_mbs_sess_num_n4mb(s) == 2);
    memset(&message, 0, sizeof(message));
    answer_clear();
    CHECK(!smf_nmbsmf_handle_mbs_session_release(s, (ogs_sbi_stream_t *)&fake_stream, &message));
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR && !s->release_triggered);

    /* the MB-UPF accepts: the Update is applied (204), the area is the new one, and the leg serves TAC 3 */
    answer_clear();
    establishment_answer(s, leg_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x222, "10.20.30.2");
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(s->add_pending == 0 && s->add_patch_json == NULL && s->leg == NULL && !s->legs_added);
    CHECK(strstr(s->mbs_service_area_json, "\"tac\":\"3\"") != NULL);
    CHECK(leg->upf_n4mb_seid == 0x222 && !leg->added && !leg->releasing && leg->num_tai == 1);
    tai = tai_of_tac("3");
    CHECK(smf_mbs_sess_leg_of_tai(s, &tai) == leg);
    tai = tai_of_tac("1");
    CHECK(smf_mbs_sess_leg_of_tai(s, &tai) == NULL);
    CHECK(requests_of_type(OGS_PFCP_SESSION_DELETION_REQUEST_TYPE, NULL) == 0);
    /* the AMFs are given the N2 information of the MB-UPF of their area with the new area, and the subscribers the new ingress tunnel addresses */
    CHECK(context_updates == 1 && context_update_area && context_update_n2 && ingress_reports == 1);

    session_drop(s);
    nodes_remove();
}

/* An MB-UPF that the new area needs and that refuses, or does not answer, fails the Update: nothing of it is applied, and the session is as it was */
static void test_f08_an_mb_upf_that_refuses_fails_the_update(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    smf_mbs_leg_scope_t scope;
    char *area_before;
    int round;

    for (round = 0; round < 2; round++) {
        nodes_add();
        s = established_session(area_1_2);
        CHECK(s != NULL);
        if (!s) { nodes_remove(); return; }
        area_before = ogs_strdup(s->mbs_service_area_json);

        num_sent = 0;
        CHECK(patch_area_to(s, area_1_2_3));
        leg = first_leg(s);
        CHECK(leg != NULL && s->add_pending == 1);
        if (!leg) { ogs_free(area_before); session_drop(s); nodes_remove(); return; }

        answer_clear();
        if (round == 0) {
            establishment_answer(s, leg->smf_n4mb_seid, OGS_PFCP_CAUSE_REQUEST_REJECTED, 0, "10.20.30.2");
        } else {
            /* no answer: the request times out */
            smf_mbs_leg_scope_begin(&scope, s, leg->smf_n4mb_seid);
            CHECK(smf_n4mb_handle_session_establishment_failure(s, NULL));
            smf_mbs_leg_scope_end(&scope);
        }
        CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
        CHECK(strcmp(s->mbs_service_area_json, area_before) == 0);
        CHECK(s->add_pending == 0 && s->add_patch_json == NULL && s->leg == NULL && !s->legs_added);
        CHECK(smf_mbs_sess_num_n4mb(s) == 1 && first_leg(s) == NULL);
        CHECK(requests_of_type(OGS_PFCP_SESSION_DELETION_REQUEST_TYPE, NULL) == 0);
        /* nothing of the Update is applied, so nobody is told of it */
        CHECK(context_updates == 0 && ingress_reports == 0);

        ogs_free(area_before);
        session_drop(s);
        nodes_remove();
    }
}

/*
 * An Update whose area no longer needs an MB-UPF of the session releases it: the Update is applied at once, the N4mb session of the MB-UPF is
 * deleted, the NG-RAN nodes it sent to are forgotten, its ingress tunnel address is no longer given to the consumer, and the leg goes with the
 * answer of the MB-UPF.
 */
static void test_f08_an_mb_upf_that_serves_nothing_of_the_new_area_is_released(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    smf_mbs_dl_tunnel_t *kept, *gone;
    ogs_sockaddr_t *addrs[SMF_MBS_MAX_UPF_PARTS];
    ogs_ip_t ip;
    bool changed = false;
    uint64_t leg_seid;

    nodes_add();
    s = established_session(area_1_2_3);
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    leg = first_leg(s);
    CHECK(leg != NULL && s->pfcp_node == &nodes[0] && leg->pfcp_node == &nodes[1]);
    if (!leg) { session_drop(s); nodes_remove(); return; }
    leg_seid = leg->smf_n4mb_seid;
    ogs_assert(OGS_OK == ogs_addaddrinfo(&s->ingress_tun_addr, AF_INET, "10.20.30.1", 5000, 0));
    ogs_assert(OGS_OK == ogs_addaddrinfo(&leg->ingress_tun_addr, AF_INET, "10.20.30.2", 5000, 0));
    CHECK(smf_mbs_sess_ingress_tun_addrs(s, addrs, SMF_MBS_MAX_UPF_PARTS) == 2);

    /* two NG-RAN nodes: one of the session's own MB-UPF, one of the leg */
    memset(&ip, 0, sizeof(ip));
    ip.ipv4 = 1; ip.len = 4; ip.addr = inet_addr("192.168.1.1");
    kept = smf_mbs_sess_dl_tunnel_set(s, ran_text_a, &ip, 0x10, &changed);
    kept->mb_upf = 0;
    ip.addr = inet_addr("192.168.1.2");
    gone = smf_mbs_sess_dl_tunnel_set(s, ran_text_b, &ip, 0x20, &changed);
    gone->mb_upf = 1;

    num_sent = 0;
    CHECK(patch_area_to(s, area_1_2));
    /* applied at once: 204, and no request to establish anything */
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && s->add_pending == 0);
    CHECK(requests_of_type(OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE, NULL) == 0);
    /* the N4mb session of the MB-UPF is deleted: one request, to that MB-UPF, with its SEID */
    CHECK(requests_of_type(OGS_PFCP_SESSION_DELETION_REQUEST_TYPE, &nodes[1]) == 1);
    CHECK(requests_of_type(OGS_PFCP_SESSION_DELETION_REQUEST_TYPE, &nodes[0]) == 0);
    {
        int i;

        for (i = 0; i < num_sent && i < MAX_SENT; i++)
            if (sent[i].type == OGS_PFCP_SESSION_DELETION_REQUEST_TYPE)
                CHECK(sent[i].seid == 0x222 && sent[i].local_seid == leg_seid);
    }
    CHECK(leg->releasing && leg->num_tai == 0);
    /* nothing but the MB-UPFs changed the N2 information, and the AMFs are told of it with the area */
    CHECK(context_updates == 1 && context_update_area && context_update_n2 && ingress_reports == 1);
    /* its NG-RAN node is forgotten, the other stays; its ingress tunnel address is not given any more */
    CHECK(smf_mbs_sess_dl_tunnel_find(s, ran_text_b) == NULL && smf_mbs_sess_dl_tunnel_find(s, ran_text_a) == kept);
    CHECK(smf_mbs_sess_ingress_tun_addrs(s, addrs, SMF_MBS_MAX_UPF_PARTS) == 1);
    /* a restart of that MB-UPF does not restore what is being deleted */
    {
        int mb_upfs[4];

        CHECK(smf_mbs_sess_mb_upfs_on_node(s, &nodes[1], mb_upfs, 4) == 0);
    }

    /* the answer to the deletion: the leg goes, and the session is still there with its own MB-UPF */
    deletion_answer(s, leg_seid);
    CHECK(smf_mbs_sess_find_by_seid(s->smf_n4mb_seid) == s && smf_mbs_sess_num_n4mb(s) == 1 && first_leg(s) == NULL);
    CHECK(smf_mbs_sess_find_by_seid(leg_seid) == NULL && !s->release_triggered && s->del_pending == 0);

    session_drop(s);
    nodes_remove();
}

/*
 * An area that moves has the MB-UPF of its new part establish first, and the one that serves nothing of it any more is released after the
 * Update is applied; the AMF of a tracking area of the new part is given to the new MB-UPF, and the tunnel of an NG-RAN node that the new
 * MB-UPF sends to has the number of that MB-UPF in the session again (the legs after the one released are numbered one less).
 */
static void test_f08_an_area_that_moves_changes_the_mb_upfs(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *old_leg, *new_leg;
    smf_mbs_dl_tunnel_t *tunnel;
    smf_mbs_amf_t amf;
    ogs_ip_t ip;
    bool changed = false;
    uint64_t old_seid, new_seid;

    nodes_add();
    s = established_session(area_1_2_3);
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    old_leg = first_leg(s);
    CHECK(old_leg != NULL && old_leg->pfcp_node == &nodes[1]);
    if (!old_leg) { session_drop(s); nodes_remove(); return; }
    old_seid = old_leg->smf_n4mb_seid;

    num_sent = 0;
    CHECK(patch_area_to(s, area_1_2_9));
    /* the MB-UPF of TAC 9 is asked first; nothing is released before the Update is applied */
    CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE && sent[0].node == &nodes[2]);
    CHECK(smf_mbs_sess_num_n4mb(s) == 3 && answer.count == 0 && !old_leg->releasing);
    new_leg = ogs_list_next(old_leg);
    CHECK(new_leg != NULL && new_leg->pfcp_node == &nodes[2] && new_leg->added);
    if (!new_leg) { session_drop(s); nodes_remove(); return; }
    new_seid = new_leg->smf_n4mb_seid;

    establishment_answer(s, new_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x333, "10.20.30.3");
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(old_leg->releasing && !new_leg->releasing && new_leg->num_tai == 1);
    CHECK(requests_of_type(OGS_PFCP_SESSION_DELETION_REQUEST_TYPE, &nodes[1]) == 1);

    /* an AMF discovered for TAC 9 is the new MB-UPF's (its number is 2 while the old leg is there), one for TAC 3 is nobody's leg */
    memset(&amf, 0, sizeof(amf));
    amf.has_tai = true;
    amf.tai = tai_of_tac("9");
    CHECK(smf_mbs_sess_mb_upf_of_amf(s, &amf) == 2);
    amf.tai = tai_of_tac("3");
    CHECK(smf_mbs_sess_mb_upf_of_amf(s, &amf) == 0);

    /* the NG-RAN node of that AMF gives its tunnel: it is the new MB-UPF's */
    memset(&ip, 0, sizeof(ip));
    ip.ipv4 = 1; ip.len = 4; ip.addr = inet_addr("192.168.1.3");
    tunnel = smf_mbs_sess_dl_tunnel_set(s, ran_text_c, &ip, 0x30, &changed);
    tunnel->mb_upf = 2;

    deletion_answer(s, old_seid);
    /* the old leg is gone, the new one is the first: its number and its tunnels' are 1 */
    CHECK(smf_mbs_sess_num_n4mb(s) == 2 && first_leg(s) == new_leg && smf_mbs_sess_find_by_seid(old_seid) == NULL);
    CHECK(smf_mbs_sess_mb_upf_of_leg(s, new_leg) == 1 && tunnel->mb_upf == 1);
    amf.tai = tai_of_tac("9");
    CHECK(smf_mbs_sess_mb_upf_of_amf(s, &amf) == 1);

    session_drop(s);
    nodes_remove();
}

/* An Update that is refused when it is applied (more QoS flows than a PFCP session holds), after the MB-UPF of its new area took the session:
 * the area stays, and the MB-UPF that only the new area needed is released */
static void test_f08_an_update_that_is_refused_after_its_mb_upfs_took_the_session_releases_them(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    char *area_before;

    nodes_add();
    s = established_session(area_1_2);
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    area_before = ogs_strdup(s->mbs_service_area_json);

    num_sent = 0;
    CHECK(patch_area_and_too_many_flows(s, area_1_2_3, OGS_MAX_NUM_OF_QER + 1));
    leg = first_leg(s);
    CHECK(leg != NULL && s->add_pending == 1 && answer.count == 0);
    if (!leg) { ogs_free(area_before); session_drop(s); nodes_remove(); return; }
    establishment_answer(s, leg->smf_n4mb_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x222, "10.20.30.2");

    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(strcmp(s->mbs_service_area_json, area_before) == 0 && !s->legs_added);
    CHECK(leg->releasing && requests_of_type(OGS_PFCP_SESSION_DELETION_REQUEST_TYPE, &nodes[1]) == 1);
    deletion_answer(s, leg->smf_n4mb_seid);
    CHECK(smf_mbs_sess_num_n4mb(s) == 1 && first_leg(s) == NULL);

    ogs_free(area_before);
    session_drop(s);
    nodes_remove();
}

/*
 * MB-UPFs that an Update asked for and that it did not need in the end (the Update is refused after them) are released with the reselection of
 * the session as it is: the Update has not changed its area, so the MB-UPF of the new part serves nothing of it.
 */
static void test_f08_mb_upfs_of_an_update_that_is_refused_are_released(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    ogs_mbs_service_area_t *area = NULL;
    cJSON *json;
    OpenAPI_mbs_service_area_t *api_area;

    nodes_add();
    s = established_session(area_1_2);
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }

    json = cJSON_Parse(area_1_2_3);
    api_area = OpenAPI_mbs_service_area_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(api_area != NULL && smf_mbs_service_area_from_openapi(api_area, &area));
    OpenAPI_mbs_service_area_free(api_area);

    num_sent = 0;
    CHECK(smf_mbs_sess_legs_add_for_area(s, area) == 1 && s->legs_added);
    ogs_mbs_service_area_free(area);
    leg = first_leg(s);
    CHECK(leg != NULL && s->add_pending == 1);
    if (!leg) { session_drop(s); nodes_remove(); return; }
    establishment_answer(s, leg->smf_n4mb_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x222, "10.20.30.2");
    CHECK(s->add_pending == 0 && leg->upf_n4mb_seid == 0x222 && smf_mbs_sess_num_n4mb(s) == 2);

    /* the Update is refused: the session keeps its area, and the MB-UPF that the new one needed is released */
    num_sent = 0;
    CHECK(smf_mbs_sess_legs_reselect(s));
    CHECK(!s->legs_added && leg->releasing);
    CHECK(requests_of_type(OGS_PFCP_SESSION_DELETION_REQUEST_TYPE, &nodes[1]) == 1);
    deletion_answer(s, leg->smf_n4mb_seid);
    CHECK(smf_mbs_sess_num_n4mb(s) == 1 && first_leg(s) == NULL);

    session_drop(s);
    nodes_remove();
}

/*
 * A restart or a failure of an MB-UPF during the Create of an MBS session: the MB-UPF has not answered the establishment of its N4mb session,
 * so it holds no PFCP session to restore. The request that is on its way is not followed by a second one (whose answer would go to a
 * restoration and leave the consumer of the Create without an answer), and the Create ends with the answers to it. The specification gives no
 * step for an MBS session whose PFCP session is not established yet: this is the choice of this implementation.
 */
static void test_f09_a_restart_or_failure_during_the_create_does_not_start_a_second_establishment(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    ogs_pool_id_t id;
    uint64_t own_seid, leg_seid;
    int i;

    /* a multicast session: a restart of either MB-UPF used to release it */
    nodes_add();
    s = new_session();
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    leg = first_leg(s);
    CHECK(leg != NULL);
    if (!leg) { smf_mbs_sess_release(s); nodes_remove(); return; }
    id = s->id;
    own_seid = s->smf_n4mb_seid;
    leg_seid = leg->smf_n4mb_seid;

    num_sent = 0;
    answer_clear();
    CHECK(smf_5gc_pfcp_n4mb_send_session_establishment_request(s, 0, (ogs_sbi_stream_t *)&fake_stream) == OGS_OK);
    CHECK(num_sent == 2);

    num_sent = 0;
    CHECK(smf_mbs_node_restarted(s->pfcp_node) == 0);
    CHECK(smf_mbs_node_restarted(leg->pfcp_node) == 0);
    CHECK(num_sent == 0 && smf_mbs_sess_find_by_id(id) == s && !s->release_triggered);
    CHECK(!s->restoring && !s->relocating && !leg->restoring && !leg->relocating && answer.count == 0);

    /* one MB-UPF answers, and then the other restarts: the one that answered is restored, the other one is not */
    establishment_answer(s, own_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x111, "10.20.30.1");
    num_sent = 0;
    CHECK(smf_mbs_node_restarted(leg->pfcp_node) == 0 && num_sent == 0 && !leg->restoring);
    CHECK(smf_mbs_sess_find_by_id(id) == s && answer.count == 0);

    /* the answers end the Create */
    establishment_answer(s, leg_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x222, "10.20.30.2");
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    session_drop(s);
    nodes_remove();

    /* a broadcast session whose MB-UPFs fail: no alternative is asked to establish the session before the MB-UPF has answered */
    nodes_add();
    s = new_session_of_type("BROADCAST");
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    leg = first_leg(s);
    CHECK(leg != NULL);
    if (!leg) { smf_mbs_sess_release(s); nodes_remove(); return; }
    nodes[3].num_of_tac = leg->pfcp_node->num_of_tac;
    for (i = 0; i < leg->pfcp_node->num_of_tac; i++)
        nodes[3].tac[i] = leg->pfcp_node->tac[i];
    nodes[2].num_of_tac = s->pfcp_node->num_of_tac;
    for (i = 0; i < s->pfcp_node->num_of_tac; i++)
        nodes[2].tac[i] = s->pfcp_node->tac[i];

    num_sent = 0;
    CHECK(smf_5gc_pfcp_n4mb_send_session_establishment_request(s, 0, (ogs_sbi_stream_t *)&fake_stream) == OGS_OK);
    CHECK(num_sent == 2);
    num_sent = 0;
    CHECK(smf_mbs_node_failed(leg->pfcp_node) == 0);
    CHECK(smf_mbs_node_failed(s->pfcp_node) == 0);
    CHECK(num_sent == 0 && !leg->relocating && !s->relocating && leg->pfcp_node != &nodes[3] && s->pfcp_node != &nodes[2]);
    session_drop(s);
    nodes_remove();
}

/*
 * The release of an MBS session while the PFCP session of one of its MB-UPFs is being restored: that MB-UPF has not given the UP F-SEID to
 * delete the session with, so the release waits for its answer, and the PFCP session that the MB-UPF made is deleted with it; an MB-UPF that
 * refuses has nothing to delete. The session is closed with the last answer, not before.
 *
 * TS 29.244 V19.6.0 clause 6.3.4.1: “The PFCP Session Deletion procedure shall be used to delete an existing PFCP session between the CP function and the UP function.”
 */
static void test_f09_a_release_during_the_restoration_deletes_the_pfcp_session_that_the_mb_upf_made(void)
{
    int round;

    for (round = 0; round < 2; round++) {
        two_upfs_t t;
        ogs_pool_id_t id;

        nodes_add();
        if (!two_upfs_setup(&t)) { nodes_remove(); return; }
        id = t.s->id;

        CHECK(smf_mbs_node_restarted(t.leg->pfcp_node) == 1 && t.leg->restoring);

        /* the release: the MB-UPF that holds its session is asked to delete it, and the one that restores it is waited for */
        t.s->release_triggered = true;
        num_sent = 0;
        CHECK(smf_5gc_pfcp_n4mb_send_session_deletion_request(t.s) == OGS_OK);
        CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_DELETION_REQUEST_TYPE && sent[0].seid == 0x111 && t.s->del_pending == 2);

        deletion_answer(t.s, t.own_seid);
        CHECK(smf_mbs_sess_find_by_id(id) == t.s && t.s->del_pending == 1);

        num_sent = 0;
        if (round == 0) {
            /* the MB-UPF made the PFCP session: it is deleted, and the session is closed with that answer */
            restoration_answer(t.s, t.leg_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x333);
            CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_DELETION_REQUEST_TYPE && sent[0].node == t.leg->pfcp_node);
            CHECK(sent[0].seid == 0x333 && sent[0].local_seid == t.leg_seid);
            CHECK(smf_mbs_sess_find_by_id(id) == t.s && !t.leg->restoring);
            deletion_answer(t.s, t.leg_seid);
        } else {
            /* the MB-UPF refused: it holds nothing, and the session is closed with that answer */
            restoration_answer(t.s, t.leg_seid, OGS_PFCP_CAUSE_REQUEST_REJECTED, 0);
            CHECK(num_sent == 0);
        }
        CHECK(smf_mbs_sess_find_by_id(id) == NULL);
        nodes_remove();
    }
}

/*
 * An Update that waited for the PCF or for the MB-UPFs of a new area is not applied when an MB-UPF of the session was restarted meanwhile:
 * the PFCP session of the MBS session is being restored there and is not there to be told of a change. The Update is refused with the answer
 * of the generic error, the MB-UPFs that the Update asked for are released, and the session is as it was.
 *
 * TS 23.247 V19.3.0 clause 7.1.1.6: “MB-SMF may need to update MB-UPF, e.g. if new MBS QoS Flow is to be created, or existing MBS QoS Flow is to be deleted.”
 *
 * TS 29.500 V19.7.1 Table 5.2.7.2-1: “The request is rejected due to generic error condition in the NF.”
 */
static void test_f09_an_update_is_refused_when_an_mb_upf_restarted_while_it_waited(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    char *area_before;
    uint64_t own_seid, leg_seid;

    nodes_add();
    s = established_session(area_1_2);
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    own_seid = s->smf_n4mb_seid;
    area_before = ogs_strdup(s->mbs_service_area_json);

    num_sent = 0;
    CHECK(patch_area_to(s, area_1_2_3));
    leg = first_leg(s);
    CHECK(leg != NULL && s->add_pending == 1 && answer.count == 0);
    if (!leg) { ogs_free(area_before); session_drop(s); nodes_remove(); return; }
    leg_seid = leg->smf_n4mb_seid;

    /* the MB-UPF of the session restarts while the MB-UPF of the new part has not answered */
    CHECK(smf_mbs_node_restarted(s->pfcp_node) == 1 && s->restoring);
    num_sent = 0;
    establishment_answer(s, leg_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x222, "10.20.30.2");
    CHECK(answer.count == 1 && answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(strcmp(s->mbs_service_area_json, area_before) == 0 && !s->legs_added && s->add_pending == 0);
    CHECK(context_updates == 0 && ingress_reports == 0);
    /* the MB-UPF of the new part is released, and the restoration goes on */
    CHECK(leg->releasing && requests_of_type(OGS_PFCP_SESSION_DELETION_REQUEST_TYPE, &nodes[1]) == 1);
    deletion_answer(s, leg_seid);
    CHECK(smf_mbs_sess_num_n4mb(s) == 1 && first_leg(s) == NULL && s->restoring);
    restoration_answer(s, own_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x444);
    CHECK(!s->restoring && s->upf_n4mb_seid == 0x444);

    ogs_free(area_before);
    session_drop(s);
    nodes_remove();
}

/*
 * The MBS session is released while the N4mb session of one of its MB-UPFs is being deleted because the MB-UPF serves nothing of the area any
 * more: the release waits for that answer too, and the session is closed with the last answer.
 */
static void test_f09_a_release_waits_for_an_mb_upf_that_is_being_released(void)
{
    smf_mbs_sess_t *s;
    smf_mbs_leg_t *leg;
    ogs_pool_id_t id;
    uint64_t leg_seid;

    nodes_add();
    s = established_session(area_1_2_3);
    CHECK(s != NULL);
    if (!s) { nodes_remove(); return; }
    id = s->id;
    leg = first_leg(s);
    CHECK(leg != NULL);
    if (!leg) { session_drop(s); nodes_remove(); return; }
    leg_seid = leg->smf_n4mb_seid;
    CHECK(patch_area_to(s, area_1_2) && leg->releasing);

    s->release_triggered = true;
    num_sent = 0;
    CHECK(smf_5gc_pfcp_n4mb_send_session_deletion_request(s) == OGS_OK);
    CHECK(num_sent == 1 && sent[0].seid == 0x111 && sent[0].node == &nodes[0] && s->del_pending == 2);
    deletion_answer(s, s->smf_n4mb_seid);
    CHECK(smf_mbs_sess_find_by_id(id) == s && s->del_pending == 1);
    deletion_answer(s, leg_seid);
    CHECK(smf_mbs_sess_find_by_id(id) == NULL);
    nodes_remove();
}

/*
 * An MB-UPF that an Update asked for and that is not needed in the end (the Update is refused) is released while the PFCP session is being
 * restored there: it has not given the UP F-SEID to delete the session with, so it waits for the answer and the session that it made is
 * deleted; when it refuses, it is forgotten at once.
 *
 * TS 29.244 V19.6.0 clause 6.3.4.1: “The PFCP Session Deletion procedure shall be used to delete an existing PFCP session between the CP function and the UP function.”
 */
static void test_f09_an_mb_upf_released_while_its_pfcp_session_is_restored_has_it_deleted(void)
{
    int round;

    for (round = 0; round < 3; round++) {
        smf_mbs_sess_t *s;
        smf_mbs_leg_t *leg;
        ogs_mbs_service_area_t *area = NULL;
        cJSON *json;
        OpenAPI_mbs_service_area_t *api_area;
        uint64_t leg_seid;

        nodes_add();
        s = established_session(area_1_2);
        CHECK(s != NULL);
        if (!s) { nodes_remove(); return; }

        json = cJSON_Parse(area_1_2_3);
        api_area = OpenAPI_mbs_service_area_parseFromJSON(json);
        cJSON_Delete(json);
        CHECK(api_area != NULL && smf_mbs_service_area_from_openapi(api_area, &area));
        OpenAPI_mbs_service_area_free(api_area);
        CHECK(smf_mbs_sess_legs_add_for_area(s, area) == 1 && s->legs_added);
        ogs_mbs_service_area_free(area);
        leg = first_leg(s);
        CHECK(leg != NULL);
        if (!leg) { session_drop(s); nodes_remove(); return; }
        leg_seid = leg->smf_n4mb_seid;
        establishment_answer(s, leg_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x222, "10.20.30.2");
        CHECK(s->add_pending == 0 && leg->upf_n4mb_seid == 0x222);

        /* the MB-UPF of the new part restarts while the Update waits, and then the Update is refused */
        CHECK(smf_mbs_node_restarted(&nodes[1]) == 1 && leg->restoring);
        num_sent = 0;
        CHECK(smf_mbs_sess_legs_reselect(s));
        CHECK(!s->legs_added && leg->releasing && smf_mbs_sess_num_n4mb(s) == 2 && num_sent == 0);

        if (round == 2) {
            /* the MBS session is released before the answer: the release waits for the MB-UPF that is being released, and the session is
             * closed with the last answer */
            ogs_pool_id_t id = s->id;

            s->release_triggered = true;
            CHECK(smf_5gc_pfcp_n4mb_send_session_deletion_request(s) == OGS_OK);
            CHECK(num_sent == 1 && sent[0].seid == 0x111 && s->del_pending == 2);
            deletion_answer(s, s->smf_n4mb_seid);
            CHECK(smf_mbs_sess_find_by_id(id) == s && s->del_pending == 1);
            num_sent = 0;
            restoration_answer(s, leg_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x333);
            CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_DELETION_REQUEST_TYPE && sent[0].seid == 0x333);
            CHECK(smf_mbs_sess_find_by_id(id) == s);
            deletion_answer(s, leg_seid);
            CHECK(smf_mbs_sess_find_by_id(id) == NULL);
            nodes_remove();
            continue;
        }
        if (round == 0) {
            restoration_answer(s, leg_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0x333);
            CHECK(num_sent == 1 && sent[0].type == OGS_PFCP_SESSION_DELETION_REQUEST_TYPE && sent[0].node == &nodes[1]);
            CHECK(sent[0].seid == 0x333 && sent[0].local_seid == leg_seid && smf_mbs_sess_num_n4mb(s) == 2);
            deletion_answer(s, leg_seid);
        } else {
            restoration_answer(s, leg_seid, OGS_PFCP_CAUSE_REQUEST_REJECTED, 0);
            CHECK(num_sent == 0);
        }
        CHECK(smf_mbs_sess_num_n4mb(s) == 1 && first_leg(s) == NULL && smf_mbs_sess_find_by_seid(leg_seid) == NULL);
        CHECK(smf_mbs_sess_find_by_id(s->id) == s && !s->release_triggered);

        session_drop(s);
        nodes_remove();
    }
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_7ba40fb27217_the_session_has_an_n4mb_session_at_each_mb_upf();
    test_7ba40fb27217_the_create_is_answered_when_every_mb_upf_has_answered();
    test_7ba40fb27217_a_leg_that_fails_the_create();
    test_7ba40fb27217_a_change_of_the_session_goes_to_every_mb_upf();
    test_7ba40fb27217_the_session_is_deleted_at_every_mb_upf();
    test_a_tmgi_expiry_during_the_create_waits_for_the_up_f_seids();
    test_no_deletion_goes_to_an_mb_upf_without_up_f_seid();
    test_7ba40fb27217_an_amf_is_given_the_transfer_of_the_mb_upf_of_its_tracking_area();
    test_7ba40fb27217_the_dl_tunnel_of_an_ng_ran_goes_to_the_mb_upf_of_its_amf();
    test_7ba40fb27217_the_pfcp_session_of_a_leg_is_restored_after_the_restart_of_its_mb_upf();
    test_7ba40fb27217_the_pfcp_session_of_a_leg_goes_to_an_alternative_mb_upf_when_its_mb_upf_fails();
    test_7ba40fb27217_an_n3mb_path_failure_is_of_the_mb_upf_that_sends_to_the_ng_ran();
    test_7ba40fb27217_a_context_update_has_the_transfer_of_the_mb_upf_of_the_amf();
    test_7ba40fb27217_a_multicast_context_update_has_the_transport_of_the_mb_upf_of_the_consumer();
    test_7ba40fb27217_a_context_subscriber_has_the_transport_of_the_mb_upf_of_its_tracking_areas();
    test_f08_an_area_that_grows_has_the_mb_upf_of_its_new_part_establish_first();
    test_f08_an_mb_upf_that_refuses_fails_the_update();
    test_f08_an_mb_upf_that_serves_nothing_of_the_new_area_is_released();
    test_f08_an_area_that_moves_changes_the_mb_upfs();
    test_f08_an_update_that_is_refused_after_its_mb_upfs_took_the_session_releases_them();
    test_f08_mb_upfs_of_an_update_that_is_refused_are_released();
    test_f09_a_restart_or_failure_during_the_create_does_not_start_a_second_establishment();
    test_f09_a_release_during_the_restoration_deletes_the_pfcp_session_that_the_mb_upf_made();
    test_f09_an_update_is_refused_when_an_mb_upf_restarted_while_it_waited();
    test_f09_a_release_waits_for_an_mb_upf_that_is_being_released();
    test_f09_an_mb_upf_released_while_its_pfcp_session_is_restored_has_it_deleted();

    answer_clear();
    printf("smf-mbs-legs: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
