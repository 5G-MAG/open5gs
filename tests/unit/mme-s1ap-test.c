/*
 * Unit tests of S1AP messages the MME builds (src/mme/s1ap-build.c): the UE Security Capabilities of the PATH SWITCH
 * REQUEST ACKNOWLEDGE. Runs on its own with `meson test mme-s1ap`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-gtp.h"
#include "mme-context.h"
#include "s1ap-build.h"
#include "metrics.h"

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
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
    "mme:\n"
    "  freeDiameter: /dev/null\n"
    "  s1ap:\n"
    "    server:\n"
    "      - address: 127.0.0.2\n"
    "  gtpc:\n"
    "    server:\n"
    "      - address: 127.0.0.2\n"
    "    client:\n"
    "      sgwc:\n"
    "        - address: 127.0.0.3\n"
    "      smf:\n"
    "        - address: 127.0.0.4\n"
    "  gummei:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      mme_gid: 2\n"
    "      mme_code: 1\n"
    "  tai:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      tac: 1\n"
    "  security:\n"
    "    integrity_order : [ EIA2, EIA1, EIA0 ]\n"
    "    ciphering_order : [ EEA0, EEA1, EEA2 ]\n"
    "  network_name:\n"
    "    full: Open5GS\n"
    "  mme_name: open5gs-mme-test\n";

static int mme_context_setup(void)
{
    char dir[] = "/tmp/mme-s1ap-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "mme-s1ap", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/mme.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("mme") != OGS_OK) return OGS_ERROR;
    mme_metrics_init();
    ogs_gtp_context_init(OGS_MAX_NUM_OF_GTPU_RESOURCE);
    mme_context_init();
    if (ogs_gtp_context_parse_config("mme", "sgwc") != OGS_OK) return OGS_ERROR;
    if (mme_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

/* The UE Security Capabilities the PATH SWITCH REQUEST ACKNOWLEDGE gives when the PATH SWITCH REQUEST brought other
 * ones: the message keeps all its IEs and carries the capabilities stored for the UE. */
static void test_path_switch_ack_carries_the_ue_security_capabilities(mme_enb_t *enb)
{
    enb_ue_t *enb_ue = enb_ue_add(enb, 7);
    mme_ue_t *mme_ue = NULL;
    S1AP_S1AP_PDU_t decoded;
    S1AP_PathSwitchRequestAcknowledge_t *ack = NULL;
    S1AP_UESecurityCapabilities_t *caps = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    int i, num_of_ies = 0;

    ogs_assert(enb_ue);
    mme_ue = mme_ue_add(enb_ue);
    ogs_assert(mme_ue);
    enb_ue_associate_mme_ue(enb_ue, mme_ue);
    mme_ue->ue_network_capability.eea = 0xe0;
    mme_ue->ue_network_capability.eia = 0x60;
    mme_ue->send_ue_security_capability_in_path_switch_ack = true;

    pkbuf = s1ap_build_path_switch_ack(mme_ue, false);
    CHECK(pkbuf != NULL);
    CHECK(!mme_ue->send_ue_security_capability_in_path_switch_ack);
    if (pkbuf) {
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_s1ap_decode(&decoded, pkbuf) == OGS_OK);
        ogs_pkbuf_free(pkbuf);

        ack = decoded.choice.successfulOutcome->value.choice.PathSwitchRequestAcknowledge;
        for (i = 0; i < OGS_ASN_LIST_COUNT(ack->protocolIEs); i++) {
            S1AP_PathSwitchRequestAcknowledgeIEs_t *ie = OGS_ASN_LIST_GET(ack->protocolIEs, i);
            num_of_ies++;
            if (ie->id == S1AP_ProtocolIE_ID_id_UESecurityCapabilities)
                caps = ie->value.choice.UESecurityCapabilities;
        }
        /* MME and eNB UE S1AP IDs, Security Context and UE Security Capabilities */
        CHECK(num_of_ies == 4);
        CHECK(caps != NULL);
        if (caps) {
            CHECK(caps->encryptionAlgorithms.size == 2 && caps->encryptionAlgorithms.buf[0] == 0xc0);
            CHECK(caps->integrityProtectionAlgorithms.size == 2 &&
                    caps->integrityProtectionAlgorithms.buf[0] == 0xc0);
        }
        ogs_s1ap_free(&decoded);
    }

    mme_ue_remove(mme_ue);
    enb_ue_remove(enb_ue);
}

int main(void)
{
    mme_enb_t *enb = NULL;
    ogs_sockaddr_t *addr = NULL;

    if (mme_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the MME context\n");
        return 2;
    }

    addr = ogs_calloc(1, sizeof(*addr));
    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(1001);
    enb = mme_enb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(enb);
    enb->max_num_of_ostreams = 2;

    test_path_switch_ack_carries_the_ue_security_capabilities(enb);

    mme_enb_remove(enb);
    mme_context_final();
    ogs_gtp_context_final();
    mme_metrics_final();
    ogs_app_terminate();

    printf("mme-s1ap: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
