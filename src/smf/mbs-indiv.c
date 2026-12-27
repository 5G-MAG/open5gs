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

#include "context.h"
#include "mbs-join.h"
#include "mbs-n3mb.h"
#include "mbs-n19mb.h"
#include "mbs-indiv.h"
#include "mbs-aoi.h"
#include "mbs-qosflow.h"
#include "mbs-charging.h"
#include "mbs-ctxcons.h"
#include "pdu-chf.h"
#include "n4mb-build.h"
#include "n4mb-ids.h"
#include "pfcp-path.h"

/* The SUPI of the UE of the PDU session, for the logs */
static const char *supi_of(smf_sess_t *sess)
{
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);

    return smf_ue && smf_ue->supi ? smf_ue->supi : "-";
}

/* The level that the MBS Support Indicator IE gives: 2 for multicast reception in RRC_INACTIVE state too, 1 for multicast MBS support alone.
 * Basis: 3GPP TS 38.413 V19.4.0, clause 9.3.1.210. */
static int support_level_of(const NGAP_MBS_SupportIndicator_t *value)
{
    if (value && *value == NGAP_MBS_SupportIndicator_multicast_supported_with_reception_in_RRC_inactive)
        return 2;
    return 1;
}

int smf_mbs_ngran_support_level_in_extensions(struct NGAP_ProtocolExtensionContainer *ext, smf_mbs_support_transfer_e transfer)
{
    int i;

    if (!ext)
        return 0;

    /* The NG-RAN node that supports MBS gives the indicator, the others do not.
     * Basis: 3GPP TS 38.413 V19.4.0, clause 9.3.1.210. */
    switch (transfer) {
    case SMF_MBS_SUPPORT_SETUP_RESPONSE: {
        NGAP_ProtocolExtensionContainer_14713P315_t *list = (NGAP_ProtocolExtensionContainer_14713P315_t *)ext;

        for (i = 0; i < list->list.count; i++) {
            NGAP_PDUSessionResourceSetupResponseTransfer_ExtIEs_t *ie = list->list.array[i];

            if (ie && ie->id == NGAP_ProtocolIE_ID_id_MBS_SupportIndicator)
                return support_level_of(ie->extensionValue.choice.MBS_SupportIndicator);
        }
        break;
    }
    case SMF_MBS_SUPPORT_MODIFY_RESPONSE: {
        NGAP_ProtocolExtensionContainer_14713P291_t *list = (NGAP_ProtocolExtensionContainer_14713P291_t *)ext;

        for (i = 0; i < list->list.count; i++) {
            NGAP_PDUSessionResourceModifyResponseTransfer_ExtIEs_t *ie = list->list.array[i];

            if (ie && ie->id == NGAP_ProtocolIE_ID_id_MBS_SupportIndicator)
                return support_level_of(ie->extensionValue.choice.MBS_SupportIndicator);
        }
        break;
    }
    case SMF_MBS_SUPPORT_PATH_SWITCH_REQUEST: {
        NGAP_ProtocolExtensionContainer_14713P267_t *list = (NGAP_ProtocolExtensionContainer_14713P267_t *)ext;

        for (i = 0; i < list->list.count; i++) {
            NGAP_PathSwitchRequestTransfer_ExtIEs_t *ie = list->list.array[i];

            if (ie && ie->id == NGAP_ProtocolIE_ID_id_MBS_SupportIndicator)
                return support_level_of(ie->extensionValue.choice.MBS_SupportIndicator);
        }
        break;
    }
    case SMF_MBS_SUPPORT_HANDOVER_REQUEST_ACK: {
        NGAP_ProtocolExtensionContainer_14713P144_t *list = (NGAP_ProtocolExtensionContainer_14713P144_t *)ext;

        for (i = 0; i < list->list.count; i++) {
            NGAP_HandoverRequestAcknowledgeTransfer_ExtIEs_t *ie = list->list.array[i];

            if (ie && ie->id == NGAP_ProtocolIE_ID_id_MBS_SupportIndicator)
                return support_level_of(ie->extensionValue.choice.MBS_SupportIndicator);
        }
        break;
    }
    }
    return 0;
}

bool smf_mbs_ngran_support_in_extensions(struct NGAP_ProtocolExtensionContainer *ext, smf_mbs_support_transfer_e transfer)
{
    return smf_mbs_ngran_support_level_in_extensions(ext, transfer) > 0;
}

bool smf_mbs_indiv_multicast_transport(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    return !smf_mbs_n19mb_unicast_configured() &&
            (mbs_sess->ll_ssm.dest_ip_addr.ipv4 || mbs_sess->ll_ssm.dest_ip_addr.ipv6);
}

static bool keep_on_deactivation;

void smf_mbs_indiv_keep_configure(bool keep)
{
    keep_on_deactivation = keep;
}

bool smf_mbs_indiv_keep_enabled(void)
{
    return keep_on_deactivation;
}

/* What the individual delivery needs, whether the MBS session is active or not: the PDU session joined, its NG-RAN node has said that it
 * does not support MBS, and its UPF is there and supports MBSN4. */
static bool delivery_possible(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    /* Only the PDU sessions that joined, and only while the NG-RAN node has said that it does not support MBS.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
    if (!smf_mbs_sess_has_joined_ue(mbs_sess, sess->id))
        return false;
    if (sess->mbs_ngran_support != SMF_MBS_NGRAN_SUPPORT_NO)
        return false;
    /* the session of another MB-SMF is delivered while the context that it reported is the subscribed one, and the multicast
     * transport address is known when the data is to come by multicast transport */
    if (mbs_sess->cons_id) {
        smf_mbs_ctx_cons_t *cons = smf_mbs_ctx_cons_find_by_id(mbs_sess->cons_id);

        if (!cons || !smf_mbs_ctx_cons_is_ready(cons))
            return false;
        if (!smf_mbs_n19mb_unicast_configured() && !smf_mbs_ctx_cons_transport_known(cons))
            return false;
    }

    /* The requirements of the N4 association apply when both the SMF and the UPF support MBSN4.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.1. */
    if (!sess->pfcp_node || !sess->pfcp_node->up_function_features.mbsn4 || !sess->upf_n4_seid)
        return false;
    if (!smf_default_bearer_in_sess(sess))
        return false;

    return true;
}

bool smf_mbs_indiv_wanted(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(sess);
    ogs_assert(mbs_sess);

    /* The data of an MBS session that is deactivated, or is being released, is not delivered. */
    if (smf_mbs_sess_forwarding_stopped(mbs_sess) || mbs_sess->release_triggered)
        return false;
    /* Nor to a UE that is outside all the MBS service areas of the session. Basis: 3GPP TS 23.247 V19.3.0, clause 6.2.3. */
    if (mbs_sess->tmgi) {
        smf_mbs_aoi_t *aoi = smf_mbs_aoi_find(sess, mbs_sess->tmgi);

        if (aoi && aoi->outside)
            return false;
    }
    return delivery_possible(sess, mbs_sess);
}

bool smf_mbs_indiv_keep_wanted(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(sess);
    ogs_assert(mbs_sess);

    /* The tunnel is kept for the deactivation, not for the release of the session. */
    if (!keep_on_deactivation || !smf_mbs_sess_forwarding_stopped(mbs_sess) || mbs_sess->release_triggered)
        return false;
    return delivery_possible(sess, mbs_sess);
}

ogs_pfcp_far_t *smf_mbs_indiv_drop_far(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL;

    ogs_assert(sess);
    ogs_assert(mbs_sess);

    join = smf_mbs_sess_find_join(mbs_sess, sess->id);
    if (!join || !join->drop_far_id)
        return NULL;
    return ogs_pfcp_far_find(&sess->pfcp, join->drop_far_id);
}

ogs_pfcp_far_t *smf_mbs_indiv_drop_far_create(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL;
    ogs_pfcp_far_t *far = NULL;

    ogs_assert(sess);
    ogs_assert(mbs_sess);

    join = smf_mbs_sess_find_join(mbs_sess, sess->id);
    if (!join)
        return NULL;
    /* a FAR of a suspension that was never taken away is not the one of this request */
    smf_mbs_indiv_drop_far_remove(sess, mbs_sess);

    far = ogs_pfcp_far_add(&sess->pfcp);
    if (!far) {
        ogs_error("[%s:%d] MBS Session[%d]: no FAR that drops the MBS data of the PDU session", supi_of(sess), sess->psi, mbs_sess->index);
        return NULL;
    }
    far->apply_action = OGS_PFCP_APPLY_ACTION_DROP;
    join->drop_far_id = far->id;
    return far;
}

void smf_mbs_indiv_drop_far_remove(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL;
    ogs_pfcp_far_t *far = NULL;

    ogs_assert(sess);
    ogs_assert(mbs_sess);

    far = smf_mbs_indiv_drop_far(sess, mbs_sess);
    join = smf_mbs_sess_find_join(mbs_sess, sess->id);
    if (join) {
        join->drop_far_id = 0;
        join->n4_suspended = false;
    }
    if (far) {
        smf_bearer_t *bearer = smf_default_bearer_in_sess(sess);
        ogs_pfcp_pdr_t *pdr = NULL;

        /* no DL PDR is left with a FAR that is gone: it goes the way of the N3 tunnel again */
        ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
            if (pdr->far == far)
                pdr->far = bearer ? bearer->dl_far : NULL;
        }
        ogs_pfcp_far_remove(far);
    }
}

void smf_mbs_indiv_pdrs_follow(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, ogs_pfcp_far_t *far)
{
    ogs_pfcp_pdr_t *pdrs[OGS_MAX_NUM_OF_PDR];
    int i, n;

    ogs_assert(sess);
    ogs_assert(mbs_sess);
    ogs_assert(far);

    n = smf_mbs_indiv_find_pdrs(sess, mbs_sess, pdrs, OGS_ARRAY_SIZE(pdrs));
    for (i = 0; i < n; i++)
        ogs_pfcp_pdr_associate_far(pdrs[i], far);
}

smf_mbs_n19mb_upf_t *smf_mbs_indiv_find_upf(smf_mbs_sess_t *mbs_sess, const ogs_pfcp_node_t *node)
{
    smf_mbs_n19mb_upf_t *upf = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&mbs_sess->n19mb_upf_list, upf) {
        if (upf->node == node)
            return upf;
    }
    return NULL;
}

/* The MBS session that an MBS Session Identifier and Area Session ID name; NULL when no session of this MB-SMF is named */
static smf_mbs_sess_t *find_session(const uint8_t *id, int id_len, bool area_presence, const uint8_t *area)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_ctx_cons_t *cons = NULL;

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        uint8_t octets[OGS_PFCP_MAX_MBS_SESSION_ID_LEN];
        int len = smf_n4mb_encode_mbs_session_identifier(mbs_sess, octets, sizeof(octets));

        if (len != id_len || memcmp(octets, id, len) != 0)
            continue;
        if (area_presence != mbs_sess->location_dependent)
            continue;
        if (area_presence && (area[0] != (mbs_sess->area_session_id >> 8) || area[1] != (mbs_sess->area_session_id & 0xff)))
            continue;
        return mbs_sess;
    }

    /* the stand-ins of the contexts of other MB-SMFs */
    for (cons = smf_mbs_ctx_cons_first_any(); cons; cons = smf_mbs_ctx_cons_next_any(cons)) {
        uint8_t octets[OGS_PFCP_MAX_MBS_SESSION_ID_LEN];
        int len;

        mbs_sess = smf_mbs_ctx_cons_stand_in(cons);
        if (!mbs_sess || area_presence != mbs_sess->location_dependent)
            continue;
        len = smf_n4mb_encode_mbs_session_identifier(mbs_sess, octets, sizeof(octets));
        if (len == id_len && memcmp(octets, id, len) == 0)
            return mbs_sess;
    }
    return NULL;
}

/* The identifier of the MBS session as the PDRs carry it */
static bool pdr_names(const ogs_pfcp_pdr_t *pdr, const uint8_t *id, int id_len, bool location_dependent, uint16_t area_session_id)
{
    if (!pdr->mbs.presence || pdr->mbs.id_len != id_len || memcmp(pdr->mbs.id, id, id_len) != 0)
        return false;
    if (pdr->mbs.area_session_id_presence != location_dependent)
        return false;
    return !location_dependent || pdr->mbs.area_session_id == area_session_id;
}

int smf_mbs_indiv_find_pdrs(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, ogs_pfcp_pdr_t **pdrs, int max)
{
    uint8_t id[OGS_PFCP_MAX_MBS_SESSION_ID_LEN];
    int id_len, n = 0;
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_assert(sess);
    ogs_assert(mbs_sess);

    id_len = smf_n4mb_encode_mbs_session_identifier(mbs_sess, id, sizeof(id));
    if (id_len <= 0)
        return 0;

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
        if (n < max && pdr_names(pdr, id, id_len, mbs_sess->location_dependent, mbs_sess->area_session_id))
            pdrs[n++] = pdr;
    }
    return n;
}

ogs_pfcp_urr_t *smf_mbs_indiv_charging_urr(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL;

    ogs_assert(sess);
    ogs_assert(mbs_sess);

    join = smf_mbs_sess_find_join(mbs_sess, sess->id);
    if (!join || !join->urr_id)
        return NULL;
    return ogs_pfcp_urr_find(&sess->pfcp, join->urr_id);
}

void smf_mbs_indiv_charging_urr_drop(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL;
    ogs_pfcp_urr_t *urr = NULL;

    ogs_assert(sess);
    ogs_assert(mbs_sess);

    urr = smf_mbs_indiv_charging_urr(sess, mbs_sess);
    join = smf_mbs_sess_find_join(mbs_sess, sess->id);
    if (join)
        join->urr_id = 0;
    if (urr)
        ogs_pfcp_urr_remove(urr);
}

/* The URR of the MBS charging, for the DL PDRs of the MBS session's data: the volume is the only measurement, no quota, no time and no event
 * is given, and the operator's threshold and period of smf.mbsCharging are the reporting. No feature of the UPF is asked for.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.4. */
static void charging_urr_create(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, ogs_pfcp_pdr_t **pdrs, int n)
{
    smf_mbs_join_t *join = smf_mbs_sess_find_join(mbs_sess, sess->id);
    ogs_pfcp_urr_t *urr = NULL;
    uint64_t volume = 0;
    uint32_t period = 0;
    int i;

    /* the session of another MB-SMF is not charged by this SMF */
    if (!join || mbs_sess->cons_id || !smf_mbs_charging_enabled(&volume, &period))
        return;

    /* an URR of a former association that was never taken away is not the one of this request */
    smf_mbs_indiv_charging_urr_drop(sess, mbs_sess);

    urr = ogs_pfcp_urr_add(&sess->pfcp);
    if (!urr) {
        ogs_error("[%s:%d] MBS Session[%d]: no URR for the MBS charging of the PDU session", supi_of(sess), sess->psi, mbs_sess->index);
        return;
    }
    urr->meas_method = OGS_PFCP_MEASUREMENT_METHOD_VOLUME;
    urr->rep_triggers.periodic_reporting = 1;
    urr->rep_triggers.volume_threshold = 1;
    urr->meas_period = period;
    urr->vol_threshold.tovol = 1;
    urr->vol_threshold.total_volume = volume;
    for (i = 0; i < n; i++)
        ogs_pfcp_pdr_associate_urr(pdrs[i], urr);
    join->urr_id = urr->id;
}

/* The QER that carries the QFI of the associated QoS flow of the multicast QoS flow: the PDU session has one when it was given that flow
 * (mbs-qosflow.h), and the data of the flow goes over it, with the MBR and the GBR of a GBR flow in the downlink. A QoS flow the PDU
 * session has no associated flow for (no QFI was free, or a GBR flow that has no GFBR or MFBR) goes over the QoS flow of the default QER.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2; 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
static ogs_pfcp_qer_t *associated_qer(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, uint8_t mbs_qfi)
{
    smf_mbs_assoc_flow_t *assoc = smf_mbs_assoc_flow_find(sess, mbs_sess->tmgi, mbs_qfi);
    ogs_pfcp_qer_t *qer = NULL;

    if (!assoc || assoc->state == SMF_MBS_ASSOC_FLOW_TO_DELETE)
        return NULL;

    qer = ogs_pfcp_qer_add(&sess->pfcp);
    if (!qer) {
        ogs_warn("[%s:%d] MBS Session[%d]: no QER for the associated QoS flow[%d]", supi_of(sess), sess->psi, mbs_sess->index, assoc->qfi);
        return NULL;
    }
    qer->qfi = assoc->qfi;
    if (smf_mbs_assoc_flow_is_gbr(assoc)) {
        qer->mbr.downlink = assoc->qos.mbr.downlink;
        qer->gbr.downlink = assoc->qos.gbr.downlink;
    }
    return qer;
}

/* The QER of a DL PDR that is the one of an associated QoS flow, and not the one of the default QoS flow; NULL for the latter */
ogs_pfcp_qer_t *smf_mbs_indiv_own_qer(smf_sess_t *sess, const ogs_pfcp_pdr_t *pdr)
{
    smf_bearer_t *bearer = smf_default_bearer_in_sess(sess);

    if (!pdr->qer || (bearer && pdr->qer == bearer->qer))
        return NULL;
    return pdr->qer;
}

/* The DL PDR goes, with the QER of its associated QoS flow (the Remove QER IE of the request is built before this) */
void smf_mbs_indiv_pdr_remove(smf_sess_t *sess, ogs_pfcp_pdr_t *pdr)
{
    ogs_pfcp_qer_t *qer = smf_mbs_indiv_own_qer(sess, pdr);

    ogs_pfcp_pdr_remove(pdr);
    if (qer)
        ogs_pfcp_qer_remove(qer);
}

int smf_mbs_indiv_create_pdrs(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, ogs_pfcp_pdr_t **pdrs, int max)
{
    uint8_t id[OGS_PFCP_MAX_MBS_SESSION_ID_LEN];
    int id_len, n, count;
    smf_bearer_t *bearer = NULL;
    smf_mbs_qos_flow_t *flow = NULL;
    smf_mbs_n19mb_upf_t *known = NULL;
    bool unicast = !smf_mbs_indiv_multicast_transport(mbs_sess);

    ogs_assert(sess);
    ogs_assert(mbs_sess);

    bearer = smf_default_bearer_in_sess(sess);
    id_len = smf_n4mb_encode_mbs_session_identifier(mbs_sess, id, sizeof(id));
    if (!bearer || !bearer->dl_far || id_len <= 0)
        return 0;
    if (unicast && sess->pfcp_node)
        known = smf_mbs_indiv_find_upf(mbs_sess, sess->pfcp_node);

    /* One DL PDR for each multicast QoS flow, and one for the data of a session that has none named. */
    n = ogs_list_count(&mbs_sess->mbs_qos_flow_list);
    if (n == 0)
        n = 1;
    if (n > max)
        n = max;

    flow = ogs_list_first(&mbs_sess->mbs_qos_flow_list);
    for (count = 0; count < n; count++) {
        ogs_pfcp_pdr_t *pdr = ogs_pfcp_pdr_add(&sess->pfcp);

        if (!pdr) {
            ogs_error("ogs_pfcp_pdr_add() failed");
            while (count-- > 0)
                smf_mbs_indiv_pdr_remove(sess, pdrs[count]);
            return 0;
        }
        pdrs[count] = pdr;

        /* The data comes from the MB-UPF and goes the way of the N3 tunnel of the PDU session, as the data of the default QoS flow does;
         * the QER of that flow is the one of the associated QoS flow. Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
        pdr->src_if = OGS_PFCP_INTERFACE_CORE;
        pdr->precedence = 100 + count;
        ogs_pfcp_pdr_associate_far(pdr, bearer->dl_far);
        if (bearer->qer)
            ogs_pfcp_pdr_associate_qer(pdr, bearer->qer);

        pdr->mbs.presence = true;
        memcpy(pdr->mbs.id, id, id_len);
        pdr->mbs.id_len = id_len;
        if (mbs_sess->location_dependent) {
            pdr->mbs.area_session_id_presence = true;
            pdr->mbs.area_session_id = mbs_sess->area_session_id;
        }

        if (flow) {
            ogs_pfcp_qer_t *qer = associated_qer(sess, mbs_sess, flow->qfi);

            pdr->qfi = flow->qfi;
            if (qer)
                ogs_pfcp_pdr_associate_qer(pdr, qer);
            flow = ogs_list_next(flow);
        }

        /* Over unicast transport the UPF is asked for its N19mb DL tunnel, or told the one it has: one tunnel per UPF and MBS session. */
        if (unicast) {
            memset(&pdr->f_teid, 0, sizeof(pdr->f_teid));
            if (known) {
                pdr->f_teid.ipv4 = known->addr.ipv4;
                pdr->f_teid.ipv6 = known->addr.ipv6;
                pdr->f_teid.teid = known->teid;
                if (known->addr.ipv4 && known->addr.ipv6) {
                    pdr->f_teid.both.addr = known->addr.addr;
                    memcpy(pdr->f_teid.both.addr6, known->addr.addr6, OGS_IPV6_LEN);
                    pdr->f_teid_len = 1 + 4 + OGS_IPV4V6_LEN;
                } else if (known->addr.ipv4) {
                    pdr->f_teid.addr = known->addr.addr;
                    pdr->f_teid_len = 1 + 4 + OGS_IPV4_LEN;
                } else {
                    memcpy(pdr->f_teid.addr6, known->addr.addr6, OGS_IPV6_LEN);
                    pdr->f_teid_len = 1 + 4 + OGS_IPV6_LEN;
                }
            } else {
                pdr->f_teid.ipv4 = 1;
                pdr->f_teid.ipv6 = 1;
                pdr->f_teid.ch = 1;
                pdr->f_teid_len = 1;
            }
        }
    }

    charging_urr_create(sess, mbs_sess, pdrs, n);
    return n;
}

static void join_left(smf_mbs_sess_t *mbs_sess, smf_mbs_join_t *join)
{
    smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);

    if (sess)
        smf_mbs_indiv_left(sess, mbs_sess);
}

/* Whether a DL PDR of the MBS session's data has the QER of an associated QoS flow that the PDU session no longer has (the NG-RAN node
 * rejected it): the PDRs are given again, the data of that multicast QoS flow goes over the default QoS flow. */
static bool stale_qers(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    ogs_pfcp_pdr_t *pdrs[OGS_MAX_NUM_OF_PDR];
    int i, n = smf_mbs_indiv_find_pdrs(sess, mbs_sess, pdrs, OGS_ARRAY_SIZE(pdrs));

    for (i = 0; i < n; i++) {
        ogs_pfcp_qer_t *qer = smf_mbs_indiv_own_qer(sess, pdrs[i]);
        smf_mbs_assoc_flow_t *flow = qer ? smf_mbs_assoc_flow_find_by_qfi(sess, qer->qfi) : NULL;

        if (qer && (!flow || flow->state == SMF_MBS_ASSOC_FLOW_TO_DELETE))
            return true;
    }
    return false;
}

/* The observer of the delivery method of the joins (smf_mbs_indiv_set_delivery_observer()): none unless it is set. The charging of the PDU
 * session is told by smf_mbs_indiv_handle_response() when the UPF has taken or dropped the PDRs of the individual delivery, so that a method
 * that the UPF did not take is not reported, and the move itself is not reported as well; smf_pdu_chf_delivery_observer() (src/smf/pdu-chf.c)
 * is the observer for a caller that wants the move itself reported. */
static smf_mbs_indiv_delivery_f delivery_observer;

void smf_mbs_indiv_set_delivery_observer(smf_mbs_indiv_delivery_f observer)
{
    delivery_observer = observer;
}

static void sync_join(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = smf_mbs_sess_find_join(mbs_sess, sess->id);
    bool wanted, keep, individual;

    if (!join)
        return;

    /* Why: the move between an NG-RAN node that supports MBS and one that does not changes the delivery method, which the charging of the PDU session collects.
     * Basis: 3GPP TS 32.255 V19.7.0, clause 5.2.2.24.3. */
    individual = sess->mbs_ngran_support == SMF_MBS_NGRAN_SUPPORT_NO;
    if (individual != join->delivery_individual) {
        join->delivery_individual = individual;
        if (delivery_observer)
            delivery_observer(sess, mbs_sess, individual);
    }

    if (join->n4_pending)
        return;
    wanted = smf_mbs_indiv_wanted(sess, mbs_sess);
    keep = smf_mbs_indiv_keep_wanted(sess, mbs_sess);

    if (wanted && !join->n4_associated) {
        /* the leave of the UE is told from now on: the DL PDRs that this puts in the PFCP session come out with it */
        smf_mbs_join_set_leave_callback(join_left);
        if (smf_5gc_pfcp_send_mbs_association_request(sess, mbs_sess, true) == OGS_OK) {
            join->n4_pending = true;
            join->n4_associated = true;
        }
    } else if (join->n4_associated && (join->qos_changed || stale_qers(sess, mbs_sess) || (!wanted && !keep))) {
        join->qos_changed = false;
        if (sess->pfcp_node && sess->upf_n4_seid &&
                smf_5gc_pfcp_send_mbs_association_request(sess, mbs_sess, false) == OGS_OK)
            join->n4_pending = true;
        join->n4_associated = false;
        /* the FAR that drops goes with the PDRs, with the request or with the PFCP session */
        if (!join->n4_pending)
            smf_mbs_indiv_drop_far_remove(sess, mbs_sess);
    } else if (join->n4_associated && wanted && join->n4_suspended) {
        /* the MBS session is activated again: the DL PDRs forward the data to the N3 tunnel again.
         * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
        if (smf_5gc_pfcp_send_mbs_suspension_request(sess, mbs_sess, true) == OGS_OK)
            join->n4_pending = true;
    } else if (join->n4_associated && keep && !join->n4_suspended) {
        /* the MBS session is deactivated: the UPF keeps receiving its data over N19mb, and the DL PDRs drop it.
         * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
        if (smf_5gc_pfcp_send_mbs_suspension_request(sess, mbs_sess, false) == OGS_OK)
            join->n4_pending = true;
    }
}

void smf_mbs_indiv_sync(smf_sess_t *sess)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_ctx_cons_t *cons = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess)
        sync_join(sess, mbs_sess);
    for (cons = smf_mbs_ctx_cons_first_any(); cons; cons = smf_mbs_ctx_cons_next_any(cons)) {
        mbs_sess = smf_mbs_ctx_cons_stand_in(cons);
        if (mbs_sess)
            sync_join(sess, mbs_sess);
    }
}

void smf_mbs_indiv_ngran_support(smf_sess_t *sess, bool supported)
{
    ogs_assert(sess);

    sess->mbs_ngran_support = supported ? SMF_MBS_NGRAN_SUPPORT_YES : SMF_MBS_NGRAN_SUPPORT_NO;
    smf_mbs_indiv_sync(sess);
}

void smf_mbs_indiv_ngran_support_level(smf_sess_t *sess, int level)
{
    ogs_assert(sess);

    sess->mbs_ngran_rrc_inactive = level >= 2;
    smf_mbs_indiv_ngran_support(sess, level > 0);
}

void smf_mbs_indiv_session_changed(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&mbs_sess->joined_sess_list, join) {
        smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);

        if (sess)
            sync_join(sess, mbs_sess);
    }
}

void smf_mbs_indiv_qos_changed(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL;

    ogs_assert(sess);
    ogs_assert(mbs_sess);

    join = smf_mbs_sess_find_join(mbs_sess, sess->id);
    if (!join || !join->n4_associated)
        return;
    join->qos_changed = true;
    sync_join(sess, mbs_sess);
}

void smf_mbs_indiv_transport_changed(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL;

    ogs_assert(mbs_sess);

    if (!smf_mbs_indiv_multicast_transport(mbs_sess))
        return;

    ogs_list_for_each(&mbs_sess->joined_sess_list, join) {
        smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);

        /* the one whose PDRs are in the UPF; the request that is on its way has the transport as it was built */
        if (!sess || !join->n4_associated || join->n4_pending || !sess->pfcp_node || !sess->upf_n4_seid)
            continue;
        if (smf_5gc_pfcp_send_mbs_transport_request(sess, mbs_sess) == OGS_OK)
            join->n4_pending = true;
    }
}

void smf_mbs_indiv_handle_transport_response(smf_sess_t *sess, ogs_pool_id_t mbs_sess_id, uint8_t cause)
{
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(mbs_sess_id);
    smf_mbs_join_t *join = mbs_sess ? smf_mbs_sess_find_join(mbs_sess, sess->id) : NULL;

    ogs_assert(sess);

    if (join)
        join->n4_pending = false;
    /* the PDU session stays associated: the UPF keeps the DL PDRs, and the data stops reaching it when its tree is gone */
    if (cause != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        ogs_warn("[%s:%d] PFCP Cause [%d]: the UPF did not take the new multicast transport of the MBS session", supi_of(sess), sess->psi,
                cause);

    /* A change that came while the request was on its way */
    smf_mbs_indiv_sync(sess);
}

void smf_mbs_indiv_left(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    smf_ue_t *smf_ue = NULL;
    smf_mbs_join_t *join = NULL;

    ogs_assert(sess);
    ogs_assert(mbs_sess);

    /* A PDU session that is removed has left the list of its UE, and its PFCP session is deleted: nothing is modified in it */
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    if (!smf_ue || smf_sess_find_by_psi(smf_ue, sess->psi) != sess)
        return;

    join = smf_mbs_sess_find_join(mbs_sess, sess->id);
    if (!join || !join->n4_associated)
        return;

    /* The DL PDRs that were created to receive the MBS session data are removed.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
    join->n4_associated = false;
    if (sess->pfcp_node && sess->upf_n4_seid &&
            smf_5gc_pfcp_send_mbs_association_request(sess, mbs_sess, false) == OGS_OK)
        smf_pdu_chf_usage_awaited(sess, mbs_sess);
}

static bool same_address(const ogs_ip_t *a, const ogs_ip_t *b)
{
    if (a->ipv4 != b->ipv4 || a->ipv6 != b->ipv6)
        return false;
    if (a->ipv4 && a->addr != b->addr)
        return false;
    if (a->ipv6 && memcmp(a->addr6, b->addr6, OGS_IPV6_LEN) != 0)
        return false;
    return true;
}

/* The MB-UPF is to send the data of the session to the tunnel of the UPF, or to stop: the MB-SMF of the session is asked for it, which
 * is this SMF for a session that it holds. Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.1.3 (step 11b) and 7.2.2.2 (step 4). */
static void n19mb_apply(smf_mbs_sess_t *mbs_sess, bool start, const ogs_ip_t *addr, uint32_t teid)
{
    if (mbs_sess->cons_id) {
        smf_mbs_ctx_cons_t *cons = smf_mbs_ctx_cons_find_by_id(mbs_sess->cons_id);

        if (cons)
            smf_mbs_ctx_cons_send_context_update(cons, start, addr, teid);
        return;
    }
    smf_mbs_sess_n19mb_apply(mbs_sess, start, addr, teid);
}

void smf_mbs_indiv_handle_n4_information(smf_sess_t *sess, const ogs_pfcp_mbs_session_n4_info_t *info)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_n19mb_upf_t *upf = NULL;

    ogs_assert(sess);
    ogs_assert(info);

    mbs_sess = find_session(info->id, info->id_len, info->area_session_id_presence, info->area_session_id);
    if (!mbs_sess) {
        ogs_warn("[%s:%d] MBS Session N4 Information of an MBS session this MB-SMF does not hold", supi_of(sess), sess->psi);
        return;
    }

    /* The UPF removes the N19mb DL tunnel, and the MB-UPF is to stop sending the data towards it. The SMF asks the MB-SMF to, which it
     * is combined with. Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
    if (info->flags.n19dtr) {
        upf = smf_mbs_indiv_find_upf(mbs_sess, sess->pfcp_node);
        if (upf) {
            if (!mbs_sess->release_triggered)
                n19mb_apply(mbs_sess, false, &upf->addr, upf->teid);
            ogs_list_remove(&mbs_sess->n19mb_upf_list, upf);
            ogs_free(upf);
        }
        return;
    }

    if (!info->n19mb_dl_tunnel_presence) {
        /* Multicast transport: the UPF has joined the multicast tree, or has not. */
        if (smf_mbs_indiv_multicast_transport(mbs_sess) && !info->flags.jmti)
            ogs_warn("[%s:%d] MBS Session[%d]: the UPF did not say that it joined the multicast tree", supi_of(sess), sess->psi,
                    mbs_sess->index);
        return;
    }

    {
        ogs_pfcp_f_teid_t f_teid = info->n19mb_dl_tunnel;
        ogs_ip_t addr;
        uint32_t teid;

        if (ogs_pfcp_f_teid_to_ip(&f_teid, &addr) != OGS_OK)
            return;
        teid = be32toh(f_teid.teid);

        upf = smf_mbs_indiv_find_upf(mbs_sess, sess->pfcp_node);
        if (upf && (upf->teid != teid || !same_address(&upf->addr, &addr))) {
            /* The UPF has another tunnel now: the MB-UPF stops sending to the old one. */
            n19mb_apply(mbs_sess, false, &upf->addr, upf->teid);
            upf->started = false;
        }
        if (!upf) {
            upf = ogs_calloc(1, sizeof(*upf));
            ogs_assert(upf);
            upf->node = sess->pfcp_node;
            ogs_list_add(&mbs_sess->n19mb_upf_list, upf);
        }
        upf->addr = addr;
        upf->teid = teid;

        /* The MB-UPF is told to send the data to the tunnel when the UPF newly allocated it (NN19DT). Without that indication the UPF
         * allocated it earlier, for a PDU session of this SMF or of another, and the MB-SMF was told then; the tunnel is kept to be given
         * back when the UPF removes it (N19DTR). Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3; 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
        if (!upf->started && info->flags.nn19dt) {
            n19mb_apply(mbs_sess, true, &upf->addr, upf->teid);
            upf->started = true;
        }
    }
}

void smf_mbs_indiv_handle_response_informations(smf_sess_t *sess, ogs_pfcp_tlv_mbs_session_n4_information_t *infos)
{
    int i;

    ogs_assert(sess);

    if (!infos)
        return;
    for (i = 0; i < OGS_PFCP_MAX_NUM_OF_MBS_N4_INFO; i++) {
        ogs_pfcp_mbs_session_n4_info_t info;

        if (!infos[i].presence)
            break;
        memset(&info, 0, sizeof(info));
        if (ogs_pfcp_parse_mbs_session_n4_information(&info, &infos[i]) != 0) {
            ogs_error("[%s:%d] MBS Session N4 Information IE is not as long as it has to be", supi_of(sess), sess->psi);
            continue;
        }
        smf_mbs_indiv_handle_n4_information(sess, &info);
    }
}

void smf_mbs_indiv_handle_response(smf_sess_t *sess, ogs_pool_id_t mbs_sess_id, bool associate, uint8_t cause)
{
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(mbs_sess_id);
    smf_mbs_join_t *join = mbs_sess ? smf_mbs_sess_find_join(mbs_sess, sess->id) : NULL;

    ogs_assert(sess);

    if (join)
        join->n4_pending = false;

    if (cause != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        ogs_warn("[%s:%d] PFCP Cause [%d]: the MBS session was not %s the PFCP session", supi_of(sess), sess->psi, cause,
                associate ? "associated with" : "dissociated from");
        /* a leave that waited for the answer is reported without the usage that the UPF did not give */
        if (!associate && mbs_sess)
            smf_pdu_chf_usage_settled(sess, mbs_sess);
        /* The UPF refused: the PDRs are not there, and the SMF does not ask again until something changes. */
        if (associate && mbs_sess) {
            ogs_pfcp_pdr_t *pdrs[OGS_MAX_NUM_OF_PDR];
            int i, n = smf_mbs_indiv_find_pdrs(sess, mbs_sess, pdrs, OGS_ARRAY_SIZE(pdrs));

            for (i = 0; i < n; i++)
                smf_mbs_indiv_pdr_remove(sess, pdrs[i]);
            smf_mbs_indiv_charging_urr_drop(sess, mbs_sess);
            if (join)
                join->n4_associated = false;
        }
        return;
    }

    /* Why: the UPF took the association, so the multicast MBS session reaches the PDU session by the PDRs of its own PFCP session
     * (5GC individual MBS traffic delivery), and by the shared N3mb tunnel again once it took the dissociation; the time of the
     * method that ends is closed at the CHF.
     * Basis: 3GPP TS 32.255 V19.7.0, clause 5.1.3. */
    if (mbs_sess) {
        /* the usage reports of the answer were taken before: a leave that waited for them is reported with them */
        if (!associate)
            smf_pdu_chf_usage_settled(sess, mbs_sess);
        smf_pdu_chf_delivery_changed(sess, mbs_sess, associate ? SMF_PDU_CHF_DELIVERY_INDIVIDUAL : SMF_PDU_CHF_DELIVERY_SHARED);
    }

    /* A change that came while the request was on its way */
    smf_mbs_indiv_sync(sess);
}

void smf_mbs_indiv_handle_keep_response(smf_sess_t *sess, ogs_pool_id_t mbs_sess_id, bool resume, uint8_t cause)
{
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(mbs_sess_id);
    smf_mbs_join_t *join = mbs_sess ? smf_mbs_sess_find_join(mbs_sess, sess->id) : NULL;
    ogs_pfcp_far_t *drop = mbs_sess ? smf_mbs_indiv_drop_far(sess, mbs_sess) : NULL;

    ogs_assert(sess);

    /* the PDU session left the MBS session while the request was on its way: its PDRs and the FAR went with the dissociation */
    if (!join)
        return;
    join->n4_pending = false;

    if (cause != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        ogs_warn("[%s:%d] PFCP Cause [%d]: the DL PDRs of MBS session[%d] were not %s", supi_of(sess), sess->psi, cause, mbs_sess->index,
                resume ? "given the FAR of the N3 tunnel again" : "kept with a FAR that drops");
        /* what the UPF has is what it had: nothing of the request is taken over, and the SMF does not ask again until something changes */
        if (!resume)
            smf_mbs_indiv_drop_far_remove(sess, mbs_sess);
        return;
    }

    if (resume) {
        /* the PDRs that have the FAR that drops go back to the FAR of the N3 tunnel with it */
        smf_mbs_indiv_drop_far_remove(sess, mbs_sess);
    } else if (drop) {
        smf_mbs_indiv_pdrs_follow(sess, mbs_sess, drop);
        join->n4_suspended = true;
    }

    /* A change that came while the request was on its way */
    smf_mbs_indiv_sync(sess);
}

/* The Volume Measurement IE of a usage report: the flags octet and an 8-octet field for each of the six flags that is set.
 * ogs_pfcp_parse_volume_measurement() asserts on another length, so the IE of a peer is checked first.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 8.2.44. */
static bool read_volume(const ogs_pfcp_tlv_volume_measurement_t *volume, ogs_pfcp_volume_measurement_t *vm)
{
    const uint8_t *d = volume->data;
    int expected = 1, flags;

    memset(vm, 0, sizeof(*vm));
    if (!d || volume->len < 1)
        return false;
    for (flags = d[0] & 0x3f; flags; flags >>= 1)
        expected += (flags & 1) ? 8 : 0;
    return volume->len == expected && ogs_pfcp_parse_volume_measurement(vm, (ogs_tlv_octet_t *)volume) >= 0;
}

bool smf_mbs_indiv_take_usage_report(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, const char *source, const ogs_pfcp_tlv_urr_id_t *urr_id,
        const ogs_pfcp_tlv_ur_seqn_t *seqn, const ogs_pfcp_tlv_volume_measurement_t *volume)
{
    smf_mbs_join_t *join = NULL;
    ogs_pfcp_volume_measurement_t vm;

    ogs_assert(sess);
    ogs_assert(source);
    ogs_assert(urr_id);

    if (!urr_id->presence)
        return false;

    if (mbs_sess) {
        /* the answer to the dissociation of the MBS session: the PDU session may have left it since, and its join is gone */
        join = smf_mbs_sess_find_join(mbs_sess, sess->id);
    } else {
        smf_mbs_sess_t *candidate = NULL;

        ogs_list_for_each(&smf_self()->smf_mbs_sess_list, candidate) {
            smf_mbs_join_t *j = smf_mbs_sess_find_join(candidate, sess->id);

            if (j && j->urr_id && j->urr_id == urr_id->u32) {
                mbs_sess = candidate;
                join = j;
                break;
            }
        }
        if (!join)
            return false;
    }

    /* the Volume Measurement of the URR: the UPF reports all the counters of the volume, the usage of the downlink is the one of the MBS data */
    memset(&vm, 0, sizeof(vm));
    if (volume && volume->presence && !read_volume(volume, &vm)) {
        ogs_error("[%s:%d] MBS Session[%d]: the Volume Measurement of the usage report [%s] of URR [%u] cannot be read", supi_of(sess),
                sess->psi, mbs_sess->index, source, urr_id->u32);
        return true;
    }

    if (join) {
        join->usage_reports++;
        if (vm.tovol)
            join->usage_total_volume += vm.total_volume;
        if (vm.dlvol)
            join->usage_downlink_volume += vm.downlink_volume;
    }
    /* Why: the volume that the UPF counted for the PDU session is the usage of the individual delivery that the charging information has.
     * Basis: 3GPP TS 32.255 V19.7.0, clause 5.1.3. */
    if (vm.dlvol || vm.tovol)
        smf_pdu_chf_usage(sess, mbs_sess, vm.dlvol ? vm.downlink_volume : vm.total_volume);
    ogs_info("[%s:%d] MBS Session[%d]: usage report [%s] URR [%u] UR-SEQN [%u] total [%" PRIu64 "] downlink [%" PRIu64
            "] octets (PDU session so far: [%" PRIu64 "] total, [%" PRIu64 "] downlink in [%u] reports)", supi_of(sess), sess->psi,
            mbs_sess->index, source, urr_id->u32, (seqn && seqn->presence) ? seqn->u32 : 0, vm.tovol ? vm.total_volume : 0,
            vm.dlvol ? vm.downlink_volume : 0, join ? join->usage_total_volume : 0, join ? join->usage_downlink_volume : 0,
            join ? join->usage_reports : 0);
    return true;
}

bool smf_mbs_indiv_take_usage_report_of_report_request(smf_sess_t *sess, const ogs_pfcp_tlv_usage_report_session_report_request_t *report)
{
    ogs_assert(report);

    return smf_mbs_indiv_take_usage_report(sess, NULL, "Session Report Request", &report->urr_id, &report->ur_seqn,
            &report->volume_measurement);
}

void smf_mbs_indiv_take_usage_reports_of_deletion_response(smf_sess_t *sess, const ogs_pfcp_session_deletion_response_t *rsp)
{
    int i;

    ogs_assert(rsp);

    for (i = 0; i < (int)OGS_ARRAY_SIZE(rsp->usage_report) && rsp->usage_report[i].presence; i++)
        smf_mbs_indiv_take_usage_report(sess, NULL, "Session Deletion Response", &rsp->usage_report[i].urr_id,
                &rsp->usage_report[i].ur_seqn, &rsp->usage_report[i].volume_measurement);
}

void smf_mbs_indiv_take_usage_reports_of_modification_response(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess,
        const ogs_pfcp_session_modification_response_t *rsp)
{
    int i;

    ogs_assert(rsp);

    for (i = 0; i < (int)OGS_ARRAY_SIZE(rsp->usage_report) && rsp->usage_report[i].presence; i++)
        smf_mbs_indiv_take_usage_report(sess, mbs_sess, "Session Modification Response", &rsp->usage_report[i].urr_id,
                &rsp->usage_report[i].ur_seqn, &rsp->usage_report[i].volume_measurement);
}
