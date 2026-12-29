/*
 * DHCPv6 relay agent of the SMF (TS 29.561 clause 10.2.4): the SMF forwards the INFORMATION-REQUEST of a UE, which reaches it through the
 * UPF, to the external DHCPv6 server of the DN as a RELAY-FORWARD message of RFC 8415 and hands the REPLY that the server returns in a
 * RELAY-REPLY message to the UE.
 */

#ifndef SMF_DHCP6_RELAY_H
#define SMF_DHCP6_RELAY_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SMF_DHCP6_SERVER_PORT 547
#define SMF_DHCP6_CLIENT_PORT 546

#define SMF_DHCP6_MSG_REPLY 7
#define SMF_DHCP6_MSG_INFORMATION_REQUEST 11
#define SMF_DHCP6_MSG_RELAY_FORW 12
#define SMF_DHCP6_MSG_RELAY_REPL 13
#define SMF_DHCP6_OPT_RELAY_MSG 9
#define SMF_DHCP6_OPT_INTERFACE_ID 18

#define SMF_DHCP6_MAX_PACKET 1500

/* The external DHCPv6 server (smf.dhcp6 of the configuration); without it the SMF does not relay. */
void smf_dhcp6_relay_set_server(const char *server, uint16_t server_port, const char *local, uint16_t local_port);
bool smf_dhcp6_relay_enabled(void);
void smf_dhcp6_relay_get_server(const char **server, uint16_t *server_port, const char **local, uint16_t *local_port);
void smf_dhcp6_relay_reset(void);

/* The socket towards the DHCPv6 server: opened with the GTP-U sockets of the SMF, closed with them. */
int smf_dhcp6_relay_open(void);
void smf_dhcp6_relay_close(void);

/* The UE-to-CP flow description that makes the UPF send the INFORMATION-REQUEST of the UE to the SMF. */
void smf_dhcp6_relay_add_up2cp_flow(ogs_pfcp_pdr_t *up2cp_pdr);

/* True if the IPv6 packet of a UE is a DHCPv6 INFORMATION-REQUEST to All_DHCP_Relay_Agents_and_Servers (UDP, port 547). */
bool smf_dhcp6_is_information_request(const uint8_t *ip6, size_t len);

/* The RELAY-FORWARD message for the INFORMATION-REQUEST in the IPv6 packet ip6 of a session whose UE prefix is ue_prefix (8 bytes);
 * returns its length, or -1 if the packet is no INFORMATION-REQUEST or does not fit. */
int smf_dhcp6_build_relay_forward(uint8_t *out, size_t outsize, const uint8_t *ip6, size_t len, const uint8_t *ue_prefix,
        uint32_t interface_id);

/* The parts of a RELAY-REPLY message: the peer address, the Interface-Id of the RELAY-FORWARD and the message for the UE. */
int smf_dhcp6_parse_relay_reply(const uint8_t *msg, size_t len, uint8_t *peer_address, uint32_t *interface_id,
        const uint8_t **client_msg, size_t *client_msg_len);

/* An IPv6 packet from src to dst with the DHCPv6 message in a UDP datagram from port 547 to port 546; returns its length, or -1. */
int smf_dhcp6_build_packet_to_ue(uint8_t *out, size_t outsize, const uint8_t *src, const uint8_t *dst, const uint8_t *dhcp, size_t dlen);

/* UDP checksum of the datagram udp (len bytes) of the IPv6 packet from src to dst. */
uint16_t smf_dhcp6_udp_checksum(const uint8_t *src, const uint8_t *dst, const uint8_t *udp, size_t len);

/* How the relay reaches the server, the UE and the sessions; the defaults are the real ones, a test replaces them. */
typedef struct smf_dhcp6_relay_ops_s {
    int (*send_to_server)(const uint8_t *msg, size_t len);
    int (*send_to_ue)(smf_sess_t *sess, const uint8_t *ip6, size_t len);
    smf_sess_t *(*find_sess)(ogs_pool_id_t id);
} smf_dhcp6_relay_ops_t;

/* An operation that is NULL (and all of them, for NULL) is the real one. */
void smf_dhcp6_relay_set_ops(const smf_dhcp6_relay_ops_t *ops);

/* The INFORMATION-REQUEST that the UPF sent to the SMF for the session: forwarded to the server; OGS_OK, or OGS_ERROR if dropped. */
int smf_dhcp6_relay_from_ue(smf_sess_t *sess, const uint8_t *ip6, size_t len);

/* A message of the DHCPv6 server: a RELAY-REPLY goes to the UE of the session of its Interface-Id; OGS_OK, or OGS_ERROR if dropped. */
int smf_dhcp6_relay_from_server(const uint8_t *msg, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* SMF_DHCP6_RELAY_H */
