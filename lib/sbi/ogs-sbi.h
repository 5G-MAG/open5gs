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

#ifndef OGS_SBI_H
#define OGS_SBI_H

#include "crypt/ogs-crypt.h"
#include "app/ogs-app.h"

#if defined(__GNUC__)
#pragma GCC diagnostic push
#ifndef __cplusplus
#pragma GCC diagnostic ignored "-Wstrict-prototypes"
#endif
#endif

#define OGS_SBI_DISABLE_NETWORK_SERVICE_REQUEST_WHILE_ACTIVATING 1

#include "model/nf_profile.h"
#include "model/nf_group_cond.h"
#include "model/smf_info.h"
#include "model/problem_details.h"
#include "model/subscription_data.h"
#include "model/notification_data.h"
#include "model/search_result.h"
#include "model/authentication_info.h"
#include "model/authentication_info_request.h"
#include "model/authentication_info_result.h"
#include "model/authentication_subscription.h"
#include "model/confirmation_data.h"
#include "model/confirmation_data_response.h"
#include "model/auth_event.h"
#include "model/amf3_gpp_access_registration.h"
#include "model/amf3_gpp_access_registration_modification.h"
#include "model/smf_registration.h"
#include "model/access_and_mobility_subscription_data.h"
#include "model/mbs_subscription_data.h"
#include "model/smf_selection_subscription_data.h"
#include "model/ue_context_in_smf_data.h"
#include "model/sm_context_create_data.h"
#include "model/sm_context_created_data.h"
#include "model/sm_context_create_error.h"
#include "model/sm_context_update_data.h"
#include "model/sm_context_updated_data.h"
#include "model/sm_context_update_error.h"
#include "model/sm_context_release_data.h"
#include "model/sm_context_released_data.h"
#include "model/pdu_session_create_data.h"
#include "model/pdu_session_create_error.h"
#include "model/pdu_session_created_data.h"
#include "model/hsmf_update_data.h"
#include "model/hsmf_updated_data.h"
#include "model/hsmf_update_error.h"
#include "model/vsmf_update_data.h"
#include "model/vsmf_updated_data.h"
#include "model/vsmf_update_error.h"
#include "model/release_data.h"
#include "model/released_data.h"
#include "model/session_management_subscription_data.h"
#include "model/n1_n2_message_transfer_req_data.h"
#include "model/n1_n2_message_transfer_rsp_data.h"
#include "model/n1_n2_msg_txfr_failure_notification.h"
#include "model/n1_message_notification.h"
#include "model/input_data.h"
#include "model/slice_info_for_registration.h"
#include "model/default_notification_subscription.h"
#include "model/sm_context_status_notification.h"
#include "model/policy_association.h"
#include "model/am_policy_data.h"
#include "model/sm_policy_context_data.h"
#include "model/sm_policy_decision.h"
#include "model/sm_policy_data.h"
#include "model/sm_policy_delete_data.h"
#include "model/sm_policy_update_context_data.h"
#include "model/slice_info_for_pdu_session.h"
#include "model/authorized_network_slice_info.h"
#include "model/pcf_binding.h"
#include "model/pcf_binding_patch.h"
#include "model/mbs_binding_resp.h"
#include "model/pcf_mbs_binding.h"
#include "model/pcf_mbs_binding_patch.h"
#include "model/app_session_context.h"
#include "model/app_session_context_update_data_patch.h"
#include "model/policy_update.h"
#include "model/sm_policy_notification.h"
#include "model/termination_notification.h"
#include "model/termination_info.h"
#include "model/deregistration_data.h"
#include "model/sdm_subscription.h"
#include "model/modification_notification.h"
#include "model/sec_negotiate_req_data.h"
#include "model/sec_negotiate_rsp_data.h"
#include "model/patch_item.h"
#include "model/ue_authentication_ctx.h"
#include "model/ue_context_transfer_req_data.h"
#include "model/ue_context_transfer_rsp_data.h"
#include "model/ue_context_create_data.h"
#include "model/ue_context_created_data.h"
#include "model/ue_context_create_error.h"
#include "model/n2_information_notification.h"
#include "model/ue_reg_status_update_req_data.h"
#include "model/ue_reg_status_update_rsp_data.h"
#include "model/status_notification.h"
#include "model/provisioned_data_sets.h"
#include "model/subscription_data_sets.h"
#include "model/tmgi_allocate.h"
#include "model/tmgi_allocated.h"
#include "model/create_req_data.h"
#include "model/create_rsp_data.h"
#include "model/update_rsp_data.h"
#include "model/status_subscribe_req_data.h"
#include "model/status_subscribe_rsp_data.h"
#include "model/status_notify_req_data.h"
#include "model/mbs_session_subscription.h"
#include "model/mbs_ngap_ie_type.h"
#include "model/mbs_app_session_ctxt.h"
#include "model/mbs_app_session_ctxt_patch.h"
#include "model/mbs_policy_ctxt_data.h"
#include "model/mbs_policy_ctxt_data_update.h"
#include "model/mbs_policy_data.h"
#include "model/mbs_sess_pol_ctrl_data.h"
#include "model/mbs_sess_pol_data_id.h"
#include "model/id_translation_result.h"
#include "model/identity_data.h"
#include "model/gpsi_type.h"
#include "model/group_identifiers.h"
#include "model/iptv_config_data.h"
#include "model/iptv_config_data_patch.h"
#include "model/application_data_subs.h"
#include "model/application_data_change_notif.h"
#include "model/data_filter.h"
#include "model/multicast_access_control.h"
#include "model/access_right_status.h"
#include "model/charging_data_request.h"
#include "model/charging_data_response.h"
#include "model/charging_notify_request.h"
#include "model/amf_create_event_subscription.h"
#include "model/amf_created_event_subscription.h"
#include "model/amf_event_notification.h"
#include "model/amf_updated_event_subscription.h"
#include "model/context_create_req_data.h"
#include "model/context_create_rsp_data.h"
#include "model/context_status_notification.h"
#include "model/context_status_notification_response.h"
#include "model/context_status_event.h"
#include "model/context_status_event_report.h"
#include "model/context_status_event_type.h"
#include "model/context_status_notify_req_data.h"
#include "model/context_status_subscribe_req_data.h"
#include "model/context_status_subscribe_rsp_data.h"
#include "model/context_status_subscription.h"
#include "model/mbs_context_info.h"
#include "model/multicast_transport_address_change_info.h"
#include "model/qos_info.h"
#include "model/qos_flow_add_modify_request_item.h"
#include "model/qos_flow_profile.h"
#include "model/reporting_mode.h"
#include "model/arp.h"
#include "model/context_update_req_data.h"
#include "model/enable_group_reachability_req_data.h"
#include "model/enable_group_reachability_rsp_data.h"
#include "model/ue_info.h"
#include "model/reachable_ue_info.h"
#include "model/reachability_notification_data.h"
#include "model/context_update_rsp_data.h"
#include "model/context_update_action.h"
#include "model/nmbsmf_n2_mbs_sm_info.h"
#include "model/nmbsmf_context_update_req_data.h"
#include "model/nmbsmf_context_update_rsp_data.h"
#include "model/mbs_n2_message_transfer_req_data.h"
#include "model/mbs_n2_message_transfer_rsp_data.h"
#include "model/notification.h"

#include "custom/links.h"

#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#define OGS_SBI_INSIDE

#include "sbi/types.h"
#include "sbi/conv.h"
#include "sbi/pattern.h"
#include "sbi/json-patch.h"
#include "sbi/timer.h"
#include "sbi/message.h"

#include "sbi/server.h"
#include "sbi/client.h"
#include "sbi/availability.h"
#include "sbi/redirect.h"
#include "sbi/context.h"
#include "sbi/json-body.h"
#include "sbi/overload.h"

#include "sbi/nf-sm.h"

#include "sbi/nnrf-build.h"
#include "sbi/nnrf-mbsmf.h"
#include "sbi/nnrf-handler.h"
#include "sbi/nnrf-path.h"

#include "sbi/path.h"
#include "sbi/oauth2.h"

#undef OGS_SBI_INSIDE

#ifdef __cplusplus
extern "C" {
#endif

extern int __ogs_sbi_domain;

#undef OGS_LOG_DOMAIN
#define OGS_LOG_DOMAIN __ogs_sbi_domain

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_H */
