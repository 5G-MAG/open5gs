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

/* One UE PDU session recorded as joined to an smf_mbs_sess_t (TS 23.247 cl.7.2.1.3).
 *
 * Identifies the UE PDU session by smf_sess_t's own stable pool id (sess->id,
 * looked up again via smf_sess_find_by_id()), not by a raw smf_sess_t*. A
 * joined UE's PDU session (smf_sess_t) and the MBS Session it joined
 * (smf_mbs_sess_t) live in two independent pools with independent lifetimes --
 * nothing removes a UE's join-list entry when that UE's own PDU session is
 * released elsewhere, so a raw pointer here could dangle. ogs_pool_id_free()
 * (lib/core/ogs-pool.h) clears the owning pool's id_hash entry to NULL on
 * free, so a stale id here safely resolves to NULL via smf_sess_find_by_id()
 * rather than dereferencing freed memory -- the same pattern already used by
 * smf_bearer_t.sess_id (src/smf/context.h) to reference its own smf_sess_t.
 *
 * The release of a PDU session without a leave does not take its node out:
 * it stays in joined_sess_list, with a sess_id that resolves to NULL, until
 * the MBS session ends, and smf_mbs_sess_num_joined_ues() counts it. */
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
/* The number of MBS sessions that the PDU session sess_id has joined */
unsigned int smf_mbs_num_sessions_joined_by(ogs_pool_id_t sess_id);

/* TS 23.247 V18.8.0 clause 7.2.1.3 step 4: "The SMF ... considers the UE as authorized to the Multicast MBS session if
 * the UE is authorized to use multicast MBS services, and if the MBS Session ID(s) in the PDU Session Modification
 * Request is included in the MBS subscription data or Any UE indication is received." The subscription data is what
 * the UDM gave at the establishment of the PDU session (smf_ue->mbs_subscription_data); the MBS session is named by \p
 * tmgi and, when it has one, \p ssm (NULL otherwise); \p any_ue_ind is the anyUeInd of the MBS session (TS 29.532
 * ExtMbsSession).
 *
 * [Not implemented] Jaime (UPV): the fetch of the subscription data at the join, which clause 6.4.2 also allows: the
 * join would have to wait for the UDM. A UE without subscription data by then is not authorized. */
bool smf_ue_mbs_join_authorized(
        smf_ue_t *smf_ue, ogs_tmgi_t *tmgi, const ogs_ssm_t *ssm,
        bool any_ue_ind);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_JOIN_H */
