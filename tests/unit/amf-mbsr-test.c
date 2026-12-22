/*
 * Unit tests of the MBSR (mobile base station relay, a mobile IAB node) authorization of the AMF at registration: the
 * Mobile IAB Node Indication of the INITIAL UE MESSAGE, the mbsrOperationAllowed of the Access and Mobility Subscription
 * data, and the Feature authorization indication of the REGISTRATION ACCEPT.
 *
 * Cases of board 84 (card 375): 259601cd2530 and cadb3c2b08f1 (initial registration, authorized and not authorized),
 * d3852e8d67f8 and 62322189676f (mobility and periodic registration update, authorized and not authorized); all shall.
 * Cases of card 526: 499aa72e5b8f and e740ffd56e5e (the CONFIGURATION UPDATE COMMAND when the authorization changes), shall.
 * The location and time information of mbsrOperationAllowed is not evaluated: how an Area Code is interpreted into
 * TAIs is open, so the operation stays "not authorized" while such a restriction is present.
 *
 * Self-contained (its own main): `meson test amf-mbsr`.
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
    char dir[] = "/tmp/amf-mbsr-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbsr", "-c", path, NULL };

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
    gnb->gnb_id = gnb_id;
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

/* The Feature authorization indication of the REGISTRATION ACCEPT that the AMF builds for \p amf_ue: -1 without the IE,
 * else its MBSRAI field */
static int registration_accept_mbsrai(amf_ue_t *amf_ue)
{
    ogs_nas_5gs_message_t decoded;
    ogs_pkbuf_t *pkbuf = gmm_build_registration_accept(amf_ue);
    int mbsrai = -1;

    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return -2;
    /* no ciphering and no integrity protection with the null algorithms: the security header is 7 octets */
    CHECK(ogs_pkbuf_pull(pkbuf, 7) != NULL);
    memset(&decoded, 0, sizeof(decoded));
    CHECK(ogs_nas_5gmm_decode(&decoded, pkbuf) == OGS_OK);
    CHECK(decoded.gmm.h.message_type == OGS_NAS_5GS_REGISTRATION_ACCEPT);
    if (decoded.gmm.registration_accept.presencemask &
            OGS_NAS_5GS_REGISTRATION_ACCEPT_FEATURE_AUTHORIZATION_INDICATION_PRESENT)
        mbsrai = decoded.gmm.registration_accept.feature_authorization_indication.mbsrai;
    ogs_pkbuf_free(pkbuf);
    return mbsrai;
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

static OpenAPI_mbsr_operation_allowed_t *allowed(bool ind, bool with_location)
{
    OpenAPI_mbsr_operation_allowed_t *a = OpenAPI_mbsr_operation_allowed_create(true, ind, NULL, NULL);

    ogs_assert(a);
    if (with_location)
        a->mbsr_location_info = ogs_calloc(1, sizeof(*a->mbsr_location_info));
    return a;
}

/* TS 24.501 V19.9.0 clause 5.5.1.2.4: “If the AMF receives the initial registration request along with the mobile
 * IAB-indication over N2 reference point (see TS 38.413 [31]) from UE and the UE is authorized to operate as an MBSR based
 * on the subscription information and local policy (see 3GPP TS 23.501 [8]), the AMF shall include the Feature
 * authorization indication IE in the REGISTRATION ACCEPT message and shall set the MBSRAI field to "authorized to operate
 * as MBSR".” */
static void test_259601cd2530_initial_registration_authorized_as_mbsr(void)
{
    amf_gnb_t *gnb = add_gnb(0x100, 4001);
    OpenAPI_mbsr_operation_allowed_t *a = allowed(true, false);
    amf_ue_t *amf_ue = register_ue(gnb, 1, true, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, a);

    CHECK(amf_ue != NULL);
    if (amf_ue)
        CHECK(registration_accept_mbsrai(amf_ue) == AMF_MBSR_AUTHORIZED);
    OpenAPI_mbsr_operation_allowed_free(a);
}

/* TS 24.501 V19.9.0 clause 5.5.1.2.4: “If the AMF receives the initial registration request along with the mobile
 * IAB-indication over N2 reference point (see TS 38.413 [31]) from UE and the UE is not authorized to operate as an MBSR
 * based on the subscription information and local policy but can operate as a UE, the AMF shall include the Feature
 * authorization indication IE in the REGISTRATION ACCEPT message and shall set the MBSRAI field to "not authorized to
 * operate as MBSR but allowed to operate as a UE".” Not authorized: no mbsrOperationAllowed, the indication false, and an
 * authorization that the location information restricts. */
static void test_cadb3c2b08f1_initial_registration_not_authorized_as_mbsr(void)
{
    amf_gnb_t *gnb = add_gnb(0x100, 4002);
    OpenAPI_mbsr_operation_allowed_t *no = allowed(false, false), *located = allowed(true, true);
    amf_ue_t *amf_ue;

    amf_ue = register_ue(gnb, 11, true, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, NULL);
    CHECK(amf_ue != NULL);
    if (amf_ue)
        CHECK(registration_accept_mbsrai(amf_ue) == AMF_MBSR_NOT_AUTHORIZED);

    amf_ue = register_ue(gnb, 12, true, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, no);
    CHECK(amf_ue != NULL);
    if (amf_ue)
        CHECK(registration_accept_mbsrai(amf_ue) == AMF_MBSR_NOT_AUTHORIZED);

    amf_ue = register_ue(gnb, 13, true, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, located);
    CHECK(amf_ue != NULL);
    if (amf_ue)
        CHECK(registration_accept_mbsrai(amf_ue) == AMF_MBSR_NOT_AUTHORIZED);

    OpenAPI_mbsr_operation_allowed_free(no);
    OpenAPI_mbsr_operation_allowed_free(located);
}

/* TS 24.501 V19.9.0 clause 5.5.1.3.4: “If the AMF receives the mobility and periodic registration request along with along
 * with the mobile IAB-indication over N2 reference point (see TS 38.413 [31]) from an UE and the UE is authorized to operate
 * as an MBSR based on the subscription information and local policy (see 3GPP TS 23.501 [8]), the AMF shall include the
 * Feature authorization indication IE in the REGISTRATION ACCEPT message and shall set the MBSRAI field to "authorized to
 * operate as MBSR".” */
static void test_d3852e8d67f8_mobility_and_periodic_registration_authorized_as_mbsr(void)
{
    amf_gnb_t *gnb = add_gnb(0x100, 4003);
    OpenAPI_mbsr_operation_allowed_t *a = allowed(true, false);
    amf_ue_t *amf_ue;

    amf_ue = register_ue(gnb, 21, true, OGS_NAS_5GS_REGISTRATION_TYPE_MOBILITY_UPDATING, a);
    CHECK(amf_ue != NULL);
    if (amf_ue)
        CHECK(registration_accept_mbsrai(amf_ue) == AMF_MBSR_AUTHORIZED);

    amf_ue = register_ue(gnb, 22, true, OGS_NAS_5GS_REGISTRATION_TYPE_PERIODIC_UPDATING, a);
    CHECK(amf_ue != NULL);
    if (amf_ue)
        CHECK(registration_accept_mbsrai(amf_ue) == AMF_MBSR_AUTHORIZED);
    OpenAPI_mbsr_operation_allowed_free(a);
}

/* TS 24.501 V19.9.0 clause 5.5.1.3.4: “If the AMF receives the mobility and periodic registration request along with along
 * with the mobile IAB-indication over N2 reference point (see TS 38.413 [31]) from a UE and the UE is not authorized operate
 * as an MBSR based on the subscription information and local policy but can operate as a UE, the AMF shall include the
 * Feature authorization indication IE in the REGISTRATION ACCEPT message and shall set the MBSRAI field to "not authorized
 * to operate as MBSR but allowed to operate as a UE".” A UE of an NG connection without the indication gets no IE, whatever
 * its subscription says. */
static void test_62322189676f_mobility_and_periodic_registration_not_authorized_as_mbsr(void)
{
    amf_gnb_t *gnb = add_gnb(0x100, 4004);
    OpenAPI_mbsr_operation_allowed_t *a = allowed(true, false), *no = allowed(false, false);
    amf_ue_t *amf_ue;

    amf_ue = register_ue(gnb, 31, true, OGS_NAS_5GS_REGISTRATION_TYPE_MOBILITY_UPDATING, no);
    CHECK(amf_ue != NULL);
    if (amf_ue)
        CHECK(registration_accept_mbsrai(amf_ue) == AMF_MBSR_NOT_AUTHORIZED);

    amf_ue = register_ue(gnb, 32, true, OGS_NAS_5GS_REGISTRATION_TYPE_PERIODIC_UPDATING, NULL);
    CHECK(amf_ue != NULL);
    if (amf_ue)
        CHECK(registration_accept_mbsrai(amf_ue) == AMF_MBSR_NOT_AUTHORIZED);

    amf_ue = register_ue(gnb, 33, false, OGS_NAS_5GS_REGISTRATION_TYPE_MOBILITY_UPDATING, a);
    CHECK(amf_ue != NULL);
    if (amf_ue)
        CHECK(registration_accept_mbsrai(amf_ue) == -1);

    OpenAPI_mbsr_operation_allowed_free(a);
    OpenAPI_mbsr_operation_allowed_free(no);
}

/* The CONFIGURATION UPDATE COMMANDs that the AMF sends (caught by wrapping their sending, ld --wrap) */
static int num_commands;
static int command_mbsrai;
static bool command_has_ie;
static int command_result;

int __wrap_nas_5gs_send_configuration_update_command(amf_ue_t *amf_ue, gmm_configuration_update_command_param_t *param);

int __wrap_nas_5gs_send_configuration_update_command(amf_ue_t *amf_ue, gmm_configuration_update_command_param_t *param)
{
    ogs_nas_5gs_message_t decoded;
    ogs_pkbuf_t *pkbuf = gmm_build_configuration_update_command(amf_ue, param);

    num_commands++;
    CHECK(pkbuf != NULL);
    command_has_ie = false;
    command_mbsrai = -1;
    if (pkbuf) {
        /* no ciphering and no integrity protection with the null algorithms: the security header is 7 octets */
        CHECK(ogs_pkbuf_pull(pkbuf, 7) != NULL);
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_nas_5gmm_decode(&decoded, pkbuf) == OGS_OK);
        CHECK(decoded.gmm.h.message_type == OGS_NAS_5GS_CONFIGURATION_UPDATE_COMMAND);
        if (decoded.gmm.configuration_update_command.presencemask &
                OGS_NAS_5GS_CONFIGURATION_UPDATE_COMMAND_FEATURE_AUTHORIZATION_INDICATION_PRESENT) {
            command_has_ie = true;
            command_mbsrai = decoded.gmm.configuration_update_command.feature_authorization_indication.mbsrai;
        }
        ogs_pkbuf_free(pkbuf);
    }
    return command_result;
}

/* A change of the Access and Mobility Subscription data that the UDM notifies: a replace of mbsrOperationAllowed */
static void change_mbsr_operation_allowed(amf_ue_t *amf_ue, const char *json_text)
{
    OpenAPI_change_item_t *item;
    cJSON *json = cJSON_Parse(json_text);
    bool changed = false;

    ogs_assert(json);
    item = OpenAPI_change_item_create(OpenAPI_change_type_REPLACE, ogs_strdup("/mbsrOperationAllowed"), NULL, false, NULL,
            false, OpenAPI_any_type_create(json));
    CHECK(amf_namf_update_mbsr_operation_allowed(item, amf_ue, &changed) == OGS_OK);
    CHECK(changed);
    OpenAPI_change_item_free(item);
}

/* TS 24.501 V19.9.0 clause 5.4.4.2: “When the UE is operating as an MBSR and its status of the MBSR authorization changes to
 * not authorized for MBSR operation based on the UE subscription and local policy and the UE is allowed to operate as a UE,
 * then the AMF shall include the Feature authorization indication IE in the CONFIGURATION UPDATE COMMAND message and shall
 * set the MBSRAI field to "not authorized to operate as MBSR but allowed to operate as a UE"”. */
static void test_499aa72e5b8f_authorization_withdrawn_is_sent_in_a_configuration_update_command(void)
{
    amf_gnb_t *gnb = add_gnb(0x100, 4005);
    OpenAPI_mbsr_operation_allowed_t *a = allowed(true, false);
    amf_ue_t *amf_ue = register_ue(gnb, 41, true, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, a);

    CHECK(amf_ue != NULL);
    if (amf_ue) {
        CHECK(registration_accept_mbsrai(amf_ue) == AMF_MBSR_AUTHORIZED);

        /* nothing changed: no command */
        num_commands = 0;
        command_result = OGS_OK;
        gmm_update_mbsr_authorization(amf_ue);
        CHECK(num_commands == 0);

        change_mbsr_operation_allowed(amf_ue, "{\"mbsrOperationAllowedInd\": false}");
        gmm_update_mbsr_authorization(amf_ue);
        CHECK(num_commands == 1);
        CHECK(command_has_ie && command_mbsrai == AMF_MBSR_NOT_AUTHORIZED);

        /* told once */
        gmm_update_mbsr_authorization(amf_ue);
        CHECK(num_commands == 1);
    }
    OpenAPI_mbsr_operation_allowed_free(a);
}

/* TS 24.501 V19.9.0 clause 5.4.4.2: “When the UE that was not allowed for MBSR operation becomes to be allowed for MBSR
 * operation based on the UE subscription and local policy, then the AMF shall include the Feature authorization indication
 * IE in the CONFIGURATION UPDATE COMMAND message and shall set the MBSRAI field to "authorized to operate as MBSR"”. A UE
 * that did not indicate itself as an MBSR gets no command, and a command that could not be sent is sent again later. */
static void test_e740ffd56e5e_authorization_granted_is_sent_in_a_configuration_update_command(void)
{
    amf_gnb_t *gnb = add_gnb(0x100, 4006);
    amf_ue_t *amf_ue = register_ue(gnb, 51, true, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, NULL);
    amf_ue_t *plain = register_ue(gnb, 52, false, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, NULL);

    CHECK(amf_ue != NULL && plain != NULL);
    if (amf_ue && plain) {
        CHECK(registration_accept_mbsrai(amf_ue) == AMF_MBSR_NOT_AUTHORIZED);
        CHECK(registration_accept_mbsrai(plain) == -1);

        num_commands = 0;
        command_result = OGS_NOTFOUND;      /* the UE has no NG connection */
        change_mbsr_operation_allowed(amf_ue, "{\"mbsrOperationAllowedInd\": true}");
        gmm_update_mbsr_authorization(amf_ue);
        CHECK(num_commands == 1);
        CHECK(command_has_ie && command_mbsrai == AMF_MBSR_AUTHORIZED);

        command_result = OGS_OK;
        gmm_update_mbsr_authorization(amf_ue);
        CHECK(num_commands == 2);
        CHECK(command_has_ie && command_mbsrai == AMF_MBSR_AUTHORIZED);
        gmm_update_mbsr_authorization(amf_ue);
        CHECK(num_commands == 2);

        change_mbsr_operation_allowed(plain, "{\"mbsrOperationAllowedInd\": true}");
        gmm_update_mbsr_authorization(plain);
        CHECK(num_commands == 2);
    }
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_259601cd2530_initial_registration_authorized_as_mbsr();
    test_cadb3c2b08f1_initial_registration_not_authorized_as_mbsr();
    test_d3852e8d67f8_mobility_and_periodic_registration_authorized_as_mbsr();
    test_62322189676f_mobility_and_periodic_registration_not_authorized_as_mbsr();
    test_499aa72e5b8f_authorization_withdrawn_is_sent_in_a_configuration_update_command();
    test_e740ffd56e5e_authorization_granted_is_sent_in_a_configuration_update_command();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbsr: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
