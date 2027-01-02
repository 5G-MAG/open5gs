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
#include "qmc.h"
#include "cag.h"

static void ngap_build_plmn_support_list(NGAP_PLMNSupportList_t *PLMNSupportList)
{
    int i, j;

    ogs_assert(PLMNSupportList);

    for (i = 0; i < amf_self()->num_of_plmn_support; i++) {
        NGAP_PLMNSupportItem_t *NGAP_PLMNSupportItem = NULL;
        NGAP_PLMNIdentity_t *pLMNIdentity = NULL;
        NGAP_SliceSupportList_t *sliceSupportList = NULL;

        /* Skip PLMNs with no S-NSSAIs (invalid NGAP configuration) */
        if (amf_self()->plmn_support[i].num_of_s_nssai == 0) {
            ogs_warn("Skipping PLMN at index %d with no S-NSSAIs", i);
            continue;
        }

        NGAP_PLMNSupportItem = (NGAP_PLMNSupportItem_t *)
                CALLOC(1, sizeof(NGAP_PLMNSupportItem_t));
        pLMNIdentity = &NGAP_PLMNSupportItem->pLMNIdentity;
        sliceSupportList = CALLOC(1, sizeof(*sliceSupportList));
        ogs_assert(sliceSupportList);
        NGAP_PLMNSupportItem->sliceSupportList = sliceSupportList;

        ogs_asn_buffer_to_OCTET_STRING(
                &amf_self()->plmn_support[i].plmn_id,
                OGS_PLMN_ID_LEN, pLMNIdentity);
        for (j = 0; j < amf_self()->plmn_support[i].num_of_s_nssai; j++) {
            NGAP_SliceSupportItem_t *NGAP_SliceSupportItem = NULL;
            NGAP_S_NSSAI_t *s_NSSAI = NULL;
            NGAP_SST_t *sST = NULL;

            NGAP_SliceSupportItem = (NGAP_SliceSupportItem_t *)
                    CALLOC(1, sizeof(NGAP_SliceSupportItem_t));
            s_NSSAI = CALLOC(1, sizeof(*s_NSSAI));
            ogs_assert(s_NSSAI);
            NGAP_SliceSupportItem->s_NSSAI = s_NSSAI;
            sST = &s_NSSAI->sST;

            ogs_asn_uint8_to_OCTET_STRING(
                amf_self()->plmn_support[i].s_nssai[j].sst, sST);
            if (amf_self()->plmn_support[i].s_nssai[j].sd.v !=
                    OGS_S_NSSAI_NO_SD_VALUE) {
                s_NSSAI->sD = CALLOC(1, sizeof(NGAP_SD_t));
                ogs_asn_uint24_to_OCTET_STRING(
                    amf_self()->plmn_support[i].s_nssai[j].sd, s_NSSAI->sD);
            }

            ASN_SEQUENCE_ADD(&sliceSupportList->list, NGAP_SliceSupportItem);
        }

        ASN_SEQUENCE_ADD(&PLMNSupportList->list, NGAP_PLMNSupportItem);
    }
}

ogs_pkbuf_t *ngap_build_ng_setup_response(void)
{
    int i;

    NGAP_NGAP_PDU_t pdu;
    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_NGSetupResponse_t *NGSetupResponse = NULL;

    NGAP_NGSetupResponseIEs_t *ie = NULL;
    NGAP_AMFName_t *AMFName = NULL;
    NGAP_ServedGUAMIList_t *ServedGUAMIList = NULL;
    NGAP_RelativeAMFCapacity_t *RelativeAMFCapacity = NULL;
    NGAP_PLMNSupportList_t *PLMNSupportList = NULL;

    ogs_debug("NGSetupResponse");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome =
        CALLOC(1, sizeof(NGAP_SuccessfulOutcome_t));

    successfulOutcome = pdu.choice.successfulOutcome;
    successfulOutcome->procedureCode = NGAP_ProcedureCode_id_NGSetup;
    successfulOutcome->criticality = NGAP_Criticality_reject;
    successfulOutcome->value.present =
        NGAP_SuccessfulOutcome__value_PR_NGSetupResponse;

    NGSetupResponse = CALLOC(1, sizeof(*NGSetupResponse));
    ogs_assert(NGSetupResponse);
    successfulOutcome->value.choice.NGSetupResponse = NGSetupResponse;

    NGSetupResponse->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_NGSetupResponse);
    ogs_assert(NGSetupResponse->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_NGSetupResponseIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(NGSetupResponse->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AMFName;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_NGSetupResponseIEs__value_PR_AMFName;

    AMFName = CALLOC(1, sizeof(*AMFName));
    ogs_assert(AMFName);
    ie->value.choice.AMFName = AMFName;

    ie = CALLOC(1, sizeof(NGAP_NGSetupResponseIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(NGSetupResponse->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_ServedGUAMIList;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_NGSetupResponseIEs__value_PR_ServedGUAMIList;

    ServedGUAMIList = CALLOC(1, sizeof(*ServedGUAMIList));
    ogs_assert(ServedGUAMIList);
    ie->value.choice.ServedGUAMIList = ServedGUAMIList;

    ie = CALLOC(1, sizeof(NGAP_NGSetupResponseIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(NGSetupResponse->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_RelativeAMFCapacity;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_NGSetupResponseIEs__value_PR_RelativeAMFCapacity;

    RelativeAMFCapacity = CALLOC(1, sizeof(*RelativeAMFCapacity));
    ogs_assert(RelativeAMFCapacity);
    ie->value.choice.RelativeAMFCapacity = RelativeAMFCapacity;

    ie = CALLOC(1, sizeof(NGAP_NGSetupResponseIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(NGSetupResponse->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_PLMNSupportList;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_NGSetupResponseIEs__value_PR_PLMNSupportList;

    PLMNSupportList = CALLOC(1, sizeof(*PLMNSupportList));
    ogs_assert(PLMNSupportList);
    ie->value.choice.PLMNSupportList = PLMNSupportList;

    ogs_asn_buffer_to_OCTET_STRING((char*)amf_self()->amf_name,
            strlen(amf_self()->amf_name), AMFName);

    for (i = 0; i < amf_self()->num_of_served_guami; i++) {
        NGAP_ServedGUAMIItem_t *ServedGUAMIItem = NULL;
        NGAP_GUAMI_t *gUAMI = NULL;
        NGAP_PLMNIdentity_t *pLMNIdentity = NULL;
        NGAP_AMFRegionID_t *aMFRegionID = NULL;
        NGAP_AMFSetID_t *aMFSetID = NULL;
        NGAP_AMFPointer_t *aMFPointer = NULL;

        ServedGUAMIItem = (NGAP_ServedGUAMIItem_t *)
                CALLOC(1, sizeof(NGAP_ServedGUAMIItem_t));
        gUAMI = CALLOC(1, sizeof(*gUAMI));
        ogs_assert(gUAMI);
        ServedGUAMIItem->gUAMI = gUAMI;
        pLMNIdentity = &gUAMI->pLMNIdentity;
        aMFRegionID = &gUAMI->aMFRegionID;
        aMFSetID = &gUAMI->aMFSetID;
        aMFPointer = &gUAMI->aMFPointer;

        ogs_asn_buffer_to_OCTET_STRING(
                &amf_self()->served_guami[i].plmn_id,
                OGS_PLMN_ID_LEN, pLMNIdentity);
        ogs_ngap_uint8_to_AMFRegionID(
                ogs_amf_region_id(&amf_self()->served_guami[i].amf_id),
                aMFRegionID);
        ogs_ngap_uint16_to_AMFSetID(
                ogs_amf_set_id(&amf_self()->served_guami[i].amf_id),
                aMFSetID);
        ogs_ngap_uint8_to_AMFPointer(
                ogs_amf_pointer(&amf_self()->served_guami[i].amf_id),
                aMFPointer);

        ASN_SEQUENCE_ADD(&ServedGUAMIList->list, ServedGUAMIItem);
    }

    *RelativeAMFCapacity = amf_self()->relative_capacity;

    ngap_build_plmn_support_list(PLMNSupportList);

    /* TS 38.413 V19.4.0 clause 8.7.1.2: "If the AMF supports mobile IAB, the AMF shall include the Mobile IAB Supported
     * IE in the NG SETUP RESPONSE message." */
    if (amf_self()->mbsr.supported) {
        ie = CALLOC(1, sizeof(NGAP_NGSetupResponseIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(NGSetupResponse->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MobileIAB_Supported;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_NGSetupResponseIEs__value_PR_MobileIAB_Supported;
        ie->value.choice.MobileIAB_Supported = CALLOC(1, sizeof(NGAP_MobileIAB_Supported_t));
        ogs_assert(ie->value.choice.MobileIAB_Supported);
        *ie->value.choice.MobileIAB_Supported = NGAP_MobileIAB_Supported_true;
    }

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_ng_setup_failure(
        NGAP_Cause_PR group, long cause, long time_to_wait)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_UnsuccessfulOutcome_t *unsuccessfulOutcome = NULL;
    NGAP_NGSetupFailure_t *NGSetupFailure = NULL;

    NGAP_NGSetupFailureIEs_t *ie = NULL;
    NGAP_Cause_t *Cause = NULL;

    ogs_debug("    Group[%d] Cause[%d] TimeToWait[%ld]",
            group, (int)cause, time_to_wait);

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_unsuccessfulOutcome;
    pdu.choice.unsuccessfulOutcome =
        CALLOC(1, sizeof(NGAP_UnsuccessfulOutcome_t));

    unsuccessfulOutcome = pdu.choice.unsuccessfulOutcome;
    unsuccessfulOutcome->procedureCode = NGAP_ProcedureCode_id_NGSetup;
    unsuccessfulOutcome->criticality = NGAP_Criticality_reject;
    unsuccessfulOutcome->value.present =
        NGAP_UnsuccessfulOutcome__value_PR_NGSetupFailure;

    NGSetupFailure = CALLOC(1, sizeof(*NGSetupFailure));
    ogs_assert(NGSetupFailure);
    unsuccessfulOutcome->value.choice.NGSetupFailure = NGSetupFailure;

    NGSetupFailure->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_NGSetupFailure);
    ogs_assert(NGSetupFailure->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_NGSetupFailureIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(NGSetupFailure->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_Cause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_NGSetupFailureIEs__value_PR_Cause;

    Cause = CALLOC(1, sizeof(*Cause));
    ogs_assert(Cause);
    ie->value.choice.Cause = Cause;
    Cause->present = group;
    Cause->choice.radioNetwork = cause;

    if (time_to_wait > -1) {
        ie = CALLOC(1, sizeof(NGAP_NGSetupFailureIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(NGSetupFailure->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_TimeToWait;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_NGSetupFailureIEs__value_PR_TimeToWait;

        ie->value.choice.TimeToWait = CALLOC(1,
                sizeof(*ie->value.choice.TimeToWait));
        ogs_assert(ie->value.choice.TimeToWait);
        *ie->value.choice.TimeToWait = time_to_wait;
    }

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_amf_configuration_update(void)
{
    int i, num_plmn = 0;
    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_AMFConfigurationUpdate_t *AMFConfigurationUpdate = NULL;

    NGAP_AMFConfigurationUpdateIEs_t *ie = NULL;
    NGAP_PLMNSupportList_t *PLMNSupportList = NULL;

    ogs_debug("AMFConfigurationUpdate");

    /* Count valid PLMNs (those with at least one S-NSSAI) */
    for (i = 0; i < amf_self()->num_of_plmn_support; i++) {
        if (amf_self()->plmn_support[i].num_of_s_nssai > 0) {
            num_plmn++;
        }
    }

    /*
     * Build message even without PLMNs to notify gNBs
     * If no PLMNs, the PLMNSupportList IE is omitted
     */
    if (num_plmn == 0) {
        ogs_warn("Building AMF Configuration Update with no PLMNs (gNBs will be notified)");
    }

    memset(&pdu, 0, sizeof(NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode = NGAP_ProcedureCode_id_AMFConfigurationUpdate;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_AMFConfigurationUpdate;

    AMFConfigurationUpdate = CALLOC(1, sizeof(*AMFConfigurationUpdate));
    ogs_assert(AMFConfigurationUpdate);
    initiatingMessage->value.choice.AMFConfigurationUpdate = AMFConfigurationUpdate;

    AMFConfigurationUpdate->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_AMFConfigurationUpdate);
    ogs_assert(AMFConfigurationUpdate->protocolIEs);

    /* Only add PLMNSupportList IE if there are PLMNs */
    if (num_plmn > 0) {
        ie = CALLOC(1, sizeof(NGAP_AMFConfigurationUpdateIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(AMFConfigurationUpdate->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_PLMNSupportList;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present =
            NGAP_AMFConfigurationUpdateIEs__value_PR_PLMNSupportList;

        PLMNSupportList = CALLOC(1, sizeof(*PLMNSupportList));
        ogs_assert(PLMNSupportList);
        ie->value.choice.PLMNSupportList = PLMNSupportList;
        ngap_build_plmn_support_list(PLMNSupportList);
    }

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_ran_configuration_update_ack(void)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_RANConfigurationUpdateAcknowledge_t
        *RANConfigurationUpdateAcknowledge = NULL;

    ogs_debug("RANConfigurationUpdateAcknowledge");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome = CALLOC(1, sizeof(NGAP_SuccessfulOutcome_t));

    successfulOutcome = pdu.choice.successfulOutcome;
    successfulOutcome->procedureCode =
        NGAP_ProcedureCode_id_RANConfigurationUpdate;
    successfulOutcome->criticality = NGAP_Criticality_reject;
    successfulOutcome->value.present =
        NGAP_SuccessfulOutcome__value_PR_RANConfigurationUpdateAcknowledge;

    RANConfigurationUpdateAcknowledge =
        CALLOC(1, sizeof(*RANConfigurationUpdateAcknowledge));
    ogs_assert(RANConfigurationUpdateAcknowledge);
    successfulOutcome->value.choice.RANConfigurationUpdateAcknowledge =
        RANConfigurationUpdateAcknowledge;

    RANConfigurationUpdateAcknowledge->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_RANConfigurationUpdateAcknowledge);
    ogs_assert(RANConfigurationUpdateAcknowledge->protocolIEs);

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_ran_configuration_update_failure(
        NGAP_Cause_PR group, long cause, long time_to_wait)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_UnsuccessfulOutcome_t *unsuccessfulOutcome = NULL;
    NGAP_RANConfigurationUpdateFailure_t *RANConfigurationUpdateFailure = NULL;

    NGAP_RANConfigurationUpdateFailureIEs_t *ie = NULL;
    NGAP_Cause_t *Cause = NULL;
    NGAP_TimeToWait_t *TimeToWait = NULL;

    ogs_debug("    Group[%d] Cause[%d] TimeToWait[%ld]",
            group, (int)cause, time_to_wait);

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_unsuccessfulOutcome;
    pdu.choice.unsuccessfulOutcome =
        CALLOC(1, sizeof(NGAP_UnsuccessfulOutcome_t));

    unsuccessfulOutcome = pdu.choice.unsuccessfulOutcome;
    unsuccessfulOutcome->procedureCode =
        NGAP_ProcedureCode_id_RANConfigurationUpdate;
    unsuccessfulOutcome->criticality = NGAP_Criticality_reject;
    unsuccessfulOutcome->value.present =
        NGAP_UnsuccessfulOutcome__value_PR_RANConfigurationUpdateFailure;

    RANConfigurationUpdateFailure = CALLOC(1, sizeof(*RANConfigurationUpdateFailure));
    ogs_assert(RANConfigurationUpdateFailure);
    unsuccessfulOutcome->value.choice.RANConfigurationUpdateFailure = RANConfigurationUpdateFailure;

    RANConfigurationUpdateFailure->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_RANConfigurationUpdateFailure);
    ogs_assert(RANConfigurationUpdateFailure->protocolIEs);

    if (time_to_wait > -1) {
        ie = CALLOC(1, sizeof(NGAP_RANConfigurationUpdateFailureIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(RANConfigurationUpdateFailure->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_TimeToWait;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present =
            NGAP_RANConfigurationUpdateFailureIEs__value_PR_TimeToWait;

        TimeToWait = CALLOC(1, sizeof(*TimeToWait));
        ogs_assert(TimeToWait);
        ie->value.choice.TimeToWait = TimeToWait;
    }

    ie = CALLOC(1, sizeof(NGAP_RANConfigurationUpdateFailureIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(RANConfigurationUpdateFailure->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_Cause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_RANConfigurationUpdateFailureIEs__value_PR_Cause;

    Cause = CALLOC(1, sizeof(*Cause));
    ogs_assert(Cause);
    ie->value.choice.Cause = Cause;
    Cause->present = group;
    Cause->choice.radioNetwork = cause;

    if (TimeToWait)
        *TimeToWait = time_to_wait;

    return ogs_ngap_encode(&pdu);
}

/* The Mobile IAB Authorized IE of the context of a UE that is a mobile IAB-node in the NG-RAN node, none (NULL) for any
 * other UE.
 * Basis: 3GPP TS 23.502 V19.10.0, clause 4.2.2.2.2. */
static NGAP_MobileIAB_Authorized_t *build_mobile_iab_authorized(amf_ue_t *amf_ue)
{
    NGAP_MobileIAB_Authorized_t *MobileIAB_Authorized;
    int authorization = amf_ue_mbsr_authorization(amf_ue);

    if (authorization == AMF_MBSR_NO_INFORMATION)
        return NULL;

    MobileIAB_Authorized = CALLOC(1, sizeof(*MobileIAB_Authorized));
    ogs_assert(MobileIAB_Authorized);
    *MobileIAB_Authorized = authorization == AMF_MBSR_AUTHORIZED ?
        NGAP_MobileIAB_Authorized_authorized : NGAP_MobileIAB_Authorized_not_authorized;
    return MobileIAB_Authorized;
}

/*
 * The first message of this AMF to the NG-RAN node, after the Initial AMF forwarded the Registration Request with
 * Namf_Communication_N1MessageNotify, carries the AMF name of the initial AMF in the Old AMF IE (the NG-RAN node then
 * updates its N2 termination point for the UE); the AMF name is given once.
 * Basis: 3GPP TS 23.502 V19.10.0, clause 4.2.2.2.3.
 */
static NGAP_AMFName_t *take_old_amf_name(ran_ue_t *ran_ue)
{
    NGAP_AMFName_t *old_amf = NULL;

    if (!ran_ue || !ran_ue->initial_amf_name)
        return NULL;

    old_amf = CALLOC(1, sizeof(*old_amf));
    ogs_assert(old_amf);
    ogs_asn_buffer_to_OCTET_STRING(ran_ue->initial_amf_name, strlen(ran_ue->initial_amf_name), old_amf);
    ogs_free(ran_ue->initial_amf_name);
    ran_ue->initial_amf_name = NULL;
    return old_amf;
}

ogs_pkbuf_t *ngap_build_downlink_nas_transport(
    ran_ue_t *ran_ue, amf_ue_t *amf_ue,
    ogs_pkbuf_t *gmmbuf, bool ue_ambr, bool allowed_nssai)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_DownlinkNASTransport_t *DownlinkNASTransport = NULL;

    NGAP_DownlinkNASTransport_IEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_NAS_PDU_t *NAS_PDU = NULL;
    NGAP_UEAggregateMaximumBitRate_t *UEAggregateMaximumBitRate = NULL;
    NGAP_AllowedNSSAI_t *AllowedNSSAI = NULL;

    ogs_assert(gmmbuf);
    ogs_assert(ran_ue);
    ogs_assert(amf_ue);

    ogs_debug("DownlinkNASTransport");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode =
        NGAP_ProcedureCode_id_DownlinkNASTransport;
    initiatingMessage->criticality = NGAP_Criticality_ignore;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_DownlinkNASTransport;

    DownlinkNASTransport = CALLOC(1, sizeof(*DownlinkNASTransport));
    ogs_assert(DownlinkNASTransport);
    initiatingMessage->value.choice.DownlinkNASTransport = DownlinkNASTransport;

    DownlinkNASTransport->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_DownlinkNASTransport);
    ogs_assert(DownlinkNASTransport->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_DownlinkNASTransport_IEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(DownlinkNASTransport->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_DownlinkNASTransport_IEs__value_PR_AMF_UE_NGAP_ID;

    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_DownlinkNASTransport_IEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(DownlinkNASTransport->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_DownlinkNASTransport_IEs__value_PR_RAN_UE_NGAP_ID;

    RAN_UE_NGAP_ID = CALLOC(1, sizeof(*RAN_UE_NGAP_ID));
    ogs_assert(RAN_UE_NGAP_ID);
    ie->value.choice.RAN_UE_NGAP_ID = RAN_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_DownlinkNASTransport_IEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(DownlinkNASTransport->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_NAS_PDU;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_DownlinkNASTransport_IEs__value_PR_NAS_PDU;

    NAS_PDU = CALLOC(1, sizeof(*NAS_PDU));
    ogs_assert(NAS_PDU);
    ie->value.choice.NAS_PDU = NAS_PDU;

    {
        NGAP_AMFName_t *OldAMF = take_old_amf_name(ran_ue);

        if (OldAMF) {
            ie = CALLOC(1, sizeof(NGAP_DownlinkNASTransport_IEs_t));
            ogs_assert(ie);
            ASN_SEQUENCE_ADD(DownlinkNASTransport->protocolIEs, ie);

            ie->id = NGAP_ProtocolIE_ID_id_OldAMF;
            ie->criticality = NGAP_Criticality_reject;
            ie->value.present = NGAP_DownlinkNASTransport_IEs__value_PR_AMFName;
            ie->value.choice.AMFName = OldAMF;
        }
    }

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    asn_uint642INTEGER(AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    *RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    NAS_PDU->size = gmmbuf->len;
    NAS_PDU->buf = CALLOC(NAS_PDU->size, sizeof(uint8_t));
    memcpy(NAS_PDU->buf, gmmbuf->data, NAS_PDU->size);
    ogs_pkbuf_free(gmmbuf);

    /*
     * TS 38.413
     * 8.6.2 Downlink NAS Transport
     * 8.6.2.1. Successful Operation
     *
     * The UE Aggregate Maximum Bit Rate IE should be sent to the NG-RAN node
     * if the AMF has not sent it previously
     */
    if (ran_ue->ue_ambr_sent == false && ue_ambr &&
        amf_ue->ue_ambr.downlink && amf_ue->ue_ambr.uplink) {
        ogs_assert(amf_ue);

        ie = CALLOC(1, sizeof(NGAP_DownlinkNASTransport_IEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(DownlinkNASTransport->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_UEAggregateMaximumBitRate;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_DownlinkNASTransport_IEs__value_PR_UEAggregateMaximumBitRate;

        UEAggregateMaximumBitRate = CALLOC(1, sizeof(*UEAggregateMaximumBitRate));
        ogs_assert(UEAggregateMaximumBitRate);
        ie->value.choice.UEAggregateMaximumBitRate = UEAggregateMaximumBitRate;

        asn_uint642INTEGER(
                &UEAggregateMaximumBitRate->uEAggregateMaximumBitRateUL,
                amf_ue->ue_ambr.uplink);
        asn_uint642INTEGER(
                &UEAggregateMaximumBitRate->uEAggregateMaximumBitRateDL,
                amf_ue->ue_ambr.downlink);

        ran_ue->ue_ambr_sent = true;
    }

    if (allowed_nssai) {
        int i;
        ogs_assert(amf_ue);

        ie = CALLOC(1, sizeof(NGAP_DownlinkNASTransport_IEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(DownlinkNASTransport->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_AllowedNSSAI;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present =
            NGAP_DownlinkNASTransport_IEs__value_PR_AllowedNSSAI;

        AllowedNSSAI = CALLOC(1, sizeof(*AllowedNSSAI));
        ogs_assert(AllowedNSSAI);
        ie->value.choice.AllowedNSSAI = AllowedNSSAI;

        ogs_assert(amf_ue->allowed_nssai.num_of_s_nssai);
        for (i = 0; i < amf_ue->allowed_nssai.num_of_s_nssai; i++) {
            NGAP_AllowedNSSAI_Item_t *NGAP_AllowedNSSAI_Item = NULL;
            NGAP_S_NSSAI_t *s_NSSAI = NULL;
            NGAP_SST_t *sST = NULL;

            NGAP_AllowedNSSAI_Item = (NGAP_AllowedNSSAI_Item_t *)
                    CALLOC(1, sizeof(NGAP_AllowedNSSAI_Item_t));
            s_NSSAI = CALLOC(1, sizeof(*s_NSSAI));
            ogs_assert(s_NSSAI);
            NGAP_AllowedNSSAI_Item->s_NSSAI = s_NSSAI;
            sST = &s_NSSAI->sST;

            ogs_asn_uint8_to_OCTET_STRING(
                amf_ue->allowed_nssai.s_nssai[i].sst, sST);
            if (amf_ue->allowed_nssai.s_nssai[i].sd.v !=
                    OGS_S_NSSAI_NO_SD_VALUE) {
                s_NSSAI->sD = CALLOC(1, sizeof(NGAP_SD_t));
                ogs_asn_uint24_to_OCTET_STRING(
                    amf_ue->allowed_nssai.s_nssai[i].sd, s_NSSAI->sD);
            }

            ASN_SEQUENCE_ADD(&AllowedNSSAI->list, NGAP_AllowedNSSAI_Item);
        }
    }

    /* The MBSR authorization of the NAS message is given to the NG-RAN node in the same message.
     * Basis: 3GPP TS 23.501 V19.9.0, clause 5.35A.4. */
    if (amf_ue->mbsr.tell_ran) {
        ie = CALLOC(1, sizeof(NGAP_DownlinkNASTransport_IEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(DownlinkNASTransport->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MobileIAB_Authorized;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_DownlinkNASTransport_IEs__value_PR_MobileIAB_Authorized;

        ie->value.choice.MobileIAB_Authorized = CALLOC(1, sizeof(NGAP_MobileIAB_Authorized_t));
        ogs_assert(ie->value.choice.MobileIAB_Authorized);
        *ie->value.choice.MobileIAB_Authorized = amf_ue_mbsr_authorization(amf_ue) == AMF_MBSR_AUTHORIZED ?
            NGAP_MobileIAB_Authorized_authorized : NGAP_MobileIAB_Authorized_not_authorized;
    }

    /* A change of the Allowed CAG list of the UE goes to the NG-RAN node with the NAS message that tells the UE, and replaces what
     * the NG-RAN node had. Basis: 3GPP TS 38.413 V19.4.0, clause 8.6.2.2. */
    if (amf_ue->cag_mrl_pending) {
        NGAP_MobilityRestrictionList_t *list = amf_ue_build_mobility_restriction_list(amf_ue, ogs_time_now());

        amf_ue->cag_mrl_pending = false;
        if (list) {
            ie = CALLOC(1, sizeof(NGAP_DownlinkNASTransport_IEs_t));
            ogs_assert(ie);
            ASN_SEQUENCE_ADD(DownlinkNASTransport->protocolIEs, ie);

            ie->id = NGAP_ProtocolIE_ID_id_MobilityRestrictionList;
            ie->criticality = NGAP_Criticality_ignore;
            ie->value.present = NGAP_DownlinkNASTransport_IEs__value_PR_MobilityRestrictionList;
            ie->value.choice.MobilityRestrictionList = list;
        }
    }

    return ogs_ngap_encode(&pdu);
}

/*
 * The Allowed CAG list of the UE goes to the NG-RAN node in the Mobility Restriction List of the INITIAL CONTEXT SETUP REQUEST: the
 * NG-RAN node allows access to CAG cells (the cell of an MBSR is one) only when it has the list.
 * Basis: 3GPP TS 38.413 V19.4.0, clause 8.3.1.2, and 3GPP TS 23.501 V19.9.0, clause 5.30.3.4.
 */
static void ngap_add_cag_mobility_restriction_list(
        NGAP_InitialContextSetupRequest_t *InitialContextSetupRequest, amf_ue_t *amf_ue)
{
    NGAP_InitialContextSetupRequestIEs_t *ie = NULL;
    NGAP_MobilityRestrictionList_t *list = NULL;

    ogs_assert(InitialContextSetupRequest);
    ogs_assert(amf_ue);

    list = amf_ue_build_mobility_restriction_list(amf_ue, ogs_time_now());
    if (!list)
        return;

    ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MobilityRestrictionList;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_InitialContextSetupRequestIEs__value_PR_MobilityRestrictionList;
    ie->value.choice.MobilityRestrictionList = list;
}

/*
 * The QMC job of the UE in an INITIAL CONTEXT SETUP REQUEST. TS 38.413 V19.4.0 clause 9.2.2.1: "QMC Configuration
 * Information | O | | 9.3.1.223 | | YES | ignore", and clause 8.3.1.2: "If the QMC Configuration Information IE is included
 * in the INITIAL CONTEXT SETUP REQUEST message, the NG-RAN node shall, if supported, use it for QoE management, as
 * described in TS 38.300 [8]." A job that cannot be carried is left out and the reason logged (see qmc.h).
 */
static void ngap_add_qmc_config_info(
        NGAP_InitialContextSetupRequest_t *InitialContextSetupRequest, amf_ue_t *amf_ue)
{
    NGAP_InitialContextSetupRequestIEs_t *ie = NULL;
    NGAP_QMCConfigInfo_t *QMCConfigInfo = NULL;

    ogs_assert(InitialContextSetupRequest);
    ogs_assert(amf_ue);

    QMCConfigInfo = amf_qmc_build_config_info(amf_ue->qmc_config_info, &amf_ue->nr_tai.plmn_id, amf_ue->supi);
    if (!QMCConfigInfo)
        return;
    ogs_info("[%s] QMC job [%s] given to the NG-RAN node in the INITIAL CONTEXT SETUP REQUEST", amf_ue->supi,
            amf_ue->qmc_config_info->qoe_reference);

    ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_QMCConfigInfo;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_InitialContextSetupRequestIEs__value_PR_QMCConfigInfo;
    ie->value.choice.QMCConfigInfo = QMCConfigInfo;
}

/*
 * The 5G-TMSI the NG-RAN node pages the UE by: the one of the 5G-GUTI being
 * given to the UE, if any, else the current one.
 */
static uint32_t cn_assist_info_m_tmsi(amf_ue_t *amf_ue)
{
    return amf_ue->next.m_tmsi ?
        amf_ue->next.guti.m_tmsi : amf_ue->current.guti.m_tmsi;
}

/* The Paging DRX (TS 38.413 V19.4.0 clause 9.3.1.90) for the DRX value of the UE (TS 24.501 V19.8.0 clause 9.11.3.2A),
 * NULL if none */
static NGAP_PagingDRX_t *paging_drx(uint8_t value)
{
    NGAP_PagingDRX_t *drx = NULL;

    if (value < 1 || value > 4)
        return NULL;
    drx = CALLOC(1, sizeof(*drx));
    ogs_assert(drx);
    *drx = NGAP_PagingDRX_v32 + value - 1;

    return drx;
}

/*
 * TS 38.413 V19.4.0 clause 9.3.1.15: the mandatory IEs and the UE specific DRX, with the
 * registration area of the UE as the TAI List for RRC Inactive.
 * Records on the NG connection the 5G-TMSI the information was given for.
 */
static NGAP_CoreNetworkAssistanceInformationForInactive_t *
    cn_assist_info_for_inactive(ran_ue_t *ran_ue, amf_ue_t *amf_ue)
{
    NGAP_CoreNetworkAssistanceInformationForInactive_t *info = NULL;
    BIT_STRING_t *index = NULL;
    ogs_nas_gprs_timer_t t3512;
    ogs_5gs_tai_t tai[OGS_MAX_NUM_OF_TAI];
    int served_tai_index, num_of_tai = 0, i, j;
    uint32_t m_tmsi, ue_id;

    served_tai_index = amf_find_served_tai(&amf_ue->nr_tai);
    if (served_tai_index < 0) {
        ogs_error("[%s] TAI[PLMN_ID:%06x,TAC:%d] not served: no Core Network "
                "Assistance Information for RRC INACTIVE", amf_ue->supi,
                ogs_plmn_id_hexdump(&amf_ue->nr_tai.plmn_id),
                amf_ue->nr_tai.tac.v);
        return NULL;
    }
    if (ogs_nas_gprs_timer_3_from_sec(
                &t3512, amf_self()->time.t3512.value) != OGS_OK) {
        ogs_error("[%s] T3512 not codable: no Core Network Assistance "
                "Information for RRC INACTIVE", amf_ue->supi);
        return NULL;
    }

    /* maxnoofTAIforInactive is 16: the first TAIs of the registration area */
#define ADD_TAI(__pLMN, __tAC) \
    if (num_of_tai < OGS_MAX_NUM_OF_TAI) { \
        tai[num_of_tai].plmn_id = (__pLMN); \
        tai[num_of_tai].tac = (__tAC); \
        num_of_tai++; \
    }
    {
        ogs_5gs_tai0_list_t *list0 = &amf_self()->served_tai[served_tai_index].list0;
        ogs_5gs_tai1_list_t *list1 = &amf_self()->served_tai[served_tai_index].list1;
        ogs_5gs_tai2_list_t *list2 = &amf_self()->served_tai[served_tai_index].list2;

        for (i = 0; i < OGS_MAX_NUM_OF_TAI && list0->tai[i].num; i++)
            for (j = 0; j < list0->tai[i].num; j++)
                ADD_TAI(list0->tai[i].plmn_id, list0->tai[i].tac[j]);
        for (i = 0; i < OGS_MAX_NUM_OF_TAI && list1->tai[i].num; i++)
            for (j = 0; j < list1->tai[i].num; j++) {
                ogs_uint24_t tac = { .v = list1->tai[i].tac.v + j };
                ADD_TAI(list1->tai[i].plmn_id, tac);
            }
        for (i = 0; i < list2->num; i++)
            ADD_TAI(list2->tai[i].plmn_id, list2->tai[i].tac);
    }
#undef ADD_TAI

    info = CALLOC(1, sizeof(*info));
    ogs_assert(info);

    /* TS 38.304 V19.3.0 clause 7.1: UE_ID "5G-S-TMSI mod 1024", the least
     * significant bits of the 5G-TMSI (TS 23.003 clause 2.11) */
    m_tmsi = cn_assist_info_m_tmsi(amf_ue);
    ue_id = m_tmsi % 1024;
    info->uEIdentityIndexValue = CALLOC(1, sizeof(*info->uEIdentityIndexValue));
    ogs_assert(info->uEIdentityIndexValue);
    info->uEIdentityIndexValue->present =
        NGAP_UEIdentityIndexValue_PR_indexLength10;
    index = &info->uEIdentityIndexValue->choice.indexLength10;
    index->size = 2;
    index->buf = CALLOC(index->size, sizeof(uint8_t));
    ogs_assert(index->buf);
    index->bits_unused = 6;
    index->buf[0] = ue_id >> 2;
    index->buf[1] = (ue_id & 0x03) << 6;

    /* TS 38.413 V19.4.0 clause 9.3.3.24: the coding of the GPRS Timer 3 */
    info->periodicRegistrationUpdateTimer.size = 1;
    info->periodicRegistrationUpdateTimer.buf = CALLOC(1, sizeof(uint8_t));
    ogs_assert(info->periodicRegistrationUpdateTimer.buf);
    info->periodicRegistrationUpdateTimer.bits_unused = 0;
    info->periodicRegistrationUpdateTimer.buf[0] =
        (t3512.unit << 5) | t3512.value;

    info->tAIListForInactive = CALLOC(1, sizeof(*info->tAIListForInactive));
    ogs_assert(info->tAIListForInactive);
    for (i = 0; i < num_of_tai; i++) {
        NGAP_TAIListForInactiveItem_t *item = CALLOC(1, sizeof(*item));
        ogs_assert(item);
        item->tAI = CALLOC(1, sizeof(*item->tAI));
        ogs_assert(item->tAI);
        ogs_ngap_5gs_tai_to_ASN(&tai[i], item->tAI);
        ASN_SEQUENCE_ADD(&info->tAIListForInactive->list, item);
    }

    info->uESpecificDRX = paging_drx(amf_ue->drx.value);

    ran_ue->cn_assist_info_sent = true;
    ran_ue->cn_assist_info_m_tmsi = m_tmsi;

    ogs_info("[%s] Core Network Assistance Information for RRC INACTIVE: "
            "UE Identity Index Value %u", amf_ue->supi, ue_id);
    return info;
}

/*
 * TS 23.501 V19.9.0 clause 5.3.3.2.5: provided "during N2 activation with
 * the (new) serving NG-RAN node"
 */
static void ngap_add_cn_assist_info_for_inactive(
        NGAP_InitialContextSetupRequest_t *InitialContextSetupRequest,
        ran_ue_t *ran_ue, amf_ue_t *amf_ue)
{
    NGAP_InitialContextSetupRequestIEs_t *ie = NULL;
    NGAP_CoreNetworkAssistanceInformationForInactive_t *info = NULL;

    info = cn_assist_info_for_inactive(ran_ue, amf_ue);
    if (!info)
        return;

    ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_CoreNetworkAssistanceInformationForInactive;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_InitialContextSetupRequestIEs__value_PR_CoreNetworkAssistanceInformationForInactive;
    ie->value.choice.CoreNetworkAssistanceInformationForInactive = info;
}

ogs_pkbuf_t *ngap_ue_build_initial_context_setup_request(
            amf_ue_t *amf_ue, ogs_pkbuf_t *gmmbuf)
{
    int i;

    ran_ue_t *ran_ue = NULL;
    amf_sess_t *sess = NULL;

    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_InitialContextSetupRequest_t *InitialContextSetupRequest = NULL;

    NGAP_InitialContextSetupRequestIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_UEAggregateMaximumBitRate_t *UEAggregateMaximumBitRate = NULL;
    NGAP_PDUSessionResourceSetupListCxtReq_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceSetupItemCxtReq_t *PDUSessionItem = NULL;
    NGAP_GUAMI_t *GUAMI = NULL;
    NGAP_AllowedNSSAI_t *AllowedNSSAI = NULL;
    NGAP_UESecurityCapabilities_t *UESecurityCapabilities = NULL;
    NGAP_SecurityKey_t *SecurityKey = NULL;
    NGAP_MaskedIMEISV_t *MaskedIMEISV = NULL;
    NGAP_MobileIAB_Authorized_t *MobileIAB_Authorized = NULL;
    NGAP_NAS_PDU_t *NAS_PDU = NULL;

    ogs_assert(amf_ue);
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ogs_assert(ran_ue);

    ogs_debug("InitialContextSetupRequest(UE)");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode =
        NGAP_ProcedureCode_id_InitialContextSetup;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_InitialContextSetupRequest;

    InitialContextSetupRequest = CALLOC(1, sizeof(*InitialContextSetupRequest));
    ogs_assert(InitialContextSetupRequest);
    initiatingMessage->value.choice.InitialContextSetupRequest = InitialContextSetupRequest;

    InitialContextSetupRequest->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_InitialContextSetupRequest);
    ogs_assert(InitialContextSetupRequest->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_InitialContextSetupRequestIEs__value_PR_AMF_UE_NGAP_ID;

    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_InitialContextSetupRequestIEs__value_PR_RAN_UE_NGAP_ID;

    RAN_UE_NGAP_ID = CALLOC(1, sizeof(*RAN_UE_NGAP_ID));
    ogs_assert(RAN_UE_NGAP_ID);
    ie->value.choice.RAN_UE_NGAP_ID = RAN_UE_NGAP_ID;

    {
        NGAP_AMFName_t *OldAMF = take_old_amf_name(ran_ue);

        if (OldAMF) {
            ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
            ogs_assert(ie);
            ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

            ie->id = NGAP_ProtocolIE_ID_id_OldAMF;
            ie->criticality = NGAP_Criticality_reject;
            ie->value.present = NGAP_InitialContextSetupRequestIEs__value_PR_AMFName;
            ie->value.choice.AMFName = OldAMF;
        }
    }

    /*
     *
     * 9.2.2. UE Context Management Messages
     * 9.2.2.1. INITIAL CONTEXT SETUP REQUEST
     *
     * <TABLE>
     * if PDUsessionResourceSetup
     *
     * SHOULD NOT CHECK PREVIOUSLY SENT
     */
    if (PDU_RES_SETUP_REQ_TRANSFER_NEEDED(amf_ue) == true &&
        amf_ue->ue_ambr.downlink && amf_ue->ue_ambr.uplink) {

        ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_UEAggregateMaximumBitRate;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_InitialContextSetupRequestIEs__value_PR_UEAggregateMaximumBitRate;

        UEAggregateMaximumBitRate = CALLOC(1, sizeof(*UEAggregateMaximumBitRate));
        ogs_assert(UEAggregateMaximumBitRate);
        ie->value.choice.UEAggregateMaximumBitRate = UEAggregateMaximumBitRate;

        asn_uint642INTEGER(
                &UEAggregateMaximumBitRate->uEAggregateMaximumBitRateUL,
                amf_ue->ue_ambr.uplink);
        asn_uint642INTEGER(
                &UEAggregateMaximumBitRate->uEAggregateMaximumBitRateDL,
                amf_ue->ue_ambr.downlink);

        ran_ue->ue_ambr_sent = true;
    }

    ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_GUAMI;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_InitialContextSetupRequestIEs__value_PR_GUAMI;

    GUAMI = CALLOC(1, sizeof(*GUAMI));
    ogs_assert(GUAMI);
    ie->value.choice.GUAMI = GUAMI;

    ogs_list_for_each(&amf_ue->sess_list, sess) {
        OCTET_STRING_t *transfer = NULL;
        NGAP_S_NSSAI_t *s_NSSAI = NULL;
        NGAP_SST_t *sST = NULL;

        if (!sess->transfer.pdu_session_resource_setup_request) continue;

        if (!PDUSessionList) {
            ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
            ogs_assert(ie);
            ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

            ie->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceSetupListCxtReq;
            ie->criticality = NGAP_Criticality_reject;
            ie->value.present = NGAP_InitialContextSetupRequestIEs__value_PR_PDUSessionResourceSetupListCxtReq;

            PDUSessionList = CALLOC(1, sizeof(*PDUSessionList));
            ogs_assert(PDUSessionList);
            ie->value.choice.PDUSessionResourceSetupListCxtReq = PDUSessionList;
        }

        PDUSessionItem = CALLOC(1,
                sizeof(struct NGAP_PDUSessionResourceSetupItemCxtReq));
        ASN_SEQUENCE_ADD(&PDUSessionList->list, PDUSessionItem);

        PDUSessionItem->pDUSessionID = sess->psi;

        s_NSSAI = CALLOC(1, sizeof(*s_NSSAI));
        ogs_assert(s_NSSAI);
        PDUSessionItem->s_NSSAI = s_NSSAI;
        sST = &s_NSSAI->sST;

        ogs_asn_uint8_to_OCTET_STRING(sess->s_nssai.sst, sST);
        if (sess->s_nssai.sd.v != OGS_S_NSSAI_NO_SD_VALUE) {
            s_NSSAI->sD = CALLOC(1, sizeof(NGAP_SD_t));
            ogs_asn_uint24_to_OCTET_STRING(sess->s_nssai.sd, s_NSSAI->sD);
        }

        transfer = &PDUSessionItem->pDUSessionResourceSetupRequestTransfer;
        transfer->size = sess->transfer.pdu_session_resource_setup_request->len;
        transfer->buf = CALLOC(transfer->size, sizeof(uint8_t));
        memcpy(transfer->buf,
                sess->transfer.pdu_session_resource_setup_request->data,
                transfer->size);
    }

    ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AllowedNSSAI;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_InitialContextSetupRequestIEs__value_PR_AllowedNSSAI;

    AllowedNSSAI = CALLOC(1, sizeof(*AllowedNSSAI));
    ogs_assert(AllowedNSSAI);
    ie->value.choice.AllowedNSSAI = AllowedNSSAI;

    ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_UESecurityCapabilities;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_InitialContextSetupRequestIEs__value_PR_UESecurityCapabilities;

    UESecurityCapabilities = CALLOC(1, sizeof(*UESecurityCapabilities));
    ogs_assert(UESecurityCapabilities);
    ie->value.choice.UESecurityCapabilities = UESecurityCapabilities;

    ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_SecurityKey;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_InitialContextSetupRequestIEs__value_PR_SecurityKey;

    SecurityKey = CALLOC(1, sizeof(*SecurityKey));
    ogs_assert(SecurityKey);
    ie->value.choice.SecurityKey = SecurityKey;

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    asn_uint642INTEGER(AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    *RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    ogs_assert(amf_ue->guami);
    ogs_asn_buffer_to_OCTET_STRING(&amf_ue->guami->plmn_id, OGS_PLMN_ID_LEN,
            &GUAMI->pLMNIdentity);
    ogs_ngap_uint8_to_AMFRegionID(ogs_amf_region_id(&amf_ue->guami->amf_id),
            &GUAMI->aMFRegionID);
    ogs_ngap_uint16_to_AMFSetID(ogs_amf_set_id(&amf_ue->guami->amf_id),
            &GUAMI->aMFSetID);
    ogs_ngap_uint8_to_AMFPointer(ogs_amf_pointer(&amf_ue->guami->amf_id),
            &GUAMI->aMFPointer);

    ogs_assert(amf_ue->allowed_nssai.num_of_s_nssai);
    for (i = 0; i < amf_ue->allowed_nssai.num_of_s_nssai; i++) {
        NGAP_AllowedNSSAI_Item_t *NGAP_AllowedNSSAI_Item = NULL;
        NGAP_S_NSSAI_t *s_NSSAI = NULL;
        NGAP_SST_t *sST = NULL;

        NGAP_AllowedNSSAI_Item = (NGAP_AllowedNSSAI_Item_t *)
                CALLOC(1, sizeof(NGAP_AllowedNSSAI_Item_t));
        s_NSSAI = CALLOC(1, sizeof(*s_NSSAI));
        ogs_assert(s_NSSAI);
        NGAP_AllowedNSSAI_Item->s_NSSAI = s_NSSAI;
        sST = &s_NSSAI->sST;

        ogs_asn_uint8_to_OCTET_STRING(
            amf_ue->allowed_nssai.s_nssai[i].sst, sST);
        if (amf_ue->allowed_nssai.s_nssai[i].sd.v !=
                OGS_S_NSSAI_NO_SD_VALUE) {
            s_NSSAI->sD = CALLOC(1, sizeof(NGAP_SD_t));
            ogs_asn_uint24_to_OCTET_STRING(
                amf_ue->allowed_nssai.s_nssai[i].sd, s_NSSAI->sD);
        }

        ASN_SEQUENCE_ADD(&AllowedNSSAI->list, NGAP_AllowedNSSAI_Item);
    }

    UESecurityCapabilities->nRencryptionAlgorithms.size = 2;
    UESecurityCapabilities->nRencryptionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    nRencryptionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->nRencryptionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->nRencryptionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.nr_ea << 1);

    UESecurityCapabilities->nRintegrityProtectionAlgorithms.size = 2;
    UESecurityCapabilities->nRintegrityProtectionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    nRintegrityProtectionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->nRintegrityProtectionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->nRintegrityProtectionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.nr_ia << 1);

    UESecurityCapabilities->eUTRAencryptionAlgorithms.size = 2;
    UESecurityCapabilities->eUTRAencryptionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    eUTRAencryptionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->eUTRAencryptionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->eUTRAencryptionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.eutra_ea << 1);

    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.size = 2;
    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    eUTRAintegrityProtectionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.eutra_ia << 1);

    SecurityKey->size = OGS_SHA256_DIGEST_SIZE;
    SecurityKey->buf = CALLOC(SecurityKey->size, sizeof(uint8_t));
    SecurityKey->bits_unused = 0;
    memcpy(SecurityKey->buf, amf_ue->kgnb, SecurityKey->size);

    if (amf_ue->ueRadioCapability.buf && amf_ue->ueRadioCapability.size) {
        /* Set UeRadioCapability if exists */
        NGAP_UERadioCapability_t *UERadioCapability = NULL;

        ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_UERadioCapability;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present =
            NGAP_InitialContextSetupRequestIEs__value_PR_UERadioCapability;

        UERadioCapability = CALLOC(1, sizeof(*UERadioCapability));
        ogs_assert(UERadioCapability);
        ie->value.choice.UERadioCapability = UERadioCapability;

        ogs_assert(UERadioCapability);
        ogs_asn_buffer_to_OCTET_STRING(
                amf_ue->ueRadioCapability.buf, amf_ue->ueRadioCapability.size,
                UERadioCapability);
    }

    /* TS23.003 6.2.2 Composition of IMEISV
     *
     * The International Mobile station Equipment Identity and
     * Software Version Number (IMEISV) is composed.
     *
     * TAC(8 digits) - SNR(6 digits) - SVN(2 digits)
     * IMEISV(16 digits) ==> 8bytes
     */
    if (amf_ue->masked_imeisv_len == OGS_MAX_IMEISV_LEN) {
        ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MaskedIMEISV;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present =
            NGAP_InitialContextSetupRequestIEs__value_PR_MaskedIMEISV;

        MaskedIMEISV = CALLOC(1, sizeof(*MaskedIMEISV));
        ogs_assert(MaskedIMEISV);
        ie->value.choice.MaskedIMEISV = MaskedIMEISV;

        MaskedIMEISV->size = amf_ue->masked_imeisv_len;
        MaskedIMEISV->buf = CALLOC(MaskedIMEISV->size, sizeof(uint8_t));
        MaskedIMEISV->bits_unused = 0;
        memcpy(MaskedIMEISV->buf, amf_ue->masked_imeisv, MaskedIMEISV->size);
    }

    if ((MobileIAB_Authorized = build_mobile_iab_authorized(amf_ue))) {
        ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MobileIAB_Authorized;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_InitialContextSetupRequestIEs__value_PR_MobileIAB_Authorized;
        ie->value.choice.MobileIAB_Authorized = MobileIAB_Authorized;
    }

    if (gmmbuf) {
        ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_NAS_PDU;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present =
            NGAP_InitialContextSetupRequestIEs__value_PR_NAS_PDU;

        NAS_PDU = CALLOC(1, sizeof(*NAS_PDU));
        ogs_assert(NAS_PDU);
        ie->value.choice.NAS_PDU = NAS_PDU;

        NAS_PDU->size = gmmbuf->len;
        NAS_PDU->buf = CALLOC(NAS_PDU->size, sizeof(uint8_t));
        memcpy(NAS_PDU->buf, gmmbuf->data, NAS_PDU->size);
        ogs_pkbuf_free(gmmbuf);
    }

    ngap_add_cn_assist_info_for_inactive(
            InitialContextSetupRequest, ran_ue, amf_ue);
    ngap_add_qmc_config_info(InitialContextSetupRequest, amf_ue);
    ngap_add_cag_mobility_restriction_list(InitialContextSetupRequest, amf_ue);

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_ue_context_modification_request(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = NULL;

    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_UEContextModificationRequest_t *UEContextModificationRequest = NULL;

    NGAP_UEContextModificationRequestIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_UEAggregateMaximumBitRate_t *UEAggregateMaximumBitRate = NULL;
    NGAP_UESecurityCapabilities_t *UESecurityCapabilities = NULL;
    NGAP_SecurityKey_t *SecurityKey = NULL;
    NGAP_MobileIAB_Authorized_t *MobileIAB_Authorized = NULL;

    ogs_assert(amf_ue);
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ogs_assert(ran_ue);

    ogs_debug("UEContextModificationRequest(UE)");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode =
        NGAP_ProcedureCode_id_UEContextModification;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_UEContextModificationRequest;

    UEContextModificationRequest = CALLOC(1, sizeof(*UEContextModificationRequest));
    ogs_assert(UEContextModificationRequest);
    initiatingMessage->value.choice.UEContextModificationRequest = UEContextModificationRequest;

    UEContextModificationRequest->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_UEContextModificationRequest);
    ogs_assert(UEContextModificationRequest->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_UEContextModificationRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(UEContextModificationRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_UEContextModificationRequestIEs__value_PR_AMF_UE_NGAP_ID;

    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_UEContextModificationRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(UEContextModificationRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_UEContextModificationRequestIEs__value_PR_RAN_UE_NGAP_ID;

    RAN_UE_NGAP_ID = CALLOC(1, sizeof(*RAN_UE_NGAP_ID));
    ogs_assert(RAN_UE_NGAP_ID);
    ie->value.choice.RAN_UE_NGAP_ID = RAN_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_UEContextModificationRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(UEContextModificationRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_UEAggregateMaximumBitRate;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_UEContextModificationRequestIEs__value_PR_UEAggregateMaximumBitRate;

    UEAggregateMaximumBitRate = CALLOC(1, sizeof(*UEAggregateMaximumBitRate));
    ogs_assert(UEAggregateMaximumBitRate);
    ie->value.choice.UEAggregateMaximumBitRate = UEAggregateMaximumBitRate;

    asn_uint642INTEGER(
            &UEAggregateMaximumBitRate->uEAggregateMaximumBitRateUL,
            (amf_ue->ue_ambr.uplink == 0 ||
             amf_ue->ue_ambr.uplink > OGS_MAX_BITRATE_NGAP) ?
                OGS_MAX_BITRATE_NGAP : amf_ue->ue_ambr.uplink);
    asn_uint642INTEGER(
            &UEAggregateMaximumBitRate->uEAggregateMaximumBitRateDL,
            (amf_ue->ue_ambr.downlink == 0 ||
             amf_ue->ue_ambr.downlink > OGS_MAX_BITRATE_NGAP) ?
                OGS_MAX_BITRATE_NGAP : amf_ue->ue_ambr.downlink);

    ran_ue->ue_ambr_sent = true;

    ie = CALLOC(1, sizeof(NGAP_UEContextModificationRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(UEContextModificationRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_UESecurityCapabilities;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_UEContextModificationRequestIEs__value_PR_UESecurityCapabilities;

    UESecurityCapabilities = CALLOC(1, sizeof(*UESecurityCapabilities));
    ogs_assert(UESecurityCapabilities);
    ie->value.choice.UESecurityCapabilities = UESecurityCapabilities;

    ie = CALLOC(1, sizeof(NGAP_UEContextModificationRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(UEContextModificationRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_SecurityKey;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_UEContextModificationRequestIEs__value_PR_SecurityKey;

    SecurityKey = CALLOC(1, sizeof(*SecurityKey));
    ogs_assert(SecurityKey);
    ie->value.choice.SecurityKey = SecurityKey;

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    asn_uint642INTEGER(AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    *RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    UESecurityCapabilities->nRencryptionAlgorithms.size = 2;
    UESecurityCapabilities->nRencryptionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    nRencryptionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->nRencryptionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->nRencryptionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.nr_ea << 1);

    UESecurityCapabilities->nRintegrityProtectionAlgorithms.size = 2;
    UESecurityCapabilities->nRintegrityProtectionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    nRintegrityProtectionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->nRintegrityProtectionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->nRintegrityProtectionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.nr_ia << 1);

    UESecurityCapabilities->eUTRAencryptionAlgorithms.size = 2;
    UESecurityCapabilities->eUTRAencryptionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    eUTRAencryptionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->eUTRAencryptionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->eUTRAencryptionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.eutra_ea << 1);

    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.size = 2;
    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    eUTRAintegrityProtectionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.eutra_ia << 1);

    SecurityKey->size = OGS_SHA256_DIGEST_SIZE;
    SecurityKey->buf = CALLOC(SecurityKey->size, sizeof(uint8_t));
    SecurityKey->bits_unused = 0;
    memcpy(SecurityKey->buf, amf_ue->kgnb, SecurityKey->size);

    if ((MobileIAB_Authorized = build_mobile_iab_authorized(amf_ue))) {
        ie = CALLOC(1, sizeof(NGAP_UEContextModificationRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(UEContextModificationRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MobileIAB_Authorized;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_UEContextModificationRequestIEs__value_PR_MobileIAB_Authorized;
        ie->value.choice.MobileIAB_Authorized = MobileIAB_Authorized;
    }

    return ogs_ngap_encode(&pdu);
}

/*
 * TS 38.413 V19.4.0 clause 9.2.2.7: "QMC Configuration Information | O | | 9.3.1.223 | | YES | ignore" and "QMC
 * Deactivation | O | | 9.3.1.222 | | YES | ignore" in the UE CONTEXT MODIFICATION REQUEST, whose other IEs are optional too.
 * The QoE Reference List of the deactivation is the one reference of the job that the UE had.
 */
ogs_pkbuf_t *ngap_build_ue_context_modification_request_qmc(
        amf_ue_t *amf_ue, bool configure, const uint8_t *old_reference)
{
    ran_ue_t *ran_ue = NULL;

    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_UEContextModificationRequest_t *UEContextModificationRequest = NULL;

    NGAP_UEContextModificationRequestIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_QMCConfigInfo_t *QMCConfigInfo = NULL;
    NGAP_QMCDeactivation_t *QMCDeactivation = NULL;

    ogs_assert(amf_ue);
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ogs_assert(ran_ue);

    if (configure) {
        QMCConfigInfo = amf_qmc_build_config_info(amf_ue->qmc_config_info, &amf_ue->nr_tai.plmn_id, amf_ue->supi);
    }
    if (!QMCConfigInfo && !old_reference)
        return NULL;

    ogs_debug("UEContextModificationRequest(QMC)");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode = NGAP_ProcedureCode_id_UEContextModification;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_UEContextModificationRequest;

    UEContextModificationRequest = CALLOC(1, sizeof(*UEContextModificationRequest));
    ogs_assert(UEContextModificationRequest);
    initiatingMessage->value.choice.UEContextModificationRequest = UEContextModificationRequest;

    UEContextModificationRequest->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_UEContextModificationRequest);
    ogs_assert(UEContextModificationRequest->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_UEContextModificationRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(UEContextModificationRequest->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_UEContextModificationRequestIEs__value_PR_AMF_UE_NGAP_ID;
    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;
    asn_uint642INTEGER(AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);

    ie = CALLOC(1, sizeof(NGAP_UEContextModificationRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(UEContextModificationRequest->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_UEContextModificationRequestIEs__value_PR_RAN_UE_NGAP_ID;
    RAN_UE_NGAP_ID = CALLOC(1, sizeof(*RAN_UE_NGAP_ID));
    ogs_assert(RAN_UE_NGAP_ID);
    ie->value.choice.RAN_UE_NGAP_ID = RAN_UE_NGAP_ID;
    *RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    if (QMCConfigInfo) {
        ie = CALLOC(1, sizeof(NGAP_UEContextModificationRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(UEContextModificationRequest->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_QMCConfigInfo;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_UEContextModificationRequestIEs__value_PR_QMCConfigInfo;
        ie->value.choice.QMCConfigInfo = QMCConfigInfo;
        ogs_info("[%s] QMC job [%s] given to the NG-RAN node in the UE CONTEXT MODIFICATION REQUEST", amf_ue->supi,
                amf_ue->qmc_config_info->qoe_reference);
    }

    if (old_reference) {
        NGAP_QoEReference_t *reference;

        QMCDeactivation = CALLOC(1, sizeof(*QMCDeactivation));
        ogs_assert(QMCDeactivation);
        QMCDeactivation->qoEReferenceList = CALLOC(1, sizeof(*QMCDeactivation->qoEReferenceList));
        ogs_assert(QMCDeactivation->qoEReferenceList);
        reference = CALLOC(1, sizeof(*reference));
        ogs_assert(reference);
        ASN_SEQUENCE_ADD(&QMCDeactivation->qoEReferenceList->list, reference);
        ogs_asn_buffer_to_OCTET_STRING((void *)old_reference, 6, reference);

        ie = CALLOC(1, sizeof(NGAP_UEContextModificationRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(UEContextModificationRequest->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_QMCDeactivation;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_UEContextModificationRequestIEs__value_PR_QMCDeactivation;
        ie->value.choice.QMCDeactivation = QMCDeactivation;
        ogs_info("[%s] QMC job deactivated at the NG-RAN node in the UE CONTEXT MODIFICATION REQUEST", amf_ue->supi);
    }

    return ogs_ngap_encode(&pdu);
}

/*
 * TS 23.501 V19.9.0 clause 5.3.3.2.5: "If any of the parameters included in
 * the RRC Inactive Assistance Information changes as the result of NAS
 * procedure, the AMF shall update the RRC Inactive Assistance Information to
 * the NG-RAN node." The UE CONTEXT MODIFICATION REQUEST that does it when the
 * 5G-TMSI of the UE is no longer the one the NG-RAN node was given, NULL when
 * nothing was given on this NG connection or nothing changed.
 */
ogs_pkbuf_t *ngap_build_ue_context_modification_request_cn_assist(
        amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = NULL;

    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_UEContextModificationRequest_t *UEContextModificationRequest = NULL;

    NGAP_UEContextModificationRequestIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_CoreNetworkAssistanceInformationForInactive_t *info = NULL;

    ogs_assert(amf_ue);
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    if (!ran_ue || !ran_ue->cn_assist_info_sent ||
            ran_ue->cn_assist_info_m_tmsi == cn_assist_info_m_tmsi(amf_ue))
        return NULL;

    info = cn_assist_info_for_inactive(ran_ue, amf_ue);
    if (!info)
        return NULL;

    ogs_debug("UEContextModificationRequest(Inactive)");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode = NGAP_ProcedureCode_id_UEContextModification;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_UEContextModificationRequest;

    UEContextModificationRequest = CALLOC(1, sizeof(*UEContextModificationRequest));
    ogs_assert(UEContextModificationRequest);
    initiatingMessage->value.choice.UEContextModificationRequest = UEContextModificationRequest;

    UEContextModificationRequest->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_UEContextModificationRequest);
    ogs_assert(UEContextModificationRequest->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_UEContextModificationRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(UEContextModificationRequest->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_UEContextModificationRequestIEs__value_PR_AMF_UE_NGAP_ID;
    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;
    asn_uint642INTEGER(AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);

    ie = CALLOC(1, sizeof(NGAP_UEContextModificationRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(UEContextModificationRequest->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_UEContextModificationRequestIEs__value_PR_RAN_UE_NGAP_ID;
    RAN_UE_NGAP_ID = CALLOC(1, sizeof(*RAN_UE_NGAP_ID));
    ogs_assert(RAN_UE_NGAP_ID);
    ie->value.choice.RAN_UE_NGAP_ID = RAN_UE_NGAP_ID;
    *RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    ie = CALLOC(1, sizeof(NGAP_UEContextModificationRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(UEContextModificationRequest->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_CoreNetworkAssistanceInformationForInactive;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_UEContextModificationRequestIEs__value_PR_CoreNetworkAssistanceInformationForInactive;
    ie->value.choice.CoreNetworkAssistanceInformationForInactive = info;

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_sess_build_initial_context_setup_request(
        ran_ue_t *ran_ue, amf_sess_t *sess,
        ogs_pkbuf_t *gmmbuf, ogs_pkbuf_t *n2smbuf)
{
    int i;

    amf_ue_t *amf_ue = NULL;

    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_InitialContextSetupRequest_t *InitialContextSetupRequest = NULL;

    NGAP_InitialContextSetupRequestIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_UEAggregateMaximumBitRate_t *UEAggregateMaximumBitRate = NULL;
    NGAP_PDUSessionResourceSetupListCxtReq_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceSetupItemCxtReq_t *PDUSessionItem = NULL;
    NGAP_GUAMI_t *GUAMI = NULL;
    NGAP_AllowedNSSAI_t *AllowedNSSAI = NULL;
    NGAP_UESecurityCapabilities_t *UESecurityCapabilities = NULL;
    NGAP_SecurityKey_t *SecurityKey = NULL;
    NGAP_MaskedIMEISV_t *MaskedIMEISV = NULL;
    NGAP_MobileIAB_Authorized_t *MobileIAB_Authorized = NULL;

    ogs_assert(sess);
    amf_ue = amf_ue_find_by_id(sess->amf_ue_id);
    ogs_assert(amf_ue);
    ogs_assert(ran_ue);

    ogs_debug("InitialContextSetupRequest(Session)");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode =
        NGAP_ProcedureCode_id_InitialContextSetup;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_InitialContextSetupRequest;

    InitialContextSetupRequest = CALLOC(1, sizeof(*InitialContextSetupRequest));
    ogs_assert(InitialContextSetupRequest);
    initiatingMessage->value.choice.InitialContextSetupRequest = InitialContextSetupRequest;

    InitialContextSetupRequest->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_InitialContextSetupRequest);
    ogs_assert(InitialContextSetupRequest->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_InitialContextSetupRequestIEs__value_PR_AMF_UE_NGAP_ID;

    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_InitialContextSetupRequestIEs__value_PR_RAN_UE_NGAP_ID;

    RAN_UE_NGAP_ID = CALLOC(1, sizeof(*RAN_UE_NGAP_ID));
    ogs_assert(RAN_UE_NGAP_ID);
    ie->value.choice.RAN_UE_NGAP_ID = RAN_UE_NGAP_ID;

    {
        NGAP_AMFName_t *OldAMF = take_old_amf_name(ran_ue);

        if (OldAMF) {
            ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
            ogs_assert(ie);
            ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

            ie->id = NGAP_ProtocolIE_ID_id_OldAMF;
            ie->criticality = NGAP_Criticality_reject;
            ie->value.present = NGAP_InitialContextSetupRequestIEs__value_PR_AMFName;
            ie->value.choice.AMFName = OldAMF;
        }
    }

    /*
     *
     * 9.2.2. UE Context Management Messages
     * 9.2.2.1. INITIAL CONTEXT SETUP REQUEST
     *
     * <TABLE>
     * if PDUsessionResourceSetup
     *
     * SHOULD NOT CHECK PREVIOUSLY SENT
     */
    if ((gmmbuf || n2smbuf) &&
        amf_ue->ue_ambr.downlink && amf_ue->ue_ambr.uplink) {

        ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_UEAggregateMaximumBitRate;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present =
            NGAP_InitialContextSetupRequestIEs__value_PR_UEAggregateMaximumBitRate;

        UEAggregateMaximumBitRate = CALLOC(1, sizeof(*UEAggregateMaximumBitRate));
        ogs_assert(UEAggregateMaximumBitRate);
        ie->value.choice.UEAggregateMaximumBitRate = UEAggregateMaximumBitRate;

        asn_uint642INTEGER(
                &UEAggregateMaximumBitRate->uEAggregateMaximumBitRateUL,
                amf_ue->ue_ambr.uplink);
        asn_uint642INTEGER(
                &UEAggregateMaximumBitRate->uEAggregateMaximumBitRateDL,
                amf_ue->ue_ambr.downlink);

        ran_ue->ue_ambr_sent = true;
    }

    ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_GUAMI;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_InitialContextSetupRequestIEs__value_PR_GUAMI;

    GUAMI = CALLOC(1, sizeof(*GUAMI));
    ogs_assert(GUAMI);
    ie->value.choice.GUAMI = GUAMI;

    if (gmmbuf || n2smbuf) {
        NGAP_NAS_PDU_t *nAS_PDU = NULL;
        OCTET_STRING_t *transfer = NULL;
        NGAP_S_NSSAI_t *s_NSSAI = NULL;
        NGAP_SST_t *sST = NULL;

        ogs_assert(n2smbuf);

        ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceSetupListCxtReq;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_InitialContextSetupRequestIEs__value_PR_PDUSessionResourceSetupListCxtReq;

        PDUSessionList = CALLOC(1, sizeof(*PDUSessionList));
        ogs_assert(PDUSessionList);
        ie->value.choice.PDUSessionResourceSetupListCxtReq = PDUSessionList;

        PDUSessionItem = CALLOC(1,
                sizeof(struct NGAP_PDUSessionResourceSetupItemCxtReq));
        ASN_SEQUENCE_ADD(&PDUSessionList->list, PDUSessionItem);

        if (gmmbuf) {
            PDUSessionItem->nAS_PDU = nAS_PDU = CALLOC(1, sizeof(*nAS_PDU));
            ogs_assert(nAS_PDU);

            nAS_PDU->size = gmmbuf->len;
            nAS_PDU->buf = CALLOC(nAS_PDU->size, sizeof(uint8_t));
            memcpy(nAS_PDU->buf, gmmbuf->data, nAS_PDU->size);
            ogs_pkbuf_free(gmmbuf);
        }

        PDUSessionItem->pDUSessionID = sess->psi;

        s_NSSAI = CALLOC(1, sizeof(*s_NSSAI));
        ogs_assert(s_NSSAI);
        PDUSessionItem->s_NSSAI = s_NSSAI;
        sST = &s_NSSAI->sST;

        ogs_asn_uint8_to_OCTET_STRING(sess->s_nssai.sst, sST);
        if (sess->s_nssai.sd.v != OGS_S_NSSAI_NO_SD_VALUE) {
            s_NSSAI->sD = CALLOC(1, sizeof(NGAP_SD_t));
            ogs_asn_uint24_to_OCTET_STRING(sess->s_nssai.sd, s_NSSAI->sD);
        }

        transfer = &PDUSessionItem->pDUSessionResourceSetupRequestTransfer;
        transfer->size = n2smbuf->len;
        transfer->buf = CALLOC(transfer->size, sizeof(uint8_t));
        memcpy(transfer->buf, n2smbuf->data, transfer->size);
        ogs_pkbuf_free(n2smbuf);
    }

    ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AllowedNSSAI;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_InitialContextSetupRequestIEs__value_PR_AllowedNSSAI;

    AllowedNSSAI = CALLOC(1, sizeof(*AllowedNSSAI));
    ogs_assert(AllowedNSSAI);
    ie->value.choice.AllowedNSSAI = AllowedNSSAI;

    ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_UESecurityCapabilities;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_InitialContextSetupRequestIEs__value_PR_UESecurityCapabilities;

    UESecurityCapabilities = CALLOC(1, sizeof(*UESecurityCapabilities));
    ogs_assert(UESecurityCapabilities);
    ie->value.choice.UESecurityCapabilities = UESecurityCapabilities;

    ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_SecurityKey;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_InitialContextSetupRequestIEs__value_PR_SecurityKey;

    SecurityKey = CALLOC(1, sizeof(*SecurityKey));
    ogs_assert(SecurityKey);
    ie->value.choice.SecurityKey = SecurityKey;

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    asn_uint642INTEGER(AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    *RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    ogs_assert(amf_ue->guami);
    ogs_asn_buffer_to_OCTET_STRING(&amf_ue->guami->plmn_id, OGS_PLMN_ID_LEN,
            &GUAMI->pLMNIdentity);
    ogs_ngap_uint8_to_AMFRegionID(ogs_amf_region_id(&amf_ue->guami->amf_id),
            &GUAMI->aMFRegionID);
    ogs_ngap_uint16_to_AMFSetID(ogs_amf_set_id(&amf_ue->guami->amf_id),
            &GUAMI->aMFSetID);
    ogs_ngap_uint8_to_AMFPointer(ogs_amf_pointer(&amf_ue->guami->amf_id),
            &GUAMI->aMFPointer);

    ogs_assert(amf_ue->allowed_nssai.num_of_s_nssai);
    for (i = 0; i < amf_ue->allowed_nssai.num_of_s_nssai; i++) {
        NGAP_AllowedNSSAI_Item_t *NGAP_AllowedNSSAI_Item = NULL;
        NGAP_S_NSSAI_t *s_NSSAI = NULL;
        NGAP_SST_t *sST = NULL;

        NGAP_AllowedNSSAI_Item = (NGAP_AllowedNSSAI_Item_t *)
                CALLOC(1, sizeof(NGAP_AllowedNSSAI_Item_t));
        s_NSSAI = CALLOC(1, sizeof(*s_NSSAI));
        ogs_assert(s_NSSAI);
        NGAP_AllowedNSSAI_Item->s_NSSAI = s_NSSAI;
        sST = &s_NSSAI->sST;

        ogs_asn_uint8_to_OCTET_STRING(
            amf_ue->allowed_nssai.s_nssai[i].sst, sST);
        if (amf_ue->allowed_nssai.s_nssai[i].sd.v !=
                OGS_S_NSSAI_NO_SD_VALUE) {
            s_NSSAI->sD = CALLOC(1, sizeof(NGAP_SD_t));
            ogs_asn_uint24_to_OCTET_STRING(
                amf_ue->allowed_nssai.s_nssai[i].sd, s_NSSAI->sD);
        }

        ASN_SEQUENCE_ADD(&AllowedNSSAI->list, NGAP_AllowedNSSAI_Item);
    }

    UESecurityCapabilities->nRencryptionAlgorithms.size = 2;
    UESecurityCapabilities->nRencryptionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    nRencryptionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->nRencryptionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->nRencryptionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.nr_ea << 1);

    UESecurityCapabilities->nRintegrityProtectionAlgorithms.size = 2;
    UESecurityCapabilities->nRintegrityProtectionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    nRintegrityProtectionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->nRintegrityProtectionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->nRintegrityProtectionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.nr_ia << 1);

    UESecurityCapabilities->eUTRAencryptionAlgorithms.size = 2;
    UESecurityCapabilities->eUTRAencryptionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    eUTRAencryptionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->eUTRAencryptionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->eUTRAencryptionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.eutra_ea << 1);

    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.size = 2;
    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    eUTRAintegrityProtectionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.eutra_ia << 1);

    SecurityKey->size = OGS_SHA256_DIGEST_SIZE;
    SecurityKey->buf = CALLOC(SecurityKey->size, sizeof(uint8_t));
    SecurityKey->bits_unused = 0;
    memcpy(SecurityKey->buf, amf_ue->kgnb, SecurityKey->size);

    if (amf_ue->ueRadioCapability.buf && amf_ue->ueRadioCapability.size) {
        /* Set UeRadioCapability if exists */
        NGAP_UERadioCapability_t *UERadioCapability = NULL;

        ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_UERadioCapability;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present =
            NGAP_InitialContextSetupRequestIEs__value_PR_UERadioCapability;

        UERadioCapability = CALLOC(1, sizeof(*UERadioCapability));
        ogs_assert(UERadioCapability);
        ie->value.choice.UERadioCapability = UERadioCapability;

        ogs_assert(UERadioCapability);
        ogs_asn_buffer_to_OCTET_STRING(
                amf_ue->ueRadioCapability.buf, amf_ue->ueRadioCapability.size,
                UERadioCapability);
    }

    if ((MobileIAB_Authorized = build_mobile_iab_authorized(amf_ue))) {
        ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MobileIAB_Authorized;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_InitialContextSetupRequestIEs__value_PR_MobileIAB_Authorized;
        ie->value.choice.MobileIAB_Authorized = MobileIAB_Authorized;
    }

    if (amf_ue->masked_imeisv_len) {
        ie = CALLOC(1, sizeof(NGAP_InitialContextSetupRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(InitialContextSetupRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MaskedIMEISV;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present =
            NGAP_InitialContextSetupRequestIEs__value_PR_MaskedIMEISV;

        MaskedIMEISV = CALLOC(1, sizeof(*MaskedIMEISV));
        ogs_assert(MaskedIMEISV);
        ie->value.choice.MaskedIMEISV = MaskedIMEISV;

        MaskedIMEISV->size = amf_ue->masked_imeisv_len;
        MaskedIMEISV->buf = CALLOC(MaskedIMEISV->size, sizeof(uint8_t));
        MaskedIMEISV->bits_unused = 0;
        memcpy(MaskedIMEISV->buf, amf_ue->masked_imeisv, MaskedIMEISV->size);
    }

    ngap_add_cn_assist_info_for_inactive(
            InitialContextSetupRequest, ran_ue, amf_ue);
    ngap_add_qmc_config_info(InitialContextSetupRequest, amf_ue);
    ngap_add_cag_mobility_restriction_list(InitialContextSetupRequest, amf_ue);

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_ue_context_release_command(
    ran_ue_t *ran_ue, NGAP_Cause_PR group, long cause)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_UEContextReleaseCommand_t *UEContextReleaseCommand = NULL;

    NGAP_UEContextReleaseCommand_IEs_t *ie = NULL;
    NGAP_UE_NGAP_IDs_t *UE_NGAP_IDs = NULL;
    NGAP_Cause_t *Cause = NULL;

    ogs_assert(ran_ue);

    ogs_debug("UEContextReleaseCommand");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode = NGAP_ProcedureCode_id_UEContextRelease;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_UEContextReleaseCommand;

    UEContextReleaseCommand = CALLOC(1, sizeof(*UEContextReleaseCommand));
    ogs_assert(UEContextReleaseCommand);
    initiatingMessage->value.choice.UEContextReleaseCommand = UEContextReleaseCommand;

    UEContextReleaseCommand->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_UEContextReleaseCommand);
    ogs_assert(UEContextReleaseCommand->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_UEContextReleaseCommand_IEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(UEContextReleaseCommand->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_UE_NGAP_IDs;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_UEContextReleaseCommand_IEs__value_PR_UE_NGAP_IDs;

    UE_NGAP_IDs = CALLOC(1, sizeof(*UE_NGAP_IDs));
    ogs_assert(UE_NGAP_IDs);
    ie->value.choice.UE_NGAP_IDs = UE_NGAP_IDs;

    ie = CALLOC(1, sizeof(NGAP_UEContextReleaseCommand_IEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(UEContextReleaseCommand->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_Cause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_UEContextReleaseCommand_IEs__value_PR_Cause;

    Cause = CALLOC(1, sizeof(*Cause));
    ogs_assert(Cause);
    ie->value.choice.Cause = Cause;

    if (ran_ue->ran_ue_ngap_id == INVALID_UE_NGAP_ID) {
        UE_NGAP_IDs->present = NGAP_UE_NGAP_IDs_PR_aMF_UE_NGAP_ID;
        asn_uint642INTEGER(
                &UE_NGAP_IDs->choice.aMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    } else {
        UE_NGAP_IDs->present = NGAP_UE_NGAP_IDs_PR_uE_NGAP_ID_pair;
        UE_NGAP_IDs->choice.uE_NGAP_ID_pair =
            CALLOC(1, sizeof(NGAP_UE_NGAP_ID_pair_t));
        asn_uint642INTEGER(
            &UE_NGAP_IDs->choice.uE_NGAP_ID_pair->aMF_UE_NGAP_ID,
            ran_ue->amf_ue_ngap_id);
        UE_NGAP_IDs->choice.uE_NGAP_ID_pair->rAN_UE_NGAP_ID =
            ran_ue->ran_ue_ngap_id;
    }

    Cause->present = group;
    Cause->choice.radioNetwork = cause;

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_ue_build_pdu_session_resource_setup_request(
    amf_ue_t *amf_ue, ogs_pkbuf_t *gmmbuf)
{
    ran_ue_t *ran_ue = NULL;
    amf_sess_t *sess = NULL;

    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_PDUSessionResourceSetupRequest_t *PDUSessionResourceSetupRequest;

    NGAP_PDUSessionResourceSetupRequestIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_NAS_PDU_t *NAS_PDU = NULL;
    NGAP_UEAggregateMaximumBitRate_t *UEAggregateMaximumBitRate = NULL;

    NGAP_PDUSessionResourceSetupListSUReq_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceSetupItemSUReq_t *PDUSessionItem = NULL;

    ogs_assert(amf_ue);
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ogs_assert(ran_ue);

    ogs_debug("PDUSessionResourceSetupRequest(UE)");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode =
        NGAP_ProcedureCode_id_PDUSessionResourceSetup;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_PDUSessionResourceSetupRequest;

    PDUSessionResourceSetupRequest = CALLOC(1, sizeof(*PDUSessionResourceSetupRequest));
    ogs_assert(PDUSessionResourceSetupRequest);
    initiatingMessage->value.choice.PDUSessionResourceSetupRequest = PDUSessionResourceSetupRequest;

    PDUSessionResourceSetupRequest->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_PDUSessionResourceSetupRequest);
    ogs_assert(PDUSessionResourceSetupRequest->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PDUSessionResourceSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_PDUSessionResourceSetupRequestIEs__value_PR_AMF_UE_NGAP_ID;

    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PDUSessionResourceSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_PDUSessionResourceSetupRequestIEs__value_PR_RAN_UE_NGAP_ID;

    RAN_UE_NGAP_ID = CALLOC(1, sizeof(*RAN_UE_NGAP_ID));
    ogs_assert(RAN_UE_NGAP_ID);
    ie->value.choice.RAN_UE_NGAP_ID = RAN_UE_NGAP_ID;

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    asn_uint642INTEGER(AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    *RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    if (gmmbuf) {
        ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceSetupRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(PDUSessionResourceSetupRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_NAS_PDU;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present =
            NGAP_PDUSessionResourceSetupRequestIEs__value_PR_NAS_PDU;

        NAS_PDU = CALLOC(1, sizeof(*NAS_PDU));
        ogs_assert(NAS_PDU);
        ie->value.choice.NAS_PDU = NAS_PDU;

        NAS_PDU->size = gmmbuf->len;
        NAS_PDU->buf = CALLOC(NAS_PDU->size, sizeof(uint8_t));
        memcpy(NAS_PDU->buf, gmmbuf->data, NAS_PDU->size);
        ogs_pkbuf_free(gmmbuf);
    }

    ogs_list_for_each(&amf_ue->sess_list, sess) {
        NGAP_S_NSSAI_t *s_NSSAI = NULL;
        NGAP_SST_t *sST = NULL;
        OCTET_STRING_t *transfer = NULL;

        if (!sess->transfer.pdu_session_resource_setup_request) continue;

        if (!PDUSessionList) {
            ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceSetupRequestIEs_t));
            ogs_assert(ie);
            ASN_SEQUENCE_ADD(PDUSessionResourceSetupRequest->protocolIEs, ie);

            ie->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceSetupListSUReq;
            ie->criticality = NGAP_Criticality_reject;
            ie->value.present = NGAP_PDUSessionResourceSetupRequestIEs__value_PR_PDUSessionResourceSetupListSUReq;

            PDUSessionList = CALLOC(1, sizeof(*PDUSessionList));
            ogs_assert(PDUSessionList);
            ie->value.choice.PDUSessionResourceSetupListSUReq = PDUSessionList;
        }

        PDUSessionItem =
            CALLOC(1, sizeof(struct NGAP_PDUSessionResourceSetupItemSUReq));
        ASN_SEQUENCE_ADD(&PDUSessionList->list, PDUSessionItem);

        PDUSessionItem->pDUSessionID = sess->psi;

        s_NSSAI = CALLOC(1, sizeof(*s_NSSAI));
        ogs_assert(s_NSSAI);
        PDUSessionItem->s_NSSAI = s_NSSAI;
        sST = &s_NSSAI->sST;
        ogs_asn_uint8_to_OCTET_STRING(sess->s_nssai.sst, sST);
        if (sess->s_nssai.sd.v != OGS_S_NSSAI_NO_SD_VALUE) {
            s_NSSAI->sD = CALLOC(1, sizeof(NGAP_SD_t));
            ogs_asn_uint24_to_OCTET_STRING(sess->s_nssai.sd, s_NSSAI->sD);
        }

        transfer = &PDUSessionItem->pDUSessionResourceSetupRequestTransfer;
        transfer->size = sess->transfer.pdu_session_resource_setup_request->len;
        transfer->buf = CALLOC(transfer->size, sizeof(uint8_t));
        memcpy(transfer->buf,
                sess->transfer.pdu_session_resource_setup_request->data,
                transfer->size);
    }

    ogs_assert(PDUSessionList);
    ogs_assert(OGS_ASN_LIST_COUNT(PDUSessionList));

    /*
     * TS 38.413
     * 8.2.1. PDU Session Resource Setup
     * 8.2.1.2. Successful Operation
     *
     * The UE Aggregate Maximum Bit Rate IE should be sent to the NG-RAN node
     * if the AMF has not sent it previously.
     */
    if (ran_ue->ue_ambr_sent == false &&
        PDU_RES_SETUP_REQ_TRANSFER_NEEDED(amf_ue) == true &&
        amf_ue->ue_ambr.downlink && amf_ue->ue_ambr.uplink) {

        ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceSetupRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(PDUSessionResourceSetupRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_UEAggregateMaximumBitRate;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_PDUSessionResourceSetupRequestIEs__value_PR_UEAggregateMaximumBitRate;

        UEAggregateMaximumBitRate = CALLOC(1, sizeof(*UEAggregateMaximumBitRate));
        ogs_assert(UEAggregateMaximumBitRate);
        ie->value.choice.UEAggregateMaximumBitRate = UEAggregateMaximumBitRate;

        asn_uint642INTEGER(
                &UEAggregateMaximumBitRate->uEAggregateMaximumBitRateUL,
                amf_ue->ue_ambr.uplink);
        asn_uint642INTEGER(
                &UEAggregateMaximumBitRate->uEAggregateMaximumBitRateDL,
                amf_ue->ue_ambr.downlink);

        ran_ue->ue_ambr_sent = true;
    }

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_sess_build_pdu_session_resource_setup_request(
        ran_ue_t *ran_ue, amf_sess_t *sess,
        ogs_pkbuf_t *gmmbuf, ogs_pkbuf_t *n2smbuf)
{
    amf_ue_t *amf_ue = NULL;

    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_PDUSessionResourceSetupRequest_t *PDUSessionResourceSetupRequest;

    NGAP_PDUSessionResourceSetupRequestIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;

    NGAP_PDUSessionResourceSetupListSUReq_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceSetupItemSUReq_t *PDUSessionItem = NULL;
    NGAP_NAS_PDU_t *pDUSessionNAS_PDU = NULL;
    NGAP_S_NSSAI_t *s_NSSAI = NULL;
    NGAP_SST_t *sST = NULL;
    OCTET_STRING_t *transfer = NULL;

    NGAP_UEAggregateMaximumBitRate_t *UEAggregateMaximumBitRate = NULL;

    ogs_assert(n2smbuf);
    ogs_assert(sess);

    amf_ue = amf_ue_find_by_id(sess->amf_ue_id);
    ogs_assert(amf_ue);
    ogs_assert(ran_ue);

    ogs_debug("PDUSessionResourceSetupRequest(Session)");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode =
        NGAP_ProcedureCode_id_PDUSessionResourceSetup;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_PDUSessionResourceSetupRequest;

    PDUSessionResourceSetupRequest = CALLOC(1, sizeof(*PDUSessionResourceSetupRequest));
    ogs_assert(PDUSessionResourceSetupRequest);
    initiatingMessage->value.choice.PDUSessionResourceSetupRequest = PDUSessionResourceSetupRequest;

    PDUSessionResourceSetupRequest->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_PDUSessionResourceSetupRequest);
    ogs_assert(PDUSessionResourceSetupRequest->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PDUSessionResourceSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_PDUSessionResourceSetupRequestIEs__value_PR_AMF_UE_NGAP_ID;

    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PDUSessionResourceSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_PDUSessionResourceSetupRequestIEs__value_PR_RAN_UE_NGAP_ID;

    RAN_UE_NGAP_ID = CALLOC(1, sizeof(*RAN_UE_NGAP_ID));
    ogs_assert(RAN_UE_NGAP_ID);
    ie->value.choice.RAN_UE_NGAP_ID = RAN_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PDUSessionResourceSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceSetupListSUReq;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_PDUSessionResourceSetupRequestIEs__value_PR_PDUSessionResourceSetupListSUReq;

    PDUSessionList = CALLOC(1, sizeof(*PDUSessionList));
    ogs_assert(PDUSessionList);
    ie->value.choice.PDUSessionResourceSetupListSUReq = PDUSessionList;

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    asn_uint642INTEGER(AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    *RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    PDUSessionItem =
        CALLOC(1, sizeof(struct NGAP_PDUSessionResourceSetupItemSUReq));
    ASN_SEQUENCE_ADD(&PDUSessionList->list, PDUSessionItem);

    PDUSessionItem->pDUSessionID = sess->psi;

    if (gmmbuf) {
        PDUSessionItem->pDUSessionNAS_PDU =
            pDUSessionNAS_PDU = CALLOC(1, sizeof(NGAP_NAS_PDU_t));
        pDUSessionNAS_PDU->size = gmmbuf->len;
        pDUSessionNAS_PDU->buf =
            CALLOC(pDUSessionNAS_PDU->size, sizeof(uint8_t));
        memcpy(pDUSessionNAS_PDU->buf, gmmbuf->data, pDUSessionNAS_PDU->size);
        ogs_pkbuf_free(gmmbuf);
    }

    s_NSSAI = CALLOC(1, sizeof(*s_NSSAI));
    ogs_assert(s_NSSAI);
    PDUSessionItem->s_NSSAI = s_NSSAI;
    sST = &s_NSSAI->sST;
    ogs_asn_uint8_to_OCTET_STRING(sess->s_nssai.sst, sST);
    if (sess->s_nssai.sd.v != OGS_S_NSSAI_NO_SD_VALUE) {
        s_NSSAI->sD = CALLOC(1, sizeof(NGAP_SD_t));
        ogs_asn_uint24_to_OCTET_STRING(sess->s_nssai.sd, s_NSSAI->sD);
    }

    transfer = &PDUSessionItem->pDUSessionResourceSetupRequestTransfer;
    transfer->size = n2smbuf->len;
    transfer->buf = CALLOC(transfer->size, sizeof(uint8_t));
    memcpy(transfer->buf, n2smbuf->data, transfer->size);
    ogs_pkbuf_free(n2smbuf);

    /*
     * TS 38.413
     * 8.2.1. PDU Session Resource Setup
     * 8.2.1.2. Successful Operation
     *
     * The UE Aggregate Maximum Bit Rate IE should be sent to the NG-RAN node
     * if the AMF has not sent it previously.
     */
    if (ran_ue->ue_ambr_sent == false &&
        amf_ue->ue_ambr.downlink && amf_ue->ue_ambr.uplink) {

        ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceSetupRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(PDUSessionResourceSetupRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_UEAggregateMaximumBitRate;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_PDUSessionResourceSetupRequestIEs__value_PR_UEAggregateMaximumBitRate;

        UEAggregateMaximumBitRate = CALLOC(1, sizeof(*UEAggregateMaximumBitRate));
        ogs_assert(UEAggregateMaximumBitRate);
        ie->value.choice.UEAggregateMaximumBitRate = UEAggregateMaximumBitRate;

        asn_uint642INTEGER(
                &UEAggregateMaximumBitRate->uEAggregateMaximumBitRateUL,
                amf_ue->ue_ambr.uplink);
        asn_uint642INTEGER(
                &UEAggregateMaximumBitRate->uEAggregateMaximumBitRateDL,
                amf_ue->ue_ambr.downlink);

        ran_ue->ue_ambr_sent = true;
    }

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_pdu_session_resource_modify_request(
    amf_sess_t *sess, ogs_pkbuf_t *gmmbuf, ogs_pkbuf_t *n2smbuf)
{
    amf_ue_t *amf_ue = NULL;
    ran_ue_t *ran_ue = NULL;

    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_PDUSessionResourceModifyRequest_t *PDUSessionResourceModifyRequest;

    NGAP_PDUSessionResourceModifyRequestIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;

    NGAP_PDUSessionResourceModifyListModReq_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceModifyItemModReq_t *PDUSessionItem = NULL;
    NGAP_NAS_PDU_t *nAS_PDU = NULL;
    OCTET_STRING_t *transfer = NULL;

    ogs_assert(n2smbuf);
    ogs_assert(sess);

    amf_ue = amf_ue_find_by_id(sess->amf_ue_id);
    ogs_assert(amf_ue);
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ogs_assert(ran_ue);

    ogs_debug("PDUSessionResourceModifyRequest");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode =
        NGAP_ProcedureCode_id_PDUSessionResourceModify;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_PDUSessionResourceModifyRequest;

    PDUSessionResourceModifyRequest = CALLOC(1, sizeof(*PDUSessionResourceModifyRequest));
    ogs_assert(PDUSessionResourceModifyRequest);
    initiatingMessage->value.choice.PDUSessionResourceModifyRequest = PDUSessionResourceModifyRequest;

    PDUSessionResourceModifyRequest->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_PDUSessionResourceModifyRequest);
    ogs_assert(PDUSessionResourceModifyRequest->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceModifyRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PDUSessionResourceModifyRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_PDUSessionResourceModifyRequestIEs__value_PR_AMF_UE_NGAP_ID;

    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceModifyRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PDUSessionResourceModifyRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_PDUSessionResourceModifyRequestIEs__value_PR_RAN_UE_NGAP_ID;

    RAN_UE_NGAP_ID = CALLOC(1, sizeof(*RAN_UE_NGAP_ID));
    ogs_assert(RAN_UE_NGAP_ID);
    ie->value.choice.RAN_UE_NGAP_ID = RAN_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceModifyRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PDUSessionResourceModifyRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceModifyListModReq;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_PDUSessionResourceModifyRequestIEs__value_PR_PDUSessionResourceModifyListModReq;

    PDUSessionList = CALLOC(1, sizeof(*PDUSessionList));
    ogs_assert(PDUSessionList);
    ie->value.choice.PDUSessionResourceModifyListModReq = PDUSessionList;

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    asn_uint642INTEGER(AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    *RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    PDUSessionItem =
        CALLOC(1, sizeof(struct NGAP_PDUSessionResourceModifyItemModReq));
    ASN_SEQUENCE_ADD(&PDUSessionList->list, PDUSessionItem);

    PDUSessionItem->pDUSessionID = sess->psi;

    /* NAS-PDU (O), TS 38.413 V19.4.0 clause 9.2.1.5 */
    if (gmmbuf) {
        PDUSessionItem->nAS_PDU = nAS_PDU = CALLOC(1, sizeof(NGAP_NAS_PDU_t));
        nAS_PDU->size = gmmbuf->len;
        nAS_PDU->buf = CALLOC(nAS_PDU->size, sizeof(uint8_t));
        memcpy(nAS_PDU->buf, gmmbuf->data, nAS_PDU->size);
        ogs_pkbuf_free(gmmbuf);
    }

    transfer = &PDUSessionItem->pDUSessionResourceModifyRequestTransfer;
    transfer->size = n2smbuf->len;
    transfer->buf = CALLOC(transfer->size, sizeof(uint8_t));
    memcpy(transfer->buf, n2smbuf->data, transfer->size);
    ogs_pkbuf_free(n2smbuf);

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_pdu_session_resource_release_command(
    amf_sess_t *sess, ogs_pkbuf_t *gmmbuf, ogs_pkbuf_t *n2smbuf)
{
    amf_ue_t *amf_ue = NULL;
    ran_ue_t *ran_ue = NULL;

    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_PDUSessionResourceReleaseCommand_t *PDUSessionResourceReleaseCommand;

    NGAP_PDUSessionResourceReleaseCommandIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_NAS_PDU_t *NAS_PDU = NULL;

    NGAP_PDUSessionResourceToReleaseListRelCmd_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceToReleaseItemRelCmd_t *PDUSessionItem = NULL;
    OCTET_STRING_t *transfer = NULL;

    ogs_assert(n2smbuf);
    ogs_assert(sess);

    amf_ue = amf_ue_find_by_id(sess->amf_ue_id);
    ogs_assert(amf_ue);
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ogs_assert(ran_ue);

    ogs_debug("PDUSessionResourceReleaseCommand");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode =
        NGAP_ProcedureCode_id_PDUSessionResourceRelease;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_PDUSessionResourceReleaseCommand;

    PDUSessionResourceReleaseCommand = CALLOC(1, sizeof(*PDUSessionResourceReleaseCommand));
    ogs_assert(PDUSessionResourceReleaseCommand);
    initiatingMessage->value.choice.PDUSessionResourceReleaseCommand = PDUSessionResourceReleaseCommand;

    PDUSessionResourceReleaseCommand->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_PDUSessionResourceReleaseCommand);
    ogs_assert(PDUSessionResourceReleaseCommand->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceReleaseCommandIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PDUSessionResourceReleaseCommand->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_PDUSessionResourceReleaseCommandIEs__value_PR_AMF_UE_NGAP_ID;

    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceReleaseCommandIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PDUSessionResourceReleaseCommand->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_PDUSessionResourceReleaseCommandIEs__value_PR_RAN_UE_NGAP_ID;

    RAN_UE_NGAP_ID = CALLOC(1, sizeof(*RAN_UE_NGAP_ID));
    ogs_assert(RAN_UE_NGAP_ID);
    ie->value.choice.RAN_UE_NGAP_ID = RAN_UE_NGAP_ID;

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    asn_uint642INTEGER(AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    *RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    if (gmmbuf) {
        ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceReleaseCommandIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(PDUSessionResourceReleaseCommand->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_NAS_PDU;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present =
            NGAP_PDUSessionResourceReleaseCommandIEs__value_PR_NAS_PDU;

        NAS_PDU = CALLOC(1, sizeof(*NAS_PDU));
        ogs_assert(NAS_PDU);
        ie->value.choice.NAS_PDU = NAS_PDU;

        NAS_PDU->size = gmmbuf->len;
        NAS_PDU->buf = CALLOC(NAS_PDU->size, sizeof(uint8_t));
        memcpy(NAS_PDU->buf, gmmbuf->data, NAS_PDU->size);
        ogs_pkbuf_free(gmmbuf);
    }

    ie = CALLOC(1, sizeof(NGAP_PDUSessionResourceReleaseCommandIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PDUSessionResourceReleaseCommand->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceToReleaseListRelCmd;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_PDUSessionResourceReleaseCommandIEs__value_PR_PDUSessionResourceToReleaseListRelCmd;

    PDUSessionList = CALLOC(1, sizeof(*PDUSessionList));
    ogs_assert(PDUSessionList);
    ie->value.choice.PDUSessionResourceToReleaseListRelCmd = PDUSessionList;

    PDUSessionItem =
        CALLOC(1, sizeof(struct NGAP_PDUSessionResourceToReleaseItemRelCmd));
    ASN_SEQUENCE_ADD(&PDUSessionList->list, PDUSessionItem);

    PDUSessionItem->pDUSessionID = sess->psi;

    transfer = &PDUSessionItem->pDUSessionResourceReleaseCommandTransfer;
    transfer->size = n2smbuf->len;
    transfer->buf = CALLOC(transfer->size, sizeof(uint8_t));
    memcpy(transfer->buf, n2smbuf->data, transfer->size);
    ogs_pkbuf_free(n2smbuf);

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_paging(amf_ue_t *amf_ue)
{
    ogs_assert(amf_ue);
    return ngap_build_paging_to_tais(amf_ue, &amf_ue->nr_tai, 1, 0);
}

ogs_pkbuf_t *ngap_build_paging_to_tais(amf_ue_t *amf_ue, ogs_5gs_tai_t *tais, int num_of_tai, int paging_priority)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_Paging_t *Paging = NULL;

    NGAP_PagingIEs_t *ie = NULL;

    NGAP_UEPagingIdentity_t *UEPagingIdentity = NULL;
    NGAP_FiveG_S_TMSI_t *fiveG_S_TMSI = NULL;
    NGAP_AMFSetID_t *aMFSetID = NULL;
    NGAP_AMFPointer_t *aMFPointer = NULL;
    NGAP_FiveG_TMSI_t *fiveG_TMSI = NULL;
    NGAP_TAIListForPaging_t *TAIList = NULL;
    NGAP_TAIListForPagingItem_t *TAIItem = NULL;
    NGAP_TAI_t *tAI = NULL;
    int i;

    ogs_assert(amf_ue);
    ogs_assert(tais);
    ogs_assert(num_of_tai > 0);
    ogs_debug("Paging");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode = NGAP_ProcedureCode_id_Paging;
    initiatingMessage->criticality = NGAP_Criticality_ignore;
    initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_Paging;

    Paging = CALLOC(1, sizeof(*Paging));
    ogs_assert(Paging);
    initiatingMessage->value.choice.Paging = Paging;

    Paging->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_Paging);
    ogs_assert(Paging->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_PagingIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(Paging->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_UEPagingIdentity;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_PagingIEs__value_PR_UEPagingIdentity;

    UEPagingIdentity = CALLOC(1, sizeof(*UEPagingIdentity));
    ogs_assert(UEPagingIdentity);
    ie->value.choice.UEPagingIdentity = UEPagingIdentity;

    UEPagingIdentity->present = NGAP_UEPagingIdentity_PR_fiveG_S_TMSI;
    UEPagingIdentity->choice.fiveG_S_TMSI = fiveG_S_TMSI =
        CALLOC(1, sizeof(NGAP_FiveG_S_TMSI_t));
    ogs_assert(fiveG_S_TMSI);

    aMFSetID = &fiveG_S_TMSI->aMFSetID;
    aMFPointer = &fiveG_S_TMSI->aMFPointer;
    fiveG_TMSI = &fiveG_S_TMSI->fiveG_TMSI;

    ogs_ngap_uint16_to_AMFSetID(
            ogs_amf_set_id(&amf_ue->current.guti.amf_id), aMFSetID);
    ogs_ngap_uint8_to_AMFPointer(
            ogs_amf_pointer(&amf_ue->current.guti.amf_id), aMFPointer);
    ogs_asn_uint32_to_OCTET_STRING(amf_ue->current.guti.m_tmsi, fiveG_TMSI);

    if (AMF_UE_HAS_DRX(amf_ue)) {
        ie = CALLOC(1, sizeof(NGAP_PagingIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(Paging->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_PagingDRX;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_PagingIEs__value_PR_PagingDRX;
        ie->value.choice.PagingDRX = paging_drx(amf_ue->drx.value);
    }

    ie = CALLOC(1, sizeof(NGAP_PagingIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(Paging->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_TAIListForPaging;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_PagingIEs__value_PR_TAIListForPaging;

    TAIList = CALLOC(1, sizeof(*TAIList));
    ogs_assert(TAIList);
    ie->value.choice.TAIListForPaging = TAIList;

    /* at most maxnoofTAIforPaging TAIs (TS 38.413 V19.4.0 cl. 9.2.4.1), the first ones of the registration area */
    for (i = 0; i < num_of_tai && i < NGAP_maxnoofTAIforPaging; i++) {
        TAIItem = CALLOC(1, sizeof(NGAP_TAIListForPagingItem_t));
        ogs_assert(TAIItem);
        ASN_SEQUENCE_ADD(&TAIList->list, TAIItem);

        tAI = CALLOC(1, sizeof(*tAI));
        ogs_assert(tAI);
        TAIItem->tAI = tAI;
        ogs_ngap_5gs_tai_to_ASN(&tais[i], tAI);
    }

    /* the Paging Priority IE, level 1 to 8 (TS 38.413 V19.4.0 cl. 9.3.1.78), when the AMF gives one */
    if (paging_priority >= 1 && paging_priority <= 8) {
        ie = CALLOC(1, sizeof(NGAP_PagingIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(Paging->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_PagingPriority;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_PagingIEs__value_PR_PagingPriority;
        ie->value.choice.PagingPriority = CALLOC(1, sizeof(*ie->value.choice.PagingPriority));
        ogs_assert(ie->value.choice.PagingPriority);
        *ie->value.choice.PagingPriority = NGAP_PagingPriority_priolevel1 + (paging_priority - 1);
    }

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_downlink_ran_configuration_transfer(
    NGAP_SONConfigurationTransfer_t *transfer)
{
    int rv;

    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_DownlinkRANConfigurationTransfer_t
        *DownlinkRANConfigurationTransfer = NULL;

    NGAP_DownlinkRANConfigurationTransferIEs_t *ie = NULL;
    NGAP_SONConfigurationTransfer_t *SONConfigurationTransfer = NULL;

    ogs_assert(transfer);
    ogs_debug("DownlinkRANConfigurationTransfer");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));
    ogs_assert(pdu.choice.initiatingMessage);

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode =
        NGAP_ProcedureCode_id_DownlinkRANConfigurationTransfer;
    initiatingMessage->criticality = NGAP_Criticality_ignore;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_DownlinkRANConfigurationTransfer;

    DownlinkRANConfigurationTransfer = CALLOC(1, sizeof(*DownlinkRANConfigurationTransfer));
    ogs_assert(DownlinkRANConfigurationTransfer);
    initiatingMessage->value.choice.DownlinkRANConfigurationTransfer = DownlinkRANConfigurationTransfer;

    DownlinkRANConfigurationTransfer->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_DownlinkRANConfigurationTransfer);
    ogs_assert(DownlinkRANConfigurationTransfer->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_DownlinkRANConfigurationTransferIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(DownlinkRANConfigurationTransfer->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_SONConfigurationTransferDL;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_DownlinkRANConfigurationTransferIEs__value_PR_SONConfigurationTransfer;

    SONConfigurationTransfer = CALLOC(1, sizeof(*SONConfigurationTransfer));
    ogs_assert(SONConfigurationTransfer);
    ie->value.choice.SONConfigurationTransfer = SONConfigurationTransfer;

    rv = ogs_asn_copy_ie(&asn_DEF_NGAP_SONConfigurationTransfer,
            transfer, SONConfigurationTransfer);
    if (rv != OGS_OK) {
        ogs_error("ogs_asn_copy_ie() failed");
        ogs_asn_free(&asn_DEF_NGAP_NGAP_PDU, &pdu);
        return NULL;
    }

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_path_switch_ack(amf_ue_t *amf_ue)
{
    int i;

    ran_ue_t *ran_ue = NULL;
    amf_sess_t *sess = NULL;

    NGAP_NGAP_PDU_t pdu;
    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_PathSwitchRequestAcknowledge_t *PathSwitchRequestAcknowledge = NULL;

    NGAP_PathSwitchRequestAcknowledgeIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_SecurityContext_t *SecurityContext = NULL;
    NGAP_UESecurityCapabilities_t *UESecurityCapabilities = NULL;
    NGAP_PDUSessionResourceSwitchedList_t *PDUSessionResourceSwitchedList;
    NGAP_AllowedNSSAI_t *AllowedNSSAI = NULL;
    NGAP_CoreNetworkAssistanceInformationForInactive_t
        *CoreNetworkAssistanceInformationForInactive = NULL;
    bool send_ue_security_capability = false;

    ogs_assert(amf_ue);
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ogs_assert(ran_ue);

    ogs_debug("PathSwitchAcknowledge");

    send_ue_security_capability =
        amf_ue->send_ue_security_capability_in_path_switch_ack;
    amf_ue->send_ue_security_capability_in_path_switch_ack = false;

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome = CALLOC(1, sizeof(NGAP_SuccessfulOutcome_t));

    successfulOutcome = pdu.choice.successfulOutcome;
    successfulOutcome->procedureCode = NGAP_ProcedureCode_id_PathSwitchRequest;
    successfulOutcome->criticality = NGAP_Criticality_reject;
    successfulOutcome->value.present =
        NGAP_SuccessfulOutcome__value_PR_PathSwitchRequestAcknowledge;

    PathSwitchRequestAcknowledge = CALLOC(1, sizeof(*PathSwitchRequestAcknowledge));
    ogs_assert(PathSwitchRequestAcknowledge);
    successfulOutcome->value.choice.PathSwitchRequestAcknowledge = PathSwitchRequestAcknowledge;

    PathSwitchRequestAcknowledge->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_PathSwitchRequestAcknowledge);
    ogs_assert(PathSwitchRequestAcknowledge->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_PathSwitchRequestAcknowledgeIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PathSwitchRequestAcknowledge->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present =
        NGAP_PathSwitchRequestAcknowledgeIEs__value_PR_AMF_UE_NGAP_ID;

    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_PathSwitchRequestAcknowledgeIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PathSwitchRequestAcknowledge->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present =
        NGAP_PathSwitchRequestAcknowledgeIEs__value_PR_RAN_UE_NGAP_ID;

    RAN_UE_NGAP_ID = CALLOC(1, sizeof(*RAN_UE_NGAP_ID));
    ogs_assert(RAN_UE_NGAP_ID);
    ie->value.choice.RAN_UE_NGAP_ID = RAN_UE_NGAP_ID;

    /* The stored UE security capabilities go to the NG-RAN node when those it sent are not the same.
     * Basis: 3GPP TS 33.501 V19.7.0, clause 6.7.3.1. */
    if (send_ue_security_capability) {
        ie = CALLOC(1, sizeof(NGAP_PathSwitchRequestAcknowledgeIEs_t));
        ASN_SEQUENCE_ADD(PathSwitchRequestAcknowledge->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_UESecurityCapabilities;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present =
            NGAP_PathSwitchRequestAcknowledgeIEs__value_PR_UESecurityCapabilities;

        UESecurityCapabilities = CALLOC(1, sizeof(*UESecurityCapabilities));
        ogs_assert(UESecurityCapabilities);
        ie->value.choice.UESecurityCapabilities = UESecurityCapabilities;

        UESecurityCapabilities->nRencryptionAlgorithms.size = 2;
        UESecurityCapabilities->nRencryptionAlgorithms.buf =
            CALLOC(UESecurityCapabilities->
                        nRencryptionAlgorithms.size, sizeof(uint8_t));
        UESecurityCapabilities->nRencryptionAlgorithms.bits_unused = 0;
        UESecurityCapabilities->nRencryptionAlgorithms.buf[0] =
            (amf_ue->ue_security_capability.nr_ea << 1);

        UESecurityCapabilities->nRintegrityProtectionAlgorithms.size = 2;
        UESecurityCapabilities->nRintegrityProtectionAlgorithms.buf =
            CALLOC(UESecurityCapabilities->
                        nRintegrityProtectionAlgorithms.size, sizeof(uint8_t));
        UESecurityCapabilities->nRintegrityProtectionAlgorithms.bits_unused = 0;
        UESecurityCapabilities->nRintegrityProtectionAlgorithms.buf[0] =
            (amf_ue->ue_security_capability.nr_ia << 1);

        UESecurityCapabilities->eUTRAencryptionAlgorithms.size = 2;
        UESecurityCapabilities->eUTRAencryptionAlgorithms.buf =
            CALLOC(UESecurityCapabilities->
                        eUTRAencryptionAlgorithms.size, sizeof(uint8_t));
        UESecurityCapabilities->eUTRAencryptionAlgorithms.bits_unused = 0;
        UESecurityCapabilities->eUTRAencryptionAlgorithms.buf[0] =
            (amf_ue->ue_security_capability.eutra_ea << 1);

        UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.size = 2;
        UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.buf =
            CALLOC(UESecurityCapabilities->
                    eUTRAintegrityProtectionAlgorithms.size, sizeof(uint8_t));
        UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.bits_unused = 0;
        UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.buf[0] =
            (amf_ue->ue_security_capability.eutra_ia << 1);
    }

    ie = CALLOC(1, sizeof(NGAP_PathSwitchRequestAcknowledgeIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PathSwitchRequestAcknowledge->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_SecurityContext;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_PathSwitchRequestAcknowledgeIEs__value_PR_SecurityContext;

    SecurityContext = CALLOC(1, sizeof(*SecurityContext));
    ogs_assert(SecurityContext);
    ie->value.choice.SecurityContext = SecurityContext;

    ie = CALLOC(1, sizeof(NGAP_PathSwitchRequestAcknowledgeIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PathSwitchRequestAcknowledge->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceSwitchedList;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_PathSwitchRequestAcknowledgeIEs__value_PR_PDUSessionResourceSwitchedList;

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    asn_uint642INTEGER(AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    *RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    SecurityContext->nextHopChainingCount = amf_ue->nhcc;
    SecurityContext->nextHopNH.size = OGS_SHA256_DIGEST_SIZE;
    SecurityContext->nextHopNH.buf =
        CALLOC(SecurityContext->nextHopNH.size, sizeof(uint8_t));
    SecurityContext->nextHopNH.bits_unused = 0;
    memcpy(SecurityContext->nextHopNH.buf,
            amf_ue->nh, SecurityContext->nextHopNH.size);

    PDUSessionResourceSwitchedList = CALLOC(1, sizeof(*PDUSessionResourceSwitchedList));
    ogs_assert(PDUSessionResourceSwitchedList);
    ie->value.choice.PDUSessionResourceSwitchedList = PDUSessionResourceSwitchedList;

    /* The dummy PDU session information of an MBSR without PDU sessions, which the NG-RAN node ignores.
     * Basis: 3GPP TS 23.501 V19.9.0, clause 5.35A.3.4. */
    if (amf_ue->handover.dummy_path_switch) {
        NGAP_PDUSessionResourceSwitchedItem_t *DummyItem = NULL;
        NGAP_PathSwitchRequestAcknowledgeTransfer_t DummyTransfer;
        ogs_pkbuf_t *dummy = NULL;

        memset(&DummyTransfer, 0, sizeof(DummyTransfer));
        dummy = ogs_asn_encode(&asn_DEF_NGAP_PathSwitchRequestAcknowledgeTransfer, &DummyTransfer);
        ogs_assert(dummy);

        DummyItem = CALLOC(1, sizeof(NGAP_PDUSessionResourceSwitchedItem_t));
        ogs_assert(DummyItem);
        ASN_SEQUENCE_ADD(&PDUSessionResourceSwitchedList->list, DummyItem);
        DummyItem->pDUSessionID = OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED;
        ogs_asn_buffer_to_OCTET_STRING(dummy->data, dummy->len, &DummyItem->pathSwitchRequestAcknowledgeTransfer);
        ogs_pkbuf_free(dummy);
    }

    ogs_list_for_each(&amf_ue->sess_list, sess) {
        OCTET_STRING_t *transfer = NULL;
        NGAP_PDUSessionResourceSwitchedItem_t *PDUSessionItem = NULL;

        if (!sess->transfer.path_switch_request_ack) continue;

        if (!PDUSessionResourceSwitchedList) {
            ie = CALLOC(1, sizeof(NGAP_PathSwitchRequestAcknowledgeIEs_t));
            ogs_assert(ie);
            ASN_SEQUENCE_ADD(PathSwitchRequestAcknowledge->protocolIEs, ie);

            ie->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceSwitchedList;
            ie->criticality = NGAP_Criticality_ignore;
            ie->value.present = NGAP_PathSwitchRequestAcknowledgeIEs__value_PR_PDUSessionResourceSwitchedList;

            PDUSessionResourceSwitchedList = CALLOC(1, sizeof(*PDUSessionResourceSwitchedList));
            ogs_assert(PDUSessionResourceSwitchedList);
            ie->value.choice.PDUSessionResourceSwitchedList = PDUSessionResourceSwitchedList;
        }

        PDUSessionItem =
            CALLOC(1, sizeof(NGAP_PDUSessionResourceSwitchedItem_t));
        ASN_SEQUENCE_ADD(&PDUSessionResourceSwitchedList->list, PDUSessionItem);

        PDUSessionItem->pDUSessionID = sess->psi;

        transfer = &PDUSessionItem->pathSwitchRequestAcknowledgeTransfer;
        transfer->size = sess->transfer.path_switch_request_ack->len;
        transfer->buf = CALLOC(transfer->size, sizeof(uint8_t));
        memcpy(transfer->buf, sess->transfer.path_switch_request_ack->data,
                transfer->size);
    }

    ie = CALLOC(1, sizeof(NGAP_PathSwitchRequestAcknowledgeIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(PathSwitchRequestAcknowledge->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AllowedNSSAI;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_PathSwitchRequestAcknowledgeIEs__value_PR_AllowedNSSAI;

    AllowedNSSAI = CALLOC(1, sizeof(*AllowedNSSAI));
    ogs_assert(AllowedNSSAI);
    ie->value.choice.AllowedNSSAI = AllowedNSSAI;

    ogs_assert(amf_ue->allowed_nssai.num_of_s_nssai);
    for (i = 0; i < amf_ue->allowed_nssai.num_of_s_nssai; i++) {
        NGAP_AllowedNSSAI_Item_t *NGAP_AllowedNSSAI_Item = NULL;
        NGAP_S_NSSAI_t *s_NSSAI = NULL;
        NGAP_SST_t *sST = NULL;

        NGAP_AllowedNSSAI_Item = (NGAP_AllowedNSSAI_Item_t *)
                CALLOC(1, sizeof(NGAP_AllowedNSSAI_Item_t));
        s_NSSAI = CALLOC(1, sizeof(*s_NSSAI));
        ogs_assert(s_NSSAI);
        NGAP_AllowedNSSAI_Item->s_NSSAI = s_NSSAI;
        sST = &s_NSSAI->sST;

        ogs_asn_uint8_to_OCTET_STRING(
            amf_ue->allowed_nssai.s_nssai[i].sst, sST);
        if (amf_ue->allowed_nssai.s_nssai[i].sd.v !=
                OGS_S_NSSAI_NO_SD_VALUE) {
            s_NSSAI->sD = CALLOC(1, sizeof(NGAP_SD_t));
            ogs_asn_uint24_to_OCTET_STRING(
                amf_ue->allowed_nssai.s_nssai[i].sd, s_NSSAI->sD);
        }

        ASN_SEQUENCE_ADD(&AllowedNSSAI->list, NGAP_AllowedNSSAI_Item);
    }

    /* TS 23.501 V19.9.0 clause 5.3.3.2.5: also given on handover */
    CoreNetworkAssistanceInformationForInactive =
        cn_assist_info_for_inactive(ran_ue, amf_ue);
    if (CoreNetworkAssistanceInformationForInactive) {
        ie = CALLOC(1, sizeof(NGAP_PathSwitchRequestAcknowledgeIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(PathSwitchRequestAcknowledge->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_CoreNetworkAssistanceInformationForInactive;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_PathSwitchRequestAcknowledgeIEs__value_PR_CoreNetworkAssistanceInformationForInactive;
        ie->value.choice.CoreNetworkAssistanceInformationForInactive =
            CoreNetworkAssistanceInformationForInactive;
    }

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_handover_request(ran_ue_t *target_ue)
{
    int i;

    amf_ue_t *amf_ue = NULL;
    amf_sess_t *sess = NULL;

    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_HandoverRequest_t *HandoverRequest = NULL;

    NGAP_HandoverRequestIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_HandoverType_t *HandoverType = NULL;
    NGAP_Cause_t *Cause = NULL;
    NGAP_UEAggregateMaximumBitRate_t *UEAggregateMaximumBitRate = NULL;
    NGAP_UESecurityCapabilities_t *UESecurityCapabilities = NULL;
    NGAP_SecurityContext_t *SecurityContext = NULL;
    NGAP_PDUSessionResourceSetupListHOReq_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceSetupItemHOReq_t *PDUSessionItem = NULL;
    NGAP_AllowedNSSAI_t *AllowedNSSAI = NULL;
    NGAP_MaskedIMEISV_t *MaskedIMEISV = NULL;
    NGAP_SourceToTarget_TransparentContainer_t
        *SourceToTarget_TransparentContainer = NULL;
    NGAP_GUAMI_t *GUAMI = NULL;
    NGAP_CoreNetworkAssistanceInformationForInactive_t
        *CoreNetworkAssistanceInformationForInactive = NULL;

    ogs_assert(target_ue);
    amf_ue = amf_ue_find_by_id(target_ue->amf_ue_id);
    ogs_assert(amf_ue);

    ogs_debug("HandoverRequest");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode =
        NGAP_ProcedureCode_id_HandoverResourceAllocation;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_HandoverRequest;

    HandoverRequest = CALLOC(1, sizeof(*HandoverRequest));
    ogs_assert(HandoverRequest);
    initiatingMessage->value.choice.HandoverRequest = HandoverRequest;

    HandoverRequest->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_HandoverRequest);
    ogs_assert(HandoverRequest->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverRequestIEs__value_PR_AMF_UE_NGAP_ID;

    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)target_ue->ran_ue_ngap_id,
            (long long)target_ue->amf_ue_ngap_id);

    asn_uint642INTEGER(AMF_UE_NGAP_ID, target_ue->amf_ue_ngap_id);

    ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_HandoverType;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverRequestIEs__value_PR_HandoverType;

    HandoverType = CALLOC(1, sizeof(*HandoverType));
    ogs_assert(HandoverType);
    ie->value.choice.HandoverType = HandoverType;

    ogs_debug("    HandoverType[%d]", (int)amf_ue->handover.type);

    *HandoverType = amf_ue->handover.type;;

    ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_Cause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_HandoverRequestIEs__value_PR_Cause;

    Cause = CALLOC(1, sizeof(*Cause));
    ogs_assert(Cause);
    ie->value.choice.Cause = Cause;

    Cause->present = amf_ue->handover.group;
    Cause->choice.radioNetwork = amf_ue->handover.cause;
    ogs_debug("    Group[%d] Cause[%d]",
            Cause->present, (int)Cause->choice.radioNetwork);

    if (HANDOVER_REQUEST_TRANSFER_NEEDED(amf_ue) == true &&
        amf_ue->ue_ambr.downlink && amf_ue->ue_ambr.uplink) {

        ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_UEAggregateMaximumBitRate;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present =
            NGAP_HandoverRequestIEs__value_PR_UEAggregateMaximumBitRate;

        UEAggregateMaximumBitRate = CALLOC(1, sizeof(*UEAggregateMaximumBitRate));
        ogs_assert(UEAggregateMaximumBitRate);
        ie->value.choice.UEAggregateMaximumBitRate = UEAggregateMaximumBitRate;

        asn_uint642INTEGER(
                &UEAggregateMaximumBitRate->uEAggregateMaximumBitRateUL,
                amf_ue->ue_ambr.uplink);
        asn_uint642INTEGER(
                &UEAggregateMaximumBitRate->uEAggregateMaximumBitRateDL,
                amf_ue->ue_ambr.downlink);

        target_ue->ue_ambr_sent = true;
    }

    /* TS 23.501 V19.9.0 clause 5.3.3.2.5: also given on handover */
    CoreNetworkAssistanceInformationForInactive =
        cn_assist_info_for_inactive(target_ue, amf_ue);
    if (CoreNetworkAssistanceInformationForInactive) {
        ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_CoreNetworkAssistanceInformationForInactive;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_HandoverRequestIEs__value_PR_CoreNetworkAssistanceInformationForInactive;
        ie->value.choice.CoreNetworkAssistanceInformationForInactive =
            CoreNetworkAssistanceInformationForInactive;
    }

    ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_UESecurityCapabilities;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_HandoverRequestIEs__value_PR_UESecurityCapabilities;

    UESecurityCapabilities = CALLOC(1, sizeof(*UESecurityCapabilities));
    ogs_assert(UESecurityCapabilities);
    ie->value.choice.UESecurityCapabilities = UESecurityCapabilities;

    UESecurityCapabilities->nRencryptionAlgorithms.size = 2;
    UESecurityCapabilities->nRencryptionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    nRencryptionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->nRencryptionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->nRencryptionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.nr_ea << 1);

    UESecurityCapabilities->nRintegrityProtectionAlgorithms.size = 2;
    UESecurityCapabilities->nRintegrityProtectionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    nRintegrityProtectionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->nRintegrityProtectionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->nRintegrityProtectionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.nr_ia << 1);

    UESecurityCapabilities->eUTRAencryptionAlgorithms.size = 2;
    UESecurityCapabilities->eUTRAencryptionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    eUTRAencryptionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->eUTRAencryptionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->eUTRAencryptionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.eutra_ea << 1);

    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.size = 2;
    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.buf =
        CALLOC(UESecurityCapabilities->
                    eUTRAintegrityProtectionAlgorithms.size, sizeof(uint8_t));
    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.bits_unused = 0;
    UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms.buf[0] =
        (amf_ue->ue_security_capability.eutra_ia << 1);

    ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_SecurityContext;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverRequestIEs__value_PR_SecurityContext;

    SecurityContext = CALLOC(1, sizeof(*SecurityContext));
    ogs_assert(SecurityContext);
    ie->value.choice.SecurityContext = SecurityContext;

    SecurityContext->nextHopChainingCount = amf_ue->nhcc;
    SecurityContext->nextHopNH.size = OGS_SHA256_DIGEST_SIZE;
    SecurityContext->nextHopNH.buf =
        CALLOC(SecurityContext->nextHopNH.size, sizeof(uint8_t));
    SecurityContext->nextHopNH.bits_unused = 0;
    memcpy(SecurityContext->nextHopNH.buf,
            amf_ue->nh, SecurityContext->nextHopNH.size);

    ogs_list_for_each(&amf_ue->sess_list, sess) {
        OCTET_STRING_t *transfer = NULL;
        NGAP_S_NSSAI_t *s_NSSAI = NULL;
        NGAP_SST_t *sST = NULL;

        if (!sess->transfer.handover_request) continue;

        if (!PDUSessionList) {
            ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
            ogs_assert(ie);
            ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

            ie->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceSetupListHOReq;
            ie->criticality = NGAP_Criticality_reject;
            ie->value.present = NGAP_HandoverRequestIEs__value_PR_PDUSessionResourceSetupListHOReq;

            PDUSessionList = CALLOC(1, sizeof(*PDUSessionList));
            ogs_assert(PDUSessionList);
            ie->value.choice.PDUSessionResourceSetupListHOReq = PDUSessionList;
        }

        PDUSessionItem = CALLOC(1,
                sizeof(struct NGAP_PDUSessionResourceSetupItemHOReq));
        ogs_assert(PDUSessionItem);
        ASN_SEQUENCE_ADD(&PDUSessionList->list, PDUSessionItem);

        PDUSessionItem->pDUSessionID = sess->psi;

        s_NSSAI = CALLOC(1, sizeof(*s_NSSAI));
        ogs_assert(s_NSSAI);
        PDUSessionItem->s_NSSAI = s_NSSAI;
        sST = &s_NSSAI->sST;

        ogs_asn_uint8_to_OCTET_STRING(sess->s_nssai.sst, sST);
        if (sess->s_nssai.sd.v != OGS_S_NSSAI_NO_SD_VALUE) {
            s_NSSAI->sD = CALLOC(1, sizeof(NGAP_SD_t));
            ogs_asn_uint24_to_OCTET_STRING(sess->s_nssai.sd, s_NSSAI->sD);
        }

        transfer = &PDUSessionItem->handoverRequestTransfer;
        transfer->size = sess->transfer.handover_request->len;
        transfer->buf = CALLOC(transfer->size, sizeof(uint8_t));
        memcpy(transfer->buf,
                sess->transfer.handover_request->data, transfer->size);
    }

    /* The dummy PDU session of an MBSR without PDU sessions: the PDU session information that the HANDOVER REQUIRED
     * carried, which the target NG-RAN node is told to ignore (No PDU Session Indication, below).
     * Basis: 3GPP TS 23.501 V19.9.0, clause 5.35A.3.4. */
    if (amf_ue->handover.dummy_pdu_session && amf_ue->allowed_nssai.num_of_s_nssai) {
        OCTET_STRING_t *transfer = NULL;
        NGAP_S_NSSAI_t *s_NSSAI = NULL;

        ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceSetupListHOReq;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_HandoverRequestIEs__value_PR_PDUSessionResourceSetupListHOReq;

        PDUSessionList = CALLOC(1, sizeof(*PDUSessionList));
        ogs_assert(PDUSessionList);
        ie->value.choice.PDUSessionResourceSetupListHOReq = PDUSessionList;

        PDUSessionItem = CALLOC(1, sizeof(struct NGAP_PDUSessionResourceSetupItemHOReq));
        ogs_assert(PDUSessionItem);
        ASN_SEQUENCE_ADD(&PDUSessionList->list, PDUSessionItem);

        PDUSessionItem->pDUSessionID = amf_ue->handover.dummy_psi;

        s_NSSAI = CALLOC(1, sizeof(*s_NSSAI));
        ogs_assert(s_NSSAI);
        PDUSessionItem->s_NSSAI = s_NSSAI;
        ogs_asn_uint8_to_OCTET_STRING(amf_ue->allowed_nssai.s_nssai[0].sst, &s_NSSAI->sST);
        if (amf_ue->allowed_nssai.s_nssai[0].sd.v != OGS_S_NSSAI_NO_SD_VALUE) {
            s_NSSAI->sD = CALLOC(1, sizeof(NGAP_SD_t));
            ogs_asn_uint24_to_OCTET_STRING(amf_ue->allowed_nssai.s_nssai[0].sd, s_NSSAI->sD);
        }

        transfer = &PDUSessionItem->handoverRequestTransfer;
        ogs_asn_buffer_to_OCTET_STRING(amf_ue->handover.dummy_transfer.buf, amf_ue->handover.dummy_transfer.size,
                transfer);
    }

    ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AllowedNSSAI;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverRequestIEs__value_PR_AllowedNSSAI;

    AllowedNSSAI = CALLOC(1, sizeof(*AllowedNSSAI));
    ogs_assert(AllowedNSSAI);
    ie->value.choice.AllowedNSSAI = AllowedNSSAI;

    ogs_assert(amf_ue->allowed_nssai.num_of_s_nssai);
    for (i = 0; i < amf_ue->allowed_nssai.num_of_s_nssai; i++) {
        NGAP_AllowedNSSAI_Item_t *NGAP_AllowedNSSAI_Item = NULL;
        NGAP_S_NSSAI_t *s_NSSAI = NULL;
        NGAP_SST_t *sST = NULL;

        NGAP_AllowedNSSAI_Item = (NGAP_AllowedNSSAI_Item_t *)
                CALLOC(1, sizeof(NGAP_AllowedNSSAI_Item_t));
        s_NSSAI = CALLOC(1, sizeof(*s_NSSAI));
        ogs_assert(s_NSSAI);
        NGAP_AllowedNSSAI_Item->s_NSSAI = s_NSSAI;
        sST = &s_NSSAI->sST;

        ogs_asn_uint8_to_OCTET_STRING(
            amf_ue->allowed_nssai.s_nssai[i].sst, sST);
        if (amf_ue->allowed_nssai.s_nssai[i].sd.v !=
                OGS_S_NSSAI_NO_SD_VALUE) {
            s_NSSAI->sD = CALLOC(1, sizeof(NGAP_SD_t));
            ogs_asn_uint24_to_OCTET_STRING(
                amf_ue->allowed_nssai.s_nssai[i].sd, s_NSSAI->sD);
        }

        ASN_SEQUENCE_ADD(&AllowedNSSAI->list, NGAP_AllowedNSSAI_Item);
    }

    /* TS23.003 6.2.2 Composition of IMEISV
     *
     * The International Mobile station Equipment Identity and
     * Software Version Number (IMEISV) is composed.
     *
     * TAC(8 digits) - SNR(6 digits) - SVN(2 digits)
     * IMEISV(16 digits) ==> 8bytes
     */
    if (amf_ue->masked_imeisv_len == OGS_MAX_IMEISV_LEN) {
        ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MaskedIMEISV;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_HandoverRequestIEs__value_PR_MaskedIMEISV;

        MaskedIMEISV = CALLOC(1, sizeof(*MaskedIMEISV));
        ogs_assert(MaskedIMEISV);
        ie->value.choice.MaskedIMEISV = MaskedIMEISV;

        MaskedIMEISV->size = amf_ue->masked_imeisv_len;
        MaskedIMEISV->buf = CALLOC(MaskedIMEISV->size, sizeof(uint8_t));
        MaskedIMEISV->bits_unused = 0;
        memcpy(MaskedIMEISV->buf, amf_ue->masked_imeisv, MaskedIMEISV->size);
    }

    ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_SourceToTarget_TransparentContainer;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverRequestIEs__value_PR_SourceToTarget_TransparentContainer;

    SourceToTarget_TransparentContainer = CALLOC(1, sizeof(*SourceToTarget_TransparentContainer));
    ogs_assert(SourceToTarget_TransparentContainer);
    ie->value.choice.SourceToTarget_TransparentContainer = SourceToTarget_TransparentContainer;

    ogs_asn_buffer_to_OCTET_STRING(
            amf_ue->handover.container.buf, amf_ue->handover.container.size,
            SourceToTarget_TransparentContainer);

    ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_GUAMI;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverRequestIEs__value_PR_GUAMI;

    GUAMI = CALLOC(1, sizeof(*GUAMI));
    ogs_assert(GUAMI);
    ie->value.choice.GUAMI = GUAMI;

    ogs_assert(amf_ue->guami);
    ogs_asn_buffer_to_OCTET_STRING(&amf_ue->guami->plmn_id, OGS_PLMN_ID_LEN,
            &GUAMI->pLMNIdentity);
    ogs_ngap_uint8_to_AMFRegionID(ogs_amf_region_id(&amf_ue->guami->amf_id),
            &GUAMI->aMFRegionID);
    ogs_ngap_uint16_to_AMFSetID(ogs_amf_set_id(&amf_ue->guami->amf_id),
            &GUAMI->aMFSetID);
    ogs_ngap_uint8_to_AMFPointer(ogs_amf_pointer(&amf_ue->guami->amf_id),
            &GUAMI->aMFPointer);

    /* The handover is for a mobile IAB node that has no PDU session. Basis: 3GPP TS 38.413 V19.4.0, clause 8.4.2.2. */
    if (amf_ue->handover.dummy_pdu_session) {
        ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MobileIAB_Authorized;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_HandoverRequestIEs__value_PR_MobileIAB_Authorized;

        ie->value.choice.MobileIAB_Authorized = CALLOC(1, sizeof(NGAP_MobileIAB_Authorized_t));
        ogs_assert(ie->value.choice.MobileIAB_Authorized);
        *ie->value.choice.MobileIAB_Authorized = amf_ue_mbsr_authorization(amf_ue) == AMF_MBSR_AUTHORIZED ?
            NGAP_MobileIAB_Authorized_authorized : NGAP_MobileIAB_Authorized_not_authorized;

        ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_NoPDUSessionIndication;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_HandoverRequestIEs__value_PR_NoPDUSessionIndication;

        ie->value.choice.NoPDUSessionIndication = CALLOC(1, sizeof(NGAP_NoPDUSessionIndication_t));
        ogs_assert(ie->value.choice.NoPDUSessionIndication);
        *ie->value.choice.NoPDUSessionIndication = NGAP_NoPDUSessionIndication_true;
    }

    /* The target NG-RAN node allows a CAG cell only with the Allowed CAG list in the Mobility Restriction List.
     * Basis: 3GPP TS 38.413 V19.4.0, clause 8.4.2.2. */
    {
        NGAP_MobilityRestrictionList_t *list = amf_ue_build_mobility_restriction_list(amf_ue, ogs_time_now());

        if (list) {
            ie = CALLOC(1, sizeof(NGAP_HandoverRequestIEs_t));
            ogs_assert(ie);
            ASN_SEQUENCE_ADD(HandoverRequest->protocolIEs, ie);

            ie->id = NGAP_ProtocolIE_ID_id_MobilityRestrictionList;
            ie->criticality = NGAP_Criticality_ignore;
            ie->value.present = NGAP_HandoverRequestIEs__value_PR_MobilityRestrictionList;
            ie->value.choice.MobilityRestrictionList = list;
        }
    }

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_handover_preparation_failure(
    ran_ue_t *source_ue, NGAP_Cause_t *cause)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_UnsuccessfulOutcome_t *unsuccessfulOutcome = NULL;
    NGAP_HandoverPreparationFailure_t *HandoverPreparationFailure = NULL;

    NGAP_HandoverPreparationFailureIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_Cause_t *Cause = NULL;

    ogs_assert(source_ue);
    ogs_assert(cause);

    ogs_debug("HandoverPreparationFailure");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_unsuccessfulOutcome;
    pdu.choice.unsuccessfulOutcome =
        CALLOC(1, sizeof(NGAP_UnsuccessfulOutcome_t));

    unsuccessfulOutcome = pdu.choice.unsuccessfulOutcome;
    unsuccessfulOutcome->procedureCode =
        NGAP_ProcedureCode_id_HandoverPreparation;
    unsuccessfulOutcome->criticality = NGAP_Criticality_reject;
    unsuccessfulOutcome->value.present =
        NGAP_UnsuccessfulOutcome__value_PR_HandoverPreparationFailure;

    HandoverPreparationFailure = CALLOC(1, sizeof(*HandoverPreparationFailure));
    ogs_assert(HandoverPreparationFailure);
    unsuccessfulOutcome->value.choice.HandoverPreparationFailure = HandoverPreparationFailure;

    HandoverPreparationFailure->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_HandoverPreparationFailure);
    ogs_assert(HandoverPreparationFailure->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_HandoverPreparationFailureIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverPreparationFailure->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present =
        NGAP_HandoverPreparationFailureIEs__value_PR_AMF_UE_NGAP_ID;

    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_HandoverPreparationFailureIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverPreparationFailure->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present =
        NGAP_HandoverPreparationFailureIEs__value_PR_RAN_UE_NGAP_ID;

    RAN_UE_NGAP_ID = CALLOC(1, sizeof(*RAN_UE_NGAP_ID));
    ogs_assert(RAN_UE_NGAP_ID);
    ie->value.choice.RAN_UE_NGAP_ID = RAN_UE_NGAP_ID;

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)source_ue->ran_ue_ngap_id,
            (long long)source_ue->amf_ue_ngap_id);
    asn_uint642INTEGER(AMF_UE_NGAP_ID, source_ue->amf_ue_ngap_id);
    *RAN_UE_NGAP_ID = source_ue->ran_ue_ngap_id;

    ie = CALLOC(1, sizeof(NGAP_HandoverPreparationFailureIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverPreparationFailure->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_Cause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_HandoverPreparationFailureIEs__value_PR_Cause;

    Cause = CALLOC(1, sizeof(*Cause));
    ogs_assert(Cause);
    ie->value.choice.Cause = Cause;

    ogs_debug("    Group[%d] Cause[%d]",
            cause->present, (int)cause->choice.radioNetwork);
    Cause->present = cause->present;
    Cause->choice.radioNetwork = cause->choice.radioNetwork;

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_handover_command(ran_ue_t *source_ue)
{
    amf_ue_t *amf_ue = NULL;
    amf_sess_t *sess = NULL;

    NGAP_NGAP_PDU_t pdu;
    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_HandoverCommand_t *HandoverCommand = NULL;

    NGAP_HandoverCommandIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_HandoverType_t *HandoverType = NULL;
    NGAP_PDUSessionResourceHandoverList_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceHandoverItem_t *PDUSessionItem = NULL;
    NGAP_TargetToSource_TransparentContainer_t
        *TargetToSource_TransparentContainer = NULL;

    ogs_assert(source_ue);
    amf_ue = amf_ue_find_by_id(source_ue->amf_ue_id);
    ogs_assert(amf_ue);

    ogs_debug("HandoverCommand");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome = CALLOC(1, sizeof(NGAP_SuccessfulOutcome_t));

    successfulOutcome = pdu.choice.successfulOutcome;
    successfulOutcome->procedureCode =
        NGAP_ProcedureCode_id_HandoverPreparation;
    successfulOutcome->criticality = NGAP_Criticality_reject;
    successfulOutcome->value.present =
        NGAP_SuccessfulOutcome__value_PR_HandoverCommand;

    HandoverCommand = CALLOC(1, sizeof(*HandoverCommand));
    ogs_assert(HandoverCommand);
    successfulOutcome->value.choice.HandoverCommand = HandoverCommand;

    HandoverCommand->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_HandoverCommand);
    ogs_assert(HandoverCommand->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_HandoverCommandIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverCommand->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverCommandIEs__value_PR_AMF_UE_NGAP_ID;

    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_HandoverCommandIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverCommand->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverCommandIEs__value_PR_RAN_UE_NGAP_ID;

    RAN_UE_NGAP_ID = CALLOC(1, sizeof(*RAN_UE_NGAP_ID));
    ogs_assert(RAN_UE_NGAP_ID);
    ie->value.choice.RAN_UE_NGAP_ID = RAN_UE_NGAP_ID;

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)source_ue->ran_ue_ngap_id,
            (long long)source_ue->amf_ue_ngap_id);

    asn_uint642INTEGER(AMF_UE_NGAP_ID, source_ue->amf_ue_ngap_id);
    *RAN_UE_NGAP_ID = source_ue->ran_ue_ngap_id;

    ie = CALLOC(1, sizeof(NGAP_HandoverCommandIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverCommand->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_HandoverType;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverCommandIEs__value_PR_HandoverType;

    HandoverType = CALLOC(1, sizeof(*HandoverType));
    ogs_assert(HandoverType);
    ie->value.choice.HandoverType = HandoverType;

    ogs_debug("    HandoverType[%d]", (int)amf_ue->handover.type);

    *HandoverType = amf_ue->handover.type;;

    ogs_list_for_each(&amf_ue->sess_list, sess) {
        OCTET_STRING_t *transfer = NULL;

        if (!sess->transfer.handover_command) continue;

        if (!PDUSessionList) {
            ie = CALLOC(1, sizeof(NGAP_HandoverCommandIEs_t));
            ogs_assert(ie);
            ASN_SEQUENCE_ADD(HandoverCommand->protocolIEs, ie);

            ie->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceHandoverList;
            ie->criticality = NGAP_Criticality_ignore;
            ie->value.present = NGAP_HandoverCommandIEs__value_PR_PDUSessionResourceHandoverList;

            PDUSessionList = CALLOC(1, sizeof(*PDUSessionList));
            ogs_assert(PDUSessionList);
            ie->value.choice.PDUSessionResourceHandoverList = PDUSessionList;
        }

        PDUSessionItem = CALLOC(1, sizeof(*PDUSessionItem));
        ogs_assert(PDUSessionItem);
        ASN_SEQUENCE_ADD(&PDUSessionList->list, PDUSessionItem);

        PDUSessionItem->pDUSessionID = sess->psi;

        transfer = &PDUSessionItem->handoverCommandTransfer;
        transfer->size = sess->transfer.handover_command->len;
        transfer->buf = CALLOC(transfer->size, sizeof(uint8_t));
        memcpy(transfer->buf,
                sess->transfer.handover_command->data, transfer->size);
    }

    ie = CALLOC(1, sizeof(NGAP_HandoverCommandIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverCommand->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_TargetToSource_TransparentContainer;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverCommandIEs__value_PR_TargetToSource_TransparentContainer;

    TargetToSource_TransparentContainer = CALLOC(1, sizeof(*TargetToSource_TransparentContainer));
    ogs_assert(TargetToSource_TransparentContainer);
    ie->value.choice.TargetToSource_TransparentContainer = TargetToSource_TransparentContainer;

    ogs_asn_buffer_to_OCTET_STRING(
            amf_ue->handover.container.buf, amf_ue->handover.container.size,
            TargetToSource_TransparentContainer);

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_handover_cancel_ack(ran_ue_t *source_ue)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_HandoverCancelAcknowledge_t *HandoverCancelAcknowledge = NULL;

    NGAP_HandoverCancelAcknowledgeIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;

    ogs_assert(source_ue);

    ogs_debug("HandoverCancelAcknowledge");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome = CALLOC(1, sizeof(NGAP_SuccessfulOutcome_t));

    successfulOutcome = pdu.choice.successfulOutcome;
    successfulOutcome->procedureCode = NGAP_ProcedureCode_id_HandoverCancel;
    successfulOutcome->criticality = NGAP_Criticality_reject;
    successfulOutcome->value.present =
        NGAP_SuccessfulOutcome__value_PR_HandoverCancelAcknowledge;

    HandoverCancelAcknowledge = CALLOC(1, sizeof(*HandoverCancelAcknowledge));
    ogs_assert(HandoverCancelAcknowledge);
    successfulOutcome->value.choice.HandoverCancelAcknowledge = HandoverCancelAcknowledge;

    HandoverCancelAcknowledge->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_HandoverCancelAcknowledge);
    ogs_assert(HandoverCancelAcknowledge->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_HandoverCancelAcknowledgeIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverCancelAcknowledge->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present =
        NGAP_HandoverCancelAcknowledgeIEs__value_PR_AMF_UE_NGAP_ID;

    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_HandoverCancelAcknowledgeIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(HandoverCancelAcknowledge->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present =
        NGAP_HandoverCancelAcknowledgeIEs__value_PR_RAN_UE_NGAP_ID;

    RAN_UE_NGAP_ID = CALLOC(1, sizeof(*RAN_UE_NGAP_ID));
    ogs_assert(RAN_UE_NGAP_ID);
    ie->value.choice.RAN_UE_NGAP_ID = RAN_UE_NGAP_ID;

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)source_ue->ran_ue_ngap_id,
            (long long)source_ue->amf_ue_ngap_id);

    asn_uint642INTEGER(AMF_UE_NGAP_ID, source_ue->amf_ue_ngap_id);
    *RAN_UE_NGAP_ID = source_ue->ran_ue_ngap_id;

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_downlink_ran_status_transfer(
    ran_ue_t *target_ue,
    NGAP_RANStatusTransfer_TransparentContainer_t *transfer)
{
    int rv;

    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_DownlinkRANStatusTransfer_t *DownlinkRANStatusTransfer = NULL;

    NGAP_DownlinkRANStatusTransferIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_RANStatusTransfer_TransparentContainer_t
        *RANStatusTransfer_TransparentContainer = NULL;

    ogs_assert(target_ue);
    ogs_assert(transfer);

    ogs_debug("DownlinkRANStatusTransfer");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode =
        NGAP_ProcedureCode_id_DownlinkRANStatusTransfer;
    initiatingMessage->criticality = NGAP_Criticality_ignore;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_DownlinkRANStatusTransfer;

    DownlinkRANStatusTransfer = CALLOC(1, sizeof(*DownlinkRANStatusTransfer));
    ogs_assert(DownlinkRANStatusTransfer);
    initiatingMessage->value.choice.DownlinkRANStatusTransfer = DownlinkRANStatusTransfer;

    DownlinkRANStatusTransfer->protocolIEs =
        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_DownlinkRANStatusTransfer);
    ogs_assert(DownlinkRANStatusTransfer->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_DownlinkRANStatusTransferIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(DownlinkRANStatusTransfer->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_DownlinkRANStatusTransferIEs__value_PR_AMF_UE_NGAP_ID;

    AMF_UE_NGAP_ID = CALLOC(1, sizeof(*AMF_UE_NGAP_ID));
    ogs_assert(AMF_UE_NGAP_ID);
    ie->value.choice.AMF_UE_NGAP_ID = AMF_UE_NGAP_ID;

    ie = CALLOC(1, sizeof(NGAP_DownlinkRANStatusTransferIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(DownlinkRANStatusTransfer->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_DownlinkRANStatusTransferIEs__value_PR_RAN_UE_NGAP_ID;

    RAN_UE_NGAP_ID = CALLOC(1, sizeof(*RAN_UE_NGAP_ID));
    ogs_assert(RAN_UE_NGAP_ID);
    ie->value.choice.RAN_UE_NGAP_ID = RAN_UE_NGAP_ID;

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)target_ue->ran_ue_ngap_id,
            (long long)target_ue->amf_ue_ngap_id);

    asn_uint642INTEGER(AMF_UE_NGAP_ID, target_ue->amf_ue_ngap_id);
    *RAN_UE_NGAP_ID = target_ue->ran_ue_ngap_id;

    ie = CALLOC(1, sizeof(NGAP_DownlinkRANStatusTransferIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(DownlinkRANStatusTransfer->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_RANStatusTransfer_TransparentContainer;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_DownlinkRANStatusTransferIEs__value_PR_RANStatusTransfer_TransparentContainer;

    RANStatusTransfer_TransparentContainer = CALLOC(1, sizeof(*RANStatusTransfer_TransparentContainer));
    ogs_assert(RANStatusTransfer_TransparentContainer);
    ie->value.choice.RANStatusTransfer_TransparentContainer = RANStatusTransfer_TransparentContainer;

    rv = ogs_asn_copy_ie(
            &asn_DEF_NGAP_RANStatusTransfer_TransparentContainer,
            transfer, RANStatusTransfer_TransparentContainer);
    if (rv != OGS_OK) {
        ogs_error("ogs_asn_copy_ie() failed");
        ogs_asn_free(&asn_DEF_NGAP_NGAP_PDU, &pdu);
        return NULL;
    }

    return ogs_ngap_encode(&pdu);
}

/*
 * Fills the MBS Service Area IE \p mBS_ServiceArea of a Broadcast Session Setup or Modification Request from \p items, the
 * amf_mbs_area_item_t of a session with an mbsServiceAreaInfoList (NULL or empty for any other), and \p service_area. A session
 * with an mbsServiceAreaInfoList takes the "locationdependent" arm with one item for each Area Session ID and its MBS service
 * area, in the order received; any other takes "locationindependent" with the one MBS service area. The number of items is bounded:
 *
 * TS 38.413 V19.4.0 clause 9.4.7: “maxnoofMBSServiceAreaInformation INTEGER ::= 256”
 *
 * The items carry the Area Session IDs and their areas:
 *
 * TS 23.247 V19.3.0 clause 7.3.4: “which additionally includes the Area Session IDs and MBS service areas”
 */
static void mbs_service_area_arm_set(
        NGAP_MBS_ServiceArea_t *mBS_ServiceArea, const ogs_mbs_service_area_t *service_area, const ogs_list_t *items)
{
    ogs_assert(mBS_ServiceArea);

    if (items && !ogs_list_empty(items)) {
        NGAP_MBS_ServiceAreaInformationList_t *service_area_info_list =
                CALLOC(1, sizeof(NGAP_MBS_ServiceAreaInformationList_t));
        amf_mbs_area_item_t *item = NULL;

        ogs_assert(service_area_info_list);
        mBS_ServiceArea->present = NGAP_MBS_ServiceArea_PR_locationdependent;
        mBS_ServiceArea->choice.locationdependent = service_area_info_list;

        ogs_list_for_each(items, item) {
            NGAP_MBS_ServiceAreaInformationItem_t *service_area_info_item =
                    CALLOC(1, sizeof(NGAP_MBS_ServiceAreaInformationItem_t));

            ogs_assert(service_area_info_item);
            ASN_SEQUENCE_ADD(service_area_info_list, service_area_info_item);
            service_area_info_item->mBS_AreaSessionID = item->area_session_id;
            service_area_info_item->mBS_ServiceAreaInformation =
                CALLOC(1, sizeof(*service_area_info_item->mBS_ServiceAreaInformation));
            ogs_assert(service_area_info_item->mBS_ServiceAreaInformation);
            ogs_ngap_mbs_service_area_information_to_ASN(item->area, service_area_info_item->mBS_ServiceAreaInformation);
        }
    } else {
        NGAP_MBS_ServiceAreaInformation_t *mBS_ServiceAreaInformation =
                CALLOC(1, sizeof(NGAP_MBS_ServiceAreaInformation_t));

        ogs_assert(mBS_ServiceAreaInformation);
        mBS_ServiceArea->present = NGAP_MBS_ServiceArea_PR_locationindependent;
        mBS_ServiceArea->choice.locationindependent = mBS_ServiceAreaInformation;
        ogs_ngap_mbs_service_area_information_to_ASN(service_area, mBS_ServiceAreaInformation);
    }
}

ogs_pkbuf_t *ngap_build_broadcast_session_setup_request(amf_mbs_context_t *mbs_context, ogs_pkbuf_t *pkbuf)
{
    /*
    maxnoofMBSServiceAreaInformation - Maximum no. of MBS Service Area Information elements in the MBS
        Service Area Information Location Dependent List IE. Value is 256.
    */

    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_BroadcastSessionSetupRequest_t *BroadcastSessionSetupRequest = NULL;

    NGAP_BroadcastSessionSetupRequestIEs_t *ie = NULL;

    // MBS Session ID
    NGAP_MBS_SessionID_t *mBS_SessionID = NULL;

    // S-NSSAI
    NGAP_S_NSSAI_t *s_NSSAI = NULL;
    NGAP_SD_t *sD = NULL;

    // MBS Service Area
    NGAP_MBS_ServiceArea_t *mBS_ServiceArea = NULL;
    // MBS Service Area Information

    // MBS Session Setup Request Transfer
    OCTET_STRING_t *oCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer = NULL;

    ogs_assert(pkbuf);

    ogs_debug("BROADCAST SESSION SETUP REQUEST");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    // BROADCAST SESSION SETUP REQUEST
    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode = NGAP_ProcedureCode_id_BroadcastSessionSetup;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_BroadcastSessionSetupRequest;

    BroadcastSessionSetupRequest = CALLOC(1, sizeof(*BroadcastSessionSetupRequest));

    ogs_assert(BroadcastSessionSetupRequest);

    initiatingMessage->value.choice.BroadcastSessionSetupRequest = BroadcastSessionSetupRequest;

    BroadcastSessionSetupRequest->protocolIEs =

        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_BroadcastSessionSetupRequest);

    ogs_assert(BroadcastSessionSetupRequest->protocolIEs);

    // MBS Session ID - 9.3.1.206 (M)
    ie = CALLOC(1, sizeof(NGAP_BroadcastSessionSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(BroadcastSessionSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_BroadcastSessionSetupRequestIEs__value_PR_MBS_SessionID;

    mBS_SessionID = CALLOC(1, sizeof(*mBS_SessionID));

    ogs_assert(mBS_SessionID);

    ie->value.choice.MBS_SessionID = mBS_SessionID;

    ogs_ngap_mbs_session_id_to_ASN(&mbs_context->tmgi, mbs_context->nid, mBS_SessionID);

    // S-NSSAI - 9.3.1.24 (M)
    ie = CALLOC(1, sizeof(NGAP_BroadcastSessionSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(BroadcastSessionSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_S_NSSAI;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_BroadcastSessionSetupRequestIEs__value_PR_S_NSSAI;

    s_NSSAI = CALLOC(1, sizeof(*s_NSSAI));

    ogs_assert(s_NSSAI);

    ie->value.choice.S_NSSAI = s_NSSAI;

        // The S-NSSAI comes from the MB-SMF's own ContextCreate request, which
        // amf_namf_handle_mbs_broadcast_context_create() stores on mbs_context, not from a fixed value.
    ogs_asn_uint8_to_OCTET_STRING(mbs_context->s_nssai.sst, &s_NSSAI->sST);

    if (mbs_context->s_nssai.sd.v != OGS_S_NSSAI_NO_SD_VALUE) {
        sD = CALLOC(1, sizeof(NGAP_SD_t));
        ogs_assert(sD);
        s_NSSAI->sD = sD;

        ogs_asn_uint24_to_OCTET_STRING(mbs_context->s_nssai.sd, s_NSSAI->sD);
    }

    // MBS Service Area - 9.3.1.208 (M)
    ie = CALLOC(1, sizeof(NGAP_BroadcastSessionSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(BroadcastSessionSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MBS_ServiceArea;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_BroadcastSessionSetupRequestIEs__value_PR_MBS_ServiceArea;

    mBS_ServiceArea = CALLOC(1, sizeof(*mBS_ServiceArea));

    ogs_assert(mBS_ServiceArea);

    ie->value.choice.MBS_ServiceArea = mBS_ServiceArea;

    mbs_service_area_arm_set(mBS_ServiceArea, mbs_context->mbs_service_area,
            mbs_context->location_dependent ? &mbs_context->area_items : NULL);

    // MBS Session Setup Request Transfer - OCTET STRING (SIZE(3)) (M)
    ie = CALLOC(1, sizeof(NGAP_BroadcastSessionSetupRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(BroadcastSessionSetupRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MBSSessionSetupRequestTransfer;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_BroadcastSessionSetupRequestIEs__value_PR_OCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer_;

    oCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer = &ie->value.choice.OCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer_;
    oCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer->buf = CALLOC(pkbuf->len, sizeof(uint8_t));
    oCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer->size = pkbuf->len;

    memcpy(oCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer->buf, pkbuf->data, pkbuf->len);

    // Associated Session ID - 9.3.1.262 (O, ignore): only when the ContextCreate carried one
    if (mbs_context->associated_session_id) {
        ie = CALLOC(1, sizeof(NGAP_BroadcastSessionSetupRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(BroadcastSessionSetupRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_AssociatedSessionID;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_BroadcastSessionSetupRequestIEs__value_PR_AssociatedSessionID;

        ie->value.choice.AssociatedSessionID = CALLOC(1, sizeof(*ie->value.choice.AssociatedSessionID));
        ogs_assert(ie->value.choice.AssociatedSessionID);
        ogs_asn_buffer_to_OCTET_STRING(mbs_context->associated_session_id, mbs_context->associated_session_id_len,
                ie->value.choice.AssociatedSessionID);
    }

    return ogs_ngap_encode(&pdu);
}

/*
 * 3GPP TS 38.413 - BROADCAST SESSION RELEASE REQUEST
 *
 * Carries the MBS Session ID (M) of the context and a Cause (release due to 5GC generated reason), which is sent with
 * criticality ignore.
 */
ogs_pkbuf_t *ngap_build_broadcast_session_release_request(amf_mbs_context_t *mbs_context)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_BroadcastSessionReleaseRequest_t *BroadcastSessionReleaseRequest = NULL;

    NGAP_BroadcastSessionReleaseRequestIEs_t *ie = NULL;

    // MBS Session ID
    NGAP_MBS_SessionID_t *mBS_SessionID = NULL;

    // Cause
    NGAP_Cause_t *Cause = NULL;

    ogs_assert(mbs_context);

    ogs_debug("BROADCAST SESSION RELEASE REQUEST");

    memset(&pdu, 0, sizeof(NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode = NGAP_ProcedureCode_id_BroadcastSessionRelease;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_BroadcastSessionReleaseRequest;

    BroadcastSessionReleaseRequest = CALLOC(1, sizeof(*BroadcastSessionReleaseRequest));

    ogs_assert(BroadcastSessionReleaseRequest);

    initiatingMessage->value.choice.BroadcastSessionReleaseRequest = BroadcastSessionReleaseRequest;

    BroadcastSessionReleaseRequest->protocolIEs =

        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_BroadcastSessionReleaseRequest);

    ogs_assert(BroadcastSessionReleaseRequest->protocolIEs);

    // MBS Session ID - 9.3.1.206 (M)
    ie = CALLOC(1, sizeof(NGAP_BroadcastSessionReleaseRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(BroadcastSessionReleaseRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_BroadcastSessionReleaseRequestIEs__value_PR_MBS_SessionID;

    mBS_SessionID = CALLOC(1, sizeof(*mBS_SessionID));

    ogs_assert(mBS_SessionID);

    ie->value.choice.MBS_SessionID = mBS_SessionID;

    ogs_ngap_mbs_session_id_to_ASN(&mbs_context->tmgi, mbs_context->nid, mBS_SessionID);

        // Cause - 9.3.1.2 (M)
        // Cause is mandatory for this message (38413-h30.asn: BroadcastSessionReleaseRequestIEs, "PRESENCE
        // mandatory"); without it the PDU is malformed and a gNB rejects it ("Mandatory fields are missing",
        // "Couldn't unpack NGAP PDU"). This is a CN-initiated release rather than a radio-triggered one, hence
        // radioNetwork/release_due_to_5gc_generated_reason.
    ie = CALLOC(1, sizeof(NGAP_BroadcastSessionReleaseRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(BroadcastSessionReleaseRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_Cause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_BroadcastSessionReleaseRequestIEs__value_PR_Cause;

    Cause = CALLOC(1, sizeof(*Cause));

    ogs_assert(Cause);

    ie->value.choice.Cause = Cause;
    Cause->present = NGAP_Cause_PR_radioNetwork;
    Cause->choice.radioNetwork = NGAP_CauseRadioNetwork_release_due_to_5gc_generated_reason;

    return ogs_ngap_encode(&pdu);
}

/*
 * Namf_MBSBroadcast_ContextUpdate (TS 29.518 cl.5.6.2.3) sends this to the gNB(s) already associated with the session.
 * TS 38.413's own Request IEs: MBS-SessionID (M), MBS-ServiceArea (O), MBS Session Modification Request Transfer (O) --
 * unlike Setup, no S-NSSAI (fixed at Setup, not resent).
 *
 * has_service_area adds the MBS Service Area IE, built from the service area and the Area Session IDs stored in
 * mbs_context. pkbuf carries the (already re-packed) MBS Session Modification Request Transfer, or NULL if the
 * ContextUpdateReqData carried no n2MbsSmInfo to forward.
 */
static ogs_pkbuf_t *broadcast_session_modification_request(ogs_tmgi_t *tmgi, const char *nid, bool has_service_area,
        const ogs_mbs_service_area_t *area, const ogs_list_t *items, ogs_pkbuf_t *pkbuf)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_BroadcastSessionModificationRequest_t *BroadcastSessionModificationRequest = NULL;

    NGAP_BroadcastSessionModificationRequestIEs_t *ie = NULL;

    // MBS Session ID
    NGAP_MBS_SessionID_t *mBS_SessionID = NULL;

    // MBS Service Area
    NGAP_MBS_ServiceArea_t *mBS_ServiceArea = NULL;

    // MBS Session Modification Request Transfer
    OCTET_STRING_t *oCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer = NULL;

    ogs_assert(tmgi);

    ogs_debug("BROADCAST SESSION MODIFICATION REQUEST");

    memset(&pdu, 0, sizeof(NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode = NGAP_ProcedureCode_id_BroadcastSessionModification;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_BroadcastSessionModificationRequest;

    BroadcastSessionModificationRequest = CALLOC(1, sizeof(*BroadcastSessionModificationRequest));

    ogs_assert(BroadcastSessionModificationRequest);

    initiatingMessage->value.choice.BroadcastSessionModificationRequest = BroadcastSessionModificationRequest;

    BroadcastSessionModificationRequest->protocolIEs =

        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_BroadcastSessionModificationRequest);

    ogs_assert(BroadcastSessionModificationRequest->protocolIEs);

    // MBS Session ID - 9.3.1.206 (M)
    ie = CALLOC(1, sizeof(NGAP_BroadcastSessionModificationRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(BroadcastSessionModificationRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_BroadcastSessionModificationRequestIEs__value_PR_MBS_SessionID;

    mBS_SessionID = CALLOC(1, sizeof(*mBS_SessionID));

    ogs_assert(mBS_SessionID);

    ie->value.choice.MBS_SessionID = mBS_SessionID;

    ogs_ngap_mbs_session_id_to_ASN(tmgi, nid, mBS_SessionID);

    // MBS Service Area - 9.3.1.208 (O)
    if (has_service_area) {
        ie = CALLOC(1, sizeof(NGAP_BroadcastSessionModificationRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(BroadcastSessionModificationRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MBS_ServiceArea;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_BroadcastSessionModificationRequestIEs__value_PR_MBS_ServiceArea;

        mBS_ServiceArea = CALLOC(1, sizeof(*mBS_ServiceArea));

        ogs_assert(mBS_ServiceArea);

        ie->value.choice.MBS_ServiceArea = mBS_ServiceArea;

        mbs_service_area_arm_set(mBS_ServiceArea, area, items);
    }

    // MBS Session Modification Request Transfer - OCTET STRING (O)
    if (pkbuf) {
        ie = CALLOC(1, sizeof(NGAP_BroadcastSessionModificationRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(BroadcastSessionModificationRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MBSSessionModificationRequestTransfer;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present =
            NGAP_BroadcastSessionModificationRequestIEs__value_PR_OCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer_;

        oCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer = &ie->value.choice.OCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer_;
        oCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer->buf = CALLOC(pkbuf->len, sizeof(uint8_t));
        oCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer->size = pkbuf->len;

        memcpy(oCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer->buf, pkbuf->data, pkbuf->len);
    }

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_broadcast_session_modification_request(
        amf_mbs_context_t *mbs_context, bool has_service_area, ogs_pkbuf_t *pkbuf)
{
    ogs_assert(mbs_context);

    return broadcast_session_modification_request(&mbs_context->tmgi, mbs_context->nid, has_service_area,
            mbs_context->mbs_service_area, mbs_context->location_dependent ? &mbs_context->area_items : NULL, pkbuf);
}

/*
 * A Broadcast Session Modification Request for a session of a location dependent service whose MBS Service Area IE has the
 * \p items of several contexts: the Area Session IDs and MBS service areas that the NG-RAN node serves for the session
 * \p tmgi and \p nid. \p pkbuf is the MBS Session Modification Request Transfer, NULL for none.
 */
ogs_pkbuf_t *ngap_build_broadcast_session_areas_modification_request(
        ogs_tmgi_t *tmgi, const char *nid, const ogs_list_t *items, ogs_pkbuf_t *pkbuf)
{
    ogs_assert(items);

    return broadcast_session_modification_request(tmgi, nid, true, NULL, items, pkbuf);
}

/*
 * Namf_MBSCommunication_N2MessageTransfer relays (TS 29.518 cl.5.7.2.2, ngapIeType MBS_SES_ACT_REQ): the
 * caller (MB-SMF) has already ASN.1-encoded MulticastSessionActivationRequestTransfer's own content into
 * \p pkbuf (an opaque octet string to this function); this only wraps it into a complete top-level NGAP
 * PDU with the MBS Session ID, mirroring ngap_build_broadcast_session_modification_request()'s own
 * OCTET-STRING-embedding pattern. TS 38.413's own IE list (MulticastSessionActivationRequestIEs):
 * MBS-SessionID (M), MulticastSessionActivationRequestTransfer (M).
 */
ogs_pkbuf_t *ngap_build_multicast_session_activation_request(
        ogs_tmgi_t *tmgi, const char *nid, ogs_pkbuf_t *pkbuf)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_MulticastSessionActivationRequest_t *MulticastSessionActivationRequest = NULL;

    NGAP_MulticastSessionActivationRequestIEs_t *ie = NULL;

    NGAP_MBS_SessionID_t *mBS_SessionID = NULL;
    OCTET_STRING_t *oCTET_STRING_CONTAINING_MulticastSessionActivationRequestTransfer = NULL;

    ogs_assert(tmgi);
    ogs_assert(pkbuf);

    ogs_debug("MULTICAST SESSION ACTIVATION REQUEST");

    memset(&pdu, 0, sizeof(NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode = NGAP_ProcedureCode_id_MulticastSessionActivation;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_MulticastSessionActivationRequest;

    MulticastSessionActivationRequest = CALLOC(1, sizeof(*MulticastSessionActivationRequest));

    ogs_assert(MulticastSessionActivationRequest);

    initiatingMessage->value.choice.MulticastSessionActivationRequest = MulticastSessionActivationRequest;

    MulticastSessionActivationRequest->protocolIEs =

        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_MulticastSessionActivationRequest);

    ogs_assert(MulticastSessionActivationRequest->protocolIEs);

    // MBS Session ID (M)
    ie = CALLOC(1, sizeof(NGAP_MulticastSessionActivationRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(MulticastSessionActivationRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_MulticastSessionActivationRequestIEs__value_PR_MBS_SessionID;

    mBS_SessionID = CALLOC(1, sizeof(*mBS_SessionID));

    ogs_assert(mBS_SessionID);

    ie->value.choice.MBS_SessionID = mBS_SessionID;
    ogs_ngap_mbs_session_id_to_ASN(tmgi, nid, mBS_SessionID);

    // Multicast Session Activation Request Transfer (M)
    ie = CALLOC(1, sizeof(NGAP_MulticastSessionActivationRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(MulticastSessionActivationRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MulticastSessionActivationRequestTransfer;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_MulticastSessionActivationRequestIEs__value_PR_OCTET_STRING_CONTAINING_MulticastSessionActivationRequestTransfer_;

    oCTET_STRING_CONTAINING_MulticastSessionActivationRequestTransfer = &ie->value.choice.OCTET_STRING_CONTAINING_MulticastSessionActivationRequestTransfer_;
    oCTET_STRING_CONTAINING_MulticastSessionActivationRequestTransfer->buf =
        CALLOC(pkbuf->len, sizeof(uint8_t));
    oCTET_STRING_CONTAINING_MulticastSessionActivationRequestTransfer->size = pkbuf->len;
    memcpy(oCTET_STRING_CONTAINING_MulticastSessionActivationRequestTransfer->buf,
            pkbuf->data, pkbuf->len);

    return ogs_ngap_encode(&pdu);
}

/*
 * Namf_MBSCommunication_N2MessageTransfer relays (TS 29.518 cl.5.7.2.2, ngapIeType MBS_SES_DEACT_REQ).
 * TS 38.413's own IE list (MulticastSessionDeactivationRequestIEs): MBS-SessionID (M),
 * MulticastSessionDeactivationRequestTransfer (M). Same shape and reasoning as the Activation builder
 * above.
 */
ogs_pkbuf_t *ngap_build_multicast_session_deactivation_request(
        ogs_tmgi_t *tmgi, const char *nid, ogs_pkbuf_t *pkbuf)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_MulticastSessionDeactivationRequest_t *MulticastSessionDeactivationRequest = NULL;

    NGAP_MulticastSessionDeactivationRequestIEs_t *ie = NULL;

    NGAP_MBS_SessionID_t *mBS_SessionID = NULL;
    OCTET_STRING_t *oCTET_STRING_CONTAINING_MulticastSessionDeactivationRequestTransfer = NULL;

    ogs_assert(tmgi);
    ogs_assert(pkbuf);

    ogs_debug("MULTICAST SESSION DEACTIVATION REQUEST");

    memset(&pdu, 0, sizeof(NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode = NGAP_ProcedureCode_id_MulticastSessionDeactivation;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_MulticastSessionDeactivationRequest;

    MulticastSessionDeactivationRequest = CALLOC(1, sizeof(*MulticastSessionDeactivationRequest));

    ogs_assert(MulticastSessionDeactivationRequest);

    initiatingMessage->value.choice.MulticastSessionDeactivationRequest = MulticastSessionDeactivationRequest;

    MulticastSessionDeactivationRequest->protocolIEs =

        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_MulticastSessionDeactivationRequest);

    ogs_assert(MulticastSessionDeactivationRequest->protocolIEs);

    // MBS Session ID (M)
    ie = CALLOC(1, sizeof(NGAP_MulticastSessionDeactivationRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(MulticastSessionDeactivationRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_MulticastSessionDeactivationRequestIEs__value_PR_MBS_SessionID;

    mBS_SessionID = CALLOC(1, sizeof(*mBS_SessionID));

    ogs_assert(mBS_SessionID);

    ie->value.choice.MBS_SessionID = mBS_SessionID;
    ogs_ngap_mbs_session_id_to_ASN(tmgi, nid, mBS_SessionID);

    // Multicast Session Deactivation Request Transfer (M)
    ie = CALLOC(1, sizeof(NGAP_MulticastSessionDeactivationRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(MulticastSessionDeactivationRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MulticastSessionDeactivationRequestTransfer;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_MulticastSessionDeactivationRequestIEs__value_PR_OCTET_STRING_CONTAINING_MulticastSessionDeactivationRequestTransfer_;

    oCTET_STRING_CONTAINING_MulticastSessionDeactivationRequestTransfer = &ie->value.choice.OCTET_STRING_CONTAINING_MulticastSessionDeactivationRequestTransfer_;
    oCTET_STRING_CONTAINING_MulticastSessionDeactivationRequestTransfer->buf =
        CALLOC(pkbuf->len, sizeof(uint8_t));
    oCTET_STRING_CONTAINING_MulticastSessionDeactivationRequestTransfer->size = pkbuf->len;
    memcpy(oCTET_STRING_CONTAINING_MulticastSessionDeactivationRequestTransfer->buf,
            pkbuf->data, pkbuf->len);

    return ogs_ngap_encode(&pdu);
}

/*
 * Namf_MBSCommunication_N2MessageTransfer relays (TS 29.518 cl.5.7.2.2, ngapIeType MBS_SES_UPD_REQ).
 * TS 38.413's own IE list (MulticastSessionUpdateRequestIEs): MBS-SessionID (M), MBS-AreaSessionID (O,
 * location-dependent multicast sessions only), MulticastSessionUpdateRequestTransfer (M).
 */
ogs_pkbuf_t *ngap_build_multicast_session_update_request(
        ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id, ogs_pkbuf_t *pkbuf)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_MulticastSessionUpdateRequest_t *MulticastSessionUpdateRequest = NULL;

    NGAP_MulticastSessionUpdateRequestIEs_t *ie = NULL;

    NGAP_MBS_SessionID_t *mBS_SessionID = NULL;
    NGAP_MBS_AreaSessionID_t *mBS_AreaSessionID = NULL;
    OCTET_STRING_t *oCTET_STRING_CONTAINING_MulticastSessionUpdateRequestTransfer = NULL;

    ogs_assert(tmgi);
    ogs_assert(pkbuf);

    ogs_debug("MULTICAST SESSION UPDATE REQUEST");

    memset(&pdu, 0, sizeof(NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode = NGAP_ProcedureCode_id_MulticastSessionUpdate;
    initiatingMessage->criticality = NGAP_Criticality_reject;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_MulticastSessionUpdateRequest;

    MulticastSessionUpdateRequest = CALLOC(1, sizeof(*MulticastSessionUpdateRequest));

    ogs_assert(MulticastSessionUpdateRequest);

    initiatingMessage->value.choice.MulticastSessionUpdateRequest = MulticastSessionUpdateRequest;

    MulticastSessionUpdateRequest->protocolIEs =

        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_MulticastSessionUpdateRequest);

    ogs_assert(MulticastSessionUpdateRequest->protocolIEs);

    // MBS Session ID (M)
    ie = CALLOC(1, sizeof(NGAP_MulticastSessionUpdateRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(MulticastSessionUpdateRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_MulticastSessionUpdateRequestIEs__value_PR_MBS_SessionID;

    mBS_SessionID = CALLOC(1, sizeof(*mBS_SessionID));

    ogs_assert(mBS_SessionID);

    ie->value.choice.MBS_SessionID = mBS_SessionID;
    ogs_ngap_mbs_session_id_to_ASN(tmgi, nid, mBS_SessionID);

    // MBS Area Session ID (O) -- location-dependent multicast sessions only
    if (has_area_session_id) {
        ie = CALLOC(1, sizeof(NGAP_MulticastSessionUpdateRequestIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(MulticastSessionUpdateRequest->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MBS_AreaSessionID;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_MulticastSessionUpdateRequestIEs__value_PR_MBS_AreaSessionID;

        mBS_AreaSessionID = CALLOC(1, sizeof(*mBS_AreaSessionID));

        ogs_assert(mBS_AreaSessionID);

        ie->value.choice.MBS_AreaSessionID = mBS_AreaSessionID;
        *mBS_AreaSessionID = area_session_id;
    }

    // Multicast Session Update Request Transfer (M)
    ie = CALLOC(1, sizeof(NGAP_MulticastSessionUpdateRequestIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(MulticastSessionUpdateRequest->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MulticastSessionUpdateRequestTransfer;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_MulticastSessionUpdateRequestIEs__value_PR_OCTET_STRING_CONTAINING_MulticastSessionUpdateRequestTransfer_;

    oCTET_STRING_CONTAINING_MulticastSessionUpdateRequestTransfer = &ie->value.choice.OCTET_STRING_CONTAINING_MulticastSessionUpdateRequestTransfer_;
    oCTET_STRING_CONTAINING_MulticastSessionUpdateRequestTransfer->buf =
        CALLOC(pkbuf->len, sizeof(uint8_t));
    oCTET_STRING_CONTAINING_MulticastSessionUpdateRequestTransfer->size = pkbuf->len;
    memcpy(oCTET_STRING_CONTAINING_MulticastSessionUpdateRequestTransfer->buf,
            pkbuf->data, pkbuf->len);

    return ogs_ngap_encode(&pdu);
}

/*
 * Broadcast Transport Failure Transfer, TS 38.413 V18.8.0 clause 9.3.5.17: "MBS Session ID | M |  | 9.3.1.206",
 * "Cause | M |  | 9.3.1.2". The MB-SMF builds it when it refuses the transport; the AMF builds it when the AMF is the one
 * that cannot set up the shared NG-U transport (clause 8.17.5.3: "In case the shared NG-U transport cannot be setup
 * successfully, the AMF shall respond with the BROADCAST SESSION TRANSPORT FAILURE message to the NG-RAN node with an
 * appropriate cause value.").
 */
ogs_pkbuf_t *ngap_build_broadcast_transport_failure_transfer(
        const ogs_tmgi_t *tmgi, const char *nid, NGAP_Cause_PR group, long cause)
{
    NGAP_BroadcastTransportFailureTransfer_t message;

    ogs_assert(tmgi);

    memset(&message, 0, sizeof(message));
    message.mBS_SessionID = CALLOC(1, sizeof(*message.mBS_SessionID));
    ogs_assert(message.mBS_SessionID);
    ogs_ngap_mbs_session_id_to_ASN((ogs_tmgi_t *)tmgi, nid, message.mBS_SessionID);
    message.cause = CALLOC(1, sizeof(*message.cause));
    ogs_assert(message.cause);
    message.cause->present = group;
    switch (group) {
    case NGAP_Cause_PR_radioNetwork: message.cause->choice.radioNetwork = cause; break;
    case NGAP_Cause_PR_transport: message.cause->choice.transport = cause; break;
    case NGAP_Cause_PR_nas: message.cause->choice.nas = cause; break;
    case NGAP_Cause_PR_protocol: message.cause->choice.protocol = cause; break;
    default:
        message.cause->present = NGAP_Cause_PR_misc;
        message.cause->choice.misc = cause;
        break;
    }

    return ogs_asn_encode(&asn_DEF_NGAP_BroadcastTransportFailureTransfer, &message);
}

/*
 * BROADCAST SESSION TRANSPORT RESPONSE, TS 38.413 V18.8.0 clause 9.2.16.11: "MBS Session ID | M |  | 9.3.1.206 |  | YES
 * | reject", "Broadcast Transport Response Transfer | M |  | OCTET STRING | Containing the Broadcast Transport Response
 * Transfer IE specified in subclause 9.3.5.16 | YES | reject", "Criticality Diagnostics | O" (not sent). Successful
 * outcome of the procedure of clause 8.17.5.
 */
ogs_pkbuf_t *ngap_build_broadcast_session_transport_response(
        const ogs_tmgi_t *tmgi, const char *nid, const uint8_t *transfer, size_t transfer_len)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_BroadcastSessionTransportResponse_t *BroadcastSessionTransportResponse = NULL;
    NGAP_BroadcastSessionTransportResponseIEs_t *ie = NULL;

    ogs_assert(tmgi);
    ogs_assert(transfer);

    ogs_debug("BROADCAST SESSION TRANSPORT RESPONSE");

    memset(&pdu, 0, sizeof(NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome = CALLOC(1, sizeof(NGAP_SuccessfulOutcome_t));
    ogs_assert(pdu.choice.successfulOutcome);

    successfulOutcome = pdu.choice.successfulOutcome;
    successfulOutcome->procedureCode = NGAP_ProcedureCode_id_BroadcastSessionTransport;
    successfulOutcome->criticality = NGAP_Criticality_reject;
    successfulOutcome->value.present = NGAP_SuccessfulOutcome__value_PR_BroadcastSessionTransportResponse;

    BroadcastSessionTransportResponse = CALLOC(1, sizeof(*BroadcastSessionTransportResponse));

    ogs_assert(BroadcastSessionTransportResponse);

    successfulOutcome->value.choice.BroadcastSessionTransportResponse = BroadcastSessionTransportResponse;

    BroadcastSessionTransportResponse->protocolIEs =

        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_BroadcastSessionTransportResponse);

    ogs_assert(BroadcastSessionTransportResponse->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_BroadcastSessionTransportResponseIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(BroadcastSessionTransportResponse->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_BroadcastSessionTransportResponseIEs__value_PR_MBS_SessionID;
    ie->value.choice.MBS_SessionID = CALLOC(1, sizeof(*ie->value.choice.MBS_SessionID));
    ogs_assert(ie->value.choice.MBS_SessionID);
    ogs_ngap_mbs_session_id_to_ASN((ogs_tmgi_t *)tmgi, nid, ie->value.choice.MBS_SessionID);

    ie = CALLOC(1, sizeof(NGAP_BroadcastSessionTransportResponseIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(BroadcastSessionTransportResponse->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_BroadcastTransportResponseTransfer;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_BroadcastSessionTransportResponseIEs__value_PR_OCTET_STRING_CONTAINING_BroadcastTransportResponseTransfer_;
    ogs_asn_buffer_to_OCTET_STRING((void *)transfer, transfer_len,
            &ie->value.choice.OCTET_STRING_CONTAINING_BroadcastTransportResponseTransfer_);

    return ogs_ngap_encode(&pdu);
}

/*
 * BROADCAST SESSION TRANSPORT FAILURE, TS 38.413 V18.8.0 clause 9.2.16.12: "MBS Session ID | M |  | 9.3.1.206 |  | YES
 * | reject", "Broadcast Transport Failure Transfer | M |  | OCTET STRING | Containing the Broadcast Transport Failure
 * Transfer IE specified in subclause 9.3.5.17 | YES | ignore", "Cause | M |  | 9.3.1.2 |  | YES | ignore",
 * "Criticality Diagnostics | O" (not sent). Unsuccessful outcome of the procedure of clause 8.17.5.
 */
ogs_pkbuf_t *ngap_build_broadcast_session_transport_failure(
        const ogs_tmgi_t *tmgi, const char *nid, const uint8_t *transfer, size_t transfer_len, NGAP_Cause_PR group,
        long cause)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_UnsuccessfulOutcome_t *unsuccessfulOutcome = NULL;
    NGAP_BroadcastSessionTransportFailure_t *BroadcastSessionTransportFailure = NULL;
    NGAP_BroadcastSessionTransportFailureIEs_t *ie = NULL;
    NGAP_Cause_t *Cause = NULL;

    ogs_assert(tmgi);
    ogs_assert(transfer);

    ogs_debug("BROADCAST SESSION TRANSPORT FAILURE");

    memset(&pdu, 0, sizeof(NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_unsuccessfulOutcome;
    pdu.choice.unsuccessfulOutcome = CALLOC(1, sizeof(NGAP_UnsuccessfulOutcome_t));
    ogs_assert(pdu.choice.unsuccessfulOutcome);

    unsuccessfulOutcome = pdu.choice.unsuccessfulOutcome;
    unsuccessfulOutcome->procedureCode = NGAP_ProcedureCode_id_BroadcastSessionTransport;
    unsuccessfulOutcome->criticality = NGAP_Criticality_reject;
    unsuccessfulOutcome->value.present = NGAP_UnsuccessfulOutcome__value_PR_BroadcastSessionTransportFailure;

    BroadcastSessionTransportFailure = CALLOC(1, sizeof(*BroadcastSessionTransportFailure));

    ogs_assert(BroadcastSessionTransportFailure);

    unsuccessfulOutcome->value.choice.BroadcastSessionTransportFailure = BroadcastSessionTransportFailure;

    BroadcastSessionTransportFailure->protocolIEs =

        ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_BroadcastSessionTransportFailure);

    ogs_assert(BroadcastSessionTransportFailure->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_BroadcastSessionTransportFailureIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(BroadcastSessionTransportFailure->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_BroadcastSessionTransportFailureIEs__value_PR_MBS_SessionID;
    ie->value.choice.MBS_SessionID = CALLOC(1, sizeof(*ie->value.choice.MBS_SessionID));
    ogs_assert(ie->value.choice.MBS_SessionID);
    ogs_ngap_mbs_session_id_to_ASN((ogs_tmgi_t *)tmgi, nid, ie->value.choice.MBS_SessionID);

    ie = CALLOC(1, sizeof(NGAP_BroadcastSessionTransportFailureIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(BroadcastSessionTransportFailure->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_BroadcastTransportFailureTransfer;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present =
        NGAP_BroadcastSessionTransportFailureIEs__value_PR_OCTET_STRING_CONTAINING_BroadcastTransportFailureTransfer_;
    ogs_asn_buffer_to_OCTET_STRING((void *)transfer, transfer_len,
            &ie->value.choice.OCTET_STRING_CONTAINING_BroadcastTransportFailureTransfer_);

    ie = CALLOC(1, sizeof(NGAP_BroadcastSessionTransportFailureIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(BroadcastSessionTransportFailure->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_Cause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_BroadcastSessionTransportFailureIEs__value_PR_Cause;
    Cause = CALLOC(1, sizeof(*Cause));
    ogs_assert(Cause);
    ie->value.choice.Cause = Cause;
    Cause->present = group;
    switch (group) {
    case NGAP_Cause_PR_radioNetwork: Cause->choice.radioNetwork = cause; break;
    case NGAP_Cause_PR_transport: Cause->choice.transport = cause; break;
    case NGAP_Cause_PR_nas: Cause->choice.nas = cause; break;
    case NGAP_Cause_PR_protocol: Cause->choice.protocol = cause; break;
    default:
        Cause->present = NGAP_Cause_PR_misc;
        Cause->choice.misc = cause;
        break;
    }

    return ogs_ngap_encode(&pdu);
}


/*
 * DISTRIBUTION SETUP FAILURE. TS 38.413 V19.4.0 clause 9.2.17.3: "MBS Distribution Setup Unsuccessful Transfer | M |  | OCTET STRING | Containing the MBS Distribution Setup Unsuccessful Transfer IE"
 * (criticality ignore).
 * The IE is mandatory, so it is always built, from the MBS Session ID and the Cause the caller already supplies (the only two of
 * its IEs this AMF has a source for; the Area Session ID and the Criticality Diagnostics are optional and not sent). A failure
 * without it is not decodable by the NG-RAN node: the earlier version of this function sent one and the gNB's NGAP codec rejected
 * it ("Mandatory fields are missing", observed with srsRAN on the Release 18 line), so the gNB never saw an answer.
 */
ogs_pkbuf_t *ngap_build_distribution_setup_failure(
        ogs_tmgi_t *tmgi, const char *nid, NGAP_Cause_PR group, long cause)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_UnsuccessfulOutcome_t *unsuccessfulOutcome = NULL;
    NGAP_DistributionSetupFailure_t *DistributionSetupFailure = NULL;

    NGAP_DistributionSetupFailureIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *mBS_SessionID = NULL;
    NGAP_Cause_t *Cause = NULL;
    NGAP_MBS_DistributionSetupUnsuccessfulTransfer_t transfer;
    ogs_pkbuf_t *transfer_pkbuf = NULL;

    ogs_assert(tmgi);

    ogs_debug("DISTRIBUTION SETUP FAILURE");

    memset(&pdu, 0, sizeof(NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_unsuccessfulOutcome;
    pdu.choice.unsuccessfulOutcome = CALLOC(1, sizeof(NGAP_UnsuccessfulOutcome_t));

    unsuccessfulOutcome = pdu.choice.unsuccessfulOutcome;
    unsuccessfulOutcome->procedureCode = NGAP_ProcedureCode_id_DistributionSetup;
    unsuccessfulOutcome->criticality = NGAP_Criticality_reject;
    unsuccessfulOutcome->value.present =
        NGAP_UnsuccessfulOutcome__value_PR_DistributionSetupFailure;

    DistributionSetupFailure = CALLOC(1, sizeof(*DistributionSetupFailure));
    ogs_assert(DistributionSetupFailure);
    unsuccessfulOutcome->value.choice.DistributionSetupFailure = DistributionSetupFailure;
    DistributionSetupFailure->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_DistributionSetupFailure);
    ogs_assert(DistributionSetupFailure->protocolIEs);

    // MBS Session ID (M)
    ie = CALLOC(1, sizeof(NGAP_DistributionSetupFailureIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(DistributionSetupFailure->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_DistributionSetupFailureIEs__value_PR_MBS_SessionID;

    ie->value.choice.MBS_SessionID = CALLOC(1, sizeof(*ie->value.choice.MBS_SessionID));
    ogs_assert(ie->value.choice.MBS_SessionID);
    mBS_SessionID = ie->value.choice.MBS_SessionID;
    ogs_ngap_mbs_session_id_to_ASN(tmgi, nid, mBS_SessionID);

    // Cause (M)
    ie = CALLOC(1, sizeof(NGAP_DistributionSetupFailureIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(DistributionSetupFailure->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_Cause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_DistributionSetupFailureIEs__value_PR_Cause;

    ie->value.choice.Cause = CALLOC(1, sizeof(*ie->value.choice.Cause));
    ogs_assert(ie->value.choice.Cause);
    Cause = ie->value.choice.Cause;
    Cause->present = group;
    switch (group) {
    case NGAP_Cause_PR_radioNetwork:
        Cause->choice.radioNetwork = cause;
        break;
    case NGAP_Cause_PR_transport:
        Cause->choice.transport = cause;
        break;
    case NGAP_Cause_PR_nas:
        Cause->choice.nas = cause;
        break;
    case NGAP_Cause_PR_protocol:
        Cause->choice.protocol = cause;
        break;
    case NGAP_Cause_PR_misc:
        Cause->choice.misc = cause;
        break;
    default:
        ogs_error("Invalid cause group [%d]", group);
        Cause->present = NGAP_Cause_PR_misc;
        Cause->choice.misc = NGAP_CauseMisc_unspecified;
        break;
    }

    // MBS Distribution Setup Unsuccessful Transfer (M) -- see this function's own header comment.
    memset(&transfer, 0, sizeof(NGAP_MBS_DistributionSetupUnsuccessfulTransfer_t));
    transfer.mBS_SessionID = CALLOC(1, sizeof(*transfer.mBS_SessionID));
    ogs_assert(transfer.mBS_SessionID);
    ogs_ngap_mbs_session_id_to_ASN(tmgi, nid, transfer.mBS_SessionID);
    transfer.cause = CALLOC(1, sizeof(*transfer.cause));
    ogs_assert(transfer.cause);
    transfer.cause->present = Cause->present;
    transfer.cause->choice = Cause->choice;

    transfer_pkbuf = ogs_asn_encode(
            &asn_DEF_NGAP_MBS_DistributionSetupUnsuccessfulTransfer, &transfer);
    if (!transfer_pkbuf) {
        ogs_error("ogs_asn_encode() for MBS-DistributionSetupUnsuccessfulTransfer failed");
        return NULL;
    }

    ie = CALLOC(1, sizeof(NGAP_DistributionSetupFailureIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(DistributionSetupFailure->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MBS_DistributionSetupUnsuccessfulTransfer;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present =
        NGAP_DistributionSetupFailureIEs__value_PR_OCTET_STRING_CONTAINING_MBS_DistributionSetupUnsuccessfulTransfer_;

    ogs_asn_buffer_to_OCTET_STRING(transfer_pkbuf->data, transfer_pkbuf->len,
            &ie->value.choice.OCTET_STRING_CONTAINING_MBS_DistributionSetupUnsuccessfulTransfer_);
    ogs_pkbuf_free(transfer_pkbuf);

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_distribution_release_response(
        ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_DistributionReleaseResponse_t *DistributionReleaseResponse = NULL;

    NGAP_DistributionReleaseResponseIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *mBS_SessionID = NULL;

    ogs_assert(tmgi);

    ogs_debug("DISTRIBUTION RELEASE RESPONSE");

    memset(&pdu, 0, sizeof(NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome = CALLOC(1, sizeof(NGAP_SuccessfulOutcome_t));

    successfulOutcome = pdu.choice.successfulOutcome;
    successfulOutcome->procedureCode = NGAP_ProcedureCode_id_DistributionRelease;
    successfulOutcome->criticality = NGAP_Criticality_reject;
    successfulOutcome->value.present =
        NGAP_SuccessfulOutcome__value_PR_DistributionReleaseResponse;

    DistributionReleaseResponse = CALLOC(1, sizeof(*DistributionReleaseResponse));
    ogs_assert(DistributionReleaseResponse);
    successfulOutcome->value.choice.DistributionReleaseResponse = DistributionReleaseResponse;
    DistributionReleaseResponse->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_DistributionReleaseResponse);
    ogs_assert(DistributionReleaseResponse->protocolIEs);

    // MBS Session ID (M)
    ie = CALLOC(1, sizeof(NGAP_DistributionReleaseResponseIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(DistributionReleaseResponse->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_DistributionReleaseResponseIEs__value_PR_MBS_SessionID;

    ie->value.choice.MBS_SessionID = CALLOC(1, sizeof(*ie->value.choice.MBS_SessionID));
    ogs_assert(ie->value.choice.MBS_SessionID);
    mBS_SessionID = ie->value.choice.MBS_SessionID;
    ogs_ngap_mbs_session_id_to_ASN(tmgi, nid, mBS_SessionID);

    /* MBS Area Session ID (O), TS 38.413 V19.4.0 clause 8.18.2.2: "the AMF shall provide the same value of the MBS
     * Area Session ID IE in the DISTRIBUTION RELEASE RESPONSE message." */
    if (has_area_session_id) {
        ie = CALLOC(1, sizeof(NGAP_DistributionReleaseResponseIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(DistributionReleaseResponse->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MBS_AreaSessionID;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_DistributionReleaseResponseIEs__value_PR_MBS_AreaSessionID;
        ie->value.choice.MBS_AreaSessionID = CALLOC(1, sizeof(*ie->value.choice.MBS_AreaSessionID));
        ogs_assert(ie->value.choice.MBS_AreaSessionID);
        *ie->value.choice.MBS_AreaSessionID = area_session_id;
    }

    return ogs_ngap_encode(&pdu);
}

ogs_pkbuf_t *ngap_build_distribution_setup_response(
        ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id,
        ogs_pkbuf_t *transfer_pkbuf)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_DistributionSetupResponse_t *DistributionSetupResponse = NULL;

    NGAP_DistributionSetupResponseIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *mBS_SessionID = NULL;
    NGAP_MBS_AreaSessionID_t *mBS_AreaSessionID = NULL;
    OCTET_STRING_t *oCTET_STRING_CONTAINING_MBS_DistributionSetupResponseTransfer = NULL;

    ogs_assert(tmgi);
    // 38413-h30.asn table 9.2.17.2 lists this IE "M" -- not optional, unlike the sub-fields inside it
    // (see ngap_build_distribution_setup_response_transfer()'s own comments for what those omit and
    // why); the caller (amf_nmbsmf_mbs_session_handle_context_update()) must have real bytes to relay.
    ogs_assert(transfer_pkbuf);

    ogs_debug("DISTRIBUTION SETUP RESPONSE");

    memset(&pdu, 0, sizeof(NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome = CALLOC(1, sizeof(NGAP_SuccessfulOutcome_t));

    successfulOutcome = pdu.choice.successfulOutcome;
    successfulOutcome->procedureCode = NGAP_ProcedureCode_id_DistributionSetup;
    successfulOutcome->criticality = NGAP_Criticality_reject;
    successfulOutcome->value.present =
        NGAP_SuccessfulOutcome__value_PR_DistributionSetupResponse;

    DistributionSetupResponse = CALLOC(1, sizeof(*DistributionSetupResponse));
    ogs_assert(DistributionSetupResponse);
    successfulOutcome->value.choice.DistributionSetupResponse = DistributionSetupResponse;
    DistributionSetupResponse->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_DistributionSetupResponse);
    ogs_assert(DistributionSetupResponse->protocolIEs);

    // MBS Session ID (M)
    ie = CALLOC(1, sizeof(NGAP_DistributionSetupResponseIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(DistributionSetupResponse->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_DistributionSetupResponseIEs__value_PR_MBS_SessionID;

    ie->value.choice.MBS_SessionID = CALLOC(1, sizeof(*ie->value.choice.MBS_SessionID));
    ogs_assert(ie->value.choice.MBS_SessionID);
    mBS_SessionID = ie->value.choice.MBS_SessionID;
    ogs_ngap_mbs_session_id_to_ASN(tmgi, nid, mBS_SessionID);

    // MBS Area Session ID (O) -- echoed back for location-dependent multicast sessions, per cl.8.18.1.2:
    // "the AMF shall provide the same value of the MBS Area Session ID IE in the DISTRIBUTION SETUP
    // RESPONSE message."
    if (has_area_session_id) {
        ie = CALLOC(1, sizeof(NGAP_DistributionSetupResponseIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(DistributionSetupResponse->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MBS_AreaSessionID;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_DistributionSetupResponseIEs__value_PR_MBS_AreaSessionID;

        ie->value.choice.MBS_AreaSessionID = CALLOC(1, sizeof(*ie->value.choice.MBS_AreaSessionID));
        ogs_assert(ie->value.choice.MBS_AreaSessionID);
        mBS_AreaSessionID = ie->value.choice.MBS_AreaSessionID;
        *mBS_AreaSessionID = area_session_id;
    }

    // MBS Distribution Setup Response Transfer (M) -- OCTET STRING, "transparent to the AMF" (cl.9.3.5.8):
    // relayed verbatim from MB-SMF's own encoding, not decoded or rebuilt here.
    ie = CALLOC(1, sizeof(NGAP_DistributionSetupResponseIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(DistributionSetupResponse->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MBS_DistributionSetupResponseTransfer;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_DistributionSetupResponseIEs__value_PR_OCTET_STRING_CONTAINING_MBS_DistributionSetupResponseTransfer_;

    oCTET_STRING_CONTAINING_MBS_DistributionSetupResponseTransfer =
        &ie->value.choice.OCTET_STRING_CONTAINING_MBS_DistributionSetupResponseTransfer_;
    oCTET_STRING_CONTAINING_MBS_DistributionSetupResponseTransfer->buf =
        CALLOC(transfer_pkbuf->len, sizeof(uint8_t));
    oCTET_STRING_CONTAINING_MBS_DistributionSetupResponseTransfer->size = transfer_pkbuf->len;
    memcpy(oCTET_STRING_CONTAINING_MBS_DistributionSetupResponseTransfer->buf,
            transfer_pkbuf->data, transfer_pkbuf->len);

    return ogs_ngap_encode(&pdu);
}

/*
 * The MBS Service Area IE of a Multicast Group Paging: the one area of a session that is not location dependent, the area of each
 * Area Session ID of one that is (TS 38.413 V19.4.0 clause 9.3.1.208). NULL when there is no area item.
 */
static NGAP_MBS_ServiceArea_t *multicast_group_paging_service_area(const ngap_group_paging_info_t *info)
{
    NGAP_MBS_ServiceArea_t *mBS_ServiceArea = NULL;
    amf_mbs_area_item_t *item = NULL;

    if (!info || !info->area_items || ogs_list_empty(info->area_items))
        return NULL;

    mBS_ServiceArea = CALLOC(1, sizeof(*mBS_ServiceArea));
    ogs_assert(mBS_ServiceArea);

    if (info->location_dependent) {
        NGAP_MBS_ServiceAreaInformationList_t *list = CALLOC(1, sizeof(*list));

        ogs_assert(list);
        mBS_ServiceArea->present = NGAP_MBS_ServiceArea_PR_locationdependent;
        mBS_ServiceArea->choice.locationdependent = list;
        ogs_list_for_each(info->area_items, item) {
            NGAP_MBS_ServiceAreaInformationItem_t *list_item = CALLOC(1, sizeof(*list_item));

            ogs_assert(list_item);
            ASN_SEQUENCE_ADD(&list->list, list_item);
            list_item->mBS_AreaSessionID = item->area_session_id;
            list_item->mBS_ServiceAreaInformation = CALLOC(1, sizeof(*list_item->mBS_ServiceAreaInformation));
            ogs_assert(list_item->mBS_ServiceAreaInformation);
            ogs_ngap_mbs_service_area_information_to_ASN(item->area, list_item->mBS_ServiceAreaInformation);
        }
    } else {
        NGAP_MBS_ServiceAreaInformation_t *area_info = CALLOC(1, sizeof(*area_info));

        ogs_assert(area_info);
        mBS_ServiceArea->present = NGAP_MBS_ServiceArea_PR_locationindependent;
        mBS_ServiceArea->choice.locationindependent = area_info;
        item = ogs_list_first(info->area_items);
        ogs_ngap_mbs_service_area_information_to_ASN(item->area, area_info);
    }

    return mBS_ServiceArea;
}

/*
 * The UE Paging List of the Multicast Group Paging Area Item of the TAIs \p first to \p last - 1 of the paging area: the UEs
 * that have one of them in their paging area, each UE Identity Index Value once. NULL when no UE has.
 */
static NGAP_UE_PagingList_t *multicast_group_paging_ue_list(
        const ngap_group_paging_info_t *info, int first, int last)
{
    NGAP_UE_PagingList_t *list = NULL;
    bool seen[1024];
    int i, j;

    if (!info || info->num_of_ue < 1)
        return NULL;

    memset(seen, 0, sizeof(seen));
    for (i = 0; i < info->num_of_ue; i++) {
        const ngap_group_paging_ue_t *ue = &info->ues[i];
        NGAP_UE_PagingItem_t *item = NULL;
        BIT_STRING_t *index = NULL;
        bool in_item = false;

        ogs_assert(ue->ue_id < 1024);
        for (j = 0; j < ue->num_of_tai_index && !in_item; j++)
            in_item = ue->tai_index[j] >= first && ue->tai_index[j] < last;
        if (!in_item || seen[ue->ue_id])
            continue;
        seen[ue->ue_id] = true;

        /* at most 1024 values, so never more than maxnoofUEsforPaging (4096) of the UE Paging List */
        if (!list) {
            list = CALLOC(1, sizeof(*list));
            ogs_assert(list);
        }
        item = CALLOC(1, sizeof(*item));
        ogs_assert(item);
        ASN_SEQUENCE_ADD(&list->list, item);
        item->uEIdentityIndexValue = CALLOC(1, sizeof(*item->uEIdentityIndexValue));
        ogs_assert(item->uEIdentityIndexValue);
        item->uEIdentityIndexValue->present = NGAP_UEIdentityIndexValue_PR_indexLength10;
        index = &item->uEIdentityIndexValue->choice.indexLength10;
        index->size = 2;
        index->buf = CALLOC(index->size, sizeof(uint8_t));
        ogs_assert(index->buf);
        index->bits_unused = 6;
        index->buf[0] = ue->ue_id >> 2;
        index->buf[1] = (ue->ue_id & 0x03) << 6;
    }

    return list;
}

/*
 * MULTICAST GROUP PAGING (TS 38.413 V18.10.0 cl.8.5.2.1): "The purpose of the Multicast Group Paging
 * procedure is to enable the AMF to notify CM-IDLE UEs which have joined a multicast MBS session about
 * its activation."
 *
 * \p tai_list carries the TAIs making up the paging area. cl.9.2.4.2's range bounds cap one Multicast
 * Group Paging Area Item at maxnoofTAIforPaging TAIs and the list at maxnoofPagingAreas items, so the TAIs are split
 * across as many items as they need rather than truncated: the paging area is the union of the items.
 * Only if the split needs more than maxnoofPagingAreas items are the remaining TAIs dropped, which is
 * logged as an error rather than passed over, since it means part of the area is not paged.
 *
 * \p info gives what goes into the message besides the TMGI and the TAIs. The UE Paging List of an area item holds the UE
 * Identity Index Value (clause 9.3.3.23: coded as in TS 38.304, which is the 5G-S-TMSI mod 1024 of TS 38.304 V19.3.0 clause 7.1;
 * this AMF gives no UE extended idle mode DRX) of each UE that has a TAI in the item, once for each value: a list that left a UE
 * out would be a page that misses it, so an item with no UE has no list, and the NG-RAN node then pages in all paging occasions
 * of at least one default paging cycle (clause 8.5.2.2). The optional Paging DRX of the item is left out: the AMF does not keep
 * the DRX parameters of a UE. The MBS Service Area IE is the MBS service area of the request that the paging area was
 * restricted to, when there was one.
 */
ogs_pkbuf_t *ngap_build_multicast_group_paging(
        ogs_tmgi_t *tmgi, ogs_5gs_tai_t *tai_list, int num_of_tai, const ngap_group_paging_info_t *info)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_MulticastGroupPaging_t *MulticastGroupPaging = NULL;

    NGAP_MulticastGroupPagingIEs_t *ie = NULL;

    NGAP_MBS_SessionID_t *mBS_SessionID = NULL;
    NGAP_MBS_ServiceArea_t *mBS_ServiceArea = NULL;
    NGAP_MulticastGroupPagingAreaList_t *MulticastGroupPagingAreaList = NULL;

    int i;

    ogs_assert(tmgi);
    ogs_assert(tai_list);

    if (num_of_tai < 1) {
        ogs_error("MulticastGroupPaging: no TAI in the paging area");
        return NULL;
    }

    ogs_debug("MulticastGroupPaging");

    memset(&pdu, 0, sizeof (NGAP_NGAP_PDU_t));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));
    ogs_assert(pdu.choice.initiatingMessage);

    initiatingMessage = pdu.choice.initiatingMessage;
    initiatingMessage->procedureCode =
        NGAP_ProcedureCode_id_MulticastGroupPaging;
    initiatingMessage->criticality = NGAP_Criticality_ignore;
    initiatingMessage->value.present =
        NGAP_InitiatingMessage__value_PR_MulticastGroupPaging;

    MulticastGroupPaging = CALLOC(1, sizeof(*MulticastGroupPaging));
    ogs_assert(MulticastGroupPaging);
    initiatingMessage->value.choice.MulticastGroupPaging = MulticastGroupPaging;
    MulticastGroupPaging->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_MulticastGroupPaging);
    ogs_assert(MulticastGroupPaging->protocolIEs);

    ie = CALLOC(1, sizeof(NGAP_MulticastGroupPagingIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(MulticastGroupPaging->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_MulticastGroupPagingIEs__value_PR_MBS_SessionID;

    ie->value.choice.MBS_SessionID = CALLOC(1, sizeof(*ie->value.choice.MBS_SessionID));
    ogs_assert(ie->value.choice.MBS_SessionID);
    mBS_SessionID = ie->value.choice.MBS_SessionID;
    ogs_ngap_5gs_tmgi_to_ASN(tmgi, &mBS_SessionID->tMGI);

    mBS_ServiceArea = multicast_group_paging_service_area(info);
    if (mBS_ServiceArea) {
        ie = CALLOC(1, sizeof(NGAP_MulticastGroupPagingIEs_t));
        ogs_assert(ie);
        ASN_SEQUENCE_ADD(MulticastGroupPaging->protocolIEs, ie);

        ie->id = NGAP_ProtocolIE_ID_id_MBS_ServiceArea;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_MulticastGroupPagingIEs__value_PR_MBS_ServiceArea;
        ie->value.choice.MBS_ServiceArea = mBS_ServiceArea;
    }

    ie = CALLOC(1, sizeof(NGAP_MulticastGroupPagingIEs_t));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(MulticastGroupPaging->protocolIEs, ie);

    ie->id = NGAP_ProtocolIE_ID_id_MulticastGroupPagingAreaList;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present =
        NGAP_MulticastGroupPagingIEs__value_PR_MulticastGroupPagingAreaList;

    ie->value.choice.MulticastGroupPagingAreaList =
        CALLOC(1, sizeof(*ie->value.choice.MulticastGroupPagingAreaList));
    ogs_assert(ie->value.choice.MulticastGroupPagingAreaList);
    MulticastGroupPagingAreaList = ie->value.choice.MulticastGroupPagingAreaList;

    for (i = 0; i < num_of_tai; i++) {
        NGAP_MulticastGroupPagingAreaItem_t *AreaItem = NULL;
        NGAP_TAI_t *tAI = NULL;

        if (i % NGAP_maxnoofTAIforPaging == 0) {
            if (MulticastGroupPagingAreaList->list.count >=
                    NGAP_maxnoofPagingAreas) {
                ogs_error("MulticastGroupPaging: paging area needs more than "
                        "%d items for %d TAIs, %d TAIs not paged",
                        NGAP_maxnoofPagingAreas, num_of_tai, num_of_tai - i);
                break;
            }
            AreaItem = CALLOC(1, sizeof(NGAP_MulticastGroupPagingAreaItem_t));
            ogs_assert(AreaItem);
            AreaItem->multicastGroupPagingArea =
                CALLOC(1, sizeof(*AreaItem->multicastGroupPagingArea));
            ogs_assert(AreaItem->multicastGroupPagingArea);
            AreaItem->multicastGroupPagingArea->mBS_AreaTAIList =
                CALLOC(1, sizeof(*AreaItem->multicastGroupPagingArea->mBS_AreaTAIList));
            ogs_assert(AreaItem->multicastGroupPagingArea->mBS_AreaTAIList);
            ASN_SEQUENCE_ADD(&MulticastGroupPagingAreaList->list, AreaItem);
        }

        AreaItem = MulticastGroupPagingAreaList->list.array[
                MulticastGroupPagingAreaList->list.count - 1];
        if (i % NGAP_maxnoofTAIforPaging == 0)
            AreaItem->uE_PagingList = multicast_group_paging_ue_list(info, i,
                    i + NGAP_maxnoofTAIforPaging < num_of_tai ? i + NGAP_maxnoofTAIforPaging : num_of_tai);

        tAI = CALLOC(1, sizeof(NGAP_TAI_t));
        ogs_assert(tAI);
        ASN_SEQUENCE_ADD(
                &AreaItem->multicastGroupPagingArea->mBS_AreaTAIList->list, tAI);
        ogs_ngap_5gs_tai_to_ASN(&tai_list[i], tAI);
    }

    return ogs_ngap_encode(&pdu);
}
