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

/*
 * The decision of the SMF on every multicast MBS session that the UE asked to join in the Requested MBS container of its PDU
 * SESSION ESTABLISHMENT REQUEST (the second case of step 1 of clause 7.2.1.3 of TS 23.247): the UE is joined to the MBS sessions
 * it may join, and the Received MBS container of the PDU SESSION ESTABLISHMENT ACCEPT (gsm_build_pdu_session_establishment_
 * accept()) says which, and why not for the others. It takes the decision once for the request, so it is called before the
 * ACCEPT and its N2 SM information are built.
 */
void gsm_decide_pdu_session_establishment_mbs_joins(smf_sess_t *sess);

/* Keep the multicast MBS session information entries of the Requested MBS container of a PDU SESSION ESTABLISHMENT REQUEST (none
 * when the IE is absent) for gsm_decide_pdu_session_establishment_mbs_joins(); the request handler calls it. */
void gsm_take_pdu_session_establishment_mbs_container(
        smf_sess_t *sess,
        ogs_nas_5gs_pdu_session_establishment_request_t *
            pdu_session_establishment_request);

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
/* The QoS flows dedicated for multicast of the joins and the leaves that the SMF accepted in a Requested MBS container that came
 * with QoS operations: made when the UPF has taken the QoS operations, before the answer is built (the list stays) */
void gsm_mbs_assoc_flows_apply(smf_sess_t *sess, ogs_list_t *mbs_list);
/* Answers a PDU SESSION MODIFICATION REQUEST with the PDU SESSION MODIFICATION COMMAND \p n1smbuf and the PDU Session Resource
 * Modify Request Transfer \p n2smbuf (NULL: none), and applies the joins and the leaves of \p mbs_list, which is freed */
void gsm_send_pdu_session_modification_command(smf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_pkbuf_t *n1smbuf,
        ogs_pkbuf_t *n2smbuf, ogs_list_t *mbs_list);

#ifdef __cplusplus
}
#endif

#endif /* GSM_HANDLER_H */
