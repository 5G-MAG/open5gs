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

/*
 * The charging of the PDU session (src/smf/pdu-chf.c) is of the broadcast branch. These are weak references, so that this branch is
 * complete without it and the two branches meet when they are merged: the charging is told the join and the leave of the PDU session.
 */
extern void smf_pdu_chf_joined(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess) __attribute__((weak));
extern void smf_pdu_chf_left(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess) __attribute__((weak));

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

    /*
     * Why: the join of a multicast MBS session is a chargeable event of the PDU session, and the charging has to know the join before the
     * delivery method of it is told (it ignores the method of a join that it does not know); a join starts as shared.
     * Basis: 3GPP TS 32.255 V19.7.0, clause 5.1.3.
     */
    if (smf_pdu_chf_joined) {
        smf_sess_t *sess = smf_sess_find_by_id(sess_id);

        if (sess)
            smf_pdu_chf_joined(sess, mbs_sess);
    }

    return true;
}

static smf_mbs_join_leave_f leave_callback;

void smf_mbs_join_set_leave_callback(smf_mbs_join_leave_f callback)
{
    leave_callback = callback;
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

    /* The UE leaves, so the DL PDRs that receive the MBS session data come out of the PFCP session of its PDU session.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
    if (leave_callback)
        leave_callback(mbs_sess, join);

    ogs_list_remove(&mbs_sess->joined_sess_list, &join->lnode);
    ogs_free(join);

    /*
     * Why: the leave of a multicast MBS session is a chargeable event of the PDU session.
     * Basis: 3GPP TS 32.255 V19.7.0, clause 5.1.3.
     */
    if (smf_pdu_chf_left) {
        smf_sess_t *sess = smf_sess_find_by_id(sess_id);

        if (sess)
            smf_pdu_chf_left(sess, mbs_sess);
    }

    return true;
}

smf_mbs_join_t *smf_mbs_sess_find_join(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id)
{
    ogs_assert(mbs_sess);

    return smf_mbs_join_find(mbs_sess, sess_id);
}

unsigned int smf_mbs_sess_num_joined_ues(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    return ogs_list_count(&mbs_sess->joined_sess_list);
}

bool smf_mbs_sess_has_joined_ue(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id)
{
    ogs_assert(mbs_sess);

    return smf_mbs_join_find(mbs_sess, sess_id) != NULL;
}

void smf_mbs_sess_join_awaits_ran(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id)
{
    smf_mbs_join_t *join = NULL;

    ogs_assert(mbs_sess);

    join = smf_mbs_join_find(mbs_sess, sess_id);
    if (join)
        join->awaits_ran = true;
}

void smf_mbs_joins_answered_by_ran(ogs_pool_id_t sess_id, bool taken)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        smf_mbs_join_t *join = smf_mbs_join_find(mbs_sess, sess_id);

        if (!join || !join->awaits_ran)
            continue;
        join->awaits_ran = false;
        if (!taken)
            smf_mbs_sess_remove_joined_ue(mbs_sess, sess_id);
    }
}

unsigned int smf_mbs_num_sessions_joined_by(ogs_pool_id_t sess_id)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    unsigned int n = 0;

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        if (smf_mbs_join_find(mbs_sess, sess_id))
            n++;
    }

    return n;
}

/* Whether the list names the MBS session by its TMGI or by its SSM (ssm NULL: a session without one). TS 29.571 V19.8.0 clause
 * 5.9.4.2, of the MBS Service ID: "Each character in the string shall take a value of "0" to "9", "a" to "f" or "A" to "F"" */
static bool session_id_list_has_session(OpenAPI_list_t *mbs_session_id_list,
        ogs_tmgi_t *tmgi, const ogs_ssm_t *ssm)
{
    OpenAPI_lnode_t *node = NULL;
    char *mcc = NULL, *mnc = NULL;
    bool found = false;

    ogs_assert(tmgi);

    if (!mbs_session_id_list)
        return false;

    mcc = ogs_plmn_id_mcc_string(&tmgi->plmn_id);
    mnc = ogs_plmn_id_mnc_string(&tmgi->plmn_id);

    OpenAPI_list_for_each(mbs_session_id_list, node) {
        OpenAPI_mbs_session_id_t *session_id = node->data;

        if (ssm && session_id && session_id->ssm &&
                session_id->ssm->source_ip_addr &&
                session_id->ssm->dest_ip_addr) {
            ogs_ssm_t listed;

            if (ogs_sbi_parse_ssm(&listed, session_id->ssm) &&
                    ogs_ssm_equal(&listed, ssm)) {
                found = true;
                break;
            }
        }

        if (!session_id || !session_id->tmgi ||
                !session_id->tmgi->mbs_service_id || !session_id->tmgi->plmn_id)
            continue;

        if (ogs_strcasecmp(session_id->tmgi->mbs_service_id,
                    tmgi->mbs_service_id) == 0 &&
                strcmp(session_id->tmgi->plmn_id->mcc, mcc) == 0 &&
                strcmp(session_id->tmgi->plmn_id->mnc, mnc) == 0) {
            found = true;
            break;
        }
    }

    ogs_free(mcc);
    ogs_free(mnc);

    return found;
}

bool smf_ue_mbs_join_authorized(
        smf_ue_t *smf_ue, ogs_tmgi_t *tmgi, const ogs_ssm_t *ssm,
        bool any_ue_ind)
{
    ogs_assert(smf_ue);
    ogs_assert(tmgi);

    /* No cached UDM subscription data -- reject, do not silently allow.
     * See this function's own header comment (mbs-join.h) and
     * MULTICAST-IMPLEMENTATION-PLAN-2026-08-24.md's own item-10 "Slice 4
     * scope" paragraph: the on-demand/async fetch cl.6.4.2 also permits is
     * out of scope for this slice. */
    if (!smf_ue->mbs_subscription_data_valid || !smf_ue->mbs_subscription_data)
        return false;

    /* TS 23.247 V18.8.0 cl.7.2.1.3 step 4: authorized only if "the UE is
     * authorized to use multicast MBS services" (mbsAllowed). */
    if (!smf_ue->mbs_subscription_data->is_mbs_allowed ||
            !smf_ue->mbs_subscription_data->mbs_allowed)
        return false;

    /* ... "and if the MBS Session ID(s) in the PDU Session Modification
     * Request is included in the MBS subscription data or Any UE
     * indication is received." */
    if (any_ue_ind)
        return true;

    return session_id_list_has_session(
            smf_ue->mbs_subscription_data->mbs_session_id_list, tmgi, ssm);
}
