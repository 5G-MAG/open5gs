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

#include "ogs-pfcp.h"

void ogs_pfcp_ip_multicast_flow_set(ogs_pfcp_ip_multicast_flow_t *flow, const ogs_ip_t *group, const ogs_ip_t *source)
{
    ogs_assert(flow);
    ogs_assert(group);

    memset(flow, 0, sizeof(*flow));
    flow->group.start = *group;
    if (source) {
        flow->source[0].addr = *source;
        flow->num_of_source = 1;
    }
}

static bool in_subnet(const uint8_t *addr, const uint8_t *subnet, int len, int prefix_len)
{
    int octets = prefix_len / 8, bits = prefix_len % 8;

    if (prefix_len > len * 8)
        return false;
    if (memcmp(addr, subnet, octets))
        return false;
    return !bits || !((addr[octets] ^ subnet[octets]) & (0xff << (8 - bits)));
}

bool ogs_pfcp_ip_multicast_flow_match(const ogs_pfcp_ip_multicast_flow_t *flow, int family, const void *group, const void *source)
{
    int len = family == AF_INET6 ? OGS_IPV6_LEN : OGS_IPV4_LEN, i;

    ogs_assert(flow);
    ogs_assert(group);

    if (!flow->group.any) {
        const ogs_ip_t *start = &flow->group.start, *end = &flow->group.end;

        if (family == AF_INET6 ? !start->ipv6 : !start->ipv4)
            return false;
        if (flow->group.range) {
            if (memcmp(group, family == AF_INET6 ? (void *)start->addr6 : (void *)&start->addr, len) < 0 ||
                    memcmp(group, family == AF_INET6 ? (void *)end->addr6 : (void *)&end->addr, len) > 0)
                return false;
        } else if (memcmp(group, family == AF_INET6 ? (void *)start->addr6 : (void *)&start->addr, len)) {
            return false;
        }
    }
    if (!flow->num_of_source)
        return true;
    if (!source)
        return false;
    for (i = 0; i < flow->num_of_source; i++) {
        const ogs_pfcp_decoded_source_ip_address_t *allowed = &flow->source[i];

        if (family == AF_INET6 ? !allowed->addr.ipv6 : !allowed->addr.ipv4)
            continue;
        if (in_subnet(source, family == AF_INET6 ? (uint8_t *)allowed->addr.addr6 : (uint8_t *)&allowed->addr.addr, len,
                    allowed->has_mask_prefix_len ? allowed->mask_prefix_len : len * 8))
            return true;
    }
    return false;
}

void ogs_pfcp_build_ip_multicast_flow(ogs_tlv_octet_t *group, ogs_tlv_octet_t *source,
        const ogs_pfcp_ip_multicast_flow_t *flow, ogs_pfcp_ip_multicast_flow_buf_t *buf)
{
    ogs_pfcp_ip_multicast_address_t address;
    int16_t len;
    int i;

    ogs_assert(group);
    ogs_assert(source);
    ogs_assert(flow);
    ogs_assert(flow->num_of_source <= OGS_PFCP_MAX_SOURCE_OF_IP_MULTICAST_FLOW);
    ogs_assert(buf);

    memset(&address, 0, sizeof(address));
    address.a = flow->group.any;
    if (!flow->group.any) {
        address.r = flow->group.range;
        address.v4 = flow->group.start.ipv4;
        address.v6 = flow->group.start.ipv6;
        address.s_ipv4_addr = flow->group.start.addr;
        address.e_ipv4_addr = flow->group.end.addr;
        memcpy(address.s_ipv6_addr, flow->group.start.addr6, OGS_IPV6_LEN);
        memcpy(address.e_ipv6_addr, flow->group.end.addr6, OGS_IPV6_LEN);
    }
    len = ogs_pfcp_build_ip_multicast_address(buf->group, &address);
    ogs_assert(len > 0);
    group->presence = 1;
    group->data = buf->group;
    group->len = len;

    for (i = 0; i < flow->num_of_source; i++) {
        ogs_pfcp_source_ip_address_t from;

        memset(&from, 0, sizeof(from));
        from.v4 = flow->source[i].addr.ipv4;
        from.v6 = flow->source[i].addr.ipv6;
        from.mpl = flow->source[i].has_mask_prefix_len;
        from.ipv4_addr = flow->source[i].addr.addr;
        memcpy(from.ipv6_addr, flow->source[i].addr.addr6, OGS_IPV6_LEN);
        from.mask_prefix_len = flow->source[i].mask_prefix_len;
        len = ogs_pfcp_build_source_ip_address(buf->source[i], &from);
        ogs_assert(len > 0);
        source[i].presence = 1;
        source[i].data = buf->source[i];
        source[i].len = len;
    }
}

uint8_t ogs_pfcp_parse_ip_multicast_flow(ogs_pfcp_ip_multicast_flow_t *flow,
        const ogs_tlv_octet_t *group, const ogs_tlv_octet_t *source, uint16_t *offending_ie_value)
{
    int i;

    ogs_assert(flow);
    ogs_assert(group);
    ogs_assert(source);
    ogs_assert(offending_ie_value);

    memset(flow, 0, sizeof(*flow));
    *offending_ie_value = OGS_PFCP_IP_MULTICAST_ADDRESS_TYPE;
    if (!group->presence) {
        ogs_error("No IP Multicast Address");
        return OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
    }
    if (ogs_pfcp_parse_ip_multicast_address(&flow->group, group) < 0)
        return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
    for (i = 0; i < OGS_PFCP_MAX_SOURCE_OF_IP_MULTICAST_FLOW && source[i].presence; i++) {
        if (ogs_pfcp_parse_source_ip_address(&flow->source[i], &source[i]) < 0) {
            *offending_ie_value = OGS_PFCP_SOURCE_IP_ADDRESS_TYPE;
            return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        }
        flow->num_of_source++;
    }
    *offending_ie_value = 0;
    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}
