/*
 * Copyright (C) 2019-2026 by Sukchan Lee <acetcom@gmail.com>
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

#include "context.h"
#include "gtp-path.h"
#include "fd-path.h"
#include "pfcp-path.h"
#include "sbi-path.h"
#include "s5c-handler.h"
#include "gn-handler.h"
#include "gx-handler.h"
#include "gy-handler.h"
#include "nnrf-handler.h"
#include "namf-handler.h"
#include "nsmf-handler.h"
#include "npcf-handler.h"
#include "nsmf-handler.h"
#include "nudm-handler.h"
#include "binding.h"
#include "nmbsmf-handler.h"
#include "mbs-redirect.h"
#include "mbs-aoi.h"
#include "mbs-subsc.h"
#include "mbs-ctxsubsc.h"
#include "mbs-ctxcons.h"
#include "nas-path.h"
#include "mbs-restore.h"
#include "mbs-tmgi.h"
#include "mbs-pcf.h"
#include "mbs-chf.h"
#include "pdu-chf.h"

void smf_state_initial(ogs_fsm_t *s, smf_event_t *e)
{
    smf_sm_debug(e);

    ogs_assert(s);

    OGS_FSM_TRAN(s, &smf_state_operational);
}

void smf_state_final(ogs_fsm_t *s, smf_event_t *e)
{
    smf_sm_debug(e);

    ogs_assert(s);
}

void smf_state_operational(ogs_fsm_t *s, smf_event_t *e)
{
    int rv;
    const char *api_version = NULL;
    int service_name_id = OpenAPI_service_name_NULL;

    ogs_pkbuf_t *recvbuf = NULL;
    smf_sess_t *sess = NULL;
    smf_ue_t *smf_ue = NULL;
    smf_gtp_node_t *smf_gnode = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_amf_t *mbs_amf = NULL;
    smf_mbs_subsc_t *mbs_subsc = NULL;
    smf_mbs_ctx_subsc_t *mbs_ctx_subsc = NULL;

    ogs_gtp_xact_t *gtp_xact = NULL;
    ogs_gtp2_message_t gtp2_message;
    ogs_gtp2_sender_f_teid_t gtp2_sender_f_teid;
    ogs_gtp1_message_t gtp1_message;

    ogs_diam_gx_message_t *gx_message = NULL;
    ogs_diam_gy_message_t *gy_message = NULL;
    ogs_diam_s6b_message_t *s6b_message = NULL;

    ogs_pfcp_node_t *pfcp_node = NULL;
    ogs_pfcp_xact_t *pfcp_xact = NULL;
    ogs_pfcp_message_t *pfcp_message = NULL;

    ogs_sbi_stream_t *stream = NULL;
    ogs_pool_id_t stream_id = OGS_INVALID_POOL_ID;
    ogs_sbi_request_t *sbi_request = NULL;
    int state = 0;
    bool unknown_res_status = false;

    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_subscription_data_t *subscription_data = NULL;
    ogs_sbi_response_t *sbi_response = NULL;
    ogs_sbi_message_t sbi_message;
    ogs_sbi_xact_t *sbi_xact = NULL;
    ogs_pool_id_t sbi_xact_id = OGS_INVALID_POOL_ID;
    ogs_sbi_object_t *sbi_object = NULL;
    ogs_pool_id_t sbi_object_id = OGS_INVALID_POOL_ID;

    ogs_nas_5gs_message_t nas_message;
    ogs_pkbuf_t *pkbuf = NULL;
    const uint8_t *nas_data = NULL;
    size_t nas_len = 0;

    smf_sm_debug(e);

    ogs_assert(s);

    switch (e->h.id) {
    case OGS_FSM_ENTRY_SIG:
        break;

    case OGS_FSM_EXIT_SIG:
        break;

    case SMF_EVT_S5C_MESSAGE:
        ogs_assert(e);
        recvbuf = e->pkbuf;
        ogs_assert(recvbuf);

        smf_gnode = e->gnode;
        ogs_assert(smf_gnode);

        if (ogs_gtp2_parse_msg(&gtp2_message, recvbuf) != OGS_OK) {
            ogs_error("ogs_gtp2_parse_msg() failed");
            smf_metrics_inst_global_inc(SMF_METR_GLOB_CTR_S5C_RX_PARSE_FAILED);
            smf_metrics_inst_gtp_node_inc(smf_gnode->metrics, SMF_METR_GTP_NODE_CTR_S5C_RX_PARSE_FAILED);
            ogs_pkbuf_free(recvbuf);
            break;
        }
        e->gtp2_message = &gtp2_message;

        ogs_gtp2_sender_f_teid(&gtp2_sender_f_teid, &gtp2_message);

        rv = ogs_gtp_xact_receive(smf_gnode->gnode, &gtp2_message.h, &gtp_xact);
        if (rv != OGS_OK) {
            ogs_pkbuf_free(recvbuf);
            break;
        }
        e->gtp_xact_id = gtp_xact ? gtp_xact->id : OGS_INVALID_POOL_ID;

        if (gtp2_message.h.teid_presence && gtp2_message.h.teid != 0)
            sess = smf_sess_find_by_teid(gtp2_message.h.teid);

        if (!sess && gtp_xact->local_teid) /* rx no TEID or TEID=0 */
            /* 3GPP TS 29.274 5.5.2: we receive TEID=0 under some
             * conditions, such as cause "Session context not found". In those
             * cases, we still want to identify the local session which
             * originated the message, so try harder by using the TEID we
             * locally stored in xact when sending the original request: */
            sess = smf_sess_find_by_teid(gtp_xact->local_teid);

        switch(gtp2_message.h.type) {
        case OGS_GTP2_ECHO_REQUEST_TYPE:
            smf_s5c_handle_echo_request(gtp_xact, &gtp2_message.echo_request);
            break;
        case OGS_GTP2_ECHO_RESPONSE_TYPE:
            smf_s5c_handle_echo_response(gtp_xact, &gtp2_message.echo_response);
            break;
        case OGS_GTP2_CREATE_SESSION_REQUEST_TYPE:
            smf_metrics_inst_global_inc(SMF_METR_GLOB_CTR_S5C_RX_CREATESESSIONREQ);
            smf_metrics_inst_gtp_node_inc(smf_gnode->metrics, SMF_METR_GTP_NODE_CTR_S5C_RX_CREATESESSIONREQ);
            if (gtp2_message.h.teid == 0) {
                ogs_expect(!sess);
                sess = smf_sess_add_by_gtp2_message(&gtp2_message);
                if (sess)
                    OGS_SETUP_GTP_NODE(sess, smf_gnode->gnode);
            }
            if (!sess) {
                ogs_error("No Session");
                ogs_gtp2_send_error_message(gtp_xact,
                        gtp2_sender_f_teid.teid_presence == true ?
                            gtp2_sender_f_teid.teid : 0,
                        OGS_GTP2_CREATE_SESSION_RESPONSE_TYPE,
                        OGS_GTP2_CAUSE_CONTEXT_NOT_FOUND);
                break;
            }

            if (gtp2_sender_f_teid.teid_presence == true)
                sess->sgw_s5c_teid = gtp2_sender_f_teid.teid;

            ogs_debug("    SGW_S5C_TEID[0x%x], Sender F-TEID(%d)[0x%x]",
                    sess->sgw_s5c_teid,
                    gtp2_sender_f_teid.teid_presence, gtp2_sender_f_teid.teid);

            e->sess_id = sess->id;
            ogs_fsm_dispatch(&sess->sm, e);
            break;
        case OGS_GTP2_DELETE_SESSION_REQUEST_TYPE:
            if (!gtp2_message.h.teid_presence) ogs_error("No TEID");
            smf_metrics_inst_global_inc(SMF_METR_GLOB_CTR_S5C_RX_DELETESESSIONREQ);
            smf_metrics_inst_gtp_node_inc(smf_gnode->metrics, SMF_METR_GTP_NODE_CTR_S5C_RX_DELETESESSIONREQ);
            if (!sess) {
                ogs_error("No Session");
                ogs_gtp2_send_error_message(gtp_xact,
                        gtp2_sender_f_teid.teid_presence == true ?
                            gtp2_sender_f_teid.teid : 0,
                        OGS_GTP2_DELETE_SESSION_RESPONSE_TYPE,
                        OGS_GTP2_CAUSE_CONTEXT_NOT_FOUND);
                break;
            }
            if (gtp2_sender_f_teid.teid_presence == true) {
                if (sess->sgw_s5c_teid != gtp2_sender_f_teid.teid) {
                    ogs_error("Invalid Sender F-TEID [0x%x != 0x%x]",
                        sess->sgw_s5c_teid, gtp2_sender_f_teid.teid);
                    ogs_gtp2_send_error_message(gtp_xact,
                            gtp2_sender_f_teid.teid_presence == true ?
                                gtp2_sender_f_teid.teid : 0,
                            OGS_GTP2_DELETE_SESSION_RESPONSE_TYPE,
                            OGS_GTP2_CAUSE_INVALID_MESSAGE_FORMAT);
                    break;
                }
            }
            e->sess_id = sess->id;
            ogs_fsm_dispatch(&sess->sm, e);
            break;
        case OGS_GTP2_MODIFY_BEARER_REQUEST_TYPE:
            if (!gtp2_message.h.teid_presence) ogs_error("No TEID");
            smf_s5c_handle_modify_bearer_request(
                sess, gtp_xact, recvbuf,
                &gtp2_message.modify_bearer_request, &gtp2_sender_f_teid);
            break;
        case OGS_GTP2_CREATE_BEARER_RESPONSE_TYPE:
            if (!gtp2_message.h.teid_presence) ogs_error("No TEID");
            if (!sess) {
                ogs_error("No Session");
                rv = ogs_gtp_xact_commit(gtp_xact);
                ogs_expect(rv == OGS_OK);
                break;
            }
            smf_s5c_handle_create_bearer_response(
                sess, gtp_xact, &gtp2_message.create_bearer_response);
            break;
        case OGS_GTP2_UPDATE_BEARER_RESPONSE_TYPE:
            if (!gtp2_message.h.teid_presence) ogs_error("No TEID");
            if (!sess) {
                ogs_error("No Session");
                rv = ogs_gtp_xact_commit(gtp_xact);
                ogs_expect(rv == OGS_OK);
                break;
            }
            smf_s5c_handle_update_bearer_response(
                sess, gtp_xact, &gtp2_message.update_bearer_response);
            break;
        case OGS_GTP2_DELETE_BEARER_RESPONSE_TYPE:
            if (!gtp2_message.h.teid_presence) ogs_error("No TEID");
            if (!sess) {
                ogs_error("No Session");
                rv = ogs_gtp_xact_commit(gtp_xact);
                ogs_expect(rv == OGS_OK);
                break;
            }
            e->sess_id = sess->id;
            ogs_fsm_dispatch(&sess->sm, e);
            break;
        case OGS_GTP2_BEARER_RESOURCE_COMMAND_TYPE:
            if (!gtp2_message.h.teid_presence) ogs_error("No TEID");
            smf_s5c_handle_bearer_resource_command(
                sess, gtp_xact,
                &gtp2_message.bearer_resource_command, &gtp2_sender_f_teid);
            break;
        default:
            ogs_warn("Not implemented(type:%d)", gtp2_message.h.type);
            break;
        }
        ogs_pkbuf_free(recvbuf);
        break;

    case SMF_EVT_GN_MESSAGE:
        ogs_assert(e);
        recvbuf = e->pkbuf;
        ogs_assert(recvbuf);

        smf_gnode = e->gnode;
        ogs_assert(smf_gnode);

        if (ogs_gtp1_parse_msg(&gtp1_message, recvbuf) != OGS_OK) {
            ogs_error("ogs_gtp2_parse_msg() failed");
            smf_metrics_inst_global_inc(SMF_METR_GLOB_CTR_GN_RX_PARSE_FAILED);
            smf_metrics_inst_gtp_node_inc(smf_gnode->metrics, SMF_METR_GTP_NODE_CTR_GN_RX_PARSE_FAILED);
            ogs_pkbuf_free(recvbuf);
            break;
        }
        e->gtp1_message = &gtp1_message;

        if (gtp1_message.h.teid != 0) {
            sess = smf_sess_find_by_teid(gtp1_message.h.teid);
        }

        rv = ogs_gtp1_xact_receive(smf_gnode->gnode, &gtp1_message.h, &gtp_xact);
        if (rv != OGS_OK) {
            ogs_pkbuf_free(recvbuf);
            break;
        }
        e->gtp_xact_id = gtp_xact ? gtp_xact->id : OGS_INVALID_POOL_ID;

        switch(gtp1_message.h.type) {
        case OGS_GTP1_ECHO_REQUEST_TYPE:
            smf_gn_handle_echo_request(gtp_xact, &gtp1_message.echo_request);
            break;
        case OGS_GTP1_ECHO_RESPONSE_TYPE:
            smf_gn_handle_echo_response(gtp_xact, &gtp1_message.echo_response);
            break;
        case OGS_GTP1_CREATE_PDP_CONTEXT_REQUEST_TYPE:
            smf_metrics_inst_global_inc(SMF_METR_GLOB_CTR_GN_RX_CREATEPDPCTXREQ);
            smf_metrics_inst_gtp_node_inc(smf_gnode->metrics, SMF_METR_GTP_NODE_CTR_GN_RX_CREATEPDPCTXREQ);
            if (gtp1_message.h.teid == 0) {
                ogs_expect(!sess);
                sess = smf_sess_add_by_gtp1_message(&gtp1_message);
                if (sess)
                    OGS_SETUP_GTP_NODE(sess, smf_gnode->gnode);
            }
            if (!sess) {
                ogs_gtp1_send_error_message(gtp_xact, 0,
                        OGS_GTP1_CREATE_PDP_CONTEXT_RESPONSE_TYPE,
                        OGS_GTP1_CAUSE_CONTEXT_NOT_FOUND);
                break;
            }
            e->sess_id = sess->id;
            ogs_fsm_dispatch(&sess->sm, e);
            break;
        case OGS_GTP1_DELETE_PDP_CONTEXT_REQUEST_TYPE:
            smf_metrics_inst_global_inc(SMF_METR_GLOB_CTR_GN_RX_DELETEPDPCTXREQ);
            smf_metrics_inst_gtp_node_inc(smf_gnode->metrics, SMF_METR_GTP_NODE_CTR_GN_RX_DELETEPDPCTXREQ);
            if (!sess) {
                ogs_gtp1_send_error_message(gtp_xact, 0,
                        OGS_GTP1_DELETE_PDP_CONTEXT_RESPONSE_TYPE,
                        OGS_GTP1_CAUSE_NON_EXISTENT);
                break;
            }
            e->sess_id = sess->id;
            ogs_fsm_dispatch(&sess->sm, e);
            break;
        case OGS_GTP1_UPDATE_PDP_CONTEXT_REQUEST_TYPE:
            smf_gn_handle_update_pdp_context_request(
                sess, gtp_xact, &gtp1_message.update_pdp_context_request);
            break;
        case OGS_GTP1_ERROR_INDICATION_TYPE:
            /* TS 29.060 10.1.1.4 dst port shall be the userplane port (2152) */
            ogs_error("Rx unexpected Error Indication in GTPC port");
            break;
        default:
            ogs_warn("Not implemented(type:%d)", gtp1_message.h.type);
            break;
        }
        ogs_pkbuf_free(recvbuf);
        break;

    case SMF_EVT_GX_MESSAGE:
        ogs_assert(e);
        gx_message = e->gx_message;
        ogs_assert(gx_message);

        sess = smf_sess_find_by_id(e->sess_id);
        ogs_assert(sess);

        switch(gx_message->cmd_code) {
        case OGS_DIAM_GX_CMD_CODE_CREDIT_CONTROL:
            switch(gx_message->cc_request_type) {
            case OGS_DIAM_GX_CC_REQUEST_TYPE_INITIAL_REQUEST:
                ogs_fsm_dispatch(&sess->sm, e);
                break;
            case OGS_DIAM_GX_CC_REQUEST_TYPE_TERMINATION_REQUEST:
                ogs_fsm_dispatch(&sess->sm, e);
                break;
            default:
                ogs_error("Not implemented(%d)", gx_message->cc_request_type);
                break;
            }

            break;
        case OGS_DIAM_GX_CMD_RE_AUTH:
            smf_gx_handle_re_auth_request(sess, gx_message);
            break;
        default:
            ogs_error("Invalid type(%d)", gx_message->cmd_code);
            break;
        }

        OGS_SESSION_DATA_FREE(&gx_message->session_data);
        ogs_free(gx_message);
        break;

    case SMF_EVT_GY_MESSAGE:
        ogs_assert(e);
        gy_message = e->gy_message;
        ogs_assert(gy_message);

        sess = smf_sess_find_by_id(e->sess_id);
        ogs_assert(sess);

        switch(gy_message->cmd_code) {
        case OGS_DIAM_GY_CMD_CODE_CREDIT_CONTROL:
             ogs_fsm_dispatch(&sess->sm, e);
            break;
        case OGS_DIAM_GY_CMD_RE_AUTH:
            smf_gy_handle_re_auth_request(sess, gy_message);
            break;
        default:
            ogs_error("Invalid type(%d)", gy_message->cmd_code);
            break;
        }

        ogs_free(gy_message);
        break;

    case SMF_EVT_S6B_MESSAGE:
        ogs_assert(e);
        s6b_message = e->s6b_message;
        ogs_assert(s6b_message);
        sess = smf_sess_find_by_id(e->sess_id);
        ogs_assert(sess);

        switch(s6b_message->cmd_code) {
        case OGS_DIAM_S6B_CMD_AUTHENTICATION_AUTHORIZATION:
        case OGS_DIAM_S6B_CMD_SESSION_TERMINATION:
            ogs_fsm_dispatch(&sess->sm, e);
            break;
        default:
            ogs_error("Invalid type(%d)", s6b_message->cmd_code);
            break;
        }

        ogs_free(s6b_message);
        break;

    case SMF_EVT_N4_MESSAGE:
        ogs_assert(e);
        recvbuf = e->pkbuf;
        ogs_assert(recvbuf);
        pfcp_message = e->pfcp_message;
        ogs_assert(pfcp_message);
        pfcp_node = e->pfcp_node;
        ogs_assert(pfcp_node);
        ogs_assert(OGS_FSM_STATE(&pfcp_node->sm));

        rv = ogs_pfcp_xact_receive(pfcp_node, &pfcp_message->h, &pfcp_xact);
        if (rv != OGS_OK) {
            ogs_pkbuf_free(recvbuf);
            ogs_pfcp_message_free(pfcp_message);
            break;
        }

        e->pfcp_xact_id = pfcp_xact ? pfcp_xact->id : OGS_INVALID_POOL_ID;

        e->gtp2_message = NULL;
        if (pfcp_xact->gtpbuf) {
            rv = ogs_gtp2_parse_msg(&gtp2_message, pfcp_xact->gtpbuf);
            e->gtp2_message = &gtp2_message;
        }

        ogs_fsm_dispatch(&pfcp_node->sm, e);
        if (OGS_FSM_CHECK(&pfcp_node->sm, smf_pfcp_state_exception)) {
            ogs_error("PFCP state machine exception");
        }

        ogs_pkbuf_free(recvbuf);
        ogs_pfcp_message_free(pfcp_message);
        break;
    case SMF_EVT_MBS_CONS_TIMEOUT:
        smf_mbs_ctx_cons_timeout(e->mbs_sess_id, (uint32_t)e->h.sbi.state);
        break;

    case SMF_EVT_MBS_CONS_READY:
        sess = smf_sess_find_by_id(e->sess_id);
        if (!sess) {
            ogs_error("Session has already been removed");
            break;
        }

        /* only a PDU session whose ACCEPT is still put off is concerned (it may have been released in the meantime) */
        if (sess->mbs_establishment_parked)
            ogs_fsm_dispatch(&sess->sm, e);
        break;

    case SMF_EVT_MBS_NGRAN_RESTORE:
        ogs_assert(e->mbs_ngran_restoration);
        smf_mbs_ngran_restoration_expired(e->mbs_ngran_restoration);
        break;

    case SMF_EVT_MBS_CONTEXT_RETRY:
        smf_mbs_context_retry_expired();
        break;

    case SMF_EVT_MBS_TMGI_EXPIRY:
        smf_tmgi_expiry_expired();
        break;

    case SMF_EVT_MBS_PCF_TIMEOUT:
        smf_mbs_pcf_timeout(e->mbs_sess_id, e->h.sbi.state);
        break;

    case SMF_EVT_MBS_CHF_TIMEOUT:
        smf_mbs_chf_timeout(e->mbs_sess_id, e->h.sbi.state);
        break;

    case SMF_EVT_PDU_CHF_TIMEOUT:
        smf_pdu_chf_timeout(e->sess_id, e->h.sbi.state);
        break;

    case SMF_EVT_MBS_AOI_GRACE:
        smf_mbs_aoi_grace_expired(e->sess_id, (uint32_t)e->h.sbi.state);
        break;

    case SMF_EVT_N4_TIMER:
    case SMF_EVT_N4_NO_HEARTBEAT:
        ogs_assert(e);
        pfcp_node = e->pfcp_node;
        ogs_assert(pfcp_node);
        ogs_assert(OGS_FSM_STATE(&pfcp_node->sm));

        ogs_fsm_dispatch(&pfcp_node->sm, e);
        break;

    case OGS_EVENT_SBI_SERVER:
        sbi_request = e->h.sbi.request;
        ogs_assert(sbi_request);

        stream_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
        ogs_assert(stream_id >= OGS_MIN_POOL_ID &&
                stream_id <= OGS_MAX_POOL_ID);

        stream = ogs_sbi_stream_find_by_id(stream_id);
        if (!stream) {
            ogs_error("STREAM has already been removed [%d]", stream_id);
            break;
        }

        rv = ogs_sbi_parse_request(&sbi_message, sbi_request);
        if (rv != OGS_OK) {
            /* 'sbi_message' buffer is released in ogs_sbi_parse_request() */
            ogs_error("cannot parse HTTP sbi_message");
            ogs_assert(true ==
                ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    NULL, "cannot parse HTTP sbi_message", NULL,
                    NULL));
            break;
        }

        service_name_id = ogs_sbi_service_name_id_from_string(
                sbi_message.h.service.name);
        switch (service_name_id) {
        case OpenAPI_service_name_nudm_sdm:
            api_version = OGS_SBI_API_V2;
            break;
        case OpenAPI_service_name_nchf_convergedcharging:
            /* TS 32.291 V19.7.0 clause 6.1.1: "The {apiVersion} shall be "v3"." */
            api_version = OGS_SBI_API_V3;
            break;
        default:
            api_version = OGS_SBI_API_V1;
        }

        ogs_assert(api_version);
        if (strcmp(sbi_message.h.api.version, api_version) != 0) {
            ogs_error("Not supported version [%s]", sbi_message.h.api.version);
            ogs_assert(true ==
                ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    &sbi_message, "Not supported version", NULL, NULL));
            ogs_sbi_message_free(&sbi_message);
            break;
        }

        switch (service_name_id) {
        case OpenAPI_service_name_nnrf_nfm:

            SWITCH(sbi_message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_NF_STATUS_NOTIFY)
                SWITCH(sbi_message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    {
                        bool handled = ogs_nnrf_nfm_handle_nf_status_notify(stream, &sbi_message);
                        OpenAPI_notification_data_t *notification = sbi_message.NotificationData;

                        if (handled && notification &&
                                notification->event == OpenAPI_notification_event_type_NF_REGISTERED &&
                                notification->nf_profile &&
                                notification->nf_profile->nf_type == OpenAPI_nf_type_AMF) {
                            /* an AMF is there: the sessions that wait for a broadcast context ask for it */
                            smf_mbs_create_pending_contexts();
                        } else if (notification &&
                                notification->event == OpenAPI_notification_event_type_NF_DEREGISTERED &&
                                notification->nf_instance_uri) {
                            /* The AMF instance named by the last segment of the URI is gone (TS 23.527 cl. 8.3.2.4).
                             * Also when the handler did not find the instance: the MB-SMF drops an instance whose
                             * validity expired, and the broadcast contexts held in it are still lost. */
                            const char *last = strrchr(notification->nf_instance_uri, '/');

                            if (last && last[1])
                                smf_mbs_amf_instance_lost(last + 1);
                        }
                    }
                    break;

                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_FORBIDDEN, &sbi_message,
                            "Invalid HTTP method", sbi_message.h.method, NULL));
                END
                break;

            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        sbi_message.h.resource.component[0]);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_BAD_REQUEST, &sbi_message,
                        "Invalid resource name",
                        sbi_message.h.resource.component[0], NULL));
            END
            break;

        case OpenAPI_service_name_nsmf_pdusession:
            SWITCH(sbi_message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_SM_CONTEXTS)
                SWITCH(sbi_message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    SWITCH(sbi_message.h.resource.component[2])
                    CASE(OGS_SBI_RESOURCE_NAME_MODIFY)
                    CASE(OGS_SBI_RESOURCE_NAME_RELEASE)
                        if (!sbi_message.h.resource.component[1]) {
                            ogs_error("No smContextRef [%s]",
                                    sbi_message.h.resource.component[1]);
                            smf_sbi_send_sm_context_update_error_log(
                                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                                    "No smContextRef",
                                    sbi_message.h.resource.component[1]);
                            break;
                        }

                        sess = smf_sess_find_by_sm_context_ref(
                                sbi_message.h.resource.component[1]);

                        if (!sess) {
                            ogs_warn("Not found [%s]", sbi_message.h.uri);
                            smf_sbi_send_sm_context_update_error_log(
                                    stream, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                                    "Not found", sbi_message.h.uri);
                        }
                        break;

                    DEFAULT
                        sess = smf_sess_add_by_sm_context(&sbi_message);
                        if (!sess) {
                            ogs_error("smf_sess_add_by_sbi_message() failed");
                            smf_sbi_send_sm_context_create_error(stream,
                                    OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                                    OGS_SBI_APP_ERRNO_NULL,
                                    "smf_sess_add_by_sbi_message() failed",
                                    NULL, NULL);
                            break;
                        }

                        smf_metrics_inst_by_slice_add(NULL, NULL,
                                SMF_METR_CTR_SM_PDUSESSIONCREATIONREQ, 1);
                    END
                    break;

                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST, &sbi_message,
                            "Invalid HTTP method", sbi_message.h.method,
                            NULL));
                    break;
                END

                if (sess) {
                    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
                    ogs_assert(smf_ue);
                    ogs_assert(OGS_FSM_STATE(&sess->sm));

                    e->sess_id = sess->id;
                    e->h.sbi.message = &sbi_message;
                    ogs_fsm_dispatch(&sess->sm, e);
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_PDU_SESSIONS)
                SWITCH(sbi_message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    SWITCH(sbi_message.h.resource.component[2])
                    CASE(OGS_SBI_RESOURCE_NAME_MODIFY)
                    CASE(OGS_SBI_RESOURCE_NAME_RELEASE)
                        if (!sbi_message.h.resource.component[1]) {
                            ogs_error("No pduSessionRef [%s]",
                                    sbi_message.h.resource.component[1]);
                            smf_sbi_send_hsmf_update_error(stream,
                                    OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                                    OGS_SBI_APP_ERRNO_NULL,
                                    OGS_5GSM_CAUSE_INVALID_MANDATORY_INFORMATION,
                                    "No pduSessionRef",
                                    sbi_message.h.resource.component[1], NULL);
                            break;
                        }

                        sess = smf_sess_find_by_pdu_session_ref(
                                sbi_message.h.resource.component[1]);

                        if (!sess) {
                            ogs_warn("Not found [%s]", sbi_message.h.uri);
                            smf_sbi_send_hsmf_update_error(stream,
                                    OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                                    OGS_SBI_APP_ERRNO_NULL,
                                    OGS_5GSM_CAUSE_INVALID_MANDATORY_INFORMATION,
                                    "Not found", sbi_message.h.uri, NULL);
                        }
                        break;

                    DEFAULT
                        sess = smf_sess_add_by_pdu_session(&sbi_message);
                        if (!sess) {
                            ogs_error("smf_sess_add_by_sbi_message() failed");
                            smf_sbi_send_pdu_session_create_error(stream,
                                OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                                OGS_SBI_APP_ERRNO_NULL,
                                OGS_5GSM_CAUSE_INVALID_MANDATORY_INFORMATION,
                                "smf_sess_add_by_sbi_message() failed",
                                NULL, NULL);
                            break;
                        }

                        smf_metrics_inst_by_slice_add(NULL, NULL,
                                SMF_METR_CTR_SM_PDUSESSIONCREATIONREQ, 1);
                    END
                    break;

                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST, &sbi_message,
                            "Invalid HTTP method", sbi_message.h.method,
                            NULL));
                END

                if (sess) {
                    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
                    ogs_assert(smf_ue);
                    ogs_assert(OGS_FSM_STATE(&sess->sm));

                    e->sess_id = sess->id;
                    e->h.sbi.message = &sbi_message;
                    ogs_fsm_dispatch(&sess->sm, e);
                }
                break;

            CASE(OGS_SBI_RESOURCE_NAME_VSMF_PDU_SESSIONS)
                SWITCH(sbi_message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    if (!sbi_message.h.resource.component[1]) {
                        ogs_error("No smContextRef [%s]",
                                sbi_message.h.resource.component[1]);
                        smf_sbi_send_vsmf_update_error(stream,
                                OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                                OGS_SBI_APP_ERRNO_NULL,
                                OGS_5GSM_CAUSE_INVALID_MANDATORY_INFORMATION,
                                "No smContextRef",
                                sbi_message.h.resource.component[1], NULL);
                        break;
                    }

                    sess = smf_sess_find_by_sm_context_ref(
                            sbi_message.h.resource.component[1]);

                    if (!sess) {
                        ogs_warn("Not found [%s]", sbi_message.h.uri);
                        smf_sbi_send_vsmf_update_error(stream,
                                OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                                OGS_SBI_APP_ERRNO_NULL,
                                OGS_5GSM_CAUSE_INVALID_MANDATORY_INFORMATION,
                                "Not found", sbi_message.h.uri, NULL);
                    }
                    break;

                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST, &sbi_message,
                            "Invalid HTTP method", sbi_message.h.method,
                            NULL));
                    break;
                END

                if (sess) {
                    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
                    ogs_assert(smf_ue);
                    ogs_assert(OGS_FSM_STATE(&sess->sm));

                    e->sess_id = sess->id;
                    e->h.sbi.message = &sbi_message;
                    ogs_fsm_dispatch(&sess->sm, e);
                }
                break;

            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        sbi_message.h.resource.component[0]);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_BAD_REQUEST, &sbi_message,
                        "Invalid resource name",
                        sbi_message.h.resource.component[0], NULL));
            END
            break;

        case OGS_SBI_SERVICE_NAME_ID_NSMF_CALLBACK:
            SWITCH(sbi_message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_MBS_CONTEXT_STATUS_NOTIFY)
                /* ContextStatusNotify of the MB-SMF to the SMF that subscribed to the events of a multicast MBS session context.
                 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.11.1. */
                SWITCH(sbi_message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    smf_mbs_ctx_cons_handle_notify(stream, &sbi_message);
                    break;
                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, &sbi_message,
                            "Invalid HTTP method", sbi_message.h.method, NULL));
                END
                break;
            CASE(OGS_SBI_RESOURCE_NAME_N1_N2_FAILURE_NOTIFY)
                smf_namf_comm_handle_n1_n2_message_transfer_failure_notify(
                        stream, &sbi_message);
                break;
            CASE(OGS_SBI_RESOURCE_NAME_SM_POLICY_NOTIFY)
                if (!sbi_message.h.resource.component[1]) {
                    ogs_error("No smContextRef [%s]",
                            sbi_message.h.resource.component[1]);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST, &sbi_message,
                            "No smContextRef",
                            sbi_message.h.resource.component[1], NULL));
                    break;
                }

                sess = smf_sess_find_by_sm_context_ref(
                        sbi_message.h.resource.component[1]);

                if (!sess) {
                    ogs_warn("Not found [%s]", sbi_message.h.uri);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_NOT_FOUND, &sbi_message,
                            "Not found",
                            sbi_message.h.resource.component[1], NULL));
                    break;
                }

                SWITCH(sbi_message.h.resource.component[2])
                CASE(OGS_SBI_RESOURCE_NAME_UPDATE)
#define ENABLE_PCF_INITIATED_SESSION_RELEASE 0
#if !ENABLE_PCF_INITIATED_SESSION_RELEASE
                    smf_npcf_smpolicycontrol_handle_update_notify(
                            sess, stream, &sbi_message);
                    break;
                CASE(OGS_SBI_RESOURCE_NAME_TERMINATE)
#endif
                    smf_npcf_smpolicycontrol_handle_terminate_notify(
                            sess, stream, &sbi_message);
                    break;
                DEFAULT
                    ogs_error("Invalid resource name [%s]",
                            sbi_message.h.resource.component[0]);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST, &sbi_message,
                            "Invalid resource name",
                            sbi_message.h.resource.component[0], NULL));
                END
                break;
            CASE(OGS_SBI_RESOURCE_NAME_SDMSUBSCRIPTION_NOTIFY)
                smf_nsmf_callback_handle_sdm_data_change_notify(
                        stream, &sbi_message);
                break;
            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        sbi_message.h.resource.component[0]);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_BAD_REQUEST, &sbi_message,
                        "Invalid resource name",
                        sbi_message.h.resource.component[0], NULL));
            END
            break;

        case OpenAPI_service_name_nmbsmf_tmgi:
            /* a MB-SMF that is configured to hand every request over redirects it before the handler looks at it */
            smf_mbs_redirect_begin(sbi_request);
            if (smf_mbs_redirect_answer(stream, &sbi_message, true))
                break;
            SWITCH(sbi_message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_TMGI)
                SWITCH(sbi_message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    smf_nmbsmf_handle_tmgi_allocate(stream, &sbi_message);
                    break;

                CASE(OGS_SBI_HTTP_METHOD_DELETE)
                    smf_nmbsmf_handle_tmgi_deallocate(stream, &sbi_message);
                    break;

                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_FORBIDDEN, &sbi_message,
                            "Invalid HTTP method", sbi_message.h.method, NULL));
                END
                break;

            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        sbi_message.h.resource.component[0]);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_BAD_REQUEST, &sbi_message,
                        "Invalid resource name",
                        sbi_message.h.resource.component[0], NULL));
            END
            break;

        case OpenAPI_service_name_nmbsmf_mbssession:
            smf_mbs_redirect_begin(sbi_request);
            if (smf_mbs_redirect_answer(stream, &sbi_message, true))
                break;
            SWITCH(sbi_message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_MBS_SESSIONS)
                // TS 29.532 ContextUpdate: POST /mbs-sessions/contexts/update, a fixed sub-resource of
                // /mbs-sessions, not a session ref -- checked before the SWITCH below, which otherwise
                // treats any non-NULL component[1] as an unknown session's own mbsSessionRef.
                if (sbi_message.h.resource.component[1] &&
                        ogs_strcasecmp(sbi_message.h.resource.component[1],
                            OGS_SBI_RESOURCE_NAME_CONTEXTS) == 0 &&
                        sbi_message.h.resource.component[2] &&
                        ogs_strcasecmp(sbi_message.h.resource.component[2],
                            OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS) == 0) {
                    /* the subscriptions to the events of multicast MBS session contexts (TS 29.532 V19.3.0 cl. 6.2.3.6
                     * and 6.2.3.7): /mbs-sessions/contexts/subscriptions and
                     * /mbs-sessions/contexts/subscriptions/{subscriptionId} */
                    if (!sbi_message.h.resource.component[3]) {
                        SWITCH(sbi_message.h.method)
                        CASE(OGS_SBI_HTTP_METHOD_POST)
                            smf_nmbsmf_handle_context_status_subscribe(stream, &sbi_message);
                            break;
                        DEFAULT
                            ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                            ogs_assert(true ==
                                ogs_sbi_server_send_error(stream,
                                        OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, &sbi_message,
                                        "Invalid HTTP method", sbi_message.h.method, NULL));
                        END
                        break;
                    }
                    mbs_ctx_subsc = smf_mbs_ctx_subsc_find_by_id(sbi_message.h.resource.component[3]);
                    if (!mbs_ctx_subsc) {
                        ogs_warn("Not found [%s]", sbi_message.h.uri);
                        if (smf_mbs_redirect_answer(stream, &sbi_message, false))
                            break;
                        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                                &sbi_message, "Not Found", "Unknown MBS context subscription", NULL);
                        break;
                    }
                    SWITCH(sbi_message.h.method)
                    CASE(OGS_SBI_HTTP_METHOD_PATCH)
                        smf_nmbsmf_handle_context_status_subscribe_patch(mbs_ctx_subsc, stream, &sbi_message);
                        break;
                    CASE(OGS_SBI_HTTP_METHOD_DELETE)
                        smf_nmbsmf_handle_context_status_unsubscribe(mbs_ctx_subsc, stream, &sbi_message);
                        break;
                    DEFAULT
                        ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                        ogs_assert(true ==
                            ogs_sbi_server_send_error(stream,
                                    OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, &sbi_message,
                                    "Invalid HTTP method", sbi_message.h.method, NULL));
                    END
                    break;
                }
                if (sbi_message.h.resource.component[1] &&
                        ogs_strcasecmp(sbi_message.h.resource.component[1],
                            OGS_SBI_RESOURCE_NAME_CONTEXTS) == 0) {
                    SWITCH(sbi_message.h.method)
                    CASE(OGS_SBI_HTTP_METHOD_POST)
                        smf_nmbsmf_handle_mbs_session_context_update(stream, &sbi_message);
                        break;
                    DEFAULT
                        ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                        ogs_assert(true ==
                            ogs_sbi_server_send_error(stream,
                                    OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, &sbi_message,
                                    "Invalid HTTP method", sbi_message.h.method, NULL));
                    END
                    break;
                }

                SWITCH(sbi_message.h.resource.component[1])
                CASE("OGS_SWITCH_NULL")
                    SWITCH(sbi_message.h.method)
                    CASE(OGS_SBI_HTTP_METHOD_POST)
                        smf_nmbsmf_handle_mbs_session_create(stream, &sbi_message);
                        break;
                    DEFAULT
                        ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                        ogs_assert(true ==
                            ogs_sbi_server_send_error(stream,
                                    OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, &sbi_message,
                                    "Invalid HTTP method", sbi_message.h.method, NULL));
                    END
                    break;
                CASE(OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS)
                    /* the status subscriptions of MBS sessions (TS 29.532 V18.6.0 cl. 6.2.3.4 and 6.2.3.5):
                     * /mbs-sessions/subscriptions and /mbs-sessions/subscriptions/{subscriptionId} */
                    SWITCH(sbi_message.h.resource.component[2])
                    CASE("OGS_SWITCH_NULL")
                        SWITCH(sbi_message.h.method)
                        CASE(OGS_SBI_HTTP_METHOD_POST)
                            smf_nmbsmf_handle_status_subscribe(stream, &sbi_message);
                            break;
                        DEFAULT
                            ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                            ogs_assert(true ==
                                ogs_sbi_server_send_error(stream,
                                        OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, &sbi_message,
                                        "Invalid HTTP method", sbi_message.h.method, NULL));
                        END
                        break;
                    DEFAULT
                        mbs_subsc = smf_mbs_subsc_find_by_id(sbi_message.h.resource.component[2]);
                        if (!mbs_subsc) {
                            ogs_warn("Not found [%s]", sbi_message.h.uri);
                            if (smf_mbs_redirect_answer(stream, &sbi_message, false))
                                break;
                            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                                    &sbi_message, "Not Found", "Unknown MBS session subscription", NULL);
                            break;
                        }
                        SWITCH(sbi_message.h.method)
                        CASE(OGS_SBI_HTTP_METHOD_PATCH)
                            smf_nmbsmf_handle_status_subscribe_patch(mbs_subsc, stream, &sbi_message);
                            break;
                        CASE(OGS_SBI_HTTP_METHOD_DELETE)
                            smf_nmbsmf_handle_status_unsubscribe(mbs_subsc, stream, &sbi_message);
                            break;
                        DEFAULT
                            ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                            ogs_assert(true ==
                                ogs_sbi_server_send_error(stream,
                                        OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, &sbi_message,
                                        "Invalid HTTP method", sbi_message.h.method, NULL));
                        END
                    END
                    break;
                DEFAULT
                    mbs_sess = smf_mbs_sess_find_by_mbs_session_ref(
                            sbi_message.h.resource.component[1]);
                    if (!mbs_sess) {
                        ogs_warn("Not found [%s]", sbi_message.h.uri);
                        if (smf_mbs_redirect_answer(stream, &sbi_message, false))
                            break;
                        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                                &sbi_message, "Not Found", "Unknown MBS Session", NMBSMF_MBSESSION_UNKNOWN_MBS_SESSION);
                        break;
                    }
                    SWITCH(sbi_message.h.method)
                    CASE(OGS_SBI_HTTP_METHOD_DELETE)
                        smf_nmbsmf_handle_mbs_session_release(mbs_sess, stream, &sbi_message);
                        break;

                    CASE(OGS_SBI_HTTP_METHOD_PATCH)
                        smf_nmbsmf_handle_mbs_session_patch(mbs_sess, stream, &sbi_message);
                        break;
                    DEFAULT
                        ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                        ogs_assert(true ==
                            ogs_sbi_server_send_error(stream,
                                OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, &sbi_message,
                                "Invalid HTTP method", sbi_message.h.method, NULL));
                    END
                END
		break;
            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        sbi_message.h.resource.component[0]);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_NOT_FOUND, &sbi_message,
                        "Invalid resource name",
                        sbi_message.h.resource.component[0], NULL));
            END
	    break;

        case OpenAPI_service_name_nchf_convergedcharging:
            SWITCH(sbi_message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_MBS_CHARGING_NOTIFY)
                SWITCH(sbi_message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    smf_mbs_chf_handle_notify(stream, &sbi_message);
                    break;
                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_FORBIDDEN, &sbi_message,
                            "Invalid HTTP method", sbi_message.h.method, NULL));
                END
                break;
            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        sbi_message.h.resource.component[0]);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_BAD_REQUEST, &sbi_message,
                        "Invalid resource name",
                        sbi_message.h.resource.component[0], NULL));
            END
            break;

        case OpenAPI_service_name_namf_mbs_bc:
            SWITCH(sbi_message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_MBS_CONTEXT_STATUS_NOTIFY)
                SWITCH(sbi_message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    smf_namf_handle_mbs_broadcast_context_status_notify(
                            stream, &sbi_message);
                    break;
                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_FORBIDDEN, &sbi_message,
                            "Invalid HTTP method", sbi_message.h.method, NULL));
                END
                break;
            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        sbi_message.h.resource.component[0]);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_BAD_REQUEST, &sbi_message,
                        "Invalid resource name",
                        sbi_message.h.resource.component[0], NULL));
            END
            break;

        case OpenAPI_service_name_namf_mbs_comm:
            SWITCH(sbi_message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_MBS_COMM_NOTIFY)
                SWITCH(sbi_message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    smf_namf_handle_mbs_comm_notify(stream, &sbi_message);
                    break;
                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_FORBIDDEN, &sbi_message,
                            "Invalid HTTP method", sbi_message.h.method, NULL));
                END
                break;
            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        sbi_message.h.resource.component[0]);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_BAD_REQUEST, &sbi_message,
                        "Invalid resource name",
                        sbi_message.h.resource.component[0], NULL));
            END
            break;

        case OpenAPI_service_name_namf_evts:
            SWITCH(sbi_message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_MBS_AOI_NOTIFY)
                SWITCH(sbi_message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    smf_mbs_aoi_handle_notify(stream, &sbi_message);
                    break;
                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_FORBIDDEN, &sbi_message,
                            "Invalid HTTP method", sbi_message.h.method, NULL));
                END
                break;
            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        sbi_message.h.resource.component[0]);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_BAD_REQUEST, &sbi_message,
                        "Invalid resource name",
                        sbi_message.h.resource.component[0], NULL));
            END
            break;

        case OpenAPI_service_name_namf_mt:
            SWITCH(sbi_message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_UE_REACHABILITY_INFO_NOTIFY)
                SWITCH(sbi_message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    smf_namf_mt_handle_ue_reachability_info_notify(
                            stream, &sbi_message);
                    break;
                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_FORBIDDEN, &sbi_message,
                            "Invalid HTTP method", sbi_message.h.method, NULL));
                END
                break;
            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        sbi_message.h.resource.component[0]);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_BAD_REQUEST, &sbi_message,
                        "Invalid resource name",
                        sbi_message.h.resource.component[0], NULL));
            END
            break;

        default:
            ogs_error("Invalid API name [%s]", sbi_message.h.service.name);
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_NOT_FOUND, &sbi_message,
                    "Invalid API name", sbi_message.h.service.name, NULL));
        }

        /* In lib/sbi/server.c, notify_completed() releases 'request' buffer. */
        ogs_sbi_message_free(&sbi_message);
        break;

    case OGS_EVENT_SBI_CLIENT:
        ogs_assert(e);

        sbi_response = e->h.sbi.response;
        ogs_assert(sbi_response);
        rv = ogs_sbi_parse_response(&sbi_message, sbi_response);
        if (rv != OGS_OK) {
            ogs_error("cannot parse HTTP response");
            ogs_sbi_message_free(&sbi_message);
            ogs_sbi_response_free(sbi_response);
            break;
        }

        service_name_id = ogs_sbi_service_name_id_from_string(
                sbi_message.h.service.name);
        switch (service_name_id) {
        case OpenAPI_service_name_nudm_sdm:
            api_version = OGS_SBI_API_V2;
            break;
        case OpenAPI_service_name_nchf_convergedcharging:
            /* TS 32.291 V19.7.0 clause 6.1.1: "The {apiVersion} shall be "v3"." */
            api_version = OGS_SBI_API_V3;
            break;
        default:
            api_version = OGS_SBI_API_V1;
        }

        ogs_assert(api_version);
        if (strcmp(sbi_message.h.api.version, api_version) != 0) {
            ogs_error("Not supported version [%s]", sbi_message.h.api.version);
            ogs_sbi_message_free(&sbi_message);
            ogs_sbi_response_free(sbi_response);
            break;
        }

        switch (service_name_id) {
        case OpenAPI_service_name_nnrf_nfm:

            SWITCH(sbi_message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_NF_INSTANCES)
                nf_instance = e->h.sbi.data;
                ogs_assert(nf_instance);

    /*
     * Guard against dispatching to an FSM that may have been finalized
     * by an asynchronous shutdown triggered by SIGTERM.
     *
     * In init.c’s event_termination(), which can be invoked asynchronously
     * when the process receives SIGTERM, we iterate over all NF instances:
     *     ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance)
     *         ogs_sbi_nf_fsm_fini(nf_instance);
     * and call ogs_fsm_fini() on each instance’s FSM. That finalizes the FSM
     * and its state is reset to zero.
     *
     * After event_termination(), any incoming SBI response—such as an NRF
     * client callback arriving after deregistration—would otherwise be
     * dispatched into a dead FSM and trigger an assertion failure.
     *
     * To avoid this, we check OGS_FSM_STATE(&nf_instance->sm):
     *   - If non-zero, the FSM is still active and can safely handle the event.
     *   - If zero, the FSM has already been finalized by event_termination(),
     *     so we log and drop the event to allow graceful shutdown.
     */
                if (OGS_FSM_STATE(&nf_instance->sm)) {
                    e->h.sbi.message = &sbi_message;
                    ogs_fsm_dispatch(&nf_instance->sm, e);
                } else
                    ogs_error("NF instance FSM has been finalized");

                break;

            CASE(OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS)
                subscription_data = e->h.sbi.data;
                ogs_assert(subscription_data);

                SWITCH(sbi_message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    if (sbi_message.res_status == OGS_SBI_HTTP_STATUS_CREATED ||
                        sbi_message.res_status == OGS_SBI_HTTP_STATUS_OK) {
                        ogs_nnrf_nfm_handle_nf_status_subscribe(
                                subscription_data, &sbi_message);
                    } else {
                        ogs_error("HTTP response error : %d",
                                sbi_message.res_status);
                    }
                    break;

                CASE(OGS_SBI_HTTP_METHOD_PATCH)
                    if (sbi_message.res_status == OGS_SBI_HTTP_STATUS_OK ||
                        sbi_message.res_status ==
                            OGS_SBI_HTTP_STATUS_NO_CONTENT) {
                        ogs_nnrf_nfm_handle_nf_status_update(
                                subscription_data, &sbi_message);
                    } else {
                        ogs_error("[%s] HTTP response error [%d]",
                                subscription_data->id ?
                                    subscription_data->id : "Unknown",
                                sbi_message.res_status);
                    }
                    break;

                CASE(OGS_SBI_HTTP_METHOD_DELETE)
                    if (sbi_message.res_status ==
                            OGS_SBI_HTTP_STATUS_NO_CONTENT)
                        ogs_info("[%s] Subscription deleted",
                                subscription_data->id ?
                                    subscription_data->id : "Unknown");
                    else
                        ogs_error("[%s] HTTP response error [%d]",
                                subscription_data->id ?
                                    subscription_data->id : "Unknown",
                                sbi_message.res_status);

                    ogs_sbi_subscription_data_remove(subscription_data);
                    break;

                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                    ogs_assert_if_reached();
                END
                break;

            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        sbi_message.h.resource.component[0]);
                ogs_assert_if_reached();
            END
            break;

        case OpenAPI_service_name_nnrf_disc:
            SWITCH(sbi_message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_NF_INSTANCES)
                sbi_xact_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
                ogs_assert(sbi_xact_id >= OGS_MIN_POOL_ID &&
                        sbi_xact_id <= OGS_MAX_POOL_ID);

                sbi_xact = ogs_sbi_xact_find_by_id(sbi_xact_id);
                if (!sbi_xact) {
                    /* CLIENT_WAIT timer could remove SBI transaction
                     * before receiving SBI message */
                    ogs_error("SBI transaction has already been removed [%d]",
                            sbi_xact_id);
                    break;
                }

                SWITCH(sbi_message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_GET)
                    if (sbi_message.res_status == OGS_SBI_HTTP_STATUS_OK) {
                        smf_nnrf_handle_nf_discover(sbi_xact, &sbi_message);
                    } else {
                        ogs_error("HTTP response error [%d]",
                                sbi_message.res_status);
                        /* a discovery of the MB-SMF of a multicast MBS session that found none */
                        smf_mbs_ctx_cons_xact_failed(sbi_xact);
                    }
                    break;

                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                    ogs_assert_if_reached();
                END
                break;

            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        sbi_message.h.resource.component[0]);
                ogs_assert_if_reached();
            END
            break;

        case OpenAPI_service_name_nudm_sdm:
        case OpenAPI_service_name_npcf_smpolicycontrol:
        case OpenAPI_service_name_namf_comm:
        case OpenAPI_service_name_nsmf_pdusession:
            sbi_xact_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
            ogs_assert(sbi_xact_id >= OGS_MIN_POOL_ID &&
                    sbi_xact_id <= OGS_MAX_POOL_ID);

            sbi_xact = ogs_sbi_xact_find_by_id(sbi_xact_id);
            if (!sbi_xact) {
                /* CLIENT_WAIT timer could remove SBI transaction
                 * before receiving SBI message */
                ogs_error("SBI transaction has already been removed [%d]",
                        sbi_xact_id);
                break;
            }

            sbi_object_id = sbi_xact->sbi_object_id;
            ogs_assert(sbi_object_id >= OGS_MIN_POOL_ID &&
                    sbi_object_id <= OGS_MAX_POOL_ID);

            if (sbi_xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
                sbi_xact->assoc_stream_id <= OGS_MAX_POOL_ID)
                e->h.sbi.data = OGS_UINT_TO_POINTER(sbi_xact->assoc_stream_id);

            e->h.sbi.state = sbi_xact->state;

            ogs_sbi_xact_remove(sbi_xact);

            /* The answer of the Nudm_SDM_Subscribe of the MBS subscription data (smf_nudm_sdm_subscribe_mbs_data()) belongs to
             * the UE, not to the PDU session whose transaction carried the request: it is handled whether or not that session
             * is still there. */
            if (service_name_id == OpenAPI_service_name_nudm_sdm &&
                e->h.sbi.state == SMF_SDM_STATE_MBS_SUBSCRIBE) {
                smf_nudm_sdm_handle_mbs_data_subscription(&sbi_message);
                break;
            }

            sess = smf_sess_find_by_id(sbi_object_id);
            if (!sess) {
                ogs_error("Session has already been removed");
                break;
            }
            smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
            ogs_assert(smf_ue);

            /* The MBS subscription data fetched at the establishment of the PDU session
             * (gsm_handle_pdu_session_establishment_request()) belongs to no stream and to no state of the session:
             * its answer is only cached, in whatever state the session is when it comes. */
            if (service_name_id == OpenAPI_service_name_nudm_sdm &&
                sbi_message.h.resource.component[1] &&
                strcmp(sbi_message.h.resource.component[1],
                    OGS_SBI_RESOURCE_NAME_5MBS_DATA) == 0) {
                smf_nudm_sdm_handle_mbs_data(sess, &sbi_message);
                break;
            }

            ogs_assert(OGS_FSM_STATE(&sess->sm));

            e->sess_id = sess->id;
            e->h.sbi.message = &sbi_message;

            ogs_fsm_dispatch(&sess->sm, e);
            break;

        case OpenAPI_service_name_nudm_uecm:
            sbi_xact_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
            ogs_assert(sbi_xact_id >= OGS_MIN_POOL_ID &&
                    sbi_xact_id <= OGS_MAX_POOL_ID);

            sbi_xact = ogs_sbi_xact_find_by_id(sbi_xact_id);
            if (!sbi_xact) {
                /* CLIENT_WAIT timer could remove SBI transaction
                 * before receiving SBI message */
                ogs_error("SBI transaction has already been removed [%d]",
                        sbi_xact_id);
                break;
            }

            sbi_object_id = sbi_xact->sbi_object_id;
            ogs_assert(sbi_object_id >= OGS_MIN_POOL_ID &&
                    sbi_object_id <= OGS_MAX_POOL_ID);

            if (sbi_xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
                sbi_xact->assoc_stream_id <= OGS_MAX_POOL_ID)
                stream = ogs_sbi_stream_find_by_id(sbi_xact->assoc_stream_id);

            state = sbi_xact->state;
            ogs_assert(state);

            ogs_sbi_xact_remove(sbi_xact);

            sess = smf_sess_find_by_id(sbi_object_id);
            if (!sess) {
                ogs_error("Session has already been removed");
                break;
            }
            smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
            ogs_assert(smf_ue);

            if (state == SMF_UECM_STATE_REGISTERED ||
                state == SMF_UECM_STATE_REGISTERED_HR) {
                /* SMF Registration */
                if (sbi_message.res_status != OGS_SBI_HTTP_STATUS_OK &&
                    sbi_message.res_status != OGS_SBI_HTTP_STATUS_CREATED)
                    unknown_res_status = true;
            } else if (state == SMF_UECM_STATE_DEREG_BY_AMF ||
                        state == SMF_UECM_STATE_DEREG_BY_AMF_HR ||
                        state == SMF_UECM_STATE_DEREG_BY_N1N2 ||
                        state == SMF_UECM_STATE_DEREG_BY_N1N2_HR) {
                /* SMF Deregistration */
                if (sbi_message.res_status != OGS_SBI_HTTP_STATUS_NO_CONTENT)
                    unknown_res_status = true;
            } else {
                ogs_fatal("Unknown state [%d]", state);
                ogs_assert_if_reached();
            }

            if (unknown_res_status == true) {
                char *strerror = ogs_msprintf(
                    "[%s:%d] HTTP response error [%d] state [%d]",
                    smf_ue->supi, sess->psi, sbi_message.res_status, state);
                ogs_assert(strerror);

                ogs_error("%s", strerror);
                if (stream)
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                            NULL, strerror, NULL, NULL));
                ogs_free(strerror);
                break;
            }

            if (state == SMF_UECM_STATE_REGISTERED) {
                if (stream)
                    ogs_assert(true ==
                            ogs_sbi_send_http_status_no_content(stream));
                else
                    ogs_error("Stream has already been removed");

                smf_metrics_inst_by_slice_add(
                        &sess->serving_plmn_id, &sess->s_nssai,
                        SMF_METR_CTR_SM_PDUSESSIONCREATIONSUCC, 1);
            } else if (state == SMF_UECM_STATE_REGISTERED_HR) {
                if (stream)
                    smf_sbi_send_pdu_session_created_data(sess, stream);
                else
                    ogs_error("Stream has already been removed");

                smf_metrics_inst_by_slice_add(
                        &sess->serving_plmn_id, &sess->s_nssai,
                        SMF_METR_CTR_SM_PDUSESSIONCREATIONSUCC, 1);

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

            } else if (state == SMF_UECM_STATE_DEREG_BY_AMF) {
/*
 * Handle deregistration states SMF_UECM_STATE_DEREG_BY_AMF and
 * SMF_UECM_STATE_DEREG_BY_N1N2: context has been removed by AMF or
 * by NAS (N1/N2) procedures, respectively.
 *
 * In 3GPP TS 23.501, two related flows must be coordinated:
 *  - PDU Session Release: Figure 4.3.4.2-1, steps 11 to 15
 *  - PDU Session Establishment: Figure 4.3.2.2.1-1, steps 16a to 16c
 *
 * Normally, step 11 (SMContextStatusNotify) informs the AMF that the SM
 * Context has been released, and SMF would then delete the session state.
 * However, if the AMF triggers a release while a new establishment is still
 * underway (the PFCP Modification and NAS Registration in steps 16a–16c),
 * deleting the context too early causes those procedures to fail.
 *
 * To avoid this race, we defer step 11 until after steps 12–15 complete:
 * subscription termination, policy cleanup, and UDM deregistration. This
 * delay allows both the old (released) context and the new (establishing)
 * context to coexist in SMF, so that PFCP and NAS messages can still find
 * the correct context. Only once all cleanup is done do we invoke the
 * SMContextStatusNotify and remove the session state.
 *
 * This ensures:
 *  - PFCP Modification (step 16a) still locates its context
 *  - NAS Registration (steps 16b–16c) can finish successfully
 *  - The final cleanup (deferred step 11) does not interrupt any in-flight
 *    procedures
 *
 * If you attempt to address this:
 *
 * Legacy flow:
 *   sess = smf_sess_find_by_psi(...);
 *   if (sess) { smf_sess_remove(sess); }
 *   sess = smf_sess_add_by_psi(...);
 *
 *  - Do not use smf_sess_find_by_psi() to remove old contexts here.
 *  - Call only smf_sess_add_by_psi() to add the new session.
 *  - Since PSI duplicates may occur without an explicit release, you must
 *    design a separate cleanup mechanism (e.g., periodic purge, release
 *    tracking, or context deduplication) that safely detects and removes
 *    stale SM Context entries outside of this path.
 */
                /* SMF Deregistration */
                if (stream)
                    ogs_assert(true ==
                            ogs_sbi_send_http_status_no_content(stream));
                else
                    ogs_error("Stream has already been removed");

                SMF_SESS_CLEAR(sess);
            } else if (state == SMF_UECM_STATE_DEREG_BY_N1N2) {
                ogs_assert(true == smf_sbi_send_sm_context_status_notify(sess));
                SMF_SESS_CLEAR(sess);
            } else if (state == SMF_UECM_STATE_DEREG_BY_AMF_HR) {
    /*
     * Network-requested PDU Session Release(DUPLICATED)
     *
     * 1.  V: OGS_PFCP_MODIFY_HOME_ROUTED_ROAMING|OGS_PFCP_MODIFY_UL_ONLY|
     *        OGS_PFCP_MODIFY_DEACTIVATE
     * 2.  V: OGS_PFCP_DELETE_TRIGGER_AMF_UPDATE_SM_CONTEXT,
     * 3.  V: OpenAPI_request_indication_NW_REQ_PDU_SES_REL
     * 4.  V: smf_nsmf_pdusession_build_hsmf_update_data
     * 5.  H: smf_nsmf_handle_update_data_in_hsmf
     * 6.  H: OpenAPI_request_indication_NW_REQ_PDU_SES_REL
     * 6.  H: e->h.sbi.state = OGS_PFCP_DELETE_TRIGGER_AMF_UPDATE_SM_CONTEXT
     * 7.  H: ogs_sbi_send_http_status_no_content
     * 8.  H: OGS_FSM_TRAN(s, smf_gsm_state_wait_pfcp_deletion)
     * 9.  H: smf_sbi_cleanup_session(SMF_UECM_STATE_DEREG_BY_AMF_HR
     *                                SMF_SBI_CLEANUP_MODE_POLICY_FIRST);
     * 10. H: OGS_FSM_TRAN(s, smf_gsm_state_5gc_session_will_deregister);
     * 11. H*: SMF_SESS_CLEAR(sess)
     * 12. V: e->h.sbi.state = OGS_PFCP_DELETE_TRIGGER_AMF_UPDATE_SM_CONTEXT
     * 13. V: OGS_FSM_TRAN(s, smf_gsm_state_wait_pfcp_deletion)
     * 14. V: ogs_sbi_send_http_status_no_content
     * 15. V: OGS_FSM_TRAN(s, smf_gsm_state_session_will_release);
     *
     * Network-requested PDU Session Release
     *
     * 1.  V: smf_nsmf_handle_release_sm_context
     * 2.  V: OGS_PFCP_MODIFY_HOME_ROUTED_ROAMING|OGS_PFCP_MODIFY_UL_ONLY|
     *        OGS_PFCP_MODIFY_DEACTIVATE
     * 3.  V: OGS_PFCP_DELETE_TRIGGER_AMF_RELEASE_SM_CONTEXT
     * 4.  V: smf_nsmf_pdusession_build_release_data
     * 5.  H: smf_nsmf_handle_release_data_in_hsmf
     * 6.  H: e->h.sbi.state = OGS_PFCP_DELETE_TRIGGER_AMF_RELEASE_SM_CONTEXT
     * 7.  H: OGS_FSM_TRAN(s, smf_gsm_state_wait_pfcp_deletion)
     * 8.  H: ogs_sbi_send_http_status_no_content
     * 9.  H: smf_sbi_cleanup_session(SMF_UECM_STATE_DEREG_BY_AMF_HR
     *                                SMF_SBI_CLEANUP_MODE_POLICY_FIRST);
     * 10. H: OGS_FSM_TRAN(s, smf_gsm_state_5gc_session_will_deregister);
     * 11. H*: SMF_SESS_CLEAR(sess)
     * 12. V: smf_nsmf_handle_release_data_in_hsmf
     * 13. V: e->h.sbi.state = OGS_PFCP_DELETE_TRIGGER_AMF_RELEASE_SM_CONTEXT
     * 14. V: OGS_FSM_TRAN(s, smf_gsm_state_wait_pfcp_deletion)
     * 15. V: ogs_sbi_send_http_status_no_content
     * 16. V: OGS_FSM_TRAN(s, smf_gsm_state_session_will_release);
     */
                SMF_SESS_CLEAR(sess);
            } else if (state == SMF_UECM_STATE_DEREG_BY_N1N2_HR) {
    /*
     * UE-requested PDU Session Release
     *
     * 1.  V: OGS_PFCP_MODIFY_HOME_ROUTED_ROAMING|OGS_PFCP_MODIFY_UL_ONLY|
     *        OGS_PFCP_MODIFY_DEACTIVATE
     * 2.  V: OGS_PFCP_DELETE_TRIGGER_UE_REQUESTED
     * 3.  V: OpenAPI_request_indication_UE_REQ_PDU_SES_REL
     * 4.  V: smf_nsmf_pdusession_build_hsmf_update_data
     * 5.  H: smf_nsmf_handle_update_data_in_hsmf
     * 6.  H: OpenAPI_request_indication_UE_REQ_PDU_SES_REL
     * 6.  H: e->h.sbi.state = OGS_PFCP_DELETE_TRIGGER_UE_REQUESTED
     * 7.  H: ogs_sbi_send_http_status_no_content
     * 8.  H: OGS_FSM_TRAN(s, smf_gsm_state_wait_pfcp_deletion)
     * 9.  H: smf_nsmf_pdusession_build_vsmf_update_data
     * 10. H: OGS_FSM_TRAN(s, smf_gsm_state_wait_5gc_n1_n2_release);
     * 11. V: smf_nsmf_handle_update_data_in_vsmf
     * 12. V: OpenAPI_request_indication_UE_REQ_PDU_SES_REL
     * 13. V: e->h.sbi.state = OGS_PFCP_DELETE_TRIGGER_UE_REQUESTED
     * 14. V: OGS_FSM_TRAN(s, smf_gsm_state_wait_pfcp_deletion)
     * 15. V: ngap_build_pdu_session_resource_release_command_transfer+
     *        gsm_build_pdu_session_release_command
     * 16  V: OGS_FSM_TRAN(&sess->sm, smf_gsm_state_wait_5gc_n1_n2_release)
     * 17. V: ogs_sbi_send_http_status_no_content(stream)
     * 18. V: case OpenAPI_n2_sm_info_type_PDU_RES_REL_RSP:
     *        case OGS_NAS_5GS_PDU_SESSION_RELEASE_COMPLETE:
     * 19. V: ogs_sbi_send_http_status_no_content(n1_n2_released_stream)
     * 20. V: OGS_FSM_TRAN(s, smf_gsm_state_5gc_session_will_deregister);
     * 21. H: case OGS_EVENT_SBI_CLIENT:
     * 22. H: CASE(OGS_SBI_RESOURCE_NAME_VSMF_PDU_SESSIONS)
     * 23. H: smf_sbi_cleanup_session(SMF_UECM_STATE_DEREG_BY_N1N2_HR
     *                                SMF_SBI_CLEANUP_MODE_POLICY_FIRST);
     * 24. H*: smf_sbi_send_status_notify+SMF_SESS_CLEAR(sess)
     * 25. V: case OGS_EVENT_SBI_SERVER:
     * 26. V: CASE(OGS_SBI_RESOURCE_NAME_VSMF_PDU_SESSIONS)
     * 27. V: ogs_sbi_send_http_status_no_content+
     *        smf_sbi_send_sm_context_status_notify
     * 28. V: OGS_FSM_TRAN(s, smf_gsm_state_session_will_release);
     */
                ogs_assert(true == smf_sbi_send_status_notify(sess));
                SMF_SESS_CLEAR(sess);
            }

            break;

        case OpenAPI_service_name_namf_mbs_bc:
            sbi_xact_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
            ogs_assert(sbi_xact_id >= OGS_MIN_POOL_ID &&
                    sbi_xact_id <= OGS_MAX_POOL_ID);

            sbi_xact = ogs_sbi_xact_find_by_id(sbi_xact_id);
            if (!sbi_xact) {
                /* CLIENT_WAIT timer could remove SBI transaction
                 * before receiving SBI message */
                ogs_error("SBI transaction has already been removed [%d]",
                        sbi_xact_id);
                break;
            }

            /* BUG FIX: sbi_object_id (== mbs_sess->id, set by smf_sbi_old_discover_and_send() via
             * ogs_sbi_xact_add(mbs_sess->id, ...)) was never used to look the session back up here, so
             * the response handlers had no way to record anything against it (e.g. the mbsContextRef
             * needed later to release the context). Mirrors the NUDM_UECM case above. */
            mbs_sess = smf_mbs_sess_find_by_id(sbi_xact->sbi_object_id);

            /* the AMF entry of the request is in the transaction's state (smf_sbi_old_discover_and_send()) */
            if (mbs_sess)
                mbs_amf = smf_mbs_sess_amf_find(mbs_sess, (uint32_t)sbi_xact->state);

            ogs_sbi_xact_remove(sbi_xact);

            if (!mbs_sess) {
                ogs_error("MBS Session has already been removed");
                break;
            }

            if (!mbs_amf) {
                ogs_error("MBS Session mbsSessionRef[%s]: the AMF of the response is not (any longer) one of the "
                        "session", mbs_sess->mbs_session_ref);
                break;
            }

            SWITCH(sbi_message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_MBS_CONTEXTS)
                SWITCH(sbi_message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    if (sbi_message.h.resource.component[1]) {
                        /* POST on the individual context: ContextUpdate. The context stays, whatever the answer,
                         * except that the AMF does not know it: it restarted (TS 23.527 V18.6.0 cl. 8.3.2.4) */
                        if (sbi_message.res_status == OGS_SBI_HTTP_STATUS_NOT_FOUND)
                            smf_mbs_amf_context_lost(mbs_sess, mbs_amf);
                        else
                            smf_mbs_amf_takeover_answered(mbs_sess, mbs_amf,
                                    smf_namf_handle_mbs_broadcast_context_update_response(
                                        mbs_sess, mbs_amf, &sbi_message));
                    } else if (sbi_message.res_status == OGS_SBI_HTTP_STATUS_CREATED) {
                        if (!smf_namf_handle_mbs_broadcast_context_create_response(
                                mbs_sess, mbs_amf, &sbi_message))
                            smf_mbs_sess_amf_remove(mbs_sess, mbs_amf);
                    } else {
                        /* only an AMF that answered success is stored as a downstream node */
                        ogs_error("HTTP response error : %d",
                                sbi_message.res_status);
                        smf_mbs_sess_amf_remove(mbs_sess, mbs_amf);
                        smf_mbs_context_create_failed(mbs_sess);
                    }
                    break;

                CASE(OGS_SBI_HTTP_METHOD_DELETE)
                    smf_namf_handle_mbs_broadcast_context_delete_response(
                            mbs_sess, mbs_amf, &sbi_message);
                    smf_mbs_sess_amf_remove(mbs_sess, mbs_amf);
                    break;

                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", sbi_message.h.method);
                    ogs_assert_if_reached();
                END
                break;

            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        sbi_message.h.resource.component[0]);
                ogs_assert_if_reached();
            END
            break;

        case OpenAPI_service_name_nchf_convergedcharging:
            sbi_xact_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
            ogs_assert(sbi_xact_id >= OGS_MIN_POOL_ID &&
                    sbi_xact_id <= OGS_MAX_POOL_ID);

            sbi_xact = ogs_sbi_xact_find_by_id(sbi_xact_id);
            if (!sbi_xact) {
                /* CLIENT_WAIT timer could remove SBI transaction
                 * before receiving SBI message */
                ogs_error("SBI transaction has already been removed [%d]",
                        sbi_xact_id);
                break;
            }

            /* the charging of a PDU session of a multicast service (src/smf/pdu-chf.c) marks the state of its transactions */
            if (sbi_xact->state & SMF_PDU_CHF_XACT_FLAG) {
                int pdu_chf_state = sbi_xact->state;

                sess = smf_sess_find_by_id(sbi_xact->sbi_object_id);
                ogs_sbi_xact_remove(sbi_xact);
                if (!sess) {
                    ogs_error("PDU session has already been removed");
                    break;
                }
                smf_pdu_chf_handle_response(sess, pdu_chf_state, &sbi_message);
                break;
            }

            mbs_sess = smf_mbs_sess_find_by_id(sbi_xact->sbi_object_id);
            {
                int chf_state = sbi_xact->state;

                ogs_sbi_xact_remove(sbi_xact);

                if (!mbs_sess) {
                    ogs_error("MBS Session has already been removed");
                    break;
                }
                smf_mbs_chf_handle_response(mbs_sess, chf_state, &sbi_message);
            }
            break;

        case OpenAPI_service_name_npcf_mbspolicycontrol:
            sbi_xact_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
            ogs_assert(sbi_xact_id >= OGS_MIN_POOL_ID &&
                    sbi_xact_id <= OGS_MAX_POOL_ID);

            sbi_xact = ogs_sbi_xact_find_by_id(sbi_xact_id);
            if (!sbi_xact) {
                /* CLIENT_WAIT timer could remove SBI transaction
                 * before receiving SBI message */
                ogs_error("SBI transaction has already been removed [%d]",
                        sbi_xact_id);
                break;
            }

            mbs_sess = smf_mbs_sess_find_by_id(sbi_xact->sbi_object_id);
            {
                int pcf_state = sbi_xact->state;

                ogs_sbi_xact_remove(sbi_xact);

                if (!mbs_sess) {
                    ogs_error("MBS Session has already been removed");
                    break;
                }
                smf_mbs_pcf_handle_response(mbs_sess, pcf_state, &sbi_message);
            }
            break;

        case OpenAPI_service_name_namf_evts:
            sbi_xact_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
            ogs_assert(sbi_xact_id >= OGS_MIN_POOL_ID &&
                    sbi_xact_id <= OGS_MAX_POOL_ID);

            sbi_xact = ogs_sbi_xact_find_by_id(sbi_xact_id);
            if (!sbi_xact) {
                /* CLIENT_WAIT timer could remove SBI transaction
                 * before receiving SBI message */
                ogs_error("SBI transaction has already been removed [%d]",
                        sbi_xact_id);
                break;
            }

            sbi_object_id = sbi_xact->sbi_object_id;
            state = sbi_xact->state;

            ogs_sbi_xact_remove(sbi_xact);

            /* the answer to the Create of an Area Of Interest subscription; the PDU session may be gone, and then the
             * subscription the AMF created is ended */
            smf_mbs_aoi_handle_response(smf_sess_find_by_id(sbi_object_id), state, &sbi_message);
            break;

        case OpenAPI_service_name_namf_mt:
            sbi_xact_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
            ogs_assert(sbi_xact_id >= OGS_MIN_POOL_ID &&
                    sbi_xact_id <= OGS_MAX_POOL_ID);

            sbi_xact = ogs_sbi_xact_find_by_id(sbi_xact_id);
            if (!sbi_xact) {
                /* CLIENT_WAIT timer could remove SBI transaction
                 * before receiving SBI message */
                ogs_error("SBI transaction has already been removed [%d]",
                        sbi_xact_id);
                break;
            }

            mbs_sess = smf_mbs_sess_find_by_id(sbi_xact->sbi_object_id);

            ogs_sbi_xact_remove(sbi_xact);

            if (!mbs_sess) {
                ogs_error("MBS Session has already been removed");
                break;
            }

            SWITCH(sbi_message.h.resource.component[1])
            CASE(OGS_SBI_RESOURCE_NAME_ENABLE_GROUP_REACHABILITY)
                smf_namf_mt_handle_enable_group_reachability_response(
                        mbs_sess, &sbi_message);
                break;

            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        sbi_message.h.resource.component[1]);
                ogs_assert_if_reached();
            END
            break;

        case OpenAPI_service_name_nmbsmf_mbssession:
            /* the answer of the MB-SMF to the ContextStatusSubscribe request of the SMF (the consumer of the context of a
             * multicast MBS session) */
            sbi_xact_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
            ogs_assert(sbi_xact_id >= OGS_MIN_POOL_ID &&
                    sbi_xact_id <= OGS_MAX_POOL_ID);

            sbi_xact = ogs_sbi_xact_find_by_id(sbi_xact_id);
            if (!sbi_xact) {
                /* CLIENT_WAIT timer could remove SBI transaction
                 * before receiving SBI message */
                ogs_error("SBI transaction has already been removed [%d]",
                        sbi_xact_id);
                /* a subscription that was made in the meantime is ended */
                smf_mbs_ctx_cons_xact_answered(NULL, &sbi_message);
                break;
            }

            smf_mbs_ctx_cons_xact_answered(sbi_xact, &sbi_message);
            ogs_sbi_xact_remove(sbi_xact);
            break;

        case OpenAPI_service_name_namf_mbs_comm:
            sbi_xact_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
            ogs_assert(sbi_xact_id >= OGS_MIN_POOL_ID &&
                    sbi_xact_id <= OGS_MAX_POOL_ID);

            sbi_xact = ogs_sbi_xact_find_by_id(sbi_xact_id);
            if (!sbi_xact) {
                /* CLIENT_WAIT timer could remove SBI transaction
                 * before receiving SBI message */
                ogs_error("SBI transaction has already been removed [%d]",
                        sbi_xact_id);
                break;
            }

            mbs_sess = smf_mbs_sess_find_by_id(sbi_xact->sbi_object_id);

            ogs_sbi_xact_remove(sbi_xact);

            if (!mbs_sess) {
                ogs_error("MBS Session has already been removed");
                break;
            }

            SWITCH(sbi_message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_N2_MESSAGES)
                smf_namf_handle_mbs_multicast_n2_message_transfer_response(mbs_sess, &sbi_message);
                break;

            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        sbi_message.h.resource.component[0]);
                ogs_assert_if_reached();
            END
            break;

        default:
            ogs_error("Invalid service name [%s]", sbi_message.h.service.name);
            ogs_assert_if_reached();
        }

        ogs_sbi_message_free(&sbi_message);
        ogs_sbi_response_free(sbi_response);
        break;

    case OGS_EVENT_SBI_TIMER:
        ogs_assert(e);

        switch(e->h.timer_id) {
        case OGS_TIMER_NF_INSTANCE_REGISTRATION_INTERVAL:
        case OGS_TIMER_NF_INSTANCE_HEARTBEAT_INTERVAL:
        case OGS_TIMER_NF_INSTANCE_NO_HEARTBEAT:
        case OGS_TIMER_NF_INSTANCE_VALIDITY:
            nf_instance = e->h.sbi.data;
            ogs_assert(nf_instance);
            ogs_assert(OGS_FSM_STATE(&nf_instance->sm));

            ogs_sbi_self()->nf_instance->load = smf_instance_get_load();
            /* the MB-SMF is in the same process: the same load */
            if (nf_instance->registrant)
                nf_instance->registrant->load =
                    ogs_sbi_self()->nf_instance->load;

            ogs_fsm_dispatch(&nf_instance->sm, e);
            if (OGS_FSM_CHECK(&nf_instance->sm, ogs_sbi_nf_state_exception))
                ogs_error("[%s:%s] State machine exception [%d]",
                        OpenAPI_nf_type_ToString(nf_instance->nf_type),
                        nf_instance->id, e->h.timer_id);
            break;

        case OGS_TIMER_SUBSCRIPTION_VALIDITY:
            subscription_data = e->h.sbi.data;
            ogs_assert(subscription_data);

            ogs_error("[%s] Subscription validity expired",
                    subscription_data->id ?
                        subscription_data->id : "Unknown");

            /*
             * Helper strdup-s the fields we need, removes the old
             * subscription so the pool slot is freed, then resubscribes.
             */
            (void)ogs_nnrf_nfm_send_nf_status_subscribe_renew(
                    subscription_data);
            break;

        case OGS_TIMER_SUBSCRIPTION_PATCH:
            subscription_data = e->h.sbi.data;
            ogs_assert(subscription_data);

            if (ogs_nnrf_nfm_send_nf_status_update(subscription_data) != true)
                ogs_error("[%s] NF status subscription update failed",
                        subscription_data->id ?
                            subscription_data->id : "Unknown");

            ogs_info("[%s] Need to update Subscription",
                    subscription_data->id);
            break;

        case OGS_TIMER_SBI_CLIENT_WAIT:
            /*
             * ogs_pollset_poll() receives the time of the expiration
             * of next timer as an argument. If this timeout is
             * in very near future (1 millisecond), and if there are
             * multiple events that need to be processed by ogs_pollset_poll(),
             * these could take more than 1 millisecond for processing,
             * resulting in the timer already passed the expiration.
             *
             * In case that another NF is under heavy load and responds
             * to an SBI request with some delay of a few seconds,
             * it can happen that ogs_pollset_poll() adds SBI responses
             * to the event list for further processing,
             * then ogs_timer_mgr_expire() is called which will add
             * an additional event for timer expiration. When all events are
             * processed one-by-one, the SBI xact would get deleted twice
             * in a row, resulting in a crash.
             *
             * 1. ogs_pollset_poll()
             *    message was received and put into an event list,
             * 2. ogs_timer_mgr_expire()
             *    add an additional event for timer expiration
             * 3. message event is processed. (free SBI xact)
             * 4. timer expiration event is processed. (double-free SBI xact)
             *
             * To avoid double-free SBI xact,
             * we need to check ogs_sbi_xact_find_by_id()
             */
            sbi_xact_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
            ogs_assert(sbi_xact_id >= OGS_MIN_POOL_ID &&
                    sbi_xact_id <= OGS_MAX_POOL_ID);

            sbi_xact = ogs_sbi_xact_find_by_id(sbi_xact_id);
            if (!sbi_xact) {
                ogs_error("SBI transaction has already been removed [%d]",
                        sbi_xact_id);
                break;
            }

            if (sbi_xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
                sbi_xact->assoc_stream_id <= OGS_MAX_POOL_ID)
                stream = ogs_sbi_stream_find_by_id(sbi_xact->assoc_stream_id);
            /* Here, we should not use ogs_assert(stream)
             * since 'namf-comm' service has no an associated stream. */

            if (sbi_xact->service_name == OpenAPI_service_name_namf_mbs_bc) {
                /* a request about a broadcast MBS session context that nothing answered */
                smf_mbs_sess_t *timed_out_sess = NULL;
                smf_mbs_amf_t *timed_out_amf = NULL;

                timed_out_sess = smf_mbs_sess_find_by_id(sbi_xact->sbi_object_id);
                if (timed_out_sess)
                    timed_out_amf = smf_mbs_sess_amf_find(timed_out_sess, (uint32_t)sbi_xact->state);

                ogs_sbi_xact_remove(sbi_xact);

                ogs_error("Cannot receive SBI message");
                if (timed_out_sess)
                    smf_mbs_namf_request_timed_out(timed_out_sess, timed_out_amf);
                break;
            }

            if (sbi_xact->service_name == OpenAPI_service_name_namf_mbs_comm) {
                /* an N2MessageTransfer of a multicast MBS session that nothing answered */
                ogs_sbi_xact_remove(sbi_xact);
                ogs_error("Cannot receive SBI message: Namf_MBSCommunication N2MessageTransfer");
                break;
            }

            sbi_object = sbi_xact->sbi_object;
            ogs_assert(sbi_object);

            sbi_object_id = sbi_xact->sbi_object_id;
            ogs_assert(sbi_object_id >= OGS_MIN_POOL_ID &&
                    sbi_object_id <= OGS_MAX_POOL_ID);

            if (sbi_xact->service_name == OpenAPI_service_name_nudm_sdm &&
                sbi_xact->state == SMF_SDM_STATE_MBS_SUBSCRIBE) {
                /* A Nudm_SDM_Subscribe of the MBS subscription data that nothing answered: the UE may take another one. The
                 * UE is named by the request, the PDU session may be gone. */
                smf_ue_t *timed_out_ue = NULL;

                if (sbi_xact->request &&
                        sbi_xact->request->h.resource.component[0])
                    timed_out_ue = smf_ue_find_by_supi(
                            sbi_xact->request->h.resource.component[0]);
                if (timed_out_ue)
                    timed_out_ue->mbs_data_subscription.pending = false;

                ogs_sbi_xact_remove(sbi_xact);

                ogs_error("Cannot receive SBI message: Nudm_SDM_Subscribe of "
                        "the MBS subscription data");
                break;
            }

            ogs_sbi_xact_remove(sbi_xact);

            sess = smf_sess_find_by_id(sbi_object_id);
            if (!sess) {
                ogs_error("Session has already been removed");
                break;
            }
            smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
            ogs_assert(smf_ue);

            ogs_error("[%s:%d] Cannot receive SBI message",
                    smf_ue->supi, sess->psi);
            if (stream) {
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL,
                        "Cannot receive SBI message", smf_ue->supi, NULL));
            }
            break;

        default:
            ogs_error("Unknown timer[%s:%d]",
                    ogs_timer_get_name(e->h.timer_id), e->h.timer_id);
        }
        break;

    case SMF_EVT_5GSM_MESSAGE:
        pkbuf = e->pkbuf;
        ogs_assert(pkbuf);

        /* the bytes of the message as they came: the decoding pulls them, and a request that has to wait is handled again */
        nas_data = pkbuf->data;
        nas_len = pkbuf->len;

        if (ogs_nas_5gsm_decode(&nas_message, pkbuf) != OGS_OK) {
            ogs_error("ogs_nas_5gsm_decode() failed");
            ogs_pkbuf_free(pkbuf);
            return;
        }

        sess = smf_sess_find_by_id(e->sess_id);
        if (!sess) {
            ogs_error("Session has already been removed");
            ogs_pkbuf_free(pkbuf);
            break;
        }

        /* A join of a multicast MBS session of which the context is being got from another MB-SMF waits for it.
         * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
        if (e->h.sbi.data &&
                smf_mbs_ctx_cons_park_modification(sess, &nas_message,
                    OGS_POINTER_TO_UINT(e->h.sbi.data), nas_data, nas_len)) {
            ogs_pkbuf_free(pkbuf);
            break;
        }

        e->nas.message = &nas_message;
        ogs_fsm_dispatch(&sess->sm, e);

        ogs_pkbuf_free(pkbuf);
        break;

    case SMF_EVT_NGAP_MESSAGE:
        pkbuf = e->pkbuf;
        ogs_assert(pkbuf);
        ogs_assert(e->ngap.type);

        sess = smf_sess_find_by_id(e->sess_id);
        if (!sess) {
            ogs_error("Session has already been removed");
            ogs_pkbuf_free(pkbuf);
            break;
        }

        ogs_fsm_dispatch(&sess->sm, e);

        ogs_pkbuf_free(pkbuf);
        break;

    case SMF_EVT_SESSION_RELEASE:
        sess = smf_sess_find_by_id(e->sess_id);
        if (!sess) {
            ogs_error("Session has already been removed");
            break;
        }

        ogs_fsm_dispatch(&sess->sm, e);
        break;

    default:
        ogs_error("No handler for event %s", smf_event_get_name(e));
        break;
    }
}
