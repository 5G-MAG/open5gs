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
#include "sbi-path.h"
#include "iptv.h"
#include "iptv-sbi.h"
#include "nudr-build.h"
#include "nudr-handler.h"

typedef enum {
    EX_SUBSCRIBE = 1,       /* the subscription to the changes, asked again after a failure */
    EX_REFRESH,             /* the configurations of one session, fetched again */
} ex_kind_e;

typedef enum {
    STEP_NONE = 0,
    STEP_SUBSCRIBE,
    STEP_QUERY,
} step_e;

typedef struct iptv_ex_s {
    ogs_lnode_t lnode;
    ogs_sbi_object_t sbi;
    ogs_pool_id_t id;
    ex_kind_e kind;
    ogs_pool_id_t sess_id;      /* the session of a refresh */
    int failures;               /* the fetches of a refresh that failed */
    ogs_timer_t *timer;         /* the wait before the next attempt */
} iptv_ex_t;

static OGS_POOL(ex_pool, iptv_ex_t);
static OGS_LIST(ex_list);

void pcf_iptv_sbi_init(void)
{
    ogs_pool_init(&ex_pool, ogs_app()->pool.sess);
    ogs_list_init(&ex_list);
}

static void ex_free(iptv_ex_t *ex);

void pcf_iptv_sbi_final(void)
{
    iptv_ex_t *ex, *next;

    ogs_list_for_each_safe(&ex_list, next, ex)
        ex_free(ex);
    ogs_pool_final(&ex_pool);
}

static iptv_ex_t *ex_find(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&ex_pool, id);
}

static iptv_ex_t *ex_new(ex_kind_e kind, ogs_pool_id_t sess_id)
{
    iptv_ex_t *ex = NULL;

    ogs_pool_id_calloc(&ex_pool, &ex);
    if (!ex) {
        ogs_error("IPTV exchange pool is exhausted");
        return NULL;
    }
    ex->sbi.type = PCF_IPTV_SBI_OBJ_TYPE;
    ex->kind = kind;
    ex->sess_id = sess_id;
    ogs_list_add(&ex_list, ex);
    return ex;
}

static void ex_free(iptv_ex_t *ex)
{
    ogs_list_remove(&ex_list, ex);
    ogs_sbi_xact_remove_all(&ex->sbi);
    ogs_sbi_object_free(&ex->sbi);
    if (ex->timer)
        ogs_timer_delete(ex->timer);
    ogs_pool_id_free(&ex_pool, ex);
}

static iptv_ex_t *ex_of_kind(ex_kind_e kind, ogs_pool_id_t sess_id)
{
    iptv_ex_t *ex = NULL;

    ogs_list_for_each(&ex_list, ex)
        if (ex->kind == kind && (kind != EX_REFRESH || ex->sess_id == sess_id))
            return ex;
    return NULL;
}

/* The wait before the next attempt of an exchange; its end is the event PCF_EVT_IPTV_RETRY */
static void timer_cb(void *data)
{
    pcf_event_t *e = pcf_event_new(PCF_EVT_IPTV_RETRY);

    ogs_assert(e);
    /* the timer's data names the exchange, never a pointer */
    e->h.sbi.data = data;
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed for the new attempt of an IPTV exchange");
        ogs_event_free(e);
    }
}

static void ex_wait(iptv_ex_t *ex, int seconds)
{
    if (!ex->timer)
        ex->timer = ogs_timer_add(ogs_app()->timer_mgr, timer_cb, OGS_UINT_TO_POINTER(ex->id));
    if (!ex->timer) {
        ogs_error("The wait of an IPTV exchange cannot be started");
        ex_free(ex);
        return;
    }
    ogs_timer_start(ex->timer, ogs_time_from_sec(seconds));
}

/* The requests: those of the establishment, for the session of the exchange */

static ogs_sbi_request_t *build_subscribe(iptv_ex_t *ex, void *data)
{
    return pcf_nudr_dr_build_subscribe_iptv_config(NULL, NULL);
}

static ogs_sbi_request_t *build_query(iptv_ex_t *ex, void *data)
{
    pcf_sess_t *sess = pcf_sess_find_by_id(ex->sess_id);

    if (!sess)
        return NULL;
    return pcf_nudr_dr_build_query_iptv_config(sess, data);
}

static bool ex_send(iptv_ex_t *ex, step_e step, ogs_sbi_request_t *(*build)(iptv_ex_t *ex, void *data), void *data)
{
    ogs_sbi_xact_t *xact;

    xact = ogs_sbi_xact_add(ex->id, &ex->sbi, OpenAPI_service_name_nudr_dr, NULL, (ogs_sbi_build_f)build, ex, data);
    if (!xact) {
        ogs_error("the request to the UDR could not be built");
        return false;
    }
    xact->state = step;
    if (ogs_sbi_discover_and_send(xact) != OGS_OK) {
        ogs_error("the request to the UDR could not be sent");
        ogs_sbi_xact_remove(xact);
        return false;
    }
    return true;
}

/* A session of the IPTV service exists: the subscription is of use */
static bool any_session_wants(void)
{
    pcf_ue_sm_t *pcf_ue_sm = NULL;
    pcf_sess_t *sess = NULL;

    ogs_list_for_each(&pcf_self()->pcf_ue_sm_list, pcf_ue_sm)
        ogs_list_for_each(&pcf_ue_sm->sess_list, sess)
            if (pcf_iptv_is_wanted(sess))
                return true;
    return false;
}

/* ---- the subscription, asked again --------------------------------------------------------------------------------------- */

static void refresh_all(void);

/*
 * Why: a subscription that the UDR did not create is asked for again after a wait that grows, as long as a session of the IPTV service
 * exists; with the subscription the changes reach the PCF, and the sessions that were fetched without it are fetched again.
 * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.6.1.
 */
static void subscribe_failed(iptv_ex_t *ex)
{
    pcf_iptv_subs_failed();
    if (!any_session_wants()) {
        ex_free(ex);
        return;
    }
    ogs_warn("The UDR has no subscription to the IPTV configurations; the PCF asks again in [%d] seconds", pcf_iptv_subs_retry_delay());
    ex_wait(ex, pcf_iptv_subs_retry_delay());
}

static void subscribe_send(iptv_ex_t *ex)
{
    if (pcf_iptv_subs_is_active()) {
        ex_free(ex);
        return;
    }
    if (!pcf_iptv_subs_begin()) {
        /* an association asked the UDR a moment ago: its answer comes, or the PCF looks again after the wait */
        ex_wait(ex, pcf_iptv_subs_retry_delay());
        return;
    }
    if (!ex_send(ex, STEP_SUBSCRIBE, build_subscribe, NULL))
        subscribe_failed(ex);
}

void pcf_iptv_sbi_subs_failed(void)
{
    iptv_ex_t *ex = ex_of_kind(EX_SUBSCRIBE, OGS_INVALID_POOL_ID);

    if (!any_session_wants())
        return;
    if (!ex)
        ex = ex_new(EX_SUBSCRIBE, OGS_INVALID_POOL_ID);
    if (ex)
        ex_wait(ex, pcf_iptv_subs_retry_delay());
}

void pcf_iptv_sbi_subs_done(void)
{
    iptv_ex_t *ex = ex_of_kind(EX_SUBSCRIBE, OGS_INVALID_POOL_ID);

    if (ex)
        ex_free(ex);
    refresh_all();
}

/* ---- the configurations of a session, fetched again ---------------------------------------------------------------------- */

static void refresh_next(iptv_ex_t *ex);

/* The fetch is over: what it returned replaces what the session keeps, and the SMF is told of the rules that changed */
static void refresh_finish(iptv_ex_t *ex, pcf_sess_t *sess, bool fetched)
{
    pcf_iptv_rules_t old;

    if (pcf_iptv_sess_refresh_end(sess, fetched, &old)) {
        pcf_nudr_dr_send_iptv_change(sess, &old);
        pcf_iptv_rules_clear(&old);
    }
    if (fetched) {
        ex_free(ex);
        return;
    }
    ex->failures++;
    if (ex->failures >= PCF_IPTV_REFRESH_TRIES) {
        ogs_warn("The IPTV configurations of the session [%d] could not be fetched again; its rules stay as they are", sess->psi);
        ex_free(ex);
        return;
    }
    ex_wait(ex, PCF_IPTV_SUBS_RETRY_FIRST_SECONDS << (ex->failures - 1));
}

static void refresh_next(iptv_ex_t *ex)
{
    pcf_sess_t *sess = pcf_sess_find_by_id(ex->sess_id);
    pcf_iptv_query_e query;

    if (!sess) {
        ex_free(ex);
        return;
    }
    query = pcf_iptv_sess_next_query(sess);
    if (query == PCF_IPTV_QUERY_NONE) {
        refresh_finish(ex, sess, true);
        return;
    }
    if (!ex_send(ex, STEP_QUERY, build_query, (void *)(intptr_t)query))
        refresh_finish(ex, sess, false);
}

static void refresh_start(pcf_sess_t *sess)
{
    iptv_ex_t *ex = ex_new(EX_REFRESH, sess->id);

    if (!ex)
        return;
    pcf_iptv_sess_refresh_begin(sess);
    refresh_next(ex);
}

static void refresh_all(void)
{
    pcf_ue_sm_t *pcf_ue_sm = NULL;
    pcf_sess_t *sess = NULL;

    ogs_list_for_each(&pcf_self()->pcf_ue_sm_list, pcf_ue_sm)
        ogs_list_for_each(&pcf_ue_sm->sess_list, sess)
            if (pcf_iptv_sess_needs_refresh(sess) && !ex_of_kind(EX_REFRESH, sess->id))
                refresh_start(sess);
}

/* ---- the events ---------------------------------------------------------------------------------------------------------- */

/* The UDR did not answer (no instance, an error, no answer in time): the step failed */
static void ex_failed(iptv_ex_t *ex, int step)
{
    if (step == STEP_SUBSCRIBE) {
        subscribe_failed(ex);
    } else {
        pcf_sess_t *sess = pcf_sess_find_by_id(ex->sess_id);

        if (sess)
            refresh_finish(ex, sess, false);
        else
            ex_free(ex);
    }
}

void pcf_iptv_ex_handle_response(ogs_sbi_xact_t *xact, ogs_sbi_message_t *recvmsg)
{
    iptv_ex_t *ex;
    int step;

    ogs_assert(xact);
    ogs_assert(recvmsg);
    ex = ex_find(xact->sbi_object_id);
    step = xact->state;
    ogs_sbi_xact_remove(xact);
    if (!ex) {
        ogs_error("The IPTV exchange has already been removed");
        return;
    }

    if (step == STEP_SUBSCRIBE) {
        if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_CREATED && recvmsg->http.location) {
            pcf_iptv_subs_done(recvmsg->http.location);
            pcf_iptv_sbi_subs_done();
        } else {
            ogs_warn("The UDR did not create the subscription to the IPTV configurations [%d]", recvmsg->res_status);
            subscribe_failed(ex);
        }
        return;
    }

    if (step == STEP_QUERY) {
        pcf_sess_t *sess = pcf_sess_find_by_id(ex->sess_id);

        if (!sess) {
            ex_free(ex);
            return;
        }
        if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_OK && recvmsg->IptvConfigDataList) {
            pcf_iptv_sess_add_configs(sess, recvmsg->IptvConfigDataList);
        } else if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_NOT_FOUND) {
            /* the UDR holds no data when it answers 404, and any other answer is no answer: the rules stay as they are */
            ogs_warn("[%d] The query of the IPTV configurations was answered with [%d]", sess->psi, recvmsg->res_status);
            refresh_finish(ex, sess, false);
            return;
        }
        refresh_next(ex);
        return;
    }
    ogs_assert_if_reached();
}

void pcf_iptv_ex_handle_discovered(ogs_sbi_xact_t *xact, bool found)
{
    iptv_ex_t *ex;
    int step;

    ogs_assert(xact);
    if (found)
        return;
    ex = ex_find(xact->sbi_object_id);
    step = xact->state;
    ogs_sbi_xact_remove(xact);
    if (ex) {
        ogs_warn("No UDR for the IPTV configurations");
        ex_failed(ex, step);
    }
}

void pcf_iptv_ex_handle_timeout(ogs_sbi_xact_t *xact)
{
    iptv_ex_t *ex;
    int step;

    ogs_assert(xact);
    ex = ex_find(xact->sbi_object_id);
    step = xact->state;
    ogs_sbi_xact_remove(xact);
    if (ex) {
        ogs_warn("The UDR did not answer in time about the IPTV configurations");
        ex_failed(ex, step);
    }
}

void pcf_iptv_ex_handle_retry(ogs_pool_id_t ex_id)
{
    iptv_ex_t *ex = ex_find(ex_id);
    pcf_sess_t *sess = NULL;

    if (!ex)
        return;
    if (ex->kind == EX_SUBSCRIBE) {
        if (!any_session_wants()) {
            ex_free(ex);
            return;
        }
        subscribe_send(ex);
        return;
    }
    sess = pcf_sess_find_by_id(ex->sess_id);
    if (!sess || !pcf_iptv_sess_needs_refresh(sess)) {
        ex_free(ex);
        return;
    }
    pcf_iptv_sess_refresh_begin(sess);
    refresh_next(ex);
}
