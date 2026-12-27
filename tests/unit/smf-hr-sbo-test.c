/*
 * Unit test of case 80ca162fb2a4, the HRSBOM part: the V-SMF that supports HR-SBO sets the HRSBOM flag for the V-UPF acting as Local PSA in the
 * VPLMN when the PDU session works in HR-SBO mode (src/smf/hr-sbo.c, n4-build.c). The V-SMF asks the H-SMF to authorize the breakout when the AMF
 * allows it; the PDU session works in HR-SBO mode when the H-SMF authorized it.
 *
 * TS 29.244 V19.6.0 clause 7.5.4.1: “HRSBOM (HR-SBO Mode): the V-SMF shall set this flag to the V-UPF acting as Local PSA in the VPLMN, if the V-SMF supports HR-SBO and if the PDU session is working in HB-SBO mode.”
 * TS 29.244 V19.6.0 clause 7.5.2.1: “HRSBOM (HR-SBO Mode): the V-SMF shall set this flag to the V-UPF acting as Local PSA in the VPLMN, if the V-SMF supports HR-SBO and if the PDU session is working in HB-SBO mode.”
 * TS 29.502 V19.8.0 clause 6.1.6.2.10: "The absence of this IE shall indicate that the HR-SBO is not allowed."
 *
 * This file is self-contained (its own main): `meson test smf-hr-sbo`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "metrics.h"
#include "n4-build.h"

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
    "    - 8.8.8.8\n"
    "  hrSbo: true\n"
    "  hrSboAuthorize: true\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-hr-sbo-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-hr-sbo", "-c", path, NULL };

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

    {
        ogs_socknode_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_list);
        if (!node) return OGS_ERROR;
        ogs_pfcp_self()->pfcp_addr = node->addr;
    }
    return OGS_OK;
}

static ogs_pfcp_node_t upf_node;
static int ue_counter;

static smf_sess_t *make_session(void)
{
    char supi[32];
    smf_ue_t *ue = NULL;
    smf_sess_t *sess = NULL;
    smf_bearer_t *qos_flow = NULL;

    snprintf(supi, sizeof(supi), "imsi-00101%010d", ++ue_counter);
    ue = smf_ue_add_by_supi(supi);
    ogs_assert(ue);
    sess = smf_sess_add_by_psi(ue, 5);
    ogs_assert(sess);
    sess->session.name = ogs_strdup("internet");
    sess->session.session_type = OGS_PDU_SESSION_TYPE_IPV4;
    ogs_assert(smf_sess_set_ue_ip(sess) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    sess->s_nssai.sst = 1;
    memset(&upf_node, 0, sizeof(upf_node));
    sess->pfcp_node = &upf_node;
    qos_flow = smf_qos_flow_add(sess);
    ogs_assert(qos_flow);
    qos_flow->dl_far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;
    return sess;
}

static ogs_pfcp_message_t *parse(ogs_pkbuf_t *pkbuf, uint8_t type)
{
    ogs_pfcp_header_t h;

    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.seid_presence = 1;
    h.type = type;
    h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
    return ogs_pfcp_parse_msg(pkbuf);
}

/* The flags of the Establishment Request, 0xff when there is no IE */
static int establishment_flags(smf_sess_t *sess, bool restoration)
{
    ogs_pfcp_xact_t xact;
    ogs_pfcp_message_t *message = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    int flags = 0xff;

    memset(&xact, 0, sizeof(xact));
    if (restoration)
        xact.create_flags = OGS_PFCP_CREATE_RESTORATION_INDICATION;
    pkbuf = smf_n4_build_session_establishment_request(OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE, sess, &xact);
    if (!pkbuf)
        return -1;
    message = parse(pkbuf, OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    if (message) {
        ogs_pfcp_session_establishment_request_t *req = &message->pfcp_session_establishment_request;

        if (req->pfcpsereq_flags.presence)
            flags = req->pfcpsereq_flags.u8;
        ogs_pfcp_message_free(message);
    }
    ogs_pkbuf_free(pkbuf);
    return flags;
}

/* The flags of a Modification Request that removes the PDRs of the session: 0xff when there is no IE */
static int modification_flags(smf_sess_t *sess)
{
    ogs_pfcp_xact_t xact;
    ogs_pfcp_message_t *message = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    smf_bearer_t *qos_flow = smf_default_bearer_in_sess(sess);
    int flags = 0xff;

    ogs_list_init(&sess->pdr_to_modify_list);
    ogs_list_add(&sess->pdr_to_modify_list, &qos_flow->dl_pdr->to_modify_node);
    memset(&xact, 0, sizeof(xact));
    xact.modify_flags = OGS_PFCP_MODIFY_REMOVE;
    pkbuf = smf_n4_build_pdr_to_modify_list(OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE, sess, &xact);
    if (!pkbuf)
        return -1;
    message = parse(pkbuf, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
    if (message) {
        ogs_pfcp_session_modification_request_t *req = &message->pfcp_session_modification_request;

        if (req->pfcpsmreq_flags.presence)
            flags = req->pfcpsmreq_flags.u8;
        ogs_pfcp_message_free(message);
    }
    ogs_pkbuf_free(pkbuf);
    ogs_list_init(&sess->pdr_to_modify_list);
    return flags;
}

/* The V-SMF asks the H-SMF for the authorization when it supports HR-SBO and the AMF allows the breakout */
static void test_the_v_smf_asks_for_the_authorization(void)
{
    smf_sess_t *sess = make_session();
    OpenAPI_hrsbo_info_from_vplmn_t *info = NULL;

    sess->hrsbo_allowed = true;
    info = smf_hrsbo_request_info(sess);
    CHECK(info && info->is_hrsbo_auth_req_ind && info->hrsbo_auth_req_ind);
    if (info)
        OpenAPI_hrsbo_info_from_vplmn_free(info);

    sess->hrsbo_allowed = false;
    CHECK(smf_hrsbo_request_info(sess) == NULL);

    sess->hrsbo_allowed = true;
    smf_self()->hr_sbo = false;
    CHECK(smf_hrsbo_request_info(sess) == NULL);
    smf_self()->hr_sbo = true;
}

/* The PDU session works in HR-SBO mode if the H-SMF authorized the breakout; no information is a refusal */
static void test_the_answer_of_the_h_smf_decides_the_mode(void)
{
    smf_sess_t *sess = make_session();
    OpenAPI_hrsbo_info_from_hplmn_t info;

    memset(&info, 0, sizeof(info));
    sess->hrsbo_allowed = true;

    info.is_hrsbo_auth_result = true;
    info.hrsbo_auth_result = true;
    smf_hrsbo_handle_answer(sess, &info);
    CHECK(sess->hr_sbo_mode);

    info.hrsbo_auth_result = false;
    smf_hrsbo_handle_answer(sess, &info);
    CHECK(!sess->hr_sbo_mode);

    info.hrsbo_auth_result = true;
    smf_hrsbo_handle_answer(sess, &info);
    CHECK(sess->hr_sbo_mode);
    smf_hrsbo_handle_answer(sess, NULL);
    CHECK(!sess->hr_sbo_mode);

    /* an SMF that does not support HR-SBO, or a session the AMF did not allow it for, is not in the mode */
    sess->hrsbo_allowed = false;
    smf_hrsbo_handle_answer(sess, &info);
    CHECK(!sess->hr_sbo_mode);
}

/* The H-SMF that supports HR-SBO answers a request with its decision; no request, or no support, no answer: HR-SBO is not allowed */
static void test_the_h_smf_answers_the_request(void)
{
    smf_sess_t *sess = make_session();
    OpenAPI_hrsbo_info_from_vplmn_t request;
    OpenAPI_hrsbo_info_from_hplmn_t *answer = NULL;

    memset(&request, 0, sizeof(request));
    request.is_hrsbo_auth_req_ind = true;
    request.hrsbo_auth_req_ind = true;

    CHECK(smf_hrsbo_answer_info(sess) == NULL);

    smf_hrsbo_handle_request(sess, &request);
    answer = smf_hrsbo_answer_info(sess);
    CHECK(answer && answer->is_hrsbo_auth_result && answer->hrsbo_auth_result);
    if (answer)
        OpenAPI_hrsbo_info_from_hplmn_free(answer);

    smf_self()->hr_sbo_authorize = false;
    answer = smf_hrsbo_answer_info(sess);
    CHECK(answer && answer->is_hrsbo_auth_result && !answer->hrsbo_auth_result);
    if (answer)
        OpenAPI_hrsbo_info_from_hplmn_free(answer);
    smf_self()->hr_sbo_authorize = true;

    smf_self()->hr_sbo = false;
    CHECK(smf_hrsbo_answer_info(sess) == NULL);
    smf_self()->hr_sbo = true;

    smf_hrsbo_handle_request(sess, NULL);
    CHECK(smf_hrsbo_answer_info(sess) == NULL);
}

/* The HRSBOM flag (bit 3 of the PFCPSEReq-Flags, bit 7 of the PFCPSMReq-Flags) is there when the session works in HR-SBO mode, and only then */
static void test_the_hrsbom_flag(void)
{
    smf_sess_t *sess = make_session();

    CHECK(establishment_flags(sess, false) == 0xff);
    CHECK(establishment_flags(sess, true) == 0x01);
    CHECK(modification_flags(sess) == 0xff);

    sess->hr_sbo_mode = true;
    CHECK(establishment_flags(sess, false) == 0x04);
    CHECK(establishment_flags(sess, true) == 0x05);
    CHECK(modification_flags(sess) == 0x40);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    CHECK(smf_self()->hr_sbo && smf_self()->hr_sbo_authorize);      /* smf.hrSbo and smf.hrSboAuthorize of the configuration */
    test_the_v_smf_asks_for_the_authorization();
    test_the_answer_of_the_h_smf_decides_the_mode();
    test_the_h_smf_answers_the_request();
    test_the_hrsbom_flag();

    printf("smf-hr-sbo: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
