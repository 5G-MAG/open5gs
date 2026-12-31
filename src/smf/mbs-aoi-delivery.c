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

#include "mbs-aoi-delivery.h"
#include "mbs-indiv.h"
#include "mbs-nas.h"
#include "mbs-qosflow.h"
#include "mbs-removal.h"

/* The grace period is over: the UE is told that it is removed from the multicast MBS session, because it is outside of the MBS service
 * area(s), the reason that TS 24.501 has for it. Whether the UE is removed is up to whether the command could be built.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.2.3; 3GPP TS 24.501 V19.9.0, clause 9.11.4.31. */
static bool delivery_remove_ue(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(sess);
    ogs_assert(mbs_sess);

    return smf_mbs_removal_tell_ue_removed(sess, mbs_sess->tmgi, SMF_MBS_NAS_CAUSE_OUTSIDE_LOCAL_AREA);
}

/* The UE left all MBS service areas, or is back in one: the 5GC Individual MBS traffic delivery of its data stops, or is given again, and
 * with a NG-RAN node that does not support MBS the QoS flow dedicated for multicast is deleted, or added again, at the UE, the NG-RAN node
 * and the UPF.
 * Basis: 3GPP TS 23.247 V19.3.0, clauses 6.2.3, 7.2.4.2.5 and 7.2.4.2.6. */
static void delivery_outside_changed(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, bool outside)
{
    ogs_assert(sess);
    ogs_assert(mbs_sess);

    smf_mbs_indiv_sync(sess);

    if (sess->mbs_ngran_support != SMF_MBS_NGRAN_SUPPORT_NO || !mbs_sess->tmgi)
        return;
    if (outside) {
        smf_mbs_assoc_flows_leave(sess, mbs_sess->tmgi);
    } else {
        /* the flows of a session of another MB-SMF are those that its MB-SMF reported (the stand-in session holds none) */
        smf_mbs_ctx_cons_t *cons = smf_mbs_ctx_cons_find_by_tmgi(mbs_sess->tmgi);

        if (cons && smf_mbs_ctx_cons_joined_stand_in(cons, sess->id) == mbs_sess)
            smf_mbs_assoc_flows_join_cons(sess, mbs_sess->tmgi, &cons->flow_list);
        else
            smf_mbs_assoc_flows_join(sess, mbs_sess->tmgi, &mbs_sess->mbs_qos_flow_list);
    }
    smf_mbs_removal_tell_flows_changed(sess);
}

/* The join of the UE has moved to the part of the new area: the DL PDRs of the old part's data go, those of the new part's data are given.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 6.2.3. */
static void delivery_area_changed(smf_sess_t *sess, smf_mbs_sess_t *from, smf_mbs_sess_t *to)
{
    ogs_assert(sess);

    smf_mbs_indiv_sync(sess);
}

static const smf_mbs_aoi_ops_t delivery_ops = {
    .outside_changed = delivery_outside_changed,
    .area_changed = delivery_area_changed,
    .remove_ue = delivery_remove_ue,
};

void smf_mbs_aoi_delivery_init(void)
{
    smf_mbs_aoi_set_ops(&delivery_ops);
}
