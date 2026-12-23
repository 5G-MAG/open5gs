/*
 * Unit test of the Broadcast MBS session context of the AMF, through the handlers that serve it: the requests of the
 * consumer (Namf_MBSBroadcast_ContextCreate, ContextUpdate, ContextRelease, src/amf/namf-handler.c) and the NGAP messages
 * of the NG-RAN nodes (src/amf/ngap-handler.c).
 *
 * The consumer's streams are stand-ins (the handlers are given them, and what they answer is caught by wrapping the
 * sending of responses, ld --wrap); the NGAP messages the AMF sends are read from the write queue of the gNB they go to,
 * and those of the gNBs are encoded and decoded as on the wire before they reach the handler.
 *
 * Self-contained (its own main): `meson test amf-mbs-broadcast-handlers`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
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
    char *location;
    char *title;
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

static void stream_answered(fake_stream_t *stream, int status, const char *content, const char *location,
        const char *title)
{
    stream->open = false;
    stream->status = status;
    ogs_free(stream->content);
    ogs_free(stream->location);
    ogs_free(stream->title);
    stream->content = content ? ogs_strdup(content) : NULL;
    stream->location = location ? ogs_strdup(location) : NULL;
    stream->title = title ? ogs_strdup(title) : NULL;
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
    stream_answered((fake_stream_t *)stream, response->status, response->http.content,
            response->http.headers ? ogs_hash_get(response->http.headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING) : NULL,
            NULL);
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)message;
    (void)detail;
    (void)cause;
    stream_answered((fake_stream_t *)stream, status, NULL, NULL, title);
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
            ogs_ngap_free(&pdu);
        }
        ogs_pkbuf_free(pkbuf);
        count++;
    }
    return count > NUM_SENT ? NUM_SENT : count;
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
    for (i = 0; i < num_streams; i++)
        streams[i].open = false;
}

/* The TAC of the MBS service area of the tests */
#define TAC_A 1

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

int main(void)
{
    int i;

    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_context_create_keeps_no_expiration_time_for_a_tmgi_that_has_none();

    reset();
    for (i = 0; i < NUM_STREAMS; i++) {
        ogs_free(streams[i].content);
        ogs_free(streams[i].location);
        ogs_free(streams[i].title);
    }
    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbs-broadcast-handlers: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
