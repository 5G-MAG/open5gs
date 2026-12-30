/*
 * DHCPv4 client function of the SMF (TS 29.561 clause 10.2.2): the SMF acts as a DHCPv4 client towards an external DHCPv4 server to
 * obtain the IPv4 address of a PDU session (and the IPv4 configuration parameters), keeps the lease, renews it and releases it.
 */

#ifndef SMF_DHCP4_CLIENT_H
#define SMF_DHCP4_CLIENT_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SMF_DHCP4_SERVER_PORT 67
#define SMF_DHCP4_CLIENT_PORT 68
#define SMF_DHCP4_MAX_SERVERS 8
#define SMF_DHCP4_MAX_PACKET 1500
/* op, htype, hlen, hops, xid, secs, flags, ciaddr, yiaddr, siaddr, giaddr, chaddr, sname, file and the magic cookie */
#define SMF_DHCP4_FIXED_LEN 240
/* a BOOTP message is at least 300 octets (RFC 1542, clause 2.1) */
#define SMF_DHCP4_MIN_LEN 300

#define SMF_DHCP4_OP_BOOTREQUEST 1
#define SMF_DHCP4_OP_BOOTREPLY 2
#define SMF_DHCP4_FLAG_BROADCAST 0x8000

#define SMF_DHCP4_DISCOVER 1
#define SMF_DHCP4_OFFER 2
#define SMF_DHCP4_REQUEST 3
#define SMF_DHCP4_DECLINE 4
#define SMF_DHCP4_ACK 5
#define SMF_DHCP4_NAK 6
#define SMF_DHCP4_RELEASE 7

#define SMF_DHCP4_OPT_PAD 0
#define SMF_DHCP4_OPT_SUBNET_MASK 1
#define SMF_DHCP4_OPT_ROUTER 3
#define SMF_DHCP4_OPT_DNS 6
#define SMF_DHCP4_OPT_DOMAIN_NAME 15
#define SMF_DHCP4_OPT_INTERFACE_MTU 26
#define SMF_DHCP4_OPT_REQUESTED_IP 50
#define SMF_DHCP4_OPT_LEASE_TIME 51
#define SMF_DHCP4_OPT_OVERLOAD 52
#define SMF_DHCP4_OPT_MESSAGE_TYPE 53
#define SMF_DHCP4_OPT_SERVER_ID 54
#define SMF_DHCP4_OPT_PARAMETER_REQUEST_LIST 55
#define SMF_DHCP4_OPT_T1 58
#define SMF_DHCP4_OPT_T2 59
#define SMF_DHCP4_OPT_CLIENT_ID 61
#define SMF_DHCP4_OPT_RAPID_COMMIT 80
#define SMF_DHCP4_OPT_END 255

/* What the SMF reads from a DHCPv4 message. The addresses are in network byte order. */
typedef struct smf_dhcp4_msg_s {
    uint8_t op;
    uint32_t xid;
    uint16_t flags;
    uint32_t ciaddr, yiaddr, siaddr, giaddr;
    uint8_t chaddr[16];

    uint8_t type; /* DHCP message type (option 53), 0 if absent */
    bool has_server_id, has_lease_time, has_t1, has_t2, rapid_commit;
    uint32_t server_id;
    uint32_t lease_time, t1, t2; /* seconds */
    uint32_t subnet_mask, router;
    uint32_t dns[2];
    int num_dns;
    uint16_t mtu;
    char domain[64];
} smf_dhcp4_msg_t;

/* A message to build: type, xid, the client hardware address and the fields of RFC 2131 table 5 that the type needs. */
typedef struct smf_dhcp4_build_s {
    uint8_t type;
    uint32_t xid;
    uint16_t flags;
    uint32_t ciaddr;
    uint8_t chaddr[6];
    uint32_t requested_ip; /* option 50 when not 0 */
    uint32_t server_id; /* option 54 when not 0 */
    bool parameter_request_list; /* option 55 */
    bool rapid_commit; /* option 80 (RFC 4039) */
} smf_dhcp4_build_t;

/* The message in out (at least SMF_DHCP4_MIN_LEN octets, padded to that); returns its length or -1. */
int smf_dhcp4_build(uint8_t *out, size_t outsize, const smf_dhcp4_build_t *b);

/* Read a BOOTREPLY or BOOTREQUEST of RFC 2131; returns OGS_OK, or OGS_ERROR if it is not a DHCP message. */
int smf_dhcp4_parse(const uint8_t *msg, size_t len, smf_dhcp4_msg_t *out);

/* The parameters that the DHCPv4 server gave for a PDU session (addresses in network byte order). */
typedef struct smf_dhcp4_params_s {
    uint32_t addr;
    uint32_t subnet_mask;
    uint32_t router;
    uint32_t dns[2];
    int num_dns;
    uint16_t mtu;
    char domain[64];
    uint32_t lease_time; /* seconds; 0xffffffff is infinite */
    uint32_t t1, t2;
} smf_dhcp4_params_t;

/* The DHCPv4 servers of a DNN (smf.dhcp4 of the configuration); without a server the DISCOVER is a limited broadcast. */
int smf_dhcp4_config_dnn(const char *dnn, const char **servers, int num_servers, uint16_t port, bool rapid_commit,
        uint32_t retransmit_ms, uint8_t retries);
void smf_dhcp4_config_local(const char *local, uint16_t local_port);
bool smf_dhcp4_dnn_configured(const char *dnn);

/* What is configured for a DNN and for the socket (addresses in network byte order); OGS_ERROR if the DNN has no entry. */
typedef struct smf_dhcp4_config_info_s {
    int num_servers;
    uint32_t servers[SMF_DHCP4_MAX_SERVERS];
    uint16_t port;
    bool rapid_commit;
    uint32_t retransmit_ms;
    uint8_t retries;
    char local[OGS_ADDRSTRLEN];
    uint16_t local_port;
} smf_dhcp4_config_info_t;
int smf_dhcp4_get_config(const char *dnn, smf_dhcp4_config_info_t *info);
bool smf_dhcp4_rapid_commit(const char *dnn);
void smf_dhcp4_reset(void);

/* The `dhcp4` mapping of the `smf` section (iter is the iterator at the key dhcp4); OGS_OK or OGS_ERROR. */
int smf_dhcp4_parse_config(ogs_yaml_iter_t *iter);

/* The socket of the client: opened with the GTP-U sockets of the SMF, closed with them. */
int smf_dhcp4_open(void);
void smf_dhcp4_close(void);

/* One second of a lease and of the retransmission of a message in ogs_time_t units (a test makes it shorter). */
void smf_dhcp4_set_second(ogs_time_t second);

/* How the client reaches the servers and the PDU session; the defaults are the real ones, a test replaces them. */
typedef struct smf_dhcp4_ops_s {
    int (*send)(const ogs_sockaddr_t *to, const uint8_t *msg, size_t len);
    void (*release_session)(smf_sess_t *sess);
    smf_sess_t *(*find_sess)(ogs_pool_id_t id);
} smf_dhcp4_ops_t;

/* An operation that is NULL (and all of them, for NULL) is the real one. */
void smf_dhcp4_set_ops(const smf_dhcp4_ops_t *ops);

/* The end of the acquisition: result OGS_OK (the lease is held, smf_dhcp4_get_params() has it) or OGS_ERROR. */
typedef void (*smf_dhcp4_done_f)(smf_sess_t *sess, int result, void *arg);

/* True if the PDU session takes its IPv4 address from an external DHCPv4 server: its DNN has smf.dhcp4, its type has an IPv4
 * address and the subscription gave no static address. */
bool smf_dhcp4_sess_wants_address(smf_sess_t *sess);

/* Start the DISCOVER for the session; done is called once, from the event loop. OGS_OK, or OGS_ERROR if nothing was started. */
int smf_dhcp4_acquire(smf_sess_t *sess, smf_dhcp4_done_f done, void *arg);

/* The parameters of the lease of the session, or NULL. */
const smf_dhcp4_params_t *smf_dhcp4_get_params(smf_sess_t *sess);

/* The PDU session ends: the lease is given back (DHCPRELEASE) and everything of it is freed; also for an acquisition in progress. */
void smf_dhcp4_sess_end(smf_sess_t *sess);

/* A datagram of a DHCPv4 server (from is its address). */
int smf_dhcp4_from_server(const uint8_t *msg, size_t len, const ogs_sockaddr_t *from);

#ifdef __cplusplus
}
#endif

#endif /* SMF_DHCP4_CLIENT_H */
