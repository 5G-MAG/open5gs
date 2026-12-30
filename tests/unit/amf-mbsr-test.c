/*
 * Unit tests of the Mobile Base Station Relays in the AMF (src/amf/mbsr.c, TS 23.501 V19.9.0 clause 5.35A): the
 * authorization of one, and what its UE and its NG-RAN node are told, read back from the write queue of the gNB. Runs
 * on its own with `meson test amf-mbsr`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "mbsr.h"
#include "nudm-handler.h"
#include "nas-path.h"
#include "sbi-path.h"
#include "ngap-build.h"
#include "ngap-handler.h"
#include "gmm-handler.h"
#include "namf-handler.h"
#include "gmm-build.h"
#include "metrics.h"
#include "nsmf-handler.h"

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
    "      tac: [ 1, 2, 3, 4 ]\n"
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
    "  amf_name: open5gs-amf-test\n"
    "  mbsr:\n"
    "    supported: true\n"
    "    area_code:\n"
    "      - code: harbour\n"
    "        plmn_id: { mcc: 999, mnc: 70 }\n"
    "        tac: [1, 2]\n"
    "      - code: bridge\n"
    "        plmn_id: { mcc: 999, mnc: 70 }\n"
    "        tac: 3\n"
    "      - code: abroad\n"
    "        plmn_id: { mcc: 001, mnc: 01 }\n"
    "        tac: 1\n"
    "    management_dnn: [oam, oam2]\n"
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

/* No request goes out of the test */
bool __wrap_ogs_sbi_send_request_to_client(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data);
bool __wrap_ogs_sbi_send_request_to_client(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data)
{
    return true;
}

/* What the AMF asks the SMF for a PDU session: its body, that goes no further */
static struct {
    int count, state, psi;
    char body[256];
} asked;

int __wrap_amf_sess_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(amf_sess_t *sess, void *data), ran_ue_t *ran_ue, amf_sess_t *sess, int state, void *data);
int __wrap_amf_sess_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(amf_sess_t *sess, void *data), ran_ue_t *ran_ue, amf_sess_t *sess, int state, void *data)
{
    ogs_sbi_request_t *request = build(sess, data);

    ogs_assert(request);
    asked.count++;
    asked.state = state;
    asked.psi = sess->psi;
    ogs_cpystrn(asked.body, request->http.content ? request->http.content : "", sizeof(asked.body));
    ogs_sbi_request_free(request);
    if (discovery_option)
        ogs_sbi_discovery_option_free(discovery_option);
    return OGS_OK;
}

/* A request on a recorded stream: the status of its answer */
static struct {
    ogs_sbi_stream_common_t common;
} test_stream;
static ogs_sbi_server_t test_server;
static ogs_sbi_server_actions_t test_server_actions;
static int test_status;

static bool test_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    test_status = response->status;
    ogs_sbi_response_free(response);
    return true;
}

static ogs_sbi_stream_t *test_stream_init(void)
{
    memset(&test_server_actions, 0, sizeof(test_server_actions));
    test_server_actions.send_response = test_send_response;
    memset(&test_server, 0, sizeof(test_server));
    test_server.actions = &test_server_actions;
    memset(&test_stream, 0, sizeof(test_stream));
    test_stream.common.server = &test_server;
    test_status = 0;
    return (ogs_sbi_stream_t *)&test_stream;
}

/* === What the AMF sends === */

static ogs_pkbuf_t *sent_to_gnb(amf_gnb_t *gnb)
{
    ogs_pkbuf_t *pkbuf = ogs_list_first(&gnb->sctp.write_queue);

    if (pkbuf)
        ogs_list_remove(&gnb->sctp.write_queue, pkbuf);
    return pkbuf;
}

typedef enum { MBSR_NONE, MBSR_NOT_AUTHORIZED, MBSR_AUTHORIZED } mbsr_state_e;

/* What the Mobile IAB Authorized IE, id 400, of the encoded message says */
static mbsr_state_e told_to_the_node(const ogs_pkbuf_t *pkbuf)
{
    if (memmem(pkbuf->data, pkbuf->len, "\x01\x90\x40\x01\x00", 5))
        return MBSR_AUTHORIZED;
    return memmem(pkbuf->data, pkbuf->len, "\x01\x90\x40\x01\x40", 5) ? MBSR_NOT_AUTHORIZED : MBSR_NONE;
}

/* What the Feature authorization indication IE of the NAS message in it says */
static mbsr_state_e told_to_the_ue(const ogs_pkbuf_t *pkbuf)
{
    if (memmem(pkbuf->data, pkbuf->len, "\x5c\x01\x02", 3))
        return MBSR_AUTHORIZED;
    return memmem(pkbuf->data, pkbuf->len, "\x5c\x01\x01", 3) ? MBSR_NOT_AUTHORIZED : MBSR_NONE;
}

/* The procedure of the one message sent since the last call, and what it says; -1 if there is not one */
static uint8_t last_sent[2048];
static size_t last_sent_len;

static int sent(amf_gnb_t *gnb, mbsr_state_e *node, mbsr_state_e *ue)
{
    ogs_pkbuf_t *pkbuf = sent_to_gnb(gnb), *other = sent_to_gnb(gnb);
    ogs_ngap_message_t pdu;
    int procedure = -1;

    *node = *ue = MBSR_NONE;
    if (pkbuf && !other) {
        *node = told_to_the_node(pkbuf);
        *ue = told_to_the_ue(pkbuf);
        last_sent_len = ogs_min(pkbuf->len, sizeof(last_sent));
        memcpy(last_sent, pkbuf->data, last_sent_len);
        if (ogs_ngap_decode(&pdu, pkbuf) == OGS_OK) {
            if (pdu.present == NGAP_NGAP_PDU_PR_initiatingMessage)
                procedure = pdu.choice.initiatingMessage->procedureCode;
            else if (pdu.present == NGAP_NGAP_PDU_PR_successfulOutcome)
                procedure = pdu.choice.successfulOutcome->procedureCode;
        }
        ogs_ngap_free(&pdu);
    }
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
    while (other) {
        ogs_pkbuf_free(other);
        other = sent_to_gnb(gnb);
    }
    return procedure;
}

/* The DEREGISTRATION REQUEST of the only message sent to the gNB: 1 with re-registration required, 0 without it; or -1 */
static int deregistration_sent(amf_gnb_t *gnb, ogs_nas_5gmm_cause_t *cause)
{
    static const uint8_t request[] = { 0x7e, 0x00, OGS_NAS_5GS_DEREGISTRATION_REQUEST_TO_UE };
    mbsr_state_e node, ue;
    uint8_t *message = NULL;

    *cause = 0;
    if (sent(gnb, &node, &ue) == NGAP_ProcedureCode_id_DownlinkNASTransport)
        message = memmem(last_sent, last_sent_len, request, sizeof(request));
    if (!message || message + 4 > last_sent + last_sent_len)
        return -1;
    if (message + 6 <= last_sent + last_sent_len && message[4] == 0x58)
        *cause = message[5];
    return (message[3] & 0x04) != 0;
}

/* === Registration of a UE === */

#define TEST_SUPI "imsi-999700000000001"
#define ALLOWED "{\"mbsrOperationAllowedInd\":true}"
#define ALLOWED_IN_TAC_1_AND_2 "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocation\":[" \
    "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}," \
    "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000002\"}]}}"

#define ALLOWED_IN_AREAS(__codes) \
    "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocationAreas\":[" __codes "]}}"

static OpenAPI_mbsr_operation_allowed_t *subscription_of(const char *text)
{
    cJSON *json = cJSON_Parse(text);
    OpenAPI_mbsr_operation_allowed_t *subscription = NULL;

    ogs_assert(json);
    subscription = OpenAPI_mbsr_operation_allowed_parseFromJSON(json);
    ogs_assert(subscription);
    cJSON_Delete(json);
    return subscription;
}

/* The user location information of a cell in the TAC \p tac */
static NGAP_UserLocationInformation_t *user_location(uint32_t tac)
{
    NGAP_UserLocationInformation_t *location = CALLOC(1, sizeof(*location));
    NGAP_UserLocationInformationNR_t *nr = CALLOC(1, sizeof(*nr));
    ogs_nr_cgi_t nr_cgi;
    ogs_5gs_tai_t tai;

    ogs_assert(location && nr);
    nr->nR_CGI = CALLOC(1, sizeof(*nr->nR_CGI));
    nr->tAI = CALLOC(1, sizeof(*nr->tAI));
    ogs_assert(nr->nR_CGI && nr->tAI);
    memset(&nr_cgi, 0, sizeof(nr_cgi));
    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&nr_cgi.plmn_id, 999, 70, 2);
    ogs_plmn_id_build(&tai.plmn_id, 999, 70, 2);
    nr_cgi.cell_id = tac;
    tai.tac.v = tac;
    ogs_ngap_nr_cgi_to_ASN(&nr_cgi, nr->nR_CGI);
    ogs_ngap_5gs_tai_to_ASN(&tai, nr->tAI);
    location->present = NGAP_UserLocationInformation_PR_userLocationInformationNR;
    location->choice.userLocationInformationNR = nr;
    return location;
}

/* The INITIAL UE MESSAGE of a REGISTRATION REQUEST from the TAC \p tac, with the Mobile IAB Node Indication or without
 * it */
static ran_ue_t *initial_ue_message(amf_gnb_t *gnb, uint32_t tac, bool mobile_iab)
{
    static const uint8_t nas[] = { 0x7e, 0x00, OGS_NAS_5GS_REGISTRATION_REQUEST, 0x79 };
    static uint32_t ran_ue_ngap_id;
    NGAP_NGAP_PDU_t pdu;
    NGAP_InitialUEMessage_t *message = CALLOC(1, sizeof(*message));
    NGAP_InitialUEMessage_IEs_t *ie[5];
    amf_event_t *e = NULL;
    int i, num = mobile_iab ? 5 : 4;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(*pdu.choice.initiatingMessage));
    ogs_assert(message && pdu.choice.initiatingMessage);
    pdu.choice.initiatingMessage->procedureCode = NGAP_ProcedureCode_id_InitialUEMessage;
    pdu.choice.initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_InitialUEMessage;
    pdu.choice.initiatingMessage->value.choice.InitialUEMessage = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_InitialUEMessage);
    ogs_assert(message->protocolIEs);
    for (i = 0; i < num; i++) {
        ie[i] = CALLOC(1, sizeof(*ie[i]));
        ogs_assert(ie[i]);
        ASN_SEQUENCE_ADD(message->protocolIEs, ie[i]);
    }
    ie[0]->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie[0]->value.present = NGAP_InitialUEMessage_IEs__value_PR_RAN_UE_NGAP_ID;
    ie[0]->value.choice.RAN_UE_NGAP_ID = CALLOC(1, sizeof(NGAP_RAN_UE_NGAP_ID_t));
    ogs_assert(ie[0]->value.choice.RAN_UE_NGAP_ID);
    *ie[0]->value.choice.RAN_UE_NGAP_ID = ++ran_ue_ngap_id;
    ie[1]->id = NGAP_ProtocolIE_ID_id_NAS_PDU;
    ie[1]->value.present = NGAP_InitialUEMessage_IEs__value_PR_NAS_PDU;
    ie[1]->value.choice.NAS_PDU = CALLOC(1, sizeof(NGAP_NAS_PDU_t));
    ogs_assert(ie[1]->value.choice.NAS_PDU);
    ogs_assert(OCTET_STRING_fromBuf(ie[1]->value.choice.NAS_PDU, (const char *)nas, sizeof(nas)) == 0);
    ie[2]->id = NGAP_ProtocolIE_ID_id_UserLocationInformation;
    ie[2]->value.present = NGAP_InitialUEMessage_IEs__value_PR_UserLocationInformation;
    ie[2]->value.choice.UserLocationInformation = user_location(tac);
    ie[3]->id = NGAP_ProtocolIE_ID_id_UEContextRequest;
    ie[3]->value.present = NGAP_InitialUEMessage_IEs__value_PR_UEContextRequest;
    ie[3]->value.choice.UEContextRequest = CALLOC(1, sizeof(NGAP_UEContextRequest_t));
    ogs_assert(ie[3]->value.choice.UEContextRequest);
    *ie[3]->value.choice.UEContextRequest = NGAP_UEContextRequest_requested;
    if (mobile_iab) {
        ie[4]->id = NGAP_ProtocolIE_ID_id_MobileIABNodeIndication;
        ie[4]->value.present = NGAP_InitialUEMessage_IEs__value_PR_MobileIABNodeIndication;
        ie[4]->value.choice.MobileIABNodeIndication = CALLOC(1, sizeof(NGAP_MobileIABNodeIndication_t));
        ogs_assert(ie[4]->value.choice.MobileIABNodeIndication);
        *ie[4]->value.choice.MobileIABNodeIndication = NGAP_MobileIABNodeIndication_true;
    }

    ngap_handle_initial_ue_message(gnb, &pdu);
    ogs_ngap_free(&pdu);
    if (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK) {
        ogs_pkbuf_free(e->pkbuf);
        ogs_event_free(e);
    }
    return ran_ue_find_by_ran_ue_ngap_id(gnb, ran_ue_ngap_id);
}

/* The REGISTRATION REQUEST and the Access and Mobility Subscription Data of the UE, with \p subscription for an MBSR or
 * none. The value of the handler of the data. */
static int registration_request(amf_ue_t *amf_ue, const char *subscription)
{
    ogs_nas_5gs_registration_request_t request;
    ogs_nas_security_header_type_t h;
    ogs_nas_5gs_mobile_identity_guti_t guti;
    ogs_sbi_message_t message;
    OpenAPI_access_and_mobility_subscription_data_t data;
    OpenAPI_nssai_t nssai;
    OpenAPI_snssai_t snssai;
    int rv;

    memset(&h, 0, sizeof(h));
    memset(&guti, 0, sizeof(guti));
    guti.h.type = OGS_NAS_5GS_MOBILE_IDENTITY_GUTI;
    memset(&request, 0, sizeof(request));
    request.registration_type.value = OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL;
    request.registration_type.ksi = OGS_NAS_KSI_NO_KEY_IS_AVAILABLE;
    request.mobile_identity.length = sizeof(guti);
    request.mobile_identity.buffer = &guti;
    request.presencemask = OGS_NAS_5GS_REGISTRATION_REQUEST_UE_SECURITY_CAPABILITY_PRESENT;
    request.ue_security_capability.length = 2;
    request.ue_security_capability.nr_ea = request.ue_security_capability.nr_ia = 0xf0;
    CHECK(gmm_handle_registration_request(amf_ue, h, NGAP_ProcedureCode_id_InitialUEMessage, &request) ==
            OGS_5GMM_CAUSE_REQUEST_ACCEPTED);

    memset(&snssai, 0, sizeof(snssai));
    snssai.sst = 1;
    memset(&nssai, 0, sizeof(nssai));
    nssai.default_single_nssais = OpenAPI_list_create();
    OpenAPI_list_add(nssai.default_single_nssais, &snssai);
    memset(&data, 0, sizeof(data));
    data.nssai = &nssai;
    if (subscription)
        data.mbsr_operation_allowed = subscription_of(subscription);
    memset(&message, 0, sizeof(message));
    message.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_AM_DATA;
    message.AccessAndMobilitySubscriptionData = &data;
    rv = amf_nudm_sdm_handle_provisioned(amf_ue, 0, &message);
    OpenAPI_list_free(nssai.default_single_nssais);
    if (data.mbsr_operation_allowed)
        OpenAPI_mbsr_operation_allowed_free(data.mbsr_operation_allowed);
    return rv;
}

/* A UE in the TAC \p tac that has sent the REGISTRATION REQUEST and whose subscription is known */
static amf_ue_t *add_ue(amf_gnb_t *gnb, uint32_t tac, bool mobile_iab, const char *subscription)
{
    ran_ue_t *ran_ue = initial_ue_message(gnb, tac, mobile_iab);
    amf_ue_t *amf_ue = NULL;

    ogs_assert(ran_ue);
    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    amf_ue_set_supi(amf_ue, (char *)TEST_SUPI);
    amf_ue->guami = &amf_self()->served_guami[0];
    registration_request(amf_ue, subscription);
    return amf_ue;
}

/* A UE that the AMF has registered */
static amf_ue_t *add_registered_ue(amf_gnb_t *gnb, uint32_t tac, bool mobile_iab, const char *subscription)
{
    amf_ue_t *amf_ue = add_ue(gnb, tac, mobile_iab, subscription);
    mbsr_state_e node, ue;

    CHECK(nas_5gs_send_registration_accept(amf_ue) == OGS_OK);
    CHECK(sent(gnb, &node, &ue) == NGAP_ProcedureCode_id_InitialContextSetup);
    return amf_ue;
}

/* And that has ended its registration */
static amf_ue_t *add_mbsr(amf_gnb_t *gnb, uint32_t tac, const char *subscription)
{
    amf_ue_t *amf_ue = add_registered_ue(gnb, tac, true, subscription);
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    CLEAR_AMF_UE_TIMER(amf_ue->t3550);
    ran_ue->initial_context_setup_request_sent = ran_ue->initial_context_setup_response_received = true;
    OGS_FSM_TRAN(&amf_ue->sm, gmm_state_registered);
    return amf_ue;
}

static void remove_ue(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    amf_ue_remove(amf_ue);
    if (ran_ue)
        ran_ue_remove(ran_ue);
}

/* === Tests === */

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

/* TS 24.501 V19.8.0 clause 5.5.1.2.4: "the AMF shall include the Feature authorization indication IE in the
 * REGISTRATION ACCEPT message", and TS 23.501 V19.9.0 clause 5.35A.4: the AMF "provides MBSR authorized indication to
 * the MBSR node over NAS and NG-RAN over NGAP". */
static void test_registration_tells_the_authorization(amf_gnb_t *gnb)
{
    static const struct {
        bool mobile_iab;
        const char *subscription;
        uint32_t tac;
        mbsr_state_e told;
        int num_of_ra_tai;
    } ues[] = {
        { true, ALLOWED, 1, MBSR_AUTHORIZED, 4 },
        { true, NULL, 1, MBSR_NOT_AUTHORIZED, 4 },
        { true, "{\"mbsrOperationAllowedInd\":false}", 1, MBSR_NOT_AUTHORIZED, 4 },
        { true, "{}", 1, MBSR_NOT_AUTHORIZED, 4 },
        { true, ALLOWED_IN_TAC_1_AND_2, 1, MBSR_AUTHORIZED, 2 },
        { true, ALLOWED_IN_TAC_1_AND_2, 3, MBSR_NOT_AUTHORIZED, 2 },
        { false, ALLOWED_IN_TAC_1_AND_2, 1, MBSR_NONE, 4 },
        /* in the TAIs that the operator gives to the Area Codes */
        { true, ALLOWED_IN_AREAS("\"harbour\""), 2, MBSR_AUTHORIZED, 2 },
        { true, ALLOWED_IN_AREAS("\"harbour\""), 3, MBSR_NOT_AUTHORIZED, 2 },
        { true, ALLOWED_IN_AREAS("\"bridge\",\"harbour\""), 3, MBSR_AUTHORIZED, 3 },
        { true, ALLOWED_IN_AREAS("\"bridge\",\"harbour\""), 4, MBSR_NOT_AUTHORIZED, 1 },
        { true, ALLOWED_IN_AREAS("\"abroad\""), 1, MBSR_NOT_AUTHORIZED, 4 },
        { true, ALLOWED_IN_AREAS("\"unknown\""), 1, MBSR_NOT_AUTHORIZED, 4 },
    };
    mbsr_state_e node, ue;
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(ues); i++) {
        ogs_5gs_tai_t tai[AMF_MAX_NUM_OF_RA_TAI];
        amf_ue_t *amf_ue = add_ue(gnb, ues[i].tac, ues[i].mobile_iab, ues[i].subscription);
        ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

        CHECK(amf_ue->num_of_slice == 1);
        CHECK(nas_5gs_send_registration_accept(amf_ue) == OGS_OK);
        CHECK(sent(gnb, &node, &ue) == NGAP_ProcedureCode_id_InitialContextSetup);
        CHECK(node == ues[i].told && ue == ues[i].told);
        CHECK(amf_registration_area_tai(amf_ue, tai, AMF_MAX_NUM_OF_RA_TAI) == ues[i].num_of_ra_tai);

        /* the context of the UE is set up already */
        CLEAR_AMF_UE_TIMER(amf_ue->t3550);
        ran_ue->initial_context_setup_request_sent = true;
        CHECK(nas_5gs_send_registration_accept(amf_ue) == OGS_OK);
        CHECK(sent(gnb, &node, &ue) == NGAP_ProcedureCode_id_DownlinkNASTransport);
        CHECK(node == ues[i].told && ue == ues[i].told);
        remove_ue(amf_ue);
    }

    /* an AMF without the function takes the UE as any other */
    amf_self()->mbsr.supported = false;
    remove_ue(add_registered_ue(gnb, 1, true, ALLOWED));
    amf_self()->mbsr.supported = true;
}

/* TS 23.501 V19.9.0 clause 5.35A.4: "The AMF may reject the Registration (if the PLMN does not allow the MBSR IAB-UE to
 * be registered in the PLMN)." */
static void test_registration_is_rejected_if_configured(amf_gnb_t *gnb)
{
    static const uint8_t reject[] = { 0x7e, 0x00, OGS_NAS_5GS_REGISTRATION_REJECT, OGS_5GMM_CAUSE_PLMN_NOT_ALLOWED };
    ogs_nas_5gs_registration_request_t request;
    ogs_pkbuf_t *pkbuf;
    amf_ue_t *amf_ue;

    amf_self()->mbsr.reject_unauthorized = true;
    amf_ue = add_ue(gnb, 3, true, ALLOWED_IN_TAC_1_AND_2);
    pkbuf = sent_to_gnb(gnb);
    CHECK(pkbuf && memmem(pkbuf->data, pkbuf->len, reject, sizeof(reject)));
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
    remove_ue(amf_ue);

    /* neither one that is authorized nor another UE */
    remove_ue(add_registered_ue(gnb, 3, false, ALLOWED_IN_TAC_1_AND_2));
    amf_ue = add_registered_ue(gnb, 1, true, ALLOWED_IN_TAC_1_AND_2);

    /* in a mobility registration update */
    amf_ue->nas.registration.value = OGS_NAS_5GS_REGISTRATION_TYPE_MOBILITY_UPDATING;
    memset(&request, 0, sizeof(request));
    CHECK(gmm_handle_registration_update(ran_ue_find_by_id(amf_ue->ran_ue_id), amf_ue, &request) ==
            OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    amf_ue->nr_tai.tac.v = 3;
    CHECK(gmm_handle_registration_update(ran_ue_find_by_id(amf_ue->ran_ue_id), amf_ue, &request) ==
            OGS_5GMM_CAUSE_PLMN_NOT_ALLOWED);
    remove_ue(amf_ue);

    /* the whole REGISTRATION REQUEST comes in the SECURITY MODE COMPLETE, before the subscription */
    amf_ue = add_registered_ue(gnb, 1, true, ALLOWED_IN_TAC_1_AND_2);
    OpenAPI_mbsr_operation_allowed_free(amf_ue->mbsr.subscription);
    amf_ue->mbsr.subscription = NULL;
    OGS_FSM_TRAN(&amf_ue->sm, gmm_state_security_mode);
    CHECK(gmm_handle_registration_update(ran_ue_find_by_id(amf_ue->ran_ue_id), amf_ue, &request) ==
            OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    /* one that was rejected tries again, and the UDM is not asked */
    OGS_FSM_TRAN(&amf_ue->sm, gmm_state_exception);
    CHECK(gmm_handle_registration_update(ran_ue_find_by_id(amf_ue->ran_ue_id), amf_ue, &request) ==
            OGS_5GMM_CAUSE_PLMN_NOT_ALLOWED);
    remove_ue(amf_ue);
    amf_self()->mbsr.reject_unauthorized = false;
}

static ogs_time_t time_of(const char *text)
{
    ogs_time_t time = 0;

    ogs_assert(ogs_sbi_time_from_string(&time, (char *)text));
    return time;
}

/* TS 29.503 V19.7.0 clause 6.1.6.2.103: "When present, this IE indicates MBSR operation is restricted within the time
 * provided" */
static void test_time_restrictions(void)
{
#define WINDOW(__sTART, __eND) "{\"startTime\":\"" __sTART "\",\"endTime\":\"" __eND "\"}"
#define NIGHT WINDOW("2026-01-05T22:00:00Z", "2026-01-06T02:00:00Z")    /* from a Monday */
    static const struct {
        const char *time_info, *now;
        bool allowed;
        const char *change;
    } cases[] = {
        /* time windows */
        { "\"mbsrTimeWindow\":[" NIGHT "]", "2026-01-05T21:59:59Z", false, "2026-01-05T22:00:00Z" },
        { "\"mbsrTimeWindow\":[" NIGHT "]", "2026-01-05T22:00:00Z", true, "2026-01-06T02:00:00Z" },
        { "\"mbsrTimeWindow\":[" NIGHT "]", "2026-01-06T02:00:00Z", false, NULL },
        { "\"mbsrTimeWindow\":[" NIGHT "," WINDOW("2026-01-07T00:00:00Z", "2026-01-08T00:00:00Z") "]",
            "2026-01-06T03:00:00Z", false, "2026-01-07T00:00:00Z" },
        { "\"mbsrTimeWindow\":[{\"startTime\":\"2026-01-05T22:00:00Z\"}]", "2026-07-01T00:00:00Z", true, NULL },
        { "\"mbsrTimeWindow\":[{\"startTime\":\"tomorrow\"}]", "2026-07-01T00:00:00Z", false, NULL },
        /* recurring times */
        { "\"mbsrRecurTime\":[{\"recurType\":\"DAILY\",\"recurTimeWindow\":" NIGHT "}]",
            "2026-02-10T01:59:00Z", true, "2026-02-10T02:00:00Z" },
        { "\"mbsrRecurTime\":[{\"recurType\":\"DAILY\",\"recurTimeWindow\":" NIGHT "}]",
            "2026-02-10T02:00:00Z", false, "2026-02-10T22:00:00Z" },
        { "\"mbsrRecurTime\":[{\"recurType\":\"DAILY\",\"recurTimeWindow\":" NIGHT "}]",
            "2026-01-05T01:00:00Z", false, "2026-01-05T22:00:00Z" },
        { "\"mbsrRecurTime\":[{\"recurType\":\"DAILY\",\"recurTimeWindow\":" NIGHT
            ",\"recurEndTime\":\"2026-02-01T00:00:00Z\"}]", "2026-02-10T23:00:00Z", false, "2026-02-11T23:00:00Z" },
        { "\"mbsrRecurTime\":[{\"recurType\":\"WEEKLY\",\"recurTimeWindow\":" NIGHT "}]",
            "2026-01-12T23:00:00Z", true, "2026-01-13T02:00:00Z" },
        { "\"mbsrRecurTime\":[{\"recurType\":\"WEEKLY\",\"recurDay\":[3,7],\"recurTimeWindow\":" NIGHT "}]",
            "2026-01-12T23:00:00Z", false, "2026-01-13T23:00:00Z" },
        { "\"mbsrRecurTime\":[{\"recurType\":\"WEEKLY\",\"recurDay\":[3,7],\"recurTimeWindow\":" NIGHT "}]",
            "2026-01-18T23:00:00Z", true, "2026-01-19T02:00:00Z" },
        { "\"mbsrRecurTime\":[{\"recurType\":\"WEEKDAYS_ONLY\",\"recurTimeWindow\":" NIGHT "}]",
            "2026-01-10T23:00:00Z", false, "2026-01-11T23:00:00Z" },
        { "\"mbsrRecurTime\":[{\"recurType\":\"WEEKENDS_ONLY\",\"recurTimeWindow\":" NIGHT "}]",
            "2026-01-10T23:00:00Z", true, "2026-01-11T02:00:00Z" },
        { "\"mbsrRecurTime\":[{\"recurType\":\"MONTHLY_BY_DATE\",\"recurDate\":[\"2026-01-20T00:00:00Z\"],"
            "\"recurTimeWindow\":" NIGHT "}]", "2026-03-20T23:00:00Z", true, "2026-03-21T02:00:00Z" },
        { "\"mbsrRecurTime\":[{\"recurType\":\"MONTHLY_BY_DAY\",\"recurWeek\":[2],\"recurDay\":[2],"
            "\"recurTimeWindow\":" NIGHT "}]", "2026-03-10T23:00:00Z", true, "2026-03-11T02:00:00Z" },
        { "\"mbsrRecurTime\":[{\"recurType\":\"MONTHLY_BY_DAY\",\"recurWeek\":[2],\"recurDay\":[2],"
            "\"recurTimeWindow\":" NIGHT "}]", "2026-03-17T23:00:00Z", false, "2026-03-18T23:00:00Z" },
        { "\"mbsrRecurTime\":[{\"recurType\":\"YEARLY\",\"recurMonth\":[8],\"recurDate\":[\"2026-01-20T00:00:00Z\"],"
            "\"recurTimeWindow\":" NIGHT "}]", "2027-08-20T23:00:00Z", true, "2027-08-21T02:00:00Z" },
        { "\"mbsrRecurTime\":[{\"recurType\":\"YEARLY\",\"recurDate\":[\"2026-01-20T00:00:00Z\"],"
            "\"recurTimeWindow\":" NIGHT "}]", "2027-08-20T23:00:00Z", false, "2027-08-21T23:00:00Z" },
        /* the days are those of the UTC offset of the window: Tuesday from 01:00 to 03:00 is still Monday in UTC */
        { "\"mbsrRecurTime\":[{\"recurType\":\"WEEKLY\",\"recurDay\":[2],\"recurTimeWindow\":"
            WINDOW("2026-01-06T01:00:00+05:00", "2026-01-06T03:00:00+05:00") "}]",
            "2026-01-12T21:00:00Z", true, "2026-01-12T22:00:00Z" },
    };
    ogs_5gs_tai_t tai;
    char text[1024];
    int i;

    memset(&tai, 0, sizeof(tai));
    for (i = 0; i < (int)OGS_ARRAY_SIZE(cases); i++) {
        OpenAPI_mbsr_operation_allowed_t *subscription;
        ogs_time_t change = 0;
        bool allowed;

        snprintf(text, sizeof(text), "{\"mbsrOperationAllowedInd\":true,\"mbsrTimeInfo\":{%s}}", cases[i].time_info);
        subscription = subscription_of(text);
        allowed = amf_mbsr_allowed(subscription, &tai, time_of(cases[i].now), &change);
        if (allowed != cases[i].allowed || change != (cases[i].change ? time_of(cases[i].change) : 0))
            fprintf(stderr, "case %d: %s at %s\n", i, text, cases[i].now);
        CHECK(allowed == cases[i].allowed);
        CHECK(change == (cases[i].change ? time_of(cases[i].change) : 0));
        OpenAPI_mbsr_operation_allowed_free(subscription);
    }
}

static void test_an_invalid_area_code_is_refused(void)
{
#define PLMN_ID "plmn_id: { mcc: 999, mnc: 70 }"
    static const struct {
        const char *area_code;
        int rv;
    } cases[] = {
        { "north", OGS_ERROR },
        { "[{ " PLMN_ID ", tac: 1 }]", OGS_ERROR },
        { "[{ code: north, tac: 1 }]", OGS_ERROR },
        { "[{ code: north, plmn_id: { mcc: 999 }, tac: 1 }]", OGS_ERROR },
        { "[{ code: north, plmn_id: { mcc: 99, mnc: 70 }, tac: 1 }]", OGS_ERROR },
        { "[{ code: north, " PLMN_ID " }]", OGS_ERROR },
        { "[{ code: north, " PLMN_ID ", tac: [] }]", OGS_ERROR },
        { "[{ code: north, " PLMN_ID ", tac: 0 }]", OGS_ERROR },
        { "[{ code: north, " PLMN_ID ", tac: [1, 0x1000000] }]", OGS_ERROR },
        { "[{ code: north, " PLMN_ID ", tac: 1, cell: 1 }]", OGS_ERROR },
        { "{ code: north, " PLMN_ID ", tac: [1, 2] }", OGS_OK },
    };
    int i, num = amf_self()->mbsr.num_of_area_code;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(cases); i++) {
        char yaml[256];
        yaml_document_t document, *saved = ogs_app()->document;
        yaml_parser_t parser;
        int rv;

        snprintf(yaml, sizeof(yaml), "amf: { mbsr: { area_code: %s } }", cases[i].area_code);
        ogs_assert(yaml_parser_initialize(&parser));
        yaml_parser_set_input_string(&parser, (const unsigned char *)yaml, strlen(yaml));
        ogs_assert(yaml_parser_load(&parser, &document));
        ogs_app()->document = &document;
        rv = amf_context_parse_config();
        ogs_app()->document = saved;
        yaml_document_delete(&document);
        yaml_parser_delete(&parser);
        if (rv != cases[i].rv)
            fprintf(stderr, "case %d: %s\n", i, yaml);
        CHECK(rv == cases[i].rv);
        CHECK(amf_self()->mbsr.num_of_area_code == num + (rv == OGS_OK ? 2 : 0));
    }
#undef PLMN_ID
}

/* === Change of the authorization === */

/* A Data Change Notification of the UDM; its answer */
static int subscription_changes(const char *change)
{
    char text[2048];
    ogs_sbi_message_t message;
    cJSON *json;

    snprintf(text, sizeof(text), "{\"notifyItems\":[{\"resourceId\":\"" TEST_SUPI "/am-data\",\"changes\":[%s]}]}",
            change);
    json = cJSON_Parse(text);
    ogs_assert(json);
    memset(&message, 0, sizeof(message));
    message.ModificationNotification = OpenAPI_modification_notification_parseFromJSON(json);
    ogs_assert(message.ModificationNotification);
    cJSON_Delete(json);
    amf_namf_callback_handle_sdm_data_change_notify(test_stream_init(), &message);
    OpenAPI_modification_notification_free(message.ModificationNotification);
    return test_status;
}

#define REPLACE(__path, __value) "{\"op\":\"REPLACE\",\"path\":\"" __path "\",\"newValue\":" __value "}"
#define MBSR "/mbsrOperationAllowed"

/* The time passes: \p ms, at most, until something is sent to the gNB */
static void wait_timers(amf_gnb_t *gnb, int ms)
{
    for (; ms > 0 && !ogs_list_first(&gnb->sctp.write_queue); ms -= 10) {
        amf_event_t *e = NULL;

        ogs_msleep(10);
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
        while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK && e) {
            if (e->h.id == AMF_EVENT_MBSR_TIMER)
                amf_mbsr_timer_expired(amf_ue_find_by_id(e->amf_ue_id));
            ogs_event_free(e);
            e = NULL;
        }
    }
}

/* What the UE and its node are told in a CONFIGURATION UPDATE COMMAND, that the UE completes */
static bool command_sent(amf_ue_t *amf_ue, amf_gnb_t *gnb, mbsr_state_e told)
{
    static const uint8_t command[] = { 0x7e, 0x00, OGS_NAS_5GS_CONFIGURATION_UPDATE_COMMAND, 0xd1 };
    mbsr_state_e node, ue;
    bool good = sent(gnb, &node, &ue) == NGAP_ProcedureCode_id_DownlinkNASTransport && node == told && ue == told &&
        memmem(last_sent, last_sent_len, command, sizeof(command)) && amf_ue->t3555.pkbuf;

    CLEAR_AMF_UE_TIMER(amf_ue->t3555);
    return good;
}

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

/* TS 23.501 V19.9.0 clause 5.35A.4: "When the MBSR authorization state changes for a registered MBSR node (either
 * authorized, or not authorized), the AMF of the MBSR (IAB-UE) updates the MBSR (IAB-UE) and the NG-RAN accordingly." */
static void test_change_is_told_with_a_command(amf_gnb_t *gnb)
{
    /* the TAI list of TACs 1 and 2, and that of TAC 1 */
    static const uint8_t two_tacs[] = { 0x54, 0x0d, 0x41, 0x99, 0xf9, 0x07, 0, 0, 1, 0x99, 0xf9, 0x07, 0, 0, 2 };
    static const uint8_t one_tac[] = { 0x54, 0x07, 0x40, 0x99, 0xf9, 0x07, 0, 0, 1 };
    amf_ue_t *amf_ue = add_mbsr(gnb, 1, ALLOWED);

    /* no change, or not of the MBSR */
    CHECK(subscription_changes(REPLACE(MBSR, ALLOWED)) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(subscription_changes(REPLACE("/rfspIndex", "3")) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(subscription_changes(REPLACE(MBSR "Other", "3")) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(!ogs_list_first(&gnb->sctp.write_queue));

    CHECK(subscription_changes("{\"op\":\"REMOVE\",\"path\":\"" MBSR "\"}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(command_sent(amf_ue, gnb, MBSR_NOT_AUTHORIZED));
    /* the whole data, where the UE-AMBR changes too: that is told first */
    CHECK(subscription_changes(REPLACE("", "{\"mbsrOperationAllowed\":" ALLOWED "}")) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_pkbuf_free(sent_to_gnb(gnb));
    CHECK(command_sent(amf_ue, gnb, MBSR_AUTHORIZED));
    /* an attribute */
    CHECK(subscription_changes(REPLACE(MBSR "/mbsrOperationAllowedInd", "false")) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(command_sent(amf_ue, gnb, MBSR_NOT_AUTHORIZED));

    /* the same authorization in another Registration Area */
    CHECK(subscription_changes(REPLACE(MBSR, ALLOWED)) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(command_sent(amf_ue, gnb, MBSR_AUTHORIZED));
    CHECK(subscription_changes(REPLACE(MBSR, ALLOWED_IN_TAC_1_AND_2)) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(command_sent(amf_ue, gnb, MBSR_AUTHORIZED));
    CHECK(memmem(last_sent, last_sent_len, two_tacs, sizeof(two_tacs)));
    CHECK(subscription_changes(REPLACE(MBSR "/mbsrLocationInfo", "{\"mbsrLocation\":["
                    "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}")) ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(command_sent(amf_ue, gnb, MBSR_AUTHORIZED));
    CHECK(memmem(last_sent, last_sent_len, one_tac, sizeof(one_tac)));

    /* a UE-AMBR that is not one leaves the one there is */
    amf_ue->ue_ambr.uplink = 1000;
    amf_ue->ue_ambr.downlink = 2000;
    CHECK(subscription_changes(REPLACE("/subscribedUeAmbr", "{\"uplink\":\"3 Kbps\",\"downlink\":\"fast\"}")) ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(subscription_changes(REPLACE("/subscribedUeAmbr/uplink", "\"many Mbps\"")) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(amf_ue->ue_ambr.uplink == 1000 && amf_ue->ue_ambr.downlink == 2000);
    CHECK(!ogs_list_first(&gnb->sctp.write_queue));
    CHECK(subscription_changes(REPLACE("/subscribedUeAmbr", "{\"uplink\":\"3 Kbps\",\"downlink\":\"1.5 Mbps\"}")) ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(amf_ue->ue_ambr.uplink == 3000 && amf_ue->ue_ambr.downlink == 1500000);
    ogs_pkbuf_free(sent_to_gnb(gnb));

    /* one of the RAT restrictions of the UE, none of which is the RAT that it uses */
    CHECK(subscription_changes(REPLACE("/ratRestrictions", "[\"EUTRA\",\"WLAN\"]")) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(subscription_changes("{\"op\":\"ADD\",\"path\":\"/ratRestrictions/1\",\"newValue\":\"NBIOT\"}") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(rat_restrictions(amf_ue, OpenAPI_rat_type_EUTRA, OpenAPI_rat_type_NBIOT, OpenAPI_rat_type_WLAN));
    CHECK(subscription_changes(REPLACE("/ratRestrictions/2", "\"WIRELINE\"")) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(rat_restrictions(amf_ue, OpenAPI_rat_type_EUTRA, OpenAPI_rat_type_NBIOT, OpenAPI_rat_type_WIRELINE));
    CHECK(subscription_changes("{\"op\":\"REMOVE\",\"path\":\"/ratRestrictions/0\"}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(rat_restrictions(amf_ue, OpenAPI_rat_type_NBIOT, OpenAPI_rat_type_WIRELINE, 0));
    CHECK(subscription_changes("{\"op\":\"REMOVE\",\"path\":\"/ratRestrictions/2\"}") == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(rat_restrictions(amf_ue, OpenAPI_rat_type_NBIOT, OpenAPI_rat_type_WIRELINE, 0));

    /* what cannot be applied */
    CHECK(subscription_changes(REPLACE(MBSR "/mbsrLocationInfo/mbsrLocation/0", "{}")) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(subscription_changes(REPLACE(MBSR, "3")) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(subscription_changes("{\"op\":\"REPLACE\",\"path\":\"" MBSR "\"}") == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(!ogs_list_first(&gnb->sctp.write_queue));
    remove_ue(amf_ue);

    /* nothing for another UE */
    amf_ue = add_registered_ue(gnb, 1, false, ALLOWED);
    OGS_FSM_TRAN(&amf_ue->sm, gmm_state_registered);
    CHECK(subscription_changes("{\"op\":\"REMOVE\",\"path\":\"" MBSR "\"}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(!ogs_list_first(&gnb->sctp.write_queue));
    remove_ue(amf_ue);
}

static void smf_answers(amf_ue_t *amf_ue, amf_sess_t *sess, int status)
{
    ogs_sbi_message_t message;

    memset(&message, 0, sizeof(message));
    message.res_status = status;
    amf_nsmf_pdusession_handle_update_sm_context(
            amf_ue, ran_ue_find_by_id(amf_ue->ran_ue_id), sess, asked.state, &message);
}

/* TS 23.501 V19.9.0 clause 5.35A.4: “If a PDU session is used to provide OAM access for MBSR when it is not authorized but remains registered, the AMF of the MBSR (IAB-UE) may notify the SMF serving the PDU session for O&M access to trigger the release of the PDU Session.” */
static void test_management_session_is_released(amf_gnb_t *gnb)
{
    static const char *dnn[] = { "internet", "OAM2", "oam" };
    amf_ue_t *amf_ue = add_mbsr(gnb, 1, ALLOWED);
    amf_sess_t *sess[3];
    int i;

    CHECK(amf_self()->mbsr.num_of_management_dnn == 2);
    for (i = 0; i < 3; i++) {
        sess[i] = amf_sess_add(amf_ue, 5 + i);
        ogs_assert(sess[i]);
        sess[i]->dnn = ogs_strdup(dnn[i]);
        /* the last one is not in the SMF yet */
        if (i < 2)
            STORE_SESSION_CONTEXT(sess[i], "http://127.0.0.4:7777/nsmf-pdusession/v1/sm-contexts/1", "1");
    }
    memset(&asked, 0, sizeof(asked));
    amf_mbsr_check(amf_ue);
    CHECK(asked.count == 0);

    CHECK(subscription_changes("{\"op\":\"REMOVE\",\"path\":\"" MBSR "\"}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(command_sent(amf_ue, gnb, MBSR_NOT_AUTHORIZED));
    CHECK(asked.count == 1 && asked.psi == 6);
    CHECK(strstr(asked.body, "\"release\":true") && strstr(asked.body, "\"cause\":\"REL_DUE_TO_MBSR_NOT_AUTHORIZED\""));

    /* once, unless the SMF refuses it */
    smf_answers(amf_ue, sess[1], OGS_SBI_HTTP_STATUS_NO_CONTENT);
    amf_mbsr_check(amf_ue);
    CHECK(asked.count == 1);
    smf_answers(amf_ue, sess[1], OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK(!ogs_list_first(&gnb->sctp.write_queue));
    amf_mbsr_check(amf_ue);
    CHECK(asked.count == 2 && asked.psi == 6);
    CHECK(amf_nsmf_pdusession_handle_no_answer(amf_ue, ran_ue_find_by_id(amf_ue->ran_ue_id), sess[1], asked.state));
    amf_mbsr_check(amf_ue);
    CHECK(asked.count == 3);

    remove_ue(amf_ue);
    amf_ue = NULL;
}

static void test_change_waits_for_the_ue(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_mbsr(gnb, 1, ALLOWED);
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    gmm_configuration_update_command_param_t param;
    mbsr_state_e node, ue;

    /* another command has no answer yet */
    memset(&param, 0, sizeof(param));
    param.acknowledgement_requested = param.nitz = 1;
    CHECK(nas_5gs_send_configuration_update_command(amf_ue, &param) == OGS_OK);
    CHECK(sent(gnb, &node, &ue) == NGAP_ProcedureCode_id_DownlinkNASTransport && node == MBSR_NONE);
    CHECK(subscription_changes("{\"op\":\"REMOVE\",\"path\":\"" MBSR "\"}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(!ogs_list_first(&gnb->sctp.write_queue));
    CLEAR_AMF_UE_TIMER(amf_ue->t3555);
    wait_timers(gnb, 2000);
    CHECK(command_sent(amf_ue, gnb, MBSR_NOT_AUTHORIZED));

    /* in CM-IDLE until its next service request */
    amf_ue_deassociate_ran_ue(amf_ue, ran_ue);
    CHECK(subscription_changes(REPLACE(MBSR, ALLOWED)) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    wait_timers(gnb, 50);
    CHECK(!ogs_list_first(&gnb->sctp.write_queue));
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    CHECK(nas_5gs_send_service_accept(amf_ue) == OGS_OK);
    ogs_pkbuf_free(sent_to_gnb(gnb));
    CHECK(command_sent(amf_ue, gnb, MBSR_AUTHORIZED));

    remove_ue(amf_ue);
    /* with the context gone the timer has nobody */
    amf_mbsr_timer_expired(NULL);
}

static void test_change_with_a_time_restriction(amf_gnb_t *gnb)
{
    char text[512];
    char *start = ogs_sbi_gmtime_string(ogs_time_now() + ogs_time_from_msec(400));
    char *end = ogs_sbi_gmtime_string(ogs_time_now() + ogs_time_from_msec(900));
    amf_ue_t *amf_ue = NULL;

    snprintf(text, sizeof(text), "{\"mbsrOperationAllowedInd\":true,\"mbsrTimeInfo\":{\"mbsrTimeWindow\":["
            "{\"startTime\":\"%s\",\"endTime\":\"%s\"}]}}", start, end);
    amf_ue = add_mbsr(gnb, 1, text);
    CHECK(!amf_ue->mbsr.authorized);
    wait_timers(gnb, 2000);
    CHECK(ogs_time_now() >= time_of(start));
    CHECK(command_sent(amf_ue, gnb, MBSR_AUTHORIZED));
    wait_timers(gnb, 2000);
    CHECK(ogs_time_now() >= time_of(end));
    CHECK(command_sent(amf_ue, gnb, MBSR_NOT_AUTHORIZED));
    remove_ue(amf_ue);
    ogs_free(start);
    ogs_free(end);
}

/* The message of a gNB in \p pdu, with \p message and its IEs in \p ie */
#define NEW_MESSAGE(__oUTCOME, __mEMBER, __pROCEDURE, __nAME, __iES, __nUM) \
    NGAP_NGAP_PDU_t pdu; \
    NGAP_##__nAME##_t *message = CALLOC(1, sizeof(*message)); \
    NGAP_##__iES##_t *ie[__nUM]; \
    int num; \
    memset(&pdu, 0, sizeof(pdu)); \
    pdu.present = NGAP_NGAP_PDU_PR_##__mEMBER; \
    pdu.choice.__mEMBER = CALLOC(1, sizeof(*pdu.choice.__mEMBER)); \
    ogs_assert(message && pdu.choice.__mEMBER); \
    pdu.choice.__mEMBER->procedureCode = NGAP_ProcedureCode_id_##__pROCEDURE; \
    pdu.choice.__mEMBER->value.present = NGAP_##__oUTCOME##__value_PR_##__nAME; \
    pdu.choice.__mEMBER->value.choice.__nAME = message; \
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_##__nAME); \
    ogs_assert(message->protocolIEs); \
    for (num = 0; num < __nUM; num++) { \
        ie[num] = CALLOC(1, sizeof(*ie[num])); \
        ogs_assert(ie[num]); \
        ASN_SEQUENCE_ADD(message->protocolIEs, ie[num]); \
    }

#define NEW_IE(__nUM, __iES, __iD, __tYPE) \
    do { \
        ie[__nUM]->id = NGAP_ProtocolIE_ID_id_##__iD; \
        ie[__nUM]->value.present = NGAP_##__iES##__value_PR_##__tYPE; \
        ie[__nUM]->value.choice.__tYPE = CALLOC(1, sizeof(*ie[__nUM]->value.choice.__tYPE)); \
        ogs_assert(ie[__nUM]->value.choice.__tYPE); \
    } while (0)

#define NEW_UE_IES(__iES, __aMF_ID, __rAN_UE) \
    do { \
        NEW_IE(0, __iES, __aMF_ID, AMF_UE_NGAP_ID); \
        asn_uint642INTEGER(ie[0]->value.choice.AMF_UE_NGAP_ID, (__rAN_UE)->amf_ue_ngap_id); \
        NEW_IE(1, __iES, RAN_UE_NGAP_ID, RAN_UE_NGAP_ID); \
        *ie[1]->value.choice.RAN_UE_NGAP_ID = (__rAN_UE)->ran_ue_ngap_id; \
    } while (0)

static void release_request(amf_gnb_t *gnb, ran_ue_t *ran_ue, NGAP_Cause_PR group, long value)
{
    NEW_MESSAGE(InitiatingMessage, initiatingMessage, UEContextReleaseRequest, UEContextReleaseRequest,
            UEContextReleaseRequest_IEs, 3);

    NEW_UE_IES(UEContextReleaseRequest_IEs, AMF_UE_NGAP_ID, ran_ue);
    NEW_IE(2, UEContextReleaseRequest_IEs, Cause, Cause);
    ie[2]->value.choice.Cause->present = group;
    if (group == NGAP_Cause_PR_nas)
        ie[2]->value.choice.Cause->choice.nas = value;
    else
        ie[2]->value.choice.Cause->choice.radioNetwork = value;

    ngap_handle_ue_context_release_request(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

/* TS 23.501 V19.9.0 clause 5.35A.4: "the AMF sends the UE Context Modification message to NG-RAN with the authorization
 * indication as not authorized", and deregisters the MBSR when the node has moved its UEs or when time runs out */
static void test_change_is_told_with_a_deregistration(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_mbsr(gnb, 1, ALLOWED);
    mbsr_state_e node, ue;
    ogs_nas_5gmm_cause_t cause;

    amf_self()->mbsr.deregister_to_update = true;

    CHECK(subscription_changes("{\"op\":\"REMOVE\",\"path\":\"" MBSR "\"}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(sent(gnb, &node, &ue) == NGAP_ProcedureCode_id_UEContextModification);
    CHECK(node == MBSR_NOT_AUTHORIZED && ue == MBSR_NONE);
    /* nothing else goes ahead of the node */
    CHECK(subscription_changes(REPLACE(MBSR, ALLOWED)) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(!ogs_list_first(&gnb->sctp.write_queue));
    release_request(gnb, ran_ue_find_by_id(amf_ue->ran_ue_id), NGAP_Cause_PR_nas,
            NGAP_CauseNas_mobile_IAB_not_authorized);
    CHECK(deregistration_sent(gnb, &cause) == 1 && cause == 0);
    CLEAR_AMF_UE_TIMER(amf_ue->t3522);
    wait_timers(gnb, 1200);
    CHECK(!ogs_list_first(&gnb->sctp.write_queue));
    remove_ue(amf_ue);

    /* the node does not answer */
    amf_self()->mbsr.release_time = 1;
    amf_ue = add_mbsr(gnb, 1, ALLOWED);
    CHECK(subscription_changes(REPLACE(MBSR, "{}")) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(sent(gnb, &node, &ue) == NGAP_ProcedureCode_id_UEContextModification && node == MBSR_NOT_AUTHORIZED);
    wait_timers(gnb, 500);
    CHECK(!ogs_list_first(&gnb->sctp.write_queue));
    wait_timers(gnb, 1500);
    CHECK(deregistration_sent(gnb, &cause) == 1 && cause == 0);
    CLEAR_AMF_UE_TIMER(amf_ue->t3522);
    remove_ue(amf_ue);

    /* one that becomes authorized has no UEs: at once */
    amf_ue = add_mbsr(gnb, 1, NULL);
    CHECK(subscription_changes(REPLACE(MBSR, ALLOWED)) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(deregistration_sent(gnb, &cause) == 1 && cause == 0);
    CLEAR_AMF_UE_TIMER(amf_ue->t3522);
    remove_ue(amf_ue);
    amf_self()->mbsr.deregister_to_update = false;

    /* one that cannot stay as a UE does not register again */
    amf_self()->mbsr.reject_unauthorized = true;
    amf_ue = add_mbsr(gnb, 1, ALLOWED);
    CHECK(subscription_changes(REPLACE(MBSR, "{}")) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(sent(gnb, &node, &ue) == NGAP_ProcedureCode_id_UEContextModification && node == MBSR_NOT_AUTHORIZED);
    release_request(gnb, ran_ue_find_by_id(amf_ue->ran_ue_id), NGAP_Cause_PR_nas,
            NGAP_CauseNas_mobile_IAB_not_authorized);
    CHECK(deregistration_sent(gnb, &cause) == 0 && cause == OGS_5GMM_CAUSE_PLMN_NOT_ALLOWED);
    CLEAR_AMF_UE_TIMER(amf_ue->t3522);
    remove_ue(amf_ue);
    amf_self()->mbsr.reject_unauthorized = false;
}

/* Any deregistration of the network does the same */
static void test_deregistration_of_the_udm_waits_for_the_node(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_mbsr(gnb, 1, ALLOWED);
    mbsr_state_e node, ue;
    ogs_nas_5gmm_cause_t cause;

    amf_sbi_send_network_initiated_deregistration(
            amf_ue, OpenAPI_deregistration_reason_SUBSCRIPTION_WITHDRAWN, OGS_5GMM_CAUSE_5GS_SERVICES_NOT_ALLOWED);
    CHECK(sent(gnb, &node, &ue) == NGAP_ProcedureCode_id_UEContextModification && node == MBSR_NOT_AUTHORIZED);
    release_request(gnb, ran_ue_find_by_id(amf_ue->ran_ue_id), NGAP_Cause_PR_nas,
            NGAP_CauseNas_mobile_IAB_not_authorized);
    CHECK(deregistration_sent(gnb, &cause) == 0 && cause == OGS_5GMM_CAUSE_5GS_SERVICES_NOT_ALLOWED);
    CLEAR_AMF_UE_TIMER(amf_ue->t3522);
    remove_ue(amf_ue);

    /* one that is not authorized, at once */
    amf_ue = add_mbsr(gnb, 1, NULL);
    amf_sbi_send_network_initiated_deregistration(
            amf_ue, OpenAPI_deregistration_reason_SUBSCRIPTION_WITHDRAWN, OGS_5GMM_CAUSE_5GS_SERVICES_NOT_ALLOWED);
    CHECK(deregistration_sent(gnb, &cause) == 0);
    CLEAR_AMF_UE_TIMER(amf_ue->t3522);
    remove_ue(amf_ue);
}

/* === Handover without PDU sessions === */

static const uint8_t test_transfer[] = { 0x00, 0x01, 0x02 };

static void handover_required(amf_gnb_t *gnb, ran_ue_t *ran_ue, uint32_t target_gnb_id, int psi)
{
    NEW_MESSAGE(InitiatingMessage, initiatingMessage, HandoverPreparation, HandoverRequired, HandoverRequiredIEs, 7);
    NGAP_TargetRANNodeID_t *target = CALLOC(1, sizeof(*target));
    NGAP_PDUSessionResourceItemHORqd_t *item = CALLOC(1, sizeof(*item));

    ogs_assert(target && item);
    NEW_UE_IES(HandoverRequiredIEs, AMF_UE_NGAP_ID, ran_ue);
    NEW_IE(2, HandoverRequiredIEs, HandoverType, HandoverType);
    NEW_IE(3, HandoverRequiredIEs, Cause, Cause);
    ie[3]->value.choice.Cause->present = NGAP_Cause_PR_radioNetwork;
    NEW_IE(4, HandoverRequiredIEs, TargetID, TargetID);
    ie[4]->value.choice.TargetID->present = NGAP_TargetID_PR_targetRANNodeID;
    ie[4]->value.choice.TargetID->choice.targetRANNodeID = target;
    target->globalRANNodeID = CALLOC(1, sizeof(*target->globalRANNodeID));
    ogs_assert(target->globalRANNodeID);
    target->globalRANNodeID->present = NGAP_GlobalRANNodeID_PR_globalGNB_ID;
    target->globalRANNodeID->choice.globalGNB_ID = CALLOC(1, sizeof(NGAP_GlobalGNB_ID_t));
    ogs_assert(target->globalRANNodeID->choice.globalGNB_ID);
    target->globalRANNodeID->choice.globalGNB_ID->gNB_ID = CALLOC(1, sizeof(NGAP_GNB_ID_t));
    ogs_assert(target->globalRANNodeID->choice.globalGNB_ID->gNB_ID);
    ogs_ngap_uint32_to_GNB_ID(target_gnb_id, 22, target->globalRANNodeID->choice.globalGNB_ID->gNB_ID);
    NEW_IE(5, HandoverRequiredIEs, PDUSessionResourceListHORqd, PDUSessionResourceListHORqd);
    item->pDUSessionID = psi;
    ogs_asn_buffer_to_OCTET_STRING((void *)test_transfer, sizeof(test_transfer), &item->handoverRequiredTransfer);
    ASN_SEQUENCE_ADD(&ie[5]->value.choice.PDUSessionResourceListHORqd->list, item);
    NEW_IE(6, HandoverRequiredIEs, SourceToTarget_TransparentContainer, SourceToTarget_TransparentContainer);
    ogs_asn_buffer_to_OCTET_STRING((void *)"source", 6, ie[6]->value.choice.SourceToTarget_TransparentContainer);

    ngap_handle_handover_required(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

static void handover_request_ack(amf_gnb_t *gnb, ran_ue_t *target)
{
    NEW_MESSAGE(SuccessfulOutcome, successfulOutcome, HandoverResourceAllocation, HandoverRequestAcknowledge,
            HandoverRequestAcknowledgeIEs, 4);
    NGAP_PDUSessionResourceAdmittedItem_t *item = CALLOC(1, sizeof(*item));

    ogs_assert(item);
    target->ran_ue_ngap_id = 100;
    NEW_UE_IES(HandoverRequestAcknowledgeIEs, AMF_UE_NGAP_ID, target);
    NEW_IE(2, HandoverRequestAcknowledgeIEs, PDUSessionResourceAdmittedList, PDUSessionResourceAdmittedList);
    item->pDUSessionID = OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED;
    ogs_asn_buffer_to_OCTET_STRING(
            (void *)test_transfer, sizeof(test_transfer), &item->handoverRequestAcknowledgeTransfer);
    ASN_SEQUENCE_ADD(&ie[2]->value.choice.PDUSessionResourceAdmittedList->list, item);
    NEW_IE(3, HandoverRequestAcknowledgeIEs, TargetToSource_TransparentContainer, TargetToSource_TransparentContainer);
    ogs_asn_buffer_to_OCTET_STRING((void *)"target", 6, ie[3]->value.choice.TargetToSource_TransparentContainer);

    ngap_handle_handover_request_ack(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

static void handover_notify(amf_gnb_t *gnb, ran_ue_t *target)
{
    NEW_MESSAGE(InitiatingMessage, initiatingMessage, HandoverNotification, HandoverNotify, HandoverNotifyIEs, 3);

    NEW_UE_IES(HandoverNotifyIEs, AMF_UE_NGAP_ID, target);
    ie[2]->id = NGAP_ProtocolIE_ID_id_UserLocationInformation;
    ie[2]->value.present = NGAP_HandoverNotifyIEs__value_PR_UserLocationInformation;
    ie[2]->value.choice.UserLocationInformation = user_location(1);

    ngap_handle_handover_notification(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

static void handover_cancel(amf_gnb_t *gnb, ran_ue_t *source)
{
    NEW_MESSAGE(InitiatingMessage, initiatingMessage, HandoverCancel, HandoverCancel, HandoverCancelIEs, 3);

    NEW_UE_IES(HandoverCancelIEs, AMF_UE_NGAP_ID, source);
    NEW_IE(2, HandoverCancelIEs, Cause, Cause);
    ie[2]->value.choice.Cause->present = NGAP_Cause_PR_radioNetwork;

    ngap_handle_handover_cancel(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

static void path_switch_request(amf_gnb_t *gnb, ran_ue_t *ran_ue, int psi)
{
    NEW_MESSAGE(InitiatingMessage, initiatingMessage, PathSwitchRequest, PathSwitchRequest, PathSwitchRequestIEs, 5);
    NGAP_PDUSessionResourceToBeSwitchedDLItem_t *item = CALLOC(1, sizeof(*item));
    static const uint8_t algorithms[2];
    NGAP_UESecurityCapabilities_t *capabilities;

    ogs_assert(item);
    NEW_UE_IES(PathSwitchRequestIEs, SourceAMF_UE_NGAP_ID, ran_ue);
    ie[2]->id = NGAP_ProtocolIE_ID_id_UserLocationInformation;
    ie[2]->value.present = NGAP_PathSwitchRequestIEs__value_PR_UserLocationInformation;
    ie[2]->value.choice.UserLocationInformation = user_location(1);
    NEW_IE(3, PathSwitchRequestIEs, UESecurityCapabilities, UESecurityCapabilities);
    capabilities = ie[3]->value.choice.UESecurityCapabilities;
    ogs_asn_buffer_to_BIT_STRING((void *)algorithms, 2, 0, &capabilities->nRencryptionAlgorithms);
    ogs_asn_buffer_to_BIT_STRING((void *)algorithms, 2, 0, &capabilities->nRintegrityProtectionAlgorithms);
    ogs_asn_buffer_to_BIT_STRING((void *)algorithms, 2, 0, &capabilities->eUTRAencryptionAlgorithms);
    ogs_asn_buffer_to_BIT_STRING((void *)algorithms, 2, 0, &capabilities->eUTRAintegrityProtectionAlgorithms);
    NEW_IE(4, PathSwitchRequestIEs, PDUSessionResourceToBeSwitchedDLList, PDUSessionResourceToBeSwitchedDLList);
    item->pDUSessionID = psi;
    ogs_asn_buffer_to_OCTET_STRING((void *)test_transfer, sizeof(test_transfer), &item->pathSwitchRequestTransfer);
    ASN_SEQUENCE_ADD(&ie[4]->value.choice.PDUSessionResourceToBeSwitchedDLList->list, item);

    ngap_handle_path_switch_request(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

/* An MBSR with a NAS security context */
static amf_ue_t *add_secure_mbsr(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_mbsr(gnb, 1, ALLOWED);

    amf_ue->security_context_available = 1;
    amf_ue->mac_failed = 0;
    amf_ue->nas.ue.ksi = 0;
    amf_ue->ue_ambr.downlink = amf_ue->ue_ambr.uplink = 1000000;
    return amf_ue;
}

/* The only message sent to the gNB, a HANDOVER REQUEST: whether it has the PDU session of the HANDOVER REQUIRED and the
 * No PDU Session Indication */
static bool request_without_pdu_session(amf_gnb_t *gnb)
{
    ogs_pkbuf_t *pkbuf = sent_to_gnb(gnb);
    NGAP_HandoverRequest_t *request = NULL;
    ogs_ngap_message_t pdu;
    bool session = false, indication = false, ambr = false;
    int i;

    if (!pkbuf || ogs_list_first(&gnb->sctp.write_queue) || ogs_ngap_decode(&pdu, pkbuf) != OGS_OK)
        return false;
    CHECK(told_to_the_node(pkbuf) == MBSR_AUTHORIZED);
    if (pdu.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
            pdu.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_HandoverResourceAllocation)
        request = pdu.choice.initiatingMessage->value.choice.HandoverRequest;
    for (i = 0; request && i < OGS_ASN_LIST_COUNT(request->protocolIEs); i++) {
        NGAP_HandoverRequestIEs_t *ie = OGS_ASN_LIST_GET(request->protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_NoPDUSessionIndication) {
            indication = true;
        } else if (ie->id == NGAP_ProtocolIE_ID_id_UEAggregateMaximumBitRate) {
            ambr = true;
        } else if (ie->id == NGAP_ProtocolIE_ID_id_PDUSessionResourceSetupListHOReq) {
            NGAP_PDUSessionResourceSetupItemHOReq_t *item =
                ie->value.choice.PDUSessionResourceSetupListHOReq->list.array[0];

            session = ie->value.choice.PDUSessionResourceSetupListHOReq->list.count == 1 && item->pDUSessionID == 0 &&
                item->handoverRequestTransfer.size == sizeof(test_transfer) &&
                !memcmp(item->handoverRequestTransfer.buf, test_transfer, sizeof(test_transfer));
        }
    }
    ogs_ngap_free(&pdu);
    ogs_pkbuf_free(pkbuf);
    return session && indication && ambr;
}

/* TS 23.501 V19.9.0 clause 5.35A.3.4: "The AMF shall then perform the handover procedures as specified in clause
 * 4.9.1.3 of TS 23.502 [3] without involving any SMF" */
static void test_n2_handover_without_pdu_sessions(amf_gnb_t *gnb, amf_gnb_t *target_gnb)
{
    amf_ue_t *amf_ue = add_secure_mbsr(gnb);
    ran_ue_t *source = ran_ue_find_by_id(amf_ue->ran_ue_id), *target = NULL;
    uint8_t nhcc = amf_ue->nhcc;
    mbsr_state_e node, ue;

    handover_required(gnb, source, target_gnb->gnb_id, 0);
    CHECK(amf_ue->nhcc == (uint8_t)(nhcc + 1));
    CHECK(request_without_pdu_session(target_gnb));
    CHECK(!ogs_list_first(&gnb->sctp.write_queue));

    /* the source gives it up, before and after the target has released the UE */
    target = ran_ue_find_by_id(source->target_ue_id);
    ogs_assert(target);
    handover_cancel(gnb, source);
    CHECK(sent(target_gnb, &node, &ue) == NGAP_ProcedureCode_id_UEContextRelease);
    CHECK(!ogs_list_first(&gnb->sctp.write_queue));
    source_ue_deassociate_target_ue(target);
    ran_ue_remove(target);
    handover_cancel(gnb, source);
    CHECK(sent(gnb, &node, &ue) == NGAP_ProcedureCode_id_HandoverCancel);

    handover_required(gnb, source, target_gnb->gnb_id, 0);
    CHECK(request_without_pdu_session(target_gnb));
    target = ran_ue_find_by_id(source->target_ue_id);
    ogs_assert(target);
    handover_request_ack(target_gnb, target);
    CHECK(sent(gnb, &node, &ue) == NGAP_ProcedureCode_id_HandoverPreparation);
    CHECK(memmem(last_sent, last_sent_len, "target", 6));
    CHECK(!ogs_list_first(&target_gnb->sctp.write_queue));
    handover_notify(target_gnb, target);
    CHECK(amf_ue->ran_ue_id == target->id);
    /* the release of the source is delayed, and there is no error */
    CHECK(!ogs_list_first(&gnb->sctp.write_queue) && !ogs_list_first(&target_gnb->sctp.write_queue));

    source_ue_deassociate_target_ue(target);
    ran_ue_remove(source);
    remove_ue(amf_ue);
}

/* TS 23.501 V19.9.0 clause 5.35A.3.4: "it includes in the Path Switch Acknowledge towards the target NG-RAN dummy PDU
 * session information" */
static void test_xn_handover_without_pdu_sessions(amf_gnb_t *gnb, amf_gnb_t *target_gnb)
{
    amf_ue_t *amf_ue = add_secure_mbsr(gnb);
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    static const uint8_t list[] = { 0x00, 0x00, 0x00, 0x01, 0x00 };  /* PSI 0 and a transfer of one octet */
    mbsr_state_e node, ue;

    path_switch_request(target_gnb, ran_ue, 0);
    CHECK(sent(target_gnb, &node, &ue) == NGAP_ProcedureCode_id_PathSwitchRequest);
    CHECK(node == MBSR_AUTHORIZED);
    CHECK(memmem(last_sent, last_sent_len, list, sizeof(list)));
    CHECK(!ogs_list_first(&gnb->sctp.write_queue));
    remove_ue(amf_ue);
}

/* The PDU Session ID 0 is an error of the node of any other UE */
static void test_pdu_session_0_of_another_ue_is_an_error(amf_gnb_t *gnb, amf_gnb_t *target_gnb)
{
    mbsr_state_e node, ue;
    int i;

    for (i = 0; i < 2; i++) {
        amf_ue_t *amf_ue = add_secure_mbsr(gnb);
        ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id), *target = NULL;
        amf_sess_t *sess = amf_sess_add(amf_ue, 5);

        ogs_assert(sess);
        if (i == 0) {
            STORE_SESSION_CONTEXT(sess, "http://127.0.0.4:7777/nsmf-pdusession/v1/sm-contexts/1", "1");
        } else {
            amf_ue->mbsr.registered = false;
        }
        handover_required(gnb, ran_ue, target_gnb->gnb_id, 0);
        CHECK(sent(gnb, &node, &ue) == NGAP_ProcedureCode_id_ErrorIndication);
        CHECK(!ogs_list_first(&target_gnb->sctp.write_queue));
        target = ran_ue_find_by_id(ran_ue->target_ue_id);
        if (target) {
            source_ue_deassociate_target_ue(target);
            ran_ue_remove(target);
        }
        path_switch_request(target_gnb, ran_ue, 0);
        CHECK(sent(target_gnb, &node, &ue) == NGAP_ProcedureCode_id_ErrorIndication);
        remove_ue(amf_ue);
    }
}

static amf_gnb_t *add_gnb(uint16_t port)
{
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));
    amf_gnb_t *gnb = NULL;
    int i;

    ogs_assert(addr);
    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(port);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 2;
    gnb->num_of_supported_ta_list = 4;
    for (i = 0; i < 4; i++) {
        gnb->supported_ta_list[i].tac.v = i + 1;
        gnb->supported_ta_list[i].num_of_bplmn_list = 1;
        ogs_plmn_id_build(&gnb->supported_ta_list[i].bplmn_list[0].plmn_id, 999, 70, 2);
        gnb->supported_ta_list[i].bplmn_list[0].num_of_s_nssai = 1;
        gnb->supported_ta_list[i].bplmn_list[0].s_nssai[0].sst = 1;
        gnb->supported_ta_list[i].bplmn_list[0].s_nssai[0].sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    }
    return gnb;
}

int main(void)
{
    amf_gnb_t *gnb = NULL, *target_gnb = NULL;

    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }
    CHECK(amf_self()->mbsr.supported);

    gnb = add_gnb(1001);
    target_gnb = add_gnb(1002);
    amf_gnb_set_gnb_id(target_gnb, 2, 22);
    test_support_is_told_to_the_node();
    test_registration_tells_the_authorization(gnb);
    test_registration_is_rejected_if_configured(gnb);
    test_time_restrictions();
    test_an_invalid_area_code_is_refused();
    test_change_is_told_with_a_command(gnb);
    test_management_session_is_released(gnb);
    test_change_waits_for_the_ue(gnb);
    test_change_with_a_time_restriction(gnb);
    test_change_is_told_with_a_deregistration(gnb);
    test_deregistration_of_the_udm_waits_for_the_node(gnb);
    test_n2_handover_without_pdu_sessions(gnb, target_gnb);
    test_xn_handover_without_pdu_sessions(gnb, target_gnb);
    test_pdu_session_0_of_another_ue_is_an_error(gnb, target_gnb);

    amf_gnb_remove(gnb);
    amf_gnb_remove(target_gnb);
    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbsr: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
