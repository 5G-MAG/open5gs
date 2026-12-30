/*
 * Unit test of how the NF discovery selects the NF: the tai-list parameter, the supported-features parameter, the AMF that acts
 * as a backup for a GUAMI, the AMF Region and the AMF Set of a query for an AMF, the preferences of a query, the combined SMF/PGW-C,
 * the NF instance a consumer selects by priority and weight, and the address and FQDN a consumer takes from the profile it gets.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test nrf-discovery-selection`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"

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
    "    locality: dc-9\n"
    "    server:\n"
    "      - address: 127.0.0.16\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.10:7777\n";

static int setup(void)
{
    char dir[] = "/tmp/nrf-discovery-selection-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "nrf-discovery-selection", "-c", path, NULL };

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
    if (ogs_sbi_context_parse_config("nef", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

static ogs_sbi_nf_instance_t *new_instance(OpenAPI_nf_type_e type, const char *id)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_add();

    ogs_assert(nf_instance);
    ogs_sbi_nf_instance_set_id(nf_instance, (char *)id);
    ogs_sbi_nf_instance_set_type(nf_instance, type);
    ogs_sbi_nf_instance_set_status(nf_instance, OpenAPI_nf_status_REGISTERED);
    return nf_instance;
}

static ogs_5gs_tai_t make_tai(uint32_t tac)
{
    ogs_5gs_tai_t tai;

    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&tai.plmn_id, 1, 1, 2);
    tai.tac.v = tac;
    return tai;
}

static ogs_sockaddr_t *make_addr(const char *ip)
{
    ogs_sockaddr_t *addr = NULL;

    ogs_assert(OGS_OK == ogs_getaddrinfo(&addr, AF_UNSPEC, ip, 7777, 0));
    return addr;
}

/* the request an NRF receives: the one a consumer builds, with the path the client sets when it sends */
static int parse_at_the_nrf(ogs_sbi_request_t *request, ogs_sbi_message_t *parsed)
{
    if (!request->h.uri)
        request->h.uri = ogs_strdup("/nnrf-disc/v1/nf-instances");
    memset(parsed, 0, sizeof(*parsed));
    return ogs_sbi_parse_request(parsed, request);
}

/*
 * The tai-list of the discovery is in the request the consumer builds, as the JSON array of Tai, and the NRF reads the same list
 * from it.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “If included, this IE shall contain the Tracking Area Identities requested to be supported by the NFs being discovered.”
 */
static void test_ce03f27d926b_the_request_carries_the_tai_list(void)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    ogs_sbi_request_t *request;
    ogs_sbi_message_t parsed;
    ogs_5gs_tai_t tai1 = make_tai(1), tai2 = make_tai(0x10);

    ogs_sbi_discovery_option_add_tai_list(option, &tai1);
    ogs_sbi_discovery_option_add_tai_list(option, &tai2);

    request = ogs_nnrf_disc_build_discover(OpenAPI_nf_type_MB_SMF, OpenAPI_nf_type_NEF, option);
    CHECK(request != NULL);
    if (request) {
        const char *v = ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_TAI_LIST);
        cJSON *array = v ? cJSON_Parse(v) : NULL;

        CHECK(v != NULL);
        CHECK(array != NULL && cJSON_IsArray(array) && cJSON_GetArraySize(array) == 2);
        if (array && cJSON_GetArraySize(array) == 2) {
            cJSON *first = cJSON_GetArrayItem(array, 0), *second = cJSON_GetArrayItem(array, 1);
            cJSON *plmn = cJSON_GetObjectItemCaseSensitive(first, "plmnId");

            CHECK_STR("001", cJSON_GetObjectItemCaseSensitive(plmn, "mcc") ?
                    cJSON_GetObjectItemCaseSensitive(plmn, "mcc")->valuestring : NULL);
            CHECK_STR("000001", cJSON_GetObjectItemCaseSensitive(first, "tac") ?
                    cJSON_GetObjectItemCaseSensitive(first, "tac")->valuestring : NULL);
            CHECK_STR("000010", cJSON_GetObjectItemCaseSensitive(second, "tac") ?
                    cJSON_GetObjectItemCaseSensitive(second, "tac")->valuestring : NULL);
        }
        if (array)
            cJSON_Delete(array);

        CHECK(parse_at_the_nrf(request, &parsed) == OGS_OK);
        CHECK(parsed.param.discovery_option != NULL);
        if (parsed.param.discovery_option) {
            CHECK(parsed.param.discovery_option->num_of_tai_list == 2);
            if (parsed.param.discovery_option->num_of_tai_list == 2) {
                CHECK(parsed.param.discovery_option->tai_list[0].tac.v == 1);
                CHECK(parsed.param.discovery_option->tai_list[1].tac.v == 0x10);
                CHECK(memcmp(&parsed.param.discovery_option->tai_list[1].plmn_id, &tai2.plmn_id, OGS_PLMN_ID_LEN) == 0);
            }
        }
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(request);
    }
    ogs_sbi_discovery_option_free(option);
}

/* A value that is not a list of at least one Tai is refused; a list the SCP receives in the header is percent-encoded */
static void test_ce03f27d926b_the_tai_list_is_an_array_of_tai(void)
{
    ogs_sbi_discovery_option_t *option;

    option = ogs_sbi_discovery_option_new();
    CHECK(ogs_sbi_discovery_option_parse_tai_list(option, (char *)"[]") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_tai_list(option, (char *)"{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000001\"}") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_tai_list(option, (char *)"[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}]") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_tai_list(option, (char *)"not a list") == OGS_ERROR);
    CHECK(option->num_of_tai_list == 0);

    CHECK(ogs_sbi_discovery_option_parse_tai_list(option,
                (char *)"%5B%7B%22plmnId%22%3A%7B%22mcc%22%3A%22001%22%2C%22mnc%22%3A%2201%22%7D%2C%22tac%22%3A%22000007%22%7D%5D") == OGS_OK);
    CHECK(option->num_of_tai_list == 1);
    CHECK(option->num_of_tai_list == 1 && option->tai_list[0].tac.v == 7);
    ogs_sbi_discovery_option_free(option);
}

static bool matched_by(ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_discovery_option_t *option)
{
    return ogs_sbi_discovery_option_is_matched(nf_instance, OpenAPI_nf_type_NEF, option);
}

static ogs_sbi_discovery_option_t *option_with_tais(uint32_t first, uint32_t second)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    ogs_5gs_tai_t tai1 = make_tai(first), tai2 = make_tai(second);

    ogs_sbi_discovery_option_add_tai_list(option, &tai1);
    ogs_sbi_discovery_option_add_tai_list(option, &tai2);
    return option;
}

/*
 * The NRF returns the AMFs and the MB-SMFs that support all the TAIs of the list: the TAIs and the ranges of TAIs of their
 * profiles, and any TAI when the profile has none.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “The NRF shall return NFs which support all the TAIs in the list.”
 */
static void test_ce03f27d926b_the_nrf_returns_the_nfs_that_support_all_the_tais(void)
{
    ogs_sbi_nf_instance_t *amf1, *amf2, *amf3, *mbsmf, *udm;
    ogs_sbi_nf_info_t *nf_info;
    ogs_sbi_discovery_option_t *option;

    /* an AMF with the TACs 1 and 2, one with the range 5 to 9, one with no TAI (it serves any) */
    amf1 = new_instance(OpenAPI_nf_type_AMF, "3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c101");
    nf_info = ogs_sbi_nf_info_add(&amf1->nf_info_list, OpenAPI_nf_type_AMF);
    nf_info->amf.num_of_nr_tai = 2;
    nf_info->amf.nr_tai[0] = make_tai(1);
    nf_info->amf.nr_tai[1] = make_tai(2);

    amf2 = new_instance(OpenAPI_nf_type_AMF, "3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c102");
    nf_info = ogs_sbi_nf_info_add(&amf2->nf_info_list, OpenAPI_nf_type_AMF);
    nf_info->amf.num_of_nr_tai_range = 1;
    ogs_plmn_id_build(&nf_info->amf.nr_tai_range[0].plmn_id, 1, 1, 2);
    nf_info->amf.nr_tai_range[0].num_of_tac_range = 1;
    nf_info->amf.nr_tai_range[0].start[0].v = 5;
    nf_info->amf.nr_tai_range[0].end[0].v = 9;

    amf3 = new_instance(OpenAPI_nf_type_AMF, "3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c103");
    nf_info = ogs_sbi_nf_info_add(&amf3->nf_info_list, OpenAPI_nf_type_AMF);
    CHECK(nf_info != NULL);

    mbsmf = new_instance(OpenAPI_nf_type_MB_SMF, "3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c104");
    nf_info = ogs_sbi_nf_info_add(&mbsmf->nf_info_list, OpenAPI_nf_type_MB_SMF);
    nf_info->mb_smf.served.num_of_nr_tai = 3;
    nf_info->mb_smf.served.nr_tai[0] = make_tai(1);
    nf_info->mb_smf.served.nr_tai[1] = make_tai(2);
    nf_info->mb_smf.served.nr_tai[2] = make_tai(3);

    /* an NF whose profile does not list the TAIs it serves is not held to the list */
    udm = new_instance(OpenAPI_nf_type_UDM, "3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c105");

    option = option_with_tais(1, 2);
    CHECK(matched_by(amf1, option) == true);
    CHECK(matched_by(amf2, option) == false);
    CHECK(matched_by(amf3, option) == true);
    CHECK(matched_by(mbsmf, option) == true);
    CHECK(matched_by(udm, option) == true);
    ogs_sbi_discovery_option_free(option);

    /* one TAI that the NF does not serve is enough to leave it out */
    option = option_with_tais(1, 3);
    CHECK(matched_by(amf1, option) == false);
    CHECK(matched_by(amf3, option) == true);
    CHECK(matched_by(mbsmf, option) == true);
    ogs_sbi_discovery_option_free(option);

    option = option_with_tais(1, 4);
    CHECK(matched_by(mbsmf, option) == false);
    CHECK(matched_by(amf3, option) == true);
    ogs_sbi_discovery_option_free(option);

    option = option_with_tais(5, 9);
    CHECK(matched_by(amf2, option) == true);
    CHECK(matched_by(amf1, option) == false);
    ogs_sbi_discovery_option_free(option);

    option = option_with_tais(5, 10);
    CHECK(matched_by(amf2, option) == false);
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}

/* An NF profile as the NF sends it to the NRF, stored in an NF instance of the NRF */
static ogs_sbi_nf_instance_t *registered_profile(const char *json_text)
{
    cJSON *json = cJSON_Parse(json_text);
    OpenAPI_nf_profile_t *profile = json ? OpenAPI_nf_profile_parseFromJSON(json) : NULL;
    ogs_sbi_nf_instance_t *stored = NULL;

    if (json)
        cJSON_Delete(json);
    CHECK(profile != NULL);
    if (!profile)
        return NULL;
    stored = ogs_sbi_nf_instance_add();
    CHECK(stored != NULL);
    if (stored) {
        ogs_sbi_nf_instance_set_id(stored, profile->nf_instance_id);
        CHECK(ogs_nnrf_nfm_handle_nf_profile(stored, profile) == true);
    }
    OpenAPI_nf_profile_free(profile);
    return stored;
}

/*
 * The tai-list of the discovery is held to the NEFs, NWDAFs, DCCFs and MFAFs as it is to the AMFs and the MB-SMFs: the NRF returns the
 * ones whose NefInfo, NwdafInfo, DccfInfo and MfafInfo (taiList and taiRangeList) support all the TAIs, and the ones that list none.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “The NRF shall return NFs which support all the TAIs in the list.”
 */
static void test_ce03f27d926b_the_nrf_applies_the_list_to_nef_nwdaf_dccf_and_mfaf(void)
{
    static const char *const head = "{\"nfStatus\":\"REGISTERED\",";
    ogs_sbi_nf_instance_t *nef, *nwdaf, *nwdaf_listed, *dccf, *mfaf, *nef_no_info;
    ogs_sbi_discovery_option_t *option;
    char text[1024];

    snprintf(text, sizeof(text),
            "%s\"nfType\":\"NEF\",\"nfInstanceId\":\"3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c201\","
            "\"nefInfo\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000001\"},"
            "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000002\"}]}}", head);
    nef = registered_profile(text);
    snprintf(text, sizeof(text),
            "%s\"nfType\":\"NWDAF\",\"nfInstanceId\":\"3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c202\","
            "\"nwdafInfo\":{\"taiRangeList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},"
            "\"tacRangeList\":[{\"start\":\"000005\",\"end\":\"000009\"}]}]}}", head);
    nwdaf = registered_profile(text);
    snprintf(text, sizeof(text),
            "%s\"nfType\":\"NWDAF\",\"nfInstanceId\":\"3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c203\","
            "\"nwdafInfoList\":{\"1\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000001\"}]},"
            "\"2\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000002\"}]}}}", head);
    nwdaf_listed = registered_profile(text);
    snprintf(text, sizeof(text),
            "%s\"nfType\":\"DCCF\",\"nfInstanceId\":\"3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c204\","
            "\"dccfInfo\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000001\"}]}}", head);
    dccf = registered_profile(text);
    snprintf(text, sizeof(text),
            "%s\"nfType\":\"MFAF\",\"nfInstanceId\":\"3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c205\",\"mfafInfo\":{}}", head);
    mfaf = registered_profile(text);
    snprintf(text, sizeof(text),
            "%s\"nfType\":\"NEF\",\"nfInstanceId\":\"3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c206\"}", head);
    nef_no_info = registered_profile(text);

    /* the TAIs 1 and 2: the NEF serves both, the second NWDAF has them in two NwdafInfo, the first NWDAF serves 5 to 9, the DCCF only 1 */
    option = option_with_tais(1, 2);
    CHECK(nef && matched_by(nef, option) == true);
    CHECK(nwdaf && matched_by(nwdaf, option) == false);
    CHECK(nwdaf_listed && matched_by(nwdaf_listed, option) == true);
    CHECK(dccf && matched_by(dccf, option) == false);
    CHECK(mfaf && matched_by(mfaf, option) == true);
    CHECK(nef_no_info && matched_by(nef_no_info, option) == true);
    ogs_sbi_discovery_option_free(option);

    option = option_with_tais(1, 3);
    CHECK(nef && matched_by(nef, option) == false);
    CHECK(nwdaf_listed && matched_by(nwdaf_listed, option) == false);
    CHECK(dccf && matched_by(dccf, option) == false);
    CHECK(mfaf && matched_by(mfaf, option) == true);
    ogs_sbi_discovery_option_free(option);

    option = option_with_tais(6, 9);
    CHECK(nwdaf && matched_by(nwdaf, option) == true);
    CHECK(nef && matched_by(nef, option) == false);
    ogs_sbi_discovery_option_free(option);

    option = option_with_tais(1, 1);
    CHECK(dccf && matched_by(dccf, option) == true);
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}

/*
 * The supported-features of the discovery are in the request the consumer builds and the NRF reads them from it; they are
 * hexadecimal, as the features of an NF service are.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “List of features required to be supported by the target Network Function.”
 */
static void test_956c70198c7d_the_request_carries_the_supported_features(void)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    ogs_sbi_request_t *request;
    ogs_sbi_message_t parsed;

    ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_nmbsmf_mbssession);
    option->supported_features = 0x2;

    request = ogs_nnrf_disc_build_discover(OpenAPI_nf_type_MB_SMF, OpenAPI_nf_type_NEF, option);
    CHECK(request != NULL);
    if (request) {
        const char *v = ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_SUPPORTED_FEATURES);

        CHECK(v != NULL && strcmp(v, "2") == 0);

        CHECK(parse_at_the_nrf(request, &parsed) == OGS_OK);
        CHECK(parsed.param.discovery_option != NULL);
        CHECK(parsed.param.discovery_option != NULL && parsed.param.discovery_option->supported_features == 0x2);
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(request);
    }
    ogs_sbi_discovery_option_free(option);

    /* a value that is not hexadecimal is not taken */
    option = ogs_sbi_discovery_option_new();
    CHECK(ogs_sbi_discovery_option_parse_supported_features(option, (char *)"zz") == OGS_ERROR);
    CHECK(option->supported_features == 0);
    CHECK(ogs_sbi_discovery_option_parse_supported_features(option, (char *)"1A") == OGS_OK);
    CHECK(option->supported_features == 0x1a);
    ogs_sbi_discovery_option_free(option);
}

static ogs_sbi_nf_instance_t *mb_smf_with_features(const char *id, const char *features)
{
    ogs_sbi_nf_instance_t *mbsmf = new_instance(OpenAPI_nf_type_MB_SMF, id);
    ogs_sbi_nf_service_t *service;

    service = ogs_sbi_nf_service_add(mbsmf, "mbssession", OpenAPI_service_name_nmbsmf_mbssession, OpenAPI_uri_scheme_http);
    if (features)
        service->supported_features = ogs_strdup(features);
    service = ogs_sbi_nf_service_add(mbsmf, "tmgi", OpenAPI_service_name_nmbsmf_tmgi, OpenAPI_uri_scheme_http);
    CHECK(service != NULL);
    return mbsmf;
}

/*
 * The NRF returns the NFs whose service supports the features, and takes the parameter only with one service name.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “This IE may be present only if the service-names attribute is present and if it contains a single service-name. It shall be ignored by the NRF otherwise.”
 * TS 29.532 V19.3.0 clause 6.2.8: “The NF service consumer may use the feature for selecting an MB-SMF supporting the NrRedCapUeInfo (as defined in 3GPP TS 29.571 [18]) and communicating the same to the NG-RAN.”
 */
static void test_956c70198c7d_the_nrf_returns_the_mb_smf_that_supports_the_feature(void)
{
    ogs_sbi_nf_instance_t *with_redcap, *without_features, *other_features, *more_features;
    ogs_sbi_discovery_option_t *option;

    with_redcap = mb_smf_with_features("3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c201", "2");
    without_features = mb_smf_with_features("3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c202", NULL);
    other_features = mb_smf_with_features("3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c203", "1");
    more_features = mb_smf_with_features("3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c204", "3");

    /* the feature REDCAP is the feature number 2: the bit 0x2 */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_nmbsmf_mbssession);
    option->supported_features = 0x2;
    CHECK(matched_by(with_redcap, option) == true);
    CHECK(matched_by(without_features, option) == false);
    CHECK(matched_by(other_features, option) == false);
    CHECK(matched_by(more_features, option) == true);
    ogs_sbi_discovery_option_free(option);

    /* every feature asked for is needed */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_nmbsmf_mbssession);
    option->supported_features = 0x3;
    CHECK(matched_by(with_redcap, option) == false);
    CHECK(matched_by(more_features, option) == true);
    ogs_sbi_discovery_option_free(option);

    /* with two service names the parameter is ignored */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_nmbsmf_mbssession);
    ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_nmbsmf_tmgi);
    option->supported_features = 0x2;
    CHECK(matched_by(without_features, option) == true);
    ogs_sbi_discovery_option_free(option);

    /* without the parameter no feature is needed */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_nmbsmf_mbssession);
    CHECK(matched_by(without_features, option) == true);
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}

static ogs_guami_t make_guami(uint8_t pointer)
{
    ogs_guami_t guami;

    memset(&guami, 0, sizeof(guami));
    ogs_plmn_id_build(&guami.plmn_id, 1, 1, 2);
    ogs_amf_id_build(&guami.amf_id, 2, 1, pointer);
    return guami;
}

static ogs_sbi_nf_instance_t *new_amf(const char *id, uint8_t pointer)
{
    ogs_sbi_nf_instance_t *amf = new_instance(OpenAPI_nf_type_AMF, id);
    ogs_sbi_nf_info_t *nf_info = ogs_sbi_nf_info_add(&amf->nf_info_list, OpenAPI_nf_type_AMF);

    nf_info->amf.num_of_guami = 1;
    nf_info->amf.guami[0] = make_guami(pointer);
    return amf;
}

static bool is_backup(ogs_sbi_nf_instance_t *nf_instance, uint8_t pointer)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    ogs_guami_t guami = make_guami(pointer);
    bool backup;

    ogs_sbi_discovery_option_set_guami(option, &guami);
    backup = ogs_sbi_discovery_option_is_backup_amf_matched(nf_instance, OpenAPI_nf_type_AMF, option);
    ogs_sbi_discovery_option_free(option);
    return backup;
}

/*
 * The backup GUAMIs of an AMF are kept as registered, and the profile the NRF returns holds them again.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.11: “The "backupInfoAmfFailure" attribute and "backupInfoAmfRemoval" attribute indicates the GUAMIs for which the AMF can act as Backup, when the serving AMF has failed or under planned removal.”
 */
static void test_bcd1f5dbe768_the_backup_guamis_of_an_amf_are_kept(void)
{
    ogs_sbi_nf_instance_t *amf, *stored;
    ogs_sbi_nf_info_t *nf_info, *stored_info;
    OpenAPI_nf_profile_t *profile, *parsed_profile = NULL, *again;
    cJSON *json;
    char *text;

    amf = new_amf("3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c301", 1);
    nf_info = ogs_sbi_nf_info_find(&amf->nf_info_list, OpenAPI_nf_type_AMF);
    nf_info->amf.num_of_backup_info_amf_failure = 2;
    nf_info->amf.backup_info_amf_failure[0] = make_guami(3);
    nf_info->amf.backup_info_amf_failure[1] = make_guami(4);
    nf_info->amf.num_of_backup_info_amf_removal = 1;
    nf_info->amf.backup_info_amf_removal[0] = make_guami(5);

    profile = ogs_nnrf_nfm_build_nf_profile(amf, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL);
    if (!profile) {
        ogs_sbi_nf_instance_remove_all();
        return;
    }
    CHECK(profile->amf_info != NULL);
    CHECK(profile->amf_info != NULL && profile->amf_info->backup_info_amf_failure != NULL &&
            profile->amf_info->backup_info_amf_failure->count == 2);
    CHECK(profile->amf_info != NULL && profile->amf_info->backup_info_amf_removal != NULL &&
            profile->amf_info->backup_info_amf_removal->count == 1);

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
        stored_info = ogs_sbi_nf_info_find(&stored->nf_info_list, OpenAPI_nf_type_AMF);
        CHECK(stored_info != NULL);
        if (stored_info) {
            ogs_guami_t g3 = make_guami(3), g4 = make_guami(4), g5 = make_guami(5), g1 = make_guami(1);

            CHECK(stored_info->amf.num_of_backup_info_amf_failure == 2);
            CHECK(stored_info->amf.num_of_backup_info_amf_removal == 1);
            CHECK(ogs_sbi_check_amf_info_backup_guami(&stored_info->amf, &g3, true) == true);
            CHECK(ogs_sbi_check_amf_info_backup_guami(&stored_info->amf, &g4, true) == true);
            CHECK(ogs_sbi_check_amf_info_backup_guami(&stored_info->amf, &g5, true) == false);
            CHECK(ogs_sbi_check_amf_info_backup_guami(&stored_info->amf, &g5, false) == true);
            CHECK(ogs_sbi_check_amf_info_backup_guami(&stored_info->amf, &g3, false) == false);
            CHECK(ogs_sbi_check_amf_info_backup_guami(&stored_info->amf, &g1, false) == false);
        }

        /* and the profile the NRF returns has them again */
        again = ogs_nnrf_nfm_build_nf_profile(stored, OpenAPI_service_name_NULL, NULL, false);
        CHECK(again != NULL);
        if (again) {
            CHECK(again->amf_info != NULL && again->amf_info->backup_info_amf_failure != NULL &&
                    again->amf_info->backup_info_amf_failure->count == 2);
            CHECK(again->amf_info != NULL && again->amf_info->backup_info_amf_removal != NULL &&
                    again->amf_info->backup_info_amf_removal->count == 1);
            ogs_nnrf_nfm_free_nf_profile(again);
        }
    }
    if (parsed_profile)
        OpenAPI_nf_profile_free(parsed_profile);
    ogs_nnrf_nfm_free_nf_profile(profile);
    ogs_sbi_nf_instance_remove_all();
}

/*
 * No AMF that serves the GUAMI is available: the AMFs that act as a backup for AMF failure are returned when the NRF detected
 * the failure (no heartbeat), and those that act as a backup for planned AMF removal otherwise (the AMF de-registered). The
 * other parameters of the discovery apply to them.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “If this parameter is present and no AMF supporting the requested GUAMI is available due to AMF Failure or planned AMF removal, the NRF shall return in the response AMF instances acting as a backup for AMF failure or planned AMF removal respectively for this GUAMI (see clause 6.1.6.2.11).”
 * TS 29.510 V19.8.0 clause 6.1.6.2.11: “if the NRF detects the AMF-C has failed, e.g. using heartbeat, the NRF shall return AMF-A instance as backup AMF; or”
 * TS 29.510 V19.8.0 clause 6.1.6.2.11: “if the NRF detects AMF-C has entered planned removal, i.e. received a de-registration request from AMF-C, the NRF shall return AMF-B instance as backup AMF.”
 */
static void test_bcd1f5dbe768_the_nrf_returns_the_backup_amf_of_the_gone_amf(void)
{
    ogs_sbi_nf_instance_t *amf_a, *amf_b, *amf_c;
    ogs_sbi_nf_info_t *nf_info;
    ogs_sbi_discovery_option_t *option;
    ogs_guami_t guami3 = make_guami(3);

    /* the example of the specification: AMF-A backs AMF-C up for failure, AMF-B for planned removal */
    amf_a = new_amf("3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c401", 1);
    nf_info = ogs_sbi_nf_info_find(&amf_a->nf_info_list, OpenAPI_nf_type_AMF);
    nf_info->amf.num_of_backup_info_amf_failure = 1;
    nf_info->amf.backup_info_amf_failure[0] = make_guami(3);
    amf_b = new_amf("3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c402", 2);
    nf_info = ogs_sbi_nf_info_find(&amf_b->nf_info_list, OpenAPI_nf_type_AMF);
    nf_info->amf.num_of_backup_info_amf_removal = 1;
    nf_info->amf.backup_info_amf_removal[0] = make_guami(3);
    amf_c = new_amf("3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c403", 3);

    /* the AMF that serves the GUAMI is there: it is returned, the backups are not */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_guami(option, &guami3);
    CHECK(ogs_sbi_discovery_option_is_matched(amf_c, OpenAPI_nf_type_AMF, option) == true);
    CHECK(ogs_sbi_discovery_option_is_matched(amf_a, OpenAPI_nf_type_AMF, option) == false);
    CHECK(ogs_sbi_discovery_option_is_matched(amf_b, OpenAPI_nf_type_AMF, option) == false);
    ogs_sbi_discovery_option_free(option);

    /* the NRF detects that AMF-C has failed (no heartbeat): AMF-A is the backup */
    ogs_sbi_nf_instance_set_amf_failed(amf_c);
    CHECK(is_backup(amf_a, 3) == true);
    CHECK(is_backup(amf_b, 3) == false);
    CHECK(is_backup(amf_c, 3) == false);
    CHECK(is_backup(amf_a, 9) == false);

    /* AMF-C registers again, then de-registers (planned removal): AMF-B is the backup */
    ogs_sbi_nf_instance_clear_amf_failed(amf_c);
    CHECK(is_backup(amf_a, 3) == false);
    CHECK(is_backup(amf_b, 3) == true);
    CHECK(is_backup(amf_c, 3) == false);

    /* the other parameters of the discovery apply to the backup: AMF-B has no Namf_Communication service */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_guami(option, &guami3);
    ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_namf_comm);
    CHECK(ogs_sbi_discovery_option_is_backup_amf_matched(amf_b, OpenAPI_nf_type_AMF, option) == false);
    ogs_sbi_nf_service_add(amf_b, "comm", OpenAPI_service_name_namf_comm, OpenAPI_uri_scheme_http);
    CHECK(ogs_sbi_discovery_option_is_backup_amf_matched(amf_b, OpenAPI_nf_type_AMF, option) == true);
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}

static int count_of(int *seen, int n)
{
    int i, count = 0;

    for (i = 0; i < n; i++)
        if (seen[i])
            count++;
    return count;
}

/*
 * A consumer that finds several addresses in the profile does not always take the first one: over many selections it takes each
 * of them, and one address is always the one it takes.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “If multiple ipv4 addresses and/or ipv6 addresses are included in the NF Profile, the NF Service Consumer of the discovery service shall select one of these addresses randomly, unless operator defined local policy of IP address selection, in order to avoid overload for a specific ipv4 address and/or ipv6 address.”
 */
static void test_88abee9def38_the_consumer_takes_one_of_the_addresses_at_random(void)
{
    static const char *const addresses[] = { "127.0.3.1", "127.0.3.2", "127.0.3.3" };
    ogs_sbi_nf_instance_t *nf_instance = new_instance(OpenAPI_nf_type_MB_SMF, "3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c501");
    ogs_sbi_nf_service_t *service;
    int seen[3] = { 0, 0, 0 }, seen_service[3] = { 0, 0, 0 };
    int i, j;

    for (i = 0; i < 3; i++)
        nf_instance->ipv4[nf_instance->num_of_ipv4++] = make_addr(addresses[i]);

    service = ogs_sbi_nf_service_add(nf_instance, "mbssession", OpenAPI_service_name_nmbsmf_mbssession, OpenAPI_uri_scheme_http);
    for (i = 0; i < 3; i++) {
        service->addr[service->num_of_addr].ipv4 = make_addr(addresses[i]);
        service->num_of_addr++;
    }

    for (i = 0; i < 200; i++) {
        char buf[OGS_ADDRSTRLEN];
        ogs_sbi_client_t *client;

        ogs_sbi_client_associate(nf_instance);

        client = NF_INSTANCE_CLIENT(nf_instance);
        CHECK(client != NULL && client->addr != NULL);
        if (client && client->addr) {
            for (j = 0; j < 3; j++)
                if (strcmp(OGS_ADDR(client->addr, buf), addresses[j]) == 0)
                    seen[j] = 1;
        }

        client = service->client;
        CHECK(client != NULL && client->addr != NULL);
        if (client && client->addr) {
            for (j = 0; j < 3; j++)
                if (strcmp(OGS_ADDR(client->addr, buf), addresses[j]) == 0)
                    seen_service[j] = 1;
        }
    }
    CHECK(count_of(seen, 3) == 3);
    CHECK(count_of(seen_service, 3) == 3);

    /* the one address of a profile is the one that is taken */
    ogs_sbi_nf_instance_remove(nf_instance);
    nf_instance = new_instance(OpenAPI_nf_type_MB_SMF, "3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c502");
    nf_instance->ipv4[nf_instance->num_of_ipv4++] = make_addr(addresses[1]);
    for (i = 0; i < 20; i++) {
        char buf[OGS_ADDRSTRLEN];
        ogs_sbi_client_t *client;

        ogs_sbi_client_associate(nf_instance);
        client = NF_INSTANCE_CLIENT(nf_instance);
        CHECK(client != NULL && client->addr != NULL);
        if (client && client->addr)
            CHECK_STR(addresses[1], OGS_ADDR(client->addr, buf));
    }

    ogs_sbi_nf_instance_remove_all();
}

static ogs_sbi_client_t *associated_service_client(ogs_sbi_nf_instance_t *nf_instance, OpenAPI_uri_scheme_e scheme,
        const char *service_fqdn)
{
    ogs_sbi_nf_service_t *service;

    service = ogs_sbi_nf_service_add(nf_instance, "mbssession", OpenAPI_service_name_nmbsmf_mbssession, scheme);
    if (service_fqdn)
        service->fqdn = ogs_strdup(service_fqdn);
    service->addr[0].ipv4 = make_addr("127.0.4.1");
    service->num_of_addr = 1;

    ogs_sbi_client_associate(nf_instance);
    return service->client;
}

/*
 * The target URI of a service that uses TLS is built with the FQDN of the NF service, and with that of the NF profile when the
 * service has none; without TLS the address of the service is used.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “If the NF supports the NF services with "https" URI scheme (i.e use of TLS is mandatory), then the FQDN shall be provided in the NF Profile or the NF Service profile (see clause 6.1.6.2.3) and it shall be used to construct the target URI (unless overriden by a NFService-specific FQDN).”
 * TS 29.510 V19.8.0 clause 6.1.6.2.3: “If TLS is used, the FQDN present in the NF Service Profile, if any; otherwise, the FQDN present in the NF Profile.”
 */
static void test_88abee9def38_the_fqdn_is_used_with_https(void)
{
    ogs_sbi_nf_instance_t *nf_instance;
    ogs_sbi_client_t *client;

    nf_instance = new_instance(OpenAPI_nf_type_MB_SMF, "3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c601");
    nf_instance->fqdn = ogs_strdup("mbsmf.example.org");
    nf_instance->ipv4[nf_instance->num_of_ipv4++] = make_addr("127.0.4.1");
    client = associated_service_client(nf_instance, OpenAPI_uri_scheme_https, NULL);
    CHECK(client != NULL);
    CHECK(client != NULL && client->scheme == OpenAPI_uri_scheme_https);
    CHECK_STR("mbsmf.example.org", client ? client->fqdn : NULL);
    ogs_sbi_nf_instance_remove_all();

    /* the FQDN of the NF service overrides that of the NF profile */
    nf_instance = new_instance(OpenAPI_nf_type_MB_SMF, "3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c602");
    nf_instance->fqdn = ogs_strdup("mbsmf.example.org");
    nf_instance->ipv4[nf_instance->num_of_ipv4++] = make_addr("127.0.4.1");
    client = associated_service_client(nf_instance, OpenAPI_uri_scheme_https, "mbssession.example.org");
    CHECK_STR("mbssession.example.org", client ? client->fqdn : NULL);
    ogs_sbi_nf_instance_remove_all();

    /* without TLS the address of the service is the one that identifies the client (the FQDN may be used too) */
    nf_instance = new_instance(OpenAPI_nf_type_MB_SMF, "3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c603");
    nf_instance->fqdn = ogs_strdup("mbsmf.example.org");
    nf_instance->ipv4[nf_instance->num_of_ipv4++] = make_addr("127.0.4.1");
    client = associated_service_client(nf_instance, OpenAPI_uri_scheme_http, NULL);
    CHECK(client != NULL);
    CHECK(client != NULL && client->scheme == OpenAPI_uri_scheme_http);
    CHECK(client != NULL && client->addr != NULL);
    ogs_sbi_nf_instance_remove_all();
}

static ogs_sbi_nf_instance_t *new_amf_of(const char *id, uint8_t region, uint16_t set)
{
    ogs_sbi_nf_instance_t *amf = new_amf(id, 1);
    ogs_sbi_nf_info_t *nf_info = ogs_list_first(&amf->nf_info_list);

    nf_info->amf.amf_region_id = region;
    nf_info->amf.amf_set_id = set;
    return amf;
}

static bool amf_matched_by(ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_discovery_option_t *option)
{
    return ogs_sbi_discovery_option_is_matched(nf_instance, OpenAPI_nf_type_SMF, option);
}

/*
 * The request a consumer builds to discover an AMF carries the AMF Region and the AMF Set as the two query parameters, as the
 * strings of the data types AmfRegionId (two hexadecimal characters) and AmfSetId (three, the first of them 0 to 3), and the NRF
 * reads the same values from it.
 *
 * TS 23.502 V19.10.0 clause 5.2.7.3.2: “If the target NF is AMF and the consumer NF is other than MB-SMF, the request may include:”
 * TS 23.502 V19.10.0 clause 5.2.7.3.2: “AMF region, AMF Set, GUAMI and Target TAI(s).”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “AMF Region Identity.”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “AMF Set Identity.”
 * TS 29.571 V19.8.0 clause 5.3.2: “It is encoded as a string of 2 hexadecimal characters (i.e. 8 bits).”
 * TS 29.571 V19.8.0 clause 5.3.2: “It is encoded as a string of 3 hexadecimal characters where the first character is limited to values 0 to 3 (i.e. 10 bits).”
 */
static void test_586c7079e42e_the_request_carries_the_amf_region_and_the_amf_set(void)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    ogs_sbi_request_t *request;
    ogs_sbi_message_t parsed;

    ogs_sbi_discovery_option_set_amf_region_id(option, 0x0a);
    ogs_sbi_discovery_option_set_amf_set_id(option, 0x2c);

    request = ogs_nnrf_disc_build_discover(OpenAPI_nf_type_SMF, OpenAPI_nf_type_AMF, option);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("0a", ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_AMF_REGION_ID));
        CHECK_STR("02c", ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_AMF_SET_ID));

        CHECK(parse_at_the_nrf(request, &parsed) == OGS_OK);
        CHECK(parsed.param.discovery_option != NULL);
        if (parsed.param.discovery_option) {
            CHECK(parsed.param.discovery_option->amf_region_id_presence == true);
            CHECK(parsed.param.discovery_option->amf_region_id == 0x0a);
            CHECK(parsed.param.discovery_option->amf_set_id_presence == true);
            CHECK(parsed.param.discovery_option->amf_set_id == 0x2c);
        }
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(request);
    }
    ogs_sbi_discovery_option_free(option);

    /* without the two parameters the query has neither */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_dnn(option, (char *)"internet");
    request = ogs_nnrf_disc_build_discover(OpenAPI_nf_type_SMF, OpenAPI_nf_type_AMF, option);
    CHECK(request != NULL);
    if (request) {
        CHECK(ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_AMF_REGION_ID) == NULL);
        CHECK(ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_AMF_SET_ID) == NULL);
        ogs_sbi_request_free(request);
    }
    ogs_sbi_discovery_option_free(option);
}

/* A value of another form than the two data types is refused: it is an incorrect query parameter */
static void test_586c7079e42e_a_value_of_another_form_is_refused(void)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();

    CHECK(ogs_sbi_discovery_option_parse_amf_region_id(option, "ff") == OGS_OK);
    CHECK(option->amf_region_id == 0xff);
    CHECK(ogs_sbi_discovery_option_parse_amf_region_id(option, "A0") == OGS_OK);
    CHECK(option->amf_region_id == 0xa0);
    CHECK(ogs_sbi_discovery_option_parse_amf_region_id(option, "f") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_amf_region_id(option, "0ff") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_amf_region_id(option, "g1") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_amf_region_id(option, "") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_amf_region_id(option, NULL) == OGS_ERROR);
    CHECK(option->amf_region_id == 0xa0);

    CHECK(ogs_sbi_discovery_option_parse_amf_set_id(option, "3ff") == OGS_OK);
    CHECK(option->amf_set_id == 0x3ff);
    CHECK(ogs_sbi_discovery_option_parse_amf_set_id(option, "001") == OGS_OK);
    CHECK(option->amf_set_id == 1);
    CHECK(ogs_sbi_discovery_option_parse_amf_set_id(option, "400") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_amf_set_id(option, "fff") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_amf_set_id(option, "01") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_amf_set_id(option, "0001") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_amf_set_id(option, "0x1") == OGS_ERROR);
    CHECK(option->amf_set_id == 1);
    ogs_sbi_discovery_option_free(option);

    /* at the NRF a query with such a value does not parse */
    {
        ogs_sbi_request_t *request = ogs_sbi_request_new();
        ogs_sbi_message_t parsed;

        request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
        request->h.uri = ogs_strdup("/nnrf-disc/v1/nf-instances");
        ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_TARGET_NF_TYPE, "AMF");
        ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_REQUESTER_NF_TYPE, "SMF");
        ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_AMF_SET_ID, "4aa");
        memset(&parsed, 0, sizeof(parsed));
        CHECK(ogs_sbi_parse_request(&parsed, request) != OGS_OK);
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(request);
    }
}

/*
 * The NRF returns the AMFs of the AMF Region and of the AMF Set asked for: the ones whose AmfInfo has that region and that set, as
 * it is a query for NFs that are identified by them.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “AMF Region Identity.”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “AMF Set Identity.”
 */
static void test_586c7079e42e_the_nrf_returns_the_amfs_of_the_region_and_of_the_set(void)
{
    ogs_sbi_nf_instance_t *in_set = new_amf_of("586c7079-0000-0000-0000-000000000001", 2, 1);
    ogs_sbi_nf_instance_t *same_region = new_amf_of("586c7079-0000-0000-0000-000000000002", 2, 5);
    ogs_sbi_nf_instance_t *other_region = new_amf_of("586c7079-0000-0000-0000-000000000003", 7, 1);
    ogs_sbi_discovery_option_t *option;

    /* the region only */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_amf_region_id(option, 2);
    CHECK(amf_matched_by(in_set, option) == true);
    CHECK(amf_matched_by(same_region, option) == true);
    CHECK(amf_matched_by(other_region, option) == false);
    ogs_sbi_discovery_option_free(option);

    /* the set only */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_amf_set_id(option, 1);
    CHECK(amf_matched_by(in_set, option) == true);
    CHECK(amf_matched_by(same_region, option) == false);
    CHECK(amf_matched_by(other_region, option) == true);
    ogs_sbi_discovery_option_free(option);

    /* both */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_amf_region_id(option, 2);
    ogs_sbi_discovery_option_set_amf_set_id(option, 1);
    CHECK(amf_matched_by(in_set, option) == true);
    CHECK(amf_matched_by(same_region, option) == false);
    CHECK(amf_matched_by(other_region, option) == false);
    ogs_sbi_discovery_option_free(option);

    /* with the GUAMI of the AMF as well, the AMF of the region and the set that has it */
    option = ogs_sbi_discovery_option_new();
    {
        ogs_guami_t guami = make_guami(1);

        ogs_sbi_discovery_option_set_guami(option, &guami);
    }
    ogs_sbi_discovery_option_set_amf_region_id(option, 2);
    CHECK(amf_matched_by(in_set, option) == true);
    CHECK(amf_matched_by(other_region, option) == false);
    ogs_sbi_discovery_option_free(option);

    /* without the parameters the AMFs are not told apart by them */
    option = ogs_sbi_discovery_option_new();
    CHECK(amf_matched_by(in_set, option) == true);
    CHECK(amf_matched_by(other_region, option) == true);
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}

static ogs_sbi_nf_instance_t *new_smf(const char *id, uint32_t tac, const char *locality, const char *pgw_fqdn)
{
    ogs_sbi_nf_instance_t *smf = new_instance(OpenAPI_nf_type_SMF, id);
    ogs_sbi_nf_info_t *nf_info = ogs_sbi_nf_info_add(&smf->nf_info_list, OpenAPI_nf_type_SMF);

    nf_info->smf.num_of_slice = 1;
    nf_info->smf.slice[0].s_nssai.sst = 1;
    nf_info->smf.slice[0].s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    nf_info->smf.slice[0].num_of_dnn = 1;
    nf_info->smf.slice[0].dnn[0] = ogs_strdup("internet");
    nf_info->smf.num_of_nr_tai = 1;
    nf_info->smf.nr_tai[0] = make_tai(tac);
    if (pgw_fqdn)
        nf_info->smf.pgw_fqdn = ogs_strdup(pgw_fqdn);
    if (locality)
        smf->locality = ogs_strdup(locality);
    return smf;
}

static bool smf_matched_by(ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_discovery_option_t *option)
{
    return ogs_sbi_discovery_option_is_matched(nf_instance, OpenAPI_nf_type_AMF, option);
}

/*
 * The request a consumer builds to discover an NF carries the preferences as the query parameters preferred-tai (a Tai),
 * preferred-nf-instances (the NF instance IDs, form style, comma separated), preferred-locality and preferred-pgw-ind, and the
 * NRF reads the same values from it.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “When present, the NRF shall prefer NF profiles that can serve the TAI, or the NRF shall return NF profiles not matching the TAI if no NF profile is found matching the TAI.”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “When present, this IE shall contain a list of preferred candidate NF instance IDs.”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “When present, the NRF shall prefer NF profiles with a locality attribute that matches the preferred-locality.”
 */
static void test_bcd1f5dbe768_the_request_carries_the_preferences(void)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    ogs_sbi_request_t *request;
    ogs_sbi_message_t parsed;
    ogs_5gs_tai_t tai = make_tai(0x2a);

    ogs_sbi_discovery_option_set_preferred_tai(option, &tai);
    ogs_sbi_discovery_option_set_preferred_nf_instances(option, "id-1,id-2");
    ogs_sbi_discovery_option_set_preferred_locality(option, "dc-123");
    ogs_sbi_discovery_option_set_pgw_ind(option, true);
    ogs_sbi_discovery_option_set_preferred_pgw_ind(option, false);

    request = ogs_nnrf_disc_build_discover(OpenAPI_nf_type_AMF, OpenAPI_nf_type_SMF, option);
    CHECK(request != NULL);
    if (request) {
        const char *v = ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_PREFERRED_TAI);
        cJSON *json = v ? cJSON_Parse(v) : NULL;

        CHECK(json != NULL && cJSON_IsObject(json));
        CHECK_STR("00002a", json && cJSON_GetObjectItemCaseSensitive(json, "tac") ?
                cJSON_GetObjectItemCaseSensitive(json, "tac")->valuestring : NULL);
        if (json)
            cJSON_Delete(json);
        CHECK_STR("id-1,id-2", ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_PREFERRED_NF_INSTANCES));
        CHECK_STR("dc-123", ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_PREFERRED_LOCALITY));
        CHECK_STR("true", ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_PGW_IND));
        CHECK_STR("false", ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_PREFERRED_PGW_IND));

        CHECK(parse_at_the_nrf(request, &parsed) == OGS_OK);
        CHECK(parsed.param.discovery_option != NULL);
        if (parsed.param.discovery_option) {
            ogs_sbi_discovery_option_t *got = parsed.param.discovery_option;

            CHECK(got->preferred_tai_presence == true && got->preferred_tai.tac.v == 0x2a);
            CHECK_STR("id-1,id-2", got->preferred_nf_instances);
            CHECK_STR("dc-123", got->preferred_locality);
            CHECK(got->pgw_ind_presence == true && got->pgw_ind == true);
            CHECK(got->preferred_pgw_ind_presence == true && got->preferred_pgw_ind == false);
            CHECK(ogs_sbi_discovery_option_is_preferred_nf_instance(got, "id-2") == true);
            CHECK(ogs_sbi_discovery_option_is_preferred_nf_instance(got, "id-3") == false);
            CHECK(ogs_sbi_discovery_option_is_preferred_nf_instance(got, "id") == false);
        }
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(request);
    }
    ogs_sbi_discovery_option_free(option);

    /* a boolean that is not true or false, and a Tai that is not one, are refused at the NRF */
    {
        bool value = true;

        CHECK(ogs_sbi_discovery_option_parse_boolean("false", &value) == OGS_OK && value == false);
        CHECK(ogs_sbi_discovery_option_parse_boolean("true", &value) == OGS_OK && value == true);
        CHECK(ogs_sbi_discovery_option_parse_boolean("1", &value) == OGS_ERROR);
        CHECK(ogs_sbi_discovery_option_parse_boolean("TRUE", &value) == OGS_ERROR);
        CHECK(ogs_sbi_discovery_option_parse_boolean(NULL, &value) == OGS_ERROR);
    }
    {
        ogs_sbi_request_t *bad = ogs_sbi_request_new();

        bad->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
        bad->h.uri = ogs_strdup("/nnrf-disc/v1/nf-instances");
        ogs_sbi_header_set(bad->http.params, OGS_SBI_PARAM_TARGET_NF_TYPE, "SMF");
        ogs_sbi_header_set(bad->http.params, OGS_SBI_PARAM_REQUESTER_NF_TYPE, "AMF");
        ogs_sbi_header_set(bad->http.params, OGS_SBI_PARAM_PREFERRED_PGW_IND, "yes");
        memset(&parsed, 0, sizeof(parsed));
        CHECK(ogs_sbi_parse_request(&parsed, bad) != OGS_OK);
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(bad);

        bad = ogs_sbi_request_new();
        bad->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
        bad->h.uri = ogs_strdup("/nnrf-disc/v1/nf-instances");
        ogs_sbi_header_set(bad->http.params, OGS_SBI_PARAM_TARGET_NF_TYPE, "SMF");
        ogs_sbi_header_set(bad->http.params, OGS_SBI_PARAM_REQUESTER_NF_TYPE, "AMF");
        ogs_sbi_header_set(bad->http.params, OGS_SBI_PARAM_PREFERRED_TAI, "not a tai");
        memset(&parsed, 0, sizeof(parsed));
        CHECK(ogs_sbi_parse_request(&parsed, bad) != OGS_OK);
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(bad);
    }
}

/*
 * The NRF tells which preferences of the query an NF meets: the TAI it can serve, the instance ID in the list, the locality it
 * registered; and it prefers the ones that meet those that some NF meets, the others only when none does.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “The AMF may perform the SMF discovery based on the dnn, snssais and preferred-tai during a PDU session establishment procedure, and the NRF shall return the SMF profiles matching all if possible, or the SMF profiles only matching dnn and snssais.”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “If so, the NRF shall first check if the NF profiles of the preferred NF instances match the other query parameters, and if so, then the NRF shall return the corresponding NF profiles; otherwise, the NRF shall return a list of candidate NF profiles matching the query parameters other than the preferred-nf-instance-ids.”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “The NRF may return additional NFs in the response not matching the preferred target NF location, e.g. if no NF profile is found matching the preferred target NF location.”
 */
static void test_bcd1f5dbe768_the_nrf_prefers_the_nfs_that_meet_the_preferences(void)
{
    ogs_sbi_nf_instance_t *smf1 = new_smf("bcd1f5db-0000-0000-0000-000000000001", 1, "dc-1", NULL);
    ogs_sbi_nf_instance_t *smf2 = new_smf("bcd1f5db-0000-0000-0000-000000000002", 2, "dc-2", NULL);
    ogs_sbi_nf_instance_t *smf3 = new_smf("bcd1f5db-0000-0000-0000-000000000003", 3, NULL, NULL);
    ogs_sbi_discovery_option_t *option;
    ogs_5gs_tai_t tai2 = make_tai(2), tai9 = make_tai(9);
    uint32_t required;

    /* no preference in the query */
    option = ogs_sbi_discovery_option_new();
    CHECK(ogs_sbi_discovery_option_preferences(option) == 0);
    CHECK(ogs_sbi_discovery_required_preferences(OpenAPI_nf_type_SMF, OpenAPI_nf_type_AMF, option) == 0);
    ogs_sbi_discovery_option_free(option);

    /* the TAI: the SMF whose SmfInfo has it meets the preference, the others do not */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_preferred_tai(option, &tai2);
    CHECK(ogs_sbi_discovery_option_preferences(option) == OGS_SBI_PREFERENCE_TAI);
    CHECK(ogs_sbi_discovery_option_preferences_met(smf1, option) == 0);
    CHECK(ogs_sbi_discovery_option_preferences_met(smf2, option) == OGS_SBI_PREFERENCE_TAI);
    CHECK(ogs_sbi_discovery_option_preferences_met(smf3, option) == 0);
    CHECK(ogs_sbi_discovery_required_preferences(OpenAPI_nf_type_SMF, OpenAPI_nf_type_AMF, option) == OGS_SBI_PREFERENCE_TAI);
    /* the preference is not a filter: every SMF still matches the query */
    CHECK(smf_matched_by(smf1, option) == true);
    CHECK(smf_matched_by(smf2, option) == true);
    CHECK(smf_matched_by(smf3, option) == true);
    ogs_sbi_discovery_option_free(option);

    /* a TAI that no SMF serves: no NF meets the preference, so it is not required and every SMF is returned */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_preferred_tai(option, &tai9);
    CHECK(ogs_sbi_discovery_required_preferences(OpenAPI_nf_type_SMF, OpenAPI_nf_type_AMF, option) == 0);
    ogs_sbi_discovery_option_free(option);

    /* the NF instances of the list */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_preferred_nf_instances(option,
            "bcd1f5db-0000-0000-0000-000000000003,bcd1f5db-0000-0000-0000-0000000000ff");
    CHECK(ogs_sbi_discovery_option_preferences(option) == OGS_SBI_PREFERENCE_NF_INSTANCE);
    CHECK(ogs_sbi_discovery_option_preferences_met(smf1, option) == 0);
    CHECK(ogs_sbi_discovery_option_preferences_met(smf3, option) == OGS_SBI_PREFERENCE_NF_INSTANCE);
    CHECK(ogs_sbi_discovery_required_preferences(OpenAPI_nf_type_SMF, OpenAPI_nf_type_AMF, option) == OGS_SBI_PREFERENCE_NF_INSTANCE);
    ogs_sbi_discovery_option_free(option);

    /* a list of instances that are not there is not required */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_preferred_nf_instances(option, "bcd1f5db-0000-0000-0000-0000000000ff");
    CHECK(ogs_sbi_discovery_required_preferences(OpenAPI_nf_type_SMF, OpenAPI_nf_type_AMF, option) == 0);
    ogs_sbi_discovery_option_free(option);

    /* the locality: the SMFs that registered it, and not those that registered none */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_preferred_locality(option, "dc-2");
    CHECK(ogs_sbi_discovery_option_preferences(option) == OGS_SBI_PREFERENCE_LOCALITY);
    CHECK(ogs_sbi_discovery_option_preferences_met(smf1, option) == 0);
    CHECK(ogs_sbi_discovery_option_preferences_met(smf2, option) == OGS_SBI_PREFERENCE_LOCALITY);
    CHECK(ogs_sbi_discovery_option_preferences_met(smf3, option) == 0);
    ogs_sbi_discovery_option_free(option);

    /* two preferences that one NF meets together: both are required */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_preferred_tai(option, &tai2);
    ogs_sbi_discovery_option_set_preferred_locality(option, "dc-2");
    required = ogs_sbi_discovery_required_preferences(OpenAPI_nf_type_SMF, OpenAPI_nf_type_AMF, option);
    CHECK(required == (OGS_SBI_PREFERENCE_TAI | OGS_SBI_PREFERENCE_LOCALITY));
    CHECK((required & ~ogs_sbi_discovery_option_preferences_met(smf2, option)) == 0);
    CHECK((required & ~ogs_sbi_discovery_option_preferences_met(smf1, option)) != 0);
    ogs_sbi_discovery_option_free(option);

    /*
     * two preferences that some NF meets each, and no NF meets together: the NFs that match the query are returned without
     * them, so nothing is required
     *
     * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “The NRF may return additional NFs in the response not matching the preferred target NF location, e.g. if no NF profile is found matching the preferred target NF location.”
     */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_preferred_tai(option, &tai2);
    ogs_sbi_discovery_option_set_preferred_locality(option, "dc-1");
    CHECK(ogs_sbi_discovery_option_preferences_met(smf1, option) == OGS_SBI_PREFERENCE_LOCALITY);
    CHECK(ogs_sbi_discovery_option_preferences_met(smf2, option) == OGS_SBI_PREFERENCE_TAI);
    CHECK(ogs_sbi_discovery_required_preferences(OpenAPI_nf_type_SMF, OpenAPI_nf_type_AMF, option) == 0);
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}

/*
 * A combined SMF/PGW-C is an SMF whose SmfInfo has the pgwFqdn. With pgw-ind true only the combined ones are returned, with false
 * only the standalone ones; with preferred-pgw-ind the ones asked for are preferred and the others returned when there is none.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “If the combined SMF/PGW-C is requested to be discovered, the NRF shall return in the response the SMF instances registered with the SmfInfo containing pgwFqdn.”
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “If no matching is found, the NRF shall return a list of standalone SMF instances matching the other query parameters.”
 */
static void test_bcd1f5dbe768_the_nrf_tells_the_combined_smf_pgw_from_the_standalone_smf(void)
{
    ogs_sbi_nf_instance_t *combined = new_smf("bcd1f5db-0000-0000-0000-000000000011", 1, NULL, "pgw.example.org");
    ogs_sbi_nf_instance_t *standalone = new_smf("bcd1f5db-0000-0000-0000-000000000012", 1, NULL, NULL);
    ogs_sbi_nf_instance_t *amf = new_amf("bcd1f5db-0000-0000-0000-000000000013", 1);
    ogs_sbi_discovery_option_t *option;

    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_pgw_ind(option, true);
    CHECK(smf_matched_by(combined, option) == true);
    CHECK(smf_matched_by(standalone, option) == false);
    CHECK(ogs_sbi_discovery_option_preferences(option) == 0);
    ogs_sbi_discovery_option_free(option);

    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_pgw_ind(option, false);
    CHECK(smf_matched_by(combined, option) == false);
    CHECK(smf_matched_by(standalone, option) == true);
    ogs_sbi_discovery_option_free(option);

    /* the parameter is for SMFs: another NF type is not told apart by it */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_pgw_ind(option, true);
    CHECK(ogs_sbi_discovery_option_is_matched(amf, OpenAPI_nf_type_SMF, option) == true);
    ogs_sbi_discovery_option_free(option);

    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_preferred_pgw_ind(option, true);
    CHECK(smf_matched_by(combined, option) == true);
    CHECK(smf_matched_by(standalone, option) == true);
    CHECK(ogs_sbi_discovery_option_preferences(option) == OGS_SBI_PREFERENCE_PGW);
    CHECK(ogs_sbi_discovery_option_preferences_met(combined, option) == OGS_SBI_PREFERENCE_PGW);
    CHECK(ogs_sbi_discovery_option_preferences_met(standalone, option) == 0);
    CHECK(ogs_sbi_discovery_required_preferences(OpenAPI_nf_type_SMF, OpenAPI_nf_type_AMF, option) == OGS_SBI_PREFERENCE_PGW);
    ogs_sbi_discovery_option_free(option);

    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_preferred_pgw_ind(option, false);
    CHECK(ogs_sbi_discovery_option_preferences_met(combined, option) == 0);
    CHECK(ogs_sbi_discovery_option_preferences_met(standalone, option) == OGS_SBI_PREFERENCE_PGW);
    ogs_sbi_discovery_option_free(option);

    /* with only combined SMFs registered, the standalone ones that are preferred are not there: nothing is required */
    ogs_sbi_nf_instance_remove(standalone);
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_set_preferred_pgw_ind(option, false);
    CHECK(ogs_sbi_discovery_required_preferences(OpenAPI_nf_type_SMF, OpenAPI_nf_type_AMF, option) == 0);
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}

/*
 * The locality of an NF profile and the pgwFqdn of its SmfInfo are kept as registered, and the profile the NRF returns holds them
 * again.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “Operator defined information about the location of the NF instance (e.g. geographic location, data center)”
 */
static void test_bcd1f5dbe768_the_locality_and_the_pgw_fqdn_are_kept(void)
{
    ogs_sbi_nf_instance_t *smf = new_smf("bcd1f5db-0000-0000-0000-000000000021", 1, "dc-77", "pgw.example.org"), *stored;
    OpenAPI_nf_profile_t *profile, *parsed_profile = NULL, *again;
    ogs_sbi_nf_info_t *stored_info;
    cJSON *json;
    char *text;

    profile = ogs_nnrf_nfm_build_nf_profile(smf, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL);
    if (!profile) {
        ogs_sbi_nf_instance_remove_all();
        return;
    }
    CHECK_STR("dc-77", profile->locality);
    CHECK(profile->smf_info != NULL || profile->smf_info_list != NULL);
    if (profile->smf_info)
        CHECK_STR("pgw.example.org", profile->smf_info->pgw_fqdn);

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
        CHECK_STR("dc-77", stored->locality);
        stored_info = ogs_sbi_nf_info_find(&stored->nf_info_list, OpenAPI_nf_type_SMF);
        CHECK(stored_info != NULL);
        if (stored_info)
            CHECK_STR("pgw.example.org", stored_info->smf.pgw_fqdn);

        again = ogs_nnrf_nfm_build_nf_profile(stored, OpenAPI_service_name_NULL, NULL, false);
        CHECK(again != NULL);
        if (again) {
            CHECK_STR("dc-77", again->locality);
            if (again->smf_info)
                CHECK_STR("pgw.example.org", again->smf_info->pgw_fqdn);
            ogs_nnrf_nfm_free_nf_profile(again);
        }
    }
    if (parsed_profile)
        OpenAPI_nf_profile_free(parsed_profile);
    ogs_nnrf_nfm_free_nf_profile(profile);
    ogs_sbi_nf_instance_remove_all();
}

static ogs_sbi_nf_instance_t *new_amf_with(const char *id, int priority, int capacity)
{
    ogs_sbi_nf_instance_t *amf = new_amf(id, 1);

    amf->priority = priority;
    amf->capacity = capacity;
    return amf;
}

static const char *selected_id(ogs_sbi_discovery_option_t *option, uint32_t random)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_select(OpenAPI_nf_type_AMF, OpenAPI_nf_type_SMF, option, random);

    return nf_instance ? nf_instance->id : "none";
}

/*
 * The NF instance a consumer selects among the ones that match is chosen as the priority and the weight of the servers of a
 * DNS SRV record are used: the lowest priority value first, and among those with it a choice weighted by the capacity.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “The priority and capacity attributes shall be used for NF selection in the same way that priority and weight are used for server selection as defined in IETF RFC 2782 [23].”
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “lower values indicate a higher priority.”
 */
static void test_88abee9def38_the_nf_is_selected_by_priority_and_weight(void)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();

    /* a: priority 1, b: priority 0 weight 100, c: priority 0 weight 300 */
    new_amf_with("88abee9d-0000-0000-0000-00000000000a", 1, 100);
    new_amf_with("88abee9d-0000-0000-0000-00000000000b", 0, 100);
    new_amf_with("88abee9d-0000-0000-0000-00000000000c", 0, 300);

    /* the instance of the lower priority value is never selected while those of a higher priority are there */
    CHECK_STR("88abee9d-0000-0000-0000-00000000000b", selected_id(option, 0));
    CHECK_STR("88abee9d-0000-0000-0000-00000000000b", selected_id(option, 99));
    /* the sum of the weights is 400: the points 1 to 100 are for b, 101 to 400 for c */
    CHECK_STR("88abee9d-0000-0000-0000-00000000000b", selected_id(option, 100));
    CHECK_STR("88abee9d-0000-0000-0000-00000000000c", selected_id(option, 101));
    CHECK_STR("88abee9d-0000-0000-0000-00000000000c", selected_id(option, 400));
    CHECK_STR("88abee9d-0000-0000-0000-00000000000b", selected_id(option, 401));
    CHECK_STR("88abee9d-0000-0000-0000-00000000000c", selected_id(option, 502));

    /* the choice is by chance: both of them are selected over many draws, c three times as often as b */
    {
        int b = 0, c = 0;
        uint32_t r;

        for (r = 0; r < 4010; r++) {
            const char *id = selected_id(option, r);

            if (strcmp(id, "88abee9d-0000-0000-0000-00000000000b") == 0)
                b++;
            else if (strcmp(id, "88abee9d-0000-0000-0000-00000000000c") == 0)
                c++;
        }
        CHECK(b + c == 4010);
        CHECK(b > 900 && b < 1100);
        CHECK(c > 2900 && c < 3100);
    }

    /* the real choice returns one of the two */
    {
        ogs_sbi_nf_instance_t *found = ogs_sbi_nf_instance_find_by_discovery_param(OpenAPI_nf_type_AMF, OpenAPI_nf_type_SMF, option);

        CHECK(found != NULL && found->priority == 0);
    }
    ogs_sbi_nf_instance_remove_all();

    /* an instance with no weight is for the point 0 only, and the one of the only priority without weights is the first */
    new_amf_with("88abee9d-0000-0000-0000-00000000000d", 0, 0);
    new_amf_with("88abee9d-0000-0000-0000-00000000000e", 0, 50);
    CHECK_STR("88abee9d-0000-0000-0000-00000000000d", selected_id(option, 0));
    CHECK_STR("88abee9d-0000-0000-0000-00000000000e", selected_id(option, 1));
    CHECK_STR("88abee9d-0000-0000-0000-00000000000e", selected_id(option, 50));
    CHECK_STR("88abee9d-0000-0000-0000-00000000000d", selected_id(option, 51));
    ogs_sbi_nf_instance_remove_all();

    new_amf_with("88abee9d-0000-0000-0000-00000000000f", 3, 0);
    new_amf_with("88abee9d-0000-0000-0000-000000000010", 3, 0);
    CHECK_STR("88abee9d-0000-0000-0000-00000000000f", selected_id(option, 0));
    CHECK_STR("88abee9d-0000-0000-0000-00000000000f", selected_id(option, 12345));
    ogs_sbi_nf_instance_remove_all();

    /* no NF instance: none */
    CHECK_STR("none", selected_id(option, 0));
    ogs_sbi_discovery_option_free(option);
}

/*
 * The priority and the capacity of the NF service the query is for have precedence over those of the NF profile.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “Priority in the nfServiceList has precedence over the priority in this attribute (NOTE 4).”
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “if capacity is also present in the nfServiceList parameters, those will have precedence over this value.”
 */
static void test_88abee9def38_the_priority_of_the_service_has_precedence(void)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    ogs_sbi_nf_instance_t *a = new_amf_with("88abee9d-0000-0000-0000-000000000021", 0, 100);
    ogs_sbi_nf_instance_t *b = new_amf_with("88abee9d-0000-0000-0000-000000000022", 1, 100);
    ogs_sbi_nf_service_t *service_a = ogs_sbi_nf_service_add(a, "s1", OpenAPI_service_name_namf_comm, OpenAPI_uri_scheme_http);
    ogs_sbi_nf_service_t *service_b = ogs_sbi_nf_service_add(b, "s2", OpenAPI_service_name_namf_comm, OpenAPI_uri_scheme_http);

    ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_namf_comm);

    /* a has the better priority in its profile, b in its service */
    service_a->is_priority = true;
    service_a->priority = 7;
    service_b->is_priority = true;
    service_b->priority = 2;
    CHECK_STR("88abee9d-0000-0000-0000-000000000022", selected_id(option, 0));
    CHECK_STR("88abee9d-0000-0000-0000-000000000022", selected_id(option, 77));

    /* a service that has no priority of its own leaves the one of the profile */
    service_a->is_priority = false;
    service_b->is_priority = false;
    CHECK_STR("88abee9d-0000-0000-0000-000000000021", selected_id(option, 0));

    /* the capacity of the service is the weight: equal priority, a has 1, b has 3 */
    service_a->is_priority = true;
    service_a->priority = 1;
    service_a->is_capacity = true;
    service_a->capacity = 1;
    service_b->is_priority = true;
    service_b->priority = 1;
    service_b->is_capacity = true;
    service_b->capacity = 3;
    CHECK_STR("88abee9d-0000-0000-0000-000000000021", selected_id(option, 1));
    CHECK_STR("88abee9d-0000-0000-0000-000000000022", selected_id(option, 2));
    CHECK_STR("88abee9d-0000-0000-0000-000000000022", selected_id(option, 4));

    ogs_sbi_discovery_option_free(option);
    ogs_sbi_nf_instance_remove_all();
}

/*
 * An NF instance that the consumer knows from before is not selected for a new request when its NF status is SUSPENDED or
 * UNDISCOVERABLE, but it is still found when the request is for it (it can have resources to update or release).
 *
 * TS 29.510 V19.8.0 table 6.1.6.3.7-1: “An NF instance cannot be discovered by other NFs if the NF status is set to "SUSPENDED" or "UNDISCOVERABLE".”
 */
static void test_92773b8f5b_a_suspended_or_undiscoverable_nf_is_not_selected(void)
{
    static const OpenAPI_nf_status_e states[] = { OpenAPI_nf_status_SUSPENDED, OpenAPI_nf_status_UNDISCOVERABLE };
    ogs_sbi_discovery_option_t *any = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_t *that = ogs_sbi_discovery_option_new();
    ogs_sbi_nf_instance_t *a = new_amf_with("92773b8f-0000-0000-0000-000000000001", 0, 100);
    ogs_sbi_nf_instance_t *b = new_amf_with("92773b8f-0000-0000-0000-000000000002", 1, 100);
    int i;

    ogs_sbi_discovery_option_set_target_nf_instance_id(that, (char *)a->id);
    CHECK_STR("92773b8f-0000-0000-0000-000000000001", selected_id(any, 0));

    for (i = 0; i < OGS_ARRAY_SIZE(states); i++) {
        ogs_sbi_nf_instance_set_status(a, states[i]);
        CHECK_STR("92773b8f-0000-0000-0000-000000000002", selected_id(any, 0));
        CHECK_STR("92773b8f-0000-0000-0000-000000000001", selected_id(that, 0));

        /* none of them is discoverable */
        ogs_sbi_nf_instance_set_status(b, states[i]);
        CHECK_STR("none", selected_id(any, 0));
        CHECK_STR("92773b8f-0000-0000-0000-000000000001", selected_id(that, 0));
        ogs_sbi_nf_instance_set_status(b, OpenAPI_nf_status_REGISTERED);
    }

    ogs_sbi_nf_instance_set_status(a, OpenAPI_nf_status_REGISTERED);
    CHECK_STR("92773b8f-0000-0000-0000-000000000001", selected_id(any, 0));

    ogs_sbi_discovery_option_free(any);
    ogs_sbi_discovery_option_free(that);
    ogs_sbi_nf_instance_remove_all();
}

/*
 * The preferred-collocated-nf-types are the names of the CollocatedNfType separated by commas (form style, no explode), and the
 * NRF prefers the NFs that are collocated with one of them.
 *
 * TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “If the NRF supports the "Collocated-NF-Selection" feature and the NF service consumer has included the "preferred-collocated-nf-types" attribute, the NRF shall return a list of candidates NFs (for the target-nf-type) matching the discovery query parameters and preferentially supporting CollocatedNfType(s) as indicated in the preferred-collocated-nf-types.”
 */
static void test_bcd1f5dbe768_the_nrf_prefers_the_nfs_collocated_with_the_types(void)
{
    ogs_sbi_nf_instance_t *with_upf = new_smf("bcd1f5db-0000-0000-0000-000000000031", 1, NULL, NULL);
    ogs_sbi_nf_instance_t *with_mb_smf = new_smf("bcd1f5db-0000-0000-0000-000000000032", 1, NULL, NULL);
    ogs_sbi_nf_instance_t *alone = new_smf("bcd1f5db-0000-0000-0000-000000000033", 1, NULL, NULL);
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    ogs_sbi_request_t *request;
    ogs_sbi_message_t parsed;
    char *text;

    ogs_list_add(&with_upf->collocated_nf_list,
            ogs_collocated_nf_instance_create("bcd1f5db-0000-0000-0000-0000000000a1", OpenAPI_collocated_nf_type_UPF));
    ogs_list_add(&with_mb_smf->collocated_nf_list,
            ogs_collocated_nf_instance_create("bcd1f5db-0000-0000-0000-0000000000a2", OpenAPI_collocated_nf_type_MB_SMF));

    CHECK(ogs_sbi_discovery_option_parse_preferred_collocated_nf_types(option, "UPF,MB_SMF") == OGS_OK);
    CHECK(option->num_of_preferred_collocated_nf_types == 2);
    text = ogs_sbi_discovery_option_build_preferred_collocated_nf_types(option);
    CHECK_STR("UPF,MB_SMF", text);
    if (text)
        ogs_free(text);
    /* a type twice is one, and a name that is not a type is refused */
    CHECK(ogs_sbi_discovery_option_parse_preferred_collocated_nf_types(option, "UPF") == OGS_OK);
    CHECK(option->num_of_preferred_collocated_nf_types == 2);
    CHECK(ogs_sbi_discovery_option_parse_preferred_collocated_nf_types(option, "UPF,AMF") == OGS_ERROR);
    CHECK(ogs_sbi_discovery_option_parse_preferred_collocated_nf_types(option, "") == OGS_ERROR);

    CHECK(ogs_sbi_discovery_option_preferences(option) == OGS_SBI_PREFERENCE_COLLOCATED);
    CHECK(ogs_sbi_discovery_option_preferences_met(with_upf, option) == OGS_SBI_PREFERENCE_COLLOCATED);
    CHECK(ogs_sbi_discovery_option_preferences_met(with_mb_smf, option) == OGS_SBI_PREFERENCE_COLLOCATED);
    CHECK(ogs_sbi_discovery_option_preferences_met(alone, option) == 0);
    CHECK(ogs_sbi_discovery_required_preferences(OpenAPI_nf_type_SMF, OpenAPI_nf_type_AMF, option) == OGS_SBI_PREFERENCE_COLLOCATED);
    /* it is not a filter */
    CHECK(smf_matched_by(alone, option) == true);

    /* the request carries it and the NRF reads it */
    request = ogs_nnrf_disc_build_discover(OpenAPI_nf_type_AMF, OpenAPI_nf_type_SMF, option);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("UPF,MB_SMF", ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_PREFERRED_COLLOCATED_NF_TYPES));
        CHECK(parse_at_the_nrf(request, &parsed) == OGS_OK);
        CHECK(parsed.param.discovery_option != NULL && parsed.param.discovery_option->num_of_preferred_collocated_nf_types == 2);
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(request);
    }
    ogs_sbi_discovery_option_free(option);

    /* nothing is required when no NF is collocated with the types */
    option = ogs_sbi_discovery_option_new();
    ogs_sbi_discovery_option_add_preferred_collocated_nf_type(option, OpenAPI_collocated_nf_type_SMF);
    CHECK(ogs_sbi_discovery_required_preferences(OpenAPI_nf_type_SMF, OpenAPI_nf_type_AMF, option) == 0);
    ogs_sbi_discovery_option_free(option);

    ogs_sbi_nf_instance_remove_all();
}

/*
 * The NF registers its own location, from the configuration (sbi.locality), and the time it started.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “Operator defined information about the location of the NF instance (e.g. geographic location, data center)”
 */
static void test_bcd1f5dbe768_the_nf_has_its_own_locality_from_the_configuration(void)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    OpenAPI_nf_profile_t *profile = ogs_nnrf_nfm_build_nf_profile(self, OpenAPI_service_name_NULL, NULL, false);

    CHECK_STR("dc-9", self->locality);
    CHECK(profile != NULL);
    if (profile) {
        CHECK_STR("dc-9", profile->locality);
        CHECK(profile->recovery_time != NULL);
        ogs_nnrf_nfm_free_nf_profile(profile);
    }
}

int main(void)
{
    if (setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SBI context\n");
        return 2;
    }

    /* first: the tests that follow remove all the NF instances, the one of the NF itself too */
    test_bcd1f5dbe768_the_nf_has_its_own_locality_from_the_configuration();
    test_ce03f27d926b_the_request_carries_the_tai_list();
    test_ce03f27d926b_the_tai_list_is_an_array_of_tai();
    test_ce03f27d926b_the_nrf_returns_the_nfs_that_support_all_the_tais();
    test_ce03f27d926b_the_nrf_applies_the_list_to_nef_nwdaf_dccf_and_mfaf();
    test_956c70198c7d_the_request_carries_the_supported_features();
    test_956c70198c7d_the_nrf_returns_the_mb_smf_that_supports_the_feature();
    test_bcd1f5dbe768_the_backup_guamis_of_an_amf_are_kept();
    test_bcd1f5dbe768_the_nrf_returns_the_backup_amf_of_the_gone_amf();
    test_88abee9def38_the_consumer_takes_one_of_the_addresses_at_random();
    test_88abee9def38_the_fqdn_is_used_with_https();
    test_586c7079e42e_the_request_carries_the_amf_region_and_the_amf_set();
    test_586c7079e42e_a_value_of_another_form_is_refused();
    test_586c7079e42e_the_nrf_returns_the_amfs_of_the_region_and_of_the_set();
    test_bcd1f5dbe768_the_request_carries_the_preferences();
    test_bcd1f5dbe768_the_nrf_prefers_the_nfs_that_meet_the_preferences();
    test_bcd1f5dbe768_the_nrf_tells_the_combined_smf_pgw_from_the_standalone_smf();
    test_bcd1f5dbe768_the_locality_and_the_pgw_fqdn_are_kept();
    test_bcd1f5dbe768_the_nrf_prefers_the_nfs_collocated_with_the_types();
    test_88abee9def38_the_nf_is_selected_by_priority_and_weight();
    test_88abee9def38_the_priority_of_the_service_has_precedence();
    test_92773b8f5b_a_suspended_or_undiscoverable_nf_is_not_selected();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
