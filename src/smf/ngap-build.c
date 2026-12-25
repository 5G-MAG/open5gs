/*
 * Copyright (C) 2019,2020 by Sukchan Lee <acetcom@gmail.com>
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

#include "ngap-build.h"
#include "mbs-nas.h"
#include "mbs-assistance.h"
#include "mbs-ctxcons.h"
#include "mbs-join.h"
#include "mbs-qosflow.h"

/**
 * Fill common QoS flow level parameters: 5QI, ARP, and optional GBR/MBR.
 */
static void fill_qos_level_parameters(
    NGAP_QosFlowLevelQosParameters_t *params,
    const ogs_qos_t *qos,
    bool include_gbr)
{
    NGAP_AllocationAndRetentionPriority_t
        *allocationAndRetentionPriority = NULL;
    NGAP_QosCharacteristics_t *qosCharacteristics = NULL;
    NGAP_NonDynamic5QIDescriptor_t *nonDynamic5QI = NULL;

    ogs_assert(params);
    ogs_assert(qos);

    /* Allocation and Retention Priority */
    if (!params->allocationAndRetentionPriority) {
        params->allocationAndRetentionPriority =
            CALLOC(1, sizeof(*params->allocationAndRetentionPriority));
        ogs_assert(params->allocationAndRetentionPriority);
    }
    allocationAndRetentionPriority = params->allocationAndRetentionPriority;

    allocationAndRetentionPriority->priorityLevelARP = qos->arp.priority_level;
    if (qos->arp.pre_emption_capability == OGS_5GC_PRE_EMPTION_ENABLED)
        allocationAndRetentionPriority->pre_emptionCapability =
            NGAP_Pre_emptionCapability_may_trigger_pre_emption;
    if (qos->arp.pre_emption_vulnerability == OGS_5GC_PRE_EMPTION_ENABLED)
        allocationAndRetentionPriority->pre_emptionVulnerability =
            NGAP_Pre_emptionVulnerability_pre_emptable;

    /* Non-Dynamic 5QI Descriptor */
    if (!params->qosCharacteristics) {
        params->qosCharacteristics =
            CALLOC(1, sizeof(*params->qosCharacteristics));
        ogs_assert(params->qosCharacteristics);
    }
    qosCharacteristics = params->qosCharacteristics;
    qosCharacteristics->choice.nonDynamic5QI = nonDynamic5QI =
        CALLOC(1, sizeof(struct NGAP_NonDynamic5QIDescriptor));
    ogs_assert(nonDynamic5QI);
    qosCharacteristics->present = NGAP_QosCharacteristics_PR_nonDynamic5QI;

    nonDynamic5QI->fiveQI = qos->index;

    /* Optional GBR/MBR Information */
    if (include_gbr &&
        qos->mbr.downlink && qos->mbr.uplink &&
        qos->gbr.downlink && qos->gbr.uplink) {
        NGAP_GBR_QosInformation_t *gBR_QosInformation =
            params->gBR_QosInformation = CALLOC(1, sizeof(*gBR_QosInformation));
        ogs_assert(gBR_QosInformation);

        ogs_assert(qos->mbr.downlink <= OGS_MAX_BITRATE_NGAP);
        ogs_assert(qos->mbr.uplink <= OGS_MAX_BITRATE_NGAP);
        ogs_assert(qos->gbr.downlink <= OGS_MAX_BITRATE_NGAP);
        ogs_assert(qos->gbr.uplink <= OGS_MAX_BITRATE_NGAP);

        asn_uint642INTEGER(&gBR_QosInformation->maximumFlowBitRateDL,
                qos->mbr.downlink);
        asn_uint642INTEGER(&gBR_QosInformation->maximumFlowBitRateUL,
                qos->mbr.uplink);
        asn_uint642INTEGER(&gBR_QosInformation->
                guaranteedFlowBitRateDL, qos->gbr.downlink);
        asn_uint642INTEGER(&gBR_QosInformation->
                guaranteedFlowBitRateUL, qos->gbr.uplink);

        if (qos->qnc) {
            gBR_QosInformation->notificationControl =
                CALLOC(1, sizeof(*gBR_QosInformation->notificationControl));
            ogs_assert(gBR_QosInformation->notificationControl);
            *gBR_QosInformation->notificationControl =
                NGAP_NotificationControl_notification_requested;
        }
    } else if (include_gbr &&
               (qos->mbr.downlink || qos->mbr.uplink ||
                qos->gbr.downlink || qos->gbr.uplink)) {
        ogs_error("Missing one or more MBR/GBR parameters; "
                "defaulting to Non-GBR flow ");
        ogs_error("    MBR[DL:%lld,UL:%lld]",
            (long long)qos->mbr.downlink, (long long)qos->mbr.uplink);
        ogs_error("    GBR[DL:%lld,UL:%lld]",
            (long long)qos->gbr.downlink, (long long)qos->gbr.uplink);
    }
}


/*
 * The QoS Flow Level QoS Parameters of a QoS flow dedicated for multicast: those of the multicast QoS flow, which has no uplink. A GBR flow has
 * the GBR QoS Information with the GFBR and the MFBR of the multicast QoS flow in the downlink and 0 in the uplink.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 6.6.
 */
static void fill_assoc_qos_level_parameters(NGAP_QosFlowLevelQosParameters_t *params, const smf_mbs_assoc_flow_t *flow)
{
    NGAP_GBR_QosInformation_t *gbr = NULL;

    fill_qos_level_parameters(params, &flow->qos, false);
    if (!smf_mbs_assoc_flow_is_gbr(flow))
        return;

    ogs_assert(flow->qos.mbr.downlink <= OGS_MAX_BITRATE_NGAP);
    ogs_assert(flow->qos.gbr.downlink <= OGS_MAX_BITRATE_NGAP);
    gbr = params->gBR_QosInformation = CALLOC(1, sizeof(*gbr));
    ogs_assert(gbr);
    asn_uint642INTEGER(&gbr->maximumFlowBitRateDL, flow->qos.mbr.downlink);
    asn_uint642INTEGER(&gbr->maximumFlowBitRateUL, 0);
    asn_uint642INTEGER(&gbr->guaranteedFlowBitRateDL, flow->qos.gbr.downlink);
    asn_uint642INTEGER(&gbr->guaranteedFlowBitRateUL, 0);
    if (flow->has_max_packet_loss_rate_dl) {
        gbr->maximumPacketLossRateDL = CALLOC(1, sizeof(*gbr->maximumPacketLossRateDL));
        ogs_assert(gbr->maximumPacketLossRateDL);
        *gbr->maximumPacketLossRateDL = flow->max_packet_loss_rate_dl;
    }
}


/*
 * The Alternative QoS Parameters Set List and the PDU Set QoS Parameters of a QoS flow (TS 38.413 V19.1.0 clauses 9.3.1.152 and 9.3.1.153 and the
 * PDU Set QoS Parameters IE of the QoS Flow Level QoS Parameters IE; TS 29.512 V19.7.0 clauses 4.2.6.2.1 and 4.2.6.6.2). The list is an
 * extension of the GBR QoS Information, so it goes with GBR flows only; the index of an item is its position in the list, 1 having the
 * highest priority. The packet delay budget is in units of 0.5 ms (clause 9.3.1.80) and the PDU Set delay budget in 0.01 ms (clause 9.3.1.135).
 */
static NGAP_PacketErrorRate_t *per_alloc(const char *string)
{
    NGAP_PacketErrorRate_t *per = NULL;

    if (!string || !string[0])
        return NULL;
    /* PacketErrRate of TS 29.571: one digit, "E-", one digit; the scalar and the exponent of TS 38.413 clause 9.3.1.80 are 0 to 9 */
    if (strlen(string) != 4 || string[0] < '0' || string[0] > '9' || string[1] != 'E' || string[2] != '-' ||
            string[3] < '0' || string[3] > '9') {
        ogs_error("The packet error rate [%s] is not of the form of PacketErrRate (digit, E-, digit) and is not sent", string);
        return NULL;
    }
    per = CALLOC(1, sizeof(*per));
    ogs_assert(per);
    per->pERScalar = string[0] - '0';
    per->pERExponent = string[3] - '0';
    return per;
}

static void alt_item_add_ext(NGAP_AlternativeQoSParaSetItem_t *item, long id, int present, void *value)
{
    NGAP_ProtocolExtensionContainer_14713P19_t *container = (NGAP_ProtocolExtensionContainer_14713P19_t *)item->iE_Extensions;
    NGAP_AlternativeQoSParaSetItem_ExtIEs_t *ext = NULL;

    if (!container) {
        container = CALLOC(1, sizeof(*container));
        ogs_assert(container);
        item->iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)container;
    }
    ext = CALLOC(1, sizeof(*ext));
    ogs_assert(ext);
    ASN_SEQUENCE_ADD(&container->list, ext);
    ext->id = id;
    ext->criticality = NGAP_Criticality_ignore;
    ext->extensionValue.present = present;
    switch (present) {
    case NGAP_AlternativeQoSParaSetItem_ExtIEs__extensionValue_PR_ExtendedPacketDelayBudget:
        ext->extensionValue.choice.ExtendedPacketDelayBudget = value;
        break;
    case NGAP_AlternativeQoSParaSetItem_ExtIEs__extensionValue_PR_ExtendedPacketDelayBudget_1:
        ext->extensionValue.choice.ExtendedPacketDelayBudget_1 = value;
        break;
    case NGAP_AlternativeQoSParaSetItem_ExtIEs__extensionValue_PR_PacketErrorRate:
        ext->extensionValue.choice.PacketErrorRate = value;
        break;
    default:
        ext->extensionValue.choice.PacketErrorRate_1 = value;
        break;
    }
}

static long *long_alloc(long value)
{
    long *p = CALLOC(1, sizeof(*p));

    ogs_assert(p);
    *p = value;
    return p;
}

static NGAP_PDUsetQoSInformation_t *pdu_set_information(const ogs_pdu_set_qos_t *pdu_set)
{
    NGAP_PDUsetQoSInformation_t *info = NULL;

    if (!pdu_set->presence)
        return NULL;
    info = CALLOC(1, sizeof(*info));
    ogs_assert(info);
    if (pdu_set->delay_budget_presence && pdu_set->delay_budget >= 1 && pdu_set->delay_budget <= 65535)
        info->pduSetDelayBudget = long_alloc(pdu_set->delay_budget);
    else if (pdu_set->delay_budget_presence)
        ogs_error("The PDU Set delay budget [%u] is outside of 1 to 65535 (0.01 ms) and is not sent", pdu_set->delay_budget);
    info->pduSetErrorRate = per_alloc(pdu_set->error_rate);
    if (pdu_set->handling_info == OGS_PDU_SET_ALL_PDUS_NEEDED)
        info->pduSetIntegratedHandlingInformation =
            long_alloc(NGAP_PDUsetQoSInformation__pduSetIntegratedHandlingInformation_true);
    else if (pdu_set->handling_info == OGS_PDU_SET_ALL_PDUS_NOT_NEEDED)
        info->pduSetIntegratedHandlingInformation =
            long_alloc(NGAP_PDUsetQoSInformation__pduSetIntegratedHandlingInformation_false);
    return info;
}

static void qos_flow_alt_and_pdu_set(NGAP_QosFlowLevelQosParameters_t *params, const smf_bearer_t *qos_flow)
{
    NGAP_PacketErrorRate_t *per = NULL;
    int i;

    if (!qos_flow)
        return;

    if (params->gBR_QosInformation && qos_flow->alt_qos.num_of_set) {
        NGAP_ProtocolExtensionContainer_14713P128_t *container = CALLOC(1, sizeof(*container));
        NGAP_GBR_QosInformation_ExtIEs_t *ext = CALLOC(1, sizeof(*ext));
        NGAP_AlternativeQoSParaSetList_t *list = CALLOC(1, sizeof(*list));

        ogs_assert(container);
        ogs_assert(ext);
        ogs_assert(list);
        for (i = 0; i < qos_flow->alt_qos.num_of_set; i++) {
            const ogs_alt_qos_t *alt = &qos_flow->alt_qos;
            NGAP_AlternativeQoSParaSetItem_t *item = CALLOC(1, sizeof(*item));

            ogs_assert(item);
            ASN_SEQUENCE_ADD(&list->list, item);
            item->alternativeQoSParaSetIndex = i + 1;
            if (alt->set[i].gbr.downlink) {
                item->guaranteedFlowBitRateDL = CALLOC(1, sizeof(*item->guaranteedFlowBitRateDL));
                ogs_assert(item->guaranteedFlowBitRateDL);
                asn_uint642INTEGER(item->guaranteedFlowBitRateDL, alt->set[i].gbr.downlink);
            }
            if (alt->set[i].gbr.uplink) {
                item->guaranteedFlowBitRateUL = CALLOC(1, sizeof(*item->guaranteedFlowBitRateUL));
                ogs_assert(item->guaranteedFlowBitRateUL);
                asn_uint642INTEGER(item->guaranteedFlowBitRateUL, alt->set[i].gbr.uplink);
            }
            if (alt->set[i].pdb_presence) {
                if (alt->set[i].pdb * 2 <= 1023)
                    item->packetDelayBudget = long_alloc(alt->set[i].pdb * 2);
                else
                    ogs_error("The packet delay budget [%u ms] of the alternative set is outside of 0.5 ms units up to 1023 and is not sent",
                            alt->set[i].pdb);
            }
            item->packetErrorRate = per_alloc(alt->set[i].per);

            /* the PDU Set delay budgets and error rates of the set (clause 9.3.1.151) */
            if (alt->set[i].pdu_set_dl.presence && alt->set[i].pdu_set_dl.delay_budget_presence)
                alt_item_add_ext(item, NGAP_ProtocolIE_ID_id_PduSetDelayBudgetDownlink,
                        NGAP_AlternativeQoSParaSetItem_ExtIEs__extensionValue_PR_ExtendedPacketDelayBudget,
                        long_alloc(alt->set[i].pdu_set_dl.delay_budget));
            if (alt->set[i].pdu_set_ul.presence && alt->set[i].pdu_set_ul.delay_budget_presence)
                alt_item_add_ext(item, NGAP_ProtocolIE_ID_id_PduSetDelayBudgetUplink,
                        NGAP_AlternativeQoSParaSetItem_ExtIEs__extensionValue_PR_ExtendedPacketDelayBudget_1,
                        long_alloc(alt->set[i].pdu_set_ul.delay_budget));
            if (alt->set[i].pdu_set_dl.presence && (per = per_alloc(alt->set[i].pdu_set_dl.error_rate)))
                alt_item_add_ext(item, NGAP_ProtocolIE_ID_id_PduSetErrorRateDownlink,
                        NGAP_AlternativeQoSParaSetItem_ExtIEs__extensionValue_PR_PacketErrorRate, per);
            if (alt->set[i].pdu_set_ul.presence && (per = per_alloc(alt->set[i].pdu_set_ul.error_rate)))
                alt_item_add_ext(item, NGAP_ProtocolIE_ID_id_PduSetErrorRateUplink,
                        NGAP_AlternativeQoSParaSetItem_ExtIEs__extensionValue_PR_PacketErrorRate_1, per);
        }
        ASN_SEQUENCE_ADD(&container->list, ext);
        ext->id = NGAP_ProtocolIE_ID_id_AlternativeQoSParaSetList;
        ext->criticality = NGAP_Criticality_ignore;
        ext->extensionValue.present = NGAP_GBR_QosInformation_ExtIEs__extensionValue_PR_AlternativeQoSParaSetList;
        ext->extensionValue.choice.AlternativeQoSParaSetList = list;
        params->gBR_QosInformation->iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)container;
    }

    if (qos_flow->pdu_set_dl.presence || qos_flow->pdu_set_ul.presence) {
        NGAP_ProtocolExtensionContainer_14713P343_t *container = (NGAP_ProtocolExtensionContainer_14713P343_t *)params->iE_Extensions;
        NGAP_QosFlowLevelQosParameters_ExtIEs_t *ext = CALLOC(1, sizeof(*ext));
        NGAP_PDUsetQoSParameters_t *pdu_set = CALLOC(1, sizeof(*pdu_set));

        ogs_assert(ext);
        ogs_assert(pdu_set);
        if (!container) {
            container = CALLOC(1, sizeof(*container));
            ogs_assert(container);
            params->iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)container;
        }
        pdu_set->dlPDUSetQoSInformation = pdu_set_information(&qos_flow->pdu_set_dl);
        pdu_set->ulPDUSetQoSInformation = pdu_set_information(&qos_flow->pdu_set_ul);
        ASN_SEQUENCE_ADD(&container->list, ext);
        ext->id = NGAP_ProtocolIE_ID_id_PDUsetQoSParameters;
        ext->criticality = NGAP_Criticality_ignore;
        ext->extensionValue.present = NGAP_QosFlowLevelQosParameters_ExtIEs__extensionValue_PR_PDUsetQoSParameters;
        ext->extensionValue.choice.PDUsetQoSParameters = pdu_set;
    }
}

/*
 * TS 38.413 V19.1.0 clause 9.3.1.266: ECN Marking at UPF Request tells the NG-RAN node to report the congestion information of a
 * QoS flow, as the UP function marks the packets for L4S (TS 29.512 V19.7.0 clause 4.2.6.2.21).
 */
static NGAP_ECNMarkingorCongestionInformationReportingRequest_t *l4s_request(smf_bearer_t *qos_flow)
{
    NGAP_ECNMarkingorCongestionInformationReportingRequest_t *request = NULL;
    long value;

    if (!qos_flow || (qos_flow->l4s.ind == OGS_PCC_RULE_L4S_NONE && !qos_flow->l4s.stop))
        return NULL;
    switch (qos_flow->l4s.ind) {
    case OGS_PCC_RULE_L4S_UL: value = NGAP_ECNMarkingAtUPFRequest_ul; break;
    case OGS_PCC_RULE_L4S_DL: value = NGAP_ECNMarkingAtUPFRequest_dl; break;
    case OGS_PCC_RULE_L4S_UL_DL: value = NGAP_ECNMarkingAtUPFRequest_both; break;
    default: value = NGAP_ECNMarkingAtUPFRequest_stop; break;
    }
    request = CALLOC(1, sizeof(*request));
    ogs_assert(request);
    request->present = NGAP_ECNMarkingorCongestionInformationReportingRequest_PR_eCNMarkingAtUPFRequest;
    request->choice.eCNMarkingAtUPFRequest = value;
    return request;
}

static void l4s_setup_item_ext(NGAP_QosFlowSetupRequestItem_t *item, smf_bearer_t *qos_flow)
{
    NGAP_ProtocolExtensionContainer_14713P350_t *container = NULL;
    NGAP_QosFlowSetupRequestItem_ExtIEs_t *ext = NULL;
    NGAP_ECNMarkingorCongestionInformationReportingRequest_t *request = l4s_request(qos_flow);

    if (!request)
        return;
    container = CALLOC(1, sizeof(*container));
    ogs_assert(container);
    ext = CALLOC(1, sizeof(*ext));
    ogs_assert(ext);
    ASN_SEQUENCE_ADD(&container->list, ext);
    ext->id = NGAP_ProtocolIE_ID_id_ECNMarkingorCongestionInformationReportingRequest;
    ext->criticality = NGAP_Criticality_ignore;
    ext->extensionValue.present = NGAP_QosFlowSetupRequestItem_ExtIEs__extensionValue_PR_ECNMarkingorCongestionInformationReportingRequest;
    ext->extensionValue.choice.ECNMarkingorCongestionInformationReportingRequest = request;
    item->iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)container;
}

static void l4s_modify_item_ext(NGAP_QosFlowAddOrModifyRequestItem_t *item, smf_bearer_t *qos_flow)
{
    NGAP_ProtocolExtensionContainer_14713P339_t *container = NULL;
    NGAP_QosFlowAddOrModifyRequestItem_ExtIEs_t *ext = NULL;
    NGAP_ECNMarkingorCongestionInformationReportingRequest_t *request = l4s_request(qos_flow);

    if (!request)
        return;
    container = CALLOC(1, sizeof(*container));
    ogs_assert(container);
    ext = CALLOC(1, sizeof(*ext));
    ogs_assert(ext);
    ASN_SEQUENCE_ADD(&container->list, ext);
    ext->id = NGAP_ProtocolIE_ID_id_ECNMarkingorCongestionInformationReportingRequest;
    ext->criticality = NGAP_Criticality_ignore;
    ext->extensionValue.present = NGAP_QosFlowAddOrModifyRequestItem_ExtIEs__extensionValue_PR_ECNMarkingorCongestionInformationReportingRequest;
    ext->extensionValue.choice.ECNMarkingorCongestionInformationReportingRequest = request;
    item->iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)container;
}

/* The Associated MBS QoS Flow Setup Request List of the item of an MBS session \p tmgi: each of its MBS QoS flows that the PDU session has a QoS
 * flow dedicated for multicast for, with that flow (the flows that are to be deleted are not named, nor those that the setup leaves out,
 * smf_mbs_assoc_flow_held_back()). The same for the Associated MBS QoS Flow
 * Setup or Modify Request List. Basis: 3GPP TS 38.413 V19.4.0, clauses 9.3.1.211 and 9.3.1.212. */
static void associated_mbs_qos_flows_setup(NGAP_MBSSessionSetupRequestItem_t *mbs_item, smf_sess_t *sess, const ogs_tmgi_t *tmgi)
{
    smf_mbs_assoc_flow_t *flow = NULL;
    NGAP_AssociatedMBSQosFlowSetupRequestList_t *list = NULL;

    ogs_list_for_each(&sess->mbs_assoc_flow_list, flow) {
        NGAP_AssociatedMBSQosFlowSetupRequestItem_t *item = NULL;

        if (flow->state == SMF_MBS_ASSOC_FLOW_TO_DELETE || !smf_mbs_tmgi_equal(&flow->tmgi, tmgi) || smf_mbs_assoc_flow_held_back(sess, flow))
            continue;

        if (!list) {
            list = CALLOC(1, sizeof(*list));
            ogs_assert(list);
            mbs_item->associatedMBSQosFlowSetupRequestList = list;
        }
        item = CALLOC(1, sizeof(*item));
        ogs_assert(item);
        item->mBS_QosFlowIdentifier = flow->mbs_qfi;
        item->associatedUnicastQosFlowIdentifier = flow->qfi;
        ASN_SEQUENCE_ADD(&list->list, item);
    }
}

static void associated_mbs_qos_flows_setup_or_modify(
        NGAP_MBSSessionSetuporModifyRequestItem_t *mbs_item, smf_sess_t *sess, const ogs_tmgi_t *tmgi)
{
    smf_mbs_assoc_flow_t *flow = NULL;
    NGAP_AssociatedMBSQosFlowSetuporModifyRequestList_t *list = NULL;

    ogs_list_for_each(&sess->mbs_assoc_flow_list, flow) {
        NGAP_AssociatedMBSQosFlowSetuporModifyRequestItem_t *item = NULL;

        if (flow->state == SMF_MBS_ASSOC_FLOW_TO_DELETE || !smf_mbs_tmgi_equal(&flow->tmgi, tmgi))
            continue;

        if (!list) {
            list = CALLOC(1, sizeof(*list));
            ogs_assert(list);
            mbs_item->associatedMBSQosFlowSetuporModifyRequestList = list;
        }
        item = CALLOC(1, sizeof(*item));
        ogs_assert(item);
        item->mBS_QosFlowIdentifier = flow->mbs_qfi;
        item->associatedUnicastQosFlowIdentifier = flow->qfi;
        ASN_SEQUENCE_ADD(&list->list, item);
    }
}

static NGAP_MBS_SessionID_t *mbs_session_id_new(const ogs_tmgi_t *tmgi, const char *nid);

/* The MBS Session ID of an entry of the Requested MBS container, with the NID of the MBS session that the UE is in: the one that the entry
 * remembers, which outlives the MBS session, or else that of the MBS session with the TMGI and the Area Session ID of the entry, and not the
 * first one with the TMGI, which can be another part or another session.
 * Basis: 3GPP TS 38.413 V19.4.0, clause 9.3.1.206. */
static NGAP_MBS_SessionID_t *mbs_session_id_of(const smf_mbs_nas_session_info_t *info)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    if (info->nid[0])
        return mbs_session_id_new(&info->tmgi, info->nid);
    mbs_sess = smf_mbs_sess_find_by_tmgi_and_area((ogs_tmgi_t *)&info->tmgi, info->has_area_session_id, info->area_session_id);
    if (!mbs_sess)
        mbs_sess = smf_mbs_sess_find_by_tmgi((ogs_tmgi_t *)&info->tmgi);
    return mbs_session_id_new(&info->tmgi, mbs_sess ? mbs_sess->mbs_session_id.nid : NULL);
}

/* TS 23.247 V19.3.0 clause 7.2.8: "When the service request procedure is executed, the SMF provides the MBS session
 * information indicating that the UE joined the MBS session to the NG-RAN within N2 SM container for the associated PDU
 * Session." The MBS Session Setup Request List (TS 38.413 V19.4.0 clause 9.3.1.211) names the MBS sessions that the PDU
 * session joined, each with the mapping between its MBS QoS flows and the associated QoS flows of the PDU session; without
 * any, the IE is left out. A session of another MB-SMF has no MBS Session Context here and is named by the QoS flows that
 * the PDU session has for it. */
static void joined_mbs_sessions_add(NGAP_PDUSessionResourceSetupRequestTransfer_t *message, smf_sess_t *sess)
{
    NGAP_PDUSessionResourceSetupRequestTransferIEs_t *ie = NULL;
    NGAP_MBSSessionSetupRequestList_t *list = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_ctx_cons_t *cons = NULL;
    smf_mbs_assoc_flow_t *flow = NULL;
    uint16_t area_session_id = 0;

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        NGAP_MBSSessionSetupRequestItem_t *item = NULL;

        if (!smf_mbs_sess_has_joined_ue(mbs_sess, sess->id))
            continue;
        if (list && list->list.count == NGAP_maxnoofMBSSessions)
            break;

        if (!list) {
            ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceSetupRequestTransferIEs_t));
            ogs_assert(ie);
            ASN_SEQUENCE_ADD(message->protocolIEs, ie);

            ie->id = NGAP_ProtocolIE_ID_id_MBSSessionSetupRequestList;
            ie->criticality = NGAP_Criticality_ignore;
            ie->value.present = NGAP_PDUSessionResourceSetupRequestTransferIEs__value_PR_MBSSessionSetupRequestList;

            list = CALLOC(1, sizeof(*list));
            ogs_assert(list);
            ie->value.choice.MBSSessionSetupRequestList = list;
        }

        item = CALLOC(1, sizeof(*item));
        ogs_assert(item);
        ASN_SEQUENCE_ADD(&list->list, item);

        /* the MBS Session ID has the NID of an MBS session of an SNPN
         * Basis: 3GPP TS 38.413 V19.4.0, clause 9.3.1.206. */
        item->mBS_SessionID = mbs_session_id_new(mbs_sess->tmgi, mbs_sess->mbs_session_id.nid);
        /* the MBS assistance information of the UE for the session, when it has some (mbs-assistance.h) */
        smf_mbs_assistance_to_setup_item(item, sess, mbs_sess->tmgi);
        associated_mbs_qos_flows_setup(item, sess, mbs_sess->tmgi);

        /* MBS Area Session ID (O, TS 38.413 V19.4.0 clause 9.3.1.211) of the part of a location dependent session */
        if (mbs_sess->location_dependent) {
            item->mBS_AreaSessionID = CALLOC(1, sizeof(*item->mBS_AreaSessionID));
            ogs_assert(item->mBS_AreaSessionID);
            *item->mBS_AreaSessionID = mbs_sess->area_session_id;
        }
    }

    ogs_list_for_each(&sess->mbs_assoc_flow_list, flow) {
        NGAP_MBSSessionSetupRequestItem_t *item = NULL;
        smf_mbs_assoc_flow_t *earlier = NULL;
        bool seen = false;

        if (flow->state == SMF_MBS_ASSOC_FLOW_TO_DELETE || smf_mbs_sess_find_by_tmgi(&flow->tmgi))
            continue;
        /* the first flow of the session of another MB-SMF gives the item, the other flows of it are in that item */
        ogs_list_for_each(&sess->mbs_assoc_flow_list, earlier) {
            if (earlier == flow)
                break;
            if (earlier->state != SMF_MBS_ASSOC_FLOW_TO_DELETE && smf_mbs_tmgi_equal(&earlier->tmgi, &flow->tmgi))
                seen = true;
        }
        if (seen)
            continue;
        if (list && list->list.count == NGAP_maxnoofMBSSessions)
            break;

        if (!list) {
            ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceSetupRequestTransferIEs_t));
            ogs_assert(ie);
            ASN_SEQUENCE_ADD(message->protocolIEs, ie);

            ie->id = NGAP_ProtocolIE_ID_id_MBSSessionSetupRequestList;
            ie->criticality = NGAP_Criticality_ignore;
            ie->value.present = NGAP_PDUSessionResourceSetupRequestTransferIEs__value_PR_MBSSessionSetupRequestList;

            list = CALLOC(1, sizeof(*list));
            ogs_assert(list);
            ie->value.choice.MBSSessionSetupRequestList = list;
        }

        item = CALLOC(1, sizeof(*item));
        ogs_assert(item);
        ASN_SEQUENCE_ADD(&list->list, item);

        item->mBS_SessionID = CALLOC(1, sizeof(*item->mBS_SessionID));
        ogs_assert(item->mBS_SessionID);
        smf_mbs_assistance_to_setup_item(item, sess, &flow->tmgi);
        ogs_ngap_5gs_tmgi_to_ASN(&flow->tmgi, &item->mBS_SessionID->tMGI);
        associated_mbs_qos_flows_setup(item, sess, &flow->tmgi);
    }

    /* the session of another MB-SMF that the PDU session joined and has no QoS flow for yet is named, without any flow */
    for (cons = smf_mbs_ctx_cons_first(); cons; cons = smf_mbs_ctx_cons_next(cons)) {
        NGAP_MBSSessionSetupRequestItem_t *item = NULL;
        bool has_flow = false;

        if (!smf_mbs_ctx_cons_is_ready(cons) || !smf_mbs_ctx_cons_has_joined_ue(cons, sess->id))
            continue;
        ogs_list_for_each(&sess->mbs_assoc_flow_list, flow)
            if (flow->state != SMF_MBS_ASSOC_FLOW_TO_DELETE && smf_mbs_tmgi_equal(&flow->tmgi, &cons->tmgi))
                has_flow = true;
        if (has_flow)
            continue;
        if (list && list->list.count == NGAP_maxnoofMBSSessions)
            break;

        if (!list) {
            ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceSetupRequestTransferIEs_t));
            ogs_assert(ie);
            ASN_SEQUENCE_ADD(message->protocolIEs, ie);

            ie->id = NGAP_ProtocolIE_ID_id_MBSSessionSetupRequestList;
            ie->criticality = NGAP_Criticality_ignore;
            ie->value.present = NGAP_PDUSessionResourceSetupRequestTransferIEs__value_PR_MBSSessionSetupRequestList;

            list = CALLOC(1, sizeof(*list));
            ogs_assert(list);
            ie->value.choice.MBSSessionSetupRequestList = list;
        }

        item = CALLOC(1, sizeof(*item));
        ogs_assert(item);
        ASN_SEQUENCE_ADD(&list->list, item);

        item->mBS_SessionID = CALLOC(1, sizeof(*item->mBS_SessionID));
        ogs_assert(item->mBS_SessionID);
        smf_mbs_assistance_to_setup_item(item, sess, &cons->tmgi);
        ogs_ngap_5gs_tmgi_to_ASN(&cons->tmgi, &item->mBS_SessionID->tMGI);

        /* MBS Area Session ID (O, TS 38.413 V19.4.0 clause 9.3.1.211) of the area that the UE is in, for a location dependent session */
        if (smf_mbs_ctx_cons_joined_area(&cons->tmgi, sess->id, &area_session_id)) {
            item->mBS_AreaSessionID = CALLOC(1, sizeof(*item->mBS_AreaSessionID));
            ogs_assert(item->mBS_AreaSessionID);
            *item->mBS_AreaSessionID = area_session_id;
        }
    }
}

ogs_pkbuf_t *ngap_build_pdu_session_resource_setup_request_transfer(
        smf_sess_t *sess)
{
    smf_bearer_t *qos_flow = NULL;
    smf_mbs_assoc_flow_t *assoc_flow = NULL;
    ogs_ip_t upf_n3_ip;

    NGAP_PDUSessionResourceSetupRequestTransfer_t message;

    NGAP_PDUSessionResourceSetupRequestTransferIEs_t *ie = NULL;
    NGAP_PDUSessionAggregateMaximumBitRate_t *PDUSessionAggregateMaximumBitRate = NULL;
    NGAP_UPTransportLayerInformation_t *UPTransportLayerInformation = NULL;
    NGAP_GTPTunnel_t *gTPTunnel = NULL;
    NGAP_DataForwardingNotPossible_t *DataForwardingNotPossible = NULL;
    NGAP_PDUSessionType_t *PDUSessionType = NULL;
    NGAP_SecurityIndication_t *SecurityIndication = NULL;
    NGAP_QosFlowSetupRequestList_t *QosFlowSetupRequestList = NULL;
    NGAP_QosFlowSetupRequestItem_t *QosFlowSetupRequestItem = NULL;

    ogs_assert(sess);

    ogs_debug("PDUSessionResourceSetupRequestTransfer");
    memset(&message, 0, sizeof(NGAP_PDUSessionResourceSetupRequestTransfer_t));
    message.protocolIEs = ogs_asn_calloc_protocol_ies(
            &asn_DEF_NGAP_PDUSessionResourceSetupRequestTransfer);
    ogs_assert(message.protocolIEs);

    if (sess->session.ambr.downlink || sess->session.ambr.uplink) {
        ie = CALLOC(1,
                sizeof(NGAP_PDUSessionResourceSetupRequestTransferIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(message.protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_PDUSessionAggregateMaximumBitRate;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_PDUSessionResourceSetupRequestTransferIEs__value_PR_PDUSessionAggregateMaximumBitRate;

        PDUSessionAggregateMaximumBitRate =
            CALLOC(1, sizeof(*PDUSessionAggregateMaximumBitRate));
        ogs_assert(PDUSessionAggregateMaximumBitRate);
        ie->value.choice.PDUSessionAggregateMaximumBitRate =
            PDUSessionAggregateMaximumBitRate;

        asn_uint642INTEGER(&PDUSessionAggregateMaximumBitRate->
            pDUSessionAggregateMaximumBitRateUL, sess->session.ambr.uplink);
        asn_uint642INTEGER(&PDUSessionAggregateMaximumBitRate->
            pDUSessionAggregateMaximumBitRateDL, sess->session.ambr.downlink);
    }

    ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceSetupRequestTransferIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(message.protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_UL_NGU_UP_TNLInformation;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_PDUSessionResourceSetupRequestTransferIEs__value_PR_UPTransportLayerInformation;

    UPTransportLayerInformation = CALLOC(1, sizeof(*UPTransportLayerInformation));
    ogs_assert(UPTransportLayerInformation);
    ie->value.choice.UPTransportLayerInformation = UPTransportLayerInformation;

    gTPTunnel = CALLOC(1, sizeof(struct NGAP_GTPTunnel));
    ogs_assert(gTPTunnel);
    UPTransportLayerInformation->present =
        NGAP_UPTransportLayerInformation_PR_gTPTunnel;
    UPTransportLayerInformation->choice.gTPTunnel = gTPTunnel;

    ogs_assert(OGS_OK == ogs_sockaddr_to_ip(
                sess->local_ul_addr, sess->local_ul_addr6, &upf_n3_ip));
    ogs_assert(OGS_OK == ogs_asn_ip_to_BIT_STRING(
                &upf_n3_ip, &gTPTunnel->transportLayerAddress));
    ogs_asn_uint32_to_OCTET_STRING(sess->local_ul_teid, &gTPTunnel->gTP_TEID);

    if (sess->handover.data_forwarding_not_possible == true) {
        ie = CALLOC(1,
                sizeof(NGAP_PDUSessionResourceSetupRequestTransferIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(message.protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_DataForwardingNotPossible;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_PDUSessionResourceSetupRequestTransferIEs__value_PR_DataForwardingNotPossible;

        DataForwardingNotPossible = CALLOC(1, sizeof(*DataForwardingNotPossible));
        ogs_assert(DataForwardingNotPossible);
        ie->value.choice.DataForwardingNotPossible = DataForwardingNotPossible;

        *DataForwardingNotPossible =
            NGAP_DataForwardingNotPossible_data_forwarding_not_possible;
    }

    ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceSetupRequestTransferIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(message.protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_PDUSessionType;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_PDUSessionResourceSetupRequestTransferIEs__value_PR_PDUSessionType;

    PDUSessionType = CALLOC(1, sizeof(*PDUSessionType));
    ogs_assert(PDUSessionType);
    ie->value.choice.PDUSessionType = PDUSessionType;

    *PDUSessionType = OGS_PDU_SESSION_TYPE_IPV4;
    switch (sess->session.session_type) {
    case OGS_PDU_SESSION_TYPE_IPV4 :
        *PDUSessionType = NGAP_PDUSessionType_ipv4;
        break;
    case OGS_PDU_SESSION_TYPE_IPV6 :
        *PDUSessionType = NGAP_PDUSessionType_ipv6;
        break;
    case OGS_PDU_SESSION_TYPE_IPV4V6 :
        *PDUSessionType = NGAP_PDUSessionType_ipv4v6;
        break;
    default:
        ogs_fatal("Unknown PDU Session Type [%d]", sess->session.session_type);
        ogs_assert_if_reached();
    }

    if (smf_self()->security_indication.integrity_protection_indication &&
        smf_self()->security_indication.confidentiality_protection_indication) {

        ie = CALLOC(1,
                sizeof(NGAP_PDUSessionResourceSetupRequestTransferIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(message.protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_SecurityIndication;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_PDUSessionResourceSetupRequestTransferIEs__value_PR_SecurityIndication;

        SecurityIndication = CALLOC(1, sizeof(*SecurityIndication));
        ogs_assert(SecurityIndication);
        ie->value.choice.SecurityIndication = SecurityIndication;

        SecurityIndication->integrityProtectionIndication =
                smf_integrity_protection_indication_value2enum(
                    smf_self()->security_indication.
                        integrity_protection_indication);
        ogs_assert(SecurityIndication->integrityProtectionIndication >= 0);

        SecurityIndication->confidentialityProtectionIndication =
                smf_confidentiality_protection_indication_value2enum(
                    smf_self()->security_indication.
                        confidentiality_protection_indication);
        ogs_assert(SecurityIndication->
                confidentialityProtectionIndication >= 0);

        if (smf_self()->security_indication.
                maximum_integrity_protected_data_rate_uplink) {

            ogs_assert(
                SecurityIndication->integrityProtectionIndication ==
                    NGAP_IntegrityProtectionIndication_required ||
                SecurityIndication->integrityProtectionIndication ==
                    NGAP_IntegrityProtectionIndication_preferred);

            SecurityIndication->maximumIntegrityProtectedDataRate_UL =
                CALLOC(1, sizeof(NGAP_MaximumIntegrityProtectedDataRate_t));
            ogs_assert(SecurityIndication->
                    maximumIntegrityProtectedDataRate_UL);
            *(SecurityIndication->maximumIntegrityProtectedDataRate_UL) =
                smf_maximum_integrity_protected_data_rate_uplink_value2enum(
                    smf_self()->security_indication.
                        maximum_integrity_protected_data_rate_uplink);
            ogs_assert(
                *(SecurityIndication->
                    maximumIntegrityProtectedDataRate_UL) >= 0);

            if (smf_self()->security_indication.
                    maximum_integrity_protected_data_rate_downlink) {
                NGAP_ProtocolExtensionContainer_14713P376_t
                    *extContainer = NULL;
                NGAP_SecurityIndication_ExtIEs_t *extIe = NULL;
                NGAP_MaximumIntegrityProtectedDataRate_t
                    *MaximumIntegrityProtectedDataRate = NULL;

                extContainer = CALLOC(1, sizeof(*extContainer));
                ogs_assert(extContainer);
                SecurityIndication->iE_Extensions =
                    (struct NGAP_ProtocolExtensionContainer *)extContainer;

                extIe = CALLOC(1, sizeof(NGAP_SecurityIndication_ExtIEs_t));
                ogs_assert(extIe);
                ASN_SEQUENCE_ADD(&extContainer->list, extIe);

                extIe->id =
                    NGAP_ProtocolIE_ID_id_MaximumIntegrityProtectedDataRate_DL;
                extIe->criticality = NGAP_Criticality_ignore;
                extIe->extensionValue.present = NGAP_SecurityIndication_ExtIEs__extensionValue_PR_MaximumIntegrityProtectedDataRate;

                MaximumIntegrityProtectedDataRate =
                    CALLOC(1, sizeof(*MaximumIntegrityProtectedDataRate));
                ogs_assert(MaximumIntegrityProtectedDataRate);
                extIe->extensionValue.choice.MaximumIntegrityProtectedDataRate =
                    MaximumIntegrityProtectedDataRate;

                *MaximumIntegrityProtectedDataRate =
                smf_maximum_integrity_protected_data_rate_downlink_value2enum(
                        smf_self()->security_indication.
                            maximum_integrity_protected_data_rate_downlink);
                ogs_assert(*MaximumIntegrityProtectedDataRate >= 0);
            }
        }
    }

    ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceSetupRequestTransferIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(message.protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_QosFlowSetupRequestList;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_PDUSessionResourceSetupRequestTransferIEs__value_PR_QosFlowSetupRequestList;

    QosFlowSetupRequestList = CALLOC(1, sizeof(*QosFlowSetupRequestList));
    ogs_assert(QosFlowSetupRequestList);
    ie->value.choice.QosFlowSetupRequestList = QosFlowSetupRequestList;

    if (HOME_ROUTED_ROAMING_IN_VSMF(sess)) {
        OpenAPI_list_t *qosFlowsSetupList = NULL;
        OpenAPI_qos_flow_setup_item_t *qosFlowSetupItem = NULL;
        OpenAPI_qos_flow_profile_t *qosFlowProfile = NULL;
        OpenAPI_lnode_t *node = NULL;

        ogs_qos_t qos;

        qosFlowsSetupList = sess->h_smf_qos_flows_setup_list;
        ogs_assert(qosFlowsSetupList);

        node = qosFlowsSetupList->first;
        ogs_assert(node);
        qosFlowSetupItem = node->data;
        ogs_assert(qosFlowSetupItem);

        qosFlowProfile = qosFlowSetupItem->qos_flow_profile;
        ogs_assert(qosFlowProfile);

        memset(&qos, 0, sizeof(qos));

        qos.index = qosFlowProfile->_5qi;
        ogs_assert(qosFlowProfile->arp);
        qos.arp.priority_level = qosFlowProfile->arp->priority_level;
        if (qosFlowProfile->arp->preempt_cap ==
            OpenAPI_preemption_capability_NOT_PREEMPT)
            qos.arp.pre_emption_capability = OGS_5GC_PRE_EMPTION_DISABLED;
        else if (qosFlowProfile->arp->preempt_cap ==
            OpenAPI_preemption_capability_MAY_PREEMPT)
            qos.arp.pre_emption_capability = OGS_5GC_PRE_EMPTION_ENABLED;
        else {
            ogs_error("Invalid preempt_cap [%d]",
                    qosFlowProfile->arp->preempt_cap);
            ogs_assert_if_reached();
        }

        if (qosFlowProfile->arp->preempt_vuln ==
            OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE)
            qos.arp.pre_emption_vulnerability = OGS_5GC_PRE_EMPTION_DISABLED;
        else if (qosFlowProfile->arp->preempt_vuln ==
            OpenAPI_preemption_vulnerability_PREEMPTABLE)
            qos.arp.pre_emption_vulnerability = OGS_5GC_PRE_EMPTION_ENABLED;
        else {
            ogs_error("Invalid preempt_vuln [%d]",
                    qosFlowProfile->arp->preempt_vuln);
            ogs_assert_if_reached();
        }

        QosFlowSetupRequestItem =
            CALLOC(1, sizeof(struct NGAP_QosFlowSetupRequestItem));
        ogs_assert(QosFlowSetupRequestItem);
        ASN_SEQUENCE_ADD(&QosFlowSetupRequestList->list,
            QosFlowSetupRequestItem);

        QosFlowSetupRequestItem->qosFlowIdentifier = qosFlowSetupItem->qfi;
        QosFlowSetupRequestItem->qosFlowLevelQosParameters =
            CALLOC(1,
                    sizeof(*QosFlowSetupRequestItem->
                        qosFlowLevelQosParameters));
        ogs_assert(QosFlowSetupRequestItem->qosFlowLevelQosParameters);

        fill_qos_level_parameters(
                QosFlowSetupRequestItem->qosFlowLevelQosParameters,
                &qos, true);
        qos_flow_alt_and_pdu_set(QosFlowSetupRequestItem->qosFlowLevelQosParameters, smf_qos_flow_find_by_qfi(sess, qosFlowSetupItem->qfi));
        l4s_setup_item_ext(QosFlowSetupRequestItem, smf_qos_flow_find_by_qfi(sess, qosFlowSetupItem->qfi));

    } else {
        ogs_list_for_each(&sess->bearer_list, qos_flow) {
            QosFlowSetupRequestItem =
                CALLOC(1, sizeof(struct NGAP_QosFlowSetupRequestItem));
            ogs_assert(QosFlowSetupRequestItem);
            ASN_SEQUENCE_ADD(&QosFlowSetupRequestList->list,
                QosFlowSetupRequestItem);

            QosFlowSetupRequestItem->qosFlowIdentifier = qos_flow->qfi;
            QosFlowSetupRequestItem->qosFlowLevelQosParameters =
                CALLOC(1,
                        sizeof(*QosFlowSetupRequestItem->
                            qosFlowLevelQosParameters));
            ogs_assert(QosFlowSetupRequestItem->qosFlowLevelQosParameters);

            fill_qos_level_parameters(
                    QosFlowSetupRequestItem->qosFlowLevelQosParameters,
                    &qos_flow->qos, true);
            qos_flow_alt_and_pdu_set(QosFlowSetupRequestItem->qosFlowLevelQosParameters, qos_flow);
            l4s_setup_item_ext(QosFlowSetupRequestItem, qos_flow);
        }

        /* The QoS flows dedicated for multicast are set up with the others. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
        ogs_list_for_each(&sess->mbs_assoc_flow_list, assoc_flow) {
            if (assoc_flow->state == SMF_MBS_ASSOC_FLOW_TO_DELETE)
                continue;

            /* The unicast QoS flow associated with an inactive MBS session is not established in an NG-RAN node that does not support MBS;
             * the N2 SM information that activates the session gives it. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.8. */
            assoc_flow->ngran_missing = smf_mbs_assoc_flow_held_back(sess, assoc_flow);
            if (assoc_flow->ngran_missing)
                continue;

            QosFlowSetupRequestItem =
                CALLOC(1, sizeof(struct NGAP_QosFlowSetupRequestItem));
            ogs_assert(QosFlowSetupRequestItem);
            ASN_SEQUENCE_ADD(&QosFlowSetupRequestList->list,
                QosFlowSetupRequestItem);

            QosFlowSetupRequestItem->qosFlowIdentifier = assoc_flow->qfi;
            QosFlowSetupRequestItem->qosFlowLevelQosParameters =
                CALLOC(1, sizeof(*QosFlowSetupRequestItem->qosFlowLevelQosParameters));
            ogs_assert(QosFlowSetupRequestItem->qosFlowLevelQosParameters);

            fill_assoc_qos_level_parameters(QosFlowSetupRequestItem->qosFlowLevelQosParameters, assoc_flow);
        }
    }

    joined_mbs_sessions_add(&message, sess);

    return ogs_asn_encode(
            &asn_DEF_NGAP_PDUSessionResourceSetupRequestTransfer, &message);
}

/* The MBS sessions that a Requested MBS container joins and leaves, in a PDU Session Resource Modify Request Transfer */
static void mbs_session_lists_add(NGAP_PDUSessionResourceModifyRequestTransfer_t *message, smf_sess_t *sess,
        ogs_list_t *mbs_nas_session_info_list)
{
    /*
     * MBS Session Setup or Modify Request List (O, TS 38.413 clause 9.3.1.212), criticality ignore in the module ("{ ID
     * id-MBSSessionSetuporModifyRequestList CRITICALITY ignore TYPE MBSSessionSetuporModifyRequestList PRESENCE optional }").
     * The MBS Session ID of each recognized JOIN is filled, and the MBS Area Session ID of a location dependent session (TS 23.247
     * V19.3.0 clause 7.2.4.2.1), the mapping between its MBS QoS flows and the QoS flows dedicated for multicast of the PDU
     * session, and the MBS assistance information of the UE when it has some.
     */
    if (mbs_nas_session_info_list) {
        NGAP_PDUSessionResourceModifyRequestTransferIEs_t *mbs_ie = NULL;
        NGAP_MBSSessionSetuporModifyRequestList_t *MBSSessionSetuporModifyRequestList = NULL;
        NGAP_MBSSessionSetuporModifyRequestItem_t *MBSSessionSetuporModifyRequestItem = NULL;
        smf_mbs_nas_session_info_t *mbs_nas_session_info = NULL;

        ogs_list_for_each(mbs_nas_session_info_list, mbs_nas_session_info) {
            /* mbs_sess_found (mbs-nas.h) is set by the caller's correlation step only when smf_mbs_sess_find_by_tmgi() found a
             * live MBS Session Context for the entry: a well-formed JOIN for a TMGI this SMF holds no session for must not be
             * reported to the gNB. Nor is a join the caller does not take (accepted). */
            if (!mbs_nas_session_info->recognized ||
                mbs_nas_session_info->operation != SMF_MBS_NAS_OPERATION_JOIN ||
                !mbs_nas_session_info->mbs_sess_found ||
                !mbs_nas_session_info->accepted)
                continue;

            if (!mbs_ie) {
                mbs_ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceModifyRequestTransferIEs_t));
                ogs_assert(mbs_ie);
                ASN_SEQUENCE_ADD(message->protocolIEs, mbs_ie);

                mbs_ie->id = NGAP_ProtocolIE_ID_id_MBSSessionSetuporModifyRequestList;
                mbs_ie->criticality = NGAP_Criticality_ignore;
                mbs_ie->value.present =
                    NGAP_PDUSessionResourceModifyRequestTransferIEs__value_PR_MBSSessionSetuporModifyRequestList;

                MBSSessionSetuporModifyRequestList =
                    CALLOC(1, sizeof(*MBSSessionSetuporModifyRequestList));
                ogs_assert(MBSSessionSetuporModifyRequestList);
                mbs_ie->value.choice.MBSSessionSetuporModifyRequestList = MBSSessionSetuporModifyRequestList;
            }

            MBSSessionSetuporModifyRequestItem =
                CALLOC(1, sizeof(*MBSSessionSetuporModifyRequestItem));
            ogs_assert(MBSSessionSetuporModifyRequestItem);
            ASN_SEQUENCE_ADD(&MBSSessionSetuporModifyRequestList->list, MBSSessionSetuporModifyRequestItem);

            /* MBS Session ID (M), clause 9.3.1.206, with the NID of the MBS session */
            MBSSessionSetuporModifyRequestItem->mBS_SessionID = mbs_session_id_of(mbs_nas_session_info);
            /* the MBS assistance information of the UE for the session, when it has some (mbs-assistance.h) */
            smf_mbs_assistance_to_setup_or_modify_item(
                    MBSSessionSetuporModifyRequestItem, sess, &mbs_nas_session_info->tmgi);

            /* the mapping between its MBS QoS flows and the QoS flows dedicated for multicast of the PDU session */
            associated_mbs_qos_flows_setup_or_modify(
                    MBSSessionSetuporModifyRequestItem, sess, &mbs_nas_session_info->tmgi);

            if (mbs_nas_session_info->has_area_session_id) {
                MBSSessionSetuporModifyRequestItem->mBS_AreaSessionID =
                    CALLOC(1, sizeof(*MBSSessionSetuporModifyRequestItem->mBS_AreaSessionID));
                ogs_assert(MBSSessionSetuporModifyRequestItem->mBS_AreaSessionID);
                *MBSSessionSetuporModifyRequestItem->mBS_AreaSessionID = mbs_nas_session_info->area_session_id;
            }
        }
    }

    /* MBS Session To Release List -- TS 38.413 cl.9.3.4.3 (O), cl.9.3.1.215:
     * both MBS Session ID and Cause are mandatory on the item (no optional
     * fields). Cause: this SMF has no MBS-specific cause source (none exists
     * in TS 38.413's own Cause CHOICE for this); NGAP_Cause_PR_nas /
     * NGAP_CauseNas_normal_release is used as the closest existing,
     * standardized cause for an expected, UE-initiated release, not a
     * failure -- the same reasoning already used for this SMF's own
     * 5GSM-cause choice on the analogous "no MBS-specific value exists" join-
     * authorization-reject case (smf_ue_mbs_join_authorized() call site,
     * gsm-handler.c). */
    if (mbs_nas_session_info_list) {
        NGAP_PDUSessionResourceModifyRequestTransferIEs_t *mbs_release_ie = NULL;
        NGAP_MBSSessionToReleaseList_t *MBSSessionToReleaseList = NULL;
        NGAP_MBSSessionToReleaseItem_t *MBSSessionToReleaseItem = NULL;
        smf_mbs_nas_session_info_t *mbs_nas_session_info = NULL;

        ogs_list_for_each(mbs_nas_session_info_list, mbs_nas_session_info) {
            /* The same gate as the JOIN block above, for LEAVE:
             * recognized, LEAVE, and correlated to a live MBS Session
             * Context this SMF actually holds; and of a session the PDU
             * session joined (accepted). */
            if (!mbs_nas_session_info->recognized ||
                mbs_nas_session_info->operation != SMF_MBS_NAS_OPERATION_LEAVE ||
                !mbs_nas_session_info->mbs_sess_found ||
                !mbs_nas_session_info->accepted)
                continue;

            if (!mbs_release_ie) {
                mbs_release_ie = CALLOC(1,
                        sizeof(NGAP_PDUSessionResourceModifyRequestTransferIEs_t));
                ogs_assert(mbs_release_ie);
                ASN_SEQUENCE_ADD(message->protocolIEs, mbs_release_ie);

                mbs_release_ie->id = NGAP_ProtocolIE_ID_id_MBSSessionToReleaseList;
                /* 38413-h30.asn: "{ ID id-MBSSessionToReleaseList
                 * CRITICALITY ignore TYPE MBSSessionToReleaseList
                 * PRESENCE optional }" -- confirmed independently of the
                 * JOIN IE above, not assumed to match it. */
                mbs_release_ie->criticality = NGAP_Criticality_ignore;
                mbs_release_ie->value.present =
                    NGAP_PDUSessionResourceModifyRequestTransferIEs__value_PR_MBSSessionToReleaseList;

                MBSSessionToReleaseList =
                    CALLOC(1, sizeof(*MBSSessionToReleaseList));
                ogs_assert(MBSSessionToReleaseList);
                mbs_release_ie->value.choice.MBSSessionToReleaseList = MBSSessionToReleaseList;
            }

            MBSSessionToReleaseItem =
                CALLOC(1, sizeof(*MBSSessionToReleaseItem));
            ogs_assert(MBSSessionToReleaseItem);
            ASN_SEQUENCE_ADD(&MBSSessionToReleaseList->list,
                    MBSSessionToReleaseItem);

            /* MBS Session ID (M) -- 9.3.1.206, as the JOIN item above. */
            MBSSessionToReleaseItem->mBS_SessionID = mbs_session_id_of(mbs_nas_session_info);

            /* Cause (M) -- see this block's own comment above. */
            MBSSessionToReleaseItem->cause = CALLOC(1, sizeof(*MBSSessionToReleaseItem->cause));
            ogs_assert(MBSSessionToReleaseItem->cause);
            MBSSessionToReleaseItem->cause->present = NGAP_Cause_PR_nas;
            MBSSessionToReleaseItem->cause->choice.nas =
                NGAP_CauseNas_normal_release;
        }
    }
}

/* The flows dedicated for multicast that are to be deleted and that the NG-RAN node has (it was not given one that the setup left out) */
static int assoc_flows_to_release(smf_sess_t *sess)
{
    smf_mbs_assoc_flow_t *flow = NULL;
    int count = 0;

    ogs_list_for_each(&sess->mbs_assoc_flow_list, flow)
        if (flow->state == SMF_MBS_ASSOC_FLOW_TO_DELETE && !flow->ngran_missing)
            count++;
    return count;
}

/*
 * \p last_modification: the QoS flows of the last modification of the PDU session (sess->qos_flow_to_modify_list, the modified flows of a
 * home-routed session) are named in the transfer. What the SMF starts for an MBS session names none of them: the list keeps what the last
 * modification left, and a GBR flow would go without its GBR QoS information, which makes the NG-RAN report the modification as failed.
 * Basis: 3GPP TS 38.413 V19.4.0, clause 8.2.3.4.
 */
static ogs_pkbuf_t *build_pdu_session_resource_modify_request_transfer(
        smf_sess_t *sess, bool include_gbr,
        ogs_list_t *mbs_nas_session_info_list, bool last_modification)
{
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;

    NGAP_PDUSessionResourceModifyRequestTransferIEs_t *ie = NULL;

    NGAP_QosFlowAddOrModifyRequestList_t *QosFlowAddOrModifyRequestList = NULL;
    NGAP_QosFlowAddOrModifyRequestItem_t *QosFlowAddOrModifyRequestItem = NULL;

    smf_bearer_t *qos_flow = NULL;

    ogs_assert(sess);

    ogs_debug("PDUSessionResourceModifyRequestTransfer");
    memset(&message, 0, sizeof(NGAP_PDUSessionResourceModifyRequestTransfer_t));
    message.protocolIEs = ogs_asn_calloc_protocol_ies(
            &asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer);
    ogs_assert(message.protocolIEs);

    /*
     * TS 38.413 V19.4.0 clause 9.4.5 (the ASN.1 of this transfer): QosFlowAddOrModifyRequestList is "SIZE(1..maxnoofQosFlows)", so
     * once the IE is present it has at least one item, and the IE itself is optional.
     */
    if (last_modification && (HOME_ROUTED_ROAMING_IN_VSMF(sess) ||
            !ogs_list_empty(&sess->qos_flow_to_modify_list))) {
        ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceModifyRequestTransferIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(message.protocolIEs, ie);

            ie->id = NGAP_ProtocolIE_ID_id_QosFlowAddOrModifyRequestList;
            ie->criticality = NGAP_Criticality_reject;
            ie->value.present = NGAP_PDUSessionResourceModifyRequestTransferIEs__value_PR_QosFlowAddOrModifyRequestList;

        QosFlowAddOrModifyRequestList =
            CALLOC(1, sizeof(*QosFlowAddOrModifyRequestList));
        ogs_assert(QosFlowAddOrModifyRequestList);
        ie->value.choice.QosFlowAddOrModifyRequestList =
            QosFlowAddOrModifyRequestList;

        /* Home-Routed V-SMF: QoS flow */
        if (HOME_ROUTED_ROAMING_IN_VSMF(sess)) {
            OpenAPI_lnode_t *node = NULL;
            OpenAPI_list_for_each(
                    sess->h_smf_qos_flows_add_mod_request_list, node) {
                OpenAPI_qos_flow_add_modify_request_item_t
                    *qosFlowAddModRequestItem = node->data;
                if (qosFlowAddModRequestItem) {
                    OpenAPI_qos_flow_profile_t *qosFlowProfile =
                        qosFlowAddModRequestItem->qos_flow_profile;
                    if (qosFlowProfile) {
                        ogs_qos_t qos;

                        memset(&qos, 0, sizeof(qos));

                        qos.index = qosFlowProfile->_5qi;
                        ogs_assert(qosFlowProfile->arp);
                        qos.arp.priority_level =
                            qosFlowProfile->arp->priority_level;
                        if (qosFlowProfile->arp->preempt_cap ==
                            OpenAPI_preemption_capability_NOT_PREEMPT)
                            qos.arp.pre_emption_capability =
                                OGS_5GC_PRE_EMPTION_DISABLED;
                        else if (qosFlowProfile->arp->preempt_cap ==
                            OpenAPI_preemption_capability_MAY_PREEMPT)
                            qos.arp.pre_emption_capability =
                                OGS_5GC_PRE_EMPTION_ENABLED;
                        else {
                            ogs_error("Invalid preempt_cap [%d]",
                                    qosFlowProfile->arp->preempt_cap);
                            ogs_assert_if_reached();
                        }

                        if (qosFlowProfile->arp->preempt_vuln ==
                            OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE)
                            qos.arp.pre_emption_vulnerability =
                                OGS_5GC_PRE_EMPTION_DISABLED;
                        else if (qosFlowProfile->arp->preempt_vuln ==
                            OpenAPI_preemption_vulnerability_PREEMPTABLE)
                            qos.arp.pre_emption_vulnerability =
                                OGS_5GC_PRE_EMPTION_ENABLED;
                        else {
                            ogs_error("Invalid preempt_vuln [%d]",
                                    qosFlowProfile->arp->preempt_vuln);
                            ogs_assert_if_reached();
                        }

                        if (qosFlowProfile->gbr_qos_flow_info) {
                            OpenAPI_gbr_qos_flow_information_t *gbrQosFlowInfo =
                                    qosFlowProfile->gbr_qos_flow_info;
                            if (gbrQosFlowInfo->max_fbr_dl)
                                qos.mbr.downlink =
                                    ogs_sbi_bitrate_from_string(
                                            gbrQosFlowInfo->max_fbr_dl);
                            if (gbrQosFlowInfo->max_fbr_ul)
                                qos.mbr.uplink =
                                    ogs_sbi_bitrate_from_string(
                                            gbrQosFlowInfo->max_fbr_ul);
                            if (gbrQosFlowInfo->gua_fbr_dl)
                                qos.gbr.downlink =
                                    ogs_sbi_bitrate_from_string(
                                            gbrQosFlowInfo->gua_fbr_dl);
                            if (gbrQosFlowInfo->gua_fbr_ul)
                                qos.gbr.uplink =
                                    ogs_sbi_bitrate_from_string(
                                            gbrQosFlowInfo->gua_fbr_ul);
                        }

                        QosFlowAddOrModifyRequestItem =
                            CALLOC(1, sizeof(*QosFlowAddOrModifyRequestItem));
                        ogs_assert(QosFlowAddOrModifyRequestItem);
                        ASN_SEQUENCE_ADD(
                                &QosFlowAddOrModifyRequestList->list,
                                QosFlowAddOrModifyRequestItem);

                        QosFlowAddOrModifyRequestItem->qosFlowIdentifier =
                            qosFlowAddModRequestItem->qfi;

                        QosFlowAddOrModifyRequestItem->qosFlowLevelQosParameters =
                                CALLOC(1, sizeof(NGAP_QosFlowLevelQosParameters_t));
                        ogs_assert(QosFlowAddOrModifyRequestItem->
                                qosFlowLevelQosParameters);

                        fill_qos_level_parameters(
                                QosFlowAddOrModifyRequestItem->
                                    qosFlowLevelQosParameters, &qos, true);
                        qos_flow_alt_and_pdu_set(QosFlowAddOrModifyRequestItem->qosFlowLevelQosParameters,
                                smf_qos_flow_find_by_qfi(sess, qosFlowAddModRequestItem->qfi));
                        l4s_modify_item_ext(QosFlowAddOrModifyRequestItem, smf_qos_flow_find_by_qfi(sess, qosFlowAddModRequestItem->qfi));
                    }
                }
            }

        } else {
            /* Default: iterate modify-list */
            ogs_list_for_each_entry(&sess->qos_flow_to_modify_list,
                                     qos_flow, to_modify_node) {
                QosFlowAddOrModifyRequestItem =
                    CALLOC(1, sizeof(*QosFlowAddOrModifyRequestItem));
                ogs_assert(QosFlowAddOrModifyRequestItem);
                ASN_SEQUENCE_ADD(
                        &QosFlowAddOrModifyRequestList->list,
                        QosFlowAddOrModifyRequestItem);
                QosFlowAddOrModifyRequestItem->qosFlowIdentifier = qos_flow->qfi;

                QosFlowAddOrModifyRequestItem->qosFlowLevelQosParameters =
                        CALLOC(1, sizeof(NGAP_QosFlowLevelQosParameters_t));
                ogs_assert(
                        QosFlowAddOrModifyRequestItem->qosFlowLevelQosParameters);
                fill_qos_level_parameters(
                        QosFlowAddOrModifyRequestItem->qosFlowLevelQosParameters,
                        &qos_flow->qos, include_gbr);
                qos_flow_alt_and_pdu_set(QosFlowAddOrModifyRequestItem->qosFlowLevelQosParameters, qos_flow);
                l4s_modify_item_ext(QosFlowAddOrModifyRequestItem, qos_flow);
            }
        }
    }

    /*
     * The QoS flows dedicated for multicast: those that are new are added to the PDU session resource, those that go are released.
     * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.1.3 and 7.2.2.2.
     */
    if (!HOME_ROUTED_ROAMING_IN_VSMF(sess) &&
            (smf_mbs_assoc_flows_count(sess, SMF_MBS_ASSOC_FLOW_TO_CREATE) || smf_mbs_assoc_flows_count(sess, SMF_MBS_ASSOC_FLOW_TO_MODIFY) ||
             smf_mbs_assoc_flows_count_missing(sess))) {
        smf_mbs_assoc_flow_t *assoc_flow = NULL;

        if (!QosFlowAddOrModifyRequestList) {
            ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceModifyRequestTransferIEs_t));
            ogs_assert(ie);
            ASN_SEQUENCE_ADD(message.protocolIEs, ie);

            ie->id = NGAP_ProtocolIE_ID_id_QosFlowAddOrModifyRequestList;
            ie->criticality = NGAP_Criticality_reject;
            ie->value.present = NGAP_PDUSessionResourceModifyRequestTransferIEs__value_PR_QosFlowAddOrModifyRequestList;

            QosFlowAddOrModifyRequestList = CALLOC(1, sizeof(*QosFlowAddOrModifyRequestList));
            ogs_assert(QosFlowAddOrModifyRequestList);
            ie->value.choice.QosFlowAddOrModifyRequestList = QosFlowAddOrModifyRequestList;
        }

        ogs_list_for_each(&sess->mbs_assoc_flow_list, assoc_flow) {
            /* a flow that the setup left out while its multicast MBS session was inactive is given now that the session is not (7.2.5.2 step 8b) */
            bool missing = assoc_flow->ngran_missing && assoc_flow->state != SMF_MBS_ASSOC_FLOW_TO_DELETE &&
                !smf_mbs_assoc_flow_held_back(sess, assoc_flow);

            if (assoc_flow->state != SMF_MBS_ASSOC_FLOW_TO_CREATE && assoc_flow->state != SMF_MBS_ASSOC_FLOW_TO_MODIFY && !missing)
                continue;
            /* a flow that is still held back is not given, whatever the update of the others is (it has its state for the UE) */
            if (assoc_flow->ngran_missing && smf_mbs_assoc_flow_held_back(sess, assoc_flow))
                continue;
            assoc_flow->ngran_missing = false;

            QosFlowAddOrModifyRequestItem = CALLOC(1, sizeof(*QosFlowAddOrModifyRequestItem));
            ogs_assert(QosFlowAddOrModifyRequestItem);
            ASN_SEQUENCE_ADD(&QosFlowAddOrModifyRequestList->list, QosFlowAddOrModifyRequestItem);
            QosFlowAddOrModifyRequestItem->qosFlowIdentifier = assoc_flow->qfi;
            QosFlowAddOrModifyRequestItem->qosFlowLevelQosParameters =
                CALLOC(1, sizeof(NGAP_QosFlowLevelQosParameters_t));
            ogs_assert(QosFlowAddOrModifyRequestItem->qosFlowLevelQosParameters);
            fill_assoc_qos_level_parameters(QosFlowAddOrModifyRequestItem->qosFlowLevelQosParameters, assoc_flow);
        }
    }

    if (!HOME_ROUTED_ROAMING_IN_VSMF(sess) && assoc_flows_to_release(sess)) {
        smf_mbs_assoc_flow_t *assoc_flow = NULL;
        NGAP_PDUSessionResourceModifyRequestTransferIEs_t *release_ie = NULL;
        NGAP_QosFlowListWithCause_t *QosFlowListWithCause = NULL;

        release_ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceModifyRequestTransferIEs_t));
        ogs_assert(release_ie);
        ASN_SEQUENCE_ADD(message.protocolIEs, release_ie);

        release_ie->id = NGAP_ProtocolIE_ID_id_QosFlowToReleaseList;
        release_ie->criticality = NGAP_Criticality_reject;
        release_ie->value.present = NGAP_PDUSessionResourceModifyRequestTransferIEs__value_PR_QosFlowListWithCause;

        QosFlowListWithCause = CALLOC(1, sizeof(*QosFlowListWithCause));
        ogs_assert(QosFlowListWithCause);
        release_ie->value.choice.QosFlowListWithCause = QosFlowListWithCause;

        ogs_list_for_each(&sess->mbs_assoc_flow_list, assoc_flow) {
            NGAP_QosFlowWithCauseItem_t *QosFlowWithCauseItem = NULL;

            if (assoc_flow->state != SMF_MBS_ASSOC_FLOW_TO_DELETE || assoc_flow->ngran_missing)
                continue;

            QosFlowWithCauseItem = CALLOC(1, sizeof(*QosFlowWithCauseItem));
            ogs_assert(QosFlowWithCauseItem);
            ASN_SEQUENCE_ADD(&QosFlowListWithCause->list, QosFlowWithCauseItem);
            QosFlowWithCauseItem->qosFlowIdentifier = assoc_flow->qfi;
            QosFlowWithCauseItem->cause = CALLOC(1, sizeof(*QosFlowWithCauseItem->cause));
            ogs_assert(QosFlowWithCauseItem->cause);
            /* the cause of the release of the MBS session below: the leave is a normal release */
            QosFlowWithCauseItem->cause->present = NGAP_Cause_PR_nas;
            QosFlowWithCauseItem->cause->choice.nas = NGAP_CauseNas_normal_release;
        }
    }


    mbs_session_lists_add(&message, sess, mbs_nas_session_info_list);

    return ogs_asn_encode(
            &asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer, &message);
}

ogs_pkbuf_t *ngap_build_pdu_session_resource_modify_request_transfer(
        smf_sess_t *sess, bool include_gbr,
        ogs_list_t *mbs_nas_session_info_list)
{
    return build_pdu_session_resource_modify_request_transfer(sess, include_gbr, mbs_nas_session_info_list, true);
}

ogs_pkbuf_t *ngap_build_pdu_session_resource_modify_request_transfer_mbs_qos(
        smf_sess_t *sess, ogs_list_t *mbs_nas_session_info_list)
{
    ogs_assert(mbs_nas_session_info_list);

    return build_pdu_session_resource_modify_request_transfer(sess, false, mbs_nas_session_info_list, false);
}

/* A PDU Session Resource Modify Request Transfer that has only the MBS sessions that a Requested MBS container joins and leaves, for the PDU
 * session \p sess, with none of the QoS flows of the PDU session */
ogs_pkbuf_t *ngap_build_pdu_session_resource_modify_request_transfer_mbs(smf_sess_t *sess, ogs_list_t *mbs_nas_session_info_list)
{
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;

    ogs_assert(sess);
    ogs_assert(mbs_nas_session_info_list);

    memset(&message, 0, sizeof(NGAP_PDUSessionResourceModifyRequestTransfer_t));
    message.protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer);
    ogs_assert(message.protocolIEs);

    mbs_session_lists_add(&message, sess, mbs_nas_session_info_list);

    return ogs_asn_encode(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer, &message);
}

ogs_pkbuf_t *ngap_build_pdu_session_resource_release_request_transfer(
        smf_sess_t *sess, NGAP_Cause_PR group, long cause,
        ogs_list_t *mbs_nas_session_info_list)
{
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;

    NGAP_PDUSessionResourceModifyRequestTransferIEs_t *ie = NULL;

    NGAP_QosFlowListWithCause_t *QosFlowListWithCause = NULL;
    NGAP_QosFlowWithCauseItem_t *QosFlowWithCauseItem = NULL;
    NGAP_QosFlowIdentifier_t *qosFlowIdentifier = NULL;
    NGAP_Cause_t *Cause = NULL;

    smf_bearer_t *qos_flow = NULL;

    ogs_assert(sess);

    ogs_debug("PDUSessionResourceModifyRequestTransfer");
    memset(&message, 0, sizeof(NGAP_PDUSessionResourceModifyRequestTransfer_t));
    message.protocolIEs = ogs_asn_calloc_protocol_ies(
            &asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer);
    ogs_assert(message.protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceModifyRequestTransferIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(message.protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_QosFlowToReleaseList;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_PDUSessionResourceModifyRequestTransferIEs__value_PR_QosFlowListWithCause;

    QosFlowListWithCause = CALLOC(1, sizeof(*QosFlowListWithCause));
    ogs_assert(QosFlowListWithCause);
    ie->value.choice.QosFlowListWithCause = QosFlowListWithCause;

    /* Home-Routed V-SMF: QoS flow */
    if (HOME_ROUTED_ROAMING_IN_VSMF(sess)) {
        OpenAPI_lnode_t *node = NULL;
        OpenAPI_list_for_each(sess->h_smf_qos_flows_rel_request_list, node) {
            OpenAPI_qos_flow_release_request_item_t
                *qosFlowRelRequestItem = node->data;
            if (qosFlowRelRequestItem) {

                QosFlowWithCauseItem = CALLOC(1, sizeof(*QosFlowWithCauseItem));
                ogs_assert(QosFlowWithCauseItem);
                ASN_SEQUENCE_ADD(&QosFlowListWithCause->list,
                        QosFlowWithCauseItem);

                qosFlowIdentifier = &QosFlowWithCauseItem->qosFlowIdentifier;

                *qosFlowIdentifier = qosFlowRelRequestItem->qfi;

                QosFlowWithCauseItem->cause =
                    CALLOC(1, sizeof(*QosFlowWithCauseItem->cause));
                ogs_assert(QosFlowWithCauseItem->cause);
                Cause = QosFlowWithCauseItem->cause;
                Cause->present = group;
                Cause->choice.radioNetwork = cause;
            }
        }
    } else {
        ogs_list_for_each_entry(
                &sess->qos_flow_to_modify_list, qos_flow, to_modify_node) {

            QosFlowWithCauseItem = CALLOC(1, sizeof(*QosFlowWithCauseItem));
            ogs_assert(QosFlowWithCauseItem);
            ASN_SEQUENCE_ADD(&QosFlowListWithCause->list, QosFlowWithCauseItem);

            qosFlowIdentifier = &QosFlowWithCauseItem->qosFlowIdentifier;

            *qosFlowIdentifier = qos_flow->qfi;

            QosFlowWithCauseItem->cause =
                CALLOC(1, sizeof(*QosFlowWithCauseItem->cause));
            ogs_assert(QosFlowWithCauseItem->cause);
            Cause = QosFlowWithCauseItem->cause;
            Cause->present = group;
            Cause->choice.radioNetwork = cause;

        }
    }

    mbs_session_lists_add(&message, sess, mbs_nas_session_info_list);

    return ogs_asn_encode(
            &asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer, &message);
}

ogs_pkbuf_t *ngap_build_pdu_session_resource_release_command_transfer(
        smf_sess_t *sess, int state, NGAP_Cause_PR group, long cause)
{
    NGAP_PDUSessionResourceReleaseCommandTransfer_t message;
    NGAP_Cause_t *Cause = NULL;

    ogs_assert(sess);
    ogs_assert(state);
    sess->ngap_state.pdu_session_resource_release = state;

    ogs_debug("PDUSessionResourceReleaseCommandTransfer");
    memset(&message, 0,
            sizeof(NGAP_PDUSessionResourceReleaseCommandTransfer_t));

    ogs_debug("    Group[%d] Cause[%d]", group, (int)cause);

    message.cause = CALLOC(1, sizeof(*message.cause));
    ogs_assert(message.cause);
    Cause = message.cause;
    Cause->present = group;
    Cause->choice.radioNetwork = cause;

    return ogs_asn_encode(
            &asn_DEF_NGAP_PDUSessionResourceReleaseCommandTransfer, &message);
}

ogs_pkbuf_t *ngap_build_path_switch_request_ack_transfer(smf_sess_t *sess)
{
    NGAP_PathSwitchRequestAcknowledgeTransfer_t message;

#if 0 /* The following is optional. So I've removed */
    ogs_ip_t upf_n3_ip;

    NGAP_UPTransportLayerInformation_t *UPTransportLayerInformation = NULL;
    NGAP_GTPTunnel_t *gTPTunnel = NULL;
#endif

    ogs_assert(sess);

    ogs_debug("PathSwitchRequestAcknowledgeTransfer");
    memset(&message, 0, sizeof(NGAP_PathSwitchRequestAcknowledgeTransfer_t));

#if 0 /* The following is optional. So I've removed */

    message.uL_NGU_UP_TNLInformation = CALLOC(1, sizeof(NGAP_UPTransportLayerInformation_t));
    UPTransportLayerInformation = message.uL_NGU_UP_TNLInformation;

    gTPTunnel = CALLOC(1, sizeof(struct NGAP_GTPTunnel));
    UPTransportLayerInformation->present =
        NGAP_UPTransportLayerInformation_PR_gTPTunnel;
    UPTransportLayerInformation->choice.gTPTunnel = gTPTunnel;

    ogs_assert(OGS_OK == ogs_sockaddr_to_ip(
                sess->local_ul_addr, sess->local_ul_addr6, &upf_n3_ip));
    ogs_assert(OGS_OK == ogs_asn_ip_to_BIT_STRING(
                &upf_n3_ip, &gTPTunnel->transportLayerAddress));
    ogs_asn_uint32_to_OCTET_STRING(sess->local_ul_teid, &gTPTunnel->gTP_TEID);

#endif

    return ogs_asn_encode(
            &asn_DEF_NGAP_PathSwitchRequestAcknowledgeTransfer, &message);
}

ogs_pkbuf_t *ngap_build_handover_command_transfer(smf_sess_t *sess)
{
    NGAP_HandoverCommandTransfer_t message;

    ogs_ip_t local_dl_ip;

    ogs_assert(sess);

    ogs_debug("HandoverCommandTransfer");
    memset(&message, 0, sizeof(NGAP_HandoverCommandTransfer_t));

    if (sess->handover.indirect_data_forwarding == true) {
        ogs_pfcp_pdr_t *pdr = NULL;

        NGAP_UPTransportLayerInformation_t
            *dLForwardingUP_TNLInformation = NULL;
        NGAP_GTPTunnel_t *gTPTunnel = NULL;
        NGAP_QosFlowToBeForwardedList_t *qosFlowToBeForwardedList = NULL;

        message.dLForwardingUP_TNLInformation = dLForwardingUP_TNLInformation =
            CALLOC(1, sizeof(*dLForwardingUP_TNLInformation));
        ogs_assert(dLForwardingUP_TNLInformation);

        dLForwardingUP_TNLInformation->present =
            NGAP_UPTransportLayerInformation_PR_gTPTunnel;
        dLForwardingUP_TNLInformation->choice.gTPTunnel = gTPTunnel =
            CALLOC(1, sizeof(*gTPTunnel));
        ogs_assert(gTPTunnel);

        ogs_assert(OGS_OK == ogs_sockaddr_to_ip(
                sess->handover.local_dl_addr, sess->handover.local_dl_addr6,
                &local_dl_ip));
        ogs_assert(OGS_OK == ogs_asn_ip_to_BIT_STRING(
                    &local_dl_ip, &gTPTunnel->transportLayerAddress));
        ogs_asn_uint32_to_OCTET_STRING(
                sess->handover.local_dl_teid, &gTPTunnel->gTP_TEID);

        ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
            ogs_pfcp_far_t *far = pdr->far;
            ogs_assert(far);

            if (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS &&
                far->dst_if == OGS_PFCP_INTERFACE_ACCESS) {
                NGAP_QosFlowToBeForwardedItem_t *qosFlowToBeForwardedItem;
                NGAP_QosFlowIdentifier_t *qosFlowIdentifier = NULL;

                if (!qosFlowToBeForwardedList) {
                    message.qosFlowToBeForwardedList =
                        qosFlowToBeForwardedList =
                            CALLOC(1, sizeof(*qosFlowToBeForwardedList));
                    ogs_assert(qosFlowToBeForwardedList);
                }

                qosFlowToBeForwardedItem =
                    CALLOC(1, sizeof(*qosFlowToBeForwardedItem));
                ogs_assert(qosFlowToBeForwardedItem);

                ASN_SEQUENCE_ADD(&qosFlowToBeForwardedList->list,
                        qosFlowToBeForwardedItem);

                qosFlowIdentifier =
                    &qosFlowToBeForwardedItem->qosFlowIdentifier;

                *qosFlowIdentifier = pdr->qfi;
            }
        }
    }

    return ogs_asn_encode(&asn_DEF_NGAP_HandoverCommandTransfer, &message);
}

/* Why: the descriptor carries what the PCF set for the flow beyond its 5QI, or the characteristics of a dynamic 5QI.
 * Basis: 3GPP TS 38.413 V19.4.0, clauses 9.3.1.28 and 9.3.1.18. */
static void mbs_qos_flow_characteristics(NGAP_QosFlowLevelQosParameters_t *params, const smf_mbs_qos_flow_t *qos_flow)
{
    NGAP_QosCharacteristics_t *characteristics = params->qosCharacteristics;
    NGAP_NonDynamic5QIDescriptor_t *non_dynamic = characteristics->choice.nonDynamic5QI;

    if (qos_flow->dynamic_5qi) {
        NGAP_Dynamic5QIDescriptor_t *dynamic = CALLOC(1, sizeof(*dynamic));

        ogs_assert(dynamic);
        ogs_free(non_dynamic);
        characteristics->present = NGAP_QosCharacteristics_PR_dynamic5QI;
        characteristics->choice.dynamic5QI = dynamic;
        dynamic->priorityLevelQos = qos_flow->has_priority_level ? qos_flow->priority_level : 1;
        /* Why: the packet delay budget is in units of 0.5 ms.
         * Basis: 3GPP TS 38.413 V19.4.0, clause 9.3.1.80. */
        dynamic->packetDelayBudget = (long)qos_flow->packet_delay_budget * 2;
        dynamic->packetErrorRate = CALLOC(1, sizeof(*dynamic->packetErrorRate));
        ogs_assert(dynamic->packetErrorRate);
        dynamic->packetErrorRate->pERScalar = qos_flow->per_scalar;
        dynamic->packetErrorRate->pERExponent = qos_flow->per_exponent;
        dynamic->fiveQI = long_alloc(qos_flow->five_qi);
        if (qos_flow->gbr)
            dynamic->delayCritical = long_alloc(qos_flow->delay_critical ?
                    NGAP_DelayCritical_delay_critical : NGAP_DelayCritical_non_delay_critical);
        /* Why: the Averaging Window is for a GBR flow, 2000 ms when none is given; the burst volume for a delay critical one.
         * Basis: 3GPP TS 38.413 V19.4.0, clause 9.3.1.18. */
        if (qos_flow->gbr)
            dynamic->averagingWindow = long_alloc(qos_flow->has_aver_window ? qos_flow->aver_window : 2000);
        if (qos_flow->delay_critical && qos_flow->has_max_data_burst_vol)
            dynamic->maximumDataBurstVolume = long_alloc(qos_flow->max_data_burst_vol);
        return;
    }
    if (qos_flow->has_priority_level)
        non_dynamic->priorityLevelQos = long_alloc(qos_flow->priority_level);
    if (qos_flow->has_aver_window)
        non_dynamic->averagingWindow = long_alloc(qos_flow->aver_window);
    if (qos_flow->has_max_data_burst_vol)
        non_dynamic->maximumDataBurstVolume = long_alloc(qos_flow->max_data_burst_vol);
}

/* The MBS QoS Flow Level QoS Parameters of one MBS QoS flow (TS 38.413 clause 9.3.1.236), of type QoS Flow Level
 * QoS Parameters (clause 9.3.1.12). The Allocation and Retention Priority is the reqMbsArp of the mbsQoSReq when the
 * AF gave one (no PCF decides the MBS policy here); otherwise priority 8, no pre-emption either way. A GBR flow carries
 * the guarBitRate and maxBitRate of its mbsQoSReq. */
static NGAP_QosFlowLevelQosParameters_t *mbs_qos_flow_level_qos_parameters(const smf_mbs_qos_flow_t *qos_flow)
{
    NGAP_QosFlowLevelQosParameters_t *params = NULL;
    NGAP_AllocationAndRetentionPriority_t *arp = NULL;
    NGAP_NonDynamic5QIDescriptor_t *nonDynamic5QI = NULL;
    uint16_t loss_rate = 0;

    params = CALLOC(1, sizeof(*params));
    ogs_assert(params);

    // Non Dynamic 5QI Descriptor - 9.3.1.28 (M)
    params->qosCharacteristics = CALLOC(1, sizeof(*params->qosCharacteristics));
    ogs_assert(params->qosCharacteristics);
    nonDynamic5QI = CALLOC(1, sizeof(*nonDynamic5QI));
    ogs_assert(nonDynamic5QI);
    params->qosCharacteristics->present = NGAP_QosCharacteristics_PR_nonDynamic5QI;
    params->qosCharacteristics->choice.nonDynamic5QI = nonDynamic5QI;
    nonDynamic5QI->fiveQI = qos_flow->five_qi;

    // Allocation and Retention Priority - 9.3.1.19 (M)
    arp = CALLOC(1, sizeof(*arp));
    ogs_assert(arp);
    params->allocationAndRetentionPriority = arp;
    arp->priorityLevelARP = qos_flow->arp_present ? qos_flow->arp_priority_level : SMF_MBS_DEFAULT_ARP_PRIORITY_LEVEL;
    arp->pre_emptionCapability = qos_flow->arp_present && qos_flow->arp_may_preempt ?
        NGAP_Pre_emptionCapability_may_trigger_pre_emption : NGAP_Pre_emptionCapability_shall_not_trigger_pre_emption;
    arp->pre_emptionVulnerability = qos_flow->arp_present && qos_flow->arp_preemptable ?
        NGAP_Pre_emptionVulnerability_pre_emptable : NGAP_Pre_emptionVulnerability_not_pre_emptable;

    // GBR QoS Flow Information - 9.3.1.10 (O), present for GBR QoS flows; an MBS session has no uplink traffic.
    if (qos_flow->gbr) {
        NGAP_GBR_QosInformation_t *gbr = CALLOC(1, sizeof(*gbr));

        ogs_assert(gbr);
        params->gBR_QosInformation = gbr;
        asn_uint642INTEGER(&gbr->maximumFlowBitRateDL, qos_flow->mfbr);
        asn_uint642INTEGER(&gbr->maximumFlowBitRateUL, 0);
        asn_uint642INTEGER(&gbr->guaranteedFlowBitRateDL, qos_flow->gfbr);
        asn_uint642INTEGER(&gbr->guaranteedFlowBitRateUL, 0);
        /* the Maximum Packet Loss Rate in the downlink is the operator's for the 5QI, if there is one.
         * Basis: 3GPP TS 38.413 V19.4.0, clause 9.3.1.10. */
        if (smf_mbs_packet_loss_rate_of(qos_flow->five_qi, &loss_rate)) {
            gbr->maximumPacketLossRateDL = CALLOC(1, sizeof(*gbr->maximumPacketLossRateDL));
            ogs_assert(gbr->maximumPacketLossRateDL);
            *gbr->maximumPacketLossRateDL = loss_rate;
        }
    }

    mbs_qos_flow_characteristics(params, qos_flow);

    return params;
}

/* One Shared NG-U Multicast TNL Information of the LL SSM and the C-TEID of the session, TS 38.413 V19.4.0 clause 9.3.2.16 */
static NGAP_SharedNGU_MulticastTNLInformation_t *shared_multicast_tnl_info(smf_mbs_sess_t *mbs_sess)
{
    NGAP_SharedNGU_MulticastTNLInformation_t *shared = CALLOC(1, sizeof(*shared));

    ogs_assert(shared);
    ogs_asn_ip_to_BIT_STRING(&mbs_sess->ll_ssm.dest_ip_addr, &shared->iP_MulticastAddress);
    ogs_asn_ip_to_BIT_STRING(&mbs_sess->ll_ssm.src_ip_addr, &shared->iP_SourceAddress);
    ogs_asn_uint32_to_OCTET_STRING(mbs_sess->c_teid, &shared->gTP_TEID);
    return shared;
}

static bool has_ll_ssm(const smf_mbs_sess_t *mbs_sess)
{
    return mbs_sess->ll_ssm.dest_ip_addr.ipv4 || mbs_sess->ll_ssm.dest_ip_addr.ipv6;
}

/* MBS Session TNL Information 5GC of TS 38.413 V19.4.0 clause 9.3.2.15: location independent, the Shared NG-U Multicast TNL
 * Information; location dependent, a list of them by MBS Area Session ID (1..maxnoofMBSServiceAreaInformation items).
 * An MBS session of this MB-SMF is one area session of a location dependent MBS service (it has its own Area Session ID and LL
 * SSM): the list has the items of its own and of the other parts of the service with an LL SSM, its own first.
 * NULL when no address is known. */
static NGAP_MBS_SessionTNLInfo5GC_t *mbs_session_tnl_info_5gc(smf_mbs_sess_t *mbs_sess)
{
    NGAP_MBS_SessionTNLInfo5GC_t *info = NULL;
    NGAP_MBS_SessionTNLInfo5GCList_t *list = NULL;
    smf_mbs_sess_t *part = mbs_sess;

    while (part) {
        if (has_ll_ssm(part)) {
            if (!info) {
                info = CALLOC(1, sizeof(*info));
                ogs_assert(info);
            }
            if (part->location_dependent) {
                NGAP_MBS_SessionTNLInfo5GCItem_t *item = CALLOC(1, sizeof(*item));

                ogs_assert(item);
                if (!list) {
                    list = CALLOC(1, sizeof(*list));
                    ogs_assert(list);
                    info->present = NGAP_MBS_SessionTNLInfo5GC_PR_locationdependent;
                    info->choice.locationdependent = list;
                }
                item->mBS_AreaSessionID = part->area_session_id;
                item->sharedNGU_MulticastTNLInformation = shared_multicast_tnl_info(part);
                ASN_SEQUENCE_ADD(&list->list, item);
            } else {
                info->present = NGAP_MBS_SessionTNLInfo5GC_PR_locationindependent;
                info->choice.locationindependent = shared_multicast_tnl_info(part);
            }
        }
        if (list && list->list.count == NGAP_maxnoofMBSServiceAreaInformation)
            break;
        part = smf_mbs_sess_next_part(mbs_sess, part == mbs_sess ? NULL : part);
    }
    return info;
}

ogs_pkbuf_t *ngap_build_mbs_session_setup_or_modification_request_transfer(smf_mbs_sess_t *mbs_sess)
{
    return ngap_build_mbs_session_modification_request_transfer(mbs_sess, false);
}

ogs_pkbuf_t *ngap_build_mbs_session_modification_request_transfer(smf_mbs_sess_t *mbs_sess, bool n3mb_path_failure)
{
    /*
    maxnoofMBSQoSFlows - Maximum no. of QoS Flows allowed within one MBS session. Value is 64.
    maxnoofMBSFSAs - Maximum no. of FSA IDs for one MBS session. Value is 64.
    */

    NGAP_MBSSessionSetupOrModRequestTransfer_t message;

    NGAP_MBSSessionSetupOrModRequestTransferIEs_t *ie = NULL;

    // MBS Session TNL Information 5GC
    NGAP_MBS_SessionTNLInfo5GC_t *mBS_SessionTNLInfo5GC = NULL;

    // MBS QoS Flows To Be Setup or Modified List
    NGAP_MBS_QoSFlowsToBeSetupList_t *mBS_QoSFlowsToBeSetupList = NULL;

    NGAP_MBS_QoSFlowsToBeSetupItem_t *mBS_QoSFlowsToBeSetupItem = NULL;

    ogs_assert(mbs_sess);

    ogs_debug("MBSSessionSetupOrModRequestTransfer");
    memset(&message, 0, sizeof(NGAP_MBSSessionSetupOrModRequestTransfer_t));
    message.protocolIEs = ogs_asn_calloc_protocol_ies(
            &asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer);
    ogs_assert(message.protocolIEs);

    // The IE is optional (TS 38.413 V18.8.0 cl. 9.3.5.3, "MBS Session TNL Information 5GC | O"): it is left out when
    // the MB-UPF returned no low-layer SSM, so there is no multicast address to carry.
    /* TS 38.413 V19.4.0 clause 8.17.2.2: "the NG-RAN node shall replace the previously provided information by the newly
     * received one": a node that broadcasts other parts of the session goes on with those that are listed. */
    mBS_SessionTNLInfo5GC = mbs_session_tnl_info_5gc(mbs_sess);
    if (mBS_SessionTNLInfo5GC) {
        // MBS Session TNL Information 5GC - 9.3.2.15 (O)
        ie = CALLOC(1, sizeof(NGAP_MBSSessionSetupOrModRequestTransferIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(message.protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionTNLInfo5GC;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_MBSSessionSetupOrModRequestTransferIEs__value_PR_MBS_SessionTNLInfo5GC;
        ie->value.choice.MBS_SessionTNLInfo5GC = mBS_SessionTNLInfo5GC;
    }

    // MBS QoS Flows To Be Setup List - 9.3.1.236 (M)
    ie = CALLOC(1, sizeof(NGAP_MBSSessionSetupOrModRequestTransferIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(message.protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MBS_QoSFlowsToBeSetupModList;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_MBSSessionSetupOrModRequestTransferIEs__value_PR_MBS_QoSFlowsToBeSetupList;

    mBS_QoSFlowsToBeSetupList = CALLOC(1, sizeof(*mBS_QoSFlowsToBeSetupList));
    ogs_assert(mBS_QoSFlowsToBeSetupList);
    ie->value.choice.MBS_QoSFlowsToBeSetupList = mBS_QoSFlowsToBeSetupList;

        // The QoS flows come from what the AF requested: TS 29.571 MbsSession.mbsServInfo.mbsMediaComps[*].
        // mbsQoSReq, which smf_nmbsmf_handle_mbs_session_create() parses into mbs_sess->mbs_qos_flow_list.
    {
        smf_mbs_qos_flow_t *qos_flow = NULL;
        ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, qos_flow) {
            mBS_QoSFlowsToBeSetupItem = CALLOC(1, sizeof(struct NGAP_MBS_QoSFlowsToBeSetupItem));
            ogs_assert(mBS_QoSFlowsToBeSetupItem);
            ASN_SEQUENCE_ADD(&mBS_QoSFlowsToBeSetupList->list, mBS_QoSFlowsToBeSetupItem);

            // QoS Flow Identifier - 9.3.1.51 (M)
            mBS_QoSFlowsToBeSetupItem->mBSqosFlowIdentifier = qos_flow->qfi;

            // QoS Flow Level QoS Parameters - 9.3.1.12 (M)
            mBS_QoSFlowsToBeSetupItem->mBSqosFlowLevelQosParameters = mbs_qos_flow_level_qos_parameters(qos_flow);
        }
    }

        // MBS Session FSA ID List (MBS Frequency Selection Area Identity, 9.3.2.16) is Optional per
        // 38413-h30.asn's "{ ID id-MBS-SessionFSAIDList ... PRESENCE optional }". It is sent when the AF supplies
        // one: TS 29.532 MbsSession.mbsFsaIdList is a real field, which rt-mbs-function builds through
        // MBSMFMBSSession::setFsaId() and smf_nmbsmf_handle_mbs_session_create() parses into
        // mbs_sess->mbs_fsa_id_list. It is omitted, not fabricated, when the AF supplies none, which remains the
        // common case while the USD source for MBS Interest Indication is absent.
    if (ogs_list_count(&mbs_sess->mbs_fsa_id_list) > 0) {
        NGAP_MBS_SessionFSAIDList_t *mBS_SessionFSAIDList = NULL;
        NGAP_MBS_SessionFSAID_t *mBS_SessionFSAID = NULL;
        smf_mbs_fsa_id_t *fsa_id = NULL;

        ie = CALLOC(1, sizeof(NGAP_MBSSessionSetupOrModRequestTransferIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(message.protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionFSAIDList;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_MBSSessionSetupOrModRequestTransferIEs__value_PR_MBS_SessionFSAIDList;

        mBS_SessionFSAIDList = CALLOC(1, sizeof(*mBS_SessionFSAIDList));
        ogs_assert(mBS_SessionFSAIDList);
        ie->value.choice.MBS_SessionFSAIDList = mBS_SessionFSAIDList;

        // 38413-h30.asn: "MBS-SessionFSAIDList ::= SEQUENCE (SIZE(1.. maxnoofMBSFSAs)) OF
        // MBS-SessionFSAID", and "maxnoofMBSFSAs INTEGER ::= 64" -- a real, quoted bound (rule 12),
        // not invented here. The AF-supplied list is otherwise unbounded (nothing at parse time in
        // smf_nmbsmf_handle_mbs_session_create() enforces this either); logging and clamping rather
        // than silently truncating or asserting mid-encode.
        {
            int count = 0;
            const int kMaxNgapFsaIds = 64;
            int total = ogs_list_count(&mbs_sess->mbs_fsa_id_list);
            if (total > kMaxNgapFsaIds) {
                ogs_warn("MBS Session Create: AF supplied %d MBS FSA IDs, NGAP "
                    "MBS-SessionFSAIDList allows at most %d (38413-h30.asn maxnoofMBSFSAs) -- "
                    "sending only the first %d", total, kMaxNgapFsaIds, kMaxNgapFsaIds);
            }
            ogs_list_for_each(&mbs_sess->mbs_fsa_id_list, fsa_id) {
                if (count >= kMaxNgapFsaIds) break;
                mBS_SessionFSAID = CALLOC(1, sizeof(NGAP_MBS_SessionFSAID_t));
                ogs_assert(mBS_SessionFSAID);
                ogs_asn_uint24_to_OCTET_STRING(fsa_id->id, (OCTET_STRING_t *)mBS_SessionFSAID);
                ASN_SEQUENCE_ADD(&mBS_SessionFSAIDList->list, mBS_SessionFSAID);
                count++;
            }
        }
    }

    /* Supported UE Type List (TS 38.413 V18.8.0 clause 9.3.5.3, optional, ignore): the "NR RedCap UE information" of
     * a broadcast session, forwarded as the UE types the session is intended for. TS 23.247 V18.8.0 clause 6.19: "The
     * "NR RedCap UE information" parameter comprises an indication for a broadcast MBS session that can take the
     * following values: "MBS session expected to be received only by (e)RedCap UEs", "MBS session expected to be
     * received by any kind of UEs", or "MBS session expected to be received only by UEs that are neither RedCap UEs
     * nor eRedCap UEs"." and clause 7.3.1: "the MB-SMF includes the "NR RedCap UE Information" parameter in N2 SM
     * information." The mapping to the two UE types is the reading of those three values; no clause states it. */
    if (mbs_sess->service_type && strcmp(mbs_sess->service_type, "BROADCAST") == 0 &&
            mbs_sess->nr_red_cap_ue_info != SMF_MBS_NR_RED_CAP_NONE) {
        NGAP_SupportedUETypeList_t *supportedUETypeList = NULL;
        NGAP_SupportedUEType_t *supportedUEType = NULL;

        ie = CALLOC(1, sizeof(NGAP_MBSSessionSetupOrModRequestTransferIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(message.protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_SupportedUETypeList;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_MBSSessionSetupOrModRequestTransferIEs__value_PR_SupportedUETypeList;

        supportedUETypeList = CALLOC(1, sizeof(*supportedUETypeList));
        ogs_assert(supportedUETypeList);
        ie->value.choice.SupportedUETypeList = supportedUETypeList;

        if (mbs_sess->nr_red_cap_ue_info != SMF_MBS_NR_RED_CAP_UE_ONLY) {
            supportedUEType = CALLOC(1, sizeof(NGAP_SupportedUEType_t));
            ogs_assert(supportedUEType);
            *supportedUEType = NGAP_SupportedUEType_non_RedCap_eRedCap_UE;
            ASN_SEQUENCE_ADD(&supportedUETypeList->list, supportedUEType);
        }
        if (mbs_sess->nr_red_cap_ue_info != SMF_MBS_NR_RED_CAP_NON_REDCAP_UE_ONLY) {
            supportedUEType = CALLOC(1, sizeof(NGAP_SupportedUEType_t));
            ogs_assert(supportedUEType);
            *supportedUEType = NGAP_SupportedUEType_redCap_eRedCap_UE;
            ASN_SEQUENCE_ADD(&supportedUETypeList->list, supportedUEType);
        }
    }

    /* MBS NG-U Failure Indication (TS 38.413 V18.8.0 clause 9.3.5.3, "MBS NG-U Failure Indication | O |  | 9.3.2.18",
     * criticality reject): "This IE provides information that the 5GC has detected an NG-U failure." For the
     * Broadcast MBS session restoration upon N3mb path failure (TS 23.527 V18.6.0 clause 8.5 step 3, "a Broadcast
     * Session Modification Request Transfer including an N3mb path failure indication"). Clause 9.3.2.18 has the
     * location independent arm, and for a location dependent session an item of the MBS Area Session ID. */
    if (n3mb_path_failure) {
        NGAP_MBS_NGUFailureIndication_t *failure = NULL;

        ie = CALLOC(1, sizeof(NGAP_MBSSessionSetupOrModRequestTransferIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(message.protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MBS_NGUFailureIndication;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_MBSSessionSetupOrModRequestTransferIEs__value_PR_MBS_NGUFailureIndication;
        failure = CALLOC(1, sizeof(*failure));
        ogs_assert(failure);
        ie->value.choice.MBS_NGUFailureIndication = failure;

        if (mbs_sess->location_dependent) {
            NGAP_MBS_UP_FailureIndicationList_t *list = NULL;
            NGAP_MBS_UP_FailureIndicationItem_t *item = NULL;

            list = CALLOC(1, sizeof(*list));
            ogs_assert(list);
            item = CALLOC(1, sizeof(*item));
            ogs_assert(item);
            item->mBS_AreaSessionID = mbs_sess->area_session_id;
            item->mBS_UP_FailureIndication = NGAP_MBS_UP_FailureIndication_ng_u_path_failure_detected;
            ASN_SEQUENCE_ADD(&list->list, item);
            failure->present = NGAP_MBS_NGUFailureIndication_PR_locationdependent;
            failure->choice.locationdependent = list;
        } else {
            failure->present = NGAP_MBS_NGUFailureIndication_PR_locationindependent;
            failure->choice.locationindependent = NGAP_MBS_UP_FailureIndication_ng_u_path_failure_detected;
        }
    }

    return ogs_asn_encode(
            &asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &message);
}

/* The MBS Session ID of TS 38.413 clause 9.3.1.206: the TMGI and, in an SNPN, the NID (\p nid, 11 hexadecimal digits, or NULL) */
static NGAP_MBS_SessionID_t *mbs_session_id_new(const ogs_tmgi_t *tmgi, const char *nid)
{
    NGAP_MBS_SessionID_t *mBS_SessionID = CALLOC(1, sizeof(*mBS_SessionID));

    ogs_assert(tmgi);
    ogs_assert(mBS_SessionID);
    ogs_ngap_mbs_session_id_to_ASN((ogs_tmgi_t *)tmgi, nid, mBS_SessionID);
    return mBS_SessionID;
}

/*
 * Broadcast Transport Response Transfer, TS 38.413 V18.8.0 clause 9.3.5.16: "MBS Session ID | M |  | 9.3.1.206"; the
 * MB-SMF sends it in a ContextStatusNotificationResponse (TS 29.518 V19.8.0 clause 5.6.2.5 step 2a). \p nid is
 * that of an SNPN.
 */
ogs_pkbuf_t *ngap_build_broadcast_transport_response_transfer(const ogs_tmgi_t *tmgi, const char *nid)
{
    NGAP_BroadcastTransportResponseTransfer_t message;

    ogs_assert(tmgi);

    memset(&message, 0, sizeof(message));
    message.mBS_SessionID = mbs_session_id_new(tmgi, nid);

    return ogs_asn_encode(&asn_DEF_NGAP_BroadcastTransportResponseTransfer, &message);
}

/*
 * Broadcast Transport Failure Transfer, TS 38.413 V18.8.0 clause 9.3.5.17: "MBS Session ID | M |  | 9.3.1.206",
 * "Cause | M |  | 9.3.1.2" and "Criticality Diagnostics | O |  | 9.3.1.3" (not sent).
 */
ogs_pkbuf_t *ngap_build_broadcast_transport_failure_transfer(const ogs_tmgi_t *tmgi, const char *nid, NGAP_Cause_PR cause_group,
        long cause_value)
{
    NGAP_BroadcastTransportFailureTransfer_t message;

    ogs_assert(tmgi);

    memset(&message, 0, sizeof(message));
    message.mBS_SessionID = mbs_session_id_new(tmgi, nid);
    message.cause = CALLOC(1, sizeof(*message.cause));
    ogs_assert(message.cause);
    message.cause->present = cause_group;
    switch (cause_group) {
    case NGAP_Cause_PR_radioNetwork: message.cause->choice.radioNetwork = cause_value; break;
    case NGAP_Cause_PR_transport: message.cause->choice.transport = cause_value; break;
    case NGAP_Cause_PR_nas: message.cause->choice.nas = cause_value; break;
    case NGAP_Cause_PR_protocol: message.cause->choice.protocol = cause_value; break;
    default:
        message.cause->present = NGAP_Cause_PR_misc;
        message.cause->choice.misc = cause_value;
        break;
    }

    return ogs_asn_encode(&asn_DEF_NGAP_BroadcastTransportFailureTransfer, &message);
}

ogs_pkbuf_t *ngap_build_multicast_session_activation_request_transfer(const ogs_tmgi_t *tmgi, const char *nid)
{
    NGAP_MulticastSessionActivationRequestTransfer_t message;

    ogs_assert(tmgi);

    memset(&message, 0, sizeof(message));
    message.mBS_SessionID = mbs_session_id_new(tmgi, nid);

    return ogs_asn_encode(&asn_DEF_NGAP_MulticastSessionActivationRequestTransfer, &message);
}

ogs_pkbuf_t *ngap_build_multicast_session_deactivation_request_transfer(const ogs_tmgi_t *tmgi, const char *nid)
{
    NGAP_MulticastSessionDeactivationRequestTransfer_t message;

    ogs_assert(tmgi);

    memset(&message, 0, sizeof(message));
    message.mBS_SessionID = mbs_session_id_new(tmgi, nid);

    return ogs_asn_encode(&asn_DEF_NGAP_MulticastSessionDeactivationRequestTransfer, &message);
}

/* A flow of \p flows to set up or modify: one it adds, or one that stays with another QoS */
static bool mbs_qos_flow_is_set_up_or_modified(const smf_mbs_qos_flow_t *qos_flow, const smf_mbs_flow_change_t *flows)
{
    int i;

    for (i = 0; i < flows->num_added; i++)
        if (qos_flow->pdr && qos_flow->pdr == flows->added[i])
            return true;
    for (i = 0; i < flows->num_modified; i++)
        if (qos_flow->qfi == flows->modified_qfi[i])
            return true;
    return false;
}

static void update_request_transfer_add_flows(
        NGAP_MulticastSessionUpdateRequestTransfer_t *message, smf_mbs_sess_t *mbs_sess,
        const smf_mbs_flow_change_t *flows)
{
    NGAP_MulticastSessionUpdateRequestTransferIEs_t *ie = NULL;
    NGAP_MBS_QoSFlowsToBeSetupList_t *setup_list = NULL;
    NGAP_QosFlowListWithCause_t *release_list = NULL;
    smf_mbs_qos_flow_t *qos_flow = NULL;
    int i;

    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, qos_flow) {
        NGAP_MBS_QoSFlowsToBeSetupItem_t *item = NULL;

        if (!mbs_qos_flow_is_set_up_or_modified(qos_flow, flows))
            continue;
        if (!setup_list) {
            setup_list = CALLOC(1, sizeof(*setup_list));
            ogs_assert(setup_list);
        }
        item = CALLOC(1, sizeof(*item));
        ogs_assert(item);
        item->mBSqosFlowIdentifier = qos_flow->qfi;
        item->mBSqosFlowLevelQosParameters = mbs_qos_flow_level_qos_parameters(qos_flow);
        ASN_SEQUENCE_ADD(&setup_list->list, item);
    }
    if (setup_list) {
        ie = CALLOC(1, sizeof(*ie));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(message->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_QoSFlowsToBeSetupModList;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_MulticastSessionUpdateRequestTransferIEs__value_PR_MBS_QoSFlowsToBeSetupList;
        ie->value.choice.MBS_QoSFlowsToBeSetupList = setup_list;
    }

    for (i = 0; i < flows->num_removed; i++) {
        NGAP_QosFlowWithCauseItem_t *item = NULL;

        if (!release_list) {
            release_list = CALLOC(1, sizeof(*release_list));
            ogs_assert(release_list);
        }
        item = CALLOC(1, sizeof(*item));
        ogs_assert(item);
        item->qosFlowIdentifier = flows->removed[i].qfi;
        /* [Implementation-defined] Jaime (UPV): No clause names the cause: the one the SMF gives to the QoS flows of a
         * PDU session it releases */
        item->cause = CALLOC(1, sizeof(*item->cause));
        ogs_assert(item->cause);
        item->cause->present = NGAP_Cause_PR_nas;
        item->cause->choice.nas = NGAP_CauseNas_normal_release;
        ASN_SEQUENCE_ADD(&release_list->list, item);
    }
    if (release_list) {
        ie = CALLOC(1, sizeof(*ie));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(message->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_QoSFlowToReleaseList;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_MulticastSessionUpdateRequestTransferIEs__value_PR_QosFlowListWithCause;
        ie->value.choice.QosFlowListWithCause = release_list;
    }
}

ogs_pkbuf_t *ngap_build_multicast_session_update_request_transfer(
        smf_mbs_sess_t *mbs_sess, bool area, const smf_mbs_flow_change_t *flows)
{
    NGAP_MulticastSessionUpdateRequestTransfer_t message;
    NGAP_MulticastSessionUpdateRequestTransferIEs_t *ie = NULL;
    NGAP_MBS_ServiceArea_t *MBS_ServiceArea = NULL;
    NGAP_MBS_ServiceAreaInformation_t *info = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(mbs_sess->tmgi);
    ogs_assert(!area || mbs_sess->mbs_service_area);

    memset(&message, 0, sizeof(message));
    message.protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_MulticastSessionUpdateRequestTransfer);
    ogs_assert(message.protocolIEs);

    ie = CALLOC(1, sizeof(*ie));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(message.protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_MulticastSessionUpdateRequestTransferIEs__value_PR_MBS_SessionID;
    ie->value.choice.MBS_SessionID = mbs_session_id_new(mbs_sess->tmgi, mbs_sess->mbs_session_id.nid);

    if (flows)
        update_request_transfer_add_flows(&message, mbs_sess, flows);
    if (!area)
        return ogs_asn_encode(&asn_DEF_NGAP_MulticastSessionUpdateRequestTransfer, &message);

    ie = CALLOC(1, sizeof(*ie));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(message.protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_MBS_ServiceArea;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_MulticastSessionUpdateRequestTransferIEs__value_PR_MBS_ServiceArea;
    MBS_ServiceArea = CALLOC(1, sizeof(*MBS_ServiceArea));
    ogs_assert(MBS_ServiceArea);
    ie->value.choice.MBS_ServiceArea = MBS_ServiceArea;
    info = CALLOC(1, sizeof(*info));
    ogs_assert(info);
    ogs_ngap_mbs_service_area_information_to_ASN(mbs_sess->mbs_service_area, info);

    /* The area of a location dependent session goes with its Area Session ID (TS 38.413 clause 9.3.1.208). */
    if (mbs_sess->location_dependent) {
        NGAP_MBS_ServiceAreaInformationList_t *list = CALLOC(1, sizeof(*list));
        NGAP_MBS_ServiceAreaInformationItem_t *item = CALLOC(1, sizeof(*item));

        ogs_assert(list);
        ogs_assert(item);
        item->mBS_AreaSessionID = mbs_sess->area_session_id;
        item->mBS_ServiceAreaInformation = info;
        ASN_SEQUENCE_ADD(list, item);
        MBS_ServiceArea->present = NGAP_MBS_ServiceArea_PR_locationdependent;
        MBS_ServiceArea->choice.locationdependent = list;
    } else {
        MBS_ServiceArea->present = NGAP_MBS_ServiceArea_PR_locationindependent;
        MBS_ServiceArea->choice.locationindependent = info;
    }

    return ogs_asn_encode(&asn_DEF_NGAP_MulticastSessionUpdateRequestTransfer, &message);
}

/* The MBS Service Area of the Distribution Setup Response of a part of a location dependent session: the Area Session ID and the
 * MBS service area of every part of the session with its TMGI, a part that is being released left out. NULL when no part has an area. */
static NGAP_MBS_ServiceArea_t *distribution_setup_response_service_area(
        smf_mbs_sess_t *mbs_sess, const ogs_5gs_tai_t *node_tais, int num_node_tais)
{
    NGAP_MBS_ServiceArea_t *area;
    NGAP_MBS_ServiceAreaInformationList_t *list;
    smf_mbs_sess_t *part = NULL;

    list = CALLOC(1, sizeof(*list));
    ogs_assert(list);
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, part) {
        NGAP_MBS_ServiceAreaInformationItem_t *item;
        NGAP_MBS_ServiceAreaInformation_t *info;

        if (!part->location_dependent || part->release_triggered || !part->mbs_service_area ||
                smf_mbs_service_area_is_empty(part->mbs_service_area) || !smf_mbs_sess_has_tmgi(part, mbs_sess->tmgi))
            continue;
        /* the node told the tracking areas in which it supports MBS: the areas that do not concern it are left out */
        if (num_node_tais > 0 && !smf_mbs_service_area_concerns_tais(part->mbs_service_area, node_tais, num_node_tais))
            continue;
        item = CALLOC(1, sizeof(*item));
        info = CALLOC(1, sizeof(*info));
        ogs_assert(item);
        ogs_assert(info);
        item->mBS_AreaSessionID = part->area_session_id;
        item->mBS_ServiceAreaInformation = info;
        ogs_ngap_mbs_service_area_information_to_ASN(part->mbs_service_area, info);
        ASN_SEQUENCE_ADD(list, item);
    }
    if (list->list.count == 0) {
        ogs_free(list);
        return NULL;
    }

    area = CALLOC(1, sizeof(*area));
    ogs_assert(area);
    area->present = NGAP_MBS_ServiceArea_PR_locationdependent;
    area->choice.locationdependent = list;
    return area;
}

ogs_pkbuf_t *ngap_build_distribution_setup_response_transfer(smf_mbs_sess_t *mbs_sess, bool unicast_tunnel)
{
    return ngap_build_distribution_setup_response_transfer_for_tais(mbs_sess, unicast_tunnel, NULL, 0);
}

ogs_pkbuf_t *ngap_build_distribution_setup_response_transfer_for_tais(
        smf_mbs_sess_t *mbs_sess, bool unicast_tunnel, const ogs_5gs_tai_t *node_tais, int num_node_tais)
{
    /*
    maxnoofMBSQoSFlows - Maximum no. of QoS Flows allowed within one MBS session. Value is 64.
    */

    NGAP_MBS_DistributionSetupResponseTransfer_t message;

    NGAP_SharedNGU_MulticastTNLInformation_t *sharedNGU_MulticastTNLInformation = NULL;
    NGAP_TransportLayerAddress_t *iP_MulticastAddress = NULL;
    NGAP_TransportLayerAddress_t *iP_SourceAddress = NULL;
    NGAP_GTP_TEID_t *gTP_TEID = NULL;

    NGAP_MBS_QoSFlowsToBeSetupList_t *mBS_QoSFlowsToBeSetupList = NULL;
    NGAP_MBS_QoSFlowsToBeSetupItem_t *mBS_QoSFlowsToBeSetupItem = NULL;

    smf_mbs_qos_flow_t *qos_flow = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(mbs_sess->tmgi);

    // 38413-h30.asn: "MBS-QoSFlowsToBeSetupList ::= SEQUENCE (SIZE(1.. maxnoofMBSQoSFlows)) OF
    // MBS-QoSFlowsToBeSetupItem" -- a floor of 1, not merely a ceiling. A session reaching this
    // transfer with no QoS flow ever recorded (e.g. the AF's own Create request carried no
    // mbsMediaComps[*].mbsQoSReq) cannot be legally encoded; fail loudly instead of emitting a
    // list this codec's own lower bound forbids (rule 12).
    if (ogs_list_count(&mbs_sess->mbs_qos_flow_list) == 0) {
        ogs_error("MBS Distribution Setup Response Transfer: mbsSessionRef[%s] has no QoS flow to "
                "report, cannot encode MBS-QoSFlowsToBeSetupList (SIZE(1..) per 38413-h30.asn)",
                mbs_sess->mbs_session_ref ? mbs_sess->mbs_session_ref : "(null)");
        return NULL;
    }

    ogs_debug("MBS Distribution Setup Response Transfer");
    memset(&message, 0, sizeof(NGAP_MBS_DistributionSetupResponseTransfer_t));

    // MBS Session ID (M) -- 9.3.1.206
    message.mBS_SessionID = mbs_session_id_new(mbs_sess->tmgi, mbs_sess->mbs_session_id.nid);

    /*
     * MBS Area Session ID (O, 9.3.1.207). TS 38.413 V19.4.0 clause 8.18.1.2: "For location dependent multicast
     * sessions, the NG-RAN node shall include the MBS Area Session ID IE in the DISTRIBUTION SETUP REQUEST message,
     * and the AMF shall provide the same value of the MBS Area Session ID IE in the DISTRIBUTION SETUP RESPONSE
     * message." A location-independent session has no Area Session ID to report, so the IE is omitted.
     */
    if (mbs_sess->location_dependent) {
        message.mBS_AreaSessionID = CALLOC(1, sizeof(NGAP_MBS_AreaSessionID_t));
        ogs_assert(message.mBS_AreaSessionID);
        *message.mBS_AreaSessionID = mbs_sess->area_session_id;
    }

    /*
     * Shared NG-U Multicast TNL Information (O, 9.3.2.16): the IP multicast address, the source address and the GTP-TEID
     * at the 5GC (ll_ssm and c_teid, as the Broadcast transfer above relays them), left out when the NG-RAN node gave
     * its own unicast tunnel (the request transfer carried the Shared NG-U Unicast TNL Information).
     * Basis: 3GPP TS 38.413 V19.4.0, clause 8.18.1.2.
     */
    if (!unicast_tunnel) {
        sharedNGU_MulticastTNLInformation =
            CALLOC(1, sizeof(NGAP_SharedNGU_MulticastTNLInformation_t));
        ogs_assert(sharedNGU_MulticastTNLInformation);
        message.sharedNGU_MulticastTNLInformation = sharedNGU_MulticastTNLInformation;

        iP_MulticastAddress = &sharedNGU_MulticastTNLInformation->iP_MulticastAddress;
        ogs_asn_ip_to_BIT_STRING(&mbs_sess->ll_ssm.dest_ip_addr, iP_MulticastAddress);

        iP_SourceAddress = &sharedNGU_MulticastTNLInformation->iP_SourceAddress;
        ogs_asn_ip_to_BIT_STRING(&mbs_sess->ll_ssm.src_ip_addr, iP_SourceAddress);

        gTP_TEID = &sharedNGU_MulticastTNLInformation->gTP_TEID;
        ogs_asn_uint32_to_OCTET_STRING(mbs_sess->c_teid, gTP_TEID);
    }

    // MBS QoS Flows To Be Setup List (M) -- 9.3.1.236, as in the broadcast transfer above
    mBS_QoSFlowsToBeSetupList = CALLOC(1, sizeof(*mBS_QoSFlowsToBeSetupList));
    ogs_assert(mBS_QoSFlowsToBeSetupList);
    message.mBS_QoSFlowsToBeSetupList = mBS_QoSFlowsToBeSetupList;

    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, qos_flow) {
        mBS_QoSFlowsToBeSetupItem = CALLOC(1, sizeof(struct NGAP_MBS_QoSFlowsToBeSetupItem));
        ogs_assert(mBS_QoSFlowsToBeSetupItem);
        ASN_SEQUENCE_ADD(&mBS_QoSFlowsToBeSetupList->list, mBS_QoSFlowsToBeSetupItem);

        mBS_QoSFlowsToBeSetupItem->mBSqosFlowIdentifier = qos_flow->qfi;
        mBS_QoSFlowsToBeSetupItem->mBSqosFlowLevelQosParameters = mbs_qos_flow_level_qos_parameters(qos_flow);
    }

    // MBS Session Status (M) -- 9.3.1.217, ENUMERATED (activated, deactivated). mbs_sess->activity_status
    // is set from the AF's own Create request (TS 29.532 MbsSession.activityStatus, see
    // smf_nmbsmf_handle_mbs_session_create()) and kept current by Update/Patch; a session reaching
    // ContextUpdate has always passed Create first, so a real value is expected. If somehow still
    // unset, "deactivated" is the honest default (not yet confirmed active), not a fabricated
    // activation.
    if (mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_ACTIVE) {
        message.mBSSessionStatus = NGAP_MBSSessionStatus_activated;
    } else {
        if (mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_NULL) {
            ogs_warn("MBS Distribution Setup Response Transfer: activity_status never set for "
                "mbsSessionRef[%s], defaulting MBS Session Status to deactivated",
                mbs_sess->mbs_session_ref ? mbs_sess->mbs_session_ref : "(null)");
        }
        message.mBSSessionStatus = NGAP_MBSSessionStatus_deactivated;
    }

    /* The NG-RAN gets the areas of every part of a location dependent session, or, when it gave the tracking areas in which it
     * supports MBS, those that concern it: the two ways that the clause allows. Why: the TAI MBS Support List is how the MB-SMF
     * knows which areas concern the node.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.4.2.1. */
    if (mbs_sess->location_dependent)
        message.mBS_ServiceArea = distribution_setup_response_service_area(mbs_sess, node_tais, num_node_tais);

    return ogs_asn_encode(
            &asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &message);
}
