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

#ifndef UPF_IPTV_H
#define UPF_IPTV_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * IP multicast over a PDU session, for IPTV (TS 29.244 V19.6.0 clause 5.25, TS 23.316 V19.3.0 clause 7.7.1). The UPF ends IGMP and
 * MLD: the uplink PDRs whose FAR has the Apply Action IPMA or IPMD tell which groups the UE may join, the downlink PDRs with IP
 * Multicast Addressing Info carry the data of N6 to the PDU sessions that joined, and the URRs with the trigger IPMJL report the
 * joins and leaves.
 */

typedef struct upf_iptv_s upf_iptv_t;

void upf_iptv_init(void);
void upf_iptv_final(void);
/* upf.iptv: returns OGS_ERROR for a value that is not valid */
int upf_iptv_parse_config(ogs_yaml_iter_t *parent);

/* The ID of a PDR of a request that names a predefined rule which the UPF does not have, 0 if there is none */
uint16_t upf_iptv_find_unknown_rule(ogs_pfcp_tlv_create_pdr_t *create_pdr);

/* After the rules of \p sess have changed, and before it is removed */
void upf_iptv_update(upf_sess_t *sess);
void upf_iptv_release(upf_sess_t *sess);

/* A packet of the UE. Returns true for an IGMP or MLD message that ends in the UPF: \p pkbuf is not to be forwarded. */
bool upf_iptv_receive_uplink(upf_sess_t *sess, const ogs_gtp2_header_desc_t *header_desc, ogs_pkbuf_t *pkbuf);
/* A packet of N6: a copy of it goes to each PDU session that joined the group. Returns false if none did. */
bool upf_iptv_deliver(ogs_pkbuf_t *pkbuf);

#ifdef __cplusplus
}
#endif

#endif /* UPF_IPTV_H */
