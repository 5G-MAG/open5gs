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

#ifndef UPF_PFCP_PATH_H
#define UPF_PFCP_PATH_H

#include "ogs-gtp.h"

#ifdef __cplusplus
extern "C" {
#endif

int upf_pfcp_open(void);
void upf_pfcp_close(void);

/*
 * The PFCP entity of the SMF at \p addr in the SMF set of the association \p parent (the SSET feature, TS 29.244 clause 5.22.2): the node that
 * the requests of that SMF come through and the answers and the reports to it go to. Created when there is none, and associated.
 */
ogs_pfcp_node_t *upf_pfcp_sset_entity(ogs_pfcp_node_t *parent, const ogs_sockaddr_t *addr);
/* The association \p parent is released by an SMF of the set: it is no longer associated */
void upf_pfcp_sset_disassociate(ogs_pfcp_node_t *parent);

int upf_pfcp_send_session_establishment_response(
        ogs_pfcp_xact_t *xact, upf_sess_t *sess,
        ogs_pfcp_pdr_t *created_pdr[], int num_of_created_pdr);
int upf_pfcp_send_session_modification_response(
        ogs_pfcp_xact_t *xact, upf_sess_t *sess,
        ogs_pfcp_pdr_t *created_pdr[], int num_of_created_pdr,
        ogs_pfcp_user_plane_report_t *report);
int upf_pfcp_send_session_deletion_response(ogs_pfcp_xact_t *xact,
        upf_sess_t *sess);

int upf_pfcp_send_session_report_request(
        upf_sess_t *sess, ogs_pfcp_user_plane_report_t *report);

int upf_pfcp_n4mb_send_session_establishment_response(
        ogs_pfcp_xact_t *xact, upf_mbs_sess_t *mbs_sess,
        ogs_pfcp_pdr_t *created_pdr[], int num_of_created_pdr);

int upf_pfcp_n4mb_send_session_report_request(
        upf_mbs_sess_t *mbs_sess, ogs_pfcp_user_plane_report_t *report);
int upf_pfcp_n4mb_send_session_deletion_response(
        ogs_pfcp_xact_t *xact, upf_mbs_sess_t *mbs_sess);
int upf_pfcp_n4mb_send_session_modification_response_report(
        ogs_pfcp_xact_t *xact, upf_mbs_sess_t *mbs_sess, const ogs_pfcp_user_plane_report_t *report,
        const void *query_urr_reference, uint32_t query_urr_reference_len);
int upf_pfcp_n4mb_send_session_modification_response(
        ogs_pfcp_xact_t *xact, upf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* UPF_PFCP_PATH_H */
