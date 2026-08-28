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

#include "mbs-join.h"

static smf_mbs_join_t *smf_mbs_join_find(
        smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id)
{
    smf_mbs_join_t *join = NULL;

    ogs_list_for_each(&mbs_sess->joined_sess_list, join) {
        if (join->sess_id == sess_id)
            return join;
    }

    return NULL;
}

bool smf_mbs_sess_add_joined_ue(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id)
{
    smf_mbs_join_t *join;

    ogs_assert(mbs_sess);

    /* A UE re-sending the identical join request must not double-count --
     * detected by the same sess_id already present in this MBS session's
     * own joined_sess_list. */
    join = smf_mbs_join_find(mbs_sess, sess_id);
    if (join) {
        ogs_warn("MBS Session[%d]: PDU session[%d] already joined, "
                "ignoring duplicate join", mbs_sess->index, sess_id);
        return true;
    }

    join = ogs_calloc(1, sizeof(*join));
    ogs_assert(join);

    join->sess_id = sess_id;

    ogs_list_add(&mbs_sess->joined_sess_list, &join->lnode);

    return true;
}

bool smf_mbs_sess_remove_joined_ue(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id)
{
    smf_mbs_join_t *join;

    ogs_assert(mbs_sess);

    join = smf_mbs_join_find(mbs_sess, sess_id);
    if (!join) {
        /* TS 23.247 cl.7.2.1.3's own leave procedure does not require a
         * prior join to have been recorded by this SMF (e.g. a leave
         * re-sent after this SMF already removed it, or a leave for a UE
         * this SMF never saw join) -- a real, spec-legal ordering, not a
         * bug. Log and return false; the caller does not treat this as
         * fatal (rule 12: no fabricated state to paper over it). */
        ogs_warn("MBS Session[%d]: PDU session[%d] not recorded as joined, "
                "ignoring leave", mbs_sess->index, sess_id);
        return false;
    }

    ogs_list_remove(&mbs_sess->joined_sess_list, &join->lnode);
    ogs_free(join);

    return true;
}

unsigned int smf_mbs_sess_num_joined_ues(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    return ogs_list_count(&mbs_sess->joined_sess_list);
}
