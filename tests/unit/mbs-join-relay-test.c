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

#include "ogs-ngap.h"
#include "core/abts.h"

#include "ngap-build.h"
#include "mbs-nas.h"

/*
 * Link-only stubs.
 *
 * This suite links src/smf/ngap-build.c to exercise the real
 * ngap_build_pdu_session_resource_modify_request_transfer() (the function
 * this suite tests). That same translation unit also defines
 * ngap_build_pdu_session_resource_setup_request_transfer(), which calls
 * smf_self() and the four security-indication value2enum() helpers below;
 * no test in this file ever calls that function, but the linker still
 * requires every symbol ngap-build.c references to resolve, since an object
 * file is pulled in whole, not function-by-function. Their real definitions
 * live in src/smf/context.c, which this test binary deliberately does not
 * link (it drags in this project's full config/pool/SBI machinery); these
 * stand-ins exist only to satisfy the linker and are never exercised by any
 * test below.
 */
smf_context_t *smf_self(void)
{
    static smf_context_t self;
    return &self;
}
int smf_integrity_protection_indication_value2enum(const char *value)
{
    return 0;
}
int smf_confidentiality_protection_indication_value2enum(const char *value)
{
    return 0;
}
int smf_maximum_integrity_protected_data_rate_uplink_value2enum(
        const char *value)
{
    return 0;
}
int smf_maximum_integrity_protected_data_rate_downlink_value2enum(
        const char *value)
{
    return 0;
}
/* Used by the Home-Routed V-SMF branch of the modify builder, which no test here reaches */
smf_bearer_t *smf_qos_flow_find_by_qfi(smf_sess_t *sess, uint8_t qfi)
{
    return NULL;
}

/* Used by the associations of a PDU session with MBS sessions, which no session here has */
smf_mbs_sess_t *smf_mbs_sess_find_by_id(ogs_pool_id_t id)
{
    return NULL;
}

/* Used by the transfers of a location dependent MBS session, which no test here builds */
smf_mbs_sess_t *smf_mbs_sess_next_part(const smf_mbs_sess_t *mbs_sess, smf_mbs_sess_t *part)
{
    return NULL;
}

/* Used by the transfers of an MBS session, which no test here builds */
smf_mbs_upf_t *smf_mbs_sess_upf_of_amf(const smf_mbs_sess_t *mbs_sess, const char *amf_instance_id)
{
    return NULL;
}

/* Decode `pkbuf` and hand back the one IE matching `id`, or NULL if absent.
 * Asserts at most one IE of a given id is present, since the ASN.1 module
 * models each IE id as appearing at most once per transfer. */
static NGAP_PDUSessionResourceModifyRequestTransferIEs_t *find_ie(
        abts_case *tc, NGAP_PDUSessionResourceModifyRequestTransfer_t *message,
        NGAP_ProtocolIE_ID_t id)
{
    int i;
    NGAP_PDUSessionResourceModifyRequestTransferIEs_t *found = NULL;

    for (i = 0; i < OGS_ASN_LIST_COUNT(message->protocolIEs); i++) {
        NGAP_PDUSessionResourceModifyRequestTransferIEs_t *ie =
            OGS_ASN_LIST_GET(message->protocolIEs, i);

        if (ie->id == id) {
            ABTS_PTR_EQUAL(tc, NULL, found); /* at most one per id */
            found = ie;
        }
    }

    return found;
}

/* (a) Regression: the pre-existing QoS-only path (mbs_nas_session_info_list
 * = NULL, one QoS flow to modify), exactly as every existing caller in
 * n4-handler.c uses it, is unchanged -- the QoS IE is built with the right
 * content, and no MBS Session Setup or Modify Request List IE is added. */
static void mbs_join_relay_test1_qos_only_unchanged(abts_case *tc, void *data)
{
    smf_sess_t sess;
    smf_bearer_t qos_flow;
    ogs_pkbuf_t *pkbuf = NULL;
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;
    NGAP_PDUSessionResourceModifyRequestTransferIEs_t *ie = NULL;
    NGAP_QosFlowAddOrModifyRequestItem_t *item = NULL;
    int rv;

    memset(&sess, 0, sizeof(sess));
    memset(&qos_flow, 0, sizeof(qos_flow));

    ogs_list_init(&sess.qos_flow_to_modify_list);

    qos_flow.qfi = 5;
    qos_flow.qos.index = 9;
    qos_flow.qos.arp.priority_level = 8;
    qos_flow.qos.arp.pre_emption_capability = OGS_5GC_PRE_EMPTION_ENABLED;
    qos_flow.qos.arp.pre_emption_vulnerability = OGS_5GC_PRE_EMPTION_ENABLED;
    qos_flow.qos.mbr.downlink = 1000000;
    qos_flow.qos.mbr.uplink = 500000;
    qos_flow.qos.gbr.downlink = 1000000;
    qos_flow.qos.gbr.uplink = 500000;

    ogs_list_add(&sess.qos_flow_to_modify_list, &qos_flow.to_modify_node);

    pkbuf = ngap_build_pdu_session_resource_modify_request_transfer(
            &sess, true, NULL);
    ABTS_PTR_NOTNULL(tc, pkbuf);

    memset(&message, 0, sizeof(message));
    rv = ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
            &message, sizeof(message), pkbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    ie = find_ie(tc, &message,
            NGAP_ProtocolIE_ID_id_QosFlowAddOrModifyRequestList);
    ABTS_PTR_NOTNULL(tc, ie);
    ABTS_INT_EQUAL(tc,
            NGAP_PDUSessionResourceModifyRequestTransferIEs__value_PR_QosFlowAddOrModifyRequestList,
            ie->value.present);
    ABTS_INT_EQUAL(tc, 1, ie->value.choice.QosFlowAddOrModifyRequestList->list.count);

    item = ie->value.choice.QosFlowAddOrModifyRequestList->list.array[0];
    ABTS_INT_EQUAL(tc, 5, (int)item->qosFlowIdentifier);
    ABTS_PTR_NOTNULL(tc, item->qosFlowLevelQosParameters);
    ABTS_INT_EQUAL(tc, NGAP_QosCharacteristics_PR_nonDynamic5QI,
            item->qosFlowLevelQosParameters->qosCharacteristics->present);
    ABTS_PTR_NOTNULL(tc,
            item->qosFlowLevelQosParameters->qosCharacteristics->choice.nonDynamic5QI);
    ABTS_INT_EQUAL(tc, 9,
            (int)item->qosFlowLevelQosParameters->qosCharacteristics->choice.nonDynamic5QI->fiveQI);

    /* The fix this slice makes reachable for the first time: no MBS content
     * was ever asked for here, so none must appear. */
    ie = find_ie(tc, &message,
            NGAP_ProtocolIE_ID_id_MBSSessionSetuporModifyRequestList);
    ABTS_PTR_EQUAL(tc, NULL, ie);

    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
            &message);
    ogs_pkbuf_free(pkbuf);
}

/* (b) The new MBS-only path: an empty qos_flow_to_modify_list (this is the
 * zero-item QosFlowAddOrModifyRequestList case this slice's own guard
 * fixes) together with one recognized JOIN entry. Confirms: no QoS Flow Add
 * or Modify Request List IE at all, and the MBS Session Setup or Modify
 * Request List IE with exactly one item whose MBS Session ID decodes back
 * to the same TMGI. */
static void mbs_join_relay_test2_mbs_only_join(abts_case *tc, void *data)
{
    smf_sess_t sess;
    ogs_list_t mbs_list;
    smf_mbs_nas_session_info_t info;
    ogs_pkbuf_t *pkbuf = NULL;
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;
    NGAP_PDUSessionResourceModifyRequestTransferIEs_t *ie = NULL;
    NGAP_MBSSessionSetuporModifyRequestItem_t *item = NULL;
    ogs_tmgi_t decoded;
    int rv;

    memset(&sess, 0, sizeof(sess));
    ogs_list_init(&sess.qos_flow_to_modify_list);

    memset(&info, 0, sizeof(info));
    info.recognized = true;
    info.operation = SMF_MBS_NAS_OPERATION_JOIN;
    info.mbs_sess_found = true; /* the caller's own correlation step found a
                                 * live MBS Session Context for this TMGI --
                                 * see test4 below for the case where it did
                                 * not. */
    info.accepted = true;
    info.tmgi.mbs_service_id = (char *)"0A1B2C";
    info.tmgi.plmn_id.mcc1 = 1;
    info.tmgi.plmn_id.mcc2 = 2;
    info.tmgi.plmn_id.mcc3 = 3;
    info.tmgi.plmn_id.mnc1 = 4;
    info.tmgi.plmn_id.mnc2 = 5;
    info.tmgi.plmn_id.mnc3 = 6;

    ogs_list_init(&mbs_list);
    ogs_list_add(&mbs_list, &info.lnode);

    pkbuf = ngap_build_pdu_session_resource_modify_request_transfer(
            &sess, false, &mbs_list);
    ABTS_PTR_NOTNULL(tc, pkbuf);

    memset(&message, 0, sizeof(message));
    rv = ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
            &message, sizeof(message), pkbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    /* The bug this slice fixes: an empty qos_flow_to_modify_list must not
     * produce an (ASN.1-illegal, zero-item) QosFlowAddOrModifyRequestList. */
    ie = find_ie(tc, &message,
            NGAP_ProtocolIE_ID_id_QosFlowAddOrModifyRequestList);
    ABTS_PTR_EQUAL(tc, NULL, ie);

    ie = find_ie(tc, &message,
            NGAP_ProtocolIE_ID_id_MBSSessionSetuporModifyRequestList);
    ABTS_PTR_NOTNULL(tc, ie);
    ABTS_INT_EQUAL(tc,
            NGAP_PDUSessionResourceModifyRequestTransferIEs__value_PR_MBSSessionSetuporModifyRequestList,
            ie->value.present);
    ABTS_INT_EQUAL(tc, 1,
            ie->value.choice.MBSSessionSetuporModifyRequestList->list.count);

    item = ie->value.choice.MBSSessionSetuporModifyRequestList->list.array[0];
    ABTS_PTR_NOTNULL(tc, item);

    memset(&decoded, 0, sizeof(decoded));
    ogs_ngap_ASN_to_5gs_tmgi(&item->mBS_SessionID->tMGI, &decoded);

    ABTS_STR_EQUAL(tc, "0A1B2C", decoded.mbs_service_id);
    ABTS_INT_EQUAL(tc, 1, decoded.plmn_id.mcc1);
    ABTS_INT_EQUAL(tc, 2, decoded.plmn_id.mcc2);
    ABTS_INT_EQUAL(tc, 3, decoded.plmn_id.mcc3);
    ABTS_INT_EQUAL(tc, 4, decoded.plmn_id.mnc1);
    ABTS_INT_EQUAL(tc, 5, decoded.plmn_id.mnc2);
    ABTS_INT_EQUAL(tc, 6, decoded.plmn_id.mnc3);

    ogs_free(decoded.mbs_service_id);
    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
            &message);
    ogs_pkbuf_free(pkbuf);
}

/* (c) A recognized, correlated LEAVE entry (no QoS flow either) IS now
 * relayed: exactly one MBS Session To Release List IE (TS 38.413
 * cl.9.3.1.215) with one item, no QoS IE, no MBS Session Setup or Modify
 * Request List IE. The MBS Session ID round-trips to the same TMGI, and
 * Cause decodes to NGAP_Cause_PR_nas / NGAP_CauseNas_normal_release (the
 * closest existing, standardized cause for an expected, UE-initiated
 * release -- see this function's own comment, ngap-build.c, for why). */
static void mbs_join_relay_test3_leave_relayed(abts_case *tc, void *data)
{
    smf_sess_t sess;
    ogs_list_t mbs_list;
    smf_mbs_nas_session_info_t info;
    ogs_pkbuf_t *pkbuf = NULL;
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;
    NGAP_PDUSessionResourceModifyRequestTransferIEs_t *ie = NULL;
    NGAP_MBSSessionToReleaseItem_t *item = NULL;
    ogs_tmgi_t decoded;
    int rv;

    memset(&sess, 0, sizeof(sess));
    ogs_list_init(&sess.qos_flow_to_modify_list);

    memset(&info, 0, sizeof(info));
    info.recognized = true;
    info.operation = SMF_MBS_NAS_OPERATION_LEAVE;
    info.mbs_sess_found = true; /* the caller's own correlation step found a
                                 * live MBS Session Context for this TMGI --
                                 * see test5 below for the case where it did
                                 * not. */
    info.accepted = true;
    info.tmgi.mbs_service_id = (char *)"FEDCBA";
    info.tmgi.plmn_id.mcc1 = 7;
    info.tmgi.plmn_id.mcc2 = 8;
    info.tmgi.plmn_id.mcc3 = 9;
    info.tmgi.plmn_id.mnc1 = 1;
    info.tmgi.plmn_id.mnc2 = 0;
    info.tmgi.plmn_id.mnc3 = 2;

    ogs_list_init(&mbs_list);
    ogs_list_add(&mbs_list, &info.lnode);

    pkbuf = ngap_build_pdu_session_resource_modify_request_transfer(
            &sess, false, &mbs_list);
    ABTS_PTR_NOTNULL(tc, pkbuf);

    memset(&message, 0, sizeof(message));
    rv = ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
            &message, sizeof(message), pkbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    ie = find_ie(tc, &message,
            NGAP_ProtocolIE_ID_id_QosFlowAddOrModifyRequestList);
    ABTS_PTR_EQUAL(tc, NULL, ie);

    ie = find_ie(tc, &message,
            NGAP_ProtocolIE_ID_id_MBSSessionSetuporModifyRequestList);
    ABTS_PTR_EQUAL(tc, NULL, ie);

    ie = find_ie(tc, &message,
            NGAP_ProtocolIE_ID_id_MBSSessionToReleaseList);
    ABTS_PTR_NOTNULL(tc, ie);
    ABTS_INT_EQUAL(tc,
            NGAP_PDUSessionResourceModifyRequestTransferIEs__value_PR_MBSSessionToReleaseList,
            ie->value.present);
    ABTS_INT_EQUAL(tc, 1,
            ie->value.choice.MBSSessionToReleaseList->list.count);

    item = ie->value.choice.MBSSessionToReleaseList->list.array[0];
    ABTS_PTR_NOTNULL(tc, item);

    memset(&decoded, 0, sizeof(decoded));
    ogs_ngap_ASN_to_5gs_tmgi(&item->mBS_SessionID->tMGI, &decoded);

    ABTS_STR_EQUAL(tc, "FEDCBA", decoded.mbs_service_id);
    ABTS_INT_EQUAL(tc, 7, decoded.plmn_id.mcc1);
    ABTS_INT_EQUAL(tc, 8, decoded.plmn_id.mcc2);
    ABTS_INT_EQUAL(tc, 9, decoded.plmn_id.mcc3);
    ABTS_INT_EQUAL(tc, 1, decoded.plmn_id.mnc1);
    ABTS_INT_EQUAL(tc, 0, decoded.plmn_id.mnc2);
    ABTS_INT_EQUAL(tc, 2, decoded.plmn_id.mnc3);

    ABTS_INT_EQUAL(tc, NGAP_Cause_PR_nas, item->cause->present);
    ABTS_INT_EQUAL(tc, NGAP_CauseNas_normal_release, item->cause->choice.nas);

    ogs_free(decoded.mbs_service_id);
    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
            &message);
    ogs_pkbuf_free(pkbuf);
}

/* (d) A recognized JOIN entry whose caller-side correlation step did NOT
 * find a live MBS Session Context (mbs_sess_found left false, its default)
 * must not be relayed either -- reporting a join for a TMGI this SMF holds
 * no session for at all would be spec-incoherent content sent to the gNB,
 * not merely an internal bookkeeping gap. No IE of any kind is built. */
static void mbs_join_relay_test4_join_not_correlated(abts_case *tc, void *data)
{
    smf_sess_t sess;
    ogs_list_t mbs_list;
    smf_mbs_nas_session_info_t info;
    ogs_pkbuf_t *pkbuf = NULL;
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;
    int rv;

    memset(&sess, 0, sizeof(sess));
    ogs_list_init(&sess.qos_flow_to_modify_list);

    memset(&info, 0, sizeof(info));
    info.recognized = true;
    info.operation = SMF_MBS_NAS_OPERATION_JOIN;
    /* info.mbs_sess_found deliberately left false (its default): this is
     * exactly the "no MBS Session Context found for this TMGI" case
     * gsm-handler.c's own correlation loop logs and does not correlate. */
    info.tmgi.mbs_service_id = (char *)"999999";
    info.tmgi.plmn_id.mcc1 = 1;
    info.tmgi.plmn_id.mcc2 = 1;
    info.tmgi.plmn_id.mcc3 = 1;
    info.tmgi.plmn_id.mnc1 = 1;
    info.tmgi.plmn_id.mnc2 = 1;
    info.tmgi.plmn_id.mnc3 = 1;

    ogs_list_init(&mbs_list);
    ogs_list_add(&mbs_list, &info.lnode);

    pkbuf = ngap_build_pdu_session_resource_modify_request_transfer(
            &sess, false, &mbs_list);
    ABTS_PTR_NOTNULL(tc, pkbuf);

    memset(&message, 0, sizeof(message));
    rv = ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
            &message, sizeof(message), pkbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    ABTS_INT_EQUAL(tc, 0, OGS_ASN_LIST_COUNT(message.protocolIEs));

    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
            &message);
    ogs_pkbuf_free(pkbuf);
}

/* (e) A recognized LEAVE entry whose caller-side correlation step did NOT
 * find a live MBS Session Context (mbs_sess_found left false, its default)
 * must not be relayed either -- mirrors test4's own JOIN-side precedent. No
 * IE of any kind is built. */
static void mbs_join_relay_test5_leave_not_correlated(abts_case *tc, void *data)
{
    smf_sess_t sess;
    ogs_list_t mbs_list;
    smf_mbs_nas_session_info_t info;
    ogs_pkbuf_t *pkbuf = NULL;
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;
    int rv;

    memset(&sess, 0, sizeof(sess));
    ogs_list_init(&sess.qos_flow_to_modify_list);

    memset(&info, 0, sizeof(info));
    info.recognized = true;
    info.operation = SMF_MBS_NAS_OPERATION_LEAVE;
    /* info.mbs_sess_found deliberately left false (its default): this is
     * exactly the "no MBS Session Context found for this TMGI" case
     * gsm-handler.c's own correlation loop logs and does not correlate. */
    info.tmgi.mbs_service_id = (char *)"888888";
    info.tmgi.plmn_id.mcc1 = 2;
    info.tmgi.plmn_id.mcc2 = 2;
    info.tmgi.plmn_id.mcc3 = 2;
    info.tmgi.plmn_id.mnc1 = 2;
    info.tmgi.plmn_id.mnc2 = 2;
    info.tmgi.plmn_id.mnc3 = 2;

    ogs_list_init(&mbs_list);
    ogs_list_add(&mbs_list, &info.lnode);

    pkbuf = ngap_build_pdu_session_resource_modify_request_transfer(
            &sess, false, &mbs_list);
    ABTS_PTR_NOTNULL(tc, pkbuf);

    memset(&message, 0, sizeof(message));
    rv = ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
            &message, sizeof(message), pkbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    ABTS_INT_EQUAL(tc, 0, OGS_ASN_LIST_COUNT(message.protocolIEs));

    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
            &message);
    ogs_pkbuf_free(pkbuf);
}

/* (f) Mixed entries: one recognized, correlated JOIN and one recognized,
 * correlated LEAVE, different TMGIs, in the same list. Both IEs must appear
 * together, independently, in the one transfer: MBS Session Setup or Modify
 * Request List carrying the JOIN's TMGI, MBS Session To Release List
 * carrying the LEAVE's TMGI. */
static void mbs_join_relay_test6_mixed_join_and_leave(abts_case *tc, void *data)
{
    smf_sess_t sess;
    ogs_list_t mbs_list;
    smf_mbs_nas_session_info_t join_info;
    smf_mbs_nas_session_info_t leave_info;
    ogs_pkbuf_t *pkbuf = NULL;
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;
    NGAP_PDUSessionResourceModifyRequestTransferIEs_t *ie = NULL;
    NGAP_MBSSessionSetuporModifyRequestItem_t *join_item = NULL;
    NGAP_MBSSessionToReleaseItem_t *leave_item = NULL;
    ogs_tmgi_t decoded;
    int rv;

    memset(&sess, 0, sizeof(sess));
    ogs_list_init(&sess.qos_flow_to_modify_list);

    memset(&join_info, 0, sizeof(join_info));
    join_info.recognized = true;
    join_info.operation = SMF_MBS_NAS_OPERATION_JOIN;
    join_info.mbs_sess_found = true;
    join_info.accepted = true;
    join_info.tmgi.mbs_service_id = (char *)"111111";
    join_info.tmgi.plmn_id.mcc1 = 1;
    join_info.tmgi.plmn_id.mcc2 = 1;
    join_info.tmgi.plmn_id.mcc3 = 1;
    join_info.tmgi.plmn_id.mnc1 = 1;
    join_info.tmgi.plmn_id.mnc2 = 1;
    join_info.tmgi.plmn_id.mnc3 = 1;

    memset(&leave_info, 0, sizeof(leave_info));
    leave_info.recognized = true;
    leave_info.operation = SMF_MBS_NAS_OPERATION_LEAVE;
    leave_info.mbs_sess_found = true;
    leave_info.accepted = true;
    leave_info.tmgi.mbs_service_id = (char *)"222222";
    leave_info.tmgi.plmn_id.mcc1 = 2;
    leave_info.tmgi.plmn_id.mcc2 = 2;
    leave_info.tmgi.plmn_id.mcc3 = 2;
    leave_info.tmgi.plmn_id.mnc1 = 2;
    leave_info.tmgi.plmn_id.mnc2 = 2;
    leave_info.tmgi.plmn_id.mnc3 = 2;

    ogs_list_init(&mbs_list);
    ogs_list_add(&mbs_list, &join_info.lnode);
    ogs_list_add(&mbs_list, &leave_info.lnode);

    pkbuf = ngap_build_pdu_session_resource_modify_request_transfer(
            &sess, false, &mbs_list);
    ABTS_PTR_NOTNULL(tc, pkbuf);

    memset(&message, 0, sizeof(message));
    rv = ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
            &message, sizeof(message), pkbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    ie = find_ie(tc, &message,
            NGAP_ProtocolIE_ID_id_MBSSessionSetuporModifyRequestList);
    ABTS_PTR_NOTNULL(tc, ie);
    ABTS_INT_EQUAL(tc, 1,
            ie->value.choice.MBSSessionSetuporModifyRequestList->list.count);
    join_item = ie->value.choice.MBSSessionSetuporModifyRequestList->list.array[0];
    ABTS_PTR_NOTNULL(tc, join_item);
    memset(&decoded, 0, sizeof(decoded));
    ogs_ngap_ASN_to_5gs_tmgi(&join_item->mBS_SessionID->tMGI, &decoded);
    ABTS_STR_EQUAL(tc, "111111", decoded.mbs_service_id);
    ogs_free(decoded.mbs_service_id);

    ie = find_ie(tc, &message,
            NGAP_ProtocolIE_ID_id_MBSSessionToReleaseList);
    ABTS_PTR_NOTNULL(tc, ie);
    ABTS_INT_EQUAL(tc, 1,
            ie->value.choice.MBSSessionToReleaseList->list.count);
    leave_item = ie->value.choice.MBSSessionToReleaseList->list.array[0];
    ABTS_PTR_NOTNULL(tc, leave_item);
    memset(&decoded, 0, sizeof(decoded));
    ogs_ngap_ASN_to_5gs_tmgi(&leave_item->mBS_SessionID->tMGI, &decoded);
    ABTS_STR_EQUAL(tc, "222222", decoded.mbs_service_id);
    ABTS_INT_EQUAL(tc, NGAP_Cause_PR_nas, leave_item->cause->present);
    ABTS_INT_EQUAL(tc, NGAP_CauseNas_normal_release,
            leave_item->cause->choice.nas);
    ogs_free(decoded.mbs_service_id);

    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
            &message);
    ogs_pkbuf_free(pkbuf);
}

abts_suite *test_mbs_join_relay(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, mbs_join_relay_test1_qos_only_unchanged, NULL);
    abts_run_test(suite, mbs_join_relay_test2_mbs_only_join, NULL);
    abts_run_test(suite, mbs_join_relay_test3_leave_relayed, NULL);
    abts_run_test(suite, mbs_join_relay_test4_join_not_correlated, NULL);
    abts_run_test(suite, mbs_join_relay_test5_leave_not_correlated, NULL);
    abts_run_test(suite, mbs_join_relay_test6_mixed_join_and_leave, NULL);

    return suite;
}
