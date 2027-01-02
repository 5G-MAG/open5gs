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
#include "smf-set.h"
#include "path-management.h"

static void pfcp_restoration(ogs_pfcp_node_t *node);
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

            ogs_pfcp_up_send_association_setup_request(node, node_timeout);
        }
        break;

    case OGS_FSM_EXIT_SIG:
        if (node->t_association) {
            ogs_timer_stop(node->t_association);
        }
        break;

    case UPF_EVT_N4_ASSOCIATE:
        /* the PFCP entity of an SMF of the set is associated through the association of the set (clause 5.22.2) */
        OGS_FSM_TRAN(s, upf_pfcp_state_associated);
        break;
    case UPF_EVT_N4_DISASSOCIATE:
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
            ogs_pfcp_up_handle_association_setup_request(
                    upf_smf_set_root(node), xact,
                    &message->pfcp_association_setup_request);
            OGS_FSM_TRAN(s, upf_pfcp_state_associated);
            break;
        case OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE:
            ogs_pfcp_up_handle_association_setup_response(node, xact,
                    &message->pfcp_association_setup_response);
            OGS_FSM_TRAN(s, upf_pfcp_state_associated);
            break;
        case OGS_PFCP_ASSOCIATION_RELEASE_REQUEST_TYPE:
            /* the UP function always accepts it, also from an (MB-)SMF whose heartbeats have failed: the PFCP sessions that have waited for that
             * (MB-)SMF since then go to another one of its set or are deleted.
             * Basis: 3GPP TS 29.244 V19.6.0, clause 6.2.8.3. */
            ogs_pfcp_up_send_association_release_response(xact, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
            upf_smf_set_association_released(upf_smf_set_root(node));
            if (upf_smf_set_root(node) != node)
                upf_pfcp_sset_disassociate(upf_smf_set_root(node));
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
            pfcp_restoration(node);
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
                    pfcp_restoration(node);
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
                    pfcp_restoration(node);
                    node->restoration_required = false;
                    ogs_error("PFCP restoration");
                }
            }
            break;
        case OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE:
            ogs_warn("PFCP[REQ] has already been associated %s",
                    ogs_sockaddr_to_string_static(node->addr_list));
            ogs_pfcp_up_handle_association_setup_request(
                    upf_smf_set_root(node), xact,
                    &message->pfcp_association_setup_request);
            break;
        case OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE:
            ogs_warn("PFCP[RSP] has already been associated %s",
                    ogs_sockaddr_to_string_static(node->addr_list));
            ogs_pfcp_up_handle_association_setup_response(node, xact,
                    &message->pfcp_association_setup_response);
            break;
        case OGS_PFCP_ASSOCIATION_UPDATE_REQUEST_TYPE:
            /* any SMF of an SMF set with one association may update it (the node of the association holds it)
             * Basis: 3GPP TS 29.244 V19.6.0, clause 5.22.2. */
            ogs_pfcp_up_handle_association_update_request(
                    upf_smf_set_root(node), xact,
                    &message->pfcp_association_update_request);
            break;
        case OGS_PFCP_ASSOCIATION_RELEASE_REQUEST_TYPE:
            /* the UP function always accepts it: the PFCP sessions go to another (MB-)SMF of the set or are deleted, and the association ends.
             * Basis: 3GPP TS 29.244 V19.6.0, clause 6.2.8.3. */
            ogs_pfcp_up_send_association_release_response(xact, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
            upf_smf_set_association_released(upf_smf_set_root(node));
            if (upf_smf_set_root(node) != node)
                upf_pfcp_sset_disassociate(upf_smf_set_root(node));    /* the SMF of the set is not the one that has the association */
            else
                OGS_FSM_TRAN(s, upf_pfcp_state_will_associate);
            break;
        case OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE:
            // TODO (borieher): Find a better way to differentiate the messages
            if (message->pfcp_session_establishment_request.mbs_session_n4mb_control_information.presence) {
                if (!upf_n4mb_check_session_establishment_request(
                            xact, &message->pfcp_session_establishment_request))
                    break;
                /* TS 29.244 V19.6.0 clause 5.6.2: “The SEID uniquely identifies a PFCP session at an IP address of a PFCP entity.” The
                 * CP F-SEID is there, with a value that is that of a PDU session: Table 8.2.1-1, Mandatory IE incorrect, “it carries an
                 * invalid or unexpected value” */
                if (upf_cp_f_seid_is_of_other_kind(message, true)) {
                    ogs_error("The CP F-SEID is that of a PDU session");
                    ogs_pfcp_send_error_message(xact, 0,
                            OGS_PFCP_SESSION_ESTABLISHMENT_RESPONSE_TYPE,
                            OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT, OGS_PFCP_F_SEID_TYPE);
                    break;
                }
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
            /* the same for the CP F-SEID of an MBS session */
            if (upf_cp_f_seid_is_of_other_kind(message, false)) {
                ogs_error("The CP F-SEID is that of an MBS session");
                ogs_pfcp_send_error_message(xact, 0,
                        OGS_PFCP_SESSION_ESTABLISHMENT_RESPONSE_TYPE,
                        OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT, OGS_PFCP_F_SEID_TYPE);
                upf_metrics_inst_by_cause_add(OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT,
                        UPF_METR_CTR_SM_N4SESSIONESTABFAIL, 1);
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
            if (mbs_sess) {
                /* the answer to a report of an MBS session */
                void *move = upf_smf_set_move_of(xact);
                uint8_t cause_value = message->pfcp_session_report_response.cause.presence ?
                    message->pfcp_session_report_response.cause.u8 : OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;

                ogs_assert(xact);
                ogs_pfcp_xact_commit(xact);
                /* the request that moves the session goes on to the entity that the SMF redirects it to */
                if (upf_smf_set_move_answered(move, cause_value, &message->pfcp_session_report_response, node))
                    break;
                if (!message->pfcp_session_report_response.cause.presence ||
                        message->pfcp_session_report_response.cause.u8 != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
                    ogs_error("PFCP Session Report Response (MBS session): cause %d, not accepted",
                            message->pfcp_session_report_response.cause.presence ?
                            message->pfcp_session_report_response.cause.u8 : -1);
                else
                    upf_smf_set_mbs_session_taken_over(mbs_sess, node, &message->pfcp_session_report_response);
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
        upf_smf_set_node_lost(node);
        OGS_FSM_TRAN(s, upf_pfcp_state_will_associate);
        break;
    case UPF_EVT_N4_ASSOCIATE:
        break;
    case UPF_EVT_N4_DISASSOCIATE:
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

static void pfcp_restoration(ogs_pfcp_node_t *node)
{
    upf_sess_t *sess = NULL, *next = NULL;
    upf_mbs_sess_t *mbs_sess = NULL, *next_mbs_sess = NULL;
    bool mbs_sess_removed = false;
    char buf1[OGS_ADDRSTRLEN];
    char buf2[OGS_ADDRSTRLEN];

    ogs_list_for_each_safe(&upf_self()->sess_list, next, sess) {
        if (node == sess->pfcp_node) {
            ogs_info("DELETION: F-SEID[UP:0x%lx CP:0x%lx] IPv4[%s] IPv6[%s]",
                (long)sess->upf_n4_seid, (long)sess->smf_n4_f_seid.seid,
                sess->ipv4 ? OGS_INET_NTOP(&sess->ipv4->addr, buf1) : "",
                sess->ipv6 ? OGS_INET6_NTOP(&sess->ipv6->addr, buf2) : "");
            upf_sess_remove(sess);
        }
    }

    ogs_list_for_each_safe(&upf_self()->upf_mbs_sess_list, next_mbs_sess, mbs_sess) {
        if (node == mbs_sess->pfcp_node) {
            ogs_info("DELETION: MBS F-SEID[UP:0x%lx CP:0x%lx]",
                (long)mbs_sess->upf_n4mb_seid, (long)mbs_sess->smf_n4mb_f_seid.seid);
            upf_mbs_sess_remove(mbs_sess);
            mbs_sess_removed = true;
        }
    }
    if (mbs_sess_removed)
        upf_gtpu_path_sync();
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
