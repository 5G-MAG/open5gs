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
#include "mbs-nrf.h"
#include "mbs-restore.h"
#include "mbs-tmgi.h"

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
    "  serving:\n"
    "    - plmn_id:\n"
    "        mcc: 001\n"
    "        mnc: 01\n"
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
    "  mbsContextRetryDelay: 60\n"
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

/* The keys of the configuration that the SMF does not know */
static int unknown_keys;

void __wrap_ogs_log_printf(ogs_log_level_e level, int id, ogs_err_t err, const char *file, int line, const char *func,
        int content_only, const char *format, ...);
void __wrap_ogs_log_printf(ogs_log_level_e level, int id, ogs_err_t err, const char *file, int line, const char *func,
        int content_only, const char *format, ...)
{
    va_list ap;

    if (!strncmp(format, "unknown key", strlen("unknown key")))
        unknown_keys++;
    va_start(ap, format);
    ogs_log_vprintf(level, id, err, file, line, func, content_only, format, ap);
    va_end(ap);
}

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
static void test_54b6f37a4c26_cc7e3661e1aa_profiles_of_the_smf_and_the_mb_smf(void)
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

static const OpenAPI_mb_smf_info_t *first_mb_smf_info(const OpenAPI_nf_profile_t *profile)
{
    OpenAPI_map_t *entry;

    if (!profile->mb_smf_info_list || !profile->mb_smf_info_list->first)
        return NULL;
    entry = profile->mb_smf_info_list->first->data;
    return entry ? entry->value : NULL;
}

/*
 * The profile of the MB-SMF carries the MbSmfInfo with the S-NSSAIs and DNNs, the TMGI range and the TAIs the MB-SMF
 * serves, each map under a key of at most 32 characters; the profile of the SMF carries none.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “MB-SMF specific data.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.85: “S-NSSAIs and DNNs supported by the MB-SMF (NOTE 1)”
 * TS 29.510 V19.8.0 clause 6.1.6.2.85: “TMGI range(s) supported by the MB-SMF”
 * TS 29.510 V19.8.0 clause 6.1.6.2.85: “List of TAIs the MB-SMF can serve.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.88: “List of parameters supported by the MB-SMF per DNN”
 */
static void test_d96cc8c5e7a7_87d3514b0af9_d285509d3a4a_mb_smf_info_of_the_profile(void)
{
    ogs_sbi_nf_instance_t *self, *mbs;
    OpenAPI_nf_profile_t *smf_profile, *mbs_profile;
    const OpenAPI_mb_smf_info_t *info;
    OpenAPI_map_t *entry;
    OpenAPI_snssai_mb_smf_info_item_t *slice;
    OpenAPI_dnn_mb_smf_info_item_t *dnn;
    OpenAPI_tmgi_range_t *range;
    OpenAPI_tai_t *tai;
    cJSON *json;
    cJSON *list;

    smf_sbi_build_nf_instances();
    self = ogs_sbi_self()->nf_instance;
    mbs = smf_sbi_mbs_nf_instance();
    CHECK(mbs != NULL);
    if (!mbs) {
        reset_nf_instances();
        return;
    }

    smf_profile = ogs_nnrf_nfm_build_nf_profile(self, OpenAPI_service_name_NULL, NULL, false);
    mbs_profile = ogs_nnrf_nfm_build_nf_profile(mbs, OpenAPI_service_name_NULL, NULL, false);
    CHECK(smf_profile != NULL && mbs_profile != NULL);
    if (!smf_profile || !mbs_profile) {
        reset_nf_instances();
        return;
    }

    /* the SMF profile has the smfInfo of the SMF and no MB-SMF data */
    CHECK(smf_profile->mb_smf_info_list == NULL);

    CHECK(mbs_profile->mb_smf_info_list != NULL && mbs_profile->mb_smf_info_list->count == 1);
    entry = mbs_profile->mb_smf_info_list && mbs_profile->mb_smf_info_list->first ?
            mbs_profile->mb_smf_info_list->first->data : NULL;
    CHECK(entry != NULL && entry->key != NULL && strlen(entry->key) >= 1 && strlen(entry->key) <= 32);
    info = first_mb_smf_info(mbs_profile);
    CHECK(info != NULL);
    if (!info) {
        ogs_nnrf_nfm_free_nf_profile(smf_profile);
        ogs_nnrf_nfm_free_nf_profile(mbs_profile);
        reset_nf_instances();
        return;
    }

    /* the S-NSSAI and DNN of smf.info, as the MB-SMF serves them through the SMF */
    CHECK(info->s_nssai_info_list != NULL && info->s_nssai_info_list->count == 1);
    entry = info->s_nssai_info_list && info->s_nssai_info_list->first ? info->s_nssai_info_list->first->data : NULL;
    slice = entry ? entry->value : NULL;
    CHECK(entry != NULL && entry->key != NULL && strlen(entry->key) <= 32);
    CHECK(slice != NULL && slice->s_nssai != NULL && slice->s_nssai->sst == 1 && slice->s_nssai->sd == NULL);
    CHECK(slice != NULL && slice->dnn_info_list != NULL && slice->dnn_info_list->count == 1);
    dnn = slice && slice->dnn_info_list && slice->dnn_info_list->first ? slice->dnn_info_list->first->data : NULL;
    CHECK(dnn != NULL);
    if (dnn)
        CHECK_STR("internet", dnn->dnn);

    /* the TMGI range: the TMGIs of the MB-SMF are allocated over the whole MBS Service ID space of its PLMN */
    CHECK(info->tmgi_range_list != NULL && info->tmgi_range_list->count == 1);
    entry = info->tmgi_range_list && info->tmgi_range_list->first ? info->tmgi_range_list->first->data : NULL;
    range = entry ? entry->value : NULL;
    CHECK(entry != NULL && entry->key != NULL && strlen(entry->key) <= 32);
    CHECK(range != NULL && range->plmn_id != NULL);
    if (range && range->plmn_id) {
        CHECK_STR("000000", range->mbs_service_id_start);
        CHECK_STR("ffffff", range->mbs_service_id_end);
        CHECK_STR("001", range->plmn_id->mcc);
        CHECK_STR("01", range->plmn_id->mnc);
    }

    /* the TAI of smf.info */
    CHECK(info->tai_list != NULL && info->tai_list->count == 1);
    tai = info->tai_list && info->tai_list->first ? info->tai_list->first->data : NULL;
    CHECK(tai != NULL && tai->plmn_id != NULL);
    if (tai && tai->plmn_id) {
        CHECK_STR("001", tai->plmn_id->mcc);
        CHECK_STR("01", tai->plmn_id->mnc);
        CHECK_STR("000001", tai->tac);
    }
    CHECK(info->tai_range_list == NULL);

    /* the sessions currently served are not listed (see the commit message) */
    CHECK(info->mbs_session_list == NULL);

    /* on the wire: mbSmfInfoList is an object of MbSmfInfo, the member names are those of the table */
    json = OpenAPI_nf_profile_convertToJSON(mbs_profile);
    CHECK(json != NULL);
    if (json) {
        list = cJSON_GetObjectItemCaseSensitive(json, "mbSmfInfoList");
        CHECK(list != NULL && cJSON_IsObject(list));
        if (list && list->child) {
            CHECK(cJSON_GetObjectItemCaseSensitive(list->child, "sNssaiInfoList") != NULL);
            CHECK(cJSON_GetObjectItemCaseSensitive(list->child, "tmgiRangeList") != NULL);
            CHECK(cJSON_GetObjectItemCaseSensitive(list->child, "taiList") != NULL);
        }
        cJSON_Delete(json);
    }

    ogs_nnrf_nfm_free_nf_profile(smf_profile);
    ogs_nnrf_nfm_free_nf_profile(mbs_profile);
    reset_nf_instances();
}

/* a discovery request of an AMF for an MB-SMF of the given S-NSSAI (SST), DNN and TAC in the given PLMN */
static bool discovery_matches(ogs_sbi_nf_instance_t *nf_instance, const ogs_plmn_id_t *plmn_id, uint8_t sst,
        const char *dnn, uint32_t tac)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    ogs_s_nssai_t s_nssai;
    ogs_5gs_tai_t tai;
    bool matched;

    memset(&s_nssai, 0, sizeof(s_nssai));
    s_nssai.sst = sst;
    s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    memset(&tai, 0, sizeof(tai));
    tai.plmn_id = *plmn_id;
    tai.tac.v = tac;

    ogs_sbi_discovery_option_add_snssais(option, &s_nssai);
    ogs_sbi_discovery_option_set_dnn(option, (char *)dnn);
    ogs_sbi_discovery_option_set_tai(option, &tai);
    matched = ogs_sbi_discovery_option_is_matched(nf_instance, OpenAPI_nf_type_AMF, option);
    ogs_sbi_discovery_option_free(option);
    return matched;
}

/*
 * The MbSmfInfo of a registered MB-SMF is kept as it was sent, so that the profile the NRF returns in a discovery
 * response is the same, and the S-NSSAI, DNN and TAI of a discovery request select the MB-SMF that serves them.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.85: “The absence of this attribute and the taiRangeList attribute indicates that the MB-SMF can be selected for any TAI in the serving network.”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “If the Snssai(s) are also included, the NF services serving the DNN shall be available in the network slice(s) identified by the Snssai(s).”
 */
/*
 * The NOTE 3 of clause 6.18:
 * TS 23.247 V19.3.0 clause 6.18: “The AFs are configured with TMGIs that are mapped to each other in NG-RAN, and the MB-SMF includes those TMGIs in the NF profile it registers at the NRF, and does not allocate those TMGIs to other MBS services.”
 * The TMGIs of smf.mbsAssociatedTmgi that are in the PLMN of the MB-SMF are in its range already; one of another PLMN has a range of its own.
 */
static void test_24e53bf210ef_the_configured_tmgis_are_in_the_profile(void)
{
    ogs_sbi_nf_instance_t *mbs;
    OpenAPI_nf_profile_t *profile;
    const OpenAPI_mb_smf_info_t *info;
    OpenAPI_map_t *entry;
    OpenAPI_tmgi_range_t *range;

    CHECK(smf_mbs_associated_tmgi_configure("0A0B0C"));
    CHECK(smf_mbs_associated_tmgi_configure("99999-00000a"));
    CHECK(smf_mbs_associated_tmgi_configure("00101-000010"));

    smf_sbi_build_nf_instances();
    mbs = smf_sbi_mbs_nf_instance();
    CHECK(mbs != NULL);
    profile = mbs ? ogs_nnrf_nfm_build_nf_profile(mbs, OpenAPI_service_name_NULL, NULL, false) : NULL;
    CHECK(profile != NULL);
    info = profile ? first_mb_smf_info(profile) : NULL;
    CHECK(info != NULL);
    if (info) {
        CHECK(info->tmgi_range_list != NULL && info->tmgi_range_list->count == 2);
        entry = info->tmgi_range_list && info->tmgi_range_list->first ? info->tmgi_range_list->first->data : NULL;
        range = entry ? entry->value : NULL;
        CHECK(range != NULL && range->plmn_id != NULL);
        if (range && range->plmn_id) {
            CHECK_STR("000000", range->mbs_service_id_start);
            CHECK_STR("ffffff", range->mbs_service_id_end);
            CHECK_STR("001", range->plmn_id->mcc);
        }
        entry = info->tmgi_range_list && info->tmgi_range_list->first && info->tmgi_range_list->first->next ?
                info->tmgi_range_list->first->next->data : NULL;
        range = entry ? entry->value : NULL;
        CHECK(range != NULL && range->plmn_id != NULL);
        if (range && range->plmn_id) {
            CHECK_STR("00000a", range->mbs_service_id_start);
            CHECK_STR("00000a", range->mbs_service_id_end);
            CHECK_STR("999", range->plmn_id->mcc);
            CHECK_STR("99", range->plmn_id->mnc);
        }
    }
    if (profile)
        ogs_nnrf_nfm_free_nf_profile(profile);
    reset_nf_instances();

    /* with none configured the profile has the one range */
    smf_mbs_associated_tmgi_reset();
    smf_sbi_build_nf_instances();
    mbs = smf_sbi_mbs_nf_instance();
    profile = mbs ? ogs_nnrf_nfm_build_nf_profile(mbs, OpenAPI_service_name_NULL, NULL, false) : NULL;
    info = profile ? first_mb_smf_info(profile) : NULL;
    CHECK(info != NULL && info->tmgi_range_list != NULL && info->tmgi_range_list->count == 1);
    if (profile)
        ogs_nnrf_nfm_free_nf_profile(profile);
    reset_nf_instances();
}

static void test_fe281a786c76_mb_smf_info_kept_by_the_nrf(void)
{
    ogs_sbi_nf_instance_t *mbs, *stored;
    OpenAPI_nf_profile_t *profile, *parsed_profile, *again;
    ogs_sbi_nf_info_t *nf_info;
    char *text;
    cJSON *json;
    int n;

    smf_sbi_build_nf_instances();
    mbs = smf_sbi_mbs_nf_instance();
    CHECK(mbs != NULL);
    if (!mbs) {
        reset_nf_instances();
        return;
    }

    profile = ogs_nnrf_nfm_build_nf_profile(mbs, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL);
    if (!profile) {
        reset_nf_instances();
        return;
    }

    /* what the NRF receives: the JSON text of the profile, parsed, then stored in an NF instance of its own */
    json = OpenAPI_nf_profile_convertToJSON(profile);
    CHECK(json != NULL);
    text = json ? cJSON_PrintUnformatted(json) : NULL;
    if (json)
        cJSON_Delete(json);
    parsed_profile = NULL;
    if (text) {
        json = cJSON_Parse(text);
        parsed_profile = json ? OpenAPI_nf_profile_parseFromJSON(json) : NULL;
        if (json)
            cJSON_Delete(json);
        cJSON_free(text);
    }
    CHECK(parsed_profile != NULL);

    stored = ogs_sbi_nf_instance_add();
    CHECK(stored != NULL);
    if (!parsed_profile || !stored) {
        if (parsed_profile)
            OpenAPI_nf_profile_free(parsed_profile);
        ogs_nnrf_nfm_free_nf_profile(profile);
        reset_nf_instances();
        return;
    }
    ogs_sbi_nf_instance_set_id(stored, parsed_profile->nf_instance_id);
    CHECK(ogs_nnrf_nfm_handle_nf_profile(stored, parsed_profile) == true);

    nf_info = ogs_sbi_nf_info_find(&stored->nf_info_list, OpenAPI_nf_type_MB_SMF);
    CHECK(nf_info != NULL);
    if (nf_info) {
        CHECK(nf_info->mb_smf.served.num_of_slice == 1);
        CHECK(nf_info->mb_smf.served.slice[0].s_nssai.sst == 1);
        CHECK(nf_info->mb_smf.served.slice[0].num_of_dnn == 1);
        CHECK_STR("internet", nf_info->mb_smf.served.slice[0].dnn[0]);
        CHECK(nf_info->mb_smf.served.num_of_nr_tai == 1);
        CHECK(nf_info->mb_smf.served.nr_tai[0].tac.v == 1);
        CHECK(nf_info->mb_smf.num_of_tmgi_range == 1);
        CHECK(nf_info->mb_smf.tmgi_range[0].start.v == 0);
        CHECK(nf_info->mb_smf.tmgi_range[0].end.v == 0xffffff);
    }

    /* the profile the NRF builds from what it stored carries the same MbSmfInfo */
    again = ogs_nnrf_nfm_build_nf_profile(stored, OpenAPI_service_name_NULL, NULL, false);
    CHECK(again != NULL);
    if (again) {
        const OpenAPI_mb_smf_info_t *info = first_mb_smf_info(again);

        CHECK(info != NULL);
        CHECK(info != NULL && info->s_nssai_info_list != NULL && info->s_nssai_info_list->count == 1);
        CHECK(info != NULL && info->tmgi_range_list != NULL && info->tmgi_range_list->count == 1);
        CHECK(info != NULL && info->tai_list != NULL && info->tai_list->count == 1);
        ogs_nnrf_nfm_free_nf_profile(again);
    }

    /* a discovery by S-NSSAI, DNN and TAI of the MB-SMF finds it, by another S-NSSAI, DNN or TAI it does not */
    CHECK(nf_info != NULL);
    if (nf_info) {
        ogs_plmn_id_t plmn_id = nf_info->mb_smf.served.nr_tai[0].plmn_id;

        CHECK(discovery_matches(stored, &plmn_id, 1, "internet", 1) == true);
        CHECK(discovery_matches(stored, &plmn_id, 1, "internet", 2) == false);
        CHECK(discovery_matches(stored, &plmn_id, 1, "ims", 1) == false);
        CHECK(discovery_matches(stored, &plmn_id, 2, "internet", 1) == false);

        /* no TAI listed: selectable for any TAI */
        nf_info->mb_smf.served.num_of_nr_tai = 0;
        CHECK(discovery_matches(stored, &plmn_id, 1, "internet", 2) == true);
    }

    /* taken out again with the instance: nothing is left behind */
    n = 0;
    ogs_list_for_each(&stored->nf_info_list, nf_info)
        n++;
    CHECK(n == 1);
    ogs_sbi_nf_instance_remove(stored);

    OpenAPI_nf_profile_free(parsed_profile);
    ogs_nnrf_nfm_free_nf_profile(profile);
    reset_nf_instances();
}

static void keep_mbs_session(ogs_sbi_mb_smf_info_t *info, const char *key, const char *json)
{
    info->mbs_session = ogs_realloc(info->mbs_session, sizeof(*info->mbs_session) * (info->num_of_mbs_session + 1));
    info->mbs_session[info->num_of_mbs_session].key = ogs_strdup(key);
    info->mbs_session[info->num_of_mbs_session].json = ogs_strdup(json);
    info->num_of_mbs_session++;
}

/*
 * The MBS sessions an MB-SMF serves currently (mbsSessionList of its MbSmfInfo, each an MbsSession with its MBS session ID and
 * the MBS service areas of its area sessions) are kept by the NRF as they were registered, and the profile the NRF returns holds
 * them again. An entry without an MBS session ID is not a session and is left out.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.87: “For an MBS session with location dependent content, one map entry shall be registered for each MBS Service Area served by the MBS session.”
 */
static void test_mbs_session_list_kept_by_the_nrf(void)
{
    static const char *const tmgi_session =
        "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000123\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
        "\"mbsAreaSessions\":{\"3\":{\"areaSessionId\":3,\"mbsServiceArea\":{\"taiList\":"
        "[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000001\"}]}}}}";
    static const char *const ssm_session =
        "{\"mbsSessionId\":{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}}";
    ogs_sbi_nf_instance_t *mbsmf, *stored;
    ogs_sbi_nf_info_t *nf_info;
    OpenAPI_nf_profile_t *profile, *parsed_profile = NULL, *again;
    OpenAPI_mb_smf_info_t *info = NULL;
    char *text;
    cJSON *json;

    mbsmf = ogs_sbi_nf_instance_add();
    CHECK(mbsmf != NULL);
    if (!mbsmf)
        return;
    ogs_sbi_nf_instance_set_id(mbsmf, (char *)"3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c002");
    ogs_sbi_nf_instance_set_type(mbsmf, OpenAPI_nf_type_MB_SMF);
    ogs_sbi_nf_instance_set_status(mbsmf, OpenAPI_nf_status_REGISTERED);
    nf_info = ogs_sbi_nf_info_add(&mbsmf->nf_info_list, OpenAPI_nf_type_MB_SMF);
    CHECK(nf_info != NULL);
    if (!nf_info) {
        ogs_sbi_nf_instance_remove(mbsmf);
        return;
    }
    nf_info->mb_smf.served.num_of_slice = 1;
    nf_info->mb_smf.served.slice[0].s_nssai.sst = 1;
    nf_info->mb_smf.served.slice[0].s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    nf_info->mb_smf.served.slice[0].num_of_dnn = 1;
    nf_info->mb_smf.served.slice[0].dnn[0] = ogs_strdup("internet");
    keep_mbs_session(&nf_info->mb_smf, "1", tmgi_session);
    keep_mbs_session(&nf_info->mb_smf, "2", ssm_session);
    keep_mbs_session(&nf_info->mb_smf, "3", "{\"mbsAreaSessions\":{}}");   /* not kept in a form that can be built */

    profile = ogs_nnrf_nfm_build_nf_profile(mbsmf, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL);
    if (!profile) {
        ogs_sbi_nf_instance_remove(mbsmf);
        return;
    }
    info = first_mb_smf_info(profile) ? (OpenAPI_mb_smf_info_t *)first_mb_smf_info(profile) : NULL;
    CHECK(info != NULL && info->mbs_session_list != NULL);
    if (info && info->mbs_session_list) {
        OpenAPI_map_t *entry = info->mbs_session_list->first ? info->mbs_session_list->first->data : NULL;
        OpenAPI_mbs_session_t *session = entry ? entry->value : NULL;

        CHECK(info->mbs_session_list->count == 2);
        CHECK(entry != NULL && entry->key != NULL && strcmp(entry->key, "1") == 0);
        CHECK(session != NULL && session->mbs_session_id != NULL && session->mbs_session_id->tmgi != NULL);
        CHECK(session != NULL && session->mbs_area_sessions != NULL && session->mbs_area_sessions->count == 1);
    }

    /* what the NRF receives: the JSON text of the profile, parsed, then stored in an NF instance of its own */
    json = OpenAPI_nf_profile_convertToJSON(profile);
    text = json ? cJSON_PrintUnformatted(json) : NULL;
    if (json)
        cJSON_Delete(json);
    if (text) {
        json = cJSON_Parse(text);
        parsed_profile = json ? OpenAPI_nf_profile_parseFromJSON(json) : NULL;
        if (json)
            cJSON_Delete(json);
        cJSON_free(text);
    }
    CHECK(parsed_profile != NULL);
    stored = ogs_sbi_nf_instance_add();
    CHECK(stored != NULL);
    if (parsed_profile && stored) {
        ogs_sbi_nf_instance_set_id(stored, parsed_profile->nf_instance_id);
        CHECK(ogs_nnrf_nfm_handle_nf_profile(stored, parsed_profile) == true);

        nf_info = ogs_sbi_nf_info_find(&stored->nf_info_list, OpenAPI_nf_type_MB_SMF);
        CHECK(nf_info != NULL && nf_info->mb_smf.num_of_mbs_session == 2);
        if (nf_info && nf_info->mb_smf.num_of_mbs_session == 2) {
            CHECK_STR("1", nf_info->mb_smf.mbs_session[0].key);
            CHECK(strstr(nf_info->mb_smf.mbs_session[0].json, "000123") != NULL);
            CHECK_STR("2", nf_info->mb_smf.mbs_session[1].key);
            CHECK(strstr(nf_info->mb_smf.mbs_session[1].json, "232.1.1.1") != NULL);
        }

        /* the profile the NRF builds from what it stored holds the same list */
        again = ogs_nnrf_nfm_build_nf_profile(stored, OpenAPI_service_name_NULL, NULL, false);
        CHECK(again != NULL);
        if (again) {
            const OpenAPI_mb_smf_info_t *kept = first_mb_smf_info(again);

            CHECK(kept != NULL && kept->mbs_session_list != NULL && kept->mbs_session_list->count == 2);
            ogs_nnrf_nfm_free_nf_profile(again);
        }
        ogs_sbi_nf_instance_remove(stored);
    }
    if (parsed_profile)
        OpenAPI_nf_profile_free(parsed_profile);
    ogs_nnrf_nfm_free_nf_profile(profile);
    ogs_sbi_nf_instance_remove(mbsmf);
}

/* an MB-SMF as the NRF holds it after the registration: the profile built, sent as JSON and handled by the NRF side */
static ogs_sbi_nf_instance_t *registered_mb_smf(const char *id, const char *info_key)
{
    ogs_sbi_nf_instance_t *mbsmf, *stored = NULL;
    ogs_sbi_nf_info_t *nf_info;
    OpenAPI_nf_profile_t *profile, *parsed = NULL;
    char *text;
    cJSON *json, *list, *item;

    mbsmf = ogs_sbi_nf_instance_add();
    if (!mbsmf)
        return NULL;
    ogs_sbi_nf_instance_set_id(mbsmf, (char *)id);
    ogs_sbi_nf_instance_set_type(mbsmf, OpenAPI_nf_type_MB_SMF);
    ogs_sbi_nf_instance_set_status(mbsmf, OpenAPI_nf_status_REGISTERED);
    nf_info = ogs_sbi_nf_info_add(&mbsmf->nf_info_list, OpenAPI_nf_type_MB_SMF);
    nf_info->mb_smf.served.num_of_slice = 1;
    nf_info->mb_smf.served.slice[0].s_nssai.sst = 1;
    nf_info->mb_smf.served.slice[0].s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    nf_info->mb_smf.served.slice[0].num_of_dnn = 1;
    nf_info->mb_smf.served.slice[0].dnn[0] = ogs_strdup("internet");

    profile = ogs_nnrf_nfm_build_nf_profile(mbsmf, OpenAPI_service_name_NULL, NULL, false);
    if (profile) {
        json = OpenAPI_nf_profile_convertToJSON(profile);
        text = json ? cJSON_PrintUnformatted(json) : NULL;
        if (json)
            cJSON_Delete(json);
        ogs_nnrf_nfm_free_nf_profile(profile);
        json = text ? cJSON_Parse(text) : NULL;
        if (text)
            cJSON_free(text);
        /* the NF that registers names its MbSmfInfo as it likes */
        list = json ? cJSON_GetObjectItemCaseSensitive(json, "mbSmfInfoList") : NULL;
        item = list ? list->child : NULL;
        if (item) {
            cJSON_DetachItemViaPointer(list, item);
            cJSON_AddItemToObject(list, info_key, item);
        }
        parsed = json ? OpenAPI_nf_profile_parseFromJSON(json) : NULL;
        if (json)
            cJSON_Delete(json);
    }
    ogs_sbi_nf_instance_remove(mbsmf);
    if (!parsed)
        return NULL;

    stored = ogs_sbi_nf_instance_add();
    if (stored) {
        ogs_sbi_nf_instance_set_id(stored, parsed->nf_instance_id);
        if (ogs_nnrf_nfm_handle_nf_profile(stored, parsed) == false) {
            ogs_sbi_nf_instance_remove(stored);
            stored = NULL;
        }
    }
    OpenAPI_nf_profile_free(parsed);
    return stored;
}

/* what the NRF does with the NFUpdate that an NF sends: built, serialised, parsed again, applied; returns the HTTP status (0: applied) */
static int nf_update_mbs_session(ogs_sbi_nf_instance_t *stored, OpenAPI_patch_operation_e op,
        const char *info_key, const char *session_key, const char *value)
{
    ogs_sbi_request_t *request = ogs_nnrf_nfm_build_mb_smf_session_update_for(stored, op, info_key, session_key, value);
    ogs_sbi_message_t message;
    const char *detail = NULL;
    int status = -1;

    CHECK(request != NULL);
    if (!request)
        return -1;
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, request->h.method);
    CHECK_STR(stored->id, request->h.resource.component[1]);
    if (!request->h.uri)
        request->h.uri = ogs_msprintf("/nnrf-nfm/v1/nf-instances/%s", stored->id);
    memset(&message, 0, sizeof(message));
    CHECK(ogs_sbi_parse_request(&message, request) == OGS_OK);
    CHECK(message.PatchItemList != NULL && message.PatchItemList->count == 1);
    if (message.PatchItemList)
        status = ogs_nnrf_handle_mb_smf_patch(stored, message.PatchItemList, true, &detail);
    ogs_sbi_message_free(&message);
    ogs_sbi_request_free(request);
    return status;
}

static void free_patch_items(OpenAPI_list_t *items)
{
    OpenAPI_lnode_t *node;

    OpenAPI_list_for_each(items, node)
        OpenAPI_patch_item_free(node->data);
    OpenAPI_list_free(items);
}

static const char *const upd_tmgi_session =
    "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000123\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}}";
static const char *const upd_ssm_session =
    "{\"mbsSessionId\":{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}}";
static const char *const upd_area_session =
    "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000123\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
    "\"mbsAreaSessions\":{\"1\":{\"areaSessionId\":1,\"mbsServiceArea\":{\"taiList\":"
    "[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000001\"}]}}}}";

static const ogs_sbi_mb_smf_info_t *mb_smf_of(ogs_sbi_nf_instance_t *stored)
{
    ogs_sbi_nf_info_t *nf_info = ogs_sbi_nf_info_find(&stored->nf_info_list, OpenAPI_nf_type_MB_SMF);

    return nf_info ? &nf_info->mb_smf : NULL;
}

static const ogs_sbi_mbs_session_entry_t *kept_session(ogs_sbi_nf_instance_t *stored, const char *key)
{
    const ogs_sbi_mb_smf_info_t *info = mb_smf_of(stored);
    int i;

    for (i = 0; info && i < info->num_of_mbs_session; i++)
        if (strcmp(info->mbs_session[i].key, key) == 0)
            return &info->mbs_session[i];
    return NULL;
}

/*
 * The NRF takes the NFUpdate (HTTP PATCH of the NF profile) with which an MB-SMF adds, replaces and deletes the MBS sessions of the
 * mbsSessionList of its MbSmfInfo, one operation on one entry of the map, and keeps the profile it returns in step.
 *
 * TS 29.510 V19.8.0 clause 5.2.2.3.1B: “This partial update shall be used to add/delete/replace individual parameters of the NF Instance, and also to add/delete/replace any of the services (and their parameters) offered by the NF Instance.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.85: “The key of the map shall be a (unique) valid JSON string per clause 7 of IETF RFC 8259 [22], with a maximum of 32 characters.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.87: “The key of the map shall be the areaSessionId.”
 */
static void test_mbs_session_list_updated_by_nfupdate(void)
{
    ogs_sbi_nf_instance_t *stored = registered_mb_smf("3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c010", "1");
    const ogs_sbi_mb_smf_info_t *info;
    OpenAPI_nf_profile_t *again;

    CHECK(stored != NULL);
    if (!stored)
        return;
    info = mb_smf_of(stored);
    CHECK(info != NULL && info->num_of_mbs_session == 0);
    /* the NRF keeps the key the MbSmfInfo was registered under, and answers with it */
    CHECK(info != NULL && info->key != NULL && strcmp(info->key, "1") == 0);

    /* the first session: the whole list is added (the list is 1..N, it does not exist without a session) */
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation_add, "1", NULL,
            "{\"tmgi-000123-00101\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000123\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}}}") == 0);
    info = mb_smf_of(stored);
    CHECK(info != NULL && info->num_of_mbs_session == 1);
    CHECK(kept_session(stored, "tmgi-000123-00101") != NULL);

    /* a further session: one entry added */
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation_add, "1", "ssm4-0a000001-e8010101", upd_ssm_session) == 0);
    info = mb_smf_of(stored);
    CHECK(info != NULL && info->num_of_mbs_session == 2);
    CHECK(kept_session(stored, "ssm4-0a000001-e8010101") != NULL);
    CHECK(kept_session(stored, "ssm4-0a000001-e8010101") != NULL &&
            strstr(kept_session(stored, "ssm4-0a000001-e8010101")->json, "232.1.1.1") != NULL);

    /* an entry replaced: the session with an area session, keyed by the area session id inside */
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation_replace, "1", "tmgi-000123-00101", upd_area_session) == 0);
    info = mb_smf_of(stored);
    CHECK(info != NULL && info->num_of_mbs_session == 2);
    CHECK(kept_session(stored, "tmgi-000123-00101") != NULL &&
            strstr(kept_session(stored, "tmgi-000123-00101")->json, "areaSessionId") != NULL);

    /* the profile the NRF returns holds the list */
    again = ogs_nnrf_nfm_build_nf_profile(stored, OpenAPI_service_name_NULL, NULL, false);
    CHECK(again != NULL);
    if (again) {
        const OpenAPI_mb_smf_info_t *built = first_mb_smf_info(again);
        OpenAPI_map_t *entry = again->mb_smf_info_list && again->mb_smf_info_list->first ?
            again->mb_smf_info_list->first->data : NULL;

        CHECK(built != NULL && built->mbs_session_list != NULL && built->mbs_session_list->count == 2);
        CHECK(entry != NULL && entry->key != NULL && strcmp(entry->key, "1") == 0);
        ogs_nnrf_nfm_free_nf_profile(again);
    }

    /* an entry deleted, then the last one: the list is gone with it */
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation__remove, "1", "ssm4-0a000001-e8010101", NULL) == 0);
    info = mb_smf_of(stored);
    CHECK(info != NULL && info->num_of_mbs_session == 1);
    CHECK(kept_session(stored, "ssm4-0a000001-e8010101") == NULL);
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation__remove, "1", NULL, NULL) == 0);
    info = mb_smf_of(stored);
    CHECK(info != NULL && info->num_of_mbs_session == 0 && info->mbs_session == NULL);
    again = ogs_nnrf_nfm_build_nf_profile(stored, OpenAPI_service_name_NULL, NULL, false);
    CHECK(again != NULL);
    if (again) {
        const OpenAPI_mb_smf_info_t *built = first_mb_smf_info(again);

        CHECK(built != NULL && built->mbs_session_list == NULL);
        ogs_nnrf_nfm_free_nf_profile(again);
    }

    ogs_sbi_nf_instance_remove(stored);
}

/*
 * What an NF may not do to the mbsSessionList is refused with nothing changed: a change of something that is not there is a
 * conflict, and what is no MbsSession or no key of the map is a bad request. The operations of one request are applied
 * together or not at all.
 *
 * TS 29.510 V19.8.0 clause 5.2.2.3.1B: “If no precondition was defined in the request and another confliction has been detected (e.g. to change value of a non-existing IE), the NRF shall return "409 Conflicting" status code with the ProblemDetails IE providing details of the error.”
 * TS 29.510 V19.8.0 clause 5.2.2.3.1B: “In order to leave the NF Profile in a consistent state, all the operations specified by the PATCH request body shall be executed atomically.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.87: “mbsSessionId | MbsSessionId | M | 1 | MBS session identifier”
 */
static void test_mbs_session_list_update_refused(void)
{
    ogs_sbi_nf_instance_t *stored = registered_mb_smf("3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c011", "1");
    const ogs_sbi_mb_smf_info_t *info;
    OpenAPI_list_t *items;
    const char *detail = NULL;
    char key33[40];

    CHECK(stored != NULL);
    if (!stored)
        return;

    /* nothing to delete, replace or add an entry to: 409 */
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation__remove, "1", NULL, NULL) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation__remove, "1", "a", NULL) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation_replace, "1", "a", upd_tmgi_session) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation_add, "1", "a", upd_tmgi_session) == OGS_SBI_HTTP_STATUS_CONFLICT);
    /* an MbSmfInfo that is not in the profile: 409 */
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation_add, "2", NULL, "{\"a\":" "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000123\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}}}") == OGS_SBI_HTTP_STATUS_CONFLICT);
    info = mb_smf_of(stored);
    CHECK(info != NULL && info->num_of_mbs_session == 0);

    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation_add, "1", NULL,
            "{\"a\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000123\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}}}") == 0);
    /* what is no MbsSession (no mbsSessionId), a value that is no JSON object, a key that is too long or empty: 400 */
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation_add, "1", "b", "{\"mbsAreaSessions\":{}}") == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation_add, "1", "b", "[1]") == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation_add, "1", NULL, "{\"b\":{\"mbsAreaSessions\":{}}}") == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    memset(key33, 'k', 33);
    key33[33] = '\0';
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation_add, "1", key33, upd_tmgi_session) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    key33[32] = '\0';
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation_add, "1", key33, upd_tmgi_session) == 0);
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation__remove, "1", key33, NULL) == 0);
    info = mb_smf_of(stored);
    CHECK(info != NULL && info->num_of_mbs_session == 1 && kept_session(stored, "a") != NULL);

    /* a key with the two characters of the JSON pointer that are escaped */
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation_add, "1", "x/y~z", upd_ssm_session) == 0);
    CHECK(kept_session(stored, "x/y~z") != NULL);
    CHECK(nf_update_mbs_session(stored, OpenAPI_patch_operation__remove, "1", "x/y~z", NULL) == 0);
    CHECK(kept_session(stored, "x/y~z") == NULL);

    /* the operations of one request are executed atomically: the second fails, the first is not kept */
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, OpenAPI_patch_item_create(OpenAPI_patch_operation_add,
            ogs_strdup("/mbSmfInfoList/1/mbsSessionList/c"), NULL, false,
            OpenAPI_any_type_create(cJSON_Parse(upd_ssm_session))));
    OpenAPI_list_add(items, OpenAPI_patch_item_create(OpenAPI_patch_operation__remove,
            ogs_strdup("/mbSmfInfoList/1/mbsSessionList/not-there"), NULL, false, NULL));
    CHECK(ogs_nnrf_handle_mb_smf_patch(stored, items, true, &detail) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK(detail != NULL);
    CHECK(kept_session(stored, "c") == NULL);
    info = mb_smf_of(stored);
    CHECK(info != NULL && info->num_of_mbs_session == 1);
    free_patch_items(items);

    /* a request that would be accepted changes nothing when it is only checked, and is kept when it is applied */
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, OpenAPI_patch_item_create(OpenAPI_patch_operation_add,
            ogs_strdup("/mbSmfInfoList/1/mbsSessionList/c"), NULL, false,
            OpenAPI_any_type_create(cJSON_Parse(upd_ssm_session))));
    OpenAPI_list_add(items, OpenAPI_patch_item_create(OpenAPI_patch_operation__remove,
            ogs_strdup("/mbSmfInfoList/1/mbsSessionList/a"), NULL, false, NULL));
    CHECK(ogs_nnrf_handle_mb_smf_patch(stored, items, false, &detail) == 0);
    CHECK(kept_session(stored, "c") == NULL && kept_session(stored, "a") != NULL);
    CHECK(ogs_nnrf_handle_mb_smf_patch(stored, items, true, &detail) == 0);
    CHECK(kept_session(stored, "c") != NULL && kept_session(stored, "a") == NULL);
    free_patch_items(items);

    /* a path under mbSmfInfoList that is not mbsSessionList is not applied, and said so */
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, OpenAPI_patch_item_create(OpenAPI_patch_operation_replace,
            ogs_strdup("/mbSmfInfoList/1/tmgiRangeList"), NULL, false, OpenAPI_any_type_create(cJSON_Parse("{}"))));
    CHECK(ogs_nnrf_handle_mb_smf_patch(stored, items, true, &detail) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    free_patch_items(items);

    /* the items of other paths are left to the caller */
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, OpenAPI_patch_item_create(OpenAPI_patch_operation_replace,
            ogs_strdup("/load"), NULL, false, OpenAPI_any_type_create_number(5)));
    CHECK(ogs_nnrf_handle_mb_smf_patch(stored, items, true, &detail) == 0);
    free_patch_items(items);

    ogs_sbi_nf_instance_remove(stored);
}

/* The NFUpdates the MB-SMF sends: the wrapped sender records them (the real one needs the NRF) */
#define MAX_SENT 16
static struct {
    int n;
    struct {
        ogs_sbi_nf_instance_t *nrf;
        OpenAPI_patch_operation_e op;
        char *info_key, *session_key, *value;
    } call[MAX_SENT];
} sent;

bool __wrap_ogs_nnrf_nfm_send_mb_smf_session_update(ogs_sbi_nf_instance_t *nrf_instance, OpenAPI_patch_operation_e op,
        const char *info_key, const char *session_key, const char *value);
bool __wrap_ogs_nnrf_nfm_send_mb_smf_session_update(ogs_sbi_nf_instance_t *nrf_instance, OpenAPI_patch_operation_e op,
        const char *info_key, const char *session_key, const char *value)
{
    if (sent.n < MAX_SENT) {
        sent.call[sent.n].nrf = nrf_instance;
        sent.call[sent.n].op = op;
        sent.call[sent.n].info_key = info_key ? ogs_strdup(info_key) : NULL;
        sent.call[sent.n].session_key = session_key ? ogs_strdup(session_key) : NULL;
        sent.call[sent.n].value = value ? ogs_strdup(value) : NULL;
    }
    sent.n++;
    return true;
}

static void forget_sent(void)
{
    int i;

    for (i = 0; i < sent.n && i < MAX_SENT; i++) {
        ogs_free(sent.call[i].info_key);
        ogs_free(sent.call[i].session_key);
        ogs_free(sent.call[i].value);
    }
    memset(&sent, 0, sizeof(sent));
}

static ogs_ssm_t *ssm_v4(const char *src, const char *dest)
{
    ogs_ssm_t *ssm = ogs_calloc(1, sizeof(*ssm));

    ssm->src_ip_addr.ipv4 = 1;
    ssm->src_ip_addr.addr = inet_addr(src);
    ssm->dest_ip_addr.ipv4 = 1;
    ssm->dest_ip_addr.addr = inet_addr(dest);
    return ssm;
}

static ogs_mbs_service_area_t *area_of_tac(const char *tac)
{
    ogs_mbs_service_area_t *area = ogs_calloc(1, sizeof(*area));
    ogs_tai_t *tai = ogs_calloc(1, sizeof(*tai));

    area->tai_list = ogs_calloc(1, sizeof(*area->tai_list));
    ogs_plmn_id_build(&tai->plmn_id, 1, 1, 2);
    tai->tac = ogs_strdup(tac);
    ogs_list_add(area->tai_list, tai);
    return area;
}

static ogs_tmgi_t *new_tmgi(void)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);

    ogs_free(expiration);
    return tmgi;
}

/* the MbsSession a recorded NFUpdate carries: the value itself, or the one entry of the map that adds the list */
static OpenAPI_mbs_session_t *sent_session(int i, const char *key)
{
    cJSON *json, *member;
    OpenAPI_mbs_session_t *session = NULL;

    if (i >= sent.n || i >= MAX_SENT || !sent.call[i].value)
        return NULL;
    json = cJSON_Parse(sent.call[i].value);
    if (!json)
        return NULL;
    member = sent.call[i].session_key ? json : cJSON_GetObjectItemCaseSensitive(json, key);
    if (member)
        session = OpenAPI_mbs_session_parseFromJSON(member);
    cJSON_Delete(json);
    return session;
}

static int area_sessions_of(OpenAPI_mbs_session_t *session)
{
    return session && session->mbs_area_sessions ? session->mbs_area_sessions->count : 0;
}

/*
 * The MB-SMF keeps the mbsSessionList of its profile at the NRF up to date by NFUpdate: when a multicast MBS session is created whose
 * MBS Session ID the profile does not include, and when a part of a location dependent session is created or released, and when the
 * multicast MBS session is released; one update of one entry each time, and none for a session the profile covers already (a TMGI of
 * the range of the profile, location independent) or that is not a multicast session.
 *
 * TS 23.247 V19.3.0 clause 7.1.2: “In addition, when a Multicast MBS session is created and the MBS Session ID is not yet included in the MB-SMF profile, the MB-SMF updates its profile towards the NRF with the MB Session ID (i.e. TMGI or source specific IP multicast address).”
 * TS 23.247 V19.3.0 clause 7.1.2: “When the Multicast MBS Session Context is deleted from the MB-SMF, e.g. due to MBS session release, the MB-SMF updates its profile towards the NRF (i.e. removing the MBS Session ID which is no longer served by the MB-SMF), if the MB-SMF performed NRF registration at multicast MBS Session Creation.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.87: “For an MBS session with location dependent content, one map entry shall be registered for each MBS Service Area served by the MBS session.”
 */
static void test_9ca9be296eca_d96cc8c5e7a7_mb_smf_updates_its_sessions_at_the_nrf(void)
{
    ogs_sbi_nf_instance_t *mbs, *nrf;
    ogs_sbi_nf_info_t *nf_info;
    smf_mbs_sess_t *tmgi_sess, *ssm_a, *ssm_b, *part1, *part2, *broadcast;
    ogs_tmgi_t *tmgi, *shared;
    OpenAPI_mbs_session_t *session;
    char expected[64];
    char *mcc, *mnc;

    smf_sbi_build_nf_instances();
    mbs = smf_sbi_mbs_nf_instance();
    CHECK(mbs != NULL);
    if (!mbs) {
        reset_nf_instances();
        return;
    }
    nf_info = ogs_sbi_nf_info_find(&mbs->nf_info_list, OpenAPI_nf_type_MB_SMF);
    CHECK(nf_info != NULL);
    nrf = ogs_sbi_nrf_instance_add_for(mbs);
    CHECK(nrf != NULL && ogs_sbi_nrf_instance_find_for(mbs) == nrf);
    if (!nf_info || !nrf) {
        reset_nf_instances();
        return;
    }
    OGS_FSM_TRAN(&nrf->sm, &ogs_sbi_nf_state_registered);
    forget_sent();

    /* a TMGI of the range the profile has, not location dependent: the profile includes it already */
    tmgi = new_tmgi();
    CHECK(tmgi != NULL);
    tmgi_sess = tmgi ? smf_mbs_sess_create(tmgi, true, NULL, "MULTICAST", NULL, NULL, false, NULL) : NULL;
    CHECK(tmgi_sess != NULL);
    if (tmgi_sess) {
        smf_mbs_nrf_session_created(tmgi_sess);
        CHECK(sent.n == 0);
        smf_mbs_sess_release(tmgi_sess);
        CHECK(sent.n == 0);
    }

    /* a source specific IP multicast address: the first session adds the list */
    tmgi = new_tmgi();
    ssm_a = tmgi ? smf_mbs_sess_create(tmgi, true, ssm_v4("10.0.0.1", "232.1.1.1"), "MULTICAST", NULL, NULL, false, NULL) : NULL;
    CHECK(ssm_a != NULL);
    if (ssm_a) {
        smf_mbs_nrf_session_created(ssm_a);
        CHECK(sent.n == 1);
        if (sent.n == 1) {
            CHECK(sent.call[0].nrf == nrf);
            CHECK(sent.call[0].op == OpenAPI_patch_operation_add);
            CHECK_STR("1", sent.call[0].info_key);
            CHECK(sent.call[0].session_key == NULL);
            session = sent_session(0, "ssm4-0a000001-e8010101");
            CHECK(session != NULL && session->mbs_session_id != NULL && session->mbs_session_id->ssm != NULL);
            CHECK(session != NULL && session->mbs_session_id != NULL && session->mbs_session_id->ssm != NULL &&
                    strcmp(session->mbs_session_id->ssm->dest_ip_addr->ipv4_addr, "232.1.1.1") == 0);
            if (session)
                OpenAPI_mbs_session_free(session);
        }
        CHECK(nf_info->mb_smf.num_of_mbs_session == 1);
        CHECK(nf_info->mb_smf.num_of_mbs_session == 1 && strlen(nf_info->mb_smf.mbs_session[0].key) <= 32);
        /* what is kept is what the profile built for the NRF carries (a re-registration brings the list back) */
        {
            OpenAPI_nf_profile_t *profile = ogs_nnrf_nfm_build_nf_profile(mbs, OpenAPI_service_name_NULL, NULL, false);
            const OpenAPI_mb_smf_info_t *info = profile ? first_mb_smf_info(profile) : NULL;

            CHECK(info != NULL && info->mbs_session_list != NULL && info->mbs_session_list->count == 1);
            if (profile)
                ogs_nnrf_nfm_free_nf_profile(profile);
        }
        /* nothing changed since: nothing sent */
        smf_mbs_nrf_session_changed(ssm_a);
        CHECK(sent.n == 1);
    }
    forget_sent();

    /* the second: one entry added to the list */
    tmgi = new_tmgi();
    ssm_b = tmgi ? smf_mbs_sess_create(tmgi, true, ssm_v4("10.0.0.2", "232.1.1.2"), "MULTICAST", NULL, NULL, false, NULL) : NULL;
    CHECK(ssm_b != NULL);
    if (ssm_b) {
        smf_mbs_nrf_session_created(ssm_b);
        CHECK(sent.n == 1);
        if (sent.n == 1) {
            CHECK(sent.call[0].op == OpenAPI_patch_operation_add);
            CHECK_STR("ssm4-0a000002-e8010102", sent.call[0].session_key);
            session = sent_session(0, "");
            CHECK(session != NULL && session->mbs_session_id != NULL && session->mbs_session_id->ssm != NULL);
            if (session)
                OpenAPI_mbs_session_free(session);
        }
        CHECK(nf_info->mb_smf.num_of_mbs_session == 2);
    }
    forget_sent();

    /* a broadcast session has no place in the list */
    tmgi = new_tmgi();
    broadcast = tmgi ? smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", area_of_tac("1"), NULL, true, NULL) : NULL;
    CHECK(broadcast != NULL);
    if (broadcast) {
        smf_mbs_nrf_session_created(broadcast);
        smf_mbs_sess_release(broadcast);
        CHECK(sent.n == 0);
    }

    /* the parts of a location dependent session share the TMGI: the entry is added with the first part, replaced with each part
     * that comes or goes, and deleted with the last */
    shared = new_tmgi();
    part1 = shared ? smf_mbs_sess_create(shared, true, NULL, "MULTICAST", area_of_tac("1"), NULL, true, NULL) : NULL;
    part2 = part1 ? smf_mbs_sess_create(shared, false, NULL, "MULTICAST", area_of_tac("3"), NULL, true, NULL) : NULL;
    CHECK(part1 != NULL && part2 != NULL);
    if (part1 && part2) {
        mcc = ogs_plmn_id_mcc_string(&shared->plmn_id);
        mnc = ogs_plmn_id_mnc_string(&shared->plmn_id);
        snprintf(expected, sizeof(expected), "tmgi-%s-%s%s", shared->mbs_service_id, mcc, mnc);
        ogs_free(mcc);
        ogs_free(mnc);

        smf_mbs_nrf_session_created(part1);
        CHECK(sent.n == 1);
        if (sent.n == 1) {
            CHECK(sent.call[0].op == OpenAPI_patch_operation_add);
            CHECK_STR(expected, sent.call[0].session_key);
            session = sent_session(0, "");
            CHECK(area_sessions_of(session) == 1);
            if (session)
                OpenAPI_mbs_session_free(session);
        }
        forget_sent();

        smf_mbs_nrf_session_created(part2);
        CHECK(sent.n == 1);
        if (sent.n == 1) {
            CHECK(sent.call[0].op == OpenAPI_patch_operation_replace);
            CHECK_STR(expected, sent.call[0].session_key);
            session = sent_session(0, "");
            CHECK(area_sessions_of(session) == 2);
            if (session)
                OpenAPI_mbs_session_free(session);
        }
        forget_sent();

        smf_mbs_sess_release(part1);
        CHECK(sent.n == 1);
        if (sent.n == 1) {
            CHECK(sent.call[0].op == OpenAPI_patch_operation_replace);
            session = sent_session(0, "");
            CHECK(area_sessions_of(session) == 1);
            if (session)
                OpenAPI_mbs_session_free(session);
        }
        forget_sent();

        smf_mbs_sess_release(part2);
        CHECK(sent.n == 1);
        if (sent.n == 1) {
            CHECK(sent.call[0].op == OpenAPI_patch_operation__remove);
            CHECK_STR(expected, sent.call[0].session_key);
            CHECK(sent.call[0].value == NULL);
        }
        CHECK(nf_info->mb_smf.num_of_mbs_session == 2);
    }
    forget_sent();

    /* the release deletes the entry, and the list with the last of its entries */
    if (ssm_b) {
        smf_mbs_sess_release(ssm_b);
        CHECK(sent.n == 1);
        if (sent.n == 1) {
            CHECK(sent.call[0].op == OpenAPI_patch_operation__remove);
            CHECK_STR("ssm4-0a000002-e8010102", sent.call[0].session_key);
        }
    }
    forget_sent();
    if (ssm_a) {
        smf_mbs_sess_release(ssm_a);
        CHECK(sent.n == 1);
        if (sent.n == 1) {
            CHECK(sent.call[0].op == OpenAPI_patch_operation__remove);
            CHECK_STR("1", sent.call[0].info_key);
            CHECK(sent.call[0].session_key == NULL);
        }
        CHECK(nf_info->mb_smf.num_of_mbs_session == 0 && nf_info->mb_smf.mbs_session == NULL);
    }
    forget_sent();

    /* the NRF is not reached (the NF is not registered): the list is kept, and the registration that comes brings it */
    OGS_FSM_TRAN(&nrf->sm, &ogs_sbi_nf_state_exception);
    tmgi = new_tmgi();
    ssm_a = tmgi ? smf_mbs_sess_create(tmgi, true, ssm_v4("10.0.0.3", "232.1.1.3"), "MULTICAST", NULL, NULL, false, NULL) : NULL;
    CHECK(ssm_a != NULL);
    if (ssm_a) {
        smf_mbs_nrf_session_created(ssm_a);
        CHECK(sent.n == 0);
        CHECK(nf_info->mb_smf.num_of_mbs_session == 1);
        smf_mbs_sess_release(ssm_a);
        CHECK(sent.n == 0);
        CHECK(nf_info->mb_smf.num_of_mbs_session == 0);
    }

    forget_sent();
    ogs_sbi_nf_instance_remove(nrf);
    reset_nf_instances();
}

/* a discovery request of an SMF for an MB-UPF: the S-NSSAI, the DNN, the serving area of its MB-SMF and the PFCP features */
static bool mb_upf_discovery_matches(ogs_sbi_nf_instance_t *nf_instance, const char *serving_area, const char *features)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    ogs_s_nssai_t s_nssai;
    bool matched;

    memset(&s_nssai, 0, sizeof(s_nssai));
    s_nssai.sst = 1;
    s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    ogs_sbi_discovery_option_add_snssais(option, &s_nssai);
    ogs_sbi_discovery_option_set_dnn(option, (char *)"internet");
    if (serving_area)
        ogs_sbi_discovery_option_set_mbsmf_serving_area(option, serving_area);
    if (features)
        ogs_sbi_discovery_option_set_required_pfcp_features(option, features);
    matched = ogs_sbi_discovery_option_is_matched(nf_instance, OpenAPI_nf_type_SMF, option);
    ogs_sbi_discovery_option_free(option);
    return matched;
}

/*
 * The MbUpfInfo of a registered MB-UPF is kept as it was sent (the S-NSSAIs with their DNNs, the TAIs, the MB-SMF service
 * areas and the PFCP features), the profile the NRF returns holds it again, and a discovery of an MB-UPF by S-NSSAI, DNN,
 * TAI, serving area of the MB-SMF and required PFCP features selects the MB-UPFs that serve them.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.94: “The MB-SMF service area(s) the MB-UPF can serve. If not provided, the MB-UPF can serve any MB-SMF service area.”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “When required-pfcp-features is used as query parameter, the NRF shall return a list of candidate UPFs supporting all the required PFCP features.”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “The NRF may also return UPF profiles not including the "SupportedPfcpFeatures" attribute (e.g. pre-Rel-17 UPFs) but matching the other query parameters.”
 */
static void test_977ecdd1fb1a_1b419ef2604e_fe281a786c76_mb_upf_info_kept_by_the_nrf(void)
{
    ogs_sbi_nf_instance_t *mbupf, *stored;
    ogs_sbi_nf_info_t *nf_info;
    OpenAPI_nf_profile_t *profile, *parsed_profile = NULL, *again;
    OpenAPI_mb_upf_info_t *info = NULL;
    char *text;
    cJSON *json;

    mbupf = ogs_sbi_nf_instance_add();
    CHECK(mbupf != NULL);
    if (!mbupf)
        return;
    ogs_sbi_nf_instance_set_id(mbupf, (char *)"3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c001");
    ogs_sbi_nf_instance_set_type(mbupf, OpenAPI_nf_type_MB_UPF);
    ogs_sbi_nf_instance_set_status(mbupf, OpenAPI_nf_status_REGISTERED);
    nf_info = ogs_sbi_nf_info_add(&mbupf->nf_info_list, OpenAPI_nf_type_MB_UPF);
    CHECK(nf_info != NULL);
    if (!nf_info) {
        ogs_sbi_nf_instance_remove(mbupf);
        return;
    }
    nf_info->mb_upf.served.num_of_slice = 1;
    nf_info->mb_upf.served.slice[0].s_nssai.sst = 1;
    nf_info->mb_upf.served.slice[0].s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    nf_info->mb_upf.served.slice[0].num_of_dnn = 1;
    nf_info->mb_upf.served.slice[0].dnn[0] = ogs_strdup("internet");
    nf_info->mb_upf.num_of_mb_smf_serving_area = 2;
    nf_info->mb_upf.mb_smf_serving_area[0] = ogs_strdup("area-1");
    nf_info->mb_upf.mb_smf_serving_area[1] = ogs_strdup("area-2");
    nf_info->mb_upf.supported_pfcp_features = ogs_strdup("0a01");
    nf_info->mb_upf.served.num_of_nr_tai = 1;
    ogs_plmn_id_build(&nf_info->mb_upf.served.nr_tai[0].plmn_id, 1, 1, 2);
    nf_info->mb_upf.served.nr_tai[0].tac.v = 7;

    /* what the MB-UPF sends */
    profile = ogs_nnrf_nfm_build_nf_profile(mbupf, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL);
    if (!profile) {
        ogs_sbi_nf_instance_remove(mbupf);
        return;
    }
    CHECK(profile->mb_upf_info_list != NULL && profile->mb_upf_info_list->count == 1);
    if (profile->mb_upf_info_list && profile->mb_upf_info_list->count == 1) {
        OpenAPI_map_t *entry = profile->mb_upf_info_list->first->data;

        info = entry ? entry->value : NULL;
    }
    CHECK(info != NULL);
    if (info) {
        CHECK(info->s_nssai_mb_upf_info_list != NULL && info->s_nssai_mb_upf_info_list->count == 1);
        CHECK(info->mb_smf_serving_area != NULL && info->mb_smf_serving_area->count == 2);
        CHECK(info->tai_list != NULL && info->tai_list->count == 1);
        CHECK(info->tai_range_list == NULL);
        CHECK(info->supported_pfcp_features != NULL);
        CHECK_STR("0a01", info->supported_pfcp_features);
    }

    /* what the NRF receives: the JSON text of the profile, parsed, then stored in an NF instance of its own */
    json = OpenAPI_nf_profile_convertToJSON(profile);
    CHECK(json != NULL);
    text = json ? cJSON_PrintUnformatted(json) : NULL;
    if (json)
        cJSON_Delete(json);
    if (text) {
        json = cJSON_Parse(text);
        parsed_profile = json ? OpenAPI_nf_profile_parseFromJSON(json) : NULL;
        if (json)
            cJSON_Delete(json);
        cJSON_free(text);
    }
    CHECK(parsed_profile != NULL);
    stored = ogs_sbi_nf_instance_add();
    CHECK(stored != NULL);
    if (parsed_profile && stored) {
        ogs_sbi_nf_instance_set_id(stored, parsed_profile->nf_instance_id);
        CHECK(ogs_nnrf_nfm_handle_nf_profile(stored, parsed_profile) == true);

        nf_info = ogs_sbi_nf_info_find(&stored->nf_info_list, OpenAPI_nf_type_MB_UPF);
        CHECK(nf_info != NULL);
        if (nf_info) {
            CHECK(nf_info->mb_upf.served.num_of_slice == 1);
            CHECK(nf_info->mb_upf.served.slice[0].num_of_dnn == 1);
            CHECK_STR("internet", nf_info->mb_upf.served.slice[0].dnn[0]);
            CHECK(nf_info->mb_upf.num_of_mb_smf_serving_area == 2);
            CHECK_STR("area-2", nf_info->mb_upf.mb_smf_serving_area[1]);
            CHECK(nf_info->mb_upf.served.num_of_nr_tai == 1 && nf_info->mb_upf.served.nr_tai[0].tac.v == 7);
            CHECK_STR("0a01", nf_info->mb_upf.supported_pfcp_features);
        }

        /* the profile the NRF builds from what it stored carries the same MbUpfInfo */
        again = ogs_nnrf_nfm_build_nf_profile(stored, OpenAPI_service_name_NULL, NULL, false);
        CHECK(again != NULL && again->mb_upf_info_list != NULL && again->mb_upf_info_list->count == 1);
        if (again)
            ogs_nnrf_nfm_free_nf_profile(again);

        /* the S-NSSAI, the DNN and the TAI of a discovery request select the MB-UPF that serves them */
        if (nf_info) {
            ogs_plmn_id_t plmn_id = nf_info->mb_upf.served.nr_tai[0].plmn_id;

            CHECK(discovery_matches(stored, &plmn_id, 1, "internet", 7) == true);
            CHECK(discovery_matches(stored, &plmn_id, 1, "internet", 8) == false);
            CHECK(discovery_matches(stored, &plmn_id, 1, "ims", 7) == false);
            CHECK(discovery_matches(stored, &plmn_id, 2, "internet", 7) == false);
        }

        /* the MB-SMF service area: the MB-UPF that names areas serves those, one that names none serves any */
        CHECK(mb_upf_discovery_matches(stored, "area-1", NULL) == true);
        CHECK(mb_upf_discovery_matches(stored, "area-2", NULL) == true);
        CHECK(mb_upf_discovery_matches(stored, "area-3", NULL) == false);
        CHECK(mb_upf_discovery_matches(stored, NULL, NULL) == true);

        /* the PFCP features: all that are required have to be supported (0a01: bits 2 and 4 of the first octet, bit 1 of the second) */
        CHECK(mb_upf_discovery_matches(stored, NULL, "0a01") == true);
        CHECK(mb_upf_discovery_matches(stored, NULL, "0200") == true);
        CHECK(mb_upf_discovery_matches(stored, NULL, "0001") == true);
        CHECK(mb_upf_discovery_matches(stored, NULL, "0400") == false);
        CHECK(mb_upf_discovery_matches(stored, NULL, "0002") == false);
        CHECK(mb_upf_discovery_matches(stored, NULL, "000001") == false);
        CHECK(mb_upf_discovery_matches(stored, "area-1", "0a01") == true);
        CHECK(mb_upf_discovery_matches(stored, "area-3", "0a01") == false);

        /* a profile without supportedPfcpFeatures is not left out, and without serving areas serves any */
        if (nf_info) {
            ogs_free(nf_info->mb_upf.supported_pfcp_features);
            nf_info->mb_upf.supported_pfcp_features = NULL;
            CHECK(mb_upf_discovery_matches(stored, NULL, "ff") == true);
            ogs_free(nf_info->mb_upf.mb_smf_serving_area[0]);
            ogs_free(nf_info->mb_upf.mb_smf_serving_area[1]);
            nf_info->mb_upf.num_of_mb_smf_serving_area = 0;
            CHECK(mb_upf_discovery_matches(stored, "area-9", NULL) == true);
        }
        ogs_sbi_nf_instance_remove(stored);
    }

    if (parsed_profile)
        OpenAPI_nf_profile_free(parsed_profile);
    ogs_nnrf_nfm_free_nf_profile(profile);
    ogs_sbi_nf_instance_remove(mbupf);
}

/*
 * The required PFCP features and the MB-SMF serving area travel in the query of a discovery request: a request built from a
 * discovery option has them, one that is parsed gives the same option, and features that are not hexadecimal octets are not taken.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “If included, this IE shall contain the serving area of the MB-SMF. It may be included if the target NF type is "MB-UPF".”
 * TS 29.510 V19.8.0 clause 6.1.6.2.13: “Each character in the string shall take a value of "0" to "9", "a" to "f" or "A" to "F" and each two characters shall represent one octet of "UP Function Features" IE (starting from Octet 5, to higher octets).”
 */
static void test_977ecdd1fb1a_5cbcb2066e01_mb_upf_discovery_query(void)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    ogs_sbi_request_t *request;
    ogs_sbi_message_t parsed;

    ogs_sbi_discovery_option_set_required_pfcp_features(option, "zz");
    CHECK(option->required_pfcp_features == NULL);
    ogs_sbi_discovery_option_set_required_pfcp_features(option, "abc");
    CHECK(option->required_pfcp_features == NULL);
    ogs_sbi_discovery_option_set_required_pfcp_features(option, "0aFF");
    CHECK_STR("0aFF", option->required_pfcp_features);
    ogs_sbi_discovery_option_set_mbsmf_serving_area(option, "area-1");

    request = ogs_nnrf_disc_build_discover(OpenAPI_nf_type_MB_UPF, OpenAPI_nf_type_SMF, option);
    CHECK(request != NULL);
    if (request) {
        const char *v = ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_REQUIRED_PFCP_FEATURES);

        CHECK(v != NULL && strcmp(v, "0aFF") == 0);
        v = ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_MBSMF_SERVING_AREA);
        CHECK(v != NULL && strcmp(v, "area-1") == 0);

        /* the path the NRF's server receives it on (the client sets it when it sends) */
        if (!request->h.uri)
            request->h.uri = ogs_strdup("/nnrf-disc/v1/nf-instances");
        memset(&parsed, 0, sizeof(parsed));
        CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
        CHECK(parsed.param.discovery_option != NULL);
        if (parsed.param.discovery_option) {
            CHECK(parsed.param.discovery_option->required_pfcp_features != NULL);
            CHECK_STR("0aFF", parsed.param.discovery_option->required_pfcp_features);
            CHECK(parsed.param.discovery_option->mbsmf_serving_area != NULL);
            CHECK_STR("area-1", parsed.param.discovery_option->mbsmf_serving_area);
        }
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(request);
    }
    ogs_sbi_discovery_option_free(option);
}

/* An MB-SMF registered with a TMGI range, a served TAI, a session with an MBS Service Area and an SSM session */
static ogs_sbi_nf_instance_t *add_mb_smf_with_sessions(void)
{
    static const char *const area_session =
        "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"0a0001\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
        "\"mbsAreaSessions\":{\"3\":{\"areaSessionId\":3,\"mbsServiceArea\":{\"taiList\":"
        "[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000005\"}]}}}}";
    static const char *const ssm_session =
        "{\"mbsSessionId\":{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}}";
    ogs_sbi_nf_instance_t *mbsmf = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_info_t *nf_info;
    ogs_sbi_smf_info_t *served;

    if (!mbsmf)
        return NULL;
    ogs_sbi_nf_instance_set_id(mbsmf, (char *)"3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c003");
    ogs_sbi_nf_instance_set_type(mbsmf, OpenAPI_nf_type_MB_SMF);
    ogs_sbi_nf_instance_set_status(mbsmf, OpenAPI_nf_status_REGISTERED);
    nf_info = ogs_sbi_nf_info_add(&mbsmf->nf_info_list, OpenAPI_nf_type_MB_SMF);
    if (!nf_info) {
        ogs_sbi_nf_instance_remove(mbsmf);
        return NULL;
    }
    served = &nf_info->mb_smf.served;
    served->num_of_nr_tai = 1;
    ogs_plmn_id_build(&served->nr_tai[0].plmn_id, 1, 1, 2);
    served->nr_tai[0].tac.v = 1;
    nf_info->mb_smf.num_of_tmgi_range = 1;
    nf_info->mb_smf.tmgi_range[0].start.v = 0x000100;
    nf_info->mb_smf.tmgi_range[0].end.v = 0x0001ff;
    ogs_plmn_id_build(&nf_info->mb_smf.tmgi_range[0].plmn_id, 1, 1, 2);
    keep_mbs_session(&nf_info->mb_smf, "1", area_session);
    keep_mbs_session(&nf_info->mb_smf, "2", ssm_session);

    return mbsmf;
}

static bool mb_smf_discovery_matches(ogs_sbi_nf_instance_t *mbsmf, const char *list, int area_session_id, int tac)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    bool matched;

    CHECK(ogs_sbi_discovery_option_set_mbs_session_id_list(option, list));
    if (area_session_id >= 0)
        ogs_sbi_discovery_option_set_area_session_id(option, (uint16_t)area_session_id);
    if (tac >= 0) {
        ogs_5gs_tai_t tai;

        memset(&tai, 0, sizeof(tai));
        ogs_plmn_id_build(&tai.plmn_id, 1, 1, 2);
        tai.tac.v = (uint32_t)tac;
        ogs_sbi_discovery_option_set_tai(option, &tai);
    }
    matched = ogs_sbi_discovery_option_is_matched(mbsmf, OpenAPI_nf_type_SMF, option);
    ogs_sbi_discovery_option_free(option);
    return matched;
}

#define TMGI_IN_RANGE   "[{\"tmgi\":{\"mbsServiceId\":\"000123\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}]"
#define TMGI_OF_LIST    "[{\"tmgi\":{\"mbsServiceId\":\"0A0001\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}]"
#define TMGI_UNKNOWN    "[{\"tmgi\":{\"mbsServiceId\":\"0b0001\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}]"
#define TMGI_OTHER_PLMN "[{\"tmgi\":{\"mbsServiceId\":\"000123\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"02\"}}}]"
#define SSM_OF_LIST     "[{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}]"
#define SSM_UNKNOWN     "[{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.2\"}}}]"

static void test_83d511bb475a_fd22573d2f79_mb_smf_discovery_by_mbs_session(void)
{
    ogs_sbi_nf_instance_t *mbsmf = add_mb_smf_with_sessions();
    ogs_sbi_discovery_option_t *option;
    ogs_sbi_request_t *request;
    ogs_sbi_message_t parsed;
    OpenAPI_mbs_session_id_t *id;

    CHECK(mbsmf != NULL);
    if (!mbsmf)
        return;

    /* TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “the mbs-session-id contains a TMGI that is part of a TMGI range (see tmgiRangeList attribute in clause 6.1.6.2.85) registered by the MB-SMF” */
    CHECK(mb_smf_discovery_matches(mbsmf, TMGI_IN_RANGE, -1, -1));
    CHECK(!mb_smf_discovery_matches(mbsmf, TMGI_OTHER_PLMN, -1, -1));
    CHECK(!mb_smf_discovery_matches(mbsmf, TMGI_UNKNOWN, -1, -1));
    /* a TMGI of a range needs the TAI to be one the MB-SMF can serve */
    CHECK(mb_smf_discovery_matches(mbsmf, TMGI_IN_RANGE, -1, 1));
    CHECK(!mb_smf_discovery_matches(mbsmf, TMGI_IN_RANGE, -1, 9));

    /* TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “the mbs-session-id contains a TMGI or an SSM address, that is part of the list of MBS sessions currently served by the MB-SMF (see mbsSessionList attribute in clause 6.1.6.2.85)” */
    CHECK(mb_smf_discovery_matches(mbsmf, TMGI_OF_LIST, -1, -1));
    CHECK(mb_smf_discovery_matches(mbsmf, SSM_OF_LIST, -1, -1));
    CHECK(!mb_smf_discovery_matches(mbsmf, SSM_UNKNOWN, -1, -1));
    /* with a TAI, a session of the list that has an MBS Service Area needs the TAI to be in it, the TAIs of the MB-SMF do not count */
    CHECK(mb_smf_discovery_matches(mbsmf, TMGI_OF_LIST, -1, 5));
    CHECK(!mb_smf_discovery_matches(mbsmf, TMGI_OF_LIST, -1, 1));
    /* one without an MBS Service Area has none for the TAI to be outside of */
    CHECK(mb_smf_discovery_matches(mbsmf, SSM_OF_LIST, -1, 7));

    /* TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “When this IE is present, the NRF shall return an MB-SMF profile that currently serves the MBS Session ID and Area Session ID (see mbsSessionList attribute in clause 6.1.6.2.85).” */
    CHECK(mb_smf_discovery_matches(mbsmf, TMGI_OF_LIST, 3, -1));
    CHECK(!mb_smf_discovery_matches(mbsmf, TMGI_OF_LIST, 4, -1));
    CHECK(mb_smf_discovery_matches(mbsmf, TMGI_OF_LIST, 3, 5));
    CHECK(!mb_smf_discovery_matches(mbsmf, TMGI_OF_LIST, 3, 1));
    /* a TMGI range does not hold an Area Session ID, and a session with no area sessions has none to name */
    CHECK(!mb_smf_discovery_matches(mbsmf, TMGI_IN_RANGE, 3, -1));
    CHECK(!mb_smf_discovery_matches(mbsmf, SSM_OF_LIST, 3, -1));

    /* a list names several sessions: one served is enough */
    CHECK(mb_smf_discovery_matches(mbsmf,
            "[{\"tmgi\":{\"mbsServiceId\":\"0b0001\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
            "{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}]", -1, -1));

    /* TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “If no MB-SMF supporting the mbs-session-id and complying with the other query parameters exists, the NRF shall return an empty response.” */
    CHECK(!mb_smf_discovery_matches(mbsmf, "[{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.2\"},"
            "\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}]", -1, -1));

    /* a discovery with no MBS session does not look at the sessions (the S-NSSAI, DNN and TAI decide as before) */
    option = ogs_sbi_discovery_option_new();
    CHECK(ogs_sbi_discovery_option_is_matched(mbsmf, OpenAPI_nf_type_SMF, option));
    ogs_sbi_discovery_option_free(option);

    /* the list is a JSON array of MbsSessionId, each with a TMGI or an SSM address */
    option = ogs_sbi_discovery_option_new();
    CHECK(!ogs_sbi_discovery_option_set_mbs_session_id_list(option, "not json"));
    CHECK(!ogs_sbi_discovery_option_set_mbs_session_id_list(option, "[]"));
    CHECK(!ogs_sbi_discovery_option_set_mbs_session_id_list(option, "{\"tmgi\":{}}"));
    CHECK(!ogs_sbi_discovery_option_set_mbs_session_id_list(option, "[{\"tmgi\":{\"mbsServiceId\":\"000123\"}}]"));
    CHECK(!ogs_sbi_discovery_option_set_mbs_session_id_list(option, "[{}]"));
    CHECK(option->mbs_session_id_list == NULL);

    /* the one MBS session as the SMF names it */
    id = OpenAPI_mbs_session_id_create(
            OpenAPI_tmgi_create(ogs_strdup("0a0001"), OpenAPI_plmn_id_create(ogs_strdup("001"), ogs_strdup("01"))), NULL, NULL);
    CHECK(ogs_sbi_discovery_option_set_mbs_session_id(option, id));
    OpenAPI_mbs_session_id_free(id);
    ogs_sbi_discovery_option_set_area_session_id(option, 3);

    /* and as the NRF receives it: the query of the request, parsed again */
    request = ogs_nnrf_disc_build_discover(OpenAPI_nf_type_MB_SMF, OpenAPI_nf_type_SMF, option);
    CHECK(request != NULL);
    if (request) {
        const char *v = ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_MBS_SESSION_ID_LIST);

        CHECK(v != NULL && strstr(v, "0a0001") != NULL);
        v = ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_AREA_SESSION_ID);
        CHECK(v != NULL && strcmp(v, "3") == 0);

        if (!request->h.uri)
            request->h.uri = ogs_strdup("/nnrf-disc/v1/nf-instances");
        memset(&parsed, 0, sizeof(parsed));
        CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
        CHECK(parsed.param.discovery_option != NULL);
        if (parsed.param.discovery_option) {
            CHECK(parsed.param.discovery_option->mbs_session_id_list != NULL);
            CHECK_STR(option->mbs_session_id_list, parsed.param.discovery_option->mbs_session_id_list);
            CHECK(parsed.param.discovery_option->has_area_session_id &&
                    parsed.param.discovery_option->area_session_id == 3);
            /* what was parsed finds the session */
            CHECK(ogs_sbi_discovery_option_is_matched(mbsmf, OpenAPI_nf_type_SMF, parsed.param.discovery_option));
            parsed.param.discovery_option->area_session_id = 4;
            CHECK(!ogs_sbi_discovery_option_is_matched(mbsmf, OpenAPI_nf_type_SMF, parsed.param.discovery_option));
        }
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(request);
    }
    ogs_sbi_discovery_option_free(option);
    ogs_sbi_nf_instance_remove(mbsmf);
}

/* In indirect communication the discovery parameters go to the SCP as headers, with the value of the discovery parameter, and the SCP
 * takes them as it takes the query of a discovery request.
 *
 * TS 29.500 V19.7.1 clause 5.2.3.2.7: “The discovery headers shall be used to include any of the discovery query parameters listed in TS 29.510 [8], Table 6.2.3.2.3.1-1.”
 * TS 29.500 V19.7.1 clause 5.2.3.2.7: “The name of each NF service discovery factors header shall be constructed by concatenating the string "3gpp-Sbi-Discovery-" with the name of the conveyed discovery parameter, i.e. "3gpp-Sbi-Discovery-<discovery parameter>".”
 */
static void test_13ee3ac3197e_fd22573d2f79_mb_smf_discovery_scp_headers(void)
{
    ogs_sbi_discovery_option_t *sent = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_t *received = ogs_sbi_discovery_option_new();
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    OpenAPI_mbs_session_id_t *id;
    const char *list, *area;
    char *encoded;

    /* nothing to convey: no header */
    ogs_sbi_set_discovery_mbs_headers(request, sent);
    ogs_sbi_set_discovery_mbs_headers(request, NULL);
    CHECK(ogs_sbi_header_get(request->http.headers, "3gpp-Sbi-Discovery-mbs-session-id-list") == NULL);
    CHECK(ogs_sbi_header_get(request->http.headers, "3gpp-Sbi-Discovery-area-session-id") == NULL);

    id = OpenAPI_mbs_session_id_create(
            OpenAPI_tmgi_create(ogs_strdup("0a0001"), OpenAPI_plmn_id_create(ogs_strdup("001"), ogs_strdup("01"))), NULL, NULL);
    CHECK(ogs_sbi_discovery_option_set_mbs_session_id(sent, id));
    OpenAPI_mbs_session_id_free(id);
    ogs_sbi_discovery_option_set_area_session_id(sent, 3);

    ogs_sbi_set_discovery_mbs_headers(request, sent);
    list = ogs_sbi_header_get(request->http.headers, "3gpp-Sbi-Discovery-mbs-session-id-list");
    area = ogs_sbi_header_get(request->http.headers, "3gpp-Sbi-Discovery-area-session-id");
    CHECK(list != NULL && strcmp(list, sent->mbs_session_id_list) == 0);
    CHECK(area != NULL && strcmp(area, "3") == 0);

    /* the SCP takes the values as it takes those of the query */
    CHECK(list && ogs_sbi_discovery_option_parse_mbs_session_id_list(received, (char *)list) == OGS_OK);
    CHECK(area && ogs_sbi_discovery_option_parse_area_session_id(received, (char *)area) == OGS_OK);
    CHECK(received->mbs_session_id_list != NULL && strcmp(received->mbs_session_id_list, sent->mbs_session_id_list) == 0);
    CHECK(received->has_area_session_id && received->area_session_id == 3);
    ogs_sbi_discovery_option_free(received);

    /* a percent-encoded value (as the headers of the other parameters of this library are) is decoded */
    received = ogs_sbi_discovery_option_new();
    encoded = ogs_sbi_url_encode(sent->mbs_session_id_list);
    CHECK(encoded != NULL && strcmp(encoded, sent->mbs_session_id_list) != 0);
    CHECK(encoded && ogs_sbi_discovery_option_parse_mbs_session_id_list(received, encoded) == OGS_OK);
    CHECK(received->mbs_session_id_list != NULL && strcmp(received->mbs_session_id_list, sent->mbs_session_id_list) == 0);
    if (encoded)
        ogs_free(encoded);
    /* the list is set once */
    CHECK(ogs_sbi_discovery_option_parse_mbs_session_id_list(received, (char *)list) == OGS_ERROR);
    ogs_sbi_discovery_option_free(received);

    /* a value that is not that of the parameter is refused */
    received = ogs_sbi_discovery_option_new();
    CHECK(ogs_sbi_discovery_option_parse_mbs_session_id_list(received, (char *)"not json") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_mbs_session_id_list(received, (char *)"[]") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_area_session_id(received, (char *)"") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_area_session_id(received, (char *)"x1") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_area_session_id(received, (char *)"65536") == OGS_ERROR);
    CHECK(!received->has_area_session_id && received->mbs_session_id_list == NULL);
    CHECK(ogs_sbi_discovery_option_parse_area_session_id(received, (char *)"65535") == OGS_OK && received->area_session_id == 65535);
    ogs_sbi_discovery_option_free(received);

    ogs_sbi_discovery_option_free(sent);
    ogs_sbi_request_free(request);
}

int main(void)
{
    /* ogs_app_initialize() initialises the core library itself */
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_54b6f37a4c26_cc7e3661e1aa_profiles_of_the_smf_and_the_mb_smf();
    test_registration_requests_of_the_mb_smf();
    test_no_mb_smf_without_the_nmbsmf_services();
    test_d96cc8c5e7a7_87d3514b0af9_d285509d3a4a_mb_smf_info_of_the_profile();
    test_24e53bf210ef_the_configured_tmgis_are_in_the_profile();
    test_fe281a786c76_mb_smf_info_kept_by_the_nrf();
    test_977ecdd1fb1a_1b419ef2604e_fe281a786c76_mb_upf_info_kept_by_the_nrf();
    test_977ecdd1fb1a_5cbcb2066e01_mb_upf_discovery_query();
    test_mbs_session_list_kept_by_the_nrf();
    test_mbs_session_list_updated_by_nfupdate();
    test_mbs_session_list_update_refused();
    test_9ca9be296eca_d96cc8c5e7a7_mb_smf_updates_its_sessions_at_the_nrf();
    test_83d511bb475a_fd22573d2f79_mb_smf_discovery_by_mbs_session();
    test_13ee3ac3197e_fd22573d2f79_mb_smf_discovery_scp_headers();

    /* smf.serving is read by the app library, and is not an unknown key of the SMF */
    CHECK(unknown_keys == 0);

    /* the MBS service area of the configuration is freed with the context, and the timers of the TMGIs and of the broadcast contexts
     * are given back */
    smf_self()->mbs_service_area = ogs_calloc(1, sizeof(*smf_self()->mbs_service_area));
    {
        ogs_tmgi_t *tmgi = ogs_calloc(1, sizeof(*tmgi));

        tmgi->mbs_service_id = ogs_strdup("000001");
        tmgi->expiration_time = smf_tmgi_gen_expiration_time(3600);
        ogs_list_add(&smf_self()->tmgi_list, tmgi);
    }
    smf_tmgi_expiry_schedule();
    CHECK(smf_tmgi_expiry_scheduled());
    CHECK(smf_mbs_schedule_context_retry());
    CHECK(smf_mbs_context_retry_scheduled());
    smf_context_final();
    CHECK(smf_self()->mbs_service_area == NULL);
    CHECK(!smf_tmgi_expiry_scheduled());
    CHECK(!smf_mbs_context_retry_scheduled());

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
