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

#if !defined(OGS_SBI_INSIDE) && !defined(OGS_SBI_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_SBI_MESSAGE_H
#define OGS_SBI_MESSAGE_H

#ifdef __cplusplus
extern "C" {
#endif

#define OGS_SBI_HTTP_PORT                           80
#define OGS_SBI_HTTPS_PORT                          443

#define OGS_SBI_HTTP_SCHEME                         "http"
#define OGS_SBI_HTTPS_SCHEME                        "https"

#define OGS_SBI_HTTP_STATUS_OK                      200
#define OGS_SBI_HTTP_STATUS_CREATED                 201 /* POST PUT */
#define OGS_SBI_HTTP_STATUS_ACCEPTED                202 /* DELETE PATCH
                                                           POST PUT */
#define OGS_SBI_HTTP_STATUS_NO_CONTENT              204 /* DELETE PATCH
                                                           POST PUT OPTIONS */
#define OGS_SBI_HTTP_STATUS_SEE_OTHER               303 /* DELETE GET
                                                           POST PUT */
#define OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT      307 /* ALL */
#define OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT      308 /* ALL */
#define OGS_SBI_HTTP_STATUS_BAD_REQUEST             400 /* ALL */ 
#define OGS_SBI_HTTP_STATUS_UNAUTHORIZED            401 /* ALL */
#define OGS_SBI_HTTP_STATUS_FORBIDDEN               403 /* ALL */
#define OGS_SBI_HTTP_STATUS_NOT_FOUND               404 /* ALL */
#define OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED      405 /* ALL */
#define OGS_SBI_HTTP_STATUS_NOT_ACCEPTABLE          406 /* GET OPTIONS */
#define OGS_SBI_HTTP_STATUS_REQUEST_TIMEOUT         408 /* ALL */
#define OGS_SBI_HTTP_STATUS_CONFLICT                409 /* PATCH POST PUT */
#define OGS_SBI_HTTP_STATUS_GONE                    410 /* ALL */
#define OGS_SBI_HTTP_STATUS_LENGTH_REQUIRED         411 /* PATCH POST
                                                           PUT OPTIONS */
#define OGS_SBI_HTTP_STATUS_PRECONDITION_FAILED     412 /* DELETE GET PATCH
                                                           POST PUT */
#define OGS_SBI_HTTP_STATUS_PAYLOAD_TOO_LARGE       413 /* PATCH POST
                                                           PUT OPTIONS */
#define OGS_SBI_HTTP_STATUS_URI_TOO_LONG            414 /* GET PUT */
#define OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE  415 /* PATCH POST
                                                           PUT OPTIONS */
#define OGS_SBI_HTTP_STATUS_UNPROCESSABLE_CONTENT    422 /* PATCH */
#define OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS       429 /* ALL */
#define OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR   500 /* ALL */
#define OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED         501 /* ALL */
#define OGS_SBI_HTTP_STATUS_BAD_GATEWAY             502 /* ALL */
#define OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE     503 /* ALL */
#define OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT         504 /* ALL */

#define OGS_SBI_HTTP_METHOD_DELETE                  "DELETE"
#define OGS_SBI_HTTP_METHOD_GET                     "GET"
#define OGS_SBI_HTTP_METHOD_PATCH                   "PATCH"
#define OGS_SBI_HTTP_METHOD_POST                    "POST"
#define OGS_SBI_HTTP_METHOD_PUT                     "PUT"
#define OGS_SBI_HTTP_METHOD_OPTIONS                 "OPTIONS"

#define OGS_SBI_API_V1                              "v1"
#define OGS_SBI_API_V1_0_0                          "1.0.0"
#define OGS_SBI_API_V2                              "v2"
#define OGS_SBI_API_V2_0_0                          "2.0.0"
/* TS 32.291 V19.7.0 clause 6.1.1 (Nchf_ConvergedCharging): the {apiVersion} "shall be "v3"" */
#define OGS_SBI_API_V3                              "v3"
#define OGS_SBI_API_V3_0_0                          "3.0.0"

#define OGS_SBI_RESOURCE_NAME_NF_INSTANCES          "nf-instances"
#define OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS         "subscriptions"
#define OGS_SBI_RESOURCE_NAME_NF_STATUS_NOTIFY      "nf-status-notify"

#define OGS_SBI_RESOURCE_NAME_UE_AUTHENTICATIONS    "ue-authentications"
#define OGS_SBI_RESOURCE_NAME_5G_AKA                "5g-aka"
#define OGS_SBI_RESOURCE_NAME_5G_AKA_CONFIRMATION   "5g-aka-confirmation"
#define OGS_SBI_RESOURCE_NAME_EAP_SESSION           "eap-session"

#define OGS_SBI_RESOURCE_NAME_AM_DATA               "am-data"
#define OGS_SBI_RESOURCE_NAME_SM_DATA               "sm-data"
/* TS 29.503 (pinned schema: lib/sbi/support/r17-20231214-openapitools-6.4.0/
 * modified/TS29503_Nudm_SDM.yaml, "/{supi}/5mbs-data") -- TS 23.247 V18.8.0
 * cl.6.4.2's own "MBS subscription data in UDM". */
#define OGS_SBI_RESOURCE_NAME_5MBS_DATA              "5mbs-data"
#define OGS_SBI_RESOURCE_NAME_PP_DATA                "pp-data"
#define OGS_SBI_RESOURCE_NAME_PP_PROFILE_DATA        "pp-profile-data"
#define OGS_SBI_RESOURCE_NAME_GROUP_DATA             "group-data"
#define OGS_SBI_RESOURCE_NAME_MBS_GROUP_MEMBERSHIP   "mbs-group-membership"
#define OGS_SBI_RESOURCE_NAME_INTERNAL               "internal"
#define OGS_SBI_RESOURCE_NAME_SMF_SELECT_DATA       "smf-select-data"
#define OGS_SBI_RESOURCE_NAME_UE_CONTEXT_IN_SMF_DATA "ue-context-in-smf-data"
#define OGS_SBI_RESOURCE_NAME_NSSAI                 "nssai"
#define OGS_SBI_RESOURCE_NAME_SMF_SELECTION_SUBSCRIPTION_DATA \
                                            "smf-selection-subscription-data"
#define OGS_SBI_RESOURCE_NAME_SDM_SUBSCRIPTIONS     "sdm-subscriptions"
/* TS 29.503 V19.7.0 clauses 6.1.3.12 and 6.1.3.20, and TS 29.505 clauses 5.2.23 and 5.2.33 */
#define OGS_SBI_RESOURCE_NAME_ID_TRANSLATION_RESULT "id-translation-result"
#define OGS_SBI_RESOURCE_NAME_GROUP_DATA            "group-data"
#define OGS_SBI_RESOURCE_NAME_GROUP_IDENTIFIERS     "group-identifiers"
#define OGS_SBI_RESOURCE_NAME_IDENTITY_DATA         "identity-data"

#define OGS_SBI_RESOURCE_NAME_SECURITY_INFORMATION  "security-information"
#define OGS_SBI_RESOURCE_NAME_GENERATE_AUTH_DATA    "generate-auth-data"
#define OGS_SBI_RESOURCE_NAME_AUTH_EVENTS           "auth-events"
#define OGS_SBI_RESOURCE_NAME_REGISTRATIONS         "registrations"
#define OGS_SBI_RESOURCE_NAME_AMF_3GPP_ACCESS       "amf-3gpp-access"
#define OGS_SBI_RESOURCE_NAME_SMF_REGISTRATIONS     "smf-registrations"

#define OGS_SBI_RESOURCE_NAME_SUBSCRIPTION_DATA     "subscription-data"
#define OGS_SBI_RESOURCE_NAME_MBS_GROUP_MEMBERSHIP  "mbs-group-membership"
#define OGS_SBI_RESOURCE_NAME_PP_DATA               "pp-data"
#define OGS_SBI_RESOURCE_NAME_AUTHENTICATION_DATA   "authentication-data"
#define OGS_SBI_RESOURCE_NAME_AUTHENTICATION_SUBSCRIPTION \
                                            "authentication-subscription"
#define OGS_SBI_RESOURCE_NAME_AUTHENTICATION_STATUS "authentication-status"
#define OGS_SBI_RESOURCE_NAME_CONTEXT_DATA          "context-data"
#define OGS_SBI_RESOURCE_NAME_PROVISIONED_DATA      "provisioned-data"
#define OGS_SBI_RESOURCE_NAME_POLICY_DATA           "policy-data"
#define OGS_SBI_RESOURCE_NAME_APPLICATION_DATA      "application-data"
#define OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA      "iptvConfigData"
#define OGS_SBI_RESOURCE_NAME_SUBS_TO_NOTIFY        "subs-to-notify"
#define OGS_SBI_RESOURCE_NAME_APPLICATION_DATA_NOTIFY "application-data-notify"
#define OGS_SBI_RESOURCE_NAME_UES                   "ues"
#define OGS_SBI_RESOURCE_NAME_MBS_SESSION_POL_DATA  "mbs-session-pol-data"
#define OGS_SBI_RESOURCE_NAME_AM_DATA               "am-data"

#define OGS_SBI_RESOURCE_NAME_SM_CONTEXTS           "sm-contexts"
#define OGS_SBI_RESOURCE_NAME_MODIFY                "modify"
#define OGS_SBI_RESOURCE_NAME_RELEASE               "release"

#define OGS_SBI_RESOURCE_NAME_PDU_SESSIONS          "pdu-sessions"
#define OGS_SBI_RESOURCE_NAME_VSMF_PDU_SESSIONS     "vsmf-pdu-session"

#define OGS_SBI_RESOURCE_NAME_SM_POLICY_NOTIFY      "sm-policy-notify"
#define OGS_SBI_RESOURCE_NAME_N1_N2_FAILURE_NOTIFY  "n1-n2-failure-notify"

#define OGS_SBI_RESOURCE_NAME_UE_CONTEXTS           "ue-contexts"
/* Namf_MT custom operation on the ueContexts collection.
 *
 * TS 29.518 V18.14.0 table 6.3.3.4.4.1-1 gives the custom operation URI as
 * "/ue-contexts/enable-group-reachability", and the OpenAPI embedded in that same version agrees.
 * The Namf_MT OpenAPI vendored under lib/sbi/support/ maps this operation onto a bare
 * "POST /ue-contexts" instead; that is the form 3GPP corrected in TS 29.518 V18.1.0 (CR 0847,
 * CP-230077, "Incorrect enable-group-reachability operation resource URI in the OpenAPI"), so the
 * specification's URI is used here rather than the vendored file's. */
#define OGS_SBI_RESOURCE_NAME_ENABLE_GROUP_REACHABILITY "enable-group-reachability"
#define OGS_SBI_RESOURCE_NAME_N1_N2_MESSAGES        "n1-n2-messages"
#define OGS_SBI_RESOURCE_NAME_TRANSFER              "transfer"
#define OGS_SBI_RESOURCE_NAME_TRANSFER_UPDATE       "transfer-update"

#define OGS_SBI_RESOURCE_NAME_SM_CONTEXT_STATUS     "sm-context-status"
#define OGS_SBI_RESOURCE_NAME_AM_POLICY_NOTIFY      "am-policy-notify"
#define OGS_SBI_RESOURCE_NAME_DEREG_NOTIFY          "dereg-notify"
#define OGS_SBI_RESOURCE_NAME_N1_MESSAGE_NOTIFY     "n1-message-notify"
#define OGS_SBI_RESOURCE_NAME_DETERMINE_LOCATION    "determine-location"
#define OGS_SBI_RESOURCE_NAME_SDMSUBSCRIPTION_NOTIFY \
                                            "sdmsubscription-notify"

#define OGS_SBI_RESOURCE_NAME_POLICIES              "policies"
#define OGS_SBI_RESOURCE_NAME_SM_POLICIES           "sm-policies"
#define OGS_SBI_RESOURCE_NAME_DELETE                "delete"
#define OGS_SBI_RESOURCE_NAME_APP_SESSIONS          "app-sessions"
#define OGS_SBI_RESOURCE_NAME_BDT_POLICIES          "bdtpolicies"
#define OGS_SBI_RESOURCE_NAME_NOTIFY                "notify"
#define OGS_SBI_RESOURCE_NAME_UPDATE                "update"
#define OGS_SBI_RESOURCE_NAME_TERMINATE             "terminate"
#define OGS_SBI_RESOURCE_NAME_EVENTS_SUBSCRIPTION   "events-subscription"

#define OGS_SBI_RESOURCE_NAME_NETWORK_SLICE_INFORMATION \
                                                    "network-slice-information"

#define OGS_SBI_RESOURCE_NAME_PCF_BINDINGS          "pcfBindings"
#define OGS_SBI_RESOURCE_NAME_PCF_MBS_BINDINGS      "pcf-mbs-bindings"

#define OGS_SBI_RESOURCE_NAME_EXCHANGE_CAPABILITY   "exchange-capability"

#define OGS_SBI_RESOURCE_NAME_TMGI                  "tmgi"
#define OGS_SBI_RESOURCE_NAME_MBS_SESSIONS          "mbs-sessions"
#define OGS_SBI_RESOURCE_NAME_MBS_POLICIES          "mbs-policies"
#define OGS_SBI_RESOURCE_NAME_MBS_SESSION_POL_DATA  "mbs-session-pol-data"
#define OGS_SBI_RESOURCE_NAME_CONTEXTS              "contexts"
#define OGS_SBI_RESOURCE_NAME_MBS_CONTEXTS          "mbs-contexts"
/* Nmbsmf_MBSSession's own ContextUpdate (TS 29.532), POST /mbs-sessions/contexts/update -- component[1]
 * of the same OGS_SBI_RESOURCE_NAME_MBS_SESSIONS resource Create/Update/Delete already use. */
#define OGS_SBI_RESOURCE_NAME_CONTEXTS              "contexts"
/* TS 32.291 V19.7.0 clause 6.1.3.1: {apiRoot}/nchf-convergedcharging/{apiVersion}/chargingdata, with the custom
 * operations .../chargingdata/{ChargingDataRef}/update and .../release */
#define OGS_SBI_RESOURCE_NAME_CHARGING_DATA         "chargingdata"
/* This MB-SMF's own callback resource for the Nchf_ConvergedCharging_Notify of the CHF (TS 32.291 V19.7.0 clause 6.1.5.2:
 * the {notifyUri} is the consumer's own), named like OGS_SBI_RESOURCE_NAME_MBS_CONTEXT_STATUS_NOTIFY */
#define OGS_SBI_RESOURCE_NAME_MBS_CHARGING_NOTIFY   "mbs-charging-notify"
#define OGS_SBI_RESOURCE_NAME_N2_MESSAGES           "n2-messages"
/* This SMF's own callback resource for Namf_MBSBroadcast_ContextStatusNotify (TS 29.518 cl.5.6.2.5) --
 * the notifyUri is caller-defined (this SMF's own choice, per namf-build.c), named to match
 * OGS_SBI_RESOURCE_NAME_NF_STATUS_NOTIFY's own "<subject>-notify" convention. */
#define OGS_SBI_RESOURCE_NAME_MBS_CONTEXT_STATUS_NOTIFY "mbs-context-status-notify"
/* This SMF's own callback resource for Namf_MBSCommunication_Notify (TS 29.518 V19.8.0 clause 5.7.2.3, table 6.6.5.1-1: the
 * notification is POSTed to the {notifyUri} the consumer gave in its N2MessageTransfer request). */
#define OGS_SBI_RESOURCE_NAME_MBS_COMM_NOTIFY       "mbs-comm-notify"
/* This SMF's own callback resource for Namf_MT_UEReachabilityInfoNotify (TS 29.518 cl.5.4.2.5.1). The
 * URI is caller-defined: the vendored TS29518_Namf_MT.yaml declares the callback path as
 * "{request.body#/reachabilityNotifyUri}", so the consumer chooses it. Named to the same
 * "<subject>-notify" convention as the resource above. */
#define OGS_SBI_RESOURCE_NAME_UE_REACHABILITY_INFO_NOTIFY "ue-reachability-info-notify"
/* This SMF's own callback resource for the notifications of Namf_EventExposure (TS 29.518 V19.8.0 clause 5.3.2.4.1: the AMF
 * POSTs an AmfEventNotification to the eventNotifyUri the consumer gave in its subscription). The URI is the consumer's own
 * choice, and carries the PDU session of the subscription in its second component. */
#define OGS_SBI_RESOURCE_NAME_MBS_AOI_NOTIFY        "mbs-aoi-notify"

#define OGS_SBI_PATCH_PATH_NF_STATUS                "/nfStatus"
#define OGS_SBI_PATCH_PATH_LOAD                     "/load"
#define OGS_SBI_PATCH_PATH_PLMN_LIST                "/plmnList"
#define OGS_SBI_PATCH_PATH_VALIDITY_TIME            "/validityTime"


#define OGS_SBI_FEATURES_IS_SET(__fEATURES, __n) \
    (__fEATURES & ((uint64_t)1 << ((__n)-1)))
#define OGS_SBI_FEATURES_SET(__fEATURES, __n) \
    __fEATURES |= ((uint64_t)1 << ((__n)-1))

/*
 * The features above number 64 of an API (TS 29.514 V19.8.0 table 5.8-1 and TS 29.512 V19.7.0 table 5.8-1 have up to number 110) are held in a
 * second word: number 65 is bit 0 of it. The hexadecimal string of the supported features has the low features in its last 16 digits.
 */
#define OGS_SBI_FEATURES_HI_IS_SET(__hI, __n) \
    ((__hI) & ((uint64_t)1 << ((__n)-65)))
#define OGS_SBI_FEATURES_HI_SET(__hI, __n) \
    (__hI) |= ((uint64_t)1 << ((__n)-65))
void ogs_sbi_features_from_string(const char *string, uint64_t *low, uint64_t *high);
char *ogs_sbi_features_to_string(uint64_t low, uint64_t high);

#define OGS_SBI_NNRF_NFM_SERVICE_MAP 1
#define OGS_SBI_NNRF_NFM_EMPTY_OBJECTS_NRF_INFO 2

#define OGS_SBI_NNRF_DISC_SERVICE_MAP 6

#define OGS_SBI_NPCF_AM_POLICY_CONTROL_SLICE_SUPPORT 1
#define OGS_SBI_NPCF_AM_POLICY_CONTROL_PENDING_TRANSACTION 2
#define OGS_SBI_NPCF_AM_POLICY_CONTROL_UE_AMBR_AUTHORIZATION 3
#define OGS_SBI_NPCF_AM_POLICY_CONTROL_DNN_REPLACEMENT_CONTROL 4
#define OGS_SBI_NPCF_AM_POLICY_CONTROL_MULTIPLE_ACCESS_TYPES 5
#define OGS_SBI_NPCF_AM_POLICY_CONTROL_WIRELINE_WIRELESS_CONVERGE 6

#define OGS_SBI_NUDR_DR_PATCH_REPORT 7   /* TS 29.504 V19.8.0 table 6.1.8-1 */
#define OGS_SBI_NUDM_PP_PATCH_REPORT 1   /* TS 29.503 V19.7.0 table 6.5.8-1 */

#define OGS_SBI_NUDM_SDM_SHARED_DATA 1
#define OGS_SBI_NUDM_SDM_IMMEDIATE_REPORT 2
#define OGS_SBI_NUDM_SDM_PATCH_REPORT 3
#define OGS_SBI_NUDM_SDM_NSSAA 4
#define OGS_SBI_NUDM_SDM_CAG_FEATURE 5
#define OGS_SBI_NUDM_SDM_LIMITED_SUBSCRIPTIONS 13

#define OGS_SBI_NPCF_SMPOLICYCONTROL_TSC 1
#define OGS_SBI_NPCF_SMPOLICYCONTROL_RES_SHARE 2
#define OGS_SBI_NPCF_SMPOLICYCONTROL_3GPP_PS_DATA_OFF 3
#define OGS_SBI_NPCF_SMPOLICYCONTROL_ADC 4
#define OGS_SBI_NPCF_SMPOLICYCONTROL_UMC 5
#define OGS_SBI_NPCF_SMPOLICYCONTROL_NET_LOC 6
#define OGS_SBI_NPCF_SMPOLICYCONTROL_RAN_NAS_CAUSE 7
#define OGS_SBI_NPCF_SMPOLICYCONTROL_PROV_AF_SIGNAL_FLOW 8
#define OGS_SBI_NPCF_SMPOLICYCONTROL_PCSCF_RESTORATION_ENHANCEMENT 9
#define OGS_SBI_NPCF_SMPOLICYCONTROL_PRA 10
#define OGS_SBI_NPCF_SMPOLICYCONTROL_RULE_VERSIONING 11
#define OGS_SBI_NPCF_SMPOLICYCONTROL_SPONSORED_CONNECTIVITY 12
#define OGS_SBI_NPCF_SMPOLICYCONTROL_RAN_SUPPORT_INFO 13
#define OGS_SBI_NPCF_SMPOLICYCONTROL_POLICY_UPDATE_WHEN_UE_SUSPENDS 14
#define OGS_SBI_NPCF_SMPOLICYCONTROL_ACCESS_TYPE_CONDITION 15
#define OGS_SBI_NPCF_SMPOLICYCONTROL_MULTI_IPV6_ADDR_PREFIX 16
#define OGS_SBI_NPCF_SMPOLICYCONTROL_SESSION_RULE_ERROR_HANDLING 17
#define OGS_SBI_NPCF_SMPOLICYCONTROL_AF_CHARGING_IDENTIFIER 18
#define OGS_SBI_NPCF_SMPOLICYCONTROL_ATSSS 19
#define OGS_SBI_NPCF_SMPOLICYCONTROL_PENDING_TRANSACTION 20
#define OGS_SBI_NPCF_SMPOLICYCONTROL_URLLC 21
#define OGS_SBI_NPCF_SMPOLICYCONTROL_MAC_ADDRESS_RANGE 22
#define OGS_SBI_NPCF_SMPOLICYCONTROL_WWC 23
#define OGS_SBI_NPCF_SMPOLICYCONTROL_QOS_MONITORING 24
#define OGS_SBI_NPCF_SMPOLICYCONTROL_AUTHORIZATION_WITH_REQUIRED_QOS 25
#define OGS_SBI_NPCF_SMPOLICYCONTROL_ENHANCED_BACKGROUND_DATA_TRANSFER 26
#define OGS_SBI_NPCF_SMPOLICYCONTROL_DN_AUTHORIZATION 27
#define OGS_SBI_NPCF_SMPOLICYCONTROL_PDU_SESSION_REL_CAUSE 28
#define OGS_SBI_NPCF_SMPOLICYCONTROL_SAME_PCF 29
#define OGS_SBI_NPCF_SMPOLICYCONTROL_ADC_MULTI_REDIRECTION 30
#define OGS_SBI_NPCF_SMPOLICYCONTROL_RESP_BASED_SESSION_REL 31
#define OGS_SBI_NPCF_SMPOLICYCONTROL_TIME_SENSITIVE_NETWORKING 32
#define OGS_SBI_NPCF_SMPOLICYCONTROL_EMDBV 33
#define OGS_SBI_NPCF_SMPOLICYCONTROL_DNN_SELECTION_MODE 34
#define OGS_SBI_NPCF_SMPOLICYCONTROL_EPS_FALLBACK_REPORT 35
#define OGS_SBI_NPCF_SMPOLICYCONTROL_POLICY_DECISION_ERROR_HANDLING 36
#define OGS_SBI_NPCF_SMPOLICYCONTROL_DDN_EVENT_POLICY_CONTROL 37
#define OGS_SBI_NPCF_SMPOLICYCONTROL_REALLOCATION_OF_CREDIT 38
#define OGS_SBI_NPCF_SMPOLICYCONTROL_DISABLE_UE_NOTIFICATION 45
#define OGS_SBI_NPCF_SMPOLICYCONTROL_ALT_QOS_PROFILES_SUPPORT_REPORT 74
#define OGS_SBI_NPCF_SMPOLICYCONTROL_PDU_SET_HANDLING 94
#define OGS_SBI_NPCF_SMPOLICYCONTROL_MPX_MEDIA 104
#define OGS_SBI_NPCF_SMPOLICYCONTROL_TRAFFIC_CHAR_CHANGE 107
#define OGS_SBI_NPCF_SMPOLICYCONTROL_EXT_QOS_R19 110

#define OGS_SBI_NPCF_POLICYAUTHORIZATION_INFLUENCE_ON_TRAFFIC_ROUTING 1
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_SPONSORED_CONNECTIVITY 2
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_MEDIA_COMPONENT_VERSIONING 3
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_URLLC 4
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_IMS_SBI 5
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_NETLOC 6
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_PROV_AF_SIGNAL_FLOW 7
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_RESOURCE_SHARING 8
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_MCPTT 9
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_MCVIDEO 10
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_PRIORITY_SHARING 11
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_MCPTT_PREEMPTION 12
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_MAC_ADDRESS_RANGE 13
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_RAN_NAS_CAUSE 14
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_ENHANCED_SUBSCRIPTION_TO_NOTIFICATION 15
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_QOS_MONITORING 16
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_AUTHORIZATION_WITH_REQUIRED_QOS 17
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_TIME_SENSITIVE_NETWORKING 18
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_PCSCF_RESTORATION_ENHANCEMENT 19
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_CHEM 20
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_FLUS 21
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_EPS_FALLBACK_REPORT 22
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_ATSSS 23
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_QOS_HINT 24
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_REALLOCATION_OF_CREDIT 25
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_ES3XX 26
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_DISABLE_UE_NOTIFICATION 27
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_PATCH_CORRECTION 28
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_ALT_SER_REQS_WITH_IND_QOS 36
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_ALT_QOS_PROFILES_SUPPORT_REPORT 43
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_PDU_SET_HANDLING 59
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_MPX_MEDIA 68
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_TRAFFIC_CHAR_CHANGE 69
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_EXT_QOS_R19 78
/* TS 29.514 V19.8.0 table 5.8-1; the L4S feature of the Npcf_SMPolicyControl is number 97, beyond the 64 features of the mask */
#define OGS_SBI_NPCF_POLICYAUTHORIZATION_L4S 63

#define OGS_SBI_NBSF_MANAGEMENT_MULTI_UE_ADDR 1
#define OGS_SBI_NBSF_MANAGEMENT_BINDING_UPDATE 2
#define OGS_SBI_NBSF_MANAGEMENT_SAME_PCF 3
#define OGS_SBI_NBSF_MANAGEMENT_ES3XX 4
#define OGS_SBI_NBSF_MANAGEMENT_EXTENDED_SAME_PCF 5

#define OGS_SBI_N32_HANDSHAKE_NFTLST 1

#define OGS_SBI_SCHEME                              ":scheme"
#define OGS_SBI_AUTHORITY                           ":authority"
#define OGS_SBI_ACCEPT                              "Accept"
#define OGS_SBI_ETAG                                "ETag"
#define OGS_SBI_IF_MATCH                            "If-Match"
#define OGS_SBI_ACCEPT_ENCODING                     "Accept-Encoding"
#define OGS_SBI_ACCEPT_PATCH                        "Accept-Patch"
#define OGS_SBI_USER_AGENT                          "User-Agent"
#define OGS_SBI_CONTENT_TYPE                        "Content-Type"
#define OGS_SBI_CONTENT_LENGTH                      "Content-Length"
#define OGS_SBI_LOCATION                            "Location"
#define OGS_SBI_RETRY_AFTER                         "Retry-After"
#define OGS_SBI_ALLOW                               "Allow"
#define OGS_SBI_EXPECT                              "Expect"
#define OGS_SBI_AUTHORIZATION                       "Authorization"
#define OGS_SBI_WWW_AUTHENTICATE                    "WWW-Authenticate"
#define OGS_SBI_RETRY_AFTER                         "Retry-After"
#define OGS_SBI_CACHE_CONTROL                       "Cache-Control"
#define OGS_SBI_PRAGMA                              "Pragma"
#define OGS_SBI_SERVER                              "Server"
#define OGS_SBI_VIA                                 "Via"
#define OGS_SBI_ETAG                                "ETag"
#define OGS_SBI_LAST_MODIFIED                       "Last-Modified"
#define OGS_SBI_AGE                                 "Age"
#define OGS_SBI_APPLICATION_TYPE                    "application"
#define OGS_SBI_APPLICATION_JSON_TYPE               "json"
#define OGS_SBI_APPLICATION_PROBLEM_TYPE            "problem+json"
#define OGS_SBI_APPLICATION_PATCH_TYPE              "json-patch+json"
#define OGS_SBI_APPLICATION_MERGE_PATCH_TYPE        "merge-patch+json"
#define OGS_SBI_APPLICATION_3GPPHAL_TYPE            "3gppHal+json"
#define OGS_SBI_APPLICATION_5GNAS_TYPE              "vnd.3gpp.5gnas"
#define OGS_SBI_APPLICATION_NGAP_TYPE               "vnd.3gpp.ngap"

#define OGS_SBI_CUSTOM_3GPP_COMMON                  "3gpp-Sbi-"
#define OGS_SBI_CUSTOM_MESSAGE_PRIORITY  \
    OGS_SBI_CUSTOM_3GPP_COMMON "Message-Priority"
#define OGS_SBI_CUSTOM_CALLBACK          \
    OGS_SBI_CUSTOM_3GPP_COMMON "Callback"
#define OGS_SBI_CUSTOM_TARGET_APIROOT    \
    OGS_SBI_CUSTOM_3GPP_COMMON "Target-apiRoot"
#define OGS_SBI_CUSTOM_ROUTING_BINDING   \
    OGS_SBI_CUSTOM_3GPP_COMMON "Routing-Binding"
#define OGS_SBI_CUSTOM_BINDING           \
    OGS_SBI_CUSTOM_3GPP_COMMON "Binding"
#define OGS_SBI_CUSTOM_DISCOVERY_COMMON  \
    OGS_SBI_CUSTOM_3GPP_COMMON "Discovery-"
#define OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_TYPE     \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_TARGET_NF_TYPE
#define OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_NF_TYPE  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_REQUESTER_NF_TYPE
#define OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_INSTANCE_ID \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_TARGET_NF_INSTANCE_ID
#define OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_NF_INSTANCE_ID \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_REQUESTER_NF_INSTANCE_ID
#define OGS_SBI_CUSTOM_DISCOVERY_SERVICE_NAMES  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_SERVICE_NAMES
#define OGS_SBI_CUSTOM_DISCOVERY_SNSSAIS  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_SNSSAIS
#define OGS_SBI_CUSTOM_DISCOVERY_DNN  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_DNN
#define OGS_SBI_CUSTOM_DISCOVERY_TAI  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_TAI
#define OGS_SBI_CUSTOM_DISCOVERY_TARGET_PLMN_LIST  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_TARGET_PLMN_LIST
#define OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_PLMN_LIST  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_REQUESTER_PLMN_LIST
#define OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_NF_INSTANCE_FQDN  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_REQUESTER_NF_INSTANCE_FQDN
#define OGS_SBI_CUSTOM_DISCOVERY_NEF_ID  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_NEF_ID
#define OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_SNSSAIS  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_REQUESTER_SNSSAIS
#define OGS_SBI_CUSTOM_DISCOVERY_ADDITIONAL_SNSSAIS  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_ADDITIONAL_SNSSAIS
#define OGS_SBI_CUSTOM_DISCOVERY_PLMN_SPECIFIC_SNSSAI_LIST  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_PLMN_SPECIFIC_SNSSAI_LIST
#define OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_PLMN_SPECIFIC_SNSSAI_LIST  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON \
        OGS_SBI_PARAM_REQUESTER_PLMN_SPECIFIC_SNSSAI_LIST
#define OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_FEATURES  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_REQUESTER_FEATURES
#define OGS_SBI_CUSTOM_DISCOVERY_GUAMI  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_GUAMI
#define OGS_SBI_CUSTOM_DISCOVERY_AMF_REGION_ID  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_AMF_REGION_ID
#define OGS_SBI_CUSTOM_DISCOVERY_AMF_SET_ID  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_AMF_SET_ID
#define OGS_SBI_CUSTOM_DISCOVERY_PREFERRED_TAI  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_PREFERRED_TAI
#define OGS_SBI_CUSTOM_DISCOVERY_PREFERRED_NF_INSTANCES  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_PREFERRED_NF_INSTANCES
#define OGS_SBI_CUSTOM_DISCOVERY_PREFERRED_LOCALITY  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_PREFERRED_LOCALITY
#define OGS_SBI_CUSTOM_DISCOVERY_PREFERRED_COLLOCATED_NF_TYPES  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_PREFERRED_COLLOCATED_NF_TYPES
#define OGS_SBI_CUSTOM_DISCOVERY_PGW_IND  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_PGW_IND
#define OGS_SBI_CUSTOM_DISCOVERY_PREFERRED_PGW_IND  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_PREFERRED_PGW_IND
#define OGS_SBI_CUSTOM_DISCOVERY_UPF_IWK_EPS_IND  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_UPF_IWK_EPS_IND
#define OGS_SBI_CUSTOM_DISCOVERY_HNRF_URI  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_HNRF_URI
#define OGS_SBI_CUSTOM_DISCOVERY_TAI_LIST  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_TAI_LIST
#define OGS_SBI_CUSTOM_DISCOVERY_SUPPORTED_FEATURES  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_SUPPORTED_FEATURES
#define OGS_SBI_CUSTOM_DISCOVERY_MBS_SESSION_ID_LIST  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_MBS_SESSION_ID_LIST
#define OGS_SBI_CUSTOM_DISCOVERY_AREA_SESSION_ID  \
    OGS_SBI_CUSTOM_DISCOVERY_COMMON OGS_SBI_PARAM_AREA_SESSION_ID
#define OGS_SBI_CUSTOM_PRODUCER_ID       \
    OGS_SBI_CUSTOM_3GPP_COMMON "Producer-Id"
#define OGS_SBI_CUSTOM_OCI               \
    OGS_SBI_CUSTOM_3GPP_COMMON "Oci"
#define OGS_SBI_CUSTOM_CLIENT_CREDENTIALS   \
    OGS_SBI_CUSTOM_3GPP_COMMON "Client-Credentials"
#define OGS_SBI_CUSTOM_NRF_URI           \
    OGS_SBI_CUSTOM_3GPP_COMMON "Nrf-Uri"
#define OGS_SBI_CUSTOM_TARGET_NF_ID      \
    OGS_SBI_CUSTOM_3GPP_COMMON "Target-Nf-Id"
#define OGS_SBI_CUSTOM_ACCESS_SCOPE      \
    OGS_SBI_CUSTOM_3GPP_COMMON "Access-Scope"
#define OGS_SBI_CUSTOM_ACCESS_TOKEN      \
    OGS_SBI_CUSTOM_3GPP_COMMON "Access-Token"
#define OGS_SBI_CUSTOM_LCI               \
    OGS_SBI_CUSTOM_3GPP_COMMON "Lci"
#define OGS_SBI_CUSTOM_SOURCE_NF_CLIENT_CREDENTIALS \
    OGS_SBI_CUSTOM_3GPP_COMMON "Source-NF-Client-Credentials"
#define OGS_SBI_CUSTOM_MAX_FORWARD_HOPS  \
    OGS_SBI_CUSTOM_3GPP_COMMON "Max-Forward-Hops"
#define OGS_SBI_CUSTOM_ORIGINATING_NETWORK_ID \
    OGS_SBI_CUSTOM_3GPP_COMMON "Originating-Network-Id"
#define OGS_SBI_CUSTOM_TARGET_NF_GROUP_ID \
    OGS_SBI_CUSTOM_3GPP_COMMON "Target-Nf-Group-Id"
#define OGS_SBI_CUSTOM_NRF_URI_CALLBACK  \
    OGS_SBI_CUSTOM_3GPP_COMMON "Nrf-Uri-Callback"
#define OGS_SBI_CUSTOM_NF_PEER_INFO      \
    OGS_SBI_CUSTOM_3GPP_COMMON "NF-Peer-Info"
#define OGS_SBI_OPTIONAL_CUSTOM_SENDER_TIMESTAMP      \
    OGS_SBI_CUSTOM_3GPP_COMMON "Sender-Timestamp"
#define OGS_SBI_OPTIONAL_CUSTOM_MAX_RSP_TIME      \
    OGS_SBI_CUSTOM_3GPP_COMMON "Max-Rsp-Time"

#define OGS_SBI_PARAM_TARGET_NF_TYPE                "target-nf-type"
#define OGS_SBI_PARAM_REQUESTER_NF_TYPE             "requester-nf-type"
#define OGS_SBI_PARAM_TARGET_NF_INSTANCE_ID         "target-nf-instance-id"
#define OGS_SBI_PARAM_REQUESTER_NF_INSTANCE_ID      "requester-nf-instance-id"
#define OGS_SBI_PARAM_SERVICE_NAMES                 "service-names"
#define OGS_SBI_PARAM_TARGET_PLMN_LIST              "target-plmn-list"
#define OGS_SBI_PARAM_REQUESTER_PLMN_LIST           "requester-plmn-list"
#define OGS_SBI_PARAM_REQUESTER_NF_INSTANCE_FQDN   "requester-nf-instance-fqdn"
#define OGS_SBI_PARAM_NEF_ID                        "nef-id"
#define OGS_SBI_PARAM_REQUESTER_SNSSAIS             "requester-snssais"
#define OGS_SBI_PARAM_ADDITIONAL_SNSSAIS            "additional-snssais"
#define OGS_SBI_PARAM_PLMN_SPECIFIC_SNSSAI_LIST     "plmn-specific-snssai-list"
#define OGS_SBI_PARAM_REQUESTER_PLMN_SPECIFIC_SNSSAI_LIST \
    "requester-plmn-specific-snssai-list"
#define OGS_SBI_PARAM_REQUESTER_FEATURES            "requester-features"

#define OGS_SBI_PARAM_NF_ID                         "nf-id"
#define OGS_SBI_PARAM_NF_TYPE                       "nf-type"
#define OGS_SBI_PARAM_LIMIT                         "limit"
#define OGS_SBI_PARAM_DNN                           "dnn"
#define OGS_SBI_PARAM_PLMN_ID                       "plmn-id"
#define OGS_SBI_PARAM_SINGLE_NSSAI                  "single-nssai"
#define OGS_SBI_PARAM_SNSSAI                        "snssai"
#define OGS_SBI_PARAM_GUAMI                         "guami"
#define OGS_SBI_PARAM_AMF_REGION_ID                 "amf-region-id"
#define OGS_SBI_PARAM_AMF_SET_ID                    "amf-set-id"
#define OGS_SBI_PARAM_PREFERRED_TAI                 "preferred-tai"
#define OGS_SBI_PARAM_PREFERRED_NF_INSTANCES        "preferred-nf-instances"
#define OGS_SBI_PARAM_PREFERRED_LOCALITY            "preferred-locality"
#define OGS_SBI_PARAM_PREFERRED_COLLOCATED_NF_TYPES "preferred-collocated-nf-types"
#define OGS_SBI_PARAM_PGW_IND                       "pgw-ind"
#define OGS_SBI_PARAM_PREFERRED_PGW_IND             "preferred-pgw-ind"
#define OGS_SBI_PARAM_UPF_IWK_EPS_IND               "upf-iwk-eps-ind"
#define OGS_SBI_PARAM_SNSSAIS                       "snssais"
#define OGS_SBI_PARAM_TAI                           "tai"
#define OGS_SBI_PARAM_TAI_LIST                      "tai-list"
#define OGS_SBI_PARAM_SUPPORTED_FEATURES            "supported-features"
#define OGS_SBI_PARAM_REQUIRED_PFCP_FEATURES        "required-pfcp-features"
#define OGS_SBI_PARAM_MBSMF_SERVING_AREA            "mbsmf-serving-area"
#define OGS_SBI_PARAM_MBS_SESSION_ID_LIST           "mbs-session-id-list"
#define OGS_SBI_PARAM_AREA_SESSION_ID               "area-session-id"
#define OGS_SBI_PARAM_SLICE_INFO_REQUEST_FOR_PDU_SESSION \
        "slice-info-request-for-pdu-session"
#define OGS_SBI_PARAM_SLICE_INFO_REQUEST_FOR_REGISTRATION \
        "slice-info-request-for-registration"
#define OGS_SBI_PARAM_FIELDS                        "fields"
#define OGS_SBI_PARAM_DATASET_NAMES                 "dataset-names"
#define OGS_SBI_PARAM_IPV4ADDR                      "ipv4Addr"
#define OGS_SBI_PARAM_IPV6PREFIX                    "ipv6Prefix"
#define OGS_SBI_PARAM_IP_DOMAIN                     "ipDomain"
#define OGS_SBI_PARAM_MAC_ADDR48                    "macAddr48"
#define OGS_SBI_PARAM_SUPP_FEAT                     "supp-feat"
#define OGS_SBI_PARAM_MBS_SESSION_ID                "mbs-session-id"
#define OGS_SBI_PARAM_CONFIG_IDS                    "config-ids"
#define OGS_SBI_PARAM_DNNS                          "dnns"
#define OGS_SBI_PARAM_SNSSAIS                       "snssais"
#define OGS_SBI_PARAM_SUPIS                         "supis"
#define OGS_SBI_PARAM_INTER_GROUP_IDS               "inter-group-ids"
#define OGS_SBI_PARAM_DATA_FILTER                   "data-filter"
#define OGS_SBI_PARAM_AF_ID                         "af-id"
#define OGS_SBI_PARAM_EXT_GROUP_ID                  "ext-group-id"
#define OGS_SBI_PARAM_INT_GROUP_ID                  "int-group-id"
#define OGS_SBI_PARAM_UE_ID_IND                     "ue-id-ind"
#define OGS_SBI_PARAM_REQUESTED_GPSI_TYPE           "requested-gpsi-type"
/* the name that the table 6.1.3.20.3.1-1 of TS 29.503 and the table 5.2.33.3.1-1 of TS 29.505 print, the OpenAPI says "ext-group-id" */
#define OGS_SBI_PARAM_EXT_GROUD_ID                  "ext-groud-id"
#define OGS_SBI_PARAM_BSF_SUPI                      "supi"
#define OGS_SBI_PARAM_BSF_GPSI                      "gpsi"
#define OGS_SBI_PARAM_HOME_PLMN_ID                  "home-plmn-id"
#define OGS_SBI_PARAM_HNRF_URI                      "hnrf-uri"

#define OGS_SBI_PARAM_FIELDS_GPSIS                       "gpsis"
#define OGS_SBI_PARAM_FIELDS_SUBSCRIBED_UE_AMBR          "subscribedUeAmbr"
#define OGS_SBI_PARAM_FIELDS_NSSAI                       "nssai"
#define OGS_SBI_PARAM_FIELDS_QMC_CONFIG_INFO             "qmcConfigInfo"
#define OGS_SBI_PARAM_FIELDS_MBSR_OPERATION_ALLOWED      "mbsrOperationAllowed"
#define OGS_SBI_PARAM_FIELDS_CAG_DATA                    "cagData"
#define OGS_SBI_MAX_NUM_OF_FIELDS                         8

#define OGS_SBI_PARAM_DATASET_NAME_AM                    "AM"
#define OGS_SBI_PARAM_DATASET_NAME_SMF_SEL               "SMF_SEL"
#define OGS_SBI_PARAM_DATASET_NAME_SM                    "SM"
#define OGS_SBI_PARAM_DATASET_NAME_MBS                   "MBS"
#define OGS_SBI_MAX_NUM_OF_DATASETNAMES                   8
#define OGS_SBI_PARAM_TMGI_LIST                     "tmgi-list"

#define OGS_SBI_CONTENT_JSON_TYPE                   \
    OGS_SBI_APPLICATION_TYPE "/" OGS_SBI_APPLICATION_JSON_TYPE
#define OGS_SBI_CONTENT_PROBLEM_TYPE                \
    OGS_SBI_APPLICATION_TYPE "/" OGS_SBI_APPLICATION_PROBLEM_TYPE
#define OGS_SBI_CONTENT_PATCH_TYPE                  \
    OGS_SBI_APPLICATION_TYPE "/" OGS_SBI_APPLICATION_PATCH_TYPE
#define OGS_SBI_CONTENT_MERGE_PATCH_TYPE            \
    OGS_SBI_APPLICATION_TYPE "/" OGS_SBI_APPLICATION_MERGE_PATCH_TYPE
#define OGS_SBI_CONTENT_FORM_TYPE                   "application/x-www-form-urlencoded"
#define OGS_SBI_CONTENT_3GPPHAL_TYPE                \
    OGS_SBI_APPLICATION_TYPE "/" OGS_SBI_APPLICATION_3GPPHAL_TYPE
#define OGS_SBI_CONTENT_5GNAS_TYPE                  \
    OGS_SBI_APPLICATION_TYPE "/" OGS_SBI_APPLICATION_5GNAS_TYPE
#define OGS_SBI_CONTENT_NGAP_TYPE                   \
    OGS_SBI_APPLICATION_TYPE "/" OGS_SBI_APPLICATION_NGAP_TYPE

#define OGS_SBI_MULTIPART_TYPE                      "multipart"
#define OGS_SBI_MULTIPART_RELATED_TYPE              "related"
#define OGS_SBI_CONTENT_MULTIPART_TYPE              \
    OGS_SBI_MULTIPART_TYPE "/" OGS_SBI_MULTIPART_RELATED_TYPE

#define OGS_SBI_CONTENT_ID                          "Content-Id"
#define OGS_SBI_CONTENT_5GNAS_SM_ID                 "5gnas-sm"
#define OGS_SBI_CONTENT_NGAP_SM_ID                  "ngap-sm"

#define OGS_SBI_CALLBACK_NSMF_PDUSESSION_UPDATE \
    "Nsmf_PDUSession_Update"
#define OGS_SBI_CALLBACK_NSMF_PDUSESSION_STATUS_NOTIFY \
    "Nsmf_PDUSession_StatusNotify"
#define OGS_SBI_CALLBACK_NUDM_SDM_NOTIFICATION \
    "Nudm_SDM_Notification"
#define OGS_SBI_CALLBACK_NUDM_UECM_DEREGISTRATION_NOTIFICATION \
    "Nudm_UECM_DeregistrationNotification"
#define OGS_SBI_CALLBACK_NUDM_UECM_PCSCF_RESTORATION_NOTIFICATION \
    "Nudm_UECM_PCSCFRestorationNotification"
#define OGS_SBI_CALLBACK_NNRF_NFMANAGEMENT_NF_STATUS_NOTIFY \
    "Nnrf_NFManagement_NFStatusNotify"
#define OGS_SBI_CALLBACK_NAMF_EVENTEXPOSURE_NOTIFY \
    "Namf_EventExposure_Notify"
#define OGS_SBI_CALLBACK_NPCF_UEPOLICYCONTROL_UPDATE_NOTIFY \
    "Npcf_UEPolicyControl_UpdateNotify"
#define OGS_SBI_CALLBACK_NNSSF_NSSAIAVAILABILITY_NOTIFICATION \
    "Nnssf_NSSAIAvailability_Notification"
#define OGS_SBI_CALLBACK_NAMF_COMMUNICATION_AMF_STATUS_CHANGE_NOTIFY \
    "Namf_Communication_AMFStatusChangeNotify"
#define OGS_SBI_CALLBACK_NGMLC_LOCATION_EVENT_NOTIFY \
    "Ngmlc_Location_EventNotify"
#define OGS_SBI_CALLBACK_NCHF_CONVERGEDCHARGING_NOTIFY \
    "Nchf_ConvergedCharging_Notify"
#define OGS_SBI_CALLBACK_NNSSAAF_NSSAA_RE_AUTHENTICATION \
    "Nnssaaf_NSSAA_ReAuthentication"
#define OGS_SBI_CALLBACK_NNSSAAF_NSSAA_REVOCATION \
    "Nnssaaf_NSSAA_Revocation"
#define OGS_SBI_CALLBACK_N5G_DDNMF_DISCOVERY_MONITOR_UPDATE_RESULT \
    "N5g-ddnmf_Discovery_MonitorUpdateResult"
#define OGS_SBI_CALLBACK_N5G_DDNMF_DISCOVERY_MATCH_INFORMATION \
    "N5g-ddnmf_Discovery_MatchInformation"
#define OGS_SBI_CALLBACK_NAMF_COMMUNICATION_ONN1N2TRANSFERFAILURE \
    "Namf_Communication_onN1N2TransferFailure"
#define OGS_SBI_CALLBACK_NMBSMF_MBSSESSION_STATUS_NOTIFY \
    "Nmbsmf_MBSSession_StatusNotify"

typedef struct ogs_sbi_header_s {
    char *method;
    char *uri;

    struct {
        char *name;
    } service;

    struct {
        char *version;
    } api;

    struct {
#define OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT 8
        char *component[OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT];
    } resource;

} ogs_sbi_header_t;

typedef struct ogs_sbi_part_s {
    char *content_id;
    char *content_type;

    ogs_pkbuf_t *pkbuf;
} ogs_sbi_part_t;

/*
 * What an ExtSnssai has beyond the S-NSSAI it carries as an ogs_s_nssai_t (TS 29.571 SnssaiExtension): the ranges of SD values of its
 * SST (sdRanges) or all of them (wildcardSd). Kept next to the S-NSSAI of the same index; all zero for an S-NSSAI without either.
 * Basis: 3GPP TS 29.571 V19.8.0, clause 5.4.4.66.
 */
#define OGS_SBI_MAX_NUM_OF_SD_RANGE 8
typedef struct ogs_sbi_snssai_ext_s {
    bool wildcard_sd;
    int num_of_sd_range;
    struct {
        uint32_t start;
        uint32_t end;
    } sd_range[OGS_SBI_MAX_NUM_OF_SD_RANGE];
} ogs_sbi_snssai_ext_t;

/*
 * The S-NSSAIs of a PLMN (TS 29.571 PlmnSnssai: plmnId and sNssaiList), as the per PLMN lists of the NF profile and of the query keep
 * them; s_nssai_ext[i] is what the ExtSnssai of s_nssai[i] has beyond its SST and SD.
 */
typedef struct ogs_sbi_plmn_snssai_s {
    ogs_plmn_id_t plmn_id;
    int num_of_s_nssai;
    ogs_s_nssai_t s_nssai[OGS_MAX_NUM_OF_SLICE];
    ogs_sbi_snssai_ext_t s_nssai_ext[OGS_MAX_NUM_OF_SLICE];
} ogs_sbi_plmn_snssai_t;

typedef struct ogs_sbi_discovery_option_s {
    char *target_nf_instance_id;
    char *requester_nf_instance_id;

    int num_of_service_names;
    OpenAPI_service_name_e service_names[OGS_SBI_MAX_NUM_OF_SERVICE_NAME];

    int num_of_snssais;
    ogs_s_nssai_t snssais[OGS_MAX_NUM_OF_SLICE];
    char *dnn;
    bool tai_presence;
    ogs_5gs_tai_t tai;

    /* the TAIs the NFs are to support all of (tai-list) */
    int num_of_tai_list;
    ogs_5gs_tai_t tai_list[OGS_MAX_NUM_OF_TAI];

    bool guami_presence;
    ogs_guami_t guami;

    /* the AMF Region and the AMF Set (amf-region-id, amf-set-id): the AMFs of that region, of that set */
    bool amf_region_id_presence;
    uint8_t amf_region_id;
    bool amf_set_id_presence;
    uint16_t amf_set_id;

    /* the NFs to prefer: those that can serve a TAI (preferred-tai), the NF instances (preferred-nf-instances: their IDs, as the
     * query has them, separated by commas) and those at a location (preferred-locality) */
    bool preferred_tai_presence;
    ogs_5gs_tai_t preferred_tai;
    char *preferred_nf_instances;
    char *preferred_locality;
    /* the collocated NF types the candidates should preferentially support (preferred-collocated-nf-types) */
    int num_of_preferred_collocated_nf_types;
    OpenAPI_collocated_nf_type_e preferred_collocated_nf_types[4];

    /* a combined SMF/PGW-C (true) or a standalone SMF (false) is to be discovered (pgw-ind), or is preferred (preferred-pgw-ind) */
    bool pgw_ind_presence;
    bool pgw_ind;
    bool preferred_pgw_ind_presence;
    bool preferred_pgw_ind;
    /*
     * Whether a UPF that supports interworking with EPS (true) or one that does not (false) is to be discovered (upf-iwk-eps-ind).
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
     */
    bool upf_iwk_eps_ind_presence;
    bool upf_iwk_eps_ind;

    int num_of_target_plmn_list;
    ogs_plmn_id_t target_plmn_list[OGS_MAX_NUM_OF_PLMN];
    int num_of_requester_plmn_list;
    ogs_plmn_id_t requester_plmn_list[OGS_MAX_NUM_OF_PLMN];

    char *hnrf_uri;

    /*
     * The information of the requester that the NRF validates the authorization parameters of the NF profiles with: its FQDN
     * (requester-nf-instance-fqdn), its S-NSSAIs (requester-snssais) and the S-NSSAIs it supports per PLMN
     * (requester-plmn-specific-snssai-list); and the S-NSSAIs that the NF discovered has to support per PLMN
     * (plmn-specific-snssai-list).
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
     */
    char *requester_nf_instance_fqdn;

    /*
     * The NEF ID of the NEF to be discovered (nef-id). The target NF type is NEF.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
     */
    char *nef_id;
    int num_of_requester_snssais;
    ogs_s_nssai_t requester_snssais[OGS_MAX_NUM_OF_SLICE];
    ogs_sbi_snssai_ext_t requester_snssais_ext[OGS_MAX_NUM_OF_SLICE];
    /*
     * The S-NSSAIs that the S-NSSAIs of the NF profiles returned have to include besides those of snssais (additional-snssais).
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
     */
    int num_of_additional_snssais;
    ogs_s_nssai_t additional_snssais[OGS_MAX_NUM_OF_SLICE];
    ogs_sbi_snssai_ext_t additional_snssais_ext[OGS_MAX_NUM_OF_SLICE];
    int num_of_requester_plmn_specific_snssai_list;
    ogs_sbi_plmn_snssai_t requester_plmn_specific_snssai_list[OGS_MAX_NUM_OF_PLMN];
    int num_of_plmn_specific_snssai_list;
    ogs_sbi_plmn_snssai_t plmn_specific_snssai_list[OGS_MAX_NUM_OF_PLMN];

    uint64_t requester_features;

    /* the features the target NF service is to support (supported-features): taken with a single service name only */
    uint64_t supported_features;

    /* the PFCP features a UPF or MB-UPF has to support (hexadecimal, as supportedPfcpFeatures), and the serving area
     * of the MB-SMF an MB-UPF is to serve */
    char *required_pfcp_features;
    char *mbsmf_serving_area;

    /* the MBS sessions an MB-SMF is to be discovered for: the JSON text of an array of MbsSessionId (each with a TMGI or an
     * SSM address), and the Area Session ID of the one MBS session of a location dependent MBS service */
    char *mbs_session_id_list;
    bool has_area_session_id;
    uint16_t area_session_id;
} ogs_sbi_discovery_option_t;

/*
 * The peers of an HTTP message, as the 3gpp-Sbi-NF-Peer-Info header gives them (TS 29.500 clause 5.2.3.2.21): the NF
 * (service) instance IDs, or the SCP, SEPP or FQDN, of the source and of the destination. An empty string is a peer
 * that is not given.
 */
#define OGS_SBI_PEER_INFO_LEN               256
typedef struct ogs_sbi_peer_info_s {
    char srcinst[OGS_SBI_PEER_INFO_LEN];
    char srcservinst[OGS_SBI_PEER_INFO_LEN];
    char srcscp[OGS_SBI_PEER_INFO_LEN];
    char srcsepp[OGS_SBI_PEER_INFO_LEN];
    char srcfqdn[OGS_SBI_PEER_INFO_LEN];
    char dstinst[OGS_SBI_PEER_INFO_LEN];
    char dstservinst[OGS_SBI_PEER_INFO_LEN];
    char dstscp[OGS_SBI_PEER_INFO_LEN];
    char dstsepp[OGS_SBI_PEER_INFO_LEN];
    char dstfqdn[OGS_SBI_PEER_INFO_LEN];
} ogs_sbi_peer_info_t;

typedef struct ogs_sbi_message_s {
    ogs_sbi_header_t h;

    struct {
        char *accept;
        char *content_encoding;
        char *content_type;
        char *location;
        char *cache_control;

        /*
         * The entity-tag that the response gives for the resource (ETag), and the one that the request holds the resource against
         * (If-Match: the value as it is on the wire, a pointer into the headers of the request).
         * Basis: 3GPP TS 29.510 V19.8.0, clauses 6.1.2.2.4 and 6.1.2.2.5.
         */
        char *etag;
        char *if_match;

        /*
         * The mandatory HTTP custom headers of TS 29.500 Table 5.2.3.2.1-1 that an NF service consumer or producer
         * sends or receives. Each is the value of the header as it goes on the wire: ogs_sbi_build_request() and
         * ogs_sbi_build_response() send the ones that are set (the direction of each is in ogs_sbi_custom_headers[]
         * of message.c), ogs_sbi_parse_request() and ogs_sbi_parse_response() give the ones that were received (a
         * pointer into the headers of the message, not a copy).
         */
        struct {
            char *callback;
            char *nrf_uri;
            char *target_nf_id;

            /* the HTTP/2 message priority, 0 (the highest) to 31 */
            bool message_priority_presence;
            int message_priority;
            char *routing_binding;
            char *binding;
            char *producer_id;
            char *oci;
            char *lci;
            char *client_credentials;
            char *source_nf_client_credentials;
            char *max_forward_hops;
            char *originating_network_id;
            char *access_scope;
            char *access_token;
            char *target_nf_group_id;
            char *nrf_uri_callback;

            /* the peers of the message (3gpp-Sbi-NF-Peer-Info); empty fields are not sent */
            ogs_sbi_peer_info_t peer_info;
        } custom;
    } http;

    struct {
        /* Discovery Parameter */
        OpenAPI_nf_type_e target_nf_type;
        OpenAPI_nf_type_e requester_nf_type;

        /* Discovery Option Parameter */
        ogs_sbi_discovery_option_t *discovery_option;

        /* URL Query Parameter */
        char *nf_id;
        OpenAPI_nf_type_e nf_type;
        int limit;
        char *dnn;
        int num_of_fields;
        char *fields[OGS_SBI_MAX_NUM_OF_FIELDS];
        int num_of_dataset_names;
        char *dataset_names[OGS_SBI_MAX_NUM_OF_DATASETNAMES];

        /* Shared memory */
        bool plmn_id_presence;
        ogs_plmn_id_t plmn_id;

        bool single_nssai_presence;
        bool snssai_presence;
        ogs_s_nssai_t s_nssai;

        bool slice_info_for_pdu_session_presence;
        /* Nnssf_NSSelection "slice-info-request-for-registration" (TS 29.531 table 6.1.3.2.3.1-1). A parsed request owns
         * it (ogs_sbi_message_free() frees it); the builder of a request keeps its own and does not free the message. */
        OpenAPI_slice_info_for_registration_t *slice_info_for_registration;
        OpenAPI_roaming_indication_e roaming_indication;
        bool home_snssai_presence;
        ogs_s_nssai_t home_snssai;

        char *ipv4addr;
        char *ipv6prefix;
        char *ip_domain;   /* Nbsf_Management query (TS 29.521 V19.7.0 table 5.3.2.3.2-1) */
        char *mac_addr48;
        char *supp_feat;
        char *bsf_supi;
        char *bsf_gpsi;
        char *mbs_session_id;   /* Nbsf_Management query "mbs-session-id", the MbsSessionId as JSON (TS 29.521 table 5.3.9.3.2-1) */

        /* Nudr_DataRepository query of the IPTV Configurations (TS 29.519 V19.9.0 table 6.2.11.3.1-1): the lists as
         * the comma separated text of the query, snssais as the JSON array of Snssai */
        char *config_ids;
        char *dnns;
        char *snssais;
        char *supis;
        char *inter_group_ids;
        /* Nudr_DataRepository query of the application data subscriptions (TS 29.519 V19.9.0 table 6.2.13.3.2-1): the DataFilter as JSON */
        char *data_filter;
        /* Nudm_SDM and Nudr_DataRepository query of the identifiers (TS 29.503 V19.7.0 tables 6.1.3.12.3.1-1 and
         * 6.1.3.20.3.1-1, TS 29.505 table 5.2.33.3.1-1): the AF, and the External Group ID */
        char *af_id;
        char *ext_group_id;
        char *int_group_id;
        char *ue_id_ind;        /* "true" or "false" */
        char *requested_gpsi_type;  /* GpsiType, "MSISDN" or "EXT_ID" (TS 29.503 V19.7.0 table 6.1.3.12.3.1-1) */

        bool home_plmn_id_presence;
        ogs_plmn_id_t home_plmn_id;
        bool tai_presence;
        ogs_5gs_tai_t tai;

        OpenAPI_list_t *tmgi_list;
        bool tmgi_list_incorrect;   /* the tmgi-list query parameter is there, but is not an array of Tmgi objects */
    } param;

    int res_status;

    OpenAPI_nf_profile_t *NFProfile;
    OpenAPI_problem_details_t *ProblemDetails;
    OpenAPI_list_t *PatchItemList;

    OpenAPI_subscription_data_t *SubscriptionData;
    OpenAPI_notification_data_t *NotificationData;
    OpenAPI_search_result_t *SearchResult;
    OpenAPI_authentication_info_t *AuthenticationInfo;
    OpenAPI_authentication_info_request_t *AuthenticationInfoRequest;
    OpenAPI_authentication_info_result_t *AuthenticationInfoResult;
    OpenAPI_authentication_subscription_t *AuthenticationSubscription;
    OpenAPI_ue_authentication_ctx_t *UeAuthenticationCtx;
    OpenAPI_confirmation_data_t *ConfirmationData;
    OpenAPI_confirmation_data_response_t *ConfirmationDataResponse;
    OpenAPI_auth_event_t *AuthEvent;
    OpenAPI_amf3_gpp_access_registration_t *Amf3GppAccessRegistration;
    OpenAPI_amf3_gpp_access_registration_modification_t
        *Amf3GppAccessRegistrationModification;
    OpenAPI_provisioned_data_sets_t *ProvisionedDataSets;
    OpenAPI_subscription_data_sets_t *SubscriptionDataSets;
    OpenAPI_nssai_t *Nssai;
    OpenAPI_access_and_mobility_subscription_data_t
        *AccessAndMobilitySubscriptionData;
    /* TS 23.247 V18.8.0 cl.6.4.2, "MBS subscription data in UDM" --
     * Nudm_SDM_Get response body, singular object (like
     * AccessAndMobilitySubscriptionData above), not a list. */
    OpenAPI_mbs_subscription_data_t *MbsSubscriptionData;
    OpenAPI_smf_selection_subscription_data_t *SmfSelectionSubscriptionData;
    OpenAPI_ue_context_in_smf_data_t *UeContextInSmfData;
    OpenAPI_sm_context_create_data_t *SmContextCreateData;
    OpenAPI_sm_context_created_data_t *SmContextCreatedData;
    OpenAPI_sm_context_create_error_t *SmContextCreateError;
    OpenAPI_sm_context_update_data_t *SmContextUpdateData;
    OpenAPI_sm_context_updated_data_t *SmContextUpdatedData;
    OpenAPI_sm_context_update_error_t *SmContextUpdateError;
    OpenAPI_sm_context_release_data_t *SmContextReleaseData;
    OpenAPI_sm_context_released_data_t *SmContextReleasedData;
    OpenAPI_pdu_session_create_data_t *PduSessionCreateData;
    OpenAPI_pdu_session_created_data_t *PduSessionCreatedData;
    OpenAPI_pdu_session_create_error_t *PduSessionCreateError;
    OpenAPI_hsmf_update_data_t *HsmfUpdateData;
    OpenAPI_hsmf_updated_data_t *HsmfUpdatedData;
    OpenAPI_hsmf_update_error_t *HsmfUpdateError;
    OpenAPI_vsmf_update_data_t *VsmfUpdateData;
    OpenAPI_vsmf_updated_data_t *VsmfUpdatedData;
    OpenAPI_vsmf_update_error_t *VsmfUpdateError;
    OpenAPI_release_data_t *ReleaseData;
    OpenAPI_released_data_t *ReleasedData;
    OpenAPI_status_notification_t *StatusNotification;
    OpenAPI_list_t *SessionManagementSubscriptionDataList;
    OpenAPI_n1_n2_message_transfer_req_data_t *N1N2MessageTransferReqData;
    OpenAPI_n1_n2_message_transfer_rsp_data_t *N1N2MessageTransferRspData;
    OpenAPI_n1_n2_msg_txfr_failure_notification_t
        *N1N2MsgTxfrFailureNotification;
    OpenAPI_n1_message_notification_t *N1MessageNotification;
    OpenAPI_input_data_t *InputData;    /* Nlmf_Location DetermineLocation request (subset, see model/input_data.h) */
    OpenAPI_sm_context_status_notification_t *SmContextStatusNotification;
    OpenAPI_policy_association_request_t *PolicyAssociationRequest;
    OpenAPI_policy_association_t *PolicyAssociation;
    OpenAPI_policy_update_t *PolicyUpdate;
    OpenAPI_am_policy_data_t *AmPolicyData;
    OpenAPI_sm_policy_context_data_t *SmPolicyContextData;
    OpenAPI_sm_policy_decision_t *SmPolicyDecision;
    OpenAPI_sm_policy_data_t *SmPolicyData;
    OpenAPI_sm_policy_delete_data_t *SmPolicyDeleteData;
    OpenAPI_sm_policy_update_context_data_t *SmPolicyUpdateContextData;
    OpenAPI_authorized_network_slice_info_t *AuthorizedNetworkSliceInfo;
    OpenAPI_pcf_binding_t *PcfBinding;
    OpenAPI_pcf_binding_patch_t *PcfBindingPatch;
    OpenAPI_pcf_mbs_binding_t *PcfMbsBinding;
    OpenAPI_pcf_mbs_binding_patch_t *PcfMbsBindingPatch;
    OpenAPI_list_t *PcfMbsBindingList;      /* the array(PcfMbsBinding) of a GET answer, of OpenAPI_pcf_mbs_binding_t */
    OpenAPI_app_session_context_t *AppSessionContext;
    OpenAPI_app_session_context_update_data_patch_t
        *AppSessionContextUpdateDataPatch;
    OpenAPI_termination_info_t *TerminationInfo;
    OpenAPI_sm_policy_notification_t *SmPolicyNotification;
    OpenAPI_termination_notification_t *TerminationNotification;
    OpenAPI_deregistration_data_t *DeregistrationData;
    OpenAPI_sdm_subscription_t *SDMSubscription;
    OpenAPI_modification_notification_t *ModificationNotification;
    OpenAPI_smf_registration_t *SmfRegistration;
    OpenAPI_sec_negotiate_req_data_t *SecNegotiateReqData;
    OpenAPI_sec_negotiate_rsp_data_t *SecNegotiateRspData;
    OpenAPI_ue_context_transfer_req_data_t *UeContextTransferReqData;
    OpenAPI_ue_context_transfer_rsp_data_t *UeContextTransferRspData;
    OpenAPI_ue_context_create_data_t *UeContextCreateData;
    OpenAPI_ue_context_created_data_t *UeContextCreatedData;
    OpenAPI_ue_context_create_error_t *UeContextCreateError;
    OpenAPI_n2_information_notification_t *N2InformationNotification;
    OpenAPI_ue_reg_status_update_req_data_t *UeRegStatusUpdateReqData;
    OpenAPI_ue_reg_status_update_rsp_data_t *UeRegStatusUpdateRspData;
    OpenAPI_tmgi_allocate_t *TmgiAllocate;
    OpenAPI_tmgi_allocated_t *TmgiAllocated;
    OpenAPI_create_req_data_t *CreateReqData;
    OpenAPI_create_rsp_data_t *CreateRspData;
    OpenAPI_update_rsp_data_t *UpdateRspData;
    OpenAPI_status_subscribe_req_data_t *StatusSubscribeReqData;
    OpenAPI_status_subscribe_rsp_data_t *StatusSubscribeRspData;
    OpenAPI_mbs_session_subscription_t *MbsSessionSubscription;
    OpenAPI_status_notify_req_data_t *StatusNotifyReqData;
    /* Nmbsmf_MBSSession ContextStatusSubscribe and ContextStatusNotify (TS 29.532 V19.3.0 cl. 5.3.2.9 to 5.3.2.11) */
    OpenAPI_context_status_subscribe_req_data_t *ContextStatusSubscribeReqData;
    OpenAPI_context_status_subscribe_rsp_data_t *ContextStatusSubscribeRspData;
    OpenAPI_context_status_subscription_t *ContextStatusSubscription;
    OpenAPI_context_status_notify_req_data_t *ContextStatusNotifyReqData;
    OpenAPI_context_create_req_data_t *ContextCreateReqData;
    OpenAPI_context_create_rsp_data_t *ContextCreateRspData;
    OpenAPI_context_status_notification_t *ContextStatusNotification;
    OpenAPI_context_status_notification_response_t *ContextStatusNotificationResponse;
    OpenAPI_context_update_req_data_t *ContextUpdateReqData;
    OpenAPI_context_update_rsp_data_t *ContextUpdateRspData;
    /* Nmbsmf_MBSSession's own ContextUpdate (TS 29.532), a schema distinct from
     * Namf_MBSBroadcast's ContextUpdateReqData/RspData above despite the shared 3GPP name --
     * see 384da394e's own account of the two colliding under one generated identifier. */
    OpenAPI_nmbsmf_context_update_req_data_t *NmbsmfContextUpdateReqData;
    OpenAPI_nmbsmf_context_update_rsp_data_t *NmbsmfContextUpdateRspData;
    OpenAPI_mbs_n2_message_transfer_req_data_t *MbsN2MessageTransferReqData;
    OpenAPI_mbs_n2_message_transfer_rsp_data_t *MbsN2MessageTransferRspData;
    /* Namf_MBSCommunication_Notify (TS 29.518 V19.8.0 clause 5.7.2.3), the body of a POST to the notifyUri */
    OpenAPI_notification_t *MbsCommNotification;
    OpenAPI_mbs_policy_ctxt_data_t *MbsPolicyCtxtData;
    OpenAPI_mbs_policy_ctxt_data_update_t *MbsPolicyCtxtDataUpdate;
    OpenAPI_mbs_policy_data_t *MbsPolicyData;
    OpenAPI_mbs_sess_pol_ctrl_data_t *MbsSessPolCtrlData;
    OpenAPI_id_translation_result_t *IdTranslationResult;
    OpenAPI_identity_data_t *IdentityData;
    OpenAPI_group_identifiers_t *GroupIdentifiers;
    OpenAPI_iptv_config_data_t *IptvConfigData;
    OpenAPI_iptv_config_data_patch_t *IptvConfigDataPatch;
    OpenAPI_list_t *IptvConfigDataList;     /* IptvConfigData, the answer to the query of the IPTV Configurations */
    /* The subscriptions to notification of application data modification (TS 29.519 V19.9.0 clauses 6.2.13, 6.2.14 and 6.3.4) */
    OpenAPI_application_data_subs_t *ApplicationDataSubs;
    OpenAPI_list_t *ApplicationDataSubsList;            /* ApplicationDataSubs, the answer to the query of the subscriptions */
    OpenAPI_list_t *ApplicationDataChangeNotifList;     /* ApplicationDataChangeNotif, the body of the notification */
    OpenAPI_mbs_app_session_ctxt_t *MbsAppSessionCtxt;
    OpenAPI_mbs_app_session_ctxt_patch_t *MbsAppSessionCtxtPatch;
    OpenAPI_charging_data_request_t *ChargingDataRequest;
    OpenAPI_charging_data_response_t *ChargingDataResponse;
    OpenAPI_charging_notify_request_t *ChargingNotifyRequest;
    OpenAPI_amf_create_event_subscription_t *AmfCreateEventSubscription;
    OpenAPI_amf_created_event_subscription_t *AmfCreatedEventSubscription;
    OpenAPI_amf_updated_event_subscription_t *AmfUpdatedEventSubscription;
    OpenAPI_amf_event_notification_t *AmfEventNotification;
    /* The members that MbsExtProblemDetails adds to a problem details body, as one JSON object; NULL when it has none:
     * accMbsServInfo and accMaxMbsBw (Npcf_MBSPolicyControl, TS 29.537) or pcfFqdn and pcfIpEndPoints
     * (Nbsf_Management, TS 29.521). */
    cJSON *AcceptableMbsServInfo;
    OpenAPI_enable_group_reachability_req_data_t *EnableGroupReachabilityReqData;
    OpenAPI_enable_group_reachability_rsp_data_t *EnableGroupReachabilityRspData;
    OpenAPI_reachability_notification_data_t *ReachabilityNotificationData;

    ogs_sbi_links_t *links;

/*
 * TS 29.518 V18.14.0 Table 6.5.6.2.4-1 (ContextStatusNotification): the row n2MbsSmInfoList is "array(N2MbsSmInfo)",
 * "O", cardinality "1..10". Tables 6.5.6.2.3-1, 6.5.6.2.6-1 and 6.5.6.2.10-1 give the same, and the OpenAPI schema has
 * "maxItems: 10" for each of the four. Each entry refers to one binary part.
 */
#define OGS_SBI_MAX_NUM_OF_N2_MBS_SM_INFO 10
/* The parts of a multipart message: its JSON root part and one binary part for each n2MbsSmInfoList entry */
#define OGS_SBI_MAX_NUM_OF_PART (1 + OGS_SBI_MAX_NUM_OF_N2_MBS_SM_INFO)
    int num_of_part;
    ogs_sbi_part_t part[OGS_SBI_MAX_NUM_OF_PART];
} ogs_sbi_message_t;

typedef struct ogs_sbi_http_message_s {
    ogs_hash_t *params;
    ogs_hash_t *headers;

    char *content;
    size_t content_length;

    int num_of_part;
    ogs_sbi_part_t part[OGS_SBI_MAX_NUM_OF_PART];
} ogs_sbi_http_message_t;

typedef struct ogs_sbi_request_s {
    ogs_lnode_t lnode;

    ogs_sbi_header_t h;
    ogs_sbi_http_message_t http;

    /* Used in microhttpd */
    bool suspended;
    bool too_large;
    struct {
        ogs_poll_t *write;
    } poll;

    /* Set by the server: the request arrived over a TLS connection */
    bool tls;
} ogs_sbi_request_t;

typedef struct ogs_sbi_response_s {
    ogs_sbi_header_t h;
    ogs_sbi_http_message_t http;

    int status;
} ogs_sbi_response_t;

void ogs_sbi_message_init(int num_of_request_pool, int num_of_response_pool);
void ogs_sbi_message_final(void);

void ogs_sbi_message_free(ogs_sbi_message_t *message);

ogs_sbi_request_t *ogs_sbi_request_new(void);
void ogs_sbi_request_free(ogs_sbi_request_t *request);
ogs_sbi_request_t *ogs_sbi_build_request(ogs_sbi_message_t *message);
int ogs_sbi_parse_request(
        ogs_sbi_message_t *message, ogs_sbi_request_t *request);

ogs_sbi_response_t *ogs_sbi_response_new(void);
void ogs_sbi_response_free(ogs_sbi_response_t *response);
ogs_sbi_response_t *ogs_sbi_build_response(
        ogs_sbi_message_t *message, int status);
int ogs_sbi_parse_response(
        ogs_sbi_message_t *message, ogs_sbi_response_t *response);

/* The value of the 3gpp-Sbi-NF-Peer-Info header: parsed into \p info (false when it is not of the form of the clause),
 * and built from it (the string is to be freed; NULL when no peer is given). */
bool ogs_sbi_peer_info_parse(ogs_sbi_peer_info_t *info, const char *value);
char *ogs_sbi_peer_info_build(const ogs_sbi_peer_info_t *info);

/* The destination of a request, in its 3gpp-Sbi-NF-Peer-Info header: the NF instance \p nf_instance_id; or the FQDN
 * \p fqdn when the instance is not known. An instance that the header already has is kept. */
void ogs_sbi_request_set_peer_destination(
        ogs_sbi_request_t *request, const char *nf_instance_id, const char *fqdn);
/* The peers of the response to \p request in the 3gpp-Sbi-NF-Peer-Info header of the response: the source is this NF
 * instance, the destination the source of the request (and the FQDN, SCP and SEPP of the request, swapped). */
void ogs_sbi_response_set_peer_info(
        ogs_sbi_response_t *response, ogs_sbi_request_t *request);
/* The SCP or the SEPP that a request is sent to (its FQDN), as the destination of the request in its header, and
 * the headers that go with it: 3gpp-Sbi-Access-Scope to an SCP, 3gpp-Sbi-Originating-Network-Id to a SEPP. */
void ogs_sbi_request_set_next_hop(
        ogs_sbi_request_t *request, bool sepp, const char *fqdn);

#define ogs_sbi_header_set(ht, key, val) \
    ogs_hash_set(ht, ogs_strdup(key), strlen(key), ogs_strdup(val))
#define ogs_sbi_header_get(ht, key) \
    ogs_hash_get(ht, key, strlen(key))
/* The value of a header field, whatever the case of its name: HTTP/2 has the names in lower case */
const char *ogs_sbi_header_find(ogs_hash_t *ht, const char *key);
/* Set a header field in place of the one with the same name, if there is one; val can be NULL to remove it */
void ogs_sbi_header_replace(ogs_hash_t *ht, const char *key, const char *val);

ogs_pkbuf_t *ogs_sbi_find_part_by_content_id(
        ogs_sbi_message_t *message, char *content_id);

int ogs_sbi_parse_header(ogs_sbi_message_t *message, ogs_sbi_header_t *header);
void ogs_sbi_header_free(ogs_sbi_header_t *h);

void ogs_sbi_http_hash_free(ogs_hash_t *hash);

ogs_sbi_discovery_option_t *ogs_sbi_discovery_option_new(void);
void ogs_sbi_discovery_option_free(
        ogs_sbi_discovery_option_t *discovery_option);

void ogs_sbi_discovery_option_set_target_nf_instance_id(
        ogs_sbi_discovery_option_t *discovery_option,
        char *target_nf_instance_id);
void ogs_sbi_discovery_option_set_requester_nf_instance_id(
        ogs_sbi_discovery_option_t *discovery_option,
        char *requester_nf_instance_id);
void ogs_sbi_discovery_option_set_dnn(
        ogs_sbi_discovery_option_t *discovery_option, char *dnn);

void ogs_sbi_discovery_option_add_service_names(
        ogs_sbi_discovery_option_t *discovery_option,
        OpenAPI_service_name_e service_name);
char *ogs_sbi_discovery_option_build_service_names(
        ogs_sbi_discovery_option_t *discovery_option);
int ogs_sbi_discovery_option_parse_service_names(
        ogs_sbi_discovery_option_t *discovery_option,
        char *service_names);

void ogs_sbi_discovery_option_add_snssais(
        ogs_sbi_discovery_option_t *discovery_option, ogs_s_nssai_t *s_nssai);
/*
 * The S-NSSAIs of a query parameter as the text of a JSON array of ExtSnssai (requester-snssais), and the S-NSSAIs per PLMN as
 * the text of a JSON array of PlmnSnssai (plmn-specific-snssai-list and requester-plmn-specific-snssai-list). The parse functions
 * give the number of entries, or -1 when the text is not what the type says.
 */
char *ogs_sbi_discovery_option_build_snssai_array(const ogs_s_nssai_t *s_nssai, int num_of_s_nssai);
int ogs_sbi_discovery_option_parse_snssai_array(ogs_s_nssai_t *s_nssai, int max, const char *text);
/* The same with the sdRanges and the wildcardSd of each ExtSnssai (ext[i] for s_nssai[i]; ext may be NULL) */
char *ogs_sbi_discovery_option_build_snssai_array_ext(
        const ogs_s_nssai_t *s_nssai, const ogs_sbi_snssai_ext_t *ext, int num_of_s_nssai);
int ogs_sbi_discovery_option_parse_snssai_array_ext(ogs_s_nssai_t *s_nssai, ogs_sbi_snssai_ext_t *ext, int max, const char *text);
char *ogs_sbi_discovery_option_build_plmn_snssai_list(const ogs_sbi_plmn_snssai_t *list, int num);
int ogs_sbi_discovery_option_parse_plmn_snssai_list(ogs_sbi_plmn_snssai_t *list, int max, const char *text);

char *ogs_sbi_discovery_option_build_snssais(
        ogs_sbi_discovery_option_t *discovery_option);
int ogs_sbi_discovery_option_parse_snssais(
        ogs_sbi_discovery_option_t *discovery_option, char *snssais);

void ogs_sbi_discovery_option_set_guami(
        ogs_sbi_discovery_option_t *discovery_option, ogs_guami_t *guami);
char *ogs_sbi_discovery_option_build_guami(
        ogs_sbi_discovery_option_t *discovery_option);
int ogs_sbi_discovery_option_parse_guami(
        ogs_sbi_discovery_option_t *discovery_option, char *guami);

void ogs_sbi_discovery_option_set_preferred_tai(
        ogs_sbi_discovery_option_t *discovery_option, ogs_5gs_tai_t *tai);
char *ogs_sbi_discovery_option_build_preferred_tai(ogs_sbi_discovery_option_t *discovery_option);
int ogs_sbi_discovery_option_parse_preferred_tai(ogs_sbi_discovery_option_t *discovery_option, char *tai);
/* the NF instance IDs, separated by commas; the option keeps a copy of them */
void ogs_sbi_discovery_option_set_preferred_nf_instances(ogs_sbi_discovery_option_t *discovery_option, const char *ids);
bool ogs_sbi_discovery_option_is_preferred_nf_instance(ogs_sbi_discovery_option_t *discovery_option, const char *nf_instance_id);
void ogs_sbi_discovery_option_set_preferred_locality(ogs_sbi_discovery_option_t *discovery_option, const char *locality);
/* The collocated NF types, as the text of the query parameter (the names separated by commas): a text with a name that is not one is refused */
int ogs_sbi_discovery_option_parse_preferred_collocated_nf_types(ogs_sbi_discovery_option_t *discovery_option, const char *text);
void ogs_sbi_discovery_option_add_preferred_collocated_nf_type(
        ogs_sbi_discovery_option_t *discovery_option, OpenAPI_collocated_nf_type_e type);
char *ogs_sbi_discovery_option_build_preferred_collocated_nf_types(ogs_sbi_discovery_option_t *discovery_option);
void ogs_sbi_discovery_option_set_pgw_ind(ogs_sbi_discovery_option_t *discovery_option, bool pgw_ind);
void ogs_sbi_discovery_option_set_preferred_pgw_ind(ogs_sbi_discovery_option_t *discovery_option, bool preferred_pgw_ind);
void ogs_sbi_discovery_option_set_upf_iwk_eps_ind(ogs_sbi_discovery_option_t *discovery_option, bool upf_iwk_eps_ind);
/* the value of a query parameter that is a boolean: "true" or "false" */
int ogs_sbi_discovery_option_parse_boolean(const char *text, bool *value);

void ogs_sbi_discovery_option_set_amf_region_id(
        ogs_sbi_discovery_option_t *discovery_option, uint8_t amf_region_id);
void ogs_sbi_discovery_option_set_amf_set_id(
        ogs_sbi_discovery_option_t *discovery_option, uint16_t amf_set_id);
/* The text of the AmfRegionId (two hexadecimal digits) and of the AmfSetId (three, of the 10 bits of the set) as the query has it,
 * as a new string; and their parsing, which refuses a text that is not of that form */
char *ogs_sbi_discovery_option_build_amf_region_id(ogs_sbi_discovery_option_t *discovery_option);
char *ogs_sbi_discovery_option_build_amf_set_id(ogs_sbi_discovery_option_t *discovery_option);
int ogs_sbi_discovery_option_parse_amf_region_id(ogs_sbi_discovery_option_t *discovery_option, const char *text);
int ogs_sbi_discovery_option_parse_amf_set_id(ogs_sbi_discovery_option_t *discovery_option, const char *text);

void ogs_sbi_discovery_option_set_required_pfcp_features(
        ogs_sbi_discovery_option_t *discovery_option, const char *features);
void ogs_sbi_discovery_option_set_mbsmf_serving_area(
        ogs_sbi_discovery_option_t *discovery_option, const char *serving_area);
/* \p list is the JSON text of an array of MbsSessionId; a list that is not one, or has an item with neither a TMGI nor an SSM
 * address, is not taken. Returns false then. */
bool ogs_sbi_discovery_option_set_mbs_session_id_list(
        ogs_sbi_discovery_option_t *discovery_option, const char *list);
/* The list of the one MBS session \p id (a TMGI or an SSM address). Returns false when it is neither. */
bool ogs_sbi_discovery_option_set_mbs_session_id(
        ogs_sbi_discovery_option_t *discovery_option, OpenAPI_mbs_session_id_t *id);
void ogs_sbi_discovery_option_set_area_session_id(
        ogs_sbi_discovery_option_t *discovery_option, uint16_t area_session_id);
void ogs_sbi_discovery_option_set_tai(
        ogs_sbi_discovery_option_t *discovery_option, ogs_5gs_tai_t *tai);
char *ogs_sbi_discovery_option_build_tai(
        ogs_sbi_discovery_option_t *discovery_option);
/* The value of a 3gpp-Sbi-Discovery-mbs-session-id-list or 3gpp-Sbi-Discovery-area-session-id header of a request to the SCP: the
 * same text as the discovery parameter (a percent-encoded one is decoded). OGS_ERROR when the value is not that of the parameter. */
int ogs_sbi_discovery_option_parse_mbs_session_id_list(
        ogs_sbi_discovery_option_t *discovery_option, char *list);
int ogs_sbi_discovery_option_parse_area_session_id(
        ogs_sbi_discovery_option_t *discovery_option, char *area_session_id);
int ogs_sbi_discovery_option_parse_tai(
        ogs_sbi_discovery_option_t *discovery_option, char *tai);

/* The tai-list parameter: the JSON array of Tai, up to OGS_MAX_NUM_OF_TAI (the parse takes a percent-encoded value as well) */
void ogs_sbi_discovery_option_add_tai_list(
        ogs_sbi_discovery_option_t *discovery_option, ogs_5gs_tai_t *tai);
char *ogs_sbi_discovery_option_build_tai_list(
        ogs_sbi_discovery_option_t *discovery_option);
int ogs_sbi_discovery_option_parse_tai_list(
        ogs_sbi_discovery_option_t *discovery_option, char *tai_list);

/* The supported-features parameter: the SupportedFeatures string, hexadecimal as the features are in an NF profile */
int ogs_sbi_discovery_option_parse_supported_features(
        ogs_sbi_discovery_option_t *discovery_option, char *features);

void ogs_sbi_discovery_option_add_target_plmn_list(
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_plmn_id_t *target_plmn_id);
void ogs_sbi_discovery_option_add_requester_plmn_list(
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_plmn_id_t *requester_plmn_id);

char *ogs_sbi_discovery_option_build_plmn_list(
        ogs_plmn_id_t *plmn_list, int num_of_plmn_list);
int ogs_sbi_discovery_option_parse_plmn_list(
        ogs_plmn_id_t *plmn_list, char *v);

/*
 * The information of the requester and the per PLMN S-NSSAIs of the query (requester-nf-instance-fqdn, requester-snssais,
 * plmn-specific-snssai-list, requester-plmn-specific-snssai-list). The S-NSSAI of the two per PLMN lists is added to the entry
 * of the PLMN, which is created when it is not in the list yet.
 */
void ogs_sbi_discovery_option_set_requester_nf_instance_fqdn(
        ogs_sbi_discovery_option_t *discovery_option, const char *fqdn);
void ogs_sbi_discovery_option_set_nef_id(
        ogs_sbi_discovery_option_t *discovery_option, const char *nef_id);
void ogs_sbi_discovery_option_add_requester_snssais(
        ogs_sbi_discovery_option_t *discovery_option, const ogs_s_nssai_t *s_nssai);
void ogs_sbi_discovery_option_add_additional_snssais(
        ogs_sbi_discovery_option_t *discovery_option, const ogs_s_nssai_t *s_nssai);
void ogs_sbi_discovery_option_add_plmn_specific_snssai_list(
        ogs_sbi_discovery_option_t *discovery_option, const ogs_plmn_id_t *plmn_id, const ogs_s_nssai_t *s_nssai);
void ogs_sbi_discovery_option_add_requester_plmn_specific_snssai_list(
        ogs_sbi_discovery_option_t *discovery_option, const ogs_plmn_id_t *plmn_id, const ogs_s_nssai_t *s_nssai);

void ogs_sbi_discovery_option_set_hnrf_uri(
        ogs_sbi_discovery_option_t *discovery_option, char *hnrf_uri);
void ogs_sbi_discovery_option_clear_hnrf_uri(
        ogs_sbi_discovery_option_t *discovery_option);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_MESSAGE_H */
