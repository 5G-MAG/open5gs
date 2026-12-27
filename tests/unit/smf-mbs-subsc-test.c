/*
 * Unit tests of the status subscription of the MB-SMF (src/smf/mbs-subsc.c): the StatusSubscribe handler is called
 * with a fake stream, the answer it gives is read back, and the notifications it would send are caught.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-subsc`.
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
    char dir[] = "/tmp/smf-mbs-subsc-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-mbs-subsc", "-c", path, NULL };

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
 * What the handlers send is caught: the answer on the fake stream, and the notifications to the subscribers.
 */
typedef struct answer_s {
    bool answered;
    int status;
    char *content;
    char *location;
    char *title;
    char *detail;
    char *cause;
    char *param;
} answer_t;

static answer_t answer;
static int fake_stream;     /* only its address is used */

static void answer_clear(void)
{
    ogs_free(answer.content);
    ogs_free(answer.location);
    ogs_free(answer.title);
    ogs_free(answer.detail);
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
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    ogs_hash_t *headers = response->http.headers;
    const char *location = headers ? ogs_hash_get(headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING) : NULL;

    (void)stream;
    answer_clear();
    answer.answered = true;
    answer.status = response->status;
    if (response->http.content) {
        answer.content = ogs_malloc(response->http.content_length + 1);
        memcpy(answer.content, response->http.content, response->http.content_length);
        answer.content[response->http.content_length] = '\0';
    }
    if (location)
        answer.location = ogs_strdup(location);
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)stream;
    (void)message;
    answer_clear();
    answer.answered = true;
    answer.status = status;
    answer.title = title ? ogs_strdup(title) : NULL;
    answer.detail = detail ? ogs_strdup(detail) : NULL;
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

#define MAX_NOTIFIED 16
static struct {
    char *uri;
    char *content;
} notified[MAX_NOTIFIED];
static int num_notified;

static void notified_clear(void)
{
    int i;

    for (i = 0; i < num_notified; i++) {
        ogs_free(notified[i].uri);
        ogs_free(notified[i].content);
    }
    num_notified = 0;
}

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    (void)client;
    (void)client_cb;
    (void)data;
    if (num_notified < MAX_NOTIFIED) {
        notified[num_notified].uri = request->h.uri ? ogs_strdup(request->h.uri) : NULL;
        notified[num_notified].content = request->http.content ? ogs_strdup(request->http.content) : NULL;
        num_notified++;
    }
    return true;
}

/* The JSON of what the handler answered, or NULL */
static cJSON *answer_json(void)
{
    return answer.content ? cJSON_Parse(answer.content) : NULL;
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

static ogs_ssm_t *ssm_v6(const char *dest, const char *src)
{
    ogs_ssm_t *ssm = ogs_calloc(1, sizeof(*ssm));

    inet_pton(AF_INET6, dest, ssm->dest_ip_addr.addr6);
    ssm->dest_ip_addr.ipv6 = 1;
    ssm->dest_ip_addr.len = OGS_IPV6_LEN;
    inet_pton(AF_INET6, src, ssm->src_ip_addr.addr6);
    ssm->src_ip_addr.ipv6 = 1;
    ssm->src_ip_addr.len = OGS_IPV6_LEN;
    return ssm;
}

static ogs_tmgi_t *tmgi_new(void)
{
    char *expiration = smf_tmgi_gen_expiration_time(3600);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);

    ogs_free(expiration);
    return tmgi;
}

/* The StatusSubscribe request the handler gets: the MBS session ID given, the Area Session ID if has_area, and
 * the events listed; the answer is left in the global answer. */
static void subscribe(OpenAPI_mbs_session_id_t *id, bool has_area, int area_session_id,
        const OpenAPI_mbs_session_event_type_e *events, int num_events)
{
    OpenAPI_list_t *list = OpenAPI_list_create();
    OpenAPI_mbs_session_subscription_t *subscription;
    OpenAPI_status_subscribe_req_data_t *data;
    ogs_sbi_message_t message;
    int i;

    for (i = 0; i < num_events; i++)
        OpenAPI_list_add(list, OpenAPI_mbs_session_event_create(events[i]));
    subscription = OpenAPI_mbs_session_subscription_create(false, id, has_area, area_session_id, list,
            ogs_strdup("http://127.0.91.50:9000/notify"), NULL, NULL, NULL, NULL);
    data = OpenAPI_status_subscribe_req_data_create(subscription);
    memset(&message, 0, sizeof(message));
    message.StatusSubscribeReqData = data;

    answer_clear();
    smf_nmbsmf_handle_status_subscribe((ogs_sbi_stream_t *)&fake_stream, &message);

    OpenAPI_status_subscribe_req_data_free(data);
}

static const OpenAPI_mbs_session_event_type_e delivery_status[] = {
    OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS
};

static OpenAPI_mbs_session_id_t *id_by_ssm(ogs_ssm_t *ssm)
{
    return OpenAPI_mbs_session_id_create(NULL, ogs_sbi_build_ssm(ssm), NULL);
}

/* The subscriptions the handler made are removed, for the next case */
static void subscriptions_remove(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_subsc_remove_all(mbs_sess);
}

/* Case 3e0298f30dc0.
 * TS 29.571 V19.8.0 clause 5.9.4.1: “Source specific IP multicast address identifying the MBS session (NOTE)”
 * TS 29.571 V19.8.0 clause 5.9.4.1: “NOTE: At least one of the tmgi IE and ssm IE shall be present.”
 * TS 29.532 V19.3.0 clause 5.3.2.6.2: “the MBS Session ID (source specific IP multicast address or TMGI);”
 * A subscription made with the SSM alone, the identity a multicast MBS session was created with, finds the session,
 * and the answer carries the SSM. */
static void test_3e0298f30dc0_subscription_by_ssm(void)
{
    ogs_tmgi_t *tmgi = tmgi_new();
    ogs_ssm_t *ssm4 = ssm_v4("232.9.9.9", "10.9.9.1");
    ogs_ssm_t *ssm6 = ssm_v6("ff3e::9", "2001:db8::1");
    ogs_ssm_t *lookup, *other;
    smf_mbs_sess_t *sess4, *sess6;
    smf_mbs_sess_create_result_e result;
    cJSON *json, *subscription, *id, *ssm, *dest;

    CHECK(tmgi != NULL);
    if (!tmgi) return;
    sess4 = smf_mbs_sess_create(tmgi, true, ssm4, "MULTICAST", NULL, NULL, false, &result);
    CHECK(sess4 != NULL && result == SMF_MBS_SESS_CREATE_OK);
    tmgi = tmgi_new();
    sess6 = smf_mbs_sess_create(tmgi, true, ssm6, "MULTICAST", NULL, NULL, false, &result);
    CHECK(sess6 != NULL && result == SMF_MBS_SESS_CREATE_OK);
    if (!sess4 || !sess6) return;

    /* an IPv4 SSM alone finds the session: 201 Created, and the answer names the session by its SSM */
    lookup = ssm_v4("232.9.9.9", "10.9.9.1");
    subscribe(id_by_ssm(lookup), false, 0, delivery_status, 1);
    CHECK(answer.answered && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(answer.location != NULL);
    json = answer_json();
    CHECK(json != NULL);
    subscription = json ? cJSON_GetObjectItemCaseSensitive(json, "subscription") : NULL;
    id = subscription ? cJSON_GetObjectItemCaseSensitive(subscription, "mbsSessionId") : NULL;
    ssm = id ? cJSON_GetObjectItemCaseSensitive(id, "ssm") : NULL;
    dest = ssm ? cJSON_GetObjectItemCaseSensitive(ssm, "destIpAddr") : NULL;
    CHECK(dest != NULL);
    if (dest) {
        cJSON *v4 = cJSON_GetObjectItemCaseSensitive(dest, "ipv4Addr");

        CHECK(v4 && v4->valuestring && strcmp(v4->valuestring, "232.9.9.9") == 0);
    }
    if (json) cJSON_Delete(json);
    ogs_free(lookup);
    subscriptions_remove(sess4);

    /* an IPv6 SSM too */
    lookup = ssm_v6("ff3e::9", "2001:db8::1");
    subscribe(id_by_ssm(lookup), false, 0, delivery_status, 1);
    CHECK(answer.answered && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    ogs_free(lookup);
    subscriptions_remove(sess6);

    /* an SSM that no MBS session has is an unknown MBS session, as is the group of the session with another source */
    other = ssm_v4("232.9.9.10", "10.9.9.1");
    subscribe(id_by_ssm(other), false, 0, delivery_status, 1);
    CHECK(answer.answered && answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_MBS_SESSION", answer.cause);
    ogs_free(other);
    other = ssm_v4("232.9.9.9", "10.9.9.2");
    subscribe(id_by_ssm(other), false, 0, delivery_status, 1);
    CHECK(answer.answered && answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK_STR("UNKNOWN_MBS_SESSION", answer.cause);
    ogs_free(other);

    smf_mbs_sess_release(sess4);
    smf_mbs_sess_release(sess6);
}

/* The MbsSessionId of the answers of the MB-SMF for a session, as JSON text */
static char *session_id_text(smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_mbs_session_id_t *id = smf_mbs_session_id_build(mbs_sess);
    cJSON *json = id ? OpenAPI_mbs_session_id_convertToJSON(id) : NULL;
    char *text = json ? cJSON_PrintUnformatted(json) : NULL;

    if (json) cJSON_Delete(json);
    if (id) OpenAPI_mbs_session_id_free(id);
    return text;
}

/* Case c9f5ab4b3c91, the MB-SMF part (the consumer part is in rt-5gc-service-consumers).
 * TS 29.571 V19.8.0 clause 5.9.4.6: “MBS session identifier (TMGI and/or SSM, and NID for an SNPN) (NOTE 1)”
 * TS 29.571 V19.8.0 clause 5.9.4.1: “Network Identity used together with the TMGI to identify an MBS session in an SNPN”
 * TS 23.247 V19.3.0 clause 6.5.1: “In 5GS internal signalling the PLMN ID, included in TMGI, is complemented with the NID to identify an SNPN.”
 * The NID of an MBS session of an SNPN is kept whatever the identity the session was created with, and the answers of the
 * MB-SMF carry it: with the TMGI, and for a session identified by its SSM with the TMGI of the session too. A session of
 * a PLMN has none, and its answer is as before. */
static void test_c9f5ab4b3c91_nid_of_an_ssm_session(void)
{
    ogs_tmgi_t *tmgi_ssm = tmgi_new(), *tmgi_plain = tmgi_new(), *tmgi_plmn = tmgi_new();
    ogs_ssm_t *ssm = ssm_v4("232.7.7.7", "10.7.7.1"), *ssm_plmn = ssm_v4("232.7.7.8", "10.7.7.1");
    smf_mbs_sess_t *by_ssm, *by_tmgi, *plmn;
    smf_mbs_sess_create_result_e result;
    char *text;
    cJSON *json, *subscription, *id, *nid;

    CHECK(tmgi_ssm && tmgi_plain && tmgi_plmn);
    if (!tmgi_ssm || !tmgi_plain || !tmgi_plmn) return;
    by_ssm = smf_mbs_sess_create(tmgi_ssm, true, ssm, "MULTICAST", NULL, NULL, false, &result);
    by_tmgi = smf_mbs_sess_create(tmgi_plain, true, NULL, "BROADCAST", NULL, NULL, false, &result);
    plmn = smf_mbs_sess_create(tmgi_plmn, true, ssm_plmn, "MULTICAST", NULL, NULL, false, &result);
    CHECK(by_ssm && by_tmgi && plmn);
    if (!by_ssm || !by_tmgi || !plmn) return;

    /* the NID of the request is kept for a session identified by its SSM as for one identified by its TMGI */
    smf_mbs_sess_assign_nid(by_ssm, "123456789AB");
    smf_mbs_sess_assign_nid(by_tmgi, "123456789AB");
    CHECK(by_ssm->mbs_session_id.nid && strcmp(by_ssm->mbs_session_id.nid, "123456789AB") == 0);
    CHECK(by_tmgi->mbs_session_id.nid && strcmp(by_tmgi->mbs_session_id.nid, "123456789AB") == 0);

    /* none in the request: the NID of this MB-SMF, and none when it is in a PLMN */
    smf_mbs_sess_assign_nid(plmn, NULL);
    CHECK(plmn->mbs_session_id.nid == NULL);
    smf_self()->nid = ogs_strdup("0A0B0C0D0E0");
    {
        smf_mbs_sess_t *own = plmn;

        smf_mbs_sess_assign_nid(own, NULL);
        CHECK(own->mbs_session_id.nid && strcmp(own->mbs_session_id.nid, "0A0B0C0D0E0") == 0);
        ogs_free(own->mbs_session_id.nid);
        own->mbs_session_id.nid = NULL;
    }
    ogs_free(smf_self()->nid);
    smf_self()->nid = NULL;

    /* the MbsSessionId of the answers */
    text = session_id_text(by_ssm);
    CHECK(text && strstr(text, "\"ssm\"") && strstr(text, "\"nid\":\"123456789AB\"") && strstr(text, "\"tmgi\""));
    ogs_free(text);
    text = session_id_text(by_tmgi);
    CHECK(text && strstr(text, "\"tmgi\"") && strstr(text, "\"nid\":\"123456789AB\"") && !strstr(text, "\"ssm\""));
    ogs_free(text);
    text = session_id_text(plmn);
    CHECK(text && strstr(text, "\"ssm\"") && !strstr(text, "\"nid\"") && !strstr(text, "\"tmgi\""));
    ogs_free(text);

    /* and the answer to a subscription by the SSM names the NID too */
    subscribe(id_by_ssm(ssm), false, 0, delivery_status, 1);
    CHECK(answer.answered && answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    json = answer_json();
    subscription = json ? cJSON_GetObjectItemCaseSensitive(json, "subscription") : NULL;
    id = subscription ? cJSON_GetObjectItemCaseSensitive(subscription, "mbsSessionId") : NULL;
    nid = id ? cJSON_GetObjectItemCaseSensitive(id, "nid") : NULL;
    CHECK(nid && nid->valuestring && strcmp(nid->valuestring, "123456789AB") == 0);
    if (json) cJSON_Delete(json);
    subscriptions_remove(by_ssm);

    smf_mbs_sess_release(by_ssm);
    smf_mbs_sess_release(by_tmgi);
    smf_mbs_sess_release(plmn);
}

#define CAUSE_MANDATORY_IE_MISSING "MANDATORY_IE_MISSING"
#define PARAM_EVENT_LIST "/subscription/eventList"
#define PARAM_MBS_SESSION_ID "/subscription/mbsSessionId"

/* Case c589b1b78d9e: a mandatory IE that is missing is MANDATORY_IE_MISSING, and the IE is in invalidParams.
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “A mandatory IE (within the JSON body or within the variable part of an "apiSpecificResourceUriPart" or within an HTTP header), or conditional IE but mandatory required, for an HTTP method is not included in the request.”
 * TS 29.571 V19.8.0 table 5.2.4.6-1: “If the invalid parameter is an attribute in a JSON body, this IE shall contain the attribute's name and shall be encoded as a JSON Pointer.” */
static void test_c589b1b78d9e_a_missing_ie_of_the_status_subscribe_is_named(void)
{
    ogs_ssm_t *ssm = ssm_v4("232.9.9.9", "10.9.9.1");

    /* no event to subscribe to */
    subscribe(id_by_ssm(ssm), false, 0, delivery_status, 0);
    CHECK(answer.answered && answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR(CAUSE_MANDATORY_IE_MISSING, answer.cause);
    CHECK_STR(PARAM_EVENT_LIST, answer.param);

    /* no MBS session ID */
    subscribe(NULL, false, 0, delivery_status, 1);
    CHECK(answer.answered && answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR(CAUSE_MANDATORY_IE_MISSING, answer.cause);
    CHECK_STR(PARAM_MBS_SESSION_ID, answer.param);

    ogs_free(ssm);
    answer_clear();
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_3e0298f30dc0_subscription_by_ssm();
    test_c9f5ab4b3c91_nid_of_an_ssm_session();
    test_c589b1b78d9e_a_missing_ie_of_the_status_subscribe_is_named();

    notified_clear();
    answer_clear();
    printf("smf-mbs-subsc: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
