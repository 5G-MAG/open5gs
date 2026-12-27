/*
 * The CN-TL of the UPF: see tsn-tl.h.
 */

#include "context.h"
#include "tsn-tl.h"

#ifdef __linux__
#include <net/if.h>
#include <netpacket/packet.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

static struct {
    int num_of_interface;
    ogs_pfcp_tl_interface_t interface[OGS_PFCP_TL_MAX_INTERFACE];
    bool vlan_tag_capable;
    bool has_buffer_capability;
    uint16_t buffer_capability;
} config;

static void tx_final(void);
static bool tsn_send_gtpu(ogs_pfcp_pdr_t *pdr, ogs_pkbuf_t *sendbuf, uint32_t teid);

bool upf_tsn_enabled(void)
{
    return config.num_of_interface > 0;
}

void upf_tsn_final(void)
{
    tx_final();
    ogs_pfcp_set_gtpu_send_hook(NULL);
    memset(&config, 0, sizeof(config));
}

static int parse_mac(const char *text, uint8_t *mac)
{
    unsigned int b[6];
    int i;

    if (!text || sscanf(text, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6)
        return OGS_ERROR;
    for (i = 0; i < 6; i++)
        mac[i] = b[i];
    return OGS_OK;
}

/*
 * upf.tsn: interface (a list of mac and name: the ES interfaces of the CN-TL), vlan_tag_capable (the interfaces tag and untag frames with a C-TAG
 * of the network; default false) and buffer_ms (the buffer capability of a Talker; absent: not given).
 */
int upf_tsn_parse_config(ogs_yaml_iter_t *iter)
{
    ogs_yaml_iter_t tsn_iter;

    upf_tsn_final();

    ogs_yaml_iter_recurse(iter, &tsn_iter);
    while (ogs_yaml_iter_next(&tsn_iter)) {
        const char *key = ogs_yaml_iter_key(&tsn_iter);

        ogs_assert(key);
        if (!strcmp(key, "interface")) {
            ogs_yaml_iter_t array, item;

            ogs_yaml_iter_recurse(&tsn_iter, &array);
            do {
                const char *mac = NULL, *name = NULL;

                OGS_YAML_ARRAY_NEXT(&array, &item);
                while (ogs_yaml_iter_next(&item)) {
                    const char *k = ogs_yaml_iter_key(&item);

                    ogs_assert(k);
                    if (!strcmp(k, "mac"))
                        mac = ogs_yaml_iter_value(&item);
                    else if (!strcmp(k, "name"))
                        name = ogs_yaml_iter_value(&item);
                    else
                        ogs_warn("unknown key `upf.tsn.interface.%s`", k);
                }
                if (config.num_of_interface >= OGS_PFCP_TL_MAX_INTERFACE ||
                        parse_mac(mac, config.interface[config.num_of_interface].mac) != OGS_OK ||
                        (name && strlen(name) > OGS_PFCP_TL_MAX_NAME)) {
                    ogs_error("Invalid upf.tsn.interface in '%s'", ogs_app()->file);
                    return OGS_ERROR;
                }
                if (name)
                    ogs_cpystrn(config.interface[config.num_of_interface].name, name, sizeof(config.interface[0].name));
                config.num_of_interface++;
            } while (ogs_yaml_iter_type(&array) == YAML_SEQUENCE_NODE);
        } else if (!strcmp(key, "vlan_tag_capable")) {
            config.vlan_tag_capable = ogs_yaml_iter_bool(&tsn_iter);
        } else if (!strcmp(key, "buffer_ms")) {
            const char *v = ogs_yaml_iter_value(&tsn_iter);

            config.has_buffer_capability = true;
            config.buffer_capability = v ? atoi(v) : 0;
        } else {
            ogs_warn("unknown key `upf.tsn.%s`", key);
        }
    }

    /* a UPF with the CN-TL function says so.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.26A.1. */
    if (config.num_of_interface > 0) {
        ogs_pfcp_self()->up_function_features.cn_tl = 1;
        ogs_pfcp_set_gtpu_send_hook(tsn_send_gtpu);
    }

    return OGS_OK;
}

static bool is_interface_of_cn_tl(const uint8_t *mac)
{
    int i;

    for (i = 0; i < config.num_of_interface; i++)
        if (memcmp(config.interface[i].mac, mac, 6) == 0)
            return true;
    return false;
}

static ogs_pfcp_tl_stream_t *find_stream(upf_sess_t *sess, const uint8_t *mac, uint16_t unique_id)
{
    int i;

    for (i = 0; i < UPF_TSN_MAX_STREAM; i++)
        if (sess->tn_stream_used[i] && sess->tn_stream[i].unique_id == unique_id &&
                memcmp(sess->tn_stream[i].stream_mac, mac, 6) == 0)
            return &sess->tn_stream[i];
    return NULL;
}

static void remove_stream(upf_sess_t *sess, ogs_pfcp_tl_stream_t *stream)
{
    sess->tn_stream_used[stream - sess->tn_stream] = false;
}

static uint8_t add_stream(upf_sess_t *sess, const ogs_pfcp_tl_stream_t *stream)
{
    int i;

    /* the interface that transfers the stream has to be one of the CN-TL */
    if (!is_interface_of_cn_tl(stream->interface_mac))
        return OGS_PFCP_TL_CAUSE_INTERFACE_UNAVAILABLE;

    for (i = 0; i < UPF_TSN_MAX_STREAM; i++) {
        if (!sess->tn_stream_used[i]) {
            sess->tn_stream[i] = *stream;
            sess->tn_stream_used[i] = true;
            return OGS_PFCP_TL_CAUSE_ACCEPTED;
        }
    }
    return 69;      /* No resources available */
}

void upf_tsn_handle_container(upf_sess_t *sess, const ogs_pfcp_tlv_tl_container_t *container)
{
    ogs_pfcp_tl_message_t request, response;
    ogs_pfcp_tl_stream_t *old = NULL;
    int i, len;

    ogs_assert(sess);
    ogs_assert(container);

    sess->tl_response_len = 0;
    if (!container->presence || !container->data)
        return;

    /* a UPF without the CN-TL function does not answer */
    if (!upf_tsn_enabled()) {
        ogs_warn("A TL-Container for a UPF that is no CN-TL");
        return;
    }
    if (ogs_pfcp_tl_decode(&request, container->data, container->len) != OGS_OK) {
        ogs_error("The TL-Container is not a message of the protocol of TS 29.585");
        return;
    }

    memset(&response, 0, sizeof(response));
    response.sequence = request.sequence;      /* the response has the sequence number of the request (clause 7.1.2.2) */

    switch (request.type) {
    case OGS_PFCP_TL_GET_REQUEST:
        /* the interface IDs and the capabilities that the SMF/CUC asked for.
         * Basis: 3GPP TS 29.585 V19.0.0, clause 5.2.1.3. */
        response.type = OGS_PFCP_TL_GET_RESPONSE;
        response.cause = OGS_PFCP_TL_CAUSE_ACCEPTED;
        if (request.requested & OGS_PFCP_TL_REQUEST_ITF_ID) {
            response.num_of_interface = config.num_of_interface;
            for (i = 0; i < config.num_of_interface; i++)
                response.interface[i] = config.interface[i];
        }
        if (request.requested & OGS_PFCP_TL_REQUEST_ITF_CAP) {
            response.has_capabilities = true;
            response.vlan_tag_capable = config.vlan_tag_capable;
            response.has_buffer_capability = config.has_buffer_capability;
            response.buffer_capability = config.buffer_capability;
        }
        break;
    case OGS_PFCP_TL_SET_REQUEST:
        /* the stream to delete goes, the one to add is stored; a Delete followed by an Add changes a stream.
         * Basis: 3GPP TS 29.585 V19.0.0, clause 5.2.2.3. */
        response.type = OGS_PFCP_TL_SET_RESPONSE;
        response.cause = OGS_PFCP_TL_CAUSE_ACCEPTED;
        if (request.has_delete) {
            old = find_stream(sess, request.delete_stream_mac, request.delete_unique_id);
            if (old)
                remove_stream(sess, old);
        }
        if (request.has_add) {
            old = find_stream(sess, request.add.stream_mac, request.add.unique_id);
            if (old)
                remove_stream(sess, old);
            response.cause = add_stream(sess, &request.add);
        }
        break;
    default:
        ogs_error("TL-Container message type %d is not one for the CN-TL", request.type);
        return;
    }

    len = ogs_pfcp_tl_encode(&response, sess->tl_response, sizeof(sess->tl_response));
    sess->tl_response_len = len > 0 ? len : 0;
}

/*
 * The data plane of the CN-TL as a Talker: a downlink G-PDU whose tunnel is the one that the Data Frame Specification of a TN stream names (the
 * destination IPv4 address of the tunnel) goes out of the interface of the CN-TL in an Ethernet frame, when the stream has an InterfaceConfiguration:
 * the source MAC address and destination MAC address of it, and its VLAN tag if the interface is VLAN tag capable. The G-PDU is the payload of the
 * UDP datagram of the frame, with the addresses and ports of the GTP-U socket and of the peer, as it would go out of the socket. A stream with a
 * TimeAwareOffset and an Interval is sent at the TimeAwareOffset of the next cycle. What the 3GPP text leaves to IEEE Std 802.1Q is the gate control
 * of the interface and the time base of the cycles: the cycles start at the multiples of the Interval of the clock of the UPF (Assumption), and the
 * frame of a burst that comes after the TimeAwareOffset of a cycle waits for the next cycle.
 * The Linux packet socket needs CAP_NET_RAW; a stream without a destination MAC address, an interface without a name or a UPF that is not on Linux
 * send the G-PDU out of the GTP-U socket as for a packet of no stream.
 * Basis: 3GPP TS 23.501 V19.9.0, clause M.1; 3GPP TS 29.585 V19.0.0, clause 5.2.2.1.
 */
#ifdef __linux__

#define TSN_ETH_P_IP        0x0800
#define TSN_ETH_P_8021Q     0x8100
#define TSN_MAX_PENDING     256

typedef struct tsn_frame_s {
    ogs_lnode_t lnode;
    ogs_time_t  due;                /* the time of ogs_time_now() at which the frame goes out */
    int         ifindex;
    uint8_t     dst_mac[6];
    int         len;
    uint8_t     frame[];
} tsn_frame_t;

static struct {
    int fd;
    bool open;
    ogs_list_t pending;             /* the frames that wait for the TimeAwareOffset, by the time they go out */
    int num_of_pending;
    ogs_timer_t *timer;
} tx;

static void tx_final(void)
{
    tsn_frame_t *f = NULL, *next = NULL;

    if (tx.timer)
        ogs_timer_delete(tx.timer);
    ogs_list_for_each_safe(&tx.pending, next, f) {
        ogs_list_remove(&tx.pending, f);
        ogs_free(f);
    }
    if (tx.open)
        close(tx.fd);
    memset(&tx, 0, sizeof(tx));
}

static uint16_t inet_checksum(uint32_t sum, const uint8_t *data, size_t len)
{
    size_t i;

    for (i = 0; i + 1 < len; i += 2)
        sum += (data[i] << 8) | data[i + 1];
    if (len & 1)
        sum += data[len - 1] << 8;
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return (uint16_t)~sum;
}

static const ogs_pfcp_tl_interface_t *interface_of_cn_tl(const uint8_t *mac)
{
    int i;

    for (i = 0; i < config.num_of_interface; i++)
        if (memcmp(config.interface[i].mac, mac, 6) == 0)
            return &config.interface[i];
    return NULL;
}

/* The TN stream of the PDU session that the Data Frame Specification gives the destination address of the tunnel of, and whose InterfaceConfiguration
 * says how to send it */
static ogs_pfcp_tl_stream_t *stream_of_tunnel(upf_sess_t *sess, uint32_t dst_ipv4)
{
    int i;

    for (i = 0; i < UPF_TSN_MAX_STREAM; i++) {
        ogs_pfcp_tl_stream_t *stream = &sess->tn_stream[i];

        if (sess->tn_stream_used[i] && stream->has_dst_ipv4 && stream->dst_ipv4 == dst_ipv4 &&
                stream->has_config && stream->config.has_dst_mac)
            return stream;
    }
    return NULL;
}

/* The next time, from now, that is the TimeAwareOffset of a cycle of the Interval: 0 when the stream has no TimeAwareOffset or no Interval; the
 * Talker holds the data burst until then. Basis: 3GPP TS 23.501 V19.9.0, clause M.1. */
static ogs_time_t time_to_offset(const ogs_pfcp_tl_stream_t *stream, ogs_time_t now)
{
    uint64_t interval_ns, now_ns, start_ns, due_ns;

    if (!stream->config.has_time_aware_offset || !stream->has_interval || stream->interval_denominator == 0)
        return 0;
    interval_ns = (uint64_t)stream->interval_numerator * 1000000000ULL / stream->interval_denominator;
    if (interval_ns < 1000)
        return 0;
    now_ns = (uint64_t)now * 1000ULL;
    start_ns = now_ns - now_ns % interval_ns;
    due_ns = start_ns + stream->config.time_aware_offset % interval_ns;
    if (due_ns < now_ns)
        due_ns += interval_ns;
    return (ogs_time_t)((due_ns - now_ns + 999) / 1000);
}

static int frame_build(uint8_t *out, const ogs_pfcp_tl_stream_t *stream, bool tag, uint32_t src_ip, uint16_t src_port, uint32_t dst_ip,
        uint16_t dst_port, const uint8_t *gtpu, int gtpu_len)
{
    uint8_t *p = out, *ip, *udp, pseudo[12];
    uint16_t sum;
    int udp_len = 8 + gtpu_len;

    memcpy(p, stream->config.dst_mac, 6);
    memcpy(p + 6, stream->config.has_src_mac ? stream->config.src_mac : stream->interface_mac, 6);
    p += 12;
    if (tag) {
        *p++ = TSN_ETH_P_8021Q >> 8;
        *p++ = TSN_ETH_P_8021Q & 0xff;
        *p++ = (stream->config.vlan.pcp << 5) | ((stream->config.vlan.vid >> 8) & 0x0f);
        *p++ = stream->config.vlan.vid & 0xff;
    }
    *p++ = TSN_ETH_P_IP >> 8;
    *p++ = TSN_ETH_P_IP & 0xff;

    ip = p;
    memset(ip, 0, 20);
    ip[0] = 0x45;
    ip[2] = (20 + udp_len) >> 8;
    ip[3] = (20 + udp_len) & 0xff;
    ip[6] = 0x40;                               /* DF */
    ip[8] = 64;
    ip[9] = 17;
    memcpy(ip + 12, &src_ip, 4);
    memcpy(ip + 16, &dst_ip, 4);
    sum = inet_checksum(0, ip, 20);
    ip[10] = sum >> 8;
    ip[11] = sum & 0xff;

    udp = ip + 20;
    udp[0] = src_port >> 8;
    udp[1] = src_port & 0xff;
    udp[2] = dst_port >> 8;
    udp[3] = dst_port & 0xff;
    udp[4] = udp_len >> 8;
    udp[5] = udp_len & 0xff;
    udp[6] = udp[7] = 0;
    memcpy(udp + 8, gtpu, gtpu_len);
    memcpy(pseudo, &src_ip, 4);
    memcpy(pseudo + 4, &dst_ip, 4);
    pseudo[8] = 0;
    pseudo[9] = 17;
    pseudo[10] = udp_len >> 8;
    pseudo[11] = udp_len & 0xff;
    sum = inet_checksum(inet_checksum(0, pseudo, 12) ^ 0xffff, udp, udp_len);
    if (sum == 0)
        sum = 0xffff;
    udp[6] = sum >> 8;
    udp[7] = sum & 0xff;

    return (int)(udp + udp_len - out);
}

static void frame_send(const tsn_frame_t *f)
{
    struct sockaddr_ll to;

    if (!tx.open) {
        tx.fd = socket(AF_PACKET, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (tx.fd < 0) {
            ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno, "socket(AF_PACKET) for the CN-TL failed (it needs CAP_NET_RAW)");
            return;
        }
        tx.open = true;
    }
    memset(&to, 0, sizeof(to));
    to.sll_family = AF_PACKET;
    to.sll_ifindex = f->ifindex;
    to.sll_halen = 6;
    memcpy(to.sll_addr, f->dst_mac, 6);
    to.sll_protocol = htons(TSN_ETH_P_IP);
    if (sendto(tx.fd, f->frame, f->len, 0, (struct sockaddr *)&to, sizeof(to)) != f->len)
        ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno, "sendto() of a frame of a TN stream failed");
}

static void pending_arm(ogs_time_t now)
{
    tsn_frame_t *first = ogs_list_first(&tx.pending);
    ogs_time_t wait;

    if (!first)
        return;
    wait = first->due > now ? first->due - now : 1;
    ogs_timer_start(tx.timer, wait);
}

static void pending_flush(void *data)
{
    ogs_time_t now = ogs_time_now();
    tsn_frame_t *f;

    while ((f = ogs_list_first(&tx.pending)) && f->due <= now) {
        ogs_list_remove(&tx.pending, f);
        tx.num_of_pending--;
        frame_send(f);
        ogs_free(f);
    }
    pending_arm(now);
}

static void pending_add(tsn_frame_t *f)
{
    tsn_frame_t *at = NULL, *prev = NULL;

    /* by the time the frame goes out, the frames of one time in the order they came */
    ogs_list_for_each(&tx.pending, at) {
        if (at->due > f->due)
            break;
        prev = at;
    }
    if (prev)
        ogs_list_insert_next(&tx.pending, prev, f);
    else
        ogs_list_prepend(&tx.pending, f);
    tx.num_of_pending++;
    if (!tx.timer) {
        tx.timer = ogs_timer_add(ogs_app()->timer_mgr, pending_flush, NULL);
        ogs_assert(tx.timer);
    }
    pending_arm(ogs_time_now());
}

static bool tsn_send_gtpu(ogs_pfcp_pdr_t *pdr, ogs_pkbuf_t *sendbuf, uint32_t teid)
{
    ogs_gtp_node_t *gnode = NULL;
    upf_sess_t *sess = NULL;
    ogs_pfcp_tl_stream_t *stream = NULL;
    const ogs_pfcp_tl_interface_t *itf = NULL;
    const char *name = NULL;
    struct sockaddr_in local;
    socklen_t local_len = sizeof(local);
    ogs_gtp2_header_t *gtp_h = NULL;
    tsn_frame_t *f = NULL;
    ogs_time_t wait;

    if (!pdr->far || !pdr->sess || !(gnode = pdr->far->gnode) || !gnode->sock || gnode->addr.ogs_sa_family != AF_INET)
        return false;
    sess = upf_sess_of_pfcp(pdr->sess);
    if (!sess)
        return false;
    stream = stream_of_tunnel(sess, gnode->addr.sin.sin_addr.s_addr);
    if (!stream)
        return false;

    itf = interface_of_cn_tl(stream->interface_mac);
    name = itf && itf->name[0] ? itf->name : stream->interface_name;
    if (!name[0]) {
        ogs_warn("The interface of a TN stream has no name: the G-PDU goes out of the GTP-U socket");
        return false;
    }
    if (getsockname(gnode->sock->fd, (struct sockaddr *)&local, &local_len) < 0 || local.sin_family != AF_INET ||
            local.sin_addr.s_addr == 0) {
        ogs_warn("The GTP-U socket has no address for the frame of a TN stream: the G-PDU goes out of the GTP-U socket");
        return false;
    }
    if (sendbuf->len > 65535 - 28)
        return false;

    f = ogs_malloc(sizeof(*f) + 18 + 28 + sendbuf->len);
    if (!f) {
        ogs_error("ogs_malloc() failed");
        return false;
    }
    memset(f, 0, sizeof(*f));
    f->ifindex = if_nametoindex(name);
    if (!f->ifindex) {
        ogs_warn("The interface [%s] of a TN stream does not exist: the G-PDU goes out of the GTP-U socket", name);
        ogs_free(f);
        return false;
    }
    memcpy(f->dst_mac, stream->config.dst_mac, 6);

    gtp_h = (ogs_gtp2_header_t *)sendbuf->data;
    gtp_h->teid = htobe32(teid);
    f->len = frame_build(f->frame, stream, stream->config.vlan.present && config.vlan_tag_capable, local.sin_addr.s_addr, ntohs(local.sin_port),
            gnode->addr.sin.sin_addr.s_addr, ntohs(gnode->addr.sin.sin_port), sendbuf->data, sendbuf->len);

    f->due = ogs_time_now();
    wait = time_to_offset(stream, f->due);
    if (wait == 0) {
        frame_send(f);
        ogs_free(f);
        return true;
    }
    if (tx.num_of_pending >= TSN_MAX_PENDING) {
        ogs_warn("The Talker holds %d frames: the frame of a TN stream is dropped", tx.num_of_pending);
        ogs_free(f);
        return true;
    }
    f->due += wait;
    pending_add(f);
    return true;
}

#else /* !__linux__ */

static void tx_final(void)
{
}

static bool tsn_send_gtpu(ogs_pfcp_pdr_t *pdr, ogs_pkbuf_t *sendbuf, uint32_t teid)
{
    return false;
}

#endif
