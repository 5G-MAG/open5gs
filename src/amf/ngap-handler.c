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
#include "namf-evts.h"
#include "ngap-path.h"
#include "sbi-path.h"
#include "nas-path.h"
#include "namf-handler.h"
#include "namf-reloc.h"
#include "gmm-handler.h"
#include "nmbsmf-build.h"

static bool maximum_number_of_gnbs_is_reached(void)
{
    amf_gnb_t *gnb = NULL, *next_gnb = NULL;
    int number_of_gnbs_online = 0;

    ogs_list_for_each_safe(&amf_self()->gnb_list, next_gnb, gnb) {
        if (gnb->state.ng_setup_success) {
            number_of_gnbs_online++;
        }
    }

    return number_of_gnbs_online >= ogs_global_conf()->max.peer;
}

static bool gnb_plmn_id_is_foreign(amf_gnb_t *gnb)
{
    int i, j, k;
    for (i = 0; i < amf_self()->num_of_plmn_support; i++) {
        for (j = 0; j < gnb->num_of_supported_ta_list; j++) {
            for (k = 0; k < gnb->supported_ta_list[j].num_of_bplmn_list; k++) {
                if (memcmp(&amf_self()->plmn_support[i].plmn_id,
                           &gnb->supported_ta_list[j].bplmn_list[k].plmn_id,
                           OGS_PLMN_ID_LEN) == 0){
                    return false;
                }
            }
        }
    }

    return true;
}

static bool served_tai_is_found(amf_gnb_t *gnb)
{
    int i, j;
    int served_tai_index;

    for (i = 0; i < gnb->num_of_supported_ta_list; i++) {
        for (j = 0; j < gnb->supported_ta_list[i].num_of_bplmn_list; j++) {
            ogs_5gs_tai_t tai;
            memcpy(&tai.plmn_id,
                    &gnb->supported_ta_list[i].bplmn_list[j].plmn_id,
                        OGS_PLMN_ID_LEN);
            tai.tac.v = gnb->supported_ta_list[i].tac.v;
            served_tai_index = amf_find_served_tai(&tai);
            if (served_tai_index >= 0 &&
                    served_tai_index < OGS_MAX_NUM_OF_SUPPORTED_TA) {
                ogs_debug("    TAC[%d]", gnb->supported_ta_list[i].tac.v);
                ogs_debug("    PLMN_ID[MCC:%d MNC:%d]",
                    ogs_plmn_id_mcc(&gnb->supported_ta_list[i].
                        bplmn_list[j].plmn_id),
                    ogs_plmn_id_mnc(&gnb->supported_ta_list[i].
                        bplmn_list[j].plmn_id));
                ogs_debug("    SERVED_TAI_INDEX[%d]", served_tai_index);
                return true;
            }
        }
    }

    return false;
}

static bool s_nssai_is_found(amf_gnb_t *gnb)
{
    int i, j, k;
    ogs_s_nssai_t *s_nssai = NULL;

    for (i = 0; i < gnb->num_of_supported_ta_list; i++) {
        for (j = 0; j < gnb->supported_ta_list[i].num_of_bplmn_list; j++) {
            for (k = 0; k < gnb->supported_ta_list[i].
                                bplmn_list[j].num_of_s_nssai; k++) {
                s_nssai = amf_find_s_nssai(
                    &gnb->supported_ta_list[i].bplmn_list[j].plmn_id,
                    &gnb->supported_ta_list[i].bplmn_list[j].s_nssai[k]);
                if (s_nssai) {
                    ogs_debug("    PLMN_ID[MCC:%d MNC:%d]",
                        ogs_plmn_id_mcc(&gnb->supported_ta_list[i].
                            bplmn_list[j].plmn_id),
                        ogs_plmn_id_mnc(&gnb->supported_ta_list[i].
                            bplmn_list[j].plmn_id));
                    ogs_debug("    S_NSSAI[SST:%d SD:0x%x]",
                        gnb->supported_ta_list[i].bplmn_list[j].s_nssai[k].sst,
                        gnb->supported_ta_list[i].bplmn_list[j].
                                    s_nssai[k].sd.v);
                    return true;
                }
            }
        }
    }

    return false;
}


static ran_ue_t *ngap_find_ran_ue_by_message_ue_ids(
        amf_gnb_t *gnb, NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID,
        NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID)
{
    int r;
    uint64_t amf_ue_ngap_id;
    ran_ue_t *ran_ue = NULL;

    ogs_assert(gnb);

    if (!RAN_UE_NGAP_ID) {
        ogs_error("No RAN_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, NULL, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return NULL;
    }

    if (!AMF_UE_NGAP_ID) {
        ogs_error("No AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return NULL;
    }

    if (asn_INTEGER2uint64(AMF_UE_NGAP_ID, &amf_ue_ngap_id) != 0) {
        ogs_error("Invalid AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return NULL;
    }

    if (amf_ue_ngap_id > MAX_AMF_UE_NGAP_ID) {
        ogs_error("Overflow AMF_UE_NGAP_ID(2^40-1, 0xffffffffff) [0x%llx]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return NULL;
    }

    ran_ue = ran_ue_find_by_amf_ue_ngap_id(amf_ue_ngap_id);
    if (!ran_ue) {
        ogs_error("No RAN UE Context : AMF_UE_NGAP_ID[%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return NULL;
    }

    if (ran_ue->gnb_id != gnb->id) {
        ogs_error("AMF_UE_NGAP_ID[%lld] does not belong to this gNB "
                "[UE:gNB-ID:%llu, Message:gNB-ID:%llu]",
                (long long)amf_ue_ngap_id,
                (unsigned long long)ran_ue->gnb_id,
                (unsigned long long)gnb->id);
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return NULL;
    }

    if (ran_ue->ran_ue_ngap_id != *RAN_UE_NGAP_ID) {
        ogs_error("Invalid RAN_UE_NGAP_ID[%lld] for "
                "AMF_UE_NGAP_ID[%lld] [expected:%lld]",
                (long long)*RAN_UE_NGAP_ID,
                (long long)amf_ue_ngap_id,
                (long long)ran_ue->ran_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return NULL;
    }

    return ran_ue;
}

static bool gnb_id_length_from_global_gnb_id(
        NGAP_GlobalGNB_ID_t *globalGNB_ID, uint8_t *gnb_id_length)
{
    BIT_STRING_t *bit_string = NULL;
    size_t length;

    ogs_assert(globalGNB_ID);
    ogs_assert(globalGNB_ID->gNB_ID);
    ogs_assert(gnb_id_length);

    if (globalGNB_ID->gNB_ID->present != NGAP_GNB_ID_PR_gNB_ID) {
        ogs_error("Unsupported GNB_ID present[%d]",
                globalGNB_ID->gNB_ID->present);
        return false;
    }

    bit_string = &globalGNB_ID->gNB_ID->choice.gNB_ID;
    if (!bit_string->buf || bit_string->size == 0) {
        ogs_error("Invalid GNB_ID BIT STRING");
        return false;
    }

    if (bit_string->bits_unused < 0 || bit_string->bits_unused > 7) {
        ogs_error("Invalid GNB_ID bits_unused[%d]",
                bit_string->bits_unused);
        return false;
    }

    length = bit_string->size * 8;
    if ((size_t)bit_string->bits_unused > length) {
        ogs_error("Invalid GNB_ID length[size:%d,bits_unused:%d]",
                (int)bit_string->size, bit_string->bits_unused);
        return false;
    }

    length -= bit_string->bits_unused;
    if (length < 22 || length > 32) {
        ogs_error("Invalid GNB_ID length[%d]", (int)length);
        return false;
    }

    *gnb_id_length = (uint8_t)length;

    return true;
}

void ngap_handle_association_lost(amf_gnb_t *gnb)
{
    ogs_assert(gnb);

    amf_sbi_send_deactivate_all_ue_in_gnb(gnb, AMF_REMOVE_S1_CONTEXT_BY_LO_CONNREFUSED);
    amf_namf_handle_mbs_broadcast_gnb_lost(gnb);
    amf_namf_mbs_comm_gnb_lost(gnb);
    amf_gnb_remove(gnb);
}

/* Closes the associations that the gNB had before the one of \p gnb, on which it has done the NG Setup. TS 38.413 V19.4.0
 * clause 8.7.1.1: "This procedure erases any existing application level configuration data in the two nodes, replaces it by
 * the one received and clears AMF overload state information at the NG-RAN node." */
static void close_earlier_associations(amf_gnb_t *gnb)
{
    amf_gnb_t *other = NULL, *next = NULL;
    char buf[OGS_ADDRSTRLEN];

    ogs_list_for_each_safe(&amf_self()->gnb_list, next, other) {
        if (other == gnb || !other->state.ng_setup_success ||
                other->gnb_id_bit_length != gnb->gnb_id_bit_length ||
                memcmp(other->gnb_id_buf, gnb->gnb_id_buf, sizeof(gnb->gnb_id_buf)) != 0 ||
                memcmp(&other->plmn_id, &gnb->plmn_id, sizeof(gnb->plmn_id)) != 0)
            continue;
        ogs_warn("gNB-N2[%s] is closed: the gNB 0x%x has connected anew (every gNB needs its own gNB ID)",
                OGS_ADDR(other->sctp.addr, buf), gnb->gnb_id);
        ngap_handle_association_lost(other);
    }
}

void ngap_handle_ng_setup_request(amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, j, k, r;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_NGSetupRequest_t *NGSetupRequest = NULL;

    NGAP_NGSetupRequestIEs_t *ie = NULL;
    NGAP_GlobalRANNodeID_t *GlobalRANNodeID = NULL;
    NGAP_GlobalGNB_ID_t *globalGNB_ID = NULL;
    NGAP_SupportedTAList_t *SupportedTAList = NULL;
    NGAP_PagingDRX_t *PagingDRX = NULL;
    NGAP_RANNodeName_t *RANNodeName_ng = NULL;

    NGAP_Cause_PR group = NGAP_Cause_PR_NOTHING;
    long cause = 0;

    uint32_t gnb_id;
    uint8_t gnb_id_length = 0;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);
    NGSetupRequest = initiatingMessage->value.choice.NGSetupRequest;
    ogs_assert(NGSetupRequest);

    ogs_debug("NGSetupRequest");

    for (i = 0; i < OGS_ASN_LIST_COUNT(NGSetupRequest->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(NGSetupRequest->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_GlobalRANNodeID:
            GlobalRANNodeID = ie->value.choice.GlobalRANNodeID;
            break;
        case NGAP_ProtocolIE_ID_id_SupportedTAList:
            SupportedTAList = ie->value.choice.SupportedTAList;
            break;
        case NGAP_ProtocolIE_ID_id_DefaultPagingDRX:
            PagingDRX = ie->value.choice.PagingDRX;
            break;
        case NGAP_ProtocolIE_ID_id_RANNodeName:
            RANNodeName_ng = ie->value.choice.RANNodeName;
            break;
        default:
            break;
        }
    }

    /* Capture the optional RANNodeName IE (PrintableString) into the
     * gNB context.  Truncated to fit ran_node_name[] less the NUL.
     * Used by the /gnb-info JSON dumper so external monitors can show
     * a friendly identifier alongside the SCTP peer address. */
    gnb->ran_node_name[0] = '\0';
    if (RANNodeName_ng && RANNodeName_ng->buf && RANNodeName_ng->size > 0) {
        size_t copy_len = (size_t)RANNodeName_ng->size;
        if (copy_len >= sizeof(gnb->ran_node_name))
            copy_len = sizeof(gnb->ran_node_name) - 1;
        memcpy(gnb->ran_node_name, RANNodeName_ng->buf, copy_len);
        gnb->ran_node_name[copy_len] = '\0';
    }

    if (!GlobalRANNodeID) {
        ogs_error("No GlobalRANNodeID");
        group = NGAP_Cause_PR_protocol;
        cause = NGAP_CauseProtocol_semantic_error;
        r = ngap_send_ng_setup_failure(gnb, group, cause);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    globalGNB_ID = GlobalRANNodeID->choice.globalGNB_ID;
    if (!globalGNB_ID) {
        ogs_error("No globalGNB_ID");
        group = NGAP_Cause_PR_protocol;
        cause = NGAP_CauseProtocol_semantic_error;
        r = ngap_send_ng_setup_failure(gnb, group, cause);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!globalGNB_ID->gNB_ID) {
        ogs_error("No gNB_ID");
        group = NGAP_Cause_PR_protocol;
        cause = NGAP_CauseProtocol_semantic_error;
        r = ngap_send_ng_setup_failure(gnb, group, cause);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (globalGNB_ID->pLMNIdentity.size != sizeof(gnb->plmn_id)) {
        ogs_error("Invalid PLMNIdentity size = %d (expected %d)",
                (int)globalGNB_ID->pLMNIdentity.size,
                (int)sizeof(gnb->plmn_id));
        group = NGAP_Cause_PR_protocol;
        cause = NGAP_CauseProtocol_semantic_error;
        r = ngap_send_ng_setup_failure(gnb, group, cause);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!SupportedTAList) {
        ogs_error("No SupportedTAList");
        group = NGAP_Cause_PR_protocol;
        cause = NGAP_CauseProtocol_semantic_error;
        r = ngap_send_ng_setup_failure(gnb, group, cause);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!gnb_id_length_from_global_gnb_id(globalGNB_ID, &gnb_id_length)) {
        group = NGAP_Cause_PR_protocol;
        cause = NGAP_CauseProtocol_semantic_error;
        r = ngap_send_ng_setup_failure(gnb, group, cause);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ogs_ngap_GNB_ID_to_uint32(globalGNB_ID->gNB_ID, &gnb_id);
    ogs_debug("    IP[%s] GNB_ID[0x%x] GNB_ID_LENGTH[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb_id, gnb_id_length);

    memcpy(&gnb->plmn_id,
            globalGNB_ID->pLMNIdentity.buf, sizeof(gnb->plmn_id));
    ogs_debug("    PLMN_ID[MCC:%d MNC:%d]",
            ogs_plmn_id_mcc(&gnb->plmn_id), ogs_plmn_id_mnc(&gnb->plmn_id));

    if (PagingDRX)
        ogs_debug("    PagingDRX[%ld]", *PagingDRX);

    /* Parse Supported TA */
    for (i = 0, gnb->num_of_supported_ta_list = 0;
            i < OGS_ASN_LIST_COUNT(SupportedTAList) &&
            gnb->num_of_supported_ta_list < OGS_MAX_NUM_OF_SUPPORTED_TA;
            i++) {
        NGAP_SupportedTAItem_t *SupportedTAItem = NULL;

        if (gnb->num_of_supported_ta_list >=
                OGS_ARRAY_SIZE(gnb->supported_ta_list)) {
            ogs_error("OVERFLOW GNB->num_of_supported_ta_list "
                    "[%d:%d:%d]",
                    gnb->num_of_supported_ta_list,
                    OGS_MAX_NUM_OF_SUPPORTED_TA,
                    (int)OGS_ARRAY_SIZE(gnb->supported_ta_list));
            break;
        }

        SupportedTAItem = (NGAP_SupportedTAItem_t *)
                OGS_ASN_LIST_GET(SupportedTAList, i);
        if (!SupportedTAItem) {
            ogs_error("No SupportedTAItem");
            group = NGAP_Cause_PR_protocol;
            cause = NGAP_CauseProtocol_semantic_error;
            r = ngap_send_ng_setup_failure(gnb, group, cause);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (!SupportedTAItem->broadcastPLMNList) {
            ogs_error("No BroadcastPLMNList");
            group = NGAP_Cause_PR_protocol;
            cause = NGAP_CauseProtocol_semantic_error;
            r = ngap_send_ng_setup_failure(gnb, group, cause);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        ogs_asn_OCTET_STRING_to_uint24(&SupportedTAItem->tAC,
            &gnb->supported_ta_list[i].tac);

        ogs_debug("    TAC[%d]", gnb->supported_ta_list[i].tac.v);

        for (j = 0, gnb->supported_ta_list[i].num_of_bplmn_list = 0;
                j < OGS_ASN_LIST_COUNT(SupportedTAItem->broadcastPLMNList) &&
                gnb->supported_ta_list[i].num_of_bplmn_list <
                    OGS_MAX_NUM_OF_BPLMN;
                        j++) {

            NGAP_BroadcastPLMNItem_t *BroadcastPLMNItem = NULL;
            NGAP_PLMNIdentity_t *pLMNIdentity = NULL;

            if (gnb->supported_ta_list[i].num_of_bplmn_list >=
                    OGS_ARRAY_SIZE(gnb->supported_ta_list[i].bplmn_list)) {
                ogs_error("OVERFLOW GNB->supported_ta_list.num_of_bplmn_list "
                        "[%d:%d:%d]",
                        gnb->supported_ta_list[i].num_of_bplmn_list,
                        OGS_MAX_NUM_OF_BPLMN,
                        (int)OGS_ARRAY_SIZE(
                            gnb->supported_ta_list[i].bplmn_list));
                break;
            }

            BroadcastPLMNItem = (NGAP_BroadcastPLMNItem_t *)
                    OGS_ASN_LIST_GET(SupportedTAItem->broadcastPLMNList, j);
            if (!BroadcastPLMNItem) {
                ogs_error("No BroadcastPLMNItem");
                group = NGAP_Cause_PR_protocol;
                cause = NGAP_CauseProtocol_semantic_error;
                r = ngap_send_ng_setup_failure(gnb, group, cause);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);
                return;
            }

            pLMNIdentity = (NGAP_PLMNIdentity_t *)
                    &BroadcastPLMNItem->pLMNIdentity;
            ogs_assert(pLMNIdentity);

            if (pLMNIdentity->size != sizeof(ogs_plmn_id_t)) {
                ogs_error("Invalid PLMNIdentity size = %d (expected %d)",
                        (int)pLMNIdentity->size,
                        (int)sizeof(ogs_plmn_id_t));
                group = NGAP_Cause_PR_protocol;
                cause = NGAP_CauseProtocol_semantic_error;
                r = ngap_send_ng_setup_failure(gnb, group, cause);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);
                return;
            }

            if (!BroadcastPLMNItem->tAISliceSupportList) {
                ogs_error("No TAISliceSupportList");
                group = NGAP_Cause_PR_protocol;
                cause = NGAP_CauseProtocol_semantic_error;
                r = ngap_send_ng_setup_failure(gnb, group, cause);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);
                return;
            }

            memcpy(&gnb->supported_ta_list[i].bplmn_list[j].plmn_id,
                    pLMNIdentity->buf, sizeof(ogs_plmn_id_t));
            ogs_debug("    PLMN_ID[MCC:%d MNC:%d]",
                ogs_plmn_id_mcc(&gnb->supported_ta_list[i].
                    bplmn_list[j].plmn_id),
                ogs_plmn_id_mnc(&gnb->supported_ta_list[i].
                    bplmn_list[j].plmn_id));

            for (k = 0, gnb->supported_ta_list[i].
                            bplmn_list[j].num_of_s_nssai = 0;
                    k < OGS_ASN_LIST_COUNT(BroadcastPLMNItem->tAISliceSupportList) &&
                    gnb->supported_ta_list[i].bplmn_list[j].num_of_s_nssai <
                        OGS_MAX_NUM_OF_SLICE_SUPPORT;
                            k++) {
                NGAP_SliceSupportItem_t *SliceSupportItem = NULL;
                NGAP_S_NSSAI_t *s_NSSAI = NULL;

                if (gnb->supported_ta_list[i].bplmn_list[j].num_of_s_nssai >=
                        OGS_ARRAY_SIZE(
                            gnb->supported_ta_list[i].bplmn_list[j].s_nssai)) {
                    ogs_error("OVERFLOW GNB->supported_ta_list."
                            "bplmn_list.num_of_s_nssai [%d:%d:%d]",
                            gnb->supported_ta_list[i].bplmn_list[j].
                                num_of_s_nssai,
                            OGS_MAX_NUM_OF_SLICE_SUPPORT,
                            (int)OGS_ARRAY_SIZE(gnb->
                                supported_ta_list[i].bplmn_list[j].s_nssai));
                    break;
                }

                SliceSupportItem = (NGAP_SliceSupportItem_t *)
                        OGS_ASN_LIST_GET(BroadcastPLMNItem->tAISliceSupportList, k);
                if (!SliceSupportItem) {
                    ogs_error("No SliceSupportItem");
                    group = NGAP_Cause_PR_protocol;
                    cause = NGAP_CauseProtocol_semantic_error;
                    r = ngap_send_ng_setup_failure(gnb, group, cause);
                    ogs_expect(r == OGS_OK);
                    ogs_assert(r != OGS_ERROR);
                    return;
                }

                s_NSSAI = SliceSupportItem->s_NSSAI;
                if (!s_NSSAI) {
                    ogs_error("No S-NSSAI");
                    group = NGAP_Cause_PR_protocol;
                    cause = NGAP_CauseProtocol_semantic_error;
                    r = ngap_send_ng_setup_failure(gnb, group, cause);
                    ogs_expect(r == OGS_OK);
                    ogs_assert(r != OGS_ERROR);
                    return;
                }

                ogs_asn_OCTET_STRING_to_uint8(&s_NSSAI->sST,
                    &gnb->supported_ta_list[i].bplmn_list[j].s_nssai[k].sst);
                if (!s_NSSAI->sD) {
                    gnb->supported_ta_list[i].bplmn_list[j].s_nssai[k].sd.v =
                        OGS_S_NSSAI_NO_SD_VALUE;
                } else {
                    ogs_asn_OCTET_STRING_to_uint24(s_NSSAI->sD,
                    &gnb->supported_ta_list[i].bplmn_list[j].s_nssai[k].sd);
                }

                ogs_debug("    S_NSSAI[SST:%d SD:0x%x]",
                    gnb->supported_ta_list[i].bplmn_list[j].s_nssai[k].sst,
                    gnb->supported_ta_list[i].bplmn_list[j].s_nssai[k].sd.v);

                gnb->supported_ta_list[i].bplmn_list[j].num_of_s_nssai++;
            }

            gnb->supported_ta_list[i].num_of_bplmn_list++;
        }

        gnb->num_of_supported_ta_list++;
    }

    if (maximum_number_of_gnbs_is_reached()) {
        ogs_warn("NG-Setup failure:");
        ogs_warn("    Maximum number of gNBs reached");
        group = NGAP_Cause_PR_misc;
        cause = NGAP_CauseMisc_control_processing_overload;

        r = ngap_send_ng_setup_failure(gnb, group, cause);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    /*
     * TS38.413
     * Section 8.7.1.4 Abnormal Conditions
     *
     * If the AMF does not identify any of the PLMNs/SNPNs indicated
     * in the NG SETUP REQUEST message, it shall reject the NG Setup
     * procedure with an appropriate cause value.
     */
    if (gnb_plmn_id_is_foreign(gnb)) {
        ogs_warn("NG-Setup failure:");
        ogs_warn("    globalGNB_ID PLMN-ID is foreign");
        group = NGAP_Cause_PR_misc;
        cause = NGAP_CauseMisc_unknown_PLMN_or_SNPN;

        r = ngap_send_ng_setup_failure(gnb, group, cause);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!served_tai_is_found(gnb)) {
        ogs_warn("NG-Setup failure:");
        ogs_warn("    Cannot find Served TAI. Check 'amf.tai' configuration");
        group = NGAP_Cause_PR_misc;
        cause = NGAP_CauseMisc_unknown_PLMN_or_SNPN;

        r = ngap_send_ng_setup_failure(gnb, group, cause);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!s_nssai_is_found(gnb)) {
        ogs_warn("NG-Setup failure:");
        ogs_warn("    Cannot find S_NSSAI. "
                    "Check 'amf.plmn_support.s_nssai' configuration");
        group = NGAP_Cause_PR_radioNetwork;
        cause = NGAP_CauseRadioNetwork_slice_not_supported;

        r = ngap_send_ng_setup_failure(gnb, group, cause);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ogs_assert(OGS_OK == amf_gnb_set_gnb_id(gnb, gnb_id, gnb_id_length));

    /* Kept as received: the Global RAN Node ID of this gNB, which the AMF sends to the MB-SMF in n2MbsSmInfoList */
    {
        const BIT_STRING_t *gnb_id_bits = &globalGNB_ID->gNB_ID->choice.gNB_ID;

        memset(gnb->gnb_id_buf, 0, sizeof(gnb->gnb_id_buf));
        if (gnb_id_bits->size > 0 && gnb_id_bits->size <= sizeof(gnb->gnb_id_buf)) {
            memcpy(gnb->gnb_id_buf, gnb_id_bits->buf, gnb_id_bits->size);
            gnb->gnb_id_bit_length = gnb_id_bits->size * 8 - gnb_id_bits->bits_unused;
        } else {
            gnb->gnb_id_bit_length = 0;
        }
    }

    close_earlier_associations(gnb);

    gnb->state.ng_setup_success = true;
    r = ngap_send_ng_setup_response(gnb);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);

    /* TS 23.527 V18.6.0 cl. 8.3.2.2 step 3: "The AMF detects that the NG-RAN has restarted (e.g. upon receiving NG Setup
     * Request message)" */
    amf_namf_handle_mbs_broadcast_ng_setup(gnb);
}

/* TS 23.501 V19.9.0 clause 5.35A.6: “The 'Additional ULI' is the ULI of the IAB-UE.” Without it the UE has left the MBSR.
 *
 * The location of the MBSR that serves a UE is an extension of the NR user location information: the Mobile IAB-MT User
 * Location Information, which TS 38.413 V19.4.0 clause 9.3.1.16 describes as: “Indicates the user location information of a
 * mobile IAB-MT, which is co-located with the mobile IAB-DU which serves the UE.” It is taken before the Additional ULI,
 * which that clause describes as: “Indicates the Additional User Location Information for a UE served by a WAB-gNB.” The
 * Additional ULI is the location of the UE only if the NG-RAN node does not give the other one. None is none. */
void ngap_additional_uli_from_asn(
        const NGAP_UserLocationInformationNR_t *nr, amf_additional_uli_t *uli)
{
    const NGAP_ProtocolExtensionContainer_14713P459_t *extensions;
    int i;

    ogs_assert(nr);
    ogs_assert(uli);

    memset(uli, 0, sizeof(*uli));
    extensions = (const NGAP_ProtocolExtensionContainer_14713P459_t *)nr->iE_Extensions;
    if (!extensions)
        return;

    for (i = 0; i < extensions->list.count; i++) {
        const NGAP_UserLocationInformationNR_ExtIEs_t *ie = extensions->list.array[i];
        const NGAP_MobileIAB_MTUserLocationInformation_t *mobile_iab_mt;

        if (!ie || ie->id != NGAP_ProtocolIE_ID_id_MobileIAB_MTUserLocationInformation ||
                ie->extensionValue.present !=
                    NGAP_UserLocationInformationNR_ExtIEs__extensionValue_PR_MobileIAB_MTUserLocationInformation)
            continue;
        mobile_iab_mt = ie->extensionValue.choice.MobileIAB_MTUserLocationInformation;
        if (!mobile_iab_mt || !mobile_iab_mt->nRCGI || !mobile_iab_mt->tAI)
            continue;

        ogs_ngap_ASN_to_nr_cgi(mobile_iab_mt->nRCGI, &uli->cgi);
        ogs_ngap_ASN_to_5gs_tai(mobile_iab_mt->tAI, &uli->tai);
        uli->present = true;
        return;
    }

    for (i = 0; i < extensions->list.count; i++) {
        const NGAP_UserLocationInformationNR_ExtIEs_t *ie = extensions->list.array[i];
        const NGAP_AdditionalULI_t *additional;

        if (!ie || ie->id != NGAP_ProtocolIE_ID_id_AdditionalULI ||
                ie->extensionValue.present !=
                    NGAP_UserLocationInformationNR_ExtIEs__extensionValue_PR_AdditionalULI)
            continue;
        additional = ie->extensionValue.choice.AdditionalULI;
        if (!additional || !additional->nRCGI || !additional->tAI)
            continue;

        ogs_ngap_ASN_to_nr_cgi(additional->nRCGI, &uli->cgi);
        ogs_ngap_ASN_to_5gs_tai(additional->tAI, &uli->tai);
        uli->present = true;
        return;
    }
}

void ngap_handle_initial_ue_message(amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i, r;
    char buf[OGS_ADDRSTRLEN];

    ran_ue_t *ran_ue = NULL;
    amf_ue_t *amf_ue = NULL;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_InitialUEMessage_t *InitialUEMessage = NULL;

    NGAP_InitialUEMessage_IEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_NAS_PDU_t *NAS_PDU = NULL;
    NGAP_UserLocationInformation_t *UserLocationInformation = NULL;
    NGAP_UserLocationInformationNR_t *UserLocationInformationNR = NULL;
    NGAP_FiveG_S_TMSI_t *FiveG_S_TMSI = NULL;
    NGAP_UEContextRequest_t *UEContextRequest = NULL;
    NGAP_MobileIABNodeIndication_t *MobileIABNodeIndication = NULL;
    NGAP_NPN_AccessInformation_t *NPNAccessInformation = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);
    InitialUEMessage = initiatingMessage->value.choice.InitialUEMessage;
    ogs_assert(InitialUEMessage);

    ogs_info("InitialUEMessage");

    for (i = 0; i < OGS_ASN_LIST_COUNT(InitialUEMessage->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(InitialUEMessage->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_NAS_PDU:
            NAS_PDU = ie->value.choice.NAS_PDU;
            break;
        case NGAP_ProtocolIE_ID_id_UserLocationInformation:
            UserLocationInformation = ie->value.choice.UserLocationInformation;
            break;
        case NGAP_ProtocolIE_ID_id_FiveG_S_TMSI:
            FiveG_S_TMSI = ie->value.choice.FiveG_S_TMSI;
            break;
        case NGAP_ProtocolIE_ID_id_UEContextRequest:
            UEContextRequest = ie->value.choice.UEContextRequest;
            break;
        case NGAP_ProtocolIE_ID_id_MobileIABNodeIndication:
            MobileIABNodeIndication = ie->value.choice.MobileIABNodeIndication;
            break;
        case NGAP_ProtocolIE_ID_id_NPN_AccessInformation:
            NPNAccessInformation = ie->value.choice.NPN_AccessInformation;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    if (!RAN_UE_NGAP_ID) {
        ogs_error("No RAN_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, NULL, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ran_ue = ran_ue_find_by_ran_ue_ngap_id(gnb, *RAN_UE_NGAP_ID);
    if (ran_ue) {
        uint64_t *amf_ue_ngap_id = NULL;

        /*
         * 3GPP TS 38.413 clause 10.4 (Handling of AP ID):
         *
         * The RAN UE NGAP ID assigned in an INITIAL UE MESSAGE shall be
         * unique within the NG-RAN node. If the NG-RAN node reuses an
         * already-active RAN UE NGAP ID in a new INITIAL UE MESSAGE
         * instead of using the UPLINK NAS TRANSPORT procedure, the AMF
         * shall detect this as a logical error and respond with an
         * ERROR INDICATION message.
         *
         * The existing UE context shall NOT be released or modified -
         * this is mandatory; otherwise a malformed/duplicated
         * INITIAL UE MESSAGE from the NG-RAN could tear down a
         * legitimate active UE NG context.
         */
        ogs_error("Duplicate RAN_UE_NGAP_ID [%lld] in InitialUEMessage "
                "(existing AMF_UE_NGAP_ID [%lld]); "
                "sending ERROR INDICATION",
                (long long)*RAN_UE_NGAP_ID,
                (long long)ran_ue->amf_ue_ngap_id);

        if (ran_ue->amf_ue_ngap_id != INVALID_UE_NGAP_ID)
            amf_ue_ngap_id = &ran_ue->amf_ue_ngap_id;

        r = ngap_send_error_indication(gnb,
                &ran_ue->ran_ue_ngap_id, amf_ue_ngap_id,
                NGAP_Cause_PR_protocol,
                NGAP_CauseProtocol_message_not_compatible_with_receiver_state);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ran_ue = ran_ue_add(gnb, *RAN_UE_NGAP_ID);
    if (ran_ue == NULL) {
        r = ngap_send_error_indication(gnb, NULL, NULL,
                NGAP_Cause_PR_misc,
                NGAP_CauseMisc_control_processing_overload);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    /* The UE is a mobile IAB node (an MBSR) when the NG-RAN node says so.
     * Basis: 3GPP TS 38.413 V19.4.0, clause 8.6.1.2. */
    ran_ue->mobile_iab_node = MobileIABNodeIndication != NULL;

    /* Find AMF_UE if 5G-S_TMSI included */
    if (FiveG_S_TMSI) {
        ogs_nas_5gs_guti_t nas_guti;
        uint8_t region;
        uint16_t set;
        uint8_t pointer;
        uint32_t m_tmsi;

        memset(&nas_guti, 0, sizeof(ogs_nas_5gs_guti_t));

        /* Use the first configured plmn_id and mme group id */
        ogs_nas_from_plmn_id(&nas_guti.nas_plmn_id,
                &amf_self()->served_guami[0].plmn_id);
        region = amf_self()->served_guami[0].amf_id.region;

        /* Getting from 5G-S_TMSI */
        ogs_ngap_AMFSetID_to_uint16(&FiveG_S_TMSI->aMFSetID, &set);
        ogs_ngap_AMFPointer_to_uint8(&FiveG_S_TMSI->aMFPointer, &pointer);

        ogs_amf_id_build(&nas_guti.amf_id, region, set, pointer);

        /* size must be 4 */
        ogs_asn_OCTET_STRING_to_uint32(&FiveG_S_TMSI->fiveG_TMSI, &m_tmsi);
        nas_guti.m_tmsi = m_tmsi;

        amf_ue = amf_ue_find_by_guti(&nas_guti);
        if (!amf_ue) {
            ogs_info("Unknown UE by 5G-S_TMSI[AMF_ID:0x%x,M_TMSI:0x%x]",
                ogs_amf_id_hexdump(&nas_guti.amf_id), nas_guti.m_tmsi);
        } else {
            ogs_info("[%s]    5G-S_TMSI[AMF_ID:0x%x,M_TMSI:0x%x]",
                    AMF_UE_HAVE_SUCI(amf_ue) ? amf_ue->suci : "Unknown ID",
                    ogs_amf_id_hexdump(&amf_ue->current.guti.amf_id),
                    amf_ue->current.guti.m_tmsi);
        }
    }

    if (!UserLocationInformation) {
        ogs_error("No UserLocationInformation");
        r = ngap_send_error_indication(gnb, &ran_ue->ran_ue_ngap_id, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (UserLocationInformation->present !=
            NGAP_UserLocationInformation_PR_userLocationInformationNR) {
        ogs_error("Not implemented UserLocationInformation[%d]",
                UserLocationInformation->present);
        r = ngap_send_error_indication(gnb, &ran_ue->ran_ue_ngap_id, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_unspecified);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!NAS_PDU) {
        ogs_error("No NAS_PDU");
        r = ngap_send_error_indication(gnb, &ran_ue->ran_ue_ngap_id, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    UserLocationInformationNR =
        UserLocationInformation->choice.userLocationInformationNR;
    if (!UserLocationInformationNR || !UserLocationInformationNR->nR_CGI ||
            !UserLocationInformationNR->tAI) {
        ogs_error("No UserLocationInformationNR");
        r = ngap_send_error_indication(gnb, &ran_ue->ran_ue_ngap_id, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    /*
     * If the message is malformed, do not replace the old NG context
     * or associate this RAN UE with the AMF UE.
     */
    if (amf_ue) {
        /* If NAS(amf_ue_t) has already been associated with
         * older NG(ran_ue_t) context */
        if (CM_CONNECTED(amf_ue)) {
/*
 * Issue #2786
 *
 * In cases where the UE sends an Integrity Un-Protected Registration
 * Request or Service Request, there is an issue of sending
 * a UEContextReleaseCommand for the OLD RAN Context.
 *
 * For example, if the UE switchs off and power-on after
 * the first connection, the 5G Core sends a UEContextReleaseCommand.
 *
 * However, since there is no RAN context for this on the gNB,
 * the gNB does not send a UEContextReleaseComplete,
 * so the deletion of the RAN Context does not function properly.
 *
 * To solve this problem, the 5G Core has been modified to implicitly
 * delete the RAN Context instead of sending a UEContextReleaseCommand.
 */
            HOLDING_NG_CONTEXT(amf_ue);
        }
        amf_ue_associate_ran_ue(amf_ue, ran_ue);

        /*
         * TS 24.501
         * 5.3.7 Handling of the periodic registration update timer
         *
         * The mobile reachable timer shall be stopped
         * when a NAS signalling connection is established for the UE.
         * The implicit de-registration timer shall be stopped
         * when a NAS signalling connection is established for the UE.
         */
        CLEAR_AMF_UE_TIMER(amf_ue->mobile_reachable);
        CLEAR_AMF_UE_TIMER(amf_ue->implicit_deregistration);
    }

    ogs_ngap_ASN_to_nr_cgi(
            UserLocationInformationNR->nR_CGI, &ran_ue->saved.nr_cgi);
    ran_ue->saved.nr_cgi_gnb_id_length = gnb->gnb_id_length;
    ogs_ngap_ASN_to_5gs_tai(
            UserLocationInformationNR->tAI, &ran_ue->saved.nr_tai);
    ngap_additional_uli_from_asn(
            UserLocationInformationNR, &ran_ue->saved.additional_uli);

    /* The CAG Identifier(s) of the cell give the AMF the access control of the UE (a cell without any is a non-CAG cell).
     * Basis: 3GPP TS 23.501 V19.9.0, clause 5.30.3.4. */
    ran_ue->saved.num_of_cag_id = 0;
    if (NPNAccessInformation &&
            NPNAccessInformation->present == NGAP_NPN_AccessInformation_PR_pNI_NPN_Access_Information &&
            NPNAccessInformation->choice.pNI_NPN_Access_Information) {
        NGAP_CellCAGList_t *CellCAGList = NPNAccessInformation->choice.pNI_NPN_Access_Information;

        for (i = 0; i < CellCAGList->list.count; i++) {
            if (ran_ue->saved.num_of_cag_id >= AMF_MAX_NUM_OF_CELL_CAG_ID) {
                ogs_error("Ignore CAG-ID; max %d reached", AMF_MAX_NUM_OF_CELL_CAG_ID);
                break;
            }
            ogs_asn_BIT_STRING_to_uint32(CellCAGList->list.array[i],
                    &ran_ue->saved.cag_id[ran_ue->saved.num_of_cag_id]);
            ran_ue->saved.num_of_cag_id++;
        }
    }

    ogs_info("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] "
            "TAC[%d] CellID[0x%llx]",
        (long long)ran_ue->ran_ue_ngap_id, (long long)ran_ue->amf_ue_ngap_id,
        ran_ue->saved.nr_tai.tac.v, (long long)ran_ue->saved.nr_cgi.cell_id);

    if (UEContextRequest) {
        if (*UEContextRequest == NGAP_UEContextRequest_requested) {
            ran_ue->ue_context_requested = true;
        }
    }

    ogs_expect(OGS_OK == ngap_send_to_nas(
                ran_ue, NGAP_ProcedureCode_id_InitialUEMessage, NAS_PDU));
}

void ngap_handle_uplink_nas_transport(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r;

    amf_ue_t *amf_ue = NULL;
    ran_ue_t *ran_ue = NULL;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_UplinkNASTransport_t *UplinkNASTransport = NULL;

    NGAP_UplinkNASTransport_IEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_NAS_PDU_t *NAS_PDU = NULL;
    NGAP_UserLocationInformation_t *UserLocationInformation = NULL;
    NGAP_UserLocationInformationNR_t *UserLocationInformationNR = NULL;

    ogs_5gs_tai_t nr_tai;
    int served_tai_index = 0;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);
    UplinkNASTransport = initiatingMessage->value.choice.UplinkNASTransport;
    ogs_assert(UplinkNASTransport);

    ogs_debug("UplinkNASTransport");

    for (i = 0; i < OGS_ASN_LIST_COUNT(UplinkNASTransport->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(UplinkNASTransport->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_NAS_PDU:
            NAS_PDU = ie->value.choice.NAS_PDU;
            break;
        case NGAP_ProtocolIE_ID_id_UserLocationInformation:
            UserLocationInformation = ie->value.choice.UserLocationInformation;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    ran_ue = ngap_find_ran_ue_by_message_ue_ids(
            gnb, AMF_UE_NGAP_ID, RAN_UE_NGAP_ID);
    if (!ran_ue) {
        ogs_error("%s: Failed to find RAN UE by NGAP UE IDs", __func__);
        return;
    }

    amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);
    if (!amf_ue) {
        /*
         * Stale NG-RAN context. Dominant trigger: HOLDING_NG_CONTEXT
         * clears ran_ue->amf_ue_id when a newer NG-connection arrives
         * for the same NAS UE; the held ran_ue stays in the pool until
         * CLEAR_NG_CONTEXT fires after Security Mode Complete on the
         * new connection (per TS 23.502 §4.2.6: "after successfully
         * authenticating the UE, the AMF releases the old NAS
         * signalling connection"). If the gNB sends a stale message
         * on the held IDs during that window, sending
         * UEContextReleaseCommand here - instead of Error Indication
         * with the misleading cause unknown-local-UE-NGAP-ID, since
         * the AMF actually knows the ID and just cleared the amf_ue
         * back-link - lets the gNB promptly release its end of the
         * stale RAN context. Mirrors the existing handling in
         * ngap_handle_ue_context_release_request().
         */
        ogs_error("UplinkNASTransport on stale NG context "
                "[AMF_UE_NGAP_ID:%lld] - sending UEContextReleaseCommand",
                (long long)ran_ue->amf_ue_ngap_id);
        r = ngap_send_ran_ue_context_release_command(ran_ue,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unspecified,
                NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE, 0);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!UserLocationInformation) {
        ogs_error("No UserLocationInformation");
        r = ngap_send_error_indication(gnb, &ran_ue->ran_ue_ngap_id, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (UserLocationInformation->present !=
            NGAP_UserLocationInformation_PR_userLocationInformationNR) {
        ogs_error("Not implemented UserLocationInformation[%d]",
                UserLocationInformation->present);
        r = ngap_send_error_indication(gnb, &ran_ue->ran_ue_ngap_id, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_unspecified);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!NAS_PDU) {
        ogs_error("No NAS_PDU");
        r = ngap_send_error_indication(
                gnb, &ran_ue->ran_ue_ngap_id, &ran_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    UserLocationInformationNR =
        UserLocationInformation->choice.userLocationInformationNR;
    if (!UserLocationInformationNR || !UserLocationInformationNR->nR_CGI ||
            !UserLocationInformationNR->tAI) {
        ogs_error("No UserLocationInformationNR");
        r = ngap_send_error_indication(
                gnb, &ran_ue->ran_ue_ngap_id, &ran_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    ogs_ngap_ASN_to_5gs_tai(UserLocationInformationNR->tAI, &nr_tai);

    served_tai_index = amf_find_served_tai(&nr_tai);
    if (served_tai_index < 0) {
        ogs_error("Cannot find Served TAI[PLMN_ID:%06x,TAC:%d]",
            ogs_plmn_id_hexdump(&nr_tai.plmn_id), nr_tai.tac.v);
        r = ngap_send_error_indication(
                gnb, &ran_ue->ran_ue_ngap_id, &ran_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_protocol,
                NGAP_CauseProtocol_message_not_compatible_with_receiver_state);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    ogs_debug("    SERVED_TAI_INDEX[%d]", served_tai_index);

    ogs_ngap_ASN_to_nr_cgi(
            UserLocationInformationNR->nR_CGI, &ran_ue->saved.nr_cgi);
    ran_ue->saved.nr_cgi_gnb_id_length = gnb->gnb_id_length;
    ogs_ngap_ASN_to_5gs_tai(
            UserLocationInformationNR->tAI, &ran_ue->saved.nr_tai);
    ngap_additional_uli_from_asn(
            UserLocationInformationNR, &ran_ue->saved.additional_uli);

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] "
            "TAC[%d] CellID[0x%llx]",
        (long long)ran_ue->ran_ue_ngap_id, (long long)ran_ue->amf_ue_ngap_id,
        ran_ue->saved.nr_tai.tac.v, (long long)ran_ue->saved.nr_cgi.cell_id);

    /* Copy NR-TAI/NR-CGI from ran_ue */
    memcpy(&amf_ue->nr_tai, &ran_ue->saved.nr_tai, sizeof(ogs_5gs_tai_t));
    memcpy(&amf_ue->nr_cgi, &ran_ue->saved.nr_cgi, sizeof(ogs_nr_cgi_t));
    amf_ue->nr_cgi_gnb_id_length = ran_ue->saved.nr_cgi_gnb_id_length;
    amf_ue->additional_uli = ran_ue->saved.additional_uli;
    amf_evts_ue_location_changed(amf_ue);

    ogs_expect(OGS_OK == ngap_send_to_nas(
                ran_ue, NGAP_ProcedureCode_id_UplinkNASTransport, NAS_PDU));
}

void ngap_handle_ue_radio_capability_info_indication(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r;

    ran_ue_t *ran_ue = NULL;
    amf_ue_t *amf_ue = NULL;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_UERadioCapabilityInfoIndication_t
        *UERadioCapabilityInfoIndication = NULL;

    NGAP_UERadioCapabilityInfoIndicationIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_UERadioCapability_t *UERadioCapability = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);
    UERadioCapabilityInfoIndication = initiatingMessage->value.choice.UERadioCapabilityInfoIndication;
    ogs_assert(UERadioCapabilityInfoIndication);

    ogs_debug("UERadioCapabilityInfoIndication");

    for (i = 0;
            i < OGS_ASN_LIST_COUNT(UERadioCapabilityInfoIndication->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(UERadioCapabilityInfoIndication->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_UERadioCapability:
            UERadioCapability = ie->value.choice.UERadioCapability;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    ran_ue = ngap_find_ran_ue_by_message_ue_ids(
            gnb, AMF_UE_NGAP_ID, RAN_UE_NGAP_ID);
    if (!ran_ue) {
        ogs_error("%s: Failed to find RAN UE by NGAP UE IDs", __func__);
        return;
    }

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    if (!UERadioCapability) {
        ogs_error("No UERadioCapability");
        r = ngap_send_error_indication(
                gnb, &ran_ue->ran_ue_ngap_id, &ran_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);
    if (amf_ue)
        OGS_ASN_STORE_DATA(&amf_ue->ueRadioCapability, UERadioCapability);
}

void ngap_handle_initial_context_setup_response(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r;

    amf_ue_t *amf_ue = NULL;
    ran_ue_t *ran_ue = NULL;
    amf_sess_t *sess = NULL;
    amf_nsmf_pdusession_sm_context_param_t param;

    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_InitialContextSetupResponse_t *InitialContextSetupResponse = NULL;

    NGAP_InitialContextSetupResponseIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_PDUSessionResourceSetupListCxtRes_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceSetupItemCxtRes_t *PDUSessionItem = NULL;
    OCTET_STRING_t *transfer = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    successfulOutcome = message->choice.successfulOutcome;
    ogs_assert(successfulOutcome);
    InitialContextSetupResponse = successfulOutcome->value.choice.InitialContextSetupResponse;
    ogs_assert(InitialContextSetupResponse);

    ogs_debug("InitialContextSetupResponse");

    for (i = 0; i < OGS_ASN_LIST_COUNT(InitialContextSetupResponse->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(InitialContextSetupResponse->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_PDUSessionResourceSetupListCxtRes:
            PDUSessionList = ie->value.choice.PDUSessionResourceSetupListCxtRes;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    ran_ue = ngap_find_ran_ue_by_message_ue_ids(
            gnb, AMF_UE_NGAP_ID, RAN_UE_NGAP_ID);
    if (!ran_ue) {
        ogs_error("%s: Failed to find RAN UE by NGAP UE IDs", __func__);
        return;
    }

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    ran_ue->initial_context_setup_response_received = true;

    amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);
    if (!amf_ue) {
        /*
         * Stale NG-RAN context - see ngap_handle_uplink_nas_transport()
         * for the rationale. Send UEContextReleaseCommand so the gNB
         * cleans up its end of the stale RAN context.
         */
        ogs_error("InitialContextSetupResponse on stale NG context "
                "[AMF_UE_NGAP_ID:%lld] - sending UEContextReleaseCommand",
                (long long)ran_ue->amf_ue_ngap_id);
        r = ngap_send_ran_ue_context_release_command(ran_ue,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unspecified,
                NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE, 0);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    for (i = 0; PDUSessionList && i < OGS_ASN_LIST_COUNT(PDUSessionList); i++) {
        PDUSessionItem = (NGAP_PDUSessionResourceSetupItemCxtRes_t *)
            OGS_ASN_LIST_GET(PDUSessionList, i);

        if (!PDUSessionItem) {
            ogs_error("No PDUSessionResourceSetupItemCxtRes");
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        transfer = &PDUSessionItem->pDUSessionResourceSetupResponseTransfer;
        if (!transfer) {
            ogs_error("No PDUSessionResourceSetupResponseTransfer");
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (PDUSessionItem->pDUSessionID ==
                OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED) {
            ogs_error("PDU Session Identity is unassigned");
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        sess = amf_sess_find_by_psi(amf_ue, PDUSessionItem->pDUSessionID);
        if (!sess) {
            ogs_error("Cannot find PDU Session ID [%d]",
                    (int)PDUSessionItem->pDUSessionID);
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_radioNetwork,
                    NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (!SESSION_CONTEXT_IN_SMF(sess)) {
            ogs_error("Session Context is not in SMF [%d]",
                    (int)PDUSessionItem->pDUSessionID);
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_radioNetwork,
                    NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        ogs_debug("    SUPI[%s] PSI[%d] OLD ACTIVATED[0x%x]",
                amf_ue->supi, sess->psi, ran_ue->psimask.activated);
        ran_ue->psimask.activated |= ((1 << sess->psi));
        ogs_debug("    NEW ACTIVATED[0x%x]", ran_ue->psimask.activated);

        memset(&param, 0, sizeof(param));
        param.n2smbuf = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
        ogs_assert(param.n2smbuf);
        param.n2SmInfoType = OpenAPI_n2_sm_info_type_PDU_RES_SETUP_RSP;
        ogs_pkbuf_put_data(param.n2smbuf, transfer->buf, transfer->size);

        r = amf_sess_sbi_discover_and_send(
                OpenAPI_service_name_nsmf_pdusession, NULL,
                amf_nsmf_pdusession_build_update_sm_context,
                ran_ue, sess, AMF_UPDATE_SM_CONTEXT_ACTIVATED, &param);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        ogs_pkbuf_free(param.n2smbuf);
    }

    /*
     * TS24.501
     * 5.4.4 Generic UE configuration update procedure
     * 5.4.4.1 General
     *
     * This procedure shall be initiated by the network to assign
     * a new 5G-GUTI to the UE after a successful service request
     * procedure invoked as a response to a paging request
     * from the network and before the release of the N1 NAS signalling
     * connection.
     */
    if (DOWNLINK_SIGNALLING_PENDING(amf_ue) == true) {
        /*
         * TS24.501
         * 5.4.4 Generic UE configuration update procedure
         * 5.4.4.1 General
         *
         * If the service request procedure was triggered
         * due to 5GSM downlink signalling pending, the procedure
         * for assigning a new 5G-GUTI can be initiated by the network
         * after the transport of the 5GSM downlink signalling.
         */
        ogs_list_for_each(&amf_ue->sess_list, sess) {
            /* There is no Downlink Signalling Pending in this sesssion */
            if (sess->gsm_message.type == 0) continue;

            switch (sess->gsm_message.type) {
            case OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND:
                r = nas_send_pdu_session_modification_command(sess,
                            sess->gsm_message.n1buf, sess->gsm_message.n2buf);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);

                /* n1buf is de-allocated
                 * in gmm_build_dl_nas_transport() */
                sess->gsm_message.n1buf = NULL;
                /* n2buf is de-allocated
                 * in ngap_build_pdu_session_resource_modify_request() */
                sess->gsm_message.n2buf = NULL;

                AMF_SESS_CLEAR_5GSM_MESSAGE(sess);

                break;
            case OGS_NAS_5GS_PDU_SESSION_RELEASE_COMMAND:
                r = nas_send_pdu_session_release_command(sess,
                            sess->gsm_message.n1buf, sess->gsm_message.n2buf);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);

                /* n1buf is de-allocated
                 * in gmm_build_dl_nas_transport() */
                sess->gsm_message.n1buf = NULL;
                /* n2buf is de-allocated
                 * in ngap_build_pdu_session_resource_modify_request() */
                sess->gsm_message.n2buf = NULL;

                AMF_SESS_CLEAR_5GSM_MESSAGE(sess);

                break;
            default:
                ogs_fatal("Unknown GSM Message Type[%d]",
                        sess->gsm_message.type);
                ogs_assert_if_reached();
            }
        }
    } else if (PAGING_ONGOING(amf_ue) == true) {
        gmm_configuration_update_command_param_t param;

        /*
         * TS24.501
         * 5.3.3 Temporary identities
         *
         * The AMF shall assign a new 5G-GUTI for a particular UE:
         *
         * a) during a successful initial registration procedure;
         * b) during a successful registration procedure
         *    for mobility registration update; and
         * c) after a successful service request procedure invoked
         *    as a response to a paging request from the network and
         *    before the release of the N1 NAS signalling connection
         *    as specified in subclause 5.4.4.1.
         *
         * The AMF should assign a new 5G-GUTI for a particular UE
         * during a successful registration procedure
         * for periodic registration update.
         *
         * The AMF may assign a new 5G-GUTI at any time for a particular UE
         * by performing the generic UE configuration update procedure.
         */
        amf_ue_new_guti(amf_ue);

        memset(&param, 0, sizeof(param));
        param.acknowledgement_requested = 1;
        param.guti = 1;
        r = nas_5gs_send_configuration_update_command(amf_ue, &param);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        AMF_UE_CLEAR_PAGING_INFO(amf_ue);
    }
}

void ngap_handle_initial_context_setup_failure(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r, old_xact_count = 0, new_xact_count = 0;

    ran_ue_t *ran_ue = NULL;
    amf_ue_t *amf_ue = NULL;

    NGAP_UnsuccessfulOutcome_t *unsuccessfulOutcome = NULL;
    NGAP_InitialContextSetupFailure_t *InitialContextSetupFailure = NULL;

    NGAP_InitialContextSetupFailureIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_Cause_t *Cause = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    unsuccessfulOutcome = message->choice.unsuccessfulOutcome;
    ogs_assert(unsuccessfulOutcome);
    InitialContextSetupFailure = unsuccessfulOutcome->value.choice.InitialContextSetupFailure;
    ogs_assert(InitialContextSetupFailure);

    ogs_debug("InitialContextSetupFailure");

    for (i = 0; i < OGS_ASN_LIST_COUNT(InitialContextSetupFailure->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(InitialContextSetupFailure->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_Cause:
            Cause = ie->value.choice.Cause;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    ran_ue = ngap_find_ran_ue_by_message_ue_ids(
            gnb, AMF_UE_NGAP_ID, RAN_UE_NGAP_ID);
    if (!ran_ue) {
        ogs_error("%s: Failed to find RAN UE by NGAP UE IDs", __func__);
        return;
    }

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    if (!Cause) {
        ogs_error("No Cause");
        r = ngap_send_error_indication(
                gnb, &ran_ue->ran_ue_ngap_id, &ran_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    ogs_debug("    Cause[Group:%d Cause:%d]",
            Cause->present, (int)Cause->choice.radioNetwork);

    /*
     * 19.2.2.3 in Spec 36.300
     *
     * In case of failure, RAN and AMF behaviours are not mandated.
     *
     * Both implicit release (local release at each node) and
     * explicit release (AMF-initiated UE Context Release procedure)
     * may in principle be adopted. The RAN should ensure
     * that no hanging resources remain at the RAN.
     */
    amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);
    if (amf_ue) {
        /*
         * if T3550 is running, Registration complete will be sent.
         * So, we need to clear all the timer at this point.
         */
        CLEAR_AMF_UE_ALL_TIMERS(amf_ue);

        old_xact_count = amf_sess_xact_count(amf_ue);

        ran_ue->deactivation.group = NGAP_Cause_PR_nas;
        ran_ue->deactivation.cause = NGAP_CauseNas_normal_release;

        amf_sbi_send_deactivate_all_sessions(
                ran_ue, amf_ue, AMF_UPDATE_SM_CONTEXT_DEACTIVATED,
                Cause->present, (int)Cause->choice.radioNetwork);

        new_xact_count = amf_sess_xact_count(amf_ue);
    }

    if (old_xact_count == new_xact_count) {
        r = ngap_send_ran_ue_context_release_command(ran_ue,
                NGAP_Cause_PR_nas, NGAP_CauseNas_normal_release,
                NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE, 0);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
    }
}

void ngap_handle_ue_context_modification_response(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;
    char buf[OGS_ADDRSTRLEN];
    uint64_t amf_ue_ngap_id;

    ran_ue_t *ran_ue = NULL;

    NGAP_SuccessfulOutcome_t *SuccessfulOutcome = NULL;
    NGAP_UEContextModificationResponse_t *UEContextModificationResponse = NULL;

    NGAP_UEContextModificationResponseIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    SuccessfulOutcome = message->choice.successfulOutcome;
    ogs_assert(SuccessfulOutcome);
    UEContextModificationResponse = SuccessfulOutcome->value.choice.UEContextModificationResponse;
    ogs_assert(UEContextModificationResponse);

    ogs_warn("UEContextModificationResponse");

    for (i = 0; i < OGS_ASN_LIST_COUNT(UEContextModificationResponse->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(UEContextModificationResponse->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    if (AMF_UE_NGAP_ID) {

        if (asn_INTEGER2uint64(AMF_UE_NGAP_ID, &amf_ue_ngap_id) != 0) {
            ogs_warn("Invalid AMF_UE_NGAP_ID");
        }

        if (amf_ue_ngap_id > MAX_AMF_UE_NGAP_ID) {
            ogs_warn("Overflow AMF_UE_NGAP_ID(2^40-1, 0xffffffffff) "
                    "[0x%llx]", (long long)amf_ue_ngap_id);
        }

        ran_ue = ran_ue_find_by_amf_ue_ngap_id(amf_ue_ngap_id);
        if (!ran_ue)
            ogs_warn("No RAN UE Context : AMF_UE_NGAP_ID[%lld]",
                    (long long)amf_ue_ngap_id);

    } else if (RAN_UE_NGAP_ID) {
        ran_ue = ran_ue_find_by_ran_ue_ngap_id(gnb, *RAN_UE_NGAP_ID);
        if (!ran_ue)
            ogs_warn("No RAN UE Context : RAN_UE_NGAP_ID[%d]",
                    (int)*RAN_UE_NGAP_ID);
    }
}

void ngap_handle_ue_context_modification_failure(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;
    char buf[OGS_ADDRSTRLEN];
    uint64_t amf_ue_ngap_id;

    ran_ue_t *ran_ue = NULL;

    NGAP_UnsuccessfulOutcome_t *UnsuccessfulOutcome = NULL;
    NGAP_UEContextModificationFailure_t *UEContextModificationFailiure = NULL;

    NGAP_UEContextModificationFailureIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_Cause_t *Cause = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    UnsuccessfulOutcome = message->choice.unsuccessfulOutcome;
    ogs_assert(UnsuccessfulOutcome);
    UEContextModificationFailiure = UnsuccessfulOutcome->value.choice.UEContextModificationFailure;
    ogs_assert(UEContextModificationFailiure);

    ogs_warn("UEContextModificationFailiure");

    for (i = 0; i < OGS_ASN_LIST_COUNT(UEContextModificationFailiure->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(UEContextModificationFailiure->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_Cause:
            Cause = ie->value.choice.Cause;
            break;
        default:
            break;
        }
    }

    ogs_warn("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    if (AMF_UE_NGAP_ID) {

        if (asn_INTEGER2uint64(AMF_UE_NGAP_ID, &amf_ue_ngap_id) != 0) {
            ogs_warn("Invalid AMF_UE_NGAP_ID");
        }

        if (amf_ue_ngap_id > MAX_AMF_UE_NGAP_ID) {
            ogs_warn("Overflow AMF_UE_NGAP_ID(2^40-1, 0xffffffffff) "
                    "[0x%llx]", (long long)amf_ue_ngap_id);
        }

        ran_ue = ran_ue_find_by_amf_ue_ngap_id(amf_ue_ngap_id);
        if (!ran_ue)
            ogs_warn("No RAN UE Context : AMF_UE_NGAP_ID[%lld]",
                    (long long)amf_ue_ngap_id);
        else
            ogs_warn("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
                    (long long)ran_ue->ran_ue_ngap_id,
                    (long long)ran_ue->amf_ue_ngap_id);

    } else if (RAN_UE_NGAP_ID) {
        ran_ue = ran_ue_find_by_ran_ue_ngap_id(gnb, *RAN_UE_NGAP_ID);
        if (!ran_ue)
            ogs_warn("No RAN UE Context : RAN_UE_NGAP_ID[%d]",
                    (int)*RAN_UE_NGAP_ID);
        else
            ogs_warn("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
                    (long long)ran_ue->ran_ue_ngap_id,
                    (long long)ran_ue->amf_ue_ngap_id);
    }

    if (Cause) {
        ogs_warn("    Cause[Group:%d Cause:%d]",
                Cause->present, (int)Cause->choice.radioNetwork);
    }
}


void ngap_handle_ue_context_release_request(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i, r;
    char buf[OGS_ADDRSTRLEN];
    uint64_t amf_ue_ngap_id;

    ran_ue_t *ran_ue = NULL;
    amf_ue_t *amf_ue = NULL;
    amf_sess_t *sess = NULL;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_UEContextReleaseRequest_t *UEContextReleaseRequest = NULL;

    NGAP_UEContextReleaseRequest_IEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_PDUSessionResourceListCxtRelReq_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceItemCxtRelReq_t *PDUSessionItem = NULL;
    NGAP_Cause_t *Cause = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);
    UEContextReleaseRequest = initiatingMessage->value.choice.UEContextReleaseRequest;
    ogs_assert(UEContextReleaseRequest);

    ogs_debug("UEContextReleaseRequest");

    for (i = 0; i < OGS_ASN_LIST_COUNT(UEContextReleaseRequest->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(UEContextReleaseRequest->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_PDUSessionResourceListCxtRelReq:
            PDUSessionList = ie->value.choice.PDUSessionResourceListCxtRelReq;
            break;
        case NGAP_ProtocolIE_ID_id_Cause:
            Cause = ie->value.choice.Cause;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    if (!AMF_UE_NGAP_ID) {
        ogs_error("No AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (asn_INTEGER2uint64(AMF_UE_NGAP_ID, &amf_ue_ngap_id) != 0) {
        ogs_error("Invalid AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (amf_ue_ngap_id > MAX_AMF_UE_NGAP_ID) {
        ogs_error("Overflow AMF_UE_NGAP_ID(2^40-1, 0xffffffffff) [0x%llx]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ran_ue = ran_ue_find_by_amf_ue_ngap_id(amf_ue_ngap_id);
    if (!ran_ue) {
        ogs_warn("No RAN UE Context : AMF_UE_NGAP_ID[%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    if (!Cause) {
        ogs_error("No Cause");
        r = ngap_send_error_indication(
                gnb, &ran_ue->ran_ue_ngap_id, &ran_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ogs_debug("    Cause[Group:%d Cause:%d]",
            Cause->present, (int)Cause->choice.radioNetwork);

    switch (Cause->present) {
    case NGAP_Cause_PR_radioNetwork:
    case NGAP_Cause_PR_transport:
    case NGAP_Cause_PR_protocol:
    case NGAP_Cause_PR_misc:
        break;
    case NGAP_Cause_PR_nas:
        ogs_warn("NAS-Cause[%d]", (int)Cause->choice.nas);
        break;
    default:
        ogs_error("Invalid cause group [%d]", Cause->present);
        r = ngap_send_error_indication(
                gnb, &ran_ue->ran_ue_ngap_id, &ran_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);
    if (!amf_ue) {
        ogs_error("Cannot find AMF-UE Context [%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_ran_ue_context_release_command(ran_ue,
                Cause->present, (int)Cause->choice.radioNetwork,
                NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE, 0);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
    } else if (Cause->present == NGAP_Cause_PR_nas &&
            Cause->choice.nas == NGAP_CauseNas_mobile_IAB_not_authorized &&
            amf_ue->mbsr.node && OGS_FSM_CHECK(&amf_ue->sm, gmm_state_registered) &&
            gmm_mbsr_deregister(amf_ue) == OGS_OK) {
        /* The MBSR that the NG-RAN node released because it is not authorized is deregistered first; the release of the
         * signalling connection that ends the procedure continues the AN release. The MBSR is registered because it
         * is allowed to operate as a UE, so the UE is asked to register again, unless the PLMN does not allow it to
         * remain registered.
         * Basis: 3GPP TS 23.502 V19.10.0, clause 4.2.6. */
        ogs_info("[%s] MBSR released as not authorized: Network-initiated Deregistration", amf_ue->supi);
    } else if (ran_ue_find_by_id(ran_ue->source_ue_id) &&
                amf_ue->ran_ue_id == ran_ue->source_ue_id) {
        /*
         * [Implementation-defined] Jaime (UPV): The target of a handover that
         * the UE did not complete releases its own NG connection only. The
         * source still serves the UE, so its PDU Sessions stay active.
         */
        ogs_warn("[%s] The target releases the UE before the handover ends",
                amf_ue->supi);
        r = ngap_send_ran_ue_context_release_command(ran_ue,
                Cause->present, (int)Cause->choice.radioNetwork,
                NGAP_UE_CTX_REL_NG_HANDOVER_FAILURE, 0);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
    } else {
        int xact_count = amf_sess_xact_count(amf_ue);

        ran_ue->deactivation.group = Cause->present;
        ran_ue->deactivation.cause = (int)Cause->choice.radioNetwork;

        if (!PDUSessionList) {
            amf_sbi_send_deactivate_all_sessions(
                    ran_ue, amf_ue, AMF_UPDATE_SM_CONTEXT_DEACTIVATED,
                    Cause->present, (int)Cause->choice.radioNetwork);
        } else {
            for (i = 0; i < OGS_ASN_LIST_COUNT(PDUSessionList); i++) {
                PDUSessionItem = (NGAP_PDUSessionResourceItemCxtRelReq_t *)
                    OGS_ASN_LIST_GET(PDUSessionList, i);

                if (!PDUSessionItem) {
                    ogs_error("No PDUSessionResourceSetupItemSURes");
                    r = ngap_send_error_indication2(
                            ran_ue, NGAP_Cause_PR_protocol,
                            NGAP_CauseProtocol_semantic_error);
                    ogs_expect(r == OGS_OK);
                    ogs_assert(r != OGS_ERROR);
                    return;
                }

                if (PDUSessionItem->pDUSessionID ==
                        OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED) {
                    ogs_error("PDU Session Identity is unassigned");
                    r = ngap_send_error_indication2(
                            ran_ue, NGAP_Cause_PR_protocol,
                            NGAP_CauseProtocol_semantic_error);
                    ogs_expect(r == OGS_OK);
                    ogs_assert(r != OGS_ERROR);
                    return;
                }

                sess = amf_sess_find_by_psi(amf_ue,
                        PDUSessionItem->pDUSessionID);
                if (SESSION_CONTEXT_IN_SMF(sess)) {
                    amf_sbi_send_deactivate_session(
                            ran_ue, sess, AMF_UPDATE_SM_CONTEXT_DEACTIVATED,
                            Cause->present, (int)Cause->choice.radioNetwork);
                }
            }
        }
 
        if (amf_sess_xact_count(amf_ue) == xact_count) {
            r = ngap_send_ran_ue_context_release_command(ran_ue,
                    Cause->present, (int)Cause->choice.radioNetwork,
                    NGAP_UE_CTX_REL_NG_REMOVE_AND_UNLINK, 0);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
        }
    }
}

/* false if it is the last known location, of a time that has passed */
static bool store_user_location(
        amf_gnb_t *gnb, ran_ue_t *ran_ue, amf_ue_t *amf_ue, const NGAP_UserLocationInformationNR_t *nr)
{
    ogs_ngap_ASN_to_nr_cgi(nr->nR_CGI, &ran_ue->saved.nr_cgi);
    ran_ue->saved.nr_cgi_gnb_id_length = gnb->gnb_id_length;
    ogs_ngap_ASN_to_5gs_tai(nr->tAI, &ran_ue->saved.nr_tai);
    amf_ue->nr_tai = ran_ue->saved.nr_tai;
    amf_ue->nr_cgi = ran_ue->saved.nr_cgi;
    amf_ue->nr_cgi_gnb_id_length = ran_ue->saved.nr_cgi_gnb_id_length;
    amf_ue->ue_location_timestamp = ogs_time_now();

    /* A last known location comes with its time (TS 38.413 V19.4.0 clause 9.3.1.75: the first four octets of an NTP
     * timestamp, the seconds since 1900) */
    if (nr->timeStamp && nr->timeStamp->size == 4) {
        uint32_t seconds = 0;

        memcpy(&seconds, nr->timeStamp->buf, sizeof(seconds));
        seconds = be32toh(seconds);
        if (seconds > OGS_1970_1900_SEC_DIFF && ogs_time_from_sec(
                    (ogs_time_t)seconds - OGS_1970_1900_SEC_DIFF) < amf_ue->ue_location_timestamp) {
            amf_ue->ue_location_timestamp = ogs_time_from_sec((ogs_time_t)seconds - OGS_1970_1900_SEC_DIFF);
            return false;
        }
    }
    return true;
}

/* TS 38.413 V19.4.0 clause 8.3.3.2: “If the User Location Information IE is included in the UE CONTEXT RELEASE COMPLETE message, the AMF shall handle this information as specified in TS 23.502 [10].” */
static void location_at_release(
        amf_gnb_t *gnb, ran_ue_t *ran_ue, const NGAP_UserLocationInformation_t *UserLocationInformation)
{
    amf_ue_t *amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);
    const NGAP_UserLocationInformationNR_t *nr = NULL;
    ogs_5gs_tai_t nr_tai;

    /* the NG connection that a handover leaves has not the location of the UE */
    if (!amf_ue || amf_ue->ran_ue_id != ran_ue->id)
        return;

    if (UserLocationInformation->present == NGAP_UserLocationInformation_PR_userLocationInformationNR)
        nr = UserLocationInformation->choice.userLocationInformationNR;
    if (!nr || !nr->nR_CGI || !nr->tAI) {
        ogs_error("No UserLocationInformationNR");
        return;
    }
    ogs_ngap_ASN_to_5gs_tai(nr->tAI, &nr_tai);
    if (amf_find_served_tai(&nr_tai) < 0) {
        ogs_error("Cannot find Served TAI[PLMN_ID:%06x,TAC:%d]", ogs_plmn_id_hexdump(&nr_tai.plmn_id), nr_tai.tac.v);
        return;
    }
    if (store_user_location(gnb, ran_ue, amf_ue, nr))
        amf_evts_ue_location_changed(amf_ue);
}

void ngap_handle_ue_context_release_complete(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i, r;
    char buf[OGS_ADDRSTRLEN];
    uint64_t amf_ue_ngap_id;

    ran_ue_t *ran_ue = NULL;

    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_UEContextReleaseComplete_t *UEContextReleaseComplete = NULL;

    NGAP_UEContextReleaseComplete_IEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_UserLocationInformation_t *UserLocationInformation = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    successfulOutcome = message->choice.successfulOutcome;
    ogs_assert(successfulOutcome);
    UEContextReleaseComplete = successfulOutcome->value.choice.UEContextReleaseComplete;
    ogs_assert(UEContextReleaseComplete);

    ogs_debug("UEContextReleaseComplete");

    for (i = 0; i < OGS_ASN_LIST_COUNT(UEContextReleaseComplete->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(UEContextReleaseComplete->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_UserLocationInformation:
            UserLocationInformation = ie->value.choice.UserLocationInformation;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    if (!AMF_UE_NGAP_ID) {
        ogs_error("No AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (asn_INTEGER2uint64(AMF_UE_NGAP_ID, &amf_ue_ngap_id) != 0) {
        ogs_error("Invalid AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (amf_ue_ngap_id > MAX_AMF_UE_NGAP_ID) {
        ogs_error("Overflow AMF_UE_NGAP_ID(2^40-1, 0xffffffffff) [0x%llx]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ran_ue = ran_ue_find_by_amf_ue_ngap_id(amf_ue_ngap_id);
    if (!ran_ue) {
        ogs_error("No RAN UE Context : AMF_UE_NGAP_ID[%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (UserLocationInformation)
        location_at_release(gnb, ran_ue, UserLocationInformation);

    ngap_handle_ue_context_release_action(ran_ue);
}

void ngap_handle_ue_context_release_action(ran_ue_t *ran_ue)
{
    int r;
    amf_ue_t *amf_ue = NULL;

    ogs_assert(ran_ue);

    amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);

    ogs_info("UE Context Release [Action:%d]", ran_ue->ue_ctx_rel_action);
    ogs_info("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);
    if (amf_ue) {
        ogs_info("    SUCI[%s]", amf_ue->suci ? amf_ue->suci : "Unknown");

        /*
         * An assert occurs when a NAS message retransmission occurs.
         *
         * Because there is no `ran_ue` context.
         *
         * Therefore, before removing `ran_ue`, all Timers must be stopped
         * to prevent retransmission of NAS messages.
         */
        CLEAR_AMF_UE_ALL_TIMERS(amf_ue);
    }

    switch (ran_ue->ue_ctx_rel_action) {
    case NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE:
        ogs_debug("    Action: NG context remove");
        ran_ue_remove(ran_ue);
        break;
    case NGAP_UE_CTX_REL_NG_REMOVE_AND_UNLINK:
        ogs_debug("    Action: NG normal release");

        /*
         * When AMF release the NAS signalling connection,
         * ran_ue context is removed by ran_ue_remove() and
         * amf_ue/ran_ue is de-associated by amf_ue_deassociate().
         *
         * In this case, implicit deregistration is attempted
         * by the mobile reachable timer according to the standard document,
         * and amf_ue will be removed by amf_ue_remove().
         *
         * TS 24.501
         * 5.3.7 Handling of the periodic registration update timer and
         *
         * Start AMF_TIMER_MOBILE_REACHABLE
         * mobile reachable timer
         * The network supervises the periodic registration update procedure
         * of the UE by means of the mobile reachable timer.
         * If the UE is not registered for emergency services,
         * the mobile reachable timer shall be longer than the value of timer
         * T3512. In this case, by default, the mobile reachable timer is
         * 4 minutes greater than the value of timer T3512.
         * The mobile reachable timer shall be reset and started with the
         * value as indicated above, when the AMF releases the NAS signalling
         * connection for the UE.
         *
         * TODO: If the UE is registered for emergency services, the AMF shall
         * set the mobile reachable timer with a value equal to timer T3512.
         */
        if (amf_ue) {
            amf_ue_deassociate_ran_ue(amf_ue, ran_ue);
            ogs_timer_start(amf_ue->mobile_reachable.timer,
                    ogs_time_from_sec(amf_self()->time.t3512.value + 240));
        } else
            ogs_error("No UE(amf-ue) Context");

        ran_ue_remove(ran_ue);
        break;

    case NGAP_UE_CTX_REL_UE_CONTEXT_REMOVE:
        ogs_debug("    Action: UE context remove");
        ran_ue_remove(ran_ue);
        if (!amf_ue) {
            ogs_error("No UE(amf-ue) context");
            return;
        }
        amf_ue_remove(amf_ue);
        break;
    case NGAP_UE_CTX_REL_NG_HANDOVER_COMPLETE:
        ogs_debug("    Action: NG handover complete");

        source_ue_deassociate_target_ue(ran_ue);
        ran_ue_remove(ran_ue);

        if (!amf_ue) {
            ogs_error("No UE(amf-ue) context");
            return;
        }
        break;
    case NGAP_UE_CTX_REL_NG_HANDOVER_CANCEL:
        ogs_warn("    Action: NG handover cancel");

        source_ue_deassociate_target_ue(ran_ue);
        ran_ue_remove(ran_ue);

        if (!amf_ue) {
            ogs_error("No UE(amf-ue) context");
            return;
        }

        ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
        if (!ran_ue) {
            ogs_error("No NG context");
            return;
        }

        r = ngap_send_handover_cancel_ack(ran_ue);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        break;
    case NGAP_UE_CTX_REL_NG_HANDOVER_FAILURE:
        ogs_warn("    Action: NG handover failure");

        source_ue_deassociate_target_ue(ran_ue);
        ran_ue_remove(ran_ue);

        if (!amf_ue) {
            ogs_error("No UE(amf-ue) context");
            return;
        }
        break;
    default:
        ogs_error("Invalid Action[%d]", ran_ue->ue_ctx_rel_action);
        break;
    }
}

void ngap_handle_pdu_session_resource_setup_response(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r;

    amf_ue_t *amf_ue = NULL;
    ran_ue_t *ran_ue = NULL;
    amf_nsmf_pdusession_sm_context_param_t param;

    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_PDUSessionResourceSetupResponse_t *PDUSessionResourceSetupResponse;

    NGAP_PDUSessionResourceSetupResponseIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_PDUSessionResourceSetupListSURes_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceSetupItemSURes_t *PDUSessionItem = NULL;
    NGAP_PDUSessionResourceFailedToSetupListSURes_t
        *PDUSessionFailedList = NULL;
    NGAP_PDUSessionResourceFailedToSetupItemSURes_t
        *PDUSessionFailedItem = NULL;
    OCTET_STRING_t *transfer = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    successfulOutcome = message->choice.successfulOutcome;
    ogs_assert(successfulOutcome);
    PDUSessionResourceSetupResponse = successfulOutcome->value.choice.PDUSessionResourceSetupResponse;
    ogs_assert(PDUSessionResourceSetupResponse);

    ogs_debug("PDUSessionResourceSetupResponse");

    for (i = 0; i < OGS_ASN_LIST_COUNT(PDUSessionResourceSetupResponse->protocolIEs);
            i++) {
        ie = OGS_ASN_LIST_GET(PDUSessionResourceSetupResponse->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_PDUSessionResourceSetupListSURes:
            PDUSessionList = ie->value.choice.PDUSessionResourceSetupListSURes;
            break;
        case NGAP_ProtocolIE_ID_id_PDUSessionResourceFailedToSetupListSURes:
            PDUSessionFailedList = ie->value.choice.PDUSessionResourceFailedToSetupListSURes;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    ran_ue = ngap_find_ran_ue_by_message_ue_ids(
            gnb, AMF_UE_NGAP_ID, RAN_UE_NGAP_ID);
    if (!ran_ue) {
        ogs_error("%s: Failed to find RAN UE by NGAP UE IDs", __func__);
        return;
    }

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);
    if (!amf_ue) {
        /*
         * Stale NG-RAN context - see ngap_handle_uplink_nas_transport()
         * for the rationale. Send UEContextReleaseCommand so the gNB
         * cleans up its end of the stale RAN context.
         */
        ogs_error("PDUSessionResourceSetupResponse on stale NG context "
                "[AMF_UE_NGAP_ID:%lld] - sending UEContextReleaseCommand",
                (long long)ran_ue->amf_ue_ngap_id);
        r = ngap_send_ran_ue_context_release_command(ran_ue,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unspecified,
                NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE, 0);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (PDUSessionList) {
        for (i = 0; i < OGS_ASN_LIST_COUNT(PDUSessionList); i++) {
            amf_sess_t *sess = NULL;
            PDUSessionItem = (NGAP_PDUSessionResourceSetupItemSURes_t *)
                OGS_ASN_LIST_GET(PDUSessionList, i);

            if (!PDUSessionItem) {
                ogs_error("No PDUSessionResourceSetupItemSURes");
                r = ngap_send_error_indication2(
                        ran_ue,
                        NGAP_Cause_PR_protocol,
                        NGAP_CauseProtocol_semantic_error);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);
                return;
            }

            transfer = &PDUSessionItem->pDUSessionResourceSetupResponseTransfer;
            if (!transfer) {
                ogs_error("No PDUSessionResourceSetupResponseTransfer");
                r = ngap_send_error_indication2(
                        ran_ue,
                        NGAP_Cause_PR_protocol,
                        NGAP_CauseProtocol_semantic_error);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);
                return;
            }

            if (PDUSessionItem->pDUSessionID ==
                    OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED) {
                ogs_error("PDU Session Identity is unassigned");
                r = ngap_send_error_indication2(
                        ran_ue,
                        NGAP_Cause_PR_protocol,
                        NGAP_CauseProtocol_semantic_error);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);
                return;
            }

            sess = amf_sess_find_by_psi(amf_ue, PDUSessionItem->pDUSessionID);
            if (!sess) {
                ogs_error("Cannot find PDU Session ID [%d]",
                        (int)PDUSessionItem->pDUSessionID);
                r = ngap_send_error_indication2(ran_ue,
                        NGAP_Cause_PR_radioNetwork,
                        NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);
                return;
            }

            if (!SESSION_CONTEXT_IN_SMF(sess)) {
                ogs_error("Session Context is not in SMF [%d]",
                        (int)PDUSessionItem->pDUSessionID);
                r = ngap_send_error_indication2(ran_ue,
                        NGAP_Cause_PR_radioNetwork,
                        NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);
                return;
            }

            ogs_debug("    SUPI[%s] PSI[%d] OLD ACTIVATED[0x%x]",
                    amf_ue->supi, sess->psi, ran_ue->psimask.activated);
            ran_ue->psimask.activated |= ((1 << sess->psi));
            ogs_debug("    NEW ACTIVATED[0x%x]", ran_ue->psimask.activated);

            memset(&param, 0, sizeof(param));
            param.n2smbuf = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
            ogs_assert(param.n2smbuf);
            param.n2SmInfoType = OpenAPI_n2_sm_info_type_PDU_RES_SETUP_RSP;
            ogs_pkbuf_put_data(param.n2smbuf, transfer->buf, transfer->size);

            r = amf_sess_sbi_discover_and_send(
                    OpenAPI_service_name_nsmf_pdusession, NULL,
                    amf_nsmf_pdusession_build_update_sm_context,
                    ran_ue, sess, AMF_UPDATE_SM_CONTEXT_ACTIVATED, &param);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);

            ogs_pkbuf_free(param.n2smbuf);
        }
    } else if (PDUSessionFailedList) {
        for (i = 0; i < OGS_ASN_LIST_COUNT(PDUSessionFailedList); i++) {
            amf_sess_t *sess = NULL;
            PDUSessionFailedItem =
                (NGAP_PDUSessionResourceFailedToSetupItemSURes_t *)
                OGS_ASN_LIST_GET(PDUSessionFailedList, i);

            if (!PDUSessionFailedItem) {
                ogs_error("No PDUSessionResourceFailedToSetupItemSURes");
                r = ngap_send_error_indication2(
                        ran_ue,
                        NGAP_Cause_PR_protocol,
                        NGAP_CauseProtocol_semantic_error);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);
                return;
            }

            transfer =
                &PDUSessionFailedItem->
                    pDUSessionResourceSetupUnsuccessfulTransfer;
            if (!transfer) {
                ogs_error("No PDUSessionResourceSetupUnsuccessfulTransfer");
                r = ngap_send_error_indication2(
                        ran_ue,
                        NGAP_Cause_PR_protocol,
                        NGAP_CauseProtocol_semantic_error);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);
                return;
            }

            if (PDUSessionFailedItem->pDUSessionID ==
                    OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED) {
                ogs_error("PDU Session Identity is unassigned");
                r = ngap_send_error_indication2(
                        ran_ue,
                        NGAP_Cause_PR_protocol,
                        NGAP_CauseProtocol_semantic_error);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);
                return;
            }

            sess = amf_sess_find_by_psi(
                    amf_ue, PDUSessionFailedItem->pDUSessionID);
            if (!sess) {
                ogs_error("Cannot find PDU Session ID [%d]",
                        (int)PDUSessionFailedItem->pDUSessionID);
                r = ngap_send_error_indication2(
                        ran_ue,
                        NGAP_Cause_PR_radioNetwork,
                        NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);
                return;
            }

            if (!SESSION_CONTEXT_IN_SMF(sess)) {
                ogs_error("Session Context is not in SMF [%d]",
                        (int)PDUSessionFailedItem->pDUSessionID);
                r = ngap_send_error_indication2(ran_ue,
                        NGAP_Cause_PR_radioNetwork,
                        NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);
                return;
            }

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
            memset(&param, 0, sizeof(param));
            param.n2smbuf = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
            ogs_assert(param.n2smbuf);
            param.n2SmInfoType = OpenAPI_n2_sm_info_type_PDU_RES_SETUP_FAIL;
            ogs_pkbuf_put_data(param.n2smbuf, transfer->buf, transfer->size);

            ran_ue->deactivation.group = NGAP_Cause_PR_nas;
            ran_ue->deactivation.cause = NGAP_CauseNas_normal_release;

            r = amf_sess_sbi_discover_and_send(
                    OpenAPI_service_name_nsmf_pdusession, NULL,
                    amf_nsmf_pdusession_build_update_sm_context,
                    ran_ue, sess, AMF_UPDATE_SM_CONTEXT_SETUP_FAIL, &param);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);

            ogs_pkbuf_free(param.n2smbuf);
        }
    } else {
        ogs_error("No PDUSessionResourceList");
        r = ngap_send_error_indication2(ran_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
    }
}

void ngap_handle_pdu_session_resource_modify_response(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r;

    amf_ue_t *amf_ue = NULL;
    ran_ue_t *ran_ue = NULL;
    amf_nsmf_pdusession_sm_context_param_t param;

    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_PDUSessionResourceModifyResponse_t *PDUSessionResourceModifyResponse;

    NGAP_PDUSessionResourceModifyResponseIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_PDUSessionResourceModifyListModRes_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceModifyItemModRes_t *PDUSessionItem = NULL;
    NGAP_PDUSessionResourceFailedToModifyListModRes_t *FailedList = NULL;
    OCTET_STRING_t *transfer = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    successfulOutcome = message->choice.successfulOutcome;
    ogs_assert(successfulOutcome);
    PDUSessionResourceModifyResponse = successfulOutcome->value.choice.PDUSessionResourceModifyResponse;
    ogs_assert(PDUSessionResourceModifyResponse);

    ogs_debug("PDUSessionResourceModifyResponse");

    for (i = 0; i < OGS_ASN_LIST_COUNT(PDUSessionResourceModifyResponse->protocolIEs);
            i++) {
        ie = OGS_ASN_LIST_GET(PDUSessionResourceModifyResponse->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_PDUSessionResourceModifyListModRes:
            PDUSessionList = ie->value.choice.PDUSessionResourceModifyListModRes;
            break;
        case NGAP_ProtocolIE_ID_id_PDUSessionResourceFailedToModifyListModRes:
            FailedList = ie->value.choice.PDUSessionResourceFailedToModifyListModRes;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    ran_ue = ngap_find_ran_ue_by_message_ue_ids(
            gnb, AMF_UE_NGAP_ID, RAN_UE_NGAP_ID);
    if (!ran_ue) {
        ogs_error("%s: Failed to find RAN UE by NGAP UE IDs", __func__);
        return;
    }

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);
    if (!amf_ue) {
        /*
         * Stale NG-RAN context - see ngap_handle_uplink_nas_transport()
         * for the rationale. Send UEContextReleaseCommand so the gNB
         * cleans up its end of the stale RAN context.
         */
        ogs_error("PDUSessionResourceModifyResponse on stale NG context "
                "[AMF_UE_NGAP_ID:%lld] - sending UEContextReleaseCommand",
                (long long)ran_ue->amf_ue_ngap_id);
        r = ngap_send_ran_ue_context_release_command(ran_ue,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unspecified,
                NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE, 0);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!PDUSessionList && !FailedList) {
        ogs_error("No PDUSessionResourceModifyListModRes");
        r = ngap_send_error_indication2(ran_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    for (i = 0; PDUSessionList && i < OGS_ASN_LIST_COUNT(PDUSessionList); i++) {
        amf_sess_t *sess = NULL;
        PDUSessionItem = (NGAP_PDUSessionResourceModifyItemModRes_t *)
            OGS_ASN_LIST_GET(PDUSessionList, i);

        if (!PDUSessionItem) {
            ogs_error("No PDUSessionResourceModifyItemModRes");
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        transfer = &PDUSessionItem->pDUSessionResourceModifyResponseTransfer;
        if (!transfer) {
            ogs_error("No PDUSessionResourceModifyResponseTransfer");
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (PDUSessionItem->pDUSessionID ==
                OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED) {
            ogs_error("PDU Session Identity is unassigned");
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        sess = amf_sess_find_by_psi(amf_ue, PDUSessionItem->pDUSessionID);
        if (!sess) {
            ogs_error("Cannot find PDU Session ID [%d]",
                    (int)PDUSessionItem->pDUSessionID);
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_radioNetwork,
                    NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (!SESSION_CONTEXT_IN_SMF(sess)) {
            ogs_error("Session Context is not in SMF [%d]",
                    (int)PDUSessionItem->pDUSessionID);
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_radioNetwork,
                    NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        memset(&param, 0, sizeof(param));
        param.n2smbuf = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
        ogs_assert(param.n2smbuf);
        param.n2SmInfoType = OpenAPI_n2_sm_info_type_PDU_RES_MOD_RSP;
        ogs_pkbuf_put_data(param.n2smbuf, transfer->buf, transfer->size);

        r = amf_sess_sbi_discover_and_send(
                OpenAPI_service_name_nsmf_pdusession, NULL,
                amf_nsmf_pdusession_build_update_sm_context,
                ran_ue, sess, AMF_UPDATE_SM_CONTEXT_MODIFIED, &param);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        ogs_pkbuf_free(param.n2smbuf);
    }

    /* TS 38.413 V19.4.0 clause 8.2.3.2: "the AMF shall, for each PDU session indicated in the PDU Session ID IE, transfer
     * transparently the PDU Session Resource Modify Response Transfer IE or PDU Session Resource Modify Unsuccessful Transfer
     * IE to each SMF associated with the concerned PDU session" */
    for (i = 0; FailedList && i < OGS_ASN_LIST_COUNT(FailedList); i++) {
        NGAP_PDUSessionResourceFailedToModifyItemModRes_t *item = OGS_ASN_LIST_GET(FailedList, i);
        amf_sess_t *sess = item ? amf_sess_find_by_psi(amf_ue, item->pDUSessionID) : NULL;

        if (!sess || !SESSION_CONTEXT_IN_SMF(sess)) {
            ogs_error("[%s] Failed modification of the unknown PDU session [%d]", amf_ue->supi,
                    item ? (int)item->pDUSessionID : 0);
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_radioNetwork, NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        transfer = &item->pDUSessionResourceModifyUnsuccessfulTransfer;
        memset(&param, 0, sizeof(param));
        param.n2smbuf = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
        ogs_assert(param.n2smbuf);
        param.n2SmInfoType = OpenAPI_n2_sm_info_type_PDU_RES_MOD_FAIL;
        ogs_pkbuf_put_data(param.n2smbuf, transfer->buf, transfer->size);

        r = amf_sess_sbi_discover_and_send(OpenAPI_service_name_nsmf_pdusession, NULL,
                amf_nsmf_pdusession_build_update_sm_context, ran_ue, sess, AMF_UPDATE_SM_CONTEXT_MODIFIED, &param);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        ogs_pkbuf_free(param.n2smbuf);
    }
}

/*
 * TS 38.413 PDU Session Resource Notify: the NG-RAN tells that the QoS of QoS flows cannot be guaranteed or can be guaranteed again
 * (or that QoS flows are released). The AMF passes the PDU Session Resource Notify Transfer of each PDU session to its SMF.
 */
void ngap_handle_pdu_session_resource_notify(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r;

    amf_ue_t *amf_ue = NULL;
    ran_ue_t *ran_ue = NULL;
    amf_nsmf_pdusession_sm_context_param_t param;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_PDUSessionResourceNotify_t *PDUSessionResourceNotify = NULL;

    NGAP_PDUSessionResourceNotifyIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_PDUSessionResourceNotifyList_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceNotifyItem_t *PDUSessionItem = NULL;
    OCTET_STRING_t *transfer = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);
    PDUSessionResourceNotify =
        initiatingMessage->value.choice.PDUSessionResourceNotify;
    ogs_assert(PDUSessionResourceNotify);

    ogs_debug("PDUSessionResourceNotify");

    for (i = 0; i < OGS_ASN_LIST_COUNT(PDUSessionResourceNotify->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(PDUSessionResourceNotify->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_PDUSessionResourceNotifyList:
            PDUSessionList = ie->value.choice.PDUSessionResourceNotifyList;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    ran_ue = ngap_find_ran_ue_by_message_ue_ids(
            gnb, AMF_UE_NGAP_ID, RAN_UE_NGAP_ID);
    if (!ran_ue) {
        ogs_error("%s: Failed to find RAN UE by NGAP UE IDs", __func__);
        return;
    }

    amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);
    if (!amf_ue) {
        ogs_error("PDUSessionResourceNotify on stale NG context [AMF_UE_NGAP_ID:%lld]",
                (long long)ran_ue->amf_ue_ngap_id);
        return;
    }

    if (!PDUSessionList) {
        ogs_error("No PDUSessionResourceNotifyList");
        r = ngap_send_error_indication2(ran_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    for (i = 0; i < OGS_ASN_LIST_COUNT(PDUSessionList); i++) {
        amf_sess_t *sess = NULL;

        PDUSessionItem = (NGAP_PDUSessionResourceNotifyItem_t *)
            OGS_ASN_LIST_GET(PDUSessionList, i);
        if (!PDUSessionItem) {
            ogs_error("No PDUSessionResourceNotifyItem");
            return;
        }
        transfer = &PDUSessionItem->pDUSessionResourceNotifyTransfer;

        sess = amf_sess_find_by_psi(amf_ue, PDUSessionItem->pDUSessionID);
        if (!sess || !SESSION_CONTEXT_IN_SMF(sess)) {
            ogs_error("Cannot find PDU Session ID [%d] in the SMF",
                    (int)PDUSessionItem->pDUSessionID);
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_radioNetwork,
                    NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        memset(&param, 0, sizeof(param));
        param.n2smbuf = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
        ogs_assert(param.n2smbuf);
        param.n2SmInfoType = OpenAPI_n2_sm_info_type_PDU_RES_NTY;
        ogs_pkbuf_put_data(param.n2smbuf, transfer->buf, transfer->size);

        r = amf_sess_sbi_discover_and_send(
                OpenAPI_service_name_nsmf_pdusession, NULL,
                amf_nsmf_pdusession_build_update_sm_context,
                ran_ue, sess, AMF_UPDATE_SM_CONTEXT_MODIFIED, &param);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        ogs_pkbuf_free(param.n2smbuf);
    }
}

void ngap_handle_pdu_session_resource_release_response(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r;

    amf_ue_t *amf_ue = NULL;
    ran_ue_t *ran_ue = NULL;
    amf_nsmf_pdusession_sm_context_param_t param;

    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_PDUSessionResourceReleaseResponse_t
        *PDUSessionResourceReleaseResponse;

    NGAP_PDUSessionResourceReleaseResponseIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_PDUSessionResourceReleasedListRelRes_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceReleasedItemRelRes_t *PDUSessionItem = NULL;
    OCTET_STRING_t *transfer = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    successfulOutcome = message->choice.successfulOutcome;
    ogs_assert(successfulOutcome);
    PDUSessionResourceReleaseResponse = successfulOutcome->value.choice.PDUSessionResourceReleaseResponse;
    ogs_assert(PDUSessionResourceReleaseResponse);

    ogs_debug("PDUSessionResourceReleaseResponse");

    for (i = 0; i < OGS_ASN_LIST_COUNT(PDUSessionResourceReleaseResponse->protocolIEs);
            i++) {
        ie = OGS_ASN_LIST_GET(PDUSessionResourceReleaseResponse->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_PDUSessionResourceReleasedListRelRes:
            PDUSessionList = ie->value.choice.PDUSessionResourceReleasedListRelRes;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    ran_ue = ngap_find_ran_ue_by_message_ue_ids(
            gnb, AMF_UE_NGAP_ID, RAN_UE_NGAP_ID);
    if (!ran_ue) {
        ogs_error("%s: Failed to find RAN UE by NGAP UE IDs", __func__);
        return;
    }

    ogs_debug("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
            (long long)ran_ue->ran_ue_ngap_id,
            (long long)ran_ue->amf_ue_ngap_id);

    amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);
    if (!amf_ue) {
        /*
         * Stale NG-RAN context - see ngap_handle_uplink_nas_transport()
         * for the rationale. Send UEContextReleaseCommand so the gNB
         * cleans up its end of the stale RAN context.
         */
        ogs_error("PDUSessionResourceReleaseResponse on stale NG context "
                "[AMF_UE_NGAP_ID:%lld] - sending UEContextReleaseCommand",
                (long long)ran_ue->amf_ue_ngap_id);
        r = ngap_send_ran_ue_context_release_command(ran_ue,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unspecified,
                NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE, 0);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!PDUSessionList) {
        ogs_error("No PDUSessionResourceReleasedListRelRes");
        r = ngap_send_error_indication2(ran_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    for (i = 0; i < OGS_ASN_LIST_COUNT(PDUSessionList); i++) {
        amf_sess_t *sess = NULL;
        PDUSessionItem = (NGAP_PDUSessionResourceReleasedItemRelRes_t *)
            OGS_ASN_LIST_GET(PDUSessionList, i);

        if (!PDUSessionItem) {
            ogs_error("No PDUSessionResourceReleasedItemRelRes");
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        transfer = &PDUSessionItem->pDUSessionResourceReleaseResponseTransfer;
        if (!transfer) {
            ogs_error("No PDUSessionResourceReleaseResponseTransfer");
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (PDUSessionItem->pDUSessionID ==
                OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED) {
            ogs_error("PDU Session Identity is unassigned");
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        sess = amf_sess_find_by_psi(amf_ue, PDUSessionItem->pDUSessionID);
        if (!sess) {
            ogs_error("Cannot find PDU Session ID [%d]",
                    (int)PDUSessionItem->pDUSessionID);
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_radioNetwork,
                    NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (!SESSION_CONTEXT_IN_SMF(sess)) {
            ogs_error("Session Context is not in SMF [%d]",
                    (int)PDUSessionItem->pDUSessionID);
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_radioNetwork,
                    NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        memset(&param, 0, sizeof(param));
        param.n2smbuf = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
        ogs_assert(param.n2smbuf);
        param.n2SmInfoType = OpenAPI_n2_sm_info_type_PDU_RES_REL_RSP;
        ogs_pkbuf_put_data(param.n2smbuf, transfer->buf, transfer->size);

        r = amf_sess_sbi_discover_and_send(
                OpenAPI_service_name_nsmf_pdusession, NULL,
                amf_nsmf_pdusession_build_update_sm_context,
                ran_ue, sess, AMF_UPDATE_SM_CONTEXT_N2_RELEASED, &param);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        ogs_pkbuf_free(param.n2smbuf);

        sess->pdu_session_resource_release_response_received = true;
        if (sess->pdu_session_release_complete_received == true)
            CLEAR_SESSION_CONTEXT(sess);
    }

}

void ngap_handle_uplink_ran_configuration_transfer(
        amf_gnb_t *gnb, ogs_ngap_message_t *message, ogs_pkbuf_t *pkbuf)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_UplinkRANConfigurationTransfer_t
        *UplinkRANConfigurationTransfer = NULL;

    NGAP_UplinkRANConfigurationTransferIEs_t *ie = NULL;
    NGAP_SONConfigurationTransfer_t *SONConfigurationTransfer = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);
    UplinkRANConfigurationTransfer = initiatingMessage->value.choice.UplinkRANConfigurationTransfer;
    ogs_assert(UplinkRANConfigurationTransfer);

    ogs_debug("UplinkRANConfigurationTransfer");
    for (i = 0;
            i < OGS_ASN_LIST_COUNT(UplinkRANConfigurationTransfer->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(UplinkRANConfigurationTransfer->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_SONConfigurationTransferUL:
            SONConfigurationTransfer = ie->value.choice.SONConfigurationTransfer;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] ENB_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    if (SONConfigurationTransfer) {
        NGAP_TargetRANNodeID_SON_t *targetRANNodeID = NULL;
        NGAP_GlobalRANNodeID_t *targetGlobalRANNodeID;
        NGAP_GlobalGNB_ID_t *targetGlobalGNB_ID;
        NGAP_SourceRANNodeID_t *sourceRANNodeID = NULL;
        NGAP_GlobalRANNodeID_t *sourceGlobalRANNodeID;
        NGAP_GlobalGNB_ID_t *sourceGlobalGNB_ID;

        amf_gnb_t *target_gnb = NULL;
        uint32_t target_gnb_id, source_gnb_id;
        ogs_5gs_tai_t target_tai, source_tai;

        targetRANNodeID = SONConfigurationTransfer->targetRANNodeID_SON;
        if (!targetRANNodeID || !targetRANNodeID->globalRANNodeID ||
                !targetRANNodeID->selectedTAI) {
            ogs_error("No targetRANNodeID");
            r = ngap_send_error_indication(gnb, NULL, NULL,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }
        targetGlobalRANNodeID = targetRANNodeID->globalRANNodeID;

        if (targetGlobalRANNodeID->present !=
                NGAP_GlobalRANNodeID_PR_globalGNB_ID) {
            ogs_error("Not implemented targetGlobalRANNodeID->present[%d]",
                    targetGlobalRANNodeID->present);
            r = ngap_send_error_indication(gnb, NULL, NULL,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        targetGlobalGNB_ID = targetGlobalRANNodeID->choice.globalGNB_ID;
        if (!targetGlobalGNB_ID || !targetGlobalGNB_ID->gNB_ID) {
            ogs_error("No targetGlobalGNB_ID");
            r = ngap_send_error_indication(gnb, NULL, NULL,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        ogs_ngap_GNB_ID_to_uint32(targetGlobalGNB_ID->gNB_ID, &target_gnb_id);
        ogs_ngap_ASN_to_5gs_tai(targetRANNodeID->selectedTAI, &target_tai);

        sourceRANNodeID = SONConfigurationTransfer->sourceRANNodeID;
        if (!sourceRANNodeID || !sourceRANNodeID->globalRANNodeID ||
                !sourceRANNodeID->selectedTAI) {
            ogs_error("No sourceRANNodeID");
            r = ngap_send_error_indication(gnb, NULL, NULL,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }
        sourceGlobalRANNodeID = sourceRANNodeID->globalRANNodeID;

        if (sourceGlobalRANNodeID->present !=
                NGAP_GlobalRANNodeID_PR_globalGNB_ID) {
            ogs_error("Not implemented sourceGlobalRANNodeID->present[%d]",
                    sourceGlobalRANNodeID->present);
            r = ngap_send_error_indication(gnb, NULL, NULL,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        sourceGlobalGNB_ID = sourceGlobalRANNodeID->choice.globalGNB_ID;
        if (!sourceGlobalGNB_ID || !sourceGlobalGNB_ID->gNB_ID) {
            ogs_error("No sourceGlobalGNB_ID");
            r = ngap_send_error_indication(gnb, NULL, NULL,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        ogs_ngap_GNB_ID_to_uint32(sourceGlobalGNB_ID->gNB_ID, &source_gnb_id);
        ogs_ngap_ASN_to_5gs_tai(sourceRANNodeID->selectedTAI, &source_tai);

        ogs_debug("    Target : GNB_ID[0x%x], TAC[%d]",
                target_gnb_id, target_tai.tac.v);
        ogs_debug("    Source : GNB_ID[0x%x], TAC[%d]",
                source_gnb_id, source_tai.tac.v);

        target_gnb = amf_gnb_find_by_gnb_id(target_gnb_id);
        if (!target_gnb) {
            ogs_error("Uplink RAN configuration transfer : "
                    "cannot find target gNB-id[0x%x]", target_gnb_id);
            r = ngap_send_error_indication(gnb, NULL, NULL,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        r = ngap_send_downlink_ran_configuration_transfer(
                target_gnb, SONConfigurationTransfer);
        ogs_expect(r == OGS_OK);
        /* ogs_asn_copy_ie() could be failed from received packet.
         * So we should not use ogs_assert(r != OGS_ERROR).*/
    }
}

void ngap_handle_path_switch_request(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r;

    amf_ue_t *amf_ue = NULL;
    ran_ue_t *ran_ue = NULL;
    uint64_t amf_ue_ngap_id;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_PathSwitchRequest_t *PathSwitchRequest = NULL;

    NGAP_PathSwitchRequestIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_UserLocationInformation_t *UserLocationInformation = NULL;
    NGAP_UserLocationInformationNR_t *UserLocationInformationNR = NULL;
    NGAP_UESecurityCapabilities_t *UESecurityCapabilities = NULL;
    NGAP_PDUSessionResourceToBeSwitchedDLList_t
        *PDUSessionResourceToBeSwitchedDLList = NULL;

    NGAP_NRencryptionAlgorithms_t *nRencryptionAlgorithms = NULL;
    NGAP_NRintegrityProtectionAlgorithms_t
        *nRintegrityProtectionAlgorithms = NULL;
    NGAP_EUTRAencryptionAlgorithms_t *eUTRAencryptionAlgorithms = NULL;
    NGAP_EUTRAintegrityProtectionAlgorithms_t
        *eUTRAintegrityProtectionAlgorithms = NULL;
    uint16_t nr_ea = 0, nr_ia = 0, eutra_ea = 0, eutra_ia = 0;
    uint8_t received_nr_ea = 0, received_nr_ia = 0;
    uint8_t received_eutra_ea = 0, received_eutra_ia = 0;
    bool ue_security_capability_mismatch = false;

    NGAP_PDUSessionResourceToBeSwitchedDLItem_t *PDUSessionItem = NULL;
    OCTET_STRING_t *transfer = NULL;

    amf_nsmf_pdusession_sm_context_param_t param;

    ogs_5gs_tai_t nr_tai;
    int served_tai_index = 0;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);
    PathSwitchRequest = initiatingMessage->value.choice.PathSwitchRequest;
    ogs_assert(PathSwitchRequest);

    ogs_info("PathSwitchRequest");

    for (i = 0; i < OGS_ASN_LIST_COUNT(PathSwitchRequest->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(PathSwitchRequest->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_SourceAMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_UserLocationInformation:
            UserLocationInformation = ie->value.choice.UserLocationInformation;
            break;
        case NGAP_ProtocolIE_ID_id_UESecurityCapabilities:
            UESecurityCapabilities = ie->value.choice.UESecurityCapabilities;
            break;
        case NGAP_ProtocolIE_ID_id_PDUSessionResourceToBeSwitchedDLList:
            PDUSessionResourceToBeSwitchedDLList = ie->value.choice.PDUSessionResourceToBeSwitchedDLList;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    if (!RAN_UE_NGAP_ID) {
        ogs_error("No RAN_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, NULL, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!AMF_UE_NGAP_ID) {
        ogs_error("No AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (asn_INTEGER2uint64(AMF_UE_NGAP_ID, &amf_ue_ngap_id) != 0) {
        ogs_error("Invalid AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (amf_ue_ngap_id > MAX_AMF_UE_NGAP_ID) {
        ogs_error("Overflow AMF_UE_NGAP_ID(2^40-1, 0xffffffffff) [0x%llx]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ran_ue = ran_ue_find_by_amf_ue_ngap_id(amf_ue_ngap_id);
    if (!ran_ue) {
        ogs_error("No RAN UE Context : AMF_UE_NGAP_ID[%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);
    if (!amf_ue) {
        ogs_error("Cannot find AMF-UE Context [%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, &ran_ue->ran_ue_ngap_id, &ran_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    amf_ue->send_ue_security_capability_in_path_switch_ack = false;

    ogs_info("    [OLD] RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
        (long long)ran_ue->ran_ue_ngap_id, (long long)ran_ue->amf_ue_ngap_id);
    ogs_info("    [OLD] TAC[%d] CellID[0x%llx]",
        amf_ue->nr_tai.tac.v, (long long)amf_ue->nr_cgi.cell_id);


    if (!UserLocationInformation) {
        ogs_error("No UserLocationInformation");
        r = ngap_send_error_indication(gnb,
                (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (UserLocationInformation->present !=
            NGAP_UserLocationInformation_PR_userLocationInformationNR) {
        ogs_error("Not implemented UserLocationInformation[%d]",
                UserLocationInformation->present);
        r = ngap_send_error_indication(gnb,
                (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_unspecified);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!UESecurityCapabilities) {
        ogs_error("No UESecurityCapabilities");
        r = ngap_send_error_indication(gnb,
                (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!PDUSessionResourceToBeSwitchedDLList) {
        ogs_error("No PDUSessionResourceToBeSwitchedDLList");
        r = ngap_send_error_indication(gnb,
                (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!SECURITY_CONTEXT_IS_VALID(amf_ue)) {
        ogs_error("No Security Context");
        r = ngap_send_error_indication(gnb,
                (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_nas, NGAP_CauseNas_authentication_failure);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    UserLocationInformationNR =
            UserLocationInformation->choice.userLocationInformationNR;
    if (!UserLocationInformationNR || !UserLocationInformationNR->nR_CGI ||
            !UserLocationInformationNR->tAI) {
        ogs_error("No UserLocationInformationNR");
        r = ngap_send_error_indication2(ran_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    ogs_ngap_ASN_to_5gs_tai(UserLocationInformationNR->tAI, &nr_tai);

    served_tai_index = amf_find_served_tai(&nr_tai);
    if (served_tai_index < 0) {
        ogs_error("Cannot find Served TAI[PLMN_ID:%06x,TAC:%d]",
            ogs_plmn_id_hexdump(&nr_tai.plmn_id), nr_tai.tac.v);
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_protocol,
                NGAP_CauseProtocol_message_not_compatible_with_receiver_state);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    ogs_debug("    SERVED_TAI_INDEX[%d]", served_tai_index);

    nRencryptionAlgorithms = &UESecurityCapabilities->nRencryptionAlgorithms;
    nRintegrityProtectionAlgorithms =
        &UESecurityCapabilities->nRintegrityProtectionAlgorithms;
    eUTRAencryptionAlgorithms =
        &UESecurityCapabilities->eUTRAencryptionAlgorithms;
    eUTRAintegrityProtectionAlgorithms =
        &UESecurityCapabilities->eUTRAintegrityProtectionAlgorithms;

    if (nRencryptionAlgorithms->size != sizeof(nr_ea)) {
        ogs_error("Invalid nRencryptionAlgorithms->size = %d (expected %d)",
                (int)nRencryptionAlgorithms->size,
                (int)sizeof(nr_ea));
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_protocol,
                NGAP_CauseProtocol_message_not_compatible_with_receiver_state);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    if (nRintegrityProtectionAlgorithms->size != sizeof(nr_ia)) {
        ogs_error("Invalid nRintegrityProtectionAlgorithms->size = %d "
                "(expected %d)",
                (int)nRintegrityProtectionAlgorithms->size,
                (int)sizeof(nr_ia));
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_protocol,
                NGAP_CauseProtocol_message_not_compatible_with_receiver_state);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    if (eUTRAencryptionAlgorithms->size != sizeof(eutra_ea)) {
        ogs_error("Invalid eUTRAencryptionAlgorithms->size = %d (expected %d)",
                (int)eUTRAencryptionAlgorithms->size,
                (int)sizeof(eutra_ea));
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_protocol,
                NGAP_CauseProtocol_message_not_compatible_with_receiver_state);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    if (eUTRAintegrityProtectionAlgorithms->size != sizeof(eutra_ia)) {
        ogs_error("Invalid eUTRAintegrityProtectionAlgorithms->size = %d "
                "(expected %d)",
                (int)eUTRAintegrityProtectionAlgorithms->size,
                (int)sizeof(eutra_ia));
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_protocol,
                NGAP_CauseProtocol_message_not_compatible_with_receiver_state);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    /*
     * TS 33.501 6.7.3.1:
     *
     * The AMF shall verify that the UE's 5G security capabilities
     * received from the target gNB/ng-eNB are the same as the UE's
     * 5G security capabilities locally stored in the AMF.
     *
     * If there is a mismatch, the AMF shall send its locally stored
     * UE security capabilities to the target gNB/ng-eNB in the
     * Path Switch Request Acknowledge message.
     *
     * Therefore, do not overwrite amf_ue->ue_security_capability
     * with the value received in PathSwitchRequest.
     */
    memcpy(&nr_ea, nRencryptionAlgorithms->buf, sizeof(nr_ea));
    nr_ea = be16toh(nr_ea);
    received_nr_ea = nr_ea >> 9;

    memcpy(&nr_ia, nRintegrityProtectionAlgorithms->buf, sizeof(nr_ia));
    nr_ia = be16toh(nr_ia);
    received_nr_ia = nr_ia >> 9;

    memcpy(&eutra_ea, eUTRAencryptionAlgorithms->buf, sizeof(eutra_ea));
    eutra_ea = be16toh(eutra_ea);
    received_eutra_ea = eutra_ea >> 9;

    memcpy(&eutra_ia,
            eUTRAintegrityProtectionAlgorithms->buf, sizeof(eutra_ia));
    eutra_ia = be16toh(eutra_ia);
    received_eutra_ia = eutra_ia >> 9;

    if (received_nr_ea != (amf_ue->ue_security_capability.nr_ea & 0x7f) ||
        received_nr_ia != (amf_ue->ue_security_capability.nr_ia & 0x7f) ||
        received_eutra_ea !=
            (amf_ue->ue_security_capability.eutra_ea & 0x7f) ||
        received_eutra_ia !=
            (amf_ue->ue_security_capability.eutra_ia & 0x7f)) {
        ue_security_capability_mismatch = true;
    }

    /* Update RAN-UE-NGAP-ID */
    ran_ue->ran_ue_ngap_id = *RAN_UE_NGAP_ID;

    /* Change ran_ue to the NEW gNB after mandatory IE validation */
    ran_ue_switch_to_gnb(ran_ue, gnb);

    ogs_info("    [NEW] RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
        (long long)ran_ue->ran_ue_ngap_id, (long long)ran_ue->amf_ue_ngap_id);

    ogs_ngap_ASN_to_nr_cgi(
            UserLocationInformationNR->nR_CGI, &ran_ue->saved.nr_cgi);
    ran_ue->saved.nr_cgi_gnb_id_length = gnb->gnb_id_length;
    ogs_ngap_ASN_to_5gs_tai(
            UserLocationInformationNR->tAI, &ran_ue->saved.nr_tai);
    ngap_additional_uli_from_asn(
            UserLocationInformationNR, &ran_ue->saved.additional_uli);

    /* Copy Stream-No/TAI/ECGI from ran_ue */
    amf_ue->gnb_ostream_id = ran_ue->gnb_ostream_id;
    memcpy(&amf_ue->nr_tai, &ran_ue->saved.nr_tai, sizeof(ogs_5gs_tai_t));
    memcpy(&amf_ue->nr_cgi, &ran_ue->saved.nr_cgi, sizeof(ogs_nr_cgi_t));
    amf_ue->nr_cgi_gnb_id_length = ran_ue->saved.nr_cgi_gnb_id_length;
    amf_ue->additional_uli = ran_ue->saved.additional_uli;
    amf_evts_ue_location_changed(amf_ue);

    ogs_info("    [NEW] TAC[%d] CellID[0x%llx]",
        amf_ue->nr_tai.tac.v, (long long)amf_ue->nr_cgi.cell_id);

    if (ue_security_capability_mismatch) {
        amf_ue->send_ue_security_capability_in_path_switch_ack = true;

        ogs_warn("[%s] UE Security Capability mismatch in "
                "PathSwitchRequest",
                amf_ue->supi ? amf_ue->supi : "Unknown");
        ogs_warn("    Stored  NR_EA[0x%x] NR_IA[0x%x] "
                "EUTRA_EA[0x%x] EUTRA_IA[0x%x]",
                amf_ue->ue_security_capability.nr_ea,
                amf_ue->ue_security_capability.nr_ia,
                amf_ue->ue_security_capability.eutra_ea,
                amf_ue->ue_security_capability.eutra_ia);
        ogs_warn("    Received NR_EA[0x%x] NR_IA[0x%x] "
                "EUTRA_EA[0x%x] EUTRA_IA[0x%x]",
                received_nr_ea, received_nr_ia,
                received_eutra_ea, received_eutra_ia);
    }

    /* A mobile IAB-MT without PDU sessions switches the path of a dummy PDU session, which no SMF knows: the AMF
     * answers with the dummy PDU session information.
     * Basis: 3GPP TS 23.501 V19.9.0, clause 5.35A.3.4. */
    amf_ue->handover.dummy_path_switch = false;
    PDUSessionItem = OGS_ASN_LIST_COUNT(PDUSessionResourceToBeSwitchedDLList) ?
        (NGAP_PDUSessionResourceToBeSwitchedDLItem_t *)OGS_ASN_LIST_GET(PDUSessionResourceToBeSwitchedDLList, 0) : NULL;
    if (PDUSessionItem && amf_ue_mbsr_dummy_pdu_session(amf_ue,
                OGS_ASN_LIST_COUNT(PDUSessionResourceToBeSwitchedDLList), PDUSessionItem->pDUSessionID)) {
        amf_ue->handover.dummy_path_switch = true;

        amf_ue->nhcc++;
        ogs_kdf_nh_gnb(amf_ue->kamf, amf_ue->nh, amf_ue->nh);

        r = ngap_send_path_switch_ack_to_ue(amf_ue);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    for (i = 0; i < OGS_ASN_LIST_COUNT(PDUSessionResourceToBeSwitchedDLList); i++) {
        amf_sess_t *sess = NULL;
        PDUSessionItem = (NGAP_PDUSessionResourceToBeSwitchedDLItem_t *)
            OGS_ASN_LIST_GET(PDUSessionResourceToBeSwitchedDLList, i);

        if (!PDUSessionItem) {
            ogs_error("No NGAP_PDUSessionResourceToBeSwitchedDLItem");
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        transfer = &PDUSessionItem->pathSwitchRequestTransfer;
        if (!transfer) {
            ogs_error("No PDUSessionResourceSetupResponseTransfer");
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (PDUSessionItem->pDUSessionID ==
                OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED) {
            ogs_error("PDU Session Identity is unassigned");
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        sess = amf_sess_find_by_psi(amf_ue, PDUSessionItem->pDUSessionID);
        if (!sess) {
            ogs_error("Cannot find PDU Session ID [%d]",
                    (int)PDUSessionItem->pDUSessionID);
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_radioNetwork,
                    NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (!SESSION_CONTEXT_IN_SMF(sess)) {
            ogs_error("Session Context is not in SMF [%d]",
                    (int)PDUSessionItem->pDUSessionID);
            r = ngap_send_error_indication2(ran_ue,
                    NGAP_Cause_PR_radioNetwork,
                    NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        memset(&param, 0, sizeof(param));
        param.n2smbuf = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
        ogs_assert(param.n2smbuf);
        param.n2SmInfoType = OpenAPI_n2_sm_info_type_PATH_SWITCH_REQ;
        ogs_pkbuf_put_data(param.n2smbuf, transfer->buf, transfer->size);

        r = amf_sess_sbi_discover_and_send(
                OpenAPI_service_name_nsmf_pdusession, NULL,
                amf_nsmf_pdusession_build_update_sm_context,
                ran_ue, sess,
                AMF_UPDATE_SM_CONTEXT_PATH_SWITCH_REQUEST, &param);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        ogs_pkbuf_free(param.n2smbuf);
    }

    /*
     * Update Security Context (NextHop)
     *
     * Defer NH/NCC derivation until every PDU session in the
     * PathSwitchRequest has been validated. An unknown or unassigned
     * PDU Session ID returns an ErrorIndication in the loop above;
     * advancing the NextHop chain before that point would leave the
     * AMF and gNB desynchronized with no rollback (TS 33.501 6.9.2.3.2).
     */
    amf_ue->nhcc++;
    ogs_kdf_nh_gnb(amf_ue->kamf, amf_ue->nh, amf_ue->nh);
}

void ngap_handle_handover_required(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r;

    amf_ue_t *amf_ue = NULL;
    ran_ue_t *source_ue = NULL, *target_ue = NULL;
    uint64_t amf_ue_ngap_id;

    amf_gnb_t *target_gnb = NULL;
    uint32_t target_gnb_id;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_HandoverRequired_t *HandoverRequired = NULL;

    NGAP_HandoverRequiredIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_HandoverType_t *HandoverType = NULL;
    NGAP_Cause_t *Cause = NULL;
    NGAP_TargetID_t *TargetID = NULL;
    NGAP_TargetRANNodeID_t *targetRANNodeID = NULL;
    NGAP_GlobalRANNodeID_t *globalRANNodeID = NULL;
    NGAP_GlobalGNB_ID_t *globalGNB_ID = NULL;
    NGAP_PDUSessionResourceListHORqd_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceItemHORqd_t *PDUSessionItem = NULL;
    OCTET_STRING_t *transfer = NULL;

    NGAP_SourceToTarget_TransparentContainer_t
        *SourceToTarget_TransparentContainer = NULL;

    amf_nsmf_pdusession_sm_context_param_t param;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);
    HandoverRequired = initiatingMessage->value.choice.HandoverRequired;
    ogs_assert(HandoverRequired);

    ogs_info("HandoverRequired");

    for (i = 0; i < OGS_ASN_LIST_COUNT(HandoverRequired->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(HandoverRequired->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_HandoverType:
            HandoverType = ie->value.choice.HandoverType;
            break;
        case NGAP_ProtocolIE_ID_id_Cause:
            Cause = ie->value.choice.Cause;
            break;
        case NGAP_ProtocolIE_ID_id_TargetID:
            TargetID = ie->value.choice.TargetID;
            break;
        case NGAP_ProtocolIE_ID_id_PDUSessionResourceListHORqd:
            PDUSessionList = ie->value.choice.PDUSessionResourceListHORqd;
            break;
        case NGAP_ProtocolIE_ID_id_SourceToTarget_TransparentContainer:
            SourceToTarget_TransparentContainer = ie->value.choice.SourceToTarget_TransparentContainer;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    if (!AMF_UE_NGAP_ID) {
        ogs_error("No AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (asn_INTEGER2uint64(AMF_UE_NGAP_ID, &amf_ue_ngap_id) != 0) {
        ogs_error("Invalid AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (amf_ue_ngap_id > MAX_AMF_UE_NGAP_ID) {
        ogs_error("Overflow AMF_UE_NGAP_ID(2^40-1, 0xffffffffff) [0x%llx]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    source_ue = ran_ue_find_by_amf_ue_ngap_id(amf_ue_ngap_id);
    if (!source_ue) {
        ogs_error("No RAN UE Context : AMF_UE_NGAP_ID[%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ogs_debug("    Source : RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
        (long long)source_ue->ran_ue_ngap_id,
        (long long)source_ue->amf_ue_ngap_id);

    amf_ue = amf_ue_find_by_id(source_ue->amf_ue_id);
    if (!amf_ue) {
        ogs_error("Cannot find AMF-UE Context [%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, &source_ue->ran_ue_ngap_id, &source_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!HandoverType) {
        ogs_error("No HandoverType");
        r = ngap_send_error_indication2(source_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!Cause) {
        ogs_error("No Cause");
        r = ngap_send_error_indication2(source_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!TargetID) {
        ogs_error("No TargetID");
        r = ngap_send_error_indication2(source_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (TargetID->present != NGAP_TargetID_PR_targetRANNodeID) {
        ogs_error("Not implemented TargetID[%d]", TargetID->present);
        r = ngap_send_error_indication2(source_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    targetRANNodeID = TargetID->choice.targetRANNodeID;
    if (!targetRANNodeID) {
        ogs_error("No targetRANNodeID");
        r = ngap_send_error_indication2(source_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    globalRANNodeID = targetRANNodeID->globalRANNodeID;
    if (!globalRANNodeID) {
        ogs_error("No globalRANNodeID");
        r = ngap_send_error_indication2(source_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (globalRANNodeID->present != NGAP_GlobalRANNodeID_PR_globalGNB_ID) {
        ogs_error("Not implemented globalRANNodeID[%d]",
                globalRANNodeID->present);
        r = ngap_send_error_indication2(source_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    globalGNB_ID = globalRANNodeID->choice.globalGNB_ID;
    if (!globalGNB_ID || !globalGNB_ID->gNB_ID) {
        ogs_error("No globalGNB_ID");
        r = ngap_send_error_indication2(source_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ogs_ngap_GNB_ID_to_uint32(globalGNB_ID->gNB_ID, &target_gnb_id);
    target_gnb = amf_gnb_find_by_gnb_id(target_gnb_id);
    if (!target_gnb) {
        ogs_error("Handover required : cannot find target gNB-id[0x%x]",
                target_gnb_id);
        r = ngap_send_error_indication2(source_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!PDUSessionList) {
        ogs_error("No PDUSessionList");
        r = ngap_send_error_indication2(source_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!SourceToTarget_TransparentContainer) {
        ogs_error("No SourceToTarget_TransparentContainer");
        r = ngap_send_error_indication2(source_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!SECURITY_CONTEXT_IS_VALID(amf_ue)) {
        ogs_error("No Security Context");
        r = ngap_send_error_indication2(source_ue,
                NGAP_Cause_PR_nas, NGAP_CauseNas_authentication_failure);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    target_ue = ran_ue_find_by_id(source_ue->target_ue_id);
    if (target_ue) {
    /*
     * Issue #3014
     *
     * 1. HandoverRequired
     * 2. HandoverRequest
     * 3. HandoverFailure
     * 4. UEContextReleaseCommand
     * 5. HandoverPreparationFailure
     *
     * If UEContextReleaseComplete is not received,
     * the Source-UE will have the Target-UE.
     *
     * 6. HandoverRequired
     *
     * There may be cases where the Source UE has a Target UE
     * from a previous HandoverRequired process. In this case,
     * it is recommended to force the deletion of the Target UE information
     * when receiving a new HandoverRequired.
     *
     * 7. HandoverRequest
     * 8. HandoverFailure
     * 9. UEContextReleaseCommand
     * 10. UEContextReleaseComplete
     * 11. HandoverPreparationFailure
     *
     * ... Crashed ...
     */
        ogs_warn("DELETE the previously used TARGET in SOURCE");
        ogs_warn("    Source : RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
            (long long)source_ue->ran_ue_ngap_id,
            (long long)source_ue->amf_ue_ngap_id);
        ogs_warn("    Target : RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
            (long long)target_ue->ran_ue_ngap_id,
            (long long)target_ue->amf_ue_ngap_id);
        source_ue_deassociate_target_ue(target_ue);
        ran_ue_remove(target_ue);
    }

    /* Target UE */
    target_ue = ran_ue_add(target_gnb, INVALID_UE_NGAP_ID);
    if (target_ue == NULL) {
        r = ngap_send_error_indication2(source_ue, NGAP_Cause_PR_misc,
                NGAP_CauseMisc_control_processing_overload);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    /* Source UE - Target UE associated */
    source_ue_associate_target_ue(source_ue, target_ue);

    /* Context Transfer */
    target_ue->ue_context_requested = source_ue->ue_context_requested;
    target_ue->initial_context_setup_request_sent =
            source_ue->initial_context_setup_request_sent;
    target_ue->initial_context_setup_response_received =
            source_ue->initial_context_setup_response_received;

    target_ue->psimask.activated = source_ue->psimask.activated;

    ogs_debug("    Target : RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
        (long long)target_ue->ran_ue_ngap_id,
        (long long)target_ue->amf_ue_ngap_id);

    /* Store HandoverType */
    amf_ue->handover.type = *HandoverType;

    /* Store Cause */
    amf_ue->handover.group = Cause->present;
    amf_ue->handover.cause = (int)Cause->choice.radioNetwork;

    /* Store Container */
    OGS_ASN_STORE_DATA(&amf_ue->handover.container,
            SourceToTarget_TransparentContainer);

    /* A mobile IAB-MT without PDU sessions hands over with a dummy PDU session, which no SMF knows: its PDU session
     * information goes to the target NG-RAN node only, with the No PDU Session Indication.
     * Basis: 3GPP TS 23.501 V19.9.0, clause 5.35A.3.4. */
    amf_ue->handover.dummy_pdu_session = false;
    OGS_ASN_CLEAR_DATA(&amf_ue->handover.dummy_transfer);
    PDUSessionItem = OGS_ASN_LIST_COUNT(PDUSessionList) ?
        (NGAP_PDUSessionResourceItemHORqd_t *)OGS_ASN_LIST_GET(PDUSessionList, 0) : NULL;
    if (PDUSessionItem && amf_ue_mbsr_dummy_pdu_session(amf_ue,
                OGS_ASN_LIST_COUNT(PDUSessionList), PDUSessionItem->pDUSessionID)) {
        amf_ue->handover.dummy_pdu_session = true;
        amf_ue->handover.dummy_psi = PDUSessionItem->pDUSessionID;
        OGS_ASN_STORE_DATA(&amf_ue->handover.dummy_transfer, &PDUSessionItem->handoverRequiredTransfer);

        amf_ue->nhcc++;
        ogs_kdf_nh_gnb(amf_ue->kamf, amf_ue->nh, amf_ue->nh);

        r = ngap_send_handover_request(amf_ue);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    for (i = 0; i < OGS_ASN_LIST_COUNT(PDUSessionList); i++) {
        amf_sess_t *sess = NULL;
        PDUSessionItem = (NGAP_PDUSessionResourceItemHORqd_t *)
            OGS_ASN_LIST_GET(PDUSessionList, i);

        if (!PDUSessionItem) {
            ogs_error("No PDUSessionResourceItemHORqd");
            r = ngap_send_error_indication2(source_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        transfer = &PDUSessionItem->handoverRequiredTransfer;
        if (!transfer) {
            ogs_error("No handoverRequiredTransfer");
            r = ngap_send_error_indication2(source_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (PDUSessionItem->pDUSessionID ==
                OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED) {
            ogs_error("PDU Session Identity is unassigned");
            r = ngap_send_error_indication2(source_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        sess = amf_sess_find_by_psi(amf_ue, PDUSessionItem->pDUSessionID);
        if (!sess) {
            ogs_error("Cannot find PDU Session ID [%d]",
                    (int)PDUSessionItem->pDUSessionID);
            r = ngap_send_error_indication2(source_ue,
                    NGAP_Cause_PR_radioNetwork,
                    NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (!SESSION_CONTEXT_IN_SMF(sess)) {
            ogs_error("Session Context is not in SMF [%d]",
                    (int)PDUSessionItem->pDUSessionID);
            r = ngap_send_error_indication2(source_ue,
                    NGAP_Cause_PR_radioNetwork,
                    NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        memset(&param, 0, sizeof(param));
        param.n2smbuf = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
        ogs_assert(param.n2smbuf);
        param.n2SmInfoType = OpenAPI_n2_sm_info_type_HANDOVER_REQUIRED;
        ogs_pkbuf_put_data(param.n2smbuf, transfer->buf, transfer->size);

        param.hoState = OpenAPI_ho_state_PREPARING;
        param.TargetID = TargetID;

        r = amf_sess_sbi_discover_and_send(
                OpenAPI_service_name_nsmf_pdusession, NULL,
                amf_nsmf_pdusession_build_update_sm_context,
                source_ue, sess,
                AMF_UPDATE_SM_CONTEXT_HANDOVER_REQUIRED, &param);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        ogs_pkbuf_free(param.n2smbuf);
    }

    /*
     * Update Security Context (NextHop)
     *
     * Defer NH/NCC derivation until every PDU session in the
     * HandoverRequired has been validated. An unknown or unassigned
     * PDU Session ID returns an ErrorIndication in the loop above;
     * advancing the NextHop chain before that point permanently loses
     * the current NextHop (in-place overwrite) and breaks subsequent
     * legitimate handovers (TS 33.501 6.9.2.3.2).
     */
    amf_ue->nhcc++;
    ogs_kdf_nh_gnb(amf_ue->kamf, amf_ue->nh, amf_ue->nh);
}

void ngap_handle_handover_request_ack(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r;

    amf_ue_t *amf_ue = NULL;
    ran_ue_t *source_ue = NULL, *target_ue = NULL;
    uint64_t amf_ue_ngap_id;
    amf_nsmf_pdusession_sm_context_param_t param;

    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_HandoverRequestAcknowledge_t *HandoverRequestAcknowledge = NULL;

    NGAP_HandoverRequestAcknowledgeIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_PDUSessionResourceAdmittedList_t *PDUSessionList = NULL;
    NGAP_PDUSessionResourceAdmittedItem_t *PDUSessionItem = NULL;
    OCTET_STRING_t *transfer = NULL;

    NGAP_TargetToSource_TransparentContainer_t
        *TargetToSource_TransparentContainer = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    successfulOutcome = message->choice.successfulOutcome;
    ogs_assert(successfulOutcome);
    HandoverRequestAcknowledge = successfulOutcome->value.choice.HandoverRequestAcknowledge;
    ogs_assert(HandoverRequestAcknowledge);

    ogs_debug("HandoverRequestAcknowledge");

    for (i = 0; i < OGS_ASN_LIST_COUNT(HandoverRequestAcknowledge->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(HandoverRequestAcknowledge->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_PDUSessionResourceAdmittedList:
            PDUSessionList = ie->value.choice.PDUSessionResourceAdmittedList;
            break;
        case NGAP_ProtocolIE_ID_id_TargetToSource_TransparentContainer:
            TargetToSource_TransparentContainer = ie->value.choice.TargetToSource_TransparentContainer;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    if (!RAN_UE_NGAP_ID) {
        ogs_error("No RAN_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, NULL, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!AMF_UE_NGAP_ID) {
        ogs_error("No AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (asn_INTEGER2uint64(AMF_UE_NGAP_ID, &amf_ue_ngap_id) != 0) {
        ogs_error("Invalid AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (amf_ue_ngap_id > MAX_AMF_UE_NGAP_ID) {
        ogs_error("Overflow AMF_UE_NGAP_ID(2^40-1, 0xffffffffff) [0x%llx]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    target_ue = ran_ue_find_by_amf_ue_ngap_id(amf_ue_ngap_id);
    if (!target_ue) {
        ogs_error("No RAN UE Context : AMF_UE_NGAP_ID[%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!RAN_UE_NGAP_ID) {
        ogs_error("No RAN_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, NULL, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    target_ue->ran_ue_ngap_id = *RAN_UE_NGAP_ID;

    /* This AMF is the target AMF of a handover with AMF relocation: there is no source NG connection, the source AMF
     * is answered. The PDU Session Resources Admitted List is ignored, as the handover is for a mobile IAB node
     * without PDU sessions. Basis: 3GPP TS 38.413 V19.4.0, clause 8.4.2.2. */
    amf_ue = amf_ue_find_by_id(target_ue->amf_ue_id);
    if (amf_ue && amf_ue->handover.relocation.target_amf) {
        if (!TargetToSource_TransparentContainer) {
            ogs_error("No TargetToSource_TransparentContainer");
            r = ngap_send_error_indication(
                    gnb, &target_ue->ran_ue_ngap_id, &target_ue->amf_ue_ngap_id,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }
        r = amf_namf_comm_send_ue_context_created(
                amf_ue, TargetToSource_TransparentContainer);
        ogs_expect(r == OGS_OK);
        return;
    }

    source_ue = ran_ue_find_by_id(target_ue->source_ue_id);
    if (!source_ue) {
        ogs_error("Cannot find Source-UE Context [%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, &target_ue->ran_ue_ngap_id, &target_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_inconsistent_remote_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    amf_ue = amf_ue_find_by_id(target_ue->amf_ue_id);
    if (!amf_ue) {
        ogs_error("Cannot find AMF-UE Context [%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, &target_ue->ran_ue_ngap_id, &target_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ogs_debug("    Source : RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
        (long long)source_ue->ran_ue_ngap_id,
        (long long)source_ue->amf_ue_ngap_id);
    ogs_debug("    Target : RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
        (long long)target_ue->ran_ue_ngap_id,
        (long long)target_ue->amf_ue_ngap_id);

    if (!PDUSessionList && !amf_ue->handover.dummy_pdu_session) {
        ogs_error("No PDUSessionList");
        r = ngap_send_error_indication2(target_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!TargetToSource_TransparentContainer) {
        ogs_error("No TargetToSource_TransparentContainer");
        r = ngap_send_error_indication2(target_ue,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    /* Store Container */
    OGS_ASN_STORE_DATA(&amf_ue->handover.container,
            TargetToSource_TransparentContainer);

    /* The target NG-RAN node was asked for the dummy PDU session of an MBSR, and the AMF ignores the PDU Session
     * Resources Admitted List of the answer: no SMF is involved, the source NG-RAN node is answered at once.
     * Basis: 3GPP TS 38.413 V19.4.0, clause 8.4.2.2. */
    if (amf_ue->handover.dummy_pdu_session) {
        r = ngap_send_handover_command(amf_ue);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    for (i = 0; i < OGS_ASN_LIST_COUNT(PDUSessionList); i++) {
        amf_sess_t *sess = NULL;
        PDUSessionItem = (NGAP_PDUSessionResourceAdmittedItem_t *)
            OGS_ASN_LIST_GET(PDUSessionList, i);

        if (!PDUSessionItem) {
            ogs_error("No PDUSessionResourceAdmittedItem");
            r = ngap_send_error_indication2(target_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        transfer = &PDUSessionItem->handoverRequestAcknowledgeTransfer;
        if (!transfer) {
            ogs_error("No handoverRequestAcknowledgeTransfer");
            r = ngap_send_error_indication2(target_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (PDUSessionItem->pDUSessionID ==
                OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED) {
            ogs_error("PDU Session Identity is unassigned");
            r = ngap_send_error_indication2(target_ue,
                    NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        sess = amf_sess_find_by_psi(amf_ue, PDUSessionItem->pDUSessionID);
        if (!sess) {
            ogs_error("Cannot find PDU Session ID [%d]",
                    (int)PDUSessionItem->pDUSessionID);
            r = ngap_send_error_indication2(target_ue,
                    NGAP_Cause_PR_radioNetwork,
                    NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (!SESSION_CONTEXT_IN_SMF(sess)) {
            ogs_error("Session Context is not in SMF [%d]",
                    (int)PDUSessionItem->pDUSessionID);
            r = ngap_send_error_indication2(target_ue,
                    NGAP_Cause_PR_radioNetwork,
                    NGAP_CauseRadioNetwork_unknown_PDU_session_ID);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        memset(&param, 0, sizeof(param));
        param.n2smbuf = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
        ogs_assert(param.n2smbuf);
        param.n2SmInfoType = OpenAPI_n2_sm_info_type_HANDOVER_REQ_ACK;
        ogs_pkbuf_put_data(param.n2smbuf, transfer->buf, transfer->size);

        param.hoState = OpenAPI_ho_state_PREPARED;

        r = amf_sess_sbi_discover_and_send(
                OpenAPI_service_name_nsmf_pdusession, NULL,
                amf_nsmf_pdusession_build_update_sm_context,
                target_ue, sess,
                AMF_UPDATE_SM_CONTEXT_HANDOVER_REQ_ACK, &param);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        ogs_pkbuf_free(param.n2smbuf);
    }
}

void ngap_handle_handover_failure(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r;

    ran_ue_t *source_ue = NULL, *target_ue = NULL;
    uint64_t amf_ue_ngap_id;

    NGAP_UnsuccessfulOutcome_t *unsuccessfulOutcome = NULL;
    NGAP_HandoverFailure_t *HandoverFailure = NULL;

    NGAP_HandoverFailureIEs_t *ie = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_Cause_t *Cause = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    unsuccessfulOutcome = message->choice.unsuccessfulOutcome;
    ogs_assert(unsuccessfulOutcome);
    HandoverFailure = unsuccessfulOutcome->value.choice.HandoverFailure;
    ogs_assert(HandoverFailure);

    ogs_debug("HandoverFailure");

    for (i = 0; i < OGS_ASN_LIST_COUNT(HandoverFailure->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(HandoverFailure->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_Cause:
            Cause = ie->value.choice.Cause;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    if (!AMF_UE_NGAP_ID) {
        ogs_error("No AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, NULL, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (asn_INTEGER2uint64(AMF_UE_NGAP_ID, &amf_ue_ngap_id) != 0) {
        ogs_error("Invalid AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, NULL, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (amf_ue_ngap_id > MAX_AMF_UE_NGAP_ID) {
        ogs_error("Overflow AMF_UE_NGAP_ID(2^40-1, 0xffffffffff) [0x%llx]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(gnb, NULL, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    target_ue = ran_ue_find_by_amf_ue_ngap_id(amf_ue_ngap_id);
    if (!target_ue) {
        ogs_error("No RAN UE Context : AMF_UE_NGAP_ID[%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, NULL, &amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    /* The target AMF of a handover with AMF relocation answers the source AMF, and the UE context that the request
     * created is removed: the target NG-RAN node has no UE context after a failure. */
    if (target_ue->amf_ue_id) {
        amf_ue_t *relocated = amf_ue_find_by_id(target_ue->amf_ue_id);

        if (relocated && relocated->handover.relocation.target_amf) {
            amf_namf_comm_send_ue_context_create_error(relocated);
            ran_ue_remove(target_ue);
            amf_ue_remove(relocated);
            return;
        }
    }

    source_ue = ran_ue_find_by_id(target_ue->source_ue_id);
    if (!source_ue) {
        ogs_error("Cannot find Source-UE Context [%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, &target_ue->ran_ue_ngap_id, &target_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_inconsistent_remote_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ogs_debug("    Source : RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
        (long long)source_ue->ran_ue_ngap_id,
        (long long)source_ue->amf_ue_ngap_id);
    ogs_debug("    Target : RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
        (long long)target_ue->ran_ue_ngap_id,
        (long long)target_ue->amf_ue_ngap_id);

    if (!Cause) {
        ogs_error("No Cause");
        r = ngap_send_error_indication(
                gnb, &target_ue->ran_ue_ngap_id, &target_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    ogs_debug("    Cause[Group:%d Cause:%d]",
            Cause->present, (int)Cause->choice.radioNetwork);

    r = ngap_send_handover_preparation_failure(source_ue, Cause);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);

    r = ngap_send_ran_ue_context_release_command(target_ue,
            NGAP_Cause_PR_radioNetwork, NGAP_CauseRadioNetwork_ho_failure_in_target_5GC_ngran_node_or_target_system,
            NGAP_UE_CTX_REL_NG_HANDOVER_FAILURE, 0);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);
}

void ngap_handle_handover_cancel(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r;

    amf_ue_t *amf_ue = NULL;
    amf_sess_t *sess = NULL;
    ran_ue_t *source_ue = NULL, *target_ue = NULL;
    uint64_t amf_ue_ngap_id;
    amf_nsmf_pdusession_sm_context_param_t param;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_HandoverCancel_t *HandoverCancel = NULL;

    NGAP_HandoverCancelIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_Cause_t *Cause = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);
    HandoverCancel = initiatingMessage->value.choice.HandoverCancel;
    ogs_assert(HandoverCancel);

    ogs_debug("HandoverCancel");

    for (i = 0; i < OGS_ASN_LIST_COUNT(HandoverCancel->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(HandoverCancel->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_Cause:
            Cause = ie->value.choice.Cause;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    if (!AMF_UE_NGAP_ID) {
        ogs_error("No AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (asn_INTEGER2uint64(AMF_UE_NGAP_ID, &amf_ue_ngap_id) != 0) {
        ogs_error("Invalid AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (amf_ue_ngap_id > MAX_AMF_UE_NGAP_ID) {
        ogs_error("Overflow AMF_UE_NGAP_ID(2^40-1, 0xffffffffff) [0x%llx]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    source_ue = ran_ue_find_by_amf_ue_ngap_id(amf_ue_ngap_id);
    if (!source_ue) {
        ogs_error("No RAN UE Context : AMF_UE_NGAP_ID[%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    amf_ue = amf_ue_find_by_id(source_ue->amf_ue_id);
    if (!amf_ue) {
        ogs_error("Cannot find AMF-UE Context [%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, &source_ue->ran_ue_ngap_id, &source_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ogs_debug("    Source : RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
        (long long)source_ue->ran_ue_ngap_id,
        (long long)source_ue->amf_ue_ngap_id);
    /* The target may have released the UE already */
    target_ue = ran_ue_find_by_id(source_ue->target_ue_id);
    if (target_ue)
        ogs_debug("    Target : RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
            (long long)target_ue->ran_ue_ngap_id,
            (long long)target_ue->amf_ue_ngap_id);

    if (!Cause) {
        ogs_error("No Cause");
        r = ngap_send_error_indication(
                gnb, &source_ue->ran_ue_ngap_id, &source_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    ogs_debug("    Cause[Group:%d Cause:%d]",
            Cause->present, (int)Cause->choice.radioNetwork);

    ogs_list_for_each(&amf_ue->sess_list, sess) {
        if (!SESSION_CONTEXT_IN_SMF(sess)) {
            ogs_error("Session Context is not in SMF [%d]", sess->psi);
            r = ngap_send_error_indication2(source_ue,
                    NGAP_Cause_PR_radioNetwork,
                    NGAP_CauseRadioNetwork_handover_cancelled);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        memset(&param, 0, sizeof(param));
        param.hoState = OpenAPI_ho_state_CANCELLED;
        param.ngApCause.group = Cause->present;
        param.ngApCause.value = (int)Cause->choice.radioNetwork;

        r = amf_sess_sbi_discover_and_send(
                OpenAPI_service_name_nsmf_pdusession, NULL,
                amf_nsmf_pdusession_build_update_sm_context,
                source_ue, sess, AMF_UPDATE_SM_CONTEXT_HANDOVER_CANCEL, &param);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
    }
}

void ngap_handle_uplink_ran_status_transfer(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r;

    amf_ue_t *amf_ue = NULL;
    ran_ue_t *source_ue = NULL, *target_ue = NULL;
    uint64_t amf_ue_ngap_id;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_UplinkRANStatusTransfer_t *UplinkRANStatusTransfer = NULL;

    NGAP_UplinkRANStatusTransferIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_RANStatusTransfer_TransparentContainer_t
        *RANStatusTransfer_TransparentContainer = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);
    UplinkRANStatusTransfer = initiatingMessage->value.choice.UplinkRANStatusTransfer;
    ogs_assert(UplinkRANStatusTransfer);

    ogs_debug("UplinkRANStatusTransfer");

    for (i = 0; i < OGS_ASN_LIST_COUNT(UplinkRANStatusTransfer->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(UplinkRANStatusTransfer->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_RANStatusTransfer_TransparentContainer:
            RANStatusTransfer_TransparentContainer = ie->value.choice.RANStatusTransfer_TransparentContainer;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    if (!AMF_UE_NGAP_ID) {
        ogs_error("No AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (asn_INTEGER2uint64(AMF_UE_NGAP_ID, &amf_ue_ngap_id) != 0) {
        ogs_error("Invalid AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (amf_ue_ngap_id > MAX_AMF_UE_NGAP_ID) {
        ogs_error("Overflow AMF_UE_NGAP_ID(2^40-1, 0xffffffffff) [0x%llx]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    source_ue = ran_ue_find_by_amf_ue_ngap_id(amf_ue_ngap_id);
    if (!source_ue) {
        ogs_error("No RAN UE Context : AMF_UE_NGAP_ID[%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    target_ue = ran_ue_find_by_id(source_ue->target_ue_id);
    if (!target_ue) {
        ogs_error("Cannot find Source-UE Context [%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, &source_ue->ran_ue_ngap_id, &source_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_inconsistent_remote_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    amf_ue = amf_ue_find_by_id(source_ue->amf_ue_id);
    if (!amf_ue) {
        ogs_error("Cannot find AMF-UE Context [%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, &source_ue->ran_ue_ngap_id, &source_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ogs_debug("    Source : RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
        (long long)source_ue->ran_ue_ngap_id,
        (long long)source_ue->amf_ue_ngap_id);
    ogs_debug("    Target : RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
        (long long)target_ue->ran_ue_ngap_id,
        (long long)target_ue->amf_ue_ngap_id);

    if (!RANStatusTransfer_TransparentContainer) {
        ogs_error("No RANStatusTransfer_TransparentContainer");
        r = ngap_send_error_indication(
                gnb, &source_ue->ran_ue_ngap_id, &source_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    r = ngap_send_downlink_ran_status_transfer(
            target_ue, RANStatusTransfer_TransparentContainer);
    ogs_expect(r == OGS_OK);
    /* ogs_asn_copy_ie() could be failed from received packet.
     * So we should not use ogs_assert(r != OGS_ERROR).*/
}

void ngap_handle_handover_notification(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r;
    int xact_count;
    bool relocated = false;

    amf_ue_t *amf_ue = NULL;
    amf_sess_t *sess = NULL;
    ran_ue_t *source_ue = NULL, *target_ue = NULL;
    uint64_t amf_ue_ngap_id;
    amf_nsmf_pdusession_sm_context_param_t param;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_HandoverNotify_t *HandoverNotify = NULL;

    NGAP_HandoverNotifyIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_UserLocationInformation_t *UserLocationInformation = NULL;
    NGAP_UserLocationInformationNR_t *UserLocationInformationNR = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);
    HandoverNotify = initiatingMessage->value.choice.HandoverNotify;
    ogs_assert(HandoverNotify);

    ogs_debug("HandoverNotify");

    for (i = 0; i < OGS_ASN_LIST_COUNT(HandoverNotify->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(HandoverNotify->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_UserLocationInformation:
            UserLocationInformation = ie->value.choice.UserLocationInformation;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    if (!AMF_UE_NGAP_ID) {
        ogs_error("No AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (asn_INTEGER2uint64(AMF_UE_NGAP_ID, &amf_ue_ngap_id) != 0) {
        ogs_error("Invalid AMF_UE_NGAP_ID");
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (amf_ue_ngap_id > MAX_AMF_UE_NGAP_ID) {
        ogs_error("Overflow AMF_UE_NGAP_ID(2^40-1, 0xffffffffff) [0x%llx]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(gnb, (uint64_t *)RAN_UE_NGAP_ID, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    target_ue = ran_ue_find_by_amf_ue_ngap_id(amf_ue_ngap_id);
    if (!target_ue) {
        ogs_error("No RAN UE Context : AMF_UE_NGAP_ID[%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, (uint64_t *)RAN_UE_NGAP_ID, &amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    /* The target AMF of a handover with AMF relocation has no source NG connection */
    amf_ue = amf_ue_find_by_id(target_ue->amf_ue_id);
    relocated = amf_ue && amf_ue->handover.relocation.target_amf;

    source_ue = ran_ue_find_by_id(target_ue->source_ue_id);
    if (!source_ue && !relocated) {
        ogs_error("Cannot find Source-UE Context [%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, &target_ue->ran_ue_ngap_id, &target_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_inconsistent_remote_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    amf_ue = amf_ue_find_by_id(target_ue->amf_ue_id);
    if (!amf_ue) {
        ogs_error("Cannot find AMF-UE Context [%lld]",
                (long long)amf_ue_ngap_id);
        r = ngap_send_error_indication(
                gnb, &target_ue->ran_ue_ngap_id, &target_ue->amf_ue_ngap_id,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_unknown_local_UE_NGAP_ID);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (!UserLocationInformation) {
        ogs_error("No UserLocationInformation");
        r = ngap_send_error_indication(gnb, &target_ue->ran_ue_ngap_id, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    if (UserLocationInformation->present !=
            NGAP_UserLocationInformation_PR_userLocationInformationNR) {
        ogs_error("Not implemented UserLocationInformation[%d]",
                UserLocationInformation->present);
        r = ngap_send_error_indication(gnb, &target_ue->ran_ue_ngap_id, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_unspecified);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    amf_ue_associate_ran_ue(amf_ue, target_ue);

    UserLocationInformationNR =
        UserLocationInformation->choice.userLocationInformationNR;
    if (!UserLocationInformationNR || !UserLocationInformationNR->nR_CGI ||
            !UserLocationInformationNR->tAI) {
        ogs_error("No UserLocationInformationNR");
        r = ngap_send_error_indication(gnb, &target_ue->ran_ue_ngap_id, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }
    ogs_ngap_ASN_to_nr_cgi(
            UserLocationInformationNR->nR_CGI, &target_ue->saved.nr_cgi);
    target_ue->saved.nr_cgi_gnb_id_length = gnb->gnb_id_length;
    ogs_ngap_ASN_to_5gs_tai(
            UserLocationInformationNR->tAI, &target_ue->saved.nr_tai);
    ngap_additional_uli_from_asn(
            UserLocationInformationNR, &target_ue->saved.additional_uli);

    if (source_ue) {
        ogs_debug("    Source : RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
            (long long)source_ue->ran_ue_ngap_id,
            (long long)source_ue->amf_ue_ngap_id);
        ogs_debug("    Source : TAC[%d] CellID[0x%llx]",
            source_ue->saved.nr_tai.tac.v,
            (long long)source_ue->saved.nr_cgi.cell_id);
    }
    ogs_debug("    Target : RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] ",
        (long long)target_ue->ran_ue_ngap_id,
        (long long)target_ue->amf_ue_ngap_id);
    ogs_debug("    Target : TAC[%d] CellID[0x%llx]",
        target_ue->saved.nr_tai.tac.v,
        (long long)target_ue->saved.nr_cgi.cell_id);

    /* Copy Stream-No/TAI/ECGI from ran_ue */
    amf_ue->gnb_ostream_id = target_ue->gnb_ostream_id;
    memcpy(&amf_ue->nr_tai, &target_ue->saved.nr_tai, sizeof(ogs_5gs_tai_t));
    memcpy(&amf_ue->nr_cgi, &target_ue->saved.nr_cgi, sizeof(ogs_nr_cgi_t));
    amf_ue->nr_cgi_gnb_id_length = target_ue->saved.nr_cgi_gnb_id_length;
    amf_ue->additional_uli = target_ue->saved.additional_uli;
    amf_evts_ue_location_changed(amf_ue);

    /* The handover has been successful in the target side: the source AMF is told, and releases the UE context and the
     * source NG connection. No SMF is involved. Basis: 3GPP TS 29.518 V19.8.0, clause 5.2.2.3.6.2. */
    if (relocated) {
        amf_ue->handover.relocation.target_amf = false;
        r = amf_namf_comm_send_handover_completed(amf_ue);
        ogs_expect(r == OGS_OK);
        return;
    }

    r = ngap_send_ran_ue_context_release_command(source_ue,
            NGAP_Cause_PR_radioNetwork,
            NGAP_CauseRadioNetwork_successful_handover,
            NGAP_UE_CTX_REL_NG_HANDOVER_COMPLETE,
            ogs_local_conf()->time.handover.duration);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);

    /* Save the number of ongoing SMF transactions before processing sessions */
    xact_count = amf_sess_xact_count(amf_ue);

    ogs_list_for_each(&amf_ue->sess_list, sess) {
        if (!SESSION_CONTEXT_IN_SMF(sess)) {
            /* Warn if this UE session is not handled by SMF and skip it */
            ogs_warn("Session Context is not in SMF [%d]", sess->psi);
            continue;
        }

        memset(&param, 0, sizeof(param));
        param.hoState = OpenAPI_ho_state_COMPLETED;

        r = amf_sess_sbi_discover_and_send(
                OpenAPI_service_name_nsmf_pdusession, NULL,
                amf_nsmf_pdusession_build_update_sm_context,
                source_ue, sess, AMF_UPDATE_SM_CONTEXT_HANDOVER_NOTIFY, &param);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
    }

    /*
     * If no SMF sessions were processed (transaction count unchanged),
     * send partial-handover error. An MBSR that hands over with a dummy PDU session has no PDU session: no SMF is involved.
     * Basis: 3GPP TS 23.501 V19.9.0, clause 5.35A.3.4.
     */
    if (xact_count == amf_sess_xact_count(amf_ue) && !amf_ue->handover.dummy_pdu_session) {
        ogs_error("No SMF sessions were processed");
        r = ngap_send_error_indication2(source_ue,
                NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_partial_handover);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
    }
}

void ngap_handle_ran_configuration_update(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, j, k, r;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_RANConfigurationUpdate_t *RANConfigurationUpdate = NULL;

    NGAP_RANConfigurationUpdateIEs_t *ie = NULL;
    NGAP_GlobalRANNodeID_t *GlobalRANNodeID = NULL;
    NGAP_GlobalGNB_ID_t *globalGNB_ID = NULL;
    NGAP_SupportedTAList_t *SupportedTAList = NULL;
    NGAP_PagingDRX_t *PagingDRX = NULL;

    NGAP_Cause_PR group = NGAP_Cause_PR_NOTHING;
    long cause = 0;

    uint32_t gnb_id;
    uint8_t gnb_id_length = 0;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);
    RANConfigurationUpdate = initiatingMessage->value.choice.RANConfigurationUpdate;
    ogs_assert(RANConfigurationUpdate);

    ogs_debug("RANConfigurationUpdate");

    for (i = 0; i < OGS_ASN_LIST_COUNT(RANConfigurationUpdate->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(RANConfigurationUpdate->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_GlobalRANNodeID:
            GlobalRANNodeID = ie->value.choice.GlobalRANNodeID;
            break;
        case NGAP_ProtocolIE_ID_id_SupportedTAList:
            SupportedTAList = ie->value.choice.SupportedTAList;
            break;
        case NGAP_ProtocolIE_ID_id_DefaultPagingDRX:
            PagingDRX = ie->value.choice.PagingDRX;
            break;
        default:
            break;
        }
    }

    if (GlobalRANNodeID) {
        globalGNB_ID = GlobalRANNodeID->choice.globalGNB_ID;
        if (!globalGNB_ID) {
            ogs_error("No globalGNB_ID");
            group = NGAP_Cause_PR_protocol;
            cause = NGAP_CauseProtocol_semantic_error;
            r = ngap_send_ran_configuration_update_failure(gnb, group, cause);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (!globalGNB_ID->gNB_ID) {
            ogs_error("No globalGNB_ID");
            group = NGAP_Cause_PR_protocol;
            cause = NGAP_CauseProtocol_semantic_error;
            r = ngap_send_ran_configuration_update_failure(gnb, group, cause);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (!gnb_id_length_from_global_gnb_id(globalGNB_ID, &gnb_id_length)) {
            group = NGAP_Cause_PR_protocol;
            cause = NGAP_CauseProtocol_semantic_error;
            r = ngap_send_ran_configuration_update_failure(gnb, group, cause);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        ogs_ngap_GNB_ID_to_uint32(globalGNB_ID->gNB_ID, &gnb_id);
        ogs_debug("    IP[%s] GNB_ID[0x%x] GNB_ID_LENGTH[%d]",
                OGS_ADDR(gnb->sctp.addr, buf), gnb_id, gnb_id_length);

        ogs_assert(OGS_OK == amf_gnb_set_gnb_id(gnb, gnb_id, gnb_id_length));
    }

    if (SupportedTAList) {
        /* Parse Supported TA */
        for (i = 0, gnb->num_of_supported_ta_list = 0;
                i < OGS_ASN_LIST_COUNT(SupportedTAList) &&
                gnb->num_of_supported_ta_list < OGS_MAX_NUM_OF_SUPPORTED_TA;
                    i++) {
            NGAP_SupportedTAItem_t *SupportedTAItem = NULL;

            if (gnb->num_of_supported_ta_list >=
                    OGS_ARRAY_SIZE(gnb->supported_ta_list)) {
                ogs_error("OVERFLOW GNB->num_of_supported_ta_list "
                        "[%d:%d:%d]",
                        gnb->num_of_supported_ta_list,
                        OGS_MAX_NUM_OF_SUPPORTED_TA,
                        (int)OGS_ARRAY_SIZE(gnb->supported_ta_list));
                break;
            }

            SupportedTAItem = (NGAP_SupportedTAItem_t *)
                    OGS_ASN_LIST_GET(SupportedTAList, i);
            if (!SupportedTAItem) {
                ogs_error("No SupportedTAItem");
                group = NGAP_Cause_PR_protocol;
                cause = NGAP_CauseProtocol_semantic_error;
                r = ngap_send_ran_configuration_update_failure(
                        gnb, group, cause);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);
                return;
            }

            if (!SupportedTAItem->broadcastPLMNList) {
                ogs_error("No BroadcastPLMNList");
                group = NGAP_Cause_PR_protocol;
                cause = NGAP_CauseProtocol_semantic_error;
                r = ngap_send_ran_configuration_update_failure(
                        gnb, group, cause);
                ogs_expect(r == OGS_OK);
                ogs_assert(r != OGS_ERROR);
                return;
            }

            ogs_asn_OCTET_STRING_to_uint24(&SupportedTAItem->tAC,
                &gnb->supported_ta_list[i].tac);

            ogs_debug("    TAC[%d]", gnb->supported_ta_list[i].tac.v);

            for (j = 0, gnb->supported_ta_list[i].num_of_bplmn_list = 0;
                    j < OGS_ASN_LIST_COUNT(SupportedTAItem->broadcastPLMNList) &&
                    gnb->supported_ta_list[i].num_of_bplmn_list <
                        OGS_MAX_NUM_OF_BPLMN;
                            j++) {

                NGAP_BroadcastPLMNItem_t *BroadcastPLMNItem = NULL;
                NGAP_PLMNIdentity_t *pLMNIdentity = NULL;

                if (gnb->supported_ta_list[i].num_of_bplmn_list >=
                        OGS_ARRAY_SIZE(gnb->supported_ta_list[i].bplmn_list)) {
                    ogs_error("OVERFLOW GNB->supported_ta_list."
                            "num_of_bplm_list [%d:%d:%d]",
                            gnb->supported_ta_list[i].num_of_bplmn_list,
                            OGS_MAX_NUM_OF_BPLMN,
                            (int)OGS_ARRAY_SIZE(
                                gnb->supported_ta_list[i].bplmn_list));
                    break;
                }

                BroadcastPLMNItem = (NGAP_BroadcastPLMNItem_t *)
                        OGS_ASN_LIST_GET(SupportedTAItem->broadcastPLMNList, j);
                if (!BroadcastPLMNItem) {
                    ogs_error("No BroadcastPLMNItem");
                    group = NGAP_Cause_PR_protocol;
                    cause = NGAP_CauseProtocol_semantic_error;
                    r = ngap_send_ran_configuration_update_failure(
                            gnb, group, cause);
                    ogs_expect(r == OGS_OK);
                    ogs_assert(r != OGS_ERROR);
                    return;
                }

                pLMNIdentity = (NGAP_PLMNIdentity_t *)
                        &BroadcastPLMNItem->pLMNIdentity;
                ogs_assert(pLMNIdentity);

                if (pLMNIdentity->size != sizeof(ogs_plmn_id_t)) {
                    ogs_error("Invalid PLMNIdentity size = %d (expected %d)",
                            (int)pLMNIdentity->size,
                            (int)sizeof(ogs_plmn_id_t));
                    group = NGAP_Cause_PR_protocol;
                    cause = NGAP_CauseProtocol_semantic_error;
                    r = ngap_send_ran_configuration_update_failure(
                            gnb, group, cause);
                    ogs_expect(r == OGS_OK);
                    ogs_assert(r != OGS_ERROR);
                    return;
                }

                if (!BroadcastPLMNItem->tAISliceSupportList) {
                    ogs_error("No TAISliceSupportList");
                    group = NGAP_Cause_PR_protocol;
                    cause = NGAP_CauseProtocol_semantic_error;
                    r = ngap_send_ran_configuration_update_failure(
                            gnb, group, cause);
                    ogs_expect(r == OGS_OK);
                    ogs_assert(r != OGS_ERROR);
                    return;
                }

                memcpy(&gnb->supported_ta_list[i].bplmn_list[j].plmn_id,
                        pLMNIdentity->buf, sizeof(ogs_plmn_id_t));
                ogs_debug("    PLMN_ID[MCC:%d MNC:%d]",
                    ogs_plmn_id_mcc(&gnb->supported_ta_list[i].
                        bplmn_list[j].plmn_id),
                    ogs_plmn_id_mnc(&gnb->supported_ta_list[i].
                        bplmn_list[j].plmn_id));

                for (k = 0, gnb->supported_ta_list[i].
                                bplmn_list[j].num_of_s_nssai = 0;
                        k < OGS_ASN_LIST_COUNT(BroadcastPLMNItem->tAISliceSupportList) &&
                        gnb->supported_ta_list[i].bplmn_list[j].num_of_s_nssai <
                            OGS_MAX_NUM_OF_SLICE_SUPPORT;
                                k++) {
                    NGAP_SliceSupportItem_t *SliceSupportItem = NULL;
                    NGAP_S_NSSAI_t *s_NSSAI = NULL;

                    if (gnb->supported_ta_list[i].
                            bplmn_list[j].num_of_s_nssai >=
                            OGS_ARRAY_SIZE(gnb->supported_ta_list[i].
                                bplmn_list[j].s_nssai)) {
                        ogs_error("OVERFLOW GNB->num_of_supported_ta_list."
                                "bplmn_list.num_of_s_nssai"
                                "[%d:%d:%d]",
                                gnb->supported_ta_list[i].bplmn_list[j].
                                    num_of_s_nssai,
                                OGS_MAX_NUM_OF_SLICE_SUPPORT,
                                (int)OGS_ARRAY_SIZE(gnb->supported_ta_list[i].
                                    bplmn_list[j].s_nssai));
                        break;
                    }

                    SliceSupportItem = (NGAP_SliceSupportItem_t *)
                        OGS_ASN_LIST_GET(BroadcastPLMNItem->tAISliceSupportList, k);
                    if (!SliceSupportItem) {
                        ogs_error("No SliceSupportItem");
                        group = NGAP_Cause_PR_protocol;
                        cause = NGAP_CauseProtocol_semantic_error;
                        r = ngap_send_ran_configuration_update_failure(
                                gnb, group, cause);
                        ogs_expect(r == OGS_OK);
                        ogs_assert(r != OGS_ERROR);
                        return;
                    }

                    s_NSSAI = SliceSupportItem->s_NSSAI;
                    if (!s_NSSAI) {
                        ogs_error("No S-NSSAI");
                        group = NGAP_Cause_PR_protocol;
                        cause = NGAP_CauseProtocol_semantic_error;
                        r = ngap_send_ran_configuration_update_failure(
                                gnb, group, cause);
                        ogs_expect(r == OGS_OK);
                        ogs_assert(r != OGS_ERROR);
                        return;
                    }

                    ogs_asn_OCTET_STRING_to_uint8(&s_NSSAI->sST,
                        &gnb->supported_ta_list[i].
                            bplmn_list[j].s_nssai[k].sst);
                    if (!s_NSSAI->sD) {
                        gnb->supported_ta_list[i].bplmn_list[j].
                            s_nssai[k].sd.v = OGS_S_NSSAI_NO_SD_VALUE;
                    } else {
                        ogs_asn_OCTET_STRING_to_uint24(s_NSSAI->sD,
                        &gnb->supported_ta_list[i].bplmn_list[j].s_nssai[k].sd);
                    }

                    ogs_debug("    S_NSSAI[SST:%d SD:0x%x]",
                        gnb->supported_ta_list[i].bplmn_list[j].s_nssai[k].sst,
                        gnb->supported_ta_list[i].bplmn_list[j].
                            s_nssai[k].sd.v);

                    gnb->supported_ta_list[i].bplmn_list[j].num_of_s_nssai++;
                }

                gnb->supported_ta_list[i].num_of_bplmn_list++;
            }

            gnb->num_of_supported_ta_list++;
        }

        if (gnb->num_of_supported_ta_list == 0) {
            ogs_warn("RANConfigurationUpdate failure:");
            ogs_warn("    No supported TA exist in request");
            group = NGAP_Cause_PR_protocol;
            cause =
                NGAP_CauseProtocol_message_not_compatible_with_receiver_state;

            r = ngap_send_ran_configuration_update_failure(gnb, group, cause);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (!served_tai_is_found(gnb)) {
            ogs_warn("RANConfigurationUpdate failure:");
            ogs_warn("    Cannot find Served TAI. "
                        "Check 'amf.tai' configuration");
            group = NGAP_Cause_PR_misc;
            cause = NGAP_CauseMisc_unknown_PLMN_or_SNPN;

            r = ngap_send_ran_configuration_update_failure(gnb, group, cause);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }

        if (!s_nssai_is_found(gnb)) {
            ogs_warn("RANConfigurationUpdate failure:");
            ogs_warn("    Cannot find S_NSSAI. "
                        "Check 'amf.plmn_support.s_nssai' configuration");
            group = NGAP_Cause_PR_radioNetwork;
            cause = NGAP_CauseRadioNetwork_slice_not_supported;

            r = ngap_send_ran_configuration_update_failure(gnb, group, cause);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
            return;
        }
    }

    if (PagingDRX)
        ogs_debug("    PagingDRX[%ld]", *PagingDRX);

    ogs_expect(OGS_OK == ngap_send_ran_configuration_update_ack(gnb));
}

void ngap_handle_ng_reset(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    char buf[OGS_ADDRSTRLEN];
    int i, r, old_xact_count = 0, new_xact_count = 0;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_NGReset_t *NGReset = NULL;

    NGAP_NGResetIEs_t *ie = NULL;
    NGAP_Cause_t *Cause = NULL;
    NGAP_ResetType_t *ResetType = NULL;
    NGAP_UE_associatedLogicalNG_connectionList_t *partOfNG_Interface = NULL;

    ran_ue_t *iter = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);
    NGReset = initiatingMessage->value.choice.NGReset;
    ogs_assert(NGReset);

    ogs_warn("NGReset");

    for (i = 0; i < OGS_ASN_LIST_COUNT(NGReset->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(NGReset->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_Cause:
            Cause = ie->value.choice.Cause;
            break;
        case NGAP_ProtocolIE_ID_id_ResetType:
            ResetType = ie->value.choice.ResetType;
            break;
        default:
            break;
        }
    }

    ogs_debug("    IP[%s] ENB_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    if (!Cause) {
        ogs_error("No Cause");
        r = ngap_send_error_indication(gnb, NULL, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    ogs_warn("    Cause[Group:%d Cause:%d]",
            Cause->present, (int)Cause->choice.radioNetwork);

    if (!ResetType) {
        ogs_error("No ResetType");
        r = ngap_send_error_indication(gnb, NULL, NULL,
                NGAP_Cause_PR_protocol, NGAP_CauseProtocol_semantic_error);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return;
    }

    switch (ResetType->present) {
    case NGAP_ResetType_PR_nG_Interface:
        ogs_warn("    NGAP_ResetType_PR_nG_Interface");

        amf_sbi_send_deactivate_all_ue_in_gnb(
                gnb, AMF_REMOVE_S1_CONTEXT_BY_RESET_ALL);

    /*
     * TS38.413
     *
     * 8.7.4.2.1 NG Reset initiated by the AMF
     * At reception of the NG RESET message the NG-RAN node shall release all
     * allocated resources on NG and Uu related to the UE association(s)
     * indicated explicitly or implicitly in the NG RESET message and
     * remove the indicated UE contexts including NGAP ID.
     *
     * After the NG-RAN node has released all assigned NG resources and
     * the UE NGAP IDs for all indicated UE associations which can be used
     * for new UE-associated logical NG-connections over the NG interface,
     * the NG-RAN node shall respond with the NG RESET ACKNOWLEDGE message.
     *
     * The NG-RAN node does not need to wait for the release of radio resources
     * to be completed before returning the NG RESET ACKNOWLEDGE message.
     *
     * 8.7.4.2.2 NG Reset initiated by the NG-RAN node
     *
     * At reception of the NG RESET message the AMF shall release
     * all allocated resources on NG related to the UE association(s)
     * indicated explicitly or implicitly in the NG RESET message and
     * remove the NGAP ID for the indicated UE associations.
     *
     * After the AMF has released all assigned NG resources and
     * the UE NGAP IDs for all indicated UE associations which can be used
     * for new UE-associated logical NG-connections over the NG interface,
     * the AMF shall respond with the NG RESET ACKNOWLEDGE message.
     */
        if (ogs_list_count(&gnb->ran_ue_list) == 0) {
            r = ngap_send_ng_reset_ack(gnb, NULL);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
        }

        break;

    case NGAP_ResetType_PR_partOfNG_Interface:
        ogs_warn("    NGAP_ResetType_PR_partOfNG_Interface");

        partOfNG_Interface = ResetType->choice.partOfNG_Interface;
        ogs_assert(partOfNG_Interface);

        if (gnb->ng_reset_ack)
            ogs_pkbuf_free(gnb->ng_reset_ack);

        gnb->ng_reset_ack = ogs_ngap_build_ng_reset_ack(partOfNG_Interface);
        if (!gnb->ng_reset_ack) {
            ogs_error("ogs_ngap_build_ng_reset_ack() failed");
            return;
        }

        for (i = 0; i < OGS_ASN_LIST_COUNT(partOfNG_Interface); i++) {
            NGAP_UE_associatedLogicalNG_connectionItem_t *item = NULL;
            uint64_t amf_ue_ngap_id;

            ran_ue_t *ran_ue = NULL;
            amf_ue_t *amf_ue = NULL;

            old_xact_count = 0;
            new_xact_count = 0;

            item = (NGAP_UE_associatedLogicalNG_connectionItem_t *)
                        OGS_ASN_LIST_GET(partOfNG_Interface, i);
            if (!item) {
                ogs_error("No ResetType");
                continue;
            }

            if (item->aMF_UE_NGAP_ID) {
                if (asn_INTEGER2uint64(item->aMF_UE_NGAP_ID,
                            &amf_ue_ngap_id) != 0) {
                    ogs_error("Invalid AMF_UE_NGAP_ID");
                    continue;
                }

                if (amf_ue_ngap_id > MAX_AMF_UE_NGAP_ID) {
                    ogs_error("Overflow AMF_UE_NGAP_ID(2^40-1, 0xffffffffff) "
                            "[0x%llx]", (long long)amf_ue_ngap_id);
                    continue;
                }

                ran_ue = ran_ue_find_by_amf_ue_ngap_id(amf_ue_ngap_id);

                if (!ran_ue) {
                    ogs_warn("No RAN UE Context : AMF_UE_NGAP_ID[%lld]",
                            (long long)amf_ue_ngap_id);
                    continue;
                }

            } else if (item->rAN_UE_NGAP_ID) {

                ran_ue = ran_ue_find_by_ran_ue_ngap_id(
                            gnb, *item->rAN_UE_NGAP_ID);

                if (!ran_ue) {
                    ogs_error("No RAN UE Context : RAN_UE_NGAP_ID[%d]",
                            (int)*item->rAN_UE_NGAP_ID);
                    continue;
                }
            } else {
                ogs_error("No UE NGAP ID");
                continue;
            }

            ogs_assert(ran_ue);

            /* RAN_UE Context where PartOfNG_interface was requested */
            ran_ue->part_of_ng_reset_requested = true;

            amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);
            /*
             * Issues #1928
             *
             * By ran_ue_deassociate(amf_ue->ran_ue),
             * 'ran_ue->amf_ue' could be NULL.
             *
             * As such, we should not use the ogs_assert() like the following.
             * ogs_assert(ran_ue->amf_ue);
             */
            if (amf_ue) {
                old_xact_count = amf_sess_xact_count(amf_ue);

                amf_sbi_send_deactivate_all_sessions(
                    ran_ue, amf_ue, AMF_REMOVE_S1_CONTEXT_BY_RESET_PARTIAL,
                    NGAP_Cause_PR_radioNetwork,
                    NGAP_CauseRadioNetwork_failure_in_radio_interface_procedure);

                new_xact_count = amf_sess_xact_count(amf_ue);
            } else {
                ogs_warn("UE(amf-ue) context has already been removed");
                ogs_warn("   AMF_UE_NGAP_ID[%lld] RAN_UE_NGAP_ID[%lld]",
                            (long long)ran_ue->amf_ue_ngap_id,
                            (long long)ran_ue->ran_ue_ngap_id);
            }

            if (old_xact_count == new_xact_count) ran_ue_remove(ran_ue);
        }

        ogs_list_for_each(&gnb->ran_ue_list, iter) {
            if (iter->part_of_ng_reset_requested == true) {
                /* The GNB_UE context
                 * where PartOfNG_interface was requested
                 * still remains */
                return;
            }
        }

        /* All GNB_UE context
         * where PartOfNG_interface was requested
         * REMOVED */
        ogs_assert(gnb->ng_reset_ack);
        r = ngap_send_to_gnb(gnb, gnb->ng_reset_ack, NGAP_NON_UE_SIGNALLING);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        /* Clear NG-Reset Ack Buffer */
        gnb->ng_reset_ack = NULL;
        break;
    default:
        ogs_warn("Invalid ResetType[%d]", ResetType->present);
        break;
    }
}

void ngap_handle_error_indication(amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;
    char buf[OGS_ADDRSTRLEN];
    uint64_t amf_ue_ngap_id;

    ran_ue_t *ran_ue = NULL;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_ErrorIndication_t *ErrorIndication = NULL;

    NGAP_ErrorIndicationIEs_t *ie = NULL;
    NGAP_RAN_UE_NGAP_ID_t *RAN_UE_NGAP_ID = NULL;
    NGAP_AMF_UE_NGAP_ID_t *AMF_UE_NGAP_ID = NULL;
    NGAP_Cause_t *Cause = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);
    ErrorIndication = initiatingMessage->value.choice.ErrorIndication;
    ogs_assert(ErrorIndication);

    ogs_warn("ErrorIndication");

    for (i = 0; i < OGS_ASN_LIST_COUNT(ErrorIndication->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(ErrorIndication->protocolIEs, i);
        switch (ie->id) {
        case NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID:
            RAN_UE_NGAP_ID = ie->value.choice.RAN_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID:
            AMF_UE_NGAP_ID = ie->value.choice.AMF_UE_NGAP_ID;
            break;
        case NGAP_ProtocolIE_ID_id_Cause:
            Cause = ie->value.choice.Cause;
            break;
        default:
            break;
        }
    }

    ogs_warn("    IP[%s] RAN_ID[%d]",
            OGS_ADDR(gnb->sctp.addr, buf), gnb->gnb_id);

    if (AMF_UE_NGAP_ID) {

        if (asn_INTEGER2uint64(AMF_UE_NGAP_ID, &amf_ue_ngap_id) != 0) {
            ogs_warn("Invalid AMF_UE_NGAP_ID");
        }

        if (amf_ue_ngap_id > MAX_AMF_UE_NGAP_ID) {
            ogs_warn("Overflow AMF_UE_NGAP_ID(2^40-1, 0xffffffffff) "
                    "[0x%llx]", (long long)amf_ue_ngap_id);
        }

        ran_ue = ran_ue_find_by_amf_ue_ngap_id(amf_ue_ngap_id);
        if (!ran_ue)
            ogs_warn("No RAN UE Context : AMF_UE_NGAP_ID[%lld]",
                    (long long)amf_ue_ngap_id);
        else
            ogs_warn("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
                    (long long)ran_ue->ran_ue_ngap_id,
                    (long long)ran_ue->amf_ue_ngap_id);

    } else if (RAN_UE_NGAP_ID) {
        ran_ue = ran_ue_find_by_ran_ue_ngap_id(gnb, *RAN_UE_NGAP_ID);
        if (!ran_ue)
            ogs_warn("No RAN UE Context : RAN_UE_NGAP_ID[%d]",
                    (int)*RAN_UE_NGAP_ID);
        else
            ogs_warn("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
                    (long long)ran_ue->ran_ue_ngap_id,
                    (long long)ran_ue->amf_ue_ngap_id);
    }

    if (Cause) {
        ogs_warn("    Cause[Group:%d Cause:%d]",
                Cause->present, (int)Cause->choice.radioNetwork);
    }

    if (ran_ue) {
        amf_ue_t *amf_ue = NULL;
        int xact_count = 0;
        NGAP_Cause_PR group = NGAP_Cause_PR_protocol;
        long cause = NGAP_CauseProtocol_unspecified;

        ogs_warn("    Performing local release for "
                "RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]",
                (long long)ran_ue->ran_ue_ngap_id,
                (long long)ran_ue->amf_ue_ngap_id);

        if (!Cause)
            ogs_warn("    ErrorIndication without Cause IE");
        else switch (Cause->present) {
        case NGAP_Cause_PR_radioNetwork:
            group = Cause->present;
            cause = Cause->choice.radioNetwork;
            break;
        case NGAP_Cause_PR_transport:
            group = Cause->present;
            cause = Cause->choice.transport;
            break;
        case NGAP_Cause_PR_nas:
            group = Cause->present;
            cause = Cause->choice.nas;
            break;
        case NGAP_Cause_PR_protocol:
            group = Cause->present;
            cause = Cause->choice.protocol;
            break;
        case NGAP_Cause_PR_misc:
            group = Cause->present;
            cause = Cause->choice.misc;
            break;
        default:
            ogs_warn("    Invalid Cause Group[%d], using unspecified",
                    Cause->present);
            break;
        }

        amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);
        if (amf_ue) {
            CLEAR_AMF_UE_ALL_TIMERS(amf_ue);

            xact_count = amf_sess_xact_count(amf_ue);

            amf_sbi_send_deactivate_all_sessions(
                    ran_ue, amf_ue,
                    AMF_REMOVE_N2_CONTEXT_BY_ERROR_INDICATION,
                    group, cause);

            if (amf_sess_xact_count(amf_ue) == xact_count) {
                ogs_debug("    SUPI[%s]", amf_ue->supi);
                amf_ue_deassociate_ran_ue(amf_ue, ran_ue);
                ran_ue_remove(ran_ue);
                ogs_timer_start(amf_ue->mobile_reachable.timer,
                        ogs_time_from_sec(
                            amf_self()->time.t3512.value + 240));
            }
        } else {
            ran_ue_remove(ran_ue);
        }
    }
}

/*
 * BROADCAST SESSION RELEASE REQUIRED: the NG-RAN lacks the resources to continue the session (TS 38.413 V18.8.0
 * cl. 8.17.4.2). The IEs are the MBS Session ID and the Cause, both mandatory (cl. 9.2.16.9). The AMF releases the
 * session in that NG-RAN (amf_namf_handle_mbs_broadcast_release_required()).
 */
void ngap_handle_broadcast_session_release_required(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_BroadcastSessionReleaseRequired_t *BroadcastSessionReleaseRequired = NULL;
    NGAP_BroadcastSessionReleaseRequiredIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *MBS_SessionID = NULL;
    NGAP_Cause_t *Cause = NULL;

    ogs_tmgi_t tmgi;
    char *nid = NULL;
    amf_mbs_context_t *mbs_context = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);

    BroadcastSessionReleaseRequired = initiatingMessage->value.choice.BroadcastSessionReleaseRequired;

    ogs_debug("BROADCAST SESSION RELEASE REQUIRED");

    for (i = 0; i < OGS_ASN_LIST_COUNT(BroadcastSessionReleaseRequired->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(BroadcastSessionReleaseRequired->protocolIEs, i);
        switch (ie->value.present) {
        case NGAP_BroadcastSessionReleaseRequiredIEs__value_PR_MBS_SessionID:
            MBS_SessionID = ie->value.choice.MBS_SessionID;
            break;
        case NGAP_BroadcastSessionReleaseRequiredIEs__value_PR_Cause:
            Cause = ie->value.choice.Cause;
            break;
        default:
            break;
        }
    }

    if (!MBS_SessionID) {
        ogs_error("BROADCAST SESSION RELEASE REQUIRED: No MBS-SessionID IE");
        return;
    }

    if (Cause)
        ogs_warn("BROADCAST SESSION RELEASE REQUIRED from gNB %i, Cause[Group:%d]", gnb->gnb_id, Cause->present);
    else
        ogs_warn("BROADCAST SESSION RELEASE REQUIRED from gNB %i, no Cause IE", gnb->gnb_id);

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_ngap_ASN_to_5gs_tmgi(&MBS_SessionID->tMGI, &tmgi);
    nid = ogs_ngap_ASN_to_mbs_session_nid(MBS_SessionID);

    mbs_context = amf_mbs_context_find_for_gnb(&tmgi, nid, gnb);
    if (mbs_context)
        amf_namf_handle_mbs_broadcast_release_required(mbs_context, gnb);
    else
        amf_namf_release_unknown_mbs_broadcast_session(gnb, &tmgi, nid);

    ogs_free(tmgi.mbs_service_id);
    if (nid)
        ogs_free(nid);
}

/*
 * BROADCAST SESSION TRANSPORT REQUEST (TS 38.413 V18.8.0 clause 8.17.5.2): "The NG-RAN node initiates the procedure by
 * sending a BROADCAST SESSION TRANSPORT REQUEST message to the AMF." The MBS Session ID names the context; the
 * Broadcast Transport Request Transfer is the MB-SMF's (clause 9.2.16.10: "Containing the Broadcast Transport Request
 * Transfer IE specified in subclause 9.3.5.15") and goes to it in a ContextStatusNotify
 * (amf_namf_handle_mbs_broadcast_transport_request()).
 */
void ngap_handle_broadcast_session_transport_request(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_BroadcastSessionTransportRequest_t *BroadcastSessionTransportRequest = NULL;
    NGAP_BroadcastSessionTransportRequestIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *MBS_SessionID = NULL;
    OCTET_STRING_t *transfer = NULL;

    ogs_tmgi_t tmgi;
    char *nid = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);

    BroadcastSessionTransportRequest = initiatingMessage->value.choice.BroadcastSessionTransportRequest;

    ogs_debug("BROADCAST SESSION TRANSPORT REQUEST");

    for (i = 0; i < OGS_ASN_LIST_COUNT(BroadcastSessionTransportRequest->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(BroadcastSessionTransportRequest->protocolIEs, i);
        switch (ie->value.present) {
        case NGAP_BroadcastSessionTransportRequestIEs__value_PR_MBS_SessionID:
            MBS_SessionID = ie->value.choice.MBS_SessionID;
            break;
        case NGAP_BroadcastSessionTransportRequestIEs__value_PR_OCTET_STRING_CONTAINING_BroadcastTransportRequestTransfer_:
            transfer = &ie->value.choice.OCTET_STRING_CONTAINING_BroadcastTransportRequestTransfer_;
            break;
        default:
            break;
        }
    }

    if (!MBS_SessionID || !transfer) {
        ogs_error("BROADCAST SESSION TRANSPORT REQUEST: No MBS-SessionID or Broadcast Transport Request Transfer IE");
        return;
    }

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_ngap_ASN_to_5gs_tmgi(&MBS_SessionID->tMGI, &tmgi);
    nid = ogs_ngap_ASN_to_mbs_session_nid(MBS_SessionID);

    amf_namf_handle_mbs_broadcast_transport_request(gnb, &tmgi, nid, transfer->buf, transfer->size);

    ogs_free(tmgi.mbs_service_id);
    if (nid)
        ogs_free(nid);
}

/*
 * BROADCAST SESSION RELEASE RESPONSE: the NG-RAN has released the session. The deferred ContextRelease response
 * is sent on the first one (TS 23.247 V18.8.0 cl. 7.3.2 step 7 then step 8); the answer of an NG-RAN to a release it
 * asked for (BROADCAST SESSION RELEASE REQUIRED) is reported to the MB-SMF instead.
 */
void ngap_handle_broadcast_session_release_response(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;

    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_BroadcastSessionReleaseResponse_t *BroadcastSessionReleaseResponse = NULL;
    NGAP_BroadcastSessionReleaseResponseIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *MBS_SessionID = NULL;
    OCTET_STRING_t *transfer = NULL;

    ogs_tmgi_t tmgi;
    char *nid = NULL;
    amf_mbs_context_t *mbs_context = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    successfulOutcome = message->choice.successfulOutcome;
    ogs_assert(successfulOutcome);

    BroadcastSessionReleaseResponse = successfulOutcome->value.choice.BroadcastSessionReleaseResponse;

    ogs_debug("BROADCAST SESSION RELEASE RESPONSE");

    for (i = 0; i < OGS_ASN_LIST_COUNT(BroadcastSessionReleaseResponse->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(BroadcastSessionReleaseResponse->protocolIEs, i);
        if (ie->value.present == NGAP_BroadcastSessionReleaseResponseIEs__value_PR_MBS_SessionID)
            MBS_SessionID = ie->value.choice.MBS_SessionID;
        else if (ie->value.present ==
                NGAP_BroadcastSessionReleaseResponseIEs__value_PR_OCTET_STRING_CONTAINING_MBSSessionReleaseResponseTransfer_)
            transfer = &ie->value.choice.OCTET_STRING_CONTAINING_MBSSessionReleaseResponseTransfer_;
    }

    if (!MBS_SessionID) {
        ogs_error("BROADCAST SESSION RELEASE RESPONSE: No MBS-SessionID IE");
        return;
    }

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_ngap_ASN_to_5gs_tmgi(&MBS_SessionID->tMGI, &tmgi);
    nid = ogs_ngap_ASN_to_mbs_session_nid(MBS_SessionID);

    mbs_context = amf_mbs_context_find_for_gnb(&tmgi, nid, gnb);
    if (mbs_context && amf_namf_handle_mbs_broadcast_required_release_response(mbs_context, gnb, transfer))
        ;   // the answer to a release that this NG-RAN asked for
    else if (mbs_context && amf_namf_handle_mbs_broadcast_area_release_response(mbs_context, gnb))
        ;   // the answer to a release for a gNB that left the service area
    else if (mbs_context && mbs_context->release_pending)
        amf_namf_send_mbs_broadcast_context_release_response(mbs_context, gnb);
    else
        ogs_warn("BROADCAST SESSION RELEASE RESPONSE: no MBS context waiting for its release for the given TMGI");

    ogs_free(tmgi.mbs_service_id);
    if (nid)
        ogs_free(nid);
}

/*
 * BROADCAST SESSION SETUP RESPONSE, SETUP FAILURE, MODIFICATION RESPONSE and MODIFICATION FAILURE: read the MBS
 * Session ID (TS 38.413 V18.8.0 cl. 9.2.16.2 to 9.2.16.6 table rows: M), the transfer IE and the Criticality
 * Diagnostics (O), correlate the message to the AMF's amf_mbs_context_t by TMGI, and hand the outcome to
 * amf_namf_handle_mbs_broadcast_ran_response(), which decides what goes to the MB-SMF.
 */
void ngap_handle_broadcast_session_setup_response(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;

    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_BroadcastSessionSetupResponse_t *BroadcastSessionSetupResponse = NULL;
    NGAP_BroadcastSessionSetupResponseIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *MBS_SessionID = NULL;
    OCTET_STRING_t *transfer = NULL;
    NGAP_CriticalityDiagnostics_t *CriticalityDiagnostics = NULL;

    ogs_tmgi_t tmgi;
    char *nid = NULL;
    amf_mbs_context_t *mbs_context = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    successfulOutcome = message->choice.successfulOutcome;
    ogs_assert(successfulOutcome);

    BroadcastSessionSetupResponse = successfulOutcome->value.choice.BroadcastSessionSetupResponse;
    ogs_assert(BroadcastSessionSetupResponse);

    ogs_warn("BROADCAST SESSION SETUP RESPONSE");

    for (i = 0; i < OGS_ASN_LIST_COUNT(BroadcastSessionSetupResponse->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(BroadcastSessionSetupResponse->protocolIEs, i);
        switch (ie->value.present) {
        case NGAP_BroadcastSessionSetupResponseIEs__value_PR_MBS_SessionID:
            MBS_SessionID = ie->value.choice.MBS_SessionID;
            break;
        case NGAP_BroadcastSessionSetupResponseIEs__value_PR_OCTET_STRING_CONTAINING_MBSSessionSetupOrModResponseTransfer_:
            transfer = &ie->value.choice.OCTET_STRING_CONTAINING_MBSSessionSetupOrModResponseTransfer_;
            break;
        case NGAP_BroadcastSessionSetupResponseIEs__value_PR_CriticalityDiagnostics:
            CriticalityDiagnostics = ie->value.choice.CriticalityDiagnostics;
            break;
        default:
            break;
        }
    }

    if (!MBS_SessionID) {
        // Mandatory IE missing -- malformed message, nothing to correlate against.
        ogs_error("BROADCAST SESSION SETUP RESPONSE: No MBS-SessionID IE");
        return;
    }

    if (CriticalityDiagnostics)
        ogs_warn("    Criticality Diagnostics present (no action is defined for it)");

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_ngap_ASN_to_5gs_tmgi(&MBS_SessionID->tMGI, &tmgi);
    nid = ogs_ngap_ASN_to_mbs_session_nid(MBS_SessionID);

    mbs_context = amf_mbs_context_find_awaiting(&tmgi, nid, gnb, AMF_MBS_REQUEST_SETUP);
    if (mbs_context)
        amf_namf_handle_mbs_broadcast_ran_response(mbs_context, gnb,
                AMF_MBS_REQUEST_SETUP, true, OpenAPI_ngap_ie_type_MBS_SES_RSP, transfer);
    else
        ogs_warn("BROADCAST SESSION SETUP RESPONSE: no MBS context found for the given TMGI");

    ogs_free(tmgi.mbs_service_id);
    if (nid)
        ogs_free(nid);
}

void ngap_handle_broadcast_session_setup_failure(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;

    NGAP_UnsuccessfulOutcome_t *unsuccessfulOutcome = NULL;
    NGAP_BroadcastSessionSetupFailure_t *BroadcastSessionSetupFailure = NULL;
    NGAP_BroadcastSessionSetupFailureIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *MBS_SessionID = NULL;
    OCTET_STRING_t *transfer = NULL;
    NGAP_CriticalityDiagnostics_t *CriticalityDiagnostics = NULL;
    NGAP_Cause_t *Cause = NULL;

    ogs_tmgi_t tmgi;
    char *nid = NULL;
    amf_mbs_context_t *mbs_context = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    unsuccessfulOutcome = message->choice.unsuccessfulOutcome;
    ogs_assert(unsuccessfulOutcome);

    BroadcastSessionSetupFailure = unsuccessfulOutcome->value.choice.BroadcastSessionSetupFailure;
    ogs_assert(BroadcastSessionSetupFailure);

    ogs_warn("BROADCAST SESSION SETUP FAILURE");

    for (i = 0; i < OGS_ASN_LIST_COUNT(BroadcastSessionSetupFailure->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(BroadcastSessionSetupFailure->protocolIEs, i);
        switch (ie->value.present) {
        case NGAP_BroadcastSessionSetupFailureIEs__value_PR_MBS_SessionID:
            MBS_SessionID = ie->value.choice.MBS_SessionID;
            break;
        case NGAP_BroadcastSessionSetupFailureIEs__value_PR_OCTET_STRING_CONTAINING_MBSSessionSetupOrModFailureTransfer_:
            transfer = &ie->value.choice.OCTET_STRING_CONTAINING_MBSSessionSetupOrModFailureTransfer_;
            break;
        case NGAP_BroadcastSessionSetupFailureIEs__value_PR_Cause:
            Cause = ie->value.choice.Cause;
            break;
        case NGAP_BroadcastSessionSetupFailureIEs__value_PR_CriticalityDiagnostics:
            CriticalityDiagnostics = ie->value.choice.CriticalityDiagnostics;
            break;
        default:
            break;
        }
    }

    if (!MBS_SessionID) {
        // Mandatory IE missing -- malformed message, nothing to correlate against.
        ogs_error("BROADCAST SESSION SETUP FAILURE: No MBS-SessionID IE");
        return;
    }

    if (CriticalityDiagnostics)
        ogs_warn("    Criticality Diagnostics present (no action is defined for it)");
    if (Cause) {
        ogs_warn("    Cause[Group:%d Cause:%d]", Cause->present, (int)Cause->choice.radioNetwork);
    }


    memset(&tmgi, 0, sizeof(tmgi));
    ogs_ngap_ASN_to_5gs_tmgi(&MBS_SessionID->tMGI, &tmgi);
    nid = ogs_ngap_ASN_to_mbs_session_nid(MBS_SessionID);

    mbs_context = amf_mbs_context_find_awaiting(&tmgi, nid, gnb, AMF_MBS_REQUEST_SETUP);
    if (mbs_context)
        amf_namf_handle_mbs_broadcast_ran_response(mbs_context, gnb,
                AMF_MBS_REQUEST_SETUP, false, OpenAPI_ngap_ie_type_MBS_SES_FAIL, transfer);
    else
        ogs_warn("BROADCAST SESSION SETUP FAILURE: no MBS context found for the given TMGI");

    ogs_free(tmgi.mbs_service_id);
    if (nid)
        ogs_free(nid);
}

void ngap_handle_broadcast_session_modification_response(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;

    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_BroadcastSessionModificationResponse_t *BroadcastSessionModificationResponse = NULL;
    NGAP_BroadcastSessionModificationResponseIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *MBS_SessionID = NULL;
    OCTET_STRING_t *transfer = NULL;
    NGAP_CriticalityDiagnostics_t *CriticalityDiagnostics = NULL;

    ogs_tmgi_t tmgi;
    char *nid = NULL;
    amf_mbs_context_t *mbs_context = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    successfulOutcome = message->choice.successfulOutcome;
    ogs_assert(successfulOutcome);

    BroadcastSessionModificationResponse = successfulOutcome->value.choice.BroadcastSessionModificationResponse;
    ogs_assert(BroadcastSessionModificationResponse);

    ogs_warn("BROADCAST SESSION MODIFICATION RESPONSE");

    for (i = 0; i < OGS_ASN_LIST_COUNT(BroadcastSessionModificationResponse->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(BroadcastSessionModificationResponse->protocolIEs, i);
        switch (ie->value.present) {
        case NGAP_BroadcastSessionModificationResponseIEs__value_PR_MBS_SessionID:
            MBS_SessionID = ie->value.choice.MBS_SessionID;
            break;
        case NGAP_BroadcastSessionModificationResponseIEs__value_PR_OCTET_STRING_CONTAINING_MBSSessionSetupOrModResponseTransfer_:
            transfer = &ie->value.choice.OCTET_STRING_CONTAINING_MBSSessionSetupOrModResponseTransfer_;
            break;
        case NGAP_BroadcastSessionModificationResponseIEs__value_PR_CriticalityDiagnostics:
            CriticalityDiagnostics = ie->value.choice.CriticalityDiagnostics;
            break;
        default:
            break;
        }
    }

    if (!MBS_SessionID) {
        // Mandatory IE missing -- malformed message, nothing to correlate against.
        ogs_error("BROADCAST SESSION MODIFICATION RESPONSE: No MBS-SessionID IE");
        return;
    }

    if (CriticalityDiagnostics)
        ogs_warn("    Criticality Diagnostics present (no action is defined for it)");

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_ngap_ASN_to_5gs_tmgi(&MBS_SessionID->tMGI, &tmgi);
    nid = ogs_ngap_ASN_to_mbs_session_nid(MBS_SessionID);

    mbs_context = amf_mbs_context_find_awaiting(&tmgi, nid, gnb, AMF_MBS_REQUEST_MODIFICATION);
    if (mbs_context)
        amf_namf_handle_mbs_broadcast_ran_response(mbs_context, gnb,
                AMF_MBS_REQUEST_MODIFICATION, true, OpenAPI_ngap_ie_type_MBS_SES_RSP, transfer);
    else
        ogs_warn("BROADCAST SESSION MODIFICATION RESPONSE: no MBS context found for the given TMGI");

    ogs_free(tmgi.mbs_service_id);
    if (nid)
        ogs_free(nid);
}

void ngap_handle_broadcast_session_modification_failure(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;

    NGAP_UnsuccessfulOutcome_t *unsuccessfulOutcome = NULL;
    NGAP_BroadcastSessionModificationFailure_t *BroadcastSessionModificationFailure = NULL;
    NGAP_BroadcastSessionModificationFailureIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *MBS_SessionID = NULL;
    OCTET_STRING_t *transfer = NULL;
    NGAP_CriticalityDiagnostics_t *CriticalityDiagnostics = NULL;
    NGAP_Cause_t *Cause = NULL;

    ogs_tmgi_t tmgi;
    char *nid = NULL;
    amf_mbs_context_t *mbs_context = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    unsuccessfulOutcome = message->choice.unsuccessfulOutcome;
    ogs_assert(unsuccessfulOutcome);

    BroadcastSessionModificationFailure = unsuccessfulOutcome->value.choice.BroadcastSessionModificationFailure;
    ogs_assert(BroadcastSessionModificationFailure);

    ogs_warn("BROADCAST SESSION MODIFICATION FAILURE");

    for (i = 0; i < OGS_ASN_LIST_COUNT(BroadcastSessionModificationFailure->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(BroadcastSessionModificationFailure->protocolIEs, i);
        switch (ie->value.present) {
        case NGAP_BroadcastSessionModificationFailureIEs__value_PR_MBS_SessionID:
            MBS_SessionID = ie->value.choice.MBS_SessionID;
            break;
        case NGAP_BroadcastSessionModificationFailureIEs__value_PR_OCTET_STRING_CONTAINING_MBSSessionSetupOrModFailureTransfer_:
            transfer = &ie->value.choice.OCTET_STRING_CONTAINING_MBSSessionSetupOrModFailureTransfer_;
            break;
        case NGAP_BroadcastSessionModificationFailureIEs__value_PR_Cause:
            Cause = ie->value.choice.Cause;
            break;
        case NGAP_BroadcastSessionModificationFailureIEs__value_PR_CriticalityDiagnostics:
            CriticalityDiagnostics = ie->value.choice.CriticalityDiagnostics;
            break;
        default:
            break;
        }
    }

    if (!MBS_SessionID) {
        // Mandatory IE missing -- malformed message, nothing to correlate against.
        ogs_error("BROADCAST SESSION MODIFICATION FAILURE: No MBS-SessionID IE");
        return;
    }

    if (CriticalityDiagnostics)
        ogs_warn("    Criticality Diagnostics present (no action is defined for it)");
    if (Cause) {
        ogs_warn("    Cause[Group:%d Cause:%d]", Cause->present, (int)Cause->choice.radioNetwork);
    }


    memset(&tmgi, 0, sizeof(tmgi));
    ogs_ngap_ASN_to_5gs_tmgi(&MBS_SessionID->tMGI, &tmgi);
    nid = ogs_ngap_ASN_to_mbs_session_nid(MBS_SessionID);

    mbs_context = amf_mbs_context_find_awaiting(&tmgi, nid, gnb, AMF_MBS_REQUEST_MODIFICATION);
    if (mbs_context)
        amf_namf_handle_mbs_broadcast_ran_response(mbs_context, gnb,
                AMF_MBS_REQUEST_MODIFICATION, false, OpenAPI_ngap_ie_type_MBS_SES_FAIL, transfer);
    else
        ogs_warn("BROADCAST SESSION MODIFICATION FAILURE: no MBS context found for the given TMGI");

    ogs_free(tmgi.mbs_service_id);
    if (nid)
        ogs_free(nid);
}

/*
 * TS 38.413 V18.10.0 cl.8.18.1 (Distribution Setup): NG-RAN-initiated, non-UE-associated. Realizes
 * TS 23.247 V18.8.0 cl.7.2.1.4 steps 2/7 ("the NG-RAN sends an N2 MBS Session request message ... towards
 * the AMF" / "the AMF sends an N2 MBS Session response message ... to the NG-RAN node"), confirmed against
 * primary text while scoping this item (srsRAN_Project_mbs.md's own "Which NGAP procedure is 'Distribution
 * Setup/Release', resolved" entry, 2026-08-24).
 *
 * This AMF has no Nmbsmf_MBSSession_ContextUpdate client yet (cl.7.2.1.4 step 3, the SBI call this handler
 * would need to make to MB-SMF to actually establish the shared tunnel) -- an absent feature, not a defect
 * (RULES.md S11), so this handler parses the request correctly and responds with an honest
 * DistributionSetupFailure rather than fabricating a success or silently dropping the request (this NGAP
 * procedure previously fell to ngap-sm.c's own "Not implemented" default case, which never replies at all,
 * leaving the gNB to time out instead of receiving a real answer).
 */
void ngap_handle_distribution_setup_request(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_DistributionSetupRequest_t *DistributionSetupRequest = NULL;
    NGAP_DistributionSetupRequestIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *MBS_SessionID = NULL;
    NGAP_MBS_AreaSessionID_t *MBS_AreaSessionID = NULL;
    OCTET_STRING_t *transfer = NULL;

    ogs_tmgi_t tmgi;
    char *nid = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);

    DistributionSetupRequest = initiatingMessage->value.choice.DistributionSetupRequest;
    ogs_assert(DistributionSetupRequest);

    ogs_warn("DISTRIBUTION SETUP REQUEST");

    for (i = 0; i < OGS_ASN_LIST_COUNT(DistributionSetupRequest->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(DistributionSetupRequest->protocolIEs, i);
        switch (ie->value.present) {
        case NGAP_DistributionSetupRequestIEs__value_PR_MBS_SessionID:
            MBS_SessionID = ie->value.choice.MBS_SessionID;
            break;
        case NGAP_DistributionSetupRequestIEs__value_PR_MBS_AreaSessionID:
            MBS_AreaSessionID = ie->value.choice.MBS_AreaSessionID;
            break;
        case NGAP_DistributionSetupRequestIEs__value_PR_OCTET_STRING_CONTAINING_MBS_DistributionSetupRequestTransfer_:
            /* Shared NG-U Unicast TNL Info / TAI MBS Support List (cl.8.18.1.2): the AMF does not read it,
             * it relays the container as received to the MB-SMF (below). */
            transfer = &ie->value.choice.OCTET_STRING_CONTAINING_MBS_DistributionSetupRequestTransfer_;
            break;
        default:
            break;
        }
    }

    if (!MBS_SessionID) {
        ogs_error("DISTRIBUTION SETUP REQUEST: No MBS-SessionID IE");
        return;
    }

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_ngap_ASN_to_5gs_tmgi(&MBS_SessionID->tMGI, &tmgi);
    /* the NID goes with the TMGI to identify an MBS session in an SNPN */
    nid = ogs_ngap_ASN_to_mbs_session_nid(MBS_SessionID);

    if (MBS_AreaSessionID)
        ogs_debug("    MBS Area Session ID[%d]", (int)*MBS_AreaSessionID);
    if (transfer)
        ogs_debug("    MBS Distribution Setup Request Transfer present, %d octets", (int)transfer->size);

    {
        amf_mbs_multicast_gnb_context_t *mc_ctx = amf_mbs_multicast_gnb_context_create(
                &tmgi, nid, MBS_AreaSessionID ? true : false,
                MBS_AreaSessionID ? (uint16_t)*MBS_AreaSessionID : 0,
                gnb);
        if (!mc_ctx) {
            ngap_send_distribution_setup_failure(
                    gnb, &tmgi, nid, NGAP_Cause_PR_misc, NGAP_CauseMisc_unspecified);
        } else {
            int rv;

            /* The container of the node goes to the MB-SMF in the ContextUpdate request, as received.
             * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.5.1. */
            if (transfer && transfer->size) {
                if (mc_ctx->n2_transfer)
                    ogs_pkbuf_free(mc_ctx->n2_transfer);
                mc_ctx->n2_transfer = ogs_pkbuf_alloc(NULL, transfer->size);
                ogs_assert(mc_ctx->n2_transfer);
                ogs_pkbuf_put_data(mc_ctx->n2_transfer, transfer->buf, transfer->size);
            }
            rv = amf_mbs_multicast_gnb_context_sbi_discover_and_send(
                    OpenAPI_service_name_nmbsmf_mbssession, amf_mbs_multicast_gnb_context_discovery_option(mc_ctx),
                    amf_nmbsmf_mbs_session_build_context_update, mc_ctx, NULL);
            ogs_expect(rv == OGS_OK);
        }
    }

    ogs_free(tmgi.mbs_service_id);
    if (nid)
        ogs_free(nid);
}

/*
 * TS 38.413 V18.10.0 cl.8.18.2 (Distribution Release): NG-RAN-initiated, non-UE-associated, realizing
 * TS 23.247 V18.8.0 cl.7.2.2.4 ("Release of shared delivery toward RAN node"). Unlike Distribution Setup,
 * this procedure's own "Unsuccessful Operation" is "Not applicable" (cl.8.18.2.3) -- no Failure message
 * exists at this layer at all, so the AMF always answers with a Response. The information of the node is removed
 * from the shared-delivery registry (the entries of amf_mbs_multicast_gnb_context_t) before the answer. The Release
 * Request Transfer goes to the MB-SMF as received, as the Setup Request Transfer does.
 */
void ngap_handle_distribution_release_request(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;

    NGAP_InitiatingMessage_t *initiatingMessage = NULL;
    NGAP_DistributionReleaseRequest_t *DistributionReleaseRequest = NULL;
    NGAP_DistributionReleaseRequestIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *MBS_SessionID = NULL;
    NGAP_MBS_AreaSessionID_t *MBS_AreaSessionID = NULL;
    OCTET_STRING_t *transfer = NULL;

    ogs_tmgi_t tmgi;
    char *nid = NULL;
    amf_mbs_multicast_gnb_context_t *mc_ctx = NULL;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_assert(message);
    initiatingMessage = message->choice.initiatingMessage;
    ogs_assert(initiatingMessage);

    DistributionReleaseRequest = initiatingMessage->value.choice.DistributionReleaseRequest;
    ogs_assert(DistributionReleaseRequest);

    ogs_warn("DISTRIBUTION RELEASE REQUEST");

    for (i = 0; i < OGS_ASN_LIST_COUNT(DistributionReleaseRequest->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(DistributionReleaseRequest->protocolIEs, i);
        switch (ie->value.present) {
        case NGAP_DistributionReleaseRequestIEs__value_PR_MBS_SessionID:
            MBS_SessionID = ie->value.choice.MBS_SessionID;
            break;
        case NGAP_DistributionReleaseRequestIEs__value_PR_MBS_AreaSessionID:
            MBS_AreaSessionID = ie->value.choice.MBS_AreaSessionID;
            break;
        case NGAP_DistributionReleaseRequestIEs__value_PR_OCTET_STRING_CONTAINING_MBS_DistributionReleaseRequestTransfer_:
            transfer = &ie->value.choice.OCTET_STRING_CONTAINING_MBS_DistributionReleaseRequestTransfer_;
            break;
        default:
            break;
        }
    }

    if (!MBS_SessionID) {
        ogs_error("DISTRIBUTION RELEASE REQUEST: No MBS-SessionID IE");
        return;
    }

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_ngap_ASN_to_5gs_tmgi(&MBS_SessionID->tMGI, &tmgi);
    nid = ogs_ngap_ASN_to_mbs_session_nid(MBS_SessionID);

    if (MBS_AreaSessionID)
        ogs_debug("    MBS Area Session ID[%d]", (int)*MBS_AreaSessionID);

    mc_ctx = amf_mbs_multicast_gnb_context_find(&tmgi, nid,
            MBS_AreaSessionID ? true : false, MBS_AreaSessionID ? (uint16_t)*MBS_AreaSessionID : 0, gnb);
    if (mc_ctx && mc_ctx->leaving) {
        ogs_warn("DISTRIBUTION RELEASE REQUEST: the release of the node is under way");
        ogs_free(tmgi.mbs_service_id);
        if (nid)
            ogs_free(nid);
        return;
    }
    if (mc_ctx && mc_ctx->established) {
        bool last = amf_mbs_multicast_gnb_context_is_last(mc_ctx);
        bool relay = transfer && transfer->size;

        if (relay || last) {
            /* Step 3, TS 23.247 V19.3.0 clause 7.2.2.4: "If the N2 SM information is received or it is the last RAN node
             * controlled by the AMF serving the multicast MBS session, the AMF invokes
             * Nmbsmf_MBSSession_ContextUpdate request". The N2 container goes with it when the node sent one, and the
             * leave indication when the node is the last one, TS 23.247 V19.3.0 clause 7.2.2.4: "If it is the last RAN
             * node controlled by the AMF serving the multicast MBS session identified by the MBS Session ID or both the
             * MBS Session ID and Area Session ID (if exists), the leave indication is included." The node is answered
             * after the MB-SMF (steps 5 to 7). */
            int rv;

            mc_ctx->leaving = true;
            mc_ctx->leave_ind = last;
            /* what the node sent at its setup is not the container of its release */
            if (mc_ctx->n2_transfer) {
                ogs_pkbuf_free(mc_ctx->n2_transfer);
                mc_ctx->n2_transfer = NULL;
            }
            if (relay) {
                mc_ctx->n2_transfer = ogs_pkbuf_alloc(NULL, transfer->size);
                ogs_assert(mc_ctx->n2_transfer);
                ogs_pkbuf_put_data(mc_ctx->n2_transfer, transfer->buf, transfer->size);
            }
            mc_ctx->gnb_id = gnb->id;
            rv = amf_mbs_multicast_gnb_context_sbi_discover_and_send(
                    OpenAPI_service_name_nmbsmf_mbssession, amf_mbs_multicast_gnb_context_discovery_option(mc_ctx),
                    amf_nmbsmf_mbs_session_build_context_update, mc_ctx, NULL);
            ogs_expect(rv == OGS_OK);
            ogs_free(tmgi.mbs_service_id);
            if (nid)
                ogs_free(nid);
            return;
        }
    }

    /* TS 38.413 V19.4.0 clause 8.18.2.2: "the AMF shall send the DISTRIBUTION RELEASE RESPONSE message after successfully
     * removing the corresponding NG-U resource for the MBS session." The NG-U resource is the information of the
     * node in the context of the session (TS 23.247 V19.3.0 clause 7.2.2.4 step 6). Without a ContextUpdate to the
     * MB-SMF (the node is not the last one and sent no container, or its setup is still under way) the response is sent
     * at once. */
    amf_mbs_multicast_gnb_context_release(&tmgi, nid,
            MBS_AreaSessionID ? true : false, MBS_AreaSessionID ? (uint16_t)*MBS_AreaSessionID : 0, gnb);
    ngap_send_distribution_release_response(gnb, &tmgi, nid,
            MBS_AreaSessionID ? true : false, MBS_AreaSessionID ? (uint16_t)*MBS_AreaSessionID : 0);
    ogs_free(tmgi.mbs_service_id);
    if (nid)
        ogs_free(nid);
}

/*
 * Receive side for the three Multicast Session procedures this AMF already sends
 * (ngap_build_multicast_session_activation/deactivation/update_request(), ngap-build.c) as a pure relay
 * of MB-SMF's own Namf_MBSCommunication_N2MessageTransfer request (TS 29.518 cl.5.7.2.2). TS 38.413
 * V18.10.0 cl.8.18.3-5 (Multicast Session Activation/Deactivation/Update): AMF-initiated, so these are
 * responses/failures, not new requests.
 *
 * Each answer goes to amf_namf_mbs_comm_ran_answered(): the N2MessageTransfer waiting for it is answered,
 * and a failure is notified to the MB-SMF when the request gave a notification URI.
 */
void ngap_handle_multicast_session_activation_response(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;
    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_MulticastSessionActivationResponse_t *MulticastSessionActivationResponse = NULL;
    NGAP_MulticastSessionActivationResponseIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *MBS_SessionID = NULL;
    ogs_tmgi_t tmgi;
    char *nid = NULL;

    ogs_assert(gnb);
    ogs_assert(message);
    successfulOutcome = message->choice.successfulOutcome;
    ogs_assert(successfulOutcome);

    MulticastSessionActivationResponse = successfulOutcome->value.choice.MulticastSessionActivationResponse;
    ogs_assert(MulticastSessionActivationResponse);

    ogs_warn("MULTICAST SESSION ACTIVATION RESPONSE");

    for (i = 0; i < OGS_ASN_LIST_COUNT(MulticastSessionActivationResponse->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(MulticastSessionActivationResponse->protocolIEs, i);
        if (ie->value.present ==
                NGAP_MulticastSessionActivationResponseIEs__value_PR_MBS_SessionID)
            MBS_SessionID = ie->value.choice.MBS_SessionID;
    }

    if (!MBS_SessionID) {
        ogs_error("MULTICAST SESSION ACTIVATION RESPONSE: No MBS-SessionID IE");
        return;
    }

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_ngap_ASN_to_5gs_tmgi(&MBS_SessionID->tMGI, &tmgi);
    nid = ogs_ngap_ASN_to_mbs_session_nid(MBS_SessionID);
    ogs_info("    TMGI[MBS_ServiceID:%s]", tmgi.mbs_service_id);
    amf_namf_mbs_comm_ran_answered(gnb, &tmgi, nid, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, NULL);
    ogs_free(tmgi.mbs_service_id);
    if (nid)
        ogs_free(nid);
}

void ngap_handle_multicast_session_activation_failure(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;
    NGAP_UnsuccessfulOutcome_t *unsuccessfulOutcome = NULL;
    NGAP_MulticastSessionActivationFailure_t *MulticastSessionActivationFailure = NULL;
    NGAP_MulticastSessionActivationFailureIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *MBS_SessionID = NULL;
    NGAP_Cause_t *Cause = NULL;
    ogs_tmgi_t tmgi;
    char *nid = NULL;

    ogs_assert(gnb);
    ogs_assert(message);
    unsuccessfulOutcome = message->choice.unsuccessfulOutcome;
    ogs_assert(unsuccessfulOutcome);

    MulticastSessionActivationFailure = unsuccessfulOutcome->value.choice.MulticastSessionActivationFailure;
    ogs_assert(MulticastSessionActivationFailure);

    ogs_warn("MULTICAST SESSION ACTIVATION FAILURE");

    for (i = 0; i < OGS_ASN_LIST_COUNT(MulticastSessionActivationFailure->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(MulticastSessionActivationFailure->protocolIEs, i);
        switch (ie->value.present) {
        case NGAP_MulticastSessionActivationFailureIEs__value_PR_MBS_SessionID:
            MBS_SessionID = ie->value.choice.MBS_SessionID;
            break;
        case NGAP_MulticastSessionActivationFailureIEs__value_PR_Cause:
            Cause = ie->value.choice.Cause;
            break;
        default:
            break;
        }
    }

    if (!MBS_SessionID) {
        ogs_error("MULTICAST SESSION ACTIVATION FAILURE: No MBS-SessionID IE");
        return;
    }

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_ngap_ASN_to_5gs_tmgi(&MBS_SessionID->tMGI, &tmgi);
    nid = ogs_ngap_ASN_to_mbs_session_nid(MBS_SessionID);
    if (Cause)
        ogs_warn("    TMGI[MBS_ServiceID:%s] Cause[Group:%d Cause:%d]",
                tmgi.mbs_service_id, Cause->present, (int)Cause->choice.radioNetwork);
    else
        ogs_warn("    TMGI[MBS_ServiceID:%s] No Cause IE", tmgi.mbs_service_id);
    /* the Cause is mandatory in the failure (TS 38.413 V19.4.0 clause 9.2.17.8); without it nothing is notified */
    amf_namf_mbs_comm_ran_answered(gnb, &tmgi, nid, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, Cause);
    ogs_free(tmgi.mbs_service_id);
    if (nid)
        ogs_free(nid);
}

void ngap_handle_multicast_session_deactivation_response(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;
    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_MulticastSessionDeactivationResponse_t *MulticastSessionDeactivationResponse = NULL;
    NGAP_MulticastSessionDeactivationResponseIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *MBS_SessionID = NULL;
    ogs_tmgi_t tmgi;
    char *nid = NULL;

    ogs_assert(gnb);
    ogs_assert(message);
    successfulOutcome = message->choice.successfulOutcome;
    ogs_assert(successfulOutcome);

    MulticastSessionDeactivationResponse = successfulOutcome->value.choice.MulticastSessionDeactivationResponse;
    ogs_assert(MulticastSessionDeactivationResponse);

    ogs_warn("MULTICAST SESSION DEACTIVATION RESPONSE");

    for (i = 0; i < OGS_ASN_LIST_COUNT(MulticastSessionDeactivationResponse->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(MulticastSessionDeactivationResponse->protocolIEs, i);
        if (ie->value.present ==
                NGAP_MulticastSessionDeactivationResponseIEs__value_PR_MBS_SessionID)
            MBS_SessionID = ie->value.choice.MBS_SessionID;
    }

    if (!MBS_SessionID) {
        ogs_error("MULTICAST SESSION DEACTIVATION RESPONSE: No MBS-SessionID IE");
        return;
    }

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_ngap_ASN_to_5gs_tmgi(&MBS_SessionID->tMGI, &tmgi);
    nid = ogs_ngap_ASN_to_mbs_session_nid(MBS_SessionID);
    ogs_info("    TMGI[MBS_ServiceID:%s]", tmgi.mbs_service_id);
    amf_namf_mbs_comm_ran_answered(gnb, &tmgi, nid, OpenAPI_mbs_ngap_ie_type_MBS_SES_DEACT_REQ, NULL);
    ogs_free(tmgi.mbs_service_id);
    if (nid)
        ogs_free(nid);
}

void ngap_handle_multicast_session_update_response(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;
    NGAP_SuccessfulOutcome_t *successfulOutcome = NULL;
    NGAP_MulticastSessionUpdateResponse_t *MulticastSessionUpdateResponse = NULL;
    NGAP_MulticastSessionUpdateResponseIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *MBS_SessionID = NULL;
    NGAP_MBS_AreaSessionID_t *MBS_AreaSessionID = NULL;
    ogs_tmgi_t tmgi;
    char *nid = NULL;

    ogs_assert(gnb);
    ogs_assert(message);
    successfulOutcome = message->choice.successfulOutcome;
    ogs_assert(successfulOutcome);

    MulticastSessionUpdateResponse = successfulOutcome->value.choice.MulticastSessionUpdateResponse;
    ogs_assert(MulticastSessionUpdateResponse);

    ogs_warn("MULTICAST SESSION UPDATE RESPONSE");

    for (i = 0; i < OGS_ASN_LIST_COUNT(MulticastSessionUpdateResponse->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(MulticastSessionUpdateResponse->protocolIEs, i);
        switch (ie->value.present) {
        case NGAP_MulticastSessionUpdateResponseIEs__value_PR_MBS_SessionID:
            MBS_SessionID = ie->value.choice.MBS_SessionID;
            break;
        case NGAP_MulticastSessionUpdateResponseIEs__value_PR_MBS_AreaSessionID:
            MBS_AreaSessionID = ie->value.choice.MBS_AreaSessionID;
            break;
        default:
            break;
        }
    }

    if (!MBS_SessionID) {
        ogs_error("MULTICAST SESSION UPDATE RESPONSE: No MBS-SessionID IE");
        return;
    }

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_ngap_ASN_to_5gs_tmgi(&MBS_SessionID->tMGI, &tmgi);
    nid = ogs_ngap_ASN_to_mbs_session_nid(MBS_SessionID);
    if (MBS_AreaSessionID)
        ogs_info("    TMGI[MBS_ServiceID:%s] AreaSessionID[%d]",
                tmgi.mbs_service_id, (int)*MBS_AreaSessionID);
    else
        ogs_info("    TMGI[MBS_ServiceID:%s]", tmgi.mbs_service_id);
    amf_namf_mbs_comm_ran_answered(gnb, &tmgi, nid, OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ, NULL);
    ogs_free(tmgi.mbs_service_id);
    if (nid)
        ogs_free(nid);
}

void ngap_handle_multicast_session_update_failure(
        amf_gnb_t *gnb, ogs_ngap_message_t *message)
{
    int i;
    NGAP_UnsuccessfulOutcome_t *unsuccessfulOutcome = NULL;
    NGAP_MulticastSessionUpdateFailure_t *MulticastSessionUpdateFailure = NULL;
    NGAP_MulticastSessionUpdateFailureIEs_t *ie = NULL;
    NGAP_MBS_SessionID_t *MBS_SessionID = NULL;
    NGAP_Cause_t *Cause = NULL;
    ogs_tmgi_t tmgi;
    char *nid = NULL;

    ogs_assert(gnb);
    ogs_assert(message);
    unsuccessfulOutcome = message->choice.unsuccessfulOutcome;
    ogs_assert(unsuccessfulOutcome);

    MulticastSessionUpdateFailure = unsuccessfulOutcome->value.choice.MulticastSessionUpdateFailure;
    ogs_assert(MulticastSessionUpdateFailure);

    ogs_warn("MULTICAST SESSION UPDATE FAILURE");

    for (i = 0; i < OGS_ASN_LIST_COUNT(MulticastSessionUpdateFailure->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(MulticastSessionUpdateFailure->protocolIEs, i);
        switch (ie->value.present) {
        case NGAP_MulticastSessionUpdateFailureIEs__value_PR_MBS_SessionID:
            MBS_SessionID = ie->value.choice.MBS_SessionID;
            break;
        case NGAP_MulticastSessionUpdateFailureIEs__value_PR_Cause:
            Cause = ie->value.choice.Cause;
            break;
        default:
            break;
        }
    }

    if (!MBS_SessionID) {
        ogs_error("MULTICAST SESSION UPDATE FAILURE: No MBS-SessionID IE");
        return;
    }

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_ngap_ASN_to_5gs_tmgi(&MBS_SessionID->tMGI, &tmgi);
    nid = ogs_ngap_ASN_to_mbs_session_nid(MBS_SessionID);
    if (Cause)
        ogs_warn("    TMGI[MBS_ServiceID:%s] Cause[Group:%d Cause:%d]",
                tmgi.mbs_service_id, Cause->present, (int)Cause->choice.radioNetwork);
    else
        ogs_warn("    TMGI[MBS_ServiceID:%s] No Cause IE", tmgi.mbs_service_id);
    /* the Cause is mandatory in the failure (TS 38.413 V19.4.0 clause 9.2.17.13); without it nothing is notified */
    amf_namf_mbs_comm_ran_answered(gnb, &tmgi, nid, OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ, Cause);
    ogs_free(tmgi.mbs_service_id);
    if (nid)
        ogs_free(nid);
}
