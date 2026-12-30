/*
 * Unit test of the push of the object of a group message delivery by the NEF to the MBSTF (src/nef/nnef-groupmsg.c) with
 * nef.group_msg_delivery.object_acquisition push: the ingest session is created for the push of the object, the NEF pushes the payload
 * to the object ingest base URI that the MBSF names, replaces it when the AF changes the payload, and cancels it with HTTP DELETE when
 * the AF deletes the delivery.
 * Self-contained (its own main): `meson test nef-groupmsg-push`.
 *
 * Case of board 84: 283906f6a4d0.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "relay.h"
#include "nnef-groupmsg.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_INT(expected, actual) do { \
    long e_ = (long)(expected), a_ = (long)(actual); \
    checks++; \
    if (e_ != a_) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected %ld got %ld\n", __FILE__, __LINE__, e_, a_); \
    } \
} while (0)

#define CHECK_STR(expected, actual) do { \
    const char *a_ = (actual); \
    checks++; \
    if (!a_ || strcmp((expected), a_) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", \
                __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
} while (0)

/* no object server: the NEF that pushes the object has none */
static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
    "nef:\n"
    "  group_msg_delivery:\n"
    "    service_id_prefix: \"urn:example:group:\"\n"
    "    service_class: urn:example:class\n"
    "    service_name: Group messages\n"
    "    service_language: en\n"
    "    service_announcement_modes:\n"
    "      - PASSED_BACK\n"
    "    max_content_bit_rate: 1 Mbps\n"
    "    object_acquisition: push\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.16\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.10:7777\n";

static int nef_setup(void)
{
    const char *tmp = getenv("TMPDIR");
    char dir[256], path[300];
    FILE *fp;
    const char *argv[] = { "nef-groupmsg-push", "-c", path, NULL };

    snprintf(dir, sizeof(dir), "%s/nef-groupmsg-push-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/nef.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("nef") != OGS_OK) return OGS_ERROR;
    ogs_sbi_context_init(OpenAPI_nf_type_NEF);
    nef_context_init();
    if (ogs_sbi_context_parse_config("nef", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (nef_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

/* What was sent to the AF on the stream */
static struct {
    int status;
    char *location;
    int answers;
} sent;

/* The last request that the NEF sent to the MBSF, and what it is for */
static struct {
    char *method;
    char *uri;
    char *body;
    nef_res_t *res;
    int requests;
} mbsf;

/* The last request that the NEF sent to the MBSTF, and where the answer goes */
static struct {
    char *method;
    char *uri;
    char *content_type;
    char *body;
    ogs_sbi_client_cb_f cb;
    void *data;
    int requests;
} mbstf;

static void sent_clear(void)
{
    if (sent.location) ogs_free(sent.location);
    memset(&sent, 0, sizeof(sent));
}

static void mbsf_clear(void)
{
    if (mbsf.method) ogs_free(mbsf.method);
    if (mbsf.uri) ogs_free(mbsf.uri);
    if (mbsf.body) ogs_free(mbsf.body);
    memset(&mbsf, 0, sizeof(mbsf));
}

static void mbstf_clear(void)
{
    if (mbstf.method) ogs_free(mbstf.method);
    if (mbstf.uri) ogs_free(mbstf.uri);
    if (mbstf.content_type) ogs_free(mbstf.content_type);
    if (mbstf.body) ogs_free(mbstf.body);
    memset(&mbstf, 0, sizeof(mbstf));
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
bool __wrap_ogs_sbi_server_send_invalid_param(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause, const char *pointer, const char *reason);
ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream);
char *__wrap_ogs_sbi_server_uri(ogs_sbi_server_t *server, ogs_sbi_header_t *h);
int __wrap_nef_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data), nef_res_t *res, ogs_sbi_stream_t *stream, void *data);
ogs_sbi_client_t *__wrap_ogs_sbi_client_find_or_add_by_uri(const char *uri);
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request,
        void *data);
ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *location = response->http.headers ?
        ogs_hash_get(response->http.headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING) : NULL;

    (void)stream;
    sent_clear();
    sent.answers++;
    sent.status = response->status;
    sent.location = location ? ogs_strdup(location) : NULL;
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)stream;
    (void)message;
    (void)title;
    (void)detail;
    (void)cause;
    sent_clear();
    sent.answers++;
    sent.status = status;
    return true;
}

bool __wrap_ogs_sbi_server_send_invalid_param(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause, const char *pointer, const char *reason)
{
    (void)pointer;
    (void)reason;
    return __wrap_ogs_sbi_server_send_error(stream, status, message, title, detail, cause);
}

static ogs_sbi_server_t fake_server;

ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream)
{
    (void)stream;
    return &fake_server;
}

char *__wrap_ogs_sbi_server_uri(ogs_sbi_server_t *server, ogs_sbi_header_t *h)
{
    int i;
    char *uri = ogs_msprintf("http://nef.test/%s/%s", h->service.name, h->api.version);

    (void)server;
    for (i = 0; i < OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT && h->resource.component[i]; i++) {
        char *next = ogs_msprintf("%s/%s", uri, h->resource.component[i]);

        ogs_free(uri);
        uri = next;
    }
    return uri;
}

/* the request to the MBSF is built where the NEF has it on its stack: what is of it for the test is kept */
int __wrap_nef_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data), nef_res_t *res, ogs_sbi_stream_t *stream, void *data)
{
    ogs_sbi_request_t *request = build(res, data);
    int requests = mbsf.requests + 1;

    (void)service_name;
    (void)discovery_option;
    (void)stream;
    mbsf_clear();
    mbsf.requests = requests;
    mbsf.res = res;
    mbsf.method = ogs_strdup(request->h.method);
    /* the path of the request: {service}/{version}/{resource}[/{id}] (the NF instance that gets it is not chosen here) */
    mbsf.uri = ogs_msprintf("%s/%s/%s%s%s", request->h.service.name, request->h.api.version, request->h.resource.component[0],
            request->h.resource.component[1] ? "/" : "", request->h.resource.component[1] ? request->h.resource.component[1] : "");
    mbsf.body = request->http.content ? ogs_strdup(request->http.content) : NULL;
    ogs_sbi_request_free(request);
    return OGS_OK;
}

static int dummy_client;

ogs_sbi_client_t *__wrap_ogs_sbi_client_find_or_add_by_uri(const char *uri)
{
    (void)uri;
    return (ogs_sbi_client_t *)&dummy_client;       /* never read: the sending is caught */
}

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request,
        void *data)
{
    const char *type = ogs_sbi_header_get(request->http.headers, OGS_SBI_CONTENT_TYPE);
    int requests = mbstf.requests + 1;

    (void)client;
    mbstf_clear();
    mbstf.requests = requests;
    mbstf.method = ogs_strdup(request->h.method);
    mbstf.uri = ogs_strdup(request->h.uri);
    mbstf.content_type = type ? ogs_strdup(type) : NULL;
    mbstf.body = request->http.content ? ogs_strndup(request->http.content, request->http.content_length) : NULL;
    mbstf.cb = client_cb;
    mbstf.data = data;
    return true;
}

static int stream_dummy;

ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream)
{
    (void)stream;
    return 7;
}

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    return id == 7 ? (void *)&stream_dummy : NULL;
}

static ogs_sbi_stream_t *stream_of(void)
{
    return (ogs_sbi_stream_t *)&stream_dummy;      /* never read: the sending is caught */
}

/* A request of the AF on the MBSGroupMsgDelivery API: \p method with \p id of the delivery (NULL for the collection) and \p body */
static void af_request(const char *method, const char *id, const char *body)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup("/3gpp-mbs-group-msg/v1/deliveries");
    if (body) {
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
    }
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)method;
    message.h.uri = request->h.uri;
    message.h.service.name = (char *)NEF_API_NAME_MBS_GROUP_MSG;
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)NEF_RESOURCE_NAME_DELIVERIES;
    message.h.resource.component[1] = (char *)id;
    sent_clear();
    nef_groupmsg_handle_request(stream_of(), &message, request);
    ogs_sbi_request_free(request);
}

/* The answer of the MBSF to the request that the NEF made last */
static void mbsf_answers(int status, const char *location, const char *body)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();
    nef_res_t *res = mbsf.res;

    ogs_assert(response);
    ogs_assert(res);
    response->status = status;
    if (location)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_LOCATION, location);
    if (body) {
        response->http.content = ogs_strdup(body);
        response->http.content_length = strlen(body);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }
    sent_clear();
    nef_groupmsg_handle_response(res, stream_of(), response);
    ogs_sbi_response_free(response);
}

/* The answer of the MBSTF to the request that the NEF made last (status 0: it did not answer) */
static void mbstf_answers(int status)
{
    ogs_sbi_client_cb_f cb = mbstf.cb;
    void *data = mbstf.data;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(cb);
    if (status) {
        response = ogs_sbi_response_new();
        ogs_assert(response);
        response->status = status;
    }
    mbstf.cb = NULL;
    sent_clear();
    cb(status ? OGS_OK : OGS_ERROR, response, data);        /* the callback frees the response */
}

#define AF_REQUEST "{\"afId\":\"af-1\",\"extGroupId\":\"extgid-1@example.com\",\"payload\":\"aGVsbG8=\"," \
    "\"mbsServArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}," \
    "\"startTime\":\"2030-01-01T10:00:00Z\",\"endTime\":\"2030-01-01T11:00:00Z\",\"notifUri\":\"http://af.example/n\"}"

#define US_URI      "http://mbsf.test/nmbsf-mbs-us/v1/mbs-user-services/us-1"
#define ING_URI     "http://mbsf.test/nmbsf-mbs-ud-ingest/v1/mbs-ing-sessions/ing-1"
#define SUB_URI     "http://mbsf.test/nmbsf-mbs-ud-ingest/v1/subscriptions/sub-1"
#define BASE_URI    "http://127.77.0.18:9000/ingest/"

/* The ingest session the MBSF created, with the object ingest base URI it names (none when \p base is NULL) */
static char *ingest_answer(const char *base)
{
    return ogs_msprintf("{\"mbsIngSessionId\":\"ing-1\",\"mbsUserServId\":\"us-1\",\"mbsDisSessInfos\":{\"%s\":{"
            "\"objDistrInfo\":{\"operatingMode\":\"SINGLE\",\"objAcqMethod\":\"PUSH\"%s%s%s}}}}",
            nef_gm_dist_key(), base ? ",\"objIngUri\":\"" : "", base ? base : "", base ? "\"" : "");
}

/* A delivery is created up to the point where the MBSF answered to the creation of the ingest session */
static nef_res_t *create_to_ingest(const char *base)
{
    char *answer = ingest_answer(base);
    nef_res_t *res = NULL;

    mbsf_clear();
    mbstf_clear();
    af_request("POST", NULL, AF_REQUEST);
    CHECK(mbsf.requests == 1);
    res = mbsf.res;
    mbsf_answers(201, US_URI, "{\"mbsUserServId\":\"us-1\"}");
    mbsf_answers(201, ING_URI, answer);
    ogs_free(answer);
    return res;
}

/* The delivery is created, with the object pushed (the MBSTF accepted it) */
static nef_res_t *create_pushed(void)
{
    nef_res_t *res = create_to_ingest(BASE_URI);

    mbstf_answers(201);
    mbsf_answers(201, SUB_URI, NULL);
    return res;
}

static bool has(const char *text, const char *part)
{
    return text && strstr(text, part) != NULL;
}

static int num_deliveries(void)
{
    return ogs_list_count(&nef_self()->res_list[NEF_RES_GROUP_MSG]);
}

/*
 * The NEF with nef.group_msg_delivery.object_acquisition push gives the MBSF an ingest session of the push of the object, without the
 * object ingest base URI, which the MBSF gives in its answer; it has no object server.
 * TS 26.502 V19.6.0 clause B.2.2: “Object acquisition method is set to Push.”
 * TS 29.580 V19.6.0 clause 6.2.6.2.5: “When the "objAcqMethod" attribute is set to "PUSH", this attribute may be provided by the MBSF in the response to the creation and/or update/modification request of the corresponding MBS User Data Ingest Session.”
 */
static void test_283906f6a4d0_ingest_session_of_a_push(void)
{
    nef_res_t *res = NULL;
    char *answer = NULL;

    CHECK(nef_group_msg_configured());
    mbsf_clear();
    mbstf_clear();
    af_request("POST", NULL, AF_REQUEST);
    res = mbsf.res;
    CHECK(res != NULL);
    CHECK_INT(1, mbsf.requests);
    CHECK_INT(0, sent.answers);
    mbsf_answers(201, US_URI, "{\"mbsUserServId\":\"us-1\"}");
    CHECK_INT(2, mbsf.requests);
    CHECK_STR("POST", mbsf.method);
    CHECK(has(mbsf.body, "\"objAcqMethod\":\"PUSH\""));
    CHECK(!has(mbsf.body, "objIngUri"));
    CHECK(!has(mbsf.body, "\"PULL\""));
    CHECK_INT(0, mbstf.requests);

    /* clean up: the delivery goes away with the failure of the push */
    answer = ingest_answer(BASE_URI);
    mbsf_answers(201, ING_URI, answer);
    ogs_free(answer);
    CHECK_INT(1, mbstf.requests);
    mbstf_answers(500);
    mbsf_answers(204, NULL, NULL);
    mbsf_answers(204, NULL, NULL);
    CHECK_INT(0, num_deliveries());
}

/*
 * The object, the payload of the AF, goes to the MBSTF with HTTP PUT at the object ingest base URI that the MBSF named, and the
 * subscription to the status of the ingest session is made once the MBSTF has it; the AF is answered with the delivery then.
 * TS 26.502 V19.6.0 clause B.2.2: “Figure B.2.2-1 illustrates a setup in which the MBS Application Provider (AF/AS) pushes objects directly into the MBSTF at Nmb8 using HTTP PUT.”
 * TS 26.502 V19.6.0 clause B.2.2: “Object ingest base URL (assigned by the MBSF) contains the base URL at the MBSTF to which objects are published.”
 */
static void test_283906f6a4d0_9aa424005c3b_b35c0f92370d_the_payload_is_put_at_the_ingest_base_uri(void)
{
    nef_res_t *res = create_to_ingest(BASE_URI);
    char *expected = NULL;

    CHECK_INT(1, mbstf.requests);
    CHECK_STR("PUT", mbstf.method);
    expected = ogs_msprintf("%s%s", BASE_URI, res->res_id);
    CHECK_STR(expected, mbstf.uri);
    ogs_free(expected);
    CHECK_STR("hello", mbstf.body);
    CHECK_STR("application/octet-stream", mbstf.content_type);
    /* the AF waits and the MBSF has no subscription request yet */
    CHECK_INT(0, sent.answers);
    CHECK_INT(2, mbsf.requests);

    mbstf_answers(200);
    CHECK_INT(3, mbsf.requests);
    CHECK_STR("POST", mbsf.method);
    CHECK(has(mbsf.body, "mbsIngSessionId"));
    CHECK_INT(0, sent.answers);
    mbsf_answers(201, SUB_URI, NULL);
    CHECK_INT(1, sent.answers);
    CHECK_INT(201, sent.status);
    CHECK(sent.location != NULL);
    CHECK_INT(1, num_deliveries());

    /* the base URI without its last slash gets one */
    af_request("DELETE", res->res_id, NULL);
    mbstf_answers(200);
    mbsf_answers(204, NULL, NULL);
    mbsf_answers(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK_INT(0, num_deliveries());

    res = create_to_ingest("http://127.77.0.18:9000/ingest");
    expected = ogs_msprintf("http://127.77.0.18:9000/ingest/%s", res->res_id);
    CHECK_STR(expected, mbstf.uri);
    ogs_free(expected);
    mbstf_answers(200);
    mbsf_answers(201, SUB_URI, NULL);
    af_request("DELETE", res->res_id, NULL);
    mbstf_answers(200);
    mbsf_answers(204, NULL, NULL);
    mbsf_answers(204, NULL, NULL);
    CHECK_INT(0, num_deliveries());
}

/*
 * When the MBSTF does not take the object, or does not answer, the AF is answered 502 and what was created at the MBSF is deleted, the
 * ingest session first; when the MBSF names no object ingest base URI there is nothing to push to and the delivery fails the same way.
 * TS 26.502 V19.6.0 clause B.2.2: “Object ingest base URL (assigned by the MBSF) contains the base URL at the MBSTF to which objects are published.”
 */
static void test_283906f6a4d0_a_push_that_fails_fails_the_delivery(void)
{
    nef_res_t *res = NULL;

    /* the MBSTF refuses */
    create_to_ingest(BASE_URI);
    CHECK_INT(1, mbstf.requests);
    mbstf_answers(500);
    CHECK_INT(1, sent.answers);
    CHECK_INT(502, sent.status);
    CHECK_STR("DELETE", mbsf.method);
    CHECK(has(mbsf.uri, "sessions/ing-1"));
    CHECK_INT(1, mbstf.requests);              /* an object that was not taken is not cancelled */
    mbsf_answers(204, NULL, NULL);
    CHECK(has(mbsf.uri, "mbs-user-services/us-1"));
    mbsf_answers(204, NULL, NULL);
    CHECK_INT(0, num_deliveries());

    /* the MBSTF does not answer */
    create_to_ingest(BASE_URI);
    mbstf_answers(0);
    CHECK_INT(502, sent.status);
    mbsf_answers(204, NULL, NULL);
    mbsf_answers(204, NULL, NULL);
    CHECK_INT(0, num_deliveries());

    /* the MBSF names no base URI */
    res = create_to_ingest(NULL);
    CHECK(res != NULL);
    CHECK_INT(0, mbstf.requests);
    CHECK_INT(1, sent.answers);
    CHECK_INT(502, sent.status);
    CHECK_STR("DELETE", mbsf.method);
    mbsf_answers(204, NULL, NULL);
    mbsf_answers(204, NULL, NULL);
    CHECK_INT(0, num_deliveries());
}

/*
 * The AF deletes the delivery: the NEF cancels the object at the MBSTF with HTTP DELETE of the URL it pushed it to, before the ingest
 * session and the MBS User Service are deleted at the MBSF; the cancellation is optional, so that the MBSTF does not answer to it, or
 * refuses it, does not stop the deletion.
 * TS 23.247 V19.3.0 clause 7.5.3: “If the NEF pushed the file previously to the MBSTF, the NEF may send HTTP DELETE to the MBSTF to cancel the file delivery.”
 */
static void test_283906f6a4d0_the_deletion_cancels_the_pushed_object(void)
{
    nef_res_t *res = create_pushed();
    char *expected = ogs_msprintf("%s%s", BASE_URI, res->res_id), *id = ogs_strdup(res->res_id);
    int before = 0;

    CHECK_INT(201, sent.status);
    before = mbsf.requests;
    af_request("DELETE", id, NULL);
    CHECK_INT(2, mbstf.requests);
    CHECK_STR("DELETE", mbstf.method);
    CHECK_STR(expected, mbstf.uri);
    CHECK(mbstf.body == NULL);
    /* nothing goes to the MBSF and nothing to the AF until the MBSTF has answered */
    CHECK_INT(before, mbsf.requests);
    CHECK_INT(0, sent.answers);
    mbstf_answers(204);
    CHECK_INT(before + 1, mbsf.requests);
    CHECK_STR("DELETE", mbsf.method);
    CHECK(has(mbsf.uri, "sessions/ing-1"));
    CHECK_INT(0, sent.answers);
    mbsf_answers(204, NULL, NULL);
    CHECK(has(mbsf.uri, "mbs-user-services/us-1"));
    mbsf_answers(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK_INT(0, num_deliveries());
    ogs_free(id);

    /* the MBSTF has no such object any more */
    res = create_pushed();
    id = ogs_strdup(res->res_id);
    af_request("DELETE", id, NULL);
    mbstf_answers(404);
    CHECK_STR("DELETE", mbsf.method);
    CHECK(has(mbsf.uri, "sessions/ing-1"));
    mbsf_answers(204, NULL, NULL);
    mbsf_answers(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK_INT(0, num_deliveries());
    ogs_free(id);

    /* the MBSTF does not answer */
    res = create_pushed();
    id = ogs_strdup(res->res_id);
    af_request("DELETE", id, NULL);
    mbstf_answers(0);
    CHECK(has(mbsf.uri, "sessions/ing-1"));
    mbsf_answers(204, NULL, NULL);
    mbsf_answers(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK_INT(0, num_deliveries());
    ogs_free(id);

    /* a delivery that is being cancelled takes no other operation */
    res = create_pushed();
    id = ogs_strdup(res->res_id);
    af_request("DELETE", id, NULL);
    af_request("DELETE", id, NULL);
    CHECK_INT(503, sent.status);
    mbstf_answers(200);
    mbsf_answers(204, NULL, NULL);
    mbsf_answers(204, NULL, NULL);
    CHECK_INT(0, num_deliveries());
    ogs_free(id);
    ogs_free(expected);
}

/*
 * The AF changes the payload of a delivery whose object was pushed: the NEF pushes the new object to the same URL, and the MBSF has
 * nothing to change.
 * TS 23.247 V19.3.0 clause 7.5.2: “If the NEF pushes the updated file to the MBSTF, step 4 to step 5 can be skipped.”
 * TS 23.247 V19.3.0 clause 7.5.2: “The NEF pushes the update file to the MBSTF or the MBSTF pulls the updated file from the NEF.”
 */
static void test_283906f6a4d0_a_new_payload_is_pushed_to_the_same_url(void)
{
    nef_res_t *res = create_pushed();
    char *id = ogs_strdup(res->res_id), *expected = ogs_msprintf("%s%s", BASE_URI, id);
    int before = mbsf.requests;

    af_request("PATCH", id, "{\"payload\":\"d29ybGQ=\"}");
    CHECK_INT(200, sent.status);
    CHECK_INT(before, mbsf.requests);
    CHECK_INT(2, mbstf.requests);
    CHECK_STR("PUT", mbstf.method);
    CHECK_STR(expected, mbstf.uri);
    CHECK_STR("world", mbstf.body);
    mbstf_answers(200);

    /* a change that is not of the payload does not push anything */
    af_request("PATCH", id, "{\"notifUri\":\"http://af.example/n2\"}");
    CHECK_INT(200, sent.status);
    CHECK_INT(2, mbstf.requests);

    af_request("DELETE", id, NULL);
    CHECK_STR(expected, mbstf.uri);
    mbstf_answers(200);
    mbsf_answers(204, NULL, NULL);
    mbsf_answers(204, NULL, NULL);
    CHECK_INT(0, num_deliveries());
    ogs_free(id);
    ogs_free(expected);
}

/*
 * A delivery that does not come about after the object was pushed (the subscription to the status of the ingest session is refused)
 * takes the object back from the MBSTF as well.
 * TS 23.247 V19.3.0 clause 7.5.3: “If the NEF pushed the file previously to the MBSTF, the NEF may send HTTP DELETE to the MBSTF to cancel the file delivery.”
 */
static void test_283906f6a4d0_a_delivery_that_fails_after_the_push_cancels_it(void)
{
    nef_res_t *res = create_to_ingest(BASE_URI);
    char *expected = ogs_msprintf("%s%s", BASE_URI, res->res_id);

    mbstf_answers(200);
    mbsf_answers(500, NULL, NULL);
    CHECK_INT(2, mbstf.requests);
    CHECK_STR("DELETE", mbstf.method);
    CHECK_STR(expected, mbstf.uri);
    ogs_free(expected);
    mbsf_answers(204, NULL, NULL);
    mbsf_answers(204, NULL, NULL);
    CHECK_INT(0, num_deliveries());
}

/*
 * With the pull of the object (the default) nothing changes: the ingest session names the object base of the NEF, the MBSTF is not
 * sent anything, and the NEF has to have an object server to serve the deliveries.
 * TS 29.580 V19.6.0 clause 6.2.6.2.5: “When the "objAcqMethod" attribute is set to "PULL", this attribute may be provided by the AF during the creation and/or update/modification of the corresponding MBS User Data Ingest Session.”
 */
static void test_283906f6a4d0_the_pull_is_unchanged(void)
{
    nef_group_msg_conf_t *conf = &nef_self()->group_msg;
    nef_res_t *res = NULL;

    conf->push_objects = false;
    CHECK(!nef_group_msg_configured());
    af_request("POST", NULL, AF_REQUEST);
    CHECK_INT(501, sent.status);

    conf->object_address = ogs_strdup("127.77.0.17");
    conf->object_port = 7778;
    CHECK(nef_group_msg_configured());
    mbsf_clear();
    mbstf_clear();
    af_request("POST", NULL, AF_REQUEST);
    res = mbsf.res;
    mbsf_answers(201, US_URI, "{\"mbsUserServId\":\"us-1\"}");
    CHECK(has(mbsf.body, "\"objAcqMethod\":\"PULL\""));
    CHECK(has(mbsf.body, "\"objIngUri\":\"http://127.77.0.17:7778/"));
    mbsf_answers(201, ING_URI, "{\"mbsIngSessionId\":\"ing-1\"}");
    CHECK_INT(0, mbstf.requests);
    CHECK(has(mbsf.body, "mbsIngSessionId"));
    mbsf_answers(201, SUB_URI, NULL);
    CHECK_INT(201, sent.status);
    af_request("DELETE", res->res_id, NULL);
    CHECK_INT(0, mbstf.requests);
    CHECK(has(mbsf.uri, "sessions/ing-1"));
    mbsf_answers(204, NULL, NULL);
    mbsf_answers(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK_INT(0, num_deliveries());

    ogs_free(conf->object_address);
    conf->object_address = NULL;
    conf->object_port = 0;
    conf->push_objects = true;
    CHECK(nef_group_msg_configured());
}

int main(void)
{
    if (nef_setup() != OGS_OK) {
        fprintf(stderr, "setup failed\n");
        return 2;
    }

    test_283906f6a4d0_ingest_session_of_a_push();
    test_283906f6a4d0_9aa424005c3b_b35c0f92370d_the_payload_is_put_at_the_ingest_base_uri();
    test_283906f6a4d0_a_push_that_fails_fails_the_delivery();
    test_283906f6a4d0_the_deletion_cancels_the_pushed_object();
    test_283906f6a4d0_a_new_payload_is_pushed_to_the_same_url();
    test_283906f6a4d0_a_delivery_that_fails_after_the_push_cancels_it();
    test_283906f6a4d0_the_pull_is_unchanged();

    printf("nef-groupmsg-push: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
