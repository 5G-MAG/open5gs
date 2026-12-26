/*
 * Unit tests of the Core Network Assistance Information for RRC INACTIVE that the AMF gives to the NG-RAN node
 * (src/amf/ngap-build.c): in the INITIAL CONTEXT SETUP REQUEST, the HANDOVER REQUEST and the PATH SWITCH REQUEST
 * ACKNOWLEDGE, and again in a UE CONTEXT MODIFICATION REQUEST when a new 5G-GUTI changes the UE identity the node pages
 * the UE by. Also the UE Security Capabilities of the PATH SWITCH REQUEST ACKNOWLEDGE, built in the same message, and the
 * UE specific DRX (src/amf/gmm-handler.c): accepted at the registration, given to the NG-RAN node and used in PAGING.
 * Runs on its own with `meson test amf-inactive`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "ngap-build.h"
#include "gmm-build.h"
#include "gmm-handler.h"
#include "metrics.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* Two TACs in the registration area, T3512 of 540 seconds */
static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
    "amf:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.5\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.201:7777\n"
    "  ngap:\n"
    "    server:\n"
    "      - address: 127.0.0.5\n"
    "  guami:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      amf_id:\n"
    "        region: 2\n"
    "        set: 1\n"
    "  tai:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      tac: [1, 3]\n"
    "  plmn_support:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      s_nssai:\n"
    "        - sst: 1\n"
    "  security:\n"
    "    integrity_order : [ NIA2, NIA1, NIA0 ]\n"
    "    ciphering_order : [ NEA0, NEA1, NEA2 ]\n"
    "  network_name:\n"
    "    full: Open5GS\n"
    "    short: Next\n"
    "  amf_name: open5gs-amf-test\n"
    "  time:\n"
    "    t3512:\n"
    "      value: 540\n";

static int amf_context_setup(void)
{
    char dir[] = "/tmp/amf-inactive-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-inactive", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/amf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("amf") != OGS_OK) return OGS_ERROR;
    amf_metrics_init();
    ogs_sbi_context_init(OpenAPI_nf_type_AMF);
    amf_context_init();
    if (ogs_sbi_context_parse_config("amf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (amf_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

/* A registered UE on an NG connection, in TAC 1 */
static amf_ue_t *add_ue(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id)
{
    ran_ue_t *ran_ue = ran_ue_add(gnb, ran_ue_ngap_id);
    amf_ue_t *amf_ue = NULL;

    ogs_assert(ran_ue);
    ogs_plmn_id_build(&ran_ue->saved.nr_tai.plmn_id, 999, 70, 2);
    ran_ue->saved.nr_tai.tac.v = 1;
    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    amf_ue_set_supi(amf_ue, (char *)"imsi-999700000000001");
    amf_ue->allowed_nssai.num_of_s_nssai = 1;
    amf_ue->allowed_nssai.s_nssai[0].sst = 1;
    amf_ue->allowed_nssai.s_nssai[0].sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    return amf_ue;
}

static void remove_ue(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    amf_ue_remove(amf_ue);
    ran_ue_remove(ran_ue);
}

/* The Core Network Assistance Information for RRC INACTIVE of a decoded message, NULL if absent */
static NGAP_CoreNetworkAssistanceInformationForInactive_t *cn_assist_info_of(NGAP_NGAP_PDU_t *pdu)
{
    NGAP_InitiatingMessage_t *msg = pdu->choice.initiatingMessage;
    int i;

    if (pdu->present == NGAP_NGAP_PDU_PR_successfulOutcome) {
        NGAP_SuccessfulOutcome_t *outcome = pdu->choice.successfulOutcome;
        NGAP_PathSwitchRequestAcknowledge_t *ack = NULL;

        if (outcome->procedureCode != NGAP_ProcedureCode_id_PathSwitchRequest)
            return NULL;
        ack = outcome->value.choice.PathSwitchRequestAcknowledge;
        for (i = 0; i < OGS_ASN_LIST_COUNT(ack->protocolIEs); i++) {
            NGAP_PathSwitchRequestAcknowledgeIEs_t *ie = OGS_ASN_LIST_GET(ack->protocolIEs, i);
            if (ie->id == NGAP_ProtocolIE_ID_id_CoreNetworkAssistanceInformationForInactive)
                return ie->value.choice.CoreNetworkAssistanceInformationForInactive;
        }
        return NULL;
    }

    if (msg->procedureCode == NGAP_ProcedureCode_id_HandoverResourceAllocation) {
        NGAP_HandoverRequest_t *req = msg->value.choice.HandoverRequest;
        for (i = 0; i < OGS_ASN_LIST_COUNT(req->protocolIEs); i++) {
            NGAP_HandoverRequestIEs_t *ie = OGS_ASN_LIST_GET(req->protocolIEs, i);
            if (ie->id == NGAP_ProtocolIE_ID_id_CoreNetworkAssistanceInformationForInactive)
                return ie->value.choice.CoreNetworkAssistanceInformationForInactive;
        }
    } else if (msg->procedureCode == NGAP_ProcedureCode_id_InitialContextSetup) {
        NGAP_InitialContextSetupRequest_t *req = msg->value.choice.InitialContextSetupRequest;
        for (i = 0; i < OGS_ASN_LIST_COUNT(req->protocolIEs); i++) {
            NGAP_InitialContextSetupRequestIEs_t *ie = OGS_ASN_LIST_GET(req->protocolIEs, i);
            if (ie->id == NGAP_ProtocolIE_ID_id_CoreNetworkAssistanceInformationForInactive)
                return ie->value.choice.CoreNetworkAssistanceInformationForInactive;
        }
    } else if (msg->procedureCode == NGAP_ProcedureCode_id_UEContextModification) {
        NGAP_UEContextModificationRequest_t *req = msg->value.choice.UEContextModificationRequest;
        for (i = 0; i < OGS_ASN_LIST_COUNT(req->protocolIEs); i++) {
            NGAP_UEContextModificationRequestIEs_t *ie = OGS_ASN_LIST_GET(req->protocolIEs, i);
            if (ie->id == NGAP_ProtocolIE_ID_id_CoreNetworkAssistanceInformationForInactive)
                return ie->value.choice.CoreNetworkAssistanceInformationForInactive;
        }
    }
    return NULL;
}

static uint16_t ue_identity_index_value(NGAP_CoreNetworkAssistanceInformationForInactive_t *info)
{
    BIT_STRING_t *index = &info->uEIdentityIndexValue->choice.indexLength10;

    return (index->buf[0] << 2) | (index->buf[1] >> 6);
}

/* Decodes a built message and checks its Core Network Assistance Information: UE_ID, T3512 and the registration area */
static void check_cn_assist_info(ogs_pkbuf_t *pkbuf, uint32_t m_tmsi)
{
    NGAP_NGAP_PDU_t decoded;
    NGAP_CoreNetworkAssistanceInformationForInactive_t *info = NULL;
    ogs_5gs_tai_t tai;

    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return;
    memset(&decoded, 0, sizeof(decoded));
    CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);

    info = cn_assist_info_of(&decoded);
    CHECK(info != NULL);
    if (info) {
        /* TS 38.304 V19.3.0 clause 7.1: UE_ID "5G-S-TMSI mod 1024" */
        CHECK(info->uEIdentityIndexValue != NULL &&
                info->uEIdentityIndexValue->present == NGAP_UEIdentityIndexValue_PR_indexLength10);
        if (info->uEIdentityIndexValue)
            CHECK(ue_identity_index_value(info) == m_tmsi % 1024);
        /* 540 seconds: 18 times 30 seconds, unit 1 0 0 */
        CHECK(info->periodicRegistrationUpdateTimer.size == 1 &&
                info->periodicRegistrationUpdateTimer.buf[0] == ((4 << 5) | 18));
        CHECK(info->tAIListForInactive != NULL && info->tAIListForInactive->list.count == 2);
        if (info->tAIListForInactive && info->tAIListForInactive->list.count == 2) {
            ogs_ngap_ASN_to_5gs_tai(info->tAIListForInactive->list.array[0]->tAI, &tai);
            CHECK(tai.tac.v == 1);
            ogs_ngap_ASN_to_5gs_tai(info->tAIListForInactive->list.array[1]->tAI, &tai);
            CHECK(tai.tac.v == 3);
        }
        CHECK(info->uESpecificDRX == NULL && info->mICOModeIndication == NULL);
    }
    ogs_ngap_free(&decoded);
}

/* TS 38.413 V19.4.0 clause 8.3.1.2: the INITIAL CONTEXT SETUP REQUEST of a registration carries the information for the
 * 5G-GUTI the Registration Accept gives; after the Registration Complete nothing changes, so nothing is sent again. */
static void test_initial_context_setup_carries_the_information(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1);

    /* no NG context with the information yet: no update */
    amf_ue_new_guti(amf_ue);
    CHECK(ngap_build_ue_context_modification_request_cn_assist(amf_ue) == NULL);

    check_cn_assist_info(ngap_ue_build_initial_context_setup_request(amf_ue, NULL), amf_ue->next.guti.m_tmsi);

    amf_ue_confirm_guti(amf_ue);
    CHECK(ngap_build_ue_context_modification_request_cn_assist(amf_ue) == NULL);

    remove_ue(amf_ue);
}

/* TS 23.501 V19.9.0 clause 5.3.3.2.5: after a service request in response to paging the INITIAL CONTEXT SETUP REQUEST
 * carries the current 5G-GUTI; the CONFIGURATION UPDATE COMMAND then gives a new one, and once the UE confirms it the
 * NG-RAN node gets the information again, in a UE CONTEXT MODIFICATION REQUEST, once. */
static void test_new_5g_guti_updates_the_information(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 2);
    uint32_t old_m_tmsi;

    amf_ue_new_guti(amf_ue);
    amf_ue_confirm_guti(amf_ue);
    old_m_tmsi = amf_ue->current.guti.m_tmsi;
    check_cn_assist_info(ngap_ue_build_initial_context_setup_request(amf_ue, NULL), old_m_tmsi);

    amf_ue_new_guti(amf_ue);
    amf_ue_confirm_guti(amf_ue);
    CHECK(amf_ue->current.guti.m_tmsi != old_m_tmsi);
    check_cn_assist_info(ngap_build_ue_context_modification_request_cn_assist(amf_ue), amf_ue->current.guti.m_tmsi);
    CHECK(ngap_build_ue_context_modification_request_cn_assist(amf_ue) == NULL);

    remove_ue(amf_ue);
}

/* TS 38.413 V19.4.0 clause 8.4.2.2: the HANDOVER REQUEST carries the information to the target NG-RAN node; after the
 * handover, a new 5G-GUTI updates it there. */
static void test_handover_request_carries_the_information(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 3);
    ran_ue_t *source_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ran_ue_t *target_ue = ran_ue_add(gnb, 4);
    uint8_t container[] = { 0x40 };

    ogs_assert(target_ue);
    amf_ue_new_guti(amf_ue);
    amf_ue_confirm_guti(amf_ue);
    source_ue_associate_target_ue(source_ue, target_ue);
    ogs_asn_buffer_to_OCTET_STRING(container, sizeof(container), &amf_ue->handover.container);
    amf_ue->handover.type = NGAP_HandoverType_intra5gs;
    amf_ue->handover.group = NGAP_Cause_PR_radioNetwork;
    amf_ue->handover.cause = NGAP_CauseRadioNetwork_handover_desirable_for_radio_reason;

    check_cn_assist_info(ngap_build_handover_request(target_ue, NULL), amf_ue->current.guti.m_tmsi);
    CHECK(target_ue->cn_assist_info_sent);

    /* Handover Notify: the UE is now on the target NG connection */
    source_ue_deassociate_target_ue(source_ue);
    ran_ue_remove(source_ue);
    amf_ue_associate_ran_ue(amf_ue, target_ue);

    amf_ue_new_guti(amf_ue);
    amf_ue_confirm_guti(amf_ue);
    check_cn_assist_info(ngap_build_ue_context_modification_request_cn_assist(amf_ue), amf_ue->current.guti.m_tmsi);

    remove_ue(amf_ue);
}

/* TS 38.413 V19.4.0 clause 8.4.4.2: the PATH SWITCH REQUEST ACKNOWLEDGE carries the information to the new serving
 * NG-RAN node. */
static void test_path_switch_ack_carries_the_information(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 5);
    ran_ue_t *old_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ran_ue_t *new_ue = ran_ue_add(gnb, 6);
    amf_sess_t *sess = amf_sess_add(amf_ue, 1);

    ogs_assert(new_ue);
    /* the PDU Session Resource Switched List needs one session */
    sess->transfer.path_switch_request_ack = ogs_pkbuf_alloc(NULL, 1);
    ogs_assert(sess->transfer.path_switch_request_ack);
    ogs_pkbuf_put_u8(sess->transfer.path_switch_request_ack, 0);
    amf_ue_new_guti(amf_ue);
    amf_ue_confirm_guti(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, new_ue);
    ran_ue_remove(old_ue);

    check_cn_assist_info(ngap_build_path_switch_ack(amf_ue), amf_ue->current.guti.m_tmsi);
    CHECK(new_ue->cn_assist_info_sent);

    remove_ue(amf_ue);
}

/* The UE Security Capabilities the PATH SWITCH REQUEST ACKNOWLEDGE gives when the PATH SWITCH REQUEST brought other
 * ones: the message keeps all its IEs and carries the capabilities stored for the UE. */
static void test_path_switch_ack_carries_the_ue_security_capabilities(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 7);
    ran_ue_t *old_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ran_ue_t *new_ue = ran_ue_add(gnb, 8);
    amf_sess_t *sess = amf_sess_add(amf_ue, 1);
    NGAP_NGAP_PDU_t decoded;
    NGAP_PathSwitchRequestAcknowledge_t *ack = NULL;
    NGAP_UESecurityCapabilities_t *caps = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    int i, num_of_ies = 0;

    ogs_assert(new_ue);
    sess->transfer.path_switch_request_ack = ogs_pkbuf_alloc(NULL, 1);
    ogs_assert(sess->transfer.path_switch_request_ack);
    ogs_pkbuf_put_u8(sess->transfer.path_switch_request_ack, 0);
    amf_ue_new_guti(amf_ue);
    amf_ue_confirm_guti(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, new_ue);
    ran_ue_remove(old_ue);
    amf_ue->ue_security_capability.nr_ea = 0xe0;
    amf_ue->ue_security_capability.nr_ia = 0x60;
    amf_ue->ue_security_capability.eutra_ea = 0x70;
    amf_ue->ue_security_capability.eutra_ia = 0x30;
    amf_ue->send_ue_security_capability_in_path_switch_ack = true;

    pkbuf = ngap_build_path_switch_ack(amf_ue);
    CHECK(pkbuf != NULL);
    CHECK(!amf_ue->send_ue_security_capability_in_path_switch_ack);
    if (!pkbuf) {
        remove_ue(amf_ue);
        return;
    }
    memset(&decoded, 0, sizeof(decoded));
    CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);

    ack = decoded.choice.successfulOutcome->value.choice.PathSwitchRequestAcknowledge;
    for (i = 0; i < OGS_ASN_LIST_COUNT(ack->protocolIEs); i++) {
        NGAP_PathSwitchRequestAcknowledgeIEs_t *ie = OGS_ASN_LIST_GET(ack->protocolIEs, i);
        num_of_ies++;
        if (ie->id == NGAP_ProtocolIE_ID_id_UESecurityCapabilities)
            caps = ie->value.choice.UESecurityCapabilities;
    }
    /* AMF and RAN UE NGAP IDs, UE Security Capabilities, Security Context, PDU Session Resource Switched List,
     * Allowed NSSAI and Core Network Assistance Information for RRC INACTIVE */
    CHECK(num_of_ies == 7);
    CHECK(caps != NULL);
    if (caps) {
        CHECK(caps->nRencryptionAlgorithms.size == 2 && caps->nRencryptionAlgorithms.buf[0] == 0xc0);
        CHECK(caps->nRintegrityProtectionAlgorithms.size == 2 &&
                caps->nRintegrityProtectionAlgorithms.buf[0] == 0xc0);
        CHECK(caps->eUTRAencryptionAlgorithms.size == 2 && caps->eUTRAencryptionAlgorithms.buf[0] == 0xe0);
        CHECK(caps->eUTRAintegrityProtectionAlgorithms.size == 2 &&
                caps->eUTRAintegrityProtectionAlgorithms.buf[0] == 0x60);
    }
    ogs_ngap_free(&decoded);

    remove_ue(amf_ue);
}

/* The DRX value that the REGISTRATION ACCEPT negotiates, -1 without the IE */
static int negotiated_drx(amf_ue_t *amf_ue)
{
    ogs_nas_5gs_message_t message;
    ogs_pkbuf_t *pkbuf = NULL;
    int value = -1;

    amf_ue->nas.access_type = OGS_ACCESS_TYPE_3GPP;
    pkbuf = gmm_build_registration_accept(amf_ue);
    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return -1;
    ogs_pkbuf_pull(pkbuf, sizeof(ogs_nas_5gs_security_header_t));
    CHECK(ogs_nas_5gmm_decode(&message, pkbuf) == OGS_OK);
    if (message.gmm.registration_accept.presencemask &
            OGS_NAS_5GS_REGISTRATION_ACCEPT_NEGOTIATED_DRX_PARAMETERS_PRESENT)
        value = message.gmm.registration_accept.negotiated_drx_parameters.value;
    ogs_pkbuf_free(pkbuf);
    return value;
}

/* The Paging DRX of the PAGING of the UE, -1 without the IE */
static int drx_of_paging(amf_ue_t *amf_ue)
{
    ogs_ngap_message_t pdu;
    ogs_pkbuf_t *pkbuf = ngap_build_paging(amf_ue, &amf_ue->nr_tai, 1, 0);
    NGAP_Paging_t *paging = NULL;
    int i, value = -1;

    CHECK(pkbuf != NULL && ogs_ngap_decode(&pdu, pkbuf) == OGS_OK);
    paging = pdu.choice.initiatingMessage->value.choice.Paging;
    for (i = 0; i < OGS_ASN_LIST_COUNT(paging->protocolIEs); i++) {
        NGAP_PagingIEs_t *ie = OGS_ASN_LIST_GET(paging->protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_PagingDRX)
            value = *ie->value.choice.PagingDRX;
    }
    ogs_ngap_free(&pdu);
    ogs_pkbuf_free(pkbuf);
    return value;
}

/* The UE specific DRX in the Core Network Assistance Information for RRC INACTIVE, -1 without the IE */
static int drx_for_inactive(amf_ue_t *amf_ue)
{
    ogs_ngap_message_t pdu;
    ogs_pkbuf_t *pkbuf = ngap_ue_build_initial_context_setup_request(amf_ue, NULL);
    NGAP_CoreNetworkAssistanceInformationForInactive_t *info = NULL;
    int value = -1;

    CHECK(pkbuf != NULL && ogs_ngap_decode(&pdu, pkbuf) == OGS_OK);
    info = cn_assist_info_of(&pdu);
    CHECK(info != NULL);
    if (info && info->uESpecificDRX)
        value = *info->uESpecificDRX;
    ogs_ngap_free(&pdu);
    ogs_pkbuf_free(pkbuf);
    return value;
}

/* TS 23.501 V19.9.0 clause 5.4.5: "The AMF shall determine Accepted DRX parameters based on the received UE specific DRX
 * parameters and the AMF should accept the UE requested values" */
static void test_ue_specific_drx(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 6);
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ogs_nas_5gs_registration_request_t request;

    memcpy(&amf_ue->nr_tai, &ran_ue->saved.nr_tai, sizeof(amf_ue->nr_tai));
    amf_ue_new_guti(amf_ue);

    /* none asked for */
    memset(&request, 0, sizeof(request));
    amf_ue->nas.registration.value = OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL;
    CHECK(gmm_handle_registration_update(ran_ue, amf_ue, &request) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    CHECK(negotiated_drx(amf_ue) == -1 && drx_of_paging(amf_ue) == -1 && drx_for_inactive(amf_ue) == -1);

    /* T = 128 */
    request.presencemask = OGS_NAS_5GS_REGISTRATION_REQUEST_REQUESTED_DRX_PARAMETERS_PRESENT;
    request.requested_drx_parameters.length = 1;
    request.requested_drx_parameters.value = 3;
    CHECK(gmm_handle_registration_update(ran_ue, amf_ue, &request) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    CHECK(negotiated_drx(amf_ue) == 3);
    CHECK(drx_of_paging(amf_ue) == NGAP_PagingDRX_v128);
    CHECK(drx_for_inactive(amf_ue) == NGAP_PagingDRX_v128);

    /* a periodic registration does not have the IE, nor changes the DRX */
    request.presencemask = 0;
    amf_ue->nas.registration.value = OGS_NAS_5GS_REGISTRATION_TYPE_PERIODIC_UPDATING;
    CHECK(gmm_handle_registration_update(ran_ue, amf_ue, &request) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    CHECK(negotiated_drx(amf_ue) == -1 && drx_of_paging(amf_ue) == NGAP_PagingDRX_v128);

    /* TS 24.501 V19.8.0 clause 9.11.3.2A: "DRX value not specified" is a value that is not defined */
    request.presencemask = OGS_NAS_5GS_REGISTRATION_REQUEST_REQUESTED_DRX_PARAMETERS_PRESENT;
    request.requested_drx_parameters.value = 9;
    amf_ue->nas.registration.value = OGS_NAS_5GS_REGISTRATION_TYPE_MOBILITY_UPDATING;
    CHECK(gmm_handle_registration_update(ran_ue, amf_ue, &request) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    CHECK(negotiated_drx(amf_ue) == 0 && drx_of_paging(amf_ue) == -1 && drx_for_inactive(amf_ue) == -1);

    /* nor does the UE keep its DRX when it does not ask for it in a mobility registration */
    request.requested_drx_parameters.value = 1;
    CHECK(gmm_handle_registration_update(ran_ue, amf_ue, &request) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    CHECK(drx_of_paging(amf_ue) == NGAP_PagingDRX_v32);
    request.presencemask = 0;
    CHECK(gmm_handle_registration_update(ran_ue, amf_ue, &request) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    CHECK(negotiated_drx(amf_ue) == -1 && drx_of_paging(amf_ue) == -1);

    remove_ue(amf_ue);
}

int main(void)
{
    amf_gnb_t *gnb = NULL;
    ogs_sockaddr_t *addr = NULL;

    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    addr = ogs_calloc(1, sizeof(*addr));
    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(1001);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 2;

    test_initial_context_setup_carries_the_information(gnb);
    test_new_5g_guti_updates_the_information(gnb);
    test_handover_request_carries_the_information(gnb);
    test_path_switch_ack_carries_the_information(gnb);
    test_path_switch_ack_carries_the_ue_security_capabilities(gnb);

    test_ue_specific_drx(gnb);

    amf_gnb_remove(gnb);
    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-inactive: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
