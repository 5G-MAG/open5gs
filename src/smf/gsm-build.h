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

#ifndef GSM_BUILD_H
#define GSM_BUILD_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* With the answer to the entries of the Requested MBS container of the request, \p mbs_nas_session_info_list (NULL: none) */
ogs_pkbuf_t *gsm_build_pdu_session_establishment_accept(smf_sess_t *sess, ogs_list_t *mbs_nas_session_info_list);
ogs_pkbuf_t *gsm_build_pdu_session_establishment_reject(
        smf_sess_t *sess, ogs_nas_5gsm_cause_t gsm_cause);

ogs_pkbuf_t *gsm_build_pdu_session_modification_command(
        smf_sess_t *sess,
        uint8_t qos_rule_code, uint8_t qos_flow_description_code);
/* The same, with the Received MBS container that answers the Requested MBS
 * container `mbs_nas_session_info_list` (mbs-nas.h) of the request */
ogs_pkbuf_t *gsm_build_pdu_session_modification_command_with_mbs(
        smf_sess_t *sess,
        uint8_t qos_rule_code, uint8_t qos_flow_description_code,
        ogs_list_t *mbs_nas_session_info_list);

/* A PDU SESSION MODIFICATION COMMAND, the answer to a Requested MBS container
 * that was parsed into `mbs_nas_session_info_list` (mbs-nas.h): it carries the
 * Received MBS container and the descriptions of the QoS flows dedicated for
 * multicast (TS 24.501 V19.8.0 clause 6.3.2.2). */
ogs_pkbuf_t *gsm_build_pdu_session_modification_command_mbs(
        smf_sess_t *sess, ogs_list_t *mbs_nas_session_info_list);
/* A network-requested PDU SESSION MODIFICATION COMMAND that removes the UE from
 * the multicast MBS sessions of `mbs_removal_list` (mbs-nas.h) */
ogs_pkbuf_t *gsm_build_pdu_session_modification_command_mbs_removal(
        smf_sess_t *sess, ogs_list_t *mbs_removal_list);
/* A network-requested PDU SESSION MODIFICATION COMMAND with the changes of the
 * QoS flows dedicated for multicast of the MBS sessions of the list */
ogs_pkbuf_t *gsm_build_pdu_session_modification_command_mbs_flows(
        smf_sess_t *sess, ogs_list_t *mbs_nas_session_info_list);
/* A network-requested PDU SESSION MODIFICATION COMMAND that gives the UE the
 * updated MBS service area of the multicast MBS session of `tmgi`; NULL when
 * the area cannot be given. */
ogs_pkbuf_t *gsm_build_pdu_session_modification_command_mbs_area_update(
        smf_sess_t *sess, const ogs_tmgi_t *tmgi,
        const ogs_mbs_service_area_t *area);
/* The same with the multicast session security context of the MBS session (the MBS security information update of TS 24.501
 * V19.8.0 clause 6.3.2.2); NULL when \p context has no MSK */
ogs_pkbuf_t *gsm_build_pdu_session_modification_command_mbs_security_update(
        smf_sess_t *sess, const ogs_tmgi_t *tmgi, const OpenAPI_mbs_security_context_t *context);
ogs_pkbuf_t *gsm_build_pdu_session_modification_reject(
        smf_sess_t *sess, ogs_nas_5gsm_cause_t gsm_cause);

ogs_pkbuf_t *gsm_build_pdu_session_release_command(
        smf_sess_t *sess, ogs_nas_5gsm_cause_t gsm_cause);
ogs_pkbuf_t *gsm_build_pdu_session_release_reject(
        smf_sess_t *sess, ogs_nas_5gsm_cause_t gsm_cause);

ogs_pkbuf_t *gsm_build_status(smf_sess_t *sess, ogs_nas_5gsm_cause_t cause);

void gsm_encode_default_qos_rule(
        ogs_nas_qos_rule_t *qos_rule, smf_bearer_t *qos_flow);
void gsm_encode_default_qos_flow_description(
        ogs_nas_qos_flow_description_t *qos_flow_description,
        smf_bearer_t *qos_flow);
void gsm_encode_qos_rule_packet_filter(
        ogs_nas_qos_rule_t *qos_rule, smf_bearer_t *qos_flow);

void gsm_encode_qos_rule(
        ogs_nas_qos_rule_t *qos_rule, smf_bearer_t *qos_flow,
        uint8_t qos_rule_code);
void gsm_encode_qos_flow_description(
        ogs_nas_qos_flow_description_t *qos_flow_description,
        smf_bearer_t *qos_flow, uint8_t qos_flow_description_code);

#ifdef __cplusplus
}
#endif

#endif /* GSM_BUILD_H */
