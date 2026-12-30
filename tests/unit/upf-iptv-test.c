/*
 * 5G-MAG Reference Tools
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * IP multicast over the PDU sessions at the UPF (TS 29.244 V19.6.0 clause 5.25, TS 23.316 V19.3.0 clause 7.7.1), with the N4
 * requests of the SMF, the IGMP and MLD messages over N3 and the data of N6.
 */

#include <unistd.h>

#include "ogs-app.h"
#include "context.h"
#include "gtp-path.h"
#include "iptv.h"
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
    "      gateway: 10.45.0.1\n"
    "    - subnet: 2001:db8:cafe::/48\n"
    "      gateway: 2001:db8:cafe::1\n"
    "  iptv:\n"
    "    enabled: true\n"
    "    robustness: 2\n"
    "    query_interval: 60\n"
    "    query_response_interval: 200\n"
    "    last_member_query_interval: 100\n"
    "    max_groups: 5\n"
    "    max_sources: 6\n"
    "    mld_rule: join-mld\n";

static int upf_context_setup(void)
{
    char dir[] = "/tmp/upf-iptv-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "upf-iptv", "-c", path, NULL };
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
static uint16_t failed_pdr;
static int paging;
static char reported[2000];     /* "URR 1: +239.1.1.1 -232.1.1.1<10.9.0.1,10.9.0.2>; " */

static void clear_response(void)
{
    if (response)
        ogs_pfcp_message_free(response);
    if (response_buf)
        ogs_pkbuf_free(response_buf);
    response = NULL;
    response_buf = NULL;
    error_cause = 0;
    failed_pdr = 0;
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
}

void __wrap_ogs_pfcp_send_error_message_failed_pdr(
        ogs_pfcp_xact_t *xact, uint64_t seid, uint8_t type, uint8_t cause_value, uint16_t failed_pdr_id);
void __wrap_ogs_pfcp_send_error_message_failed_pdr(
        ogs_pfcp_xact_t *xact, uint64_t seid, uint8_t type, uint8_t cause_value, uint16_t failed_pdr_id)
{
    clear_response();
    error_cause = cause_value;
    failed_pdr = failed_pdr_id;
}

static void add_text(const char *format, ...)
{
    size_t len = strlen(reported);
    va_list ap;

    va_start(ap, format);
    vsnprintf(reported + len, sizeof(reported) - len, format, ap);
    va_end(ap);
}

static void add_addr(const ogs_ip_t *ip)
{
    char buf[OGS_ADDRSTRLEN];

    if (ip->ipv6)
        add_text("%s", inet_ntop(AF_INET6, ip->addr6, buf, sizeof(buf)));
    else
        add_text("%s", inet_ntop(AF_INET, &ip->addr, buf, sizeof(buf)));
}

static void add_flows(const char *sign, const ogs_pfcp_ip_multicast_flow_t *flow, int num)
{
    int i, j;

    for (i = 0; i < num; i++) {
        add_text(" %s", sign);
        add_addr(&flow[i].group.start);
        for (j = 0; j < flow[i].num_of_source; j++) {
            add_text(j ? "," : "<");
            add_addr(&flow[i].source[j].addr);
        }
        if (j)
            add_text(">");
    }
}

static uint32_t last_seqn;
static int timed_reports;       /* Usage Reports of a time threshold */

int __wrap_upf_pfcp_send_session_report_request(upf_sess_t *sess, ogs_pfcp_user_plane_report_t *report);
int __wrap_upf_pfcp_send_session_report_request(upf_sess_t *sess, ogs_pfcp_user_plane_report_t *report)
{
    if (report->type.downlink_data_report)
        paging++;
    if (report->type.usage_report) {
        CHECK(report->num_of_usage_report == 1);
        if (report->usage_report[0].rep_trigger.time_threshold) {
            timed_reports++;
            return OGS_OK;
        }
        CHECK(report->usage_report[0].rep_trigger.ip_multicast_join_leave == 1);
        CHECK(!report->usage_report[0].vol_measurement.tovol);
        last_seqn = report->usage_report[0].seqn;
        add_text("URR %d:", report->usage_report[0].id);
        add_flows("+", report->join, report->num_of_join);
        add_flows("-", report->leave, report->num_of_leave);
        add_text("; ");
    }
    return OGS_OK;
}

#define REPORTED(expected) do { \
    CHECK(!strcmp(reported, expected)); \
    if (strcmp(reported, expected)) \
        fprintf(stderr, "     '%s' instead of '%s'\n", reported, expected); \
    reported[0] = 0; \
} while (0)

/* === The SMF ========================================================== */

#define DEFAULT_QFI 1
#define CHANNEL_QFI 7
#define TIMED_URR 3

enum { DL_FAR = 1, UL_FAR, ACCEPT_FAR, DENY_FAR, DROP_FAR };
enum { DL_PDR = 1, UL_PDR, IGMP_PDR, IGMP_DENY_PDR, MLD_PDR, MLD_DENY_PDR, CHANNEL_PDR, MLD_CHANNEL_PDR };

static ogs_pfcp_xact_t xact;

/* What the octet IEs of a request point to */
static uint8_t octets[16384];
static size_t used;

static void set_octets(ogs_tlv_octet_t *ie, const void *data, size_t len)
{
    ogs_assert(used + len <= sizeof(octets));
    memcpy(octets + used, data, len);
    ie->presence = 1;
    ie->data = octets + used;
    ie->len = len;
    used += len;
}

static ogs_ip_t ip_of(const char *text)
{
    ogs_ip_t ip;

    memset(&ip, 0, sizeof(ip));
    if (strchr(text, ':')) {
        ip.ipv6 = 1;
        ip.len = OGS_IPV6_LEN;
        ogs_assert(inet_pton(AF_INET6, text, ip.addr6) == 1);
    } else {
        ip.ipv4 = 1;
        ip.len = OGS_IPV4_LEN;
        ogs_assert(inet_pton(AF_INET, text, &ip.addr) == 1);
    }
    return ip;
}

/* \p channels is "group" or "group<source" of each flow, with spaces between them */
static void set_channels(ogs_pfcp_tlv_ip_multicast_addressing_info_within_pfcp_session_establishment_request_t *info, const char *channels)
{
    char copy[500], *saveptr = NULL, *channel = NULL;
    int i = 0;

    ogs_cpystrn(copy, channels, sizeof(copy));
    for (channel = ogs_strtok_r(copy, " ", &saveptr); channel; channel = ogs_strtok_r(NULL, " ", &saveptr), i++) {
        char *source_text = strchr(channel, '<');
        ogs_pfcp_ip_multicast_flow_buf_t *buf = (void *)(octets + used);
        ogs_pfcp_ip_multicast_flow_t flow;
        ogs_ip_t group, source;

        ogs_assert(used + sizeof(*buf) <= sizeof(octets));
        used += sizeof(*buf);
        if (source_text) {
            *source_text++ = 0;
            source = ip_of(source_text);
        }
        group = ip_of(channel);
        ogs_pfcp_ip_multicast_flow_set(&flow, &group, source_text ? &source : NULL);
        info[i].presence = 1;
        ogs_pfcp_build_ip_multicast_flow(&info[i].ip_multicast_address, info[i].source_ip_address, &flow, buf);
    }
}

static ogs_pfcp_tlv_create_pdr_t *add_pdr(ogs_pfcp_session_establishment_request_t *req, uint16_t id, uint32_t precedence, uint32_t far_id)
{
    ogs_pfcp_tlv_create_pdr_t *pdr = req->create_pdr;

    while (pdr->presence)
        pdr++;
    pdr->presence = 1;
    pdr->pdr_id.presence = 1;
    pdr->pdr_id.u16 = id;
    pdr->precedence.presence = 1;
    pdr->precedence.u32 = precedence;
    pdr->pdi.presence = 1;
    pdr->pdi.source_interface.presence = 1;
    pdr->pdi.source_interface.u8 = OGS_PFCP_INTERFACE_CORE;
    pdr->far_id.presence = 1;
    pdr->far_id.u32 = far_id;
    return pdr;
}

static void set_uplink(ogs_pfcp_tlv_create_pdr_t *pdr, int n)
{
    ogs_pfcp_f_teid_t f_teid;

    memset(&f_teid, 0, sizeof(f_teid));
    f_teid.ipv4 = 1;
    f_teid.teid = htobe32(0x2000 + n);
    f_teid.addr = inet_addr(UPF_ADDR);
    pdr->pdi.source_interface.u8 = OGS_PFCP_INTERFACE_ACCESS;
    set_octets(&pdr->pdi.local_f_teid, &f_teid, 9);
    pdr->pdi.qfi.presence = 1;
    pdr->pdi.qfi.u8 = DEFAULT_QFI;
}

/* An uplink PDR for the joins and leaves of \p channels, NULL: of any. That of IGMP has an SDF filter with its IP protocol, and that
 * of MLD the predefined rule of the UPF. */
static void add_control(ogs_pfcp_session_establishment_request_t *req, int n, uint16_t id, uint32_t precedence, uint32_t far_id,
        const char *channels, uint32_t urr_id)
{
    static const char igmp[] = "permit out 2 from any to assigned";
    ogs_pfcp_tlv_create_pdr_t *pdr = add_pdr(req, id, precedence, far_id);
    uint8_t filter[4 + sizeof(igmp) - 1] = { 1, 0, 0, sizeof(igmp) - 1 };

    set_uplink(pdr, n);
    if (id == MLD_PDR || id == MLD_DENY_PDR) {
        set_octets(&pdr->activate_predefined_rules[0], "join-mld", 8);
    } else {
        memcpy(filter + 4, igmp, sizeof(igmp) - 1);
        set_octets(&pdr->pdi.sdf_filter[0], filter, sizeof(filter));
    }
    if (channels)
        set_channels(pdr->ip_multicast_addressing_info, channels);
    if (urr_id) {
        pdr->urr_id[0].presence = 1;
        pdr->urr_id[0].u32 = urr_id;
    }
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

static void create_far(ogs_pfcp_tlv_create_far_t *far, uint32_t id, uint16_t action)
{
    far->presence = 1;
    far->far_id.presence = 1;
    far->far_id.u32 = id;
    far->apply_action.presence = 1;
    far->apply_action.u16 = action;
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

/* The PDU session of the UE \p n: 10.45.0.(10 + n) and 2001:db8:cafe:n::/64 with the interface identifier ::(10 + n). It may join
 * \p channels, all of them on the QoS flow CHANNEL_QFI. */
static upf_sess_t *establish(int n, const char *gnb, const char *channels, const char *mld_channels)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_session_establishment_request_t *req = &message->pfcp_session_establishment_request;
    ogs_pfcp_tlv_create_far_t *far = req->create_far;
    ogs_pfcp_tlv_create_pdr_t *pdr = NULL;
    ogs_pfcp_f_seid_t f_seid;
    ogs_pfcp_outer_header_creation_t ohc;
    ogs_pfcp_ue_ip_addr_t ue_ip;
    ogs_ip_t prefix;
    char text[OGS_ADDRSTRLEN];
    upf_sess_t *sess = NULL;

    used = 0;
    memset(&f_seid, 0, sizeof(f_seid));
    f_seid.seid = 100 + n;
    f_seid.ipv4 = 1;
    f_seid.addr = inet_addr("127.0.0.4");
    sess = upf_sess_add(&f_seid);
    ogs_assert(sess);

    memset(&ue_ip, 0, sizeof(ue_ip));
    ue_ip.ipv4 = ue_ip.ipv6 = 1;
    ue_ip.sd = OGS_PFCP_UE_IP_DST;
    ue_ip.both.addr = htobe32(0x0a2d0000 + 10 + n);
    snprintf(text, sizeof(text), "2001:db8:cafe:%d::%d", n, 10 + n);
    prefix = ip_of(text);
    memcpy(ue_ip.both.addr6, prefix.addr6, OGS_IPV6_LEN);
    pdr = add_pdr(req, DL_PDR, 65535, DL_FAR);
    set_octets(&pdr->pdi.ue_ip_address, &ue_ip, 21);
    pdr->qer_id[0].presence = 1;
    pdr->qer_id[0].u32 = 1;
    set_uplink(add_pdr(req, UL_PDR, 65535, UL_FAR), n);
    if (channels) {
        add_control(req, n, IGMP_PDR, 100, ACCEPT_FAR, channels, 1);
        add_control(req, n, IGMP_DENY_PDR, 200, DENY_FAR, NULL, 0);
        pdr = add_pdr(req, CHANNEL_PDR, 100, DL_FAR);
        set_channels(pdr->pdi.ip_multicast_addressing_info, channels);
        pdr->qer_id[0].presence = 1;
        pdr->qer_id[0].u32 = 2;
    }
    if (mld_channels) {
        add_control(req, n, MLD_PDR, 100, ACCEPT_FAR, mld_channels, 2);
        add_control(req, n, MLD_DENY_PDR, 200, DENY_FAR, NULL, 2);
        pdr = add_pdr(req, MLD_CHANNEL_PDR, 100, DL_FAR);
        set_channels(pdr->pdi.ip_multicast_addressing_info, mld_channels);
        pdr->qer_id[0].presence = 1;
        pdr->qer_id[0].u32 = 2;
    }

    create_far(far, DL_FAR, gnb ? OGS_PFCP_APPLY_ACTION_FORW : OGS_PFCP_APPLY_ACTION_BUFF | OGS_PFCP_APPLY_ACTION_NOCP);
    if (gnb) {
        memset(&ohc, 0, sizeof(ohc));
        ohc.gtpu4 = 1;
        ohc.teid = htobe32(0x1000 + n);
        ohc.addr = inet_addr(gnb);
        far->forwarding_parameters.presence = 1;
        far->forwarding_parameters.destination_interface.presence = 1;
        far->forwarding_parameters.destination_interface.u8 = OGS_PFCP_INTERFACE_ACCESS;
        set_octets(&far->forwarding_parameters.outer_header_creation, &ohc, 10);
    }
    create_far(++far, UL_FAR, OGS_PFCP_APPLY_ACTION_FORW);
    far->forwarding_parameters.presence = 1;
    far->forwarding_parameters.destination_interface.presence = 1;
    far->forwarding_parameters.destination_interface.u8 = OGS_PFCP_INTERFACE_CORE;
    create_far(++far, ACCEPT_FAR, OGS_PFCP_APPLY_ACTION_IPMA);
    create_far(++far, DENY_FAR, OGS_PFCP_APPLY_ACTION_IPMD);
    create_qer(&req->create_qer[0], 1, DEFAULT_QFI);
    create_qer(&req->create_qer[1], 2, CHANNEL_QFI);
    for (int i = 0; i < 2; i++) {
        ogs_pfcp_reporting_triggers_t triggers;

        memset(&triggers, 0, sizeof(triggers));
        triggers.ip_multicast_join_leave = 1;
        req->create_urr[i].presence = 1;
        req->create_urr[i].urr_id.presence = 1;
        req->create_urr[i].urr_id.u32 = i + 1;
        req->create_urr[i].measurement_method.presence = 1;
        req->create_urr[i].measurement_method.u8 = OGS_PFCP_MEASUREMENT_METHOD_EVENT;
        req->create_urr[i].reporting_triggers.presence = 1;
        req->create_urr[i].reporting_triggers.u24 =
            triggers.reptri_5 << 16 | triggers.reptri_6 << 8 | triggers.reptri_7;
    }
    req->pdn_type.presence = 1;
    req->pdn_type.u8 = OGS_PDU_SESSION_TYPE_IPV4V6;
    send_to_upf(sess, message, OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    return sess;
}

/* The policy of the PDR changes to \p channels */
static void update_channels(upf_sess_t *sess, uint16_t pdr_id, const char *channels)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_tlv_update_pdr_t *pdr = &message->pfcp_session_modification_request.update_pdr[0];

    used = 0;
    pdr->presence = 1;
    pdr->pdr_id.presence = 1;
    pdr->pdr_id.u16 = pdr_id;
    set_channels(pdr->ip_multicast_addressing_info, channels);
    send_to_upf(sess, message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
}

static void remove_pdrs(upf_sess_t *sess, uint16_t first, uint16_t second)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_tlv_remove_pdr_t *pdr = message->pfcp_session_modification_request.remove_pdr;

    pdr[0].presence = pdr[0].pdr_id.presence = 1;
    pdr[0].pdr_id.u16 = first;
    pdr[1].presence = pdr[1].pdr_id.presence = 1;
    pdr[1].pdr_id.u16 = second;
    send_to_upf(sess, message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
}

static void delete(upf_sess_t *sess)
{
    send_to_upf(sess, ogs_calloc(1, sizeof(ogs_pfcp_message_t)), OGS_PFCP_SESSION_DELETION_REQUEST_TYPE);
}

/* === The UE and the network data ====================================== */

static int gnb1, gnb2;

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

static uint16_t checksum(const uint8_t *p, size_t len, uint32_t sum)
{
    size_t i;

    for (i = 0; i < len; i++)
        sum += i & 1 ? p[i] : p[i] << 8;
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return ~sum;
}

static void put16(uint8_t *p, uint16_t value)
{
    p[0] = value >> 8;
    p[1] = value;
}

/* A packet of the UE \p n, over N3 */
static void send_uplink(int n, uint8_t qfi, const uint8_t *packet, size_t len)
{
    ogs_gtp2_header_desc_t desc;
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, 2100);
    struct sockaddr_in sin;

    ogs_pkbuf_reserve(pkbuf, 100);
    ogs_pkbuf_put_data(pkbuf, packet, len);
    memset(&desc, 0, sizeof(desc));
    desc.type = OGS_GTPU_MSGTYPE_GPDU;
    desc.teid = 0x2000 + n;
    desc.pdu_type = OGS_GTP2_EXTENSION_HEADER_PDU_TYPE_UL_PDU_SESSION_INFORMATION;
    desc.qos_flow_identifier = qfi;
    ogs_gtp2_encapsulate_header(&desc, pkbuf);
    ((ogs_gtp2_header_t *)pkbuf->data)->teid = htobe32(desc.teid);
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons(GTPU_PORT);
    sin.sin_addr.s_addr = inet_addr(UPF_ADDR);
    CHECK(sendto(gnb1, pkbuf->data, pkbuf->len, 0, (struct sockaddr *)&sin, sizeof(sin)) == pkbuf->len);
    ogs_pkbuf_free(pkbuf);
    run_upf();
}

enum { IS_IN = 1, IS_EX, TO_IN, TO_EX, ALLOW, BLOCK };

/* A report of one group of the UE \p n from \p from (NULL: its own address); \p sources are separated by spaces */
static void send_report_from(int n, const char *from, uint8_t type, const char *group, const char *sources)
{
    uint8_t packet[1500], *p = NULL;
    ogs_ip_t group_ip = ip_of(group), source;
    int addr_len = group_ip.len, header = group_ip.ipv4 ? 24 : 48, num = 0;
    char copy[1000], text[OGS_ADDRSTRLEN], *saveptr = NULL, *one = NULL;
    size_t len;

    memset(packet, 0, sizeof(packet));
    p = packet + header;
    p[0] = group_ip.ipv4 ? 0x22 : 143;
    p[7] = 1;
    p[8] = type;
    memcpy(p + 12, group_ip.ipv4 ? (void *)&group_ip.addr : (void *)group_ip.addr6, addr_len);
    ogs_cpystrn(copy, sources, sizeof(copy));
    for (one = ogs_strtok_r(copy, " ", &saveptr); one; one = ogs_strtok_r(NULL, " ", &saveptr)) {
        source = ip_of(one);
        memcpy(p + 12 + ++num * addr_len, source.ipv4 ? (void *)&source.addr : (void *)source.addr6, addr_len);
    }
    put16(p + 10, num);
    len = 12 + (1 + num) * addr_len;
    if (group_ip.ipv4) {
        put16(p + 2, checksum(p, len, 0));
        packet[0] = 0x46;
        put16(packet + 2, header + len);
        packet[8] = 1;
        packet[9] = IPPROTO_IGMP;
        snprintf(text, sizeof(text), "10.45.0.%d", 10 + n);
        source = ip_of(from ? from : text);
        memcpy(packet + 12, &source.addr, 4);
        source = ip_of("224.0.0.22");
        memcpy(packet + 16, &source.addr, 4);
        packet[20] = 0x94;
        packet[21] = 4;
        put16(packet + 10, checksum(packet, 24, 0));
    } else {
        packet[0] = 0x60;
        put16(packet + 4, 8 + len);
        packet[7] = 1;
        snprintf(text, sizeof(text), "fe80::%d", 10 + n);
        source = ip_of(from ? from : text);
        memcpy(packet + 8, source.addr6, 16);
        source = ip_of("ff02::16");
        memcpy(packet + 24, source.addr6, 16);
        packet[40] = IPPROTO_ICMPV6;
        packet[42] = 5;
        packet[43] = 2;
        packet[46] = 1;
        put16(p + 2, checksum(p, len, (uint16_t)~checksum(packet + 8, 32, 0) + len + IPPROTO_ICMPV6));
    }
    send_uplink(n, DEFAULT_QFI, packet, header + len);
}

static void send_report(int n, uint8_t type, const char *group, const char *sources)
{
    send_report_from(n, NULL, type, group, sources);
}

/* A data packet of N6 of 60 octets; whether some PDU session has it */
static bool send_data(const char *source, const char *group)
{
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, 200);
    ogs_ip_t from = ip_of(source), to = ip_of(group);
    bool delivered;

    ogs_pkbuf_put(pkbuf, 60);
    memset(pkbuf->data, 0, 60);
    if (from.ipv4) {
        pkbuf->data[0] = 0x45;
        memcpy(pkbuf->data + 12, &from.addr, 4);
        memcpy(pkbuf->data + 16, &to.addr, 4);
    } else {
        pkbuf->data[0] = 0x60;
        memcpy(pkbuf->data + 8, from.addr6, 16);
        memcpy(pkbuf->data + 24, to.addr6, 16);
    }
    delivered = upf_iptv_deliver(pkbuf);
    ogs_pkbuf_free(pkbuf);
    return delivered;
}

/* The number of data packets, of 60 octets, that \p gnb has for the UE \p n on the QoS flow of the channels */
static int data_received(int gnb, int n)
{
    ogs_gtp2_header_desc_t desc;
    int payload, num = 0;

    while (gnb_received(gnb, &desc, &payload))
        if (payload == 60 && desc.teid == 0x1000 + n && desc.qos_flow_identifier == CHANNEL_QFI)
            num++;
    return num;
}

/* The number of packets of \p len octets on the default QoS flow: a query of IGMPv3 has 36 and one of MLDv2 76, and 4 and none more
 * for a source and a group */
static int queries_received(int gnb, int len)
{
    ogs_gtp2_header_desc_t desc;
    int payload, num = 0;

    while (gnb_received(gnb, &desc, &payload))
        if (payload == len && desc.qos_flow_identifier == DEFAULT_QFI)
            num++;
    return num;
}

/* The time goes on for the UPF */
static void wait_ms(int ms)
{
    ogs_time_t end = ogs_get_monotonic_time() + ogs_time_from_msec(ms);

    while (ogs_get_monotonic_time() < end) {
        ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(5));
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
    }
}

static void drain(void)
{
    data_received(gnb1, 0);
    data_received(gnb2, 0);
}

/* === The tests ======================================================== */

static void test_config_values(void)
{
    upf_iptv_config_t *config = &upf_self()->iptv;

    CHECK(ogs_pfcp_self()->up_function_features.iptv == 1);
    CHECK(config->enabled && config->router.query_interval == 60 && config->router.query_response_interval == 200);
    CHECK(config->router.last_member_query_interval == 100 && config->router.max_group == 5 && config->router.max_source == 6);
    CHECK(!strcmp(config->mld_rule, "join-mld"));
}

/* Two PDU sessions join a channel, each one leaves, and only they have the data, once */
static void test_replication(void)
{
    upf_sess_t *one = establish(1, "127.0.0.2", "239.1.1.1 232.1.1.1<10.9.0.1", NULL);
    upf_sess_t *two = establish(2, "127.0.0.3", "239.1.1.1", NULL);
    upf_sess_t *three = establish(3, "127.0.0.3", NULL, NULL);

    CHECK(response && response->pfcp_session_establishment_response.cause.u8 == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(one->iptv && two->iptv && !three->iptv);
    wait_ms(20);
    CHECK(queries_received(gnb1, 36) == 1);
    CHECK(queries_received(gnb2, 36) == 1);

    CHECK(!send_data("10.9.0.1", "239.1.1.1"));
    send_report(1, TO_EX, "239.1.1.1", "");
    REPORTED("URR 1: +239.1.1.1; ");
    CHECK(send_data("10.9.0.1", "239.1.1.1"));
    CHECK(data_received(gnb1, 1) == 1 && data_received(gnb2, 2) == 0);
    send_report(2, TO_EX, "239.1.1.1", "");
    REPORTED("URR 1: +239.1.1.1; ");
    CHECK(last_seqn == 0);
    CHECK(send_data("10.9.0.1", "239.1.1.1"));
    CHECK(send_data("10.9.0.2", "239.1.1.1"));
    CHECK(data_received(gnb1, 1) == 2 && data_received(gnb2, 2) == 2);

    /* a source specific channel */
    send_report(1, ALLOW, "232.1.1.1", "10.9.0.1 10.9.0.2");
    REPORTED("URR 1: +232.1.1.1<10.9.0.1>; ");
    CHECK(last_seqn == 1);
    CHECK(send_data("10.9.0.1", "232.1.1.1"));
    CHECK(send_data("10.9.0.2", "232.1.1.1"));
    CHECK(send_data("10.9.0.1", "232.1.1.1"));
    CHECK(data_received(gnb1, 1) == 2 && data_received(gnb2, 2) == 0);

    /* the leave is done after the queries that nobody answers */
    send_report(1, TO_IN, "239.1.1.1", "");
    REPORTED("");
    CHECK(queries_received(gnb1, 36) == 1);
    wait_ms(150);
    CHECK(queries_received(gnb1, 36) == 1);
    wait_ms(100);
    REPORTED("URR 1: -239.1.1.1; ");
    CHECK(send_data("10.9.0.1", "239.1.1.1"));
    CHECK(data_received(gnb1, 1) == 0 && data_received(gnb2, 2) == 1);

    /* a PDU session that ends has no more data, and nothing is reported */
    delete(two);
    CHECK(!send_data("10.9.0.1", "239.1.1.1"));
    delete(three);
    delete(one);
    CHECK(!send_data("10.9.0.1", "232.1.1.1"));
    REPORTED("");
}

/* What the UPF asks to its data network: "J 239.1.1.1; L 232.1.1.1<10.9.0.1; " */
static char upstream[500];

static void add_upstream(const char *what, int family, const void *source, const void *group)
{
    size_t len = strlen(upstream);
    char text[2][INET6_ADDRSTRLEN];

    inet_ntop(family, group, text[0], sizeof(text[0]));
    if (source)
        inet_ntop(family, source, text[1], sizeof(text[1]));
    snprintf(upstream + len, sizeof(upstream) - len, "%s %s%s%s%s; ", what, text[0], source ? "<" : "", source ? text[1] : "",
            source ? ">" : "");
}

int __wrap_multicastrouter_join(int family, const void *source, const void *group);
int __wrap_multicastrouter_join(int family, const void *source, const void *group)
{
    add_upstream("J", family, source, group);
    return OGS_OK;
}

void __wrap_multicastrouter_leave(int family, const void *source, const void *group);
void __wrap_multicastrouter_leave(int family, const void *source, const void *group)
{
    add_upstream("L", family, source, group);
}

#define UPSTREAM(expected) do { \
    if (strcmp(upstream, expected)) \
        fprintf(stderr, "upstream: %s\n", upstream); \
    CHECK(!strcmp(upstream, expected)); \
    upstream[0] = 0; \
} while (0)

/* The first PDU session joins the channel in the data network and the last one leaves it */
static void test_upstream(void)
{
    upf_sess_t *one = establish(1, "127.0.0.2", "239.1.1.1 232.1.1.1<10.9.0.1", NULL);
    upf_sess_t *two = establish(2, "127.0.0.3", "239.1.1.1", "ff1e::1");

    upf_self()->mbs_multicastrouter_activate = true;
    send_report(1, TO_EX, "239.1.1.1", "");
    UPSTREAM("J 239.1.1.1; ");
    send_report(2, TO_EX, "239.1.1.1", "");
    send_report(2, TO_EX, "239.1.1.9", "");
    UPSTREAM("");
    send_report(1, ALLOW, "232.1.1.1", "10.9.0.1");
    UPSTREAM("J 232.1.1.1<10.9.0.1>; ");
    send_report(2, TO_EX, "ff1e::1", "");
    UPSTREAM("J ff1e::1; ");
    update_channels(one, IGMP_PDR, "239.1.1.1");
    UPSTREAM("L 232.1.1.1<10.9.0.1>; ");
    delete(one);
    UPSTREAM("");
    remove_pdrs(two, IGMP_PDR, IGMP_DENY_PDR);
    UPSTREAM("L 239.1.1.1; ");
    delete(two);
    UPSTREAM("L ff1e::1; ");
    upf_self()->mbs_multicastrouter_activate = false;
    reported[0] = 0;
}

/* The sources that a rule denies, and those that the UE excludes, of a group that the UE has */
static void test_sources_of_a_group(void)
{
    upf_sess_t *sess = establish(1, "127.0.0.2", "239.1.1.1 239.1.1.2", NULL);
    ogs_pfcp_session_establishment_request_t *like = ogs_calloc(1, sizeof(*like));
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));

    used = 0;
    add_control(like, 1, 30, 50, DENY_FAR, "239.1.1.1<10.9.0.9", 0);
    message->pfcp_session_modification_request.create_pdr[0] = like->create_pdr[0];
    send_to_upf(sess, message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
    ogs_free(like);
    CHECK(response && response->pfcp_session_modification_response.cause.u8 == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    wait_ms(20);
    drain();

    send_report(1, TO_EX, "239.1.1.1", "");
    REPORTED("URR 1: +239.1.1.1; ");
    CHECK(send_data("10.9.0.9", "239.1.1.1"));
    CHECK(data_received(gnb1, 1) == 0);
    CHECK(send_data("10.9.0.1", "239.1.1.1"));
    CHECK(data_received(gnb1, 1) == 1);

    send_report(1, TO_EX, "239.1.1.2", "10.9.0.8");
    REPORTED("URR 1: +239.1.1.2; ");
    CHECK(send_data("10.9.0.8", "239.1.1.2"));
    CHECK(data_received(gnb1, 1) == 0);
    CHECK(send_data("10.9.0.9", "239.1.1.2"));
    CHECK(data_received(gnb1, 1) == 1);
    delete(sess);
}

/* The joins that a rule accepts, those that another one denies, and the changes of the rules */
static void test_access_control(void)
{
    upf_sess_t *sess = establish(1, "127.0.0.2", "239.1.1.1", NULL);

    wait_ms(20);
    drain();
    send_report(1, TO_EX, "239.1.1.2", "");
    REPORTED("");
    CHECK(!send_data("10.9.0.1", "239.1.1.2"));
    send_report(1, TO_EX, "239.1.1.1", "");
    REPORTED("URR 1: +239.1.1.1; ");

    /* the policy of both PDRs changes to another channel: the first one ends, and the UE is asked again */
    update_channels(sess, IGMP_PDR, "239.1.1.2");
    CHECK(response && response->pfcp_session_modification_response.cause.u8 == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    REPORTED("URR 1: -239.1.1.1; ");
    update_channels(sess, CHANNEL_PDR, "239.1.1.2");
    CHECK(!send_data("10.9.0.1", "239.1.1.1"));
    wait_ms(20);
    CHECK(queries_received(gnb1, 36) == 1);
    send_report(1, IS_EX, "239.1.1.2", "");
    REPORTED("URR 1: +239.1.1.2; ");
    send_data("10.9.0.1", "239.1.1.2");
    CHECK(data_received(gnb1, 1) == 1);

    /* a change of the downlink PDR only: the UE is not asked, and the next packet has the new rules */
    update_channels(sess, CHANNEL_PDR, "239.1.1.2<10.9.0.7");
    send_data("10.9.0.1", "239.1.1.2");
    CHECK(data_received(gnb1, 1) == 0);
    send_data("10.9.0.7", "239.1.1.2");
    wait_ms(20);
    CHECK(data_received(gnb1, 1) == 1);

    /* without rules, IP multicast over the PDU session ends */
    remove_pdrs(sess, IGMP_PDR, IGMP_DENY_PDR);
    REPORTED("URR 1: -239.1.1.2; ");
    CHECK(!sess->iptv);
    CHECK(!send_data("10.9.0.7", "239.1.1.2"));
    delete(sess);
}

/* MLD is that of the predefined rule of the configuration, and an unknown one is refused */
static void test_mld(void)
{
    upf_sess_t *sess = establish(1, "127.0.0.2", NULL, "ff1e::1 ff3e::2<2001:db8::9");
    ogs_pfcp_message_t *message = NULL;
    ogs_pfcp_tlv_create_pdr_t *pdr = NULL;

    wait_ms(20);
    CHECK(queries_received(gnb1, 76) == 1);
    send_report(1, TO_EX, "ff1e::1", "");
    REPORTED("URR 2: +ff1e::1; ");
    send_report(1, ALLOW, "ff3e::2", "2001:db8::8 2001:db8::9");
    REPORTED("URR 2: +ff3e::2<2001:db8::9>; ");
    send_data("2001:db8::8", "ff1e::1");
    send_data("2001:db8::8", "ff3e::2");
    send_data("2001:db8::9", "ff3e::2");
    CHECK(data_received(gnb1, 1) == 2);
    /* an IGMP message of a PDU session without rules for it is an ordinary packet */
    send_report(1, TO_EX, "239.1.1.1", "");
    REPORTED("");

    message = ogs_calloc(1, sizeof(*message));
    pdr = &message->pfcp_session_modification_request.create_pdr[0];
    used = 0;
    pdr->presence = pdr->pdr_id.presence = pdr->precedence.presence = pdr->pdi.presence = pdr->far_id.presence = 1;
    pdr->pdr_id.u16 = 30;
    pdr->far_id.u32 = ACCEPT_FAR;
    set_uplink(pdr, 1);
    set_octets(&pdr->activate_predefined_rules[0], "join-mld2", 9);
    send_to_upf(sess, message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
    CHECK(error_cause == OGS_PFCP_CAUSE_RULE_CREATION_MODIFICATION_FAILURE && failed_pdr == 30);
    CHECK(!ogs_pfcp_pdr_find(&sess->pfcp, 30));
    delete(sess);
}

/* The messages that a UE should not send */
static void test_hostile_ue(void)
{
    upf_sess_t *sess = establish(1, "127.0.0.2", "239.1.1.1 239.1.1.2 239.1.1.3 239.1.1.4 239.1.1.5 239.1.1.6", "ff1e::1");
    uint8_t packet[60] = { 0x45, 0, 0, 60, 0, 0, 0, 0, 1, IPPROTO_IGMP };
    char group[20];
    int i;

    wait_ms(20);
    drain();
    send_report_from(1, "10.45.0.99", TO_EX, "239.1.1.1", "");
    send_report_from(1, "fe80::99", TO_EX, "ff1e::1", "");
    REPORTED("");
    /* a host without address, as RFC 9776 lets it be */
    send_report_from(1, "0.0.0.0", TO_EX, "239.1.1.1", "");
    REPORTED("URR 1: +239.1.1.1; ");
    for (i = 0; i < 60; i++)        /* neither valid nor data that goes on to N6 */
        send_uplink(1, DEFAULT_QFI, packet, i);
    REPORTED("");
    for (i = 2; i <= 6; i++) {
        snprintf(group, sizeof(group), "239.1.1.%d", i);
        send_report(1, TO_EX, group, "");
    }
    REPORTED("URR 1: +239.1.1.2; URR 1: +239.1.1.3; URR 1: +239.1.1.4; URR 1: +239.1.1.5; ");
    delete(sess);
}

/* The data waits in the UPF while the user plane is not active, with one report to the SMF, and there is no General Query */
static void test_without_user_plane(void)
{
    upf_sess_t *sess = establish(1, NULL, "239.1.1.1", NULL);

    paging = 0;
    wait_ms(20);
    CHECK(paging == 0);
    send_report(1, TO_EX, "239.1.1.1", "");
    reported[0] = 0;
    send_data("10.9.0.1", "239.1.1.1");
    CHECK(paging == 1);
    send_data("10.9.0.1", "239.1.1.1");
    CHECK(paging == 1);
    delete(sess);
}

/* A URR that measures at once and reports each second */
static void create_timed_urr(upf_sess_t *sess)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_tlv_create_urr_t *urr = &message->pfcp_session_modification_request.create_urr[0];
    ogs_pfcp_reporting_triggers_t triggers;
    ogs_pfcp_measurement_information_t information;

    used = 0;
    memset(&triggers, 0, sizeof(triggers));
    triggers.time_threshold = 1;
    memset(&information, 0, sizeof(information));
    information.istm = 1;
    urr->presence = 1;
    urr->urr_id.presence = 1;
    urr->urr_id.u32 = TIMED_URR;
    urr->measurement_method.presence = 1;
    urr->measurement_method.u8 = OGS_PFCP_MEASUREMENT_METHOD_DURATION;
    urr->reporting_triggers.presence = 1;
    urr->reporting_triggers.u24 = triggers.reptri_5 << 16 | triggers.reptri_6 << 8 | triggers.reptri_7;
    urr->time_threshold.presence = 1;
    urr->time_threshold.u32 = 1;
    set_octets(&urr->measurement_information, &information, 1);
    send_to_upf(sess, message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
}

/* TS 29.244 V19.6.0 clause 5.2.2.3.1: “When being instructed to remove a URR or the last PDR associated to a URR, the UP function shall stop its ongoing measurements for the URR”.
 * So it is when the rules of the PDU session go with a request that is refused. */
static void test_removed_urr(void)
{
    upf_sess_t *sess = establish(1, "127.0.0.2", NULL, NULL);
    ogs_pfcp_message_t *message = NULL;

    timed_reports = 0;
    create_timed_urr(sess);
    CHECK(!error_cause);
    wait_ms(1100);
    CHECK(timed_reports == 1);

    message = ogs_calloc(1, sizeof(*message));
    message->pfcp_session_modification_request.remove_urr[0].presence = 1;
    message->pfcp_session_modification_request.remove_urr[0].urr_id.presence = 1;
    message->pfcp_session_modification_request.remove_urr[0].urr_id.u32 = TIMED_URR;
    send_to_upf(sess, message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
    CHECK(!error_cause);
    timed_reports = 0;
    wait_ms(1100);
    CHECK(timed_reports == 0);

    create_timed_urr(sess);
    message = ogs_calloc(1, sizeof(*message));
    message->pfcp_session_modification_request.update_qer[0].presence = 1;
    message->pfcp_session_modification_request.update_qer[0].qer_id.presence = 1;
    message->pfcp_session_modification_request.update_qer[0].qer_id.u32 = 99;
    send_to_upf(sess, message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
    CHECK(error_cause);
    wait_ms(1100);
    CHECK(timed_reports == 0);
    delete(sess);
}

/* A PFCP session that is established again with another PDU session type keeps no UE IP address of the one that it had */
static void test_another_session_type(void)
{
    upf_sess_t *sess = establish(1, "127.0.0.2", NULL, NULL);
    ogs_pfcp_pdr_t *pdr = ogs_pfcp_pdr_find(&sess->pfcp, DL_PDR);

    ogs_assert(pdr && sess->ipv4 && sess->ipv6);
    CHECK(upf_sess_set_ue_ip(sess, OGS_PDU_SESSION_TYPE_IPV4, pdr) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(sess->ipv4 && !sess->ipv6);
    CHECK(upf_sess_set_ue_ip(sess, OGS_PDU_SESSION_TYPE_IPV6, pdr) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(!sess->ipv4 && sess->ipv6);
    delete(sess);
}

/* Without upf.iptv.enabled the same rules do nothing */
static void test_disabled(void)
{
    upf_sess_t *sess = NULL;

    upf_self()->iptv.enabled = false;
    sess = establish(1, "127.0.0.2", "239.1.1.1", NULL);
    CHECK(!sess->iptv);
    wait_ms(20);
    CHECK(queries_received(gnb1, 36) == 0);
    delete(sess);
    upf_self()->iptv.enabled = true;
}

int main(void)
{
    if (upf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the UPF context\n");
        return 2;
    }
    gnb1 = open_socket("127.0.0.2");
    gnb2 = open_socket("127.0.0.3");

    test_config_values();
    test_replication();
    test_upstream();
    test_sources_of_a_group();
    test_access_control();
    test_mld();
    test_hostile_ue();
    test_without_user_plane();
    test_removed_urr();
    test_another_session_type();
    test_disabled();

    clear_response();
    printf("upf-iptv: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
