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

#ifndef SMF_MBS_INDIVIDUAL_H
#define SMF_MBS_INDIVIDUAL_H

#include "context.h"
#include "mbs-assoc.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 5GC Individual MBS traffic delivery (TS 23.247 V19.3.0 clauses 7.2.1.3, 7.2.3 and 7.2.5): the UPF of a PDU session that
 * joined a multicast MBS session delivers its data over the PDU session while the NG-RAN node that serves the UE does not
 * support MBS, and the NG-RAN node gets it by 5GC Shared MBS traffic delivery when it does.
 */

/* The entries of a Requested MBS container that the SMF accepts, or the MBS sessions that the UE is removed from: the PDU
 * session gets the QoS flows of the MBS sessions it joins, and those of the ones it leaves are to be removed. Before the N1 and
 * N2 information is made. */
void smf_mbs_individual_prepare(smf_sess_t *sess, ogs_list_t *mbs_nas_session_info_list);
/* That information, or that of a PDU session modification for \p mbs_nas_session_info_list, was sent to the UE (\p ue) and to
 * the NG-RAN (\p ran) */
void smf_mbs_individual_signalled(smf_sess_t *sess, ogs_list_t *mbs_nas_session_info_list, bool ue, bool ran);

/* What the UE, the NG-RAN and the UPF have of the MBS sessions is brought to what the PDU session is to have now: after a
 * change of the MBS sessions, of the QoS flows, of the user plane or of the NG-RAN node. Nothing is sent when nothing has
 * changed. */
void smf_mbs_individual_update(smf_sess_t *sess);
/* The same for the PDU sessions that joined \p mbs_sess, whose activity status, QoS or area has changed */
void smf_mbs_individual_session_changed(smf_mbs_sess_t *mbs_sess);
/* The MB-UPF of \p mbs_sess has another low layer SSM: the UPFs that receive it by multicast are told */
void smf_mbs_individual_multicast_changed(smf_mbs_sess_t *mbs_sess);
/* The PDU session goes on as a PDN connection: it leaves its MBS sessions, which neither the UE nor the NG-RAN is told */
void smf_mbs_individual_moved_to_eps(smf_sess_t *sess);
/* The UDM gave the MBS subscription data \p data, which is taken: the NG-RAN is told of the MBS assistance information that the UE
 * did not have before */
void smf_mbs_individual_take_subscription_data(smf_ue_t *smf_ue, OpenAPI_mbs_subscription_data_t *data);

/* === The answers of the NG-RAN ======================================== */

#define SMF_MBS_MAX_NUM_OF_QFI 64

/* The QoS Flow Identifiers of a list of an N2 SM container */
typedef struct smf_mbs_qfi_list_s {
    int num;
    uint8_t qfi[SMF_MBS_MAX_NUM_OF_QFI];
} smf_mbs_qfi_list_t;

/* \p support is SMF_RAN_MBS_NOT_SUPPORTED without the MBS Support Indicator in the answer */

/* The PDU session was set up in an NG-RAN node with the QoS flows \p accepted */
void smf_mbs_individual_ran_setup(smf_sess_t *sess, smf_ran_mbs_support_e support, const smf_mbs_qfi_list_t *accepted);
/* The answer to a modification */
void smf_mbs_individual_ran_modified(smf_sess_t *sess, smf_ran_mbs_support_e support,
        const smf_mbs_qfi_list_t *accepted, const smf_mbs_qfi_list_t *failed);
/* The NG-RAN node did nothing of a modification */
void smf_mbs_individual_ran_refused(smf_sess_t *sess);
/* The UE is in another NG-RAN node, which goes on with \p accepted (Xn handover) */
void smf_mbs_individual_path_switched(smf_sess_t *sess, smf_ran_mbs_support_e support, const smf_mbs_qfi_list_t *accepted);
/* An NG-RAN node is ready to take the UE (N2 handover), and took it, or did not */
void smf_mbs_individual_handover_prepared(smf_sess_t *sess, smf_ran_mbs_support_e support, const smf_mbs_qfi_list_t *accepted);
void smf_mbs_individual_handover_completed(smf_sess_t *sess);
void smf_mbs_individual_handover_cancelled(smf_sess_t *sess);

/* === N4 =============================================================== */

/* The PFCP Session Modification Request with the changes of the rules for the MBS sessions */
ogs_pkbuf_t *smf_mbs_individual_build_n4_request(uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact);
/* The MBS Session N4 Control Information of a PFCP Session Establishment Request, which makes the rules again (after a restart
 * of the UPF). \p control holds what \p message refers to: OGS_PFCP_MAX_MBS_SESSION_N4 elements. */
void smf_mbs_individual_restore_n4(smf_sess_t *sess, ogs_pfcp_tlv_mbs_session_n4_control_information_t *message,
        ogs_pfcp_mbs_n4_control_information_t *control);
/* A Usage Report of the UPF about the URR \p urr_id: \p xid is the request that it answers, 0 for none. Returns false when the URR
 * is not of 5GC Individual MBS traffic delivery. */
bool smf_mbs_individual_take_usage(smf_sess_t *sess, uint32_t xid, uint32_t urr_id, ogs_tlv_octet_t *volume_measurement);
/* The request \p xid is answered: \p accepted, or refused, or without answer. smf_mbs_individual_update() goes on. */
void smf_mbs_individual_n4_answered(smf_sess_t *sess, uint32_t xid, bool accepted);
/* The MBS Session N4 Information of a PFCP Session Establishment, Modification or Deletion Response */
void smf_mbs_individual_take_n4_information(smf_sess_t *sess, ogs_pfcp_tlv_mbs_session_n4_information_t *message);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_INDIVIDUAL_H */
