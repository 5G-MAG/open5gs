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

#if !defined(OGS_PFCP_INSIDE) && !defined(OGS_PFCP_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_PFCP_IP_MULTICAST_H
#define OGS_PFCP_IP_MULTICAST_H

#ifdef __cplusplus
extern "C" {
#endif

/* The IP multicast flows of a PDR or of a Usage Report, and the source addresses of each (the instances that message.h holds) */
#define OGS_PFCP_MAX_IP_MULTICAST_FLOW 16
#define OGS_PFCP_MAX_SOURCE_OF_IP_MULTICAST_FLOW 8
#define OGS_PFCP_MAX_PREDEFINED_RULE 4

/* A set of IP multicast flows: the IP Multicast Addressing Info of a PDR (TS 29.244 V19.6.0 table 7.5.2.2-4) and the Join and
 * Leave IP Multicast Information of a Usage Report (tables 7.5.8.3-4 and 7.5.8.3-5). Without a source, any source is meant. */
typedef struct ogs_pfcp_ip_multicast_flow_s {
    ogs_pfcp_decoded_ip_multicast_address_t group;
    int         num_of_source;
    ogs_pfcp_decoded_source_ip_address_t source[OGS_PFCP_MAX_SOURCE_OF_IP_MULTICAST_FLOW];
} ogs_pfcp_ip_multicast_flow_t;

/* The octets of the IEs of a flow, which have to outlive the encoding of the message */
typedef struct ogs_pfcp_ip_multicast_flow_buf_s {
    uint8_t     group[OGS_PFCP_IP_MULTICAST_ADDRESS_MAX_LEN];
    uint8_t     source[OGS_PFCP_MAX_SOURCE_OF_IP_MULTICAST_FLOW][OGS_PFCP_SOURCE_IP_ADDRESS_MAX_LEN];
} ogs_pfcp_ip_multicast_flow_buf_t;

/* The addresses in \p group and \p source (NULL: any) are in network byte order */
void ogs_pfcp_ip_multicast_flow_set(ogs_pfcp_ip_multicast_flow_t *flow, const ogs_ip_t *group, const ogs_ip_t *source);
/* The flow of the packets from \p source to \p group is one of those of \p flow. Without \p source the answer is of all the
 * sources of \p group: only a flow of any source has them. */
bool ogs_pfcp_ip_multicast_flow_match(const ogs_pfcp_ip_multicast_flow_t *flow, int family, const void *group, const void *source);

/* \p group and \p source are the IEs of any of the grouped IEs */
void ogs_pfcp_build_ip_multicast_flow(ogs_tlv_octet_t *group, ogs_tlv_octet_t *source,
        const ogs_pfcp_ip_multicast_flow_t *flow, ogs_pfcp_ip_multicast_flow_buf_t *buf);
/* Returns the cause, OGS_PFCP_CAUSE_REQUEST_ACCEPTED for valid IEs, and with another one the offending IE */
uint8_t ogs_pfcp_parse_ip_multicast_flow(ogs_pfcp_ip_multicast_flow_t *flow,
        const ogs_tlv_octet_t *group, const ogs_tlv_octet_t *source, uint16_t *offending_ie_value);

#ifdef __cplusplus
}
#endif

#endif /* OGS_PFCP_IP_MULTICAST_H */
