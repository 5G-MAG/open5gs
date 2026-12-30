/*
 * Unit tests of how the MB-SMF reaches the PCF of an MBS session (src/smf/mbs-pcf.c): discovered at the NRF, or locally configured
 * (smf.mbsPolicyControl.selection and uri), and of the retrieval of the Individual MBS Policy resource. The requests that would go
 * to a peer are caught at the SBI client; no peer is needed.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-pcf-local`. A test carries the board
 * case ids of the sentences it checks in its name.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "smf-sm.h"
#include "sbi-path.h"
#include "mbs-pcf.h"
#include "mbs-pcc.h"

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
    char dir[] = "/tmp/smf-mbs-pcf-local-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "smf-mbs-pcf-local", "-c", path, NULL };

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
    return OGS_OK;
}

/* What the SBI client was asked to send */
#define MAX_SENT 8
static struct {
    char *method;
    char *service;
    char *policy_id;
    char *operation;
    char *content;
    uint16_t port;
} sent[MAX_SENT];
static int num_sent;

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data);

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    (void)client_cb;
    (void)data;
    if (num_sent < MAX_SENT) {
        sent[num_sent].method = request->h.method ? ogs_strdup(request->h.method) : NULL;
        sent[num_sent].service = request->h.service.name ? ogs_strdup(request->h.service.name) : NULL;
        sent[num_sent].policy_id = request->h.resource.component[1] ? ogs_strdup(request->h.resource.component[1]) : NULL;
        sent[num_sent].operation = request->h.resource.component[2] ? ogs_strdup(request->h.resource.component[2]) : NULL;
        sent[num_sent].content = request->http.content ? ogs_strdup(request->http.content) : NULL;
        if (client)
            sent[num_sent].port = client->fqdn_port ? client->fqdn_port : (client->addr ? OGS_PORT(client->addr) : 0);
        num_sent++;
    }
    return true;
}

/* The stream of the request of the consumer, and the answer that the MB-SMF gives on it */
typedef struct fake_stream_s {
    ogs_sbi_stream_common_t common;     /* must come first: the SBI code reads the stream as this */
    bool open;
    int status;
    char *title;
    char *cause;
} fake_stream_t;

static fake_stream_t fake_streams[8];
static int num_fake_streams;

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);

static fake_stream_t *new_stream(void)
{
    fake_stream_t *stream = &fake_streams[num_fake_streams];

    ogs_assert(num_fake_streams < 8);
    memset(stream, 0, sizeof(*stream));
    stream->common.id = ++num_fake_streams;
    stream->common.server = ogs_list_first(&ogs_sbi_self()->server_list);
    stream->open = true;
    return stream;
}

ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream)
{
    return ((fake_stream_t *)stream)->common.id;
}

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    if (id < 1 || id > (ogs_pool_id_t)num_fake_streams || !fake_streams[id - 1].open)
        return NULL;
    return &fake_streams[id - 1];
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    fake_stream_t *s = (fake_stream_t *)stream;

    (void)message;
    (void)detail;
    s->open = false;
    s->status = status;
    s->title = title ? ogs_strdup(title) : NULL;
    s->cause = cause ? ogs_strdup(cause) : NULL;
    return true;
}

static void sent_clear(void)
{
    int i;

    for (i = 0; i < num_sent; i++) {
        if (sent[i].method) ogs_free(sent[i].method);
        if (sent[i].service) ogs_free(sent[i].service);
        if (sent[i].policy_id) ogs_free(sent[i].policy_id);
        if (sent[i].operation) ogs_free(sent[i].operation);
        if (sent[i].content) ogs_free(sent[i].content);
    }
    memset(sent, 0, sizeof(sent));
    num_sent = 0;
}

/* An MBS session that has an MBS Policy Association at the PCF and a failure to report, whose report is sent to the PCF */
static smf_mbs_sess_t *session_with_policy(void)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    smf_mbs_sess_t *mbs_sess;

    ogs_free(expiration);
    if (!tmgi) return NULL;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    if (!mbs_sess) return NULL;
    mbs_sess->pcf_policy_id = ogs_strdup("pol-1");
    return mbs_sess;
}

static void queue_report(smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_mbs_error_report_t *report = ogs_calloc(1, sizeof(*report));
    OpenAPI_mbs_report_t *item = ogs_calloc(1, sizeof(*item));

    item->failure_code = OpenAPI_mbs_failure_code_NF_MALFUNCTION;
    report->mbs_reports = OpenAPI_list_create();
    OpenAPI_list_add(report->mbs_reports, item);
    smf_mbs_pcf_report_queue(mbs_sess, report);
}

/* Sends the pending report of the session to the PCF and gives what the SBI client was asked to send first */
static bool send_report(smf_mbs_sess_t *mbs_sess)
{
    sent_clear();
    queue_report(mbs_sess);
    smf_mbs_pcf_report_flush(mbs_sess);
    return num_sent > 0;
}

/*
 * TS 29.513 V19.7.0 clause 8.6.1: “In addition, PCF information may also be locally configured in the MB-SMF.” (case c9adc933e81e)
 */
static void test_c9adc933e81e_the_pcf_is_locally_configured(void)
{
    smf_mbs_sess_t *mbs_sess = session_with_policy();

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    /* what is not acceptable stops the configuration load, and changes nothing */
    CHECK(!smf_mbs_pcf_configure_local("local", NULL));
    CHECK(!smf_mbs_pcf_configure_local("local", "pcf.example"));
    CHECK(!smf_mbs_pcf_configure_local("elsewhere", "http://127.0.0.1:7791"));
    CHECK(!smf_mbs_pcf_configure_local("nrf,local", "http://127.0.0.1:7791"));
    CHECK(!smf_mbs_pcf_configure_local("", NULL));

    /* the apiRoot of the PCF is the operator's: the request goes there, with no discovery */
    CHECK(smf_mbs_pcf_configure_local("local", "http://127.0.0.1:7791"));
    CHECK(send_report(mbs_sess));
    CHECK_STR("POST", sent[0].method);
    CHECK_STR("npcf-mbspolicycontrol", sent[0].service);
    CHECK_STR("pol-1", sent[0].policy_id);
    CHECK_STR("update", sent[0].operation);
    CHECK(sent[0].port == 7791);
    CHECK(num_sent == 1);
    mbs_sess->pcf_pending = 0;

    /* with nrf, or without the key, the PCF is discovered, as before: nothing goes to the PCF of the operator */
    CHECK(smf_mbs_pcf_configure_local("nrf", NULL));
    send_report(mbs_sess);
    {
        int i;

        for (i = 0; i < num_sent; i++)
            CHECK(sent[i].port != 7791);
    }
    sent_clear();
    smf_mbs_sess_release(mbs_sess);
}

/* The Individual MBS Policy of the PCF, with a decision that has two rules of two QoS: it answers a retrieval */
#define GET_ANSWER_JSON \
    "{\"mbsPolicyCtxtData\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"001\"," \
    "\"mnc\":\"01\"}}}},\"mbsPolicies\":{\"mbsPccRules\":{" \
    "\"rule-1\":{\"mbsPccRuleId\":\"rule-1\",\"precedence\":20,\"refMbsQosDec\":[\"qos-1\"]}}," \
    "\"mbsQosDecs\":{\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":9}}}}"

static void answer_with(smf_mbs_sess_t *mbs_sess, smf_mbs_pcf_op_e op, int status, const char *json_text)
{
    ogs_sbi_message_t recvmsg;
    cJSON *json = json_text ? cJSON_Parse(json_text) : NULL;

    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.res_status = status;
    if (json) {
        recvmsg.MbsPolicyData = OpenAPI_mbs_policy_data_parseFromJSON(json);
        cJSON_Delete(json);
    }
    smf_mbs_pcf_handle_response(mbs_sess, (int)op, &recvmsg);
    if (recvmsg.MbsPolicyData)
        OpenAPI_mbs_policy_data_free(recvmsg.MbsPolicyData);
}

/*
 * TS 29.537 V19.4.0 clause 6.1.3.3.3.1: “This method enables an NF service consumer (e.g. MB-SMF) to retrieve an existing "Individual MBS Policy" resource at the PCF.” (case c64f90fdfbb2)
 */
static void test_c64f90fdfbb2_the_mb_smf_retrieves_the_individual_mbs_policy(void)
{
    smf_mbs_sess_t *mbs_sess = session_with_policy();

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    CHECK(smf_mbs_pcf_configure_local("local", "http://127.0.0.1:7791"));

    /* GET of the resource of the association, with neither a body nor an operation name */
    sent_clear();
    CHECK(smf_mbs_pcf_retrieve_send(mbs_sess));
    CHECK(num_sent == 1);
    CHECK_STR("GET", sent[0].method);
    CHECK_STR("npcf-mbspolicycontrol", sent[0].service);
    CHECK_STR("pol-1", sent[0].policy_id);
    CHECK(sent[0].operation == NULL);
    CHECK(sent[0].content == NULL);
    CHECK(sent[0].port == 7791);
    /* one exchange with the PCF at a time */
    CHECK(!smf_mbs_pcf_retrieve_send(mbs_sess));
    CHECK(num_sent == 1);

    /* the policy decision that the PCF returns is the one now in force */
    CHECK(!smf_mbs_pcc_active(mbs_sess));
    answer_with(mbs_sess, SMF_MBS_PCF_OP_GET, 200, GET_ANSWER_JSON);
    CHECK(mbs_sess->pcf_pending == SMF_MBS_PCF_OP_NONE);
    CHECK(smf_mbs_pcc_active(mbs_sess));

    /* an answer that is not 200 changes nothing and ends the exchange */
    CHECK(smf_mbs_pcf_retrieve_send(mbs_sess));
    answer_with(mbs_sess, SMF_MBS_PCF_OP_GET, 404, NULL);
    CHECK(mbs_sess->pcf_pending == SMF_MBS_PCF_OP_NONE);
    CHECK(smf_mbs_pcc_active(mbs_sess));

    /* an MBS session without an MBS Policy Association has nothing to retrieve */
    ogs_free(mbs_sess->pcf_policy_id);
    mbs_sess->pcf_policy_id = NULL;
    sent_clear();
    CHECK(!smf_mbs_pcf_retrieve_send(mbs_sess));
    CHECK(num_sent == 0);
    CHECK(smf_mbs_pcf_configure_local("nrf", NULL));
    smf_mbs_sess_release(mbs_sess);
}

/*
 * TS 29.537 V19.4.0 clause 6.1.3.3.3.1: “This method enables an NF service consumer (e.g. MB-SMF) to retrieve an existing "Individual MBS Policy" resource at the PCF.” (case c64f90fdfbb2)
 */
static void test_c64f90fdfbb2_the_retrieval_after_a_timeout_is_configured(void)
{
    smf_mbs_sess_t *mbs_sess = session_with_policy();
    int i;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(smf_mbs_pcf_configure_local("local", "http://127.0.0.1:7791"));

    /* what is not true or false is not acceptable, and changes nothing */
    CHECK(!smf_mbs_pcf_configure_retrieve("sometimes"));
    CHECK(!smf_mbs_pcf_configure_retrieve(""));

    /* by default the MB-SMF does not retrieve: the report that the PCF did not answer is left as before */
    CHECK(smf_mbs_pcf_configure_retrieve(NULL));
    CHECK(send_report(mbs_sess));
    smf_mbs_pcf_timeout(mbs_sess->id, mbs_sess->pcf_serial);
    CHECK(mbs_sess->pcf_pending == SMF_MBS_PCF_OP_NONE);
    CHECK(num_sent == 1);

    /* configured, the MB-SMF retrieves the policy after the exchange of an Update or an error report timed out: it does not
     * know what the PCF did with it */
    CHECK(smf_mbs_pcf_configure_retrieve("true"));
    CHECK(send_report(mbs_sess));
    smf_mbs_pcf_timeout(mbs_sess->id, mbs_sess->pcf_serial);
    CHECK(num_sent == 2);
    CHECK_STR("update", sent[0].operation);
    CHECK_STR("GET", sent[1].method);
    CHECK_STR("pol-1", sent[1].policy_id);
    CHECK(mbs_sess->pcf_pending == SMF_MBS_PCF_OP_GET);

    /* the retrieval that is not answered is not repeated */
    smf_mbs_pcf_timeout(mbs_sess->id, mbs_sess->pcf_serial);
    CHECK(num_sent == 2);
    CHECK(mbs_sess->pcf_pending == SMF_MBS_PCF_OP_NONE);

    /* the same for an Update that the PCF did not answer in time */
    sent_clear();
    mbs_sess->pcf_pending = SMF_MBS_PCF_OP_UPDATE;
    smf_mbs_pcf_timeout(mbs_sess->id, mbs_sess->pcf_serial);
    CHECK(num_sent == 1);
    CHECK_STR("GET", sent[0].method);
    CHECK(mbs_sess->pcf_pending == SMF_MBS_PCF_OP_GET);
    smf_mbs_pcf_timeout(mbs_sess->id, mbs_sess->pcf_serial);
    CHECK(mbs_sess->pcf_pending == SMF_MBS_PCF_OP_NONE);

    /* the answer to the Update that arrives is not mistaken for the retrieval */
    CHECK(send_report(mbs_sess));
    i = num_sent;
    answer_with(mbs_sess, SMF_MBS_PCF_OP_GET, 200, GET_ANSWER_JSON);
    CHECK(num_sent == i);
    CHECK(mbs_sess->pcf_pending == SMF_MBS_PCF_OP_REPORT);

    CHECK(smf_mbs_pcf_configure_retrieve(NULL));
    CHECK(smf_mbs_pcf_configure_local("nrf", NULL));
    sent_clear();
    smf_mbs_sess_release(mbs_sess);
}

/*
 * TS 29.500 V19.7.1 clause 5.2.7.2: “Protocol and application errors common to several 5GC SBI API specifications for which the NF shall include in the HTTP response content a "ProblemDetails" data structure or application specific error data structure with the "cause" attribute indicating corresponding error are listed in table 5.2.7.2-1.” The table lists TARGET_NF_NOT_REACHABLE with 504 Gateway Timeout (case c589b1b78d9e).
 */
static void test_c589b1b78d9e_the_504_for_a_pcf_that_does_not_answer_names_its_cause(void)
{
    smf_mbs_sess_t *mbs_sess;
    fake_stream_t *stream;

    /* the Create of the MBS session: the PCF gives no answer in time */
    mbs_sess = session_with_policy();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(smf_mbs_pcf_configure_local("local", "http://127.0.0.1:7791"));
    stream = new_stream();
    sent_clear();
    CHECK(smf_mbs_pcf_create_send(mbs_sess, (ogs_sbi_stream_t *)stream));
    CHECK(num_sent == 1);
    smf_mbs_pcf_timeout(mbs_sess->id, mbs_sess->pcf_serial);
    CHECK(stream->status == OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT);
    CHECK_STR("TARGET_NF_NOT_REACHABLE", stream->cause);

    /* the Update of the MBS session: the same */
    mbs_sess = session_with_policy();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    stream = new_stream();
    mbs_sess->pcf_pending = SMF_MBS_PCF_OP_UPDATE;
    mbs_sess->pcf_stream_id = ogs_sbi_id_from_stream((ogs_sbi_stream_t *)stream);
    smf_mbs_pcf_timeout(mbs_sess->id, mbs_sess->pcf_serial);
    CHECK(stream->status == OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT);
    CHECK_STR("TARGET_NF_NOT_REACHABLE", stream->cause);
    smf_mbs_sess_release(mbs_sess);

    /* no PCF can be reached for the Create: the request cannot be sent */
    mbs_sess = session_with_policy();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(smf_mbs_pcf_configure_local("nrf", NULL));
    stream = new_stream();
    if (!smf_mbs_pcf_create_send(mbs_sess, (ogs_sbi_stream_t *)stream)) {
        CHECK(stream->status == OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT);
        CHECK_STR("TARGET_NF_NOT_REACHABLE", stream->cause);
    }
    smf_mbs_sess_release(mbs_sess);
    sent_clear();
}

/* What the MB-SMF gave to ogs_sbi_server_send_response for the consumer of the MBS session */
static struct {
    int answers;
    int status;
    char *content;
    char *content_type;
} problem_reply;

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *type = ogs_sbi_header_get(response->http.headers, OGS_SBI_CONTENT_TYPE);

    (void)stream;
    if (problem_reply.content) ogs_free(problem_reply.content);
    if (problem_reply.content_type) ogs_free(problem_reply.content_type);
    memset(&problem_reply, 0, sizeof(problem_reply));
    problem_reply.answers = 1;
    problem_reply.status = response->status;
    if (response->http.content) problem_reply.content = ogs_strdup(response->http.content);
    if (type) problem_reply.content_type = ogs_strdup(type);
    ogs_sbi_response_free(response);
    return true;
}

/*
 * TS 29.532 V19.3.0 Table 6.2.6.2.23-1: “accMbsServiceInfo | AcceptableMbsServInfo | O | 0..1 | MBS Service Information that can be accepted by the PCF |” (case cecd130bb1fb)
 * The rejection that the MB-SMF sends to its consumer when the PCF did not authorize the service information carries what the PCF
 * can accept: the ProblemDetails has the status and the cause and the accMbsServiceInfo member, with the AcceptableMbsServInfo of
 * the PCF as it came, and the content type of a problem.
 */
static void test_cecd130bb1fb_the_rejection_carries_the_acceptable_service_information_of_the_pcf(void)
{
    smf_mbs_pcf_answer_t answer;
    cJSON *acceptable = cJSON_Parse("{\"accMaxMbsBw\":\"1000000 bps\"}"), *json, *member;
    int dummy_stream = 0;

    memset(&answer, 0, sizeof(answer));
    answer.outcome = SMF_MBS_PCF_OUTCOME_REJECT;
    answer.status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
    answer.cause = "MBS_SERVICE_INFO_NOT_AUTHORIZED";
    answer.title = "Forbidden";
    memset(&problem_reply, 0, sizeof(problem_reply));
    smf_mbs_pcf_send_error((ogs_sbi_stream_t *)&dummy_stream, &answer, "the PCF did not authorize it", acceptable);
    CHECK(problem_reply.answers == 1);
    CHECK(problem_reply.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK_STR(OGS_SBI_CONTENT_PROBLEM_TYPE, problem_reply.content_type);
    json = problem_reply.content ? cJSON_Parse(problem_reply.content) : NULL;
    CHECK(json != NULL);
    member = json ? cJSON_GetObjectItemCaseSensitive(json, "cause") : NULL;
    CHECK_STR("MBS_SERVICE_INFO_NOT_AUTHORIZED", cJSON_IsString(member) ? member->valuestring : NULL);
    member = json ? cJSON_GetObjectItemCaseSensitive(json, "accMbsServiceInfo") : NULL;
    CHECK(cJSON_IsObject(member));
    CHECK_STR("1000000 bps", member && cJSON_GetObjectItemCaseSensitive(member, "accMaxMbsBw") ?
            cJSON_GetObjectItemCaseSensitive(member, "accMaxMbsBw")->valuestring : NULL);
    if (json) cJSON_Delete(json);
    cJSON_Delete(acceptable);
}

/*
 * TS 29.513 V19.7.0 clause 8.6.1: “PCF discovery and selection functionality is implemented in the MB-SMF and follows the principles described in 3GPP TS 23.501 [2], clause 6.3.1. The MB-SMF uses the PCF services for the handling of the MBS session.” (case eb983b9789dd)
 * The MB-SMF selects the PCF of the MBS session by discovery at the NRF, the default, or by its configuration: with the PCF
 * of the operator named, the request of the PCF operation goes to its apiRoot, and a selection that cannot be used is refused.
 */
static void test_eb983b9789dd_the_mb_smf_selects_the_pcf_by_discovery_or_by_configuration(void)
{
    smf_mbs_sess_t *mbs_sess = session_with_policy();

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(!smf_mbs_pcf_configure_local("local", NULL));
    CHECK(!smf_mbs_pcf_configure_local("elsewhere", "http://127.0.0.1:7791"));
    CHECK(smf_mbs_pcf_configure_local("local", "http://127.0.0.1:7791"));
    CHECK(send_report(mbs_sess));
    CHECK_STR("npcf-mbspolicycontrol", sent[0].service);
    CHECK(sent[0].port == 7791);
    mbs_sess->pcf_pending = 0;
    CHECK(smf_mbs_pcf_configure_local("nrf", NULL));
    send_report(mbs_sess);
    {
        int i;

        for (i = 0; i < num_sent; i++)
            CHECK(sent[i].port != 7791);
    }
    sent_clear();
    smf_mbs_sess_release(mbs_sess);
}

/* The discovery of an NF at the NRF is run for real, unless a test asks for what it is given: then the SBI layer is only told to
 * discover and send, and what it was told is kept. */
static bool capture_discovery;
static struct {
    int count;
    OpenAPI_service_name_e service;
    char *method;
    char *request_service;
} discovered;

int __real_ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact);
int __wrap_ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact);

int __wrap_ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact)
{
    if (!capture_discovery)
        return __real_ogs_sbi_discover_and_send(xact);
    discovered.count++;
    discovered.service = xact->service_name;
    if (discovered.method) ogs_free(discovered.method);
    if (discovered.request_service) ogs_free(discovered.request_service);
    discovered.method = xact->request && xact->request->h.method ? ogs_strdup(xact->request->h.method) : NULL;
    discovered.request_service = xact->request && xact->request->h.service.name ?
        ogs_strdup(xact->request->h.service.name) : NULL;
    return OGS_OK;
}

static void discovered_clear(void)
{
    if (discovered.method) ogs_free(discovered.method);
    if (discovered.request_service) ogs_free(discovered.request_service);
    memset(&discovered, 0, sizeof(discovered));
}

/*
 * TS 29.513 V19.7.0 clause 8.6.1: "When the MB-SMF performs discovery and selection for an MBS session, the MB-SMF may utilize the Nnrf_NFDiscovery service of the Network Repository Function to discover the candidate PCF instance(s). In addition, PCF information may also be locally configured in the MB-SMF. The MB-SMF selects a PCF instance based on the available PCF instances (obtained from the NRF or locally configured in the MB-SMF). The following factors may be considered during the PCF selection."
 *
 * Acceptance criterion: with the PCF not locally configured, the Create of the MBS session goes through the discovery of the
 * npcf-mbspolicycontrol service at the NRF (the request is the POST of the service, not yet sent to any PCF); with the PCF locally
 * configured, no discovery is made and the request goes to the apiRoot of the operator.
 * Cases aa609daf8655 and e32459ced1bc (the PCF instance is one of those obtained from the NRF or locally configured).
 */
static void test_aa609daf8655_e32459ced1bc_the_pcf_is_discovered_at_the_nrf_or_taken_from_the_local_configuration(void)
{
    smf_mbs_sess_t *mbs_sess = session_with_policy();
    fake_stream_t *stream;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    /* selection "nrf": the discovery of the service at the NRF is what the exchange is handed to */
    CHECK(smf_mbs_pcf_configure_local("nrf", NULL));
    stream = new_stream();
    discovered_clear();
    sent_clear();
    capture_discovery = true;
    CHECK(smf_mbs_pcf_create_send(mbs_sess, (ogs_sbi_stream_t *)stream));
    capture_discovery = false;
    CHECK(discovered.count == 1);
    CHECK(discovered.service == OpenAPI_service_name_npcf_mbspolicycontrol);
    CHECK_STR("POST", discovered.method);
    CHECK_STR("npcf-mbspolicycontrol", discovered.request_service);
    /* nothing went to a PCF of the operator */
    CHECK(num_sent == 0);
    CHECK(mbs_sess->pcf_pending == SMF_MBS_PCF_OP_CREATE);
    mbs_sess->pcf_pending = SMF_MBS_PCF_OP_NONE;

    /* the PCF locally configured: no discovery, the request goes to the apiRoot of the operator */
    CHECK(smf_mbs_pcf_configure_local("local", "http://127.0.0.1:7791"));
    stream = new_stream();
    discovered_clear();
    sent_clear();
    capture_discovery = true;
    CHECK(smf_mbs_pcf_create_send(mbs_sess, (ogs_sbi_stream_t *)stream));
    capture_discovery = false;
    CHECK(discovered.count == 0);
    CHECK(num_sent == 1);
    CHECK(sent[0].port == 7791);

    CHECK(smf_mbs_pcf_configure_local("nrf", NULL));
    mbs_sess->pcf_pending = SMF_MBS_PCF_OP_NONE;
    discovered_clear();
    sent_clear();
    smf_mbs_sess_release(mbs_sess);
}

/*
 * TS 29.537 V19.3.0 clause 6.1.6.2.11: “mbsErrorReport | MbsErrorReport | O | 0..1 | Contains the reporting of MBS Policy decision level failure(s) and/or MBS PCC rule level failure(s). |” (case ffbb27bf913e)
 * TS 29.537 V19.3.0 clause 6.1.6.2.10: “mbsReports | array(MbsReport) | O | 1..N | Contains the reporting of MBS Policy decision level failure(s) and/or MBS PCC rule level failure(s). |” (case 152673357c80)
 * The error report goes to the PCF in the Update of the association, in the mbsErrorReport member, which is the only member of the
 * request, and its mbsReports member is the array of the reports (the failure code of each).
 */
static void test_ffbb27bf913e_152673357c80_the_error_report_goes_in_the_update_as_mbs_error_report_of_mbs_reports(void)
{
    smf_mbs_sess_t *mbs_sess = session_with_policy();
    cJSON *json, *report, *reports, *first;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(smf_mbs_pcf_configure_local("local", "http://127.0.0.1:7791"));
    CHECK(send_report(mbs_sess));
    CHECK_STR("POST", sent[0].method);
    CHECK_STR("update", sent[0].operation);
    json = sent[0].content ? cJSON_Parse(sent[0].content) : NULL;
    CHECK(json != NULL);
    if (json) {
        CHECK(cJSON_GetArraySize(json) == 1);
        report = cJSON_GetObjectItemCaseSensitive(json, "mbsErrorReport");
        CHECK(report != NULL && cJSON_GetArraySize(report) == 1);
        reports = cJSON_GetObjectItemCaseSensitive(report, "mbsReports");
        CHECK(cJSON_IsArray(reports) && cJSON_GetArraySize(reports) == 1);
        first = cJSON_GetArrayItem(reports, 0);
        CHECK(first != NULL && cJSON_GetObjectItemCaseSensitive(first, "failureCode") != NULL);
        CHECK(first != NULL && cJSON_GetObjectItemCaseSensitive(first, "failureCode") &&
                cJSON_IsString(cJSON_GetObjectItemCaseSensitive(first, "failureCode")) &&
                !strcmp(cJSON_GetObjectItemCaseSensitive(first, "failureCode")->valuestring, "NF_MALFUNCTION"));
        cJSON_Delete(json);
    }
    mbs_sess->pcf_pending = 0;
    sent_clear();
    CHECK(smf_mbs_pcf_configure_local("nrf", NULL));
    smf_mbs_sess_release(mbs_sess);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_c9adc933e81e_the_pcf_is_locally_configured();
    test_cecd130bb1fb_the_rejection_carries_the_acceptable_service_information_of_the_pcf();
    test_eb983b9789dd_the_mb_smf_selects_the_pcf_by_discovery_or_by_configuration();
    test_aa609daf8655_e32459ced1bc_the_pcf_is_discovered_at_the_nrf_or_taken_from_the_local_configuration();
    test_c64f90fdfbb2_the_mb_smf_retrieves_the_individual_mbs_policy();
    test_c64f90fdfbb2_the_retrieval_after_a_timeout_is_configured();
    test_c589b1b78d9e_the_504_for_a_pcf_that_does_not_answer_names_its_cause();
    test_ffbb27bf913e_152673357c80_the_error_report_goes_in_the_update_as_mbs_error_report_of_mbs_reports();

    printf("smf-mbs-pcf-local: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
