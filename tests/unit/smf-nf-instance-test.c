/*
 * Unit test of the NF instances the SMF process registers at the NRF: the SMF and the MB-SMF collocated with it.
 *
 * The MB-SMF advertised in the collocatedNfInstances of the SMF profile has to be an NF instance of its own, with the
 * identity the SMF profile gives it, so that the separate discovery with nfType and nfInstanceId that a consumer runs
 * finds it. This file is self-contained (its own main): it runs on its own with `meson test smf-nf-instance`.
 */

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

#define CHECK_STR(expected, actual) do { \
    const char *a_ = (actual); \
    checks++; \
    if (!a_ || strcmp((expected), a_) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", \
                __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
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
    "    - 8.8.8.8\n"
    "  info:\n"
    "    - s_nssai:\n"
    "        - sst: 1\n"
    "          dnn:\n"
    "            - internet\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 001\n"
    "            mnc: 01\n"
    "          tac: 1\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-nf-instance-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "smf-nf-instance", "-c", path, NULL };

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

/* Take the NF instances built by a test away again: the SMF instance is cleared, the MB-SMF instance removed. */
static void reset_nf_instances(void)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    ogs_sbi_nf_instance_t *mbs = smf_sbi_mbs_nf_instance();

    if (mbs) {
        ogs_sbi_nf_service_remove_all(mbs);
        ogs_sbi_nf_instance_remove(mbs);
    }
    ogs_sbi_nf_service_remove_all(self);
    ogs_sbi_nf_instance_clear(self);
}

static int count_services(const OpenAPI_nf_profile_t *profile, OpenAPI_service_name_e name)
{
    OpenAPI_lnode_t *node;
    int n = 0;

    if (!profile->nf_services)
        return 0;
    OpenAPI_list_for_each(profile->nf_services, node) {
        const OpenAPI_nf_service_t *service = node->data;
        if (service && service->service_name == name)
            n++;
    }
    return n;
}

static int count_services_all(const OpenAPI_nf_profile_t *profile)
{
    return profile->nf_services ? profile->nf_services->count : 0;
}

static bool allows(const OpenAPI_list_t *types, OpenAPI_nf_type_e type)
{
    OpenAPI_lnode_t *node;

    if (!types)
        return false;
    OpenAPI_list_for_each(types, node)
        if ((OpenAPI_nf_type_e)(uintptr_t)node->data == type)
            return true;
    return false;
}

static const OpenAPI_collocated_nf_instance_t *collocated_entry(
        const OpenAPI_nf_profile_t *profile, OpenAPI_collocated_nf_type_e type)
{
    OpenAPI_lnode_t *node;

    if (!profile->collocated_nf_instances)
        return NULL;
    OpenAPI_list_for_each(profile->collocated_nf_instances, node) {
        const OpenAPI_collocated_nf_instance_t *entry = node->data;
        if (entry && entry->nf_type == type)
            return entry;
    }
    return NULL;
}

/*
 * The identity the SMF profile advertises for the collocated MB-SMF belongs to a NF instance that is registered, and a
 * separate discovery with nfType and nfInstanceId finds it.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.99: "In order to retrieve the NFProfile of the collocated NF instance, the NF service consumer shall trigger a separate discovery procedure using the nfType and nfInstanceId in the CollocatedNfInstance data type."
 * TS 29.510 V19.8.0 clause 6.1.6.2.99: "a MB-SMF may be collocated with a SMF (N16mb internal interface)"
 */
static void test_profiles_of_the_smf_and_the_mb_smf(void)
{
    ogs_sbi_nf_instance_t *self, *mbs;
    OpenAPI_nf_profile_t *smf_profile = NULL, *mbs_profile = NULL;
    const OpenAPI_collocated_nf_instance_t *entry;

    smf_sbi_build_nf_instances();
    self = ogs_sbi_self()->nf_instance;
    mbs = smf_sbi_mbs_nf_instance();

    CHECK(self != NULL && self->id != NULL);

    /* the identity of the collocated entry is that of an NF instance of this process (it is registered at the NRF) */
    smf_profile = ogs_nnrf_nfm_build_nf_profile(self, OpenAPI_service_name_NULL, NULL, false);
    CHECK(smf_profile != NULL);
    entry = smf_profile ? collocated_entry(smf_profile, OpenAPI_collocated_nf_type_MB_SMF) : NULL;
    CHECK(entry != NULL);
    if (entry) {
        ogs_sbi_nf_instance_t *advertised = ogs_sbi_nf_instance_find((char *)entry->nf_instance_id);
        CHECK(advertised != NULL);
        CHECK(advertised != NULL && advertised->nf_type == OpenAPI_nf_type_MB_SMF);
    }
    if (smf_profile) {
        ogs_nnrf_nfm_free_nf_profile(smf_profile);
        smf_profile = NULL;
    }

    CHECK(mbs != NULL);
    if (!mbs) {
        reset_nf_instances();
        return;
    }

    /* an NF instance of its own: its type, an identity of its own in the UUID format */
    CHECK(mbs->nf_type == OpenAPI_nf_type_MB_SMF);
    CHECK(mbs->nf_status == OpenAPI_nf_status_REGISTERED);
    CHECK(mbs->id != NULL);
    CHECK(mbs->id && self->id && strcmp(mbs->id, self->id) != 0);
    CHECK(mbs->id && strlen(mbs->id) == 36);

    smf_profile = ogs_nnrf_nfm_build_nf_profile(self, OpenAPI_service_name_NULL, NULL, false);
    mbs_profile = ogs_nnrf_nfm_build_nf_profile(mbs, OpenAPI_service_name_NULL, NULL, false);
    CHECK(smf_profile != NULL);
    CHECK(mbs_profile != NULL);
    if (!smf_profile || !mbs_profile) {
        reset_nf_instances();
        return;
    }

    CHECK(smf_profile->nf_type == OpenAPI_nf_type_SMF);
    CHECK(mbs_profile->nf_type == OpenAPI_nf_type_MB_SMF);
    CHECK_STR(self->id, smf_profile->nf_instance_id);
    CHECK_STR(mbs->id, mbs_profile->nf_instance_id);

    /* the SMF profile lists the MB-SMF with the identity of the registered MB-SMF instance */
    CHECK(smf_profile->collocated_nf_instances != NULL &&
            smf_profile->collocated_nf_instances->count == 1);
    entry = collocated_entry(smf_profile, OpenAPI_collocated_nf_type_MB_SMF);
    CHECK(entry != NULL);
    if (entry)
        CHECK_STR(mbs->id, entry->nf_instance_id);

    /* and the MB-SMF profile lists the SMF the same way */
    CHECK(mbs_profile->collocated_nf_instances != NULL &&
            mbs_profile->collocated_nf_instances->count == 1);
    entry = collocated_entry(mbs_profile, OpenAPI_collocated_nf_type_SMF);
    CHECK(entry != NULL);
    if (entry)
        CHECK_STR(self->id, entry->nf_instance_id);

    /* the Nmbsmf services are those of the MB-SMF profile, the Nsmf service stays with the SMF */
    CHECK(count_services(mbs_profile, OpenAPI_service_name_nmbsmf_tmgi) == 1);
    CHECK(count_services(mbs_profile, OpenAPI_service_name_nmbsmf_mbssession) == 1);
    CHECK(count_services_all(mbs_profile) == 2);
    CHECK(count_services(smf_profile, OpenAPI_service_name_nsmf_pdusession) == 1);
    CHECK(count_services_all(smf_profile) == 1);

    /* the consumers of the Nmbsmf services may discover the MB-SMF */
    CHECK(allows(mbs_profile->allowed_nf_types, OpenAPI_nf_type_MBSF));
    CHECK(allows(mbs_profile->allowed_nf_types, OpenAPI_nf_type_NEF));
    CHECK(allows(mbs_profile->allowed_nf_types, OpenAPI_nf_type_AF));
    /* the AMF and the SMF consume the ContextUpdate, as they could discover the Nmbsmf services before */
    CHECK(allows(mbs_profile->allowed_nf_types, OpenAPI_nf_type_AMF));
    CHECK(allows(mbs_profile->allowed_nf_types, OpenAPI_nf_type_SMF));

    /* same process, same addresses */
    CHECK(mbs_profile->ipv4_addresses != NULL && smf_profile->ipv4_addresses != NULL);
    if (mbs_profile->ipv4_addresses && smf_profile->ipv4_addresses &&
            mbs_profile->ipv4_addresses->first && smf_profile->ipv4_addresses->first)
        CHECK_STR((char *)smf_profile->ipv4_addresses->first->data,
                (char *)mbs_profile->ipv4_addresses->first->data);

    ogs_nnrf_nfm_free_nf_profile(smf_profile);
    ogs_nnrf_nfm_free_nf_profile(mbs_profile);
    reset_nf_instances();
}

/*
 * The MB-SMF instance is registered, kept alive and deregistered under its own identity: the requests of the NRF
 * management service built for it carry its nfInstanceId and its profile.
 *
 * TS 29.510 V19.8.0 clause 5.2.2.2.2: "The NF Service Consumer shall send a PUT request to the resource URI representing the NF Instance."
 * TS 29.510 V19.8.0 clause 5.2.2.3.2: "Each NF that has previously registered in NRF shall contact the NRF periodically (heart-beat), by invoking the NFUpdate service operation, in order to show that the NF is still operative."
 * TS 29.510 V19.8.0 clause 5.2.2.4.2: "The NF Service Consumer shall send a DELETE request to the resource URI representing the NF Instance."
 */
static void test_registration_requests_of_the_mb_smf(void)
{
    ogs_sbi_nf_instance_t *self, *mbs;
    ogs_sbi_request_t *request;
    cJSON *json;
    cJSON *item;

    smf_sbi_build_nf_instances();
    self = ogs_sbi_self()->nf_instance;
    mbs = smf_sbi_mbs_nf_instance();
    CHECK(mbs != NULL);
    if (!mbs) {
        reset_nf_instances();
        return;
    }

    /* NFRegister: PUT on the resource of the MB-SMF instance, content is the MB-SMF profile */
    request = ogs_nnrf_nfm_build_register_for(mbs);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR(OGS_SBI_HTTP_METHOD_PUT, request->h.method);
        CHECK_STR(OGS_SBI_RESOURCE_NAME_NF_INSTANCES, request->h.resource.component[0]);
        CHECK_STR(mbs->id, request->h.resource.component[1]);
        json = request->http.content ? cJSON_Parse(request->http.content) : NULL;
        CHECK(json != NULL);
        if (json) {
            item = cJSON_GetObjectItemCaseSensitive(json, "nfType");
            CHECK(item && item->valuestring && strcmp(item->valuestring, "MB_SMF") == 0);
            item = cJSON_GetObjectItemCaseSensitive(json, "nfInstanceId");
            CHECK(item && item->valuestring && strcmp(item->valuestring, mbs->id) == 0);
            cJSON_Delete(json);
        }
        ogs_sbi_request_free(request);
    }

    /* NFUpdate (heart-beat): PATCH of the MB-SMF instance */
    request = ogs_nnrf_nfm_build_update_for(mbs);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, request->h.method);
        CHECK_STR(mbs->id, request->h.resource.component[1]);
        ogs_sbi_request_free(request);
    }

    /* NFDeregister: DELETE of the MB-SMF instance */
    request = ogs_nnrf_nfm_build_de_register_for(mbs);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, request->h.method);
        CHECK_STR(mbs->id, request->h.resource.component[1]);
        ogs_sbi_request_free(request);
    }

    /* the registration of the SMF itself is unchanged */
    request = ogs_nnrf_nfm_build_register();
    CHECK(request != NULL);
    if (request) {
        CHECK_STR(OGS_SBI_HTTP_METHOD_PUT, request->h.method);
        CHECK_STR(self->id, request->h.resource.component[1]);
        json = request->http.content ? cJSON_Parse(request->http.content) : NULL;
        CHECK(json != NULL);
        if (json) {
            item = cJSON_GetObjectItemCaseSensitive(json, "nfType");
            CHECK(item && item->valuestring && strcmp(item->valuestring, "SMF") == 0);
            cJSON_Delete(json);
        }
        ogs_sbi_request_free(request);
    }

    reset_nf_instances();
}

/*
 * With the Nmbsmf services not offered (a service_name list without them) the SMF has no MB-SMF to advertise: no
 * second NF instance, no collocatedNfInstances entry that points nowhere.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.99: "Unique identity of the NF Instance for a collocated NF type."
 */
static void test_no_mb_smf_without_the_nmbsmf_services(void)
{
    ogs_sbi_nf_instance_t *self;
    OpenAPI_nf_profile_t *smf_profile;

    ogs_sbi_self()->service_name[0] = OpenAPI_service_name_nsmf_pdusession;
    ogs_sbi_self()->num_of_service_name = 1;

    smf_sbi_build_nf_instances();
    self = ogs_sbi_self()->nf_instance;

    CHECK(smf_sbi_mbs_nf_instance() == NULL);
    smf_profile = ogs_nnrf_nfm_build_nf_profile(self, OpenAPI_service_name_NULL, NULL, false);
    CHECK(smf_profile != NULL);
    if (smf_profile) {
        CHECK(smf_profile->collocated_nf_instances == NULL);
        CHECK(count_services(smf_profile, OpenAPI_service_name_nsmf_pdusession) == 1);
        CHECK(count_services_all(smf_profile) == 1);
        ogs_nnrf_nfm_free_nf_profile(smf_profile);
    }

    reset_nf_instances();
    ogs_sbi_self()->num_of_service_name = 0;
}

int main(void)
{
    /* ogs_app_initialize() initialises the core library itself */
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_profiles_of_the_smf_and_the_mb_smf();
    test_registration_requests_of_the_mb_smf();
    test_no_mb_smf_without_the_nmbsmf_services();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
