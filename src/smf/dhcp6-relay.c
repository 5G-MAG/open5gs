/*
 * DHCPv6 relay agent of the SMF, TS 29.561 V19.7.0 clause 10.2.4.
 *
 * TS 29.561 V19.7.0 clause 10.2.4: “For 3GPP networks, when an external DHCPv6 server in a DN is used to obtain the requested parameters, the SMF acts as a DHCPv6 client towards the external DHCPv6 server while acting a DHCPv6 server towards the UE.”
 * TS 29.561 V19.7.0 clause 10.2.4: “The DHCP relay agent in the SMF shall forward the message.”
 * TS 29.561 V19.7.0 clause 10.2.4: “DHCP servers receiving the forwarded INFORMATION-REQUEST message, reply by sending a RELAY-REPLY message, with the "Relay Message" option including a REPLY message with the requested configuration parameters.”
 *
 * The relay is that of RFC 8415 (relay agent messages): the INFORMATION-REQUEST of the UE is the payload of the Relay Message option of a
 * RELAY-FORWARD message (hop count 0, the link address of the UE prefix, the peer address of the UE, the Interface-Id of the PDU
 * session) and the REPLY in the Relay Message option of the RELAY-REPLY goes to the UE of the PDU session of the Interface-Id.
 */

#include "dhcp6-relay.h"
#include "gtp-path.h"

#if HAVE_NETINET_IP6_H
#include <netinet/ip6.h>
#endif

#define IP6_HEADER_LEN 40
#define UDP_HEADER_LEN 8
#define RELAY_HEADER_LEN 34 /* message type, hop count, link-address and peer-address */

static char server_name[OGS_ADDRSTRLEN];
static char local_name[OGS_ADDRSTRLEN];
static uint16_t server_port_cfg;
static uint16_t local_port_cfg;
static bool configured;

static ogs_sockaddr_t *server_addr;
static ogs_sock_t *relay_sock;
static ogs_poll_t *relay_poll;

static int default_send_to_server(const uint8_t *msg, size_t len);
static int default_send_to_ue(smf_sess_t *sess, const uint8_t *ip6, size_t len);

static smf_dhcp6_relay_ops_t relay_ops = {
    default_send_to_server,
    default_send_to_ue,
    smf_sess_find_by_id,
};

void smf_dhcp6_relay_set_server(const char *server, uint16_t server_port, const char *local, uint16_t local_port)
{
    smf_dhcp6_relay_reset();
    if (!server || !server[0])
        return;
    snprintf(server_name, sizeof(server_name), "%s", server);
    snprintf(local_name, sizeof(local_name), "%s", local ? local : "");
    server_port_cfg = server_port ? server_port : SMF_DHCP6_SERVER_PORT;
    local_port_cfg = local_port ? local_port : SMF_DHCP6_SERVER_PORT;
    configured = true;
}

bool smf_dhcp6_relay_enabled(void)
{
    return configured;
}

void smf_dhcp6_relay_reset(void)
{
    memset(server_name, 0, sizeof(server_name));
    memset(local_name, 0, sizeof(local_name));
    server_port_cfg = 0;
    local_port_cfg = 0;
    configured = false;
}

void smf_dhcp6_relay_set_ops(const smf_dhcp6_relay_ops_t *ops)
{
    /* an operation that is NULL (or all of them) is the real one */
    relay_ops.send_to_server = (ops && ops->send_to_server) ? ops->send_to_server : default_send_to_server;
    relay_ops.send_to_ue = (ops && ops->send_to_ue) ? ops->send_to_ue : default_send_to_ue;
    relay_ops.find_sess = (ops && ops->find_sess) ? ops->find_sess : smf_sess_find_by_id;
}

void smf_dhcp6_relay_get_server(const char **server, uint16_t *server_port, const char **local, uint16_t *local_port)
{
    *server = server_name;
    *server_port = server_port_cfg;
    *local = local_name;
    *local_port = local_port_cfg;
}

void smf_dhcp6_relay_add_up2cp_flow(ogs_pfcp_pdr_t *up2cp_pdr)
{
    ogs_assert(up2cp_pdr);
    if (!configured || up2cp_pdr->num_of_flow >= OGS_MAX_NUM_OF_FLOW_IN_PDR)
        return;

    /* The INFORMATION-REQUEST of the UE has to reach the SMF, so the UPF sends it there (as it does a Router Solicitation).
     * Basis: 3GPP TS 29.561 V19.7.0, clause 10.2.4. */
    up2cp_pdr->flow[up2cp_pdr->num_of_flow].fd = 1;
    up2cp_pdr->flow[up2cp_pdr->num_of_flow].description = (char *)"permit out 17 from ff02::1:2/128 547 to assigned";
    up2cp_pdr->num_of_flow++;
}

uint16_t smf_dhcp6_udp_checksum(const uint8_t *src, const uint8_t *dst, const uint8_t *udp, size_t len)
{
    uint32_t sum = 0;
    size_t i;

    for (i = 0; i < OGS_IPV6_LEN; i += 2)
        sum += (src[i] << 8) | src[i + 1];
    for (i = 0; i < OGS_IPV6_LEN; i += 2)
        sum += (dst[i] << 8) | dst[i + 1];
    sum += (uint32_t)((len >> 16) & 0xffff);
    sum += (uint32_t)(len & 0xffff);
    sum += IPPROTO_UDP;
    for (i = 0; i + 1 < len; i += 2)
        sum += (udp[i] << 8) | udp[i + 1];
    if (len & 1)
        sum += udp[len - 1] << 8;
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return (uint16_t)~sum;
}

static const uint8_t all_dhcp_relay_agents_and_servers[OGS_IPV6_LEN] = {
    0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01, 0, 0x02
};

bool smf_dhcp6_is_information_request(const uint8_t *ip6, size_t len)
{
    size_t plen;
    uint16_t cksum;

    if (!ip6 || len < IP6_HEADER_LEN + UDP_HEADER_LEN + 4)
        return false;
    if ((ip6[0] >> 4) != 6 || ip6[6] != IPPROTO_UDP)
        return false;
    /* The relay takes the messages that the UE sends to All_DHCP_Relay_Agents_and_Servers, ff02::1:2.
     * Basis: 3GPP TS 29.561 V19.7.0, clause 10.2.4. */
    if (memcmp(ip6 + 24, all_dhcp_relay_agents_and_servers, OGS_IPV6_LEN) != 0)
        return false;
    plen = (ip6[4] << 8) | ip6[5];
    if (plen < UDP_HEADER_LEN + 4 || IP6_HEADER_LEN + plen > len)
        return false;
    if ((((ip6[IP6_HEADER_LEN + 2] << 8) | ip6[IP6_HEADER_LEN + 3]) != SMF_DHCP6_SERVER_PORT) ||
        (((ip6[IP6_HEADER_LEN + 4] << 8) | ip6[IP6_HEADER_LEN + 5]) != plen))
        return false;
    /* A UDP datagram of IPv6 always has its checksum (RFC 8200 clause 8.1). */
    cksum = (ip6[IP6_HEADER_LEN + 6] << 8) | ip6[IP6_HEADER_LEN + 7];
    if (cksum == 0 || smf_dhcp6_udp_checksum(ip6 + 8, ip6 + 24, ip6 + IP6_HEADER_LEN, plen) != 0)
        return false;
    return ip6[IP6_HEADER_LEN + UDP_HEADER_LEN] == SMF_DHCP6_MSG_INFORMATION_REQUEST;
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = v >> 8;
    p[1] = v & 0xff;
}

int smf_dhcp6_build_relay_forward(uint8_t *out, size_t outsize, const uint8_t *ip6, size_t len, const uint8_t *ue_prefix,
        uint32_t interface_id)
{
    size_t plen, dlen, n;
    const uint8_t *dhcp;

    if (!smf_dhcp6_is_information_request(ip6, len))
        return -1;
    plen = (ip6[4] << 8) | ip6[5];
    dlen = plen - UDP_HEADER_LEN;
    dhcp = ip6 + IP6_HEADER_LEN + UDP_HEADER_LEN;
    if (RELAY_HEADER_LEN + 8 + 4 + dlen > outsize)
        return -1;

    memset(out, 0, RELAY_HEADER_LEN);
    out[0] = SMF_DHCP6_MSG_RELAY_FORW;
    out[1] = 0; /* hop count: the message comes from a client */
    /* link-address: the prefix of the UE, the Subnet-Router anycast address of the link of the UE (the SMF is its router) */
    memcpy(out + 2, ue_prefix, OGS_IPV6_DEFAULT_PREFIX_LEN >> 3);
    /* peer-address: the address from which the message was received */
    memcpy(out + 18, ip6 + 8, OGS_IPV6_LEN);
    n = RELAY_HEADER_LEN;
    put16(out + n, SMF_DHCP6_OPT_INTERFACE_ID);
    put16(out + n + 2, 4);
    out[n + 4] = interface_id >> 24;
    out[n + 5] = (interface_id >> 16) & 0xff;
    out[n + 6] = (interface_id >> 8) & 0xff;
    out[n + 7] = interface_id & 0xff;
    n += 8;
    put16(out + n, SMF_DHCP6_OPT_RELAY_MSG);
    put16(out + n + 2, dlen);
    memcpy(out + n + 4, dhcp, dlen);
    n += 4 + dlen;
    return (int)n;
}

int smf_dhcp6_parse_relay_reply(const uint8_t *msg, size_t len, uint8_t *peer_address, uint32_t *interface_id,
        const uint8_t **client_msg, size_t *client_msg_len)
{
    size_t off;
    bool has_iid = false, has_msg = false;

    if (!msg || len < RELAY_HEADER_LEN || msg[0] != SMF_DHCP6_MSG_RELAY_REPL)
        return -1;
    memcpy(peer_address, msg + 18, OGS_IPV6_LEN);
    for (off = RELAY_HEADER_LEN; off + 4 <= len;) {
        uint16_t code = (msg[off] << 8) | msg[off + 1];
        size_t olen = (msg[off + 2] << 8) | msg[off + 3];

        if (off + 4 + olen > len)
            return -1;
        if (code == SMF_DHCP6_OPT_INTERFACE_ID && olen == 4 && !has_iid) {
            *interface_id = ((uint32_t)msg[off + 4] << 24) | (msg[off + 5] << 16) | (msg[off + 6] << 8) | msg[off + 7];
            has_iid = true;
        } else if (code == SMF_DHCP6_OPT_RELAY_MSG && olen > 0 && !has_msg) {
            *client_msg = msg + off + 4;
            *client_msg_len = olen;
            has_msg = true;
        }
        off += 4 + olen;
    }
    return (has_iid && has_msg) ? 0 : -1;
}

int smf_dhcp6_build_packet_to_ue(uint8_t *out, size_t outsize, const uint8_t *src, const uint8_t *dst, const uint8_t *dhcp, size_t dlen)
{
    size_t plen = UDP_HEADER_LEN + dlen;
    uint16_t cksum;

    if (IP6_HEADER_LEN + plen > outsize || plen > 0xffff)
        return -1;
    memset(out, 0, IP6_HEADER_LEN + UDP_HEADER_LEN);
    out[0] = 0x60;
    put16(out + 4, plen);
    out[6] = IPPROTO_UDP;
    out[7] = 255; /* hop limit of a message to the link-local address of a UE */
    memcpy(out + 8, src, OGS_IPV6_LEN);
    memcpy(out + 24, dst, OGS_IPV6_LEN);
    put16(out + IP6_HEADER_LEN, SMF_DHCP6_SERVER_PORT);
    put16(out + IP6_HEADER_LEN + 2, SMF_DHCP6_CLIENT_PORT);
    put16(out + IP6_HEADER_LEN + 4, plen);
    memcpy(out + IP6_HEADER_LEN + UDP_HEADER_LEN, dhcp, dlen);
    cksum = smf_dhcp6_udp_checksum(src, dst, out + IP6_HEADER_LEN, plen);
    put16(out + IP6_HEADER_LEN + 6, cksum ? cksum : 0xffff);
    return (int)(IP6_HEADER_LEN + plen);
}

int smf_dhcp6_relay_from_ue(smf_sess_t *sess, const uint8_t *ip6, size_t len)
{
    uint8_t msg[SMF_DHCP6_MAX_PACKET];
    int n;

    ogs_assert(sess);
    if (!configured || !sess->ipv6) {
        ogs_debug("[DROP] DHCPv6 INFORMATION-REQUEST without a DHCPv6 server or without an IPv6 address");
        return OGS_ERROR;
    }
    n = smf_dhcp6_build_relay_forward(msg, sizeof(msg), ip6, len, (const uint8_t *)sess->ipv6->addr, (uint32_t)sess->id);
    if (n < 0) {
        ogs_error("[DROP] Cannot relay the DHCPv6 INFORMATION-REQUEST");
        return OGS_ERROR;
    }
    /* The SMF relays the INFORMATION-REQUEST to the DHCPv6 server as a RELAY-FORWARD message.
     * Basis: 3GPP TS 29.561 V19.7.0, clause 10.2.4. */
    return relay_ops.send_to_server(msg, n);
}

/* The source address towards the UE is the link-local address that the SMF gives in its Router Advertisement. */
static void source_address(uint8_t *out)
{
    const ogs_sockaddr_t *ll = ogs_gtp_self()->link_local_addr;

    memset(out, 0, OGS_IPV6_LEN);
    if (ll && ll->ogs_sa_family == AF_INET6) {
        memcpy(out, &ll->sin6.sin6_addr, OGS_IPV6_LEN);
    } else {
        out[0] = 0xfe;
        out[1] = 0x80;
        out[15] = 0x01;
    }
}

int smf_dhcp6_relay_from_server(const uint8_t *msg, size_t len)
{
    uint8_t peer[OGS_IPV6_LEN], src[OGS_IPV6_LEN];
    uint8_t pkt[SMF_DHCP6_MAX_PACKET + IP6_HEADER_LEN + UDP_HEADER_LEN];
    uint32_t iid = 0;
    const uint8_t *client_msg = NULL;
    size_t client_msg_len = 0;
    smf_sess_t *sess;
    int n;

    if (smf_dhcp6_parse_relay_reply(msg, len, peer, &iid, &client_msg, &client_msg_len) < 0) {
        ogs_error("[DROP] Invalid DHCPv6 RELAY-REPLY");
        return OGS_ERROR;
    }
    /* A server message that is itself a relay message is not for a client. */
    if (client_msg[0] == SMF_DHCP6_MSG_RELAY_FORW || client_msg[0] == SMF_DHCP6_MSG_RELAY_REPL) {
        ogs_error("[DROP] DHCPv6 RELAY-REPLY with a relay message for the client");
        return OGS_ERROR;
    }
    sess = relay_ops.find_sess((ogs_pool_id_t)iid);
    if (!sess || !sess->ipv6) {
        ogs_error("[DROP] DHCPv6 RELAY-REPLY for an unknown PDU session");
        return OGS_ERROR;
    }
    source_address(src);
    n = smf_dhcp6_build_packet_to_ue(pkt, sizeof(pkt), src, peer, client_msg, client_msg_len);
    if (n < 0) {
        ogs_error("[DROP] DHCPv6 REPLY does not fit");
        return OGS_ERROR;
    }
    /* The REPLY of the RELAY-REPLY goes to the UE of the PDU session, through the UPF.
     * Basis: 3GPP TS 29.561 V19.7.0, clause 10.2.4. */
    return relay_ops.send_to_ue(sess, pkt, n);
}

static int default_send_to_server(const uint8_t *msg, size_t len)
{
    ssize_t sent;

    if (!relay_sock || !server_addr) {
        ogs_error("[DROP] No socket to the DHCPv6 server");
        return OGS_ERROR;
    }
    sent = ogs_sendto(relay_sock->fd, msg, len, 0, server_addr);
    if (sent < 0 || (size_t)sent != len) {
        ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno, "ogs_sendto() to the DHCPv6 server failed");
        return OGS_ERROR;
    }
    return OGS_OK;
}

static int default_send_to_ue(smf_sess_t *sess, const uint8_t *ip6, size_t len)
{
    return smf_gtp_send_ip6_packet_to_ue(sess, ip6, len);
}

static void relay_recv_cb(short when, ogs_socket_t fd, void *data)
{
    uint8_t buf[SMF_DHCP6_MAX_PACKET + 100];
    ogs_sockaddr_t from;
    ssize_t size;

    memset(&from, 0, sizeof(from));
    size = ogs_recvfrom(fd, buf, sizeof(buf), 0, &from);
    if (size <= 0) {
        ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno, "ogs_recvfrom() from the DHCPv6 server failed");
        return;
    }
    /* Only the configured server may answer. */
    if (!server_addr || !ogs_sockaddr_is_equal_addr(&from, server_addr)) {
        ogs_error("[DROP] DHCPv6 message from an address that is not the DHCPv6 server");
        return;
    }
    smf_dhcp6_relay_from_server(buf, size);
}

int smf_dhcp6_relay_open(void)
{
    ogs_sockaddr_t *local = NULL;

    if (!configured)
        return OGS_OK;
    if (ogs_getaddrinfo(&server_addr, AF_UNSPEC, server_name, server_port_cfg, 0) != OGS_OK || !server_addr) {
        ogs_error("Cannot resolve the DHCPv6 server [%s]", server_name);
        return OGS_ERROR;
    }
    if (ogs_getaddrinfo(&local, server_addr->ogs_sa_family, local_name[0] ? local_name : NULL, local_port_cfg, AI_PASSIVE) != OGS_OK ||
        !local) {
        ogs_error("Cannot resolve the local address [%s] of the DHCPv6 relay", local_name);
        return OGS_ERROR;
    }
    relay_sock = ogs_udp_server(local, NULL);
    ogs_freeaddrinfo(local);
    if (!relay_sock) {
        ogs_error("Cannot open the socket of the DHCPv6 relay on port [%d]", local_port_cfg);
        return OGS_ERROR;
    }
    relay_poll = ogs_pollset_add(ogs_app()->pollset, OGS_POLLIN, relay_sock->fd, relay_recv_cb, relay_sock);
    ogs_assert(relay_poll);
    return OGS_OK;
}

void smf_dhcp6_relay_close(void)
{
    if (relay_poll) {
        ogs_pollset_remove(relay_poll);
        relay_poll = NULL;
    }
    if (relay_sock) {
        ogs_sock_destroy(relay_sock);
        relay_sock = NULL;
    }
    if (server_addr) {
        ogs_freeaddrinfo(server_addr);
        server_addr = NULL;
    }
}
