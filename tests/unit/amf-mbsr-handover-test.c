/*
 * Unit tests of the handover of an MBSR (mobile base station relay, a mobile IAB-MT) that operates without PDU sessions:
 * the NG-RAN node hands over a dummy PDU session (PDU session identity 0), which the AMF does not forward to any SMF.
 *
 * Cases of board 84 (card 526): dc7c423a6f06 (N2 handover) and a731d44f5b9f (Xn handover); both shall; and 7094e3769d8e (the
 * Additional ULI of the Path Switch Request, which the Xn handover test gives), which is a "may".
 * The messages are decoded from what the AMF queues for the NG-RAN nodes.
 *
 * Self-contained (its own main): `meson test amf-mbsr-handover`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "gmm-build.h"
#include "gmm-handler.h"
#include "ngap-handler.h"
#include "nas-path.h"
#include "metrics.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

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
    "      tac: 1\n"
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
    char dir[] = "/tmp/amf-mbsr-ho-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbsr-handover", "-c", path, NULL };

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

/* An NG-RAN node connected to the AMF, with its own association */
static amf_gnb_t *add_gnb(uint32_t gnb_id, uint16_t port)
{
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));
    amf_gnb_t *gnb;

    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(port);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 2;
    ogs_plmn_id_build(&gnb->plmn_id, 999, 70, 2);
    CHECK(amf_gnb_set_gnb_id(gnb, gnb_id, 22) == OGS_OK);
    return gnb;
}

/* An INITIAL UE MESSAGE of the NG-RAN node \p gnb as the AMF receives it: encoded and decoded, then handed to the handler
 * of the NGAP state machine. The NAS PDU is the header of a plain REGISTRATION REQUEST, which is queued for the 5GMM
 * state machine and not run here. */
static void receive_initial_ue_message(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, bool mobile_iab_node)
{
    static const uint8_t nas_pdu[] = { 0x7e, 0x00, 0x41, 0x79, 0x00, 0x00 };
    ogs_ngap_message_t pdu, decoded;
    NGAP_InitiatingMessage_t *initiating;
    NGAP_InitialUEMessage_t *message;
    NGAP_InitialUEMessage_IEs_t *ie;
    NGAP_UserLocationInformationNR_t *nr;
    ogs_nr_cgi_t cgi;
    ogs_5gs_tai_t tai;
    ogs_pkbuf_t *pkbuf;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = ogs_calloc(1, sizeof(NGAP_InitiatingMessage_t));
    initiating = pdu.choice.initiatingMessage;
    initiating->procedureCode = NGAP_ProcedureCode_id_InitialUEMessage;
    initiating->criticality = NGAP_Criticality_ignore;
    initiating->value.present = NGAP_InitiatingMessage__value_PR_InitialUEMessage;
    message = ogs_calloc(1, sizeof(*message));
    initiating->value.choice.InitialUEMessage = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_InitialUEMessage);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_InitialUEMessage_IEs__value_PR_RAN_UE_NGAP_ID;
    ie->value.choice.RAN_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_RAN_UE_NGAP_ID_t));
    *ie->value.choice.RAN_UE_NGAP_ID = ran_ue_ngap_id;

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_NAS_PDU;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_InitialUEMessage_IEs__value_PR_NAS_PDU;
    ie->value.choice.NAS_PDU = ogs_calloc(1, sizeof(NGAP_NAS_PDU_t));
    ogs_asn_buffer_to_OCTET_STRING((void *)nas_pdu, sizeof(nas_pdu), ie->value.choice.NAS_PDU);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_UserLocationInformation;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_InitialUEMessage_IEs__value_PR_UserLocationInformation;
    ie->value.choice.UserLocationInformation = ogs_calloc(1, sizeof(NGAP_UserLocationInformation_t));
    ie->value.choice.UserLocationInformation->present = NGAP_UserLocationInformation_PR_userLocationInformationNR;
    nr = ogs_calloc(1, sizeof(*nr));
    ie->value.choice.UserLocationInformation->choice.userLocationInformationNR = nr;
    nr->nR_CGI = ogs_calloc(1, sizeof(NGAP_NR_CGI_t));
    nr->tAI = ogs_calloc(1, sizeof(NGAP_TAI_t));
    memset(&cgi, 0, sizeof(cgi));
    ogs_plmn_id_build(&cgi.plmn_id, 999, 70, 2);
    cgi.cell_id = 0x1234;
    ogs_ngap_nr_cgi_to_ASN(&cgi, nr->nR_CGI);
    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&tai.plmn_id, 999, 70, 2);
    tai.tac.v = 1;
    ogs_ngap_5gs_tai_to_ASN(&tai, nr->tAI);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RRCEstablishmentCause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_InitialUEMessage_IEs__value_PR_RRCEstablishmentCause;
    ie->value.choice.RRCEstablishmentCause = ogs_calloc(1, sizeof(NGAP_RRCEstablishmentCause_t));
    *ie->value.choice.RRCEstablishmentCause = NGAP_RRCEstablishmentCause_mo_Signalling;

    if (mobile_iab_node) {
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(message->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MobileIABNodeIndication;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present = NGAP_InitialUEMessage_IEs__value_PR_MobileIABNodeIndication;
        ie->value.choice.MobileIABNodeIndication = ogs_calloc(1, sizeof(NGAP_MobileIABNodeIndication_t));
        *ie->value.choice.MobileIABNodeIndication = NGAP_MobileIABNodeIndication_true;
    }

    pkbuf = ogs_ngap_encode(&pdu);
    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return;
    memset(&decoded, 0, sizeof(decoded));
    CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);

    ngap_handle_initial_ue_message(gnb, &decoded);
    ogs_ngap_free(&decoded);
}

/* A UE, the registration request of which has been received from an NG connection that did (or did not) carry the Mobile
 * IAB Node Indication, with the given 5GS registration type */
static amf_ue_t *register_ue(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, bool mobile_iab_node, uint8_t registration_type,
        OpenAPI_mbsr_operation_allowed_t *mbsr_operation_allowed)
{
    ran_ue_t *ran_ue;
    amf_ue_t *amf_ue;
    ogs_nas_5gs_registration_request_t request;
    ogs_nas_security_header_type_t h;
    ogs_nas_5gs_mobile_identity_guti_t guti;
    ogs_nas_5gmm_cause_t cause;

    receive_initial_ue_message(gnb, ran_ue_ngap_id, mobile_iab_node);
    ran_ue = ran_ue_find_by_ran_ue_ngap_id(gnb, ran_ue_ngap_id);
    CHECK(ran_ue != NULL);
    if (!ran_ue)
        return NULL;
    /* the Mobile IAB Node Indication is the one of the message */
    CHECK(ran_ue->mobile_iab_node == mobile_iab_node);

    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    amf_ue_set_mbsr_operation_allowed(amf_ue, mbsr_operation_allowed);

    memset(&request, 0, sizeof(request));
    memset(&h, 0, sizeof(h));
    memset(&guti, 0, sizeof(guti));
    guti.h.type = OGS_NAS_5GS_MOBILE_IDENTITY_GUTI;
    request.registration_type.value = registration_type;
    request.registration_type.ksi = OGS_NAS_KSI_NO_KEY_IS_AVAILABLE;
    request.mobile_identity.length = sizeof(guti);
    request.mobile_identity.buffer = &guti;
    request.presencemask |= OGS_NAS_5GS_REGISTRATION_REQUEST_UE_SECURITY_CAPABILITY_PRESENT;
    request.ue_security_capability.length = 2;
    request.ue_security_capability.nr_ea = 0xe0;
    request.ue_security_capability.nr_ia = 0x60;
    cause = gmm_handle_registration_request(amf_ue, h, NGAP_ProcedureCode_id_InitialUEMessage, &request);
    CHECK(cause == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);

    /* what the registration accept builder reads of the UE: a slice, and the null security algorithms */
    amf_ue->allowed_nssai.num_of_s_nssai = 1;
    amf_ue->allowed_nssai.s_nssai[0].sst = 1;
    amf_ue->selected_enc_algorithm = 0;
    amf_ue->selected_int_algorithm = 0;
    return amf_ue;
}

/* The first NGAP message that the AMF queued for \p gnb, decoded; false when there is none */
static bool take_sent(amf_gnb_t *gnb, ogs_ngap_message_t *decoded)
{
    ogs_pkbuf_t *pkbuf = ogs_list_first(&gnb->sctp.write_queue);

    memset(decoded, 0, sizeof(*decoded));
    if (!pkbuf)
        return false;
    ogs_list_remove(&gnb->sctp.write_queue, pkbuf);
    CHECK(ogs_ngap_decode(decoded, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);
    return true;
}

static ogs_pkbuf_t *encode_and_decode(ogs_ngap_message_t *pdu, ogs_ngap_message_t *decoded)
{
    ogs_pkbuf_t *pkbuf = ogs_ngap_encode(pdu);

    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return NULL;
    memset(decoded, 0, sizeof(*decoded));
    CHECK(ogs_ngap_decode(decoded, pkbuf) == OGS_OK);
    return pkbuf;
}

static const uint8_t dummy_transfer[] = { 0x00, 0x03, 0xd2, 0x04, 0x01, 0x6b };
static const uint8_t source_container[] = { 0x01, 0x02, 0x03, 0x04 };

/* A UE operating as an MBSR with a security context, without PDU sessions, registered through \p gnb */
static amf_ue_t *mbsr_without_pdu_sessions(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id)
{
    amf_ue_t *amf_ue = register_ue(gnb, ran_ue_ngap_id, true, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, NULL);

    CHECK(amf_ue != NULL);
    if (!amf_ue)
        return NULL;
    amf_ue->security_context_available = 1;
    amf_ue->mac_failed = 0;
    amf_ue->nas.ue.ksi = 0;
    CHECK(amf_ue->mbsr.node);
    CHECK(ogs_list_empty(&amf_ue->sess_list));
    return amf_ue;
}

static ogs_ngap_message_t *new_pdu(ogs_ngap_message_t *pdu, int procedure_code, int value_present,
        NGAP_InitiatingMessage_t **initiating)
{
    memset(pdu, 0, sizeof(*pdu));
    pdu->present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu->choice.initiatingMessage = ogs_calloc(1, sizeof(NGAP_InitiatingMessage_t));
    *initiating = pdu->choice.initiatingMessage;
    (*initiating)->procedureCode = procedure_code;
    (*initiating)->criticality = NGAP_Criticality_reject;
    (*initiating)->value.present = value_present;
    return pdu;
}

/* A HANDOVER REQUIRED of \p source for the UE \p ran_ue with one PDU session item: \p psi and the transfer container */
static void receive_handover_required(amf_gnb_t *source, ran_ue_t *ran_ue, uint32_t target_gnb_id, uint8_t psi)
{
    ogs_ngap_message_t pdu, decoded;
    NGAP_InitiatingMessage_t *initiating;
    NGAP_HandoverRequired_t *message;
    NGAP_HandoverRequiredIEs_t *ie;
    NGAP_TargetRANNodeID_t *target;
    NGAP_PDUSessionResourceItemHORqd_t *item;
    ogs_plmn_id_t plmn_id;
    ogs_5gs_tai_t tai;
    ogs_pkbuf_t *pkbuf;

    new_pdu(&pdu, NGAP_ProcedureCode_id_HandoverPreparation, NGAP_InitiatingMessage__value_PR_HandoverRequired,
            &initiating);
    message = ogs_calloc(1, sizeof(*message));
    initiating->value.choice.HandoverRequired = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_HandoverRequired);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverRequiredIEs__value_PR_AMF_UE_NGAP_ID;
    ie->value.choice.AMF_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_AMF_UE_NGAP_ID_t));
    asn_uint642INTEGER(ie->value.choice.AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverRequiredIEs__value_PR_RAN_UE_NGAP_ID;
    ie->value.choice.RAN_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_RAN_UE_NGAP_ID_t));
    *ie->value.choice.RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_HandoverType;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverRequiredIEs__value_PR_HandoverType;
    ie->value.choice.HandoverType = ogs_calloc(1, sizeof(NGAP_HandoverType_t));
    *ie->value.choice.HandoverType = NGAP_HandoverType_intra5gs;

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_Cause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_HandoverRequiredIEs__value_PR_Cause;
    ie->value.choice.Cause = ogs_calloc(1, sizeof(NGAP_Cause_t));
    ie->value.choice.Cause->present = NGAP_Cause_PR_radioNetwork;
    ie->value.choice.Cause->choice.radioNetwork = NGAP_CauseRadioNetwork_handover_desirable_for_radio_reason;

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_TargetID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverRequiredIEs__value_PR_TargetID;
    ie->value.choice.TargetID = ogs_calloc(1, sizeof(NGAP_TargetID_t));
    ie->value.choice.TargetID->present = NGAP_TargetID_PR_targetRANNodeID;
    target = ogs_calloc(1, sizeof(*target));
    ie->value.choice.TargetID->choice.targetRANNodeID = target;
    target->globalRANNodeID = ogs_calloc(1, sizeof(NGAP_GlobalRANNodeID_t));
    target->globalRANNodeID->present = NGAP_GlobalRANNodeID_PR_globalGNB_ID;
    target->globalRANNodeID->choice.globalGNB_ID = ogs_calloc(1, sizeof(NGAP_GlobalGNB_ID_t));
    ogs_plmn_id_build(&plmn_id, 999, 70, 2);
    ogs_asn_buffer_to_OCTET_STRING(&plmn_id, OGS_PLMN_ID_LEN,
            &target->globalRANNodeID->choice.globalGNB_ID->pLMNIdentity);
    target->globalRANNodeID->choice.globalGNB_ID->gNB_ID = ogs_calloc(1, sizeof(NGAP_GNB_ID_t));
    ogs_ngap_uint32_to_GNB_ID(target_gnb_id, 22, target->globalRANNodeID->choice.globalGNB_ID->gNB_ID);
    target->selectedTAI = ogs_calloc(1, sizeof(NGAP_TAI_t));
    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&tai.plmn_id, 999, 70, 2);
    tai.tac.v = 1;
    ogs_ngap_5gs_tai_to_ASN(&tai, target->selectedTAI);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceListHORqd;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverRequiredIEs__value_PR_PDUSessionResourceListHORqd;
    ie->value.choice.PDUSessionResourceListHORqd = ogs_calloc(1, sizeof(NGAP_PDUSessionResourceListHORqd_t));
    item = ogs_calloc(1, sizeof(*item));
    ASN_SEQUENCE_ADD(&ie->value.choice.PDUSessionResourceListHORqd->list, item);
    item->pDUSessionID = psi;
    ogs_asn_buffer_to_OCTET_STRING((void *)dummy_transfer, sizeof(dummy_transfer), &item->handoverRequiredTransfer);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_SourceToTarget_TransparentContainer;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverRequiredIEs__value_PR_SourceToTarget_TransparentContainer;
    ie->value.choice.SourceToTarget_TransparentContainer = ogs_calloc(1, sizeof(NGAP_SourceToTarget_TransparentContainer_t));
    ogs_asn_buffer_to_OCTET_STRING((void *)source_container, sizeof(source_container),
            ie->value.choice.SourceToTarget_TransparentContainer);

    pkbuf = encode_and_decode(&pdu, &decoded);
    if (!pkbuf)
        return;
    ogs_pkbuf_free(pkbuf);
    ngap_handle_handover_required(source, &decoded);
    ogs_ngap_free(&decoded);
}

/* The HANDOVER REQUEST ACKNOWLEDGE of \p target for the target UE, with one admitted PDU session item */
static void receive_handover_request_ack(amf_gnb_t *target, uint64_t target_ran_ue_ngap_id, uint64_t amf_ue_ngap_id,
        uint8_t psi)
{
    ogs_ngap_message_t pdu, decoded;
    NGAP_SuccessfulOutcome_t *successful;
    NGAP_HandoverRequestAcknowledge_t *message;
    NGAP_HandoverRequestAcknowledgeIEs_t *ie;
    NGAP_PDUSessionResourceAdmittedItem_t *item;
    ogs_pkbuf_t *pkbuf;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome = ogs_calloc(1, sizeof(NGAP_SuccessfulOutcome_t));
    successful = pdu.choice.successfulOutcome;
    successful->procedureCode = NGAP_ProcedureCode_id_HandoverResourceAllocation;
    successful->criticality = NGAP_Criticality_reject;
    successful->value.present = NGAP_SuccessfulOutcome__value_PR_HandoverRequestAcknowledge;
    message = ogs_calloc(1, sizeof(*message));
    successful->value.choice.HandoverRequestAcknowledge = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_HandoverRequestAcknowledge);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_HandoverRequestAcknowledgeIEs__value_PR_AMF_UE_NGAP_ID;
    ie->value.choice.AMF_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_AMF_UE_NGAP_ID_t));
    asn_uint642INTEGER(ie->value.choice.AMF_UE_NGAP_ID, amf_ue_ngap_id);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_HandoverRequestAcknowledgeIEs__value_PR_RAN_UE_NGAP_ID;
    ie->value.choice.RAN_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_RAN_UE_NGAP_ID_t));
    *ie->value.choice.RAN_UE_NGAP_ID = target_ran_ue_ngap_id;

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceAdmittedList;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_HandoverRequestAcknowledgeIEs__value_PR_PDUSessionResourceAdmittedList;
    ie->value.choice.PDUSessionResourceAdmittedList = ogs_calloc(1, sizeof(NGAP_PDUSessionResourceAdmittedList_t));
    item = ogs_calloc(1, sizeof(*item));
    ASN_SEQUENCE_ADD(&ie->value.choice.PDUSessionResourceAdmittedList->list, item);
    item->pDUSessionID = psi;
    ogs_asn_buffer_to_OCTET_STRING((void *)dummy_transfer, sizeof(dummy_transfer),
            &item->handoverRequestAcknowledgeTransfer);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_TargetToSource_TransparentContainer;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverRequestAcknowledgeIEs__value_PR_TargetToSource_TransparentContainer;
    ie->value.choice.TargetToSource_TransparentContainer = ogs_calloc(1, sizeof(NGAP_TargetToSource_TransparentContainer_t));
    ogs_asn_buffer_to_OCTET_STRING((void *)source_container, sizeof(source_container),
            ie->value.choice.TargetToSource_TransparentContainer);

    pkbuf = encode_and_decode(&pdu, &decoded);
    if (!pkbuf)
        return;
    ogs_pkbuf_free(pkbuf);
    ngap_handle_handover_request_ack(target, &decoded);
    ogs_ngap_free(&decoded);
}

/* TS 23.501 V19.9.0 clause 5.35A.3.4: “If a MBSR operates without PDU sessions, - For N2 Handover, the NG-RAN triggers the
 * N2 handover procedure for a dummy PDU session and includes the related dummy PDU session information in the Handover
 * Required message, as specified in TS 38.413 [34] towards the AMF of the MBSR (IAB-UE). The AMF checks the UE context it
 * stores for the MBSR (IAB-UE) and since it includes no PDU sessions, the AMF shall not forward the PDU Session information
 * it receives in the Handover Required message to any SMF. The AMF shall then perform the handover procedures as specified
 * in clause 4.9.1.3 of TS 23.502 [3] without involving any SMF and it includes in the Handover Request message towards the
 * target NG-RAN the PDU session information received in the Handover Required message with an indication to cause the
 * target NG-RAN to ignore the received PDU session information (No PDU Session Indication IE defined in TS 38.413 [34]).”
 * TS 38.413 V19.4.0 clause 8.4.1.2: “If the UE is a mobile IAB-MT and the PDU Session ID IE contained in the HANDOVER
 * REQUIRED message indicates no PDU session identity assigned as defined in TS 24.007 [58], the AMF shall, if supported,
 * consider the mobile IAB-MT has no PDU session, ignore the PDU Session Resource List IE, and behave as specified in
 * TS 23.501 [9].” */
static void test_dc7c423a6f06_n2_handover_of_an_mbsr_without_pdu_sessions(void)
{
    amf_gnb_t *source = add_gnb(0x100, 4101), *target = add_gnb(0x200, 4102);
    amf_ue_t *amf_ue;
    ran_ue_t *source_ue, *target_ue;
    ogs_ngap_message_t sent;
    NGAP_HandoverRequest_t *request;
    NGAP_HandoverRequestIEs_t *ie;
    bool dummy_item = false, mobile_iab_authorized = false, no_pdu_session = false, error_indication = false;
    int i;

    source->sctp.type = SOCK_STREAM;
    target->sctp.type = SOCK_STREAM;
    amf_ue = mbsr_without_pdu_sessions(source, 21);
    if (!amf_ue)
        return;
    source_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    CHECK(source_ue != NULL);
    if (!source_ue)
        return;

    receive_handover_required(source, source_ue, 0x200, OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED);

    /* the source NG-RAN node is not answered with an error: the target is asked */
    while (take_sent(source, &sent)) {
        if (sent.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
                sent.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_ErrorIndication)
            error_indication = true;
        ogs_ngap_free(&sent);
    }
    CHECK(!error_indication);

    CHECK(take_sent(target, &sent));
    if (sent.present != NGAP_NGAP_PDU_PR_initiatingMessage ||
            sent.choice.initiatingMessage->procedureCode != NGAP_ProcedureCode_id_HandoverResourceAllocation) {
        CHECK(!"a HANDOVER REQUEST is queued for the target NG-RAN node");
        ogs_ngap_free(&sent);
        return;
    }
    request = sent.choice.initiatingMessage->value.choice.HandoverRequest;
    for (i = 0; i < OGS_ASN_LIST_COUNT(request->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(request->protocolIEs, i);
        if (ie->id == NGAP_ProtocolIE_ID_id_PDUSessionResourceSetupListHOReq) {
            NGAP_PDUSessionResourceSetupItemHOReq_t *item = (NGAP_PDUSessionResourceSetupItemHOReq_t *)
                ie->value.choice.PDUSessionResourceSetupListHOReq->list.array[0];

            CHECK(ie->value.choice.PDUSessionResourceSetupListHOReq->list.count == 1);
            CHECK(item->pDUSessionID == OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED);
            CHECK(item->handoverRequestTransfer.size == sizeof(dummy_transfer));
            CHECK(memcmp(item->handoverRequestTransfer.buf, dummy_transfer, sizeof(dummy_transfer)) == 0);
            dummy_item = true;
        } else if (ie->id == NGAP_ProtocolIE_ID_id_MobileIAB_Authorized) {
            mobile_iab_authorized = true;
        } else if (ie->id == NGAP_ProtocolIE_ID_id_NoPDUSessionIndication) {
            no_pdu_session = true;
        }
    }
    CHECK(dummy_item);
    CHECK(mobile_iab_authorized);
    CHECK(no_pdu_session);
    ogs_ngap_free(&sent);

    /* the answer of the target NG-RAN node, whose PDU session list the AMF ignores: no SMF, the source is told at once */
    target_ue = ran_ue_find_by_id(source_ue->target_ue_id);
    CHECK(target_ue != NULL);
    if (!target_ue)
        return;
    receive_handover_request_ack(target, 77, target_ue->amf_ue_ngap_id, OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED);
    CHECK(take_sent(source, &sent));
    CHECK(sent.present == NGAP_NGAP_PDU_PR_successfulOutcome);
    CHECK(sent.present == NGAP_NGAP_PDU_PR_successfulOutcome &&
            sent.choice.successfulOutcome->procedureCode == NGAP_ProcedureCode_id_HandoverPreparation);
    ogs_ngap_free(&sent);
}

/* A HANDOVER NOTIFY of \p gnb: the UE is now in the target cell */
static void receive_handover_notify(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, uint64_t amf_ue_ngap_id)
{
    ogs_ngap_message_t pdu, decoded;
    NGAP_InitiatingMessage_t *initiating;
    NGAP_HandoverNotify_t *message;
    NGAP_HandoverNotifyIEs_t *ie;
    NGAP_UserLocationInformationNR_t *nr;
    ogs_nr_cgi_t cgi;
    ogs_5gs_tai_t tai;
    ogs_pkbuf_t *pkbuf;

    new_pdu(&pdu, NGAP_ProcedureCode_id_HandoverNotification, NGAP_InitiatingMessage__value_PR_HandoverNotify,
            &initiating);
    initiating->criticality = NGAP_Criticality_ignore;
    message = ogs_calloc(1, sizeof(*message));
    initiating->value.choice.HandoverNotify = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_HandoverNotify);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverNotifyIEs__value_PR_AMF_UE_NGAP_ID;
    ie->value.choice.AMF_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_AMF_UE_NGAP_ID_t));
    asn_uint642INTEGER(ie->value.choice.AMF_UE_NGAP_ID, amf_ue_ngap_id);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_HandoverNotifyIEs__value_PR_RAN_UE_NGAP_ID;
    ie->value.choice.RAN_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_RAN_UE_NGAP_ID_t));
    *ie->value.choice.RAN_UE_NGAP_ID = ran_ue_ngap_id;

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_UserLocationInformation;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_HandoverNotifyIEs__value_PR_UserLocationInformation;
    ie->value.choice.UserLocationInformation = ogs_calloc(1, sizeof(NGAP_UserLocationInformation_t));
    ie->value.choice.UserLocationInformation->present = NGAP_UserLocationInformation_PR_userLocationInformationNR;
    nr = ogs_calloc(1, sizeof(*nr));
    ie->value.choice.UserLocationInformation->choice.userLocationInformationNR = nr;
    nr->nR_CGI = ogs_calloc(1, sizeof(NGAP_NR_CGI_t));
    nr->tAI = ogs_calloc(1, sizeof(NGAP_TAI_t));
    memset(&cgi, 0, sizeof(cgi));
    ogs_plmn_id_build(&cgi.plmn_id, 999, 70, 2);
    cgi.cell_id = 0x5678;
    ogs_ngap_nr_cgi_to_ASN(&cgi, nr->nR_CGI);
    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&tai.plmn_id, 999, 70, 2);
    tai.tac.v = 1;
    ogs_ngap_5gs_tai_to_ASN(&tai, nr->tAI);

    pkbuf = encode_and_decode(&pdu, &decoded);
    if (!pkbuf)
        return;
    ogs_pkbuf_free(pkbuf);
    ngap_handle_handover_notification(gnb, &decoded);
    ogs_ngap_free(&decoded);
}

/* TS 23.501 V19.9.0 clause 5.35A.3.4: “The AMF shall then perform the handover procedures as specified in clause 4.9.1.3 of
 * TS 23.502 [3] without involving any SMF” */
static void test_dc7c423a6f06_n2_handover_notify_of_an_mbsr_without_pdu_sessions_is_not_a_partial_handover(void)
{
    amf_gnb_t *source = add_gnb(0x100, 4121), *target = add_gnb(0x200, 4122);
    amf_ue_t *amf_ue;
    ran_ue_t *source_ue, *target_ue;
    ogs_ngap_message_t sent;
    bool error_indication = false;

    source->sctp.type = SOCK_STREAM;
    target->sctp.type = SOCK_STREAM;
    amf_ue = mbsr_without_pdu_sessions(source, 31);
    if (!amf_ue)
        return;
    source_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    CHECK(source_ue != NULL);
    if (!source_ue)
        return;

    receive_handover_required(source, source_ue, 0x200, OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED);
    CHECK(take_sent(target, &sent));
    ogs_ngap_free(&sent);
    target_ue = ran_ue_find_by_id(source_ue->target_ue_id);
    CHECK(target_ue != NULL);
    if (!target_ue)
        return;
    receive_handover_request_ack(target, 88, target_ue->amf_ue_ngap_id, OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED);
    while (take_sent(source, &sent))
        ogs_ngap_free(&sent);

    /* the UE has arrived in the target cell: no SMF has a session to switch, and that is not a failure */
    receive_handover_notify(target, 88, target_ue->amf_ue_ngap_id);
    while (take_sent(source, &sent)) {
        if (sent.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
                sent.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_ErrorIndication)
            error_indication = true;
        ogs_ngap_free(&sent);
    }
    /* the handler ran to its end (the release of the source NG connection is delayed by a timer) */
    CHECK(source_ue->ue_ctx_rel_action == NGAP_UE_CTX_REL_NG_HANDOVER_COMPLETE);
    CHECK(!error_indication);
}

/* A PATH SWITCH REQUEST of \p gnb for the UE \p ran_ue, with one PDU session item */
static void receive_path_switch_request(amf_gnb_t *gnb, ran_ue_t *ran_ue, uint8_t psi)
{
    ogs_ngap_message_t pdu, decoded;
    NGAP_InitiatingMessage_t *initiating;
    NGAP_PathSwitchRequest_t *message;
    NGAP_PathSwitchRequestIEs_t *ie;
    NGAP_UserLocationInformationNR_t *nr;
    NGAP_UESecurityCapabilities_t *caps;
    NGAP_PDUSessionResourceToBeSwitchedDLItem_t *item;
    ogs_nr_cgi_t cgi;
    ogs_5gs_tai_t tai;
    ogs_pkbuf_t *pkbuf;

    new_pdu(&pdu, NGAP_ProcedureCode_id_PathSwitchRequest, NGAP_InitiatingMessage__value_PR_PathSwitchRequest,
            &initiating);
    message = ogs_calloc(1, sizeof(*message));
    initiating->value.choice.PathSwitchRequest = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_PathSwitchRequest);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_PathSwitchRequestIEs__value_PR_RAN_UE_NGAP_ID;
    ie->value.choice.RAN_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_RAN_UE_NGAP_ID_t));
    *ie->value.choice.RAN_UE_NGAP_ID = 5;

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_SourceAMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_PathSwitchRequestIEs__value_PR_AMF_UE_NGAP_ID;
    ie->value.choice.AMF_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_AMF_UE_NGAP_ID_t));
    asn_uint642INTEGER(ie->value.choice.AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_UserLocationInformation;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_PathSwitchRequestIEs__value_PR_UserLocationInformation;
    ie->value.choice.UserLocationInformation = ogs_calloc(1, sizeof(NGAP_UserLocationInformation_t));
    ie->value.choice.UserLocationInformation->present = NGAP_UserLocationInformation_PR_userLocationInformationNR;
    nr = ogs_calloc(1, sizeof(*nr));
    ie->value.choice.UserLocationInformation->choice.userLocationInformationNR = nr;
    nr->nR_CGI = ogs_calloc(1, sizeof(NGAP_NR_CGI_t));
    nr->tAI = ogs_calloc(1, sizeof(NGAP_TAI_t));
    memset(&cgi, 0, sizeof(cgi));
    ogs_plmn_id_build(&cgi.plmn_id, 999, 70, 2);
    cgi.cell_id = 0x2345;
    ogs_ngap_nr_cgi_to_ASN(&cgi, nr->nR_CGI);
    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&tai.plmn_id, 999, 70, 2);
    tai.tac.v = 1;
    ogs_ngap_5gs_tai_to_ASN(&tai, nr->tAI);
    /* the IAB-donor-CU that serves the MBSR gives the Additional ULI: the TAI 9 and the cell 0x999 of the IAB-MT */
    {
        NGAP_ProtocolExtensionContainer_14713P459_t *ext = ogs_calloc(1, sizeof(*ext));
        NGAP_UserLocationInformationNR_ExtIEs_t *ext_ie = ogs_calloc(1, sizeof(*ext_ie));
        NGAP_AdditionalULI_t *additional = ogs_calloc(1, sizeof(*additional));

        additional->nRCGI = ogs_calloc(1, sizeof(NGAP_NR_CGI_t));
        additional->tAI = ogs_calloc(1, sizeof(NGAP_TAI_t));
        cgi.cell_id = 0x999;
        ogs_ngap_nr_cgi_to_ASN(&cgi, additional->nRCGI);
        tai.tac.v = 9;
        ogs_ngap_5gs_tai_to_ASN(&tai, additional->tAI);
        ext_ie->id = NGAP_ProtocolIE_ID_id_AdditionalULI;
        ext_ie->criticality = NGAP_Criticality_ignore;
        ext_ie->extensionValue.present = NGAP_UserLocationInformationNR_ExtIEs__extensionValue_PR_AdditionalULI;
        ext_ie->extensionValue.choice.AdditionalULI = additional;
        ASN_SEQUENCE_ADD(&ext->list, ext_ie);
        nr->iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)ext;
    }

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_UESecurityCapabilities;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_PathSwitchRequestIEs__value_PR_UESecurityCapabilities;
    caps = ogs_calloc(1, sizeof(*caps));
    ie->value.choice.UESecurityCapabilities = caps;
    caps->nRencryptionAlgorithms.size = 2;
    caps->nRencryptionAlgorithms.buf = ogs_calloc(2, 1);
    caps->nRencryptionAlgorithms.buf[0] = (0xe0 & 0x7f) << 1;    /* what the registration of register_ue() stored */
    caps->nRintegrityProtectionAlgorithms.size = 2;
    caps->nRintegrityProtectionAlgorithms.buf = ogs_calloc(2, 1);
    caps->nRintegrityProtectionAlgorithms.buf[0] = (0x60 & 0x7f) << 1;
    caps->eUTRAencryptionAlgorithms.size = 2;
    caps->eUTRAencryptionAlgorithms.buf = ogs_calloc(2, 1);
    caps->eUTRAintegrityProtectionAlgorithms.size = 2;
    caps->eUTRAintegrityProtectionAlgorithms.buf = ogs_calloc(2, 1);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceToBeSwitchedDLList;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_PathSwitchRequestIEs__value_PR_PDUSessionResourceToBeSwitchedDLList;
    ie->value.choice.PDUSessionResourceToBeSwitchedDLList =
        ogs_calloc(1, sizeof(NGAP_PDUSessionResourceToBeSwitchedDLList_t));
    item = ogs_calloc(1, sizeof(*item));
    ASN_SEQUENCE_ADD(&ie->value.choice.PDUSessionResourceToBeSwitchedDLList->list, item);
    item->pDUSessionID = psi;
    ogs_asn_buffer_to_OCTET_STRING((void *)dummy_transfer, sizeof(dummy_transfer), &item->pathSwitchRequestTransfer);

    pkbuf = encode_and_decode(&pdu, &decoded);
    if (!pkbuf)
        return;
    ogs_pkbuf_free(pkbuf);
    ngap_handle_path_switch_request(gnb, &decoded);
    ogs_ngap_free(&decoded);
}

/* TS 23.501 V19.9.0 clause 5.35A.3.4: “For Xn Handover: the NG-RAN triggers the Xn handover procedure for a dummy PDU session
 * and includes the related dummy PDU session information in the Path Switch Request message, as specified in TS 38.413
 * [34]. The AMF checks the UE context it stores for the MBSR (IAB-UE) and since it includes no PDU sessions, the AMF shall
 * then perform the handover procedures as specified in clause 4.9.1.2 of TS 23.502 [3] without involving any SMF and it
 * includes in the Path Switch Acknowledge towards the target NG-RAN dummy PDU session information.” */
static void test_a731d44f5b9f_xn_handover_of_an_mbsr_without_pdu_sessions(void)
{
    amf_gnb_t *old_gnb = add_gnb(0x100, 4111), *new_gnb = add_gnb(0x300, 4112);
    amf_ue_t *amf_ue;
    ran_ue_t *ran_ue;
    ogs_ngap_message_t sent;
    NGAP_PathSwitchRequestAcknowledge_t *ack;
    NGAP_PathSwitchRequestAcknowledgeIEs_t *ie;
    bool dummy_item = false, error_indication = false;
    int i;

    old_gnb->sctp.type = SOCK_STREAM;
    new_gnb->sctp.type = SOCK_STREAM;
    amf_ue = mbsr_without_pdu_sessions(old_gnb, 31);
    if (!amf_ue)
        return;
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    CHECK(ran_ue != NULL);
    if (!ran_ue)
        return;

    receive_path_switch_request(new_gnb, ran_ue, OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED);

    /* the UE context has the location and the Additional ULI of the Path Switch Request (TS 23.501 V19.9.0 clause 5.35A.6:
     * “The AMF may consider the 'Additional ULI' when it determines UE location”) */
    CHECK(amf_ue->nr_cgi.cell_id == 0x2345);
    CHECK(amf_ue->additional_uli.present);
    CHECK(amf_ue->additional_uli.tai.tac.v == 9);
    CHECK(amf_ue->additional_uli.cgi.cell_id == 0x999);

    /* the new NG-RAN node is acknowledged, not answered with an error indication or a path switch failure */
    CHECK(take_sent(new_gnb, &sent));
    if (sent.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
            sent.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_ErrorIndication)
        error_indication = true;
    CHECK(!error_indication);
    CHECK(sent.present == NGAP_NGAP_PDU_PR_successfulOutcome);
    if (sent.present != NGAP_NGAP_PDU_PR_successfulOutcome ||
            sent.choice.successfulOutcome->procedureCode != NGAP_ProcedureCode_id_PathSwitchRequest) {
        ogs_ngap_free(&sent);
        return;
    }
    ack = sent.choice.successfulOutcome->value.choice.PathSwitchRequestAcknowledge;
    for (i = 0; i < OGS_ASN_LIST_COUNT(ack->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(ack->protocolIEs, i);
        if (ie->id == NGAP_ProtocolIE_ID_id_PDUSessionResourceSwitchedList) {
            NGAP_PDUSessionResourceSwitchedItem_t *item = (NGAP_PDUSessionResourceSwitchedItem_t *)
                ie->value.choice.PDUSessionResourceSwitchedList->list.array[0];

            CHECK(ie->value.choice.PDUSessionResourceSwitchedList->list.count == 1);
            CHECK(item->pDUSessionID == OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED);
            dummy_item = true;
        }
    }
    CHECK(dummy_item);
    ogs_ngap_free(&sent);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_dc7c423a6f06_n2_handover_of_an_mbsr_without_pdu_sessions();
    test_dc7c423a6f06_n2_handover_notify_of_an_mbsr_without_pdu_sessions_is_not_a_partial_handover();
    test_a731d44f5b9f_xn_handover_of_an_mbsr_without_pdu_sessions();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbsr-handover: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
