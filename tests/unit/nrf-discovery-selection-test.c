/*
 * Unit test of how the NF discovery selects the NF: the tai-list parameter, the supported-features parameter, the AMF that acts
 * as a backup for a GUAMI, and the address and FQDN a consumer takes from the profile it gets.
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

int main(void)
{
    if (setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SBI context\n");
        return 2;
    }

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

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
