/*
 * Copyright (C) 2019-2023 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef SMF_MBS_JOIN_H
#define SMF_MBS_JOIN_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A PDU session that joined an MBS session (TS 23.247 clause 7.2.1.3), by the id of its smf_sess_t. It leaves the
 * joined_sess_list with its leave, with the release of either session, or when the SMF removes the UE. */
typedef struct smf_mbs_join_s {
    ogs_lnode_t lnode;
    ogs_pool_id_t sess_id;
    /* The NG-RAN has not answered the N2 SM information that goes with the acceptance of the join */
    bool awaits_ran;
} smf_mbs_join_t;

bool smf_mbs_sess_add_joined_ue(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id);
bool smf_mbs_sess_remove_joined_ue(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id);
unsigned int smf_mbs_sess_num_joined_ues(smf_mbs_sess_t *mbs_sess);
bool smf_mbs_sess_has_joined_ue(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id);
/* The join of the PDU session sess_id waits for the answer of the NG-RAN */
void smf_mbs_sess_join_awaits_ran(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id);
/* The NG-RAN answered: the joins of the PDU session sess_id that waited for it stay when \p taken, and are undone if not */
void smf_mbs_joins_answered_by_ran(ogs_pool_id_t sess_id, bool taken);
/* The PDU session sess_id is released: it leaves its MBS sessions */
void smf_mbs_leave_all(ogs_pool_id_t sess_id);
/* The number of MBS sessions that the PDU session sess_id has joined */
unsigned int smf_mbs_num_sessions_joined_by(ogs_pool_id_t sess_id);

/* The start time of an MBS session that has not started, 0 for one that has, or that has none */
ogs_time_t smf_mbs_join_start_time(const smf_mbs_sess_t *mbs_sess);
/* The seconds that a UE is to wait before it joins the MBS session, 0 when it can join now (smf.yaml `mbsJoinAhead`) */
uint32_t smf_mbs_join_back_off(const smf_mbs_sess_t *mbs_sess);

/* TS 23.247 V19.3.0 clause 7.2.1.3: “The SMF considers the UE as authorized to the Multicast MBS session if
 * the UE is authorized to use multicast MBS services, and if the MBS Session ID(s) in the PDU Session Modification
 * Request is included in the MBS subscription data or Any UE indication is received.” The subscription data is what
 * the UDM gave at the establishment of the PDU session (smf_ue->mbs_subscription_data); the MBS session is named by \p
 * tmgi and, when it has one, \p ssm (NULL otherwise); \p any_ue_ind is the anyUeInd of the MBS session (TS 29.532
 * ExtMbsSession).
 *
 * [Not implemented] Jaime (UPV): the fetch of the subscription data at the join, which clause 6.4.2 also allows: the
 * join would have to wait for the UDM. A UE without subscription data by then is not authorized.
 *
 * [Not implemented] Jaime (UPV): the removal of the UE when only the 3GPP access of its MA PDU session is released
 * (maReleaseInd of Nsmf_PDUSession; TS 24.501 clause 5.5.1.3.4). There is no MA PDU session: neither the AMF supports
 * ATSSS nor the SMF the feature MAPDU that the attribute belongs to. */
bool smf_ue_mbs_join_authorized(
        smf_ue_t *smf_ue, ogs_tmgi_t *tmgi, const ogs_ssm_t *ssm,
        bool any_ue_ind);
/* The MBS assistance information of the UE has the MBS session: the UE is preferred to be kept in RRC_CONNECTED while it is
 * active (TS 23.247 V19.3.0 clause 6.17) */
bool smf_ue_has_mbs_assistance_info(smf_ue_t *smf_ue, ogs_tmgi_t *tmgi, const ogs_ssm_t *ssm);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_JOIN_H */
