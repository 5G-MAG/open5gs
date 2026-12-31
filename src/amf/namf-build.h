/*
 * Copyright (C) 2019,2020 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef AMF_NAMF_BUILD_H
#define AMF_NAMF_BUILD_H

#ifdef __cplusplus
extern "C" {
#endif

#include "context.h"

ogs_sbi_request_t *amf_namf_comm_build_ue_context_transfer(
        amf_ue_t *amf_ue, void *data);
ogs_sbi_request_t *amf_namf_comm_build_registration_status_update(
        amf_ue_t *amf_ue, void *data);

/* Namf_MBSBroadcast Service - shared helpers */
OpenAPI_mbs_session_id_t *amf_namf_build_mbs_session_id(const ogs_tmgi_t *tmgi, const char *nid);

/* Namf_MBSBroadcast Service - ContextStatusNotify service operation (TS 29.518 cl.5.6.2.5) */
ogs_sbi_request_t *amf_namf_build_mbs_broadcast_context_status_notify(
        amf_mbs_context_t *mbs_context, ogs_list_t *n2_info_list, OpenAPI_operation_status_e operation_status,
        bool released_ind, const amf_gnb_t *required_release_gnb);

/* The same, reporting the NG-RAN \p ngran_gnb as \p indication (NG_RAN_RESTART_OR_START, ...) in the operation event */
ogs_sbi_request_t *amf_namf_build_mbs_broadcast_context_status_notify_event(
        amf_mbs_context_t *mbs_context, ogs_list_t *n2_info_list, OpenAPI_operation_status_e operation_status,
        bool released_ind, const amf_gnb_t *ngran_gnb, OpenAPI_ngran_failure_indication_e indication);

/* As the one above; with \p amf_id (not NULL) an operation event AMF_CHANGE names this AMF as the one that took over */
ogs_sbi_request_t *amf_namf_build_mbs_broadcast_context_status_notify_amf_change(
        amf_mbs_context_t *mbs_context, ogs_list_t *n2_info_list, OpenAPI_operation_status_e operation_status,
        bool released_ind, const amf_gnb_t *required_release_gnb, OpenAPI_ngran_failure_indication_e indication,
        const char *amf_id);

/* As the one above, for the Area Session ID with the index \p area_index of a context that has several: a ContextStatusNotify is
 * for one Area Session ID. The first of them is the one of the builders above. */
ogs_sbi_request_t *amf_namf_build_mbs_broadcast_context_status_notify_area(
        amf_mbs_context_t *mbs_context, ogs_list_t *n2_info_list, OpenAPI_operation_status_e operation_status,
        bool released_ind, const amf_gnb_t *required_release_gnb, OpenAPI_ngran_failure_indication_e indication,
        const char *amf_id, int area_index);

/* How many ContextStatusNotify requests a notification of \p mbs_context is: one for each Area Session ID of a context that has
 * several, else one */
int amf_namf_mbs_notify_area_count(const amf_mbs_context_t *mbs_context);

/* Whether the n2MbsSmInfo entry's ranId \p ran_id names \p gnb (the same GlobalRanNodeId the AMF builds for it) */
bool amf_namf_ran_id_is_gnb(const amf_gnb_t *gnb, OpenAPI_global_ran_node_id_t *ran_id);

/*
 * The Namf_MBSCommunication_Notify request for the failure of the N2 message of \p pending at \p gnb with the NGAP \p cause
 * (TS 29.518 V19.8.0 clause 5.7.2.3 and table 6.6.6.2.5-1, Notification: mbsSessionId, areaSessionId, failureList with the
 * ranId and the ranFailureCause of the failure, notifyCorrelationId). NULL when the node has no valid gNB ID.
 */
/* The RanFailure of the NG-RAN node \p gnb that failed an N2 message of a multicast MBS session with the NGAP \p cause: its ranId
 * and ranFailureCause (TS 29.518 V19.8.0 clause 6.6.6.2.6). NULL when the node ID is not known or the cause is not one of the
 * five groups. The caller owns it. */
OpenAPI_ran_failure_t *amf_namf_build_ran_failure(const amf_gnb_t *gnb, const NGAP_Cause_t *cause);

ogs_sbi_request_t *amf_namf_build_mbs_comm_notify(
        const amf_mbs_comm_pending_t *pending, const amf_gnb_t *gnb, const NGAP_Cause_t *cause);

/*
 * The Namf_MBSCommunication_Notify request for NG-RAN nodes that the AMF could not reach (TS 29.518 V19.8.0 clause 5.7.2.3
 * and table 6.6.6.2.5-1): the TMGI and the NID (NULL for none), the Area Session ID if \p has_area_session_id, the \p failure_list of RanFailure (not
 * taken over) and the \p notify_correlation_id if not NULL, for \p notify_uri.
 */
ogs_sbi_request_t *amf_namf_build_mbs_comm_notify_failures(const ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id,
        uint16_t area_session_id, const char *notify_uri, const char *notify_correlation_id,
        OpenAPI_list_t *failure_list);

/* The GlobalRanNodeId of \p gnb, as the AMF writes it everywhere (NULL when the node has no gNB ID); free it with
 * OpenAPI_global_ran_node_id_free() */
OpenAPI_global_ran_node_id_t *amf_namf_build_gnb_ran_id(const amf_gnb_t *gnb);

/* The same from the identity a record kept (NULL when the gNB ID length is not 22 to 32 bits) */
OpenAPI_global_ran_node_id_t *amf_namf_build_ran_node_id(
        const ogs_plmn_id_t *plmn_id, const uint8_t *gnb_id_buf, size_t gnb_id_buf_size, uint8_t gnb_id_bit_length);

/* Whether one of the GlobalRanNodeId items of \p ran_id_list names \p gnb */
bool amf_namf_ran_id_list_has_gnb(const OpenAPI_list_t *ran_id_list, const amf_gnb_t *gnb);

/* n2MbsSmInfoList of a Namf_MBSBroadcast response or notification, with its binary parts added to \p message */
OpenAPI_list_t *amf_namf_build_n2_mbs_sm_info_list(ogs_sbi_message_t *message, ogs_list_t *n2_info_list);
void amf_namf_free_n2_mbs_sm_info_list(OpenAPI_list_t *list);

/* Namf_MT UEReachabilityInfoNotify for one reachable UE (TS 29.518 cl.5.4.2.5.1) */
ogs_sbi_request_t *amf_namf_mt_build_ue_reachability_info_notify(
        amf_mbs_reachability_t *reachability, char *supi);

#ifdef __cplusplus
}
#endif

#endif /* AMF_NAMF_BUILD_H */
