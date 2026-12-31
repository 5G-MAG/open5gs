/*
 * Copyright (C) 2019-2025 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef AMF_SBI_PATH_H
#define AMF_SBI_PATH_H

#include "nausf-build.h"
#include "nudm-build.h"
#include "nsmf-build.h"
#include "npcf-build.h"
#include "nnssf-build.h"
#include "nnrf-build.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct amf_sbi_xact_ctx_s {
    /*
     * Snapshot of the RAN-UE identifier associated with the
     * SBI transaction at the time the request was sent.
     *
     * This is required because the session's current RAN-UE
     * may change before the asynchronous response arrives.
     */
    ogs_pool_id_t ran_ue_id;
} amf_sbi_xact_ctx_t;

int amf_sbi_open(void);
void amf_sbi_close(void);

bool amf_sbi_send_request(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_xact_t *xact);

#define AMF_CREATE_SM_CONTEXT_NO_STATE                  0

#define AMF_UE_INITIATED_DE_REGISTERED                  1
#define AMF_NETWORK_INITIATED_IMPLICIT_DE_REGISTERED    2
#define AMF_NETWORK_INITIATED_EXPLICIT_DE_REGISTERED    3

#define AMF_UPDATE_SM_CONTEXT_ACTIVATED                 11
#define AMF_UPDATE_SM_CONTEXT_SETUP_FAIL                12
#define AMF_UPDATE_SM_CONTEXT_DEACTIVATED               13
#define AMF_UPDATE_SM_CONTEXT_REGISTRATION_REQUEST      14
#define AMF_UPDATE_SM_CONTEXT_SERVICE_REQUEST           15
#define AMF_UPDATE_SM_CONTEXT_MODIFIED                  16
#define AMF_UPDATE_SM_CONTEXT_N2_RELEASED               17
#define AMF_UPDATE_SM_CONTEXT_N1_RELEASED               18
#define AMF_UPDATE_SM_CONTEXT_DUPLICATED_PDU_SESSION_ID 19
#define AMF_UPDATE_SM_CONTEXT_PATH_SWITCH_REQUEST       20
#define AMF_UPDATE_SM_CONTEXT_HANDOVER_REQUIRED         21
#define AMF_UPDATE_SM_CONTEXT_HANDOVER_REQ_ACK          22
#define AMF_UPDATE_SM_CONTEXT_HANDOVER_NOTIFY           23
#define AMF_UPDATE_SM_CONTEXT_HANDOVER_CANCEL           24
#define AMF_UPDATE_SM_CONTEXT_MA_RELEASED               25
#define AMF_RELEASE_SM_CONTEXT_NO_STATE                 31
#define AMF_RELEASE_SM_CONTEXT_REGISTRATION_ACCEPT      33
#define AMF_RELEASE_SM_CONTEXT_SERVICE_ACCEPT           34
#define AMF_REMOVE_S1_CONTEXT_BY_LO_CONNREFUSED         51
#define AMF_REMOVE_S1_CONTEXT_BY_RESET_ALL              52
#define AMF_REMOVE_S1_CONTEXT_BY_RESET_PARTIAL          53
#define AMF_REMOVE_N2_CONTEXT_BY_ERROR_INDICATION       54

/* The state of the Update SM Context that asks the SMF to release a PDU session (the release indication, with the cause) */
#define AMF_UPDATE_SM_CONTEXT_AMF_REQUESTED_RELEASE     26

/*
 * TS23.502
 * 4.3.2.2.3 SMF selection
 */
#define AMF_SMF_SELECTION_IN_VPLMN_IN_NON_ROAMING_OR_LBO    1
#define AMF_SMF_SELECTION_IN_VPLMN_IN_HOME_ROUTED           2
#define AMF_SMF_SELECTION_IN_HPLMN_IN_HOME_ROUTED           3

/*
 * TS23.502
 * 4.2.2.2.3 Registration with AMF re-allocation: Nnssf_NSSelection_Get of the Registration
 */
#define AMF_NSSF_SELECTION_FOR_REGISTRATION                 4

/* The default notification subscription for the N1 messages of the class 5GMM at the NF profile of this AMF, when it is configured to accept a Registration with AMF re-allocation */
bool amf_sbi_add_n1_default_notification_subscription(ogs_sbi_nf_instance_t *nf_instance);

int amf_ue_sbi_discover_and_send(
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(amf_ue_t *amf_ue, void *data),
        amf_ue_t *amf_ue, int state, void *data);
int amf_sess_sbi_discover_and_send(
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(amf_sess_t *sess, void *data),
        ran_ue_t *ran_ue, amf_sess_t *sess, int state, void *data);
/* The discovery option for the MB-SMF of the session of \p mc_ctx (its MBS Session ID and, if it has one, its Area Session ID);
 * NULL when the option cannot be made, the discovery is then by service name alone */
ogs_sbi_discovery_option_t *amf_mbs_multicast_gnb_context_discovery_option(
        const amf_mbs_multicast_gnb_context_t *mc_ctx);
int amf_mbs_multicast_gnb_context_sbi_discover_and_send(
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(void *context, void *data),
        amf_mbs_multicast_gnb_context_t *mc_ctx, void *data);

int amf_sess_sbi_discover_by_nsi(
        ran_ue_t *ran_ue, amf_sess_t *sess,
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option, int state);

void amf_sbi_send_activating_session(
        ran_ue_t *ran_ue, amf_sess_t *sess, int state);

void amf_sbi_send_deactivate_session(
        ran_ue_t *ran_ue, amf_sess_t *sess, int state, int group, int cause);
/* The SMF is told that the user plane resources of an MA PDU session over 3GPP access were released locally */
void amf_sbi_send_ma_release_3gpp(ran_ue_t *ran_ue, amf_sess_t *sess);
/* The same for the resources over non-3GPP access: the SMF is asked to release them locally (maReleaseInd REL_MAPDU_OVER_N3GPP) */
void amf_sbi_send_ma_release_non_3gpp(ran_ue_t *ran_ue, amf_sess_t *sess);
void amf_sbi_send_deactivate_all_sessions(
        ran_ue_t *ran_ue, amf_ue_t *amf_ue, int state, int group, int cause);
void amf_sbi_send_deactivate_all_ue_in_gnb(amf_gnb_t *gnb, int state);

void amf_sbi_send_release_session(
        ran_ue_t *ran_ue, amf_sess_t *sess, int state, void *data);
void amf_sbi_send_release_all_sessions(
        ran_ue_t *ran_ue, amf_ue_t *amf_ue, int state, void *data);

bool amf_sbi_send_n1_n2_failure_notify(
        amf_sess_t *sess, OpenAPI_n1_n2_message_transfer_cause_e cause);

bool amf_sbi_send_mbs_broadcast_context_status_notify(
        amf_mbs_context_t *mbs_context, ogs_list_t *n2_info_list, OpenAPI_operation_status_e operation_status,
        bool released_ind, const amf_gnb_t *required_release_gnb);

/* The same, reporting the NG-RAN \p ngran_gnb as \p indication in the operation event */
/* Namf_MBSCommunication_Notify (TS 29.518 V19.8.0 clause 5.7.2.3): POSTs \p request, built for \p notify_uri, to that URI and
 * answers whether it was handed to the SBI. Takes the request. */
bool amf_sbi_send_mbs_comm_notify(const char *notify_uri, ogs_sbi_request_t *request);

bool amf_sbi_send_mbs_broadcast_ngran_event(
        amf_mbs_context_t *mbs_context, const amf_gnb_t *ngran_gnb, OpenAPI_ngran_failure_indication_e indication);

/*
 * Parses \p response, the answer of the NF Service Consumer to a ContextStatusNotify request, as the answer of that
 * request: its resource is Namf_MBSBroadcast_ContextStatusNotify whatever notifyUri the consumer chose (TS 29.518 V18.14.0
 * cl. 5.6.2.5 step 1: "The AMF shall send a POST request targeting the notification URI received from the NF Service
 * Consumer."), so the body is read as a ContextStatusNotificationResponse and not according to the path of that URI.
 */
int amf_sbi_parse_context_status_notify_response(ogs_sbi_message_t *message, ogs_sbi_response_t *response);

/*
 * A ContextStatusNotify that carries the Broadcast Session Transport Request Transfer \p transfer of NG-RAN node
 * \p gnb (TS 29.518 V18.14.0 clause 5.6.2.5); the answer of the MB-SMF is turned into the NGAP answer to \p gnb when it
 * arrives (or a failure when it does not). Returns false when the notification could not be sent.
 */
bool amf_sbi_send_mbs_broadcast_transport_request(
        amf_mbs_context_t *mbs_context, amf_gnb_t *gnb, const uint8_t *transfer, size_t transfer_len);

bool amf_ue_have_session_release_pending(amf_ue_t *amf_ue);
bool amf_sess_have_session_release_pending(amf_sess_t *sess);

/* UEReachabilityInfoNotify for a UE that has just become CM-CONNECTED (TS 23.247 cl.7.2.5.2 step 6) */
void amf_sbi_send_ue_reachability_info_notify(amf_ue_t *amf_ue);

#ifdef __cplusplus
}
#endif

#endif /* AMF_SBI_PATH_H */
