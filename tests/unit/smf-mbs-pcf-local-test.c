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

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_c9adc933e81e_the_pcf_is_locally_configured();
    test_c64f90fdfbb2_the_mb_smf_retrieves_the_individual_mbs_policy();
    test_c64f90fdfbb2_the_retrieval_after_a_timeout_is_configured();
    test_c589b1b78d9e_the_504_for_a_pcf_that_does_not_answer_names_its_cause();

    printf("smf-mbs-pcf-local: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
