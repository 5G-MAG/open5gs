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
#include "mbs-ctxsubsc.h"
#include "mbs-qosflow.h"
#include "mbs-update.h"
#include "mbs-security.h"
#include "nmbsmf-handler.h"
#include "mbs-redirect.h"
#include "mbs-activity.h"
#include "sbi-path.h"
#include "mbs-legs.h"

uint32_t smf_mbs_ctx_subsc_events_from_list(OpenAPI_list_t *event_list, uint32_t *one_time, uint32_t *immediate,
        bool *unsupported)
{
    OpenAPI_lnode_t *node;
    uint32_t events = 0;

    if (one_time)
        *one_time = 0;
    if (immediate)
        *immediate = 0;
    if (unsupported)
        *unsupported = false;
    if (!event_list)
        return 0;

    OpenAPI_list_for_each(event_list, node) {
        OpenAPI_context_status_event_t *event = node->data;

        if (event && event->event_type > OpenAPI_context_status_event_type_NULL &&
                (SMF_MBS_CTX_EVENT(event->event_type) & SMF_MBS_CTX_SUPPORTED_EVENTS)) {
            uint32_t bit = SMF_MBS_CTX_EVENT(event->event_type);

            events |= bit;
            if (one_time && event->reporting_mode == OpenAPI_reporting_mode_ONE_TIME)
                *one_time |= bit;
            if (immediate && event->is_immediate_report_ind && event->immediate_report_ind)
                *immediate |= bit;
        } else if (unsupported) {
            *unsupported = true;
        }
    }

    return events;
}

static OpenAPI_list_t *event_list_from_subsc(const smf_mbs_ctx_subsc_t *subsc)
{
    OpenAPI_list_t *list = OpenAPI_list_create();
    int type;

    for (type = 1; type < 32; type++) {
        if (subsc->events & SMF_MBS_CTX_EVENT(type))
            OpenAPI_list_add(list, OpenAPI_context_status_event_create(type, false, 0,
                    (subsc->one_time & SMF_MBS_CTX_EVENT(type)) ?
                        OpenAPI_reporting_mode_ONE_TIME : OpenAPI_reporting_mode_CONTINUOUS));
    }

    return list;
}

OpenAPI_context_status_subscription_t *smf_mbs_ctx_subsc_build(const smf_mbs_ctx_subsc_t *subsc)
{
    OpenAPI_mbs_session_id_t *session_id = NULL;

    ogs_assert(subsc);

    session_id = OpenAPI_mbs_session_id_create(
            subsc->has_tmgi ? ogs_sbi_build_tmgi((ogs_tmgi_t *)&subsc->tmgi) : NULL,
            (!subsc->has_tmgi && subsc->has_ssm) ? ogs_sbi_build_ssm((ogs_ssm_t *)&subsc->ssm) : NULL,
            NULL);

    return OpenAPI_context_status_subscription_create(
            subsc->nf_instance_id ? ogs_strdup(subsc->nf_instance_id) : NULL,
            session_id,
            event_list_from_subsc(subsc),
            subsc->notify_uri ? ogs_strdup(subsc->notify_uri) : NULL,
            subsc->notify_correlation_id ? ogs_strdup(subsc->notify_correlation_id) : NULL,
            subsc->expiry_time ? ogs_strdup(subsc->expiry_time) : NULL);
}

char *smf_mbs_ctx_subsc_uri(ogs_sbi_server_t *server, const smf_mbs_ctx_subsc_t *subsc)
{
    ogs_sbi_header_t header;

    if (!server)
        server = ogs_sbi_server_first();
    ogs_assert(server);

    memset(&header, 0, sizeof(header));
    header.service.name = (char *) OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION;
    header.api.version = (char *) OGS_SBI_API_V1;
    header.resource.component[0] = (char *) OGS_SBI_RESOURCE_NAME_MBS_SESSIONS;
    header.resource.component[1] = (char *) OGS_SBI_RESOURCE_NAME_CONTEXTS;
    header.resource.component[2] = (char *) OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS;
    header.resource.component[3] = subsc->id;

    return ogs_sbi_server_uri(server, &header);
}

/* The MBS service area of a part of an MBS session as the consumer gave it, NULL when it gave none */
static OpenAPI_mbs_service_area_t *build_service_area(const smf_mbs_sess_t *mbs_sess)
{
    cJSON *json = NULL;
    OpenAPI_mbs_service_area_t *area = NULL;

    if (!mbs_sess->mbs_service_area_json)
        return NULL;
    json = cJSON_Parse(mbs_sess->mbs_service_area_json);
    if (!json)
        return NULL;
    area = OpenAPI_mbs_service_area_parseFromJSON(json);
    cJSON_Delete(json);

    return area;
}

static bool same_mbs_session(const smf_mbs_sess_t *a, const smf_mbs_sess_t *b)
{
    if (a->tmgi && b->tmgi && a->tmgi->mbs_service_id && b->tmgi->mbs_service_id)
        return strcasecmp(a->tmgi->mbs_service_id, b->tmgi->mbs_service_id) == 0 &&
            ogs_plmn_id_mcc(&a->tmgi->plmn_id) == ogs_plmn_id_mcc(&b->tmgi->plmn_id) &&
            ogs_plmn_id_mnc(&a->tmgi->plmn_id) == ogs_plmn_id_mnc(&b->tmgi->plmn_id);
    return a == b;
}

/* One map entry for each MBS service area of the session, keyed by the Area Session ID.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.6.2.17. */
static OpenAPI_list_t *build_service_area_info_list(smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_list_t *list = NULL;
    smf_mbs_sess_t *part = NULL;

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, part) {
        OpenAPI_mbs_service_area_t *area;

        if (!same_mbs_session(part, mbs_sess) || part->release_triggered || !part->location_dependent)
            continue;
        area = build_service_area(part);
        if (!area)
            continue;
        if (!list)
            list = OpenAPI_list_create();
        OpenAPI_list_add(list, OpenAPI_map_create(ogs_msprintf("%u", part->area_session_id),
                OpenAPI_mbs_service_area_info_create(part->area_session_id, area)));
    }

    return list;
}

OpenAPI_mbs_context_info_t *smf_mbs_ctx_info_build(smf_mbs_sess_t *mbs_sess)
{
    bool has_ll_ssm;

    ogs_assert(mbs_sess);

    has_ll_ssm = mbs_sess->ll_ssm.dest_ip_addr.ipv4 || mbs_sess->ll_ssm.dest_ip_addr.ipv6;

    /* The answer names the service area of a local session, or the areas and their Area Session IDs.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.9.2. */
    return OpenAPI_mbs_context_info_create(
            mbs_sess->start_time ? ogs_strdup(mbs_sess->start_time) : NULL,
            true, mbs_sess->any_ue_ind,
            has_ll_ssm ? ogs_sbi_build_ssm(&mbs_sess->ll_ssm) : NULL,
            has_ll_ssm, mbs_sess->c_teid,
            false,
            mbs_sess->location_dependent ? NULL : build_service_area(mbs_sess),
            mbs_sess->location_dependent ? build_service_area_info_list(mbs_sess) : NULL);
}

OpenAPI_mbs_context_info_t *smf_mbs_ctx_info_build_for(smf_mbs_sess_t *mbs_sess, const char *nf_instance_id)
{
    OpenAPI_mbs_context_info_t *info = NULL;
    smf_mbs_leg_t *leg = NULL;

    ogs_assert(mbs_sess);

    /* Why: an MB-UPF may serve a part of the MBS service area only, and what it allocated (the low layer SSM, the common TEID) is of no
     * use to an NF that its data does not reach.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 6.2.3. */
    leg = smf_mbs_sess_leg_enter_for_consumer(mbs_sess, nf_instance_id);
    info = smf_mbs_ctx_info_build(mbs_sess);
    if (leg)
        smf_mbs_sess_leg_leave(mbs_sess);
    return info;
}

void smf_mbs_ctx_qos_snapshot(smf_mbs_sess_t *mbs_sess, smf_mbs_ctx_qos_snapshot_t *snapshot)
{
    smf_mbs_qos_flow_t *flow = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(snapshot);

    memset(snapshot, 0, sizeof(*snapshot));
    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow) {
        if (snapshot->num >= SMF_MBS_CTX_MAX_QOS_FLOWS)
            break;
        snapshot->flow[snapshot->num].qfi = flow->qfi;
        snapshot->flow[snapshot->num].five_qi = flow->five_qi;
        snapshot->flow[snapshot->num].arp_present = flow->arp_present;
        snapshot->flow[snapshot->num].arp_priority_level = flow->arp_priority_level;
        snapshot->flow[snapshot->num].arp_may_preempt = flow->arp_may_preempt;
        snapshot->flow[snapshot->num].arp_preemptable = flow->arp_preemptable;
        snapshot->flow[snapshot->num].gbr = flow->gbr;
        snapshot->flow[snapshot->num].mfbr = flow->mfbr;
        snapshot->flow[snapshot->num].gfbr = flow->gfbr;
        snapshot->flow[snapshot->num].has_priority_level = flow->has_priority_level;
        snapshot->flow[snapshot->num].priority_level = flow->priority_level;
        snapshot->flow[snapshot->num].has_aver_window = flow->has_aver_window;
        snapshot->flow[snapshot->num].aver_window = flow->aver_window;
        snapshot->flow[snapshot->num].has_max_data_burst_vol = flow->has_max_data_burst_vol;
        snapshot->flow[snapshot->num].max_data_burst_vol = flow->max_data_burst_vol;
        snapshot->flow[snapshot->num].dynamic_5qi = flow->dynamic_5qi;
        snapshot->flow[snapshot->num].delay_critical = flow->delay_critical;
        snapshot->flow[snapshot->num].packet_delay_budget = flow->packet_delay_budget;
        snapshot->flow[snapshot->num].per_scalar = flow->per_scalar;
        snapshot->flow[snapshot->num].per_exponent = flow->per_exponent;
        snapshot->num++;
    }
}

/* The QoS characteristics of the 5QI that differ from its table, or of a dynamically assigned one, and the bit rates of a GBR flow.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.6.2.21. */
static OpenAPI_qos_flow_profile_t *build_qos_flow_profile(const smf_mbs_qos_flow_t *flow, OpenAPI_arp_t *arp)
{
    OpenAPI_non_dynamic5_qi_t *non_dynamic = NULL;
    OpenAPI_dynamic5_qi_t *dynamic = NULL;
    OpenAPI_gbr_qos_flow_information_t *gbr = NULL;

    if (flow->dynamic_5qi) {
        char per[16];

        snprintf(per, sizeof(per), "%uE-%u", flow->per_scalar, flow->per_exponent);
        dynamic = OpenAPI_dynamic5_qi_create(
                !flow->gbr ? OpenAPI_qos_resource_type_NON_GBR :
                    flow->delay_critical ? OpenAPI_qos_resource_type_CRITICAL_GBR :
                        OpenAPI_qos_resource_type_NON_CRITICAL_GBR,
                flow->has_priority_level ? flow->priority_level : 1, flow->packet_delay_budget, ogs_strdup(per),
                flow->gbr, flow->has_aver_window ? flow->aver_window : 2000,
                flow->delay_critical && flow->has_max_data_burst_vol, flow->max_data_burst_vol,
                false, 0, false, 0, false, 0, false, 0);
    } else if (flow->has_priority_level || flow->has_aver_window || flow->has_max_data_burst_vol) {
        non_dynamic = OpenAPI_non_dynamic5_qi_create(flow->has_priority_level, flow->priority_level,
                flow->has_aver_window, flow->aver_window, flow->has_max_data_burst_vol, flow->max_data_burst_vol,
                false, 0, false, 0, false, 0);
    }
    /* the rates are the downlink ones; the uplink members that the model needs are left out of what is sent. The Maximum Packet Loss Rate
     * is the operator's for the 5QI, if there is one. Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.6.2.22. */
    if (flow->gbr) {
        uint16_t loss_rate = 0;
        bool has_loss_rate = smf_mbs_packet_loss_rate_of(flow->five_qi, &loss_rate);

        gbr = OpenAPI_gbr_qos_flow_information_create(ogs_sbi_bitrate_to_string(flow->mfbr, OGS_SBI_BITRATE_BPS),
                ogs_strdup("0 bps"), ogs_sbi_bitrate_to_string(flow->gfbr, OGS_SBI_BITRATE_BPS), ogs_strdup("0 bps"),
                OpenAPI_notification_control_NULL, has_loss_rate, loss_rate, false, 0, NULL, NULL);
    }

    return OpenAPI_qos_flow_profile_create(flow->five_qi, non_dynamic, dynamic, arp, gbr,
            OpenAPI_reflective_qo_s_attribute_NULL, OpenAPI_additional_qos_flow_info_NULL,
            OpenAPI_qos_monitoring_req_NULL, false, 0, false, NULL, false, NULL, false, 0, NULL, false, 0, false, 0);
}

static OpenAPI_qos_flow_add_modify_request_item_t *build_qos_flow_item(const smf_mbs_qos_flow_t *flow)
{
    OpenAPI_arp_t *arp = NULL;

    /* Why: the ARP is there when a flow is established and it is the one assigned to the flow: that of the flow, or for a flow that
     * was given none the one that the NG-RAN node is told (ngap-build.c), so that both are told the same.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.6.2.21: “This IE shall be present when establishing an MBS QoS flow; it may be present when modifying an MBS QoS flow. When present, this IE shall contain the Allocation and Retention Priority (ARP) assigned to the MBS QoS flow.” */
    arp = OpenAPI_arp_create(flow->arp_present ? flow->arp_priority_level : SMF_MBS_DEFAULT_ARP_PRIORITY_LEVEL,
            flow->arp_present && flow->arp_may_preempt ? OpenAPI_preemption_capability_MAY_PREEMPT :
                OpenAPI_preemption_capability_NOT_PREEMPT,
            flow->arp_present && flow->arp_preemptable ? OpenAPI_preemption_vulnerability_PREEMPTABLE :
                OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE);

    return OpenAPI_qos_flow_add_modify_request_item_create(flow->qfi, false, 0, NULL, NULL, NULL,
            build_qos_flow_profile(flow, arp), OpenAPI_qos_flow_access_type_NULL, NULL, NULL, NULL, false, 0);
}

/* A flow that is new or changed is to add or modify, one that is gone is to release; NULL if nothing changed.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.11.1. */
static OpenAPI_qos_info_t *build_qos_info(smf_mbs_sess_t *mbs_sess, const smf_mbs_ctx_qos_snapshot_t *before)
{
    OpenAPI_list_t *add_mod = NULL, *rel = NULL;
    smf_mbs_qos_flow_t *flow = NULL;
    int i;

    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow) {
        bool known = false, changed = false;

        for (i = 0; before && i < before->num; i++) {
            if (before->flow[i].qfi != flow->qfi)
                continue;
            known = true;
            changed = before->flow[i].gbr != flow->gbr || before->flow[i].mfbr != flow->mfbr ||
                before->flow[i].gfbr != flow->gfbr ||
                before->flow[i].has_priority_level != flow->has_priority_level ||
                (flow->has_priority_level && before->flow[i].priority_level != flow->priority_level) ||
                before->flow[i].has_aver_window != flow->has_aver_window ||
                (flow->has_aver_window && before->flow[i].aver_window != flow->aver_window) ||
                before->flow[i].has_max_data_burst_vol != flow->has_max_data_burst_vol ||
                (flow->has_max_data_burst_vol && before->flow[i].max_data_burst_vol != flow->max_data_burst_vol) ||
                before->flow[i].dynamic_5qi != flow->dynamic_5qi || before->flow[i].delay_critical != flow->delay_critical ||
                before->flow[i].packet_delay_budget != flow->packet_delay_budget ||
                before->flow[i].per_scalar != flow->per_scalar || before->flow[i].per_exponent != flow->per_exponent ||
                before->flow[i].five_qi != flow->five_qi ||
                before->flow[i].arp_present != flow->arp_present ||
                (flow->arp_present &&
                    (before->flow[i].arp_priority_level != flow->arp_priority_level ||
                     before->flow[i].arp_may_preempt != flow->arp_may_preempt ||
                     before->flow[i].arp_preemptable != flow->arp_preemptable));
            break;
        }
        if (known && !changed)
            continue;
        if (!add_mod)
            add_mod = OpenAPI_list_create();
        OpenAPI_list_add(add_mod, build_qos_flow_item(flow));
    }

    for (i = 0; before && i < before->num; i++) {
        bool kept = false;

        ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow)
            if (flow->qfi == before->flow[i].qfi)
                kept = true;
        if (kept)
            continue;
        if (!rel)
            rel = OpenAPI_list_create();
        {
            double *qfi = ogs_malloc(sizeof(double));

            ogs_assert(qfi);
            *qfi = before->flow[i].qfi;
            OpenAPI_list_add(rel, qfi);
        }
    }

    if (!add_mod && !rel)
        return NULL;

    return OpenAPI_qos_info_create(add_mod, rel);
}

OpenAPI_context_status_event_report_t *smf_mbs_ctx_event_report_build(smf_mbs_sess_t *mbs_sess,
        OpenAPI_context_status_event_type_e event_type, const smf_mbs_ctx_qos_snapshot_t *before)
{
    OpenAPI_qos_info_t *qos_info = NULL;
    OpenAPI_mbs_session_activity_status_e status_info = OpenAPI_mbs_session_activity_status_NULL;
    OpenAPI_mbs_service_area_t *area = NULL;
    OpenAPI_list_t *area_list = NULL;
    OpenAPI_multicast_transport_address_change_info_t *transport = NULL;
    OpenAPI_mbs_security_context_t *security = NULL;

    ogs_assert(mbs_sess);

    switch (event_type) {
    case OpenAPI_context_status_event_type_QOS_INFO:
        qos_info = build_qos_info(mbs_sess, before);
        if (!qos_info)
            return NULL;
        break;
    case OpenAPI_context_status_event_type_STATUS_INFO:
        /* a session created without an activity status counts as active */
        status_info = mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE ?
            OpenAPI_mbs_session_activity_status_INACTIVE : OpenAPI_mbs_session_activity_status_ACTIVE;
        break;
    case OpenAPI_context_status_event_type_SERVICE_AREA_INFO:
        if (mbs_sess->location_dependent) {
            area_list = build_service_area_info_list(mbs_sess);
            if (!area_list)
                return NULL;
        } else {
            area = build_service_area(mbs_sess);
            if (!area)
                return NULL;
        }
        break;
    case OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE:
        if (!mbs_sess->ll_ssm.dest_ip_addr.ipv4 && !mbs_sess->ll_ssm.dest_ip_addr.ipv6)
            return NULL;
        transport = OpenAPI_multicast_transport_address_change_info_create(ogs_sbi_build_ssm(&mbs_sess->ll_ssm),
                mbs_sess->c_teid, mbs_sess->location_dependent, mbs_sess->area_session_id);
        break;
    case OpenAPI_context_status_event_type_SESSION_RELEASE:
        break;
    case OpenAPI_context_status_event_type_SECURITY_INFO:
        /* The multicast session security context, when security protection is applied; with none there is
         * nothing to report.
         * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.6.2.17. */
        security = smf_mbs_security_context_copy(mbs_sess->security_context);
        if (!security)
            return NULL;
        break;
    default:
        return NULL;
    }

    return OpenAPI_context_status_event_report_create(event_type, ogs_sbi_gmtime_string(ogs_time_now()), qos_info,
            status_info, false, area, area_list, transport, security);
}

ogs_sbi_request_t *smf_mbs_ctx_subsc_build_notify(smf_mbs_ctx_subsc_t *subsc,
        OpenAPI_context_status_event_report_t *report)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_list_t *reports = NULL;
    OpenAPI_context_status_notify_req_data_t *ContextStatusNotifyReqData = NULL;

    ogs_assert(subsc);
    ogs_assert(report);

    if (!(subsc->events & SMF_MBS_CTX_EVENT(report->event_type)) || smf_mbs_ctx_subsc_is_expired(subsc) ||
            !subsc->notify_uri) {
        OpenAPI_context_status_event_report_free(report);
        return NULL;
    }

    /* The notification carries the correlation ID of the subscription and the report of the event.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.11.1. */
    reports = OpenAPI_list_create();
    OpenAPI_list_add(reports, report);
    ContextStatusNotifyReqData = OpenAPI_context_status_notify_req_data_create(reports,
            subsc->notify_correlation_id ? ogs_strdup(subsc->notify_correlation_id) : NULL);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *) OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = subsc->notify_uri;
    message.ContextStatusNotifyReqData = ContextStatusNotifyReqData;
    message.http.accept = (char *) (OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    OpenAPI_context_status_notify_req_data_free(ContextStatusNotifyReqData);

    return request;
}

OpenAPI_context_status_event_report_t *smf_mbs_ctx_event_report_build_for(smf_mbs_sess_t *mbs_sess,
        OpenAPI_context_status_event_type_e event_type, const smf_mbs_ctx_qos_snapshot_t *before, const char *nf_instance_id)
{
    OpenAPI_context_status_event_report_t *report = NULL;
    smf_mbs_leg_t *leg = NULL;

    ogs_assert(mbs_sess);

    /* only the multicast transport is of one MB-UPF; the other events are of the session */
    if (event_type == OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE)
        leg = smf_mbs_sess_leg_enter_for_consumer(mbs_sess, nf_instance_id);
    report = smf_mbs_ctx_event_report_build(mbs_sess, event_type, before);
    if (leg)
        smf_mbs_sess_leg_leave(mbs_sess);
    return report;
}

static void subscription_ended(smf_mbs_ctx_subsc_t *subsc);

void smf_mbs_ctx_report_event(smf_mbs_sess_t *mbs_sess, OpenAPI_context_status_event_type_e event_type,
        const smf_mbs_ctx_qos_snapshot_t *before)
{
    smf_mbs_ctx_subsc_t *subsc = NULL, *next = NULL;

    ogs_assert(mbs_sess);

    /* A broadcast MBS session has no multicast context, so nothing is reported for it.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.9.1. */
    if (ogs_strcasecmp(mbs_sess->service_type, "MULTICAST") != 0)
        return;

    ogs_list_for_each_safe(&smf_self()->smf_mbs_ctx_subsc_list, next, subsc) {
        OpenAPI_context_status_event_report_t *report;
        ogs_sbi_request_t *request;

        if (!smf_mbs_ctx_subsc_is_about(subsc, mbs_sess))
            continue;
        /* An expired subscription is not kept.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.6.2.13. */
        if (smf_mbs_ctx_subsc_is_expired(subsc)) {
            subscription_ended(subsc);
            continue;
        }
        if (!(subsc->events & SMF_MBS_CTX_EVENT(event_type)))
            continue;
        report = smf_mbs_ctx_event_report_build_for(mbs_sess, event_type, before, subsc->nf_instance_id);
        if (!report)
            continue;
        request = smf_mbs_ctx_subsc_build_notify(subsc, report);
        if (!request)
            continue;
        if (!smf_sbi_send_mbs_context_status_notify(subsc, request))
            ogs_error("MBS Session ContextStatusNotify to [%s] could not be sent", subsc->notify_uri);
        ogs_sbi_request_free(request);
        /* a One-time Reporting subscription of the event reports it once */
        if (subsc->one_time & SMF_MBS_CTX_EVENT(event_type)) {
            subsc->events &= ~SMF_MBS_CTX_EVENT(event_type);
            subsc->one_time &= ~SMF_MBS_CTX_EVENT(event_type);
        }
    }
}

bool smf_mbs_sess_is_last_part(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_sess_t *part = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, part)
        if (part != mbs_sess && same_mbs_session(part, mbs_sess) && !part->release_triggered)
            return false;
    return true;
}

void smf_mbs_ctx_report_release(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_ctx_subsc_t *subsc = NULL, *next = NULL;

    ogs_assert(mbs_sess);

    if (ogs_strcasecmp(mbs_sess->service_type, "MULTICAST") != 0)
        return;

    /* the MBS session is released with its last part */
    if (!smf_mbs_sess_is_last_part(mbs_sess))
        return;

    smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_SESSION_RELEASE, NULL);

    /* the subscriptions end with the session */
    ogs_list_for_each_safe(&smf_self()->smf_mbs_ctx_subsc_list, next, subsc)
        if (smf_mbs_ctx_subsc_is_about(subsc, mbs_sess))
            smf_mbs_ctx_subsc_remove(subsc);
}

/*
 * The sessions that the subscription is about are told whether an SMF is left that is subscribed to their context (\p except is a
 * subscription that is going, which is not counted).
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.2.2.
 */
static void subscribers_changed(const smf_mbs_ctx_subsc_t *about, const smf_mbs_ctx_subsc_t *except)
{
    smf_mbs_sess_t *mbs_sess = NULL, *next = NULL;

    ogs_list_for_each_safe(&smf_self()->smf_mbs_sess_list, next, mbs_sess) {
        smf_mbs_ctx_subsc_t *other = NULL;
        bool none = true;

        if (mbs_sess->release_triggered || !smf_mbs_ctx_subsc_is_about(about, mbs_sess))
            continue;
        ogs_list_for_each(&smf_self()->smf_mbs_ctx_subsc_list, other) {
            if (other != except && smf_mbs_ctx_subsc_is_about(other, mbs_sess) && !smf_mbs_ctx_subsc_is_expired(other)) {
                none = false;
                break;
            }
        }
        smf_mbs_sess_subscribers_changed(mbs_sess, none);
    }
}

/* A subscription that ends before its session does */
static void subscription_ended(smf_mbs_ctx_subsc_t *subsc)
{
    subscribers_changed(subsc, subsc);
    smf_mbs_ctx_subsc_remove(subsc);
}

/* The MBS session the request names, by TMGI or SSM; an unknown one is a 404 UNKNOWN_MBS_SESSION.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.3.6.3.1. */
static smf_mbs_sess_t *find_session(OpenAPI_mbs_session_id_t *id)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    if (id->tmgi) {
        ogs_tmgi_t tmgi;

        memset(&tmgi, 0, sizeof(tmgi));
        ogs_sbi_parse_tmgi(&tmgi, id->tmgi);
        if (tmgi.mbs_service_id)
            mbs_sess = smf_mbs_sess_find_by_tmgi(&tmgi);
    } else if (id->ssm) {
        ogs_ssm_t ssm;

        memset(&ssm, 0, sizeof(ssm));
        if (ogs_sbi_parse_ssm(&ssm, id->ssm))
            mbs_sess = smf_mbs_sess_find_by_ssm(&ssm);
    }
    if (mbs_sess && (mbs_sess->release_triggered || ogs_strcasecmp(mbs_sess->service_type, "MULTICAST") != 0))
        mbs_sess = NULL;

    return mbs_sess;
}

/* The immediate reports ask for the current status of the events; MULT_TRANS_ADD_CHANGE has none.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.9.2. */
static OpenAPI_list_t *build_immediate_reports(smf_mbs_sess_t *mbs_sess, uint32_t immediate, uint32_t *reported)
{
    OpenAPI_list_t *list = NULL;
    int type;

    *reported = 0;
    for (type = 1; type < 32; type++) {
        OpenAPI_context_status_event_report_t *report;

        if (!(immediate & SMF_MBS_CTX_EVENT(type)) || type == OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE ||
                type == OpenAPI_context_status_event_type_SESSION_RELEASE)
            continue;
        report = smf_mbs_ctx_event_report_build(mbs_sess, type, NULL);
        if (!report)
            continue;
        if (!list)
            list = OpenAPI_list_create();
        OpenAPI_list_add(list, report);
        *reported |= SMF_MBS_CTX_EVENT(type);
    }

    return list;
}

bool smf_nmbsmf_handle_context_status_subscribe(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    OpenAPI_context_status_subscription_t *request = NULL;
    OpenAPI_context_status_subscribe_rsp_data_t *RspData = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_ctx_subsc_t *subsc = NULL;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    uint32_t events, one_time, immediate, reported = 0;
    bool unsupported = false;
    ogs_tmgi_t tmgi;
    ogs_ssm_t ssm;
    OpenAPI_list_t *reports = NULL;
    char *uri = NULL;

    ogs_assert(stream);
    ogs_assert(message);

    /* The request must name the consumer, the MBS session, the events and the notification URI.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.9.2. */
    if (!message->ContextStatusSubscribeReqData || !message->ContextStatusSubscribeReqData->subscription) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Bad Request",
                "Requested MBS Session ContextStatusSubscribe failed, no subscription", NMBSMF_MBSSESSION_MANDATORY_IE_MISSING);
        return false;
    }
    request = message->ContextStatusSubscribeReqData->subscription;

    if (!request->nfc_instance_id || !request->mbs_session_id || !request->event_list ||
            request->event_list->count == 0 || !request->notify_uri) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Bad Request",
                "Requested MBS Session ContextStatusSubscribe failed, [nfcInstanceId], [mbsSessionId], [eventList] and "
                "[notifyUri] are mandatory", NMBSMF_MBSSESSION_MANDATORY_IE_MISSING);
        return false;
    }

    events = smf_mbs_ctx_subsc_events_from_list(request->event_list, &one_time, &immediate, &unsupported);
    if (!events) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Error input parameters",
                "Requested MBS Session ContextStatusSubscribe failed, none of the events of [eventList] can be reported",
                NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        return false;
    }

    if (request->expiry_time && !smf_is_date_time(request->expiry_time)) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Error input parameters",
                "Requested MBS Session ContextStatusSubscribe failed, [expiryTime] is not a date-time",
                NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        return false;
    }

    mbs_sess = find_session(request->mbs_session_id);
    if (!mbs_sess) {
        /* Why: the MB-SMF that is told of another one of its NF set that holds the session redirects the request there.
         * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.3.6.3.1. */
        if (smf_mbs_redirect_answer(stream, message, false))
            return false;
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, message, "Not Found",
                "Requested MBS Session ContextStatusSubscribe failed, the multicast MBS session is not known",
                NMBSMF_MBSESSION_UNKNOWN_MBS_SESSION);
        return false;
    }

    /* the subscription is about the MBS session, whichever way the request named it */
    memset(&tmgi, 0, sizeof(tmgi));
    memset(&ssm, 0, sizeof(ssm));
    if (request->mbs_session_id->tmgi)
        ogs_sbi_parse_tmgi(&tmgi, request->mbs_session_id->tmgi);
    else
        ogs_sbi_parse_ssm(&ssm, request->mbs_session_id->ssm);

    subsc = smf_mbs_ctx_subsc_add(request->mbs_session_id->tmgi ? &tmgi : NULL,
            request->mbs_session_id->tmgi ? NULL : &ssm, events, one_time, request->notify_uri,
            request->notify_correlation_id, request->expiry_time, request->nfc_instance_id);
    if (!subsc) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Error input parameters",
                "Requested MBS Session ContextStatusSubscribe failed, [notifyUri] is not a URI to notify",
                NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        return false;
    }

    subscribers_changed(subsc, NULL);

    /* An event reported at once in a One-time Reporting subscription is not reported again.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.9.2. */
    reports = build_immediate_reports(mbs_sess, immediate, &reported);
    subsc->events &= ~(reported & subsc->one_time);
    subsc->one_time &= ~reported;

    /* The answer is 201 Created with the Location of the subscription and its representation.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.9.2. */
    memset(&sendmsg, 0, sizeof(sendmsg));
    uri = smf_mbs_ctx_subsc_uri(ogs_sbi_server_from_stream(stream), subsc);
    sendmsg.http.location = uri;
    /* the subscription as asked for is what the response represents (events that stay one-time reported are listed) */
    RspData = OpenAPI_context_status_subscribe_rsp_data_create(smf_mbs_ctx_subsc_build(subsc), reports,
            smf_mbs_ctx_info_build_for(mbs_sess, request->nfc_instance_id));
    sendmsg.ContextStatusSubscribeRspData = RspData;

    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_CREATED);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    OpenAPI_context_status_subscribe_rsp_data_free(RspData);
    ogs_free(uri);

    return true;
}

static bool path_has_prefix(const char *path, const char *const *attributes, size_t num)
{
    size_t i;

    for (i = 0; i < num; i++) {
        size_t len = strlen(attributes[i]);

        if (strncmp(path, attributes[i], len) == 0 && (path[len] == '\0' || path[len] == '/'))
            return true;
    }
    return false;
}

/* Only the consumer, the URI, the events, the correlation ID and the expiry time can be modified.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.9.3. */
static bool ctx_path_is_modifiable(const char *path)
{
    static const char *const attributes[] = { "/nfcInstanceId", "/eventList", "/notifyUri", "/notifyCorrelationId",
        "/expiryTime" };

    return path_has_prefix(path, attributes, OGS_ARRAY_SIZE(attributes));
}

static bool ctx_path_is_fixed(const char *path)
{
    static const char *const attributes[] = { "/mbsSessionId" };

    return path_has_prefix(path, attributes, OGS_ARRAY_SIZE(attributes));
}

bool smf_nmbsmf_handle_context_status_subscribe_patch(
        smf_mbs_ctx_subsc_t *subsc, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    OpenAPI_lnode_t *node;
    OpenAPI_list_t *modifications = NULL;
    OpenAPI_context_status_subscription_t *answer = NULL;
    cJSON *doc = NULL, *member = NULL, *event = NULL;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    const char *err = NULL;
    uint32_t events = 0, one_time = 0;
    const char *notify_uri = NULL, *correlation_id = NULL, *expiry_time = NULL, *nf_instance_id = NULL;
    bool ok = false;

    ogs_assert(subsc);
    ogs_assert(stream);
    ogs_assert(message);

    if (smf_mbs_ctx_subsc_is_expired(subsc)) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, message, "Not Found",
                "Requested MBS Session ContextStatusSubscribe update failed, the subscription is no longer there", NULL);
        return false;
    }

    if (!message->PatchItemList) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Missing patch list",
                "Requested MBS Session ContextStatusSubscribe update failed, no patch list provided", "INVALID_MSG_FORMAT");
        return false;
    }

    modifications = OpenAPI_list_create();
    OpenAPI_list_for_each(message->PatchItemList, node) {
        OpenAPI_patch_item_t *item = node->data;

        if (!item || !item->path || !item->op) {
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Malformed patch list",
                    "Requested MBS Session ContextStatusSubscribe update failed, patch list malformed",
                    "INVALID_MSG_FORMAT");
            goto done;
        }
        if (ctx_path_is_fixed(item->path)) {
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, message, "Update forbidden",
                    "Requested MBS Session ContextStatusSubscribe update failed, update not allowed for one or more "
                    "field paths", "MODIFICATION_NOT_ALLOWED");
            goto done;
        }
        if (!ctx_path_is_modifiable(item->path)) {
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Update path not found",
                    "Requested MBS Session ContextStatusSubscribe update failed, patch path not recognised",
                    "INVALID_MSG_FORMAT");
            goto done;
        }
        OpenAPI_list_add(modifications, item);
    }

    /* the representation the consumer holds, restricted to what it may modify */
    doc = cJSON_CreateObject();
    {
        cJSON *array = cJSON_CreateArray();
        int type;

        for (type = 1; type < 32; type++) {
            if (subsc->events & SMF_MBS_CTX_EVENT(type)) {
                cJSON *entry = cJSON_CreateObject();

                cJSON_AddStringToObject(entry, "eventType", OpenAPI_context_status_event_type_ToString(type));
                cJSON_AddStringToObject(entry, "reportingMode", (subsc->one_time & SMF_MBS_CTX_EVENT(type)) ?
                        "ONE_TIME" : "CONTINUOUS");
                cJSON_AddItemToArray(array, entry);
            }
        }
        cJSON_AddItemToObject(doc, "eventList", array);
    }
    if (subsc->nf_instance_id)
        cJSON_AddStringToObject(doc, "nfcInstanceId", subsc->nf_instance_id);
    cJSON_AddStringToObject(doc, "notifyUri", subsc->notify_uri);
    if (subsc->notify_correlation_id)
        cJSON_AddStringToObject(doc, "notifyCorrelationId", subsc->notify_correlation_id);
    if (subsc->expiry_time)
        cJSON_AddStringToObject(doc, "expiryTime", subsc->expiry_time);

    err = smf_json_patch_apply(doc, modifications);
    if (err) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Update failed", err,
                "INVALID_MSG_FORMAT");
        goto done;
    }

    /* the result is checked as a subscription request is: the events that can be reported, a URI to notify, a date-time */
    member = cJSON_GetObjectItemCaseSensitive(doc, "eventList");
    if (!cJSON_IsArray(member) || cJSON_GetArraySize(member) == 0) {
        err = "[eventList] has no event";
    } else {
        cJSON_ArrayForEach(event, member) {
            cJSON *type = cJSON_GetObjectItemCaseSensitive(event, "eventType");
            cJSON *mode = cJSON_GetObjectItemCaseSensitive(event, "reportingMode");
            OpenAPI_context_status_event_type_e t = OpenAPI_context_status_event_type_NULL;

            if (cJSON_IsString(type)) {
                t = OpenAPI_context_status_event_type_FromString(type->valuestring);
                if (t > OpenAPI_context_status_event_type_NULL && (SMF_MBS_CTX_EVENT(t) & SMF_MBS_CTX_SUPPORTED_EVENTS)) {
                    events |= SMF_MBS_CTX_EVENT(t);
                    if (cJSON_IsString(mode) && strcmp(mode->valuestring, "ONE_TIME") == 0)
                        one_time |= SMF_MBS_CTX_EVENT(t);
                } else {
                    err = "an event of [eventList] cannot be reported";
                }
            } else {
                err = "an entry of [eventList] has no [eventType]";
            }
        }
    }
    member = cJSON_GetObjectItemCaseSensitive(doc, "notifyUri");
    if (!err && !cJSON_IsString(member))
        err = "[notifyUri] is not a URI";
    else if (!err)
        notify_uri = member->valuestring;
    member = cJSON_GetObjectItemCaseSensitive(doc, "notifyCorrelationId");
    if (!err && member && !cJSON_IsString(member))
        err = "[notifyCorrelationId] is not a string";
    else if (!err && member)
        correlation_id = member->valuestring;
    member = cJSON_GetObjectItemCaseSensitive(doc, "nfcInstanceId");
    if (!err && member && !cJSON_IsString(member))
        err = "[nfcInstanceId] is not a string";
    else if (!err && member)
        nf_instance_id = member->valuestring;
    member = cJSON_GetObjectItemCaseSensitive(doc, "expiryTime");
    if (!err && member && (!cJSON_IsString(member) || !smf_is_date_time(member->valuestring)))
        err = "[expiryTime] is not a date-time";
    else if (!err && member)
        expiry_time = member->valuestring;

    if (err) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Error input parameters", err,
                NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        goto done;
    }

    if (strcmp(notify_uri, subsc->notify_uri) != 0 && !smf_mbs_ctx_subsc_set_notify_uri(subsc, notify_uri)) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Error input parameters",
                "[notifyUri] is not a URI to notify", NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        goto done;
    }
    subsc->events = events;
    subsc->one_time = one_time;
    if (subsc->notify_correlation_id) {
        ogs_free(subsc->notify_correlation_id);
        subsc->notify_correlation_id = NULL;
    }
    if (correlation_id)
        subsc->notify_correlation_id = ogs_strdup(correlation_id);
    if (subsc->nf_instance_id) {
        ogs_free(subsc->nf_instance_id);
        subsc->nf_instance_id = NULL;
    }
    if (nf_instance_id)
        subsc->nf_instance_id = ogs_strdup(nf_instance_id);
    if (subsc->expiry_time) {
        ogs_free(subsc->expiry_time);
        subsc->expiry_time = NULL;
    }
    if (expiry_time)
        subsc->expiry_time = ogs_strdup(expiry_time);

    /* The answer is 200 OK with the modified subscription.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.9.3. */
    memset(&sendmsg, 0, sizeof(sendmsg));
    answer = smf_mbs_ctx_subsc_build(subsc);
    sendmsg.ContextStatusSubscription = answer;
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    OpenAPI_context_status_subscription_free(answer);
    ok = true;

done:
    if (doc)
        cJSON_Delete(doc);
    if (modifications)
        OpenAPI_list_free(modifications);
    return ok;
}

bool smf_nmbsmf_handle_context_status_unsubscribe(
        smf_mbs_ctx_subsc_t *subsc, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(subsc);
    ogs_assert(stream);
    ogs_assert(message);

    subscription_ended(subsc);

    /* The answer is 204 No Content.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.10.1. */
    memset(&sendmsg, 0, sizeof(sendmsg));
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    return true;
}
