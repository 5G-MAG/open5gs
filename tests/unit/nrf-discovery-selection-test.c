/*
 * Unit test of how the NF discovery selects the NF (the tai-list parameter, the supported-features parameter), and the
 * address and the FQDN a consumer takes from the profile it gets.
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
    test_956c70198c7d_the_request_carries_the_supported_features();
    test_956c70198c7d_the_nrf_returns_the_mb_smf_that_supports_the_feature();
    test_88abee9def38_the_consumer_takes_one_of_the_addresses_at_random();
    test_88abee9def38_the_fqdn_is_used_with_https();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
