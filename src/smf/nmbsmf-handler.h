/*
 * 5G-MAG Reference Tools
 * Copyright (C) 2023 iTEAM UPV <borieher@iteam.upv.es>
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

#ifndef SMF_NMBSMF_HANDLER_H
#define SMF_NMBSMF_HANDLER_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Nmbsmf_TMGI Service API */

/* Application error codes */
#define NMBSMF_TMGI_MANDATORY_IE_MISSING    "MANDATORY_IE_MISSING"
#define NMBSMF_TMGI_MANDATORY_IE_INCORRECT  "MANDATORY_IE_INCORRECT"
#define NMBSMF_TMGI_INSUFFICIENT_RESOURCES  "INSUFFICIENT_RESOURCES"
#define NMBSMF_TMGI_UNKNOWN_TMGI            "UNKNOWN_TMGI"
#define NMBSMF_TMGI_SYSTEM_FAILURE          "SYSTEM_FAILURE"
/* The generic cause for a missing mandatory query parameter, which is this operation's tmgi-list on
 * DELETE (see smf_nmbsmf_handle_tmgi_deallocate()).
 *
 * TS 29.500 V18.10.0 table 5.2.7.2-1, row MANDATORY_QUERY_PARAM_MISSING: "Query parameter which is
 * defined as mandatory, or as conditional but mandatory required, for an HTTP method is not included
 * in the URI of the request."
 *
 * It is deliberately not from TS 29.532's own operation-specific list: table 6.1.3.2.3.2-3 defines
 * one application error for this operation, UNKNOWN_TMGI with 404, and none for a malformed
 * request, so the common table above is where this case is answered from. */
#define NMBSMF_TMGI_MANDATORY_QUERY_PARAM_MISSING "MANDATORY_QUERY_PARAM_MISSING"
#define NMBSMF_TMGI_MANDATORY_QUERY_PARAM_INCORRECT "MANDATORY_QUERY_PARAM_INCORRECT"
/* There is deliberately no cause here for deallocating a TMGI that is still referenced. TS 29.532
 * V18.6.0 table 6.1.3.2.3.2-3 defines one application error for this operation, UNKNOWN_TMGI with
 * 404, and no 403 row; the generic 403 causes in TS 29.500 V18.10.0 table 5.2.7.2-1 describe
 * authorisation and modification failures, not a resource still in use. Neither level defines one,
 * so none is invented. The call site in nmbsmf-handler.c says what it does instead. */

/* TMGI API constants */
#define NMBSMF_TMGI_MIN_TMGI_NUMBER 1
#define NMBSMF_TMGI_MAX_TMGI_NUMBER 255

/* Nmbsmf_TMGI Service - TMGI Allocate service operation */
bool smf_nmbsmf_handle_tmgi_allocate(
    ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);
/* Nmbsmf_TMGI Service - TMGI Deallocate service operation */
bool smf_nmbsmf_handle_tmgi_deallocate(
    ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

/* Nmbsmf_MBSSession Service API */

/* Application error codes */
#define NMBSMF_MBSSESSION_MANDATORY_IE_MISSING        "MANDATORY_IE_MISSING"
#define NMBSMF_MBSSESSION_MANDATORY_IE_INCORRECT      "MANDATORY_IE_INCORRECT"
#define NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS      "ERROR_INPUT_PARAMETERS"
#define NMBSMF_MBSSESSION_MBS_SESSION_ALREADY_CREATED "MBS_SESSION_ALREADY_CREATED"
#define NMBSMF_MBSSESSION_UNKNOWN_TMGI                "UNKNOWN_TMGI"
#define NMBSMF_MBSESSION_UNKNOWN_MBS_SESSION          "UNKNOWN_MBS_SESSION"
#define NMBSMF_MBSSESSION_SYSTEM_FAILURE              "SYSTEM_FAILURE"
#define NMBSMF_MBSSESSION_INVALID_MBS_SERVICE_INFO    "INVALID_MBS_SERVICE_INFO"
#define NMBSMF_MBSSESSION_FILTER_RESTRICTIONS_NOT_RESPECTED "FILTER_RESTRICTIONS_NOT_RESPECTED"
#define NMBSMF_MBSSESSION_INSUFFICIENT_RESOURCES      "INSUFFICIENT_RESOURCES"
#define NMBSMF_MBSSESSION_OVERLAPPING_MBS_SERVICE_AREA "OVERLAPPING_MBS_SERVICE_AREA"
#define NMBSMF_MBSSESSION_MBS_SERVICE_INFO_NOT_AUTHORIZED "MBS_SERVICE_INFO_NOT_AUTHORIZED"
#define NMBSMF_MBSSESSION_MBS_POLICY_CONTEXT_DENIED   "MBS_POLICY_CONTEXT_DENIED"

/* TS 29.532 V19.3.0 table 6.2.8-1: MOCNS and REDCAP */
#define NMBSMF_MBSSESSION_FEATURES 0x3

/* The MBS QoS flows an MBS session can carry: the QFIs 1 to 63 (QFI 0 is not assigned: the user plane adds
 * the PDU session container only for a QER whose QFI is not 0), within the 64 of TS 38.413 V18.8.0
 * maxnoofMBSQoSFlows, "Maximum no. of QoS Flows allowed within one MBS session. Value is 64.", and the
 * QFI range 0..63 of cl. 9.3.1.51 */
#define SMF_MBS_MAX_QOS_FLOWS 63

/* Whether the MBS service information of a request can be served: every QoS requirement has a 5QI in the 0 to
 * 255 of TS 29.571 V18.12.0 (5Qi, "within the range 0 to 255"), and there are no more QoS flows than
 * SMF_MBS_MAX_QOS_FLOWS. Returns false with a description of the first fault in *detail. */
bool smf_nmbsmf_mbs_service_info_is_valid(
    OpenAPI_mbs_service_info_t *mbs_serv_info, const char **detail);
/* Whether the MB-SMF can derive the QoS of every MBS media component without a PCF; if not, *detail says why */
bool smf_nmbsmf_mbs_service_info_has_local_qos(const OpenAPI_mbs_service_info_t *mbs_serv_info, const char **detail);

/* The Flow-Description of an MBS flow against TS 29.214 V18.4.0 cl. 5.3.8: RESTRICTION when one of its
 * restrictions is not respected (source port list or range, an action other than "permit", "options", the
 * invert modifier, the keyword "assigned", more than one IP flow); MALFORMED when the text is not an
 * IPFilterRule at all. *detail names the fault. */
typedef enum smf_nmbsmf_flow_desc_result_e {
    SMF_NMBSMF_FLOW_DESC_OK = 0,
    SMF_NMBSMF_FLOW_DESC_RESTRICTION,
    SMF_NMBSMF_FLOW_DESC_MALFORMED,
    SMF_NMBSMF_FLOW_DESC_TOO_MANY,      /* more in one media component than the SDF filters of one PDR */
} smf_nmbsmf_flow_desc_result_e;

smf_nmbsmf_flow_desc_result_e smf_nmbsmf_flow_description_check(const char *flow_desc, const char **detail);

/* Every mbsFlowDescs entry of the MBS service information, through the check above. */
smf_nmbsmf_flow_desc_result_e smf_nmbsmf_mbs_flow_descriptions_check(
    OpenAPI_mbs_service_info_t *mbs_serv_info, const char **detail);

bool smf_nmbsmf_area_session_policy_id_is_valid(const OpenAPI_ext_mbs_session_t *session);
void smf_nmbsmf_take_area_session_policy_id(smf_mbs_sess_t *mbs_sess, const OpenAPI_ext_mbs_session_t *session);
void smf_nmbsmf_take_associated_session_id(smf_mbs_sess_t *mbs_sess, const OpenAPI_ext_mbs_session_t *session);
typedef enum smf_nmbsmf_foreign_tmgi_e {
    SMF_NMBSMF_FOREIGN_TMGI_NOT_ACCEPTED,
    SMF_NMBSMF_FOREIGN_TMGI_ACCEPTED,
    SMF_NMBSMF_FOREIGN_TMGI_INVALID,
    SMF_NMBSMF_FOREIGN_TMGI_NO_ROOM,
} smf_nmbsmf_foreign_tmgi_e;
smf_nmbsmf_foreign_tmgi_e smf_nmbsmf_accept_foreign_tmgi(const OpenAPI_ext_mbs_session_t *session,
        const ogs_tmgi_t *received, bool is_multicast, ogs_tmgi_t **tmgi);
void smf_nmbsmf_take_fsa_ids(smf_mbs_sess_t *mbs_sess, const OpenAPI_ext_mbs_session_t *session, bool is_multicast);

/* Nmbsmf_MBSSession Service - MBS Session Create service operation */
bool smf_nmbsmf_handle_mbs_session_create(
    ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

/* Nmbsmf_MBSSession Service - MBS Session Release service operation */
bool smf_nmbsmf_handle_mbs_session_release(
    smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

/* The rest of an MBS Session Create once the MBS Policy Association is made (or none is needed): the N4mb Session
 * Establishment, whose answer is the answer to the consumer on \p stream. */
void smf_nmbsmf_mbs_session_create_continue(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream);
void smf_nmbsmf_mbs_session_charged_continue(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream);

/* The release of an MBS session that is not being released and has no exchange with the PCF going on: the MBS Policy
 * Association, then the AMFs and the MB-UPF; the consumer is answered on \p stream (NULL: none). */
void smf_nmbsmf_mbs_session_release_start(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream);

/* The end of an MBS session the MB-UPF no longer has, or never had: the MBS Policy Association is deleted and the charging
 * session terminated, if the session has them, and then it is freed. */
void smf_nmbsmf_mbs_session_close(smf_mbs_sess_t *mbs_sess);

/* The deletion of the N4mb session of an MBS session in release, which ends with its answer; without an N4mb session the
 * MBS session ends now. */
void smf_nmbsmf_mbs_session_release_n4mb(smf_mbs_sess_t *mbs_sess);

/* The release of an MBS session once the MBS Policy Association is deleted (or none was made): the AMFs, the MB-UPF, and
 * the answer to the consumer on \p stream, which is NULL when the consumer is gone. */
void smf_nmbsmf_mbs_session_release_continue(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream);

/* The Update applied to the session, the MB-UPF and the AMFs, answered on \p stream (message is for the problem
 * details and may be NULL). Returns false when the consumer was answered with an error. */
/* Applies the MBS policy decision the PCF gave without an Update of the consumer: the QoS flows of the session are those of
 * its PCC rules, and what changed is sent. Returns false when they do not fit the session, which stays as it was. */
bool smf_nmbsmf_mbs_session_policy_apply(smf_mbs_sess_t *mbs_sess);

/* Returns false too while the Update waits for the MB-UPFs that its MBS service area needs */
bool smf_nmbsmf_mbs_session_patch_apply(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream,
        ogs_sbi_message_t *message, OpenAPI_list_t *patch_items, bool has_modifications);
/* The Update that waited for more MB-UPFs (\p mbs_sess->upf_patch_json) goes on, or with \p served false ends: one of them did not
 * take the MBS session, or it is released */
void smf_nmbsmf_mbs_session_patch_resume(smf_mbs_sess_t *mbs_sess, bool served);

/* Nmbsmf_MBSSession Service - MBS Session Update/Patch service operation */
bool smf_nmbsmf_handle_mbs_session_patch(
    smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

/* What a ContextUpdate of an AMF did to the shared delivery information of a multicast MBS session */
typedef enum {
    SMF_MBS_SHARED_UNCHANGED,   /* nothing was stored: the request names no NG-RAN node and carries no leave indication */
    SMF_MBS_SHARED_STORED,      /* the NG-RAN node and the AMF are in the context */
    SMF_MBS_SHARED_RELEASED,    /* the NG-RAN node is out of the context (MBS Distribution Release Request Transfer) */
    SMF_MBS_SHARED_LEFT,        /* the AMF, with its NG-RAN nodes, is out of the context (leave indication) */
} smf_nmbsmf_shared_delivery_e;

/*
 * TS 29.532 V19.3.0 clause 5.3.2.5.1, ContextUpdate by an AMF: the information of the NG-RAN node (ranNodeId) and the
 * AMF (nfcInstanceId) is stored in the context of the multicast MBS session, and "If the Leave indication was received
 * in the request, the MB-SMF shall remove the information of the AMF from the context of the multicast MBS session."
 */
smf_nmbsmf_shared_delivery_e smf_nmbsmf_take_shared_delivery(
        smf_mbs_sess_t *mbs_sess, const OpenAPI_nmbsmf_context_update_req_data_t *request);

/* The MB-UPF \p upf has taken (\p error 0) or not (the HTTP status for the consumer) the change of the N3mb DL tunnel of an NG-RAN
 * node: the ContextUpdate that waits for it in \p stream_id is answered. Does nothing without a OGS_PFCP_MODIFY_MBS_SHARED_ flag. */
void smf_nmbsmf_shared_tunnel_answered(
        smf_mbs_upf_t *upf, uint64_t modify_flags, ogs_pool_id_t stream_id, int error);

/* The ContextUpdates that wait for the MB-UPF get their answer when it will not come any more: the DL tunnel is taken away, the
 * MB-UPF leaves the MBS session, or the MBS session is released. To be called before the removal. */
void smf_nmbsmf_dl_tunnel_removed(smf_mbs_sess_t *mbs_sess, smf_mbs_dl_tunnel_t *tunnel);
void smf_nmbsmf_mbs_upf_removed(smf_mbs_upf_t *upf);
/* The same when the MBS session gets another PFCP session for \p upf, established with the DL tunnels that it has now */
void smf_nmbsmf_mbs_upf_established_again(smf_mbs_upf_t *upf);
void smf_nmbsmf_mbs_session_removed(smf_mbs_sess_t *mbs_sess);

/* The N19mb DL tunnel of a UPF starts (\p start) or ends to receive the MBS session, and the ContextUpdate of \p stream is
 * answered once the MB-UPF has taken it */
bool smf_nmbsmf_change_upf_tunnel(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, smf_mbs_sess_t *mbs_sess,
        bool start, const ogs_ip_t *addr, uint32_t teid);

/* Nmbsmf_MBSSession Service - ContextUpdate service operation (TS 29.532, TS 23.247 cl.7.2.1.4 and cl.7.2.2.4) */
bool smf_nmbsmf_handle_mbs_session_context_update(
    ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

#ifdef __cplusplus
}
#endif

#endif /* SMF_NMBSMF_HANDLER_H */
