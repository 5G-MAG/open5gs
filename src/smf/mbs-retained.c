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

#include "mbs-retained.h"
#include "mbs-legs.h"
#include "pfcp-path.h"
#include "n4mb-build.h"

static int retry_delay = 10;
static int max_retries = 5;
static ogs_timer_t *retry_timer;

bool smf_mbs_retained_configure(int delay_seconds, int retries)
{
    if (delay_seconds < 1 || retries < 1)
        return false;
    retry_delay = delay_seconds;
    max_retries = retries;
    return true;
}

static void retry_timeout(void *data)
{
    smf_event_t *e = smf_event_new(SMF_EVT_MBS_RETAINED_RETRY);

    ogs_assert(e);
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed in the retry of the removal of QoS flows");
        ogs_event_free(e);
    }
}

bool smf_mbs_retained_retry_scheduled(void)
{
    return retry_timer && retry_timer->running;
}

static void schedule_retry(void)
{
    if (!retry_timer) {
        retry_timer = ogs_timer_add(ogs_app()->timer_mgr, retry_timeout, NULL);
        ogs_assert(retry_timer);
    }
    if (!retry_timer->running)
        ogs_timer_start(retry_timer, ogs_time_from_sec(retry_delay));
}

void smf_mbs_retained_final(void)
{
    if (retry_timer) {
        ogs_timer_delete(retry_timer);
        retry_timer = NULL;
    }
}

static smf_mbs_retained_t *find(smf_mbs_sess_t *mbs_sess, uint32_t xid)
{
    smf_mbs_retained_t *removal = NULL;

    ogs_list_for_each(&mbs_sess->retained_list, removal)
        if (!removal->retained && removal->xid == xid)
            return removal;
    return NULL;
}

void smf_mbs_retained_sent(smf_mbs_sess_t *mbs_sess, uint32_t xid, uint64_t local_seid, const smf_mbs_flow_change_t *change)
{
    smf_mbs_retained_t *removal = NULL;
    int i;

    ogs_assert(mbs_sess);
    ogs_assert(change);
    if (!change->num_removed && !change->shared_qer_removed_id)
        return;

    removal = ogs_calloc(1, sizeof(*removal));
    ogs_assert(removal);
    removal->xid = xid;
    removal->local_seid = local_seid;
    removal->change.num_removed = change->num_removed;
    for (i = 0; i < change->num_removed; i++)
        removal->change.removed[i] = change->removed[i];
    removal->change.shared_qer_removed_id = change->shared_qer_removed_id;
    ogs_list_add(&mbs_sess->retained_list, removal);
}

void smf_mbs_retained_answered(smf_mbs_sess_t *mbs_sess, uint32_t xid, smf_mbs_retained_answer_e answer)
{
    smf_mbs_retained_t *removal = NULL;

    ogs_assert(mbs_sess);
    removal = find(mbs_sess, xid);
    if (!removal)
        return;

    if (answer == SMF_MBS_RETAINED_REFUSED && ++removal->refusals <= max_retries) {
        /* Why: the removal of an MBS PCC rule does not fail: the request is retained, and the removal of its QoS flows at the MB-UPF is
         * done when it is possible, which is after a wait.
         * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.4.1. */
        removal->xid = 0;
        removal->retained = true;
        ogs_warn("MBS session mbsSessionRef[%s]: the MB-UPF did not take the removal of QoS flows; it is sent again in %d s [%d of %d]",
                mbs_sess->mbs_session_ref, retry_delay, removal->refusals, max_retries);
        schedule_retry();
        return;
    }
    if (answer == SMF_MBS_RETAINED_REFUSED)
        ogs_error("MBS session mbsSessionRef[%s]: the MB-UPF did not take the removal of QoS flows after %d attempts; it is given up",
                mbs_sess->mbs_session_ref, max_retries);
    ogs_list_remove(&mbs_sess->retained_list, removal);
    ogs_free(removal);
}

int smf_mbs_retained_count(const smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_retained_t *removal = NULL;
    int n = 0;

    ogs_list_for_each((ogs_list_t *)&mbs_sess->retained_list, removal)
        if (removal->retained)
            n++;
    return n;
}

void smf_mbs_retained_clear(smf_mbs_sess_t *mbs_sess, uint64_t local_seid)
{
    smf_mbs_retained_t *removal = NULL, *next = NULL;

    ogs_list_for_each_safe(&mbs_sess->retained_list, next, removal) {
        if (local_seid && removal->local_seid != local_seid)
            continue;
        ogs_list_remove(&mbs_sess->retained_list, removal);
        ogs_free(removal);
    }
}

void smf_mbs_retained_retry_expired(void)
{
    smf_mbs_sess_t *mbs_sess = NULL, *next_sess = NULL;

    ogs_list_for_each_safe(&smf_self()->smf_mbs_sess_list, next_sess, mbs_sess) {
        smf_mbs_retained_t *removal = NULL, *next = NULL;
        ogs_pool_id_t id = mbs_sess->id;

        ogs_list_for_each_safe(&mbs_sess->retained_list, next, removal) {
            smf_mbs_leg_scope_t scope;
            smf_n4mb_modification_t mod;
            smf_mbs_retained_t *sent;
            int refusals;

            if (!removal->retained)
                continue;
            if (!mbs_sess->pfcp_node || !mbs_sess->upf_n4mb_seid) {
                /* no PFCP session at the MB-UPF: the restoration will give it the state of the MB-SMF */
                ogs_list_remove(&mbs_sess->retained_list, removal);
                ogs_free(removal);
                continue;
            }

            /* the request goes again to the PFCP session it was for; it is noted again with its new identifier, and keeps its count */
            refusals = removal->refusals;
            ogs_list_remove(&mbs_sess->retained_list, removal);
            memset(&mod, 0, sizeof(mod));
            smf_mbs_leg_scope_begin(&scope, mbs_sess, removal->local_seid);
            mod.flows = &removal->change;
            if (smf_5gc_pfcp_n4mb_send_session_modification_request(mbs_sess, &mod) != OGS_OK) {
                ogs_error("MBS session mbsSessionRef[%s]: the removal of QoS flows could not be sent again", mbs_sess->mbs_session_ref);
                if (++removal->refusals <= max_retries) {
                    /* it is not given up: the next wait is for it */
                    ogs_list_add(&mbs_sess->retained_list, removal);
                    schedule_retry();
                    removal = NULL;
                }
            }
            smf_mbs_leg_scope_end(&scope);
            if (removal)
                ogs_free(removal);

            if (!smf_mbs_sess_find_by_id(id))
                break;
            /* the new entry is the last of the list */
            sent = ogs_list_last(&mbs_sess->retained_list);
            if (sent && !sent->retained)
                sent->refusals = refusals;
        }
    }
}
