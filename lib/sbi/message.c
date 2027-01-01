/*
 * Copyright (C) 2019-2024 by Sukchan Lee <acetcom@gmail.com>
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

#include <ctype.h>
#include "ogs-sbi.h"
#include "yuarel.h"

#include "contrib/multipart_parser.h"

static OGS_POOL(request_pool, ogs_sbi_request_t);
static OGS_POOL(response_pool, ogs_sbi_response_t);

static char *build_json(ogs_sbi_message_t *message);
static void mbs_gbr_flow_info_uplink(cJSON *node, bool add);
static int parse_json(ogs_sbi_message_t *message,
        char *content_type, char *json);

static bool build_content(
        ogs_sbi_http_message_t *http, ogs_sbi_message_t *message);
static int parse_content(
        ogs_sbi_message_t *message, ogs_sbi_http_message_t *http);

static bool build_multipart(
        ogs_sbi_http_message_t *http, ogs_sbi_message_t *message);
static int parse_multipart(
        ogs_sbi_message_t *sbi_message, ogs_sbi_http_message_t *http);

static void http_message_free(ogs_sbi_http_message_t *http);

void ogs_sbi_message_init(int num_of_request_pool, int num_of_response_pool)
{
    ogs_pool_init(&request_pool, num_of_request_pool);
    ogs_pool_init(&response_pool, num_of_response_pool);
}

void ogs_sbi_message_final(void)
{
    ogs_pool_final(&request_pool);
    ogs_pool_final(&response_pool);
}

void ogs_sbi_message_free(ogs_sbi_message_t *message)
{
    int i;

    ogs_assert(message);

    /* Discovery Option */
    if (message->param.discovery_option)
        ogs_sbi_discovery_option_free(message->param.discovery_option);

    if (message->param.slice_info_for_registration)
        OpenAPI_slice_info_for_registration_free(
                message->param.slice_info_for_registration);

    /* Query parameters */
    for (i = 0; i < message->param.num_of_fields; i++)
        ogs_free(message->param.fields[i]);
    for (i = 0; i < message->param.num_of_dataset_names; i++)
        ogs_free(message->param.dataset_names[i]);
    /* URL Query Parameter */
    if (message->param.tmgi_list) {
        OpenAPI_lnode_t *node = NULL;
        OpenAPI_list_for_each(message->param.tmgi_list, node) {
            OpenAPI_tmgi_free(node->data);
        }
        OpenAPI_list_free(message->param.tmgi_list);
    }

    /* JSON Data */
    if (message->NFProfile)
        OpenAPI_nf_profile_free(message->NFProfile);
    if (message->ProblemDetails)
        OpenAPI_problem_details_free(message->ProblemDetails);
    if (message->PatchItemList) {
        OpenAPI_lnode_t *node = NULL;
        OpenAPI_list_for_each(message->PatchItemList, node)
            OpenAPI_patch_item_free(node->data);
        OpenAPI_list_free(message->PatchItemList);
    }

    if (message->SubscriptionData)
        OpenAPI_subscription_data_free(message->SubscriptionData);
    if (message->NotificationData)
        OpenAPI_notification_data_free(message->NotificationData);
    if (message->SearchResult)
        OpenAPI_search_result_free(message->SearchResult);
    if (message->AuthenticationInfo)
        OpenAPI_authentication_info_free(message->AuthenticationInfo);
    if (message->AuthenticationInfoRequest)
        OpenAPI_authentication_info_request_free(
                message->AuthenticationInfoRequest);
    if (message->AuthenticationInfoResult)
        OpenAPI_authentication_info_result_free(
                message->AuthenticationInfoResult);
    if (message->AuthenticationSubscription)
        OpenAPI_authentication_subscription_free(
                message->AuthenticationSubscription);
    if (message->UeAuthenticationCtx)
        OpenAPI_ue_authentication_ctx_free(message->UeAuthenticationCtx);
    if (message->ConfirmationData)
        OpenAPI_confirmation_data_free(message->ConfirmationData);
    if (message->ConfirmationDataResponse)
        OpenAPI_confirmation_data_response_free(
                message->ConfirmationDataResponse);
    if (message->AuthEvent)
        OpenAPI_auth_event_free(message->AuthEvent);
    if (message->Amf3GppAccessRegistration)
        OpenAPI_amf3_gpp_access_registration_free(
                message->Amf3GppAccessRegistration);
    if (message->Amf3GppAccessRegistrationModification)
        OpenAPI_amf3_gpp_access_registration_modification_free(
                message->Amf3GppAccessRegistrationModification);
    if (message->SmfRegistration)
        OpenAPI_smf_registration_free(message->SmfRegistration);
    if (message->ProvisionedDataSets)
        OpenAPI_provisioned_data_sets_free(message->ProvisionedDataSets);
    if (message->SubscriptionDataSets)
        OpenAPI_subscription_data_sets_free(message->SubscriptionDataSets);
    if (message->Nssai)
        OpenAPI_nssai_free(message->Nssai);
    if (message->AccessAndMobilitySubscriptionData)
        OpenAPI_access_and_mobility_subscription_data_free(
                message->AccessAndMobilitySubscriptionData);
    if (message->MbsSubscriptionData)
        OpenAPI_mbs_subscription_data_free(message->MbsSubscriptionData);
    if (message->SmfSelectionSubscriptionData)
        OpenAPI_smf_selection_subscription_data_free(
                message->SmfSelectionSubscriptionData);
    if (message->UeContextInSmfData)
        OpenAPI_ue_context_in_smf_data_free(message->UeContextInSmfData);
    if (message->SmContextCreateData)
        OpenAPI_sm_context_create_data_free(message->SmContextCreateData);
    if (message->SmContextCreatedData)
        OpenAPI_sm_context_created_data_free(message->SmContextCreatedData);
    if (message->SmContextCreateError)
        OpenAPI_sm_context_create_error_free(message->SmContextCreateError);
    if (message->SmContextUpdateData)
        OpenAPI_sm_context_update_data_free(message->SmContextUpdateData);
    if (message->SmContextUpdatedData)
        OpenAPI_sm_context_updated_data_free(message->SmContextUpdatedData);
    if (message->SmContextUpdateError)
        OpenAPI_sm_context_update_error_free(message->SmContextUpdateError);
    if (message->SmContextReleaseData)
        OpenAPI_sm_context_release_data_free(message->SmContextReleaseData);
    if (message->SmContextReleasedData)
        OpenAPI_sm_context_released_data_free(message->SmContextReleasedData);
    if (message->PduSessionCreateData)
        OpenAPI_pdu_session_create_data_free(message->PduSessionCreateData);
    if (message->PduSessionCreatedData)
        OpenAPI_pdu_session_created_data_free(message->PduSessionCreatedData);
    if (message->PduSessionCreateError)
        OpenAPI_pdu_session_create_error_free(message->PduSessionCreateError);
    if (message->HsmfUpdateData)
        OpenAPI_hsmf_update_data_free(message->HsmfUpdateData);
    if (message->HsmfUpdatedData)
        OpenAPI_hsmf_updated_data_free(message->HsmfUpdatedData);
    if (message->HsmfUpdateError)
        OpenAPI_hsmf_update_error_free(message->HsmfUpdateError);
    if (message->VsmfUpdateData)
        OpenAPI_vsmf_update_data_free(message->VsmfUpdateData);
    if (message->VsmfUpdatedData)
        OpenAPI_vsmf_updated_data_free(message->VsmfUpdatedData);
    if (message->VsmfUpdateError)
        OpenAPI_vsmf_update_error_free(message->VsmfUpdateError);
    if (message->ReleaseData)
        OpenAPI_release_data_free(message->ReleaseData);
    if (message->ReleasedData)
        OpenAPI_released_data_free(message->ReleasedData);
    if (message->StatusNotification)
        OpenAPI_status_notification_free(message->StatusNotification);
    if (message->SessionManagementSubscriptionDataList) {
        OpenAPI_lnode_t *node = NULL;
        OpenAPI_list_for_each(message->SessionManagementSubscriptionDataList, node)
            OpenAPI_session_management_subscription_data_free(node->data);
        OpenAPI_list_free(message->SessionManagementSubscriptionDataList);
    }
    if (message->N1N2MessageTransferReqData)
        OpenAPI_n1_n2_message_transfer_req_data_free(
                message->N1N2MessageTransferReqData);
    if (message->N1N2MessageTransferRspData)
        OpenAPI_n1_n2_message_transfer_rsp_data_free(
                message->N1N2MessageTransferRspData);
    if (message->N1N2MsgTxfrFailureNotification)
        OpenAPI_n1_n2_msg_txfr_failure_notification_free(
                message->N1N2MsgTxfrFailureNotification);
    if (message->N1MessageNotification)
        OpenAPI_n1_message_notification_free(message->N1MessageNotification);
    if (message->InputData)
        OpenAPI_input_data_free(message->InputData);
    if (message->SmContextStatusNotification)
        OpenAPI_sm_context_status_notification_free(
                message->SmContextStatusNotification);
    if (message->PolicyAssociationRequest)
        OpenAPI_policy_association_request_free(
                message->PolicyAssociationRequest);
    if (message->PolicyAssociation)
        OpenAPI_policy_association_free(message->PolicyAssociation);
    if (message->AmPolicyData)
        OpenAPI_am_policy_data_free(message->AmPolicyData);
    if (message->SmPolicyContextData)
        OpenAPI_sm_policy_context_data_free(message->SmPolicyContextData);
    if (message->SmPolicyDecision)
        OpenAPI_sm_policy_decision_free(message->SmPolicyDecision);
    if (message->SmPolicyData)
        OpenAPI_sm_policy_data_free(message->SmPolicyData);
    if (message->SmPolicyDeleteData)
        OpenAPI_sm_policy_delete_data_free(message->SmPolicyDeleteData);
    if (message->SmPolicyUpdateContextData)
        OpenAPI_sm_policy_update_context_data_free(
                message->SmPolicyUpdateContextData);
    if (message->AuthorizedNetworkSliceInfo)
        OpenAPI_authorized_network_slice_info_free(
                message->AuthorizedNetworkSliceInfo);
    if (message->PcfBinding)
        OpenAPI_pcf_binding_free(message->PcfBinding);
    if (message->PcfBindingPatch)
        OpenAPI_pcf_binding_patch_free(message->PcfBindingPatch);
    if (message->PcfMbsBinding)
        OpenAPI_pcf_mbs_binding_free(message->PcfMbsBinding);
    if (message->PcfMbsBindingPatch)
        OpenAPI_pcf_mbs_binding_patch_free(message->PcfMbsBindingPatch);
    if (message->PcfMbsBindingList) {
        OpenAPI_lnode_t *node;

        OpenAPI_list_for_each(message->PcfMbsBindingList, node)
            OpenAPI_pcf_mbs_binding_free(node->data);
        OpenAPI_list_free(message->PcfMbsBindingList);
    }
    if (message->AppSessionContext)
        OpenAPI_app_session_context_free(message->AppSessionContext);
    if (message->AppSessionContextUpdateDataPatch)
        OpenAPI_app_session_context_update_data_patch_free(message->AppSessionContextUpdateDataPatch);
    if (message->TerminationInfo)
        OpenAPI_termination_info_free(message->TerminationInfo);
    if (message->SmPolicyNotification)
        OpenAPI_sm_policy_notification_free(message->SmPolicyNotification);
    if (message->TerminationNotification)
        OpenAPI_termination_notification_free(message->TerminationNotification);
    if (message->DeregistrationData)
        OpenAPI_deregistration_data_free(message->DeregistrationData);
    if (message->SDMSubscription)
        OpenAPI_sdm_subscription_free(message->SDMSubscription);
    if (message->ModificationNotification)
        OpenAPI_modification_notification_free(message->ModificationNotification);
    if (message->SecNegotiateReqData)
        OpenAPI_sec_negotiate_req_data_free(message->SecNegotiateReqData);
    if (message->SecNegotiateRspData)
        OpenAPI_sec_negotiate_rsp_data_free(message->SecNegotiateRspData);
    if (message->UeContextTransferReqData)
        OpenAPI_ue_context_transfer_req_data_free(message->UeContextTransferReqData);
    if (message->UeContextTransferRspData)
        OpenAPI_ue_context_transfer_rsp_data_free(message->UeContextTransferRspData);
    if (message->UeContextCreateData)
        OpenAPI_ue_context_create_data_free(message->UeContextCreateData);
    if (message->UeContextCreatedData)
        OpenAPI_ue_context_created_data_free(message->UeContextCreatedData);
    if (message->UeContextCreateError)
        OpenAPI_ue_context_create_error_free(message->UeContextCreateError);
    if (message->N2InformationNotification)
        OpenAPI_n2_information_notification_free(message->N2InformationNotification);
    if (message->UeRegStatusUpdateReqData)
        OpenAPI_ue_reg_status_update_req_data_free(message->UeRegStatusUpdateReqData);
    if (message->UeRegStatusUpdateRspData)
        OpenAPI_ue_reg_status_update_rsp_data_free(message->UeRegStatusUpdateRspData);
    if (message->links) {
        OpenAPI_clear_and_free_string_list(message->links->items);
        if (message->links->self)
            ogs_free(message->links->self);

        ogs_free(message->links);
    }
    if (message->TmgiAllocate)
        OpenAPI_tmgi_allocate_free(message->TmgiAllocate);
    if (message->TmgiAllocated)
        OpenAPI_tmgi_allocated_free(message->TmgiAllocated);
    if (message->CreateReqData)
        OpenAPI_create_req_data_free(message->CreateReqData);
    if (message->CreateRspData)
        OpenAPI_create_rsp_data_free(message->CreateRspData);
    if (message->UpdateRspData)
        OpenAPI_update_rsp_data_free(message->UpdateRspData);
    if (message->StatusSubscribeReqData)
        OpenAPI_status_subscribe_req_data_free(message->StatusSubscribeReqData);
    if (message->StatusSubscribeRspData)
        OpenAPI_status_subscribe_rsp_data_free(message->StatusSubscribeRspData);
    if (message->MbsSessionSubscription)
        OpenAPI_mbs_session_subscription_free(message->MbsSessionSubscription);
    if (message->StatusNotifyReqData)
        OpenAPI_status_notify_req_data_free(message->StatusNotifyReqData);
    if (message->ContextStatusSubscribeReqData)
        OpenAPI_context_status_subscribe_req_data_free(message->ContextStatusSubscribeReqData);
    if (message->ContextStatusSubscribeRspData)
        OpenAPI_context_status_subscribe_rsp_data_free(message->ContextStatusSubscribeRspData);
    if (message->ContextStatusSubscription)
        OpenAPI_context_status_subscription_free(message->ContextStatusSubscription);
    if (message->ContextStatusNotifyReqData)
        OpenAPI_context_status_notify_req_data_free(message->ContextStatusNotifyReqData);
    if (message->ContextCreateReqData)
        OpenAPI_context_create_req_data_free(message->ContextCreateReqData);
        // ContextCreateRspData is parsed on every 201-Created Namf_MBSBroadcast ContextCreate response and needs
        // freeing here like its siblings above; otherwise it, and its nested mbs_session_id and
        // n2_mbs_sm_info_list allocations, leak once per successful MBS broadcast session setup.
    if (message->ContextCreateRspData)
        OpenAPI_context_create_rsp_data_free(message->ContextCreateRspData);
    if (message->ContextStatusNotification)
        OpenAPI_context_status_notification_free(message->ContextStatusNotification);
    if (message->ContextStatusNotificationResponse)
        OpenAPI_context_status_notification_response_free(message->ContextStatusNotificationResponse);
    if (message->ContextUpdateReqData)
        OpenAPI_context_update_req_data_free(message->ContextUpdateReqData);
    if (message->ContextUpdateRspData)
        OpenAPI_context_update_rsp_data_free(message->ContextUpdateRspData);
    if (message->NmbsmfContextUpdateReqData)
        OpenAPI_nmbsmf_context_update_req_data_free(message->NmbsmfContextUpdateReqData);
    if (message->NmbsmfContextUpdateRspData)
        OpenAPI_nmbsmf_context_update_rsp_data_free(message->NmbsmfContextUpdateRspData);
    if (message->MbsN2MessageTransferReqData)
        OpenAPI_mbs_n2_message_transfer_req_data_free(
                message->MbsN2MessageTransferReqData);
    if (message->MbsN2MessageTransferRspData)
        OpenAPI_mbs_n2_message_transfer_rsp_data_free(
                message->MbsN2MessageTransferRspData);
    if (message->MbsCommNotification)
        OpenAPI_notification_free(message->MbsCommNotification);
    if (message->MbsPolicyCtxtData)
        OpenAPI_mbs_policy_ctxt_data_free(message->MbsPolicyCtxtData);
    if (message->MbsPolicyCtxtDataUpdate)
        OpenAPI_mbs_policy_ctxt_data_update_free(
                message->MbsPolicyCtxtDataUpdate);
    if (message->MbsPolicyData)
        OpenAPI_mbs_policy_data_free(message->MbsPolicyData);
    if (message->MbsSessPolCtrlData)
        OpenAPI_mbs_sess_pol_ctrl_data_free(message->MbsSessPolCtrlData);
    if (message->IdTranslationResult)
        OpenAPI_id_translation_result_free(message->IdTranslationResult);
    if (message->IdentityData)
        OpenAPI_identity_data_free(message->IdentityData);
    if (message->GroupIdentifiers)
        OpenAPI_group_identifiers_free(message->GroupIdentifiers);
    if (message->IptvConfigData)
        OpenAPI_iptv_config_data_free(message->IptvConfigData);
    if (message->IptvConfigDataPatch)
        OpenAPI_iptv_config_data_patch_free(message->IptvConfigDataPatch);
    if (message->IptvConfigDataList) {
        OpenAPI_lnode_t *node = NULL;
        OpenAPI_list_for_each(message->IptvConfigDataList, node)
            OpenAPI_iptv_config_data_free(node->data);
        OpenAPI_list_free(message->IptvConfigDataList);
    }
    if (message->ApplicationDataSubs)
        OpenAPI_application_data_subs_free(message->ApplicationDataSubs);
    if (message->ApplicationDataSubsList) {
        OpenAPI_lnode_t *node = NULL;
        OpenAPI_list_for_each(message->ApplicationDataSubsList, node)
            OpenAPI_application_data_subs_free(node->data);
        OpenAPI_list_free(message->ApplicationDataSubsList);
    }
    if (message->ApplicationDataChangeNotifList) {
        OpenAPI_lnode_t *node = NULL;
        OpenAPI_list_for_each(message->ApplicationDataChangeNotifList, node)
            OpenAPI_application_data_change_notif_free(node->data);
        OpenAPI_list_free(message->ApplicationDataChangeNotifList);
    }
    if (message->MbsAppSessionCtxt)
        OpenAPI_mbs_app_session_ctxt_free(message->MbsAppSessionCtxt);
    if (message->MbsAppSessionCtxtPatch)
        OpenAPI_mbs_app_session_ctxt_patch_free(message->MbsAppSessionCtxtPatch);
    if (message->ChargingDataRequest)
        OpenAPI_charging_data_request_free(message->ChargingDataRequest);
    if (message->ChargingDataResponse)
        OpenAPI_charging_data_response_free(message->ChargingDataResponse);
    if (message->ChargingNotifyRequest)
        OpenAPI_charging_notify_request_free(message->ChargingNotifyRequest);
    if (message->AmfCreateEventSubscription)
        OpenAPI_amf_create_event_subscription_free(message->AmfCreateEventSubscription);
    if (message->AmfCreatedEventSubscription)
        OpenAPI_amf_created_event_subscription_free(message->AmfCreatedEventSubscription);
    if (message->AmfUpdatedEventSubscription)
        OpenAPI_amf_updated_event_subscription_free(message->AmfUpdatedEventSubscription);
    if (message->AmfEventNotification)
        OpenAPI_amf_event_notification_free(message->AmfEventNotification);
    if (message->AcceptableMbsServInfo)
        cJSON_Delete(message->AcceptableMbsServInfo);
    if (message->EnableGroupReachabilityReqData)
        OpenAPI_enable_group_reachability_req_data_free(
                message->EnableGroupReachabilityReqData);
    if (message->EnableGroupReachabilityRspData)
        OpenAPI_enable_group_reachability_rsp_data_free(
                message->EnableGroupReachabilityRspData);
    if (message->ReachabilityNotificationData)
        OpenAPI_reachability_notification_data_free(
                message->ReachabilityNotificationData);

    /* HTTP Part */
    for (i = 0; i < message->num_of_part; i++) {
        if (message->part[i].pkbuf)
            ogs_pkbuf_free(message->part[i].pkbuf);
    }
}

ogs_sbi_request_t *ogs_sbi_request_new(void)
{
    ogs_sbi_request_t *request = NULL;

    ogs_pool_alloc(&request_pool, &request);
    if (!request) {
        ogs_error("ogs_pool_alloc() failed");
        return NULL;
    }
    memset(request, 0, sizeof(ogs_sbi_request_t));

    request->http.params = ogs_hash_make();
    if (!request->http.params) {
        ogs_error("ogs_hash_make() failed");
        ogs_sbi_request_free(request);
        return NULL;
    }
    request->http.headers = ogs_hash_make();
    if (!request->http.headers) {
        ogs_error("ogs_hash_make() failed");
        ogs_sbi_request_free(request);
        return NULL;
    }

    return request;
}

ogs_sbi_response_t *ogs_sbi_response_new(void)
{
    ogs_sbi_response_t *response = NULL;

    ogs_pool_alloc(&response_pool, &response);
    if (!response) {
        ogs_error("ogs_pool_alloc() failed");
        return NULL;
    }
    memset(response, 0, sizeof(ogs_sbi_response_t));

    response->http.params = ogs_hash_make();
    if (!response->http.params) {
        ogs_error("ogs_hash_make() failed");
        ogs_sbi_response_free(response);
        return NULL;
    }
    response->http.headers = ogs_hash_make();
    if (!response->http.headers) {
        ogs_error("ogs_hash_make() failed");
        ogs_sbi_response_free(response);
        return NULL;
    }

    return response;
}

void ogs_sbi_request_free(ogs_sbi_request_t *request)
{
    ogs_assert(request);

    if (request->h.uri)
        ogs_free(request->h.uri);

    ogs_sbi_header_free(&request->h);
    http_message_free(&request->http);

    ogs_pool_free(&request_pool, request);
}

void ogs_sbi_response_free(ogs_sbi_response_t *response)
{
    ogs_assert(response);

    if (response->h.uri)
        ogs_free(response->h.uri);

    ogs_sbi_header_free(&response->h);
    http_message_free(&response->http);

    ogs_pool_free(&response_pool, response);
}

/*
 * The mandatory custom headers that are carried as the value of the header, and the messages in which the NF service
 * consumer or producer sends and receives each. The 3gpp-Sbi-Message-Priority header (an integer) and the
 * 3gpp-Sbi-NF-Peer-Info header (parts) are handled apart. The ones of the table that are not here:
 * 3gpp-Sbi-Target-apiRoot and 3gpp-Sbi-Discovery-* (built by path.c) and 3gpp-Sbi-Scp-apiRoot (an SCP only).
 * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.3.2.1.
 */
#define CUSTOM_REQUEST  1
#define CUSTOM_RESPONSE 2
static const struct {
    const char *name;
    size_t offset;
    int messages;
} custom_headers[] = {
    { OGS_SBI_CUSTOM_CALLBACK, offsetof(ogs_sbi_message_t, http.custom.callback), CUSTOM_REQUEST },
    { OGS_SBI_CUSTOM_ROUTING_BINDING, offsetof(ogs_sbi_message_t, http.custom.routing_binding), CUSTOM_REQUEST },
    { OGS_SBI_CUSTOM_BINDING, offsetof(ogs_sbi_message_t, http.custom.binding), CUSTOM_REQUEST | CUSTOM_RESPONSE },
    { OGS_SBI_CUSTOM_PRODUCER_ID, offsetof(ogs_sbi_message_t, http.custom.producer_id), CUSTOM_RESPONSE },
    { OGS_SBI_CUSTOM_OCI, offsetof(ogs_sbi_message_t, http.custom.oci), CUSTOM_REQUEST | CUSTOM_RESPONSE },
    { OGS_SBI_CUSTOM_LCI, offsetof(ogs_sbi_message_t, http.custom.lci), CUSTOM_REQUEST | CUSTOM_RESPONSE },
    { OGS_SBI_CUSTOM_CLIENT_CREDENTIALS, offsetof(ogs_sbi_message_t, http.custom.client_credentials), CUSTOM_REQUEST },
    { OGS_SBI_CUSTOM_SOURCE_NF_CLIENT_CREDENTIALS, offsetof(ogs_sbi_message_t, http.custom.source_nf_client_credentials),
        CUSTOM_REQUEST },
    { OGS_SBI_CUSTOM_NRF_URI, offsetof(ogs_sbi_message_t, http.custom.nrf_uri), CUSTOM_REQUEST },
    { OGS_SBI_CUSTOM_TARGET_NF_ID, offsetof(ogs_sbi_message_t, http.custom.target_nf_id), CUSTOM_RESPONSE },
    { OGS_SBI_CUSTOM_MAX_FORWARD_HOPS, offsetof(ogs_sbi_message_t, http.custom.max_forward_hops), CUSTOM_REQUEST },
    { OGS_SBI_CUSTOM_ORIGINATING_NETWORK_ID, offsetof(ogs_sbi_message_t, http.custom.originating_network_id),
        CUSTOM_REQUEST },
    { OGS_SBI_CUSTOM_ACCESS_SCOPE, offsetof(ogs_sbi_message_t, http.custom.access_scope), CUSTOM_REQUEST },
    { OGS_SBI_CUSTOM_ACCESS_TOKEN, offsetof(ogs_sbi_message_t, http.custom.access_token), CUSTOM_RESPONSE },
    { OGS_SBI_CUSTOM_TARGET_NF_GROUP_ID, offsetof(ogs_sbi_message_t, http.custom.target_nf_group_id), CUSTOM_RESPONSE },
    { OGS_SBI_CUSTOM_NRF_URI_CALLBACK, offsetof(ogs_sbi_message_t, http.custom.nrf_uri_callback), CUSTOM_REQUEST },
};

static char **custom_header_field(ogs_sbi_message_t *message, int i)
{
    return (char **)((char *)message + custom_headers[i].offset);
}

/* The value of the header \p name of \p headers (the name without regard to case: the HTTP/2 names are in lower case) */
static char *header_find(ogs_hash_t *headers, const char *name)
{
    ogs_hash_index_t *hi;

    for (hi = ogs_hash_first(headers); hi; hi = ogs_hash_next(hi))
        if (!ogs_strcasecmp(ogs_hash_this_key(hi), name))
            return ogs_hash_this_val(hi);
    return NULL;
}

/* Sets the header \p name of \p headers, instead of the one that is there (its key and value are freed) */
static void header_replace(ogs_hash_t *headers, const char *name, const char *value)
{
    ogs_hash_index_t *hi;
    char *old_key = NULL, *old_val = NULL;

    for (hi = ogs_hash_first(headers); hi; hi = ogs_hash_next(hi)) {
        if (!ogs_strcasecmp(ogs_hash_this_key(hi), name)) {
            old_key = (char *)ogs_hash_this_key(hi);
            old_val = ogs_hash_this_val(hi);
            break;
        }
    }
    if (old_key) {
        ogs_hash_set(headers, old_key, strlen(old_key), NULL);
        ogs_free(old_key);
        ogs_free(old_val);
    }
    ogs_sbi_header_set(headers, name, value);
}

/* The custom headers that are set in the message, as the headers of the HTTP message */
static void build_custom_headers(ogs_hash_t *headers, ogs_sbi_message_t *message, int messages)
{
    size_t i;

    for (i = 0; i < OGS_ARRAY_SIZE(custom_headers); i++) {
        char *value = *custom_header_field(message, (int)i);

        if ((custom_headers[i].messages & messages) && value && *value)
            ogs_sbi_header_set(headers, custom_headers[i].name, value);
    }

    /* A message with a priority of 0 to 31 */
    if (message->http.custom.message_priority_presence) {
        if (message->http.custom.message_priority >= 0 && message->http.custom.message_priority <= 31) {
            char priority[8];

            ogs_snprintf(priority, sizeof(priority), "%d", message->http.custom.message_priority);
            ogs_sbi_header_set(headers, OGS_SBI_CUSTOM_MESSAGE_PRIORITY, priority);
        } else {
            ogs_error("Invalid %s [%d]: 0 to 31", OGS_SBI_CUSTOM_MESSAGE_PRIORITY,
                    message->http.custom.message_priority);
        }
    }
}

/* The custom headers of the HTTP message, in the message */
static void parse_custom_headers(ogs_sbi_message_t *message, ogs_hash_t *headers, int messages)
{
    ogs_hash_index_t *hi;
    size_t i;

    for (hi = ogs_hash_first(headers); hi; hi = ogs_hash_next(hi)) {
        const char *key = ogs_hash_this_key(hi);
        char *value = ogs_hash_this_val(hi);

        if (!key || !value)
            continue;
        if (strncasecmp(key, OGS_SBI_CUSTOM_3GPP_COMMON, strlen(OGS_SBI_CUSTOM_3GPP_COMMON)))
            continue;

        for (i = 0; i < OGS_ARRAY_SIZE(custom_headers); i++) {
            if ((custom_headers[i].messages & messages) && !ogs_strcasecmp(key, custom_headers[i].name)) {
                *custom_header_field(message, (int)i) = value;
                break;
            }
        }

        if (!ogs_strcasecmp(key, OGS_SBI_CUSTOM_MESSAGE_PRIORITY)) {
            char *end = NULL;
            long priority = strtol(value, &end, 10);

            /* 0 to 31: a value that is not one is not a priority */
            if (end != value && !*end && priority >= 0 && priority <= 31) {
                message->http.custom.message_priority_presence = true;
                message->http.custom.message_priority = (int)priority;
            }
        } else if (!ogs_strcasecmp(key, OGS_SBI_CUSTOM_NF_PEER_INFO)) {
            ogs_sbi_peer_info_parse(&message->http.custom.peer_info, value);
        }
    }
}

static const struct {
    const char *name;
    size_t offset;
} peer_info_fields[] = {
    { "srcinst", offsetof(ogs_sbi_peer_info_t, srcinst) },
    { "srcservinst", offsetof(ogs_sbi_peer_info_t, srcservinst) },
    { "srcscp", offsetof(ogs_sbi_peer_info_t, srcscp) },
    { "srcsepp", offsetof(ogs_sbi_peer_info_t, srcsepp) },
    { "dstinst", offsetof(ogs_sbi_peer_info_t, dstinst) },
    { "dstservinst", offsetof(ogs_sbi_peer_info_t, dstservinst) },
    { "dstscp", offsetof(ogs_sbi_peer_info_t, dstscp) },
    { "dstsepp", offsetof(ogs_sbi_peer_info_t, dstsepp) },
    { "dstfqdn", offsetof(ogs_sbi_peer_info_t, dstfqdn) },
    { "srcfqdn", offsetof(ogs_sbi_peer_info_t, srcfqdn) },
};

/*
 * The peers are the peer types of the header, each with its token; a peer type that is not known is ignored.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.3.2.21.
 */
bool ogs_sbi_peer_info_parse(ogs_sbi_peer_info_t *info, const char *value)
{
    char *copy, *saveptr = NULL, *peerinfo;
    bool ok = true;

    ogs_assert(info);
    memset(info, 0, sizeof(*info));
    if (!value)
        return false;

    copy = ogs_strdup(value);
    ogs_assert(copy);
    for (peerinfo = strtok_r(copy, ";", &saveptr); peerinfo; peerinfo = strtok_r(NULL, ";", &saveptr)) {
        char *eq, *name = peerinfo, *token;
        size_t i, len;

        while (*name == ' ' || *name == '\t')
            name++;
        eq = strchr(name, '=');
        if (!eq || eq == name) {
            ok = false;
            break;
        }
        *eq = '\0';
        token = eq + 1;
        while (*token == ' ' || *token == '\t')
            token++;
        len = strlen(token);
        while (len && (token[len - 1] == ' ' || token[len - 1] == '\t'))
            token[--len] = '\0';
        if (!len || len >= OGS_SBI_PEER_INFO_LEN) {
            ok = false;
            break;
        }

        /* a peer type that is not known is ignored */
        for (i = 0; i < OGS_ARRAY_SIZE(peer_info_fields); i++) {
            if (!strcmp(name, peer_info_fields[i].name)) {
                ogs_cpystrn((char *)info + peer_info_fields[i].offset, token, OGS_SBI_PEER_INFO_LEN);
                break;
            }
        }
    }
    ogs_free(copy);

    if (!ok)
        memset(info, 0, sizeof(*info));
    return ok;
}

char *ogs_sbi_peer_info_build(const ogs_sbi_peer_info_t *info)
{
    char *value = NULL, *tmp;
    size_t i;

    ogs_assert(info);
    for (i = 0; i < OGS_ARRAY_SIZE(peer_info_fields); i++) {
        const char *token = (const char *)info + peer_info_fields[i].offset;

        if (!*token)
            continue;
        /* an instance of a service is given with the instance */
        if (!strcmp(peer_info_fields[i].name, "srcservinst") && !info->srcinst[0])
            continue;
        if (!strcmp(peer_info_fields[i].name, "dstservinst") && !info->dstinst[0])
            continue;

        tmp = value ? ogs_msprintf("%s; %s=%s", value, peer_info_fields[i].name, token) :
                ogs_msprintf("%s=%s", peer_info_fields[i].name, token);
        ogs_free(value);
        value = tmp;
    }
    return value;
}

/* The peers of the HTTP message as its header has them: false when it has none or it is not of the form */
static bool peer_info_of(ogs_hash_t *headers, ogs_sbi_peer_info_t *info)
{
    char *value = header_find(headers, OGS_SBI_CUSTOM_NF_PEER_INFO);

    memset(info, 0, sizeof(*info));
    return value && ogs_sbi_peer_info_parse(info, value);
}

static void peer_info_put(ogs_hash_t *headers, const ogs_sbi_peer_info_t *info)
{
    char *value = ogs_sbi_peer_info_build(info);

    if (value) {
        header_replace(headers, OGS_SBI_CUSTOM_NF_PEER_INFO, value);
        ogs_free(value);
    }
}

/* The source of a message is this NF instance, when the NF does not give another */
static void peer_info_default_source(ogs_sbi_peer_info_t *info)
{
    if (!info->srcinst[0] && ogs_sbi_self()->nf_instance && ogs_sbi_self()->nf_instance->id)
        ogs_cpystrn(info->srcinst, ogs_sbi_self()->nf_instance->id, OGS_SBI_PEER_INFO_LEN);
}

/*
 * The destination of the request is the instance that the NF sends it to; the FQDN is given when there is no instance
 * ID. Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.3.2.21.
 */
void ogs_sbi_request_set_peer_destination(
        ogs_sbi_request_t *request, const char *nf_instance_id, const char *fqdn)
{
    ogs_sbi_peer_info_t info;

    ogs_assert(request);

    if (!nf_instance_id && !fqdn)
        return;
    peer_info_of(request->http.headers, &info);
    peer_info_default_source(&info);
    if (info.dstinst[0])
        return;

    if (nf_instance_id) {
        ogs_cpystrn(info.dstinst, nf_instance_id, OGS_SBI_PEER_INFO_LEN);
        /* an instance that is known is given, not its FQDN */
        info.dstfqdn[0] = '\0';
    } else if (!info.dstfqdn[0] && strlen(fqdn) < OGS_SBI_PEER_INFO_LEN) {
        ogs_cpystrn(info.dstfqdn, fqdn, OGS_SBI_PEER_INFO_LEN);
    }
    peer_info_put(request->http.headers, &info);
}

/*
 * The destination of the response is the source of the request, and the FQDN of the request is the source of the
 * response when the request had the destination FQDN. Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.3.2.21.
 */
void ogs_sbi_response_set_peer_info(
        ogs_sbi_response_t *response, ogs_sbi_request_t *request)
{
    ogs_sbi_peer_info_t info, from;

    ogs_assert(response);

    peer_info_of(response->http.headers, &info);
    peer_info_default_source(&info);

    if (request && peer_info_of(request->http.headers, &from)) {
        if (!info.dstinst[0] && from.srcinst[0]) {
            ogs_cpystrn(info.dstinst, from.srcinst, OGS_SBI_PEER_INFO_LEN);
            if (!info.dstservinst[0])
                ogs_cpystrn(info.dstservinst, from.srcservinst, OGS_SBI_PEER_INFO_LEN);
        }
        if (!info.dstscp[0])
            ogs_cpystrn(info.dstscp, from.srcscp, OGS_SBI_PEER_INFO_LEN);
        if (!info.dstsepp[0])
            ogs_cpystrn(info.dstsepp, from.srcsepp, OGS_SBI_PEER_INFO_LEN);
        if (!info.srcfqdn[0])
            ogs_cpystrn(info.srcfqdn, from.dstfqdn, OGS_SBI_PEER_INFO_LEN);
    }
    peer_info_put(response->http.headers, &info);
}

/*
 * The next hop of a request is an SCP or a SEPP: its FQDN is the destination of the request, an SCP is given the
 * access scope of the request, and a SEPP the PLMN that the request comes from.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.3.2.1.
 */
void ogs_sbi_request_set_next_hop(
        ogs_sbi_request_t *request, bool sepp, const char *fqdn)
{
    ogs_sbi_peer_info_t info;

    ogs_assert(request);

    if (fqdn && *fqdn) {
        peer_info_of(request->http.headers, &info);
        peer_info_default_source(&info);
        if (sepp && !info.dstsepp[0] && strlen(fqdn) + 5 < OGS_SBI_PEER_INFO_LEN)
            ogs_snprintf(info.dstsepp, sizeof(info.dstsepp), "SEPP-%s", fqdn);
        else if (!sepp && !info.dstscp[0] && strlen(fqdn) + 4 < OGS_SBI_PEER_INFO_LEN)
            ogs_snprintf(info.dstscp, sizeof(info.dstscp), "SCP-%s", fqdn);
        peer_info_put(request->http.headers, &info);
    }

    if (sepp) {
        if (!header_find(request->http.headers, OGS_SBI_CUSTOM_ORIGINATING_NETWORK_ID) &&
                ogs_local_conf()->num_of_serving_plmn_id) {
            const ogs_plmn_id_t *plmn_id = &ogs_local_conf()->serving_plmn_id[0];
            char network_id[16];

            ogs_snprintf(network_id, sizeof(network_id), "%03d-%0*d",
                    ogs_plmn_id_mcc(plmn_id), ogs_plmn_id_mnc_len(plmn_id), ogs_plmn_id_mnc(plmn_id));
            ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_ORIGINATING_NETWORK_ID, network_id);
        }
    } else {
        if (!header_find(request->http.headers, OGS_SBI_CUSTOM_ACCESS_SCOPE) && request->h.service.name)
            ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_ACCESS_SCOPE, request->h.service.name);
    }
}

ogs_sbi_request_t *ogs_sbi_build_request(ogs_sbi_message_t *message)
{
    int i;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_nf_type_e nf_type = OpenAPI_nf_type_NULL;

    char sender_timestamp[OGS_SBI_RFC7231_DATE_LEN];
    char *max_rsp_time = NULL;

    ogs_assert(message);

    request = ogs_sbi_request_new();
    if (!request) {
        ogs_error("ogs_pool_alloc() failed");
        return NULL;
    }

    if (!message->h.method) {
        ogs_error("No Method");
        ogs_sbi_request_free(request);
        return NULL;
    }
    request->h.method = ogs_strdup(message->h.method);
    if (!request->h.method) {
        ogs_error("ogs_strdup() failed");
        ogs_sbi_request_free(request);
        return NULL;
    }
    if (message->h.uri) {
        request->h.uri = ogs_strdup(message->h.uri);
        if (!request->h.uri) {
            ogs_error("ogs_strdup() failed");
            ogs_sbi_request_free(request);
            return NULL;
        }
    } else {
        if (!message->h.service.name) {
            ogs_error("No Service Name");
            ogs_sbi_request_free(request);
            return NULL;
        }
        request->h.service.name = ogs_strdup(message->h.service.name);
        if (!request->h.service.name) {
            ogs_error("ogs_strdup() failed");
            ogs_sbi_request_free(request);
            return NULL;
        }
        if (!message->h.api.version) {
            ogs_error("No API Version");
            ogs_sbi_request_free(request);
            return NULL;
        }
        request->h.api.version = ogs_strdup(message->h.api.version);
        if (!request->h.api.version) {
            ogs_error("ogs_strdup() failed");
            ogs_sbi_request_free(request);
            return NULL;
        }

        if (!message->h.resource.component[0]) {
            ogs_error("No Resource");
            ogs_sbi_request_free(request);
            return NULL;
        }
        for (i = 0; i < OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT &&
                            message->h.resource.component[i]; i++) {
            request->h.resource.component[i] = ogs_strdup(
                    message->h.resource.component[i]);
            if (!request->h.resource.component[i]) {
                ogs_error("ogs_strdup() failed");
                ogs_sbi_request_free(request);
                return NULL;
            }
        }
    }

    /* Discovery Parameter */
    if (message->param.target_nf_type) {
        char *v = OpenAPI_nf_type_ToString(message->param.target_nf_type);
        if (!v) {
            ogs_error("OpenAPI_nf_type_ToString() failed");
            ogs_sbi_request_free(request);
            return NULL;
        }
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_TARGET_NF_TYPE, v);
    }
    if (message->param.requester_nf_type) {
        char *v = OpenAPI_nf_type_ToString(message->param.requester_nf_type);
        if (!v) {
            ogs_error("OpenAPI_nf_type_ToString() failed");
            ogs_sbi_request_free(request);
            return NULL;
        }
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_REQUESTER_NF_TYPE, v);
    }

    /* Discovery Option Parameter */
    if (message->param.discovery_option) {
        ogs_sbi_discovery_option_t *discovery_option =
                message->param.discovery_option;

        if (discovery_option->target_nf_instance_id) {
            ogs_sbi_header_set(request->http.params,
                    OGS_SBI_PARAM_TARGET_NF_INSTANCE_ID,
                    discovery_option->target_nf_instance_id);
        }
        if (discovery_option->requester_nf_instance_id) {
            ogs_sbi_header_set(request->http.params,
                    OGS_SBI_PARAM_REQUESTER_NF_INSTANCE_ID,
                    discovery_option->requester_nf_instance_id);
        }
        if (discovery_option->guami_presence) {
            char *v = ogs_sbi_discovery_option_build_guami(discovery_option);
            if (v) {
                ogs_sbi_header_set(request->http.params,
                        OGS_SBI_PARAM_GUAMI, v);
                ogs_free(v);
            } else {
                ogs_error("build failed: guami[PLMN_ID:%06x,AMF_ID:%d]",
                            ogs_plmn_id_hexdump(
                                &discovery_option->guami.plmn_id),
                            ogs_amf_id_hexdump(
                                &discovery_option->guami.amf_id));
            }
        }
        if (discovery_option->amf_region_id_presence) {
            char *v = ogs_sbi_discovery_option_build_amf_region_id(discovery_option);

            ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_AMF_REGION_ID, v);
            ogs_free(v);
        }
        if (discovery_option->amf_set_id_presence) {
            char *v = ogs_sbi_discovery_option_build_amf_set_id(discovery_option);

            ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_AMF_SET_ID, v);
            ogs_free(v);
        }
        if (discovery_option->preferred_tai_presence) {
            char *v = ogs_sbi_discovery_option_build_preferred_tai(discovery_option);

            ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_PREFERRED_TAI, v);
            ogs_free(v);
        }
        if (discovery_option->preferred_nf_instances)
            ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_PREFERRED_NF_INSTANCES,
                    discovery_option->preferred_nf_instances);
        if (discovery_option->preferred_locality)
            ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_PREFERRED_LOCALITY, discovery_option->preferred_locality);
        if (discovery_option->num_of_preferred_collocated_nf_types) {
            char *v = ogs_sbi_discovery_option_build_preferred_collocated_nf_types(discovery_option);

            ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_PREFERRED_COLLOCATED_NF_TYPES, v);
            ogs_free(v);
        }
        if (discovery_option->pgw_ind_presence)
            ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_PGW_IND, discovery_option->pgw_ind ? "true" : "false");
        if (discovery_option->preferred_pgw_ind_presence)
            ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_PREFERRED_PGW_IND,
                    discovery_option->preferred_pgw_ind ? "true" : "false");
        if (discovery_option->upf_iwk_eps_ind_presence)
            ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_UPF_IWK_EPS_IND,
                    discovery_option->upf_iwk_eps_ind ? "true" : "false");
        if (discovery_option->num_of_service_names) {

    /*
     * Issues #1730
     * Send NF discovery query with service-names delimited with comma
     *
     * OpenAPI specification for sending NF discovery query with
     * "service-names" parameter is defined as folowing:
     *   name: service-names
     *   ...
     *   style: form
     *   explode: false
     *
     * According to OpenAPI specification, this means array items
     * should be delimited with a comma character (example: /users?id=3,4,5).
     *
     * See also https://swagger.io/docs/specification/serialization/
     */

            /* send array items separated by a comma */
            char *v = ogs_sbi_discovery_option_build_service_names(
                        discovery_option);
            if (v) {
                ogs_sbi_header_set(request->http.params,
                        OGS_SBI_PARAM_SERVICE_NAMES, v);
                ogs_free(v);
            } else {
                ogs_warn("build failed: service-names[%d:%s]",
                            discovery_option->num_of_service_names,
                            OpenAPI_service_name_ToString(
                                discovery_option->service_names[0]));
            }
        }
        if (discovery_option->num_of_snssais) {
            char *v = ogs_sbi_discovery_option_build_snssais(discovery_option);
            if (v) {
            /*
             * In http.params, the CURL library automatically encodes the URL.
             * http.headers implements open5gs to directly encode URLs.
             *
             * Since it is http.params, the result is sent as is.
             */
                ogs_sbi_header_set(request->http.params,
                        OGS_SBI_PARAM_SNSSAIS, v);
                ogs_free(v);
            } else {
                ogs_error("build failed: snssais(%d)[SST:%d SD:0x%x]",
                            discovery_option->num_of_snssais,
                            discovery_option->snssais[0].sst,
                            discovery_option->snssais[0].sd.v);
            }
        }
        if (discovery_option->dnn) {
            ogs_sbi_header_set(request->http.params,
                    OGS_SBI_PARAM_DNN, discovery_option->dnn);
        }
        if (discovery_option->required_pfcp_features) {
            ogs_sbi_header_set(request->http.params,
                    OGS_SBI_PARAM_REQUIRED_PFCP_FEATURES,
                    discovery_option->required_pfcp_features);
        }
        if (discovery_option->mbsmf_serving_area) {
            ogs_sbi_header_set(request->http.params,
                    OGS_SBI_PARAM_MBSMF_SERVING_AREA,
                    discovery_option->mbsmf_serving_area);
        }
        if (discovery_option->mbs_session_id_list) {
            ogs_sbi_header_set(request->http.params,
                    OGS_SBI_PARAM_MBS_SESSION_ID_LIST,
                    discovery_option->mbs_session_id_list);
        }
        if (discovery_option->has_area_session_id) {
            char *v = ogs_msprintf("%u",
                    (unsigned int)discovery_option->area_session_id);

            ogs_assert(v);
            ogs_sbi_header_set(request->http.params,
                    OGS_SBI_PARAM_AREA_SESSION_ID, v);
            ogs_free(v);
        }
        if (discovery_option->tai_presence) {
            char *v = ogs_sbi_discovery_option_build_tai(discovery_option);
            if (v) {
                ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_TAI, v);
                ogs_free(v);
            } else {
                ogs_error("build failed: tai[PLMN_ID:%06x,TAC:%d]",
                            ogs_plmn_id_hexdump(
                                &discovery_option->tai.plmn_id),
                            discovery_option->tai.tac.v);
            }
        }

        if (discovery_option->num_of_tai_list) {
            char *v = ogs_sbi_discovery_option_build_tai_list(discovery_option);
            if (v) {
                ogs_sbi_header_set(request->http.params,
                        OGS_SBI_PARAM_TAI_LIST, v);
                ogs_free(v);
            } else {
                ogs_error("build failed: tai-list[%d]",
                        discovery_option->num_of_tai_list);
            }
        }
        if (discovery_option->supported_features) {
            char *v = ogs_uint64_to_string(discovery_option->supported_features);
            if (v) {
                ogs_sbi_header_set(request->http.params,
                        OGS_SBI_PARAM_SUPPORTED_FEATURES, v);
                ogs_free(v);
            } else {
                ogs_error("ogs_uint64_to_string[0x%llx] failed",
                        (long long)discovery_option->supported_features);
            }
        }

        if (discovery_option->num_of_target_plmn_list) {
            char *v = ogs_sbi_discovery_option_build_plmn_list(
                    discovery_option->target_plmn_list,
                    discovery_option->num_of_target_plmn_list);
            if (v) {
                ogs_sbi_header_set(request->http.params,
                        OGS_SBI_PARAM_TARGET_PLMN_LIST, v);
                ogs_free(v);
            } else {
                ogs_warn("invalid target-plmn-list failed[%d:%06x]",
                            discovery_option->num_of_target_plmn_list,
                            ogs_plmn_id_hexdump(
                                &discovery_option->target_plmn_list[0]));
            }
        }
        if (discovery_option->num_of_requester_plmn_list) {
            char *v = ogs_sbi_discovery_option_build_plmn_list(
                    discovery_option->requester_plmn_list,
                    discovery_option->num_of_requester_plmn_list);
            if (v) {
                ogs_sbi_header_set(request->http.params,
                        OGS_SBI_PARAM_REQUESTER_PLMN_LIST, v);
                ogs_free(v);
            } else {
                ogs_warn("invalid target-plmn-list failed[%d:%06x]",
                            discovery_option->num_of_requester_plmn_list,
                            ogs_plmn_id_hexdump(
                                &discovery_option->requester_plmn_list[0]));
            }
        }
        if (discovery_option->requester_nf_instance_fqdn)
            ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_REQUESTER_NF_INSTANCE_FQDN,
                    discovery_option->requester_nf_instance_fqdn);
        if (discovery_option->nef_id)
            ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_NEF_ID,
                    discovery_option->nef_id);
        if (discovery_option->num_of_requester_snssais) {
            char *v = ogs_sbi_discovery_option_build_snssai_array_ext(
                    discovery_option->requester_snssais, discovery_option->requester_snssais_ext,
                    discovery_option->num_of_requester_snssais);

            ogs_expect(v);
            if (v) {
                ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_REQUESTER_SNSSAIS, v);
                ogs_free(v);
            }
        }
        if (discovery_option->num_of_additional_snssais) {
            char *v = ogs_sbi_discovery_option_build_snssai_array_ext(
                    discovery_option->additional_snssais, discovery_option->additional_snssais_ext,
                    discovery_option->num_of_additional_snssais);

            ogs_expect(v);
            if (v) {
                ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_ADDITIONAL_SNSSAIS, v);
                ogs_free(v);
            }
        }
        if (discovery_option->num_of_plmn_specific_snssai_list) {
            char *v = ogs_sbi_discovery_option_build_plmn_snssai_list(
                    discovery_option->plmn_specific_snssai_list, discovery_option->num_of_plmn_specific_snssai_list);

            ogs_expect(v);
            if (v) {
                ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_PLMN_SPECIFIC_SNSSAI_LIST, v);
                ogs_free(v);
            }
        }
        if (discovery_option->num_of_requester_plmn_specific_snssai_list) {
            char *v = ogs_sbi_discovery_option_build_plmn_snssai_list(
                    discovery_option->requester_plmn_specific_snssai_list,
                    discovery_option->num_of_requester_plmn_specific_snssai_list);

            ogs_expect(v);
            if (v) {
                ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_REQUESTER_PLMN_SPECIFIC_SNSSAI_LIST, v);
                ogs_free(v);
            }
        }
        if (discovery_option->hnrf_uri) {
            ogs_sbi_header_set(request->http.params,
                    OGS_SBI_PARAM_HNRF_URI, discovery_option->hnrf_uri);
        }
        if (discovery_option->requester_features) {
            char *v = ogs_uint64_to_string(
                    discovery_option->requester_features);
            if (!v) {
                ogs_error("ogs_uint64_to_string[0x%llx] failed",
                        (long long)discovery_option->requester_features);
                ogs_sbi_request_free(request);
                return false;
            }

            ogs_sbi_header_set(request->http.params,
                    OGS_SBI_PARAM_REQUESTER_FEATURES, v);
            ogs_free(v);
        }
    }

    /* URL Query Paramemter */
    if (message->param.nf_id) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_NF_ID, message->param.nf_id);
    }
    if (message->param.nf_type) {
        char *v = OpenAPI_nf_type_ToString(message->param.nf_type);
        if (!v) {
            ogs_error("OpenAPI_nf_type_ToString() failed");
            ogs_sbi_request_free(request);
            return NULL;
        }
        ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_NF_TYPE, v);
    }
    if (message->param.limit) {
        char *v = ogs_msprintf("%d", message->param.limit);
        if (!v) {
            ogs_error("OpenAPI_nf_type_ToString() failed");
            ogs_sbi_request_free(request);
            return NULL;
        }
        ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_LIMIT, v);
        ogs_free(v);
    }
    if (message->param.dnn) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_DNN, message->param.dnn);
    }
    if (message->param.plmn_id_presence) {
        OpenAPI_plmn_id_t plmn_id;

        plmn_id.mnc = ogs_plmn_id_mnc_string(&message->param.plmn_id);
        plmn_id.mcc = ogs_plmn_id_mcc_string(&message->param.plmn_id);

        if (plmn_id.mnc && plmn_id.mcc) {
            char *v = NULL;
            cJSON *item = NULL;

            item = OpenAPI_plmn_id_convertToJSON(&plmn_id);
            if (!item) {
                ogs_error("OpenAPI_plmn_id_convertToJSON() failed");
                ogs_sbi_request_free(request);
                return NULL;
            }
            if (plmn_id.mnc) ogs_free(plmn_id.mnc);
            if (plmn_id.mcc) ogs_free(plmn_id.mcc);

            v = cJSON_PrintUnformatted(item);
            if (!v) {
                ogs_error("cJSON_PrintUnformatted() failed");
                ogs_sbi_request_free(request);
                return NULL;
            }
            cJSON_Delete(item);

            ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_PLMN_ID, v);
            ogs_free(v);
        }
    }
    if (message->param.single_nssai_presence) {
        char *v = ogs_sbi_s_nssai_to_json(&message->param.s_nssai);
        if (!v) {
            ogs_error("ogs_sbi_s_nssai_to_json() failed");
            ogs_sbi_request_free(request);
            return NULL;
        }
        ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_SINGLE_NSSAI, v);
        ogs_free(v);
    }
    if (message->param.snssai_presence) {
        char *v = ogs_sbi_s_nssai_to_json(&message->param.s_nssai);
        if (!v) {
            ogs_error("ogs_sbi_s_nssai_to_json() failed");
            ogs_sbi_request_free(request);
            return NULL;
        }
        ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_SNSSAI, v);
        ogs_free(v);
    }
    if (message->param.slice_info_for_pdu_session_presence) {
        OpenAPI_slice_info_for_pdu_session_t SliceInfoForPDUSession;
        OpenAPI_snssai_t sNssai, homeSnssai;

        char *v = NULL;
        cJSON *item = NULL;

        if (!message->param.snssai_presence) {
            ogs_error("No S-NSSAI");
            ogs_sbi_request_free(request);
            return NULL;
        }
        if (!message->param.roaming_indication) {
            ogs_error("No Roaming Indication");
            ogs_sbi_request_free(request);
            return NULL;
        }

        memset(&sNssai, 0, sizeof(sNssai));
        sNssai.sst = message->param.s_nssai.sst;
        sNssai.sd = ogs_s_nssai_sd_to_string(message->param.s_nssai.sd);

        memset(&homeSnssai, 0, sizeof(homeSnssai));
        if (message->param.home_snssai_presence) {
            homeSnssai.sst = message->param.home_snssai.sst;
            homeSnssai.sd = ogs_s_nssai_sd_to_string(
                    message->param.home_snssai.sd);
        }

        memset(&SliceInfoForPDUSession, 0, sizeof(SliceInfoForPDUSession));

        SliceInfoForPDUSession.s_nssai = &sNssai;
        SliceInfoForPDUSession.roaming_indication =
            message->param.roaming_indication;
        if (homeSnssai.sst)
            SliceInfoForPDUSession.home_snssai = &homeSnssai;

        item = OpenAPI_slice_info_for_pdu_session_convertToJSON(
                &SliceInfoForPDUSession);
        if (!item) {
            ogs_error("OpenAPI_slice_info_for_pdu_session_convertToJSON() "
                    "failed");

            if (sNssai.sd)
                ogs_free(sNssai.sd);
            if (homeSnssai.sd)
                ogs_free(homeSnssai.sd);
            ogs_sbi_request_free(request);

            return NULL;
        }

        v = cJSON_PrintUnformatted(item);
        if (!v) {
            ogs_error("cJSON_PrintUnformatted() failed");
            ogs_sbi_request_free(request);

            if (sNssai.sd)
                ogs_free(sNssai.sd);
            if (homeSnssai.sd)
                ogs_free(homeSnssai.sd);

            return NULL;
        }
        cJSON_Delete(item);

        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_SLICE_INFO_REQUEST_FOR_PDU_SESSION, v);
        ogs_free(v);

        if (sNssai.sd)
            ogs_free(sNssai.sd);
        if (homeSnssai.sd)
            ogs_free(homeSnssai.sd);
    }
    if (message->param.slice_info_for_registration) {
        char *v = NULL;
        cJSON *item = NULL;

        item = OpenAPI_slice_info_for_registration_convertToJSON(
                message->param.slice_info_for_registration);
        if (!item) {
            ogs_error("OpenAPI_slice_info_for_registration_convertToJSON() "
                    "failed");
            ogs_sbi_request_free(request);
            return NULL;
        }

        v = cJSON_PrintUnformatted(item);
        cJSON_Delete(item);
        if (!v) {
            ogs_error("cJSON_PrintUnformatted() failed");
            ogs_sbi_request_free(request);
            return NULL;
        }

        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_SLICE_INFO_REQUEST_FOR_REGISTRATION, v);
        ogs_free(v);
    }
    if (message->param.num_of_fields) {
        char *fields;

        fields = ogs_strdup(message->param.fields[0]);
        if (!fields) {
            ogs_error("ogs_strdup() failed");
            return NULL;
        }

        for (i = 1; i < message->param.num_of_fields; i++)
            fields = ogs_mstrcatf(
                    fields, ",%s", message->param.fields[i]);

        if (fields) {
            ogs_sbi_header_set(request->http.params,
                    OGS_SBI_PARAM_FIELDS, fields);
            ogs_free(fields);
        }
    }
    if (message->param.num_of_dataset_names) {
        char *dataset_names;

        dataset_names = ogs_strdup(message->param.dataset_names[0]);
        if (!dataset_names) {
            ogs_error("ogs_strdup() failed");
            return NULL;
        }

        for (i = 1; i < message->param.num_of_dataset_names; i++)
            dataset_names = ogs_mstrcatf(
                    dataset_names, ",%s", message->param.dataset_names[i]);

        if (dataset_names) {
            ogs_sbi_header_set(request->http.params,
                    OGS_SBI_PARAM_DATASET_NAMES, dataset_names);
            ogs_free(dataset_names);
        }
    }
    if (message->param.ipv4addr) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_IPV4ADDR, message->param.ipv4addr);
    }
    if (message->param.ipv6prefix) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_IPV6PREFIX, message->param.ipv6prefix);
    }
    if (message->param.ip_domain) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_IP_DOMAIN, message->param.ip_domain);
    }
    if (message->param.mac_addr48) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_MAC_ADDR48, message->param.mac_addr48);
    }
    if (message->param.supp_feat) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_SUPP_FEAT, message->param.supp_feat);
    }
    if (message->param.mbs_session_id) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_MBS_SESSION_ID, message->param.mbs_session_id);
    }
    if (message->param.config_ids) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_CONFIG_IDS, message->param.config_ids);
    }
    if (message->param.dnns) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_DNNS, message->param.dnns);
    }
    if (message->param.snssais) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_SNSSAIS, message->param.snssais);
    }
    if (message->param.supis) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_SUPIS, message->param.supis);
    }
    if (message->param.inter_group_ids) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_INTER_GROUP_IDS, message->param.inter_group_ids);
    }
    if (message->param.data_filter) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_DATA_FILTER, message->param.data_filter);
    }
    if (message->param.af_id) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_AF_ID, message->param.af_id);
    }
    if (message->param.ext_group_id) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_EXT_GROUP_ID, message->param.ext_group_id);
    }
    if (message->param.int_group_id) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_INT_GROUP_ID, message->param.int_group_id);
    }
    if (message->param.ue_id_ind) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_UE_ID_IND, message->param.ue_id_ind);
    }
    if (message->param.requested_gpsi_type) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_REQUESTED_GPSI_TYPE,
                message->param.requested_gpsi_type);
    }
    if (message->param.bsf_supi) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_BSF_SUPI, message->param.bsf_supi);
    }
    if (message->param.bsf_gpsi) {
        ogs_sbi_header_set(request->http.params,
                OGS_SBI_PARAM_BSF_GPSI, message->param.bsf_gpsi);
    }

    if (message->param.home_plmn_id_presence) {
        OpenAPI_plmn_id_t home_plmn_id;

        home_plmn_id.mnc = ogs_plmn_id_mnc_string(&message->param.home_plmn_id);
        home_plmn_id.mcc = ogs_plmn_id_mcc_string(&message->param.home_plmn_id);

        if (home_plmn_id.mnc && home_plmn_id.mcc) {
            char *v = NULL;
            cJSON *item = NULL;

            item = OpenAPI_plmn_id_convertToJSON(&home_plmn_id);
            if (!item) {
                ogs_error("OpenAPI_plmn_id_convertToJSON() failed");
                ogs_sbi_request_free(request);
                return NULL;
            }
            if (home_plmn_id.mnc) ogs_free(home_plmn_id.mnc);
            if (home_plmn_id.mcc) ogs_free(home_plmn_id.mcc);

            v = cJSON_PrintUnformatted(item);
            if (!v) {
                ogs_error("cJSON_PrintUnformatted() failed");
                ogs_sbi_request_free(request);
                return NULL;
            }
            cJSON_Delete(item);

            ogs_sbi_header_set(
                    request->http.params, OGS_SBI_PARAM_HOME_PLMN_ID, v);
            ogs_free(v);
        }
    }

    if (message->param.tai_presence) {
        OpenAPI_tai_t tai;

        memset(&tai, 0, sizeof(tai));
        tai.plmn_id = ogs_sbi_build_plmn_id(&message->param.tai.plmn_id);
        tai.tac = ogs_uint24_to_0string(message->param.tai.tac);

        if (tai.plmn_id && tai.tac) {
            char *v = NULL;
            cJSON *item = NULL;

            item = OpenAPI_tai_convertToJSON(&tai);
            if (!item) {
                ogs_error("OpenAPI_tai_convertToJSON() failed");
                ogs_sbi_request_free(request);
                return NULL;
            }
            if (tai.plmn_id) ogs_sbi_free_plmn_id(tai.plmn_id);
            if (tai.tac) ogs_free(tai.tac);

            v = cJSON_PrintUnformatted(item);
            if (!v) {
                ogs_error("cJSON_PrintUnformatted() failed");
                ogs_sbi_request_free(request);
                return NULL;
            }
            cJSON_Delete(item);

            ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_TAI, v);
            ogs_free(v);
        }
    }

    if (message->param.tmgi_list) {
        cJSON *tmgi_list = cJSON_CreateArray();
        OpenAPI_lnode_t *node;

        OpenAPI_list_for_each(message->param.tmgi_list, node) {
            OpenAPI_tmgi_t *tmgi = (OpenAPI_tmgi_t*)node->data;
            if (tmgi) cJSON_AddItemToArray(tmgi_list, OpenAPI_tmgi_convertToJSON(tmgi));
        }

        if (cJSON_GetArraySize(tmgi_list) > 0) {
            char *v = cJSON_PrintUnformatted(tmgi_list);
            ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_TMGI_LIST, v);
            ogs_free(v);
        }

        cJSON_Delete(tmgi_list);
    }

    if (build_content(&request->http, message) == false) {
        ogs_error("build_content() failed");
        ogs_sbi_request_free(request);
        return NULL;
    }

    if (message->http.accept) {
        ogs_sbi_header_set(request->http.headers, OGS_SBI_ACCEPT,
                message->http.accept);
    } else {
        SWITCH(message->h.method)
        CASE(OGS_SBI_HTTP_METHOD_DELETE)
            ogs_sbi_header_set(request->http.headers, OGS_SBI_ACCEPT,
                OGS_SBI_CONTENT_PROBLEM_TYPE);
            break;
        DEFAULT
            ogs_sbi_header_set(request->http.headers, OGS_SBI_ACCEPT,
                OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);
            break;
        END
    }

    nf_type = NF_INSTANCE_TYPE(ogs_sbi_self()->nf_instance);
    if (nf_type) {
        char *user_agent = OpenAPI_nf_type_ToString(nf_type);
        if (user_agent)
            ogs_sbi_header_set(request->http.headers,
                    OGS_SBI_USER_AGENT, user_agent);
    }

    ogs_assert(OGS_OK ==
            ogs_sbi_rfc7231_string(sender_timestamp, ogs_time_now()));
    ogs_sbi_header_set(request->http.headers,
            OGS_SBI_OPTIONAL_CUSTOM_SENDER_TIMESTAMP, sender_timestamp);

    ogs_assert(ogs_time_to_msec(ogs_local_conf()->time.message.duration));
    max_rsp_time = ogs_msprintf("%d",
            (int)ogs_time_to_msec(ogs_local_conf()->time.message.duration));
    ogs_sbi_header_set(request->http.headers,
            OGS_SBI_OPTIONAL_CUSTOM_MAX_RSP_TIME, max_rsp_time);
    ogs_free(max_rsp_time);

    if (message->http.content_encoding)
        ogs_sbi_header_set(request->http.headers,
                OGS_SBI_ACCEPT_ENCODING, message->http.content_encoding);

    build_custom_headers(request->http.headers, message, CUSTOM_REQUEST);

    /* the request gives its source: this NF instance */
    {
        ogs_sbi_peer_info_t peer_info = message->http.custom.peer_info;

        peer_info_default_source(&peer_info);
        peer_info_put(request->http.headers, &peer_info);
    }

    return request;
}

ogs_sbi_response_t *ogs_sbi_build_response(
        ogs_sbi_message_t *message, int status)
{
    ogs_sbi_response_t *response = NULL;

    ogs_assert(message);

    response = ogs_sbi_response_new();
    if (!response) {
        ogs_error("ogs_pool_alloc() failed");
        return NULL;
    }

    response->status = status;

    if (response->status != OGS_SBI_HTTP_STATUS_NO_CONTENT) {
        if (build_content(&response->http, message) == false) {
            ogs_error("build_content() failed");
            ogs_sbi_response_free(response);
            return NULL;
        }
    }

    if (message->http.location) {
        ogs_sbi_header_set(response->http.headers, "Location",
                message->http.location);
    }
    if (message->http.cache_control)
        ogs_sbi_header_set(response->http.headers, "Cache-Control",
                message->http.cache_control);
    if (message->http.etag)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_ETAG,
                message->http.etag);
    build_custom_headers(response->http.headers, message, CUSTOM_RESPONSE);

    /* the response gives its source: this NF instance (the destination is that of the request, when it is sent) */
    {
        ogs_sbi_peer_info_t peer_info = message->http.custom.peer_info;

        peer_info_default_source(&peer_info);
        peer_info_put(response->http.headers, &peer_info);
    }

    return response;
}

int ogs_sbi_parse_request(
        ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    int rv;
    ogs_hash_index_t *hi;
    ogs_sbi_discovery_option_t *discovery_option = NULL;
    bool discovery_option_presence = false;

    ogs_assert(request);
    ogs_assert(message);

    rv = ogs_sbi_parse_header(message, &request->h);
    if (rv != OGS_OK) {
        ogs_error("ogs_sbi_parse_header() failed");
        return OGS_ERROR;
    }

    discovery_option_presence = false;
    discovery_option = ogs_sbi_discovery_option_new();
    ogs_assert(discovery_option);

    for (hi = ogs_hash_first(request->http.params);
            hi; hi = ogs_hash_next(hi)) {
        /* Discovery Parameter */
        if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_TARGET_NF_TYPE)) {
            message->param.target_nf_type =
                OpenAPI_nf_type_FromString(ogs_hash_this_val(hi));
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_REQUESTER_NF_TYPE)) {
            message->param.requester_nf_type =
                OpenAPI_nf_type_FromString(ogs_hash_this_val(hi));

        /* Discovery Option Parameter */
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_TARGET_NF_INSTANCE_ID)) {
            char *v = ogs_hash_this_val(hi);

            if (v) {
                ogs_sbi_discovery_option_set_target_nf_instance_id(
                        discovery_option, v);
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_REQUESTER_NF_INSTANCE_ID)) {
            char *v = ogs_hash_this_val(hi);

            if (v) {
                ogs_sbi_discovery_option_set_requester_nf_instance_id(
                        discovery_option, v);
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_SERVICE_NAMES)) {
    /*
     * Issues #1730
     * Send NF discovery query with service-names delimited with comma
     *
     * OpenAPI specification for sending NF discovery query with
     * "service-names" parameter is defined as folowing:
     *   name: service-names
     *   ...
     *   style: form
     *   explode: false
     *
     * According to OpenAPI specification, this means array items
     * should be delimited with a comma character (example: /users?id=3,4,5).
     *
     * See also https://swagger.io/docs/specification/serialization/
     */
            char *v = ogs_hash_this_val(hi);
            if (v) {
                if (ogs_sbi_discovery_option_parse_service_names(
                            discovery_option, v) != OGS_OK) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_SNSSAIS)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                if (ogs_sbi_discovery_option_parse_snssais(
                            discovery_option, v) != OGS_OK) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_GUAMI)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                if (ogs_sbi_discovery_option_parse_guami(
                            discovery_option, v) != OGS_OK) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_PREFERRED_TAI)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                if (ogs_sbi_discovery_option_parse_preferred_tai(discovery_option, v) != OGS_OK) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_REQUIRED_PFCP_FEATURES)) {
            char *v = ogs_hash_this_val(hi);
            if (v && !discovery_option->required_pfcp_features) {
                ogs_sbi_discovery_option_set_required_pfcp_features(
                        discovery_option, v);
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_MBSMF_SERVING_AREA)) {
            char *v = ogs_hash_this_val(hi);
            if (v && !discovery_option->mbsmf_serving_area) {
                ogs_sbi_discovery_option_set_mbsmf_serving_area(
                        discovery_option, v);
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_MBS_SESSION_ID_LIST)) {
            char *v = ogs_hash_this_val(hi);
            if (v && !discovery_option->mbs_session_id_list &&
                    ogs_sbi_discovery_option_set_mbs_session_id_list(
                        discovery_option, v))
                discovery_option_presence = true;
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_AREA_SESSION_ID)) {
            char *v = ogs_hash_this_val(hi);

            if (v && v[0] != '\0' &&
                    ogs_sbi_discovery_option_parse_area_session_id(
                        discovery_option, v) == OGS_OK)
                discovery_option_presence = true;
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_PREFERRED_NF_INSTANCES)) {
            char *v = ogs_hash_this_val(hi);
            if (v && *v && !discovery_option->preferred_nf_instances) {
                ogs_sbi_discovery_option_set_preferred_nf_instances(discovery_option, v);
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_PREFERRED_LOCALITY)) {
            char *v = ogs_hash_this_val(hi);
            if (v && !discovery_option->preferred_locality) {
                ogs_sbi_discovery_option_set_preferred_locality(discovery_option, v);
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_PREFERRED_COLLOCATED_NF_TYPES)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                if (ogs_sbi_discovery_option_parse_preferred_collocated_nf_types(discovery_option, v) != OGS_OK) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_PGW_IND) ||
                   !strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_PREFERRED_PGW_IND)) {
            char *v = ogs_hash_this_val(hi);
            bool value = false;

            if (v) {
                if (ogs_sbi_discovery_option_parse_boolean(v, &value) != OGS_OK) {
                    ogs_error("Invalid %s [%s]", (char *)ogs_hash_this_key(hi), v);
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_PGW_IND))
                    ogs_sbi_discovery_option_set_pgw_ind(discovery_option, value);
                else
                    ogs_sbi_discovery_option_set_preferred_pgw_ind(discovery_option, value);
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_UPF_IWK_EPS_IND)) {
            char *v = ogs_hash_this_val(hi);
            bool value = false;

            if (v) {
                if (ogs_sbi_discovery_option_parse_boolean(v, &value) != OGS_OK) {
                    ogs_error("Invalid %s [%s]", (char *)ogs_hash_this_key(hi), v);
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                ogs_sbi_discovery_option_set_upf_iwk_eps_ind(discovery_option, value);
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_AMF_REGION_ID)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                if (ogs_sbi_discovery_option_parse_amf_region_id(discovery_option, v) != OGS_OK) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_AMF_SET_ID)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                if (ogs_sbi_discovery_option_parse_amf_set_id(discovery_option, v) != OGS_OK) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_DNN)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                ogs_sbi_discovery_option_set_dnn(discovery_option, v);
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_REQUIRED_PFCP_FEATURES)) {
            char *v = ogs_hash_this_val(hi);
            if (v && !discovery_option->required_pfcp_features) {
                ogs_sbi_discovery_option_set_required_pfcp_features(
                        discovery_option, v);
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_MBSMF_SERVING_AREA)) {
            char *v = ogs_hash_this_val(hi);
            if (v && !discovery_option->mbsmf_serving_area) {
                ogs_sbi_discovery_option_set_mbsmf_serving_area(
                        discovery_option, v);
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_MBS_SESSION_ID_LIST)) {
            char *v = ogs_hash_this_val(hi);
            if (v && !discovery_option->mbs_session_id_list &&
                    ogs_sbi_discovery_option_set_mbs_session_id_list(
                        discovery_option, v))
                discovery_option_presence = true;
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_AREA_SESSION_ID)) {
            char *v = ogs_hash_this_val(hi);

            if (v && v[0] != '\0' &&
                    ogs_sbi_discovery_option_parse_area_session_id(
                        discovery_option, v) == OGS_OK)
                discovery_option_presence = true;
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_TAI)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                if (ogs_sbi_discovery_option_parse_tai(
                            discovery_option, v) != OGS_OK) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_TAI_LIST)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                if (ogs_sbi_discovery_option_parse_tai_list(
                            discovery_option, v) != OGS_OK) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_SUPPORTED_FEATURES) &&
                message->h.service.name &&
                !strcmp(message->h.service.name, OpenAPI_service_name_ToString(
                        OpenAPI_service_name_nnrf_disc))) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                if (ogs_sbi_discovery_option_parse_supported_features(
                            discovery_option, v) != OGS_OK) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_TARGET_PLMN_LIST)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                int n = ogs_sbi_discovery_option_parse_plmn_list(
                        discovery_option->target_plmn_list, v);
                if (n < 0) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option->num_of_target_plmn_list = n;
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_REQUESTER_PLMN_LIST)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                int n = ogs_sbi_discovery_option_parse_plmn_list(
                        discovery_option->requester_plmn_list, v);
                if (n < 0) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option->num_of_requester_plmn_list = n;
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_HNRF_URI)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                ogs_sbi_discovery_option_set_hnrf_uri(discovery_option, v);
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_NEF_ID)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                ogs_sbi_discovery_option_set_nef_id(discovery_option, v);
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_REQUESTER_NF_INSTANCE_FQDN)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                if (discovery_option->requester_nf_instance_fqdn)
                    ogs_free(discovery_option->requester_nf_instance_fqdn);
                discovery_option->requester_nf_instance_fqdn = ogs_strdup(v);
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_REQUESTER_SNSSAIS)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                int n = ogs_sbi_discovery_option_parse_snssai_array_ext(
                        discovery_option->requester_snssais, discovery_option->requester_snssais_ext, OGS_MAX_NUM_OF_SLICE, v);
                if (n < 0) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option->num_of_requester_snssais = n;
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_ADDITIONAL_SNSSAIS)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                int n = ogs_sbi_discovery_option_parse_snssai_array_ext(
                        discovery_option->additional_snssais, discovery_option->additional_snssais_ext, OGS_MAX_NUM_OF_SLICE, v);
                if (n < 0) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option->num_of_additional_snssais = n;
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_PLMN_SPECIFIC_SNSSAI_LIST)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                int n = ogs_sbi_discovery_option_parse_plmn_snssai_list(
                        discovery_option->plmn_specific_snssai_list, OGS_MAX_NUM_OF_PLMN, v);
                if (n < 0) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option->num_of_plmn_specific_snssai_list = n;
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_REQUESTER_PLMN_SPECIFIC_SNSSAI_LIST)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                int n = ogs_sbi_discovery_option_parse_plmn_snssai_list(
                        discovery_option->requester_plmn_specific_snssai_list, OGS_MAX_NUM_OF_PLMN, v);
                if (n < 0) {
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option->num_of_requester_plmn_specific_snssai_list = n;
                discovery_option_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_REQUESTER_FEATURES)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                discovery_option->requester_features =
                    ogs_uint64_from_string_hexadecimal(v);
                if (ogs_errno == EINVAL || ogs_errno == ERANGE) {
                    ogs_error("ogs_uint64_from_string_hexadecimal() failed");
                    ogs_sbi_discovery_option_free(discovery_option);
                    return OGS_ERROR;
                }
                discovery_option_presence = true;
            }
        }

        /* URL Query Parameter */
        if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_NF_ID)) {
            message->param.nf_id = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_NF_TYPE)) {
            message->param.nf_type =
                OpenAPI_nf_type_FromString(ogs_hash_this_val(hi));
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_LIMIT)) {
            message->param.limit = atoi(ogs_hash_this_val(hi));
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_DNN)) {
            message->param.dnn = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_PLMN_ID)) {
            char *v = NULL;
            cJSON *item = NULL;
            OpenAPI_plmn_id_t *plmn_id = NULL;

            v = ogs_hash_this_val(hi);
            if (v) {
                item = cJSON_Parse(v);
                if (item) {
                    plmn_id = OpenAPI_plmn_id_parseFromJSON(item);
                    if (plmn_id && plmn_id->mnc && plmn_id->mcc) {
                        ogs_plmn_id_build(&message->param.plmn_id,
                            atoi(plmn_id->mcc),
                            atoi(plmn_id->mnc), strlen(plmn_id->mnc));
                        message->param.plmn_id_presence = true;
                        OpenAPI_plmn_id_free(plmn_id);
                    }
                    cJSON_Delete(item);
                }
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_SINGLE_NSSAI)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                bool rc = ogs_sbi_s_nssai_from_json(&message->param.s_nssai, v);
                if (rc == true)
                    message->param.single_nssai_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_SNSSAI)) {
            char *v = ogs_hash_this_val(hi);
            if (v) {
                bool rc = ogs_sbi_s_nssai_from_json(&message->param.s_nssai, v);
                if (rc == true)
                    message->param.snssai_presence = true;
            }
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_SLICE_INFO_REQUEST_FOR_PDU_SESSION)) {
            char *v = NULL;
            cJSON *item = NULL;
            OpenAPI_slice_info_for_pdu_session_t *SliceInfoForPduSession = NULL;

            v = ogs_hash_this_val(hi);
            if (v) {
                item = cJSON_Parse(v);
                if (item) {
                    SliceInfoForPduSession =
                        OpenAPI_slice_info_for_pdu_session_parseFromJSON(item);
                    if (SliceInfoForPduSession) {
                        OpenAPI_snssai_t *s_nssai = NULL, *home_snssai = NULL;

                        s_nssai = SliceInfoForPduSession->s_nssai;
                        if (s_nssai) {
                            message->param.s_nssai.sst = s_nssai->sst;
                            message->param.s_nssai.sd =
                                ogs_s_nssai_sd_from_string(s_nssai->sd);
                            message->param.snssai_presence = true;
                        }

                        message->param.roaming_indication =
                            SliceInfoForPduSession->roaming_indication;

                        home_snssai = SliceInfoForPduSession->home_snssai;
                        if (home_snssai) {
                            message->param.home_snssai.sst = home_snssai->sst;
                            message->param.home_snssai.sd =
                                ogs_s_nssai_sd_from_string(home_snssai->sd);
                            message->param.home_snssai_presence = true;
                        }

                        message->param.
                            slice_info_for_pdu_session_presence = true;

                        OpenAPI_slice_info_for_pdu_session_free(
                                SliceInfoForPduSession);

                    }
                    cJSON_Delete(item);
                }
            }
        } else if (!strcmp(ogs_hash_this_key(hi),
                    OGS_SBI_PARAM_SLICE_INFO_REQUEST_FOR_REGISTRATION)) {
            char *v = ogs_hash_this_val(hi);

            if (v) {
                cJSON *item = cJSON_Parse(v);

                if (item) {
                    if (message->param.slice_info_for_registration)
                        OpenAPI_slice_info_for_registration_free(
                                message->param.slice_info_for_registration);
                    message->param.slice_info_for_registration =
                        OpenAPI_slice_info_for_registration_parseFromJSON(item);
                    cJSON_Delete(item);
                }
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_FIELDS)) {
            char *_v = ogs_hash_this_val(hi), *v = NULL;
            char *token = NULL;
            char *saveptr = NULL;

            v = ogs_strdup(_v);
            ogs_assert(v);

            token = ogs_strtok_r(v, ",", &saveptr);
            while (token != NULL) {
                if (message->param.num_of_fields < OGS_SBI_MAX_NUM_OF_FIELDS) {
                        message->param.fields
                        [message->param.num_of_fields] = ogs_strdup(token);
                    ogs_assert(message->param.fields
                        [message->param.num_of_fields]);
                    message->param.num_of_fields++;
                    token = ogs_strtok_r(NULL, ",", &saveptr);
                } else {
                    ogs_error("Fields in query exceed MAX_NUM_OF_FIELDS");
                    break;
                }
            }

            ogs_free(v);
        } else if (!strcmp(ogs_hash_this_key(hi),
                OGS_SBI_PARAM_DATASET_NAMES)) {
            char *_v = ogs_hash_this_val(hi), *v = NULL;
            char *token = NULL;
            char *saveptr = NULL;

            v = ogs_strdup(_v);
            ogs_assert(v);

            token = ogs_strtok_r(v, ",", &saveptr);
            while (token != NULL) {
                if (message->param.num_of_dataset_names <
                        OGS_SBI_MAX_NUM_OF_DATASETNAMES) {
                    message->param.dataset_names
                        [message->param.num_of_dataset_names] =
                                ogs_strdup(token);
                    ogs_assert(message->param.dataset_names
                        [message->param.num_of_dataset_names]);
                    message->param.num_of_dataset_names++;
                    token = ogs_strtok_r(NULL, ",", &saveptr);
                } else {
                    ogs_error("Datasetnames in query exceeds "
                                "MAX_NUM_OF_DATASETNAMES");
                    break;
                }
            }

            ogs_free(v);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_IPV4ADDR)) {
            message->param.ipv4addr = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_IPV6PREFIX)) {
            message->param.ipv6prefix = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_IP_DOMAIN)) {
            message->param.ip_domain = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_MAC_ADDR48)) {
            message->param.mac_addr48 = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_SUPP_FEAT)) {
            message->param.supp_feat = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_MBS_SESSION_ID)) {
            message->param.mbs_session_id = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_CONFIG_IDS)) {
            message->param.config_ids = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_DNNS)) {
            message->param.dnns = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_SNSSAIS)) {
            message->param.snssais = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_SUPIS)) {
            message->param.supis = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_INTER_GROUP_IDS)) {
            message->param.inter_group_ids = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_AF_ID)) {
            message->param.af_id = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_EXT_GROUP_ID) ||
                    !strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_EXT_GROUD_ID)) {
            message->param.ext_group_id = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_INT_GROUP_ID)) {
            message->param.int_group_id = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_UE_ID_IND)) {
            message->param.ue_id_ind = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_REQUESTED_GPSI_TYPE)) {
            message->param.requested_gpsi_type = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_DATA_FILTER)) {
            message->param.data_filter = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_BSF_SUPI)) {
            message->param.bsf_supi = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_BSF_GPSI)) {
            message->param.bsf_gpsi = ogs_hash_this_val(hi);
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_HOME_PLMN_ID)) {
            char *v = NULL;
            cJSON *item = NULL;
            OpenAPI_plmn_id_t *home_plmn_id = NULL;

            v = ogs_hash_this_val(hi);
            if (v) {
                item = cJSON_Parse(v);
                if (item) {
                    home_plmn_id = OpenAPI_plmn_id_parseFromJSON(item);
                    if (home_plmn_id &&
                            home_plmn_id->mnc && home_plmn_id->mcc) {
                        ogs_plmn_id_build(&message->param.home_plmn_id,
                            atoi(home_plmn_id->mcc),
                            atoi(home_plmn_id->mnc), strlen(home_plmn_id->mnc));
                        message->param.home_plmn_id_presence = true;
                        OpenAPI_plmn_id_free(home_plmn_id);
                    }
                    cJSON_Delete(item);
                }
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_TAI)) {
            char *v = NULL;
            cJSON *item = NULL;
            OpenAPI_tai_t *tai = NULL;

            v = ogs_hash_this_val(hi);
            if (v) {
                item = cJSON_Parse(v);
                if (item) {
                    tai = OpenAPI_tai_parseFromJSON(item);
                    if (tai && tai->plmn_id && tai->tac) {
                        ogs_sbi_parse_plmn_id(
                                &message->param.tai.plmn_id, tai->plmn_id);
                        message->param.tai.tac =
                            ogs_uint24_from_string_hexadecimal(tai->tac);
                        message->param.tai_presence = true;
                        OpenAPI_tai_free(tai);
                    }
                    cJSON_Delete(item);
                }
            }
        } else if (!strcmp(ogs_hash_this_key(hi), OGS_SBI_PARAM_TMGI_LIST)) {
            char *v = NULL;
            char *value_decoded = NULL;
            char *saveptr = NULL;

            cJSON *item = NULL;
            cJSON *tmgi = NULL;

            v = ogs_hash_this_val(hi);
            if (v) {
                value_decoded = ogs_sbi_parse_uri(v, "=", &saveptr);
                if (value_decoded) {
                    item = cJSON_Parse(value_decoded);
                    if (item) {
                        if (cJSON_IsArray(item)) {
                            message->param.tmgi_list = OpenAPI_list_create();
                            cJSON_ArrayForEach(tmgi, item) {
                                if (!cJSON_IsObject(tmgi)) {
                                    ogs_error("tmgi-list param: Cannot decode TMGI JSON object");
                                    message->param.tmgi_list_incorrect = true;
                                } else {
                                    OpenAPI_tmgi_t *tmgi_list_item = OpenAPI_tmgi_parseFromJSON(tmgi);
                                    if (tmgi_list_item)
                                        OpenAPI_list_add(message->param.tmgi_list, tmgi_list_item);
                                    else
                                        message->param.tmgi_list_incorrect = true;
                                }
                            }
                        } else {
                            message->param.tmgi_list_incorrect = true;
                        }
                        cJSON_Delete(item);
                    } else {
                        ogs_error("tmgi-list param: Cannot decode TMGI JSON list");
                        message->param.tmgi_list_incorrect = true;
                    }
                    ogs_free(value_decoded);
                } else {
                    message->param.tmgi_list_incorrect = true;
                }
            } else {
                message->param.tmgi_list_incorrect = true;
            }
        }
    }

    if (discovery_option_presence == true)
        /* message->param.discovery_option will be freed()
         * in ogs_sbi_message_free() */
        message->param.discovery_option = discovery_option;
    else
        ogs_sbi_discovery_option_free(discovery_option);

    for (hi = ogs_hash_first(request->http.headers);
            hi; hi = ogs_hash_next(hi)) {
        /*
         * <RFC 2616>
         *  Each header field consists of a name followed by a colon (":")
         *  and the field value. Field names are case-insensitive.
         */
        if (!ogs_strcasecmp(ogs_hash_this_key(hi), OGS_SBI_ACCEPT_ENCODING)) {
            message->http.content_encoding = ogs_hash_this_val(hi);
        } else if (!ogs_strcasecmp(
                    ogs_hash_this_key(hi), OGS_SBI_CONTENT_TYPE)) {
            message->http.content_type = ogs_hash_this_val(hi);
        } else if (!ogs_strcasecmp(ogs_hash_this_key(hi), OGS_SBI_ACCEPT)) {
            message->http.accept = ogs_hash_this_val(hi);
        } else if (!ogs_strcasecmp(ogs_hash_this_key(hi), OGS_SBI_IF_MATCH)) {
            message->http.if_match = ogs_hash_this_val(hi);
        }
    }

    parse_custom_headers(message, request->http.headers, CUSTOM_REQUEST);

    if (parse_content(message, &request->http) != OGS_OK) {
        ogs_error("parse_content() failed");
        return OGS_ERROR;
    }

    return OGS_OK;
}

int ogs_sbi_parse_response(
        ogs_sbi_message_t *message, ogs_sbi_response_t *response)
{
    int rv;
    ogs_hash_index_t *hi;

    ogs_assert(response);
    ogs_assert(message);

    rv = ogs_sbi_parse_header(message, &response->h);
    if (rv != OGS_OK) {
        ogs_error("ogs_sbi_parse_header() failed");
        return OGS_ERROR;
    }

    for (hi = ogs_hash_first(response->http.headers);
            hi; hi = ogs_hash_next(hi)) {
        if (!ogs_strcasecmp(ogs_hash_this_key(hi), OGS_SBI_CONTENT_TYPE)) {
            message->http.content_type = ogs_hash_this_val(hi);
        } else if (!ogs_strcasecmp(ogs_hash_this_key(hi), OGS_SBI_LOCATION)) {
            message->http.location = ogs_hash_this_val(hi);
        }
    }

    parse_custom_headers(message, response->http.headers, CUSTOM_RESPONSE);

    message->res_status = response->status;

    if (parse_content(message, &response->http) != OGS_OK) {
        ogs_error("parse_content() failed");
        return OGS_ERROR;
    }

    return OGS_OK;
}

ogs_pkbuf_t *ogs_sbi_find_part_by_content_id(
        ogs_sbi_message_t *message, char *content_id)
{
    int i;

    ogs_assert(message);
    ogs_assert(content_id);

    for (i = 0; i < message->num_of_part; i++) {
        if (message->part[i].content_id &&
            strcmp(message->part[i].content_id, content_id) == 0)
            return message->part[i].pkbuf;
    }

    return NULL;
}

int ogs_sbi_parse_header(ogs_sbi_message_t *message, ogs_sbi_header_t *header)
{
    struct yuarel yuarel;
    char *saveptr = NULL;
    char *uri = NULL, *p = NULL;

    char *component = NULL;
    int i = 0;

    ogs_assert(message);
    ogs_assert(header);

    memset(message, 0, sizeof(ogs_sbi_message_t));

    message->h.method = header->method;
    message->h.uri = header->uri;
    ogs_assert(message->h.uri);

    uri = ogs_strdup(header->uri);
    ogs_assert(uri);
    p = uri;

    if (p[0] != '/') {
        int rv = yuarel_parse(&yuarel, p);
        if (rv != OGS_OK) {
            ogs_error("yuarel_parse() failed");
            ogs_free(uri);
            return OGS_ERROR;
        }

        p = yuarel.path;
    }

    header->service.name = ogs_sbi_parse_uri(p, "/", &saveptr);
    if (!header->service.name) {
        ogs_error("ogs_sbi_parse_uri() failed");
        ogs_free(uri);
        return OGS_ERROR;
    }
    message->h.service.name = header->service.name;

    header->api.version = ogs_sbi_parse_uri(NULL, "/", &saveptr);
    if (!header->api.version) {
        ogs_error("ogs_sbi_parse_uri() failed");
        ogs_free(uri);
        return OGS_ERROR;
    }
    message->h.api.version = header->api.version;

    for (i = 0; i < OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT &&
            (component = ogs_sbi_parse_uri(NULL, "/", &saveptr)) != NULL;
         i++) {
        header->resource.component[i] = component;
        message->h.resource.component[i] = component;
    }

    ogs_free(uri);

    return OGS_OK;
}

void ogs_sbi_header_free(ogs_sbi_header_t *h)
{
    int i;
    ogs_assert(h);

    if (h->method) ogs_free(h->method);
    if (h->service.name) ogs_free(h->service.name);
    if (h->api.version) ogs_free(h->api.version);

    for (i = 0; i < OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT &&
                        h->resource.component[i]; i++)
        ogs_free(h->resource.component[i]);
}

const char *ogs_sbi_header_find(ogs_hash_t *ht, const char *key)
{
    ogs_hash_index_t *hi = NULL;

    ogs_assert(ht);
    ogs_assert(key);

    for (hi = ogs_hash_first(ht); hi; hi = ogs_hash_next(hi))
        if (!ogs_strcasecmp(ogs_hash_this_key(hi), key))
            return ogs_hash_this_val(hi);
    return NULL;
}

void ogs_sbi_header_replace(ogs_hash_t *ht, const char *key, const char *val)
{
    ogs_hash_index_t *hi = NULL;
    char *new_val = NULL;

    ogs_assert(ht);
    ogs_assert(key);

    if (val) {
        new_val = ogs_strdup(val);
        ogs_assert(new_val);
    }
    for (hi = ogs_hash_first(ht); hi; hi = ogs_hash_next(hi)) {
        char *old_key = (char *)ogs_hash_this_key(hi), *old_val = ogs_hash_this_val(hi);

        if (ogs_strcasecmp(old_key, key))
            continue;
        ogs_hash_set(ht, old_key, ogs_hash_this_key_len(hi), NULL);
        ogs_free(old_key);
        ogs_free(old_val);
    }
    if (new_val)
        ogs_hash_set(ht, ogs_strdup(key), strlen(key), new_val);
}

void ogs_sbi_http_hash_free(ogs_hash_t *hash)
{
    ogs_hash_index_t *hi;

    ogs_assert(hash);

    for (hi = ogs_hash_first(hash); hi; hi = ogs_hash_next(hi)) {
        char *key = (char *)ogs_hash_this_key(hi);
        char *val = ogs_hash_this_val(hi);
        ogs_hash_set(hash, key, strlen(key), NULL);
        ogs_free(key);
        ogs_free(val);
    }
    ogs_hash_destroy(hash);
}

/* Why: the GbrQosFlowInformation of an MBS QoS flow has the downlink rates only, the generated model has the uplink ones as well and
 * mandatory, so the uplink members are taken out of what is sent and put back, as 0 bps, in what is received.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.6.2.22. */
static void mbs_gbr_flow_info_uplink(cJSON *node, bool add)
{
    static const char *const members[] = { "maxFbrUl", "guaFbrUl" };
    cJSON *child = NULL, *gbr = NULL;
    int i;

    if (!node)
        return;
    gbr = cJSON_IsObject(node) ? cJSON_GetObjectItemCaseSensitive(node, "gbrQosFlowInfo") : NULL;
    if (cJSON_IsObject(gbr)) {
        for (i = 0; i < 2; i++) {
            cJSON *member = cJSON_GetObjectItemCaseSensitive(gbr, members[i]);

            if (add && !member)
                cJSON_AddStringToObject(gbr, members[i], "0 bps");
            else if (!add && cJSON_IsString(member) && !strcmp(member->valuestring, "0 bps"))
                cJSON_DeleteItemFromObjectCaseSensitive(gbr, members[i]);
        }
    }
    for (child = node->child; child; child = child->next)
        mbs_gbr_flow_info_uplink(child, add);
}

static char *build_json(ogs_sbi_message_t *message)
{
    char *content = NULL;
    cJSON *item = NULL;

    ogs_assert(message);

    if (message->ProblemDetails) {
        item = OpenAPI_problem_details_convertToJSON(message->ProblemDetails);
        ogs_assert(item);
        /* The members of AcceptableMbsServInfo are carried in the ProblemDetails body, as one data type.
         * Basis: 3GPP TS 29.537 V19.4.0, clause 6.2.6.4.1. */
        if (message->AcceptableMbsServInfo) {
            cJSON *member;

            for (member = message->AcceptableMbsServInfo->child; member; member = member->next)
                cJSON_AddItemToObject(item, member->string, cJSON_Duplicate(member, 1));
        }
    } else if (message->NFProfile) {
        item = OpenAPI_nf_profile_convertToJSON(message->NFProfile);
        ogs_assert(item);
    } else if (message->PatchItemList) {
        OpenAPI_lnode_t *node = NULL;

        item = cJSON_CreateArray();
        ogs_assert(item);

        OpenAPI_list_for_each(message->PatchItemList, node) {
            cJSON *patchItem = OpenAPI_patch_item_convertToJSON(node->data);
            ogs_assert(patchItem);
            cJSON_AddItemToArray(item, patchItem);
        }
    } else if (message->SubscriptionData) {
        item = OpenAPI_subscription_data_convertToJSON(
                message->SubscriptionData);
        ogs_assert(item);
    } else if (message->NotificationData) {
        item = OpenAPI_notification_data_convertToJSON(
                message->NotificationData);
        ogs_assert(item);
    } else if (message->SearchResult) {
        item = OpenAPI_search_result_convertToJSON(message->SearchResult);
        ogs_assert(item);
    } else if (message->links) {
        item = ogs_sbi_links_convertToJSON(message->links);
        ogs_assert(item);
    } else if (message->AuthenticationInfo) {
        item = OpenAPI_authentication_info_convertToJSON(
                message->AuthenticationInfo);
        ogs_assert(item);
    } else if (message->AuthenticationInfoRequest) {
        item = OpenAPI_authentication_info_request_convertToJSON(
                message->AuthenticationInfoRequest);
        ogs_assert(item);
    } else if (message->AuthenticationInfoResult) {
        item = OpenAPI_authentication_info_result_convertToJSON(
                message->AuthenticationInfoResult);
        ogs_assert(item);
    } else if (message->AuthenticationSubscription) {
        item = OpenAPI_authentication_subscription_convertToJSON(
                message->AuthenticationSubscription);
        ogs_assert(item);
    } else if (message->UeAuthenticationCtx) {
        item = OpenAPI_ue_authentication_ctx_convertToJSON(
                message->UeAuthenticationCtx);
        ogs_assert(item);
    } else if (message->ConfirmationData) {
        item = OpenAPI_confirmation_data_convertToJSON(
                message->ConfirmationData);
        ogs_assert(item);
    } else if (message->ConfirmationDataResponse) {
        item = OpenAPI_confirmation_data_response_convertToJSON(
                message->ConfirmationDataResponse);
        ogs_assert(item);
    } else if (message->AuthEvent) {
        item = OpenAPI_auth_event_convertToJSON(message->AuthEvent);
        ogs_assert(item);
    } else if (message->Amf3GppAccessRegistration) {
        item = OpenAPI_amf3_gpp_access_registration_convertToJSON(
                message->Amf3GppAccessRegistration);
        ogs_assert(item);
    } else if (message->Amf3GppAccessRegistrationModification) {
        item = OpenAPI_amf3_gpp_access_registration_modification_convertToJSON(
                message->Amf3GppAccessRegistrationModification);
        ogs_assert(item);
    } else if (message->SmfRegistration) {
        item = OpenAPI_smf_registration_convertToJSON(message->SmfRegistration);
        ogs_assert(item);
    } else if (message->ProvisionedDataSets) {
        item = OpenAPI_provisioned_data_sets_convertToJSON(
                message->ProvisionedDataSets);
        ogs_assert(item);
    } else if (message->SubscriptionDataSets) {
        item = OpenAPI_subscription_data_sets_convertToJSON(
                message->SubscriptionDataSets);
        ogs_assert(item);
    } else if (message->Nssai) {
        item = OpenAPI_nssai_convertToJSON(message->Nssai);
        ogs_assert(item);
    } else if (message->AccessAndMobilitySubscriptionData) {
        item = OpenAPI_access_and_mobility_subscription_data_convertToJSON(
                message->AccessAndMobilitySubscriptionData);
        ogs_assert(item);
    } else if (message->MbsSubscriptionData) {
        item = OpenAPI_mbs_subscription_data_convertToJSON(
                message->MbsSubscriptionData);
        ogs_assert(item);
    } else if (message->SmfSelectionSubscriptionData) {
        item = OpenAPI_smf_selection_subscription_data_convertToJSON(
                message->SmfSelectionSubscriptionData);
        ogs_assert(item);
    } else if (message->UeContextInSmfData) {
        item = OpenAPI_ue_context_in_smf_data_convertToJSON(
                message->UeContextInSmfData);
        ogs_assert(item);
    } else if (message->SmContextCreateData) {
        item = OpenAPI_sm_context_create_data_convertToJSON(
                message->SmContextCreateData);
        ogs_assert(item);
    } else if (message->SmContextCreatedData) {
        item = OpenAPI_sm_context_created_data_convertToJSON(
                message->SmContextCreatedData);
        ogs_assert(item);
    } else if (message->SmContextCreateError) {
        item = OpenAPI_sm_context_create_error_convertToJSON(
                message->SmContextCreateError);
        ogs_assert(item);
    } else if (message->SmContextUpdateData) {
        item = OpenAPI_sm_context_update_data_convertToJSON(
                message->SmContextUpdateData);
        ogs_assert(item);
    } else if (message->SmContextUpdatedData) {
        item = OpenAPI_sm_context_updated_data_convertToJSON(
                message->SmContextUpdatedData);
        ogs_assert(item);
    } else if (message->SmContextUpdateError) {
        item = OpenAPI_sm_context_update_error_convertToJSON(
                message->SmContextUpdateError);
        ogs_assert(item);
    } else if (message->SmContextReleaseData) {
        item = OpenAPI_sm_context_release_data_convertToJSON(
                message->SmContextReleaseData);
        ogs_assert(item);
    } else if (message->SmContextReleasedData) {
        item = OpenAPI_sm_context_released_data_convertToJSON(
                message->SmContextReleasedData);
        ogs_assert(item);
    } else if (message->PduSessionCreateData) {
        item = OpenAPI_pdu_session_create_data_convertToJSON(
                message->PduSessionCreateData);
        ogs_assert(item);
    } else if (message->PduSessionCreatedData) {
        item = OpenAPI_pdu_session_created_data_convertToJSON(
                message->PduSessionCreatedData);
        ogs_assert(item);
    } else if (message->PduSessionCreateError) {
        item = OpenAPI_pdu_session_create_error_convertToJSON(
                message->PduSessionCreateError);
        ogs_assert(item);
    } else if (message->HsmfUpdateData) {
        item = OpenAPI_hsmf_update_data_convertToJSON(
                message->HsmfUpdateData);
        ogs_assert(item);
    } else if (message->HsmfUpdatedData) {
        item = OpenAPI_hsmf_updated_data_convertToJSON(
                message->HsmfUpdatedData);
        ogs_assert(item);
    } else if (message->HsmfUpdateError) {
        item = OpenAPI_hsmf_update_error_convertToJSON(
                message->HsmfUpdateError);
        ogs_assert(item);
    } else if (message->VsmfUpdateData) {
        item = OpenAPI_vsmf_update_data_convertToJSON(
                message->VsmfUpdateData);
        ogs_assert(item);
    } else if (message->VsmfUpdatedData) {
        item = OpenAPI_vsmf_updated_data_convertToJSON(
                message->VsmfUpdatedData);
        ogs_assert(item);
    } else if (message->VsmfUpdateError) {
        item = OpenAPI_vsmf_update_error_convertToJSON(
                message->VsmfUpdateError);
        ogs_assert(item);
    } else if (message->ReleaseData) {
        item = OpenAPI_release_data_convertToJSON(message->ReleaseData);
        ogs_assert(item);
    } else if (message->ReleasedData) {
        item = OpenAPI_released_data_convertToJSON(message->ReleasedData);
        ogs_assert(item);
    } else if (message->StatusNotification) {
        item = OpenAPI_status_notification_convertToJSON(
                message->StatusNotification);
        ogs_assert(item);
    } else if (message->SessionManagementSubscriptionDataList) {
        OpenAPI_lnode_t *node = NULL;

        item = cJSON_CreateArray();
        ogs_assert(item);

        OpenAPI_list_for_each(message->SessionManagementSubscriptionDataList, node) {
            cJSON *smSubDataItem = 
                OpenAPI_session_management_subscription_data_convertToJSON(node->data);
            ogs_assert(smSubDataItem);
            cJSON_AddItemToArray(item, smSubDataItem);
        }
    } else if (message->N1N2MessageTransferReqData) {
        item = OpenAPI_n1_n2_message_transfer_req_data_convertToJSON(
                message->N1N2MessageTransferReqData);
        ogs_assert(item);
    } else if (message->N1N2MessageTransferRspData) {
        item = OpenAPI_n1_n2_message_transfer_rsp_data_convertToJSON(
                message->N1N2MessageTransferRspData);
        ogs_assert(item);
    } else if (message->N1MessageNotification) {
        item = OpenAPI_n1_message_notification_convertToJSON(
                message->N1MessageNotification);
        ogs_assert(item);
    } else if (message->InputData) {
        item = OpenAPI_input_data_convertToJSON(message->InputData);
        ogs_assert(item);
    } else if (message->N1N2MsgTxfrFailureNotification) {
        item = OpenAPI_n1_n2_msg_txfr_failure_notification_convertToJSON(
                message->N1N2MsgTxfrFailureNotification);
        ogs_assert(item);
    } else if (message->SmContextStatusNotification) {
        item = OpenAPI_sm_context_status_notification_convertToJSON(
                message->SmContextStatusNotification);
        ogs_assert(item);
    } else if (message->PolicyAssociationRequest) {
        item = OpenAPI_policy_association_request_convertToJSON(
                message->PolicyAssociationRequest);
        ogs_assert(item);
    } else if (message->PolicyAssociation) {
        item = OpenAPI_policy_association_convertToJSON(
                message->PolicyAssociation);
        ogs_assert(item);
    } else if (message->AmPolicyData) {
        item = OpenAPI_am_policy_data_convertToJSON(message->AmPolicyData);
        ogs_assert(item);
    } else if (message->SmPolicyContextData) {
        item = OpenAPI_sm_policy_context_data_convertToJSON(
                message->SmPolicyContextData);
        ogs_assert(item);
    } else if (message->SmPolicyDecision) {
        item = OpenAPI_sm_policy_decision_convertToJSON(
                message->SmPolicyDecision);
        ogs_assert(item);
    } else if (message->SmPolicyData) {
        item = OpenAPI_sm_policy_data_convertToJSON(message->SmPolicyData);
        ogs_assert(item);
    } else if (message->SmPolicyDeleteData) {
        item = OpenAPI_sm_policy_delete_data_convertToJSON(
                message->SmPolicyDeleteData);
        ogs_assert(item);
    } else if (message->SmPolicyUpdateContextData) {
        item = OpenAPI_sm_policy_update_context_data_convertToJSON(
                message->SmPolicyUpdateContextData);
        ogs_assert(item);
    } else if (message->AuthorizedNetworkSliceInfo) {
        item = OpenAPI_authorized_network_slice_info_convertToJSON(
                message->AuthorizedNetworkSliceInfo);
        ogs_assert(item);
    } else if (message->PcfBinding) {
        item = OpenAPI_pcf_binding_convertToJSON(message->PcfBinding);
        ogs_assert(item);
    } else if (message->PcfBindingPatch) {
        item = OpenAPI_pcf_binding_patch_convertToJSON(
                message->PcfBindingPatch);
        ogs_assert(item);
    } else if (message->PcfMbsBinding) {
        item = OpenAPI_pcf_mbs_binding_convertToJSON(message->PcfMbsBinding);
        ogs_assert(item);
    } else if (message->PcfMbsBindingPatch) {
        item = OpenAPI_pcf_mbs_binding_patch_convertToJSON(
                message->PcfMbsBindingPatch);
        ogs_assert(item);
    } else if (message->PcfMbsBindingList) {
        OpenAPI_lnode_t *node;

        /* The answer to a discovery is an array, an empty one when no binding matches.
         * Basis: 3GPP TS 29.521 V19.7.0, clause 4.2.4.4. */
        item = cJSON_CreateArray();
        ogs_assert(item);
        OpenAPI_list_for_each(message->PcfMbsBindingList, node) {
            cJSON *binding = OpenAPI_pcf_mbs_binding_convertToJSON(node->data);

            ogs_assert(binding);
            cJSON_AddItemToArray(item, binding);
        }
    } else if (message->AppSessionContext) {
        item = OpenAPI_app_session_context_convertToJSON(
                message->AppSessionContext);
        ogs_assert(item);
    } else if (message->AppSessionContextUpdateDataPatch) {
        item = OpenAPI_app_session_context_update_data_patch_convertToJSON(
                message->AppSessionContextUpdateDataPatch);
        ogs_assert(item);
    } else if (message->TerminationInfo) {
        item = OpenAPI_termination_info_convertToJSON(message->TerminationInfo);
        ogs_assert(item);
    } else if (message->SmPolicyNotification) {
        item = OpenAPI_sm_policy_notification_convertToJSON(
                message->SmPolicyNotification);
        ogs_assert(item);
    } else if (message->TerminationNotification) {
        item = OpenAPI_termination_notification_convertToJSON(
                message->TerminationNotification);
        ogs_assert(item);
    } else if (message->DeregistrationData) {
        item = OpenAPI_deregistration_data_convertToJSON(
                message->DeregistrationData);
        ogs_assert(item);
    } else if (message->SDMSubscription) {
        item = OpenAPI_sdm_subscription_convertToJSON(
                message->SDMSubscription);
        ogs_assert(item);
    } else if (message->ModificationNotification) {
        item = OpenAPI_modification_notification_convertToJSON(
            message->ModificationNotification);
        ogs_assert(item);
    } else if (message->SecNegotiateReqData) {
        item = OpenAPI_sec_negotiate_req_data_convertToJSON(
            message->SecNegotiateReqData);
        ogs_assert(item);
    } else if (message->SecNegotiateRspData) {
        item = OpenAPI_sec_negotiate_rsp_data_convertToJSON(
            message->SecNegotiateRspData);
        ogs_assert(item);
    } else if (message->UeContextTransferReqData) {
        item = OpenAPI_ue_context_transfer_req_data_convertToJSON(
                message->UeContextTransferReqData);
        ogs_assert(item);
    } else if (message->UeContextTransferRspData) {
        item = OpenAPI_ue_context_transfer_rsp_data_convertToJSON(
                message->UeContextTransferRspData);
        ogs_assert(item);
    } else if (message->UeContextCreateData) {
        item = OpenAPI_ue_context_create_data_convertToJSON(
                message->UeContextCreateData);
        ogs_assert(item);
    } else if (message->UeContextCreatedData) {
        item = OpenAPI_ue_context_created_data_convertToJSON(
                message->UeContextCreatedData);
        ogs_assert(item);
    } else if (message->UeContextCreateError) {
        item = OpenAPI_ue_context_create_error_convertToJSON(
                message->UeContextCreateError);
        ogs_assert(item);
    } else if (message->N2InformationNotification) {
        item = OpenAPI_n2_information_notification_convertToJSON(
                message->N2InformationNotification);
        ogs_assert(item);
    } else if (message->UeRegStatusUpdateReqData) {
        item = OpenAPI_ue_reg_status_update_req_data_convertToJSON(
                message->UeRegStatusUpdateReqData);
        ogs_assert(item);
    } else if (message->UeRegStatusUpdateRspData) {
        item = OpenAPI_ue_reg_status_update_rsp_data_convertToJSON(
                message->UeRegStatusUpdateRspData);
        ogs_assert(item);
    } else if (message->TmgiAllocate) {
        item = OpenAPI_tmgi_allocate_convertToJSON(
                message->TmgiAllocate);
        ogs_assert(item);
    } else if (message->TmgiAllocated) {
        item = OpenAPI_tmgi_allocated_convertToJSON(
                message->TmgiAllocated);
        ogs_assert(item);
    } else if (message->CreateRspData) {
        item = OpenAPI_create_rsp_data_convertToJSON(
                message->CreateRspData);
        ogs_assert(item);
    } else if (message->UpdateRspData) {
        item = OpenAPI_update_rsp_data_convertToJSON(
                message->UpdateRspData);
        ogs_assert(item);
    } else if (message->StatusSubscribeReqData) {
        item = OpenAPI_status_subscribe_req_data_convertToJSON(
                message->StatusSubscribeReqData);
        ogs_assert(item);
    } else if (message->StatusSubscribeRspData) {
        item = OpenAPI_status_subscribe_rsp_data_convertToJSON(
                message->StatusSubscribeRspData);
        ogs_assert(item);
    } else if (message->MbsSessionSubscription) {
        item = OpenAPI_mbs_session_subscription_convertToJSON(
                message->MbsSessionSubscription);
        ogs_assert(item);
    } else if (message->StatusNotifyReqData) {
        item = OpenAPI_status_notify_req_data_convertToJSON(
                message->StatusNotifyReqData);
        ogs_assert(item);
    } else if (message->ContextStatusSubscribeReqData) {
        item = OpenAPI_context_status_subscribe_req_data_convertToJSON(
                message->ContextStatusSubscribeReqData);
        ogs_assert(item);
    } else if (message->ContextStatusSubscribeRspData) {
        item = OpenAPI_context_status_subscribe_rsp_data_convertToJSON(
                message->ContextStatusSubscribeRspData);
        ogs_assert(item);
    } else if (message->ContextStatusSubscription) {
        item = OpenAPI_context_status_subscription_convertToJSON(
                message->ContextStatusSubscription);
        ogs_assert(item);
    } else if (message->ContextStatusNotifyReqData) {
        item = OpenAPI_context_status_notify_req_data_convertToJSON(
                message->ContextStatusNotifyReqData);
        ogs_assert(item);
        mbs_gbr_flow_info_uplink(item, false);
    } else if (message->ContextCreateReqData) {
        item = OpenAPI_context_create_req_data_convertToJSON(
                message->ContextCreateReqData);
        ogs_assert(item);
    } else if (message->ContextCreateRspData) {
        item = OpenAPI_context_create_rsp_data_convertToJSON(
                message->ContextCreateRspData);
        ogs_assert(item);
    } else if (message->ContextStatusNotification) {
        item = OpenAPI_context_status_notification_convertToJSON(
                message->ContextStatusNotification);
        ogs_assert(item);
    } else if (message->ContextStatusNotificationResponse) {
        item = OpenAPI_context_status_notification_response_convertToJSON(
                message->ContextStatusNotificationResponse);
        ogs_assert(item);
    } else if (message->ContextUpdateReqData) {
        item = OpenAPI_context_update_req_data_convertToJSON(
                message->ContextUpdateReqData);
        ogs_assert(item);
    } else if (message->ContextUpdateRspData) {
        item = OpenAPI_context_update_rsp_data_convertToJSON(
                message->ContextUpdateRspData);
        ogs_assert(item);
    } else if (message->NmbsmfContextUpdateReqData) {
        item = OpenAPI_nmbsmf_context_update_req_data_convertToJSON(
                message->NmbsmfContextUpdateReqData);
        ogs_assert(item);
    } else if (message->NmbsmfContextUpdateRspData) {
        item = OpenAPI_nmbsmf_context_update_rsp_data_convertToJSON(
                message->NmbsmfContextUpdateRspData);
        ogs_assert(item);
    } else if (message->MbsN2MessageTransferReqData) {
        item = OpenAPI_mbs_n2_message_transfer_req_data_convertToJSON(
                message->MbsN2MessageTransferReqData);
        ogs_assert(item);
    } else if (message->MbsN2MessageTransferRspData) {
        item = OpenAPI_mbs_n2_message_transfer_rsp_data_convertToJSON(
                message->MbsN2MessageTransferRspData);
        ogs_assert(item);
    } else if (message->MbsCommNotification) {
        item = OpenAPI_notification_convertToJSON(message->MbsCommNotification);
        ogs_assert(item);
    } else if (message->MbsPolicyCtxtData) {
        item = OpenAPI_mbs_policy_ctxt_data_convertToJSON(
                message->MbsPolicyCtxtData);
        ogs_assert(item);
    } else if (message->MbsPolicyCtxtDataUpdate) {
        item = OpenAPI_mbs_policy_ctxt_data_update_convertToJSON(
                message->MbsPolicyCtxtDataUpdate);
        ogs_assert(item);
    } else if (message->MbsPolicyData) {
        item = OpenAPI_mbs_policy_data_convertToJSON(
                message->MbsPolicyData);
        ogs_assert(item);
    } else if (message->MbsSessPolCtrlData) {
        item = OpenAPI_mbs_sess_pol_ctrl_data_convertToJSON(
                message->MbsSessPolCtrlData);
        ogs_assert(item);
    } else if (message->IdTranslationResult) {
        item = OpenAPI_id_translation_result_convertToJSON(
                message->IdTranslationResult);
        ogs_assert(item);
    } else if (message->IdentityData) {
        item = OpenAPI_identity_data_convertToJSON(
                message->IdentityData);
        ogs_assert(item);
    } else if (message->GroupIdentifiers) {
        item = OpenAPI_group_identifiers_convertToJSON(
                message->GroupIdentifiers);
        ogs_assert(item);
    } else if (message->IptvConfigData) {
        item = OpenAPI_iptv_config_data_convertToJSON(
                message->IptvConfigData);
        ogs_assert(item);
    } else if (message->IptvConfigDataPatch) {
        item = OpenAPI_iptv_config_data_patch_convertToJSON(
                message->IptvConfigDataPatch);
        ogs_assert(item);
    } else if (message->IptvConfigDataList) {
        OpenAPI_lnode_t *node = NULL;

        item = cJSON_CreateArray();
        ogs_assert(item);
        OpenAPI_list_for_each(message->IptvConfigDataList, node) {
            cJSON *iptvItem = OpenAPI_iptv_config_data_convertToJSON(node->data);

            ogs_assert(iptvItem);
            cJSON_AddItemToArray(item, iptvItem);
        }
    } else if (message->ApplicationDataSubs) {
        item = OpenAPI_application_data_subs_convertToJSON(
                message->ApplicationDataSubs);
        ogs_assert(item);
    } else if (message->ApplicationDataSubsList) {
        OpenAPI_lnode_t *node = NULL;

        item = cJSON_CreateArray();
        ogs_assert(item);
        OpenAPI_list_for_each(message->ApplicationDataSubsList, node) {
            cJSON *subsItem = OpenAPI_application_data_subs_convertToJSON(node->data);

            ogs_assert(subsItem);
            cJSON_AddItemToArray(item, subsItem);
        }
    } else if (message->ApplicationDataChangeNotifList) {
        OpenAPI_lnode_t *node = NULL;

        item = cJSON_CreateArray();
        ogs_assert(item);
        OpenAPI_list_for_each(message->ApplicationDataChangeNotifList, node) {
            cJSON *notifItem = OpenAPI_application_data_change_notif_convertToJSON(node->data);

            ogs_assert(notifItem);
            cJSON_AddItemToArray(item, notifItem);
        }
    } else if (message->MbsAppSessionCtxt) {
        item = OpenAPI_mbs_app_session_ctxt_convertToJSON(
                message->MbsAppSessionCtxt);
        ogs_assert(item);
    } else if (message->MbsAppSessionCtxtPatch) {
        item = OpenAPI_mbs_app_session_ctxt_patch_convertToJSON(
                message->MbsAppSessionCtxtPatch);
        ogs_assert(item);
    } else if (message->EnableGroupReachabilityReqData) {
        item = OpenAPI_enable_group_reachability_req_data_convertToJSON(
                message->EnableGroupReachabilityReqData);
        ogs_assert(item);
    } else if (message->EnableGroupReachabilityRspData) {
        item = OpenAPI_enable_group_reachability_rsp_data_convertToJSON(
                message->EnableGroupReachabilityRspData);
        ogs_assert(item);
    } else if (message->ReachabilityNotificationData) {
        item = OpenAPI_reachability_notification_data_convertToJSON(
                message->ReachabilityNotificationData);
        ogs_assert(item);
    } else if (message->ChargingDataRequest) {
        item = OpenAPI_charging_data_request_convertToJSON(
                message->ChargingDataRequest);
        ogs_assert(item);
    } else if (message->ChargingDataResponse) {
        item = OpenAPI_charging_data_response_convertToJSON(
                message->ChargingDataResponse);
        ogs_assert(item);
    } else if (message->ChargingNotifyRequest) {
        item = OpenAPI_charging_notify_request_convertToJSON(
                message->ChargingNotifyRequest);
        ogs_assert(item);
    } else if (message->AmfCreateEventSubscription) {
        item = OpenAPI_amf_create_event_subscription_convertToJSON(
                message->AmfCreateEventSubscription);
        ogs_assert(item);
    } else if (message->AmfCreatedEventSubscription) {
        item = OpenAPI_amf_created_event_subscription_convertToJSON(
                message->AmfCreatedEventSubscription);
        ogs_assert(item);
    } else if (message->AmfUpdatedEventSubscription) {
        item = OpenAPI_amf_updated_event_subscription_convertToJSON(
                message->AmfUpdatedEventSubscription);
        ogs_assert(item);
    } else if (message->AmfEventNotification) {
        item = OpenAPI_amf_event_notification_convertToJSON(
                message->AmfEventNotification);
        ogs_assert(item);
    }

    if (item) {
        content = cJSON_PrintUnformatted(item);
        ogs_assert(content);
        ogs_log_print(OGS_LOG_TRACE, "%s", content);
        cJSON_Delete(item);
    }

    return content;
}

static bool json_has_repeated_name(const char *json)
{
    cJSON *item = json ? cJSON_Parse(json) : NULL;
    bool found = item && ogs_sbi_json_has_repeated_name(item);

    cJSON_Delete(item);
    return found;
}

static int parse_json(ogs_sbi_message_t *message,
        char *content_type, char *json)
{
    int rv = OGS_OK;
    int service_name_id = OpenAPI_service_name_NULL;
    cJSON *item = NULL;

    ogs_assert(message);

    if (!json)
        return OGS_OK;

    if (!content_type) {
        ogs_error("No Content-type");
        return OGS_ERROR;
    }

    ogs_log_print(OGS_LOG_TRACE, "%s", json);
    item = cJSON_Parse(json);
    if (!item) {
        ogs_error("JSON parse error [%s]", json);
        return OGS_ERROR;
    }
    if (ogs_sbi_json_has_repeated_name(item)) {
        ogs_error("Repeated names in the JSON content");
        cJSON_Delete(item);
        return OGS_ERROR;
    }

    if (content_type &&
        !strncmp(content_type, OGS_SBI_CONTENT_PROBLEM_TYPE,
            strlen(OGS_SBI_CONTENT_PROBLEM_TYPE))) {
        message->ProblemDetails = OpenAPI_problem_details_parseFromJSON(item);
        /* The members accMbsServInfo and accMaxMbsBw of the ProblemDetails body are the acceptable service information,
         * and pcfFqdn and pcfIpEndPoints the existing PCF of a binding.
         * Basis: 3GPP TS 29.537 V19.4.0, clause 6.2.6.4.1. */
        {
            static const char *const names[] = { "accMbsServInfo", "accMaxMbsBw", "pcfFqdn", "pcfIpEndPoints" };
            size_t i;

            for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
                cJSON *member = cJSON_GetObjectItemCaseSensitive(item, names[i]);

                if (!member)
                    continue;
                if (!message->AcceptableMbsServInfo) {
                    message->AcceptableMbsServInfo = cJSON_CreateObject();
                    ogs_assert(message->AcceptableMbsServInfo);
                }
                cJSON_AddItemToObject(message->AcceptableMbsServInfo, names[i], cJSON_Duplicate(member, 1));
            }
        }
    } else if (content_type &&
                !strncmp(content_type, OGS_SBI_CONTENT_PATCH_TYPE,
                    strlen(OGS_SBI_CONTENT_PATCH_TYPE))) {
        if (item) {
            OpenAPI_patch_item_t *patch_item = NULL;
            cJSON *patchJSON = NULL;
            message->PatchItemList = OpenAPI_list_create();
            cJSON_ArrayForEach(patchJSON, item) {
                if (!cJSON_IsObject(patchJSON)) {
                    rv = OGS_ERROR;
                    ogs_error("Unknown JSON");
                    goto cleanup;
                }

                patch_item = OpenAPI_patch_item_parseFromJSON(patchJSON);
                if (!patch_item) {
                    rv = OGS_ERROR;
                    ogs_error("No PatchItem");
                    goto cleanup;
                }
                OpenAPI_list_add(message->PatchItemList, patch_item);
            }
        }
    } else {
        service_name_id = ogs_sbi_service_name_id_from_string(
                message->h.service.name);
        switch (service_name_id) {
        case OpenAPI_service_name_nnrf_nfm:

            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_NF_INSTANCES)
                if (message->h.resource.component[1]) {
                    if (message->res_status < 300) {
                        message->NFProfile =
                            OpenAPI_nf_profile_parseFromJSON(item);
                        if (!message->NFProfile) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else {
                        ogs_error("HTTP ERROR Status : %d", message->res_status);
                    }
                } else {
                    if (message->res_status < 300) {
                        message->links = ogs_sbi_links_parseFromJSON(item);
                        if (!message->links) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else {
                        ogs_error("HTTP ERROR Status : %d", message->res_status);
                    }
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS)
                if (message->res_status < 300) {
                    message->SubscriptionData =
                        OpenAPI_subscription_data_parseFromJSON(item);
                    if (!message->SubscriptionData) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_NF_STATUS_NOTIFY)
                if (message->res_status < 300) {
                    message->NotificationData =
                        OpenAPI_notification_data_parseFromJSON(item);
                    if (!message->NotificationData) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_nnrf_disc:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_NF_INSTANCES)
                if (message->res_status < 300) {
                    message->SearchResult =
                        OpenAPI_search_result_parseFromJSON(item);
                    if (!message->SearchResult) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_nausf_auth:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_UE_AUTHENTICATIONS)
                SWITCH(message->h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    if (message->res_status == 0) {
                        message->AuthenticationInfo =
                            OpenAPI_authentication_info_parseFromJSON(item);
                        if (!message->AuthenticationInfo) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status ==
                            OGS_SBI_HTTP_STATUS_CREATED) {
                        message->UeAuthenticationCtx =
                        OpenAPI_ue_authentication_ctx_parseFromJSON(item);
                        if (!message->UeAuthenticationCtx) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;
                CASE(OGS_SBI_HTTP_METHOD_PUT)
                    if (message->res_status == 0) {
                        message->ConfirmationData =
                            OpenAPI_confirmation_data_parseFromJSON(item);
                        if (!message->ConfirmationData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->ConfirmationDataResponse =
                            OpenAPI_confirmation_data_response_parseFromJSON(
                                    item);
                        if (!message->ConfirmationDataResponse) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;
                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown method [%s]", message->h.method);
                END
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_nudm_ueau:
            SWITCH(message->h.resource.component[1])
            CASE(OGS_SBI_RESOURCE_NAME_SECURITY_INFORMATION)
                SWITCH(message->h.resource.component[2])
                CASE(OGS_SBI_RESOURCE_NAME_GENERATE_AUTH_DATA)
                    if (message->res_status == 0) {
                        message->AuthenticationInfoRequest =
                        OpenAPI_authentication_info_request_parseFromJSON(
                                item);
                        if (!message->AuthenticationInfoRequest) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->AuthenticationInfoResult =
                        OpenAPI_authentication_info_result_parseFromJSON(
                                item);
                        if (!message->AuthenticationInfoResult) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;
                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown resource name [%s]",
                            message->h.resource.component[2]);
                END
                break;

            CASE(OGS_SBI_RESOURCE_NAME_AUTH_EVENTS)
                if (message->res_status < 300) {
                    message->AuthEvent = OpenAPI_auth_event_parseFromJSON(item);
                    if (!message->AuthEvent) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[1]);
            END
            break;

        case OpenAPI_service_name_nudm_uecm:
            SWITCH(message->h.resource.component[1])
            CASE(OGS_SBI_RESOURCE_NAME_REGISTRATIONS)
                SWITCH(message->h.resource.component[2])
                CASE(OGS_SBI_RESOURCE_NAME_AMF_3GPP_ACCESS)
                    SWITCH(message->h.method)
                    CASE(OGS_SBI_HTTP_METHOD_PUT)
                        if (message->res_status < 300) {
                            message->Amf3GppAccessRegistration =
                                OpenAPI_amf3_gpp_access_registration_parseFromJSON(
                                        item);
                            if (!message->Amf3GppAccessRegistration) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        } else {
                            ogs_error("HTTP ERROR Status : %d",
                                    message->res_status);
                        }
                        break;
                    CASE(OGS_SBI_HTTP_METHOD_PATCH)
                        if (message->res_status < 300) {
                            message->Amf3GppAccessRegistrationModification =
                                OpenAPI_amf3_gpp_access_registration_modification_parseFromJSON(
                                        item);
                            if (!message->Amf3GppAccessRegistrationModification) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        } else {
                            ogs_error("HTTP ERROR Status : %d",
                                    message->res_status);
                        }
                        break;
                    DEFAULT
                        rv = OGS_ERROR;
                        ogs_error("Unknown method [%s]", message->h.method);
                    END
                    break;

                CASE(OGS_SBI_RESOURCE_NAME_SMF_REGISTRATIONS)
                    if (message->res_status < 300) {
                        message->SmfRegistration =
                            OpenAPI_smf_registration_parseFromJSON(item);
                        if (!message->SmfRegistration) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else {
                        ogs_error("HTTP ERROR Status : %d",
                                message->res_status);
                    }
                    break;

                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown resource name [%s]",
                            message->h.resource.component[2]);
                END
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[1]);
            END
            break;

        case OpenAPI_service_name_nudm_sdm:
            SWITCH(message->h.resource.component[1])
            CASE(OGS_SBI_RESOURCE_NAME_NSSAI)
                if (message->res_status < 300) {
                    message->Nssai = OpenAPI_nssai_parseFromJSON(item);
                    if (!message->Nssai) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_AM_DATA)
                if (message->res_status < 300) {
                    message->AccessAndMobilitySubscriptionData =
                        OpenAPI_access_and_mobility_subscription_data_parseFromJSON(
                                item);
                    if (!message->AccessAndMobilitySubscriptionData) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_5MBS_DATA)
                if (message->res_status < 300) {
                    message->MbsSubscriptionData =
                        OpenAPI_mbs_subscription_data_parseFromJSON(item);
                    if (!message->MbsSubscriptionData) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_SMF_SELECT_DATA)
                if (message->res_status < 300) {
                    message->SmfSelectionSubscriptionData =
                        OpenAPI_smf_selection_subscription_data_parseFromJSON(
                                item);
                    if (!message->SmfSelectionSubscriptionData) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_UE_CONTEXT_IN_SMF_DATA)
                if (message->res_status < 300) {
                    message->UeContextInSmfData =
                        OpenAPI_ue_context_in_smf_data_parseFromJSON(item);
                    if (!message->UeContextInSmfData) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_SM_DATA)
                if (message->res_status < 300) {
                    if (item) {
                        OpenAPI_session_management_subscription_data_t
                            *smsub_item = NULL;
                        cJSON *smsubJSON = NULL;
                        message->SessionManagementSubscriptionDataList =
                            OpenAPI_list_create();
                        cJSON_ArrayForEach(smsubJSON, item) {
                            if (!cJSON_IsObject(smsubJSON)) {
                                rv = OGS_ERROR;
                                ogs_error("Unknown JSON");
                                goto cleanup;
                            }

                            smsub_item = OpenAPI_session_management_subscription_data_parseFromJSON(smsubJSON);
                            if (!smsub_item) {
                                rv = OGS_ERROR;
                                ogs_error("No smsub_item");
                                goto cleanup;
                            }
                            OpenAPI_list_add(message->SessionManagementSubscriptionDataList, smsub_item);
                        }
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_SDM_SUBSCRIPTIONS)
                if (message->res_status < 300) {
                    message->SDMSubscription =
                        OpenAPI_sdm_subscription_parseFromJSON(item);
                    if (!message->SDMSubscription) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[1]);
            END
            break;

        case OpenAPI_service_name_nudr_dr:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_SUBSCRIPTION_DATA)
                SWITCH(message->h.resource.component[2])
                CASE(OGS_SBI_RESOURCE_NAME_IDENTITY_DATA)
                    if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->IdentityData =
                            OpenAPI_identity_data_parseFromJSON(item);
                        if (!message->IdentityData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;
                CASE(OGS_SBI_RESOURCE_NAME_GROUP_IDENTIFIERS)
                    if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->GroupIdentifiers =
                            OpenAPI_group_identifiers_parseFromJSON(item);
                        if (!message->GroupIdentifiers) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;
                CASE(OGS_SBI_RESOURCE_NAME_AUTHENTICATION_DATA)
                    SWITCH(message->h.resource.component[3])
                    CASE(OGS_SBI_RESOURCE_NAME_AUTHENTICATION_SUBSCRIPTION)
                        if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                            message->AuthenticationSubscription =
                                OpenAPI_authentication_subscription_parseFromJSON(item);
                            if (!message->AuthenticationSubscription) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        }
                        break;
                    CASE(OGS_SBI_RESOURCE_NAME_AUTHENTICATION_STATUS)
                        if (message->res_status < 300) {
                            message->AuthEvent =
                                OpenAPI_auth_event_parseFromJSON(item);
                            if (!message->AuthEvent) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        } else {
                            ogs_error("HTTP ERROR Status : %d",
                                    message->res_status);
                        }
                        break;
                    DEFAULT
                        rv = OGS_ERROR;
                        ogs_error("Unknown resource name [%s]",
                                message->h.resource.component[3]);
                    END
                    break;

                CASE(OGS_SBI_RESOURCE_NAME_CONTEXT_DATA)
                    SWITCH(message->h.resource.component[3])
                    CASE(OGS_SBI_RESOURCE_NAME_AMF_3GPP_ACCESS)
                        if (message->res_status < 300) {
                            message->Amf3GppAccessRegistration =
                                OpenAPI_amf3_gpp_access_registration_parseFromJSON(
                                        item);
                            if (!message->Amf3GppAccessRegistration) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        } else {
                            ogs_error("HTTP ERROR Status : %d",
                                    message->res_status);
                        }
                        break;
                    CASE(OGS_SBI_RESOURCE_NAME_SMF_REGISTRATIONS)
                        if (message->res_status < 300) {
                            message->SmfRegistration =
                                OpenAPI_smf_registration_parseFromJSON(item);
                            if (!message->SmfRegistration) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        } else {
                            ogs_error("HTTP ERROR Status : %d",
                                    message->res_status);
                        }
                        break;
                    DEFAULT
                        rv = OGS_ERROR;
                        ogs_error("Unknown resource name [%s]",
                                message->h.resource.component[3]);
                    END
                    break;

                CASE(OGS_SBI_RESOURCE_NAME_MBS_GROUP_MEMBERSHIP)
                    /* the 5G MBS Group data (TS 29.505 clause 5.2.55): the UDR reads the body as it came */
                    break;

                DEFAULT
                    SWITCH(message->h.resource.component[3])
                    CASE(OGS_SBI_RESOURCE_NAME_PROVISIONED_DATA)
                        if (!message->h.resource.component[4]) {
                            if (message->res_status < 300) {
                                message->ProvisionedDataSets =
                                    OpenAPI_provisioned_data_sets_parseFromJSON(item);
                                if (!message->ProvisionedDataSets) {
                                    rv = OGS_ERROR;
                                    ogs_error("JSON parse error");
                                }
                            } else {
                                ogs_error("HTTP ERROR Status : %d",
                                        message->res_status);
                            }
                            break;
                        }
                        SWITCH(message->h.resource.component[4])
                        CASE(OGS_SBI_RESOURCE_NAME_AM_DATA)
                            if (message->res_status < 300) {
                                message->AccessAndMobilitySubscriptionData =
                                    OpenAPI_access_and_mobility_subscription_data_parseFromJSON(item);
                                if (!message->
                                        AccessAndMobilitySubscriptionData) {
                                    rv = OGS_ERROR;
                                    ogs_error("JSON parse error");
                                }
                            } else {
                                ogs_error("HTTP ERROR Status : %d",
                                        message->res_status);
                            }
                            break;

                        CASE(OGS_SBI_RESOURCE_NAME_5MBS_DATA)
                            if (message->res_status < 300) {
                                message->MbsSubscriptionData =
                                    OpenAPI_mbs_subscription_data_parseFromJSON(item);
                                if (!message->MbsSubscriptionData) {
                                    rv = OGS_ERROR;
                                    ogs_error("JSON parse error");
                                }
                            } else {
                                ogs_error("HTTP ERROR Status : %d",
                                        message->res_status);
                            }
                            break;

                        CASE(OGS_SBI_RESOURCE_NAME_SMF_SELECTION_SUBSCRIPTION_DATA)
                            if (message->res_status < 300) {
                                message->SmfSelectionSubscriptionData =
                                    OpenAPI_smf_selection_subscription_data_parseFromJSON(item);
                                if (!message->SmfSelectionSubscriptionData) {
                                    rv = OGS_ERROR;
                                    ogs_error("JSON parse error");
                                }
                            } else {
                                ogs_error("HTTP ERROR Status : %d",
                                        message->res_status);
                            }
                            break;

                        CASE(OGS_SBI_RESOURCE_NAME_UE_CONTEXT_IN_SMF_DATA)
                            if (message->res_status < 300) {
                                message->UeContextInSmfData =
                                    OpenAPI_ue_context_in_smf_data_parseFromJSON(
                                            item);
                                if (!message->UeContextInSmfData) {
                                    rv = OGS_ERROR;
                                    ogs_error("JSON parse error");
                                }
                            } else {
                                ogs_error("HTTP ERROR Status : %d",
                                        message->res_status);
                            }
                            break;

                        CASE(OGS_SBI_RESOURCE_NAME_SM_DATA)
                            if (message->res_status < 300) {
                                if (item) {
                                    OpenAPI_session_management_subscription_data_t *smsub_item = NULL;
                                    cJSON *smsubJSON = NULL;
                                    message->SessionManagementSubscriptionDataList = OpenAPI_list_create();
                                    cJSON_ArrayForEach(smsubJSON, item) {
                                        if (!cJSON_IsObject(smsubJSON)) {
                                            rv = OGS_ERROR;
                                            ogs_error("Unknown JSON");
                                            goto cleanup;
                                        }

                                        smsub_item = OpenAPI_session_management_subscription_data_parseFromJSON(smsubJSON);
                                        if (!smsub_item) {
                                            rv = OGS_ERROR;
                                            ogs_error("No smsub_item");
                                            goto cleanup;
                                        }
                                        OpenAPI_list_add(message->SessionManagementSubscriptionDataList, smsub_item);
                                    }
                                }
                            } else {
                                ogs_error("HTTP ERROR Status : %d",
                                        message->res_status);
                            }
                            break;

                        DEFAULT
                            rv = OGS_ERROR;
                            ogs_error("Unknown resource name [%s]",
                                    message->h.resource.component[4]);
                        END
                        break;

                    DEFAULT
                        rv = OGS_ERROR;
                        ogs_error("Unknown resource name [%s]",
                                message->h.resource.component[3]);
                    END
                END
                break;

            CASE(OGS_SBI_RESOURCE_NAME_APPLICATION_DATA)
                /* The IPTV Configurations (TS 29.519 V19.9.0 clauses 6.2.11 and 6.2.12): the array that answers the query,
                 * the IptvConfigData of a PUT and of the answers, and the merge patch of a PATCH. */
                SWITCH(message->h.resource.component[1])
                CASE(OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA)
                    if (!message->h.resource.component[2]) {
                        if (message->res_status == OGS_SBI_HTTP_STATUS_OK && item) {
                            OpenAPI_iptv_config_data_t *iptv_item = NULL;
                            cJSON *iptvJSON = NULL;

                            if (!cJSON_IsArray(item)) {
                                rv = OGS_ERROR;
                                ogs_error("Unknown JSON");
                                goto cleanup;
                            }
                            message->IptvConfigDataList = OpenAPI_list_create();
                            cJSON_ArrayForEach(iptvJSON, item) {
                                iptv_item = OpenAPI_iptv_config_data_parseFromJSON(iptvJSON);
                                if (!iptv_item) {
                                    rv = OGS_ERROR;
                                    ogs_error("JSON parse error");
                                    goto cleanup;
                                }
                                OpenAPI_list_add(message->IptvConfigDataList, iptv_item);
                            }
                        }
                    } else if (message->res_status == 0 && message->h.method &&
                            !strcmp(message->h.method, OGS_SBI_HTTP_METHOD_PATCH)) {
                        message->IptvConfigDataPatch =
                            OpenAPI_iptv_config_data_patch_parseFromJSON(item);
                        if (!message->IptvConfigDataPatch) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status < 300 && item) {
                        message->IptvConfigData =
                            OpenAPI_iptv_config_data_parseFromJSON(item);
                        if (!message->IptvConfigData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;

                CASE(OGS_SBI_RESOURCE_NAME_SUBS_TO_NOTIFY)
                    /* The subscriptions to notification of application data modification (TS 29.519 V19.9.0 clauses 6.2.13
                     * and 6.2.14): the ApplicationDataSubs of a POST or a PUT and of the answers, and the array that a
                     * query answers. */
                    if (!message->h.resource.component[2] && message->res_status == OGS_SBI_HTTP_STATUS_OK && item) {
                        OpenAPI_application_data_subs_t *subs_item = NULL;
                        cJSON *subsJSON = NULL;

                        if (!cJSON_IsArray(item)) {
                            rv = OGS_ERROR;
                            ogs_error("Unknown JSON");
                            goto cleanup;
                        }
                        message->ApplicationDataSubsList = OpenAPI_list_create();
                        cJSON_ArrayForEach(subsJSON, item) {
                            subs_item = OpenAPI_application_data_subs_parseFromJSON(subsJSON);
                            if (!subs_item) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                                goto cleanup;
                            }
                            OpenAPI_list_add(message->ApplicationDataSubsList, subs_item);
                        }
                    } else if (message->res_status < 300 && item) {
                        message->ApplicationDataSubs = OpenAPI_application_data_subs_parseFromJSON(item);
                        if (!message->ApplicationDataSubs) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;

                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown resource name [%s]",
                            message->h.resource.component[1]);
                END
                break;

            CASE(OGS_SBI_RESOURCE_NAME_POLICY_DATA)
                SWITCH(message->h.resource.component[1])
                CASE(OGS_SBI_RESOURCE_NAME_UES)
                    SWITCH(message->h.resource.component[3])
                    CASE(OGS_SBI_RESOURCE_NAME_AM_DATA)
                        if (message->res_status < 300) {
                            message->AmPolicyData =
                                OpenAPI_am_policy_data_parseFromJSON(item);
                            if (!message->AmPolicyData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        } else {
                            ogs_error("HTTP ERROR Status : %d",
                                    message->res_status);
                        }
                        break;

                    CASE(OGS_SBI_RESOURCE_NAME_SM_DATA)
                        if (message->res_status < 300) {
                            message->SmPolicyData =
                                OpenAPI_sm_policy_data_parseFromJSON(item);
                            if (!message->SmPolicyData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        } else {
                            ogs_error("HTTP ERROR Status : %d",
                                    message->res_status);
                        }
                        break;

                    DEFAULT
                        rv = OGS_ERROR;
                        ogs_error("Unknown resource name [%s]",
                                message->h.resource.component[3]);
                    END
                    break;

                CASE(OGS_SBI_RESOURCE_NAME_MBS_SESSION_POL_DATA)
                    /* The answer to the retrieval of the MBS Session Policy Control Data.
                     * Basis: 3GPP TS 29.519 V19.9.0, clause 5.2.16.3.1. */
                    if (message->res_status < 300) {
                        message->MbsSessPolCtrlData =
                            OpenAPI_mbs_sess_pol_ctrl_data_parseFromJSON(item);
                        if (!message->MbsSessPolCtrlData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;

                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown resource name [%s]",
                            message->h.resource.component[1]);
                END
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_nsmf_pdusession:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_SM_CONTEXTS)
                SWITCH(message->h.resource.component[2])
                CASE(OGS_SBI_RESOURCE_NAME_MODIFY)
                    if (message->res_status == 0) {
                        message->SmContextUpdateData =
                            OpenAPI_sm_context_update_data_parseFromJSON(item);
                        if (!message->SmContextUpdateData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->SmContextUpdatedData =
                            OpenAPI_sm_context_updated_data_parseFromJSON(item);
                        if (!message->SmContextUpdatedData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status ==
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_FORBIDDEN ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_NOT_FOUND ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT) {
                        message->SmContextUpdateError =
                            OpenAPI_sm_context_update_error_parseFromJSON(item);
                        if (!message->SmContextUpdateError) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;
                CASE(OGS_SBI_RESOURCE_NAME_RELEASE)
                    if (message->res_status == 0) {
                        message->SmContextReleaseData =
                            OpenAPI_sm_context_release_data_parseFromJSON(item);
                        if (!message->SmContextReleaseData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status ==
                            OGS_SBI_HTTP_STATUS_NO_CONTENT) {
                    } else if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->SmContextReleasedData =
                            OpenAPI_sm_context_released_data_parseFromJSON(
                                    item);
                        if (!message->SmContextReleasedData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;
                DEFAULT
                    if (message->res_status == 0) {
                        message->SmContextCreateData =
                            OpenAPI_sm_context_create_data_parseFromJSON(item);
                        if (!message->SmContextCreateData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status ==
                            OGS_SBI_HTTP_STATUS_CREATED) {
                        message->SmContextCreatedData =
                            OpenAPI_sm_context_created_data_parseFromJSON(item);
                        if (!message->SmContextCreatedData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status ==
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_FORBIDDEN ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_NOT_FOUND ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT) {
                        message->SmContextCreateError =
                            OpenAPI_sm_context_create_error_parseFromJSON(item);
                        if (!message->SmContextCreateError) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                END
                break;

            CASE(OGS_SBI_RESOURCE_NAME_PDU_SESSIONS)
                SWITCH(message->h.resource.component[2])
                CASE(OGS_SBI_RESOURCE_NAME_MODIFY)
                    if (message->res_status == 0) {
                        message->HsmfUpdateData =
                            OpenAPI_hsmf_update_data_parseFromJSON(item);
                        if (!message->HsmfUpdateData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->HsmfUpdatedData =
                            OpenAPI_hsmf_updated_data_parseFromJSON(item);
                        if (!message->HsmfUpdatedData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status ==
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_FORBIDDEN ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_NOT_FOUND ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT) {
                        message->HsmfUpdateError =
                            OpenAPI_hsmf_update_error_parseFromJSON(item);
                        if (!message->HsmfUpdateError) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;
                CASE(OGS_SBI_RESOURCE_NAME_RELEASE)
                    if (message->res_status == 0) {
                        message->ReleaseData =
                            OpenAPI_release_data_parseFromJSON(item);
                        if (!message->ReleaseData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status ==
                            OGS_SBI_HTTP_STATUS_NO_CONTENT) {
                    } else if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->ReleasedData =
                            OpenAPI_released_data_parseFromJSON(item);
                        if (!message->ReleasedData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;
                DEFAULT
                    if (message->res_status == 0) {
                        message->PduSessionCreateData =
                            OpenAPI_pdu_session_create_data_parseFromJSON(item);
                        if (!message->PduSessionCreateData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status ==
                            OGS_SBI_HTTP_STATUS_CREATED) {
                        message->PduSessionCreatedData =
                            OpenAPI_pdu_session_created_data_parseFromJSON(
                                    item);
                        if (!message->PduSessionCreatedData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status ==
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_FORBIDDEN ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_NOT_FOUND ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT) {
                        message->PduSessionCreateError =
                            OpenAPI_pdu_session_create_error_parseFromJSON(
                                    item);
                        if (!message->PduSessionCreateError) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                END
                break;
            CASE(OGS_SBI_RESOURCE_NAME_VSMF_PDU_SESSIONS)
                SWITCH(message->h.resource.component[2])
                CASE(OGS_SBI_RESOURCE_NAME_MODIFY)
                    if (message->res_status == 0) {
                        message->VsmfUpdateData =
                            OpenAPI_vsmf_update_data_parseFromJSON(item);
                        if (!message->VsmfUpdateData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->VsmfUpdatedData =
                            OpenAPI_vsmf_updated_data_parseFromJSON(item);
                        if (!message->VsmfUpdatedData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status ==
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_FORBIDDEN ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_NOT_FOUND ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT) {
                        message->VsmfUpdateError =
                            OpenAPI_vsmf_update_error_parseFromJSON(item);
                        if (!message->VsmfUpdateError) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;
                DEFAULT
                    if (message->res_status < 300) {
                        message->StatusNotification =
                            OpenAPI_status_notification_parseFromJSON(item);
                        if (!message->StatusNotification) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else {
                        ogs_error("HTTP ERROR Status : %d",
                                message->res_status);
                    }
                END
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_namf_comm:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_UE_CONTEXTS)
                SWITCH(message->h.resource.component[2])
                CASE(OGS_SBI_RESOURCE_NAME_N1_N2_MESSAGES)
                    if (message->res_status == 0) {
                        message->N1N2MessageTransferReqData =
                            OpenAPI_n1_n2_message_transfer_req_data_parseFromJSON(item);
                        if (!message->N1N2MessageTransferReqData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status ==
                                OGS_SBI_HTTP_STATUS_OK ||
                                message->res_status ==
                                    OGS_SBI_HTTP_STATUS_ACCEPTED) {
                        message->N1N2MessageTransferRspData =
                            OpenAPI_n1_n2_message_transfer_rsp_data_parseFromJSON(item);
                        if (!message->N1N2MessageTransferRspData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;

                CASE(OGS_SBI_RESOURCE_NAME_TRANSFER)
                    if (message->res_status == 0) {
                        message->UeContextTransferReqData =
                            OpenAPI_ue_context_transfer_req_data_parseFromJSON(item);
                        if (!message->UeContextTransferReqData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->UeContextTransferRspData =
                            OpenAPI_ue_context_transfer_rsp_data_parseFromJSON(item);
                        if (!message->UeContextTransferRspData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else {
                        ogs_error("HTTP ERROR Status : %d",
                            message->res_status);
                    }
                    break;

                CASE(OGS_SBI_RESOURCE_NAME_TRANSFER_UPDATE)
                    if (message->res_status == 0) {
                        message->UeRegStatusUpdateReqData =
                            OpenAPI_ue_reg_status_update_req_data_parseFromJSON(item);
                        if (!message->UeRegStatusUpdateReqData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->UeRegStatusUpdateRspData =
                            OpenAPI_ue_reg_status_update_rsp_data_parseFromJSON(item);
                        if (!message->UeRegStatusUpdateRspData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else {
                        ogs_error("HTTP ERROR Status : %d",
                            message->res_status);
                    }
                    break;

                DEFAULT
                    if (!message->h.resource.component[2]) {
                        /* The individual ueContext: CreateUEContext puts the UE context to the target AMF.
                         * Basis: 3GPP TS 29.518 V19.8.0, clause 6.1.3.2.3.1. */
                        if (message->res_status == 0) {
                            message->UeContextCreateData =
                                OpenAPI_ue_context_create_data_parseFromJSON(item);
                            if (!message->UeContextCreateData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        } else if (message->res_status ==
                                OGS_SBI_HTTP_STATUS_CREATED) {
                            message->UeContextCreatedData =
                                OpenAPI_ue_context_created_data_parseFromJSON(item);
                            if (!message->UeContextCreatedData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        } else if (message->res_status ==
                                OGS_SBI_HTTP_STATUS_FORBIDDEN) {
                            message->UeContextCreateError =
                                OpenAPI_ue_context_create_error_parseFromJSON(item);
                            if (!message->UeContextCreateError) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        }
                        break;
                    }
                    rv = OGS_ERROR;
                    ogs_error("Unknown resource name [%s]",
                            message->h.resource.component[2]);
                END
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;
        case OpenAPI_service_name_npcf_am_policy_control:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_POLICIES)
                if (message->res_status == 0) {
                    message->PolicyAssociationRequest =
                        OpenAPI_policy_association_request_parseFromJSON(item);
                    if (!message->PolicyAssociationRequest) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else if (message->res_status ==
                        OGS_SBI_HTTP_STATUS_CREATED) {
                    message->PolicyAssociation =
                        OpenAPI_policy_association_parseFromJSON(item);
                    if (!message->PolicyAssociation) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                }
                break;
            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_npcf_smpolicycontrol:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_SM_POLICIES)
                if (!message->h.resource.component[1]) {
                    if (message->res_status == 0) {
                        message->SmPolicyContextData =
                            OpenAPI_sm_policy_context_data_parseFromJSON(item);
                        if (!message->SmPolicyContextData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status ==
                            OGS_SBI_HTTP_STATUS_CREATED) {
                        message->SmPolicyDecision =
                            OpenAPI_sm_policy_decision_parseFromJSON(item);
                        if (!message->SmPolicyDecision) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                } else {
                    SWITCH(message->h.resource.component[2])
                    CASE(OGS_SBI_RESOURCE_NAME_UPDATE)
                        /* TS 29.512 clause 5.2.2.3.2: the SMF's request carries SmPolicyUpdateContextData, the 200 answer SmPolicyDecision */
                        if (message->res_status == 0) {
                            message->SmPolicyUpdateContextData =
                                OpenAPI_sm_policy_update_context_data_parseFromJSON(
                                        item);
                            if (!message->SmPolicyUpdateContextData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        } else if (message->res_status ==
                                OGS_SBI_HTTP_STATUS_OK) {
                            message->SmPolicyDecision =
                                OpenAPI_sm_policy_decision_parseFromJSON(item);
                            if (!message->SmPolicyDecision) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        }
                        break;
                    CASE(OGS_SBI_RESOURCE_NAME_DELETE)
                        if (message->res_status == 0) {
                            message->SmPolicyDeleteData =
                                OpenAPI_sm_policy_delete_data_parseFromJSON(
                                        item);
                            if (!message->SmPolicyDeleteData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        }
                        break;
                    DEFAULT
                        rv = OGS_ERROR;
                        ogs_error("Unknown resource name [%s]",
                                message->h.resource.component[2]);
                    END
                }
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_nnssf_nsselection:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_NETWORK_SLICE_INFORMATION)
                if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                    message->AuthorizedNetworkSliceInfo =
                        OpenAPI_authorized_network_slice_info_parseFromJSON(
                                item);
                    if (!message->AuthorizedNetworkSliceInfo) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                }
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_nbsf_management:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_PCF_BINDINGS)
                if (message->h.resource.component[1]) {
                    if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->PcfBinding =
                            OpenAPI_pcf_binding_parseFromJSON(item);
                        if (!message->PcfBinding) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status == 0 &&
                            message->h.method &&
                            !strcmp(message->h.method,
                                OGS_SBI_HTTP_METHOD_PATCH)) {
                        /* the request of an update of a binding (TS 29.521 clause 5.3.3.3.2) */
                        message->PcfBindingPatch =
                            OpenAPI_pcf_binding_patch_parseFromJSON(item);
                        if (!message->PcfBindingPatch) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;
                } else {
                    SWITCH(message->h.method)
                    CASE(OGS_SBI_HTTP_METHOD_POST)
                        if (message->res_status == 0 ||
                            message->res_status ==
                                OGS_SBI_HTTP_STATUS_CREATED) {
                            message->PcfBinding =
                                OpenAPI_pcf_binding_parseFromJSON(item);
                            if (!message->PcfBinding) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        }
                        break;

                    CASE(OGS_SBI_HTTP_METHOD_GET)
                        if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                            message->PcfBinding =
                                OpenAPI_pcf_binding_parseFromJSON(item);
                            if (!message->PcfBinding) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        }
                        break;
                    DEFAULT
                        rv = OGS_ERROR;
                        ogs_error("Unknown method [%s]", message->h.method);
                    END
                    break;
                }

            CASE(OGS_SBI_RESOURCE_NAME_PCF_MBS_BINDINGS)
                /* The bodies of the resources are PcfMbsBinding, PcfMbsBindingPatch and the array of a discovery.
                 * Basis: 3GPP TS 29.521 V19.7.0, clause 5.3.9.3.1. */
                if (message->h.resource.component[1]) {
                    if (message->res_status == 0 && message->h.method &&
                            !strcmp(message->h.method, OGS_SBI_HTTP_METHOD_PATCH)) {
                        message->PcfMbsBindingPatch =
                            OpenAPI_pcf_mbs_binding_patch_parseFromJSON(item);
                        if (!message->PcfMbsBindingPatch) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->PcfMbsBinding =
                            OpenAPI_pcf_mbs_binding_parseFromJSON(item);
                        if (!message->PcfMbsBinding) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                } else if (message->h.method &&
                        !strcmp(message->h.method, OGS_SBI_HTTP_METHOD_GET)) {
                    if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        cJSON *element = NULL;

                        message->PcfMbsBindingList = OpenAPI_list_create();
                        ogs_assert(message->PcfMbsBindingList);
                        cJSON_ArrayForEach(element, item) {
                            OpenAPI_pcf_mbs_binding_t *binding =
                                OpenAPI_pcf_mbs_binding_parseFromJSON(element);

                            if (!binding) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                                break;
                            }
                            OpenAPI_list_add(message->PcfMbsBindingList, binding);
                        }
                    }
                } else if ((message->res_status == 0 && message->h.method &&
                        !strcmp(message->h.method, OGS_SBI_HTTP_METHOD_POST)) ||
                        message->res_status == OGS_SBI_HTTP_STATUS_CREATED) {
                    /* Only the POST request of the collection has the PcfMbsBinding as its body; the other methods are
                     * not supported by the collection and are rejected with 405 Method Not Allowed by the BSF.
                     * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
                    message->PcfMbsBinding =
                        OpenAPI_pcf_mbs_binding_parseFromJSON(item);
                    if (!message->PcfMbsBinding) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                }
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_npcf_bdtpolicycontrol:
            /* TS 29.554 clause 5.3: the bodies (BdtReqData, BdtPolicy, PatchBdtPolicy, Notification) are read as JSON by the PCF and its consumer */
            break;

        case OpenAPI_service_name_npcf_policyauthorization:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_APP_SESSIONS)
                if (message->h.resource.component[1]) {
                    if (message->h.resource.component[2]) {
                        SWITCH(message->h.resource.component[2])
                        CASE(OGS_SBI_RESOURCE_NAME_DELETE)
                            /* Nothing */
                            break;
                        CASE(OGS_SBI_RESOURCE_NAME_EVENTS_SUBSCRIPTION)
                            /* TS 29.514 clause 5.3.4: the body is an EventsSubscReqData; the PCF reads it as JSON */
                            break;
                        CASE(OGS_SBI_RESOURCE_NAME_NOTIFY)
                            /* TS 29.514 clause 4.2.5.2: the PCF's request carries EventsNotification; the NF service consumer reads it as JSON */
                            break;
                        CASE(OGS_SBI_RESOURCE_NAME_TERMINATE)
                            /* TS 29.514 clause 4.2.5.3: the PCF's request carries TerminationInfo */
                            message->TerminationInfo =
                                OpenAPI_termination_info_parseFromJSON(item);
                            if (!message->TerminationInfo) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                            break;
                        DEFAULT
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        END
                    } else {
                        SWITCH(message->h.method)
                        CASE(OGS_SBI_HTTP_METHOD_GET)
                            /* TS 29.514 clause 5.3.3.3.1: the 200 carries the AppSessionContext */
                            if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                                message->AppSessionContext =
                                    OpenAPI_app_session_context_parseFromJSON(item);
                                if (!message->AppSessionContext) {
                                    rv = OGS_ERROR;
                                    ogs_error("JSON parse error");
                                }
                            } else {
                                ogs_error("HTTP ERROR Status : %d",
                                        message->res_status);
                            }
                            break;
                        CASE(OGS_SBI_HTTP_METHOD_PATCH)
                            if (message->res_status == 0) {
                                /* the request carries AppSessionContextUpdateDataPatch */
                                message->AppSessionContextUpdateDataPatch =
                                    OpenAPI_app_session_context_update_data_patch_parseFromJSON(item);
                                if (!message->AppSessionContextUpdateDataPatch) {
                                    rv = OGS_ERROR;
                                    ogs_error("JSON parse error");
                                }
                            } else if (message->res_status < 300) {
                                /* TS 29.514 table 5.3.3.3.2-3: the 200 carries the AppSessionContext */
                                message->AppSessionContext =
                                    OpenAPI_app_session_context_parseFromJSON(item);
                                if (!message->AppSessionContext) {
                                    rv = OGS_ERROR;
                                    ogs_error("JSON parse error");
                                }
                            } else {
                                ogs_error("HTTP ERROR Status : %d",
                                        message->res_status);
                            }
                            break;
                        DEFAULT
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        END
                    }
                } else {
                    SWITCH(message->h.method)
                    CASE(OGS_SBI_HTTP_METHOD_POST)
                        if (message->res_status == 0 ||
                            message->res_status ==
                                OGS_SBI_HTTP_STATUS_CREATED) {
                            message->AppSessionContext =
                                OpenAPI_app_session_context_parseFromJSON(item);
                            if (!message->AppSessionContext) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        }
                        break;
                    DEFAULT
                        rv = OGS_ERROR;
                        ogs_error("Unknown method [%s]", message->h.method);
                    END
                }
                break;
            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OGS_SBI_SERVICE_NAME_ID_N32C_HANDSHAKE:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_EXCHANGE_CAPABILITY)
                SWITCH(message->h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    if (message->res_status == 0) {
                        message->SecNegotiateReqData =
                            OpenAPI_sec_negotiate_req_data_parseFromJSON(item);
                        if (!message->SecNegotiateReqData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->SecNegotiateRspData =
                            OpenAPI_sec_negotiate_rsp_data_parseFromJSON(item);
                        if (!message->SecNegotiateRspData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;
                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown method [%s]", message->h.method);
                END
                break;
            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OGS_SBI_SERVICE_NAME_ID_NAMF_CALLBACK:
            SWITCH(message->h.resource.component[1])
            CASE(OGS_SBI_RESOURCE_NAME_SM_CONTEXT_STATUS)
                if (message->res_status < 300) {
                    message->SmContextStatusNotification =
                        OpenAPI_sm_context_status_notification_parseFromJSON(
                                item);
                    if (!message->SmContextStatusNotification) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_DEREG_NOTIFY)
                if (message->res_status < 300) {
                    message->DeregistrationData =
                        OpenAPI_deregistration_data_parseFromJSON(item);
                    if (!message->DeregistrationData) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_N1_MESSAGE_NOTIFY)
                if (message->res_status < 300) {
                    message->N1MessageNotification =
                        OpenAPI_n1_message_notification_parseFromJSON(item);
                    if (!message->N1MessageNotification) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_SDMSUBSCRIPTION_NOTIFY)
                if (message->res_status < 300) {
                    message->ModificationNotification =
                        OpenAPI_modification_notification_parseFromJSON(item);
                    if (!message->ModificationNotification) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[1]);
            END
            break;

        case OGS_SBI_SERVICE_NAME_ID_NSMF_CALLBACK:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_MBS_CONTEXT_STATUS_NOTIFY)
                /* The ContextStatusNotify request that the MB-SMF sends to the notification URI of the SMF (the consumer of the
                 * context of a multicast MBS session); its response, "204 No Content", has no body to parse.
                 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.11.1. */
                if (message->res_status == 0) {
                    mbs_gbr_flow_info_uplink(item, true);
                    message->ContextStatusNotifyReqData =
                        OpenAPI_context_status_notify_req_data_parseFromJSON(item);
                    if (!message->ContextStatusNotifyReqData) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_N1_N2_FAILURE_NOTIFY)
                if (message->res_status < 300) {
                    message->N1N2MsgTxfrFailureNotification =
                        OpenAPI_n1_n2_msg_txfr_failure_notification_parseFromJSON(
                                item);
                    if (!message->N1N2MsgTxfrFailureNotification) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_SM_POLICY_NOTIFY)
                SWITCH(message->h.resource.component[2])
                CASE(OGS_SBI_RESOURCE_NAME_UPDATE)
                    if (message->res_status < 300) {
                        message->SmPolicyNotification =
                            OpenAPI_sm_policy_notification_parseFromJSON(item);
                        if (!message->SmPolicyNotification) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else {
                        ogs_error("HTTP ERROR Status : %d",
                                message->res_status);
                    }
                    break;
                CASE(OGS_SBI_RESOURCE_NAME_TERMINATE)
                    if (message->res_status < 300) {
                        message->TerminationNotification =
                            OpenAPI_termination_notification_parseFromJSON(item);
                        if (!message->TerminationNotification) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else {
                        ogs_error("HTTP ERROR Status : %d",
                                message->res_status);
                    }
                    break;

                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown resource name [%s]",
                            message->h.resource.component[2]);
                END
                break;

            CASE(OGS_SBI_RESOURCE_NAME_SDMSUBSCRIPTION_NOTIFY)
                if (message->res_status < 300) {
                    message->ModificationNotification =
                        OpenAPI_modification_notification_parseFromJSON(item);
                    if (!message->ModificationNotification) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else {
                    ogs_error("HTTP ERROR Status : %d", message->res_status);
                }
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_nmbsmf_tmgi:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_TMGI)
                SWITCH(message->h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    if (message->res_status == 0) {
                        /* client request */
                        message->TmgiAllocate =
                            OpenAPI_tmgi_allocate_parseFromJSON(item);
                        if (!message->TmgiAllocate) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else {
                        /* server response */
                        message->TmgiAllocated =
                            OpenAPI_tmgi_allocated_parseFromJSON(item);
                        if (!message->TmgiAllocated) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;

                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown method [%s]", message->h.method);
                END
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_nmbsmf_mbssession:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_MBS_SESSIONS)
                /* POST /mbs-sessions/contexts/update (ContextUpdate) is a distinct sub-resource of /mbs-sessions, not the
                 * bare collection Create uses: component[1] tells them apart before the method-level switch below. Its
                 * models carry their own names (see the Nmbsmf_MBSSession YAML), not those of Namf_MBSBroadcast. */
                if (message->h.resource.component[1] &&
                        !strcmp(message->h.resource.component[1],
                            OGS_SBI_RESOURCE_NAME_CONTEXTS) &&
                        message->h.resource.component[2] &&
                        !strcmp(message->h.resource.component[2],
                            OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS)) {
                    /* The subscriptions to the events of a multicast MBS session context (TS 29.532 V19.3.0 cl.
                     * 6.2.3.6 and 6.2.3.7): POST /mbs-sessions/contexts/subscriptions (ContextStatusSubscribeReqData,
                     * the 201 answer ContextStatusSubscribeRspData) and PATCH
                     * /mbs-sessions/contexts/subscriptions/{subscriptionId} (the patch is parsed above, the 200 answer
                     * is the ContextStatusSubscription). */
                    if (!strcmp(message->h.method, OGS_SBI_HTTP_METHOD_POST)) {
                        if (message->res_status == 0) {
                            message->ContextStatusSubscribeReqData =
                                OpenAPI_context_status_subscribe_req_data_parseFromJSON(item);
                            if (!message->ContextStatusSubscribeReqData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        } else if (message->res_status ==
                                OGS_SBI_HTTP_STATUS_CREATED) {
                            message->ContextStatusSubscribeRspData =
                                OpenAPI_context_status_subscribe_rsp_data_parseFromJSON(item);
                            if (!message->ContextStatusSubscribeRspData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        }
                    } else if (!strcmp(message->h.method,
                                OGS_SBI_HTTP_METHOD_PATCH)) {
                        if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                            message->ContextStatusSubscription =
                                OpenAPI_context_status_subscription_parseFromJSON(item);
                            if (!message->ContextStatusSubscription) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        }
                    }
                    break;
                }

                if (message->h.resource.component[1] &&
                        !strcmp(message->h.resource.component[1],
                            OGS_SBI_RESOURCE_NAME_CONTEXTS)) {
                    if (!strcmp(message->h.method, OGS_SBI_HTTP_METHOD_POST)) {
                        if (message->res_status == 0) {
                            message->NmbsmfContextUpdateReqData =
                                OpenAPI_nmbsmf_context_update_req_data_parseFromJSON(item);
                            if (!message->NmbsmfContextUpdateReqData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        } else {
                            message->NmbsmfContextUpdateRspData =
                                OpenAPI_nmbsmf_context_update_rsp_data_parseFromJSON(item);
                            if (!message->NmbsmfContextUpdateRspData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        }
                    } else {
                        rv = OGS_ERROR;
                        ogs_error("Unknown method [%s]", message->h.method);
                    }
                    break;
                }

                /* The subscriptions of the StatusSubscribe service operation (TS 29.532 V18.6.0 cl. 6.2.3.4 and
                 * 6.2.3.5): POST /mbs-sessions/subscriptions (StatusSubscribeReqData, the 201 answer
                 * StatusSubscribeRspData) and PATCH /mbs-sessions/subscriptions/{subscriptionId} (the patch is
                 * parsed above, the 200 answer is the MbsSessionSubscription). */
                if (message->h.resource.component[1] &&
                        !strcmp(message->h.resource.component[1],
                            OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS)) {
                    if (!strcmp(message->h.method, OGS_SBI_HTTP_METHOD_POST)) {
                        if (message->res_status == 0) {
                            message->StatusSubscribeReqData =
                                OpenAPI_status_subscribe_req_data_parseFromJSON(item);
                            if (!message->StatusSubscribeReqData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        } else if (message->res_status ==
                                OGS_SBI_HTTP_STATUS_CREATED) {
                            message->StatusSubscribeRspData =
                                OpenAPI_status_subscribe_rsp_data_parseFromJSON(item);
                            if (!message->StatusSubscribeRspData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        }
                    } else if (!strcmp(message->h.method,
                                OGS_SBI_HTTP_METHOD_PATCH)) {
                        if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                            message->MbsSessionSubscription =
                                OpenAPI_mbs_session_subscription_parseFromJSON(item);
                            if (!message->MbsSessionSubscription) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        }
                    }
                    break;
                }

                SWITCH(message->h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    if (message->res_status == 0) {
                        message->CreateReqData =
                            OpenAPI_create_req_data_parseFromJSON(item);
                        if (!message->CreateReqData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else {
			message->CreateRspData =
                            OpenAPI_create_rsp_data_parseFromJSON(item);
                        if (!message->CreateRspData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;

                CASE(OGS_SBI_HTTP_METHOD_PATCH)
                    /* PATCH request bodies use the generic "application/json-patch+json"
                     * content-type, parsed into message->PatchItemList above, before this
                     * per-service SWITCH is ever reached (see the content_type check near the top
                     * of this function) -- a PATCH message only reaches here for its response
                     * body, e.g. the 200 OK UpdateRspData of TS 29.532 V18.6.0 clause 5.3.2.3.1 step 2b. */
                    message->UpdateRspData =
                        OpenAPI_update_rsp_data_parseFromJSON(item);
                    if (!message->UpdateRspData) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                    break;

                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown method [%s]", message->h.method);
                END
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_namf_mbs_bc:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_MBS_CONTEXTS)
                SWITCH(message->h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                                        // component[1], the path segment carrying mbsContextRef, distinguishes a POST on the
                                        // individual resource (/mbs-contexts/{mbsContextRef}, Namf_MBSBroadcast_ContextUpdate,
                                        // TS 29.518 cl.5.6.2.3) from a POST on the collection (ContextCreate).  The method
                                        // alone does not.
                    if (message->h.resource.component[1]) {
                        if (message->res_status == 0) {
                            message->ContextUpdateReqData =
                                OpenAPI_context_update_req_data_parseFromJSON(item);
                            if (!message->ContextUpdateReqData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        } else if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                            message->ContextUpdateRspData =
                                OpenAPI_context_update_rsp_data_parseFromJSON(item);
                            if (!message->ContextUpdateRspData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        }
                        // 204 No Content carries no body to parse.
                    } else if (message->res_status == 0) {
                        message->ContextCreateReqData =
                            OpenAPI_context_create_req_data_parseFromJSON(item);
                        if (!message->ContextCreateReqData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status ==
                            OGS_SBI_HTTP_STATUS_CREATED) {
                        message->ContextCreateRspData =
                            OpenAPI_context_create_rsp_data_parseFromJSON(item);
                        if (!message->ContextCreateRspData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;

                CASE(OGS_SBI_HTTP_METHOD_PUT)
                    /* The copy of a context that an AMF keeps for another AMF of its AMF set (src/amf/namf-mbs-set.c,
                     * implementation specific): the AMF reads its body itself. */
                    break;

                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown method [%s]", message->h.method);
                END
                break;

            CASE(OGS_SBI_RESOURCE_NAME_MBS_CONTEXT_STATUS_NOTIFY)
                SWITCH(message->h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    /* The notification of TS 29.518 V18.14.0 cl. 5.6.2.5 (ContextStatusNotify), sent by the AMF to
                     * the notifyUri of the MB-SMF; a response carries no body to parse here. */
                    if (message->res_status == 0) {
                        message->ContextStatusNotification =
                            OpenAPI_context_status_notification_parseFromJSON(item);
                        if (!message->ContextStatusNotification) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    /* "200 OK" with the ContextStatusNotificationResponse of TS 29.518 V18.14.0 cl. 5.6.2.5 step 2a,
                     * when the notification carried a Broadcast Session Transport Request Transfer. */
                    else if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->ContextStatusNotificationResponse =
                            OpenAPI_context_status_notification_response_parseFromJSON(item);
                        if (!message->ContextStatusNotificationResponse) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;

                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown method [%s]", message->h.method);
                END
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_npcf_mbspolicycontrol:
            /* TS 29.537 clause 6.1.3: POST /mbs-policies (Create), POST /mbs-policies/{mbsPolicyId}/update (Update),
             * GET and DELETE /mbs-policies/{mbsPolicyId}. A body of an error response is a problem details, parsed above. */
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_MBS_POLICIES)
                if (!message->h.resource.component[1]) {
                    if (message->res_status == 0) {
                        message->MbsPolicyCtxtData =
                            OpenAPI_mbs_policy_ctxt_data_parseFromJSON(item);
                        if (!message->MbsPolicyCtxtData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status ==
                            OGS_SBI_HTTP_STATUS_CREATED) {
                        message->MbsPolicyData =
                            OpenAPI_mbs_policy_data_parseFromJSON(item);
                        if (!message->MbsPolicyData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                } else if (!message->h.resource.component[2]) {
                    /* The 200 of the GET carries MbsPolicyData; the 204 of the DELETE has no body.
                     * Basis: 3GPP TS 29.537 V19.4.0, clause 6.1.3.3.3.1. */
                    if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->MbsPolicyData =
                            OpenAPI_mbs_policy_data_parseFromJSON(item);
                        if (!message->MbsPolicyData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                } else if (message->h.resource.component[2] &&
                        !strcmp(message->h.resource.component[2],
                            OGS_SBI_RESOURCE_NAME_UPDATE)) {
                    if (message->res_status == 0) {
                        message->MbsPolicyCtxtDataUpdate =
                            OpenAPI_mbs_policy_ctxt_data_update_parseFromJSON(
                                    item);
                        if (!message->MbsPolicyCtxtDataUpdate) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status ==
                            OGS_SBI_HTTP_STATUS_OK) {
                        message->MbsPolicyData =
                            OpenAPI_mbs_policy_data_parseFromJSON(item);
                        if (!message->MbsPolicyData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                }
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_npcf_mbspolicyauth:
            /* The MbsAppSessionCtxt of a Create request and of a 201, 200 answer, and the MbsAppSessionCtxtPatch of a
             * Modify request; a body of an error response is a problem details, parsed above.
             * Basis: 3GPP TS 29.537 V19.4.0, clause 6.2.3.2.3.1. */
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_CONTEXTS)
                if (message->res_status == 0 && message->h.method &&
                        !strcmp(message->h.method, OGS_SBI_HTTP_METHOD_PATCH)) {
                    message->MbsAppSessionCtxtPatch =
                        OpenAPI_mbs_app_session_ctxt_patch_parseFromJSON(item);
                    if (!message->MbsAppSessionCtxtPatch) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else if (message->res_status == 0 ||
                        message->res_status == OGS_SBI_HTTP_STATUS_CREATED ||
                        message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                    message->MbsAppSessionCtxt =
                        OpenAPI_mbs_app_session_ctxt_parseFromJSON(item);
                    if (!message->MbsAppSessionCtxt) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                }
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_namf_mt:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_UE_CONTEXTS)
                /* The EnableGroupReachability custom operation, whose URI puts the operation name in
                 * the second path component: TS 29.518 V18.14.0 table 6.3.3.4.4.1-1 gives
                 * "/ue-contexts/enable-group-reachability". Only that operation is decoded here;
                 * this service's other operations act on an individual ueContext, whose own
                 * identifier occupies that same component, so they are left to fall through. */
                if (message->h.resource.component[1] &&
                    !strcmp(message->h.resource.component[1],
                            OGS_SBI_RESOURCE_NAME_ENABLE_GROUP_REACHABILITY)) {
                    SWITCH(message->h.method)
                    CASE(OGS_SBI_HTTP_METHOD_POST)
                        if (message->res_status == 0) {
                            message->EnableGroupReachabilityReqData =
                                OpenAPI_enable_group_reachability_req_data_parseFromJSON(item);
                            if (!message->EnableGroupReachabilityReqData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        } else if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                            message->EnableGroupReachabilityRspData =
                                OpenAPI_enable_group_reachability_rsp_data_parseFromJSON(item);
                            if (!message->EnableGroupReachabilityRspData) {
                                rv = OGS_ERROR;
                                ogs_error("JSON parse error");
                            }
                        }
                        break;

                    DEFAULT
                        rv = OGS_ERROR;
                        ogs_error("Unknown method [%s]", message->h.method);
                    END
                }
                break;

            /* The UEReachabilityInfoNotify callback this SMF hosts. Its path is this SMF's own
             * choice (TS29518_Namf_MT.yaml declares the callback as
             * "{request.body#/reachabilityNotifyUri}"), and the second component carries the MBS
             * session it belongs to, so the receiver can correlate without holding a subscription
             * table. */
            CASE(OGS_SBI_RESOURCE_NAME_UE_REACHABILITY_INFO_NOTIFY)
                SWITCH(message->h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    if (message->res_status == 0) {
                        message->ReachabilityNotificationData =
                            OpenAPI_reachability_notification_data_parseFromJSON(item);
                        if (!message->ReachabilityNotificationData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;

                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown method [%s]", message->h.method);
                END
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_nchf_convergedcharging:
            /* TS 32.291 V19.7.0 clause 6.1.3: POST /chargingdata (Create, "201 Created" with a ChargingDataResponse),
             * POST /chargingdata/{ChargingDataRef}/update ("200 OK" with a ChargingDataResponse) and
             * POST /chargingdata/{ChargingDataRef}/release ("204 No Content", no body). A body of an error response is
             * a problem details, parsed above. */
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_CHARGING_DATA)
                if (message->res_status == 0) {
                    message->ChargingDataRequest =
                        OpenAPI_charging_data_request_parseFromJSON(item);
                    if (!message->ChargingDataRequest) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                } else if ((!message->h.resource.component[1] &&
                            message->res_status == OGS_SBI_HTTP_STATUS_CREATED) ||
                        (message->h.resource.component[1] && message->h.resource.component[2] &&
                            !strcmp(message->h.resource.component[2], OGS_SBI_RESOURCE_NAME_UPDATE) &&
                            message->res_status == OGS_SBI_HTTP_STATUS_OK)) {
                    message->ChargingDataResponse =
                        OpenAPI_charging_data_response_parseFromJSON(item);
                    if (!message->ChargingDataResponse) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_MBS_CHARGING_NOTIFY)
                /* TS 32.291 V19.7.0 clause 6.1.5.2.3.1: the POST of the CHF to the notification URI carries a
                 * ChargingNotifyRequest */
                if (message->res_status == 0) {
                    message->ChargingNotifyRequest =
                        OpenAPI_charging_notify_request_parseFromJSON(item);
                    if (!message->ChargingNotifyRequest) {
                        rv = OGS_ERROR;
                        ogs_error("JSON parse error");
                    }
                }
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_namf_mbs_comm:
            SWITCH(message->h.resource.component[0])
            /* The notifyUri of an N2MessageTransfer request is the consumer's own: the MB-SMF gives this resource
             * (TS 29.518 V19.8.0 table 6.6.5.1-1, Notify, POST {notifyUri}). */
            CASE(OGS_SBI_RESOURCE_NAME_MBS_COMM_NOTIFY)
                SWITCH(message->h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    if (message->res_status == 0) {
                        message->MbsCommNotification = OpenAPI_notification_parseFromJSON(item);
                        if (!message->MbsCommNotification) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;

                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown method [%s]", message->h.method);
                END
                break;

            CASE(OGS_SBI_RESOURCE_NAME_N2_MESSAGES)
                SWITCH(message->h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    if (message->res_status == 0) {
                        message->MbsN2MessageTransferReqData =
                            OpenAPI_mbs_n2_message_transfer_req_data_parseFromJSON(item);
                        if (!message->MbsN2MessageTransferReqData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->MbsN2MessageTransferRspData =
                            OpenAPI_mbs_n2_message_transfer_rsp_data_parseFromJSON(item);
                        if (!message->MbsN2MessageTransferRspData) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;

                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown method [%s]", message->h.method);
                END
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_nudm_pp:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_MBS_GROUP_MEMBERSHIP)
                /* the 5G MBS Group of Nudm_ParameterProvision (TS 29.503 clause 6.5.3.5): the UDM reads the body as it came */
                break;

            DEFAULT
                /* .../nudm-pp/v1/{ueId}/pp-data (TS 29.503 clause 6.5.3.2): the UDM reads the body as it came */
                if (message->h.resource.component[1] &&
                        !strcmp(message->h.resource.component[1], OGS_SBI_RESOURCE_NAME_PP_DATA))
                    break;
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OpenAPI_service_name_namf_evts:
            /* TS 29.518 V19.8.0 clause 6.2.3: POST /subscriptions (AmfCreateEventSubscription, "201 Created" with an
             * AmfCreatedEventSubscription) and PATCH /subscriptions/{subscriptionId} ("200 OK" with an
             * AmfUpdatedEventSubscription; the request is a list of patch items, parsed above); DELETE has no body */
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS)
                SWITCH(message->h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    if (message->res_status == 0) {
                        message->AmfCreateEventSubscription =
                            OpenAPI_amf_create_event_subscription_parseFromJSON(item);
                        if (!message->AmfCreateEventSubscription) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    } else if (message->res_status == OGS_SBI_HTTP_STATUS_CREATED) {
                        message->AmfCreatedEventSubscription =
                            OpenAPI_amf_created_event_subscription_parseFromJSON(item);
                        if (!message->AmfCreatedEventSubscription) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;

                CASE(OGS_SBI_HTTP_METHOD_PATCH)
                    if (message->res_status == OGS_SBI_HTTP_STATUS_OK) {
                        message->AmfUpdatedEventSubscription =
                            OpenAPI_amf_updated_event_subscription_parseFromJSON(item);
                        if (!message->AmfUpdatedEventSubscription) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;

                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown method [%s]", message->h.method);
                END
                break;

            /* The notification the AMF POSTs to the eventNotifyUri of this SMF (TS 29.518 V19.8.0 clause 5.3.2.4.1) */
            CASE(OGS_SBI_RESOURCE_NAME_MBS_AOI_NOTIFY)
                SWITCH(message->h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    if (message->res_status == 0) {
                        message->AmfEventNotification =
                            OpenAPI_amf_event_notification_parseFromJSON(item);
                        if (!message->AmfEventNotification) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                        }
                    }
                    break;

                DEFAULT
                    rv = OGS_ERROR;
                    ogs_error("Unknown method [%s]", message->h.method);
                END
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        case OGS_SBI_SERVICE_NAME_ID_NPCF_CALLBACK:
            SWITCH(message->h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_APPLICATION_DATA_NOTIFY)
                /* The Application Data Change Notification that the UDR POSTs to the notificationUri (TS 29.519 V19.9.0
                 * clause 6.3.4): an array of ApplicationDataChangeNotif. */
                if (message->res_status == 0 && item) {
                    OpenAPI_application_data_change_notif_t *notif_item = NULL;
                    cJSON *notifJSON = NULL;

                    if (!cJSON_IsArray(item)) {
                        rv = OGS_ERROR;
                        ogs_error("Unknown JSON");
                        goto cleanup;
                    }
                    message->ApplicationDataChangeNotifList = OpenAPI_list_create();
                    cJSON_ArrayForEach(notifJSON, item) {
                        notif_item = OpenAPI_application_data_change_notif_parseFromJSON(notifJSON);
                        if (!notif_item) {
                            rv = OGS_ERROR;
                            ogs_error("JSON parse error");
                            goto cleanup;
                        }
                        OpenAPI_list_add(message->ApplicationDataChangeNotifList, notif_item);
                    }
                }
                break;

            DEFAULT
                rv = OGS_ERROR;
                ogs_error("Unknown resource name [%s]",
                        message->h.resource.component[0]);
            END
            break;

        default:
            rv = OGS_ERROR;
            ogs_error("Not implemented API name [%s]",
                    message->h.service.name);
        }
    }

cleanup:

    cJSON_Delete(item);
    return rv;
}

static int parse_content(
        ogs_sbi_message_t *message, ogs_sbi_http_message_t *http)
{
    ogs_assert(message);
    ogs_assert(http);

    if (message->http.content_type &&
        !strncmp(message->http.content_type, OGS_SBI_CONTENT_MULTIPART_TYPE,
            strlen(OGS_SBI_CONTENT_MULTIPART_TYPE))) {
        return parse_multipart(message, http);
    } else {
        return parse_json(message, message->http.content_type, http->content);
    }
}

static bool build_content(
        ogs_sbi_http_message_t *http, ogs_sbi_message_t *message)
{
    ogs_assert(message);
    ogs_assert(http);

    if (message->num_of_part) {
        if (build_multipart(http, message) == false) {
            ogs_error("build_multipart() failed");
            return false;
        }
    } else {
        http->content = build_json(message);
        if (http->content) {
            http->content_length = strlen(http->content);
            if (message->http.content_type) {
                ogs_sbi_header_set(http->headers,
                        OGS_SBI_CONTENT_TYPE, message->http.content_type);
            } else {
                ogs_sbi_header_set(http->headers,
                        OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
            }
        }
    }

    return true;
}

typedef struct multipart_part_data_s {
    char *content_type;
    char *content_id;
    char *content;
    size_t content_length;
} multipart_part_data_t;

typedef struct multipart_parser_data_s {
    int num_of_part;
    multipart_part_data_t part[OGS_SBI_MAX_NUM_OF_PART];

    bool parse_error;

    /* A part came after the last one that fits in part[]: it was not stored */
    bool overflow;

    char *header_field;
} multipart_parser_data_t;

static void multipart_parser_data_free(multipart_parser_data_t *data)
{
    int i;

    ogs_assert(data);

    for (i = 0; i < OGS_SBI_MAX_NUM_OF_PART; i++) {
        if (data->part[i].content_type)
            ogs_free(data->part[i].content_type);
        if (data->part[i].content_id)
            ogs_free(data->part[i].content_id);
        if (data->part[i].content)
            ogs_free(data->part[i].content);
    }

    if (data->header_field)
        ogs_free(data->header_field);
}

static int on_header_field(
        multipart_parser *parser, const char *at, size_t length)
{
    multipart_parser_data_t *data = NULL;

    ogs_assert(parser);
    data = multipart_parser_get_data(parser);
    ogs_assert(data);

    /*
     * The multipart state machine emits a zero-length field name when a
     * header line begins with ':' (e.g. ":application/json"). Such input is
     * malformed; rejecting it here prevents a NULL data->header_field from
     * propagating into on_header_value(). See Issues #4608
     */
    if (!at || !length) {
        ogs_error("Invalid multipart header field");
        data->parse_error = true;
        return 0;
    }

    if (data->header_field)
        ogs_free(data->header_field);
    data->header_field = ogs_strndup(at, length);
    ogs_assert(data->header_field);

    return 0;
}

static int on_header_value(
        multipart_parser *parser, const char *at, size_t length)
{
    multipart_parser_data_t *data = NULL;

    ogs_assert(parser);
    data = multipart_parser_get_data(parser);
    ogs_assert(data);

    /*
     * Defense in depth: a header value must be preceded by a valid field
     * name. on_header_field() already rejects empty names, but guard here as
     * well so ogs_strcasecmp() (plain strcasecmp, not NULL-safe) is never
     * called with a NULL data->header_field.
     */
    if (!data->header_field) {
        ogs_error("Multipart header value without field name");
        data->parse_error = true;
        return 0;
    }

    if (data->num_of_part < OGS_SBI_MAX_NUM_OF_PART && at && length) {
        if (!ogs_strcasecmp(data->header_field, OGS_SBI_CONTENT_TYPE)) {
            ogs_assert(data->part[data->num_of_part].content_type == NULL);
            data->part[data->num_of_part].content_type =
                ogs_strndup(at, length);
            ogs_assert(data->part[data->num_of_part].content_type);
        } else if (!ogs_strcasecmp(data->header_field, OGS_SBI_CONTENT_ID)) {
            ogs_assert(data->part[data->num_of_part].content_id == NULL);
            data->part[data->num_of_part].content_id =
                ogs_strndup(at, length);
            ogs_assert(data->part[data->num_of_part].content_id);
        } else {
            ogs_error("Unknown header field [%s]", data->header_field);
        }
    }

    return 0;
}

static int on_part_data(
        multipart_parser *parser, const char *at, size_t length)
{
    multipart_parser_data_t *data = NULL;

    ogs_assert(parser);
    data = multipart_parser_get_data(parser);
    ogs_assert(data);

    if (data->num_of_part < OGS_SBI_MAX_NUM_OF_PART && at && length) {
        SWITCH(data->part[data->num_of_part].content_type)
        CASE(OGS_SBI_CONTENT_JSON_TYPE)
        CASE(OGS_SBI_CONTENT_5GNAS_TYPE)
        CASE(OGS_SBI_CONTENT_NGAP_TYPE)
            size_t offset = 0;

            if (data->part[data->num_of_part].content == NULL) {
                data->part[data->num_of_part].content_length = length;
                data->part[data->num_of_part].content =
                    (char *)ogs_malloc(length + 1);
                ogs_assert(data->part[data->num_of_part].content);
            } else {
                offset = data->part[data->num_of_part].content_length;
                if ((data->part[data->num_of_part].content_length + length) >
                        OGS_MAX_SDU_LEN) {
                    ogs_error("Overflow length [%d:%d]",
                        (int)data->part[data->num_of_part].content_length,
                        (int)length);
                    data->parse_error = true;
                    return 0;
                }
                data->part[data->num_of_part].content_length += length;
                data->part[data->num_of_part].content = (char *)ogs_realloc(
                    data->part[data->num_of_part].content,
                    data->part[data->num_of_part].content_length + 1);
                ogs_assert(data->part[data->num_of_part].content);
            }
            memcpy(data->part[data->num_of_part].content + offset, at, length);
            data->part[data->num_of_part].content[
                data->part[data->num_of_part].content_length] = 0;
            break;

        DEFAULT
            ogs_error("Unknown content_type [%s]",
                    data->part[data->num_of_part].content_type);
            ogs_log_hexdump(OGS_LOG_ERROR, (unsigned char *)at, length);
        END
    }
    return 0;
}

static int on_part_data_end(multipart_parser *parser)
{
    multipart_parser_data_t *data = NULL;

    ogs_assert(parser);
    data = multipart_parser_get_data(parser);
    ogs_assert(data);

    if (data->num_of_part < OGS_SBI_MAX_NUM_OF_PART)
        data->num_of_part++;
    else
        data->overflow = true;

    return 0;
}

static int parse_multipart(
        ogs_sbi_message_t *message, ogs_sbi_http_message_t *http)
{
    char *boundary = NULL;
    int i, preamble, rv, result = OGS_OK;
    size_t parsed;

    multipart_parser_settings settings;
    multipart_parser_data_t data;

    multipart_parser *parser = NULL;

    ogs_assert(message);
    ogs_assert(http);

    if (!http->content) {
        ogs_error("HTTP content NULL [%d]", (int)http->content_length);
        return OGS_ERROR;
    }

    if (http->content_length < 2) {
        ogs_error("Invalid HTTP content_length [%d]",
                (int)http->content_length);
        return OGS_ERROR;
    }

    memset(&settings, 0, sizeof(settings));
    settings.on_header_field = &on_header_field;
    settings.on_header_value = &on_header_value;
    settings.on_part_data = &on_part_data;
    settings.on_part_data_end = &on_part_data_end;

    preamble = 0;
    if (http->content[0] == '\r' && http->content[1] == '\n')
        preamble = 2;

    for (i = preamble; i < (http->content_length-preamble); i++) {
        if (http->content[i] == '\r' && http->content[i+1] == '\n')
            break;
    }

    if (i >= (http->content_length-preamble)) {
        ogs_error("Invalid HTTP content [%d]", i);
        ogs_log_hexdump(OGS_LOG_ERROR,
                (unsigned char *)http->content, http->content_length);
        return OGS_ERROR;
    }

    boundary = ogs_strndup(http->content+preamble, i-preamble);
    ogs_assert(boundary);

    parser = multipart_parser_init(boundary, &settings);
    ogs_assert(parser);

    memset(&data, 0, sizeof(data));
    multipart_parser_set_data(parser, &data);
    parsed = multipart_parser_execute(parser,
            http->content+preamble, http->content_length-preamble);

    rv = OGS_ERROR;

    if (parsed != (http->content_length - preamble) || data.parse_error) {
        ogs_error("Multipart parse failed [%d:%d],[len:%d,preamble:%d,err:%d]",
                (int)parsed, (int)(http->content_length - preamble),
                (int)http->content_length, preamble, data.parse_error);
        ogs_log_hexdump(OGS_LOG_ERROR,
                (unsigned char *)http->content, http->content_length);
        goto cleanup;
    }

    if (data.num_of_part > OGS_SBI_MAX_NUM_OF_PART) {
        /* Overflow Issues #1247 */
        ogs_error("Overflow num_of_part[%d]", data.num_of_part);
        ogs_log_hexdump(OGS_LOG_ERROR,
                (unsigned char *)http->content, http->content_length);
        goto cleanup;
    }

    rv = OGS_OK;

cleanup:

    multipart_parser_free(parser);
    ogs_free(boundary);

    if (rv != OGS_OK) {
        multipart_parser_data_free(&data);
        return OGS_ERROR;
    }

    if (data.overflow) {
        /* The parts that fit would be a message without the others, which nothing says it may be: refused. */
        ogs_error("The multipart message has more than %d parts", OGS_SBI_MAX_NUM_OF_PART);
        for (i = 0; i < data.num_of_part; i++) {
            if (data.part[i].content_id)
                ogs_free(data.part[i].content_id);
            if (data.part[i].content_type)
                ogs_free(data.part[i].content_type);
            if (data.part[i].content)
                ogs_free(data.part[i].content);
        }
        if (data.header_field)
            ogs_free(data.header_field);
        return OGS_ERROR;
    }
    for (i = 0; i < data.num_of_part; i++) {
        SWITCH(data.part[i].content_type)
        CASE(OGS_SBI_CONTENT_JSON_TYPE)
            /*
             * A part that cannot be taken for a reason of the resource (such as a method that the API has none for) is left to the NF
             * as it was, which answers it; the request is not parsed if the JSON has a name twice.
             */
            if (parse_json(message, data.part[i].content_type,
                        data.part[i].content) != OGS_OK &&
                    json_has_repeated_name(data.part[i].content))
                result = OGS_ERROR;

            if (data.part[i].content_id)
                ogs_free(data.part[i].content_id);
            if (data.part[i].content_type)
                ogs_free(data.part[i].content_type);
            if (data.part[i].content)
                ogs_free(data.part[i].content);

            break;

        CASE(OGS_SBI_CONTENT_5GNAS_TYPE)
        CASE(OGS_SBI_CONTENT_NGAP_TYPE)
            http->part[http->num_of_part].content_id =
                data.part[i].content_id;
            http->part[http->num_of_part].content_type =
                data.part[i].content_type;
            http->part[http->num_of_part].pkbuf =
                ogs_pkbuf_alloc(NULL, data.part[i].content_length);
            if (!(http->part[http->num_of_part].pkbuf)) {
                ogs_error("ogs_pkbuf_copy() failed");

                if (data.part[i].content_id)
                    ogs_free(data.part[i].content_id);
                if (data.part[i].content_type)
                    ogs_free(data.part[i].content_type);
                if (data.part[i].content)
                    ogs_free(data.part[i].content);

                if (data.header_field)
                    ogs_free(data.header_field);

                return OGS_ERROR;
            }
            ogs_pkbuf_put_data(http->part[http->num_of_part].pkbuf,
                data.part[i].content, data.part[i].content_length);

            message->part[message->num_of_part].content_id =
                http->part[http->num_of_part].content_id;
            message->part[message->num_of_part].content_type =
                http->part[http->num_of_part].content_type;
            message->part[message->num_of_part].pkbuf =
                ogs_pkbuf_copy(http->part[http->num_of_part].pkbuf);
            if (!(message->part[http->num_of_part].pkbuf)) {
                ogs_error("ogs_pkbuf_copy() failed");

                if (data.part[i].content_id)
                    ogs_free(data.part[i].content_id);
                if (data.part[i].content_type)
                    ogs_free(data.part[i].content_type);
                if (data.part[i].content)
                    ogs_free(data.part[i].content);

                if (data.header_field)
                    ogs_free(data.header_field);

                if (http->part[http->num_of_part].pkbuf)
                    ogs_pkbuf_free(http->part[http->num_of_part].pkbuf);

                return OGS_ERROR;
            }

            http->num_of_part++;
            message->num_of_part++;

            if (data.part[i].content)
                ogs_free(data.part[i].content);
            break;

        DEFAULT
            ogs_error("Unknown content-type[%s]", data.part[i].content_type);

            if (data.part[i].content_id)
                ogs_free(data.part[i].content_id);
            if (data.part[i].content_type)
                ogs_free(data.part[i].content_type);
        END
    }

    if (data.header_field)
        ogs_free(data.header_field);

    return result;
}

static bool build_multipart(
        ogs_sbi_http_message_t *http, ogs_sbi_message_t *message)
{
    int i;

    char boundary[32];
    unsigned char digest[16];
    char *p = NULL, *last;

    char *content_type = NULL;
    char *json = NULL;

    ogs_assert(message);
    ogs_assert(http);

    ogs_random(digest, 16);
    strcpy(boundary, "=-");
    ogs_assert(ogs_base64_encode_from_buffer(
            boundary + 2, sizeof(boundary) - 2, digest, sizeof(digest)) > 0);

    p = http->content = ogs_calloc(1, OGS_MAX_SDU_LEN);
    if (!p) {
        ogs_error("ogs_calloc() failed");
        return false;
    }
    last = p + OGS_MAX_SDU_LEN;

#if SBI_MIME_PREAMBLE_CRLF /* Preamble CLRF */
    p = ogs_slprintf(p, last, "\r\n");
#endif

    /* First boundary */
    p = ogs_slprintf(p, last, "--%s\r\n", boundary);

    /* Encapsulated multipart part (application/json) */
    json = build_json(message);
    if (!json) {
        ogs_error("build_json() failed");
        return false;
    }

    p = ogs_slprintf(p, last, "%s\r\n\r\n%s",
            OGS_SBI_CONTENT_TYPE ": " OGS_SBI_CONTENT_JSON_TYPE, json);

    ogs_free(json);

    /* Add part */
    for (i = 0; i < message->num_of_part; i++) {
        p = ogs_slprintf(p, last, "\r\n--%s\r\n", boundary);
        p = ogs_slprintf(p, last, "%s: %s\r\n",
                OGS_SBI_CONTENT_ID, message->part[i].content_id);
        p = ogs_slprintf(p, last, "%s: %s\r\n\r\n",
                OGS_SBI_CONTENT_TYPE, message->part[i].content_type);
        memcpy(p, message->part[i].pkbuf->data, message->part[i].pkbuf->len);
        p += message->part[i].pkbuf->len;
    }

    /* Last boundary */
    p = ogs_slprintf(p, last, "\r\n--%s--\r\n", boundary);

    http->content_length = p - http->content;

    /* TS 29.518 V18.14.0 cl. 6.5.2.4: the multipart message includes a "type" parameter (IETF RFC 2387) with the
     * media type of the root body part, which is the JSON part written first. */
    content_type = ogs_msprintf("%s; type=\"%s\"; boundary=\"%s\"",
            OGS_SBI_CONTENT_MULTIPART_TYPE, OGS_SBI_CONTENT_JSON_TYPE, boundary);
    if (!content_type) {
        ogs_error("ogs_msprintf() failed");
        return false;
    }

    ogs_sbi_header_set(http->headers, OGS_SBI_CONTENT_TYPE, content_type);

    ogs_free(content_type);

    return true;
}

static void http_message_free(ogs_sbi_http_message_t *http)
{
    int i;
    ogs_assert(http);

    if (http->params)
        ogs_sbi_http_hash_free(http->params);

    if (http->headers)
        ogs_sbi_http_hash_free(http->headers);

    if (http->content)
        ogs_free(http->content);

    for (i = 0; i < http->num_of_part; i++) {
        if (http->part[i].pkbuf)
            ogs_pkbuf_free(http->part[i].pkbuf);
        if (http->part[i].content_id)
            ogs_free(http->part[i].content_id);
        if (http->part[i].content_type)
            ogs_free(http->part[i].content_type);
    }
}

ogs_sbi_discovery_option_t *ogs_sbi_discovery_option_new(void)
{
    ogs_sbi_discovery_option_t *discovery_option = NULL;

    discovery_option = ogs_calloc(1, sizeof(*discovery_option));
    ogs_assert(discovery_option);

    return discovery_option;
}
void ogs_sbi_discovery_option_free(
        ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_assert(discovery_option);

    if (discovery_option->target_nf_instance_id)
        ogs_free(discovery_option->target_nf_instance_id);
    if (discovery_option->requester_nf_instance_id)
        ogs_free(discovery_option->requester_nf_instance_id);
    if (discovery_option->dnn)
        ogs_free(discovery_option->dnn);

    if (discovery_option->hnrf_uri)
        ogs_free(discovery_option->hnrf_uri);
    if (discovery_option->requester_nf_instance_fqdn)
        ogs_free(discovery_option->requester_nf_instance_fqdn);
    if (discovery_option->nef_id)
        ogs_free(discovery_option->nef_id);

    if (discovery_option->required_pfcp_features)
        ogs_free(discovery_option->required_pfcp_features);
    if (discovery_option->mbsmf_serving_area)
        ogs_free(discovery_option->mbsmf_serving_area);
    if (discovery_option->mbs_session_id_list)
        ogs_free(discovery_option->mbs_session_id_list);
    if (discovery_option->preferred_nf_instances)
        ogs_free(discovery_option->preferred_nf_instances);
    if (discovery_option->preferred_locality)
        ogs_free(discovery_option->preferred_locality);

    ogs_free(discovery_option);
}

void ogs_sbi_discovery_option_set_target_nf_instance_id(
        ogs_sbi_discovery_option_t *discovery_option,
        char *target_nf_instance_id)
{
    ogs_assert(discovery_option);
    ogs_assert(target_nf_instance_id);

    ogs_assert(!discovery_option->target_nf_instance_id);
    discovery_option->target_nf_instance_id = ogs_strdup(target_nf_instance_id);
    ogs_assert(discovery_option->target_nf_instance_id);
}
void ogs_sbi_discovery_option_set_requester_nf_instance_id(
        ogs_sbi_discovery_option_t *discovery_option,
        char *requester_nf_instance_id)
{
    ogs_assert(discovery_option);
    ogs_assert(requester_nf_instance_id);

    ogs_assert(!discovery_option->requester_nf_instance_id);
    discovery_option->requester_nf_instance_id =
        ogs_strdup(requester_nf_instance_id);
    ogs_assert(discovery_option->requester_nf_instance_id);
}
void ogs_sbi_discovery_option_set_dnn(
        ogs_sbi_discovery_option_t *discovery_option, char *dnn)
{
    ogs_assert(discovery_option);
    ogs_assert(dnn);

    ogs_assert(!discovery_option->dnn);
    discovery_option->dnn = ogs_strdup(dnn);
    ogs_assert(discovery_option->dnn);
}

void ogs_sbi_discovery_option_add_service_names(
        ogs_sbi_discovery_option_t *discovery_option,
        OpenAPI_service_name_e service_name)
{
    ogs_assert(discovery_option);
    ogs_assert(service_name);

    ogs_assert(discovery_option->num_of_service_names <
                OGS_SBI_MAX_NUM_OF_SERVICE_NAME);

    discovery_option->service_names[discovery_option->num_of_service_names] =
        service_name;
    ogs_assert(discovery_option->service_names
                [discovery_option->num_of_service_names]);
    discovery_option->num_of_service_names++;
}

char *ogs_sbi_discovery_option_build_service_names(
        ogs_sbi_discovery_option_t *discovery_option)
{
    int i;
    char *name = NULL;
    char *service_names = NULL;

    ogs_assert(discovery_option);

    name = OpenAPI_service_name_ToString(
                discovery_option->service_names[0]);
    if (!name) {
        ogs_error("Invalid service_names[%d]",
                discovery_option->service_names[0]);
        return NULL;
    }

    service_names = ogs_strdup(name);
    if (!service_names) {
        ogs_error("ogs_strdup() failed");
        return NULL;;
    }

    /*
     * Issues #1730
     * Send NF discovery query with service-names delimited with comma
     *
     * OpenAPI specification for sending NF discovery query with
     * "service-names" parameter is defined as folowing:
     *   name: service-names
     *   ...
     *   style: form
     *   explode: false
     *
     * According to OpenAPI specification, this means array items
     * should be delimited with a comma character (example: /users?id=3,4,5).
     *
     * See also https://swagger.io/docs/specification/serialization/
     */
    if (discovery_option->num_of_service_names > 1) {
        for (i = 1; i < discovery_option->num_of_service_names; i++) {
            name = OpenAPI_service_name_ToString(
                        discovery_option->service_names[i]);
            if (name)
                service_names = ogs_mstrcatf(service_names, ",%s", name);
            else
                ogs_error("Invalid service_names[%d]",
                        discovery_option->service_names[i]);
        }
    }

    return service_names;
}

int ogs_sbi_discovery_option_parse_service_names(
        ogs_sbi_discovery_option_t *discovery_option,
        char *service_names)
{
    char *v = NULL;
    char *token = NULL;
    char *saveptr = NULL;

    ogs_assert(discovery_option);
    ogs_assert(service_names);

    v = ogs_sbi_url_decode(service_names);
    if (!v) {
        ogs_error("ogs_sbi_url_decode() failed : service_names[%s]",
                service_names);
        return OGS_ERROR;
    }

    /*
     * Issues #1730
     * Send NF discovery query with service-names delimited with comma
     *
     * OpenAPI specification for sending NF discovery query with
     * "service-names" parameter is defined as folowing:
     *   name: service-names
     *   ...
     *   style: form
     *   explode: false
     *
     * According to OpenAPI specification, this means array items
     * should be delimited with a comma character (example: /users?id=3,4,5).
     *
     * See also https://swagger.io/docs/specification/serialization/
     */
    token = ogs_strtok_r(v, ",", &saveptr);
    while (token != NULL) {
        OpenAPI_service_name_e name = OpenAPI_service_name_NULL;

        if (discovery_option->num_of_service_names >=
                OGS_SBI_MAX_NUM_OF_SERVICE_NAME) {
            ogs_error("Too many service-names [%d:%d]",
                    discovery_option->num_of_service_names + 1,
                    OGS_SBI_MAX_NUM_OF_SERVICE_NAME);
            ogs_free(v);
            return OGS_ERROR;
        }

        name = OpenAPI_service_name_FromString(token);
        if (name)
            ogs_sbi_discovery_option_add_service_names(discovery_option, name);
        else
            ogs_error("Invalid token[%s]", token);

        token = ogs_strtok_r(NULL, ",", &saveptr);
    }

    ogs_free(v);
    return OGS_OK;
}

void ogs_sbi_discovery_option_add_snssais(
        ogs_sbi_discovery_option_t *discovery_option, ogs_s_nssai_t *s_nssai)
{
    ogs_assert(discovery_option);
    ogs_assert(s_nssai);

    ogs_assert(discovery_option->num_of_snssais < OGS_MAX_NUM_OF_SLICE);

    memcpy(&discovery_option->snssais[discovery_option->num_of_snssais],
            s_nssai, sizeof(ogs_s_nssai_t));
    discovery_option->num_of_snssais++;
}
char *ogs_sbi_discovery_option_build_snssais(
        ogs_sbi_discovery_option_t *discovery_option)
{
    cJSON *item = NULL;
    char *v = NULL;
    int i;

    ogs_assert(discovery_option);

    item = cJSON_CreateArray();
    if (!item) {
        ogs_error("cJSON_CreateArray() failed");
        return NULL;
    }

    for (i = 0; i < discovery_option->num_of_snssais; i++) {
        OpenAPI_snssai_t sNSSAI;
        cJSON *snssaiItem = NULL;

        memset(&sNSSAI, 0, sizeof(sNSSAI));

        sNSSAI.sst = discovery_option->snssais[i].sst;
        sNSSAI.sd = ogs_s_nssai_sd_to_string(discovery_option->snssais[i].sd);

        snssaiItem = OpenAPI_snssai_convertToJSON(&sNSSAI);
        ogs_assert(snssaiItem);
        cJSON_AddItemToArray(item, snssaiItem);

        if (sNSSAI.sd)
            ogs_free(sNSSAI.sd);
    }

    v = cJSON_PrintUnformatted(item);
    ogs_expect(v);
    cJSON_Delete(item);

    return v;
}
int ogs_sbi_discovery_option_parse_snssais(
        ogs_sbi_discovery_option_t *discovery_option, char *snssais)
{
    cJSON *item = NULL;
    cJSON *snssaiItem = NULL;
    char *v = NULL;

    ogs_assert(discovery_option);
    ogs_assert(snssais);

    v = ogs_sbi_url_decode(snssais);
    if (!v) {
        ogs_error("ogs_sbi_url_decode() failed : snssais[%s]", snssais);
        return OGS_ERROR;
    }

    item = cJSON_Parse(v);
    if (!item) {
        ogs_error("Cannot parse snssais[%s]", snssais);
        ogs_free(v);
        return OGS_ERROR;
    }

    if (!cJSON_IsArray(item)) {
        ogs_error("snssais is not a JSON array [%s]", snssais);
        cJSON_Delete(item);
        ogs_free(v);
        return OGS_ERROR;
    }

    cJSON_ArrayForEach(snssaiItem, item) {
        OpenAPI_snssai_t *sNSSAI = NULL;
        ogs_s_nssai_t s_nssai;

        if (discovery_option->num_of_snssais >= OGS_MAX_NUM_OF_SLICE) {
            ogs_error("Too many snssais [%d:%d]",
                    discovery_option->num_of_snssais + 1,
                    OGS_MAX_NUM_OF_SLICE);
            cJSON_Delete(item);
            ogs_free(v);
            return OGS_ERROR;
        }

        if (!cJSON_IsObject(snssaiItem)) {
            ogs_error("Invalid cJSON Type in snssais[%s]", snssais);
            cJSON_Delete(item);
            ogs_free(v);
            return OGS_ERROR;
        }

        sNSSAI = OpenAPI_snssai_parseFromJSON(snssaiItem);
        if (!sNSSAI) {
            ogs_error("OpenAPI_snssai_parseFromJSON() failed : snssais[%s]",
                    snssais);
            cJSON_Delete(item);
            ogs_free(v);
            return OGS_ERROR;
        }

        s_nssai.sst = sNSSAI->sst;
        s_nssai.sd = ogs_s_nssai_sd_from_string(sNSSAI->sd);

        ogs_sbi_discovery_option_add_snssais(discovery_option, &s_nssai);
        OpenAPI_snssai_free(sNSSAI);
    }
    cJSON_Delete(item);

    ogs_free(v);
    return OGS_OK;
}

void ogs_sbi_discovery_option_set_guami(
        ogs_sbi_discovery_option_t *discovery_option, ogs_guami_t *guami)
{
    ogs_assert(discovery_option);
    ogs_assert(guami);

    ogs_assert(discovery_option->guami_presence == false);

    memcpy(&discovery_option->guami, guami, sizeof(ogs_guami_t));
    discovery_option->guami_presence = true;
}

/* The Tai as the text of a query parameter has it, and the Tai of such a text */
static char *tai_to_text(ogs_5gs_tai_t *tai)
{
    OpenAPI_tai_t Tai;
    cJSON *taiItem = NULL;
    char *v = NULL;

    memset(&Tai, 0, sizeof(Tai));

    Tai.plmn_id = ogs_sbi_build_plmn_id(&tai->plmn_id);
    ogs_assert(Tai.plmn_id);
    Tai.tac = ogs_uint24_to_0string(tai->tac);
    ogs_assert(Tai.tac);

    taiItem = OpenAPI_tai_convertToJSON(&Tai);
    ogs_assert(taiItem);

    ogs_sbi_free_plmn_id(Tai.plmn_id);
    ogs_free(Tai.tac);

    v = cJSON_PrintUnformatted(taiItem);
    ogs_expect(v);
    cJSON_Delete(taiItem);

    return v;
}

static int tai_from_text(ogs_5gs_tai_t *tai, const char *text)
{
    OpenAPI_tai_t *Tai = NULL;
    cJSON *taiItem = NULL;
    char *v = ogs_sbi_url_decode((char *)text);

    if (!v) {
        ogs_error("ogs_sbi_url_decode() failed : tai[%s]", text);
        return OGS_ERROR;
    }
    taiItem = cJSON_Parse(v);
    ogs_free(v);
    if (!taiItem || !cJSON_IsObject(taiItem)) {
        ogs_error("Cannot parse tai[%s]", text);
        if (taiItem)
            cJSON_Delete(taiItem);
        return OGS_ERROR;
    }
    Tai = OpenAPI_tai_parseFromJSON(taiItem);
    cJSON_Delete(taiItem);
    if (!Tai) {
        ogs_error("OpenAPI_tai_parseFromJSON() failed : tai[%s]", text);
        return OGS_ERROR;
    }

    memset(tai, 0, sizeof(*tai));
    if (Tai->plmn_id)
        ogs_sbi_parse_plmn_id(&tai->plmn_id, Tai->plmn_id);
    if (Tai->tac)
        tai->tac = ogs_uint24_from_string_hexadecimal(Tai->tac);
    OpenAPI_tai_free(Tai);
    return OGS_OK;
}

void ogs_sbi_discovery_option_set_preferred_tai(ogs_sbi_discovery_option_t *discovery_option, ogs_5gs_tai_t *tai)
{
    ogs_assert(discovery_option);
    ogs_assert(tai);

    memcpy(&discovery_option->preferred_tai, tai, sizeof(ogs_5gs_tai_t));
    discovery_option->preferred_tai_presence = true;
}

char *ogs_sbi_discovery_option_build_preferred_tai(ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_assert(discovery_option);
    ogs_assert(discovery_option->preferred_tai_presence);

    return tai_to_text(&discovery_option->preferred_tai);
}

int ogs_sbi_discovery_option_parse_preferred_tai(ogs_sbi_discovery_option_t *discovery_option, char *tai)
{
    ogs_5gs_tai_t parsed;

    ogs_assert(discovery_option);
    ogs_assert(tai);

    if (tai_from_text(&parsed, tai) != OGS_OK)
        return OGS_ERROR;
    ogs_sbi_discovery_option_set_preferred_tai(discovery_option, &parsed);
    return OGS_OK;
}

void ogs_sbi_discovery_option_set_preferred_nf_instances(ogs_sbi_discovery_option_t *discovery_option, const char *ids)
{
    ogs_assert(discovery_option);
    ogs_assert(ids);

    if (discovery_option->preferred_nf_instances)
        ogs_free(discovery_option->preferred_nf_instances);
    discovery_option->preferred_nf_instances = ogs_strdup(ids);
    ogs_assert(discovery_option->preferred_nf_instances);
}

bool ogs_sbi_discovery_option_is_preferred_nf_instance(ogs_sbi_discovery_option_t *discovery_option, const char *nf_instance_id)
{
    const char *p;
    size_t len;

    ogs_assert(discovery_option);

    if (!discovery_option->preferred_nf_instances || !nf_instance_id || !*nf_instance_id)
        return false;

    len = strlen(nf_instance_id);
    for (p = discovery_option->preferred_nf_instances; *p; ) {
        const char *end = strchr(p, ',');
        size_t n = end ? (size_t)(end - p) : strlen(p);

        if (n == len && strncasecmp(p, nf_instance_id, len) == 0)
            return true;
        if (!end)
            break;
        p = end + 1;
    }
    return false;
}

void ogs_sbi_discovery_option_set_preferred_locality(ogs_sbi_discovery_option_t *discovery_option, const char *locality)
{
    ogs_assert(discovery_option);
    ogs_assert(locality);

    if (discovery_option->preferred_locality)
        ogs_free(discovery_option->preferred_locality);
    discovery_option->preferred_locality = ogs_strdup(locality);
    ogs_assert(discovery_option->preferred_locality);
}

void ogs_sbi_discovery_option_add_preferred_collocated_nf_type(
        ogs_sbi_discovery_option_t *discovery_option, OpenAPI_collocated_nf_type_e type)
{
    int i;

    ogs_assert(discovery_option);
    ogs_assert(type);

    for (i = 0; i < discovery_option->num_of_preferred_collocated_nf_types; i++)
        if (discovery_option->preferred_collocated_nf_types[i] == type)
            return;
    if (discovery_option->num_of_preferred_collocated_nf_types >= (int)OGS_ARRAY_SIZE(discovery_option->preferred_collocated_nf_types)) {
        ogs_error("OVERFLOW preferred-collocated-nf-types");
        return;
    }
    discovery_option->preferred_collocated_nf_types[discovery_option->num_of_preferred_collocated_nf_types++] = type;
}

int ogs_sbi_discovery_option_parse_preferred_collocated_nf_types(ogs_sbi_discovery_option_t *discovery_option, const char *text)
{
    char *copy, *saveptr = NULL, *name;
    int rv = OGS_OK;

    ogs_assert(discovery_option);
    if (!text || !*text)
        return OGS_ERROR;
    copy = ogs_strdup(text);
    ogs_assert(copy);
    for (name = strtok_r(copy, ",", &saveptr); name; name = strtok_r(NULL, ",", &saveptr)) {
        OpenAPI_collocated_nf_type_e type = OpenAPI_collocated_nf_type_FromString(name);

        if (!type) {
            ogs_error("Invalid preferred-collocated-nf-types [%s]", text);
            rv = OGS_ERROR;
            break;
        }
        ogs_sbi_discovery_option_add_preferred_collocated_nf_type(discovery_option, type);
    }
    ogs_free(copy);
    return rv;
}

char *ogs_sbi_discovery_option_build_preferred_collocated_nf_types(ogs_sbi_discovery_option_t *discovery_option)
{
    char *text = NULL, *next;
    int i;

    ogs_assert(discovery_option);
    for (i = 0; i < discovery_option->num_of_preferred_collocated_nf_types; i++) {
        const char *name = OpenAPI_collocated_nf_type_ToString(discovery_option->preferred_collocated_nf_types[i]);

        next = text ? ogs_msprintf("%s,%s", text, name) : ogs_strdup(name);
        if (text) ogs_free(text);
        text = next;
    }
    return text;
}

void ogs_sbi_discovery_option_set_pgw_ind(ogs_sbi_discovery_option_t *discovery_option, bool pgw_ind)
{
    ogs_assert(discovery_option);

    discovery_option->pgw_ind = pgw_ind;
    discovery_option->pgw_ind_presence = true;
}

void ogs_sbi_discovery_option_set_preferred_pgw_ind(ogs_sbi_discovery_option_t *discovery_option, bool preferred_pgw_ind)
{
    ogs_assert(discovery_option);

    discovery_option->preferred_pgw_ind = preferred_pgw_ind;
    discovery_option->preferred_pgw_ind_presence = true;
}

void ogs_sbi_discovery_option_set_upf_iwk_eps_ind(ogs_sbi_discovery_option_t *discovery_option, bool upf_iwk_eps_ind)
{
    ogs_assert(discovery_option);

    discovery_option->upf_iwk_eps_ind = upf_iwk_eps_ind;
    discovery_option->upf_iwk_eps_ind_presence = true;
}

int ogs_sbi_discovery_option_parse_boolean(const char *text, bool *value)
{
    ogs_assert(value);

    if (text && !strcmp(text, "true"))
        *value = true;
    else if (text && !strcmp(text, "false"))
        *value = false;
    else
        return OGS_ERROR;
    return OGS_OK;
}

void ogs_sbi_discovery_option_set_amf_region_id(
        ogs_sbi_discovery_option_t *discovery_option, uint8_t amf_region_id)
{
    ogs_assert(discovery_option);

    discovery_option->amf_region_id = amf_region_id;
    discovery_option->amf_region_id_presence = true;
}

void ogs_sbi_discovery_option_set_amf_set_id(
        ogs_sbi_discovery_option_t *discovery_option, uint16_t amf_set_id)
{
    ogs_assert(discovery_option);

    discovery_option->amf_set_id = amf_set_id;
    discovery_option->amf_set_id_presence = true;
}

char *ogs_sbi_discovery_option_build_amf_region_id(ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_assert(discovery_option);
    ogs_assert(discovery_option->amf_region_id_presence);

    return ogs_msprintf("%02x", discovery_option->amf_region_id);
}

char *ogs_sbi_discovery_option_build_amf_set_id(ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_assert(discovery_option);
    ogs_assert(discovery_option->amf_set_id_presence);

    return ogs_msprintf("%03x", discovery_option->amf_set_id);
}

/* The value of a text that has exactly the given number of hexadecimal digits, or -1 */
static int hex_digits_value(const char *text, size_t digits)
{
    int value = 0;
    size_t i;

    if (!text || strlen(text) != digits)
        return -1;
    for (i = 0; i < digits; i++) {
        if (!isxdigit((unsigned char)text[i]))
            return -1;
        value = value * 16 + (isdigit((unsigned char)text[i]) ? text[i] - '0' : (tolower((unsigned char)text[i]) - 'a' + 10));
    }
    return value;
}

/*
 * Why: the AMF Region Identity is eight bits and the AMF Set Identity ten, and the query has them as the strings of the data types
 * AmfRegionId (two hexadecimal digits) and AmfSetId (three, the first of them 0 to 3); a text of another form is an incorrect query
 * parameter.
 * Basis: 3GPP TS 29.571 V19.8.0, clause 5.3.2.
 */
int ogs_sbi_discovery_option_parse_amf_region_id(ogs_sbi_discovery_option_t *discovery_option, const char *text)
{
    int value = hex_digits_value(text, 2);

    ogs_assert(discovery_option);
    if (value < 0) {
        ogs_error("Invalid amf-region-id [%s]", text ? text : "");
        return OGS_ERROR;
    }
    ogs_sbi_discovery_option_set_amf_region_id(discovery_option, (uint8_t)value);
    return OGS_OK;
}

int ogs_sbi_discovery_option_parse_amf_set_id(ogs_sbi_discovery_option_t *discovery_option, const char *text)
{
    int value = hex_digits_value(text, 3);

    ogs_assert(discovery_option);
    if (value < 0 || value > 0x3ff) {
        ogs_error("Invalid amf-set-id [%s]", text ? text : "");
        return OGS_ERROR;
    }
    ogs_sbi_discovery_option_set_amf_set_id(discovery_option, (uint16_t)value);
    return OGS_OK;
}

char *ogs_sbi_discovery_option_build_guami(
        ogs_sbi_discovery_option_t *discovery_option)
{
    OpenAPI_guami_t *Guami = NULL;
    cJSON *guamiItem = NULL;
    char *v = NULL;

    ogs_assert(discovery_option);
    ogs_assert(discovery_option->guami_presence);

    Guami = ogs_sbi_build_guami(&discovery_option->guami);
    ogs_assert(Guami);
    guamiItem = OpenAPI_guami_convertToJSON(Guami);
    ogs_assert(guamiItem);
    ogs_sbi_free_guami(Guami);

    v = cJSON_PrintUnformatted(guamiItem);
    ogs_expect(v);
    cJSON_Delete(guamiItem);

    return v;
}

int ogs_sbi_discovery_option_parse_guami(
        ogs_sbi_discovery_option_t *discovery_option, char *guami)
{
    OpenAPI_guami_t *Guami = NULL;
    ogs_guami_t parsed_guami;
    cJSON *guamItem = NULL;
    char *v = NULL;

    ogs_assert(discovery_option);
    ogs_assert(guami);

    v = ogs_sbi_url_decode(guami);
    if (!v) {
        ogs_error("ogs_sbi_url_decode() failed : guami[%s]", guami);
        return OGS_ERROR;
    }

    guamItem = cJSON_Parse(v);
    if (!guamItem) {
        ogs_error("Cannot parse guami[%s]", guami);
        ogs_free(v);
        return OGS_ERROR;
    }

    if (!cJSON_IsObject(guamItem)) {
        ogs_error("guami is not a JSON object [%s]", guami);
        cJSON_Delete(guamItem);
        ogs_free(v);
        return OGS_ERROR;
    }

    Guami = OpenAPI_guami_parseFromJSON(guamItem);
    if (!Guami) {
        ogs_error("OpenAPI_guami_parseFromJSON() failed : guami[%s]", guami);
        cJSON_Delete(guamItem);
        ogs_free(v);
        return OGS_ERROR;
    }

    ogs_sbi_parse_guami(&parsed_guami, Guami);
    ogs_sbi_discovery_option_set_guami(discovery_option, &parsed_guami);
    OpenAPI_guami_free(Guami);
    cJSON_Delete(guamItem);

    ogs_free(v);
    return OGS_OK;
}

/*
 * The features are the hexadecimal string of supportedPfcpFeatures (two characters for an octet of the UP Function
 * Features starting from octet 5); one that is not is not taken.
 * Basis: 3GPP TS 29.510 V19.8.0, clauses 6.2.3.2.3.1 and 6.1.6.2.13.
 */
void ogs_sbi_discovery_option_set_required_pfcp_features(
        ogs_sbi_discovery_option_t *discovery_option, const char *features)
{
    size_t i;

    ogs_assert(discovery_option);
    ogs_assert(features);

    ogs_assert(discovery_option->required_pfcp_features == NULL);

    if (features[0] == '\0' || strlen(features) % 2) {
        ogs_error("Invalid required-pfcp-features [%s]", features);
        return;
    }
    for (i = 0; features[i]; i++) {
        if (!isxdigit((unsigned char)features[i])) {
            ogs_error("Invalid required-pfcp-features [%s]", features);
            return;
        }
    }
    discovery_option->required_pfcp_features = ogs_strdup(features);
    ogs_assert(discovery_option->required_pfcp_features);
}

void ogs_sbi_discovery_option_set_mbsmf_serving_area(
        ogs_sbi_discovery_option_t *discovery_option, const char *serving_area)
{
    ogs_assert(discovery_option);
    ogs_assert(serving_area);

    ogs_assert(discovery_option->mbsmf_serving_area == NULL);

    discovery_option->mbsmf_serving_area = ogs_strdup(serving_area);
    ogs_assert(discovery_option->mbsmf_serving_area);
}

/*
 * The MBS sessions to discover an MB-SMF for are the JSON text of an array of MbsSessionId; the text is kept in its compact
 * form. An item has to name the MBS session by a TMGI (its MBS Service ID and PLMN) or by an SSM address (both addresses).
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
 */
int ogs_sbi_discovery_option_parse_mbs_session_id_list(
        ogs_sbi_discovery_option_t *discovery_option, char *list)
{
    char *v = NULL;
    bool ok;

    ogs_assert(discovery_option);
    ogs_assert(list);

    v = ogs_sbi_url_decode(list);
    if (!v) {
        ogs_error("ogs_sbi_url_decode() failed : mbs-session-id-list[%s]", list);
        return OGS_ERROR;
    }
    ok = discovery_option->mbs_session_id_list == NULL &&
        ogs_sbi_discovery_option_set_mbs_session_id_list(discovery_option, v);
    ogs_free(v);

    return ok ? OGS_OK : OGS_ERROR;
}

int ogs_sbi_discovery_option_parse_area_session_id(
        ogs_sbi_discovery_option_t *discovery_option, char *area_session_id)
{
    char *end = NULL;
    unsigned long id;

    ogs_assert(discovery_option);
    ogs_assert(area_session_id);

    id = strtoul(area_session_id, &end, 10);
    if (area_session_id[0] == '\0' || *end != '\0' || id > 65535) {
        ogs_error("Invalid area-session-id [%s]", area_session_id);
        return OGS_ERROR;
    }
    ogs_sbi_discovery_option_set_area_session_id(discovery_option, (uint16_t)id);

    return OGS_OK;
}

bool ogs_sbi_discovery_option_set_mbs_session_id_list(
        ogs_sbi_discovery_option_t *discovery_option, const char *list)
{
    cJSON *array = NULL, *item = NULL;
    char *text = NULL;
    bool ok = true;

    ogs_assert(discovery_option);
    ogs_assert(list);

    ogs_assert(discovery_option->mbs_session_id_list == NULL);

    array = cJSON_Parse(list);
    if (!array || !cJSON_IsArray(array) || cJSON_GetArraySize(array) < 1) {
        ogs_error("Invalid mbs-session-id-list [%s]", list);
        if (array)
            cJSON_Delete(array);
        return false;
    }
    cJSON_ArrayForEach(item, array) {
        OpenAPI_mbs_session_id_t *id = OpenAPI_mbs_session_id_parseFromJSON(item);

        if (!id || (!(id->tmgi && id->tmgi->mbs_service_id &&
                        id->tmgi->plmn_id && id->tmgi->plmn_id->mcc &&
                        id->tmgi->plmn_id->mnc) &&
                    !(id->ssm && id->ssm->source_ip_addr &&
                        id->ssm->dest_ip_addr))) {
            ogs_error("Invalid mbs-session-id-list [%s]", list);
            ok = false;
        }
        if (id)
            OpenAPI_mbs_session_id_free(id);
        if (!ok)
            break;
    }
    if (ok) {
        text = cJSON_PrintUnformatted(array);
        ogs_assert(text);
        discovery_option->mbs_session_id_list = ogs_strdup(text);
        ogs_assert(discovery_option->mbs_session_id_list);
        cJSON_free(text);
    }
    cJSON_Delete(array);

    return ok;
}

bool ogs_sbi_discovery_option_set_mbs_session_id(
        ogs_sbi_discovery_option_t *discovery_option, OpenAPI_mbs_session_id_t *id)
{
    cJSON *array = NULL, *item = NULL;
    char *text = NULL;
    bool ok;

    ogs_assert(discovery_option);
    ogs_assert(id);

    item = OpenAPI_mbs_session_id_convertToJSON(id);
    if (!item)
        return false;
    array = cJSON_CreateArray();
    ogs_assert(array);
    cJSON_AddItemToArray(array, item);
    text = cJSON_PrintUnformatted(array);
    cJSON_Delete(array);
    if (!text)
        return false;
    ok = ogs_sbi_discovery_option_set_mbs_session_id_list(
            discovery_option, text);
    cJSON_free(text);

    return ok;
}

void ogs_sbi_discovery_option_set_area_session_id(
        ogs_sbi_discovery_option_t *discovery_option, uint16_t area_session_id)
{
    ogs_assert(discovery_option);

    discovery_option->has_area_session_id = true;
    discovery_option->area_session_id = area_session_id;
}

void ogs_sbi_discovery_option_set_tai(
        ogs_sbi_discovery_option_t *discovery_option, ogs_5gs_tai_t *tai)
{
    ogs_assert(discovery_option);
    ogs_assert(tai);

    ogs_assert(discovery_option->tai_presence == false);

    memcpy(&discovery_option->tai, tai, sizeof(ogs_5gs_tai_t));
    discovery_option->tai_presence = true;
}
char *ogs_sbi_discovery_option_build_tai(
        ogs_sbi_discovery_option_t *discovery_option)
{
    OpenAPI_tai_t Tai;
    cJSON *taiItem = NULL;
    char *v = NULL;

    ogs_assert(discovery_option);
    ogs_assert(discovery_option->tai_presence);

    memset(&Tai, 0, sizeof(Tai));

    Tai.plmn_id = ogs_sbi_build_plmn_id(&discovery_option->tai.plmn_id);
    ogs_assert(Tai.plmn_id);
    Tai.tac = ogs_uint24_to_0string(discovery_option->tai.tac);
    ogs_assert(Tai.tac);

    taiItem = OpenAPI_tai_convertToJSON(&Tai);
    ogs_assert(taiItem);

    ogs_sbi_free_plmn_id(Tai.plmn_id);
    ogs_free(Tai.tac);

    v = cJSON_PrintUnformatted(taiItem);
    ogs_expect(v);
    cJSON_Delete(taiItem);

    return v;
}
int ogs_sbi_discovery_option_parse_tai(
        ogs_sbi_discovery_option_t *discovery_option, char *tai)
{
    OpenAPI_tai_t *Tai = NULL;
    ogs_5gs_tai_t parsed_tai;
    cJSON *taiItem = NULL;
    char *v = NULL;

    ogs_assert(discovery_option);
    ogs_assert(tai);

    v = ogs_sbi_url_decode(tai);
    if (!v) {
        ogs_error("ogs_sbi_url_decode() failed : tai[%s]", tai);
        return OGS_ERROR;
    }

    taiItem = cJSON_Parse(v);
    if (!taiItem) {
        ogs_error("Cannot parse tai[%s]", tai);
        ogs_free(v);
        return OGS_ERROR;
    }

    if (!cJSON_IsObject(taiItem)) {
        ogs_error("tai is not a JSON object [%s]", tai);
        cJSON_Delete(taiItem);
        ogs_free(v);
        return OGS_ERROR;
    }

    Tai = OpenAPI_tai_parseFromJSON(taiItem);
    if (!Tai) {
        ogs_error("OpenAPI_tai_parseFromJSON() failed : tai[%s]", tai);
        cJSON_Delete(taiItem);
        ogs_free(v);
        return OGS_ERROR;
    }

    memset(&parsed_tai, 0, sizeof(parsed_tai));

    if (Tai->plmn_id)
        ogs_sbi_parse_plmn_id(&parsed_tai.plmn_id, Tai->plmn_id);
    if (Tai->tac)
        parsed_tai.tac = ogs_uint24_from_string_hexadecimal(Tai->tac);

    ogs_sbi_discovery_option_set_tai(discovery_option, &parsed_tai);

    OpenAPI_tai_free(Tai);
    cJSON_Delete(taiItem);

    ogs_free(v);
    return OGS_OK;
}

void ogs_sbi_discovery_option_add_tai_list(
        ogs_sbi_discovery_option_t *discovery_option, ogs_5gs_tai_t *tai)
{
    ogs_assert(discovery_option);
    ogs_assert(tai);

    if (discovery_option->num_of_tai_list >= OGS_MAX_NUM_OF_TAI) {
        ogs_error("OVERFLOW tai-list [%d:%d]",
                discovery_option->num_of_tai_list, OGS_MAX_NUM_OF_TAI);
        return;
    }

    memcpy(&discovery_option->tai_list[discovery_option->num_of_tai_list],
            tai, sizeof(ogs_5gs_tai_t));
    discovery_option->num_of_tai_list++;
}

char *ogs_sbi_discovery_option_build_tai_list(
        ogs_sbi_discovery_option_t *discovery_option)
{
    cJSON *array = NULL, *item = NULL;
    char *v = NULL;
    int i;

    ogs_assert(discovery_option);
    ogs_assert(discovery_option->num_of_tai_list);

    array = cJSON_CreateArray();
    ogs_assert(array);

    for (i = 0; i < discovery_option->num_of_tai_list; i++) {
        OpenAPI_tai_t Tai;

        memset(&Tai, 0, sizeof(Tai));
        Tai.plmn_id = ogs_sbi_build_plmn_id(
                &discovery_option->tai_list[i].plmn_id);
        ogs_assert(Tai.plmn_id);
        Tai.tac = ogs_uint24_to_0string(discovery_option->tai_list[i].tac);
        ogs_assert(Tai.tac);

        item = OpenAPI_tai_convertToJSON(&Tai);
        ogs_assert(item);
        cJSON_AddItemToArray(array, item);

        ogs_sbi_free_plmn_id(Tai.plmn_id);
        ogs_free(Tai.tac);
    }

    v = cJSON_PrintUnformatted(array);
    ogs_expect(v);
    cJSON_Delete(array);

    return v;
}

int ogs_sbi_discovery_option_parse_tai_list(
        ogs_sbi_discovery_option_t *discovery_option, char *tai_list)
{
    cJSON *array = NULL, *item = NULL;
    ogs_5gs_tai_t parsed[OGS_MAX_NUM_OF_TAI];
    int num = 0, i;
    char *v = NULL;

    ogs_assert(discovery_option);
    ogs_assert(tai_list);

    v = ogs_sbi_url_decode(tai_list);
    if (!v) {
        ogs_error("ogs_sbi_url_decode() failed : tai-list[%s]", tai_list);
        return OGS_ERROR;
    }

    array = cJSON_Parse(v);
    ogs_free(v);
    if (!array || !cJSON_IsArray(array) ||
            cJSON_GetArraySize(array) < 1 ||
            cJSON_GetArraySize(array) > OGS_MAX_NUM_OF_TAI) {
        ogs_error("Invalid tai-list [%s]", tai_list);
        if (array)
            cJSON_Delete(array);
        return OGS_ERROR;
    }

    memset(parsed, 0, sizeof(parsed));
    cJSON_ArrayForEach(item, array) {
        OpenAPI_tai_t *Tai = cJSON_IsObject(item) ?
            OpenAPI_tai_parseFromJSON(item) : NULL;

        if (!Tai || !Tai->plmn_id || !Tai->plmn_id->mcc ||
                !Tai->plmn_id->mnc || !Tai->tac) {
            ogs_error("Invalid tai-list [%s]", tai_list);
            if (Tai)
                OpenAPI_tai_free(Tai);
            cJSON_Delete(array);
            return OGS_ERROR;
        }

        ogs_sbi_parse_plmn_id(&parsed[num].plmn_id, Tai->plmn_id);
        parsed[num].tac = ogs_uint24_from_string_hexadecimal(Tai->tac);
        num++;
        OpenAPI_tai_free(Tai);
    }
    cJSON_Delete(array);

    for (i = 0; i < num; i++)
        ogs_sbi_discovery_option_add_tai_list(discovery_option, &parsed[i]);

    return OGS_OK;
}

int ogs_sbi_discovery_option_parse_supported_features(
        ogs_sbi_discovery_option_t *discovery_option, char *features)
{
    ogs_assert(discovery_option);
    ogs_assert(features);

    discovery_option->supported_features =
        ogs_uint64_from_string_hexadecimal(features);
    if (ogs_errno == EINVAL || ogs_errno == ERANGE) {
        ogs_error("Invalid supported-features [%s]", features);
        discovery_option->supported_features = 0;
        return OGS_ERROR;
    }

    return OGS_OK;
}

void ogs_sbi_discovery_option_add_target_plmn_list(
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_plmn_id_t *target_plmn_id)
{
    ogs_assert(discovery_option);
    ogs_assert(target_plmn_id);

    ogs_assert(discovery_option->num_of_target_plmn_list <
                OGS_MAX_NUM_OF_PLMN);

    memcpy(&discovery_option->target_plmn_list[
        discovery_option->num_of_target_plmn_list],
        target_plmn_id, OGS_PLMN_ID_LEN);
    discovery_option->num_of_target_plmn_list++;
}

void ogs_sbi_discovery_option_add_requester_plmn_list(
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_plmn_id_t *requester_plmn_id)
{
    ogs_assert(discovery_option);
    ogs_assert(requester_plmn_id);

    ogs_assert(discovery_option->num_of_requester_plmn_list <
                OGS_MAX_NUM_OF_PLMN);

    memcpy(&discovery_option->requester_plmn_list[
        discovery_option->num_of_requester_plmn_list],
        requester_plmn_id, OGS_PLMN_ID_LEN);
    discovery_option->num_of_requester_plmn_list++;
}

void ogs_sbi_discovery_option_set_requester_nf_instance_fqdn(
        ogs_sbi_discovery_option_t *discovery_option, const char *fqdn)
{
    ogs_assert(discovery_option);
    ogs_assert(fqdn);

    if (discovery_option->requester_nf_instance_fqdn)
        ogs_free(discovery_option->requester_nf_instance_fqdn);
    discovery_option->requester_nf_instance_fqdn = ogs_strdup(fqdn);
    ogs_assert(discovery_option->requester_nf_instance_fqdn);
}

void ogs_sbi_discovery_option_set_nef_id(
        ogs_sbi_discovery_option_t *discovery_option, const char *nef_id)
{
    ogs_assert(discovery_option);
    ogs_assert(nef_id);

    if (discovery_option->nef_id)
        ogs_free(discovery_option->nef_id);
    discovery_option->nef_id = ogs_strdup(nef_id);
    ogs_assert(discovery_option->nef_id);
}

void ogs_sbi_discovery_option_add_requester_snssais(
        ogs_sbi_discovery_option_t *discovery_option, const ogs_s_nssai_t *s_nssai)
{
    ogs_assert(discovery_option);
    ogs_assert(s_nssai);
    ogs_assert(discovery_option->num_of_requester_snssais < OGS_MAX_NUM_OF_SLICE);

    memcpy(&discovery_option->requester_snssais[discovery_option->num_of_requester_snssais++], s_nssai, sizeof(*s_nssai));
}

void ogs_sbi_discovery_option_add_additional_snssais(
        ogs_sbi_discovery_option_t *discovery_option, const ogs_s_nssai_t *s_nssai)
{
    ogs_assert(discovery_option);
    ogs_assert(s_nssai);
    ogs_assert(discovery_option->num_of_additional_snssais < OGS_MAX_NUM_OF_SLICE);

    memcpy(&discovery_option->additional_snssais[discovery_option->num_of_additional_snssais++], s_nssai, sizeof(*s_nssai));
}

static void plmn_snssai_list_add(ogs_sbi_plmn_snssai_t *list, int *num, const ogs_plmn_id_t *plmn_id, const ogs_s_nssai_t *s_nssai)
{
    ogs_sbi_plmn_snssai_t *entry = NULL;
    int i;

    ogs_assert(list);
    ogs_assert(num);
    ogs_assert(plmn_id);
    ogs_assert(s_nssai);

    for (i = 0; i < *num; i++) {
        if (memcmp(&list[i].plmn_id, plmn_id, OGS_PLMN_ID_LEN) == 0) {
            entry = &list[i];
            break;
        }
    }
    if (!entry) {
        ogs_assert(*num < OGS_MAX_NUM_OF_PLMN);
        entry = &list[(*num)++];
        memset(entry, 0, sizeof(*entry));
        memcpy(&entry->plmn_id, plmn_id, OGS_PLMN_ID_LEN);
    }
    ogs_assert(entry->num_of_s_nssai < OGS_MAX_NUM_OF_SLICE);
    memcpy(&entry->s_nssai[entry->num_of_s_nssai++], s_nssai, sizeof(*s_nssai));
}

void ogs_sbi_discovery_option_add_plmn_specific_snssai_list(
        ogs_sbi_discovery_option_t *discovery_option, const ogs_plmn_id_t *plmn_id, const ogs_s_nssai_t *s_nssai)
{
    ogs_assert(discovery_option);
    plmn_snssai_list_add(discovery_option->plmn_specific_snssai_list,
            &discovery_option->num_of_plmn_specific_snssai_list, plmn_id, s_nssai);
}

void ogs_sbi_discovery_option_add_requester_plmn_specific_snssai_list(
        ogs_sbi_discovery_option_t *discovery_option, const ogs_plmn_id_t *plmn_id, const ogs_s_nssai_t *s_nssai)
{
    ogs_assert(discovery_option);
    plmn_snssai_list_add(discovery_option->requester_plmn_specific_snssai_list,
            &discovery_option->num_of_requester_plmn_specific_snssai_list, plmn_id, s_nssai);
}

char *ogs_sbi_discovery_option_build_plmn_list(
        ogs_plmn_id_t *plmn_list, int num_of_plmn_list)
{
    OpenAPI_list_t *PlmnList = NULL;
    OpenAPI_plmn_id_t *PlmnId = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *item = NULL;

    char *v = NULL;

    ogs_assert(plmn_list);
    ogs_assert(num_of_plmn_list);

    PlmnList = ogs_sbi_build_plmn_list(plmn_list, num_of_plmn_list);
    ogs_assert(PlmnList);

    item = cJSON_CreateArray();
    ogs_assert(item);

    OpenAPI_list_for_each(PlmnList, node) {
        PlmnId = node->data;
        if (PlmnId) {
            cJSON *PlmnIdItem = OpenAPI_plmn_id_convertToJSON(PlmnId);
            ogs_assert(PlmnIdItem);
            cJSON_AddItemToArray(item, PlmnIdItem);
        }
    }

    v = cJSON_PrintUnformatted(item);
    ogs_assert(v);

    cJSON_Delete(item);

    ogs_sbi_free_plmn_list(PlmnList);

    return v;
}

int ogs_sbi_discovery_option_parse_plmn_list(
        ogs_plmn_id_t *plmn_list, char *v)
{
    cJSON *item = NULL;
    cJSON *PlmnIdJSON = NULL;
    OpenAPI_list_t *PlmnList = NULL;
    OpenAPI_plmn_id_t *PlmnId = NULL;
    int num_of_plmn_list = -1;

    ogs_assert(v);
    ogs_assert(plmn_list);

    item = cJSON_Parse(v);
    if (!item) {
        ogs_error("Cannot parse PLMN list [%s]", v);
        return -1;
    }

    if (!cJSON_IsArray(item)) {
        ogs_error("PLMN list is not a JSON array [%s]", v);
        goto cleanup;
    }

    if (cJSON_GetArraySize(item) > OGS_MAX_NUM_OF_PLMN) {
        ogs_error("Too many PLMN IDs in list [%d:%d]",
                cJSON_GetArraySize(item), OGS_MAX_NUM_OF_PLMN);
        goto cleanup;
    }

    PlmnList = OpenAPI_list_create();
    ogs_assert(PlmnList);

    cJSON_ArrayForEach(PlmnIdJSON, item) {
        if (!cJSON_IsObject(PlmnIdJSON)) {
            ogs_error("Invalid cJSON Type in PLMN list [%s]", v);
            goto cleanup;
        }

        PlmnId = OpenAPI_plmn_id_parseFromJSON(PlmnIdJSON);
        if (!PlmnId) {
            ogs_error("OpenAPI_plmn_id_parseFromJSON() failed [%s]", v);
            goto cleanup;
        }

        OpenAPI_list_add(PlmnList, PlmnId);
    }

    num_of_plmn_list = ogs_sbi_parse_plmn_list(plmn_list, PlmnList);

cleanup:
    if (PlmnList)
        ogs_sbi_free_plmn_list(PlmnList);
    cJSON_Delete(item);

    return num_of_plmn_list;
}

/* The ExtSnssai of an S-NSSAI, with its sdRanges or its wildcardSd (ext is NULL for an S-NSSAI that has neither) */
static cJSON *ext_snssai_to_json(const ogs_s_nssai_t *s_nssai, const ogs_sbi_snssai_ext_t *ext)
{
    OpenAPI_ext_snssai_t *ExtSnssai = ogs_sbi_snssai_ext_build(s_nssai, ext);
    cJSON *json = NULL;

    ogs_assert(ExtSnssai);
    json = OpenAPI_ext_snssai_convertToJSON(ExtSnssai);
    OpenAPI_ext_snssai_free(ExtSnssai);
    return json;
}

/*
 * The S-NSSAI of an ExtSnssai (the SST, and the SD that is absent when the ExtSnssai has none) and its sdRanges or wildcardSd
 * (ext may be NULL), false when it is none
 */
static bool ext_snssai_from_json(ogs_s_nssai_t *s_nssai, ogs_sbi_snssai_ext_t *ext, cJSON *json)
{
    OpenAPI_ext_snssai_t *ExtSnssai = NULL;

    if (!cJSON_IsObject(json))
        return false;
    ExtSnssai = OpenAPI_ext_snssai_parseFromJSON(json);
    if (!ExtSnssai)
        return false;
    ogs_sbi_snssai_ext_parse(s_nssai, ext, ExtSnssai);
    OpenAPI_ext_snssai_free(ExtSnssai);
    return true;
}

char *ogs_sbi_discovery_option_build_snssai_array_ext(
        const ogs_s_nssai_t *s_nssai, const ogs_sbi_snssai_ext_t *ext, int num_of_s_nssai)
{
    cJSON *array = cJSON_CreateArray();
    char *v = NULL;
    int i;

    ogs_assert(s_nssai);
    ogs_assert(array);
    for (i = 0; i < num_of_s_nssai; i++)
        cJSON_AddItemToArray(array, ext_snssai_to_json(&s_nssai[i], ext ? &ext[i] : NULL));
    v = cJSON_PrintUnformatted(array);
    cJSON_Delete(array);
    return v;
}

char *ogs_sbi_discovery_option_build_snssai_array(const ogs_s_nssai_t *s_nssai, int num_of_s_nssai)
{
    return ogs_sbi_discovery_option_build_snssai_array_ext(s_nssai, NULL, num_of_s_nssai);
}

int ogs_sbi_discovery_option_parse_snssai_array_ext(ogs_s_nssai_t *s_nssai, ogs_sbi_snssai_ext_t *ext, int max, const char *text)
{
    cJSON *array = NULL, *item = NULL;
    char *v = NULL;
    int n = 0;

    ogs_assert(s_nssai);
    ogs_assert(text);

    v = ogs_sbi_url_decode(text);
    if (!v)
        return -1;
    array = cJSON_Parse(v);
    ogs_free(v);
    if (!array || !cJSON_IsArray(array)) {
        ogs_error("Not a JSON array of S-NSSAIs [%s]", text);
        if (array)
            cJSON_Delete(array);
        return -1;
    }
    cJSON_ArrayForEach(item, array) {
        if (n >= max || !ext_snssai_from_json(&s_nssai[n], ext ? &ext[n] : NULL, item)) {
            ogs_error("Invalid S-NSSAI in [%s]", text);
            cJSON_Delete(array);
            return -1;
        }
        n++;
    }
    cJSON_Delete(array);
    return n;
}

int ogs_sbi_discovery_option_parse_snssai_array(ogs_s_nssai_t *s_nssai, int max, const char *text)
{
    return ogs_sbi_discovery_option_parse_snssai_array_ext(s_nssai, NULL, max, text);
}

char *ogs_sbi_discovery_option_build_plmn_snssai_list(const ogs_sbi_plmn_snssai_t *list, int num)
{
    cJSON *array = cJSON_CreateArray();
    char *v = NULL;
    int i, j;

    ogs_assert(list);
    ogs_assert(array);
    for (i = 0; i < num; i++) {
        OpenAPI_plmn_id_t *PlmnId = ogs_sbi_build_plmn_id((ogs_plmn_id_t *)&list[i].plmn_id);
        cJSON *item = cJSON_CreateObject(), *plmn = NULL, *snssais = cJSON_CreateArray();

        ogs_assert(PlmnId);
        ogs_assert(item);
        ogs_assert(snssais);
        plmn = OpenAPI_plmn_id_convertToJSON(PlmnId);
        ogs_sbi_free_plmn_id(PlmnId);
        ogs_assert(plmn);
        cJSON_AddItemToObject(item, "plmnId", plmn);
        for (j = 0; j < list[i].num_of_s_nssai; j++)
            cJSON_AddItemToArray(snssais, ext_snssai_to_json(&list[i].s_nssai[j], &list[i].s_nssai_ext[j]));
        cJSON_AddItemToObject(item, "sNssaiList", snssais);
        cJSON_AddItemToArray(array, item);
    }
    v = cJSON_PrintUnformatted(array);
    cJSON_Delete(array);
    return v;
}

int ogs_sbi_discovery_option_parse_plmn_snssai_list(ogs_sbi_plmn_snssai_t *list, int max, const char *text)
{
    cJSON *array = NULL, *item = NULL;
    char *v = NULL;
    int n = 0;

    ogs_assert(list);
    ogs_assert(text);

    v = ogs_sbi_url_decode(text);
    if (!v)
        return -1;
    array = cJSON_Parse(v);
    ogs_free(v);
    if (!array || !cJSON_IsArray(array)) {
        ogs_error("Not a JSON array of PlmnSnssai [%s]", text);
        if (array)
            cJSON_Delete(array);
        return -1;
    }
    cJSON_ArrayForEach(item, array) {
        cJSON *plmn = cJSON_IsObject(item) ? cJSON_GetObjectItemCaseSensitive(item, "plmnId") : NULL;
        cJSON *snssais = cJSON_IsObject(item) ? cJSON_GetObjectItemCaseSensitive(item, "sNssaiList") : NULL;
        cJSON *one = NULL;
        OpenAPI_plmn_id_t *PlmnId = plmn ? OpenAPI_plmn_id_parseFromJSON(plmn) : NULL;

        /* plmnId and sNssaiList are mandatory (TS 29.571 PlmnSnssai) */
        if (n >= max || !PlmnId || !cJSON_IsArray(snssais)) {
            ogs_error("Invalid PlmnSnssai in [%s]", text);
            if (PlmnId)
                ogs_sbi_free_plmn_id(PlmnId);
            cJSON_Delete(array);
            return -1;
        }
        memset(&list[n], 0, sizeof(list[n]));
        ogs_sbi_parse_plmn_id(&list[n].plmn_id, PlmnId);
        ogs_sbi_free_plmn_id(PlmnId);
        cJSON_ArrayForEach(one, snssais) {
            if (list[n].num_of_s_nssai >= OGS_MAX_NUM_OF_SLICE ||
                    !ext_snssai_from_json(&list[n].s_nssai[list[n].num_of_s_nssai],
                        &list[n].s_nssai_ext[list[n].num_of_s_nssai], one)) {
                ogs_error("Invalid S-NSSAI in PlmnSnssai [%s]", text);
                cJSON_Delete(array);
                return -1;
            }
            list[n].num_of_s_nssai++;
        }
        n++;
    }
    cJSON_Delete(array);
    return n;
}

void ogs_sbi_discovery_option_set_hnrf_uri(
        ogs_sbi_discovery_option_t *discovery_option, char *hnrf_uri)
{
    ogs_assert(discovery_option);
    ogs_assert(hnrf_uri);

    ogs_assert(!discovery_option->hnrf_uri);
    discovery_option->hnrf_uri = ogs_strdup(hnrf_uri);
    ogs_assert(discovery_option->hnrf_uri);
}

void ogs_sbi_discovery_option_clear_hnrf_uri(
        ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_assert(discovery_option);
    ogs_free(discovery_option->hnrf_uri);
    discovery_option->hnrf_uri = NULL;
}


void ogs_sbi_features_from_string(const char *string, uint64_t *low, uint64_t *high)
{
    size_t length, i;

    ogs_assert(low);
    ogs_assert(high);
    *low = *high = 0;
    if (!string)
        return;

    /* the digits from the right: 16 give the low word, the next 16 the high word; the features above number 128 are not known here */
    length = strlen(string);
    for (i = 0; i < length && i < 32; i++) {
        char c = string[length - 1 - i];
        uint64_t digit;

        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        else {
            *low = *high = 0;
            return;
        }
        if (i < 16)
            *low |= digit << (4 * i);
        else
            *high |= digit << (4 * (i - 16));
    }
}

char *ogs_sbi_features_to_string(uint64_t low, uint64_t high)
{
    if (high)
        return ogs_msprintf("%llx%016llx", (unsigned long long)high, (unsigned long long)low);
    return ogs_msprintf("%llx", (unsigned long long)low);
}
