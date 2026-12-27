/*
 * The IP multicast signalling of the UPF on N6: see pim.h.
 */

#include "pim.h"
#include "gtp-path.h"

#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define PIM_PROTOCOL            103
#define PIM_VERSION             2
#define PIM_HELLO               0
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
} pim_entry_t;

static struct {
    bool        configured;
    bool        pdu_session_pim;
    bool        ready;
    char        dev[IF_NAMESIZE];
    int         hello_interval;
    int         join_prune_interval;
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
    uint32_t    generation_id;
    ogs_timer_t *t_hello;
    ogs_timer_t *t_refresh;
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
 * join_prune_interval (seconds; 30 and 60 as RFC 7761 clause 4.11 gives them). upf.ip_multicast.pdu_session_pim (default false): the PIM of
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

/* ---- the neighbors and the timers ---------------------------------------------------------------------------------------- */

static void refresh_timer_cb(void *data)
{
    refresh_all();
    ogs_timer_start(pim.t_refresh, ogs_time_from_sec(pim.join_prune_interval));
}

static void hello_timer_cb(void *data)
{
    if (pim.fd[V4] >= 0)
        send_hello(V4);
    if (pim.fd[V6] >= 0)
        send_hello(V6);
    ogs_timer_start(pim.t_hello, ogs_time_from_sec(pim.hello_interval));
}

/* The Hello of a neighbor: the neighbor that the Joins go to, when the configuration does not give one */
static void recv_cb(short when, ogs_socket_t fd, void *data)
{
    uint8_t buf[PIM_MAX_MESSAGE];
    struct sockaddr_storage from;
    socklen_t fromlen = sizeof(from);
    ssize_t n;
    int family = (int)(intptr_t)data;
    const uint8_t *pim_msg = buf;
    ogs_ip_t source;
    bool learned = false;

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
    if ((pim_msg[0] >> 4) != PIM_VERSION || (pim_msg[0] & 0x0f) != PIM_HELLO)
        return;
    if (!pim.has_upstream[family] && (!pim.has_neighbor[family] || !ip_equal(&pim.neighbor[family], &source))) {
        pim.neighbor[family] = source;
        pim.has_neighbor[family] = true;
        learned = true;
    }
    if (learned)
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
        for (family = V4; family <= V6; family++) {
            if (pim.fd[family] < 0)
                continue;
            if (pim.poll[family])
                ogs_pollset_remove(pim.poll[family]);
            ogs_closesocket(pim.fd[family]);
        }
    }
    ogs_list_for_each_safe(&entry_list, next, entry) {
        ogs_list_remove(&entry_list, entry);
        ogs_free(entry);
    }
}
