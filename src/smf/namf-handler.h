/*
 * Copyright (C) 2019 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef SMF_NAMF_HANDLER_H
#define SMF_NAMF_HANDLER_H

#ifdef __cplusplus
extern "C" {
#endif

#include "context.h"
#include "mbs-n3mb.h"

bool smf_namf_comm_handle_n1_n2_message_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        int state, ogs_sbi_message_t *recvmsg);

bool smf_namf_comm_handle_n1_n2_message_transfer_failure_notify(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/* Network triggered activation of the user plane of a PDU session: from here to the answer of the NG-RAN it is ACTIVATING */
void smf_namf_comm_activate_user_plane(smf_sess_t *sess);
/* The NG-RAN was not asked for it: the user plane that was being activated is deactivated */
void smf_namf_comm_user_plane_activation_failed(smf_sess_t *sess);

/* Namf_MBSBroadcast Service API */

bool smf_namf_handle_mbs_broadcast_context_create_response(
        smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, ogs_sbi_message_t *recvmsg);

bool smf_namf_handle_mbs_broadcast_context_update_response(
        smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, ogs_sbi_message_t *recvmsg);

bool smf_namf_handle_mbs_broadcast_context_delete_response(
        smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, ogs_sbi_message_t *recvmsg);

bool smf_namf_handle_mbs_broadcast_context_status_notify(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/* The 200 OK of a ContextStatusNotify that carried Broadcast Session Transport Request Transfer containers: one
 * answer of \p answers for each, \p count of them (1..SMF_MBS_MAX_TRANSPORT_ANSWERS). */
ogs_sbi_response_t *smf_namf_build_transport_answers_response(
        OpenAPI_context_status_notification_t *notification, const smf_mbs_transport_answer_t *answers, int count);
/* N2 SM information push for the UEs of an activating multicast MBS session (TS 23.247 cl.7.2.5.2
 * steps 4b and 8b) */
void smf_mbs_send_activation_n2_transfer(
        smf_mbs_sess_t *mbs_sess, OpenAPI_list_t *supi_list);
/* The joined UEs of a multicast MBS session that is activated: step 3 for those with a deactivated user plane (TS
 * 23.247 V19.3.0 clause 7.2.5.2) */
void smf_mbs_activate_joined_ues(smf_mbs_sess_t *mbs_sess);
/* After a handover, tells the NG-RAN the new Area Session ID of the MBS sessions of \p sess, if any changed */
void smf_mbs_send_area_session_changes(smf_sess_t *sess);
/* PDU Session Modification of every UE joined to a multicast MBS session whose MBS service area was updated (TS 23.247
 * V19.3.0 clause 7.2.6 step 12) */
void smf_mbs_send_service_area_update(smf_mbs_sess_t *mbs_sess);
/* The same with the multicast session security context, after an update of the MSK. It goes only to the UE. */
void smf_mbs_send_security_context_update(smf_mbs_sess_t *mbs_sess);
/* The release of a multicast MBS session: its joined UEs are removed from it (TS 23.247 V19.3.0 clause 7.2.2.3). A UE
 * without user plane is informed when it has one, by smf_mbs_send_removals(). */
void smf_mbs_remove_joined_ues(smf_mbs_sess_t *mbs_sess);
/* Removes the UE of \p sess, which is out of the MBS service area of \p mbs_sess, from it, and informs it in the same way */
void smf_mbs_remove_ue_out_of_area(smf_mbs_sess_t *mbs_sess, smf_sess_t *sess);
/* Removes the UE from the MBS sessions that its subscription data no longer authorizes, and informs it in the same way */
void smf_mbs_remove_unauthorized_ue(smf_ue_t *smf_ue);
/* Informs the UE, and the NG-RAN, of the MBS sessions that the PDU session was removed from, if any */
void smf_mbs_send_removals(smf_sess_t *sess);
/* The NG-RAN is being told of the leaves and the removals of \p mbs_list, before smf_mbs_individual_signalled(). \p ue_left: the
 * UE is out of the MBS sessions whatever the NG-RAN answers. */
void smf_mbs_removals_sent_to_ran(smf_sess_t *sess, ogs_list_t *mbs_list, bool ue_left);
/* The NG-RAN did what it was told, or nothing of it: then it is told again, and the UE is if it is still to leave the MBS session.
 * \p handover: it refused because of a handover, and is told after it. */
void smf_mbs_removals_taken_by_ran(smf_sess_t *sess);
void smf_mbs_removals_refused_by_ran(smf_sess_t *sess, bool handover);
/* The UE joins the MBS session of \p tmgi again: neither the UE nor the NG-RAN is to be told that it is out of it */
void smf_mbs_removals_forget(smf_sess_t *sess, const ogs_tmgi_t *tmgi);

/* Namf_MT UEReachabilityInfoNotify, served by this SMF (TS 29.518 cl.5.4.2.5.1) */
void smf_namf_mt_handle_ue_reachability_info_notify(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/* Namf_MT EnableGroupReachability response (TS 29.518 cl.5.4.2.4.1) */
/*
 * The response of an AMF to a Namf_MBSCommunication_N2MessageTransfer request (TS 29.518 V19.8.0 clause 5.7.2.2 step 2a: "On
 * success, the AMF shall respond with a "200 OK" status code with MbsN2MessageTransferRspData data structure."): logged.
 */
/*
 * The notification of an AMF about the failure of an N2 message of a multicast MBS session at NG-RAN nodes (TS 29.518 V19.8.0
 * clause 5.7.2.3, the POST to the notification URI of the N2MessageTransfer request): for each failure the NG-RAN node is taken
 * out of the context of the session (TS 23.527 V18.6.0 clause 8.4.1.2: "To enable the MB-SMF to be notified about this
 * failure and to remove the NG RAN node ID from its MBS session context, the MB-SMF shall include a notification URI in every
 * Namf_MBSCommunication_N2MessageTransfer Request it sends"). Returns the number of entries removed, or -1 when no multicast
 * session has the MBS Session ID (and Area Session ID) of the notification.
 */
int smf_namf_take_mbs_comm_notification(const OpenAPI_notification_t *notification);

/* Namf_MBSCommunication Notify, received at the notification URI the MB-SMF gave: answered "204 No Content" */
bool smf_namf_handle_mbs_comm_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

void smf_namf_handle_mbs_multicast_n2_message_transfer_response(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg);

void smf_namf_mt_handle_enable_group_reachability_response(
        smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg);

#ifdef __cplusplus
}
#endif

#endif /* SMF_NAMF_HANDLER_H */
