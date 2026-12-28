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
    CHECK(service->is_priority && service->priority == 12 && service->is_capacity && service->capacity == 65535);
    ogs_nnrf_nfm_free_nf_profile(profile);
}

int main(void)
{
    static char file[] = "/tmp/open5gs-test-XXXXXX";
    const char *argv[] = { "sbi-discovery", "-c", file, NULL };
    FILE *fp = fdopen(mkstemp(file), "w");

    ogs_assert(fp);
    fprintf(fp, "logger:\n  level: fatal\nnef:\n  sbi:\n    server:\n      - address: 127.0.0.1\n        port: 7871\n"
            "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
            "    nf_instance:\n      priority: 12\n      capacity: 65535\n");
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

    ogs_sbi_context_final();
    ogs_app_terminate();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
