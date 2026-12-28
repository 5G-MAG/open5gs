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

#include "binding.h"
#include "sbi-path.h"
#include "pfcp-path.h"
#include "local-path.h"

#include "n4-handler.h"
#include "n4mb-handler.h"
#include "n4mb-build.h"
#include "mbs-restore.h"
#include "namf-build.h"
#include "mbs-subsc.h"
#include "mbs-n19mb.h"
#include "mbs-upf-group.h"
#include "mbs-upf-nrf.h"
#include "iptv.h"

static void ask_for_association(ogs_pfcp_node_t *node);
static void forget_association_requests(ogs_pfcp_node_t *node);
static void check_sessions_retained(
        ogs_pfcp_node_t *node, const ogs_pfcp_association_setup_response_t *rsp);
static void pfcp_restoration(ogs_pfcp_node_t *node);
static void pfcp_mbs_restoration(ogs_pfcp_node_t *node);
static void reselect_upf(ogs_pfcp_node_t *node);
static void node_timeout(ogs_pfcp_xact_t *xact, void *data);

void smf_pfcp_state_initial(ogs_fsm_t *s, smf_event_t *e)
{
    ogs_pfcp_node_t *node = NULL;

    ogs_assert(s);
    ogs_assert(e);

    smf_sm_debug(e);

    node = e->pfcp_node;
    ogs_assert(node);

    node->t_no_heartbeat = ogs_timer_add(ogs_app()->timer_mgr,
            smf_timer_pfcp_no_heartbeat, node);
    ogs_assert(node->t_no_heartbeat);

    OGS_FSM_TRAN(s, &smf_pfcp_state_will_associate);
}

void smf_pfcp_state_final(ogs_fsm_t *s, smf_event_t *e)
{
    ogs_pfcp_node_t *node = NULL;
    ogs_assert(s);
    ogs_assert(e);

    smf_sm_debug(e);

    node = e->pfcp_node;
    ogs_assert(node);

    ogs_timer_delete(node->t_no_heartbeat);
}

void smf_pfcp_state_will_associate(ogs_fsm_t *s, smf_event_t *e)
{
    ogs_pfcp_node_t *node = NULL;
    ogs_pfcp_xact_t *xact = NULL;
    ogs_pfcp_message_t *message = NULL;

    smf_sess_t *sess;

    ogs_assert(s);
    ogs_assert(e);

    smf_sm_debug(e);

    node = e->pfcp_node;
    ogs_assert(node);

    switch (e->h.id) {
    case OGS_FSM_ENTRY_SIG:
        if (node->t_association && smf_mbs_upf_nrf_is_to_associate(node)) {
            ogs_timer_start(node->t_association,
                    ogs_local_conf()->time.message.pfcp.association_interval);

            ask_for_association(node);
        }
        break;

    case OGS_FSM_EXIT_SIG:
        if (node->t_association) {
            ogs_timer_stop(node->t_association);
        }
        forget_association_requests(node);
        break;

    case SMF_EVT_N4_TIMER:
        switch(e->h.timer_id) {
        case SMF_TIMER_PFCP_ASSOCIATION:
            node = e->pfcp_node;
            ogs_assert(node);

            if (!smf_mbs_upf_nrf_is_to_associate(node))
                break;

            ogs_warn("Retry association with peer failed %s",
                    ogs_sockaddr_to_string_static(node->addr_list));

            ogs_assert(node->t_association);
            ogs_timer_start(node->t_association,
                ogs_local_conf()->time.message.pfcp.association_interval);

            ask_for_association(node);
            break;
        case SMF_TIMER_PFCP_NO_ESTABLISHMENT_RESPONSE:
            /* no answer to the restoration of an MBS session: it is lost with the MB-UPF */
            if (e->mbs_sess_id >= OGS_MIN_POOL_ID && e->mbs_sess_id <= OGS_MAX_POOL_ID) {
                smf_mbs_upf_t *lost = smf_mbs_upf_find_by_seid(e->mbs_upf_seid);

                if (lost && lost->mbs_sess->id == e->mbs_sess_id && (lost->restoring || lost->relocating)) {
                    smf_mbs_sess_restoration_response(lost, OGS_PFCP_CAUSE_REQUEST_REJECTED);
                    break;
                }
            }
            sess = smf_sess_find_by_id(e->sess_id);
            if (!sess) {
                ogs_warn("Session has already been removed");
                break;
            }
            ogs_fsm_dispatch(&sess->sm, e);
            break;
        case SMF_TIMER_PFCP_NO_DELETION_RESPONSE:
            sess = smf_sess_find_by_id(e->sess_id);
            if (!sess) {
                ogs_warn("Session has already been removed");
                break;
            }
            SMF_SESS_CLEAR(sess);
            break;
        default:
            ogs_error("Unknown timer[%s:%d]",
                    smf_timer_get_name(e->h.timer_id), e->h.timer_id);
            break;
        }
        break;
    case SMF_EVT_N4_MESSAGE:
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
            ogs_pfcp_cp_handle_association_setup_request(node, xact,
                    &message->pfcp_association_setup_request);
            OGS_FSM_TRAN(s, smf_pfcp_state_associated);
            break;
        case OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE:
            ogs_pfcp_cp_handle_association_setup_response(node, xact,
                    &message->pfcp_association_setup_response);
            check_sessions_retained(node, &message->pfcp_association_setup_response);
            OGS_FSM_TRAN(s, smf_pfcp_state_associated);
            break;
        default:
            ogs_warn("cannot handle PFCP message type[%d]",
                    message->h.type);
            break;
        }
        break;
    default:
        ogs_error("Unknown event %s", smf_event_get_name(e));
        break;
    }
}

void smf_pfcp_state_associated(ogs_fsm_t *s, smf_event_t *e)
{
    ogs_pfcp_node_t *node = NULL;
    ogs_pfcp_xact_t *xact = NULL;
    ogs_pfcp_message_t *message = NULL;

    smf_sess_t *sess = NULL;
    smf_mbs_upf_t *mbs_upf = NULL;

    ogs_assert(s);
    ogs_assert(e);

    smf_sm_debug(e);

    node = e->pfcp_node;
    ogs_assert(node);

    switch (e->h.id) {
    case OGS_FSM_ENTRY_SIG:
        ogs_info("PFCP associated %s",
                ogs_sockaddr_to_string_static(node->addr_list));
        ogs_timer_start(node->t_no_heartbeat,
                ogs_local_conf()->time.message.pfcp.no_heartbeat_duration);
        ogs_assert(OGS_OK ==
            ogs_pfcp_send_heartbeat_request(node, node_timeout));

        if (node->restoration_required == true) {
            pfcp_restoration(node);
            pfcp_mbs_restoration(node);
            node->restoration_required = false;
            ogs_error("PFCP restoration");
        }

        smf_metrics_inst_global_inc(SMF_METR_GLOB_GAUGE_PFCP_PEERS_ACTIVE);
        break;
    case OGS_FSM_EXIT_SIG:
        ogs_info("PFCP de-associated %s",
            ogs_sockaddr_to_string_static(node->addr_list));
        ogs_timer_stop(node->t_no_heartbeat);

        smf_metrics_inst_global_dec(SMF_METR_GLOB_GAUGE_PFCP_PEERS_ACTIVE);
        break;
    case SMF_EVT_N4_MESSAGE:
        message = e->pfcp_message;
        ogs_assert(message);
        xact = ogs_pfcp_xact_find_by_id(e->pfcp_xact_id);
        ogs_assert(xact);

        /* The SEIDs of the N4mb sessions and those of the PDU sessions come from the same pool, and each kind has its own
         * table */
        if (message->h.seid_presence && message->h.seid != 0) {
            mbs_upf = smf_mbs_upf_find_by_seid(message->h.seid);
            if (!mbs_upf)
                sess = smf_sess_find_by_seid(message->h.seid);
        } else if (xact->local_seid) { /* rx no SEID or SEID=0 */
            /* 3GPP TS 29.244 7.2.2.4.2: we receive SEID=0 under some
             * conditions, such as cause "Session context not found". In those
             * cases, we still want to identify the local session which
             * originated the message, so try harder by using the SEID we
             * locally stored in xact when sending the original request: */
            mbs_upf = smf_mbs_upf_find_by_seid(xact->local_seid);
            if (!mbs_upf)
                sess = smf_sess_find_by_seid(xact->local_seid);
        }
        if (sess)
            e->sess_id = sess->id;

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
                    OGS_FSM_TRAN(s, smf_pfcp_state_will_associate);
                } else {

        /*
         * If the peer PFCP entity is performing the association,
         * Restoration can be performed immediately.
         */
                    pfcp_restoration(node);
                    pfcp_mbs_restoration(node);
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
                    OGS_FSM_TRAN(s, smf_pfcp_state_will_associate);
                } else {
        /*
         * If the peer PFCP entity is performing the association,
         * Restoration can be performed immediately.
         */
                    pfcp_restoration(node);
                    pfcp_mbs_restoration(node);
                    node->restoration_required = false;
                    ogs_error("PFCP restoration");
                }
            }
            break;
        case OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE:
            ogs_warn("PFCP[REQ] has already been associated %s",
                    ogs_sockaddr_to_string_static(node->addr_list));
            ogs_pfcp_cp_handle_association_setup_request(node, xact,
                    &message->pfcp_association_setup_request);
            break;
        case OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE:
            ogs_warn("PFCP[RSP] has already been associated %s",
                    ogs_sockaddr_to_string_static(node->addr_list));
            ogs_pfcp_cp_handle_association_setup_response(node, xact,
                    &message->pfcp_association_setup_response);
            break;
        case OGS_PFCP_SESSION_ESTABLISHMENT_RESPONSE_TYPE:
            if (!message->h.seid_presence) ogs_error("No SEID");

                        // The MBS-presence check comes before the regular-session bail-out below. It is a
                        // self-contained, message-body-driven routing decision that does not depend on `sess` at all,
                        // and `sess` is correctly NULL for an MBS SEID (see the lookup above), so placing it after the
                        // "if (!sess) { ... break; }" would break out of the switch on "No Session" before reaching it
                        // and stall every N4mb Session Establishment Response. Non-MBS responses fall through to the
                        // regular-session path below.
            if (mbs_upf) {
                // mbs_upf was already resolved from the same SEID at the top of this function, by the
                // same two-way lookup, and nothing reassigns it in between.
                if (mbs_upf->restoring || mbs_upf->relocating)    /* no consumer waits for these answers */
                    smf_n4mb_handle_session_restoration_response(mbs_upf, xact,
                        &message->pfcp_session_establishment_response);
                else if (mbs_upf->added)
                    smf_n4mb_handle_session_addition_response(mbs_upf, xact,
                        &message->pfcp_session_establishment_response);
                else
                    smf_n4mb_handle_session_establishment_response(mbs_upf, xact,
                        &message->pfcp_session_establishment_response);
                break;
            }

            if (!sess) {
                ogs_gtp_xact_t *gtp_xact =
                    ogs_gtp_xact_find_by_id(xact->assoc_xact_id);
                ogs_error("No Session");
                if (!gtp_xact) {
                    ogs_error("No associated GTP transaction");
                    break;
                }
                if (gtp_xact->gtp_version == 1)
                    ogs_gtp1_send_error_message(gtp_xact, 0,
                        OGS_GTP1_CREATE_PDP_CONTEXT_RESPONSE_TYPE,
                        OGS_GTP1_CAUSE_CONTEXT_NOT_FOUND);
                else
                    ogs_gtp2_send_error_message(gtp_xact, 0,
                        OGS_GTP2_CREATE_SESSION_RESPONSE_TYPE,
                        OGS_GTP2_CAUSE_CONTEXT_NOT_FOUND);
                break;
            }

            ogs_fsm_dispatch(&sess->sm, e);
            break;

        case OGS_PFCP_SESSION_MODIFICATION_RESPONSE_TYPE:
            if (!message->h.seid_presence) ogs_error("No SEID");

            /* the answer to an N4mb Session Modification Request: `sess` is NULL for an MBS SEID */
            if (mbs_upf) {
                smf_n4mb_handle_session_modification_response(mbs_upf, xact,
                    &message->pfcp_session_modification_response);
                break;
            }

            if (xact->epc)
                smf_epc_n4_handle_session_modification_response(
                    sess, xact, e->gtp2_message,
                    &message->pfcp_session_modification_response);
            else {
                ogs_pool_id_t sess_id = sess ? sess->id : OGS_INVALID_POOL_ID;
                bool binding = xact->modify_flags & OGS_PFCP_MODIFY_QOS_FLOW_BINDING;

                smf_5gc_n4_handle_session_modification_response(
                    sess, xact, &message->pfcp_session_modification_response);
                sess = smf_sess_find_by_id(sess_id);
                if (sess && binding)
                    smf_qos_flow_binding_answered(sess);
                /* the rules of IPTV refer to the QoS flows, which may have changed */
                if (sess)
                    smf_iptv_update(sess);
            }
            break;

        case OGS_PFCP_SESSION_DELETION_RESPONSE_TYPE:
            if (!message->h.seid_presence) ogs_error("No SEID");

            if (!sess) {
                                // Handles an MBS N4mb session's deletion response, for which `sess`, looked up from the
                                // regular smf_sess_t pool at the top of this function, is always NULL. Mirrors the
                                // OGS_PFCP_SESSION_ESTABLISHMENT_RESPONSE_TYPE case above.
                // mbs_upf was already resolved from the same SEID at the top of this function, as above.
                if (mbs_upf) {
                    smf_n4mb_handle_session_deletion_response(mbs_upf, xact,
                        &message->pfcp_session_deletion_response);
                    break;
                }

                ogs_gtp_xact_t *gtp_xact =
                    ogs_gtp_xact_find_by_id(xact->assoc_xact_id);
                ogs_error("No Session");
                if (!gtp_xact) {
                    ogs_error("No associated GTP transaction");
                    break;
                }
                if (gtp_xact->gtp_version == 1)
                    ogs_gtp1_send_error_message(gtp_xact, 0,
                        OGS_GTP1_DELETE_PDP_CONTEXT_RESPONSE_TYPE,
                        OGS_GTP1_CAUSE_CONTEXT_NOT_FOUND);
                else
                    ogs_gtp2_send_error_message(gtp_xact, 0,
                        OGS_GTP2_DELETE_SESSION_RESPONSE_TYPE,
                        OGS_GTP2_CAUSE_CONTEXT_NOT_FOUND);
                break;
            }
            ogs_fsm_dispatch(&sess->sm, e);
            break;

        case OGS_PFCP_NODE_REPORT_REQUEST_TYPE:
            /* The report of the MB-UPF on its N4mb path (TS 29.244 V18.10.0 clause 6.2.9.3). A node that serves no
             * MBS session is a UPF of PDU sessions, whose reports this SMF does not handle (as before). */
            if (!smf_mbs_node_has_sessions(node)) {
                ogs_error("Not implemented PFCP message type[%d]", message->h.type);
                break;
            }
            {
                uint16_t offending_ie = 0;
                uint8_t cause = smf_n4mb_handle_node_report_request(
                        node, &message->pfcp_node_report_request, &offending_ie);
                ogs_pkbuf_t *n4buf = smf_n4mb_build_node_report_response(cause, offending_ie);
                ogs_pfcp_header_t h;

                if (!n4buf) {
                    ogs_error("Cannot build the PFCP Node Report Response");
                    break;
                }
                memset(&h, 0, sizeof(h));
                h.type = OGS_PFCP_NODE_REPORT_RESPONSE_TYPE;
                if (ogs_pfcp_xact_update_tx(xact, &h, n4buf) != OGS_OK) {
                    ogs_error("ogs_pfcp_xact_update_tx() failed");
                    break;
                }
                ogs_expect(ogs_pfcp_xact_commit(xact) == OGS_OK);
            }
            break;

        case OGS_PFCP_SESSION_REPORT_REQUEST_TYPE:
            if (!message->h.seid_presence) ogs_error("No SEID");

            /* the report of the MB-UPF on an MBS session (the SEID is that of the MB-SMF, found among the MBS
             * sessions above); answered with the SEID the MB-UPF gave */
            if (mbs_upf) {
                uint16_t offending_ie = 0;
                uint8_t cause = smf_n4mb_handle_session_report_request(
                        mbs_upf, &message->pfcp_session_report_request, &offending_ie);

                ogs_pfcp_send_error_message(xact, mbs_upf->upf_n4mb_seid, OGS_PFCP_SESSION_REPORT_RESPONSE_TYPE,
                        cause, offending_ie);
                break;
            }

            if (!sess) {
                    ogs_error("No Session");
                    ogs_pfcp_send_error_message(xact, 0,
                        OGS_PFCP_SESSION_REPORT_RESPONSE_TYPE,
                        OGS_PFCP_CAUSE_SESSION_CONTEXT_NOT_FOUND, 0);
                    break;
            }
            ogs_fsm_dispatch(&sess->sm, e);
            break;

        default:
            ogs_error("Not implemented PFCP message type[%d]",
                    message->h.type);
            break;
        }

        break;
    case SMF_EVT_N4_TIMER:
        switch(e->h.timer_id) {
        case SMF_TIMER_PFCP_NO_HEARTBEAT:
            node = e->pfcp_node;
            ogs_assert(node);

            ogs_assert(OGS_OK ==
                ogs_pfcp_send_heartbeat_request(node, node_timeout));
            break;
        case SMF_TIMER_PFCP_NO_ESTABLISHMENT_RESPONSE:
            /* no answer to the restoration of an MBS session: it is lost with the MB-UPF */
            if (e->mbs_sess_id >= OGS_MIN_POOL_ID && e->mbs_sess_id <= OGS_MAX_POOL_ID) {
                smf_mbs_upf_t *lost = smf_mbs_upf_find_by_seid(e->mbs_upf_seid);

                if (lost && lost->mbs_sess->id == e->mbs_sess_id && (lost->restoring || lost->relocating)) {
                    smf_mbs_sess_restoration_response(lost, OGS_PFCP_CAUSE_REQUEST_REJECTED);
                    break;
                }
            }
            sess = smf_sess_find_by_id(e->sess_id);
            if (!sess) {
                ogs_warn("Session has already been removed");
                break;
            }
            ogs_fsm_dispatch(&sess->sm, e);
            break;
        case SMF_TIMER_PFCP_NO_DELETION_RESPONSE:
            sess = smf_sess_find_by_id(e->sess_id);
            if (!sess) {
                ogs_warn("Session has already been removed");
                break;
            }
            SMF_SESS_CLEAR(sess);
            break;
        default:
            ogs_error("Unknown timer[%s:%d]",
                    smf_timer_get_name(e->h.timer_id), e->h.timer_id);
            break;
        }
        break;
    case SMF_EVT_N4_NO_HEARTBEAT:
        ogs_warn("No Heartbeat from UPF %s",
                ogs_sockaddr_to_string_static(node->addr_list));

        /*
         * reselect_upf() should not be executed on node_timeout
         * because the timer cannot be deleted in the timer expiration function.
         *
         * Note that reselct_upf contains SMF_SESS_CLEAR.
         */
        node = e->pfcp_node;
        ogs_assert(node);
        /* the MBS sessions of the node go to an alternative MB-UPF (TS 23.527 V19.5.0 clause 8.2.3) */
        smf_mbs_node_failed(node);
        reselect_upf(node);

        OGS_FSM_TRAN(s, smf_pfcp_state_will_associate);
        break;
    default:
        ogs_error("Unknown event %s", smf_event_get_name(e));
        break;
    }
}

void smf_pfcp_state_exception(ogs_fsm_t *s, smf_event_t *e)
{
    ogs_assert(s);
    ogs_assert(e);

    smf_sm_debug(e);

    switch (e->h.id) {
    case OGS_FSM_ENTRY_SIG:
        break;
    case OGS_FSM_EXIT_SIG:
        break;
    default:
        ogs_error("Unknown event %s", smf_event_get_name(e));
        break;
    }
}

static bool has_sessions(ogs_pfcp_node_t *node)
{
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *sess = NULL;

    ogs_list_for_each(&smf_self()->smf_ue_list, smf_ue)
        ogs_list_for_each(&smf_ue->sess_list, sess)
            if (sess->pfcp_node == node)
                return true;
    return smf_mbs_node_has_sessions(node);
}

/* An SMF that has not restarted keeps its PFCP sessions, TS 29.244 V19.6.0 clause 6.2.6.2.1: “optionally, the PFCP Session Retention
 * Information IE (see figure 7.4.4.1-2) to request the UP function to retain all or part of the existing PFCP sessions if a PFCP
 * association already exists in the UP function for the same Node ID” */
static void ask_for_association(ogs_pfcp_node_t *node)
{
    node->retain_sessions = !node->restoration_required && has_sessions(node);
    ogs_pfcp_cp_send_association_setup_request(node, node_timeout);
}

/* A request that is sent again once the association is there would start another one at the UPF, without the PFCP sessions
 * established meanwhile */
static void forget_association_requests(ogs_pfcp_node_t *node)
{
    ogs_pfcp_xact_t *xact = NULL, *next = NULL;

    ogs_list_for_each_safe(&node->local_list, next, xact)
        if (xact->seq[0].type == OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE)
            ogs_pfcp_xact_delete(xact);
}

/* The PSREI flag, TS 29.244 V19.6.0 clause 8.2.134: “if this bit is set to "1", it indicates that an existing PFCP association was already
 * established for the same Node ID and the requested PFCP sessions have been retained” */
static void check_sessions_retained(
        ogs_pfcp_node_t *node, const ogs_pfcp_association_setup_response_t *rsp)
{
    const ogs_pfcp_tlv_pfcpasrsp_flags_t *flags = &rsp->pfcpasrsp_flags;

    if (!node->retain_sessions || (flags->presence && flags->data && flags->len &&
                ((ogs_pfcp_asrsp_flags_t *)flags->data)->pfcp_session_retained))
        return;
    ogs_warn("The UPF %s has not retained the PFCP sessions", ogs_sockaddr_to_string_static(node->addr_list));
    node->restoration_required = true;
    /* they are restored now, and not again for the Recovery Time Stamp of its next heartbeat */
    node->remote_recovery = 0;
}

static void pfcp_restoration(ogs_pfcp_node_t *node)
{
    smf_ue_t *smf_ue = NULL;

    char buf1[OGS_ADDRSTRLEN];
    char buf2[OGS_ADDRSTRLEN];

    smf_mbs_n19mb_forget(NULL, node);

    ogs_list_for_each(&smf_self()->smf_ue_list, smf_ue) {
        smf_sess_t *sess = NULL;
        ogs_assert(smf_ue);

        ogs_list_for_each(&smf_ue->sess_list, sess) {
            ogs_assert(sess);

            if (node == sess->pfcp_node) {
                if (sess->epc) {
                    ogs_info("UE IMSI[%s] APN[%s] IPv4[%s] IPv6[%s]",
                        smf_ue->imsi_bcd, sess->session.name,
                        sess->ipv4 ?
                            OGS_INET_NTOP(&sess->ipv4->addr, buf1) : "",
                        sess->ipv6 ?
                            OGS_INET6_NTOP(&sess->ipv6->addr, buf2) : "");
                    ogs_assert(OGS_OK ==
                        smf_epc_pfcp_send_session_establishment_request(
                            sess, OGS_INVALID_POOL_ID,
                            OGS_PFCP_CREATE_RESTORATION_INDICATION));
                } else {
                    ogs_info("UE SUPI[%s] DNN[%s] IPv4[%s] IPv6[%s]",
                        smf_ue->supi, sess->session.name,
                        sess->ipv4 ?
                            OGS_INET_NTOP(&sess->ipv4->addr, buf1) : "",
                        sess->ipv6 ?
                            OGS_INET6_NTOP(&sess->ipv6->addr, buf2) : "");
                    ogs_assert(OGS_OK ==
                            smf_5gc_pfcp_send_session_establishment_request(
                                sess, NULL,
                                OGS_PFCP_CREATE_RESTORATION_INDICATION));
                }
            }
        }
    }
}

/* The MBS sessions of an MB-UPF that has restarted and has lost them are restored at it (TS 23.527 V19.5.0 clause 8.2.2,
 * smf_mbs_sess_restore_n4mb()). One that cannot be restored is released locally (smf_mbs_sess_release_lost()): the
 * subscribers are told that a broadcast MBS session has ended, every AMF that holds a context of it is told, and the TMGI/SSM
 * become free again. */
static void pfcp_mbs_restoration(ogs_pfcp_node_t *node)
{
    smf_mbs_sess_t *mbs_sess = NULL, *next_mbs_sess = NULL;

    ogs_assert(node);

    ogs_list_for_each_safe(&smf_self()->smf_mbs_sess_list, next_mbs_sess, mbs_sess) {
        smf_mbs_upf_t *upf = smf_mbs_sess_upf_of_node(mbs_sess, node);

        if (!upf)
            continue;

        if (mbs_sess->release_triggered) {
            /* Already being torn down via an explicit release in flight -- don't double-release. */
            continue;
        }

        /* an N4mb Session Establishment Request in flight is sent again until this MB-UPF answers it, and a Create that
         * waits for the PCF or the CHF has not sent it yet: there is nothing to restore */
        if (!upf->upf_n4mb_seid)
            continue;

        /* a restoration that cannot be started: nothing is left to tell the UPF (no valid N4mb session exists there), and
         * the TMGI/SSM become free again */
        if (smf_mbs_sess_restore_n4mb(upf) == OGS_OK)
            continue;

        smf_mbs_sess_release_lost(mbs_sess);
    }
}

static void reselect_upf(ogs_pfcp_node_t *node)
{
    smf_ue_t *smf_ue = NULL;
    ogs_pfcp_node_t *iter = NULL;

    ogs_assert(node);

    if (node->restoration_required == true) {
        ogs_error("UPF has already been restarted");
        return;
    }

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, iter) {
        if (iter == node)
            continue;
        if (OGS_FSM_CHECK(&iter->sm, smf_pfcp_state_associated))
            break;
    }

    if (iter == NULL) {
        ogs_error("No UPF available");
        return;
    }

    ogs_list_for_each(&smf_self()->smf_ue_list, smf_ue) {
        smf_sess_t *sess = NULL, *next_sess = NULL;

        ogs_list_for_each_safe(&smf_ue->sess_list, next_sess, sess) {

            if (node == sess->pfcp_node) {
                if (sess->epc) {
                    ogs_error("[%s:%s] EPC restoration is not implemented",
                            smf_ue->imsi_bcd, sess->session.name);
                } else {
                    smf_trigger_session_release(
                            sess, NULL,
                            OGS_PFCP_DELETE_TRIGGER_SMF_INITIATED);
                }
            }
        }
    }
}

static void node_timeout(ogs_pfcp_xact_t *xact, void *data)
{
    int rv;

    smf_event_t *e = NULL;
    uint8_t type;

    ogs_assert(xact);
    type = xact->seq[0].type;

    switch (type) {
    case OGS_PFCP_HEARTBEAT_REQUEST_TYPE:
        ogs_assert(data);

        e = smf_event_new(SMF_EVT_N4_NO_HEARTBEAT);
        e->pfcp_node = data;

        rv = ogs_queue_push(ogs_app()->queue, e);
        if (rv != OGS_OK) {
            ogs_error("ogs_queue_push() failed:%d", (int)rv);
            ogs_event_free(e);
        }
        break;
    case OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE:
        break;
    default:
        ogs_error("Not implemented [type:%d]", type);
        break;
    }
}
