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

#include "context.h"
#include "event.h"
#include "timer.h"
#include "upf-sm.h"

#include "pfcp-path.h"
#include "n4-handler.h"
#include "n4mb-handler.h"
#include "path-management.h"
#include "smf-set.h"

typedef ogs_pfcp_tlv_pfcp_session_retention_information_within_pfcp_association_setup_request_t retention_t;

static void accept_association(ogs_pfcp_node_t *node, ogs_pfcp_xact_t *xact, ogs_pfcp_association_setup_request_t *req,
        bool associated);
static void learn_from_response(ogs_pfcp_node_t *node, const ogs_pfcp_association_setup_response_t *rsp);
static int delete_sessions(ogs_pfcp_node_t *node, const retention_t *retention);
static void node_timeout(ogs_pfcp_xact_t *xact, void *data);

void upf_pfcp_state_initial(ogs_fsm_t *s, upf_event_t *e)
{
    ogs_pfcp_node_t *node = NULL;

    ogs_assert(s);
    ogs_assert(e);

    upf_sm_debug(e);

    node = e->pfcp_node;
    ogs_assert(node);

    node->t_no_heartbeat = ogs_timer_add(ogs_app()->timer_mgr,
            upf_timer_no_heartbeat, node);
    ogs_assert(node->t_no_heartbeat);

    OGS_FSM_TRAN(s, &upf_pfcp_state_will_associate);
}

void upf_pfcp_state_final(ogs_fsm_t *s, upf_event_t *e)
{
    ogs_pfcp_node_t *node = NULL;
    ogs_assert(s);
    ogs_assert(e);

    upf_sm_debug(e);

    node = e->pfcp_node;
    ogs_assert(node);

    ogs_timer_delete(node->t_no_heartbeat);
}

void upf_pfcp_state_will_associate(ogs_fsm_t *s, upf_event_t *e)
{
    ogs_pfcp_node_t *node = NULL;
    ogs_pfcp_xact_t *xact = NULL;
    ogs_pfcp_message_t *message = NULL;
    ogs_assert(s);
    ogs_assert(e);

    upf_sm_debug(e);

    node = e->pfcp_node;
    ogs_assert(node);

    switch (e->id) {
    case OGS_FSM_ENTRY_SIG:
        if (node->t_association) {
            ogs_timer_start(node->t_association,
                ogs_local_conf()->time.message.pfcp.association_interval);

            if (!node->association_released)
                ogs_pfcp_up_send_association_setup_request(node, node_timeout);
        }
        node->association_released = false;
        break;

    case OGS_FSM_EXIT_SIG:
        if (node->t_association) {
            ogs_timer_stop(node->t_association);
        }
        break;

    case UPF_EVT_N4_TIMER:
        switch(e->timer_id) {
        case UPF_TIMER_ASSOCIATION:
            ogs_warn("Retry association with peer failed %s",
                    ogs_sockaddr_to_string_static(node->addr_list));

            ogs_assert(node->t_association);
            ogs_timer_start(node->t_association,
                ogs_local_conf()->time.message.pfcp.association_interval);

            ogs_pfcp_up_send_association_setup_request(node, node_timeout);
            break;
        default:
            ogs_error("Unknown timer[%s:%d]",
                    upf_timer_get_name(e->timer_id), e->timer_id);
            break;
        }
        break;
    case UPF_EVT_N4_MESSAGE:
        message = e->pfcp_message;
        ogs_assert(message);
        xact = ogs_pfcp_xact_find_by_id(e->pfcp_xact_id);
        ogs_assert(xact);

        switch (message->h.type) {
        case OGS_PFCP_HEARTBEAT_REQUEST_TYPE:
            ogs_expect(true ==
                ogs_pfcp_handle_heartbeat_request(node, xact,
                    &message->pfcp_heartbeat_request));
            break;
        case OGS_PFCP_HEARTBEAT_RESPONSE_TYPE:
            ogs_expect(true ==
                ogs_pfcp_handle_heartbeat_response(node, xact,
                    &message->pfcp_heartbeat_response));
            break;
        case OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE:
            accept_association(node, xact, &message->pfcp_association_setup_request, false);
            OGS_FSM_TRAN(s, upf_pfcp_state_associated);
            break;
        case OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE:
            ogs_pfcp_up_handle_association_setup_response(node, xact,
                    &message->pfcp_association_setup_response);
            learn_from_response(node, &message->pfcp_association_setup_response);
            OGS_FSM_TRAN(s, upf_pfcp_state_associated);
            break;
        case OGS_PFCP_ASSOCIATION_UPDATE_REQUEST_TYPE:
            upf_smf_set_handle_association_update_request(node, xact, &message->pfcp_association_update_request, false);
            break;
        case OGS_PFCP_ASSOCIATION_RELEASE_REQUEST_TYPE:
            /* TS 29.244 V19.6.0 clause 6.2.8.3: “The UP function always accepts a PFCP Association Release Request.” */
            ogs_expect(OGS_OK == upf_smf_set_send_association_release_response(xact));
            /* those that waited for the SMF after a failure */
            if (upf_smf_set_association_released(node))
                delete_sessions(node, NULL);
            break;
        default:
            ogs_warn("cannot handle PFCP message type[%d]",
                    message->h.type);
            break;
        }
        break;
    default:
        ogs_error("Unknown event %s", upf_event_get_name(e));
        break;
    }
}

void upf_pfcp_state_associated(ogs_fsm_t *s, upf_event_t *e)
{
    ogs_pfcp_node_t *node = NULL;
    ogs_pfcp_xact_t *xact = NULL;
    ogs_pfcp_message_t *message = NULL;

    upf_sess_t *sess = NULL;
    upf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(s);
    ogs_assert(e);

    upf_sm_debug(e);

    node = e->pfcp_node;
    ogs_assert(node);

    switch (e->id) {
    case OGS_FSM_ENTRY_SIG:
        ogs_info("PFCP associated %s",
                ogs_sockaddr_to_string_static(node->addr_list));
        ogs_timer_start(node->t_no_heartbeat,
                ogs_local_conf()->time.message.pfcp.no_heartbeat_duration);
        ogs_assert(OGS_OK ==
            ogs_pfcp_send_heartbeat_request(node, node_timeout));

        if (node->restoration_required == true) {
            delete_sessions(node, NULL);
            node->restoration_required = false;
            ogs_error("PFCP restoration");
        }

        upf_metrics_inst_global_inc(UPF_METR_GLOB_GAUGE_PFCP_PEERS_ACTIVE);
        break;
    case OGS_FSM_EXIT_SIG:
        ogs_info("PFCP de-associated %s",
                ogs_sockaddr_to_string_static(node->addr_list));
        ogs_timer_stop(node->t_no_heartbeat);

        upf_metrics_inst_global_dec(UPF_METR_GLOB_GAUGE_PFCP_PEERS_ACTIVE);
        break;
    case UPF_EVT_N4_MESSAGE:
        message = e->pfcp_message;
        ogs_assert(message);
        xact = ogs_pfcp_xact_find_by_id(e->pfcp_xact_id);
        ogs_assert(xact);

        if (message->h.seid_presence && message->h.seid != 0) {
                        // The MBS pool is searched first. upf_sess_find_by_upf_n4_seid() does a blind ogs_hash_get() on
                        // a hash table shared between upf_sess_t and upf_mbs_sess_t, both drawing their SEIDs from
                        // upf_n4_seid_pool (see upf_mbs_sess_add() in context.c), so a SEID belonging to an MBS session
                        // would yield an upf_mbs_sess_t* mistyped as upf_sess_t*. That matters most for
                        // OGS_PFCP_SESSION_DELETION_REQUEST_TYPE below, the one case that dereferences `sess` directly
                        // rather than routing around it on a message-body presence check as the establishment case does.
                        // See upf_mbs_sess_find_by_seid().
            mbs_sess = upf_mbs_sess_find_by_seid(message->h.seid);
            if (!mbs_sess)
                sess = upf_sess_find_by_upf_n4_seid(message->h.seid);
        }

        switch (message->h.type) {
        case OGS_PFCP_HEARTBEAT_REQUEST_TYPE:
            ogs_expect(true ==
                ogs_pfcp_handle_heartbeat_request(node, xact,
                    &message->pfcp_heartbeat_request));
            if (node->restoration_required == true) {
                if (node->t_association) {
        /*
         * node->t_association that the PFCP entity attempts an association.
         *
         * In this case, even if Remote PFCP entity is restarted,
         * PFCP restoration must be performed after PFCP association.
         *
         * Otherwise, Session related PFCP cannot be initiated
         * because the peer PFCP entity is in a de-associated state.
         */
                    OGS_FSM_TRAN(s, upf_pfcp_state_will_associate);
                } else {

        /*
         * If the peer PFCP entity is performing the association,
         * Restoration can be performed immediately.
         */
                    delete_sessions(node, NULL);
                    node->restoration_required = false;
                    ogs_error("PFCP restoration");
                }
            }
            break;
        case OGS_PFCP_HEARTBEAT_RESPONSE_TYPE:
            ogs_expect(true ==
                ogs_pfcp_handle_heartbeat_response(node, xact,
                    &message->pfcp_heartbeat_response));
            if (node->restoration_required == true) {
        /*
         * node->t_association that the PFCP entity attempts an association.
         *
         * In this case, even if Remote PFCP entity is restarted,
         * PFCP restoration must be performed after PFCP association.
         *
         * Otherwise, Session related PFCP cannot be initiated
         * because the peer PFCP entity is in a de-associated state.
         */
                if (node->t_association) {
                    OGS_FSM_TRAN(s, upf_pfcp_state_will_associate);
                } else {
        /*
         * If the peer PFCP entity is performing the association,
         * Restoration can be performed immediately.
         */
                    delete_sessions(node, NULL);
                    node->restoration_required = false;
                    ogs_error("PFCP restoration");
                }
            }
            break;
        case OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE:
            ogs_warn("PFCP[REQ] has already been associated %s",
                    ogs_sockaddr_to_string_static(node->addr_list));
            accept_association(node, xact, &message->pfcp_association_setup_request, true);
            break;
        case OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE:
            ogs_warn("PFCP[RSP] has already been associated %s",
                    ogs_sockaddr_to_string_static(node->addr_list));
            ogs_pfcp_up_handle_association_setup_response(node, xact,
                    &message->pfcp_association_setup_response);
            learn_from_response(node, &message->pfcp_association_setup_response);
            break;
        case OGS_PFCP_ASSOCIATION_UPDATE_REQUEST_TYPE:
            upf_smf_set_handle_association_update_request(node, xact, &message->pfcp_association_update_request, true);
            break;
        case OGS_PFCP_ASSOCIATION_RELEASE_REQUEST_TYPE:
            ogs_info("PFCP association released by %s", ogs_sockaddr_to_string_static(node->addr_list));
            ogs_expect(OGS_OK == upf_smf_set_send_association_release_response(xact));
            if (upf_smf_set_association_released(node))
                delete_sessions(node, NULL);
            node->association_released = true;
            OGS_FSM_TRAN(s, upf_pfcp_state_will_associate);
            break;
        case OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE:
            // TODO (borieher): Find a better way to differentiate the messages
            if (message->pfcp_session_establishment_request.mbs_session_n4mb_control_information.presence) {
                if (!upf_n4mb_check_session_establishment_request(
                            xact, &message->pfcp_session_establishment_request))
                    break;
                mbs_sess = upf_mbs_sess_add_by_message(message);
                if (mbs_sess)
                    OGS_SETUP_PFCP_NODE(mbs_sess, node);
                upf_n4mb_handle_session_establishment_request(
                    mbs_sess, xact, &message->pfcp_session_establishment_request);
                break;
            }

            /* Node ID, M (TS 29.244 V19.6.0 table 7.5.2.1-1) */
            if (!message->pfcp_session_establishment_request.node_id.presence) {
                ogs_error("No Node ID in Session Establishment Request");
                ogs_pfcp_send_error_message(xact, 0,
                        OGS_PFCP_SESSION_ESTABLISHMENT_RESPONSE_TYPE,
                        OGS_PFCP_CAUSE_MANDATORY_IE_MISSING, OGS_PFCP_NODE_ID_TYPE);
                break;
            }
            sess = upf_sess_add_by_message(message);
            if (sess)
                OGS_SETUP_PFCP_NODE(sess, node);
            upf_n4_handle_session_establishment_request(
                sess, xact, &message->pfcp_session_establishment_request);
            break;
        case OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE:
            /* A SEID of an MBS session is an N4mb Session Modification (TS 29.244 Table 7.5.4.1-1, N4mb column) */
            if (mbs_sess) {
                upf_n4mb_handle_session_modification_request(
                    mbs_sess, xact, &message->pfcp_session_modification_request);
                break;
            }
            upf_n4_handle_session_modification_request(
                sess, xact, &message->pfcp_session_modification_request);
            break;
        case OGS_PFCP_SESSION_DELETION_REQUEST_TYPE:
                        // Routes a deletion whose SEID belongs to an MBS session to the MBS-aware handler, so the UPF's
                        // MBS session pool entry is actually freed; the lookup fix above only prevents the type
                        // confusion. Without this the pool reaches "Maximum number of MBS Sessions[20] reached".
            if (mbs_sess) {
                upf_n4mb_handle_session_deletion_request(
                    mbs_sess, xact, &message->pfcp_session_deletion_request);
            } else {
                upf_n4_handle_session_deletion_request(
                    sess, xact, &message->pfcp_session_deletion_request);
            }
            break;
        case OGS_PFCP_SESSION_REPORT_RESPONSE_TYPE:
            if ((sess || mbs_sess) && upf_smf_set_handle_report_response(
                        sess, mbs_sess, node, xact, &message->pfcp_session_report_response)) {
                ogs_pfcp_xact_commit(xact);
                break;
            }
            if (mbs_sess) {
                /* the answer to a report of an MBS session */
                ogs_assert(xact);
                ogs_pfcp_xact_commit(xact);
                if (!message->pfcp_session_report_response.cause.presence ||
                        message->pfcp_session_report_response.cause.u8 != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
                    ogs_error("PFCP Session Report Response (MBS session): cause %d, not accepted",
                            message->pfcp_session_report_response.cause.presence ?
                            message->pfcp_session_report_response.cause.u8 : -1);
                break;
            }
            upf_n4_handle_session_report_response(
                sess, xact, &message->pfcp_session_report_response);
            break;
        case OGS_PFCP_NODE_REPORT_RESPONSE_TYPE:
            /* the answer to a Node Report Request (TS 29.244 cl. 6.2.9.2: "the UP function shall consider the information
             * successfully delivered to the CP function" when the cause is success) */
            ogs_assert(xact);
            ogs_pfcp_xact_commit(xact);
            if (!message->pfcp_node_report_response.cause.presence ||
                    message->pfcp_node_report_response.cause.u8 != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
                ogs_error("PFCP Node Report Response: cause %d, not accepted",
                        message->pfcp_node_report_response.cause.presence ?
                        message->pfcp_node_report_response.cause.u8 : -1);
            break;
        default:
            ogs_error("Not implemented PFCP message type[%d]",
                    message->h.type);
            break;
        }

        break;
    case UPF_EVT_N4_TIMER:
        switch(e->timer_id) {
        case UPF_TIMER_NO_HEARTBEAT:
            node = e->pfcp_node;
            ogs_assert(node);

            ogs_assert(OGS_OK ==
                ogs_pfcp_send_heartbeat_request(node, node_timeout));
            break;
        default:
            ogs_error("Unknown timer[%s:%d]",
                    upf_timer_get_name(e->timer_id), e->timer_id);
            break;
        }
        break;
    case UPF_EVT_N4_NO_HEARTBEAT:
        ogs_warn("No Heartbeat from SMF %s",
                ogs_sockaddr_to_string_static(node->addr_list));
        if (upf_smf_set_association_failed(node))
            delete_sessions(node, NULL);
        OGS_FSM_TRAN(s, upf_pfcp_state_will_associate);
        break;
    default:
        ogs_error("Unknown event %s", upf_event_get_name(e));
        break;
    }
}

void upf_pfcp_state_exception(ogs_fsm_t *s, upf_event_t *e)
{
    ogs_assert(s);
    ogs_assert(e);

    upf_sm_debug(e);

    switch (e->id) {
    case OGS_FSM_ENTRY_SIG:
        break;
    case OGS_FSM_EXIT_SIG:
        break;
    default:
        ogs_error("Unknown event %s", upf_event_get_name(e));
        break;
    }
}

/* TS 29.244 V19.6.0 clause 6.2.6.2.2: “retain the PFCP sessions that were established with the existing PFCP association and that are
 * requested to be retained, if the PFCP Session Retention Information IE was received in the request; otherwise, delete the PFCP
 * sessions that were established with the existing PFCP association” */
static void accept_association(ogs_pfcp_node_t *node, ogs_pfcp_xact_t *xact, ogs_pfcp_association_setup_request_t *req,
        bool associated)
{
    /* not when the heartbeats have told that the SMF has restarted: it does not know of the PFCP sessions any more */
    bool retain = req->pfcp_session_retention_information.presence && !node->restoration_required;
    int retained = delete_sessions(node, retain ? &req->pfcp_session_retention_information : NULL);

    if (!retain) {
        /* No PFCP session is left that a restart of the SMF affects. The next Recovery Time Stamp of its heartbeats is that of the
         * new association: TS 23.527 V19.5.0 clause 4.2: “A PFCP function shall ignore the Recovery Timestamp received in PFCP
         * Association Setup Request and PFCP Association Setup Response messages” */
        node->remote_recovery = 0;
        node->restoration_required = false;
    }
    /* an association that failed is an existing one while its PFCP sessions are kept */
    ogs_pfcp_up_handle_association_setup_request(node, xact, req, retain && (associated || retained));
    upf_smf_set_learn(node, true, &req->cp_function_features, &req->smf_set_id, req->alternative_smf_ip_address);
}

static void learn_from_response(ogs_pfcp_node_t *node, const ogs_pfcp_association_setup_response_t *rsp)
{
    upf_smf_set_learn(node, true, &rsp->cp_function_features, &rsp->smf_set_id, rsp->alternative_smf_ip_address);
}

/* TS 29.244 V19.6.0 table 7.4.4.1-2: “If no CP PFCP Entity IP Address IE is present in the PFCP Session Retention Information IE, all
 * existing PFCP sessions shall be kept” */
static bool is_retained(const retention_t *retention, const ogs_ip_t *smf)
{
    bool any = false;
    ogs_ip_t ip;
    int i;

    if (!retention)
        return false;
    for (i = 0; i < OGS_ARRAY_SIZE(retention->cp_pfcp_entity_ip_address); i++) {
        if (!retention->cp_pfcp_entity_ip_address[i].presence)
            break;
        if (!ogs_pfcp_octet_to_ip(&retention->cp_pfcp_entity_ip_address[i], &ip)) {
            ogs_error("A CP PFCP Entity IP Address has no address");
            continue;
        }
        any = true;
        if ((ip.ipv4 && smf->ipv4 && ip.addr == smf->addr) ||
                (ip.ipv6 && smf->ipv6 && memcmp(ip.addr6, smf->addr6, OGS_IPV6_LEN) == 0))
            return true;
    }
    return !any;
}

/* Deletes the PFCP sessions of the SMF but those that it asks to retain, NULL for none. Returns the number of those left. */
static int delete_sessions(ogs_pfcp_node_t *node, const retention_t *retention)
{
    int retained = 0;
    upf_sess_t *sess = NULL, *next = NULL;
    upf_mbs_sess_t *mbs_sess = NULL, *next_mbs_sess = NULL;
    bool mbs_sess_removed = false;
    char buf1[OGS_ADDRSTRLEN];
    char buf2[OGS_ADDRSTRLEN];

    ogs_list_for_each_safe(&upf_self()->sess_list, next, sess) {
        if (node == sess->pfcp_node && is_retained(retention, &sess->smf_n4_f_seid.ip)) {
            retained++;
        } else if (node == sess->pfcp_node) {
            ogs_info("DELETION: F-SEID[UP:0x%lx CP:0x%lx] IPv4[%s] IPv6[%s]",
                (long)sess->upf_n4_seid, (long)sess->smf_n4_f_seid.seid,
                sess->ipv4 ? OGS_INET_NTOP(&sess->ipv4->addr, buf1) : "",
                sess->ipv6 ? OGS_INET6_NTOP(&sess->ipv6->addr, buf2) : "");
            upf_sess_remove(sess);
        }
    }

    ogs_list_for_each_safe(&upf_self()->upf_mbs_sess_list, next_mbs_sess, mbs_sess) {
        if (node == mbs_sess->pfcp_node && is_retained(retention, &mbs_sess->smf_n4mb_f_seid.ip)) {
            retained++;
        } else if (node == mbs_sess->pfcp_node) {
            ogs_info("DELETION: MBS F-SEID[UP:0x%lx CP:0x%lx]",
                (long)mbs_sess->upf_n4mb_seid, (long)mbs_sess->smf_n4mb_f_seid.seid);
            upf_mbs_sess_remove(mbs_sess);
            mbs_sess_removed = true;
        }
    }
    if (mbs_sess_removed)
        upf_gtpu_path_sync();
    return retained;
}

static void node_timeout(ogs_pfcp_xact_t *xact, void *data)
{
    int rv;

    upf_event_t *e = NULL;
    uint8_t type;

    ogs_assert(xact);
    type = xact->seq[0].type;

    switch (type) {
    case OGS_PFCP_HEARTBEAT_REQUEST_TYPE:
        ogs_assert(data);

        e = upf_event_new(UPF_EVT_N4_NO_HEARTBEAT);
        e->pfcp_node = data;

        rv = ogs_queue_push(ogs_app()->queue, e);
        if (rv != OGS_OK) {
            ogs_error("ogs_queue_push() failed:%d", (int)rv);
            upf_event_free(e);
        }
        break;
    case OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE:
        break;
    default:
        ogs_error("Not implemented [type:%d]", type);
        break;
    }
}
