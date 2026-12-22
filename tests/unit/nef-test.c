/*
 * Unit test of the NEF: the NF profile it registers at the NRF, the resources it manages for an AF and the AF check.
 * Self-contained (its own main): it runs on its own with `meson test nef`.
 *
 * The case ids are those of the board (ProjectTrackers board 84, function NEF, task #523 and #847).
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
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
    "nef:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.16\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.10:7777\n";

static int nef_setup(void)
{
    char dir[] = "/tmp/nef-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "nef", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/nef.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("nef") != OGS_OK) return OGS_ERROR;
    ogs_sbi_context_init(OpenAPI_nf_type_NEF);
    nef_context_init();
    if (ogs_sbi_context_parse_config("nef", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (nef_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

static int count_allowed(const OpenAPI_nf_profile_t *profile, const char *type)
{
    OpenAPI_lnode_t *node;
    int n = 0;

    if (!profile->allowed_nf_types)
        return 0;
    OpenAPI_list_for_each(profile->allowed_nf_types, node) {
        if (node->data && !strcmp(OpenAPI_nf_type_ToString((OpenAPI_nf_type_e)(intptr_t)node->data), type))
            n++;
    }
    return n;
}

/*
 * The NEF registers at the NRF as an NF of its own type. An AF reaches the APIs of the NEF at the API URI of TS 29.522 V19.7.0
 * (clauses 5.26.1 and 5.27.1), so they are not NF services of the profile.
 */
static void test_nf_profile(void)
{
    OpenAPI_nf_profile_t *profile;

    nef_sbi_build_nf_instance();
    profile = ogs_nnrf_nfm_build_nf_profile(ogs_sbi_self()->nf_instance, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL);
    if (profile) {
        CHECK(profile->nf_type == OpenAPI_nf_type_NEF);
        CHECK(count_allowed(profile, "SCP") == 1);
        CHECK(count_allowed(profile, "AF") == 1);
        CHECK(profile->nf_services == NULL || profile->nf_services->count == 0);
        ogs_nnrf_nfm_free_nf_profile(profile);
    }
}

/*
 * Case 10ec72f4fc09. The NEF keeps what it manages: a resource is found by the id the NEF assigned, and is gone after its
 * deletion.
 * TS 29.522 V19.7.0 clause 5.26.2.2.3.1: “Successful case. All the active MBS User Services managed by the NEF are returned.”
 */
static void test_resources(void)
{
    nef_res_t *a, *b;
    char *id_a;

    CHECK(nef_res_count(NEF_RES_MBS_USER_SERVICE) == 0);
    a = nef_res_add(NEF_RES_MBS_USER_SERVICE, "http://127.0.0.67:7777/nmbsf-mbs-us/v1/mbs-user-services/1", "{\"a\":1}");
    b = nef_res_add(NEF_RES_MBS_USER_SERVICE, "http://127.0.0.67:7777/nmbsf-mbs-us/v1/mbs-user-services/2", NULL);
    CHECK(a && b && a != b);
    CHECK(strcmp(a->res_id, b->res_id) != 0);
    CHECK(nef_res_count(NEF_RES_MBS_USER_SERVICE) == 2);
    CHECK(nef_res_find(NEF_RES_MBS_USER_SERVICE, a->res_id) == a);
    CHECK(nef_res_find(NEF_RES_MBS_USER_SERVICE, "nope") == NULL);
    CHECK(nef_res_find_by_id(a->id) == a);

    nef_res_set_body(b, "{\"b\":2}");
    CHECK_STR("{\"b\":2}", b->body);

    id_a = ogs_strdup(a->res_id);
    nef_res_remove(a);
    CHECK(nef_res_find(NEF_RES_MBS_USER_SERVICE, id_a) == NULL);
    CHECK(nef_res_count(NEF_RES_MBS_USER_SERVICE) == 1);
    ogs_free(id_a);

    nef_res_remove_all();
    CHECK(nef_res_count(NEF_RES_MBS_USER_SERVICE) == 0);
}

/*
 * With no list of authorised AFs every AF is; with one, only its members, and a request that names no AF is not.
 * TS 29.522 V19.7.0 clause 4.4.29.5.2: “The NEF shall then check whether the AF is authorized to perform this operation or not.”
 */
static void test_af_authorization(void)
{
    CHECK(nef_af_is_authorized(NULL));
    CHECK(nef_af_is_authorized("af-1"));
    CHECK(nef_af_add("af-1"));
    CHECK(!nef_af_add(""));
    CHECK(nef_af_is_authorized("af-1"));
    CHECK(!nef_af_is_authorized("af-2"));
    CHECK(!nef_af_is_authorized(NULL));
}

int main(void)
{
    if (nef_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NEF context\n");
        return 2;
    }

    test_nf_profile();
    test_resources();
    test_af_authorization();

    nef_context_final();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
