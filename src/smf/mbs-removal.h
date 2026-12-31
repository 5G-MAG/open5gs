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

#ifndef SMF_MBS_REMOVAL_H
#define SMF_MBS_REMOVAL_H

#include "context.h"
#include "mbs-ctxcons.h"
#include "namf-build.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The removal of the UEs from a multicast MBS session that is released: the SMF tells each UE that joined it, in a PDU SESSION
 * MODIFICATION COMMAND of its own (no UE request gave a PTI) with the TMGI, the decision "Remove UE from multicast MBS session" and the
 * Rejection cause "multicast MBS session is released". The N2 SM information that makes the NG-RAN node remove the UE is not part of it. A UE
 * whose PDU session has no activated user plane is not sent the command at once: it is marked and told at the next user plane activation.
 */

/* The Rejection cause of a Received MBS information that tells the reason of a removal: "multicast MBS session is released".
 * Basis: 3GPP TS 24.501 V19.9.0, clause 9.11.4.31. */
#ifndef SMF_MBS_NAS_CAUSE_SESSION_RELEASED
#define SMF_MBS_NAS_CAUSE_SESSION_RELEASED  0x6
#endif

/* The command that removes the UE of \p sess from the multicast MBS session \p tmgi, for the reason \p rejection_cause (the Rejection cause
 * of the Received MBS information); NULL when there is no TMGI. A removal for another reason than the release of the session carries the MBS
 * service area that the session has now (of a session that is not location dependent). The caller owns the buffer. */
ogs_pkbuf_t *smf_mbs_removal_build_command(smf_sess_t *sess, const ogs_tmgi_t *tmgi, uint8_t rejection_cause);

/* The UE of \p sess is removed from the multicast MBS session \p tmgi for the reason \p rejection_cause (not the release of the session, which
 * smf_mbs_removal_tell_released() tells): it is sent the command, or, when the user plane of its PDU session is not activated, marked and told at
 * the next activation. Returns false when there is no TMGI or the command could not be given; the UE is then not removed. */
bool smf_mbs_removal_tell_ue_removed(smf_sess_t *sess, const ogs_tmgi_t *tmgi, uint8_t rejection_cause);

/* The context of a multicast MBS session of another MB-SMF has its MBS service area updated to \p area, as that MB-SMF reported: each PDU session
 * that joined the context is sent a PDU SESSION MODIFICATION COMMAND of its own that has no N2 SM information, with the decision "MBS service
 * area update" (gsm_build_pdu_session_modification_command_mbs_area_update()); none is sent when there is no area to give. The UEs that joined
 * a session of this MB-SMF are told by smf_mbs_send_service_area_update() (namf-handler.h). Returns the number of PDU sessions told. */
int smf_mbs_removal_tell_context_service_area_updated(smf_mbs_ctx_cons_t *cons, const ogs_mbs_service_area_t *area);

/* The multicast MBS session is released: each PDU session that joined it is sent the command, unless other parts of the MBS session (a
 * location dependent session has one for each Area Session ID) are left. Returns the number of PDU sessions told. */
int smf_mbs_removal_tell_released(smf_mbs_sess_t *mbs_sess);

/* The same for the context of a multicast MBS session of another MB-SMF, which that MB-SMF reported released */
int smf_mbs_removal_tell_context_released(smf_mbs_ctx_cons_t *cons);

/* A PDU session whose user plane is not activated is not sent the command at once: it is marked, and told when its user plane is activated
 * (smf_mbs_removal_up_activated(), which the activation calls). A PDU session that goes before that is forgotten
 * (smf_mbs_removal_forget()); smf_mbs_removal_final() forgets them all. Returns the number of PDU sessions told. */
int smf_mbs_removal_up_activated(smf_sess_t *sess);
void smf_mbs_removal_forget(ogs_pool_id_t sess_id);
void smf_mbs_removal_final(void);

/* The NG-RAN node rejected QoS flows dedicated for multicast of the PDU session (smf_mbs_assoc_flow_rejected() marked them): the UE is told to
 * delete them in a PDU SESSION MODIFICATION COMMAND of the SMF's own. Returns false when there is no flow to delete. */
bool smf_mbs_removal_release_flows(smf_sess_t *sess);

/* The QoS of the multicast MBS session \p mbs_sess (its QoS flows) was updated: the QoS flows dedicated for multicast of each PDU session that
 * joined it follow the update, and the PDU session that has a flow added, modified or deleted is sent a PDU SESSION MODIFICATION COMMAND with the
 * Authorized QoS flow descriptions of them (create, modify, delete), with the N2 SM information of the flows when its user plane is activated;
 * the DL PDRs of the individual delivery are given again. The same for the context of a session of another MB-SMF (\p cons, as that MB-SMF
 * reported the QoS flows). Returns the number of PDU sessions told.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.6. */
int smf_mbs_removal_tell_qos_updated(smf_mbs_sess_t *mbs_sess);
int smf_mbs_removal_tell_context_qos_updated(smf_mbs_ctx_cons_t *cons);

/* The QoS flows dedicated for multicast of the PDU session that the SMF marked to be created or deleted (smf_mbs_assoc_flows_join() and
 * smf_mbs_assoc_flows_leave()) are told to the UE in a PDU SESSION MODIFICATION COMMAND, with the N2 SM information of them when the user plane of
 * the PDU session is activated. Returns false when there is no flow to tell.
 * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.5 and 7.2.4.2.6. */
bool smf_mbs_removal_tell_flows_changed(smf_sess_t *sess);

/* The same for flows that the NG-RAN node has (smf_mbs_assoc_flows_release_inactive() marked them): the N2 SM information that releases them goes
 * with the command, in the same message to the AMF. Returns false when there is no flow to delete. */
bool smf_mbs_removal_release_flows_at_ngran(smf_sess_t *sess);

/* The function that sends the N1 SM container to the AMF (Namf_Communication_N1N2MessageTransfer, taking the ownership of the buffer in
 * \p param); NULL puts the default one back. For the tests. */
typedef void (*smf_mbs_removal_sender_f)(smf_sess_t *sess, smf_n1_n2_message_transfer_param_t *param);
void smf_mbs_removal_set_sender(smf_mbs_removal_sender_f sender);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_REMOVAL_H */
