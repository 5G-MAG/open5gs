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

#include "mbs-assoc.h"
#include "mbs-join.h"

smf_mbs_assoc_t *smf_mbs_assoc_find(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_assoc_t *assoc = NULL;

    ogs_assert(sess);
    ogs_assert(mbs_sess);

    ogs_list_for_each(&sess->mbs_assoc_list, assoc)
        if (assoc->mbs_sess_id == mbs_sess->id && !assoc->leaving)
            return assoc;
    return NULL;
}

static bool same_tmgi(const ogs_tmgi_t *a, const ogs_tmgi_t *b)
{
    return a->mbs_service_id && b->mbs_service_id && ogs_strcasecmp(a->mbs_service_id, b->mbs_service_id) == 0 &&
        memcmp(&a->plmn_id, &b->plmn_id, sizeof(a->plmn_id)) == 0;
}

smf_mbs_assoc_t *smf_mbs_assoc_find_by_info(smf_sess_t *sess, const smf_mbs_nas_session_info_t *info)
{
    smf_mbs_assoc_t *assoc = NULL;

    ogs_assert(info);

    if (!sess || !info->recognized || !info->mbs_sess_found ||
            (info->operation == SMF_MBS_NAS_OPERATION_JOIN && !info->accepted))
        return NULL;
    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        if (assoc->leaving != (info->operation == SMF_MBS_NAS_OPERATION_LEAVE))
            continue;
        if (same_tmgi(&assoc->tmgi, &info->tmgi) &&
                (!info->has_area_session_id || !assoc->has_area_session_id ||
                 assoc->area_session_id == info->area_session_id))
            return assoc;
    }
    return NULL;
}

/* === The associated QoS flows ========================================= */

static bool same_qos(const smf_mbs_qos_flow_t *a, const smf_mbs_qos_flow_t *b)
{
    return a->five_qi == b->five_qi && a->arp_present == b->arp_present &&
        a->arp_priority_level == b->arp_priority_level && a->arp_may_preempt == b->arp_may_preempt &&
        a->arp_preemptable == b->arp_preemptable && a->gbr == b->gbr && a->mfbr == b->mfbr && a->gfbr == b->gfbr &&
        a->max_packet_loss_rate_present == b->max_packet_loss_rate_present &&
        a->max_packet_loss_rate == b->max_packet_loss_rate;
}

/* The values of the MBS QoS flow, without what belongs to the MBS session */
static void copy_qos(smf_mbs_qos_flow_t *to, const smf_mbs_qos_flow_t *from)
{
    memset(to, 0, sizeof(*to));
    to->qfi = from->qfi;
    to->five_qi = from->five_qi;
    to->arp_present = from->arp_present;
    to->arp_priority_level = from->arp_priority_level;
    to->arp_may_preempt = from->arp_may_preempt;
    to->arp_preemptable = from->arp_preemptable;
    to->gbr = from->gbr;
    to->mfbr = from->mfbr;
    to->gfbr = from->gfbr;
    to->max_packet_loss_rate_present = from->max_packet_loss_rate_present;
    to->max_packet_loss_rate = from->max_packet_loss_rate;
}

static smf_mbs_assoc_flow_t *flow_find_by_mbs_qfi(smf_mbs_assoc_t *assoc, uint8_t mbs_qfi)
{
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_list_for_each(&assoc->flow_list, flow)
        if (!flow->removing && flow->mbs.qfi == mbs_qfi)
            return flow;
    return NULL;
}

static int num_of_flows(smf_sess_t *sess)
{
    smf_mbs_assoc_t *assoc = NULL;
    int num = 0;

    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        smf_mbs_assoc_flow_t *flow = NULL;

        ogs_list_for_each(&assoc->flow_list, flow)
            if (!flow->removing)
                num++;
    }
    return num;
}

static bool flow_add(smf_sess_t *sess, smf_mbs_assoc_t *assoc, const smf_mbs_qos_flow_t *mbs_flow)
{
    smf_mbs_assoc_flow_t *flow = NULL;
    uint8_t *qfi_node = NULL;

    if (num_of_flows(sess) >= SMF_MBS_MAX_ASSOC_FLOW)
        return false;
    ogs_pool_alloc(&sess->qfi_pool, &qfi_node);
    if (!qfi_node)
        return false;

    flow = ogs_calloc(1, sizeof(*flow));
    ogs_assert(flow);
    copy_qos(&flow->mbs, mbs_flow);
    flow->qfi_node = qfi_node;
    flow->qfi = *qfi_node;
    ogs_list_add(&assoc->flow_list, &flow->lnode);
    return true;
}

void smf_mbs_assoc_flow_remove_rules(smf_mbs_assoc_flow_t *flow)
{
    ogs_assert(flow);

    if (flow->pdr)
        ogs_pfcp_pdr_remove(flow->pdr);
    if (flow->qer)
        ogs_pfcp_qer_remove(flow->qer);
    if (flow->urr)
        ogs_pfcp_urr_remove(flow->urr);
    flow->pdr = NULL;
    flow->qer = NULL;
    flow->urr = NULL;
    flow->n4_xid = 0;
    flow->changed_in_upf = false;
    flow->dropped = false;
    flow->far_refused = false;
    flow->far_xid = 0;
}

static void flow_free(smf_sess_t *sess, smf_mbs_assoc_t *assoc, smf_mbs_assoc_flow_t *flow)
{
    smf_mbs_assoc_flow_remove_rules(flow);
    ogs_pool_free(&sess->qfi_pool, flow->qfi_node);
    ogs_list_remove(&assoc->flow_list, &flow->lnode);
    ogs_free(flow);
}

/* TS 23.247 V19.3.0 clause 6.6: the associated QoS flows have the QoS of the QoS flows of the MBS session */
static void flows_follow_mbs_session(smf_sess_t *sess, smf_mbs_assoc_t *assoc, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_assoc_flow_t *flow = NULL;
    smf_mbs_qos_flow_t *mbs_flow = NULL;

    ogs_list_for_each(&assoc->flow_list, flow) {
        bool found = false;

        if (smf_self()->mbs_individual_delivery)
            ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, mbs_flow)
                if (mbs_flow->qfi == flow->mbs.qfi)
                    found = true;
        if (!found)
            flow->removing = true;
    }
    if (!smf_self()->mbs_individual_delivery)
        return;

    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, mbs_flow) {
        flow = flow_find_by_mbs_qfi(assoc, mbs_flow->qfi);
        if (!flow) {
            /* [Implementation-defined] Jaime (UPV): an MBS QoS flow for which the PDU session has no QFI nor QER left has no
             * associated QoS flow: the UE gets its data by 5GC Shared MBS traffic delivery only */
            if (!flow_add(sess, assoc, mbs_flow))
                ogs_warn("[%d] MBS Session[%d]: no associated QoS flow for its QoS flow [%d], the PDU session has %d of them",
                        sess->psi, mbs_sess->index, mbs_flow->qfi, num_of_flows(sess));
        } else if (!same_qos(&flow->mbs, mbs_flow)) {
            copy_qos(&flow->mbs, mbs_flow);
            flow->changed_in_ue = flow->in_ue;
            flow->changed_in_ran = flow->ran == SMF_MBS_FLOW_SENT_TO_RAN || flow->ran == SMF_MBS_FLOW_IN_RAN ||
                flow->in_setup_request;
            flow->changed_in_upf = flow->pdr != NULL;
            if (flow->ran == SMF_MBS_FLOW_REFUSED_BY_RAN)
                flow->ran = SMF_MBS_FLOW_NOT_IN_RAN;
        }
    }
}

smf_mbs_assoc_flow_t *smf_mbs_assoc_flow_find_by_qfi(smf_sess_t *sess, uint8_t qfi)
{
    smf_mbs_assoc_t *assoc = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        smf_mbs_assoc_flow_t *flow = NULL;

        ogs_list_for_each(&assoc->flow_list, flow)
            if (flow->qfi == qfi)
                return flow;
    }
    return NULL;
}

/* === The associations ================================================= */

static void take_identity(smf_mbs_assoc_t *assoc, smf_mbs_sess_t *mbs_sess)
{
    if (assoc->tmgi.mbs_service_id)
        ogs_free(assoc->tmgi.mbs_service_id);
    assoc->mbs_sess_id = mbs_sess->id;
    assoc->tmgi = *mbs_sess->tmgi;
    assoc->tmgi.mbs_service_id = ogs_strdup(mbs_sess->tmgi->mbs_service_id);
    ogs_assert(assoc->tmgi.mbs_service_id);
    assoc->tmgi.expiration_time = NULL;
    ogs_cpystrn(assoc->nid, mbs_sess->mbs_session_id.nid ? mbs_sess->mbs_session_id.nid : "", sizeof(assoc->nid));
    assoc->has_area_session_id = mbs_sess->location_dependent;
    assoc->area_session_id = mbs_sess->area_session_id;
}

smf_mbs_assoc_t *smf_mbs_assoc_set(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_assoc_t *assoc = NULL;

    ogs_assert(sess);
    ogs_assert(mbs_sess);
    ogs_assert(mbs_sess->tmgi);

    assoc = smf_mbs_assoc_find(sess, mbs_sess);
    if (!assoc) {
        assoc = ogs_calloc(1, sizeof(*assoc));
        ogs_assert(assoc);
        take_identity(assoc, mbs_sess);
        ogs_list_add(&sess->mbs_assoc_list, &assoc->lnode);
    }
    assoc->active = mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_ACTIVE;
    flows_follow_mbs_session(sess, assoc, mbs_sess);
    return assoc;
}

void smf_mbs_assoc_move(smf_sess_t *sess, smf_mbs_sess_t *from, smf_mbs_sess_t *to)
{
    smf_mbs_assoc_t *assoc = smf_mbs_assoc_find(sess, from);

    if (assoc) {
        take_identity(assoc, to);
        assoc->ran_informed = false;
        assoc->outside = false;
    }
    smf_mbs_assoc_set(sess, to);
}

void smf_mbs_assoc_leave(smf_mbs_assoc_t *assoc)
{
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_assert(assoc);

    assoc->leaving = true;
    ogs_list_for_each(&assoc->flow_list, flow)
        flow->removing = true;
}

void smf_mbs_assoc_leave_locally(smf_mbs_assoc_t *assoc)
{
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_assert(assoc);

    smf_mbs_assoc_leave(assoc);
    assoc->ran_informed = false;
    assoc->ran_lacks_assistance_info = false;
    assoc->ran_to_answer = false;
    assoc->in_setup_request = false;
    ogs_list_for_each(&assoc->flow_list, flow) {
        flow->in_ue = false;
        flow->changed_in_ue = false;
        flow->ue_told_by_ran = false;
        flow->ran = SMF_MBS_FLOW_NOT_IN_RAN;
        flow->changed_in_ran = false;
        flow->in_setup_request = false;
        flow->in_target_ran = false;
    }
}

void smf_mbs_assoc_sync(smf_sess_t *sess)
{
    smf_mbs_assoc_t *assoc = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        mbs_sess = smf_mbs_sess_find_by_id(assoc->mbs_sess_id);
        if (!assoc->leaving && (!mbs_sess || !smf_mbs_sess_has_joined_ue(mbs_sess, sess->id)))
            smf_mbs_assoc_leave(assoc);
    }
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess)
        if (mbs_sess->tmgi && smf_mbs_sess_has_joined_ue(mbs_sess, sess->id))
            smf_mbs_assoc_set(sess, mbs_sess);
}

bool smf_mbs_assoc_flow_wanted_in_ran(smf_sess_t *sess, const smf_mbs_assoc_t *assoc, const smf_mbs_assoc_flow_t *flow)
{
    ogs_assert(sess);
    ogs_assert(assoc);
    ogs_assert(flow);

    /* a node with MBS holds them without resources; one without MBS has those of the active MBS sessions only:
     * TS 23.247 V19.3.0 clause 7.2.8: “For the non-MBS supporting NG-RAN node, the unicast QoS flow associated with the MBS session are not established.”
     * Nor those of a UE out of the area, clause 7.2.4.3.3: “If the target NG-RAN node does not support MBS, the SMF deletes the associated QoS flow from NG-RAN node and the UPF after the completion of the handover procedure.” */
    return !assoc->leaving && !flow->removing &&
        ((assoc->active && !assoc->outside) || sess->ran_mbs_support == SMF_RAN_MBS_SUPPORTED ||
         sess->ran_mbs_support == SMF_RAN_MBS_SUPPORTED_IN_RRC_INACTIVE);
}

bool smf_mbs_assoc_flow_to_add_in_ran(smf_sess_t *sess, const smf_mbs_assoc_t *assoc, const smf_mbs_assoc_flow_t *flow)
{
    return smf_mbs_assoc_flow_wanted_in_ran(sess, assoc, flow) &&
        (flow->ran == SMF_MBS_FLOW_NOT_IN_RAN || flow->changed_in_ran);
}

bool smf_mbs_assoc_flow_to_release_in_ran(smf_sess_t *sess, const smf_mbs_assoc_t *assoc, const smf_mbs_assoc_flow_t *flow)
{
    return !smf_mbs_assoc_flow_wanted_in_ran(sess, assoc, flow) &&
        (flow->ran == SMF_MBS_FLOW_SENT_TO_RAN || flow->ran == SMF_MBS_FLOW_IN_RAN);
}

void smf_mbs_assoc_in_setup_request(smf_sess_t *sess)
{
    smf_mbs_assoc_t *assoc = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        smf_mbs_assoc_flow_t *flow = NULL;

        assoc->in_setup_request = !assoc->leaving;
        ogs_list_for_each(&assoc->flow_list, flow) {
            flow->in_setup_request = smf_mbs_assoc_flow_wanted_in_ran(sess, assoc, flow);
            if (flow->in_setup_request)
                flow->changed_in_ran = false;
        }
    }
}

void smf_mbs_assoc_signalled(smf_sess_t *sess, smf_mbs_assoc_t *assoc, bool ue, bool ran)
{
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_assert(sess);
    ogs_assert(assoc);

    if (ran) {
        assoc->ran_to_answer = !assoc->ran_informed;
        assoc->ran_refused = false;
        assoc->ran_informed = true;
        assoc->ran_lacks_assistance_info = false;
    }
    ogs_list_for_each(&assoc->flow_list, flow) {
        if (ue) {
            flow->ue_told_by_ran = ran;
            flow->was_in_ue = flow->in_ue;
            flow->was_changed_in_ue = flow->changed_in_ue;
            flow->in_ue = !flow->removing;
            flow->changed_in_ue = false;
        }
        if (ran) {
            if (smf_mbs_assoc_flow_to_add_in_ran(sess, assoc, flow)) {
                flow->modified_in_ran = flow->ran == SMF_MBS_FLOW_IN_RAN;
                flow->ran = SMF_MBS_FLOW_SENT_TO_RAN;
                flow->changed_in_ran = false;
            } else if (!smf_mbs_assoc_flow_wanted_in_ran(sess, assoc, flow)) {
                flow->ran = SMF_MBS_FLOW_NOT_IN_RAN;
                flow->changed_in_ran = false;
            }
        }
    }
}

void smf_mbs_assoc_ue_told(smf_sess_t *sess, bool forwarded)
{
    smf_mbs_assoc_t *assoc = NULL;
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->mbs_assoc_list, assoc)
        ogs_list_for_each(&assoc->flow_list, flow) {
            if (flow->ue_told_by_ran && !forwarded) {
                flow->in_ue = flow->was_in_ue;
                flow->changed_in_ue = flow->in_ue && (flow->was_changed_in_ue || flow->changed_in_ue);
            }
            flow->ue_told_by_ran = false;
        }
}

static void assoc_free(smf_sess_t *sess, smf_mbs_assoc_t *assoc)
{
    smf_mbs_assoc_flow_t *flow = NULL, *next = NULL;

    ogs_list_for_each_safe(&assoc->flow_list, next, flow)
        flow_free(sess, assoc, flow);
    ogs_list_remove(&sess->mbs_assoc_list, &assoc->lnode);
    ogs_free(assoc->tmgi.mbs_service_id);
    ogs_free(assoc);
}

void smf_mbs_assoc_clean(smf_sess_t *sess)
{
    smf_mbs_assoc_t *assoc = NULL, *next = NULL;

    ogs_assert(sess);

    ogs_list_for_each_safe(&sess->mbs_assoc_list, next, assoc) {
        smf_mbs_assoc_flow_t *flow = NULL, *next_flow = NULL;

        ogs_list_for_each_safe(&assoc->flow_list, next_flow, flow)
            if (flow->removing && !flow->in_ue && !flow->pdr && !flow->in_setup_request &&
                    (flow->ran == SMF_MBS_FLOW_NOT_IN_RAN || flow->ran == SMF_MBS_FLOW_REFUSED_BY_RAN))
                flow_free(sess, assoc, flow);
        if (assoc->leaving && ogs_list_empty(&assoc->flow_list))
            assoc_free(sess, assoc);
    }
}

void smf_mbs_assoc_remove_all(smf_sess_t *sess)
{
    smf_mbs_assoc_t *assoc = NULL, *next = NULL;

    ogs_assert(sess);

    ogs_list_for_each_safe(&sess->mbs_assoc_list, next, assoc)
        assoc_free(sess, assoc);
}
