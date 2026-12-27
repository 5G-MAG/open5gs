/*
 * Unit test of what the SMF does when a UPF moves a PFCP session of a PDU session to it (cases f4e4819d6d48 and 4363529bb324): the Session Report
 * Request with the SEID field set to zero and the CP F-SEID that the previous SMF assigned (the Old CP F-SEID), and the Report Type UISR. The SMF
 * takes the control of the session over: it finds the session by the Old CP F-SEID and answers with its own CP F-SEID.
 *
 * TS 29.244 V19.6.0 clause 5.22.2: “When receiving a request from a UPF with the SEID field set to zero and CP F-SEID assigned by previous SMF, the SMF shall take over the control of the PFCP session from the previous SMF, unless it is needed to redirect the request to a different SMF (e.g. due to high load or because the corresponding session context has already been taken over by a different SMF in the same SMF set).”
 * TS 29.244 V19.6.0 clause 5.22.2: “the new PFCP entity or the new SMF answers to the UPF, including the CP F-SEID IE with the IPv4 or IPv6 address of the new entity respectively and the same or a modified SEID”
 *
 * The functions that need a peer are wrapped (ld --wrap): smf_pfcp_send_session_report_response() and its takeover form. Runs on its own with
 * `meson test smf-sset-takeover`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "metrics.h"
#include "n4-handler.h"
#include "pfcp-path.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static struct {
    int plain, takeover;
    smf_sess_t *sess;
    uint8_t cause;
} sent;

int __wrap_smf_pfcp_send_session_report_response(ogs_pfcp_xact_t *xact, smf_sess_t *sess, uint8_t cause);
int __wrap_smf_pfcp_send_session_report_response_takeover(ogs_pfcp_xact_t *xact, smf_sess_t *sess, uint8_t cause);

int __wrap_smf_pfcp_send_session_report_response(ogs_pfcp_xact_t *xact, smf_sess_t *sess, uint8_t cause)
{
    sent.plain++;
    sent.sess = sess;
    sent.cause = cause;
    return OGS_OK;
}

int __wrap_smf_pfcp_send_session_report_response_takeover(ogs_pfcp_xact_t *xact, smf_sess_t *sess, uint8_t cause)
{
    sent.takeover++;
    sent.sess = sess;
    sent.cause = cause;
    return OGS_OK;
}

static const char *test_config =
    "logger:\n"
    "  level: fatal\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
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
    "    - 8.8.8.8\n";

static int smf_context_setup(void)
{
    char dir[256];
    char path[300];
    FILE *fp;
    const char *argv[] = { "smf-sset-takeover", "-c", path, NULL };
    const char *tmp = getenv("TMPDIR");

    snprintf(dir, sizeof(dir), "%s/smf-sset-takeover-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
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
    smf_metrics_init();
    ogs_gtp_context_init(ogs_app()->pool.nf * OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    smf_context_init();
    if (ogs_gtp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_sbi_context_parse_config("smf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (smf_context_parse_config() != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_ue_pool_generate() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

static int ue_counter;
static ogs_pfcp_node_t upf_node;

static smf_sess_t *make_session(void)
{
    char supi[32];
    smf_ue_t *ue = NULL;
    smf_sess_t *sess = NULL;

    snprintf(supi, sizeof(supi), "imsi-00101%010d", ++ue_counter);
    ue = smf_ue_add_by_supi(supi);
    ogs_assert(ue);
    sess = smf_sess_add_by_psi(ue, 5);
    ogs_assert(sess);
    sess->session.name = ogs_strdup("internet");
    sess->session.session_type = OGS_PDU_SESSION_TYPE_IPV4;
    sess->upf_n4_seid = 0x1234;
    memset(&upf_node, 0, sizeof(upf_node));
    sess->pfcp_node = &upf_node;
    return sess;
}

/* the Old CP F-SEID of the request: the SEID of the session and the address of the previous SMF */
static void give_old_cp_f_seid(ogs_pfcp_session_report_request_t *req, ogs_pfcp_f_seid_t *f_seid, uint64_t seid)
{
    memset(f_seid, 0, sizeof(*f_seid));
    f_seid->ipv4 = 1;
    f_seid->seid = htobe64(seid);
    f_seid->addr = inet_addr("127.0.0.5");
    req->old_cp_f_seid.presence = 1;
    req->old_cp_f_seid.data = f_seid;
    req->old_cp_f_seid.len = 1 + sizeof(uint64_t) + OGS_IPV4_LEN;
}

static void test_the_session_is_found_by_the_old_cp_f_seid(void)
{
    smf_sess_t *sess = make_session();
    ogs_pfcp_session_report_request_t req;
    ogs_pfcp_f_seid_t f_seid;

    memset(&req, 0, sizeof(req));
    CHECK(smf_n4_find_session_to_take_over(&req) == NULL);          /* no Old CP F-SEID: no takeover */
    give_old_cp_f_seid(&req, &f_seid, sess->smf_n4_seid);
    CHECK(smf_n4_find_session_to_take_over(&req) == sess);
    give_old_cp_f_seid(&req, &f_seid, sess->smf_n4_seid + 1000);
    CHECK(smf_n4_find_session_to_take_over(&req) == NULL);          /* the session is not of this SMF */
}

static void test_the_smf_answers_the_move_with_its_cp_f_seid(void)
{
    smf_sess_t *sess = make_session();
    ogs_pfcp_session_report_request_t req;
    ogs_pfcp_f_seid_t f_seid;
    ogs_pfcp_report_type_t type;
    uint8_t cause;

    memset(&req, 0, sizeof(req));
    memset(&type, 0, sizeof(type));
    type.up_initiated_session_request = 1;
    req.report_type.presence = 1;
    req.report_type.u8 = type.value;
    give_old_cp_f_seid(&req, &f_seid, sess->smf_n4_seid);

    memset(&sent, 0, sizeof(sent));
    cause = smf_n4_handle_session_report_request(sess, (ogs_pfcp_xact_t *)&sent, &req);
    CHECK(cause == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(sent.takeover == 1 && sent.plain == 0);
    CHECK(sent.sess == sess && sent.cause == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
}

static void test_a_report_that_is_no_move_is_answered_as_before(void)
{
    smf_sess_t *sess = make_session();
    ogs_pfcp_session_report_request_t req;
    ogs_pfcp_report_type_t type;

    memset(&req, 0, sizeof(req));
    memset(&type, 0, sizeof(type));
    type.usage_report = 1;
    req.report_type.presence = 1;
    req.report_type.u8 = type.value;

    memset(&sent, 0, sizeof(sent));
    CHECK(smf_n4_handle_session_report_request(sess, (ogs_pfcp_xact_t *)&sent, &req) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(sent.plain == 1 && sent.takeover == 0);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_the_session_is_found_by_the_old_cp_f_seid();
    test_the_smf_answers_the_move_with_its_cp_f_seid();
    test_a_report_that_is_no_move_is_answered_as_before();

    printf("smf-sset-takeover: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
