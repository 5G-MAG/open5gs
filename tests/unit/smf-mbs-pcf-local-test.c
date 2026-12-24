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

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_c9adc933e81e_the_pcf_is_locally_configured();

    printf("smf-mbs-pcf-local: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
