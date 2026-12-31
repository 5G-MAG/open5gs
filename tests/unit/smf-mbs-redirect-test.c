/*
 * Unit tests of the redirection (307 Temporary Redirect, 308 Permanent Redirect) of the MB-SMF (src/smf/mbs-redirect.c): the
 * StatusNotify that the subscriber of an MBS status subscription answers with a redirection is sent again to the URI it gives,
 * and a request for what the MB-SMF does not hold is answered with the redirection to the other MB-SMF of the NF set when
 * smf.mbsRedirect names one. What the MB-SMF would send is caught at ogs_sbi_send_request_to_client() and at the server's
 * answer; the answers of the subscriber are made here.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-redirect`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "smf-sm.h"
#include "sbi-path.h"
#include "nmbsmf-handler.h"
#include "mbs-session-id.h"
#include "mbs-subsc.h"
#include "mbs-ctxsubsc.h"
#include "mbs-redirect.h"
#include "mbs-pcf.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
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

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n"
    "smf:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "        port: 7777\n"
    "  pfcp:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "    client:\n"
    "      upf:\n"
    "        - address: 127.0.0.7\n"
    "  gtpc:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  gtpu:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  session:\n"
    "    - subnet: 10.45.0.0/16\n"
    "      gateway: 10.45.0.1\n"
    "  dns:\n"
    "    - 8.8.8.8\n"
    "  info:\n"
    "    - s_nssai:\n"
    "        - sst: 1\n"
    "          sd: 1\n"
    "          dnn:\n"
    "            - internet\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 001\n"
    "            mnc: 01\n"
    "          tac: 1\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-mbs-redirect-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-mbs-redirect", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/smf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("smf") != OGS_OK) return OGS_ERROR;
    ogs_gtp_context_init(ogs_app()->pool.nf * OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    smf_context_init();
    if (ogs_gtp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_sbi_context_parse_config("smf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (smf_context_parse_config() != OGS_OK) return OGS_ERROR;

    {
        ogs_socknode_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_list);
        if (!node) return OGS_ERROR;
        ogs_pfcp_self()->pfcp_addr = node->addr;
    }
    return OGS_OK;
}

/*
 * What the MB-SMF sends is caught: the requests to the subscriber, with the callback and the data of each.
 */
#define MAX_SENT 8

typedef struct sent_s {
    char *uri;
    char *content;
    char *method;
    char *host;                 /* the address of the client the request went to */
    uint16_t port;
    ogs_sbi_client_cb_f cb;
    void *data;
} sent_t;

static sent_t sent[MAX_SENT];
static int num_sent;

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data);

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    if (num_sent < MAX_SENT) {
        char host[OGS_ADDRSTRLEN];

        sent[num_sent].method = request->h.method ? ogs_strdup(request->h.method) : NULL;
        sent[num_sent].host = client && client->addr ? ogs_strdup(OGS_ADDR(client->addr, host)) : NULL;
        sent[num_sent].port = client && client->addr ? OGS_PORT(client->addr) : 0;
        sent[num_sent].uri = request->h.uri ? ogs_strdup(request->h.uri) : NULL;
        sent[num_sent].content = request->http.content ? ogs_strdup(request->http.content) : NULL;
        sent[num_sent].cb = client_cb;
        sent[num_sent].data = data;
        num_sent++;
    }
    return true;
}

/* What the MB-SMF asks the discovery of the PCF to send: the request to the PCF is not built here, its builder and its state are noted */
static struct {
    int count;
    int state;
} pcf_discovered;

int __wrap_smf_sbi_old_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(smf_mbs_sess_t *mbs_sess, void *data), smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, int state,
        void *data);

int __wrap_smf_sbi_old_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(smf_mbs_sess_t *mbs_sess, void *data), smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, int state,
        void *data)
{
    (void)service_name;
    (void)build;
    (void)mbs_sess;
    (void)stream;
    (void)data;
    if (discovery_option)
        ogs_sbi_discovery_option_free(discovery_option);
    pcf_discovered.count++;
    pcf_discovered.state = state;
    return OGS_OK;
}

static void sent_clear(void)
{
    int i;

    for (i = 0; i < num_sent; i++) {
        ogs_free(sent[i].uri);
        ogs_free(sent[i].content);
        ogs_free(sent[i].method);
        ogs_free(sent[i].host);
    }
    memset(sent, 0, sizeof(sent));
    num_sent = 0;
}

/* what the server answers */
typedef struct answer_s {
    bool answered;
    int status;
    char *location;
    char *target_nf_id;
    char *cause;
    char *param;
} answer_t;

static answer_t answer;

static void answer_clear(void)
{
    ogs_free(answer.location);
    ogs_free(answer.target_nf_id);
    ogs_free(answer.cause);
    ogs_free(answer.param);
    memset(&answer, 0, sizeof(answer));
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
bool __wrap_ogs_sbi_server_send_invalid_param(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause, const char *param, const char *reason);
ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    ogs_hash_t *headers = response->http.headers;
    const char *location = headers ? ogs_sbi_header_get(headers, OGS_SBI_LOCATION) : NULL;
    const char *target = headers ? ogs_sbi_header_get(headers, OGS_SBI_CUSTOM_TARGET_NF_ID) : NULL;

    (void)stream;
    answer_clear();
    answer.answered = true;
    answer.status = response->status;
    answer.location = location ? ogs_strdup(location) : NULL;
    answer.target_nf_id = target ? ogs_strdup(target) : NULL;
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
    answer_clear();
    answer.answered = true;
    answer.status = status;
    answer.cause = cause ? ogs_strdup(cause) : NULL;
    return true;
}

bool __wrap_ogs_sbi_server_send_invalid_param(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause, const char *param, const char *reason)
{
    (void)reason;
    __wrap_ogs_sbi_server_send_error(stream, status, message, title, detail, cause);
    answer.param = param ? ogs_strdup(param) : NULL;
    return true;
}

ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream)
{
    (void)stream;
    return NULL;        /* the first server is used: no socket is open */
}

static int fake_stream;     /* only its address is used */

/* The answer of the subscriber to the notification sent last: the callback of the MB-SMF gets it, as the SBI client gives it */
static void subscriber_answers(int status, const char *location, const char *body)
{
    sent_t last = sent[num_sent - 1];
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    response->status = status;
    if (location)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_LOCATION, location);
    if (body) {
        response->http.content = ogs_strdup(body);
        response->http.content_length = strlen(body);
    }
    last.cb(OGS_OK, response, last.data);
}

static ogs_tmgi_t *tmgi_new(void)
{
    char *expiration = smf_tmgi_gen_expiration_time(3600);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);

    ogs_free(expiration);
    return tmgi;
}

static ogs_ssm_t *ssm_v4(const char *dest, const char *src)
{
    ogs_ssm_t *ssm = ogs_calloc(1, sizeof(*ssm));
    struct in_addr addr;

    inet_pton(AF_INET, dest, &addr);
    ssm->dest_ip_addr.ipv4 = 1;
    ssm->dest_ip_addr.len = OGS_IPV4_LEN;
    ssm->dest_ip_addr.addr = addr.s_addr;
    inet_pton(AF_INET, src, &addr);
    ssm->src_ip_addr.ipv4 = 1;
    ssm->src_ip_addr.len = OGS_IPV4_LEN;
    ssm->src_ip_addr.addr = addr.s_addr;
    return ssm;
}

static smf_mbs_sess_t *session_new(const char *group)
{
    smf_mbs_sess_create_result_e result;
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_create(tmgi_new(), true, ssm_v4(group, "10.9.9.1"), "MULTICAST", NULL, NULL, false,
            &result);

    CHECK(mbs_sess != NULL && result == SMF_MBS_SESS_CREATE_OK);
    return mbs_sess;
}

#define NOTIFY_URI "http://127.0.91.50:9000/notify"

/* Case 8aac76e9cada, 91d55b15a817, d2f0ecf57483 and d7dec177b1df: the target of a redirection.
 * TS 29.532 V19.3.0 clause 6.2.5.2.3.1: “A URI pointing to the endpoint of the NF service consumer to which the notification should be sent.”
 * TS 29.500 V19.7.1 clause 6.10.9.1: “the HTTP client shall ignore the information received in the Location header field if it receives a 307 Temporary Redirect or 308 Permanent Redirect response with the cause attribute set to "SCP_REDIRECTION" and including a Location header field”
 * The URI the answer gives is the target, a 308 is permanent, and an SCP redirection gives its own apiRoot with the path of the request. */
static void test_target_uri(void)
{
    bool permanent;
    char *target;
    const char *scp = "{\"cause\":\"SCP_REDIRECTION\",\"targetScp\":\"http://scp2.example:7777/\"}";

    target = ogs_sbi_redirect_target(NOTIFY_URI, 307, "http://127.0.91.51:9100/moved", NULL, 0, &permanent);
    CHECK_STR("http://127.0.91.51:9100/moved", target);
    CHECK(!permanent);
    ogs_free(target);

    target = ogs_sbi_redirect_target(NOTIFY_URI, 308, "http://127.0.91.51:9100/moved", NULL, 0, &permanent);
    CHECK_STR("http://127.0.91.51:9100/moved", target);
    CHECK(permanent);
    ogs_free(target);

    /* a reference to a path stays on the origin of the request */
    target = ogs_sbi_redirect_target(NOTIFY_URI, 307, "/other", NULL, 0, &permanent);
    CHECK_STR("http://127.0.91.50:9000/other", target);
    ogs_free(target);

    /* the SCP redirection: the apiRoot of the SCP, the path and the query of the request, the Location ignored, never permanent */
    target = ogs_sbi_redirect_target(NOTIFY_URI "/x?y=1", 308, "http://ignored.example/z", scp, strlen(scp), &permanent);
    CHECK_STR("http://scp2.example:7777/notify/x?y=1", target);
    CHECK(!permanent);
    ogs_free(target);

    /* no answer to follow */
    CHECK(ogs_sbi_redirect_target(NOTIFY_URI, 204, "http://127.0.91.51:9100/moved", NULL, 0, &permanent) == NULL);
    CHECK(ogs_sbi_redirect_target(NOTIFY_URI, 307, NULL, NULL, 0, &permanent) == NULL);
    CHECK(ogs_sbi_redirect_target(NOTIFY_URI, 307, "ftp://127.0.91.51/moved", NULL, 0, &permanent) == NULL);
    CHECK(ogs_sbi_redirect_target(NOTIFY_URI, 307, "//other.example/moved", NULL, 0, &permanent) == NULL);

    /* the URIs that a redirection can name, and the client for one (the helpers that the SMF and the PCF share in lib/sbi) */
    CHECK(ogs_sbi_uri_is_absolute_http("http://127.0.91.51:9100/moved") && ogs_sbi_uri_is_absolute_http("https://nf.example"));
    CHECK(!ogs_sbi_uri_is_absolute_http("ftp://nf.example") && !ogs_sbi_uri_is_absolute_http("http:///x") &&
            !ogs_sbi_uri_is_absolute_http("/path") && !ogs_sbi_uri_is_absolute_http(NULL));
    {
        ogs_sbi_client_t *first = ogs_sbi_client_find_or_add_by_uri("http://127.0.91.52:9101/a");

        CHECK(first != NULL);
        CHECK(ogs_sbi_client_find_or_add_by_uri("http://127.0.91.52:9101/b") == first);
        CHECK(ogs_sbi_client_find_or_add_by_uri("not a uri") == NULL);
    }
}

/* The MB-SMF notifies the subscription of \p mbs_sess, and the first request is left in sent[0] */
static smf_mbs_subsc_t *notified(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_subsc_t *subsc = smf_mbs_subsc_add(mbs_sess,
            SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS), NOTIFY_URI, "corr-1", NULL, NULL);

    CHECK(subsc != NULL);
    sent_clear();
    smf_mbs_sess_report_broadcast_delivery_status(mbs_sess, OpenAPI_broadcast_delivery_status_STARTED);
    CHECK(num_sent == 1);
    if (num_sent)
        CHECK_STR(NOTIFY_URI, sent[0].uri);
    return subsc;
}

/* Case 8aac76e9cada and d2f0ecf57483.
 * TS 29.500 V19.7.1 clause 6.10.9.1: “The HTTP client should then send the HTTP request towards the new target NF service instance using the same or a different SCP.”
 * A 307 sends the same notification to the URI of the Location, and the subscription keeps its notification URI. */
static void test_8aac76e9cada_temporary_redirect(void)
{
    smf_mbs_sess_t *mbs_sess = session_new("232.9.9.1");
    smf_mbs_subsc_t *subsc;

    if (!mbs_sess) return;
    subsc = notified(mbs_sess);
    if (!subsc || num_sent != 1) return;

    subscriber_answers(307, "http://127.0.91.51:9100/moved", NULL);
    CHECK(num_sent == 2);
    if (num_sent == 2) {
        CHECK_STR("http://127.0.91.51:9100/moved", sent[1].uri);
        CHECK(sent[0].content && sent[1].content && strcmp(sent[0].content, sent[1].content) == 0);
    }
    CHECK_STR(NOTIFY_URI, subsc->notify_uri);

    /* the redirected request is answered: nothing more is sent */
    if (num_sent == 2)
        subscriber_answers(204, NULL, NULL);
    CHECK(num_sent == 2);
    CHECK(smf_mbs_subsc_find_by_id(subsc->id) == subsc);
    smf_mbs_subsc_remove_all(mbs_sess);
}

/* Case 91d55b15a817.
 * TS 29.532 V19.3.0 clause 6.2.5.2.3.1: “Permanent redirection.”
 * A 308 sends the notification to the URI of the Location, and the next notification of the subscription goes there. */
static void test_91d55b15a817_permanent_redirect(void)
{
    smf_mbs_sess_t *mbs_sess = session_new("232.9.9.2");
    smf_mbs_subsc_t *subsc;

    if (!mbs_sess) return;
    subsc = notified(mbs_sess);
    if (!subsc || num_sent != 1) return;

    subscriber_answers(308, "http://127.0.91.52:9200/new", NULL);
    CHECK(num_sent == 2);
    if (num_sent == 2)
        CHECK_STR("http://127.0.91.52:9200/new", sent[1].uri);
    CHECK_STR("http://127.0.91.52:9200/new", subsc->notify_uri);
    if (num_sent == 2)
        subscriber_answers(204, NULL, NULL);

    sent_clear();
    smf_mbs_sess_report_broadcast_delivery_status(mbs_sess, OpenAPI_broadcast_delivery_status_TERMINATED);
    CHECK(num_sent == 1);
    if (num_sent == 1) {
        CHECK_STR("http://127.0.91.52:9200/new", sent[0].uri);
        subscriber_answers(204, NULL, NULL);
    }
    smf_mbs_subsc_remove_all(mbs_sess);
}

/* Case d7dec177b1df.
 * TS 29.532 V19.3.0 clause 6.2.5.2.3.1: “Temporary redirection.”
 * A redirection that has no Location, and a chain of redirections that does not end, are not followed: the notification is
 * answered as a failure and the subscription stays. */
static void test_d7dec177b1df_redirection_not_followed(void)
{
    smf_mbs_sess_t *mbs_sess = session_new("232.9.9.3");
    smf_mbs_subsc_t *subsc;
    int i;

    if (!mbs_sess) return;
    subsc = notified(mbs_sess);
    if (!subsc || num_sent != 1) return;

    subscriber_answers(307, NULL, NULL);
    CHECK(num_sent == 1);
    CHECK(smf_mbs_subsc_find_by_id(subsc->id) == subsc);

    smf_mbs_subsc_remove_all(mbs_sess);
    subsc = notified(mbs_sess);
    if (!subsc || num_sent != 1) return;
    for (i = 0; i < SMF_MBS_REDIRECT_MAX_HOPS + 2 && num_sent < MAX_SENT; i++) {
        int before = num_sent;

        subscriber_answers(307, "http://127.0.91.51:9100/loop", NULL);
        if (num_sent == before)
            break;
    }
    CHECK(num_sent == 1 + SMF_MBS_REDIRECT_MAX_HOPS);
    CHECK(smf_mbs_subsc_find_by_id(subsc->id) == subsc);
    smf_mbs_subsc_remove_all(mbs_sess);
}


/* The request as the dispatcher has it: the path and a query parameter; the handler gets the message of the same request */
static ogs_sbi_request_t *request_new(const char *path, const char *key, const char *val)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    request->h.uri = ogs_strdup(path);
    if (key)
        ogs_sbi_header_set(request->http.params, key, val);
    return request;
}

#define SESSION_PATH "/nmbsmf-mbs-session/v1/mbs-sessions/ref-1"

/* Case 31f79d72343c, 8ce6cfb4998a, e8b22fa52e3d, 26e9ddad4d04, 1eb16552f032, 77027199c5aa, c02fc6b74a1c, 7b89aa2d53a5 and 43aa104e4efa.
 * TS 29.500 V19.7.1 clause 6.10.9.1: “When an HTTP server or SCP redirects an HTTP request (i.e. service request or notification/callback request) to a different target NF service instance, the URI of the target NF service instance towards which the request is redirected shall be given by the Location header field of the 307 Temporary Redirect or 308 Permanent Redirect response.”
 * TS 29.500 V19.7.1 clause 6.10.9.1: “the NF (service) instance ID of the target NF (service) instance towards which the request is redirected should be indicated in the 3gpp-Sbi-Target-Nf-Id header of the 307 Temporary Redirect or 308 Permanent Redirect response”
 * Without smf.mbsRedirect nothing is redirected; what it takes is checked, then a request for what the MB-SMF does not hold gets
 * the redirection with the apiRoot of the other MB-SMF and the path and the query of the request, and a request for what it holds is
 * left to the handler, unless every request is to be redirected. */
static void test_31f79d72343c_server_redirects(void)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = request_new(SESSION_PATH, "a", "b");

    memset(&message, 0, sizeof(message));
    message.h.uri = request->h.uri;

    /* not configured: never */
    smf_mbs_redirect_reset();
    CHECK(!smf_mbs_redirect_is_enabled());
    smf_mbs_redirect_begin(request);
    answer_clear();
    CHECK(!smf_mbs_redirect_answer((ogs_sbi_stream_t *)&fake_stream, &message, false));
    CHECK(!answer.answered);

    /* what is not acceptable */
    CHECK(!smf_mbs_redirect_configure(NULL, "3f1b2c3e-0000-4000-8000-000000000014", NULL, NULL));
    CHECK(!smf_mbs_redirect_configure("ftp://127.0.0.14:7777", "3f1b2c3e-0000-4000-8000-000000000014", NULL, NULL));
    CHECK(!smf_mbs_redirect_configure("http://127.0.0.14:7777/path", "3f1b2c3e-0000-4000-8000-000000000014", NULL, NULL));
    CHECK(!smf_mbs_redirect_configure("http://127.0.0.14:7777", "3f1b2c3e-0000-4000-8000-000000000014", "309", NULL));
    CHECK(!smf_mbs_redirect_configure("http://127.0.0.14:7777", "3f1b2c3e-0000-4000-8000-000000000014", NULL, "sometimes"));
    CHECK(!smf_mbs_redirect_is_enabled());

    /* the default: 307, for what is not held */
    CHECK(smf_mbs_redirect_configure("http://127.0.0.14:7777/", "3f1b2c3e-0000-4000-8000-000000000014", NULL, NULL));
    smf_mbs_redirect_begin(request);
    CHECK(!smf_mbs_redirect_answer((ogs_sbi_stream_t *)&fake_stream, &message, true));
    CHECK(!answer.answered);
    CHECK(smf_mbs_redirect_answer((ogs_sbi_stream_t *)&fake_stream, &message, false));
    CHECK(answer.answered && answer.status == 307);
    CHECK_STR("http://127.0.0.14:7777/nmbsmf-mbs-session/v1/mbs-sessions/ref-1?a=b", answer.location);
    CHECK_STR("nfinst=3f1b2c3e-0000-4000-8000-000000000014", answer.target_nf_id);

    /* 308, and every request */
    CHECK(smf_mbs_redirect_configure("http://127.0.0.14:7777", "3f1b2c3e-0000-4000-8000-000000000014", "308", "always"));
    smf_mbs_redirect_begin(request);
    CHECK(smf_mbs_redirect_answer((ogs_sbi_stream_t *)&fake_stream, &message, true));
    CHECK(answer.answered && answer.status == 308);
    CHECK_STR("http://127.0.0.14:7777/nmbsmf-mbs-session/v1/mbs-sessions/ref-1?a=b", answer.location);
    CHECK_STR("nfinst=3f1b2c3e-0000-4000-8000-000000000014", answer.target_nf_id);

    ogs_sbi_request_free(request);
    smf_mbs_redirect_reset();
}

/* Case c1793cdb48fa: the redirection names the MB-SMF that the request is redirected to, in every case: a smf.mbsRedirect without the
 * NF instance ID of that MB-SMF is not accepted, and a redirection (307 or 308, for what is not held or for every request) always
 * has the 3gpp-Sbi-Target-Nf-Id header.
 * TS 29.532 V19.3.0 clause 6.1.10: “If an MB-SMF within an MB-SMF set redirects a service request to a different MB-SMF of the set using an 307 Temporary Redirect or 308 Permanent Redirect status code, the identity of the new MB-SMF towards which the service request is redirected shall be indicated in the 3gpp-Sbi-Target-Nf-Id header of the 307 Temporary Redirect or 308 Permanent Redirect response as specified in clause 6.10.9.1 of 3GPP TS 29.500 [4].” */
static void test_c1793cdb48fa_every_redirection_has_the_target_nf_id_header(void)
{
    static const struct { const char *status, *when; int code; } kinds[] = {
        { NULL, NULL, 307 }, { "307", NULL, 307 }, { "308", NULL, 308 }, { "308", "always", 308 }, { NULL, "always", 307 },
    };
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = request_new(SESSION_PATH, "a", "b");
    size_t i;

    memset(&message, 0, sizeof(message));
    message.h.uri = request->h.uri;

    /* a redirection that cannot name the MB-SMF is not configured, whatever else it has */
    smf_mbs_redirect_reset();
    for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
        CHECK(!smf_mbs_redirect_configure("http://127.0.0.14:7777", NULL, kinds[i].status, kinds[i].when));
    CHECK(!smf_mbs_redirect_is_enabled());

    for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        CHECK(smf_mbs_redirect_configure("http://127.0.0.14:7777", "3f1b2c3e-0000-4000-8000-000000000014", kinds[i].status, kinds[i].when));
        smf_mbs_redirect_begin(request);
        answer_clear();
        CHECK(smf_mbs_redirect_answer((ogs_sbi_stream_t *)&fake_stream, &message, false));
        CHECK(answer.answered && answer.status == kinds[i].code);
        CHECK_STR("nfinst=3f1b2c3e-0000-4000-8000-000000000014", answer.target_nf_id);
    }

    ogs_sbi_request_free(request);
    smf_mbs_redirect_reset();
    answer_clear();
}

#define MB_SMF_NF_ID "3f1b2c3e-0000-4000-8000-000000000014"
#define MB_SMF_NF_ID_UPPER "3F1B2C3E-0000-4000-8000-00000000001A"
#define TARGET_NF_ID "nfinst=" MB_SMF_NF_ID
#define MB_SMF_API_ROOT "http://127.0.0.14:7777"

/* Case 31f79d72343c: the 3gpp-Sbi-Target-Nf-Id header of the redirection has the parameter nfinst, and the NF instance ID that
 * smf.mbsRedirect gives has the form that nfinst has.
 * TS 29.500 V19.7.1 clause 5.2.3.2.13: “Sbi-Target-Nf-Id-Header = "3gpp-Sbi-Target-Nf-Id:" OWS "nfinst=" nfinst [ ";" OWS "nfservinst=" nfservinst ] OWS”
 * TS 29.500 V19.7.1 clause 5.2.3.2.13: “EXAMPLE: 3gpp-Sbi-Target-Nf-Id: nfinst=54804518-4191-46b3-955c-ac631f953ed8; nfservinst=xyz”
 * TS 29.500 V19.7.1 clause 5.2.3.2.8: “nfinst = 8HEXDIG "-" 4HEXDIG "-" 4HEXDIG "-" 4HEXDIG "-" 12HEXDIG” */
static void test_31f79d72343c_the_target_nf_id_header_has_the_nfinst_parameter(void)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = request_new(SESSION_PATH, NULL, NULL);

    memset(&message, 0, sizeof(message));
    message.h.uri = request->h.uri;

    CHECK(smf_mbs_redirect_configure(MB_SMF_API_ROOT, MB_SMF_NF_ID, NULL, NULL));
    smf_mbs_redirect_begin(request);
    answer_clear();
    CHECK(smf_mbs_redirect_answer((ogs_sbi_stream_t *)&fake_stream, &message, false));
    CHECK_STR(TARGET_NF_ID, answer.target_nf_id);

    /* the hexadecimal digits of either case */
    CHECK(smf_mbs_redirect_configure(MB_SMF_API_ROOT, MB_SMF_NF_ID_UPPER, "308", NULL));
    smf_mbs_redirect_begin(request);
    answer_clear();
    CHECK(smf_mbs_redirect_answer((ogs_sbi_stream_t *)&fake_stream, &message, false));
    CHECK_STR("nfinst=" MB_SMF_NF_ID_UPPER, answer.target_nf_id);

    /* a value that is not an NF instance ID is not acceptable, and leaves the redirection as it was */
    CHECK(!smf_mbs_redirect_configure(MB_SMF_API_ROOT, "mb-smf-2", NULL, NULL));
    CHECK(!smf_mbs_redirect_configure(MB_SMF_API_ROOT, "", NULL, NULL));
    CHECK(!smf_mbs_redirect_configure(MB_SMF_API_ROOT, TARGET_NF_ID, NULL, NULL));
    CHECK(!smf_mbs_redirect_configure(MB_SMF_API_ROOT, "3f1b2c3e-0000-4000-8000-00000000001", NULL, NULL));
    CHECK(!smf_mbs_redirect_configure(MB_SMF_API_ROOT, "3f1b2c3e-0000-4000-8000-0000000000144", NULL, NULL));
    CHECK(!smf_mbs_redirect_configure(MB_SMF_API_ROOT, "3f1b2c3e00004000800000000000001400", NULL, NULL));
    CHECK(!smf_mbs_redirect_configure(MB_SMF_API_ROOT, "3f1b2c3g-0000-4000-8000-000000000014", NULL, NULL));
    smf_mbs_redirect_begin(request);
    answer_clear();
    CHECK(smf_mbs_redirect_answer((ogs_sbi_stream_t *)&fake_stream, &message, false));
    CHECK(answer.status == 308);
    CHECK_STR("nfinst=" MB_SMF_NF_ID_UPPER, answer.target_nf_id);

    ogs_sbi_request_free(request);
    smf_mbs_redirect_reset();
    answer_clear();
}

/* Case c02fc6b74a1c and 7b89aa2d53a5: the handlers that answer 404 for a session or a TMGI that they do not hold answer the
 * redirection instead when smf.mbsRedirect is set.
 * TS 29.532 V19.3.0 clause 6.2.5.2.3.1: “Permanent redirection.”
 * A StatusSubscribe for an MBS session that is not held, and a TMGI Deallocate of a TMGI that is not held. */
static void test_c02fc6b74a1c_handlers_redirect_what_is_not_held(void)
{
    OpenAPI_mbs_session_id_t *id = OpenAPI_mbs_session_id_create(
            ogs_sbi_build_tmgi(&(ogs_tmgi_t){ .mbs_service_id = (char *)"0000ff" }), NULL, NULL);
    OpenAPI_list_t *events = OpenAPI_list_create();
    OpenAPI_mbs_session_subscription_t *subscription;
    OpenAPI_status_subscribe_req_data_t *data;
    OpenAPI_list_t *tmgi_list = OpenAPI_list_create();
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;

    /* StatusSubscribe */
    OpenAPI_list_add(events, OpenAPI_mbs_session_event_create(OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS));
    subscription = OpenAPI_mbs_session_subscription_create(false, id, false, 0, events,
            ogs_strdup("http://127.0.91.50:9000/notify"), NULL, NULL, NULL, NULL);
    data = OpenAPI_status_subscribe_req_data_create(subscription);
    memset(&message, 0, sizeof(message));
    message.StatusSubscribeReqData = data;
    message.h.uri = (char *)"/nmbsmf-mbs-session/v1/mbs-sessions/subscriptions";
    request = request_new(message.h.uri, NULL, NULL);

    smf_mbs_redirect_reset();
    answer_clear();
    smf_nmbsmf_handle_status_subscribe((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == 404);

    CHECK(smf_mbs_redirect_configure("http://127.0.0.14:7777", "3f1b2c3e-0000-4000-8000-000000000014", NULL, NULL));
    smf_mbs_redirect_begin(request);
    answer_clear();
    smf_nmbsmf_handle_status_subscribe((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == 307);
    CHECK_STR("http://127.0.0.14:7777/nmbsmf-mbs-session/v1/mbs-sessions/subscriptions", answer.location);
    OpenAPI_status_subscribe_req_data_free(data);
    ogs_sbi_request_free(request);

    /* TMGI Deallocate */
    OpenAPI_list_add(tmgi_list, OpenAPI_tmgi_create(ogs_strdup("0000fe"), OpenAPI_plmn_id_create(ogs_strdup("001"), ogs_strdup("01"))));
    memset(&message, 0, sizeof(message));
    message.param.tmgi_list = tmgi_list;
    message.h.uri = (char *)"/nmbsmf-tmgi/v1/tmgi";
    request = request_new(message.h.uri, "tmgi-list", "x");

    smf_mbs_redirect_reset();
    answer_clear();
    smf_nmbsmf_handle_tmgi_deallocate((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == 404);

    CHECK(smf_mbs_redirect_configure("http://127.0.0.14:7777", "3f1b2c3e-0000-4000-8000-000000000014", "308", NULL));
    smf_mbs_redirect_begin(request);
    answer_clear();
    smf_nmbsmf_handle_tmgi_deallocate((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == 308);
    CHECK_STR("http://127.0.0.14:7777/nmbsmf-tmgi/v1/tmgi?tmgi-list=x", answer.location);

    OpenAPI_tmgi_free(tmgi_list->first->data);
    OpenAPI_list_free(tmgi_list);
    ogs_sbi_request_free(request);
    smf_mbs_redirect_reset();
    answer_clear();
}

#define CONSUMER_NF_INSTANCE_ID "3f1b2c3e-0000-4000-8000-000000000001"
#define CONSUMER_NOTIFY_URI "http://127.0.91.52:9000/notify"

/* Case 31f79d72343c: the ContextUpdate of a multicast MBS session that the MB-SMF does not hold gets the redirection, and 404 where
 * smf.mbsRedirect is not set.
 * TS 29.532 V19.3.0 clause 6.2.3.2.4.2.2: “An alternative URI of the resource located on an alternative service instance within the same MB-SMF or MB-SMF (service) set.” */
static void test_31f79d72343c_context_update_redirects_what_is_not_held(void)
{
    OpenAPI_mbs_session_id_t *id = OpenAPI_mbs_session_id_create(
            ogs_sbi_build_tmgi(&(ogs_tmgi_t){ .mbs_service_id = (char *)"0000fd" }), NULL, NULL);
    OpenAPI_nmbsmf_context_update_req_data_t *data = OpenAPI_nmbsmf_context_update_req_data_create(
            ogs_strdup(CONSUMER_NF_INSTANCE_ID), id, false, 0, OpenAPI_context_update_action_NULL, NULL, NULL, NULL,
            false, 0);
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;

    memset(&message, 0, sizeof(message));
    message.NmbsmfContextUpdateReqData = data;
    message.h.uri = (char *)"/nmbsmf-mbs-session/v1/mbs-sessions/contexts/update";
    request = request_new(message.h.uri, NULL, NULL);

    smf_mbs_redirect_reset();
    answer_clear();
    smf_nmbsmf_handle_mbs_session_context_update((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == 404);

    CHECK(smf_mbs_redirect_configure("http://127.0.0.14:7777", "3f1b2c3e-0000-4000-8000-000000000014", NULL, NULL));
    smf_mbs_redirect_begin(request);
    answer_clear();
    smf_nmbsmf_handle_mbs_session_context_update((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == 307);
    CHECK_STR("http://127.0.0.14:7777/nmbsmf-mbs-session/v1/mbs-sessions/contexts/update", answer.location);

    OpenAPI_nmbsmf_context_update_req_data_free(data);
    ogs_sbi_request_free(request);
    smf_mbs_redirect_reset();
    answer_clear();
}

/* Cases 31f79d72343c and 8ce6cfb4998a: the ContextStatusSubscribe of the context of a multicast MBS session that the MB-SMF does not
 * hold gets the redirection, and 404 where smf.mbsRedirect is not set.
 * TS 29.532 V19.3.0 clause 6.2.3.6.3.1: “Permanent redirection.” */
static void test_31f79d72343c_context_status_subscribe_redirects_what_is_not_held(void)
{
    OpenAPI_mbs_session_id_t *id = OpenAPI_mbs_session_id_create(
            ogs_sbi_build_tmgi(&(ogs_tmgi_t){ .mbs_service_id = (char *)"0000fc" }), NULL, NULL);
    OpenAPI_list_t *events = OpenAPI_list_create();
    OpenAPI_context_status_subscription_t *subscription;
    OpenAPI_context_status_subscribe_req_data_t *data;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;

    OpenAPI_list_add(events, OpenAPI_context_status_event_create(OpenAPI_context_status_event_type_QOS_INFO, false, 0,
            OpenAPI_reporting_mode_NULL));
    subscription = OpenAPI_context_status_subscription_create(ogs_strdup(CONSUMER_NF_INSTANCE_ID), id, events,
            ogs_strdup(CONSUMER_NOTIFY_URI), NULL, NULL);
    data = OpenAPI_context_status_subscribe_req_data_create(subscription);
    memset(&message, 0, sizeof(message));
    message.ContextStatusSubscribeReqData = data;
    message.h.uri = (char *)"/nmbsmf-mbs-session/v1/mbs-sessions/contexts/subscriptions";
    request = request_new(message.h.uri, NULL, NULL);

    smf_mbs_redirect_reset();
    answer_clear();
    smf_nmbsmf_handle_context_status_subscribe((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == 404);

    CHECK(smf_mbs_redirect_configure("http://127.0.0.14:7777", "3f1b2c3e-0000-4000-8000-000000000014", "308", NULL));
    smf_mbs_redirect_begin(request);
    answer_clear();
    smf_nmbsmf_handle_context_status_subscribe((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == 308);
    CHECK_STR("http://127.0.0.14:7777/nmbsmf-mbs-session/v1/mbs-sessions/contexts/subscriptions", answer.location);

    OpenAPI_context_status_subscribe_req_data_free(data);
    ogs_sbi_request_free(request);
    smf_mbs_redirect_reset();
    answer_clear();
}

/* The answer of the PCF to a request of the MBS Policy Association, as the SMF gets it */
static void pcf_answers(smf_mbs_sess_t *mbs_sess, int op, int status, const char *location)
{
    ogs_sbi_message_t recvmsg;

    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.res_status = status;
    recvmsg.http.location = (char *)location;
    smf_mbs_pcf_handle_response(mbs_sess, op, &recvmsg);
}

/* Case e750e651a109.
 * TS 23.247 V19.3.0 clause 7.1.1.3: “The MB-SMF then repeats step 22 towards that other PCF.”
 * The PCF that does not handle the MBS Session ID answers 307 or 308 with the other PCF in the Location: the request to the PCF is sent
 * again to it (the same request), at most SMF_MBS_REDIRECT_MAX_HOPS times, and the answer of that PCF is the answer of the exchange.
 * A request that carries data of its own (the service information of an Update) is not repeated. */
static void test_e750e651a109_the_request_to_the_pcf_is_repeated_towards_the_other_pcf(void)
{
    smf_mbs_sess_t *mbs_sess = session_new("232.9.9.20");
    ogs_pool_id_t id;
    int i;

    if (!mbs_sess) return;
    id = mbs_sess->id;
    mbs_sess->pcf_policy_id = ogs_strdup("policy-1");
    memset(&pcf_discovered, 0, sizeof(pcf_discovered));
    sent_clear();

    /* the deletion of the association goes to a PCF that redirects it to the other one */
    CHECK(smf_mbs_pcf_delete_send(mbs_sess, NULL));
    CHECK(pcf_discovered.count == 1 && pcf_discovered.state == SMF_MBS_PCF_OP_DELETE && num_sent == 0);
    pcf_answers(mbs_sess, SMF_MBS_PCF_OP_DELETE, 308, "http://127.0.93.7:7001/npcf-mbspolicycontrol/v1/mbs-policies/policy-1");
    CHECK(num_sent == 1 && mbs_sess->pcf_pending == SMF_MBS_PCF_OP_DELETE);
    if (num_sent == 1) {
        CHECK_STR("DELETE", sent[0].method);
        CHECK_STR("127.0.93.7", sent[0].host);
        CHECK(sent[0].port == 7001 && sent[0].cb != NULL && sent[0].data != NULL);
    }

    /* that PCF redirects it again: followed, up to the limit */
    for (i = 1; i < SMF_MBS_REDIRECT_MAX_HOPS; i++)
        pcf_answers(mbs_sess, SMF_MBS_PCF_OP_DELETE, 307, "http://127.0.93.8:7002/npcf-mbspolicycontrol/v1/mbs-policies/policy-1");
    CHECK(num_sent == SMF_MBS_REDIRECT_MAX_HOPS && smf_mbs_sess_find_by_id(id) == mbs_sess && mbs_sess->pcf_pending == SMF_MBS_PCF_OP_DELETE);

    /* one more is the answer of the exchange, and the release of the session goes on without the association */
    pcf_answers(mbs_sess, SMF_MBS_PCF_OP_DELETE, 307, "http://127.0.93.9:7003/npcf-mbspolicycontrol/v1/mbs-policies/policy-1");
    CHECK(num_sent == SMF_MBS_REDIRECT_MAX_HOPS && smf_mbs_sess_find_by_id(id) == NULL);

    /* a redirection without a Location is not followed either */
    sent_clear();
    mbs_sess = session_new("232.9.9.21");
    if (!mbs_sess) return;
    id = mbs_sess->id;
    mbs_sess->pcf_policy_id = ogs_strdup("policy-2");
    CHECK(smf_mbs_pcf_delete_send(mbs_sess, NULL));
    pcf_answers(mbs_sess, SMF_MBS_PCF_OP_DELETE, 307, NULL);
    CHECK(num_sent == 0 && smf_mbs_sess_find_by_id(id) == NULL);
}

/* Case c589b1b78d9e: a tmgi-list of the TMGI Deallocate that is there but is not an array of TMGIs is a 400 with the cause
 * MANDATORY_QUERY_PARAM_INCORRECT naming the parameter, and not the 404 of an unknown TMGI or the cause of a list that is missing.
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “A mandatory query parameter, or a conditional query parameter but mandatory required, for an HTTP method was received in the URI with semantically incorrect value.”
 * TS 29.532 V19.3.0 clause 6.1.7.1: “Protocol errors and application errors specified in table 5.2.7.2-1 of 3GPP TS 29.500 [4] shall be supported for an HTTP method if the corresponding HTTP status codes are specified as mandatory for that HTTP method in table 5.2.7.1-1 of 3GPP TS 29.500 [4].” */
static void test_c589b1b78d9e_an_incorrect_tmgi_list_is_a_400_with_mandatory_query_param_incorrect(void)
{
    ogs_sbi_message_t message, parsed;
    ogs_sbi_request_t *request;
    OpenAPI_list_t *tmgi_list;
    static const char *const incorrect[] = {
        "{\"mbsServiceId\":\"0000fe\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}",    /* an object, not an array */
        "not json",
        "[1]",
        "[{\"mbsServiceId\":\"0000fe\"}]",                                                    /* no PLMN */
        NULL,
    };
    int i;

    /* the parser says so for a value that is not an array of Tmgi objects, and not for a good one */
    for (i = 0; incorrect[i]; i++) {
        request = request_new("/nmbsmf-tmgi/v1/tmgi", "tmgi-list", incorrect[i]);
        request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_DELETE);
        CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
        CHECK(parsed.param.tmgi_list_incorrect);
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(request);
    }
    request = request_new("/nmbsmf-tmgi/v1/tmgi", "tmgi-list", "[{\"mbsServiceId\":\"0000fe\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}]");
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_DELETE);
    CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
    CHECK(!parsed.param.tmgi_list_incorrect);
    CHECK(parsed.param.tmgi_list && parsed.param.tmgi_list->count == 1);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    /* the handler answers 400 for what the parser flagged, for an empty array and for a TMGI whose digits are not those of a TMGI */
    memset(&message, 0, sizeof(message));
    message.h.uri = (char *)"/nmbsmf-tmgi/v1/tmgi";
    message.param.tmgi_list_incorrect = true;
    smf_mbs_redirect_reset();
    answer_clear();
    smf_nmbsmf_handle_tmgi_deallocate((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == 400);
    CHECK_STR("MANDATORY_QUERY_PARAM_INCORRECT", answer.cause);
    CHECK_STR("query: tmgi-list", answer.param);

    message.param.tmgi_list_incorrect = false;
    message.param.tmgi_list = tmgi_list = OpenAPI_list_create();
    answer_clear();
    smf_nmbsmf_handle_tmgi_deallocate((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == 400);
    CHECK_STR("MANDATORY_QUERY_PARAM_INCORRECT", answer.cause);

    OpenAPI_list_add(tmgi_list, OpenAPI_tmgi_create(ogs_strdup("0000fg"), OpenAPI_plmn_id_create(ogs_strdup("001"), ogs_strdup("01"))));
    answer_clear();
    smf_nmbsmf_handle_tmgi_deallocate((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == 400);
    CHECK_STR("MANDATORY_QUERY_PARAM_INCORRECT", answer.cause);
    OpenAPI_tmgi_free(tmgi_list->first->data);
    tmgi_list->first->data = OpenAPI_tmgi_create(ogs_strdup("0000fe"), OpenAPI_plmn_id_create(ogs_strdup("00x"), ogs_strdup("01")));
    answer_clear();
    smf_nmbsmf_handle_tmgi_deallocate((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == 400);
    CHECK_STR("MANDATORY_QUERY_PARAM_INCORRECT", answer.cause);

    /* a good list of a TMGI that is not held is the 404 as before, and no list at all is the missing parameter */
    OpenAPI_tmgi_free(tmgi_list->first->data);
    tmgi_list->first->data = OpenAPI_tmgi_create(ogs_strdup("0000fe"), OpenAPI_plmn_id_create(ogs_strdup("001"), ogs_strdup("01")));
    answer_clear();
    smf_nmbsmf_handle_tmgi_deallocate((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == 404);
    OpenAPI_tmgi_free(tmgi_list->first->data);
    OpenAPI_list_free(tmgi_list);
    message.param.tmgi_list = NULL;
    answer_clear();
    smf_nmbsmf_handle_tmgi_deallocate((ogs_sbi_stream_t *)&fake_stream, &message);
    CHECK(answer.answered && answer.status == 400);
    CHECK_STR("MANDATORY_QUERY_PARAM_MISSING", answer.cause);
    answer_clear();
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_target_uri();
    test_8aac76e9cada_temporary_redirect();
    test_91d55b15a817_permanent_redirect();
    test_d7dec177b1df_redirection_not_followed();
    test_31f79d72343c_server_redirects();
    test_c1793cdb48fa_every_redirection_has_the_target_nf_id_header();
    test_31f79d72343c_the_target_nf_id_header_has_the_nfinst_parameter();
    test_c02fc6b74a1c_handlers_redirect_what_is_not_held();
    test_31f79d72343c_context_update_redirects_what_is_not_held();
    test_31f79d72343c_context_status_subscribe_redirects_what_is_not_held();
    test_e750e651a109_the_request_to_the_pcf_is_repeated_towards_the_other_pcf();
    test_c589b1b78d9e_an_incorrect_tmgi_list_is_a_400_with_mandatory_query_param_incorrect();

    sent_clear();
    answer_clear();
    printf("smf-mbs-redirect: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
