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
 * KNOWN LIMITATION (S12): nothing today removes this node when the UE's own
 * PDU session (smf_sess_t) is released by a path other than an explicit
 * TS 23.247 cl.7.2.2 leave (e.g. the PDU session is torn down directly) --
 * the node is inert (its sess_id resolves to NULL) but stays in
 * joined_sess_list, so smf_mbs_sess_num_joined_ues() can overcount against
 * still-active PDU sessions until the leave procedure (a separate, later
 * item per the plan document's non-goals) exists to reap it. */
typedef struct smf_mbs_join_s {
    ogs_lnode_t lnode;
    ogs_pool_id_t sess_id;
} smf_mbs_join_t;

bool smf_mbs_sess_add_joined_ue(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id);
bool smf_mbs_sess_remove_joined_ue(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id);
unsigned int smf_mbs_sess_num_joined_ues(smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_JOIN_H */
