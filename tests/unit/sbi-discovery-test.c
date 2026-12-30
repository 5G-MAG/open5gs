/*
 * 5G-MAG Reference Tools
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/* What an NF does with the NFProfiles that the NRF gives it: which NF instance, service instance and address it uses. */

#include <unistd.h>

#include "ogs-sbi.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define ID_A "1cb58eca-4e84-41ed-aa10-9f892634b770"
#define ID_B "2cb58eca-4e84-41ed-aa10-9f892634b770"
#define ID_C "3cb58eca-4e84-41ed-aa10-9f892634b770"
#define SELECTIONS 4000

/* The NFs that the last search of the NRF gave, each one with its NFProfile without what is always the same */
static ogs_sbi_nf_instance_t *nf(const char *id, const char *type, const char *attributes)
{
    char *text = ogs_msprintf("{\"validityPeriod\":3600,\"nfInstances\":[{\"nfInstanceId\":\"%s\",\"nfType\":\"%s\",\"nfStatus\":\"REGISTERED\"%s%s}]}",
            id, type, *attributes ? "," : "", attributes);
    cJSON *json = cJSON_Parse(text);
    OpenAPI_search_result_t *result = NULL;

    ogs_assert(json);
    result = OpenAPI_search_result_parseFromJSON(json);
    ogs_assert(result);
    ogs_nnrf_disc_handle_nf_discover_search_result(result);
    OpenAPI_search_result_free(result);
    cJSON_Delete(json);
    ogs_free(text);
    return ogs_sbi_nf_instance_find((char *)id);
}

static void forget_all(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL, *next = NULL;

    ogs_list_for_each_safe(&ogs_sbi_self()->nf_instance_list, next, nf_instance)
        if (NF_INSTANCE_ID_IS_OTHERS(nf_instance->id)) {
            ogs_sbi_nf_fsm_fini(nf_instance);
            ogs_sbi_nf_instance_remove(nf_instance);
        }
}

/* A service of an NFProfile; attributes starts with a comma, or is empty */
#define SERVICE(id, attributes) \
    "{\"serviceInstanceId\":\"" id "\",\"serviceName\":\"nmbsmf-mbssession\",\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\"," \
    "\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}]" attributes "}"
#define SERVICES(list) "\"nfServices\":[" list "]"
#define AT(address) ",\"ipEndPoints\":[{\"ipv4Address\":\"" address "\",\"port\":7777}]"

static ogs_sbi_discovery_option_t *option_of(OpenAPI_service_name_e service)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();

    ogs_sbi_discovery_option_add_service_names(option, service);
    return option;
}

/* How many times in SELECTIONS the NF instance is the one that is selected */
static int selected(const ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_type_e type, ogs_sbi_discovery_option_t *option)
{
    int i, num = 0;

    for (i = 0; i < SELECTIONS; i++)
        num += ogs_sbi_nf_instance_find_by_discovery_param(type, OpenAPI_nf_type_NEF, option) == nf_instance;
    return num;
}

/* IETF RFC 2782: what each random number selects */
static void test_rule(void)
{
    char a, b, c, d;
    const ogs_sbi_candidate_t weights[] = { { &a, 1, 1, 0 }, { &b, 1, 1, 1 }, { &c, 1, 1, 3 }, { &d, 2, 0, 1000 } };
    const ogs_sbi_candidate_t zeros[] = { { &a, 5, 5, 0 }, { &b, 5, 5, 0 }, { &c, 6, 5, 1 } };
    const ogs_sbi_candidate_t infos[] = { { &a, 1, 9, 1000 }, { &b, 1, 3, 1 }, { &c, 2, 0, 1 } };

    CHECK(ogs_sbi_candidate_select(weights, 0, 7) == NULL);
    CHECK(ogs_sbi_candidate_select(weights, 4, 0) == &a);
    CHECK(ogs_sbi_candidate_select(weights, 4, 1) == &b);
    CHECK(ogs_sbi_candidate_select(weights, 4, 2) == &c);
    CHECK(ogs_sbi_candidate_select(weights, 4, 4) == &c);
    CHECK(ogs_sbi_candidate_select(weights, 4, 5) == &a);
    CHECK(ogs_sbi_candidate_select(zeros, 3, 0) == &a && ogs_sbi_candidate_select(zeros, 3, 1) == &b);
    CHECK(ogs_sbi_candidate_select(infos, 3, 0) == &b && ogs_sbi_candidate_select(infos, 3, 1) == &b);
}

static void test_nf_instances(void)
{
    ogs_sbi_discovery_option_t *option = option_of(OpenAPI_service_name_nmbsmf_mbssession);
    ogs_sbi_nf_instance_t *a = NULL, *b = NULL, *c = NULL;
    int num;

    /* The capacity is the share of each one */
    a = nf(ID_A, "MB_SMF", "\"priority\":5,\"capacity\":300," SERVICES(SERVICE("a", AT("127.0.0.21"))));
    b = nf(ID_B, "MB_SMF", "\"priority\":5,\"capacity\":100," SERVICES(SERVICE("b", AT("127.0.0.22"))));
    num = selected(a, OpenAPI_nf_type_MB_SMF, option);
    CHECK(num > SELECTIONS * 70 / 100 && num < SELECTIONS * 80 / 100);
    CHECK(selected(b, OpenAPI_nf_type_MB_SMF, NULL) > SELECTIONS * 20 / 100);

    /* A lower value is a higher priority */
    c = nf(ID_C, "MB_SMF", "\"priority\":4,\"capacity\":1," SERVICES(SERVICE("c", AT("127.0.0.23"))));
    CHECK(selected(c, OpenAPI_nf_type_MB_SMF, option) == SELECTIONS);
    /* The one of the service is before the one of the NF */
    b = nf(ID_B, "MB_SMF", "\"priority\":5,\"capacity\":100," SERVICES(SERVICE("b", ",\"priority\":3" AT("127.0.0.22"))));
    CHECK(selected(b, OpenAPI_nf_type_MB_SMF, option) == SELECTIONS);
    CHECK(selected(c, OpenAPI_nf_type_MB_SMF, NULL) == SELECTIONS);
    /* The NF does not have it any more */
    b = nf(ID_B, "MB_SMF", "\"priority\":5,\"capacity\":100," SERVICES(SERVICE("b", AT("127.0.0.22"))));
    CHECK(selected(c, OpenAPI_nf_type_MB_SMF, option) == SELECTIONS);
    c = nf(ID_C, "MB_SMF", SERVICES(SERVICE("c", AT("127.0.0.23"))));
    CHECK(c->priority == 0 && c->capacity == 100);
    ogs_sbi_discovery_option_free(option);
    forget_all();
}

/* TS 29.510 V19.8.0 clause 6.1.6.2.12: “The priority in SmfInfo applies between SMFs or SMF Services with the same priority.” */
static void test_smf_info(void)
{
#define SMF_INFO(tac, attributes) \
    "{\"sNssaiSmfInfoList\":[{\"sNssai\":{\"sst\":1},\"dnnSmfInfoList\":[{\"dnn\":\"internet\"}]}]," \
    "\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"" tac "\"}]" attributes "}"
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    ogs_sbi_nf_instance_t *a = NULL, *b = NULL;
    ogs_5gs_tai_t tai;

    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&tai.plmn_id, 999, 70, 2);
    tai.tac.v = 1;
    ogs_sbi_discovery_option_set_tai(option, &tai);

    a = nf(ID_A, "SMF", "\"priority\":7,\"smfInfoList\":{\"1\":" SMF_INFO("000001", ",\"priority\":20") ",\"2\":"
            SMF_INFO("000002", ",\"priority\":1") "}");
    b = nf(ID_B, "SMF", "\"priority\":7,\"smfInfo\":" SMF_INFO("000001", ",\"priority\":10"));
    CHECK(selected(b, OpenAPI_nf_type_SMF, option) == SELECTIONS);
    /* Without one, it is that of the NF */
    a = nf(ID_A, "SMF", "\"priority\":7,\"smfInfo\":" SMF_INFO("000001", ""));
    CHECK(selected(a, OpenAPI_nf_type_SMF, option) == SELECTIONS);
    b = nf(ID_B, "SMF", "\"priority\":6,\"smfInfo\":" SMF_INFO("000001", ",\"priority\":10"));
    CHECK(selected(b, OpenAPI_nf_type_SMF, option) == SELECTIONS);
    ogs_sbi_discovery_option_free(option);
    forget_all();
}

static bool uses(const ogs_sbi_client_t *client, const char *address)
{
    char buf[OGS_ADDRSTRLEN];

    return client && client->addr && !strcmp(OGS_ADDR(client->addr, buf), address);
}

static void test_service_instances(void)
{
    ogs_sbi_nf_instance_t *a = NULL;
    int i, first = 0, second = 0;

    a = nf(ID_A, "MB_SMF", SERVICES(SERVICE("a", ",\"priority\":9" AT("127.0.0.21")) "," SERVICE("b", ",\"priority\":8" AT("127.0.0.22"))));
    CHECK(uses(ogs_sbi_client_find_by_service(a, OpenAPI_service_name_nmbsmf_mbssession), "127.0.0.22"));
    CHECK(uses(ogs_sbi_client_find_by_service_name(a, (char *)"nmbsmf-mbssession", (char *)"v1"), "127.0.0.22"));
    CHECK(!ogs_sbi_client_find_by_service_name(a, (char *)"nmbsmf-mbssession", (char *)"v2"));
    CHECK(!ogs_sbi_client_find_by_service(a, OpenAPI_service_name_nmbsmf_tmgi));
    forget_all();

    /* The same one always, and not the same one for each consumer */
    for (i = 0; i < 400; i++) {
        ogs_sbi_client_t *client = NULL;

        a = nf(ID_A, "MB_SMF", SERVICES(SERVICE("a", AT("127.0.0.21")) "," SERVICE("b", AT("127.0.0.22"))));
        client = ogs_sbi_client_find_by_service(a, OpenAPI_service_name_nmbsmf_mbssession);
        first += uses(client, "127.0.0.21");
        second += uses(client, "127.0.0.22");
        CHECK(ogs_sbi_client_find_by_service(a, OpenAPI_service_name_nmbsmf_mbssession) == client);
        forget_all();
    }
    CHECK(first > 120 && second > 120 && first + second == 400);
}

/* TS 29.510 V19.8.0 clause 6.1.6.2.3, NOTE 7 of table 6.1.6.2.3-1 */
static void test_addresses(void)
{
    static const char end_points[] = ",\"ipEndPoints\":[{\"ipv4Address\":\"127.0.0.21\",\"port\":7001},{\"ipv6Address\":\"::1\",\"port\":7002},"
        "{\"ipv4Address\":\"127.0.0.23\",\"port\":7003}]";
    char *services = ogs_msprintf("\"nfServices\":[" SERVICE("a", "%s") "]", end_points);
    ogs_sbi_nf_instance_t *a = NULL;
    ogs_sbi_client_t *client = NULL;
    int i, first = 0, third = 0;

    for (i = 0; i < 400; i++) {
        a = nf(ID_A, "MB_SMF", services);
        client = ogs_sbi_client_find_by_service(a, OpenAPI_service_name_nmbsmf_mbssession);
        CHECK(client && !client->addr6);
        first += uses(client, "127.0.0.21") && client->fqdn_port == 7001;
        third += uses(client, "127.0.0.23") && client->fqdn_port == 7003;
        /* The NF changes something else of its profile */
        a = nf(ID_A, "MB_SMF", services);
        CHECK(ogs_sbi_client_find_by_service(a, OpenAPI_service_name_nmbsmf_mbssession) == client);
        forget_all();
    }
    CHECK(first > 120 && third > 120 && first + third == 400);
    ogs_free(services);

    /* Those of the NF, which has more than one too */
    for (i = 0, first = third = 0; i < 400; i++) {
        a = nf(ID_A, "MB_SMF", "\"ipv4Addresses\":[\"127.0.0.31\",\"127.0.0.33\"]," SERVICES(SERVICE("a", "")));
        client = ogs_sbi_client_find_by_service(a, OpenAPI_service_name_nmbsmf_mbssession);
        first += uses(client, "127.0.0.31") && OGS_PORT(client->addr) == 80;
        third += uses(client, "127.0.0.33") && OGS_PORT(client->addr) == 80;
        forget_all();
    }
    CHECK(first > 120 && third > 120 && first + third == 400);
    a = nf(ID_A, "MB_SMF", "\"ipv4Addresses\":[\"127.0.0.31\"]," SERVICES(SERVICE("a", AT("127.0.0.21"))));
    CHECK(uses(ogs_sbi_client_find_by_service(a, OpenAPI_service_name_nmbsmf_mbssession), "127.0.0.21"));
    forget_all();
}

/* sbi.nf_instance of the configuration */
static void test_registered_profile(void)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    OpenAPI_nf_profile_t *profile = NULL;
    OpenAPI_nf_service_t *service = NULL;

    ogs_sbi_nf_instance_build_default(self);
    ogs_sbi_nf_service_add_version(ogs_sbi_nf_service_build_default(self, OpenAPI_service_name_nnef_pfdmanagement),
            OGS_SBI_API_V1, OGS_SBI_API_V1_0_0, NULL);
    profile = ogs_nnrf_nfm_build_nf_profile(self, OpenAPI_service_name_NULL, NULL, false);
    ogs_assert(profile && profile->nf_services && profile->nf_services->count == 1);
    service = profile->nf_services->first->data;
    CHECK(profile->is_priority && profile->priority == 12 && profile->is_capacity && profile->capacity == 65535);
    CHECK(profile->locality && !strcmp(profile->locality, "north"));
    {
        ogs_time_t started = 0;

        CHECK(profile->recovery_time && ogs_sbi_time_from_string(&started, profile->recovery_time));
        CHECK(started == ogs_sbi_self()->nf_profile.recovery_time && started <= ogs_time_now() && ogs_time_now() - started < ogs_time_from_sec(60));
    }
    CHECK(service->is_priority && service->priority == 12 && service->is_capacity && service->capacity == 65535);
    ogs_nnrf_nfm_free_nf_profile(profile);
}

/* === Query parameters === */

/* The parameters of a request that has these ones, given as in the URI; NULL if they are not valid */
static ogs_sbi_discovery_option_t *parse(const char *name, const char *value)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    char *v = ogs_strdup(value);
    bool is_valid = false;

    CHECK(ogs_sbi_discovery_option_parse_more_param(option, name, v, &is_valid));
    ogs_free(v);
    if (is_valid)
        return option;
    ogs_sbi_discovery_option_free(option);
    return NULL;
}

static bool is_valid(const char *name, const char *value)
{
    ogs_sbi_discovery_option_t *option = parse(name, value);

    if (!option)
        return false;
    ogs_sbi_discovery_option_free(option);
    return true;
}

#define TAI(tac) "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"" tac "\"}"

static void test_query_parameters(void)
{
    static const struct { const char *name, *value; } params[] = {
        { "supported-features", "1a" }, { "amf-region-id", "02" }, { "amf-set-id", "3fF" }, { "preferred-tai", TAI("000001") },
        { "preferred-locality", "north & east" }, { "preferred-nf-instances", ID_A "," ID_B },
        { "preferred-collocated-nf-types", "SMF,UPF" }, { "preferred-features", "{\"nmbsmf-mbssession\":\"2\"}" },
    };
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new(), *read = NULL;
    ogs_hash_index_t *hi = NULL;
    int i, headers;

    for (i = 0; i < OGS_ARRAY_SIZE(params); i++) {
        bool valid = false;

        CHECK(ogs_sbi_discovery_option_parse_more_param(option, params[i].name, (char *)params[i].value, &valid) && valid);
    }
    for (headers = 0; headers < 2; headers++) {
        const char *prefix = headers ? OGS_SBI_CUSTOM_DISCOVERY_COMMON : NULL;
        ogs_hash_t *hash = ogs_hash_make(), *again = ogs_hash_make();

        ogs_sbi_discovery_option_set_more_params(option, hash, prefix);
        CHECK(ogs_hash_count(hash) == OGS_ARRAY_SIZE(params));
        read = ogs_sbi_discovery_option_new();
        for (hi = ogs_hash_first(hash); hi; hi = ogs_hash_next(hi)) {
            bool valid = false;

            CHECK(ogs_sbi_discovery_option_parse_more_param(read,
                        (char *)ogs_hash_this_key(hi) + (prefix ? strlen(prefix) : 0), ogs_hash_this_val(hi), &valid) && valid);
        }
        ogs_sbi_discovery_option_set_more_params(read, again, NULL);
        for (i = 0; i < OGS_ARRAY_SIZE(params); i++) {
            char *v = ogs_sbi_header_get(again, params[i].name);

            CHECK(v && !strcmp(v, params[i].value));
        }
        ogs_sbi_discovery_option_free(read);
        ogs_sbi_http_hash_free(hash);
        ogs_sbi_http_hash_free(again);
    }
    ogs_sbi_discovery_option_free(option);

    CHECK(!is_valid("supported-features", "xyz") && is_valid("supported-features", "00f"));
    CHECK(!is_valid("amf-region-id", "1") && !is_valid("amf-region-id", "123") && !is_valid("amf-region-id", "g1"));
    CHECK(!is_valid("amf-set-id", "400") && !is_valid("amf-set-id", "01") && is_valid("amf-set-id", "001"));
    CHECK(!is_valid("preferred-tai", "1") && !is_valid("preferred-nf-instances", "") && !is_valid("preferred-collocated-nf-types", ","));
    CHECK(!is_valid("preferred-features", "{}") && !is_valid("preferred-features", "{\"nmbsmf-tmgi\":2}") &&
            !is_valid("preferred-features", "{\"nmbsmf-tmgi\":\"x\"}") && !is_valid("preferred-features", "[\"2\"]"));
}

static ogs_sbi_request_t *build_request(void *context, void *data)
{
    ogs_sbi_message_t message;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = (char *)"nmbsmf-mbssession";
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)"mbs-sessions";
    return ogs_sbi_build_request(&message);
}

/* They are sent to the NRF, or to the SCP that does the discovery */
static void test_parameters_of_a_discovery(void)
{
    static ogs_sbi_object_t object;
    ogs_sbi_nf_instance_t *scp = ogs_sbi_nf_instance_add();
    ogs_sbi_client_t *next_hop = ogs_sbi_client_from_uri("http://127.0.0.1:7872");
    ogs_sbi_discovery_option_t *option = parse("supported-features", "3");
    ogs_sbi_request_t *request = ogs_nnrf_disc_build_discover(OpenAPI_nf_type_MB_SMF, OpenAPI_nf_type_NEF, option);
    ogs_sbi_xact_t *xact = NULL;
    const char *value = NULL;

    ogs_assert(request && next_hop);
    value = ogs_sbi_header_get(request->http.params, "supported-features");
    CHECK(value && !strcmp(value, "3"));
    ogs_sbi_request_free(request);

    ogs_sbi_nf_instance_set_type(scp, OpenAPI_nf_type_SCP);
    OGS_SBI_SETUP_CLIENT(scp, next_hop);
    ogs_sbi_self()->scp_instance = scp;

    /* The locality of the configuration is the one that is preferred */
    xact = ogs_sbi_xact_add(0, &object, OpenAPI_service_name_nmbsmf_mbssession, option, build_request, NULL, NULL);
    ogs_assert(xact);
    CHECK(option->preferred_locality && !strcmp(option->preferred_locality, "north"));
    CHECK(ogs_sbi_discover_and_send(xact) == OGS_OK);
    value = ogs_sbi_header_get(xact->request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_COMMON "supported-features");
    CHECK(value && !strcmp(value, "3"));
    value = ogs_sbi_header_get(xact->request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_COMMON "preferred-locality");
    CHECK(value && !strcmp(value, "north"));
    ogs_sbi_xact_remove(xact);

    option = parse("preferred-locality", "south");
    xact = ogs_sbi_xact_add(0, &object, OpenAPI_service_name_nmbsmf_mbssession, option, build_request, NULL, NULL);
    ogs_assert(xact);
    CHECK(!strcmp(option->preferred_locality, "south"));
    ogs_sbi_xact_remove(xact);

    ogs_sbi_client_stop_all();
    ogs_sbi_self()->scp_instance = NULL;
    ogs_sbi_nf_instance_remove(scp);
}

static bool is_matched(ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_discovery_option_t *option)
{
    return ogs_sbi_discovery_option_is_matched(nf_instance, OpenAPI_nf_type_SMF, option);
}

static void test_required_features(void)
{
    ogs_sbi_nf_instance_t *a = nf(ID_A, "MB_SMF", SERVICES(SERVICE("a", ",\"supportedFeatures\":\"100A\"")));
    ogs_sbi_nf_instance_t *b = nf(ID_B, "MB_SMF", SERVICES(SERVICE("b", "")));
    static const struct { const char *features; bool a, b; } cases[] = {
        { "2", true, false }, { "0000008", true, false }, { "a", true, false }, { "1002", true, false }, { "0", true, true },
        { "1", false, false }, { "3", false, false }, { "21000", false, false }, { "", true, true },
    };
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        ogs_sbi_discovery_option_t *option = parse("supported-features", cases[i].features);

        /* Without the name of one service only, it is ignored */
        CHECK(is_matched(a, option) && is_matched(b, option));
        ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_nmbsmf_mbssession);
        CHECK(is_matched(a, option) == cases[i].a && is_matched(b, option) == cases[i].b);
        ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_nmbsmf_tmgi);
        CHECK(is_matched(a, option) && is_matched(b, option));
        ogs_sbi_discovery_option_free(option);
    }
    forget_all();
}

static void test_amf_set(void)
{
    ogs_sbi_nf_instance_t *amf = nf(ID_A, "AMF", "\"amfInfo\":{\"amfRegionId\":\"02\",\"amfSetId\":\"3fa\",\"guamiList\":["
            "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"amfId\":\"02fe80\"}]}");
    static const struct { const char *name, *value; bool matched; } cases[] = {
        { "amf-region-id", "02", true }, { "amf-region-id", "03", false }, { "amf-set-id", "3FA", true }, { "amf-set-id", "3fb", false },
    };
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        ogs_sbi_discovery_option_t *option = parse(cases[i].name, cases[i].value);

        CHECK(is_matched(amf, option) == cases[i].matched);
        ogs_sbi_discovery_option_free(option);
    }
    forget_all();
}

/* TS 29.510 V19.8.0 clause 6.1.6.2.11: “indicates the GUAMIs for which the AMF can act as Backup, when the serving AMF has failed or under
 * planned removal” */
static void test_backup_amf(void)
{
#define GUAMI(amf_id) "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"amfId\":\"" amf_id "\"}"
#define AMF_INFO(amf_id, more) "\"amfInfo\":{\"amfRegionId\":\"02\",\"amfSetId\":\"001\",\"guamiList\":[" GUAMI(amf_id) "]" more "}"
    static const char *backups[] = { "backupInfoAmfFailure", "backupInfoAmfRemoval" };
    ogs_guami_t guami;
    int i;

    memset(&guami, 0, sizeof(guami));
    ogs_plmn_id_build(&guami.plmn_id, 999, 70, 2);
    ogs_amf_id_from_string(&guami.amf_id, "020043");
    for (i = 0; i < OGS_ARRAY_SIZE(backups); i++) {
        ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
        char *attributes = ogs_msprintf("\"amfInfo\":{\"amfRegionId\":\"02\",\"amfSetId\":\"001\",\"guamiList\":[" GUAMI("020042") "],"
                "\"%s\":[" GUAMI("020043") "]}", backups[i]);
        ogs_sbi_nf_instance_t *backup = nf(ID_B, "AMF", attributes);

        ogs_free(attributes);
        nf(ID_A, "AMF", AMF_INFO("020041", ""));
        ogs_sbi_discovery_option_set_guami(option, &guami);
        /* The NRF is the one that knows if the AMF of the GUAMI is gone */
        CHECK(!ogs_sbi_nf_instance_find_by_discovery_param(OpenAPI_nf_type_AMF, OpenAPI_nf_type_SMF, option));
        option->nrf_was_asked = true;
        CHECK(selected(backup, OpenAPI_nf_type_AMF, option) == SELECTIONS);
        CHECK(selected(nf(ID_C, "AMF", AMF_INFO("020043", "")), OpenAPI_nf_type_AMF, option) == SELECTIONS);
        ogs_sbi_discovery_option_free(option);
        forget_all();
    }
}

static int num_of_restarted;

static void nf_restarted(ogs_sbi_nf_instance_t *nf_instance)
{
    num_of_restarted++;
    CHECK(!strcmp(nf_instance->id, ID_A) && ogs_time_sec(nf_instance->recovery_time) == 1767225600 + num_of_restarted);
    /* The profile is the new one and can be used */
    CHECK(ogs_list_count(&nf_instance->nf_service_list) == 1 &&
            ((ogs_sbi_nf_service_t *)ogs_list_first(&nf_instance->nf_service_list))->client);
}

static void discover_started_at(const char *recovery_time)
{
    char *text = ogs_msprintf("{\"validityPeriod\":30,\"nfInstances\":[{\"nfInstanceId\":\"" ID_A "\",\"nfType\":\"MB_SMF\",\"nfStatus\":\"REGISTERED\","
            "\"ipv4Addresses\":[\"127.0.0.21\"]%s%s%s," SERVICES(SERVICE("a", AT("127.0.0.21"))) "}]}",
            recovery_time ? ",\"recoveryTime\":\"" : "", recovery_time ? recovery_time : "", recovery_time ? "\"" : "");
    cJSON *json = cJSON_Parse(text);
    OpenAPI_search_result_t *result = OpenAPI_search_result_parseFromJSON(json);

    ogs_assert(result);
    ogs_nnrf_disc_handle_nf_discover_search_result(result);
    OpenAPI_search_result_free(result);
    cJSON_Delete(json);
    ogs_free(text);
}

/* TS 29.510 V19.8.0 clause 6.1.6.2.2: “This may be used to detect a restart of a NF and to trigger appropriate actions” */
static void test_restart(void)
{
    ogs_sbi_restart_set_cb(nf_restarted);
    discover_started_at("2026-01-01T00:00:01Z");
    CHECK(num_of_restarted == 1);
    discover_started_at("2026-01-01T00:00:01Z");
    CHECK(num_of_restarted == 1);
    discover_started_at("2026-01-01T01:00:02+01:00");
    CHECK(num_of_restarted == 2);
    discover_started_at("2026-01-01T00:00:01Z");
    discover_started_at(NULL);
    discover_started_at("then");
    CHECK(num_of_restarted == 2);
    ogs_sbi_restart_set_cb(NULL);
    forget_all();
}

/* Those with what is preferred are the ones to choose, and all of them if none has it */
static void test_preferences(void)
{
    ogs_sbi_nf_instance_t *a = nf(ID_A, "MB_SMF", "\"priority\":1," SERVICES(SERVICE("a", AT("127.0.0.21"))));
    ogs_sbi_nf_instance_t *b = nf(ID_B, "MB_SMF", "\"priority\":2,\"locality\":\"north\","
            "\"collocatedNfInstances\":[{\"nfInstanceId\":\"" ID_C "\",\"nfType\":\"SMF\"}],"
            "\"mbSmfInfoList\":{\"1\":{\"taiList\":[" TAI("000001") "]}},"
            SERVICES(SERVICE("b", AT("127.0.0.22") ",\"supportedFeatures\":\"2\"")));
    static const struct { const char *name, *value; bool b; } cases[] = {
        { "preferred-nf-instances", ID_C "," ID_B, true }, { "preferred-nf-instances", ID_C, false },
        { "preferred-locality", "north", true }, { "preferred-locality", "nort", false },
        { "preferred-features", "{\"nmbsmf-mbssession\":\"2\"}", true }, { "preferred-features", "{\"nmbsmf-mbssession\":\"4\"}", false },
        { "preferred-features", "{\"nmbsmf-mbssession\":\"2\",\"nmbsmf-tmgi\":\"1\"}", false },
        { "preferred-collocated-nf-types", "SMF", true }, { "preferred-collocated-nf-types", "SMF,UPF", false },
        { "preferred-collocated-nf-types", "UNKNOWN", false },
    };
    ogs_sbi_discovery_option_t *option = NULL;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        option = parse(cases[i].name, cases[i].value);
        CHECK(selected(cases[i].b ? b : a, OpenAPI_nf_type_MB_SMF, option) == SELECTIONS);
        ogs_sbi_discovery_option_free(option);
    }

    /* The first one can be selected for any TAI */
    nf(ID_A, "MB_SMF", "\"priority\":1,\"mbSmfInfoList\":{\"1\":{\"taiList\":[" TAI("000002") "]}}," SERVICES(SERVICE("a", AT("127.0.0.21"))));
    option = parse("preferred-tai", TAI("000001"));
    CHECK(selected(b, OpenAPI_nf_type_MB_SMF, option) == SELECTIONS);
    /* The NF instance is before the TAI, and the TAI before the locality */
    {
        bool valid;

        ogs_sbi_discovery_option_set_preferred_locality(option, "north");
        nf(ID_C, "MB_SMF", "\"priority\":1,\"locality\":\"north\",\"mbSmfInfoList\":{\"1\":{\"taiList\":[" TAI("000002") "]}},"
                SERVICES(SERVICE("c", AT("127.0.0.23"))));
        CHECK(selected(b, OpenAPI_nf_type_MB_SMF, option) == SELECTIONS);
        CHECK(ogs_sbi_discovery_option_parse_more_param(option, "preferred-nf-instances", (char *)ID_A, &valid));
        CHECK(selected(ogs_sbi_nf_instance_find((char *)ID_A), OpenAPI_nf_type_MB_SMF, option) == SELECTIONS);
    }
    ogs_sbi_discovery_option_free(option);
    forget_all();
}

static int notification_status;

static bool take_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    notification_status = response->status;
    ogs_sbi_response_free(response);
    return true;
}

/* A notification of the NRF about ID_A: more starts with a comma, or is empty */
static int notify(const char *event, const char *more, const char *status, const char *services)
{
    static ogs_sbi_server_actions_t actions = { .send_response = take_response };
    static ogs_sbi_server_t server = { .scheme = OpenAPI_uri_scheme_http, .actions = &actions };
    static ogs_sbi_stream_common_t stream = { .id = 1000, .server = &server };
    char *text = ogs_msprintf("{\"event\":\"%s\",\"nfInstanceUri\":\"http://127.0.0.10:7777/nnrf-nfm/v1/nf-instances/" ID_A "\"%s,"
            "\"nfProfile\":{\"nfInstanceId\":\"" ID_A "\",\"nfType\":\"MB_SMF\",\"nfStatus\":\"%s\",\"nfServices\":[%s]}}",
            event, more, status, services);
    cJSON *json = cJSON_Parse(text);
    ogs_sbi_message_t message;

    ogs_assert(json);
    memset(&message, 0, sizeof(message));
    message.NotificationData = OpenAPI_notification_data_parseFromJSON(json);
    ogs_assert(message.NotificationData);
    notification_status = 0;
    ogs_nnrf_nfm_handle_nf_status_notify((ogs_sbi_stream_t *)&stream, &message);
    OpenAPI_notification_data_free(message.NotificationData);
    cJSON_Delete(json);
    ogs_free(text);
    return notification_status;
}

#define SESSION SERVICE("a", AT("127.0.0.21"))
#define TMGI "{\"serviceInstanceId\":\"t\",\"serviceName\":\"nmbsmf-tmgi\",\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\"," \
    "\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}]" AT("127.0.0.21") "}"
#define OF(condition) ",\"subscriptionContext\":{\"subscriptionId\":\"1\",\"subscrCond\":{" condition "}}"

/* TS 29.510 V19.8.0 table 6.1.6.3.7-1: “An NF instance cannot be discovered by other NFs if the NF status is set to "SUSPENDED" or "UNDISCOVERABLE".” */
static void test_undiscoverable(void)
{
    static const char *const states[] = { "UNDISCOVERABLE", "SUSPENDED" };
    ogs_sbi_discovery_option_t *any = option_of(OpenAPI_service_name_nmbsmf_mbssession);
    ogs_sbi_discovery_option_t *that = option_of(OpenAPI_service_name_nmbsmf_mbssession);
    ogs_sbi_nf_instance_t *a = NULL;
    int i;

    ogs_sbi_discovery_option_set_target_nf_instance_id(that, (char *)ID_A);
    for (i = 0; i < OGS_ARRAY_SIZE(states); i++) {
        CHECK(notify("NF_REGISTERED", "", "REGISTERED", SESSION) == 204);
        a = ogs_sbi_nf_instance_find((char *)ID_A);
        CHECK(a && ogs_sbi_nf_instance_find_by_discovery_param(OpenAPI_nf_type_MB_SMF, OpenAPI_nf_type_NEF, any) == a);

        CHECK(notify("NF_PROFILE_CHANGED", "", states[i], SESSION) == 204);
        CHECK(!ogs_sbi_nf_instance_find_by_discovery_param(OpenAPI_nf_type_MB_SMF, OpenAPI_nf_type_NEF, any));
        CHECK(!ogs_sbi_nf_instance_find_by_discovery_param(OpenAPI_nf_type_MB_SMF, OpenAPI_nf_type_NEF, NULL));
        /* what it already has can still be released */
        CHECK(a && ogs_sbi_nf_instance_find_by_discovery_param(OpenAPI_nf_type_MB_SMF, OpenAPI_nf_type_NEF, that) == a);
    }
    ogs_sbi_discovery_option_free(any);
    ogs_sbi_discovery_option_free(that);
    forget_all();
}

/* A notification only has the service of its subscription */
static void test_notifications_of_two_services(void)
{
#define OF_SESSION OF("\"serviceName\":\"nmbsmf-mbssession\"")
#define OF_TMGI OF("\"serviceName\":\"nmbsmf-tmgi\"")
#define REMOVED ",\"conditionEvent\":\"NF_REMOVED\""
    ogs_sbi_nf_instance_t *a = NULL;

    CHECK(notify("NF_REGISTERED", OF_SESSION, "REGISTERED", SESSION) == 204);
    CHECK(notify("NF_REGISTERED", OF_TMGI, "REGISTERED", TMGI) == 204);
    a = ogs_sbi_nf_instance_find((char *)ID_A);
    CHECK(a && ogs_list_count(&a->nf_service_list) == 2);
    if (!a) return;

    /* also when the consumer is not authorized any more, and the service is still there */
    CHECK(notify("NF_PROFILE_CHANGED", OF_SESSION REMOVED, "REGISTERED", SESSION) == 204);
    CHECK(!ogs_sbi_nf_service_find_by_name(a, OpenAPI_service_name_nmbsmf_mbssession));
    CHECK(ogs_sbi_nf_service_find_by_name(a, OpenAPI_service_name_nmbsmf_tmgi));

    /* the notification for the type of NF has all of them */
    CHECK(notify("NF_PROFILE_CHANGED", OF("\"nfType\":\"MB_SMF\""), "REGISTERED", SESSION) == 204);
    CHECK(ogs_sbi_nf_service_find_by_name(a, OpenAPI_service_name_nmbsmf_mbssession));
    CHECK(!ogs_sbi_nf_service_find_by_name(a, OpenAPI_service_name_nmbsmf_tmgi));
    CHECK(notify("NF_PROFILE_CHANGED", OF("\"nfType\":\"MB_SMF\"") REMOVED, "REGISTERED", SESSION) == 204);
    CHECK(!ogs_sbi_nf_instance_find((char *)ID_A));
    CHECK(notify("NF_PROFILE_CHANGED", OF("\"nfType\":\"MB_SMF\"") REMOVED, "REGISTERED", SESSION) == 204);
    CHECK(!ogs_sbi_nf_instance_find((char *)ID_A));
    forget_all();
}

int main(void)
{
    static char file[] = "/tmp/open5gs-test-XXXXXX";
    const char *argv[] = { "sbi-discovery", "-c", file, NULL };
    FILE *fp = fdopen(mkstemp(file), "w");

    ogs_assert(fp);
    fprintf(fp, "logger:\n  level: fatal\nnef:\n  sbi:\n    server:\n      - address: 127.0.0.1\n        port: 7871\n"
            "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
            "    nf_instance:\n      priority: 12\n      capacity: 65535\n      locality: north\n");
    fclose(fp);
    ogs_assert(ogs_app_initialize(NULL, NULL, argv) == OGS_OK);
    unlink(file);
    ogs_assert(ogs_app_parse_local_conf("nef") == OGS_OK);
    ogs_sbi_context_init(OpenAPI_nf_type_NEF);
    ogs_assert(ogs_sbi_context_parse_config("nef", "nrf", "scp") == OGS_OK);

    test_rule();
    test_nf_instances();
    test_smf_info();
    test_service_instances();
    test_addresses();
    test_registered_profile();
    test_query_parameters();
    test_parameters_of_a_discovery();
    test_required_features();
    test_amf_set();
    test_backup_amf();
    test_preferences();
    test_restart();
    test_undiscoverable();
    test_notifications_of_two_services();

    ogs_sbi_context_final();
    ogs_app_terminate();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
