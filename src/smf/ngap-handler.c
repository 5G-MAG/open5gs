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

#include "ngap-handler.h"
#include "mbs-join.h"
#include "namf-handler.h"
#include "sbi-path.h"
#include "pfcp-path.h"
#include "ngap-path.h"
#include "mbs-individual.h"
#include "gsm-command.h"

/*
 * TS 38.413 V19.1.0 clause 9.3.1.267: the NG-RAN node tells per QoS flow whether the ECN marking or congestion information reporting
 * is active. When the PCF armed L4S_SUPP, it is told which flows have no ECN marking for L4S, and which have it again (TS 29.512
 * V19.7.0 clause 4.2.6.2.21).
 */
static void handle_l4s_status(smf_sess_t *sess, NGAP_ECNMarkingorCongestionInformationReportingStatus_t *status)
{
    smf_bearer_t *unavailable[OGS_MAX_NUM_OF_PCC_RULE];
    smf_bearer_t *available[OGS_MAX_NUM_OF_PCC_RULE];
    int num_unavailable = 0, num_available = 0, i;

    if (!status)
        return;
    for (i = 0; i < status->list.count; i++) {
        NGAP_ECNMarkingorCongestionInformationReportingStatus_Item_t *item = status->list.array[i];
        smf_bearer_t *qos_flow = item ? smf_qos_flow_find_by_qfi(sess, item->qosFlowIdentifier) : NULL;

        if (!qos_flow || qos_flow->l4s.ind == OGS_PCC_RULE_L4S_NONE)
            continue;
        qos_flow->l4s.ran_status = (item->activationStatus == NGAP_ActivationStatus_active) ? 1 : 2;
        /* not active: the UP function is told to stop the ECN marking for L4S, and to resume it when the NG-RAN reports active again */
        if (qos_flow->qer && sess->pfcp_node && sess->pfcp_node->up_function_features.eml4s &&
                qos_flow->qer->ecn_marking_l4s != (qos_flow->l4s.ran_status == 1)) {
            qos_flow->qer->ecn_marking_l4s = (qos_flow->l4s.ran_status == 1);
            ogs_assert(OGS_OK == smf_5gc_pfcp_send_l4s_request(sess, qos_flow));
        }
        if (qos_flow->l4s.ran_status == 2 && !qos_flow->l4s.reported_unavailable &&
                num_unavailable < OGS_ARRAY_SIZE(unavailable)) {
            qos_flow->l4s.reported_unavailable = true;
            unavailable[num_unavailable++] = qos_flow;
        } else if (qos_flow->l4s.ran_status == 1 && qos_flow->l4s.reported_unavailable &&
                num_available < OGS_ARRAY_SIZE(available)) {
            qos_flow->l4s.reported_unavailable = false;
            available[num_available++] = qos_flow;
        }
    }
    if (!sess->policy.l4s_trigger)
        return;
    if (num_unavailable)
        smf_sbi_send_smpolicycontrol_l4s_report(sess, false, unavailable, num_unavailable);
    if (num_available)
        smf_sbi_send_smpolicycontrol_l4s_report(sess, true, available, num_available);
}

/*
 * The status of the ECN marking or congestion information reporting is an extension of the transfer. The NG-RAN node has had the
 * request of the flows by now, so a stop is no longer pending.
 */
static void handle_l4s_status_ext(smf_sess_t *sess, struct NGAP_ProtocolExtensionContainer *ext, bool setup)
{
    smf_bearer_t *qos_flow = NULL;
    int i;

    if (ext && setup) {
        NGAP_ProtocolExtensionContainer_14713P315_t *list = (NGAP_ProtocolExtensionContainer_14713P315_t *)ext;

        for (i = 0; i < list->list.count; i++) {
            NGAP_PDUSessionResourceSetupResponseTransfer_ExtIEs_t *ie = list->list.array[i];

            if (ie && ie->id == NGAP_ProtocolIE_ID_id_ECNMarkingorCongestionInformationReportingStatus &&
                    ie->extensionValue.present ==
                    NGAP_PDUSessionResourceSetupResponseTransfer_ExtIEs__extensionValue_PR_ECNMarkingorCongestionInformationReportingStatus)
                handle_l4s_status(sess, ie->extensionValue.choice.ECNMarkingorCongestionInformationReportingStatus);
        }
    } else if (ext) {
        NGAP_ProtocolExtensionContainer_14713P291_t *list = (NGAP_ProtocolExtensionContainer_14713P291_t *)ext;

        for (i = 0; i < list->list.count; i++) {
            NGAP_PDUSessionResourceModifyResponseTransfer_ExtIEs_t *ie = list->list.array[i];

            if (ie && ie->id == NGAP_ProtocolIE_ID_id_ECNMarkingorCongestionInformationReportingStatus &&
                    ie->extensionValue.present ==
                    NGAP_PDUSessionResourceModifyResponseTransfer_ExtIEs__extensionValue_PR_ECNMarkingorCongestionInformationReportingStatus)
                handle_l4s_status(sess, ie->extensionValue.choice.ECNMarkingorCongestionInformationReportingStatus);
        }
    }
    ogs_list_for_each(&sess->bearer_list, qos_flow)
        qos_flow->l4s.stop = false;
}

/* The NG-RAN set up or modified the PDU session: what waited for its answer took place.
 *
 * [Implementation-defined] Jaime (UPV): the UE stays joined to an MBS session of the MBS Session Failed to Setup or Modify List.
 * TS 23.247 does not say what the SMF does with it, the UE has the acceptance of its join, and the NG-RAN gets the MBS session
 * again with the next user plane activation or handover. */
static void handle_modification_taken(smf_sess_t *sess, struct NGAP_ProtocolExtensionContainer *ext, bool setup)
{
    NGAP_MBSSessionFailedtoSetupList_t *failed = NULL;
    int i;

    sess->pti_awaiting_ran = OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED;
    smf_mbs_joins_answered_by_ran(sess->id, true);
    smf_mbs_removals_taken_by_ran(sess);

    if (ext && setup) {
        NGAP_ProtocolExtensionContainer_14713P315_t *list = (NGAP_ProtocolExtensionContainer_14713P315_t *)ext;

        for (i = 0; i < list->list.count; i++) {
            NGAP_PDUSessionResourceSetupResponseTransfer_ExtIEs_t *ie = list->list.array[i];

            if (ie && ie->id == NGAP_ProtocolIE_ID_id_MBSSessionFailedtoSetupList)
                failed = ie->extensionValue.choice.MBSSessionFailedtoSetupList;
        }
    } else if (ext) {
        NGAP_ProtocolExtensionContainer_14713P291_t *list = (NGAP_ProtocolExtensionContainer_14713P291_t *)ext;

        for (i = 0; i < list->list.count; i++) {
            NGAP_PDUSessionResourceModifyResponseTransfer_ExtIEs_t *ie = list->list.array[i];

            if (ie && ie->id == NGAP_ProtocolIE_ID_id_MBSSessionFailedtoSetuporModifyList)
                failed = ie->extensionValue.choice.MBSSessionFailedtoSetupList;
        }
    }

    for (i = 0; failed && i < failed->list.count; i++) {
        NGAP_MBSSessionFailedtoSetupItem_t *item = failed->list.array[i];
        smf_mbs_sess_t *mbs_sess = NULL;
        ogs_tmgi_t tmgi;

        if (!item || !item->mBS_SessionID || !item->cause)
            continue;
        ogs_ngap_ASN_to_5gs_tmgi(&item->mBS_SessionID->tMGI, &tmgi);
        mbs_sess = smf_mbs_sess_find_joined_by_tmgi(&tmgi, sess->id);
        ogs_warn("[PSI:%d] The NG-RAN did not set up the MBS Session[%d] of TMGI[%s]: Cause[Group:%d Cause:%d]", sess->psi,
                mbs_sess ? mbs_sess->index : 0, tmgi.mbs_service_id, item->cause->present,
                (int)item->cause->choice.radioNetwork);
        ogs_free(tmgi.mbs_service_id);
    }
}

/*
 * The Current QoS Parameters Set Index that the NG-RAN gives for a QoS flow at the setup or the modification (TS 38.413 V19.1.0 clause
 * 9.3.1.152, "Index to the currently fulfilled alternative QoS parameters set"); 0 when it gives none, the QoS of the rule being fulfilled.
 */
static long current_set_index(NGAP_ProtocolExtensionContainer_14713P340_t *list)
{
    int i;

    for (i = 0; list && i < list->list.count; i++) {
        NGAP_QosFlowAddOrModifyResponseItem_ExtIEs_t *ie = list->list.array[i];

        if (ie && ie->id == NGAP_ProtocolIE_ID_id_CurrentQoSParaSetIndex &&
                ie->extensionValue.present == NGAP_QosFlowAddOrModifyResponseItem_ExtIEs__extensionValue_PR_AlternativeQoSParaSetIndex &&
                ie->extensionValue.choice.AlternativeQoSParaSetIndex)
            return *ie->extensionValue.choice.AlternativeQoSParaSetIndex;
    }
    return 0;
}

static long associated_set_index(NGAP_ProtocolExtensionContainer_14713P33_t *list)
{
    int i;

    for (i = 0; list && i < list->list.count; i++) {
        NGAP_AssociatedQosFlowItem_ExtIEs_t *ie = list->list.array[i];

        if (ie && ie->id == NGAP_ProtocolIE_ID_id_CurrentQoSParaSetIndex &&
                ie->extensionValue.present == NGAP_AssociatedQosFlowItem_ExtIEs__extensionValue_PR_AlternativeQoSParaSetIndex &&
                ie->extensionValue.choice.AlternativeQoSParaSetIndex)
            return *ie->extensionValue.choice.AlternativeQoSParaSetIndex;
    }
    return 0;
}

/*
 * PDU Set marking by the UP function (TS 29.244 V19.6.0 clause 5.38.3): when the NG-RAN has indicated support of PDU Set based Handling and the
 * UP function supports PDU Set marking, the QER of a QoS flow that has PDU Set QoS parameters is told to mark the downlink packets; the QER of a
 * flow that no longer has them is told to stop.
 */
void smf_pdu_set_marking_update(smf_sess_t *sess)
{
    smf_bearer_t *qos_flow = NULL;

    if (!sess->pfcp_node || !sess->pfcp_node->up_function_features.pdusm)
        return;
    ogs_list_for_each(&sess->bearer_list, qos_flow) {
        bool on = sess->pdu_set_ran_supported && qos_flow->pdu_set_dl.presence;

        if (qos_flow->qer && qos_flow->qer->pdu_set_marking != on) {
            qos_flow->qer->pdu_set_marking = on;
            ogs_assert(OGS_OK == smf_5gc_pfcp_send_l4s_request(sess, qos_flow));
        }
    }
}

static void handle_pdu_set_indicator_ext(smf_sess_t *sess, struct NGAP_ProtocolExtensionContainer *ext, bool setup)
{
    int i;

    if (ext && setup) {
        NGAP_ProtocolExtensionContainer_14713P315_t *list = (NGAP_ProtocolExtensionContainer_14713P315_t *)ext;

        for (i = 0; i < list->list.count; i++) {
            NGAP_PDUSessionResourceSetupResponseTransfer_ExtIEs_t *ie = list->list.array[i];

            if (ie && ie->id == NGAP_ProtocolIE_ID_id_PDUSetbasedHandlingIndicator)
                sess->pdu_set_ran_supported = true;
        }
    } else if (ext) {
        NGAP_ProtocolExtensionContainer_14713P291_t *list = (NGAP_ProtocolExtensionContainer_14713P291_t *)ext;

        for (i = 0; i < list->list.count; i++) {
            NGAP_PDUSessionResourceModifyResponseTransfer_ExtIEs_t *ie = list->list.array[i];

            if (ie && ie->id == NGAP_ProtocolIE_ID_id_PDUSetbasedHandlingIndicator)
                sess->pdu_set_ran_supported = true;
        }
    }
    smf_pdu_set_marking_update(sess);
}

/*
 * TS 29.244 V19.6.0 clause 5.38.3: after a handover the NG-RAN node that serves the UE reports whether it supports PDU Set based Handling; the
 * marking of the QoS flows follows (stopped for a node that does not report it, started again for one that does).
 */
static void handle_pdu_set_indicator_handover(smf_sess_t *sess, struct NGAP_ProtocolExtensionContainer *ext, bool path_switch)
{
    bool indicated = false;
    int i;

    if (ext && path_switch) {
        NGAP_ProtocolExtensionContainer_14713P267_t *list = (NGAP_ProtocolExtensionContainer_14713P267_t *)ext;

        for (i = 0; i < list->list.count; i++) {
            NGAP_PathSwitchRequestTransfer_ExtIEs_t *ie = list->list.array[i];

            if (ie && ie->id == NGAP_ProtocolIE_ID_id_PDUSetbasedHandlingIndicator)
                indicated = true;
        }
    } else if (ext) {
        NGAP_ProtocolExtensionContainer_14713P144_t *list = (NGAP_ProtocolExtensionContainer_14713P144_t *)ext;

        for (i = 0; i < list->list.count; i++) {
            NGAP_HandoverRequestAcknowledgeTransfer_ExtIEs_t *ie = list->list.array[i];

            if (ie && ie->id == NGAP_ProtocolIE_ID_id_PDUSetbasedHandlingIndicator)
                indicated = true;
        }
    }
    if (path_switch) {
        sess->pdu_set_ran_supported = indicated;
        smf_pdu_set_marking_update(sess);
    } else {
        /* an N2 handover is not complete until the source and the target have done their parts: the marking follows then (nsmf-handler.c) */
        sess->handover.pdu_set_known = true;
        sess->handover.pdu_set_ran_supported = indicated;
    }
}

/* The MBS Support Indicator (TS 38.413 V19.4.0 clause 9.3.1.210) among the extensions of a transfer */
static smf_ran_mbs_support_e mbs_support(const NGAP_MBS_SupportIndicator_t *indicator)
{
    if (!indicator)
        return SMF_RAN_MBS_NOT_SUPPORTED;
    return *indicator == NGAP_MBS_SupportIndicator_multicast_supported_with_reception_in_RRC_inactive ?
        SMF_RAN_MBS_SUPPORTED_IN_RRC_INACTIVE : SMF_RAN_MBS_SUPPORTED;
}

#define MBS_SUPPORT_OF(__CONTAINER, __IE, __EXT) ({ \
    __CONTAINER *__list = (__CONTAINER *)(__EXT); \
    NGAP_MBS_SupportIndicator_t *__indicator = NULL; \
    int __i; \
    \
    for (__i = 0; __list && __i < __list->list.count; __i++) { \
        struct __IE *__ie = __list->list.array[__i]; \
        \
        if (__ie && __ie->id == NGAP_ProtocolIE_ID_id_MBS_SupportIndicator && \
                __ie->extensionValue.present == __IE##__extensionValue_PR_MBS_SupportIndicator) \
            __indicator = __ie->extensionValue.choice.MBS_SupportIndicator; \
    } \
    mbs_support(__indicator); \
})

static void qfi_list_add(smf_mbs_qfi_list_t *list, long qfi)
{
    if (list->num < OGS_ARRAY_SIZE(list->qfi))
        list->qfi[list->num++] = qfi;
}

int ngap_handle_pdu_session_resource_setup_response_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_pkbuf_t *pkbuf)
{
    smf_ue_t *smf_ue = NULL;
    smf_bearer_t *qos_flow = NULL;

    int rv, i, r;

    uint32_t remote_dl_teid;
    ogs_ip_t remote_dl_ip;

    bool far_update = false;
    int num_of_qos_flow_modified = 0;
    smf_mbs_qfi_list_t accepted_qfi = { 0 };

    NGAP_PDUSessionResourceSetupResponseTransfer_t message;

    NGAP_QosFlowPerTNLInformation_t *dLQosFlowPerTNLInformation = NULL;

    NGAP_UPTransportLayerInformation_t *uPTransportLayerInformation = NULL;
    NGAP_GTPTunnel_t *gTPTunnel = NULL;

    NGAP_AssociatedQosFlowList_t *associatedQosFlowList = NULL;
    smf_bearer_t *set_up[OGS_MAX_NUM_OF_PCC_RULE];
    int num_of_set_up = 0;

    ogs_assert(pkbuf);
    ogs_assert(stream);

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    ogs_debug("PDUSessionResourceSetupResponseTransfer");

    rv = ogs_asn_decode(
            &asn_DEF_NGAP_PDUSessionResourceSetupResponseTransfer,
            &message, sizeof(message), pkbuf);
    if (rv != OGS_OK) {
        ogs_error("[%s:%d] Cannot decode NGAP message",
                smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No N2 SM Info Type", smf_ue->supi);
        goto cleanup;
    }

    handle_l4s_status_ext(sess, message.iE_Extensions, true);
    handle_pdu_set_indicator_ext(sess, message.iE_Extensions, true);
    handle_modification_taken(sess, message.iE_Extensions, true);

    rv = OGS_ERROR;

    dLQosFlowPerTNLInformation = message.dLQosFlowPerTNLInformation;
    if (!dLQosFlowPerTNLInformation) {
        ogs_error("[%s:%d] No DLQosFlowPerTNLInformation",
                smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No DLQosFlowPerTNLInformation", smf_ue->supi);
        goto cleanup;
    }

    uPTransportLayerInformation =
        dLQosFlowPerTNLInformation->uPTransportLayerInformation;
    if (!uPTransportLayerInformation) {
        ogs_error("[%s:%d] No UPTransportLayerInformation",
                smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No UPTransportLayerInformation", smf_ue->supi);
        goto cleanup;
    }

    if (uPTransportLayerInformation->present !=
        NGAP_UPTransportLayerInformation_PR_gTPTunnel) {
        ogs_error(
            "[%s:%d] Unknown NGAP_UPTransportLayerInformation.present [%d]",
            smf_ue->supi, sess->psi,
            uPTransportLayerInformation->present);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "Unknown NGAP_UPTransportLayerInformation.present",
                smf_ue->supi);
        goto cleanup;
    }

    gTPTunnel = uPTransportLayerInformation->choice.gTPTunnel;
    if (!gTPTunnel) {
        ogs_error("[%s:%d] No GTPTunnel", smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No GTPTunnel", smf_ue->supi);
        goto cleanup;
    }

    rv = ogs_asn_BIT_STRING_to_ip(
            &gTPTunnel->transportLayerAddress, &remote_dl_ip);
    if (rv != OGS_OK) {
        ogs_error("[%s:%d] No transportLayerAddress", smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No transportLayerAddress", smf_ue->supi);
        goto cleanup;
    }
    if (!remote_dl_ip.ipv4 && !remote_dl_ip.ipv6) {
        ogs_error("[%s:%d] Invalid GTP Tunnel IP (IPv4/IPv6 all zero)",
                smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "Invalid GTP Tunnel IP (IPv4/IPv6 all zero)", smf_ue->supi);
        goto cleanup;
    }

    ogs_asn_OCTET_STRING_to_uint32(&gTPTunnel->gTP_TEID, &remote_dl_teid);

    /* Need to Update? */
    if (memcmp(&sess->remote_dl_ip,
                &remote_dl_ip, sizeof(sess->remote_dl_ip)) != 0 ||
        sess->remote_dl_teid != remote_dl_teid)
        far_update = true;

    /*
     * Do NOT commit sess->remote_dl_ip/teid here.
     * They are committed below, atomically with the PFCP Session
     * Modification Request, only after we confirm at least one
     * matching qos_flow exists. Otherwise an incomplete or stale
     * PDUSessionResourceSetupResponseTransfer would leave SMF
     * pointing at a new endpoint that UPF never learned about.
     * See issue #4413.
     */

    if (HOME_ROUTED_ROAMING_IN_VSMF(sess)) {
        ogs_list_for_each(&sess->bearer_list, qos_flow) {
            ogs_pfcp_far_t *dl_far = qos_flow->dl_far;
            ogs_assert(dl_far);
            if (dl_far->apply_action != OGS_PFCP_APPLY_ACTION_FORW) {
                far_update = true;
            }

            dl_far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;
            ogs_assert(OGS_OK ==
                ogs_pfcp_ip_to_outer_header_creation(
                        &remote_dl_ip,
                        &dl_far->outer_header_creation,
                        &dl_far->outer_header_creation_len));
            dl_far->outer_header_creation.teid = remote_dl_teid;
            num_of_qos_flow_modified++;
        }
    } else {
        associatedQosFlowList =
            dLQosFlowPerTNLInformation->associatedQosFlowList;
        if (!associatedQosFlowList) {
            ogs_error("[%s:%d] No AssociatedQosFlowList",
                    smf_ue->supi, sess->psi);
            smf_sbi_send_sm_context_update_error_log(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    "No AssociatedQosFlowList", smf_ue->supi);
            goto cleanup;
        }

        for (i = 0; i < OGS_ASN_LIST_COUNT(associatedQosFlowList); i++) {
            NGAP_AssociatedQosFlowItem_t *associatedQosFlowItem = NULL;
            associatedQosFlowItem = OGS_ASN_LIST_GET(associatedQosFlowList, i);

            if (associatedQosFlowItem) {
                qfi_list_add(&accepted_qfi, associatedQosFlowItem->qosFlowIdentifier);
                qos_flow = smf_qos_flow_find_by_qfi(
                        sess, associatedQosFlowItem->qosFlowIdentifier);

                if (qos_flow) {
                    ogs_pfcp_far_t *dl_far = qos_flow->dl_far;
                    ogs_assert(dl_far);
                    qos_flow->alt_current = associated_set_index(
                            (NGAP_ProtocolExtensionContainer_14713P33_t *)associatedQosFlowItem->iE_Extensions);
                    if (dl_far->apply_action != OGS_PFCP_APPLY_ACTION_FORW) {
                        far_update = true;
                    }

                    dl_far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;
                    ogs_assert(OGS_OK ==
                        ogs_pfcp_ip_to_outer_header_creation(
                                &remote_dl_ip,
                                &dl_far->outer_header_creation,
                                &dl_far->outer_header_creation_len));
                    dl_far->outer_header_creation.teid = remote_dl_teid;
                    num_of_qos_flow_modified++;
                    if (num_of_set_up < OGS_ARRAY_SIZE(set_up))
                        set_up[num_of_set_up++] = qos_flow;
                }
            }
        }
        /* TS 29.512 V19.7.0 clause 4.2.4.14: the rules that the PCF asked to be told about, with the alternative set that the NG-RAN fulfils */
        if (num_of_set_up)
            smf_sbi_send_smpolicycontrol_rule_report(sess, true, set_up, num_of_set_up);

        smf_mbs_individual_ran_setup(sess, MBS_SUPPORT_OF(NGAP_ProtocolExtensionContainer_14713P315_t,
                    NGAP_PDUSessionResourceSetupResponseTransfer_ExtIEs, message.iE_Extensions), &accepted_qfi);
    }

    /*
     * Guard: if the session-level remote DL endpoint changed but no
     * per-flow FAR was actually touched (e.g. AssociatedQosFlowList
     * references QFIs that match no qos_flow in sess->bearer_list),
     * sending a PFCP Session Modification Request would build an
     * empty modify list and abort smf_n4_build_pdr_to_modify_list().
     * Bail out without mutating sess state. See issue #4413.
     */
    if (far_update && num_of_qos_flow_modified == 0) {
        ogs_error("[%s:%d] No matching QoS flow to modify - "
                "skipping PFCP Session Modification",
                smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No matching QoS flow", smf_ue->supi);
        goto cleanup;
    }

    if (far_update) {
        uint64_t pfcp_flags = OGS_PFCP_MODIFY_DL_ONLY|OGS_PFCP_MODIFY_ACTIVATE;

        /* Atomically commit session state with the PFCP send below. */
        memcpy(&sess->remote_dl_ip, &remote_dl_ip, sizeof(sess->remote_dl_ip));
        sess->remote_dl_teid = remote_dl_teid;
    /*
     * UE-requested PDU Session Modification(ACTIVATED)
     *
     * 1.  V: OGS_PFCP_MODIFY_HOME_ROUTED_ROAMING|OGS_PFCP_MODIFY_DL_ONLY|
     *        OGS_PFCP_MODIFY_OUTER_HEADER_REMOVAL|OGS_PFCP_MODIFY_ACTIVATE
     * 2.  V*: if (sess->up_cnx_state == OpenAPI_up_cnx_state_ACTIVATING)
     *            pfcp_flags |= OGS_PFCP_MODIFY_FROM_ACTIVATING;
     * 3.  V: flags & OGS_PFCP_MODIFY_FROM_ACTIVATING ?
     *           SMF_UPDATE_STATE_HR_ACTIVATED_FROM_ACTIVATING :
     *           SMF_UPDATE_STATE_HR_ACTIVATED_FROM_NON_ACTIVATING,
     * 4.  V: OpenAPI_request_indication_UE_REQ_PDU_SES_MOD
     * 5.  V: smf_nsmf_pdusession_build_hsmf_update_data
     * 6.  H: smf_nsmf_handle_update_data_in_hsmf
     * 7.  H: OpenAPI_request_indication_UE_REQ_PDU_SES_MOD
     * 8.  H: OGS_PFCP_MODIFY_HOME_ROUTED_ROAMING|OGS_PFCP_MODIFY_DL_ONLY|
     *        OGS_PFCP_MODIFY_ACTIVATE
     * 9.  H: ogs_sbi_send_http_status_no_content
     * 10. V: case SMF_UPDATE_STATE_HR_ACTIVATED_FROM_ACTIVATING:
     *           sess->up_cnx_state = OpenAPI_up_cnx_state_ACTIVATED;
     *           smf_sbi_send_sm_context_updated_data_up_cnx_state(
     *               OpenAPI_up_cnx_state_ACTIVATED);
     *        case SMF_UPDATE_STATE_HR_ACTIVATED_FROM_NON_ACTIVATING:
     *           ogs_sbi_send_http_status_no_content
     */
        if (HOME_ROUTED_ROAMING_IN_VSMF(sess)) {
            pfcp_flags |= OGS_PFCP_MODIFY_HOME_ROUTED_ROAMING;
            pfcp_flags |= OGS_PFCP_MODIFY_OUTER_HEADER_REMOVAL;

            if (sess->up_cnx_state == OpenAPI_up_cnx_state_ACTIVATING)
                pfcp_flags |= OGS_PFCP_MODIFY_FROM_ACTIVATING;
        }

        ogs_assert(OGS_OK ==
            smf_5gc_pfcp_send_all_pdr_modification_request(
                sess, stream, pfcp_flags, 0, 0));
    } else {
#if 0 /* Modified by pull request #1729 */
        /* ACTIVATED Is NOT Included in RESPONSE */
        ogs_assert(true == ogs_sbi_send_http_status_no_content(stream));
#else
        if (HOME_ROUTED_ROAMING_IN_VSMF(sess)) {
            sess->nsmf_param.request_indication =
                OpenAPI_request_indication_UE_REQ_PDU_SES_MOD;

            sess->nsmf_param.up_cnx_state = OpenAPI_up_cnx_state_ACTIVATED;

            sess->nsmf_param.serving_network = true;

            ogs_assert(OGS_OK ==
                    ogs_sockaddr_to_ip(
                        sess->local_dl_addr, sess->local_dl_addr6,
                        &sess->nsmf_param.dl_ip));
            sess->nsmf_param.dl_teid = sess->local_dl_teid;

            sess->nsmf_param.an_type = sess->an_type;
            sess->nsmf_param.rat_type = sess->sbi_rat_type;

            r = smf_sbi_discover_and_send(
                    OpenAPI_service_name_nsmf_pdusession, NULL,
                    smf_nsmf_pdusession_build_hsmf_update_data, sess, stream,
                    sess->up_cnx_state == OpenAPI_up_cnx_state_ACTIVATING ?
                        SMF_UPDATE_STATE_ACTIVATED_FROM_ACTIVATING :
                        SMF_UPDATE_STATE_ACTIVATED_FROM_NON_ACTIVATING,
                    NULL);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
        } else {
            if (sess->up_cnx_state == OpenAPI_up_cnx_state_ACTIVATING) {
                sess->up_cnx_state = OpenAPI_up_cnx_state_ACTIVATED;
                smf_sbi_send_sm_context_updated_data_up_cnx_state(
                        sess, stream, OpenAPI_up_cnx_state_ACTIVATED);
                /* as after the PFCP modification, in n4-handler.c */
                smf_mbs_send_removals(sess);
            } else {
                ogs_assert(true == ogs_sbi_send_http_status_no_content(stream));
            }
            smf_mbs_individual_update(sess);
        }
#endif
    }

    rv = OGS_OK;
cleanup:
    ogs_asn_free(
            &asn_DEF_NGAP_PDUSessionResourceSetupResponseTransfer, &message);
    return rv;
}

int ngap_handle_pdu_session_resource_setup_unsuccessful_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_pkbuf_t *pkbuf)
{
    smf_ue_t *smf_ue = NULL;
    int r, rv;

    NGAP_PDUSessionResourceSetupUnsuccessfulTransfer_t message;
    NGAP_Cause_t *Cause = NULL;

    ogs_assert(pkbuf);
    ogs_assert(stream);

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    ogs_debug("PDUSessionResourceSetupUnsuccessfulTransfer");

    rv = ogs_asn_decode(
            &asn_DEF_NGAP_PDUSessionResourceSetupUnsuccessfulTransfer,
            &message, sizeof(message), pkbuf);
    if (rv != OGS_OK) {
        ogs_error("[%s:%d] Cannot decode NGAP message",
                smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No N2 SM Info Type", smf_ue->supi);
        goto cleanup;
    }

    rv = OGS_ERROR;

    Cause = message.cause;
    if (!Cause) {
        ogs_error("[%s:%d] No Cause", smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No Cause", smf_ue->supi);
        goto cleanup;
    }

    if (Cause->present == NGAP_Cause_PR_radioNetwork &&
        Cause->choice.radioNetwork ==
            NGAP_CauseRadioNetwork_multiple_PDU_session_ID_instances) {
        ogs_warn("    Cause[Group:%d Cause:%d]",
                Cause->present, (int)Cause->choice.radioNetwork);
    } else {
        ogs_error("    Cause[Group:%d Cause:%d]",
                Cause->present, (int)Cause->choice.radioNetwork);
    }

    /* TS 23.247 V19.3.0 clause 7.2.1.3: “UE join request via PDU Session signalling will fail if NG-RAN rejects the PDU Session Resource setup request (e.g. due to the number of UEs reaching a limit).” */
    if (sess->awaits_first_setup) {
        sess->awaits_first_setup = false;
        smf_mbs_joins_answered_by_ran(sess->id, false);
    }

    if (HOME_ROUTED_ROAMING_IN_VSMF(sess)) {
    /*
     * UE-requested PDU Session Modification(DEACTIVATED)
     *
     * For Home Routed Roaming, delegate PFCP deactivation to H-SMF by
     * sending UP_CNX_STATE=DEACTIVATED via HsmfUpdateData.
     *
     * 1.  V*: OpenAPI_request_indication_UE_REQ_PDU_SES_MOD
     * 2.  V*: smf_nsmf_pdusession_build_hsmf_update_data
     *         SMF_UPDATE_STATE_HR_DEACTIVATED
     * 3.  H: smf_nsmf_handle_update_data_in_hsmf
     * 4.  H: OpenAPI_request_indication_UE_REQ_PDU_SES_MOD
     * 5.  H: OGS_PFCP_MODIFY_HOME_ROUTED_ROAMING|OGS_PFCP_MODIFY_DL_ONLY|
     *        OGS_PFCP_MODIFY_DEACTIVATE
     * 6.  H: ogs_sbi_send_http_status_no_content
     * 7.  V: case SMF_UPDATE_STATE_HR_DEACTIVATED:
     * 8.  V: smf_sbi_send_sm_context_updated_data_up_cnx_state(
     *          OpenAPI_up_cnx_state_DEACTIVATED)
     */
        sess->nsmf_param.request_indication =
            OpenAPI_request_indication_UE_REQ_PDU_SES_MOD;

        sess->nsmf_param.up_cnx_state = OpenAPI_up_cnx_state_DEACTIVATED;

        sess->nsmf_param.ngap_cause.group = Cause->present;
        sess->nsmf_param.ngap_cause.value = (int)Cause->choice.radioNetwork;

        r = smf_sbi_discover_and_send(
                OpenAPI_service_name_nsmf_pdusession, NULL,
                smf_nsmf_pdusession_build_hsmf_update_data,
                sess, stream, SMF_UPDATE_STATE_DEACTIVATED, NULL);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
    } else {
    /*
     * TS23.502
     * 4.2.3 Service Request procedures
     * 4.2.3.2 UE Triggered Service Request
     *
     * 15. ...
     * If a PDU Session is rejected by the serving NG-RAN
     * with an indication that the PDU Session was rejected
     * because User Plane Security Enforcement is not supported
     * in the serving NG-RAN and the User Plane Enforcement Policy
     * indicates "Required" as described in clause 5.10.3
     * of TS 23.501 [2], the SMF shall trigger the release
     * of this PDU Session.
     *
     * In all other cases of PDU Session rejection,
     * the SMF can decide whether to release the PDU Session
     * or to deactivate the UP connection of this PDU Session.
     *
     *
     * TS29.502
     *
     * 5.2.2.3.2
     * Activation and Deactivation of the User Plane connection
     * of a PDU session
     * 5.2.2.3.2.2
     * Activation of User Plane connectivity of a PDU session
     *
     * 3. ...
     * N2 SM information received from the 5G-AN
     * (see PDU Session Resource Setup Unsuccessful Transfer IE
     * in clause 9.3.4.16 of 3GPP TS 38.413 [9]),
     * including the Cause of the failure, if resources failed
     * to be established for the PDU session.
     *
     * Upon receipt of this request, the SMF shall:
     * - consider that the activation of the User Plane connection
     *   has failed and set the upCnxState attribute to DEACTIVATED"
     *   otherwise.
     */
        ogs_assert(OGS_OK ==
            smf_5gc_pfcp_send_all_pdr_modification_request(
                sess, stream,
                OGS_PFCP_MODIFY_DL_ONLY|OGS_PFCP_MODIFY_DEACTIVATE, 0, 0));
    }

    rv = OGS_OK;
cleanup:
    ogs_asn_free(
        &asn_DEF_NGAP_PDUSessionResourceSetupUnsuccessfulTransfer, &message);
    return rv;
}

/*
 * PDU Session Resource Notify Transfer (TS 38.413): the QoS flows whose GBR QoS targets are not fulfilled, or fulfilled again, are
 * told to the PCF with the QoS notification control of TS 29.512 V19.7.0 clause 4.2.4.20. The flows that the NG-RAN released are
 * not handled here.
 */
/* The Alternative QoS Parameters Set Notify Index of a QoS Flow Notify Item (TS 38.413 V19.1.0 clause 9.3.1.153), or -1 when it has none */
static long alternative_notify_index(NGAP_QosFlowNotifyItem_t *item)
{
    NGAP_ProtocolExtensionContainer_14713P346_t *list = (NGAP_ProtocolExtensionContainer_14713P346_t *)item->iE_Extensions;
    int i;

    for (i = 0; list && i < list->list.count; i++) {
        NGAP_QosFlowNotifyItem_ExtIEs_t *ie = list->list.array[i];

        if (ie && ie->id == NGAP_ProtocolIE_ID_id_CurrentQoSParaSetIndex &&
                ie->extensionValue.present == NGAP_QosFlowNotifyItem_ExtIEs__extensionValue_PR_AlternativeQoSParaSetNotifyIndex &&
                ie->extensionValue.choice.AlternativeQoSParaSetNotifyIndex)
            return *ie->extensionValue.choice.AlternativeQoSParaSetNotifyIndex;
    }
    return -1;
}

int ngap_handle_pdu_session_resource_notify_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_pkbuf_t *pkbuf)
{
    smf_ue_t *smf_ue = NULL;
    smf_bearer_t *not_fulfilled[OGS_MAX_NUM_OF_PCC_RULE];
    smf_bearer_t *fulfilled[OGS_MAX_NUM_OF_PCC_RULE];
    int num_not_fulfilled = 0, num_fulfilled = 0;
    int rv, i;

    NGAP_PDUSessionResourceNotifyTransfer_t message;

    ogs_assert(pkbuf);
    ogs_assert(stream);
    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    ogs_debug("PDUSessionResourceNotifyTransfer");

    rv = ogs_asn_decode(
            &asn_DEF_NGAP_PDUSessionResourceNotifyTransfer,
            &message, sizeof(message), pkbuf);
    if (rv != OGS_OK) {
        ogs_error("[%s:%d] Cannot decode NGAP message", smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "Cannot decode the notify transfer", smf_ue->supi);
        goto cleanup;
    }

    if (message.qosFlowNotifyList) {
        for (i = 0; i < OGS_ASN_LIST_COUNT(message.qosFlowNotifyList); i++) {
            NGAP_QosFlowNotifyItem_t *item = OGS_ASN_LIST_GET(message.qosFlowNotifyList, i);
            smf_bearer_t *qos_flow = NULL;

            if (!item)
                continue;
            qos_flow = smf_qos_flow_find_by_qfi(sess, item->qosFlowIdentifier);
            if (!qos_flow) {
                ogs_warn("[%s:%d] Notify for the unknown QoS flow [%d]", smf_ue->supi, sess->psi, (int)item->qosFlowIdentifier);
                continue;
            }
            if (item->notificationCause == NGAP_NotificationCause_not_fulfilled) {
                long alt_index = alternative_notify_index(item);

                /*
                 * TS 38.413 V19.1.0 clause 9.3.1.153: the index of the alternative QoS parameters set that is fulfilled, in the order of
                 * the list that was sent; the PCF is told which one (TS 29.512 V19.7.0 clause 5.6.2.32, "altQosParamId").
                 */
                if (alt_index >= 1 && alt_index <= qos_flow->alt_qos.num_of_set) {
                    smf_bearer_t *one = qos_flow;

                    smf_sbi_send_smpolicycontrol_qnc_report(sess, OpenAPI_qos_notif_type_NOT_GUARANTEED, &one, 1,
                            qos_flow->alt_qos.set[alt_index - 1].id);
                } else if (num_not_fulfilled < OGS_ARRAY_SIZE(not_fulfilled))
                    not_fulfilled[num_not_fulfilled++] = qos_flow;
            } else if (item->notificationCause == NGAP_NotificationCause_fulfilled) {
                if (num_fulfilled < OGS_ARRAY_SIZE(fulfilled))
                    fulfilled[num_fulfilled++] = qos_flow;
            }
        }
    }
    if (num_not_fulfilled)
        smf_sbi_send_smpolicycontrol_qnc_report(
                sess, OpenAPI_qos_notif_type_NOT_GUARANTEED, not_fulfilled, num_not_fulfilled, NULL);
    if (num_fulfilled)
        smf_sbi_send_smpolicycontrol_qnc_report(
                sess, OpenAPI_qos_notif_type_GUARANTEED, fulfilled, num_fulfilled, NULL);

    ogs_assert(true == ogs_sbi_send_http_status_no_content(stream));
    rv = OGS_OK;

cleanup:
    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceNotifyTransfer, &message);
    return rv;
}

/* TS 23.502 V19.10.0 clause 4.3.3.2: "If the N2 SM information indicates failure of whole N2 SM request (i.e. no part of the N2
 * SM request is successful in (R)AN), the SMF assumes that the NAS PDU, if provided in step 3, was not forwarded by NG-RAN to
 * UE" and "if the PDU Session modification is UE triggered the SMF shall reject the PDU session modification". A join that went
 * with it did not take place either. */
int ngap_handle_pdu_session_resource_modify_unsuccessful_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_pkbuf_t *pkbuf)
{
    smf_ue_t *smf_ue = NULL;
    ogs_pkbuf_t *n1smbuf = NULL;
    bool handover = false;
    int rv;

    NGAP_PDUSessionResourceModifyUnsuccessfulTransfer_t message;

    ogs_assert(pkbuf);
    ogs_assert(stream);
    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    rv = ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceModifyUnsuccessfulTransfer, &message, sizeof(message), pkbuf);
    if (rv != OGS_OK || !message.cause) {
        ogs_error("[%s:%d] Cannot decode NGAP message", smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "Cannot decode the unsuccessful modification", smf_ue->supi);
        rv = OGS_ERROR;
        goto cleanup;
    }

    ogs_warn("[%s:%d] The NG-RAN did not modify the PDU session: Cause[Group:%d Cause:%d]", smf_ue->supi, sess->psi,
            message.cause->present, (int)message.cause->choice.radioNetwork);

    handover = message.cause->present == NGAP_Cause_PR_radioNetwork &&
        (message.cause->choice.radioNetwork == NGAP_CauseRadioNetwork_ng_intra_system_handover_triggered ||
         message.cause->choice.radioNetwork == NGAP_CauseRadioNetwork_ng_inter_system_handover_triggered ||
         message.cause->choice.radioNetwork == NGAP_CauseRadioNetwork_xn_handover_triggered);

    smf_gsm_command_refused_by_ran(sess);
    smf_mbs_joins_answered_by_ran(sess->id, false);
    smf_mbs_individual_ran_refused(sess);

    if (sess->pti_awaiting_ran == OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED) {
        ogs_assert(true == ogs_sbi_send_http_status_no_content(stream));
        smf_mbs_removals_refused_by_ran(sess, handover);
        smf_mbs_individual_update(sess);
        goto cleanup;
    }

    sess->pti = sess->pti_awaiting_ran;
    sess->pti_awaiting_ran = OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED;
    n1smbuf = gsm_build_pdu_session_modification_reject(sess, OGS_5GSM_CAUSE_REQUEST_REJECTED_UNSPECIFIED);
    ogs_assert(n1smbuf);
    smf_sbi_send_sm_context_updated_data_n1_n2_message(sess, stream, n1smbuf, OpenAPI_n2_sm_info_type_NULL, NULL);
    smf_mbs_removals_refused_by_ran(sess, handover);
    smf_mbs_individual_update(sess);

cleanup:
    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceModifyUnsuccessfulTransfer, &message);
    return rv;
}

int ngap_handle_pdu_session_resource_modify_response_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_pkbuf_t *pkbuf)
{
    smf_ue_t *smf_ue = NULL;
    smf_bearer_t *qos_flow = NULL;
    int rv, i;
    smf_mbs_qfi_list_t accepted_qfi = { 0 }, failed_qfi = { 0 };

    ogs_pfcp_far_t *dl_far = NULL;

    NGAP_PDUSessionResourceModifyResponseTransfer_t message;

    NGAP_QosFlowAddOrModifyResponseList_t *qosFlowAddOrModifyResponseList;

    ogs_assert(pkbuf);
    ogs_assert(stream);

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    ogs_debug("PDUSessionResourceModifyResponseTransfer");

    rv = ogs_asn_decode(
            &asn_DEF_NGAP_PDUSessionResourceModifyResponseTransfer,
            &message, sizeof(message), pkbuf);
    if (rv != OGS_OK) {
        ogs_error("[%s:%d] Cannot decode NGAP message",
                smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No N2 SM Info Type", smf_ue->supi);
        goto cleanup;
    }

    handle_l4s_status_ext(sess, message.iE_Extensions, false);
    handle_pdu_set_indicator_ext(sess, message.iE_Extensions, false);
    handle_modification_taken(sess, message.iE_Extensions, false);

    rv = OGS_ERROR;

    if (HOME_ROUTED_ROAMING_IN_VSMF(sess)) {
        /* Home Routed Roaming */
        rv = OGS_OK;

        if (sess->up_cnx_state == OpenAPI_up_cnx_state_ACTIVATING) {
            sess->up_cnx_state = OpenAPI_up_cnx_state_ACTIVATED;
            smf_sbi_send_sm_context_updated_data_up_cnx_state(
                    sess, stream, OpenAPI_up_cnx_state_ACTIVATED);
        } else {
            ogs_assert(true == ogs_sbi_send_http_status_no_content(stream));
        }

        goto cleanup;
    }

    if (message.qosFlowFailedToAddOrModifyList) {
        /* TS 29.512 V19.7.0 clause 4.2.4.15: the rules of the flows that the access network could not set up are INACTIVE */
        smf_bearer_t *failed[OGS_MAX_NUM_OF_PCC_RULE];
        int num_of_failed = 0;

        for (i = 0; i < OGS_ASN_LIST_COUNT(
                    message.qosFlowFailedToAddOrModifyList) &&
                    num_of_failed < OGS_ARRAY_SIZE(failed); i++) {
            NGAP_QosFlowWithCauseItem_t *item = OGS_ASN_LIST_GET(
                    message.qosFlowFailedToAddOrModifyList, i);

            if (item)
                qfi_list_add(&failed_qfi, item->qosFlowIdentifier);
            if (item)
                failed[num_of_failed] = smf_qos_flow_find_by_qfi(
                        sess, item->qosFlowIdentifier);
            if (item && failed[num_of_failed])
                num_of_failed++;
        }
        if (num_of_failed)
            smf_sbi_send_smpolicycontrol_rule_report(
                    sess, false, failed, num_of_failed);
    }

    qosFlowAddOrModifyResponseList = message.qosFlowAddOrModifyResponseList;
    for (i = 0; qosFlowAddOrModifyResponseList && i < OGS_ASN_LIST_COUNT(qosFlowAddOrModifyResponseList); i++) {
        NGAP_QosFlowAddOrModifyResponseItem_t *item = OGS_ASN_LIST_GET(qosFlowAddOrModifyResponseList, i);

        if (item)
            qfi_list_add(&accepted_qfi, item->qosFlowIdentifier);
    }
    smf_mbs_individual_ran_modified(sess, MBS_SUPPORT_OF(NGAP_ProtocolExtensionContainer_14713P291_t,
                NGAP_PDUSessionResourceModifyResponseTransfer_ExtIEs, message.iE_Extensions), &accepted_qfi, &failed_qfi);

    if (!qosFlowAddOrModifyResponseList) {
        /* QosFlow Release */
        rv = OGS_OK;

        ogs_assert(true == ogs_sbi_send_http_status_no_content(stream));
        smf_mbs_individual_update(sess);

        goto cleanup;
    }

    ogs_list_init(&sess->qos_flow_to_modify_list);

    if (qosFlowAddOrModifyResponseList) {
        for (i = 0; i < OGS_ASN_LIST_COUNT(qosFlowAddOrModifyResponseList);
                i++) {
            NGAP_QosFlowAddOrModifyResponseItem_t
                *qosFlowAddOrModifyResponseItem = NULL;
            qosFlowAddOrModifyResponseItem =
                OGS_ASN_LIST_GET(qosFlowAddOrModifyResponseList, i);

            if (qosFlowAddOrModifyResponseItem) {
                qos_flow = smf_qos_flow_find_by_qfi(sess,
                        qosFlowAddOrModifyResponseItem->qosFlowIdentifier);
                if (qos_flow) {
                    qos_flow->alt_current = current_set_index(
                            (NGAP_ProtocolExtensionContainer_14713P340_t *)qosFlowAddOrModifyResponseItem->iE_Extensions);
                    dl_far = qos_flow->dl_far;
                    ogs_assert(dl_far);

                    dl_far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;
                    ogs_assert(OGS_OK ==
                        ogs_pfcp_ip_to_outer_header_creation(
                            &sess->remote_dl_ip,
                            &dl_far->outer_header_creation,
                            &dl_far->outer_header_creation_len));
                    dl_far->outer_header_creation.teid = sess->remote_dl_teid;

                    ogs_list_add(&sess->qos_flow_to_modify_list,
                                    &qos_flow->to_modify_node);
                }
            }
        }
    }

    if (ogs_list_count(&sess->qos_flow_to_modify_list) == 0) {
        bool associated = false;

        for (i = 0; i < accepted_qfi.num; i++)
            associated |= smf_mbs_assoc_flow_find_by_qfi(sess, accepted_qfi.qfi[i]) != NULL;
        /*
         * Late response: the QoS flows were released after the request
         * was sent, nothing is left to activate. Not an error of the session.
         */
        if (!associated)
            ogs_warn("[%s:%d] The QoS flows of the response no longer exist",
                    smf_ue->supi, sess->psi);
        ogs_assert(true == ogs_sbi_send_http_status_no_content(stream));
        smf_mbs_individual_update(sess);
        rv = OGS_OK;
        goto cleanup;
    }

    {
        /* TS 29.512 V19.7.0 clause 4.2.4.14: the resources of the flows are allocated */
        smf_bearer_t *allocated[OGS_MAX_NUM_OF_PCC_RULE];
        int num_of_allocated = 0;

        ogs_list_for_each_entry(&sess->qos_flow_to_modify_list,
                    qos_flow, to_modify_node) {
            if (num_of_allocated < OGS_ARRAY_SIZE(allocated))
                allocated[num_of_allocated++] = qos_flow;
        }
        smf_sbi_send_smpolicycontrol_rule_report(
                sess, true, allocated, num_of_allocated);
    }

    ogs_assert(OGS_OK ==
            smf_5gc_pfcp_send_qos_flow_list_modification_request(
                sess, stream,
                OGS_PFCP_MODIFY_DL_ONLY|OGS_PFCP_MODIFY_ACTIVATE, 0));
    smf_mbs_individual_update(sess);

    rv = OGS_OK;

cleanup:
    ogs_asn_free(
            &asn_DEF_NGAP_PDUSessionResourceModifyResponseTransfer, &message);
    return rv;
}

int ngap_handle_path_switch_request_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_pkbuf_t *pkbuf)
{
    smf_ue_t *smf_ue = NULL;
    smf_bearer_t *qos_flow = NULL;
    int r, rv, i;

    uint32_t remote_dl_teid;
    ogs_ip_t remote_dl_ip;

    bool far_update = false;
    int num_of_qos_flow_modified = 0;
    smf_mbs_qfi_list_t accepted_qfi = { 0 };

    NGAP_PathSwitchRequestTransfer_t message;

    NGAP_UPTransportLayerInformation_t *dL_NGU_UP_TNLInformation = NULL;
    NGAP_QosFlowAcceptedItem_t *acceptedQosFlowItem = NULL;
    NGAP_GTPTunnel_t *gTPTunnel = NULL;

    NGAP_QosFlowAcceptedList_t *qosFlowAcceptedList = NULL;

    ogs_assert(pkbuf);
    ogs_assert(stream);

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    ogs_debug("PathSwitchRequestTransfer");

    rv = ogs_asn_decode(&asn_DEF_NGAP_PathSwitchRequestTransfer,
            &message, sizeof(message), pkbuf);
    if (rv != OGS_OK) {
        ogs_error("[%s:%d] Cannot decode NGAP message",
                smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No N2 SM Info Type", smf_ue->supi);
        goto cleanup;
    }

    handle_pdu_set_indicator_handover(sess, message.iE_Extensions, true);

    rv = OGS_ERROR;

    dL_NGU_UP_TNLInformation = message.dL_NGU_UP_TNLInformation;
    if (!dL_NGU_UP_TNLInformation) {
        ogs_error("[%s:%d] No DL-NGU-UP-TNLInformation",
                smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No DL-NGU-UP-TNLInformation", smf_ue->supi);
        goto cleanup;
    }

    if (dL_NGU_UP_TNLInformation->present !=
        NGAP_UPTransportLayerInformation_PR_gTPTunnel) {
        ogs_error(
            "[%s:%d] Unknown dL_NGU_UP_TNLInformation->present [%d]",
            smf_ue->supi, sess->psi, dL_NGU_UP_TNLInformation->present);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "Unknown dL_NGU_UP_TNLInformation->present", smf_ue->supi);
        goto cleanup;
    }

    gTPTunnel = dL_NGU_UP_TNLInformation->choice.gTPTunnel;
    if (!gTPTunnel) {
        ogs_error("[%s:%d] No GTPTunnel", smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No GTPTunnel", smf_ue->supi);
        goto cleanup;
    }

    rv = ogs_asn_BIT_STRING_to_ip(
            &gTPTunnel->transportLayerAddress, &remote_dl_ip);
    if (rv != OGS_OK) {
        ogs_error("[%s:%d] No transportLayerAddress", smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No transportLayerAddress", smf_ue->supi);
        goto cleanup;
    }
    if (!remote_dl_ip.ipv4 && !remote_dl_ip.ipv6) {
        ogs_error("[%s:%d] Invalid GTP Tunnel IP (IPv4/IPv6 all zero)",
                smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "Invalid GTP Tunnel IP (IPv4/IPv6 all zero)", smf_ue->supi);
        goto cleanup;
    }
    ogs_asn_OCTET_STRING_to_uint32(&gTPTunnel->gTP_TEID, &remote_dl_teid);

    /* Need to Update? */
    if (memcmp(&sess->remote_dl_ip, &remote_dl_ip, sizeof(sess->remote_dl_ip)) != 0 ||
        sess->remote_dl_teid != remote_dl_teid)
        far_update = true;

    /* sess->remote_dl_ip/teid are committed atomically below, see #4413 */

    if (HOME_ROUTED_ROAMING_IN_VSMF(sess)) {
        ogs_list_for_each(&sess->bearer_list, qos_flow) {
            ogs_pfcp_far_t *dl_far = qos_flow->dl_far;
            ogs_assert(dl_far);
            if (dl_far->apply_action != OGS_PFCP_APPLY_ACTION_FORW) {
                far_update = true;
            }

            dl_far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;
            ogs_assert(OGS_OK ==
                ogs_pfcp_ip_to_outer_header_creation(
                        &remote_dl_ip,
                        &dl_far->outer_header_creation,
                        &dl_far->outer_header_creation_len));
            dl_far->outer_header_creation.teid = remote_dl_teid;
            num_of_qos_flow_modified++;
        }
    } else {
        qosFlowAcceptedList = message.qosFlowAcceptedList;
        if (!qosFlowAcceptedList) {
            ogs_error("[%s:%d] No QosFlowAcceptedList",
                    smf_ue->supi, sess->psi);
            smf_sbi_send_sm_context_update_error_log(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    "No QosFlowAcceptedList", smf_ue->supi);
            goto cleanup;
        }

        for (i = 0; i < OGS_ASN_LIST_COUNT(qosFlowAcceptedList); i++) {
            acceptedQosFlowItem = OGS_ASN_LIST_GET(qosFlowAcceptedList, i);
            if (acceptedQosFlowItem) {
                qfi_list_add(&accepted_qfi, acceptedQosFlowItem->qosFlowIdentifier);
            }
            if (acceptedQosFlowItem) {
                smf_bearer_t *qos_flow = smf_qos_flow_find_by_qfi(
                        sess, acceptedQosFlowItem->qosFlowIdentifier);

                if (qos_flow) {
                    ogs_pfcp_far_t *dl_far = qos_flow->dl_far;
                    ogs_assert(dl_far);
                    if (dl_far->apply_action != OGS_PFCP_APPLY_ACTION_FORW) {
                        far_update = true;
                    }

                    dl_far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;
                    ogs_assert(OGS_OK ==
                        ogs_pfcp_ip_to_outer_header_creation(
                            &remote_dl_ip,
                            &dl_far->outer_header_creation,
                            &dl_far->outer_header_creation_len));
                    dl_far->outer_header_creation.teid = remote_dl_teid;
                    num_of_qos_flow_modified++;
                }
            }
        }
    }

    smf_mbs_individual_path_switched(sess, MBS_SUPPORT_OF(NGAP_ProtocolExtensionContainer_14713P267_t,
                NGAP_PathSwitchRequestTransfer_ExtIEs, message.iE_Extensions), &accepted_qfi);

    /* See issue #4413 - same guard as in setup_response_transfer */
    if (far_update && num_of_qos_flow_modified == 0) {
        ogs_error("[%s:%d] No matching QoS flow to modify - "
                "skipping PFCP Session Modification",
                smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No matching QoS flow", smf_ue->supi);
        goto cleanup;
    }

    if (far_update) {
        uint64_t pfcp_flags =
            OGS_PFCP_MODIFY_DL_ONLY|OGS_PFCP_MODIFY_ACTIVATE|
            OGS_PFCP_MODIFY_XN_HANDOVER|OGS_PFCP_MODIFY_END_MARKER;

        /* Atomically commit session state with the PFCP send below. */
        memcpy(&sess->remote_dl_ip, &remote_dl_ip, sizeof(sess->remote_dl_ip));
        sess->remote_dl_teid = remote_dl_teid;

        if (HOME_ROUTED_ROAMING_IN_VSMF(sess)) {
            pfcp_flags |= OGS_PFCP_MODIFY_HOME_ROUTED_ROAMING;
            pfcp_flags |= OGS_PFCP_MODIFY_OUTER_HEADER_REMOVAL;
        }

        ogs_assert(OGS_OK ==
            smf_5gc_pfcp_send_all_pdr_modification_request(
                sess, stream, pfcp_flags, 0, 0));
    } else {
        if (HOME_ROUTED_ROAMING_IN_VSMF(sess)) {
            sess->nsmf_param.request_indication =
                OpenAPI_request_indication_UE_REQ_PDU_SES_MOD;

            sess->nsmf_param.up_cnx_state = OpenAPI_up_cnx_state_ACTIVATED;

            sess->nsmf_param.serving_network = true;

            ogs_assert(OGS_OK ==
                    ogs_sockaddr_to_ip(
                        sess->local_dl_addr, sess->local_dl_addr6,
                        &sess->nsmf_param.dl_ip));
            sess->nsmf_param.dl_teid = sess->local_dl_teid;

            sess->nsmf_param.an_type = sess->an_type;
            sess->nsmf_param.rat_type = sess->sbi_rat_type;

            r = smf_sbi_discover_and_send(
                    OpenAPI_service_name_nsmf_pdusession, NULL,
                    smf_nsmf_pdusession_build_hsmf_update_data, sess, stream,
                    SMF_UPDATE_STATE_ACTIVATED_FROM_XN_HANDOVER,
                    NULL);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
        } else {
            ogs_pkbuf_t *n2smbuf =
                ngap_build_path_switch_request_ack_transfer(sess);
            ogs_assert(n2smbuf);

            smf_sbi_send_sm_context_updated_data_n2smbuf(sess, stream,
                OpenAPI_n2_sm_info_type_PATH_SWITCH_REQ_ACK, n2smbuf);
            smf_mbs_send_removals(sess);
            smf_mbs_send_area_session_changes(sess);
            smf_mbs_individual_update(sess);
        }
    }

    rv = OGS_OK;

cleanup:
    ogs_asn_free(&asn_DEF_NGAP_PathSwitchRequestTransfer, &message);
    return rv;
}

int ngap_handle_handover_required_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_pkbuf_t *pkbuf)
{
    smf_ue_t *smf_ue = NULL;
    int rv;

    NGAP_HandoverRequiredTransfer_t message;

    NGAP_DirectForwardingPathAvailability_t
        *directForwardingPathAvailability = NULL;

    ogs_pkbuf_t *n2smbuf = NULL;

    ogs_assert(pkbuf);
    ogs_assert(stream);

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    ogs_debug("HandoverRequiredTransfer");

    rv = ogs_asn_decode(&asn_DEF_NGAP_HandoverRequiredTransfer,
            &message, sizeof(message), pkbuf);
    if (rv != OGS_OK) {
        ogs_error("[%s:%d] Cannot decode NGAP message",
                smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No N2 SM Info Type", smf_ue->supi);
        goto cleanup;
    }

    directForwardingPathAvailability = message.directForwardingPathAvailability;
    sess->handover.data_forwarding_not_possible = !directForwardingPathAvailability;
    sess->handover.indirect_data_forwarding = false;    /* that of the handover before */

    n2smbuf = ngap_build_pdu_session_resource_setup_request_transfer(sess);
    ogs_assert(n2smbuf);

    smf_sbi_send_sm_context_updated_data(
        sess, stream, 0, OpenAPI_ho_state_PREPARING,
        NULL, OpenAPI_n2_sm_info_type_PDU_RES_SETUP_REQ, n2smbuf);

    rv = OGS_OK;

cleanup:
    ogs_asn_free(&asn_DEF_NGAP_HandoverRequiredTransfer, &message);
    return rv;
}

int ngap_handle_handover_request_ack(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_pkbuf_t *pkbuf)
{
    smf_ue_t *smf_ue = NULL;
    smf_bearer_t *qos_flow = NULL;
    int rv, i;
    ogs_ip_t remote_dl_ip;
    smf_mbs_qfi_list_t accepted_qfi = { 0 };

    NGAP_HandoverRequestAcknowledgeTransfer_t message;

    NGAP_UPTransportLayerInformation_t *dL_NGU_UP_TNLInformation = NULL;
    NGAP_UPTransportLayerInformation_t *dLForwardingUP_TNLInformation = NULL;
    NGAP_QosFlowListWithDataForwarding_t *qosFlowSetupResponseList = NULL;
    NGAP_QosFlowItemWithDataForwarding_t *qosFlowSetupResponseItem = NULL;
    NGAP_GTPTunnel_t *gTPTunnel = NULL;

    ogs_assert(pkbuf);
    ogs_assert(stream);

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    ogs_debug("HandoverRequestAcknowledgeTransfer");

    rv = ogs_asn_decode(&asn_DEF_NGAP_HandoverRequestAcknowledgeTransfer,
            &message, sizeof(message), pkbuf);
    if (rv != OGS_OK) {
        ogs_error("[%s:%d] Cannot decode NGAP message",
                smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No N2 SM Info Type", smf_ue->supi);
        goto cleanup;
    }

    handle_pdu_set_indicator_handover(sess, message.iE_Extensions, false);

    rv = OGS_ERROR;

    dL_NGU_UP_TNLInformation = message.dL_NGU_UP_TNLInformation;
    if (!dL_NGU_UP_TNLInformation) {
        ogs_error("[%s:%d] No DL-NGU-UP-TNLInformation",
                smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No DL-NGU-UP-TNLInformation", smf_ue->supi);
        goto cleanup;
    }

    if (dL_NGU_UP_TNLInformation->present !=
        NGAP_UPTransportLayerInformation_PR_gTPTunnel) {
        ogs_error(
            "[%s:%d] Unknown dL_NGU_UP_TNLInformation->present [%d]",
            smf_ue->supi, sess->psi, dL_NGU_UP_TNLInformation->present);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "Unknown dL_NGU_UP_TNLInformation->present", smf_ue->supi);
        goto cleanup;
    }

    gTPTunnel = dL_NGU_UP_TNLInformation->choice.gTPTunnel;
    if (!gTPTunnel) {
        ogs_error("[%s:%d] No GTPTunnel", smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No GTPTunnel", smf_ue->supi);
        goto cleanup;
    }

    rv = ogs_asn_BIT_STRING_to_ip(&gTPTunnel->transportLayerAddress,
            &remote_dl_ip);
    if (rv != OGS_OK) {
        ogs_error("[%s:%d] No transportLayerAddress", smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "No transportLayerAddress", smf_ue->supi);
        goto cleanup;
    }
    if (!remote_dl_ip.ipv4 && !remote_dl_ip.ipv6) {
        ogs_error("[%s:%d] Invalid GTP Tunnel IP (IPv4/IPv6 all zero)",
                smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "Invalid GTP Tunnel IP (IPv4/IPv6 all zero)", smf_ue->supi);
        goto cleanup;
    }
    memcpy(&sess->handover.remote_dl_ip, &remote_dl_ip,
            sizeof(sess->handover.remote_dl_ip));
    ogs_asn_OCTET_STRING_to_uint32(&gTPTunnel->gTP_TEID,
            &sess->handover.remote_dl_teid);

    if (HOME_ROUTED_ROAMING_IN_VSMF(sess)) {
        ogs_list_for_each(&sess->bearer_list, qos_flow) {
            ogs_pfcp_far_t *dl_far = qos_flow->dl_far;
            ogs_assert(dl_far);

            dl_far->handover.prepared = true;
        }
    } else {
        qosFlowSetupResponseList = message.qosFlowSetupResponseList;
        if (!qosFlowSetupResponseList) {
            ogs_error("[%s:%d] No QosFlowSetupResponseList",
                    smf_ue->supi, sess->psi);
            smf_sbi_send_sm_context_update_error_log(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    "No QosFlowSetupResponseList", smf_ue->supi);
            goto cleanup;
        }

        for (i = 0; i < OGS_ASN_LIST_COUNT(qosFlowSetupResponseList); i++) {
            qosFlowSetupResponseItem =
                OGS_ASN_LIST_GET(qosFlowSetupResponseList, i);
            if (qosFlowSetupResponseItem) {
                qfi_list_add(&accepted_qfi, qosFlowSetupResponseItem->qosFlowIdentifier);
            }
            if (qosFlowSetupResponseItem) {
                smf_bearer_t *qos_flow = smf_qos_flow_find_by_qfi(
                        sess, qosFlowSetupResponseItem->qosFlowIdentifier);

                if (qos_flow) {
                    ogs_pfcp_far_t *dl_far = qos_flow->dl_far;
                    ogs_assert(dl_far);

                    dl_far->handover.prepared = true;
                }
            }
        }
    }

    smf_mbs_individual_handover_prepared(sess, MBS_SUPPORT_OF(NGAP_ProtocolExtensionContainer_14713P144_t,
                NGAP_HandoverRequestAcknowledgeTransfer_ExtIEs, message.iE_Extensions), &accepted_qfi);

    dLForwardingUP_TNLInformation = message.dLForwardingUP_TNLInformation;
    if (dLForwardingUP_TNLInformation) {
        if (dLForwardingUP_TNLInformation->present !=
                NGAP_UPTransportLayerInformation_PR_gTPTunnel) {
            ogs_error(
                "[%s:%d] Unknown dLForwardingUP_TNLInformation->present [%d]",
                smf_ue->supi, sess->psi, dL_NGU_UP_TNLInformation->present);
            smf_sbi_send_sm_context_update_error_log(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    "Unknown dLForwardingUP_TNLInformation->present",
                    smf_ue->supi);
            goto cleanup;
        }

        gTPTunnel = dLForwardingUP_TNLInformation->choice.gTPTunnel;
        if (!gTPTunnel) {
            ogs_error("[%s:%d] No GTPTunnel", smf_ue->supi, sess->psi);
            smf_sbi_send_sm_context_update_error_log(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    "No GTPTunnel", smf_ue->supi);
            goto cleanup;
        }

        rv = ogs_asn_BIT_STRING_to_ip(&gTPTunnel->transportLayerAddress,
                &remote_dl_ip);
        if (rv != OGS_OK) {
            ogs_error("[%s:%d] No transportLayerAddress",
                    smf_ue->supi, sess->psi);
            smf_sbi_send_sm_context_update_error_log(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    "No transportLayerAddress", smf_ue->supi);
            goto cleanup;
        }
        if (!remote_dl_ip.ipv4 && !remote_dl_ip.ipv6) {
            ogs_error("[%s:%d] Invalid GTP Tunnel IP (IPv4/IPv6 all zero)",
                    smf_ue->supi, sess->psi);
            smf_sbi_send_sm_context_update_error_log(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    "Invalid GTP Tunnel IP (IPv4/IPv6 all zero)", smf_ue->supi);
            goto cleanup;
        }
        memcpy(&sess->handover.remote_dl_ip, &remote_dl_ip,
                sizeof(sess->handover.remote_dl_ip));
        ogs_asn_OCTET_STRING_to_uint32(&gTPTunnel->gTP_TEID,
                &sess->handover.remote_dl_teid);

        sess->handover.indirect_data_forwarding = true;
    }

    sess->handover.prepared = true;

    if (sess->handover.indirect_data_forwarding == true && smf_sess_have_indirect_data_forwarding(sess) == true) {
        ogs_error("We found redundant INDIRECT Tunnel");
        ogs_error("It will be automatically removed");

        ogs_assert(OGS_OK ==
            smf_5gc_pfcp_send_all_pdr_modification_request(
                sess, stream,
                OGS_PFCP_MODIFY_INDIRECT|
                /*
                 * Firstly, OGS_PFCP_MODIFY_REMOVE is only appled.
                 * And then, after receiving PFCP response message,
                 * we can apply OGS_PFCP_MODIFY_CREATE.
                 *
                 * PFCP build is implemented as below.
                 *
                 * if OGS_PFCP_MODIFY_REMOVE
                 * else if OGS_PFCP_MODIFY_CREATE
                 * else if ..
                 * ...
                 */
                OGS_PFCP_MODIFY_REMOVE|OGS_PFCP_MODIFY_CREATE,
                0, 0));
    } else if (sess->handover.indirect_data_forwarding == true && smf_sess_create_indirect_data_forwarding(sess)) {
        ogs_assert(OGS_OK ==
            smf_5gc_pfcp_send_all_pdr_modification_request(
                sess, stream,
                OGS_PFCP_MODIFY_INDIRECT|OGS_PFCP_MODIFY_CREATE,
                0, 0));
    } else {
        ogs_pkbuf_t *n2smbuf = NULL;

        /* without PDRs for it the handover goes on, and the data that is in the source node is lost */
        sess->handover.indirect_data_forwarding = false;
        n2smbuf = ngap_build_handover_command_transfer(sess);
        ogs_assert(n2smbuf);

        smf_sbi_send_sm_context_updated_data(
            sess, stream, 0, OpenAPI_ho_state_PREPARED,
            NULL, OpenAPI_n2_sm_info_type_HANDOVER_CMD, n2smbuf);
    }

    rv = OGS_OK;

cleanup:
    ogs_asn_free(&asn_DEF_NGAP_HandoverRequestAcknowledgeTransfer, &message);
    return rv;
}

/* The target NG-RAN node did not take the PDU session.
 * TS 29.502 V19.8.0 clause 5.2.2.3.4.2: “the cause in the error attribute set to HANDOVER_RESOURCE_ALLOCATION_FAILURE, if the target 5G-AN failed to establish resources for the PDU session.”
 * The PDU session goes on in the source node, and the AMF tells of the end of the handover. */
int ngap_handle_handover_resource_allocation_unsuccessful_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_pkbuf_t *pkbuf)
{
    NGAP_HandoverResourceAllocationUnsuccessfulTransfer_t message;
    NGAP_Cause_PR group = NGAP_Cause_PR_misc;
    long cause = NGAP_CauseMisc_unspecified;
    smf_ue_t *smf_ue = NULL;
    int rv;

    ogs_assert(sess);
    ogs_assert(stream);
    ogs_assert(pkbuf);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    rv = ogs_asn_decode(&asn_DEF_NGAP_HandoverResourceAllocationUnsuccessfulTransfer, &message, sizeof(message), pkbuf);
    if (rv != OGS_OK) {
        ogs_error("[%s:%d] Cannot decode NGAP message", smf_ue->supi, sess->psi);
        smf_sbi_send_sm_context_update_error_log(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "Cannot decode the Handover Resource Allocation Unsuccessful Transfer", smf_ue->supi);
        goto cleanup;
    }

    if (message.cause && message.cause->present != NGAP_Cause_PR_NOTHING &&
            message.cause->present != NGAP_Cause_PR_choice_Extensions) {
        group = message.cause->present;
        cause = message.cause->choice.radioNetwork;
    }
    ogs_warn("[%s:%d] The target NG-RAN node refuses the PDU session, Cause[Group:%d Cause:%ld]",
            smf_ue->supi, sess->psi, group, cause);

    smf_sess_handover_forget(sess);
    smf_sbi_send_sm_context_update_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN,
            OGS_SBI_APP_ERRNO_HANDOVER_RESOURCE_ALLOCATION_FAILURE, "No resource in the target NG-RAN node", smf_ue->supi,
            NULL, ngap_build_handover_preparation_unsuccessful_transfer(group, cause),
            OpenAPI_n2_sm_info_type_HANDOVER_PREP_FAIL, OpenAPI_up_cnx_state_NULL);

cleanup:
    ogs_asn_free(&asn_DEF_NGAP_HandoverResourceAllocationUnsuccessfulTransfer, &message);
    return rv;
}
