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

#ifndef SMF_MBS_INDIV_H
#define SMF_MBS_INDIV_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 5GC Individual MBS traffic delivery, the SMF side: a PDU session whose NG-RAN node does not support MBS receives the data of the
 * multicast MBS sessions it joined over its own N3 tunnel. The SMF puts downlink PDRs for the data of each such MBS session into the
 * PFCP session of the PDU session (MBS Session N4 Control Information), the UPF receives the data from the MB-UPF over N19mb, and the
 * SMF, combined with the MB-SMF, tells the MB-UPF where to send it (ContextUpdate of an SMF).
 */

/* What the NG-RAN node of a PDU session said of its support of MBS (smf_sess_t.mbs_ngran_support) */
typedef enum smf_mbs_ngran_support_e {
    SMF_MBS_NGRAN_SUPPORT_UNKNOWN = 0,      /* no response of the NG-RAN node yet */
    SMF_MBS_NGRAN_SUPPORT_YES,              /* it gave the MBS Support Indicator */
    SMF_MBS_NGRAN_SUPPORT_NO,               /* it did not */
} smf_mbs_ngran_support_e;

/* The transfers of the PDU session resource procedures that the MBS Support Indicator is an extension of */
typedef enum smf_mbs_support_transfer_e {
    SMF_MBS_SUPPORT_SETUP_RESPONSE,         /* PDU Session Resource Setup Response Transfer */
    SMF_MBS_SUPPORT_MODIFY_RESPONSE,        /* PDU Session Resource Modify Response Transfer */
    SMF_MBS_SUPPORT_PATH_SWITCH_REQUEST,    /* Path Switch Request Transfer */
    SMF_MBS_SUPPORT_HANDOVER_REQUEST_ACK,   /* Handover Request Acknowledge Transfer */
} smf_mbs_support_transfer_e;

struct NGAP_ProtocolExtensionContainer;

/* Whether the extensions of the transfer hold the MBS Support Indicator: the NG-RAN node supports MBS.
 * Basis: 3GPP TS 38.413 V19.4.0, clause 8.2.1.2. */
bool smf_mbs_ngran_support_in_extensions(struct NGAP_ProtocolExtensionContainer *ext, smf_mbs_support_transfer_e transfer);

/* The same with the value of the indicator: 0 for no indicator (the NG-RAN node does not support MBS), 1 for multicast MBS support, 2 for
 * multicast MBS support with reception in RRC_INACTIVE state. Basis: 3GPP TS 38.413 V19.4.0, clause 9.3.1.210. */
int smf_mbs_ngran_support_level_in_extensions(struct NGAP_ProtocolExtensionContainer *ext, smf_mbs_support_transfer_e transfer);

/* Whether the data of the MBS session is delivered to the PDU session individually: the PDU session joined it, its NG-RAN node did
 * not give the MBS Support Indicator, the session is not deactivated or being released, and the UPF of the PDU session supports it.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
bool smf_mbs_indiv_wanted(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);

/* The operator's choice (smf.mbsIndividualKeepOnDeactivation) of what the SMF does with the DL PDRs of a deactivated multicast MBS session:
 * off, they are removed; on, the UPF keeps receiving the data over N19mb and the PDRs are associated with a FAR that drops it, until the
 * session is activated again or released. Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
void smf_mbs_indiv_keep_configure(bool keep);
bool smf_mbs_indiv_keep_enabled(void);

/* Whether the DL PDRs of a deactivated MBS session are kept with a FAR that drops: the choice is on, and the PDU session is the one that
 * the delivery would be for (as smf_mbs_indiv_wanted(), but for the activity of the MBS session, which has to be stopped). */
bool smf_mbs_indiv_keep_wanted(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);

/* The FAR that drops, which the DL PDRs of the MBS session's data have while the delivery is suspended (NULL when there is none); created
 * (the PDRs are not associated with it before the UPF accepted it); removed, and with it the suspension (the PDRs that have it go back to
 * the FAR of the N3 tunnel); and the DL PDRs of the MBS session associated with the FAR that is given. */
ogs_pfcp_far_t *smf_mbs_indiv_drop_far(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);
ogs_pfcp_far_t *smf_mbs_indiv_drop_far_create(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);
void smf_mbs_indiv_drop_far_remove(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);
void smf_mbs_indiv_pdrs_follow(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, ogs_pfcp_far_t *far);

/*
 * The delivery method of a multicast MBS session that the PDU session joined is shared while its NG-RAN node supports MBS (or has not said),
 * and individual while it does not. The observer is called when the method changes, after the PDU session joined (the first time for a PDU
 * session whose NG-RAN node does not support MBS: the join starts as shared), at the move between an NG-RAN node that supports MBS and one
 * that does not, so that the part of the SMF that charges the PDU session can close the time of the previous method (smf_pdu_chf_delivery_changed()
 * of the charging of the PDU session, where that is built in). No observer, no call.
 * Basis: 3GPP TS 32.255 V19.7.0, clause 5.2.2.24.3.
 */
typedef void (*smf_mbs_indiv_delivery_f)(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, bool individual);
void smf_mbs_indiv_set_delivery_observer(smf_mbs_indiv_delivery_f observer);

/* The NG-RAN node of the PDU session answered: with the MBS Support Indicator, or without. What is to change at the UPF follows. */
void smf_mbs_indiv_ngran_support(smf_sess_t *sess, bool supported);

/* The same with the level of the indicator (smf_mbs_ngran_support_level_in_extensions()): what the NG-RAN node said of reception in
 * RRC_INACTIVE state is kept as well. */
void smf_mbs_indiv_ngran_support_level(smf_sess_t *sess, int level);

/* Puts the PFCP session of the PDU session right: the DL PDRs of every joined MBS session that is delivered individually, and none of
 * the others. */
void smf_mbs_indiv_sync(smf_sess_t *sess);

/* The MBS session was activated or deactivated, or is released: the PDU sessions that joined it follow */
void smf_mbs_indiv_session_changed(smf_mbs_sess_t *mbs_sess);

/* The QoS flows of the MBS session, and with them the QoS flows dedicated for multicast of \p sess, were updated: when the DL PDRs of the
 * session's data are in the UPF they are taken away, and given again with the QoS flows as they are now.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.6. */
void smf_mbs_indiv_qos_changed(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);

/* The PDU session leaves the MBS session (smf_mbs_sess_remove_joined_ue() tells it, before the join is removed): the DL PDRs of the
 * session's data go, unless the PDU session itself is removed */
void smf_mbs_indiv_left(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);

/* Whether the UPF is given the Multicast Transport Information of the MBS session: the MB-UPF gave a multicast address and the SMF is not
 * configured for unicast transport over N19mb. */
bool smf_mbs_indiv_multicast_transport(smf_mbs_sess_t *mbs_sess);

/* The DL PDRs for the data of the MBS session in the PFCP session of the PDU session: created (one per multicast QoS flow, each with the
 * QFI of the flow, the N3 FAR and the QER of the associated QoS flow, or of the default QoS flow when the PDU session has none), and
 * found. The number of PDRs is returned. */
int smf_mbs_indiv_create_pdrs(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, ogs_pfcp_pdr_t **pdrs, int max);
int smf_mbs_indiv_find_pdrs(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, ogs_pfcp_pdr_t **pdrs, int max);

/* The QER of an associated QoS flow that a DL PDR of the MBS session's data has (the PDR of a QoS flow with none has the QER of the default QoS
 * flow, and NULL is returned for it), and the removal of the PDR together with that QER */
ogs_pfcp_qer_t *smf_mbs_indiv_own_qer(smf_sess_t *sess, const ogs_pfcp_pdr_t *pdr);
void smf_mbs_indiv_pdr_remove(smf_sess_t *sess, ogs_pfcp_pdr_t *pdr);

/* The N19mb DL tunnel of the UPF that the SMF gave to the MB-SMF for the MBS session; NULL when there is none */
smf_mbs_n19mb_upf_t *smf_mbs_indiv_find_upf(smf_mbs_sess_t *mbs_sess, const ogs_pfcp_node_t *node);

/* What the UPF reported for an MBS session in the response to the association, the dissociation or the deletion of a PFCP session: the
 * N19mb DL tunnel it allocated is given to the MB-SMF, and a tunnel it removes is released there. */
void smf_mbs_indiv_handle_n4_information(smf_sess_t *sess, const ogs_pfcp_mbs_session_n4_info_t *info);

/* The MBS Session N4 Information IEs of a response (an array of OGS_PFCP_MAX_NUM_OF_MBS_N4_INFO) */
void smf_mbs_indiv_handle_response_informations(smf_sess_t *sess, ogs_pfcp_tlv_mbs_session_n4_information_t *infos);

/* The answer to the association (associate) or dissociation of the PDU session with the MBS session came with the Cause */
void smf_mbs_indiv_handle_response(smf_sess_t *sess, ogs_pool_id_t mbs_sess_id, bool associate, uint8_t cause);

/* The answer to the Session Modification Request that suspends the delivery (the DL PDRs get the FAR that drops) or, with resume, takes it
 * up again: the PDRs follow the FAR only when the UPF accepted the request. */
void smf_mbs_indiv_handle_keep_response(smf_sess_t *sess, ogs_pool_id_t mbs_sess_id, bool resume, uint8_t cause);

/* The MB-UPF of the multicast MBS session allocated a new LL SSM address and C-TEID (a restoration after its failure without restart):
 * the UPF of each PDU session that receives the session individually by multicast transport is told, and joins the new tree and leaves the
 * previous one. smf_mbs_indiv_handle_transport_response() is the answer of the UPF. */
void smf_mbs_indiv_transport_changed(smf_mbs_sess_t *mbs_sess);
void smf_mbs_indiv_handle_transport_response(smf_sess_t *sess, ogs_pool_id_t mbs_sess_id, uint8_t cause);

/*
 * MBS charging of the individual delivery: when the MB-SMF is configured for MBS charging (smf.mbsCharging, mbs-charging.h), the SMF asks the UPF
 * to measure the volume of the MBS data that reaches the UE over its PDU session. The URR is provisioned with the DL PDRs of the MBS session's
 * data (smf_mbs_indiv_create_pdrs()), with no quota and the volume as the only measurement, and goes with them when the PDU session is
 * dissociated from the MBS session. The UPF needs no feature for it. Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.4.
 */

/* The URR of the PDU session for the MBS session's data; NULL when there is none (charging is off, or the PDU session did not join) */
ogs_pfcp_urr_t *smf_mbs_indiv_charging_urr(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);

/* The usage of the URR leaves the PFCP session with the DL PDRs: the URR is removed, as the Remove URR IE of the request that dissociates it */
void smf_mbs_indiv_charging_urr_drop(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);

/* A Usage Report IE of the UPF: when its URR is one of an MBS session's data (the one of \p mbs_sess, or any when that is NULL) the volume is added
 * to the usage of the join of the PDU session and logged, and true is returned; false for the report of another URR. */
bool smf_mbs_indiv_take_usage_report(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, const char *source, const ogs_pfcp_tlv_urr_id_t *urr_id,
        const ogs_pfcp_tlv_ur_seqn_t *seqn, const ogs_pfcp_tlv_volume_measurement_t *volume);
bool smf_mbs_indiv_take_usage_report_of_report_request(smf_sess_t *sess, const ogs_pfcp_tlv_usage_report_session_report_request_t *report);
void smf_mbs_indiv_take_usage_reports_of_deletion_response(smf_sess_t *sess, const ogs_pfcp_session_deletion_response_t *rsp);
void smf_mbs_indiv_take_usage_reports_of_modification_response(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess,
        const ogs_pfcp_session_modification_response_t *rsp);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_INDIV_H */
