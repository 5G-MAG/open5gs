/*
 * Unit test of the PFCP associations of the UPF with several SMFs. The SMFs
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

static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 64\n"
    "upf:\n"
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

static void send_from(int n, ogs_pfcp_message_t *message, uint8_t type, uint64_t seid, uint32_t sqn)
{
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htobe16(PFCP_PORT), .sin_addr.s_addr = inet_addr(UPF_ADDR) };
    bool of_session = type >= OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
    ogs_pkbuf_t *pkbuf = NULL;
    uint8_t *p = NULL;
    int header_len = of_session ? 16 : 8, i;

    message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(message);
    ogs_assert(pkbuf);
    ogs_free(message);
    ogs_pkbuf_push(pkbuf, header_len);
    p = pkbuf->data;
    memset(p, 0, header_len);
    p[0] = 0x20 | of_session;
    p[1] = type;
    p[2] = (pkbuf->len - 4) >> 8;
    p[3] = pkbuf->len - 4;
    if (of_session) {
        for (i = 0; i < 8; i++)
            p[4 + i] = seid >> (56 - 8 * i);
        p += 8;
    }
    p[4] = sqn >> 16;
    p[5] = sqn >> 8;
    p[6] = sqn;
    ogs_assert(sendto(smf[n].fd, pkbuf->data, pkbuf->len, 0, (struct sockaddr *)&addr, sizeof(addr)) == (ssize_t)pkbuf->len);
    ogs_pkbuf_free(pkbuf);
    ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(500));
    upf_runs();
    smfs_receive();
}

/* The octets that the IEs point to */
static struct {
    ogs_pfcp_node_id_t node_id;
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

static void associate(int n)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_association_setup_request_t *req = &message->pfcp_association_setup_request;

    put_node_id(&req->node_id, n);
    req->recovery_time_stamp.presence = 1;
    req->recovery_time_stamp.u32 = 1;
    send_from(n, message, OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE, 0, ++sequence_number);
}

static uint8_t update(int n)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_association_update_request_t *req = &message->pfcp_association_update_request;

    forget();
    put_node_id(&req->node_id, n);
    send_from(n, message, OGS_PFCP_ASSOCIATION_UPDATE_REQUEST_TYPE, 0, ++sequence_number);
    if (!smf[n].message || smf[n].message->h.type != OGS_PFCP_ASSOCIATION_UPDATE_RESPONSE_TYPE ||
            !smf[n].message->pfcp_association_update_response.node_id.presence)
        return 0;
    return smf[n].message->pfcp_association_update_response.cause.u8;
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

/* === Tests ============================================================ */

/* TS 29.244 V19.6.0 clause 6.2.7.2.2: the UP function “shall send a PFCP Association Update Response with an appropriate error
 * cause if the Node ID is not known by the UP Function”
 *
 * TS 29.244 V19.6.0 clause 6.2.8.3: “shall delete all the PFCP sessions related to that PFCP association locally” */
static void test_update_and_release_of_an_association(void)
{
    CHECK(update(1) == OGS_PFCP_CAUSE_NO_ESTABLISHED_PFCP_ASSOCIATION);
    CHECK(release(1) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);

    forget();
    associate(1);
    CHECK(smf[1].message && smf[1].message->h.type == OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE);
    CHECK(update(1) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);

    associate(2);
    CHECK(establish(1, 11) && establish(2, 21));
    mbs_session(1, 12);
    CHECK(release(1) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && smf[1].num == 1 && smf[2].num == 0);
    CHECK(ogs_list_count(&upf_self()->sess_list) == 1 && ogs_list_count(&upf_self()->upf_mbs_sess_list) == 0);
    CHECK(update(1) == OGS_PFCP_CAUSE_NO_ESTABLISHED_PFCP_ASSOCIATION);

    /* without an SMF set, the PFCP sessions wait for the SMF that does not answer */
    fails(2);
    CHECK(ogs_list_count(&upf_self()->sess_list) == 1);
    associate(2);
    release(2);
    CHECK(ogs_list_count(&upf_self()->sess_list) == 0);
}

/* TS 29.244 V19.6.0 clause 5.21.3.1: “the UP function shall always return the full list of UE IP address/prefix in the UE IP
 * Address IE(s) it has assigned to the PDR(s)” */
static void test_ue_ip_address_that_the_upf_chooses(void)
{
    ogs_pfcp_session_establishment_response_t *rsp = NULL;
    ogs_pfcp_ue_ip_addr_t first, second;
    upf_sess_t *sess = NULL, *other = NULL;

    associate(1);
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
    test_ue_ip_address_that_the_upf_chooses();

    printf("upf-smf-set: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
