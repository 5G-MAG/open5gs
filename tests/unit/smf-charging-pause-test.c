/*
 * Unit test of case 80ca162fb2a4, the RUMUC part: the SMF Pause of Charging of a PDU session at the SMF that anchors it (src/smf/charging-pause.c).
 * The charging is paused when downlink data arrives for a PDU session that has no N3 tunnel and the operator's policy (smf.pauseOfCharging) is
 * to pause: the UP function stops the usage measurement of the URRs for charging (the SUMPC flag). The SMF receiving an UpdateSMContext request
 * unpauses it: the UP function resumes the measurement (the RUMUC flag).
 *
 * TS 29.244 V19.6.0 clause 7.5.4.1: “RUMUC (Resume Usage Measurement to Un-pause Charging): the CP function, e.g. PGW-C or (H-)SMF, shall set this flag if the usage measurement for the URRs which are applicable for charging (i.e. with the "ASPOC" flag set to "1") shall be resumed in the UP function.”
 * TS 23.502 V19.9.0 clause 4.4.4: "When the (V-)SMF receives a Nsmf_PDUSession_UpdateSMContext request or a Namf_EventExposure_Notify about UE reachability, the (V-)SMF shall consider the PDU Session charging as being unpaused if it had been paused previously."
 *
 * The functions that need a peer are wrapped (ld --wrap): smf_5gc_pfcp_send_charging_pause_request() (the state of the session at the call is what the
 * request has) and ogs_sbi_server_send_response(). This file is self-contained: `meson test smf-charging-pause`.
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
#include "nsmf-handler.h"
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
    int requests;           /* smf_5gc_pfcp_send_charging_pause_request() */
    bool paused;            /* sess->charging_paused when the last request was built */
    int responses;
    int errors;
} sent;

int __wrap_smf_5gc_pfcp_send_charging_pause_request(smf_sess_t *sess);
bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
void __wrap_smf_sbi_send_sm_context_update_error(
        ogs_sbi_stream_t *stream, int status, ogs_sbi_app_errno_e err, const char *title, const char *detail,
        ogs_pkbuf_t *n1smbuf, ogs_pkbuf_t *n2smbuf, OpenAPI_n2_sm_info_type_e n2_sm_info_type,
        OpenAPI_up_cnx_state_e up_cnx_state);

int __wrap_smf_5gc_pfcp_send_charging_pause_request(smf_sess_t *sess)
{
    sent.requests++;
    sent.paused = sess->charging_paused;
    return OGS_OK;
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    sent.responses++;
    ogs_sbi_response_free(response);
    return true;
}

void __wrap_smf_sbi_send_sm_context_update_error(
        ogs_sbi_stream_t *stream, int status, ogs_sbi_app_errno_e err, const char *title, const char *detail,
        ogs_pkbuf_t *n1smbuf, ogs_pkbuf_t *n2smbuf, OpenAPI_n2_sm_info_type_e n2_sm_info_type,
        OpenAPI_up_cnx_state_e up_cnx_state)
{
    sent.errors++;
    if (n1smbuf) ogs_pkbuf_free(n1smbuf);
    if (n2smbuf) ogs_pkbuf_free(n2smbuf);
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
    "    - 8.8.8.8\n"
    "  pauseOfCharging: true\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-charging-pause-test-XXXXXX";
    char path[80];
    FILE *fp;
    const char *argv[] = { "smf-charging-pause", "-c", path, NULL };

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

/* A PDU session with its default QoS flow (and its URR) whose PFCP session is established at a UPF that has, or has not, the NSPOC feature */
static smf_sess_t *make_session(bool nspoc)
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
    sess->upf_n4_seid = 0x1234;

    memset(&upf_node, 0, sizeof(upf_node));
    upf_node.up_function_features.nspoc = nspoc;
    upf_node.up_function_features.ftup = 1;
    sess->pfcp_node = &upf_node;

    qos_flow = smf_qos_flow_add(sess);
    ogs_assert(qos_flow);
    ogs_assert(qos_flow->urr);
    return sess;
}

/* The request that smf_n4_build_charging_pause_request() builds, as the UP function reads it: the PFCPSMReq-Flags IE alone */
static uint8_t built_flags(smf_sess_t *sess, bool *others)
{
    ogs_pfcp_xact_t xact;
    ogs_pfcp_message_t *message = NULL;
    ogs_pfcp_header_t h;
    ogs_pkbuf_t *pkbuf = NULL;
    uint8_t flags = 0;

    memset(&xact, 0, sizeof(xact));
    pkbuf = smf_n4_build_charging_pause_request(OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE, sess, &xact);
    if (!pkbuf)
        return 0xff;
    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.seid_presence = 1;
    h.type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
    h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
    message = ogs_pfcp_parse_msg(pkbuf);
    if (message) {
        ogs_pfcp_session_modification_request_t *req = &message->pfcp_session_modification_request;

        flags = req->pfcpsmreq_flags.presence ? req->pfcpsmreq_flags.u8 : 0xff;
        *others = req->update_pdr[0].presence || req->update_far[0].presence || req->create_urr[0].presence || req->update_urr[0].presence;
        ogs_pfcp_message_free(message);
    } else {
        flags = 0xfe;
    }
    ogs_pkbuf_free(pkbuf);
    return flags;
}

/* SUMPC is bit 4 and RUMUC bit 5 of the PFCPSMReq-Flags, which do not have both set (clause 8.2.31) */
static void test_the_request_has_sumpc_or_rumuc(void)
{
    smf_sess_t *sess = make_session(true);
    bool others = false;

    sess->charging_paused = true;
    CHECK(built_flags(sess, &others) == 0x08 && !others);
    sess->charging_paused = false;
    CHECK(built_flags(sess, &others) == 0x10 && !others);
}

/* The Create URR of the charging has the ASPOC flag when the UP function has NSPOC, and has not when it has not */
static void test_the_urr_of_the_charging_has_aspoc_with_nspoc(void)
{
    smf_sess_t *sess = make_session(true);
    smf_bearer_t *qos_flow = smf_default_bearer_in_sess(sess);

    CHECK(!qos_flow->urr->meas_info.aspoc);
    smf_charging_pause_mark_urrs(sess);
    CHECK(qos_flow->urr->meas_info.aspoc);

    sess = make_session(false);
    qos_flow = smf_default_bearer_in_sess(sess);
    smf_charging_pause_mark_urrs(sess);
    CHECK(!qos_flow->urr->meas_info.aspoc);
}

/* The pause starts once, with SUMPC; it stops once, with RUMUC */
static void test_start_and_stop_go_to_the_up_function_once(void)
{
    smf_sess_t *sess = make_session(true);

    memset(&sent, 0, sizeof(sent));
    CHECK(smf_charging_pause_start(sess));
    CHECK(sent.requests == 1 && sent.paused);
    CHECK(!smf_charging_pause_start(sess));
    CHECK(sent.requests == 1);

    CHECK(smf_charging_pause_stop(sess));
    CHECK(sent.requests == 2 && !sent.paused);
    CHECK(!smf_charging_pause_stop(sess));
    CHECK(sent.requests == 2);
}

/* A charging that was paused is unpaused by the UpdateSMContext request, whatever it asks; one that was not paused sends nothing */
static void test_update_sm_context_unpauses(void)
{
    smf_sess_t *sess = make_session(true);
    OpenAPI_sm_context_update_data_t data;
    ogs_sbi_message_t message;
    char stream_stand_in;

    memset(&data, 0, sizeof(data));
    data.serving_nf_id = (char *)"amf-instance";
    memset(&message, 0, sizeof(message));
    message.SmContextUpdateData = &data;

    memset(&sent, 0, sizeof(sent));
    smf_nsmf_handle_update_sm_context(sess, (ogs_sbi_stream_t *)&stream_stand_in, &message);
    CHECK(sent.requests == 0 && sent.responses == 1);

    CHECK(smf_charging_pause_start(sess));
    CHECK(sess->charging_paused && sent.requests == 1);
    smf_nsmf_handle_update_sm_context(sess, (ogs_sbi_stream_t *)&stream_stand_in, &message);
    CHECK(!sess->charging_paused);
    CHECK(sent.requests == 2 && !sent.paused);
}

/* The policy of the operator decides, and a UP function without NSPOC does not get the flags */
static void test_policy_and_feature(void)
{
    smf_sess_t *sess = make_session(true);

    memset(&sent, 0, sizeof(sent));
    smf_self()->pause_of_charging = false;
    CHECK(!smf_charging_pause_start(sess));
    CHECK(!sess->charging_paused && sent.requests == 0);
    smf_self()->pause_of_charging = true;

    sess = make_session(false);
    CHECK(!smf_charging_pause_start(sess));
    CHECK(!sess->charging_paused && sent.requests == 0);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    CHECK(smf_self()->pause_of_charging);       /* smf.pauseOfCharging of the configuration */
    test_the_request_has_sumpc_or_rumuc();
    test_the_urr_of_the_charging_has_aspoc_with_nspoc();
    test_start_and_stop_go_to_the_up_function_once();
    test_update_sm_context_unpauses();
    test_policy_and_feature();

    printf("smf-charging-pause: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
