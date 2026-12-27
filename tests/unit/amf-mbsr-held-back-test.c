/*
 * Unit tests of the Network-initiated Deregistration of an MBSR (mobile base station relay, a mobile IAB-MT) that is
 * registered with authorization to act as MBSR, whatever triggers it.
 *
 * Cases of board 84: 0778a77ad1b7 (card 375, the AMF updates the NG-RAN node before the Network-initiated
 * Deregistration of an MBSR that is registered with authorization); c85afec07bcd (card 374, the re-registration not
 * required indication for an MBSR that is not allowed to operate as a UE).
 * The notifications of the UDM are handed to the callback handlers of the AMF, the DEREGISTRATION REQUEST is caught by
 * wrapping its sender, the NGAP messages are read from what the AMF queued.
 *
 * Self-contained (its own main): `meson test amf-mbsr-held-back`.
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
#include "namf-handler.h"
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


/* the last response of the AMF to a notification of the UDM */
static int sent_status;

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    (void)stream;
    sent_status = response->status;
    ogs_sbi_response_free(response);
    return true;
}

/* An MBSR that is registered, has been told it is (or is not) authorized, and has a SUPI for the notifications */
static amf_ue_t *known_mbsr(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, bool authorized, const char *supi)
{
    amf_ue_t *amf_ue = registered_mbsr(gnb, ran_ue_ngap_id, authorized);

    if (amf_ue)
        amf_ue_set_supi(amf_ue, (char *)supi);
    return amf_ue;
}

/* A UE that is no MBSR, registered, with a SUPI */
static amf_ue_t *known_plain_ue(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, const char *supi)
{
    amf_ue_t *amf_ue = register_ue(gnb, ran_ue_ngap_id, false, OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL, NULL);

    CHECK(amf_ue != NULL);
    if (!amf_ue)
        return NULL;
    amf_ue->sm.state = (ogs_fsm_handler_t)gmm_state_registered;
    amf_ue_set_supi(amf_ue, (char *)supi);
    drain(gnb);
    return amf_ue;
}

/* The Deregistration notification (Nudm_UECM) of the UDM for the 3GPP access of the UE */
static void deregistration_notification(amf_ue_t *amf_ue, OpenAPI_deregistration_reason_e reason)
{
    OpenAPI_deregistration_data_t data;
    ogs_sbi_message_t recvmsg;

    memset(&data, 0, sizeof(data));
    data.dereg_reason = reason;
    data.access_type = OpenAPI_access_type_3GPP_ACCESS;
    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.h.resource.component[0] = amf_ue->supi;
    recvmsg.DeregistrationData = &data;

    sent_status = 0;
    CHECK(amf_namf_callback_handle_dereg_notify((ogs_sbi_stream_t *)&recvmsg, &recvmsg) == OGS_OK);
    CHECK(sent_status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
}

/* The notification of the UDM (Nudm_SDM) that the subscription of the UE restricts the NR access */
static void rat_restriction_notification(amf_ue_t *amf_ue)
{
    char text[256];
    cJSON *json;
    OpenAPI_modification_notification_t *notification;
    ogs_sbi_message_t recvmsg;

    snprintf(text, sizeof(text),
            "{\"notifyItems\":[{\"resourceId\":\"%s/am-data\",\"changes\":"
            "[{\"op\":\"ADD\",\"path\":\"/ratRestrictions\",\"newValue\":[\"NR\"]}]}]}", amf_ue->supi);
    json = cJSON_Parse(text);
    CHECK(json != NULL);
    if (!json)
        return;
    notification = OpenAPI_modification_notification_parseFromJSON(json);
    CHECK(notification != NULL);
    if (notification) {
        memset(&recvmsg, 0, sizeof(recvmsg));
        recvmsg.ModificationNotification = notification;

        sent_status = 0;
        CHECK(amf_namf_callback_handle_sdm_data_change_notify((ogs_sbi_stream_t *)&recvmsg, &recvmsg) == OGS_OK);
        CHECK(sent_status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        OpenAPI_modification_notification_free(notification);
    }
    cJSON_Delete(json);
}

/* The notification of the UDM (Nudm_SDM) with one change of the access and mobility subscription data of the UE; the status
 * that the AMF answers is returned */
static int subscription_changes(amf_ue_t *amf_ue, const char *change)
{
    char text[512];
    cJSON *json;
    OpenAPI_modification_notification_t *notification;
    ogs_sbi_message_t recvmsg;
    int status = 0;

    snprintf(text, sizeof(text), "{\"notifyItems\":[{\"resourceId\":\"%s/am-data\",\"changes\":[%s]}]}", amf_ue->supi, change);
    json = cJSON_Parse(text);
    CHECK(json != NULL);
    if (!json)
        return 0;
    notification = OpenAPI_modification_notification_parseFromJSON(json);
    CHECK(notification != NULL);
    if (notification) {
        memset(&recvmsg, 0, sizeof(recvmsg));
        recvmsg.ModificationNotification = notification;

        sent_status = 0;
        amf_namf_callback_handle_sdm_data_change_notify((ogs_sbi_stream_t *)&recvmsg, &recvmsg);
        status = sent_status;
        OpenAPI_modification_notification_free(notification);
    }
    cJSON_Delete(json);
    return status;
}

#define REPLACE(path, value) "{\"op\":\"REPLACE\",\"path\":\"" path "\",\"newValue\":" value "}"

/* These are the RAT restrictions of the UE, in this order; there are two if the third is 0 */
static bool rat_restrictions(const amf_ue_t *amf_ue, long first, long second, long third)
{
    const long expected[] = { first, second, third };
    OpenAPI_lnode_t *node = NULL;
    int n = 0;

    OpenAPI_list_for_each(amf_ue->rat_restrictions, node)
        if (n >= 3 || (long)node->data != expected[n++])
            return false;
    return n == (third ? 3 : 2);
}

/* A change of one of the RAT restrictions of a UE is made in the place that its index names (ADD inserts there, REPLACE
 * replaces what is there, REMOVE removes it), and an index that is not in the list is refused. The restrictions here are none
 * of the RAT that the UE uses, so the UE stays registered. */
static void test_the_rat_restrictions_are_changed_by_their_index(void)
{
    amf_gnb_t *gnb = add_gnb(0x112, 4503);
    amf_ue_t *amf_ue = known_plain_ue(gnb, 50, "imsi-999700000000050");

    CHECK(amf_ue != NULL);
    if (!amf_ue)
        return;

    CHECK(subscription_changes(amf_ue, REPLACE("/ratRestrictions", "[\"EUTRA\",\"WLAN\"]")) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(subscription_changes(amf_ue, "{\"op\":\"ADD\",\"path\":\"/ratRestrictions/1\",\"newValue\":\"NBIOT\"}") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(rat_restrictions(amf_ue, OpenAPI_rat_type_EUTRA, OpenAPI_rat_type_NBIOT, OpenAPI_rat_type_WLAN));
    CHECK(subscription_changes(amf_ue, REPLACE("/ratRestrictions/2", "\"WIRELINE\"")) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(rat_restrictions(amf_ue, OpenAPI_rat_type_EUTRA, OpenAPI_rat_type_NBIOT, OpenAPI_rat_type_WIRELINE));
    CHECK(subscription_changes(amf_ue, "{\"op\":\"REMOVE\",\"path\":\"/ratRestrictions/0\"}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(rat_restrictions(amf_ue, OpenAPI_rat_type_NBIOT, OpenAPI_rat_type_WIRELINE, 0));
    CHECK(subscription_changes(amf_ue, "{\"op\":\"REMOVE\",\"path\":\"/ratRestrictions/2\"}") == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(rat_restrictions(amf_ue, OpenAPI_rat_type_NBIOT, OpenAPI_rat_type_WIRELINE, 0));
    drain(gnb);
}

/*
 * Case 0778a77ad1b7: whatever triggers the Network-initiated Deregistration of an MBSR that is registered with
 * authorization (here: the Deregistration notification of the UDM), the NG-RAN node is first updated with the UE CONTEXT
 * MODIFICATION REQUEST (authorization indication not authorized), and the AMF sends the DEREGISTRATION REQUEST when the NG-RAN
 * node asks for the release of the UE context for the non-authorized MBSR, or when the timer of the AMF expires, with the
 * reason of the trigger. A second trigger while the AMF waits sends nothing more. The deregistration of a UE that is no MBSR,
 * and of an MBSR that has not been told that it is authorized, is not held back.
 * TS 23.501 V19.9.0 clause 5.35A.4: “If the Network-initiated Deregistration procedure is triggered for MBSR (IAB-UE) that
 * is registered with authorization to act as MBSR, the AMF sends the UE Context Modification message to the NG-RAN (i.e.
 * the IAB-donor gNB) and updates the NG-RAN with the authorization indication as not authorized.”
 */
static void test_0778a77ad1b7_the_deregistration_of_an_authorized_mbsr_waits_for_the_ng_ran_node(void)
{
    amf_gnb_t *gnb = add_gnb(0x110, 4501);
    amf_ue_t *mbsr, *other;
    struct queued q;

    gnb->sctp.type = SOCK_STREAM;

    /* the NG-RAN node completes the operation: the UE CONTEXT RELEASE REQUEST */
    mbsr = known_mbsr(gnb, 91, true, "imsi-999700000000091");
    if (mbsr) {
        forget_the_wrapped_calls();
        deregistration_notification(mbsr, OpenAPI_deregistration_reason_SUBSCRIPTION_WITHDRAWN);
        CHECK(deregistrations == 0);
        q = drain(gnb);
        CHECK(q.context_modifications == 1);
        CHECK(q.mobile_iab_authorized == NGAP_MobileIAB_Authorized_not_authorized);
        CHECK(mbsr->mbsr_deregistration.timer->running);

        /* a second trigger while the AMF waits: nothing more is sent */
        deregistration_notification(mbsr, OpenAPI_deregistration_reason_REREGISTRATION_REQUIRED);
        CHECK(deregistrations == 0);
        q = drain(gnb);
        CHECK(q.context_modifications == 0);

        receive_release_request(gnb, ran_ue_find_by_id(mbsr->ran_ue_id), NGAP_CauseNas_mobile_IAB_not_authorized);
        CHECK(deregistrations == 1);
        CHECK(last_dereg_reason == OpenAPI_deregistration_reason_SUBSCRIPTION_WITHDRAWN);
        CHECK(last_dereg_cause == OGS_5GMM_CAUSE_5GS_SERVICES_NOT_ALLOWED);
        CHECK(!mbsr->mbsr_deregistration.timer->running);
        CHECK(!mbsr->mbsr.deregistering);
    }

    /* the timer of the AMF expires first */
    mbsr = known_mbsr(gnb, 92, true, "imsi-999700000000092");
    if (mbsr) {
        forget_the_wrapped_calls();
        deregistration_notification(mbsr, OpenAPI_deregistration_reason_REREGISTRATION_REQUIRED);
        CHECK(deregistrations == 0);
        q = drain(gnb);
        CHECK(q.context_modifications == 1);
        expire_mbsr_deregistration_timer(mbsr);
        CHECK(deregistrations == 1);
        CHECK(last_dereg_reason == OpenAPI_deregistration_reason_REREGISTRATION_REQUIRED);
        CHECK(!mbsr->mbsr.deregistering);
    }

    /* a UE that is no MBSR, and an MBSR that has not been told that it is authorized */
    other = known_plain_ue(gnb, 93, "imsi-999700000000093");
    if (other) {
        forget_the_wrapped_calls();
        deregistration_notification(other, OpenAPI_deregistration_reason_SUBSCRIPTION_WITHDRAWN);
        CHECK(deregistrations == 1);
        CHECK(last_dereg_reason == OpenAPI_deregistration_reason_SUBSCRIPTION_WITHDRAWN);
        q = drain(gnb);
        CHECK(q.context_modifications == 0);
    }
    other = known_mbsr(gnb, 94, false, "imsi-999700000000094");
    if (other) {
        forget_the_wrapped_calls();
        deregistration_notification(other, OpenAPI_deregistration_reason_SUBSCRIPTION_WITHDRAWN);
        CHECK(deregistrations == 1);
        q = drain(gnb);
        CHECK(q.context_modifications == 0);
    }
}

/*
 * Case c85afec07bcd: an MBSR that is not allowed to operate as a UE (here: the subscription restricts the NR access of the
 * connection) is deregistered with "re-registration not required" (the reason subscription withdrawn), whether the
 * trigger is the notification of the UDM that restricts the access or the change of its MBSR authorization; the NG-RAN
 * node is updated first, as for any Network-initiated Deregistration of an authorized MBSR. A UE that is no MBSR, and an
 * MBSR that has not been told that it is authorized, are deregistered as before, with "re-registration required".
 * TS 24.501 V19.9.0 clause 5.5.2.3.1: “b) if the UE is not allowed to operate as a UE, then the network shall indicate
 * "re-registration not required" in the De-registration type IE of the DEREGISTRATION REQUEST message based on the local
 * policy.”
 */
static void test_c85afec07bcd_an_mbsr_that_is_not_allowed_as_a_ue_is_deregistered_without_re_registration(void)
{
    amf_gnb_t *gnb = add_gnb(0x111, 4502);
    amf_ue_t *mbsr, *other;
    struct queued q;

    gnb->sctp.type = SOCK_STREAM;

    /* the subscription of the MBSR comes to restrict the NR access */
    mbsr = known_mbsr(gnb, 101, true, "imsi-999700000000101");
    if (mbsr) {
        forget_the_wrapped_calls();
        rat_restriction_notification(mbsr);
        CHECK(deregistrations == 0);
        q = drain(gnb);
        CHECK(q.context_modifications == 1);
        CHECK(q.mobile_iab_authorized == NGAP_MobileIAB_Authorized_not_authorized);
        receive_release_request(gnb, ran_ue_find_by_id(mbsr->ran_ue_id), NGAP_CauseNas_mobile_IAB_not_authorized);
        CHECK(deregistrations == 1);
        CHECK(last_dereg_reason == OpenAPI_deregistration_reason_SUBSCRIPTION_WITHDRAWN);
        CHECK(last_dereg_cause == OGS_5GMM_CAUSE_5GS_SERVICES_NOT_ALLOWED);
    }

    /* the MBSR is no longer allowed to operate as an MBSR, and the NR access is restricted */
    mbsr = known_mbsr(gnb, 102, true, "imsi-999700000000102");
    if (mbsr) {
        set_subscription(mbsr, false);
        OpenAPI_list_add(mbsr->rat_restrictions, (void *)OpenAPI_rat_type_NR);
        forget_the_wrapped_calls();
        CHECK(gmm_update_mbsr_authorization(mbsr) == OGS_OK);
        CHECK(deregistrations == 0);
        q = drain(gnb);
        CHECK(q.context_modifications == 1);
        receive_release_request(gnb, ran_ue_find_by_id(mbsr->ran_ue_id), NGAP_CauseNas_mobile_IAB_not_authorized);
        CHECK(deregistrations == 1);
        CHECK(last_dereg_reason == OpenAPI_deregistration_reason_SUBSCRIPTION_WITHDRAWN);
        CHECK(last_dereg_cause == OGS_5GMM_CAUSE_5GS_SERVICES_NOT_ALLOWED);
    }

    /* a UE that is no MBSR, and an MBSR that has not been told that it is authorized: as before */
    other = known_plain_ue(gnb, 103, "imsi-999700000000103");
    if (other) {
        forget_the_wrapped_calls();
        rat_restriction_notification(other);
        CHECK(deregistrations == 1);
        CHECK(last_dereg_reason == OpenAPI_deregistration_reason_REREGISTRATION_REQUIRED);
        q = drain(gnb);
        CHECK(q.context_modifications == 0);
    }
    other = known_mbsr(gnb, 104, false, "imsi-999700000000104");
    if (other) {
        forget_the_wrapped_calls();
        rat_restriction_notification(other);
        CHECK(deregistrations == 1);
        CHECK(last_dereg_reason == OpenAPI_deregistration_reason_REREGISTRATION_REQUIRED);
        q = drain(gnb);
        CHECK(q.context_modifications == 0);
    }
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_0778a77ad1b7_the_deregistration_of_an_authorized_mbsr_waits_for_the_ng_ran_node();
    test_c85afec07bcd_an_mbsr_that_is_not_allowed_as_a_ue_is_deregistered_without_re_registration();
    test_the_rat_restrictions_are_changed_by_their_index();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbsr-held-back: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
