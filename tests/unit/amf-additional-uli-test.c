/*
 * Unit test of the Additional ULI that the NG-RAN node gives for a UE that is served by an MBSR: the AMF takes it from the
 * User Location Information of the N2 messages INITIAL UE MESSAGE and UPLINK NAS TRANSPORT (the PATH SWITCH REQUEST is
 * covered by amf-mbsr-handover), keeps it with the location of the UE, and drops it when a later message does not give it.
 * The configuration of the test sets amf.mbsr.additional_uli to false: the AMF keeps the Additional ULI whatever the
 * option says, which only decides whether the presence in an Area Of Interest considers it (amf-evts).
 *
 * The messages are encoded and decoded as the AMF receives them, and handed to the handlers of the NGAP state machine.
 *
 * Case of board 84 (card 526): 7094e3769d8e (the Additional ULI for the UE location), which is a "may".
 *
 * Self-contained (its own main): `meson test amf-additional-uli`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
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
    "  mbsr:\n"
    "    additional_uli: false\n"
    "  time:\n"
    "    t3512:\n"
    "      value: 540\n";

static int amf_context_setup(void)
{
    char dir[] = "/tmp/amf-additional-uli-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-additional-uli", "-c", path, NULL };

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

/* What the NG-RAN node gives in the User Location Information of a message */
typedef struct uli_s {
    uint32_t    tac;
    uint64_t    cell;
    bool        additional;         /* with the Additional ULI */
    uint32_t    additional_tac;
    uint64_t    additional_cell;
    bool        mobile_iab_mt;      /* the location of the MBSR is in the Mobile IAB-MT User Location Information instead */
    bool        wab;                /* with the Additional ULI of a UE served by a WAB-gNB, TAC 9 and cell 0x999, as well */
} uli_t;

/* An extension of the User Location Information (NR): the Mobile IAB-MT User Location Information (TS 38.413 V19.4.0 clause
 * 9.3.1.260) or the Additional ULI (clause 9.3.1.280), of the TAC \p tac and the cell \p cell */
static void add_location_extension(NGAP_ProtocolExtensionContainer_14713P459_t *ext, bool mobile_iab_mt, uint32_t tac,
        uint64_t cell)
{
    NGAP_UserLocationInformationNR_ExtIEs_t *ext_ie = ogs_calloc(1, sizeof(*ext_ie));
    NGAP_NR_CGI_t **cgi_asn;
    NGAP_TAI_t **tai_asn;
    ogs_nr_cgi_t cgi;
    ogs_5gs_tai_t tai;

    if (mobile_iab_mt) {
        NGAP_MobileIAB_MTUserLocationInformation_t *location = ogs_calloc(1, sizeof(*location));

        ext_ie->id = NGAP_ProtocolIE_ID_id_MobileIAB_MTUserLocationInformation;
        ext_ie->extensionValue.present = NGAP_UserLocationInformationNR_ExtIEs__extensionValue_PR_MobileIAB_MTUserLocationInformation;
        ext_ie->extensionValue.choice.MobileIAB_MTUserLocationInformation = location;
        cgi_asn = &location->nRCGI;
        tai_asn = &location->tAI;
    } else {
        NGAP_AdditionalULI_t *location = ogs_calloc(1, sizeof(*location));

        ext_ie->id = NGAP_ProtocolIE_ID_id_AdditionalULI;
        ext_ie->extensionValue.present = NGAP_UserLocationInformationNR_ExtIEs__extensionValue_PR_AdditionalULI;
        ext_ie->extensionValue.choice.AdditionalULI = location;
        cgi_asn = &location->nRCGI;
        tai_asn = &location->tAI;
    }
    ext_ie->criticality = NGAP_Criticality_ignore;
    *cgi_asn = ogs_calloc(1, sizeof(NGAP_NR_CGI_t));
    *tai_asn = ogs_calloc(1, sizeof(NGAP_TAI_t));
    memset(&cgi, 0, sizeof(cgi));
    ogs_plmn_id_build(&cgi.plmn_id, 999, 70, 2);
    cgi.cell_id = cell;
    ogs_ngap_nr_cgi_to_ASN(&cgi, *cgi_asn);
    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&tai.plmn_id, 999, 70, 2);
    tai.tac.v = tac;
    ogs_ngap_5gs_tai_to_ASN(&tai, *tai_asn);
    ASN_SEQUENCE_ADD(&ext->list, ext_ie);
}

/* The User Location Information IE value (NR) of \p uli, with or without the Additional ULI extension */
static NGAP_UserLocationInformation_t *build_uli(const uli_t *uli)
{
    NGAP_UserLocationInformation_t *info = ogs_calloc(1, sizeof(*info));
    NGAP_UserLocationInformationNR_t *nr = ogs_calloc(1, sizeof(*nr));
    ogs_nr_cgi_t cgi;
    ogs_5gs_tai_t tai;

    info->present = NGAP_UserLocationInformation_PR_userLocationInformationNR;
    info->choice.userLocationInformationNR = nr;
    nr->nR_CGI = ogs_calloc(1, sizeof(NGAP_NR_CGI_t));
    nr->tAI = ogs_calloc(1, sizeof(NGAP_TAI_t));
    memset(&cgi, 0, sizeof(cgi));
    ogs_plmn_id_build(&cgi.plmn_id, 999, 70, 2);
    cgi.cell_id = uli->cell;
    ogs_ngap_nr_cgi_to_ASN(&cgi, nr->nR_CGI);
    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&tai.plmn_id, 999, 70, 2);
    tai.tac.v = uli->tac;
    ogs_ngap_5gs_tai_to_ASN(&tai, nr->tAI);

    if (uli->additional || uli->wab) {
        NGAP_ProtocolExtensionContainer_14713P459_t *ext = ogs_calloc(1, sizeof(*ext));

        /* the one of the WAB-gNB comes first, to show that the other is taken before it, and not the first one */
        if (uli->wab)
            add_location_extension(ext, false, 9, 0x999);
        if (uli->additional)
            add_location_extension(ext, uli->mobile_iab_mt, uli->additional_tac, uli->additional_cell);
        nr->iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)ext;
    }
    return info;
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

/* The NAS PDU of both messages: the header of a plain REGISTRATION REQUEST, queued for the 5GMM state machine and not run */
static const uint8_t nas_pdu[] = { 0x7e, 0x00, 0x41, 0x79, 0x00, 0x00 };

static void receive_initial_ue_message(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, const uli_t *uli)
{
    ogs_ngap_message_t pdu, decoded;
    NGAP_InitiatingMessage_t *initiating;
    NGAP_InitialUEMessage_t *message;
    NGAP_InitialUEMessage_IEs_t *ie;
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
    ie->value.choice.UserLocationInformation = build_uli(uli);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RRCEstablishmentCause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_InitialUEMessage_IEs__value_PR_RRCEstablishmentCause;
    ie->value.choice.RRCEstablishmentCause = ogs_calloc(1, sizeof(NGAP_RRCEstablishmentCause_t));
    *ie->value.choice.RRCEstablishmentCause = NGAP_RRCEstablishmentCause_mo_Signalling;

    pkbuf = encode_and_decode(&pdu, &decoded);
    if (!pkbuf)
        return;
    ogs_pkbuf_free(pkbuf);
    ngap_handle_initial_ue_message(gnb, &decoded);
    ogs_ngap_free(&decoded);
}

static void receive_uplink_nas_transport(amf_gnb_t *gnb, ran_ue_t *ran_ue, const uli_t *uli)
{
    ogs_ngap_message_t pdu, decoded;
    NGAP_InitiatingMessage_t *initiating;
    NGAP_UplinkNASTransport_t *message;
    NGAP_UplinkNASTransport_IEs_t *ie;
    ogs_pkbuf_t *pkbuf;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = ogs_calloc(1, sizeof(NGAP_InitiatingMessage_t));
    initiating = pdu.choice.initiatingMessage;
    initiating->procedureCode = NGAP_ProcedureCode_id_UplinkNASTransport;
    initiating->criticality = NGAP_Criticality_ignore;
    initiating->value.present = NGAP_InitiatingMessage__value_PR_UplinkNASTransport;
    message = ogs_calloc(1, sizeof(*message));
    initiating->value.choice.UplinkNASTransport = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_UplinkNASTransport);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_UplinkNASTransport_IEs__value_PR_AMF_UE_NGAP_ID;
    ie->value.choice.AMF_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_AMF_UE_NGAP_ID_t));
    asn_uint642INTEGER(ie->value.choice.AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_UplinkNASTransport_IEs__value_PR_RAN_UE_NGAP_ID;
    ie->value.choice.RAN_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_RAN_UE_NGAP_ID_t));
    *ie->value.choice.RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_NAS_PDU;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_UplinkNASTransport_IEs__value_PR_NAS_PDU;
    ie->value.choice.NAS_PDU = ogs_calloc(1, sizeof(NGAP_NAS_PDU_t));
    ogs_asn_buffer_to_OCTET_STRING((void *)nas_pdu, sizeof(nas_pdu), ie->value.choice.NAS_PDU);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_UserLocationInformation;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_UplinkNASTransport_IEs__value_PR_UserLocationInformation;
    ie->value.choice.UserLocationInformation = build_uli(uli);

    pkbuf = encode_and_decode(&pdu, &decoded);
    if (!pkbuf)
        return;
    ogs_pkbuf_free(pkbuf);
    ngap_handle_uplink_nas_transport(gnb, &decoded);
    ogs_ngap_free(&decoded);
}

static bool additional_is(const amf_additional_uli_t *a, uint32_t tac, uint64_t cell)
{
    ogs_plmn_id_t plmn;

    ogs_plmn_id_build(&plmn, 999, 70, 2);
    return a->present && a->tai.tac.v == tac && a->cgi.cell_id == cell &&
        !memcmp(&a->tai.plmn_id, &plmn, sizeof(plmn)) && !memcmp(&a->cgi.plmn_id, &plmn, sizeof(plmn));
}

/*
 * TS 23.501 V19.9.0 clause 5.35A.6: “After the MBSR is authorized as defined in 5.35A.4, when a UE is served by a cell of this
 * MBSR, the IAB-donor-CU may provide 'Additional ULI' in addition to User Location Information, in N2 messages.”
 *
 * TS 23.501 V19.9.0 clause 5.35A.6: “The AMF may consider the 'Additional ULI' when it determines UE location and manages
 * the UE location related functions (e.g. Mobility Restrictions).”
 *
 * TS 23.502 V19.10.0 clause 4.2.7.4: “when a UE is being served by an MBSR, for any N2 messages sent by NG-RAN to AMF, if the
 * User Location Information is included, the N2 parameters shall also include the additional ULI of this MBSR.”
 *
 * The Additional ULI of the Initial UE Message is kept with the NG connection of the UE until the registration copies it
 * to the UE context.
 */
static void test_7094e3769d8e_the_additional_uli_of_the_initial_ue_message_is_kept(void)
{
    amf_gnb_t *gnb = add_gnb(0x100, 4121);
    ran_ue_t *ran_ue;
    uli_t with = { .tac = 1, .cell = 0x1234, .additional = true, .additional_tac = 7, .additional_cell = 0x777 };
    uli_t without = { .tac = 1, .cell = 0x1235 };

    receive_initial_ue_message(gnb, 1, &with);
    ran_ue = ran_ue_find_by_ran_ue_ngap_id(gnb, 1);
    CHECK(ran_ue != NULL);
    if (ran_ue) {
        CHECK(ran_ue->saved.nr_tai.tac.v == 1);
        CHECK(ran_ue->saved.nr_cgi.cell_id == 0x1234);
        CHECK(additional_is(&ran_ue->saved.additional_uli, 7, 0x777));
    }

    /* a message without it gives none */
    receive_initial_ue_message(gnb, 2, &without);
    ran_ue = ran_ue_find_by_ran_ue_ngap_id(gnb, 2);
    CHECK(ran_ue != NULL);
    if (ran_ue) {
        CHECK(ran_ue->saved.nr_cgi.cell_id == 0x1235);
        CHECK(!ran_ue->saved.additional_uli.present);
    }
}

/*
 * The Additional ULI of the Uplink NAS Transport is the one of the UE context: the AMF keeps it as it keeps the TAI and the
 * cell, replaces it with the next one, and does not carry it over to a message that does not give it. A message without
 * the Additional ULI is the one of a UE that an MBSR no longer serves.
 *
 * TS 23.502 V19.10.0 clause 4.2.7.4: “when a UE is being served by an MBSR, for any N2 messages sent by NG-RAN to AMF, if the
 * User Location Information is included, the N2 parameters shall also include the additional ULI of this MBSR.”
 */
static void test_7094e3769d8e_the_additional_uli_of_the_uplink_nas_transport_is_the_one_of_the_ue(void)
{
    amf_gnb_t *gnb = add_gnb(0x200, 4122);
    ran_ue_t *ran_ue = ran_ue_add(gnb, 11);
    amf_ue_t *amf_ue;
    uli_t with = { .tac = 1, .cell = 0x2001, .additional = true, .additional_tac = 7, .additional_cell = 0x777 };
    uli_t other = { .tac = 1, .cell = 0x2002, .additional = true, .additional_tac = 8, .additional_cell = 0x888 };
    uli_t without = { .tac = 1, .cell = 0x2003 };

    ogs_assert(ran_ue);
    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    CHECK(!amf_ue->additional_uli.present);

    receive_uplink_nas_transport(gnb, ran_ue, &with);
    CHECK(amf_ue->nr_cgi.cell_id == 0x2001);
    CHECK(additional_is(&amf_ue->additional_uli, 7, 0x777));

    receive_uplink_nas_transport(gnb, ran_ue, &other);
    CHECK(amf_ue->nr_cgi.cell_id == 0x2002);
    CHECK(additional_is(&amf_ue->additional_uli, 8, 0x888));

    receive_uplink_nas_transport(gnb, ran_ue, &without);
    CHECK(amf_ue->nr_cgi.cell_id == 0x2003);
    CHECK(!amf_ue->additional_uli.present);
}

/*
 * The Mobile IAB-MT User Location Information and the Additional ULI of the NG-RAN node are two IEs:
 *
 * - TS 38.413 V19.4.0 clause 9.3.1.16: “Indicates the user location information of a mobile IAB-MT, which is co-located with the mobile IAB-DU which serves the UE.”
 *
 * - TS 38.413 V19.4.0 clause 9.3.1.16: “Indicates the Additional User Location Information for a UE served by a WAB-gNB.”
 *
 * The location of the MBSR that serves the UE is the one of the Mobile IAB-MT User Location Information: the AMF takes it
 * as the additional location of the UE, in the Initial UE Message and in the Uplink NAS Transport, and it takes it before
 * the Additional ULI if the NG-RAN node gives both.
 */
static void test_the_location_of_the_mbsr_is_the_mobile_iab_mt_user_location_information(void)
{
    amf_gnb_t *gnb = add_gnb(0x300, 4123);
    ran_ue_t *ran_ue = NULL;
    amf_ue_t *amf_ue;
    uli_t mbsr = { .tac = 1, .cell = 0x3001, .additional = true, .additional_tac = 7, .additional_cell = 0x777,
        .mobile_iab_mt = true };
    uli_t both = { .tac = 1, .cell = 0x3002, .additional = true, .additional_tac = 8, .additional_cell = 0x888,
        .mobile_iab_mt = true, .wab = true };

    receive_initial_ue_message(gnb, 21, &mbsr);
    ran_ue = ran_ue_find_by_ran_ue_ngap_id(gnb, 21);
    CHECK(ran_ue != NULL);
    if (ran_ue)
        CHECK(additional_is(&ran_ue->saved.additional_uli, 7, 0x777));

    receive_initial_ue_message(gnb, 22, &both);
    ran_ue = ran_ue_find_by_ran_ue_ngap_id(gnb, 22);
    CHECK(ran_ue != NULL);
    if (ran_ue)
        CHECK(additional_is(&ran_ue->saved.additional_uli, 8, 0x888));

    ran_ue = ran_ue_add(gnb, 23);
    ogs_assert(ran_ue);
    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    receive_uplink_nas_transport(gnb, ran_ue, &mbsr);
    CHECK(amf_ue->nr_cgi.cell_id == 0x3001);
    CHECK(additional_is(&amf_ue->additional_uli, 7, 0x777));
    receive_uplink_nas_transport(gnb, ran_ue, &both);
    CHECK(additional_is(&amf_ue->additional_uli, 8, 0x888));
}

/* The option is read: this configuration sets it to false, and the Additional ULI is kept all the same */
static void test_7094e3769d8e_the_option_is_read_from_the_configuration(void)
{
    CHECK(!amf_self()->mbsr.additional_uli);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_7094e3769d8e_the_option_is_read_from_the_configuration();
    test_7094e3769d8e_the_additional_uli_of_the_initial_ue_message_is_kept();
    test_7094e3769d8e_the_additional_uli_of_the_uplink_nas_transport_is_the_one_of_the_ue();
    test_the_location_of_the_mbsr_is_the_mobile_iab_mt_user_location_information();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-additional-uli: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
