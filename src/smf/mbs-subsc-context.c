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

#include "mbs-subsc-context.h"
#include "mbs-activity.h"
#include "mbs-qos.h"
#include "mbs-redirect.h"
#include "mbs-sbi.h"
#include "mbs-update.h"
#include "nmbsmf-handler.h"
#include "sbi-path.h"

typedef struct context_subsc_s {
    ogs_lnode_t lnode;

    char *id;                                       /* subscriptionId */
    ogs_pool_id_t mbs_sess_id;                      /* the MBS session, or one part of it */
    OpenAPI_context_status_subscription_t *data;    /* its representation, with the events that can be reported */
    uint32_t events;                                /* those events, less those of one time that are reported */
    ogs_sbi_client_t *client;                       /* of the notification URI */
} context_subsc_t;

static OGS_LIST(subsc_list);
static uint32_t next_subsc_id = 0;

static void unsubscribe(context_subsc_t *subsc);

static void subsc_remove(context_subsc_t *subsc)
{
    ogs_list_remove(&subsc_list, subsc);
    OpenAPI_context_status_subscription_free(subsc->data);
    ogs_free(subsc->id);
    ogs_free(subsc);
}

static bool subsc_is_expired(const context_subsc_t *subsc)
{
    ogs_time_t expiry;

    return subsc->data->expiry_time && ogs_sbi_time_from_string(&expiry, subsc->data->expiry_time) &&
        expiry <= ogs_time_now();
}

/* TS 29.532 V19.3.0 clause 5.3.2.9.2: "Once the subscription expires, if the NF Service Consumer wants to keep receiving
 * notifications, it shall create a new subscription in the MB-SMF." */
static void remove_expired(void)
{
    context_subsc_t *subsc = NULL, *next = NULL;

    ogs_list_for_each_safe(&subsc_list, next, subsc)
        if (subsc_is_expired(subsc))
            unsubscribe(subsc);
}

/* The SMF is subscribed no more to an MBS session that goes on */
static void unsubscribe(context_subsc_t *subsc)
{
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(subsc->mbs_sess_id);

    subsc_remove(subsc);
    if (mbs_sess)
        smf_mbs_sess_smfs_changed(mbs_sess);
}

static context_subsc_t *subsc_find(const char *id)
{
    context_subsc_t *subsc = NULL;

    ogs_list_for_each(&subsc_list, subsc)
        if (strcmp(subsc->id, id) == 0)
            return subsc;
    return NULL;
}

/* === The context of an MBS session === */

/* Whether \p a is \p b or another part of the same location dependent MBS session */
static bool is_same_mbs_session(const smf_mbs_sess_t *a, const smf_mbs_sess_t *b)
{
    if (a == b)
        return true;
    if (a->tmgi || b->tmgi)
        return a->tmgi == b->tmgi;
    return a->ssm && b->ssm && ogs_ssm_equal(a->ssm, b->ssm);
}

/* Whether a part of an MBS session is there to be joined: created, and not being released */
static bool is_in_service(const smf_mbs_sess_t *mbs_sess)
{
    return mbs_sess->served && !mbs_sess->release_triggered;
}

bool smf_mbs_context_is_subscribed(const smf_mbs_sess_t *mbs_sess)
{
    context_subsc_t *subsc = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&subsc_list, subsc) {
        smf_mbs_sess_t *subscribed = smf_mbs_sess_find_by_id(subsc->mbs_sess_id);

        if (subscribed && is_same_mbs_session(subscribed, mbs_sess))
            return true;
    }
    return false;
}

/* A part of the MBS session of \p mbs_sess in service, other than \p except */
static smf_mbs_sess_t *find_part_in_service(const smf_mbs_sess_t *mbs_sess, const smf_mbs_sess_t *except)
{
    smf_mbs_sess_t *part = NULL;

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, part)
        if (part != except && is_in_service(part) && is_same_mbs_session(part, mbs_sess))
            return part;
    return NULL;
}

/* TS 29.532 V19.3.0 table 6.2.6.2.17-1: “one map entry shall be provided for each MBS Service Area served by the MBS
 * session. The key of the map shall be the areaSessionId.” */
static OpenAPI_list_t *build_area_info_list(const smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_list_t *list = OpenAPI_list_create();
    smf_mbs_sess_t *part = NULL;

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, part) {
        if (!is_in_service(part) || !is_same_mbs_session(part, mbs_sess) || !part->mbs_service_area)
            continue;
        OpenAPI_list_add(list, OpenAPI_map_create(ogs_msprintf("%u", part->area_session_id),
                    OpenAPI_mbs_service_area_info_create(part->area_session_id,
                        ogs_sbi_build_mbs_service_area(part->mbs_service_area))));
    }
    return list;
}

/* The highest maxDataBurstVol; above it, extMaxDataBurstVol (TS 29.571 MaxDataBurstVol, ExtMaxDataBurstVol) */
#define MAX_DATA_BURST_VOL 4095

static OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *build_flow(const smf_mbs_qos_flow_t *flow)
{
    OpenAPI_nmbsmf_gbr_qos_flow_information_t *gbr = NULL;
    OpenAPI_non_dynamic5_qi_t *non_dynamic = NULL;
    OpenAPI_dynamic5_qi_t *dynamic = NULL;
    /* as in the N2 information of the session when the AF gave no ARP */
    OpenAPI_arp_t *arp = OpenAPI_arp_create(
            flow->arp_present ? flow->arp_priority_level : 8,
            flow->arp_present && flow->arp_may_preempt ?
                OpenAPI_preemption_capability_MAY_PREEMPT : OpenAPI_preemption_capability_NOT_PREEMPT,
            flow->arp_present && flow->arp_preemptable ?
                OpenAPI_preemption_vulnerability_PREEMPTABLE : OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE);

    if (flow->gbr) {
        int max_packet_loss_rate = 0;
        bool has_max_packet_loss_rate = smf_mbs_qos_flow_max_packet_loss_rate(flow, &max_packet_loss_rate);
        gbr = OpenAPI_nmbsmf_gbr_qos_flow_information_create(
                ogs_sbi_bitrate_to_string(flow->mfbr, OGS_SBI_BITRATE_BPS),
                ogs_sbi_bitrate_to_string(flow->gfbr, OGS_SBI_BITRATE_BPS), has_max_packet_loss_rate, max_packet_loss_rate);
    }

    if (flow->dynamic_5qi)
        dynamic = OpenAPI_dynamic5_qi_create(!flow->gbr ? OpenAPI_qos_resource_type_NON_GBR :
                    flow->delay_critical ? OpenAPI_qos_resource_type_CRITICAL_GBR :
                    OpenAPI_qos_resource_type_NON_CRITICAL_GBR,
                flow->priority_level, flow->packet_delay_budget,
                ogs_msprintf("%uE-%u", flow->packet_error_scalar, flow->packet_error_exponent),
                flow->aver_window_present, flow->aver_window,
                flow->max_data_burst_vol_present && flow->max_data_burst_vol <= MAX_DATA_BURST_VOL,
                flow->max_data_burst_vol,
                flow->max_data_burst_vol_present && flow->max_data_burst_vol > MAX_DATA_BURST_VOL,
                flow->max_data_burst_vol, false, 0, false, 0, false, 0);
    else if (flow->priority_level || flow->aver_window_present || flow->max_data_burst_vol_present)
        non_dynamic = OpenAPI_non_dynamic5_qi_create(flow->priority_level != 0, flow->priority_level,
                flow->aver_window_present, flow->aver_window,
                flow->max_data_burst_vol_present && flow->max_data_burst_vol <= MAX_DATA_BURST_VOL,
                flow->max_data_burst_vol,
                flow->max_data_burst_vol_present && flow->max_data_burst_vol > MAX_DATA_BURST_VOL,
                flow->max_data_burst_vol, false, 0, false, 0);

    return OpenAPI_nmbsmf_qos_flow_add_modify_request_item_create(flow->qfi,
            OpenAPI_nmbsmf_qos_flow_profile_create(flow->five_qi, non_dynamic, dynamic, arp, gbr));
}

/* Whether the change \p flows added or modified \p flow */
static bool flow_is_changed(const smf_mbs_flow_change_t *flows, const smf_mbs_qos_flow_t *flow)
{
    int i;

    for (i = 0; i < flows->num_added; i++)
        if (flows->added[i] == flow->pdr)
            return true;
    for (i = 0; i < flows->num_modified; i++)
        if (flows->modified_qfi[i] == flow->qfi)
            return true;
    return false;
}

/* NULL when there is no flow to tell of */
static OpenAPI_qos_info_t *build_qos_info(smf_mbs_sess_t *mbs_sess, const smf_mbs_flow_change_t *flows)
{
    OpenAPI_list_t *add_mod = OpenAPI_list_create(), *released = OpenAPI_list_create();
    smf_mbs_qos_flow_t *flow = NULL;
    int i;

    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow)
        if (!flows || flow_is_changed(flows, flow))
            OpenAPI_list_add(add_mod, build_flow(flow));
    for (i = 0; flows && i < flows->num_removed; i++) {
        double *qfi = ogs_calloc(1, sizeof(*qfi));

        ogs_assert(qfi);
        *qfi = flows->removed[i].qfi;
        OpenAPI_list_add(released, qfi);
    }

    if (add_mod->count == 0) {
        OpenAPI_list_free(add_mod);
        add_mod = NULL;
    }
    if (released->count == 0) {
        OpenAPI_list_free(released);
        released = NULL;
    }
    return add_mod || released ? OpenAPI_qos_info_create(add_mod, released) : NULL;
}

static bool has_multicast_transport(const smf_mbs_sess_t *mbs_sess)
{
    return mbs_sess->upf->ll_ssm.dest_ip_addr.ipv4 || mbs_sess->upf->ll_ssm.dest_ip_addr.ipv6;
}

/* === Reports === */

/* The report of an event with the information it has now; NULL when there is none */
static OpenAPI_context_status_event_report_t *build_report(smf_mbs_sess_t *mbs_sess,
        OpenAPI_context_status_event_type_e type, const smf_mbs_flow_change_t *flows)
{
    OpenAPI_qos_info_t *qos_info = NULL;
    OpenAPI_mbs_session_activity_status_e status = OpenAPI_mbs_session_activity_status_NULL;
    OpenAPI_mbs_service_area_t *area = NULL;
    OpenAPI_list_t *area_info_list = NULL;
    OpenAPI_multicast_transport_address_change_info_t *transport = NULL;
    OpenAPI_mbs_security_context_t *security_context = NULL;

    switch (type) {
    case OpenAPI_context_status_event_type_QOS_INFO:
        qos_info = build_qos_info(mbs_sess, flows);
        if (!qos_info)
            return NULL;
        break;
    case OpenAPI_context_status_event_type_STATUS_INFO:
        status = mbs_sess->activity_status;
        if (!status)
            return NULL;
        break;
    case OpenAPI_context_status_event_type_SERVICE_AREA_INFO:
        if (!mbs_sess->mbs_service_area)
            return NULL;
        if (mbs_sess->location_dependent)
            area_info_list = build_area_info_list(mbs_sess);
        else
            area = ogs_sbi_build_mbs_service_area(mbs_sess->mbs_service_area);
        break;
    case OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE:
        if (!has_multicast_transport(mbs_sess))
            return NULL;
        transport = OpenAPI_multicast_transport_address_change_info_create(ogs_sbi_build_ssm(&mbs_sess->upf->ll_ssm),
                mbs_sess->upf->c_teid, mbs_sess->location_dependent, mbs_sess->area_session_id);
        break;
    case OpenAPI_context_status_event_type_SECURITY_INFO:
        if (!mbs_sess->mbs_security_context)
            return NULL;
        security_context = OpenAPI_mbs_security_context_copy(NULL, mbs_sess->mbs_security_context);
        break;
    case OpenAPI_context_status_event_type_SESSION_RELEASE:
        break;
    default:
        return NULL;
    }

    return OpenAPI_context_status_event_report_create(type, ogs_sbi_gmtime_string(ogs_time_now()), qos_info, status, false,
            area, area_info_list, transport, security_context);
}

static void notified(uint32_t subsc_id, ogs_sbi_message_t *message, const char *location)
{
    char id[16];
    context_subsc_t *subsc = NULL;

    if (message && message->res_status != OGS_SBI_HTTP_STATUS_NO_CONTENT)
        ogs_error("ContextStatusNotify failed [%d]", message->res_status);
    ogs_snprintf(id, sizeof(id), "%u", subsc_id);
    subsc = subsc_find(id);
    if (!subsc)
        return;
    if (message && smf_mbs_sbi_subscription_is_unknown(message)) {
        ogs_warn("The subscription [%s] is not known at [%s] any more: removed", id, subsc->data->notify_uri);
        unsubscribe(subsc);
        return;
    }

    /* moved permanently: the next ones go there */
    if (location) {
        ogs_free(subsc->data->notify_uri);
        subsc->data->notify_uri = ogs_strdup(location);
        subsc->client = ogs_sbi_client_from_uri(location);
    }
}

static void notify(const context_subsc_t *subsc, OpenAPI_list_t *reports)
{
    OpenAPI_context_status_notify_req_data_t notification;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    memset(&notification, 0, sizeof(notification));
    notification.report_list = reports;
    notification.notify_correlation_id = subsc->data->notify_correlation_id;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = subsc->data->notify_uri;
    message.ContextStatusNotifyReqData = &notification;
    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    if (request)
        ogs_sbi_peer_info_set_source(request, ogs_sbi_self()->collocated_instance);
    if (!request || !smf_mbs_sbi_send(subsc->client, request, false, notified, strtoul(subsc->id, NULL, 10)))
        ogs_error("ContextStatusNotify to [%s] could not be sent", subsc->data->notify_uri);
}

static OpenAPI_context_status_event_t *subsc_event(const context_subsc_t *subsc, int type)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(subsc->data->event_list, node) {
        OpenAPI_context_status_event_t *event = node->data;

        if ((int)event->event_type == type)
            return event;
    }
    return NULL;
}

/* The reports of \p events that the subscription is still to get; NULL when there is none. An event of one time is done
 * with its report. */
static OpenAPI_list_t *take_reports(context_subsc_t *subsc, smf_mbs_sess_t *mbs_sess, uint32_t events,
        const smf_mbs_flow_change_t *flows)
{
    OpenAPI_list_t *reports = OpenAPI_list_create();
    int type;

    for (type = 1; type < 32; type++) {
        OpenAPI_context_status_event_report_t *report = NULL;

        if (!(events & subsc->events & SMF_MBS_EVENT(type)))
            continue;
        report = build_report(mbs_sess, type, flows);
        if (!report)
            continue;
        OpenAPI_list_add(reports, report);
        if (subsc_event(subsc, type)->reporting_mode == OpenAPI_reporting_mode_ONE_TIME)
            subsc->events &= ~SMF_MBS_EVENT(type);
    }
    if (reports->count == 0) {
        OpenAPI_list_free(reports);
        return NULL;
    }
    return reports;
}

static void free_reports(OpenAPI_list_t *reports)
{
    OpenAPI_lnode_t *node = NULL;

    if (!reports)
        return;
    OpenAPI_list_for_each(reports, node)
        OpenAPI_context_status_event_report_free(node->data);
    OpenAPI_list_free(reports);
}

void smf_mbs_context_report(smf_mbs_sess_t *mbs_sess, uint32_t events, const smf_mbs_flow_change_t *flows)
{
    context_subsc_t *subsc = NULL;

    ogs_assert(mbs_sess);

    remove_expired();
    ogs_list_for_each(&subsc_list, subsc) {
        smf_mbs_sess_t *subscribed = smf_mbs_sess_find_by_id(subsc->mbs_sess_id);
        OpenAPI_list_t *reports = NULL;

        if (!subscribed || !is_same_mbs_session(subscribed, mbs_sess))
            continue;
        reports = take_reports(subsc, mbs_sess, events, flows);
        if (!reports)
            continue;
        notify(subsc, reports);
        free_reports(reports);
    }
}

void smf_mbs_context_report_release(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_sess_t *part = NULL;

    ogs_assert(mbs_sess);

    if (!mbs_sess->served)
        return;
    part = find_part_in_service(mbs_sess, mbs_sess);
    if (part)
        smf_mbs_context_report(part, SMF_MBS_CONTEXT_EVENT(SERVICE_AREA_INFO), NULL);
    else
        smf_mbs_context_report(mbs_sess, SMF_MBS_CONTEXT_EVENT(SESSION_RELEASE), NULL);
}

void smf_mbs_context_subsc_session_removed(smf_mbs_sess_t *mbs_sess)
{
    context_subsc_t *subsc = NULL, *next = NULL;
    smf_mbs_sess_t *part = NULL;

    ogs_assert(mbs_sess);

    part = find_part_in_service(mbs_sess, mbs_sess);
    ogs_list_for_each_safe(&subsc_list, next, subsc) {
        if (subsc->mbs_sess_id != mbs_sess->id)
            continue;
        if (part)
            subsc->mbs_sess_id = part->id;
        else
            subsc_remove(subsc);
    }
}

/* === ContextStatusSubscribe, ContextStatusUnsubscribe === */

static void send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message, const char *title,
        const char *detail, const char *cause)
{
    ogs_assert(true == ogs_sbi_server_send_error(stream, status, message, title, detail, cause));
}

/* Takes the events that cannot be reported out of the list of a subscription, and gives the mask of the others. TS 29.532
 * V19.3.0 clause 5.3.2.9.2: "If the NF Service Consumer has included more than one event in the subscription creation
 * request and some of the events cannot be subscribed, the MB-SMF shall accept the request and indicate the successfully
 * subscribed event(s) in the response." */
static uint32_t keep_supported_events(OpenAPI_context_status_subscription_t *data)
{
    OpenAPI_lnode_t *node = NULL, *next = NULL;
    uint32_t events = 0;

    for (node = data->event_list ? data->event_list->first : NULL; node; node = next) {
        OpenAPI_context_status_event_t *event = node->data;

        next = node->next;
        if (event && event->event_type && !(events & SMF_MBS_EVENT(event->event_type))) {
            events |= SMF_MBS_EVENT(event->event_type);
            continue;
        }
        OpenAPI_context_status_event_free(event);
        OpenAPI_list_remove(data->event_list, node);
    }
    return events;
}

/* What is wrong in the attributes a consumer gives in a subscription, and its cause; NULL when nothing is */
static const char *check_subscription(OpenAPI_context_status_subscription_t *data, uint32_t events, const char **cause)
{
    *cause = "OPTIONAL_IE_INCORRECT";
    if (data->expiry_time && !smf_is_date_time(data->expiry_time))
        return "[subscription.expiryTime] is not a date-time";
    *cause = NMBSMF_MBSSESSION_MANDATORY_IE_INCORRECT;
    if (!events)
        return "none of the events of [subscription.eventList] can be reported";
    if (!ogs_sbi_client_from_uri(data->notify_uri))
        return "[subscription.notifyUri] is not a URI to notify";
    return NULL;
}

static char *subsc_uri(ogs_sbi_server_t *server, const context_subsc_t *subsc)
{
    ogs_sbi_header_t header;

    memset(&header, 0, sizeof(header));
    header.service.name = (char *)OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION;
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_SESSIONS;
    header.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_CONTEXTS;
    header.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS;
    header.resource.component[3] = subsc->id;
    return ogs_sbi_server_uri(server, &header);
}

static OpenAPI_mbs_context_info_t *build_context_info(smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_mbs_service_area_t *area = NULL;
    OpenAPI_list_t *area_info_list = NULL;
    /* the parts of a location dependent session have a transport address each, which their ContextUpdate gives */
    bool transport = has_multicast_transport(mbs_sess) && !mbs_sess->location_dependent;

    if (mbs_sess->location_dependent)
        area_info_list = build_area_info_list(mbs_sess);
    else if (mbs_sess->mbs_service_area)
        area = ogs_sbi_build_mbs_service_area(mbs_sess->mbs_service_area);

    return OpenAPI_mbs_context_info_create(
            mbs_sess->start_time ? ogs_strdup(mbs_sess->start_time) : NULL,
            mbs_sess->any_ue_ind, mbs_sess->any_ue_ind,
            transport ? ogs_sbi_build_ssm(&mbs_sess->upf->ll_ssm) : NULL, transport, mbs_sess->upf->c_teid,
            false, area, area_info_list);
}

/* The events of the subscription for which an immediate report is requested */
static uint32_t immediate_events(const context_subsc_t *subsc)
{
    /* "No immediate report is generated for the MULT_TRANS_ADD_CHANGE event type" (NOTE of clause 5.3.2.9.2), and the
     * release has no current status */
    uint32_t events = 0;
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(subsc->data->event_list, node) {
        OpenAPI_context_status_event_t *event = node->data;

        if (event->is_immediate_report_ind && event->immediate_report_ind)
            events |= SMF_MBS_EVENT(event->event_type);
    }
    return events & ~(SMF_MBS_CONTEXT_EVENT(MULT_TRANS_ADD_CHANGE) | SMF_MBS_CONTEXT_EVENT(SESSION_RELEASE));
}

static void handle_subscribe(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    OpenAPI_context_status_subscription_t *data = message->ContextStatusSubscribeReqData ?
        message->ContextStatusSubscribeReqData->subscription : NULL;
    OpenAPI_context_status_subscribe_rsp_data_t rsp;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    context_subsc_t *subsc = NULL;
    const char *error = NULL, *cause = NULL;
    uint32_t events;

    if (!data || !data->nfc_instance_id || !data->mbs_session_id || !data->notify_uri || !data->event_list ||
            data->event_list->count == 0) {
        send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Bad Request",
                "[subscription.nfcInstanceId], [subscription.mbsSessionId], [subscription.eventList] and "
                "[subscription.notifyUri] are mandatory",
                NMBSMF_MBSSESSION_MANDATORY_IE_MISSING);
        return;
    }
    events = keep_supported_events(data);
    error = check_subscription(data, events, &cause);
    if (error) {
        send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Bad Request", error, cause);
        return;
    }

    /* TS 29.532 V19.3.0 table 6.2.3.6.3.1-3: “UNKNOWN_MBS_SESSION, if indicated the MBS session is not found in the
     * MB-SMF.” (404) */
    mbs_sess = smf_mbs_sess_find_by_mbs_session_id(data->mbs_session_id, false, 0);
    if (mbs_sess)
        mbs_sess = find_part_in_service(mbs_sess, NULL);
    if (!mbs_sess) {
        if (smf_mbs_redirect_session_id(stream, message, data->mbs_session_id))
            return;
        send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, message, "Not Found",
                "the multicast MBS session is not known", NMBSMF_MBSESSION_UNKNOWN_MBS_SESSION);
        return;
    }

    remove_expired();
    subsc = ogs_calloc(1, sizeof(*subsc));
    ogs_assert(subsc);
    subsc->id = ogs_msprintf("%u", ++next_subsc_id);
    subsc->mbs_sess_id = mbs_sess->id;
    subsc->events = events;
    subsc->client = ogs_sbi_client_from_uri(data->notify_uri);
    subsc->data = data;
    message->ContextStatusSubscribeReqData->subscription = NULL;
    /* a consumer that knows the session by its SSM learns the TMGI, which names it in the NAS and N2 SM information */
    OpenAPI_mbs_session_id_free(data->mbs_session_id);
    data->mbs_session_id = OpenAPI_mbs_session_id_create(
            mbs_sess->tmgi ? ogs_sbi_build_tmgi(mbs_sess->tmgi) : NULL,
            mbs_sess->ssm ? ogs_sbi_build_ssm(mbs_sess->ssm) : NULL,
            mbs_sess->mbs_session_id.nid ? ogs_strdup(mbs_sess->mbs_session_id.nid) : NULL);
    ogs_list_add(&subsc_list, subsc);

    memset(&rsp, 0, sizeof(rsp));
    rsp.subscription = subsc->data;
    rsp.report_list = take_reports(subsc, mbs_sess, immediate_events(subsc), NULL);
    rsp.mbs_context_info = build_context_info(mbs_sess);
    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.http.location = subsc_uri(ogs_sbi_server_from_stream(stream), subsc);
    sendmsg.ContextStatusSubscribeRspData = &rsp;
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_CREATED);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    ogs_free(sendmsg.http.location);
    free_reports(rsp.report_list);
    OpenAPI_mbs_context_info_free(rsp.mbs_context_info);
    smf_mbs_sess_smfs_changed(mbs_sess);
}

/* Clause 5.3.2.9.3 step 1 lists what a consumer may modify: its NF Instance ID, the notification URI and correlation ID,
 * the events and the expiry time */
static bool patch_paths_are_allowed(OpenAPI_list_t *patch_items)
{
    static const char *const attributes[] = { "/nfcInstanceId", "/notifyUri", "/eventList", "/notifyCorrelationId",
        "/expiryTime" };
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(patch_items, node) {
        OpenAPI_patch_item_t *item = node->data;

        if (!item || !item->path || !smf_mbs_path_is_in(item->path, attributes, OGS_ARRAY_SIZE(attributes)))
            return false;
    }
    return true;
}

static void handle_modify(context_subsc_t *subsc, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    OpenAPI_context_status_subscription_t *data = NULL;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    cJSON *doc = NULL;
    const char *error = NULL, *cause = "INVALID_MSG_FORMAT";
    uint32_t events = 0;

    if (!message->PatchItemList || message->PatchItemList->count == 0) {
        send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Missing patch list",
                "the request has no patch item", "INVALID_MSG_FORMAT");
        return;
    }
    if (!patch_paths_are_allowed(message->PatchItemList)) {
        send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, message, "Update forbidden",
                "an attribute of the patch cannot be modified", "MODIFICATION_NOT_ALLOWED");
        return;
    }

    doc = OpenAPI_context_status_subscription_convertToJSON(subsc->data);
    ogs_assert(doc);
    error = ogs_sbi_json_patch_apply(doc, message->PatchItemList);
    if (!error) {
        data = OpenAPI_context_status_subscription_parseFromJSON(doc);
        if (data) {
            events = keep_supported_events(data);
            error = check_subscription(data, events, &cause);
        } else {
            error = "the patch leaves no valid subscription";
        }
    }
    cJSON_Delete(doc);
    if (error) {
        send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Update failed", error, cause);
        if (data)
            OpenAPI_context_status_subscription_free(data);
        return;
    }

    /* an event of one time that is already reported stays so */
    subsc->events = events & ~(~subsc->events & keep_supported_events(subsc->data));
    OpenAPI_context_status_subscription_free(subsc->data);
    subsc->data = data;
    subsc->client = ogs_sbi_client_from_uri(data->notify_uri);

    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.ContextStatusSubscription = subsc->data;
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

void smf_nmbsmf_handle_context_status_subscriptions(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    const char *id = message->h.resource.component[3], *method = message->h.method;
    context_subsc_t *subsc = NULL;

    ogs_assert(stream);

    if (!id && !strcmp(method, OGS_SBI_HTTP_METHOD_POST)) {
        handle_subscribe(stream, message);
        return;
    }
    if (!id || (strcmp(method, OGS_SBI_HTTP_METHOD_PATCH) && strcmp(method, OGS_SBI_HTTP_METHOD_DELETE))) {
        send_error(stream, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, message, "Invalid HTTP method", method, NULL);
        return;
    }

    remove_expired();
    subsc = subsc_find(id);
    if (!subsc) {
        send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, message, "Not Found",
                "Unknown subscription to an MBS session context", "SUBSCRIPTION_NOT_FOUND");
        return;
    }
    if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
        handle_modify(subsc, stream, message);
        return;
    }
    unsubscribe(subsc);
    ogs_assert(true == ogs_sbi_send_http_status_no_content(stream));
}
