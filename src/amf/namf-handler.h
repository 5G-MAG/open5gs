/*
 * Copyright (C) 2019 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef AMF_NAMF_HANDLER_H
#define AMF_NAMF_HANDLER_H

#ifdef __cplusplus
extern "C" {
#endif

#include "context.h"

int amf_namf_comm_handle_n1_n2_message_transfer(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);
int amf_namf_callback_handle_sm_context_status(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);
/* Starts the Network-initiated Deregistration of a UE in CM-CONNECTED state (OGS_NOTFOUND for another) */
int amf_namf_network_initiated_deregistration(
        amf_ue_t *amf_ue, OpenAPI_deregistration_reason_e dereg_reason, ogs_nas_5gmm_cause_t gmm_cause);

int amf_namf_callback_handle_dereg_notify(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);
/* A change item of the Access and Mobility Subscription data that notifies the cagData; \p changed is set when it applies to the
 * UE, and \p removed when it ends an access of the UE */
int amf_namf_update_cag_data(
        OpenAPI_change_item_t *change_item, amf_ue_t *amf_ue, bool *changed, bool *removed);
/* A change item of the Access and Mobility Subscription data that notifies the mbsrOperationAllowed; \p changed is set when
 * it applies to the UE */
int amf_namf_update_mbsr_operation_allowed(
        OpenAPI_change_item_t *change_item, amf_ue_t *amf_ue, bool *changed);
int amf_namf_callback_handle_sdm_data_change_notify(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);
int amf_namf_comm_handle_ue_context_transfer_request(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);
int amf_namf_comm_handle_ue_context_transfer_response(
        ogs_sbi_message_t *recvmsg, amf_ue_t *amf_ue);
/* The UeContext of \p amf_ue as the Initial AMF of a Registration with AMF re-allocation gives it to the target AMF (SUPI and MM
 * Context, the content of the UE context transfer answer without the PDU sessions), with its own allocations: free it with
 * OpenAPI_ue_context_free(). NULL when it cannot be built. */
OpenAPI_ue_context_t *amf_namf_comm_build_ue_context(amf_ue_t *amf_ue);

/* The UE context of a UeContext that a source or old AMF gave, put in the UE context \p amf_ue */
int amf_namf_comm_decode_ue_context(
        amf_ue_t *amf_ue, OpenAPI_ue_context_t *UeContext);
int amf_namf_comm_handle_registration_status_update_request(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);
int amf_namf_comm_handle_registration_status_update_response(
        ogs_sbi_message_t *recvmsg, amf_ue_t *amf_ue);

/* Namf_MBSBroadcast Service API */

/* Application error codes */
// TODO (borieher): Add the error codes from:
// The common application errors defined in the Table 5.2.7.2-1 in 3GPP TS 29.500

/* MBS Broadcast API constants */

/* Namf_MBSBroadcast Service - MBS Broadcast ContextCreate service operation */
int amf_namf_handle_mbs_broadcast_context_create(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/* Namf_MBSBroadcast Service - MBS Broadcast ContextDelete service operation */
void amf_namf_handle_mbs_broadcast_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);
int amf_namf_handle_mbs_broadcast_context_delete(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/* Item B-3: Namf_MBSBroadcast Service - MBS Broadcast ContextUpdate service operation (TS 29.518 cl.5.6.2.3) */
int amf_namf_handle_mbs_broadcast_context_update(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/* Whether \p notify_uri has a scheme and an address, so that notifications can be sent to it */
bool amf_namf_notify_uri_is_valid(const char *notify_uri);

/* The MBS service area (or the Area Session IDs with their areas) of a request, as the context keeps it; the areas are added
 * to \p out (to \p items and \p union_area), which are allocated as needed */
void amf_namf_parse_mbs_service_area(ogs_mbs_service_area_t **out, OpenAPI_mbs_service_area_t *api_area);
void amf_namf_parse_area_info_list(const OpenAPI_list_t *list, ogs_list_t *items, ogs_mbs_service_area_t **union_area);

/* Whether the setup or the modification of the session of \p mbs_context goes to \p gnb */
bool amf_gnb_takes_mbs_session(amf_gnb_t *gnb, amf_mbs_context_t *mbs_context);

/*
 * Replaces the notification URI and client of \p mbs_context (the target of its ContextStatusNotify requests) by
 * \p notify_uri. False, with the earlier URI and client kept, when \p notify_uri cannot be set up.
 */
bool amf_namf_set_mbs_context_notify_client(
        amf_mbs_context_t *mbs_context, const char *notify_uri, const char *op_name);

/* What a ContextUpdate request asks for (amf_namf_mbs_update_req_kind()) */
typedef enum {
    AMF_MBS_UPDATE_REQ_EMPTY,           /* nothing: no notifyUri, no service area, no N2 MBS SM information */
    AMF_MBS_UPDATE_REQ_NOTIFY_URI_ONLY, /* the notifyUri alone: nothing for an NG-RAN node */
    AMF_MBS_UPDATE_REQ_NG_RAN,          /* a service area or N2 MBS SM information, with or without the notifyUri */
} amf_mbs_update_req_kind_e;

amf_mbs_update_req_kind_e amf_namf_mbs_update_req_kind(bool has_service_area, bool has_n2_info, bool has_notify_uri);

/* Whether \p area (NULL: yes) has at most 1024 TAIs and 8192 cells, the bounds of the NGAP MBS Service Area */
bool amf_namf_service_area_is_valid(const OpenAPI_mbs_service_area_t *area);

/* Whether \p list, an mbsServiceAreaInfoList, has 1 to 256 items with distinct Area Session IDs in 0..65535 */
bool amf_namf_area_info_list_is_valid(const OpenAPI_list_t *list);

/* Whether \p tmgi is present and has an MBS Service ID of six hexadecimal digits and a PLMN of 3 + 2 or 3 digits */
bool amf_namf_tmgi_is_valid(const OpenAPI_tmgi_t *tmgi);
bool amf_namf_nid_is_valid(const char *nid);

/*
 * What a ContextUpdate does at one NG-RAN node (amf_namf_mbs_update_action()).
 */
typedef enum {
    AMF_MBS_UPDATE_SKIP,    /* nothing is sent to the node */
    AMF_MBS_UPDATE_UNAFFECTED, /* nothing is sent: the node is not affected by the change the update carries */
    AMF_MBS_UPDATE_MODIFY,  /* a Broadcast Session Modification Request */
    AMF_MBS_UPDATE_SETUP,   /* a Broadcast Session Setup Request */
    AMF_MBS_UPDATE_RELEASE, /* a Broadcast Session Release Request: the node left the service area */
} amf_mbs_update_action_e;

/* What a ContextUpdate carries that decides which NG-RAN nodes it goes to */
typedef struct amf_mbs_update_plan_s {
    /* ranIdList: the GlobalRanNodeId items of the request, NULL when it carries none */
    OpenAPI_list_t *ran_id_list;
    /* noNgapSignallingInd is true: no NGAP message goes to any NG-RAN */
    bool no_ngap_signalling;
    /* n2MbsInfoChangeInd is present and false: the container has not changed, so only the NG-RAN nodes affected by
     * the change of the service area are contacted */
    bool n2_info_unchanged;
    /* n2MbsInfoChangeInd is present and true: with a ranIdList, those nodes are modified and not set up */
    bool n2_info_changed;
    /* the service area of the context before this update (the same object as the context's when the update carries
     * none) */
    const ogs_mbs_service_area_t *old_area;
} amf_mbs_update_plan_t;

/* The action of a ContextUpdate of \p mbs_context (whose service area is already the updated one) at \p gnb */
amf_mbs_update_action_e amf_namf_mbs_update_action(
        amf_mbs_context_t *mbs_context, amf_gnb_t *gnb, const amf_mbs_update_plan_t *plan);

/*
 * Handles an NG-RAN node's response to a Broadcast Session Setup or Modification Request (success or failure, with
 * the Response or Failure Transfer IE if it carried one): completes the deferred ContextCreate or ContextUpdate
 * response or sends a ContextStatusNotify request. See the function's own comment (namf-handler.c).
 */
void amf_namf_handle_mbs_broadcast_release_required(amf_mbs_context_t *mbs_context, amf_gnb_t *gnb);
/* BROADCAST SESSION RELEASE REQUIRED of \p gnb for the MBS session \p tmgi and \p nid: for every context of it that the node serves */
void amf_namf_handle_mbs_broadcast_session_release_required(amf_gnb_t *gnb, const ogs_tmgi_t *tmgi, const char *nid);
void amf_namf_release_unknown_mbs_broadcast_session(amf_gnb_t *gnb, const ogs_tmgi_t *tmgi, const char *nid);

/*
 * The Broadcast Session Transport procedure (TS 38.413 V18.8.0 clause 8.17.5) of NG-RAN node \p gnb for the MBS session
 * \p tmgi: relays the Broadcast Transport Request Transfer \p transfer to the MB-SMF in a ContextStatusNotify, and
 * answers the NG-RAN node with the BROADCAST SESSION TRANSPORT FAILURE when there is no such context or the notification
 * cannot be sent. The answer of the MB-SMF is handled by amf_namf_mbs_transport_answers().
 */
void amf_namf_handle_mbs_broadcast_transport_request(amf_gnb_t *gnb, const ogs_tmgi_t *tmgi, const char *nid,
        const uint8_t *transfer, size_t transfer_len);

/* Answers the NG-RAN node with the BROADCAST SESSION TRANSPORT FAILURE, the Failure Transfer being the AMF's own */
void amf_namf_send_transport_failure(
        amf_gnb_t *gnb, const ogs_tmgi_t *tmgi, const char *nid, NGAP_Cause_PR group, long cause);

/*
 * The NGAP messages that answer a ContextStatusNotify with a Broadcast Session Transport Request Transfer, from the
 * ContextStatusNotificationResponse of \p message (TS 29.518 V18.14.0 clause 5.6.2.5 step 2a): one BROADCAST SESSION
 * TRANSPORT RESPONSE or FAILURE for each container whose ranId names \p gnb (or has none). Returns how many were built
 * into \p out (owned by the caller); 0 when the response carries no usable container.
 */
int amf_namf_mbs_transport_answers(const amf_gnb_t *gnb, const ogs_tmgi_t *tmgi, const char *nid, ogs_sbi_message_t *message,
        ogs_pkbuf_t **out, int max);
/*
 * The NG-RAN node \p gnb has completed NG Setup (it restarted, or it is new): the Broadcast MBS sessions whose service
 * area it serves are restored in it as amf.mbs.restoration says (TS 23.527 V18.6.0 cl. 8.3.2). Does nothing when the
 * option is not set.
 */
void amf_namf_handle_mbs_broadcast_ng_setup(amf_gnb_t *gnb);

/*
 * The association with NG-RAN node \p gnb is lost (it is about to be removed): the answers it still owes to a ContextCreate
 * or ContextUpdate are taken as refusals, and when amf.mbs.report_ng_ran_failure is set the MB-SMF is told for each
 * Broadcast MBS session the node served (TS 23.527 V18.6.0 cl. 8.3.3).
 */
void amf_namf_handle_mbs_broadcast_gnb_lost(amf_gnb_t *gnb);

/* BROADCAST SESSION RELEASE RESPONSE of \p gnb for the MBS session \p tmgi and \p nid, with its Broadcast Session Release
 * Response Transfer */
void amf_namf_handle_mbs_broadcast_release_response(
        amf_gnb_t *gnb, const ogs_tmgi_t *tmgi, const char *nid, const OCTET_STRING_t *transfer);
bool amf_namf_handle_mbs_broadcast_area_release_response(amf_mbs_context_t *mbs_context, amf_gnb_t *gnb);
bool amf_namf_handle_mbs_broadcast_required_release_response(amf_mbs_context_t *mbs_context, amf_gnb_t *gnb,
        const OCTET_STRING_t *transfer);
void amf_namf_handle_mbs_broadcast_ran_response(amf_mbs_context_t *mbs_context, amf_gnb_t *gnb,
        amf_mbs_request_e type, bool success, OpenAPI_ngap_ie_type_e ngap_ie_type, const OCTET_STRING_t *transfer);
/* The maximum response time of a ContextCreate or ContextUpdate has elapsed (AMF_EVENT_MBS_TIMER) */
void amf_namf_handle_mbs_broadcast_response_timeout(uint32_t mbs_context_index);
void amf_namf_handle_mbs_broadcast_reestablish_timeout(uint32_t mbs_context_index);
void amf_namf_send_mbs_broadcast_context_release_response(amf_mbs_context_t *mbs_context, amf_gnb_t *gnb);

/* Namf_MBSCommunication Service - N2MessageTransfer service operation (TS 29.518 cl.5.7.2.2) */

int amf_namf_mbs_comm_handle_n2_message_transfer(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/* TS 29.518 V19.8.0 table 6.6.8-1, Namf_MBSCommunication feature number 1: RAN-ID-LIST */
#define AMF_NAMF_MBS_COMM_FEATURE_RAN_ID_LIST 1

/* The features of the Namf_MBSCommunication API that both the consumer (the supportedFeatures of its request, NULL for
 * none) and this AMF support (TS 29.500 V19.7.1 clause 6.6.2) */
uint64_t amf_namf_mbs_comm_negotiate_features(const char *supported_features);

/* What the distribution of an N2 message of a multicast MBS session did */
typedef struct amf_mbs_comm_result_s {
    bool known;             /* the request named NG-RAN nodes, or the AMF stores nodes of the session: the session is known */
    int sent;               /* NG-RAN nodes the message was handed to */
    int send_failed;        /* NG-RAN nodes the hand over failed for */
    int not_connected;      /* NG-RAN nodes of the list or of the registry with no association to the AMF */
    bool listed;            /* the targets are the nodes of the list of the MB-SMF, not those of the registry */
    OpenAPI_list_t *failures; /* RanFailure (ranFailureIndication NG_RAN_NOT_REACHABLE) of the nodes of that list the AMF
                               * could not reach, while they are collected; amf_namf_mbs_comm_distribute() notifies them to
                               * the notification URI (TS 29.518 V19.8.0 clause 5.7.2.2) and frees them: NULL when it returns */
} amf_mbs_comm_result_t;

/* Hands \p pdu (an NGAP message of the multicast session procedures) to an NG-RAN node, replaceable for a test that has no
 * SCTP association; the default is ngap_send_to_gnb() on the non-UE-associated stream. The sender takes the pkbuf. */
void amf_namf_mbs_comm_set_ngap_sender(int (*sender)(amf_gnb_t *gnb, ogs_pkbuf_t *pkbuf));

/*
 * TS 29.518 V19.8.0 clause 5.7.2.2: "If the AMF supports the RAN-ID-LIST feature, the AMF shall distribute the MBS related N2
 * message to the list of NG-RAN nodes indicated by the MB-SMF, if any, otherwise to the list of NG-RAN nodes having
 * established shared delivery that the AMF stores locally, if any." \p ran_node_id_list is the list the request carries
 * when the feature is supported by the consumer and by the AMF (NULL or empty: none). Without it, the nodes of the
 * registry that have established shared delivery of the session (and area) are the targets. A NG-RAN node of a list that
 * has no association to the AMF is counted in not_connected and is sent nothing. The nodes handed the message are
 * awaited by \p transfer, if any. The session is identified by the TMGI and the \p nid (NULL for none) that goes with it in an SNPN.
 */
void amf_namf_mbs_comm_distribute(const ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id,
        OpenAPI_list_t *ran_node_id_list, const char *notify_uri, const char *notify_correlation_id, ogs_pkbuf_t *pdu,
        amf_mbs_comm_result_t *result, amf_mbs_comm_transfer_t *transfer);

/* Hands a notification to the consumer: POST \p request (built for \p notify_uri), replaceable for a test that has no peer.
 * The default sends it to the notification URI. The sender takes the request. */
void amf_namf_mbs_comm_set_notify_sender(int (*sender)(const char *notify_uri, ogs_sbi_request_t *request));

/*
 * An NG-RAN node answered an N2 message of a multicast MBS session (a response, or a failure with \p cause when it is
 * not NULL) of the kind \p ngap_ie_type: the oldest N2MessageTransfer waiting for it counts the answer, and the
 * record of the request that handed it the message is taken out, and a failure is notified to the
 * notification URI of that request (TS 23.527 V18.6.0 clause 8.4.1.2: "the AMF shall notify a failure received from an NG
 * RAN node towards the MB-SMF by sending an Namf_MBSCommunication_Notify request to the notification URI that was
 * received in the request."). Returns true when a notification was sent.
 */
bool amf_namf_mbs_comm_ran_answered(amf_gnb_t *gnb, const ogs_tmgi_t *tmgi, const char *nid,
        OpenAPI_mbs_ngap_ie_type_e ngap_ie_type, const NGAP_Cause_t *cause);

/* The result of the response of the AMF (N2InformationTransferResult) for a distribution that came to \p result */
OpenAPI_n2_information_transfer_result_e amf_namf_mbs_comm_result_code(const amf_mbs_comm_result_t *result);

/* The distribution for a request as the AMF received it: its list counts when the consumer indicated RAN-ID-LIST. Returns
 * the features supported by both, for the response. */
uint64_t amf_namf_mbs_comm_distribute_request(const OpenAPI_mbs_n2_message_transfer_req_data_t *request,
        const ogs_tmgi_t *tmgi, ogs_pkbuf_t *pdu, amf_mbs_comm_result_t *result);

/*
 * An N2MessageTransfer request received on \p stream_id: \p pdu is distributed and the response waits for the first
 * successful answer of the NG-RAN nodes it was handed to, or for all of them to fail; with no node handed it, the
 * response is sent at once: 404 when no node of the session is known, else a failure.
 */
void amf_namf_mbs_comm_transfer(ogs_pool_id_t stream_id, const OpenAPI_mbs_n2_message_transfer_req_data_t *request,
        const ogs_tmgi_t *tmgi, ogs_pkbuf_t *pdu);

/* Sends the response of an N2MessageTransfer, replaceable for a test that has no stream; the default answers the
 * stream, 200 OK with \p result, \p features and the failureList \p failures (RanFailure; NULL for none, owned by the
 * caller), or else an error with \p status. */
void amf_namf_mbs_comm_set_transfer_responder(void (*responder)(ogs_pool_id_t stream_id, int status,
            OpenAPI_n2_information_transfer_result_e result, uint64_t features, OpenAPI_list_t *failures));

/* The association of \p gnb is gone: the N2MessageTransfer requests waiting for it count it as failed */
void amf_namf_mbs_comm_gnb_lost(amf_gnb_t *gnb);
/* The time to answer the transfer is over: the nodes that have not answered count as failed */
void amf_namf_mbs_comm_transfer_timeout(uint32_t mbs_comm_transfer_id);

/* Namf_MT Service - EnableGroupReachability service operation (TS 29.518 cl.5.4.2.4.1) */
int amf_namf_mt_handle_enable_group_reachability(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/*
 * The paging area of the Multicast Group Paging for the CM-IDLE UEs of an EnableGroupReachability request (TS 23.247
 * V19.3.0 clause 7.2.5.2 step 5): the registration areas of the UEs, restricted to the MBS service area of the request
 * (mbsServiceArea and the areas of mbsServiceAreaInfoList) when it names TAIs. At most \p max TAIs.
 */
typedef struct amf_mt_paging_s amf_mt_paging_t;
amf_mt_paging_t *amf_namf_mt_paging_create(const OpenAPI_enable_group_reachability_req_data_t *request, int max);
/* Adds the registration area of a CM-IDLE UE last seen in \p ue_tai, inside the service area if there is one, and the UE with the
 * 5G-TMSI \p m_tmsi of its 5G-GUTI (\p amf_ue_id: its context, 0 if none). Returns false
 * when a TAI of it did not fit within the maximum (the UE is then not paged everywhere it should be). */
bool amf_namf_mt_paging_add_ue(amf_mt_paging_t *paging, const ogs_5gs_tai_t *ue_tai, uint32_t m_tmsi,
        ogs_pool_id_t amf_ue_id);
ogs_5gs_tai_t *amf_namf_mt_paging_tais(const amf_mt_paging_t *paging, int *num);
/* The MULTICAST GROUP PAGING of the paging for \p tmgi: the TAIs, the UEs added and the MBS service area of the request. NULL if
 * the paging has no TAI. */
ogs_pkbuf_t *amf_namf_mt_paging_group_message(const ogs_tmgi_t *tmgi, const amf_mt_paging_t *paging);
/* Sends the paging to the NG-RAN nodes of its area. OGS_NOTFOUND when no gNB declared a TA in it. */
int amf_namf_mt_page(const ogs_tmgi_t *tmgi, const amf_mt_paging_t *paging);
/* A paging whose strategy repeats it is kept (the timer of the next paging starts, and \p paging is freed after the last one);
 * returns the number of the repeated paging, or 0 when the paging is not repeated and stays the caller's. */
uint32_t amf_namf_mt_paging_retry_start(const ogs_tmgi_t *tmgi, amf_mt_paging_t *paging);
/* The time of the next paging of the repeated paging \p id has come: the UEs that have come out of CM-IDLE are left out */
void amf_namf_mt_paging_retry_expire(uint32_t id);
void amf_namf_mt_paging_retry_remove_all(void);
void amf_namf_mt_paging_free(amf_mt_paging_t *paging);

#ifdef __cplusplus
}
#endif

#endif /* AMF_NAMF_HANDLER_H */
