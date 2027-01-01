/*
 * Copyright (C) 2019,2020 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef SMF_NAMF_BUILD_H
#define SMF_NAMF_BUILD_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct smf_n1_n2_message_transfer_param_s {
#define SMF_N1_N2_MESSAGE_TRANSFER_NO_STATE             0
#define SMF_UE_REQUESTED_PDU_SESSION_ESTABLISHMENT      1
#define SMF_NETWORK_REQUESTED_PDU_SESSION_MODIFICATION  2
#define SMF_NETWORK_REQUESTED_QOS_FLOW_MODIFICATION     3
#define SMF_UE_OR_NETWORK_REQUESTED_PDU_SESSION_RELEASE 4
#define SMF_NETWORK_TRIGGERED_SERVICE_REQUEST           5
#define SMF_ERROR_INDICATON_RECEIVED_FROM_5G_AN         6
/* TEST-ONLY, NON-STANDARD BRIDGE (src/smf/test-only-mbs-join.h). A separate
 * state, not a reuse of SMF_NETWORK_REQUESTED_QOS_FLOW_MODIFICATION, purely
 * so the test_only_ naming discipline that file's own header comment
 * requires ("name everything test_only_ throughout") extends to this state
 * value too -- smf_namf_comm_handle_n1_n2_message_transfer() (src/smf/
 * namf-handler.c) handles it identically to SMF_NETWORK_TRIGGERED_
 * SERVICE_REQUEST/SMF_NETWORK_REQUESTED_QOS_FLOW_MODIFICATION (same generic
 * "SMF pushed N1/N2 content with nothing waiting on a stream" response
 * shape), not a distinct response handling path. */
#define SMF_TEST_ONLY_MBS_JOIN_TRIGGER                  7
/* TS 23.247 cl.7.2.5.2 step 4b: the N2 SM information the SMF pushes for a UE named as reachable while
 * a multicast MBS session activates. A state of its own rather than a reuse of SMF_NETWORK_REQUESTED_
 * QOS_FLOW_MODIFICATION so the log and any future response handling can tell the two apart; the N2 IE
 * type and the response handling are the same as that state's, and both switches say so. */
#define SMF_MBS_SESSION_ACTIVATION                      8
/* TS 23.247 cl.7.2.6 step 12: the N1 SM container the SMF pushes to a UE that joined a multicast MBS session whose MSK was updated
 * (a PDU SESSION MODIFICATION COMMAND with the MBS security container). No N2 SM information goes with it, so namf-build.c has no
 * IE type for it; the response handling is the one of the other pushes with nothing waiting on a stream. */
#define SMF_MBS_SECURITY_UPDATE                         9
/* TS 23.247 cl.7.2.2.3 step 3: the N1 SM container the SMF pushes to a UE that is removed from a multicast MBS session that is released (a
 * PDU SESSION MODIFICATION COMMAND with the decision "Remove UE from multicast MBS session"). Like the security update it has no N2 SM
 * information in this SMF, and the response handling is the one of the other pushes with nothing waiting on a stream. */
#define SMF_MBS_UE_REMOVAL                              10
/* TS 23.502 cl.4.3.3.2: the N1 SM container the SMF pushes to a UE when the NG-RAN node rejected QoS flows dedicated for multicast (a PDU
 * SESSION MODIFICATION COMMAND that deletes them). No N2 SM information goes with it when the NG-RAN node has not got the flows; the release of
 * flows that it has (a path switch to a node without MBS support while the session is inactive) has the N2 SM information that releases them.
 * The response handling is the one of the other pushes with nothing waiting on a stream. */
#define SMF_MBS_QOS_FLOW_RELEASE                        11
/* TS 24.501 cl.6.3.2.2: the N1 SM container the SMF pushes to a UE that joined a multicast MBS session whose MBS service area was updated (a
 * PDU SESSION MODIFICATION COMMAND with the decision "MBS service area update"). No N2 SM information goes with it, and the response handling
 * is the one of the other pushes with nothing waiting on a stream. */
#define SMF_MBS_SERVICE_AREA_UPDATE                     12
/* TS 23.247 cl.7.2.6 step 12: the PDU SESSION MODIFICATION COMMAND the SMF pushes to a UE that joined a multicast MBS session whose QoS was
 * updated, with the QoS flows dedicated for multicast that are added, modified or deleted, and the N2 SM information of them when the user plane
 * of the PDU session is activated. The response handling is the one of the other pushes with nothing waiting on a stream. */
#define SMF_MBS_QOS_FLOW_UPDATE                         13
    int state;

    ogs_pkbuf_t *n1smbuf;
    ogs_pkbuf_t *n2smbuf;

    bool n1n2_failure_txf_notif_uri;
    bool skip_ind;
} smf_n1_n2_message_transfer_param_t;

ogs_sbi_request_t *smf_namf_comm_build_n1_n2_message_transfer(
        smf_sess_t *sess, smf_n1_n2_message_transfer_param_t *param);

ogs_sbi_request_t *smf_namf_callback_build_sm_context_status(
        smf_sess_t *sess, void *data);

/* Namf_MBSBroadcast Service API */

ogs_sbi_request_t *smf_namf_build_mbs_broadcast_context_create_request(
        smf_mbs_sess_t *mbs_sess, void *data);

ogs_sbi_request_t *smf_namf_build_mbs_broadcast_context_delete_request(
        smf_mbs_sess_t *mbs_sess, void *data);

/* What a Namf_MBSBroadcast ContextUpdate request is built from (the data of the builder) */
typedef struct smf_namf_context_update_param_s {
    smf_mbs_amf_t *amf;         /* the AMF whose context is updated */
    bool service_area;          /* the request carries the updated MBS service area */
    bool n2_info_changed;       /* the N2 MBS Session Management information changed (n2MbsInfoChangeInd) */
    bool no_n2_info_change_ind; /* n2MbsInfoChangeInd is left out: nothing about the information is changed */
    /* ranIdList: the NG-RANs the update is to be performed in (TS 29.518 V18.14.0 table 6.5.6.2.5-1), each a
     * GlobalRanNodeId as JSON text (smf_mbs_ran_id_text()); none: all the NG-RANs of the context */
    const char *const *ran_ids;
    int num_ran_ids;
    /* the container carries the MBS NG-U Failure Indication of an N3mb path failure (TS 23.527 V19.5.0 cl. 8.5); with
     * n2_info_changed, which tells the AMF that it is for a Broadcast Session Modification Request */
    bool n3mb_path_failure;
    /* noNgapSignallingInd true: the AMF is to take the session over and keep the container without sending it to an
     * NG-RAN (TS 29.518 V18.14.0 cl. 5.6.2.3; TS 23.527 V18.6.0 cl. 8.3.2.4 step 8). Left out when false. */
    bool no_ngap_signalling;
} smf_namf_context_update_param_t;

/* POST /namf-mbs-bc/v1/mbs-contexts/{mbsContextRef}/update, TS 29.518 V18.14.0 cl. 5.6.2.3 */
ogs_sbi_request_t *smf_namf_build_mbs_broadcast_context_update_request(
        smf_mbs_sess_t *mbs_sess, void *data);

/* Namf_MBSCommunication_N2MessageTransfer of a multicast MBS session (TS 29.518 V19.8.0 clause 5.7.2.2): what a request is built from
 * (the data of the builder) */
typedef struct smf_namf_n2_transfer_param_s {
    OpenAPI_mbs_ngap_ie_type_e ngap_ie_type;    /* MBS_SES_ACT_REQ, MBS_SES_DEACT_REQ or MBS_SES_UPD_REQ */
    /* the AMF instance the request is for: the NG-RAN Node IDs stored with it are the ranNodeIdList of the request */
    const char *amf_instance_id;
    /* MBS_SES_UPD_REQ: whether it carries the MBS service area, and the MBS QoS flow changes it carries (NULL for none) */
    bool area;
    const smf_mbs_flow_change_t *flows;
} smf_namf_n2_transfer_param_t;

/* TS 29.518 V19.8.0 table 6.6.8-1, Namf_MBSCommunication feature number 1: RAN-ID-LIST */
#define SMF_NAMF_MBS_COMM_FEATURE_RAN_ID_LIST 1

/* POST /namf-mbs-comm/v1/n2-messages/transfer, TS 29.518 V19.8.0 table 6.6.3.1.4.1-1 */
ogs_sbi_request_t *smf_namf_mbs_comm_build_n2_message_transfer(smf_mbs_sess_t *mbs_sess, void *data);

/* Namf_MT_EnableGroupReachability, TS 23.247 V18.8.0 clause 7.2.5.2 step 3, sent when a Multicast MBS
 * session activates so the AMF can page the joined UEs that are not already connected.
 *
 * Returns NULL, sending nothing, when the session has no joined UE whose PDU session still resolves:
 * ueInfoList is a required attribute with minItems 1 (TS29518_Namf_MT.yaml,
 * EnableGroupReachabilityReqData), so there is no empty form of this request to send. */
ogs_sbi_request_t *smf_namf_mt_build_enable_group_reachability_request(
        smf_mbs_sess_t *mbs_sess, void *data);
/* The Namf_EventExposure_Subscribe request (TS 29.518 V19.8.0 clause 5.3.2.2.2) of the Area Of Interest \p data (a smf_mbs_aoi_t) of the
 * PDU session \p sess: a continuous Presence-In-AOI-Report event for the UE of the session, whose areas are the MBS service areas of
 * the MBS session, with the current presence reported at once; the AMF notifies this SMF at the URI of the PDU session. */
ogs_sbi_request_t *smf_namf_evts_build_subscribe(smf_sess_t *sess, void *data);
/* The Namf_EventExposure_Unsubscribe request (TS 29.518 V19.8.0 clause 5.3.2.3.1) of the subscription at \p resource_uri */
ogs_sbi_request_t *smf_namf_evts_build_unsubscribe(const char *resource_uri);
/* The PATCH of the subscription \p resource_uri that replaces its Presence-In-AOI-Report event with the areas that \p aoi has now, and asks for
 * the current presence again (NULL if it cannot be built). Basis: 3GPP TS 29.518 V19.8.0, clauses 5.3.2.2.3 and 6.2.6.2.14. */
ogs_sbi_request_t *smf_namf_evts_build_update(const char *resource_uri, smf_mbs_aoi_t *aoi);
/* Whether two AMF NF instance IDs (NULL: no known AMF) name the same AMF */
bool smf_namf_mt_same_amf(const char *a, const char *b);

#ifdef __cplusplus
}
#endif

#endif /* SMF_NAMF_BUILD_H */
