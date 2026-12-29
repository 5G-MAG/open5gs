/*
 * The IP multicast signalling of the UPF on N6: see pim.h.
 */

#include "pim.h"
#include "gtp-path.h"

#include "multicastrouter/multicastrouter.h"

#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define PIM_PROTOCOL            103
#define PIM_VERSION             2
#define PIM_HELLO               0
#define PIM_REGISTER            1
#define PIM_REGISTER_STOP       2
#define PIM_JOIN_PRUNE          3
#define PIM_OPTION_HOLDTIME     1
#define PIM_OPTION_DR_PRIORITY  19
#define PIM_OPTION_GENERATION   20
#define PIM_FAMILY_IPV4         1
#define PIM_FAMILY_IPV6         2
#define PIM_SOURCE_S            0x04
#define PIM_SOURCE_W            0x02
#define PIM_SOURCE_R            0x01
#define PIM_DEFAULT_HELLO       30      /* RFC 7761 clause 4.11, Hello_Period */
#define PIM_DEFAULT_JOIN_PRUNE  60      /* RFC 7761 clause 4.11, t_periodic */
#define PIM_DEFAULT_REGISTER_SUPPRESSION    60  /* RFC 7761 clause 4.11, Register_Suppression_Time */
#define PIM_DEFAULT_REGISTER_PROBE          5   /* RFC 7761 clause 4.11, Register_Probe_Time */
#define PIM_KEEPALIVE_PERIOD    210     /* RFC 7761 clause 4.11, Keepalive_Period */
#define PIM_MAX_REGISTERS       256
#define PIM_MAX_MESSAGE         2048

/* A family: the index of the arrays of the state */
#define V4  0
#define V6  1

/* The (S,G) or (*,G) entry that the UPF has joined: one per source of the flows of a group, or one for any source */
typedef struct pim_entry_s {
    ogs_lnode_t lnode;
    ogs_ip_t    group;
    bool        any;
    ogs_ip_t    source;     /* the source of an (S,G) entry; the rendezvous point of a (*,G) entry */
    bool        marked;
    bool        to_session; /* the source is the address of a PDU session: the Join goes down that PDU session and not to N6 */
    bool        routed;     /* the kernel multicast route from N6 to the TUN device of the entry is there */
} pim_entry_t;

static struct {
    bool        configured;
    bool        pdu_session_pim;
    bool        ready;
    char        dev[IF_NAMESIZE];
    int         hello_interval;
    int         join_prune_interval;
    int         register_suppression;
    int         register_probe;
    bool        has_upstream[2];
    ogs_ip_t    upstream[2];
    bool        has_rp[2];
    ogs_ip_t    rp[2];

    bool        open;
    int         ifindex;
    ogs_socket_t fd[2];
    ogs_poll_t  *poll[2];
    bool        has_neighbor[2];
    ogs_ip_t    neighbor[2];
    bool        has_neighbor_generation[2];     /* the Generation ID of the neighbor that the Joins go to, as its last Hello gave it */
    uint32_t    neighbor_generation[2];
    ogs_timer_t *t_neighbor[2];                 /* the holdtime of the neighbor that was learned from its Hello */
    uint32_t    generation_id;
    ogs_timer_t *t_hello;
    ogs_timer_t *t_refresh;

    ogs_socket_t fd_register6;                  /* the raw socket that sends the Register messages of IPv6: the checksum is made here */
    bool        has_register6_source;
    struct in6_addr register6_source;           /* the address that the Register messages of IPv6 are sent from */

    bool        has_input;                      /* the N6 interface is an input of the kernel multicast router */
    int         input;
    bool        router_owner;                   /* the kernel multicast router was started by the PIM function */
} pim;

static ogs_list_t entry_list;

bool upf_pim_enabled(void)
{
    return pim.configured || pim.pdu_session_pim;
}

/* ---- the configuration --------------------------------------------------------------------------------------------------- */

static int parse_address(const char *text, ogs_ip_t *ip, int *family)
{
    memset(ip, 0, sizeof(*ip));
    if (inet_pton(AF_INET, text, &ip->addr) == 1) {
        ip->ipv4 = 1;
        ip->len = OGS_IPV4_LEN;
        *family = V4;
        return OGS_OK;
    }
    if (inet_pton(AF_INET6, text, ip->addr6) == 1) {
        ip->ipv6 = 1;
        ip->len = OGS_IPV6_LEN;
        *family = V6;
        return OGS_OK;
    }
    return OGS_ERROR;
}

/* A scalar or a list of addresses, one for each family */
static int parse_addresses(ogs_yaml_iter_t *iter, bool *has, ogs_ip_t *ip, const char *name)
{
    ogs_yaml_iter_t item;

    ogs_yaml_iter_recurse(iter, &item);
    do {
        const char *value;
        int family;

        if (ogs_yaml_iter_type(&item) == YAML_SEQUENCE_NODE) {
            if (!ogs_yaml_iter_next(&item))
                break;
        }
        value = ogs_yaml_iter_value(&item);
        if (!value || parse_address(value, &ip[0], &family) != OGS_OK) {
            ogs_error("Invalid upf.ip_multicast.n6.%s in '%s'", name, ogs_app()->file);
            return OGS_ERROR;
        }
        if (family == V6) {
            ip[1] = ip[0];
            memset(&ip[0], 0, sizeof(ip[0]));
            has[1] = true;
        } else {
            has[0] = true;
        }
    } while (ogs_yaml_iter_type(&item) == YAML_SEQUENCE_NODE);

    return OGS_OK;
}

void upf_pim_final(void)
{
    memset(&pim, 0, sizeof(pim));
}

/*
 * upf.ip_multicast.n6: dev (the N6 interface of the router), protocol (pim, the default, the one that is known), upstream (the address
 * of the PIM neighbor that the Joins go to, one for IPv4 and one for IPv6; absent: the neighbor that says Hello on N6), rp (the
 * rendezvous point of the flows for any source, one for each family; absent: such a flow is not signalled), hello_interval and
 * join_prune_interval (seconds; 30 and 60 as RFC 7761 clause 4.11 gives them), register_suppression_time and register_probe_time (seconds;
 * 60 and 5 as RFC 7761 clause 4.11 gives them: the Register messages that the UPF sends to the rendezvous point for the multicast traffic of a UE). upf.ip_multicast.pdu_session_pim (default false): the PIM of
 * a source specific flow goes down the PDU session whose address is the source, and not to N6.
 */
int upf_pim_parse_config(ogs_yaml_iter_t *iter)
{
    ogs_yaml_iter_t mc_iter;

    upf_pim_final();

    ogs_yaml_iter_recurse(iter, &mc_iter);
    while (ogs_yaml_iter_next(&mc_iter)) {
        const char *key = ogs_yaml_iter_key(&mc_iter);

        ogs_assert(key);
        if (!strcmp(key, "n6")) {
            ogs_yaml_iter_t n6_iter;
            bool none = false;

            ogs_yaml_iter_recurse(&mc_iter, &n6_iter);
            while (ogs_yaml_iter_next(&n6_iter)) {
                const char *k = ogs_yaml_iter_key(&n6_iter);
                const char *v;

                ogs_assert(k);
                if (!strcmp(k, "dev")) {
                    v = ogs_yaml_iter_value(&n6_iter);
                    if (!v || strlen(v) >= sizeof(pim.dev)) {
                        ogs_error("Invalid upf.ip_multicast.n6.dev in '%s'", ogs_app()->file);
                        return OGS_ERROR;
                    }
                    ogs_cpystrn(pim.dev, v, sizeof(pim.dev));
                } else if (!strcmp(k, "protocol")) {
                    v = ogs_yaml_iter_value(&n6_iter);
                    if (v && !strcmp(v, "none"))
                        none = true;
                    else if (!v || strcmp(v, "pim")) {
                        ogs_error("Invalid upf.ip_multicast.n6.protocol in '%s': pim or none", ogs_app()->file);
                        return OGS_ERROR;
                    }
                } else if (!strcmp(k, "upstream")) {
                    if (parse_addresses(&n6_iter, pim.has_upstream, pim.upstream, "upstream") != OGS_OK)
                        return OGS_ERROR;
                } else if (!strcmp(k, "rp")) {
                    if (parse_addresses(&n6_iter, pim.has_rp, pim.rp, "rp") != OGS_OK)
                        return OGS_ERROR;
                } else if (!strcmp(k, "hello_interval")) {
                    v = ogs_yaml_iter_value(&n6_iter);
                    pim.hello_interval = v ? atoi(v) : 0;
                } else if (!strcmp(k, "join_prune_interval")) {
                    v = ogs_yaml_iter_value(&n6_iter);
                    pim.join_prune_interval = v ? atoi(v) : 0;
                } else if (!strcmp(k, "register_suppression_time")) {
                    v = ogs_yaml_iter_value(&n6_iter);
                    pim.register_suppression = v ? atoi(v) : 0;
                } else if (!strcmp(k, "register_probe_time")) {
                    v = ogs_yaml_iter_value(&n6_iter);
                    pim.register_probe = v ? atoi(v) : 0;
                } else {
                    ogs_warn("unknown key `upf.ip_multicast.n6.%s`", k);
                }
            }
            if (!pim.dev[0] || if_nametoindex(pim.dev) == 0) {
                ogs_error("upf.ip_multicast.n6.dev '%s' is not an interface in '%s'", pim.dev, ogs_app()->file);
                return OGS_ERROR;
            }
            pim.configured = !none;
        } else if (!strcmp(key, "pdu_session_pim")) {
            pim.pdu_session_pim = ogs_yaml_iter_bool(&mc_iter);
        } else {
            ogs_warn("unknown key `upf.ip_multicast.%s`", key);
        }
    }

    if (!pim.hello_interval)
        pim.hello_interval = PIM_DEFAULT_HELLO;
    if (!pim.join_prune_interval)
        pim.join_prune_interval = PIM_DEFAULT_JOIN_PRUNE;
    if (!pim.register_suppression)
        pim.register_suppression = PIM_DEFAULT_REGISTER_SUPPRESSION;
    if (!pim.register_probe)
        pim.register_probe = PIM_DEFAULT_REGISTER_PROBE;

    return OGS_OK;
}

/* ---- the messages -------------------------------------------------------------------------------------------------------- */

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = v >> 8;
    p[1] = v & 0xff;
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, v >> 16);
    put16(p + 2, v & 0xffff);
}

static int family_of(const ogs_ip_t *ip)
{
    return ip->ipv6 ? V6 : V4;
}

static int address_len(int family)
{
    return family == V6 ? OGS_IPV6_LEN : OGS_IPV4_LEN;
}

static const uint8_t *address_octets(const ogs_ip_t *ip)
{
    return ip->ipv6 ? ip->addr6 : (const uint8_t *)&ip->addr;
}

/* The holdtime of a message is 3.5 times its period (RFC 7761 clause 4.11) */
static uint16_t holdtime(int period)
{
    return (uint16_t)(period * 7 / 2);
}

/* The holdtime of a neighbor whose Hello has no Holdtime option: 3.5 times the Hello period of RFC 7761 clause 4.11 */
static uint16_t holdtime_default(void)
{
    return holdtime(PIM_DEFAULT_HELLO);
}

/* The Encoded-Unicast, Encoded-Group and Encoded-Source address formats of RFC 7761 clause 4.9.1 */
static uint8_t *put_unicast(uint8_t *p, int family, const ogs_ip_t *ip)
{
    *p++ = family == V6 ? PIM_FAMILY_IPV6 : PIM_FAMILY_IPV4;
    *p++ = 0;
    memcpy(p, address_octets(ip), address_len(family));
    return p + address_len(family);
}

static uint8_t *put_group(uint8_t *p, int family, const ogs_ip_t *group)
{
    *p++ = family == V6 ? PIM_FAMILY_IPV6 : PIM_FAMILY_IPV4;
    *p++ = 0;
    *p++ = 0;
    *p++ = address_len(family) * 8;
    memcpy(p, address_octets(group), address_len(family));
    return p + address_len(family);
}

static uint8_t *put_source(uint8_t *p, int family, const ogs_ip_t *source, uint8_t flags)
{
    *p++ = family == V6 ? PIM_FAMILY_IPV6 : PIM_FAMILY_IPV4;
    *p++ = 0;
    *p++ = flags;
    *p++ = address_len(family) * 8;
    memcpy(p, address_octets(source), address_len(family));
    return p + address_len(family);
}

static uint16_t checksum(const uint8_t *data, size_t len)
{
    uint32_t sum = 0;
    size_t i;

    for (i = 0; i + 1 < len; i += 2)
        sum += (data[i] << 8) | data[i + 1];
    if (len & 1)
        sum += data[len - 1] << 8;
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return (uint16_t)~sum;
}

/* The message goes to ALL-PIM-ROUTERS on the N6 interface, with the TTL 1. IPv6: the kernel makes the checksum (IPV6_CHECKSUM). */
static void send_message(int family, uint8_t *msg, size_t len)
{
    ssize_t sent;

    if (family == V4) {
        struct sockaddr_in to;

        put16(msg + 2, checksum(msg, len));
        memset(&to, 0, sizeof(to));
        to.sin_family = AF_INET;
        inet_pton(AF_INET, "224.0.0.13", &to.sin_addr);
        sent = sendto(pim.fd[V4], msg, len, 0, (struct sockaddr *)&to, sizeof(to));
    } else {
        struct sockaddr_in6 to;

        memset(&to, 0, sizeof(to));
        to.sin6_family = AF_INET6;
        inet_pton(AF_INET6, "ff02::d", &to.sin6_addr);
        to.sin6_scope_id = pim.ifindex;
        sent = sendto(pim.fd[V6], msg, len, 0, (struct sockaddr *)&to, sizeof(to));
    }
    if (sent < 0)
        ogs_warn("PIM message of %d octets on %s failed: %s", (int)len, pim.dev, strerror(errno));
}

static void send_hello(int family)
{
    uint8_t msg[32], *p = msg;

    *p++ = (PIM_VERSION << 4) | PIM_HELLO;
    *p++ = 0;
    put16(p, 0);
    p += 2;
    put16(p, PIM_OPTION_HOLDTIME);
    put16(p + 2, 2);
    put16(p + 4, holdtime(pim.hello_interval));
    p += 6;
    put16(p, PIM_OPTION_DR_PRIORITY);
    put16(p + 2, 4);
    put32(p + 4, 1);
    p += 8;
    put16(p, PIM_OPTION_GENERATION);
    put16(p + 2, 4);
    put32(p + 4, pim.generation_id);
    p += 8;
    send_message(family, msg, p - msg);
}

/* One Join/Prune message of one group: the entries to join and the entries to prune, for the upstream neighbor. Returns the length. */
static size_t build_join_prune(uint8_t *msg, int family, const ogs_ip_t *neighbor, const ogs_ip_t *group,
        pim_entry_t **join, int num_join, pim_entry_t **prune, int num_prune)
{
    uint8_t *p = msg;
    int i;

    if (num_join + num_prune == 0 || 4 + 2 + address_len(family) + 4 + 4 + address_len(family) + 4 +
            (num_join + num_prune) * (4 + address_len(family)) > PIM_MAX_MESSAGE)
        return 0;

    *p++ = (PIM_VERSION << 4) | PIM_JOIN_PRUNE;
    *p++ = 0;
    put16(p, 0);
    p += 2;
    p = put_unicast(p, family, neighbor);
    *p++ = 0;
    *p++ = 1;
    put16(p, holdtime(pim.join_prune_interval));
    p += 2;
    p = put_group(p, family, group);
    put16(p, num_join);
    put16(p + 2, num_prune);
    p += 4;
    for (i = 0; i < num_join; i++)
        p = put_source(p, family, &join[i]->source, join[i]->any ? (PIM_SOURCE_S | PIM_SOURCE_W | PIM_SOURCE_R) : PIM_SOURCE_S);
    for (i = 0; i < num_prune; i++)
        p = put_source(p, family, &prune[i]->source, prune[i]->any ? (PIM_SOURCE_S | PIM_SOURCE_W | PIM_SOURCE_R) : PIM_SOURCE_S);
    return p - msg;
}

/*
 * The Join/Prune goes to the neighbor of the N6 interface.
 * Basis: 3GPP TS 23.316 V19.3.0, clause 7.7.1.1.3.
 */
static void send_join_prune(int family, const ogs_ip_t *group, pim_entry_t **join, int num_join, pim_entry_t **prune, int num_prune)
{
    uint8_t msg[PIM_MAX_MESSAGE];
    const ogs_ip_t *neighbor;
    size_t len;

    if (!pim.open)
        return;
    neighbor = pim.has_upstream[family] ? &pim.upstream[family] : pim.has_neighbor[family] ? &pim.neighbor[family] : NULL;
    if (!neighbor) {
        ogs_debug("PIM: no neighbor on %s to send the Join/Prune to", pim.dev);
        return;
    }
    len = build_join_prune(msg, family, neighbor, group, join, num_join, prune, num_prune);
    if (len)
        send_message(family, msg, len);
}

/* The PDU session whose address is the source of a flow: the PIM neighbor of the Join is the UE, whose address is the source */
static upf_sess_t *session_of_source(const ogs_ip_t *source)
{
    if (!pim.pdu_session_pim)
        return NULL;
    return source->ipv6 ? upf_sess_find_by_ipv6((uint32_t *)source->addr6) : upf_sess_find_by_ipv4(source->addr);
}

/*
 * The Join/Prune goes down the PDU session of the source, as an IP packet from the gateway of the PDU session to ALL-PIM-ROUTERS, with the
 * TTL 1: the UE of the PDU session is the PIM neighbor.
 * Basis: 3GPP TS 23.501 V19.9.0, clause 5.8.2.13.3.1.
 */
static void send_to_session(int family, const ogs_ip_t *group, pim_entry_t *entry, bool join)
{
    uint8_t packet[PIM_MAX_MESSAGE + 48], msg[PIM_MAX_MESSAGE];
    upf_sess_t *sess = session_of_source(&entry->source);
    const uint32_t *gw = NULL;
    size_t len;

    if (!sess) {
        ogs_debug("PIM: the PDU session of the source is gone");
        return;
    }
    if (family == V4 && sess->ipv4 && sess->ipv4->subnet)
        gw = sess->ipv4->subnet->gw.sub;
    else if (family == V6 && sess->ipv6 && sess->ipv6->subnet)
        gw = sess->ipv6->subnet->gw.sub;
    if (!gw) {
        ogs_warn("PIM: the PDU session of the source has no gateway address to send from");
        return;
    }
    len = build_join_prune(msg, family, &entry->source, group, join ? &entry : NULL, join ? 1 : 0, join ? NULL : &entry, join ? 0 : 1);
    if (!len)
        return;

    if (family == V4) {
        struct in_addr dst;

        inet_pton(AF_INET, "224.0.0.13", &dst);
        put16(msg + 2, checksum(msg, len));
        packet[0] = 0x45;
        packet[1] = 0xc0;
        put16(packet + 2, 20 + len);
        put16(packet + 4, 0);
        put16(packet + 6, 0);
        packet[8] = 1;
        packet[9] = PIM_PROTOCOL;
        put16(packet + 10, 0);
        memcpy(packet + 12, gw, 4);
        memcpy(packet + 16, &dst, 4);
        put16(packet + 10, checksum(packet, 20));
        memcpy(packet + 20, msg, len);
        len += 20;
    } else {
        uint8_t pseudo[PIM_MAX_MESSAGE + 40];

        packet[0] = 0x6e;
        packet[1] = packet[2] = packet[3] = 0;
        put16(packet + 4, len);
        packet[6] = PIM_PROTOCOL;
        packet[7] = 1;
        memcpy(packet + 8, gw, 16);
        inet_pton(AF_INET6, "ff02::d", packet + 24);
        memcpy(pseudo, packet + 8, 32);
        put32(pseudo + 32, len);
        pseudo[36] = pseudo[37] = pseudo[38] = 0;
        pseudo[39] = PIM_PROTOCOL;
        memcpy(pseudo + 40, msg, len);
        put16(msg + 2, checksum(pseudo, len + 40));
        memcpy(packet + 40, msg, len);
        len += 40;
    }
    upf_gtpv1_send_to_session(sess, packet, len);
}

/* ---- the state ----------------------------------------------------------------------------------------------------------- */

static bool ip_equal(const ogs_ip_t *a, const ogs_ip_t *b)
{
    if (a->ipv4 != b->ipv4 || a->ipv6 != b->ipv6)
        return false;
    return a->ipv4 ? a->addr == b->addr : memcmp(a->addr6, b->addr6, OGS_IPV6_LEN) == 0;
}

static pim_entry_t *entry_find(const ogs_ip_t *group, bool any, const ogs_ip_t *source)
{
    pim_entry_t *entry = NULL;

    ogs_list_for_each(&entry_list, entry)
        if (ip_equal(&entry->group, group) && entry->any == any && ip_equal(&entry->source, source))
            return entry;
    return NULL;
}

/* The TUN device that the UPF reads the traffic of the PDU sessions from: where the multicast route of a flow ends */
static const char *tun_device(void)
{
    ogs_pfcp_dev_t *dev = NULL;

    if (upf_self()->mbs_multicastrouter_output_interface[0])
        return upf_self()->mbs_multicastrouter_output_interface;
    ogs_list_for_each(&ogs_pfcp_self()->dev_list, dev)
        if (!dev->is_tap)
            return dev->ifname;
    return "ogstun";
}

/*
 * The N6 interface is an input of the kernel multicast router (the one of the MBS sessions when they started it, or one that the PIM
 * function starts), and the TUN device is its output: what the PIM function joins on N6 is routed to the TUN device, which is where
 * the UPF reads the traffic that it replicates to the PDU sessions.
 */
static bool router_input(void)
{
    if (pim.has_input)
        return true;
    if (!pim.configured)
        return false;
    if (!multicastrouter_ready()) {
        if (multicastrouter_init(pim.dev, tun_device()) != OGS_OK) {
            ogs_error("PIM: the multicast router for the traffic of N6 did not start");
            return false;
        }
        pim.router_owner = true;
    }
    pim.input = multicastrouter_input_add(pim.dev);
    if (pim.input < 0) {
        ogs_error("PIM: %s is not an input of the multicast router", pim.dev);
        return false;
    }
    pim.has_input = true;
    return true;
}

/*
 * The UPF is the PIM router closest to the UE and receives the multicast packets of a flow that it has joined: the kernel multicast
 * route of the flow, from the N6 interface to the TUN device, is there as long as the entry is. A flow for any source is the route
 * for the group from any source (the entry is the (*,G) one of the rendezvous point), a flow of a source is the (S,G) route.
 * Basis: 3GPP TS 29.561 V19.7.0, clause 15.2.
 */
static void entry_route(pim_entry_t *entry, bool add)
{
    int family = entry->group.ipv6 ? AF_INET6 : AF_INET;
    const void *source = entry->any ? NULL : address_octets(&entry->source);

    if (add) {
        if (entry->routed || entry->to_session || !router_input())
            return;
        if (multicastrouter_route(pim.input, family, source, address_octets(&entry->group)) == OGS_OK)
            entry->routed = true;
        else
            ogs_warn("PIM: the multicast route of the flow was not made, its traffic does not reach the UPF");
    } else if (entry->routed) {
        multicastrouter_unroute(pim.input, family, source, address_octets(&entry->group));
        entry->routed = false;
    }
}

/*
 * The flows of the group changed: the entries that are new are joined, the ones that went are pruned, in one Join/Prune message.
 * The (*,G) entry of a flow for any source needs the rendezvous point of the family; without it nothing is signalled for the flow.
 * The sources that an EXCLUDE request blocks are not signalled on N6: the PFCP sessions filter them (clause 5.25 of TS 29.244).
 * Basis: 3GPP TS 23.316 V19.3.0, clause 7.7.1.1.3.
 */
void upf_pim_group_changed(const ogs_ip_t *group, const upf_pim_flows_t *wanted)
{
    pim_entry_t *entry = NULL, *next = NULL;
    pim_entry_t *join[UPF_PIM_MAX_SOURCES + 1], *prune[UPF_PIM_MAX_SOURCES + 1];
    pim_entry_t *n6_join[UPF_PIM_MAX_SOURCES + 1], *n6_prune[UPF_PIM_MAX_SOURCES + 1];
    int num_join = 0, num_prune = 0, n6_num_join = 0, n6_num_prune = 0, family, i;
    ogs_ip_t source[UPF_PIM_MAX_SOURCES + 1];
    int num_wanted = 0;
    bool wanted_any = false;

    if (!pim.ready)
        return;
    family = family_of(group);

    if (wanted->any) {
        if (pim.has_rp[family]) {
            source[num_wanted++] = pim.rp[family];
            wanted_any = true;
        } else {
            ogs_debug("PIM: a flow for any source and no rendezvous point of the family: not signalled on N6");
        }
    } else {
        for (i = 0; i < wanted->num_of_source && num_wanted < UPF_PIM_MAX_SOURCES; i++)
            source[num_wanted++] = wanted->source[i];
    }

    ogs_list_for_each(&entry_list, entry)
        entry->marked = false;
    for (i = 0; i < num_wanted; i++) {
        entry = entry_find(group, wanted_any, &source[i]);
        if (entry) {
            entry->marked = true;
            continue;
        }
        entry = ogs_calloc(1, sizeof(*entry));
        ogs_assert(entry);
        entry->group = *group;
        entry->any = wanted_any;
        entry->source = source[i];
        entry->marked = true;
        entry->to_session = !wanted_any && session_of_source(&source[i]) != NULL;
        ogs_list_add(&entry_list, entry);
        entry_route(entry, true);
        join[num_join++] = entry;
    }
    ogs_list_for_each_safe(&entry_list, next, entry)
        if (ip_equal(&entry->group, group) && !entry->marked && num_prune < UPF_PIM_MAX_SOURCES)
            prune[num_prune++] = entry;

    /* the entries of a source that is a PDU session go down that PDU session, one message for each; the others go to N6 */
    for (i = 0; i < num_join; i++) {
        if (join[i]->to_session)
            send_to_session(family, group, join[i], true);
        else
            n6_join[n6_num_join++] = join[i];
    }
    for (i = 0; i < num_prune; i++) {
        if (prune[i]->to_session)
            send_to_session(family, group, prune[i], false);
        else
            n6_prune[n6_num_prune++] = prune[i];
    }
    send_join_prune(family, group, n6_join, n6_num_join, n6_prune, n6_num_prune);

    for (i = 0; i < num_prune; i++) {
        entry_route(prune[i], false);
        ogs_list_remove(&entry_list, prune[i]);
        ogs_free(prune[i]);
    }
}

/* The Joins that are held go again before their holdtime ends: every entry of the groups, a message for each group */
static void refresh_all(void)
{
    pim_entry_t *entry = NULL, *other = NULL;
    pim_entry_t *join[UPF_PIM_MAX_SOURCES + 1];
    int num_join, i, k;

    ogs_list_for_each(&entry_list, entry)
        entry->marked = false;
    ogs_list_for_each(&entry_list, entry) {
        if (entry->marked)
            continue;
        num_join = 0;
        ogs_list_for_each(&entry_list, other) {
            if (!other->marked && ip_equal(&other->group, &entry->group) && num_join < UPF_PIM_MAX_SOURCES) {
                other->marked = true;
                join[num_join++] = other;
            }
        }
        /* the entries of a source that is a PDU session go down that PDU session, a message for each */
        for (i = 0, k = 0; i < num_join; i++) {
            if (join[i]->to_session)
                send_to_session(family_of(&entry->group), &entry->group, join[i], true);
            else
                join[k++] = join[i];
        }
        num_join = k;
        if (num_join)
            send_join_prune(family_of(&entry->group), &entry->group, join, num_join, NULL, 0);
    }
}

/* ---- the Register messages of the designated router ---------------------------------------------------------------------- */

/*
 * The UPF is the designated router of the PDU sessions: the multicast traffic that a UE sends for a group that has a rendezvous point
 * (not a link-local or a source specific group) goes to the rendezvous point in Register messages, a unicast PIM message that holds the
 * packet. The state of each (S,G) is the one of the register state machine of RFC 7761 clause 4.4.1: Join (the packets are
 * sent in Register messages), Prune (a Register-Stop came: nothing is sent until the Register-Stop timer ends, then a Null-Register
 * is sent to probe) and Join-Pending (the probe is out: the packets are sent in Register messages again until the probe time ends or a
 * Register-Stop comes). An (S,G) that sends nothing for the keepalive period is forgotten.
 * Basis: 3GPP TS 29.561 V19.7.0, clause 15.2.
 */
enum { REG_JOIN, REG_PRUNE, REG_JOIN_PENDING };

typedef struct register_entry_s {
    ogs_lnode_t lnode;
    int         family;
    ogs_ip_t    source;
    ogs_ip_t    group;
    int         state;
    ogs_timer_t *t_stop;        /* the Register-Stop timer */
    ogs_timer_t *t_keepalive;
} register_entry_t;

static ogs_list_t register_list;
static int num_register;

/* The group of a packet that the rendezvous point takes: not the link-local control groups, nor an interface-local one, nor a
 * source specific group (232.0.0.0/8, ff3x::/32) */
static bool register_group(int family, const uint8_t *dst)
{
    if (family == V4) {
        if ((dst[0] & 0xf0) != 0xe0)
            return false;
        if (dst[0] == 224 && dst[1] == 0 && dst[2] == 0)
            return false;
        return dst[0] != 232;
    }
    if (dst[0] != 0xff || (dst[1] & 0x0f) <= 2)
        return false;
    return !((dst[1] >> 4) == 3 && dst[2] == 0 && dst[3] == 0);
}

static void register_remove(register_entry_t *entry)
{
    ogs_timer_delete(entry->t_stop);
    ogs_timer_delete(entry->t_keepalive);
    ogs_list_remove(&register_list, entry);
    num_register--;
    ogs_free(entry);
}

static void register_keepalive_cb(void *data)
{
    register_remove(data);
}

/* The PIM header of a Register message and its flags: the Border bit is 0, the Null-Register bit is set for a probe */
static void register_header(uint8_t *msg, bool null)
{
    msg[0] = (PIM_VERSION << 4) | PIM_REGISTER;
    msg[1] = 0;
    put16(msg + 2, 0);
    msg[4] = null ? 0x40 : 0;
    msg[5] = msg[6] = msg[7] = 0;
}

/* The address that the Register messages of IPv6 are sent from: the one that the route to the rendezvous point selects. Their checksum has
 * the pseudo-header and the first 8 octets only (RFC 7761 clause 4.9), and the kernel cannot make it. */
static bool register6_source(void)
{
    struct sockaddr_in6 to, from;
    socklen_t len = sizeof(from);
    int fd;

    if (pim.has_register6_source)
        return true;
    fd = socket(AF_INET6, SOCK_DGRAM, 0);
    if (fd < 0)
        return false;
    setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, pim.dev, strlen(pim.dev) + 1);
    memset(&to, 0, sizeof(to));
    to.sin6_family = AF_INET6;
    to.sin6_port = htons(9);
    memcpy(&to.sin6_addr, pim.rp[V6].addr6, OGS_IPV6_LEN);
    if (connect(fd, (struct sockaddr *)&to, sizeof(to)) < 0 || getsockname(fd, (struct sockaddr *)&from, &len) < 0) {
        ogs_closesocket(fd);
        return false;
    }
    ogs_closesocket(fd);
    pim.register6_source = from.sin6_addr;
    pim.has_register6_source = true;
    return true;
}

/* A Register message for \p entry that holds the packet of the UE; a Null-Register holds the dummy IP header of the (S,G) */
static void register_send(const register_entry_t *entry, const uint8_t *packet, size_t len, bool null)
{
    uint8_t msg[8 + PIM_MAX_MESSAGE], dummy[40];
    ssize_t sent;

    if (null) {
        if (entry->family == V4) {
            memset(dummy, 0, 20);
            dummy[0] = 0x45;
            put16(dummy + 2, 20);
            dummy[8] = 1;
            dummy[9] = PIM_PROTOCOL;
            memcpy(dummy + 12, address_octets(&entry->source), 4);
            memcpy(dummy + 16, address_octets(&entry->group), 4);
            put16(dummy + 10, checksum(dummy, 20));
            len = 20;
        } else {
            memset(dummy, 0, 40);
            dummy[0] = 0x60;
            dummy[6] = 59;      /* no next header */
            dummy[7] = 1;
            memcpy(dummy + 8, address_octets(&entry->source), 16);
            memcpy(dummy + 24, address_octets(&entry->group), 16);
            len = 40;
        }
        packet = dummy;
    }
    if (len > PIM_MAX_MESSAGE) {
        ogs_debug("PIM: the packet of %d octets is too long for a Register message", (int)len);
        return;
    }
    register_header(msg, null);
    memcpy(msg + 8, packet, len);

    if (entry->family == V4) {
        struct sockaddr_in to;

        put16(msg + 2, checksum(msg, 8));
        memset(&to, 0, sizeof(to));
        to.sin_family = AF_INET;
        to.sin_addr.s_addr = pim.rp[V4].addr;
        sent = sendto(pim.fd[V4], msg, 8 + len, 0, (struct sockaddr *)&to, sizeof(to));
    } else {
        struct sockaddr_in6 to;
        uint8_t pseudo[40 + 8];

        if (pim.fd_register6 < 0 || !register6_source())
            return;
        memset(pseudo, 0, sizeof(pseudo));
        memcpy(pseudo, &pim.register6_source, 16);
        memcpy(pseudo + 16, pim.rp[V6].addr6, 16);
        put32(pseudo + 32, 8);
        pseudo[39] = PIM_PROTOCOL;
        memcpy(pseudo + 40, msg, 8);
        put16(msg + 2, checksum(pseudo, sizeof(pseudo)));
        memset(&to, 0, sizeof(to));
        to.sin6_family = AF_INET6;
        memcpy(&to.sin6_addr, pim.rp[V6].addr6, OGS_IPV6_LEN);
        sent = sendto(pim.fd_register6, msg, 8 + len, 0, (struct sockaddr *)&to, sizeof(to));
    }
    if (sent < 0)
        ogs_warn("PIM Register of %d octets to the rendezvous point failed: %s", (int)len, strerror(errno));
}

/* The Register-Stop timer of RFC 7761 clause 4.4.1 after a Register-Stop: a random time of 0.5 to 1.5 times the suppression time,
 * less the probe time, so that the Null-Register goes the probe time before the suppression ends */
static void register_start_stop_timer(register_entry_t *entry)
{
    uint32_t r;
    int ms;

    ogs_random(&r, sizeof(r));
    ms = (int)((500 + r % 1000) * (int64_t)pim.register_suppression) - pim.register_probe * 1000;
    if (ms < 1000)
        ms = 1000;
    ogs_timer_start(entry->t_stop, ogs_time_from_msec(ms));
}

static void register_stop_timer_cb(void *data)
{
    register_entry_t *entry = data;

    if (entry->state == REG_PRUNE) {
        register_send(entry, NULL, 0, true);
        entry->state = REG_JOIN_PENDING;
        ogs_timer_start(entry->t_stop, ogs_time_from_sec(pim.register_probe));
    } else if (entry->state == REG_JOIN_PENDING) {
        entry->state = REG_JOIN;
    }
}

static register_entry_t *register_find(int family, const uint8_t *source, const uint8_t *group)
{
    register_entry_t *entry = NULL;
    size_t len = address_len(family);

    ogs_list_for_each(&register_list, entry)
        if (entry->family == family && !memcmp(address_octets(&entry->source), source, len) &&
                !memcmp(address_octets(&entry->group), group, len))
            return entry;
    return NULL;
}

/*
 * The multicast packet of a UE that goes to N6: for a group that has a rendezvous point it goes to the rendezvous point in a Register message
 * while the (S,G) is in the state Join or Join-Pending, and it is not sent on N6 itself. Returns true when the packet is taken.
 * Basis: 3GPP TS 29.561 V19.7.0, clause 15.2.
 */
bool upf_pim_register_uplink(const uint8_t *packet, size_t len)
{
    register_entry_t *entry;
    const uint8_t *source, *group;
    int family;

    if (!pim.open || len < 20)
        return false;
    if ((packet[0] >> 4) == 4) {
        family = V4;
        source = packet + 12;
        group = packet + 16;
    } else if ((packet[0] >> 4) == 6 && len >= 40) {
        family = V6;
        source = packet + 8;
        group = packet + 24;
    } else {
        return false;
    }
    if (!pim.has_rp[family] || !register_group(family, group))
        return false;

    entry = register_find(family, source, group);
    if (!entry) {
        if (num_register >= PIM_MAX_REGISTERS)
            return false;
        entry = ogs_calloc(1, sizeof(*entry));
        ogs_assert(entry);
        entry->family = family;
        entry->source.ipv4 = family == V4;
        entry->source.ipv6 = family == V6;
        entry->source.len = address_len(family);
        memcpy(family == V4 ? (void *)&entry->source.addr : (void *)entry->source.addr6, source, address_len(family));
        entry->group = entry->source;
        memcpy(family == V4 ? (void *)&entry->group.addr : (void *)entry->group.addr6, group, address_len(family));
        entry->state = REG_JOIN;
        entry->t_stop = ogs_timer_add(ogs_app()->timer_mgr, register_stop_timer_cb, entry);
        entry->t_keepalive = ogs_timer_add(ogs_app()->timer_mgr, register_keepalive_cb, entry);
        ogs_assert(entry->t_stop && entry->t_keepalive);
        ogs_list_add(&register_list, entry);
        num_register++;
    }
    ogs_timer_start(entry->t_keepalive, ogs_time_from_sec(PIM_KEEPALIVE_PERIOD));

    if (entry->state != REG_PRUNE)
        register_send(entry, packet, len, false);
    return true;
}

/* A Register-Stop for (S,G), or for (*,G) with the source 0: the entries of the group stop sending Register messages for a time */
static void register_stop_received(int family, const uint8_t *msg, size_t len, const ogs_ip_t *from)
{
    register_entry_t *entry = NULL, *next = NULL;
    size_t alen = address_len(family);
    const uint8_t *group, *source;
    bool wildcard = true;
    size_t i;

    /* the Encoded-Group address, then the Encoded-Unicast address of the source */
    if (len < 4 + 4 + alen + 2 + alen || !pim.has_rp[family] || !ip_equal(from, &pim.rp[family]))
        return;
    group = msg + 4 + 4;
    source = msg + 4 + 4 + alen + 2;
    for (i = 0; i < alen; i++)
        if (source[i])
            wildcard = false;

    ogs_list_for_each_safe(&register_list, next, entry) {
        if (entry->family != family || memcmp(address_octets(&entry->group), group, alen))
            continue;
        if (!wildcard && memcmp(address_octets(&entry->source), source, alen))
            continue;
        if (entry->state == REG_PRUNE)
            ogs_timer_stop(entry->t_stop);
        entry->state = REG_PRUNE;
        register_start_stop_timer(entry);
    }
}

/* ---- the neighbors and the timers ---------------------------------------------------------------------------------------- */

static void refresh_timer_cb(void *data)
{
    refresh_all();
    ogs_timer_start(pim.t_refresh, ogs_time_from_sec(pim.join_prune_interval));
}

/* The holdtime of the neighbor that was learned from its Hello ended without another Hello: the neighbor is gone */
static void neighbor_timer_cb(void *data)
{
    int family = (int)(intptr_t)data;

    ogs_info("PIM: the holdtime of the neighbor on %s ended", pim.dev);
    pim.has_neighbor[family] = false;
    pim.has_neighbor_generation[family] = false;
}

static void hello_timer_cb(void *data)
{
    if (pim.fd[V4] >= 0)
        send_hello(V4);
    if (pim.fd[V6] >= 0)
        send_hello(V6);
    ogs_timer_start(pim.t_hello, ogs_time_from_sec(pim.hello_interval));
}

/* The options of a Hello message (RFC 7761 clause 4.9.2) that the UPF reads: the holdtime and the Generation ID, when they are there */
static void parse_hello(const uint8_t *msg, size_t len, bool *has_holdtime, uint16_t *hold, bool *has_generation, uint32_t *generation)
{
    size_t off = 4;

    *has_holdtime = *has_generation = false;
    while (off + 4 <= len) {
        uint16_t type = (msg[off] << 8) | msg[off + 1], olen = (msg[off + 2] << 8) | msg[off + 3];

        if (off + 4 + olen > len)
            break;
        if (type == PIM_OPTION_HOLDTIME && olen == 2) {
            *has_holdtime = true;
            *hold = (msg[off + 4] << 8) | msg[off + 5];
        } else if (type == PIM_OPTION_GENERATION && olen == 4) {
            *has_generation = true;
            *generation = ((uint32_t)msg[off + 4] << 24) | (msg[off + 5] << 16) | (msg[off + 6] << 8) | msg[off + 7];
        }
        off += 4 + olen;
    }
}

/*
 * The Hello of a neighbor: the neighbor that the Joins go to, when the configuration does not give one. The first router that says
 * Hello is the neighbor, as long as its holdtime has not ended (a Hello with the holdtime 0xffff does not end, one with 0 ends it) and its
 * Generation ID is the same; the Joins that are held go to the neighbor again when it is new or when its Generation ID has changed,
 * because the neighbor started again and has lost them. The neighbor of the configuration keeps its place and gets the Joins again
 * when its Generation ID has changed.
 * Basis: 3GPP TS 29.561 V19.7.0, clause 15.2.
 */
static void recv_cb(short when, ogs_socket_t fd, void *data)
{
    uint8_t buf[PIM_MAX_MESSAGE];
    struct sockaddr_storage from;
    socklen_t fromlen = sizeof(from);
    ssize_t n;
    int family = (int)(intptr_t)data;
    const uint8_t *pim_msg = buf;
    ogs_ip_t source;
    bool learned = false, changed = false;
    bool has_holdtime, has_generation;
    uint16_t hold = 0;
    uint32_t generation = 0;

    n = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fromlen);
    if (n < 4)
        return;
    memset(&source, 0, sizeof(source));
    if (family == V4) {
        size_t ihl = (buf[0] & 0x0f) * 4;

        if (n <= (ssize_t)ihl)
            return;
        source.ipv4 = 1;
        source.len = OGS_IPV4_LEN;
        memcpy(&source.addr, buf + 12, OGS_IPV4_LEN);
        pim_msg = buf + ihl;
        n -= ihl;
    } else {
        source.ipv6 = 1;
        source.len = OGS_IPV6_LEN;
        memcpy(source.addr6, &((struct sockaddr_in6 *)&from)->sin6_addr, OGS_IPV6_LEN);
    }
    if ((pim_msg[0] >> 4) != PIM_VERSION)
        return;
    if ((pim_msg[0] & 0x0f) == PIM_REGISTER_STOP) {
        register_stop_received(family, pim_msg, n, &source);
        return;
    }
    if ((pim_msg[0] & 0x0f) != PIM_HELLO)
        return;
    parse_hello(pim_msg, n, &has_holdtime, &hold, &has_generation, &generation);

    if (pim.has_upstream[family]) {
        if (!ip_equal(&pim.upstream[family], &source))
            return;                         /* another router of the link: the Joins go to the one of the configuration */
    } else {
        if (!pim.has_neighbor[family]) {
            pim.neighbor[family] = source;
            pim.has_neighbor[family] = true;
            pim.has_neighbor_generation[family] = false;
            learned = true;
        } else if (!ip_equal(&pim.neighbor[family], &source)) {
            return;                         /* another router of the link: the neighbor that is there keeps its place */
        }
        if (has_holdtime && hold == 0) {
            /* RFC 7761 clause 4.3.1: a Hello with the holdtime 0 says that the neighbor is going down */
            ogs_timer_stop(pim.t_neighbor[family]);
            pim.has_neighbor[family] = false;
            pim.has_neighbor_generation[family] = false;
            return;
        }
        if (!has_holdtime)
            hold = holdtime_default();
        if (hold == 0xffff)
            ogs_timer_stop(pim.t_neighbor[family]);
        else
            ogs_timer_start(pim.t_neighbor[family], ogs_time_from_sec(hold));
    }

    if (has_generation) {
        changed = pim.has_neighbor_generation[family] && pim.neighbor_generation[family] != generation;
        pim.neighbor_generation[family] = generation;
        pim.has_neighbor_generation[family] = true;
    }
    if (learned || changed)
        refresh_all();
}

static ogs_socket_t open_socket(int family)
{
    ogs_socket_t fd;
    int ttl = 1, off = 0, offset = 2;

    fd = socket(family == V4 ? AF_INET : AF_INET6, SOCK_RAW, PIM_PROTOCOL);
    if (fd < 0) {
        ogs_error("PIM: socket on %s: %s", pim.dev, strerror(errno));
        return -1;
    }
    if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, pim.dev, strlen(pim.dev) + 1) < 0)
        ogs_warn("PIM: SO_BINDTODEVICE %s: %s", pim.dev, strerror(errno));
    if (family == V4) {
        struct ip_mreqn mreq;

        memset(&mreq, 0, sizeof(mreq));
        inet_pton(AF_INET, "224.0.0.13", &mreq.imr_multiaddr);
        mreq.imr_ifindex = pim.ifindex;
        setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &mreq, sizeof(mreq));
        setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
        setsockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &off, sizeof(off));
        if (setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) < 0)
            ogs_warn("PIM: ALL-PIM-ROUTERS on %s: %s", pim.dev, strerror(errno));
    } else {
        struct ipv6_mreq mreq;

        memset(&mreq, 0, sizeof(mreq));
        inet_pton(AF_INET6, "ff02::d", &mreq.ipv6mr_multiaddr);
        mreq.ipv6mr_interface = pim.ifindex;
        setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_IF, &pim.ifindex, sizeof(pim.ifindex));
        setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, &ttl, sizeof(ttl));
        setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_LOOP, &off, sizeof(off));
        setsockopt(fd, IPPROTO_IPV6, IPV6_CHECKSUM, &offset, sizeof(offset));
        if (setsockopt(fd, IPPROTO_IPV6, IPV6_JOIN_GROUP, &mreq, sizeof(mreq)) < 0)
            ogs_warn("PIM: ff02::d on %s: %s", pim.dev, strerror(errno));
    }
    return fd;
}

int upf_pim_open(void)
{
    int family;

    if (!pim.configured && !pim.pdu_session_pim)
        return OGS_OK;

    ogs_list_init(&entry_list);
    pim.ready = true;
    pim.t_refresh = ogs_timer_add(ogs_app()->timer_mgr, refresh_timer_cb, NULL);
    ogs_assert(pim.t_refresh);
    if (!pim.configured) {
        ogs_timer_start(pim.t_refresh, ogs_time_from_sec(pim.join_prune_interval));
        return OGS_OK;
    }

    pim.ifindex = if_nametoindex(pim.dev);
    ogs_random(&pim.generation_id, sizeof(pim.generation_id));
    ogs_list_init(&register_list);
    num_register = 0;
    pim.fd_register6 = -1;
    if (pim.has_rp[V6]) {
        pim.fd_register6 = socket(AF_INET6, SOCK_RAW, PIM_PROTOCOL);
        if (pim.fd_register6 < 0)
            ogs_warn("PIM: socket for the Register messages of IPv6: %s", strerror(errno));
        else
            setsockopt(pim.fd_register6, SOL_SOCKET, SO_BINDTODEVICE, pim.dev, strlen(pim.dev) + 1);
    }

    for (family = V4; family <= V6; family++) {
        pim.fd[family] = open_socket(family);
        if (pim.fd[family] >= 0) {
            pim.poll[family] = ogs_pollset_add(ogs_app()->pollset, OGS_POLLIN, pim.fd[family], recv_cb, (void *)(intptr_t)family);
            ogs_assert(pim.poll[family]);
        }
    }
    if (pim.fd[V4] < 0 && pim.fd[V6] < 0)
        return OGS_ERROR;

    pim.t_hello = ogs_timer_add(ogs_app()->timer_mgr, hello_timer_cb, NULL);
    ogs_assert(pim.t_hello);
    for (family = V4; family <= V6; family++) {
        pim.t_neighbor[family] = ogs_timer_add(ogs_app()->timer_mgr, neighbor_timer_cb, (void *)(intptr_t)family);
        ogs_assert(pim.t_neighbor[family]);
    }
    pim.open = true;

    /* the Hello that says the router is there goes when the UPF starts, then every hello_interval */
    hello_timer_cb(NULL);
    ogs_timer_start(pim.t_refresh, ogs_time_from_sec(pim.join_prune_interval));
    return OGS_OK;
}

void upf_pim_close(void)
{
    pim_entry_t *entry = NULL, *next = NULL;
    int family;

    if (!pim.ready)
        return;
    pim.ready = false;

    ogs_timer_delete(pim.t_refresh);
    if (pim.open) {
        pim.open = false;
        ogs_timer_delete(pim.t_hello);
        ogs_timer_delete(pim.t_neighbor[V4]);
        ogs_timer_delete(pim.t_neighbor[V6]);
        for (family = V4; family <= V6; family++) {
            if (pim.fd[family] < 0)
                continue;
            if (pim.poll[family])
                ogs_pollset_remove(pim.poll[family]);
            ogs_closesocket(pim.fd[family]);
        }
    }
    {
        register_entry_t *reg = NULL, *reg_next = NULL;

        ogs_list_for_each_safe(&register_list, reg_next, reg)
            register_remove(reg);
    }
    if (pim.fd_register6 > 0) {
        ogs_closesocket(pim.fd_register6);
        pim.fd_register6 = -1;
    }
    pim.has_register6_source = false;
    ogs_list_for_each_safe(&entry_list, next, entry) {
        entry_route(entry, false);
        ogs_list_remove(&entry_list, entry);
        ogs_free(entry);
    }
    if (pim.router_owner) {
        pim.router_owner = false;
        multicastrouter_final();
    }
    pim.has_input = false;
}
