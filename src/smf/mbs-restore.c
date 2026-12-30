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
#include "mbs-restore.h"
#include "mbs-n3mb.h"
#include "mbs-n19mb.h"
#include "sbi-path.h"
#include "event.h"
#include "mbs-subsc.h"
#include "mbs-chf.h"
#include "nmbsmf-handler.h"
#include "namf-handler.h"
#include "pfcp-path.h"
#include "smf-sm.h"
#include "mbs-upf.h"
#include "mbs-upf-group.h"
#include "mbs-amf.h"
#include "mbs-shared-amf.h"

static ogs_list_t pending_restorations;

/* the ContextUpdate sender, replaceable for a test that has no SBI */
static int (*context_update_sender)(smf_mbs_sess_t *, smf_namf_context_update_param_t *) =
        smf_sbi_send_mbs_broadcast_context_update;

void smf_mbs_set_context_update_sender(int (*sender)(smf_mbs_sess_t *, smf_namf_context_update_param_t *))
{
    context_update_sender = sender ? sender : smf_sbi_send_mbs_broadcast_context_update;
}

/* the ContextCreate sender, replaceable for a test that has no SBI */
static int (*context_create_sender)(smf_mbs_sess_t *) = smf_mbs_sess_create_contexts;

void smf_mbs_set_context_create_sender(int (*sender)(smf_mbs_sess_t *))
{
    context_create_sender = sender ? sender : smf_mbs_sess_create_contexts;
}

/* Whether an AMF is registered at the NRF (the NF instances this MB-SMF knows), replaceable for a test */
static bool real_amf_available(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance)
        if (nf_instance->nf_type == OpenAPI_nf_type_AMF && nf_instance->id)
            return true;
    return false;
}

static bool (*amf_available_check)(void) = real_amf_available;

void smf_mbs_set_amf_available_check(bool (*check)(void))
{
    amf_available_check = check ? check : real_amf_available;
}

/* The AMF set of an NF instance, and an alternative AMF of the same set, replaceable for a test that has no NRF */
static bool real_amf_set_of(const char *nf_instance_id, smf_mbs_amf_set_t *set)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_find((char *)nf_instance_id);
    ogs_sbi_nf_info_t *nf_info = NULL;

    memset(set, 0, sizeof(*set));
    if (!nf_instance || nf_instance->nf_type != OpenAPI_nf_type_AMF)
        return false;
    nf_info = ogs_sbi_nf_info_find(&nf_instance->nf_info_list, OpenAPI_nf_type_AMF);
    if (!nf_info)
        return false;
    set->known = true;
    set->set_id = nf_info->amf.amf_set_id;
    set->region_id = nf_info->amf.amf_region_id;
    if (nf_info->amf.num_of_guami > 0) {
        set->has_plmn = true;
        set->plmn_id = nf_info->amf.guami[0].plmn_id;
    }
    return true;
}

bool smf_mbs_amf_set_equal(const smf_mbs_amf_set_t *a, const smf_mbs_amf_set_t *b)
{
    return a->known && b->known && a->set_id == b->set_id && a->region_id == b->region_id &&
        (!a->has_plmn || !b->has_plmn || memcmp(&a->plmn_id, &b->plmn_id, sizeof(a->plmn_id)) == 0);
}

static const char *real_alternative_amf(const smf_mbs_amf_set_t *set, const char *not_instance_id,
        const smf_mbs_sess_t *mbs_sess)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        smf_mbs_amf_set_t other;

        if (nf_instance->nf_type != OpenAPI_nf_type_AMF || !nf_instance->id ||
                nf_instance->nf_status != OpenAPI_nf_status_REGISTERED ||
                strcmp(nf_instance->id, not_instance_id) == 0 || (mbs_sess && smf_mbs_sess_has_amf(mbs_sess, nf_instance->id)))
            continue;
        if (real_amf_set_of(nf_instance->id, &other) && smf_mbs_amf_set_equal(set, &other))
            return nf_instance->id;
    }
    return NULL;
}

static bool (*amf_set_of)(const char *, smf_mbs_amf_set_t *) = real_amf_set_of;
static const char *(*alternative_amf)(const smf_mbs_amf_set_t *, const char *, const smf_mbs_sess_t *) = real_alternative_amf;

bool smf_mbs_amf_set_of(const char *nf_instance_id, smf_mbs_amf_set_t *set)
{
    return amf_set_of(nf_instance_id, set);
}

const char *smf_mbs_alternative_amf(const smf_mbs_amf_set_t *set, const char *not_instance_id,
        const smf_mbs_sess_t *mbs_sess)
{
    return alternative_amf(set, not_instance_id, mbs_sess);
}

void smf_mbs_set_amf_set_lookup(bool (*set_of)(const char *, smf_mbs_amf_set_t *),
        const char *(*alternative)(const smf_mbs_amf_set_t *, const char *, const smf_mbs_sess_t *))
{
    amf_set_of = set_of ? set_of : real_amf_set_of;
    alternative_amf = alternative ? alternative : real_alternative_amf;
}

void smf_mbs_amf_note_set(smf_mbs_amf_t *amf)
{
    ogs_assert(amf);

    memset(&amf->amf_set, 0, sizeof(amf->amf_set));
    if (amf->nf_instance_id)
        amf_set_of(amf->nf_instance_id, &amf->amf_set);
}

/* The wait before a pending session asks for its context again (smf.mbsContextRetryDelay) */
static ogs_timer_t *context_retry_timer;

static void context_retry_timeout(void *data)
{
    smf_event_t *e = smf_event_new(SMF_EVT_MBS_CONTEXT_RETRY);

    ogs_assert(e);
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed in the retry of a broadcast context");
        ogs_event_free(e);
    }
}

bool smf_mbs_context_retry_scheduled(void)
{
    return context_retry_timer && context_retry_timer->running;
}

bool smf_mbs_schedule_context_retry(void)
{
    int seconds = 0;

    if (!smf_mbs_context_retry_delay(&seconds))
        return false;
    if (!context_retry_timer) {
        context_retry_timer = ogs_timer_add(ogs_app()->timer_mgr, context_retry_timeout, NULL);
        ogs_assert(context_retry_timer);
    }
    if (!context_retry_timer->running) {
        ogs_timer_start(context_retry_timer, ogs_time_from_sec(seconds));
        ogs_info("MBS broadcast contexts: asking for the contexts that are still missing again in %d s", seconds);
    }
    return true;
}

void smf_mbs_context_retry_final(void)
{
    if (context_retry_timer)
        ogs_timer_delete(context_retry_timer);
    context_retry_timer = NULL;
}

void smf_mbs_context_retry_expired(void)
{
    smf_mbs_create_pending_contexts();
}

/* Creates the broadcast context of \p mbs_sess again unless the discovery of its AMFs or a Create waits for its answer.
 * The session stays pending until an AMF answers 201 Created. */
static int create_context_again(smf_mbs_sess_t *mbs_sess)
{
    if (smf_mbs_sess_awaits_amf(mbs_sess))
        return OGS_OK;

    ogs_info("MBS session mbsSessionRef[%s]: creating its broadcast context in an AMF again", mbs_sess->mbs_session_ref);
    if (context_create_sender(mbs_sess) != OGS_OK) {
        ogs_error("Failed to send MBS Broadcast ContextCreate again");
        smf_mbs_schedule_context_retry();
        return OGS_ERROR;
    }
    return OGS_OK;
}

int smf_mbs_amf_context_lost(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf)
{
    ogs_assert(mbs_sess);
    ogs_assert(amf);

    if (!amf->nf_instance_id) {
        /* A 404 from an AMF that is not known to be the one holding the context says nothing about the context. */
        ogs_warn("MBS session mbsSessionRef[%s]: an AMF has no context mbsContextRef[%s], but the context is not bound "
                "to an AMF instance: kept", mbs_sess->mbs_session_ref, amf->mbs_context_ref ? amf->mbs_context_ref : "(none)");
        return OGS_OK;
    }

    ogs_warn("MBS session mbsSessionRef[%s]: the AMF instance [%s] holds no context mbsContextRef[%s] of it any more",
            mbs_sess->mbs_session_ref, amf->nf_instance_id, amf->mbs_context_ref ? amf->mbs_context_ref : "(none)");
    smf_mbs_sess_amf_remove(mbs_sess, amf);
    mbs_sess->broadcast_context_pending = true;
    return create_context_again(mbs_sess);
}

/* TS 23.527 V18.6.0 cl. 8.3.2.4, alternative B, steps 7 and 8: "The MB-SMF selects an alternative AMF pertaining to the
 * same AMF set using the Binding Indication provided by the old AMF or using the NF profile of the old AMF." and "The
 * MB-SMF sends a Namf_MBSBroadcast_ContextUpdate Request including a MBS Session ID, the corresponding MBS Service
 * Area, a MBS Session Setup or Modification Request Transfer, and sets the "noNgapSignallingInd" to "true" to request
 * the AMF2 to be the AMF for the Broadcast MBS Session". The entry is bound to the alternative AMF, which keeps the
 * mbsContextRef (the context of the set). A Namf_MBSBroadcast_ContextStatusNotify of alternative A that arrives later binds
 * the entry to the AMF that sent it. Returns
 * OGS_OK when the request was handed to the SBI. */
static int hand_context_to_alternative(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, const char *alternative_id)
{
    smf_namf_context_update_param_t param;
    char *instance_id = ogs_strdup(alternative_id);

    ogs_assert(instance_id);
    if (amf->nf_instance_id)
        ogs_free(amf->nf_instance_id);
    amf->nf_instance_id = instance_id;
    amf->takeover = true;

    memset(&param, 0, sizeof(param));
    param.amf = amf;
    param.service_area = true;
    param.no_n2_info_change_ind = true;
    param.no_ngap_signalling = true;

    ogs_info("MBS session mbsSessionRef[%s]: the context mbsContextRef[%s] goes to the alternative AMF instance [%s]",
            mbs_sess->mbs_session_ref, amf->mbs_context_ref, alternative_id);
    if (context_update_sender(mbs_sess, &param) != OGS_OK) {
        ogs_error("Failed to send MBS Broadcast ContextUpdate to the alternative AMF");
        amf->takeover = false;
        return OGS_ERROR;
    }
    return OGS_OK;
}

struct smf_mbs_amf_change_s {
    ogs_lnode_t lnode;
    char *nf_instance_id;       /* of the AMF that failed */
    ogs_timer_t *timer;
};

static ogs_list_t amf_change_list;

static void amf_change_remove(smf_mbs_amf_change_t *change)
{
    ogs_list_remove(&amf_change_list, change);
    ogs_timer_delete(change->timer);
    ogs_free(change->nf_instance_id);
    ogs_free(change);
}

void smf_mbs_amf_change_final(void)
{
    smf_mbs_amf_change_t *change = NULL, *next = NULL;

    ogs_list_for_each_safe(&amf_change_list, next, change)
        amf_change_remove(change);
}

static void amf_change_timeout(void *data)
{
    smf_event_t *e = smf_event_new(SMF_EVT_MBS_AMF_CHANGE_WAIT);

    ogs_assert(e);
    e->mbs_amf_change = data;
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed in the wait for another AMF");
        ogs_event_free(e);
    }
}

/* Whether the context has to wait for another AMF of the set to take it over */
static bool waits_for_amf_change(const smf_mbs_amf_t *amf)
{
    return smf_self()->mbs_amf_change_wait && amf->mbs_context_ref && amf->amf_set.known && !amf->leaving;
}

/* [Implementation-defined] Jaime (UPV): TS 23.527 V19.5.0 clause 8.3.2.4 has the MB-SMF reselect the AMF when “no
 * Namf_MBSBroadcast_ContextStatusNotify Request is received from any AMF of the AMF set” and gives no time for it: the operator
 * sets it, and without one the MB-SMF does not wait. */
static void wait_for_amf_change(const char *nf_instance_id)
{
    smf_mbs_amf_change_t *change = NULL;

    ogs_list_for_each(&amf_change_list, change)
        if (strcmp(change->nf_instance_id, nf_instance_id) == 0)
            break;
    if (!change) {
        change = ogs_calloc(1, sizeof(*change));
        ogs_assert(change);
        change->nf_instance_id = ogs_strdup(nf_instance_id);
        ogs_assert(change->nf_instance_id);
        change->timer = ogs_timer_add(ogs_app()->timer_mgr, amf_change_timeout, change);
        ogs_assert(change->timer);
        ogs_list_add(&amf_change_list, change);
    }
    ogs_timer_start(change->timer, ogs_time_from_sec(smf_self()->mbs_amf_change_wait));
}

static int give_contexts_of(const char *nf_instance_id, bool waits);

void smf_mbs_amf_change_expired(smf_mbs_amf_change_t *change)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_assert(change);

    nf_instance = ogs_sbi_nf_instance_find(change->nf_instance_id);
    /* if it is back after a restart, its contexts are not there any more (smf_mbs_nf_restarted()) */
    if (!nf_instance || nf_instance->nf_status != OpenAPI_nf_status_REGISTERED)
        give_contexts_of(change->nf_instance_id, false);
    amf_change_remove(change);
}

int smf_mbs_amf_instance_lost(const char *nf_instance_id)
{
    ogs_assert(nf_instance_id);

    smf_mbs_shared_amf_lost(nf_instance_id);
    return give_contexts_of(nf_instance_id, true);
}

/* The contexts of the AMF that failed are given to another one or created again; with \p waits, some of them after a wait. Returns
 * the number of MBS sessions that had one. */
static int give_contexts_of(const char *nf_instance_id, bool waits)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    int lost = 0;

    /* TS 23.527 V18.6.0 cl. 8.3.2.4: "the MB-SMF detects that the AMF1 has failed ... via notifications from the NRF for
     * the NF Status Change" */
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        smf_mbs_amf_t *amf = NULL, *next = NULL;
        bool held = false, dropped = false;

        ogs_list_for_each_safe(&mbs_sess->amf_list, next, amf) {
            const char *alternative_id = NULL;

            if (!amf->nf_instance_id || strcmp(amf->nf_instance_id, nf_instance_id) != 0)
                continue;
            if (amf->leaving) {
                /* no other AMF takes a context that is being released */
                smf_mbs_sess_amf_remove(mbs_sess, amf);
                if (!smf_mbs_sess_area_has_amfs(mbs_sess))
                    held = dropped = true;
                continue;
            }
            held = true;
            if (waits && waits_for_amf_change(amf)) {
                wait_for_amf_change(nf_instance_id);
                continue;
            }
            /* a context of an AMF of an AMF set goes to another AMF of the set, if one is registered that has not another
             * context of the MBS session */
            if (amf->mbs_context_ref && amf->amf_set.known)
                alternative_id = alternative_amf(&amf->amf_set, nf_instance_id, mbs_sess);
            if (alternative_id && hand_context_to_alternative(mbs_sess, amf, alternative_id) == OGS_OK)
                continue;
            smf_mbs_sess_amf_remove(mbs_sess, amf);
            dropped = true;
        }
        if (held) {
            ogs_warn("MBS session mbsSessionRef[%s]: the AMF instance [%s] is gone, with its broadcast context",
                    mbs_sess->mbs_session_ref, nf_instance_id);
            if (dropped)
                mbs_sess->broadcast_context_pending = true;
            lost++;
        }
    }
    /* An alternative AMF is registered: the contexts are created in it now (TS 23.527 cl. 8.3.2.4 "selects an alternative
     * AMF"). Otherwise they wait for an AMF to register: a Create sent now would only fail. */
    if (lost && amf_available_check())
        smf_mbs_create_pending_contexts();
    return lost;
}

/* TS 23.527 V19.5.0 clause 6.2.3: “NF A may consider that all the resources created in the NF B before the NF B recovery time as
 * have been lost. NF A triggers then appropriate restoration or clean-up actions.” */
void smf_mbs_nf_restarted(ogs_sbi_nf_instance_t *nf_instance)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    int lost = 0;

    ogs_assert(nf_instance);
    if (nf_instance->nf_type != OpenAPI_nf_type_AMF)
        return;

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        smf_mbs_amf_t *amf = NULL, *next = NULL;
        bool dropped = false;

        ogs_list_for_each_safe(&mbs_sess->amf_list, next, amf) {
            if (!amf->mbs_context_ref || !amf->nf_instance_id || strcmp(amf->nf_instance_id, nf_instance->id) ||
                    amf->created_at >= nf_instance->recovery_time)
                continue;
            ogs_warn("MBS session mbsSessionRef[%s]: the AMF instance [%s] restarted and lost the context mbsContextRef[%s]",
                    mbs_sess->mbs_session_ref, nf_instance->id, amf->mbs_context_ref);
            smf_mbs_sess_amf_remove(mbs_sess, amf);
            dropped = true;
        }
        if (dropped) {
            mbs_sess->broadcast_context_pending = true;
            lost++;
        }
    }
    if (lost)
        smf_mbs_create_pending_contexts();
}

bool smf_mbs_amf_takeover_is_overtaken(smf_mbs_amf_t *amf)
{
    bool is_overtaken = false;

    ogs_assert(amf);

    is_overtaken = amf->takeover_overtaken;
    amf->takeover_overtaken = false;
    return is_overtaken;
}

void smf_mbs_amf_takeover_answered(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, bool accepted)
{
    ogs_assert(mbs_sess);
    ogs_assert(amf);

    if (!amf->takeover)
        return;
    if (accepted) {
        amf->takeover = false;
        amf->created_at = ogs_time_now();
        return;
    }
    /* the alternative AMF does not hold the context, or did not take it: the entry is dropped and the context created
     * again in an AMF */
    ogs_warn("MBS session mbsSessionRef[%s]: the alternative AMF instance [%s] did not take the context mbsContextRef[%s]",
            mbs_sess->mbs_session_ref, amf->nf_instance_id ? amf->nf_instance_id : "(none)",
            amf->mbs_context_ref ? amf->mbs_context_ref : "(none)");
    smf_mbs_amf_context_lost(mbs_sess, amf);
}

void smf_mbs_namf_request_timed_out(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf)
{
    ogs_assert(mbs_sess);

    if (amf && amf->leaving) {
        smf_mbs_sess_amf_left(mbs_sess, amf);
        return;
    }

    if (amf && smf_mbs_amf_takeover_is_overtaken(amf))
        return;

    /* A hand over to an alternative AMF that nothing answered: that AMF holds no context of the session as far as is
     * known, so the context is created again in an AMF. */
    if (amf && amf->takeover) {
        smf_mbs_amf_takeover_answered(mbs_sess, amf, false);
        return;
    }

    /* A Create that nothing answered leaves no context: the entry waiting for it is dropped, as for any other failed
     * Create, and a session that waits for its context asks again; the time between the attempts is the SBI client
     * wait time of the operator. A request about an existing context keeps its entry. */
    if (amf && !amf->mbs_context_ref)
        smf_mbs_sess_amf_remove(mbs_sess, amf);

    if (!mbs_sess->broadcast_context_pending)
        return;
    if (!smf_mbs_schedule_context_retry() && amf_available_check())
        smf_mbs_create_pending_contexts();
}

int smf_mbs_create_first_context(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    mbs_sess->broadcast_context_pending = true;
    if (context_create_sender(mbs_sess) != OGS_OK) {
        ogs_error("MBS session mbsSessionRef[%s]: the broadcast context could not be asked for",
                mbs_sess->mbs_session_ref ? mbs_sess->mbs_session_ref : "");
        smf_mbs_context_create_failed(mbs_sess);
        return OGS_ERROR;
    }
    return OGS_OK;
}

void smf_mbs_context_create_failed(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    /* An AMF refused the Create (the mandatory 500: no NG-RAN could carry it yet, TS 29.518 has no code of its own for
     * it): the session keeps waiting for its context and asks again after the operator's time. */
    if (!ogs_list_empty(&mbs_sess->amf_list) && !smf_mbs_sess_area_has_amfs(mbs_sess))
        mbs_sess->broadcast_context_pending = true;     /* other AMFs took theirs */
    if (mbs_sess->broadcast_context_pending)
        smf_mbs_schedule_context_retry();
}

int smf_mbs_create_pending_contexts(void)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    /* One Create at a time: after an AMF restarted, requests sent together to it can all meet the connection that died
     * with the old process and fail, while the first one opens a connection the next can use. The next Create goes out
     * when the previous one is answered (smf_namf_handle_mbs_broadcast_context_create_response()) or timed out. */
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess)
        if (mbs_sess->broadcast_context_pending && smf_mbs_sess_awaits_amf(mbs_sess))
            return 0;

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        if (mbs_sess->broadcast_context_pending && !mbs_sess->release_triggered)
            return create_context_again(mbs_sess) == OGS_OK ? 1 : 0;
    }
    return 0;
}

/* TS 29.518 V18.14.0 table 6.5.6.2.8-1, amfId: "This IE shall be present to contain the NF Instance ID of the AMF sending
 * the Context Status Notify Request message if the operation event type indicates an AMF change event."; TS 23.527
 * V18.6.0 cl. 8.3.2.4 step 5: "The MB-SMF acknowledges the notification and will send subsequent signalling message
 * for this Broadcast MBS Session via the AMF2." */
bool smf_mbs_sess_take_amf_change_event(smf_mbs_amf_t *amf, const OpenAPI_operation_event_t *event)
{
    char *instance_id = NULL;

    ogs_assert(event);

    if (!amf || !event->amf_id || !*event->amf_id)
        return false;
    if (amf->takeover && (!amf->nf_instance_id || strcmp(amf->nf_instance_id, event->amf_id))) {
        amf->takeover = false;
        amf->takeover_overtaken = true;
    }
    instance_id = ogs_strdup(event->amf_id);
    ogs_assert(instance_id);
    if (amf->nf_instance_id)
        ogs_free(amf->nf_instance_id);
    amf->nf_instance_id = instance_id;
    /* it may have started after the context was created in the AMF that failed */
    amf->created_at = ogs_time_now();
    /* the AMF set is that of the AMF that took over; an entry that has one keeps it (the AMF is "in the same AMF set") */
    if (!amf->amf_set.known)
        smf_mbs_amf_note_set(amf);
    return true;
}

int smf_mbs_sess_take_ngran_failure_event(smf_mbs_sess_t *mbs_sess, const OpenAPI_ngran_failure_event_t *event,
        smf_mbs_tunnel_changes_t *changes, smf_mbs_ngran_restore_t *restore)
{
    char *ran_id = NULL;
    int removed = 0;

    ogs_assert(mbs_sess);
    ogs_assert(event);
    ogs_assert(restore);

    memset(restore, 0, sizeof(*restore));

    if (!event->ngran_id) {
        /* table 6.5.6.2.9-1: "ngranId | GlobalRanNodeId | M | 1" */
        ogs_error("MBS Broadcast ContextStatusNotify: an NG-RAN event without the NG-RAN ID");
        return 0;
    }
    ran_id = smf_mbs_ran_id_text((OpenAPI_global_ran_node_id_t *)event->ngran_id);

    switch (event->ngran_failure_indication) {
    case OpenAPI_ngran_failure_indication_NG_RAN_RESTART_OR_START:
        /* TS 23.527 V18.6.0 clause 8.3.2.3, step 5: "The MB-SMF modifies the PFCP sessions corresponding to the
         * affected MBS sessions to remove the NG-RAN DL F-TEID for unicast transport over N3mb." and step 6: "The
         * MB-SMF sends Namf_MBSBroadcast_ContextUpdate Request message to the AMF to (re)start the MBS session in
         * the related NG-RAN including the MBS Session Setup or Modification Request Transfer IE and the NG-RAN ID
         * received in the step 3." */
        removed = smf_mbs_sess_take_shared_tunnel(mbs_sess, ran_id, NULL, 0, changes);
        restore->restore = true;
        restore->ran_id = ran_id;
        ran_id = NULL;
        break;

    case OpenAPI_ngran_failure_indication_NG_RAN_FAILURE_WITHOUT_RESTART:
        /* clause 8.3.3, step 5: "The MB-SMF modifies the PFCP sessions corresponding to the affected MBS sessions to
         * remove the NG-RAN DL F-TEID in case NG-RAN failure without restart for unicast transport over N3mb." */
        removed = smf_mbs_sess_take_shared_tunnel(mbs_sess, ran_id, NULL, 0, changes);
        break;

    case OpenAPI_ngran_failure_indication_NG_RAN_REQUIRED_RELEASE:
        /* TS 29.518 V18.14.0 clause 5.6.2.5: "Upon receiving such a notification, per local policies, the MB-SMF
         * may attempt to re-establish the MBS session after some operator configurable time in these NG-RANs by
         * performing the Broadcast MBS session restoration by MB-SMF procedure specified in clause 8.3.2.3 of
         * TS 23.527". */
        restore->restore_later = true;
        restore->ran_id = ran_id;
        ran_id = NULL;
        break;

    default:
        /* NG_RAN_NOT_REACHABLE: no clause of TS 23.527 clause 8 read names an action of the MB-SMF for it */
        ogs_warn("MBS Broadcast ContextStatusNotify: NG-RAN [%s] event [%s]", ran_id,
                OpenAPI_ngran_failure_indication_ToString(event->ngran_failure_indication));
        break;
    }

    if (ran_id)
        ogs_free(ran_id);
    return removed;
}

int smf_mbs_sess_send_ngran_restoration(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, const char *ran_id)
{
    smf_namf_context_update_param_t param;
    const char *ran_ids[1] = { ran_id };

    ogs_assert(mbs_sess);
    ogs_assert(ran_id);

    if (!amf || !amf->mbs_context_ref) {
        ogs_error("MBS session mbsSessionRef[%s]: NG-RAN [%s] cannot be restored, the AMF holds no context of the "
                "session", mbs_sess->mbs_session_ref, ran_id);
        return OGS_ERROR;
    }

    memset(&param, 0, sizeof(param));
    param.amf = amf;
    param.no_n2_info_change_ind = true;
    param.ran_ids = ran_ids;
    param.num_ran_ids = 1;

    ogs_info("MBS session mbsSessionRef[%s]: restoring it in NG-RAN [%s]", mbs_sess->mbs_session_ref, ran_id);

    /* ogs_sbi_xact_add() builds the request before it returns (lib/sbi/context.c), and keeps no pointer to param */
    if (smf_sbi_send_mbs_broadcast_context_update(mbs_sess, &param) != OGS_OK) {
        ogs_error("Failed to send MBS Broadcast ContextUpdate to restore an NG-RAN");
        return OGS_ERROR;
    }
    return OGS_OK;
}

static void restoration_remove(smf_mbs_ngran_restoration_t *restoration)
{
    ogs_list_remove(&pending_restorations, restoration);
    if (restoration->timer)
        ogs_timer_delete(restoration->timer);
    if (restoration->ran_id)
        ogs_free(restoration->ran_id);
    ogs_free(restoration);
}

/* the timer thread: the work is done by the SMF's own thread */
static void restoration_timeout(void *data)
{
    smf_event_t *e = smf_event_new(SMF_EVT_MBS_NGRAN_RESTORE);

    ogs_assert(e);
    e->mbs_ngran_restoration = data;
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed in the restoration of an NG-RAN");
        ogs_event_free(e);
    }
}

int smf_mbs_sess_schedule_ngran_restoration(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, const char *ran_id)
{
    smf_mbs_ngran_restoration_t *restoration = NULL;
    int seconds = 0;

    ogs_assert(mbs_sess);
    ogs_assert(amf);
    ogs_assert(ran_id);

    if (!smf_mbs_ngran_restore_delay(&seconds)) {
        ogs_info("MBS session mbsSessionRef[%s]: NG-RAN [%s] required the release; no smf.ngranRestoreDelay is "
                "configured, so the session is not restored there", mbs_sess->mbs_session_ref, ran_id);
        return 0;
    }

    ogs_list_for_each(&pending_restorations, restoration)
        if (restoration->mbs_sess_id == mbs_sess->id && restoration->amf_id == amf->id &&
                strcmp(restoration->ran_id, ran_id) == 0)
            return 0;

    restoration = ogs_calloc(1, sizeof(*restoration));
    ogs_assert(restoration);
    restoration->mbs_sess_id = mbs_sess->id;
    restoration->amf_id = amf->id;
    restoration->ran_id = ogs_strdup(ran_id);
    ogs_assert(restoration->ran_id);
    restoration->timer = ogs_timer_add(ogs_app()->timer_mgr, restoration_timeout, restoration);
    ogs_assert(restoration->timer);
    ogs_list_add(&pending_restorations, restoration);
    ogs_timer_start(restoration->timer, ogs_time_from_sec(seconds));

    ogs_info("MBS session mbsSessionRef[%s]: NG-RAN [%s] required the release; restoring it in %d s",
            mbs_sess->mbs_session_ref, ran_id, seconds);
    return 1;
}

void smf_mbs_ngran_restoration_expired(smf_mbs_ngran_restoration_t *restoration)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_amf_t *amf = NULL;

    ogs_assert(restoration);

    mbs_sess = smf_mbs_sess_find_by_id(restoration->mbs_sess_id);
    if (!mbs_sess) {
        ogs_info("Restoration of NG-RAN [%s]: the MBS session is gone", restoration->ran_id);
    } else if (mbs_sess->release_triggered) {
        ogs_info("Restoration of NG-RAN [%s]: the MBS session mbsSessionRef[%s] is being released",
                restoration->ran_id, mbs_sess->mbs_session_ref);
    } else {
        amf = smf_mbs_sess_amf_find(mbs_sess, restoration->amf_id);
        if (amf)
            smf_mbs_sess_send_ngran_restoration(mbs_sess, amf, restoration->ran_id);
        else
            ogs_info("Restoration of NG-RAN [%s]: the AMF of the MBS session mbsSessionRef[%s] is gone",
                    restoration->ran_id, mbs_sess->mbs_session_ref);
    }

    restoration_remove(restoration);
}

int smf_mbs_ngran_restorations_pending(void)
{
    return ogs_list_count(&pending_restorations);
}

smf_mbs_ngran_restoration_t *smf_mbs_ngran_restoration_first(void)
{
    return ogs_list_first(&pending_restorations);
}

void smf_mbs_ngran_restoration_remove_all(void)
{
    smf_mbs_ngran_restoration_t *restoration = NULL, *next = NULL;

    ogs_list_for_each_safe(&pending_restorations, next, restoration)
        restoration_remove(restoration);
}

bool smf_mbs_decode_remote_gtp_u_peer(const uint8_t *data, int len, ogs_ip_t *peer)
{
    int offset = 1;
    bool v6, v4;

    ogs_assert(peer);
    memset(peer, 0, sizeof(*peer));

    if (!data || len < 1)
        return false;
    v6 = data[0] & 0x01;
    v4 = data[0] & 0x02;
    if (v4) {
        if (len < offset + OGS_IPV4_LEN)
            return false;
        peer->ipv4 = 1;
        memcpy(&peer->addr, data + offset, OGS_IPV4_LEN);
        offset += OGS_IPV4_LEN;
    }
    if (v6) {
        if (len < offset + OGS_IPV6_LEN)
            return false;
        peer->ipv6 = 1;
        memcpy(peer->addr6, data + offset, OGS_IPV6_LEN);
    }
    if (!peer->ipv4 && !peer->ipv6)
        return false;
    peer->len = (peer->ipv4 ? OGS_IPV4_LEN : 0) + (peer->ipv6 ? OGS_IPV6_LEN : 0);
    return true;
}

bool smf_mbs_node_has_sessions(ogs_pfcp_node_t *node)
{
    smf_mbs_upf_t *upf = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(node);

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess)
        ogs_list_for_each(&mbs_sess->upf_list, upf)
            if (upf->pfcp_node == node)
                return true;
    return false;
}

/* The nodes whose N3mb or N19mb DL tunnel is hit by a failure */
typedef struct hit_node_s {
    char *ran_id;
    uint32_t amf_id;
    bool n19mb;
} hit_node_t;

static int hit_nodes(const smf_mbs_upf_t *upf, const ogs_ip_t *peer, const uint32_t *teid, hit_node_t *nodes);
static void hit_nodes_free(hit_node_t *nodes, int count);
static int remove_tunnels(smf_mbs_sess_t *mbs_sess, const hit_node_t *nodes, int count);
static int update_broadcast_nodes(smf_mbs_sess_t *mbs_sess, const hit_node_t *nodes, int count, bool n3mb_path_failure);
static int report_multicast_path_failure(const smf_mbs_upf_t *upf, const ogs_ip_t *peer);
static bool same_address(const ogs_ip_t *a, const ogs_ip_t *b);

int smf_mbs_node_report_path_failure(ogs_pfcp_node_t *node, const ogs_ip_t *peer)
{
    smf_mbs_sess_t *mbs_sess = NULL, *next = NULL;
    int sent = 0;

    ogs_assert(node);
    ogs_assert(peer);

    ogs_list_for_each_safe(&smf_self()->smf_mbs_sess_list, next, mbs_sess) {
        smf_mbs_upf_t *upf = smf_mbs_sess_upf_of_node(mbs_sess, node);
        hit_node_t nodes[SMF_MBS_MAX_TUNNEL_CHANGES];
        int count;

        if (!upf || mbs_sess->release_triggered)
            continue;
        if (mbs_sess->service_type && strcmp(mbs_sess->service_type, "MULTICAST") == 0) {
            sent += report_multicast_path_failure(upf, peer);
            continue;
        }
        count = hit_nodes(upf, peer, NULL, nodes);
        sent += update_broadcast_nodes(mbs_sess, nodes, count, true);
        hit_nodes_free(nodes, count);
    }

    return sent;
}

int smf_mbs_upf_take_error_indication(smf_mbs_upf_t *upf, const ogs_ip_t *addr, uint32_t teid)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    hit_node_t nodes[SMF_MBS_MAX_TUNNEL_CHANGES];
    int count, i, num_of_ran = 0;

    ogs_assert(upf);
    mbs_sess = upf->mbs_sess;
    ogs_assert(addr);

    count = hit_nodes(upf, addr, &teid, nodes);
    if (!count)
        return 0;

    ogs_warn("MBS session mbsSessionRef[%s]: GTP-U Error Indication from [%s]%s, which has no DL tunnel TEID[0x%x] any more",
            mbs_sess->mbs_session_ref, nodes[0].ran_id, count > 1 ? " and others" : "", teid);
    remove_tunnels(mbs_sess, nodes, count);
    smf_mbs_n19mb_lost(mbs_sess, addr, teid);

    if (ogs_strcasecmp(mbs_sess->service_type, "BROADCAST") == 0) {
        /* TS 23.527 V19.5.0 clause 8.3.2.3: "The MB-SMF sends Namf_MBSBroadcast_ContextUpdate Request message to the AMF to
         * (re)start the MBS session in the related NG-RAN including the MBS Session Setup or Modification Request Transfer
         * IE and the NG-RAN ID received in the step 3." */
        update_broadcast_nodes(mbs_sess, nodes, count, false);
    } else {
        for (i = 0; i < count; i++)
            if (!nodes[i].n19mb)
                num_of_ran++;
        /* TS 23.527 V19.5.0 clause 8.4.1.2: "When using unicast transport over N3mb, the MB-SMF may determine that a NG-RAN
         * node has failed or restarted as specified in clause 8.3.4. In this case, the MB-SMF shall remove this NG RAN node
         * from its MBS session context." */
        /* [Implementation-defined] Jaime (UPV): Several NG-RAN nodes with the same tunnel share the user plane entity that
         * restarted: they did not, and stay in the context */
        for (i = 0; i < count && num_of_ran == 1; i++)
            if (!nodes[i].n19mb)
                smf_mbs_sess_shared_node_remove_ran(mbs_sess, nodes[i].ran_id);
    }

    hit_nodes_free(nodes, count);
    return count;
}

/* TS 23.527 V19.5.0 clause 8.3.4: "The MB-SMF sends PFCP Session Modification Request message to request the MB-UPF
 * to remove DL-FTEID allocated by the failed NG-RAN", and clause 8.6: the MB-SMF "sends a
 * Namf_MBSCommunication_N2MessageTransfer Request including the MBS Session ID, the Area Session ID (for a location dependent
 * multicast MBS session), the NG-RAN ID of the NG-RAN affected by the N3mb path failure and a Multicast Session Update Request
 * Transfer including an N3mb path failure indication." The node gives another tunnel with a Distribution Setup.
 * Returns 1 if the MB-UPF is told, 0 if not. */
static int report_multicast_path_failure(const smf_mbs_upf_t *upf, const ogs_ip_t *peer)
{
    smf_mbs_sess_t *mbs_sess = upf->mbs_sess;
    hit_node_t nodes[SMF_MBS_MAX_TUNNEL_CHANGES], n3mb[SMF_MBS_MAX_TUNNEL_CHANGES];
    int count = hit_nodes(upf, peer, NULL, nodes), num_of_n3mb = 0, i, sent;

    for (i = 0; i < count; i++) {
        /* [Implementation-defined] Jaime (UPV): No clause is about a failure of an N19mb path: its tunnel stays, and carries
         * the data again once the path is back */
        if (nodes[i].n19mb)
            ogs_warn("MBS session mbsSessionRef[%s]: N19mb path failure towards [%s]", mbs_sess->mbs_session_ref,
                    nodes[i].ran_id);
        else
            n3mb[num_of_n3mb++] = nodes[i];
    }
    sent = remove_tunnels(mbs_sess, n3mb, num_of_n3mb);

    for (i = 0; i < num_of_n3mb; i++) {
        smf_mbs_shared_node_t *shared = NULL;

        ogs_warn("MBS session mbsSessionRef[%s]: N3mb path failure towards NG-RAN [%s], whose DL tunnel is removed",
                mbs_sess->mbs_session_ref, n3mb[i].ran_id);
        ogs_list_for_each(&mbs_sess->shared_node_list, shared)
            if (strcmp(shared->ran_id, n3mb[i].ran_id) == 0) {
                smf_sbi_send_mbs_multicast_n3mb_path_failure(mbs_sess, shared);
                break;
            }
    }
    hit_nodes_free(nodes, count);
    return sent;
}

/* The nodes with a DL tunnel of the MB-UPF at \p peer, with the TEID \p teid if it is given. Returns how many. */
static int hit_nodes(const smf_mbs_upf_t *upf, const ogs_ip_t *peer, const uint32_t *teid, hit_node_t *nodes)
{
    smf_mbs_sess_t *mbs_sess = upf->mbs_sess;
    smf_mbs_dl_tunnel_t *tunnel = NULL;
    int count = 0;

    ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel) {
        if (tunnel->upf != upf || !same_address(peer, &tunnel->addr) || (teid && tunnel->teid != *teid))
            continue;
        if (count == SMF_MBS_MAX_TUNNEL_CHANGES) {
            ogs_error("MBS session mbsSessionRef[%s]: more than %d nodes have a DL tunnel at the same user plane entity",
                    mbs_sess->mbs_session_ref, count);
            break;
        }
        nodes[count].ran_id = ogs_strdup(tunnel->ran_id);
        ogs_assert(nodes[count].ran_id);
        nodes[count].amf_id = tunnel->amf_id;
        nodes[count].n19mb = tunnel->n19mb;
        count++;
    }
    return count;
}

static bool same_address(const ogs_ip_t *a, const ogs_ip_t *b)
{
    return (a->ipv4 && b->ipv4 && a->addr == b->addr) ||
        (a->ipv6 && b->ipv6 && memcmp(a->addr6, b->addr6, OGS_IPV6_LEN) == 0);
}

static void hit_nodes_free(hit_node_t *nodes, int count)
{
    int i;

    for (i = 0; i < count; i++)
        ogs_free(nodes[i].ran_id);
}

/* Returns 1 if a request was sent to the MB-UPF, 0 if not */
static int remove_tunnels(smf_mbs_sess_t *mbs_sess, const hit_node_t *nodes, int count)
{
    smf_mbs_tunnel_changes_t changes;
    int i;

    memset(&changes, 0, sizeof(changes));
    for (i = 0; i < count; i++)
        smf_mbs_sess_take_shared_tunnel(mbs_sess, nodes[i].ran_id, NULL, 0, &changes);
    if (!changes.count)
        return 0;
    return smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes) < changes.count ? 1 : 0;
}

/* One Namf_MBSBroadcast_ContextUpdate to each AMF that gave a tunnel of \p nodes, with the NG-RAN IDs. Returns how many. */
static int update_broadcast_nodes(smf_mbs_sess_t *mbs_sess, const hit_node_t *nodes, int count, bool n3mb_path_failure)
{
    smf_mbs_amf_t *amf = NULL, *next = NULL;
    int sent = 0, named = 0, i;

    ogs_list_for_each_safe(&mbs_sess->amf_list, next, amf) {
        smf_namf_context_update_param_t param;
        const char *ran_ids[SMF_MBS_MAX_TUNNEL_CHANGES];

        if (!amf->mbs_context_ref)
            continue;
        memset(&param, 0, sizeof(param));
        for (i = 0; i < count; i++)
            if (nodes[i].amf_id == amf->id)
                ran_ids[param.num_ran_ids++] = nodes[i].ran_id;
        if (!param.num_ran_ids)
            continue;
        named += param.num_ran_ids;
        param.amf = amf;
        /* the AMF modifies the session in the node with it, and sets it up without it */
        param.no_n2_info_change_ind = !n3mb_path_failure;
        param.n2_info_changed = n3mb_path_failure;
        param.ran_ids = ran_ids;
        param.n3mb_path_failure = n3mb_path_failure;

        ogs_warn("MBS session mbsSessionRef[%s]: %s NG-RAN [%s]%s", mbs_sess->mbs_session_ref,
                n3mb_path_failure ? "N3mb path failure towards" : "restoring it in", ran_ids[0],
                param.num_ran_ids > 1 ? " and others" : "");
        if (context_update_sender(mbs_sess, &param) == OGS_OK)
            sent++;
        else
            ogs_error("Failed to send MBS Broadcast ContextUpdate for a failure of the N3mb delivery");
    }
    if (named < count)
        ogs_error("MBS session mbsSessionRef[%s]: %d NG-RAN nodes lost the N3mb delivery, but the AMF that gave their tunnel "
                "holds no context of the session", mbs_sess->mbs_session_ref, count - named);
    return sent;
}

void smf_mbs_sess_release_lost(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    if (mbs_sess->release_triggered)
        return;     /* an explicit release is already in flight */
    mbs_sess->release_triggered = true;

    ogs_error("MBS Session mbsSessionRef[%s] lost at the MB-UPF -- releasing the SMF-side state so its TMGI/SSM can "
            "be reused", mbs_sess->mbs_session_ref);

    /* TS 29.532 V18.6.0 cl. 5.3.2.8.1: "the new broadcast delivery status (e.g. the MBS session has been STARTED or
     * TERMINATED)" */
    if (ogs_strcasecmp(mbs_sess->service_type, "BROADCAST") == 0)
        smf_mbs_sess_report_broadcast_delivery_status(mbs_sess, OpenAPI_broadcast_delivery_status_TERMINATED);

    smf_mbs_remove_joined_ues(mbs_sess);
    smf_sbi_send_mbs_broadcast_context_delete_all(mbs_sess);
    smf_nmbsmf_mbs_session_release_n4mb(mbs_sess);
}

int smf_mbs_sess_restore_n4mb(smf_mbs_upf_t *upf)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(upf);
    mbs_sess = upf->mbs_sess;
    ogs_assert(upf->pfcp_node);

    /* a new PFCP session at the MB-UPF: the request goes with SEID 0 (TS 29.244 V18.10.0 clause 7.2.2.4.2) */
    upf->restoring = true;
    upf->upf_n4mb_seid = 0;
    smf_mbs_chf_session_event(mbs_sess, SMF_MBS_CHF_TRIGGER_UPF_RELEASED);
    ogs_info("MBS Session mbsSessionRef[%s]: restoring its PFCP session at the MB-UPF", mbs_sess->mbs_session_ref);

    if (smf_5gc_pfcp_n4mb_send_session_establishment_request(upf, 0, NULL) != OGS_OK) {
        upf->restoring = false;
        return OGS_ERROR;
    }
    smf_nmbsmf_mbs_upf_established_again(upf);
    return OGS_OK;
}

bool smf_mbs_sess_restoration_response(smf_mbs_upf_t *upf, uint8_t cause)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    bool relocating = false;

    ogs_assert(upf);
    mbs_sess = upf->mbs_sess;

    relocating = upf->relocating;
    upf->restoring = false;
    upf->relocating = false;

    if (cause == OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        ogs_info("MBS Session mbsSessionRef[%s] restored at the MB-UPF", mbs_sess->mbs_session_ref);
        smf_mbs_chf_session_event(mbs_sess, SMF_MBS_CHF_TRIGGER_UPF_ESTABLISHED);
        return true;
    }

    /* TS 23.527 V19.5.0 clause 8.2.2: with this cause "The MB-SMF may then proceed as specified for the restoration procedure
     * for MB-UPF failure without restart, but possibly using the same or a different MB-UPF." */
    if (cause == OGS_PFCP_CAUSE_RESTORATION_FAILURE_RESOURCE_NOT_AVAILABLE && !relocating) {
        int rv;

        ogs_warn("MBS Session mbsSessionRef[%s]: the MB-UPF cannot restore it, the requested resource is not available",
                mbs_sess->mbs_session_ref);
        rv = smf_mbs_upf_replace(upf);
        if (rv == OGS_RETRY)
            rv = smf_mbs_sess_relocate_n4mb(upf, upf->pfcp_node);
        if (rv == OGS_OK)
            return false;
    } else
        ogs_error("MBS Session mbsSessionRef[%s]: restoration at the MB-UPF refused, cause [%d]",
                mbs_sess->mbs_session_ref, cause);

    smf_mbs_sess_release_lost(mbs_sess);
    return false;
}

int smf_mbs_sess_relocate_n4mb(smf_mbs_upf_t *upf, ogs_pfcp_node_t *alternative)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(upf);
    mbs_sess = upf->mbs_sess;
    ogs_assert(alternative);

    /* "the MB-SMF shall request the alternative MB-UPF to allocate a new N3mb and/or N19mb LL SSM address and C-TEID,
     * if multicast transport is used over N3mb and/or N19mb" (cl. 8.2.3): what the failed MB-UPF gave is forgotten */
    memset(&upf->ll_ssm, 0, sizeof(upf->ll_ssm));
    upf->c_teid = 0;
    upf->upf_n4mb_seid = 0;
    smf_mbs_chf_session_event(mbs_sess, SMF_MBS_CHF_TRIGGER_UPF_RELEASED);
    smf_mbs_upf_set_node(upf, alternative);
    upf->relocating = true;

    ogs_info("MBS Session mbsSessionRef[%s]: establishing its PFCP session at an alternative MB-UPF",
            mbs_sess->mbs_session_ref);
    if (smf_5gc_pfcp_n4mb_send_session_establishment_request(upf, 0, NULL) != OGS_OK) {
        upf->relocating = false;
        return OGS_ERROR;
    }
    smf_nmbsmf_mbs_upf_established_again(upf);
    return OGS_OK;
}

int smf_mbs_node_failed(ogs_pfcp_node_t *failed)
{
    smf_mbs_sess_t *mbs_sess = NULL, *next = NULL;
    int rv, sent = 0;

    ogs_assert(failed);

    ogs_list_for_each_safe(&smf_self()->smf_mbs_sess_list, next, mbs_sess) {
        smf_mbs_upf_t *upf = smf_mbs_sess_upf_of_node(mbs_sess, failed);

        /* without a UP F-SEID the Create or the restoration of the session is under way: it ends with the answer to its
         * N4mb Session Establishment Request, or for want of one */
        if (!upf || mbs_sess->release_triggered || !upf->upf_n4mb_seid || upf->added)
            continue;

        rv = smf_mbs_upf_replace(upf);
        if (rv == OGS_RETRY) {
            ogs_warn("MBS Session mbsSessionRef[%s]: its MB-UPF failed and there is no alternative MB-UPF",
                    mbs_sess->mbs_session_ref);
            continue;
        }
        if (rv == OGS_OK)
            sent++;
        else
            smf_mbs_sess_release_lost(mbs_sess);
    }

    return sent;
}
