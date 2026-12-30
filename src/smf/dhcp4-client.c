/*
 * DHCPv4 client function of the SMF, TS 29.561 V19.7.0 clause 10.2.2.
 *
 * TS 29.561 V19.7.0 clause 10.2.2: “The request for IPv4 address and/or configuration parameters from the UE may trigger the SMF or SMF+PGW-C acting as a DHCPv4 client to request the IPv4 address and/or configuration parameters from an external DHCPv4 server and deliver them to the UE.”
 * TS 29.561 V19.7.0 clause 10.2.2: “The DHCPv4 functions in the SMF or SMF+PGW-C, the UE and the external DHCPv4 server shall be compliant to IETF RFC 2131 [18], IETF RFC 1542 [19] and IETF RFC 4039 [20].”
 *
 * The SMF is the client of RFC 2131 for each PDU session: DHCPDISCOVER, DHCPOFFER, DHCPREQUEST, DHCPACK (with the Rapid Commit
 * option of RFC 4039 the DHCPDISCOVER is answered by the DHCPACK), then the lease with its timers T1 and T2.
 */

#include "dhcp4-client.h"
#include "local-path.h"

static const uint8_t magic_cookie[4] = { 99, 130, 83, 99 };

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = v >> 8;
    p[1] = v & 0xff;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24;
    p[1] = (v >> 16) & 0xff;
    p[2] = (v >> 8) & 0xff;
    p[3] = v & 0xff;
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t get32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The message of RFC 2131                                                                                          */
/* ------------------------------------------------------------------------------------------------------------------ */

static size_t add_option(uint8_t *out, size_t n, uint8_t code, const uint8_t *data, uint8_t len)
{
    out[n++] = code;
    out[n++] = len;
    if (len) {
        memcpy(out + n, data, len);
        n += len;
    }
    return n;
}

int smf_dhcp4_build(uint8_t *out, size_t outsize, const smf_dhcp4_build_t *b)
{
    size_t n;
    uint8_t cid[7];
    static const uint8_t request_list[] = {
        SMF_DHCP4_OPT_SUBNET_MASK, SMF_DHCP4_OPT_ROUTER, SMF_DHCP4_OPT_DNS, SMF_DHCP4_OPT_DOMAIN_NAME, SMF_DHCP4_OPT_INTERFACE_MTU,
    };

    if (!out || !b || outsize < SMF_DHCP4_MIN_LEN)
        return -1;
    memset(out, 0, SMF_DHCP4_MIN_LEN);
    out[0] = SMF_DHCP4_OP_BOOTREQUEST;
    out[1] = 1; /* hardware type: Ethernet */
    out[2] = 6;
    put32(out + 4, b->xid);
    put16(out + 10, b->flags);
    memcpy(out + 12, &b->ciaddr, 4);
    memcpy(out + 28, b->chaddr, 6);
    memcpy(out + 236, magic_cookie, 4);
    n = SMF_DHCP4_FIXED_LEN;

    n = add_option(out, n, SMF_DHCP4_OPT_MESSAGE_TYPE, &b->type, 1);
    cid[0] = 1; /* the client identifier is the hardware type and the hardware address */
    memcpy(cid + 1, b->chaddr, 6);
    n = add_option(out, n, SMF_DHCP4_OPT_CLIENT_ID, cid, sizeof(cid));
    if (b->requested_ip)
        n = add_option(out, n, SMF_DHCP4_OPT_REQUESTED_IP, (const uint8_t *)&b->requested_ip, 4);
    if (b->server_id)
        n = add_option(out, n, SMF_DHCP4_OPT_SERVER_ID, (const uint8_t *)&b->server_id, 4);
    if (b->parameter_request_list)
        n = add_option(out, n, SMF_DHCP4_OPT_PARAMETER_REQUEST_LIST, request_list, sizeof(request_list));
    if (b->rapid_commit)
        n = add_option(out, n, SMF_DHCP4_OPT_RAPID_COMMIT, NULL, 0);
    out[n++] = SMF_DHCP4_OPT_END;
    return (int)(n < SMF_DHCP4_MIN_LEN ? SMF_DHCP4_MIN_LEN : n);
}

static int parse_options(const uint8_t *p, size_t len, smf_dhcp4_msg_t *o, uint8_t *overload)
{
    size_t i = 0;

    while (i < len) {
        uint8_t code = p[i++];
        uint8_t olen;
        const uint8_t *v;

        if (code == SMF_DHCP4_OPT_PAD)
            continue;
        if (code == SMF_DHCP4_OPT_END)
            return OGS_OK;
        if (i >= len)
            return OGS_ERROR;
        olen = p[i++];
        if (i + olen > len)
            return OGS_ERROR;
        v = p + i;
        i += olen;

        switch (code) {
        case SMF_DHCP4_OPT_SUBNET_MASK:
            if (olen == 4)
                memcpy(&o->subnet_mask, v, 4);
            break;
        case SMF_DHCP4_OPT_ROUTER:
            if (olen >= 4)
                memcpy(&o->router, v, 4); /* the first router is the preferred one */
            break;
        case SMF_DHCP4_OPT_DNS: {
            int k;
            for (k = 0; k + 4 <= olen && o->num_dns < 2; k += 4)
                memcpy(&o->dns[o->num_dns++], v + k, 4);
            break;
        }
        case SMF_DHCP4_OPT_DOMAIN_NAME:
            if (olen && olen < sizeof(o->domain)) {
                memcpy(o->domain, v, olen);
                o->domain[olen] = 0;
            }
            break;
        case SMF_DHCP4_OPT_INTERFACE_MTU:
            if (olen == 2)
                o->mtu = get16(v);
            break;
        case SMF_DHCP4_OPT_LEASE_TIME:
            if (olen == 4) {
                o->lease_time = get32(v);
                o->has_lease_time = true;
            }
            break;
        case SMF_DHCP4_OPT_OVERLOAD:
            if (olen == 1 && overload)
                *overload = v[0];
            break;
        case SMF_DHCP4_OPT_MESSAGE_TYPE:
            if (olen == 1)
                o->type = v[0];
            break;
        case SMF_DHCP4_OPT_SERVER_ID:
            if (olen == 4) {
                memcpy(&o->server_id, v, 4);
                o->has_server_id = true;
            }
            break;
        case SMF_DHCP4_OPT_T1:
            if (olen == 4) {
                o->t1 = get32(v);
                o->has_t1 = true;
            }
            break;
        case SMF_DHCP4_OPT_T2:
            if (olen == 4) {
                o->t2 = get32(v);
                o->has_t2 = true;
            }
            break;
        case SMF_DHCP4_OPT_RAPID_COMMIT:
            if (olen == 0)
                o->rapid_commit = true;
            break;
        default:
            break;
        }
    }
    return OGS_OK; /* an options field without the end option is read to its end */
}

int smf_dhcp4_parse(const uint8_t *msg, size_t len, smf_dhcp4_msg_t *out)
{
    uint8_t overload = 0;

    if (!msg || !out || len < SMF_DHCP4_FIXED_LEN || memcmp(msg + 236, magic_cookie, 4) != 0)
        return OGS_ERROR;
    memset(out, 0, sizeof(*out));
    out->op = msg[0];
    out->xid = get32(msg + 4);
    out->flags = get16(msg + 10);
    memcpy(&out->ciaddr, msg + 12, 4);
    memcpy(&out->yiaddr, msg + 16, 4);
    memcpy(&out->siaddr, msg + 20, 4);
    memcpy(&out->giaddr, msg + 24, 4);
    memcpy(out->chaddr, msg + 28, 16);
    if (parse_options(msg + SMF_DHCP4_FIXED_LEN, len - SMF_DHCP4_FIXED_LEN, out, &overload) != OGS_OK)
        return OGS_ERROR;
    /* RFC 2131, 4.1: the options may continue in the file field (overload 1 or 3) and in the sname field (2 or 3) */
    if ((overload & 1) && parse_options(msg + 108, 128, out, NULL) != OGS_OK)
        return OGS_ERROR;
    if ((overload & 2) && parse_options(msg + 44, 64, out, NULL) != OGS_OK)
        return OGS_ERROR;
    return OGS_OK;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The configuration                                                                                                  */
/* ------------------------------------------------------------------------------------------------------------------ */

typedef struct dnn_cfg_s {
    ogs_lnode_t lnode;
    char dnn[OGS_MAX_DNN_LEN + 1];
    ogs_sockaddr_t *servers[SMF_DHCP4_MAX_SERVERS];
    int num_servers;
    uint16_t port;
    bool rapid_commit;
    uint32_t retransmit_ms;
    uint8_t retries;
} dnn_cfg_t;

#define DEFAULT_RETRANSMIT_MS 1000
#define DEFAULT_RETRIES 2

static ogs_list_t dnn_list;
static char local_name[OGS_ADDRSTRLEN];
static uint16_t local_port_cfg;
static ogs_time_t second_unit;

static ogs_sock_t *client_sock;
static ogs_poll_t *client_poll;

static int default_send(const ogs_sockaddr_t *to, const uint8_t *msg, size_t len);
static void default_release_session(smf_sess_t *sess);

static smf_dhcp4_ops_t ops = {
    default_send,
    default_release_session,
    smf_sess_find_by_id,
};

void smf_dhcp4_set_second(ogs_time_t s)
{
    second_unit = s;
}

void smf_dhcp4_set_ops(const smf_dhcp4_ops_t *o)
{
    /* an operation that is NULL (or all of them) is the real one */
    ops.send = (o && o->send) ? o->send : default_send;
    ops.release_session = (o && o->release_session) ? o->release_session : default_release_session;
    ops.find_sess = (o && o->find_sess) ? o->find_sess : smf_sess_find_by_id;
}

static dnn_cfg_t *find_cfg(const char *dnn)
{
    dnn_cfg_t *c;

    if (!dnn)
        return NULL;
    ogs_list_for_each(&dnn_list, c) {
        if (ogs_strcasecmp(c->dnn, dnn) == 0)
            return c;
    }
    return NULL;
}

int smf_dhcp4_config_dnn(const char *dnn, const char **servers, int num_servers, uint16_t port, bool rapid_commit,
        uint32_t retransmit_ms, uint8_t retries)
{
    dnn_cfg_t *c;
    int i;

    if (!dnn || !dnn[0] || num_servers < 0 || num_servers > SMF_DHCP4_MAX_SERVERS)
        return OGS_ERROR;
    c = find_cfg(dnn);
    if (!c) {
        c = ogs_calloc(1, sizeof(*c));
        ogs_assert(c);
        ogs_cpystrn(c->dnn, dnn, sizeof(c->dnn));
        ogs_list_add(&dnn_list, c);
    }
    for (i = 0; i < c->num_servers; i++)
        ogs_freeaddrinfo(c->servers[i]);
    c->num_servers = 0;
    c->port = port ? port : SMF_DHCP4_SERVER_PORT;
    c->rapid_commit = rapid_commit;
    c->retransmit_ms = retransmit_ms ? retransmit_ms : DEFAULT_RETRANSMIT_MS;
    c->retries = retries;
    for (i = 0; i < num_servers; i++) {
        ogs_sockaddr_t *sa = NULL;

        if (ogs_getaddrinfo(&sa, AF_INET, servers[i], c->port, 0) != OGS_OK || !sa) {
            ogs_error("Cannot resolve the DHCPv4 server [%s]", servers[i]);
            return OGS_ERROR;
        }
        c->servers[c->num_servers++] = sa;
    }
    return OGS_OK;
}

void smf_dhcp4_config_local(const char *local, uint16_t local_port)
{
    snprintf(local_name, sizeof(local_name), "%s", local ? local : "");
    local_port_cfg = local_port ? local_port : SMF_DHCP4_CLIENT_PORT;
}

bool smf_dhcp4_dnn_configured(const char *dnn)
{
    return find_cfg(dnn) != NULL;
}

int smf_dhcp4_get_config(const char *dnn, smf_dhcp4_config_info_t *info)
{
    dnn_cfg_t *c = find_cfg(dnn);
    int i;

    if (!c || !info)
        return OGS_ERROR;
    memset(info, 0, sizeof(*info));
    info->num_servers = c->num_servers;
    for (i = 0; i < c->num_servers; i++)
        info->servers[i] = c->servers[i]->sin.sin_addr.s_addr;
    info->port = c->port;
    info->rapid_commit = c->rapid_commit;
    info->retransmit_ms = c->retransmit_ms;
    info->retries = c->retries;
    snprintf(info->local, sizeof(info->local), "%s", local_name);
    info->local_port = local_port_cfg ? local_port_cfg : SMF_DHCP4_CLIENT_PORT;
    return OGS_OK;
}

bool smf_dhcp4_rapid_commit(const char *dnn)
{
    dnn_cfg_t *c = find_cfg(dnn);

    return c && c->rapid_commit;
}

void smf_dhcp4_reset(void)
{
    dnn_cfg_t *c, *next;
    int i;

    ogs_list_for_each_safe(&dnn_list, next, c) {
        ogs_list_remove(&dnn_list, c);
        for (i = 0; i < c->num_servers; i++)
            ogs_freeaddrinfo(c->servers[i]);
        ogs_free(c);
    }
    memset(local_name, 0, sizeof(local_name));
    local_port_cfg = 0;
}

/* smf.dhcp4: `local` and `local_port` (68) are the address and the port of the socket of the client; each entry of `dnn` has the
 * `name` of the DNN whose PDU sessions take their IPv4 address from an external DHCPv4 server, the `server` addresses (one or a list;
 * none means a limited broadcast), their `port` (67), `rapid_commit` (RFC 4039, default no), `timeout` (milliseconds of the first
 * retransmission, default 1000) and `retries` (retransmissions, default 2). */
int smf_dhcp4_parse_config(ogs_yaml_iter_t *iter)
{
    ogs_yaml_iter_t dhcp4_iter;
    const char *local = NULL;
    uint16_t local_port = 0;

    ogs_assert(iter);
    smf_dhcp4_reset();
    ogs_yaml_iter_recurse(iter, &dhcp4_iter);
    while (ogs_yaml_iter_next(&dhcp4_iter)) {
        const char *key = ogs_yaml_iter_key(&dhcp4_iter);

        ogs_assert(key);
        if (!strcmp(key, "local")) {
            local = ogs_yaml_iter_value(&dhcp4_iter);
        } else if (!strcmp(key, "local_port")) {
            local_port = atoi(ogs_yaml_iter_value(&dhcp4_iter));
        } else if (!strcmp(key, "dnn")) {
            ogs_yaml_iter_t dnn_array, dnn_iter;

            ogs_yaml_iter_recurse(&dhcp4_iter, &dnn_array);
            do {
                const char *name = NULL, *servers[SMF_DHCP4_MAX_SERVERS];
                int num_servers = 0;
                uint16_t port = 0;
                bool rapid = false;
                uint32_t timeout = 0;
                uint8_t retries = DEFAULT_RETRIES;

                OGS_YAML_ARRAY_NEXT(&dnn_array, &dnn_iter);
                while (ogs_yaml_iter_next(&dnn_iter)) {
                    const char *k = ogs_yaml_iter_key(&dnn_iter);

                    ogs_assert(k);
                    if (!strcmp(k, "name")) {
                        name = ogs_yaml_iter_value(&dnn_iter);
                    } else if (!strcmp(k, "server")) {
                        ogs_yaml_iter_t server_array;

                        ogs_yaml_iter_recurse(&dnn_iter, &server_array);
                        do {
                            const char *v;

                            if (ogs_yaml_iter_type(&server_array) == YAML_SEQUENCE_NODE && !ogs_yaml_iter_next(&server_array))
                                break;
                            v = ogs_yaml_iter_value(&server_array);
                            if (v && v[0]) {
                                if (num_servers >= SMF_DHCP4_MAX_SERVERS) {
                                    ogs_error("`smf.dhcp4` takes at most %d servers per DNN", SMF_DHCP4_MAX_SERVERS);
                                    return OGS_ERROR;
                                }
                                servers[num_servers++] = v;
                            }
                        } while (ogs_yaml_iter_type(&server_array) == YAML_SEQUENCE_NODE);
                    } else if (!strcmp(k, "port")) {
                        port = atoi(ogs_yaml_iter_value(&dnn_iter));
                    } else if (!strcmp(k, "rapid_commit")) {
                        rapid = ogs_yaml_iter_bool(&dnn_iter);
                    } else if (!strcmp(k, "timeout")) {
                        timeout = atoi(ogs_yaml_iter_value(&dnn_iter));
                    } else if (!strcmp(k, "retries")) {
                        retries = atoi(ogs_yaml_iter_value(&dnn_iter));
                    } else {
                        ogs_warn("unknown key `%s`", k);
                    }
                }
                if (!name || !name[0]) {
                    ogs_error("an entry of `smf.dhcp4.dnn` needs a `name`");
                    return OGS_ERROR;
                }
                if (smf_dhcp4_config_dnn(name, servers, num_servers, port, rapid, timeout, retries) != OGS_OK)
                    return OGS_ERROR;
            } while (ogs_yaml_iter_type(&dnn_array) == YAML_SEQUENCE_NODE);
        } else {
            ogs_warn("unknown key `%s`", key);
        }
    }
    smf_dhcp4_config_local(local, local_port);
    return OGS_OK;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The lease of a PDU session                                                                                         */
/* ------------------------------------------------------------------------------------------------------------------ */

typedef enum {
    LEASE_SELECTING, /* DHCPDISCOVER sent, the DHCPOFFER is awaited */
    LEASE_REQUESTING, /* DHCPREQUEST sent, the DHCPACK is awaited */
    LEASE_BOUND, /* the lease runs; the DHCPREQUEST of the renewal is sent at T1 */
    LEASE_RENEWING, /* T1 is over: DHCPREQUEST to the server of the lease, until T2 */
    LEASE_REBINDING, /* T2 is over: DHCPREQUEST to any server, until the end of the lease */
} lease_state_e;

typedef struct smf_dhcp4_lease_s {
    ogs_lnode_t lnode;
    ogs_pool_id_t sess_id;
    dnn_cfg_t *cfg;
    lease_state_e state;
    uint8_t chaddr[6];
    uint32_t xid;
    int tries; /* transmissions of the message that is awaited */
    int restarts; /* DHCPNAK messages that restarted the configuration process */
    bool rapid; /* the DHCPDISCOVER has the Rapid Commit option */

    ogs_sockaddr_t server; /* the server that offered, for the unicast messages */
    uint32_t server_id;
    uint32_t offered;

    smf_dhcp4_params_t params;
    ogs_time_t start; /* the DHCPREQUEST that the lease runs from */
    ogs_time_t renew_sent; /* the first transmission of the DHCPREQUEST of the renewal that is awaited */

    ogs_timer_t *timer;
    smf_dhcp4_done_f done;
    void *done_arg;
} lease_t;

static ogs_hash_t *xid_hash;

static ogs_hash_t *xids(void)
{
    if (!xid_hash)
        xid_hash = ogs_hash_make();
    ogs_assert(xid_hash);
    return xid_hash;
}

static void xid_clear(lease_t *l)
{
    if (l->xid)
        ogs_hash_set(xids(), &l->xid, sizeof(l->xid), NULL);
    l->xid = 0;
}

static void xid_set(lease_t *l, uint32_t xid)
{
    if (l->xid)
        ogs_hash_set(xids(), &l->xid, sizeof(l->xid), NULL);
    l->xid = xid;
    ogs_hash_set(xids(), &l->xid, sizeof(l->xid), l);
}

static uint32_t new_xid(void)
{
    uint32_t x;

    do {
        x = ogs_random32();
    } while (!x || ogs_hash_get(xids(), &x, sizeof(x)));
    return x;
}

static void lease_free(lease_t *l)
{
    smf_sess_t *sess = ops.find_sess(l->sess_id);

    if (sess && sess->dhcp4 == l)
        sess->dhcp4 = NULL;
    if (l->xid)
        ogs_hash_set(xids(), &l->xid, sizeof(l->xid), NULL);
    if (l->timer)
        ogs_timer_delete(l->timer);
    ogs_free(l);
}

/* The datagram goes to the address to */
static int send_to(const ogs_sockaddr_t *to, const smf_dhcp4_build_t *b)
{
    uint8_t msg[SMF_DHCP4_MIN_LEN + 64];
    int n = smf_dhcp4_build(msg, sizeof(msg), b);

    if (n < 0)
        return OGS_ERROR;
    return ops.send(to, msg, (size_t)n);
}

/* The limited broadcast address 255.255.255.255 and the port of the DHCPv4 servers */
static void broadcast_addr(ogs_sockaddr_t *sa, uint16_t port)
{
    memset(sa, 0, sizeof(*sa));
    sa->sin.sin_family = AF_INET;
    sa->sin.sin_port = htons(port);
    sa->sin.sin_addr.s_addr = htonl(INADDR_BROADCAST);
}

/* The retransmission delay of the transmission number tries (1 is the first): doubled each time, randomized by 1/8 */
static ogs_time_t second(void)
{
    return second_unit ? second_unit : ogs_time_from_sec(1);
}

static ogs_time_t retransmit_delay(const lease_t *l)
{
    ogs_time_t base = ogs_time_from_msec(l->cfg->retransmit_ms), d;
    int k;

    d = base;
    for (k = 1; k < l->tries && k < 16; k++)
        d *= 2;
    return d - d / 8 + (ogs_time_t)(ogs_random32() % (uint32_t)(d / 4 + 1));
}

static void finish(lease_t *l, int result)
{
    smf_sess_t *sess = ops.find_sess(l->sess_id);
    smf_dhcp4_done_f done = l->done;
    void *arg = l->done_arg;

    l->done = NULL;
    /* nothing of a lease that was not obtained is kept; the server is not told */
    if (result != OGS_OK)
        lease_free(l);
    if (done && sess)
        done(sess, result, arg);
}

#define INFINITE_LEASE 0xffffffffu
/* RFC 2131, 4.4.5: the retransmission of the DHCPREQUEST of a renewal waits half of the time to the next
 * timer, but at least 60 seconds */
#define MIN_RENEW_RETRANSMIT_SECONDS 60

static ogs_time_t lease_point(const lease_t *l, uint32_t seconds)
{
    return l->start + (ogs_time_t)seconds * second();
}

/* the DHCPRELEASE of RFC 2131, 4.4.6: the address goes back to the server of the lease; no answer */
static void send_release(lease_t *l, uint32_t addr)
{
    smf_dhcp4_build_t b;

    memset(&b, 0, sizeof(b));
    b.type = SMF_DHCP4_RELEASE;
    b.xid = ogs_random32();
    memcpy(b.chaddr, l->chaddr, 6);
    b.ciaddr = addr;
    b.server_id = l->server_id;
    send_to(&l->server, &b);
}

/* The lease is lost (it ran out, the renewal was refused or the address changed): the PDU session is released.
 * Basis: 3GPP TS 29.561 V19.7.0, clause 10.1. */
static void lease_lost(lease_t *l, const char *why)
{
    smf_sess_t *sess = ops.find_sess(l->sess_id);

    ogs_error("DHCPv4: the lease of the IPv4 address of the PDU session of the DNN [%s] is lost (%s), the PDU session is released",
            l->cfg->dnn, why);
    lease_free(l);
    if (sess)
        ops.release_session(sess);
}

/* The lease runs from l->start: the first timer is T1 */
static void bound_schedule(lease_t *l)
{
    ogs_time_t now = ogs_get_monotonic_time(), at;

    l->state = LEASE_BOUND;
    xid_clear(l);
    if (l->params.lease_time == INFINITE_LEASE) {
        ogs_timer_stop(l->timer);
        return;
    }
    at = lease_point(l, l->params.t1);
    ogs_timer_start(l->timer, at > now ? at - now : 1);
}

/* The DHCPREQUEST of the renewal (RFC 2131 clause 4.3.2, table 5): ciaddr is the address, no requested address, no server
 * identifier; unicast to the server of the lease at T1, to every server (or a broadcast) at T2. */
static void send_renew(lease_t *l)
{
    smf_dhcp4_build_t b;
    ogs_sockaddr_t bc;
    int i;

    memset(&b, 0, sizeof(b));
    b.type = SMF_DHCP4_REQUEST;
    b.xid = l->xid;
    memcpy(b.chaddr, l->chaddr, 6);
    b.ciaddr = l->params.addr;
    b.parameter_request_list = true;
    if (l->state == LEASE_RENEWING) {
        send_to(&l->server, &b);
    } else if (l->cfg->num_servers) {
        for (i = 0; i < l->cfg->num_servers; i++)
            send_to(l->cfg->servers[i], &b);
    } else {
        broadcast_addr(&bc, l->cfg->port);
        send_to(&bc, &b);
    }
}

static void renew_step(lease_t *l, bool first)
{
    ogs_time_t now = ogs_get_monotonic_time();
    ogs_time_t boundary = lease_point(l, l->state == LEASE_RENEWING ? l->params.t2 : l->params.lease_time);
    ogs_time_t remaining = boundary > now ? boundary - now : 0, wait;

    if (first) {
        xid_set(l, new_xid());
        l->renew_sent = now;
    }
    send_renew(l);
    wait = remaining / 2;
    if (wait < MIN_RENEW_RETRANSMIT_SECONDS * second())
        wait = MIN_RENEW_RETRANSMIT_SECONDS * second();
    if (wait > remaining)
        wait = remaining;
    ogs_timer_start(l->timer, wait ? wait : 1);
}

static void send_discover(lease_t *l)
{
    smf_dhcp4_build_t b;
    ogs_sockaddr_t bc;
    int i;

    memset(&b, 0, sizeof(b));
    b.type = SMF_DHCP4_DISCOVER;
    b.xid = l->xid;
    /* The SMF has no address of the DN until the lease is granted, so the servers are asked to answer to the broadcast address.
     * Basis: 3GPP TS 29.561 V19.7.0, clause 10.2.2. */
    b.flags = SMF_DHCP4_FLAG_BROADCAST;
    memcpy(b.chaddr, l->chaddr, 6);
    b.parameter_request_list = true;
    b.rapid_commit = l->rapid;
    if (l->cfg->num_servers) {
        for (i = 0; i < l->cfg->num_servers; i++)
            send_to(l->cfg->servers[i], &b);
    } else {
        broadcast_addr(&bc, l->cfg->port);
        send_to(&bc, &b);
    }
}

static void send_request(lease_t *l)
{
    smf_dhcp4_build_t b;
    ogs_sockaddr_t bc;

    memset(&b, 0, sizeof(b));
    b.type = SMF_DHCP4_REQUEST;
    b.xid = l->xid;
    b.flags = SMF_DHCP4_FLAG_BROADCAST;
    memcpy(b.chaddr, l->chaddr, 6);
    b.requested_ip = l->offered;
    b.server_id = l->server_id;
    b.parameter_request_list = true;
    if (l->cfg->num_servers) {
        send_to(&l->server, &b);
    } else {
        broadcast_addr(&bc, l->cfg->port);
        send_to(&bc, &b);
    }
}

static void arm_retransmit(lease_t *l)
{
    ogs_timer_start(l->timer, retransmit_delay(l));
}

static void start_discover(lease_t *l)
{
    xid_set(l, new_xid());
    l->state = LEASE_SELECTING;
    l->start = ogs_get_monotonic_time(); /* with Rapid Commit the lease runs from the DHCPDISCOVER */
    l->rapid = l->cfg->rapid_commit;
    memset(&l->server, 0, sizeof(l->server));
    l->server_id = 0;
    l->offered = 0;
    l->tries++;
    send_discover(l);
    arm_retransmit(l);
}

static void timer_cb(void *data)
{
    lease_t *l = data;

    switch (l->state) {
    case LEASE_SELECTING:
    case LEASE_REQUESTING:
        if (l->tries > l->cfg->retries) {
            ogs_error("DHCPv4: no answer of the DHCPv4 server for the DNN [%s]", l->cfg->dnn);
            finish(l, OGS_ERROR);
            return;
        }
        l->tries++;
        if (l->state == LEASE_SELECTING)
            send_discover(l);
        else
            send_request(l);
        arm_retransmit(l);
        break;
    case LEASE_BOUND:
        /* T1: the lease is renewed with the server that gave it */
        l->state = LEASE_RENEWING;
        renew_step(l, true);
        break;
    case LEASE_RENEWING:
        if (ogs_get_monotonic_time() >= lease_point(l, l->params.t2)) {
            /* T2: the server does not answer, any server may extend the lease */
            l->state = LEASE_REBINDING;
            renew_step(l, false);
        } else {
            renew_step(l, false);
        }
        break;
    case LEASE_REBINDING:
        if (ogs_get_monotonic_time() >= lease_point(l, l->params.lease_time))
            lease_lost(l, "the lease expired");
        else
            renew_step(l, false);
        break;
    }
}

bool smf_dhcp4_sess_wants_address(smf_sess_t *sess)
{
    if (!sess || !sess->session.name || !find_cfg(sess->session.name))
        return false;
    if (sess->session.session_type != OGS_PDU_SESSION_TYPE_IPV4 && sess->session.session_type != OGS_PDU_SESSION_TYPE_IPV4V6)
        return false;
    /* an address that the subscription gives is the address of the PDU session */
    return sess->session.ue_ip.addr == 0;
}

int smf_dhcp4_acquire(smf_sess_t *sess, smf_dhcp4_done_f done, void *arg)
{
    lease_t *l;

    ogs_assert(sess);
    if (!sess->session.name || !find_cfg(sess->session.name))
        return OGS_ERROR;
    smf_dhcp4_sess_end(sess);

    l = ogs_calloc(1, sizeof(*l));
    ogs_assert(l);
    l->sess_id = sess->id;
    l->cfg = find_cfg(sess->session.name);
    l->done = done;
    l->done_arg = arg;
    /* a locally administered unicast hardware address of the PDU session, so that no identity of the subscriber is sent */
    ogs_random(l->chaddr, sizeof(l->chaddr));
    l->chaddr[0] = (l->chaddr[0] & 0xfc) | 0x02;
    l->timer = ogs_timer_add(ogs_app()->timer_mgr, timer_cb, l);
    ogs_assert(l->timer);
    sess->dhcp4 = l;

    start_discover(l);
    return OGS_OK;
}

const smf_dhcp4_params_t *smf_dhcp4_get_params(smf_sess_t *sess)
{
    lease_t *l = sess ? sess->dhcp4 : NULL;

    return (l && l->state == LEASE_BOUND) ? &l->params : NULL;
}

void smf_dhcp4_sess_end(smf_sess_t *sess)
{
    lease_t *l;

    if (!sess || !sess->dhcp4)
        return;
    l = sess->dhcp4;
    l->done = NULL;
    /* The lease is given back when the PDU session ends. Without an acknowledged lease there is nothing to give back.
     * Basis: 3GPP TS 23.501 V19.9.0, clause 5.8.2.2.1. */
    if (l->state == LEASE_BOUND || l->state == LEASE_RENEWING || l->state == LEASE_REBINDING)
        send_release(l, l->params.addr);
    lease_free(l);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* What the servers send                                                                                              */
/* ------------------------------------------------------------------------------------------------------------------ */

static bool from_configured_server(const dnn_cfg_t *c, const ogs_sockaddr_t *from)
{
    int i;

    if (!c->num_servers)
        return true;
    for (i = 0; i < c->num_servers; i++) {
        if (ogs_sockaddr_is_equal_addr(from, c->servers[i]))
            return true;
    }
    return false;
}

static void params_from_msg(lease_t *l, const smf_dhcp4_msg_t *m)
{
    smf_dhcp4_params_t *p = &l->params;

    memset(p, 0, sizeof(*p));
    p->addr = m->yiaddr;
    p->subnet_mask = m->subnet_mask;
    p->router = m->router;
    memcpy(p->dns, m->dns, sizeof(p->dns));
    p->num_dns = m->num_dns;
    p->mtu = m->mtu;
    memcpy(p->domain, m->domain, sizeof(p->domain));
    p->lease_time = m->lease_time;
    /* RFC 2131, 4.4.5: T1 defaults to half of the lease and T2 to 7/8 of it */
    p->t1 = m->has_t1 ? m->t1 : m->lease_time / 2;
    p->t2 = m->has_t2 ? m->t2 : (uint32_t)((uint64_t)m->lease_time * 7 / 8);
    /* T1 comes before T2 and T2 before the end of the lease (RFC 2131 clause 4.4.5); the defaults otherwise */
    if (p->t1 >= p->t2 || p->t2 >= p->lease_time) {
        p->t1 = m->lease_time / 2;
        p->t2 = (uint32_t)((uint64_t)m->lease_time * 7 / 8);
    }
}

/* The address of the server for the unicast messages, without the links of the received address */
static void copy_server(lease_t *l, const ogs_sockaddr_t *from)
{
    memcpy(&l->server, from, sizeof(l->server));
    l->server.next = NULL;
    l->server.hostname = NULL;
}

static void handle_offer(lease_t *l, const smf_dhcp4_msg_t *m, const ogs_sockaddr_t *from)
{
    if (l->state != LEASE_SELECTING || !m->yiaddr || !m->has_server_id || !m->server_id)
        return;
    /* the first offer is taken (RFC 2131 clause 3.1 step 3 leaves the choice to the client) */
    l->server_id = m->server_id;
    l->offered = m->yiaddr;
    copy_server(l, from);
    l->state = LEASE_REQUESTING;
    l->tries = 1;
    l->start = ogs_get_monotonic_time();
    send_request(l);
    arm_retransmit(l);
}

static void handle_ack(lease_t *l, const smf_dhcp4_msg_t *m, const ogs_sockaddr_t *from)
{
    if (!m->yiaddr || !m->has_lease_time || !m->lease_time || !m->has_server_id || !m->server_id)
        return;
    if (l->state == LEASE_RENEWING || l->state == LEASE_REBINDING) {
        uint32_t addr = l->params.addr;

        if (m->yiaddr != addr) {
            /* the address changed in the renewal: the address that the server committed is given back */
            send_release(l, m->yiaddr);
            lease_lost(l, "the address changed in the renewal");
            return;
        }
        /* the DHCPACK of the renewal confirms the lease; T1 and T2 start again */
        l->server_id = m->server_id;
        copy_server(l, from);
        params_from_msg(l, m);
        l->start = l->renew_sent;
        bound_schedule(l);
        return;
    }
    if (l->state == LEASE_SELECTING) {
        /* RFC 4039, the DHCPACK to a DHCPDISCOVER is valid if the DHCPDISCOVER had the Rapid Commit option and the DHCPACK has it */
        if (!l->rapid || !m->rapid_commit)
            return;
        copy_server(l, from);
    } else if (l->state != LEASE_REQUESTING) {
        return;
    }
    l->server_id = m->server_id;
    params_from_msg(l, m);
    bound_schedule(l);
    finish(l, OGS_OK);
}

static void handle_nak(lease_t *l)
{
    if (l->state == LEASE_RENEWING || l->state == LEASE_REBINDING) {
        /* the server refuses the renewal (RFC 2131, 4.4.5: the client stops using the address) */
        lease_lost(l, "the renewal was refused");
        return;
    }
    if (l->state != LEASE_REQUESTING)
        return;
    /* RFC 2131 clause 3.1 step 5: the client restarts the configuration process */
    if (++l->restarts > l->cfg->retries) {
        finish(l, OGS_ERROR);
        return;
    }
    l->tries = 0;
    start_discover(l);
}

int smf_dhcp4_from_server(const uint8_t *msg, size_t len, const ogs_sockaddr_t *from)
{
    smf_dhcp4_msg_t m;
    lease_t *l;

    if (smf_dhcp4_parse(msg, len, &m) != OGS_OK || m.op != SMF_DHCP4_OP_BOOTREPLY) {
        ogs_error("[DROP] Invalid DHCPv4 message");
        return OGS_ERROR;
    }
    l = ogs_hash_get(xids(), &m.xid, sizeof(m.xid));
    if (!l || memcmp(m.chaddr, l->chaddr, 6) != 0) {
        ogs_debug("[DROP] DHCPv4 message of another client or transaction");
        return OGS_ERROR;
    }
    if (!from_configured_server(l->cfg, from)) {
        ogs_error("[DROP] DHCPv4 message from an address that is not a DHCPv4 server of the DNN [%s]", l->cfg->dnn);
        return OGS_ERROR;
    }
    switch (m.type) {
    case SMF_DHCP4_OFFER:
        handle_offer(l, &m, from);
        break;
    case SMF_DHCP4_ACK:
        handle_ack(l, &m, from);
        break;
    case SMF_DHCP4_NAK:
        handle_nak(l);
        break;
    default:
        return OGS_ERROR;
    }
    return OGS_OK;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The sockets                                                                                                        */
/* ------------------------------------------------------------------------------------------------------------------ */

static int default_send(const ogs_sockaddr_t *to, const uint8_t *msg, size_t len)
{
    ssize_t sent;

    if (!client_sock) {
        ogs_error("[DROP] No socket to the DHCPv4 servers");
        return OGS_ERROR;
    }
    sent = ogs_sendto(client_sock->fd, msg, len, 0, to);
    if (sent < 0 || (size_t)sent != len) {
        ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno, "ogs_sendto() to the DHCPv4 server failed");
        return OGS_ERROR;
    }
    return OGS_OK;
}

static void default_release_session(smf_sess_t *sess)
{
    smf_trigger_session_release(sess, NULL, OGS_PFCP_DELETE_TRIGGER_SMF_INITIATED);
}

static void client_recv_cb(short when, ogs_socket_t fd, void *data)
{
    uint8_t buf[SMF_DHCP4_MAX_PACKET];
    ogs_sockaddr_t from;
    ssize_t size;

    memset(&from, 0, sizeof(from));
    size = ogs_recvfrom(fd, buf, sizeof(buf), 0, &from);
    if (size <= 0) {
        ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno, "ogs_recvfrom() from the DHCPv4 server failed");
        return;
    }
    smf_dhcp4_from_server(buf, size, &from);
}

int smf_dhcp4_open(void)
{
    ogs_sockaddr_t *local = NULL;
    int on = 1;

    if (ogs_list_empty(&dnn_list))
        return OGS_OK;
    if (ogs_getaddrinfo(&local, AF_INET, local_name[0] ? local_name : NULL, local_port_cfg ? local_port_cfg : SMF_DHCP4_CLIENT_PORT,
                AI_PASSIVE) != OGS_OK || !local) {
        ogs_error("Cannot resolve the local address [%s] of the DHCPv4 client", local_name);
        return OGS_ERROR;
    }
    client_sock = ogs_udp_server(local, NULL);
    ogs_freeaddrinfo(local);
    if (!client_sock) {
        ogs_error("Cannot open the socket of the DHCPv4 client");
        return OGS_ERROR;
    }
    /* the DHCPDISCOVER is a limited broadcast when the DNN has no DHCPv4 server address */
    if (setsockopt(client_sock->fd, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on)) != 0)
        ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno, "setsockopt(SO_BROADCAST) failed");
    client_poll = ogs_pollset_add(ogs_app()->pollset, OGS_POLLIN, client_sock->fd, client_recv_cb, client_sock);
    ogs_assert(client_poll);
    return OGS_OK;
}

void smf_dhcp4_close(void)
{
    if (client_poll) {
        ogs_pollset_remove(client_poll);
        client_poll = NULL;
    }
    if (client_sock) {
        ogs_sock_destroy(client_sock);
        client_sock = NULL;
    }
}
