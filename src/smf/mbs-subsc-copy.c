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

#include "mbs-subsc-copy.h"
#include "mbs-individual.h"
#include "mbs-location.h"
#include "mbs-security.h"
#include "mbs-join.h"
#include "mbs-nas.h"
#include "mbs-sbi.h"
#include "mbs-subsc.h"
#include "mbs-update.h"
#include "namf-handler.h"
#include "sbi-path.h"

/* [Implementation-defined] Jaime (UPV): how long a copy without joined PDU sessions is kept: the time for a join under way to
 * be applied, and for a UE to join again without another subscription. TS 23.247 V19.3.0 clause 7.2.2.2 step 12 gives no
 * time. */
#define IDLE_TIME ogs_time_from_sec(10)

typedef enum {
    COPY_DISCOVERING,       /* the NRF is asked for the MB-SMF */
    COPY_SUBSCRIBING,       /* the MB-SMF is asked for the context */
    COPY_SUBSCRIBED
} copy_state_e;

typedef struct context_copy_s {
    ogs_lnode_t lnode;

    uint32_t id;
    copy_state_e state;
    OpenAPI_mbs_session_id_t *mbs_session_id;   /* as the UE named it */

    char *mb_smf_id;            /* NF Instance ID of the MB-SMF */
    char *resource;             /* the URI of the subscription at the MB-SMF */
    ogs_time_t lifetime;        /* of the subscription, 0 without an expiry time */
    ogs_time_t renew_at;
    bool renewing;

    ogs_time_t idle_since;      /* 0 while a PDU session is joined */
    ogs_timer_t *timer;         /* the next of its renewal and its end */
} context_copy_t;

/* A 5GSM message that waits for the copies in the list (each entry the id of one) */
#define MAX_WAITED_COPIES 32
typedef struct waiting_message_s {
    ogs_lnode_t lnode;

    ogs_pool_id_t sess_id;
    void *stream_id;
    ogs_pkbuf_t *pkbuf;
    int num_of_copies;
    uint32_t copy_id[MAX_WAITED_COPIES];
} waiting_message_t;

static OGS_LIST(copy_list);
static OGS_LIST(waiting_list);
static uint32_t next_copy_id = 0;

static void send_waiting_messages(uint32_t copy_id);

static context_copy_t *copy_find(uint32_t id)
{
    context_copy_t *copy = NULL;

    ogs_list_for_each(&copy_list, copy)
        if (copy->id == id)
            return copy;
    return NULL;
}

/* === The MBS session contexts of a copy === */

/* The next part of the copy after \p mbs_sess, the first one for NULL */
static smf_mbs_sess_t *next_part(const context_copy_t *copy, smf_mbs_sess_t *mbs_sess)
{
    for (mbs_sess = mbs_sess ? ogs_list_next(mbs_sess) : ogs_list_first(&smf_self()->smf_mbs_sess_list); mbs_sess;
            mbs_sess = ogs_list_next(mbs_sess))
        if (mbs_sess->context_copy_id == copy->id)
            return mbs_sess;
    return NULL;
}

static smf_mbs_sess_t *find_part(const context_copy_t *copy, bool has_area_session_id, int area_session_id)
{
    smf_mbs_sess_t *part = NULL;

    for (part = next_part(copy, NULL); part; part = next_part(copy, part))
        if (!has_area_session_id || (part->location_dependent && part->area_session_id == area_session_id))
            return part;
    return NULL;
}

/* The UEs are taken out of the part and told (TS 23.247 V19.3.0 clause 7.2.2.3), and the part ends */
static void part_remove(smf_mbs_sess_t *part)
{
    part->release_triggered = true;
    smf_mbs_remove_joined_ues(part);
    smf_mbs_sess_release(part);
}

static void parts_remove(const context_copy_t *copy)
{
    smf_mbs_sess_t *part = NULL;

    while ((part = next_part(copy, NULL)))
        part_remove(part);
}

static void take_ll_ssm(smf_mbs_sess_t *part, OpenAPI_ssm_t *ll_ssm, uint32_t c_teid)
{
    ogs_ssm_t ssm;

    if (!ll_ssm || !ogs_sbi_parse_ssm(&ssm, ll_ssm))
        return;
    part->upf->ll_ssm = ssm;
    part->upf->c_teid = c_teid;
}

static void take_flow(smf_mbs_sess_t *part, const OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *item)
{
    const OpenAPI_nmbsmf_qos_flow_profile_t *profile = item->qos_flow_profile;
    smf_mbs_qos_flow_t *flow = NULL;

    ogs_list_for_each(&part->mbs_qos_flow_list, flow)
        if (flow->qfi == item->qfi)
            break;
    if (!flow) {
        flow = ogs_calloc(1, sizeof(*flow));
        ogs_assert(flow);
        flow->qfi = item->qfi;
        ogs_list_add(&part->mbs_qos_flow_list, flow);
    }
    if (!profile)
        return;
    flow->five_qi = profile->_5qi;
    flow->arp_present = profile->arp != NULL;
    if (profile->arp) {
        flow->arp_priority_level = profile->arp->priority_level;
        flow->arp_may_preempt = profile->arp->preempt_cap == OpenAPI_preemption_capability_MAY_PREEMPT;
        flow->arp_preemptable = profile->arp->preempt_vuln == OpenAPI_preemption_vulnerability_PREEMPTABLE;
    }
    flow->gbr = profile->gbr_qos_flow_info != NULL;
    flow->mfbr = flow->gbr && profile->gbr_qos_flow_info->max_fbr_dl ?
        ogs_sbi_bitrate_from_string(profile->gbr_qos_flow_info->max_fbr_dl) : 0;
    flow->gfbr = flow->gbr && profile->gbr_qos_flow_info->gua_fbr_dl ?
        ogs_sbi_bitrate_from_string(profile->gbr_qos_flow_info->gua_fbr_dl) : 0;
    flow->max_packet_loss_rate_present = flow->gbr && profile->gbr_qos_flow_info->is_max_packet_loss_rate_dl;
    flow->max_packet_loss_rate = flow->max_packet_loss_rate_present ?
        profile->gbr_qos_flow_info->max_packet_loss_rate_dl : 0;

    flow->dynamic_5qi = profile->dynamic5_qi != NULL;
    flow->priority_level = 0;
    flow->aver_window_present = flow->max_data_burst_vol_present = flow->delay_critical = false;
    if (profile->dynamic5_qi) {
        const OpenAPI_dynamic5_qi_t *dynamic = profile->dynamic5_qi;
        unsigned int scalar = 0, exponent = 0;

        flow->delay_critical = dynamic->resource_type == OpenAPI_qos_resource_type_CRITICAL_GBR;
        flow->priority_level = dynamic->priority_level;
        flow->packet_delay_budget = dynamic->packet_delay_budget;
        if (dynamic->packet_err_rate && sscanf(dynamic->packet_err_rate, "%1uE-%1u", &scalar, &exponent) == 2) {
            flow->packet_error_scalar = scalar;
            flow->packet_error_exponent = exponent;
        }
        flow->aver_window_present = dynamic->is_aver_window;
        flow->aver_window = dynamic->aver_window;
        flow->max_data_burst_vol_present = dynamic->is_max_data_burst_vol || dynamic->is_ext_max_data_burst_vol;
        flow->max_data_burst_vol = dynamic->is_ext_max_data_burst_vol ?
            dynamic->ext_max_data_burst_vol : dynamic->max_data_burst_vol;
    } else if (profile->non_dynamic5_qi) {
        const OpenAPI_non_dynamic5_qi_t *non_dynamic = profile->non_dynamic5_qi;

        flow->priority_level = non_dynamic->is_priority_level ? non_dynamic->priority_level : 0;
        flow->aver_window_present = non_dynamic->is_aver_window;
        flow->aver_window = non_dynamic->aver_window;
        flow->max_data_burst_vol_present =
            non_dynamic->is_max_data_burst_vol || non_dynamic->is_ext_max_data_burst_vol;
        flow->max_data_burst_vol = non_dynamic->is_ext_max_data_burst_vol ?
            non_dynamic->ext_max_data_burst_vol : non_dynamic->max_data_burst_vol;
    }
}

static void take_qos_info(smf_mbs_sess_t *part, const OpenAPI_qos_info_t *qos_info)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(qos_info->qos_flows_rel_request_list, node) {
        int qfi = node->data ? (int)*(const double *)node->data : 0;
        smf_mbs_qos_flow_t *flow = NULL, *next = NULL;

        ogs_list_for_each_safe(&part->mbs_qos_flow_list, next, flow) {
            if (flow->qfi != qfi)
                continue;
            ogs_list_remove(&part->mbs_qos_flow_list, flow);
            smf_mbs_qos_flow_free(flow);
        }
    }
    OpenAPI_list_for_each(qos_info->qos_flows_add_mod_request_list, node)
        if (node->data)
            take_flow(part, node->data);
}

/* TS 29.532 V19.3.0 table 6.2.6.2.17-1: “The receiver of this IE shall overwrite any previously stored value with the
 * value received in this IE.” (mbsServiceArea) */
static bool take_area(smf_mbs_sess_t *part, OpenAPI_mbs_service_area_t *api_area)
{
    ogs_mbs_service_area_t *area = NULL;

    if (!smf_mbs_service_area_from_openapi(api_area, &area)) {
        ogs_error("The MB-SMF gave an MBS service area that is not valid");
        return false;
    }
    ogs_mbs_service_area_free(part->mbs_service_area);
    part->mbs_service_area = area;
    return true;
}

static smf_mbs_sess_t *part_add(const context_copy_t *copy, const ogs_tmgi_t *tmgi, const ogs_ssm_t *ssm)
{
    smf_mbs_sess_t *part = smf_mbs_sess_add_copy(tmgi, ssm);

    if (!part)
        return NULL;
    part->context_copy_id = copy->id;
    part->activity_status = OpenAPI_mbs_session_activity_status_ACTIVE;
    return part;
}

/* A new part has what is the same in all of them: TS 23.247 V19.3.0 clause 6.2.3: "The same QoS applies to all MBS service
 * areas of a location dependent MBS Session." */
static void part_inherit(smf_mbs_sess_t *part, smf_mbs_sess_t *other)
{
    smf_mbs_qos_flow_t *flow = NULL;

    ogs_list_for_each(&other->mbs_qos_flow_list, flow) {
        smf_mbs_qos_flow_t *copied = ogs_memdup(flow, sizeof(*flow));

        ogs_assert(copied);
        ogs_list_add(&part->mbs_qos_flow_list, copied);
    }
    part->activity_status = other->activity_status;
    part->any_ue_ind = other->any_ue_ind;
    if (other->start_time)
        part->start_time = ogs_strdup(other->start_time);
}

static bool area_info_list_has(OpenAPI_list_t *list, int area_session_id)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(list, node) {
        OpenAPI_map_t *entry = node->data;
        OpenAPI_mbs_service_area_info_t *info = entry ? entry->value : NULL;

        if (info && info->area_session_id == area_session_id)
            return true;
    }
    return false;
}

/* The parts of a location dependent session become those of the list; \p any is one of them, before */
static void take_area_info_list(const context_copy_t *copy, smf_mbs_sess_t *any, OpenAPI_list_t *list)
{
    OpenAPI_lnode_t *node = NULL;
    smf_mbs_sess_t *part = NULL, *next = NULL;

    OpenAPI_list_for_each(list, node) {
        OpenAPI_map_t *entry = node->data;
        OpenAPI_mbs_service_area_info_t *info = entry ? entry->value : NULL;

        if (!info || !smf_mbs_area_session_id_is_valid(info->area_session_id))
            continue;
        part = find_part(copy, true, info->area_session_id);
        if (!part && !any->location_dependent) {
            part = any;         /* the first answer: the context is of this part */
        } else if (!part) {
            part = part_add(copy, any->tmgi, any->ssm);
            if (!part)
                continue;
            part_inherit(part, any);
        }
        part->location_dependent = true;
        part->area_session_id = info->area_session_id;
        take_area(part, info->mbs_service_area);
    }

    for (part = next_part(copy, NULL); part; part = next) {
        next = next_part(copy, part);
        if (!area_info_list_has(list, part->area_session_id))
            part_remove(part);
    }
}

/* The events of the MB-SMF. \p notified: they are news for the joined UEs, not the state when the SMF subscribed. */
static void take_reports(context_copy_t *copy, OpenAPI_list_t *reports, bool notified)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(reports, node) {
        OpenAPI_context_status_event_report_t *report = node->data;
        smf_mbs_sess_t *part = next_part(copy, NULL);

        if (!report || !part)
            continue;
        switch (report->event_type) {
        case OpenAPI_context_status_event_type_QOS_INFO:
            for (; part && report->qos_info; part = next_part(copy, part))
                take_qos_info(part, report->qos_info);
            for (part = next_part(copy, NULL); part && report->qos_info; part = next_part(copy, part))
                smf_mbs_individual_session_changed(part);
            break;
        case OpenAPI_context_status_event_type_STATUS_INFO:
            for (; part && report->status_info; part = next_part(copy, part)) {
                bool changed = report->status_info != part->activity_status;

                part->activity_status = report->status_info;
                /* TS 23.247 V19.3.0 clause 7.2.5.2 step 3 */
                if (changed && notified && report->status_info == OpenAPI_mbs_session_activity_status_ACTIVE)
                    smf_mbs_activate_joined_ues(part);
                if (changed)
                    smf_mbs_individual_session_changed(part);
            }
            break;
        case OpenAPI_context_status_event_type_SERVICE_AREA_INFO:
            if (report->mbs_service_area_info_list)
                take_area_info_list(copy, part, report->mbs_service_area_info_list);
            else if (report->mbs_service_area && take_area(part, report->mbs_service_area) && notified)
                smf_mbs_send_service_area_update(part);     /* clause 7.2.6 step 12 */
            /* one call is for all the parts */
            part = next_part(copy, NULL);
            if (part)
                smf_mbs_location_area_changed(part);
            break;
        case OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE:
            if (!report->multicast_trans_add_info)
                break;
            part = find_part(copy, report->multicast_trans_add_info->is_area_session_id,
                    report->multicast_trans_add_info->area_session_id);
            if (part) {
                take_ll_ssm(part, report->multicast_trans_add_info->ll_ssm, report->multicast_trans_add_info->c_teid);
                smf_mbs_individual_multicast_changed(part);
            }
            break;
        case OpenAPI_context_status_event_type_SECURITY_INFO:
            if (report->mbs_security_context)
                for (; part; part = next_part(copy, part))
                    smf_mbs_sess_set_security_context(part, report->mbs_security_context);
            break;
        case OpenAPI_context_status_event_type_SESSION_RELEASE:
            /* TS 23.247 V19.3.0 clause 7.2.2.3: "the SMF initiates procedures to remove all joined UEs from the MBS
             * session" */
            parts_remove(copy);
            break;
        default:
            break;
        }
    }
}

/* === The life of a copy === */

static void copy_set_timer(context_copy_t *copy)
{
    ogs_time_t now = ogs_time_now(), at = 0;

    if (copy->renew_at)
        at = copy->renew_at;
    if (copy->idle_since && (!at || copy->idle_since + IDLE_TIME < at))
        at = copy->idle_since + IDLE_TIME;
    if (at)
        ogs_timer_start(copy->timer, at > now ? at - now : 1);
    else
        ogs_timer_stop(copy->timer);
}

static void copy_timer_cb(void *data)
{
    smf_event_t *e = smf_event_new(SMF_EVT_MBS_CONTEXT_COPY_TIMER);

    ogs_assert(e);
    e->h.sbi.data = data;
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed in the timer of an MBS session context");
        ogs_event_free(e);
    }
}

static context_copy_t *copy_add(OpenAPI_mbs_session_id_t *mbs_session_id)
{
    context_copy_t *copy = ogs_calloc(1, sizeof(*copy));

    ogs_assert(copy);
    copy->id = ++next_copy_id;
    copy->mbs_session_id = mbs_session_id;
    copy->timer = ogs_timer_add(ogs_app()->timer_mgr, copy_timer_cb, OGS_UINT_TO_POINTER(copy->id));
    ogs_assert(copy->timer);
    ogs_list_add(&copy_list, copy);
    return copy;
}

/* The copy ends, with its MBS session contexts, and the messages that wait for it go on */
static void copy_remove(context_copy_t *copy)
{
    uint32_t id = copy->id;

    ogs_list_remove(&copy_list, copy);
    parts_remove(copy);
    ogs_timer_delete(copy->timer);
    OpenAPI_mbs_session_id_free(copy->mbs_session_id);
    if (copy->mb_smf_id)
        ogs_free(copy->mb_smf_id);
    if (copy->resource)
        ogs_free(copy->resource);
    ogs_free(copy);

    send_waiting_messages(id);
}

/* The request \p method of the subscription of the copy at the MB-SMF */
static ogs_sbi_request_t *build_subscription_request(const context_copy_t *copy, const char *method,
        ogs_sbi_message_t *message)
{
    message->h.method = (char *)method;
    if (copy->resource) {
        message->h.uri = copy->resource;
    } else {
        message->h.service.name = (char *)OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION;
        message->h.api.version = (char *)OGS_SBI_API_V1;
        message->h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_SESSIONS;
        message->h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_CONTEXTS;
        message->h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS;
    }
    message->http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);
    return ogs_sbi_build_request(message);
}

/* TS 23.247 V19.3.0 clause 7.2.2.2: “the SMF unsubscribes the notifications of the MBS Session Context status updates
 * from the MB-SMF by invoking Nmbsmf_MBSSession_ContextStatusUnsubscribe service operation” (step 12), after the last
 * joined UE leaves */
static void unsubscribe(const context_copy_t *copy)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    if (!copy->resource)
        return;
    memset(&message, 0, sizeof(message));
    request = build_subscription_request(copy, OGS_SBI_HTTP_METHOD_DELETE, &message);
    ogs_assert(request);
    if (!smf_mbs_sbi_send(ogs_sbi_client_from_uri(copy->resource), request, false, NULL, 0))
        ogs_error("ContextStatusUnsubscribe [%s] could not be sent", copy->resource);
}

static bool has_joined_ues(const context_copy_t *copy)
{
    smf_mbs_sess_t *part = NULL;

    for (part = next_part(copy, NULL); part; part = next_part(copy, part))
        if (smf_mbs_sess_num_joined_ues(part))
            return true;
    return false;
}

static void copy_check_joins(context_copy_t *copy)
{
    if (has_joined_ues(copy))
        copy->idle_since = 0;
    else if (!copy->idle_since)
        copy->idle_since = ogs_time_now();
    copy_set_timer(copy);
}

void smf_mbs_context_copy_joins_changed(smf_mbs_sess_t *mbs_sess)
{
    context_copy_t *copy = NULL;

    ogs_assert(mbs_sess);

    copy = mbs_sess->context_copy_id ? copy_find(mbs_sess->context_copy_id) : NULL;
    if (copy)
        copy_check_joins(copy);
}

/* === Discovery and subscription === */

/* Takes the expiry time of the subscription: it is renewed after four fifths of its lifetime. TS 29.532 V19.3.0 clause
 * 5.3.2.9.2: "The NF Service Consumer may update the subscription before the Expiry time to extend the subscription
 * lifetime." */
static void take_expiry_time(context_copy_t *copy, const char *expiry_time)
{
    ogs_time_t expiry, now = ogs_time_now();

    copy->lifetime = copy->renew_at = 0;
    if (!expiry_time)
        return;
    if (!ogs_sbi_time_from_string(&expiry, (char *)expiry_time) || expiry <= now) {
        ogs_error("The MB-SMF gave an expiry time that is not in the future [%s]", expiry_time);
        return;
    }
    copy->lifetime = expiry - now;
    copy->renew_at = now + copy->lifetime / 5 * 4;
}

/* The list of an immediate QOS_INFO report has all the QoS flows */
static void forget_flows(context_copy_t *copy)
{
    smf_mbs_sess_t *part = NULL;
    smf_mbs_qos_flow_t *flow = NULL, *next = NULL;

    for (part = next_part(copy, NULL); part; part = next_part(copy, part))
        ogs_list_for_each_safe(&part->mbs_qos_flow_list, next, flow) {
            ogs_list_remove(&part->mbs_qos_flow_list, flow);
            smf_mbs_qos_flow_free(flow);
        }
}

/* The MBS session context of the answer to a subscription */
static bool take_context(context_copy_t *copy, OpenAPI_context_status_subscribe_rsp_data_t *rsp)
{
    OpenAPI_mbs_session_id_t *id = rsp->subscription ? rsp->subscription->mbs_session_id : NULL;
    OpenAPI_mbs_context_info_t *info = rsp->mbs_context_info;
    smf_mbs_sess_t *part = next_part(copy, NULL);
    bool subscribed_before = part != NULL;

    if (!part) {
        ogs_tmgi_t tmgi;
        ogs_ssm_t ssm;
        bool has_ssm = id && id->ssm && ogs_sbi_parse_ssm(&ssm, id->ssm);

        memset(&tmgi, 0, sizeof(tmgi));
        if (id && id->tmgi)
            ogs_sbi_parse_tmgi(&tmgi, id->tmgi);
        else if (copy->mbs_session_id->tmgi)
            ogs_sbi_parse_tmgi(&tmgi, copy->mbs_session_id->tmgi);
        /* [Implementation-defined] Jaime (UPV): the NAS and N2 SM information name an MBS session by its TMGI: one that the
         * MB-SMF gives only an SSM of cannot be joined */
        if (!tmgi.mbs_service_id) {
            ogs_error("The MB-SMF [%s] gave no TMGI of the MBS session", copy->mb_smf_id);
            return false;
        }
        part = part_add(copy, &tmgi, has_ssm ? &ssm : NULL);
        if (!part)
            return false;
    }

    /* what is the same for all the areas goes first, the parts of the other areas take it */
    if (info) {
        part->any_ue_ind = info->is_any_ue_ind && info->any_ue_ind;
        if (part->start_time)
            ogs_free(part->start_time);
        part->start_time = info->start_time ? ogs_strdup(info->start_time) : NULL;
    }
    forget_flows(copy);
    take_reports(copy, rsp->report_list, subscribed_before);
    part = next_part(copy, NULL);
    if (info && part) {
        if (info->mbs_service_area_info_list)
            take_area_info_list(copy, part, info->mbs_service_area_info_list);
        else if (info->mbs_service_area)
            take_area(part, info->mbs_service_area);
        part = next_part(copy, NULL);       /* an MBS service area may have ended it */
        if (part && info->is_c_teid)
            take_ll_ssm(part, info->ll_ssm, info->c_teid);
    }
    if (!part)
        ogs_error("The MB-SMF [%s] gave no MBS service area of the MBS session that can be used", copy->mb_smf_id);
    return part != NULL;
}

static void subscribed(uint32_t copy_id, ogs_sbi_message_t *message, const char *location)
{
    context_copy_t *copy = copy_find(copy_id);
    OpenAPI_context_status_subscribe_rsp_data_t *rsp = message ? message->ContextStatusSubscribeRspData : NULL;

    if (!copy)
        return;
    if (!message || message->res_status != OGS_SBI_HTTP_STATUS_CREATED || !rsp || !message->http.location) {
        ogs_error("ContextStatusSubscribe refused by the MB-SMF [%s]: [%d]", copy->mb_smf_id,
                message ? message->res_status : 0);
        copy_remove(copy);
        return;
    }

    copy->resource = ogs_strdup(message->http.location);
    if (!take_context(copy, rsp)) {
        unsubscribe(copy);
        copy_remove(copy);
        return;
    }
    copy->state = COPY_SUBSCRIBED;
    take_expiry_time(copy, rsp->subscription->expiry_time);
    ogs_info("Subscribed to the context of an MBS session of the MB-SMF [%s]", copy->mb_smf_id);
    copy_check_joins(copy);
    send_waiting_messages(copy->id);
}

/* TS 29.532 V19.3.0 clause 5.3.2.9.2: “the SMF shall subscribe to the "QOS_INFO", "STATUS_INFO", "SERVICE_AREA_INFO",
 * "SESSION_RELEASE", "SECURITY_INFO" and "MULT_TRANS_ADD_CHANGE" events, with the Reporting Mode set to "Continuous
 * event reporting".” */
static OpenAPI_list_t *build_event_list(void)
{
    OpenAPI_list_t *list = OpenAPI_list_create();
    int type;

    for (type = OpenAPI_context_status_event_type_QOS_INFO; type <= OpenAPI_context_status_event_type_SECURITY_INFO; type++)
        OpenAPI_list_add(list, OpenAPI_context_status_event_create(type, true, true, OpenAPI_reporting_mode_CONTINUOUS));
    return list;
}

/* The address of the notifications of the copy */
static char *build_notify_uri(const context_copy_t *copy)
{
    ogs_sbi_server_t *server = ogs_sbi_server_first();
    ogs_sbi_header_t header;
    char id[16];

    ogs_assert(server);
    ogs_snprintf(id, sizeof(id), "%u", copy->id);
    memset(&header, 0, sizeof(header));
    header.service.name = (char *)OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION;
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_CONTEXT_STATUS_NOTIFY;
    header.resource.component[1] = id;
    return ogs_sbi_server_uri(server, &header);
}

static void subscribe(context_copy_t *copy)
{
    ogs_sbi_nf_instance_t *mb_smf = ogs_sbi_nf_instance_find(copy->mb_smf_id);
    OpenAPI_context_status_subscribe_req_data_t data;
    OpenAPI_context_status_subscription_t subscription;
    OpenAPI_lnode_t *node = NULL;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    copy->state = COPY_SUBSCRIBING;
    if (copy->resource) {
        ogs_free(copy->resource);
        copy->resource = NULL;
    }

    memset(&subscription, 0, sizeof(subscription));
    subscription.nfc_instance_id = ogs_sbi_self()->nf_instance->id;
    subscription.mbs_session_id = copy->mbs_session_id;
    subscription.event_list = build_event_list();
    subscription.notify_uri = build_notify_uri(copy);
    memset(&data, 0, sizeof(data));
    data.subscription = &subscription;
    memset(&message, 0, sizeof(message));
    message.ContextStatusSubscribeReqData = &data;
    request = build_subscription_request(copy, OGS_SBI_HTTP_METHOD_POST, &message);
    ogs_assert(request);

    ogs_free(subscription.notify_uri);
    OpenAPI_list_for_each(subscription.event_list, node)
        OpenAPI_context_status_event_free(node->data);
    OpenAPI_list_free(subscription.event_list);

    if (!smf_mbs_sbi_send(mb_smf ? ogs_sbi_client_find_by_service_name(mb_smf,
                    (char *)OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION, (char *)OGS_SBI_API_V1) : NULL,
                request, true, subscribed, copy->id))
        copy_remove(copy);
}

static ogs_sbi_discovery_option_t *build_discovery_option(const context_copy_t *copy)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();

    ogs_assert(option);
    ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_nmbsmf_mbssession);
    ogs_sbi_discovery_option_add_mbs_session_id(option, copy->mbs_session_id);
    return option;
}

/* TS 23.247 V19.3.0 clause 7.1.2: "The SMF serving the PDU session selects the MB-SMF currently serving the multicast MBS
 * session" */
static ogs_sbi_nf_instance_t *select_mb_smf(const context_copy_t *copy)
{
    ogs_sbi_discovery_option_t *option = build_discovery_option(copy);
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance)
        if (nf_instance->nf_type == OpenAPI_nf_type_MB_SMF && nf_instance->id && !NF_INSTANCE_ID_IS_SELF(nf_instance->id) &&
                ogs_sbi_client_find_by_service_name(nf_instance, (char *)OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION,
                    (char *)OGS_SBI_API_V1) &&
                ogs_sbi_discovery_option_is_matched(nf_instance, OpenAPI_nf_type_SMF, option))
            break;
    ogs_sbi_discovery_option_free(option);
    return nf_instance;
}

static void discovered(uint32_t copy_id, ogs_sbi_message_t *message, const char *location)
{
    context_copy_t *copy = copy_find(copy_id);
    ogs_sbi_nf_instance_t *mb_smf = NULL;

    if (!copy)
        return;
    if (message && message->res_status == OGS_SBI_HTTP_STATUS_OK)
        mb_smf = select_mb_smf(copy);
    if (!mb_smf) {
        /* [Implementation-defined] Jaime (UPV): "If no MB-SMF is assigned for the MBS Session ID", "the SMF may select an
         * MB-SMF and request it to configure the multicast MBS session or the SMF may reject the join request" (TS 23.247
         * V19.3.0 clause 7.2.1.3 step 2): it is rejected */
        ogs_warn("No MB-SMF serves the MBS session that a UE joins");
        copy_remove(copy);
        return;
    }
    copy->mb_smf_id = ogs_strdup(mb_smf->id);
    subscribe(copy);
}

/* === Renewal === */

static void renewed(uint32_t copy_id, ogs_sbi_message_t *message, const char *location)
{
    context_copy_t *copy = copy_find(copy_id);

    if (!copy || !copy->renewing)
        return;
    copy->renewing = false;
    if (message && message->res_status == OGS_SBI_HTTP_STATUS_OK && message->ContextStatusSubscription) {
        if (location) {
            ogs_free(copy->resource);
            copy->resource = ogs_strdup(location);
        }
        take_expiry_time(copy, message->ContextStatusSubscription->expiry_time);
        copy_set_timer(copy);
        return;
    }
    /* TS 29.532 V19.3.0 clause 5.3.2.9.2: “Once the subscription expires, if the NF Service Consumer wants to keep
     * receiving notifications, it shall create a new subscription in the MB-SMF.” */
    ogs_warn("The subscription [%s] was not renewed, another one is made", copy->resource);
    subscribe(copy);
}

static void renew(context_copy_t *copy)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_patch_item_t item;
    char *expiry_time = ogs_sbi_gmtime_string(ogs_time_now() + copy->lifetime);

    copy->renew_at = 0;
    copy->renewing = true;
    memset(&item, 0, sizeof(item));
    item.op = OpenAPI_patch_operation_replace;
    item.path = (char *)"/expiryTime";
    item.value = OpenAPI_any_type_create_string(expiry_time);
    memset(&message, 0, sizeof(message));
    message.http.content_type = (char *)OGS_SBI_CONTENT_PATCH_TYPE;
    message.PatchItemList = OpenAPI_list_create();
    OpenAPI_list_add(message.PatchItemList, &item);
    request = build_subscription_request(copy, OGS_SBI_HTTP_METHOD_PATCH, &message);
    ogs_assert(request);
    OpenAPI_list_free(message.PatchItemList);
    OpenAPI_any_type_free(item.value);
    ogs_free(expiry_time);

    if (!smf_mbs_sbi_send(ogs_sbi_client_from_uri(copy->resource), request, true, renewed, copy->id)) {
        copy->renewing = false;
        subscribe(copy);
    }
}

void smf_mbs_context_copy_timeout(uint32_t copy_id)
{
    context_copy_t *copy = copy_find(copy_id);
    ogs_time_t now = ogs_time_now();

    if (!copy || copy->state != COPY_SUBSCRIBED)
        return;
    if (copy->idle_since && copy->idle_since + IDLE_TIME <= now) {
        unsubscribe(copy);
        copy_remove(copy);
        return;
    }
    if (copy->renew_at && copy->renew_at <= now && !copy->renewing) {
        renew(copy);
        if (!(copy = copy_find(copy_id)))
            return;
    }
    copy_set_timer(copy);
}

/* === Joins === */

static void waiting_message_free(waiting_message_t *waiting)
{
    ogs_list_remove(&waiting_list, waiting);
    if (waiting->pkbuf)
        ogs_pkbuf_free(waiting->pkbuf);
    ogs_free(waiting);
}

/* The message goes on as it came, and does not wait again */
static void send_waiting_message(waiting_message_t *waiting)
{
    smf_event_t *e = NULL;

    if (!smf_sess_find_by_id(waiting->sess_id)) {
        ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(waiting->stream_id));

        if (stream)
            ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Not Found",
                        "The PDU session was released", "CONTEXT_NOT_FOUND"));
        waiting_message_free(waiting);
        return;
    }

    e = smf_event_new(SMF_EVT_5GSM_MESSAGE);
    ogs_assert(e);
    e->sess_id = waiting->sess_id;
    e->h.sbi.data = waiting->stream_id;
    e->pkbuf = waiting->pkbuf;
    e->mbs_contexts_asked = true;
    waiting->pkbuf = NULL;
    waiting_message_free(waiting);
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed for a 5GSM message");
        ogs_pkbuf_free(e->pkbuf);
        ogs_event_free(e);
    }
}

/* The copy is there, or there will be none */
static void send_waiting_messages(uint32_t copy_id)
{
    waiting_message_t *waiting = NULL, *next = NULL;

    ogs_list_for_each_safe(&waiting_list, next, waiting) {
        int i;

        for (i = 0; i < waiting->num_of_copies; i++)
            if (waiting->copy_id[i] == copy_id)
                waiting->copy_id[i--] = waiting->copy_id[--waiting->num_of_copies];
        if (!waiting->num_of_copies)
            send_waiting_message(waiting);
    }
}

/* The copy that is asked for with the MBS session ID, or a new one; \p id is taken */
static context_copy_t *ask_for(OpenAPI_mbs_session_id_t *id)
{
    context_copy_t *copy = NULL;

    ogs_list_for_each(&copy_list, copy)
        if (ogs_sbi_mbs_session_id_is_equal(copy->mbs_session_id, id)) {
            OpenAPI_mbs_session_id_free(id);
            return copy;
        }

    copy = copy_add(id);
    if (!smf_mbs_sbi_discover(OpenAPI_nf_type_MB_SMF, build_discovery_option(copy), discovered, copy->id)) {
        copy_remove(copy);
        return NULL;
    }
    return copy;
}

/* Asks for the contexts of the MBS sessions that the container joins and the SMF does not have; the ids of the copies that
 * are not there yet are put in \p copy_id */
static int ask_for_contexts(ogs_nas_requested_mbs_container_t *container, const ogs_plmn_id_t *serving_plmn_id,
        uint32_t *copy_id, int max)
{
    ogs_list_t infos;
    smf_mbs_nas_session_info_t *info = NULL;
    int n = 0;

    smf_mbs_nas_parse_requested_mbs_container(container, serving_plmn_id, &infos);
    ogs_list_for_each(&infos, info) {
        OpenAPI_mbs_session_id_t *id = NULL;
        context_copy_t *copy = NULL;

        if (info->operation != SMF_MBS_NAS_OPERATION_JOIN || n == max)
            continue;
        if (info->has_ssm && !smf_mbs_sess_find_by_ssm(&info->ssm))
            id = OpenAPI_mbs_session_id_create(NULL, ogs_sbi_build_ssm(&info->ssm), NULL);
        else if (!info->has_ssm && info->recognized && !smf_mbs_sess_find_by_tmgi(&info->tmgi))
            id = OpenAPI_mbs_session_id_create(ogs_sbi_build_tmgi(&info->tmgi), NULL,
                    smf_own_nid() ? ogs_strdup(smf_own_nid()) : NULL);
        if (!id)
            continue;
        copy = ask_for(id);
        if (copy && copy->state != COPY_SUBSCRIBED)
            copy_id[n++] = copy->id;
    }
    smf_mbs_nas_session_info_list_free(&infos);
    return n;
}

static ogs_nas_requested_mbs_container_t *requested_mbs_container_of(ogs_nas_5gs_message_t *message)
{
    ogs_nas_5gs_pdu_session_establishment_request_t *establishment = &message->gsm.pdu_session_establishment_request;
    ogs_nas_5gs_pdu_session_modification_request_t *modification = &message->gsm.pdu_session_modification_request;

    if (message->gsm.h.message_type == OGS_NAS_5GS_PDU_SESSION_ESTABLISHMENT_REQUEST)
        return establishment->presencemask & OGS_NAS_5GS_PDU_SESSION_ESTABLISHMENT_REQUEST_REQUESTED_MBS_CONTAINER_PRESENT ?
            &establishment->requested_mbs_container : NULL;
    return modification->presencemask & OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_MBS_CONTAINER_PRESENT ?
        &modification->requested_mbs_container : NULL;
}

/* A request of the UE that is sent again takes the place of the one that waits, whose stream is answered without content */
static void forget_waiting_message(ogs_pool_id_t sess_id)
{
    waiting_message_t *waiting = NULL, *next = NULL;

    ogs_list_for_each_safe(&waiting_list, next, waiting) {
        ogs_sbi_stream_t *stream = NULL;

        if (waiting->sess_id != sess_id)
            continue;
        stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(waiting->stream_id));
        if (stream)
            ogs_assert(true == ogs_sbi_send_http_status_no_content(stream));
        waiting_message_free(waiting);
    }
}

bool smf_mbs_context_copy_wait(smf_event_t *e)
{
    ogs_nas_5gs_message_t message;
    ogs_nas_requested_mbs_container_t *container = NULL;
    ogs_pkbuf_t *decoded = NULL;
    smf_sess_t *sess = NULL;
    waiting_message_t waiting, *added = NULL;
    uint8_t type;

    ogs_assert(e);
    ogs_assert(e->pkbuf);

    sess = smf_sess_find_by_id(e->sess_id);
    if (e->mbs_contexts_asked || !sess || HOME_ROUTED_ROAMING_IN_VSMF(sess))
        return false;
    /* the octets of the message type, before it is decoded twice for nothing */
    if (e->pkbuf->len < (int)sizeof(ogs_nas_5gsm_header_t))
        return false;
    type = ((ogs_nas_5gsm_header_t *)e->pkbuf->data)->message_type;
    if (type != OGS_NAS_5GS_PDU_SESSION_ESTABLISHMENT_REQUEST && type != OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST)
        return false;

    memset(&waiting, 0, sizeof(waiting));
    decoded = ogs_pkbuf_copy(e->pkbuf);
    ogs_assert(decoded);
    if (ogs_nas_5gsm_decode(&message, decoded) == OGS_OK)
        container = requested_mbs_container_of(&message);
    if (container)
        waiting.num_of_copies = ask_for_contexts(container, &sess->serving_plmn_id,
                waiting.copy_id, OGS_ARRAY_SIZE(waiting.copy_id));
    ogs_pkbuf_free(decoded);
    if (!waiting.num_of_copies)
        return false;

    forget_waiting_message(sess->id);
    added = ogs_memdup(&waiting, sizeof(waiting));
    ogs_assert(added);
    added->sess_id = sess->id;
    added->stream_id = e->h.sbi.data;
    added->pkbuf = e->pkbuf;
    ogs_list_add(&waiting_list, added);
    return true;
}

/* === Notifications === */

void smf_nmbsmf_handle_context_status_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    const char *id = message->h.resource.component[1];
    context_copy_t *copy = id ? copy_find(atoi(id)) : NULL;

    ogs_assert(stream);

    if (!message->ContextStatusNotifyReqData || !message->ContextStatusNotifyReqData->report_list) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Bad Request",
                    "[reportList] is mandatory", "MANDATORY_IE_MISSING"));
        return;
    }
    /* TS 29.500 V19.6.0 table 5.2.7.2-1: “The request for modification or deletion of a subscription, or the
     * notification request, is rejected because the subscription is not found in the NF.” (SUBSCRIPTION_NOT_FOUND) */
    if (!copy) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, message, "Not Found",
                    "No subscription has this notification URI", "SUBSCRIPTION_NOT_FOUND"));
        return;
    }
    ogs_assert(true == ogs_sbi_send_http_status_no_content(stream));

    take_reports(copy, message->ContextStatusNotifyReqData->report_list, true);
    /* the subscription ended with the MBS session at the MB-SMF */
    if (copy->state == COPY_SUBSCRIBED && !next_part(copy, NULL))
        copy_remove(copy);
}

const char *smf_mbs_context_copy_mb_smf_id(const smf_mbs_sess_t *mbs_sess)
{
    context_copy_t *copy = NULL;

    ogs_assert(mbs_sess);

    copy = mbs_sess->context_copy_id ? copy_find(mbs_sess->context_copy_id) : NULL;
    return copy ? copy->mb_smf_id : NULL;
}

void smf_mbs_context_copy_final(void)
{
    waiting_message_t *waiting = NULL, *next_waiting = NULL;
    context_copy_t *copy = NULL, *next = NULL;

    ogs_list_for_each_safe(&waiting_list, next_waiting, waiting)
        waiting_message_free(waiting);
    ogs_list_for_each_safe(&copy_list, next, copy) {
        smf_mbs_sess_t *part = NULL;

        while ((part = next_part(copy, NULL)))
            smf_mbs_sess_release(part);
        copy_remove(copy);
    }
}
