/*
 * Unit test of the AMF set and the broadcast MBS session contexts (src/amf/namf-mbs-set.c): the AMF that holds the context of a
 * broadcast MBS session keeps a copy of it in the other AMFs of its AMF set, and when it fails one of them becomes the AMF of the
 * session and tells the MB-SMF with a Namf_MBSBroadcast_ContextStatusNotify that has an operation event of the type AMF_CHANGE.
 *
 * Cases of board 84: 375c3750a96d (card 354, the ContextStatusNotify reports that a new AMF has taken over the control of the
 * broadcast MBS session), 7854025f054a (card 352, the amfId of the OperationEvent).
 *
 * The requests of the consumer and of the NRF reach the AMF through its state machine, as the SBI server hands them over; what
 * the AMF answers and what it sends to other NFs is caught by wrapping the SBI server's responses and the SBI client (ld
 * --wrap). The other AMFs of the AMF set are NF instances that the NRF has told the AMF of with NF status notifications.
 *
 * Self-contained (its own main): `meson test amf-mbs-set`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "event.h"
#include "amf-sm.h"
#include "namf-handler.h"
#include "namf-mbs-set.h"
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
    char dir[] = "/tmp/amf-mbs-set-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbs-set", "-c", path, NULL };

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
 * The streams of the SBI server. A stream is open from the moment a handler is given it until the response is sent on it, as a
 * stream of the SBI server is, and ogs_sbi_stream_find_by_id() finds it only then.
 */
#define NUM_STREAMS 128

typedef struct fake_stream_s {
    ogs_sbi_stream_common_t common;     /* must come first: the SBI code reads the stream as this */
    bool open;
    int status;                         /* of the response, 0 until there is one */
    char *location;
    char *detail;                       /* of the ProblemDetails of a failure */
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
    ogs_free(stream->location);
    ogs_free(stream->detail);
    stream->location = stream->detail = NULL;
}

static void stream_answered(fake_stream_t *stream, int status, const char *location, const char *detail)
{
    stream->open = false;
    stream->status = status;
    stream_free_strings(stream);
    stream->location = location ? ogs_strdup(location) : NULL;
    stream->detail = detail ? ogs_strdup(detail) : NULL;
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

    stream_answered((fake_stream_t *)stream, response->status,
            headers ? ogs_hash_get(headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING) : NULL, NULL);
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)message;
    (void)title;
    (void)cause;
    stream_answered((fake_stream_t *)stream, status, NULL, detail);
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

/*
 * What the AMF sends to other NFs, caught: the notifications to the MB-SMF (to the notification URI, an absolute URI) and the
 * requests to the other AMFs of the set (to the client of the namf-mbs-bc service of their NF instance, with the service name
 * and the path in components). Nobody listens.
 */
#define NUM_SENT 64

typedef struct sent_s {
    ogs_sbi_client_t *client;
    char *method;
    char *uri;                          /* of a notification, NULL for a request to an NF instance */
    char *service;
    char *component[4];                 /* the path below the service of a request to an NF instance */
    char *body;
} sent_t;

static sent_t sent[NUM_SENT];
static int num_sent;

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    sent_t *s;
    int i;

    (void)client_cb;
    (void)data;
    ogs_assert(num_sent < NUM_SENT);
    s = &sent[num_sent++];
    memset(s, 0, sizeof(*s));
    s->client = client;
    s->method = request->h.method ? ogs_strdup(request->h.method) : NULL;
    s->uri = request->h.uri ? ogs_strdup(request->h.uri) : NULL;
    s->service = request->h.service.name ? ogs_strdup(request->h.service.name) : NULL;
    for (i = 0; i < 4; i++)
        s->component[i] = request->h.resource.component[i] ? ogs_strdup(request->h.resource.component[i]) : NULL;
    if (request->http.content) {
        s->body = ogs_malloc(request->http.content_length + 1);
        memcpy(s->body, request->http.content, request->http.content_length);
        s->body[request->http.content_length] = '\0';
    }
    return true;
}

static void sent_clear(void)
{
    int i, j;

    for (i = 0; i < num_sent; i++) {
        ogs_free(sent[i].method);
        ogs_free(sent[i].uri);
        ogs_free(sent[i].service);
        for (j = 0; j < 4; j++)
            ogs_free(sent[i].component[j]);
        ogs_free(sent[i].body);
    }
    num_sent = 0;
}

static bool is_replica_request(const sent_t *s, ogs_sbi_client_t *client, const char *method)
{
    return s->client == client && s->method && !strcmp(s->method, method) && s->component[2] &&
        !strcmp(s->component[2], AMF_MBS_SET_RESOURCE_NAME_REPLICA);
}

/* The requests to the AMF whose namf-mbs-bc client is \p client for a copy of a context, with \p method (PUT or DELETE) */
static int sent_to(ogs_sbi_client_t *client, const char *method)
{
    int i, n = 0;

    for (i = 0; i < num_sent; i++)
        if (is_replica_request(&sent[i], client, method))
            n++;
    return n;
}

static sent_t *last_sent_to(ogs_sbi_client_t *client, const char *method)
{
    int i;

    for (i = num_sent - 1; i >= 0; i--)
        if (is_replica_request(&sent[i], client, method))
            return &sent[i];
    return NULL;
}

/* The notifications to the MB-SMF: the POSTs to an absolute URI */
static sent_t *notification(int n)
{
    int i;

    for (i = 0; i < num_sent; i++)
        if (sent[i].uri && sent[i].method && !strcmp(sent[i].method, OGS_SBI_HTTP_METHOD_POST) && n-- == 0)
            return &sent[i];
    return NULL;
}

static int num_notifications(void)
{
    int n = 0;

    while (notification(n))
        n++;
    return n;
}

/* JSON helpers */
static bool jis(const cJSON *root, const char *name, const char *value)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive((cJSON *)root, name);

    return cJSON_IsString(item) && item->valuestring && !strcmp(item->valuestring, value);
}

static cJSON *jget(const cJSON *root, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive((cJSON *)root, name);
}

static int jcount(const cJSON *root, const char *name)
{
    const cJSON *item = jget(root, name);

    return cJSON_IsArray(item) ? cJSON_GetArraySize(item) : 0;
}

/*
 * The AMFs: this one has a NF instance ID that is neither below nor above the others, so that the one that has to take a
 * context over is known. The others are the AMF below, the AMF above, and an AMF of another AMF set.
 */
#define OWN_ID "80000000-0000-4000-8000-000000000000"
#define LOW_ID "00000000-0000-4000-8000-000000000001"
#define HIGH_ID "ffffffff-0000-4000-8000-000000000002"
#define OTHER_SET_ID "11111111-0000-4000-8000-000000000003"
#define NOTIFY_URI "http://127.0.0.9:7777/notify"

static const char *own_id(void)
{
    return ogs_sbi_self()->nf_instance->id;
}

/* The N2 MBS Session Management container that the requests of consumer_sends() carry: a test sets it to tell one from another */
static uint8_t consumer_container[4] = { 0x00, 0x01, 0x02, 0x03 };

/*
 * A request of the MB-SMF or of another AMF: the method, the path below /namf-mbs-bc/v1, and the body, as multipart/related with
 * the N2 MBS Session Management container as its binary part ("n2") if \p with_n2, as JSON alone if not, none if \p json is NULL.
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
    request->h.uri = ogs_msprintf("/namf-mbs-bc/v1%s", path);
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

/* An NG-RAN node connected to the AMF that has completed NG Setup and serves the TAC (in the PLMN of the AMF) */
static amf_gnb_t *add_gnb(uint32_t tac)
{
    static uint32_t next_gnb_id = 0x100;
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));
    uint32_t gnb_id = next_gnb_id++;
    amf_gnb_t *gnb;
    char hex[8];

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
    snprintf(hex, sizeof(hex), "%06x", tac);
    gnb->supported_ta_list[0].tac = ogs_uint24_from_string_hexadecimal(hex);
    gnb->supported_ta_list[0].num_of_bplmn_list = 1;
    ogs_plmn_id_build(&gnb->supported_ta_list[0].bplmn_list[0].plmn_id, 999, 70, 2);
    return gnb;
}

/* The NGAP messages that the AMF has sent to the gNB and that it has not taken off the write queue yet (not decoded) */
static int queued(amf_gnb_t *gnb)
{
    return ogs_list_count(&gnb->sctp.write_queue);
}

static void dequeue(amf_gnb_t *gnb)
{
    ogs_pkbuf_t *pkbuf, *next;

    ogs_list_for_each_safe(&gnb->sctp.write_queue, next, pkbuf) {
        ogs_list_remove(&gnb->sctp.write_queue, pkbuf);
        ogs_pkbuf_free(pkbuf);
    }
}

/* The body of a ContextCreate: the TMGI of the MBS Service ID \p service_id, the service area of the TAC \p tac */
static char *create_json(const char *service_id, uint32_t tac)
{
    return ogs_msprintf("{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"mbsServiceArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"%06x\"}]},"
            "\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_REQ\",\"ngapData\":{\"contentId\":\"n2\"}},"
            "\"notifyUri\":\"" NOTIFY_URI "\",\"snssai\":{\"sst\":1,\"sd\":\"000001\"}}", service_id, tac);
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

static void reset(void)
{
    amf_mbs_context_t *ctx, *next;
    amf_gnb_t *gnb;
    ogs_sbi_nf_instance_t *nf_instance, *next_instance;
    int i;

    ogs_list_for_each_safe(&amf_self()->amf_mbs_context_list, next, ctx)
        amf_mbs_context_remove(ctx);
    ogs_list_for_each(&amf_self()->gnb_list, gnb) {
        dequeue(gnb);
        /* the nodes of an earlier test take no session of this one */
        gnb->state.ng_setup_success = false;
    }
    ogs_list_for_each_safe(&ogs_sbi_self()->nf_instance_list, next_instance, nf_instance) {
        if (nf_instance != ogs_sbi_self()->nf_instance && nf_instance->nf_type == OpenAPI_nf_type_AMF) {
            ogs_sbi_nf_fsm_fini(nf_instance);
            ogs_sbi_nf_instance_remove(nf_instance);
        }
    }
    sent_clear();
    for (i = 0; i < num_streams; i++) {
        streams[i].open = false;
        stream_free_strings(&streams[i]);
    }
    num_streams = 0;
    memcpy(consumer_container, "\x00\x01\x02\x03", sizeof(consumer_container));
    amf_self()->mbs_restoration = AMF_MBS_RESTORATION_NONE;
}

/*
 * The NRF's NF status notification, as the SBI server hands it over (a notification of the NRF reaches the AMF as a request that
 * the library of the SBI answers itself, which the wrapped functions of this test cannot catch): the NF instance is added or
 * removed as the library does it, and what the AMF does of the notification is called.
 */
static OpenAPI_notification_data_t *notification_data(const char *json)
{
    cJSON *root = cJSON_Parse(json);
    OpenAPI_notification_data_t *data = root ? OpenAPI_notification_data_parseFromJSON(root) : NULL;

    CHECK(data != NULL);
    if (root)
        cJSON_Delete(root);
    return data;
}

static const char *instance_id_of(const OpenAPI_notification_data_t *data)
{
    return strrchr(data->nf_instance_uri, '/') + 1;
}

/*
 * The NRF tells the AMF that the AMF \p id registered, as an AMF of the AMF set \p set and the AMF region \p region (the AMF
 * set 1 of the region 2 is the one of this AMF), which has the namf-mbs-bc service at 127.0.0.\p last_octet.
 */
static void nrf_registers(const char *id, int set, int region, int last_octet)
{
    char *json = ogs_msprintf("{\"event\":\"NF_REGISTERED\","
            "\"nfInstanceUri\":\"http://127.0.0.201:7777/nnrf-nfm/v1/nf-instances/%s\","
            "\"nfProfile\":{\"nfInstanceId\":\"%s\",\"nfType\":\"AMF\",\"nfStatus\":\"REGISTERED\","
            "\"ipv4Addresses\":[\"127.0.0.%d\"],"
            "\"amfInfo\":{\"amfSetId\":\"%03x\",\"amfRegionId\":\"%02x\","
            "\"guamiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"amfId\":\"%02x%02x%02x\"}]},"
            "\"nfServices\":[{\"serviceInstanceId\":\"1\",\"serviceName\":\"namf-mbs-bc\","
            "\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\","
            "\"nfServiceStatus\":\"REGISTERED\",\"ipEndPoints\":[{\"ipv4Address\":\"127.0.0.%d\",\"port\":7777}]}]}}",
            id, id, last_octet, set, region, region, (set >> 2) & 0xff, (set & 3) << 6, last_octet);
    OpenAPI_notification_data_t *data = notification_data(json);
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_free(json);
    if (!data)
        return;
    nf_instance = ogs_sbi_nf_instance_find((char *)instance_id_of(data));
    if (!nf_instance) {
        nf_instance = ogs_sbi_nf_instance_add();
        ogs_assert(nf_instance);
        ogs_sbi_nf_instance_set_id(nf_instance, (char *)instance_id_of(data));
        ogs_sbi_nf_fsm_init(nf_instance);
    }
    CHECK(ogs_nnrf_nfm_handle_nf_profile(nf_instance, data->nf_profile));
    ogs_sbi_client_associate(nf_instance);
    amf_mbs_set_nf_status_notified(data, true);
    OpenAPI_notification_data_free(data);
}

/* The NRF tells the AMF that the NF instance \p id is gone; whether the AMF knew the instance (the SBI answers 404 if not) */
static bool nrf_deregisters(const char *id)
{
    char *json = ogs_msprintf("{\"event\":\"NF_DEREGISTERED\","
            "\"nfInstanceUri\":\"http://127.0.0.201:7777/nnrf-nfm/v1/nf-instances/%s\"}", id);
    OpenAPI_notification_data_t *data = notification_data(json);
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_find((char *)id);
    bool known = nf_instance != NULL;

    ogs_free(json);
    if (nf_instance) {
        ogs_sbi_nf_fsm_fini(nf_instance);
        ogs_sbi_nf_instance_remove(nf_instance);
    }
    if (data) {
        amf_mbs_set_nf_status_notified(data, known);
        OpenAPI_notification_data_free(data);
    }
    return known;
}

static ogs_sbi_client_t *client_of(const char *id)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_find((char *)id);

    return nf_instance ? ogs_sbi_client_find_by_service(nf_instance, OpenAPI_service_name_namf_mbs_bc) : NULL;
}

/* The AMFs of the AMF set of this AMF, as they register: one below it, one above it */
static void peers_register(void)
{
    nrf_registers(LOW_ID, 1, 2, 21);
    nrf_registers(HIGH_ID, 1, 2, 22);
}

/* A broadcast MBS session context of this AMF, set up in the NG-RAN node \p gnb: the ContextCreate and the answer of the node */
static amf_mbs_context_t *create_context(const char *service_id, uint32_t tac, amf_gnb_t *gnb, fake_stream_t **created)
{
    fake_stream_t *stream;
    char *json = create_json(service_id, tac);
    amf_mbs_context_t *ctx;

    stream = consumer_sends(OGS_SBI_HTTP_METHOD_POST, "/mbs-contexts", json, true);
    ogs_free(json);
    ctx = ogs_list_last(&amf_self()->amf_mbs_context_list);
    CHECK(ctx != NULL);
    if (!ctx)
        return NULL;
    CHECK(stream->open);
    amf_namf_handle_mbs_broadcast_ran_response(ctx, gnb, false, true, OpenAPI_ngap_ie_type_MBS_SES_RSP, NULL);
    CHECK(stream->status == 201);
    if (created)
        *created = stream;
    return ctx;
}

/*
 * A copy of a context, as the AMF \p owner of this AMF set sends it: the body of the PUT, with the holders of the other copies
 * (the JSON text of the members of their list, \p holders).
 */
static char *copy_json(const char *owner, const char *ref, const char *holders, const char *service_id, uint32_t tac)
{
    return ogs_msprintf("{\"version\":1,\"ownerNfInstanceId\":\"%s\",\"holders\":[%s],\"mbsContextRef\":\"%s\","
            "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"snssai\":{\"sst\":1,\"sd\":\"000001\"},\"notifyUri\":\"" NOTIFY_URI "\","
            "\"mbsServiceArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"%06x\"}]},"
            "\"n2MbsSmInfo\":\"AAECAw==\"}", owner, holders, ref, service_id, tac);
}

static fake_stream_t *copy_put(const char *ref, const char *json)
{
    char *path = ogs_msprintf("/mbs-contexts/%s/replica", ref);
    fake_stream_t *stream = consumer_sends(OGS_SBI_HTTP_METHOD_PUT, path, json, false);

    ogs_free(path);
    return stream;
}

/* A copy of the context \p ref of the owner \p owner, held by the AMFs \p holders (JSON text), made in this AMF */
static amf_mbs_context_t *copy_made(const char *owner, const char *ref, const char *holders, const char *service_id)
{
    char *json = copy_json(owner, ref, holders, service_id, 1);
    fake_stream_t *stream = copy_put(ref, json);
    amf_mbs_context_t *copy = amf_mbs_context_find_by_ref(ref);

    ogs_free(json);
    CHECK(stream->status == 204);
    CHECK(copy != NULL && copy->standby);
    return copy;
}

/* The context of this AMF that the NG-RAN procedures of \p gnb read for the TMGI \p service_id, in the PLMN of this AMF */
static amf_mbs_context_t *procedures_find(const char *service_id, amf_gnb_t *gnb)
{
    ogs_tmgi_t tmgi;
    amf_mbs_context_t *ctx;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)service_id;
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    ctx = amf_mbs_context_find_for_gnb(&tmgi, NULL, gnb);
    CHECK(ctx == NULL || amf_mbs_context_find_by_tmgi(&tmgi) == ctx);
    return ctx;
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.5: “that a new AMF has taken over the control of the broadcast MBS session upon an AMF failure as specified in clause 8.3.2.4 of TS 23.527 [33]).”
 *
 * TS 23.527 V19.5.0 clause 8.3.2.4: “another AMF is selected in the same AMF set by an AMF implementation specific mechanism, and this AMF sends a Namf_MBSBroadcast_ContextStatusNotify Request message to the MB-SMF to notify this optionally containing an updated binding indication; or”
 *
 * For another AMF of the AMF set to take the session over it needs the context. The AMF that holds the context sends the AMFs of
 * its set, and only them, a copy of it, when the MB-SMF has created it; the copy is for the resource of the context with the
 * mbsContextRef of the context.
 */
static void test_375c3750a96d_the_amfs_of_the_set_get_a_copy_of_a_new_context(void)
{
    amf_gnb_t *gnb;
    amf_mbs_context_t *ctx;
    fake_stream_t *created = NULL;
    ogs_sbi_client_t *low, *high, *other;
    const char *peers[4];
    sent_t *put;
    cJSON *body;

    reset();
    gnb = add_gnb(1);
    peers_register();
    nrf_registers(OTHER_SET_ID, 5, 2, 23);
    low = client_of(LOW_ID);
    high = client_of(HIGH_ID);
    other = client_of(OTHER_SET_ID);
    CHECK(low != NULL && high != NULL && other != NULL);
    /* the AMFs of the set are those with the AMF set and the AMF region of this AMF */
    CHECK(amf_mbs_set_peers(peers, 4) == 2);
    sent_clear();

    ctx = create_context("00001a", 1, gnb, &created);
    CHECK(ctx && !ctx->standby && ctx->num_holders == 2);
    CHECK(sent_to(low, OGS_SBI_HTTP_METHOD_PUT) == 1);
    CHECK(sent_to(high, OGS_SBI_HTTP_METHOD_PUT) == 1);
    CHECK(sent_to(other, OGS_SBI_HTTP_METHOD_PUT) == 0);
    put = last_sent_to(low, OGS_SBI_HTTP_METHOD_PUT);
    CHECK(put != NULL);
    if (put && ctx) {
        CHECK(put->service && !strcmp(put->service, "namf-mbs-bc"));
        CHECK(put->component[0] && !strcmp(put->component[0], "mbs-contexts"));
        CHECK(put->component[1] && !strcmp(put->component[1], ctx->mbs_context_ref));
        CHECK(put->component[1] && !strcmp(put->component[1], ref_of(created)));
        body = cJSON_Parse(put->body);
        CHECK(body != NULL);
        if (body) {
            cJSON *session = jget(body, "mbsSessionId");

            CHECK(jis(body, "ownerNfInstanceId", own_id()));
            CHECK(jis(body, "mbsContextRef", ctx->mbs_context_ref));
            CHECK(jis(body, "notifyUri", NOTIFY_URI));
            CHECK(jis(body, "n2MbsSmInfo", "AAECAw=="));
            CHECK(session && jis(jget(session, "tmgi"), "mbsServiceId", "00001a"));
            CHECK(jget(body, "mbsServiceArea") != NULL);
            /* the holders of the copies: the two AMFs of the set */
            CHECK(jcount(body, "holders") == 2);
            cJSON_Delete(body);
        }
    }
    /* the reference is made of the start of the NF instance ID of this AMF: no other AMF of the set gives the same */
    CHECK(ctx && !strncmp(ctx->mbs_context_ref, OWN_ID, 8) && ctx->mbs_context_ref[8] == '-');
}

/*
 * TS 23.527 V19.5.0 clause 8.3.2.4: “another AMF is selected in the same AMF set by an AMF implementation specific mechanism, and this AMF sends a Namf_MBSBroadcast_ContextStatusNotify Request message to the MB-SMF to notify this optionally containing an updated binding indication; or”
 *
 * The AMF that takes the session over has the context as the MB-SMF left it: the copy follows the changes of the context, a
 * ContextUpdate (the service area, the N2 MBS SM container, the notification URI) and the end of the context.
 */
static void test_375c3750a96d_the_copies_follow_the_context(void)
{
    amf_gnb_t *gnb;
    amf_mbs_context_t *ctx;
    ogs_sbi_client_t *low;
    sent_t *put;
    cJSON *body, *tais;
    fake_stream_t *stream;
    char *path, *ref;

    reset();
    gnb = add_gnb(1);
    nrf_registers(LOW_ID, 1, 2, 21);
    low = client_of(LOW_ID);
    ctx = create_context("00001b", 1, gnb, NULL);
    CHECK(ctx != NULL);
    CHECK(sent_to(low, OGS_SBI_HTTP_METHOD_PUT) == 1);
    ref = ogs_strdup(ctx ? ctx->mbs_context_ref : "");

    /* a ContextUpdate with another service area, another container and another notification URI */
    path = ogs_msprintf("/mbs-contexts/%s/update", ref);
    memcpy(consumer_container, "\x00\x05\x06\x07", 4);
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_POST, path,
            "{\"mbsServiceArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"},"
            "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000009\"}]},"
            "\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_REQ\",\"ngapData\":{\"contentId\":\"n2\"}},"
            "\"notifyUri\":\"http://127.0.0.9:7777/notify2\"}", true);
    CHECK(stream->open);
    CHECK(sent_to(low, OGS_SBI_HTTP_METHOD_PUT) == 2);
    put = last_sent_to(low, OGS_SBI_HTTP_METHOD_PUT);
    body = put ? cJSON_Parse(put->body) : NULL;
    CHECK(body != NULL);
    if (body) {
        tais = jget(jget(body, "mbsServiceArea"), "taiList");
        CHECK(jis(body, "notifyUri", "http://127.0.0.9:7777/notify2"));
        CHECK(jis(body, "n2MbsSmInfo", "AAUGBw=="));
        CHECK(cJSON_IsArray(tais) && cJSON_GetArraySize(tais) == 2);
        cJSON_Delete(body);
    }
    amf_namf_handle_mbs_broadcast_ran_response(ctx, gnb, true, true, OpenAPI_ngap_ie_type_MBS_SES_RSP, NULL);
    CHECK(stream->status == 200 || stream->status == 204);
    ogs_free(path);

    /* a ContextUpdate that changes only the notification URI */
    path = ogs_msprintf("/mbs-contexts/%s/update", ref);
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_POST, path, "{\"notifyUri\":\"http://127.0.0.9:7777/notify3\"}", false);
    CHECK(stream->status == 204);
    CHECK(sent_to(low, OGS_SBI_HTTP_METHOD_PUT) == 3);
    put = last_sent_to(low, OGS_SBI_HTTP_METHOD_PUT);
    body = put ? cJSON_Parse(put->body) : NULL;
    CHECK(body && jis(body, "notifyUri", "http://127.0.0.9:7777/notify3"));
    if (body)
        cJSON_Delete(body);
    ogs_free(path);

    /* the context ends (the NG-RAN node has released the session): the copy ends */
    path = ogs_msprintf("/mbs-contexts/%s", ref);
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_DELETE, path, NULL, false);
    ogs_free(path);
    CHECK(stream->open);
    ctx = amf_mbs_context_find_by_ref(ref);
    CHECK(ctx != NULL);
    CHECK(sent_to(low, OGS_SBI_HTTP_METHOD_DELETE) == 0);
    amf_namf_send_mbs_broadcast_context_release_response(ctx, gnb);
    CHECK(stream->status == 204);
    CHECK(amf_mbs_context_find_by_ref(ref) == NULL);
    CHECK(sent_to(low, OGS_SBI_HTTP_METHOD_DELETE) == 1);
    put = last_sent_to(low, OGS_SBI_HTTP_METHOD_DELETE);
    CHECK(put && put->component[1] && !strcmp(put->component[1], ref));
    ogs_free(ref);
}

/*
 * TS 23.527 V19.5.0 clause 8.3.2.4: “another AMF is selected in the same AMF set by an AMF implementation specific mechanism, and this AMF sends a Namf_MBSBroadcast_ContextStatusNotify Request message to the MB-SMF to notify this optionally containing an updated binding indication; or”
 *
 * An AMF that the NRF tells this AMF of later, an AMF that is new in the AMF set or one that restarted, gets the copies of the
 * contexts that this AMF holds, and one of another AMF set does not.
 */
static void test_375c3750a96d_an_amf_that_registers_later_gets_the_contexts(void)
{
    amf_gnb_t *gnb;
    amf_mbs_context_t *first, *second;

    reset();
    gnb = add_gnb(1);
    first = create_context("00001c", 1, gnb, NULL);
    second = create_context("00001d", 1, gnb, NULL);
    CHECK(first && second && num_sent == 0);

    nrf_registers(OTHER_SET_ID, 5, 2, 23);
    CHECK(num_sent == 0);
    nrf_registers(LOW_ID, 1, 2, 21);
    CHECK(sent_to(client_of(LOW_ID), OGS_SBI_HTTP_METHOD_PUT) == 2);
    CHECK(first && first->num_holders == 1 && second && second->num_holders == 1);
}

/*
 * TS 23.527 V19.5.0 clause 8.3.2.4: “another AMF is selected in the same AMF set by an AMF implementation specific mechanism, and this AMF sends a Namf_MBSBroadcast_ContextStatusNotify Request message to the MB-SMF to notify this optionally containing an updated binding indication; or”
 *
 * The copy of a context is no context of the NG-RAN procedures of this AMF: nothing is sent to an NG-RAN node or to the MB-SMF
 * for it, the requests of the NG-RAN nodes do not find it, the NG-RAN node that sets up again is not restored the session
 * with it, and a context of this AMF for the same MBS session does not replace it. A DELETE of the copy ends it.
 */
static void test_375c3750a96d_a_copy_is_kept_apart_from_the_contexts_of_this_amf(void)
{
    amf_gnb_t *gnb, *restarted;
    amf_mbs_context_t *copy, *own;
    fake_stream_t *stream;
    char *path;

    reset();
    gnb = add_gnb(1);
    restarted = add_gnb(1);
    copy = copy_made(LOW_ID, "aaaaaaaa-1", "\"" OWN_ID "\",\"" HIGH_ID "\"", "00001e");
    CHECK(num_contexts() == 1);
    if (copy) {
        CHECK(!strcmp(copy->owner_instance_id, LOW_ID));
        CHECK(copy->num_holders == 2 && !strcmp(copy->holder_instance_id[0], OWN_ID) &&
                !strcmp(copy->holder_instance_id[1], HIGH_ID));
        CHECK(copy->s_nssai.sst == 1 && copy->s_nssai.sd.v == 1);
        CHECK(copy->mbs_service_area && copy->mbs_service_area->tai_list && !ogs_list_empty(copy->mbs_service_area->tai_list));
        CHECK(copy->n2_mbs_sm_request && copy->n2_mbs_sm_request->len == 4 &&
                !memcmp(copy->n2_mbs_sm_request->data, "\x00\x01\x02\x03", 4));
        CHECK(copy->notify_uri && !strcmp(copy->notify_uri, NOTIFY_URI) && copy->notify_client != NULL);
    }
    /* nothing goes to the NG-RAN nodes, nor to the MB-SMF, nor to the other AMFs */
    CHECK(queued(gnb) == 0 && queued(restarted) == 0);
    CHECK(num_notifications() == 0 && num_sent == 0);
    CHECK(procedures_find("00001e", gnb) == NULL);

    /* an NG-RAN node that sets up again is restored the sessions of this AMF, and the copy is not one of them */
    amf_self()->mbs_restoration = AMF_MBS_RESTORATION_BY_AMF;
    amf_namf_handle_mbs_broadcast_ng_setup(restarted);
    CHECK(queued(restarted) == 0);

    /* the context of this AMF for the same MBS session, made while the other node is not there */
    restarted->state.ng_setup_success = false;
    own = create_context("00001e", 1, gnb, NULL);
    CHECK(own != NULL && own != copy && !own->standby);
    CHECK(num_contexts() == 2);
    CHECK(procedures_find("00001e", gnb) == own);
    restarted->state.ng_setup_success = true;
    CHECK(queued(restarted) == 0);
    amf_namf_handle_mbs_broadcast_ng_setup(restarted);
    CHECK(queued(restarted) == 1);
    amf_self()->mbs_restoration = AMF_MBS_RESTORATION_NONE;

    /* the copy is still there, and the DELETE of the copy ends it, and only it */
    CHECK(amf_mbs_context_find_by_ref("aaaaaaaa-1") == copy);
    CHECK(own && strcmp(own->mbs_context_ref, "aaaaaaaa-1") != 0);
    path = ogs_msprintf("/mbs-contexts/%s/replica", "aaaaaaaa-1");
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_DELETE, path, NULL, false);
    CHECK(stream->status == 204);
    CHECK(amf_mbs_context_find_by_ref("aaaaaaaa-1") == NULL);
    CHECK(num_contexts() == 1);
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_DELETE, path, NULL, false);
    CHECK(stream->status == 404);
    ogs_free(path);
    /* the context of this AMF is not a copy, and the DELETE of a copy does not end it */
    path = ogs_msprintf("/mbs-contexts/%s/replica", own ? own->mbs_context_ref : "");
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_DELETE, path, NULL, false);
    CHECK(stream->status == 404);
    CHECK(num_contexts() == 1);
    ogs_free(path);
}

/*
 * TS 23.527 V19.5.0 clause 8.3.2.4: “another AMF is selected in the same AMF set by an AMF implementation specific mechanism, and this AMF sends a Namf_MBSBroadcast_ContextStatusNotify Request message to the MB-SMF to notify this optionally containing an updated binding indication; or”
 *
 * A copy that is not one is refused and makes no context: one that this AMF itself sent, one whose reference is not the one of
 * the path, a body that is no JSON, a version that this AMF does not know, a TMGI that is none, and one of a context that this
 * AMF holds (409 Conflict, the context stays).
 */
static void test_375c3750a96d_a_copy_that_is_not_valid_is_refused(void)
{
    amf_gnb_t *gnb;
    amf_mbs_context_t *ctx;
    char *json;

    reset();
    gnb = add_gnb(1);

    json = copy_json(OWN_ID, "aaaaaaaa-2", "", "00001f", 1);
    CHECK(copy_put("aaaaaaaa-2", json)->status == 400);
    ogs_free(json);

    json = copy_json(LOW_ID, "aaaaaaaa-3", "", "00001f", 1);
    CHECK(copy_put("aaaaaaaa-9", json)->status == 400);
    ogs_free(json);

    CHECK(copy_put("aaaaaaaa-4", "not json")->status == 400);

    json = copy_json(LOW_ID, "aaaaaaaa-5", "", "00001f", 1);
    memcpy(strstr(json, "\"version\":1") + 10, "7", 1);
    CHECK(copy_put("aaaaaaaa-5", json)->status == 400);
    ogs_free(json);

    json = copy_json(LOW_ID, "aaaaaaaa-6", "", "xyz", 1);
    CHECK(copy_put("aaaaaaaa-6", json)->status == 400);
    ogs_free(json);
    CHECK(num_contexts() == 0);

    ctx = create_context("00001f", 1, gnb, NULL);
    CHECK(ctx != NULL && num_contexts() == 1);
    json = copy_json(LOW_ID, ctx ? ctx->mbs_context_ref : "x", "", "00001f", 1);
    CHECK(copy_put(ctx ? ctx->mbs_context_ref : "x", json)->status == 409);
    ogs_free(json);
    CHECK(ctx && !ctx->standby && num_contexts() == 1);
}

/*
 * TS 23.527 V19.5.0 clause 8.3.2.4: “another AMF is selected in the same AMF set by an AMF implementation specific mechanism, and this AMF sends a Namf_MBSBroadcast_ContextStatusNotify Request message to the MB-SMF to notify this optionally containing an updated binding indication; or”
 *
 * The copy that an AMF sends again replaces the earlier copy, with the service area of a location dependent session: the Area
 * Session IDs and their areas.
 */
static void test_375c3750a96d_a_copy_replaces_the_earlier_copy(void)
{
    amf_mbs_context_t *copy;
    char *json;
    ogs_tai_t *tai;
    amf_mbs_area_item_t *item;

    reset();
    json = copy_json(LOW_ID, "aaaaaaaa-7", "", "000020", 1);
    CHECK(copy_put("aaaaaaaa-7", json)->status == 204);
    ogs_free(json);
    json = copy_json(LOW_ID, "aaaaaaaa-7", "", "000020", 7);
    CHECK(copy_put("aaaaaaaa-7", json)->status == 204);
    ogs_free(json);
    CHECK(num_contexts() == 1);
    copy = amf_mbs_context_find_by_ref("aaaaaaaa-7");
    CHECK(copy && copy->standby);
    tai = copy && copy->mbs_service_area && copy->mbs_service_area->tai_list ?
        ogs_list_first(copy->mbs_service_area->tai_list) : NULL;
    CHECK(tai && !strcmp(tai->tac, "000007"));

    json = ogs_msprintf("{\"version\":1,\"ownerNfInstanceId\":\"" LOW_ID "\",\"holders\":[],\"mbsContextRef\":\"aaaaaaaa-7\","
            "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000020\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"snssai\":{\"sst\":1},\"notifyUri\":\"" NOTIFY_URI "\","
            "\"mbsServiceAreaInfoList\":[{\"areaSessionId\":11,\"mbsServiceArea\":{\"taiList\":[{\"plmnId\":"
            "{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}},{\"areaSessionId\":12,\"mbsServiceArea\":{\"taiList\":"
            "[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000002\"}]}}]}");
    CHECK(copy_put("aaaaaaaa-7", json)->status == 204);
    ogs_free(json);
    CHECK(num_contexts() == 1);
    copy = amf_mbs_context_find_by_ref("aaaaaaaa-7");
    CHECK(copy && copy->standby && copy->location_dependent && ogs_list_count(&copy->area_items) == 2);
    item = copy ? ogs_list_first(&copy->area_items) : NULL;
    CHECK(item && item->area_session_id == 11 && copy->area_session_id == 11);
    CHECK(copy && copy->s_nssai.sd.v == OGS_S_NSSAI_NO_SD_VALUE);
}

/*
 * The notification of the AMF_CHANGE: to the notification URI of the context, with one operation event that names this AMF (and
 * no NG-RAN failure event)
 */
static void check_amf_change_notification(sent_t *n)
{
    cJSON *body, *events, *event;

    CHECK(n != NULL);
    if (!n)
        return;
    CHECK(n->uri && !strcmp(n->uri, NOTIFY_URI));
    body = cJSON_Parse(n->body);
    CHECK(body != NULL);
    if (!body)
        return;
    events = jget(body, "operationEvents");
    CHECK(cJSON_IsArray(events) && cJSON_GetArraySize(events) == 1);
    event = cJSON_GetArrayItem(events, 0);
    CHECK(event && jis(event, "opEventType", "AMF_CHANGE"));
    CHECK(event && jis(event, "amfId", own_id()));
    CHECK(event && jget(event, "ngranFailureEventList") == NULL);
    cJSON_Delete(body);
}

/*
 * TS 23.527 V19.5.0 clause 8.3.2.4: “3. Alternative A: another AMF2 in the same AMF set is selected by an AMF implementation specific mechanism.”
 *
 * TS 23.527 V19.5.0 clause 8.3.2.4: “4. The AMF2 sends Namf_MBSBroadcast_ContextStatusNotify to the MB-SMF that the AMF2 becomes the AMF controlling the Broadcast MBS Session context.”
 *
 * TS 29.518 V19.8.0 clause 6.5.6.2.8: “This IE shall be present to contain the NF Instance ID of the AMF sending the Context Status Notify Request message if the operation event type indicates an AMF change event.”
 *
 * The AMF that holds the copies fails, and the NRF says so. Of the AMFs that hold a copy, this one is the one with the lowest NF
 * instance ID: it becomes the AMF of the session, tells the MB-SMF with an operation event AMF_CHANGE that has its own NF
 * instance ID as amfId, holds the context for the NG-RAN procedures from now on, and sends the copies to the other AMFs of the
 * set, as their owner. The failure of another AMF of the set changes nothing.
 */
static void test_7854025f054a_the_selected_amf_reports_the_amf_change_when_the_owner_fails(void)
{
    amf_gnb_t *gnb;
    amf_mbs_context_t *copy;
    amf_mbs_gnb_t *involved;
    ogs_sbi_client_t *high;
    sent_t *put;
    cJSON *body;

    reset();
    gnb = add_gnb(1);
    peers_register();
    copy = copy_made(LOW_ID, "aaaaaaaa-8", "\"" OWN_ID "\",\"" HIGH_ID "\"", "000021");
    sent_clear();

    /* the owner of the copy is not the AMF that fails */
    CHECK(nrf_deregisters(HIGH_ID));
    CHECK(copy && copy->standby);
    CHECK(num_notifications() == 0);
    nrf_registers(HIGH_ID, 1, 2, 22);
    high = client_of(HIGH_ID);
    sent_clear();

    /* the owner fails */
    CHECK(nrf_deregisters(LOW_ID));
    CHECK(copy && !copy->standby && copy->owner_instance_id == NULL);
    CHECK(num_notifications() == 1);
    check_amf_change_notification(notification(0));
    /* the context is one of the NG-RAN procedures now, and the node that serves its area holds the session */
    CHECK(procedures_find("000021", gnb) == copy);
    involved = copy ? amf_mbs_context_find_involved_gnb(copy, gnb) : NULL;
    CHECK(involved != NULL && ogs_list_empty(&involved->request_list));
    CHECK(queued(gnb) == 0);
    /* and the other AMFs of the set have the copy of it, with this AMF as its owner */
    CHECK(sent_to(high, OGS_SBI_HTTP_METHOD_PUT) == 1);
    put = last_sent_to(high, OGS_SBI_HTTP_METHOD_PUT);
    body = put ? cJSON_Parse(put->body) : NULL;
    CHECK(body && jis(body, "ownerNfInstanceId", own_id()) && jis(body, "mbsContextRef", "aaaaaaaa-8"));
    if (body)
        cJSON_Delete(body);
    CHECK(copy && copy->num_holders == 1);

    /* the context ends as any: the copies end */
    amf_mbs_context_remove(copy);
    CHECK(sent_to(high, OGS_SBI_HTTP_METHOD_DELETE) == 1);
}

/*
 * TS 23.527 V19.5.0 clause 8.3.2.4: “3. Alternative A: another AMF2 in the same AMF set is selected by an AMF implementation specific mechanism.”
 *
 * The AMF that becomes the AMF of the session is one of those that hold a copy, and the same one for all of them: of the holders
 * that are not gone, the one with the lowest NF instance ID. An AMF that is not that one waits, until the AMFs below it are gone.
 * An owner that this AMF was never told of (it registered before this AMF did) is gone when the NRF says so all the same.
 */
static void test_7854025f054a_the_selection_follows_the_failures(void)
{
    amf_mbs_context_t *copy, *other;

    reset();
    add_gnb(1);
    peers_register();
    copy = copy_made(HIGH_ID, "aaaaaaaa-10", "\"" OWN_ID "\",\"" LOW_ID "\"", "000023");
    other = copy_made(OTHER_SET_ID, "aaaaaaaa-13", "\"" OWN_ID "\"", "000024");
    sent_clear();

    /* the owner of the first copy fails: the AMF below holds a copy and is the one selected; this AMF waits */
    CHECK(nrf_deregisters(HIGH_ID));
    CHECK(copy && copy->standby);
    CHECK(num_notifications() == 0);
    /* that AMF fails too: this AMF is the one that is left */
    CHECK(nrf_deregisters(LOW_ID));
    CHECK(copy && !copy->standby);
    CHECK(other && other->standby);
    CHECK(num_notifications() == 1);
    check_amf_change_notification(notification(0));
    /* the owner of the other copy was no NF instance of this AMF: the NRF answers that it is not found, and the AMF takes over */
    CHECK(!nrf_deregisters(OTHER_SET_ID));
    CHECK(other && !other->standby);
    CHECK(num_notifications() == 2);
    check_amf_change_notification(notification(1));
}

/*
 * TS 23.527 V19.5.0 clause 8.3.2.4: “3. Alternative A: another AMF2 in the same AMF set is selected by an AMF implementation specific mechanism.”
 *
 * An AMF that was gone and registers again is not taken for one that is gone: it is among the holders that can be selected.
 */
static void test_7854025f054a_an_amf_that_registers_again_is_not_gone(void)
{
    amf_mbs_context_t *copy;

    reset();
    add_gnb(1);
    nrf_registers(LOW_ID, 1, 2, 21);
    nrf_registers(HIGH_ID, 1, 2, 22);
    copy = copy_made(LOW_ID, "aaaaaaaa-14", "\"" OWN_ID "\"", "000025");
    CHECK(nrf_deregisters(LOW_ID));
    CHECK(copy && !copy->standby);
    CHECK(num_notifications() == 1);

    /* the AMF is there again, and holds a copy of a context of the AMF above: it is the one selected when that AMF fails */
    nrf_registers(LOW_ID, 1, 2, 21);
    copy = copy_made(HIGH_ID, "aaaaaaaa-15", "\"" OWN_ID "\",\"" LOW_ID "\"", "000026");
    CHECK(nrf_deregisters(HIGH_ID));
    CHECK(copy && copy->standby);
    CHECK(num_notifications() == 1);
}

/*
 * TS 23.527 V19.5.0 clause 8.3.2.4: “8. The MB-SMF sends a Namf_MBSBroadcast_ContextUpdate Request including a MBS Session ID, the corresponding MBS Service Area, a MBS Session Setup or Modification Request Transfer, and sets the "noNgapSignallingInd" to "true" to request the AMF2 to be the AMF for the Broadcast MBS Session to handle subsequent MBS session signaling and be responsible for triggering restoration procedures for NG-RAN failure with or without restart. The AMF may consider to not trigger any NGAP signalling towards NG-RANs covering the MBS service area.”
 *
 * When the MB-SMF selects the alternative AMF itself, the ContextUpdate names the mbsContextRef of the context, which the AMF
 * that holds the copy of it is given: the copy becomes the context of this AMF, with the container of the request, and the MB-SMF
 * is told nothing (it chose this AMF) and no NG-RAN node is sent anything. A ContextRelease of a copy is that of a context.
 */
static void test_7854025f054a_the_mb_smf_that_selects_this_amf_makes_it_the_amf_of_the_session(void)
{
    amf_gnb_t *gnb;
    amf_mbs_context_t *copy;
    fake_stream_t *stream;
    char *path;

    reset();
    gnb = add_gnb(1);
    copy = copy_made(LOW_ID, "aaaaaaaa-11", "\"" OWN_ID "\"", "000024");

    path = ogs_msprintf("/mbs-contexts/%s/update", "aaaaaaaa-11");
    memcpy(consumer_container, "\x00\x09\x09\x09", 4);
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_POST, path,
            "{\"mbsServiceArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]},"
            "\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_REQ\",\"ngapData\":{\"contentId\":\"n2\"}},"
            "\"noNgapSignallingInd\":true}", true);
    ogs_free(path);
    CHECK(stream->status == 204);
    CHECK(copy && !copy->standby && copy->owner_instance_id == NULL);
    CHECK(num_notifications() == 0);
    CHECK(queued(gnb) == 0);
    CHECK(copy && copy->n2_mbs_sm_request && copy->n2_mbs_sm_request->len == 4 &&
            !memcmp(copy->n2_mbs_sm_request->data, "\x00\x09\x09\x09", 4));
    CHECK(procedures_find("000024", gnb) == copy);

    /* the ContextRelease of a copy: the context is released in the nodes that serve its area, and ends */
    copy = copy_made(LOW_ID, "aaaaaaaa-12", "\"" OWN_ID "\"", "000025");
    path = ogs_msprintf("/mbs-contexts/%s", "aaaaaaaa-12");
    stream = consumer_sends(OGS_SBI_HTTP_METHOD_DELETE, path, NULL, false);
    ogs_free(path);
    CHECK(copy && !copy->standby);
    CHECK(stream->open);
    CHECK(queued(gnb) == 1);
    amf_namf_send_mbs_broadcast_context_release_response(copy, gnb);
    CHECK(stream->status == 204);
    CHECK(amf_mbs_context_find_by_ref("aaaaaaaa-12") == NULL);
    CHECK(num_notifications() == 0);
}

/*
 * TS 23.527 V19.5.0 clause 8.3.2.4: “4. The AMF2 sends Namf_MBSBroadcast_ContextStatusNotify to the MB-SMF that the AMF2 becomes the AMF controlling the Broadcast MBS Session context.”
 *
 * What the AMF that takes the session over holds is what the AMF that held it had: the context of one AMF, sent as a copy and
 * sent again by the AMF that took it over, is the same in everything but its owner and holders.
 */
static void test_375c3750a96d_the_context_is_the_same_after_the_copy_and_the_takeover(void)
{
    amf_gnb_t *gnb;
    amf_mbs_context_t *ctx, *copy;
    ogs_sbi_client_t *high;
    char *first, *second, *ref, *swapped;
    char *at;
    sent_t *put;
    cJSON *a, *b;

    reset();
    gnb = add_gnb(1);
    nrf_registers(HIGH_ID, 1, 2, 22);
    high = client_of(HIGH_ID);
    ctx = create_context("000026", 1, gnb, NULL);
    CHECK(ctx != NULL);
    put = last_sent_to(high, OGS_SBI_HTTP_METHOD_PUT);
    CHECK(put != NULL);
    first = ogs_strdup(put ? put->body : "{}");
    ref = ogs_strdup(ctx ? ctx->mbs_context_ref : "x");

    /* the AMF that holds the context is another one, whose copy this AMF is sent, and then it fails */
    amf_mbs_context_remove(ctx);
    sent_clear();
    swapped = ogs_strdup(first);
    at = strstr(swapped, OWN_ID);
    CHECK(at != NULL);
    if (at)
        memcpy(at, LOW_ID, strlen(LOW_ID));
    CHECK(copy_put(ref, swapped)->status == 204);
    ogs_free(swapped);
    copy = amf_mbs_context_find_by_ref(ref);
    CHECK(copy && copy->standby);
    sent_clear();

    amf_mbs_context_take_over(copy, true);
    CHECK(copy && !copy->standby);
    CHECK(num_notifications() == 1);
    put = last_sent_to(high, OGS_SBI_HTTP_METHOD_PUT);
    CHECK(put != NULL);
    second = ogs_strdup(put ? put->body : "{}");
    a = cJSON_Parse(first);
    b = cJSON_Parse(second);
    CHECK(a && b);
    if (a && b) {
        cJSON_DeleteItemFromObject(a, "ownerNfInstanceId");
        cJSON_DeleteItemFromObject(b, "ownerNfInstanceId");
        cJSON_DeleteItemFromObject(a, "holders");
        cJSON_DeleteItemFromObject(b, "holders");
        CHECK(cJSON_Compare(a, b, true));
    }
    if (a)
        cJSON_Delete(a);
    if (b)
        cJSON_Delete(b);
    ogs_free(first);
    ogs_free(second);
    ogs_free(ref);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    /* the NF instance IDs of the AMFs are compared: this AMF has one that is neither the lowest nor the highest */
    ogs_free(ogs_sbi_self()->nf_instance->id);
    ogs_sbi_self()->nf_instance->id = ogs_strdup(OWN_ID);

    test_375c3750a96d_the_amfs_of_the_set_get_a_copy_of_a_new_context();
    test_375c3750a96d_the_copies_follow_the_context();
    test_375c3750a96d_an_amf_that_registers_later_gets_the_contexts();
    test_375c3750a96d_a_copy_is_kept_apart_from_the_contexts_of_this_amf();
    test_375c3750a96d_a_copy_that_is_not_valid_is_refused();
    test_375c3750a96d_a_copy_replaces_the_earlier_copy();
    test_7854025f054a_the_selected_amf_reports_the_amf_change_when_the_owner_fails();
    test_7854025f054a_the_selection_follows_the_failures();
    test_7854025f054a_an_amf_that_registers_again_is_not_gone();
    test_7854025f054a_the_mb_smf_that_selects_this_amf_makes_it_the_amf_of_the_session();
    test_375c3750a96d_the_context_is_the_same_after_the_copy_and_the_takeover();

    reset();
    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbs-set: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
