/*
 * 5G-MAG Reference Tools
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

#ifndef OGS_PFCP_MBS_H
#define OGS_PFCP_MBS_H

#ifdef __cplusplus
extern "C" {
#endif

/* The MBS sessions that may be named in one N4 message (the instances that message.h holds of each IE) */
#define OGS_PFCP_MAX_MBS_SESSION_N4 8

/* The MBS session, or the part of a location dependent one, that the PDI of a PDR or the MBS Session N4 information names:
 * the MBS Session Identifier as it is encoded and the Area Session ID */
typedef struct ogs_pfcp_mbs_ref_s {
    bool        presence;
    uint8_t     id_len;
    uint8_t     id[sizeof(ogs_pfcp_mbs_session_identifier_t)];
    bool        has_area_session_id;
    uint8_t     area_session_id[2];
} ogs_pfcp_mbs_ref_t;

/* MBS Session N4 Control Information (TS 29.244 V19.6.0 table 7.5.2.1-5) */
typedef struct ogs_pfcp_mbs_n4_control_information_s {
    ogs_pfcp_mbs_ref_t ref;
    bool        has_multicast_transport;
    ogs_pfcp_multicast_transport_information_t multicast_transport;
    uint8_t     multicast_transport_buf[sizeof(ogs_pfcp_multicast_transport_information_t)];
} ogs_pfcp_mbs_n4_control_information_t;

/* MBS Session N4 Information (table 7.5.3.1-5); the TEID of the N19mb DL tunnel is in host byte order */
typedef struct ogs_pfcp_mbs_n4_information_s {
    ogs_pfcp_mbs_ref_t ref;
    int         n19mb_dl_tunnel_len;    /* 0: no N19mb DL Tunnel ID */
    ogs_pfcp_f_teid_t n19mb_dl_tunnel;
    ogs_pfcp_f_teid_t n19mb_dl_tunnel_buf;
    ogs_pfcp_mbsn4resp_flags_t flags;
} ogs_pfcp_mbs_n4_information_t;

void ogs_pfcp_mbs_ref_set(ogs_pfcp_mbs_ref_t *ref,
        ogs_pfcp_mbs_session_identifier_t *id, bool has_area_session_id, uint16_t area_session_id);
bool ogs_pfcp_mbs_ref_equal(const ogs_pfcp_mbs_ref_t *a, const ogs_pfcp_mbs_ref_t *b);
void ogs_pfcp_build_mbs_ref(ogs_pfcp_tlv_mbs_session_identifier_t *id,
        ogs_pfcp_tlv_area_session_id_t *area_session_id, ogs_pfcp_mbs_ref_t *ref);
/* Returns false for an IE that is not valid; without a MBS Session Identifier, ref->presence is false */
bool ogs_pfcp_parse_mbs_ref(ogs_pfcp_mbs_ref_t *ref,
        ogs_pfcp_tlv_mbs_session_identifier_t *id, ogs_pfcp_tlv_area_session_id_t *area_session_id);

/* The octets of the IEs are those of \p info, which has to outlive the encoding of the message */
void ogs_pfcp_build_mbs_n4_control_information(
        ogs_pfcp_tlv_mbs_session_n4_control_information_t *message, ogs_pfcp_mbs_n4_control_information_t *info);
void ogs_pfcp_build_mbs_n4_information(
        ogs_pfcp_tlv_mbs_session_n4_information_t *message, ogs_pfcp_mbs_n4_information_t *info);

/* They return the cause, OGS_PFCP_CAUSE_REQUEST_ACCEPTED for a valid IE, and with another one the offending IE */
uint8_t ogs_pfcp_parse_mbs_n4_control_information(ogs_pfcp_mbs_n4_control_information_t *info,
        ogs_pfcp_tlv_mbs_session_n4_control_information_t *message, uint16_t *offending_ie_value);
uint8_t ogs_pfcp_parse_mbs_n4_information(ogs_pfcp_mbs_n4_information_t *info,
        ogs_pfcp_tlv_mbs_session_n4_information_t *message, uint16_t *offending_ie_value);

#ifdef __cplusplus
}
#endif

#endif /* OGS_PFCP_MBS_H */
