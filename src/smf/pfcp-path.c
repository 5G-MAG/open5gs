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

#include "sbi-path.h"
#include "pfcp-path.h"
#include "mbs-legs.h"
#include "mbs-restore.h"
#include "mbs-retained.h"
#include "n4mb-handler.h"
#include "mbs-chf.h"
#include "nmbsmf-handler.h"

/* Converts PFCP "Usage Report" "Report Trigger" bitmask to Gy "Reporting-Reason" AVP enum value.
 * PFCP: 3GPP TS 29.244 sec 8.2.41
 * Gy: 3GPP TS 32.299 sec 7.2.175 (OGS_DIAM_GY_REPORTING_REASON_*) */
uint32_t smf_pfcp_urr_usage_report_trigger2diam_gy_reporting_reason(ogs_pfcp_usage_report_trigger_t *rep_trigger)
{

    if (rep_trigger->termination_report ||
        rep_trigger->termination_by_up_function_report)
        return OGS_DIAM_GY_REPORTING_REASON_FINAL;

    if (rep_trigger->time_threshold ||
        rep_trigger->volume_threshold)
        return OGS_DIAM_GY_REPORTING_REASON_THRESHOLD;

    if (rep_trigger->time_quota ||
        rep_trigger->volume_quota ||
        rep_trigger->event_quota)
        return OGS_DIAM_GY_REPORTING_REASON_QUOTA_EXHAUSTED;

    if (rep_trigger->quota_validity_time)
        return OGS_DIAM_GY_REPORTING_REASON_VALIDITY_TIME;

    /* if (rep_trigger->immediate_report ||
        rep_trigger->dropped_dl_traffic_threshold ||
        rep_trigger->stop_of_traffic ||
        rep_trigger->start_of_traffic ||
        rep_trigger->quota_holding_time ||
        rep_trigger->periodic_reporting ||
        rep_trigger->event_threshold ||
        rep_trigger->mac_addresses_reporting ||
        rep_trigger->envelope_closure ||
        rep_trigger->monitoring_time ||
        rep_trigger->linked_usage_reporting ||
        rep_trigger->report_the_end_marker_reception ||
        rep_trigger->ip_multicast_join_leave
        ) */
    return OGS_DIAM_GY_REPORTING_REASON_UNUSED_QUOTA_TIMER;
}

static void pfcp_node_fsm_init(ogs_pfcp_node_t *node, bool try_to_associate)
{
    smf_event_t e;

    ogs_assert(node);

    memset(&e, 0, sizeof(e));
    e.pfcp_node = node;

    if (try_to_associate == true) {
        node->t_association = ogs_timer_add(ogs_app()->timer_mgr,
                smf_timer_pfcp_association, node);
        ogs_assert(node->t_association);
    }

    ogs_fsm_init(&node->sm, smf_pfcp_state_initial, smf_pfcp_state_final, &e);
}

static void pfcp_node_fsm_fini(ogs_pfcp_node_t *node)
{
    smf_event_t e;

    ogs_assert(node);

    memset(&e, 0, sizeof(e));
    e.pfcp_node = node;

    ogs_fsm_fini(&node->sm, &e);

    if (node->t_association)
        ogs_timer_delete(node->t_association);
}

static void pfcp_recv_cb(short when, ogs_socket_t fd, void *data)
{
    int rv;

    smf_event_t *e = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_sockaddr_t from;
    ogs_pfcp_node_t *node = NULL;
    ogs_pfcp_message_t *message = NULL;

    ogs_pfcp_status_e pfcp_status;;
    ogs_pfcp_node_id_t node_id;

    ogs_assert(fd != INVALID_SOCKET);

    pkbuf = ogs_pfcp_recvfrom(fd, &from);
    if (!pkbuf) {
        ogs_error("ogs_pfcp_recvfrom() failed");
        return;
    }

    e = smf_event_new(SMF_EVT_N4_MESSAGE);
    ogs_assert(e);

    /*
     * Issue #1911
     *
     * Because ogs_pfcp_message_t is over 80kb in size,
     * it can cause stack overflow.
     * To avoid this, the pfcp_message structure uses heap memory.
     */
    if ((message = ogs_pfcp_parse_msg(pkbuf)) == NULL) {
        ogs_error("ogs_pfcp_parse_msg() failed");
        ogs_pkbuf_free(pkbuf);
        ogs_event_free(e);
        return;
    }

    pfcp_status = ogs_pfcp_extract_node_id(message, &node_id);
    switch (pfcp_status) {
    case OGS_PFCP_STATUS_SUCCESS:
    case OGS_PFCP_STATUS_NODE_ID_NONE:
    case OGS_PFCP_STATUS_NODE_ID_OPTIONAL_ABSENT:
        ogs_debug("ogs_pfcp_extract_node_id() "
                "type [%d] pfcp_status [%d] node_id [%s] from %s",
                message->h.type, pfcp_status,
                pfcp_status == OGS_PFCP_STATUS_SUCCESS ?
                    ogs_pfcp_node_id_to_string_static(&node_id) :
                    "NULL",
                ogs_sockaddr_to_string_static(&from));
        break;

    case OGS_PFCP_ERROR_SEMANTIC_INCORRECT_MESSAGE:
    case OGS_PFCP_ERROR_NODE_ID_NOT_PRESENT:
    case OGS_PFCP_ERROR_NODE_ID_NOT_FOUND:
    case OGS_PFCP_ERROR_UNKNOWN_MESSAGE:
        ogs_error("ogs_pfcp_extract_node_id() failed "
                "type [%d] pfcp_status [%d] from %s",
                message->h.type, pfcp_status,
                ogs_sockaddr_to_string_static(&from));
        goto cleanup;

    default:
        ogs_error("Unexpected pfcp_status "
                "type [%d] pfcp_status [%d] from %s",
                message->h.type, pfcp_status,
                ogs_sockaddr_to_string_static(&from));
        goto cleanup;
    }

    node = ogs_pfcp_node_find(&ogs_pfcp_self()->pfcp_peer_list,
            pfcp_status == OGS_PFCP_STATUS_SUCCESS ? &node_id : NULL, &from);
    if (!node) {
        if (message->h.type == OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE ||
            message->h.type == OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE) {
            ogs_assert(pfcp_status == OGS_PFCP_STATUS_SUCCESS);
            node = ogs_pfcp_node_add(&ogs_pfcp_self()->pfcp_peer_list,
                    &node_id, &from);
            if (!node) {
                ogs_error("No memory: ogs_pfcp_node_add() failed");
                goto cleanup;
            }
            ogs_debug("Added PFCP-Node: addr_list %s",
                    ogs_sockaddr_to_string_static(node->addr_list));

            pfcp_node_fsm_init(node, false);

        } else {
            ogs_error("Cannot find PFCP-Node: type [%d] node_id %s from %s",
                    message->h.type,
                    pfcp_status == OGS_PFCP_STATUS_SUCCESS ?
                        ogs_pfcp_node_id_to_string_static(&node_id) :
                        "NULL",
                    ogs_sockaddr_to_string_static(&from));
            goto cleanup;
        }
    } else {
        ogs_debug("Found PFCP-Node: addr_list %s",
                ogs_sockaddr_to_string_static(node->addr_list));
        ogs_expect(OGS_OK == ogs_pfcp_node_merge(
                    node,
                    pfcp_status == OGS_PFCP_STATUS_SUCCESS ?  &node_id : NULL,
                    &from));
        ogs_debug("Merged PFCP-Node: addr_list %s",
                ogs_sockaddr_to_string_static(node->addr_list));
    }

    e->pfcp_node = node;
    e->pkbuf = pkbuf;
    e->pfcp_message = message;

    rv = ogs_queue_push(ogs_app()->queue, e);
    if (rv != OGS_OK) {
        ogs_error("ogs_queue_push() failed:%d", (int)rv);
        goto cleanup;
    }

    return;

cleanup:
    ogs_pkbuf_free(pkbuf);
    ogs_pfcp_message_free(message);
    ogs_event_free(e);
}

int smf_pfcp_open(void)
{
    ogs_socknode_t *node = NULL;
    ogs_sock_t *sock = NULL;

    /* PFCP Server */
    ogs_list_for_each(&ogs_pfcp_self()->pfcp_list, node) {
        sock = ogs_pfcp_server(node);
        if (!sock) return OGS_ERROR;

        node->poll = ogs_pollset_add(ogs_app()->pollset,
                OGS_POLLIN, sock->fd, pfcp_recv_cb, sock);
        ogs_assert(node->poll);
    }
    ogs_list_for_each(&ogs_pfcp_self()->pfcp_list6, node) {
        sock = ogs_pfcp_server(node);
        if (!sock) return OGS_ERROR;

        node->poll = ogs_pollset_add(ogs_app()->pollset,
                OGS_POLLIN, sock->fd, pfcp_recv_cb, sock);
        ogs_assert(node->poll);
    }

    OGS_SETUP_PFCP_SERVER;

    return OGS_OK;
}

void smf_pfcp_close(void)
{
    ogs_pfcp_node_t *pfcp_node = NULL;

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, pfcp_node)
        pfcp_node_fsm_fini(pfcp_node);

    ogs_freeaddrinfo(ogs_pfcp_self()->pfcp_advertise);
    ogs_freeaddrinfo(ogs_pfcp_self()->pfcp_advertise6);

    ogs_socknode_remove_all(&ogs_pfcp_self()->pfcp_list);
    ogs_socknode_remove_all(&ogs_pfcp_self()->pfcp_list6);
}

/* A PFCP peer added after the start (one discovered at the NRF) starts to associate as those of the configuration do. */
void smf_pfcp_peer_start(ogs_pfcp_node_t *node)
{
    pfcp_node_fsm_init(node, true);
}

static void sess_5gc_timeout(ogs_pfcp_xact_t *xact, void *data)
{
    ogs_pool_id_t sess_id = OGS_INVALID_POOL_ID;
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *sess = NULL;
    ogs_sbi_stream_t *stream = NULL;
    uint8_t type;
    int trigger;
    char *strerror = NULL;
    smf_event_t *e = NULL;
    int rv;

    ogs_assert(xact);
    ogs_assert(data);

    if (xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
            xact->assoc_stream_id <= OGS_MAX_POOL_ID)
        stream = ogs_sbi_stream_find_by_id(xact->assoc_stream_id);

    type = xact->seq[0].type;

    sess_id = OGS_POINTER_TO_UINT(data);
    ogs_assert(sess_id >= OGS_MIN_POOL_ID && sess_id <= OGS_MAX_POOL_ID);

    sess = smf_sess_find_by_id(sess_id);
    if (!sess) {
        ogs_error("Session has already been removed [%d]", type);
        return;
    }
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    switch (type) {
    case OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE:
        ogs_warn("No PFCP session establishment response");

        e = smf_event_new(SMF_EVT_N4_TIMER);
        ogs_assert(e);
        e->sess_id = sess->id;
        e->h.timer_id = SMF_TIMER_PFCP_NO_ESTABLISHMENT_RESPONSE;
        e->pfcp_node = sess->pfcp_node;

        rv = ogs_queue_push(ogs_app()->queue, e);
        if (rv != OGS_OK) {
            ogs_error("ogs_queue_push() failed:%d", (int)rv);
            ogs_event_free(e);
        }
        break;
    case OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE:
        strerror = ogs_msprintf("[%s:%d] No PFCP session modification response",
                smf_ue->supi, sess->psi);
        ogs_assert(strerror);

        ogs_error("%s", strerror);
        /* a usage query that is not answered is reported to the PCF as no usage (TS 29.512 V19.7.0 clause 4.2.4.10.1) */
        if (xact->modify_flags & OGS_PFCP_MODIFY_USAGE_MONITORING)
            smf_um_report_unanswered_queries(sess);
        if (stream) {
            smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, strerror, NULL);
        }
        ogs_free(strerror);
        break;
    case OGS_PFCP_SESSION_DELETION_REQUEST_TYPE:
        trigger = xact->delete_trigger;
        ogs_assert(trigger);

        strerror = ogs_msprintf("[%s:%d] No PFCP session deletion response[%d]",
                smf_ue->supi, sess->psi, trigger);
        ogs_assert(strerror);

        ogs_error("%s", strerror);

        if (trigger == OGS_PFCP_DELETE_TRIGGER_LOCAL_INITIATED ||
            trigger == OGS_PFCP_DELETE_TRIGGER_PCF_INITIATED) {

            /* Nothing */

        } else if (trigger == OGS_PFCP_DELETE_TRIGGER_UE_REQUESTED ||
                trigger == OGS_PFCP_DELETE_TRIGGER_AMF_UPDATE_SM_CONTEXT ||
                trigger == OGS_PFCP_DELETE_TRIGGER_AMF_RELEASE_SM_CONTEXT) {

            ogs_assert(stream);
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, strerror,
                    NULL, NULL));
        } else {
            ogs_fatal("Unknown trigger [%d]", trigger);
            ogs_assert_if_reached();
        }

        ogs_free(strerror);

        /* We mustn't remove sess here. Removing a session may delete PFCP xact
           timers and we must not delete any timers from within a timer
           callback. Instead, we shall emit a new event to trigger session
           removal from pfcp-sm state machine. */
        e = smf_event_new(SMF_EVT_N4_TIMER);
        ogs_assert(e);
        e->sess_id = sess->id;
        e->h.timer_id = SMF_TIMER_PFCP_NO_DELETION_RESPONSE;
        e->pfcp_node = sess->pfcp_node;

        rv = ogs_queue_push(ogs_app()->queue, e);
        if (rv != OGS_OK) {
            ogs_error("ogs_queue_push() failed:%d", (int)rv);
            ogs_event_free(e);
        }
        break;
    default:
        ogs_error("Not implemented [type:%d]", type);
        break;
    }
}

static void qos_flow_5gc_timeout(ogs_pfcp_xact_t *xact, void *data)
{
    ogs_pool_id_t qos_flow_id = OGS_INVALID_POOL_ID;
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *sess = NULL;
    smf_bearer_t *qos_flow = NULL;
    ogs_sbi_stream_t *stream = NULL;
    char *strerror = NULL;
    uint8_t type;

    ogs_assert(xact);
    ogs_assert(data);

    if (xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
            xact->assoc_stream_id <= OGS_MAX_POOL_ID)
        stream = ogs_sbi_stream_find_by_id(xact->assoc_stream_id);

    type = xact->seq[0].type;

    qos_flow_id = OGS_POINTER_TO_UINT(data);
    ogs_assert(qos_flow_id >= OGS_MIN_POOL_ID &&
            qos_flow_id <= OGS_MAX_POOL_ID);

    qos_flow = smf_qos_flow_find_by_id(qos_flow_id);
    if (!qos_flow) {
        ogs_error("QoS Flow has already been removed [%d]", type);
        return;
    }
    sess = smf_sess_find_by_id(qos_flow->sess_id);
    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    switch (type) {
    case OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE:
        strerror = ogs_msprintf("[%s:%d] No PFCP session modification response",
                smf_ue->supi, sess->psi);
        ogs_assert(strerror);

        ogs_error("%s", strerror);
        if (stream) {
            smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, strerror, NULL);
        }
        ogs_free(strerror);
        break;
    default:
        ogs_error("Not implemented [type:%d]", type);
        break;
    }
}

static void sess_epc_timeout(ogs_pfcp_xact_t *xact, void *data)
{
    smf_sess_t *sess = NULL;
    ogs_pool_id_t sess_id = OGS_INVALID_POOL_ID;
    uint8_t type;

    ogs_assert(xact);
    type = xact->seq[0].type;

    ogs_assert(data);
    sess_id = OGS_POINTER_TO_UINT(data);
    ogs_assert(sess_id >= OGS_MIN_POOL_ID && sess_id <= OGS_MAX_POOL_ID);

    sess = smf_sess_find_by_id(sess_id);
    if (!sess) {
        ogs_error("Session has already been removed [%d]", type);
        return;
    }

    switch (type) {
    case OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE:
        ogs_warn("No PFCP session establishment response");
        break;
    case OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE:
        ogs_error("No PFCP session modification response");
        break;
    case OGS_PFCP_SESSION_DELETION_REQUEST_TYPE:
        ogs_error("No PFCP session deletion response");
        break;
    default:
        ogs_error("Not implemented [type:%d]", type);
        break;
    }
}

static void bearer_epc_timeout(ogs_pfcp_xact_t *xact, void *data)
{
    smf_bearer_t *bearer = NULL;
    ogs_pool_id_t bearer_id = OGS_INVALID_POOL_ID;
    uint8_t type;

    ogs_assert(xact);
    type = xact->seq[0].type;

    ogs_assert(data);
    bearer_id = OGS_POINTER_TO_UINT(data);
    ogs_assert(bearer_id >= OGS_MIN_POOL_ID && bearer_id <= OGS_MAX_POOL_ID);

    bearer = smf_bearer_find_by_id(bearer_id);
    if (!bearer) {
        ogs_error("Bearer has already been removed [%d]", type);
        return;
    }

    switch (type) {
    case OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE:
        ogs_error("No PFCP session modification response");
        break;
    default:
        ogs_error("Not implemented [type:%d]", type);
        break;
    }
}

int smf_pfcp_send_modify_list(
        smf_sess_t *sess,
        ogs_pkbuf_t *(*modify_list)(
            uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact),
        ogs_pfcp_xact_t *xact, ogs_time_t duration)
{
    int rv;
    ogs_pkbuf_t *n4buf = NULL;
    ogs_pfcp_header_t h;

    ogs_assert(sess);
    ogs_assert(xact);

    xact->local_seid = sess->smf_n4_seid;

    memset(&h, 0, sizeof(ogs_pfcp_header_t));
    h.type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
    h.seid = sess->upf_n4_seid;

    n4buf = (*modify_list)(h.type, sess, xact);
    if (!n4buf) {
        ogs_error("modify_list() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_update_tx(xact, &h, n4buf);
    if (rv != OGS_OK) {
        ogs_error("ogs_pfcp_xact_update_tx() failed");
        return OGS_ERROR;
    }

    if (duration) {
        ogs_pfcp_xact_delayed_commit(xact, duration);

        return OGS_OK;
    } else {
        rv = ogs_pfcp_xact_commit(xact);
        ogs_expect(rv == OGS_OK);

        return rv;
    }
}

int smf_5gc_pfcp_send_session_establishment_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, uint64_t flags)
{
    int rv;
    ogs_pkbuf_t *n4buf = NULL;
    ogs_pfcp_header_t h;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(sess);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_5gc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    if (stream) {
        xact->assoc_stream_id = ogs_sbi_id_from_stream(stream);
        ogs_assert(xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
                xact->assoc_stream_id <= OGS_MAX_POOL_ID);
    }

    xact->local_seid = sess->smf_n4_seid;
    xact->create_flags = flags;

    memset(&h, 0, sizeof(ogs_pfcp_header_t));
    h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;

/*
 * 7.2.2.4.2 Conditions for Sending SEID=0 in PFCP Header
 *
 * If a peer's SEID is not available, the SEID field shall still be present
 * in the header and its value shall be set to "0" in the following messages:
 *
 * - PFCP Session Establishment Request message on Sxa/Sxb/Sxc/N4;
 *
 * - If a node receives a message for which it has no session, i.e.
 *   if SEID in the PFCP header is not known, it shall respond
 *   with "Session context not found" cause in the corresponding
 *   response message to the sender, the SEID used in the PFCP header
 *   in the response message shall be then set to "0";
 *
 * - If a node receives a request message containing protocol error,
 *   e.g. Mandatory IE missing, which requires the receiver
 *   to reject the message as specified in clause 7.6, it shall reject
 *   the request message. For the response message, the node should look up
 *   the remote peer's SEID and accordingly set SEID in the PFCP header
 *   and the message cause code. As an implementation option,
 *   the node may not look up the remote peer's SEID and
 *   set the PFCP header SEID to "0" in the response message.
 *   However in this case, the cause value shall not be set
 *   to "Session not found".
 *
 * - When the UP function sends PFCP Session Report Request message
 *   over N4 towards another SMF or another PFCP entity in the SMF
 *   as specified in clause 5.22.2 and clause 5.22.3.
 */
    h.seid = sess->upf_n4_seid;

    n4buf = smf_n4_build_session_establishment_request(h.type, sess, xact);
    if (!n4buf) {
        ogs_error("smf_n4_build_session_establishment_request() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_update_tx(xact, &h, n4buf);
    if (rv != OGS_OK) {
        ogs_error("ogs_pfcp_xact_update_tx() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_commit(xact);
    ogs_expect(rv == OGS_OK);

    return rv;
}

int smf_5gc_pfcp_send_all_pdr_modification_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        uint64_t flags, int trigger, ogs_time_t duration)
{
    int rv;
    ogs_pfcp_xact_t *xact = NULL;
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_assert(sess);
    if ((flags & OGS_PFCP_MODIFY_ERROR_INDICATION) == 0)
        ogs_assert(stream);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_5gc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    if (stream) {
        xact->assoc_stream_id = ogs_sbi_id_from_stream(stream);
        ogs_assert(xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
                xact->assoc_stream_id <= OGS_MAX_POOL_ID);
    }

    xact->local_seid = sess->smf_n4_seid;
    xact->modify_flags = flags | OGS_PFCP_MODIFY_SESSION;
    xact->delete_trigger = trigger;

    ogs_list_init(&sess->pdr_to_modify_list);
    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
        /* The DL PDRs of an MBS session's data share the FAR of the N3 tunnel, which the PDRs of the QoS flows update */
        if (pdr->mbs.presence)
            continue;
        ogs_list_add(&sess->pdr_to_modify_list, &pdr->to_modify_node);
    }

    rv = smf_pfcp_send_modify_list(
            sess, smf_n4_build_pdr_to_modify_list, xact, duration);
    ogs_expect(rv == OGS_OK);

    return rv;
}

int smf_5gc_pfcp_send_qos_flow_list_modification_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        uint64_t flags, ogs_time_t duration)
{
    int rv;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(sess);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_5gc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    if (stream) {
        xact->assoc_stream_id = ogs_sbi_id_from_stream(stream);
        ogs_assert(xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
                xact->assoc_stream_id <= OGS_MAX_POOL_ID);
    }

    xact->local_seid = sess->smf_n4_seid;
    xact->modify_flags = flags | OGS_PFCP_MODIFY_SESSION;

    /* what the answer is about: a decision that comes before it re-creates the session list */
    {
        smf_bearer_t *qos_flow = NULL;

        /* a list longer than a decision can make (OGS_MAX_NUM_OF_PCC_RULE) is not remembered: the answer then uses the session list as before */
        if (ogs_list_count(&sess->qos_flow_to_modify_list) <= OGS_ARRAY_SIZE(xact->qos_flow_id)) {
            ogs_list_for_each_entry(&sess->qos_flow_to_modify_list, qos_flow, to_modify_node)
                xact->qos_flow_id[xact->num_of_qos_flow_id++] = qos_flow->id;
        }
    }

    rv = smf_pfcp_send_modify_list(
            sess, smf_n4_build_qos_flow_to_modify_list, xact, duration);
    ogs_expect(rv == OGS_OK);

    return rv;
}

/*
 * Send what is pending for the usage monitoring control instances (create, update, query) in one Session Modification Request.
 * The answer carries the usage report of a Query URR.
 */
int smf_5gc_pfcp_send_usage_monitoring_request(smf_sess_t *sess)
{
    int rv;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(sess);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_5gc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->local_seid = sess->smf_n4_seid;
    xact->modify_flags = OGS_PFCP_MODIFY_USAGE_MONITORING;

    rv = smf_pfcp_send_modify_list(sess, smf_n4_build_usage_monitoring_request, xact, 0);
    ogs_expect(rv == OGS_OK);

    return rv;
}

/*
 * The new S-NSSAI of the PDU session goes to the UP function that was given the first one, in a Session Modification Request of its own.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.4.1.
 */
int smf_5gc_pfcp_send_s_nssai_update_request(smf_sess_t *sess)
{
    int rv;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(sess);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_5gc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->local_seid = sess->smf_n4_seid;
    xact->modify_flags = SMF_PFCP_MODIFY_S_NSSAI;

    rv = smf_pfcp_send_modify_list(sess, smf_n4_build_s_nssai_update_request, xact, 0);
    ogs_expect(rv == OGS_OK);

    return rv;
}

/*
 * The pause of the charging of the PDU session starts (SUMPC) or stops (RUMUC), as sess->charging_paused says now.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.4.1.
 */
int smf_5gc_pfcp_send_charging_pause_request(smf_sess_t *sess)
{
    int rv;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(sess);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_5gc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->local_seid = sess->smf_n4_seid;
    xact->modify_flags = SMF_PFCP_MODIFY_CHARGING_PAUSE;

    rv = smf_pfcp_send_modify_list(sess, smf_n4_build_charging_pause_request, xact, 0);
    ogs_expect(rv == OGS_OK);

    return rv;
}

/*
 * The Set Request of the SMF/CUC for the CN-TL, in a PFCP Session Modification Request of its own.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.26A.1.
 */
int smf_5gc_pfcp_send_tl_container_request(smf_sess_t *sess)
{
    int rv;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(sess);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_5gc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->local_seid = sess->smf_n4_seid;
    xact->modify_flags = SMF_PFCP_MODIFY_TL_CONTAINER;

    rv = smf_pfcp_send_modify_list(sess, smf_n4_build_tl_container_request, xact, 0);
    ogs_expect(rv == OGS_OK);

    return rv;
}

/*
 * The UMIC that the PCF gave goes to the UPF in a PFCP Session Modification Request of its own.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.26.3.1.
 */
int smf_5gc_pfcp_send_umic_request(smf_sess_t *sess)
{
    int rv;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(sess);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_5gc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->local_seid = sess->smf_n4_seid;
    xact->modify_flags = SMF_PFCP_MODIFY_UMIC;

    rv = smf_pfcp_send_modify_list(sess, smf_n4_build_umic_request, xact, 0);
    ogs_expect(rv == OGS_OK);

    return rv;
}

/* The Session Reporting Rule for the QoS monitoring of one flow goes to the UPF in a Session Modification Request of its own */
int smf_5gc_pfcp_send_qos_monitoring_request(smf_sess_t *sess, smf_bearer_t *qos_flow)
{
    int rv;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(sess);
    ogs_assert(qos_flow);

    /* TS 29.244 V19.6.0 clause 5.24.4.1: the SMF may request it when the UPF set the QFQM feature flag */
    if (!sess->pfcp_node->up_function_features.qfqm) {
        ogs_warn("The UPF does not support per QoS flow QoS monitoring (QFQM)");
        qos_flow->qos_mon.to_send = false;
        return OGS_OK;
    }

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_5gc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->local_seid = sess->smf_n4_seid;
    xact->modify_flags = OGS_PFCP_MODIFY_QOS_MONITORING;
    xact->data = OGS_UINT_TO_POINTER(qos_flow->id);

    rv = smf_pfcp_send_modify_list(sess, smf_n4_build_qos_monitoring_request, xact, 0);
    ogs_expect(rv == OGS_OK);

    return rv;
}

int smf_5gc_pfcp_send_l4s_request(smf_sess_t *sess, smf_bearer_t *qos_flow)
{
    int rv;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(sess);
    ogs_assert(qos_flow);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_5gc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->local_seid = sess->smf_n4_seid;
    xact->modify_flags = OGS_PFCP_MODIFY_L4S;
    xact->data = OGS_UINT_TO_POINTER(qos_flow->id);

    rv = smf_pfcp_send_modify_list(sess, smf_n4_build_l4s_request, xact, 0);
    ogs_expect(rv == OGS_OK);

    return rv;
}

static int send_mbs_request(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, uint64_t modify_flags,
        ogs_pkbuf_t *(*build)(uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact))
{
    int rv;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(sess);
    ogs_assert(mbs_sess);

    if (!sess->pfcp_node) {
        ogs_error("No PFCP node for the PFCP request that associates the PDU session with an MBS session");
        return OGS_ERROR;
    }

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_5gc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->local_seid = sess->smf_n4_seid;
    xact->modify_flags = modify_flags;
    xact->data = OGS_UINT_TO_POINTER(mbs_sess->id);

    rv = smf_pfcp_send_modify_list(sess, build, xact, 0);
    ogs_expect(rv == OGS_OK);

    return rv;
}

int smf_5gc_pfcp_send_mbs_association_request(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, bool associate)
{
    return send_mbs_request(sess, mbs_sess, associate ? OGS_PFCP_MODIFY_MBS_ASSOCIATE : OGS_PFCP_MODIFY_MBS_DISSOCIATE,
            smf_n4_build_mbs_association_request);
}

int smf_5gc_pfcp_send_mbs_suspension_request(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, bool resume)
{
    return send_mbs_request(sess, mbs_sess, resume ? OGS_PFCP_MODIFY_MBS_RESUME : OGS_PFCP_MODIFY_MBS_SUSPEND,
            smf_n4_build_mbs_suspension_request);
}

int smf_5gc_pfcp_send_mbs_transport_request(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    return send_mbs_request(sess, mbs_sess, OGS_PFCP_MODIFY_MBS_TRANSPORT, smf_n4_build_mbs_association_request);
}

/* The rules of the IPTV service of the session replace the ones the UPF has (clause 5.25 of TS 29.244 V19.6.0): one Session Modification Request */
int smf_5gc_pfcp_send_iptv_request(smf_sess_t *sess)
{
    int rv;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(sess);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_5gc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->local_seid = sess->smf_n4_seid;
    xact->modify_flags = OGS_PFCP_MODIFY_IPTV;

    rv = smf_pfcp_send_modify_list(sess, smf_n4_build_iptv_request, xact, 0);
    ogs_expect(rv == OGS_OK);

    return rv;
}

int smf_5gc_pfcp_send_one_qos_flow_modification_request(
        smf_bearer_t *qos_flow, ogs_sbi_stream_t *stream,
        uint64_t flags, ogs_time_t duration)
{
    int rv;
    ogs_pfcp_xact_t *xact = NULL;
    smf_sess_t *sess = NULL;

    ogs_assert(qos_flow);
    sess = smf_sess_find_by_id(qos_flow->sess_id);
    ogs_assert(sess);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, qos_flow_5gc_timeout,
            OGS_UINT_TO_POINTER(qos_flow->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    if (stream) {
        xact->assoc_stream_id = ogs_sbi_id_from_stream(stream);
        ogs_assert(xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
                xact->assoc_stream_id <= OGS_MAX_POOL_ID);
    }

    xact->local_seid = sess->smf_n4_seid;
    xact->modify_flags = flags;

    ogs_list_init(&sess->qos_flow_to_modify_list);
    ogs_list_add(&sess->qos_flow_to_modify_list, &qos_flow->to_modify_node);

    rv = smf_pfcp_send_modify_list(
            sess, smf_n4_build_qos_flow_to_modify_list, xact, duration);
    ogs_expect(rv == OGS_OK);

    return rv;
}

int smf_5gc_pfcp_send_session_deletion_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, int trigger)
{
    int rv;
    ogs_pkbuf_t *n4buf = NULL;
    ogs_pfcp_header_t h;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(sess);
    ogs_assert(trigger);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_5gc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    if (stream) {
        xact->assoc_stream_id = ogs_sbi_id_from_stream(stream);
        ogs_assert(xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
                xact->assoc_stream_id <= OGS_MAX_POOL_ID);
    }

    xact->delete_trigger = trigger;
    xact->local_seid = sess->smf_n4_seid;

    memset(&h, 0, sizeof(ogs_pfcp_header_t));
    h.type = OGS_PFCP_SESSION_DELETION_REQUEST_TYPE;
    h.seid = sess->upf_n4_seid;

    n4buf = smf_n4_build_session_deletion_request(h.type, sess);
    if (!n4buf) {
        ogs_error("smf_n4_build_session_deletion_request() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_update_tx(xact, &h, n4buf);
    if (rv != OGS_OK) {
        ogs_error("ogs_pfcp_xact_update_tx() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_commit(xact);
    ogs_expect(rv == OGS_OK);

    return rv;
}

int smf_epc_pfcp_send_session_establishment_request(
        smf_sess_t *sess, ogs_pool_id_t gtp_xact_id, uint64_t flags)
{
    int rv;
    ogs_pkbuf_t *n4buf = NULL;
    ogs_pfcp_header_t h;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(sess);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_epc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->epc = true; /* EPC PFCP transaction */
    xact->assoc_xact_id = gtp_xact_id;
    xact->local_seid = sess->smf_n4_seid;
    xact->create_flags = flags;

    memset(&h, 0, sizeof(ogs_pfcp_header_t));
    h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;

/*
 * 7.2.2.4.2 Conditions for Sending SEID=0 in PFCP Header
 *
 * If a peer's SEID is not available, the SEID field shall still be present
 * in the header and its value shall be set to "0" in the following messages:
 *
 * - PFCP Session Establishment Request message on Sxa/Sxb/Sxc/N4;
 *
 * - If a node receives a message for which it has no session, i.e.
 *   if SEID in the PFCP header is not known, it shall respond
 *   with "Session context not found" cause in the corresponding
 *   response message to the sender, the SEID used in the PFCP header
 *   in the response message shall be then set to "0";
 *
 * - If a node receives a request message containing protocol error,
 *   e.g. Mandatory IE missing, which requires the receiver
 *   to reject the message as specified in clause 7.6, it shall reject
 *   the request message. For the response message, the node should look up
 *   the remote peer's SEID and accordingly set SEID in the PFCP header
 *   and the message cause code. As an implementation option,
 *   the node may not look up the remote peer's SEID and
 *   set the PFCP header SEID to "0" in the response message.
 *   However in this case, the cause value shall not be set
 *   to "Session not found".
 *
 * - When the UP function sends PFCP Session Report Request message
 *   over N4 towards another SMF or another PFCP entity in the SMF
 *   as specified in clause 5.22.2 and clause 5.22.3.
 */
    h.seid = sess->upf_n4_seid;

    n4buf = smf_n4_build_session_establishment_request(h.type, sess, xact);
    if (!n4buf) {
        ogs_error("smf_n4_build_session_establishment_request() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_update_tx(xact, &h, n4buf);
    if (rv != OGS_OK) {
        ogs_error("ogs_pfcp_xact_update_tx() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_commit(xact);
    ogs_expect(rv == OGS_OK);

    return rv;
}

int smf_epc_pfcp_send_all_pdr_modification_request(
        smf_sess_t *sess, ogs_pool_id_t gtp_xact_id, ogs_pkbuf_t *gtpbuf,
        uint64_t flags, uint8_t gtp_pti, uint8_t gtp_cause)
{
    int rv;
    ogs_pfcp_xact_t *xact = NULL;
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_assert(sess);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_epc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->epc = true; /* EPC PFCP transaction */
    xact->assoc_xact_id = gtp_xact_id;
    xact->local_seid = sess->smf_n4_seid;
    xact->modify_flags = flags | OGS_PFCP_MODIFY_SESSION;

    xact->gtp_pti = gtp_pti;
    xact->gtp_cause = gtp_cause;
    if (gtpbuf) {
        xact->gtpbuf = ogs_pkbuf_copy(gtpbuf);
        if (!xact->gtpbuf) {
            ogs_error("ogs_pkbuf_copy() failed");
            return OGS_ERROR;
        }
    }

    ogs_list_init(&sess->pdr_to_modify_list);
    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
        /* The DL PDRs of an MBS session's data share the FAR of the N3 tunnel, which the PDRs of the QoS flows update */
        if (pdr->mbs.presence)
            continue;
        ogs_list_add(&sess->pdr_to_modify_list, &pdr->to_modify_node);
    }

    rv = smf_pfcp_send_modify_list(
            sess, smf_n4_build_pdr_to_modify_list, xact, 0);
    ogs_expect(rv == OGS_OK);

    return rv;
}

int smf_epc_pfcp_send_one_bearer_modification_request(
        smf_bearer_t *bearer, ogs_pool_id_t gtp_xact_id,
        uint64_t flags, uint8_t gtp_pti, uint8_t gtp_cause)
{
    int rv;
    ogs_pfcp_xact_t *xact = NULL;
    smf_sess_t *sess = NULL;

    ogs_assert(bearer);
    sess = smf_sess_find_by_id(bearer->sess_id);
    ogs_assert(sess);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, bearer_epc_timeout,
            OGS_UINT_TO_POINTER(bearer->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->epc = true; /* EPC PFCP transaction */
    xact->assoc_xact_id = gtp_xact_id;
    xact->local_seid = sess->smf_n4_seid;
    xact->modify_flags = flags;

    xact->gtp_pti = gtp_pti;
    xact->gtp_cause = gtp_cause;

    ogs_list_init(&sess->qos_flow_to_modify_list);
    ogs_list_add(&sess->qos_flow_to_modify_list, &bearer->to_modify_node);

    rv = smf_pfcp_send_modify_list(
            sess, smf_n4_build_qos_flow_to_modify_list, xact, 0);
    ogs_expect(rv == OGS_OK);

    return rv;
}

int smf_epc_pfcp_send_session_deletion_request(
        smf_sess_t *sess, ogs_pool_id_t gtp_xact_id)
{
    int rv;
    ogs_pkbuf_t *n4buf = NULL;
    ogs_pfcp_header_t h;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(sess);

    xact = ogs_pfcp_xact_local_create(
            sess->pfcp_node, sess_epc_timeout, OGS_UINT_TO_POINTER(sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->epc = true; /* EPC PFCP transaction */

    /*
     * << 'gtp_xact' is NOT NULL >>
     *
     * 1. MME sends Delete Session Request to SGW/SMF.
     * 2. SMF sends Delete Session Response to SGW/MME.
     *
     *
     * << 'gtp_xact' should be NULL >>
     *
     * 1. SMF sends Delete Bearer Request(DEFAULT BEARER) to SGW/MME.
     * 2. MME sends Delete Bearer Response to SGW/SMF.
     *
     * OR
     *
     * 1. SMF sends Delete Bearer Request(DEFAULT BEARER) to ePDG.
     * 2. ePDG sends Delete Bearer Response(DEFAULT BEARER) to SMF.
     *
     * Note that the following messages are not processed here.
     * - Bearer Resource Command
     * - Delete Bearer Request/Response with DEDICATED BEARER.
     */
    xact->assoc_xact_id = gtp_xact_id;
    xact->local_seid = sess->smf_n4_seid;

    memset(&h, 0, sizeof(ogs_pfcp_header_t));
    h.type = OGS_PFCP_SESSION_DELETION_REQUEST_TYPE;
    h.seid = sess->upf_n4_seid;

    n4buf = smf_n4_build_session_deletion_request(h.type, sess);
    if (!n4buf) {
        ogs_error("smf_n4_build_session_deletion_request() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_update_tx(xact, &h, n4buf);
    if (rv != OGS_OK) {
        ogs_error("ogs_pfcp_xact_update_tx() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_commit(xact);
    ogs_expect(rv == OGS_OK);

    return rv;
}

int smf_epc_pfcp_send_deactivation(smf_sess_t *sess, uint8_t gtp_cause)
{
    int rv;
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *eutran_sess = NULL, *wlan_sess = NULL;

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    switch (gtp_cause) {
    case OGS_GTP2_CAUSE_ACCESS_CHANGED_FROM_NON_3GPP_TO_3GPP:
        /* Handover from Non-3GPP to 3GPP */
        wlan_sess = smf_sess_find_by_apn(
                smf_ue, sess->session.name, OGS_GTP2_RAT_TYPE_WLAN);
        if (!wlan_sess) {
            ogs_error("smf_sess_find_by_apn() failed");
            return OGS_ERROR;
        }
        if (ogs_list_first(&wlan_sess->bearer_list) == NULL) {
            ogs_error("No Bearer List in WLAN Session");
            return OGS_ERROR;
        }

        /* Deactivate WLAN Session */
        rv = smf_epc_pfcp_send_all_pdr_modification_request(
                wlan_sess, OGS_INVALID_POOL_ID, NULL,
                OGS_PFCP_MODIFY_DL_ONLY|OGS_PFCP_MODIFY_DEACTIVATE,
                OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED,
                OGS_GTP2_CAUSE_ACCESS_CHANGED_FROM_NON_3GPP_TO_3GPP);
        if (rv != OGS_OK) {
            ogs_error("smf_epc_pfcp_send_all_pdr_modification_requestO() "
                    "failed");
            return OGS_ERROR;
        }
        break;

    case OGS_GTP2_CAUSE_RAT_CHANGED_FROM_3GPP_TO_NON_3GPP:
        /* Handover from 3GPP to Non-3GPP */
        eutran_sess = smf_sess_find_by_apn(
                smf_ue, sess->session.name, OGS_GTP2_RAT_TYPE_EUTRAN);
        if (eutran_sess) {
            if (ogs_list_first(&eutran_sess->bearer_list) == NULL) {
                ogs_error("No Bearer List in E-URAN Session");
                return OGS_ERROR;
            }

            /* Deactivate EUTRAN Session */
            rv = smf_epc_pfcp_send_all_pdr_modification_request(
                    eutran_sess, OGS_INVALID_POOL_ID, NULL,
                    OGS_PFCP_MODIFY_DL_ONLY|OGS_PFCP_MODIFY_DEACTIVATE,
                    OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED,
                    OGS_GTP2_CAUSE_RAT_CHANGED_FROM_3GPP_TO_NON_3GPP);
            if (rv != OGS_OK) {
                ogs_error("smf_epc_pfcp_send_all_pdr_modification_request() "
                        "failed");
                return OGS_ERROR;
            }
        }
        break;

    default:
        ogs_fatal("Invalid GTP-Cause[%d]", gtp_cause);
        ogs_assert_if_reached();
    }

    return OGS_OK;
}

/* The SMF that takes the control of the PFCP session over answers with its CP F-SEID: its address and the SEID it assigned (the same one).
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.22.2. */
int smf_pfcp_send_session_report_response_takeover(
        ogs_pfcp_xact_t *xact, smf_sess_t *sess, uint8_t cause)
{
    int rv;
    ogs_pkbuf_t *sxabuf = NULL;
    ogs_pfcp_header_t h;

    memset(&h, 0, sizeof(ogs_pfcp_header_t));
    h.type = OGS_PFCP_SESSION_REPORT_RESPONSE_TYPE;
    h.seid = sess->upf_n4_seid;

    sxabuf = ogs_pfcp_build_session_report_response_takeover(h.type, cause, sess->smf_n4_seid);
    if (!sxabuf) {
        ogs_error("ogs_pfcp_build_session_report_response_takeover() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_update_tx(xact, &h, sxabuf);
    if (rv != OGS_OK) {
        ogs_error("ogs_pfcp_xact_update_tx() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_commit(xact);
    ogs_expect(rv == OGS_OK);

    return rv;
}

int smf_pfcp_send_session_report_response(
        ogs_pfcp_xact_t *xact, smf_sess_t *sess, uint8_t cause)
{
    int rv;
    ogs_pkbuf_t *sxabuf = NULL;
    ogs_pfcp_header_t h;

    memset(&h, 0, sizeof(ogs_pfcp_header_t));
    h.type = OGS_PFCP_SESSION_REPORT_RESPONSE_TYPE;
    h.seid = sess->upf_n4_seid;

    sxabuf = ogs_pfcp_build_session_report_response(h.type, cause);
    if (!sxabuf) {
        ogs_error("ogs_pfcp_build_session_report_response() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_update_tx(xact, &h, sxabuf);
    if (rv != OGS_OK) {
        ogs_error("ogs_pfcp_xact_update_tx() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_commit(xact);
    ogs_expect(rv == OGS_OK);

    return rv;
}

static void mbs_sess_5gc_timeout_in_scope(ogs_pfcp_xact_t *xact, void *data)
{
    ogs_pool_id_t mbs_sess_id = OGS_INVALID_POOL_ID;
    smf_mbs_sess_t *mbs_sess = NULL;
    ogs_sbi_stream_t *stream = NULL;
    uint8_t type;
    int trigger;
    char *strerror = NULL;
    smf_event_t *e = NULL;
    int rv;

    ogs_assert(xact);
    ogs_assert(data);

    if (xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
            xact->assoc_stream_id <= OGS_MAX_POOL_ID)
        stream = ogs_sbi_stream_find_by_id(xact->assoc_stream_id);

    type = xact->seq[0].type;

    mbs_sess_id = OGS_POINTER_TO_UINT(data);
    ogs_assert(mbs_sess_id >= OGS_MIN_POOL_ID && mbs_sess_id <= OGS_MAX_POOL_ID);

    mbs_sess = smf_mbs_sess_find_by_id(mbs_sess_id);
    if (!mbs_sess) {
        ogs_error("MBS Session has already been removed [%d]", type);
        return;
    }

    switch (type) {
    case OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE:
        ogs_warn("No PFCP N4mb session establishment response");

        /* the consumer of a Create gets an answer; a restoration is handled by the PFCP state machine */
        if (smf_n4mb_handle_session_establishment_failure(mbs_sess, stream))
            break;

        /* the event is the PFCP state machine's, which has the restoration of the session's own MB-UPF: the one of a leg, which is in
         * hand here, is lost with its MB-UPF as the other is */
        if (mbs_sess->leg && (mbs_sess->restoring || mbs_sess->relocating)) {
            smf_mbs_sess_restoration_response(mbs_sess, OGS_PFCP_CAUSE_REQUEST_REJECTED);
            break;
        }

        e = smf_event_new(SMF_EVT_N4_TIMER);
        ogs_assert(e);
        e->mbs_sess_id = mbs_sess->id;
        e->h.timer_id = SMF_TIMER_PFCP_NO_ESTABLISHMENT_RESPONSE;
        e->pfcp_node = mbs_sess->pfcp_node;

        rv = ogs_queue_push(ogs_app()->queue, e);
        if (rv != OGS_OK) {
            ogs_error("ogs_queue_push() failed:%d", (int)rv);
            ogs_event_free(e);
        }
        break;
    case OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE:
        // TODO (borieher): Add identifiers depending on TMGI or SSM as MBS Session ID
        strerror = ogs_msprintf("No PFCP N4mb session modification response");
        ogs_assert(strerror);

        ogs_error("%s", strerror);
        if (stream) {
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT,
                NULL, "Gateway Timeout", strerror, NULL);
        }
        ogs_free(strerror);
        /* a removal of QoS flows that the MB-UPF did not answer is retained for a new attempt */
        smf_mbs_retained_answered(mbs_sess, xact->xid, SMF_MBS_RETAINED_REFUSED);
        break;
    case OGS_PFCP_SESSION_DELETION_REQUEST_TYPE:
        // TODO (borieher): Add identifiers depending on TMGI or SSM as MBS Session ID
        trigger = xact->delete_trigger;
        ogs_assert(trigger);

        // TODO (borieher): Check if triggers make sense in the MBS context
        strerror = ogs_msprintf("No PFCP N4mb session deletion response [%d]",
                trigger);
        ogs_assert(strerror);

        ogs_error("%s", strerror);

        if (trigger == OGS_PFCP_DELETE_TRIGGER_LOCAL_INITIATED ||
            trigger == OGS_PFCP_DELETE_TRIGGER_PCF_INITIATED) {

            /* Nothing */

        } else if (trigger == OGS_PFCP_DELETE_TRIGGER_UE_REQUESTED ||
                trigger == OGS_PFCP_DELETE_TRIGGER_AMF_UPDATE_SM_CONTEXT ||
                trigger == OGS_PFCP_DELETE_TRIGGER_AMF_RELEASE_SM_CONTEXT) {

            ogs_assert(stream);
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT,
                    NULL, "Gateway Timeout", strerror, NULL));
        } else {
            ogs_fatal("Unknown trigger [%d]", trigger);
            ogs_assert_if_reached();
        }

        ogs_free(strerror);

        /* the MB-UPF served nothing of the MBS service area any more: its leg goes, the session goes on (unless it is released too: the
         * release waits for the answers of the MB-UPFs that are released with it) */
        if (smf_mbs_sess_leg_is_releasing(mbs_sess)) {
            smf_mbs_sess_leg_released(mbs_sess);
            if (!mbs_sess->release_triggered || !mbs_sess->del_pending)
                break;
        }

        /* the sessions at the other MB-UPFs of the session are to be deleted too */
        if (!smf_mbs_sess_del_answered(mbs_sess))
            break;

        // TODO (borieher): Check if it should be done here or no
        smf_nmbsmf_mbs_session_close(mbs_sess);
        break;
    default:
        ogs_error("Not implemented [type:%d]", type);
        break;
    }
}

/* A timeout of a request of the N4mb session of a leg is handled with the leg swapped in (xact->local_seid is its SEID) */
static void mbs_sess_5gc_timeout(ogs_pfcp_xact_t *xact, void *data)
{
    smf_mbs_leg_scope_t scope;
    smf_mbs_sess_t *mbs_sess = NULL;
    ogs_pool_id_t mbs_sess_id = OGS_POINTER_TO_UINT(data);

    ogs_assert(xact);

    if (mbs_sess_id >= OGS_MIN_POOL_ID && mbs_sess_id <= OGS_MAX_POOL_ID)
        mbs_sess = smf_mbs_sess_find_by_id(mbs_sess_id);
    if (mbs_sess)
        smf_mbs_leg_scope_begin(&scope, mbs_sess, xact->local_seid);

    mbs_sess_5gc_timeout_in_scope(xact, data);

    if (mbs_sess)
        smf_mbs_leg_scope_end(&scope);
}

/*
 * BUG FIX: this send function did not exist before -- mbs_sess_5gc_timeout() above already had a
 * complete OGS_PFCP_SESSION_DELETION_REQUEST_TYPE branch (including the smf_mbs_sess_release() call on
 * timeout), anticipating that a deletion request would eventually be sent, but nothing ever called it.
 * Mirrors smf_5gc_pfcp_n4mb_send_session_establishment_request() below and the non-MBS
 * smf_5gc_pfcp_send_session_deletion_request().
 */
static int n4mb_send_session_deletion_request(smf_mbs_sess_t *mbs_sess)
{
    int rv;
    ogs_pkbuf_t *n4mbbuf = NULL;
    ogs_pfcp_header_t h;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(mbs_sess);

    xact = ogs_pfcp_xact_local_create(
            mbs_sess->pfcp_node, mbs_sess_5gc_timeout, OGS_UINT_TO_POINTER(mbs_sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->delete_trigger = OGS_PFCP_DELETE_TRIGGER_LOCAL_INITIATED;
    xact->local_seid = mbs_sess->smf_n4mb_seid;

    memset(&h, 0, sizeof(ogs_pfcp_header_t));
    h.type = OGS_PFCP_SESSION_DELETION_REQUEST_TYPE;
    h.seid = mbs_sess->upf_n4mb_seid;

    n4mbbuf = smf_n4mb_build_session_deletion_request(h.type, mbs_sess);
    if (!n4mbbuf) {
        ogs_error("smf_n4mb_build_session_deletion_request() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_update_tx(xact, &h, n4mbbuf);
    if (rv != OGS_OK) {
        ogs_error("ogs_pfcp_xact_update_tx() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_commit(xact);
    ogs_expect(rv == OGS_OK);

    return rv;
}

/* The N4mb Session Modification Request of the change of the QoS flows of an MBS session (see
 * smf_n4mb_build_session_modification_request()). The answer is handled by
 * smf_n4mb_handle_session_modification_response(). */
static int n4mb_send_session_modification_request(
        smf_mbs_sess_t *mbs_sess, const smf_n4mb_modification_t *mod)
{
    int rv;
    ogs_pkbuf_t *n4mbbuf = NULL;
    ogs_pfcp_header_t h;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(mod);

    if (!mbs_sess->pfcp_node || !mbs_sess->upf_n4mb_seid) {
        ogs_error("The MBS session has no N4mb session at the MB-UPF to modify");
        return OGS_ERROR;
    }

    xact = ogs_pfcp_xact_local_create(
            mbs_sess->pfcp_node, mbs_sess_5gc_timeout, OGS_UINT_TO_POINTER(mbs_sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->local_seid = mbs_sess->smf_n4mb_seid;
    xact->modify_flags = mod->modify_flags;

    memset(&h, 0, sizeof(ogs_pfcp_header_t));
    h.type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
    h.seid = mbs_sess->upf_n4mb_seid;

    n4mbbuf = smf_n4mb_build_session_modification_request(mbs_sess, mod);
    if (!n4mbbuf) {
        ogs_error("smf_n4mb_build_session_modification_request() failed");
        ogs_pfcp_xact_delete(xact);
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_update_tx(xact, &h, n4mbbuf);
    if (rv != OGS_OK) {
        ogs_error("ogs_pfcp_xact_update_tx() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_commit(xact);
    ogs_expect(rv == OGS_OK);

    /* the removal of QoS flows that this request asks for is retained until the MB-UPF has done it */
    if (rv == OGS_OK && mod->flows)
        smf_mbs_retained_sent(mbs_sess, xact->xid, xact->local_seid, mod->flows);

    return rv;
}

static int n4mb_send_session_establishment_request(
        smf_mbs_sess_t *mbs_sess, uint64_t flags, ogs_sbi_stream_t *stream)
{
    int rv;
    ogs_pkbuf_t *n4mbbuf = NULL;
    ogs_pfcp_header_t h;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(mbs_sess);

    /*
     * BUG FIX: this used to pass the raw smf_mbs_sess_t* pointer directly as the timeout callback's
     * `data` argument. The shared callback mbs_sess_5gc_timeout() unconditionally treats `data` as a
     * boxed pool ID (OGS_POINTER_TO_UINT(data) then smf_mbs_sess_find_by_id()), matching every other
     * call site in this file (including smf_5gc_pfcp_n4mb_send_session_deletion_request() below). A
     * raw pointer here would either fail the pool-ID range ogs_assert() (abort) or, if the truncated
     * bits happened to fall in-range, misattribute the timeout to a completely unrelated MBS session.
     */
    xact = ogs_pfcp_xact_local_create(
            mbs_sess->pfcp_node, mbs_sess_5gc_timeout, OGS_UINT_TO_POINTER(mbs_sess->id));
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }

    xact->local_seid = mbs_sess->smf_n4mb_seid;
    xact->create_flags = flags;
    /* the restoration of a session after an MB-UPF restart has no consumer waiting for the answer */
    xact->assoc_stream_id = stream ? ogs_sbi_id_from_stream(stream) : OGS_INVALID_POOL_ID;

    memset(&h, 0, sizeof(ogs_pfcp_header_t));
    h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;

/*
 * 7.2.2.4.2 Conditions for Sending SEID=0 in PFCP Header
 * Check smf_5gc_pfcp_send_session_establishment_request()
 */
    h.seid = mbs_sess->upf_n4mb_seid;

    n4mbbuf = smf_n4mb_build_session_establishment_request(mbs_sess, xact);
    if (!n4mbbuf) {
        ogs_error("smf_n4mb_build_session_establishment_request() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_update_tx(xact, &h, n4mbbuf);
    if (rv != OGS_OK) {
        ogs_error("ogs_pfcp_xact_update_tx() failed");
        return OGS_ERROR;
    }

    rv = ogs_pfcp_xact_commit(xact);
    ogs_expect(rv == OGS_OK);

    return rv;
}

/*
 * The N4mb requests to the MB-UPFs of a session (mbs-legs.h): the session's own and each leg's.
 * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.6.
 */

int smf_5gc_pfcp_n4mb_send_session_establishment_request(
        smf_mbs_sess_t *mbs_sess, uint64_t flags, ogs_sbi_stream_t *stream)
{
    smf_mbs_leg_t *leg = NULL;
    int rv;

    ogs_assert(mbs_sess);

    /* the restoration of a session at an MB-UPF is the business of that MB-UPF alone */
    if (ogs_list_empty(&mbs_sess->leg_list) || mbs_sess->leg || mbs_sess->restoring || mbs_sess->relocating || !stream)
        return n4mb_send_session_establishment_request(mbs_sess, flags, stream);

    /* a Create of a session with MB-UPFs besides its own: every one is asked, and the consumer is answered when all have answered */
    smf_mbs_sess_est_begin(mbs_sess, stream);
    rv = n4mb_send_session_establishment_request(mbs_sess, flags, stream);
    if (rv != OGS_OK) {
        mbs_sess->est_pending = 0;
        mbs_sess->est_stream_id = OGS_INVALID_POOL_ID;
        return rv;
    }

    ogs_list_for_each(&mbs_sess->leg_list, leg) {
        ogs_sbi_stream_t *waiting = NULL;

        leg->ingress_tun_addr_req = mbs_sess->ingress_tun_addr_req;
        smf_mbs_sess_leg_enter(mbs_sess, leg);
        rv = n4mb_send_session_establishment_request(mbs_sess, flags, stream);
        smf_mbs_sess_leg_leave(mbs_sess);
        if (rv == OGS_OK)
            continue;

        /* no answer will come from this MB-UPF: the consumer is told, and the others are waited for */
        ogs_error("The N4mb Session Establishment Request to the MB-UPF of a leg of mbsSessionRef[%s] could not be sent",
                mbs_sess->mbs_session_ref);
        waiting = smf_mbs_sess_est_take_stream(mbs_sess);
        if (waiting)
            ogs_assert(true == ogs_sbi_server_send_error(waiting, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL,
                        "Unable to establish MBS session", "The request to an MB-UPF could not be sent", "SYSTEM_FAILURE"));
        smf_mbs_sess_est_failed(mbs_sess);
    }

    return OGS_OK;
}

int smf_5gc_pfcp_n4mb_send_leg_establishment_request(smf_mbs_sess_t *mbs_sess, smf_mbs_leg_t *leg)
{
    int rv;

    ogs_assert(mbs_sess);
    ogs_assert(leg);
    ogs_assert(!mbs_sess->leg);

    /* as the Create asks them: the ingress tunnel address that the session was given, if it asked for one */
    leg->ingress_tun_addr_req = mbs_sess->ingress_tun_addr_req;
    smf_mbs_sess_leg_enter(mbs_sess, leg);
    rv = n4mb_send_session_establishment_request(mbs_sess, 0, NULL);
    smf_mbs_sess_leg_leave(mbs_sess);
    return rv;
}

typedef struct n4mb_fan_s {
    const smf_n4mb_modification_t *mod;
    int rv;
    int sent;
    int waiting;
} n4mb_fan_t;

static void n4mb_modification_fn(smf_mbs_sess_t *mbs_sess, void *data)
{
    n4mb_fan_t *fan = data;
    int rv = n4mb_send_session_modification_request(mbs_sess, fan->mod);

    if (rv == OGS_OK)
        fan->sent++;
    else if (fan->rv == OGS_OK)
        fan->rv = rv;
}

int smf_5gc_pfcp_n4mb_send_session_modification_request(
        smf_mbs_sess_t *mbs_sess, const smf_n4mb_modification_t *mod)
{
    n4mb_fan_t fan;

    ogs_assert(mbs_sess);
    ogs_assert(mod);

    /* a change that is not of the whole session goes to the MB-UPF in hand: the takeover of a PFCP session, the N3mb DL tunnel of an
     * NG-RAN node, and what is sent while a leg is swapped in (the answer of its MB-UPF) */
    if (ogs_list_empty(&mbs_sess->leg_list) || mbs_sess->leg || mod->takeover || mod->tunnel)
        return n4mb_send_session_modification_request(mbs_sess, mod);

    /* the QoS flows and the Apply Action are the session's: every MB-UPF that holds it is given the change.
     * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.6. */
    memset(&fan, 0, sizeof(fan));
    fan.mod = mod;
    fan.rv = OGS_OK;
    smf_mbs_sess_n4mb_foreach(mbs_sess, true, n4mb_modification_fn, &fan);
    return fan.rv;
}

static void n4mb_deletion_fn(smf_mbs_sess_t *mbs_sess, void *data)
{
    n4mb_fan_t *fan = data;

    /* a leg whose MB-UPF serves nothing of the MBS service area any more has been asked to delete its PFCP session (or is when its restoration
     * is answered): the release of the session waits for that answer too */
    if (smf_mbs_sess_leg_is_releasing(mbs_sess)) {
        fan->waiting++;
        return;
    }
    /* the session of an MB-UPF that has not answered its establishment has no UP F-SEID: nothing to delete there, and a request with SEID 0
     * would be refused
     * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.6. */
    if (!mbs_sess->upf_n4mb_seid) {
        /* a PFCP session that is being restored there has its UP F-SEID with the answer: it is deleted then, and the release waits for it
         * (smf_mbs_sess_restoration_response()) */
        if (mbs_sess->restoring || mbs_sess->relocating)
            fan->waiting++;
        return;
    }
    if (n4mb_send_session_deletion_request(mbs_sess) == OGS_OK)
        fan->sent++;
    else
        fan->rv = OGS_ERROR;
}

int smf_5gc_pfcp_n4mb_send_session_deletion_request_in_hand(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    if (!mbs_sess->upf_n4mb_seid)
        return OGS_ERROR;
    return n4mb_send_session_deletion_request(mbs_sess);
}

int smf_5gc_pfcp_n4mb_send_leg_deletion_request(smf_mbs_sess_t *mbs_sess, smf_mbs_leg_t *leg)
{
    int rv;

    ogs_assert(mbs_sess);
    ogs_assert(leg);
    ogs_assert(!mbs_sess->leg);

    /* the session of an MB-UPF that has not answered its establishment has no UP F-SEID: nothing to delete there
     * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.6. */
    if (!leg->upf_n4mb_seid)
        return OGS_ERROR;
    smf_mbs_sess_leg_enter(mbs_sess, leg);
    rv = n4mb_send_session_deletion_request(mbs_sess);
    smf_mbs_sess_leg_leave(mbs_sess);
    return rv;
}

int smf_5gc_pfcp_n4mb_send_session_deletion_request(smf_mbs_sess_t *mbs_sess)
{
    n4mb_fan_t fan;

    ogs_assert(mbs_sess);

    /* the session of every MB-UPF that holds one is deleted, and the session is released when the last answer is in */
    memset(&fan, 0, sizeof(fan));
    fan.rv = OGS_OK;
    smf_mbs_sess_n4mb_foreach(mbs_sess, false, n4mb_deletion_fn, &fan);
    mbs_sess->del_pending = fan.sent + fan.waiting;
    return fan.sent + fan.waiting ? OGS_OK : OGS_ERROR;
}
