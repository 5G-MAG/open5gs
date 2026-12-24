/*
 * Unit test of case 0beac494371f: the S-NSSAI of a PDU session that changed after the UP function was given the first one
 * (src/smf/nsmf-handler.c, n4-build.c, pfcp-path.c). The AMF gives the new S-NSSAI in the sNssai attribute of
 * SmContextUpdateData; the SMF keeps it and sends a PFCP Session Modification Request with the S-NSSAI IE.
 *
 * TS 29.244 V19.6.0 clause 7.5.4.1: "This IE may be present to indicate the S-NSSAI of the PDU session or MBS session, if the S-NSSAI of the PDU Session or MBS session has been provided previously to the UP function and the S-NSSAI has changed."
 * TS 29.502 V19.8.0 clause 6.1.6.2.4: "When present, it shall contain the S-NSSAI for the serving PLMN."
 * The MBS session half of the first sentence cannot happen: the S-NSSAI of an MBS session is not an attribute that an
 * update can carry (TS 29.571 V19.8.0 clause 5.9.4.6 gives snssai as write-only, and TS 29.532 V19.3.0 clause 5.3.2.3.1
 * does not list it), so the SMF-side function is that of a PDU session.
 *
 * The functions that need a peer are wrapped (ld --wrap): smf_5gc_pfcp_send_s_nssai_update_request() and
 * ogs_sbi_server_send_response(). This file is self-contained (its own main): `meson test smf-s-nssai-update`.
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
    int pfcp_requests;      /* smf_5gc_pfcp_send_s_nssai_update_request() */
    int responses;          /* ogs_sbi_server_send_response() */
    int errors;             /* smf_sbi_send_sm_context_update_error() */
    int status;
} sent;

int __wrap_smf_5gc_pfcp_send_s_nssai_update_request(smf_sess_t *sess);
bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
void __wrap_smf_sbi_send_sm_context_update_error(
        ogs_sbi_stream_t *stream, int status, ogs_sbi_app_errno_e err, const char *title, const char *detail,
        ogs_pkbuf_t *n1smbuf, ogs_pkbuf_t *n2smbuf, OpenAPI_n2_sm_info_type_e n2_sm_info_type,
        OpenAPI_up_cnx_state_e up_cnx_state);

int __wrap_smf_5gc_pfcp_send_s_nssai_update_request(smf_sess_t *sess)
{
    sent.pfcp_requests++;
    return OGS_OK;
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    sent.responses++;
    sent.status = response->status;
    ogs_sbi_response_free(response);
    return true;
}

void __wrap_smf_sbi_send_sm_context_update_error(
        ogs_sbi_stream_t *stream, int status, ogs_sbi_app_errno_e err, const char *title, const char *detail,
        ogs_pkbuf_t *n1smbuf, ogs_pkbuf_t *n2smbuf, OpenAPI_n2_sm_info_type_e n2_sm_info_type,
        OpenAPI_up_cnx_state_e up_cnx_state)
{
    sent.errors++;
    sent.status = status;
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
    "    - 8.8.8.8\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-s-nssai-update-test-XXXXXX";
    char path[80];
    FILE *fp;
    const char *argv[] = { "smf-s-nssai-update", "-c", path, NULL };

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

    {
        ogs_socknode_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_list);
        if (!node) return OGS_ERROR;
        ogs_pfcp_self()->pfcp_addr = node->addr;
    }
    return OGS_OK;
}

static ogs_pfcp_node_t upf_node;

static smf_sess_t *new_session(const char *supi, uint8_t psi, int established)
{
    smf_ue_t *ue = smf_ue_add_by_supi((char *)supi);
    smf_sess_t *sess;

    ogs_assert(ue);
    sess = smf_sess_add_by_psi(ue, psi);
    ogs_assert(sess);
    sess->session.name = ogs_strdup("internet");
    sess->s_nssai.sst = 1;
    sess->s_nssai.sd = ogs_s_nssai_sd_from_string("000001");
    if (established) {
        sess->pfcp_node = &upf_node;
        sess->upf_n4_seid = 0x1234;
    }
    return sess;
}

/* The request that smf_n4_build_s_nssai_update_request() builds, as the UP function reads it */
static void test_modification_carries_the_s_nssai_and_nothing_else(void)
{
    smf_sess_t *sess = new_session("imsi-001010000000001", 5, 1);
    ogs_pfcp_xact_t xact;
    ogs_pfcp_message_t *message = NULL;
    ogs_pfcp_header_t h;
    ogs_pkbuf_t *pkbuf = NULL;

    sess->s_nssai.sst = 2;
    sess->s_nssai.sd = ogs_s_nssai_sd_from_string("abcdef");
    memset(&xact, 0, sizeof(xact));

    pkbuf = smf_n4_build_s_nssai_update_request(OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE, sess, &xact);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        memset(&h, 0, sizeof(h));
        h.version = 1;
        h.seid_presence = 1;
        h.type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
        h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
        ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
        memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
        message = ogs_pfcp_parse_msg(pkbuf);
    }
    CHECK(message != NULL);
    if (message) {
        ogs_pfcp_session_modification_request_t *req = &message->pfcp_session_modification_request;
        const uint8_t expected[] = { 0x02, 0xab, 0xcd, 0xef };

        /* clause 8.2.176: SST in octet 5, SD in octets 6 to 8, most significant octet first */
        CHECK(req->s_nssai.presence && req->s_nssai.len == 4);
        CHECK(req->s_nssai.presence && req->s_nssai.len == 4 && memcmp(req->s_nssai.data, expected, 4) == 0);
        CHECK(!req->pfcpsmreq_flags.presence);
        CHECK(!req->update_pdr[0].presence && !req->update_far[0].presence && !req->create_urr[0].presence);
        ogs_pfcp_message_free(message);
    }
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
}

static void update_with_s_nssai(smf_sess_t *sess, int sst, const char *sd)
{
    OpenAPI_snssai_t s_nssai;
    OpenAPI_sm_context_update_data_t data;
    ogs_sbi_message_t message;
    char stream_stand_in;

    memset(&s_nssai, 0, sizeof(s_nssai));
    s_nssai.sst = sst;
    s_nssai.sd = (char *)sd;
    memset(&data, 0, sizeof(data));
    data.s_nssai = &s_nssai;
    memset(&message, 0, sizeof(message));
    message.SmContextUpdateData = &data;

    smf_nsmf_handle_update_sm_context(sess, (ogs_sbi_stream_t *)&stream_stand_in, &message);
}

/* The AMF gives another S-NSSAI for a PDU session whose PFCP session is established: the UP function is told, the AMF gets 204 */
static void test_a_changed_s_nssai_goes_to_the_up_function(void)
{
    smf_sess_t *sess = new_session("imsi-001010000000002", 5, 1);

    memset(&sent, 0, sizeof(sent));
    update_with_s_nssai(sess, 2, "abcdef");

    CHECK(sess->s_nssai.sst == 2);
    CHECK(sess->s_nssai.sd.v == ogs_s_nssai_sd_from_string("abcdef").v);
    CHECK(sent.pfcp_requests == 1);
    CHECK(sent.responses == 1 && sent.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && sent.errors == 0);
}

/* The S-NSSAI that the session has already: nothing changed, nothing to tell */
static void test_the_same_s_nssai_is_not_sent_again(void)
{
    smf_sess_t *sess = new_session("imsi-001010000000003", 5, 1);

    memset(&sent, 0, sizeof(sent));
    update_with_s_nssai(sess, 1, "000001");

    CHECK(sess->s_nssai.sst == 1);
    CHECK(sent.pfcp_requests == 0);
    CHECK(sent.responses == 1 && sent.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && sent.errors == 0);
}

/* A PFCP session that is not established yet has not been given the first S-NSSAI: its Establishment Request carries the new one */
static void test_no_modification_before_the_pfcp_session_is_established(void)
{
    smf_sess_t *sess = new_session("imsi-001010000000004", 5, 0);

    memset(&sent, 0, sizeof(sent));
    update_with_s_nssai(sess, 3, "000003");

    CHECK(sess->s_nssai.sst == 3);
    CHECK(sent.pfcp_requests == 0);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_modification_carries_the_s_nssai_and_nothing_else();
    test_a_changed_s_nssai_goes_to_the_up_function();
    test_the_same_s_nssai_is_not_sent_again();
    test_no_modification_before_the_pfcp_session_is_established();

    printf("smf-s-nssai-update: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
