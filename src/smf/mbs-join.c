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

#include "mbs-activity.h"
#include "mbs-join.h"
#include "mbs-subsc-copy.h"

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

    /* a UE that sends the join again counts once */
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
    smf_mbs_context_copy_joins_changed(mbs_sess);
    smf_mbs_sess_smfs_changed(mbs_sess);

    return true;
}

bool smf_mbs_sess_remove_joined_ue(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t sess_id)
{
    smf_mbs_join_t *join;

    ogs_assert(mbs_sess);

    join = smf_mbs_join_find(mbs_sess, sess_id);
    if (!join) {
        /* A leave of a UE that this SMF does not have as joined, e.g. one sent again: TS 23.247 clause 7.2.2.2 does
         * not ask for a join before it, and the caller goes on. */
        ogs_warn("MBS Session[%d]: PDU session[%d] not recorded as joined, "
                "ignoring leave", mbs_sess->index, sess_id);
        return false;
    }

    ogs_list_remove(&mbs_sess->joined_sess_list, &join->lnode);
    ogs_free(join);
    smf_mbs_context_copy_joins_changed(mbs_sess);
    smf_mbs_sess_smfs_changed(mbs_sess);

    return true;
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

void smf_mbs_leave_all(ogs_pool_id_t sess_id)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        if (smf_mbs_join_find(mbs_sess, sess_id))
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

ogs_time_t smf_mbs_join_start_time(const smf_mbs_sess_t *mbs_sess)
{
    ogs_time_t start = 0;

    ogs_assert(mbs_sess);

    if (!mbs_sess->start_time || !ogs_sbi_time_from_string(&start, mbs_sess->start_time))
        return 0;
    return start > ogs_time_now() ? start : 0;
}

/* [Implementation-defined] Jaime (UPV): a join before the start time is accepted, with the start time, unless the operator limits
 * how long before: then one that comes earlier is rejected with the back-off timer that ends when it is accepted, or
 * with the longest one, after which the UE is rejected again. TS 23.247 V19.3.0 clause 7.2.1.3 leaves the choice to the SMF. */
uint32_t smf_mbs_join_back_off(const smf_mbs_sess_t *mbs_sess)
{
    ogs_time_t start = smf_mbs_join_start_time(mbs_sess), wait = 0;

    if (!smf_self()->has_mbs_join_ahead || !start)
        return 0;
    wait = start - smf_self()->mbs_join_ahead - ogs_time_now();
    if (wait <= 0)
        return 0;
    return (uint32_t)ogs_min((wait + OGS_USEC_PER_SEC - 1) / OGS_USEC_PER_SEC, (ogs_time_t)UINT32_MAX);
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

    /* No subscription data of the UE: rejected (see mbs-join.h) */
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

bool smf_ue_has_mbs_assistance_info(smf_ue_t *smf_ue, ogs_tmgi_t *tmgi, const ogs_ssm_t *ssm)
{
    ogs_assert(smf_ue);
    ogs_assert(tmgi);

    return smf_ue->mbs_subscription_data_valid && smf_ue->mbs_subscription_data &&
        session_id_list_has_session(smf_ue->mbs_subscription_data->ue_mbs_assistance_info, tmgi, ssm);
}
