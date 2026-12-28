/*
 * Unit test of the 5GC Individual MBS traffic delivery at the UPF (TS 29.244 V19.6.0 clause 5.34.3.2): the PFCP sessions of the
 * PDU sessions are associated with an MBS session over N4, and the data that comes over N19mb goes out over the N3 tunnel of
 * each of them. The N4 requests are encoded and decoded, and the GTP-U packets go through sockets of the loopback.
 * Runs on its own with `meson test upf-n19mb`.
 */

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-gtp.h"
#include "ogs-pfcp.h"
#include "context.h"
#include "gtp-path.h"
#include "n19mb.h"
#include "n4-handler.h"
#include "pfcp-path.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define GTPU_PORT 32152
#define UPF_ADDR "127.0.0.7"
#define MB_UPF_ADDR "127.0.0.9"
#define LL_GROUP "232.7.7.7"
#define C_TEID 0x00010203

static const char *test_config =
    "logger:\n"
    "  level: fatal\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
    "upf:\n"
    "  pfcp:\n"
    "    server:\n"
    "      - address: 127.0.0.7\n"
    "  gtpu:\n"
    "    server:\n"
    "      - address: 127.0.0.7\n"
    "  session:\n"
    "    - subnet: 10.45.0.0/16\n"
    "      gateway: 10.45.0.1\n";

static int upf_context_setup(void)
{
    char dir[] = "/tmp/upf-n19mb-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "upf-n19mb", "-c", path, NULL };
    ogs_list_t subnet_list;
    ogs_socknode_t *node = NULL;
    int rv;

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
    upf_gtp_init();
    if (ogs_gtp_context_parse_config("upf", "smf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("upf", "smf") != OGS_OK) return OGS_ERROR;
    if (upf_context_parse_config() != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_ue_pool_generate() != OGS_OK) return OGS_ERROR;
    ogs_gtp_self()->gtpu_port = GTPU_PORT;
    ogs_list_for_each(&ogs_gtp_self()->gtpu_list, node)
        node->addr->ogs_sin_port = htobe16(GTPU_PORT);
    /* the local PFCP address is learned when the socket is opened; here it is taken from the configuration */
    ogs_assert(ogs_list_first(&ogs_pfcp_self()->pfcp_list));
    ogs_pfcp_self()->pfcp_addr = ((ogs_socknode_t *)ogs_list_first(&ogs_pfcp_self()->pfcp_list))->addr;
    /* no TUN device: the test gives the packets of N6 itself */
    subnet_list = ogs_pfcp_self()->subnet_list;
    ogs_list_init(&ogs_pfcp_self()->dev_list);
    ogs_list_init(&ogs_pfcp_self()->subnet_list);
    rv = upf_gtp_open();
    ogs_pfcp_self()->subnet_list = subnet_list;
    return rv;
}

/* === The N4 messages that the UPF sends =============================== */

static ogs_pfcp_message_t *response;
static ogs_pkbuf_t *response_buf;
static uint8_t error_cause;
static uint16_t error_ie;
static int reports;
static uint16_t reported_pdr;

static void clear_response(void)
{
    if (response)
        ogs_pfcp_message_free(response);
    if (response_buf)
        ogs_pkbuf_free(response_buf);
    response = NULL;
    response_buf = NULL;
    error_cause = 0;
    error_ie = 0;
}

static ogs_pfcp_message_t *read_message(uint8_t type, ogs_pkbuf_t *pkbuf)
{
    ogs_pfcp_header_t *h = NULL;

    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    h = (ogs_pfcp_header_t *)pkbuf->data;
    memset(h, 0, OGS_PFCP_HEADER_LEN);
    h->version = 1;
    h->seid_presence = 1;
    h->type = type;
    return ogs_pfcp_parse_msg(pkbuf);
}

int __wrap_ogs_pfcp_xact_update_tx(ogs_pfcp_xact_t *xact, ogs_pfcp_header_t *hdesc, ogs_pkbuf_t *pkbuf);
int __wrap_ogs_pfcp_xact_update_tx(ogs_pfcp_xact_t *xact, ogs_pfcp_header_t *hdesc, ogs_pkbuf_t *pkbuf)
{
    clear_response();
    response_buf = pkbuf;
    response = read_message(hdesc->type, pkbuf);
    return OGS_OK;
}

int __wrap_ogs_pfcp_xact_commit(ogs_pfcp_xact_t *xact);
int __wrap_ogs_pfcp_xact_commit(ogs_pfcp_xact_t *xact)
{
    return OGS_OK;
}

void __wrap_ogs_pfcp_send_error_message(
        ogs_pfcp_xact_t *xact, uint64_t seid, uint8_t type, uint8_t cause_value, uint16_t offending_ie_value);
void __wrap_ogs_pfcp_send_error_message(
        ogs_pfcp_xact_t *xact, uint64_t seid, uint8_t type, uint8_t cause_value, uint16_t offending_ie_value)
{
    clear_response();
    error_cause = cause_value;
    error_ie = offending_ie_value;
}

int __wrap_upf_pfcp_send_session_report_request(upf_sess_t *sess, ogs_pfcp_user_plane_report_t *report);
int __wrap_upf_pfcp_send_session_report_request(upf_sess_t *sess, ogs_pfcp_user_plane_report_t *report)
{
    if (report->type.downlink_data_report) {
        reports++;
        reported_pdr = report->downlink_data.pdr_id;
    }
    return OGS_OK;
}

/* === The SMF ========================================================== */

#define DEFAULT_QFI 1
#define MBS_PDR_ID 20
#define MBS_URR_ID 5

static ogs_pfcp_xact_t xact;

typedef struct mbs_request_s {
    ogs_pfcp_mbs_ref_t ref;
    bool no_control;
    bool no_pdr;
    uint8_t mbs_qfi;            /* of the multicast QoS flow */
    uint8_t associated_qfi;
    bool choose;
    uint32_t teid;              /* the F-TEID that the SMF knows, without CHOOSE */
    const char *group;          /* multicast transport */
    uint32_t c_teid;
    bool urr;
} mbs_request_t;

/* The octets that the IEs of a request point to */
typedef struct buffers_s {
    ogs_pfcp_f_teid_t f_teid;
    ogs_pfcp_mbs_n4_control_information_t control;
    ogs_pfcp_ue_ip_addr_t ue_ip;
    ogs_pfcp_outer_header_creation_t ohc;
} buffers_t;

static ogs_pfcp_mbs_ref_t ref_of(uint32_t service_id, int area_session_id)
{
    ogs_pfcp_mbs_session_identifier_t id;
    ogs_pfcp_mbs_ref_t ref;
    const uint8_t plmn_id_901_70[] = { 0x09, 0xf1, 0x07 };

    memset(&id, 0, sizeof(id));
    id.tmgif = 1;
    id.tmgi.mbs_service_id[0] = service_id >> 16;
    id.tmgi.mbs_service_id[1] = service_id >> 8;
    id.tmgi.mbs_service_id[2] = service_id;
    memcpy(id.tmgi.plmn_id, plmn_id_901_70, sizeof(plmn_id_901_70));
    ogs_pfcp_mbs_ref_set(&ref, &id, area_session_id >= 0, area_session_id);
    return ref;
}

static void create_qer(ogs_pfcp_tlv_create_qer_t *qer, uint32_t id, uint8_t qfi)
{
    qer->presence = 1;
    qer->qer_id.presence = 1;
    qer->qer_id.u32 = id;
    qer->gate_status.presence = 1;
    qer->gate_status.u8 = 0;
    qer->qos_flow_identifier.presence = 1;
    qer->qos_flow_identifier.u8 = qfi;
}

/* The PDR, QER and Control Information of an MBS session; the FAR is that of the default QoS flow */
static void add_mbs(mbs_request_t *mbs, buffers_t *b,
        ogs_pfcp_tlv_mbs_session_n4_control_information_t *control, ogs_pfcp_tlv_create_pdr_t *pdr,
        ogs_pfcp_tlv_create_qer_t *qer, ogs_pfcp_tlv_create_urr_t *urr)
{
    if (!mbs->no_control) {
        b->control.ref = mbs->ref;
        if (mbs->group) {
            b->control.has_multicast_transport = true;
            b->control.multicast_transport.c_teid = htobe32(mbs->c_teid);
            b->control.multicast_transport.ip_multicast_distribution_address.address_length = OGS_IPV4_LEN;
            b->control.multicast_transport.ip_multicast_distribution_address.ipv4_addr = inet_addr(mbs->group);
            b->control.multicast_transport.ip_source_address.address_length = OGS_IPV4_LEN;
            b->control.multicast_transport.ip_source_address.ipv4_addr = inet_addr(MB_UPF_ADDR);
        }
        ogs_pfcp_build_mbs_n4_control_information(control, &b->control);
    }
    if (mbs->no_pdr)
        return;
    pdr->presence = 1;
    pdr->pdr_id.presence = 1;
    pdr->pdr_id.u16 = MBS_PDR_ID;
    pdr->precedence.presence = 1;
    pdr->precedence.u32 = 1;            /* before the PDR of the default QoS flow */
    pdr->pdi.presence = 1;
    pdr->pdi.source_interface.presence = 1;
    pdr->pdi.source_interface.u8 = OGS_PFCP_INTERFACE_CORE;
    ogs_pfcp_build_mbs_ref(&pdr->pdi.mbs_session_identifier, &pdr->pdi.area_session_id, &mbs->ref);
    pdr->pdi.qfi.presence = 1;
    pdr->pdi.qfi.u8 = mbs->mbs_qfi;
    if (mbs->choose) {
        b->f_teid.ipv4 = 1;
        b->f_teid.ch = 1;
        pdr->pdi.local_f_teid.presence = 1;
        pdr->pdi.local_f_teid.data = &b->f_teid;
        pdr->pdi.local_f_teid.len = 1;
    } else if (mbs->teid) {
        b->f_teid.ipv4 = 1;
        b->f_teid.teid = htobe32(mbs->teid);
        b->f_teid.addr = inet_addr(UPF_ADDR);
        pdr->pdi.local_f_teid.presence = 1;
        pdr->pdi.local_f_teid.data = &b->f_teid;
        pdr->pdi.local_f_teid.len = 9;
    }
    pdr->far_id.presence = 1;
    pdr->far_id.u32 = 1;
    pdr->qer_id[0].presence = 1;
    pdr->qer_id[0].u32 = 2;
    create_qer(qer, 2, mbs->associated_qfi);
    if (mbs->urr) {
        pdr->urr_id[0].presence = 1;
        pdr->urr_id[0].u32 = MBS_URR_ID;
        urr->presence = 1;
        urr->urr_id.presence = 1;
        urr->urr_id.u32 = MBS_URR_ID;
        urr->measurement_method.presence = 1;
        urr->measurement_method.u8 = OGS_PFCP_MEASUREMENT_METHOD_VOLUME;
        urr->reporting_triggers.presence = 1;
        urr->reporting_triggers.u24 = 0;
    }
}

static void send_to_upf(upf_sess_t *sess, ogs_pfcp_message_t *message, uint8_t type)
{
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_pfcp_message_t *received = NULL;

    message->h.type = type;
    pkbuf = ogs_pfcp_build_msg(message);
    ogs_assert(pkbuf);
    received = read_message(type, pkbuf);
    ogs_assert(received);
    clear_response();
    if (type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE)
        upf_n4_handle_session_establishment_request(sess, &xact, &received->pfcp_session_establishment_request);
    else if (type == OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE)
        upf_n4_handle_session_modification_request(sess, &xact, &received->pfcp_session_modification_request);
    else
        upf_n4_handle_session_deletion_request(sess, &xact, &received->pfcp_session_deletion_request);
    ogs_pfcp_message_free(received);
    ogs_pkbuf_free(pkbuf);
    ogs_free(message);
}

/* A PDU session whose default QoS flow goes to \p gnb; without it the user plane is not active and the FAR buffers */
static upf_sess_t *establish(int n, const char *gnb, mbs_request_t *mbs)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_session_establishment_request_t *req = &message->pfcp_session_establishment_request;
    ogs_pfcp_tlv_create_pdr_t *pdr = &req->create_pdr[0];
    ogs_pfcp_tlv_create_far_t *far = &req->create_far[0];
    ogs_pfcp_f_seid_t f_seid;
    upf_sess_t *sess = NULL;
    buffers_t b;

    ogs_assert(message);
    memset(&b, 0, sizeof(b));
    memset(&f_seid, 0, sizeof(f_seid));
    f_seid.ipv4 = 1;
    f_seid.addr = inet_addr("127.0.0.4");
    f_seid.seid = n;
    sess = upf_sess_add(&f_seid);
    ogs_assert(sess);

    pdr->presence = 1;
    pdr->pdr_id.presence = 1;
    pdr->pdr_id.u16 = 1;
    pdr->precedence.presence = 1;
    pdr->precedence.u32 = 65535;
    pdr->pdi.presence = 1;
    pdr->pdi.source_interface.presence = 1;
    pdr->pdi.source_interface.u8 = OGS_PFCP_INTERFACE_CORE;
    b.ue_ip.ipv4 = 1;
    b.ue_ip.sd = OGS_PFCP_UE_IP_DST;
    b.ue_ip.addr = htobe32(0x0a2d0000 + 10 + n);
    pdr->pdi.ue_ip_address.presence = 1;
    pdr->pdi.ue_ip_address.data = &b.ue_ip;
    pdr->pdi.ue_ip_address.len = 5;
    pdr->far_id.presence = 1;
    pdr->far_id.u32 = 1;
    pdr->qer_id[0].presence = 1;
    pdr->qer_id[0].u32 = 1;
    create_qer(&req->create_qer[0], 1, DEFAULT_QFI);
    req->pdn_type.presence = 1;
    req->pdn_type.u8 = OGS_PDU_SESSION_TYPE_IPV4;

    far->presence = 1;
    far->far_id.presence = 1;
    far->far_id.u32 = 1;
    far->apply_action.presence = 1;
    far->apply_action.u16 = gnb ? OGS_PFCP_APPLY_ACTION_FORW : OGS_PFCP_APPLY_ACTION_BUFF | OGS_PFCP_APPLY_ACTION_NOCP;
    if (gnb) {
        far->forwarding_parameters.presence = 1;
        far->forwarding_parameters.destination_interface.presence = 1;
        far->forwarding_parameters.destination_interface.u8 = OGS_PFCP_INTERFACE_ACCESS;
        b.ohc.gtpu4 = 1;
        b.ohc.teid = htobe32(0x1000 + n);
        b.ohc.addr = inet_addr(gnb);
        far->forwarding_parameters.outer_header_creation.presence = 1;
        far->forwarding_parameters.outer_header_creation.data = &b.ohc;
        far->forwarding_parameters.outer_header_creation.len = 10;
    }
    if (mbs)
        add_mbs(mbs, &b, &req->mbs_session_n4_control_information[0], &req->create_pdr[1], &req->create_qer[1],
                &req->create_urr[0]);
    send_to_upf(sess, message, OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    return sess;
}

static void associate(upf_sess_t *sess, mbs_request_t *mbs)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_session_modification_request_t *req = &message->pfcp_session_modification_request;
    buffers_t b;

    memset(&b, 0, sizeof(b));
    add_mbs(mbs, &b, &req->mbs_session_n4_control_information[0], &req->create_pdr[0], &req->create_qer[0],
            &req->create_urr[0]);
    send_to_upf(sess, message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
}

static void dissociate(upf_sess_t *sess)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_session_modification_request_t *req = &message->pfcp_session_modification_request;

    req->remove_pdr[0].presence = 1;
    req->remove_pdr[0].pdr_id.presence = 1;
    req->remove_pdr[0].pdr_id.u16 = MBS_PDR_ID;
    req->remove_qer[0].presence = 1;
    req->remove_qer[0].qer_id.presence = 1;
    req->remove_qer[0].qer_id.u32 = 2;
    if (ogs_pfcp_urr_find(&sess->pfcp, MBS_URR_ID)) {
        req->remove_urr[0].presence = 1;
        req->remove_urr[0].urr_id.presence = 1;
        req->remove_urr[0].urr_id.u32 = MBS_URR_ID;
    }
    send_to_upf(sess, message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
}

/* The user plane of the PDU session is activated towards \p gnb */
static void activate(upf_sess_t *sess, int n, const char *gnb)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_tlv_update_far_t *far = &message->pfcp_session_modification_request.update_far[0];
    ogs_pfcp_outer_header_creation_t ohc;

    memset(&ohc, 0, sizeof(ohc));
    ohc.gtpu4 = 1;
    ohc.teid = htobe32(0x1000 + n);
    ohc.addr = inet_addr(gnb);
    far->presence = 1;
    far->far_id.presence = 1;
    far->far_id.u32 = 1;
    far->apply_action.presence = 1;
    far->apply_action.u16 = OGS_PFCP_APPLY_ACTION_FORW;
    far->update_forwarding_parameters.presence = 1;
    far->update_forwarding_parameters.destination_interface.presence = 1;
    far->update_forwarding_parameters.destination_interface.u8 = OGS_PFCP_INTERFACE_ACCESS;
    far->update_forwarding_parameters.outer_header_creation.presence = 1;
    far->update_forwarding_parameters.outer_header_creation.data = &ohc;
    far->update_forwarding_parameters.outer_header_creation.len = 10;
    send_to_upf(sess, message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
}

static void delete(upf_sess_t *sess)
{
    send_to_upf(sess, ogs_calloc(1, sizeof(ogs_pfcp_message_t)), OGS_PFCP_SESSION_DELETION_REQUEST_TYPE);
}

/* The MBS Session N4 Information \p i of the last response; its flags are 0 when it is absent */
static ogs_pfcp_mbs_n4_information_t answered(int i)
{
    ogs_pfcp_mbs_n4_information_t info;
    ogs_pfcp_tlv_mbs_session_n4_information_t *message = NULL;
    uint16_t offending = 0;

    memset(&info, 0, sizeof(info));
    if (!response)
        return info;
    if (response->h.type == OGS_PFCP_SESSION_ESTABLISHMENT_RESPONSE_TYPE)
        message = &response->pfcp_session_establishment_response.mbs_session_n4_information[i];
    else if (response->h.type == OGS_PFCP_SESSION_MODIFICATION_RESPONSE_TYPE)
        message = &response->pfcp_session_modification_response.mbs_session_n4_information[i];
    else
        message = &response->pfcp_session_deletion_response.mbs_session_n4_information[i];
    if (message->presence)
        CHECK(ogs_pfcp_parse_mbs_n4_information(&info, message, &offending) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    return info;
}

/* === The MB-UPF and the NG-RAN nodes ================================== */

static int mb_upf, gnb1, gnb2;

static int open_socket(const char *addr)
{
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    struct sockaddr_in sin;
    struct in_addr interface = { inet_addr(addr) };

    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons(GTPU_PORT);
    sin.sin_addr = interface;
    ogs_assert(fd >= 0 && bind(fd, (struct sockaddr *)&sin, sizeof(sin)) == 0);
    ogs_assert(setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &interface, sizeof(interface)) == 0);
    return fd;
}

static void run_upf(void)
{
    int i;

    for (i = 0; i < 5; i++)
        ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(5));
}

/* An MBS data packet over N19mb of 40 octets that begin as an IPv4 header */
static void send_mbs_data(const char *to, uint32_t teid, uint8_t mbs_qfi, uint32_t mbs_qfi_sn)
{
    ogs_gtp2_header_desc_t desc;
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, 200);
    struct sockaddr_in sin;

    ogs_pkbuf_reserve(pkbuf, 100);
    ogs_pkbuf_put(pkbuf, 40);
    memset(pkbuf->data, 0x45, 40);
    memset(&desc, 0, sizeof(desc));
    desc.type = OGS_GTPU_MSGTYPE_GPDU;
    desc.teid = teid;
    desc.pdu_type = OGS_GTP2_EXTENSION_HEADER_PDU_TYPE_DL_PDU_SESSION_INFORMATION;
    desc.qos_flow_identifier = mbs_qfi;
    desc.mbs_sequence_number_presence = true;
    desc.mbs_sequence_number = mbs_qfi_sn;
    ogs_gtp2_encapsulate_header(&desc, pkbuf);
    ((ogs_gtp2_header_t *)pkbuf->data)->teid = htobe32(teid);
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons(GTPU_PORT);
    sin.sin_addr.s_addr = inet_addr(to);
    CHECK(sendto(mb_upf, pkbuf->data, pkbuf->len, 0, (struct sockaddr *)&sin, sizeof(sin)) == pkbuf->len);
    ogs_pkbuf_free(pkbuf);
    run_upf();
}

/* The next G-PDU that a node has, false when there is none; other GTP-U messages are left out */
static bool gnb_received(int fd, ogs_gtp2_header_desc_t *desc, int *payload)
{
    uint8_t data[2000];
    ssize_t n;

    while ((n = recv(fd, data, sizeof(data), 0)) > 0) {
        ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, n);
        int len;

        ogs_pkbuf_put_data(pkbuf, data, n);
        len = ogs_gtpu_parse_header(desc, pkbuf);
        *payload = pkbuf->len - len;
        ogs_pkbuf_free(pkbuf);
        if (desc->type == OGS_GTPU_MSGTYPE_GPDU)
            return true;
    }
    return false;
}

static bool is_mbs_data(ogs_gtp2_header_desc_t *desc, int payload, uint32_t teid, uint8_t qfi, uint32_t sn)
{
    return payload == 40 && desc->teid == teid && desc->qos_flow_identifier == qfi &&
        desc->pdu_type == OGS_GTP2_EXTENSION_HEADER_PDU_TYPE_DL_PDU_SESSION_INFORMATION &&
        desc->mbs_sequence_number_presence && desc->mbs_sequence_number == sn;
}

static bool nothing_received(void)
{
    ogs_gtp2_header_desc_t desc;
    int payload;

    return !gnb_received(gnb1, &desc, &payload) && !gnb_received(gnb2, &desc, &payload);
}

/* === The tests ======================================================== */

/* Table 8.2.25-1, MBSN4: the SMF only asks a UPF that has the feature for individual delivery */
static void test_feature(void)
{
    CHECK(ogs_pfcp_self()->up_function_features.mbsn4 == 1);
}

/*
 * Clause 5.34.3.2: the UPF allocates one N19mb DL tunnel for the PDU sessions of the MBS session and tells the SMF when it is new;
 * each packet goes to each associated PFCP session with the QFI of its associated QoS flow and the DL MBS QFI Sequence
 * Number unmodified; the tunnel goes with the last PFCP session.
 */
static void test_unicast(void)
{
    mbs_request_t mbs = { .ref = ref_of(0x111111, -1), .choose = true, .mbs_qfi = 9, .associated_qfi = 3 };
    mbs_request_t area = { .ref = ref_of(0x111111, 2), .choose = true, .mbs_qfi = 9, .associated_qfi = 5 };
    upf_sess_t *one = NULL, *two = NULL, *three = NULL;
    ogs_pfcp_mbs_n4_information_t info;
    ogs_gtp2_header_desc_t desc;
    uint32_t teid;
    int payload;

    one = establish(1, "127.0.0.2", NULL);
    CHECK(response && answered(0).ref.presence == false);
    associate(one, &mbs);
    info = answered(0);
    CHECK(ogs_pfcp_mbs_ref_equal(&info.ref, &mbs.ref));
    CHECK(info.flags.value == 0x01);
    CHECK(info.n19mb_dl_tunnel_len == 9 && info.n19mb_dl_tunnel.addr == inet_addr(UPF_ADDR));
    teid = info.n19mb_dl_tunnel.teid;
    CHECK(teid != 0);
    /* the tunnel is told in the MBS Session N4 Information, not in a Created PDR with an F-TEID */
    CHECK(response && !response->pfcp_session_modification_response.created_pdr[0].local_f_teid.presence);

    /* a second PDU session, in its establishment, gets the same tunnel, which is not new */
    mbs.associated_qfi = 4;
    two = establish(2, "127.0.0.3", &mbs);
    info = answered(0);
    CHECK(info.flags.value == 0 && info.n19mb_dl_tunnel_len == 9 && info.n19mb_dl_tunnel.teid == teid);

    /* another area of the MBS session is another tunnel */
    three = establish(3, "127.0.0.3", &area);
    info = answered(0);
    CHECK(info.flags.value == 0x01 && info.n19mb_dl_tunnel_len == 9 && info.n19mb_dl_tunnel.teid != teid);

    send_mbs_data(UPF_ADDR, teid, 9, 0xfffffff0);
    CHECK(gnb_received(gnb1, &desc, &payload) && is_mbs_data(&desc, payload, 0x1001, 3, 0xfffffff0));
    CHECK(gnb_received(gnb2, &desc, &payload) && is_mbs_data(&desc, payload, 0x1002, 4, 0xfffffff0));
    CHECK(nothing_received());

    /* a multicast QoS flow that no PDR has */
    send_mbs_data(UPF_ADDR, teid, 8, 1);
    CHECK(nothing_received());

    dissociate(one);
    CHECK(response && !answered(0).ref.presence);
    send_mbs_data(UPF_ADDR, teid, 9, 2);
    CHECK(gnb_received(gnb2, &desc, &payload) && is_mbs_data(&desc, payload, 0x1002, 4, 2));
    CHECK(nothing_received());

    /* “N19DTR”: the last one, in the Session Deletion Response */
    delete(two);
    info = answered(0);
    CHECK(ogs_pfcp_mbs_ref_equal(&info.ref, &mbs.ref) && info.flags.value == 0x04);
    CHECK(!upf_n19mb_find(&mbs.ref) && upf_n19mb_find(&area.ref));
    send_mbs_data(UPF_ADDR, teid, 9, 3);
    CHECK(nothing_received());

    /* and in the Session Modification Response */
    dissociate(three);
    info = answered(0);
    CHECK(ogs_pfcp_mbs_ref_equal(&info.ref, &area.ref) && info.flags.value == 0x04);
    delete(one);
    delete(three);
    CHECK(!upf_n19mb_find(&area.ref));
}

/* The SMF gives the N19mb DL F-TEID that it knows; what cannot be served leaves the PDU session as it was */
static void test_f_teid_of_the_smf(void)
{
    mbs_request_t mbs = { .ref = ref_of(0x222222, -1), .choose = true, .mbs_qfi = 1, .associated_qfi = 2 };
    upf_sess_t *one = establish(1, "127.0.0.2", &mbs), *two = establish(2, "127.0.0.3", NULL);
    ogs_gtp2_header_desc_t desc;
    uint32_t teid;
    int payload;

    teid = 0;
    clear_response();
    associate(two, &mbs);
    teid = answered(0).n19mb_dl_tunnel.teid;
    dissociate(two);

    mbs.choose = false;
    mbs.teid = teid + 1;
    associate(two, &mbs);
    CHECK(error_cause == OGS_PFCP_CAUSE_INVALID_F_TEID_ALLOCATION_OPTION && error_ie == OGS_PFCP_F_TEID_TYPE);
    CHECK(ogs_list_count(&two->pfcp.pdr_list) == 1);

    mbs.teid = teid;
    mbs.no_control = true;
    associate(two, &mbs);
    CHECK(error_cause == OGS_PFCP_CAUSE_CONDITIONAL_IE_MISSING &&
            error_ie == OGS_PFCP_MBS_SESSION_N4_CONTROL_INFORMATION_TYPE);
    CHECK(ogs_list_count(&two->pfcp.pdr_list) == 1);

    /* neither a tunnel nor the multicast transport: another MBS session, that nothing brings to the UPF */
    mbs.no_control = false;
    mbs.teid = 0;
    mbs.ref = ref_of(0x222223, -1);
    associate(two, &mbs);
    CHECK(error_cause == OGS_PFCP_CAUSE_CONDITIONAL_IE_MISSING &&
            error_ie == OGS_PFCP_MULTICAST_TRANSPORT_INFORMATION_TYPE);
    CHECK(!upf_n19mb_find(&mbs.ref));

    mbs.ref = ref_of(0x222222, -1);
    mbs.teid = teid;
    associate(two, &mbs);
    CHECK(error_cause == 0 && response);
    send_mbs_data(UPF_ADDR, teid, 1, 77);
    CHECK(gnb_received(gnb1, &desc, &payload) && is_mbs_data(&desc, payload, 0x1001, 2, 77));
    CHECK(gnb_received(gnb2, &desc, &payload) && is_mbs_data(&desc, payload, 0x1002, 2, 77));
    delete(one);
    CHECK(!answered(0).ref.presence);
    delete(two);
    CHECK(answered(0).flags.value == 0x04);
}

/* “JMTI”: the UPF joins the low layer SSM of the MB-UPF, and another one when the MB-UPF changes */
static void test_multicast(void)
{
    mbs_request_t mbs = { .ref = ref_of(0x333333, -1), .mbs_qfi = 1, .associated_qfi = 6,
        .group = LL_GROUP, .c_teid = C_TEID };
    upf_sess_t *one = establish(1, "127.0.0.2", &mbs), *two = NULL;
    ogs_pfcp_mbs_n4_information_t info = answered(0);
    ogs_gtp2_header_desc_t desc;
    int payload;

    CHECK(info.flags.value == 0x02 && info.n19mb_dl_tunnel_len == 0);
    send_mbs_data(LL_GROUP, C_TEID, 1, 5);
    CHECK(gnb_received(gnb1, &desc, &payload) && is_mbs_data(&desc, payload, 0x1001, 6, 5));
    CHECK(nothing_received());
    /* the C-TEID identifies the MBS session in the low layer SSM */
    send_mbs_data(LL_GROUP, C_TEID + 1, 1, 6);
    CHECK(nothing_received());

    /* the second PDU session needs no transport information */
    mbs.group = NULL;
    two = establish(2, "127.0.0.3", &mbs);
    CHECK(response && !answered(0).ref.presence);
    send_mbs_data(LL_GROUP, C_TEID, 1, 7);
    CHECK(gnb_received(gnb1, &desc, &payload) && gnb_received(gnb2, &desc, &payload));

    /* an address that is not of a group */
    mbs.group = "127.0.0.9";
    mbs.no_pdr = true;
    associate(one, &mbs);
    CHECK(error_cause == OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT &&
            error_ie == OGS_PFCP_MULTICAST_TRANSPORT_INFORMATION_TYPE);

    mbs.group = "232.7.7.8";
    associate(one, &mbs);
    CHECK(answered(0).flags.value == 0x02);
    send_mbs_data(LL_GROUP, C_TEID, 1, 8);
    CHECK(nothing_received());
    send_mbs_data("232.7.7.8", C_TEID, 1, 9);
    CHECK(gnb_received(gnb1, &desc, &payload) && gnb_received(gnb2, &desc, &payload));

    delete(one);
    /* no N19mb DL tunnel to remove */
    delete(two);
    CHECK(!answered(0).ref.presence);
    CHECK(!upf_n19mb_find(&mbs.ref));
}

/* The data of a PDU session without user plane waits in the UPF, which tells the SMF; and it is counted in the URR of the PDR */
static void test_buffering_and_volume(void)
{
    mbs_request_t mbs = { .ref = ref_of(0x444444, -1), .choose = true, .mbs_qfi = 1, .associated_qfi = 7, .urr = true };
    upf_sess_t *sess = establish(1, NULL, &mbs);
    uint32_t teid = answered(0).n19mb_dl_tunnel.teid;
    ogs_gtp2_header_desc_t desc;
    int payload;

    reports = 0;
    send_mbs_data(UPF_ADDR, teid, 1, 10);
    send_mbs_data(UPF_ADDR, teid, 1, 11);
    CHECK(nothing_received());
    CHECK(reports == 1 && reported_pdr == MBS_PDR_ID);
    activate(sess, 1, "127.0.0.2");
    CHECK(gnb_received(gnb1, &desc, &payload) && desc.teid == 0x1001 && desc.qos_flow_identifier == 7);
    CHECK(gnb_received(gnb1, &desc, &payload) && desc.mbs_sequence_number == 11);
    CHECK(nothing_received());

    delete(sess);
    CHECK(response && response->pfcp_session_deletion_response.usage_report[0].urr_id.u32 == MBS_URR_ID);
    CHECK(answered(0).flags.value == 0x04);
    CHECK(response && response->pfcp_session_deletion_response.usage_report[0].volume_measurement.presence);
    if (response && response->pfcp_session_deletion_response.usage_report[0].volume_measurement.presence) {
        ogs_pfcp_volume_measurement_t volume;

        memset(&volume, 0, sizeof(volume));
        ogs_pfcp_parse_volume_measurement(&volume,
                &response->pfcp_session_deletion_response.usage_report[0].volume_measurement);
        CHECK(volume.downlink_volume == 80 && volume.uplink_volume == 0);
    }
}

/* TS 29.244 V19.6.0 clause 5.2.2.3.1: “When being instructed to remove a URR or the last PDR associated to a URR, the UP function shall stop its ongoing measurements for the URR and include a Usage Report in the PFCP Session Modification Response or in an additional PFCP Session Report Request if there are non-null measurements to report for the URR.” */
static void test_volume_of_a_removed_urr(void)
{
    mbs_request_t mbs = { .ref = ref_of(0x444444, -1), .choose = true, .mbs_qfi = 1, .associated_qfi = 7, .urr = true };
    upf_sess_t *sess = establish(1, "127.0.0.2", &mbs);
    ogs_pfcp_tlv_usage_report_session_modification_response_t *report = NULL;
    ogs_pfcp_volume_measurement_t volume;
    ogs_pfcp_usage_report_trigger_t trigger;
    ogs_gtp2_header_desc_t desc;
    int payload;

    send_mbs_data(UPF_ADDR, answered(0).n19mb_dl_tunnel.teid, 1, 10);
    CHECK(gnb_received(gnb1, &desc, &payload));
    dissociate(sess);
    CHECK(response && response->pfcp_session_modification_response.usage_report[0].volume_measurement.presence);
    if (response && response->pfcp_session_modification_response.usage_report[0].volume_measurement.presence) {
        report = &response->pfcp_session_modification_response.usage_report[0];
        CHECK(report->urr_id.u32 == MBS_URR_ID);
        memset(&volume, 0, sizeof(volume));
        ogs_pfcp_parse_volume_measurement(&volume, &report->volume_measurement);
        CHECK(volume.downlink_volume == 40 && volume.uplink_volume == 0);
        memset(&trigger, 0, sizeof(trigger));
        ogs_pfcp_parse_usage_report_trigger(&trigger, &report->usage_report_trigger);
        CHECK(trigger.termination_report && !trigger.immediate_report);
        CHECK(!response->pfcp_session_modification_response.usage_report[1].presence);
    }

    /* the same URR ID again, without data: nothing is reported, not even the volume of before */
    associate(sess, &mbs);
    dissociate(sess);
    CHECK(response && !response->pfcp_session_modification_response.usage_report[0].presence);
    delete(sess);
}

/* The PDR of the MBS session has a higher precedence than that of the default QoS flow, but it is not for the packets of N6 */
static void test_n6_does_not_match(void)
{
    mbs_request_t mbs = { .ref = ref_of(0x555555, -1), .choose = true, .mbs_qfi = 1, .associated_qfi = 7 };
    upf_sess_t *sess = establish(1, "127.0.0.2", &mbs);
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, 400);
    ogs_gtp2_header_desc_t desc;
    struct ip *ip = NULL;
    int payload;

    ogs_pkbuf_reserve(pkbuf, OGS_TUN_MAX_HEADROOM);
    ogs_pkbuf_put(pkbuf, 60);
    memset(pkbuf->data, 0, 60);
    ip = (struct ip *)pkbuf->data;
    ip->ip_v = 4;
    ip->ip_hl = 5;
    ip->ip_len = htons(60);
    ip->ip_p = IPPROTO_UDP;
    ip->ip_dst.s_addr = htobe32(0x0a2d0000 + 11);
    upf_gtpv1_receive_buffer_for_mbs_sess(pkbuf, NULL);
    CHECK(gnb_received(gnb1, &desc, &payload) && payload == 60 && desc.qos_flow_identifier == DEFAULT_QFI);
    delete(sess);
}

/* The PDR of the MBS session gets the FAR \p far_id, that drops and comes with the request, or goes with it */
static void change_far(upf_sess_t *sess, uint32_t far_id, bool create)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_session_modification_request_t *req = &message->pfcp_session_modification_request;

    req->update_pdr[0].presence = 1;
    req->update_pdr[0].pdr_id.presence = 1;
    req->update_pdr[0].pdr_id.u16 = MBS_PDR_ID;
    req->update_pdr[0].far_id.presence = 1;
    req->update_pdr[0].far_id.u32 = far_id;
    if (create) {
        req->create_far[0].presence = 1;
        req->create_far[0].far_id.presence = 1;
        req->create_far[0].far_id.u32 = far_id;
        req->create_far[0].apply_action.presence = 1;
        req->create_far[0].apply_action.u16 = OGS_PFCP_APPLY_ACTION_DROP;
    } else {
        req->remove_far[0].presence = 1;
        req->remove_far[0].far_id.presence = 1;
        req->remove_far[0].far_id.u32 = 2;
    }
    send_to_upf(sess, message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
    CHECK(response && !error_cause);
}

/* TS 29.244 V19.6.0 clause 5.34.3.2: “the UPF receiving MBS Session data from N19mb, in which case the PDR shall be associated with
 * a FAR set to drop packets”, “the DL PDR(s) of the MBS QoS flows with the FAR provisioned with the N3 DL F-TEID to forward
 * packets” */
static void test_reception_without_delivery(void)
{
    mbs_request_t mbs = { .ref = ref_of(0x111111, -1), .choose = true, .mbs_qfi = 9, .associated_qfi = 3 };
    upf_sess_t *sess = establish(1, "127.0.0.2", &mbs);
    uint32_t teid = answered(0).n19mb_dl_tunnel.teid;
    ogs_gtp2_header_desc_t desc;
    int payload;

    change_far(sess, 2, true);
    CHECK(!answered(0).ref.presence);       /* the N19mb DL tunnel goes on */
    send_mbs_data(UPF_ADDR, teid, 9, 1);
    CHECK(nothing_received());
    change_far(sess, 1, false);
    send_mbs_data(UPF_ADDR, teid, 9, 2);
    CHECK(gnb_received(gnb1, &desc, &payload) && is_mbs_data(&desc, payload, 0x1001, 3, 2));
    CHECK(ogs_list_count(&sess->pfcp.far_list) == 1);
    delete(sess);
}

/* The packet that the UPF makes with \p pdr of one with a PDU Session Container of QFI 9 and MBS QFI SN 7: its header */
static ogs_gtp2_header_desc_t header_made(ogs_pfcp_pdr_t *pdr, uint8_t pdu_type)
{
    ogs_gtp2_header_desc_t received, made;
    ogs_pfcp_user_plane_report_t report;
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, 200);

    ogs_pkbuf_reserve(pkbuf, 100);
    ogs_pkbuf_put(pkbuf, 40);
    memset(&received, 0, sizeof(received));
    received.type = OGS_GTPU_MSGTYPE_GPDU;
    received.pdu_type = pdu_type;
    received.qos_flow_identifier = 9;
    received.mbs_sequence_number_presence = true;
    received.mbs_sequence_number = 7;
    memset(&made, 0, sizeof(made));
    CHECK(ogs_pfcp_up_handle_pdr(pdr, OGS_GTPU_MSGTYPE_GPDU, 0, &received, pkbuf, &report));
    CHECK(pdr->far->num_of_buffered_gtpu == 1);
    if (pdr->far->num_of_buffered_gtpu == 1) {
        CHECK(ogs_gtpu_parse_header(&made, pdr->far->buffered_gtpu[0]) > 0);
        ogs_pkbuf_free(pdr->far->buffered_gtpu[0]);
        pdr->far->num_of_buffered_gtpu = 0;
    }
    return made;
}

/* Clause 8.2.64: the PDU Session Container that is not requested to be deleted is forwarded (NOTE 1 and NOTE 8 of table 8.2.64-1),
 * and bit 1 of octet 6 deletes it (table 8.2.64-2) */
static void test_extension_header_deletion(void)
{
    const uint8_t ul = OGS_GTP2_EXTENSION_HEADER_PDU_TYPE_UL_PDU_SESSION_INFORMATION;
    const uint8_t dl = OGS_GTP2_EXTENSION_HEADER_PDU_TYPE_DL_PDU_SESSION_INFORMATION;
    upf_sess_t *sess = establish(1, NULL, NULL);
    ogs_pfcp_pdr_t *pdr = ogs_pfcp_pdr_find(&sess->pfcp, 1);
    ogs_pfcp_qer_t *qer = NULL;
    ogs_gtp2_header_desc_t made;

    ogs_assert(pdr && pdr->far);
    qer = pdr->qer;
    pdr->outer_header_removal.description = OGS_PFCP_OUTER_HEADER_REMOVAL_GTPU_UDP_IP;
    pdr->outer_header_removal.gtpu_extheader_deletion = 0xff;

    /* data forwarding: from the source NG-RAN node to the target, or to an SGW in EPS */
    pdr->qer = NULL;
    pdr->src_if = OGS_PFCP_INTERFACE_ACCESS;
    pdr->far->dst_if = OGS_PFCP_INTERFACE_ACCESS;
    pdr->outer_header_removal_len = 1;
    made = header_made(pdr, ul);
    CHECK(made.qos_flow_identifier == 9 && made.pdu_type == dl);
    pdr->outer_header_removal_len = 2;
    CHECK(header_made(pdr, ul).qos_flow_identifier == 0);
    /* “Spare bits shall be ignored by the receiver.” */
    pdr->outer_header_removal.gtpu_extheader_deletion = 0xfe;
    CHECK(header_made(pdr, ul).qos_flow_identifier == 9);
    pdr->outer_header_removal.gtpu_extheader_deletion = 1;

    /* an intermediate UPF, uplink */
    pdr->far->dst_if = OGS_PFCP_INTERFACE_CORE;
    pdr->far->dst_if_type_presence = true;
    pdr->far->dst_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N9;
    CHECK(header_made(pdr, ul).qos_flow_identifier == 0);
    pdr->outer_header_removal_len = 1;
    made = header_made(pdr, ul);
    CHECK(made.qos_flow_identifier == 9 && made.pdu_type == ul);
    /* home routed roaming, whose header goes on as it came unless a part of it is to be deleted */
    pdr->far->dst_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N9_FOR_ROAMING;
    pdr->outer_header_removal_len = 2;
    made = header_made(pdr, ul);
    CHECK(made.type == OGS_GTPU_MSGTYPE_GPDU && made.qos_flow_identifier == 0);
    pdr->outer_header_removal_len = 1;
    /* towards the data network or a PGW there is none */
    pdr->far->dst_if_type_presence = false;
    made = header_made(pdr, ul);
    CHECK(made.qos_flow_identifier == 0 && !made.mbs_sequence_number_presence);

    /* MBS data over N19mb, with and without a QER that modifies the QFI */
    pdr->src_if = OGS_PFCP_INTERFACE_CORE;
    pdr->far->dst_if = OGS_PFCP_INTERFACE_ACCESS;
    pdr->mbs = ref_of(0x111111, -1);
    made = header_made(pdr, dl);
    CHECK(made.qos_flow_identifier == 9 && made.pdu_type == dl && made.mbs_sequence_number_presence &&
            made.mbs_sequence_number == 7);
    pdr->qer = qer;
    made = header_made(pdr, dl);
    CHECK(made.qos_flow_identifier == DEFAULT_QFI && made.mbs_sequence_number_presence);
    pdr->outer_header_removal_len = 2;
    made = header_made(pdr, dl);
    CHECK(made.qos_flow_identifier == DEFAULT_QFI && !made.mbs_sequence_number_presence);

    memset(&pdr->mbs, 0, sizeof(pdr->mbs));
    delete(sess);
}

/* TS 29.244 V19.6.0 table 8.2.64-1: “If the UP function receives an unknown value, it shall reject the request message with the cause
 * set to "Mandatory IE incorrect" together with the Offending IE set to the IE type of Outer Header Removal IE.” (NOTE 7) */
static void test_unknown_outer_header_removal(void)
{
    static uint8_t values[] = { 6, 8, 9, 255 };
    upf_sess_t *sess = NULL;
    size_t i;
    int update;

    for (update = 0; update < 2; update++) {
        for (i = 0; i < OGS_ARRAY_SIZE(values); i++) {
            ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
            ogs_pfcp_session_modification_request_t *req = &message->pfcp_session_modification_request;
            ogs_pfcp_tlv_outer_header_removal_t *removal = NULL;

            sess = establish(1, "127.0.0.2", NULL);
            if (update) {
                req->update_pdr[0].presence = 1;
                req->update_pdr[0].pdr_id.presence = 1;
                req->update_pdr[0].pdr_id.u16 = 1;
                removal = &req->update_pdr[0].outer_header_removal;
            } else {
                req->create_pdr[0].presence = 1;
                req->create_pdr[0].pdr_id.presence = 1;
                req->create_pdr[0].pdr_id.u16 = 3;
                req->create_pdr[0].pdi.presence = 1;
                req->create_pdr[0].pdi.source_interface.presence = 1;
                req->create_pdr[0].pdi.source_interface.u8 = OGS_PFCP_INTERFACE_ACCESS;
                req->create_pdr[0].far_id.presence = 1;
                req->create_pdr[0].far_id.u32 = 1;
                removal = &req->create_pdr[0].outer_header_removal;
            }
            removal->presence = 1;
            removal->data = &values[i];
            removal->len = 1;
            send_to_upf(sess, message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
            if (values[i] <= 8)
                CHECK(response && !error_cause);
            else
                CHECK(error_cause == OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT &&
                        error_ie == OGS_PFCP_OUTER_HEADER_REMOVAL_TYPE);
            delete(sess);
        }
    }
}

/* What a function leaves on the stack is not zero */
static void __attribute__((noinline)) fill_stack(void)
{
    volatile uint8_t octets[4096];
    size_t i;

    for (i = 0; i < sizeof(octets); i++)
        octets[i] = 0xff;
}

/* A CP F-SEID that the UPF has is found again: no other PFCP session is made for it */
static void test_session_of_a_cp_f_seid(void)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_tlv_f_seid_t *cp_f_seid = &message->pfcp_session_establishment_request.cp_f_seid;
    upf_mbs_sess_t *mbs_sess[2];
    ogs_pfcp_f_seid_t f_seid;
    upf_sess_t *sess[2];
    int i;

    cp_f_seid->presence = 1;
    cp_f_seid->data = &f_seid;
    cp_f_seid->len = 13;
    memset(&f_seid, 0, sizeof(f_seid));
    f_seid.ipv4 = 1;
    f_seid.addr = inet_addr("127.0.0.4");
    for (i = 0; i < 2; i++) {
        f_seid.seid = htobe64(100);
        fill_stack();
        sess[i] = upf_sess_add_by_message(message);
        f_seid.seid = htobe64(101);
        fill_stack();
        mbs_sess[i] = upf_mbs_sess_add_by_message(message);
    }
    CHECK(sess[0] && sess[0] == sess[1] && ogs_list_count(&upf_self()->sess_list) == 1);
    CHECK(mbs_sess[0] && mbs_sess[0] == mbs_sess[1] && ogs_list_count(&upf_self()->upf_mbs_sess_list) == 1);
    upf_sess_remove(sess[0]);
    upf_mbs_sess_remove(mbs_sess[0]);
    ogs_free(message);
}


#define FORWARDING_ID 30

/* The indirect data forwarding of a handover to \p gnb, with the QER of the default QoS flow; returns its TEID in the UPF */
static uint32_t forward_indirectly(upf_sess_t *sess, uint32_t teid, const char *gnb)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_session_modification_request_t *req = &message->pfcp_session_modification_request;
    ogs_pfcp_tlv_create_pdr_t *pdr = &req->create_pdr[0];
    ogs_pfcp_tlv_create_far_t *far = &req->create_far[0];
    ogs_pfcp_pdr_t *created = NULL;
    buffers_t b;

    memset(&b, 0, sizeof(b));
    pdr->presence = 1;
    pdr->pdr_id.presence = 1;
    pdr->pdr_id.u16 = FORWARDING_ID;
    pdr->precedence.presence = 1;
    pdr->precedence.u32 = 65535;
    pdr->pdi.presence = 1;
    pdr->pdi.source_interface.presence = 1;
    pdr->pdi.source_interface.u8 = OGS_PFCP_INTERFACE_ACCESS;
    b.f_teid.ipv4 = 1;
    b.f_teid.ch = 1;
    pdr->pdi.local_f_teid.presence = 1;
    pdr->pdi.local_f_teid.data = &b.f_teid;
    pdr->pdi.local_f_teid.len = 1;
    pdr->far_id.presence = 1;
    pdr->far_id.u32 = FORWARDING_ID;
    pdr->qer_id[0].presence = 1;
    pdr->qer_id[0].u32 = 1;
    far->presence = 1;
    far->far_id.presence = 1;
    far->far_id.u32 = FORWARDING_ID;
    far->apply_action.presence = 1;
    far->apply_action.u16 = OGS_PFCP_APPLY_ACTION_FORW;
    far->forwarding_parameters.presence = 1;
    far->forwarding_parameters.destination_interface.presence = 1;
    far->forwarding_parameters.destination_interface.u8 = OGS_PFCP_INTERFACE_ACCESS;
    b.ohc.gtpu4 = 1;
    b.ohc.teid = htobe32(teid);
    b.ohc.addr = inet_addr(gnb);
    far->forwarding_parameters.outer_header_creation.presence = 1;
    far->forwarding_parameters.outer_header_creation.data = &b.ohc;
    far->forwarding_parameters.outer_header_creation.len = 10;
    send_to_upf(sess, message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
    created = ogs_pfcp_pdr_find(&sess->pfcp, FORWARDING_ID);
    ogs_assert(created);
    return created->f_teid.teid;
}

/* TS 23.247 V19.3.0 clause 7.2.3.5: “When the UPF forwards the received MBS data packet, the sequence number shall not be changed.” */
static void test_indirect_data_forwarding(void)
{
    upf_sess_t *sess = establish(1, "127.0.0.2", NULL);
    uint32_t teid = forward_indirectly(sess, 0x2001, "127.0.0.3");
    ogs_gtp2_header_desc_t desc;
    int payload;

    send_mbs_data(UPF_ADDR, teid, DEFAULT_QFI, 0x01020304);
    CHECK(gnb_received(gnb2, &desc, &payload) && is_mbs_data(&desc, payload, 0x2001, DEFAULT_QFI, 0x01020304));
    CHECK(nothing_received());
    delete(sess);
}

int main(void)
{
    if (upf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the UPF context\n");
        return 2;
    }
    mb_upf = open_socket(MB_UPF_ADDR);
    gnb1 = open_socket("127.0.0.2");
    gnb2 = open_socket("127.0.0.3");

    test_feature();
    test_unicast();
    test_f_teid_of_the_smf();
    test_multicast();
    test_buffering_and_volume();
    test_volume_of_a_removed_urr();
    test_n6_does_not_match();
    test_reception_without_delivery();
    test_extension_header_deletion();
    test_unknown_outer_header_removal();
    test_session_of_a_cp_f_seid();
    test_indirect_data_forwarding();

    clear_response();
    printf("upf-n19mb: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
