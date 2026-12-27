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

#ifndef OGS_PFCP_BUILD_H
#define OGS_PFCP_BUILD_H

#ifdef __cplusplus
extern "C" {
#endif

ogs_pkbuf_t *ogs_pfcp_build_heartbeat_request(uint8_t type);
ogs_pkbuf_t *ogs_pfcp_build_heartbeat_response(uint8_t type);

ogs_pkbuf_t *ogs_pfcp_cp_build_association_setup_request(uint8_t type);
ogs_pkbuf_t *ogs_pfcp_cp_build_association_setup_response(uint8_t type,
        uint8_t cause);

ogs_pkbuf_t *ogs_pfcp_up_build_association_setup_request(uint8_t type);
ogs_pkbuf_t *ogs_pfcp_up_build_association_setup_response(uint8_t type,
        uint8_t cause);
ogs_pkbuf_t *ogs_pfcp_up_build_association_update_response(uint8_t type,
        uint8_t cause);
ogs_pkbuf_t *ogs_pfcp_up_build_association_release_response(uint8_t type,
        uint8_t cause);

/*
 * The Session Report Request that moves a PFCP session to another (MB-)SMF of the SMF set: the Report Type UISR, the CP F-SEID that the
 * previous SMF assigned, and the SMF Change Reason (0: none; the bits MPSNR 1, MPSSF 2, MPSAI 4 of the IE).
 */
ogs_pkbuf_t *ogs_pfcp_up_build_session_report_request_move(uint8_t type,
        const ogs_pfcp_f_seid_t *old_cp_f_seid, uint8_t smf_change_reason);

void ogs_pfcp_pdrbuf_init(void);
void ogs_pfcp_pdrbuf_clear(void);

void ogs_pfcp_build_create_pdr(
    ogs_pfcp_tlv_create_pdr_t *message, int i, ogs_pfcp_pdr_t *pdr);
/* The QER ID IEs of a Create PDR or an Update PDR: one for each QER of the list of the PDR, in the order of the list. Returns the number of
 * the IEs; size is the number of the QER ID IEs that the message holds. */
int ogs_pfcp_build_pdr_qer_ids(
    ogs_pfcp_tlv_qer_id_t *ids, size_t size, const ogs_pfcp_pdr_t *pdr);
bool ogs_pfcp_build_created_pdr(
    ogs_pfcp_tlv_created_pdr_t *message, int i, ogs_pfcp_pdr_t *pdr);
void ogs_pfcp_build_update_pdr(
    ogs_pfcp_tlv_update_pdr_t *message, int i,
    ogs_pfcp_pdr_t *pdr, uint64_t modify_flags);

void ogs_pfcp_build_create_far(
    ogs_pfcp_tlv_create_far_t *message, int i, ogs_pfcp_far_t *far);
void ogs_pfcp_build_update_far_deactivate(
    ogs_pfcp_tlv_update_far_t *message, int i, ogs_pfcp_far_t *far);
void ogs_pfcp_build_update_far_activate(
    ogs_pfcp_tlv_update_far_t *message, int i, ogs_pfcp_far_t *far);

void ogs_pfcp_build_create_qer(
    ogs_pfcp_tlv_create_qer_t *message, int i, ogs_pfcp_qer_t *qer);
void ogs_pfcp_build_update_qer(
    ogs_pfcp_tlv_update_qer_t *message, int i,
    ogs_pfcp_qer_t *qer, uint64_t modify_flags);

void ogs_pfcp_build_create_srr(
        ogs_pfcp_tlv_create_srr_t *message, ogs_pfcp_srr_t *srr, void *buf, int buf_len);
void ogs_pfcp_build_update_srr(
        ogs_pfcp_tlv_update_srr_t *message, ogs_pfcp_srr_t *srr, void *buf, int buf_len);
void ogs_pfcp_build_remove_srr(ogs_pfcp_tlv_remove_srr_t *message, ogs_pfcp_srr_t *srr);
void ogs_pfcp_build_create_urr(
    ogs_pfcp_tlv_create_urr_t *message, int i, ogs_pfcp_urr_t *urr);
void ogs_pfcp_build_update_urr(
    ogs_pfcp_tlv_update_urr_t *message, int i,
    ogs_pfcp_urr_t *urr, uint64_t modify_flags);

void ogs_pfcp_build_create_bar(
    ogs_pfcp_tlv_create_bar_t *message, ogs_pfcp_bar_t *bar);

ogs_pkbuf_t *ogs_pfcp_build_session_report_request(
        uint8_t type, ogs_pfcp_user_plane_report_t *report);
ogs_pkbuf_t *ogs_pfcp_build_session_report_response(
        uint8_t type, uint8_t cause);

/* The response of the (MB-)SMF that has taken over the PFCP session: the CP F-SEID it assigned, with its own address and
 * the SEID \p cp_seid, and its Node ID */
ogs_pkbuf_t *ogs_pfcp_build_session_report_response_takeover(
        uint8_t type, uint8_t cause, uint64_t cp_seid);

void ogs_pfcp_build_usage_report_modification_response(
        ogs_pfcp_session_modification_response_t *rsp,
        ogs_pfcp_user_plane_report_t *report);

ogs_pkbuf_t *ogs_pfcp_build_session_deletion_response( uint8_t type, uint8_t cause,
        ogs_pfcp_user_plane_report_t *report);
/* The same with the MBS Session N4 Information IEs of a PFCP session that is associated with MBS sessions */
ogs_pkbuf_t *ogs_pfcp_build_session_deletion_response_n4(uint8_t type, uint8_t cause,
        ogs_pfcp_user_plane_report_t *report,
        ogs_pfcp_mbs_session_n4_info_t *n4_info, int num_of_n4_info);
/* Fills the IE from the information, which has to stay until the message is built */
void ogs_pfcp_build_mbs_session_n4_information(
        ogs_pfcp_tlv_mbs_session_n4_information_t *message, ogs_pfcp_mbs_session_n4_info_t *info);
/* Reads the IE into the information; -1 if one of its fields is not as long as it has to be */
int ogs_pfcp_parse_mbs_session_n4_information(
        ogs_pfcp_mbs_session_n4_info_t *info, ogs_pfcp_tlv_mbs_session_n4_information_t *message);
/* Fills the IE of a Session Establishment or Modification Request, which has to stay until the message is built */
void ogs_pfcp_build_mbs_session_n4_control_information(
        ogs_pfcp_tlv_mbs_session_n4_control_information_t *message, ogs_pfcp_mbs_session_n4_ctrl_t *ctrl);


#ifdef __cplusplus
}
#endif

#endif /* OGS_PFCP_BUILD_H */
