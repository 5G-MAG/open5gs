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

#ifndef SMF_MBS_MOBILITY_H
#define SMF_MBS_MOBILITY_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The mobility of a UE that joined a multicast MBS session, the SMF side: the Xn handover from an NG-RAN node that does not support MBS
 * (the 5GC Individual MBS traffic delivery is in use) to one that does. The NG-RAN node tells that it supports MBS in the Path Switch
 * Request; the SMF acknowledges the path switch, then modifies the PDU session at the target node with the multicast MBS session
 * information, and changes the delivery to the shared one when the node has answered.
 * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.3.4 and 7.2.3.8.1.
 */

/* The Path Switch Request Transfer of the PDU session was read: \p level tells what the target NG-RAN node said in the MBS Support
 * Indicator (smf_mbs_ngran_support_level_in_extensions()). The delivery is changed at once, except when the source node did not support
 * MBS, the target node does and the PDU session joined multicast MBS sessions: the individual delivery goes on until the target node has
 * answered the modification of the PDU session, which smf_mbs_mobility_path_switch_acknowledged() triggers. The modification is also
 * triggered for a target node that supports multicast reception in RRC_INACTIVE state when the source node did not and the UE has MBS
 * assistance information for a multicast MBS session that it joined (mbs-assistance.h). */
void smf_mbs_mobility_path_switch_support(smf_sess_t *sess, int level);

/* The Path Switch Request Acknowledge of the PDU session went to the AMF: the modification of the PDU session at the target NG-RAN node,
 * with the multicast MBS sessions that the PDU session joined in the N2 SM information, is sent when the path switch asked for it. When the
 * target node did not say that it supports MBS, the QoS flows dedicated for multicast of the multicast MBS sessions that are still inactive
 * are released (the UE and the node are told).
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.3.7. */
void smf_mbs_mobility_path_switch_acknowledged(smf_sess_t *sess);

/* The N2 handover: the Handover Request Acknowledge Transfer of the target NG-RAN node says what it supports of MBS (\p ext, its extension
 * IEs); it applies when the handover completes (smf_mbs_mobility_handover_completed()). */
void smf_mbs_mobility_handover_target(smf_sess_t *sess, struct NGAP_ProtocolExtensionContainer *ext);
void smf_mbs_mobility_handover_completed(smf_sess_t *sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_MOBILITY_H */
