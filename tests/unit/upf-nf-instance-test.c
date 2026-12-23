/*
 * Unit test of the NF instances the UPF process registers at the NRF: the UPF and the MB-UPF collocated with it.
 *
 * The profile of the MB-UPF carries its MbUpfInfo (the S-NSSAIs with their DNNs, the MB-SMF service areas, the TAIs, and the
 * PFCP features of its UP Function Features); the UPF and the MB-UPF list each other as collocated; the NF profile of
 * either has the address of the PFCP server. This file is self-contained (its own main): it runs on its own with
 * `meson test upf-nf-instance`.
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

#define CHECK_STR(expected, actual) do { \
    const char *a_ = (actual); \
    checks++; \
    if (!a_ || strcmp((expected), a_) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", \
                __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
} while (0)

/* The SBI client is only configured here (no socket is opened, nothing is sent). */
static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n"
    "upf:\n"
    "  sbi:\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.10:7777\n"
    "  pfcp:\n"
    "    server:\n"
    "      - address: 127.0.0.7\n"
    "  gtpu:\n"
    "    server:\n"
    "      - address: 127.0.0.7\n"
    "  session:\n"
    "    - subnet: 10.45.0.0/16\n"
    "      gateway: 10.45.0.1\n"
    "  mbs:\n"
    "    info:\n"
    "      - s_nssai:\n"
    "          - sst: 1\n"
    "            dnn:\n"
    "              - internet\n"
    "          - sst: 2\n"
    "            sd: 000080\n"
    "            dnn:\n"
    "              - internet\n"
    "              - ims\n"
    "        mb_smf_serving_area:\n"
    "          - area-1\n"
    "          - area-2\n"
    "        tai:\n"
    "          - plmn_id:\n"
    "              mcc: 001\n"
    "              mnc: 01\n"
    "            tac: 1\n";

static int upf_context_setup(void)
{
    char dir[] = "/tmp/upf-nf-instance-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "upf-nf-instance", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/upf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("upf") != OGS_OK) return OGS_ERROR;
    ogs_gtp_context_init(OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    ogs_sbi_context_init(OpenAPI_nf_type_UPF);
    upf_context_init();
    if (ogs_gtp_context_parse_config("upf", "smf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("upf", "smf") != OGS_OK) return OGS_ERROR;
    if (ogs_sbi_context_parse_config("upf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (upf_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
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

static bool has_address(const OpenAPI_list_t *addresses, const char *expected)
{
    OpenAPI_lnode_t *node;

    if (!addresses)
        return false;
    OpenAPI_list_for_each(addresses, node)
        if (node->data && strcmp(node->data, expected) == 0)
            return true;
    return false;
}

static const OpenAPI_mb_upf_info_t *first_mb_upf_info(const OpenAPI_nf_profile_t *profile, char **key)
{
    OpenAPI_map_t *entry = NULL;

    if (!profile->mb_upf_info_list || profile->mb_upf_info_list->count != 1)
        return NULL;
    entry = profile->mb_upf_info_list->first->data;
    if (key)
        *key = entry ? entry->key : NULL;
    return entry ? entry->value : NULL;
}

/*
 * The profile of the MB-UPF has the nfType MB_UPF and mbUpfInfoList, a map of MbUpfInfo whose keys are JSON strings of at
 * most 32 characters; the profile of the UPF it is collocated with has no mbUpfInfoList. The UPF profile lists the
 * MB-UPF in its collocatedNfInstances and the other way round, each with the identity of the NF instance.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “MB-UPF specific data. The key of the map shall be a (unique) valid JSON string per clause 7 of IETF RFC 8259 [22], with a maximum of 32 characters.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “a MB-UPF collocated with a UPF.”
 */
static void test_408098438742_the_mb_upf_registers_its_mb_upf_info_list(void)
{
    ogs_sbi_nf_instance_t *upf, *mbs;
    OpenAPI_nf_profile_t *upf_profile = NULL, *mbs_profile = NULL;
    const OpenAPI_collocated_nf_instance_t *entry;
    char *key = NULL;

    upf_sbi_build_nf_instances();
    upf = ogs_sbi_self()->nf_instance;
    mbs = upf_sbi_mbs_nf_instance();

    CHECK(upf != NULL && upf->id != NULL);
    CHECK(mbs != NULL);
    if (!mbs)
        return;
    CHECK(mbs->nf_type == OpenAPI_nf_type_MB_UPF);
    CHECK(upf->id && mbs->id && strcmp(upf->id, mbs->id) != 0);

    mbs_profile = ogs_nnrf_nfm_build_nf_profile(mbs, OpenAPI_service_name_NULL, NULL, false);
    CHECK(mbs_profile != NULL);
    if (mbs_profile) {
        CHECK(mbs_profile->nf_type == OpenAPI_nf_type_MB_UPF);
        CHECK(first_mb_upf_info(mbs_profile, &key) != NULL);
        CHECK(key != NULL && strlen(key) > 0 && strlen(key) <= 32);
        entry = collocated_entry(mbs_profile, OpenAPI_collocated_nf_type_UPF);
        CHECK(entry != NULL);
        CHECK(entry != NULL && upf->id && strcmp(entry->nf_instance_id, upf->id) == 0);
    }

    upf_profile = ogs_nnrf_nfm_build_nf_profile(upf, OpenAPI_service_name_NULL, NULL, false);
    CHECK(upf_profile != NULL);
    if (upf_profile) {
        CHECK(upf_profile->nf_type == OpenAPI_nf_type_UPF);
        CHECK(upf_profile->mb_upf_info_list == NULL);
        entry = collocated_entry(upf_profile, OpenAPI_collocated_nf_type_MB_UPF);
        CHECK(entry != NULL);
        CHECK(entry != NULL && mbs->id && strcmp(entry->nf_instance_id, mbs->id) == 0);
    }

    if (mbs_profile)
        ogs_nnrf_nfm_free_nf_profile(mbs_profile);
    if (upf_profile)
        ogs_nnrf_nfm_free_nf_profile(upf_profile);
}

/*
 * The sNssaiMbUpfInfoList of the MbUpfInfo holds the S-NSSAIs of upf.mbs.info, each with its DNNs; the other attributes of
 * the info (the MB-SMF service areas, the TAIs) are in the MbUpfInfo too.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.94: “List of parameters supported by the MB-UPF per S-NSSAI.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.94: “The MB-SMF service area(s) the MB-UPF can serve.”
 */
static void test_cbb408c2fe8f_the_s_nssai_list_of_the_mb_upf_info(void)
{
    ogs_sbi_nf_instance_t *mbs = upf_sbi_mbs_nf_instance();
    OpenAPI_nf_profile_t *profile = NULL;
    const OpenAPI_mb_upf_info_t *info = NULL;
    OpenAPI_lnode_t *node;
    int n = 0;

    CHECK(mbs != NULL);
    if (!mbs)
        return;
    profile = ogs_nnrf_nfm_build_nf_profile(mbs, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL);
    if (!profile)
        return;
    info = first_mb_upf_info(profile, NULL);
    CHECK(info != NULL);
    if (!info) {
        ogs_nnrf_nfm_free_nf_profile(profile);
        return;
    }

    CHECK(info->s_nssai_mb_upf_info_list != NULL && info->s_nssai_mb_upf_info_list->count == 2);
    if (info->s_nssai_mb_upf_info_list) {
        OpenAPI_list_for_each(info->s_nssai_mb_upf_info_list, node) {
            const OpenAPI_snssai_upf_info_item_t *item = node->data;

            CHECK(item != NULL && item->s_nssai != NULL && item->dnn_upf_info_list != NULL);
            if (!item || !item->s_nssai || !item->dnn_upf_info_list)
                continue;
            if (item->s_nssai->sst == 1) {
                CHECK(item->s_nssai->sd == NULL);
                CHECK(item->dnn_upf_info_list->count == 1);
                n++;
            } else if (item->s_nssai->sst == 2) {
                CHECK_STR("000080", item->s_nssai->sd);
                CHECK(item->dnn_upf_info_list->count == 2);
                n++;
            }
        }
    }
    CHECK(n == 2);

    CHECK(info->mb_smf_serving_area != NULL && info->mb_smf_serving_area->count == 2);
    CHECK(info->tai_list != NULL && info->tai_list->count == 1);

    ogs_nnrf_nfm_free_nf_profile(profile);
}

/*
 * The supportedPfcpFeatures string of the MbUpfInfo is the UP Function Features IE the MB-UPF sets in its PFCP
 * Association Setup Response, from Octet 5, as two hexadecimal characters for each octet.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.94: “A string used to indicate the PFCP features supported by the MB-UPF, which encodes the "UP Function Features" IE as specified in Table 8.2.25-1 of TS 29.244 [21] (starting from Octet 5), in hexadecimal representation.”
 */
static void test_d1694a77810c_the_pfcp_features_of_the_mb_upf_info(void)
{
    ogs_sbi_nf_instance_t *mbs = upf_sbi_mbs_nf_instance();
    OpenAPI_nf_profile_t *profile = NULL;
    const OpenAPI_mb_upf_info_t *info = NULL;
    const unsigned char *octets = (const unsigned char *)&ogs_pfcp_self()->up_function_features;
    const char *features;
    int i, len = ogs_pfcp_self()->up_function_features_len;

    CHECK(mbs != NULL);
    if (!mbs)
        return;
    profile = ogs_nnrf_nfm_build_nf_profile(mbs, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL);
    info = profile ? first_mb_upf_info(profile, NULL) : NULL;
    CHECK(info != NULL);
    features = info ? info->supported_pfcp_features : NULL;
    CHECK(features != NULL);
    if (features) {
        /* the octets of the IE that the MB-UPF sends, one pair of characters each */
        CHECK(len > 0 && strlen(features) == (size_t)(2 * len));
        for (i = 0; i < len && strlen(features) == (size_t)(2 * len); i++) {
            char pair[3];

            snprintf(pair, sizeof(pair), "%c%c", features[2 * i], features[2 * i + 1]);
            CHECK(isxdigit((unsigned char)pair[0]) && isxdigit((unsigned char)pair[1]));
            CHECK(strtoul(pair, NULL, 16) == octets[i]);
        }
        /* octet 5 of the IE: the first feature byte (FTUP is the bit 4 of it, which this UPF sets) */
        CHECK(ogs_pfcp_self()->up_function_features.ftup == 1);
        CHECK(strtoul((char[3]){ features[0], features[1], 0 }, NULL, 16) & 0x10);
    }

    if (profile)
        ogs_nnrf_nfm_free_nf_profile(profile);
}

/*
 * Both profiles have the address of the PFCP server, which an SMF or MB-SMF that discovers them connects to.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “At least one of the addressing parameters (fqdn, ipv4address or ipv6adress) shall be included in the NF Profile.”
 */
static void test_408098438742_the_profiles_carry_the_pfcp_address(void)
{
    ogs_sbi_nf_instance_t *upf = ogs_sbi_self()->nf_instance, *mbs = upf_sbi_mbs_nf_instance();
    OpenAPI_nf_profile_t *profile = NULL;

    CHECK(mbs != NULL);
    if (!mbs)
        return;

    profile = ogs_nnrf_nfm_build_nf_profile(upf, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL);
    if (profile) {
        CHECK(has_address(profile->ipv4_addresses, "127.0.0.7"));
        ogs_nnrf_nfm_free_nf_profile(profile);
    }
    profile = ogs_nnrf_nfm_build_nf_profile(mbs, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL);
    if (profile) {
        CHECK(has_address(profile->ipv4_addresses, "127.0.0.7"));
        ogs_nnrf_nfm_free_nf_profile(profile);
    }
}

/*
 * The registration is a PUT on the resource of the NF instance with its own profile, one for the UPF and one for the
 * MB-UPF, each by its identity; the profile of the MB-UPF in the request has the nfType MB_UPF and the mbUpfInfoList.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “MB-UPF specific data. The key of the map shall be a (unique) valid JSON string per clause 7 of IETF RFC 8259 [22], with a maximum of 32 characters.”
 */
static void test_408098438742_the_registration_requests(void)
{
    ogs_sbi_nf_instance_t *upf = ogs_sbi_self()->nf_instance, *mbs = upf_sbi_mbs_nf_instance();
    ogs_sbi_request_t *request;
    cJSON *json, *item;

    CHECK(mbs != NULL);
    if (!mbs)
        return;

    request = ogs_nnrf_nfm_build_register_for(mbs);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR(OGS_SBI_HTTP_METHOD_PUT, request->h.method);
        CHECK_STR(mbs->id, request->h.resource.component[1]);
        json = request->http.content ? cJSON_Parse(request->http.content) : NULL;
        CHECK(json != NULL);
        if (json) {
            item = cJSON_GetObjectItemCaseSensitive(json, "nfType");
            CHECK(item && item->valuestring && strcmp(item->valuestring, "MB_UPF") == 0);
            item = cJSON_GetObjectItemCaseSensitive(json, "mbUpfInfoList");
            CHECK(item != NULL && cJSON_IsObject(item) && cJSON_GetArraySize(item) == 1);
            cJSON_Delete(json);
        }
        ogs_sbi_request_free(request);
    }

    request = ogs_nnrf_nfm_build_register();
    CHECK(request != NULL);
    if (request) {
        CHECK_STR(OGS_SBI_HTTP_METHOD_PUT, request->h.method);
        CHECK_STR(upf->id, request->h.resource.component[1]);
        json = request->http.content ? cJSON_Parse(request->http.content) : NULL;
        CHECK(json != NULL);
        if (json) {
            item = cJSON_GetObjectItemCaseSensitive(json, "nfType");
            CHECK(item && item->valuestring && strcmp(item->valuestring, "UPF") == 0);
            CHECK(cJSON_GetObjectItemCaseSensitive(json, "mbUpfInfoList") == NULL);
            cJSON_Delete(json);
        }
        ogs_sbi_request_free(request);
    }
}

int main(void)
{
    /* ogs_app_initialize() initialises the core library itself */
    if (upf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the UPF context\n");
        return 2;
    }

    test_408098438742_the_mb_upf_registers_its_mb_upf_info_list();
    test_cbb408c2fe8f_the_s_nssai_list_of_the_mb_upf_info();
    test_d1694a77810c_the_pfcp_features_of_the_mb_upf_info();
    test_408098438742_the_profiles_carry_the_pfcp_address();
    test_408098438742_the_registration_requests();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
