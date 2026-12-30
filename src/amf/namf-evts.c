/*
 * Copyright (C) 2019-2025 by Sukchan Lee <acetcom@gmail.com>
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

/* Namf_EventExposure (TS 29.518 V19.8.0 clause 5.3): presence in an Area Of Interest and location */

#include "namf-evts.h"
#include "location-reporting.h"
#include "namf-handler.h"
#include "ngap-path.h"
#include "sbi-path.h"

/* TS 29.518 V19.8.0 clause 6.2.8: ES3XX and IERSR */
#define EVTS_FEATURE_ES3XX 4
#define EVTS_FEATURE_IERSR 5

/* [Implementation-defined] Jaime (UPV): time for the NG-RAN node to tell the current location of a UE in CM-CONNECTED,
 * RAN paging included. After it the last known location is reported. */
#define EVTS_LOCATE_TIME ogs_time_from_sec(10)

/* Each one has a timer, out of the timers for the UEs */
#define EVTS_MAX_NUM_OF_SUBSCRIPTION (ogs_app()->pool.timer / 4)

/* An event for one UE of the target of the subscription */
typedef struct evts_ue_s {
    ogs_pool_id_t               amf_ue_id;

    bool                        selected;       /* by the sampling ratio */
    bool                        transferred;    /* to another AMF, which reports from now on */
    bool                        reported;       /* at least once */
    bool                        last_known;     /* the first report may have the last known location */
    int                         remaining;      /* reports; -1: no limit */
    ogs_time_t                  since;          /* a location is current from here on */
    ogs_time_t                  not_before;     /* minInterval */

    OpenAPI_presence_state_e    *presence;      /* last reported in each area; NULL if none was */
    ogs_5gs_tai_t               nr_tai;         /* last reported */
    ogs_nr_cgi_t                nr_cgi;
} evts_ue_t;

typedef struct evts_event_s {
    ogs_lnode_t         lnode;

    OpenAPI_amf_event_t *info;
    int                 num_of_aoi;             /* one for each entry of the areaList */
    amf_aoi_t           *aoi;
    ogs_hash_t          *ue_hash;               /* evts_ue_t by amf_ue_id */

    bool                started;
    bool                done;                   /* ONE_TIME for any UE, already reported */
} evts_event_t;

typedef struct evts_subscription_s {
    ogs_lnode_t         lnode;

    uint32_t            id;                     /* for the timer and the answers of the consumer */
    char                name[OGS_UUID_FORMATTED_LENGTH + 1];    /* subscriptionId */
    OpenAPI_amf_event_subscription_t *info;     /* without its eventList */
    ogs_list_t          event_list;
    OpenAPI_amf_event_trigger_e trigger;
    bool                report_in_response;

    ogs_timer_t         *timer;                 /* for the first of these, 0 if none */
    ogs_time_t          expiry;
    ogs_time_t          next_period;
    ogs_time_t          locate_until;
    ogs_time_t          next_interval;
} evts_subscription_t;

typedef enum {
    EVTS_CHANGE,        /* something changed, or the first report */
    EVTS_IMMEDIATE,     /* the current status, for the immediateFlag */
    EVTS_PERIOD,
    EVTS_GONE,          /* the UE context goes away */
} evts_reason_e;

static ogs_list_t subscription_list;
static uint32_t last_id;
static uint32_t last_aoi_id;

static bool target_is_valid(OpenAPI_amf_event_subscription_t *info);
static bool target_is(evts_subscription_t *sub, amf_ue_t *amf_ue);
static bool target_is_one_ue(evts_subscription_t *sub);
static evts_event_t *event_new(OpenAPI_amf_event_t *info, OpenAPI_amf_event_mode_t *options);
static void event_free(evts_event_t *event);
static void event_ue_remove(evts_event_t *event, evts_ue_t *ue);
static evts_ue_t *event_ue(evts_subscription_t *sub, evts_event_t *event, amf_ue_t *amf_ue, bool add);
static evts_subscription_t *subscription_find(const char *name);
static evts_subscription_t *subscription_new(OpenAPI_amf_event_subscription_t *info, bool *unsupported);
static bool subscription_start(evts_subscription_t *sub, ogs_time_t expiry);
static void subscription_free(evts_subscription_t *sub);
static void subscription_remove(evts_subscription_t *sub);
static bool subscription_is_over(evts_subscription_t *sub);
static void timer_update(evts_subscription_t *sub);
static OpenAPI_amf_event_report_t *report_if_due(
        evts_subscription_t *sub, evts_event_t *event, amf_ue_t *amf_ue, evts_reason_e reason);
static void first_reports(evts_subscription_t *sub, bool in_response, OpenAPI_list_t *report_list);
static void report_list_free(OpenAPI_list_t *report_list);
static bool notify(evts_subscription_t *sub, OpenAPI_list_t *report_list);
static void locate(evts_subscription_t *sub);
static void ran_reporting_update(amf_ue_t *amf_ue);
static void ran_reporting_update_target(evts_subscription_t *sub);

void amf_evts_init(void)
{
    ogs_list_init(&subscription_list);
    last_id = 0;
    last_aoi_id = 0;
}

void amf_evts_final(void)
{
    evts_subscription_t *sub = NULL, *next = NULL;

    ogs_list_for_each_safe(&subscription_list, next, sub)
        subscription_free(sub);
}

/* === Create === */

static void send_created(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg,
        evts_subscription_t *sub, OpenAPI_list_t *report_list, const uint64_t *features);
static char *subscription_uri(evts_subscription_t *sub, ogs_sbi_server_t *server);
static OpenAPI_amf_event_subscription_t *subscription_view(evts_subscription_t *sub);

static const char *mode_error(OpenAPI_amf_event_mode_t *options, ogs_time_t *expiry, const char **detail);

static void send_error(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg,
        int status, const char *title, const char *detail, const char *cause)
{
    ogs_error("Namf_EventExposure: %s [%s]", title, detail ? detail : "");
    ogs_assert(true == ogs_sbi_server_send_error(stream, status, recvmsg, title, detail, cause));
}

/* The answer when no event of the request can be subscribed. \p unsupported: none is of a supported type. */
static void send_no_event(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, bool unsupported)
{
    if (unsupported)
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED,
                "No event of a supported type", NULL, "UNSUPPORTED_EVENT_TYPE");
    else
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No event with an area and a trigger that can be reported", NULL, "OPTIONAL_IE_INCORRECT");
}

static bool event_type_is_supported(OpenAPI_amf_event_type_e type)
{
    /* [Not implemented] Jaime (UPV): the other event types of TS 29.518 V19.8.0 clause 6.2.6.3.3; the MBS procedures
     * use the presence and the location only. */
    return type == OpenAPI_amf_event_type_PRESENCE_IN_AOI_REPORT || type == OpenAPI_amf_event_type_LOCATION_REPORT;
}

void amf_namf_evts_handle_create(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    OpenAPI_amf_create_event_subscription_t *request = NULL;
    OpenAPI_amf_event_subscription_t *info = NULL;
    OpenAPI_list_t *report_list = NULL;
    evts_subscription_t *sub = NULL;
    ogs_time_t expiry = 0;
    uint64_t features = 0;
    bool unsupported = true;
    const char *cause = NULL, *detail = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    request = recvmsg->AmfCreateEventSubscription;
    info = request ? request->subscription : NULL;
    if (!info || !info->event_list || !info->event_list->first || !info->event_notify_uri ||
            !info->notify_correlation_id || !info->nf_id) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "Bad Request", "No [subscription.eventList], [subscription.eventNotifyUri], "
                "[subscription.notifyCorrelationId] or [subscription.nfId]", "MANDATORY_IE_MISSING");
        return;
    }
    if (!target_is_valid(info)) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "Not one target",
                "Not one of [subscription.supi], [subscription.gpsi], [subscription.pei], [subscription.groupId] and "
                "[subscription.anyUE]", "MANDATORY_IE_INCORRECT");
        return;
    }
    if (!amf_namf_notify_uri_is_valid(info->event_notify_uri)) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "Bad Request", "Invalid [subscription.eventNotifyUri]", "MANDATORY_IE_INCORRECT");
        return;
    }
    cause = mode_error(info->options, &expiry, &detail);
    if (cause) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Invalid options", detail, cause);
        return;
    }
    if (ogs_list_count(&subscription_list) >= EVTS_MAX_NUM_OF_SUBSCRIPTION) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                "Too many subscriptions", NULL, "INSUFFICIENT_RESOURCES");
        return;
    }

    sub = subscription_new(info, &unsupported);
    if (!sub) {
        send_no_event(stream, recvmsg, unsupported);
        return;
    }

    if (target_is_one_ue(sub)) {
        amf_ue_t *amf_ue = NULL;

        ogs_list_for_each(&amf_self()->amf_ue_list, amf_ue) {
            if (target_is(sub, amf_ue))
                break;
        }
        if (!amf_ue) {
            subscription_free(sub);
            send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                    "The UE is not known", info->supi ? info->supi : info->gpsi ? info->gpsi : info->pei,
                    "UE_NOT_SERVED_BY_AMF");
            return;
        }
    }

    if (!subscription_start(sub, expiry)) {
        subscription_free(sub);
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                "Too many subscriptions", NULL, "INSUFFICIENT_RESOURCES");
        return;
    }

    /* TS 29.518 V19.8.0 clause 6.2.6.2.3: who subscribes on behalf of another NF gets the immediate reports in the
     * answer only with the IERSR feature; otherwise they are notified. */
    if (request->supported_features)
        features = ogs_uint64_from_string_hexadecimal(request->supported_features);
    sub->report_in_response = !info->subs_change_notify_uri || OGS_SBI_FEATURES_IS_SET(features, EVTS_FEATURE_IERSR);

    report_list = OpenAPI_list_create();
    ogs_assert(report_list);
    first_reports(sub, true, report_list);
    send_created(stream, recvmsg, sub, report_list, request->supported_features ? &features : NULL);
    report_list_free(report_list);

    if (subscription_is_over(sub)) {
        subscription_remove(sub);
        return;
    }

    report_list = OpenAPI_list_create();
    ogs_assert(report_list);
    first_reports(sub, false, report_list);
    if (notify(sub, report_list))
        return;
    ran_reporting_update_target(sub);
    timer_update(sub);
    locate(sub);
}

/* The application error if the options are wrong, or NULL */
static const char *mode_error(OpenAPI_amf_event_mode_t *options, ogs_time_t *expiry, const char **detail)
{
    if (!options)
        return NULL;

    if (options->trigger == OpenAPI_amf_event_trigger_CONTINUOUS && !options->is_max_reports && !options->expiry) {
        *detail = "CONTINUOUS needs [subscription.options.maxReports] or [subscription.options.expiry]";
        return "MANDATORY_IE_MISSING";
    }
    if (options->trigger == OpenAPI_amf_event_trigger_PERIODIC && !options->is_rep_period) {
        *detail = "PERIODIC needs [subscription.options.repPeriod]";
        return "MANDATORY_IE_MISSING";
    }
    if (options->trigger == OpenAPI_amf_event_trigger_NULL ||
            (options->is_max_reports && options->max_reports < 1) ||
            (options->is_rep_period && options->rep_period < 1) ||
            (options->is_samp_ratio && (options->samp_ratio < 1 || options->samp_ratio > 100))) {
        *detail = "Invalid [subscription.options.trigger], [subscription.options.maxReports], "
            "[subscription.options.repPeriod] or [subscription.options.sampRatio]";
        return "OPTIONAL_IE_INCORRECT";
    }
    if (options->expiry && (!ogs_sbi_time_from_string(expiry, options->expiry) || *expiry <= ogs_time_now())) {
        *detail = "Invalid [subscription.options.expiry]";
        return "OPTIONAL_IE_INCORRECT";
    }

    return NULL;
}

static void send_created(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg,
        evts_subscription_t *sub, OpenAPI_list_t *report_list, const uint64_t *features)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    OpenAPI_amf_created_event_subscription_t created;
    char supported_features[8];

    /* TS 29.500 V19.7.1 clause 6.6.2: “Features that are supported both by the client and the server are supported for that resource.” */
    if (features)
        ogs_snprintf(supported_features, sizeof(supported_features), "%x",
                (unsigned int)*features & ((1 << (EVTS_FEATURE_ES3XX - 1)) | (1 << (EVTS_FEATURE_IERSR - 1))));

    memset(&created, 0, sizeof(created));
    created.subscription = subscription_view(sub);
    /* TS 29.518 V19.8.0 clause 6.2.6.2.6: with ONE_TIME and the report in the answer, "the value of the expiry included
     * in the response shall be an immediate timestamp" */
    if (subscription_is_over(sub) && sub->trigger == OpenAPI_amf_event_trigger_ONE_TIME && report_list->count) {
        if (!created.subscription->options) {
            created.subscription->options = ogs_calloc(1, sizeof(*created.subscription->options));
            ogs_assert(created.subscription->options);
            created.subscription->options->trigger = OpenAPI_amf_event_trigger_ONE_TIME;
        }
        ogs_free(created.subscription->options->expiry);
        created.subscription->options->expiry = ogs_sbi_gmtime_string(ogs_time_now());
    }
    created.subscription_id = subscription_uri(sub, ogs_sbi_server_from_stream(stream));
    created.report_list = report_list->count ? report_list : NULL;
    created.supported_features = features ? supported_features : NULL;

    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.AmfCreatedEventSubscription = &created;
    sendmsg.http.location = created.subscription_id;
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_CREATED);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    ogs_free(created.subscription_id);
    OpenAPI_amf_event_subscription_free(created.subscription);
}

static char *subscription_uri(evts_subscription_t *sub, ogs_sbi_server_t *server)
{
    ogs_sbi_header_t header;
    char *uri = NULL;

    memset(&header, 0, sizeof(header));
    header.service.name = OpenAPI_service_name_ToString(OpenAPI_service_name_namf_evts);
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS;
    header.resource.component[1] = sub->name;
    uri = ogs_sbi_server_uri(server, &header);
    ogs_assert(uri);

    return uri;
}

/* The representation of the subscription, with the events that are subscribed */
static OpenAPI_amf_event_subscription_t *subscription_view(evts_subscription_t *sub)
{
    OpenAPI_amf_event_subscription_t *view = NULL;
    evts_event_t *event = NULL;

    sub->info->event_list = OpenAPI_list_create();
    ogs_assert(sub->info->event_list);
    ogs_list_for_each(&sub->event_list, event)
        OpenAPI_list_add(sub->info->event_list, event->info);
    view = OpenAPI_amf_event_subscription_copy(NULL, sub->info);
    ogs_assert(view);
    OpenAPI_list_free(sub->info->event_list);
    sub->info->event_list = NULL;

    return view;
}

/* === Update === */

/* One operation of the patch, checked */
typedef struct evts_patch_s {
    OpenAPI_patch_operation_e   op;
    int                         index;
    evts_event_t                *event;     /* the new one, for add and replace */
} evts_patch_t;

#define EVTS_MAX_NUM_OF_EVENT 64

static bool patch_expiry(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, evts_subscription_t *sub);
static int patch_check(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg,
        evts_subscription_t *sub, evts_patch_t *patch, int max);
static void patch_apply(evts_subscription_t *sub, evts_patch_t *patch);

void amf_namf_evts_handle_update(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    evts_subscription_t *sub = NULL;
    evts_patch_t patch[EVTS_MAX_NUM_OF_EVENT];
    OpenAPI_patch_item_t *item = NULL;
    OpenAPI_amf_updated_event_subscription_t updated;
    OpenAPI_list_t *report_list = NULL;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    int i, num = 0;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    sub = subscription_find(recvmsg->h.resource.component[1]);
    if (!sub) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                "No subscription", recvmsg->h.resource.component[1], "SUBSCRIPTION_NOT_FOUND");
        return;
    }
    if (!recvmsg->PatchItemList || !recvmsg->PatchItemList->first) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "No patch", NULL, "MANDATORY_IE_MISSING");
        return;
    }

    /* Either the events or the expiry (TS 29.518 V19.8.0 clause 6.2.3.3.3.1) */
    item = recvmsg->PatchItemList->first->data;
    if (item && item->path && strcmp(item->path, "/options/expiry") == 0) {
        if (!patch_expiry(stream, recvmsg, sub))
            return;
    } else {
        num = patch_check(stream, recvmsg, sub, patch, OGS_ARRAY_SIZE(patch));
        if (num < 0)
            return;
        for (i = 0; i < num; i++)
            patch_apply(sub, &patch[i]);
    }

    report_list = OpenAPI_list_create();
    ogs_assert(report_list);
    first_reports(sub, true, report_list);

    memset(&updated, 0, sizeof(updated));
    updated.subscription = subscription_view(sub);
    updated.report_list = report_list->count ? report_list : NULL;
    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.AmfUpdatedEventSubscription = &updated;
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    OpenAPI_amf_event_subscription_free(updated.subscription);
    report_list_free(report_list);

    report_list = OpenAPI_list_create();
    ogs_assert(report_list);
    first_reports(sub, false, report_list);
    if (notify(sub, report_list))
        return;
    if (subscription_is_over(sub)) {
        subscription_remove(sub);
        return;
    }
    ran_reporting_update_target(sub);
    timer_update(sub);
    locate(sub);
}

static bool patch_expiry(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, evts_subscription_t *sub)
{
    OpenAPI_patch_item_t *item = recvmsg->PatchItemList->first->data;
    ogs_time_t expiry = 0;

    if (recvmsg->PatchItemList->count != 1 || item->op != OpenAPI_patch_operation_replace ||
            !item->value || !cJSON_IsString(item->value->json) ||
            !ogs_sbi_time_from_string(&expiry, item->value->json->valuestring) || expiry <= ogs_time_now()) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "Invalid replacement of the expiry", NULL, "MANDATORY_IE_INCORRECT");
        return false;
    }

    if (!sub->info->options) {
        sub->info->options = ogs_calloc(1, sizeof(*sub->info->options));
        ogs_assert(sub->info->options);
        sub->info->options->trigger = sub->trigger;
    }
    ogs_free(sub->info->options->expiry);
    sub->info->options->expiry = ogs_strdup(item->value->json->valuestring);
    sub->expiry = expiry;

    return true;
}

/* The operations on the eventList, all or none: their number, or -1 once the error is answered */
static int patch_check(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg,
        evts_subscription_t *sub, evts_patch_t *patch, int max)
{
    static const char prefix[] = "/eventList/";
    OpenAPI_lnode_t *node = NULL;
    int num = 0, num_of_event = ogs_list_count(&sub->event_list);
    int status = 0;
    const char *cause = "MANDATORY_IE_INCORRECT";

    memset(patch, 0, max * sizeof(*patch));
    OpenAPI_list_for_each(recvmsg->PatchItemList, node) {
        OpenAPI_patch_item_t *item = node->data;
        evts_patch_t *p = &patch[num];
        char *index = NULL;

        status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        if (num == max || !item || !item->path || strncmp(item->path, prefix, strlen(prefix)) != 0)
            break;
        index = item->path + strlen(prefix);
        p->op = item->op;
        if (strcmp(index, "-") == 0 && item->op == OpenAPI_patch_operation_add) {
            p->index = num_of_event;
        } else {
            p->index = ogs_sbi_json_array_index(index,
                    item->op == OpenAPI_patch_operation_add ? num_of_event : num_of_event - 1);
            if (p->index < 0)
                break;
        }

        if (item->op == OpenAPI_patch_operation_add || item->op == OpenAPI_patch_operation_replace) {
            OpenAPI_amf_event_t *info = NULL;

            if (item->value && cJSON_IsObject(item->value->json))
                info = OpenAPI_amf_event_parseFromJSON(item->value->json);
            if (!info)
                break;
            if (!event_type_is_supported(info->type)) {
                OpenAPI_amf_event_free(info);
                status = OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED;
                cause = "UNSUPPORTED_EVENT_TYPE";
                break;
            }
            p->event = event_new(info, sub->info->options);
            OpenAPI_amf_event_free(info);
            if (!p->event)
                break;
            if (item->op == OpenAPI_patch_operation_add)
                num_of_event++;
        } else if (item->op == OpenAPI_patch_operation__remove) {
            num_of_event--;
        } else {
            break;
        }
        num++;
        status = 0;
    }

    /* The eventList has at least one event */
    if (!status && (num_of_event == 0 || num_of_event > EVTS_MAX_NUM_OF_EVENT)) {
        status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
        cause = "UNSPECIFIED";
    }
    if (status) {
        while (num > 0) {
            if (patch[--num].event)
                event_free(patch[num].event);
        }
        send_error(stream, recvmsg, status, "The patch of the events cannot be applied", NULL, cause);
        return -1;
    }

    return num;
}

static void patch_apply(evts_subscription_t *sub, evts_patch_t *patch)
{
    evts_event_t *event = ogs_list_first(&sub->event_list);
    int i;

    for (i = 0; i < patch->index && event; i++)
        event = ogs_list_next(event);

    if (patch->event) {
        if (event)
            ogs_list_insert_prev(&sub->event_list, event, patch->event);
        else
            ogs_list_add(&sub->event_list, patch->event);
    }
    if (patch->op != OpenAPI_patch_operation_add) {
        ogs_assert(event);
        ogs_list_remove(&sub->event_list, event);
        event_free(event);
    }
}

/* === Delete === */

void amf_namf_evts_handle_delete(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    evts_subscription_t *sub = NULL;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    sub = subscription_find(recvmsg->h.resource.component[1]);
    if (!sub) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                "No subscription", recvmsg->h.resource.component[1], "SUBSCRIPTION_NOT_FOUND");
        return;
    }
    subscription_remove(sub);

    memset(&sendmsg, 0, sizeof(sendmsg));
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

/* === Changes of the UE === */

/* The UE is registered, or was and its context has nothing else going on */
static bool ue_is_settled(amf_ue_t *amf_ue)
{
    return OGS_FSM_CHECK(&amf_ue->sm, gmm_state_registered) || OGS_FSM_CHECK(&amf_ue->sm, gmm_state_de_registered);
}

static bool ue_is_registered(amf_ue_t *amf_ue)
{
    return OGS_FSM_CHECK(&amf_ue->sm, gmm_state_registered);
}

void amf_evts_ue_changed(amf_ue_t *amf_ue)
{
    evts_subscription_t *sub = NULL, *next = NULL;

    ogs_assert(amf_ue);

    if (ogs_list_empty(&subscription_list) || !amf_ue->supi || !ue_is_settled(amf_ue))
        return;

    ogs_list_for_each_safe(&subscription_list, next, sub) {
        OpenAPI_list_t *report_list = NULL;
        evts_event_t *event = NULL;

        if (!target_is(sub, amf_ue))
            continue;

        report_list = OpenAPI_list_create();
        ogs_assert(report_list);
        ogs_list_for_each(&sub->event_list, event) {
            OpenAPI_amf_event_report_t *report = report_if_due(sub, event, amf_ue, EVTS_CHANGE);

            if (report)
                OpenAPI_list_add(report_list, report);
        }
        if (!notify(sub, report_list))
            timer_update(sub);
    }

    ran_reporting_update(amf_ue);
}

void amf_evts_ue_not_located(amf_ue_t *amf_ue)
{
    evts_subscription_t *sub = NULL;
    evts_event_t *event = NULL;

    ogs_assert(amf_ue);

    ogs_list_for_each(&subscription_list, sub) {
        ogs_list_for_each(&sub->event_list, event) {
            evts_ue_t *ue = event_ue(sub, event, amf_ue, false);

            if (ue)
                ue->last_known = true;
        }
    }
    amf_evts_ue_changed(amf_ue);
}

void amf_evts_ue_removed(amf_ue_t *amf_ue, amf_ue_t *new_amf_ue)
{
    evts_subscription_t *sub = NULL, *next = NULL;

    ogs_assert(amf_ue);

    ogs_list_for_each_safe(&subscription_list, next, sub) {
        OpenAPI_list_t *report_list = OpenAPI_list_create();
        evts_event_t *event = NULL;
        bool found = false;

        ogs_assert(report_list);
        ogs_list_for_each(&sub->event_list, event) {
            evts_ue_t *ue = event_ue(sub, event, amf_ue, false);
            OpenAPI_amf_event_report_t *report = NULL;

            if (!ue)
                continue;
            found = true;
            if (new_amf_ue && !ue->transferred) {
                ogs_hash_set(event->ue_hash, &ue->amf_ue_id, sizeof(ue->amf_ue_id), NULL);
                ue->amf_ue_id = new_amf_ue->id;
                ogs_hash_set(event->ue_hash, &ue->amf_ue_id, sizeof(ue->amf_ue_id), ue);
                continue;
            }
            report = report_if_due(sub, event, amf_ue, EVTS_GONE);
            if (report)
                OpenAPI_list_add(report_list, report);
            event_ue_remove(event, ue);
        }
        if (notify(sub, report_list))
            continue;
        /* Its only UE is not served any more */
        if (found && !new_amf_ue && target_is_one_ue(sub))
            subscription_remove(sub);
    }
}

/* === Time === */

void amf_evts_timer_expired(uint32_t subscription_id)
{
    evts_subscription_t *sub = NULL;
    evts_event_t *event = NULL;
    amf_ue_t *amf_ue = NULL;
    OpenAPI_list_t *report_list = NULL;
    ogs_time_t now = ogs_time_now();
    bool period = false, located = false;

    ogs_list_for_each(&subscription_list, sub) {
        if (sub->id == subscription_id)
            break;
    }
    if (!sub)
        return;

    if (sub->expiry && now >= sub->expiry) {
        ogs_debug("Namf_EventExposure: subscription [%s] expires", sub->name);
        subscription_remove(sub);
        return;
    }
    if (sub->locate_until && now >= sub->locate_until) {
        sub->locate_until = 0;
        located = true;
    }
    if (sub->next_interval && now >= sub->next_interval)
        sub->next_interval = 0;
    if (sub->next_period && now >= sub->next_period) {
        period = true;
        sub->next_period += ogs_time_from_sec(sub->info->options->rep_period);
        if (sub->next_period <= now)
            sub->next_period = now + ogs_time_from_sec(sub->info->options->rep_period);
    }

    report_list = OpenAPI_list_create();
    ogs_assert(report_list);
    ogs_list_for_each(&amf_self()->amf_ue_list, amf_ue) {
        if (!target_is(sub, amf_ue) || !ue_is_settled(amf_ue))
            continue;
        ogs_list_for_each(&sub->event_list, event) {
            evts_ue_t *ue = event_ue(sub, event, amf_ue, false);
            OpenAPI_amf_event_report_t *report = NULL;

            if (ue && located)
                ue->last_known = true;
            report = report_if_due(sub, event, amf_ue,
                    period && ue && ue->reported ? EVTS_PERIOD : EVTS_CHANGE);
            if (report)
                OpenAPI_list_add(report_list, report);
        }
    }
    if (notify(sub, report_list))
        return;
    timer_update(sub);
}

/* Starts the timer for the first thing the subscription has to do by itself */
static void timer_update(evts_subscription_t *sub)
{
    ogs_time_t when[] = { sub->expiry, sub->next_period, sub->locate_until, sub->next_interval };
    ogs_time_t first = 0, now = ogs_time_now();
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(when); i++) {
        if (when[i] && (!first || when[i] < first))
            first = when[i];
    }

    if (first)
        ogs_timer_start(sub->timer, first > now ? first - now + ogs_time_from_msec(1) : ogs_time_from_msec(1));
    else
        ogs_timer_stop(sub->timer);
}

/* === Target of the subscription === */

static bool target_is_valid(OpenAPI_amf_event_subscription_t *info)
{
    /* TS 29.518 V19.8.0 clause 6.2.6.2.2, notes 2 and 4 */
    return (info->supi ? 1 : 0) + (info->gpsi ? 1 : 0) + (info->pei ? 1 : 0) + (info->group_id ? 1 : 0) +
            (info->is_any_ue && info->any_ue ? 1 : 0) == 1;
}

static bool target_is_any_ue(evts_subscription_t *sub)
{
    return sub->info->is_any_ue && sub->info->any_ue;
}

static bool target_is_one_ue(evts_subscription_t *sub)
{
    return !target_is_any_ue(sub) && !sub->info->group_id;
}

static bool target_is(evts_subscription_t *sub, amf_ue_t *amf_ue)
{
    int i;

    if (!amf_ue->supi)
        return false;
    if (target_is_any_ue(sub))
        return true;
    if (sub->info->supi)
        return strcmp(sub->info->supi, amf_ue->supi) == 0;
    if (sub->info->pei)
        return amf_ue->pei && strcmp(sub->info->pei, amf_ue->pei) == 0;
    if (sub->info->gpsi) {
        static const char type[] = OGS_ID_GPSI_TYPE_MSISDN "-";

        for (i = 0; i < amf_ue->num_of_msisdn; i++) {
            if (strncmp(sub->info->gpsi, type, strlen(type)) == 0 &&
                    strcmp(sub->info->gpsi + strlen(type), amf_ue->msisdn[i]) == 0)
                return true;
        }
        return false;
    }
    for (i = 0; i < amf_ue->num_of_internal_group_id; i++) {
        if (strcmp(sub->info->group_id, amf_ue->internal_group_id[i]) == 0)
            return true;
    }

    return false;
}

/* === Subscriptions and their events === */

static bool aoi_parse(OpenAPI_presence_info_t *info, amf_aoi_t *aoi);
static void aoi_clear(amf_aoi_t *aoi);

static evts_subscription_t *subscription_find(const char *name)
{
    evts_subscription_t *sub = NULL;

    ogs_list_for_each(&subscription_list, sub) {
        if (name && strcmp(sub->name, name) == 0)
            return sub;
    }

    return NULL;
}

/* Not in the list yet. NULL if no event of it can be reported, \p unsupported if that is for their types. */
static evts_subscription_t *subscription_new(OpenAPI_amf_event_subscription_t *info, bool *unsupported)
{
    evts_subscription_t *sub = ogs_calloc(1, sizeof(*sub));
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(sub);
    ogs_list_init(&sub->event_list);
    *unsupported = true;
    OpenAPI_list_for_each(info->event_list, node) {
        OpenAPI_amf_event_t *event_info = node->data;
        evts_event_t *event = NULL;

        if (!event_info || !event_type_is_supported(event_info->type)) {
            ogs_warn("Namf_EventExposure: event type %s is not supported",
                    event_info ? OpenAPI_amf_event_type_ToString(event_info->type) : "NULL");
            continue;
        }
        *unsupported = false;
        event = event_new(event_info, info->options);
        if (event)
            ogs_list_add(&sub->event_list, event);
    }
    if (ogs_list_empty(&sub->event_list)) {
        ogs_free(sub);
        return NULL;
    }

    /* Its events are kept apart */
    sub->info = OpenAPI_amf_event_subscription_copy(NULL, info);
    ogs_assert(sub->info);
    OpenAPI_list_for_each(sub->info->event_list, node)
        OpenAPI_amf_event_free(node->data);
    OpenAPI_list_free(sub->info->event_list);
    sub->info->event_list = NULL;

    return sub;
}

/* False if there is no timer for it */
static bool subscription_start(evts_subscription_t *sub, ogs_time_t expiry)
{
    OpenAPI_amf_event_mode_t *options = sub->info->options;
    ogs_uuid_t uuid;

    sub->id = ++last_id ? last_id : ++last_id;
    sub->timer = ogs_timer_add(ogs_app()->timer_mgr, amf_timer_evts_expire, OGS_UINT_TO_POINTER(sub->id));
    if (!sub->timer)
        return false;
    ogs_list_add(&subscription_list, sub);
    ogs_uuid_get(&uuid);
    ogs_uuid_format(sub->name, &uuid);
    sub->trigger = options ? options->trigger : OpenAPI_amf_event_trigger_ONE_TIME;
    sub->expiry = expiry;
    if (sub->trigger == OpenAPI_amf_event_trigger_PERIODIC)
        sub->next_period = ogs_time_now() + ogs_time_from_sec(options->rep_period);

    return true;
}

static void subscription_free(evts_subscription_t *sub)
{
    evts_event_t *event = NULL, *next = NULL;

    ogs_list_for_each_safe(&sub->event_list, next, event) {
        ogs_list_remove(&sub->event_list, event);
        event_free(event);
    }
    if (sub->timer) {
        ogs_timer_delete(sub->timer);
        ogs_list_remove(&subscription_list, sub);
    }
    OpenAPI_amf_event_subscription_free(sub->info);
    ogs_free(sub);
}

/* Also the NG-RAN nodes stop reporting what only this subscription needed */
static void subscription_remove(evts_subscription_t *sub)
{
    evts_event_t *event = NULL, *next = NULL;

    ogs_list_for_each_safe(&sub->event_list, next, event) {
        ogs_list_remove(&sub->event_list, event);
        event_free(event);
    }
    ran_reporting_update_target(sub);
    subscription_free(sub);
}

/* No event will be reported any more. That of a group goes on for the members that are not registered yet. */
static bool subscription_is_over(evts_subscription_t *sub)
{
    evts_event_t *event = NULL;

    ogs_list_for_each(&sub->event_list, event) {
        ogs_hash_index_t *hi = NULL;

        if (!event->started)
            return false;
        if (event->done)
            continue;
        if (!target_is_one_ue(sub))
            return false;
        for (hi = ogs_hash_first(event->ue_hash); hi; hi = ogs_hash_next(hi)) {
            evts_ue_t *ue = ogs_hash_this_val(hi);

            if (ue->remaining != 0)
                return false;
        }
    }

    return true;
}

/* NULL if it cannot be reported */
static evts_event_t *event_new(OpenAPI_amf_event_t *info, OpenAPI_amf_event_mode_t *options)
{
    evts_event_t *event = NULL;
    OpenAPI_lnode_t *node = NULL;

    event = ogs_calloc(1, sizeof(*event));
    ogs_assert(event);
    event->ue_hash = ogs_hash_make();
    ogs_assert(event->ue_hash);
    event->info = OpenAPI_amf_event_copy(NULL, info);
    ogs_assert(event->info);

    if (info->type != OpenAPI_amf_event_type_PRESENCE_IN_AOI_REPORT)
        return event;

    /* TS 29.518 V19.8.0 clause 5.3.1.2: the presence has no periodic report */
    if (!info->area_list || info->area_list->count == 0 ||
            (options && options->trigger == OpenAPI_amf_event_trigger_PERIODIC)) {
        ogs_error("Namf_EventExposure: PRESENCE_IN_AOI_REPORT without areaList, or periodic");
        event_free(event);
        return NULL;
    }
    event->aoi = ogs_calloc(info->area_list->count, sizeof(*event->aoi));
    ogs_assert(event->aoi);
    OpenAPI_list_for_each(info->area_list, node) {
        OpenAPI_amf_event_area_t *area = node->data;

        /* [Not implemented] Jaime (UPV): LADN and slice service areas, and Presence Reporting Areas predefined in the
         * core network, which are not configured in this AMF. */
        if (!area || !area->presence_info || !aoi_parse(area->presence_info, &event->aoi[event->num_of_aoi])) {
            ogs_error("Namf_EventExposure: the area has no TAI, NR cell or gNB");
            event_free(event);
            return NULL;
        }
        event->num_of_aoi++;
    }

    return event;
}

static void event_free(evts_event_t *event)
{
    ogs_hash_index_t *hi = NULL;
    int i;

    for (hi = ogs_hash_first(event->ue_hash); hi; hi = ogs_hash_next(hi)) {
        evts_ue_t *ue = ogs_hash_this_val(hi);

        event_ue_remove(event, ue);
    }
    ogs_hash_destroy(event->ue_hash);
    for (i = 0; i < event->num_of_aoi; i++)
        aoi_clear(&event->aoi[i]);
    if (event->aoi)
        ogs_free(event->aoi);
    OpenAPI_amf_event_free(event->info);
    ogs_free(event);
}

static void event_ue_remove(evts_event_t *event, evts_ue_t *ue)
{
    ogs_hash_set(event->ue_hash, &ue->amf_ue_id, sizeof(ue->amf_ue_id), NULL);
    if (ue->presence)
        ogs_free(ue->presence);
    ogs_free(ue);
}

static evts_ue_t *event_ue(evts_subscription_t *sub, evts_event_t *event, amf_ue_t *amf_ue, bool add)
{
    evts_ue_t *ue = ogs_hash_get(event->ue_hash, &amf_ue->id, sizeof(amf_ue->id));
    OpenAPI_amf_event_mode_t *options = sub->info->options;

    if (ue || !add)
        return ue;

    ue = ogs_calloc(1, sizeof(*ue));
    ogs_assert(ue);
    ue->amf_ue_id = amf_ue->id;
    ue->selected = !options || !options->is_samp_ratio || target_is_one_ue(sub) ||
            (int)(ogs_random32() % 100) < options->samp_ratio;
    /* TS 29.518 V19.8.0 clause 6.2.6.2.3, note 2: the maxReports of the options has precedence */
    ue->remaining = sub->trigger == OpenAPI_amf_event_trigger_ONE_TIME ? 1 :
            options && options->is_max_reports ? options->max_reports :
            event->info->is_max_reports ? event->info->max_reports : -1;
    ue->since = ogs_time_now();
    /* [Implementation-defined] Jaime (UPV): neither paging nor a request to the NG-RAN node to locate a group of UEs or
     * any UE */
    ue->last_known = !target_is_one_ue(sub);
    if (event->num_of_aoi) {
        ue->presence = ogs_calloc(event->num_of_aoi, sizeof(*ue->presence));
        ogs_assert(ue->presence);
    }
    ogs_hash_set(event->ue_hash, &ue->amf_ue_id, sizeof(ue->amf_ue_id), ue);

    return ue;
}

static bool aoi_parse(OpenAPI_presence_info_t *info, amf_aoi_t *aoi)
{
    OpenAPI_lnode_t *node = NULL;

    memset(aoi, 0, sizeof(*aoi));

    if (info->tracking_area_list) {
        aoi->tai = ogs_calloc(info->tracking_area_list->count + 1, sizeof(*aoi->tai));
        ogs_assert(aoi->tai);
        OpenAPI_list_for_each(info->tracking_area_list, node) {
            OpenAPI_tai_t *tai = node->data;

            if (!tai || !tai->tac || !tai->plmn_id || !tai->plmn_id->mcc || !tai->plmn_id->mnc)
                goto invalid;
            ogs_sbi_parse_plmn_id(&aoi->tai[aoi->num_of_tai].plmn_id, tai->plmn_id);
            aoi->tai[aoi->num_of_tai++].tac = ogs_uint24_from_string_hexadecimal(tai->tac);
        }
    }
    if (info->ncgi_list) {
        aoi->nr_cgi = ogs_calloc(info->ncgi_list->count + 1, sizeof(*aoi->nr_cgi));
        ogs_assert(aoi->nr_cgi);
        OpenAPI_list_for_each(info->ncgi_list, node) {
            OpenAPI_ncgi_t *ncgi = node->data;

            if (!ncgi || !ncgi->nr_cell_id || !ncgi->plmn_id || !ncgi->plmn_id->mcc || !ncgi->plmn_id->mnc)
                goto invalid;
            ogs_sbi_parse_plmn_id(&aoi->nr_cgi[aoi->num_of_nr_cgi].plmn_id, ncgi->plmn_id);
            aoi->nr_cgi[aoi->num_of_nr_cgi++].cell_id = ogs_uint64_from_string_hexadecimal(ncgi->nr_cell_id);
        }
    }
    if (info->global_ran_node_id_list) {
        aoi->gnb = ogs_calloc(info->global_ran_node_id_list->count + 1, sizeof(*aoi->gnb));
        ogs_assert(aoi->gnb);
        OpenAPI_list_for_each(info->global_ran_node_id_list, node) {
            OpenAPI_global_ran_node_id_t *ran = node->data;

            if (!ran || !ran->plmn_id || !ran->plmn_id->mcc || !ran->plmn_id->mnc)
                goto invalid;
            if (!ran->g_nb_id)
                continue;       /* not an NG-RAN node of this AMF */
            if (!ran->g_nb_id->g_nb_value || ran->g_nb_id->bit_length < 22 || ran->g_nb_id->bit_length > 32)
                goto invalid;
            ogs_sbi_parse_plmn_id(&aoi->gnb[aoi->num_of_gnb].plmn_id, ran->plmn_id);
            aoi->gnb[aoi->num_of_gnb].bit_length = ran->g_nb_id->bit_length;
            aoi->gnb[aoi->num_of_gnb++].gnb_id = ogs_uint64_from_string_hexadecimal(ran->g_nb_id->g_nb_value);
        }
    }
    if (aoi->num_of_tai + aoi->num_of_nr_cgi + aoi->num_of_gnb == 0)
        goto invalid;

    aoi->id = ++last_aoi_id ? last_aoi_id : ++last_aoi_id;

    return true;

invalid:
    aoi_clear(aoi);
    return false;
}

static void aoi_clear(amf_aoi_t *aoi)
{
    if (aoi->tai)
        ogs_free(aoi->tai);
    if (aoi->nr_cgi)
        ogs_free(aoi->nr_cgi);
    if (aoi->gnb)
        ogs_free(aoi->gnb);
    memset(aoi, 0, sizeof(*aoi));
}

/* === Presence (TS 23.502 V19.10.0 clause D.1) === */

static bool gnb_is(const amf_aoi_gnb_t *aoi_gnb, const ogs_nr_cgi_t *nr_cgi)
{
    return memcmp(&aoi_gnb->plmn_id, &nr_cgi->plmn_id, OGS_PLMN_ID_LEN) == 0 &&
            (nr_cgi->cell_id >> (36 - aoi_gnb->bit_length)) == aoi_gnb->gnb_id;
}

static bool aoi_has_tai(const amf_aoi_t *aoi, const ogs_5gs_tai_t *tai)
{
    int i;

    for (i = 0; i < aoi->num_of_tai; i++) {
        if (memcmp(&aoi->tai[i], tai, sizeof(*tai)) == 0)
            return true;
    }

    return false;
}

static bool aoi_has_location(const amf_aoi_t *aoi, const ogs_5gs_tai_t *nr_tai, const ogs_nr_cgi_t *nr_cgi)
{
    int i;

    if (aoi_has_tai(aoi, nr_tai))
        return true;
    for (i = 0; i < aoi->num_of_nr_cgi; i++) {
        if (memcmp(&aoi->nr_cgi[i], nr_cgi, sizeof(*nr_cgi)) == 0)
            return true;
    }
    for (i = 0; i < aoi->num_of_gnb; i++) {
        if (gnb_is(&aoi->gnb[i], nr_cgi))
            return true;
    }

    return false;
}

/*
 * TS 23.502 V19.10.0 clause D.1: “In the case the UE is served by a MBSR, the AMF may consider the additional ULI provided by the NG-RAN node (as defined in clause 5.35A.6 of TS 23.501 [2]) when determining the UE presence in Area of Interest.”
 *
 * [Implementation-defined] Jaime (UPV): if the operator says so, the UE is also in the area when its MBSR is, whatever
 * the NG-RAN reports of the cell of the UE.
 */
static bool aoi_has_mbsr_of(const amf_aoi_t *aoi, amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    return amf_self()->mbsr.locates_its_ues && ran_ue && ran_ue->saved.has_mbsr &&
        aoi_has_location(aoi, &ran_ue->saved.mbsr_nr_tai, &ran_ue->saved.mbsr_nr_cgi);
}

/* A gNB that is not connected to this AMF may have cells in any TAI */
static bool gnb_is_in_tai(amf_gnb_t *gnb, const ogs_5gs_tai_t *tai, int num_of_tai)
{
    return !gnb || amf_gnb_supports_tai(gnb, tai, num_of_tai);
}

/* By the Registration Area alone: IN if the area contains it, OUT if it contains no part of the area */
static OpenAPI_presence_state_e presence_by_registration_area(const amf_aoi_t *aoi, amf_ue_t *amf_ue)
{
    ogs_5gs_tai_t tai[AMF_MAX_NUM_OF_RA_TAI];
    int num = amf_registration_area_tai(amf_ue, tai, AMF_MAX_NUM_OF_RA_TAI);
    int i, inside = 0;

    if (num == 0)
        return OpenAPI_presence_state_UNKNOWN;
    for (i = 0; i < num; i++)
        inside += aoi_has_tai(aoi, &tai[i]);
    if (inside == num)
        return OpenAPI_presence_state_IN_AREA;
    if (inside)
        return OpenAPI_presence_state_UNKNOWN;

    for (i = 0; i < aoi->num_of_gnb; i++) {
        if (gnb_is_in_tai(amf_gnb_find_by_gnb_id(aoi->gnb[i].gnb_id), tai, num))
            return OpenAPI_presence_state_UNKNOWN;
    }
    for (i = 0; i < aoi->num_of_nr_cgi; i++) {
        amf_gnb_t *gnb = NULL;

        ogs_list_for_each(&amf_self()->gnb_list, gnb) {
            if (gnb->gnb_id_length && (aoi->nr_cgi[i].cell_id >> (36 - gnb->gnb_id_length)) == gnb->gnb_id)
                break;
        }
        if (gnb_is_in_tai(gnb, tai, num))
            return OpenAPI_presence_state_UNKNOWN;
    }

    return OpenAPI_presence_state_OUT_OF_AREA;
}

static OpenAPI_presence_state_e presence_of(const amf_aoi_t *aoi, amf_ue_t *amf_ue)
{
    if (!ue_is_registered(amf_ue))
        return OpenAPI_presence_state_UNKNOWN;
    if (!CM_CONNECTED(amf_ue))
        return presence_by_registration_area(aoi, amf_ue);
    if (aoi_has_mbsr_of(aoi, amf_ue))
        return OpenAPI_presence_state_IN_AREA;

    switch (amf_location_reporting_presence(amf_ue, aoi->id)) {
    case AMF_AOI_PRESENCE_IN:
        return OpenAPI_presence_state_IN_AREA;
    case AMF_AOI_PRESENCE_OUT:
        return OpenAPI_presence_state_OUT_OF_AREA;
    case AMF_AOI_PRESENCE_UNKNOWN:
        return OpenAPI_presence_state_UNKNOWN;
    default:
        return aoi_has_location(aoi, &amf_ue->nr_tai, &amf_ue->nr_cgi) ?
            OpenAPI_presence_state_IN_AREA : OpenAPI_presence_state_OUT_OF_AREA;
    }
}

/* === Reports === */

static OpenAPI_amf_event_report_t *report_new(evts_subscription_t *sub, evts_event_t *event, int remaining);
static void report_add_ue(evts_subscription_t *sub, OpenAPI_amf_event_report_t *report, amf_ue_t *amf_ue, evts_ue_t *ue);
static void report_add_area(OpenAPI_amf_event_report_t *report, evts_event_t *event, int index,
        OpenAPI_presence_state_e presence);

static bool location_filter_has(evts_event_t *event, OpenAPI_location_filter_e filter)
{
    OpenAPI_lnode_t *node = NULL;

    /* TS 29.518 V19.8.0 clause 6.2.6.2.3: without it, "it indicates the change of the TA used by the UE should be
     * reported" */
    if (!event->info->location_filter_list)
        return filter == OpenAPI_location_filter_TAI;
    OpenAPI_list_for_each(event->info->location_filter_list, node) {
        if ((OpenAPI_location_filter_e)(uintptr_t)node->data == filter)
            return true;
    }

    return false;
}

static bool location_has_changed(evts_event_t *event, evts_ue_t *ue, amf_ue_t *amf_ue)
{
    int shift = 36 - amf_ue->nr_cgi_gnb_id_length;

    if (location_filter_has(event, OpenAPI_location_filter_TAI) &&
            memcmp(&ue->nr_tai, &amf_ue->nr_tai, sizeof(ue->nr_tai)) != 0)
        return true;
    if (location_filter_has(event, OpenAPI_location_filter_CELL_ID) &&
            memcmp(&ue->nr_cgi, &amf_ue->nr_cgi, sizeof(ue->nr_cgi)) != 0)
        return true;
    return location_filter_has(event, OpenAPI_location_filter_RAN_NODE) &&
            (memcmp(&ue->nr_cgi.plmn_id, &amf_ue->nr_cgi.plmn_id, OGS_PLMN_ID_LEN) != 0 ||
             (ue->nr_cgi.cell_id >> shift) != (amf_ue->nr_cgi.cell_id >> shift));
}

static bool location_is_due(evts_subscription_t *sub, evts_event_t *event, evts_ue_t *ue, amf_ue_t *amf_ue,
        evts_reason_e reason)
{
    if (!amf_ue->ue_location_timestamp || reason == EVTS_GONE)
        return false;
    if (reason == EVTS_IMMEDIATE)
        return true;
    if (!ue_is_registered(amf_ue))
        return false;
    if (!ue->reported)
        return ue->last_known || amf_ue->ue_location_timestamp >= ue->since;
    if (reason == EVTS_PERIOD)
        return true;
    if (sub->trigger != OpenAPI_amf_event_trigger_CONTINUOUS || !location_has_changed(event, ue, amf_ue))
        return false;
    if (ogs_time_now() < ue->not_before) {
        if (!sub->next_interval || ue->not_before < sub->next_interval)
            sub->next_interval = ue->not_before;
        return false;
    }

    return true;
}

/* The report of the event for the UE, or NULL if there is nothing to report */
static OpenAPI_amf_event_report_t *report_if_due(
        evts_subscription_t *sub, evts_event_t *event, amf_ue_t *amf_ue, evts_reason_e reason)
{
    OpenAPI_amf_event_report_t *report = NULL;
    evts_ue_t *ue = NULL;
    int i;

    if (!event->started || event->done)
        return NULL;
    ue = event_ue(sub, event, amf_ue, true);
    if (!ue->selected || ue->transferred || ue->remaining == 0)
        return NULL;

    if (event->info->type == OpenAPI_amf_event_type_LOCATION_REPORT) {
        if (!location_is_due(sub, event, ue, amf_ue, reason))
            return NULL;
        report = report_new(sub, event, ue->remaining - 1);
        ue->nr_tai = amf_ue->nr_tai;
        ue->nr_cgi = amf_ue->nr_cgi;
        if (event->info->is_min_interval)
            ue->not_before = ogs_time_now() + ogs_time_from_sec(event->info->min_interval);
    } else {
        for (i = 0; i < event->num_of_aoi; i++) {
            OpenAPI_presence_state_e presence = reason == EVTS_GONE ?
                OpenAPI_presence_state_UNKNOWN : presence_of(&event->aoi[i], amf_ue);

            /* TS 29.518 V19.8.0 clause 5.3.1.2: of any UE, a first report only if it is in the area */
            if (presence == ue->presence[i] ||
                    (!ue->presence[i] && target_is_any_ue(sub) && presence != OpenAPI_presence_state_IN_AREA))
                continue;
            if (!report)
                report = report_new(sub, event, ue->remaining - 1);
            report_add_area(report, event, i, presence);
            ue->presence[i] = presence;
        }
        if (!report)
            return NULL;
    }

    report_add_ue(sub, report, amf_ue, ue);
    ue->reported = true;
    if (ue->remaining > 0)
        ue->remaining--;

    return report;
}

/* The first reports of the events that are new in the subscription: those for the answer, then the others */
static void first_reports(evts_subscription_t *sub, bool in_response, OpenAPI_list_t *report_list)
{
    evts_event_t *event = NULL;
    amf_ue_t *amf_ue = NULL;

    ogs_list_for_each(&sub->event_list, event) {
        bool immediate = event->info->is_immediate_flag && event->info->immediate_flag;
        int num = report_list->count;

        if (event->started || (in_response && !(immediate && sub->report_in_response)))
            continue;
        event->started = true;

        ogs_list_for_each(&amf_self()->amf_ue_list, amf_ue) {
            OpenAPI_amf_event_report_t *report = NULL;

            if (!target_is(sub, amf_ue))
                continue;
            report = report_if_due(sub, event, amf_ue, immediate ? EVTS_IMMEDIATE : EVTS_CHANGE);
            if (report)
                OpenAPI_list_add(report_list, report);
        }

        if (!target_is_any_ue(sub))
            continue;
        event->done = sub->trigger == OpenAPI_amf_event_trigger_ONE_TIME;
        /* TS 29.518 V19.8.0 clause 5.3.1.2: “if no UE is currently "IN" the Area of Interest (AOI), the AMF shall
         * generate a report only including the AnyUe indication (without any UE ID) and the subscribed AOI with the
         * presence status set to "IN"” */
        if (event->info->type == OpenAPI_amf_event_type_PRESENCE_IN_AOI_REPORT && report_list->count == num) {
            OpenAPI_amf_event_report_t *report = report_new(sub, event, event->done ? 0 : -1);
            int i;

            for (i = 0; i < event->num_of_aoi; i++)
                report_add_area(report, event, i, OpenAPI_presence_state_IN_AREA);
            OpenAPI_list_add(report_list, report);
        }
    }
}

/* \p remaining: the reports left after this one; negative if there is no limit */
static OpenAPI_amf_event_report_t *report_new(evts_subscription_t *sub, evts_event_t *event, int remaining)
{
    OpenAPI_amf_event_report_t *report = ogs_calloc(1, sizeof(*report));

    ogs_assert(report);
    report->type = event->info->type;
    report->time_stamp = ogs_sbi_gmtime_string(ogs_time_now());
    report->state = ogs_calloc(1, sizeof(*report->state));
    ogs_assert(report->state);
    report->state->active = remaining != 0;
    if (remaining >= 0) {
        report->state->is_remain_reports = true;
        report->state->remain_reports = remaining;
    }
    if (sub->expiry && remaining != 0) {
        report->state->is_remain_duration = true;
        report->state->remain_duration = ogs_max(0, ogs_time_sec(sub->expiry - ogs_time_now()));
    }
    if (target_is_any_ue(sub)) {
        report->is_any_ue = true;
        report->any_ue = true;
    }
    if (event->info->is_ref_id) {
        report->is_ref_id = true;
        report->ref_id = event->info->ref_id;
    }

    return report;
}

static void report_add_ue(evts_subscription_t *sub, OpenAPI_amf_event_report_t *report, amf_ue_t *amf_ue, evts_ue_t *ue)
{
    OpenAPI_nr_location_t *nr_location = NULL;
    int age;

    report->supi = ogs_strdup(amf_ue->supi);
    if (sub->info->gpsi)
        report->gpsi = ogs_strdup(sub->info->gpsi);
    else if (amf_ue->num_of_msisdn)
        report->gpsi = ogs_msprintf(OGS_ID_GPSI_TYPE_MSISDN "-%s", amf_ue->msisdn[0]);
    if (sub->info->pei)
        report->pei = ogs_strdup(sub->info->pei);

    if (!amf_ue->ue_location_timestamp)
        return;
    nr_location = ogs_sbi_build_nr_location(&amf_ue->nr_tai, &amf_ue->nr_cgi);
    ogs_assert(nr_location);
    nr_location->ue_location_timestamp = ogs_sbi_gmtime_string(amf_ue->ue_location_timestamp);
    /* TS 29.571: in minutes, up to 32767. Other than 0 for a last known location (TS 29.518 V19.8.0 clause 5.3.2.2.2). */
    age = ogs_min(32767, ogs_time_sec(ogs_time_now() - amf_ue->ue_location_timestamp) / 60);
    if (age == 0 && !CM_CONNECTED(amf_ue))
        age = 1;
    nr_location->is_age_of_location_information = true;
    nr_location->age_of_location_information = age;
    report->location = ogs_calloc(1, sizeof(*report->location));
    ogs_assert(report->location);
    report->location->nr_location = nr_location;
}

static void report_add_area(OpenAPI_amf_event_report_t *report, evts_event_t *event, int index,
        OpenAPI_presence_state_e presence)
{
    OpenAPI_amf_event_area_t *subscribed = OpenAPI_list_find(event->info->area_list, index)->data;
    OpenAPI_amf_event_area_t *area = ogs_calloc(1, sizeof(*area));

    ogs_assert(area);
    area->presence_info = OpenAPI_presence_info_copy(NULL, subscribed->presence_info);
    ogs_assert(area->presence_info);
    area->presence_info->presence_state = presence;
    if (!report->area_list) {
        report->area_list = OpenAPI_list_create();
        ogs_assert(report->area_list);
    }
    OpenAPI_list_add(report->area_list, area);
}

static void report_list_free(OpenAPI_list_t *report_list)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(report_list, node)
        OpenAPI_amf_event_report_free(node->data);
    OpenAPI_list_free(report_list);
}

/* Sends the reports, if any, and frees them. True if they were the last ones: the subscription is gone. */
static bool notify(evts_subscription_t *sub, OpenAPI_list_t *report_list)
{
    bool over = false;

    if (report_list->count) {
        OpenAPI_amf_event_notification_t notification;
        ogs_sbi_message_t message;

        memset(&notification, 0, sizeof(notification));
        notification.notify_correlation_id = sub->info->notify_correlation_id;
        notification.report_list = report_list;
        memset(&message, 0, sizeof(message));
        message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
        message.h.uri = sub->info->event_notify_uri;
        message.AmfEventNotification = &notification;
        amf_sbi_send_event_notify(sub->info->event_notify_uri, ogs_sbi_build_request(&message), sub->id);

        over = subscription_is_over(sub);
        if (over)
            subscription_remove(sub);
    }
    report_list_free(report_list);

    return over;
}

void amf_evts_consumer_is_gone(uint32_t subscription_id)
{
    evts_subscription_t *sub = NULL;

    ogs_list_for_each(&subscription_list, sub) {
        if (sub->id == subscription_id) {
            ogs_warn("Namf_EventExposure: the consumer has no context for the subscription [%s]", sub->name);
            subscription_remove(sub);
            return;
        }
    }
}

/* === Locating the UEs === */

/* A location event of one UE without the immediateFlag waits for the current location: from the NG-RAN node in
 * CM-CONNECTED, from the answer to the paging in CM-IDLE */
static void locate(evts_subscription_t *sub)
{
    evts_event_t *event = NULL;
    amf_ue_t *amf_ue = NULL;
    bool waiting = false;
    int r;

    if (!target_is_one_ue(sub))
        return;
    ogs_list_for_each(&amf_self()->amf_ue_list, amf_ue) {
        if (target_is(sub, amf_ue))
            break;
    }
    if (!amf_ue)
        return;
    ogs_list_for_each(&sub->event_list, event) {
        evts_ue_t *ue = event_ue(sub, event, amf_ue, false);

        if (event->info->type == OpenAPI_amf_event_type_LOCATION_REPORT && ue && !ue->reported)
            waiting = true;
    }
    if (!waiting || !ue_is_registered(amf_ue))
        return;

    if (CM_CONNECTED(amf_ue)) {
        if (!amf_location_reporting_direct(amf_ue)) {
            amf_evts_ue_not_located(amf_ue);    /* may end the subscription */
            return;
        }
        sub->locate_until = ogs_time_now() + EVTS_LOCATE_TIME;
        timer_update(sub);
    } else if (!amf_ue->t3513.timer->running) {
        r = ngap_send_paging(amf_ue);
        ogs_expect(r == OGS_OK);
    }
}

/* TS 23.501 V19.9.0 clause 5.6.11: what the NG-RAN node has to report for the UE. Nothing for the areas whose presence
 * the Registration Area alone decides, nor for those made of gNBs, as the AMF sees the UE change of gNB. */
static void ran_reporting_update(amf_ue_t *amf_ue)
{
    evts_subscription_t *sub = NULL;
    evts_event_t *event = NULL;
    const amf_aoi_t *aoi[AMF_MAX_NUM_OF_AOI];
    ogs_5gs_tai_t tai[AMF_MAX_NUM_OF_RA_TAI];
    int num_of_ra = 0, num = 0, i, j, n;
    bool cell = false;

    if (!CM_CONNECTED(amf_ue))
        return;
    num_of_ra = amf_registration_area_tai(amf_ue, tai, AMF_MAX_NUM_OF_RA_TAI);

    ogs_list_for_each(&subscription_list, sub) {
        /* [Implementation-defined] Jaime (UPV): for any UE the AMF relies on the location it has, without a request for
         * each UE */
        if (target_is_any_ue(sub) || !target_is(sub, amf_ue))
            continue;
        ogs_list_for_each(&sub->event_list, event) {
            evts_ue_t *ue = event_ue(sub, event, amf_ue, false);

            if (!ue || !ue->selected || ue->transferred || ue->remaining == 0)
                continue;
            if (event->info->type == OpenAPI_amf_event_type_LOCATION_REPORT) {
                if (sub->trigger != OpenAPI_amf_event_trigger_ONE_TIME &&
                        (location_filter_has(event, OpenAPI_location_filter_CELL_ID) ||
                         (location_filter_has(event, OpenAPI_location_filter_TAI) && num_of_ra > 1)))
                    cell = true;
                continue;
            }
            for (i = 0; i < event->num_of_aoi; i++) {
                if (event->aoi[i].num_of_tai + event->aoi[i].num_of_nr_cgi == 0 ||
                        presence_by_registration_area(&event->aoi[i], amf_ue) != OpenAPI_presence_state_UNKNOWN)
                    continue;
                for (n = 0, j = 0; j < num_of_ra; j++)
                    n += aoi_has_tai(&event->aoi[i], &tai[j]);
                /* What does not fit in the request is followed by the serving cell */
                if (num == AMF_MAX_NUM_OF_AOI || n > NGAP_maxnoofTAIinAoI ||
                        event->aoi[i].num_of_nr_cgi > NGAP_maxnoofCellinAoI ||
                        event->aoi[i].num_of_gnb > NGAP_maxnoofRANNodeinAoI)
                    cell = true;
                else
                    aoi[num++] = &event->aoi[i];
            }
        }
    }

    amf_location_reporting_update(amf_ue, cell, aoi, num);
}

static void ran_reporting_update_target(evts_subscription_t *sub)
{
    amf_ue_t *amf_ue = NULL;

    if (target_is_any_ue(sub))
        return;
    ogs_list_for_each(&amf_self()->amf_ue_list, amf_ue) {
        if (target_is(sub, amf_ue))
            ran_reporting_update(amf_ue);
    }
}

/* === Change of AMF (TS 29.518 V19.8.0 clause 5.2.2.2.1.1) === */

static OpenAPI_ext_amf_event_subscription_t *transferred_subscription(evts_subscription_t *sub, amf_ue_t *amf_ue);
static void take_over(amf_ue_t *amf_ue, OpenAPI_ext_amf_event_subscription_t *transferred);
static evts_subscription_t *same_group_subscription(OpenAPI_amf_event_subscription_t *info);
static void take_remaining_reports(
        evts_subscription_t *sub, amf_ue_t *amf_ue, OpenAPI_amf_event_subscription_t *info);
static int remaining_reports(
        evts_subscription_t *sub, OpenAPI_amf_event_t *info, OpenAPI_amf_event_mode_t *options);
static bool same_string(const char *a, const char *b);
static void notify_subscription_id(evts_subscription_t *sub, amf_ue_t *amf_ue);
static cJSON *parsed(cJSON *json);

/* In the old AMF. NULL if there is none; the caller frees it with amf_evts_transferred_list_free(). */
OpenAPI_list_t *amf_evts_transferred_list(amf_ue_t *amf_ue)
{
    OpenAPI_list_t *list = OpenAPI_list_create();
    evts_subscription_t *sub = NULL;

    ogs_assert(amf_ue);
    ogs_assert(list);

    ogs_list_for_each(&subscription_list, sub) {
        OpenAPI_ext_amf_event_subscription_t *transferred = NULL;

        if (target_is_any_ue(sub) || !target_is(sub, amf_ue))
            continue;
        transferred = transferred_subscription(sub, amf_ue);
        if (transferred)
            OpenAPI_list_add(list, transferred);
    }
    if (!list->count) {
        OpenAPI_list_free(list);
        return NULL;
    }

    return list;
}

void amf_evts_transferred_list_free(OpenAPI_list_t *list)
{
    OpenAPI_lnode_t *node = NULL;

    if (!list)
        return;
    OpenAPI_list_for_each(list, node)
        OpenAPI_ext_amf_event_subscription_free(node->data);
    OpenAPI_list_free(list);
}

/*
 * The maxReports of each event and that of the options:
 * TS 29.518 V19.8.0 table 6.2.6.2.3-1: “the remaining number of reports for the event subscription for this specific UE, in the case of a group event subscription. If the group subscription has not expired and all reports have been sent already for this event, the remaining number of reports shall be set to "0".”
 * TS 29.518 V19.8.0 table 6.2.6.2.6-1: “the maximum number of reports for each event of the AMF event subscription for each individual member of the group, in the case of a group event subscription.”
 * [Implementation-defined] Jaime (UPV): the clause 5.2.2.2.1.1 gives the maxReports of the options as an example of what is of the UE, and
 * the tables, which are followed, do not. The subscription of one UE only has the events that still have something to report of it, NULL if there are none,
 * and its options have the largest number of them.
 */
static OpenAPI_ext_amf_event_subscription_t *transferred_subscription(evts_subscription_t *sub, amf_ue_t *amf_ue)
{
    OpenAPI_ext_amf_event_subscription_t *transferred = NULL;
    OpenAPI_amf_event_subscription_t *view = subscription_view(sub);
    OpenAPI_lnode_t *node = view->event_list->first;
    evts_event_t *event = NULL;
    cJSON *json = NULL;
    bool is_of_group = !target_is_one_ue(sub);
    int largest = 0;

    ogs_list_for_each(&sub->event_list, event) {
        OpenAPI_lnode_t *next = node->next;
        OpenAPI_amf_event_t *info = node->data;
        evts_ue_t *ue = event_ue(sub, event, amf_ue, true);

        if (is_of_group && view->options && !view->options->is_max_reports && info->is_max_reports) {
            view->options->is_max_reports = true;
            view->options->max_reports = info->max_reports;
        }
        if (ue->remaining == 0 || !ue->selected || ue->transferred) {
            if (is_of_group) {
                info->is_max_reports = true;
                info->max_reports = 0;
            } else {
                OpenAPI_list_remove(view->event_list, node);
                OpenAPI_amf_event_free(info);
            }
        } else {
            info->is_max_reports = ue->remaining > 0 && sub->trigger != OpenAPI_amf_event_trigger_ONE_TIME;
            info->max_reports = info->is_max_reports ? ue->remaining : 0;
            largest = ogs_max(largest, ue->remaining);
        }
        node = next;
    }
    if (view->options && view->options->is_max_reports && !is_of_group && largest > 0)
        view->options->max_reports = largest;

    /* the one type has all the attributes of the other */
    if (view->event_list->count) {
        json = parsed(OpenAPI_amf_event_subscription_convertToJSON(view));
        transferred = OpenAPI_ext_amf_event_subscription_parseFromJSON(json);
        ogs_expect(transferred);
        cJSON_Delete(json);
    }
    OpenAPI_amf_event_subscription_free(view);

    return transferred;
}

/* In the old AMF, when the UE is registered in the new one */
void amf_evts_ue_transferred(amf_ue_t *amf_ue)
{
    evts_subscription_t *sub = NULL, *next = NULL;
    evts_event_t *event = NULL;

    ogs_assert(amf_ue);

    ogs_list_for_each_safe(&subscription_list, next, sub) {
        if (!target_is(sub, amf_ue))
            continue;
        if (target_is_one_ue(sub)) {
            subscription_remove(sub);
            continue;
        }
        /* "the source AMF shall not delete the UE group Id related subscription until the expiry" */
        ogs_list_for_each(&sub->event_list, event)
            event_ue(sub, event, amf_ue, true)->transferred = true;
    }
}

/* In the new AMF, once the UE is registered */
void amf_evts_take_over(amf_ue_t *amf_ue)
{
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(amf_ue);

    OpenAPI_list_for_each(amf_ue->transferred_event_subscription_list, node)
        if (node->data)
            take_over(amf_ue, node->data);
    amf_evts_transferred_list_free(amf_ue->transferred_event_subscription_list);
    amf_ue->transferred_event_subscription_list = NULL;
}

/*
 * [Implementation-defined] Jaime (UPV): the subscription has a new id also between AMFs of the same set. What the old AMF
 * reported last is not known, so the first report is the current status.
 */
static void take_over(amf_ue_t *amf_ue, OpenAPI_ext_amf_event_subscription_t *transferred)
{
    cJSON *json = parsed(OpenAPI_ext_amf_event_subscription_convertToJSON(transferred));
    OpenAPI_amf_event_subscription_t *info = OpenAPI_amf_event_subscription_parseFromJSON(json);
    const char *detail = NULL;
    evts_subscription_t *sub = NULL;
    evts_event_t *event = NULL;
    OpenAPI_lnode_t *node = NULL;
    ogs_time_t expiry = 0;
    bool unsupported;

    cJSON_Delete(json);
    if (!info || !info->event_notify_uri || !info->notify_correlation_id || !info->nf_id || !target_is_valid(info) ||
            !amf_namf_notify_uri_is_valid(info->event_notify_uri) ||
            (info->subs_change_notify_uri && !amf_namf_notify_uri_is_valid(info->subs_change_notify_uri)) ||
            mode_error(info->options, &expiry, &detail)) {
        ogs_error("[%s] Namf_EventExposure: invalid subscription of the old AMF %s", amf_ue->supi, detail ? detail : "");
        goto cleanup;
    }

    if (info->group_id) {
        sub = same_group_subscription(info);
        if (sub) {
            take_remaining_reports(sub, amf_ue, info);
            goto cleanup;
        }
    }
    if (ogs_list_count(&subscription_list) >= EVTS_MAX_NUM_OF_SUBSCRIPTION) {
        ogs_error("[%s] Namf_EventExposure: too many subscriptions", amf_ue->supi);
        goto cleanup;
    }
    /* that was for the consumer that subscribed */
    OpenAPI_list_for_each(info->event_list, node)
        if (node->data)
            ((OpenAPI_amf_event_t *)node->data)->is_immediate_flag = false;
    sub = subscription_new(info, &unsupported);
    if (!sub)
        goto cleanup;
    if (!subscription_start(sub, expiry)) {
        ogs_error("[%s] Namf_EventExposure: no timer for the subscription", amf_ue->supi);
        subscription_free(sub);
        goto cleanup;
    }
    ogs_list_for_each(&sub->event_list, event) {
        evts_ue_t *ue = event_ue(sub, event, amf_ue, true);

        event->started = true;
        ue->selected = true;        /* the old AMF has not transferred the others */
        ue->last_known = true;
        ue->remaining = remaining_reports(sub, event->info, info->options);
        /* the other members of the group have the reports of the options */
        if (info->group_id)
            event->info->is_max_reports = false;
    }
    notify_subscription_id(sub, amf_ue);
    timer_update(sub);

cleanup:
    if (info)
        OpenAPI_amf_event_subscription_free(info);
}

/* The one that has the same group, URI and correlation id for the change of its id */
static evts_subscription_t *same_group_subscription(OpenAPI_amf_event_subscription_t *info)
{
    evts_subscription_t *sub = NULL;

    ogs_list_for_each(&subscription_list, sub) {
        if (sub->info->group_id && strcmp(sub->info->group_id, info->group_id) == 0 &&
                same_string(sub->info->subs_change_notify_uri, info->subs_change_notify_uri) &&
                same_string(sub->info->subs_change_notify_correlation_id, info->subs_change_notify_correlation_id) &&
                /* without them, this is what tells two subscriptions apart */
                (info->subs_change_notify_uri || info->subs_change_notify_correlation_id ||
                 (strcmp(sub->info->event_notify_uri, info->event_notify_uri) == 0 &&
                  strcmp(sub->info->notify_correlation_id, info->notify_correlation_id) == 0)))
            return sub;
    }

    return NULL;
}

/* An event that was not transferred has nothing left to report of this UE */
static void take_remaining_reports(
        evts_subscription_t *sub, amf_ue_t *amf_ue, OpenAPI_amf_event_subscription_t *info)
{
    evts_event_t *event = NULL;

    ogs_list_for_each(&sub->event_list, event) {
        evts_ue_t *ue = event_ue(sub, event, amf_ue, true);
        OpenAPI_lnode_t *node = NULL;
        OpenAPI_amf_event_t *found = NULL;

        OpenAPI_list_for_each(info->event_list, node) {
            OpenAPI_amf_event_t *event_info = node->data;

            if (event_info && event_info->type == event->info->type &&
                    event_info->is_ref_id == event->info->is_ref_id && event_info->ref_id == event->info->ref_id) {
                found = event_info;
                break;
            }
        }
        ue->selected = found != NULL;
        ue->last_known = true;
        if (found)
            ue->remaining = remaining_reports(sub, found, info->options);
    }
}

/* The lower of both maxReports, see transferred_subscription(); -1 without any */
static int remaining_reports(
        evts_subscription_t *sub, OpenAPI_amf_event_t *info, OpenAPI_amf_event_mode_t *options)
{
    int remaining = info->is_max_reports ? info->max_reports : -1;

    if (sub->trigger == OpenAPI_amf_event_trigger_ONE_TIME)
        return remaining ? 1 : 0;
    if (options && options->is_max_reports && (remaining < 0 || options->max_reports < remaining))
        remaining = options->max_reports;

    return remaining;
}

static bool same_string(const char *a, const char *b)
{
    return (!a && !b) || (a && b && strcmp(a, b) == 0);
}

static void notify_subscription_id(evts_subscription_t *sub, amf_ue_t *amf_ue)
{
    OpenAPI_amf_event_notification_t notification;
    OpenAPI_amf_event_report_t report;
    OpenAPI_amf_event_state_t state;
    ogs_sbi_message_t message;
    char *uri = sub->info->subs_change_notify_uri ? sub->info->subs_change_notify_uri : sub->info->event_notify_uri;

    memset(&state, 0, sizeof(state));
    state.active = true;
    memset(&report, 0, sizeof(report));
    report.type = target_is_one_ue(sub) ?
        OpenAPI_amf_event_type_SUBSCRIPTION_ID_CHANGE : OpenAPI_amf_event_type_SUBSCRIPTION_ID_ADDITION;
    report.state = &state;
    report.time_stamp = ogs_sbi_gmtime_string(ogs_time_now());
    report.subscription_id = subscription_uri(sub, ogs_sbi_server_first());
    report.supi = amf_ue->supi;
    if (!target_is_one_ue(sub) && sub->expiry)
        report.expiry = ogs_sbi_gmtime_string(sub->expiry);

    memset(&notification, 0, sizeof(notification));
    if (sub->info->subs_change_notify_correlation_id)
        notification.subs_change_notify_correlation_id = sub->info->subs_change_notify_correlation_id;
    else
        notification.notify_correlation_id = sub->info->notify_correlation_id;
    notification.report_list = OpenAPI_list_create();
    ogs_assert(notification.report_list);
    OpenAPI_list_add(notification.report_list, &report);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = uri;
    message.AmfEventNotification = &notification;
    amf_sbi_send_event_notify(uri, ogs_sbi_build_request(&message), sub->id);

    OpenAPI_list_free(notification.report_list);
    ogs_free(report.time_stamp);
    ogs_free(report.subscription_id);
    if (report.expiry)
        ogs_free(report.expiry);
}

/* What the text of \p json, which is freed, gives: only that has a value in the booleans that the models read */
static cJSON *parsed(cJSON *json)
{
    char *text = json ? cJSON_PrintUnformatted(json) : NULL;

    ogs_assert(text);
    cJSON_Delete(json);
    json = cJSON_Parse(text);
    ogs_assert(json);
    cJSON_free(text);

    return json;
}
