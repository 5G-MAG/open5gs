/*
 * Unit test of the Broadcast MBS session context of the AMF, through the handlers that serve it: the requests of the
 * consumer (Namf_MBSBroadcast_ContextCreate, ContextUpdate, ContextRelease, src/amf/namf-handler.c) and the NGAP messages
 * of the NG-RAN nodes (src/amf/ngap-handler.c).
 *
 * The consumer's streams are stand-ins (the handlers are given them, and what they answer is caught by wrapping the
 * sending of responses, ld --wrap); the NGAP messages the AMF sends are read from the write queue of the gNB they go to,
 * and those of the gNBs are encoded and decoded as on the wire before they reach the handler.
 *
 * Cases of board 84: edd8bcb6e7f9 (card 352, shall: one broadcast MBS session context per MBS session, or per MBS session and
 * Area Session ID), 52b548041781 (card 352, shall: the NID of the MBS Session ID of the request), 221644ed6b04 (card 352, shall:
 * the MBS session identifier of the response).
 *
 * Self-contained (its own main): `meson test amf-mbs-broadcast-handlers`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "event.h"
#include "amf-sm.h"
#include "namf-handler.h"
#include "ngap-handler.h"
#include "ngap-build.h"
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
    char dir[] = "/tmp/amf-mbs-broadcast-handlers-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbs-broadcast-handlers", "-c", path, NULL };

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

/*
 * The streams of the consumer. A stream is open from the moment a handler is given it until the response is sent on it, as
 * a stream of the SBI server is, and ogs_sbi_stream_find_by_id() finds it only then.
 */
#define NUM_STREAMS 64

typedef struct fake_stream_s {
    ogs_sbi_stream_common_t common;     /* must come first: the SBI code reads the stream as this */
    bool open;
    int status;                         /* of the response, 0 until there is one */
    char *content;
    char *content_type;
    char *location;
    char *title;                        /* of the ProblemDetails of a failure */
    char *detail;
    char *cause;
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

static void stream_free_strings(fake_stream_t *stream)
{
    ogs_free(stream->content);
    ogs_free(stream->content_type);
    ogs_free(stream->location);
    ogs_free(stream->title);
    ogs_free(stream->detail);
    ogs_free(stream->cause);
    stream->content = stream->content_type = stream->location = stream->title = stream->detail = stream->cause = NULL;
}

static void stream_answered(fake_stream_t *stream, int status, const char *content, const char *content_type,
        const char *location, const char *title, const char *detail, const char *cause)
{
    stream->open = false;
    stream->status = status;
    stream_free_strings(stream);
    stream->content = content ? ogs_strdup(content) : NULL;
    stream->content_type = content_type ? ogs_strdup(content_type) : NULL;
    stream->location = location ? ogs_strdup(location) : NULL;
    stream->title = title ? ogs_strdup(title) : NULL;
    stream->detail = detail ? ogs_strdup(detail) : NULL;
    stream->cause = cause ? ogs_strdup(cause) : NULL;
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

    stream_answered((fake_stream_t *)stream, response->status, response->http.content,
            headers ? ogs_hash_get(headers, OGS_SBI_CONTENT_TYPE, OGS_HASH_KEY_STRING) : NULL,
            headers ? ogs_hash_get(headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING) : NULL, NULL, NULL, NULL);
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)message;
    stream_answered((fake_stream_t *)stream, status, NULL, NULL, NULL, title, detail, cause);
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

/* The notifications of the AMF to the consumer: caught, nobody listens at the notifyUri */
#define NUM_NOTIFIED 32
static char *notified[NUM_NOTIFIED];
static int num_notified;

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    (void)client;
    (void)client_cb;
    (void)data;
    if (num_notified < NUM_NOTIFIED)
        notified[num_notified++] = ogs_strdup(request->http.content ? request->http.content : "");
    return true;
}

/*
 * An NG-RAN node connected to the AMF, with its own association and gNB ID, that has completed NG Setup and serves the
 * TACs (in the PLMN of the AMF)
 */
static amf_gnb_t *add_gnb(const uint32_t *tacs, int num_tacs)
{
    static uint32_t next_gnb_id = 0x100;
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));
    uint32_t gnb_id = next_gnb_id++;
    amf_gnb_t *gnb;
    int i;

    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(3000 + gnb_id);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 2;
    ogs_plmn_id_build(&gnb->plmn_id, 999, 70, 2);
    CHECK(amf_gnb_set_gnb_id(gnb, gnb_id, 22) == OGS_OK);
    gnb->gnb_id_bit_length = 22;
    gnb->gnb_id_buf[0] = (gnb_id << 2) >> 16;
    gnb->gnb_id_buf[1] = (gnb_id << 2) >> 8;
    gnb->gnb_id_buf[2] = (gnb_id << 2);
    gnb->state.ng_setup_success = true;
    gnb->num_of_supported_ta_list = num_tacs;
    for (i = 0; i < num_tacs; i++) {
        char hex[8];

        snprintf(hex, sizeof(hex), "%06x", tacs[i]);
        gnb->supported_ta_list[i].tac = ogs_uint24_from_string_hexadecimal(hex);
        gnb->supported_ta_list[i].num_of_bplmn_list = 1;
        ogs_plmn_id_build(&gnb->supported_ta_list[i].bplmn_list[0].plmn_id, 999, 70, 2);
    }
    return gnb;
}

/* What an NGAP message of the AMF to a gNB is: the procedure, and the MBS Session ID it names */
typedef struct sent_s {
    int procedure;
    bool initiating;
    bool unsuccessful;                  /* an unsuccessful outcome of a procedure of the gNB */
    bool has_session_id;
    char service_id[8];
    bool has_nid;
    char nid[16];
} sent_t;

#define NUM_SENT 8

/* One MBS Session ID IE: the TMGI, and the NID if there is one (11 hexadecimal digits of the 44 bits) */
static void read_session_id(const NGAP_MBS_SessionID_t *id, sent_t *out)
{
    ogs_tmgi_t tmgi;
    int i;

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_ngap_ASN_to_5gs_tmgi((NGAP_TMGI_t *)&id->tMGI, &tmgi);
    out->has_session_id = true;
    snprintf(out->service_id, sizeof(out->service_id), "%s", tmgi.mbs_service_id);
    ogs_free(tmgi.mbs_service_id);
    if (id->nID) {
        out->has_nid = true;
        for (i = 0; i < 11; i++) {
            int shift = 4 - 4 * (i % 2);
            unsigned byte = id->nID->buf[i / 2];

            snprintf(&out->nid[i], 2, "%X", (byte >> shift) & 0xf);
        }
        out->nid[11] = '\0';
    }
}

/*
 * The messages that the AMF has sent to \p gnb since the last call, decoded (up to NUM_SENT of them), which are then
 * taken off its write queue. Returns how many there were.
 */
static int take_sent(amf_gnb_t *gnb, sent_t *out)
{
    ogs_pkbuf_t *pkbuf, *next;
    int count = 0;

    memset(out, 0, NUM_SENT * sizeof(*out));
    ogs_list_for_each_safe(&gnb->sctp.write_queue, next, pkbuf) {
        ogs_ngap_message_t pdu;
        sent_t *s = &out[count < NUM_SENT ? count : NUM_SENT - 1];
        int i;

        ogs_list_remove(&gnb->sctp.write_queue, pkbuf);
        memset(&pdu, 0, sizeof(pdu));
        if (ogs_ngap_decode(&pdu, pkbuf) == OGS_OK) {
            if (pdu.present == NGAP_NGAP_PDU_PR_initiatingMessage) {
                NGAP_InitiatingMessage_t *m = pdu.choice.initiatingMessage;

                s->initiating = true;
                s->procedure = m->procedureCode;
                if (m->value.present == NGAP_InitiatingMessage__value_PR_BroadcastSessionSetupRequest) {
                    NGAP_BroadcastSessionSetupRequest_t *r = m->value.choice.BroadcastSessionSetupRequest;

                    for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
                        NGAP_BroadcastSessionSetupRequestIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

                        if (ie->value.present == NGAP_BroadcastSessionSetupRequestIEs__value_PR_MBS_SessionID)
                            read_session_id(ie->value.choice.MBS_SessionID, s);
                    }
                } else if (m->value.present == NGAP_InitiatingMessage__value_PR_BroadcastSessionReleaseRequest) {
                    NGAP_BroadcastSessionReleaseRequest_t *r = m->value.choice.BroadcastSessionReleaseRequest;

                    for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
                        NGAP_BroadcastSessionReleaseRequestIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

                        if (ie->value.present == NGAP_BroadcastSessionReleaseRequestIEs__value_PR_MBS_SessionID)
                            read_session_id(ie->value.choice.MBS_SessionID, s);
                    }
                }
            }
            else if (pdu.present == NGAP_NGAP_PDU_PR_unsuccessfulOutcome) {
                NGAP_UnsuccessfulOutcome_t *m = pdu.choice.unsuccessfulOutcome;

                s->unsuccessful = true;
                s->procedure = m->procedureCode;
                if (m->value.present == NGAP_UnsuccessfulOutcome__value_PR_BroadcastSessionTransportFailure) {
                    NGAP_BroadcastSessionTransportFailure_t *r = m->value.choice.BroadcastSessionTransportFailure;

                    for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
                        NGAP_BroadcastSessionTransportFailureIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

                        if (ie->value.present == NGAP_BroadcastSessionTransportFailureIEs__value_PR_MBS_SessionID)
                            read_session_id(ie->value.choice.MBS_SessionID, s);
                    }
                }
            }
            ogs_ngap_free(&pdu);
        }
        ogs_pkbuf_free(pkbuf);
        count++;
    }
    return count > NUM_SENT ? NUM_SENT : count;
}

/* What a gNB sends in answer to a Broadcast Session Setup or Release Request of the MBS session (TMGI, and NID if any) */
static void set_session_id(NGAP_MBS_SessionID_t *id, const char *service_id, const char *nid)
{
    ogs_tmgi_t tmgi;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)service_id;
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    ogs_ngap_5gs_tmgi_to_ASN(&tmgi, &id->tMGI);
    if (nid) {
        int i;

        id->nID = ogs_calloc(1, sizeof(*id->nID));
        id->nID->buf = ogs_calloc(6, 1);
        id->nID->size = 6;
        id->nID->bits_unused = 4;
        for (i = 0; i < 11; i++) {
            unsigned digit = (unsigned)strtoul((char[]){ nid[i], 0 }, NULL, 16);

            id->nID->buf[i / 2] |= (i % 2) ? digit : digit << 4;
        }
    }
}

static void deliver(ogs_ngap_message_t *pdu, amf_gnb_t *gnb, void (*handler)(amf_gnb_t *, ogs_ngap_message_t *))
{
    ogs_ngap_message_t decoded;
    ogs_pkbuf_t *pkbuf = ogs_ngap_encode(pdu);

    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return;
    memset(&decoded, 0, sizeof(decoded));
    CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);
    handler(gnb, &decoded);
    ogs_ngap_free(&decoded);
}

/* BROADCAST SESSION SETUP RESPONSE of the gNB, with a Response Transfer opaque to the AMF */
static void gnb_sends_setup_response(amf_gnb_t *gnb, const char *service_id, const char *nid)
{
    static const uint8_t transfer[] = { 0x00, 0x01, 0x02 };
    ogs_ngap_message_t pdu;
    NGAP_SuccessfulOutcome_t *outcome;
    NGAP_BroadcastSessionSetupResponse_t *response;
    NGAP_BroadcastSessionSetupResponseIEs_t *ie;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome = outcome = ogs_calloc(1, sizeof(*outcome));
    outcome->procedureCode = NGAP_ProcedureCode_id_BroadcastSessionSetup;
    outcome->criticality = NGAP_Criticality_reject;
    outcome->value.present = NGAP_SuccessfulOutcome__value_PR_BroadcastSessionSetupResponse;
    response = ogs_calloc(1, sizeof(*response));
    outcome->value.choice.BroadcastSessionSetupResponse = response;
    response->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_BroadcastSessionSetupResponse);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(response->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_BroadcastSessionSetupResponseIEs__value_PR_MBS_SessionID;
    ie->value.choice.MBS_SessionID = ogs_calloc(1, sizeof(NGAP_MBS_SessionID_t));
    set_session_id(ie->value.choice.MBS_SessionID, service_id, nid);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(response->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_MBSSessionSetupResponseTransfer;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present =
        NGAP_BroadcastSessionSetupResponseIEs__value_PR_OCTET_STRING_CONTAINING_MBSSessionSetupOrModResponseTransfer_;
    ogs_asn_buffer_to_OCTET_STRING((void *)transfer, sizeof(transfer),
            &ie->value.choice.OCTET_STRING_CONTAINING_MBSSessionSetupOrModResponseTransfer_);

    deliver(&pdu, gnb, ngap_handle_broadcast_session_setup_response);
}

/* BROADCAST SESSION MODIFICATION RESPONSE of the gNB, with a Response Transfer opaque to the AMF if \p transfer */
static void gnb_sends_modification_response(amf_gnb_t *gnb, const char *service_id, const char *nid, bool transfer)
{
    static const uint8_t octets[] = { 0x00, 0x01, 0x02 };
    ogs_ngap_message_t pdu;
    NGAP_SuccessfulOutcome_t *outcome;
    NGAP_BroadcastSessionModificationResponse_t *response;
    NGAP_BroadcastSessionModificationResponseIEs_t *ie;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome = outcome = ogs_calloc(1, sizeof(*outcome));
    outcome->procedureCode = NGAP_ProcedureCode_id_BroadcastSessionModification;
    outcome->criticality = NGAP_Criticality_reject;
    outcome->value.present = NGAP_SuccessfulOutcome__value_PR_BroadcastSessionModificationResponse;
    response = ogs_calloc(1, sizeof(*response));
    outcome->value.choice.BroadcastSessionModificationResponse = response;
    response->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_BroadcastSessionModificationResponse);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(response->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_BroadcastSessionModificationResponseIEs__value_PR_MBS_SessionID;
    ie->value.choice.MBS_SessionID = ogs_calloc(1, sizeof(NGAP_MBS_SessionID_t));
    set_session_id(ie->value.choice.MBS_SessionID, service_id, nid);

    if (transfer) {
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(response->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBSSessionModificationResponseTransfer;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present =
            NGAP_BroadcastSessionModificationResponseIEs__value_PR_OCTET_STRING_CONTAINING_MBSSessionSetupOrModResponseTransfer_;
        ogs_asn_buffer_to_OCTET_STRING((void *)octets, sizeof(octets),
                &ie->value.choice.OCTET_STRING_CONTAINING_MBSSessionSetupOrModResponseTransfer_);
    }

    deliver(&pdu, gnb, ngap_handle_broadcast_session_modification_response);
}

/* BROADCAST SESSION RELEASE RESPONSE of the gNB */
static void gnb_sends_release_response(amf_gnb_t *gnb, const char *service_id, const char *nid)
{
    ogs_ngap_message_t pdu;
    NGAP_SuccessfulOutcome_t *outcome;
    NGAP_BroadcastSessionReleaseResponse_t *response;
    NGAP_BroadcastSessionReleaseResponseIEs_t *ie;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome = outcome = ogs_calloc(1, sizeof(*outcome));
    outcome->procedureCode = NGAP_ProcedureCode_id_BroadcastSessionRelease;
    outcome->criticality = NGAP_Criticality_reject;
    outcome->value.present = NGAP_SuccessfulOutcome__value_PR_BroadcastSessionReleaseResponse;
    response = ogs_calloc(1, sizeof(*response));
    outcome->value.choice.BroadcastSessionReleaseResponse = response;
    response->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_BroadcastSessionReleaseResponse);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(response->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_BroadcastSessionReleaseResponseIEs__value_PR_MBS_SessionID;
    ie->value.choice.MBS_SessionID = ogs_calloc(1, sizeof(NGAP_MBS_SessionID_t));
    set_session_id(ie->value.choice.MBS_SessionID, service_id, nid);

    deliver(&pdu, gnb, ngap_handle_broadcast_session_release_response);
}

/* BROADCAST SESSION TRANSPORT REQUEST of the gNB, with a Broadcast Transport Request Transfer opaque to the AMF */
static void gnb_sends_transport_request(amf_gnb_t *gnb, const char *service_id, const char *nid)
{
    static const uint8_t transfer[] = { 0x00, 0x01, 0x02 };
    ogs_ngap_message_t pdu;
    NGAP_InitiatingMessage_t *initiating;
    NGAP_BroadcastSessionTransportRequest_t *request;
    NGAP_BroadcastSessionTransportRequestIEs_t *ie;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = initiating = ogs_calloc(1, sizeof(*initiating));
    initiating->procedureCode = NGAP_ProcedureCode_id_BroadcastSessionTransport;
    initiating->criticality = NGAP_Criticality_reject;
    initiating->value.present = NGAP_InitiatingMessage__value_PR_BroadcastSessionTransportRequest;
    request = ogs_calloc(1, sizeof(*request));
    initiating->value.choice.BroadcastSessionTransportRequest = request;
    request->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_BroadcastSessionTransportRequest);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(request->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_BroadcastSessionTransportRequestIEs__value_PR_MBS_SessionID;
    ie->value.choice.MBS_SessionID = ogs_calloc(1, sizeof(NGAP_MBS_SessionID_t));
    set_session_id(ie->value.choice.MBS_SessionID, service_id, nid);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(request->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_BroadcastTransportRequestTransfer;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present =
        NGAP_BroadcastSessionTransportRequestIEs__value_PR_OCTET_STRING_CONTAINING_BroadcastTransportRequestTransfer_;
    ogs_asn_buffer_to_OCTET_STRING((void *)transfer, sizeof(transfer),
            &ie->value.choice.OCTET_STRING_CONTAINING_BroadcastTransportRequestTransfer_);

    deliver(&pdu, gnb, ngap_handle_broadcast_session_transport_request);
}

/*
 * A ContextCreate request of the consumer, as the SBI server hands it to the handler: ContextCreateReqData parsed from JSON
 * and the N2 MBS Session Management container as the second part of the multipart message. \p areas are the Area Session IDs,
 * each with the TAC of its MBS service area in \p tacs; with none the request is for a location independent session, whose
 * mbsServiceArea is the TAI of \p tacs[0].
 */
static char *create_json(const char *service_id, const char *nid, const int *areas, const uint32_t *tacs, int num_areas)
{
    char *json = ogs_msprintf("{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\","
            "\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}%s%s%s},",
            service_id, nid ? ",\"nid\":\"" : "", nid ? nid : "", nid ? "\"" : "");
    char *next;
    int i;

    if (num_areas == 0) {
        next = ogs_msprintf("%s\"mbsServiceArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},"
                "\"tac\":\"%06x\"}]},", json, tacs[0]);
        ogs_free(json);
        json = next;
    } else {
        next = ogs_msprintf("%s\"mbsServiceAreaInfoList\":[", json);
        ogs_free(json);
        json = next;
        for (i = 0; i < num_areas; i++) {
            next = ogs_msprintf("%s%s{\"areaSessionId\":%d,\"mbsServiceArea\":{\"taiList\":[{\"plmnId\":"
                    "{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"%06x\"}]}}", json, i ? "," : "", areas[i], tacs[i]);
            ogs_free(json);
            json = next;
        }
        next = ogs_msprintf("%s],", json);
        ogs_free(json);
        json = next;
    }
    next = ogs_msprintf("%s\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_REQ\",\"ngapData\":{\"contentId\":\"n2\"}},"
            "\"notifyUri\":\"http://127.0.0.9:7777/notify\",\"snssai\":{\"sst\":1}}", json);
    ogs_free(json);
    return next;
}

/* ContextCreate handled: the stream the consumer's request came on, and what the handler returned */
static bool last_create_ok;

static fake_stream_t *context_create(const char *service_id, const char *nid, const int *areas, const uint32_t *tacs,
        int num_areas)
{
    static const uint8_t container[] = { 0x00, 0x01, 0x02, 0x03 };
    fake_stream_t *stream = new_stream();
    ogs_sbi_message_t recvmsg;
    char *json = create_json(service_id, nid, areas, tacs, num_areas);
    cJSON *body = cJSON_Parse(json);
    OpenAPI_context_create_req_data_t *data = body ? OpenAPI_context_create_req_data_parseFromJSON(body) : NULL;
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, sizeof(container));

    CHECK(data != NULL);
    ogs_free(json);
    if (body)
        cJSON_Delete(body);
    ogs_pkbuf_put_data(pkbuf, container, sizeof(container));

    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.ContextCreateReqData = data;
    recvmsg.num_of_part = 1;
    recvmsg.part[0].content_id = (char *)"n2";
    recvmsg.part[0].pkbuf = pkbuf;
    last_create_ok = data && amf_namf_handle_mbs_broadcast_context_create((ogs_sbi_stream_t *)stream, &recvmsg);

    if (data)
        OpenAPI_context_create_req_data_free(data);
    ogs_pkbuf_free(pkbuf);
    return stream;
}

/* ContextRelease handled: the consumer's DELETE of the context \p ref */
static fake_stream_t *context_release(const char *ref)
{
    fake_stream_t *stream = new_stream();
    ogs_sbi_message_t recvmsg;

    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.h.resource.component[1] = (char *)ref;
    amf_namf_handle_mbs_broadcast_context_delete((ogs_sbi_stream_t *)stream, &recvmsg);
    return stream;
}

/* ContextUpdate handled: the consumer's POST to the context \p ref, with ContextUpdateReqData of \p json alone */
static fake_stream_t *context_update(const char *ref, const char *json)
{
    fake_stream_t *stream = new_stream();
    ogs_sbi_message_t recvmsg;
    cJSON *body = cJSON_Parse(json);
    OpenAPI_context_update_req_data_t *data = body ? OpenAPI_context_update_req_data_parseFromJSON(body) : NULL;

    CHECK(data != NULL);
    if (body)
        cJSON_Delete(body);
    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.ContextUpdateReqData = data;
    recvmsg.h.resource.component[1] = (char *)ref;
    amf_namf_handle_mbs_broadcast_context_update((ogs_sbi_stream_t *)stream, &recvmsg);
    if (data)
        OpenAPI_context_update_req_data_free(data);
    return stream;
}

/* The mbsContextRef that the 201 Created of \p stream names in its Location header, "" if it has none */
static const char *ref_of(const fake_stream_t *stream)
{
    const char *slash = stream->location ? strrchr(stream->location, '/') : NULL;

    return slash ? slash + 1 : "";
}

static int num_contexts(void)
{
    return ogs_list_count(&amf_self()->amf_mbs_context_list);
}

/*
 * A request of the consumer as the SBI server hands it to the AMF, and the AMF's state machine takes it: the method, the
 * path below /namf-mbs-bc/v1, and the body, as multipart/related with the N2 MBS Session Management container as its
 * binary part ("n2") if \p with_n2, as JSON alone if not, none if \p json is NULL. The stream the response goes on is
 * returned.
 */
static fake_stream_t *consumer_sends(const char *method, const char *path, const char *json, bool with_n2)
{
    static const char boundary[] = "=-test-boundary";
    static const uint8_t container[] = { 0x00, 0x01, 0x02, 0x03 };
    fake_stream_t *stream = new_stream();
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    amf_event_t e;
    ogs_fsm_t fsm;

    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_msprintf("/namf-mbs-bc/v1%s", path);
    if (json && with_n2) {
        char *head = ogs_msprintf("--%s\r\nContent-Type: application/json\r\n\r\n%s\r\n--%s\r\n"
                "Content-Id: n2\r\nContent-Type: application/vnd.3gpp.ngap\r\n\r\n", boundary, json, boundary);
        char *tail = ogs_msprintf("\r\n--%s--\r\n", boundary);
        size_t head_len = strlen(head), tail_len = strlen(tail);
        char *content_type = ogs_msprintf("multipart/related; type=\"application/json\"; boundary=\"%s\"", boundary);

        request->http.content = ogs_malloc(head_len + sizeof(container) + tail_len + 1);
        memcpy(request->http.content, head, head_len);
        memcpy(request->http.content + head_len, container, sizeof(container));
        memcpy(request->http.content + head_len + sizeof(container), tail, tail_len + 1);
        request->http.content_length = head_len + sizeof(container) + tail_len;
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, content_type);
        ogs_free(head);
        ogs_free(tail);
        ogs_free(content_type);
    } else if (json) {
        request->http.content = ogs_strdup(json);
        request->http.content_length = strlen(json);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }

    memset(&e, 0, sizeof(e));
    memset(&fsm, 0, sizeof(fsm));
    e.h.id = OGS_EVENT_SBI_SERVER;
    e.h.sbi.request = request;
    e.h.sbi.data = OGS_UINT_TO_POINTER(stream->common.id);
    amf_state_operational(&fsm, &e);
    ogs_sbi_request_free(request);
    return stream;
}

/* Every context and every notification the earlier test left is gone */
static void reset(void)
{
    amf_mbs_context_t *ctx, *next;
    amf_gnb_t *gnb;
    sent_t sent[NUM_SENT];
    int i;

    ogs_list_for_each_safe(&amf_self()->amf_mbs_context_list, next, ctx)
        amf_mbs_context_remove(ctx);
    ogs_list_for_each(&amf_self()->gnb_list, gnb) {
        take_sent(gnb, sent);
        /* the nodes of an earlier test take no session of this one */
        gnb->state.ng_setup_success = false;
    }
    for (i = 0; i < num_notified; i++) {
        ogs_free(notified[i]);
        notified[i] = NULL;
    }
    num_notified = 0;
    for (i = 0; i < num_streams; i++) {
        streams[i].open = false;
        stream_free_strings(&streams[i]);
    }
    num_streams = 0;
}

/* The TAC of the MBS service area of each test: one per NG-RAN node, so that a node takes the contexts of its own area */
#define TAC_A 1
#define TAC_B 2

/* Fills the stack below its caller with a pattern that is no pointer, so that what a handler reads of its own frame before it is
 * written is not the zero of a fresh stack */
static void __attribute__((noinline)) dirty_stack(void)
{
    volatile char pattern[65536];
    size_t i;

    for (i = 0; i < sizeof(pattern); i++)
        pattern[i] = 'A';
}

/*
 * The TMGI of a ContextCreate request is the MBS Service ID and the PLMN ID of type Tmgi, TS 29.571 V19.8.0 clause 5.9.4.2:
 * "MBS Service ID consisting of a 6-digit fixed-length hexadecimal number between 000000 and FFFFFF." It carries no expiration
 * time: the context that the AMF makes of it holds none, and does not read one from the stack of the handler.
 */
static void test_context_create_keeps_no_expiration_time_for_a_tmgi_that_has_none(void)
{
    const uint32_t tac_a = TAC_A;
    ogs_tmgi_t tmgi;
    amf_mbs_context_t *ctx;

    reset();
    add_gnb(&tac_a, 1);
    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)"000001";
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);

    dirty_stack();
    context_create("000001", NULL, NULL, &tac_a, 0);
    CHECK(last_create_ok);
    ctx = amf_mbs_context_find_by_tmgi(&tmgi);
    CHECK(ctx != NULL);
    CHECK(ctx && ctx->tmgi.expiration_time == NULL);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: "There shall be only one broadcast MBS session context per MBS session, or per MBS
 * session and Area Session ID for an MBS session with Location dependent Broadcast service."
 * Two ContextCreate requests of one TMGI, for two Area Session IDs, make two contexts: the second does not replace the
 * first, which stays as it was (its request outstanding at its NG-RAN node, nothing released), and each NG-RAN node
 * answers the request of its own area.
 */
static void test_edd8bcb6e7f9_second_area_session_id_makes_a_second_context(void)
{
    const int area_1 = 1, area_2 = 2;
    const uint32_t tac_a = TAC_A, tac_b = TAC_B;
    amf_gnb_t *a, *b;
    fake_stream_t *first, *second;
    sent_t sent[NUM_SENT];

    reset();
    a = add_gnb(&tac_a, 1);
    b = add_gnb(&tac_b, 1);

    first = context_create("000001", NULL, &area_1, &tac_a, 1);
    CHECK(last_create_ok);
    CHECK(num_contexts() == 1);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    CHECK(take_sent(b, sent) == 0);

    second = context_create("000001", NULL, &area_2, &tac_b, 1);
    CHECK(last_create_ok);
    CHECK(num_contexts() == 2);
    /* the first context is as it was: its ContextCreate is still waiting for its NG-RAN node, and nothing was sent to it */
    CHECK(first->open && first->status == 0);
    CHECK(take_sent(a, sent) == 0);
    CHECK(take_sent(b, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);

    /* each node's response completes the ContextCreate of its own context */
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(first->status == 201 && second->status == 0);
    gnb_sends_setup_response(b, "000001", NULL);
    CHECK(second->status == 201);
    CHECK(strcmp(ref_of(first), ref_of(second)) != 0);
    CHECK(amf_mbs_context_find_by_ref(ref_of(first)) != NULL);
    CHECK(amf_mbs_context_find_by_ref(ref_of(second)) != NULL);
    CHECK(num_contexts() == 2);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: "There shall be only one broadcast MBS session context per MBS session, or per MBS
 * session and Area Session ID for an MBS session with Location dependent Broadcast service."
 * The ContextRelease of one of two contexts of a TMGI is the release of that one: its NG-RAN node is sent the Release
 * Request, the other context and its node are not touched.
 */
static void test_edd8bcb6e7f9_release_of_one_context_leaves_the_other(void)
{
    const int area_1 = 1, area_2 = 2;
    const uint32_t tac_a = TAC_A, tac_b = TAC_B;
    amf_gnb_t *a, *b;
    fake_stream_t *first, *second, *release;
    char *first_ref, *second_ref;
    sent_t sent[NUM_SENT];

    reset();
    a = add_gnb(&tac_a, 1);
    b = add_gnb(&tac_b, 1);
    first = context_create("000001", NULL, &area_1, &tac_a, 1);
    second = context_create("000001", NULL, &area_2, &tac_b, 1);
    gnb_sends_setup_response(a, "000001", NULL);
    gnb_sends_setup_response(b, "000001", NULL);
    CHECK(first->status == 201 && second->status == 201);
    first_ref = ogs_strdup(ref_of(first));
    second_ref = ogs_strdup(ref_of(second));
    take_sent(a, sent);
    take_sent(b, sent);

    release = context_release(second_ref);
    CHECK(take_sent(b, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    CHECK(take_sent(a, sent) == 0);
    CHECK(release->open);
    gnb_sends_release_response(b, "000001", NULL);
    CHECK(release->status == 204);
    CHECK(amf_mbs_context_find_by_ref(second_ref) == NULL);
    CHECK(amf_mbs_context_find_by_ref(first_ref) != NULL);
    CHECK(num_contexts() == 1);

    ogs_free(first_ref);
    ogs_free(second_ref);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: "There shall be only one broadcast MBS session context per MBS session, or per MBS
 * session and Area Session ID for an MBS session with Location dependent Broadcast service."
 * A node that serves the areas of both contexts is sent the Setup Request of each; the responses of the node name the MBS
 * session alone, and answer the requests in the order they were sent.
 */
static void test_edd8bcb6e7f9_one_gnb_in_both_areas_answers_in_the_order_it_was_asked(void)
{
    const int areas[2] = { 1, 2 };
    const uint32_t tacs_both[2] = { TAC_A, TAC_B };
    const uint32_t tac_a = TAC_A, tac_b = TAC_B;
    amf_gnb_t *both;
    fake_stream_t *first, *second;
    sent_t sent[NUM_SENT];

    reset();
    both = add_gnb(tacs_both, 2);

    first = context_create("000001", NULL, &areas[0], &tac_a, 1);
    second = context_create("000001", NULL, &areas[1], &tac_b, 1);
    CHECK(num_contexts() == 2);
    CHECK(take_sent(both, sent) == 2);
    CHECK(sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    CHECK(sent[1].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);

    gnb_sends_setup_response(both, "000001", NULL);
    CHECK(first->status == 201 && second->status == 0);
    gnb_sends_setup_response(both, "000001", NULL);
    CHECK(second->status == 201);
    CHECK(strcmp(ref_of(first), ref_of(second)) != 0);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: "There shall be only one broadcast MBS session context per MBS session, or per MBS
 * session and Area Session ID for an MBS session with Location dependent Broadcast service."
 * A ContextCreate of the same Area Session ID (a retry, say) is for the context that exists: it replaces it, and the
 * consumer of the replaced one is answered.
 */
static void test_edd8bcb6e7f9_same_area_session_id_replaces_the_context(void)
{
    const int area_1 = 1;
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    fake_stream_t *first, *second;

    reset();
    a = add_gnb(&tac_a, 1);
    (void)a;

    first = context_create("000001", NULL, &area_1, &tac_a, 1);
    second = context_create("000001", NULL, &area_1, &tac_a, 1);
    CHECK(last_create_ok);
    CHECK(num_contexts() == 1);
    CHECK(first->status == 500);
    CHECK(second->open);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: "There shall be only one broadcast MBS session context per MBS session, or per MBS
 * session and Area Session ID for an MBS session with Location dependent Broadcast service."
 * The MBS session of a location independent service has one context: a second ContextCreate of its TMGI replaces it.
 */
static void test_edd8bcb6e7f9_location_independent_session_has_one_context(void)
{
    const uint32_t tac_a = TAC_A;
    fake_stream_t *first, *second;

    reset();
    add_gnb(&tac_a, 1);

    first = context_create("000001", NULL, NULL, &tac_a, 0);
    second = context_create("000001", NULL, NULL, &tac_a, 0);
    CHECK(num_contexts() == 1);
    CHECK(first->status == 500);
    CHECK(second->open);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: "There shall be only one broadcast MBS session context per MBS session, or per MBS
 * session and Area Session ID for an MBS session with Location dependent Broadcast service."
 * The ContextStatusNotify of a context names its own Area Session ID, and the response of the last NG-RAN node of a context
 * completes that context. TS 29.518 V19.8.0 clause 5.6.2.5: "Area Session ID, if this is a Location dependent broadcast MBS
 * service;"
 */
static void test_edd8bcb6e7f9_status_notification_names_the_area_session_id_of_its_context(void)
{
    const int area_1 = 1, area_2 = 2;
    const uint32_t tac_a = TAC_A, tac_b = TAC_B;
    amf_gnb_t *a, *b1, *b2;
    fake_stream_t *first, *second;

    reset();
    a = add_gnb(&tac_a, 1);
    b1 = add_gnb(&tac_b, 1);
    b2 = add_gnb(&tac_b, 1);

    first = context_create("000001", NULL, &area_1, &tac_a, 1);
    second = context_create("000001", NULL, &area_2, &tac_b, 1);
    CHECK(num_contexts() == 2);

    gnb_sends_setup_response(b1, "000001", NULL);
    CHECK(second->status == 201 && first->status == 0);
    CHECK(num_notified == 0);
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(first->status == 201);
    CHECK(num_notified == 0);

    /* the last node of the second context completes it: the notification is that context's */
    gnb_sends_setup_response(b2, "000001", NULL);
    CHECK(num_notified == 1);
    if (num_notified == 1) {
        CHECK(strstr(notified[0], "\"areaSessionId\":2") != NULL);
        CHECK(strstr(notified[0], "\"areaSessionId\":1") == NULL);
        CHECK(strstr(notified[0], "MBS_SESSION_START_COMPLETE") != NULL);
    }
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: "There shall be only one broadcast MBS session context per MBS session, or per MBS
 * session and Area Session ID for an MBS session with Location dependent Broadcast service."
 * A ContextUpdate is for the context its mbsContextRef names: of two contexts of one TMGI, the other is not changed.
 */
static void test_edd8bcb6e7f9_update_is_for_the_context_it_names(void)
{
    const int area_1 = 1, area_2 = 2;
    const uint32_t tac_a = TAC_A, tac_b = TAC_B;
    amf_gnb_t *a, *b;
    fake_stream_t *first, *second, *update;
    amf_mbs_context_t *ctx_a, *ctx_b;

    reset();
    a = add_gnb(&tac_a, 1);
    b = add_gnb(&tac_b, 1);
    first = context_create("000001", NULL, &area_1, &tac_a, 1);
    second = context_create("000001", NULL, &area_2, &tac_b, 1);
    gnb_sends_setup_response(a, "000001", NULL);
    gnb_sends_setup_response(b, "000001", NULL);
    ctx_a = amf_mbs_context_find_by_ref(ref_of(first));
    ctx_b = amf_mbs_context_find_by_ref(ref_of(second));
    CHECK(ctx_a && ctx_b && ctx_a != ctx_b);
    if (!ctx_a || !ctx_b)
        return;

    update = context_update(ref_of(second), "{\"notifyUri\":\"http://127.0.0.9:7777/other\"}");
    CHECK(update->status == 204);
    CHECK(strcmp(ctx_b->notify_uri, "http://127.0.0.9:7777/other") == 0);
    CHECK(strcmp(ctx_a->notify_uri, "http://127.0.0.9:7777/notify") == 0);
    CHECK(ctx_a->area_session_id == 1 && ctx_b->area_session_id == 2);
}

/* The NIDs of two SNPNs that use the TMGI of the tests (44 bits, 11 hexadecimal digits) */
#define NID_1 "00000001A01"
#define NID_2 "00000002B02"

/*
 * TS 29.571 V19.8.0 clause 5.9.4.1: "Network Identity used together with the TMGI to identify an MBS session in an SNPN"
 * Two ContextCreate requests of one TMGI with two NIDs are for two MBS sessions, of two SNPNs: the second does not replace the
 * first, each Broadcast Session Setup Request names its MBS session with its TMGI and NID, and the answer of the NG-RAN node
 * that names the NID of the second is the answer of the second.
 */
static void test_52b548041781_one_tmgi_in_two_snpns_makes_two_contexts(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    fake_stream_t *first, *second;
    sent_t sent[NUM_SENT];

    reset();
    a = add_gnb(&tac_a, 1);

    first = context_create("000001", NID_1, NULL, &tac_a, 0);
    second = context_create("000001", NID_2, NULL, &tac_a, 0);
    CHECK(num_contexts() == 2);
    CHECK(first->open && first->status == 0);
    CHECK(take_sent(a, sent) == 2);
    CHECK(sent[0].has_nid && strcmp(sent[0].nid, NID_1) == 0);
    CHECK(sent[1].has_nid && strcmp(sent[1].nid, NID_2) == 0);

    /* the node answers the second first: the answer is the one of the second, though the first was asked first */
    gnb_sends_setup_response(a, "000001", NID_2);
    CHECK(second->status == 201 && first->status == 0);
    gnb_sends_setup_response(a, "000001", NID_1);
    CHECK(first->status == 201);
    CHECK(strcmp(ref_of(first), ref_of(second)) != 0);
}

/*
 * TS 29.571 V19.8.0 clause 5.9.4.1: "Network Identity used together with the TMGI to identify an MBS session in an SNPN"
 * The MBS session of a TMGI without a NID is not the MBS session of the same TMGI in an SNPN: its Setup Request names the TMGI
 * alone, and a request with the NID is for another context.
 */
static void test_52b548041781_a_tmgi_without_nid_is_another_session_than_one_with_it(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    fake_stream_t *with_nid, *without_nid;
    sent_t sent[NUM_SENT];

    reset();
    a = add_gnb(&tac_a, 1);

    with_nid = context_create("000001", NID_1, NULL, &tac_a, 0);
    without_nid = context_create("000001", NULL, NULL, &tac_a, 0);
    CHECK(num_contexts() == 2);
    CHECK(with_nid->open && without_nid->open);
    CHECK(take_sent(a, sent) == 2);
    CHECK(sent[0].has_nid && strcmp(sent[0].nid, NID_1) == 0);
    CHECK(!sent[1].has_nid);

    /* the answer without a NID is the answer of the session without */
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(without_nid->status == 201 && with_nid->status == 0);
    gnb_sends_setup_response(a, "000001", NID_1);
    CHECK(with_nid->status == 201);
}

/*
 * TS 29.571 V19.8.0 clause 5.9.4.1: "Network Identity used together with the TMGI to identify an MBS session in an SNPN"
 * A ContextCreate of the TMGI and NID that a context holds is for that context (a retry, say): it replaces it. The digits of
 * the NID are hexadecimal of either case.
 */
static void test_52b548041781_same_tmgi_and_nid_replaces_the_context(void)
{
    const uint32_t tac_a = TAC_A;
    fake_stream_t *first, *second;

    reset();
    add_gnb(&tac_a, 1);

    first = context_create("000001", "00000001a01", NULL, &tac_a, 0);
    second = context_create("000001", NID_1, NULL, &tac_a, 0);
    CHECK(num_contexts() == 1);
    CHECK(first->status == 500);
    CHECK(second->open);
}

/*
 * TS 29.571 V19.8.0 clause 5.4.2: "Pattern: '^[A-Fa-f0-9]{11}$'"
 * A NID that is not 11 hexadecimal digits is refused with 400, and no context is made.
 */
static void test_52b548041781_a_nid_that_is_no_nid_is_refused(void)
{
    const uint32_t tac_a = TAC_A;
    const char *bad[] = { "0000001A01", "00000001A011", "0000000GA01", "" };
    size_t i;

    reset();
    add_gnb(&tac_a, 1);

    for (i = 0; i < OGS_ARRAY_SIZE(bad); i++) {
        fake_stream_t *stream = context_create("000001", bad[i], NULL, &tac_a, 0);

        CHECK(!last_create_ok);
        CHECK(stream->status == 400);
    }
    CHECK(num_contexts() == 0);
}

/*
 * TS 38.413 V19.4.0 clause 9.3.1.206: "This IE uniquely identifies an MBS session."
 * The Broadcast Session Transport Request of a node names the MBS session with its NID: the request of the session of the NID is
 * for its context (the MB-SMF is notified), and that of a NID no context holds is answered with a Broadcast Session Transport
 * Failure that names the same MBS Session ID.
 */
static void test_52b548041781_transport_request_names_the_nid(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    fake_stream_t *first;
    sent_t sent[NUM_SENT];

    reset();
    a = add_gnb(&tac_a, 1);
    first = context_create("000001", NID_1, NULL, &tac_a, 0);
    gnb_sends_setup_response(a, "000001", NID_1);
    CHECK(first->status == 201);
    take_sent(a, sent);
    num_notified = 0;

    gnb_sends_transport_request(a, "000001", NID_1);
    CHECK(num_notified == 1);
    CHECK(take_sent(a, sent) == 0);

    gnb_sends_transport_request(a, "000001", NID_2);
    CHECK(num_notified == 1);
    CHECK(take_sent(a, sent) == 1);
    CHECK(sent[0].unsuccessful && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionTransport);
    CHECK(sent[0].has_nid && strcmp(sent[0].nid, NID_2) == 0);

    gnb_sends_transport_request(a, "000001", NULL);
    CHECK(num_notified == 1);
    CHECK(take_sent(a, sent) == 1);
    CHECK(sent[0].unsuccessful && !sent[0].has_nid);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: "The 201 Created response shall contain MBS session identifier"
 * The MBS session identifier of an MBS session in an SNPN is the TMGI and the NID (TS 29.571 V19.8.0 clause 5.9.4.1: "Network
 * Identity used together with the TMGI to identify an MBS session in an SNPN"): the 201 Created names the NID of the request, and
 * names none for a session that had none.
 */
static void test_221644ed6b04_created_response_names_the_nid_of_the_session(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    fake_stream_t *with_nid, *without_nid;

    reset();
    a = add_gnb(&tac_a, 1);
    with_nid = context_create("000001", NID_1, NULL, &tac_a, 0);
    without_nid = context_create("000001", NULL, NULL, &tac_a, 0);

    gnb_sends_setup_response(a, "000001", NID_1);
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(with_nid->status == 201 && without_nid->status == 201);
    CHECK(with_nid->content && strstr(with_nid->content, "\"mbsServiceId\":\"000001\"") != NULL);
    CHECK(with_nid->content && strstr(with_nid->content, "\"nid\":\"" NID_1 "\"") != NULL);
    CHECK(without_nid->content && strstr(without_nid->content, "\"mbsServiceId\":\"000001\"") != NULL);
    CHECK(without_nid->content && strstr(without_nid->content, "\"nid\"") == NULL);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.5: "MBS Session ID (i.e. TMGI, or TMGI and NID for an MBS session in an SNPN);"
 * The ContextStatusNotify of a context names the MBS session with its NID, if it has one.
 */
static void test_221644ed6b04_status_notification_names_the_nid_of_the_session(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2;
    fake_stream_t *with_nid;

    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    with_nid = context_create("000001", NID_2, NULL, &tac_a, 0);

    gnb_sends_setup_response(a1, "000001", NID_2);
    CHECK(with_nid->status == 201);
    CHECK(num_notified == 0);
    /* the second node completes the session: the notification is the one of the session of the NID */
    gnb_sends_setup_response(a2, "000001", NID_2);
    CHECK(num_notified == 1);
    if (num_notified == 1) {
        CHECK(strstr(notified[0], "\"mbsServiceId\":\"000001\"") != NULL);
        CHECK(strstr(notified[0], "\"nid\":\"" NID_2 "\"") != NULL);
    }

    /* and that of a session without a NID names none */
    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    context_create("000001", NULL, NULL, &tac_a, 0);
    gnb_sends_setup_response(a1, "000001", NULL);
    gnb_sends_setup_response(a2, "000001", NULL);
    CHECK(num_notified == 1);
    if (num_notified == 1)
        CHECK(strstr(notified[0], "\"nid\"") == NULL);
}

/* The N2 MBS Session Management container of a ContextUpdate request, the second part of its multipart message */
static const char update_n2_json[] = "{\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_REQ\",\"ngapData\":{\"contentId\":\"n2\"}}}";

/* A ContextCreate request over the wire for a location independent session of the TAC \p tac; the context it makes is not
 * answered until the NG-RAN node is */
static fake_stream_t *create_on_the_wire(const char *service_id, uint32_t tac)
{
    char *json = create_json(service_id, NULL, NULL, &tac, 0);
    fake_stream_t *stream = consumer_sends("POST", "/mbs-contexts", json, true);

    ogs_free(json);
    return stream;
}

/* The path below /namf-mbs-bc/v1 of the context that the 201 Created of \p created made, with \p suffix */
static char *context_path(const fake_stream_t *created, const char *suffix)
{
    return ogs_msprintf("/mbs-contexts/%s%s", ref_of(created), suffix);
}

/*
 * TS 29.518 V19.8.0 clause 6.5.3.1: "Broadcast MBS session contexts collection | /mbs-contexts | POST | ContextCreate"
 * A POST on /mbs-contexts, as the SBI server hands it over, is a ContextCreate: the AMF makes the context, sets the session up
 * in the NG-RAN node of the service area and answers 201 Created when the node has answered.
 */
static void test_21cdfddc45d2_a_post_on_mbs_contexts_is_a_context_create(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    fake_stream_t *created;
    sent_t sent[NUM_SENT];

    reset();
    a = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);

    CHECK(num_contexts() == 1);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    CHECK(created->open);
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(created->status == 201);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) != NULL);
}

/*
 * TS 29.518 V19.8.0 clause 6.5.3.1: "Individual broadcast MBS session context | /mbs-contexts/{mbsContextRef}/update | update
 * (POST) | ContextUpdate"
 * A POST on /mbs-contexts/{mbsContextRef}/update is a ContextUpdate of that context: the Modification Request goes to the
 * NG-RAN node, and its response is the 200 OK of the ContextUpdate. The same POST with only a new notification URI is the
 * ContextUpdate too, answered with 204 No Content.
 */
static void test_82a76cb68cb4_a_post_on_update_of_a_context_is_a_context_update(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    fake_stream_t *created, *update, *uri_update;
    amf_mbs_context_t *ctx;
    sent_t sent[NUM_SENT];
    char *path;

    reset();
    a = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a, sent);

    path = context_path(created, "/update");
    update = consumer_sends("POST", path, update_n2_json, true);
    CHECK(update->open);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionModification);
    gnb_sends_modification_response(a, "000001", NULL, true);
    CHECK(update->status == 200);

    uri_update = consumer_sends("POST", path, "{\"notifyUri\":\"http://127.0.0.9:7777/other\"}", false);
    CHECK(uri_update->status == 204);
    ctx = amf_mbs_context_find_by_ref(ref_of(created));
    CHECK(ctx && strcmp(ctx->notify_uri, "http://127.0.0.9:7777/other") == 0);
    CHECK(take_sent(a, sent) == 0);
    ogs_free(path);
}

/*
 * TS 29.518 V19.8.0 clause 6.5.3.1: "Individual broadcast MBS session context | /mbs-contexts/{mbsContextRef} | DELETE |
 * ContextRelease"
 * A DELETE on /mbs-contexts/{mbsContextRef} is a ContextRelease of that context: the Release Request goes to the NG-RAN node,
 * and when it has answered the context is gone and the consumer has its 204 No Content.
 */
static void test_3f30b1ad807e_a_delete_on_a_context_is_a_context_release(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    fake_stream_t *created, *released;
    sent_t sent[NUM_SENT];
    char *path;

    reset();
    a = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a, sent);

    path = context_path(created, "");
    released = consumer_sends("DELETE", path, NULL, false);
    CHECK(released->open);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) != NULL);
    gnb_sends_release_response(a, "000001", NULL);
    CHECK(released->status == 204);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) == NULL);
    CHECK(num_contexts() == 0);
    ogs_free(path);
}

/*
 * TS 29.518 V19.8.0 clause 6.5.1: "{apiRoot}/<apiName>/<apiVersion>/<apiSpecificResourceUriPart>"
 * TS 29.518 V19.8.0 clause 6.5.1: “The <apiName> shall be "namf-mbs-bc".”
 * TS 29.518 V19.8.0 clause 6.5.3.2.3.1: "Contains the URI of the newly created resource, according to the structure:
 * {apiRoot}/namf-mbs-bc/<apiVersion>/mbs-contexts/{mbsContextRef}"
 * TS 29.518 V19.8.0 clause A.6: "Contains the URI of the newly created resource, according to the structure:
 * {apiRoot}/namf-mbs-bc/<apiVersion>/mbs-contexts/{mbsContextRef}"
 * The Location header of the 201 Created is the URI of the new context: the API name is namf-mbs-bc, the version v1 and the
 * resource part /mbs-contexts/{mbsContextRef}, where mbsContextRef is that of the context the AMF holds. That URI is the one
 * that the update and the release of the context are made on: a POST on it with /update is accepted as the ContextUpdate and a
 * DELETE on it releases the context.
 */
static void test_ba5be0188a43_2a9bc01be1ba_93ebda509140_7c78b27ab149_location_is_the_uri_of_the_context(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    fake_stream_t *created, *update, *released;
    sent_t sent[NUM_SENT];
    char *expected, *update_path, *released_path;
    const char *resource;

    reset();
    a = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a, sent);

    CHECK(ref_of(created)[0] != '\0');
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) != NULL);
    expected = ogs_msprintf("http://127.0.0.5:7777/namf-mbs-bc/v1/mbs-contexts/%s", ref_of(created));
    CHECK(created->location && strcmp(created->location, expected) == 0);
    ogs_free(expected);

    /* the path of that URI, after {apiRoot}/namf-mbs-bc/<apiVersion> */
    resource = created->location ? strstr(created->location, "/namf-mbs-bc/v1") : NULL;
    CHECK(resource != NULL);
    if (!resource)
        return;
    resource += strlen("/namf-mbs-bc/v1");
    update_path = ogs_msprintf("%s/update", resource);
    update = consumer_sends("POST", update_path, "{\"notifyUri\":\"http://127.0.0.9:7777/other\"}", false);
    CHECK(update->status == 204);
    released_path = ogs_msprintf("%s", resource);
    released = consumer_sends("DELETE", released_path, NULL, false);
    CHECK(released->open);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    gnb_sends_release_response(a, "000001", NULL);
    CHECK(released->status == 204);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) == NULL);
    ogs_free(update_path);
    ogs_free(released_path);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_context_create_keeps_no_expiration_time_for_a_tmgi_that_has_none();
    test_edd8bcb6e7f9_second_area_session_id_makes_a_second_context();
    test_edd8bcb6e7f9_release_of_one_context_leaves_the_other();
    test_edd8bcb6e7f9_one_gnb_in_both_areas_answers_in_the_order_it_was_asked();
    test_edd8bcb6e7f9_same_area_session_id_replaces_the_context();
    test_edd8bcb6e7f9_location_independent_session_has_one_context();
    test_edd8bcb6e7f9_status_notification_names_the_area_session_id_of_its_context();
    test_edd8bcb6e7f9_update_is_for_the_context_it_names();
    test_52b548041781_one_tmgi_in_two_snpns_makes_two_contexts();
    test_52b548041781_a_tmgi_without_nid_is_another_session_than_one_with_it();
    test_52b548041781_same_tmgi_and_nid_replaces_the_context();
    test_52b548041781_a_nid_that_is_no_nid_is_refused();
    test_52b548041781_transport_request_names_the_nid();
    test_221644ed6b04_created_response_names_the_nid_of_the_session();
    test_221644ed6b04_status_notification_names_the_nid_of_the_session();
    test_21cdfddc45d2_a_post_on_mbs_contexts_is_a_context_create();
    test_82a76cb68cb4_a_post_on_update_of_a_context_is_a_context_update();
    test_3f30b1ad807e_a_delete_on_a_context_is_a_context_release();
    test_ba5be0188a43_2a9bc01be1ba_93ebda509140_7c78b27ab149_location_is_the_uri_of_the_context();

    reset();
    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbs-broadcast-handlers: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
