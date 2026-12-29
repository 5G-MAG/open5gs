/*
 * Unit test of the information of the NG-RAN node about the authorization of an MBSR (mobile base station relay, a mobile
 * IAB-MT) when the AMF tells the MBSR of a change of it with a CONFIGURATION UPDATE COMMAND.
 *
 * Cases of board 84 (card 375): bbda9a70cd0f (the update of the MBSR authorization information; may), with 83ff2b0f5fad
 * (the UE Configuration Update Command carries the MBSR authorization information; may).
 * Cases of board 84 (card 368): 746a1d429dd8 (the context of the UE in the NG-RAN node carries the authorization of the
 * mobile IAB-node; shall).
 * Case of board 84 (card 508): d8397ffe154d (the release indication of the Nsmf_PDUSession Update, with the cause of an MBSR that
 * is not authorized and remains registered).
 * The NGAP messages are read from what the AMF queued for the NG-RAN node, or from what the builders of the AMF return.
 *
 * Self-contained (its own main): `meson test amf-mbsr-ran-update`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "gmm-build.h"
#include "gmm-handler.h"
#include "ngap-handler.h"
#include "ngap-build.h"
#include "nas-path.h"
#include "sbi-path.h"
#include "nsmf-build.h"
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
    char dir[] = "/tmp/amf-mbsr-ran-update-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbsr-ran-update", "-c", path, NULL };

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


/* The Mobile IAB Authorized IE of the DOWNLINK NAS TRANSPORT messages that the AMF queued for \p gnb, in their order: -1 for a
 * message without it, else the value of the IE; the queue is emptied */
static int dl_nas_transports(amf_gnb_t *gnb, int *values, int max)
{
    ogs_pkbuf_t *pkbuf, *next;
    int count = 0;

    ogs_list_for_each_safe(&gnb->sctp.write_queue, next, pkbuf) {
        ogs_ngap_message_t decoded;

        ogs_list_remove(&gnb->sctp.write_queue, pkbuf);
        memset(&decoded, 0, sizeof(decoded));
        if (ogs_ngap_decode(&decoded, pkbuf) == OGS_OK &&
                decoded.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
                decoded.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_DownlinkNASTransport) {
            NGAP_DownlinkNASTransport_t *message =
                decoded.choice.initiatingMessage->value.choice.DownlinkNASTransport;
            int value = -1, i;

            for (i = 0; i < OGS_ASN_LIST_COUNT(message->protocolIEs); i++) {
                NGAP_DownlinkNASTransport_IEs_t *ie = OGS_ASN_LIST_GET(message->protocolIEs, i);

                if (ie->id == NGAP_ProtocolIE_ID_id_MobileIAB_Authorized) {
                    CHECK(ie->value.present == NGAP_DownlinkNASTransport_IEs__value_PR_MobileIAB_Authorized);
                    value = *ie->value.choice.MobileIAB_Authorized;
                    CHECK(ie->criticality == NGAP_Criticality_ignore);
                }
            }
            if (count < max)
                values[count] = value;
            count++;
        }
        ogs_ngap_free(&decoded);
        ogs_pkbuf_free(pkbuf);
    }
    return count;
}

static void set_subscription(amf_ue_t *amf_ue, bool allowed)
{
    OpenAPI_mbsr_operation_allowed_t data;

    memset(&data, 0, sizeof(data));
    data.is_mbsr_operation_allowed_ind = true;
    data.mbsr_operation_allowed_ind = allowed;
    amf_ue_set_mbsr_operation_allowed(amf_ue, &data);
}

/* TS 23.501 V19.9.0 clause 5.35A.4: “If the authorization state changes from authorized to not authorized and AMF uses the UE Configuration Updated procedure to update the MBSR, the AMF updates the NG-RAN with the new authorization indication (not authorized) by including this information in the DOWNLINK NAS TRANSPORT message.”
 * TS 38.413 V19.4.0 clause 8.6.2.2: “If the Mobile IAB Authorized IE is included in the DOWNLINK NAS TRANSPORT message, the NG-RAN node shall, if supported, store the received Mobile IAB Authorization status in the UE context.” */
static void test_bbda9a70cd0f_83ff2b0f5fad_the_ng_ran_node_is_told_of_the_change_with_the_configuration_update_command(void)
{
    amf_gnb_t *gnb = add_gnb(0x100, 4301);
    amf_ue_t *mbsr, *plain;
    int values[4];

    gnb->sctp.type = SOCK_STREAM;

    /* an MBSR that was told it is authorized, and the subscription now withdraws it */
    mbsr = register_ue(gnb, 51, true, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, NULL);
    CHECK(mbsr != NULL);
    if (mbsr) {
        mbsr->sm.state = (ogs_fsm_handler_t)gmm_state_registered;
        set_subscription(mbsr, true);
        mbsr->mbsr.indicated = AMF_MBSR_AUTHORIZED;
        dl_nas_transports(gnb, values, 4);

        set_subscription(mbsr, false);
        CHECK(gmm_update_mbsr_authorization(mbsr) == OGS_OK);
        CHECK(mbsr->mbsr.indicated == AMF_MBSR_NOT_AUTHORIZED);
        /* one message, the CONFIGURATION UPDATE COMMAND, with the new status for the NG-RAN node */
        CHECK(dl_nas_transports(gnb, values, 4) == 1);
        CHECK(values[0] == NGAP_MobileIAB_Authorized_not_authorized);

        /* and when it becomes allowed to operate as an MBSR */
        set_subscription(mbsr, true);
        CHECK(gmm_update_mbsr_authorization(mbsr) == OGS_OK);
        CHECK(dl_nas_transports(gnb, values, 4) == 1);
        CHECK(values[0] == NGAP_MobileIAB_Authorized_authorized);

        /* no change, no message */
        CHECK(gmm_update_mbsr_authorization(mbsr) == OGS_OK);
        CHECK(dl_nas_transports(gnb, values, 4) == 0);

        /* a later message of the NAS to the same UE does not carry the status again */
        CHECK(!mbsr->mbsr.tell_ran);
    }

    /* a UE that is no MBSR is not told anything, and its DOWNLINK NAS TRANSPORT messages carry no such IE */
    plain = register_ue(gnb, 52, false, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, NULL);
    CHECK(plain != NULL);
    if (plain) {
        plain->sm.state = (ogs_fsm_handler_t)gmm_state_registered;
        CHECK(gmm_update_mbsr_authorization(plain) == OGS_OK);
        CHECK(dl_nas_transports(gnb, values, 4) == 0);
    }
}

/* The Mobile IAB Authorized IE of an INITIAL CONTEXT SETUP REQUEST or a UE CONTEXT MODIFICATION REQUEST as the NG-RAN node
 * decodes it: -1 for a message without it, -2 for one that is not that message, else the value of the IE. The buffer is
 * freed. */
static int mobile_iab_authorized_of(ogs_pkbuf_t *pkbuf, long procedure_code)
{
    ogs_ngap_message_t decoded;
    int value = -1, i;

    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return -2;
    memset(&decoded, 0, sizeof(decoded));
    if (ogs_ngap_decode(&decoded, pkbuf) != OGS_OK || decoded.present != NGAP_NGAP_PDU_PR_initiatingMessage ||
            decoded.choice.initiatingMessage->procedureCode != procedure_code) {
        ogs_pkbuf_free(pkbuf);
        ogs_ngap_free(&decoded);
        return -2;
    }

    if (procedure_code == NGAP_ProcedureCode_id_InitialContextSetup) {
        NGAP_InitialContextSetupRequest_t *message = decoded.choice.initiatingMessage->value.choice.InitialContextSetupRequest;

        for (i = 0; i < OGS_ASN_LIST_COUNT(message->protocolIEs); i++) {
            NGAP_InitialContextSetupRequestIEs_t *ie = OGS_ASN_LIST_GET(message->protocolIEs, i);

            if (ie->id == NGAP_ProtocolIE_ID_id_MobileIAB_Authorized) {
                CHECK(ie->value.present == NGAP_InitialContextSetupRequestIEs__value_PR_MobileIAB_Authorized);
                CHECK(ie->criticality == NGAP_Criticality_ignore);
                value = *ie->value.choice.MobileIAB_Authorized;
            }
        }
    } else {
        NGAP_UEContextModificationRequest_t *message =
            decoded.choice.initiatingMessage->value.choice.UEContextModificationRequest;

        for (i = 0; i < OGS_ASN_LIST_COUNT(message->protocolIEs); i++) {
            NGAP_UEContextModificationRequestIEs_t *ie = OGS_ASN_LIST_GET(message->protocolIEs, i);

            if (ie->id == NGAP_ProtocolIE_ID_id_MobileIAB_Authorized) {
                CHECK(ie->value.present == NGAP_UEContextModificationRequestIEs__value_PR_MobileIAB_Authorized);
                CHECK(ie->criticality == NGAP_Criticality_ignore);
                value = *ie->value.choice.MobileIAB_Authorized;
            }
        }
    }
    ogs_pkbuf_free(pkbuf);
    ogs_ngap_free(&decoded);
    return value;
}

/* What the three builders of the AMF that set up or modify the context of the UE in the NG-RAN node carry as Mobile IAB
 * Authorized IE for \p amf_ue: the one of the INITIAL CONTEXT SETUP REQUEST without a PDU session, the one with a PDU
 * session, and the UE CONTEXT MODIFICATION REQUEST */
static void context_messages(amf_ue_t *amf_ue, int *ue_ics, int *sess_ics, int *ue_mod)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    amf_sess_t *sess;

    ogs_assert(ran_ue);
    if (!amf_ue->guami)
        amf_ue->guami = &amf_self()->served_guami[0];
    sess = amf_sess_find_by_psi(amf_ue, 5);
    if (!sess) {
        sess = amf_sess_add(amf_ue, 5);
        sess->s_nssai.sst = 1;
        sess->s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    }

    *ue_ics = mobile_iab_authorized_of(ngap_ue_build_initial_context_setup_request(amf_ue, NULL),
            NGAP_ProcedureCode_id_InitialContextSetup);
    *sess_ics = mobile_iab_authorized_of(ngap_sess_build_initial_context_setup_request(ran_ue, sess, NULL, NULL),
            NGAP_ProcedureCode_id_InitialContextSetup);
    *ue_mod = mobile_iab_authorized_of(ngap_build_ue_context_modification_request(amf_ue),
            NGAP_ProcedureCode_id_UEContextModification);
}

/* TS 23.502 V19.10.0 clause 4.2.2.2.2: “The AMF shall trigger the setup of the UE context in NG-RAN, or modification of the UE context in NG-RAN if the initial setup is at step 9c, including an indication that the IAB-node is authorized or MBSR is authorized.”
 * TS 38.413 V19.4.0 clause 8.3.1.2: “if supported, store the received Mobile IAB Authorization information in the UE context, and use it accordingly for the mobile IAB-MT;”
 * TS 38.413 V19.4.0 clause 8.3.4.2: “if supported, store the received Mobile IAB Authorization information in the UE context.” */
static void test_746a1d429dd8_the_context_of_an_mbsr_in_the_ng_ran_node_carries_its_authorization(void)
{
    amf_gnb_t *gnb = add_gnb(0x101, 4302);
    amf_ue_t *mbsr, *plain;
    int ue_ics, sess_ics, ue_mod;

    gnb->sctp.type = SOCK_STREAM;

    /* an MBSR the subscription of which allows to operate as one: all three messages say authorized */
    mbsr = register_ue(gnb, 61, true, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, NULL);
    CHECK(mbsr != NULL);
    if (mbsr) {
        set_subscription(mbsr, true);
        context_messages(mbsr, &ue_ics, &sess_ics, &ue_mod);
        CHECK(ue_ics == NGAP_MobileIAB_Authorized_authorized);
        CHECK(sess_ics == NGAP_MobileIAB_Authorized_authorized);
        CHECK(ue_mod == NGAP_MobileIAB_Authorized_authorized);

        /* and when the subscription does not (the AMF of the MBSR gives the NG-RAN node the new state) */
        set_subscription(mbsr, false);
        context_messages(mbsr, &ue_ics, &sess_ics, &ue_mod);
        CHECK(ue_ics == NGAP_MobileIAB_Authorized_not_authorized);
        CHECK(sess_ics == NGAP_MobileIAB_Authorized_not_authorized);
        CHECK(ue_mod == NGAP_MobileIAB_Authorized_not_authorized);
    }

    /* a UE that is no mobile IAB-node: no such IE */
    plain = register_ue(gnb, 62, false, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, NULL);
    CHECK(plain != NULL);
    if (plain) {
        set_subscription(plain, true);
        context_messages(plain, &ue_ics, &sess_ics, &ue_mod);
        CHECK(ue_ics == -1);
        CHECK(sess_ics == -1);
        CHECK(ue_mod == -1);
    }
}

/* What the AMF asks of the SMFs while the wrap records it: the releases (the requests with the release indication) */
static struct {
    int count;
    int cause;
    int state;
    int psi[4];
} released;

int __wrap_amf_sess_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(amf_sess_t *sess, void *data), ran_ue_t *ran_ue, amf_sess_t *sess, int state, void *data);
int __wrap_amf_sess_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(amf_sess_t *sess, void *data), ran_ue_t *ran_ue, amf_sess_t *sess, int state, void *data)
{
    const amf_nsmf_pdusession_sm_context_param_t *param = data;

    (void)service_name;
    (void)discovery_option;
    (void)build;
    (void)ran_ue;
    if (param && param->release) {
        if (released.count < 4)
            released.psi[released.count] = sess->psi;
        released.count++;
        released.cause = param->cause;
        released.state = state;
    }
    return OGS_OK;
}

/* A PDU session of \p amf_ue to the DNN \p dnn that an SMF holds the context of */
static amf_sess_t *add_session(amf_ue_t *amf_ue, uint8_t psi, const char *dnn)
{
    amf_sess_t *sess = amf_sess_add(amf_ue, psi);

    ogs_assert(sess);
    sess->dnn = ogs_strdup(dnn);
    sess->sm_context_ref = ogs_strdup("http://smf.test/nsmf-pdusession/v1/sm-contexts/1");
    return sess;
}

/* TS 23.501 V19.9.0 clause 5.35A.4: “If a PDU session is used to provide OAM access for MBSR when it is not authorized but remains registered, the AMF of the MBSR (IAB-UE) may notify the SMF serving the PDU session for O&M access to trigger the release of the PDU Session.”
 * TS 29.502 V19.8.0 clause 6.1.6.2.4: “This IE shall be used to indicate a network initiated PDU session release is requested.”
 * Assumption: the PDU sessions of the DNN amf.mbsr.oam_dnn give the OAM access (no document says how the AMF knows). */
static void test_d8397ffe154d_the_oam_access_of_an_mbsr_that_is_not_authorized_is_released(void)
{
    amf_gnb_t *gnb = add_gnb(0x102, 4303);
    amf_ue_t *mbsr, *plain;
    int values[4];

    gnb->sctp.type = SOCK_STREAM;

    /* an MBSR with two PDU sessions, one to the DNN of the OAM access */
    mbsr = register_ue(gnb, 71, true, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, NULL);
    CHECK(mbsr != NULL);
    if (!mbsr)
        return;
    mbsr->sm.state = (ogs_fsm_handler_t)gmm_state_registered;
    add_session(mbsr, 5, "internet");
    add_session(mbsr, 6, "OAM");
    add_session(mbsr, 7, "");
    set_subscription(mbsr, true);
    mbsr->mbsr.indicated = AMF_MBSR_AUTHORIZED;
    dl_nas_transports(gnb, values, 4);

    /* no DNN configured for the OAM access: nothing is released */
    memset(&released, 0, sizeof(released));
    set_subscription(mbsr, false);
    CHECK(gmm_update_mbsr_authorization(mbsr) == OGS_OK);
    CHECK(mbsr->mbsr.indicated == AMF_MBSR_NOT_AUTHORIZED);
    CHECK(released.count == 0);

    /* the DNN configured: the PDU session of the OAM access is released with the cause, the other is kept */
    ogs_cpystrn(amf_self()->mbsr.oam_dnn, "oam", sizeof(amf_self()->mbsr.oam_dnn));
    set_subscription(mbsr, true);
    CHECK(gmm_update_mbsr_authorization(mbsr) == OGS_OK);
    CHECK(released.count == 0);          /* authorized again: no release */
    memset(&released, 0, sizeof(released));
    set_subscription(mbsr, false);
    CHECK(gmm_update_mbsr_authorization(mbsr) == OGS_OK);
    CHECK(mbsr->mbsr.indicated == AMF_MBSR_NOT_AUTHORIZED);
    CHECK(released.count == 1 && released.psi[0] == 6);
    CHECK(released.cause == OpenAPI_cause_REL_DUE_TO_MBSR_NOT_AUTHORIZED);
    CHECK(released.state == AMF_UPDATE_SM_CONTEXT_AMF_REQUESTED_RELEASE);

    /* no change, no release again */
    memset(&released, 0, sizeof(released));
    CHECK(gmm_update_mbsr_authorization(mbsr) == OGS_OK);
    CHECK(released.count == 0);

    /* a session the SMF holds no context of is not released */
    set_subscription(mbsr, true);
    CHECK(gmm_update_mbsr_authorization(mbsr) == OGS_OK);
    ogs_free(amf_sess_find_by_psi(mbsr, 6)->sm_context_ref);
    amf_sess_find_by_psi(mbsr, 6)->sm_context_ref = NULL;
    memset(&released, 0, sizeof(released));
    set_subscription(mbsr, false);
    CHECK(gmm_update_mbsr_authorization(mbsr) == OGS_OK);
    CHECK(released.count == 0);

    /* a UE that is no MBSR is not told, and its PDU sessions are not released */
    plain = register_ue(gnb, 72, false, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, NULL);
    CHECK(plain != NULL);
    if (plain) {
        plain->sm.state = (ogs_fsm_handler_t)gmm_state_registered;
        add_session(plain, 5, "oam");
        memset(&released, 0, sizeof(released));
        CHECK(gmm_update_mbsr_authorization(plain) == OGS_OK);
        CHECK(released.count == 0);
    }

    /* the MBSR that is told by the deregistration, after the time that the NG-RAN node has: it remains registered meanwhile, and the
     * PDU session of the OAM access is released at once */
    amf_self()->mbsr.update = AMF_MBSR_UPDATE_BY_DEREGISTRATION;
    mbsr = register_ue(gnb, 73, true, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, NULL);
    CHECK(mbsr != NULL);
    if (mbsr) {
        mbsr->sm.state = (ogs_fsm_handler_t)gmm_state_registered;
        add_session(mbsr, 5, "internet");
        add_session(mbsr, 6, "oam");
        set_subscription(mbsr, true);
        mbsr->mbsr.indicated = AMF_MBSR_AUTHORIZED;
        memset(&released, 0, sizeof(released));
        set_subscription(mbsr, false);
        CHECK(gmm_update_mbsr_authorization(mbsr) == OGS_OK);
        CHECK(mbsr->mbsr.deregistering);
        CHECK(released.count == 1 && released.psi[0] == 6);
        CHECK(released.cause == OpenAPI_cause_REL_DUE_TO_MBSR_NOT_AUTHORIZED);
    }
    amf_self()->mbsr.update = AMF_MBSR_UPDATE_BY_CONFIGURATION_UPDATE;

    amf_self()->mbsr.oam_dnn[0] = '\0';
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_bbda9a70cd0f_83ff2b0f5fad_the_ng_ran_node_is_told_of_the_change_with_the_configuration_update_command();
    test_746a1d429dd8_the_context_of_an_mbsr_in_the_ng_ran_node_carries_its_authorization();
    test_d8397ffe154d_the_oam_access_of_an_mbsr_that_is_not_authorized_is_released();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbsr-ran-update: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
