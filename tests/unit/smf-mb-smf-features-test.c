/*
 * Unit test of the features the MB-SMF registers for its Nmbsmf_MBSSession service at the NRF: the NF profile of the MB-SMF
 * names the features MOCNS and REDCAP, which a consumer selects an MB-SMF by.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mb-smf-features`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "sbi-path.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* The SBI server is only configured here (no socket is opened); the services and addresses come from it. */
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
    "    - 8.8.8.8\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-mb-smf-features-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "smf-mb-smf-features", "-c", path, NULL };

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

static const OpenAPI_nf_service_t *find_service(const OpenAPI_nf_profile_t *profile, OpenAPI_service_name_e name)
{
    OpenAPI_lnode_t *node;

    if (!profile->nf_services)
        return NULL;
    OpenAPI_list_for_each(profile->nf_services, node) {
        const OpenAPI_nf_service_t *service = node->data;

        if (service && service->service_name == name)
            return service;
    }
    return NULL;
}

/*
 * The Nmbsmf_MBSSession service of the MB-SMF profile names the features MOCNS (the bit 0x1) and REDCAP (the bit 0x2), "3": the
 * MB-SMF takes the associatedSessionId and the nrRedCapUeInfo of an MBS session. The Nmbsmf_TMGI service has no such feature.
 * Case 956c70198c7d and 59a7f7a81dff.
 *
 * TS 29.532 V19.3.0 clause 6.2.8: “The NF service consumer may use the feature for selecting an MB-SMF supporting the NrRedCapUeInfo (as defined in 3GPP TS 29.571 [18]) and communicating the same to the NG-RAN.”
 * TS 29.500 V19.7.1 clause 6.6.2: “Additionally, a NF instance should register all the features it supports to the NRF, to enable NF Service Consumers to discover NF Service Producers supporting specific features.”
 */
static void test_956c70198c7d_e3a4d9db1dbb_the_mb_smf_registers_the_feature_redcap(void)
{
    ogs_sbi_nf_instance_t *mbs;
    OpenAPI_nf_profile_t *profile;
    const OpenAPI_nf_service_t *service;

    smf_sbi_build_nf_instances();
    mbs = smf_sbi_mbs_nf_instance();
    CHECK(mbs != NULL);
    if (!mbs)
        return;

    profile = ogs_nnrf_nfm_build_nf_profile(mbs, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL);
    if (!profile)
        return;

    service = find_service(profile, OpenAPI_service_name_nmbsmf_mbssession);
    CHECK(service != NULL);
    CHECK(service != NULL && service->supported_features != NULL);
    CHECK(service != NULL && service->supported_features != NULL && strcmp(service->supported_features, "3") == 0);

    service = find_service(profile, OpenAPI_service_name_nmbsmf_tmgi);
    CHECK(service != NULL);
    CHECK(service != NULL && service->supported_features == NULL);

    ogs_nnrf_nfm_free_nf_profile(profile);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_956c70198c7d_e3a4d9db1dbb_the_mb_smf_registers_the_feature_redcap();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
