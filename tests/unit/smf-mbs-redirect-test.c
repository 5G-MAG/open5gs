/*
 * Unit tests of the redirection (307 Temporary Redirect, 308 Permanent Redirect) of the MB-SMF (src/smf/mbs-redirect.c): the
 * StatusNotify that the subscriber of an MBS status subscription answers with a redirection is sent again to the URI it gives.
 * What the MB-SMF would send is caught at ogs_sbi_send_request_to_client(); the answers are made here.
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
#include "mbs-redirect.h"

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
    (void)client;
    if (num_sent < MAX_SENT) {
        sent[num_sent].uri = request->h.uri ? ogs_strdup(request->h.uri) : NULL;
        sent[num_sent].content = request->http.content ? ogs_strdup(request->http.content) : NULL;
        sent[num_sent].cb = client_cb;
        sent[num_sent].data = data;
        num_sent++;
    }
    return true;
}

static void sent_clear(void)
{
    int i;

    for (i = 0; i < num_sent; i++) {
        ogs_free(sent[i].uri);
        ogs_free(sent[i].content);
    }
    memset(sent, 0, sizeof(sent));
    num_sent = 0;
}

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

    target = smf_mbs_redirect_target_uri(NOTIFY_URI, 307, "http://127.0.91.51:9100/moved", NULL, 0, &permanent);
    CHECK_STR("http://127.0.91.51:9100/moved", target);
    CHECK(!permanent);
    ogs_free(target);

    target = smf_mbs_redirect_target_uri(NOTIFY_URI, 308, "http://127.0.91.51:9100/moved", NULL, 0, &permanent);
    CHECK_STR("http://127.0.91.51:9100/moved", target);
    CHECK(permanent);
    ogs_free(target);

    /* a reference to a path stays on the origin of the request */
    target = smf_mbs_redirect_target_uri(NOTIFY_URI, 307, "/other", NULL, 0, &permanent);
    CHECK_STR("http://127.0.91.50:9000/other", target);
    ogs_free(target);

    /* the SCP redirection: the apiRoot of the SCP, the path and the query of the request, the Location ignored, never permanent */
    target = smf_mbs_redirect_target_uri(NOTIFY_URI "/x?y=1", 308, "http://ignored.example/z", scp, strlen(scp), &permanent);
    CHECK_STR("http://scp2.example:7777/notify/x?y=1", target);
    CHECK(!permanent);
    ogs_free(target);

    /* no answer to follow */
    CHECK(smf_mbs_redirect_target_uri(NOTIFY_URI, 204, "http://127.0.91.51:9100/moved", NULL, 0, &permanent) == NULL);
    CHECK(smf_mbs_redirect_target_uri(NOTIFY_URI, 307, NULL, NULL, 0, &permanent) == NULL);
    CHECK(smf_mbs_redirect_target_uri(NOTIFY_URI, 307, "ftp://127.0.91.51/moved", NULL, 0, &permanent) == NULL);
    CHECK(smf_mbs_redirect_target_uri(NOTIFY_URI, 307, "//other.example/moved", NULL, 0, &permanent) == NULL);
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

    sent_clear();
    printf("smf-mbs-redirect: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
