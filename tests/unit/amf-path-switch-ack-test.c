/*
 * Unit test of the PATH SWITCH REQUEST ACKNOWLEDGE that the AMF builds (src/amf/ngap-build.c): the UE Security
 * Capabilities IE that it carries when the NG-RAN node sent others than those the AMF has stored.
 *
 * Self-contained (its own main): `meson test amf-path-switch-ack`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "ngap-build.h"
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
    "amf:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.5\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.201:7777\n"
    "  ngap:\n"
    "    server:\n"
    "      - address: 127.0.0.5\n"
    "  guami:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      amf_id:\n"
    "        region: 2\n"
    "        set: 1\n"
    "  tai:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      tac: 1\n"
    "  plmn_support:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      s_nssai:\n"
    "        - sst: 1\n"
    "  security:\n"
    "    integrity_order : [ NIA2, NIA1, NIA0 ]\n"
    "    ciphering_order : [ NEA0, NEA1, NEA2 ]\n"
    "  network_name:\n"
    "    full: Open5GS\n"
    "    short: Next\n"
    "  amf_name: open5gs-amf-test\n"
    "  time:\n"
    "    t3512:\n"
    "      value: 540\n";

static int amf_context_setup(void)
{
    char dir[] = "/tmp/amf-path-switch-ack-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-path-switch-ack", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/amf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("amf") != OGS_OK) return OGS_ERROR;
    amf_metrics_init();
    ogs_sbi_context_init(OpenAPI_nf_type_AMF);
    amf_context_init();
    if (ogs_sbi_context_parse_config("amf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (amf_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

/* An NG-RAN node connected to the AMF, with its own association */
static amf_gnb_t *add_gnb(uint32_t gnb_id, uint16_t port)
{
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));
    amf_gnb_t *gnb;

    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(port);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 2;
    ogs_plmn_id_build(&gnb->plmn_id, 999, 70, 2);
    CHECK(amf_gnb_set_gnb_id(gnb, gnb_id, 22) == OGS_OK);
    return gnb;
}


/* A UE of the AMF with the NG connection of \p gnb, as far as the builder reads it: the stored security capabilities, the
 * next hop, one allowed slice */
static amf_ue_t *add_ue(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id)
{
    ran_ue_t *ran_ue = ran_ue_add(gnb, ran_ue_ngap_id);
    amf_ue_t *amf_ue;
    amf_sess_t *sess;

    ogs_assert(ran_ue);
    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);

    amf_ue->ue_security_capability.nr_ea = 0xe0;
    amf_ue->ue_security_capability.nr_ia = 0x70;
    amf_ue->ue_security_capability.eutra_ea = 0x60;
    amf_ue->ue_security_capability.eutra_ia = 0x40;
    amf_ue->nhcc = 3;
    memset(amf_ue->nh, 0x5a, sizeof(amf_ue->nh));
    amf_ue->allowed_nssai.num_of_s_nssai = 1;
    amf_ue->allowed_nssai.s_nssai[0].sst = 1;

    /* a PDU session that the SMF has switched, with the transfer it gave for the acknowledge */
    sess = amf_sess_add(amf_ue, 5);
    ogs_assert(sess);
    sess->transfer.path_switch_request_ack = ogs_pkbuf_alloc(NULL, 8);
    ogs_pkbuf_put_data(sess->transfer.path_switch_request_ack, "\x00\x01", 2);
    return amf_ue;
}

/* The UE Security Capabilities IE of the PATH SWITCH REQUEST ACKNOWLEDGE built for \p amf_ue: whether it is present, and the
 * first octet of its four algorithm lists (NR encryption, NR integrity, E-UTRA encryption, E-UTRA integrity) */
static bool built_ack(amf_ue_t *amf_ue, bool *has_capabilities, uint8_t octets[4], long *nhcc)
{
    ogs_pkbuf_t *pkbuf = ngap_build_path_switch_ack(amf_ue);
    ogs_ngap_message_t decoded;
    NGAP_PathSwitchRequestAcknowledge_t *message;
    int i;

    *has_capabilities = false;
    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return false;
    memset(&decoded, 0, sizeof(decoded));
    CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);
    CHECK(decoded.present == NGAP_NGAP_PDU_PR_successfulOutcome);
    if (decoded.present != NGAP_NGAP_PDU_PR_successfulOutcome) {
        ogs_ngap_free(&decoded);
        return false;
    }
    message = decoded.choice.successfulOutcome->value.choice.PathSwitchRequestAcknowledge;
    for (i = 0; i < OGS_ASN_LIST_COUNT(message->protocolIEs); i++) {
        NGAP_PathSwitchRequestAcknowledgeIEs_t *ie = OGS_ASN_LIST_GET(message->protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_UESecurityCapabilities) {
            NGAP_UESecurityCapabilities_t *capabilities = ie->value.choice.UESecurityCapabilities;

            *has_capabilities = true;
            octets[0] = capabilities->nRencryptionAlgorithms.buf[0];
            octets[1] = capabilities->nRintegrityProtectionAlgorithms.buf[0];
            octets[2] = capabilities->eUTRAencryptionAlgorithms.buf[0];
            octets[3] = capabilities->eUTRAintegrityProtectionAlgorithms.buf[0];
        } else if (ie->id == NGAP_ProtocolIE_ID_id_SecurityContext) {
            *nhcc = ie->value.choice.SecurityContext->nextHopChainingCount;
        }
    }
    ogs_ngap_free(&decoded);
    return true;
}

/* TS 33.501 V19.7.0 clause 6.7.3.1: “If there is a mismatch, the AMF shall send its locally stored 5G security capabilities of the UE to the target gNB/ng-eNB in the Path-Switch Acknowledge message.”
 * TS 38.413 V19.4.0 clause 8.4.4.2: “If the UE Security Capabilities IE is included in the PATH SWITCH REQUEST ACKNOWLEDGE message, the NG-RAN node shall handle it accordingly (TS 33.501 [13]).” */
static void test_path_switch_ack_carries_the_stored_ue_security_capabilities_on_a_mismatch(void)
{
    amf_gnb_t *gnb = add_gnb(0x100, 4401);
    amf_ue_t *amf_ue = add_ue(gnb, 61);
    bool has_capabilities = false;
    uint8_t octets[4] = { 0, 0, 0, 0 };
    long nhcc = -1;

    /* the NG-RAN node sent the same capabilities: nothing to add */
    amf_ue->send_ue_security_capability_in_path_switch_ack = false;
    CHECK(built_ack(amf_ue, &has_capabilities, octets, &nhcc));
    CHECK(!has_capabilities);
    CHECK(nhcc == 3);

    /* it sent others: the stored ones go in the acknowledge, each list as a bit string whose first bit is algorithm 1 */
    amf_ue->send_ue_security_capability_in_path_switch_ack = true;
    CHECK(built_ack(amf_ue, &has_capabilities, octets, &nhcc));
    CHECK(has_capabilities);
    CHECK(octets[0] == 0xc0 && octets[1] == 0xe0 && octets[2] == 0xc0 && octets[3] == 0x80);
    CHECK(nhcc == 3);

    /* the indication is for that one acknowledge */
    CHECK(!amf_ue->send_ue_security_capability_in_path_switch_ack);
    CHECK(built_ack(amf_ue, &has_capabilities, octets, &nhcc));
    CHECK(!has_capabilities);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_path_switch_ack_carries_the_stored_ue_security_capabilities_on_a_mismatch();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-path-switch-ack: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
