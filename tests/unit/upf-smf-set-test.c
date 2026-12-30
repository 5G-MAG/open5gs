/*
 * Unit test of the PFCP associations of the UPF with the SMFs of an SMF set (TS 29.244 V19.6.0 clause 5.22.3, MPAS). The SMFs
 * are sockets of the loopback, and the UPF runs its state machines with what they send.
 * Runs on its own with `meson test upf-smf-set`.
 */

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-gtp.h"
#include "ogs-pfcp.h"
#include "context.h"
#include "event.h"
#include "gtp-path.h"
#include "n19mb.h"
#include "pfcp-path.h"
#include "smf-set.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define PFCP_PORT 32153
#define UPF_ADDR "127.0.0.7"
#define SET_1 "smfset1.example"
#define SET_2 "smfset2.example"

static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 64\n"
    "upf:\n"
    "  smf_set: true\n"
    "  pfcp:\n    server:\n      - address: 127.0.0.7\n        port: 32153\n"
    "  gtpu:\n    server:\n      - address: 127.0.0.7\n"
    "  session:\n    - subnet: 10.45.0.0/16\n      gateway: 10.45.0.1\n    - subnet: 2001:db8:cafe::/48\n"
    "      gateway: 2001:db8:cafe::1\n";

static ogs_fsm_t upf_sm;

static int setup(void)
{
    char dir[] = "/tmp/upf-smf-set-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "upf-smf-set", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/upf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("upf") != OGS_OK) return OGS_ERROR;
    upf_metrics_init();
    ogs_gtp_context_init(OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    upf_context_init();
    upf_event_init();
    upf_gtp_init();
    if (ogs_pfcp_xact_init() != OGS_OK) return OGS_ERROR;
    if (ogs_gtp_context_parse_config("upf", "smf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("upf", "smf") != OGS_OK) return OGS_ERROR;
    if (upf_context_parse_config() != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_ue_pool_generate() != OGS_OK) return OGS_ERROR;
    ogs_pfcp_self()->pfcp_port = PFCP_PORT;
    return upf_pfcp_open();
}

/* === The SMFs ========================================================= */

/* The SMF number n has the address 127.0.0.4n */
#define NUM_OF_SMF 5

typedef struct smf_s {
    int fd;
    /* the last message, but for heartbeats */
    ogs_pkbuf_t *pkbuf;
    ogs_pfcp_message_t *message;
    int num;                    /* since forget() */
} smf_t;
static smf_t smf[NUM_OF_SMF];
static uint32_t sequence_number = 100;

static uint32_t addr_of(int n)
{
    return htobe32(0x7f000028 + n);
}

static void smf_open(int n)
{
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htobe16(PFCP_PORT), .sin_addr.s_addr = addr_of(n) };

    smf[n].fd = socket(AF_INET, SOCK_DGRAM, 0);
    ogs_assert(smf[n].fd >= 0 && bind(smf[n].fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
}

static void forget(void)
{
    int n;

    for (n = 0; n < NUM_OF_SMF; n++) {
        if (smf[n].message)
            ogs_pfcp_message_free(smf[n].message);
        if (smf[n].pkbuf)
            ogs_pkbuf_free(smf[n].pkbuf);
        smf[n].message = NULL;
        smf[n].pkbuf = NULL;
        smf[n].num = 0;
    }
}

static void upf_runs(void)
{
    upf_event_t *e = NULL;

    while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK) {
        upf_state_operational(&upf_sm, e);
        upf_event_free(e);
    }
}

static void smfs_receive(void)
{
    uint8_t buf[4096];
    ssize_t len;
    int n;

    for (n = 0; n < NUM_OF_SMF; n++) {
        while (smf[n].fd && (len = recv(smf[n].fd, buf, sizeof(buf), MSG_DONTWAIT)) > 0) {
            if (buf[1] == OGS_PFCP_HEARTBEAT_REQUEST_TYPE)
                continue;
            if (smf[n].message)
                ogs_pfcp_message_free(smf[n].message);
            if (smf[n].pkbuf)
                ogs_pkbuf_free(smf[n].pkbuf);
            smf[n].pkbuf = ogs_pkbuf_alloc(NULL, len);
            ogs_assert(smf[n].pkbuf);
            ogs_pkbuf_put_data(smf[n].pkbuf, buf, len);
            smf[n].message = ogs_pfcp_parse_msg(smf[n].pkbuf);
            ogs_assert(smf[n].message);
            smf[n].num++;
        }
    }
}

/* An IE that ogs_pfcp_build_msg() cannot encode, in the next message */
static const uint8_t *extra_ie;
static int extra_ie_len;

static void send_from(int n, ogs_pfcp_message_t *message, uint8_t type, uint64_t seid, uint32_t sqn)
{
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htobe16(PFCP_PORT), .sin_addr.s_addr = inet_addr(UPF_ADDR) };
    bool of_session = type >= OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
    ogs_pkbuf_t *pkbuf = NULL;
    uint8_t buf[4096], *p = NULL;
    int header_len = of_session ? 16 : 8, i, len;

    message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(message);
    ogs_assert(pkbuf);
    ogs_free(message);
    ogs_pkbuf_push(pkbuf, header_len);
    len = pkbuf->len + extra_ie_len;
    ogs_assert(len <= (int)sizeof(buf));
    memcpy(buf, pkbuf->data, pkbuf->len);
    if (extra_ie_len)
        memcpy(buf + pkbuf->len, extra_ie, extra_ie_len);
    extra_ie_len = 0;
    ogs_pkbuf_free(pkbuf);
    p = buf;
    memset(p, 0, header_len);
    p[0] = 0x20 | of_session;
    p[1] = type;
    p[2] = (len - 4) >> 8;
    p[3] = len - 4;
    if (of_session) {
        for (i = 0; i < 8; i++)
            p[4 + i] = seid >> (56 - 8 * i);
        p += 8;
    }
    p[4] = sqn >> 16;
    p[5] = sqn >> 8;
    p[6] = sqn;
    ogs_assert(sendto(smf[n].fd, buf, len, 0, (struct sockaddr *)&addr, sizeof(addr)) == len);
    ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(500));
    upf_runs();
    smfs_receive();
}

static uint32_t sqn_of(int n)
{
    return smf[n].message ? be32toh(smf[n].message->h.sqn) >> 8 : 0;
}

/* The octets that the IEs point to */
static struct {
    ogs_pfcp_node_id_t node_id;
    uint8_t set_id[64], alternative[OGS_PFCP_MAX_NUM_OF_ALTERNATIVE_SMF][5], features;
    ogs_pfcp_f_seid_t f_seid;
    ogs_pfcp_ue_ip_addr_t ue_ip;
} ie;

static void put_node_id(ogs_pfcp_tlv_node_id_t *message, int n)
{
    memset(&ie.node_id, 0, sizeof(ie.node_id));
    ie.node_id.type = OGS_PFCP_NODE_ID_IPV4;
    ie.node_id.addr = addr_of(n);
    message->presence = 1;
    message->data = &ie.node_id;
    message->len = 5;
}

static void put_set_id(ogs_pfcp_tlv_smf_set_id_t *message, const char *set_id)
{
    memset(ie.set_id, 0, sizeof(ie.set_id));
    message->presence = 1;
    message->data = ie.set_id;
    message->len = 1 + ogs_fqdn_build((char *)ie.set_id + 1, set_id, strlen(set_id));
}

/* \p n negative: without the PPE flag */
static void put_alternative(ogs_pfcp_tlv_alternative_smf_ip_address_t *message, int i, int n)
{
    uint32_t addr = addr_of(abs(n));

    ie.alternative[i][0] = 0x02 | (n > 0 ? 0x04 : 0);
    memcpy(ie.alternative[i] + 1, &addr, 4);
    message->presence = 1;
    message->data = ie.alternative[i];
    message->len = 5;
}

/* \p alternative ends with 0 */
static void put_alternatives(ogs_pfcp_tlv_alternative_smf_ip_address_t *message, const int *alternative)
{
    int i;

    for (i = 0; alternative[i]; i++)
        put_alternative(&message[i], i, alternative[i]);
}

static void put_f_seid(ogs_pfcp_tlv_f_seid_t *message, int n, uint64_t seid)
{
    memset(&ie.f_seid, 0, sizeof(ie.f_seid));
    ie.f_seid.ipv4 = 1;
    ie.f_seid.addr = addr_of(n);
    ie.f_seid.seid = htobe64(seid);
    message->presence = 1;
    message->data = &ie.f_seid;
    message->len = 13;
}

/* \p set_id NULL: without the MPAS feature */
static void associate_with(int n, const char *set_id, const int *alternative)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_association_setup_request_t *req = &message->pfcp_association_setup_request;
    ogs_pfcp_cp_function_features_t features;

    put_node_id(&req->node_id, n);
    req->recovery_time_stamp.presence = 1;
    req->recovery_time_stamp.u32 = 1;
    memset(&features, 0, sizeof(features));
    features.mpas = set_id != NULL;
    req->cp_function_features.presence = 1;
    req->cp_function_features.u8 = features.octet5;
    if (set_id)
        put_set_id(&req->smf_set_id, set_id);
    put_alternatives(req->alternative_smf_ip_address, alternative);
    send_from(n, message, OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE, 0, ++sequence_number);
}

/* \p alternative 0: none */
static void associate(int n, const char *set_id, int alternative)
{
    associate_with(n, set_id, (int[]){ alternative, 0 });
}

static uint8_t update_with(int n, const char *set_id, const int *alternative)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_association_update_request_t *req = &message->pfcp_association_update_request;

    forget();
    put_node_id(&req->node_id, n);
    if (set_id)
        put_set_id(&req->smf_set_id, set_id);
    put_alternatives(req->alternative_smf_ip_address, alternative);
    send_from(n, message, OGS_PFCP_ASSOCIATION_UPDATE_REQUEST_TYPE, 0, ++sequence_number);
    if (!smf[n].message || smf[n].message->h.type != OGS_PFCP_ASSOCIATION_UPDATE_RESPONSE_TYPE ||
            !smf[n].message->pfcp_association_update_response.node_id.presence)
        return 0;
    return smf[n].message->pfcp_association_update_response.cause.u8;
}

static uint8_t update(int n, const char *set_id)
{
    return update_with(n, set_id, (int[]){ 0 });
}

static uint8_t release(int n)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));

    forget();
    put_node_id(&message->pfcp_association_release_request.node_id, n);
    send_from(n, message, OGS_PFCP_ASSOCIATION_RELEASE_REQUEST_TYPE, 0, ++sequence_number);
    if (!smf[n].message || smf[n].message->h.type != OGS_PFCP_ASSOCIATION_RELEASE_RESPONSE_TYPE ||
            !smf[n].message->pfcp_association_release_response.node_id.presence)
        return 0;
    return smf[n].message->pfcp_association_release_response.cause.u8;
}

static ogs_pfcp_node_t *node_of(int n)
{
    ogs_pfcp_node_t *node = NULL;

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node)
        if (node->addr_list && node->addr_list->sin.sin_addr.s_addr == addr_of(n))
            return node;
    return NULL;
}

/* No answer to the heartbeats */
static void fails(int n)
{
    upf_event_t *e = upf_event_new(UPF_EVT_N4_NO_HEARTBEAT);

    e->pfcp_node = node_of(n);
    ogs_assert(e->pfcp_node);
    upf_state_operational(&upf_sm, e);
    upf_event_free(e);
    smfs_receive();
}

/* The reports that the SMF \p n has not answered */
static int num_of_reports_to(int n)
{
    ogs_pfcp_xact_t *xact = NULL;
    int num = 0;

    ogs_list_for_each(&node_of(n)->local_list, xact)
        if (xact->seq[0].type == OGS_PFCP_SESSION_REPORT_REQUEST_TYPE)
            num++;
    return num;
}

/* The SMF \p n does not answer the last report */
static void does_not_answer(int n)
{
    ogs_pfcp_xact_t *xact = NULL, *last = NULL;

    ogs_list_for_each(&node_of(n)->local_list, xact)
        if (xact->seq[0].type == OGS_PFCP_SESSION_REPORT_REQUEST_TYPE)
            last = xact;
    CHECK(last != NULL);
    if (!last)
        return;
    last->cb(last, last->data);
    ogs_pfcp_xact_delete(last);
    smfs_receive();
}

/* === PFCP sessions ==================================================== */

static upf_sess_t *establish(int n, uint64_t seid)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_session_establishment_request_t *req = &message->pfcp_session_establishment_request;
    ogs_pfcp_f_seid_t f_seid;
    int i;

    put_node_id(&req->node_id, n);
    put_f_seid(&req->cp_f_seid, n, seid);
    memset(&ie.ue_ip, 0, sizeof(ie.ue_ip));
    ie.ue_ip.chv4 = ie.ue_ip.chv6 = 1;
    ie.ue_ip.sd = 1;
    for (i = 0; i < 2; i++) {
        req->create_pdr[i].presence = 1;
        req->create_pdr[i].pdr_id.presence = 1;
        req->create_pdr[i].pdr_id.u16 = i + 1;
        req->create_pdr[i].precedence.presence = 1;
        req->create_pdr[i].precedence.u32 = 255;
        req->create_pdr[i].pdi.presence = 1;
        req->create_pdr[i].pdi.source_interface.presence = 1;
        req->create_pdr[i].pdi.source_interface.u8 = OGS_PFCP_INTERFACE_CORE;
        req->create_pdr[i].pdi.ue_ip_address.presence = 1;
        req->create_pdr[i].pdi.ue_ip_address.data = &ie.ue_ip;
        req->create_pdr[i].pdi.ue_ip_address.len = 1;
        req->create_pdr[i].far_id.presence = 1;
        req->create_pdr[i].far_id.u32 = 1;
    }
    req->create_far[0].presence = 1;
    req->create_far[0].far_id.presence = 1;
    req->create_far[0].far_id.u32 = 1;
    req->create_far[0].apply_action.presence = 1;
    req->create_far[0].apply_action.u16 = OGS_PFCP_APPLY_ACTION_DROP;
    req->pdn_type.presence = 1;
    req->pdn_type.u8 = OGS_PDU_SESSION_TYPE_IPV4V6;
    forget();
    send_from(n, message, OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE, 0, ++sequence_number);

    f_seid = ie.f_seid;
    f_seid.seid = seid;
    return upf_sess_find_by_smf_n4_f_seid(&f_seid);
}

static upf_mbs_sess_t *mbs_session(int n, uint64_t seid)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    upf_mbs_sess_t *mbs_sess = NULL;

    put_f_seid(&message->pfcp_session_establishment_request.cp_f_seid, n, seid);
    mbs_sess = upf_mbs_sess_add_by_message(message);
    ogs_assert(mbs_sess);
    OGS_SETUP_PFCP_NODE(mbs_sess, node_of(n));
    ogs_free(message);
    return mbs_sess;
}

/* A PFCP Session Modification Request with nothing but who controls the PFCP session: \p seid 0 for no CP F-SEID, \p address the
 * SMF that has its address. Returns the cause of the response. */
static uint8_t modify(int n, uint64_t up_seid, bool node_id, uint64_t seid, int address)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_session_modification_request_t *req = &message->pfcp_session_modification_request;

    if (node_id)
        put_node_id(&req->node_id, n);
    if (seid)
        put_f_seid(&req->cp_f_seid, address, seid);
    req->pfcpsmreq_flags.presence = 1;
    forget();
    send_from(n, message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE, up_seid, ++sequence_number);
    if (!smf[n].message || smf[n].message->h.type != OGS_PFCP_SESSION_MODIFICATION_RESPONSE_TYPE)
        return 0;
    return smf[n].message->pfcp_session_modification_response.cause.u8;
}

/* The SMF \p n answers the last report. \p seid 0: no CP F-SEID. \p other: the SMF that took the session over, or the one to go to */
static void answer_report(int n, int from, uint64_t up_seid, uint8_t cause, uint64_t seid, int other)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_session_report_response_t *rsp = &message->pfcp_session_report_response;
    uint32_t sqn = sqn_of(n);

    rsp->cause.presence = 1;
    rsp->cause.u8 = cause;
    if (seid) {
        put_f_seid(&rsp->cp_f_seid, other, seid);
        put_node_id(&rsp->node_id, other);
    }
    if (cause == OGS_PFCP_CAUSE_REDIRECTION_REQUESTED && other)
        put_alternative(&rsp->alternative_smf_ip_address, 0, -other);
    forget();
    send_from(from, message, OGS_PFCP_SESSION_REPORT_RESPONSE_TYPE, up_seid, sqn);
}

/* The only message that the SMF \p n got is a report with the SEID 0, the \p old CP F-SEID, of the SMF \p old_n, and \p reason */
static bool asked_to_take_over(int n, int old_n, uint64_t old, int reason)
{
    ogs_pfcp_session_report_request_t *req = NULL;
    ogs_pfcp_f_seid_t f_seid;

    if (smf[n].num != 1 || smf[n].message->h.type != OGS_PFCP_SESSION_REPORT_REQUEST_TYPE)
        return false;
    req = &smf[n].message->pfcp_session_report_request;
    if (smf[n].message->h.seid || !req->old_cp_f_seid.presence || req->old_cp_f_seid.len != 13)
        return false;
    memcpy(&f_seid, req->old_cp_f_seid.data, 13);
    if (reason ? !req->smf_change_reason.presence || *(uint8_t *)req->smf_change_reason.data != reason :
            req->smf_change_reason.presence)
        return false;
    return f_seid.ipv4 && f_seid.addr == addr_of(old_n) && be64toh(f_seid.seid) == old;
}

static bool only_asks_for_the_change(int n)
{
    return smf[n].message->pfcp_session_report_request.report_type.u8 == 0x40;     /* UISR */
}

static void report_downlink_data(upf_sess_t *sess, upf_mbs_sess_t *mbs_sess)
{
    ogs_pfcp_user_plane_report_t report;

    memset(&report, 0, sizeof(report));
    report.type.downlink_data_report = 1;
    report.downlink_data.pdr_id = 1;
    forget();
    CHECK((sess ? upf_pfcp_send_session_report_request(sess, &report) :
                upf_pfcp_n4mb_send_session_report_request(mbs_sess, &report)) == OGS_OK);
    smfs_receive();
}

static bool has_downlink_data(int n)
{
    return smf[n].message && smf[n].message->h.type == OGS_PFCP_SESSION_REPORT_REQUEST_TYPE &&
        smf[n].message->pfcp_session_report_request.downlink_data_report.pdr_id.u16 == 1;
}

/* === Tests ============================================================ */

static void two_sessions(int n, uint64_t seid)
{
    CHECK(establish(n, seid) != NULL);
    mbs_session(n, seid + 1);
}

/* The PFCP sessions of the SMF 1, of both kinds */
static int num_of_sessions(void)
{
    upf_mbs_sess_t *mbs_sess = NULL;
    upf_sess_t *sess = NULL;
    int num = 0;

    ogs_list_for_each(&upf_self()->sess_list, sess)
        num += sess->pfcp_node == node_of(1);
    ogs_list_for_each(&upf_self()->upf_mbs_sess_list, mbs_sess)
        num += mbs_sess->pfcp_node == node_of(1);
    return num;
}

/* TS 29.244 V19.6.0 clause 6.2.7.2.2: the UP function “shall send a PFCP Association Update Response with an appropriate error
 * cause if the Node ID is not known by the UP Function”
 *
 * TS 29.244 V19.6.0 clause 6.2.8.3: “shall delete all the PFCP sessions related to that PFCP association locally” */
static void test_update_and_release_of_an_association(void)
{
    ogs_pfcp_up_function_features_t features;

    CHECK(update(1, NULL) == OGS_PFCP_CAUSE_NO_ESTABLISHED_PFCP_ASSOCIATION);
    CHECK(release(1) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);

    forget();
    associate(1, NULL, 0);
    CHECK(smf[1].message && smf[1].message->h.type == OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE);
    memset(&features, 0, sizeof(features));
    if (smf[1].message)
        memcpy(&features, smf[1].message->pfcp_association_setup_response.up_function_features.data, 4);
    CHECK(features.mpas && features.ueip && !features.sset);
    CHECK(update(1, NULL) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);

    associate(2, NULL, 0);
    CHECK(establish(1, 11) && establish(2, 21));
    mbs_session(1, 12);
    CHECK(release(1) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && smf[1].num == 1 && smf[2].num == 0);
    CHECK(ogs_list_count(&upf_self()->sess_list) == 1 && ogs_list_count(&upf_self()->upf_mbs_sess_list) == 0);
    CHECK(update(1, NULL) == OGS_PFCP_CAUSE_NO_ESTABLISHED_PFCP_ASSOCIATION);

    /* also when the SMF failed before it */
    associate(1, NULL, 0);
    two_sessions(1, 11);
    fails(1);
    CHECK(num_of_sessions() == 2);
    CHECK(release(1) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && num_of_sessions() == 0);

    /* without an SMF set, the PFCP sessions wait for the SMF that does not answer */
    fails(2);
    CHECK(ogs_list_count(&upf_self()->sess_list) == 1);
    associate(2, NULL, 0);
    release(2);
    CHECK(ogs_list_count(&upf_self()->sess_list) == 0);
}

static void heartbeat(int n, uint32_t recovery_time_stamp)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));

    message->pfcp_heartbeat_request.recovery_time_stamp.presence = 1;
    message->pfcp_heartbeat_request.recovery_time_stamp.u32 = recovery_time_stamp;
    send_from(n, message, OGS_PFCP_HEARTBEAT_REQUEST_TYPE, 0, ++sequence_number);
}

/* The PFCP Session Retention Information with the CP PFCP Entity IP Addresses of two SMFs, 0 for none. Returns the PSREI flag of the
 * answer, -1 without an answer that accepts. */
static int associate_retaining(int n, int first, int second)
{
    static uint8_t ie_buf[4 + 2 * 9];
    ogs_pfcp_association_setup_response_t *rsp = NULL;
    const int address[] = { first, second };
    uint8_t *p = ie_buf + 4;
    int i;

    for (i = 0; i < 2; i++) {
        uint32_t addr = addr_of(address[i]);

        if (!address[i])
            continue;
        memcpy(p, (uint8_t[]){ 0, 185, 0, 5, 0x02 }, 5);
        memcpy(p + 5, &addr, 4);
        p += 9;
    }
    memcpy(ie_buf, (uint8_t[]){ 0, 183, 0, p - ie_buf - 4 }, 4);
    extra_ie = ie_buf;
    extra_ie_len = p - ie_buf;
    forget();
    associate(n, NULL, 0);
    if (!smf[n].message || smf[n].message->h.type != OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE)
        return -1;
    rsp = &smf[n].message->pfcp_association_setup_response;
    if (rsp->cause.u8 != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        return -1;
    return rsp->pfcpasrsp_flags.presence && rsp->pfcpasrsp_flags.len == 1 && (*(uint8_t *)rsp->pfcpasrsp_flags.data & 0x01);
}

/* TS 29.244 V19.6.0 clause 6.2.6.2.2: “retain the PFCP sessions that were established with the existing PFCP association and that are
 * requested to be retained, if the PFCP Session Retention Information IE was received in the request; otherwise, delete the PFCP
 * sessions that were established with the existing PFCP association” */
static void test_association_over_an_existing_one(void)
{
    ogs_pfcp_association_setup_response_t *rsp = NULL;

    associate(1, NULL, 0);
    associate(2, NULL, 0);
    heartbeat(1, 10);
    two_sessions(1, 11);
    two_sessions(2, 21);
    forget();
    associate(1, NULL, 0);
    CHECK(num_of_sessions() == 0);
    CHECK(ogs_list_count(&upf_self()->sess_list) == 1 && ogs_list_count(&upf_self()->upf_mbs_sess_list) == 1);
    CHECK(smf[1].message && smf[1].message->h.type == OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE);
    if (smf[1].message) {
        rsp = &smf[1].message->pfcp_association_setup_response;
        CHECK(rsp->cause.u8 == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && !rsp->pfcpasrsp_flags.presence);
    }
    release(2);

    /* the restart that made the SMF ask does not end the PFCP sessions of the new association, another one does */
    two_sessions(1, 11);
    heartbeat(1, 20);
    CHECK(num_of_sessions() == 2);
    heartbeat(1, 30);
    CHECK(num_of_sessions() == 0);

    /* all of them, those of the SMF's own address, and those of another one */
    two_sessions(1, 11);
    CHECK(associate_retaining(1, 0, 0) == 1 && num_of_sessions() == 2);
    CHECK(associate_retaining(1, 1, 0) == 1 && num_of_sessions() == 2);
    CHECK(associate_retaining(1, 3, 1) == 1 && num_of_sessions() == 2);
    CHECK(associate_retaining(1, 3, 0) == 1 && num_of_sessions() == 0);

    /* after a failure, with the PFCP sessions and without them */
    two_sessions(1, 11);
    fails(1);
    CHECK(associate_retaining(1, 0, 0) == 1 && num_of_sessions() == 2);
    fails(1);
    associate(1, NULL, 0);
    CHECK(num_of_sessions() == 0);
    fails(1);
    CHECK(associate_retaining(1, 0, 0) == 0);

    /* the heartbeats have told of a restart */
    two_sessions(1, 11);
    node_of(1)->restoration_required = true;
    CHECK(associate_retaining(1, 0, 0) == 0 && num_of_sessions() == 0);
    two_sessions(1, 11);
    CHECK(release(1) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && num_of_sessions() == 0);
    CHECK(associate_retaining(1, 0, 0) == 0);
    release(1);
}

/* TS 29.244 V19.6.0 clause 5.21.3.1: “the UP function shall always return the full list of UE IP address/prefix in the UE IP
 * Address IE(s) it has assigned to the PDR(s)” */
static void test_ue_ip_address_that_the_upf_chooses(void)
{
    ogs_pfcp_session_establishment_response_t *rsp = NULL;
    ogs_pfcp_ue_ip_addr_t first, second;
    upf_sess_t *sess = NULL, *other = NULL;

    associate(1, NULL, 0);
    sess = establish(1, 11);
    CHECK(sess && sess->ipv4 && sess->ipv6);
    CHECK(smf[1].message && smf[1].message->h.type == OGS_PFCP_SESSION_ESTABLISHMENT_RESPONSE_TYPE);
    if (!sess || !smf[1].message)
        return;
    rsp = &smf[1].message->pfcp_session_establishment_response;
    CHECK(rsp->cause.u8 == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(rsp->created_pdr[0].ue_ip_address.len == 21 && rsp->created_pdr[1].ue_ip_address.len == 21);
    if (rsp->created_pdr[1].ue_ip_address.len == 21) {
        memcpy(&first, rsp->created_pdr[0].ue_ip_address.data, 21);
        memcpy(&second, rsp->created_pdr[1].ue_ip_address.data, 21);
        CHECK(first.ipv4 && first.ipv6 && !first.chv4 && !first.chv6 && memcmp(&first, &second, 21) == 0);
        CHECK(first.both.addr == sess->ipv4->addr[0] && (be32toh(first.both.addr) >> 16) == ((10 << 8) | 45));
        CHECK(memcmp(first.both.addr6, sess->ipv6->addr, 16) == 0 && first.both.addr6[0] == 0x20);
        CHECK(upf_sess_find_by_ipv4(first.both.addr) == sess);
    }
    other = establish(1, 12);
    CHECK(other && other->ipv4->addr[0] != sess->ipv4->addr[0]);
    release(1);
}

/* TS 29.244 V19.6.0 clause 5.6.2: “The SEID uniquely identifies a PFCP session at an IP address of a PFCP entity.” Two SMFs may give
 * the same one. */
static void test_same_seid_of_two_smfs(void)
{
    ogs_pfcp_f_seid_t f_seid;
    upf_sess_t *sess[3];
    uint64_t up_seid;
    int n;

    associate(1, NULL, 0);
    associate(2, NULL, 0);
    sess[1] = establish(1, 77);
    sess[2] = establish(2, 77);
    CHECK(sess[1] && sess[2] && sess[1] != sess[2]);
    CHECK(ogs_list_count(&upf_self()->sess_list) == 2);
    if (!sess[1] || !sess[2])
        return;

    memset(&f_seid, 0, sizeof(f_seid));
    f_seid.ipv4 = 1;
    f_seid.seid = 77;
    for (n = 1; n <= 2; n++) {
        f_seid.addr = addr_of(n);
        CHECK(upf_sess_find_by_smf_n4_f_seid(&f_seid) == sess[n] && sess[n]->pfcp_node == node_of(n));
        report_downlink_data(sess[n], NULL);
        CHECK(smf[n].num == 1 && smf[3 - n].num == 0 && smf[n].message->h.seid == 77);
        answer_report(n, n, sess[n]->upf_n4_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0, 0);
    }

    /* the end of one leaves the other */
    up_seid = sess[2]->upf_n4_seid;
    CHECK(release(1) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(upf_sess_find_by_smf_n4_f_seid(&f_seid) == sess[2]);
    CHECK(modify(2, up_seid, false, 0, 0) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && smf[2].message->h.seid == 77);
    release(2);
    CHECK(ogs_list_count(&upf_self()->sess_list) == 0);
}

/* TS 29.244 V19.6.0 clause 5.6.2: “The SEID uniquely identifies a PFCP session at an IP address of a PFCP entity.” One PFCP session is
 * not established again as one of the other kind. */
static void test_same_f_seid_of_a_pdu_session_and_an_mbs_session(void)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));

    associate(1, NULL, 0);
    CHECK(establish(1, 11) != NULL);
    put_f_seid(&message->pfcp_session_establishment_request.cp_f_seid, 1, 11);
    CHECK(upf_mbs_sess_add_by_message(message) == NULL);
    ogs_free(message);

    mbs_session(1, 12);
    establish(1, 12);
    CHECK(smf[1].message && smf[1].message->h.type == OGS_PFCP_SESSION_ESTABLISHMENT_RESPONSE_TYPE &&
            smf[1].message->pfcp_session_establishment_response.cause.u8 != OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(ogs_list_count(&upf_self()->sess_list) == 1 && ogs_list_count(&upf_self()->upf_mbs_sess_list) == 1);
    release(1);
}

/* TS 29.244 V19.6.0 clause 5.22.3: “any PFCP sessions that were still served by this SMF shall be maintained by the SMF set and the
 * UPF if there is at least one PFCP association remaining established between the UPF and another SMF of the SMF set” */
static void test_release_in_a_set(void)
{
    upf_sess_t *sess = NULL;
    upf_mbs_sess_t *mbs_sess = NULL;

    associate(3, SET_2, 0);
    associate(1, SET_1, 0);
    associate(2, SET_1, 0);
    sess = establish(1, 11);
    ogs_assert(sess);
    CHECK(release(1) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(asked_to_take_over(2, 1, 11, 0) && only_asks_for_the_change(2) && smf[3].num == 0);
    /* what there is to report meanwhile goes to the new one too */
    answer_report(2, 2, sess->upf_n4_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 22, 2);
    CHECK(sess->smf_n4_f_seid.seid == 22 && sess->smf_n4_f_seid.ip.addr == addr_of(2));
    report_downlink_data(sess, NULL);
    CHECK(smf[2].num == 1 && smf[2].message->h.seid == 22 && has_downlink_data(2));
    CHECK(smf[2].message && !smf[2].message->pfcp_session_report_request.old_cp_f_seid.presence);

    mbs_sess = mbs_session(2, 23);
    associate(1, SET_1, 0);
    CHECK(release(2) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && smf[1].num == 2);
    CHECK(sess->pfcp_node == node_of(1) && mbs_sess->pfcp_node == node_of(1));
    report_downlink_data(NULL, mbs_sess);
    CHECK(asked_to_take_over(1, 2, 23, 0) && has_downlink_data(1));
    answer_report(1, 1, mbs_sess->upf_n4mb_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 13, 1);
    CHECK(mbs_sess->smf_n4mb_f_seid.seid == 13 && !mbs_sess->smf_control.moved);

    /* the last one */
    CHECK(release(1) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && smf[2].num == 0 && smf[3].num == 0);
    CHECK(ogs_list_count(&upf_self()->sess_list) == 0 && ogs_list_count(&upf_self()->upf_mbs_sess_list) == 0);
    release(3);
}

/* TS 23.527 V19.5.0 clause 4.4.3.2: “When a UPF detects that none of the SMF of the SMF set is responsive for a preconfigured time,
 * the UPF shall delete all the session contexts established by any SMF of the SMF set that it may have stored.” */
static void test_failure_in_a_set(void)
{
    upf_mbs_sess_t *mbs_sess = NULL;

    /* the preferred one is not the next one */
    associate(1, SET_1, 3);
    associate(2, SET_1, 0);
    associate(3, SET_1, 0);
    mbs_sess = mbs_session(1, 11);
    forget();
    fails(1);
    CHECK(asked_to_take_over(3, 1, 11, 0x01) && only_asks_for_the_change(3) && smf[2].num == 0);

    /* neither does that one */
    forget();
    does_not_answer(3);
    CHECK(smf[3].num == 0 && asked_to_take_over(2, 1, 11, 0x01) && only_asks_for_the_change(2));
    forget();
    does_not_answer(2);
    CHECK(smf[2].num == 0 && smf[3].num == 0 && mbs_sess->smf_control.moved);

    fails(2);
    CHECK(asked_to_take_over(3, 1, 11, 0x01));
    fails(3);
    CHECK(ogs_list_count(&upf_self()->upf_mbs_sess_list) == 0);
}

/* The SMF that is asked, among those of the set, for the PFCP session of the SMF 1 */
static int asked(int reason)
{
    int n, found = 0;

    for (n = 1; n < NUM_OF_SMF; n++) {
        if (!smf[n].num)
            continue;
        CHECK(!found && asked_to_take_over(n, 1, 11, reason));
        found = n;
    }
    return found;
}

static int asked_after(int n, int reason)
{
    forget();
    does_not_answer(n);
    return asked(reason);
}

/* TS 29.244 V19.6.0 table 7.4.4.1-1: “Several IEs with the same IE type may be present to represent multiple alternative (MB-)SMF IP
 * addresses.” */
static void test_several_alternatives(void)
{
    upf_mbs_sess_t *mbs_sess = NULL;

    /* the preferred ones first, then the others, then those of the set that the SMF does not name; 7 has no association */
    associate_with(1, SET_1, (int[]){ -4, 7, 3, 0 });
    associate(2, SET_1, 0);
    associate(3, SET_1, 0);
    associate(4, SET_1, 0);
    CHECK(node_of(1)->num_of_alternative_smf == 3);
    mbs_sess = mbs_session(1, 11);
    forget();
    fails(1);
    CHECK(asked(0x01) == 3);
    CHECK(asked_after(3, 0x01) == 4);
    CHECK(asked_after(4, 0x01) == 2);
    CHECK(asked_after(2, 0x01) == 0 && mbs_sess->smf_control.moved);
    CHECK(release(2) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && asked_to_take_over(3, 1, 11, 0));
    CHECK(asked_after(3, 0) == 4);

    /* other ones for the same association, after a preferred one that does not answer the report itself */
    answer_report(4, 4, mbs_sess->upf_n4mb_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0, 0);
    associate(1, SET_1, 0);
    associate(2, SET_1, 0);
    upf_mbs_sess_remove(mbs_sess);
    mbs_sess = mbs_session(1, 11);
    CHECK(update_with(1, NULL, (int[]){ 3, 4, 0 }) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(update_with(1, NULL, (int[]){ -3, 4, 0 }) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(node_of(1)->num_of_alternative_smf == 2);
    CHECK(update(1, NULL) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && node_of(1)->num_of_alternative_smf == 2);
    report_downlink_data(NULL, mbs_sess);
    CHECK(asked_after(1, 0x01) == 4 && has_downlink_data(4));
    CHECK(asked_after(4, 0x01) == 3 && has_downlink_data(3));
    CHECK(asked_after(3, 0x01) == 2 && has_downlink_data(2));
    answer_report(2, 2, mbs_sess->upf_n4mb_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 0, 0);

    /* a new association without any has none */
    associate(1, SET_1, 0);
    CHECK(node_of(1)->num_of_alternative_smf == 0);
    release(1);
    release(2);
    release(3);
    release(4);
    CHECK(ogs_list_count(&upf_self()->upf_mbs_sess_list) == 0);
}

/* TS 29.244 V19.6.0 clause 5.22.3: “When sending the redirected request to another PFCP entity pertaining to the same SMF or to the
 * new SMF, the UPF shall set the SEID field to zero in the header of the PFCP request and include the CP F-SEID assigned by the
 * previous SMF in the request.” */
static void test_answers_to_a_report(void)
{
    upf_mbs_sess_t *mbs_sess = NULL;
    int num;

    associate(1, SET_1, 0);
    associate(2, SET_1, 0);
    associate(3, SET_1, 0);
    associate(4, SET_2, 0);
    mbs_sess = mbs_session(1, 11);
    report_downlink_data(NULL, mbs_sess);
    CHECK(smf[1].num == 1 && smf[1].message->h.seid == 11);
    answer_report(1, 1, mbs_sess->upf_n4mb_seid, OGS_PFCP_CAUSE_REDIRECTION_REQUESTED, 0, 3);
    CHECK(smf[1].num == 0 && smf[2].num == 0 && asked_to_take_over(3, 1, 11, 0) && has_downlink_data(3));

    /* it sends the request to another one, that answers */
    num = num_of_reports_to(3);
    answer_report(3, 2, mbs_sess->upf_n4mb_seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 22, 2);
    CHECK(mbs_sess->pfcp_node == node_of(2) && mbs_sess->smf_n4mb_f_seid.seid == 22 && !mbs_sess->smf_control.moved);
    CHECK(num_of_reports_to(3) == num - 1);

    /* not to an SMF of another set, nor without an address */
    report_downlink_data(NULL, mbs_sess);
    answer_report(2, 2, mbs_sess->upf_n4mb_seid, OGS_PFCP_CAUSE_REDIRECTION_REQUESTED, 0, 4);
    CHECK(smf[4].num == 0 && mbs_sess->pfcp_node == node_of(2));
    report_downlink_data(NULL, mbs_sess);
    answer_report(2, 2, mbs_sess->upf_n4mb_seid, OGS_PFCP_CAUSE_REDIRECTION_REQUESTED, 0, 0);
    CHECK(smf[1].num == 0 && smf[3].num == 0 && mbs_sess->pfcp_node == node_of(2));

    /* the one that has the PFCP session does not answer */
    report_downlink_data(NULL, mbs_sess);
    CHECK(smf[2].num == 1 && smf[2].message->h.seid == 22);
    forget();
    does_not_answer(2);
    CHECK(asked_to_take_over(3, 2, 22, 0x01) && has_downlink_data(3));

    release(1);
    release(2);
    release(3);
    release(4);
    CHECK(ogs_list_count(&upf_self()->upf_mbs_sess_list) == 0);
}

static bool has_downlink_data_with_seid(int n, uint64_t seid)
{
    return smf[n].num == 1 && has_downlink_data(n) && smf[n].message->h.seid == seid &&
        !smf[n].message->pfcp_session_report_request.old_cp_f_seid.presence &&
        !smf[n].message->pfcp_session_report_request.smf_change_reason.presence;
}

/* The report that an SMF has not answered when it fails goes to the SMF that is asked for the PFCP session, or that has it already.
 * TS 29.244 V19.6.0 clause 5.22.3: “When sending the request to the new entity, the UPF shall set the SEID field to zero in the PFCP header of the PFCP request and include the CP F-SEID assigned by the previous SMF in the request.” */
static void test_report_in_flight_when_the_smf_fails(bool mbs)
{
    upf_sess_t *sess = NULL;
    upf_mbs_sess_t *mbs_sess = NULL;
    uint64_t seid;
    int n;

    for (n = 1; n <= 3; n++)
        associate(n, SET_1, n == 1 ? 2 : 0);
    if (mbs)
        mbs_sess = mbs_session(1, 11);
    else
        sess = establish(1, 11);
    ogs_assert(mbs ? (void *)mbs_sess : (void *)sess);
    seid = mbs ? mbs_sess->upf_n4mb_seid : sess->upf_n4_seid;
    report_downlink_data(sess, mbs_sess);
    report_downlink_data(sess, mbs_sess);
    forget();
    fails(1);
    CHECK(asked_to_take_over(2, 1, 11, 0x01) && only_asks_for_the_change(2));

    /* the other one has not answered yet */
    forget();
    does_not_answer(1);
    CHECK(asked_to_take_over(2, 1, 11, 0x01) && has_downlink_data(2));

    /* now it has the PFCP session */
    answer_report(2, 2, seid, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, 22, 2);
    forget();
    does_not_answer(1);
    CHECK(has_downlink_data_with_seid(2, 22) && !(sess ? sess->smf_control.moved : mbs_sess->smf_control.moved));

    /* a report that has the old CP F-SEID, after another SMF has taken the PFCP session over */
    forget();
    fails(2);
    CHECK(asked_to_take_over(3, 2, 22, 0x01));
    report_downlink_data(sess, mbs_sess);
    CHECK(asked_to_take_over(3, 2, 22, 0x01) && has_downlink_data(3));
    associate(1, SET_1, 0);
    CHECK(modify(1, seid, true, 33, 1) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    forget();
    does_not_answer(3);
    CHECK(smf[3].num == 0 && has_downlink_data_with_seid(1, 33));

    for (n = 1; n <= 3; n++)
        release(n);
    CHECK(ogs_list_count(&upf_self()->sess_list) == 0 && ogs_list_count(&upf_self()->upf_mbs_sess_list) == 0);
}

/* TS 29.244 V19.6.0 clause 5.22.3: “The UPF shall allow the PFCP session modification or deletion request to come from any other PFCP
 * association from the same SMF set.”
 *
 * TS 29.244 V19.6.0 clause 5.22.3: “the SMF that takes over the control of the PFCP session shall provide its own Node ID and may
 * provide a new CP F-SEID” */
static void test_another_smf_takes_over(bool mbs)
{
    upf_sess_t *sess = NULL;
    upf_mbs_sess_t *mbs_sess = NULL;
    uint64_t up_seid;

    associate(1, SET_1, 0);
    associate(2, SET_1, 0);
    associate(3, SET_2, 0);
    if (mbs)
        mbs_sess = mbs_session(1, 11);
    else
        sess = establish(1, 11);
    ogs_assert(sess || mbs_sess);
    mbs_session(1, 12);
    up_seid = sess ? sess->upf_n4_seid : mbs_sess->upf_n4mb_seid;
#define CONTROLLER (sess ? sess->pfcp_node : mbs_sess->pfcp_node)
#define CP_SEID (sess ? sess->smf_n4_f_seid.seid : mbs_sess->smf_n4mb_f_seid.seid)

    /* a request of another SMF, that does not take it over */
    CHECK(modify(2, up_seid, false, 0, 0) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && CONTROLLER == node_of(1));
    /* another SEID of the same SMF */
    CHECK(modify(1, up_seid, false, 13, 1) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && CONTROLLER == node_of(1) && CP_SEID == 13);
    CHECK(smf[1].message && smf[1].message->h.seid == 13);
    /* that of another PFCP session, and an SMF of another set */
    CHECK(modify(1, up_seid, false, 12, 1) == OGS_PFCP_CAUSE_REQUEST_REJECTED && CP_SEID == 13);
    CHECK(modify(3, up_seid, true, 31, 3) == OGS_PFCP_CAUSE_REQUEST_REJECTED && CP_SEID == 13 && CONTROLLER == node_of(1));

    CHECK(modify(2, up_seid, true, 21, 2) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && CONTROLLER == node_of(2) && CP_SEID == 21);
    CHECK(smf[2].message && smf[2].message->h.seid == 21);
    report_downlink_data(sess, mbs_sess);
    CHECK(smf[1].num == 0 && smf[2].num == 1 && smf[2].message->h.seid == 21);
    /* the old CP F-SEID is free */
    CHECK(modify(2, up_seid, false, 13, 1) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && CONTROLLER == node_of(1) && CP_SEID == 13);

    /* an SMF that changes to another set keeps the PFCP sessions */
    CHECK(update(1, SET_2) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && CONTROLLER == node_of(1));
    CHECK(modify(2, up_seid, true, 0, 0) == OGS_PFCP_CAUSE_REQUEST_REJECTED);
    CHECK(modify(3, up_seid, true, 0, 0) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && CONTROLLER == node_of(3) && CP_SEID == 13);
    release(3);
    CHECK(CONTROLLER == node_of(1));
    release(1);
    release(2);
    CHECK(ogs_list_count(&upf_self()->sess_list) == 0 && ogs_list_count(&upf_self()->upf_mbs_sess_list) == 0);
}

/* Without the feature, the SMF Set ID changes nothing */
static void test_without_the_feature(void)
{
    upf_self()->smf_set = false;
    associate(1, SET_1, 0);
    associate(2, SET_1, 0);
    mbs_session(1, 11);
    CHECK(release(1) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && smf[2].num == 0);
    CHECK(ogs_list_count(&upf_self()->upf_mbs_sess_list) == 0);
    release(2);
}

int main(void)
{
    int n;

    if (setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the UPF\n");
        return 2;
    }
    for (n = 1; n < NUM_OF_SMF; n++)
        smf_open(n);

    test_update_and_release_of_an_association();
    test_association_over_an_existing_one();
    test_ue_ip_address_that_the_upf_chooses();
    test_same_seid_of_two_smfs();
    test_same_f_seid_of_a_pdu_session_and_an_mbs_session();
    test_release_in_a_set();
    test_failure_in_a_set();
    test_several_alternatives();
    test_answers_to_a_report();
    test_report_in_flight_when_the_smf_fails(false);
    test_report_in_flight_when_the_smf_fails(true);
    test_another_smf_takes_over(false);
    test_another_smf_takes_over(true);
    test_without_the_feature();

    printf("upf-smf-set: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
