/*
 * IPTV, the UPF side (TS 29.244 clause 5.25): the IGMP and MLD messages of the UE end in the UPF, which keeps the groups each PFCP
 * session has joined (the DL replication trees) and replicates the downlink IP multicast traffic to them.
 */

#include "ip-multicast.h"
#include "pim.h"

#include "pfcp-path.h"

#include "ogs-pfcp.h"

#include <netinet/ip.h>
#include <netinet/ip6.h>

#define IGMP_PROTOCOL           2
#define IGMP_MEMBERSHIP_QUERY   0x11
#define IGMP_V1_REPORT          0x12
#define IGMP_V2_REPORT          0x16
#define IGMP_V2_LEAVE           0x17
#define IGMP_V3_REPORT          0x22

#define ICMPV6_PROTOCOL         58
#define MLD_QUERY               130
#define MLD_V1_REPORT           131
#define MLD_V1_DONE             132
#define MLD_V2_REPORT           143

/* The group record types of RFC 3376 clause 4.2.12 and RFC 3810 clause 5.2.12 */
enum {
    RECORD_IS_INCLUDE = 1,
    RECORD_IS_EXCLUDE,
    RECORD_TO_INCLUDE,
    RECORD_TO_EXCLUDE,
    RECORD_ALLOW_NEW_SOURCES,
    RECORD_BLOCK_OLD_SOURCES,
};

typedef struct upf_ipmc_record_s {
    ogs_ip_t    group;
    uint8_t     type;
    int         num_of_source;
    ogs_ip_t    source[UPF_IPMC_MAX_SOURCES];
} upf_ipmc_record_t;

/* A PFCP session in a group: the replication tree of the group is the PFCP sessions that are in it */
typedef struct upf_ipmc_member_s {
    ogs_lnode_t     lnode;
    upf_sess_t      *sess;
    ogs_ip_t        group;
    bool            exclude;        /* the EXCLUDE filter mode: every source but the ones listed; the INCLUDE mode: the ones listed */
    int             num_of_source;
    ogs_ip_t        source[UPF_IPMC_MAX_SOURCES];
} upf_ipmc_member_t;

static ogs_list_t member_list;

void upf_ipmc_init(void)
{
    ogs_list_init(&member_list);
}

static void member_remove(upf_ipmc_member_t *member)
{
    ogs_list_remove(&member_list, member);
    ogs_free(member);
}

void upf_ipmc_final(void)
{
    upf_ipmc_member_t *member = NULL, *next = NULL;

    ogs_list_for_each_safe(&member_list, next, member)
        member_remove(member);
}

static bool ip_equal(const ogs_ip_t *a, const ogs_ip_t *b);
static void member_flows(const upf_ipmc_member_t *member, upf_ipmc_flows_t *flows);

/*
 * The flows that all the PFCP sessions receive of the group are the ones that the UPF has to be connected to on N6: they go to PIM,
 * which joins the new ones and prunes the ones that no session receives any more.
 * Basis: 3GPP TS 23.316 V19.3.0, clause 7.7.1.1.3.
 */
static void pim_sync(const ogs_ip_t *group)
{
    upf_ipmc_member_t *member = NULL;
    upf_pim_flows_t *flows;
    int i, j;

    if (!upf_pim_enabled())
        return;
    flows = ogs_calloc(1, sizeof(*flows));
    ogs_assert(flows);
    ogs_list_for_each(&member_list, member) {
        upf_ipmc_flows_t one;

        if (!ip_equal(&member->group, group))
            continue;
        member_flows(member, &one);
        if (one.any)
            flows->any = true;
        for (i = 0; i < one.num_of_source; i++) {
            for (j = 0; j < flows->num_of_source; j++)
                if (ip_equal(&flows->source[j], &one.source[i]))
                    break;
            if (j == flows->num_of_source && flows->num_of_source < UPF_PIM_MAX_SOURCES)
                flows->source[flows->num_of_source++] = one.source[i];
        }
    }
    upf_pim_group_changed(group, flows);
    ogs_free(flows);
}

void upf_ipmc_sess_remove(upf_sess_t *sess)
{
    upf_ipmc_member_t *member = NULL, *next = NULL;

    ogs_list_for_each_safe(&member_list, next, member) {
        if (member->sess == sess) {
            ogs_ip_t group = member->group;

            member_remove(member);
            pim_sync(&group);
        }
    }
}

/* ---- addresses ----------------------------------------------------------------------------------------------------------- */

static void set_ip4(ogs_ip_t *ip, const uint8_t *octets)
{
    memset(ip, 0, sizeof(*ip));
    ip->ipv4 = 1;
    ip->len = OGS_IPV4_LEN;
    memcpy(&ip->addr, octets, OGS_IPV4_LEN);
}

static void set_ip6(ogs_ip_t *ip, const uint8_t *octets)
{
    memset(ip, 0, sizeof(*ip));
    ip->ipv6 = 1;
    ip->len = OGS_IPV6_LEN;
    memcpy(ip->addr6, octets, OGS_IPV6_LEN);
}

static bool ip_equal(const ogs_ip_t *a, const ogs_ip_t *b)
{
    if (a->ipv4 != b->ipv4 || a->ipv6 != b->ipv6)
        return false;
    if (a->ipv4)
        return a->addr == b->addr;
    return memcmp(a->addr6, b->addr6, OGS_IPV6_LEN) == 0;
}

/* Groups that are routed: not the groups of the local network control (224.0.0.0/24), not the scopes of a link or of an interface */
static bool group_is_routed(const ogs_ip_t *group)
{
    if (group->ipv4) {
        uint32_t addr = be32toh(group->addr);

        return (addr >> 28) == 0xe && (addr >> 8) != 0xe00000;
    }
    if (group->ipv6)
        return group->addr6[0] == 0xff && (group->addr6[1] & 0x0f) >= 3;
    return false;
}

/* ---- the packet ---------------------------------------------------------------------------------------------------------- */

static uint16_t be16_at(const uint8_t *p)
{
    return (p[0] << 8) | p[1];
}

static uint32_t sum16(const uint8_t *p, size_t n, uint32_t sum)
{
    while (n > 1) {
        sum += be16_at(p);
        p += 2;
        n -= 2;
    }
    if (n)
        sum += p[0] << 8;
    return sum;
}

static bool checksum_ok(uint32_t sum)
{
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return sum == 0xffff;
}

/* The IP header of the packet: the version (4 or 6), the addresses, the protocol and the payload (past the options and the
 * extension headers of hop-by-hop options and of destination options), or -1 */
static int parse_packet(const uint8_t *data, size_t len, ogs_ip_t *src, ogs_ip_t *dst,
        uint8_t *protocol, const uint8_t **payload, size_t *payload_len)
{
    if (len < 1)
        return -1;

    if ((data[0] >> 4) == 4) {
        size_t header = (data[0] & 0x0f) * 4, total;

        if (len < 20 || header < 20 || len < header)
            return -1;
        total = be16_at(data + 2);
        if (total < header || total > len)
            return -1;
        if (be16_at(data + 6) & 0x3fff)     /* a fragment: more fragments, or an offset */
            return -1;
        *protocol = data[9];
        set_ip4(src, data + 12);
        set_ip4(dst, data + 16);
        *payload = data + header;
        *payload_len = total - header;
        return 4;
    }

    if ((data[0] >> 4) == 6) {
        size_t end, off = 40;
        uint8_t next;

        if (len < 40)
            return -1;
        end = 40 + be16_at(data + 4);
        if (end > len)
            return -1;
        next = data[6];
        while (next == 0 || next == 60) {
            size_t extension;

            if (off + 8 > end)
                return -1;
            extension = (data[off + 1] + 1) * 8;
            if (off + extension > end)
                return -1;
            next = data[off];
            off += extension;
        }
        *protocol = next;
        set_ip6(src, data + 8);
        set_ip6(dst, data + 24);
        *payload = data + off;
        *payload_len = end - off;
        return 6;
    }

    return -1;
}

bool upf_ipmc_is_routed_multicast(const ogs_pkbuf_t *pkbuf)
{
    ogs_ip_t src, dst;
    uint8_t protocol;
    const uint8_t *payload;
    size_t payload_len;

    if (parse_packet(pkbuf->data, pkbuf->len, &src, &dst, &protocol, &payload, &payload_len) < 0)
        return false;
    return group_is_routed(&dst);
}

/* ---- the IGMP and MLD messages ------------------------------------------------------------------------------------------- */

static void record_add_source(upf_ipmc_record_t *record, const ogs_ip_t *source)
{
    if (record->num_of_source < UPF_IPMC_MAX_SOURCES)
        record->source[record->num_of_source++] = *source;
    else
        ogs_warn("The record of the group lists more than %d sources, the others are not handled", UPF_IPMC_MAX_SOURCES);
}

/* A record the message has: the group, the type, and the sources that follow it (the message is shorter than it says: -1) */
static int record_read(upf_ipmc_record_t *record, bool v6, const uint8_t *p, size_t n, size_t *used)
{
    size_t addr_len = v6 ? OGS_IPV6_LEN : OGS_IPV4_LEN;
    size_t header = 4 + addr_len, i, sources, aux;

    if (n < header)
        return -1;
    memset(record, 0, sizeof(*record));
    record->type = p[0];
    aux = p[1] * 4;
    sources = be16_at(p + 2);
    if (v6)
        set_ip6(&record->group, p + 4);
    else
        set_ip4(&record->group, p + 4);
    if (n < header + sources * addr_len + aux)
        return -1;
    for (i = 0; i < sources; i++) {
        ogs_ip_t source;

        if (v6)
            set_ip6(&source, p + header + i * addr_len);
        else
            set_ip4(&source, p + header + i * addr_len);
        record_add_source(record, &source);
    }
    *used = header + sources * addr_len + aux;
    return 0;
}

static void record_simple(upf_ipmc_record_t *record, bool v6, const uint8_t *group, uint8_t type)
{
    memset(record, 0, sizeof(*record));
    record->type = type;
    if (v6)
        set_ip6(&record->group, group);
    else
        set_ip4(&record->group, group);
}

/*
 * The group records of an IGMP message (RFC 2236 and RFC 3376; the version 1 and 2 reports and the leave group message are a
 * record of the EXCLUDE mode with no source, and of the INCLUDE mode with no source) or of an MLD message (RFC 2710 and RFC 3810).
 * Returns the number of records, 0 for a query, and -1 for a message that is not valid.
 */
static int read_records(int version, uint8_t protocol, const ogs_ip_t *src, const ogs_ip_t *dst,
        const uint8_t *p, size_t n, upf_ipmc_record_t *record, int max)
{
    int num = 0;

    if (version == 4) {
        if (protocol != IGMP_PROTOCOL || n < 8 || !checksum_ok(sum16(p, n, 0)))
            return -1;
        switch (p[0]) {
        case IGMP_MEMBERSHIP_QUERY:
            return 0;
        case IGMP_V1_REPORT:
        case IGMP_V2_REPORT:
            record_simple(&record[0], false, p + 4, RECORD_TO_EXCLUDE);
            return 1;
        case IGMP_V2_LEAVE:
            record_simple(&record[0], false, p + 4, RECORD_TO_INCLUDE);
            return 1;
        case IGMP_V3_REPORT: {
            size_t pos = 8, used;
            int count = be16_at(p + 6), i;

            for (i = 0; i < count; i++) {
                upf_ipmc_record_t one;

                if (record_read(&one, false, p + pos, n - pos, &used) < 0)
                    return -1;
                pos += used;
                if (num < max)
                    record[num++] = one;
            }
            return num;
        }
        default:
            return -1;
        }
    }

    if (protocol != ICMPV6_PROTOCOL || n < 8)
        return -1;
    {
        uint8_t pseudo[40];
        uint32_t sum;

        memcpy(pseudo, src->addr6, OGS_IPV6_LEN);
        memcpy(pseudo + 16, dst->addr6, OGS_IPV6_LEN);
        pseudo[32] = (n >> 24) & 0xff;
        pseudo[33] = (n >> 16) & 0xff;
        pseudo[34] = (n >> 8) & 0xff;
        pseudo[35] = n & 0xff;
        pseudo[36] = pseudo[37] = pseudo[38] = 0;
        pseudo[39] = ICMPV6_PROTOCOL;
        sum = sum16(pseudo, sizeof(pseudo), 0);
        if (!checksum_ok(sum16(p, n, sum)))
            return -1;
    }
    switch (p[0]) {
    case MLD_QUERY:
        return 0;
    case MLD_V1_REPORT:
        if (n < 24)
            return -1;
        record_simple(&record[0], true, p + 8, RECORD_TO_EXCLUDE);
        return 1;
    case MLD_V1_DONE:
        if (n < 24)
            return -1;
        record_simple(&record[0], true, p + 8, RECORD_TO_INCLUDE);
        return 1;
    case MLD_V2_REPORT: {
        size_t pos = 8, used;
        int count = be16_at(p + 6), i;

        for (i = 0; i < count; i++) {
            upf_ipmc_record_t one;

            if (record_read(&one, true, p + pos, n - pos, &used) < 0)
                return -1;
            pos += used;
            if (num < max)
                record[num++] = one;
        }
        return num;
    }
    default:
        return -1;
    }
}

/* ---- the groups of a PFCP session ---------------------------------------------------------------------------------------- */

static bool source_listed(const upf_ipmc_member_t *member, const ogs_ip_t *source)
{
    int i;

    for (i = 0; i < member->num_of_source; i++)
        if (ip_equal(&member->source[i], source))
            return true;
    return false;
}

static bool member_has_flows(const upf_ipmc_member_t *member)
{
    return member->exclude || member->num_of_source > 0;
}

/* The flows of the group the PFCP session receives, for the DL replication tree: any source in the EXCLUDE mode, or the sources */
static void member_flows(const upf_ipmc_member_t *member, upf_ipmc_flows_t *flows)
{
    memset(flows, 0, sizeof(*flows));
    if (member->exclude) {
        flows->any = true;
    } else {
        flows->num_of_source = member->num_of_source;
        memcpy(flows->source, member->source, member->num_of_source * sizeof(ogs_ip_t));
    }
}

static bool flows_have(const upf_ipmc_flows_t *flows, const ogs_ip_t *source)
{
    int i;

    for (i = 0; i < flows->num_of_source; i++)
        if (ip_equal(&flows->source[i], source))
            return true;
    return false;
}

/* The flows that are in \p after and not in \p before */
static void flows_added(const upf_ipmc_flows_t *before, const upf_ipmc_flows_t *after, upf_ipmc_flows_t *added)
{
    int i;

    memset(added, 0, sizeof(*added));
    if (before->any)
        return;                         /* every source was received already */
    if (after->any) {
        added->any = true;
        return;
    }
    for (i = 0; i < after->num_of_source; i++)
        if (!flows_have(before, &after->source[i]))
            added->source[added->num_of_source++] = after->source[i];
}

static void add_source(upf_ipmc_member_t *member, const ogs_ip_t *source)
{
    if (source_listed(member, source))
        return;
    if (member->num_of_source >= UPF_IPMC_MAX_SOURCES) {
        ogs_warn("A PFCP session lists more than %d sources of a group, the others are not kept", UPF_IPMC_MAX_SOURCES);
        return;
    }
    member->source[member->num_of_source++] = *source;
}

static void remove_source(upf_ipmc_member_t *member, const ogs_ip_t *source)
{
    int i;

    for (i = 0; i < member->num_of_source; i++) {
        if (ip_equal(&member->source[i], source)) {
            member->num_of_source--;
            member->source[i] = member->source[member->num_of_source];
            return;
        }
    }
}

/* The filter of the PFCP session for the group after a record of its message: the transitions of RFC 3376 clause 3.2, for a host */
static void member_apply(upf_ipmc_member_t *member, const upf_ipmc_record_t *record)
{
    int i;

    switch (record->type) {
    case RECORD_IS_INCLUDE:
    case RECORD_TO_INCLUDE:
    case RECORD_IS_EXCLUDE:
    case RECORD_TO_EXCLUDE:
        member->exclude = record->type == RECORD_IS_EXCLUDE || record->type == RECORD_TO_EXCLUDE;
        member->num_of_source = 0;
        for (i = 0; i < record->num_of_source; i++)
            add_source(member, &record->source[i]);
        break;
    case RECORD_ALLOW_NEW_SOURCES:
        for (i = 0; i < record->num_of_source; i++) {
            if (member->exclude)
                remove_source(member, &record->source[i]);
            else
                add_source(member, &record->source[i]);
        }
        break;
    case RECORD_BLOCK_OLD_SOURCES:
        for (i = 0; i < record->num_of_source; i++) {
            if (member->exclude)
                add_source(member, &record->source[i]);
            else
                remove_source(member, &record->source[i]);
        }
        break;
    default:
        break;
    }
}

static upf_ipmc_member_t *member_find(const upf_sess_t *sess, const ogs_ip_t *group)
{
    upf_ipmc_member_t *member = NULL;

    ogs_list_for_each(&member_list, member)
        if (member->sess == sess && ip_equal(&member->group, group))
            return member;
    return NULL;
}

/* ---- the PDRs ------------------------------------------------------------------------------------------------------------ */

static bool group_in(const ogs_pfcp_ip_multicast_address_t *address, int len, const ogs_ip_t *group)
{
    if (!len || address->a)
        return true;                    /* no address: any, as the IE says */
    if (address->v4) {
        uint32_t start = be32toh(address->s_ipv4_addr), end = address->r ? be32toh(address->e_ipv4_addr) : start, x;

        if (!group->ipv4)
            return false;
        x = be32toh(group->addr);
        return x >= start && x <= end;
    }
    if (address->v6) {
        if (!group->ipv6)
            return false;
        if (memcmp(group->addr6, address->s_ipv6_addr, OGS_IPV6_LEN) < 0)
            return false;
        return memcmp(group->addr6, address->r ? address->e_ipv6_addr : address->s_ipv6_addr, OGS_IPV6_LEN) <= 0;
    }
    return false;
}

/* The source is the one of the Source IP Address, which may be a subnet (the mask or prefix length) */
static bool source_in(const ogs_pfcp_source_ip_address_t *address, const ogs_ip_t *source)
{
    if (address->v4) {
        uint32_t mask = address->mpl && address->mask_prefix_len < 32 ?
            (address->mask_prefix_len ? htobe32(~0u << (32 - address->mask_prefix_len)) : 0) : ~0u;

        return source->ipv4 && (source->addr & mask) == (address->ipv4_addr & mask);
    }
    if (address->v6) {
        int bits = address->mpl ? address->mask_prefix_len : 128, i;

        if (!source->ipv6)
            return false;
        for (i = 0; i < OGS_IPV6_LEN && bits > 0; i++, bits -= 8) {
            uint8_t mask = bits >= 8 ? 0xff : (uint8_t)(0xff << (8 - bits));

            if ((source->addr6[i] & mask) != (address->ipv6_addr[i] & mask))
                return false;
        }
        return true;
    }
    return false;
}

/*
 * Whether the IP Multicast Addressing Info IEs of the PDR cover the group and the sources: one of them has the group, and has no
 * source, or the sources it lists include every source asked (a record for any source is covered only by IEs that list none). A PDR
 * with none of these IEs covers any group when \p any_group is set, as the PDR that controls the UL IGMP or MLD traffic does.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.25.
 */
static bool pdr_covers(const ogs_pfcp_pdr_t *pdr, bool any_group, const ogs_ip_t *group,
        const ogs_ip_t *source, int num_of_source, bool any_source)
{
    int i, j, k;

    if (!pdr->num_of_ip_multicast_addressing_info)
        return any_group;

    for (i = 0; i < pdr->num_of_ip_multicast_addressing_info; i++) {
        const ogs_pfcp_ip_multicast_addressing_info_t *flow = &pdr->ip_multicast_addressing_info[i];
        bool covered = true;

        if (!group_in(&flow->ip_multicast_address, flow->ip_multicast_address_len, group))
            continue;
        if (flow->num_of_source_ip_address) {
            covered = !any_source;
            for (j = 0; covered && j < num_of_source; j++) {
                bool listed = false;

                for (k = 0; !listed && k < flow->num_of_source_ip_address; k++)
                    listed = source_in(&flow->source_ip_address[k].addr, &source[j]);
                covered = listed;
            }
        }
        if (covered)
            return true;
    }
    return false;
}

/* The IGMP or MLD message is for a group the UE may join when the first uplink PDR that has the group says IPMA, and not when it says IPMD */
static bool group_is_accepted(upf_sess_t *sess, const ogs_pkbuf_t *pkbuf, const upf_ipmc_record_t *record, bool any_source)
{
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
        if (pdr->src_if != OGS_PFCP_INTERFACE_ACCESS || !pdr->far)
            continue;
        if (!(pdr->far->apply_action & (OGS_PFCP_APPLY_ACTION_IPMA | OGS_PFCP_APPLY_ACTION_IPMD)))
            continue;
        if (!ogs_pfcp_pdr_packet_matches(pdr, (ogs_pkbuf_t *)pkbuf))
            continue;
        if (!pdr_covers(pdr, true, &record->group, record->source, record->num_of_source, any_source))
            continue;
        return (pdr->far->apply_action & OGS_PFCP_APPLY_ACTION_IPMA) != 0;
    }
    return false;
}

/* ---- a message ----------------------------------------------------------------------------------------------------------- */

/* Whether the record asks for flows (the group is joined, sources are added) and so needs the PDR to accept it, or takes flows away */
static bool record_adds_flows(const upf_ipmc_record_t *record, bool *any_source)
{
    *any_source = false;
    switch (record->type) {
    case RECORD_IS_EXCLUDE:
    case RECORD_TO_EXCLUDE:
        *any_source = true;
        return true;
    case RECORD_IS_INCLUDE:
    case RECORD_TO_INCLUDE:
    case RECORD_ALLOW_NEW_SOURCES:
        return record->num_of_source > 0;
    default:
        return false;
    }
}

int upf_ipmc_handle_message(upf_sess_t *sess, const ogs_pkbuf_t *pkbuf, upf_ipmc_change_t *changes, int max)
{
    ogs_ip_t src, dst;
    uint8_t protocol;
    const uint8_t *payload;
    size_t payload_len;
    upf_ipmc_record_t records[UPF_IPMC_MAX_RECORDS];
    int version, count, i, num = 0;

    version = parse_packet(pkbuf->data, pkbuf->len, &src, &dst, &protocol, &payload, &payload_len);
    if (version < 0)
        return -1;
    count = read_records(version, protocol, &src, &dst, payload, payload_len, records, UPF_IPMC_MAX_RECORDS);
    if (count < 0)
        return -1;

    for (i = 0; i < count; i++) {
        upf_ipmc_record_t *record = &records[i];
        upf_ipmc_member_t *member, scratch;
        upf_ipmc_flows_t before, after;
        bool any_source, found;

        if (!group_is_routed(&record->group))
            continue;
        if (record_adds_flows(record, &any_source) && !group_is_accepted(sess, pkbuf, record, any_source)) {
            ogs_debug("The IP multicast group is denied to the PFCP session by its uplink PDRs");
            continue;
        }

        member = member_find(sess, &record->group);
        found = member != NULL;
        if (!found) {
            memset(&scratch, 0, sizeof(scratch));
            scratch.sess = sess;
            scratch.group = record->group;
            member = &scratch;
        }
        memset(&before, 0, sizeof(before));
        if (found)
            member_flows(member, &before);

        member_apply(member, record);
        member_flows(member, &after);

        if (!found && member_has_flows(member)) {
            upf_ipmc_member_t *added = ogs_calloc(1, sizeof(*added));

            ogs_assert(added);
            *added = scratch;
            memset(&added->lnode, 0, sizeof(added->lnode));
            ogs_list_add(&member_list, added);
        } else if (found && !member_has_flows(member)) {
            member_remove(member);
        }

        if (num < max) {
            upf_ipmc_change_t *change = &changes[num];

            memset(change, 0, sizeof(*change));
            change->group = record->group;
            flows_added(&before, &after, &change->join);
            flows_added(&after, &before, &change->leave);
            if (change->join.any || change->join.num_of_source || change->leave.any || change->leave.num_of_source)
                num++;
        }
    }

    return num;
}

/* ---- the reports to the SMF ---------------------------------------------------------------------------------------------- */

/* The flows of the reports that are made: the Usage Report of a URR carries up to this number of the flows joined and of those left */
typedef struct upf_ipmc_batch_s {
    ogs_pfcp_ip_multicast_addressing_info_t join[OGS_PFCP_MAX_NUM_OF_IP_MULTICAST_FLOW];
    ogs_pfcp_ip_multicast_addressing_info_t leave[OGS_PFCP_MAX_NUM_OF_IP_MULTICAST_FLOW];
    int num_of_join, num_of_leave;
} upf_ipmc_batch_t;

static void flow_set_group(ogs_pfcp_ip_multicast_addressing_info_t *flow, const ogs_ip_t *group)
{
    memset(flow, 0, sizeof(*flow));
    if (group->ipv4) {
        flow->ip_multicast_address.v4 = 1;
        memcpy(&flow->ip_multicast_address.s_ipv4_addr, &group->addr, OGS_IPV4_LEN);
        flow->ip_multicast_address_len = 1 + OGS_IPV4_LEN;
    } else {
        flow->ip_multicast_address.v6 = 1;
        memcpy(flow->ip_multicast_address.s_ipv6_addr, group->addr6, OGS_IPV6_LEN);
        flow->ip_multicast_address_len = 1 + OGS_IPV6_LEN;
    }
}

static void flow_add_source(ogs_pfcp_ip_multicast_addressing_info_t *flow, const ogs_ip_t *source)
{
    int n = flow->num_of_source_ip_address++;

    if (source->ipv4) {
        flow->source_ip_address[n].addr.v4 = 1;
        memcpy(&flow->source_ip_address[n].addr.ipv4_addr, &source->addr, OGS_IPV4_LEN);
        flow->source_ip_address[n].len = 1 + OGS_IPV4_LEN;
    } else {
        flow->source_ip_address[n].addr.v6 = 1;
        memcpy(flow->source_ip_address[n].addr.ipv6_addr, source->addr6, OGS_IPV6_LEN);
        flow->source_ip_address[n].len = 1 + OGS_IPV6_LEN;
    }
}

/* One Usage Report, with the IPMJL trigger, for each URR of the PDR that has the Reporting Trigger "IP multicast join/leave" */
static void batch_send(upf_sess_t *sess, ogs_pfcp_pdr_t *pdr, upf_ipmc_batch_t *batch)
{
    int i;

    if (!batch->num_of_join && !batch->num_of_leave)
        return;

    for (i = 0; i < pdr->num_of_urr; i++) {
        ogs_pfcp_urr_t *urr = pdr->urr[i];
        ogs_pfcp_user_plane_report_t report;

        if (!urr->rep_triggers.ip_multicast_join_leave)
            continue;

        memset(&report, 0, sizeof(report));
        upf_sess_urr_acc_fill_usage_report(sess, urr, &report, 0);
        report.num_of_usage_report = 1;
        report.usage_report[0].rep_trigger.ip_multicast_join_leave = 1;
        report.usage_report[0].join = batch->join;
        report.usage_report[0].num_of_join = batch->num_of_join;
        report.usage_report[0].leave = batch->leave;
        report.usage_report[0].num_of_leave = batch->num_of_leave;
        upf_sess_urr_acc_snapshot(sess, urr);

        if (upf_pfcp_send_session_report_request(sess, &report) != OGS_OK)
            ogs_error("The report of the IP multicast flows of the PFCP session cannot be sent");
    }
    memset(batch, 0, sizeof(*batch));
}

/* A flow is a group with at most OGS_PFCP_MAX_NUM_OF_IP_MULTICAST_SOURCE sources: more sources are in more flows of the same group */
static void batch_add(upf_sess_t *sess, ogs_pfcp_pdr_t *pdr, upf_ipmc_batch_t *batch, bool join,
        const ogs_ip_t *group, const upf_ipmc_flows_t *flows)
{
    ogs_pfcp_ip_multicast_addressing_info_t *list = join ? batch->join : batch->leave;
    int *num = join ? &batch->num_of_join : &batch->num_of_leave;
    int next = 0;

    if (!flows->any && !flows->num_of_source)
        return;

    do {
        ogs_pfcp_ip_multicast_addressing_info_t *flow;

        if (*num >= OGS_PFCP_MAX_NUM_OF_IP_MULTICAST_FLOW)
            batch_send(sess, pdr, batch);
        flow = &list[(*num)++];
        flow_set_group(flow, group);
        while (next < flows->num_of_source && flow->num_of_source_ip_address < OGS_PFCP_MAX_NUM_OF_IP_MULTICAST_SOURCE)
            flow_add_source(flow, &flows->source[next++]);
    } while (next < flows->num_of_source);
}

/*
 * The URRs of the uplink PDR with the Reporting Trigger "IP multicast join/leave" report that the PDU session is added to the DL
 * replication tree of a flow or removed from it, with the group and the source specific addresses of the flow.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.25.
 */
static void report_changes(upf_sess_t *sess, ogs_pfcp_pdr_t *pdr, const upf_ipmc_change_t *changes, int num)
{
    upf_ipmc_batch_t batch;
    bool wanted = false;
    int i;

    for (i = 0; i < pdr->num_of_urr; i++)
        if (pdr->urr[i]->rep_triggers.ip_multicast_join_leave)
            wanted = true;
    if (!wanted)
        return;

    memset(&batch, 0, sizeof(batch));
    for (i = 0; i < num; i++) {
        batch_add(sess, pdr, &batch, true, &changes[i].group, &changes[i].join);
        batch_add(sess, pdr, &batch, false, &changes[i].group, &changes[i].leave);
    }
    batch_send(sess, pdr, &batch);
}

void upf_ipmc_process_uplink(upf_sess_t *sess, ogs_pfcp_pdr_t *pdr, const ogs_pkbuf_t *pkbuf)
{
    upf_ipmc_change_t changes[UPF_IPMC_MAX_RECORDS];
    int num;

    ogs_assert(sess);
    ogs_assert(pdr);

    num = upf_ipmc_handle_message(sess, pkbuf, changes, UPF_IPMC_MAX_RECORDS);
    if (num < 0) {
        ogs_debug("PDR[%d] of the IGMP and MLD messages matched a packet that is not one that is valid", pdr->id);
        return;
    }
    if (num > 0) {
        int i;

        report_changes(sess, pdr, changes, num);
        for (i = 0; i < num; i++)
            pim_sync(&changes[i].group);
    }
}

/* ---- the downlink traffic ------------------------------------------------------------------------------------------------ */

static bool member_delivers(const upf_ipmc_member_t *member, const ogs_ip_t *source)
{
    return source_listed(member, source) != member->exclude;
}

/* The DL PDR of the PFCP session for the flow: the one of the highest precedence that has the group of the packet and the source */
static ogs_pfcp_pdr_t *dl_pdr_for(upf_sess_t *sess, const ogs_pkbuf_t *pkbuf, const ogs_ip_t *group, const ogs_ip_t *source)
{
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
        if (pdr->src_if != OGS_PFCP_INTERFACE_CORE || !pdr->far)
            continue;
        if (!pdr_covers(pdr, false, group, source, 1, false))
            continue;
        if (!ogs_pfcp_pdr_packet_matches(pdr, (ogs_pkbuf_t *)pkbuf))
            continue;
        return pdr;
    }
    return NULL;
}

int upf_ipmc_foreach_target(const ogs_pkbuf_t *pkbuf, upf_ipmc_target_cb cb, void *data)
{
    ogs_ip_t src, dst;
    uint8_t protocol;
    const uint8_t *payload;
    size_t payload_len;
    upf_ipmc_member_t *member = NULL;
    int num = 0;

    if (parse_packet(pkbuf->data, pkbuf->len, &src, &dst, &protocol, &payload, &payload_len) < 0 || !group_is_routed(&dst))
        return 0;

    ogs_list_for_each(&member_list, member) {
        ogs_pfcp_pdr_t *pdr = NULL;

        if (!ip_equal(&member->group, &dst) || !member_delivers(member, &src))
            continue;
        pdr = dl_pdr_for(member->sess, pkbuf, &dst, &src);
        if (!pdr)
            continue;
        cb(member->sess, pdr, data);
        num++;
    }
    return num;
}
