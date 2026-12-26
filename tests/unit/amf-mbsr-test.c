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
static int sent(amf_gnb_t *gnb, mbsr_state_e *node, mbsr_state_e *ue)
{
    ogs_pkbuf_t *pkbuf = sent_to_gnb(gnb), *other = sent_to_gnb(gnb);
    ogs_ngap_message_t pdu;
    int procedure = -1;

    *node = *ue = MBSR_NONE;
    if (pkbuf && !other) {
        *node = told_to_the_node(pkbuf);
        *ue = told_to_the_ue(pkbuf);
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

/* === Registration of a UE === */

#define TEST_SUPI "imsi-999700000000001"
#define ALLOWED "{\"mbsrOperationAllowedInd\":true}"
#define ALLOWED_IN_TAC_1_AND_2 "{\"mbsrOperationAllowedInd\":true,\"mbsrLocationInfo\":{\"mbsrLocation\":[" \
    "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}," \
    "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000002\"}]}}"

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
    amf_gnb_t *gnb = NULL;

    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }
    CHECK(amf_self()->mbsr.supported);

    gnb = add_gnb(1001);
    test_support_is_told_to_the_node();
    test_registration_tells_the_authorization(gnb);
    test_registration_is_rejected_if_configured(gnb);
    test_time_restrictions();

    amf_gnb_remove(gnb);
    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbsr: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
