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

#ifndef SMF_GTP_PATH_H
#define SMF_GTP_PATH_H

#include "ogs-gtp.h"

#ifdef __cplusplus
extern "C" {
#endif

int smf_gtp_open(void);
void smf_gtp_close(void);

/* An IPv6 packet that the UPF sent to the SMF for the session (a UE-to-CP flow): a Router Solicitation gets a Router Advertisement, an
 * INFORMATION-REQUEST of DHCPv6 goes to the DHCPv6 relay agent. */
void smf_gtp_handle_up2cp_packet(smf_sess_t *sess, ogs_pkbuf_t *pkbuf);

/* The Router Advertisement for the Router Solicitation of a UE (source address ip6_dst), through the UPF of the session. */
void smf_gtp_send_router_advertisement(smf_sess_t *sess, uint8_t *ip6_dst);

/* An IPv6 packet of len bytes from the SMF to the UE of the session, through the UPF of the session (the CP-to-UP PDR). */
int smf_gtp_send_ip6_packet_to_ue(smf_sess_t *sess, const uint8_t *ip6, size_t len);

int smf_gtp1_send_create_pdp_context_response(
        smf_sess_t *sess, ogs_gtp_xact_t *xact);
int smf_gtp1_send_delete_pdp_context_response(
        smf_sess_t *sess, ogs_gtp_xact_t *xact);
int smf_gtp1_send_update_pdp_context_request(
        smf_bearer_t *bearer, uint8_t pti, uint8_t cause_value);
int smf_gtp1_send_update_pdp_context_response(
        smf_bearer_t *bearer, ogs_gtp_xact_t *xact);

int smf_gtp2_send_create_session_response(
        smf_sess_t *sess, ogs_gtp_xact_t *xact);
int smf_gtp2_send_modify_bearer_response(
        smf_sess_t *sess, ogs_gtp_xact_t *xact,
        ogs_gtp2_modify_bearer_request_t *req, bool sgw_relocation);
int smf_gtp2_send_delete_session_response(
        smf_sess_t *sess, ogs_gtp_xact_t *xact);
int smf_gtp2_send_delete_bearer_request(
        smf_bearer_t *bearer, uint8_t pti, uint8_t cause_value);

#ifdef __cplusplus
}
#endif

#endif /* SMF_GTP_PATH_H */
