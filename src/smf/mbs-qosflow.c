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

#include <ctype.h>

#include "mbs-qosflow.h"
#include "mbs-indiv.h"

bool smf_mbs_tmgi_equal(const ogs_tmgi_t *a, const ogs_tmgi_t *b)
{
    if (!a || !b || !a->mbs_service_id || !b->mbs_service_id)
        return false;
    return strcasecmp(a->mbs_service_id, b->mbs_service_id) == 0 &&
        ogs_plmn_id_mcc(&a->plmn_id) == ogs_plmn_id_mcc(&b->plmn_id) &&
        ogs_plmn_id_mnc(&a->plmn_id) == ogs_plmn_id_mnc(&b->plmn_id) &&
        ogs_plmn_id_mnc_len(&a->plmn_id) == ogs_plmn_id_mnc_len(&b->plmn_id);
}

/* The 5QIs of the GBR and of the delay-critical GBR resource types of the table. A non-standardized 5QI is not one the SMF can tell the type
 * of, and is taken as a non-GBR one: the flow has no GFBR or MFBR in the SMF either way.
 * Basis: 3GPP TS 23.501 V19.9.0, clause 5.7.4. */
bool smf_mbs_five_qi_is_gbr(uint8_t five_qi)
{
    switch (five_qi) {
    case 1: case 2: case 3: case 4:
    case 65: case 66: case 67:
    case 71: case 72: case 73: case 74: case 75: case 76:
    case 82: case 83: case 84: case 85: case 86: case 87: case 88: case 89: case 90:
        return true;
    default:
        return false;
    }
}

bool smf_mbs_session_inactive(const ogs_tmgi_t *tmgi)
{
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_tmgi((ogs_tmgi_t *)tmgi);
    smf_mbs_ctx_cons_t *cons = NULL;

    if (mbs_sess)
        return mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE;
    cons = smf_mbs_ctx_cons_find_by_tmgi(tmgi);
    return cons && cons->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE;
}

bool smf_mbs_assoc_flow_held_back(smf_sess_t *sess, const smf_mbs_assoc_flow_t *flow)
{
    ogs_assert(sess);
    ogs_assert(flow);

    /* Why: the unicast QoS flows associated with an inactive MBS session are not established in an NG-RAN node that does not support MBS.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.8. */
    return sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_NO && smf_mbs_session_inactive(&flow->tmgi);
}

int smf_mbs_assoc_flows_count_missing(smf_sess_t *sess)
{
    smf_mbs_assoc_flow_t *flow = NULL;
    int count = 0;

    ogs_assert(sess);

    ogs_list_for_each(&sess->mbs_assoc_flow_list, flow)
        if (flow->ngran_missing && flow->state != SMF_MBS_ASSOC_FLOW_TO_DELETE && !smf_mbs_assoc_flow_held_back(sess, flow))
            count++;
    return count;
}

smf_mbs_assoc_flow_t *smf_mbs_assoc_flow_find(smf_sess_t *sess, const ogs_tmgi_t *tmgi, uint8_t mbs_qfi)
{
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->mbs_assoc_flow_list, flow)
        if (flow->mbs_qfi == mbs_qfi && smf_mbs_tmgi_equal(&flow->tmgi, tmgi))
            return flow;
    return NULL;
}

smf_mbs_assoc_flow_t *smf_mbs_assoc_flow_find_by_qfi(smf_sess_t *sess, uint8_t qfi)
{
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->mbs_assoc_flow_list, flow)
        if (flow->qfi == qfi)
            return flow;
    return NULL;
}

int smf_mbs_assoc_flows_count(smf_sess_t *sess, smf_mbs_assoc_flow_state_e state)
{
    smf_mbs_assoc_flow_t *flow = NULL;
    int count = 0;

    ogs_assert(sess);

    ogs_list_for_each(&sess->mbs_assoc_flow_list, flow)
        if (flow->state == state)
            count++;
    return count;
}

static void flow_free(smf_sess_t *sess, smf_mbs_assoc_flow_t *flow)
{
    ogs_list_remove(&sess->mbs_assoc_flow_list, &flow->lnode);
    if (flow->qfi_node)
        ogs_pool_free(&sess->qfi_pool, flow->qfi_node);
    if (flow->tmgi.mbs_service_id)
        ogs_free(flow->tmgi.mbs_service_id);
    ogs_free(flow);
}

#define PACKET_LOSS_RATE_MAX 1000
/* 0: no entry, else the rate plus one */
static uint16_t packet_loss_rate_table[256];

bool smf_mbs_packet_loss_rate_configure(const char *five_qi, const char *rate)
{
    char *end = NULL;
    long qi, value;

    if (!five_qi || !rate || !isdigit((unsigned char)*five_qi) || !isdigit((unsigned char)*rate))
        return false;
    qi = strtol(five_qi, &end, 10);
    if (*end || qi < 1 || qi > 255)
        return false;
    value = strtol(rate, &end, 10);
    if (*end || value < 0 || value > PACKET_LOSS_RATE_MAX)
        return false;
    packet_loss_rate_table[qi] = (uint16_t)(value + 1);
    return true;
}

void smf_mbs_packet_loss_rate_reset(void)
{
    memset(packet_loss_rate_table, 0, sizeof(packet_loss_rate_table));
}

bool smf_mbs_packet_loss_rate_of(uint8_t five_qi, uint16_t *rate)
{
    if (!packet_loss_rate_table[five_qi])
        return false;
    *rate = packet_loss_rate_table[five_qi] - 1;
    return true;
}

bool smf_mbs_assoc_flow_is_gbr(const smf_mbs_assoc_flow_t *flow)
{
    return flow && flow->qos.gbr.downlink > 0;
}

/* The QoS that the flow dedicated for a multicast QoS flow has, and whether it is GBR; false when the PDU session cannot be given one. */
static bool flow_qos(smf_sess_t *sess, uint8_t mbs_qfi, uint8_t five_qi, bool *gbr, uint64_t gfbr, uint64_t mfbr, bool has_arp,
        int arp_priority_level, bool arp_may_preempt, bool arp_preemptable, ogs_qos_t *qos)
{
    /* The Authorized QoS flow description of a GBR QoS flow needs the GFBR and the MFBR: a GBR multicast QoS flow for which the SMF holds
     * none is not given a flow. Basis: 3GPP TS 24.501 V19.9.0, clause 6.4.1.3. */
    *gbr = *gbr || smf_mbs_five_qi_is_gbr(five_qi);
    if (*gbr && (gfbr == 0 || mfbr == 0)) {
        ogs_warn("[%d] The multicast QoS flow [QFI:%d] is a GBR flow [5QI:%d] and the SMF holds no GFBR or MFBR for it: no QoS flow "
                "dedicated for multicast", sess->psi, mbs_qfi, five_qi);
        return false;
    }

    /* the same QoS as the multicast QoS flow; the ARP that the AF did not give is the one of the default QoS of the PDU session.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
    memset(qos, 0, sizeof(*qos));
    qos->index = five_qi;
    /* The rates of a GBR flow are those of the multicast QoS flow in the downlink; the flow has no uplink, as every flow dedicated for multicast
     * is "without UL", so its GFBR and MFBR in the uplink are 0 (the uplink of the 5QI is not taken from anywhere else).
     * Basis: 3GPP TS 23.247 V19.3.0, clause 6.6. */
    if (*gbr) {
        qos->gbr.downlink = gfbr;
        qos->mbr.downlink = mfbr < gfbr ? gfbr : mfbr;
    }
    if (has_arp) {
        qos->arp.priority_level = arp_priority_level;
        qos->arp.pre_emption_capability = arp_may_preempt ? OGS_5GC_PRE_EMPTION_ENABLED : OGS_5GC_PRE_EMPTION_DISABLED;
        qos->arp.pre_emption_vulnerability = arp_preemptable ? OGS_5GC_PRE_EMPTION_ENABLED : OGS_5GC_PRE_EMPTION_DISABLED;
    } else {
        qos->arp = sess->session.qos.arp;
    }
    /* a priority level of the ARP is 1 to 15: a QoS flow without one cannot be told to the NG-RAN node. Basis: 3GPP TS 38.413 V19.4.0, clause 9.3.1.19. */
    if (qos->arp.priority_level < 1 || qos->arp.priority_level > 15) {
        ogs_warn("[%d] The multicast QoS flow [QFI:%d] has no valid ARP (priority level %d) and the PDU session has none to give: no QoS flow "
                "dedicated for multicast", sess->psi, mbs_qfi, qos->arp.priority_level);
        return false;
    }
    return true;
}

static bool flow_add(smf_sess_t *sess, const ogs_tmgi_t *tmgi, uint8_t mbs_qfi, uint8_t five_qi, bool gbr, uint64_t gfbr, uint64_t mfbr,
        bool has_plr, uint16_t plr, bool has_arp, int arp_priority_level, bool arp_may_preempt, bool arp_preemptable)
{
    smf_mbs_assoc_flow_t *flow = NULL;
    ogs_qos_t qos;

    /* the PDU session has a flow for it already: it joined before, no flow is created again */
    if (smf_mbs_assoc_flow_find(sess, tmgi, mbs_qfi))
        return false;

    if (!flow_qos(sess, mbs_qfi, five_qi, &gbr, gfbr, mfbr, has_arp, arp_priority_level, arp_may_preempt, arp_preemptable, &qos))
        return false;
    if (ogs_list_count(&sess->mbs_assoc_flow_list) >= SMF_MBS_ASSOC_FLOW_MAX) {
        ogs_warn("[%d] The PDU session has the most QoS flows dedicated for multicast [%d]: none for the multicast QoS flow [QFI:%d]",
                sess->psi, SMF_MBS_ASSOC_FLOW_MAX, mbs_qfi);
        return false;
    }

    flow = ogs_calloc(1, sizeof(*flow));
    ogs_assert(flow);

    /* an unused QFI: the pool of the PDU session gives only those that no QoS flow of it has. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
    ogs_pool_alloc(&sess->qfi_pool, &flow->qfi_node);
    if (!flow->qfi_node) {
        ogs_warn("[%d] The PDU session has no QFI to spare: none for the multicast QoS flow [QFI:%d]", sess->psi, mbs_qfi);
        ogs_free(flow);
        return false;
    }
    flow->qfi = *flow->qfi_node;

    flow->tmgi.plmn_id = tmgi->plmn_id;
    flow->tmgi.mbs_service_id = ogs_strdup(tmgi->mbs_service_id);
    ogs_assert(flow->tmgi.mbs_service_id);
    flow->mbs_qfi = mbs_qfi;
    flow->qos = qos;
    flow->has_max_packet_loss_rate_dl = gbr && has_plr;
    flow->max_packet_loss_rate_dl = plr;
    flow->state = SMF_MBS_ASSOC_FLOW_TO_CREATE;

    ogs_list_add(&sess->mbs_assoc_flow_list, &flow->lnode);
    ogs_info("[%d] QoS flow dedicated for multicast: QFI [%d] for the multicast QoS flow [QFI:%d, 5QI:%d%s]", sess->psi, flow->qfi,
            mbs_qfi, five_qi, gbr ? ", GBR" : "");
    return true;
}

static bool flow_qos_equal(const ogs_qos_t *a, const ogs_qos_t *b)
{
    return a->index == b->index && a->arp.priority_level == b->arp.priority_level &&
        a->arp.pre_emption_capability == b->arp.pre_emption_capability &&
        a->arp.pre_emption_vulnerability == b->arp.pre_emption_vulnerability && a->gbr.downlink == b->gbr.downlink &&
        a->mbr.downlink == b->mbr.downlink;
}

/* A flow that goes: one that no message has given goes at once, the others are to be deleted */
static void flow_delete(smf_sess_t *sess, smf_mbs_assoc_flow_t *flow)
{
    if (flow->state == SMF_MBS_ASSOC_FLOW_TO_CREATE)
        flow_free(sess, flow);
    else
        flow->state = SMF_MBS_ASSOC_FLOW_TO_DELETE;
}

/* What the update of the multicast QoS flow \p mbs_qfi does to the flow of the PDU session that is dedicated for it: 1 when the flow is created,
 * modified or deleted, else 0 */
static int flow_update(smf_sess_t *sess, const ogs_tmgi_t *tmgi, uint8_t mbs_qfi, uint8_t five_qi, bool gbr, uint64_t gfbr, uint64_t mfbr,
        bool has_plr, uint16_t plr, bool has_arp, int arp_priority_level, bool arp_may_preempt, bool arp_preemptable)
{
    smf_mbs_assoc_flow_t *flow = smf_mbs_assoc_flow_find(sess, tmgi, mbs_qfi);
    ogs_qos_t qos;

    if (!flow)
        return flow_add(sess, tmgi, mbs_qfi, five_qi, gbr, gfbr, mfbr, has_plr, plr, has_arp, arp_priority_level, arp_may_preempt,
                arp_preemptable) ? 1 : 0;
    if (flow->state == SMF_MBS_ASSOC_FLOW_TO_DELETE)
        return 0;

    /* the update left the PDU session no QoS to give: the flow goes */
    if (!flow_qos(sess, mbs_qfi, five_qi, &gbr, gfbr, mfbr, has_arp, arp_priority_level, arp_may_preempt, arp_preemptable, &qos)) {
        flow_delete(sess, flow);
        return 1;
    }
    has_plr = gbr && has_plr;
    if (flow_qos_equal(&flow->qos, &qos) && flow->has_max_packet_loss_rate_dl == has_plr &&
            (!has_plr || flow->max_packet_loss_rate_dl == plr))
        return 0;

    flow->qos = qos;
    flow->has_max_packet_loss_rate_dl = has_plr;
    flow->max_packet_loss_rate_dl = plr;
    if (flow->state == SMF_MBS_ASSOC_FLOW_ACTIVE)
        flow->state = SMF_MBS_ASSOC_FLOW_TO_MODIFY;
    return 1;
}

/* The flows of the PDU session for the multicast QoS flows that the update took away: the QFIs of the multicast QoS flows that remain are the
 * bits of \p present */
static int flows_delete_missing(smf_sess_t *sess, const ogs_tmgi_t *tmgi, uint64_t present)
{
    smf_mbs_assoc_flow_t *flow = NULL, *next = NULL;
    int changed = 0;

    ogs_list_for_each_safe(&sess->mbs_assoc_flow_list, next, flow) {
        if (!smf_mbs_tmgi_equal(&flow->tmgi, tmgi) || flow->state == SMF_MBS_ASSOC_FLOW_TO_DELETE)
            continue;
        if (flow->mbs_qfi < 64 && (present & ((uint64_t)1 << flow->mbs_qfi)))
            continue;
        flow_delete(sess, flow);
        changed++;
    }
    return changed;
}

int smf_mbs_assoc_flows_join(smf_sess_t *sess, const ogs_tmgi_t *tmgi, ogs_list_t *flows)
{
    smf_mbs_qos_flow_t *flow = NULL;
    int added = 0;

    ogs_assert(sess);
    ogs_assert(tmgi);
    ogs_assert(flows);

    ogs_list_for_each(flows, flow)
    {
        uint16_t plr = 0;
        bool has_plr = flow->gbr && smf_mbs_packet_loss_rate_of(flow->five_qi, &plr);

        if (flow_add(sess, tmgi, flow->qfi, flow->five_qi, flow->gbr, flow->gfbr, flow->mfbr, has_plr, plr, flow->arp_present,
                    flow->arp_priority_level, flow->arp_may_preempt, flow->arp_preemptable))
            added++;
    }
    return added;
}

int smf_mbs_assoc_flows_join_cons(smf_sess_t *sess, const ogs_tmgi_t *tmgi, ogs_list_t *flows)
{
    smf_mbs_cons_flow_t *flow = NULL;
    int added = 0;

    ogs_assert(sess);
    ogs_assert(tmgi);
    ogs_assert(flows);

    ogs_list_for_each(flows, flow)
        if (flow_add(sess, tmgi, flow->qfi, flow->five_qi, flow->gbr, flow->gfbr, flow->mfbr, flow->has_max_packet_loss_rate_dl,
                    flow->max_packet_loss_rate_dl, flow->has_arp, flow->arp_priority_level, flow->arp_may_preempt,
                    flow->arp_preemptable))
            added++;
    return added;
}

int smf_mbs_assoc_flows_update(smf_sess_t *sess, const ogs_tmgi_t *tmgi, ogs_list_t *flows)
{
    smf_mbs_qos_flow_t *flow = NULL;
    uint64_t present = 0;
    int changed = 0;

    ogs_assert(sess);
    ogs_assert(tmgi);
    ogs_assert(flows);

    ogs_list_for_each(flows, flow)
    {
        uint16_t plr = 0;
        bool has_plr = flow->gbr && smf_mbs_packet_loss_rate_of(flow->five_qi, &plr);

        if (flow->qfi < 64)
            present |= (uint64_t)1 << flow->qfi;
        changed += flow_update(sess, tmgi, flow->qfi, flow->five_qi, flow->gbr, flow->gfbr, flow->mfbr, has_plr, plr, flow->arp_present,
                flow->arp_priority_level, flow->arp_may_preempt, flow->arp_preemptable);
    }
    return changed + flows_delete_missing(sess, tmgi, present);
}

int smf_mbs_assoc_flows_update_cons(smf_sess_t *sess, const ogs_tmgi_t *tmgi, ogs_list_t *flows)
{
    smf_mbs_cons_flow_t *flow = NULL;
    uint64_t present = 0;
    int changed = 0;

    ogs_assert(sess);
    ogs_assert(tmgi);
    ogs_assert(flows);

    ogs_list_for_each(flows, flow)
    {
        if (flow->qfi < 64)
            present |= (uint64_t)1 << flow->qfi;
        changed += flow_update(sess, tmgi, flow->qfi, flow->five_qi, flow->gbr, flow->gfbr, flow->mfbr, flow->has_max_packet_loss_rate_dl,
                flow->max_packet_loss_rate_dl, flow->has_arp, flow->arp_priority_level, flow->arp_may_preempt, flow->arp_preemptable);
    }
    return changed + flows_delete_missing(sess, tmgi, present);
}

int smf_mbs_assoc_flows_leave(smf_sess_t *sess, const ogs_tmgi_t *tmgi)
{
    smf_mbs_assoc_flow_t *flow = NULL, *next = NULL;
    int to_delete = 0;

    ogs_assert(sess);
    ogs_assert(tmgi);

    ogs_list_for_each_safe(&sess->mbs_assoc_flow_list, next, flow) {
        if (!smf_mbs_tmgi_equal(&flow->tmgi, tmgi))
            continue;
        if (flow->state == SMF_MBS_ASSOC_FLOW_TO_CREATE)
            flow_free(sess, flow);
        else {
            flow->state = SMF_MBS_ASSOC_FLOW_TO_DELETE;
            to_delete++;
        }
    }
    return to_delete;
}

int smf_mbs_assoc_flows_release_if(smf_sess_t *sess, smf_mbs_assoc_flow_select_f select)
{
    smf_mbs_assoc_flow_t *flow = NULL;
    int to_delete = 0;

    ogs_assert(sess);
    ogs_assert(select);

    /* a flow that no message has given yet is not one that "was provided before" */
    ogs_list_for_each(&sess->mbs_assoc_flow_list, flow) {
        if (flow->state == SMF_MBS_ASSOC_FLOW_ACTIVE && select(&flow->tmgi)) {
            flow->state = SMF_MBS_ASSOC_FLOW_TO_DELETE;
            to_delete++;
        }
    }
    return to_delete;
}

bool smf_mbs_assoc_flow_rejected(smf_sess_t *sess, uint8_t qfi)
{
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_assert(sess);

    flow = smf_mbs_assoc_flow_find_by_qfi(sess, qfi);
    if (!flow || flow->state == SMF_MBS_ASSOC_FLOW_TO_DELETE)
        return false;

    ogs_warn("[%d] The NG-RAN node rejected the QoS flow dedicated for multicast [QFI:%d]: the SMF releases it", sess->psi, qfi);
    if (flow->state == SMF_MBS_ASSOC_FLOW_TO_CREATE) {
        flow_free(sess, flow);
        return false;
    }
    flow->state = SMF_MBS_ASSOC_FLOW_TO_DELETE;
    return true;
}

void smf_mbs_assoc_flows_confirm(smf_sess_t *sess)
{
    smf_mbs_assoc_flow_t *flow = NULL, *next = NULL;

    ogs_assert(sess);

    ogs_list_for_each_safe(&sess->mbs_assoc_flow_list, next, flow) {
        if (flow->state == SMF_MBS_ASSOC_FLOW_TO_CREATE || flow->state == SMF_MBS_ASSOC_FLOW_TO_MODIFY)
            flow->state = SMF_MBS_ASSOC_FLOW_ACTIVE;
        else if (flow->state == SMF_MBS_ASSOC_FLOW_TO_DELETE)
            flow_free(sess, flow);
    }
}

void smf_mbs_assoc_flows_remove_all(smf_sess_t *sess)
{
    smf_mbs_assoc_flow_t *flow = NULL, *next = NULL;

    ogs_assert(sess);

    ogs_list_for_each_safe(&sess->mbs_assoc_flow_list, next, flow)
        flow_free(sess, flow);
}
