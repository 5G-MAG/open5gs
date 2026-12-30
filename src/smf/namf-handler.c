/*
 * Copyright (C) 2019-2023 by Sukchan Lee <acetcom@gmail.com>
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

#include "sbi-path.h"
#include "ngap-path.h"
#include "binding.h"
#include "namf-handler.h"
#include "mbs-amf.h"
#include "mbs-n3mb.h"
#include "mbs-upf-group.h"
#include "mbs-restore.h"
#include "mbs-join.h"
#include "mbs-nas.h"
#include "ngap-build.h"
#include "gsm-command.h"
#include "mbs-assoc.h"
#include "mbs-individual.h"
#include "mbs-location.h"

bool smf_namf_comm_handle_n1_n2_message_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        int state, ogs_sbi_message_t *recvmsg)
{
    smf_ue_t *smf_ue = NULL;
    OpenAPI_n1_n2_message_transfer_rsp_data_t *N1N2MessageTransferRspData;

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);
    ogs_assert(state);
    ogs_assert(recvmsg);

    if (state == SMF_NETWORK_TRIGGERED_SERVICE_REQUEST &&
        recvmsg->res_status != OGS_SBI_HTTP_STATUS_OK &&
        recvmsg->res_status != OGS_SBI_HTTP_STATUS_ACCEPTED)
        smf_namf_comm_user_plane_activation_failed(sess);

    switch (state) {
    case SMF_UE_REQUESTED_PDU_SESSION_ESTABLISHMENT:
        if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_OK) {
/*
 * Non-roaming/LBO: start network-triggered PDU Session Modification at step 11
 * after N1N2 transfer (Establishment Accept) and N2/N4 context sync, ensuring
 * the session is active on UE, RAN, and SMF before applying QoS updates.
 *
 * Home-Routed Roaming: trigger PDU Session Modification at step 13
 * immediately after H-SMF’s CreateSMContext response and H-UPF N4 setup
 * to apply QoS updates without waiting for V-SMF or RAN setup.
 */
            smf_qos_flow_binding(sess);
        } else {
            ogs_error("[%s:%d] HTTP response error [%d]",
                smf_ue->supi, sess->psi, recvmsg->res_status);
        }
        break;

    case SMF_NETWORK_TRIGGERED_SERVICE_REQUEST:
    case SMF_NETWORK_REQUESTED_PDU_SESSION_MODIFICATION:
    case SMF_NETWORK_REQUESTED_QOS_FLOW_MODIFICATION:
    case SMF_TEST_ONLY_MBS_JOIN_TRIGGER:
        N1N2MessageTransferRspData = recvmsg->N1N2MessageTransferRspData;
        if (!N1N2MessageTransferRspData) {
            ogs_error("No N1N2MessageTransferRspData [status:%d]",
                    recvmsg->res_status);
            break;
        }

        if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_OK) {
            if (N1N2MessageTransferRspData->cause ==
                OpenAPI_n1_n2_message_transfer_cause_N1_N2_TRANSFER_INITIATED) {
                if (stream) {
                    if (sess->vsmf_to_hsmf_modify_stream_id >=
                            OGS_MIN_POOL_ID &&
                        sess->vsmf_to_hsmf_modify_stream_id <=
                            OGS_MAX_POOL_ID)
                        ogs_error("N1 N2 modified stream ID [%d]"
                                "has not been used yet",
                                sess->vsmf_to_hsmf_modify_stream_id);
                    sess->vsmf_to_hsmf_modify_stream_id =
                        ogs_sbi_id_from_stream(stream);
                }
            } else {
                ogs_error("Not implemented [cause:%d]",
                        N1N2MessageTransferRspData->cause);
                ogs_assert_if_reached();
            }
        } else if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_ACCEPTED) {
            if (N1N2MessageTransferRspData->cause ==
                OpenAPI_n1_n2_message_transfer_cause_ATTEMPTING_TO_REACH_UE) {
                if (recvmsg->http.location)
                    smf_sess_set_paging_n1n2message_location(
                            sess, recvmsg->http.location);
                else
                    ogs_error("No HTTP Location");

                if (stream) {
                    if (sess->vsmf_to_hsmf_modify_stream_id >=
                            OGS_MIN_POOL_ID &&
                        sess->vsmf_to_hsmf_modify_stream_id <=
                            OGS_MAX_POOL_ID)
                        ogs_error("N1 N2 modified stream ID [%d]"
                                "has not been used yet",
                                sess->vsmf_to_hsmf_modify_stream_id);
                    sess->vsmf_to_hsmf_modify_stream_id =
                        ogs_sbi_id_from_stream(stream);
                }
            } else {
                ogs_error("Not implemented [cause:%d]",
                        N1N2MessageTransferRspData->cause);
                ogs_assert_if_reached();
            }
        } else {

    /*
     * TODO:
     *
     * TS23.502 4.2.3.3 Network Triggered Service Request
     *
     * 3c. [Conditional] SMF responds to the UPF
     *
     * If the SMF receives an indication from the AMF that the UE is
     * unreachable or reachable only for regulatory prioritized service
     * and the SMF determines that Extended Buffering does not apply,
     * the SMF may, based on network policies, either:
     *
     * - indicate to the UPF to stop sending Data Notifications;
     * - indicate to the UPF to stop buffering DL data and
     *   discard the buffered data;
     * - indicate to the UPF to stop sending Data Notifications and
     *   stop buffering DL data and discard the buffered data; or
     * - refrains from sending further Namf_Communication_N1N2MessageTransfer
     *   message for DL data to the AMF while the UE is unreachable.
     */

            ogs_error("[%s:%d] HTTP response error [status:%d cause:%d]",
                smf_ue->supi, sess->psi, recvmsg->res_status,
                N1N2MessageTransferRspData->cause);
        }
        break;

    case SMF_UE_OR_NETWORK_REQUESTED_PDU_SESSION_RELEASE:
    case SMF_ERROR_INDICATON_RECEIVED_FROM_5G_AN:

        N1N2MessageTransferRspData = recvmsg->N1N2MessageTransferRspData;
        if (!N1N2MessageTransferRspData) {
            ogs_error("No N1N2MessageTransferRspData [status:%d]",
                    recvmsg->res_status);
            break;
        }

        if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_ACCEPTED) {
    /*
     * OpenAPI_n1_n2_message_transfer_cause_ATTEMPTING_TO_REACH_UE and
     * HTTP_STATUS_ACCEPTED should be handled here when removing PDU session
     * due to the change of PDU Session Anchor.
     *
     * TS23.502
     * 4.3.4 PDU Session Release
     * 4.3.4.2 UE or network requested PDU Session Release for Non-Roaming
     * and Roaming with Local Breakout
     *
     * 3b. ...
     *
     * The "skip indicator" tells the AMF whether it may skip sending
     * the N1 SM container to the UE (e.g. when the UE is in CM-IDLE state).
     * SMF includes the "skip indicator"
     * in the Namf_Communication_N1N2MessageTransfer
     * except when the procedure is triggered to change PDU Session Anchor
     * of a PDU Session with SSC mode 2.
     *
     * Related Issue #2396
     */
            if (N1N2MessageTransferRspData->cause ==
                OpenAPI_n1_n2_message_transfer_cause_ATTEMPTING_TO_REACH_UE) {
                /* Nothing */
            } else {
                ogs_error("Not implemented [cause:%d]",
                        N1N2MessageTransferRspData->cause);
                ogs_assert_if_reached();
            }
        } else if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_OK) {
            if (N1N2MessageTransferRspData->cause ==
                OpenAPI_n1_n2_message_transfer_cause_N1_MSG_NOT_TRANSFERRED) {
                smf_namf_comm_activate_user_plane(sess);
            } else if (N1N2MessageTransferRspData->cause ==
                OpenAPI_n1_n2_message_transfer_cause_N1_N2_TRANSFER_INITIATED) {
                if (stream) {
                    if (sess->vsmf_to_hsmf_release_stream_id >=
                            OGS_MIN_POOL_ID &&
                        sess->vsmf_to_hsmf_release_stream_id <= OGS_MAX_POOL_ID)
                        ogs_error("N1 N2 released stream ID [%d]"
                                "has not been used yet",
                                sess->vsmf_to_hsmf_release_stream_id);
                    sess->vsmf_to_hsmf_release_stream_id =
                        ogs_sbi_id_from_stream(stream);
                }
            } else {
                ogs_error("Not implemented [cause:%d]",
                        N1N2MessageTransferRspData->cause);
                ogs_assert_if_reached();
            }
        } else {
            ogs_error("[%s:%d] HTTP response error [status:%d cause:%d]",
                smf_ue->supi, sess->psi, recvmsg->res_status,
                N1N2MessageTransferRspData->cause);
        }
        break;

    default:
        ogs_fatal("Unexpected state [%d]", state);
        ogs_assert_if_reached();
    }

    return true;
}

bool smf_namf_comm_handle_n1_n2_message_transfer_failure_notify(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    OpenAPI_n1_n2_msg_txfr_failure_notification_t
        *N1N2MsgTxfrFailureNotification = NULL;

    smf_sess_t *sess = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    N1N2MsgTxfrFailureNotification = recvmsg->N1N2MsgTxfrFailureNotification;
    if (!N1N2MsgTxfrFailureNotification) {
        ogs_error("No N1N2MsgTxfrFailureNotification");
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No N1N2MsgTxfrFailureNotification", NULL, NULL));
        return false;
    }

    if (!N1N2MsgTxfrFailureNotification->cause) {
        ogs_error("No Cause");
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No Cause", NULL, NULL));
        return false;
    }

    if (!N1N2MsgTxfrFailureNotification->n1n2_msg_data_uri) {
        ogs_error("No n1n2MsgDataUri");
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No n1n2MsgDataUri", NULL, NULL));
        return false;
    }

    sess = smf_sess_find_by_paging_n1n2message_location(
        N1N2MsgTxfrFailureNotification->n1n2_msg_data_uri);
    if (!sess) {
        ogs_error("Not found");
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                recvmsg, N1N2MsgTxfrFailureNotification->n1n2_msg_data_uri,
                NULL, NULL));
        return false;
    }

    /*
     * TODO:
     *
     * TS23.502 4.2.3.3 Network Triggered Service Request
     *
     * 5. [Conditional] AMF to SMF:
     * Namf_Communication_N1N2Transfer Failure Notification.
     *
     * When a Namf_Communication_N1N2Transfer Failure Notification
     * is received, SMF informs the UPF (if applicable).
     *
     * Procedure for pause of charging at SMF is specified in clause 4.4.4.
     */
    smf_namf_comm_user_plane_activation_failed(sess);

    ogs_assert(true == ogs_sbi_send_http_status_no_content(stream));
    return true;
}

void smf_namf_comm_activate_user_plane(smf_sess_t *sess)
{
    smf_n1_n2_message_transfer_param_t param;

    ogs_assert(sess);

    memset(&param, 0, sizeof(param));
    param.state = SMF_NETWORK_TRIGGERED_SERVICE_REQUEST;
    param.n2smbuf = ngap_build_pdu_session_resource_setup_request_transfer(sess);
    if (!param.n2smbuf) {
        ogs_error("[%d] User plane activation: no PDU Session Resource Setup Request Transfer", sess->psi);
        return;
    }
    param.n1n2_failure_txf_notif_uri = true;

    sess->up_cnx_state = OpenAPI_up_cnx_state_ACTIVATING;
    smf_namf_comm_send_n1_n2_message_transfer(sess, NULL, &param);
}

void smf_namf_comm_user_plane_activation_failed(smf_sess_t *sess)
{
    ogs_assert(sess);

    if (sess->up_cnx_state == OpenAPI_up_cnx_state_ACTIVATING)
        sess->up_cnx_state = OpenAPI_up_cnx_state_DEACTIVATED;
}

/* Namf_MBSBroadcast Service API */

/* The content of an AMF's answer is taken in, and the MB-UPF is told of the N3mb DL tunnels that came, went or changed
 * (TS 23.247 V18.8.0 cl. 7.3.1 step 8: "To establish the shared tunnel towards the DL GTP tunnel endpoint, the MB-SMF
 * sends an N4mb Session Modification Request to the MB-UPF to allocate the N3mb unicast transport tunnel", cl. 7.3.6
 * step 4: "The MB-SMF performs N4mb Session Modification to let MB-UPF stop the broadcast data forwarding towards the
 * indicated DL tunnel and release the DL tunnel"). */
static void take_amf_answer(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf,
        OpenAPI_operation_status_e operation_status, OpenAPI_list_t *n2_mbs_sm_info_list, ogs_sbi_message_t *recvmsg)
{
    smf_mbs_tunnel_changes_t changes;

    if (smf_mbs_sess_take_amf_answer(mbs_sess, amf, operation_status, n2_mbs_sm_info_list, recvmsg, &changes) > 0)
        smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);
}

/* The NRF instance of the AMF whose address is the host of \p location, the Location header of a "201 Created"
 * (TS 29.518 V18.14.0 cl. 5.6.2.2: the URI of the created context); NULL when no known AMF has that address. */
static const char *amf_instance_id_of_location(const char *location)
{
    char host[128];
    const char *p = strstr(location, "://");
    size_t n = 0;
    unsigned port = 0;
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    if (!p)
        return NULL;
    p += 3;
    while (p[n] && p[n] != ':' && p[n] != '/' && n < sizeof(host) - 1)
        n++;
    memcpy(host, p, n);
    host[n] = 0;
    if (p[n] == ':')
        port = (unsigned)atoi(p + n + 1);

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        ogs_sbi_nf_service_t *nf_service = NULL;
        int i;

        if (nf_instance->nf_type != OpenAPI_nf_type_AMF || !nf_instance->id)
            continue;
        ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
            if (nf_service->fqdn && strcmp(nf_service->fqdn, host) == 0)
                return nf_instance->id;
            for (i = 0; i < nf_service->num_of_addr; i++) {
                ogs_sockaddr_t *addr = nf_service->addr[i].ipv4;
                char buf[OGS_ADDRSTRLEN];

                if (!addr)
                    continue;
                OGS_ADDR(addr, buf);
                if (strcmp(buf, host) == 0 &&
                        (!port || (nf_service->addr[i].is_port ? (unsigned)nf_service->addr[i].port : OGS_PORT(addr)) == port))
                    return nf_instance->id;
            }
        }
    }
    return NULL;
}

bool smf_namf_handle_mbs_broadcast_context_create_response(
        smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, ogs_sbi_message_t *recvmsg)
{
    ogs_debug("Handling MBS Broadcast ContextCreate response");

    ogs_sbi_message_t location_message;
    ogs_sbi_header_t header;
    bool area_changed = false, is_kept = false;
    int rv;

    ogs_assert(mbs_sess);
    ogs_assert(amf);
    ogs_assert(recvmsg);

        // Stores the AMF-assigned mbsContextRef from the Location header of the 201 Created response
        // (TS 29.518 cl.5.6.2.2). Without it there is no way to address this context later for release
        // (DELETE /namf-mbs-bc/v1/mbs-contexts/{mbsContextRef}, TS 29.518 cl.5.6.2.4).
    if (!recvmsg->http.location) {
        ogs_error("MBS Broadcast ContextCreate response: No http.location, cannot capture mbsContextRef");
        return false;
    }

    memset(&header, 0, sizeof(header));
    header.uri = recvmsg->http.location;

    rv = ogs_sbi_parse_header(&location_message, &header);
    if (rv != OGS_OK) {
        ogs_error("MBS Broadcast ContextCreate response: Cannot parse http.location [%s]",
                recvmsg->http.location);
        return false;
    }

    if (!location_message.h.resource.component[1]) {
        ogs_sbi_header_free(&header);
        ogs_error("MBS Broadcast ContextCreate response: No mbsContextRef in Location [%s]",
                recvmsg->http.location);
        return false;
    }

    if (amf->mbs_context_ref)
        ogs_free(amf->mbs_context_ref);
    amf->mbs_context_ref = ogs_strdup(location_message.h.resource.component[1]);
    ogs_assert(amf->mbs_context_ref);
    amf->created_at = ogs_time_now();

    /* the context belongs to this AMF instance: later requests about it go to it and to no other AMF */
    {
        const char *instance_id = amf_instance_id_of_location(recvmsg->http.location);

        if (instance_id) {
            if (amf->nf_instance_id)
                ogs_free(amf->nf_instance_id);
            amf->nf_instance_id = ogs_strdup(instance_id);
        } else if (!amf->nf_instance_id)
            ogs_warn("MBS Broadcast ContextCreate: no known AMF has the address of [%s]; its context is not bound to an AMF",
                    recvmsg->http.location);
    }
    /* the AMF set of the instance, while its profile is known: when the instance fails, an AMF of the set takes over */
    smf_mbs_amf_note_set(amf);
    area_changed = amf->area_changed;
    is_kept = smf_mbs_sess_keeps_context(mbs_sess, amf);
    if (is_kept)
        smf_mbs_sess_amf_known(mbs_sess, amf);
    /* the area may have got TAIs of other AMFs meanwhile */
    mbs_sess->broadcast_context_pending = area_changed && !smf_mbs_sess_area_has_amfs(mbs_sess);
    /* the next session that waits for its context asks now (one Create at a time) */
    smf_mbs_create_pending_contexts();

    ogs_sbi_header_free(&header);

    ogs_info("MBS Broadcast ContextCreate: mbsContextRef[%s]", amf->mbs_context_ref);
    if (!is_kept)
        return true;

    /* TS 29.518 V18.14.0 cl. 5.6.2.2 step 2a: "The 201 Created response shall contain MBS session identifier and may
     * contain one or more N2 MBS Session Management containers". The MBS session identifier names this session;
     * the containers and the completion are taken in. */
    if (recvmsg->ContextCreateRspData) {
        OpenAPI_context_create_rsp_data_t *rsp = recvmsg->ContextCreateRspData;
        ogs_tmgi_t tmgi;

        memset(&tmgi, 0, sizeof(tmgi));
        if (rsp->mbs_session_id && rsp->mbs_session_id->tmgi)
            ogs_sbi_parse_tmgi(&tmgi, rsp->mbs_session_id->tmgi);
        if (!tmgi.mbs_service_id || !mbs_sess->tmgi ||
                smf_mbs_sess_find_by_tmgi_and_area(&tmgi, mbs_sess->location_dependent,
                    mbs_sess->area_session_id) != mbs_sess)
            ogs_error("MBS Broadcast ContextCreate: the mbsSessionId of the 201 does not name this MBS session");
        else
            take_amf_answer(mbs_sess, amf, rsp->operation_status, rsp->n2_mbs_sm_info_list, recvmsg);
    } else {
        ogs_error("MBS Broadcast ContextCreate: the 201 has no content (mbsSessionId is mandatory)");
    }

    return true;
}

/*
 * TS 29.518 V18.14.0 cl. 5.6.2.3 steps 2a and 2b: "On success, "200 OK" shall be returned if additional information
 * needs to be returned in the response." and "On success, "204 No Content" shall be returned if no additional
 * information needs to be returned in the response." Both are success.
 */
bool smf_namf_handle_mbs_broadcast_context_update_response(
        smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, ogs_sbi_message_t *recvmsg)
{
    ogs_assert(mbs_sess);
    ogs_assert(amf);
    ogs_assert(recvmsg);

    if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_NO_CONTENT) {
        ogs_info("MBS Broadcast ContextUpdate: mbsContextRef[%s] updated", amf->mbs_context_ref);
        return true;
    }

    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_OK) {
        ogs_error("MBS Broadcast ContextUpdate: unexpected HTTP response [%d] for mbsContextRef[%s]",
                recvmsg->res_status, amf->mbs_context_ref);
        return false;
    }

    ogs_info("MBS Broadcast ContextUpdate: mbsContextRef[%s] updated, with content", amf->mbs_context_ref);

    /* the 200 "may contain one or more N2 MBS Session Management containers", and "If the AMF received the NG-RAN
     * responses from all involved NG-RAN(s), the AMF shall include an indication of completion of the operation in
     * all NG-RANs." */
    if (recvmsg->ContextUpdateRspData)
        take_amf_answer(mbs_sess, amf, recvmsg->ContextUpdateRspData->operation_status,
                recvmsg->ContextUpdateRspData->n2_mbs_sm_info_list, recvmsg);

    return true;
}

bool smf_namf_handle_mbs_broadcast_context_delete_response(
        smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, ogs_sbi_message_t *recvmsg)
{
    ogs_assert(mbs_sess);
    ogs_assert(amf);
    ogs_assert(recvmsg);

    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_NO_CONTENT) {
        ogs_error("MBS Broadcast ContextDelete: unexpected HTTP response [%d] for mbsContextRef[%s]",
                recvmsg->res_status, amf->mbs_context_ref ? amf->mbs_context_ref : "(none)");
        return false;
    }

    ogs_info("MBS Broadcast ContextDelete: mbsContextRef[%s] released",
            amf->mbs_context_ref ? amf->mbs_context_ref : "(none)");

    return true;
}

/* The "200 OK" with the ContextStatusNotificationResponse that carries \p count answers (\p answers, each a
 * Broadcast Session Transport Response or Failure Transfer) to the Broadcast Session Transport Request Transfer
 * containers of \p notification: one n2MbsSmInfoList entry and one binary part for each, named "ngap-sm-<n>". The
 * transfers stay owned by \p answers. */
ogs_sbi_response_t *smf_namf_build_transport_answers_response(
        OpenAPI_context_status_notification_t *notification, const smf_mbs_transport_answer_t *answers, int count)
{
    char content_id[SMF_MBS_MAX_TRANSPORT_ANSWERS][sizeof(OGS_SBI_CONTENT_NGAP_SM_ID "-99")];
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    OpenAPI_context_status_notification_response_t body;
    OpenAPI_list_t *list = NULL;
    OpenAPI_lnode_t *node = NULL;
    int i;

    ogs_assert(notification);
    ogs_assert(answers);
    ogs_assert(count > 0 && count <= SMF_MBS_MAX_TRANSPORT_ANSWERS);

    memset(&sendmsg, 0, sizeof(sendmsg));
    memset(&body, 0, sizeof(body));
    body.mbs_session_id = OpenAPI_mbs_session_id_copy(NULL, notification->mbs_session_id);
    if (notification->is_area_session_id) {
        body.is_area_session_id = true;
        body.area_session_id = notification->area_session_id;
    }

    list = OpenAPI_list_create();
    for (i = 0; i < count; i++) {
        ogs_snprintf(content_id[i], sizeof(content_id[i]), OGS_SBI_CONTENT_NGAP_SM_ID "-%d", i);
        OpenAPI_list_add(list, OpenAPI_n2_mbs_sm_info_create(
                    answers[i].failure ? OpenAPI_ngap_ie_type_BC_TRA_FAIL : OpenAPI_ngap_ie_type_BC_TRA_RSP,
                    OpenAPI_ref_to_binary_data_create(ogs_strdup(content_id[i])),
                    answers[i].ran_id ? OpenAPI_global_ran_node_id_copy(NULL, answers[i].ran_id) : NULL));
        sendmsg.part[sendmsg.num_of_part].pkbuf = answers[i].transfer;
        sendmsg.part[sendmsg.num_of_part].content_id = content_id[i];
        sendmsg.part[sendmsg.num_of_part].content_type = (char *)OGS_SBI_CONTENT_NGAP_TYPE;
        sendmsg.num_of_part++;
    }
    body.n2_mbs_sm_info_list = list;
    sendmsg.ContextStatusNotificationResponse = &body;

    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);

    if (body.mbs_session_id)
        OpenAPI_mbs_session_id_free(body.mbs_session_id);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);

    return response;
}

/* The answer to the Broadcast Session Transport Request Transfer containers of \p notification (see
 * smf_namf_handle_mbs_broadcast_context_status_notify()). Returns false, with nothing sent, when the notification has
 * no such container. */
static bool smf_namf_send_transport_answers(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg,
        smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, OpenAPI_context_status_notification_t *notification)
{
    smf_mbs_transport_answer_t answers[SMF_MBS_MAX_TRANSPORT_ANSWERS];
    smf_mbs_tunnel_changes_t changes;
    ogs_sbi_response_t *response = NULL;
    int count, i;

    memset(answers, 0, sizeof(answers));
    count = smf_mbs_sess_answer_transport_requests(mbs_sess, amf, notification->n2_mbs_sm_info_list, recvmsg, &changes,
            answers, SMF_MBS_MAX_TRANSPORT_ANSWERS);
    if (changes.count > 0)
        smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);
    if (count < 0) {
        /* more containers than the table allows: refused by the handler before this, kept so that no container is
         * left without its answer whatever the caller did */
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "n2MbsSmInfoList has more than 10 entries", NULL, NULL));
        return true;
    }
    if (count == 0)
        return false;

    response = smf_namf_build_transport_answers_response(notification, answers, count);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    for (i = 0; i < count; i++)
        ogs_pkbuf_free(answers[i].transfer);
    return true;
}

/* One ngranFailureEvent of a ContextStatusNotify of the AMF \p amf: the MB-UPF is told of the DL tunnel that goes
 * (TS 23.527 V18.6.0 clauses 8.3.2.3 step 5 and 8.3.3 step 5), and an NG-RAN that is to get the session again gets
 * a ContextUpdate through the AMF that reported it, with its NG-RAN ID in the ranIdList (clause 8.3.2.3 step 6). */
static void handle_ngran_failure_event(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf,
        OpenAPI_ngran_failure_event_t *event)
{
    smf_mbs_tunnel_changes_t changes;
    smf_mbs_ngran_restore_t restore;

    if (!event)
        return;

    memset(&changes, 0, sizeof(changes));
    smf_mbs_sess_take_ngran_failure_event(mbs_sess, event, &changes, &restore);
    if (changes.count > 0)
        smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);

    if (restore.restore) {
        smf_mbs_sess_send_ngran_restoration(mbs_sess, amf, restore.ran_id);
        ogs_free(restore.ran_id);
    } else if (restore.restore_later) {
        if (amf)
            smf_mbs_sess_schedule_ngran_restoration(mbs_sess, amf, restore.ran_id);
        ogs_free(restore.ran_id);
    }
}

static bool tells_amf_change(const OpenAPI_context_status_notification_t *notification)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(notification->operation_events, node)
        if (node->data && ((OpenAPI_operation_event_t *)node->data)->op_event_type == OpenAPI_op_event_type_AMF_CHANGE)
            return true;
    return false;
}

/* The Namf_MBSBroadcast_ContextStatusNotify of the AMF (TS 29.518 clause 5.6.2.5), at the notifyUri that the
 * ContextCreate gave. The part of the MBS session it is about is found by the TMGI and the Area Session ID, and the
 * AMF by the end of the URI. */
bool smf_namf_handle_mbs_broadcast_context_status_notify(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    OpenAPI_context_status_notification_t *ContextStatusNotification = NULL;
    OpenAPI_mbs_session_id_t *MbsSessionId = NULL;
    ogs_tmgi_t tmgi;
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_amf_t *amf = NULL;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    ContextStatusNotification = recvmsg->ContextStatusNotification;
    if (!ContextStatusNotification) {
        ogs_error("MBS Broadcast ContextStatusNotify: No ContextStatusNotification");
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No ContextStatusNotification", NULL, NULL));
        return false;
    }

    /* TS 29.518 V18.14.0 table 6.5.6.2.4-1: "n2MbsSmInfoList | array(N2MbsSmInfo) | O | 1..10". A longer list is
     * refused as a whole: each of its containers would need its answer, and the response has room for 10. */
    if (ContextStatusNotification->n2_mbs_sm_info_list &&
            ContextStatusNotification->n2_mbs_sm_info_list->count > SMF_MBS_MAX_TRANSPORT_ANSWERS) {
        ogs_error("MBS Broadcast ContextStatusNotify: n2MbsSmInfoList has [%d] entries, at most [%d]",
                (int)ContextStatusNotification->n2_mbs_sm_info_list->count, SMF_MBS_MAX_TRANSPORT_ANSWERS);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "n2MbsSmInfoList has more than 10 entries", NULL, NULL));
        return false;
    }

    MbsSessionId = ContextStatusNotification->mbs_session_id;
    if (!MbsSessionId || !MbsSessionId->tmgi) {
        ogs_error("MBS Broadcast ContextStatusNotify: No mbsSessionId.tmgi");
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No mbsSessionId.tmgi", NULL, NULL));
        return false;
    }

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_sbi_parse_tmgi(&tmgi, MbsSessionId->tmgi);

    /* TS 29.518 V18.14.0 table 6.5.6.2.4-1, areaSessionId: "This IE shall be present if this is a Location
     * dependent broadcast MBS service." It names the part of the MBS session the notification is about. */
    mbs_sess = smf_mbs_sess_find_by_tmgi_and_area(&tmgi,
            ContextStatusNotification->is_area_session_id,
            ContextStatusNotification->area_session_id);
    if (!mbs_sess) {
        ogs_warn("MBS Broadcast ContextStatusNotify: no MBS session found for the given TMGI and Area Session ID");
        /* TS 29.518 defines no specific error cause for this case; a genuine race (e.g. very late
         * notification after this SMF already released the session locally) is not itself malformed. */
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                recvmsg, "No MBS session found for the given TMGI", NULL, NULL));
        return false;
    }

    /* the AMF is the one whose entry id the notification URI ends with (smf_namf_build_mbs_broadcast_context_create_
     * request()) */
    if (recvmsg->h.resource.component[1])
        amf = smf_mbs_sess_amf_find(mbs_sess, (uint32_t)atol(recvmsg->h.resource.component[1]));

    ogs_info("MBS Broadcast ContextStatusNotify: mbsContextRef[%s] "
            "operationStatus[%s] areaSessionId%s n2MbsSmInfo[%s] releasedInd[%s]",
            (amf && amf->mbs_context_ref) ? amf->mbs_context_ref : "(none)",
            OpenAPI_operation_status_ToString(ContextStatusNotification->operation_status),
            ContextStatusNotification->is_area_session_id ? "[present]" : "[absent]",
            (ContextStatusNotification->n2_mbs_sm_info_list &&
             ContextStatusNotification->n2_mbs_sm_info_list->count > 0) ? "present" : "absent",
            ContextStatusNotification->is_released_ind && ContextStatusNotification->released_ind ? "true" : "false");

    /* TS 29.518 V18.14.0 table 6.5.6.2.4-1, releasedInd: "This shall be present and set to "true" if all NG-RANs
     * serving the Broadcast MBS session requested the AMF to release the Broadcast MBS session and the Broadcast
     * MBS session (context) has been released in the AMF." */
    if ((ContextStatusNotification->is_released_ind && ContextStatusNotification->released_ind)) {
        /* TS 29.518 V19.8.0 clause 5.6.2.5: the POST of a status change carries "one or more N2 MBS Session Management containers, if N2 MBS
         * Session Management information (e.g. ... MBS Session Release Response Transfer IE ...) has been received from one or more NG-RANs
         * that needs to be transferred to the NF Service Consumer". The notification that reports the release can carry the Release Response
         * Transfer of the last NG-RAN, so its tunnels are taken out of the MB-UPF before the context is forgotten, as for the notifications
         * that do not release the context. */
        if (ContextStatusNotification->n2_mbs_sm_info_list && ContextStatusNotification->n2_mbs_sm_info_list->count > 0)
            take_amf_answer(mbs_sess, amf, ContextStatusNotification->operation_status,
                    ContextStatusNotification->n2_mbs_sm_info_list, recvmsg);
        smf_mbs_sess_context_released(mbs_sess, amf);
    } else
        /* the containers of the NG-RANs that answered after the AMF's own answer, and the completion of the
         * operation (TS 29.518 cl. 5.6.2.2: "the AMF shall transfer such information by sending one or more
         * Namf_MBSBroadcast_ContextStatusNotify requests to the MB-SMF") */
        take_amf_answer(mbs_sess, amf, ContextStatusNotification->operation_status,
                ContextStatusNotification->n2_mbs_sm_info_list, recvmsg);

    /* An AMF took over a context that the MB-SMF had replaced in the meantime. TS 29.500 V19.7.1 table 5.2.7.2-1: “The notification request is rejected because the callback URI
     * still exists in the receiver of the notification, but the specific resource context identified within the notification content
     * is not found in the NF service consumer.” */
    if (!amf && tells_amf_change(ContextStatusNotification)) {
        ogs_warn("MBS Broadcast ContextStatusNotify: an AMF took over a context that the MBS session mbsSessionRef[%s] does not have "
                "any more", mbs_sess->mbs_session_ref);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                "The broadcast MBS session context has been replaced", NULL, "RESOURCE_CONTEXT_NOT_FOUND"));
        return false;
    }

    /* operationEvents (TS 29.518 V18.14.0 table 6.5.6.2.4-1): "This IE may be present to report a list of operation
     * events related to the Broadcast MBS Session, e.g., when the Broadcast MBS Session is released in one of
     * NG-RANs as required by the NG-RAN, a failure of a NG-RAN." The NG-RAN events are the restoration of TS 23.527
     * V18.6.0 clauses 8.3.2.3 and 8.3.3 (smf_mbs_sess_take_ngran_failure_event()). */
    if (ContextStatusNotification->operation_events &&
            !(ContextStatusNotification->is_released_ind && ContextStatusNotification->released_ind)) {
        OpenAPI_lnode_t *node;

        OpenAPI_list_for_each(ContextStatusNotification->operation_events, node) {
            OpenAPI_operation_event_t *event = node->data;
            OpenAPI_lnode_t *fnode;

            if (!event)
                continue;
            if (event->op_event_type == OpenAPI_op_event_type_AMF_CHANGE) {
                if (!smf_mbs_sess_take_amf_change_event(amf, event))
                    ogs_error("MBS Broadcast ContextStatusNotify: an AMF_CHANGE without the amfId");
                else
                    smf_mbs_sess_amf_known(mbs_sess, amf);
                continue;
            }
            if (event->op_event_type != OpenAPI_op_event_type_NG_RAN_EVENT) {
                ogs_warn("MBS Broadcast ContextStatusNotify: operation event [%s]",
                        OpenAPI_op_event_type_ToString(event->op_event_type));
                continue;
            }
            if (!event->ngran_failure_event_list) {
                /* table 6.5.6.2.8-1: "ngranFailureEventList ... shall be present if the event type is related to a
                 * NG-RAN" */
                ogs_error("MBS Broadcast ContextStatusNotify: an NG_RAN_EVENT without the ngranFailureEventList");
                continue;
            }
            OpenAPI_list_for_each(event->ngran_failure_event_list, fnode)
                handle_ngran_failure_event(mbs_sess, amf, fnode->data);
        }
    }

    /* TS 29.518 V18.14.0 clause 5.6.2.5 step 2a: "On success, if the ContextStatusNotification does not contain a N2
     * MBS Session Management container with a Broadcast Session Transport Request Transfer IE, the NF Service
     * Consumer shall return a "204 No Content" response. If the ContextStatusNotification contains one or more N2
     * MBS Session Management containers encapsulating a Broadcast Session Transport Request Transfer IE, the MB-SMF
     * shall return a "200 OK" with the ContextStatusNotificationResponse containing one or more N2 MBS Session
     * Management containers encapsulating a Broadcast Session Transport Response Transfer IE or a Broadcast Session
     * Transport Failure Transfer IE. For each N2 MBS Session Management container sent towards the AMF, the MB-SMF
     * shall insert the identifier of the NG-RAN node to which the information in the container relates in the
     * corresponding entry of the n2MbsSmInfoList attribute." */
    if (!(ContextStatusNotification->is_released_ind && ContextStatusNotification->released_ind) &&
            smf_namf_send_transport_answers(stream, recvmsg, mbs_sess, amf, ContextStatusNotification))
        return true;

    response = ogs_sbi_build_response(recvmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    return true;
}

/*
 * Namf_MT EnableGroupReachability response (TS 29.518 V18.14.0 cl.5.4.2.4.1).
 *
 * The AMF answers 200 either way; what distinguishes the two cases is whether a body is present. With
 * one, ueConnectedList names the UEs that were already CM-CONNECTED. Without one, every requested UE
 * was CM-IDLE and the AMF has paged them, so the answer arrives later over UEReachabilityInfoNotify
 * instead.
 *
 * ueConnectedList is acted on through smf_mbs_send_activation_n2_transfer() above, which is where
 * cl.7.2.5.2 step 4b's obligation is quoted and where step 8b's identical one also lands.
 */
/*
 * TS 23.247 V18.8.0 cl.7.2.5.2 step 4b: "For each UE in the UE list included in step 4a, if the QoS
 * profile(s) for associated PDU Session has not yet been provided, the SMF invokes
 * Namf_Communication_N1N2MessageTransfer (N2 SM information (PDU Session ID, MBS Session ID, [QoS
 * profile(s) for associated QoS flow(s)], [mapping information between the unicast QoS flow and
 * multicast QoS flow])) to the AMF for the UE which is identified in step 4a."
 *
 * Step 8b asks for the same transfer for the UEs that answer paging, so both callers land here.
 *
 * \p supi_list names the UEs. Each is matched against this MBS session's own joined list rather than
 * looked up globally, so a SUPI the AMF names that never joined this session is ignored rather than
 * sent a modification for a session it is not part of.
 *
 * The N2 SM information is a PDUSessionResourceSetupRequestTransfer that names the MBS sessions the PDU
 * session joined. The bracketed QoS profile and QoS-flow mapping the clause allows are not built: this
 * SMF has no source for either. No N1 content is sent, the clause listing only N2 SM information here.
 */
void smf_mbs_send_activation_n2_transfer(
        smf_mbs_sess_t *mbs_sess, OpenAPI_list_t *supi_list)
{
    OpenAPI_lnode_t *supi_node = NULL, *before = NULL;
    smf_mbs_join_t *join = NULL;

    ogs_assert(mbs_sess);

    if (!supi_list)
        return;

    if (!mbs_sess->tmgi) {
        /* The N2 IE identifies the session by TMGI only, so a session known solely by SSM has nothing
         * to put in it. */
        ogs_error("MBS activation transfer: MBS session has no TMGI");
        return;
    }

    OpenAPI_list_for_each(supi_list, supi_node) {
        char *supi = supi_node->data;

        if (!supi)
            continue;

        /* a UE named again (one per joined PDU session) is sent nothing more */
        for (before = supi_list->first; before != supi_node;
                before = before->next) {
            if (before->data && !strcmp(before->data, supi))
                break;
        }
        if (before != supi_node)
            continue;

        ogs_list_for_each(&mbs_sess->joined_sess_list, join) {
            smf_sess_t *sess = NULL;
            smf_ue_t *smf_ue = NULL;

            sess = smf_sess_find_by_id(join->sess_id);
            if (!sess) continue;

            smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
            if (!smf_ue || !smf_ue->supi) continue;

            if (strcmp(smf_ue->supi, supi) != 0) continue;

            /* TS 23.502 V19.10.0 clause 4.2.3.3: "The SMF needs to setup N3 tunnel to deliver downlink packet to the UE
             * for a PDU Session and the UE is in CM-CONNECTED state: Step 3a contains an N2 message and Step 4a (UP
             * reactivation) is performed." */
            if (sess->up_cnx_state == OpenAPI_up_cnx_state_DEACTIVATED) {
                ogs_info("[%s:%d] MBS activation: N2 SM information sent", smf_ue->supi, sess->psi);
                smf_namf_comm_activate_user_plane(sess);
            }
        }
    }
}

/* TS 23.247 V19.3.0 clause 7.2.5.2 step 2: "If the SMF determines the user plane of the associated PDU session(s) of the
 * UE(s) with respect to the TMGI are activated already, steps 3-8a will be skipped for those UE(s), i.e. executed from step
 * 8b." Step 8b is only for what the NG-RAN was not given, and it got the joined MBS sessions of an active user plane at
 * the join or at its setup: nothing is sent for those UEs, which would leave RRC_INACTIVE to get it. For the others the
 * AMF is asked, in step 3, to reach their UEs. */
void smf_mbs_activate_joined_ues(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL;
    bool reach = false;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&mbs_sess->joined_sess_list, join) {
        smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);

        if (!sess || !smf_ue_find_by_id(sess->smf_ue_id))
            continue;
        if (sess->up_cnx_state == OpenAPI_up_cnx_state_DEACTIVATED)
            reach = true;
    }

    if (reach)
        ogs_expect(smf_sbi_send_enable_group_reachability(mbs_sess) == 0);
}

/* The PDU Session Resource Modify Request Transfer that names an MBS session that the UE already joined */
static ogs_pkbuf_t *joined_mbs_session_modify_transfer(smf_sess_t *sess, const smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_nas_session_info_t info;
    ogs_list_t mbs_list;
    ogs_pkbuf_t *n2smbuf = NULL;

    memset(&info, 0, sizeof(info));
    info.recognized = true;
    info.operation = SMF_MBS_NAS_OPERATION_JOIN;
    info.mbs_sess_found = true;
    info.accepted = true;
    info.tmgi = *mbs_sess->tmgi;
    info.has_area_session_id = mbs_sess->location_dependent;
    info.area_session_id = mbs_sess->area_session_id;
    ogs_list_init(&mbs_list);
    ogs_list_add(&mbs_list, &info.lnode);

    n2smbuf = ngap_build_pdu_session_resource_modify_request_transfer_mbs(sess, &mbs_list);
    ogs_assert(n2smbuf);
    smf_mbs_individual_signalled(sess, &mbs_list, false, true);
    return n2smbuf;
}

/* TS 23.247 V19.3.0 clause 7.2.4.2.3: "If the target NG-RAN node support MBS after the completion of the handover procedure,
 * the SMF provides the MBS session related information including the new Area session ID to NG-RAN via the PDU Session
 * Modification procedure." A node without MBS ignores it. */
void smf_mbs_send_area_session_changes(smf_sess_t *sess)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(sess);

    if (!sess->mbs_area_session_changed)
        return;
    sess->mbs_area_session_changed = false;

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        smf_n1_n2_message_transfer_param_t param;

        if (!mbs_sess->location_dependent || !mbs_sess->tmgi || !smf_mbs_sess_has_joined_ue(mbs_sess, sess->id))
            continue;

        memset(&param, 0, sizeof(param));
        param.state = SMF_NETWORK_REQUESTED_PDU_SESSION_MODIFICATION;
        param.n2smbuf = joined_mbs_session_modify_transfer(sess, mbs_sess);
        ogs_info("[%d] MBS Session[%d]: Area Session ID [%d] sent after the handover", sess->psi, mbs_sess->index,
                mbs_sess->area_session_id);
        smf_namf_comm_send_n1_n2_message_transfer(sess, NULL, &param);
    }
}

/* For step 12, TS 23.247 V19.3.0 clause 7.2.6: "Towards the UE, the SMF provides the MBS service area in N1 SM
 * container to the UE." The N2 SM information names the multicast MBS session: the MBS Session Setup or Modify Request
 * Item has no area (TS 38.413 V19.4.0 clause 9.3.1.212), which the NG-RAN has from steps 3 to 7. A UE that is
 * out of the new area stays joined for the grace period of the operator, if any (mbs-location.h). */
void smf_mbs_send_service_area_update(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(mbs_sess->tmgi);

    ogs_list_for_each(&mbs_sess->joined_sess_list, join) {
        smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);
        smf_n1_n2_message_transfer_param_t param;

        if (!sess)
            continue;

        memset(&param, 0, sizeof(param));
        param.state = SMF_NETWORK_REQUESTED_PDU_SESSION_MODIFICATION;
        param.n1smbuf = gsm_build_pdu_session_modification_command_mbs_area_update(
                sess, mbs_sess->tmgi, mbs_sess->mbs_service_area);
        if (!param.n1smbuf) {
            ogs_error("[%d] MBS service area update: the area cannot be given to the UE", sess->psi);
            return;
        }

        /* the NG-RAN holds no PDU session without user plane */
        if (sess->up_cnx_state != OpenAPI_up_cnx_state_DEACTIVATED)
            param.n2smbuf = joined_mbs_session_modify_transfer(sess, mbs_sess);

        ogs_info("[%d] MBS service area update: PDU Session Modification sent", sess->psi);
        smf_gsm_command_send(sess, NULL, &param);
    }
}

/* TS 23.247 V19.3.0 clause 7.2.6: “For MSK updates, the SMF also triggers PDU Session Modification procedure and provides the updated multicast session security context in the N1 SM container.” */
void smf_mbs_send_security_context_update(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(mbs_sess->tmgi);

    ogs_list_for_each(&mbs_sess->joined_sess_list, join) {
        smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);
        smf_n1_n2_message_transfer_param_t param;

        if (!sess)
            continue;

        memset(&param, 0, sizeof(param));
        param.state = SMF_NETWORK_REQUESTED_PDU_SESSION_MODIFICATION;
        param.n1smbuf = gsm_build_pdu_session_modification_command_mbs_security_update(
                sess, mbs_sess->tmgi, mbs_sess->mbs_security_context);
        if (!param.n1smbuf) {
            ogs_error("MBS Session[%d]: no MSK to give to the UEs", mbs_sess->index);
            return;
        }
        ogs_info("[%d] MBS security information update: PDU Session Modification sent", sess->psi);
        smf_gsm_command_send(sess, NULL, &param);
    }
}

/* Step 2 and step 3 of TS 23.247 V19.3.0 clause 7.2.2.3 for the MBS sessions of the PDU session that wait for them */
static void send_removals_now_or_with_the_user_plane(smf_sess_t *sess)
{
    /* [Implementation-defined] Jaime (UPV): of the two options of step 2 for a UE without user plane, the one that does not
     * page it: "the SMF marks that the UE is to be informed of the MBS Session release" */
    if (sess->up_cnx_state != OpenAPI_up_cnx_state_DEACTIVATED &&
            sess->up_cnx_state != OpenAPI_up_cnx_state_ACTIVATING)
        smf_mbs_send_removals(sess);
    /* the UPF is told at once */
    smf_mbs_individual_update(sess);
}

/* Takes the PDU session out of the MBS session; the UE and the NG-RAN are still to be told */
static void remove_joined_ue(smf_mbs_sess_t *mbs_sess, smf_sess_t *sess, uint8_t cause)
{
    smf_mbs_nas_session_info_t *info = ogs_calloc(1, sizeof(*info));

    ogs_assert(info);
    smf_mbs_nas_session_info_set_tmgi(info, mbs_sess->tmgi);
    info->operation = SMF_MBS_NAS_OPERATION_LEAVE;
    info->mbs_sess_found = true;
    info->rejection_cause = cause;
    /* without user plane the NG-RAN does not hold the PDU session, nor its MBS sessions */
    info->accepted = sess->up_cnx_state != OpenAPI_up_cnx_state_DEACTIVATED;
    ogs_list_add(&sess->mbs_removal_list, &info->lnode);

    smf_mbs_sess_remove_joined_ue(mbs_sess, sess->id);
}

/* TS 23.247 V19.3.0 clause 7.2.2.3: "The SMF checks all joined UEs and perform step 2 to step 9 for each UE." */
void smf_mbs_remove_joined_ues(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL, *next = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each_safe(&mbs_sess->joined_sess_list, next, join) {
        smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);

        if (sess) {
            remove_joined_ue(mbs_sess, sess, SMF_MBS_NAS_CAUSE_SESSION_RELEASED);
            send_removals_now_or_with_the_user_plane(sess);
        } else {
            smf_mbs_sess_remove_joined_ue(mbs_sess, join->sess_id);
        }
    }
    /* the other parts of a location dependent MBS session go on without this one */
    if (mbs_sess->location_dependent)
        smf_mbs_location_area_changed(mbs_sess);
}

void smf_mbs_remove_ue_out_of_area(smf_mbs_sess_t *mbs_sess, smf_sess_t *sess)
{
    ogs_assert(mbs_sess);
    ogs_assert(sess);

    ogs_warn("[%d] MBS Session[%d]: removed, the UE is out of its MBS service area", sess->psi, mbs_sess->index);
    remove_joined_ue(mbs_sess, sess, SMF_MBS_NAS_CAUSE_OUTSIDE_LOCAL_AREA);
    send_removals_now_or_with_the_user_plane(sess);
}

/* TS 23.247 V19.3.0 clause 7.2.2.3: "When the SMF decides to remove a UE from an MBS session:" "based on a request from the
 * UDM (subscription change)" */
void smf_mbs_remove_unauthorized_ue(smf_ue_t *smf_ue)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_sess_t *sess = NULL;

    ogs_assert(smf_ue);

    ogs_list_for_each(&smf_ue->sess_list, sess) {
        bool removed = false;

        ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
            if (!smf_mbs_sess_has_joined_ue(mbs_sess, sess->id) ||
                    smf_ue_mbs_join_authorized(smf_ue, mbs_sess->tmgi, mbs_sess->ssm, mbs_sess->any_ue_ind))
                continue;
            ogs_warn("[%s:%d] MBS Session[%d]: removed, the subscription no longer authorizes it", smf_ue->supi, sess->psi,
                    mbs_sess->index);
            remove_joined_ue(mbs_sess, sess, SMF_MBS_NAS_CAUSE_NOT_AUTHORIZED);
            removed = true;
        }
        if (removed)
            send_removals_now_or_with_the_user_plane(sess);
    }
}

/* Step 3, TS 23.247 V19.3.0 clause 7.2.2.3: "The N1 SM container indicates UE removed from MBS session with appropriate
 * cause (e.g. MBS session release, out of MBS service area, etc.). In N2 SM information, the SMF informs the NG-RAN to
 * remove the UE from the MBS session." */
void smf_mbs_send_removals(smf_sess_t *sess)
{
    smf_mbs_nas_session_info_t *info = NULL;
    smf_n1_n2_message_transfer_param_t param;
    bool ue_informed = false, ran_informed = false;

    ogs_assert(sess);

    if (ogs_list_empty(&sess->mbs_removal_list))
        return;

    smf_mbs_individual_prepare(sess, &sess->mbs_removal_list);
    memset(&param, 0, sizeof(param));
    param.state = SMF_NETWORK_REQUESTED_PDU_SESSION_MODIFICATION;
    ogs_list_for_each(&sess->mbs_removal_list, info) {
        if (!info->ue_left)
            ue_informed = true;
        if (info->accepted)
            ran_informed = true;
    }
    if (ue_informed) {
        param.n1smbuf = gsm_build_pdu_session_modification_command_mbs_removal(sess, &sess->mbs_removal_list);
        ogs_assert(param.n1smbuf);
    }
    if (ran_informed) {
        param.n2smbuf = ngap_build_pdu_session_resource_modify_request_transfer_mbs(sess, &sess->mbs_removal_list);
        ogs_assert(param.n2smbuf);
    }

    ogs_info("[%d] Removal from MBS sessions: PDU Session Modification sent", sess->psi);
    smf_gsm_command_send(sess, NULL, &param);

    smf_mbs_removals_sent_to_ran(sess, &sess->mbs_removal_list, false);
    smf_mbs_individual_signalled(sess, &sess->mbs_removal_list, ue_informed, ran_informed);
    smf_mbs_nas_session_info_list_free(&sess->mbs_removal_list);
}

void smf_mbs_removals_sent_to_ran(smf_sess_t *sess, ogs_list_t *mbs_list, bool ue_left)
{
    smf_mbs_nas_session_info_t *info = NULL;

    ogs_assert(sess);
    ogs_assert(mbs_list);

    ogs_list_for_each(mbs_list, info) {
        smf_mbs_nas_session_info_t *sent = NULL;
        smf_mbs_assoc_t *assoc = NULL;
        smf_mbs_assoc_flow_t *flow = NULL;

        if (!info->recognized || !info->accepted || info->operation != SMF_MBS_NAS_OPERATION_LEAVE)
            continue;
        sent = ogs_calloc(1, sizeof(*sent));
        ogs_assert(sent);
        smf_mbs_nas_session_info_set_tmgi(sent, &info->tmgi);
        sent->operation = info->operation;
        sent->mbs_sess_found = true;
        sent->accepted = true;
        sent->rejection_cause = info->rejection_cause;
        sent->has_area_session_id = info->has_area_session_id;
        sent->area_session_id = info->area_session_id;
        sent->ue_left = ue_left || info->ue_left;
        sent->ran_refusals = info->ran_refusals;
        sent->released_qfi = info->released_qfi;
        assoc = smf_mbs_assoc_find_by_info(sess, info);
        ogs_cpystrn(sent->nid, assoc ? assoc->nid : info->nid, sizeof(sent->nid));
        if (assoc)
            ogs_list_for_each(&assoc->flow_list, flow)
                if (smf_mbs_assoc_flow_to_release_in_ran(sess, assoc, flow))
                    sent->released_qfi |= 1ULL << flow->qfi;
        ogs_list_add(&sess->mbs_removal_sent_list, &sent->lnode);
    }
}

void smf_mbs_removals_taken_by_ran(smf_sess_t *sess)
{
    ogs_assert(sess);

    smf_mbs_nas_session_info_list_free(&sess->mbs_removal_sent_list);
}

/* TS 38.413 V19.4.0 clause 8.2.3.2: “For a PDU session or a QoS flow which failed to be modified, the NG-RAN node shall fall back to the configuration of the PDU session or the QoS flow as it was configured prior to the reception of the PDU SESSION RESOURCE MODIFY REQUEST message.”
 * TS 23.502 V19.10.0 clause 4.3.3.2: “If the N2 SM information indicates failure of whole N2 SM request (i.e. no part of the N2 SM request is successful in (R)AN), the SMF assumes that the NAS PDU, if provided in step 3, was not forwarded by NG-RAN to UE, as described in TS 38.413 [10].”
 *
 * [Implementation-defined] Jaime (UPV): the UE stays out of the MBS session at the SMF, and the modification is sent once more:
 * no clause says what to do with a removal that the NG-RAN refuses. After another refusal the UE, if it was still to be told, gets
 * the command without N2 SM information, and the NG-RAN keeps what it has until the PDU session is set up again. */
void smf_mbs_removals_refused_by_ran(smf_sess_t *sess, bool handover)
{
    smf_mbs_nas_session_info_t *info = NULL, *next = NULL;

    ogs_assert(sess);

    ogs_list_for_each_safe(&sess->mbs_removal_sent_list, next, info) {
        ogs_list_remove(&sess->mbs_removal_sent_list, &info->lnode);
        if (!handover)
            info->ran_refusals++;
        info->accepted = info->ran_refusals < 2;
        if (!info->accepted)
            ogs_error("[%d] The NG-RAN does not remove the UE from the MBS session of TMGI[%s]", sess->psi,
                    info->tmgi.mbs_service_id);
        if (info->accepted || !info->ue_left)
            ogs_list_add(&sess->mbs_removal_list, &info->lnode);
        else
            smf_mbs_nas_session_info_free(info);
    }
    if (!handover)
        smf_mbs_send_removals(sess);
}

static void forget_in(ogs_list_t *list, const ogs_tmgi_t *tmgi)
{
    smf_mbs_nas_session_info_t *info = NULL, *next = NULL;

    ogs_list_for_each_safe(list, next, info) {
        if (memcmp(&info->tmgi.plmn_id, &tmgi->plmn_id, OGS_PLMN_ID_LEN) ||
                ogs_strcasecmp(info->tmgi.mbs_service_id, tmgi->mbs_service_id))
            continue;
        ogs_list_remove(list, &info->lnode);
        smf_mbs_nas_session_info_free(info);
    }
}

void smf_mbs_removals_forget(smf_sess_t *sess, const ogs_tmgi_t *tmgi)
{
    ogs_assert(sess);
    ogs_assert(tmgi);

    forget_in(&sess->mbs_removal_list, tmgi);
    forget_in(&sess->mbs_removal_sent_list, tmgi);
}

void smf_namf_mt_handle_enable_group_reachability_response(
        smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    OpenAPI_enable_group_reachability_rsp_data_t *EnableGroupReachabilityRspData = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(recvmsg);

    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_OK) {
        ogs_error("EnableGroupReachability failed [%d]", recvmsg->res_status);
        return;
    }

    EnableGroupReachabilityRspData = recvmsg->EnableGroupReachabilityRspData;

    if (EnableGroupReachabilityRspData &&
        EnableGroupReachabilityRspData->ue_connected_list) {
        ogs_info("EnableGroupReachability: %d UE(s) already CM-CONNECTED",
                (int)EnableGroupReachabilityRspData->ue_connected_list->count);
        smf_mbs_send_activation_n2_transfer(
                mbs_sess, EnableGroupReachabilityRspData->ue_connected_list);
    } else {
        ogs_info("EnableGroupReachability: no UE CM-CONNECTED, AMF is paging");
    }
}

/* TS 23.247 V19.3.0 clause 7.2.4.2.4: "SMF checks whether the UE is in or out of the MBS service area based on the change
 * notification or UE location information included in Nsmf_PDUSession_UpdateSMContext Request or
 * Namf_MT_UEReachabilityInfoNotify message." A UE that came back in another part of the MBS session is activated in it. */
static void activate_reachable_ues(smf_mbs_sess_t *mbs_sess, OpenAPI_reachable_ue_info_t *info)
{
    OpenAPI_nr_location_t *NrLocation = info->user_location ? info->user_location->nr_location : NULL;
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(info->ue_list, node) {
        smf_ue_t *smf_ue = node->data ? smf_ue_find_by_supi(node->data) : NULL;
        smf_sess_t *sess = NULL;
        smf_mbs_sess_t *part = NULL;

        if (!smf_ue || !NrLocation)
            continue;
        ogs_list_for_each(&smf_ue->sess_list, sess) {
            smf_sess_set_location(sess, NrLocation);
            if (mbs_sess->tmgi)
                part = smf_mbs_sess_find_joined_by_tmgi(mbs_sess->tmgi, sess->id);
            if (part && part != mbs_sess)
                smf_mbs_send_activation_n2_transfer(part, info->ue_list);
        }
    }
    smf_mbs_send_activation_n2_transfer(mbs_sess, info->ue_list);
}

/*
 * Namf_MT UEReachabilityInfoNotify, this SMF's own callback.
 *
 * TS 29.518 V18.14.0 cl.5.4.2.5.1: "The UEReachabilityInfoNotify service operation shall be invoked by
 * the AMF to send a notification towards the notification URI for the UE(s) which are reachable or do
 * not respond to paging."
 *
 * Which MBS session it concerns is not in the body: ReachabilityNotificationData carries only the two
 * UE lists (table 6.3.6.2.10-1). It is carried instead in the URI this SMF chose when it sent the
 * request, whose second path component is the MBS session's own id.
 *
 * The two lists get the two treatments TS 23.247 V18.8.0 cl.7.2.5.2 gives them. reachableUeList is
 * step 8b, the same N2 SM information push step 4b owes the already-connected UEs, so it goes through
 * smf_mbs_send_activation_n2_transfer(). unreachableUeList is step 8a's paging failure: there is
 * nothing to send to a UE that did not answer, so it is recorded and no further attempt is made here.
 */
void smf_namf_mt_handle_ue_reachability_info_notify(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    OpenAPI_reachability_notification_data_t *ReachabilityNotificationData = NULL;
    OpenAPI_lnode_t *node = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    ogs_pool_id_t mbs_sess_id;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    ReachabilityNotificationData = recvmsg->ReachabilityNotificationData;
    if (!ReachabilityNotificationData) {
        ogs_error("No ReachabilityNotificationData");
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No ReachabilityNotificationData", NULL, NULL));
        return;
    }

    if (!recvmsg->h.resource.component[1]) {
        ogs_error("No MBS session in the notification URI");
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No MBS session in the notification URI", NULL, NULL));
        return;
    }

    mbs_sess_id = (ogs_pool_id_t)atoll(recvmsg->h.resource.component[1]);
    mbs_sess = smf_mbs_sess_find_by_id(mbs_sess_id);
    if (!mbs_sess) {
        /* The session was released while its UEs were being paged. Nothing to modify, and nothing the
         * AMF can do about it, so this is answered as a bad reference rather than acted on. */
        ogs_error("MBS Session has already been removed [%s]",
                recvmsg->h.resource.component[1]);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                recvmsg, "MBS Session not found",
                recvmsg->h.resource.component[1], NULL));
        return;
    }

    if (ReachabilityNotificationData->unreachable_ue_list) {
        OpenAPI_list_for_each(
                ReachabilityNotificationData->unreachable_ue_list, node) {
            if (node->data)
                ogs_warn("MBS activation: UE [%s] did not answer paging",
                        (char *)node->data);
        }
    }

    if (ReachabilityNotificationData->reachable_ue_list) {
        OpenAPI_lnode_t *info_node = NULL;

        OpenAPI_list_for_each(
                ReachabilityNotificationData->reachable_ue_list, info_node) {
            OpenAPI_reachable_ue_info_t *info = info_node->data;

            if (!info || !info->ue_list)
                continue;
            activate_reachable_ues(mbs_sess, info);
        }
    }

    memset(&sendmsg, 0, sizeof(sendmsg));
    response = ogs_sbi_build_response(
            &sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

/*
 * Takes out of the context of the session the NG-RAN nodes where the N2 message failed, and their N3mb tunnels (TS 23.527
 * V19.5.0 clause 8.4.1.2: "To enable the MB-SMF to be notified about this failure and to remove the NG RAN node ID from its
 * MBS session context"). Returns the number of entries removed.
 */
static int remove_failed_ran_nodes(smf_mbs_sess_t *mbs_sess, OpenAPI_list_t *failure_list)
{
    OpenAPI_lnode_t *node = NULL;
    int removed = 0;
    smf_mbs_tunnel_changes_t changes;

    OpenAPI_list_for_each(failure_list, node) {
        OpenAPI_ran_failure_t *failure = node->data;
        char *ran_id = NULL;
        int n;

        if (!failure || !failure->ran_id)
            continue;
        ran_id = smf_mbs_ran_id_text(failure->ran_id);
        ogs_assert(ran_id);
        n = smf_mbs_sess_shared_node_remove_ran(mbs_sess, ran_id);
        ogs_warn("MBS session mbsSessionRef[%s]: the N2 message failed at NG-RAN node %s (%s), %d entr%s removed from the context",
                mbs_sess->mbs_session_ref, ran_id,
                failure->ran_failure_cause ? "NGAP cause" : OpenAPI_ran_failure_indication_ToString(failure->ran_failure_indication),
                n, n == 1 ? "y" : "ies");
        removed += n;
        ogs_free(ran_id);
    }

    memset(&changes, 0, sizeof(changes));
    if (removed && smf_mbs_sess_remove_tunnels_without_shared_delivery(mbs_sess, &changes))
        smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);

    return removed;
}

void smf_namf_handle_mbs_multicast_n2_message_transfer_response(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    ogs_assert(mbs_sess);
    ogs_assert(recvmsg);

    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_OK || !recvmsg->MbsN2MessageTransferRspData) {
        ogs_error("MBS session mbsSessionRef[%s]: the AMF refused the N2MessageTransfer [%d]",
                mbs_sess->mbs_session_ref, recvmsg->res_status);
        return;
    }

    ogs_info("MBS session mbsSessionRef[%s]: the AMF answered the N2MessageTransfer with [%s]",
            mbs_sess->mbs_session_ref,
            recvmsg->MbsN2MessageTransferRspData->result == OpenAPI_n2_information_transfer_result_N2_INFO_TRANSFER_INITIATED ?
                "N2_INFO_TRANSFER_INITIATED" : "PARTIAL_N2_INFO_TRANSFER");
    remove_failed_ran_nodes(mbs_sess, recvmsg->MbsN2MessageTransferRspData->failure_list);
}

int smf_namf_take_mbs_comm_notification(const OpenAPI_notification_t *notification)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    ogs_tmgi_t tmgi;

    ogs_assert(notification);

    if (!notification->mbs_session_id || !notification->mbs_session_id->tmgi)
        return -1;

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_sbi_parse_tmgi(&tmgi, notification->mbs_session_id->tmgi);
    mbs_sess = smf_mbs_sess_find_by_tmgi_and_area(&tmgi, notification->is_area_session_id,
            notification->area_session_id);
    if (!mbs_sess)
        return -1;

    return remove_failed_ran_nodes(mbs_sess, notification->failure_list);
}

bool smf_namf_handle_mbs_comm_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    /* table 6.6.6.2.5-1: mbsSessionId (M), failureList (M, 1..N) */
    if (!recvmsg->MbsCommNotification || !recvmsg->MbsCommNotification->mbs_session_id ||
            !recvmsg->MbsCommNotification->failure_list) {
        ogs_error("Namf_MBSCommunication Notify: no Notification, or without mbsSessionId or failureList");
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "Bad Request", "Namf_MBSCommunication Notify without mbsSessionId or failureList", NULL));
        return false;
    }

    if (smf_namf_take_mbs_comm_notification(recvmsg->MbsCommNotification) < 0) {
        ogs_error("Namf_MBSCommunication Notify: no multicast MBS session of the notification");
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, recvmsg,
                    "Not Found", "no multicast MBS session has the MBS Session ID of the notification", NULL));
        return false;
    }

    /* TS 29.518 V19.8.0 clause 5.7.2.3 step 2a: "On success, the NF Service Consumer shall return a "204 No Content" response." */
    memset(&sendmsg, 0, sizeof(sendmsg));
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    return true;
}
