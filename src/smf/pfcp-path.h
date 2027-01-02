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

#ifndef SMF_PFCP_PATH_H
#define SMF_PFCP_PATH_H

#include "n4-build.h"
#include "n4mb-build.h"

#ifdef __cplusplus
extern "C" {
#endif

int smf_pfcp_open(void);
void smf_pfcp_close(void);
void smf_pfcp_peer_start(ogs_pfcp_node_t *node);

int smf_pfcp_send_modify_list(
        smf_sess_t *sess,
        ogs_pkbuf_t *(*modify_list)(
            uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact),
        ogs_pfcp_xact_t *xact, ogs_time_t duration);

int smf_5gc_pfcp_send_session_establishment_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, uint64_t flags);
int smf_5gc_pfcp_send_all_pdr_modification_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        uint64_t flags, int trigger, ogs_time_t duration);
int smf_5gc_pfcp_send_qos_flow_list_modification_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        uint64_t flags, ogs_time_t duration);
int smf_5gc_pfcp_send_usage_monitoring_request(smf_sess_t *sess);

/*
 * The S-NSSAI of the session changed: a Session Modification Request of its own carries it to the UP function. The flag is the
 * SMF's own (xact->modify_flags, bit 62), it is not a PFCP library flag.
 */
#define SMF_PFCP_MODIFY_S_NSSAI ((uint64_t)1<<62)
int smf_5gc_pfcp_send_s_nssai_update_request(smf_sess_t *sess);

/* The pause of the charging of the PDU session starts or stops: the Session Modification Request has the SUMPC or the RUMUC flag */
#define SMF_PFCP_MODIFY_CHARGING_PAUSE ((uint64_t)1<<61)
int smf_5gc_pfcp_send_charging_pause_request(smf_sess_t *sess);

/* The TL-Container of the SMF/CUC for the CN-TL goes in a Session Modification Request of its own (sess->tsn.request) */
#define SMF_PFCP_MODIFY_TL_CONTAINER ((uint64_t)1<<60)
int smf_5gc_pfcp_send_tl_container_request(smf_sess_t *sess);
/* The UMIC of the PCF (sess->umic) goes to the UPF in the TSC Management Information IE of a PFCP Session Modification Request of its own */
#define SMF_PFCP_MODIFY_UMIC ((uint64_t)1<<59)
int smf_5gc_pfcp_send_umic_request(smf_sess_t *sess);
int smf_5gc_pfcp_send_qos_monitoring_request(smf_sess_t *sess, smf_bearer_t *qos_flow);
int smf_5gc_pfcp_send_l4s_request(smf_sess_t *sess, smf_bearer_t *qos_flow);
/* Associates the PDU session with the multicast MBS session (DL PDRs for its data and the MBS Session N4 Control Information), or
 * dissociates it (the PDRs are removed): 5GC Individual MBS traffic delivery. */
int smf_5gc_pfcp_send_mbs_association_request(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, bool associate);
/* The DL PDRs of the MBS session's data are kept in the PFCP session with a FAR that drops (the session is inactive, and the UPF goes on
 * receiving its data over N19mb), or, with resume, given the FAR of the N3 tunnel of the PDU session again. */
int smf_5gc_pfcp_send_mbs_suspension_request(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, bool resume);
/* The new Multicast Transport Information of the MBS session to the UPF of the PDU session that is associated with it */
int smf_5gc_pfcp_send_mbs_transport_request(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);
int smf_5gc_pfcp_send_iptv_request(smf_sess_t *sess);
int smf_5gc_pfcp_send_one_qos_flow_modification_request(
        smf_bearer_t *qos_flow, ogs_sbi_stream_t *stream,
        uint64_t flags, ogs_time_t duration);
int smf_5gc_pfcp_send_session_deletion_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, int trigger);

int smf_epc_pfcp_send_session_establishment_request(
        smf_sess_t *sess, ogs_pool_id_t gtp_xact_id, uint64_t flags);
int smf_epc_pfcp_send_all_pdr_modification_request(
        smf_sess_t *sess, ogs_pool_id_t gtp_xact_id, ogs_pkbuf_t *gtpbuf,
        uint64_t flags, uint8_t gtp_pti, uint8_t gtp_cause);
int smf_epc_pfcp_send_one_bearer_modification_request(
        smf_bearer_t *bearer, ogs_pool_id_t gtp_xact_id,
        uint64_t flags, uint8_t gtp_pti, uint8_t gtp_cause);
int smf_epc_pfcp_send_session_deletion_request(
        smf_sess_t *sess, ogs_pool_id_t gtp_xact_id);

int smf_epc_pfcp_send_deactivation(smf_sess_t *sess, uint8_t gtp_cause);

int smf_pfcp_send_session_report_response_takeover(
        ogs_pfcp_xact_t *xact, smf_sess_t *sess, uint8_t cause);
int smf_pfcp_send_session_report_response(
        ogs_pfcp_xact_t *xact, smf_sess_t *sess, uint8_t cause);

uint32_t smf_pfcp_urr_usage_report_trigger2diam_gy_reporting_reason(
            ogs_pfcp_usage_report_trigger_t *rep_trigger);

int smf_5gc_pfcp_n4mb_send_session_establishment_request(
        smf_mbs_sess_t *mbs_sess, uint64_t flags, ogs_sbi_stream_t *stream);

int smf_5gc_pfcp_n4mb_send_session_deletion_request(smf_mbs_sess_t *mbs_sess);
/* The N4mb session of one MB-UPF of the session (a leg, mbs-legs.h) alone: the establishment of a leg that an Update added, with no consumer to
 * answer, and the deletion of a leg whose MB-UPF serves nothing of the MBS service area any more. With no leg in hand. */
/* The N4mb Session Deletion Request of the MB-UPF that is in hand (the leg swapped in, or the session's own), with the UP F-SEID it has given;
 * OGS_ERROR when it has given none */
int smf_5gc_pfcp_n4mb_send_session_deletion_request_in_hand(smf_mbs_sess_t *mbs_sess);
int smf_5gc_pfcp_n4mb_send_leg_establishment_request(smf_mbs_sess_t *mbs_sess, smf_mbs_leg_t *leg);
int smf_5gc_pfcp_n4mb_send_leg_deletion_request(smf_mbs_sess_t *mbs_sess, smf_mbs_leg_t *leg);
int smf_5gc_pfcp_n4mb_send_session_modification_request(
        smf_mbs_sess_t *mbs_sess, const smf_n4mb_modification_t *mod);

#ifdef __cplusplus
}
#endif

#endif /* SMF_PFCP_PATH_H */
