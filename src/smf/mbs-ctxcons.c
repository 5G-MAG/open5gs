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

#include "mbs-ctxcons.h"
#include "mbs-aoi.h"
#include "event.h"
#include "gsm-build.h"
#include "mbs-nas.h"
#include "mbs-n19mb.h"
#include "mbs-indiv.h"
#include "mbs-join.h"
#include "mbs-security.h"
#include "mbs-update.h"
#include "mbs-removal.h"
#include "namf-build.h"
#include "nas-path.h"
#include "sbi-path.h"

static OGS_POOL(cons_pool, smf_mbs_ctx_cons_t);
static ogs_list_t cons_list;

void smf_mbs_ctx_cons_init(void)
{
    ogs_pool_init(&cons_pool, ogs_global_conf()->max.mbs.mbs_sessions);
    ogs_list_init(&cons_list);
}

void smf_mbs_ctx_cons_final(void)
{
    smf_mbs_ctx_cons_t *cons = NULL;

    /* a context takes the contexts of its areas with it */
    while ((cons = ogs_list_first(&cons_list)) != NULL) {
        cons->released = true;      /* the SMF ends: nothing is told to the MB-SMF */
        smf_mbs_ctx_cons_remove(cons);
    }
    ogs_pool_final(&cons_pool);
}

smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&cons_pool, id);
}

smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_find_by_key(const char *key)
{
    smf_mbs_ctx_cons_t *cons = NULL;

    if (!key)
        return NULL;
    ogs_list_for_each(&cons_list, cons)
        if (cons->key && strcmp(cons->key, key) == 0)
            return cons;
    return NULL;
}

smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_find_by_tmgi(const ogs_tmgi_t *tmgi)
{
    smf_mbs_ctx_cons_t *cons = NULL;

    if (!tmgi || !tmgi->mbs_service_id)
        return NULL;
    ogs_list_for_each(&cons_list, cons)
        if (!cons->parent_id && ogs_strcasecmp(cons->tmgi.mbs_service_id, tmgi->mbs_service_id) == 0 &&
                memcmp(&cons->tmgi.plmn_id, &tmgi->plmn_id, OGS_PLMN_ID_LEN) == 0)
            return cons;
    return NULL;
}

bool smf_mbs_ctx_cons_is_ready(const smf_mbs_ctx_cons_t *cons)
{
    return cons && cons->state == SMF_MBS_CONS_READY;
}

/* The timer: a context that is being got is given up when nothing came in the time an SBI request is waited for, and a context
 * that failed is forgotten after the same time. The time is that of the SBI client wait. */

static void timer_expired(void *data)
{
    smf_event_t *e = smf_event_new(SMF_EVT_MBS_CONS_TIMEOUT);

    ogs_assert(e);
    e->mbs_sess_id = (ogs_pool_id_t)((uintptr_t)data & 0xffffffffu);
    e->h.sbi.state = (int)((uintptr_t)data >> 32);
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed for the timeout of an MBS context subscription");
        ogs_event_free(e);
    }
}

static void timer_start_for(smf_mbs_ctx_cons_t *cons, ogs_time_t wait)
{
    if (!cons->timer) {
        cons->timer = ogs_timer_add(ogs_app()->timer_mgr, timer_expired, NULL);
        ogs_assert(cons->timer);
    }
    cons->serial++;
    cons->timer->data = (void *)(((uintptr_t)cons->serial << 32) | cons->id);
    ogs_timer_start(cons->timer, wait);
}

static void timer_start(smf_mbs_ctx_cons_t *cons)
{
    timer_start_for(cons, ogs_local_conf()->time.message.sbi.client_wait_duration);
}

static void timer_stop(smf_mbs_ctx_cons_t *cons)
{
    if (cons->timer)
        ogs_timer_stop(cons->timer);
    cons->serial++;
}

static void flow_list_clear(ogs_list_t *list)
{
    smf_mbs_cons_flow_t *flow = NULL, *next = NULL;

    ogs_list_for_each_safe(list, next, flow) {
        ogs_list_remove(list, flow);
        ogs_free(flow);
    }
}

/*
 * The stand-in session of the context (cons->stand_in): what the 5GC Individual MBS traffic delivery of mbs-indiv.c works on for a
 * session that another MB-SMF holds. It has the TMGI, the activity status, the multicast QoS flows, the multicast transport address and
 * the PDU sessions that joined, as the MB-SMF reported them; and it keeps the UPFs' N19mb tunnels, which this SMF asks the MB-SMF to
 * send the data to with the ContextUpdate. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3, steps 11b to 11d.
 */
static void stand_in_refresh(smf_mbs_ctx_cons_t *cons)
{
    smf_mbs_sess_t *stand_in = cons->stand_in;
    /* what the MB-SMF reported of the session is held by the context of the subscription, whose is that of every area of it */
    const smf_mbs_ctx_cons_t *source = cons->parent_id ? smf_mbs_ctx_cons_find_by_id(cons->parent_id) : cons;
    smf_mbs_cons_flow_t *flow = NULL;
    smf_mbs_qos_flow_t *item = NULL, *next = NULL;

    if (!stand_in)
        return;
    if (!source)
        source = cons;

    stand_in->mbs_session_id.is_tmgi = true;
    stand_in->mbs_session_id.tmgi = &cons->tmgi;
    stand_in->tmgi = &cons->tmgi;
    /* the stand-in of an area is the part of the session of that Area Session ID, as a session of this SMF has them */
    stand_in->location_dependent = cons->has_area_session_id;
    stand_in->area_session_id = cons->has_area_session_id ? cons->area_session_id : 0;
    stand_in->activity_status = source->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE ?
        OpenAPI_mbs_session_activity_status_INACTIVE : OpenAPI_mbs_session_activity_status_ACTIVE;
    memset(&stand_in->ll_ssm, 0, sizeof(stand_in->ll_ssm));
    if (cons->has_ll_ssm)
        stand_in->ll_ssm = cons->ll_ssm;
    stand_in->c_teid = cons->has_c_teid ? cons->c_teid : 0;
    stand_in->release_triggered = source->released;

    ogs_list_for_each_safe(&stand_in->mbs_qos_flow_list, next, item) {
        ogs_list_remove(&stand_in->mbs_qos_flow_list, item);
        ogs_free(item);
    }
    ogs_list_for_each(&source->flow_list, flow) {
        item = ogs_calloc(1, sizeof(*item));
        ogs_assert(item);
        item->qfi = flow->qfi;
        item->five_qi = flow->five_qi;
        item->arp_present = flow->has_arp;
        item->arp_priority_level = flow->arp_priority_level;
        item->arp_may_preempt = flow->arp_may_preempt;
        item->arp_preemptable = flow->arp_preemptable;
        item->gbr = flow->gbr;
        item->gfbr = flow->gfbr;
        item->mfbr = flow->mfbr;
        ogs_list_add(&stand_in->mbs_qos_flow_list, item);
    }
}

/* What the MB-SMF reported has changed: the individual delivery of the PDU sessions that joined is looked at again */
static void changed(smf_mbs_ctx_cons_t *cons)
{
    smf_mbs_ctx_cons_t *area = NULL;

    stand_in_refresh(cons);
    if (cons->stand_in)
        smf_mbs_indiv_session_changed(cons->stand_in);
    /* the contexts of its areas have the same QoS flows, status and release */
    if (!cons->parent_id) {
        ogs_list_for_each(&cons_list, area) {
            if (area->parent_id != cons->id)
                continue;
            stand_in_refresh(area);
            if (area->stand_in)
                smf_mbs_indiv_session_changed(area->stand_in);
        }
    }
}

smf_mbs_sess_t *smf_mbs_ctx_cons_stand_in(const smf_mbs_ctx_cons_t *cons)
{
    ogs_assert(cons);
    return cons->stand_in;
}

smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_first_any(void)
{
    return ogs_list_first(&cons_list);
}

smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_next_any(const smf_mbs_ctx_cons_t *cons)
{
    ogs_assert(cons);
    return ogs_list_next((void *)cons);
}

smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_first(void)
{
    smf_mbs_ctx_cons_t *cons = ogs_list_first(&cons_list);

    while (cons && cons->parent_id)
        cons = ogs_list_next(cons);
    return cons;
}

smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_next(const smf_mbs_ctx_cons_t *cons)
{
    smf_mbs_ctx_cons_t *next = NULL;

    ogs_assert(cons);
    next = ogs_list_next((void *)cons);
    while (next && next->parent_id)
        next = ogs_list_next(next);
    return next;
}

/* The tunnels that this SMF gave the MB-SMF are taken back, the PDU sessions that are still in the stand-in leave it (their DL PDRs go),
 * and it goes. Not when the MB-SMF released the session itself: it has no tunnel then. */
static void stand_in_release(smf_mbs_ctx_cons_t *cons)
{
    smf_mbs_sess_t *stand_in = cons->stand_in;
    smf_mbs_n19mb_upf_t *upf = NULL;
    smf_mbs_join_t *join = NULL, *next_join = NULL;

    if (!stand_in)
        return;
    cons->stand_in = NULL;

    ogs_list_for_each_safe(&stand_in->joined_sess_list, next_join, join)
        smf_mbs_sess_remove_joined_ue(stand_in, join->sess_id);
    ogs_list_for_each(&stand_in->n19mb_upf_list, upf) {
        if (upf->started && !cons->released)
            smf_mbs_ctx_cons_send_context_update(cons, false, &upf->addr, upf->teid);
    }
    smf_mbs_sess_stand_in_remove(stand_in);
}

smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_add(const ogs_tmgi_t *tmgi)
{
    smf_mbs_ctx_cons_t *cons = NULL;
    ogs_uuid_t uuid;
    char key[OGS_UUID_FORMATTED_LENGTH + 1];

    ogs_assert(tmgi);
    ogs_assert(tmgi->mbs_service_id);

    ogs_pool_id_calloc(&cons_pool, &cons);
    if (!cons) {
        ogs_error("Maximum number of MBS context subscriptions reached");
        return NULL;
    }

    ogs_uuid_get(&uuid);
    ogs_uuid_format(key, &uuid);
    cons->key = ogs_strdup(key);
    ogs_assert(cons->key);

    cons->tmgi.mbs_service_id = ogs_strdup(tmgi->mbs_service_id);
    ogs_assert(cons->tmgi.mbs_service_id);
    cons->tmgi.plmn_id = tmgi->plmn_id;
    cons->state = SMF_MBS_CONS_PENDING;

    ogs_list_init(&cons->flow_list);
    ogs_list_init(&cons->join_list);
    ogs_list_init(&cons->waiter_list);
    ogs_list_init(&cons->parked_list);
    ogs_list_add(&cons_list, cons);

    return cons;
}

void smf_mbs_ctx_cons_remove(smf_mbs_ctx_cons_t *cons)
{
    smf_mbs_cons_join_t *join = NULL, *next_join = NULL;
    smf_mbs_cons_waiter_t *waiter = NULL, *next_waiter = NULL;
    smf_mbs_cons_parked_t *parked = NULL, *next_parked = NULL;

    ogs_assert(cons);

    /* the contexts of the areas of a session go with it (each ends the data that its UPFs were sent) */
    if (!cons->parent_id) {
        smf_mbs_ctx_cons_t *area = NULL, *next_area = NULL;

        ogs_list_for_each_safe(&cons_list, next_area, area)
            if (area->parent_id == cons->id) {
                area->released = cons->released;
                smf_mbs_ctx_cons_remove(area);
            }
    }

    stand_in_release(cons);
    ogs_list_remove(&cons_list, cons);
    if (cons->timer) {
        ogs_timer_delete(cons->timer);
        cons->timer = NULL;
    }
    ogs_list_for_each_safe(&cons->join_list, next_join, join)
        ogs_free(join);
    ogs_list_for_each_safe(&cons->waiter_list, next_waiter, waiter)
        ogs_free(waiter);
    ogs_list_for_each_safe(&cons->parked_list, next_parked, parked) {
        if (parked->pkbuf)
            ogs_pkbuf_free(parked->pkbuf);
        ogs_free(parked);
    }
    flow_list_clear(&cons->flow_list);
    if (cons->key)
        ogs_free(cons->key);
    if (cons->tmgi.mbs_service_id)
        ogs_free(cons->tmgi.mbs_service_id);
    if (cons->subscription_uri)
        ogs_free(cons->subscription_uri);
    if (cons->expiry_time)
        ogs_free(cons->expiry_time);
    if (cons->start_time)
        ogs_free(cons->start_time);
    if (cons->service_area_json)
        ogs_free(cons->service_area_json);
    if (cons->security_context)
        smf_mbs_security_context_free(cons->security_context);
    ogs_sbi_object_free(&cons->sbi);
    ogs_pool_id_free(&cons_pool, cons);
}

/* The PDU sessions and the requests that wait for the context go on: it is READY, or it failed. */
static void resume(smf_mbs_ctx_cons_t *cons)
{
    smf_mbs_cons_waiter_t *waiter = NULL, *next_waiter = NULL;
    smf_mbs_cons_parked_t *parked = NULL, *next_parked = NULL;

    ogs_list_for_each_safe(&cons->waiter_list, next_waiter, waiter) {
        smf_sess_t *sess = smf_sess_find_by_id(waiter->sess_id);

        ogs_list_remove(&cons->waiter_list, waiter);
        ogs_free(waiter);
        if (!sess)
            continue;
        if (sess->mbs_cons_wait > 0)
            sess->mbs_cons_wait--;
        if (sess->mbs_cons_wait == 0 && sess->mbs_establishment_parked) {
            smf_event_t *e = smf_event_new(SMF_EVT_MBS_CONS_READY);

            ogs_assert(e);
            e->sess_id = sess->id;
            if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
                ogs_error("ogs_queue_push() failed for the resume of the PDU session");
                ogs_event_free(e);
            }
        }
    }

    ogs_list_for_each_safe(&cons->parked_list, next_parked, parked) {
        smf_sess_t *sess = smf_sess_find_by_id(parked->sess_id);
        ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(parked->stream_id);

        ogs_list_remove(&cons->parked_list, parked);
        if (sess && stream) {
            /* the request is handled as it would have been: the context is there now, or the join is refused as it was before */
            nas_5gs_send_to_gsm(sess, stream, parked->pkbuf);
        } else {
            ogs_pkbuf_free(parked->pkbuf);
        }
        ogs_free(parked);
    }
}

/* A subscription is being got: the first one of the context, or the new one that replaces the one that expired */
static bool getting(const smf_mbs_ctx_cons_t *cons)
{
    return cons->state == SMF_MBS_CONS_PENDING || cons->renewing;
}

static void fail(smf_mbs_ctx_cons_t *cons, const char *why)
{
    if (cons->renewing) {
        /* The context is what the MB-SMF reported and the PDU sessions that joined are in it: it stays, and the new subscription
         * is tried again after the time of a request (for as long as a PDU session is joined). */
        ogs_warn("MBS context of the TMGI [%s]: not renewed: %s", cons->tmgi.mbs_service_id, why);
        cons->renewing = false;
        timer_start(cons);
        return;
    }
    ogs_warn("MBS context of the TMGI [%s]: not got: %s", cons->tmgi.mbs_service_id, why);
    cons->state = SMF_MBS_CONS_FAILED;
    /* kept for the time of a request, so that the requests that were put off and are handled again do not start it again */
    timer_start(cons);
    resume(cons);
}

/* ContextStatusSubscribe request */

static OpenAPI_list_t *build_event_list(void)
{
    static const OpenAPI_context_status_event_type_e types[] = {
        OpenAPI_context_status_event_type_QOS_INFO,
        OpenAPI_context_status_event_type_STATUS_INFO,
        OpenAPI_context_status_event_type_SERVICE_AREA_INFO,
        OpenAPI_context_status_event_type_SESSION_RELEASE,
        OpenAPI_context_status_event_type_SECURITY_INFO,
        OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE,
    };
    OpenAPI_list_t *list = OpenAPI_list_create();
    size_t i;

    for (i = 0; i < OGS_ARRAY_SIZE(types); i++) {
        /* The SMF subscribes to learn the information of the session, and the MB-SMF gives it in the response only to a consumer
         * that asks for an immediate report: the indication is set for the events that have a current status to report (a
         * choice of this SMF). A change of the multicast transport address and a release have none.
         * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.9.2. */
        bool immediate = types[i] != OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE &&
            types[i] != OpenAPI_context_status_event_type_SESSION_RELEASE;

        OpenAPI_list_add(list, OpenAPI_context_status_event_create(types[i], immediate, immediate ? 1 : 0,
                OpenAPI_reporting_mode_CONTINUOUS));
    }
    return list;
}

ogs_sbi_request_t *smf_mbs_ctx_cons_build_subscribe(smf_mbs_ctx_cons_t *cons)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    ogs_sbi_server_t *server = NULL;
    ogs_sbi_header_t header;
    OpenAPI_context_status_subscribe_req_data_t *ReqData = NULL;
    OpenAPI_context_status_subscription_t *subscription = NULL;
    char *notify_uri = NULL;

    ogs_assert(cons);

    server = ogs_sbi_server_first();
    if (!server || !ogs_sbi_self()->nf_instance || !ogs_sbi_self()->nf_instance->id) {
        ogs_error("MBS context of the TMGI [%s]: no server to notify or no NF instance ID", cons->tmgi.mbs_service_id);
        return NULL;
    }

    /* The notification URI is the callback of this SMF, and its last segment tells the context a notification is of. */
    memset(&header, 0, sizeof(header));
    header.service.name = (char *) OGS_SBI_SERVICE_NAME_NSMF_CALLBACK;
    header.api.version = (char *) OGS_SBI_API_V1;
    header.resource.component[0] = (char *) OGS_SBI_RESOURCE_NAME_MBS_CONTEXT_STATUS_NOTIFY;
    header.resource.component[1] = cons->key;
    notify_uri = ogs_sbi_server_uri(server, &header);
    ogs_assert(notify_uri);

    /* The request names the SMF, the MBS session, the events and the notification URI; the correlation ID tells the context.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.9.2. */
    subscription = OpenAPI_context_status_subscription_create(
            ogs_strdup(ogs_sbi_self()->nf_instance->id),
            OpenAPI_mbs_session_id_create(ogs_sbi_build_tmgi(&cons->tmgi), NULL, NULL),
            build_event_list(), notify_uri, ogs_strdup(cons->key), NULL);
    ReqData = OpenAPI_context_status_subscribe_req_data_create(subscription);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *) OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION;
    message.h.api.version = (char *) OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *) OGS_SBI_RESOURCE_NAME_MBS_SESSIONS;
    message.h.resource.component[1] = (char *) OGS_SBI_RESOURCE_NAME_CONTEXTS;
    message.h.resource.component[2] = (char *) OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS;
    message.ContextStatusSubscribeReqData = ReqData;
    message.http.accept = (char *) (OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    OpenAPI_context_status_subscribe_req_data_free(ReqData);

    return request;
}

ogs_sbi_request_t *smf_mbs_ctx_cons_build_unsubscribe(smf_mbs_ctx_cons_t *cons)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(cons);

    if (!cons->subscription_uri)
        return NULL;

    /* A DELETE of the individual subscription resource.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.10.1. */
    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_DELETE;
    message.h.uri = cons->subscription_uri;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    return request;
}

ogs_sbi_request_t *smf_mbs_ctx_cons_build_context_update(smf_mbs_ctx_cons_t *cons, bool start, const ogs_ip_t *dl_addr, uint32_t dl_teid)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_nmbsmf_context_update_req_data_t *ReqData = NULL;
    char *dl_tunnel_info = NULL;

    ogs_assert(cons);

    if (!ogs_sbi_self()->nf_instance || !ogs_sbi_self()->nf_instance->id) {
        ogs_error("MBS context of the TMGI [%s]: no NF instance ID for the ContextUpdate", cons->tmgi.mbs_service_id);
        return NULL;
    }

    /* The DL F-TEID of the UPF, with the Interface Type that says N19mb, when the data comes by unicast transport.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.6.2.5. */
    if (dl_addr) {
        dl_tunnel_info = smf_mbs_n19mb_build_dl_tunnel_info(dl_addr, dl_teid);
        if (!dl_tunnel_info) {
            ogs_error("MBS context of the TMGI [%s]: the DL tunnel of the UPF has no address", cons->tmgi.mbs_service_id);
            return NULL;
        }
    }

    /* The SMF names itself, the MBS session and the action, and for a location dependent session the Area Session ID of the part of it
     * that the context is of (the ContextUpdate is performed per MBS service area). Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.5.1. */
    ReqData = OpenAPI_nmbsmf_context_update_req_data_create(ogs_strdup(ogs_sbi_self()->nf_instance->id),
            OpenAPI_mbs_session_id_create(ogs_sbi_build_tmgi(&cons->tmgi), NULL, NULL), cons->has_area_session_id, cons->area_session_id,
            start ? OpenAPI_context_update_action_START : OpenAPI_context_update_action_TERMINATE, dl_tunnel_info, NULL, NULL, false, 0);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *) OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION;
    message.h.api.version = (char *) OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *) OGS_SBI_RESOURCE_NAME_MBS_SESSIONS;
    message.h.resource.component[1] = (char *) OGS_SBI_RESOURCE_NAME_CONTEXTS;
    message.h.resource.component[2] = (char *) OGS_SBI_RESOURCE_NAME_UPDATE;
    message.NmbsmfContextUpdateReqData = ReqData;
    message.http.accept = (char *) (OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    OpenAPI_nmbsmf_context_update_req_data_free(ReqData);

    return request;
}

static smf_mbs_ctx_cons_update_sender_f update_sender;

void smf_mbs_ctx_cons_set_update_sender(smf_mbs_ctx_cons_update_sender_f sender)
{
    update_sender = sender;
}

static int update_cb(int status, ogs_sbi_response_t *response, void *data)
{
    ogs_sbi_message_t message;
    cJSON *json = NULL;

    if (status != OGS_OK) {
        ogs_log_message(status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0, "MBS context ContextUpdate failed [%d]", status);
        return OGS_ERROR;
    }

    ogs_assert(response);
    memset(&message, 0, sizeof(message));
    message.res_status = response->status;
    if (response->status == OGS_SBI_HTTP_STATUS_OK && response->http.content) {
        json = cJSON_Parse(response->http.content);
        if (json)
            message.NmbsmfContextUpdateRspData = OpenAPI_nmbsmf_context_update_rsp_data_parseFromJSON(json);
    }
    smf_mbs_ctx_cons_context_update_answered(OGS_POINTER_TO_UINT(data), &message);
    if (message.NmbsmfContextUpdateRspData)
        OpenAPI_nmbsmf_context_update_rsp_data_free(message.NmbsmfContextUpdateRspData);
    if (json)
        cJSON_Delete(json);
    ogs_sbi_response_free(response);
    return OGS_OK;
}

bool smf_mbs_ctx_cons_send_context_update(smf_mbs_ctx_cons_t *cons, bool start, const ogs_ip_t *addr, uint32_t teid)
{
    ogs_sbi_request_t *request = NULL;
    bool rv;

    ogs_assert(cons);

    request = smf_mbs_ctx_cons_build_context_update(cons, start, addr, teid);
    if (!request)
        return false;

    if (update_sender) {
        rv = update_sender(cons, request, start);
    } else if (cons->client) {
        rv = ogs_sbi_send_request_to_client(cons->client, update_cb, request, OGS_UINT_TO_POINTER(cons->id));
    } else {
        ogs_error("MBS context of the TMGI [%s]: no MB-SMF to send the ContextUpdate to", cons->tmgi.mbs_service_id);
        rv = false;
    }
    if (!rv)
        ogs_error("MBS context of the TMGI [%s]: the ContextUpdate could not be sent", cons->tmgi.mbs_service_id);
    ogs_sbi_request_free(request);
    return rv;
}

bool smf_mbs_ctx_cons_transport_known(smf_mbs_ctx_cons_t *cons)
{
    ogs_assert(cons);

    if (cons->has_ll_ssm)
        return true;
    /* The MB-SMF gives the multicast transport address in the answer to a start without a DL F-TEID.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.5.1. */
    if (!cons->transport_asked) {
        cons->transport_asked = true;
        smf_mbs_ctx_cons_send_context_update(cons, true, NULL, 0);
    }
    return false;
}

static ogs_sbi_request_t *build_subscribe_cb(smf_mbs_ctx_cons_t *cons, void *data)
{
    return smf_mbs_ctx_cons_build_subscribe(cons);
}

static smf_mbs_ctx_cons_start_f starter;

void smf_mbs_ctx_cons_set_starter(smf_mbs_ctx_cons_start_f f)
{
    starter = f;
}

/* The discovery of the MB-SMF of the context: the MBS session ID, and the TAI of the UE as input of the discovery when the SMF has it.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.4.2.1. */
ogs_sbi_discovery_option_t *smf_mbs_ctx_cons_discovery_option(smf_mbs_ctx_cons_t *cons)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    OpenAPI_mbs_session_id_t *id = NULL;

    ogs_assert(option);
    id = OpenAPI_mbs_session_id_create(ogs_sbi_build_tmgi(&cons->tmgi), NULL, NULL);
    if (!ogs_sbi_discovery_option_set_mbs_session_id(option, id)) {
        OpenAPI_mbs_session_id_free(id);
        ogs_sbi_discovery_option_free(option);
        return NULL;
    }
    OpenAPI_mbs_session_id_free(id);
    if (cons->has_tai)
        ogs_sbi_discovery_option_set_tai(option, &cons->tai);
    return option;
}

/* The MB-SMF is discovered with the MBS session ID, and the subscription is sent to the one that is found. */
static bool start_subscription(smf_mbs_ctx_cons_t *cons)
{
    ogs_sbi_discovery_option_t *option = smf_mbs_ctx_cons_discovery_option(cons);
    ogs_sbi_xact_t *xact = NULL;
    int r;

    if (!option) {
        fail(cons, "the MBS session ID cannot be put in a discovery");
        return false;
    }

    xact = ogs_sbi_xact_add(cons->id, &cons->sbi, OpenAPI_service_name_nmbsmf_mbssession, option,
            (ogs_sbi_build_f)build_subscribe_cb, cons, NULL);
    if (!xact) {
        fail(cons, "the request cannot be built");
        return false;
    }

    timer_start(cons);
    r = ogs_sbi_discover_and_send(xact);
    if (r != OGS_OK) {
        ogs_sbi_xact_remove(xact);
        fail(cons, "no NRF or MB-SMF to send the subscription to");
        return false;
    }
    return true;
}

static bool start(smf_mbs_ctx_cons_t *cons)
{
    return starter ? starter(cons) : start_subscription(cons);
}

/* The subscription is valid until its expiry time, when the MB-SMF gave one: the SMF is told when it has passed. A subscription that
 * has no expiry time is valid without one.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.9.2. */
static void arm_expiry(smf_mbs_ctx_cons_t *cons)
{
    ogs_time_t t, wait;

    if (!cons->expiry_time || !ogs_sbi_time_from_string(&t, cons->expiry_time))
        return;
    wait = t - ogs_time_now();
    /* no tighter than a second, so that an expiry time that is already past is not renewed again and again */
    if (wait < ogs_time_from_sec(1))
        wait = ogs_time_from_sec(1);
    timer_start_for(cons, wait);
}

/* The subscription has expired and PDU sessions have joined the session: the SMF wants to go on receiving the notifications of the
 * context (the release of the session, and the changes of the information that the joined UEs have), so it creates a new subscription
 * in the MB-SMF. The context is not given up if that fails.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.9.2. */
static void renew(smf_mbs_ctx_cons_t *cons)
{
    ogs_info("MBS context of the TMGI [%s]: the subscription has expired, a new one is created for the %d joined PDU session(s)",
            cons->tmgi.mbs_service_id, ogs_list_count(&cons->join_list));
    cons->renewing = true;
    start(cons);
}

static bool expired(const smf_mbs_ctx_cons_t *cons)
{
    ogs_time_t t;

    return cons->expiry_time && ogs_sbi_time_from_string(&t, cons->expiry_time) && t <= ogs_time_now();
}

smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_get(const ogs_tmgi_t *tmgi, const ogs_5gs_tai_t *tai)
{
    smf_mbs_ctx_cons_t *cons = smf_mbs_ctx_cons_find_by_tmgi(tmgi);

    /* Once the subscription has expired, the SMF has to create a new one to be notified.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.9.2. */
    if (cons && cons->state == SMF_MBS_CONS_READY && expired(cons) && ogs_list_empty(&cons->join_list)) {
        smf_mbs_ctx_cons_remove(cons);
        cons = NULL;
    }
    if (cons)
        return cons;

    cons = smf_mbs_ctx_cons_add(tmgi);
    if (!cons)
        return NULL;
    if (tai) {
        cons->tai = *tai;
        cons->has_tai = true;
    }
    start(cons);
    return cons;
}

/* What the MB-SMF reported of the context */

static void set_string(char **field, const char *value)
{
    if (*field)
        ogs_free(*field);
    *field = value ? ogs_strdup(value) : NULL;
}

static char *json_text(cJSON *json)
{
    char *text = NULL, *copy = NULL;

    if (!json)
        return NULL;
    text = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    if (!text)
        return NULL;
    copy = ogs_strdup(text);
    cJSON_free(text);
    return copy;
}

static void apply_qos_info(smf_mbs_ctx_cons_t *cons, const OpenAPI_qos_info_t *qos_info)
{
    OpenAPI_lnode_t *node = NULL;

    if (!qos_info)
        return;

    /* the flows to release are gone from the context, those to add or modify are as their item gives them */
    OpenAPI_list_for_each(qos_info->qos_flows_rel_request_list, node) {
        const double *qfi = node->data;
        smf_mbs_cons_flow_t *flow = NULL, *next = NULL;

        if (!qfi)
            continue;
        ogs_list_for_each_safe(&cons->flow_list, next, flow) {
            if (flow->qfi == (uint8_t)*qfi) {
                ogs_list_remove(&cons->flow_list, flow);
                ogs_free(flow);
            }
        }
    }
    OpenAPI_list_for_each(qos_info->qos_flows_add_mod_request_list, node) {
        const OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *item = node->data;
        smf_mbs_cons_flow_t *flow = NULL;

        if (!item || item->qfi < 1 || item->qfi > 63)
            continue;
        ogs_list_for_each(&cons->flow_list, flow)
            if (flow->qfi == item->qfi)
                break;
        if (!flow) {
            flow = ogs_calloc(1, sizeof(*flow));
            ogs_assert(flow);
            flow->qfi = (uint8_t)item->qfi;
            ogs_list_add(&cons->flow_list, flow);
        }
        flow->five_qi = 0;
        flow->has_arp = false;
        flow->gbr = false;
        flow->gfbr = flow->mfbr = 0;
        flow->has_max_packet_loss_rate_dl = false;
        flow->max_packet_loss_rate_dl = 0;
        if (item->qos_flow_profile) {
            flow->five_qi = item->qos_flow_profile->_5qi;
            if (item->qos_flow_profile->gbr_qos_flow_info) {
                const OpenAPI_nmbsmf_gbr_qos_flow_information_t *gbr = item->qos_flow_profile->gbr_qos_flow_info;

                flow->gbr = true;
                flow->mfbr = gbr->max_fbr_dl ? ogs_sbi_bitrate_from_string(gbr->max_fbr_dl) : 0;
                flow->gfbr = gbr->gua_fbr_dl ? ogs_sbi_bitrate_from_string(gbr->gua_fbr_dl) : 0;
                if (gbr->is_max_packet_loss_rate_dl && gbr->max_packet_loss_rate_dl >= 0 && gbr->max_packet_loss_rate_dl <= 1000) {
                    flow->has_max_packet_loss_rate_dl = true;
                    flow->max_packet_loss_rate_dl = (uint16_t)gbr->max_packet_loss_rate_dl;
                }
            }
            if (item->qos_flow_profile->arp) {
                flow->has_arp = true;
                flow->arp_priority_level = item->qos_flow_profile->arp->priority_level;
                flow->arp_may_preempt =
                    item->qos_flow_profile->arp->preempt_cap == OpenAPI_preemption_capability_MAY_PREEMPT;
                flow->arp_preemptable =
                    item->qos_flow_profile->arp->preempt_vuln == OpenAPI_preemption_vulnerability_PREEMPTABLE;
            }
        }
    }
}

static void apply_transport(smf_mbs_ctx_cons_t *cons, OpenAPI_ssm_t *ll_ssm, bool has_c_teid, long c_teid)
{
    if (ll_ssm && ll_ssm->source_ip_addr && ll_ssm->dest_ip_addr) {
        memset(&cons->ll_ssm, 0, sizeof(cons->ll_ssm));
        cons->has_ll_ssm = ogs_sbi_parse_ssm(&cons->ll_ssm, ll_ssm);
    }
    if (has_c_teid) {
        cons->has_c_teid = true;
        cons->c_teid = (uint32_t)c_teid;
    }
}

bool smf_mbs_ctx_cons_handle_context_update_response(smf_mbs_ctx_cons_t *cons, const ogs_sbi_message_t *message)
{
    ogs_assert(cons);
    ogs_assert(message);

    /* A 204 has nothing to return. A 200 has the C-TEID and the multicast source address of the MB-UPF, for the data reception over
     * N19mb by multicast transport, when the request had no DL F-TEID. Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.5.1. */
    if (message->res_status == OGS_SBI_HTTP_STATUS_NO_CONTENT)
        return true;
    if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
        if (message->NmbsmfContextUpdateRspData)
            apply_transport(cons, message->NmbsmfContextUpdateRspData->ll_ssm, message->NmbsmfContextUpdateRspData->is_c_teid,
                    message->NmbsmfContextUpdateRspData->c_teid);
        return true;
    }

    ogs_warn("MBS context of the TMGI [%s]: the MB-SMF answered the ContextUpdate with [%d]", cons->tmgi.mbs_service_id,
            message->res_status);
    return false;
}

void smf_mbs_ctx_cons_context_update_answered(ogs_pool_id_t cons_id, ogs_sbi_message_t *message)
{
    smf_mbs_ctx_cons_t *cons = smf_mbs_ctx_cons_find_by_id(cons_id);

    ogs_assert(message);

    /* the context was given up while the request was out: nothing to keep */
    if (!cons)
        return;
    if (smf_mbs_ctx_cons_handle_context_update_response(cons, message))
        changed(cons);
}

/* the UEs that joined the session are given the new keys of the session */
static void send_security_updates(smf_mbs_ctx_cons_t *cons)
{
    smf_mbs_cons_join_t *join = NULL;

    ogs_list_for_each(&cons->join_list, join) {
        smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);
        smf_n1_n2_message_transfer_param_t param;

        if (!sess)
            continue;
        memset(&param, 0, sizeof(param));
        param.state = SMF_MBS_SECURITY_UPDATE;
        param.n1smbuf = smf_mbs_security_build_update_command_for(sess, &cons->tmgi, cons->security_context);
        if (!param.n1smbuf)
            continue;
        /* Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.6. */
        smf_namf_comm_send_n1_n2_message_transfer(sess, NULL, &param);
    }
}

/* the UEs that joined the session are given its updated MBS service area; none is given when the report gives none */
static void tell_service_area_updated(smf_mbs_ctx_cons_t *cons, OpenAPI_mbs_service_area_t *api_area)
{
    ogs_mbs_service_area_t *area = NULL;

    if (api_area && !smf_mbs_service_area_from_openapi(api_area, &area)) {
        ogs_warn("MBS context of the TMGI [%s]: the MBS service area of the report is not valid", cons->tmgi.mbs_service_id);
        return;
    }
    smf_mbs_removal_tell_context_service_area_updated(cons, area);
    if (area)
        ogs_mbs_service_area_free(area);
}

void smf_mbs_ctx_cons_apply_report(smf_mbs_ctx_cons_t *cons, const OpenAPI_context_status_event_report_t *report)
{
    ogs_assert(cons);
    ogs_assert(report);

    switch (report->event_type) {
    case OpenAPI_context_status_event_type_QOS_INFO:
        apply_qos_info(cons, report->qos_info);
        /* the UEs that joined the context follow the QoS flows that the MB-SMF reported.
         * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.6. */
        smf_mbs_removal_tell_context_qos_updated(cons);
        break;
    case OpenAPI_context_status_event_type_STATUS_INFO:
        if (report->status_info != OpenAPI_mbs_session_activity_status_NULL)
            cons->activity_status = report->status_info;
        break;
    case OpenAPI_context_status_event_type_SERVICE_AREA_INFO: {
        char *before = cons->service_area_json;

        cons->service_area_json = NULL;
        if (report->mbs_service_area) {
            cons->service_area_json = json_text(OpenAPI_mbs_service_area_convertToJSON(report->mbs_service_area));
        } else if (report->mbs_service_area_info_list) {
            cJSON *array = cJSON_CreateArray();
            OpenAPI_lnode_t *node = NULL;

            OpenAPI_list_for_each(report->mbs_service_area_info_list, node)
                if (node->data)
                    cJSON_AddItemToArray(array, OpenAPI_mbs_service_area_info_convertToJSON(node->data));
            cons->service_area_json = json_text(array);
        }
        /* The UEs that joined the session are given the area when the session has one area and it is another than the one the SMF held (a
         * session with several areas, location dependent, has them by the service announcement).
         * Basis: 3GPP TS 24.501 V19.9.0, clause 6.3.2.2. */
        if (!report->mbs_service_area_info_list &&
                !((!before && !cons->service_area_json) || (before && cons->service_area_json && strcmp(before, cons->service_area_json) == 0)))
            tell_service_area_updated(cons, report->mbs_service_area);
        /* the Area Of Interest of the UEs that joined follows the areas; a UE that is outside the updated areas left them.
         * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.6. */
        if (!((!before && !cons->service_area_json) || (before && cons->service_area_json && strcmp(before, cons->service_area_json) == 0)))
            smf_mbs_aoi_area_updated_context(cons);
        if (before)
            ogs_free(before);
        break;
    }
    case OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE:
        if (report->multicast_trans_add_info) {
            /* the address of an area of a location dependent session is that of the context of the area */
            smf_mbs_ctx_cons_t *target = report->multicast_trans_add_info->is_area_session_id ?
                smf_mbs_ctx_cons_area_find(cons, (uint16_t)report->multicast_trans_add_info->area_session_id) : cons;

            if (target) {
                apply_transport(target, report->multicast_trans_add_info->ll_ssm, true,
                        report->multicast_trans_add_info->c_teid);
                /* the UPFs of the PDU sessions that receive the session individually join the new tree.
                 * Basis: 3GPP TS 23.527 V19.3.0, clause 8.2.3. */
                if (target->stand_in) {
                    stand_in_refresh(target);
                    smf_mbs_indiv_transport_changed(target->stand_in);
                }
            }
        }
        break;
    case OpenAPI_context_status_event_type_SECURITY_INFO:
        if (report->mbs_security_context) {
            OpenAPI_mbs_security_context_t *kept = smf_mbs_security_context_copy(report->mbs_security_context);
            bool differs = smf_mbs_security_msk_differs(cons->security_context, kept);

            if (cons->security_context)
                smf_mbs_security_context_free(cons->security_context);
            cons->security_context = kept;
            /* the Received MBS containers built from now on carry the keys of the joins they accept */
            smf_mbs_nas_set_container_hook(smf_mbs_security_attach_containers);
            /* The UEs that joined the session need the new MSK.
             * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.6. */
            if (differs)
                send_security_updates(cons);
        }
        break;
    default:
        break;
    }

    changed(cons);
}

/* The client of the subscription of the Location, the one of the MB-SMF that was found */
static ogs_sbi_client_t *client_of_uri(const char *uri)
{
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    ogs_sbi_client_t *client = NULL;

    if (!ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &fqdn_port, &addr, &addr6, (char *)uri) ||
            scheme == OpenAPI_uri_scheme_NULL) {
        ogs_error("Invalid URI [%s]", uri);
        return NULL;
    }
    client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
    if (!client)
        client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);
    return client;
}

static int unsubscribe_cb(int status, ogs_sbi_response_t *response, void *data)
{
    if (status != OGS_OK) {
        ogs_log_message(status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "MBS context ContextStatusUnSubscribe failed [%d]", status);
        return OGS_ERROR;
    }

    ogs_assert(response);
    /* The MB-SMF answers "204 No Content" on success. Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.10.1. */
    if (response->status != OGS_SBI_HTTP_STATUS_NO_CONTENT)
        ogs_warn("MBS context ContextStatusUnSubscribe answered [%d]", response->status);
    ogs_sbi_response_free(response);
    return OGS_OK;
}

static smf_mbs_ctx_cons_unsubscribe_sender_f unsubscribe_sender;

void smf_mbs_ctx_cons_set_unsubscribe_sender(smf_mbs_ctx_cons_unsubscribe_sender_f sender)
{
    unsubscribe_sender = sender;
}

static bool send_unsubscribe_request(ogs_sbi_client_t *client, ogs_sbi_request_t *request)
{
    return ogs_sbi_send_request_to_client(client, unsubscribe_cb, request, NULL);
}

static void send_unsubscribe(ogs_sbi_client_t *client, const char *subscription_uri)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_DELETE;
    message.h.uri = (char *) subscription_uri;
    request = ogs_sbi_build_request(&message);
    if (!request) {
        ogs_error("MBS context ContextStatusUnSubscribe request cannot be built");
        return;
    }
    if (!(unsubscribe_sender ? unsubscribe_sender : send_unsubscribe_request)(client, request))
        ogs_error("MBS context ContextStatusUnSubscribe to [%s] could not be sent", subscription_uri);
    ogs_sbi_request_free(request);
}

bool smf_mbs_ctx_cons_handle_subscribe_response(smf_mbs_ctx_cons_t *cons, ogs_sbi_message_t *message)
{
    OpenAPI_context_status_subscribe_rsp_data_t *rsp = NULL;
    OpenAPI_lnode_t *node = NULL;
    ogs_sbi_client_t *client = NULL;

    ogs_assert(cons);
    ogs_assert(message);

    /* The MB-SMF answers "201 Created" with the Location of the subscription; any other answer leaves the SMF with no context.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.9.2. */
    if (message->res_status != OGS_SBI_HTTP_STATUS_CREATED || !message->ContextStatusSubscribeRspData ||
            !message->http.location) {
        char why[64];

        ogs_snprintf(why, sizeof(why), "the MB-SMF answered the ContextStatusSubscribe with [%d]", message->res_status);
        fail(cons, why);
        return false;
    }
    rsp = message->ContextStatusSubscribeRspData;

    client = client_of_uri(message->http.location);
    if (!client) {
        fail(cons, "the Location of the subscription is not a URI to reach");
        return false;
    }
    cons->client = client;
    set_string(&cons->subscription_uri, message->http.location);
    if (rsp->subscription)
        set_string(&cons->expiry_time, rsp->subscription->expiry_time);

    /* the current status of the events asked for, and the information of the context that the response also holds */
    OpenAPI_list_for_each(rsp->report_list, node)
        if (node->data)
            smf_mbs_ctx_cons_apply_report(cons, node->data);
    if (rsp->mbs_context_info) {
        const OpenAPI_mbs_context_info_t *info = rsp->mbs_context_info;

        set_string(&cons->start_time, info->start_time);
        if (info->is_any_ue_ind) {
            cons->has_any_ue_ind = true;
            cons->any_ue_ind = info->any_ue_ind;
        }
        apply_transport(cons, info->ll_ssm, info->is_c_teid, info->c_teid);
        if (!cons->service_area_json && info->mbs_service_area)
            cons->service_area_json = json_text(OpenAPI_mbs_service_area_convertToJSON(info->mbs_service_area));
    }

    timer_stop(cons);
    cons->renewing = false;
    cons->state = SMF_MBS_CONS_READY;
    arm_expiry(cons);
    ogs_info("MBS context of the TMGI [%s]: subscribed at [%s], %d QoS flow(s), %s", cons->tmgi.mbs_service_id,
            cons->subscription_uri, ogs_list_count(&cons->flow_list),
            cons->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE ? "inactive" : "active");
    changed(cons);
    resume(cons);
    return true;
}

void smf_mbs_ctx_cons_xact_answered(ogs_sbi_xact_t *xact, ogs_sbi_message_t *message)
{
    smf_mbs_ctx_cons_t *cons = NULL;

    ogs_assert(message);

    cons = xact ? smf_mbs_ctx_cons_find_by_id(xact->sbi_object_id) : NULL;
    if (!cons) {
        /* the context was given up while the request was out: a subscription that was made is of no use */
        if (message->res_status == OGS_SBI_HTTP_STATUS_CREATED && message->http.location) {
            ogs_sbi_client_t *client = client_of_uri(message->http.location);

            if (client)
                send_unsubscribe(client, message->http.location);
        }
        return;
    }
    if (!getting(cons)) {
        if (message->res_status == OGS_SBI_HTTP_STATUS_CREATED && message->http.location) {
            ogs_sbi_client_t *client = client_of_uri(message->http.location);

            if (client)
                send_unsubscribe(client, message->http.location);
        }
        return;
    }
    smf_mbs_ctx_cons_handle_subscribe_response(cons, message);
}

/* ContextStatusNotify */

void smf_mbs_ctx_cons_handle_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    smf_mbs_ctx_cons_t *cons = NULL;
    OpenAPI_context_status_notify_req_data_t *data = NULL;
    OpenAPI_lnode_t *node = NULL;
    bool released = false;
    ogs_sbi_response_t *response = NULL;
    ogs_sbi_message_t sendmsg;

    ogs_assert(stream);
    ogs_assert(message);

    cons = smf_mbs_ctx_cons_find_by_key(message->h.resource.component[1]);
    if (!cons || cons->state != SMF_MBS_CONS_READY) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, message, "Not Found",
                "ContextStatusNotify of a multicast MBS session context the SMF has no subscription of", NULL);
        return;
    }

    data = message->ContextStatusNotifyReqData;
    if (!data || !data->report_list || data->report_list->count == 0) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Bad Request",
                "ContextStatusNotify without an event report", NULL);
        return;
    }
    if (data->notify_correlation_id && strcmp(data->notify_correlation_id, cons->key) != 0) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, message, "Not Found",
                "ContextStatusNotify with a correlation ID that is not that of the subscription", NULL);
        return;
    }

    OpenAPI_list_for_each(data->report_list, node) {
        const OpenAPI_context_status_event_report_t *report = node->data;

        if (!report)
            continue;
        if (report->event_type == OpenAPI_context_status_event_type_SESSION_RELEASE)
            released = true;
        else
            smf_mbs_ctx_cons_apply_report(cons, report);
    }

    /* The notification is answered "204 No Content". Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.11.1. */
    memset(&sendmsg, 0, sizeof(sendmsg));
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    if (released) {
        /* The session is released: the MB-SMF ended the subscription with it, and the UEs that joined are no longer in it. */
        ogs_info("MBS context of the TMGI [%s]: released by the MB-SMF, %d joined PDU session(s) leave",
                cons->tmgi.mbs_service_id, ogs_list_count(&cons->join_list));
        /* The SMF removes the joined UEs from the MBS session. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.2.3. */
        cons->released = true;
        stand_in_refresh(cons);
        smf_mbs_removal_tell_context_released(cons);
        smf_mbs_ctx_cons_remove(cons);
    }
}

/* The contexts of the areas of a location dependent session */

smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_area_find(const smf_mbs_ctx_cons_t *cons, uint16_t area_session_id)
{
    smf_mbs_ctx_cons_t *area = NULL;

    ogs_assert(cons);
    ogs_list_for_each(&cons_list, area)
        if (area->parent_id == cons->id && area->has_area_session_id && area->area_session_id == area_session_id)
            return area;
    return NULL;
}

smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_area_get(smf_mbs_ctx_cons_t *cons, uint16_t area_session_id)
{
    smf_mbs_ctx_cons_t *area = smf_mbs_ctx_cons_area_find(cons, area_session_id);

    ogs_assert(cons);
    ogs_assert(!cons->parent_id);
    if (area)
        return area;

    ogs_pool_id_calloc(&cons_pool, &area);
    if (!area) {
        ogs_error("Maximum number of MBS context subscriptions reached");
        return NULL;
    }
    area->tmgi.mbs_service_id = ogs_strdup(cons->tmgi.mbs_service_id);
    ogs_assert(area->tmgi.mbs_service_id);
    area->tmgi.plmn_id = cons->tmgi.plmn_id;
    area->parent_id = cons->id;
    area->has_area_session_id = true;
    area->area_session_id = area_session_id;
    area->state = cons->state;
    area->client = cons->client;        /* the ContextUpdate of the area goes to the MB-SMF of the session */
    ogs_list_init(&area->flow_list);
    ogs_list_init(&area->join_list);
    ogs_list_init(&area->waiter_list);
    ogs_list_init(&area->parked_list);
    ogs_list_add(&cons_list, area);

    return area;
}

bool smf_mbs_ctx_cons_area_of_location(const smf_mbs_ctx_cons_t *cons, const ogs_5gs_tai_t *tai, const ogs_nr_cgi_t *cgi,
        uint16_t *area_session_id)
{
    cJSON *json = NULL, *item = NULL;
    bool found = false;

    ogs_assert(cons);
    ogs_assert(area_session_id);

    /* TAC 0 is no TAC of a tracking area: the AMF gave no location */
    if (!cons->service_area_json || !tai || tai->tac.v == 0)
        return false;
    json = cJSON_Parse(cons->service_area_json);
    if (!cJSON_IsArray(json)) {
        cJSON_Delete(json);
        return false;
    }
    cJSON_ArrayForEach(item, json) {
        OpenAPI_mbs_service_area_info_t *info = OpenAPI_mbs_service_area_info_parseFromJSON(item);
        ogs_mbs_service_area_t *area = NULL;

        if (info && info->mbs_service_area && smf_mbs_service_area_from_openapi(info->mbs_service_area, &area) && area &&
                smf_mbs_service_area_covers(area, tai, cgi)) {
            *area_session_id = (uint16_t)info->area_session_id;
            found = true;
        }
        if (area)
            ogs_mbs_service_area_free(area);
        if (info)
            OpenAPI_mbs_service_area_info_free(info);
        if (found)
            break;
    }
    cJSON_Delete(json);

    return found;
}

/* The PDU sessions that joined */

bool smf_mbs_ctx_cons_has_joined_ue(const smf_mbs_ctx_cons_t *cons, ogs_pool_id_t sess_id)
{
    smf_mbs_cons_join_t *join = NULL;

    ogs_list_for_each(&cons->join_list, join)
        if (join->sess_id == sess_id)
            return true;
    return false;
}

/* The context of the area that the PDU session is in, or NULL */
static smf_mbs_ctx_cons_t *joined_area(const smf_mbs_ctx_cons_t *cons, ogs_pool_id_t sess_id)
{
    smf_mbs_ctx_cons_t *area = NULL;

    ogs_list_for_each(&cons_list, area)
        if (area->parent_id == cons->id && smf_mbs_ctx_cons_has_joined_ue(area, sess_id))
            return area;
    return NULL;
}

smf_mbs_sess_t *smf_mbs_ctx_cons_joined_stand_in(const smf_mbs_ctx_cons_t *cons, ogs_pool_id_t sess_id)
{
    smf_mbs_ctx_cons_t *area = NULL;

    ogs_assert(cons);
    if (!smf_mbs_ctx_cons_has_joined_ue(cons, sess_id))
        return NULL;
    area = joined_area(cons, sess_id);
    return area ? area->stand_in : cons->stand_in;
}

bool smf_mbs_ctx_cons_joined_area(const ogs_tmgi_t *tmgi, ogs_pool_id_t sess_id, uint16_t *area_session_id)
{
    smf_mbs_ctx_cons_t *cons = smf_mbs_ctx_cons_find_by_tmgi(tmgi), *area = NULL;

    ogs_assert(area_session_id);
    area = cons ? joined_area(cons, sess_id) : NULL;
    if (!area)
        return false;
    *area_session_id = area->area_session_id;
    return true;
}

/* The PDU session is one of those that the individual delivery looks after, for the NG-RAN node that does not support MBS: it joins the
 * stand-in session of the context \p target */
static void stand_in_join(smf_mbs_ctx_cons_t *target, ogs_pool_id_t sess_id)
{
    smf_mbs_cons_join_t *join = ogs_calloc(1, sizeof(*join));

    ogs_assert(join);
    join->sess_id = sess_id;
    ogs_list_add(&target->join_list, join);
    if (!target->stand_in)
        target->stand_in = smf_mbs_sess_stand_in_add(target->id);
    if (target->stand_in) {
        stand_in_refresh(target);
        smf_mbs_sess_add_joined_ue(target->stand_in, sess_id);
        smf_mbs_indiv_session_changed(target->stand_in);
    }
}

static void stand_in_leave(smf_mbs_ctx_cons_t *from, ogs_pool_id_t sess_id)
{
    smf_mbs_cons_join_t *join = NULL;

    ogs_list_for_each(&from->join_list, join)
        if (join->sess_id == sess_id)
            break;
    if (!join)
        return;
    ogs_list_remove(&from->join_list, join);
    ogs_free(join);
    /* the DL PDRs of the data of the session come out of its PFCP session */
    if (from->stand_in)
        smf_mbs_sess_remove_joined_ue(from->stand_in, sess_id);
}

bool smf_mbs_ctx_cons_add_joined_ue(smf_mbs_ctx_cons_t *cons, ogs_pool_id_t sess_id)
{
    smf_mbs_cons_join_t *join = NULL;
    smf_mbs_ctx_cons_t *target = cons;
    smf_sess_t *sess = smf_sess_find_by_id(sess_id);
    uint16_t area_session_id = 0;

    ogs_assert(cons);
    if (smf_mbs_ctx_cons_has_joined_ue(cons, sess_id))
        return false;
    join = ogs_calloc(1, sizeof(*join));
    ogs_assert(join);
    join->sess_id = sess_id;
    ogs_list_add(&cons->join_list, join);

    /*
     * Why: for a location dependent session the UE is served from the MBS service area it resides in, whose data the UPF is sent over
     * an ingress termination of that area, asked of the MB-SMF with the Area Session ID.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.4.2.1.
     */
    if (sess && !cons->parent_id && smf_mbs_ctx_cons_area_of_location(cons, &sess->nr_tai, &sess->nr_cgi, &area_session_id)) {
        smf_mbs_ctx_cons_t *area = smf_mbs_ctx_cons_area_get(cons, area_session_id);

        if (area)
            target = area;
    }
    if (target != cons) {
        stand_in_join(target, sess_id);
        return true;
    }

    /* the PDU session is one of those that the individual delivery looks after, for the NG-RAN node that does not support MBS */
    if (!cons->stand_in)
        cons->stand_in = smf_mbs_sess_stand_in_add(cons->id);
    if (cons->stand_in) {
        stand_in_refresh(cons);
        smf_mbs_sess_add_joined_ue(cons->stand_in, sess_id);
        smf_mbs_indiv_session_changed(cons->stand_in);
    }
    return true;
}

bool smf_mbs_ctx_cons_move_joined_ue(smf_mbs_ctx_cons_t *cons, ogs_pool_id_t sess_id, uint16_t area_session_id,
        smf_mbs_sess_t **from, smf_mbs_sess_t **to)
{
    smf_mbs_ctx_cons_t *old_area = NULL, *new_area = NULL;
    smf_mbs_sess_t *old_stand_in = NULL;

    ogs_assert(cons);
    ogs_assert(!cons->parent_id);
    if (!smf_mbs_ctx_cons_has_joined_ue(cons, sess_id))
        return false;
    old_area = joined_area(cons, sess_id);
    if (old_area && old_area->area_session_id == area_session_id)
        return false;
    new_area = smf_mbs_ctx_cons_area_get(cons, area_session_id);
    if (!new_area)
        return false;

    /* the stand-in session of the context takes the join when the UE had joined no area: it is no area's */
    old_stand_in = old_area ? old_area->stand_in : cons->stand_in;
    if (old_area)
        stand_in_leave(old_area, sess_id);
    else if (cons->stand_in)
        smf_mbs_sess_remove_joined_ue(cons->stand_in, sess_id);
    stand_in_join(new_area, sess_id);
    if (from)
        *from = old_stand_in;
    if (to)
        *to = new_area->stand_in;
    return true;
}

bool smf_mbs_ctx_cons_remove_joined_ue(smf_mbs_ctx_cons_t *cons, ogs_pool_id_t sess_id)
{
    smf_mbs_cons_join_t *join = NULL;
    smf_mbs_ctx_cons_t *area = NULL;

    ogs_assert(cons);
    ogs_list_for_each(&cons->join_list, join)
        if (join->sess_id == sess_id)
            break;
    if (!join)
        return false;
    ogs_list_remove(&cons->join_list, join);
    ogs_free(join);
    /* the DL PDRs of the data of the session come out of its PFCP session */
    if (cons->stand_in)
        smf_mbs_sess_remove_joined_ue(cons->stand_in, sess_id);
    area = cons->parent_id ? NULL : joined_area(cons, sess_id);
    if (area)
        stand_in_leave(area, sess_id);

    /* The SMF unsubscribes when the last UE it serves has left, and the MB-SMF stops notifying it.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.2.2. */
    if (!cons->parent_id && ogs_list_empty(&cons->join_list) && cons->state == SMF_MBS_CONS_READY) {
        if (cons->client && cons->subscription_uri)
            send_unsubscribe(cons->client, cons->subscription_uri);
        smf_mbs_ctx_cons_remove(cons);
    }
    return true;
}

void smf_mbs_ctx_cons_remove_joined_ue_everywhere(ogs_pool_id_t sess_id)
{
    smf_mbs_ctx_cons_t *cons = NULL;

restart:
    ogs_list_for_each(&cons_list, cons) {
        if (cons->parent_id || !smf_mbs_ctx_cons_has_joined_ue(cons, sess_id))
            continue;
        smf_mbs_ctx_cons_remove_joined_ue(cons, sess_id);
        goto restart;       /* the context, and those of its areas, may be gone */
    }
}

smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_next_joined_by(ogs_pool_id_t sess_id, const smf_mbs_ctx_cons_t *prev)
{
    smf_mbs_ctx_cons_t *cons = prev ? ogs_list_next((smf_mbs_ctx_cons_t *)prev) : ogs_list_first(&cons_list);

    for (; cons; cons = ogs_list_next(cons))
        if (!cons->parent_id && smf_mbs_ctx_cons_has_joined_ue(cons, sess_id))
            return cons;

    return NULL;
}

unsigned int smf_mbs_ctx_cons_num_joined_by(ogs_pool_id_t sess_id)
{
    smf_mbs_ctx_cons_t *cons = NULL;
    unsigned int n = 0;

    ogs_list_for_each(&cons_list, cons)
        if (!cons->parent_id && smf_mbs_ctx_cons_has_joined_ue(cons, sess_id))
            n++;

    return n;
}

/* The PDU sessions that wait for a context */

/* a join of a TMGI that the SMF holds no session of: the one of another MB-SMF, if it has one */
static smf_mbs_ctx_cons_t *remote_for_join(const smf_mbs_nas_session_info_t *info, const smf_sess_t *sess)
{
    if (!info->recognized || info->operation != SMF_MBS_NAS_OPERATION_JOIN)
        return NULL;
    if (smf_mbs_sess_find_by_tmgi((ogs_tmgi_t *)&info->tmgi))
        return NULL;
    /* a TAC of 0 is no location */
    return smf_mbs_ctx_cons_get(&info->tmgi, sess->nr_tai.tac.v ? &sess->nr_tai : NULL);
}

void smf_mbs_ctx_cons_start_for_establishment(smf_sess_t *sess)
{
    smf_mbs_nas_session_info_t *info = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->mbs_join_request_list, info) {
        smf_mbs_ctx_cons_t *cons = remote_for_join(info, sess);
        smf_mbs_cons_waiter_t *waiter = NULL;

        if (!cons || cons->state != SMF_MBS_CONS_PENDING)
            continue;
        waiter = ogs_calloc(1, sizeof(*waiter));
        ogs_assert(waiter);
        waiter->sess_id = sess->id;
        ogs_list_add(&cons->waiter_list, waiter);
        sess->mbs_cons_wait++;
    }
}

bool smf_mbs_ctx_cons_establishment_waits(smf_sess_t *sess)
{
    ogs_assert(sess);

    if (sess->mbs_cons_wait == 0)
        return false;
    sess->mbs_establishment_parked = true;
    return true;
}

bool smf_mbs_ctx_cons_park_modification(smf_sess_t *sess, const ogs_nas_5gs_message_t *nas_message,
        ogs_pool_id_t stream_id, const uint8_t *data, size_t len)
{
    const ogs_nas_5gs_pdu_session_modification_request_t *request = NULL;
    ogs_list_t list;
    smf_mbs_nas_session_info_t *info = NULL;
    smf_mbs_ctx_cons_t *pending = NULL;
    smf_mbs_cons_parked_t *parked = NULL;

    ogs_assert(sess);
    ogs_assert(nas_message);
    ogs_assert(data);

    if (stream_id < OGS_MIN_POOL_ID || stream_id > OGS_MAX_POOL_ID)
        return false;
    if (nas_message->gsm.h.message_type != OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST)
        return false;
    request = &nas_message->gsm.pdu_session_modification_request;
    if (!(request->presencemask & OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_MBS_CONTAINER_PRESENT))
        return false;

    ogs_list_init(&list);
    smf_mbs_nas_parse_requested_mbs_container(
            (ogs_nas_requested_mbs_container_t *)&request->requested_mbs_container, &list);
    ogs_list_for_each(&list, info) {
        smf_mbs_ctx_cons_t *cons = remote_for_join(info, sess);

        if (cons && cons->state == SMF_MBS_CONS_PENDING) {
            pending = cons;
            break;
        }
    }
    smf_mbs_nas_session_info_list_free(&list);
    if (!pending)
        return false;

    parked = ogs_calloc(1, sizeof(*parked));
    ogs_assert(parked);
    parked->sess_id = sess->id;
    parked->stream_id = stream_id;
    parked->pkbuf = ogs_pkbuf_alloc(NULL, (int)len);
    ogs_assert(parked->pkbuf);
    ogs_pkbuf_put_data(parked->pkbuf, data, len);
    ogs_list_add(&pending->parked_list, parked);
    return true;
}

/* The discovery at the NRF */

bool smf_mbs_ctx_cons_nf_found(ogs_sbi_xact_t *xact, const ogs_sbi_nf_instance_t *nf_instance)
{
    smf_mbs_ctx_cons_t *cons = NULL;
    const ogs_sbi_nf_instance_t *own = NULL;

    ogs_assert(xact);
    ogs_assert(nf_instance);

    if (xact->service_name != OpenAPI_service_name_nmbsmf_mbssession)
        return false;

    own = smf_sbi_mbs_nf_instance();
    if (!(nf_instance->id && NF_INSTANCE_ID_IS_SELF(nf_instance->id)) &&
            !(own && own->id && nf_instance->id && strcmp(own->id, nf_instance->id) == 0))
        return false;

    /* The MB-SMF found is this SMF, which holds no context of the session (a session it holds is used from the record it shares
     * with its MB-SMF): there is none to subscribe to. */
    cons = smf_mbs_ctx_cons_find_by_id(xact->sbi_object_id);
    ogs_sbi_xact_remove(xact);
    if (cons && getting(cons))
        fail(cons, "the MB-SMF found is this SMF, which holds no such session");
    return true;
}

bool smf_mbs_ctx_cons_xact_failed(ogs_sbi_xact_t *xact)
{
    smf_mbs_ctx_cons_t *cons = NULL;

    ogs_assert(xact);

    if (xact->service_name != OpenAPI_service_name_nmbsmf_mbssession)
        return false;

    cons = smf_mbs_ctx_cons_find_by_id(xact->sbi_object_id);
    ogs_sbi_xact_remove(xact);
    if (cons && getting(cons))
        fail(cons, "no MB-SMF was found for the MBS session");
    return true;
}

void smf_mbs_ctx_cons_timeout(ogs_pool_id_t id, uint32_t serial)
{
    smf_mbs_ctx_cons_t *cons = smf_mbs_ctx_cons_find_by_id(id);

    if (!cons || cons->serial != serial)
        return;
    if (cons->state == SMF_MBS_CONS_PENDING) {
        fail(cons, "no answer in time");
    } else if (cons->state == SMF_MBS_CONS_FAILED) {
        smf_mbs_ctx_cons_remove(cons);
    } else if (cons->state == SMF_MBS_CONS_READY) {
        if (cons->renewing)
            fail(cons, "no answer in time");
        else if (!ogs_list_empty(&cons->join_list))
            renew(cons);
    }
}
