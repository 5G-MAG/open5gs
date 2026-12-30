/*
 * Unit tests of the target AMF of an N2 handover with AMF relocation (Namf_Communication_CreateUEContext) for an MBSR (a
 * mobile IAB-MT) that operates without PDU sessions: the UE context comes from the source AMF, the target AMF continues the
 * handover without involving any SMF, and the target NG-RAN node is told to ignore the dummy PDU session information.
 *
 * Case of board 84 (card 526): dc7c423a6f06 (shall), the sentence about the AMF that is reallocated during the handover.
 * The source AMF is played by the test (the request of the source AMF is handed to the handler, what the AMF answers is
 * caught by wrapping the sending of the response, ld --wrap) and the NG-RAN nodes are decoded from what the AMF queues.
 *
 * Self-contained (its own main): `meson test amf-mbsr-relocation`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "namf-handler.h"
#include "namf-reloc.h"
#include "ngap-handler.h"
#include "ngap-path.h"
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
    char dir[] = "/tmp/amf-mbsr-reloc-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbsr-relocation", "-c", path, NULL };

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

static const uint8_t dummy_transfer[] = { 0x00, 0x03, 0xd2, 0x04, 0x01, 0x6b };
static const uint8_t source_container[] = { 0x01, 0x02, 0x03, 0x04 };
static const uint8_t target_container[] = { 0x05, 0x06, 0x07, 0x08, 0x09 };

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
    ogs_asn_buffer_to_OCTET_STRING((void *)target_container, sizeof(target_container),
            ie->value.choice.TargetToSource_TransparentContainer);

    pkbuf = encode_and_decode(&pdu, &decoded);
    if (!pkbuf)
        return;
    ogs_pkbuf_free(pkbuf);
    ngap_handle_handover_request_ack(target, &decoded);
    ogs_ngap_free(&decoded);
}

/*
 * The streams of the source AMF: the answer of the handler is caught by wrapping the sending of the response. A stream is
 * open from the moment a handler is given it until the response is sent on it, as a stream of the SBI server is.
 */
#define NUM_STREAMS 64

typedef struct fake_stream_s {
    ogs_sbi_stream_common_t common;     /* must come first: the SBI code reads the stream as this */
    bool open;
    int status;                         /* of the response, 0 until there is one */
    char *content;
    size_t content_len;
    char *content_type;
    char *location;
} fake_stream_t;

static fake_stream_t streams[NUM_STREAMS];
static int num_streams;

static fake_stream_t *new_stream(void)
{
    fake_stream_t *stream;

    ogs_assert(num_streams < NUM_STREAMS);
    stream = &streams[num_streams];
    memset(stream, 0, sizeof(*stream));
    stream->common.id = ++num_streams;
    stream->common.server = ogs_list_first(&ogs_sbi_self()->server_list);
    ogs_assert(stream->common.server);
    stream->open = true;
    return stream;
}

static void stream_answered(fake_stream_t *stream, int status, const char *content, size_t content_len,
        const char *content_type, const char *location)
{
    stream->open = false;
    stream->status = status;
    ogs_free(stream->content);
    ogs_free(stream->content_type);
    ogs_free(stream->location);
    stream->content = NULL;
    stream->content_len = 0;
    if (content) {
        /* the body holds binary parts (an N2 container): kept as long as it is */
        stream->content = ogs_malloc(content_len + 1);
        memcpy(stream->content, content, content_len);
        stream->content[content_len] = '\0';
        stream->content_len = content_len;
    }
    stream->content_type = content_type ? ogs_strdup(content_type) : NULL;
    stream->location = location ? ogs_strdup(location) : NULL;
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    ogs_hash_t *headers = response->http.headers;

    stream_answered((fake_stream_t *)stream, response->status, response->http.content, response->http.content_length,
            headers ? ogs_hash_get(headers, OGS_SBI_CONTENT_TYPE, OGS_HASH_KEY_STRING) : NULL,
            headers ? ogs_hash_get(headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING) : NULL);
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)message; (void)title; (void)detail; (void)cause;
    stream_answered((fake_stream_t *)stream, status, NULL, 0, NULL, NULL);
    return true;
}

ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream)
{
    return ((fake_stream_t *)stream)->common.id;
}

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    if (id < 1 || id > (ogs_pool_id_t)num_streams || !streams[id - 1].open)
        return NULL;
    return &streams[id - 1];
}

/* The notification of the target AMF to the source AMF: caught, nobody listens at the N2 notification URI */
static char *notified, *notified_method, *notified_uri;
static int num_notified;

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    (void)client; (void)client_cb; (void)data;
    ogs_free(notified);
    ogs_free(notified_method);
    ogs_free(notified_uri);
    notified = request->http.content ? ogs_strdup(request->http.content) : NULL;
    notified_method = request->h.method ? ogs_strdup(request->h.method) : NULL;
    notified_uri = request->h.uri ? ogs_strdup(request->h.uri) : NULL;
    num_notified++;
    return true;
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

/* A HANDOVER FAILURE of \p gnb for the target UE */
static void receive_handover_failure(amf_gnb_t *gnb, uint64_t amf_ue_ngap_id)
{
    ogs_ngap_message_t pdu, decoded;
    NGAP_UnsuccessfulOutcome_t *unsuccessful;
    NGAP_HandoverFailure_t *message;
    NGAP_HandoverFailureIEs_t *ie;
    ogs_pkbuf_t *pkbuf;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_unsuccessfulOutcome;
    pdu.choice.unsuccessfulOutcome = ogs_calloc(1, sizeof(NGAP_UnsuccessfulOutcome_t));
    unsuccessful = pdu.choice.unsuccessfulOutcome;
    unsuccessful->procedureCode = NGAP_ProcedureCode_id_HandoverResourceAllocation;
    unsuccessful->criticality = NGAP_Criticality_reject;
    unsuccessful->value.present = NGAP_UnsuccessfulOutcome__value_PR_HandoverFailure;
    message = ogs_calloc(1, sizeof(*message));
    unsuccessful->value.choice.HandoverFailure = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_HandoverFailure);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_HandoverFailureIEs__value_PR_AMF_UE_NGAP_ID;
    ie->value.choice.AMF_UE_NGAP_ID = ogs_calloc(1, sizeof(NGAP_AMF_UE_NGAP_ID_t));
    asn_uint642INTEGER(ie->value.choice.AMF_UE_NGAP_ID, amf_ue_ngap_id);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(message->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_Cause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_HandoverFailureIEs__value_PR_Cause;
    ie->value.choice.Cause = ogs_calloc(1, sizeof(NGAP_Cause_t));
    ie->value.choice.Cause->present = NGAP_Cause_PR_radioNetwork;
    ie->value.choice.Cause->choice.radioNetwork = NGAP_CauseRadioNetwork_ho_target_not_allowed;

    pkbuf = encode_and_decode(&pdu, &decoded);
    if (!pkbuf)
        return;
    ogs_pkbuf_free(pkbuf);
    ngap_handle_handover_failure(gnb, &decoded);
    ogs_ngap_free(&decoded);
}

/*
 * The CreateUEContext request of the source AMF for the UE context of \p supi: the MBSR holds a security context, a slice and
 * the MBSR operation allowed indication (in the tracking area of the target NG-RAN node); the target NG-RAN node is the gNB
 * \p gnb_id. \p psi is the PDU session of the list (0, the dummy PDU session) and \p with_session the UE context holds a PDU
 * session. The security data are the key of the AMF and the next hop (hex digits, 32 octets each).
 */
#define HEX32 "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"

static fake_stream_t *create_ue_context(const char *supi, uint32_t gnb_id, int psi, bool with_session)
{
    char json_text[4096];
    cJSON *json;
    OpenAPI_ue_context_create_data_t *data;
    ogs_sbi_message_t recvmsg;
    fake_stream_t *stream = new_stream();
    ogs_pkbuf_t *container, *transfer;

    snprintf(json_text, sizeof(json_text),
        "{\"ueContext\":{\"supi\":\"%s\","
        "\"seafData\":{\"ngKsi\":{\"tsc\":\"NATIVE\",\"ksi\":1},\"keyAmf\":{\"keyType\":\"KAMF\",\"keyVal\":\"" HEX32 "\"},"
        "\"nh\":\"" HEX32 "\",\"ncc\":1},"
        "\"mmContextList\":[{\"accessType\":\"3GPP_ACCESS\",\"allowedNssai\":[{\"sst\":1}],"
        "\"ueSecurityCapability\":\"LgTgYAAA\"}],"
        "%s"
        "\"mbsrOperationAllowed\":{\"mbsrOperationAllowedInd\":true,"
        "\"mbsrLocationInfo\":{\"mbsrLocation\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}}},"
        "\"targetId\":{\"ranNodeId\":{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},"
        "\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"%06x\"}},"
        "\"tai\":{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}},"
        "\"sourceToTargetData\":{\"ngapIeType\":\"SRC_TO_TAR_CONTAINER\",\"ngapData\":{\"contentId\":\"src2tgt\"}},"
        "\"pduSessionList\":[{\"pduSessionId\":%d,"
        "\"n2InfoContent\":{\"ngapIeType\":\"HANDOVER_REQUIRED\",\"ngapData\":{\"contentId\":\"dummyTransfer\"}},"
        "\"sNssai\":{\"sst\":1}}],"
        "\"n2NotifyUri\":\"http://127.0.0.88:7777/n2-notify/1\"}",
        supi,
        with_session ? "\"sessionContextList\":[{\"pduSessionId\":5,\"smContextRef\":\"http://127.0.0.9:7777/sm/1\","
            "\"sNssai\":{\"sst\":1},\"dnn\":\"internet\",\"accessType\":\"3GPP_ACCESS\"}]," : "",
        gnb_id, psi);

    json = cJSON_Parse(json_text);
    CHECK(json != NULL);
    data = json ? OpenAPI_ue_context_create_data_parseFromJSON(json) : NULL;
    if (json)
        cJSON_Delete(json);
    CHECK(data != NULL);
    if (!data)
        return stream;

    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.UeContextCreateData = data;
    recvmsg.h.method = (char *)OGS_SBI_HTTP_METHOD_PUT;
    recvmsg.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_UE_CONTEXTS;
    recvmsg.h.resource.component[1] = (char *)supi;
    container = ogs_pkbuf_alloc(NULL, sizeof(source_container));
    ogs_pkbuf_put_data(container, source_container, sizeof(source_container));
    transfer = ogs_pkbuf_alloc(NULL, sizeof(dummy_transfer));
    ogs_pkbuf_put_data(transfer, dummy_transfer, sizeof(dummy_transfer));
    recvmsg.part[0].content_id = (char *)"src2tgt";
    recvmsg.part[0].pkbuf = container;
    recvmsg.part[1].content_id = (char *)"dummyTransfer";
    recvmsg.part[1].pkbuf = transfer;
    recvmsg.num_of_part = 2;

    amf_namf_comm_handle_create_ue_context((ogs_sbi_stream_t *)stream, &recvmsg);

    ogs_pkbuf_free(container);
    ogs_pkbuf_free(transfer);
    OpenAPI_ue_context_create_data_free(data);
    return stream;
}

/* The HANDOVER REQUEST that the AMF queued for \p gnb, with what it carries of the dummy PDU session of an MBSR */
typedef struct sent_request_s {
    bool found;
    bool dummy_item;
    bool no_pdu_session_indication;
    bool mobile_iab_authorized;
    bool container_as_given;
    int allowed_nssai;
    int nhcc;
} sent_request_t;

static void read_handover_request(amf_gnb_t *gnb, sent_request_t *out)
{
    ogs_ngap_message_t sent;
    NGAP_HandoverRequest_t *request;
    NGAP_HandoverRequestIEs_t *ie;
    int i;

    memset(out, 0, sizeof(*out));
    if (!take_sent(gnb, &sent))
        return;
    if (sent.present != NGAP_NGAP_PDU_PR_initiatingMessage ||
            sent.choice.initiatingMessage->procedureCode != NGAP_ProcedureCode_id_HandoverResourceAllocation) {
        ogs_ngap_free(&sent);
        return;
    }
    out->found = true;
    request = sent.choice.initiatingMessage->value.choice.HandoverRequest;
    for (i = 0; i < OGS_ASN_LIST_COUNT(request->protocolIEs); i++) {
        ie = OGS_ASN_LIST_GET(request->protocolIEs, i);
        if (ie->id == NGAP_ProtocolIE_ID_id_PDUSessionResourceSetupListHOReq) {
            NGAP_PDUSessionResourceSetupItemHOReq_t *item = (NGAP_PDUSessionResourceSetupItemHOReq_t *)
                ie->value.choice.PDUSessionResourceSetupListHOReq->list.array[0];

            out->dummy_item = ie->value.choice.PDUSessionResourceSetupListHOReq->list.count == 1 &&
                item->pDUSessionID == OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED &&
                item->handoverRequestTransfer.size == sizeof(dummy_transfer) &&
                memcmp(item->handoverRequestTransfer.buf, dummy_transfer, sizeof(dummy_transfer)) == 0;
        } else if (ie->id == NGAP_ProtocolIE_ID_id_MobileIAB_Authorized) {
            out->mobile_iab_authorized = *ie->value.choice.MobileIAB_Authorized == NGAP_MobileIAB_Authorized_authorized;
        } else if (ie->id == NGAP_ProtocolIE_ID_id_NoPDUSessionIndication) {
            out->no_pdu_session_indication = true;
        } else if (ie->id == NGAP_ProtocolIE_ID_id_SourceToTarget_TransparentContainer) {
            out->container_as_given = ie->value.choice.SourceToTarget_TransparentContainer->size ==
                    sizeof(source_container) &&
                memcmp(ie->value.choice.SourceToTarget_TransparentContainer->buf, source_container,
                    sizeof(source_container)) == 0;
        } else if (ie->id == NGAP_ProtocolIE_ID_id_AllowedNSSAI) {
            out->allowed_nssai = ie->value.choice.AllowedNSSAI->list.count;
        } else if (ie->id == NGAP_ProtocolIE_ID_id_SecurityContext) {
            out->nhcc = (int)ie->value.choice.SecurityContext->nextHopChainingCount;
        }
    }
    ogs_ngap_free(&sent);
}

static bool contains(const fake_stream_t *stream, const void *needle, size_t len)
{
    return stream->content && memmem(stream->content, stream->content_len, needle, len) != NULL;
}

/*
 * TS 23.501 V19.9.0 clause 5.35A.3.4: “If the AMF is reallocated during the handover, the target AMF checks whether the UE
 * context for the MBSR (IAB-UE) it receives from the source AMF includes any PDU sessions related information and if none is
 * detected, it continues the handover without involving any SMF and it includes in the Handover Request message towards the
 * target NG-RAN with an indication to cause the target NG-RAN to ignore the received PDU session information (No PDU Session
 * Indication IE defined in TS 38.413 [34]).”
 * TS 29.518 V19.8.0 clause 5.2.2.2.3.1: “On success, the target AMF shall respond with the status code "201 Created" if the
 * request is accepted, together with a HTTP Location header to provide the location of a newly created resource.”
 * TS 29.518 V19.8.0 clause 5.2.2.3.6.2: “the "notifyReason" attribute set to "HANDOVER_COMPLETED";”
 */
static void test_dc7c423a6f06_target_amf_continues_the_handover_of_an_mbsr_without_pdu_sessions(void)
{
    amf_gnb_t *target = add_gnb(0x200, 4202);
    sent_request_t request;
    amf_ue_t *amf_ue;
    ran_ue_t *target_ue;
    fake_stream_t *stream;
    ogs_ngap_message_t sent;
    cJSON *body, *created, *list;
    const char *supi = "imsi-999700000000091";

    target->sctp.type = SOCK_STREAM;

    /* the source AMF asks to create the UE context: the target NG-RAN node is asked, the source AMF has to wait */
    stream = create_ue_context(supi, 0x200, OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED, false);
    CHECK(stream->open);
    amf_ue = amf_ue_find_by_supi((char *)supi);
    CHECK(amf_ue != NULL);
    if (!amf_ue)
        return;

    /* no SMF is involved, the PDU session information is for the target NG-RAN node, which ignores it */
    read_handover_request(target, &request);
    CHECK(request.found);
    CHECK(request.dummy_item);
    CHECK(request.no_pdu_session_indication);
    CHECK(request.mobile_iab_authorized);
    CHECK(request.container_as_given);
    CHECK(request.allowed_nssai == 1);
    CHECK(request.nhcc == 2);
    CHECK(ogs_list_empty(&amf_ue->sess_list));

    /* the answer of the target NG-RAN node, whose admitted list the AMF ignores: 201 with the container of the target */
    target_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    CHECK(target_ue != NULL);
    if (!target_ue)
        return;
    receive_handover_request_ack(target, 77, target_ue->amf_ue_ngap_id, OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED);
    CHECK(!stream->open);
    CHECK(stream->status == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(stream->location && strstr(stream->location, "/namf-comm/v1/ue-contexts/imsi-999700000000091"));
    CHECK(stream->content_type && strstr(stream->content_type, "multipart/related"));
    CHECK(contains(stream, target_container, sizeof(target_container)));
    CHECK(stream->content && strstr(stream->content, "\"TAR_TO_SRC_CONTAINER\""));
    body = stream->content ? cJSON_Parse(strchr(stream->content, '{')) : NULL;
    created = body ? cJSON_GetObjectItem(cJSON_GetObjectItem(body, "ueContext"), "supi") : NULL;
    CHECK(created && cJSON_IsString(created) && !strcmp(created->valuestring, supi));
    list = body ? cJSON_GetObjectItem(body, "pduSessionList") : NULL;
    CHECK(list && cJSON_GetArraySize(list) == 1);
    CHECK(list && cJSON_GetObjectItem(cJSON_GetArrayItem(list, 0), "pduSessionId") &&
        cJSON_GetObjectItem(cJSON_GetArrayItem(list, 0), "pduSessionId")->valueint == 0);
    if (body)
        cJSON_Delete(body);
    /* the AMF does not answer the target NG-RAN node with anything */
    CHECK(!take_sent(target, &sent));

    /* the target NG-RAN node reports that the UE is there: the source AMF is notified that the handover is complete */
    receive_handover_notify(target, 77, target_ue->amf_ue_ngap_id);
    CHECK(num_notified == 1);
    CHECK(notified_method && !strcmp(notified_method, OGS_SBI_HTTP_METHOD_POST));
    CHECK(notified_uri && !strcmp(notified_uri, "http://127.0.0.88:7777/n2-notify/1"));
    CHECK(notified && strstr(notified, "\"HANDOVER_COMPLETED\""));
    CHECK(notified && strstr(notified, supi));
    CHECK(take_sent(target, &sent) == false);
    CHECK(amf_ue->nr_cgi.cell_id == 0x5678);
}

/*
 * TS 29.518 V19.8.0 clause 5.2.2.2.3.1: “On failure or redirection, one of the HTTP status code listed in Table 6.1.3.2.3.1-3
 * shall be returned.”
 */
static void test_dc7c423a6f06_target_amf_refuses_a_ue_context_with_pdu_sessions_and_a_failed_handover(void)
{
    amf_gnb_t *target = add_gnb(0x201, 4203);
    sent_request_t request;
    amf_ue_t *amf_ue;
    ran_ue_t *target_ue;
    fake_stream_t *stream;

    target->sctp.type = SOCK_STREAM;

    /* a UE context with a PDU session needs the SMF of the handover: the request is refused, nothing is created */
    stream = create_ue_context("imsi-999700000000092", 0x201, 5, true);
    CHECK(!stream->open);
    CHECK(stream->status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK(stream->content && strstr(stream->content, "HANDOVER_FAILURE"));
    CHECK(amf_ue_find_by_supi("imsi-999700000000092") == NULL);
    read_handover_request(target, &request);
    CHECK(!request.found);

    /* a target NG-RAN node that is not connected to the AMF */
    stream = create_ue_context("imsi-999700000000093", 0x7ff, OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED, false);
    CHECK(!stream->open);
    CHECK(stream->status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK(stream->content && strstr(stream->content, "HANDOVER_FAILURE"));
    CHECK(amf_ue_find_by_supi("imsi-999700000000093") == NULL);

    /* the target NG-RAN node does not accept the handover: the source AMF is told, the UE context is removed */
    stream = create_ue_context("imsi-999700000000094", 0x201, OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED, false);
    CHECK(stream->open);
    amf_ue = amf_ue_find_by_supi("imsi-999700000000094");
    CHECK(amf_ue != NULL);
    if (!amf_ue)
        return;
    target_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    CHECK(target_ue != NULL);
    if (!target_ue)
        return;
    receive_handover_failure(target, target_ue->amf_ue_ngap_id);
    CHECK(!stream->open);
    CHECK(stream->status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK(stream->content && strstr(stream->content, "HANDOVER_FAILURE"));
    CHECK(amf_ue_find_by_supi("imsi-999700000000094") == NULL);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_dc7c423a6f06_target_amf_continues_the_handover_of_an_mbsr_without_pdu_sessions();
    test_dc7c423a6f06_target_amf_refuses_a_ue_context_with_pdu_sessions_and_a_failed_handover();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbsr-relocation: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
