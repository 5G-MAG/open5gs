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

#include "context.h"
#include "mbs-tmgi.h"
#include "mbs-subsc.h"
#include "mbs-legs.h"
#include "nmbsmf-handler.h"

/* A release that waits for the answer of the PCF is tried again after this */
#define SMF_TMGI_EXPIRY_RETRY ogs_time_from_sec(1)

static ogs_timer_t *expiry_timer;

static void start_timer(bool retry);
static ogs_time_t next_expiry(ogs_time_t now);
static void expiry_timeout(void *data);
static bool release_for_expiry(smf_mbs_sess_t *mbs_sess);

void smf_tmgi_expiry_schedule(void)
{
    start_timer(false);
}

bool smf_tmgi_expiry_scheduled(void)
{
    return expiry_timer && expiry_timer->running;
}

void smf_tmgi_expiry_final(void)
{
    if (expiry_timer)
        ogs_timer_delete(expiry_timer);
    expiry_timer = NULL;
}

static void start_timer(bool retry)
{
    ogs_time_t now = ogs_time_now();
    ogs_time_t at = next_expiry(now);

    if (retry && (!at || at > now + SMF_TMGI_EXPIRY_RETRY))
        at = now + SMF_TMGI_EXPIRY_RETRY;

    if (!expiry_timer) {
        expiry_timer = ogs_timer_add(ogs_app()->timer_mgr, expiry_timeout, NULL);
        ogs_assert(expiry_timer);
    }
    if (!at) {
        ogs_timer_stop(expiry_timer);
        return;
    }
    ogs_timer_start(expiry_timer, at - now);
}

/* The nearest expiration time of the TMGIs that have not expired; 0: none */
static ogs_time_t next_expiry(ogs_time_t now)
{
    ogs_tmgi_t *tmgi = NULL;
    ogs_time_t next = 0;

    ogs_list_for_each(&smf_self()->tmgi_list, tmgi) {
        ogs_time_t expiry;

        if (!tmgi->expiration_time || !ogs_sbi_time_from_string(&expiry, tmgi->expiration_time) || expiry <= now)
            continue;
        if (!next || expiry < next)
            next = expiry;
    }

    return next;
}

static void expiry_timeout(void *data)
{
    smf_event_t *e = smf_event_new(SMF_EVT_MBS_TMGI_EXPIRY);

    ogs_assert(e);
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed in the expiry of a TMGI");
        ogs_event_free(e);
    }
}

void smf_tmgi_expiry_expired(void)
{
    smf_mbs_sess_t *mbs_sess = NULL, *next = NULL;
    bool waiting = false;

    ogs_list_for_each_safe(&smf_self()->smf_mbs_sess_list, next, mbs_sess) {
        if (!mbs_sess->tmgi || mbs_sess->release_triggered || !smf_tmgi_is_expired(mbs_sess->tmgi))
            continue;
        if (!release_for_expiry(mbs_sess))
            waiting = true;
    }

    /* the expired TMGIs that no session uses; one still used goes with its last session (smf_mbs_sess_free()) */
    smf_tmgi_reclaim_expired();

    start_timer(waiting);
}

/* TS 23.247 V19.3.0 clause 9.1.3.1: "(between MBSF/NEF/AF and MB-SMF) MBS session release due to TMGI expiry;".
 * Returns false when the release has to wait: for the answer of the PCF, or for an MB-UPF to give the UP F-SEID of its N4mb session
 * (the Create or a restoration is under way), which the PFCP Session Deletion Request has in its header.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.6. */
static bool release_for_expiry(smf_mbs_sess_t *mbs_sess)
{
    if (mbs_sess->pcf_pending || smf_mbs_sess_awaiting_up_f_seid(mbs_sess))
        return false;

    ogs_info("MBS session mbsSessionRef[%s]: its TMGI [%s] expired, the session is released",
            mbs_sess->mbs_session_ref, mbs_sess->tmgi->mbs_service_id);

    /* TS 29.571 V19.8.0 clause 5.9.3.3: "Subscription to be notified or notification request about the MBS session
     * release due to TMGI expiry." */
    smf_mbs_sess_report_tmgi_expiry(mbs_sess);
    smf_nmbsmf_mbs_session_release_start(mbs_sess, NULL);

    return true;
}
