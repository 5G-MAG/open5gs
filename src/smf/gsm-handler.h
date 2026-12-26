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

#ifndef GSM_HANDLER_H
#define GSM_HANDLER_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

int gsm_handle_pdu_session_establishment_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        ogs_nas_5gs_pdu_session_establishment_request_t *
            pdu_session_establishment_request);

/* Sends the PDU SESSION ESTABLISHMENT ACCEPT and the set up of the PDU session in the NG-RAN, with the answer to the Requested MBS
 * container of the request, or leaves it for gsm_mbs_subscription_data_settled(). Returns false when it cannot be made. */
bool gsm_send_pdu_session_establishment_accept(smf_sess_t *sess);
/* The fetch of the MBS subscription data at the establishment of the PDU session was answered, or nothing answered it */
void gsm_mbs_subscription_data_settled(smf_sess_t *sess);

int gsm_handle_pdu_session_modification_qos_rules(
        smf_sess_t *sess,
        ogs_nas_qos_rules_t *requested_qos_rules,
        uint64_t *pfcp_flags);
int gsm_check_requested_qos_flow_descriptions(
        smf_sess_t *sess,
        ogs_nas_qos_flow_descriptions_t *requested_qos_flow_descriptions,
        uint8_t *gsm_cause);
int gsm_handle_pdu_session_modification_qos_flow_descriptions(
        smf_sess_t *sess,
        ogs_nas_qos_flow_descriptions_t *requested_qos_flow_descriptions,
        uint64_t *pfcp_flags);

int gsm_handle_pdu_session_modification_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        ogs_nas_5gs_pdu_session_modification_request_t *
            pdu_session_modification_request);
/* The joins and the leaves of a request that waited for the UPF, before they are answered */
void gsm_mbs_joins_and_leaves_refresh(ogs_list_t *mbs_list);
/* The joins and the leaves that the SMF accepted in a Requested MBS container
 * (mbs-nas.h), or only the leaves (joins false); the container is freed */
void gsm_mbs_joins_and_leaves_apply(
        smf_sess_t *sess, ogs_list_t *mbs_list, bool joins);
/* Answers a PDU SESSION MODIFICATION REQUEST with the PDU SESSION MODIFICATION COMMAND \p n1smbuf and the PDU Session Resource
 * Modify Request Transfer \p n2smbuf (NULL: none), and applies the joins and the leaves of \p mbs_list, which is freed */
void gsm_send_pdu_session_modification_command(smf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_pkbuf_t *n1smbuf,
        ogs_pkbuf_t *n2smbuf, ogs_list_t *mbs_list);

#ifdef __cplusplus
}
#endif

#endif /* GSM_HANDLER_H */
