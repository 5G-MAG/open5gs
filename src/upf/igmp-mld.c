/*
 * 5G-MAG Reference Tools
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "context.h"
#include "igmp-mld.h"

#define IGMP_MEMBERSHIP_QUERY 0x11
#define IGMP_V2_REPORT 0x16
#define IGMP_V2_LEAVE 0x17
#define IGMP_V3_REPORT 0x22

#define MLD_QUERY 130
#define MLD_V1_REPORT 131
#define MLD_V1_DONE 132
#define MLD_V2_REPORT 143

#define IPV4_HEADER_LEN 20
#define IPV6_HEADER_LEN 40
#define ROUTER_ALERT_LEN 4          /* the IPv4 option */
#define HOP_BY_HOP_LEN 8            /* the IPv6 header with the Router Alert option */
#define IGMP_HEADER_LEN 8
#define MLD_HEADER_LEN 24           /* with the multicast address */
#define QUERY_TAIL_LEN 4            /* S, QRV, QQIC and the number of sources */

static uint16_t octets2(const uint8_t *p)
{
    return (p[0] << 8) | p[1];
}

/* === A packet of the UE =============================================== */

/* The one's complement sum of the octets; an odd last one is padded */
static uint32_t sum_of(const uint8_t *p, size_t len, uint32_t sum)
{
    size_t i;

    for (i = 0; i + 1 < len; i += 2)
        sum += octets2(p + i);
    if (len & 1)
        sum += p[len - 1] << 8;
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return sum;
}

static uint32_t sum_of_icmpv6(const uint8_t *ip6, const uint8_t *icmp, size_t len)
{
    uint8_t rest[8] = { len >> 24, len >> 16, len >> 8, len, 0, 0, 0, IPPROTO_ICMPV6 };
    uint32_t sum = sum_of(ip6 + 8, 2 * OGS_IPV6_LEN, 0);

    sum = sum_of(rest, sizeof(rest), sum);
    return sum_of(icmp, len, sum);
}

/* The ICMPv6 message of \p packet, NULL if there is none; \p router_alert tells of the option before it */
static const uint8_t *icmpv6_of(const uint8_t *packet, size_t len, size_t *icmp_len, bool *router_alert)
{
    size_t end, pos = IPV6_HEADER_LEN;
    uint8_t next_header;

    *router_alert = false;
    if (len < IPV6_HEADER_LEN)
        return NULL;
    end = IPV6_HEADER_LEN + octets2(packet + 4);
    if (end > len)
        return NULL;
    next_header = packet[6];
    if (next_header == IPPROTO_HOPOPTS) {
        size_t option, header_end;

        if (pos + HOP_BY_HOP_LEN > end)
            return NULL;
        next_header = packet[pos];
        header_end = pos + (packet[pos + 1] + 1) * 8;
        if (header_end > end)
            return NULL;
        for (option = pos + 2; option < header_end; ) {
            if (packet[option] == 0) {      /* Pad1 */
                option++;
                continue;
            }
            if (option + 2 > header_end || option + 2 + packet[option + 1] > header_end)
                return NULL;
            /* RFC 2711: type 5, and the value 0 for a datagram with an MLD message */
            if (packet[option] == 5 && packet[option + 1] == 2 && octets2(packet + option + 2) == 0)
                *router_alert = true;
            option += 2 + packet[option + 1];
        }
        pos = header_end;
    }
    if (next_header != IPPROTO_ICMPV6 || pos + 4 > end)
        return NULL;
    *icmp_len = end - pos;
    return packet + pos;
}

bool upf_igmp_mld_is(const uint8_t *packet, size_t len)
{
    ogs_assert(packet);

    if (len >= IPV4_HEADER_LEN && packet[0] >> 4 == 4)
        return packet[9] == IPPROTO_IGMP;
    if (len >= IPV6_HEADER_LEN && packet[0] >> 4 == 6) {
        size_t icmp_len;
        bool router_alert;
        const uint8_t *icmp = icmpv6_of(packet, len, &icmp_len, &router_alert);

        return icmp && ((icmp[0] >= MLD_QUERY && icmp[0] <= MLD_V1_DONE) || icmp[0] == MLD_V2_REPORT);
    }
    return false;
}

static int parse_igmp(upf_group_message_t *message, const uint8_t *packet, size_t len)
{
    size_t header_len = (packet[0] & 0x0f) * 4, total_len = octets2(packet + 2);
    const uint8_t *igmp = NULL;

    if (header_len < IPV4_HEADER_LEN || total_len > len || total_len < header_len + IGMP_HEADER_LEN) {
        ogs_debug("IGMP packet of a wrong length");
        return OGS_ERROR;
    }
    /* a datagram of one hop, which is not in fragments (the More Fragments flag and the offset) */
    if (packet[8] != 1 || (octets2(packet + 6) & 0x3fff) || sum_of(packet, header_len, 0) != 0xffff) {
        ogs_debug("IGMP packet with a TTL other than 1, in fragments or with a wrong header checksum");
        return OGS_ERROR;
    }
    igmp = packet + header_len;
    if (sum_of(igmp, total_len - header_len, 0) != 0xffff) {
        ogs_debug("IGMP message with a wrong checksum");
        return OGS_ERROR;
    }

    message->family = AF_INET;
    message->source = packet + 12;
    message->type = igmp[0];
    message->end = packet + total_len;
    switch (igmp[0]) {
    case IGMP_V2_REPORT:
    case IGMP_V2_LEAVE:
        message->old_host = true;
        message->num_of_record = 1;
        message->next = igmp + 4;
        return OGS_OK;
    case IGMP_V3_REPORT:
        message->num_of_record = octets2(igmp + 6);
        message->next = igmp + 8;
        return OGS_OK;
    default:
        ogs_debug("IGMP message of type 0x%02x ignored", igmp[0]);
        return OGS_ERROR;
    }
}

static bool is_link_local(const uint8_t *addr6)
{
    return addr6[0] == 0xfe && (addr6[1] & 0xc0) == 0x80;
}

static int parse_mld(upf_group_message_t *message, const uint8_t *packet, size_t len)
{
    size_t icmp_len = 0;
    bool router_alert = false;
    const uint8_t *icmp = icmpv6_of(packet, len, &icmp_len, &router_alert);

    if (!icmp || icmp_len < 8)
        return OGS_ERROR;
    /* a message that fails any of these checks is dropped (RFC 3810 clauses 5.2.13 and 10) */
    if (packet[7] != 1 || !router_alert || !is_link_local(packet + 8)) {
        ogs_debug("MLD message with a Hop Limit other than 1, without Router Alert or not of a link-local address");
        return OGS_ERROR;
    }
    if (sum_of_icmpv6(packet, icmp, icmp_len) != 0xffff) {
        ogs_debug("MLD message with a wrong checksum");
        return OGS_ERROR;
    }

    message->family = AF_INET6;
    message->source = packet + 8;
    message->type = icmp[0];
    message->end = icmp + icmp_len;
    switch (icmp[0]) {
    case MLD_V1_REPORT:
    case MLD_V1_DONE:
        if (icmp_len < MLD_HEADER_LEN)
            return OGS_ERROR;
        message->old_host = true;
        message->num_of_record = 1;
        message->next = icmp + 8;
        return OGS_OK;
    case MLD_V2_REPORT:
        message->num_of_record = octets2(icmp + 6);
        message->next = icmp + 8;
        return OGS_OK;
    default:
        ogs_debug("MLD message of type %d ignored", icmp[0]);
        return OGS_ERROR;
    }
}

int upf_igmp_mld_parse(upf_group_message_t *message, const uint8_t *packet, size_t len)
{
    ogs_assert(message);
    ogs_assert(packet);

    memset(message, 0, sizeof(*message));
    if (!upf_igmp_mld_is(packet, len))
        return OGS_ERROR;
    return packet[0] >> 4 == 4 ? parse_igmp(message, packet, len) : parse_mld(message, packet, len);
}

/* A group that a multicast router forwards: neither one of the link (224.0.0.0/24, and the scopes of RFC 4291 below 3) nor a
 * unicast address */
static bool is_routed_group(int family, const uint8_t *group)
{
    if (family == AF_INET)
        return (group[0] & 0xf0) == 0xe0 && !(group[0] == 224 && group[1] == 0 && group[2] == 0);
    return group[0] == 0xff && (group[1] & 0x0f) > 2;
}

/* The groups of source specific multicast: 232.0.0.0/8 and FF3x::/32 (RFC 4604) */
static bool is_source_specific(int family, const uint8_t *group)
{
    if (family == AF_INET)
        return group[0] == 232;
    return (group[1] & 0xf0) == 0x30 && group[2] == 0 && group[3] == 0;
}

/* RFC 9776 clause 7.3.2 and RFC 3810 clause 8.3.2: a report is an IS_EX, and a leave or done a TO_IN, both without sources */
static void record_of_old_host(upf_group_message_t *message, upf_group_record_t *record)
{
    record->old_host = true;
    record->type = message->type == IGMP_V2_LEAVE || message->type == MLD_V1_DONE ? UPF_GROUP_TO_IN : UPF_GROUP_IS_EX;
    record->group = message->next;
}

static bool read_record(upf_group_message_t *message, upf_group_record_t *record)
{
    int addr_len = upf_group_addr_len(message->family);
    size_t left = message->end - message->next, record_len;

    /* Record Type, Aux Data Len, Number of Sources and Multicast Address; then the sources and the auxiliary data */
    if (left < 4 + addr_len)
        return false;
    record->type = message->next[0];
    record->num_of_source = octets2(message->next + 2);
    record->group = message->next + 4;
    record->source = record->group + addr_len;
    record_len = 4 + addr_len + (size_t)record->num_of_source * addr_len + message->next[1] * 4;
    if (left < record_len)
        return false;
    message->next += record_len;
    return true;
}

bool upf_igmp_mld_next(upf_group_message_t *message, upf_group_record_t *record)
{
    ogs_assert(message);
    ogs_assert(record);

    while (message->num_of_record > 0) {
        message->num_of_record--;
        memset(record, 0, sizeof(*record));
        if (message->old_host) {
            record_of_old_host(message, record);
        } else if (!read_record(message, record)) {
            ogs_debug("Report shorter than its records");
            message->num_of_record = 0;
            return false;
        }
        if (record->type < UPF_GROUP_IS_IN || record->type > UPF_GROUP_BLOCK || !is_routed_group(message->family, record->group))
            continue;
        /* RFC 4604: in the range of source specific multicast, the reports of old hosts and the records of the EXCLUDE mode are
         * ignored */
        if (is_source_specific(message->family, record->group) &&
                (record->old_host || record->type == UPF_GROUP_IS_EX || record->type == UPF_GROUP_TO_EX))
            continue;
        return true;
    }
    return false;
}

/* === A query of the UPF =============================================== */

/* The Max Resp Code and the QQIC of RFC 9776 clauses 4.1.1 and 4.1.7: a value up to 127, or a floating point one */
static uint8_t code_of_8_bits(uint32_t value)
{
    int exp = 0;

    if (value < 128)
        return value;
    if (value > (0x1f << 10))
        value = 0x1f << 10;
    while (value >> (exp + 3) > 0x1f)
        exp++;
    return 0x80 | (exp << 4) | ((value >> (exp + 3)) & 0x0f);
}

/* The Maximum Response Code of RFC 3810 clause 5.1.3 */
static uint16_t code_of_16_bits(uint32_t value)
{
    int exp = 0;

    if (value < 32768)
        return value;
    if (value > (0x1fff << 10))
        value = 0x1fff << 10;
    while (value >> (exp + 3) > 0x1fff)
        exp++;
    return 0x8000 | (exp << 12) | ((value >> (exp + 3)) & 0x0fff);
}

int upf_igmp_mld_max_source_of_query(int family)
{
    int header_len = family == AF_INET ? IPV4_HEADER_LEN + ROUTER_ALERT_LEN + IGMP_HEADER_LEN :
        IPV6_HEADER_LEN + HOP_BY_HOP_LEN + MLD_HEADER_LEN;

    return (UPF_GROUP_QUERY_MAX_LEN - header_len - QUERY_TAIL_LEN) / upf_group_addr_len(family);
}

static uint8_t *put_query_tail(uint8_t *p, const upf_group_query_t *query)
{
    size_t len = (size_t)query->num_of_source * upf_group_addr_len(query->family);

    /* a Robustness Variable that does not fit in the QRV field is told as 0 */
    *p++ = (query->suppress ? 0x08 : 0) | (query->robustness > 7 ? 0 : query->robustness);
    *p++ = code_of_8_bits(query->interval);
    *p++ = query->num_of_source >> 8;
    *p++ = query->num_of_source;
    if (len)
        memcpy(p, query->source, len);
    return p + len;
}

static void put_checksum(uint8_t *p, uint32_t sum)
{
    p[0] = (~sum & 0xffff) >> 8;
    p[1] = ~sum & 0xff;
}

static size_t build_igmp_query(uint8_t *packet, const upf_group_query_t *query)
{
    static const uint8_t all_systems[OGS_IPV4_LEN] = { 224, 0, 0, 1 }, router_alert[ROUTER_ALERT_LEN] = { 0x94, 0x04, 0, 0 };
    uint8_t *igmp = packet + IPV4_HEADER_LEN + ROUTER_ALERT_LEN, *end = NULL;
    size_t len;

    memset(packet, 0, IPV4_HEADER_LEN + ROUTER_ALERT_LEN + IGMP_HEADER_LEN);
    igmp[0] = IGMP_MEMBERSHIP_QUERY;
    igmp[1] = code_of_8_bits(query->max_response / 100);
    if (query->group)
        memcpy(igmp + 4, query->group, OGS_IPV4_LEN);
    end = put_query_tail(igmp + IGMP_HEADER_LEN, query);
    len = end - packet;
    put_checksum(igmp + 2, sum_of(igmp, end - igmp, 0));

    packet[0] = 0x46;
    packet[1] = 0xc0;                   /* Internetwork Control, as RFC 9776 clause 4 has it */
    packet[2] = len >> 8;
    packet[3] = len;
    packet[8] = 1;
    packet[9] = IPPROTO_IGMP;
    memcpy(packet + 12, query->from, OGS_IPV4_LEN);
    memcpy(packet + 16, query->group ? query->group : all_systems, OGS_IPV4_LEN);
    memcpy(packet + IPV4_HEADER_LEN, router_alert, ROUTER_ALERT_LEN);
    put_checksum(packet + 10, sum_of(packet, IPV4_HEADER_LEN + ROUTER_ALERT_LEN, 0));
    return len;
}

static size_t build_mld_query(uint8_t *packet, const upf_group_query_t *query)
{
    static const uint8_t all_nodes[OGS_IPV6_LEN] = { 0xff, 0x02, [OGS_IPV6_LEN - 1] = 1 };
    static const uint8_t hop_by_hop[HOP_BY_HOP_LEN] = { IPPROTO_ICMPV6, 0, 5, 2, 0, 0, 1, 0 };  /* Router Alert and PadN */
    uint8_t *icmp = packet + IPV6_HEADER_LEN + HOP_BY_HOP_LEN, *end = NULL;
    uint16_t code = code_of_16_bits(query->max_response);
    size_t len;

    memset(packet, 0, IPV6_HEADER_LEN + HOP_BY_HOP_LEN + MLD_HEADER_LEN);
    packet[0] = 0x60;
    packet[6] = IPPROTO_HOPOPTS;
    packet[7] = 1;
    memcpy(packet + 8, query->from, OGS_IPV6_LEN);
    memcpy(packet + 24, query->group ? query->group : all_nodes, OGS_IPV6_LEN);
    memcpy(packet + IPV6_HEADER_LEN, hop_by_hop, HOP_BY_HOP_LEN);

    icmp[0] = MLD_QUERY;
    icmp[4] = code >> 8;
    icmp[5] = code;
    if (query->group)
        memcpy(icmp + 8, query->group, OGS_IPV6_LEN);
    end = put_query_tail(icmp + MLD_HEADER_LEN, query);
    len = end - packet - IPV6_HEADER_LEN;
    packet[4] = len >> 8;
    packet[5] = len;
    put_checksum(icmp + 2, sum_of_icmpv6(packet, icmp, end - icmp));
    return end - packet;
}

size_t upf_igmp_mld_build_query(uint8_t *packet, size_t size, const upf_group_query_t *query)
{
    ogs_assert(packet);
    ogs_assert(size >= UPF_GROUP_QUERY_MAX_LEN);
    ogs_assert(query);
    ogs_assert(query->from);
    ogs_assert(query->num_of_source <= upf_igmp_mld_max_source_of_query(query->family));

    return query->family == AF_INET ? build_igmp_query(packet, query) : build_mld_query(packet, query);
}
