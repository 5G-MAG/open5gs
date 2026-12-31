/*
 * Unit test of the rows of the Namf_MBSCommunication service (TS 29.518 clause 5.7.2 and clause 6.6) on the side of the AMF, the
 * NF service producer: the N2MessageTransfer request that it serves at {apiRoot}/namf-mbs-comm/v1/n2-messages/transfer, and the
 * Notify request that it sends. The requests go through the state machine of the AMF as the SBI server hands them to it (the
 * body as it is on the wire, multipart/related with the NGAP part); what the AMF answers is caught by wrapping the sending of
 * responses (ld --wrap); the N2 messages that it hands to the NG-RAN nodes and the notification that it sends are caught by the
 * hooks that the AMF has for them. Self-contained (its own main): `meson test amf-mbs-comm-rows`.
 *
 * Rows of board 84, card 383.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "event.h"
#include "amf-sm.h"
#include "namf-handler.h"
#include "namf-build.h"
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
    "    ue: 1024\n"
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
    char dir[] = "/tmp/amf-mbs-comm-rows-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbs-comm-rows", "-c", path, NULL };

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

/* The streams of the consumer: open from the moment the AMF is given a request until it answers on it */
#define NUM_STREAMS 64

typedef struct fake_stream_s {
    ogs_sbi_stream_common_t common;     /* must come first: the SBI code reads the stream as this */
    bool open;
    int status;
    char *content;
    size_t content_len;
    char *content_type;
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

static void stream_answered(fake_stream_t *stream, int status, const char *content, size_t content_len,
        const char *content_type, const char *cause)
{
    stream->open = false;
    stream->status = status;
    ogs_free(stream->content);
    ogs_free(stream->content_type);
    ogs_free(stream->cause);
    stream->content = NULL;
    stream->content_len = 0;
    if (content) {
        stream->content = ogs_malloc(content_len + 1);
        memcpy(stream->content, content, content_len);
        stream->content[content_len] = '\0';
        stream->content_len = content_len;
    }
    stream->content_type = content_type ? ogs_strdup(content_type) : NULL;
    stream->cause = cause ? ogs_strdup(cause) : NULL;
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    ogs_hash_t *headers = response->http.headers;

    stream_answered((fake_stream_t *)stream, response->status, response->http.content, response->http.content_length,
            headers ? ogs_hash_get(headers, OGS_SBI_CONTENT_TYPE, OGS_HASH_KEY_STRING) : NULL, NULL);
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)message;
    (void)title;
    (void)detail;
    stream_answered((fake_stream_t *)stream, status, NULL, 0, NULL, cause);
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

/* An NG-RAN node connected to the AMF that has completed NG Setup, with its own gNB ID, in the TA of the AMF */
static amf_gnb_t *add_gnb(void)
{
    static uint32_t next_gnb_id = 0x100;
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));
    uint32_t gnb_id = next_gnb_id++;
    amf_gnb_t *gnb;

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
    gnb->num_of_supported_ta_list = 1;
    gnb->supported_ta_list[0].tac = ogs_uint24_from_string_hexadecimal("000001");
    gnb->supported_ta_list[0].num_of_bplmn_list = 1;
    ogs_plmn_id_build(&gnb->supported_ta_list[0].bplmn_list[0].plmn_id, 999, 70, 2);
    return gnb;
}

/* The GlobalRanNodeId of \p gnb as JSON text (free it): the PLMN and the 22 bit gNB ID, as TS 29.571 writes them */
static char *ran_id_json(const amf_gnb_t *gnb)
{
    return ogs_msprintf("{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"%06X\"}}",
            gnb->gnb_id);
}

static ogs_tmgi_t make_tmgi(const char *service_id)
{
    ogs_tmgi_t tmgi;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)service_id;
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    return tmgi;
}

/* The node \p gnb has established the shared delivery of the multicast session (what the AMF stores locally of it) */
static void shared_delivery(const ogs_tmgi_t *tmgi, amf_gnb_t *gnb)
{
    amf_mbs_multicast_gnb_context_t *ctx = amf_mbs_multicast_gnb_context_create(tmgi, NULL, false, 0, gnb);

    ogs_assert(ctx);
    ctx->established = true;
}

/* The N2 messages that the AMF hands to the NG-RAN nodes, instead of an NGAP association: the node, the procedure, the TMGI of
 * the MBS Session ID of the message and the octets of the transfer that it carries */
#define NUM_HANDED 8
static struct {
    amf_gnb_t *gnb;
    int procedure;
    char service_id[8];
    uint8_t container[16];
    size_t container_len;
} handed[NUM_HANDED];
static int num_handed;
static bool refuse_to_send;     /* the association of the nodes takes no message */

static int record_sender(amf_gnb_t *gnb, ogs_pkbuf_t *pkbuf)
{
    ogs_ngap_message_t pdu;

    if (refuse_to_send) {
        ogs_pkbuf_free(pkbuf);
        return OGS_ERROR;
    }
    memset(&pdu, 0, sizeof(pdu));
    if (num_handed < NUM_HANDED && ogs_ngap_decode(&pdu, pkbuf) == OGS_OK &&
            pdu.present == NGAP_NGAP_PDU_PR_initiatingMessage) {
        NGAP_InitiatingMessage_t *m = pdu.choice.initiatingMessage;

        handed[num_handed].gnb = gnb;
        handed[num_handed].procedure = m->procedureCode;
        handed[num_handed].service_id[0] = '\0';
        if (m->value.present == NGAP_InitiatingMessage__value_PR_MulticastSessionActivationRequest) {
            NGAP_MulticastSessionActivationRequest_t *r = m->value.choice.MulticastSessionActivationRequest;
            int i;

            for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
                NGAP_MulticastSessionActivationRequestIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

                if (ie->value.present == NGAP_MulticastSessionActivationRequestIEs__value_PR_MBS_SessionID) {
                    ogs_tmgi_t tmgi;

                    memset(&tmgi, 0, sizeof(tmgi));
                    ogs_ngap_ASN_to_5gs_tmgi(&ie->value.choice.MBS_SessionID->tMGI, &tmgi);
                    snprintf(handed[num_handed].service_id, sizeof(handed[num_handed].service_id), "%s", tmgi.mbs_service_id);
                    ogs_free(tmgi.mbs_service_id);
                } else if (ie->value.present ==
                        NGAP_MulticastSessionActivationRequestIEs__value_PR_OCTET_STRING_CONTAINING_MulticastSessionActivationRequestTransfer_) {
                    const OCTET_STRING_t *transfer =
                        &ie->value.choice.OCTET_STRING_CONTAINING_MulticastSessionActivationRequestTransfer_;

                    handed[num_handed].container_len = transfer->size < sizeof(handed[num_handed].container) ?
                        transfer->size : sizeof(handed[num_handed].container);
                    memcpy(handed[num_handed].container, transfer->buf, handed[num_handed].container_len);
                }
            }
        }
        num_handed++;
    }
    ogs_ngap_free(&pdu);
    ogs_pkbuf_free(pkbuf);
    return OGS_OK;
}

/* The notifications that the AMF sends for the failures of the NG-RAN nodes: where to, and what */
static char notify_uri[128];
static char notify_method[8];
static char *notify_body;
static int num_notified;

static int record_notify(const char *uri, ogs_sbi_request_t *request)
{
    snprintf(notify_uri, sizeof(notify_uri), "%s", uri);
    snprintf(notify_method, sizeof(notify_method), "%s", request->h.method ? request->h.method : "");
    ogs_free(notify_body);
    notify_body = request->http.content ? ogs_strdup(request->http.content) : NULL;
    num_notified++;
    ogs_sbi_request_free(request);
    return OGS_OK;
}

/* The N2 MBS Session Management container that the requests carry as their binary part: the transfer of the activation, as
 * the MB-SMF built it for the TMGI 00A001 (only the octets matter to the AMF, which hands them over as they are) */
static const uint8_t n2_container[4] = { 0x00, 0x01, 0x02, 0x03 };

/*
 * A request of the consumer as the SBI server hands it to the AMF and the state machine takes it: the method, the path below
 * {apiRoot}, and the body, as multipart/related with the JSON part first, the root, and the NGAP part second with its
 * Content-ID "n2" if \p with_n2, as JSON alone if not, none if \p json is NULL. The stream the answer goes on is returned.
 */
static fake_stream_t *consumer_sends(const char *method, const char *path, const char *json, bool with_n2)
{
    static const char boundary[] = "=-test-boundary";
    fake_stream_t *stream = new_stream();
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    amf_event_t e;
    ogs_fsm_t fsm;

    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_msprintf("/namf-mbs-comm/v1%s", path);
    if (json && with_n2) {
        char *head = ogs_msprintf("--%s\r\nContent-Type: application/json\r\n\r\n%s\r\n--%s\r\n"
                "Content-Id: n2\r\nContent-Type: application/vnd.3gpp.ngap\r\n\r\n", boundary, json, boundary);
        char *tail = ogs_msprintf("\r\n--%s--\r\n", boundary);
        size_t head_len = strlen(head), tail_len = strlen(tail);
        char *content_type = ogs_msprintf("multipart/related; type=\"application/json\"; boundary=\"%s\"", boundary);

        request->http.content = ogs_malloc(head_len + sizeof(n2_container) + tail_len + 1);
        memcpy(request->http.content, head, head_len);
        memcpy(request->http.content + head_len, n2_container, sizeof(n2_container));
        memcpy(request->http.content + head_len + sizeof(n2_container), tail, tail_len + 1);
        request->http.content_length = head_len + sizeof(n2_container) + tail_len;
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

/* The MbsN2MessageTransferReqData for the session \p service_id with the N2 MBS SM info of the type \p ie_type, its binary part
 * "n2", and the attributes of \p extra (a text that starts with a comma) if any */
static char *transfer_json(const char *service_id, const char *ie_type, const char *extra)
{
    return ogs_msprintf("{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"n2MbsSmInfo\":{\"ngapIeType\":\"%s\",\"ngapData\":{\"contentId\":\"n2\"}}%s}",
            service_id, ie_type, extra ? extra : "");
}

#define TRANSFER_PATH "/n2-messages/transfer"

static void reset(void)
{
    amf_mbs_comm_transfer_t *transfer, *next_transfer;
    amf_mbs_comm_pending_t *pending, *next_pending;
    int i;

    ogs_list_for_each_safe(&amf_self()->amf_mbs_comm_transfer_list, next_transfer, transfer)
        amf_mbs_comm_transfer_remove(transfer);
    ogs_list_for_each_safe(&amf_self()->amf_mbs_comm_pending_list, next_pending, pending)
        amf_mbs_comm_pending_remove(pending);
    for (i = 0; i < num_streams; i++) {
        streams[i].open = false;
        ogs_free(streams[i].content);
        ogs_free(streams[i].content_type);
        ogs_free(streams[i].cause);
        streams[i].content = streams[i].content_type = streams[i].cause = NULL;
    }
    num_streams = 0;
    num_handed = 0;
    num_notified = 0;
    refuse_to_send = false;
}

/*
 * The AMF serves the custom operation transfer of the resource n2-messages, at {apiRoot}/namf-mbs-comm/v1/n2-messages/transfer,
 * with the POST method: the multipart request (the MbsN2MessageTransferReqData and the NGAP part that it refers to) is handed to
 * the NG-RAN nodes as the MULTICAST SESSION ACTIVATION REQUEST of the session, with the octets of the NGAP part as its transfer, and
 * the first success of a node is answered "200 OK" with the MbsN2MessageTransferRspData.
 *
 * TS 29.518 V19.8.0 Table 6.6.3.1-1: “N2 Message Handler (Custom Operation) | /n2-messages/transfer | transfer (POST) | N2MessageTransfer”
 * TS 29.518 V19.8.0 Table 6.6.3.1.4.1-1: “transfer | /n2-messages/transfer | POST | N2MessageTransfer”
 * TS 29.518 V19.8.0 clause 6.6.1: “- The <apiSpecificResourceUriPart> shall be set as described in clause 6.6.3.”
 * TS 29.518 V19.8.0 clause 5.7.2.2: “2a. On success, the AMF shall respond with a "200 OK" status code with MbsN2MessageTransferRspData data structure. The AMF should respond success when it receives the first successful response from the NG-RAN(s).”
 * TS 29.518 V19.8.0 Table 6.6.3.1.4.2.2-2: “MbsN2MessageTransferRspData | M | 1 | 200 OK | Indicates that the AMF has successfully initiated the transfer of N2 Information to the AN.”
 */
static void test_bf7032a4e072_07e52ed6c2e5_416bc3c4865b_58150871d588_fe9853b24020_1b16731eb856_ef70514eebfa_the_amf_serves_the_transfer_operation_at_n2_messages_transfer(void)
{
    ogs_tmgi_t tmgi = make_tmgi("00A101");
    amf_gnb_t *gnb;
    fake_stream_t *stream;
    cJSON *body;
    char *json;

    reset();
    gnb = add_gnb();
    shared_delivery(&tmgi, gnb);

    json = transfer_json("00A101", "MBS_SES_ACT_REQ", NULL);
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_POST, TRANSFER_PATH, json, true);
    ogs_free(json);

    /* the node of the session is handed the N2 message of the activation, with the NGAP part as its transfer; the answer waits */
    CHECK(num_handed == 1 && handed[0].gnb == gnb && handed[0].procedure == NGAP_ProcedureCode_id_MulticastSessionActivation);
    CHECK(num_handed == 1 && strcmp(handed[0].service_id, "00A101") == 0);
    CHECK(num_handed == 1 && handed[0].container_len == sizeof(n2_container) &&
            memcmp(handed[0].container, n2_container, sizeof(n2_container)) == 0);
    CHECK(stream->open);

    CHECK(amf_namf_mbs_comm_ran_answered(gnb, &tmgi, NULL, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, NULL) == false);
    CHECK(!stream->open && stream->status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(stream->content_type && strncmp(stream->content_type, OGS_SBI_CONTENT_JSON_TYPE, strlen(OGS_SBI_CONTENT_JSON_TYPE)) == 0);
    body = stream->content ? cJSON_Parse(stream->content) : NULL;
    CHECK(body != NULL);
    if (body) {
        cJSON *result = cJSON_GetObjectItem(body, "result");

        CHECK(cJSON_IsString(result) && strcmp(result->valuestring, "N2_INFO_TRANSFER_INITIATED") == 0);
        cJSON_Delete(body);
    }

    reset();
    amf_mbs_multicast_gnb_context_release(&tmgi, NULL, false, 0, gnb);
}

/*
 * There are no resource standard methods for the resource: the API has the POST of the custom operation and nothing else, so
 * that a request with any other method is one that no resource of the API supports, which TS 29.500 rejects with
 * "501 Not Implemented", and nothing is handed to a node.
 *
 * TS 29.518 V19.8.0 clause 6.6.3.1.3: “There are no resource standard methods for the N2 Message Handler resource in this release of this specification”
 * TS 29.500 V19.7.1 clause 5.2.7.2: “A request using an HTTP method which is not supported by any resource of a given 5GC SBI API shall be rejected with the HTTP status code "501 Not Implemented".”
 */
static void test_82b62e32ce50_a_method_other_than_the_post_of_the_custom_operation_is_not_implemented(void)
{
    static const char *const methods[] = { OGS_SBI_HTTP_METHOD_GET, OGS_SBI_HTTP_METHOD_PUT, OGS_SBI_HTTP_METHOD_PATCH,
        OGS_SBI_HTTP_METHOD_DELETE };
    ogs_tmgi_t tmgi = make_tmgi("00A102");
    amf_gnb_t *gnb;
    size_t i;

    reset();
    gnb = add_gnb();
    shared_delivery(&tmgi, gnb);

    for (i = 0; i < OGS_ARRAY_SIZE(methods); i++) {
        char *json = transfer_json("00A102", "MBS_SES_ACT_REQ", NULL);
        fake_stream_t *stream = consumer_sends(methods[i], TRANSFER_PATH, json, true);

        ogs_free(json);
        CHECK(!stream->open && stream->status == OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED);
    }
    CHECK(num_handed == 0);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));

    reset();
    amf_mbs_multicast_gnb_context_release(&tmgi, NULL, false, 0, gnb);
}

/*
 * On failure the AMF answers with one of the status codes of the table: "404 Not Found" with the application error
 * MBS_SESSION_NOT_FOUND when the MBS Session ID is unknown to it, the mandatory codes of TS 29.500 for the POST method
 * ("400 Bad Request" for a request without what the data type has as mandatory, or without the binary part that it refers to,
 * "500 Internal Server Error" when no node takes the message).
 *
 * TS 29.518 V19.8.0 clause 5.7.2.2: “2b. On failure or redirection, one of the HTTP status code listed in Table 6.6.3.1.4.2.2-2 shall be returned. For a 4xx/5xx response, the message body may contain a ProblemDetails attribute with the "cause" attribute set to one of the application errors listed in Table 6.6.3.1.4.2.2-2 if any.”
 * TS 29.518 V19.8.0 Table 6.6.3.1.4.2.2-2: “NOTE 1: The mandatory HTTP error status code for the POST method listed in Table 5.2.7.1-1 of TS 29.500 [4] also apply, with response body containing an object of ProblemDetails data type (see clause 5.2.7 of TS 29.500 [4]). NOTE 2: RedirectResponse may be inserted by an SCP, see clause 6.10.9.1 of TS 29.500 [4].”
 * TS 29.518 V19.8.0 clause 6.6.7.3: “The common application errors defined in the Table 5.2.7.2-1 in TS 29.500 [4] may also be used for the Namf_MBSCommunication service, and the following application errors listed in Table 6.6.7.3-1 are specific for the Namf_MBSCommunication service.”
 * TS 29.518 V19.8.0 Table 6.6.7.3-1: “MBS_SESSION_NOT_FOUND | 404 Not Found | Indicates the MBS related N2 Message transfer has failed due to the MBS Session ID being unknown to the AMF.”
 */
static void test_3d647ca34277_c2dc694837be_a_failed_transfer_is_answered_with_the_status_and_the_application_error_of_the_table(void)
{
    ogs_tmgi_t tmgi = make_tmgi("00A103");
    amf_gnb_t *gnb;
    fake_stream_t *stream;
    char *json;

    reset();
    gnb = add_gnb();
    shared_delivery(&tmgi, gnb);

    /* a session that no node holds: 404 with MBS_SESSION_NOT_FOUND, and no node is handed anything */
    json = transfer_json("00A1FF", "MBS_SES_ACT_REQ", NULL);
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_POST, TRANSFER_PATH, json, true);
    ogs_free(json);
    CHECK(!stream->open && stream->status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(stream->cause && strcmp(stream->cause, "MBS_SESSION_NOT_FOUND") == 0);
    CHECK(num_handed == 0);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));

    /* a request without the MBS Session ID, without the N2 MBS Session Management information, without its NGAP data, or whose
     * binary part is not there: 400 */
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_POST, TRANSFER_PATH,
            "{\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_ACT_REQ\",\"ngapData\":{\"contentId\":\"n2\"}}}", true);
    CHECK(!stream->open && stream->status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_POST, TRANSFER_PATH,
            "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"00A103\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}}", true);
    CHECK(!stream->open && stream->status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_POST, TRANSFER_PATH,
            "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"00A103\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_ACT_REQ\"}}", true);
    CHECK(!stream->open && stream->status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    json = transfer_json("00A103", "MBS_SES_ACT_REQ", NULL);
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_POST, TRANSFER_PATH, json, false);
    ogs_free(json);
    CHECK(!stream->open && stream->status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(num_handed == 0);

    /* the node of the session takes no message: nothing was initiated, a failure of the server, 500 */
    refuse_to_send = true;
    json = transfer_json("00A103", "MBS_SES_ACT_REQ", NULL);
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_POST, TRANSFER_PATH, json, true);
    ogs_free(json);
    CHECK(!stream->open && stream->status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));

    reset();
    amf_mbs_multicast_gnb_context_release(&tmgi, NULL, false, 0, gnb);
}

/*
 * The AMF notifies the MB-SMF of the failure of a node of the list of the request: it POSTs to the notification URI that the
 * request gave (the callback URI variable notifyUri), with the MBS Session ID, the failure of the node and the correlation ID.
 *
 * TS 29.518 V19.8.0 clause 6.6.5.2.2: “The Callback URI "{notifyUri}" shall be used with the callback URI variables defined in table 6.6.5.2.2-1.”
 * TS 29.518 V19.8.0 Table 6.6.5.2.2-1: “notifyUri | String formatted as URI with the Callback URI”
 * TS 29.518 V19.8.0 clause 5.7.2.3: “1. The AMF shall send a POST request targeting the notification URI received from the NF Service Consumer. The content of the POST request shall contain the following information:”
 */
static void test_4c9ecabc1651_the_amf_posts_the_failure_of_a_node_to_the_notify_uri_of_the_request(void)
{
    static const char *const uri = "http://127.0.0.30:9999/namf-mbs-comm/v1/mbs-comm-notify";
    ogs_tmgi_t tmgi = make_tmgi("00A104");
    amf_gnb_t *gnb;
    NGAP_Cause_t cause;
    fake_stream_t *stream;
    cJSON *body;
    char *json, *ran, *extra;

    reset();
    gnb = add_gnb();
    shared_delivery(&tmgi, gnb);

    ran = ran_id_json(gnb);
    extra = ogs_msprintf(",\"supportedFeatures\":\"1\",\"ranNodeIdList\":[%s],\"notifyUri\":\"%s\","
            "\"notifyCorrelationId\":\"corr-7\"", ran, uri);
    json = transfer_json("00A104", "MBS_SES_ACT_REQ", extra);
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_POST, TRANSFER_PATH, json, true);
    ogs_free(json);
    ogs_free(extra);
    ogs_free(ran);
    CHECK(num_handed == 1 && handed[0].gnb == gnb);
    CHECK(stream->open);

    /* the node failed the N2 message */
    memset(&cause, 0, sizeof(cause));
    cause.present = NGAP_Cause_PR_radioNetwork;
    cause.choice.radioNetwork = NGAP_CauseRadioNetwork_unspecified;
    CHECK(amf_namf_mbs_comm_ran_answered(gnb, &tmgi, NULL, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, &cause) == true);

    CHECK(num_notified == 1);
    CHECK(strcmp(notify_uri, uri) == 0);
    CHECK(strcmp(notify_method, OGS_SBI_HTTP_METHOD_POST) == 0);
    body = notify_body ? cJSON_Parse(notify_body) : NULL;
    CHECK(body != NULL);
    if (body) {
        cJSON *id = cJSON_GetObjectItem(body, "mbsSessionId");
        cJSON *tmgi_json = id ? cJSON_GetObjectItem(id, "tmgi") : NULL;
        cJSON *list = cJSON_GetObjectItem(body, "failureList");
        cJSON *corr = cJSON_GetObjectItem(body, "notifyCorrelationId");

        CHECK(tmgi_json && cJSON_IsString(cJSON_GetObjectItem(tmgi_json, "mbsServiceId")) &&
                strcmp(cJSON_GetObjectItem(tmgi_json, "mbsServiceId")->valuestring, "00A104") == 0);
        CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
        CHECK(list && cJSON_GetArraySize(list) == 1 && cJSON_GetObjectItem(cJSON_GetArrayItem(list, 0), "ranId") != NULL);
        CHECK(cJSON_IsString(corr) && strcmp(corr->valuestring, "corr-7") == 0);
        cJSON_Delete(body);
    }

    reset();
    amf_mbs_multicast_gnb_context_release(&tmgi, NULL, false, 0, gnb);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }
    amf_namf_mbs_comm_set_ngap_sender(record_sender);
    amf_namf_mbs_comm_set_notify_sender(record_notify);

    test_bf7032a4e072_07e52ed6c2e5_416bc3c4865b_58150871d588_fe9853b24020_1b16731eb856_ef70514eebfa_the_amf_serves_the_transfer_operation_at_n2_messages_transfer();
    test_82b62e32ce50_a_method_other_than_the_post_of_the_custom_operation_is_not_implemented();
    test_3d647ca34277_c2dc694837be_a_failed_transfer_is_answered_with_the_status_and_the_application_error_of_the_table();
    test_4c9ecabc1651_the_amf_posts_the_failure_of_a_node_to_the_notify_uri_of_the_request();

    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
