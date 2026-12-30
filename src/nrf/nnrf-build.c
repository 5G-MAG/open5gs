/*
 * Copyright (C) 2019-2022 by Sukchan Lee <acetcom@gmail.com>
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

#include "nnrf-build.h"

static OpenAPI_nf_profile_t *complete_profile(
        const ogs_sbi_nf_instance_t *nf_instance, bool has_inter_plmn_fqdn);

ogs_sbi_request_t *nrf_nnrf_nfm_build_nf_status_notify(
        ogs_sbi_subscription_data_t *subscription_data,
        OpenAPI_notification_event_type_e event,
        OpenAPI_condition_event_type_e condition_event,
        ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_sbi_header_t header;
    ogs_sbi_server_t *server = NULL;

    OpenAPI_notification_data_t *NotificationData = NULL;
    OpenAPI_subscription_context_t SubscriptionContext;
    OpenAPI_subscr_cond_t SubscrCond;
    bool is_complete;

    ogs_assert(subscription_data);
    ogs_assert(event);
    ogs_assert(nf_instance);
    ogs_assert(nf_instance->id);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = subscription_data->notification_uri;

    message.http.accept = (char *)OGS_SBI_CONTENT_PROBLEM_TYPE;

    NotificationData = ogs_calloc(1, sizeof(*NotificationData));
    if (!NotificationData) {
        ogs_error("No NotificationData");
        goto end;
    }

    NotificationData->event = event;
    NotificationData->condition_event = condition_event;

    /*
     * TS 29.510 V19.8.0 table 6.1.6.2.17-1: “An NRF complying with this release of the specification shall include this attribute, to facilitate to the subscribing entity the identification of the subscription data, or context, that triggered this notification.”
     */
    memset(&SubscrCond, 0, sizeof(SubscrCond));
    SubscrCond.nf_type = subscription_data->subscr_cond.nf_type;
    SubscrCond.service_name = subscription_data->subscr_cond.service_name;
    SubscrCond.nf_instance_id = subscription_data->subscr_cond.nf_instance_id;
    memset(&SubscriptionContext, 0, sizeof(SubscriptionContext));
    SubscriptionContext.subscription_id = subscription_data->id;
    SubscriptionContext.subscr_cond = &SubscrCond;
    NotificationData->subscription_context = &SubscriptionContext;

    server = ogs_sbi_server_first();
    if (!server) {
        ogs_error("No server");
        goto end;
    }

    memset(&header, 0, sizeof(header));
    header.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_nnrf_nfm);
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_NF_INSTANCES;
    header.resource.component[1] = nf_instance->id;

    NotificationData->nf_instance_uri = ogs_sbi_server_uri(server, &header);
    if (!server) {
        ogs_error("No nf_instance_uri");
        goto end;
    }

    /*
     * TS 29.510 V19.8.0 clause 6.1.6.2.17: “it shall include in the notification the "nfProfile" attribute with the full NF Profile of the NF Instance”
     *
     * That is for NF_ADDED. NF_REMOVED is not with the complete profile either.
     */
    is_complete = subscription_data->is_complete_profile && !condition_event &&
        event != OpenAPI_notification_event_type_NF_DEREGISTERED;
    if (is_complete) {
        NotificationData->complete_nf_profile = complete_profile(nf_instance,
                OGS_SBI_FEATURES_IS_SET(subscription_data->requester_features,
                    OGS_SBI_NNRF_NFM_INTER_PLMN_FQDN));
        if (!NotificationData->complete_nf_profile) {
            ogs_error("No complete_nf_profile");
            goto end;
        }
    }

    /*
     * TS 29.510 V19.8.0 clause 6.1.6.2.17: “If "event" attribute takes the value "NF_PROFILE_CHANGED", then one and only one of the "nfProfile", "profileChanges" or "completeNfProfile" attributes shall be present.”
     */
    if (event == OpenAPI_notification_event_type_NF_REGISTERED ||
        (event == OpenAPI_notification_event_type_NF_PROFILE_CHANGED &&
         !is_complete)) {
        NotificationData->nf_profile =
            ogs_nnrf_nfm_build_nf_profile(
                nf_instance,
                subscription_data->subscr_cond.service_name,
                NULL,
                OGS_SBI_FEATURES_IS_SET(subscription_data->requester_features,
                    OGS_SBI_NNRF_NFM_SERVICE_MAP) ? true : false);

        if (!NotificationData->nf_profile) {
            ogs_error("No nf_profile");
            goto end;
        }
        nrf_nnrf_remove_authorization(NotificationData->nf_profile);
    }
/*
 * Callback Header Configuration
 *
 * The 3gpp-Sbi-Callback HTTP header (per 3GPP TS 29.500 v17.9.0) indicates that
 * a message is an asynchronous notification or callback. This header should be
 * included only in HTTP POST requests that are callbacks (e.g., event or
 * notification messages) and must not be added to regular service requests,
 * such as registration (HTTP PUT) or subscription requests.
 */
    message.http.custom.callback =
        (char *)OGS_SBI_CALLBACK_NNRF_NFMANAGEMENT_NF_STATUS_NOTIFY;

    message.NotificationData = NotificationData;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

end:

    if (NotificationData) {
        if (NotificationData->nf_profile)
            ogs_nnrf_nfm_free_nf_profile(NotificationData->nf_profile);
        if (NotificationData->complete_nf_profile)
            OpenAPI_nf_profile_free(NotificationData->complete_nf_profile);
        if (NotificationData->nf_instance_uri)
            ogs_free(NotificationData->nf_instance_uri);
        ogs_free(NotificationData);
    }

    return request;
}

/*
 * TS 29.510 V19.8.0 table 6.1.6.2.17-1: “This IE, if present, shall not contain authorization attributes (such as the "allowedXXX" attributes of the NFProfile or NFService data types).”
 * TS 29.510 V19.8.0 table 6.2.6.2.2-1: “NF instance profiles included in this IE shall not contain authorization attributes (such as the "allowedXXX" attributes of the NFProfile or NFService data types).”
 */
void nrf_nnrf_remove_authorization(OpenAPI_nf_profile_t *NFProfile)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_free(NFProfile->allowed_nf_types);
    NFProfile->allowed_nf_types = NULL;
    OpenAPI_list_for_each(NFProfile->allowed_nssais, node)
        OpenAPI_ext_snssai_free(node->data);
    OpenAPI_list_free(NFProfile->allowed_nssais);
    NFProfile->allowed_nssais = NULL;

    OpenAPI_list_for_each(NFProfile->nf_services, node) {
        OpenAPI_nf_service_t *NFService = node->data;

        OpenAPI_list_free(NFService->allowed_nf_types);
        NFService->allowed_nf_types = NULL;
    }
    OpenAPI_list_for_each(NFProfile->nf_service_list, node) {
        OpenAPI_map_t *map = node->data;
        OpenAPI_nf_service_t *NFService = map->value;

        OpenAPI_list_free(NFService->allowed_nf_types);
        NFService->allowed_nf_types = NULL;
    }
}

static void remove_inter_plmn_fqdn(OpenAPI_nf_service_t *NFService);

/* What the NF has registered, with the attributes that this NRF does not use */
static OpenAPI_nf_profile_t *complete_profile(
        const ogs_sbi_nf_instance_t *nf_instance, bool has_inter_plmn_fqdn)
{
    OpenAPI_nf_profile_t *NFProfile =
        OpenAPI_nf_profile_parseFromJSON(nf_instance->profile);
    OpenAPI_lnode_t *node = NULL;

    if (!NFProfile || has_inter_plmn_fqdn)
        return NFProfile;

    /*
     * TS 29.510 V19.8.0 table 6.1.6.2.2-1: “The NRF shall not send intra-PLMN notifications containing this attribute to subscribing NFs not supporting the "Inter-Plmn-Fqdn" feature (see clause 6.1.9).”
     */
    ogs_free(NFProfile->inter_plmn_fqdn);
    NFProfile->inter_plmn_fqdn = NULL;
    OpenAPI_list_for_each(NFProfile->nf_services, node)
        remove_inter_plmn_fqdn(node->data);
    OpenAPI_list_for_each(NFProfile->nf_service_list, node) {
        OpenAPI_map_t *map = node->data;

        remove_inter_plmn_fqdn(map->value);
    }
    return NFProfile;
}

static void remove_inter_plmn_fqdn(OpenAPI_nf_service_t *NFService)
{
    ogs_free(NFService->inter_plmn_fqdn);
    NFService->inter_plmn_fqdn = NULL;
}
