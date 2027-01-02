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
#include <arpa/inet.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "event.h"
#include "amf-sm.h"
#include "namf-handler.h"
#include "ngap-handler.h"
#include "ngap-build.h"
#include "nmbsmf-handler.h"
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
#define NUM_STREAMS 2048

typedef struct fake_stream_s {
    ogs_sbi_stream_common_t common;     /* must come first: the SBI code reads the stream as this */
    bool open;
    int status;                         /* of the response, 0 until there is one */
    char *content;
    size_t content_len;
    char *content_type;
    char *location;
    char *title;                        /* of the ProblemDetails of a failure */
    char *detail;
    char *cause;
} fake_stream_t;

static fake_stream_t streams[NUM_STREAMS];
static int num_streams;

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);

/*
 * The answers of the library (such as the refusal of a query parameter) are sent by the library, which the wrap of the test does
 * not reach: the streams of a request that is answered so have a server whose action is the wrapped send.
 */
static ogs_sbi_server_actions_t answering_actions;
static ogs_sbi_server_t answering_server;
static bool answers_in_the_library;

static bool answer_of_the_library(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    return __wrap_ogs_sbi_server_send_response(stream, response);
}

/* The answer to a request with a query parameter that the API does not have: 400, INVALID_QUERY_PARAM, and the parameter */
static bool is_refused_for_the_query(const fake_stream_t *stream)
{
    return stream->status == OGS_SBI_HTTP_STATUS_BAD_REQUEST && stream->content &&
        strstr(stream->content, "INVALID_QUERY_PARAM") && strstr(stream->content, "query: unknown");
}

static fake_stream_t *new_stream(void)
{
    fake_stream_t *stream;

    ogs_assert(num_streams < NUM_STREAMS);
    stream = &streams[num_streams];
    memset(stream, 0, sizeof(*stream));
    stream->common.id = ++num_streams;
    stream->common.server = ogs_list_first(&ogs_sbi_self()->server_list);
    ogs_assert(stream->common.server);
    if (answers_in_the_library) {
        answering_server = *stream->common.server;
        answering_actions.send_response = answer_of_the_library;
        answering_server.actions = &answering_actions;
        stream->common.server = &answering_server;
    }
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

static void stream_answered(fake_stream_t *stream, int status, const char *content, size_t content_len,
        const char *content_type, const char *location, const char *title, const char *detail, const char *cause)
{
    stream->open = false;
    stream->status = status;
    stream_free_strings(stream);
    stream->content = NULL;
    stream->content_len = 0;
    if (content) {
        /* the body may hold binary parts (an N2 container starts with a zero octet): kept as long as it is */
        stream->content = ogs_malloc(content_len + 1);
        memcpy(stream->content, content, content_len);
        stream->content[content_len] = '\0';
        stream->content_len = content_len;
    }
    stream->content_type = content_type ? ogs_strdup(content_type) : NULL;
    stream->location = location ? ogs_strdup(location) : NULL;
    stream->title = title ? ogs_strdup(title) : NULL;
    stream->detail = detail ? ogs_strdup(detail) : NULL;
    stream->cause = cause ? ogs_strdup(cause) : NULL;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
bool __wrap_ogs_sbi_server_send_method_not_allowed(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message,
        const char *allow);
ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    ogs_hash_t *headers = response->http.headers;

    stream_answered((fake_stream_t *)stream, response->status, response->http.content, response->http.content_length,
            headers ? ogs_hash_get(headers, OGS_SBI_CONTENT_TYPE, OGS_HASH_KEY_STRING) : NULL,
            headers ? ogs_hash_get(headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING) : NULL, NULL, NULL, NULL);
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)message;
    stream_answered((fake_stream_t *)stream, status, NULL, 0, NULL, NULL, title, detail, cause);
    return true;
}

/* The 405 of the AMF carries the methods of the resource in an Allow header field, TS 29.500 V19.7.1 clause 5.2.7.2; the test
 * takes the status, the title and the Allow value (as the detail) */
bool __wrap_ogs_sbi_server_send_method_not_allowed(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message,
        const char *allow)
{
    (void)message;
    stream_answered((fake_stream_t *)stream, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, NULL, 0, NULL, NULL,
            "Method Not Allowed", allow, NULL);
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
static char *notified[NUM_NOTIFIED];                /* the body, as long as it is (binary parts hold zero octets) */
static size_t notified_len[NUM_NOTIFIED];
static char *notified_type[NUM_NOTIFIED];           /* the Content-Type header */
static char *notified_method[NUM_NOTIFIED];
static char *notified_uri[NUM_NOTIFIED];
static ogs_sbi_client_cb_f notified_cb[NUM_NOTIFIED];   /* what the AMF does with the answer of the consumer, and its data */
static void *notified_data[NUM_NOTIFIED];
static int num_notified;

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    (void)client;
    if (num_notified < NUM_NOTIFIED) {
        ogs_hash_t *headers = request->http.headers;
        const char *type = headers ? ogs_hash_get(headers, OGS_SBI_CONTENT_TYPE, OGS_HASH_KEY_STRING) : NULL;
        size_t len = request->http.content ? request->http.content_length : 0;
        char *copy = ogs_malloc(len + 1);

        if (len)
            memcpy(copy, request->http.content, len);
        copy[len] = '\0';
        notified[num_notified] = copy;
        notified_len[num_notified] = len;
        notified_type[num_notified] = type ? ogs_strdup(type) : NULL;
        notified_method[num_notified] = request->h.method ? ogs_strdup(request->h.method) : NULL;
        notified_uri[num_notified] = request->h.uri ? ogs_strdup(request->h.uri) : NULL;
        notified_cb[num_notified] = client_cb;
        notified_data[num_notified] = data;
        num_notified++;
    }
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
    bool successful;                    /* a successful outcome of a procedure of the gNB */
    bool unsuccessful;                  /* an unsuccessful outcome of a procedure of the gNB */
    int cause_group;                    /* of the Cause IE of a Transport Failure: the NGAP_Cause_PR_ value */
    long cause;
    bool has_session_id;
    char service_id[8];
    bool has_nid;
    char nid[16];
    size_t container_len;               /* the MBS Session Setup or Modification Request Transfer IE, if the request has one */
    uint8_t container[8];
    bool has_area_session_id;           /* of a Multicast Session Update Request */
    long area_session_id;
    int paging_tais;                    /* of a Multicast Group Paging: how many TAIs its paging areas hold, and the first TAC */
    uint32_t paging_tac;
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

/* The value of the Cause of the group it is in */
static long cause_value(const NGAP_Cause_t *cause)
{
    switch (cause->present) {
    case NGAP_Cause_PR_radioNetwork: return cause->choice.radioNetwork;
    case NGAP_Cause_PR_transport: return cause->choice.transport;
    case NGAP_Cause_PR_nas: return cause->choice.nas;
    case NGAP_Cause_PR_protocol: return cause->choice.protocol;
    case NGAP_Cause_PR_misc: return cause->choice.misc;
    default: return -1;
    }
}

/* The octets of a transfer IE, up to what sent_t holds */
static void read_container(const OCTET_STRING_t *transfer, sent_t *out)
{
    out->container_len = transfer->size < sizeof(out->container) ? transfer->size : sizeof(out->container);
    memcpy(out->container, transfer->buf, out->container_len);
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
                        else if (ie->value.present ==
                                NGAP_BroadcastSessionSetupRequestIEs__value_PR_OCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer_)
                            read_container(&ie->value.choice.OCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer_, s);
                    }
                } else if (m->value.present == NGAP_InitiatingMessage__value_PR_BroadcastSessionModificationRequest) {
                    NGAP_BroadcastSessionModificationRequest_t *r = m->value.choice.BroadcastSessionModificationRequest;

                    for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
                        NGAP_BroadcastSessionModificationRequestIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

                        if (ie->value.present == NGAP_BroadcastSessionModificationRequestIEs__value_PR_MBS_SessionID)
                            read_session_id(ie->value.choice.MBS_SessionID, s);
                        else if (ie->value.present ==
                                NGAP_BroadcastSessionModificationRequestIEs__value_PR_OCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer_)
                            read_container(&ie->value.choice.OCTET_STRING_CONTAINING_MBSSessionSetupOrModRequestTransfer_, s);
                    }
                } else if (m->value.present == NGAP_InitiatingMessage__value_PR_MulticastSessionActivationRequest) {
                    NGAP_MulticastSessionActivationRequest_t *r = m->value.choice.MulticastSessionActivationRequest;

                    for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
                        NGAP_MulticastSessionActivationRequestIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

                        if (ie->value.present == NGAP_MulticastSessionActivationRequestIEs__value_PR_MBS_SessionID)
                            read_session_id(ie->value.choice.MBS_SessionID, s);
                        else if (ie->value.present ==
                                NGAP_MulticastSessionActivationRequestIEs__value_PR_OCTET_STRING_CONTAINING_MulticastSessionActivationRequestTransfer_)
                            read_container(&ie->value.choice.OCTET_STRING_CONTAINING_MulticastSessionActivationRequestTransfer_, s);
                    }
                } else if (m->value.present == NGAP_InitiatingMessage__value_PR_MulticastSessionDeactivationRequest) {
                    NGAP_MulticastSessionDeactivationRequest_t *r = m->value.choice.MulticastSessionDeactivationRequest;

                    for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
                        NGAP_MulticastSessionDeactivationRequestIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

                        if (ie->value.present == NGAP_MulticastSessionDeactivationRequestIEs__value_PR_MBS_SessionID)
                            read_session_id(ie->value.choice.MBS_SessionID, s);
                        else if (ie->value.present ==
                                NGAP_MulticastSessionDeactivationRequestIEs__value_PR_OCTET_STRING_CONTAINING_MulticastSessionDeactivationRequestTransfer_)
                            read_container(&ie->value.choice.OCTET_STRING_CONTAINING_MulticastSessionDeactivationRequestTransfer_, s);
                    }
                } else if (m->value.present == NGAP_InitiatingMessage__value_PR_MulticastSessionUpdateRequest) {
                    NGAP_MulticastSessionUpdateRequest_t *r = m->value.choice.MulticastSessionUpdateRequest;

                    for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
                        NGAP_MulticastSessionUpdateRequestIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

                        if (ie->value.present == NGAP_MulticastSessionUpdateRequestIEs__value_PR_MBS_SessionID)
                            read_session_id(ie->value.choice.MBS_SessionID, s);
                        else if (ie->value.present == NGAP_MulticastSessionUpdateRequestIEs__value_PR_MBS_AreaSessionID) {
                            s->has_area_session_id = true;
                            s->area_session_id = *ie->value.choice.MBS_AreaSessionID;
                        } else if (ie->value.present ==
                                NGAP_MulticastSessionUpdateRequestIEs__value_PR_OCTET_STRING_CONTAINING_MulticastSessionUpdateRequestTransfer_)
                            read_container(&ie->value.choice.OCTET_STRING_CONTAINING_MulticastSessionUpdateRequestTransfer_, s);
                    }
                } else if (m->value.present == NGAP_InitiatingMessage__value_PR_MulticastGroupPaging) {
                    NGAP_MulticastGroupPaging_t *r = m->value.choice.MulticastGroupPaging;

                    for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
                        NGAP_MulticastGroupPagingIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

                        if (ie->value.present == NGAP_MulticastGroupPagingIEs__value_PR_MBS_SessionID)
                            read_session_id(ie->value.choice.MBS_SessionID, s);
                        else if (ie->value.present == NGAP_MulticastGroupPagingIEs__value_PR_MulticastGroupPagingAreaList) {
                            const NGAP_MulticastGroupPagingAreaList_t *list = ie->value.choice.MulticastGroupPagingAreaList;
                            int a, t;

                            for (a = 0; a < list->list.count; a++) {
                                const NGAP_MulticastGroupPagingAreaItem_t *item = list->list.array[a];
                                const struct NGAP_MBS_AreaTAIList *tais =
                                    item->multicastGroupPagingArea->mBS_AreaTAIList;

                                for (t = 0; t < tais->list.count; t++) {
                                    ogs_5gs_tai_t tai;

                                    ogs_ngap_ASN_to_5gs_tai(tais->list.array[t], &tai);
                                    if (s->paging_tais == 0)
                                        s->paging_tac = tai.tac.v;
                                    s->paging_tais++;
                                }
                            }
                        }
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
                if (m->value.present == NGAP_UnsuccessfulOutcome__value_PR_DistributionSetupFailure) {
                    NGAP_DistributionSetupFailure_t *r = m->value.choice.DistributionSetupFailure;

                    for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
                        NGAP_DistributionSetupFailureIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

                        if (ie->value.present == NGAP_DistributionSetupFailureIEs__value_PR_MBS_SessionID)
                            read_session_id(ie->value.choice.MBS_SessionID, s);
                        else if (ie->value.present == NGAP_DistributionSetupFailureIEs__value_PR_Cause) {
                            s->cause_group = ie->value.choice.Cause->present;
                            s->cause = cause_value(ie->value.choice.Cause);
                        } else if (ie->value.present ==
                                NGAP_DistributionSetupFailureIEs__value_PR_OCTET_STRING_CONTAINING_MBS_DistributionSetupUnsuccessfulTransfer_)
                            read_container(&ie->value.choice.OCTET_STRING_CONTAINING_MBS_DistributionSetupUnsuccessfulTransfer_, s);
                    }
                }
                if (m->value.present == NGAP_UnsuccessfulOutcome__value_PR_BroadcastSessionTransportFailure) {
                    NGAP_BroadcastSessionTransportFailure_t *r = m->value.choice.BroadcastSessionTransportFailure;

                    for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
                        NGAP_BroadcastSessionTransportFailureIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

                        if (ie->value.present == NGAP_BroadcastSessionTransportFailureIEs__value_PR_MBS_SessionID)
                            read_session_id(ie->value.choice.MBS_SessionID, s);
                        else if (ie->value.present == NGAP_BroadcastSessionTransportFailureIEs__value_PR_Cause) {
                            const NGAP_Cause_t *cause = ie->value.choice.Cause;

                            s->cause_group = cause->present;
                            s->cause = cause_value(cause);
                        } else if (ie->value.present ==
                                NGAP_BroadcastSessionTransportFailureIEs__value_PR_OCTET_STRING_CONTAINING_BroadcastTransportFailureTransfer_)
                            read_container(&ie->value.choice.OCTET_STRING_CONTAINING_BroadcastTransportFailureTransfer_, s);
                    }
                }
            }
            else if (pdu.present == NGAP_NGAP_PDU_PR_successfulOutcome) {
                NGAP_SuccessfulOutcome_t *m = pdu.choice.successfulOutcome;

                s->successful = true;
                s->procedure = m->procedureCode;
                if (m->value.present == NGAP_SuccessfulOutcome__value_PR_DistributionSetupResponse) {
                    NGAP_DistributionSetupResponse_t *r = m->value.choice.DistributionSetupResponse;

                    for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
                        NGAP_DistributionSetupResponseIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

                        if (ie->value.present == NGAP_DistributionSetupResponseIEs__value_PR_MBS_SessionID)
                            read_session_id(ie->value.choice.MBS_SessionID, s);
                        else if (ie->value.present == NGAP_DistributionSetupResponseIEs__value_PR_MBS_AreaSessionID) {
                            s->has_area_session_id = true;
                            s->area_session_id = *ie->value.choice.MBS_AreaSessionID;
                        } else if (ie->value.present ==
                                NGAP_DistributionSetupResponseIEs__value_PR_OCTET_STRING_CONTAINING_MBS_DistributionSetupResponseTransfer_)
                            read_container(&ie->value.choice.OCTET_STRING_CONTAINING_MBS_DistributionSetupResponseTransfer_, s);
                    }
                } else if (m->value.present == NGAP_SuccessfulOutcome__value_PR_DistributionReleaseResponse) {
                    NGAP_DistributionReleaseResponse_t *r = m->value.choice.DistributionReleaseResponse;

                    for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
                        NGAP_DistributionReleaseResponseIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

                        if (ie->value.present == NGAP_DistributionReleaseResponseIEs__value_PR_MBS_SessionID)
                            read_session_id(ie->value.choice.MBS_SessionID, s);
                        else if (ie->value.present == NGAP_DistributionReleaseResponseIEs__value_PR_MBS_AreaSessionID) {
                            s->has_area_session_id = true;
                            s->area_session_id = *ie->value.choice.MBS_AreaSessionID;
                        }
                    }
                }
                if (m->value.present == NGAP_SuccessfulOutcome__value_PR_BroadcastSessionTransportResponse) {
                    NGAP_BroadcastSessionTransportResponse_t *r = m->value.choice.BroadcastSessionTransportResponse;

                    for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
                        NGAP_BroadcastSessionTransportResponseIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

                        if (ie->value.present == NGAP_BroadcastSessionTransportResponseIEs__value_PR_MBS_SessionID)
                            read_session_id(ie->value.choice.MBS_SessionID, s);
                        else if (ie->value.present ==
                                NGAP_BroadcastSessionTransportResponseIEs__value_PR_OCTET_STRING_CONTAINING_BroadcastTransportResponseTransfer_)
                            read_container(&ie->value.choice.OCTET_STRING_CONTAINING_BroadcastTransportResponseTransfer_, s);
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

/* BROADCAST SESSION SETUP RESPONSE of the gNB, with a Response Transfer opaque to the AMF if \p transfer_ie */
static void gnb_sends_setup_response_with(amf_gnb_t *gnb, const char *service_id, const char *nid, bool transfer_ie)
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

    if (transfer_ie) {
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(response->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBSSessionSetupResponseTransfer;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present =
            NGAP_BroadcastSessionSetupResponseIEs__value_PR_OCTET_STRING_CONTAINING_MBSSessionSetupOrModResponseTransfer_;
        ogs_asn_buffer_to_OCTET_STRING((void *)transfer, sizeof(transfer),
                &ie->value.choice.OCTET_STRING_CONTAINING_MBSSessionSetupOrModResponseTransfer_);
    }

    deliver(&pdu, gnb, ngap_handle_broadcast_session_setup_response);
}

static void gnb_sends_setup_response(amf_gnb_t *gnb, const char *service_id, const char *nid)
{
    gnb_sends_setup_response_with(gnb, service_id, nid, true);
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

/* BROADCAST SESSION RELEASE RESPONSE of the gNB, with a Broadcast Session Release Response Transfer of \p transfer_len octets if
 * \p transfer is given */
static void gnb_sends_release_response_with(amf_gnb_t *gnb, const char *service_id, const char *nid, const uint8_t *transfer,
        size_t transfer_len)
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

    if (transfer) {
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(response->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBSSessionReleaseResponseTransfer;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present =
            NGAP_BroadcastSessionReleaseResponseIEs__value_PR_OCTET_STRING_CONTAINING_MBSSessionReleaseResponseTransfer_;
        ogs_asn_buffer_to_OCTET_STRING((void *)transfer, transfer_len,
                &ie->value.choice.OCTET_STRING_CONTAINING_MBSSessionReleaseResponseTransfer_);
    }

    deliver(&pdu, gnb, ngap_handle_broadcast_session_release_response);
}

static void gnb_sends_release_response(amf_gnb_t *gnb, const char *service_id, const char *nid)
{
    gnb_sends_release_response_with(gnb, service_id, nid, NULL, 0);
}

/* BROADCAST SESSION RELEASE REQUIRED of the gNB: the MBS Session ID and the Cause (radio network, unspecified) */
static void gnb_sends_release_required(amf_gnb_t *gnb, const char *service_id, const char *nid)
{
    ogs_ngap_message_t pdu;
    NGAP_InitiatingMessage_t *initiating;
    NGAP_BroadcastSessionReleaseRequired_t *required;
    NGAP_BroadcastSessionReleaseRequiredIEs_t *ie;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = initiating = ogs_calloc(1, sizeof(*initiating));
    initiating->procedureCode = NGAP_ProcedureCode_id_BroadcastSessionReleaseRequired;
    initiating->criticality = NGAP_Criticality_reject;
    initiating->value.present = NGAP_InitiatingMessage__value_PR_BroadcastSessionReleaseRequired;
    required = ogs_calloc(1, sizeof(*required));
    initiating->value.choice.BroadcastSessionReleaseRequired = required;
    required->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_BroadcastSessionReleaseRequired);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(required->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_BroadcastSessionReleaseRequiredIEs__value_PR_MBS_SessionID;
    ie->value.choice.MBS_SessionID = ogs_calloc(1, sizeof(NGAP_MBS_SessionID_t));
    set_session_id(ie->value.choice.MBS_SessionID, service_id, nid);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(required->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_Cause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_BroadcastSessionReleaseRequiredIEs__value_PR_Cause;
    ie->value.choice.Cause = ogs_calloc(1, sizeof(NGAP_Cause_t));
    ie->value.choice.Cause->present = NGAP_Cause_PR_radioNetwork;
    ie->value.choice.Cause->choice.radioNetwork = NGAP_CauseRadioNetwork_unspecified;

    deliver(&pdu, gnb, ngap_handle_broadcast_session_release_required);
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

/* The handler is given the request \p data and the N2 MBS Session Management container as the part "n2" of the multipart message */
static fake_stream_t *create_handled(OpenAPI_context_create_req_data_t *data)
{
    static const uint8_t container[] = { 0x00, 0x01, 0x02, 0x03 };
    fake_stream_t *stream = new_stream();
    ogs_sbi_message_t recvmsg;
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, sizeof(container));

    ogs_pkbuf_put_data(pkbuf, container, sizeof(container));
    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.ContextCreateReqData = data;
    recvmsg.num_of_part = 1;
    recvmsg.part[0].content_id = (char *)"n2";
    recvmsg.part[0].pkbuf = pkbuf;
    last_create_ok = data && amf_namf_handle_mbs_broadcast_context_create((ogs_sbi_stream_t *)stream, &recvmsg);
    ogs_pkbuf_free(pkbuf);
    return stream;
}

static OpenAPI_context_create_req_data_t *parse_create_json(const char *json)
{
    cJSON *body = cJSON_Parse(json);
    OpenAPI_context_create_req_data_t *data = body ? OpenAPI_context_create_req_data_parseFromJSON(body) : NULL;

    CHECK(data != NULL);
    if (body)
        cJSON_Delete(body);
    return data;
}

static fake_stream_t *context_create(const char *service_id, const char *nid, const int *areas, const uint32_t *tacs,
        int num_areas)
{
    char *json = create_json(service_id, nid, areas, tacs, num_areas);
    OpenAPI_context_create_req_data_t *data = parse_create_json(json);
    fake_stream_t *stream = create_handled(data);

    ogs_free(json);
    if (data)
        OpenAPI_context_create_req_data_free(data);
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

/* The N2 MBS Session Management container that the requests of consumer_sends() carry: a test sets it to tell one from another */
static uint8_t consumer_container[4] = { 0x00, 0x01, 0x02, 0x03 };

/*
 * A request of the consumer as the SBI server hands it to the AMF, and the AMF's state machine takes it: the method, the
 * path below the API root \p api (of the broadcast API for consumer_sends()), and the body, as multipart/related with the N2 MBS Session Management container as its
 * binary part ("n2") if \p with_n2, as JSON alone if not, none if \p json is NULL. The stream the response goes on is
 * returned.
 */
static fake_stream_t *consumer_sends_at(const char *api, const char *method, const char *path, const char *json,
        bool with_n2)
{
    static const char boundary[] = "=-test-boundary";
    fake_stream_t *stream = new_stream();
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    amf_event_t e;
    ogs_fsm_t fsm;

    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    {
        /* as the SBI server does: the URI of the request has the path, and the parameters of the query are kept apart */
        const char *query = strchr(path, '?');
        char *key;

        request->h.uri = ogs_msprintf("%s%.*s", api, (int)(query ? (size_t)(query - path) : strlen(path)), path);
        if (query) {
            key = ogs_strdup(query + 1);
            ogs_assert(key);
            for (char *pair = strtok(key, "&"); pair; pair = strtok(NULL, "&")) {
                char *value = strchr(pair, '=');

                if (value)
                    *value++ = '\0';
                ogs_sbi_header_set(request->http.params, pair, value ? value : "");
            }
            ogs_free(key);
        }
    }
    if (json && with_n2) {
        char *head = ogs_msprintf("--%s\r\nContent-Type: application/json\r\n\r\n%s\r\n--%s\r\n"
                "Content-Id: n2\r\nContent-Type: application/vnd.3gpp.ngap\r\n\r\n", boundary, json, boundary);
        char *tail = ogs_msprintf("\r\n--%s--\r\n", boundary);
        size_t head_len = strlen(head), tail_len = strlen(tail);
        char *content_type = ogs_msprintf("multipart/related; type=\"application/json\"; boundary=\"%s\"", boundary);

        request->http.content = ogs_malloc(head_len + sizeof(consumer_container) + tail_len + 1);
        memcpy(request->http.content, head, head_len);
        memcpy(request->http.content + head_len, consumer_container, sizeof(consumer_container));
        memcpy(request->http.content + head_len + sizeof(consumer_container), tail, tail_len + 1);
        request->http.content_length = head_len + sizeof(consumer_container) + tail_len;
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

static fake_stream_t *consumer_sends(const char *method, const char *path, const char *json, bool with_n2)
{
    return consumer_sends_at("/namf-mbs-bc/v1", method, path, json, with_n2);
}

/* \p json without the member \p drop and with the member \p add_key of the JSON text \p add_json, if they are given */
static char *json_edit(char *json, const char *drop, const char *add_key, const char *add_json)
{
    cJSON *object = cJSON_Parse(json);
    char *printed, *copy;

    ogs_free(json);
    ogs_assert(object);
    if (drop)
        cJSON_DeleteItemFromObject(object, drop);
    if (add_key)
        cJSON_AddItemToObject(object, add_key, cJSON_Parse(add_json));
    printed = cJSON_PrintUnformatted(object);
    copy = ogs_strdup(printed);
    cJSON_free(printed);
    cJSON_Delete(object);
    return copy;
}

/*
 * What a multipart message of the AMF is: the Content-Type header, and the body parts of the content. The first body part is
 * the JSON one; each part after it is binary, and is counted as an NGAP part if it has a Content-Id header and the content
 * type application/vnd.3gpp.ngap. The "contentId" attributes of the JSON part are the references to the binary parts, and are
 * counted as found if some binary part has that Content-Id.
 */
typedef struct multipart_s {
    bool typed;                 /* multipart/related, with the "type" parameter application/json */
    bool json_root;             /* the first body part is application/json */
    int binary_parts;
    int ngap_parts;
    int refs;
    int refs_found;
} multipart_t;

#define NUM_PART_IDS 8

/* strstr() over \p len octets: the content holds binary parts */
static const char *find_in(const char *hay, size_t len, const char *needle)
{
    size_t n = strlen(needle), i;

    for (i = 0; i + n <= len; i++)
        if (memcmp(hay + i, needle, n) == 0)
            return hay + i;
    return NULL;
}

static void inspect_multipart(const char *content_type, const char *content, size_t len, multipart_t *m)
{
    static const char reference[] = "\"contentId\":\"";
    char boundary[64] = "", delimiter[80], ids[NUM_PART_IDS][64], json[4096] = "";
    int num_ids = 0, index = 0, i, j;
    const char *b, *part, *ref, *end = content + len;

    memset(m, 0, sizeof(*m));
    if (!content_type || !content)
        return;
    m->typed = strncmp(content_type, "multipart/related", strlen("multipart/related")) == 0 &&
        strstr(content_type, "type=\"application/json\"") != NULL;
    b = strstr(content_type, "boundary=\"");
    if (!b)
        return;
    b += strlen("boundary=\"");
    for (i = 0; b[i] && b[i] != '"' && i < (int)sizeof(boundary) - 1; i++)
        boundary[i] = b[i];
    snprintf(delimiter, sizeof(delimiter), "--%s", boundary);

    for (part = find_in(content, len, delimiter); part; index++) {
        const char *headers = part + strlen(delimiter), *body, *next;
        char head[256];
        size_t head_len;

        if (headers[0] == '-' && headers[1] == '-')
            break;
        body = find_in(headers, (size_t)(end - headers), "\r\n\r\n");
        next = find_in(headers, (size_t)(end - headers), delimiter);
        if (!body || !next || body > next)
            break;
        head_len = (size_t)(body - headers) < sizeof(head) - 1 ? (size_t)(body - headers) : sizeof(head) - 1;
        memcpy(head, headers, head_len);
        head[head_len] = '\0';
        body += strlen("\r\n\r\n");
        if (index == 0) {
            size_t body_len = (size_t)(next - body) < sizeof(json) - 1 ? (size_t)(next - body) : sizeof(json) - 1;

            m->json_root = strstr(head, "Content-Type: application/json") != NULL;
            memcpy(json, body, body_len);
            json[body_len] = '\0';
        } else {
            const char *id = strstr(head, "Content-Id: ");

            m->binary_parts++;
            if (id && strstr(head, "Content-Type: application/vnd.3gpp.ngap") != NULL && num_ids < NUM_PART_IDS) {
                m->ngap_parts++;
                id += strlen("Content-Id: ");
                for (i = 0; id[i] && id[i] != '\r' && id[i] != '\n' && i < 63; i++)
                    ids[num_ids][i] = id[i];
                ids[num_ids][i] = '\0';
                num_ids++;
            }
        }
        part = next;
    }

    for (ref = strstr(json, reference); ref; ref = strstr(ref, reference)) {
        char value[64];

        ref += strlen(reference);
        for (i = 0; ref[i] && ref[i] != '"' && i < 63; i++)
            value[i] = ref[i];
        value[i] = '\0';
        m->refs++;
        for (j = 0; j < num_ids; j++)
            if (strcmp(ids[j], value) == 0) {
                m->refs_found++;
                break;
            }
    }
}

/* The notifications caught so far are dropped */
static void forget_notified(void)
{
    int i;

    for (i = 0; i < num_notified; i++) {
        /* a notification that carries data waits for its answer: it is given none, which frees the data */
        if (notified_cb[i] && notified_data[i])
            notified_cb[i](OGS_DONE, NULL, notified_data[i]);
        ogs_free(notified[i]);
        ogs_free(notified_type[i]);
        ogs_free(notified_method[i]);
        ogs_free(notified_uri[i]);
        notified[i] = notified_type[i] = notified_method[i] = notified_uri[i] = NULL;
        notified_cb[i] = NULL;
        notified_data[i] = NULL;
    }
    num_notified = 0;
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
    forget_notified();
    {
        amf_mbs_comm_transfer_t *transfer, *next_transfer;
        amf_mbs_comm_pending_t *pending, *next_pending;

        ogs_list_for_each_safe(&amf_self()->amf_mbs_comm_transfer_list, next_transfer, transfer)
            amf_mbs_comm_transfer_remove(transfer);
        ogs_list_for_each_safe(&amf_self()->amf_mbs_comm_pending_list, next_pending, pending)
            amf_mbs_comm_pending_remove(pending);
    }
    amf_self()->mbs_report_required_release = false;
    amf_self()->mbs_report_ng_ran_failure = false;
    for (i = 0; i < num_streams; i++) {
        streams[i].open = false;
        stream_free_strings(&streams[i]);
    }
    num_streams = 0;
    memcpy(consumer_container, "\x00\x01\x02\x03", sizeof(consumer_container));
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
 * A node that serves the areas of both contexts is sent the Setup Request of the first and, for the second, a Modification
 * Request that adds its areas to the session that the node has; the responses of the node name the MBS session alone, and
 * answer the requests in the order they were sent.
 *
 * TS 38.413 V19.4.0 clause 8.17.2.1: “The purpose of the Broadcast Session Modification procedure is to request the NG-RAN node to update the MBS session resources or the area related to a previously established broadcast MBS session.”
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
    CHECK(sent[1].procedure == NGAP_ProcedureCode_id_BroadcastSessionModification);

    gnb_sends_setup_response(both, "000001", NULL);
    CHECK(first->status == 201 && second->status == 0);
    gnb_sends_modification_response(both, "000001", NULL, false);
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
 * Case d2ad3d471538 (the ContextStatusNotify of a ContextCreate with several Area Session IDs names the Area Session ID), from
 * these clauses:
 * TS 29.518 V19.8.0 clause 5.6.2.2: "For a location dependent MBS service, one single ContextCreate service operation is performed per MBS session (for a given AMF)."
 * TS 29.518 V19.8.0 clause 5.6.2.2: "There shall be only one broadcast MBS session context per MBS session, or per MBS session and Area Session ID for an MBS session with Location dependent Broadcast service."
 * TS 29.518 V19.8.0 clause 5.6.2.5: "Area Session ID, if this is a Location dependent broadcast MBS service;"
 * One ContextCreate lists two Area Session IDs: the AMF keeps a context for each Area Session ID in the one resource, and a
 * ContextStatusNotify is for one of them, so the completion of the session start is notified once for each Area Session ID, each
 * with the Area Session ID it is for.
 */
static void test_d2ad3d471538_a_create_with_several_areas_is_notified_for_each_area_session_id(void)
{
    const int areas[2] = { 1, 2 };
    const uint32_t tacs[2] = { TAC_A, TAC_B };
    amf_gnb_t *a, *b;
    int i, found_1 = 0, found_2 = 0;

    reset();
    a = add_gnb(&tacs[0], 1);
    b = add_gnb(&tacs[1], 1);
    context_create("000001", NULL, areas, tacs, 2);
    CHECK(num_contexts() == 1);
    gnb_sends_setup_response(a, "000001", NULL);
    gnb_sends_setup_response(b, "000001", NULL);

    CHECK(num_notified == 2);
    for (i = 0; i < num_notified; i++) {
        CHECK(strstr(notified[i], "MBS_SESSION_START_COMPLETE") != NULL);
        if (strstr(notified[i], "\"areaSessionId\":1"))
            found_1++;
        if (strstr(notified[i], "\"areaSessionId\":2"))
            found_2++;
    }
    CHECK(found_1 == 1 && found_2 == 1);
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
static void test_21cdfddc45d2_09eb6835ac97_5d9862630975_a_post_on_mbs_contexts_is_a_context_create(void)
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
static void test_82a76cb68cb4_cb1eaccc9979_b1f7e02a7468_a_post_on_update_of_a_context_is_a_context_update(void)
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
static void test_3f30b1ad807e_b1f7e02a7468_a_delete_on_a_context_is_a_context_release(void)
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
static void test_ba5be0188a43_2a9bc01be1ba_93ebda509140_7c78b27ab149_35360f99612e_location_is_the_uri_of_the_context(void)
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

/* The TAI list of an MBS service area of the TAC \p tac, as the JSON of a request has it */
#define TAI_AREA_JSON(tac) "{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"" tac "\"}]}"

/* A failure the AMF answered with: the status, with the ProblemDetails (which the SBI server makes of the title the AMF gives) */
static bool problem(const fake_stream_t *stream, int status)
{
    return stream->status == status && stream->title;
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: "There shall be only one broadcast MBS session context per MBS session, or per MBS
 * session and Area Session ID for an MBS session with Location dependent Broadcast service."
 * A ContextCreate for the Area Session IDs 1 and 2 of a TMGI that holds a context of the Area Session ID 1 and one of the Area
 * Session ID 2 replaces both: no Area Session ID has two contexts afterwards. The context of the Area Session ID 3 is not
 * its business and stays; the consumers of the two replaced contexts are answered.
 */
static void test_edd8bcb6e7f9_create_of_two_area_session_ids_replaces_the_context_of_each(void)
{
    const int area_1 = 1, area_2 = 2, area_3 = 3;
    const int both[2] = { 1, 2 };
    const uint32_t tacs_both[2] = { TAC_A, TAC_B };
    const uint32_t tac_a = TAC_A, tac_b = TAC_B;
    fake_stream_t *first, *second, *third, *replacing;

    reset();
    add_gnb(&tac_a, 1);
    add_gnb(&tac_b, 1);

    first = context_create("000001", NULL, &area_1, &tac_a, 1);
    second = context_create("000001", NULL, &area_2, &tac_b, 1);
    third = context_create("000001", NULL, &area_3, &tac_a, 1);
    CHECK(num_contexts() == 3);

    replacing = context_create("000001", NULL, both, tacs_both, 2);
    CHECK(last_create_ok);
    CHECK(num_contexts() == 2);
    CHECK(first->status == 500 && second->status == 500);
    CHECK(third->open && third->status == 0);
    CHECK(replacing->open);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: "There shall be only one broadcast MBS session context per MBS session, or per MBS
 * session and Area Session ID for an MBS session with Location dependent Broadcast service."
 * A ContextUpdate that gives a context an Area Session ID that another context of the MBS session serves would make two contexts
 * of one Area Session ID: it is refused, and the context is as it was. An update that keeps the Area Session IDs of the
 * context and adds one that no other context serves is not refused.
 */
static void test_edd8bcb6e7f9_update_to_an_area_session_id_of_another_context_is_refused(void)
{
    const int area_1 = 1, area_2 = 2;
    const uint32_t tac_a = TAC_A, tac_b = TAC_B;
    amf_gnb_t *a, *b;
    fake_stream_t *first, *second, *refused, *accepted;
    amf_mbs_context_t *ctx_b;
    sent_t sent[NUM_SENT];

    reset();
    a = add_gnb(&tac_a, 1);
    b = add_gnb(&tac_b, 1);
    first = context_create("000001", NULL, &area_1, &tac_a, 1);
    second = context_create("000001", NULL, &area_2, &tac_b, 1);
    gnb_sends_setup_response(a, "000001", NULL);
    gnb_sends_setup_response(b, "000001", NULL);
    CHECK(first->status == 201 && second->status == 201);
    ctx_b = amf_mbs_context_find_by_ref(ref_of(second));
    CHECK(ctx_b != NULL);
    if (!ctx_b)
        return;
    take_sent(a, sent);
    take_sent(b, sent);

    refused = context_update(ref_of(second), "{\"mbsServiceAreaInfoList\":[{\"areaSessionId\":1,\"mbsServiceArea\":"
            TAI_AREA_JSON("000002") "}]}");
    CHECK(problem(refused, 400));
    CHECK(refused->cause && strcmp(refused->cause, "OPTIONAL_IE_INCORRECT") == 0);
    CHECK(take_sent(a, sent) == 0 && take_sent(b, sent) == 0);
    CHECK(ctx_b->area_session_id == 2);
    CHECK(ogs_list_count(&ctx_b->area_items) == 1);
    CHECK(num_contexts() == 2);

    accepted = context_update(ref_of(second), "{\"mbsServiceAreaInfoList\":[{\"areaSessionId\":2,\"mbsServiceArea\":"
            TAI_AREA_JSON("000002") "},{\"areaSessionId\":3,\"mbsServiceArea\":" TAI_AREA_JSON("000002") "}]}");
    CHECK(accepted->status != 400);
    CHECK(ogs_list_count(&ctx_b->area_items) == 2);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: "The ContextCreate service operation shall be used by the NF Service Consumer (e.g.
 * MB-SMF) to request the AMF to create a broadcast MBS session context."
 * The AMF makes the broadcast MBS session context of the request: the MBS session it names, the S-NSSAI and the notification URI
 * it gives, and sets the session up in the NG-RAN node that serves its service area, whose Setup Request names the session.
 */
static void test_75922fc33955_context_create_makes_the_broadcast_mbs_session_context(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    fake_stream_t *created;
    amf_mbs_context_t *ctx;
    sent_t sent[NUM_SENT];
    char *json;

    reset();
    a = add_gnb(&tac_a, 1);
    json = json_edit(create_json("000001", NULL, NULL, &tac_a, 0), "snssai", "snssai", "{\"sst\":2,\"sd\":\"000001\"}");
    created = consumer_sends("POST", "/mbs-contexts", json, true);
    ogs_free(json);

    CHECK(num_contexts() == 1);
    ctx = ogs_list_first(&amf_self()->amf_mbs_context_list);
    CHECK(ctx && strcmp(ctx->tmgi.mbs_service_id, "000001") == 0);
    CHECK(ctx && ctx->nid == NULL);
    CHECK(ctx && ctx->s_nssai.sst == 2 && ctx->s_nssai.sd.v == 1);
    CHECK(ctx && strcmp(ctx->notify_uri, "http://127.0.0.9:7777/notify") == 0);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "000001") == 0);
    CHECK(created->open);
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(created->status == 201);
    CHECK(created->content && strstr(created->content, "\"mbsServiceId\":\"000001\"") != NULL);
}

/*
 * TS 29.518 V19.8.0 clause 6.5.6.2.2: "This IE shall be included to indicate the S-NSSAI of the MBS session."
 * A ContextCreate request without the S-NSSAI is refused with 400 Bad Request, and makes no context and sends nothing to an
 * NG-RAN node: as the consumer sends it (the request does not parse as ContextCreateReqData) and as the handler is given it.
 */
static void test_52782b27e489_a_context_create_without_snssai_is_refused(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    fake_stream_t *wire, *handled;
    OpenAPI_context_create_req_data_t *data;
    sent_t sent[NUM_SENT];
    char *json;

    reset();
    a = add_gnb(&tac_a, 1);

    json = json_edit(create_json("000001", NULL, NULL, &tac_a, 0), "snssai", NULL, NULL);
    wire = consumer_sends("POST", "/mbs-contexts", json, true);
    ogs_free(json);
    CHECK(problem(wire, 400));
    CHECK(num_contexts() == 0);
    CHECK(take_sent(a, sent) == 0);

    json = create_json("000001", NULL, NULL, &tac_a, 0);
    data = parse_create_json(json);
    ogs_free(json);
    if (data) {
        OpenAPI_snssai_free(data->snssai);
        data->snssai = NULL;
    }
    handled = create_handled(data);
    CHECK(!last_create_ok);
    CHECK(problem(handled, 400));
    CHECK(handled->detail && strstr(handled->detail, "snssai") != NULL);
    CHECK(num_contexts() == 0);
    CHECK(take_sent(a, sent) == 0);
    if (data)
        OpenAPI_context_create_req_data_free(data);
}

/*
 * TS 29.518 V19.8.0 clause 6.5.6.2.2: "Either the mbsServiceAreaInfoList IE or the mbsServiceArea IE shall be present."
 * A ContextCreate request with neither is refused with 400, and so is one with both; one with either alone makes the context.
 */
static void test_b7e226d27429_a_context_create_has_one_of_the_two_service_area_ies(void)
{
    const uint32_t tac_a = TAC_A;
    const int area_1 = 1;
    amf_gnb_t *a;
    fake_stream_t *neither, *both, *service_area, *area_list;
    char *json;

    reset();
    a = add_gnb(&tac_a, 1);

    json = json_edit(create_json("000001", NULL, NULL, &tac_a, 0), "mbsServiceArea", NULL, NULL);
    neither = consumer_sends("POST", "/mbs-contexts", json, true);
    ogs_free(json);
    CHECK(problem(neither, 400));

    json = json_edit(create_json("000001", NULL, NULL, &tac_a, 0), NULL, "mbsServiceAreaInfoList",
            "[{\"areaSessionId\":1,\"mbsServiceArea\":" TAI_AREA_JSON("000001") "}]");
    both = consumer_sends("POST", "/mbs-contexts", json, true);
    ogs_free(json);
    CHECK(problem(both, 400));
    CHECK(num_contexts() == 0);

    json = create_json("000001", NULL, NULL, &tac_a, 0);
    service_area = consumer_sends("POST", "/mbs-contexts", json, true);
    ogs_free(json);
    CHECK(num_contexts() == 1);
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(service_area->status == 201);

    json = create_json("000002", NULL, &area_1, &tac_a, 1);
    area_list = consumer_sends("POST", "/mbs-contexts", json, true);
    ogs_free(json);
    CHECK(num_contexts() == 2);
    gnb_sends_setup_response(a, "000002", NULL);
    CHECK(area_list->status == 201);
}

/*
 * TS 29.518 V19.8.0 clause 6.5.6.2.3: "This IE shall be present and indicate the completion of the MBS session start operation,
 * if the AMF received the NG-RAN responses from all involved NG-RAN(s)."
 * TS 29.518 V19.8.0 clause 6.5.6.2.3: "If this IE is not present, it indicates either of the following conditions (a) not all
 * response are received from NG-RANs, while the maximum response timer is still running, or (b) the AMF has not received the
 * maximum response timer in the request from the MB-SMF and not all response are received from NG-RANs."
 * The 201 Created has no operationStatus when the first NG-RAN node answers and another has not, with a maximum response time
 * that is running or with none, and has MBS_SESSION_START_COMPLETE when the only node has answered.
 */
static void test_db36ca78960f_84d9ac5495d0_ddbec12b20c2_201_has_no_operation_status_while_an_ng_ran_node_has_not_answered(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1;
    fake_stream_t *without_time, *with_time, *complete;
    char *json;

    reset();
    a1 = add_gnb(&tac_a, 1);
    add_gnb(&tac_a, 1);
    without_time = create_on_the_wire("000001", tac_a);
    json = json_edit(create_json("000002", NULL, NULL, &tac_a, 0), NULL, "maxResponseTime", "3600");
    with_time = consumer_sends("POST", "/mbs-contexts", json, true);
    ogs_free(json);

    gnb_sends_setup_response(a1, "000001", NULL);
    gnb_sends_setup_response(a1, "000002", NULL);
    CHECK(without_time->status == 201 && with_time->status == 201);
    CHECK(without_time->content && strstr(without_time->content, "\"operationStatus\"") == NULL);
    CHECK(with_time->content && strstr(with_time->content, "\"operationStatus\"") == NULL);
    CHECK(num_notified == 0);

    reset();
    a1 = add_gnb(&tac_a, 1);
    complete = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a1, "000001", NULL);
    CHECK(complete->status == 201);
    CHECK(complete->content && strstr(complete->content, "\"operationStatus\":\"MBS_SESSION_START_COMPLETE\"") != NULL);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: "The NF Service Consumer may also include the maxResponseTime IE in the request to indicate
 * the maximum response time to receive information about the completion of the Broadcast MBS session establishment."
 * TS 29.518 V19.8.0 clause 5.6.2.2: "If the AMF does not receive responses from all NG-RAN nodes before the maximum response time
 * elapses since the reception of the Namf_MBSBroadcast_ContextCreate Request, then the AMF should send one
 * Namf_MBSBroadcast_ContextStatusNotify request indicating the incompletion of the Broadcast MBS session establishment."
 * The AMF honours the maxResponseTime of a ContextCreate: when it has elapsed (0 seconds) and an NG-RAN node has not answered,
 * one ContextStatusNotify says that the establishment is incomplete; while it runs, or with none given, none is sent; a node's
 * answer after the window completes the session as usual.
 */
static void test_fd289647f428_504999336af4_ea1dbf70bceb_c4ff2fbbd0cc_507ba391f5ac_max_response_time_of_a_context_create_is_honoured(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2;
    fake_stream_t *elapsed, *running, *none;
    amf_mbs_context_t *ctx;
    char *json;

    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    json = json_edit(create_json("000001", NULL, NULL, &tac_a, 0), NULL, "maxResponseTime", "0");
    elapsed = consumer_sends("POST", "/mbs-contexts", json, true);
    ogs_free(json);
    json = json_edit(create_json("000002", NULL, NULL, &tac_a, 0), NULL, "maxResponseTime", "3600");
    running = consumer_sends("POST", "/mbs-contexts", json, true);
    ogs_free(json);
    none = create_on_the_wire("000003", tac_a);

    gnb_sends_setup_response(a1, "000001", NULL);
    gnb_sends_setup_response(a1, "000002", NULL);
    gnb_sends_setup_response(a1, "000003", NULL);
    CHECK(elapsed->status == 201 && running->status == 201 && none->status == 201);
    CHECK(num_notified == 0);

    ctx = amf_mbs_context_find_by_ref(ref_of(running));
    CHECK(ctx != NULL);
    if (ctx)
        amf_namf_handle_mbs_broadcast_response_timeout(ctx->index);
    ctx = amf_mbs_context_find_by_ref(ref_of(none));
    CHECK(ctx != NULL);
    if (ctx)
        amf_namf_handle_mbs_broadcast_response_timeout(ctx->index);
    CHECK(num_notified == 0);

    ctx = amf_mbs_context_find_by_ref(ref_of(elapsed));
    CHECK(ctx != NULL);
    if (ctx)
        amf_namf_handle_mbs_broadcast_response_timeout(ctx->index);
    CHECK(num_notified == 1);
    if (num_notified == 1) {
        CHECK(strstr(notified[0], "\"mbsServiceId\":\"000001\"") != NULL);
        CHECK(strstr(notified[0], "\"operationStatus\":\"MBS_SESSION_START_INCOMPLETE\"") != NULL);
    }

    /* the node that answers late completes the session: the notification of the completion */
    gnb_sends_setup_response(a2, "000002", NULL);
    CHECK(num_notified == 2);
    if (num_notified == 2)
        CHECK(strstr(notified[1], "\"operationStatus\":\"MBS_SESSION_START_COMPLETE\"") != NULL);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: “On failure or redirection, one of the HTTP status code listed in Table 6.5.3.2.3.1-3 shall
 * be returned. For a 4xx/5xx response, the message body may contain a ProblemDetails structure with the "cause" attribute set to
 * one of the application errors listed in Table 6.5.3.2.3.1-3.”
 * Each way a ContextCreate fails is answered with a 4xx or 5xx status that carries a ProblemDetails (with a title), and
 * leaves no context: 400 for a body that is no ContextCreateReqData and for an N2 container that the message does not hold, 404
 * for a resource that does not exist, 405 for a POST on the individual resource, 500 when no NG-RAN node serves the service
 * area, 403 when the AMF holds as many contexts as it can.
 */
static void test_014e70027ed8_failures_of_a_context_create_have_their_status_and_problem_details(void)
{
    const uint32_t tac_a = TAC_A, tac_b = TAC_B;
    amf_gnb_t *a;
    fake_stream_t *failed;
    sent_t sent[NUM_SENT];
    char *json, service_id[16];
    int i, max = ogs_global_conf()->max.mbs.mbs_sessions;

    reset();
    a = add_gnb(&tac_a, 1);

    failed = consumer_sends("POST", "/mbs-contexts", "{", false);
    CHECK(problem(failed, 400));
    json = create_json("000001", NULL, NULL, &tac_a, 0);
    failed = consumer_sends("POST", "/mbs-contexts", json, false);
    ogs_free(json);
    CHECK(problem(failed, 400));
    failed = consumer_sends("POST", "/mbs-contexts/unknown/other", "{}", false);
    CHECK(problem(failed, 404));
    failed = consumer_sends("POST", "/mbs-contexts/unknown", "{}", false);
    CHECK(problem(failed, 405));
    failed = context_create("000001", NULL, NULL, &tac_b, 0);
    CHECK(problem(failed, 500));
    CHECK(num_contexts() == 0);
    CHECK(take_sent(a, sent) == 0);

    for (i = 0; i < max; i++) {
        snprintf(service_id, sizeof(service_id), "%06x", i + 1);
        context_create(service_id, NULL, NULL, &tac_a, 0);
        CHECK(last_create_ok);
    }
    CHECK(num_contexts() == max);
    failed = context_create("ffffff", NULL, NULL, &tac_a, 0);
    CHECK(problem(failed, 403));
    CHECK(num_contexts() == max);
}

/*
 * TS 29.518 V19.8.0 clause 6.5.7.3: “The common application errors defined in the Table 5.2.7.2-1 in TS 29.500 [4] may also be
 * used for the Namf_MBSBroadcast service, and the following application errors listed in Table 6.5.7.3-1 are specific for the
 * Namf_MBSBroadcast service.”
 * The AMF invents no application error: Table 6.5.7.3-1 of this version lists none. It answers the failures of the 500 kind that
 * it detects (no NG-RAN node reachable, an operation already in progress on the context, a release already in progress) with
 * the cause UNSPECIFIED_NF_FAILURE, which the code of the handlers names as the generic cause of a 500 of that table, and the
 * other failures with no cause or that one.
 *
 * The common application errors of Table 5.2.7.2-1 of TS 29.500 are not errors of its own: a body that is not JSON is answered
 * with INVALID_MSG_FORMAT and a path that names no resource with RESOURCE_URI_STRUCTURE_NOT_FOUND, as the table says.
 *
 * TS 29.500 V19.7.1 Table 5.2.7.2-1: "INVALID_MSG_FORMAT | 400 Bad Request | The HTTP request has an invalid format."
 */
static void test_413f58da317f_the_failures_use_no_application_error_of_their_own(void)
{
    const uint32_t tac_a = TAC_A, tac_b = TAC_B;
    amf_gnb_t *a;
    fake_stream_t *refused[8], *pending, *released;
    amf_mbs_context_t *ctx;
    char *json, *path;
    int num = 0, i;

    reset();
    a = add_gnb(&tac_a, 1);

    refused[num++] = context_create("000001", NULL, NULL, &tac_b, 0);
    CHECK(problem(refused[num - 1], 500));
    CHECK(refused[num - 1]->cause && strcmp(refused[num - 1]->cause, "UNSPECIFIED_NF_FAILURE") == 0);

    pending = create_on_the_wire("000002", tac_a);
    ctx = ogs_list_first(&amf_self()->amf_mbs_context_list);
    CHECK(ctx != NULL);
    if (!ctx)
        return;
    path = ogs_msprintf("/mbs-contexts/%s/update", ctx->mbs_context_ref);
    refused[num++] = consumer_sends("POST", path, "{\"notifyUri\":\"http://127.0.0.9:7777/other\"}", false);
    ogs_free(path);
    CHECK(problem(refused[num - 1], 500));
    CHECK(refused[num - 1]->cause && strcmp(refused[num - 1]->cause, "UNSPECIFIED_NF_FAILURE") == 0);
    gnb_sends_setup_response(a, "000002", NULL);
    CHECK(pending->status == 201);

    path = ogs_msprintf("/mbs-contexts/%s", ref_of(pending));
    released = consumer_sends("DELETE", path, NULL, false);
    CHECK(released->open);
    refused[num++] = consumer_sends("DELETE", path, NULL, false);
    ogs_free(path);
    CHECK(problem(refused[num - 1], 500));
    CHECK(refused[num - 1]->cause && strcmp(refused[num - 1]->cause, "UNSPECIFIED_NF_FAILURE") == 0);

    refused[num++] = consumer_sends("POST", "/mbs-contexts", "{", false);
    refused[num++] = consumer_sends("POST", "/mbs-contexts/unknown", "{}", false);
    refused[num++] = consumer_sends("POST", "/mbs-contexts/unknown/other", "{}", false);
    json = create_json("000003", NULL, NULL, &tac_a, 0);
    refused[num++] = consumer_sends("POST", "/mbs-contexts", json, false);
    ogs_free(json);
    for (i = 0; i < num; i++) {
        CHECK(refused[i]->status >= 400);
        CHECK(!refused[i]->cause || strcmp(refused[i]->cause, "UNSPECIFIED_NF_FAILURE") == 0 ||
                strcmp(refused[i]->cause, "INVALID_MSG_FORMAT") == 0 ||
                strcmp(refused[i]->cause, "RESOURCE_URI_STRUCTURE_NOT_FOUND") == 0);
    }
}

/*
 * TS 29.518 V19.8.0 clause 6.5.2.4: “HTTP multipart messages shall be supported, to transfer opaque N2 Information in the
 * following service operations (and HTTP messages):”
 * TS 29.518 V19.8.0 clause 6.5.2.4: “The JSON body part shall be the "root" body part of the multipart message. It shall be encoded
 * as the first body part of the multipart message.”
 * TS 29.518 V19.8.0 clause 6.5.2.4: “For each binary body part in a HTTP multipart message, the binary body part shall include a
 * Content-ID header (see IETF RFC 2045 [10]), and the JSON body part shall include an attribute, defined with the RefToBinaryData
 * type, that contains the value of the Content-ID header field of the referenced binary body part.”
 * TS 29.518 V19.8.0 clause 6.5.2.2.2: "The 3gpp vendor specific content subtypes defined in Table 6.5.2.2.2-1 shall be supported."
 * TS 29.518 V19.8.0 clause 6.5.2.2.2: "vnd.3gpp.ngap | Binary encoded content, encoding NG Application Protocol (NGAP) IEs, as
 * specified in clause 9.3 of TS 38.413 [9] (ASN.1 encoded)."
 * The AMF reads the N2 container of a ContextCreate from the binary part of the multipart request (content type
 * application/vnd.3gpp.ngap), and its 201 Created is multipart/related when it carries the container of an NG-RAN node: the
 * JSON part is the first, the container is a binary part of the same content type with a Content-Id, and the JSON part names
 * that Content-Id. When the node returns no container there is no binary part to send, and the 201 is JSON alone.
 */
static void test_b2c19b1f27d0_94f281ee9b9d_2c6ab65ec030_2212665698ad_b46c1659ec3d_ddbec12b20c2_context_create_and_its_201_are_multipart_with_an_ngap_part(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    fake_stream_t *with_container, *without_container;
    amf_mbs_context_t *ctx;
    multipart_t m;

    reset();
    a = add_gnb(&tac_a, 1);
    with_container = create_on_the_wire("000001", tac_a);
    ctx = ogs_list_first(&amf_self()->amf_mbs_context_list);
    CHECK(ctx && ctx->n2_mbs_sm_request && ctx->n2_mbs_sm_request->len == 4 &&
            memcmp(ctx->n2_mbs_sm_request->data, "\x00\x01\x02\x03", 4) == 0);
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(with_container->status == 201);
    inspect_multipart(with_container->content_type, with_container->content, with_container->content_len, &m);
    CHECK(m.typed);
    CHECK(m.json_root);
    CHECK(m.binary_parts == 1 && m.ngap_parts == 1);
    CHECK(m.refs == 1 && m.refs_found == 1);

    without_container = create_on_the_wire("000002", tac_a);
    gnb_sends_setup_response_with(a, "000002", NULL, false);
    CHECK(without_container->status == 201);
    CHECK(without_container->content_type && strcmp(without_container->content_type, "application/json") == 0);
    CHECK(without_container->content && strstr(without_container->content, "\"mbsServiceId\":\"000002\"") != NULL);
}

/* The members of ContextUpdateReqData that tests build requests of: the N2 container (the binary part "n2") */
#define UPDATE_N2_MEMBER "\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_REQ\",\"ngapData\":{\"contentId\":\"n2\"}}"

/*
 * TS 29.518 V19.8.0 clause 5.6.2.3: "The ContextUpdate service operation shall be used by the NF Service Consumer (e.g. MB-SMF)
 * to request the AMF to update a broadcast MBS session context."
 * The AMF handles the ContextUpdate by changing the session in the NG-RAN nodes: an update with the N2 container is a
 * Modification Request to the node that holds the session, and one that moves the MBS service area sets the session up in the
 * node that the area now covers and releases it in the node that it no longer covers; the node's answer is the 200 OK.
 */
static void test_ea2d8233e969_context_update_changes_the_session_in_the_ng_ran_nodes_of_the_context(void)
{
    const uint32_t tac_a = TAC_A, tac_b = TAC_B;
    amf_gnb_t *a, *b;
    fake_stream_t *created, *modified, *moved;
    sent_t sent[NUM_SENT];
    char *path;

    reset();
    a = add_gnb(&tac_a, 1);
    b = add_gnb(&tac_b, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a, sent);
    take_sent(b, sent);

    path = context_path(created, "/update");
    modified = consumer_sends("POST", path, update_n2_json, true);
    CHECK(modified->open);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionModification);
    CHECK(take_sent(b, sent) == 0);
    gnb_sends_modification_response(a, "000001", NULL, true);
    CHECK(modified->status == 200);

    moved = consumer_sends("POST", path, "{" UPDATE_N2_MEMBER ",\"mbsServiceArea\":" TAI_AREA_JSON("000002") "}", true);
    CHECK(moved->open);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    CHECK(take_sent(b, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    gnb_sends_setup_response(b, "000001", NULL);
    CHECK(moved->status == 200);
    ogs_free(path);
}

/*
 * TS 29.518 V19.8.0 clause 6.5.2.4: “HTTP multipart messages shall be supported, to transfer opaque N2 Information in the
 * following service operations (and HTTP messages):”
 * TS 29.518 V19.8.0 clause 6.5.2.4: “For each binary body part in a HTTP multipart message, the binary body part shall include a
 * Content-ID header (see IETF RFC 2045 [10]), and the JSON body part shall include an attribute, defined with the RefToBinaryData
 * type, that contains the value of the Content-ID header field of the referenced binary body part.”
 * The AMF reads the N2 container of a ContextUpdate from the binary part of the multipart request, and keeps it; its 200 OK is
 * multipart/related when it carries the container of an NG-RAN node (the JSON part first, the container as an
 * application/vnd.3gpp.ngap part with a Content-Id that the JSON part names) and JSON alone when it carries none.
 */
static void test_83c326329a5b_58c81a10ff09_context_update_and_its_200_are_multipart_with_an_ngap_part(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    fake_stream_t *created, *with_container, *without_container;
    amf_mbs_context_t *ctx;
    multipart_t m;
    char *path;

    reset();
    a = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(created->status == 201);
    path = context_path(created, "/update");

    consumer_container[3] = 9;
    with_container = consumer_sends("POST", path, update_n2_json, true);
    ctx = amf_mbs_context_find_by_ref(ref_of(created));
    CHECK(ctx && ctx->n2_mbs_sm_request && ctx->n2_mbs_sm_request->len == 4 && ctx->n2_mbs_sm_request->data[3] == 9);
    gnb_sends_modification_response(a, "000001", NULL, true);
    CHECK(with_container->status == 200);
    inspect_multipart(with_container->content_type, with_container->content, with_container->content_len, &m);
    CHECK(m.typed);
    CHECK(m.json_root);
    CHECK(m.binary_parts == 1 && m.ngap_parts == 1);
    CHECK(m.refs == 1 && m.refs_found == 1);
    CHECK(with_container->content && strstr(with_container->content, "\"operationStatus\":\"MBS_SESSION_UPDATE_COMPLETE\"") != NULL);

    without_container = consumer_sends("POST", path, update_n2_json, true);
    gnb_sends_modification_response(a, "000001", NULL, false);
    CHECK(without_container->status == 200);
    CHECK(without_container->content_type && strcmp(without_container->content_type, "application/json") == 0);
    CHECK(without_container->content && strstr(without_container->content, "\"operationStatus\":\"MBS_SESSION_UPDATE_COMPLETE\"") != NULL);
    ogs_free(path);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.3: “On success, "204 No Content" shall be returned if no additional information needs to be
 * returned in the response.”
 * A ContextUpdate answers 204 No Content, with no body, when nothing needs to be returned: at once when only the notification URI
 * changes, or when the container is unchanged (n2MbsInfoChangeInd false) and no node is affected by the change; when the first
 * node answers with no container and another is still to answer; the answer that completes the update is then notified.
 */
static void test_5c6726d50002_bd8dc7ae044d_39508bc5dc77_context_update_answers_204_when_nothing_is_to_be_returned(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2;
    fake_stream_t *created, *uri_only, *unchanged, *deferred;
    sent_t sent[NUM_SENT];
    char *path;

    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a1, "000001", NULL);
    gnb_sends_setup_response(a2, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a1, sent);
    take_sent(a2, sent);
    path = context_path(created, "/update");

    uri_only = consumer_sends("POST", path, "{\"notifyUri\":\"http://127.0.0.9:7777/other\"}", false);
    CHECK(uri_only->status == 204);
    CHECK(uri_only->content == NULL && uri_only->content_type == NULL);
    CHECK(take_sent(a1, sent) == 0 && take_sent(a2, sent) == 0);

    unchanged = consumer_sends("POST", path,
            "{" UPDATE_N2_MEMBER ",\"n2MbsInfoChangeInd\":false,\"mbsServiceArea\":" TAI_AREA_JSON("000001") "}", true);
    CHECK(unchanged->status == 204);
    CHECK(unchanged->content == NULL && unchanged->content_type == NULL);
    CHECK(take_sent(a1, sent) == 0 && take_sent(a2, sent) == 0);

    num_notified = 0;
    deferred = consumer_sends("POST", path, update_n2_json, true);
    CHECK(deferred->open);
    CHECK(take_sent(a1, sent) == 1 && take_sent(a2, sent) == 1);
    gnb_sends_modification_response(a1, "000001", NULL, false);
    CHECK(deferred->status == 204);
    CHECK(deferred->content == NULL && deferred->content_type == NULL);
    CHECK(num_notified == 0);
    gnb_sends_modification_response(a2, "000001", NULL, false);
    CHECK(num_notified == 1);
    if (num_notified == 1)
        CHECK(strstr(notified[0], "\"operationStatus\":\"MBS_SESSION_UPDATE_COMPLETE\"") != NULL);
    ogs_free(path);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.3: "The NF Service Consumer may also include the maxResponseTime IE in the request to indicate
 * the maximum response time to receive information about the completion of the Broadcast MBS session update."
 * TS 29.518 V19.8.0 clause 5.6.2.3: "If the AMF does not receive responses from all NG-RAN nodes before the maximum response time
 * elapses since the reception of the Namf_MBSBroadcast_ContextUpdate Request, then the AMF should send one
 * Namf_MBSBroadcast_ContextStatusNotify request indicating the incompletion of the Broadcast MBS session update."
 * The AMF honours the maxResponseTime of a ContextUpdate: when it has elapsed (0 seconds) and a node has not answered, one
 * ContextStatusNotify says that the update is incomplete; while it runs, none is sent.
 */
static void test_5be7b63e487c_1231969c09d6_e59913a5cc57_d20eb31f39da_507ba391f5ac_max_response_time_of_a_context_update_is_honoured(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2;
    fake_stream_t *created, *elapsed, *running;
    amf_mbs_context_t *ctx;
    char *path, *json;

    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a1, "000001", NULL);
    gnb_sends_setup_response(a2, "000001", NULL);
    CHECK(created->status == 201);
    ctx = amf_mbs_context_find_by_ref(ref_of(created));
    CHECK(ctx != NULL);
    if (!ctx)
        return;
    path = context_path(created, "/update");

    num_notified = 0;
    json = json_edit(ogs_strdup(update_n2_json), NULL, "maxResponseTime", "3600");
    running = consumer_sends("POST", path, json, true);
    ogs_free(json);
    gnb_sends_modification_response(a1, "000001", NULL, true);
    CHECK(running->status == 200);
    amf_namf_handle_mbs_broadcast_response_timeout(ctx->index);
    CHECK(num_notified == 0);
    gnb_sends_modification_response(a2, "000001", NULL, true);
    CHECK(num_notified == 1);

    num_notified = 0;
    json = json_edit(ogs_strdup(update_n2_json), NULL, "maxResponseTime", "0");
    elapsed = consumer_sends("POST", path, json, true);
    ogs_free(json);
    gnb_sends_modification_response(a1, "000001", NULL, true);
    CHECK(elapsed->status == 200);
    CHECK(num_notified == 0);
    amf_namf_handle_mbs_broadcast_response_timeout(ctx->index);
    CHECK(num_notified == 1);
    if (num_notified == 1)
        CHECK(strstr(notified[0], "\"operationStatus\":\"MBS_SESSION_UPDATE_INCOMPLETE\"") != NULL);
    ogs_free(path);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.3: "On failure or redirection, one of the HTTP status code listed in Table 6.5.3.2.4.2.2-2 shall
 * be returned."
 * Each way a ContextUpdate fails is answered with a 4xx or 5xx status that carries a ProblemDetails (with a title), and leaves the
 * context as it was: 400 for a body that is no ContextUpdateReqData, for one with nothing to update, for both service area IEs
 * and for an N2 container that the message does not hold; 404 for a context that does not exist; 405 for a POST on the context
 * itself; 500 when another operation is in progress on the context and when no NG-RAN node is reached. The table that the sentence
 * names does not exist in the specification (the table of the update operation is Table 6.5.3.3.4.2.2-2). The AMF has no 403 for
 * a ContextUpdate.
 */
static void test_df856a56e1ab_59df242d7b3f_4410dea4a658_failures_of_a_context_update_have_their_status_and_problem_details(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    fake_stream_t *created, *failed, *pending;
    amf_mbs_context_t *ctx;
    sent_t sent[NUM_SENT];
    char *path, *self;

    reset();
    a = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(created->status == 201);
    ctx = amf_mbs_context_find_by_ref(ref_of(created));
    CHECK(ctx != NULL);
    if (!ctx)
        return;
    take_sent(a, sent);
    path = context_path(created, "/update");
    self = context_path(created, "");

    failed = consumer_sends("POST", path, "{", false);
    CHECK(problem(failed, 400));
    failed = consumer_sends("POST", path, "{}", false);
    CHECK(problem(failed, 400));
    failed = consumer_sends("POST", path, "{\"mbsServiceArea\":" TAI_AREA_JSON("000001")
            ",\"mbsServiceAreaInfoList\":[{\"areaSessionId\":1,\"mbsServiceArea\":" TAI_AREA_JSON("000001") "}]}", false);
    CHECK(problem(failed, 400));
    failed = consumer_sends("POST", path, update_n2_json, false);
    CHECK(problem(failed, 400));
    failed = consumer_sends("POST", "/mbs-contexts/unknown/update", "{\"notifyUri\":\"http://127.0.0.9:7777/other\"}", false);
    CHECK(problem(failed, 404));
    failed = consumer_sends("POST", self, "{}", false);
    CHECK(problem(failed, 405));
    CHECK(take_sent(a, sent) == 0);
    CHECK(strcmp(ctx->notify_uri, "http://127.0.0.9:7777/notify") == 0);

    /* another operation in progress: the update that waits for the node's answer */
    pending = consumer_sends("POST", path, update_n2_json, true);
    CHECK(pending->open);
    failed = consumer_sends("POST", path, update_n2_json, true);
    CHECK(problem(failed, 500));
    gnb_sends_modification_response(a, "000001", NULL, true);
    CHECK(pending->status == 200);

    /* the node that holds the session is gone: no NG-RAN node is reached */
    take_sent(a, sent);
    a->state.ng_setup_success = false;
    failed = consumer_sends("POST", path, update_n2_json, true);
    CHECK(problem(failed, 500));
    a->state.ng_setup_success = true;
    CHECK(take_sent(a, sent) == 0);
    ogs_free(path);
    ogs_free(self);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.4: "The ContextRelease service operation shall be used by the NF Service Consumer (e.g. MB-SMF)
 * to request the AMF to release a broadcast MBS session context."
 * TS 29.518 V19.8.0 clause 5.6.2.4: "The NF Service Consumer (e.g. MB-SMF) shall release a broadcast MBS session context by using
 * the HTTP DELETE method as shown in Figure 5.6.2.4-1."
 * TS 29.518 V19.8.0 clause 5.6.2.4: "The NF Service Consumer shall send a DELETE request targeting the individual Broadcast MBS
 * session context resource to be released in the AMF."
 * The AMF handles the DELETE of the context by releasing the session in each NG-RAN node that holds it (and in none that does not
 * serve its area), and removes the context when the last of them has answered. The DELETE of the collection is not a release.
 */
static void test_9a68ee627fe0_35143b00f6cb_3ff4b416be5d_context_release_releases_the_session_in_the_nodes_that_hold_it(void)
{
    const uint32_t tac_a = TAC_A, tac_b = TAC_B;
    amf_gnb_t *a, *b, *c;
    fake_stream_t *created, *collection, *released;
    sent_t sent[NUM_SENT];
    char *path;

    reset();
    a = add_gnb(&tac_a, 1);
    b = add_gnb(&tac_a, 1);
    c = add_gnb(&tac_b, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a, "000001", NULL);
    gnb_sends_setup_response(b, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a, sent);
    take_sent(b, sent);
    take_sent(c, sent);
    path = context_path(created, "");

    /* the collection takes POST only: 405 with the Allow value (TS 29.500 V19.7.1 clause 5.2.7.2), not a release */
    collection = consumer_sends("DELETE", "/mbs-contexts", NULL, false);
    CHECK(problem(collection, 405) && collection->detail && strcmp(collection->detail, "POST") == 0);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) != NULL);
    CHECK(take_sent(a, sent) == 0 && take_sent(b, sent) == 0 && take_sent(c, sent) == 0);

    released = consumer_sends("DELETE", path, NULL, false);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "000001") == 0);
    CHECK(take_sent(b, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    CHECK(take_sent(c, sent) == 0);
    gnb_sends_release_response(a, "000001", NULL);
    CHECK(released->status == 204);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) != NULL);
    gnb_sends_release_response(b, "000001", NULL);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) == NULL);
    CHECK(num_contexts() == 0);
    ogs_free(path);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.4: “On success, "204 No Content" shall be returned.”
 * The ContextRelease is answered 204 No Content, with no body, once an NG-RAN node has answered the release of the session: not
 * before, and not again by the answers of the other nodes.
 */
static void test_50170199bfc9_context_release_answers_204_after_the_first_release_response(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a, *b;
    fake_stream_t *created, *released;
    sent_t sent[NUM_SENT];
    char *path;

    reset();
    a = add_gnb(&tac_a, 1);
    b = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a, "000001", NULL);
    gnb_sends_setup_response(b, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a, sent);
    take_sent(b, sent);
    path = context_path(created, "");

    released = consumer_sends("DELETE", path, NULL, false);
    CHECK(released->open && released->status == 0);
    gnb_sends_release_response(b, "000001", NULL);
    CHECK(released->status == 204);
    CHECK(released->content == NULL && released->content_type == NULL);
    gnb_sends_release_response(a, "000001", NULL);
    CHECK(released->status == 204);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) == NULL);
    ogs_free(path);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.4: "On failure or redirection, one of the HTTP status code listed in Table 6.5.3.3.3.1-3 shall be
 * returned."
 * A ContextRelease that fails is answered with a 4xx or 5xx status that carries a ProblemDetails (with a title): 404 for a context
 * that does not exist, 400 for a DELETE that names none, 500 for a context whose release is already in progress; the context of
 * the failed request is as it was.
 */
static void test_4774f994e101_d976f84ecafc_failures_of_a_context_release_have_their_status_and_problem_details(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    fake_stream_t *created, *released, *failed;
    sent_t sent[NUM_SENT];
    char *path;

    reset();
    a = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a, sent);
    path = context_path(created, "");

    failed = consumer_sends("DELETE", "/mbs-contexts/unknown", NULL, false);
    CHECK(problem(failed, 404));
    failed = consumer_sends("DELETE", "/mbs-contexts", NULL, false);
    CHECK(problem(failed, 405) && failed->detail && strcmp(failed->detail, "POST") == 0);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) != NULL);
    CHECK(take_sent(a, sent) == 0);

    released = consumer_sends("DELETE", path, NULL, false);
    CHECK(released->open);
    CHECK(take_sent(a, sent) == 1);
    failed = consumer_sends("DELETE", path, NULL, false);
    CHECK(problem(failed, 500));
    CHECK(take_sent(a, sent) == 0);
    gnb_sends_release_response(a, "000001", NULL);
    CHECK(released->status == 204);
    failed = consumer_sends("DELETE", path, NULL, false);
    CHECK(problem(failed, 404));
    ogs_free(path);
}

/*
 * TS 29.518 V19.8.0 clause 6.5.2.4: “HTTP multipart messages shall be supported, to transfer opaque N2 Information in the
 * following service operations (and HTTP messages):”
 * TS 29.518 V19.8.0 clause 6.5.2.4: "ContextStatusNotify service operation (POST)."
 * TS 29.518 V19.8.0 clause 6.5.2.4: “For each binary body part in a HTTP multipart message, the binary body part shall include a
 * Content-ID header (see IETF RFC 2045 [10]), and the JSON body part shall include an attribute, defined with the RefToBinaryData
 * type, that contains the value of the Content-ID header field of the referenced binary body part.”
 * The ContextStatusNotify that the AMF POSTs to the notification URI of the context is multipart/related when it carries the
 * container of an NG-RAN node (the JSON part first, the container as an application/vnd.3gpp.ngap part with a Content-Id that the
 * JSON part names) and JSON alone when it carries none (the notification that only says that the operation is complete).
 */
static void test_f251fa23b9e0_2c6ab65ec030_2212665698ad_b46c1659ec3d_context_status_notify_is_multipart_when_it_carries_a_container(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2;
    multipart_t m;

    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    create_on_the_wire("000001", tac_a);
    create_on_the_wire("000002", tac_a);
    gnb_sends_setup_response(a1, "000001", NULL);
    gnb_sends_setup_response(a1, "000002", NULL);
    CHECK(num_notified == 0);

    gnb_sends_setup_response(a2, "000001", NULL);
    gnb_sends_setup_response_with(a2, "000002", NULL, false);
    CHECK(num_notified == 2);
    if (num_notified != 2)
        return;

    CHECK(notified_method[0] && strcmp(notified_method[0], "POST") == 0);
    CHECK(notified_uri[0] && strcmp(notified_uri[0], "http://127.0.0.9:7777/notify") == 0);
    inspect_multipart(notified_type[0], notified[0], notified_len[0], &m);
    CHECK(m.typed);
    CHECK(m.json_root);
    CHECK(m.binary_parts == 1 && m.ngap_parts == 1);
    CHECK(m.refs == 1 && m.refs_found == 1);
    CHECK(strstr(notified[0], "\"mbsServiceId\":\"000001\"") != NULL);

    CHECK(notified_method[1] && strcmp(notified_method[1], "POST") == 0);
    CHECK(notified_type[1] && strcmp(notified_type[1], "application/json") == 0);
    CHECK(strstr(notified[1], "\"mbsServiceId\":\"000002\"") != NULL);
    CHECK(strstr(notified[1], "\"operationStatus\":\"MBS_SESSION_START_COMPLETE\"") != NULL);
}

/*
 * The data types of TS 29.518 V19.8.0 as the pinned OpenAPI file TS29518_Namf_MBSBroadcast.yaml (components.schemas) defines them:
 * the members that each type requires and the members that it defines. A message of the AMF fits its type when it has every
 * required member and no member outside the defined ones.
 */
static const char *const context_create_rsp_required[] = { "mbsSessionId", NULL };
static const char *const context_create_rsp_members[] = { "mbsSessionId", "n2MbsSmInfoList", "operationStatus", NULL };
static const char *const context_update_rsp_required[] = { NULL };
static const char *const context_update_rsp_members[] = { "n2MbsSmInfoList", "operationStatus", NULL };
static const char *const context_status_required[] = { "mbsSessionId", NULL };
static const char *const context_status_members[] = {
    "mbsSessionId", "areaSessionId", "n2MbsSmInfoList", "operationEvents", "operationStatus", "releasedInd", NULL };
static const char *const n2_mbs_sm_info_required[] = { "ngapIeType", "ngapData", NULL };
static const char *const n2_mbs_sm_info_members[] = { "ngapIeType", "ngapData", "ranId", NULL };
static const char *const operation_event_required[] = { "opEventType", NULL };
static const char *const operation_event_members[] = { "opEventType", "amfId", "ngranFailureEventList", NULL };
static const char *const ngran_failure_event_required[] = { "ngranId", "ngranFailureIndication", NULL };
static const char *const ngran_failure_event_members[] = { "ngranId", "ngranFailureIndication", NULL };

/* The root of a message body: its first JSON object (a multipart body starts with its JSON part), parsed; NULL if none */
static cJSON *root_json(const char *content, size_t len)
{
    const char *start = content ? memchr(content, '{', len) : NULL;

    return start ? cJSON_ParseWithOpts(start, NULL, 0) : NULL;
}

static cJSON *stream_json(const fake_stream_t *stream)
{
    return root_json(stream->content, stream->content_len);
}

static cJSON *notified_json(int index)
{
    return index >= 0 && index < num_notified ? root_json(notified[index], notified_len[index]) : NULL;
}

static const cJSON *member(const cJSON *object, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static bool is_string(const cJSON *object, const char *name, const char *value)
{
    const cJSON *m = member(object, name);

    return cJSON_IsString(m) && m->valuestring && strcmp(m->valuestring, value) == 0;
}

/* \p object has each member of \p required and no member that is not in \p members */
static bool json_fits(const cJSON *object, const char *const *required, const char *const *members)
{
    const cJSON *m;
    int i;

    if (!cJSON_IsObject(object))
        return false;
    for (i = 0; required[i]; i++)
        if (!member(object, required[i]))
            return false;
    for (m = object->child; m; m = m->next) {
        bool known = false;

        for (i = 0; members[i]; i++)
            if (m->string && strcmp(m->string, members[i]) == 0)
                known = true;
        if (!known)
            return false;
    }
    return true;
}

/* The MBS Session ID of \p body is the TMGI of the MBS Service ID \p service_id in the PLMN 999 70 */
static bool is_session(const cJSON *body, const char *service_id)
{
    const cJSON *tmgi = member(member(body, "mbsSessionId"), "tmgi");

    return tmgi && is_string(tmgi, "mbsServiceId", service_id) && is_string(member(tmgi, "plmnId"), "mcc", "999") &&
        is_string(member(tmgi, "plmnId"), "mnc", "70");
}

/* \p ran_id is the GlobalRanNodeId of \p gnb: its PLMN and its gNB ID of 22 bits, as TS 29.571 V19.8.0 writes them */
static bool ran_id_is(const cJSON *ran_id, const amf_gnb_t *gnb)
{
    const cJSON *plmn = member(ran_id, "plmnId"), *g = member(ran_id, "gNbId"), *bits = member(g, "bitLength");
    char value[16];

    snprintf(value, sizeof(value), "%06X", gnb->gnb_id);
    return plmn && is_string(plmn, "mcc", "999") && is_string(plmn, "mnc", "70") && cJSON_IsNumber(bits) &&
        bits->valueint == 22 && is_string(g, "gNBValue", value);
}

/* The entry \p index of the n2MbsSmInfoList of \p body is an N2MbsSmInfo of the type \p ie_type that names \p gnb, and has a
 * reference to its binary part */
static bool info_is(const cJSON *body, int index, const char *ie_type, const amf_gnb_t *gnb)
{
    const cJSON *list = member(body, "n2MbsSmInfoList");
    const cJSON *info = cJSON_IsArray(list) ? cJSON_GetArrayItem(list, index) : NULL;

    return info && json_fits(info, n2_mbs_sm_info_required, n2_mbs_sm_info_members) && is_string(info, "ngapIeType", ie_type) &&
        ran_id_is(member(info, "ranId"), gnb) && cJSON_IsString(member(member(info, "ngapData"), "contentId"));
}

/* The entry \p index of the operationEvents of \p body is an NG-RAN event of one NgranFailureEvent: the \p indication for \p gnb */
static bool event_is(const cJSON *body, int index, const char *indication, const amf_gnb_t *gnb)
{
    const cJSON *events = member(body, "operationEvents");
    const cJSON *event = cJSON_IsArray(events) ? cJSON_GetArrayItem(events, index) : NULL;
    const cJSON *list = member(event, "ngranFailureEventList");
    const cJSON *failure = cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1 ? cJSON_GetArrayItem(list, 0) : NULL;

    return event && json_fits(event, operation_event_required, operation_event_members) &&
        is_string(event, "opEventType", "NG_RAN_EVENT") && failure &&
        json_fits(failure, ngran_failure_event_required, ngran_failure_event_members) &&
        ran_id_is(member(failure, "ngranId"), gnb) && is_string(failure, "ngranFailureIndication", indication);
}

/* memmem(): the content holds binary parts */
static bool holds_bytes(const char *hay, size_t len, const void *needle, size_t n)
{
    size_t i;

    for (i = 0; i + n <= len; i++)
        if (memcmp(hay + i, needle, n) == 0)
            return true;
    return false;
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: "Upon receipt of subsequent responses from other NG-RANs after sending the 201 Created
 * response, if additional information (e.g. MBS Session Setup or Modification Response Transfer IE or MBS Session Setup or
 * Modification Failure Transfer IE in TS 38.413 [12]) needs to be transferred to the MB-SMF, the AMF shall transfer such
 * information by sending one or more Namf_MBSBroadcast_ContextStatusNotify requests to the MB-SMF. A
 * Namf_MBSBroadcast_ContextStatusNotify request may include a list of N2 MBS Session Management containers received from
 * different NG-RANs. When the AMF receives the response from all NG-RANs, the AMF shall include an indication of the completion
 * of the operation in the Namf_MBSBroadcast_ContextStatusNotify request."
 * TS 29.518 V19.8.0 clause 5.6.2.2: "For each N2 MBS Session Management container sent towards the MB-SMF, the AMF shall insert
 * the identifier of the NG-RAN node that generated it in the corresponding entry of the n2MbsSmInfoList attribute."
 * TS 29.518 V19.8.0 clause 5.6.2.5: "The ContextStatusNotify service operation shall be used by the AMF to notify status change
 * of a broadcast MBS session context to the NF Service Consumer (e.g. MB-SMF)."
 * TS 29.518 V19.8.0 Table 6.5.6.2.4-1: "operationStatus | OperationStatus | C | 0..1 | This IE shall be present and indicate the
 * completion of the MBS session start or update operation, if the NF Service Consumer has requested to establish or update the
 * Broadcast MBS session context and a response has been received from all NG-RANs."
 * Three NG-RAN nodes serve the session. The 201 Created answers on the first node's response and names that node in the ranId of
 * its container. The second node's response goes in a ContextStatusNotify POST, with its container and its ranId and with no
 * operationStatus, as the third node has not answered; the third node's response goes in the next one, with its ranId and
 * MBS_SESSION_START_COMPLETE. The bodies fit the types of the pinned OpenAPI file.
 */
static void test_02e13196869e_0588fca88203_7282cdc159a6_507ba391f5ac_2a524c2c464b_later_answers_are_notified_with_their_ran_id_and_the_completion(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2, *a3;
    fake_stream_t *created;
    cJSON *rsp, *first, *last;

    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    a3 = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);

    gnb_sends_setup_response(a1, "000001", NULL);
    CHECK(created->status == 201);
    rsp = stream_json(created);
    CHECK(rsp && json_fits(rsp, context_create_rsp_required, context_create_rsp_members));
    CHECK(rsp && is_session(rsp, "000001"));
    CHECK(rsp && info_is(rsp, 0, "MBS_SES_RSP", a1));
    CHECK(rsp && member(rsp, "operationStatus") == NULL);
    CHECK(num_notified == 0);

    gnb_sends_setup_response(a2, "000001", NULL);
    CHECK(num_notified == 1);
    first = notified_json(0);
    CHECK(num_notified >= 1 && notified_method[0] && strcmp(notified_method[0], "POST") == 0);
    CHECK(first && json_fits(first, context_status_required, context_status_members));
    CHECK(first && is_session(first, "000001"));
    CHECK(first && info_is(first, 0, "MBS_SES_RSP", a2));
    CHECK(first && member(first, "operationStatus") == NULL);

    gnb_sends_setup_response(a3, "000001", NULL);
    CHECK(num_notified == 2);
    last = notified_json(1);
    CHECK(last && json_fits(last, context_status_required, context_status_members));
    CHECK(last && info_is(last, 0, "MBS_SES_RSP", a3));
    CHECK(last && is_string(last, "operationStatus", "MBS_SESSION_START_COMPLETE"));

    cJSON_Delete(rsp);
    cJSON_Delete(first);
    cJSON_Delete(last);
}

/*
 * TS 38.413 V19.4.0 clause 8.17.4.2: "Upon reception of the BROADCAST SESSION RELEASE REQUIRED message, the AMF shall realize
 * that the NG-RAN node is lacking adequate MBS session resources for a previously established broadcast MBS session and initiate
 * the release of the MBS session resources."
 * TS 29.518 V19.8.0 clause 5.6.2.5: "If all the NG-RANs serving the Broadcast MBS session requested the AMF to release the
 * Broadcast MBS session, the AMF shall release the Broadcast MBS session context and send a notification with the releaseInd
 * attribute set to true to report to the MB-SMF that the Broadcast MBS session (context) is released at the AMF and NG-RANs."
 * TS 29.518 V19.8.0 Table 6.5.6.2.4-1: “releasedInd | boolean | C | 0..1 | This shall be present and set to "true" if all NG-RANs serving the Broadcast MBS session requested the AMF to release the Broadcast MBS session and the Broadcast MBS session (context) has been released in the AMF.”
 * Two NG-RAN nodes serve the session. The release that the first one requires is a Broadcast Session Release Request to that node
 * only, and leaves the context and tells the MB-SMF nothing of a release; when the second one has required it too, and both
 * have answered the Release Request, the context is gone and one notification has releasedInd true (and no other attribute but
 * the MBS session ID).
 */
static void test_aa7e821f6c50_1cdfa9ba723b_cc9094e3ec9f_a_release_required_by_every_ng_ran_releases_the_context_and_says_so(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2;
    fake_stream_t *created;
    sent_t sent[NUM_SENT];
    cJSON *body;

    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a1, "000001", NULL);
    gnb_sends_setup_response(a2, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a1, sent);
    take_sent(a2, sent);
    forget_notified();

    gnb_sends_release_required(a1, "000001", NULL);
    CHECK(take_sent(a1, sent) == 1 && sent[0].initiating && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "000001") == 0);
    CHECK(take_sent(a2, sent) == 0);
    gnb_sends_release_response(a1, "000001", NULL);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) != NULL);
    CHECK(num_notified == 0);

    gnb_sends_release_required(a2, "000001", NULL);
    CHECK(take_sent(a2, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    CHECK(take_sent(a1, sent) == 0);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) != NULL);
    gnb_sends_release_response(a2, "000001", NULL);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) == NULL);
    CHECK(num_contexts() == 0);

    CHECK(num_notified == 1);
    body = notified_json(0);
    CHECK(body && json_fits(body, context_status_required, context_status_members));
    CHECK(body && is_session(body, "000001"));
    CHECK(body && cJSON_IsTrue(member(body, "releasedInd")));
    CHECK(body && member(body, "operationStatus") == NULL && member(body, "n2MbsSmInfoList") == NULL);
    cJSON_Delete(body);
}

/*
 * TS 38.413 V19.4.0 clause 8.17.4.2: “Upon reception of the BROADCAST SESSION RELEASE REQUIRED message, the AMF shall realize that the NG-RAN node is lacking adequate MBS session resources for a previously established broadcast MBS session and initiate the release of the MBS session resources.”
 *
 * The context of the session is in another AMF (TS 23.527 V19.5.0 clause 8.3.2.4: “a NG-RAN can initiate a NGAP Broadcast MBS Session signaling procedure (e.g. Broadcast MBS Session Release Required) to a third AMF, e.g. AMF3, in which case the NG-RAN expects a response from AMF3.”): this AMF has none. It answers the node with a Broadcast Session Release Request of the MBS Session ID that the node names, the NID included, and tells the MB-SMF nothing.
 */
static void test_an_ng_ran_asks_for_the_release_of_a_session_this_amf_has_no_context_of(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a;
    sent_t sent[NUM_SENT];

    reset();
    a = add_gnb(&tac_a, 1);
    forget_notified();

    gnb_sends_release_required(a, "000001", NULL);
    CHECK(take_sent(a, sent) == 1 && sent[0].initiating && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "000001") == 0 && !sent[0].has_nid);
    gnb_sends_release_response(a, "000001", NULL);
    CHECK(take_sent(a, sent) == 0);

    gnb_sends_release_required(a, "000002", NID_1);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "000002") == 0);
    CHECK(sent[0].has_nid && strcmp(sent[0].nid, NID_1) == 0);

    CHECK(num_contexts() == 0);
    CHECK(num_notified == 0);
}

#define ADD_SETUP_IE(MESSAGE, ID, FIELD, CRITICALITY) ({ \
        NGAP_ ## MESSAGE ## IEs_t *ie = ogs_calloc(1, sizeof(*ie)); \
        ogs_assert(ie); \
        ASN_SEQUENCE_ADD(message->protocolIEs, ie); \
        ie->id = NGAP_ProtocolIE_ID_id_ ## ID; \
        ie->criticality = NGAP_Criticality_ ## CRITICALITY; \
        ie->value.present = NGAP_ ## MESSAGE ## IEs__value_PR_ ## FIELD; \
        ie->value.choice.FIELD = ogs_calloc(1, sizeof(*ie->value.choice.FIELD)); \
        ogs_assert(ie->value.choice.FIELD); \
        ie->value.choice.FIELD; \
    })

/* One TA of the PLMN 999-70, with the slice of the AMF */
static void add_supported_ta(NGAP_SupportedTAList_t *list, uint32_t tac)
{
    NGAP_SupportedTAItem_t *ta = ogs_calloc(1, sizeof(*ta));
    NGAP_BroadcastPLMNItem_t *plmn = ogs_calloc(1, sizeof(*plmn));
    NGAP_SliceSupportItem_t *slice = ogs_calloc(1, sizeof(*slice));
    ogs_plmn_id_t plmn_id;
    ogs_uint24_t tac24;

    ogs_assert(ta && plmn && slice);
    tac24.v = tac;
    ogs_asn_uint24_to_OCTET_STRING(tac24, &ta->tAC);
    ogs_plmn_id_build(&plmn_id, 999, 70, 2);
    ogs_asn_buffer_to_OCTET_STRING(&plmn_id, OGS_PLMN_ID_LEN, &plmn->pLMNIdentity);
    slice->s_NSSAI = ogs_calloc(1, sizeof(*slice->s_NSSAI));
    ogs_assert(slice->s_NSSAI);
    ogs_asn_uint8_to_OCTET_STRING(1, &slice->s_NSSAI->sST);
    plmn->tAISliceSupportList = ogs_calloc(1, sizeof(*plmn->tAISliceSupportList));
    ta->broadcastPLMNList = ogs_calloc(1, sizeof(*ta->broadcastPLMNList));
    ogs_assert(plmn->tAISliceSupportList && ta->broadcastPLMNList);
    ASN_SEQUENCE_ADD(&plmn->tAISliceSupportList->list, slice);
    ASN_SEQUENCE_ADD(&ta->broadcastPLMNList->list, plmn);
    ASN_SEQUENCE_ADD(&list->list, ta);
}

/* The AMF receives an NG SETUP REQUEST of the gNB \p gnb_id, of 22 bits, that serves \p tac */
static void gnb_sends_ng_setup_request(amf_gnb_t *gnb, uint32_t gnb_id, uint32_t tac)
{
    ogs_ngap_message_t pdu;
    NGAP_NGSetupRequest_t *message;
    NGAP_GlobalRANNodeID_t *node;
    NGAP_GlobalGNB_ID_t *id = ogs_calloc(1, sizeof(*id));
    ogs_plmn_id_t plmn_id;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = ogs_calloc(1, sizeof(*pdu.choice.initiatingMessage));
    pdu.choice.initiatingMessage->procedureCode = NGAP_ProcedureCode_id_NGSetup;
    pdu.choice.initiatingMessage->criticality = NGAP_Criticality_reject;
    pdu.choice.initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_NGSetupRequest;
    message = ogs_calloc(1, sizeof(*message));
    pdu.choice.initiatingMessage->value.choice.NGSetupRequest = message;
    message->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_NGSetupRequest);

    ogs_plmn_id_build(&plmn_id, 999, 70, 2);
    ogs_asn_buffer_to_OCTET_STRING(&plmn_id, OGS_PLMN_ID_LEN, &id->pLMNIdentity);
    id->gNB_ID = ogs_calloc(1, sizeof(*id->gNB_ID));
    ogs_ngap_uint32_to_GNB_ID(gnb_id, 22, id->gNB_ID);
    node = ADD_SETUP_IE(NGSetupRequest, GlobalRANNodeID, GlobalRANNodeID, reject);
    node->present = NGAP_GlobalRANNodeID_PR_globalGNB_ID;
    node->choice.globalGNB_ID = id;
    add_supported_ta(ADD_SETUP_IE(NGSetupRequest, SupportedTAList, SupportedTAList, reject), tac);
    ADD_SETUP_IE(NGSetupRequest, DefaultPagingDRX, PagingDRX, ignore);

    deliver(&pdu, gnb, ngap_handle_ng_setup_request);
}

/* The gNB ID finds the last association that took it, also when an earlier one goes or takes another ID. No clause governs
 * the table of gNB IDs of the AMF. */
static void test_the_gnb_id_finds_the_last_association_that_took_it(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a = add_gnb(&tac_a, 1), *b = add_gnb(&tac_a, 1), *c = add_gnb(&tac_a, 1);

    CHECK(amf_gnb_set_gnb_id(a, 0x700, 22) == OGS_OK && amf_gnb_set_gnb_id(b, 0x700, 22) == OGS_OK);
    CHECK(amf_gnb_set_gnb_id(c, 0x700, 22) == OGS_OK);
    amf_gnb_remove(a);
    CHECK(amf_gnb_find_by_gnb_id(0x700) == c);
    CHECK(amf_gnb_set_gnb_id(b, 0x701, 22) == OGS_OK);
    CHECK(amf_gnb_find_by_gnb_id(0x700) == c && amf_gnb_find_by_gnb_id(0x701) == b);
    amf_gnb_remove(c);
    amf_gnb_remove(b);
    CHECK(!amf_gnb_find_by_gnb_id(0x700) && !amf_gnb_find_by_gnb_id(0x701));

    /* the first one with an ID changes its own */
    a = add_gnb(&tac_a, 1);
    b = add_gnb(&tac_a, 1);
    CHECK(amf_gnb_set_gnb_id(a, 0x700, 22) == OGS_OK && amf_gnb_set_gnb_id(b, 0x700, 22) == OGS_OK);
    CHECK(amf_gnb_set_gnb_id(a, 0x701, 22) == OGS_OK);
    CHECK(amf_gnb_find_by_gnb_id(0x700) == b && amf_gnb_find_by_gnb_id(0x701) == a);
    amf_gnb_remove(a);
    amf_gnb_remove(b);
    CHECK(!amf_gnb_find_by_gnb_id(0x700) && !amf_gnb_find_by_gnb_id(0x701));
}

/*
 * TS 38.413 V19.4.0 clause 8.7.1.1: “This procedure erases any existing application level configuration data in the two nodes, replaces it by the one received and clears AMF overload state information at the NG-RAN node.”
 *
 * A gNB that connects anew before the loss of its association is noticed: the old association goes first (it is not in the
 * table of the addresses any more), the table of gNB IDs gives the new one, and another gNB is left alone.
 */
static void test_a_gnb_that_connects_anew_closes_its_earlier_association(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *old = add_gnb(&tac_a, 1), *other = add_gnb(&tac_a, 1), *anew = add_gnb(&tac_a, 1);
    ogs_sockaddr_t old_addr = *old->sctp.addr;
    int count;

    CHECK(amf_gnb_set_gnb_id(old, 0x710, 22) == OGS_OK && amf_gnb_set_gnb_id(other, 0x711, 22) == OGS_OK);
    old->gnb_id_buf[0] = (uint8_t)(((uint32_t)0x710 << 2) >> 16);
    old->gnb_id_buf[1] = (uint8_t)(((uint32_t)0x710 << 2) >> 8);
    old->gnb_id_buf[2] = (uint8_t)((uint32_t)0x710 << 2);
    anew->state.ng_setup_success = false;
    count = ogs_list_count(&amf_self()->gnb_list);

    gnb_sends_ng_setup_request(anew, 0x710, tac_a);
    CHECK(anew->state.ng_setup_success);
    CHECK(amf_gnb_find_by_addr(&old_addr) == NULL && ogs_list_count(&amf_self()->gnb_list) == count - 1);
    CHECK(amf_gnb_find_by_gnb_id(0x710) == anew && amf_gnb_find_by_gnb_id(0x711) == other);

    amf_gnb_remove(anew);
    amf_gnb_remove(other);
}

/*
 * The Broadcast Session Release Response Transfer of an NG-RAN node as it is encoded: with the MBS Session TNL Information NG-RAN
 * (the Shared NG-U Unicast TNL Information of the node, a GTP tunnel) when \p unicast, which is the DL tunnel that unicast
 * transport over N3mb has, and with none else. The octets are copied to \p out; their number is returned.
 * TS 38.413 V19.4.0 clause 9.3.5.14: "MBS Session TNL Information NG-RAN | O |  | 9.3.2.17 |"
 */
static size_t release_transfer(bool unicast, uint8_t *out, size_t max)
{
    NGAP_MBSSessionReleaseResponseTransfer_t transfer;
    ogs_pkbuf_t *pkbuf;
    size_t len;

    memset(&transfer, 0, sizeof(transfer));
    if (unicast) {
        NGAP_MBS_SessionTNLInfoNGRAN_t *tnl = ogs_calloc(1, sizeof(*tnl));
        NGAP_UPTransportLayerInformation_t *up = ogs_calloc(1, sizeof(*up));
        NGAP_GTPTunnel_t *gtp = ogs_calloc(1, sizeof(*gtp));
        ogs_ip_t ip;
        struct in_addr a4;

        memset(&ip, 0, sizeof(ip));
        inet_pton(AF_INET, "10.45.0.7", &a4);
        ip.ipv4 = 1;
        ip.addr = a4.s_addr;
        ip.len = OGS_IPV4_LEN;
        ogs_asn_ip_to_BIT_STRING(&ip, &gtp->transportLayerAddress);
        ogs_asn_uint32_to_OCTET_STRING(0x1234, &gtp->gTP_TEID);
        up->present = NGAP_UPTransportLayerInformation_PR_gTPTunnel;
        up->choice.gTPTunnel = gtp;
        tnl->present = NGAP_MBS_SessionTNLInfoNGRAN_PR_locationindependent;
        tnl->choice.locationindependent = up;
        transfer.mBS_SessionTNLInfoNGRAN = tnl;
    }
    /* the encoder frees what it encoded */
    pkbuf = ogs_asn_encode(&asn_DEF_NGAP_MBSSessionReleaseResponseTransfer, &transfer);
    ogs_assert(pkbuf);
    len = pkbuf->len;
    ogs_assert(len <= max);
    memcpy(out, pkbuf->data, len);
    ogs_pkbuf_free(pkbuf);
    return len;
}

/*
 * TS 38.413 V19.4.0 clause 8.17.3.2: "The AMF initiates the procedure by sending a BROADCAST SESSION RELEASE REQUEST message to
 * the NG-RAN node."
 * TS 38.413 V19.4.0 clause 8.17.3.2: "Upon reception of the BROADCAST SESSION RELEASE RESPONSE message, the AMF shall transfer
 * transparently the Broadcast Session Release Response Transfer IE, if available, to the MB-SMF."
 * TS 29.518 V19.8.0 Table 6.5.6.2.7-1: "ngapIeType | NgapIeType | M | 1 | This IE shall indicate the NGAP IE type of the
 * ngapData as specified in clause 6.5.6.3.4."
 * TS 29.518 V19.8.0 Table 6.5.6.2.7-1: "ngapData | RefToBinaryData | M | 1 | This IE shall contain the reference to the binary
 * data part carrying the NGAP data."
 * TS 29.518 V19.8.0 clause 6.5.6.3.4: "MBS_SES_REL_RSP" | MBS Session Release Response Transfer
 * The NG-RAN node asks for the release (Broadcast Session Release Require) and answers the Release Request of the AMF with a
 * Release Response Transfer that has its DL tunnel: it reaches the MB-SMF unchanged, in a ContextStatusNotify POST, as a binary
 * part (octet for octet) that an N2MbsSmInfo of the ngapIeType MBS_SES_REL_RSP references with its ngapData, and with the ranId
 * of the node; the node that returns none adds nothing, and the context goes with the last answer.
 */
static void test_a83a6b522de9_6540ac8f096b_64c1a056cc6c_600d4fc4139c_release_response_transfer_goes_to_the_mb_smf_with_the_ran_id(void)
{
    uint8_t transfer[128];
    size_t transfer_len = release_transfer(true, transfer, sizeof(transfer));
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2;
    fake_stream_t *created;
    sent_t sent[NUM_SENT];
    multipart_t m;
    cJSON *body;

    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a1, "000001", NULL);
    gnb_sends_setup_response(a2, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a1, sent);
    take_sent(a2, sent);
    forget_notified();

    gnb_sends_release_required(a1, "000001", NULL);
    CHECK(take_sent(a1, sent) == 1 && sent[0].initiating && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "000001") == 0);
    CHECK(take_sent(a2, sent) == 0);

    gnb_sends_release_response_with(a1, "000001", NULL, transfer, transfer_len);
    CHECK(num_notified == 1);
    if (num_notified == 1) {
        inspect_multipart(notified_type[0], notified[0], notified_len[0], &m);
        CHECK(m.typed && m.json_root && m.ngap_parts == 1 && m.refs == 1 && m.refs_found == 1);
        CHECK(holds_bytes(notified[0], notified_len[0], transfer, transfer_len));
        body = notified_json(0);
        CHECK(body && json_fits(body, context_status_required, context_status_members));
        CHECK(body && info_is(body, 0, "MBS_SES_REL_RSP", a1));
        cJSON_Delete(body);
    }

    gnb_sends_release_required(a2, "000001", NULL);
    CHECK(take_sent(a2, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    gnb_sends_release_response(a2, "000001", NULL);
    CHECK(num_notified == 2);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) == NULL);
}

/*
 * Case 82ca8df72131: the Broadcast Session Release Response Transfer goes to the MB-SMF only in the Broadcast MBS Session Release
 * Require procedure, and then when unicast transport applies over N3mb.
 * TS 29.518 V19.8.0 clause 6.5.6.4.2.2: “NOTE: An MBS Session Release Response Transfer IE shall only be sent to the MB-SMF during a Broadcast MBS Session Release Require procedure (see clause 7.3.6 of TS 23.247 [55]), when unicast transport applies over N3mb, to transfer the DL F-TEID of the NG-RAN node in which the MBS session has been released and towards which the delivery of MBS data shall be stopped.”
 * TS 23.247 V19.3.0 clause 7.3.6: “3. If unicast transport applies in N3mb, the AMF receives the DL tunnel Info for the Broadcast MBS Session from the NG-RAN in step 2.”
 * The MB-SMF releases the session (ContextRelease) and the node answers with a Release Response Transfer that has its DL tunnel:
 * the consumer has its 204 and the context goes, and the MB-SMF is sent no transfer.
 */
static void test_82ca8df72131_a_context_release_does_not_send_the_release_response_transfer_to_the_mb_smf(void)
{
    uint8_t transfer[128];
    size_t transfer_len = release_transfer(true, transfer, sizeof(transfer));
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2;
    fake_stream_t *created, *released;
    sent_t sent[NUM_SENT];
    char *path;

    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a1, "000001", NULL);
    gnb_sends_setup_response(a2, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a1, sent);
    take_sent(a2, sent);
    forget_notified();
    path = context_path(created, "");

    released = consumer_sends("DELETE", path, NULL, false);
    CHECK(take_sent(a1, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    CHECK(take_sent(a2, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);

    gnb_sends_release_response_with(a1, "000001", NULL, transfer, transfer_len);
    CHECK(released->status == 204);
    CHECK(num_notified == 0);
    gnb_sends_release_response_with(a2, "000001", NULL, transfer, transfer_len);
    CHECK(num_notified == 0);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) == NULL);
    ogs_free(path);
}

/*
 * Case 82ca8df72131 (TS 29.518 V19.8.0 clause 6.5.6.4.2.2, the NOTE quoted above): the MB-SMF moves the MBS service area, so the
 * node that the area no longer covers is released by the AMF; the node answers with a Release Response Transfer that has its DL
 * tunnel, and the MB-SMF is sent no transfer: the answer is not one of a Release Require procedure.
 */
static void test_82ca8df72131_a_service_area_change_does_not_send_the_release_response_transfer_to_the_mb_smf(void)
{
    uint8_t transfer[128];
    size_t transfer_len = release_transfer(true, transfer, sizeof(transfer));
    const uint32_t tac_a = TAC_A, tac_b = TAC_B;
    amf_gnb_t *a, *b;
    fake_stream_t *created, *moved;
    sent_t sent[NUM_SENT];
    char *path;

    reset();
    a = add_gnb(&tac_a, 1);
    b = add_gnb(&tac_b, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a, sent);
    take_sent(b, sent);
    forget_notified();

    path = context_path(created, "/update");
    moved = consumer_sends("POST", path, "{" UPDATE_N2_MEMBER ",\"mbsServiceArea\":" TAI_AREA_JSON("000002") "}", true);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    CHECK(take_sent(b, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    gnb_sends_release_response_with(a, "000001", NULL, transfer, transfer_len);
    CHECK(num_notified == 0);
    gnb_sends_setup_response(b, "000001", NULL);
    CHECK(moved->status == 200);
    CHECK(num_notified == 0);
    ogs_free(path);
}

/*
 * Case 82ca8df72131 (TS 29.518 V19.8.0 clause 6.5.6.4.2.2, the NOTE quoted above): in the Release Require procedure the Release
 * Response Transfer of the node goes to the MB-SMF only when unicast transport applies over N3mb, that is when it has the DL
 * tunnel of the node: one without the MBS Session TNL Information NG-RAN (multicast transport has none) is not sent, and nor is
 * one that is not a Release Response Transfer.
 */
static void test_82ca8df72131_a_release_require_sends_the_release_response_transfer_only_with_unicast_transport(void)
{
    uint8_t unicast[128], multicast[128];
    static const uint8_t garbage[] = { 0xff, 0xff, 0xff, 0xff, 0xff };
    size_t unicast_len = release_transfer(true, unicast, sizeof(unicast)), multicast_len = release_transfer(false, multicast, sizeof(multicast));
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2, *a3;
    fake_stream_t *created;
    sent_t sent[NUM_SENT];

    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    a3 = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a1, "000001", NULL);
    gnb_sends_setup_response(a2, "000001", NULL);
    gnb_sends_setup_response(a3, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a1, sent);
    take_sent(a2, sent);
    take_sent(a3, sent);
    forget_notified();

    gnb_sends_release_required(a1, "000001", NULL);
    CHECK(take_sent(a1, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    gnb_sends_release_response_with(a1, "000001", NULL, multicast, multicast_len);
    CHECK(num_notified == 0);

    gnb_sends_release_required(a2, "000001", NULL);
    CHECK(take_sent(a2, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    gnb_sends_release_response_with(a2, "000001", NULL, garbage, sizeof(garbage));
    CHECK(num_notified == 0);

    gnb_sends_release_required(a3, "000001", NULL);
    CHECK(take_sent(a3, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    gnb_sends_release_response_with(a3, "000001", NULL, unicast, unicast_len);
    /* the last node: the transfer of the node, and releasedInd that tells every node has been released */
    CHECK(num_notified >= 1);
    if (num_notified >= 1) {
        cJSON *body = notified_json(0);

        CHECK(body && info_is(body, 0, "MBS_SES_REL_RSP", a3));
        cJSON_Delete(body);
        CHECK(holds_bytes(notified[0], notified_len[0], unicast, unicast_len));
    }
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) == NULL);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: "The AMF may send one or more Namf_MBSBroadcast_ContextStatusNotify request including an
 * operationEvents attribute to report the MB-SMF about failure to reach one or more NG-RANs."
 * TS 29.518 V19.8.0 Table 6.5.6.2.8-1: "opEventType | OpEventType | M | 1 | Indicates the event type of an operation event
 * related to the Broadcast MBS Session."
 * TS 29.518 V19.8.0 Table 6.5.6.2.8-1: "ngranFailureEventList | array(NgranFailureEvent) | C | 1..N | This IE shall be present
 * if the event type is related to a NG-RAN."
 * TS 29.518 V19.8.0 Table 6.5.6.2.9-1: "ngranId | GlobalRanNodeId | M | 1 | Indicates the identity of the RAN node. The IE shall
 * contain the gNB ID."
 * TS 29.518 V19.8.0 Table 6.5.6.2.9-1: "ngranFailureIndication | NgranFailureIndication | M | 1 | This IE shall contain the
 * information related to the NG-RAN failure."
 * TS 29.518 V19.8.0 Table 6.5.6.3.6-1: "NG_RAN_NOT_REACHABLE" | This value indicates that the AMF has failed to reach the NG-RAN
 * when sending a NGAP MBS Session Setup/Modification/Release Request message.
 * The Setup Request cannot be sent to one of two NG-RAN nodes (its association is gone): the other node is still sent it, and one
 * ContextStatusNotify POST reports the event: one OperationEvent of the opEventType NG_RAN_EVENT, whose
 * ngranFailureEventList has one NgranFailureEvent with the gNB ID of the node that was not reached (its PLMN and its 22 bit
 * gNBValue) and the indication NG_RAN_NOT_REACHABLE. The notification fits the types of the pinned OpenAPI file.
 */
static void test_0d24a5fde9d4_e2bb0a0505d8_f754cea21a8f_9fa78a373e93_aa2bfa8e968a_a_node_that_is_not_reached_is_an_ng_ran_event(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2;
    fake_stream_t *created;
    sent_t sent[NUM_SENT];
    cJSON *body;
    int fd;

    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    fd = a1->sctp.sock->fd;
    a1->sctp.sock->fd = INVALID_SOCKET;
    created = create_on_the_wire("000001", tac_a);
    a1->sctp.sock->fd = fd;

    CHECK(take_sent(a1, sent) == 0);
    CHECK(take_sent(a2, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    CHECK(created->open);
    CHECK(num_notified == 1);
    body = notified_json(0);
    CHECK(body && json_fits(body, context_status_required, context_status_members));
    CHECK(body && is_session(body, "000001"));
    CHECK(body && event_is(body, 0, "NG_RAN_NOT_REACHABLE", a1));
    CHECK(body && cJSON_GetArraySize(member(body, "operationEvents")) == 1);
    CHECK(body && member(body, "operationStatus") == NULL && member(body, "releasedInd") == NULL);
    cJSON_Delete(body);

    gnb_sends_setup_response(a2, "000001", NULL);
    CHECK(created->status == 201);
}

/* The GlobalRanNodeId of \p gnb as JSON text (free it): the PLMN and the 22 bit gNB ID, as TS 29.571 V19.8.0 writes them */
static char *ran_id_json(const amf_gnb_t *gnb)
{
    return ogs_msprintf("{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"%06X\"}}",
            gnb->gnb_id);
}

/*
 * The answer of the MB-SMF to the notification \p index that the AMF sent, as the SBI client hands it to the callback of the
 * AMF: the status \p status, and \p json as the body if it is given, as multipart/related with the binary part \p container (the
 * Content-Id "rsp") if that is given too.
 */
static void mbs_smf_answers(int index, int status, const char *json, const uint8_t *container, size_t container_len)
{
    static const char boundary[] = "=-answer-boundary";
    ogs_sbi_response_t *response = ogs_sbi_response_new();
    ogs_sbi_client_cb_f callback;
    void *data;

    ogs_assert(index < num_notified && notified_cb[index]);
    ogs_assert(response);
    response->status = status;
    /* the SBI client sets the method of the request that was sent on the response it hands over */
    response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    ogs_assert(response->h.method);
    if (json && container) {
        char *head = ogs_msprintf("--%s\r\nContent-Type: application/json\r\n\r\n%s\r\n--%s\r\n"
                "Content-Id: rsp\r\nContent-Type: application/vnd.3gpp.ngap\r\n\r\n", boundary, json, boundary);
        char *tail = ogs_msprintf("\r\n--%s--\r\n", boundary);
        size_t head_len = strlen(head), tail_len = strlen(tail);
        char *content_type = ogs_msprintf("multipart/related; type=\"application/json\"; boundary=\"%s\"", boundary);

        response->http.content = ogs_malloc(head_len + container_len + tail_len + 1);
        memcpy(response->http.content, head, head_len);
        memcpy(response->http.content + head_len, container, container_len);
        memcpy(response->http.content + head_len + container_len, tail, tail_len + 1);
        response->http.content_length = head_len + container_len + tail_len;
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, content_type);
        ogs_free(head);
        ogs_free(tail);
        ogs_free(content_type);
    } else if (json) {
        response->http.content = ogs_strdup(json);
        response->http.content_length = strlen(json);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }
    callback = notified_cb[index];
    data = notified_data[index];
    notified_cb[index] = NULL;
    notified_data[index] = NULL;
    callback(OGS_OK, response, data);
}

/*
 * TS 29.518 V19.8.0 Table 6.5.6.2.2-1: "notifyUri | Uri | M | 1 | This IE shall contain the notification URI where to be notified
 * about the status change of the broadcast MBS session context."
 * TS 29.518 V19.8.0 Table 6.5.6.2.5-1: "notifyUri | Uri | O | 0..1 | When present, this IE shall contain the notification URI where
 * to be notified about the status change of the broadcast MBS session context."
 * TS 29.518 V19.8.0 Table 6.5.5.1-1: "Broadcast MBS Session Context Status Notification | {notifyUri} | POST | ContextStatusNotify"
 * TS 29.518 V19.8.0 Table 6.5.5.2.3.1-2: "ContextStatusNotification | M | 1 | Represents the notification to be delivered"
 * The notifyUri is mandatory in a ContextCreate (the request without it is refused) and the AMF notifies the status change of the
 * context there, by POST, with a body that is a ContextStatusNotification of the pinned OpenAPI file. A ContextUpdate that gives
 * another notifyUri moves the notifications there, whether it carries more than the URI or not, and one that gives none leaves
 * them where they were.
 */
static void test_90d01c8ba4dc_908d19bd0acd_2df4eb563962_af840d532ae2_fc5f44f16f07_c8dbcdfaffe9_status_is_notified_by_post_to_the_notify_uri_of_the_context(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1;
    fake_stream_t *created, *refused, *moved, *modified;
    sent_t sent[NUM_SENT];
    cJSON *body;
    char *json, *path;

    reset();
    a1 = add_gnb(&tac_a, 1);

    json = json_edit(create_json("000001", NULL, NULL, &tac_a, 0), "notifyUri", NULL, NULL);
    refused = consumer_sends("POST", "/mbs-contexts", json, true);
    ogs_free(json);
    CHECK(problem(refused, 400));
    CHECK(num_contexts() == 0);
    CHECK(take_sent(a1, sent) == 0);

    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a1, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a1, sent);
    forget_notified();
    path = context_path(created, "/update");

    gnb_sends_transport_request(a1, "000001", NULL);
    CHECK(num_notified == 1);
    CHECK(num_notified >= 1 && notified_method[0] && strcmp(notified_method[0], "POST") == 0);
    CHECK(num_notified >= 1 && notified_uri[0] && strcmp(notified_uri[0], "http://127.0.0.9:7777/notify") == 0);
    body = notified_json(0);
    CHECK(body && json_fits(body, context_status_required, context_status_members) && is_session(body, "000001"));
    cJSON_Delete(body);
    forget_notified();

    moved = consumer_sends("POST", path, "{\"notifyUri\":\"http://127.0.0.9:7777/second\"}", false);
    CHECK(moved->status == 204);
    gnb_sends_transport_request(a1, "000001", NULL);
    CHECK(num_notified == 1);
    CHECK(num_notified >= 1 && notified_uri[0] && strcmp(notified_uri[0], "http://127.0.0.9:7777/second") == 0);
    forget_notified();

    modified = consumer_sends("POST", path, "{" UPDATE_N2_MEMBER ",\"notifyUri\":\"http://127.0.0.9:7777/third\"}", true);
    gnb_sends_modification_response(a1, "000001", NULL, true);
    CHECK(modified->status == 200);
    forget_notified();
    gnb_sends_transport_request(a1, "000001", NULL);
    CHECK(num_notified == 1);
    CHECK(num_notified >= 1 && notified_uri[0] && strcmp(notified_uri[0], "http://127.0.0.9:7777/third") == 0);
    forget_notified();

    modified = consumer_sends("POST", path, update_n2_json, true);
    gnb_sends_modification_response(a1, "000001", NULL, true);
    CHECK(modified->status == 200);
    forget_notified();
    gnb_sends_transport_request(a1, "000001", NULL);
    CHECK(num_notified == 1);
    CHECK(num_notified >= 1 && notified_uri[0] && strcmp(notified_uri[0], "http://127.0.0.9:7777/third") == 0);
    ogs_free(path);
}

/*
 * TS 38.413 V19.4.0 clause 8.17.5.2: "The NG-RAN node initiates the procedure by sending a BROADCAST SESSION TRANSPORT REQUEST
 * message to the AMF. The AMF responds with a BROADCAST SESSION TRANSPORT RESPONSE message."
 * TS 29.518 V19.8.0 clause 6.5.5.2.3.1: "This method shall support the request data structures specified in table 6.5.5.2.3.1-1
 * and the response data structures and response codes specified in table 6.5.5.2.3.1-2."
 * TS 29.518 V19.8.0 Table 6.5.5.2.3.1-3: "ContextStatusNotificationResponse | M | 1 | 200 OK | Successful response with content"
 * The Broadcast Transport Request Transfer of the NG-RAN node goes to the MB-SMF in a ContextStatusNotify POST, as a container of
 * the type BC_TRA_REQ with the ranId of the node, and nothing goes back to the node until the MB-SMF has answered. The 200 OK of
 * the MB-SMF is a ContextStatusNotificationResponse with a container of the type BC_TRA_RSP for that node: the node is answered
 * with one BROADCAST SESSION TRANSPORT RESPONSE, a successful outcome of the Broadcast Session Transport procedure, for the MBS
 * session of its request and with the Transfer of the MB-SMF octet for octet.
 */
static void test_5538cb358b4c_2715831355fb_be76ec5c5647_a_transport_request_is_notified_and_answered_with_the_transport_response(void)
{
    static const uint8_t answer[] = { 0x0a, 0x0b, 0x0c };
    static const uint8_t request[] = { 0x00, 0x01, 0x02 };
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2;
    fake_stream_t *created;
    sent_t sent[NUM_SENT];
    multipart_t m;
    cJSON *body;
    char *json, *ran;

    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a1, "000001", NULL);
    gnb_sends_setup_response(a2, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a1, sent);
    take_sent(a2, sent);
    forget_notified();

    gnb_sends_transport_request(a1, "000001", NULL);
    CHECK(num_notified == 1);
    if (num_notified != 1)
        return;
    CHECK(notified_method[0] && strcmp(notified_method[0], "POST") == 0);
    inspect_multipart(notified_type[0], notified[0], notified_len[0], &m);
    CHECK(m.typed && m.json_root && m.ngap_parts == 1 && m.refs == 1 && m.refs_found == 1);
    CHECK(holds_bytes(notified[0], notified_len[0], request, sizeof(request)));
    body = notified_json(0);
    CHECK(body && json_fits(body, context_status_required, context_status_members) && is_session(body, "000001"));
    CHECK(body && info_is(body, 0, "BC_TRA_REQ", a1));
    cJSON_Delete(body);
    CHECK(take_sent(a1, sent) == 0);

    ran = ran_id_json(a1);
    json = ogs_msprintf("{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"n2MbsSmInfoList\":[{\"ngapIeType\":\"BC_TRA_RSP\",\"ngapData\":{\"contentId\":\"rsp\"},\"ranId\":%s}]}", ran);
    mbs_smf_answers(0, 200, json, answer, sizeof(answer));
    ogs_free(json);
    ogs_free(ran);

    CHECK(take_sent(a1, sent) == 1);
    CHECK(sent[0].successful && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionTransport);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "000001") == 0);
    CHECK(sent[0].container_len == sizeof(answer) && memcmp(sent[0].container, answer, sizeof(answer)) == 0);
    CHECK(take_sent(a2, sent) == 0);
}

/*
 * TS 38.413 V19.4.0 clause 8.17.5.3: "In case the shared NG-U transport cannot be setup successfully, the AMF shall respond with
 * the BROADCAST SESSION TRANSPORT FAILURE message to the NG-RAN node with an appropriate cause value."
 * A Broadcast Session Transport Request whose transport cannot be set up is answered with the BROADCAST SESSION TRANSPORT FAILURE
 * message, an unsuccessful outcome of the procedure that names the MBS session and has a Cause: the cause of the Failure
 * Transfer when the MB-SMF returns a container of the type BC_TRA_FAIL (radio network, unspecified); the cause transport
 * resource unavailable when the MB-SMF answers with another status or with none (204 No Content, 500, no answer); the cause
 * unknown MBS session ID when the AMF holds no context for the session. In each case the node is sent no Transport Response.
 */
static void test_0c138cc5cd7a_a_transport_request_that_cannot_be_set_up_is_answered_with_the_transport_failure(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1;
    fake_stream_t *created;
    sent_t sent[NUM_SENT];
    ogs_tmgi_t tmgi;
    ogs_pkbuf_t *failure;
    char *json, *ran;
    int round;

    reset();
    a1 = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a1, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a1, sent);
    forget_notified();

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)"000001";
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    failure = ngap_build_broadcast_transport_failure_transfer(&tmgi, NULL, NGAP_Cause_PR_radioNetwork,
            NGAP_CauseRadioNetwork_unspecified);
    CHECK(failure != NULL);
    ran = ran_id_json(a1);
    json = ogs_msprintf("{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"n2MbsSmInfoList\":[{\"ngapIeType\":\"BC_TRA_FAIL\",\"ngapData\":{\"contentId\":\"rsp\"},\"ranId\":%s}]}", ran);

    for (round = 0; round < 4; round++) {
        gnb_sends_transport_request(a1, "000001", NULL);
        CHECK(num_notified == 1);
        CHECK(take_sent(a1, sent) == 0);
        if (num_notified != 1)
            break;
        if (round == 0 && failure)
            mbs_smf_answers(0, 200, json, failure->data, failure->len);
        else if (round == 1)
            mbs_smf_answers(0, 204, NULL, NULL, 0);
        else if (round == 2)
            mbs_smf_answers(0, 500, NULL, NULL, 0);
        else {
            /* no answer: the MB-SMF could not be reached */
            notified_cb[0](OGS_ERROR, NULL, notified_data[0]);
            notified_cb[0] = NULL;
            notified_data[0] = NULL;
        }
        CHECK(take_sent(a1, sent) == 1);
        CHECK(sent[0].unsuccessful && !sent[0].successful && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionTransport);
        CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "000001") == 0);
        if (round == 0) {
            CHECK(sent[0].cause_group == NGAP_Cause_PR_radioNetwork && sent[0].cause == NGAP_CauseRadioNetwork_unspecified);
            CHECK(sent[0].container_len > 0);
        } else {
            CHECK(sent[0].cause_group == NGAP_Cause_PR_transport &&
                    sent[0].cause == NGAP_CauseTransport_transport_resource_unavailable);
        }
        forget_notified();
    }
    ogs_free(json);
    ogs_free(ran);
    if (failure)
        ogs_pkbuf_free(failure);

    gnb_sends_transport_request(a1, "000009", NULL);
    CHECK(num_notified == 0);
    CHECK(take_sent(a1, sent) == 1);
    CHECK(sent[0].unsuccessful && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionTransport);
    CHECK(sent[0].cause_group == NGAP_Cause_PR_radioNetwork && sent[0].cause == NGAP_CauseRadioNetwork_unknown_MBS_Session_ID);
}

/* The TAC of a third service area, for the tests that move an MBS service area across three nodes */
#define TAC_C 3

#define PLMN_JSON "{\"mcc\":\"999\",\"mnc\":\"70\"}"
#define TAI_JSON(tac) "{\"plmnId\":" PLMN_JSON ",\"tac\":\"" tac "\"}"

static amf_mbs_context_t *find_context(const char *service_id)
{
    ogs_tmgi_t tmgi;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)service_id;
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    return amf_mbs_context_find_by_tmgi(&tmgi);
}

/* The members of ContextCreateReqData that TS29518_Namf_MBSBroadcast.yaml (V19.8.0) requires; the AMF refuses a request
 * that lacks one */
static const char *const context_create_req_required[] = { "mbsSessionId", "n2MbsSmInfo", "notifyUri", "snssai", NULL };

/*
 * TS 29.518 V19.8.0 clause 6.5.3.2.3.1: "This method shall support the request data structures specified in table
 * 6.5.3.2.3.1-2 and the response data structures and response codes specified in table 6.5.3.2.3.1-3."
 * TS 29.518 V19.8.0 Table 6.5.6.2.2-1: "n2MbsSmInfo | N2MbsSmInfo | M | 1 | This IE shall be present and shall contain N2 MBS
 * Session Management related information.(see clause 6.5.6.4)."
 * TS 29.518 V19.8.0 Table 6.5.6.2.2-1: "mbsServiceArea | MbsServiceArea | C | 0..1 | MBS Service Area This IE shall be present
 * if this is a Local broadcast MBS session. (NOTE 1)"
 * TS 29.518 V19.8.0 Table 6.5.6.2.2-1: "mbsServiceAreaInfoList | array(MbsServiceAreaInfo) | C | 1..N | List of MBS service areas
 * and their related Area Session IDs. This IE shall be present if this is a Location dependent broadcast MBS service. (NOTE 1)"
 * TS 29.518 V19.8.0 Table 6.5.6.2.2-1: "mbsmfId | NfInstanceId | O | 0..1 | This IE may be present to contain the NF Instance ID
 * of the MB-SMF."
 * TS 29.518 V19.8.0 Table 6.5.6.2.2-1: "mbsmfServiceInstId | string | O | 0..1 | This IE may be present to contain the NF Service
 * Instance ID within the NF Instance of the MB-SMF."
 * The ContextCreateReqData of the pinned OpenAPI file requires mbsSessionId, n2MbsSmInfo, notifyUri and snssai: a request that
 * lacks any one of them is refused with 400 Bad Request, makes no context and sends nothing to a node. The container of the
 * n2MbsSmInfo reaches the node, in the Setup Request, octet for octet. The mbsServiceArea of a local session limits the nodes
 * that are sent the Setup Request to those of that area, and the mbsServiceAreaInfoList of a location dependent session makes one
 * context for its Area Session IDs, whose nodes are each sent one. A request with the optional members of the type (mbsmfId,
 * mbsmfServiceInstId, maxResponseTime, associatedSessionId) is accepted.
 */
static void test_154ed3b2c242_94bbc7446689_af8958dc7152_34f961a03860_de414f8e8000_1e43c3cf2b65_73a172caa6d8_d65081e4479d_636cca92654b_context_create_reads_its_request_data(void)
{
    const uint32_t tac_a = TAC_A, tac_b = TAC_B;
    const int areas[] = { 1, 2 };
    const uint32_t area_tacs[] = { TAC_A, TAC_B };
    amf_gnb_t *a, *b;
    fake_stream_t *refused, *local, *dependent, *optional;
    amf_mbs_context_t *ctx;
    sent_t sent[NUM_SENT];
    char *json;
    int i;

    reset();
    a = add_gnb(&tac_a, 1);
    b = add_gnb(&tac_b, 1);

    for (i = 0; context_create_req_required[i]; i++) {
        json = json_edit(create_json("000001", NULL, NULL, &tac_a, 0), context_create_req_required[i], NULL, NULL);
        refused = consumer_sends("POST", "/mbs-contexts", json, true);
        ogs_free(json);
        CHECK(problem(refused, 400));
        CHECK(num_contexts() == 0);
        CHECK(take_sent(a, sent) == 0 && take_sent(b, sent) == 0);
    }

    memcpy(consumer_container, "\x00\x0a\x0b\x0c", sizeof(consumer_container));
    local = create_on_the_wire("000001", tac_a);
    CHECK(local->open);
    CHECK(num_contexts() == 1);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    CHECK(sent[0].container_len == 4 && memcmp(sent[0].container, "\x00\x0a\x0b\x0c", 4) == 0);
    CHECK(take_sent(b, sent) == 0);
    ctx = ogs_list_first(&amf_self()->amf_mbs_context_list);
    CHECK(ctx && !ctx->location_dependent);

    json = create_json("000002", NULL, areas, area_tacs, 2);
    dependent = consumer_sends("POST", "/mbs-contexts", json, true);
    ogs_free(json);
    CHECK(dependent->open);
    CHECK(num_contexts() == 2);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "000002") == 0);
    CHECK(take_sent(b, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "000002") == 0);
    ctx = find_context("000002");
    CHECK(ctx && ctx->location_dependent && ogs_list_count(&ctx->area_items) == 2);

    json = json_edit(create_json("000003", NULL, NULL, &tac_a, 0), NULL, "mbsmfId", "\"11111111-2222-4333-8444-555555555555\"");
    json = json_edit(json, NULL, "mbsmfServiceInstId", "\"mbsmf-service-1\"");
    json = json_edit(json, NULL, "maxResponseTime", "3600");
    json = json_edit(json, NULL, "associatedSessionId", "\"associated-1\"");
    optional = consumer_sends("POST", "/mbs-contexts", json, true);
    ogs_free(json);
    CHECK(optional->open);
    CHECK(num_contexts() == 3);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    gnb_sends_setup_response(a, "000003", NULL);
    CHECK(optional->status == 201);
}

/*
 * TS 29.518 V19.8.0 Table 6.5.6.2.5-1: "ranIdList | array(GlobalRanNodeId) | O | 1..N | This IE may be included when the MBS
 * session update is to be performed only in a list of specific NG-RAN(s) as specified in clause 8.3.2.3 of TS 23.527 [33])."
 * TS 29.518 V19.8.0 Table 6.5.6.2.5-1: "noNgapSignallingInd | boolean | O | 0..1 | This IE may be present during the restoration
 * procedure to select an alternative AMF for a Broadcast MBS Session at AMF failure as specified in clause 8.3.2.4 of TS 23.527
 * [33]). When present, this IE shall be set as following: - true: the AMF may consider to not trigger a NGAP signaling message to
 * any NG-RAN."
 * Three nodes hold the session. A ContextUpdate with a ranIdList of one of them is performed in that node only, with a Setup
 * Request that carries the container of the request, and its answer is the answer to the update. One with noNgapSignallingInd
 * true triggers no NGAP message at all, keeps the container for a later restoration and is answered 204 No Content; one without
 * the indicator changes the session in every node as usual.
 */
static void test_2b7244ded6c4_f35ce9b55a6e_a_ran_id_list_and_no_ngap_signalling_ind_decide_where_the_update_goes(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a, *b, *c;
    fake_stream_t *created, *listed, *silent, *plain;
    amf_mbs_context_t *ctx;
    sent_t sent[NUM_SENT];
    char *path, *ran, *json;

    reset();
    a = add_gnb(&tac_a, 1);
    b = add_gnb(&tac_a, 1);
    c = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a, "000001", NULL);
    gnb_sends_setup_response(b, "000001", NULL);
    gnb_sends_setup_response(c, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a, sent);
    take_sent(b, sent);
    take_sent(c, sent);
    path = context_path(created, "/update");

    ran = ran_id_json(b);
    json = ogs_msprintf("{" UPDATE_N2_MEMBER ",\"ranIdList\":[%s]}", ran);
    consumer_container[3] = 7;
    listed = consumer_sends("POST", path, json, true);
    ogs_free(json);
    ogs_free(ran);
    CHECK(listed->open);
    CHECK(take_sent(a, sent) == 0 && take_sent(c, sent) == 0);
    CHECK(take_sent(b, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "000001") == 0);
    CHECK(sent[0].container_len == 4 && sent[0].container[3] == 7);
    gnb_sends_setup_response(b, "000001", NULL);
    CHECK(listed->status == 200);

    consumer_container[3] = 8;
    silent = consumer_sends("POST", path,
            "{" UPDATE_N2_MEMBER ",\"noNgapSignallingInd\":true,\"mbsServiceArea\":" TAI_AREA_JSON("000001") "}", true);
    CHECK(silent->status == 204);
    CHECK(silent->content == NULL && silent->content_type == NULL);
    CHECK(take_sent(a, sent) == 0 && take_sent(b, sent) == 0 && take_sent(c, sent) == 0);
    ctx = amf_mbs_context_find_by_ref(ref_of(created));
    CHECK(ctx && ctx->n2_mbs_sm_request && ctx->n2_mbs_sm_request->len == 4 && ctx->n2_mbs_sm_request->data[3] == 8);

    consumer_container[3] = 9;
    plain = consumer_sends("POST", path, update_n2_json, true);
    CHECK(plain->open);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionModification);
    CHECK(sent[0].container_len == 4 && sent[0].container[3] == 9);
    CHECK(take_sent(b, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionModification);
    CHECK(take_sent(c, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionModification);
    ogs_free(path);
}

/*
 * TS 29.518 V19.8.0 Table 6.5.6.2.5-1: "n2MbsInfoChangeInd | boolean | O | 0..1 | When present, this IE shall indicate whether the
 * information within the N2 MBS Session Management container has changed or not, as follows: - true: the information has changed;
 * - false: the information has not changed."
 * TS 29.518 V19.8.0 Table 6.5.6.2.5-1: "n2MbsSmInfo | N2MbsSmInfo | O | 0..1 | When present, this IE shall contain N2 MBS Session
 * Management related information.(see clause 6.5.6.4)."
 * TS 38.413 V19.4.0 clause 8.17.2.2: "The AMF initiates the procedure by sending a BROADCAST SESSION MODIFICATION REQUEST message
 * to the NG-RAN node."
 * Node a serves the service area TAC 1, node b TAC 2, node c TAC 3; the session is in a and b. A ContextUpdate that adds TAC 3 to
 * the service area and says that the container is unchanged (n2MbsInfoChangeInd false) is sent to the node the change affects
 * (c, a Setup Request) and not to a or b. The one that says that it has changed (true) is sent to every node: a Modification
 * Request with the new container to a and b, and the node c, that the service area now covers, a Setup Request.
 */
static void test_67ef32ef70d7_4e2b3077245d_435a396ec8de_the_container_of_an_update_reaches_the_nodes_that_the_change_affects(void)
{
    const uint32_t tac_a = TAC_A, tac_b = TAC_B, tac_c = TAC_C;
    amf_gnb_t *a, *b, *c;
    fake_stream_t *created, *unchanged, *changed;
    sent_t sent[NUM_SENT];
    char *path, *json;

    reset();
    a = add_gnb(&tac_a, 1);
    b = add_gnb(&tac_b, 1);
    c = add_gnb(&tac_c, 1);
    json = json_edit(create_json("000001", NULL, NULL, &tac_a, 0), "mbsServiceArea", "mbsServiceArea",
            "{\"taiList\":[" TAI_JSON("000001") "," TAI_JSON("000002") "]}");
    created = consumer_sends("POST", "/mbs-contexts", json, true);
    ogs_free(json);
    CHECK(take_sent(a, sent) == 1 && take_sent(b, sent) == 1 && take_sent(c, sent) == 0);
    gnb_sends_setup_response(a, "000001", NULL);
    gnb_sends_setup_response(b, "000001", NULL);
    CHECK(created->status == 201);
    path = context_path(created, "/update");

    consumer_container[3] = 5;
    unchanged = consumer_sends("POST", path, "{" UPDATE_N2_MEMBER ",\"n2MbsInfoChangeInd\":false,\"mbsServiceArea\":{\"taiList\":["
            TAI_JSON("000001") "," TAI_JSON("000002") "," TAI_JSON("000003") "]}}", true);
    CHECK(take_sent(a, sent) == 0 && take_sent(b, sent) == 0);
    CHECK(take_sent(c, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    gnb_sends_setup_response(c, "000001", NULL);
    CHECK(unchanged->status == 200 || unchanged->status == 204);

    consumer_container[3] = 6;
    changed = consumer_sends("POST", path, "{" UPDATE_N2_MEMBER ",\"n2MbsInfoChangeInd\":true,\"mbsServiceArea\":{\"taiList\":["
            TAI_JSON("000001") "," TAI_JSON("000002") "," TAI_JSON("000003") "]}}", true);
    CHECK(changed->open);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionModification);
    CHECK(sent[0].container_len == 4 && sent[0].container[3] == 6);
    CHECK(take_sent(b, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionModification);
    CHECK(sent[0].container_len == 4 && sent[0].container[3] == 6);
    CHECK(take_sent(c, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionModification);
    CHECK(sent[0].container_len == 4 && sent[0].container[3] == 6);
    ogs_free(path);
}

/*
 * TS 29.518 V19.8.0 Table 6.5.6.2.5-1: "mbsServiceArea | MbsServiceArea | O | 0..1 | MBS Service Area This IE may be present for a
 * Location independent broadcast MBS session. (NOTE)"
 * TS 29.518 V19.8.0 Table 6.5.6.2.5-1: "mbsServiceAreaInfoList | array(MbsServiceAreaInfo) | O | 1..N | List of MBS service areas and
 * their related Area Session IDs. This IE may be present for a Local broadcast MBS service. (NOTE)"
 * TS 23.247 V19.3.0 clause 7.3.3: "Depending on the change of the MBS service area, the AMF may send MBS Session Resource Setup to some NG-RANs in new MBS service area (see clause 7.3.1) and MBS Session Resource Release to some other NG-RANs in old MBS service area."
 * A ContextUpdate of a location independent session with a new mbsServiceArea, and one of a location dependent session with a new
 * mbsServiceAreaInfoList, each move the session: the node of the new area is sent a Setup Request, the node of the old area a
 * Release Request.
 */
static void test_d0e30cc265a5_aa7a3ce658d3_986583788dfc_4410dea4a658_an_update_of_the_service_area_moves_the_session_between_the_nodes(void)
{
    const uint32_t tac_a = TAC_A, tac_b = TAC_B;
    const int area_1 = 1;
    amf_gnb_t *a, *b;
    fake_stream_t *created, *moved;
    sent_t sent[NUM_SENT];
    char *path;

    reset();
    a = add_gnb(&tac_a, 1);
    b = add_gnb(&tac_b, 1);

    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a, sent);
    take_sent(b, sent);
    path = context_path(created, "/update");
    moved = consumer_sends("POST", path, "{" UPDATE_N2_MEMBER ",\"mbsServiceArea\":" TAI_AREA_JSON("000002") "}", true);
    CHECK(moved->open);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    CHECK(take_sent(b, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    gnb_sends_setup_response(b, "000001", NULL);
    CHECK(moved->status == 200 || moved->status == 204);
    ogs_free(path);

    reset();
    a = add_gnb(&tac_a, 1);
    b = add_gnb(&tac_b, 1);
    {
        char *json = create_json("000002", NULL, &area_1, &tac_a, 1);

        created = consumer_sends("POST", "/mbs-contexts", json, true);
        ogs_free(json);
    }
    gnb_sends_setup_response(a, "000002", NULL);
    CHECK(created->status == 201);
    take_sent(a, sent);
    take_sent(b, sent);
    path = context_path(created, "/update");
    moved = consumer_sends("POST", path, "{" UPDATE_N2_MEMBER ",\"mbsServiceAreaInfoList\":[{\"areaSessionId\":1,\"mbsServiceArea\":"
            TAI_AREA_JSON("000002") "}]}", true);
    CHECK(moved->open);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    CHECK(take_sent(b, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    gnb_sends_setup_response(b, "000002", NULL);
    CHECK(moved->status == 200 || moved->status == 204);
    ogs_free(path);
}

/* BROADCAST SESSION SETUP FAILURE of the gNB: the MBS Session ID, the Cause (radio network, unspecified) and a Failure Transfer
 * opaque to the AMF of \p transfer_len octets if \p transfer is given */
static void gnb_sends_setup_failure(amf_gnb_t *gnb, const char *service_id, const char *nid, const uint8_t *transfer,
        size_t transfer_len)
{
    ogs_ngap_message_t pdu;
    NGAP_UnsuccessfulOutcome_t *outcome;
    NGAP_BroadcastSessionSetupFailure_t *failure;
    NGAP_BroadcastSessionSetupFailureIEs_t *ie;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_unsuccessfulOutcome;
    pdu.choice.unsuccessfulOutcome = outcome = ogs_calloc(1, sizeof(*outcome));
    outcome->procedureCode = NGAP_ProcedureCode_id_BroadcastSessionSetup;
    outcome->criticality = NGAP_Criticality_reject;
    outcome->value.present = NGAP_UnsuccessfulOutcome__value_PR_BroadcastSessionSetupFailure;
    failure = ogs_calloc(1, sizeof(*failure));
    outcome->value.choice.BroadcastSessionSetupFailure = failure;
    failure->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_BroadcastSessionSetupFailure);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(failure->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_BroadcastSessionSetupFailureIEs__value_PR_MBS_SessionID;
    ie->value.choice.MBS_SessionID = ogs_calloc(1, sizeof(NGAP_MBS_SessionID_t));
    set_session_id(ie->value.choice.MBS_SessionID, service_id, nid);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(failure->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_Cause;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_BroadcastSessionSetupFailureIEs__value_PR_Cause;
    ie->value.choice.Cause = ogs_calloc(1, sizeof(NGAP_Cause_t));
    ie->value.choice.Cause->present = NGAP_Cause_PR_radioNetwork;
    ie->value.choice.Cause->choice.radioNetwork = NGAP_CauseRadioNetwork_unspecified;

    if (transfer) {
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(failure->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBSSessionSetupFailureTransfer;
        ie->criticality = NGAP_Criticality_ignore;
        ie->value.present =
            NGAP_BroadcastSessionSetupFailureIEs__value_PR_OCTET_STRING_CONTAINING_MBSSessionSetupOrModFailureTransfer_;
        ogs_asn_buffer_to_OCTET_STRING((void *)transfer, transfer_len,
                &ie->value.choice.OCTET_STRING_CONTAINING_MBSSessionSetupOrModFailureTransfer_);
    }

    deliver(&pdu, gnb, ngap_handle_broadcast_session_setup_failure);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.5: "If all the NG-RANs serving the Broadcast MBS session requested the AMF to release the
 * Broadcast MBS session, the AMF shall release the Broadcast MBS session context and send a notification with the releaseInd
 * attribute set to true to report to the MB-SMF that the Broadcast MBS session (context) is released at the AMF and NG-RANs."
 * TS 29.518 V19.8.0 clause 5.6.2.5: "The ContextStatusNotify service operation shall be used by the AMF to notify status change of a broadcast MBS session context to the NF Service Consumer (e.g. MB-SMF)."
 * TS 29.518 V19.8.0 Table 6.5.6.2.4-1: "operationEvents | array(OperationEvent) | O | 1..N | This IE may be present to report a
 * list of operation events related to the Broadcast MBS Session, e.g., when the Broadcast MBS Session is released in one of
 * NG-RANs as required by the NG-RAN, a failure of a NG-RAN."
 * The AMF notifies each kind of status change of the context of three nodes, each in a ContextStatusNotify POST that fits the
 * ContextStatusNotification of the pinned OpenAPI file: the completion of the start (operationStatus), the failure of a node
 * without restart (an NG_RAN_FAILURE_WITHOUT_RESTART event, when the AMF is set to report it), the release that a node required
 * (an NG_RAN_REQUIRED_RELEASE event, when it is set to report it), and the release of the context (releasedInd true, with the
 * event of the last node).
 */
static void test_39ed5d44456e_d952953b9c99_each_status_change_of_the_context_is_notified(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2, *a3;
    fake_stream_t *created;
    sent_t sent[NUM_SENT];
    cJSON *body;

    reset();
    amf_self()->mbs_report_ng_ran_failure = true;
    amf_self()->mbs_report_required_release = true;
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    a3 = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a1, "000001", NULL);
    gnb_sends_setup_response(a2, "000001", NULL);
    CHECK(created->status == 201);
    CHECK(num_notified == 1);
    body = notified_json(0);
    CHECK(body && json_fits(body, context_status_required, context_status_members) && member(body, "operationStatus") == NULL);
    cJSON_Delete(body);
    gnb_sends_setup_response(a3, "000001", NULL);
    CHECK(num_notified == 2);
    body = notified_json(1);
    CHECK(body && json_fits(body, context_status_required, context_status_members));
    CHECK(body && is_string(body, "operationStatus", "MBS_SESSION_START_COMPLETE"));
    CHECK(body && member(body, "operationEvents") == NULL && member(body, "releasedInd") == NULL);
    cJSON_Delete(body);
    forget_notified();
    take_sent(a1, sent);
    take_sent(a2, sent);
    take_sent(a3, sent);

    amf_namf_handle_mbs_broadcast_gnb_lost(a3);
    amf_gnb_remove(a3);
    CHECK(num_notified == 1);
    body = notified_json(0);
    CHECK(body && json_fits(body, context_status_required, context_status_members) && is_session(body, "000001"));
    CHECK(body && event_is(body, 0, "NG_RAN_FAILURE_WITHOUT_RESTART", a3));
    CHECK(body && member(body, "operationStatus") == NULL && member(body, "releasedInd") == NULL);
    cJSON_Delete(body);
    forget_notified();

    gnb_sends_release_required(a1, "000001", NULL);
    gnb_sends_release_response(a1, "000001", NULL);
    CHECK(num_notified == 1);
    body = notified_json(0);
    CHECK(body && json_fits(body, context_status_required, context_status_members));
    CHECK(body && event_is(body, 0, "NG_RAN_REQUIRED_RELEASE", a1));
    CHECK(body && member(body, "releasedInd") == NULL);
    cJSON_Delete(body);
    forget_notified();

    gnb_sends_release_required(a2, "000001", NULL);
    gnb_sends_release_response(a2, "000001", NULL);
    CHECK(num_notified == 1);
    body = notified_json(0);
    CHECK(body && json_fits(body, context_status_required, context_status_members));
    CHECK(body && event_is(body, 0, "NG_RAN_REQUIRED_RELEASE", a2));
    CHECK(body && cJSON_IsTrue(member(body, "releasedInd")));
    cJSON_Delete(body);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) == NULL);
}

/*
 * TS 29.518 V19.8.0 clause 6.5.3.2.3.1: "This method shall support the URI query parameters specified in table 6.5.3.2.3.1-1."
 * TS 29.518 V19.8.0 clause 6.5.3.3.3.1: "This method shall support the URI query parameters specified in table 6.5.3.3.3.1-1."
 * TS 29.518 V19.8.0 clause 6.5.3.3.3.1: "This method shall support the request data structures specified in table 6.5.3.3.3.1-2
 * and the response data structures and response codes specified in table 6.5.3.3.3.1-3."
 * TS 29.518 V19.8.0 clause 6.5.3.3.2: "This resource shall support the resource URI variables defined in table 6.5.3.3.2-1."
 * TS 29.518 V19.8.0 Table 6.5.3.3.2-1: "mbsContextRef | string | String identifying an individual broadcast MBS session context"
 * TS 29.518 V19.8.0 Table 6.5.3.3.3.1-3: "n/a | | | 204 No Content | Successful deletion of a broadcast MBS context"
 * Neither the POST of the collection nor the DELETE of an individual context has a query parameter (the tables name none: n/a),
 * and neither DELETE has a request body. A request with a query parameter that no table defines is refused with 400 and
 * INVALID_QUERY_PARAM (TS 29.500 clause 5.2.9), and the one without it is served. The
 * mbsContextRef of the path selects the context that is released, and no other: the context of another ref is as it was, and a
 * ref that names none is answered 404. The DELETE is answered 204 No Content with no body, after the node's answer when a node
 * holds the session, and at once, with the context gone, when no node does.
 */
static void test_d9bf0dd093af_5879208eff0a_24b0647498b8_f07469be389a_6d481d19a5f5_the_resources_serve_the_requests_of_their_tables(void)
{
    const uint32_t tac_a = TAC_A, tac_b = TAC_B;
    amf_gnb_t *a, *gone, *lone;
    fake_stream_t *refused, *first, *second, *third, *released, *missing, *immediate;
    sent_t sent[NUM_SENT];
    char *json, *path;

    reset();
    a = add_gnb(&tac_a, 1);
    gone = add_gnb(&tac_a, 1);

    json = create_json("000001", NULL, NULL, &tac_a, 0);
    answers_in_the_library = true;
    refused = consumer_sends("POST", "/mbs-contexts?unknown=1", json, true);
    answers_in_the_library = false;
    CHECK(is_refused_for_the_query(refused));
    CHECK(num_contexts() == 0);
    first = consumer_sends("POST", "/mbs-contexts", json, true);
    ogs_free(json);
    CHECK(num_contexts() == 1);
    gnb_sends_setup_response(a, "000001", NULL);
    gnb_sends_setup_response(gone, "000001", NULL);
    CHECK(first->status == 201);
    second = create_on_the_wire("000002", tac_a);
    gnb_sends_setup_response(a, "000002", NULL);
    CHECK(second->status == 201);
    CHECK(num_contexts() == 2);
    take_sent(a, sent);
    take_sent(gone, sent);

    /* the refusal of the query parameter comes before the lookup of the context, for a ref that names none and for one that does */
    answers_in_the_library = true;
    refused = consumer_sends("DELETE", "/mbs-contexts/unknown?unknown=1", NULL, false);
    CHECK(is_refused_for_the_query(refused));
    path = ogs_msprintf("%s?unknown=1", context_path(first, ""));
    refused = consumer_sends("DELETE", path, NULL, false);
    ogs_free(path);
    answers_in_the_library = false;
    CHECK(is_refused_for_the_query(refused));
    CHECK(num_contexts() == 2 && take_sent(a, sent) == 0);

    missing = consumer_sends("DELETE", "/mbs-contexts/unknown", NULL, false);
    CHECK(problem(missing, 404));
    CHECK(num_contexts() == 2);

    path = context_path(first, "");
    released = consumer_sends("DELETE", path, NULL, false);
    ogs_free(path);
    CHECK(released->open);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "000001") == 0);
    CHECK(take_sent(gone, sent) == 1);
    gnb_sends_release_response(a, "000001", NULL);
    CHECK(released->status == 204 && released->content == NULL && released->content_type == NULL);
    gnb_sends_release_response(gone, "000001", NULL);
    CHECK(amf_mbs_context_find_by_ref(ref_of(first)) == NULL);
    CHECK(amf_mbs_context_find_by_ref(ref_of(second)) != NULL);
    CHECK(num_contexts() == 1);

    /* no node holds the third session: the only node that serves its area has gone away */
    lone = add_gnb(&tac_b, 1);
    third = create_on_the_wire("000003", tac_b);
    gnb_sends_setup_response(lone, "000003", NULL);
    CHECK(third->status == 201);
    amf_gnb_remove(lone);
    path = context_path(third, "");
    immediate = consumer_sends("DELETE", path, NULL, false);
    ogs_free(path);
    CHECK(immediate->status == 204 && immediate->content == NULL);
    CHECK(amf_mbs_context_find_by_ref(ref_of(third)) == NULL);
}

/*
 * TS 29.518 V19.8.0 Table 6.5.6.2.7-1: "ranId | GlobalRanNodeId | M | 1 | This IE shall indicate the Global RAN ID of the gNB that
 * generated the N2 MBS Session Management related information, or of the gNB towards which the N2 MBS Session Management
 * related information is to be sent. The IE shall be present when the N2MbsSmInfo is included in the ContextCreate Response,
 * ContextUpdate Response, or ContextStatusNotify Request messages which are sent from the AMF to the NF service consumer (e.g.,
 * MB-SMF). The IE shall be present when the N2MbsSmInfo is included in the ContextStatusNotify Response messages which are sent
 * from the NF service consumer (e.g., MB-SMF) to the AMF."
 * TS 29.518 V19.8.0 clause 5.6.2.3: "If the AMF received the NG-RAN responses from all involved NG-RAN(s), the AMF shall include an indication of completion of the operation in all NG-RANs."
 * Two nodes serve the session. The ContextUpdate Response (200 OK, a ContextUpdateRspData of the pinned OpenAPI file) answers on
 * the first node's response with its container and its ranId and with no operationStatus, as the other node has not answered;
 * the other node's response goes in a ContextStatusNotify with its container, its ranId and MBS_SESSION_UPDATE_COMPLETE.
 */
static void test_5abfcc056c14_6e5702567f7c_e1d541db4402_an_update_response_names_the_ng_ran_of_its_container(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2;
    fake_stream_t *created, *updated;
    sent_t sent[NUM_SENT];
    cJSON *rsp, *notification;
    char *path;

    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a1, "000001", NULL);
    gnb_sends_setup_response(a2, "000001", NULL);
    CHECK(created->status == 201);
    take_sent(a1, sent);
    take_sent(a2, sent);
    forget_notified();
    path = context_path(created, "/update");

    updated = consumer_sends("POST", path, update_n2_json, true);
    CHECK(updated->open);
    gnb_sends_modification_response(a2, "000001", NULL, true);
    CHECK(updated->status == 200);
    rsp = stream_json(updated);
    CHECK(rsp && json_fits(rsp, context_update_rsp_required, context_update_rsp_members));
    CHECK(rsp && info_is(rsp, 0, "MBS_SES_RSP", a2));
    CHECK(rsp && member(rsp, "operationStatus") == NULL);
    CHECK(num_notified == 0);

    gnb_sends_modification_response(a1, "000001", NULL, true);
    CHECK(num_notified == 1);
    notification = notified_json(0);
    CHECK(notification && json_fits(notification, context_status_required, context_status_members));
    CHECK(notification && info_is(notification, 0, "MBS_SES_RSP", a1));
    CHECK(notification && is_string(notification, "operationStatus", "MBS_SESSION_UPDATE_COMPLETE"));
    cJSON_Delete(rsp);
    cJSON_Delete(notification);
    ogs_free(path);
}

/*
 * TS 23.247 V19.3.0 clause 7.3.1: "The AMF should respond success when it receives the first success response from the
 * NG-RAN(s). And if all NG-RAN(s) report failure, the AMF should respond failure."
 * TS 29.518 V19.8.0 clause 5.6.2.2: "The AMF should respond success when it receives the first successful response from the NG-RAN(s)."
 * TS 29.518 V19.8.0 clause 6.5.6.3.4: "MBS_SES_FAIL" | MBS Session Setup or Modification Failure Transfer
 * Two nodes serve the session; the first reports a failure with a Failure Transfer and the second succeeds: the ContextCreate is
 * answered 201 on the success, with the container of the failure (MBS_SES_FAIL, the ranId of its node) and the container of the
 * success, and with the indication of completion, as both have answered. When every node reports failure the ContextCreate is
 * answered with a failure status (a 4xx or 5xx with ProblemDetails), and no context is kept.
 */
static void test_c6721aa16887_64c1a056cc6c_3d165c739dd8_the_first_success_answers_the_create_and_all_failures_fail_it(void)
{
    static const uint8_t failure[] = { 0x00, 0x05, 0x04 };
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2;
    fake_stream_t *created, *failed;
    cJSON *rsp;

    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_failure(a1, "000001", NULL, failure, sizeof(failure));
    CHECK(created->open);
    gnb_sends_setup_response(a2, "000001", NULL);
    CHECK(created->status == 201);
    rsp = stream_json(created);
    CHECK(rsp && json_fits(rsp, context_create_rsp_required, context_create_rsp_members));
    CHECK(rsp && info_is(rsp, 0, "MBS_SES_FAIL", a1));
    CHECK(rsp && info_is(rsp, 1, "MBS_SES_RSP", a2));
    CHECK(rsp && is_string(rsp, "operationStatus", "MBS_SESSION_START_COMPLETE"));
    CHECK(holds_bytes(created->content, created->content_len, failure, sizeof(failure)));
    cJSON_Delete(rsp);

    reset();
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    failed = create_on_the_wire("000002", tac_a);
    gnb_sends_setup_failure(a1, "000002", NULL, NULL, 0);
    CHECK(failed->open);
    gnb_sends_setup_failure(a2, "000002", NULL, NULL, 0);
    CHECK(problem(failed, 500));
    CHECK(num_contexts() == 0);
}

/*
 * The multicast side of the AMF: Namf_MBSCommunication N2MessageTransfer (the MB-SMF asks the AMF to hand an N2 message of a
 * multicast session to the NG-RAN nodes), the Notify of a failure back to the MB-SMF, and Namf_MT EnableGroupReachability.
 * The requests go through the state machine of the AMF as the SBI server hands them to it; the NGAP messages that the AMF
 * writes for the nodes are decoded; the answers of the nodes come in through the NGAP handlers.
 */
#define MC_API "/namf-mbs-comm/v1"

static ogs_tmgi_t multicast_tmgi(const char *service_id)
{
    ogs_tmgi_t tmgi;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)service_id;
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    return tmgi;
}

/* The node \p gnb has established the shared delivery of the multicast session (what the AMF stores locally of it) */
static void shared_delivery(const ogs_tmgi_t *tmgi, bool has_area, uint16_t area, amf_gnb_t *gnb)
{
    amf_mbs_multicast_gnb_context_t *ctx = amf_mbs_multicast_gnb_context_create(tmgi, NULL, has_area, area, gnb);

    ogs_assert(ctx);
    ctx->established = true;
}

/* The MbsN2MessageTransferReqData of the MB-SMF: the session, the N2 MBS SM info of the type \p ie_type with its binary part
 * "n2", and the attributes of \p extra (a text that starts with a comma) if any */
static char *transfer_json(const char *service_id, const char *ie_type, const char *extra)
{
    return ogs_msprintf("{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":%s}},"
            "\"n2MbsSmInfo\":{\"ngapIeType\":\"%s\",\"ngapData\":{\"contentId\":\"n2\"}}%s}",
            service_id, PLMN_JSON, ie_type, extra ? extra : "");
}

static fake_stream_t *transfer_posted(const char *json, bool with_n2)
{
    return consumer_sends_at(MC_API, OGS_SBI_HTTP_METHOD_POST, "/n2-messages/transfer", json, with_n2);
}

/* The answers of an NG-RAN node to the N2 messages of a multicast session */
typedef enum {
    MC_ACTIVATION_RESPONSE, MC_DEACTIVATION_RESPONSE, MC_UPDATE_RESPONSE, MC_ACTIVATION_FAILURE, MC_UPDATE_FAILURE
} mc_answer_e;

#define MULTICAST_RESPONSE(Procedure, handler) do { \
        NGAP_SuccessfulOutcome_t *outcome; \
        NGAP_Multicast##Procedure##Response_t *response; \
        NGAP_Multicast##Procedure##ResponseIEs_t *ie; \
        pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome; \
        pdu.choice.successfulOutcome = outcome = ogs_calloc(1, sizeof(*outcome)); \
        outcome->procedureCode = NGAP_ProcedureCode_id_Multicast##Procedure; \
        outcome->criticality = NGAP_Criticality_reject; \
        outcome->value.present = NGAP_SuccessfulOutcome__value_PR_Multicast##Procedure##Response; \
        response = ogs_calloc(1, sizeof(*response)); \
        outcome->value.choice.Multicast##Procedure##Response = response; \
        response->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_Multicast##Procedure##Response); \
        ie = ogs_calloc(1, sizeof(*ie)); \
        ASN_SEQUENCE_ADD(response->protocolIEs, ie); \
        ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID; \
        ie->criticality = NGAP_Criticality_reject; \
        ie->value.present = NGAP_Multicast##Procedure##ResponseIEs__value_PR_MBS_SessionID; \
        ie->value.choice.MBS_SessionID = ogs_calloc(1, sizeof(NGAP_MBS_SessionID_t)); \
        set_session_id(ie->value.choice.MBS_SessionID, service_id, NULL); \
        deliver(&pdu, gnb, handler); \
    } while (0)

#define MULTICAST_FAILURE(Procedure, handler) do { \
        NGAP_UnsuccessfulOutcome_t *outcome; \
        NGAP_Multicast##Procedure##Failure_t *failure; \
        NGAP_Multicast##Procedure##FailureIEs_t *ie; \
        pdu.present = NGAP_NGAP_PDU_PR_unsuccessfulOutcome; \
        pdu.choice.unsuccessfulOutcome = outcome = ogs_calloc(1, sizeof(*outcome)); \
        outcome->procedureCode = NGAP_ProcedureCode_id_Multicast##Procedure; \
        outcome->criticality = NGAP_Criticality_reject; \
        outcome->value.present = NGAP_UnsuccessfulOutcome__value_PR_Multicast##Procedure##Failure; \
        failure = ogs_calloc(1, sizeof(*failure)); \
        outcome->value.choice.Multicast##Procedure##Failure = failure; \
        failure->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_Multicast##Procedure##Failure); \
        ie = ogs_calloc(1, sizeof(*ie)); \
        ASN_SEQUENCE_ADD(failure->protocolIEs, ie); \
        ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID; \
        ie->criticality = NGAP_Criticality_reject; \
        ie->value.present = NGAP_Multicast##Procedure##FailureIEs__value_PR_MBS_SessionID; \
        ie->value.choice.MBS_SessionID = ogs_calloc(1, sizeof(NGAP_MBS_SessionID_t)); \
        set_session_id(ie->value.choice.MBS_SessionID, service_id, NULL); \
        ie = ogs_calloc(1, sizeof(*ie)); \
        ASN_SEQUENCE_ADD(failure->protocolIEs, ie); \
        ie->id = NGAP_ProtocolIE_ID_id_Cause; \
        ie->criticality = NGAP_Criticality_ignore; \
        ie->value.present = NGAP_Multicast##Procedure##FailureIEs__value_PR_Cause; \
        ie->value.choice.Cause = ogs_calloc(1, sizeof(NGAP_Cause_t)); \
        ie->value.choice.Cause->present = group; \
        if (group == NGAP_Cause_PR_transport) \
            ie->value.choice.Cause->choice.transport = cause; \
        else \
            ie->value.choice.Cause->choice.radioNetwork = cause; \
        deliver(&pdu, gnb, handler); \
    } while (0)

/* The node \p gnb answers; a failure carries the Cause of \p group and \p cause (the radioNetwork or the transport group) */
static void gnb_answers_multicast(amf_gnb_t *gnb, const char *service_id, mc_answer_e kind, NGAP_Cause_PR group, long cause)
{
    ogs_ngap_message_t pdu;

    memset(&pdu, 0, sizeof(pdu));
    switch (kind) {
    case MC_ACTIVATION_RESPONSE:
        MULTICAST_RESPONSE(SessionActivation, ngap_handle_multicast_session_activation_response);
        break;
    case MC_DEACTIVATION_RESPONSE:
        MULTICAST_RESPONSE(SessionDeactivation, ngap_handle_multicast_session_deactivation_response);
        break;
    case MC_UPDATE_RESPONSE:
        MULTICAST_RESPONSE(SessionUpdate, ngap_handle_multicast_session_update_response);
        break;
    case MC_ACTIVATION_FAILURE:
        MULTICAST_FAILURE(SessionActivation, ngap_handle_multicast_session_activation_failure);
        break;
    case MC_UPDATE_FAILURE:
        MULTICAST_FAILURE(SessionUpdate, ngap_handle_multicast_session_update_failure);
        break;
    }
}

static void gnb_confirms_multicast(amf_gnb_t *gnb, const char *service_id, mc_answer_e kind)
{
    gnb_answers_multicast(gnb, service_id, kind, NGAP_Cause_PR_NOTHING, 0);
}

/* The attributes the MbsN2MessageTransferRspData has (TS 29.518 V19.8.0 table 6.6.6.2.3-1) */
static const char *const transfer_rsp_required[] = { "result", NULL };
static const char *const transfer_rsp_members[] = { "result", "supportedFeatures", "failureList", NULL };
/* The Notification and its RanFailure (tables 6.6.6.2.5-1 and 6.6.6.2.6-1) */
static const char *const notification_required[] = { "mbsSessionId", "failureList", NULL };
static const char *const notification_members[] = { "mbsSessionId", "areaSessionId", "failureList", "notifyCorrelationId", NULL };
static const char *const ran_failure_required[] = { "ranId", NULL };
static const char *const ran_failure_members[] = { "ranId", "ranFailureCause", "ranFailureIndication", NULL };
static const char *const ng_ap_cause_required[] = { "group", "value", NULL };

/* The 200 OK of the AMF: a MbsN2MessageTransferRspData of the result \p result */
static bool transfer_succeeded(const fake_stream_t *stream, const char *result)
{
    cJSON *body = stream_json(stream);
    bool ok = !stream->open && stream->status == OGS_SBI_HTTP_STATUS_OK && body &&
        json_fits(body, transfer_rsp_required, transfer_rsp_members) && is_string(body, "result", result);

    cJSON_Delete(body);
    return ok;
}

/*
 * The ngapData of the request is the NGAP message of the node, and the answer of a node is the answer of the request.
 *
 * TS 29.518 V19.8.0 Table 6.6.3.1.4.2.2-1: "MbsN2MessageTransferReqData | M | 1 | Representation of the data related to a multicast MBS session to be sent to the NG-RAN node(s) by the AMF."
 * TS 29.518 V19.8.0 Table 6.6.3.1.4.2.2-2: "MbsN2MessageTransferRspData | M | 1 | 200 OK | Indicates that the AMF has successfully initiated the transfer of N2 Information to the AN."
 * TS 29.518 V19.8.0 Table 6.6.6.2.2-1: "mbsSessionId | MbsSessionId | M | 1 | This IE shall be included to identify the MBS session to which the N2 information to be transferred is related. |"
 * TS 29.518 V19.8.0 Table 6.6.6.2.2-1: "n2MbsSmInfo | N2MbsSmInfo | M | 1 | This IE shall contain the N2 MBS Session Information to be transferred to the NG-RAN nodes serving the MBS session and additional information required for the processing of the message by the AMF. |"
 * TS 29.518 V19.8.0 Table 6.6.6.2.4-1: "ngapIeType | MbsNgapIeType | M | 1 | This IE shall indicate the NGAP IE type of the ngapData as specified in clause 6.6.6.4.2.2."
 * TS 29.518 V19.8.0 Table 6.6.6.2.4-1: "ngapData | RefToBinaryData | M | 1 | This IE shall contain the reference the binary data part carrying the NGAP data."
 * TS 29.518 V19.8.0 Table 6.6.6.2.3-1: "result | N2InformationTransferResult | M | 1 | This IE shall provide the result of the MBS N2 information transfer processing at the AMF."
 * TS 29.518 V19.8.0 clause 5.7.2.2: "- MBS session activation procedure (see clause 7.2.5.2 of TS 23.247 [55]);"
 * TS 29.518 V19.8.0 clause 5.7.2.2: “2a. On success, the AMF shall respond with a "200 OK" status code with MbsN2MessageTransferRspData data structure. The AMF should respond success when it receives the first successful response from the NG-RAN(s).”
 * TS 38.413 V19.4.0 clause 8.18.3.2: "The AMF initiates the procedure by sending a MULTICAST SESSION ACTIVATION REQUEST message to the NG-RAN node."
 * TS 29.518 V19.8.0 clause 6.6.1: “- The <apiName> shall be "namf-mbs-comm".”
 * (c08e7b1e7e82: clause 6.6.3.1.2 writes the resource URI with the API name namf-comm, and its table 6.6.3.1.2-1 sends the
 * variables apiRoot and apiVersion to clause 6.6.1, which gives the API name namf-mbs-comm and the version v1; the AMF
 * serves what clause 6.6.1 gives, the specification is inconsistent here.)
 */
static void test_0cd6839c5f3e_63a40dc21f65_65d78adba80f_abcc1abe035d_307fae749dd4_524c13a45e24_723114a64baa_7c01a09b33a0_aaf0007986b0_c08e7b1e7e82_an_activation_goes_to_the_nodes_of_the_session_and_the_first_answer_answers_it(void)
{
    const uint32_t tacs[] = { TAC_A };
    ogs_tmgi_t tmgi = multicast_tmgi("00A001");
    amf_gnb_t *a, *b;
    sent_t sent[NUM_SENT];
    fake_stream_t *stream;
    char *json;

    reset();
    a = add_gnb(tacs, 1);
    b = add_gnb(tacs, 1);
    shared_delivery(&tmgi, false, 0, a);
    shared_delivery(&tmgi, false, 0, b);

    json = transfer_json("00A001", "MBS_SES_ACT_REQ", NULL);
    stream = transfer_posted(json, true);
    ogs_free(json);
    /* the answer waits for an NG-RAN node */
    CHECK(stream->open);
    /* each node of the session is sent the MULTICAST SESSION ACTIVATION REQUEST of the session with the binary part as its transfer */
    CHECK(take_sent(a, sent) == 1 && sent[0].initiating && sent[0].procedure == NGAP_ProcedureCode_id_MulticastSessionActivation);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "00A001") == 0 && !sent[0].has_nid);
    CHECK(sent[0].container_len == sizeof(consumer_container) && memcmp(sent[0].container, consumer_container, sizeof(consumer_container)) == 0);
    CHECK(take_sent(b, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_MulticastSessionActivation);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "00A001") == 0);

    /* the first success of a node is the 200 OK, with the result of the transfer; the answer of the other node adds nothing */
    gnb_confirms_multicast(b, "00A001", MC_ACTIVATION_RESPONSE);
    CHECK(transfer_succeeded(stream, "N2_INFO_TRANSFER_INITIATED"));
    CHECK(!ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    gnb_confirms_multicast(a, "00A001", MC_ACTIVATION_RESPONSE);
    CHECK(transfer_succeeded(stream, "N2_INFO_TRANSFER_INITIATED"));
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    CHECK(num_notified == 0);

    reset();
    amf_mbs_multicast_gnb_context_release(&tmgi, NULL, false, 0, a);
    amf_mbs_multicast_gnb_context_release(&tmgi, NULL, false, 0, b);
}

/*
 * A deactivation and an update of the session are the other two procedures of the operation; an update of a location
 * dependent session names the area session, and goes to the nodes of that area only.
 *
 * TS 29.518 V19.8.0 clause 5.7.2.2: "- MBS session deactivation procedure (see clause 7.2.5.3 of TS 23.247 [55]); and"
 * TS 29.518 V19.8.0 clause 5.7.2.2: "- Multicast session update procedure (see clause 7.2.6 of TS 23.247 [55])."
 * TS 29.518 V19.8.0 Table 6.6.6.2.2-1: "areaSessionId | AreaSessionId | O | 0..1 | Area Session ID This IE may be present, if this is a Location dependent multicast MBS session. |"
 * TS 38.413 V19.4.0 clause 8.18.4.2: "The AMF initiates the procedure by sending a MULTICAST SESSION DEACTIVATION REQUEST message to the NG-RAN node."
 * TS 38.413 V19.4.0 clause 8.18.5.2: "The AMF initiates the procedure by sending a MULTICAST SESSION UPDATE REQUEST message to the NG-RAN node."
 * TS 38.413 V19.4.0 clause 8.18.5.2: "For location dependent multicast session, the AMF shall include the MBS Area Session ID IE in the MULTICAST SESSION UPDATE REQUEST message, and the NG-RAN node shall provide the same value of the MBS Area Session ID IE in the MULTICAST SESSION UPDATE RESPONSE message."
 */
static void test_2c70c6f962a7_3862f694a30e_436b54cfc8ee_3586c61664dd_01ac4ea740b9_cc1322bfcf04_a_deactivation_and_an_update_of_the_area_go_to_the_nodes_of_the_session_and_its_area(void)
{
    const uint32_t tacs[] = { TAC_A };
    ogs_tmgi_t tmgi = multicast_tmgi("00A002");
    amf_gnb_t *a, *b, *c;
    sent_t sent[NUM_SENT];
    fake_stream_t *stream;
    char *json;

    reset();
    a = add_gnb(tacs, 1);
    b = add_gnb(tacs, 1);
    c = add_gnb(tacs, 1);
    shared_delivery(&tmgi, true, 5, a);
    shared_delivery(&tmgi, true, 6, b);
    shared_delivery(&tmgi, false, 0, c);

    /* the update of the area session 5: the node of that area is sent the update with the area session ID of the request */
    json = transfer_json("00A002", "MBS_SES_UPD_REQ", ",\"areaSessionId\":5");
    stream = transfer_posted(json, true);
    ogs_free(json);
    CHECK(stream->open);
    CHECK(take_sent(a, sent) == 1 && sent[0].initiating && sent[0].procedure == NGAP_ProcedureCode_id_MulticastSessionUpdate);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "00A002") == 0);
    CHECK(sent[0].has_area_session_id && sent[0].area_session_id == 5);
    CHECK(sent[0].container_len == sizeof(consumer_container) && memcmp(sent[0].container, consumer_container, sizeof(consumer_container)) == 0);
    CHECK(take_sent(b, sent) == 0 && take_sent(c, sent) == 0);
    gnb_confirms_multicast(a, "00A002", MC_UPDATE_RESPONSE);
    CHECK(transfer_succeeded(stream, "N2_INFO_TRANSFER_INITIATED"));

    /* the update of a session that has no area: no area session ID in the message, the node of the session without area gets it */
    json = transfer_json("00A002", "MBS_SES_UPD_REQ", NULL);
    stream = transfer_posted(json, true);
    ogs_free(json);
    CHECK(take_sent(c, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_MulticastSessionUpdate && !sent[0].has_area_session_id);
    CHECK(take_sent(a, sent) == 0 && take_sent(b, sent) == 0);
    gnb_confirms_multicast(c, "00A002", MC_UPDATE_RESPONSE);
    CHECK(transfer_succeeded(stream, "N2_INFO_TRANSFER_INITIATED"));

    /* the deactivation: the MULTICAST SESSION DEACTIVATION REQUEST, answered with the 200 OK of the first node */
    json = transfer_json("00A002", "MBS_SES_DEACT_REQ", NULL);
    stream = transfer_posted(json, true);
    ogs_free(json);
    CHECK(take_sent(c, sent) == 1 && sent[0].initiating && sent[0].procedure == NGAP_ProcedureCode_id_MulticastSessionDeactivation);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "00A002") == 0);
    CHECK(sent[0].container_len == sizeof(consumer_container) && memcmp(sent[0].container, consumer_container, sizeof(consumer_container)) == 0);
    CHECK(stream->open);
    gnb_confirms_multicast(c, "00A002", MC_DEACTIVATION_RESPONSE);
    CHECK(transfer_succeeded(stream, "N2_INFO_TRANSFER_INITIATED"));
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));

    reset();
    amf_mbs_multicast_gnb_context_release(&tmgi, NULL, true, 5, a);
    amf_mbs_multicast_gnb_context_release(&tmgi, NULL, true, 6, b);
    amf_mbs_multicast_gnb_context_release(&tmgi, NULL, false, 0, c);
}

/*
 * What the AMF refuses: a request without one of the attributes that are mandatory, a binary part the request does not have,
 * a session no node of which is known.
 *
 * TS 29.518 V19.8.0 Table 6.6.3.1.4.2.2-1: "MbsN2MessageTransferReqData | M | 1 | Representation of the data related to a multicast MBS session to be sent to the NG-RAN node(s) by the AMF."
 * TS 29.518 V19.8.0 Table 6.6.6.2.2-1: "mbsSessionId | MbsSessionId | M | 1 | This IE shall be included to identify the MBS session to which the N2 information to be transferred is related. |"
 * TS 29.518 V19.8.0 Table 6.6.6.2.2-1: "n2MbsSmInfo | N2MbsSmInfo | M | 1 | This IE shall contain the N2 MBS Session Information to be transferred to the NG-RAN nodes serving the MBS session and additional information required for the processing of the message by the AMF. |"
 * TS 29.518 V19.8.0 Table 6.6.6.2.4-1: "ngapIeType | MbsNgapIeType | M | 1 | This IE shall indicate the NGAP IE type of the ngapData as specified in clause 6.6.6.4.2.2."
 * TS 29.518 V19.8.0 Table 6.6.6.2.4-1: "ngapData | RefToBinaryData | M | 1 | This IE shall contain the reference the binary data part carrying the NGAP data."
 * TS 29.518 V19.8.0 Table 6.6.3.1.4.2.2-2: “ProblemDetails | O | 0..1 | 404 Not Found | When the MBS Session ID is not found in the NF Service Producer (i.e. AMF) the "cause" attribute shall be set to: - MBS_SESSION_NOT_FOUND See table 6.6.7.3-1 for the description of these errors”
 */
static void test_307fae749dd4_524c13a45e24_65d78adba80f_abcc1abe035d_0cd6839c5f3e_a_request_without_a_mandatory_attribute_or_for_an_unknown_session_is_refused(void)
{
    const uint32_t tacs[] = { TAC_A };
    ogs_tmgi_t tmgi = multicast_tmgi("00A003");
    amf_gnb_t *a;
    sent_t sent[NUM_SENT];
    const char *const broken[] = {
        /* no mbsSessionId */
        "{\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_ACT_REQ\",\"ngapData\":{\"contentId\":\"n2\"}}}",
        /* no n2MbsSmInfo */
        "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"00A003\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}}",
        /* no ngapData */
        "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"00A003\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_ACT_REQ\"}}",
        /* no ngapIeType */
        "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"00A003\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"n2MbsSmInfo\":{\"ngapData\":{\"contentId\":\"n2\"}}}",
        /* a type that no multicast N2 message has */
        "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"00A003\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"n2MbsSmInfo\":{\"ngapIeType\":\"BC_TRA_REQ\",\"ngapData\":{\"contentId\":\"n2\"}}}",
        /* an MBS Service ID of five digits */
        "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"00a00\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_ACT_REQ\",\"ngapData\":{\"contentId\":\"n2\"}}}",
    };
    fake_stream_t *stream;
    char *json;
    size_t i;

    reset();
    a = add_gnb(tacs, 1);
    shared_delivery(&tmgi, false, 0, a);

    stream = transfer_posted(NULL, false);
    CHECK(problem(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST));
    for (i = 0; i < OGS_ARRAY_SIZE(broken); i++) {
        stream = transfer_posted(broken[i], true);
        CHECK(problem(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST));
    }
    /* the reference of ngapData has no binary part in the request */
    json = transfer_json("00A003", "MBS_SES_ACT_REQ", NULL);
    stream = transfer_posted(json, false);
    CHECK(problem(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST));
    ogs_free(json);
    /* nothing of it reached the node, nothing waits for an answer */
    CHECK(take_sent(a, sent) == 0);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));

    /* the AMF knows no node of the session 00A004: 404 with the cause MBS_SESSION_NOT_FOUND, and nothing is sent */
    json = transfer_json("00A004", "MBS_SES_ACT_REQ", NULL);
    stream = transfer_posted(json, true);
    ogs_free(json);
    CHECK(problem(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND));
    CHECK(stream->cause && strcmp(stream->cause, "MBS_SESSION_NOT_FOUND") == 0);
    CHECK(take_sent(a, sent) == 0);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));

    reset();
    amf_mbs_multicast_gnb_context_release(&tmgi, NULL, false, 0, a);
}

/*
 * The consumer and the AMF support RAN-ID-LIST: the message goes to the nodes of the list (not to those the AMF stores), the
 * response says that the feature is supported, and a failure that a node of the list reports is notified to the notification
 * URI of the request, as the POST of a Notification with the session, the area, the node and the cause the node gave, and the
 * correlation ID of the request.
 *
 * TS 29.518 V19.8.0 Table 6.6.8-1: "1 | RAN-ID-LIST | O | N2 MBS session request distribution with list of NG RAN Node IDs provided by NF Service Consumer to AMF An NF Service Consumer (e.g. MB-SMF) and an AMF that support this feature shall support: - Namf_MBSCommunication_N2MessageTransfer Request including the list of NG RAN node IDs towards which the MBS related N2 message is requested to be distributed; and - the AMF notifying an MBS related N2 procedure failure with an NG RAN node in this list, detected by the AMF or reported by the NG-RAN node. See clause 8.4.1.2 of TS 23.527 [33] and clauses 5.7.2.2 and 5.7.2.3."
 * TS 29.518 V19.8.0 Table 6.6.6.2.2-1: "supportedFeatures | SupportedFeatures | C | 0..1 | This IE shall be present if at least one optional feature defined in clause 6.6.8 is supported. |"
 * TS 29.518 V19.8.0 Table 6.6.6.2.2-1: "ranNodeIdList | array(GlobalRanNodeId) | O | 1..N | When present, this IE shall contain the list of NG RAN Node IDs towards which the MBS related N2 message is requested to be distributed. | RAN-ID-LIST"
 * TS 29.518 V19.8.0 Table 6.6.6.2.2-1: "notifyUri | Uri | O | 0..1 | When present, this IE shall contain the notification URI to be used for receiving notifications about possible failures of the MBS related N2 procedure with an NG RAN node in the ranNodeIdList. | RAN-ID-LIST"
 * TS 29.518 V19.8.0 Table 6.6.6.2.2-1: "notifyCorrelationId | string | O | 0..1 | When present, this IE shall contain the notification correlation ID to be sent within notifications. | RAN-ID-LIST"
 * TS 29.518 V19.8.0 clause 5.7.2.2: "If the AMF supports the RAN-ID-LIST feature, the AMF shall distribute the MBS related N2 message to the list of NG-RAN nodes indicated by the MB-SMF, if any, otherwise to the list of NG-RAN nodes having established shared delivery that the AMF stores locally, if any."
 * TS 29.518 V19.8.0 clause 6.6.8: "The AMF shall determine the supported features for the service operations as specified in clause 6.6 of TS 29.500 [4] and shall indicate the supported features by including the supportedFeatures attribute in content of the HTTP response for the service operation."
 * TS 29.518 V19.8.0 clause 5.7.2.3: "The AMF shall notify a failure of an MBS related N2 procedure with an NG RAN node to the NF Service Consumer (e.g. MB-SMF) by using the HTTP POST method as shown in Figure 5.7.2.3-1."
 * TS 29.518 V19.8.0 clause 5.7.2.3: "1. The AMF shall send a POST request targeting the notification URI received from the NF Service Consumer. The content of the POST request shall contain the following information:"
 * TS 29.518 V19.8.0 Table 6.6.5.1-1: "Notification | {notifyUri} | POST | Notify"
 * TS 29.518 V19.8.0 Table 6.6.5.2.3.1-2: "Notification | M | 1 | Represents the notification to be delivered"
 * TS 29.518 V19.8.0 Table 6.6.6.2.5-1: "areaSessionId | AreaSessionId | C | 0..1 | Area Session ID This IE shall be present, if present in the N2Message Transfer request."
 * TS 29.518 V19.8.0 Table 6.6.6.2.5-1: "failureList | array(RanFailure) | M | 1..N | List of MBS related N2 procedure failures"
 * TS 29.518 V19.8.0 Table 6.6.6.2.5-1: "notifyCorrelationId | string | C | 0..1 | This IE shall be present if the same IE is present in the N2Message Transfer request. When present, it shall contain the same value as received in the request."
 * TS 29.518 V19.8.0 Table 6.6.6.2.6-1: "ranId | GlobalRanNodeId | M | 1 | Indicates the identity of the NG RAN node."
 * TS 29.518 V19.8.0 Table 6.6.6.2.6-1: "ranFailureCause | NgApCause | C | 0..1 | When present, this IE shall contain the NGAP failure cause received from the NG-RAN. (NOTE)"
 * TS 29.518 V19.8.0 Table 6.6.6.2.6-1: "NOTE: Either the ranFailureCause IE or the ranFailureIndication IE shall be present."
 * TS 29.571 V19.8.0 Table 5.4.4.12-1: "group | Uinteger | M | 1 | This IE shall indicate the group of the NGAP cause. The value of this IE shall equal to the ASN.1 value of the specified NGAP cause group. NGAP supports following cause groups defined as separate enumerations, as specified in clause 9.4.5 of TS 38.413 [11], with following values: 0 – radioNetwork 1 – transport 2 – nas 3 – protocol 4 – misc"
 */
static void test_f3a838c0cc0c_bf5893da4238_1fcf7575d802_fe94fbfb96b2_544b7390d61d_2a9323d27f67_f10210f3c524_94d32f8129a8_c6b6d6673121_c12040827a2c_62d86edfebf6_0d854ac0fdf1_d93cdc5e3cc4_ccd60ac3795a_73f9d951904c_3fd69cf55b18_d1b3e714c74f_6deb8b25df09_032440246b42_a_node_of_the_list_that_fails_is_notified_to_the_notify_uri_with_its_cause(void)
{
    const uint32_t tacs[] = { TAC_A };
    ogs_tmgi_t tmgi = multicast_tmgi("00A005");
    amf_gnb_t *a, *b, *c;
    char *ran_a, *ran_c, *extra, *json;
    sent_t sent[NUM_SENT];
    fake_stream_t *stream;
    cJSON *body, *failure, *list, *cause;

    reset();
    a = add_gnb(tacs, 1);
    b = add_gnb(tacs, 1);
    c = add_gnb(tacs, 1);
    ran_a = ran_id_json(a);
    ran_c = ran_id_json(c);
    /* the AMF stores b for the area 5 of the session; the list of the request names a and c */
    shared_delivery(&tmgi, true, 5, b);
    extra = ogs_msprintf(",\"areaSessionId\":5,\"supportedFeatures\":\"1\",\"ranNodeIdList\":[%s,%s],"
            "\"notifyUri\":\"http://127.0.0.9:7777/n2-notify\",\"notifyCorrelationId\":\"corr-7\"", ran_a, ran_c);
    json = transfer_json("00A005", "MBS_SES_UPD_REQ", extra);
    stream = transfer_posted(json, true);
    ogs_free(json);
    ogs_free(extra);
    ogs_free(ran_a);
    ogs_free(ran_c);

    CHECK(stream->open);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_MulticastSessionUpdate);
    CHECK(take_sent(c, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_MulticastSessionUpdate);
    CHECK(sent[0].has_area_session_id && sent[0].area_session_id == 5);
    CHECK(take_sent(b, sent) == 0);

    /* c reports a failure: the Notification goes to the notify URI by POST, the 200 OK of the request waits for a success */
    gnb_answers_multicast(c, "00A005", MC_UPDATE_FAILURE, NGAP_Cause_PR_transport, NGAP_CauseTransport_transport_resource_unavailable);
    CHECK(stream->open);
    CHECK(num_notified == 1 && notified_method[0] && strcmp(notified_method[0], "POST") == 0);
    CHECK(notified_uri[0] && strcmp(notified_uri[0], "http://127.0.0.9:7777/n2-notify") == 0);
    body = notified_json(0);
    CHECK(body && json_fits(body, notification_required, notification_members));
    CHECK(body && is_session(body, "00A005"));
    CHECK(body && cJSON_IsNumber(member(body, "areaSessionId")) && member(body, "areaSessionId")->valueint == 5);
    CHECK(body && is_string(body, "notifyCorrelationId", "corr-7"));
    list = body ? (cJSON *)member(body, "failureList") : NULL;
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
    failure = list ? cJSON_GetArrayItem(list, 0) : NULL;
    /* the RanFailure is of the node c and holds the cause the node gave and no indication of the AMF */
    CHECK(failure && json_fits(failure, ran_failure_required, ran_failure_members));
    CHECK(failure && ran_id_is(member(failure, "ranId"), c));
    cause = failure ? (cJSON *)member(failure, "ranFailureCause") : NULL;
    CHECK(cause && json_fits(cause, ng_ap_cause_required, ng_ap_cause_required));
    CHECK(cause && cJSON_IsNumber(member(cause, "group")) && member(cause, "group")->valueint == 1);
    CHECK(cause && cJSON_IsNumber(member(cause, "value")) &&
            member(cause, "value")->valueint == NGAP_CauseTransport_transport_resource_unavailable);
    /* one of the two, as the note has it: the cause of the node is there, so the indication of the AMF is not */
    CHECK(failure && (member(failure, "ranFailureCause") != NULL) != (member(failure, "ranFailureIndication") != NULL));
    CHECK(failure && !member(failure, "ranFailureIndication"));
    cJSON_Delete(body);

    /* a succeeds: the 200 OK carries the result and the features of both sides, 1 for RAN-ID-LIST */
    gnb_confirms_multicast(a, "00A005", MC_UPDATE_RESPONSE);
    CHECK(transfer_succeeded(stream, "N2_INFO_TRANSFER_INITIATED"));
    body = stream_json(stream);
    CHECK(body && is_string(body, "supportedFeatures", "1"));
    cJSON_Delete(body);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_pending_list));
    /* an answer of a that is a success is not notified */
    CHECK(num_notified == 1);

    reset();
    amf_mbs_multicast_gnb_context_release(&tmgi, NULL, true, 5, b);
}

/* A UE that the AMF has registered, in the TAC \p tac, CM-CONNECTED, or CM-IDLE if \p idle (its NG connection released) */
static amf_ue_t *registered_ue(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, const char *supi, uint32_t tac, bool idle,
        ran_ue_t **ran_ue_out)
{
    ran_ue_t *ran_ue = ran_ue_add(gnb, ran_ue_ngap_id);
    amf_ue_t *amf_ue;

    ogs_assert(ran_ue);
    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    amf_ue_set_supi(amf_ue, (char *)supi);
    ogs_plmn_id_build(&amf_ue->nr_tai.plmn_id, 999, 70, 2);
    amf_ue->nr_tai.tac.v = tac;
    if (idle)
        amf_ue_deassociate_ran_ue(amf_ue, ran_ue);
    *ran_ue_out = ran_ue;
    return amf_ue;
}

static void unregister_ue(amf_ue_t *amf_ue, ran_ue_t *ran_ue)
{
    amf_ue_remove(amf_ue);
    ran_ue_remove(ran_ue);
}

static fake_stream_t *reachability_posted(const char *json)
{
    return consumer_sends_at("/namf-mt/v1", OGS_SBI_HTTP_METHOD_POST, "/ue-contexts/enable-group-reachability", json, false);
}

/*
 * The MB-SMF asks the AMF to make the UEs of a multicast session reachable: the AMF answers with the UEs that are in
 * CM-CONNECTED state, and pages those in CM-IDLE state with a MULTICAST GROUP PAGING message that names the session, to the
 * NG-RAN nodes of the area where the UEs are.
 *
 * TS 29.518 V19.8.0 Table 6.3.3.4.4.2.2-1: "EnableGroupReachabilityReqData | M | 1 | Contain the list of UEs involved in the MBS Session identified by the related TMGI."
 * TS 29.518 V19.8.0 Table 6.3.6.2.7-1: "ueInfoList | array(UeInfo) | M | 1..N | This IE shall indicate the list of UEs requested to be made reachable for the MBS Session and may indicate the PDU Session Id of the associated PDU Session for the UE(s)."
 * TS 29.518 V19.8.0 Table 6.3.6.2.7-1: "tmgi | Tmgi | M | 1 | This IE shall Indicate the TMGI of the MBS session."
 * TS 29.518 V19.8.0 Table 6.3.6.2.9-1: "ueList | array(Supi) | M | 1..N | This IE shall indicate the list of UEs requested to be made reachable for the MBS Session. (NOTE)"
 * TS 29.518 V19.8.0 clause 5.4.2.4.1: “If at least one UE in the list of UEs included in EnableGroupReachabilityReqData is in CM-CONNECTED state, the AMF shall respond using "200 OK" status code, with the content containing the list of UEs in CM-CONNECTED state in "EnableGroupReachabilityRspData" object; or”
 * TS 29.518 V19.8.0 clause 5.4.2.4.1: “If all the UEs in the list of UEs included in EnableGroupReachabilityReqData are in CM-IDLE state, the AMF shall respond with "200 OK" status code.”
 * TS 29.518 V19.8.0 clause 5.4.2.4.1: "The AMF shall page UEs in CM-IDLE state as specified in clause 7.2.5.2 of TS 23.247 [55]."
 * TS 38.413 V19.4.0 clause 8.5.2.1: "The purpose of the Multicast Group Paging procedure is to enable the AMF to notify CM-IDLE UEs which have joined a multicast MBS session about its activation. The procedure uses non-UE associated signalling."
 * TS 38.413 V19.4.0 clause 8.5.2.2: "The AMF initiates the Multicast Group Paging procedure by sending the MULTICAST GROUP PAGING message to the NG-RAN node."
 * TS 38.413 V19.4.0 clause 8.5.2.2: "At the reception of the MULTICAST GROUP PAGING message, the NG-RAN node shall perform multicast group paging of the MBS session identified by the MBS Session ID IE utilising information provided by the AMF."
 */
static void test_8d7d114136fc_c7c90d7c25a8_f6b6f3659b54_5dc8a5834853_8ebdaa284ae2_fca02ad2df82_the_connected_ues_are_answered_and_the_idle_ones_are_paged_in_their_area(void)
{
    const uint32_t tac_a[] = { 10 }, tac_b[] = { 11 }, tac_c[] = { 12 };
    amf_gnb_t *ga, *gb, *gc;
    ran_ue_t *ran1, *ran2;
    amf_ue_t *ue1, *ue2;
    sent_t sent[NUM_SENT];
    fake_stream_t *stream;
    cJSON *body, *list;
    const char *const tmgi = "\"tmgi\":{\"mbsServiceId\":\"00A006\",\"plmnId\":" PLMN_JSON "}";
    char *json;

    reset();
    ga = add_gnb(tac_a, 1);
    gb = add_gnb(tac_b, 1);
    gc = add_gnb(tac_c, 1);
    ue1 = registered_ue(ga, 1, "imsi-999700000000001", 10, false, &ran1);
    ue2 = registered_ue(gb, 2, "imsi-999700000000002", 11, true, &ran2);

    /* a connected UE, an idle one, and a UE the AMF does not know */
    json = ogs_msprintf("{\"ueInfoList\":[{\"ueList\":[\"imsi-999700000000001\",\"imsi-999700000000002\"]},"
            "{\"ueList\":[\"imsi-999700000000009\"]}],%s}", tmgi);
    stream = reachability_posted(json);
    ogs_free(json);
    CHECK(!stream->open && stream->status == OGS_SBI_HTTP_STATUS_OK);
    body = stream_json(stream);
    list = body ? (cJSON *)member(body, "ueConnectedList") : NULL;
    CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
    CHECK(list && cJSON_IsString(cJSON_GetArrayItem(list, 0)) &&
            strcmp(cJSON_GetArrayItem(list, 0)->valuestring, "imsi-999700000000001") == 0);
    cJSON_Delete(body);
    /* the paging is for the node that serves the TAC of the idle UE, and for the session of the request; no other node is paged */
    CHECK(take_sent(gb, sent) == 1 && sent[0].initiating && sent[0].procedure == NGAP_ProcedureCode_id_MulticastGroupPaging);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "00A006") == 0);
    CHECK(sent[0].paging_tais == 1 && sent[0].paging_tac == 11);
    CHECK(take_sent(ga, sent) == 0 && take_sent(gc, sent) == 0);

    /* every UE idle: 200 OK without UEs, and the paging of them */
    json = ogs_msprintf("{\"ueInfoList\":[{\"ueList\":[\"imsi-999700000000002\"]}],%s}", tmgi);
    stream = reachability_posted(json);
    ogs_free(json);
    CHECK(!stream->open && stream->status == OGS_SBI_HTTP_STATUS_OK);
    body = stream_json(stream);
    CHECK(!body || !member(body, "ueConnectedList"));
    cJSON_Delete(body);
    CHECK(take_sent(gb, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_MulticastGroupPaging);
    CHECK(take_sent(ga, sent) == 0 && take_sent(gc, sent) == 0);

    /* every UE connected: the 200 OK lists them, and nobody is paged */
    json = ogs_msprintf("{\"ueInfoList\":[{\"ueList\":[\"imsi-999700000000001\"]}],%s}", tmgi);
    stream = reachability_posted(json);
    ogs_free(json);
    body = stream_json(stream);
    list = body ? (cJSON *)member(body, "ueConnectedList") : NULL;
    CHECK(!stream->open && stream->status == OGS_SBI_HTTP_STATUS_OK && cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
    cJSON_Delete(body);
    CHECK(take_sent(ga, sent) == 0 && take_sent(gb, sent) == 0 && take_sent(gc, sent) == 0);

    /* ueInfoList and tmgi are mandatory, and so is the ueList of each UeInfo: a request without one is refused */
    stream = reachability_posted(NULL);
    CHECK(problem(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST));
    json = ogs_msprintf("{\"ueInfoList\":[{\"ueList\":[\"imsi-999700000000002\"]}]}");
    stream = reachability_posted(json);
    ogs_free(json);
    CHECK(problem(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST));
    json = ogs_msprintf("{%s}", tmgi);
    stream = reachability_posted(json);
    ogs_free(json);
    CHECK(problem(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST));
    json = ogs_msprintf("{\"ueInfoList\":[{\"pduSessionId\":5}],%s}", tmgi);
    stream = reachability_posted(json);
    ogs_free(json);
    CHECK(problem(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST));
    CHECK(take_sent(ga, sent) == 0 && take_sent(gb, sent) == 0 && take_sent(gc, sent) == 0);

    unregister_ue(ue1, ran1);
    unregister_ue(ue2, ran2);
    reset();
}

/* The ContextUpdate response of the MB-SMF to the AMF's request for the shared delivery of \p ctx: \p status, and with a 200 the
 * N2 MBS Session Management container of the setup response (the binary part "n2"), if \p with_container */
static void mb_smf_answers_the_distribution(amf_mbs_multicast_gnb_context_t *ctx, int status, bool with_container,
        const uint8_t *transfer, size_t transfer_len)
{
    ogs_sbi_message_t message;
    OpenAPI_nmbsmf_context_update_rsp_data_t rsp;
    OpenAPI_nmbsmf_n2_mbs_sm_info_t info;
    OpenAPI_ref_to_binary_data_t ref;
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, transfer_len);

    ogs_pkbuf_put_data(pkbuf, transfer, transfer_len);
    memset(&message, 0, sizeof(message));
    memset(&rsp, 0, sizeof(rsp));
    memset(&info, 0, sizeof(info));
    memset(&ref, 0, sizeof(ref));
    message.res_status = status;
    if (with_container) {
        ref.content_id = (char *)"n2";
        info.ngap_data = &ref;
        rsp.n2_mbs_sm_info = &info;
        message.num_of_part = 1;
        message.part[0].content_id = (char *)"n2";
        message.part[0].pkbuf = pkbuf;
    }
    if (status == OGS_SBI_HTTP_STATUS_OK)
        message.NmbsmfContextUpdateRspData = &rsp;
    amf_nmbsmf_mbs_session_handle_context_update(ctx, &message);
    ogs_pkbuf_free(pkbuf);
}

/*
 * The shared NG-U transport of a multicast session of a node: the AMF answers the DISTRIBUTION SETUP REQUEST of the node with
 * the DISTRIBUTION SETUP RESPONSE once the MB-SMF has set it up, with the MBS Area Session ID of the request and the container
 * of the MB-SMF; when it cannot be set up the node is answered with the DISTRIBUTION SETUP FAILURE and a cause. The node that
 * releases its part of it is answered with the DISTRIBUTION RELEASE RESPONSE (with the area), after its record is removed.
 *
 * TS 38.413 V19.4.0 clause 8.18.1.2: "The NG-RAN node initiates the procedure by sending a DISTRIBUTION SETUP REQUEST message to the AMF. The AMF responds with a DISTRIBUTION SETUP RESPONSE message."
 * TS 38.413 V19.4.0 clause 8.18.1.2: "For location dependent multicast sessions, the NG-RAN node shall include the MBS Area Session ID IE in the DISTRIBUTION SETUP REQUEST message, and the AMF shall provide the same value of the MBS Area Session ID IE in the DISTRIBUTION SETUP RESPONSE message."
 * TS 38.413 V19.4.0 clause 8.18.1.3: "In case the shared NG-U transport cannot be setup successfully, the AMF shall respond with the DISTRIBUTION SETUP FAILURE message to the NG-RAN node with an appropriate cause value."
 * TS 38.413 V19.4.0 clause 8.18.2.2: "Upon receipt of the DISTRIBUTION RELEASE REQUEST message, the AMF shall send the DISTRIBUTION RELEASE RESPONSE message after successfully removing the corresponding NG-U resource for the MBS session."
 * TS 38.413 V19.4.0 clause 8.18.2.2: "For location dependent multicast session, the NG-RAN node shall include the MBS Area Session ID IE in the DISTRIBUTION RELEASE REQUEST message, and the AMF shall provide the same value of the MBS Area Session ID IE in the DISTRIBUTION RELEASE RESPONSE message."
 */
static void test_ad3948f80ae7_a8027e94f3a3_c42b662810b6_the_nodes_are_answered_for_the_setup_and_the_release_of_the_shared_delivery(void)
{
    static const uint8_t transfer[] = { 0x00, 0x05, 0x06, 0x07 };
    const uint32_t tacs[] = { TAC_A };
    ogs_tmgi_t tmgi = multicast_tmgi("00A008");
    amf_gnb_t *a, *b;
    amf_mbs_multicast_gnb_context_t *ctx;
    sent_t sent[NUM_SENT];

    reset();
    a = add_gnb(tacs, 1);
    b = add_gnb(tacs, 1);

    /* the setup of the area session 7 of a succeeds: the response names the session and the area, and holds the container */
    ctx = amf_mbs_multicast_gnb_context_create(&tmgi, NULL, true, 7, a);
    CHECK(ctx != NULL && !ctx->established);
    mb_smf_answers_the_distribution(ctx, OGS_SBI_HTTP_STATUS_OK, true, transfer, sizeof(transfer));
    CHECK(ctx->established);
    CHECK(take_sent(a, sent) == 1 && sent[0].successful && sent[0].procedure == NGAP_ProcedureCode_id_DistributionSetup);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "00A008") == 0);
    CHECK(sent[0].has_area_session_id && sent[0].area_session_id == 7);
    CHECK(sent[0].container_len == sizeof(transfer) && memcmp(sent[0].container, transfer, sizeof(transfer)) == 0);

    /* the setup of b without area fails at the MB-SMF: the failure carries a cause, and no record of b stays */
    ctx = amf_mbs_multicast_gnb_context_create(&tmgi, NULL, false, 0, b);
    CHECK(ctx != NULL);
    mb_smf_answers_the_distribution(ctx, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, false, transfer, sizeof(transfer));
    CHECK(take_sent(b, sent) == 1 && sent[0].unsuccessful && sent[0].procedure == NGAP_ProcedureCode_id_DistributionSetup);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "00A008") == 0);
    CHECK(sent[0].cause_group == NGAP_Cause_PR_misc && sent[0].cause == NGAP_CauseMisc_unspecified);
    CHECK(amf_mbs_multicast_gnb_context_find(&tmgi, NULL, false, 0, b) == NULL);

    /* a 200 OK without the container cannot make the response (the transfer IE is mandatory): a failure too */
    ctx = amf_mbs_multicast_gnb_context_create(&tmgi, NULL, false, 0, b);
    mb_smf_answers_the_distribution(ctx, OGS_SBI_HTTP_STATUS_OK, false, transfer, sizeof(transfer));
    CHECK(take_sent(b, sent) == 1 && sent[0].unsuccessful && sent[0].procedure == NGAP_ProcedureCode_id_DistributionSetup);
    CHECK(amf_mbs_multicast_gnb_context_find(&tmgi, NULL, false, 0, b) == NULL);

    /* no MB-SMF to ask: the node is answered with the failure all the same */
    ctx = amf_mbs_multicast_gnb_context_create(&tmgi, NULL, false, 0, b);
    amf_mbs_multicast_gnb_context_fail_update(ctx);
    CHECK(take_sent(b, sent) == 1 && sent[0].unsuccessful && sent[0].procedure == NGAP_ProcedureCode_id_DistributionSetup);
    CHECK(sent[0].cause_group == NGAP_Cause_PR_misc);
    CHECK(amf_mbs_multicast_gnb_context_find(&tmgi, NULL, false, 0, b) == NULL);

    /* b holds the session without area too: the release of a (area 7) is not the last of its area session, nor the last of
     * the session; it is answered with the area of the request, and the record of a is gone */
    shared_delivery(&tmgi, false, 0, b);
    shared_delivery(&tmgi, true, 7, b);
    CHECK(amf_mbs_multicast_gnb_context_find(&tmgi, NULL, true, 7, a) != NULL);
    {
        ogs_ngap_message_t pdu;
        NGAP_InitiatingMessage_t *initiating;
        NGAP_DistributionReleaseRequest_t *request;
        NGAP_DistributionReleaseRequestIEs_t *ie;

        memset(&pdu, 0, sizeof(pdu));
        pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
        pdu.choice.initiatingMessage = initiating = ogs_calloc(1, sizeof(*initiating));
        initiating->procedureCode = NGAP_ProcedureCode_id_DistributionRelease;
        initiating->criticality = NGAP_Criticality_reject;
        initiating->value.present = NGAP_InitiatingMessage__value_PR_DistributionReleaseRequest;
        request = ogs_calloc(1, sizeof(*request));
        initiating->value.choice.DistributionReleaseRequest = request;
        request->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_DistributionReleaseRequest);
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(request->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_DistributionReleaseRequestIEs__value_PR_MBS_SessionID;
        ie->value.choice.MBS_SessionID = ogs_calloc(1, sizeof(NGAP_MBS_SessionID_t));
        set_session_id(ie->value.choice.MBS_SessionID, "00A008", NULL);
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(request->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_AreaSessionID;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_DistributionReleaseRequestIEs__value_PR_MBS_AreaSessionID;
        ie->value.choice.MBS_AreaSessionID = ogs_calloc(1, sizeof(NGAP_MBS_AreaSessionID_t));
        *ie->value.choice.MBS_AreaSessionID = 7;
        deliver(&pdu, a, ngap_handle_distribution_release_request);
    }
    CHECK(take_sent(a, sent) == 1 && sent[0].successful && sent[0].procedure == NGAP_ProcedureCode_id_DistributionRelease);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "00A008") == 0);
    CHECK(sent[0].has_area_session_id && sent[0].area_session_id == 7);
    CHECK(amf_mbs_multicast_gnb_context_find(&tmgi, NULL, true, 7, a) == NULL);
    CHECK(amf_mbs_multicast_gnb_context_find(&tmgi, NULL, true, 7, b) != NULL);

    reset();
    amf_mbs_multicast_gnb_context_release(&tmgi, NULL, false, 0, b);
    amf_mbs_multicast_gnb_context_release(&tmgi, NULL, true, 7, b);
}

/*
 * The digits of the MBS Service ID of a request are of either case: the session is the same session, and the nodes of it are
 * sent the message and their answers answer the request, whichever case the consumer wrote. The record that a node has made
 * of the session has the digits in upper case (the NGAP message has the number, and the AMF writes it so).
 *
 * TS 29.571 V19.8.0 Table 5.9.4.2-1: "mbsServiceId | string | M | 1 | MBS Service ID consisting of a 6-digit fixed-length hexadecimal number between 000000 and FFFFFF. Each character in the string shall take a value of"
 * TS 29.571 V19.8.0 Table 5.9.4.2-1: "Pattern: '^[A-Fa-f0-9]{6}$'"
 * TS 29.518 V19.8.0 clause 5.7.2.2: "The AMF should respond success when it receives the first successful response from the NG-RAN(s)."
 * TS 29.518 V19.8.0 clause 5.7.2.3: "The AMF shall notify a failure of an MBS related N2 procedure with an NG RAN node to the NF Service Consumer (e.g. MB-SMF) by using the HTTP POST method as shown in Figure 5.7.2.3-1."
 */
static void test_the_digits_of_the_mbs_service_id_of_a_request_are_of_either_case(void)
{
    const uint32_t tacs[] = { TAC_A };
    ogs_tmgi_t tmgi = multicast_tmgi("00A00B");
    amf_gnb_t *a, *b;
    sent_t sent[NUM_SENT];
    fake_stream_t *stream;
    char *json, *ran_b, *extra;

    reset();
    a = add_gnb(tacs, 1);
    b = add_gnb(tacs, 1);
    shared_delivery(&tmgi, false, 0, a);

    /* the nodes the AMF stores: the request names the session in lower case, and the answer of the node answers it */
    json = transfer_json("00a00b", "MBS_SES_ACT_REQ", NULL);
    stream = transfer_posted(json, true);
    ogs_free(json);
    CHECK(stream->open);
    CHECK(take_sent(a, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_MulticastSessionActivation);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "00A00B") == 0);
    gnb_confirms_multicast(a, "00A00B", MC_ACTIVATION_RESPONSE);
    CHECK(transfer_succeeded(stream, "N2_INFO_TRANSFER_INITIATED"));
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));

    /* the nodes of the list of the request, with a notification URI: the failure of the node is notified */
    ran_b = ran_id_json(b);
    extra = ogs_msprintf(",\"supportedFeatures\":\"1\",\"ranNodeIdList\":[%s],\"notifyUri\":\"http://127.0.0.9:7777/n2-notify\"", ran_b);
    json = transfer_json("00a00b", "MBS_SES_ACT_REQ", extra);
    stream = transfer_posted(json, true);
    ogs_free(json);
    ogs_free(extra);
    ogs_free(ran_b);
    CHECK(take_sent(b, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_MulticastSessionActivation);
    gnb_answers_multicast(b, "00A00B", MC_ACTIVATION_FAILURE, NGAP_Cause_PR_radioNetwork, NGAP_CauseRadioNetwork_unspecified);
    CHECK(num_notified == 1 && notified_uri[0] && strcmp(notified_uri[0], "http://127.0.0.9:7777/n2-notify") == 0);
    CHECK(!stream->open);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_pending_list));

    reset();
    amf_mbs_multicast_gnb_context_release(&tmgi, NULL, false, 0, a);
}

/*
 * - TS 29.518 V19.8.0 clause 5.6.2.5: "During a Broadcast MBS Session Release Require procedure (see clause 7.3.6 of TS 23.247 [55]), one or more NG-RANs may request the AMF to release the Broadcast MBS session. In this case, based on operator's policy, the AMF may:"
 * - TS 29.518 V19.8.0 clause 5.6.2.5: "- attempt to re-establish the MBS session after some operator configurable time in these NG-RANs by performing the Broadcast MBS session restoration by AMF procedure specified in clause 8.3.2.2 of TS 23.527 [33]."
 * Of the two ways that the operator may have the AMF treat the release that an NG-RAN node requires, the first (report it to the
 * MB-SMF with the NG_RAN_REQUIRED_RELEASE event) is that of test_39ed5d44456e_d952953b9c99_each_status_change_of_the_context_is_notified.
 * In the second the AMF reports nothing, and sets the session up again in that node, as after its restart, when the time that the
 * operator has configured has elapsed: not before it, not in a node that did not require the release, and the session is
 * set up as the context has it (a BROADCAST SESSION SETUP REQUEST for the MBS session).
 */
static void test_d952953b9c99_the_amf_sets_the_session_up_again_after_the_operator_time_in_the_node_that_required_its_release(void)
{
    const uint32_t tac_a = TAC_A;
    amf_gnb_t *a1, *a2;
    fake_stream_t *created;
    amf_mbs_context_t *ctx;
    amf_mbs_gnb_t *involved;
    sent_t sent[NUM_SENT];

    reset();
    amf_self()->mbs_reestablish = true;
    amf_self()->mbs_reestablish_after = 30;
    a1 = add_gnb(&tac_a, 1);
    a2 = add_gnb(&tac_a, 1);
    created = create_on_the_wire("000001", tac_a);
    gnb_sends_setup_response(a1, "000001", NULL);
    gnb_sends_setup_response(a2, "000001", NULL);
    CHECK(created->status == 201);
    ctx = amf_mbs_context_find_by_ref(ref_of(created));
    CHECK(ctx != NULL);
    if (!ctx) {
        amf_self()->mbs_reestablish = false;
        amf_self()->mbs_reestablish_after = 0;
        return;
    }
    take_sent(a1, sent);
    take_sent(a2, sent);
    forget_notified();

    /* the node requires the release and is released: the context stays, nobody is told of the release, the time of the operator runs */
    gnb_sends_release_required(a1, "000001", NULL);
    CHECK(take_sent(a1, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionRelease);
    gnb_sends_release_response(a1, "000001", NULL);
    CHECK(amf_mbs_context_find_by_ref(ref_of(created)) == ctx);
    CHECK(num_notified == 0);
    involved = amf_mbs_context_find_involved_gnb(ctx, a1);
    CHECK(involved != NULL);
    if (!involved) {
        amf_self()->mbs_reestablish = false;
        amf_self()->mbs_reestablish_after = 0;
        return;
    }
    CHECK(involved->reestablish_at > ogs_get_monotonic_time() + ogs_time_from_sec(20));
    CHECK(amf_mbs_context_find_involved_gnb(ctx, a2)->reestablish_at == 0);
    CHECK(take_sent(a1, sent) == 0);

    /* the time has not elapsed: the session is not set up again */
    amf_namf_handle_mbs_broadcast_reestablish_timeout(ctx->index);
    CHECK(take_sent(a1, sent) == 0 && take_sent(a2, sent) == 0);

    /* it has: the node that required the release gets the session, the other does not */
    involved->reestablish_at = 1;
    amf_namf_handle_mbs_broadcast_reestablish_timeout(ctx->index);
    CHECK(take_sent(a1, sent) == 1 && sent[0].procedure == NGAP_ProcedureCode_id_BroadcastSessionSetup);
    CHECK(sent[0].has_session_id && strcmp(sent[0].service_id, "000001") == 0);
    CHECK(take_sent(a2, sent) == 0);
    CHECK(involved->reestablish_at == 0);

    amf_self()->mbs_reestablish = false;
    amf_self()->mbs_reestablish_after = 0;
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
    test_d2ad3d471538_a_create_with_several_areas_is_notified_for_each_area_session_id();
    test_edd8bcb6e7f9_update_is_for_the_context_it_names();
    test_edd8bcb6e7f9_create_of_two_area_session_ids_replaces_the_context_of_each();
    test_edd8bcb6e7f9_update_to_an_area_session_id_of_another_context_is_refused();
    test_52b548041781_one_tmgi_in_two_snpns_makes_two_contexts();
    test_52b548041781_a_tmgi_without_nid_is_another_session_than_one_with_it();
    test_52b548041781_same_tmgi_and_nid_replaces_the_context();
    test_52b548041781_a_nid_that_is_no_nid_is_refused();
    test_52b548041781_transport_request_names_the_nid();
    test_221644ed6b04_created_response_names_the_nid_of_the_session();
    test_221644ed6b04_status_notification_names_the_nid_of_the_session();
    test_21cdfddc45d2_09eb6835ac97_5d9862630975_a_post_on_mbs_contexts_is_a_context_create();
    test_82a76cb68cb4_cb1eaccc9979_b1f7e02a7468_a_post_on_update_of_a_context_is_a_context_update();
    test_3f30b1ad807e_b1f7e02a7468_a_delete_on_a_context_is_a_context_release();
    test_ba5be0188a43_2a9bc01be1ba_93ebda509140_7c78b27ab149_35360f99612e_location_is_the_uri_of_the_context();
    test_75922fc33955_context_create_makes_the_broadcast_mbs_session_context();
    test_52782b27e489_a_context_create_without_snssai_is_refused();
    test_b7e226d27429_a_context_create_has_one_of_the_two_service_area_ies();
    test_db36ca78960f_84d9ac5495d0_ddbec12b20c2_201_has_no_operation_status_while_an_ng_ran_node_has_not_answered();
    test_fd289647f428_504999336af4_ea1dbf70bceb_c4ff2fbbd0cc_507ba391f5ac_max_response_time_of_a_context_create_is_honoured();
    test_014e70027ed8_failures_of_a_context_create_have_their_status_and_problem_details();
    test_413f58da317f_the_failures_use_no_application_error_of_their_own();
    test_b2c19b1f27d0_94f281ee9b9d_2c6ab65ec030_2212665698ad_b46c1659ec3d_ddbec12b20c2_context_create_and_its_201_are_multipart_with_an_ngap_part();
    test_ea2d8233e969_context_update_changes_the_session_in_the_ng_ran_nodes_of_the_context();
    test_83c326329a5b_58c81a10ff09_context_update_and_its_200_are_multipart_with_an_ngap_part();
    test_5c6726d50002_bd8dc7ae044d_39508bc5dc77_context_update_answers_204_when_nothing_is_to_be_returned();
    test_5be7b63e487c_1231969c09d6_e59913a5cc57_d20eb31f39da_507ba391f5ac_max_response_time_of_a_context_update_is_honoured();
    test_df856a56e1ab_59df242d7b3f_4410dea4a658_failures_of_a_context_update_have_their_status_and_problem_details();
    test_9a68ee627fe0_35143b00f6cb_3ff4b416be5d_context_release_releases_the_session_in_the_nodes_that_hold_it();
    test_50170199bfc9_context_release_answers_204_after_the_first_release_response();
    test_4774f994e101_d976f84ecafc_failures_of_a_context_release_have_their_status_and_problem_details();
    test_f251fa23b9e0_2c6ab65ec030_2212665698ad_b46c1659ec3d_context_status_notify_is_multipart_when_it_carries_a_container();
    test_02e13196869e_0588fca88203_7282cdc159a6_507ba391f5ac_2a524c2c464b_later_answers_are_notified_with_their_ran_id_and_the_completion();
    test_aa7e821f6c50_1cdfa9ba723b_cc9094e3ec9f_a_release_required_by_every_ng_ran_releases_the_context_and_says_so();
    test_an_ng_ran_asks_for_the_release_of_a_session_this_amf_has_no_context_of();
    test_the_gnb_id_finds_the_last_association_that_took_it();
    test_a_gnb_that_connects_anew_closes_its_earlier_association();
    test_a83a6b522de9_6540ac8f096b_64c1a056cc6c_600d4fc4139c_release_response_transfer_goes_to_the_mb_smf_with_the_ran_id();
    test_82ca8df72131_a_context_release_does_not_send_the_release_response_transfer_to_the_mb_smf();
    test_82ca8df72131_a_service_area_change_does_not_send_the_release_response_transfer_to_the_mb_smf();
    test_82ca8df72131_a_release_require_sends_the_release_response_transfer_only_with_unicast_transport();
    test_0d24a5fde9d4_e2bb0a0505d8_f754cea21a8f_9fa78a373e93_aa2bfa8e968a_a_node_that_is_not_reached_is_an_ng_ran_event();
    test_90d01c8ba4dc_908d19bd0acd_2df4eb563962_af840d532ae2_fc5f44f16f07_c8dbcdfaffe9_status_is_notified_by_post_to_the_notify_uri_of_the_context();
    test_5538cb358b4c_2715831355fb_be76ec5c5647_a_transport_request_is_notified_and_answered_with_the_transport_response();
    test_0c138cc5cd7a_a_transport_request_that_cannot_be_set_up_is_answered_with_the_transport_failure();
    test_154ed3b2c242_94bbc7446689_af8958dc7152_34f961a03860_de414f8e8000_1e43c3cf2b65_73a172caa6d8_d65081e4479d_636cca92654b_context_create_reads_its_request_data();
    test_2b7244ded6c4_f35ce9b55a6e_a_ran_id_list_and_no_ngap_signalling_ind_decide_where_the_update_goes();
    test_67ef32ef70d7_4e2b3077245d_435a396ec8de_the_container_of_an_update_reaches_the_nodes_that_the_change_affects();
    test_d0e30cc265a5_aa7a3ce658d3_986583788dfc_4410dea4a658_an_update_of_the_service_area_moves_the_session_between_the_nodes();
    test_39ed5d44456e_d952953b9c99_each_status_change_of_the_context_is_notified();
    test_d952953b9c99_the_amf_sets_the_session_up_again_after_the_operator_time_in_the_node_that_required_its_release();
    test_d9bf0dd093af_5879208eff0a_24b0647498b8_f07469be389a_6d481d19a5f5_the_resources_serve_the_requests_of_their_tables();
    test_5abfcc056c14_6e5702567f7c_e1d541db4402_an_update_response_names_the_ng_ran_of_its_container();
    test_c6721aa16887_64c1a056cc6c_3d165c739dd8_the_first_success_answers_the_create_and_all_failures_fail_it();
    test_0cd6839c5f3e_63a40dc21f65_65d78adba80f_abcc1abe035d_307fae749dd4_524c13a45e24_723114a64baa_7c01a09b33a0_aaf0007986b0_c08e7b1e7e82_an_activation_goes_to_the_nodes_of_the_session_and_the_first_answer_answers_it();
    test_2c70c6f962a7_3862f694a30e_436b54cfc8ee_3586c61664dd_01ac4ea740b9_cc1322bfcf04_a_deactivation_and_an_update_of_the_area_go_to_the_nodes_of_the_session_and_its_area();
    test_307fae749dd4_524c13a45e24_65d78adba80f_abcc1abe035d_0cd6839c5f3e_a_request_without_a_mandatory_attribute_or_for_an_unknown_session_is_refused();
    test_f3a838c0cc0c_bf5893da4238_1fcf7575d802_fe94fbfb96b2_544b7390d61d_2a9323d27f67_f10210f3c524_94d32f8129a8_c6b6d6673121_c12040827a2c_62d86edfebf6_0d854ac0fdf1_d93cdc5e3cc4_ccd60ac3795a_73f9d951904c_3fd69cf55b18_d1b3e714c74f_6deb8b25df09_032440246b42_a_node_of_the_list_that_fails_is_notified_to_the_notify_uri_with_its_cause();
    test_8d7d114136fc_c7c90d7c25a8_f6b6f3659b54_5dc8a5834853_8ebdaa284ae2_fca02ad2df82_the_connected_ues_are_answered_and_the_idle_ones_are_paged_in_their_area();
    test_ad3948f80ae7_a8027e94f3a3_c42b662810b6_the_nodes_are_answered_for_the_setup_and_the_release_of_the_shared_delivery();
    test_the_digits_of_the_mbs_service_id_of_a_request_are_of_either_case();

    reset();
    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbs-broadcast-handlers: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
