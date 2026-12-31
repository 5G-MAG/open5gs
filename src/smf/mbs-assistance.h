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

#ifndef SMF_MBS_ASSISTANCE_H
#define SMF_MBS_ASSISTANCE_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The MBS assistance information for the MBS session, the SMF side: the indication that a UE is preferred to be kept connected when the
 * multicast MBS session that it joined is active. The SMF gets it from the UDM as part of the MBS subscription data of the UE
 * (ueMbsAssistanceInfo, the MBS Session IDs where the UE is preferred to be kept connected), and gives it to the NG-RAN node, for each
 * multicast MBS session of the UE that is in it, in the N2 SM information that names the MBS session: the PDU session modification for
 * the join of the UE, the setup of the user plane of the PDU session (service request, N2 handover) and the modification of the PDU
 * session after an Xn handover. The NG-RAN node may then keep the UE in RRC_CONNECTED state.
 * Basis: 3GPP TS 23.247 V19.3.0, clauses 6.17, 7.2.1.3 and 7.2.3.8.1; 3GPP TS 38.413 V19.4.0, clauses 9.3.1.211, 9.3.1.212 and 9.3.1.263.
 */

/* Whether the MBS subscription data of the UE holds MBS assistance information that includes the multicast MBS session \p tmgi */
bool smf_ue_mbs_assistance_info(smf_ue_t *smf_ue, const ogs_tmgi_t *tmgi);

/* The MBS Assistance Information extension of the MBS Session Setup Request item, or of the MBS Session Setup or Modify Request item, of
 * the multicast MBS session \p tmgi of the PDU session; nothing is added when the UE has none for the session. */
void smf_mbs_assistance_to_setup_item(NGAP_MBSSessionSetupRequestItem_t *item, smf_sess_t *sess, const ogs_tmgi_t *tmgi);
void smf_mbs_assistance_to_setup_or_modify_item(NGAP_MBSSessionSetuporModifyRequestItem_t *item, smf_sess_t *sess, const ogs_tmgi_t *tmgi);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_ASSISTANCE_H */
