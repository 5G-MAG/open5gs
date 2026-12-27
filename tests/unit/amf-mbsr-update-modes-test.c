/*
 * Unit tests of how the AMF tells an MBSR (mobile base station relay, a mobile IAB-MT) that its authorization changed,
 * and of the Registration of an MBSR that the PLMN does not allow, with the operator configuration of amf.mbsr.
 *
 * Cases of board 84 (card 526): 43e73091e281 (Deregistration with re-registration required instead of the UE
 * Configuration Update; may), with its lead-in fb8c048b8c09; cd3e26862aea (Deregistration without re-registration
 * required when the PLMN does not allow the MBSR to remain registered; may); 87cac2e32ea4 (the Registration Reject when
 * the PLMN does not allow the MBSR; may).
 * The DEREGISTRATION REQUEST and the REGISTRATION REJECT are caught by wrapping their senders, the NGAP messages are read
 * from what the AMF queued.
 *
 * Self-contained (its own main): `meson test amf-mbsr-update-modes`.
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
#include "nudm-handler.h"
#include "amf-sm.h"
#include "timer.h"
#include "event.h"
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
    "  mbsr:\n"
    "    update: deregistration\n"
    "    register_not_authorized: false\n"
    "    reject_cause: 13\n"
    "    deregistration_delay: 7\n"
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
    char dir[] = "/tmp/amf-mbsr-modes-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbsr-update-modes", "-c", path, NULL };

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
    /* the defaults of amf.mbsr: the UE Configuration Update procedure, an MBSR that is not authorized is registered, the
     * 5GMM cause #11 (PLMN not allowed), 30 seconds */
    CHECK(amf_self()->mbsr.update == AMF_MBSR_UPDATE_BY_CONFIGURATION_UPDATE);
    CHECK(amf_self()->mbsr.register_not_authorized == true);
    CHECK(amf_self()->mbsr.reject_cause == OGS_5GMM_CAUSE_PLMN_NOT_ALLOWED);
    CHECK(amf_self()->mbsr.deregistration_delay == 30);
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

/* the DEREGISTRATION REQUESTs that the AMF asked to send, and the REGISTRATION REJECTs */
static int deregistrations;
static OpenAPI_deregistration_reason_e last_dereg_reason;
static ogs_nas_5gmm_cause_t last_dereg_cause;
static int rejects;
static ogs_nas_5gmm_cause_t last_reject_cause;

int __wrap_nas_5gs_send_de_registration_request(
        amf_ue_t *amf_ue, OpenAPI_deregistration_reason_e dereg_reason, ogs_nas_5gmm_cause_t gmm_cause);
int __wrap_nas_5gs_send_gmm_reject(ran_ue_t *ran_ue, amf_ue_t *amf_ue, ogs_nas_5gmm_cause_t gmm_cause);
int __wrap_amf_ue_sbi_discover_and_send(
        OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(amf_ue_t *amf_ue, void *data), amf_ue_t *amf_ue, int state, void *data);

int __wrap_nas_5gs_send_de_registration_request(
        amf_ue_t *amf_ue, OpenAPI_deregistration_reason_e dereg_reason, ogs_nas_5gmm_cause_t gmm_cause)
{
    (void)amf_ue;
    deregistrations++;
    last_dereg_reason = dereg_reason;
    last_dereg_cause = gmm_cause;
    return OGS_OK;
}

int __wrap_nas_5gs_send_gmm_reject(ran_ue_t *ran_ue, amf_ue_t *amf_ue, ogs_nas_5gmm_cause_t gmm_cause)
{
    (void)ran_ue;
    (void)amf_ue;
    rejects++;
    last_reject_cause = gmm_cause;
    return OGS_OK;
}

int __wrap_amf_ue_sbi_discover_and_send(
        OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(amf_ue_t *amf_ue, void *data), amf_ue_t *amf_ue, int state, void *data)
{
    (void)service_name;
    (void)discovery_option;
    (void)build;
    (void)amf_ue;
    (void)state;
    (void)data;
    return OGS_OK;
}

/* An UE CONTEXT RELEASE REQUEST of \p gnb for the UE \p ran_ue with a NAS cause */
static void receive_release_request(amf_gnb_t *gnb, ran_ue_t *ran_ue, long nas_cause)
{
    ogs_ngap_message_t pdu, decoded;
    NGAP_InitiatingMessage_t *initiating;
    NGAP_UEContextReleaseRequest_t *message;
    NGAP_UEContextReleaseRequest_IEs_t *ie;
    ogs_pkbuf_t *pkbuf;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = ogs_calloc(1, sizeof(NGAP_InitiatingMessage_t));
    initiating = pdu.choice.initiatingMessage;
    initiating->procedureCode = NGAP_ProcedureCode_id_UEContextReleaseRequest;
    initiating->criticality = NGAP_Criticality_ignore;
    initiating->value.present = NGAP_InitiatingMessage__value_PR_UEContextReleaseRequest;
    message = ogs_calloc(1, sizeof(*message));
    initiating->value.choice.UEContextReleaseRequest = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_UEContextReleaseRequest);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_UEContextReleaseRequest_IEs__value_PR_AMF_UE_NGAP_ID;
    ie->value.choice.AMF_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_AMF_UE_NGAP_ID_t));
    asn_uint642INTEGER(ie->value.choice.AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_UEContextReleaseRequest_IEs__value_PR_RAN_UE_NGAP_ID;
    ie->value.choice.RAN_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_RAN_UE_NGAP_ID_t));
    *ie->value.choice.RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_Cause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_UEContextReleaseRequest_IEs__value_PR_Cause;
    ie->value.choice.Cause = ogs_calloc(1, sizeof(NGAP_Cause_t));
    ie->value.choice.Cause->present = NGAP_Cause_PR_nas;
    ie->value.choice.Cause->choice.nas = nas_cause;

    pkbuf = ogs_ngap_encode(&pdu);
    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return;
    memset(&decoded, 0, sizeof(decoded));
    CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);
    ngap_handle_ue_context_release_request(gnb, &decoded);
    ogs_ngap_free(&decoded);
}

/* What the AMF queued for the NG-RAN node \p gnb, counted by message, the queue is emptied */
struct queued {
    int dl_nas_transports;      /* DOWNLINK NAS TRANSPORT: the carrier of the UE Configuration Update Command */
    int context_modifications;  /* UE CONTEXT MODIFICATION REQUEST */
    int mobile_iab_authorized;  /* the Mobile IAB Authorized IE of the last of them, -1 if it has none */
    int release_commands;       /* UE CONTEXT RELEASE COMMAND */
};

static struct queued drain(amf_gnb_t *gnb)
{
    struct queued q = { 0, 0, -1, 0 };
    ogs_pkbuf_t *pkbuf, *next;

    ogs_list_for_each_safe(&gnb->sctp.write_queue, next, pkbuf) {
        ogs_ngap_message_t decoded;

        ogs_list_remove(&gnb->sctp.write_queue, pkbuf);
        memset(&decoded, 0, sizeof(decoded));
        if (ogs_ngap_decode(&decoded, pkbuf) == OGS_OK && decoded.present == NGAP_NGAP_PDU_PR_initiatingMessage) {
            NGAP_InitiatingMessage_t *initiating = decoded.choice.initiatingMessage;

            if (initiating->procedureCode == NGAP_ProcedureCode_id_DownlinkNASTransport)
                q.dl_nas_transports++;
            else if (initiating->procedureCode == NGAP_ProcedureCode_id_UEContextRelease)
                q.release_commands++;
            else if (initiating->procedureCode == NGAP_ProcedureCode_id_UEContextModification) {
                NGAP_UEContextModificationRequest_t *message =
                    initiating->value.choice.UEContextModificationRequest;
                int i;

                q.context_modifications++;
                q.mobile_iab_authorized = -1;
                for (i = 0; i < OGS_ASN_LIST_COUNT(message->protocolIEs); i++) {
                    NGAP_UEContextModificationRequestIEs_t *ie = OGS_ASN_LIST_GET(message->protocolIEs, i);

                    if (ie->id == NGAP_ProtocolIE_ID_id_MobileIAB_Authorized)
                        q.mobile_iab_authorized = *ie->value.choice.MobileIAB_Authorized;
                }
            }
        }
        ogs_ngap_free(&decoded);
        ogs_pkbuf_free(pkbuf);
    }
    return q;
}

static void set_subscription(amf_ue_t *amf_ue, bool allowed)
{
    OpenAPI_mbsr_operation_allowed_t data;

    memset(&data, 0, sizeof(data));
    data.is_mbsr_operation_allowed_ind = true;
    data.mbsr_operation_allowed_ind = allowed;
    amf_ue_set_mbsr_operation_allowed(amf_ue, &data);
}

/* An MBSR of the NG-RAN node \p gnb that is registered, and has been told it is (or is not) authorized */
static amf_ue_t *registered_mbsr(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, bool authorized)
{
    amf_ue_t *amf_ue = register_ue(gnb, ran_ue_ngap_id, true, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, NULL);

    CHECK(amf_ue != NULL);
    if (!amf_ue)
        return NULL;
    amf_ue->sm.state = (ogs_fsm_handler_t)gmm_state_registered;
    set_subscription(amf_ue, authorized);
    amf_ue->mbsr.indicated = authorized ? AMF_MBSR_AUTHORIZED : AMF_MBSR_NOT_AUTHORIZED;
    drain(gnb);
    return amf_ue;
}

/* The expiry of the timer that the AMF started to wait for the NG-RAN node, handled as the 5GMM state machine does */
static void expire_mbsr_deregistration_timer(amf_ue_t *amf_ue)
{
    amf_event_t *e = amf_event_new(AMF_EVENT_5GMM_TIMER);

    ogs_assert(e);
    e->h.timer_id = AMF_TIMER_MBSR_DEREGISTRATION;
    e->amf_ue_id = amf_ue->id;
    gmm_state_registered(&amf_ue->sm, e);
    ogs_event_free(e);
}

static void forget_the_wrapped_calls(void)
{
    deregistrations = 0;
    last_dereg_reason = OpenAPI_deregistration_reason_NULL;
    last_dereg_cause = 0;
    rejects = 0;
    last_reject_cause = 0;
}

/* The configuration of the test file has the values of amf.mbsr that the clauses leave to the operator, the defaults are
 * the ones before the file is read (see amf_context_setup). */
static void test_the_operator_configuration_of_the_mbsr_is_read(void)
{
    CHECK(amf_self()->mbsr.update == AMF_MBSR_UPDATE_BY_DEREGISTRATION);
    CHECK(amf_self()->mbsr.register_not_authorized == false);
    CHECK(amf_self()->mbsr.reject_cause == 13);
    CHECK(amf_self()->mbsr.deregistration_delay == 7);
}

/*
 * TS 23.501 V19.9.0 clause 5.35A.4: “Based on the operator configuration, the AMF may use either Deregistration (with
 * re-registration required indication) or the UE Configuration Update procedure to inform the MBSR regarding the updated
 * authorization status:”
 * TS 23.501 V19.9.0 clause 5.35A.4: “The Deregistration with re-registration required indication procedure is used, when
 * the AMF of the MBSR (IAB-UE) intends to keep the MBSR (IAB-UE) registered.”
 * TS 23.501 V19.9.0 clause 5.35A.4: “If the authorization state changes from authorized to not authorized and the AMF
 * uses the Deregistration procedure to update the MBSR, the AMF sends the UE Context Modification message to NG-RAN with
 * the authorization indication as not authorized.”
 * TS 23.501 V19.9.0 clause 5.35A.4: “Then, if the AMF receives a NGAP UE CONTEXT RELEASE REQUEST message from the NG-RAN
 * with a cause code indicating the NG-RAN node has completed the operation for a non-authorized MBSR, including e.g. the
 * handover of the UEs the MBSR was serving as defined in TS 38.413 [34], or after a certain period (e.g. based on the
 * expiration of a timer configured on the AMF) the AMF executes the deregistration procedure with MBSR and releases the
 * NAS signalling connection.”
 */
static void test_43e73091e281_fb8c048b8c09_the_amf_deregisters_the_mbsr_with_re_registration_required(void)
{
    amf_gnb_t *gnb = add_gnb(0x100, 4401);
    amf_ue_t *by_release, *by_timer, *becomes_allowed, *by_update;
    struct queued q;

    gnb->sctp.type = SOCK_STREAM;
    amf_self()->mbsr.update = AMF_MBSR_UPDATE_BY_DEREGISTRATION;
    amf_self()->mbsr.register_not_authorized = true;

    /* authorized to not authorized: the NG-RAN node is told with the UE Context Modification, the MBSR is not told yet */
    by_release = registered_mbsr(gnb, 61, true);
    if (by_release) {
        ran_ue_t *ran_ue = ran_ue_find_by_id(by_release->ran_ue_id);

        forget_the_wrapped_calls();
        set_subscription(by_release, false);
        CHECK(gmm_update_mbsr_authorization(by_release) == OGS_OK);
        q = drain(gnb);
        CHECK(q.dl_nas_transports == 0);
        CHECK(q.context_modifications == 1);
        CHECK(q.mobile_iab_authorized == NGAP_MobileIAB_Authorized_not_authorized);
        CHECK(deregistrations == 0);
        CHECK(by_release->mbsr.deregistering == true);

        /* a second notification of the same change does not send it again */
        CHECK(gmm_update_mbsr_authorization(by_release) == OGS_OK);
        q = drain(gnb);
        CHECK(q.context_modifications == 0);
        CHECK(deregistrations == 0);

        /* the NG-RAN node has completed the operation: the release request makes the AMF deregister the MBSR */
        CHECK(ran_ue != NULL);
        if (ran_ue)
            receive_release_request(gnb, ran_ue, NGAP_CauseNas_mobile_IAB_not_authorized);
        CHECK(deregistrations == 1);
        CHECK(last_dereg_reason == OpenAPI_deregistration_reason_REREGISTRATION_REQUIRED);
        CHECK(by_release->mbsr.deregistering == false);
        CHECK(drain(gnb).release_commands == 0);
    }

    /* or the timer of the AMF expires */
    by_timer = registered_mbsr(gnb, 62, true);
    if (by_timer) {
        forget_the_wrapped_calls();
        set_subscription(by_timer, false);
        CHECK(gmm_update_mbsr_authorization(by_timer) == OGS_OK);
        CHECK(by_timer->mbsr.deregistering == true);
        CHECK(deregistrations == 0);
        expire_mbsr_deregistration_timer(by_timer);
        CHECK(deregistrations == 1);
        CHECK(last_dereg_reason == OpenAPI_deregistration_reason_REREGISTRATION_REQUIRED);
        CHECK(by_timer->mbsr.deregistering == false);
        drain(gnb);
    }

    /* not authorized to authorized: the MBSR gets the new indication when it registers again, so it is deregistered at
     * once, the NG-RAN node has nothing to complete */
    becomes_allowed = registered_mbsr(gnb, 63, false);
    if (becomes_allowed) {
        forget_the_wrapped_calls();
        set_subscription(becomes_allowed, true);
        CHECK(gmm_update_mbsr_authorization(becomes_allowed) == OGS_OK);
        q = drain(gnb);
        CHECK(q.dl_nas_transports == 0);
        CHECK(q.context_modifications == 0);
        CHECK(deregistrations == 1);
        CHECK(last_dereg_reason == OpenAPI_deregistration_reason_REREGISTRATION_REQUIRED);
    }

    /* with the UE Configuration Update procedure configured, nothing of this happens */
    amf_self()->mbsr.update = AMF_MBSR_UPDATE_BY_CONFIGURATION_UPDATE;
    by_update = registered_mbsr(gnb, 64, true);
    if (by_update) {
        forget_the_wrapped_calls();
        set_subscription(by_update, false);
        CHECK(gmm_update_mbsr_authorization(by_update) == OGS_OK);
        q = drain(gnb);
        CHECK(q.dl_nas_transports == 1);
        CHECK(q.context_modifications == 0);
        CHECK(deregistrations == 0);
        CHECK(by_update->mbsr.deregistering == false);
    }
    amf_self()->mbsr.update = AMF_MBSR_UPDATE_BY_DEREGISTRATION;
}

/*
 * TS 23.501 V19.9.0 clause 5.35A.4: “The Deregistration procedure without re-registration required indication is used if
 * the PLMN does not allow the MBSR (IAB-UE) to remain registered in the PLMN.”
 * TS 24.501 V19.9.0 clause 5.5.2.3.1: “if the UE is not allowed to operate as a UE, then the network shall indicate
 * "re-registration not required" in the De-registration type IE of the DEREGISTRATION REQUEST message based on the local
 * policy.”
 */
static void test_cd3e26862aea_the_amf_deregisters_the_mbsr_without_re_registration_required(void)
{
    amf_gnb_t *gnb = add_gnb(0x101, 4402);
    amf_ue_t *by_timer, *by_release;
    struct queued q;
    int update;

    gnb->sctp.type = SOCK_STREAM;
    amf_self()->mbsr.register_not_authorized = false;

    /* whichever way the operator tells the MBSR of the other changes of its authorization */
    for (update = AMF_MBSR_UPDATE_BY_CONFIGURATION_UPDATE; update <= AMF_MBSR_UPDATE_BY_DEREGISTRATION; update++) {
        amf_self()->mbsr.update = update;

        by_timer = registered_mbsr(gnb, 71 + 2 * update, true);
        if (by_timer) {
            forget_the_wrapped_calls();
            set_subscription(by_timer, false);
            CHECK(gmm_update_mbsr_authorization(by_timer) == OGS_OK);
            q = drain(gnb);
            /* the NG-RAN node is told with the UE Context Modification, the MBSR with the Deregistration only */
            CHECK(q.dl_nas_transports == 0);
            CHECK(q.context_modifications == 1);
            CHECK(q.mobile_iab_authorized == NGAP_MobileIAB_Authorized_not_authorized);
            CHECK(deregistrations == 0);
            expire_mbsr_deregistration_timer(by_timer);
            CHECK(deregistrations == 1);
            CHECK(last_dereg_reason != OpenAPI_deregistration_reason_REREGISTRATION_REQUIRED);
            CHECK(last_dereg_cause == 13);
            drain(gnb);
        }

        by_release = registered_mbsr(gnb, 72 + 2 * update, true);
        if (by_release) {
            ran_ue_t *ran_ue = ran_ue_find_by_id(by_release->ran_ue_id);

            forget_the_wrapped_calls();
            set_subscription(by_release, false);
            CHECK(gmm_update_mbsr_authorization(by_release) == OGS_OK);
            drain(gnb);
            CHECK(ran_ue != NULL);
            if (ran_ue)
                receive_release_request(gnb, ran_ue, NGAP_CauseNas_mobile_IAB_not_authorized);
            CHECK(deregistrations == 1);
            CHECK(last_dereg_reason != OpenAPI_deregistration_reason_REREGISTRATION_REQUIRED);
            CHECK(last_dereg_cause == 13);
        }
    }
    amf_self()->mbsr.update = AMF_MBSR_UPDATE_BY_DEREGISTRATION;
    amf_self()->mbsr.register_not_authorized = true;
}

/* The Access and Mobility Subscription data of the UDM, with the MBSR Operation allowed of the subscriber, are handled as
 * the AMF does in the registration procedure */
static void handle_subscription(amf_ue_t *amf_ue, bool allowed)
{
    OpenAPI_mbsr_operation_allowed_t mbsr_operation_allowed;
    OpenAPI_access_and_mobility_subscription_data_t data;
    ogs_sbi_message_t recvmsg;

    memset(&mbsr_operation_allowed, 0, sizeof(mbsr_operation_allowed));
    mbsr_operation_allowed.is_mbsr_operation_allowed_ind = true;
    mbsr_operation_allowed.mbsr_operation_allowed_ind = allowed;
    memset(&data, 0, sizeof(data));
    data.mbsr_operation_allowed = &mbsr_operation_allowed;
    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_AM_DATA;
    recvmsg.AccessAndMobilitySubscriptionData = &data;

    rejects = 0;
    last_reject_cause = 0;
    amf_nudm_sdm_handle_provisioned(amf_ue, 0, &recvmsg);
}

/*
 * TS 23.501 V19.9.0 clause 5.35A.4: “The AMF may reject the Registration (if the PLMN does not allow the MBSR IAB-UE to
 * be registered in the PLMN).”
 */
static void test_87cac2e32ea4_the_amf_rejects_the_registration_of_an_mbsr_that_the_plmn_does_not_allow(void)
{
    amf_gnb_t *gnb = add_gnb(0x102, 4403);
    amf_ue_t *mbsr, *plain;

    gnb->sctp.type = SOCK_STREAM;

    /* the PLMN does not allow an MBSR-UE that is not authorized as MBSR: the registration is rejected with the cause */
    amf_self()->mbsr.register_not_authorized = false;
    mbsr = register_ue(gnb, 81, true, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, NULL);
    CHECK(mbsr != NULL);
    if (mbsr) {
        handle_subscription(mbsr, false);
        CHECK(rejects == 1);
        CHECK(last_reject_cause == 13);

        /* an MBSR that is authorized is registered */
        handle_subscription(mbsr, true);
        CHECK(last_reject_cause != 13);

        /* and so is one that is not, when the PLMN allows it */
        amf_self()->mbsr.register_not_authorized = true;
        handle_subscription(mbsr, false);
        CHECK(last_reject_cause != 13);
        amf_self()->mbsr.register_not_authorized = false;
    }

    /* a UE that is no MBSR is not held to this */
    plain = register_ue(gnb, 82, false, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, NULL);
    CHECK(plain != NULL);
    if (plain) {
        handle_subscription(plain, false);
        CHECK(last_reject_cause != 13);
    }
    amf_self()->mbsr.register_not_authorized = true;
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_the_operator_configuration_of_the_mbsr_is_read();
    test_43e73091e281_fb8c048b8c09_the_amf_deregisters_the_mbsr_with_re_registration_required();
    test_cd3e26862aea_the_amf_deregisters_the_mbsr_without_re_registration_required();
    test_87cac2e32ea4_the_amf_rejects_the_registration_of_an_mbsr_that_the_plmn_does_not_allow();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbsr-update-modes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
