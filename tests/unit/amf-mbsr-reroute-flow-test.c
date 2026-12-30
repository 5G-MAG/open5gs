/*
 * Unit tests of the Registration with AMF re-allocation that an MBSR (a mobile IAB-MT) can go through: the decision of the
 * Initial AMF (it asks the NSSF, and the NSSF names another AMF Set), the notification of the target AMF (Namf_Communication
 * N1MessageNotify with the Registration Request and the RegistrationContextContainer), what the target AMF does with it, and the
 * default notification subscription of the target AMF at the NRF.
 *
 * Case of board 84 (card 526): 690f7f6aa07d (shall), TS 29.518 clause 6.1.6.2.20, attribute mbsrNodeInd: the container of the
 * notification is only used when the notification is sent, and the target AMF is the one that makes use of the indication.
 * The NSSF, the NRF and the target AMF are played by the test: what the AMF sends is caught by wrapping the sending (ld --wrap)
 * and parsed back, the answers are handed to the code that handles them.
 *
 * Self-contained (its own main): `meson test amf-mbsr-reroute-flow`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "event.h"
#include "gmm-handler.h"
#include "namf-reroute.h"
#include "nudm-handler.h"
#include "sbi-path.h"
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

#define AMF_NAME "open5gs-amf-test"

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
    "amf:\n"
    "  reroute:\n"
    "    accept: true\n"
    "    nssf: true\n"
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
    "  amf_name: " AMF_NAME "\n"
    "  time:\n"
    "    t3512:\n"
    "      value: 540\n";

static int amf_context_setup(void)
{
    const char *tmp = getenv("TMPDIR");
    char dir[256];
    char path[300];
    FILE *fp;
    const char *argv[] = { "amf-mbsr-reroute-flow", "-c", path, NULL };

    snprintf(dir, sizeof(dir), "%s/amf-mbsr-reroute-flow-XXXXXX", tmp ? tmp : "/tmp");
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
 * The SBI of the test: the streams of the target AMF (an answer of the handler is caught by wrapping the sending of the
 * response), what the AMF sends to a client (the N1MessageNotify), what it asks of the NRF and of the NSSF.
 */
#define NUM_STREAMS 16

typedef struct fake_stream_s {
    ogs_sbi_stream_common_t common;     /* must come first: the SBI code reads the stream as this */
    bool open;
    int status;                         /* of the response, 0 until there is one */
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

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_send_response(ogs_sbi_stream_t *stream, int status);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data);
bool __wrap_ogs_sbi_send_request_to_nrf(OpenAPI_service_name_e nrf_service_name,
        ogs_sbi_discovery_option_t *discovery_option, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request,
        void *data);
int __wrap_ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    fake_stream_t *fake = (fake_stream_t *)stream;

    fake->open = false;
    fake->status = response->status;
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_send_response(ogs_sbi_stream_t *stream, int status)
{
    fake_stream_t *fake = (fake_stream_t *)stream;

    fake->open = false;
    fake->status = status;
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    fake_stream_t *fake = (fake_stream_t *)stream;

    (void)message; (void)title; (void)detail; (void)cause;
    fake->open = false;
    fake->status = status;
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
 * A request that the AMF sent, kept as a request of its own (the sender frees the request it sent) and parsed as the server
 * that receives it parses it.
 */
typedef struct captured_s {
    int count;
    ogs_sbi_request_t *request;
    ogs_sbi_message_t message;
    bool parsed;
    ogs_sbi_client_cb_f cb;
    void *data;
    int state;                          /* of the transaction, for what goes through ogs_sbi_discover_and_send() */
    OpenAPI_service_name_e service_name;
} captured_t;

static captured_t to_client, to_nrf, to_nf;

static void captured_clear(captured_t *captured)
{
    if (captured->parsed)
        ogs_sbi_message_free(&captured->message);
    if (captured->request)
        ogs_sbi_request_free(captured->request);
    memset(captured, 0, sizeof(*captured));
}

static void capture(captured_t *captured, ogs_sbi_request_t *request)
{
    ogs_sbi_request_t *copy = NULL;
    ogs_hash_index_t *hi;

    captured_clear(captured);
    copy = ogs_sbi_request_new();
    ogs_assert(copy);
    copy->h.method = ogs_strdup(request->h.method);
    if (request->h.uri)
        copy->h.uri = ogs_strdup(request->h.uri);
    else    /* a request that goes by the service and the resource: the path the SBI client builds from them */
        copy->h.uri = ogs_msprintf("/%s/%s/%s%s%s", request->h.service.name, request->h.api.version,
                request->h.resource.component[0], request->h.resource.component[1] ? "/" : "",
                request->h.resource.component[1] ? request->h.resource.component[1] : "");
    for (hi = ogs_hash_first(request->http.headers); hi; hi = ogs_hash_next(hi))
        ogs_sbi_header_set(copy->http.headers, ogs_hash_this_key(hi), ogs_hash_this_val(hi));
    for (hi = ogs_hash_first(request->http.params); hi; hi = ogs_hash_next(hi))
        ogs_sbi_header_set(copy->http.params, ogs_hash_this_key(hi), ogs_hash_this_val(hi));
    if (request->http.content) {
        copy->http.content = ogs_malloc(request->http.content_length + 1);
        memcpy(copy->http.content, request->http.content, request->http.content_length);
        copy->http.content[request->http.content_length] = '\0';
        copy->http.content_length = request->http.content_length;
    }
    captured->request = copy;
    captured->parsed = (ogs_sbi_parse_request(&captured->message, copy) == OGS_OK);
    CHECK(captured->parsed);
}

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    (void)client;
    capture(&to_client, request);
    to_client.count++;
    to_client.cb = client_cb;
    to_client.data = data;
    return true;
}

bool __wrap_ogs_sbi_send_request_to_nrf(OpenAPI_service_name_e nrf_service_name,
        ogs_sbi_discovery_option_t *discovery_option, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request,
        void *data)
{
    (void)nrf_service_name; (void)discovery_option;
    capture(&to_nrf, request);
    to_nrf.count++;
    to_nrf.cb = client_cb;
    to_nrf.data = data;
    return true;
}

/* The discovery of an NF and the sending to it: the request of the transaction is what is caught */
int __wrap_ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact)
{
    capture(&to_nf, xact->request);
    to_nf.count++;
    to_nf.state = xact->state;
    to_nf.service_name = xact->service_name;
    ogs_sbi_xact_remove(xact);
    return OGS_OK;
}

static void forget_the_wrapped_calls(void)
{
    captured_clear(&to_client);
    captured_clear(&to_nrf);
    captured_clear(&to_nf);
}

/* The callbacks that the AMF has given to the wrapped calls (a missing one is a failed check, not a crash) */
static int call_client_cb(int status, ogs_sbi_response_t *r)
{
    if (!to_client.cb) {
        if (r)
            ogs_sbi_response_free(r);
        return -999;
    }
    return to_client.cb(status, r, to_client.data);
}

static int call_nrf_cb(int status, ogs_sbi_response_t *r)
{
    if (!to_nrf.cb) {
        if (r)
            ogs_sbi_response_free(r);
        return -999;
    }
    return to_nrf.cb(status, r, to_nrf.data);
}

/* An NG-RAN node connected to the AMF, with its own association, which serves the S-NSSAI of the SST 1 in the TA 1 */
static amf_gnb_t *add_gnb(uint32_t gnb_id, uint16_t port)
{
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));
    amf_gnb_t *gnb;

    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(port);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 4;
    ogs_plmn_id_build(&gnb->plmn_id, 999, 70, 2);
    CHECK(amf_gnb_set_gnb_id(gnb, gnb_id, 22) == OGS_OK);
    /* the gNB ID bit string of the NG SETUP REQUEST: its 22 bits start at the first bit of the first byte */
    gnb->gnb_id_buf[0] = (gnb_id << 10) >> 24;
    gnb->gnb_id_buf[1] = (gnb_id << 10) >> 16;
    gnb->gnb_id_buf[2] = (gnb_id << 10) >> 8;
    gnb->gnb_id_buf[3] = (gnb_id << 10);
    gnb->gnb_id_bit_length = 22;

    gnb->num_of_supported_ta_list = 1;
    gnb->supported_ta_list[0].tac.v = 1;
    gnb->supported_ta_list[0].num_of_bplmn_list = 1;
    ogs_plmn_id_build(&gnb->supported_ta_list[0].bplmn_list[0].plmn_id, 999, 70, 2);
    gnb->supported_ta_list[0].bplmn_list[0].num_of_s_nssai = 1;
    gnb->supported_ta_list[0].bplmn_list[0].s_nssai[0].sst = 1;
    gnb->supported_ta_list[0].bplmn_list[0].s_nssai[0].sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    return gnb;
}

static void drain(amf_gnb_t *gnb)
{
    ogs_pkbuf_t *pkbuf;

    while ((pkbuf = ogs_list_first(&gnb->sctp.write_queue)) != NULL) {
        ogs_list_remove(&gnb->sctp.write_queue, pkbuf);
        ogs_pkbuf_free(pkbuf);
    }
}

/*
 * A UE of an NG-RAN node that is (or is not) an MBSR: the registration request of its Initial UE Message has been handled (and,
 * as the AMF is configured to ask the NSSF, kept), the subscription has two S-NSSAIs (the SST 1 is the default one) and the UE
 * requests both.
 */
static amf_ue_t *registering_ue(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, bool mobile_iab_node, const char *supi)
{
    ran_ue_t *ran_ue = ran_ue_add(gnb, ran_ue_ngap_id);
    amf_ue_t *amf_ue;
    ogs_nas_5gs_registration_request_t request;
    ogs_nas_security_header_type_t h;
    ogs_nas_5gs_mobile_identity_guti_t guti;
    ogs_nas_5gmm_cause_t cause;

    ogs_assert(ran_ue);
    ran_ue->mobile_iab_node = mobile_iab_node;
    ran_ue->ue_context_requested = true;
    ogs_plmn_id_build(&ran_ue->saved.nr_tai.plmn_id, 999, 70, 2);
    ran_ue->saved.nr_tai.tac.v = 1;
    ogs_plmn_id_build(&ran_ue->saved.nr_cgi.plmn_id, 999, 70, 2);
    ran_ue->saved.nr_cgi.cell_id = 0x1234;

    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);

    memset(&request, 0, sizeof(request));
    memset(&h, 0, sizeof(h));
    memset(&guti, 0, sizeof(guti));
    guti.h.type = OGS_NAS_5GS_MOBILE_IDENTITY_GUTI;
    request.registration_type.value = OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL;
    request.registration_type.ksi = OGS_NAS_KSI_NO_KEY_IS_AVAILABLE;
    request.mobile_identity.length = sizeof(guti);
    request.mobile_identity.buffer = &guti;
    request.presencemask |= OGS_NAS_5GS_REGISTRATION_REQUEST_UE_SECURITY_CAPABILITY_PRESENT;
    request.ue_security_capability.length = 2;
    request.ue_security_capability.nr_ea = 0xe0;
    request.ue_security_capability.nr_ia = 0x60;
    cause = gmm_handle_registration_request(amf_ue, h, NGAP_ProcedureCode_id_InitialUEMessage, &request);
    CHECK(cause == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    /* the registration update is the step that follows the authentication and the security mode control */
    memcpy(&amf_ue->nr_tai, &ran_ue->saved.nr_tai, sizeof(amf_ue->nr_tai));
    cause = gmm_handle_registration_update(ran_ue, amf_ue, &request);
    CHECK(cause == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);

    amf_ue_set_supi(amf_ue, (char *)supi);
    /* the MBSR is authorized by the subscription: the Registration is not refused for that */
    amf_ue->mbsr.allowed = mobile_iab_node;
    amf_ue->nas.message_type = OGS_NAS_5GS_REGISTRATION_REQUEST;
    amf_ue->num_of_slice = 2;
    amf_ue->slice[0].s_nssai.sst = 1;
    amf_ue->slice[0].s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    amf_ue->slice[0].default_indicator = true;
    amf_ue->slice[1].s_nssai.sst = 2;
    amf_ue->slice[1].s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    amf_ue->requested_nssai.num_of_s_nssai = 2;
    amf_ue->requested_nssai.s_nssai[0].sst = 1;
    amf_ue->requested_nssai.s_nssai[0].sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    amf_ue->requested_nssai.s_nssai[1].sst = 2;
    amf_ue->requested_nssai.s_nssai[1].sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    return amf_ue;
}

static void remove_ue(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    if (ran_ue)
        ran_ue_remove(ran_ue);
    amf_ue_remove(amf_ue);
}

static cJSON *item(cJSON *json, const char *name)
{
    return json ? cJSON_GetObjectItemCaseSensitive(json, name) : NULL;
}

/* The target AMF of the AMF Set 2 of the AMF Region 5 registers at the NRF with the default notification subscription */
#define TARGET_ID "7f1a3c52-0001-41ee-8c3b-5d2c4a2b0001"
#define TARGET_N1_URI "http://127.0.0.7:7777/namf-callback/v1/" TARGET_ID "/n1-message-notify"

static void nrf_registers_target_amf(bool with_default_subscription)
{
    char *json = ogs_msprintf("{\"event\":\"NF_REGISTERED\","
            "\"nfInstanceUri\":\"http://127.0.0.201:7777/nnrf-nfm/v1/nf-instances/" TARGET_ID "\","
            "\"nfProfile\":{\"nfInstanceId\":\"" TARGET_ID "\",\"nfType\":\"AMF\",\"nfStatus\":\"REGISTERED\","
            "\"ipv4Addresses\":[\"127.0.0.7\"],"
            "\"amfInfo\":{\"amfSetId\":\"002\",\"amfRegionId\":\"05\","
            "\"guamiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"amfId\":\"050080\"}]}%s}}",
            with_default_subscription ?
            ",\"defaultNotificationSubscriptions\":[{\"notificationType\":\"N1_MESSAGES\","
            "\"callbackUri\":\"" TARGET_N1_URI "\",\"n1MessageClass\":\"5GMM\"}]" : "");
    cJSON *root = cJSON_Parse(json);
    OpenAPI_notification_data_t *data = root ? OpenAPI_notification_data_parseFromJSON(root) : NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_free(json);
    CHECK(data != NULL);
    if (root)
        cJSON_Delete(root);
    if (!data)
        return;
    nf_instance = ogs_sbi_nf_instance_find(TARGET_ID);
    if (!nf_instance) {
        nf_instance = ogs_sbi_nf_instance_add();
        ogs_assert(nf_instance);
        ogs_sbi_nf_instance_set_id(nf_instance, TARGET_ID);
        ogs_sbi_nf_fsm_init(nf_instance);
    }
    CHECK(ogs_nnrf_nfm_handle_nf_profile(nf_instance, data->nf_profile));
    OpenAPI_notification_data_free(data);
}

static void nrf_forgets_target_amf(void)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_find(TARGET_ID);

    if (nf_instance) {
        ogs_sbi_nf_fsm_fini(nf_instance);
        ogs_sbi_nf_instance_remove(nf_instance);
    }
}

/* The answer of the NSSF: the Allowed NSSAI and the AMF Set (or the candidate AMFs) that is to serve the UE */
static ogs_sbi_message_t *nssf_answer(int status, const char *target_amf_set, const char *candidate)
{
    static ogs_sbi_message_t message;
    OpenAPI_list_t *allowed_snssai = OpenAPI_list_create();
    OpenAPI_list_t *allowed_nssai_list = OpenAPI_list_create();
    OpenAPI_list_t *rejected = OpenAPI_list_create();
    OpenAPI_list_t *candidates = NULL;

    memset(&message, 0, sizeof(message));
    message.res_status = status;
    if (status != OGS_SBI_HTTP_STATUS_OK)
        return &message;

    OpenAPI_list_add(allowed_snssai, OpenAPI_allowed_snssai_create(OpenAPI_snssai_create(2, NULL), NULL, NULL));
    OpenAPI_list_add(allowed_nssai_list, OpenAPI_allowed_nssai_create(allowed_snssai, OpenAPI_access_type_3GPP_ACCESS));
    OpenAPI_list_add(rejected, OpenAPI_snssai_create(3, NULL));
    if (candidate) {
        candidates = OpenAPI_list_create();
        OpenAPI_list_add(candidates, ogs_strdup(candidate));
    }
    message.AuthorizedNetworkSliceInfo = OpenAPI_authorized_network_slice_info_create(allowed_nssai_list, NULL,
            target_amf_set ? ogs_strdup(target_amf_set) : NULL, candidates, rejected, NULL, NULL, NULL, NULL, NULL, NULL,
            NULL, NULL, NULL, NULL, NULL, NULL);
    return &message;
}

static void free_nssf_answer(ogs_sbi_message_t *message)
{
    if (message->AuthorizedNetworkSliceInfo)
        OpenAPI_authorized_network_slice_info_free(message->AuthorizedNetworkSliceInfo);
    message->AuthorizedNetworkSliceInfo = NULL;
}

/* The response of a peer to a request that the AMF sent */
static ogs_sbi_response_t *response(int status, const char *json)
{
    ogs_sbi_response_t *r = ogs_sbi_response_new();

    ogs_assert(r);
    r->status = status;
    r->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
    r->h.uri = ogs_strdup("http://127.0.0.201:7777/nnrf-disc/v1/nf-instances");
    if (json) {
        r->http.content = ogs_strdup(json);
        r->http.content_length = strlen(json);
        ogs_sbi_header_set(r->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }
    return r;
}

/*
 * TS 29.510 V19.8.0 clause 6.1.6.2.4: “This attribute contains a default notification endpoint to be used by a NF Service
 * Producer towards an NF Service Consumer that has not registered explicitly a callback URI in the NF Service Producer (e.g. as
 * a result of an implicit subscription).”
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.4: “If the notification type is N1_MESSAGES, this IE shall be present and shall identify
 * the class of N1 messages to be notified.”
 *
 * TS 29.518 V19.8.0 clause 5.2.2.3.5.2: “The initial AMF discovers the NF Service Consumer (e.g. the target AMF) from the NRF,
 * and fetch N1 Notification URI from the default notification subscription registered with "N1_MESSAGE" notification type and
 * "5GMM" N1 message class (See Table 6.2.6.2.3-1 and Table 6.2.6.2.4-1 of TS 29.510 [29].”
 */
static void test_690f7f6aa07d_target_amf_registers_its_n1_notification_uri_as_default_notification_subscription(void)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    ogs_sbi_nf_instance_t *scratch = NULL, *other = NULL;
    ogs_sbi_request_t *request = NULL;
    cJSON *json = NULL, *subscriptions = NULL, *first = NULL;
    OpenAPI_nf_profile_t *profile = NULL;
    const char *uri = NULL;
    char *expected = NULL;

    CHECK(self != NULL && self->id != NULL);

    /* An AMF that is not configured to accept the Registration with AMF re-allocation registers no subscription */
    scratch = ogs_sbi_nf_instance_add();
    ogs_assert(scratch);
    ogs_sbi_nf_instance_set_id(scratch, "7f1a3c52-0002-41ee-8c3b-5d2c4a2b0002");
    amf_self()->reroute.accept = false;
    CHECK(amf_sbi_add_n1_default_notification_subscription(scratch) == false);
    CHECK(ogs_sbi_nf_instance_default_notification_uri(scratch, OpenAPI_notification_type_N1_MESSAGES,
                OpenAPI_n1_message_class_5GMM) == NULL);
    amf_self()->reroute.accept = true;
    ogs_sbi_nf_instance_remove(scratch);

    CHECK(amf_sbi_add_n1_default_notification_subscription(self) == true);
    expected = ogs_msprintf("http://127.0.0.5:7777/namf-callback/v1/%s/n1-message-notify", self->id);
    uri = ogs_sbi_nf_instance_default_notification_uri(self, OpenAPI_notification_type_N1_MESSAGES,
            OpenAPI_n1_message_class_5GMM);
    CHECK(uri != NULL && !strcmp(uri, expected));
    CHECK(ogs_sbi_nf_instance_default_notification_uri(self, OpenAPI_notification_type_N1_MESSAGES,
                OpenAPI_n1_message_class_LPP) == NULL);

    /* What the NRF gets: the NF profile with the endpoint */
    ogs_sbi_nf_instance_build_default(self);
    request = ogs_nnrf_nfm_build_register();
    CHECK(request != NULL && request->http.content != NULL);
    if (request && request->http.content) {
        json = cJSON_Parse(request->http.content);
        subscriptions = item(json, "defaultNotificationSubscriptions");
        CHECK(cJSON_IsArray(subscriptions) && cJSON_GetArraySize(subscriptions) == 1);
        first = cJSON_GetArrayItem(subscriptions, 0);
        CHECK(cJSON_IsString(item(first, "notificationType")) &&
                !strcmp(item(first, "notificationType")->valuestring, "N1_MESSAGES"));
        CHECK(cJSON_IsString(item(first, "n1MessageClass")) && !strcmp(item(first, "n1MessageClass")->valuestring, "5GMM"));
        CHECK(cJSON_IsString(item(first, "callbackUri")) && !strcmp(item(first, "callbackUri")->valuestring, expected));

        /* What the initial AMF reads of the profile it discovers */
        profile = OpenAPI_nf_profile_parseFromJSON(json);
        CHECK(profile != NULL);
        other = ogs_sbi_nf_instance_add();
        ogs_assert(other);
        ogs_sbi_nf_instance_set_id(other, "7f1a3c52-0003-41ee-8c3b-5d2c4a2b0003");
        if (profile)
            CHECK(ogs_nnrf_nfm_handle_nf_profile(other, profile));
        uri = ogs_sbi_nf_instance_default_notification_uri(other, OpenAPI_notification_type_N1_MESSAGES,
                OpenAPI_n1_message_class_5GMM);
        CHECK(uri != NULL && !strcmp(uri, expected));
        if (profile)
            OpenAPI_nf_profile_free(profile);
        ogs_sbi_nf_instance_remove(other);
        if (json)
            cJSON_Delete(json);
    }
    if (request)
        ogs_sbi_request_free(request);
    ogs_free(expected);
}

/*
 * TS 23.502 V19.10.0 clause 4.2.2.2.3: “If there is a need for slice selection, (see clause 5.15.5.2.1 of TS 23.501 [2]), e.g.
 * the initial AMF cannot serve all the S-NSSAI(s) from the Requested NSSAI permitted by the subscription information, the
 * initial AMF invokes the Nnssf_NSSelection_Get service operation from the NSSF by including Requested NSSAI”
 *
 * TS 29.531 V19.7.0 clause 5.2.2.2.2: “If the AMF wants to retrieve the slice selection information, one or more of the
 * following parameters shall be included in the slice-info-request-for-registration query parameter:”
 *
 * TS 29.531 V19.7.0 clause 5.2.2.2.2: “- Requested NSSAI and Subscribed S-NSSAI(s) with the indication if marked as default
 * S-NSSAI and the associated subscribed NSSRG information;”
 *
 * TS 29.531 V19.7.0 clause 5.2.2.2.2: “- TAI;”
 */
static void test_690f7f6aa07d_initial_amf_asks_the_nssf_when_it_cannot_serve_a_requested_s_nssai(void)
{
    amf_gnb_t *gnb = add_gnb(0x00ab01, 40001);
    amf_ue_t *amf_ue = registering_ue(gnb, 11, true, "imsi-999700000000011");
    ogs_sbi_message_t *query = NULL;
    OpenAPI_slice_info_for_registration_t *info = NULL;
    OpenAPI_lnode_t *node = NULL;
    int served_requested = 0, default_marked = 0;

    forget_the_wrapped_calls();

    /* The Registration Request of the UE is kept in clear text for the target AMF */
    CHECK(amf_ue->registration_request != NULL);
    if (amf_ue->registration_request) {
        ogs_pkbuf_t *copy = ogs_pkbuf_copy(amf_ue->registration_request);
        ogs_nas_5gs_message_t decoded;

        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_nas_5gmm_decode(&decoded, copy) == OGS_OK);
        CHECK(decoded.gmm.h.message_type == OGS_NAS_5GS_REGISTRATION_REQUEST);
        CHECK(decoded.gmm.registration_request.registration_type.value == OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL);
        ogs_pkbuf_free(copy);
    }

    /* The AMF serves both S-NSSAIs: no need for slice selection, the NSSF is not asked */
    gnb->supported_ta_list[0].bplmn_list[0].num_of_s_nssai = 2;
    gnb->supported_ta_list[0].bplmn_list[0].s_nssai[1].sst = 2;
    gnb->supported_ta_list[0].bplmn_list[0].s_nssai[1].sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    CHECK(amf_reroute_consult_nssf(amf_ue, 7) == false);
    CHECK(to_nf.count == 0);
    gnb->supported_ta_list[0].bplmn_list[0].num_of_s_nssai = 1;

    /* The AMF is not configured to ask the NSSF */
    amf_self()->reroute.nssf = false;
    CHECK(amf_reroute_consult_nssf(amf_ue, 7) == false);
    CHECK(to_nf.count == 0);
    amf_self()->reroute.nssf = true;

    /* The AMF does not serve the S-NSSAI of the SST 2 that the subscription permits */
    CHECK(amf_reroute_consult_nssf(amf_ue, 7) == true);
    CHECK(to_nf.count == 1);
    CHECK(to_nf.service_name == OpenAPI_service_name_nnssf_nsselection);
    CHECK(to_nf.state == AMF_NSSF_SELECTION_FOR_REGISTRATION);
    CHECK(amf_ue->registration_state == 7);
    CHECK(to_nf.parsed && !strcmp(to_nf.message.h.method, OGS_SBI_HTTP_METHOD_GET));
    query = &to_nf.message;
    CHECK(query->param.tai_presence && query->param.tai.tac.v == 1);
    CHECK(query->param.nf_type == OpenAPI_nf_type_AMF);
    CHECK(query->param.nf_id != NULL);
    info = query->param.slice_info_for_registration;
    CHECK(info != NULL);
    if (info) {
        CHECK(info->subscribed_nssai && info->subscribed_nssai->count == 2);
        OpenAPI_list_for_each(info->subscribed_nssai, node) {
            OpenAPI_subscribed_snssai_t *subscribed = node->data;

            if (subscribed->subscribed_snssai && subscribed->subscribed_snssai->sst == 1 &&
                    subscribed->is_default_indication && subscribed->default_indication)
                default_marked++;
        }
        CHECK(default_marked == 1);
        CHECK(info->requested_nssai && info->requested_nssai->count == 2);
        OpenAPI_list_for_each(info->requested_nssai, node) {
            OpenAPI_snssai_t *snssai = node->data;

            if (snssai->sst == 1 || snssai->sst == 2)
                served_requested++;
        }
        CHECK(served_requested == 2);
    }

    forget_the_wrapped_calls();
    remove_ue(amf_ue);
    drain(gnb);
}

/*
 * TS 23.502 V19.10.0 clause 4.2.2.2.3: “The Namf_Communication_N1MessageNotify service operation includes AN access information
 * (e.g. the information enabling (R)AN to identify the N2 terminating point, CAG Identifier(s) of the CAG cell) and the
 * complete Registration Request message in clear text as specified in TS 33.501 [15] and the UE's SUPI and MM Context if
 * available.”
 *
 * TS 23.502 V19.10.0 clause 4.2.2.2.3: “If the initial AMF has obtained the information from the NSSF as described at step 4b,
 * that information except the AMF Set or list of AMF addresses is included.”
 *
 * TS 29.518 V19.8.0 clause 6.1.6.2.20: “This IE shall contain the MBSR Node Indication, if received from the 5G-AN.”
 *
 * TS 29.518 V19.8.0 clause 5.2.2.3.5.1: “1. The AMF shall send a HTTP POST request to the N1 Notification URI, and the content
 * of the POST request shall contain an N1MessageNotification data structure with the subscribed N1 message.”
 *
 * TS 29.518 V19.8.0 clause 5.2.2.3.5.1: “2a. On success, "204 No Content" shall be returned and the content of the POST
 * response shall be empty.”
 */
static void test_690f7f6aa07d_initial_amf_notifies_the_target_amf_the_nssf_names(void)
{
    amf_gnb_t *gnb = add_gnb(0x00ab02, 40002);
    amf_ue_t *amf_ue = registering_ue(gnb, 12, true, "imsi-999700000000012");
    ogs_sbi_message_t *answer = NULL;
    ogs_sbi_message_t *n1 = NULL;
    OpenAPI_registration_context_container_t *container = NULL;
    OpenAPI_n1_message_notification_t *notification = NULL;
    ogs_pkbuf_t *part = NULL;
    uint32_t amf_ue_id = amf_ue->id;
    uint32_t ran_ue_id = amf_ue->ran_ue_id;

    forget_the_wrapped_calls();
    nrf_registers_target_amf(true);

    CHECK(amf_reroute_consult_nssf(amf_ue, 7) == true);

    /* The NSSF names the AMF Set 2 of the AMF Region 5, which is not the one of this AMF (the AMF Set 1 of the Region 2) */
    answer = nssf_answer(OGS_SBI_HTTP_STATUS_OK, "999-70-05-002", NULL);
    amf_reroute_handle_nssf_answer(amf_ue, answer);
    free_nssf_answer(answer);

    CHECK(to_nf.count == 1);                    /* only the request to the NSSF: no Nudm_SDM, the Registration waits */
    CHECK(to_client.count == 1);
    CHECK(to_nrf.count == 0);                   /* the target AMF is stored: the NRF is not asked */
    CHECK(to_client.parsed);
    if (!to_client.parsed || !to_client.request) {
        forget_the_wrapped_calls();
        nrf_forgets_target_amf();
        remove_ue(amf_ue);
        drain(gnb);
        return;
    }
    n1 = &to_client.message;
    CHECK(!strcmp(to_client.request->h.method, OGS_SBI_HTTP_METHOD_POST));
    CHECK(!strcmp(to_client.request->h.uri, TARGET_N1_URI));
    CHECK(n1->http.content_type && strstr(n1->http.content_type, "multipart/related") != NULL);
    notification = n1->N1MessageNotification;
    CHECK(notification != NULL);
    if (notification) {
        CHECK(notification->n1_message_container != NULL);
        CHECK(notification->n1_message_container->n1_message_class == OpenAPI_n1_message_class_5GMM);
        CHECK(notification->n1_notify_subscription_id == NULL);
        container = notification->registration_ctxt_container;
        CHECK(container != NULL);
        if (container) {
            CHECK(container->is_mbsr_node_ind && container->mbsr_node_ind);
            CHECK(!container->is_iab_node_ind);
            CHECK(container->an_n2_ap_id == 12);
            CHECK(container->initial_amf_name && !strcmp(container->initial_amf_name, AMF_NAME));
            CHECK(container->is_ue_context_request && container->ue_context_request);
            CHECK(container->ue_context && container->ue_context->supi &&
                    !strcmp(container->ue_context->supi, "imsi-999700000000012"));
            /* What the NSSF told the initial AMF, without the AMF Set */
            CHECK(container->allowed_nssai && container->allowed_nssai->allowed_snssai_list &&
                    container->allowed_nssai->allowed_snssai_list->count == 1);
            CHECK(container->rejected_nssai_in_plmn && container->rejected_nssai_in_plmn->count == 1);
        }
        if (notification->n1_message_container && notification->n1_message_container->n1_message_content &&
                notification->n1_message_container->n1_message_content->content_id)
            part = ogs_sbi_find_part_by_content_id(n1, notification->n1_message_container->n1_message_content->content_id);
        CHECK(part != NULL);
        if (part) {
            ogs_pkbuf_t *copy = ogs_pkbuf_copy(part);
            ogs_nas_5gs_message_t decoded;

            memset(&decoded, 0, sizeof(decoded));
            CHECK(ogs_nas_5gmm_decode(&decoded, copy) == OGS_OK);
            CHECK(decoded.gmm.h.message_type == OGS_NAS_5GS_REGISTRATION_REQUEST);
            ogs_pkbuf_free(copy);
        }
    }

    /* The target AMF answers 204: the UE is served there, nothing is released over N2 by this AMF */
    CHECK(amf_ue_find_by_id(amf_ue_id) != NULL && ran_ue_find_by_id(ran_ue_id) != NULL);
    {
        ogs_sbi_response_t *r = response(OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);

        CHECK(call_client_cb(OGS_OK, r) == OGS_OK);
    }
    CHECK(amf_ue_find_by_id(amf_ue_id) == NULL);
    CHECK(ran_ue_find_by_id(ran_ue_id) == NULL);
    CHECK(ogs_list_first(&gnb->sctp.write_queue) == NULL);

    forget_the_wrapped_calls();
    nrf_forgets_target_amf();
    drain(gnb);
}

/*
 * TS 29.518 V19.8.0 clause 6.1.5.4.3.1: “This case represents, the NF service consumer failing to accept the processing of the
 * notified N1 message. The detailed information shall be provided in the ProblemDetails structure.”
 *
 * TS 23.502 V19.10.0 clause 4.2.2.2.3: “If the initial AMF, based on local policy and subscription information, decides to
 * forward the NAS message to the target AMF directly, the initial AMF invokes the Namf_Communication_N1MessageNotify to the
 * target AMF, carrying the rerouted NAS message.”
 */
static void test_690f7f6aa07d_initial_amf_keeps_the_registration_when_it_is_not_rerouted(void)
{
    amf_gnb_t *gnb = add_gnb(0x00ab03, 40003);
    amf_ue_t *amf_ue = registering_ue(gnb, 13, true, "imsi-999700000000013");
    ogs_sbi_message_t *answer = NULL;
    uint32_t amf_ue_id = amf_ue->id;

    forget_the_wrapped_calls();
    nrf_registers_target_amf(true);

    /* The NSSF names the AMF Set of this AMF: the Registration goes on here (the Nudm_SDM request of the SMF selection data) */
    CHECK(amf_reroute_consult_nssf(amf_ue, 7) == true);
    forget_the_wrapped_calls();
    answer = nssf_answer(OGS_SBI_HTTP_STATUS_OK, "999-70-02-001", NULL);
    amf_reroute_handle_nssf_answer(amf_ue, answer);
    free_nssf_answer(answer);
    CHECK(to_client.count == 0);
    CHECK(to_nf.count == 1 && to_nf.service_name == OpenAPI_service_name_nudm_sdm && to_nf.state == 7);

    /* The NSSF does not name an AMF Set or candidate AMFs at all */
    forget_the_wrapped_calls();
    answer = nssf_answer(OGS_SBI_HTTP_STATUS_OK, NULL, NULL);
    amf_reroute_handle_nssf_answer(amf_ue, answer);
    free_nssf_answer(answer);
    CHECK(to_client.count == 0);
    CHECK(to_nf.count == 1 && to_nf.service_name == OpenAPI_service_name_nudm_sdm);

    /* The NSSF refuses: the Registration goes on here */
    forget_the_wrapped_calls();
    answer = nssf_answer(OGS_SBI_HTTP_STATUS_FORBIDDEN, NULL, NULL);
    amf_reroute_handle_nssf_answer(amf_ue, answer);
    CHECK(to_client.count == 0);
    CHECK(to_nf.count == 1 && to_nf.service_name == OpenAPI_service_name_nudm_sdm);

    /* The NSSF names another AMF Set, and the target AMF refuses the notification: the Registration goes on here */
    forget_the_wrapped_calls();
    answer = nssf_answer(OGS_SBI_HTTP_STATUS_OK, "999-70-05-002", NULL);
    amf_reroute_handle_nssf_answer(amf_ue, answer);
    free_nssf_answer(answer);
    CHECK(to_client.count == 1);
    CHECK(to_nf.count == 0);
    {
        ogs_sbi_response_t *r = response(OGS_SBI_HTTP_STATUS_FORBIDDEN, NULL);

        CHECK(call_client_cb(OGS_OK, r) == OGS_ERROR);
    }
    CHECK(amf_ue_find_by_id(amf_ue_id) != NULL);
    CHECK(to_nf.count == 1 && to_nf.service_name == OpenAPI_service_name_nudm_sdm && to_nf.state == 7);

    /* The target AMF cannot be reached: the same */
    forget_the_wrapped_calls();
    answer = nssf_answer(OGS_SBI_HTTP_STATUS_OK, "999-70-05-002", NULL);
    amf_reroute_handle_nssf_answer(amf_ue, answer);
    free_nssf_answer(answer);
    CHECK(to_client.count == 1);
    CHECK(call_client_cb(OGS_ERROR, NULL) == OGS_ERROR);
    CHECK(amf_ue_find_by_id(amf_ue_id) != NULL);
    CHECK(to_nf.count == 1 && to_nf.service_name == OpenAPI_service_name_nudm_sdm);

    forget_the_wrapped_calls();
    nrf_forgets_target_amf();
    remove_ue(amf_ue);
    drain(gnb);
}

/*
 * TS 23.502 V19.10.0 clause 4.2.2.2.3: “If the initial AMF does not locally store the target AMF address and if the initial AMF
 * intends to use direct reroute to target AMF or the reroute via (NG-R)AN message needs to include AMF address, then the
 * initial AMF invokes the Nnrf_NFDiscovery_Request service operation from the NRF to find a proper target AMF which has
 * required NF capabilities to serve the UE. The NF type is set to AMF. The AMF Set is included in the Nnrf_NFDiscovery_Request.”
 *
 * TS 23.502 V19.10.0 clause 4.2.2.2.3: “The NRF may also provide the details of the services offered by the candidate AMF(s)
 * along with the notification end-point for each type of notification service that the selected AMF had registered with the
 * NRF, if available.”
 */
static void test_690f7f6aa07d_initial_amf_asks_the_nrf_for_the_target_amf_it_does_not_store(void)
{
    amf_gnb_t *gnb = add_gnb(0x00ab04, 40004);
    amf_ue_t *amf_ue = registering_ue(gnb, 14, true, "imsi-999700000000014");
    ogs_sbi_message_t *answer = NULL;
    uint32_t amf_ue_id = amf_ue->id;
    char *json = NULL;

    forget_the_wrapped_calls();
    nrf_forgets_target_amf();

    CHECK(amf_reroute_consult_nssf(amf_ue, 7) == true);
    forget_the_wrapped_calls();

    answer = nssf_answer(OGS_SBI_HTTP_STATUS_OK, "999-70-05-002", NULL);
    amf_reroute_handle_nssf_answer(amf_ue, answer);
    free_nssf_answer(answer);

    /* Nothing is stored for the AMF Set: the NRF is asked for AMFs of the AMF Region 5 and the AMF Set 2 */
    CHECK(to_client.count == 0);
    CHECK(to_nrf.count == 1);
    CHECK(to_nrf.parsed && to_nrf.message.param.target_nf_type == OpenAPI_nf_type_AMF);
    CHECK(to_nrf.message.param.discovery_option != NULL);
    if (to_nrf.message.param.discovery_option) {
        CHECK(to_nrf.message.param.discovery_option->amf_region_id_presence &&
                to_nrf.message.param.discovery_option->amf_region_id == 5);
        CHECK(to_nrf.message.param.discovery_option->amf_set_id_presence &&
                to_nrf.message.param.discovery_option->amf_set_id == 2);
    }

    /* The NRF answers with the AMF and the endpoint of its default notification subscription: the notification goes there */
    json = ogs_msprintf("{\"validityPeriod\":3600,\"nfInstances\":[{\"nfInstanceId\":\"" TARGET_ID "\","
            "\"nfType\":\"AMF\",\"nfStatus\":\"REGISTERED\",\"ipv4Addresses\":[\"127.0.0.7\"],"
            "\"amfInfo\":{\"amfSetId\":\"002\",\"amfRegionId\":\"05\","
            "\"guamiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"amfId\":\"050080\"}]},"
            "\"defaultNotificationSubscriptions\":[{\"notificationType\":\"N1_MESSAGES\","
            "\"callbackUri\":\"" TARGET_N1_URI "\",\"n1MessageClass\":\"5GMM\"}]}]}");
    CHECK(call_nrf_cb(OGS_OK, response(OGS_SBI_HTTP_STATUS_OK, json)) == OGS_OK);
    ogs_free(json);
    CHECK(to_client.count == 1);
    CHECK(to_client.request && !strcmp(to_client.request->h.uri, TARGET_N1_URI));
    CHECK(amf_ue_find_by_id(amf_ue_id) != NULL);

    /* The AMF that the NRF names has no endpoint for the N1 messages: the Registration goes on here */
    forget_the_wrapped_calls();
    nrf_forgets_target_amf();
    answer = nssf_answer(OGS_SBI_HTTP_STATUS_OK, "999-70-05-002", NULL);
    amf_reroute_handle_nssf_answer(amf_ue, answer);
    free_nssf_answer(answer);
    CHECK(to_nrf.count == 1);
    json = ogs_msprintf("{\"validityPeriod\":3600,\"nfInstances\":[{\"nfInstanceId\":\"" TARGET_ID "\","
            "\"nfType\":\"AMF\",\"nfStatus\":\"REGISTERED\",\"ipv4Addresses\":[\"127.0.0.7\"],"
            "\"amfInfo\":{\"amfSetId\":\"002\",\"amfRegionId\":\"05\","
            "\"guamiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"amfId\":\"050080\"}]}}]}");
    CHECK(call_nrf_cb(OGS_OK, response(OGS_SBI_HTTP_STATUS_OK, json)) == OGS_ERROR);
    ogs_free(json);
    CHECK(to_client.count == 0);
    CHECK(to_nf.count == 1 && to_nf.service_name == OpenAPI_service_name_nudm_sdm);

    /* The NRF has no AMF for the AMF Set: the same */
    forget_the_wrapped_calls();
    nrf_forgets_target_amf();
    answer = nssf_answer(OGS_SBI_HTTP_STATUS_OK, "999-70-05-002", NULL);
    amf_reroute_handle_nssf_answer(amf_ue, answer);
    free_nssf_answer(answer);
    CHECK(to_nrf.count == 1);
    CHECK(call_nrf_cb(OGS_OK, response(OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL)) == OGS_ERROR);
    CHECK(to_client.count == 0);
    CHECK(to_nf.count == 1 && to_nf.service_name == OpenAPI_service_name_nudm_sdm);

    forget_the_wrapped_calls();
    nrf_forgets_target_amf();
    remove_ue(amf_ue);
    drain(gnb);
}

/* The notification that an Initial AMF built for the MBSR of \p ran_ue_ngap_id at \p gnb, as the target AMF receives it */
static ogs_sbi_message_t *notification_of(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, bool mobile_iab_node)
{
    amf_ue_t *amf_ue = registering_ue(gnb, ran_ue_ngap_id, mobile_iab_node, "imsi-999700000000099");
    ogs_sbi_message_t *answer = NULL;

    forget_the_wrapped_calls();
    nrf_registers_target_amf(true);
    CHECK(amf_reroute_consult_nssf(amf_ue, 7) == true);
    answer = nssf_answer(OGS_SBI_HTTP_STATUS_OK, "999-70-05-002", NULL);
    amf_reroute_handle_nssf_answer(amf_ue, answer);
    free_nssf_answer(answer);
    CHECK(to_client.count == 1);
    /* the initial AMF is done with the UE: it was served by the target AMF */
    {
        ogs_sbi_response_t *r = response(OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);

        CHECK(call_client_cb(OGS_OK, r) == OGS_OK);
    }
    nrf_forgets_target_amf();
    to_client.message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;  /* what the SBI server sets for the handler */
    return &to_client.message;
}

/*
 * TS 23.502 V19.10.0 clause 4.2.2.2.3: “After receiving the Registration Request message transmitted at step 7(A)a or step
 * 7(B)b, the target AMF continues with the Registration procedure from step 4 until 22 of figure 4.2.2.2.2-1 (with the target
 * AMF corresponding to the new AMF), which includes the UE context retrieved from old AMF.”
 *
 * TS 29.518 V19.8.0 clause 5.2.2.3.5.2: “- the N1 message, which shall be the complete Registration Request message in clear
 * text if the UE has a valid NAS security context, or as the one contained in the NAS message container IE in the Security Mode
 * Complete message as specified in clause 4.2.2.2.3 of TS 23.502 [2];”
 *
 * TS 29.518 V19.8.0 clause 6.1.6.2.20: “This IE shall contain the MBSR Node Indication, if received from the 5G-AN.”
 *
 * TS 29.518 V19.8.0 clause 5.2.2.3.5.1: “2a. On success, "204 No Content" shall be returned and the content of the POST
 * response shall be empty.”
 */
static void test_690f7f6aa07d_target_amf_takes_the_notified_registration_request_as_an_initial_ue_message(void)
{
    amf_gnb_t *gnb = add_gnb(0x00ab05, 40005);
    ogs_sbi_message_t *n1 = notification_of(gnb, 15, true);
    fake_stream_t *stream = new_stream();
    ran_ue_t *ran_ue = NULL;
    amf_event_t *e = NULL;

    CHECK(n1->N1MessageNotification != NULL);
    amf_namf_callback_handle_n1_message_notify((ogs_sbi_stream_t *)stream, n1);
    CHECK(stream->status == OGS_SBI_HTTP_STATUS_NO_CONTENT);

    /* The UE is at the NG-RAN node of the notification, with the RAN UE NGAP ID of the notification, and is an MBSR */
    ran_ue = ran_ue_find_by_ran_ue_ngap_id(gnb, 15);
    CHECK(ran_ue != NULL);
    if (ran_ue) {
        CHECK(ran_ue->mobile_iab_node == true);
        CHECK(ran_ue->ue_context_requested == true);
        CHECK(ran_ue->saved.nr_tai.tac.v == 1);
        CHECK(ran_ue->saved.nr_cgi.cell_id == 0x1234);
        CHECK(ran_ue->initial_amf_name && !strcmp(ran_ue->initial_amf_name, AMF_NAME));
    }

    /* The Registration Request goes to the 5GMM as the one of an Initial UE Message */
    e = NULL;
    ogs_queue_trypop(ogs_app()->queue, (void **)&e);
    CHECK(e != NULL);
    if (e) {
        ogs_nas_5gs_message_t decoded;

        CHECK(e->h.id == AMF_EVENT_5GMM_MESSAGE);
        CHECK(ran_ue && e->ran_ue_id == ran_ue->id);
        CHECK(e->ngap.code == NGAP_ProcedureCode_id_InitialUEMessage);
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_nas_5gmm_decode(&decoded, e->pkbuf) == OGS_OK);
        CHECK(decoded.gmm.h.message_type == OGS_NAS_5GS_REGISTRATION_REQUEST);
        ogs_pkbuf_free(e->pkbuf);
        ogs_event_free(e);
    }

    if (ran_ue)
        ran_ue_remove(ran_ue);
    forget_the_wrapped_calls();
    drain(gnb);
}

/*
 * TS 23.502 V19.10.0 clause 4.2.2.2.3: “If the initial AMF decides to forward the NAS message to the target AMF (step 7(A), the
 * first message from the target AMF to (R)AN (either Initial Context Setup Request, or Downlink NAS Transport) contain the AMF
 * name of the initial AMF and target AMF UE NGAP ID.”
 *
 * TS 38.413 V19.4.0 clause 8.6.2.2: “If the Old AMF IE is included in the DOWNLINK NAS TRANSPORT message, the NG-RAN node shall
 * consider that this UE-associated logical NG-connection was redirected to this AMF from another AMF identified by the Old AMF
 * IE.”
 */
static void test_690f7f6aa07d_target_amf_names_the_initial_amf_in_its_first_message_to_the_ran(void)
{
    amf_gnb_t *gnb = add_gnb(0x00ab06, 40006);
    ogs_sbi_message_t *n1 = notification_of(gnb, 16, true);
    fake_stream_t *stream = new_stream();
    ran_ue_t *ran_ue = NULL;
    amf_ue_t *amf_ue = NULL;
    amf_event_t *e = NULL;
    int round, old_amf_ies;

    amf_namf_callback_handle_n1_message_notify((ogs_sbi_stream_t *)stream, n1);
    CHECK(stream->status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ran_ue = ran_ue_find_by_ran_ue_ngap_id(gnb, 16);
    CHECK(ran_ue != NULL);
    ogs_queue_trypop(ogs_app()->queue, (void **)&e);
    if (e) {
        ogs_pkbuf_free(e->pkbuf);
        ogs_event_free(e);
    }
    if (!ran_ue) {
        forget_the_wrapped_calls();
        return;
    }

    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);

    /* The first message carries the AMF name of the Initial AMF, the next ones do not */
    for (round = 0; round < 2; round++) {
        ogs_pkbuf_t *gmmbuf = ogs_pkbuf_alloc(NULL, 8);
        ogs_pkbuf_t *ngap = NULL;
        ogs_ngap_message_t decoded;
        NGAP_DownlinkNASTransport_t *message = NULL;
        int i;

        ogs_pkbuf_put_data(gmmbuf, "\x7e\x00\x56\x00\x02\x00\x00", 7);
        ngap = ngap_build_downlink_nas_transport(ran_ue, amf_ue, gmmbuf, false, false);
        CHECK(ngap != NULL);
        if (!ngap)
            continue;
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_ngap_decode(&decoded, ngap) == OGS_OK);
        ogs_pkbuf_free(ngap);
        message = decoded.choice.initiatingMessage->value.choice.DownlinkNASTransport;
        old_amf_ies = 0;
        for (i = 0; message && i < OGS_ASN_LIST_COUNT(message->protocolIEs); i++) {
            NGAP_DownlinkNASTransport_IEs_t *ie = OGS_ASN_LIST_GET(message->protocolIEs, i);

            if (ie->id == NGAP_ProtocolIE_ID_id_OldAMF) {
                old_amf_ies++;
                CHECK(ie->criticality == NGAP_Criticality_reject);
                CHECK(ie->value.choice.AMFName->size == strlen(AMF_NAME) &&
                        !memcmp(ie->value.choice.AMFName->buf, AMF_NAME, strlen(AMF_NAME)));
            }
        }
        CHECK(old_amf_ies == (round == 0 ? 1 : 0));
        ogs_ngap_free(&decoded);
    }

    remove_ue(amf_ue);
    forget_the_wrapped_calls();
    drain(gnb);
}

/*
 * TS 29.518 V19.8.0 clause 6.1.5.4.3.1: “This case represents, the NF service consumer failing to accept the processing of the
 * notified N1 message. The detailed information shall be provided in the ProblemDetails structure.”
 */
static void test_690f7f6aa07d_target_amf_refuses_a_notification_it_cannot_process(void)
{
    amf_gnb_t *gnb = add_gnb(0x00ab07, 40007);
    ogs_sbi_message_t *n1 = notification_of(gnb, 17, true);
    fake_stream_t *stream = NULL;
    ran_ue_t *ran_ue = NULL;
    amf_event_t *e = NULL;
    OpenAPI_n1_message_notification_t *notification = n1->N1MessageNotification;
    OpenAPI_registration_context_container_t *container = notification->registration_ctxt_container;
    OpenAPI_n1_message_class_e saved_class = notification->n1_message_container->n1_message_class;
    OpenAPI_global_ran_node_id_t *saved_ran_node_id = container->ran_node_id;
    char *saved_content_id = notification->n1_message_container->n1_message_content->content_id;

    /* This AMF is not configured to accept the Registration with AMF re-allocation */
    amf_self()->reroute.accept = false;
    stream = new_stream();
    amf_namf_callback_handle_n1_message_notify((ogs_sbi_stream_t *)stream, n1);
    CHECK(stream->status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    amf_self()->reroute.accept = true;

    /* The N1 message is not of the class 5GMM */
    notification->n1_message_container->n1_message_class = OpenAPI_n1_message_class_SM;
    stream = new_stream();
    amf_namf_callback_handle_n1_message_notify((ogs_sbi_stream_t *)stream, n1);
    CHECK(stream->status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    notification->n1_message_container->n1_message_class = saved_class;

    /* The NG-RAN node of the notification is not connected to this AMF */
    container->ran_node_id = NULL;
    stream = new_stream();
    amf_namf_callback_handle_n1_message_notify((ogs_sbi_stream_t *)stream, n1);
    CHECK(stream->status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    container->ran_node_id = saved_ran_node_id;
    {
        char *value = saved_ran_node_id->g_nb_id->g_nb_value;

        saved_ran_node_id->g_nb_id->g_nb_value = (char *)"ffffff";
        stream = new_stream();
        amf_namf_callback_handle_n1_message_notify((ogs_sbi_stream_t *)stream, n1);
        CHECK(stream->status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
        saved_ran_node_id->g_nb_id->g_nb_value = value;
    }

    /* The Registration Request part is not there */
    notification->n1_message_container->n1_message_content->content_id = (char *)"nothing";
    stream = new_stream();
    amf_namf_callback_handle_n1_message_notify((ogs_sbi_stream_t *)stream, n1);
    CHECK(stream->status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    notification->n1_message_container->n1_message_content->content_id = saved_content_id;

    /* No UE context has been added for any of the refused notifications */
    CHECK(ran_ue_find_by_ran_ue_ngap_id(gnb, 17) == NULL);
    CHECK(ogs_list_first(&gnb->ran_ue_list) == NULL);

    /* The same notification is accepted, and then refused for the RAN UE NGAP ID that is in use */
    stream = new_stream();
    amf_namf_callback_handle_n1_message_notify((ogs_sbi_stream_t *)stream, n1);
    CHECK(stream->status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    stream = new_stream();
    amf_namf_callback_handle_n1_message_notify((ogs_sbi_stream_t *)stream, n1);
    CHECK(stream->status == OGS_SBI_HTTP_STATUS_FORBIDDEN);

    while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK && e) {
        ogs_pkbuf_free(e->pkbuf);
        ogs_event_free(e);
        e = NULL;
    }
    ran_ue = ran_ue_find_by_ran_ue_ngap_id(gnb, 17);
    if (ran_ue)
        ran_ue_remove(ran_ue);
    forget_the_wrapped_calls();
    drain(gnb);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_690f7f6aa07d_target_amf_registers_its_n1_notification_uri_as_default_notification_subscription();
    test_690f7f6aa07d_initial_amf_asks_the_nssf_when_it_cannot_serve_a_requested_s_nssai();
    test_690f7f6aa07d_initial_amf_notifies_the_target_amf_the_nssf_names();
    test_690f7f6aa07d_initial_amf_keeps_the_registration_when_it_is_not_rerouted();
    test_690f7f6aa07d_initial_amf_asks_the_nrf_for_the_target_amf_it_does_not_store();
    test_690f7f6aa07d_target_amf_takes_the_notified_registration_request_as_an_initial_ue_message();
    test_690f7f6aa07d_target_amf_names_the_initial_amf_in_its_first_message_to_the_ran();
    test_690f7f6aa07d_target_amf_refuses_a_notification_it_cannot_process();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbsr-reroute-flow: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
