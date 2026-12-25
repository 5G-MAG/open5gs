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

#ifndef SMF_NGAP_BUILD_H
#define SMF_NGAP_BUILD_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

ogs_pkbuf_t *ngap_build_pdu_session_resource_setup_request_transfer(
        smf_sess_t *sess);

ogs_pkbuf_t *ngap_build_pdu_session_resource_modify_request_transfer(
        smf_sess_t *sess, bool include_gbr,
        ogs_list_t *mbs_nas_session_info_list /* smf_mbs_nas_session_info_t
                                                * list from mbs-nas.h, or NULL
                                                * if this transfer carries no
                                                * MBS join/leave content */);
ogs_pkbuf_t *ngap_build_pdu_session_resource_modify_request_transfer_mbs(
        smf_sess_t *sess, ogs_list_t *mbs_nas_session_info_list);
/* The same transfer with the QoS flows dedicated for multicast of the PDU session to add, modify or release, and none of the QoS flows of the
 * last modification of the PDU session (sess->qos_flow_to_modify_list), which are no part of what the SMF starts for an MBS session */
ogs_pkbuf_t *ngap_build_pdu_session_resource_modify_request_transfer_mbs_qos(
        smf_sess_t *sess, ogs_list_t *mbs_nas_session_info_list);
ogs_pkbuf_t *ngap_build_pdu_session_resource_release_request_transfer(
        smf_sess_t *sess, NGAP_Cause_PR group, long cause,
        ogs_list_t *mbs_nas_session_info_list /* or NULL */);

ogs_pkbuf_t *ngap_build_pdu_session_resource_release_command_transfer(
        smf_sess_t *sess, int state, NGAP_Cause_PR group, long cause);

ogs_pkbuf_t *ngap_build_path_switch_request_ack_transfer(smf_sess_t *sess);

ogs_pkbuf_t *ngap_build_handover_command_transfer(smf_sess_t *sess);

ogs_pkbuf_t *ngap_build_mbs_session_setup_or_modification_request_transfer(
        smf_mbs_sess_t *mbs_sess);

/* The same container of a Broadcast Session Modification, with the MBS NG-U Failure Indication of an N3mb path
 * failure when \p n3mb_path_failure is set. */
ogs_pkbuf_t *ngap_build_mbs_session_modification_request_transfer(smf_mbs_sess_t *mbs_sess, bool n3mb_path_failure);

/* The Broadcast Transport Response Transfer (TS 38.413 clause 9.3.5.16) and Failure Transfer (clause 9.3.5.17) for
 * the MBS session of \p tmgi; the Failure Transfer carries \p cause_value of the Cause group \p cause_group. */
ogs_pkbuf_t *ngap_build_broadcast_transport_response_transfer(const ogs_tmgi_t *tmgi, const char *nid);
ogs_pkbuf_t *ngap_build_broadcast_transport_failure_transfer(const ogs_tmgi_t *tmgi, const char *nid, NGAP_Cause_PR cause_group,
        long cause_value);
/* The MBS Distribution Setup Response Transfer of a multicast MBS session; with \p unicast_tunnel (the NG-RAN node gave its own
 * Shared NG-U Unicast TNL Information) it has no Shared NG-U Multicast TNL Information. */
ogs_pkbuf_t *ngap_build_distribution_setup_response_transfer(smf_mbs_sess_t *mbs_sess, bool unicast_tunnel);
/* The same for an NG-RAN node that gave the TAI MBS Support List of \p num tracking areas: of a location dependent session it is given
 * the areas that concern it, not all of them. With \p num 0 the node gave no list and every area is given. */
ogs_pkbuf_t *ngap_build_distribution_setup_response_transfer_for_tais(
        smf_mbs_sess_t *mbs_sess, bool unicast_tunnel, const ogs_5gs_tai_t *tais, int num);

/* Multicast Session Activation Request Transfer and Multicast Session Deactivation Request Transfer, TS 38.413 V19.4.0
 * clauses 9.3.5.11 and 9.3.5.12: "MBS Session ID | M" and nothing else */
ogs_pkbuf_t *ngap_build_multicast_session_activation_request_transfer(const ogs_tmgi_t *tmgi, const char *nid);
ogs_pkbuf_t *ngap_build_multicast_session_deactivation_request_transfer(const ogs_tmgi_t *tmgi, const char *nid);

/* Multicast Session Update Request Transfer (TS 38.413 clause 9.3.5.13): the MBS service area of \p mbs_sess when
 * \p area, and the MBS QoS flows that \p flows (NULL for none) adds, modifies and releases */
ogs_pkbuf_t *ngap_build_multicast_session_update_request_transfer(
        smf_mbs_sess_t *mbs_sess, bool area, const smf_mbs_flow_change_t *flows);

#ifdef __cplusplus
}
#endif

#endif /* SMF_NGAP_BUILD_H */
