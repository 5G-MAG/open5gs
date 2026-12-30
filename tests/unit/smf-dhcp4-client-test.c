/*
 * Unit test of case e71bbbc6b1be: the DHCPv4 client function of the SMF (src/smf/dhcp4-client.c). The SMF is the DHCPv4 client of an
 * external DHCPv4 server for the IPv4 address of a PDU session. A fake DHCPv4 server on a loopback socket answers it.
 *
 * TS 29.561 V19.7.0 clause 10.2.2: “The request for IPv4 address and/or configuration parameters from the UE may trigger the SMF or SMF+PGW-C acting as a DHCPv4 client to request the IPv4 address and/or configuration parameters from an external DHCPv4 server and deliver them to the UE.”
 * TS 29.561 V19.7.0 clause 10.2.2: “The DHCPv4 functions in the SMF or SMF+PGW-C, the UE and the external DHCPv4 server shall be compliant to IETF RFC 2131 [18], IETF RFC 1542 [19] and IETF RFC 4039 [20].”
 * TS 29.561 V19.7.0 clause 10.2.2: “1) The DHCPv4 client function in the SMF or SMF+PGW-C sends a DHCPDISCOVER as an IP limited broadcast message, i.e. the destination address 255.255.255.255, towards the external DN. If the SMF or SMF+PGW-C has the DHCPv4 server IP addresses configured for the DNN, the DHCPDISCOVER shall be send as unicast (or even multicast) to the external DHCPv4 servers.”
 * TS 29.561 V19.7.0 clause 10.2.2: “2) Upon receiving the DHCPDISCOVER request message, the external DHCPv4 servers reply by sending a DHCPOFFER message including an offered IP address. Several DHCPOFFER messages may be received by the SMF or SMF+PGW-C if multiple DHCPv4 servers respond to the DHCPDISCOVER.”
 * TS 29.561 V19.7.0 clause 10.2.2: “3) The DHCPv4 client function in the SMF or SMF+PGW-C processes the messages and sends a DHCPREQUEST towards the selected external DHCPv4 server.”
 * TS 29.561 V19.7.0 clause 10.2.2: “NOTE: If the optimized signalling (Rapid Commit Option) is used as per IETF RFC 4039 [20], the messages 2-3 can be eliminated.”
 * TS 29.561 V19.7.0 clause 10.2.2: “4) Upon receiving the DHCPREQUEST message, the selected external DHCPv4 server acknowledges the address allocation by sending a DHCPACK containing the lease period (T1), the time-out time (T2) and the configuration information requested in DHCPREQUEST. The SMF or SMF+PGW-C stores the allocated IPv4 address, the lease timers and the configuration parameters. The SMF or SMF+PGW-C shall further deliver the IPv4 address and the configuration parameters to the UE by SM NAS message.”
 * TS 29.561 V19.7.0 clause 10.1: “In the following cases the PDU session associated with the allocated IPv4 address or IPv6 prefix shall be released:”
 * TS 29.561 V19.7.0 clause 10.1: “if the DHCP lease expires;”
 * TS 29.561 V19.7.0 clause 10.1: “if the DHCP renewal is rejected by the DHCP server;”
 * TS 29.561 V19.7.0 clause 10.1: “if the IP address is changed during the renewal process. Usually when the lease is renewed, the IP address remains unchanged. However, if for any reason (e.g. poor configuration of the DHCP server), a different IP address is allocated during the lease renewal process the associated PDU session shall be released.”
 * TS 29.561 V19.7.0 clause 10.2.2: “1) The DHCPv4 client function in the SMF or SMF+PGW-C sends a unicast DHCPREQUEST towards the external DHCPv4 server to extend the lease period of the allocated IPv4 address.”
 * TS 29.561 V19.7.0 clause 10.2.2: “2) The external DHCPv4 server replies with a DHCPACK message confirming the renewed lease and the T1 and T2 timers are restarted.”
 * TS 23.501 V19.9.0 clause 5.8.2.2.1: “In the case that the UE IP address is obtained from the external data network, additionally, the SMF shall also send the allocation, renewal and release related request messages to the external data network, i.e. DHCP/DN-AAA server and maintain the corresponding state information.”
 * TS 23.501 V19.9.0 clause 5.8.2.2.1: “The IP address/prefix is released by the SMF (e.g. upon release of the PDU Session), likewise the UPF considers that any IP address it has allocated within a N4 session are released when this N4 session is released.”
 * TS 29.561 V19.7.0 clause 10.2.2: “The SMF or SMF+PGW-C shall further deliver the IPv4 address and the configuration parameters to the UE by SM NAS message.”
 * TS 23.501 V19.9.0 clause 5.8.2.2.1: “When DHCP is used for external data network assigned addressing and parameter configuration, the SMF shall act as the DHCP client towards the external DHCP server.”
 *
 * Runs on its own with `meson test smf-dhcp4-client`.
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
#include "dhcp4-client.h"
#include "sbi-path.h"
#include "nudm-handler.h"
#include "smf-sm.h"
#include "gsm-build.h"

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
    "    - subnet: 192.0.2.0/24\n"
    "      gateway: 192.0.2.254\n"
    "      dnn: iptv\n"
    "  dns:\n"
    "    - 8.8.8.8\n"
    "  dhcp4:\n"
    "    local: 127.0.0.1\n"
    "    local_port: 54768\n"
    "    dnn:\n"
    "      - name: yamldnn\n"
    "        server:\n"
    "          - 127.0.0.1\n"
    "          - 127.0.0.3\n"
    "        port: 54767\n"
    "        rapid_commit: true\n"
    "        timeout: 250\n"
    "        retries: 4\n"
    "      - name: yamlbroadcast\n"
    "      - name: yamlone\n"
    "        server: 127.0.0.5\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-dhcp4-client-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-dhcp4-client", "-c", path, NULL };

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

static int ue_counter;

static smf_sess_t *make_session(const char *dnn, uint8_t type)
{
    char supi[32];
    smf_ue_t *ue = NULL;
    smf_sess_t *sess = NULL;

    snprintf(supi, sizeof(supi), "imsi-00101%010d", ++ue_counter);
    ue = smf_ue_add_by_supi(supi);
    ogs_assert(ue);
    sess = smf_sess_add_by_psi(ue, 5);
    ogs_assert(sess);
    sess->session.name = ogs_strdup(dnn);
    sess->session.session_type = type;
    return sess;
}

/* ---- what the fake server and the captures know, written independently of the code under test ------------------------------ */

#define SERVER_PORT 54767
#define CLIENT_PORT 54768

static const uint8_t cookie[4] = { 99, 130, 83, 99 };
#define SERVER_ID 0xc0000201u /* 192.0.2.1 as the server identifier option carries it (host order here) */

static uint32_t be32(uint32_t host)
{
    return htonl(host);
}

/* the option with the code in the options of a message; NULL if absent */
static const uint8_t *opt_find(const uint8_t *msg, size_t len, uint8_t code, int *olen)
{
    size_t i = 240;

    while (i < len) {
        uint8_t c = msg[i++];

        if (c == 0)
            continue;
        if (c == 255)
            return NULL;
        if (i >= len)
            return NULL;
        {
            uint8_t l = msg[i++];

            if (i + l > len)
                return NULL;
            if (c == code) {
                if (olen)
                    *olen = l;
                return msg + i;
            }
            i += l;
        }
    }
    return NULL;
}

static uint32_t rd32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static size_t add(uint8_t *out, size_t n, uint8_t code, const void *data, uint8_t len)
{
    out[n++] = code;
    out[n++] = len;
    memcpy(out + n, data, len);
    return n + len;
}

/* a message of the server (BOOTREPLY) for the request req (xid and hardware address) with the address yiaddr (host order) */
static struct {
    uint32_t lease, t1, t2;
    bool send_lease, send_t1, send_t2, rapid_option;
    uint32_t server_id; /* host order */
} reply_opts = { 3600, 0, 0, true, false, false, false, SERVER_ID };

static size_t srv_build(uint8_t *out, uint8_t type, const uint8_t *req, uint32_t yiaddr_host)
{
    size_t n = 240;
    uint32_t v;
    uint8_t mask[4] = { 255, 255, 255, 0 }, router[4] = { 192, 0, 2, 254 };
    uint8_t dns[8] = { 192, 0, 2, 53, 192, 0, 2, 54 };
    uint8_t mtu[2] = { 0x05, 0x78 };

    memset(out, 0, 300);
    out[0] = 2;
    out[1] = 1;
    out[2] = 6;
    memcpy(out + 4, req + 4, 4);
    memcpy(out + 10, req + 10, 2);
    v = be32(yiaddr_host);
    if (type != 6)
        memcpy(out + 16, &v, 4);
    memcpy(out + 28, req + 28, 16);
    memcpy(out + 236, cookie, 4);
    out[n++] = 53;
    out[n++] = 1;
    out[n++] = type;
    v = be32(reply_opts.server_id);
    n = add(out, n, 54, &v, 4);
    if (type == 6) {
        out[n++] = 255;
        return n < 300 ? 300 : n;
    }
    if (reply_opts.send_lease) {
        v = be32(reply_opts.lease);
        n = add(out, n, 51, &v, 4);
    }
    if (reply_opts.send_t1) {
        v = be32(reply_opts.t1);
        n = add(out, n, 58, &v, 4);
    }
    if (reply_opts.send_t2) {
        v = be32(reply_opts.t2);
        n = add(out, n, 59, &v, 4);
    }
    n = add(out, n, 1, mask, 4);
    n = add(out, n, 3, router, 4);
    n = add(out, n, 6, dns, 8);
    n = add(out, n, 15, "iptv.example", 12);
    n = add(out, n, 26, mtu, 2);
    if (reply_opts.rapid_option) {
        out[n++] = 80;
        out[n++] = 0;
    }
    out[n++] = 255;
    return n < 300 ? 300 : n;
}

/* the requests that reached the fake server or the capture, in order */
typedef struct {
    uint8_t buf[600];
    size_t len;
    uint8_t type;
    uint32_t xid;
    ogs_sockaddr_t to; /* capture only */
    ogs_time_t when;
} seen_t;

#define MAX_SEEN 64
static seen_t seen[MAX_SEEN];
static int num_seen;

static void seen_reset(void)
{
    num_seen = 0;
    memset(seen, 0, sizeof(seen));
}

static void seen_add(const uint8_t *msg, size_t len, const ogs_sockaddr_t *to)
{
    int l;
    const uint8_t *t;

    if (num_seen >= MAX_SEEN || len > sizeof(seen[0].buf))
        return;
    memcpy(seen[num_seen].buf, msg, len);
    seen[num_seen].len = len;
    seen[num_seen].xid = rd32(msg + 4);
    seen[num_seen].when = ogs_get_monotonic_time();
    t = opt_find(msg, len, 53, &l);
    seen[num_seen].type = t ? t[0] : 0;
    if (to)
        memcpy(&seen[num_seen].to, to, sizeof(seen[num_seen].to));
    num_seen++;
}

static int count_type(uint8_t type)
{
    int i, n = 0;

    for (i = 0; i < num_seen; i++) {
        if (seen[i].type == type)
            n++;
    }
    return n;
}

static seen_t *last_of(uint8_t type)
{
    int i;

    for (i = num_seen - 1; i >= 0; i--) {
        if (seen[i].type == type)
            return &seen[i];
    }
    return NULL;
}

/* the capture of the way to the servers */
static int capture_send(const ogs_sockaddr_t *to, const uint8_t *msg, size_t len)
{
    seen_add(msg, len, to);
    return OGS_OK;
}

static int release_calls;
static smf_sess_t *released_sess;

static void capture_release(smf_sess_t *sess)
{
    release_calls++;
    released_sess = sess;
}

static void use_capture(void)
{
    smf_dhcp4_ops_t ops;

    memset(&ops, 0, sizeof(ops));
    ops.send = capture_send;
    ops.release_session = capture_release;
    smf_dhcp4_set_ops(&ops);
    release_calls = 0;
    released_sess = NULL;
}

/* ---- the fake DHCPv4 server on a loopback socket --------------------------------------------------------------------------- */

static ogs_sock_t *srv_sock;
static ogs_sockaddr_t srv_from;
static struct {
    bool silent;
    bool rapid; /* a DISCOVER with the Rapid Commit option is answered by a DHCPACK */
    int nak_requests; /* the next requests that are answered by a DHCPNAK */
    uint32_t offer_ip; /* host order */
} srv = { false, false, 0, 0xc0000264u }; /* 192.0.2.100 */

static void srv_service(void)
{
    uint8_t buf[1500], rep[600];
    ogs_sockaddr_t from;
    ssize_t got;
    int l;
    const uint8_t *t;
    size_t n;

    if (!srv_sock)
        return;
    for (;;) {
        memset(&from, 0, sizeof(from));
        got = ogs_recvfrom(srv_sock->fd, buf, sizeof(buf), MSG_DONTWAIT, &from);
        if (got <= 0)
            return;
        seen_add(buf, got, NULL);
        if (srv.silent)
            continue;
        t = opt_find(buf, got, 53, &l);
        if (!t)
            continue;
        if (t[0] == 1) {
            if (srv.rapid && opt_find(buf, got, 80, NULL)) {
                bool saved = reply_opts.rapid_option;

                reply_opts.rapid_option = true;
                n = srv_build(rep, 5, buf, srv.offer_ip);
                reply_opts.rapid_option = saved;
            } else {
                n = srv_build(rep, 2, buf, srv.offer_ip);
            }
        } else if (t[0] == 3) {
            if (srv.nak_requests > 0) {
                srv.nak_requests--;
                n = srv_build(rep, 6, buf, 0);
            } else {
                const uint8_t *ip = opt_find(buf, got, 50, NULL);

                n = srv_build(rep, 5, buf, ip ? rd32(ip) : srv.offer_ip);
            }
        } else {
            continue;
        }
        ogs_sendto(srv_sock->fd, rep, n, 0, &from);
    }
}

static int srv_open(void)
{
    ogs_sockaddr_t *a = NULL;

    if (ogs_getaddrinfo(&a, AF_INET, "127.0.0.1", SERVER_PORT, AI_PASSIVE) != OGS_OK || !a)
        return OGS_ERROR;
    srv_sock = ogs_udp_server(a, NULL);
    ogs_freeaddrinfo(a);
    return srv_sock ? OGS_OK : OGS_ERROR;
}

static void srv_close(void)
{
    if (srv_sock)
        ogs_sock_destroy(srv_sock);
    srv_sock = NULL;
}

/* run the event loop of the client and the fake server until pred() or the time is up */
static void pump(bool (*pred)(void), int ms)
{
    ogs_time_t end = ogs_get_monotonic_time() + ogs_time_from_msec(ms);

    while ((!pred || !pred()) && ogs_get_monotonic_time() < end) {
        srv_service();
        ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(5));
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
    }
}

static int done_calls, done_result;
static smf_sess_t *done_sess;
static void *done_arg_seen;

static void done_cb(smf_sess_t *sess, int result, void *arg)
{
    done_calls++;
    done_result = result;
    done_sess = sess;
    done_arg_seen = arg;
}

static bool is_done(void)
{
    return done_calls > 0;
}

static void done_reset(void)
{
    done_calls = 0;
    done_result = -99;
    done_sess = NULL;
    done_arg_seen = NULL;
}

static void configure(void)
{
    const char *one[] = { "127.0.0.1" };

    smf_dhcp4_reset();
    smf_dhcp4_config_local("127.0.0.1", CLIENT_PORT);
    CHECK(smf_dhcp4_config_dnn("iptv", one, 1, SERVER_PORT, false, 60, 2) == OGS_OK);
    CHECK(smf_dhcp4_config_dnn("bcast", NULL, 0, 0, false, 60, 2) == OGS_OK);
    CHECK(smf_dhcp4_config_dnn("rapid", one, 1, SERVER_PORT, true, 60, 2) == OGS_OK);
    smf_dhcp4_set_second(ogs_time_from_msec(10));
    reply_opts.send_lease = true;
    reply_opts.lease = 3600;
    reply_opts.send_t1 = reply_opts.send_t2 = false;
    reply_opts.rapid_option = false;
    reply_opts.server_id = SERVER_ID;
    srv.silent = false;
    srv.rapid = false;
    srv.nak_requests = 0;
    srv.offer_ip = 0xc0000264u;
    seen_reset();
    done_reset();
}

static void end_all(smf_sess_t *sess)
{
    smf_dhcp4_sess_end(sess);
    smf_dhcp4_set_ops(NULL);
}

/* ---- the tests ------------------------------------------------------------------------------------------------------------------ */

static void test_e71bbbc6b1be_a_pdu_session_takes_its_address_from_dhcpv4_when_its_dnn_has_a_server(void)
{
    smf_sess_t *a, *b, *c, *d, *e;

    configure();
    a = make_session("iptv", OGS_PDU_SESSION_TYPE_IPV4);
    b = make_session("iptv", OGS_PDU_SESSION_TYPE_IPV4V6);
    c = make_session("iptv", OGS_PDU_SESSION_TYPE_IPV6);
    d = make_session("internet", OGS_PDU_SESSION_TYPE_IPV4);
    e = make_session("iptv", OGS_PDU_SESSION_TYPE_IPV4);

    CHECK(smf_dhcp4_sess_wants_address(a));
    CHECK(smf_dhcp4_sess_wants_address(b));
    /* an IPv6 PDU session has no IPv4 address, a DNN without smf.dhcp4 uses the pool of the SMF */
    CHECK(!smf_dhcp4_sess_wants_address(c));
    CHECK(!smf_dhcp4_sess_wants_address(d));
    /* the address that the subscription gives is the address of the PDU session */
    e->session.ue_ip.addr = be32(0x0a2d0007);
    CHECK(!smf_dhcp4_sess_wants_address(e));
    CHECK(smf_dhcp4_dnn_configured("iptv"));
    CHECK(smf_dhcp4_dnn_configured("IPTV"));
    CHECK(!smf_dhcp4_dnn_configured("internet"));
    CHECK(!smf_dhcp4_dnn_configured(NULL));
}

static void test_e71bbbc6b1be_the_dhcpdiscover_is_a_bootrequest_with_the_options_of_rfc_2131(void)
{
    smf_dhcp4_build_t b;
    uint8_t out[400];
    int n, l;
    const uint8_t *o;

    memset(&b, 0, sizeof(b));
    b.type = 1;
    b.xid = 0x11223344;
    b.flags = 0x8000;
    b.chaddr[0] = 0x02;
    b.chaddr[5] = 0x99;
    b.parameter_request_list = true;
    n = smf_dhcp4_build(out, sizeof(out), &b);
    /* at least 300 octets (RFC 1542), the fixed header of 236 octets and the magic cookie */
    CHECK(n >= 300);
    CHECK(out[0] == 1 && out[1] == 1 && out[2] == 6 && out[3] == 0);
    CHECK(out[4] == 0x11 && out[5] == 0x22 && out[6] == 0x33 && out[7] == 0x44);
    CHECK(out[10] == 0x80 && out[11] == 0x00);
    CHECK(rd32(out + 12) == 0 && rd32(out + 16) == 0 && rd32(out + 20) == 0 && rd32(out + 24) == 0);
    CHECK(out[28] == 0x02 && out[33] == 0x99);
    CHECK(memcmp(out + 236, cookie, 4) == 0);
    o = opt_find(out, n, 53, &l);
    CHECK(o && l == 1 && o[0] == 1);
    /* the client identifier is the hardware type and the hardware address */
    o = opt_find(out, n, 61, &l);
    CHECK(o && l == 7 && o[0] == 1 && o[1] == 0x02 && o[6] == 0x99);
    o = opt_find(out, n, 55, &l);
    CHECK(o && l >= 2);
    CHECK(opt_find(out, n, 50, NULL) == NULL);
    CHECK(opt_find(out, n, 54, NULL) == NULL);
    CHECK(opt_find(out, n, 80, NULL) == NULL);

    /* a DHCPREQUEST that selects an offer has the server identifier and the requested address, and ciaddr 0 */
    b.type = 3;
    b.requested_ip = be32(0xc0000264u);
    b.server_id = be32(SERVER_ID);
    b.rapid_commit = true;
    n = smf_dhcp4_build(out, sizeof(out), &b);
    o = opt_find(out, n, 50, &l);
    CHECK(o && l == 4 && rd32(o) == 0xc0000264u);
    o = opt_find(out, n, 54, &l);
    CHECK(o && l == 4 && rd32(o) == SERVER_ID);
    CHECK(opt_find(out, n, 80, &l) != NULL && l == 0);
    CHECK(rd32(out + 12) == 0);

    /* the buffer has to hold the 300 octets */
    CHECK(smf_dhcp4_build(out, 299, &b) == -1);
    CHECK(smf_dhcp4_build(out, 300, &b) == 300);
}

static void test_e71bbbc6b1be_the_dhcp_options_of_a_server_message_are_read_with_their_limits(void)
{
    uint8_t rep[600], req[300];
    smf_dhcp4_msg_t m;
    size_t n;
    smf_dhcp4_build_t b;

    memset(&b, 0, sizeof(b));
    b.type = 1;
    b.xid = 0xa1b2c3d4;
    b.chaddr[0] = 0x02;
    b.chaddr[1] = 7;
    smf_dhcp4_build(req, sizeof(req), &b);
    reply_opts.send_t1 = reply_opts.send_t2 = true;
    reply_opts.t1 = 1800;
    reply_opts.t2 = 3150;
    reply_opts.lease = 3600;
    n = srv_build(rep, 5, req, 0xc0000264u);

    CHECK(smf_dhcp4_parse(rep, n, &m) == OGS_OK);
    CHECK(m.op == 2 && m.type == 5 && m.xid == 0xa1b2c3d4);
    CHECK(m.yiaddr == be32(0xc0000264u));
    CHECK(m.has_server_id && m.server_id == be32(SERVER_ID));
    CHECK(m.has_lease_time && m.lease_time == 3600);
    CHECK(m.has_t1 && m.t1 == 1800 && m.has_t2 && m.t2 == 3150);
    CHECK(m.subnet_mask == be32(0xffffff00u) && m.router == be32(0xc00002feu));
    CHECK(m.num_dns == 2 && m.dns[0] == be32(0xc0000235u) && m.dns[1] == be32(0xc0000236u));
    CHECK(m.mtu == 1400);
    CHECK(strcmp(m.domain, "iptv.example") == 0);
    CHECK(m.chaddr[0] == 0x02 && m.chaddr[1] == 7);

    /* not a DHCP message: too short, wrong magic cookie, an option that runs past the end of the message */
    CHECK(smf_dhcp4_parse(rep, 239, &m) == OGS_ERROR);
    rep[236] ^= 1;
    CHECK(smf_dhcp4_parse(rep, n, &m) == OGS_ERROR);
    rep[236] ^= 1;
    memcpy(rep + 240, "\x35\x01\x05\x33\x09\x01", 6);
    CHECK(smf_dhcp4_parse(rep, 246, &m) == OGS_ERROR);
    CHECK(smf_dhcp4_parse(NULL, 300, &m) == OGS_ERROR);

    /* the options continue in the file field when the option overload says so (the options field of RFC 2131 is overloaded) */
    memset(rep + 240, 0, 40);
    memcpy(rep + 240, "\x35\x01\x05\x34\x01\x01\xff", 7);
    memcpy(rep + 108, "\x33\x04\x00\x00\x02\x58\xff", 7);
    CHECK(smf_dhcp4_parse(rep, 300, &m) == OGS_OK);
    CHECK(m.type == 5 && m.has_lease_time && m.lease_time == 600);
    /* and the same in the sname field */
    memset(rep + 108, 0, 7);
    memcpy(rep + 240, "\x35\x01\x05\x34\x01\x02\xff", 7);
    memcpy(rep + 44, "\x33\x04\x00\x00\x01\x2c\xff", 7);
    CHECK(smf_dhcp4_parse(rep, 300, &m) == OGS_OK);
    CHECK(m.has_lease_time && m.lease_time == 300);
}

static void test_e71bbbc6b1be_discover_offer_request_ack_with_the_configured_server(void)
{
    smf_sess_t *sess;
    seen_t *d, *r;
    const smf_dhcp4_params_t *p;
    const uint8_t *o;
    int l;

    configure();
    sess = make_session("iptv", OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(srv_open() == OGS_OK);
    CHECK(smf_dhcp4_open() == OGS_OK);

    CHECK(smf_dhcp4_acquire(sess, done_cb, (void *)0x77) == OGS_OK);
    pump(is_done, 3000);

    /* DHCPDISCOVER, then DHCPREQUEST: the server saw exactly these two */
    CHECK(num_seen == 2);
    CHECK(count_type(1) == 1 && count_type(3) == 1);
    d = last_of(1);
    r = last_of(3);
    CHECK(d && r);
    if (d && r) {
        /* the DHCPDISCOVER goes unicast to the configured server and asks for the parameters; no Rapid Commit option */
        CHECK(d->buf[0] == 1);
        CHECK(opt_find(d->buf, d->len, 55, NULL) != NULL);
        CHECK(opt_find(d->buf, d->len, 80, NULL) == NULL);
        CHECK(opt_find(d->buf, d->len, 50, NULL) == NULL);
        /* the client of the exchange has one hardware address and the DHCPREQUEST has its transaction id */
        CHECK(r->xid == d->xid);
        CHECK(memcmp(r->buf + 28, d->buf + 28, 6) == 0);
        CHECK((d->buf[28] & 0x03) == 0x02);
        /* the DHCPREQUEST selects the offer of the server: the server identifier and the requested address, ciaddr 0 */
        o = opt_find(r->buf, r->len, 54, &l);
        CHECK(o && l == 4 && rd32(o) == SERVER_ID);
        o = opt_find(r->buf, r->len, 50, &l);
        CHECK(o && l == 4 && rd32(o) == 0xc0000264u);
        CHECK(rd32(r->buf + 12) == 0);
    }

    CHECK(done_calls == 1);
    CHECK(done_result == OGS_OK);
    CHECK(done_sess == sess);
    CHECK(done_arg_seen == (void *)0x77);
    p = smf_dhcp4_get_params(sess);
    CHECK(p != NULL);
    if (p) {
        /* the DHCPACK has the lease time; T1 and T2 are half and 7/8 of it when the server does not give them */
        CHECK(p->addr == be32(0xc0000264u));
        CHECK(p->lease_time == 3600 && p->t1 == 1800 && p->t2 == 3150);
        CHECK(p->subnet_mask == be32(0xffffff00u) && p->router == be32(0xc00002feu));
        CHECK(p->num_dns == 2 && p->dns[0] == be32(0xc0000235u) && p->dns[1] == be32(0xc0000236u));
        CHECK(p->mtu == 1400 && strcmp(p->domain, "iptv.example") == 0);
    }
    end_all(sess);
    smf_dhcp4_close();
    srv_close();
}

static void test_e71bbbc6b1be_without_a_server_address_the_dhcpdiscover_is_a_limited_broadcast(void)
{
    smf_sess_t *sess;
    uint8_t rep[600];
    seen_t *d, *r;
    size_t n;

    configure();
    use_capture();
    sess = make_session("bcast", OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(smf_dhcp4_acquire(sess, done_cb, NULL) == OGS_OK);
    CHECK(num_seen == 1 && seen[0].type == 1);
    d = &seen[0];
    /* 255.255.255.255, port 67 */
    CHECK(d->to.ogs_sa_family == AF_INET);
    CHECK(d->to.sin.sin_addr.s_addr == 0xffffffffu);
    CHECK(ntohs(d->to.sin.sin_port) == 67);
    /* the broadcast flag: the SMF has no address of the DN to be answered at */
    CHECK(d->buf[10] == 0x80);

    /* an offer of any server is taken; the DHCPREQUEST is a broadcast too, with the server identifier, so that the servers whose offers were not taken know */
    n = srv_build(rep, 2, d->buf, 0xc0000264u);
    {
        ogs_sockaddr_t from;

        memset(&from, 0, sizeof(from));
        from.sin.sin_family = AF_INET;
        from.sin.sin_addr.s_addr = be32(0xc0000201u);
        from.sin.sin_port = htons(67);
        CHECK(smf_dhcp4_from_server(rep, n, &from) == OGS_OK);
        r = last_of(3);
        CHECK(r != NULL);
        if (r) {
            const uint8_t *o = opt_find(r->buf, r->len, 54, NULL);

            CHECK(r->to.sin.sin_addr.s_addr == 0xffffffffu);
            CHECK(o && rd32(o) == SERVER_ID);
            n = srv_build(rep, 5, r->buf, 0xc0000264u);
            CHECK(smf_dhcp4_from_server(rep, n, &from) == OGS_OK);
        }
    }
    CHECK(done_calls == 1 && done_result == OGS_OK);
    CHECK(smf_dhcp4_get_params(sess) && smf_dhcp4_get_params(sess)->addr == be32(0xc0000264u));
    end_all(sess);
}

static void test_e71bbbc6b1be_the_first_offer_is_taken_and_the_request_goes_to_that_server(void)
{
    smf_sess_t *sess;
    uint8_t rep[600], rep2[600];
    size_t n, n2;
    ogs_sockaddr_t from1, from2;

    configure();
    use_capture();
    sess = make_session("bcast", OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(smf_dhcp4_acquire(sess, done_cb, NULL) == OGS_OK);
    memset(&from1, 0, sizeof(from1));
    from1.sin.sin_family = AF_INET;
    from1.sin.sin_addr.s_addr = be32(0xc0000201u);
    from1.sin.sin_port = htons(67);
    from2 = from1;
    from2.sin.sin_addr.s_addr = be32(0xc0000202u);

    /* two servers answer the DHCPDISCOVER */
    n = srv_build(rep, 2, seen[0].buf, 0xc0000264u);
    reply_opts.server_id = 0xc0000202u;
    n2 = srv_build(rep2, 2, seen[0].buf, 0xc0000265u);
    reply_opts.server_id = SERVER_ID;
    CHECK(smf_dhcp4_from_server(rep, n, &from1) == OGS_OK);
    smf_dhcp4_from_server(rep2, n2, &from2);
    /* one DHCPREQUEST, for the address and the server of the first offer */
    CHECK(count_type(3) == 1);
    {
        seen_t *r = last_of(3);
        const uint8_t *o;

        CHECK(r != NULL);
        if (r) {
            o = opt_find(r->buf, r->len, 50, NULL);
            CHECK(o && rd32(o) == 0xc0000264u);
            o = opt_find(r->buf, r->len, 54, NULL);
            CHECK(o && rd32(o) == SERVER_ID);
        }
    }
    CHECK(done_calls == 0);
    end_all(sess);
}

static void test_e71bbbc6b1be_rapid_commit_answers_the_dhcpdiscover_with_the_dhcpack(void)
{
    smf_sess_t *sess;
    const uint8_t *o;
    int l;
    uint8_t rep[600];
    size_t n;
    ogs_sockaddr_t from;

    configure();
    CHECK(smf_dhcp4_rapid_commit("rapid"));
    CHECK(!smf_dhcp4_rapid_commit("iptv"));
    srv.rapid = true;
    sess = make_session("rapid", OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(srv_open() == OGS_OK);
    CHECK(smf_dhcp4_open() == OGS_OK);
    CHECK(smf_dhcp4_acquire(sess, done_cb, NULL) == OGS_OK);
    pump(is_done, 3000);

    /* RFC 4039: the DHCPDISCOVER has the Rapid Commit option; the DHCPACK of the server ends the exchange (the messages 2 and 3 are eliminated) */
    CHECK(num_seen == 1 && seen[0].type == 1);
    o = opt_find(seen[0].buf, seen[0].len, 80, &l);
    CHECK(o != NULL && l == 0);
    CHECK(done_calls == 1 && done_result == OGS_OK);
    CHECK(smf_dhcp4_get_params(sess) && smf_dhcp4_get_params(sess)->addr == be32(0xc0000264u));
    end_all(sess);
    smf_dhcp4_close();
    srv_close();

    /* a server that does not support Rapid Commit answers with a DHCPOFFER and the exchange goes on with the DHCPREQUEST */
    configure();
    srv.rapid = false;
    sess = make_session("rapid", OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(srv_open() == OGS_OK);
    CHECK(smf_dhcp4_open() == OGS_OK);
    CHECK(smf_dhcp4_acquire(sess, done_cb, NULL) == OGS_OK);
    pump(is_done, 3000);
    CHECK(count_type(1) == 1 && count_type(3) == 1);
    CHECK(done_calls == 1 && done_result == OGS_OK);
    end_all(sess);
    smf_dhcp4_close();
    srv_close();

    /* a DHCPACK to a DHCPDISCOVER without the Rapid Commit option is no answer; neither is one without the option in it */
    configure();
    use_capture();
    memset(&from, 0, sizeof(from));
    from.sin.sin_family = AF_INET;
    from.sin.sin_addr.s_addr = 0x0100007f;
    from.sin.sin_port = htons(SERVER_PORT);
    sess = make_session("iptv", OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(smf_dhcp4_acquire(sess, done_cb, NULL) == OGS_OK);
    reply_opts.rapid_option = true;
    n = srv_build(rep, 5, seen[0].buf, 0xc0000264u);
    smf_dhcp4_from_server(rep, n, &from);
    CHECK(done_calls == 0);
    end_all(sess);

    configure();
    use_capture();
    sess = make_session("rapid", OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(smf_dhcp4_acquire(sess, done_cb, NULL) == OGS_OK);
    reply_opts.rapid_option = false;
    n = srv_build(rep, 5, seen[0].buf, 0xc0000264u);
    smf_dhcp4_from_server(rep, n, &from);
    CHECK(done_calls == 0);
    end_all(sess);
}

static void test_e71bbbc6b1be_the_dhcpdiscover_is_retransmitted_and_the_acquisition_fails_without_an_answer(void)
{
    smf_sess_t *sess;
    int i;

    configure();
    srv.silent = true;
    sess = make_session("iptv", OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(srv_open() == OGS_OK);
    CHECK(smf_dhcp4_open() == OGS_OK);
    CHECK(smf_dhcp4_acquire(sess, done_cb, NULL) == OGS_OK);
    pump(is_done, 5000);

    /* the first transmission and two retransmissions (retries 2), the same transaction id each time */
    CHECK(count_type(1) == 3);
    for (i = 1; i < num_seen; i++)
        CHECK(seen[i].xid == seen[0].xid);
    CHECK(done_calls == 1 && done_result == OGS_ERROR);
    /* nothing of the acquisition is left */
    CHECK(smf_dhcp4_get_params(sess) == NULL);
    CHECK(sess->dhcp4 == NULL);
    smf_dhcp4_close();
    srv_close();
    smf_dhcp4_set_ops(NULL);
}

static void test_e71bbbc6b1be_messages_of_another_transaction_client_or_server_are_not_heard(void)
{
    smf_sess_t *sess;
    uint8_t rep[600], bad[600];
    size_t n;
    ogs_sockaddr_t from, other;

    configure();
    use_capture();
    sess = make_session("iptv", OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(smf_dhcp4_acquire(sess, done_cb, NULL) == OGS_OK);
    memset(&from, 0, sizeof(from));
    from.sin.sin_family = AF_INET;
    from.sin.sin_addr.s_addr = 0x0100007f; /* 127.0.0.1, the server of the DNN */
    from.sin.sin_port = htons(SERVER_PORT);
    other = from;
    other.sin.sin_addr.s_addr = 0x0200007f; /* 127.0.0.2 */

    n = srv_build(rep, 2, seen[0].buf, 0xc0000264u);
    /* an address that is not a server of the DNN */
    CHECK(smf_dhcp4_from_server(rep, n, &other) == OGS_ERROR);
    /* another transaction */
    memcpy(bad, rep, n);
    bad[7] ^= 0xff;
    CHECK(smf_dhcp4_from_server(bad, n, &from) == OGS_ERROR);
    /* another client hardware address */
    memcpy(bad, rep, n);
    bad[30] ^= 0xff;
    CHECK(smf_dhcp4_from_server(bad, n, &from) == OGS_ERROR);
    /* a BOOTREQUEST is no answer */
    memcpy(bad, rep, n);
    bad[0] = 1;
    CHECK(smf_dhcp4_from_server(bad, n, &from) == OGS_ERROR);
    /* an offer without an address is not taken */
    memcpy(bad, rep, n);
    memset(bad + 16, 0, 4);
    smf_dhcp4_from_server(bad, n, &from);
    CHECK(count_type(3) == 0);
    /* an offer without the server identifier option, and one whose server identifier is 0.0.0.0, neither */
    memcpy(bad, rep, n);
    memcpy(bad + 240, "\x35\x01\x02\xff", 4);
    smf_dhcp4_from_server(bad, n, &from);
    CHECK(count_type(3) == 0);
    {
        uint32_t saved = reply_opts.server_id;

        reply_opts.server_id = 0;
        n = srv_build(bad, 2, seen[0].buf, 0xc0000264u);
        reply_opts.server_id = saved;
        smf_dhcp4_from_server(bad, n, &from);
    }
    CHECK(count_type(3) == 0);
    n = srv_build(rep, 2, seen[0].buf, 0xc0000264u);
    CHECK(done_calls == 0);

    /* the offer of the server is taken */
    n = srv_build(rep, 2, seen[0].buf, 0xc0000264u);
    CHECK(smf_dhcp4_from_server(rep, n, &from) == OGS_OK);
    CHECK(count_type(3) == 1);
    /* a DHCPACK without the lease time is not valid (RFC 2131 table 3) */
    reply_opts.send_lease = false;
    n = srv_build(rep, 5, last_of(3)->buf, 0xc0000264u);
    smf_dhcp4_from_server(rep, n, &from);
    CHECK(done_calls == 0);
    /* a DHCPACK for the address 0.0.0.0 neither */
    reply_opts.send_lease = true;
    n = srv_build(rep, 5, last_of(3)->buf, 0);
    smf_dhcp4_from_server(rep, n, &from);
    CHECK(done_calls == 0);
    n = srv_build(rep, 5, last_of(3)->buf, 0xc0000264u);
    CHECK(smf_dhcp4_from_server(rep, n, &from) == OGS_OK);
    CHECK(done_calls == 1 && done_result == OGS_OK);
    end_all(sess);
}

static void test_e71bbbc6b1be_a_dhcpnak_to_the_dhcprequest_restarts_with_a_new_dhcpdiscover(void)
{
    smf_sess_t *sess;

    configure();
    srv.nak_requests = 1;
    sess = make_session("iptv", OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(srv_open() == OGS_OK);
    CHECK(smf_dhcp4_open() == OGS_OK);
    CHECK(smf_dhcp4_acquire(sess, done_cb, NULL) == OGS_OK);
    pump(is_done, 3000);

    /* DISCOVER, REQUEST (NAK), DISCOVER with a new transaction, REQUEST (ACK) */
    CHECK(count_type(1) == 2 && count_type(3) == 2);
    CHECK(num_seen == 4);
    if (num_seen == 4) {
        CHECK(seen[0].type == 1 && seen[1].type == 3 && seen[2].type == 1 && seen[3].type == 3);
        CHECK(seen[2].xid != seen[0].xid);
        CHECK(seen[3].xid == seen[2].xid);
    }
    CHECK(done_calls == 1 && done_result == OGS_OK);
    end_all(sess);
    smf_dhcp4_close();
    srv_close();

    /* a server that answers every DHCPREQUEST with a DHCPNAK ends the acquisition in an error */
    configure();
    srv.nak_requests = 100;
    sess = make_session("iptv", OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(srv_open() == OGS_OK);
    CHECK(smf_dhcp4_open() == OGS_OK);
    CHECK(smf_dhcp4_acquire(sess, done_cb, NULL) == OGS_OK);
    pump(is_done, 3000);
    CHECK(done_calls == 1 && done_result == OGS_ERROR);
    CHECK(sess->dhcp4 == NULL);
    smf_dhcp4_close();
    srv_close();
    smf_dhcp4_set_ops(NULL);
}

static void test_e71bbbc6b1be_the_end_of_the_session_stops_an_acquisition_in_progress(void)
{
    smf_sess_t *sess;

    configure();
    use_capture();
    sess = make_session("bcast", OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(smf_dhcp4_acquire(sess, done_cb, NULL) == OGS_OK);
    CHECK(sess->dhcp4 != NULL);
    smf_dhcp4_sess_end(sess);
    CHECK(sess->dhcp4 == NULL);
    /* no retransmission, no answer and no call of the end of the acquisition */
    seen_reset();
    {
        ogs_time_t end = ogs_get_monotonic_time() + ogs_time_from_msec(400);

        while (ogs_get_monotonic_time() < end) {
            ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(5));
            ogs_timer_mgr_expire(ogs_app()->timer_mgr);
        }
    }
    CHECK(num_seen == 0);
    CHECK(done_calls == 0);
    /* again, and a second end of the session is harmless */
    smf_dhcp4_sess_end(sess);
    smf_dhcp4_set_ops(NULL);
}

/* ---- the lease --------------------------------------------------------------------------------------------------------------- */

static ogs_sockaddr_t inj_from;

static void inj_init(void)
{
    memset(&inj_from, 0, sizeof(inj_from));
    inj_from.sin.sin_family = AF_INET;
    inj_from.sin.sin_addr.s_addr = 0x0100007f; /* 127.0.0.1, the server of the DNN iptv */
    inj_from.sin.sin_port = htons(SERVER_PORT);
}

static int inject(uint8_t type, const uint8_t *req, uint32_t yiaddr)
{
    uint8_t rep[600];
    size_t n = srv_build(rep, type, req, yiaddr);

    return smf_dhcp4_from_server(rep, n, &inj_from);
}

/* a PDU session of the DNN with a lease of lease seconds (and the options t1 and t2 when not 0), bound by injected messages */
static smf_sess_t *bind_lease(const char *dnn, uint32_t lease, uint32_t t1, uint32_t t2)
{
    smf_sess_t *sess;

    configure();
    smf_dhcp4_set_second(ogs_time_from_msec(10));
    use_capture();
    inj_init();
    reply_opts.lease = lease;
    reply_opts.send_t1 = t1 != 0;
    reply_opts.send_t2 = t2 != 0;
    reply_opts.t1 = t1;
    reply_opts.t2 = t2;
    sess = make_session(dnn, OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(smf_dhcp4_acquire(sess, done_cb, NULL) == OGS_OK);
    CHECK(inject(2, seen[0].buf, 0xc0000264u) == OGS_OK);
    CHECK(inject(5, last_of(3)->buf, 0xc0000264u) == OGS_OK);
    CHECK(done_calls == 1 && done_result == OGS_OK);
    return sess;
}

static bool one_request(void)
{
    return count_type(3) >= 1;
}

static bool two_requests(void)
{
    return count_type(3) >= 2;
}

static bool one_release_of_the_session(void)
{
    return release_calls >= 1;
}

static void test_e71bbbc6b1be_at_t1_the_lease_is_renewed_by_a_unicast_dhcprequest_and_the_dhcpack_restarts_the_timers(void)
{
    smf_sess_t *sess = bind_lease("iptv", 30, 0, 0);
    seen_t *r;
    const smf_dhcp4_params_t *p;
    ogs_time_t acked, again;
    int first_requests;

    /* the lease is 300 ms here; T1 is half of it. Nothing is sent before T1. */
    seen_reset();
    pump(NULL, 60);
    CHECK(num_seen == 0);
    pump(one_request, 2000);
    first_requests = count_type(3);
    CHECK(first_requests == 1);
    r = last_of(3);
    CHECK(r != NULL);
    if (r) {
        /* a DHCPREQUEST in RENEWING (RFC 2131 table 5): ciaddr is the leased address, no requested address, no server identifier */
        CHECK(rd32(r->buf + 12) == 0xc0000264u);
        CHECK(opt_find(r->buf, r->len, 50, NULL) == NULL);
        CHECK(opt_find(r->buf, r->len, 54, NULL) == NULL);
        /* unicast to the server that gave the lease */
        CHECK(r->to.sin.sin_addr.s_addr == 0x0100007f && ntohs(r->to.sin.sin_port) == SERVER_PORT);
        CHECK((r->buf[28] & 0x03) == 0x02);

        /* the DHCPACK confirms the lease and restarts T1 and T2: a new lease of 600 ms, T1 at 300 ms */
        reply_opts.lease = 60;
        CHECK(inject(5, r->buf, 0xc0000264u) == OGS_OK);
        acked = ogs_get_monotonic_time();
        p = smf_dhcp4_get_params(sess);
        CHECK(p != NULL);
        if (p) {
            CHECK(p->addr == be32(0xc0000264u));
            CHECK(p->lease_time == 60 && p->t1 == 30 && p->t2 == 52);
        }
        pump(NULL, 150);
        CHECK(count_type(3) == 1);
        pump(two_requests, 2000);
        again = ogs_get_monotonic_time();
        CHECK(count_type(3) == 2);
        /* the timers run from the DHCPREQUEST: T1 is 300 ms after it; the ACK came right after */
        CHECK(again - acked > ogs_time_from_msec(200));
        CHECK(release_calls == 0);
    }
    end_all(sess);
}

static void test_e71bbbc6b1be_the_lease_of_a_renewal_runs_from_the_dhcprequest_not_from_the_dhcpack(void)
{
    smf_sess_t *sess = bind_lease("iptv", 60, 0, 0);
    seen_t *r;
    ogs_time_t acked;

    /* the lease is 600 ms here: T1 is 300 ms after the DHCPREQUEST of the renewal that the DHCPACK answers */
    seen_reset();
    pump(one_request, 2000);
    r = last_of(3);
    CHECK(r != NULL);
    if (r) {
        pump(NULL, 200);
        CHECK(inject(5, r->buf, 0xc0000264u) == OGS_OK);
        acked = ogs_get_monotonic_time();
        pump(two_requests, 2000);
        CHECK(count_type(3) == 2);
        /* the next DHCPREQUEST is 300 ms after the first one, so 100 ms after the DHCPACK, not 300 ms after it */
        CHECK(seen[1].when - acked < ogs_time_from_msec(200));
    }
    end_all(sess);
}

static void test_e71bbbc6b1be_without_an_answer_the_lease_is_rebound_by_a_broadcast_at_t2_and_a_lost_lease_releases_the_pdu_session(void)
{
    smf_sess_t *sess = bind_lease("bcast", 30, 0, 0);
    int i, unicast = 0, broadcast = 0;

    seen_reset();
    pump(one_release_of_the_session, 3000);
    /* RENEWING: DHCPREQUEST to the server of the lease (the address of its DHCPACK); REBINDING: to any server, a limited broadcast */
    CHECK(count_type(3) >= 2);
    for (i = 0; i < num_seen; i++) {
        if (seen[i].type != 3)
            continue;
        CHECK(rd32(seen[i].buf + 12) == 0xc0000264u);
        CHECK(opt_find(seen[i].buf, seen[i].len, 50, NULL) == NULL);
        CHECK(opt_find(seen[i].buf, seen[i].len, 54, NULL) == NULL);
        if (seen[i].to.sin.sin_addr.s_addr == 0xffffffffu)
            broadcast++;
        else if (seen[i].to.sin.sin_addr.s_addr == 0x0100007f)
            unicast++;
    }
    CHECK(unicast >= 1);
    CHECK(broadcast >= 1);
    /* the first is the unicast one, the broadcast ones come after it */
    {
        int first_broadcast = -1, last_unicast = -1;

        for (i = 0; i < num_seen; i++) {
            if (seen[i].type != 3)
                continue;
            if (seen[i].to.sin.sin_addr.s_addr == 0xffffffffu && first_broadcast < 0)
                first_broadcast = i;
            else if (seen[i].to.sin.sin_addr.s_addr == 0x0100007f)
                last_unicast = i;
        }
        CHECK(first_broadcast > last_unicast);
    }
    /* the lease ran out: the PDU session is released (once) and nothing of the lease is left; no DHCPRELEASE of a lost lease */
    CHECK(release_calls == 1);
    CHECK(released_sess == sess);
    CHECK(smf_dhcp4_get_params(sess) == NULL);
    CHECK(sess->dhcp4 == NULL);
    CHECK(count_type(7) == 0);
    pump(NULL, 200);
    CHECK(release_calls == 1);
    CHECK(done_calls == 1);
    smf_dhcp4_set_ops(NULL);
}

static void test_e71bbbc6b1be_the_rebinding_request_goes_to_every_configured_server(void)
{
    smf_sess_t *sess;
    const char *two[] = { "127.0.0.1", "127.0.0.3" };
    int i, to_second = 0, to_first = 0;

    configure();
    CHECK(smf_dhcp4_config_dnn("iptv", two, 2, SERVER_PORT, false, 60, 2) == OGS_OK);
    smf_dhcp4_set_second(ogs_time_from_msec(10));
    use_capture();
    inj_init();
    sess = make_session("iptv", OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(smf_dhcp4_acquire(sess, done_cb, NULL) == OGS_OK);
    /* the DHCPDISCOVER goes to both servers */
    CHECK(num_seen == 2 && seen[0].type == 1 && seen[1].type == 1);
    CHECK(seen[0].to.sin.sin_addr.s_addr == 0x0100007f && seen[1].to.sin.sin_addr.s_addr == 0x0300007f);
    CHECK(inject(2, seen[0].buf, 0xc0000264u) == OGS_OK);
    /* the DHCPREQUEST goes to the server that offered */
    CHECK(count_type(3) == 1 && last_of(3)->to.sin.sin_addr.s_addr == 0x0100007f);
    reply_opts.lease = 30;
    CHECK(inject(5, last_of(3)->buf, 0xc0000264u) == OGS_OK);
    seen_reset();
    pump(one_release_of_the_session, 3000);
    for (i = 0; i < num_seen; i++) {
        if (seen[i].type != 3)
            continue;
        if (seen[i].to.sin.sin_addr.s_addr == 0x0300007f)
            to_second++;
        if (seen[i].to.sin.sin_addr.s_addr == 0x0100007f)
            to_first++;
    }
    /* RENEWING: the first only; REBINDING: both */
    CHECK(to_second == 1);
    CHECK(to_first == 2);
    CHECK(release_calls == 1);
    smf_dhcp4_set_ops(NULL);
}

static void test_e71bbbc6b1be_the_dhcprequest_of_the_renewal_is_retransmitted_after_half_the_remaining_time(void)
{
    smf_sess_t *sess;
    int i, n = 0;
    ogs_time_t t[16];

    configure();
    use_capture();
    inj_init();
    /* a second of 2 ms: the lease is 1.2 s, T1 at 0.6 s, T2 at 1.05 s; the minimum of 60 s of RFC 2131 is 120 ms */
    smf_dhcp4_set_second(ogs_time_from_msec(2));
    reply_opts.lease = 600;
    sess = make_session("iptv", OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(smf_dhcp4_acquire(sess, done_cb, NULL) == OGS_OK);
    CHECK(inject(2, seen[0].buf, 0xc0000264u) == OGS_OK);
    CHECK(inject(5, last_of(3)->buf, 0xc0000264u) == OGS_OK);
    seen_reset();
    pump(one_release_of_the_session, 4000);
    for (i = 0; i < num_seen && n < 16; i++) {
        if (seen[i].type == 3 && seen[i].to.sin.sin_addr.s_addr == 0x0100007f)
            t[n++] = seen[i].when;
    }
    /* in RENEWING: at T1 (600 ms), then after half of the remaining 450 ms (225 ms), then after the minimum (120 ms) */
    CHECK(n >= 3);
    if (n >= 3) {
        CHECK(t[1] - t[0] > ogs_time_from_msec(150));
        CHECK(t[2] - t[1] < t[1] - t[0]);
        CHECK(t[2] - t[1] >= ogs_time_from_msec(90));
    }
    CHECK(release_calls == 1);
    smf_dhcp4_set_ops(NULL);
}

static void test_e71bbbc6b1be_a_dhcpnak_to_the_renewal_releases_the_pdu_session(void)
{
    smf_sess_t *sess = bind_lease("iptv", 30, 0, 0);
    seen_t *r;

    seen_reset();
    pump(one_request, 2000);
    r = last_of(3);
    CHECK(r != NULL);
    if (r) {
        CHECK(release_calls == 0);
        CHECK(inject(6, r->buf, 0) == OGS_OK);
        CHECK(release_calls == 1);
        CHECK(released_sess == sess);
        CHECK(smf_dhcp4_get_params(sess) == NULL);
        CHECK(sess->dhcp4 == NULL);
        /* the lease is gone, no further message of it */
        seen_reset();
        pump(NULL, 400);
        CHECK(num_seen == 0);
        CHECK(release_calls == 1);
    }
    smf_dhcp4_set_ops(NULL);
}

static void test_e71bbbc6b1be_another_address_in_the_dhcpack_of_the_renewal_releases_the_pdu_session(void)
{
    smf_sess_t *sess = bind_lease("iptv", 30, 0, 0);
    seen_t *r, *rel;

    seen_reset();
    pump(one_request, 2000);
    r = last_of(3);
    CHECK(r != NULL);
    if (r) {
        CHECK(inject(5, r->buf, 0xc0000265u) == OGS_OK);
        CHECK(release_calls == 1);
        CHECK(released_sess == sess);
        CHECK(smf_dhcp4_get_params(sess) == NULL);
        /* the address that the server just committed is given back */
        rel = last_of(7);
        CHECK(rel != NULL);
        if (rel)
            CHECK(rd32(rel->buf + 12) == 0xc0000265u);
    }
    smf_dhcp4_set_ops(NULL);
}

static void test_e71bbbc6b1be_at_the_end_of_the_pdu_session_the_address_is_given_back_by_a_dhcprelease(void)
{
    smf_sess_t *sess = bind_lease("iptv", 3000, 0, 0);
    seen_t *rel;
    const uint8_t *o;
    int l;

    seen_reset();
    smf_dhcp4_sess_end(sess);
    CHECK(sess->dhcp4 == NULL);
    CHECK(count_type(7) == 1);
    rel = last_of(7);
    CHECK(rel != NULL);
    if (rel) {
        /* RFC 2131 clause 4.4.6: unicast to the server, ciaddr is the address, the server identifier is given */
        CHECK(rel->buf[0] == 1);
        CHECK(rd32(rel->buf + 12) == 0xc0000264u);
        o = opt_find(rel->buf, rel->len, 54, &l);
        CHECK(o && l == 4 && rd32(o) == SERVER_ID);
        CHECK(opt_find(rel->buf, rel->len, 50, NULL) == NULL);
        CHECK(rel->to.sin.sin_addr.s_addr == 0x0100007f && ntohs(rel->to.sin.sin_port) == SERVER_PORT);
    }
    /* the end of a session without a lease sends nothing; neither does the second end of the same session */
    smf_dhcp4_sess_end(sess);
    CHECK(count_type(7) == 1);
    /* the timers of the lease are gone */
    seen_reset();
    pump(NULL, 100);
    CHECK(num_seen == 0);
    CHECK(release_calls == 0);
    smf_dhcp4_set_ops(NULL);
}

static void test_e71bbbc6b1be_a_lease_without_end_has_no_timers(void)
{
    smf_sess_t *sess = bind_lease("iptv", 0xffffffffu, 0, 0);
    const smf_dhcp4_params_t *p = smf_dhcp4_get_params(sess);

    CHECK(p != NULL && p->lease_time == 0xffffffffu);
    seen_reset();
    pump(NULL, 500);
    CHECK(num_seen == 0);
    CHECK(release_calls == 0);
    CHECK(smf_dhcp4_get_params(sess) != NULL);
    end_all(sess);
}

static void test_e71bbbc6b1be_t1_and_t2_of_the_server_are_used_when_they_fit_the_lease_else_the_defaults(void)
{
    smf_sess_t *sess;
    const smf_dhcp4_params_t *p;

    sess = bind_lease("iptv", 100, 10, 20);
    p = smf_dhcp4_get_params(sess);
    CHECK(p && p->lease_time == 100 && p->t1 == 10 && p->t2 == 20);
    end_all(sess);

    /* T1 after T2, or T2 after the end of the lease: the defaults of RFC 2131 (1/2 and 7/8) */
    sess = bind_lease("iptv", 100, 30, 20);
    p = smf_dhcp4_get_params(sess);
    CHECK(p && p->t1 == 50 && p->t2 == 87);
    end_all(sess);
    sess = bind_lease("iptv", 100, 10, 100);
    p = smf_dhcp4_get_params(sess);
    CHECK(p && p->t1 == 50 && p->t2 == 87);
    end_all(sess);
    sess = bind_lease("iptv", 100, 0, 0);
    p = smf_dhcp4_get_params(sess);
    CHECK(p && p->t1 == 50 && p->t2 == 87);
    end_all(sess);
}

static bool three_requests(void)
{
    return count_type(3) >= 3;
}

static bool one_dhcprelease(void)
{
    return count_type(7) >= 1;
}

static void test_e71bbbc6b1be_the_lease_lives_through_renewals_with_the_server_and_is_given_back_at_the_end(void)
{
    smf_sess_t *sess;
    int i;

    configure();
    smf_dhcp4_set_second(ogs_time_from_msec(10));
    reply_opts.lease = 30;
    sess = make_session("iptv", OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(srv_open() == OGS_OK);
    CHECK(smf_dhcp4_open() == OGS_OK);
    CHECK(smf_dhcp4_acquire(sess, done_cb, NULL) == OGS_OK);
    pump(three_requests, 4000);

    /* DISCOVER, REQUEST, then DHCPREQUEST of a renewal after each ACK: the lease is still the same, the PDU session is not released */
    CHECK(num_seen >= 4 && seen[0].type == 1 && seen[1].type == 3);
    CHECK(rd32(seen[1].buf + 12) == 0);
    for (i = 2; i < num_seen; i++) {
        CHECK(seen[i].type == 3);
        CHECK(rd32(seen[i].buf + 12) == 0xc0000264u);
        CHECK(seen[i].xid != seen[1].xid);
    }
    CHECK(done_calls == 1 && done_result == OGS_OK);
    CHECK(smf_dhcp4_get_params(sess) != NULL && smf_dhcp4_get_params(sess)->addr == be32(0xc0000264u));
    CHECK(smf_dhcp4_get_params(sess)->lease_time == 30);

    smf_dhcp4_sess_end(sess);
    pump(one_dhcprelease, 2000);
    CHECK(count_type(7) == 1);
    {
        seen_t *rel = last_of(7);

        CHECK(rel && rd32(rel->buf + 12) == 0xc0000264u);
    }
    smf_dhcp4_close();
    srv_close();
    smf_dhcp4_set_ops(NULL);
}

/* ---- the PDU session establishment ------------------------------------------------------------------------------------------- */

/* the way to the AMF: counted, with the stand-ins of the stream of the request */
static int discover_calls, error_calls, error_status;
static bool error_had_n1, stream_alive = true;
static OpenAPI_service_name_e discover_service;
static ogs_sbi_stream_t *discover_stream;
static ogs_sbi_stream_t *const fake_stream = (ogs_sbi_stream_t *)0x1000;

int __wrap_smf_sbi_discover_and_send(
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(smf_sess_t *sess, void *data),
        smf_sess_t *sess, ogs_sbi_stream_t *stream, int state, void *data);
void __wrap_smf_sbi_send_sm_context_create_error(
        ogs_sbi_stream_t *stream, int status, ogs_sbi_app_errno_e err, const char *title, const char *detail,
        ogs_pkbuf_t *n1smbuf);
ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);

int __wrap_smf_sbi_discover_and_send(
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(smf_sess_t *sess, void *data),
        smf_sess_t *sess, ogs_sbi_stream_t *stream, int state, void *data)
{
    discover_calls++;
    discover_service = service_name;
    discover_stream = stream;
    return OGS_OK;
}

void __wrap_smf_sbi_send_sm_context_create_error(
        ogs_sbi_stream_t *stream, int status, ogs_sbi_app_errno_e err, const char *title, const char *detail,
        ogs_pkbuf_t *n1smbuf)
{
    error_calls++;
    error_status = status;
    error_had_n1 = n1smbuf != NULL;
    if (n1smbuf)
        ogs_pkbuf_free(n1smbuf);
}

ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream)
{
    return OGS_MIN_POOL_ID;
}

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    return stream_alive ? (void *)fake_stream : NULL;
}

static void sbi_reset(void)
{
    discover_calls = error_calls = error_status = 0;
    error_had_n1 = false;
    stream_alive = true;
    discover_stream = NULL;
    discover_service = 0;
}

/* The answer of the UDM: the SM data of the DNN, the PDU session type IPv4, SSC mode 1 */
static ogs_sbi_message_t *sm_data_of(const char *dnn)
{
    static ogs_sbi_message_t msg;
    OpenAPI_session_management_subscription_data_t *data;
    OpenAPI_dnn_configuration_t *conf;
    OpenAPI_list_t *allowed_types = OpenAPI_list_create(), *allowed_ssc = OpenAPI_list_create();

    memset(&msg, 0, sizeof(msg));
    data = ogs_calloc(1, sizeof(*data));
    conf = ogs_calloc(1, sizeof(*conf));
    OpenAPI_list_add(allowed_types, (void *)(uintptr_t)OpenAPI_pdu_session_type_IPV4);
    OpenAPI_list_add(allowed_ssc, (void *)(uintptr_t)OpenAPI_ssc_mode_SSC_MODE_1);
    conf->pdu_session_types = OpenAPI_pdu_session_types_create(OpenAPI_pdu_session_type_IPV4, allowed_types);
    conf->ssc_modes = OpenAPI_ssc_modes_create(OpenAPI_ssc_mode_SSC_MODE_1, allowed_ssc);
    conf->session_ambr = OpenAPI_ambr_create(ogs_strdup("1 Gbps"), ogs_strdup("1 Gbps"));
    data->dnn_configurations = OpenAPI_list_create();
    OpenAPI_list_add(data->dnn_configurations, OpenAPI_map_create(ogs_strdup(dnn), conf));
    msg.SessionManagementSubscriptionDataList = OpenAPI_list_create();
    OpenAPI_list_add(msg.SessionManagementSubscriptionDataList, data);
    return &msg;
}

static smf_sess_t *new_sess_without_dnn(void)
{
    char supi[32];
    smf_ue_t *ue;
    smf_sess_t *sess;

    snprintf(supi, sizeof(supi), "imsi-00101%010d", ++ue_counter);
    ue = smf_ue_add_by_supi(supi);
    ogs_assert(ue);
    sess = smf_sess_add_by_psi(ue, 5);
    ogs_assert(sess);
    return sess;
}

/* the ePCO of the UE: Configuration protocol 0, a request for the DNS server IPv4 address (000Dh) and the IPv4 link MTU (0010h) */
static const uint8_t epco_request[] = { 0x80, 0x00, 0x0d, 0x00, 0x00, 0x10, 0x00 };

static uint16_t get_mtu(const void *p)
{
    const uint8_t *b = p;

    return (uint16_t)((b[0] << 8) | b[1]);
}

/* The PDU Session Establishment Accept that the SMF builds for the PDU session: the PDU address and the extended protocol
 * configuration options, read back with the decoder of the NAS messages */
static void check_accept(smf_sess_t *sess, uint32_t addr_host, uint32_t dns0_host, uint16_t mtu)
{
    ogs_pkbuf_t *pkbuf;
    ogs_nas_5gs_message_t message;
    ogs_pco_t pco;
    int i, dns = 0, mtus = 0;
    uint32_t a;

    sess->session.ssc_mode = 1;
    sess->s_nssai.sst = 1;
    sess->pti = 3;
    sess->session.ambr.uplink = sess->session.ambr.downlink = 1000000;
    sess->nas.ue_epco.buffer = ogs_malloc(sizeof(epco_request));
    memcpy(sess->nas.ue_epco.buffer, epco_request, sizeof(epco_request));
    sess->nas.ue_epco.length = sizeof(epco_request);
    CHECK(smf_qos_flow_add(sess) != NULL);

    pkbuf = gsm_build_pdu_session_establishment_accept(sess);
    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return;
    memset(&message, 0, sizeof(message));
    CHECK(ogs_nas_5gsm_decode(&message, pkbuf) == OGS_OK);
    {
        ogs_nas_5gsm_message_t *gsm = &message.gsm;
        ogs_nas_pdu_address_t *pa = &gsm->pdu_session_establishment_accept.pdu_address;

        CHECK(gsm->h.message_type == OGS_NAS_5GS_PDU_SESSION_ESTABLISHMENT_ACCEPT);
        CHECK(pa->pdn_type == OGS_PDU_SESSION_TYPE_IPV4 && pa->addr == be32(addr_host));
        pco.num_of_id = 0;
        CHECK(gsm->pdu_session_establishment_accept.extended_protocol_configuration_options.length > 0);
        CHECK(ogs_pco_parse(&pco, gsm->pdu_session_establishment_accept.extended_protocol_configuration_options.buffer,
                    gsm->pdu_session_establishment_accept.extended_protocol_configuration_options.length) > 0);
        for (i = 0; i < pco.num_of_id; i++) {
            if (pco.ids[i].id == OGS_PCO_ID_DNS_SERVER_IPV4_ADDRESS_REQUEST) {
                memcpy(&a, pco.ids[i].data, 4);
                if (dns == 0)
                    CHECK(a == be32(dns0_host));
                dns++;
            } else if (pco.ids[i].id == OGS_PCO_ID_IPV4_LINK_MTU_REQUEST) {
                CHECK(pco.ids[i].len == 2 && get_mtu(pco.ids[i].data) == mtu);
                mtus++;
            }
        }
        CHECK(dns >= 1);
        CHECK(mtus == (mtu ? 1 : 0));
    }
    ogs_pkbuf_free(pkbuf);
}

static bool one_discover_call(void)
{
    return discover_calls >= 1 || error_calls >= 1;
}

static void test_e71bbbc6b1be_the_dhcpv4_servers_of_a_dnn_are_read_from_the_configuration(void)
{
    smf_dhcp4_config_info_t i;

    CHECK(smf_dhcp4_get_config("yamldnn", &i) == OGS_OK);
    CHECK(i.num_servers == 2 && i.servers[0] == 0x0100007f && i.servers[1] == 0x0300007f);
    CHECK(i.port == 54767 && i.rapid_commit && i.retransmit_ms == 250 && i.retries == 4);
    CHECK(strcmp(i.local, "127.0.0.1") == 0 && i.local_port == 54768);
    /* no server: the DHCPDISCOVER is a broadcast; the defaults are the port 67, no Rapid Commit, 1 s and 2 retransmissions */
    CHECK(smf_dhcp4_get_config("yamlbroadcast", &i) == OGS_OK);
    CHECK(i.num_servers == 0 && i.port == 67 && !i.rapid_commit && i.retransmit_ms == 1000 && i.retries == 2);
    /* one server as a scalar */
    CHECK(smf_dhcp4_get_config("yamlone", &i) == OGS_OK);
    CHECK(i.num_servers == 1 && i.servers[0] == 0x0500007f);
    CHECK(smf_dhcp4_get_config("internet", &i) == OGS_ERROR);
    CHECK(smf_dhcp4_sess_wants_address(make_session("yamlone", OGS_PDU_SESSION_TYPE_IPV4)));
}

static void test_e71bbbc6b1be_the_pdu_session_establishment_waits_for_the_address_of_the_dhcpv4_server(void)
{
    smf_sess_t *sess;
    ogs_sbi_message_t *msg;

    configure();
    use_capture();
    inj_init();
    sbi_reset();
    sess = new_sess_without_dnn();
    msg = sm_data_of("iptv");
    CHECK(smf_nudm_sdm_handle_get(sess, fake_stream, msg) == true);

    /* the DHCPDISCOVER is sent, the establishment waits: the subscription to the SM data goes to the UDM later */
    CHECK(sess->session.session_type == OGS_PDU_SESSION_TYPE_IPV4);
    CHECK(count_type(1) == 1);
    CHECK(discover_calls == 0 && error_calls == 0);
    CHECK(sess->ipv4 == NULL);
    CHECK(inject(2, seen[0].buf, 0xc0000264u) == OGS_OK);
    CHECK(discover_calls == 0);
    CHECK(inject(5, last_of(3)->buf, 0xc0000264u) == OGS_OK);

    /* the address of the lease is the address of the PDU session, and the establishment goes on */
    CHECK(error_calls == 0);
    CHECK(discover_calls == 1 && discover_service == OpenAPI_service_name_nudm_sdm && discover_stream == fake_stream);
    CHECK(sess->ipv4 != NULL);
    if (sess->ipv4) {
        CHECK(sess->ipv4->addr[0] == be32(0xc0000264u));
        CHECK(sess->ipv4->static_ip);
        CHECK(sess->paa.addr == be32(0xc0000264u));
        CHECK(sess->paa.session_type == OGS_PDU_SESSION_TYPE_IPV4);
    }
    CHECK(sess->dhcp4 != NULL);

    /* the PDU Session Establishment Accept has the address and the DNS server and the MTU of the DHCPACK for the UE */
    check_accept(sess, 0xc0000264u, 0xc0000235u, 1400);

    /* the PDU session ends: the address goes back to the server */
    seen_reset();
    smf_sess_remove(sess);
    CHECK(count_type(7) == 1);
    CHECK(last_of(7) && rd32(last_of(7)->buf + 12) == 0xc0000264u);
    smf_dhcp4_set_ops(NULL);
}

static void test_e71bbbc6b1be_the_pdu_session_is_rejected_when_the_dhcpv4_server_gives_no_address(void)
{
    smf_sess_t *sess;
    ogs_sbi_message_t *msg;

    configure();
    sbi_reset();
    srv.silent = true;
    CHECK(srv_open() == OGS_OK);
    CHECK(smf_dhcp4_open() == OGS_OK);
    sess = new_sess_without_dnn();
    msg = sm_data_of("iptv");
    CHECK(smf_nudm_sdm_handle_get(sess, fake_stream, msg) == true);
    pump(one_discover_call, 5000);

    /* no DHCPOFFER: the PDU Session Establishment Reject, no insufficient resources, nothing sent to the UDM */
    CHECK(error_calls == 1);
    CHECK(error_status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(error_had_n1);
    CHECK(discover_calls == 0);
    CHECK(sess->ipv4 == NULL);
    CHECK(OGS_FSM_STATE(&sess->sm) == (ogs_fsm_handler_t)smf_gsm_state_exception);
    smf_dhcp4_close();
    srv_close();
    smf_dhcp4_set_ops(NULL);
    smf_sess_remove(sess);
}

static void test_e71bbbc6b1be_a_dnn_without_dhcpv4_servers_and_a_static_address_keep_their_way_to_the_address(void)
{
    smf_sess_t *sess;
    ogs_sbi_message_t *msg;

    configure();
    use_capture();
    sbi_reset();
    /* the DNN has no entry in smf.dhcp4: the pool of the SMF, no DHCPDISCOVER */
    sess = new_sess_without_dnn();
    msg = sm_data_of("internet");
    CHECK(smf_nudm_sdm_handle_get(sess, fake_stream, msg) == true);
    CHECK(num_seen == 0);
    CHECK(discover_calls == 1 && error_calls == 0);
    CHECK(sess->ipv4 != NULL && !sess->ipv4->static_ip);
    CHECK(sess->dhcp4 == NULL);
    smf_sess_remove(sess);

    /* an address of the subscription is the address of the PDU session, though the DNN has a DHCPv4 server */
    sbi_reset();
    sess = new_sess_without_dnn();
    sess->session.ue_ip.addr = be32(0xc0000232u); /* 192.0.2.50 */
    msg = sm_data_of("iptv");
    CHECK(smf_nudm_sdm_handle_get(sess, fake_stream, msg) == true);
    CHECK(num_seen == 0);
    CHECK(discover_calls == 1 && error_calls == 0);
    CHECK(sess->ipv4 != NULL && sess->ipv4->addr[0] == be32(0xc0000232u));
    CHECK(sess->dhcp4 == NULL);
    smf_sess_remove(sess);
    smf_dhcp4_set_ops(NULL);
}

static void test_e71bbbc6b1be_when_the_request_of_the_amf_is_gone_the_lease_is_given_back(void)
{
    smf_sess_t *sess;
    ogs_sbi_message_t *msg;

    configure();
    use_capture();
    inj_init();
    sbi_reset();
    sess = new_sess_without_dnn();
    msg = sm_data_of("iptv");
    CHECK(smf_nudm_sdm_handle_get(sess, fake_stream, msg) == true);
    CHECK(inject(2, seen[0].buf, 0xc0000264u) == OGS_OK);
    stream_alive = false;
    CHECK(inject(5, last_of(3)->buf, 0xc0000264u) == OGS_OK);
    CHECK(count_type(7) == 1);
    CHECK(sess->dhcp4 == NULL);
    CHECK(discover_calls == 0 && error_calls == 0);
    CHECK(sess->ipv4 == NULL);
    smf_sess_remove(sess);
    smf_dhcp4_set_ops(NULL);
}


static void test_e71bbbc6b1be_the_dns_servers_and_the_mtu_of_the_dhcpv4_server_go_to_the_ue(void)
{
    smf_sess_t *sess = bind_lease("iptv", 3000, 0, 0);
    uint8_t out[OGS_MAX_PCO_LEN], plain[OGS_MAX_PCO_LEN];
    int n, n_plain;
    ogs_pco_t pco, pco_plain;
    int i, dns = 0, mtus = 0;
    uint32_t addrs[2] = { 0, 0 };

    /* the configuration of the SMF (smf.dns 8.8.8.8, no mtu) is what a PDU session without a lease gets */
    n_plain = smf_pco_build(plain, (uint8_t *)epco_request, sizeof(epco_request));
    CHECK(n_plain > 0);
    CHECK(ogs_pco_parse(&pco_plain, plain, n_plain) == n_plain);
    for (i = 0; i < pco_plain.num_of_id; i++) {
        if (pco_plain.ids[i].id == OGS_PCO_ID_DNS_SERVER_IPV4_ADDRESS_REQUEST) {
            uint32_t a;

            CHECK(pco_plain.ids[i].len == 4);
            memcpy(&a, pco_plain.ids[i].data, 4);
            CHECK(a == be32(0x08080808u));
        }
        CHECK(pco_plain.ids[i].id != OGS_PCO_ID_IPV4_LINK_MTU_REQUEST);
    }

    /* with the lease: the DNS servers and the MTU of the DHCPACK */
    n = smf_pco_build_sess(sess, out, (uint8_t *)epco_request, sizeof(epco_request));
    CHECK(n > 0);
    CHECK(ogs_pco_parse(&pco, out, n) == n);
    for (i = 0; i < pco.num_of_id; i++) {
        if (pco.ids[i].id == OGS_PCO_ID_DNS_SERVER_IPV4_ADDRESS_REQUEST) {
            CHECK(pco.ids[i].len == 4);
            if (dns < 2)
                memcpy(&addrs[dns], pco.ids[i].data, 4);
            dns++;
        } else if (pco.ids[i].id == OGS_PCO_ID_IPV4_LINK_MTU_REQUEST) {
            CHECK(pco.ids[i].len == 2);
            CHECK(((const uint8_t *)pco.ids[i].data)[0] == 0x05 && ((const uint8_t *)pco.ids[i].data)[1] == 0x78);
            mtus++;
        }
    }
    CHECK(dns == 2);
    CHECK(addrs[0] == be32(0xc0000235u) && addrs[1] == be32(0xc0000236u));
    CHECK(mtus == 1);
    end_all(sess);

    /* a PDU session without a lease has the parameters of the configuration */
    sess = make_session("internet", OGS_PDU_SESSION_TYPE_IPV4);
    n = smf_pco_build_sess(sess, out, (uint8_t *)epco_request, sizeof(epco_request));
    CHECK(n == n_plain && memcmp(out, plain, n) == 0);
}

int main(int argc, const char *argv[])
{
    (void)argc;
    (void)argv;
    ogs_core_initialize();
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "cannot set up the SMF context\n");
        return 2;
    }

    test_e71bbbc6b1be_the_dhcpv4_servers_of_a_dnn_are_read_from_the_configuration();
    test_e71bbbc6b1be_a_pdu_session_takes_its_address_from_dhcpv4_when_its_dnn_has_a_server();
    test_e71bbbc6b1be_the_dhcpdiscover_is_a_bootrequest_with_the_options_of_rfc_2131();
    test_e71bbbc6b1be_the_dhcp_options_of_a_server_message_are_read_with_their_limits();
    test_e71bbbc6b1be_discover_offer_request_ack_with_the_configured_server();
    test_e71bbbc6b1be_without_a_server_address_the_dhcpdiscover_is_a_limited_broadcast();
    test_e71bbbc6b1be_the_first_offer_is_taken_and_the_request_goes_to_that_server();
    test_e71bbbc6b1be_rapid_commit_answers_the_dhcpdiscover_with_the_dhcpack();
    test_e71bbbc6b1be_the_dhcpdiscover_is_retransmitted_and_the_acquisition_fails_without_an_answer();
    test_e71bbbc6b1be_messages_of_another_transaction_client_or_server_are_not_heard();
    test_e71bbbc6b1be_a_dhcpnak_to_the_dhcprequest_restarts_with_a_new_dhcpdiscover();
    test_e71bbbc6b1be_the_end_of_the_session_stops_an_acquisition_in_progress();
    test_e71bbbc6b1be_at_t1_the_lease_is_renewed_by_a_unicast_dhcprequest_and_the_dhcpack_restarts_the_timers();
    test_e71bbbc6b1be_the_lease_of_a_renewal_runs_from_the_dhcprequest_not_from_the_dhcpack();
    test_e71bbbc6b1be_without_an_answer_the_lease_is_rebound_by_a_broadcast_at_t2_and_a_lost_lease_releases_the_pdu_session();
    test_e71bbbc6b1be_the_rebinding_request_goes_to_every_configured_server();
    test_e71bbbc6b1be_the_dhcprequest_of_the_renewal_is_retransmitted_after_half_the_remaining_time();
    test_e71bbbc6b1be_a_dhcpnak_to_the_renewal_releases_the_pdu_session();
    test_e71bbbc6b1be_another_address_in_the_dhcpack_of_the_renewal_releases_the_pdu_session();
    test_e71bbbc6b1be_at_the_end_of_the_pdu_session_the_address_is_given_back_by_a_dhcprelease();
    test_e71bbbc6b1be_a_lease_without_end_has_no_timers();
    test_e71bbbc6b1be_t1_and_t2_of_the_server_are_used_when_they_fit_the_lease_else_the_defaults();
    test_e71bbbc6b1be_the_lease_lives_through_renewals_with_the_server_and_is_given_back_at_the_end();
    test_e71bbbc6b1be_the_pdu_session_establishment_waits_for_the_address_of_the_dhcpv4_server();
    test_e71bbbc6b1be_the_pdu_session_is_rejected_when_the_dhcpv4_server_gives_no_address();
    test_e71bbbc6b1be_a_dnn_without_dhcpv4_servers_and_a_static_address_keep_their_way_to_the_address();
    test_e71bbbc6b1be_when_the_request_of_the_amf_is_gone_the_lease_is_given_back();
    test_e71bbbc6b1be_the_dns_servers_and_the_mtu_of_the_dhcpv4_server_go_to_the_ue();

    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
