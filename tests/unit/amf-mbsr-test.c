/*
 * Unit tests of the MBSR (mobile base station relay, a mobile IAB node) authorization of the AMF at registration: the
 * Mobile IAB Node Indication of the INITIAL UE MESSAGE, the mbsrOperationAllowed of the Access and Mobility Subscription
 * data, and the Feature authorization indication of the REGISTRATION ACCEPT.
 *
 * Cases of board 84 (card 375): 259601cd2530 and cadb3c2b08f1 (initial registration, authorized and not authorized),
 * d3852e8d67f8 and 62322189676f (mobility and periodic registration update, authorized and not authorized); all shall.
 * Cases of card 526: 499aa72e5b8f and e740ffd56e5e (the CONFIGURATION UPDATE COMMAND when the authorization changes), shall.
 * Case 62a84df6b3d5 (card 468, may): the location information (TAIs and Area Codes) and the time information (time windows
 * and recurring time periods) of mbsrOperationAllowed restrict the operation. The Area Codes are interpreted into TAIs by
 * the amf.mbsr.area_code configuration (the clause does not say where the interpretation comes from); the recurring time
 * periods are evaluated by src/amf/mbsr-recur.c (its own test is amf-mbsr-recur).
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
#include "ngap-build.h"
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
    "    ue: 128\n"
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
    "      tac: [ 1, 2 ]\n"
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
    "    area_code:\n"
    "      - code: area-1\n"
    "        tai:\n"
    "          - plmn_id:\n"
    "              mcc: 999\n"
    "              mnc: 70\n"
    "            tac: [ 1, 2 ]\n"
    "      - code: area-2\n"
    "        tai:\n"
    "          - plmn_id:\n"
    "              mcc: 999\n"
    "              mnc: 70\n"
    "            tac: 3\n"
    "          - plmn_id:\n"
    "              mcc: 001\n"
    "              mnc: 01\n"
    "            tac: 1\n"
    "      - code: area-3\n"
    "        tai:\n"
    "          - plmn_id:\n"
    "              mcc: 999\n"
    "              mnc: 70\n"
    "            tac: 1\n"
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
static void test_cadb3c2b08f1_78f831d92e43_37f8fc592f05_initial_registration_not_authorized_as_mbsr(void)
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
static void test_62322189676f_37f8fc592f05_mobility_and_periodic_registration_not_authorized_as_mbsr(void)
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
static void test_499aa72e5b8f_dec9c493d6f8_dad5abf1c02f_authorization_withdrawn_is_sent_in_a_configuration_update_command(void)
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
static void test_e740ffd56e5e_dec9c493d6f8_dad5abf1c02f_authorization_granted_is_sent_in_a_configuration_update_command(void)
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

/* mbsrOperationAllowed as the UDM gives it (TS 29.503 clause 6.1.6.2.103), from the JSON text */
static OpenAPI_mbsr_operation_allowed_t *allowed_json(const char *json_text)
{
    cJSON *json = cJSON_Parse(json_text);
    OpenAPI_mbsr_operation_allowed_t *a;

    ogs_assert(json);
    a = OpenAPI_mbsr_operation_allowed_parseFromJSON(json);
    cJSON_Delete(json);
    ogs_assert(a);
    return a;
}

#define TAI_1 "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}"
#define TAI_2 "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000002\"}"
#define TAI_3 "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000003\"}"

/* a registered MBSR with the given mbsrOperationAllowed (the JSON text), and what its REGISTRATION ACCEPT says */
static int mbsrai_of(uint64_t ran_ue_ngap_id, const char *json_text)
{
    amf_gnb_t *gnb = add_gnb(0x100, 4100 + (uint16_t)ran_ue_ngap_id);
    OpenAPI_mbsr_operation_allowed_t *a = allowed_json(json_text);
    amf_ue_t *amf_ue = register_ue(gnb, ran_ue_ngap_id, true, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, a);
    int mbsrai = -2;

    CHECK(amf_ue != NULL);
    if (amf_ue)
        mbsrai = registration_accept_mbsrai(amf_ue);
    OpenAPI_mbsr_operation_allowed_free(a);
    return mbsrai;
}

/* a time that is \p seconds from now, as the DateTime of the JSON */
static void date_time(char *buf, size_t size, int seconds)
{
    char *s = ogs_sbi_gmtime_string(ogs_time_now() + ogs_time_from_sec(seconds));

    snprintf(buf, size, "%s", s);
    ogs_free(s);
}

/* TS 23.502 V19.10.0 clause 5.2.3.3.1: “If present, additional location information (i.e. a list of TAIs or Area Codes that
 * can be interpreted by AMF into TAIs ) and/or time information (including one or more time windows, and/or one or more
 * recurring time periods) may also be present to restrict the MBSR operation to be within the location and time provided.”
 * TS 23.501 V19.9.0 clause 5.35A.4: “When the AMF formulates the registration area for an authorized MBSR, the TAs included
 * in the registration area are authorized for MBSR operation homogenously, taking any MBSR Operation allowed information in
 * subscription data and operator local policy into account.” The registration area is not narrowed: the operation is
 * authorized only when every TA of it (the TACs 1 and 2 of the test) is in the list or in an Area Code of the list. The
 * Area Codes are interpreted by the configuration of the test: area-1 is the TACs 1 and 2 of the PLMN 999/70, area-2 the
 * TAC 3 of it and the TAC 1 of another PLMN, area-3 the TAC 1 only. */
static void test_62a84df6b3d5_the_tai_list_restricts_the_mbsr_operation(void)
{
    /* both TAs of the registration area are listed */
    CHECK(mbsrai_of(61, "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocation\":[" TAI_1 "," TAI_2 "]}}") ==
            AMF_MBSR_AUTHORIZED);
    CHECK(mbsrai_of(62, "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocation\":[" TAI_2 "," TAI_3 "," TAI_1 "]}}") ==
            AMF_MBSR_AUTHORIZED);
    /* the TA of the UE is listed but another TA of its registration area is not */
    CHECK(mbsrai_of(63, "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocation\":[" TAI_1 "]}}") ==
            AMF_MBSR_NOT_AUTHORIZED);
    /* the TA of the UE is not listed */
    CHECK(mbsrai_of(64, "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocation\":[" TAI_2 "," TAI_3 "]}}") ==
            AMF_MBSR_NOT_AUTHORIZED);
    /* another PLMN with the same TACs */
    CHECK(mbsrai_of(65, "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocation\":["
            "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000001\"},"
            "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000002\"}]}}") == AMF_MBSR_NOT_AUTHORIZED);
    /* Area Codes: the TAs of the registration area are all in area-1 */
    CHECK(mbsrai_of(66, "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocationAreas\":[\"area-1\"]}}") ==
            AMF_MBSR_AUTHORIZED);
    /* an Area Code that does not cover the registration area, one that is not known, one that covers a part of it (alone, and
     * with another that does not complete it) */
    CHECK(mbsrai_of(68, "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocationAreas\":[\"area-2\"]}}") ==
            AMF_MBSR_NOT_AUTHORIZED);
    CHECK(mbsrai_of(69, "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocationAreas\":[\"area-9\"]}}") ==
            AMF_MBSR_NOT_AUTHORIZED);
    CHECK(mbsrai_of(84, "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocationAreas\":[\"area-3\"]}}") ==
            AMF_MBSR_NOT_AUTHORIZED);
    CHECK(mbsrai_of(85, "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocationAreas\":[\"area-3\",\"area-2\"]}}") ==
            AMF_MBSR_NOT_AUTHORIZED);
    /* a location information with neither the TAIs nor the Area Codes (not valid data) allows nothing */
    CHECK(mbsrai_of(87, "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{}}") == AMF_MBSR_NOT_AUTHORIZED);
    /* the location does not allow a UE that is not allowed */
    CHECK(mbsrai_of(67, "{\"mbsrOperationAllowedInd\":false,\"mbsrLocationInfo\":{\"mbsrLocation\":[" TAI_1 "," TAI_2 "]}}") ==
            AMF_MBSR_NOT_AUTHORIZED);
}

/* The same clause: the time windows. The operation is authorized within a window; a window may lack its end or its start.
 * Location and time together: both shall hold. The recurring time periods are in the next test. */
static void test_62a84df6b3d5_the_time_windows_restrict_the_mbsr_operation(void)
{
    char past[64], future[64], later[64], json[1024];

    date_time(past, sizeof(past), -3600);
    date_time(future, sizeof(future), 3600);
    date_time(later, sizeof(later), 7200);

    snprintf(json, sizeof(json), "{\"mbsrOperationAllowedInd\":true,\"mbsrTimeInfo\":{\"mbsrTimeWindow\":"
            "[{\"startTime\":\"%s\",\"endTime\":\"%s\"}]}}", past, future);
    CHECK(mbsrai_of(71, json) == AMF_MBSR_AUTHORIZED);
    snprintf(json, sizeof(json), "{\"mbsrOperationAllowedInd\":true,\"mbsrTimeInfo\":{\"mbsrTimeWindow\":"
            "[{\"startTime\":\"%s\"}]}}", past);
    CHECK(mbsrai_of(72, json) == AMF_MBSR_AUTHORIZED);
    snprintf(json, sizeof(json), "{\"mbsrOperationAllowedInd\":true,\"mbsrTimeInfo\":{\"mbsrTimeWindow\":"
            "[{\"endTime\":\"%s\"}]}}", future);
    CHECK(mbsrai_of(73, json) == AMF_MBSR_AUTHORIZED);
    /* one of several windows */
    snprintf(json, sizeof(json), "{\"mbsrOperationAllowedInd\":true,\"mbsrTimeInfo\":{\"mbsrTimeWindow\":"
            "[{\"startTime\":\"%s\",\"endTime\":\"%s\"},{\"startTime\":\"%s\",\"endTime\":\"%s\"}]}}",
            future, later, past, future);
    CHECK(mbsrai_of(74, json) == AMF_MBSR_AUTHORIZED);

    /* before the window, after the window */
    snprintf(json, sizeof(json), "{\"mbsrOperationAllowedInd\":true,\"mbsrTimeInfo\":{\"mbsrTimeWindow\":"
            "[{\"startTime\":\"%s\",\"endTime\":\"%s\"}]}}", future, later);
    CHECK(mbsrai_of(75, json) == AMF_MBSR_NOT_AUTHORIZED);
    snprintf(json, sizeof(json), "{\"mbsrOperationAllowedInd\":true,\"mbsrTimeInfo\":{\"mbsrTimeWindow\":"
            "[{\"startTime\":\"%s\",\"endTime\":\"%s\"}]}}", past, past);
    CHECK(mbsrai_of(76, json) == AMF_MBSR_NOT_AUTHORIZED);
    snprintf(json, sizeof(json), "{\"mbsrOperationAllowedInd\":true,\"mbsrTimeInfo\":{\"mbsrTimeWindow\":"
            "[{\"startTime\":\"%s\"}]}}", future);
    CHECK(mbsrai_of(77, json) == AMF_MBSR_NOT_AUTHORIZED);

    /* a recurring time period alone: its first occurrence holds now */
    snprintf(json, sizeof(json), "{\"mbsrOperationAllowedInd\":true,\"mbsrTimeInfo\":{\"mbsrRecurTime\":"
            "[{\"recurTimeWindow\":{\"startTime\":\"%s\",\"endTime\":\"%s\"},\"recurType\":\"DAILY\"}]}}", past, future);
    CHECK(mbsrai_of(78, json) == AMF_MBSR_AUTHORIZED);
    /* a window that holds is enough, next to a recurring time period */
    snprintf(json, sizeof(json), "{\"mbsrOperationAllowedInd\":true,\"mbsrTimeInfo\":{\"mbsrTimeWindow\":"
            "[{\"startTime\":\"%s\",\"endTime\":\"%s\"}],\"mbsrRecurTime\":"
            "[{\"recurTimeWindow\":{\"startTime\":\"%s\",\"endTime\":\"%s\"},\"recurType\":\"DAILY\"}]}}",
            past, future, future, later);
    CHECK(mbsrai_of(79, json) == AMF_MBSR_AUTHORIZED);

    /* the location and the time: both shall hold */
    snprintf(json, sizeof(json), "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocation\":[" TAI_1 "," TAI_2
            "]},\"mbsrTimeInfo\":{\"mbsrTimeWindow\":[{\"startTime\":\"%s\",\"endTime\":\"%s\"}]}}", past, future);
    CHECK(mbsrai_of(80, json) == AMF_MBSR_AUTHORIZED);
    snprintf(json, sizeof(json), "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocation\":[" TAI_1 "," TAI_2
            "]},\"mbsrTimeInfo\":{\"mbsrTimeWindow\":[{\"startTime\":\"%s\",\"endTime\":\"%s\"}]}}", future, later);
    CHECK(mbsrai_of(81, json) == AMF_MBSR_NOT_AUTHORIZED);
    snprintf(json, sizeof(json), "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocation\":[" TAI_1
            "]},\"mbsrTimeInfo\":{\"mbsrTimeWindow\":[{\"startTime\":\"%s\",\"endTime\":\"%s\"}]}}", past, future);
    CHECK(mbsrai_of(82, json) == AMF_MBSR_NOT_AUTHORIZED);
}

/* The weekday of the time that is \p seconds from now, as the DayOfWeek of TS 29.571 (1 Monday to 7 Sunday) */
static int day_of_week(int seconds)
{
    time_t t = ogs_time_sec(ogs_time_now()) + seconds;
    struct tm tm;

    gmtime_r(&t, &tm);
    return (tm.tm_wday + 6) % 7 + 1;
}

/* TS 23.502 V19.10.0 clause 5.2.3.3.1: “If present, additional location information (i.e. a list of TAIs or Area Codes that
 * can be interpreted by AMF into TAIs ) and/or time information (including one or more time windows, and/or one or more
 * recurring time periods) may also be present to restrict the MBSR operation to be within the location and time provided.”
 * A recurring time period (TS 29.503 V19.7.0 clause 6.1.6.2.111) repeats the window by its recurType; the operation is
 * authorized within one of its occurrences. The periods are anchored to the clock of the test: the window is the one day
 * before, or one week before, around now. */
static void test_62a84df6b3d5_the_recurring_time_periods_restrict_the_mbsr_operation(void)
{
    char a_day_ago_from[64], a_day_ago_to[64], earlier_from[64], earlier_to[64], a_week_ago_from[64], a_week_ago_to[64];
    char ended[64], not_ended[64], json[1024];
    int weekday = day_of_week(-7 * 24 * 3600 - 3600);

    date_time(a_day_ago_from, sizeof(a_day_ago_from), -24 * 3600 - 3600);
    date_time(a_day_ago_to, sizeof(a_day_ago_to), -24 * 3600 + 3600);
    date_time(earlier_from, sizeof(earlier_from), -24 * 3600 - 5 * 3600);
    date_time(earlier_to, sizeof(earlier_to), -24 * 3600 - 3 * 3600);
    date_time(a_week_ago_from, sizeof(a_week_ago_from), -7 * 24 * 3600 - 3600);
    date_time(a_week_ago_to, sizeof(a_week_ago_to), -7 * 24 * 3600 + 3600);
    date_time(ended, sizeof(ended), -1800);
    date_time(not_ended, sizeof(not_ended), 7 * 24 * 3600);

#define RECUR_JSON(recur) "{\"mbsrOperationAllowedInd\":true,\"mbsrTimeInfo\":{\"mbsrRecurTime\":[" recur "]}}"

    /* DAILY: the window of the day before is the same time of day today */
    snprintf(json, sizeof(json), RECUR_JSON("{\"recurTimeWindow\":{\"startTime\":\"%s\",\"endTime\":\"%s\"},"
            "\"recurType\":\"DAILY\"}"), a_day_ago_from, a_day_ago_to);
    CHECK(mbsrai_of(100, json) == AMF_MBSR_AUTHORIZED);
    /* the same time of day, but the window of the day before is outside today at this time */
    snprintf(json, sizeof(json), RECUR_JSON("{\"recurTimeWindow\":{\"startTime\":\"%s\",\"endTime\":\"%s\"},"
            "\"recurType\":\"DAILY\"}"), earlier_from, earlier_to);
    CHECK(mbsrai_of(101, json) == AMF_MBSR_NOT_AUTHORIZED);
    /* one of several periods holds */
    snprintf(json, sizeof(json), RECUR_JSON("{\"recurTimeWindow\":{\"startTime\":\"%s\",\"endTime\":\"%s\"},"
            "\"recurType\":\"DAILY\"},{\"recurTimeWindow\":{\"startTime\":\"%s\",\"endTime\":\"%s\"},"
            "\"recurType\":\"DAILY\"}"), earlier_from, earlier_to, a_day_ago_from, a_day_ago_to);
    CHECK(mbsrai_of(102, json) == AMF_MBSR_AUTHORIZED);

    /* WEEKLY on the weekday of the window and not on the next one */
    snprintf(json, sizeof(json), RECUR_JSON("{\"recurTimeWindow\":{\"startTime\":\"%s\",\"endTime\":\"%s\"},"
            "\"recurType\":\"WEEKLY\",\"recurDay\":[%d]}"), a_week_ago_from, a_week_ago_to, weekday);
    CHECK(mbsrai_of(103, json) == AMF_MBSR_AUTHORIZED);
    snprintf(json, sizeof(json), RECUR_JSON("{\"recurTimeWindow\":{\"startTime\":\"%s\",\"endTime\":\"%s\"},"
            "\"recurType\":\"WEEKLY\",\"recurDay\":[%d]}"), a_week_ago_from, a_week_ago_to, weekday % 7 + 1);
    CHECK(mbsrai_of(104, json) == AMF_MBSR_NOT_AUTHORIZED);

    /* recurEndTime: the recurrence has ended, or has not */
    snprintf(json, sizeof(json), RECUR_JSON("{\"recurTimeWindow\":{\"startTime\":\"%s\",\"endTime\":\"%s\"},"
            "\"recurType\":\"DAILY\",\"recurEndTime\":\"%s\"}"), a_day_ago_from, a_day_ago_to, ended);
    CHECK(mbsrai_of(105, json) == AMF_MBSR_NOT_AUTHORIZED);
    snprintf(json, sizeof(json), RECUR_JSON("{\"recurTimeWindow\":{\"startTime\":\"%s\",\"endTime\":\"%s\"},"
            "\"recurType\":\"DAILY\",\"recurEndTime\":\"%s\"}"), a_day_ago_from, a_day_ago_to, not_ended);
    CHECK(mbsrai_of(106, json) == AMF_MBSR_AUTHORIZED);

    /* the location and the recurring time period: both shall hold */
    snprintf(json, sizeof(json), "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocationAreas\":"
            "[\"area-1\"]},\"mbsrTimeInfo\":{\"mbsrRecurTime\":[{\"recurTimeWindow\":{\"startTime\":\"%s\","
            "\"endTime\":\"%s\"},\"recurType\":\"DAILY\"}]}}", a_day_ago_from, a_day_ago_to);
    CHECK(mbsrai_of(107, json) == AMF_MBSR_AUTHORIZED);
    snprintf(json, sizeof(json), "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocationAreas\":"
            "[\"area-3\"]},\"mbsrTimeInfo\":{\"mbsrRecurTime\":[{\"recurTimeWindow\":{\"startTime\":\"%s\","
            "\"endTime\":\"%s\"},\"recurType\":\"DAILY\"}]}}", a_day_ago_from, a_day_ago_to);
    CHECK(mbsrai_of(108, json) == AMF_MBSR_NOT_AUTHORIZED);

#undef RECUR_JSON
}

/* TS 23.501 V19.9.0 clause 5.35A.4: “When the MBSR authorization state changes for a registered MBSR node (either
 * authorized, or not authorized), the AMF of the MBSR (IAB-UE) updates the MBSR (IAB-UE) and the NG-RAN accordingly.” The
 * end of a time window is such a change: the next evaluation finds the operation no longer authorized and the UE is told. */
static void test_62a84df6b3d5_the_end_of_a_time_window_withdraws_the_authorization(void)
{
    amf_gnb_t *gnb = add_gnb(0x100, 4090);
    char start[64], end[64], json[512];
    OpenAPI_mbsr_operation_allowed_t *a;
    amf_ue_t *amf_ue;

    date_time(start, sizeof(start), -60);
    date_time(end, sizeof(end), 2);
    snprintf(json, sizeof(json), "{\"mbsrOperationAllowedInd\":true,\"mbsrTimeInfo\":{\"mbsrTimeWindow\":"
            "[{\"startTime\":\"%s\",\"endTime\":\"%s\"}]}}", start, end);
    a = allowed_json(json);
    amf_ue = register_ue(gnb, 91, true, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, a);
    CHECK(amf_ue != NULL);
    if (amf_ue) {
        CHECK(registration_accept_mbsrai(amf_ue) == AMF_MBSR_AUTHORIZED);

        num_commands = 0;
        command_result = OGS_OK;
        gmm_update_mbsr_authorization(amf_ue);
        CHECK(num_commands == 0);

        sleep(3);
        gmm_update_mbsr_authorization(amf_ue);
        CHECK(num_commands == 1);
        CHECK(command_has_ie && command_mbsrai == AMF_MBSR_NOT_AUTHORIZED);
        gmm_update_mbsr_authorization(amf_ue);
        CHECK(num_commands == 1);
    }
    OpenAPI_mbsr_operation_allowed_free(a);
}

/* TS 38.413 V19.4.0 clause 8.7.1.2: "If the AMF supports mobile IAB, the AMF shall include the Mobile IAB Supported IE
 * in the NG SETUP RESPONSE message." */
static void test_support_is_told_to_the_node(void)
{
    static const uint8_t supported[] = { 0x01, 0x94, 0x40, 0x01, 0x00 };
    bool told;
    int i;

    for (i = 0; i < 2; i++) {
        ogs_pkbuf_t *pkbuf;

        amf_self()->mbsr.supported = i;
        pkbuf = ngap_build_ng_setup_response();
        ogs_assert(pkbuf);
        told = memmem(pkbuf->data, pkbuf->len, supported, sizeof(supported)) != NULL;
        CHECK(told == amf_self()->mbsr.supported);
        ogs_pkbuf_free(pkbuf);
    }
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_support_is_told_to_the_node();
    test_259601cd2530_initial_registration_authorized_as_mbsr();
    test_cadb3c2b08f1_78f831d92e43_37f8fc592f05_initial_registration_not_authorized_as_mbsr();
    test_d3852e8d67f8_mobility_and_periodic_registration_authorized_as_mbsr();
    test_62322189676f_37f8fc592f05_mobility_and_periodic_registration_not_authorized_as_mbsr();
    test_499aa72e5b8f_dec9c493d6f8_dad5abf1c02f_authorization_withdrawn_is_sent_in_a_configuration_update_command();
    test_e740ffd56e5e_dec9c493d6f8_dad5abf1c02f_authorization_granted_is_sent_in_a_configuration_update_command();
    test_62a84df6b3d5_the_tai_list_restricts_the_mbsr_operation();
    test_62a84df6b3d5_the_time_windows_restrict_the_mbsr_operation();
    test_62a84df6b3d5_the_recurring_time_periods_restrict_the_mbsr_operation();
    test_62a84df6b3d5_the_end_of_a_time_window_withdraws_the_authorization();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbsr: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
