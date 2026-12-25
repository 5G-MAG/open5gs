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

    /* 5GC Individual MBS traffic delivery (mbs-indiv.h): the DL PDRs of the MBS session's data are in the PFCP session of the
     * PDU session, and a PFCP request that puts them there or takes them away is on its way */
    bool n4_associated;
    bool n4_pending;
    /* The QoS flows of the MBS session were updated while the DL PDRs are in the UPF: they are taken away and given again as the flows are now */
    bool qos_changed;
    /* The DL PDRs are kept with a FAR that drops (the multicast MBS session is inactive, and the SMF keeps the UPF receiving its data over
     * N19mb): the FAR is drop_far_id in the PFCP session, 0 when there is none. TS 29.244 V19.6.0 clause 5.34.3.2. */
    bool n4_suspended;
    uint32_t drop_far_id;

    /* The delivery method that the SMF last told the observer (smf_mbs_indiv_set_delivery_observer()): shared until it says individual */
    bool delivery_individual;

    /* MBS charging of the individual delivery (mbs-indiv.h): the URR that goes with the DL PDRs in the PFCP session of the PDU session (0 when
     * there is none), and the usage that the UPF reported for it since the join */
    uint32_t urr_id;
    uint32_t usage_reports;
    uint64_t usage_total_volume;
    uint64_t usage_downlink_volume;
    /* The NG-RAN has not answered the N2 SM information that goes with the acceptance of the join */
    bool awaits_ran;
} smf_mbs_join_t;

bool smf_mbs_sess_add_joined_ue(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id);
bool smf_mbs_sess_remove_joined_ue(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id);
bool smf_mbs_sess_has_joined_ue(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id);
/* The record of the join of the PDU session, NULL when it did not join the session */
smf_mbs_join_t *smf_mbs_sess_find_join(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id);

/* The part of the SMF that keeps state per join (mbs-indiv.h) is told of a leave, before the join is removed. It sets this itself,
 * once it holds such state, so that this file needs no other part of the SMF. */
typedef void (*smf_mbs_join_leave_f)(smf_mbs_sess_t *mbs_sess, smf_mbs_join_t *join);
void smf_mbs_join_set_leave_callback(smf_mbs_join_leave_f callback);
unsigned int smf_mbs_sess_num_joined_ues(smf_mbs_sess_t *mbs_sess);
/* The join of the PDU session sess_id waits for the answer of the NG-RAN */
void smf_mbs_sess_join_awaits_ran(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id);
/* The NG-RAN answered: the joins of the PDU session sess_id that waited for it stay when \p taken, and are undone if not */
void smf_mbs_joins_answered_by_ran(ogs_pool_id_t sess_id, bool taken);
/* The number of MBS sessions that the PDU session sess_id has joined */
unsigned int smf_mbs_num_sessions_joined_by(ogs_pool_id_t sess_id);

/* TS 23.247 V18.8.0 cl.7.2.1.3 step 4: "The SMF ... considers the UE as
 * authorized to the Multicast MBS session if the UE is authorized to use
 * multicast MBS services, and if the MBS Session ID(s) in the PDU Session
 * Modification Request is included in the MBS subscription data or Any UE
 * indication is received." Checks smf_ue's own cached UDM subscription
 * data (smf_ue->mbs_subscription_data, fetched at PDU Session Establishment
 * time -- see context.h's own comment on that field) against `tmgi` and,
 * for a session with one, its `ssm` (NULL otherwise), or
 * authorizes unconditionally if `any_ue_ind` is true (the MBS session's own
 * smf_mbs_sess_t.any_ue_ind, TS 29.532 ExtMbsSession.anyUeInd).
 *
 * KNOWN LIMITATION (S12, MULTICAST-IMPLEMENTATION-PLAN-2026-08-24.md's own
 * item-10 "Slice 4 scope" paragraph): this slice implements only cl.6.4.2's
 * "during" fetch case (proactive, at establishment time, cached
 * synchronously). The "after" case -- an on-demand fetch triggered by a
 * join request that finds no cached data -- needs the NAS join-handling
 * path itself to become asynchronous, deliberately not attempted here. A UE
 * with no cached subscription data at join time (never fetched, the fetch
 * failed, or its answer has not come yet -- see the fetch call site's own
 * comment, gsm_handle_pdu_session_establishment_request(),
 * src/smf/gsm-handler.c) is therefore NOT authorized: cl.7.2.1.3 step 4's
 * own "If authorization check fails, the SMF rejects the join request"
 * governs the absent-data case exactly as it governs an explicit
 * mbsAllowed=false, rather than this function silently allowing a join it
 * cannot actually check. */
bool smf_ue_mbs_join_authorized(
        smf_ue_t *smf_ue, ogs_tmgi_t *tmgi, const ogs_ssm_t *ssm,
        bool any_ue_ind);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_JOIN_H */
