/*
 * Unit test of case 20a4c040d79b: the DHCPv6 relay agent of the SMF (src/smf/dhcp6-relay.c). The SMF forwards the INFORMATION-REQUEST that a
 * UE sends to All_DHCP_Relay_Agents_and_Servers to the external DHCPv6 server and gives the UE the REPLY of the server.
 *
 * TS 29.561 V19.7.0 clause 10.2.4: “The following system procedure describes the signalling flows for the IPv6 parameter configuration via stateless DHCPv6 procedures for 5G system.”
 * TS 29.561 V19.7.0 clause 10.2.4: “All messages in the following steps between the UE and the SMF are sent via the UPF.”
 * TS 29.561 V19.7.0 clause 10.2.4: “The DHCP relay agent in the SMF shall forward the message.”
 * TS 29.561 V19.7.0 clause 10.2.4: “DHCP servers receiving the forwarded INFORMATION-REQUEST message, reply by sending a RELAY-REPLY message, with the "Relay Message" option including a REPLY message with the requested configuration parameters.”
 *
 * Runs on its own with `meson test smf-dhcp6-relay`.
 */

#include <unistd.h>
#include <poll.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "metrics.h"
#include "dhcp6-relay.h"
#include "gtp-path.h"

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
    "  level: fatal\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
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
    "      dnn: internet\n"
    "    - subnet: 2001:db8:cafe::/48\n"
    "      gateway: 2001:db8:cafe::1\n"
    "      dnn: internet\n"
    "  dns:\n"
    "    - 8.8.8.8\n"
    "  dhcp6:\n"
    "    server: 127.0.0.1\n"
    "    port: 54747\n"
    "    local: 127.0.0.1\n"
    "    local_port: 54748\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-dhcp6-relay-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-dhcp6-relay", "-c", path, NULL };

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
    smf_metrics_init();
    ogs_gtp_context_init(ogs_app()->pool.nf * OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    smf_context_init();
    if (ogs_gtp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_sbi_context_parse_config("smf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (smf_context_parse_config() != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_ue_pool_generate() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

static ogs_pfcp_node_t upf_node;
static int ue_counter;

/* A PDU session of a UE with an IPv4 and an IPv6 address */
static smf_sess_t *make_session(void)
{
    char supi[32];
    smf_ue_t *ue = NULL;
    smf_sess_t *sess = NULL;

    snprintf(supi, sizeof(supi), "imsi-00101%010d", ++ue_counter);
    ue = smf_ue_add_by_supi(supi);
    ogs_assert(ue);
    sess = smf_sess_add_by_psi(ue, 5);
    ogs_assert(sess);
    sess->session.name = ogs_strdup("internet");
    sess->session.session_type = OGS_PDU_SESSION_TYPE_IPV4V6;
    ogs_assert(smf_sess_set_ue_ip(sess) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    sess->s_nssai.sst = 1;
    memset(&upf_node, 0, sizeof(upf_node));
    sess->pfcp_node = &upf_node;
    return sess;
}

static const uint8_t ue_ll[16] = { 0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0x02, 0x11, 0x22, 0xff, 0xfe, 0x33, 0x44, 0x55 };
static const uint8_t all_relays[16] = { 0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01, 0, 0x02 };
static const uint8_t all_servers[16] = { 0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01, 0, 0x03 };
static const uint8_t all_routers[16] = { 0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x02 };

/* INFORMATION-REQUEST with the transaction id a1b2c3, an Option Request option for the DNS servers (23) and an Elapsed Time option */
static const uint8_t info_request[] = {
    0x0b, 0xa1, 0xb2, 0xc3, 0x00, 0x06, 0x00, 0x02, 0x00, 0x17, 0x00, 0x08, 0x00, 0x02, 0x00, 0x00
};

/* The checksum of RFC 8200 clause 8.1 over the pseudo-header and the datagram, written independently of the code under test */
static uint16_t ref_cksum(const uint8_t *src, const uint8_t *dst, const uint8_t *udp, size_t len)
{
    uint8_t buf[2048];
    uint32_t sum = 0;
    size_t i, n;

    memset(buf, 0, sizeof(buf));
    memcpy(buf, src, 16);
    memcpy(buf + 16, dst, 16);
    buf[34] = (len >> 8) & 0xff;
    buf[35] = len & 0xff;
    buf[39] = 17;
    memcpy(buf + 40, udp, len);
    n = 40 + len;
    if (n & 1)
        n++;
    for (i = 0; i < n; i += 2)
        sum += buf[i] * 256 + buf[i + 1];
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return (uint16_t)(~sum & 0xffff);
}

/* The IPv6 packet of a UE: UDP from sport to dport with the payload, the checksum right unless bad_cksum */
static size_t make_packet(uint8_t *out, const uint8_t *src, const uint8_t *dst, uint16_t sport, uint16_t dport,
        const uint8_t *payload, size_t plen, bool bad_cksum)
{
    size_t udp_len = 8 + plen;
    uint16_t c;

    memset(out, 0, 48);
    out[0] = 0x60;
    out[4] = (udp_len >> 8) & 0xff;
    out[5] = udp_len & 0xff;
    out[6] = 17;
    out[7] = 255;
    memcpy(out + 8, src, 16);
    memcpy(out + 24, dst, 16);
    out[40] = sport >> 8;
    out[41] = sport & 0xff;
    out[42] = dport >> 8;
    out[43] = dport & 0xff;
    out[44] = (udp_len >> 8) & 0xff;
    out[45] = udp_len & 0xff;
    memcpy(out + 48, payload, plen);
    c = ref_cksum(src, dst, out + 40, udp_len);
    if (bad_cksum)
        c ^= 0x0100;
    out[46] = c >> 8;
    out[47] = c & 0xff;
    return 40 + udp_len;
}

static uint8_t sent_to_server[2048];
static size_t sent_to_server_len;
static int server_sends;

static int capture_server(const uint8_t *msg, size_t len)
{
    server_sends++;
    sent_to_server_len = len;
    memcpy(sent_to_server, msg, len);
    return OGS_OK;
}

static uint8_t sent_to_ue[2048];
static size_t sent_to_ue_len;
static int ue_sends;
static smf_sess_t *sent_to_sess;

static int capture_ue(smf_sess_t *sess, const uint8_t *ip6, size_t len)
{
    ue_sends++;
    sent_to_sess = sess;
    sent_to_ue_len = len;
    memcpy(sent_to_ue, ip6, len);
    return OGS_OK;
}

static void use_capture_ops(void)
{
    smf_dhcp6_relay_ops_t ops;

    memset(&ops, 0, sizeof(ops));
    ops.send_to_server = capture_server;
    ops.send_to_ue = capture_ue;
    smf_dhcp6_relay_set_ops(&ops);
    server_sends = 0;
    ue_sends = 0;
    sent_to_server_len = 0;
    sent_to_ue_len = 0;
    sent_to_sess = NULL;
}

/* A RELAY-REPLY for the RELAY-FORWARD fwd: the same addresses and Interface-Id, and the REPLY as the Relay Message option */
static size_t make_relay_reply(uint8_t *out, const uint8_t *fwd, const uint8_t *reply, size_t rlen)
{
    memcpy(out, fwd, 42); /* header and Interface-Id option */
    out[0] = 13;
    out[42] = 0x00;
    out[43] = 0x09;
    out[44] = (rlen >> 8) & 0xff;
    out[45] = rlen & 0xff;
    memcpy(out + 46, reply, rlen);
    return 46 + rlen;
}

/* REPLY with the transaction id a1b2c3 and a DNS Recursive Name Server option (23) for 2001:db8::53 */
static const uint8_t reply_msg[] = {
    0x07, 0xa1, 0xb2, 0xc3, 0x00, 0x17, 0x00, 0x10, 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x00, 0x53
};

/* The datagram that arrives at fd within 2 s, or -1 */
static ssize_t recv_within(ogs_socket_t fd, uint8_t *buf, size_t size, ogs_sockaddr_t *from)
{
    struct pollfd pfd;

    pfd.fd = fd;
    pfd.events = POLLIN;
    if (poll(&pfd, 1, 2000) != 1)
        return -1;
    return ogs_recvfrom(fd, buf, size, 0, from);
}

static void test_20a4c040d79b_the_configuration_names_the_dhcpv6_server(void)
{
    const char *server = NULL, *local = NULL;
    uint16_t server_port = 0, local_port = 0;

    CHECK(smf_dhcp6_relay_enabled());
    smf_dhcp6_relay_get_server(&server, &server_port, &local, &local_port);
    CHECK(!strcmp(server, "127.0.0.1"));
    CHECK(server_port == 54747);
    CHECK(!strcmp(local, "127.0.0.1"));
    CHECK(local_port == 54748);

    /* a server alone has the standard port 547 for both */
    smf_dhcp6_relay_set_server("2001:db8::53", 0, NULL, 0);
    smf_dhcp6_relay_get_server(&server, &server_port, &local, &local_port);
    CHECK(smf_dhcp6_relay_enabled());
    CHECK(!strcmp(server, "2001:db8::53"));
    CHECK(server_port == 547);
    CHECK(!strcmp(local, ""));
    CHECK(local_port == 547);

    /* no server, no relay */
    smf_dhcp6_relay_set_server("", 0, NULL, 0);
    CHECK(!smf_dhcp6_relay_enabled());
    smf_dhcp6_relay_set_server("127.0.0.1", 54747, "127.0.0.1", 54748);
    CHECK(smf_dhcp6_relay_enabled());
}

static void test_20a4c040d79b_the_information_request_is_forwarded_to_the_server(void)
{
    smf_sess_t *sess = make_session();
    uint8_t pkt[256], *m;
    size_t n = make_packet(pkt, ue_ll, all_relays, 546, 547, info_request, sizeof(info_request), false);
    uint32_t id = (uint32_t)sess->id;

    use_capture_ops();
    CHECK(smf_dhcp6_is_information_request(pkt, n));
    CHECK(smf_dhcp6_relay_from_ue(sess, pkt, n) == OGS_OK);
    CHECK(server_sends == 1);
    m = sent_to_server;
    CHECK(sent_to_server_len == 34 + 8 + 4 + sizeof(info_request));
    /* RFC 8415, relay agent messages: a RELAY-FORW message of hop count 0 from a client */
    CHECK(m[0] == 12);
    CHECK(m[1] == 0);
    /* its link-address is the prefix of the UE (the first 64 bits of its address), its peer-address the address of the UE */
    CHECK(memcmp(m + 2, sess->ipv6->addr, 8) == 0);
    CHECK(memcmp(m + 10, "\0\0\0\0\0\0\0\0", 8) == 0);
    CHECK(memcmp(m + 18, ue_ll, 16) == 0);
    /* the Interface-Id option holds the id of the PDU session, so that the reply finds it */
    CHECK(m[34] == 0 && m[35] == 18 && m[36] == 0 && m[37] == 4);
    CHECK(m[38] == (id >> 24) && m[39] == ((id >> 16) & 0xff) && m[40] == ((id >> 8) & 0xff) && m[41] == (id & 0xff));
    /* the Relay Message option holds the message of the UE as it is */
    CHECK(m[42] == 0 && m[43] == 9 && m[44] == 0 && m[45] == sizeof(info_request));
    CHECK(memcmp(m + 46, info_request, sizeof(info_request)) == 0);
    CHECK(ue_sends == 0);
    smf_dhcp6_relay_set_ops(NULL);
}

static void test_20a4c040d79b_the_reply_of_the_server_goes_to_the_ue(void)
{
    smf_sess_t *sess = make_session();
    smf_sess_t *other = make_session();
    uint8_t pkt[256], reply[512], *p;
    size_t n = make_packet(pkt, ue_ll, all_relays, 546, 547, info_request, sizeof(info_request), false);
    size_t rn;
    uint16_t plen;

    use_capture_ops();
    CHECK(smf_dhcp6_relay_from_ue(sess, pkt, n) == OGS_OK);
    rn = make_relay_reply(reply, sent_to_server, reply_msg, sizeof(reply_msg));
    CHECK(smf_dhcp6_relay_from_server(reply, rn) == OGS_OK);
    CHECK(ue_sends == 1);
    CHECK(sent_to_sess == sess);
    CHECK(sent_to_sess != other);
    p = sent_to_ue;
    plen = 8 + sizeof(reply_msg);
    CHECK(sent_to_ue_len == 40 + plen);
    CHECK((p[0] >> 4) == 6);
    CHECK(p[4] == 0 && p[5] == plen);
    CHECK(p[6] == 17);
    CHECK(p[7] == 255);
    /* from the link-local address of the SMF (fe80::1 without a GTP-U link address) to the UE */
    CHECK(p[8] == 0xfe && p[9] == 0x80 && p[22] == 0 && p[23] == 1);
    CHECK(memcmp(p + 24, ue_ll, 16) == 0);
    /* the UDP datagram goes from port 547 to port 546 and has the REPLY */
    CHECK(p[40] == (547 >> 8) && p[41] == (547 & 0xff));
    CHECK(p[42] == (546 >> 8) && p[43] == (546 & 0xff));
    CHECK(p[44] == 0 && p[45] == plen);
    CHECK(memcmp(p + 48, reply_msg, sizeof(reply_msg)) == 0);
    /* with the checksum that the UE verifies */
    CHECK(smf_dhcp6_udp_checksum(p + 8, p + 24, p + 40, plen) == 0);
    {
        uint8_t zeroed[64];

        memcpy(zeroed, p + 40, plen);
        zeroed[6] = 0;
        zeroed[7] = 0;
        CHECK(ref_cksum(p + 8, p + 24, zeroed, plen) == ((p[46] << 8) | p[47]));
    }
    smf_dhcp6_relay_set_ops(NULL);
}

static void test_20a4c040d79b_only_information_requests_to_the_relay_address_are_relayed(void)
{
    uint8_t pkt[256], bad[256];
    size_t n;
    uint8_t solicit[sizeof(info_request)];

    n = make_packet(pkt, ue_ll, all_relays, 546, 547, info_request, sizeof(info_request), false);
    CHECK(smf_dhcp6_is_information_request(pkt, n));
    /* any client port */
    n = make_packet(pkt, ue_ll, all_relays, 40000, 547, info_request, sizeof(info_request), false);
    CHECK(smf_dhcp6_is_information_request(pkt, n));

    /* another multicast address (All_DHCP_Servers, All_Routers) is not the one of the clause */
    n = make_packet(pkt, ue_ll, all_servers, 546, 547, info_request, sizeof(info_request), false);
    CHECK(!smf_dhcp6_is_information_request(pkt, n));
    n = make_packet(pkt, ue_ll, all_routers, 546, 547, info_request, sizeof(info_request), false);
    CHECK(!smf_dhcp6_is_information_request(pkt, n));
    /* not to the port of servers and relay agents */
    n = make_packet(pkt, ue_ll, all_relays, 546, 546, info_request, sizeof(info_request), false);
    CHECK(!smf_dhcp6_is_information_request(pkt, n));
    /* another message type of a client (SOLICIT) is not an INFORMATION-REQUEST */
    memcpy(solicit, info_request, sizeof(solicit));
    solicit[0] = 1;
    n = make_packet(pkt, ue_ll, all_relays, 546, 547, solicit, sizeof(solicit), false);
    CHECK(!smf_dhcp6_is_information_request(pkt, n));
    /* a wrong checksum, no UDP, a truncated packet, no IPv6 */
    n = make_packet(pkt, ue_ll, all_relays, 546, 547, info_request, sizeof(info_request), true);
    CHECK(!smf_dhcp6_is_information_request(pkt, n));
    n = make_packet(pkt, ue_ll, all_relays, 546, 547, info_request, sizeof(info_request), false);
    memcpy(bad, pkt, n);
    bad[6] = 6; /* TCP */
    CHECK(!smf_dhcp6_is_information_request(bad, n));
    CHECK(!smf_dhcp6_is_information_request(pkt, n - 1));
    CHECK(!smf_dhcp6_is_information_request(pkt, 20));
    CHECK(!smf_dhcp6_is_information_request(NULL, 0));
    memcpy(bad, pkt, n);
    bad[0] = 0x40;
    CHECK(!smf_dhcp6_is_information_request(bad, n));
    /* a UDP length that does not match the packet */
    memcpy(bad, pkt, n);
    bad[45] += 1;
    CHECK(!smf_dhcp6_is_information_request(bad, n));
    /* a checksum of 0 is no checksum, which an IPv6 datagram cannot have */
    memcpy(bad, pkt, n);
    bad[46] = 0;
    bad[47] = 0;
    CHECK(!smf_dhcp6_is_information_request(bad, n));
}

static void test_20a4c040d79b_the_upf_sends_the_information_request_to_the_smf(void)
{
    ogs_pfcp_pdr_t pdr;

    /* with a DHCPv6 server the UE-to-CP flows of the session have the INFORMATION-REQUEST of the UE, after the Router Solicitation */
    memset(&pdr, 0, sizeof(pdr));
    pdr.flow[0].fd = 1;
    pdr.flow[0].description = (char *)"permit out 58 from ff02::2/128 to assigned";
    pdr.num_of_flow = 1;
    smf_dhcp6_relay_add_up2cp_flow(&pdr);
    CHECK(pdr.num_of_flow == 2);
    CHECK(pdr.flow[1].fd == 1);
    CHECK(!strcmp(pdr.flow[1].description, "permit out 17 from ff02::1:2/128 547 to assigned"));
    CHECK(!strcmp(pdr.flow[0].description, "permit out 58 from ff02::2/128 to assigned"));

    /* without one the SMF does not relay and the UPF does not send it the messages */
    smf_dhcp6_relay_set_server("", 0, NULL, 0);
    memset(&pdr, 0, sizeof(pdr));
    pdr.num_of_flow = 1;
    smf_dhcp6_relay_add_up2cp_flow(&pdr);
    CHECK(pdr.num_of_flow == 1);

    /* a PDR with all its flows is left as it is */
    smf_dhcp6_relay_set_server("127.0.0.1", 54747, "127.0.0.1", 54748);
    memset(&pdr, 0, sizeof(pdr));
    pdr.num_of_flow = OGS_MAX_NUM_OF_FLOW_IN_PDR;
    smf_dhcp6_relay_add_up2cp_flow(&pdr);
    CHECK(pdr.num_of_flow == OGS_MAX_NUM_OF_FLOW_IN_PDR);
}

static void test_20a4c040d79b_what_cannot_be_relayed_is_dropped(void)
{
    smf_sess_t *sess = make_session();
    uint8_t pkt[256], reply[512], fwd[512], bad[512];
    size_t n = make_packet(pkt, ue_ll, all_relays, 546, 547, info_request, sizeof(info_request), false);
    size_t rn, fwd_len;
    uint8_t other_info[] = { 0x00, 0x09, 0x00, 0x00 };

    use_capture_ops();
    CHECK(smf_dhcp6_relay_from_ue(sess, pkt, n) == OGS_OK);
    fwd_len = sent_to_server_len;
    memcpy(fwd, sent_to_server, fwd_len);
    CHECK(server_sends == 1);

    /* no message of the UE that is not an INFORMATION-REQUEST goes to the server */
    server_sends = 0;
    n = make_packet(pkt, ue_ll, all_servers, 546, 547, info_request, sizeof(info_request), false);
    CHECK(smf_dhcp6_relay_from_ue(sess, pkt, n) == OGS_ERROR);
    CHECK(server_sends == 0);

    /* the relay needs a server */
    n = make_packet(pkt, ue_ll, all_relays, 546, 547, info_request, sizeof(info_request), false);
    smf_dhcp6_relay_set_server("", 0, NULL, 0);
    CHECK(smf_dhcp6_relay_from_ue(sess, pkt, n) == OGS_ERROR);
    CHECK(server_sends == 0);
    smf_dhcp6_relay_set_server("127.0.0.1", 54747, "127.0.0.1", 54748);

    /* a session without an IPv6 address has no UE prefix */
    {
        ogs_pfcp_ue_ip_t *ip6 = sess->ipv6;

        sess->ipv6 = NULL;
        CHECK(smf_dhcp6_relay_from_ue(sess, pkt, n) == OGS_ERROR);
        CHECK(server_sends == 0);
        sess->ipv6 = ip6;
    }

    /* the REPLY in a RELAY-REPLY of the session is sent to the UE (the control of the cases below) */
    rn = make_relay_reply(reply, fwd, reply_msg, sizeof(reply_msg));
    CHECK(smf_dhcp6_relay_from_server(reply, rn) == OGS_OK);
    CHECK(ue_sends == 1);
    ue_sends = 0;

    /* a message that is no RELAY-REPLY (the RELAY-FORW that the server got back) */
    memcpy(bad, reply, rn);
    bad[0] = 12;
    CHECK(smf_dhcp6_relay_from_server(bad, rn) == OGS_ERROR);
    /* an Interface-Id of no PDU session */
    memcpy(bad, reply, rn);
    bad[38] = 0x7f;
    CHECK(smf_dhcp6_relay_from_server(bad, rn) == OGS_ERROR);
    /* no Interface-Id: the Relay Message option comes in its place */
    memcpy(bad, reply, 34);
    memcpy(bad + 34, reply + 42, rn - 42);
    CHECK(smf_dhcp6_relay_from_server(bad, rn - 8) == OGS_ERROR);
    /* no Relay Message option: another option in its place */
    memcpy(bad, reply, 42);
    memcpy(bad + 42, other_info, sizeof(other_info));
    bad[43] = 0x20;
    CHECK(smf_dhcp6_relay_from_server(bad, 42 + sizeof(other_info)) == OGS_ERROR);
    /* an empty Relay Message option */
    memcpy(bad, reply, 46);
    bad[44] = 0;
    bad[45] = 0;
    CHECK(smf_dhcp6_relay_from_server(bad, 46) == OGS_ERROR);
    /* a Relay Message option that the message ends in the middle of */
    CHECK(smf_dhcp6_relay_from_server(reply, 46) == OGS_ERROR);
    /* an option that is longer than the message */
    memcpy(bad, reply, rn);
    bad[45] = sizeof(reply_msg) + 1;
    CHECK(smf_dhcp6_relay_from_server(bad, rn) == OGS_ERROR);
    /* a message that is too short for the relay header, and none */
    CHECK(smf_dhcp6_relay_from_server(reply, 33) == OGS_ERROR);
    CHECK(smf_dhcp6_relay_from_server(NULL, 0) == OGS_ERROR);
    /* a relay message in the Relay Message option is not for a client */
    rn = make_relay_reply(bad, fwd, fwd, 40);
    CHECK(smf_dhcp6_relay_from_server(bad, rn) == OGS_ERROR);
    rn = make_relay_reply(bad, fwd, reply_msg, sizeof(reply_msg));
    bad[46] = 13;
    CHECK(smf_dhcp6_relay_from_server(bad, rn) == OGS_ERROR);
    CHECK(ue_sends == 0);
    smf_dhcp6_relay_set_ops(NULL);
}

static void test_20a4c040d79b_the_socket_reaches_the_server_and_hears_only_it(void)
{
    smf_sess_t *sess = make_session();
    uint8_t pkt[256], buf[2048], reply[512];
    size_t n = make_packet(pkt, ue_ll, all_relays, 546, 547, info_request, sizeof(info_request), false);
    size_t rn;
    ogs_sockaddr_t *srv_addr = NULL, *relay_addr = NULL, *intruder_addr = NULL;
    ogs_sock_t *srv = NULL, *intruder = NULL;
    ogs_sockaddr_t from;
    ssize_t got;

    ogs_assert(ogs_app()->pollset);
    CHECK(ogs_getaddrinfo(&srv_addr, AF_INET, "127.0.0.1", 54747, 0) == OGS_OK);
    CHECK(ogs_getaddrinfo(&relay_addr, AF_INET, "127.0.0.1", 54748, 0) == OGS_OK);
    CHECK(ogs_getaddrinfo(&intruder_addr, AF_INET, "127.0.0.2", 54749, 0) == OGS_OK);
    srv = ogs_udp_server(srv_addr, NULL);
    intruder = ogs_udp_server(intruder_addr, NULL);
    CHECK(srv != NULL);
    CHECK(intruder != NULL);
    if (!srv || !intruder)
        return;

    use_capture_ops();
    {
        /* the real way to the server, the capture of the way to the UE */
        smf_dhcp6_relay_ops_t ops;

        memset(&ops, 0, sizeof(ops));
        ops.send_to_ue = capture_ue;
        smf_dhcp6_relay_set_ops(&ops);
    }
    CHECK(smf_dhcp6_relay_open() == OGS_OK);
    CHECK(smf_dhcp6_relay_from_ue(sess, pkt, n) == OGS_OK);

    /* the INFORMATION-REQUEST arrives at the server as a RELAY-FORWARD message */
    got = recv_within(srv->fd, buf, sizeof(buf), &from);
    CHECK(got == (ssize_t)(34 + 8 + 4 + sizeof(info_request)));
    if (got > 0) {
        CHECK(buf[0] == 12);
        CHECK(memcmp(buf + 46, info_request, sizeof(info_request)) == 0);
        CHECK(OGS_PORT(&from) == 54748);
        rn = make_relay_reply(reply, buf, reply_msg, sizeof(reply_msg));

        /* a message from an address that is not the server's is not heard */
        CHECK(ogs_sendto(intruder->fd, reply, rn, 0, relay_addr) == (ssize_t)rn);
        ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(500));
        CHECK(ue_sends == 0);

        /* the RELAY-REPLY of the server goes to the UE */
        CHECK(ogs_sendto(srv->fd, reply, rn, 0, relay_addr) == (ssize_t)rn);
        ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(2000));
        CHECK(ue_sends == 1);
        CHECK(sent_to_sess == sess);
        CHECK(sent_to_ue_len == 40 + 8 + sizeof(reply_msg));
    }

    smf_dhcp6_relay_close();
    smf_dhcp6_relay_set_ops(NULL);
    ogs_sock_destroy(srv);
    ogs_sock_destroy(intruder);
    ogs_freeaddrinfo(srv_addr);
    ogs_freeaddrinfo(relay_addr);
    ogs_freeaddrinfo(intruder_addr);
}

static void test_20a4c040d79b_the_messages_are_built_to_the_limits_of_their_buffer(void)
{
    uint8_t pkt[256], out[256], prefix[8] = { 0x20, 0x01, 0x0d, 0xb8, 0xca, 0xfe, 0x00, 0x07 };
    size_t n = make_packet(pkt, ue_ll, all_relays, 546, 547, info_request, sizeof(info_request), false);
    size_t need = 34 + 8 + 4 + sizeof(info_request);
    uint8_t dhcp_out[64];
    uint8_t src[16] = { 0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
    int i;

    /* the Interface-Id is 4 octets in network order and the link-address has the UE prefix */
    CHECK(smf_dhcp6_build_relay_forward(out, sizeof(out), pkt, n, prefix, 0x01020304) == (int)need);
    CHECK(out[38] == 1 && out[39] == 2 && out[40] == 3 && out[41] == 4);
    CHECK(memcmp(out + 2, prefix, 8) == 0);
    CHECK(out[10] == 0 && out[17] == 0);
    CHECK(out[34] == 0 && out[35] == 18 && out[36] == 0 && out[37] == 4);
    CHECK(out[42] == 0 && out[43] == 9);

    /* the message has to fit in the buffer, to the octet */
    CHECK(smf_dhcp6_build_relay_forward(out, need, pkt, n, prefix, 1) == (int)need);
    CHECK(smf_dhcp6_build_relay_forward(out, need - 1, pkt, n, prefix, 1) == -1);

    /* a packet whose UDP length leaves no DHCPv6 message is no INFORMATION-REQUEST, though the packet is longer */
    memcpy(dhcp_out, pkt, 56);
    dhcp_out[4] = 0;
    dhcp_out[5] = 8;
    dhcp_out[45] = 8;
    CHECK(!smf_dhcp6_is_information_request(dhcp_out, 56));
    /* nor is a datagram of 11 octets, a message type with its transaction id missing */
    memcpy(dhcp_out, pkt, 56);
    dhcp_out[5] = 11;
    dhcp_out[45] = 11;
    CHECK(!smf_dhcp6_is_information_request(dhcp_out, 56));

    /* the packet to the UE has to fit in the buffer, to the octet */
    CHECK(smf_dhcp6_build_packet_to_ue(out, 40 + 8 + sizeof(reply_msg), src, ue_ll, reply_msg, sizeof(reply_msg)) == (int)(40 + 8 + sizeof(reply_msg)));
    CHECK(smf_dhcp6_build_packet_to_ue(out, 40 + 8 + sizeof(reply_msg) - 1, src, ue_ll, reply_msg, sizeof(reply_msg)) == -1);

    /* a checksum that is 0 is sent as ffff (RFC 8200 clause 8.1): a payload for which it comes out 0 */
    for (i = 0; i < 65536; i++) {
        uint8_t payload[4] = { 0x07, 0x00, i >> 8, i & 0xff };
        int len = smf_dhcp6_build_packet_to_ue(out, sizeof(out), src, ue_ll, payload, sizeof(payload));
        uint8_t zeroed[12];

        if (len != 52) {
            CHECK(len == 52);
            break;
        }
        memcpy(zeroed, out + 40, 12);
        zeroed[6] = 0;
        zeroed[7] = 0;
        if (ref_cksum(src, ue_ll, zeroed, 12) == 0) {
            CHECK(out[46] == 0xff && out[47] == 0xff);
            break;
        }
    }
    CHECK(i < 65536);
}

static void test_20a4c040d79b_the_reply_goes_to_the_ue_from_the_link_local_address_of_the_smf(void)
{
    smf_sess_t *sess = make_session();
    uint8_t pkt[256], reply[512];
    size_t n = make_packet(pkt, ue_ll, all_relays, 546, 547, info_request, sizeof(info_request), false);
    size_t rn;
    ogs_sockaddr_t *ll = NULL;
    ogs_pfcp_ue_ip_t *ip6 = sess->ipv6;

    CHECK(ogs_getaddrinfo(&ll, AF_INET6, "fe80::2:3", 0, 0) == OGS_OK);
    ogs_gtp_self()->link_local_addr = ll;
    use_capture_ops();
    CHECK(smf_dhcp6_relay_from_ue(sess, pkt, n) == OGS_OK);
    rn = make_relay_reply(reply, sent_to_server, reply_msg, sizeof(reply_msg));
    CHECK(smf_dhcp6_relay_from_server(reply, rn) == OGS_OK);
    CHECK(ue_sends == 1);
    CHECK(sent_to_ue_len == 40 + 8 + sizeof(reply_msg));
    /* as the Router Advertisement has it */
    CHECK(sent_to_ue[8] == 0xfe && sent_to_ue[9] == 0x80 && sent_to_ue[20] == 0 && sent_to_ue[21] == 2 &&
            sent_to_ue[22] == 0 && sent_to_ue[23] == 3);
    CHECK(smf_dhcp6_udp_checksum(sent_to_ue + 8, sent_to_ue + 24, sent_to_ue + 40, 8 + sizeof(reply_msg)) == 0);

    /* a session that has no IPv6 address any more gets nothing */
    ue_sends = 0;
    sess->ipv6 = NULL;
    CHECK(smf_dhcp6_relay_from_server(reply, rn) == OGS_ERROR);
    CHECK(ue_sends == 0);
    sess->ipv6 = ip6;

    ogs_gtp_self()->link_local_addr = NULL;
    ogs_freeaddrinfo(ll);
    smf_dhcp6_relay_set_ops(NULL);
}

/* The way to the UE: a G-PDU to the UPF, to the TEID of the CP-to-UP PDR of the session */
static void test_20a4c040d79b_the_packet_for_the_ue_goes_to_the_upf_in_a_g_pdu(void)
{
    smf_sess_t *sess = make_session();
    ogs_sockaddr_t *to_addr = NULL, *from_addr = NULL;
    ogs_sock_t *upf_sock = NULL, *smf_sock = NULL;
    ogs_gtp_node_t gnode, other;
    ogs_pfcp_pdr_t *decoy, *cp2up;
    uint8_t buf[2048];
    ogs_sockaddr_t from;
    ssize_t got;
    struct pollfd pfd;

    CHECK(ogs_getaddrinfo(&to_addr, AF_INET, "127.0.0.1", 54750, 0) == OGS_OK);
    CHECK(ogs_getaddrinfo(&from_addr, AF_INET, "127.0.0.1", 54751, 0) == OGS_OK);
    upf_sock = ogs_udp_server(to_addr, NULL);
    smf_sock = ogs_udp_server(from_addr, NULL);
    CHECK(upf_sock && smf_sock);
    if (!upf_sock || !smf_sock)
        return;
    memset(&gnode, 0, sizeof(gnode));
    memset(&other, 0, sizeof(other));
    gnode.sock = smf_sock;
    gnode.addr = *to_addr;
    gnode.addr.next = NULL;
    other.sock = smf_sock;
    other.addr = *from_addr;
    other.addr.next = NULL;

    /* without the PDR the packet is not sent */
    CHECK(smf_gtp_send_ip6_packet_to_ue(sess, reply_msg, sizeof(reply_msg)) == OGS_ERROR);

    /* a PDR that is not the CP-to-UP one is not taken, one of the CP function without a GTP-U peer neither */
    decoy = ogs_pfcp_pdr_add(&sess->pfcp);
    decoy->src_if = OGS_PFCP_INTERFACE_ACCESS;
    decoy->gnode = &other;
    decoy->f_teid.teid = 0x0badbad0;
    CHECK(smf_gtp_send_ip6_packet_to_ue(sess, reply_msg, sizeof(reply_msg)) == OGS_ERROR);
    cp2up = ogs_pfcp_pdr_add(&sess->pfcp);
    cp2up->src_if = OGS_PFCP_INTERFACE_CP_FUNCTION;
    cp2up->gnode = NULL;
    cp2up->f_teid.teid = 0x0badbad1;
    CHECK(smf_gtp_send_ip6_packet_to_ue(sess, reply_msg, sizeof(reply_msg)) == OGS_ERROR);
    cp2up->gnode = &gnode;
    cp2up->f_teid.teid = 0x01020304;
    CHECK(smf_gtp_send_ip6_packet_to_ue(sess, reply_msg, sizeof(reply_msg)) == OGS_OK);

    got = recv_within(upf_sock->fd, buf, sizeof(buf), &from);
    CHECK(got == (ssize_t)(8 + sizeof(reply_msg)));
    if (got == (ssize_t)(8 + sizeof(reply_msg))) {
        CHECK((buf[0] >> 5) == 1);              /* GTP version 1 */
        CHECK(buf[1] == 0xff);                  /* G-PDU */
        CHECK(buf[2] == 0 && buf[3] == sizeof(reply_msg));
        CHECK(buf[4] == 1 && buf[5] == 2 && buf[6] == 3 && buf[7] == 4);
        CHECK(memcmp(buf + 8, reply_msg, sizeof(reply_msg)) == 0);
    }
    /* and nothing went to the peer of the PDR that is not the CP-to-UP one */
    pfd.fd = smf_sock->fd;
    pfd.events = POLLIN;
    CHECK(poll(&pfd, 1, 100) == 0);

    /* the Router Advertisement goes the same way, and has the O-flag (not the M-flag) when the SMF has a DHCPv6 server to relay to */
    CHECK(smf_dhcp6_relay_enabled());
    smf_gtp_send_router_advertisement(sess, (uint8_t *)ue_ll);
    got = recv_within(upf_sock->fd, buf, sizeof(buf), &from);
    CHECK(got > 8 + 40 + 8);
    if (got > 8 + 40 + 8) {
        CHECK(buf[1] == 0xff);
        CHECK(buf[4] == 1 && buf[5] == 2 && buf[6] == 3 && buf[7] == 4);
        CHECK(buf[8 + 6] == 58);               /* ICMPv6 */
        CHECK(buf[8 + 40] == 134);             /* Router Advertisement */
        CHECK(buf[8 + 40 + 5] == 0x40);        /* flags: O set, M clear */
    }
    /* without one the SMF has no other configuration to give */
    smf_dhcp6_relay_set_server("", 0, NULL, 0);
    smf_gtp_send_router_advertisement(sess, (uint8_t *)ue_ll);
    got = recv_within(upf_sock->fd, buf, sizeof(buf), &from);
    CHECK(got > 8 + 40 + 8);
    if (got > 8 + 40 + 8) {
        CHECK(buf[8 + 40] == 134);
        CHECK(buf[8 + 40 + 5] == 0);
    }
    smf_dhcp6_relay_set_server("127.0.0.1", 54747, "127.0.0.1", 54748);

    /* what the UPF sends the SMF for the session: the INFORMATION-REQUEST goes to the relay agent, the Router Solicitation gets its
     * Router Advertisement, and anything else is left alone */
    {
        uint8_t ir[256], rs[48], other_pkt[256];
        size_t irn = make_packet(ir, ue_ll, all_relays, 546, 547, info_request, sizeof(info_request), false);
        size_t on = make_packet(other_pkt, ue_ll, all_relays, 546, 53, info_request, sizeof(info_request), false);
        ogs_pkbuf_t *pkbuf;
        ogs_pfcp_ue_ip_t *ip6 = sess->ipv6;

        memset(rs, 0, sizeof(rs));
        rs[0] = 0x60;
        rs[5] = 8;
        rs[6] = 58;
        rs[7] = 255;
        memcpy(rs + 8, ue_ll, 16);
        memcpy(rs + 24, all_routers, 16);
        rs[40] = 133; /* Router Solicitation */

        use_capture_ops();
        pkbuf = ogs_pkbuf_alloc(NULL, 256);
        ogs_pkbuf_put_data(pkbuf, ir, irn);
        smf_gtp_handle_up2cp_packet(sess, pkbuf);
        CHECK(server_sends == 1);
        CHECK(sent_to_server_len == 34 + 8 + 4 + sizeof(info_request));
        ogs_pkbuf_free(pkbuf);

        /* not for a PDU session without an IPv6 address */
        server_sends = 0;
        sess->ipv6 = NULL;
        pkbuf = ogs_pkbuf_alloc(NULL, 256);
        ogs_pkbuf_put_data(pkbuf, ir, irn);
        smf_gtp_handle_up2cp_packet(sess, pkbuf);
        CHECK(server_sends == 0);
        ogs_pkbuf_free(pkbuf);
        sess->ipv6 = ip6;

        /* not without a DHCPv6 server */
        smf_dhcp6_relay_set_server("", 0, NULL, 0);
        pkbuf = ogs_pkbuf_alloc(NULL, 256);
        ogs_pkbuf_put_data(pkbuf, ir, irn);
        smf_gtp_handle_up2cp_packet(sess, pkbuf);
        CHECK(server_sends == 0);
        ogs_pkbuf_free(pkbuf);
        smf_dhcp6_relay_set_server("127.0.0.1", 54747, "127.0.0.1", 54748);

        /* nor a datagram to another port */
        pkbuf = ogs_pkbuf_alloc(NULL, 256);
        ogs_pkbuf_put_data(pkbuf, other_pkt, on);
        smf_gtp_handle_up2cp_packet(sess, pkbuf);
        CHECK(server_sends == 0);
        ogs_pkbuf_free(pkbuf);

        /* a Router Solicitation is answered with a Router Advertisement, and not relayed */
        pkbuf = ogs_pkbuf_alloc(NULL, 256);
        ogs_pkbuf_put_data(pkbuf, rs, sizeof(rs));
        smf_gtp_handle_up2cp_packet(sess, pkbuf);
        CHECK(server_sends == 0);
        ogs_pkbuf_free(pkbuf);
        got = recv_within(upf_sock->fd, buf, sizeof(buf), &from);
        CHECK(got > 8 + 40 + 8);
        if (got > 8 + 40 + 8) {
            CHECK(buf[8 + 40] == 134);
            CHECK(buf[8 + 40 + 5] == 0x40);
        }
        smf_dhcp6_relay_set_ops(NULL);
    }

    ogs_pfcp_pdr_remove(cp2up);
    ogs_pfcp_pdr_remove(decoy);
    ogs_sock_destroy(upf_sock);
    ogs_sock_destroy(smf_sock);
    ogs_freeaddrinfo(to_addr);
    ogs_freeaddrinfo(from_addr);
}

static uint32_t lcg_state = 12345;

static uint32_t lcg(void)
{
    lcg_state = lcg_state * 1103515245u + 12345u;
    return lcg_state >> 8;
}

static void test_20a4c040d79b_the_checks_of_the_datagram_are_exact(void)
{
    uint8_t pkt[256], bad[256], udp[2048], src[16], dst[16];
    size_t n, i, j, len;
    bool same = true;
    int tries;

    /* the checksum is that of RFC 8200 clause 8.1, for any length, odd or even, and any sum (all carries are folded) */
    for (i = 0; i < 6000; i++) {
        len = 1 + lcg() % 1400;
        for (j = 0; j < 16; j++) {
            src[j] = (lcg() & 3) ? 0xff : (lcg() & 0xff);
            dst[j] = (lcg() & 3) ? 0xff : (lcg() & 0xff);
        }
        for (j = 0; j < len; j++)
            udp[j] = (lcg() & 3) ? 0xff : (lcg() & 0xff);
        if (smf_dhcp6_udp_checksum(src, dst, udp, len) != ref_cksum(src, dst, udp, len))
            same = false;
    }
    CHECK(same);

    /* a UDP length that is not the payload length of the IPv6 packet, with the checksum made for the datagram as it is */
    n = make_packet(pkt, ue_ll, all_relays, 546, 547, info_request, sizeof(info_request), false);
    pkt[45] -= 2;
    pkt[46] = 0;
    pkt[47] = 0;
    {
        uint16_t c = ref_cksum(ue_ll, all_relays, pkt + 40, n - 40);

        pkt[46] = c >> 8;
        pkt[47] = c & 0xff;
    }
    CHECK(smf_dhcp6_udp_checksum(pkt + 8, pkt + 24, pkt + 40, n - 40) == 0);
    CHECK(!smf_dhcp6_is_information_request(pkt, n));

    /* a datagram with no DHCPv6 message, or a part of the header of one (the packet is longer than its datagram) */
    for (i = 0; i < 4; i += 3) {
        memset(pkt, 0, sizeof(pkt));
        n = make_packet(pkt, ue_ll, all_relays, 546, 547, info_request, i, false);
        pkt[48] = SMF_DHCP6_MSG_INFORMATION_REQUEST;
        CHECK(n == 48 + i);
        CHECK(!smf_dhcp6_is_information_request(pkt, 60));
    }

    /* a checksum that is 0 in the packet is no checksum and not valid, while ffff is the checksum that is 0 (RFC 8200 clause 8.1) */
    for (tries = 0; tries < 65536; tries++) {
        uint8_t payload[sizeof(info_request)];

        memcpy(payload, info_request, sizeof(payload));
        payload[14] = tries >> 8;
        payload[15] = tries & 0xff;
        n = make_packet(pkt, ue_ll, all_relays, 546, 547, payload, sizeof(payload), false);
        if (pkt[46] == 0 && pkt[47] == 0)
            break;
    }
    CHECK(tries < 65536);
    CHECK(!smf_dhcp6_is_information_request(pkt, n));
    pkt[46] = 0xff;
    pkt[47] = 0xff;
    CHECK(smf_dhcp6_is_information_request(pkt, n));

    /* a datagram of an odd length is checked as well */
    n = make_packet(pkt, ue_ll, all_relays, 546, 547, info_request, sizeof(info_request) - 1, false);
    CHECK((n & 1) == 1);
    CHECK(smf_dhcp6_is_information_request(pkt, n));
    memcpy(bad, pkt, n);
    bad[n - 1] ^= 0x01;
    CHECK(!smf_dhcp6_is_information_request(bad, n));
}

static void test_20a4c040d79b_an_interface_id_that_is_not_4_octets_is_not_one(void)
{
    smf_sess_t *sess = make_session();
    uint8_t pkt[256], reply[512], bad[512];
    size_t n = make_packet(pkt, ue_ll, all_relays, 546, 547, info_request, sizeof(info_request), false);
    size_t rn;

    use_capture_ops();
    CHECK(smf_dhcp6_relay_from_ue(sess, pkt, n) == OGS_OK);
    rn = make_relay_reply(reply, sent_to_server, reply_msg, sizeof(reply_msg));
    CHECK(smf_dhcp6_relay_from_server(reply, rn) == OGS_OK);
    CHECK(ue_sends == 1);

    /* the same with 2 more octets in the Interface-Id option */
    ue_sends = 0;
    memcpy(bad, reply, 34);
    bad[34] = 0;
    bad[35] = 18;
    bad[36] = 0;
    bad[37] = 6;
    memcpy(bad + 38, reply + 38, 4);
    bad[42] = 0;
    bad[43] = 0;
    memcpy(bad + 44, reply + 42, rn - 42);
    CHECK(smf_dhcp6_relay_from_server(bad, rn + 2) == OGS_ERROR);
    CHECK(ue_sends == 0);
    smf_dhcp6_relay_set_ops(NULL);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_20a4c040d79b_the_configuration_names_the_dhcpv6_server();
    test_20a4c040d79b_the_information_request_is_forwarded_to_the_server();
    test_20a4c040d79b_the_reply_of_the_server_goes_to_the_ue();
    test_20a4c040d79b_only_information_requests_to_the_relay_address_are_relayed();
    test_20a4c040d79b_the_upf_sends_the_information_request_to_the_smf();
    test_20a4c040d79b_what_cannot_be_relayed_is_dropped();
    test_20a4c040d79b_the_socket_reaches_the_server_and_hears_only_it();
    test_20a4c040d79b_the_messages_are_built_to_the_limits_of_their_buffer();
    test_20a4c040d79b_the_reply_goes_to_the_ue_from_the_link_local_address_of_the_smf();
    test_20a4c040d79b_the_packet_for_the_ue_goes_to_the_upf_in_a_g_pdu();
    test_20a4c040d79b_the_checks_of_the_datagram_are_exact();
    test_20a4c040d79b_an_interface_id_that_is_not_4_octets_is_not_one();

    printf("smf-dhcp6-relay: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
