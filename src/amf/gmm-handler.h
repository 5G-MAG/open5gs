/*
 * Copyright (C) 2019-2024 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef GMM_HANDLER_H
#define GMM_HANDLER_H

#include "context.h"
#include "namf-handler.h"

#ifdef __cplusplus
extern "C" {
#endif

ogs_nas_5gmm_cause_t gmm_handle_registration_request(amf_ue_t *amf_ue,
        ogs_nas_security_header_type_t h, NGAP_ProcedureCode_t ngap_code,
        ogs_nas_5gs_registration_request_t *registration_request);
ogs_nas_5gmm_cause_t gmm_handle_registration_update(
        ran_ue_t *ran_ue, amf_ue_t *amf_ue,
        ogs_nas_5gs_registration_request_t *registration_request);
bool gmm_registration_request_from_old_amf(amf_ue_t *amf_ue,
        ogs_nas_5gs_registration_request_t *registration_request);

ogs_nas_5gmm_cause_t gmm_handle_service_request(amf_ue_t *amf_ue,
        ogs_nas_security_header_type_t h, NGAP_ProcedureCode_t ngap_code,
        ogs_nas_5gs_service_request_t *service_request);
ogs_nas_5gmm_cause_t gmm_handle_service_update(
        ran_ue_t *ran_ue, amf_ue_t *amf_ue,
        ogs_nas_5gs_service_request_t *service_request);

int gmm_handle_deregistration_request(amf_ue_t *amf_ue,
        ogs_nas_5gs_deregistration_request_from_ue_t *deregistration_request);

int gmm_handle_authentication_response(amf_ue_t *amf_ue,
        ogs_nas_5gs_authentication_response_t *authentication_response);

ogs_nas_5gmm_cause_t gmm_handle_identity_response(amf_ue_t *amf_ue,
        ogs_nas_5gs_identity_response_t *identity_response);

ogs_nas_5gmm_cause_t gmm_handle_security_mode_complete(amf_ue_t *amf_ue,
        ogs_nas_5gs_security_mode_complete_t *security_mode_complete);

int gmm_handle_ul_nas_transport(
        ran_ue_t *ran_ue, amf_ue_t *amf_ue,
        ogs_nas_5gs_ul_nas_transport_t *ul_nas_transport);

/* Returns the number of PDU sessions that the AMF released and asked the SMF to release */
int gmm_handle_notification_response(
        ran_ue_t *ran_ue, amf_ue_t *amf_ue,
        ogs_nas_5gs_notification_response_t *notification_response);

/*
 * The PDU session status IE of a REGISTRATION REQUEST (over \p access_type) or of a NOTIFICATION RESPONSE against the
 * MA PDU sessions that the AMF holds: \p psimask has the PDU sessions that the UE marks (bit n = PSI n). Returns the
 * number of MA PDU sessions released or left with the resources of one access released. \p release_state is the state
 * of the release request to the SMF for a session with resources on one access only.
 */
int gmm_ma_pdu_session_status(
        ran_ue_t *ran_ue, amf_ue_t *amf_ue, uint8_t access_type, uint16_t psimask, int release_state);

/* The request to the SMF to release a PDU session is amf_sbi_send_release_session(); a test replaces it */
void amf_gmm_set_release_session(
        void (*fn)(ran_ue_t *ran_ue, amf_sess_t *sess, int state, void *data));

/* The notice to the SMF that the resources of an MA PDU session over 3GPP access are released is amf_sbi_send_ma_release_3gpp() */
void amf_gmm_set_ma_release_3gpp(void (*fn)(ran_ue_t *ran_ue, amf_sess_t *sess));
/* The same for the resources over non-3GPP access, which a SERVICE REQUEST over non-3GPP access has released: amf_sbi_send_ma_release_non_3gpp() */
void amf_gmm_set_ma_release_non_3gpp(void (*fn)(ran_ue_t *ran_ue, amf_sess_t *sess));

/* Tells a UE operating as an MBSR, in a CONFIGURATION UPDATE COMMAND, that its MBSR authorization changed */
int gmm_update_mbsr_authorization(amf_ue_t *amf_ue);

/* Deregisters an MBSR the authorization of which changed or is not allowed, with or without the re-registration required
 * indication as the PLMN allows the MBSR to remain registered, and stops the wait for the NG-RAN node */
int gmm_mbsr_deregister(amf_ue_t *amf_ue);
/*
 * The Network-initiated Deregistration of an MBSR that is registered with authorization to act as MBSR waits for the NG-RAN node:
 * the UE CONTEXT MODIFICATION REQUEST updates it with the authorization indication as not authorized, and gmm_mbsr_deregister()
 * sends the DEREGISTRATION REQUEST \p reason and \p cause give when the NG-RAN node asks for the release of the UE context or
 * the time amf.mbsr.deregistration_delay is over. False for any other UE: its deregistration is not held back.
 */
bool gmm_mbsr_hold_back_deregistration(
        amf_ue_t *amf_ue, OpenAPI_deregistration_reason_e reason, ogs_nas_5gmm_cause_t cause);

#ifdef __cplusplus
}
#endif

#endif /* GMM_HANDLER_H */
