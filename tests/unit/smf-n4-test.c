/*
 * Unit test of the N4 messages the SMF builds for a PDU session (src/smf/n4-build.c): the S-NSSAI IE of the PFCP
 * Session Establishment Request. Runs on its own with `meson test smf-n4`.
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
    "    - 8.8.8.8\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-n4-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-n4", "-c", path, NULL };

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

/* TS 29.244 clause 8.2.176: SST in octet 5, SD in octets 6 to 8, and clause 7.1: "If a field in a PFCP message spans
 * over several octets, the most significant bit is bit 8 of the octet with the lowest number, unless specified
 * otherwise." */
static void test_establishment_s_nssai_octets(void)
{
    smf_ue_t *ue = smf_ue_add_by_supi((char *)"imsi-001010000000001");
    smf_sess_t *sess = NULL;
    ogs_pfcp_xact_t xact;
    ogs_pfcp_message_t *message = NULL;
    ogs_pfcp_header_t h;
    ogs_pkbuf_t *pkbuf = NULL;

    ogs_assert(ue);
    sess = smf_sess_add_by_psi(ue, 5);
    ogs_assert(sess);
    sess->session.name = ogs_strdup("internet");
    sess->s_nssai.sst = 1;
    sess->s_nssai.sd = ogs_s_nssai_sd_from_string("010203");
    memset(&xact, 0, sizeof(xact));

    pkbuf = smf_n4_build_session_establishment_request(OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE, sess, &xact);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        /* the builder gives the body; the transaction layer adds the header */
        memset(&h, 0, sizeof(h));
        h.version = 1;
        h.seid_presence = 1;
        h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
        h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
        ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
        memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
        message = ogs_pfcp_parse_msg(pkbuf);
    }
    CHECK(message != NULL);
    if (message) {
        ogs_pfcp_tlv_s_nssai_t *s_nssai = &message->pfcp_session_establishment_request.s_nssai;
        const uint8_t expected[] = { 0x01, 0x01, 0x02, 0x03 };

        CHECK(s_nssai->presence && s_nssai->len == 4);
        CHECK(s_nssai->presence && s_nssai->len == 4 && memcmp(s_nssai->data, expected, 4) == 0);
        ogs_pfcp_message_free(message);
    }
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
    smf_ue_remove(ue);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_establishment_s_nssai_octets();

    printf("smf-n4: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
