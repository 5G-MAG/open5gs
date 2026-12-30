/*
 * Unit test of the De-registration type IE of the DEREGISTRATION REQUEST that the AMF builds for a UE.
 *
 * Case fdd1633418e5 (card 374, shall): the network indicates "re-registration required" in the De-registration type IE when the
 * deregistration is triggered for the reason that asks the UE to register again, and not otherwise. Which reason the AMF takes for an
 * MBSR that is no longer allowed to operate as an MBSR is tested in amf-mbsr-update-modes (a UE that is allowed to operate as a UE:
 * reregistration required; one that is not: not required).
 *
 * Self-contained (its own main): `meson test amf-dereg-type`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "gmm-build.h"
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
    "    ue: 16\n"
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
    "      tac: [ 1, 2 ]\n"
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
    char dir[] = "/tmp/amf-dereg-type-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-dereg-type", "-c", path, NULL };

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
    gnb->gnb_id = gnb_id;
    return gnb;
}

/* The De-registration type of the DEREGISTRATION REQUEST that the AMF builds for \p amf_ue with the reason \p reason: its
 * re-registration required bit, -1 when the message does not come out as a DEREGISTRATION REQUEST. */
static int re_registration_required_of(amf_ue_t *amf_ue, OpenAPI_deregistration_reason_e reason)
{
    ogs_nas_5gs_message_t decoded;
    ogs_pkbuf_t *pkbuf = gmm_build_de_registration_request(amf_ue, reason, 0);
    int bit = -1;

    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return -1;
    /* the null security algorithms: no ciphering and no integrity protection, the security header is 7 octets */
    CHECK(ogs_pkbuf_pull(pkbuf, 7) != NULL);
    memset(&decoded, 0, sizeof(decoded));
    CHECK(ogs_nas_5gmm_decode(&decoded, pkbuf) == OGS_OK);
    if (decoded.gmm.h.message_type == OGS_NAS_5GS_DEREGISTRATION_REQUEST_TO_UE)
        bit = decoded.gmm.deregistration_request_to_ue.de_registration_type.re_registration_required;
    ogs_pkbuf_free(pkbuf);
    return bit;
}

/*
 * TS 24.501 V19.9.0 clause 5.5.2.3.1: “a) if the UE is allowed to operate as a UE, then the network shall indicate "re-registration required" in the De-registration type IE of the DEREGISTRATION REQUEST message; or”
 * TS 24.501 V19.9.0 clause 5.5.2.3.1: “b) if the UE is not allowed to operate as a UE, then the network shall indicate "re-registration not required" in the De-registration type IE of the DEREGISTRATION REQUEST message based on the local policy.”
 */
static void test_fdd1633418e5_the_de_registration_type_says_whether_re_registration_is_required(void)
{
    amf_gnb_t *gnb = add_gnb(0x100, 4401);
    ran_ue_t *ran_ue = ran_ue_add(gnb, 1);
    amf_ue_t *amf_ue = NULL;

    CHECK(ran_ue != NULL);
    if (!ran_ue)
        return;
    amf_ue = amf_ue_add(ran_ue);
    CHECK(amf_ue != NULL);
    if (!amf_ue)
        return;
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    amf_ue->selected_enc_algorithm = 0;
    amf_ue->selected_int_algorithm = 0;

    /* the reason that asks the UE to register again: re-registration required */
    CHECK(re_registration_required_of(amf_ue, OpenAPI_deregistration_reason_REREGISTRATION_REQUIRED) == 1);

    /* any other reason: re-registration not required */
    CHECK(re_registration_required_of(amf_ue, OpenAPI_deregistration_reason_SUBSCRIPTION_WITHDRAWN) == 0);
    CHECK(re_registration_required_of(amf_ue, OpenAPI_deregistration_reason__3GPP_ACCESS_NOT_ALLOWED) == 0);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_fdd1633418e5_the_de_registration_type_says_whether_re_registration_is_required();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-dereg-type: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
