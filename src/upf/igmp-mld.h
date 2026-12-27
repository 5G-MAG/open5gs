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

#ifndef UPF_IGMP_MLD_H
#define UPF_IGMP_MLD_H

#include "ogs-proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The messages of IGMPv2 (RFC 2236), IGMPv3 (RFC 9776), MLDv1 (RFC 2710) and MLDv2 (RFC 3810) between the UE and the UPF, which is
 * its multicast router (TS 29.244 V19.6.0 clause 5.25).
 *
 * [Not implemented] Jaime (UPV): IGMPv1. TS 29.244 V19.6.0 clause 5.25 only has IGMPv2 and IGMPv3, so an IGMPv1 report is ignored.
 */

/* The record types of IGMPv3 and MLDv2; the older reports are taken as the record that RFC 9776 clause 7.3.2 and RFC 3810
 * clause 8.3.2 make of them */
typedef enum {
    UPF_GROUP_IS_IN = 1,
    UPF_GROUP_IS_EX = 2,
    UPF_GROUP_TO_IN = 3,
    UPF_GROUP_TO_EX = 4,
    UPF_GROUP_ALLOW = 5,
    UPF_GROUP_BLOCK = 6,
} upf_group_record_type_e;

typedef struct upf_group_record_s {
    uint8_t         type;
    bool            old_host;       /* of an IGMPv2 or MLDv1 host */
    const uint8_t   *group;
    int             num_of_source;
    const uint8_t   *source;        /* the addresses, one after the other */
} upf_group_record_t;

typedef struct upf_group_message_s {
    int             family;
    const uint8_t   *source;        /* of the IP packet */
    /* the records left to read */
    bool            old_host;
    uint8_t         type;           /* of the message, for an old host */
    int             num_of_record;
    const uint8_t   *next;
    const uint8_t   *end;
} upf_group_message_t;

/* \p packet is an IGMP packet, or an MLD one, of whatever type */
bool upf_igmp_mld_is(const uint8_t *packet, size_t len);
/* Reads a report, or a done or leave, of a UE. Returns OGS_ERROR for a packet that is none or that is not valid. */
int upf_igmp_mld_parse(upf_group_message_t *message, const uint8_t *packet, size_t len);
/* The next record of the message that is not to be ignored; false after the last one */
bool upf_igmp_mld_next(upf_group_message_t *message, upf_group_record_t *record);

/* The IP packet of an IGMPv3 or MLDv2 query. Without \p group it is a General Query. */
#define UPF_GROUP_QUERY_MAX_LEN 1400
typedef struct upf_group_query_s {
    int             family;
    const uint8_t   *from;          /* the address of the router */
    const uint8_t   *group;
    int             num_of_source;
    const uint8_t   *source;
    bool            suppress;       /* S flag */
    uint8_t         robustness;
    uint32_t        interval;       /* the Query Interval in seconds */
    uint32_t        max_response;   /* in milliseconds */
} upf_group_query_t;
int upf_igmp_mld_max_source_of_query(int family);
size_t upf_igmp_mld_build_query(uint8_t *packet, size_t size, const upf_group_query_t *query);

static inline int upf_group_addr_len(int family)
{
    return family == AF_INET6 ? OGS_IPV6_LEN : OGS_IPV4_LEN;
}

#ifdef __cplusplus
}
#endif

#endif /* UPF_IGMP_MLD_H */
