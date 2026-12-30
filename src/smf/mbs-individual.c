/*
 * 5G-MAG Reference Tools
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
#include "gsm-build.h"
#include "gsm-command.h"
#include "ngap-build.h"
#include "n4mb-build.h"
#include "mbs-join.h"
#include "mbs-location.h"
#include "mbs-n19mb.h"
#include "mbs-individual.h"
#include "iptv.h"
#include "pdu-charging.h"

/* A 5GC PDU session whose UPF and NG-RAN node are of this SMF.
 *
 * [Not implemented] Jaime (UPV): the PDU sessions of home routed roaming: TS 23.247 V19.3.0 gives the join and the traffic
 * delivery for the SMF that has both the PDU session anchor and the NG-RAN node, and no procedure between a V-SMF and an
 * H-SMF. */
static bool is_served_here(smf_sess_t *sess)
{
    return !sess->epc && sess->pfcp_node &&
        !HOME_ROUTED_ROAMING_IN_VSMF(sess) && !HOME_ROUTED_ROAMING_IN_HSMF(sess);
}

static bool user_plane_is_active(smf_sess_t *sess)
{
    return !sess->awaits_first_setup && sess->up_cnx_state != OpenAPI_up_cnx_state_DEACTIVATED &&
        sess->up_cnx_state != OpenAPI_up_cnx_state_ACTIVATING;
}

static bool ran_supports_mbs(smf_ran_mbs_support_e support)
{
    return support == SMF_RAN_MBS_SUPPORTED || support == SMF_RAN_MBS_SUPPORTED_IN_RRC_INACTIVE;
}

static bool upf_lacks_something(smf_sess_t *sess);

static bool has_rules(smf_sess_t *sess)
{
    smf_mbs_assoc_t *assoc = NULL;
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_list_for_each(&sess->mbs_assoc_list, assoc)
        ogs_list_for_each(&assoc->flow_list, flow)
            if (flow->pdr)
                return true;
    return false;
}

/* === What goes with the join and the leave ============================ */

void smf_mbs_individual_prepare(smf_sess_t *sess, ogs_list_t *mbs_nas_session_info_list)
{
    smf_mbs_nas_session_info_t *info = NULL;

    ogs_assert(sess);
    ogs_assert(mbs_nas_session_info_list);

    ogs_list_for_each(mbs_nas_session_info_list, info) {
        smf_mbs_sess_t *mbs_sess = NULL, *joined = NULL;

        if (!info->recognized || !info->mbs_sess_found)
            continue;
        if (info->operation == SMF_MBS_NAS_OPERATION_LEAVE) {
            smf_mbs_nas_session_info_t join = *info;
            smf_mbs_assoc_t *assoc = NULL;

            join.operation = SMF_MBS_NAS_OPERATION_JOIN;
            join.accepted = true;
            assoc = smf_mbs_assoc_find_by_info(sess, &join);
            if (assoc)
                smf_mbs_assoc_leave(assoc);
            continue;
        }
        mbs_sess = info->accepted ? smf_mbs_sess_find_by_tmgi_and_area(&info->tmgi,
                info->has_area_session_id, info->area_session_id) : NULL;
        if (!mbs_sess)
            continue;
        joined = smf_mbs_sess_find_joined_by_tmgi(&info->tmgi, sess->id);
        if (joined && joined != mbs_sess)
            smf_mbs_assoc_move(sess, joined, mbs_sess);
        else
            smf_mbs_assoc_set(sess, mbs_sess);
    }
}

void smf_mbs_individual_signalled(smf_sess_t *sess, ogs_list_t *mbs_nas_session_info_list, bool ue, bool ran)
{
    smf_mbs_nas_session_info_t *info = NULL;

    ogs_assert(sess);
    ogs_assert(mbs_nas_session_info_list);

    ogs_list_for_each(mbs_nas_session_info_list, info) {
        smf_mbs_assoc_t *assoc = smf_mbs_assoc_find_by_info(sess, info);

        if (!assoc)
            continue;
        /* TS 23.247 V19.3.0 clause 7.2.3.2: the UPF goes on until the NG-RAN node, which gets the MBS session now, answers */
        if (ran && !assoc->leaving && !assoc->ran_informed && ran_supports_mbs(sess->ran_mbs_support) && has_rules(sess))
            sess->mbs_individual_until_ran_answers = true;
        smf_mbs_assoc_signalled(sess, assoc, ue, ran);
    }
    smf_mbs_assoc_clean(sess);
}

/* === The UE and the NG-RAN ============================================ */

static bool ue_lacks_something(smf_mbs_assoc_t *assoc)
{
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_list_for_each(&assoc->flow_list, flow)
        if (flow->in_ue == flow->removing || flow->changed_in_ue)
            return true;
    return false;
}

static bool ran_lacks_something(smf_sess_t *sess, smf_mbs_assoc_t *assoc)
{
    smf_mbs_assoc_flow_t *flow = NULL;

    /* TS 23.247 V19.3.0 clause 7.2.3.2: after the handover from an NG-RAN node without MBS to one with MBS, the SMF gives the MBS
     * session information to the NG-RAN with the modification of the PDU session */
    if (!assoc->leaving && (!assoc->ran_informed || assoc->ran_lacks_assistance_info) && ran_supports_mbs(sess->ran_mbs_support))
        return true;
    ogs_list_for_each(&assoc->flow_list, flow)
        if (smf_mbs_assoc_flow_to_add_in_ran(sess, assoc, flow) || smf_mbs_assoc_flow_to_release_in_ran(sess, assoc, flow))
            return true;
    return false;
}

/* The PDU session modification with what the UE and the NG-RAN lack of the MBS sessions */
static void send_modification(smf_sess_t *sess)
{
    smf_mbs_assoc_t *assoc = NULL;
    smf_n1_n2_message_transfer_param_t param;
    ogs_list_t list;
    bool ue = false, ran = false;

    ogs_list_init(&list);
    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        smf_mbs_nas_session_info_t *info = NULL;
        bool ue_of_this = ue_lacks_something(assoc), ran_of_this = ran_lacks_something(sess, assoc);

        if (!ue_of_this && !ran_of_this)
            continue;
        ue |= ue_of_this;
        ran |= ran_of_this;

        info = ogs_calloc(1, sizeof(*info));
        ogs_assert(info);
        smf_mbs_nas_session_info_set_tmgi(info, &assoc->tmgi);
        info->operation = assoc->leaving ? SMF_MBS_NAS_OPERATION_LEAVE : SMF_MBS_NAS_OPERATION_JOIN;
        info->mbs_sess_found = true;
        info->accepted = true;
        info->has_area_session_id = assoc->has_area_session_id;
        info->area_session_id = assoc->area_session_id;
        ogs_list_add(&list, &info->lnode);
    }
    if (!ue && !ran)
        return;

    memset(&param, 0, sizeof(param));
    param.state = SMF_NETWORK_REQUESTED_PDU_SESSION_MODIFICATION;
    if (ue) {
        param.n1smbuf = gsm_build_pdu_session_modification_command_mbs_flows(sess, &list);
        ogs_assert(param.n1smbuf);
    }
    if (ran) {
        param.n2smbuf = ngap_build_pdu_session_resource_modify_request_transfer_mbs(sess, &list);
        ogs_assert(param.n2smbuf);
    }
    ogs_info("[%d] QoS flows of the MBS sessions: PDU Session Modification sent [UE:%d NG-RAN:%d]", sess->psi, ue, ran);
    smf_gsm_command_send(sess, NULL, &param);

    smf_mbs_individual_signalled(sess, &list, ue, ran);
    smf_mbs_nas_session_info_list_free(&list);
}

void smf_mbs_individual_update(smf_sess_t *sess)
{
    smf_mbs_assoc_t *assoc = NULL;

    ogs_assert(sess);

    smf_mbs_location_update(sess);
    smf_iptv_update(sess);
    if (!is_served_here(sess))
        return;

    smf_mbs_assoc_sync(sess);
    if (sess->up_cnx_state == OpenAPI_up_cnx_state_DEACTIVATED) {
        /* no NG-RAN node holds the PDU session, until its set up */
        ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
            smf_mbs_assoc_flow_t *flow = NULL;

            assoc->ran_informed = false;
            assoc->ran_lacks_assistance_info = false;
            assoc->in_setup_request = false;
            ogs_list_for_each(&assoc->flow_list, flow) {
                flow->ran = SMF_MBS_FLOW_NOT_IN_RAN;
                flow->changed_in_ran = false;
                flow->in_setup_request = false;
            }
        }
        sess->ran_mbs_support = SMF_RAN_MBS_UNKNOWN;
        sess->mbs_individual_until_ran_answers = false;
    }
    if (user_plane_is_active(sess))
        send_modification(sess);
    if (upf_lacks_something(sess))
        smf_5gc_pfcp_send_mbs_individual_request(sess);
    smf_pdu_charging_update(sess);
    smf_mbs_assoc_clean(sess);
}

void smf_mbs_individual_session_changed(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL, *next = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each_safe(&mbs_sess->joined_sess_list, next, join) {
        smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);
        smf_mbs_assoc_t *assoc = sess ? smf_mbs_assoc_find(sess, mbs_sess) : NULL;
        smf_mbs_assoc_flow_t *flow = NULL;

        if (!sess)
            continue;
        /* [Implementation-defined] Jaime (UPV): a QoS flow that the NG-RAN or the UPF refused is asked for again when the MBS
         * session changes, and with each set up and handover of the PDU session; meanwhile the UE keeps it, without data */
        if (assoc) {
            if (assoc->ran_refused)
                assoc->ran_informed = false;
            ogs_list_for_each(&assoc->flow_list, flow) {
                if (flow->ran == SMF_MBS_FLOW_REFUSED_BY_RAN)
                    flow->ran = SMF_MBS_FLOW_NOT_IN_RAN;
                flow->refused_by_upf = false;
            }
        }
        smf_mbs_individual_update(sess);
    }
}

/* TS 23.247 V19.3.0 clause 7.4.1: “When 5GS to EPS mobility is complete, if there is pending request of removing a UE from a released MBS Session (see step 2 of clause 7.2.2.3), the pending request is also removed locally.” */
void smf_mbs_individual_moved_to_eps(smf_sess_t *sess)
{
    smf_mbs_assoc_t *assoc = NULL;

    ogs_assert(sess);

    if (smf_mbs_num_sessions_joined_by(sess->id))
        ogs_info("[%d] The UE moved to EPS: the PDU session leaves its MBS sessions", sess->psi);
    smf_mbs_leave_all(sess->id);
    smf_mbs_nas_session_info_list_free(&sess->mbs_request_list);
    smf_mbs_nas_session_info_list_free(&sess->mbs_removal_list);
    smf_mbs_nas_session_info_list_free(&sess->mbs_removal_sent_list);
    sess->mbs_area_session_changed = false;
    sess->mbs_individual_until_ran_answers = false;
    sess->ran_mbs_support = SMF_RAN_MBS_UNKNOWN;
    ogs_list_for_each(&sess->mbs_assoc_list, assoc)
        smf_mbs_assoc_leave_locally(assoc);
    smf_mbs_individual_update(sess);
}

static bool has_assistance_info(smf_sess_t *sess, smf_mbs_assoc_t *assoc)
{
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(assoc->mbs_sess_id);

    return smf_ue && mbs_sess && smf_ue_has_mbs_assistance_info(smf_ue, &assoc->tmgi, mbs_sess->ssm);
}

/* TS 23.247 V19.3.0 clause 7.2.9: “If the MBS Assistance Information becomes available in the UDM, the UDM performs procedure of Session Management Subscriber Data Update Notification to SMF as specified in clause 4.5.2 of TS 23.502 [6] per subscription data change notification requested by the SMF.”
 *
 * [Implementation-defined] Jaime (UPV): the NG-RAN is told at once, when it has multicast reception in RRC_INACTIVE: another node
 * ignores the information. That it is no longer there is not told: the IE of TS 38.413 V19.4.0 clause 9.3.1.263 only has the
 * value "true", and a node gets the MBS session without it at the next set up of the PDU session. */
void smf_mbs_individual_take_subscription_data(smf_ue_t *smf_ue, OpenAPI_mbs_subscription_data_t *data)
{
    smf_sess_t *sess = NULL;
    smf_mbs_assoc_t *assoc = NULL;

    ogs_assert(smf_ue);
    ogs_assert(data);

    ogs_list_for_each(&smf_ue->sess_list, sess)
        ogs_list_for_each(&sess->mbs_assoc_list, assoc)
            if (!has_assistance_info(sess, assoc))
                assoc->ran_lacks_assistance_info = true;

    if (smf_ue->mbs_subscription_data)
        OpenAPI_mbs_subscription_data_free(smf_ue->mbs_subscription_data);
    smf_ue->mbs_subscription_data = data;
    smf_ue->mbs_subscription_data_valid = true;

    ogs_list_for_each(&smf_ue->sess_list, sess) {
        bool lacks = false;

        ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
            if (sess->ran_mbs_support != SMF_RAN_MBS_SUPPORTED_IN_RRC_INACTIVE || !has_assistance_info(sess, assoc))
                assoc->ran_lacks_assistance_info = false;
            lacks |= assoc->ran_lacks_assistance_info;
        }
        if (lacks)
            smf_mbs_individual_update(sess);
    }
}

/* === The answers of the NG-RAN ======================================== */

static bool has_qfi(const smf_mbs_qfi_list_t *list, uint8_t qfi)
{
    int i;

    for (i = 0; i < list->num; i++)
        if (list->qfi[i] == qfi)
            return true;
    return false;
}

/* A node without MBS tells nothing: that is known when it had the MBS sessions of the PDU session to answer (\p asked) */
static smf_ran_mbs_support_e support_told(smf_ran_mbs_support_e support, bool asked)
{
    return support == SMF_RAN_MBS_NOT_SUPPORTED && !asked ? SMF_RAN_MBS_UNKNOWN : support;
}

/* TS 38.413 V19.4.0 clause 8.2.3.2: “For a PDU session or a QoS flow which failed to be modified, the NG-RAN node shall fall back to the configuration of the PDU session or the QoS flow as it was configured prior to the reception of the PDU SESSION RESOURCE MODIFY REQUEST message.” */
static void refused_by_ran(smf_sess_t *sess, smf_mbs_assoc_flow_t *flow)
{
    ogs_warn("[%d] The NG-RAN refused %s the QoS flow [%d] of the QoS flow [%d] of an MBS session", sess->psi,
            flow->modified_in_ran ? "to modify" : "to add", flow->qfi, flow->mbs.qfi);
    flow->ran = flow->modified_in_ran ? SMF_MBS_FLOW_IN_RAN : SMF_MBS_FLOW_REFUSED_BY_RAN;
}

static bool set_up_with_mbs_sessions(smf_sess_t *sess)
{
    smf_mbs_assoc_t *assoc = NULL;

    ogs_list_for_each(&sess->mbs_assoc_list, assoc)
        if (assoc->in_setup_request)
            return true;
    return false;
}

/* After a set up of the PDU session in it */
static void in_new_ran_node(smf_sess_t *sess, smf_mbs_assoc_t *assoc, smf_mbs_assoc_flow_t *flow, bool accepted)
{
    flow->refused_by_upf = false;
    if (accepted) {
        flow->ran = SMF_MBS_FLOW_IN_RAN;
    } else if (!flow->in_setup_request) {
        flow->ran = SMF_MBS_FLOW_NOT_IN_RAN;
    } else if (ran_supports_mbs(sess->ran_mbs_support)) {
        /* it has the QoS flow without resources, and need not name it */
        flow->ran = SMF_MBS_FLOW_SENT_TO_RAN;
    } else {
        ogs_warn("[%d] The NG-RAN did not set up the QoS flow [%d] of the QoS flow [%d] of an MBS session", sess->psi, flow->qfi,
                flow->mbs.qfi);
        flow->ran = SMF_MBS_FLOW_REFUSED_BY_RAN;
    }
    flow->in_setup_request = false;
}

void smf_mbs_individual_ran_setup(smf_sess_t *sess, smf_ran_mbs_support_e support, const smf_mbs_qfi_list_t *accepted)
{
    smf_mbs_assoc_t *assoc = NULL;
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_assert(sess);
    ogs_assert(accepted);

    sess->awaits_first_setup = false;
    sess->mbs_individual_until_ran_answers = false;
    sess->ran_mbs_support = support_told(support, set_up_with_mbs_sessions(sess));
    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        assoc->ran_informed = assoc->in_setup_request;
        assoc->in_setup_request = false;
        ogs_list_for_each(&assoc->flow_list, flow)
            in_new_ran_node(sess, assoc, flow, has_qfi(accepted, flow->qfi));
    }
}

void smf_mbs_individual_ran_modified(smf_sess_t *sess, smf_ran_mbs_support_e support,
        const smf_mbs_qfi_list_t *accepted, const smf_mbs_qfi_list_t *failed)
{
    smf_mbs_assoc_t *assoc = NULL;
    smf_mbs_assoc_flow_t *flow = NULL;
    bool asked = false;

    ogs_assert(sess);
    ogs_assert(accepted);
    ogs_assert(failed);

    smf_mbs_assoc_ue_told(sess, true);
    sess->mbs_individual_until_ran_answers = false;
    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        asked |= assoc->ran_informed;
        assoc->ran_to_answer = false;
    }
    if (support != SMF_RAN_MBS_NOT_SUPPORTED || (sess->ran_mbs_support == SMF_RAN_MBS_UNKNOWN && asked))
        sess->ran_mbs_support = support;
    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        ogs_list_for_each(&assoc->flow_list, flow) {
            if (flow->ran != SMF_MBS_FLOW_SENT_TO_RAN)
                continue;
            if (has_qfi(accepted, flow->qfi)) {
                flow->ran = SMF_MBS_FLOW_IN_RAN;
            } else if (has_qfi(failed, flow->qfi)) {
                refused_by_ran(sess, flow);
            }
        }
    }
}

void smf_mbs_individual_ran_refused(smf_sess_t *sess)
{
    smf_mbs_assoc_t *assoc = NULL;
    smf_mbs_assoc_flow_t *flow = NULL;
    bool mbs_session_refused = false;

    ogs_assert(sess);

    /* TS 23.502 V19.10.0 clause 4.3.3.2: “the SMF assumes that the NAS PDU, if provided in step 3, was not forwarded by NG-RAN to UE” */
    smf_mbs_assoc_ue_told(sess, false);
    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        assoc->ran_refused = assoc->ran_to_answer;
        mbs_session_refused |= assoc->ran_refused;
        assoc->ran_to_answer = false;
        ogs_list_for_each(&assoc->flow_list, flow)
            if (flow->ran == SMF_MBS_FLOW_SENT_TO_RAN)
                refused_by_ran(sess, flow);
    }
    /* a node without the MBS session that it was given has no shared delivery of it: the UPF goes on */
    if (!mbs_session_refused)
        sess->mbs_individual_until_ran_answers = false;
}

void smf_mbs_individual_path_switched(smf_sess_t *sess, smf_ran_mbs_support_e support, const smf_mbs_qfi_list_t *accepted)
{
    smf_mbs_assoc_t *assoc = NULL;
    smf_mbs_assoc_flow_t *flow = NULL;
    bool from_mbs = false;

    ogs_assert(sess);
    ogs_assert(accepted);

    from_mbs = ran_supports_mbs(sess->ran_mbs_support);
    /* TS 23.247 V19.3.0 clause 7.2.3.8.1: “For Xn-based handover or Connection Resume towards an target RAN node that supports MBS multicast with reception in RRC_INACTIVE state, if the source RAN does not support MBS multicast with reception in RRC_INACTIVE state, after successful handover the SMF triggers a modification of the associated PDU Session and provides the MBS Assistance Information in N2 SM Information.” */
    if (support == SMF_RAN_MBS_SUPPORTED_IN_RRC_INACTIVE && sess->ran_mbs_support != SMF_RAN_MBS_SUPPORTED_IN_RRC_INACTIVE)
        ogs_list_for_each(&sess->mbs_assoc_list, assoc)
            assoc->ran_lacks_assistance_info = has_assistance_info(sess, assoc);
    sess->ran_mbs_support = support_told(support, !ogs_list_empty(&sess->mbs_assoc_list));
    sess->mbs_individual_until_ran_answers = false;
    /* between two NG-RAN nodes with MBS, the source gave the target what it had of the MBS sessions */
    if (from_mbs && ran_supports_mbs(support))
        return;
    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        /* the source had nothing of the MBS sessions to give */
        if (!from_mbs)
            assoc->ran_informed = false;
        ogs_list_for_each(&assoc->flow_list, flow) {
            /* one that the target does not go on with is asked for once more */
            flow->ran = has_qfi(accepted, flow->qfi) ? SMF_MBS_FLOW_IN_RAN : SMF_MBS_FLOW_NOT_IN_RAN;
            flow->changed_in_ran = false;
            flow->refused_by_upf = false;
        }
    }
}

void smf_mbs_individual_handover_prepared(smf_sess_t *sess, smf_ran_mbs_support_e support, const smf_mbs_qfi_list_t *accepted)
{
    smf_mbs_assoc_t *assoc = NULL;
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_assert(sess);
    ogs_assert(accepted);

    sess->handover.mbs_support_known = true;
    sess->handover.ran_mbs_support = support_told(support, set_up_with_mbs_sessions(sess));
    ogs_list_for_each(&sess->mbs_assoc_list, assoc)
        ogs_list_for_each(&assoc->flow_list, flow)
            flow->in_target_ran = has_qfi(accepted, flow->qfi);
}

void smf_mbs_individual_handover_completed(smf_sess_t *sess)
{
    smf_mbs_assoc_t *assoc = NULL;
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_assert(sess);

    if (!sess->handover.mbs_support_known)
        return;
    sess->handover.mbs_support_known = false;
    sess->ran_mbs_support = sess->handover.ran_mbs_support;
    sess->mbs_individual_until_ran_answers = false;
    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        assoc->ran_informed = assoc->in_setup_request;
        assoc->in_setup_request = false;
        ogs_list_for_each(&assoc->flow_list, flow) {
            in_new_ran_node(sess, assoc, flow, flow->in_target_ran);
            flow->in_target_ran = false;
        }
    }
}

void smf_mbs_individual_handover_cancelled(smf_sess_t *sess)
{
    smf_mbs_assoc_t *assoc = NULL;
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_assert(sess);

    sess->handover.mbs_support_known = false;
    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        assoc->in_setup_request = false;
        ogs_list_for_each(&assoc->flow_list, flow) {
            flow->in_setup_request = false;
            flow->in_target_ran = false;
        }
    }
}

/* === N4 =============================================================== */

static bool ref_of(smf_mbs_sess_t *mbs_sess, ogs_pfcp_mbs_ref_t *ref)
{
    ogs_pfcp_mbs_session_identifier_t id;

    if (!smf_n4mb_mbs_session_identifier(mbs_sess, &id))
        return false;
    ogs_pfcp_mbs_ref_set(ref, &id, mbs_sess->location_dependent, mbs_sess->area_session_id);
    return true;
}

/* The low layer SSM of the MB-UPF is used, when the MB-UPF gave one; else the data comes by unicast */
static bool by_multicast(smf_mbs_sess_t *mbs_sess)
{
    return smf_self()->mbs_n19mb_multicast &&
        (mbs_sess->upf->ll_ssm.dest_ip_addr.ipv4 || mbs_sess->upf->ll_ssm.dest_ip_addr.ipv6);
}

/* What the UPF is to do with the MBS QoS flow in the PDU session */
typedef enum { RULES_NONE, RULES_FORWARD, RULES_DROP } rules_e;

/* The deactivation removes the PDRs, but TS 29.244 V19.6.0 clause 5.34.3.2: “unless the SMF
 * decides to keep the UPF receiving MBS Session data from N19mb, in which case the PDR shall be associated with a FAR set to
 * drop packets”. Until the NG-RAN node has the associated QoS flows again after the activation, it goes on so. */
static rules_e rules_wanted(smf_sess_t *sess, smf_mbs_assoc_t *assoc, smf_mbs_assoc_flow_t *flow, smf_mbs_sess_t *mbs_sess)
{
    bool forwarded = flow->pdr && !flow->dropped, received = false;

    if (!mbs_sess || mbs_sess->release_triggered || assoc->leaving || flow->removing || assoc->outside ||
            flow->refused_by_upf || flow->far_refused || !smf_self()->mbs_individual_delivery)
        return RULES_NONE;
    if (!sess->pfcp_node->up_function_features.mbsn4 ||
            (!by_multicast(mbs_sess) && !sess->pfcp_node->up_function_features.ftup))
        return RULES_NONE;
    received = flow->pdr && smf_self()->mbs_keep_n19mb;
    if (!assoc->active)
        return received && !ran_supports_mbs(sess->ran_mbs_support) ? RULES_DROP : RULES_NONE;
    /* without user plane, the data that comes makes the UPF ask for it */
    if (!user_plane_is_active(sess) || sess->ran_mbs_support == SMF_RAN_MBS_UNKNOWN)
        return forwarded ? RULES_FORWARD : received ? RULES_DROP : RULES_NONE;
    if (ran_supports_mbs(sess->ran_mbs_support))
        return forwarded && sess->mbs_individual_until_ran_answers ? RULES_FORWARD : RULES_NONE;
    if (flow->ran == SMF_MBS_FLOW_IN_RAN || (forwarded && flow->ran == SMF_MBS_FLOW_SENT_TO_RAN))
        return RULES_FORWARD;
    return received && flow->ran != SMF_MBS_FLOW_REFUSED_BY_RAN ? RULES_DROP : RULES_NONE;
}

static bool far_is_wanted(smf_mbs_assoc_flow_t *flow, rules_e wanted)
{
    return flow->dropped == (wanted == RULES_DROP);
}

static bool rules_are_of(smf_mbs_assoc_flow_t *flow, smf_mbs_sess_t *mbs_sess)
{
    ogs_pfcp_mbs_ref_t ref;

    return ref_of(mbs_sess, &ref) && ogs_pfcp_mbs_ref_equal(&flow->pdr->mbs, &ref);
}

static bool has_rules_of(smf_mbs_assoc_t *assoc, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_list_for_each(&assoc->flow_list, flow)
        if (flow->pdr && rules_are_of(flow, mbs_sess))
            return true;
    return false;
}

/* [Implementation-defined] Jaime (UPV): a UPF is told in the PFCP session of one of the PDU sessions, since its reception over
 * N19mb is of the MBS session */
void smf_mbs_individual_multicast_changed(smf_mbs_sess_t *mbs_sess)
{
    ogs_pfcp_node_t *upf = NULL;

    ogs_assert(mbs_sess);

    if (!by_multicast(mbs_sess))
        return;
    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, upf) {
        smf_mbs_join_t *join = NULL;

        ogs_list_for_each(&mbs_sess->joined_sess_list, join) {
            smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);
            smf_mbs_assoc_t *assoc = sess && sess->pfcp_node == upf ? smf_mbs_assoc_find(sess, mbs_sess) : NULL;

            if (!assoc || !has_rules_of(assoc, mbs_sess))
                continue;
            assoc->multicast_changed = true;
            smf_5gc_pfcp_send_mbs_individual_request(sess);
            break;
        }
    }
}

static bool upf_lacks_something(smf_sess_t *sess)
{
    smf_mbs_assoc_t *assoc = NULL;
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(assoc->mbs_sess_id);

        ogs_list_for_each(&assoc->flow_list, flow) {
            rules_e wanted = rules_wanted(sess, assoc, flow, mbs_sess);

            if ((wanted != RULES_NONE) != (flow->pdr != NULL) || flow->changed_in_upf ||
                    (flow->pdr && (!rules_are_of(flow, mbs_sess) || !far_is_wanted(flow, wanted))))
                return true;
        }
    }
    return false;
}

static void n19mb_transport_of(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, smf_mbs_assoc_flow_t *flow, bool known)
{
    smf_mbs_n19mb_t *n19mb = known ? smf_mbs_n19mb_find(mbs_sess, sess->pfcp_node) : NULL;
    ogs_pfcp_pdr_t *pdr = flow->pdr;

    memset(&pdr->f_teid, 0, sizeof(pdr->f_teid));
    pdr->f_teid_len = 0;
    flow->with_known_tunnel = false;
    if (by_multicast(mbs_sess))
        return;
    if (n19mb) {
        pdr->f_teid = n19mb->f_teid;
        pdr->f_teid_len = n19mb->f_teid_len;
        flow->with_known_tunnel = true;
    } else {
        pdr->f_teid.ipv4 = 1;
        pdr->f_teid.ipv6 = 1;
        pdr->f_teid.ch = 1;
        pdr->f_teid_len = 1;
    }
}

/* TS 29.244 V19.6.0 clause 5.34.3.2: a PDR for the QoS flow of the MBS session, with the FAR of the PDU session towards the
 * NG-RAN node, and a QER that gives the packets the QFI of the associated QoS flow. Returns false when the PFCP session has no
 * identifiers left. */
static bool add_rules(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, smf_mbs_assoc_flow_t *flow)
{
    smf_bearer_t *qos_flow = smf_default_bearer_in_sess(sess);
    ogs_pfcp_mbs_ref_t ref;

    if (!qos_flow || !qos_flow->dl_far || !qos_flow->dl_pdr || !ref_of(mbs_sess, &ref))
        return false;
    /* the PDRs that the forwarding of data in a handover may need are left */
    if (ogs_pfcp_pdr_avail(&sess->pfcp) <= ogs_list_count(&sess->bearer_list) ||
            !ogs_pool_avail(&sess->pfcp.qer_id_pool) || !ogs_pool_avail(&sess->pfcp.urr_id_pool)) {
        ogs_warn("[%d] MBS Session[%d]: no PFCP rules are left for its QoS flow [%d]", sess->psi, mbs_sess->index, flow->mbs.qfi);
        return false;
    }

    flow->pdr = ogs_pfcp_pdr_add(&sess->pfcp);
    ogs_assert(flow->pdr);
    flow->pdr->apn = ogs_strdup(sess->session.name);
    ogs_assert(flow->pdr->apn);
    flow->pdr->precedence = qos_flow->dl_pdr->precedence;
    flow->pdr->src_if = OGS_PFCP_INTERFACE_CORE;
    flow->pdr->mbs = ref;
    flow->pdr->qfi = flow->mbs.qfi;
    ogs_pfcp_pdr_associate_far(flow->pdr, qos_flow->dl_far);

    flow->qer = ogs_pfcp_qer_add(&sess->pfcp);
    ogs_assert(flow->qer);
    flow->qer->qfi = flow->qfi;
    if (flow->mbs.gbr) {
        flow->qer->mbr.downlink = flow->mbs.mfbr;
        flow->qer->gbr.downlink = flow->mbs.gfbr;
    }
    ogs_pfcp_pdr_associate_qer(flow->pdr, flow->qer);

    flow->urr = ogs_pfcp_urr_add(&sess->pfcp);
    ogs_assert(flow->urr);
    flow->urr->meas_method = OGS_PFCP_MEASUREMENT_METHOD_VOLUME;
    flow->urr->rep_triggers.volume_threshold = 1;
    flow->urr->vol_threshold.tovol = 1;
    flow->urr->vol_threshold.total_volume = 1024*1024*100;
    ogs_pfcp_pdr_associate_urr(flow->pdr, flow->urr);
    return true;
}

/* The FAR of the PDU session that drops the data of its inactive MBS sessions, made if there is none; NULL when the PFCP session
 * has no identifier left */
static ogs_pfcp_far_t *far_that_drops(smf_sess_t *sess)
{
    ogs_pfcp_far_t *far = ogs_pfcp_far_find(&sess->pfcp, sess->mbs_drop_far_id);

    if (far)
        return far;
    if (!ogs_pool_avail(&sess->pfcp.far_id_pool))
        return NULL;
    far = ogs_pfcp_far_add(&sess->pfcp);
    ogs_assert(far);
    far->apn = ogs_strdup(sess->session.name);
    ogs_assert(far->apn);
    far->dst_if = OGS_PFCP_INTERFACE_ACCESS;
    far->apply_action = OGS_PFCP_APPLY_ACTION_DROP;
    sess->mbs_drop_far_id = far->id;
    return far;
}

/* The PDR goes to the FAR that drops or comes back to that of the PDU session. Returns false when it cannot. */
static bool change_far(smf_sess_t *sess, smf_mbs_assoc_flow_t *flow, rules_e wanted, uint32_t xid,
        ogs_pfcp_tlv_update_pdr_t *update, ogs_pfcp_tlv_create_far_t *create)
{
    smf_bearer_t *qos_flow = smf_default_bearer_in_sess(sess);
    bool known = ogs_pfcp_far_find(&sess->pfcp, sess->mbs_drop_far_id) != NULL;
    ogs_pfcp_far_t *far = wanted == RULES_DROP ? far_that_drops(sess) : qos_flow ? qos_flow->dl_far : NULL;

    if (!far)
        return false;
    if (wanted == RULES_DROP && !known) {
        ogs_pfcp_build_create_far(create, 0, far);
        sess->mbs_drop_far_xid = xid;
    }
    flow->far_xid = xid;
    ogs_pfcp_pdr_associate_far(flow->pdr, far);
    flow->dropped = wanted == RULES_DROP;
    update->presence = 1;
    update->pdr_id.presence = 1;
    update->pdr_id.u16 = flow->pdr->id;
    update->far_id.presence = 1;
    update->far_id.u32 = far->id;
    return true;
}

/* No PDR has the FAR that drops: it goes too */
static void remove_far_that_drops(smf_sess_t *sess, ogs_pfcp_tlv_remove_far_t *remove)
{
    ogs_pfcp_far_t *far = ogs_pfcp_far_find(&sess->pfcp, sess->mbs_drop_far_id);
    ogs_pfcp_pdr_t *pdr = NULL;

    if (!far)
        return;
    ogs_list_for_each(&sess->pfcp.pdr_list, pdr)
        if (pdr->far == far)
            return;
    remove->presence = 1;
    remove->far_id.presence = 1;
    remove->far_id.u32 = far->id;
    ogs_pfcp_far_remove(far);
    sess->mbs_drop_far_id = 0;
}

/* The UPF did not take the request that created it */
static void forget_far_that_drops(smf_sess_t *sess)
{
    smf_bearer_t *qos_flow = smf_default_bearer_in_sess(sess);
    ogs_pfcp_far_t *far = ogs_pfcp_far_find(&sess->pfcp, sess->mbs_drop_far_id);
    ogs_pfcp_pdr_t *pdr = NULL;

    if (!far)
        return;
    ogs_list_for_each(&sess->pfcp.pdr_list, pdr)
        if (pdr->far == far)
            pdr->far = qos_flow ? qos_flow->dl_far : NULL;
    ogs_pfcp_far_remove(far);
    sess->mbs_drop_far_id = 0;
}

static void control_information_of(smf_mbs_sess_t *mbs_sess, ogs_pfcp_mbs_n4_control_information_t *control)
{
    ogs_pfcp_multicast_transport_information_t *multicast = &control->multicast_transport;
    const ogs_ip_t *dest = &mbs_sess->upf->ll_ssm.dest_ip_addr, *src = &mbs_sess->upf->ll_ssm.src_ip_addr;

    memset(control, 0, sizeof(*control));
    ogs_assert(ref_of(mbs_sess, &control->ref));
    if (!by_multicast(mbs_sess))
        return;
    control->has_multicast_transport = true;
    multicast->c_teid = htobe32(mbs_sess->upf->c_teid);
    if (dest->ipv4) {
        multicast->ip_multicast_distribution_address.address_length = OGS_IPV4_LEN;
        multicast->ip_multicast_distribution_address.ipv4_addr = dest->addr;
        multicast->ip_source_address.address_length = OGS_IPV4_LEN;
        multicast->ip_source_address.ipv4_addr = src->addr;
    } else {
        multicast->ip_multicast_distribution_address.address_type = 1;
        multicast->ip_multicast_distribution_address.address_length = OGS_IPV6_LEN;
        memcpy(multicast->ip_multicast_distribution_address.ipv6_addr, dest->addr6, OGS_IPV6_LEN);
        multicast->ip_source_address.address_type = 1;
        multicast->ip_source_address.address_length = OGS_IPV6_LEN;
        memcpy(multicast->ip_source_address.ipv6_addr, src->addr6, OGS_IPV6_LEN);
    }
}

ogs_pkbuf_t *smf_mbs_individual_build_n4_request(uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact)
{
    ogs_pfcp_message_t *pfcp_message = NULL;
    ogs_pfcp_session_modification_request_t *req = NULL;
    ogs_pfcp_mbs_n4_control_information_t *control = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    smf_mbs_assoc_t *assoc = NULL;
    smf_mbs_assoc_flow_t *flow = NULL;
    int num_of_create = 0, num_of_remove = 0, num_of_update = 0, num_of_control = 0, num_of_far_change = 0;

    ogs_assert(sess);
    ogs_assert(xact);

    pfcp_message = ogs_calloc(1, sizeof(*pfcp_message));
    ogs_assert(pfcp_message);
    control = ogs_calloc(OGS_PFCP_MAX_MBS_SESSION_N4, sizeof(*control));
    ogs_assert(control);
    req = &pfcp_message->pfcp_session_modification_request;
    ogs_pfcp_pdrbuf_init();

    /* the rules that go first: their identifiers are free after the message is made, so that none of the new ones has them */
    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(assoc->mbs_sess_id);

        ogs_list_for_each(&assoc->flow_list, flow) {
            if (!flow->pdr || num_of_remove >= OGS_ARRAY_SIZE(req->remove_qer) ||
                    (rules_wanted(sess, assoc, flow, mbs_sess) && rules_are_of(flow, mbs_sess)))
                continue;
            req->remove_pdr[num_of_remove].presence = 1;
            req->remove_pdr[num_of_remove].pdr_id.presence = 1;
            req->remove_pdr[num_of_remove].pdr_id.u16 = flow->pdr->id;
            req->remove_qer[num_of_remove].presence = 1;
            req->remove_qer[num_of_remove].qer_id.presence = 1;
            req->remove_qer[num_of_remove].qer_id.u32 = flow->qer->id;
            req->remove_urr[num_of_remove].presence = 1;
            req->remove_urr[num_of_remove].urr_id.presence = 1;
            req->remove_urr[num_of_remove].urr_id.u32 = flow->urr->id;
            smf_pdu_charging_urr_removed(sess, &assoc->tmgi, flow->urr->id, xact->xid);
            num_of_remove++;
        }
    }

    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(assoc->mbs_sess_id);
        bool created = false;

        ogs_list_for_each(&assoc->flow_list, flow) {
            rules_e wanted = rules_wanted(sess, assoc, flow, mbs_sess);

            if (wanted == RULES_NONE)
                continue;
            if (flow->pdr) {
                if (rules_are_of(flow, mbs_sess) && !far_is_wanted(flow, wanted) &&
                        num_of_far_change < OGS_ARRAY_SIZE(req->update_pdr)) {
                    if (change_far(sess, flow, wanted, xact->xid, &req->update_pdr[num_of_far_change], &req->create_far[0]))
                        num_of_far_change++;
                    else
                        flow->far_refused = true;
                }
                if (rules_are_of(flow, mbs_sess) && flow->changed_in_upf && num_of_update < OGS_ARRAY_SIZE(req->update_qer)) {
                    bool was_gbr = flow->qer->mbr.downlink || flow->qer->gbr.downlink;

                    flow->qer->mbr.downlink = flow->mbs.gbr ? flow->mbs.mfbr : 0;
                    flow->qer->gbr.downlink = flow->mbs.gbr ? flow->mbs.gfbr : 0;
                    ogs_pfcp_build_update_qer(
                            &req->update_qer[num_of_update], num_of_update, flow->qer, OGS_PFCP_MODIFY_QOS_MODIFY);
                    if (was_gbr)
                        ogs_pfcp_build_remove_qer_bitrates(&req->update_qer[num_of_update], flow->qer);
                    num_of_update++;
                    flow->changed_in_upf = false;
                }
                continue;   /* the rules of another part go now, and those of this one are made once the UPF has answered */
            }
            if (num_of_create >= OGS_ARRAY_SIZE(req->create_qer) || (!created && num_of_control == OGS_PFCP_MAX_MBS_SESSION_N4))
                continue;
            if (!add_rules(sess, mbs_sess, flow)) {
                flow->refused_by_upf = true;
                continue;
            }
            n19mb_transport_of(sess, mbs_sess, flow, true);
            flow->n4_xid = xact->xid;
            ogs_pfcp_build_create_pdr(&req->create_pdr[num_of_create], num_of_create, flow->pdr);
            ogs_pfcp_build_create_qer(&req->create_qer[num_of_create], num_of_create, flow->qer);
            ogs_pfcp_build_create_urr(&req->create_urr[num_of_create], num_of_create, flow->urr);
            num_of_create++;
            created = true;
        }
        if ((created || (assoc->multicast_changed && mbs_sess)) && num_of_control < OGS_PFCP_MAX_MBS_SESSION_N4) {
            assoc->multicast_changed = false;
            control_information_of(mbs_sess, &control[num_of_control]);
            ogs_pfcp_build_mbs_n4_control_information(
                    &req->mbs_session_n4_control_information[num_of_control], &control[num_of_control]);
            num_of_control++;
        }
    }

    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        ogs_list_for_each(&assoc->flow_list, flow) {
            int i;

            for (i = 0; flow->pdr && i < num_of_remove; i++)
                if (req->remove_pdr[i].pdr_id.u16 == flow->pdr->id) {
                    smf_mbs_assoc_flow_remove_rules(flow);
                    break;
                }
        }
    }
    remove_far_that_drops(sess, &req->remove_far[0]);

    if (num_of_create || num_of_remove || num_of_update || num_of_control || num_of_far_change) {
        pfcp_message->h.type = type;
        pkbuf = ogs_pfcp_build_msg(pfcp_message);
        ogs_expect(pkbuf);
    }
    ogs_pfcp_pdrbuf_clear();
    ogs_free(control);
    ogs_free(pfcp_message);
    return pkbuf;
}

void smf_mbs_individual_restore_n4(smf_sess_t *sess, ogs_pfcp_tlv_mbs_session_n4_control_information_t *message,
        ogs_pfcp_mbs_n4_control_information_t *control)
{
    smf_mbs_assoc_t *assoc = NULL;
    int num = 0;

    ogs_assert(sess);
    ogs_assert(message);
    ogs_assert(control);

    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(assoc->mbs_sess_id);
        smf_mbs_assoc_flow_t *flow = NULL;
        bool restored = false;

        ogs_list_for_each(&assoc->flow_list, flow) {
            if (!flow->pdr)
                continue;
            if (!mbs_sess || !rules_are_of(flow, mbs_sess) || (!restored && num == OGS_PFCP_MAX_MBS_SESSION_N4)) {
                smf_mbs_assoc_flow_remove_rules(flow);
                continue;
            }
            n19mb_transport_of(sess, mbs_sess, flow, false);
            restored = true;
        }
        if (restored) {
            control_information_of(mbs_sess, &control[num]);
            ogs_pfcp_build_mbs_n4_control_information(&message[num], &control[num]);
            num++;
        }
    }
}

bool smf_mbs_individual_take_usage(smf_sess_t *sess, uint32_t xid, uint32_t urr_id, ogs_tlv_octet_t *volume_measurement)
{
    smf_mbs_assoc_t *assoc = NULL;
    ogs_pfcp_volume_measurement_t volume;
    uint64_t octets = 0;

    ogs_assert(sess);
    ogs_assert(volume_measurement);

    memset(&volume, 0, sizeof(volume));
    if (volume_measurement->len && ogs_pfcp_parse_volume_measurement(&volume, volume_measurement) != volume_measurement->len) {
        ogs_error("[%d] Invalid Volume Measurement of the URR [%d]", sess->psi, urr_id);
        return false;
    }
    octets = volume.dlvol ? volume.downlink_volume : 0;

    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        smf_mbs_assoc_flow_t *flow = NULL;

        ogs_list_for_each(&assoc->flow_list, flow)
            if (flow->urr && flow->urr->id == urr_id) {
                ogs_debug("[%d] %llu octets of the MBS session [%s] over the QoS flow [%d]", sess->psi,
                        (unsigned long long)octets, assoc->tmgi.mbs_service_id, flow->qfi);
                smf_pdu_charging_take_volume(sess, &assoc->tmgi, 0, 0, octets);
                return true;
            }
    }
    smf_pdu_charging_take_volume(sess, NULL, urr_id, xid, octets);
    return false;
}

void smf_mbs_individual_n4_answered(smf_sess_t *sess, uint32_t xid, bool accepted)
{
    smf_mbs_assoc_t *assoc = NULL;

    ogs_assert(sess);

    smf_pdu_charging_n4_answered(sess, xid);

    if (sess->mbs_drop_far_xid == xid) {
        sess->mbs_drop_far_xid = 0;
        if (!accepted)
            forget_far_that_drops(sess);
    }

    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(assoc->mbs_sess_id);
        smf_mbs_assoc_flow_t *flow = NULL;

        ogs_list_for_each(&assoc->flow_list, flow) {
            if (flow->pdr && flow->far_xid == xid) {
                flow->far_xid = 0;
                flow->far_refused = !accepted;
            }
            if (!flow->pdr || flow->n4_xid != xid)
                continue;
            flow->n4_xid = 0;
            if (accepted)
                continue;
            smf_mbs_assoc_flow_remove_rules(flow);
            /* the tunnel may have ended with a request that was on its way: another one is asked for */
            if (flow->with_known_tunnel && mbs_sess)
                smf_mbs_n19mb_forget(mbs_sess, sess->pfcp_node);
            else
                flow->refused_by_upf = true;
        }
    }
    smf_pdu_charging_update(sess);
}

void smf_mbs_individual_take_n4_information(smf_sess_t *sess, ogs_pfcp_tlv_mbs_session_n4_information_t *message)
{
    int i;

    ogs_assert(sess);
    ogs_assert(message);

    for (i = 0; i < OGS_PFCP_MAX_MBS_SESSION_N4 && message[i].presence; i++) {
        ogs_pfcp_mbs_n4_information_t info;
        smf_mbs_sess_t *mbs_sess = NULL;
        uint16_t offending_ie_value = 0;

        if (ogs_pfcp_parse_mbs_n4_information(&info, &message[i], &offending_ie_value) != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
            ogs_error("[%d] MBS Session N4 Information with an invalid IE [%d]", sess->psi, offending_ie_value);
            continue;
        }
        ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
            ogs_pfcp_mbs_ref_t ref;

            if (ref_of(mbs_sess, &ref) && ogs_pfcp_mbs_ref_equal(&ref, &info.ref))
                break;
        }
        /* that of an MBS session that ended meanwhile, with its tunnels */
        if (mbs_sess)
            smf_mbs_n19mb_take(mbs_sess, sess->pfcp_node, &info);
    }
}
