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

#ifndef SMF_MBS_QOS_H
#define SMF_MBS_QOS_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The QoS parameters of the MBS QoS flows that the operator sets (`smf.mbsQos`), for what neither the AF nor the PCF give */

/* `smf.mbsQos`. Returns false, and logs why, when it is not valid. */
bool smf_mbs_qos_parse_config(ogs_yaml_iter_t *iter);
void smf_mbs_qos_final(void);

/* Gives \p flow the ARP of its reservation priority, or that of the flows without one; nothing when there is no such ARP */
void smf_mbs_qos_flow_take_arp(smf_mbs_qos_flow_t *flow, OpenAPI_reserv_priority_e priority);

/* The Maximum Packet Loss Rate of the GBR \p flow in the downlink, in tenths of percent. Returns false without it. */
bool smf_mbs_qos_flow_max_packet_loss_rate(const smf_mbs_qos_flow_t *flow, int *rate);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_QOS_H */
