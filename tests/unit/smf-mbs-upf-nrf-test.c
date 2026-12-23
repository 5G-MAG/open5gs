/*
 * Unit test of the discovery of the MB-UPFs at the NRF by the MB-SMF: the request, the settings, and the PFCP peers the
 * MB_UPF profiles of the answer make.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-upf-nrf`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "sbi-path.h"
#include "mbs-upf-nrf.h"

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
    char dir[] = "/tmp/smf-mbs-upf-nrf-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "smf-mbs-upf-nrf", "-c", path, NULL };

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

/* a MB_UPF profile, as the NRF returns it: the address and one MbUpfInfo for each of the DNN lists */
static char *profile(const char *id, const char *type, const char *ipv4, const char *dnn_lists)
{
    return ogs_msprintf("{\"nfInstanceId\":\"%s\",\"nfType\":\"%s\",\"nfStatus\":\"REGISTERED\",\"ipv4Addresses\":[\"%s\"]%s}",
            id, type, ipv4, dnn_lists);
}

static OpenAPI_search_result_t *search_result(const char *profiles)
{
    char *text = ogs_msprintf("{\"validityPeriod\":30,\"nfInstances\":[%s]}", profiles);
    cJSON *json = cJSON_Parse(text);
    OpenAPI_search_result_t *result = json ? OpenAPI_search_result_parseFromJSON(json) : NULL;

    if (json)
        cJSON_Delete(json);
    ogs_free(text);
    return result;
}

#define MB_UPF_INFO(__key, __dnns) \
    "\"" __key "\":{\"sNssaiMbUpfInfoList\":[{\"sNssai\":{\"sst\":1},\"dnnUpfInfoList\":[" __dnns "]}]}"

static int number_of_peers(void)
{
    ogs_pfcp_node_t *node;
    int n = 0;

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node)
        n++;
    return n;
}

static ogs_pfcp_node_t *peer_at(const char *ip)
{
    ogs_pfcp_node_t *node;
    char buf[OGS_ADDRSTRLEN];

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node) {
        if (node->addr_list && strcmp(OGS_ADDR(node->addr_list, buf), ip) == 0)
            return node;
    }
    return NULL;
}

/*
 * The MB-SMF asks the NRF for the MB_UPF instances, as the requester MB_SMF.
 *
 * TS 23.247 V19.3.0 clause 7.1.3: “The MB-UPF selection functionality in the MB-SMF may optionally utilize the NRF to discover MB-UPF instance(s) which is similar with UPF selection with NRF defined in the TS 23.501 [5] clause 6.3.3.2.”
 */
static void test_b1db9256c0f6_the_mb_smf_asks_the_nrf_for_the_mb_upfs(void)
{
    ogs_sbi_request_t *request = smf_mbs_upf_nrf_build_request();

    CHECK(request != NULL);
    if (!request)
        return;

    CHECK(request->h.method != NULL && strcmp(request->h.method, OGS_SBI_HTTP_METHOD_GET) == 0);
    CHECK(request->h.service.name != NULL && strcmp(request->h.service.name, "nnrf-disc") == 0);
    CHECK(request->h.api.version != NULL && strcmp(request->h.api.version, OGS_SBI_API_V1) == 0);
    CHECK(request->h.resource.component[0] != NULL && strcmp(request->h.resource.component[0], OGS_SBI_RESOURCE_NAME_NF_INSTANCES) == 0);
    CHECK(ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_TARGET_NF_TYPE) != NULL &&
            strcmp(ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_TARGET_NF_TYPE), "MB_UPF") == 0);
    CHECK(ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_REQUESTER_NF_TYPE) != NULL &&
            strcmp(ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_REQUESTER_NF_TYPE), "MB_SMF") == 0);

    ogs_sbi_request_free(request);
}

/*
 * The discovery is a setting of the MB-SMF, off unless enabled, with its period.
 *
 * TS 23.247 V19.3.0 clause 7.1.3: “The MB-UPF selection functionality in the MB-SMF may optionally utilize the NRF to discover MB-UPF instance(s) which is similar with UPF selection with NRF defined in the TS 23.501 [5] clause 6.3.3.2.”
 */
static void test_b1db9256c0f6_the_discovery_is_a_setting_that_is_off_by_default(void)
{
    CHECK(smf_mbs_upf_nrf_is_enabled() == false);

    CHECK(smf_mbs_upf_nrf_configure("true", NULL) == false);
    CHECK(smf_mbs_upf_nrf_configure("true", "") == false);
    CHECK(smf_mbs_upf_nrf_configure("true", "0") == false);
    CHECK(smf_mbs_upf_nrf_configure("true", "-5") == false);
    CHECK(smf_mbs_upf_nrf_configure("true", "30s") == false);
    CHECK(smf_mbs_upf_nrf_configure("yes", "30") == false);
    CHECK(smf_mbs_upf_nrf_configure(NULL, "30") == false);
    CHECK(smf_mbs_upf_nrf_is_enabled() == false);

    CHECK(smf_mbs_upf_nrf_configure("true", "30") == true);
    CHECK(smf_mbs_upf_nrf_is_enabled() == true);
    CHECK(smf_mbs_upf_nrf_configure("false", NULL) == true);
    CHECK(smf_mbs_upf_nrf_is_enabled() == false);
}

/*
 * An MB-UPF the NRF returns that is no PFCP peer yet becomes one, to the PFCP port of its address, with the DNNs of its
 * MbUpfInfoList (each once); an MB-UPF at the address of a peer (one of the configuration, or one added before) adds none,
 * and a profile of another NF type none.
 *
 * TS 23.247 V19.3.0 clause 7.1.3: “The MB-UPF selection functionality in the MB-SMF may optionally utilize the NRF to discover MB-UPF instance(s) which is similar with UPF selection with NRF defined in the TS 23.501 [5] clause 6.3.3.2.”
 */
static void test_b1db9256c0f6_a_discovered_mb_upf_becomes_a_pfcp_peer(void)
{
    char *new_upf = profile("11111111-0000-4000-8000-000000000001", "MB_UPF", "127.0.0.17",
            ",\"mbUpfInfoList\":{" MB_UPF_INFO("1", "{\"dnn\":\"internet\"},{\"dnn\":\"mbs\"}") ","
            MB_UPF_INFO("2", "{\"dnn\":\"internet\"},{\"dnn\":\"iptv\"}") "}");
    char *configured = profile("11111111-0000-4000-8000-000000000002", "MB_UPF", "127.0.0.7", "");
    char *plain_upf = profile("11111111-0000-4000-8000-000000000003", "UPF", "127.0.0.18", "");
    char *no_info = profile("11111111-0000-4000-8000-000000000004", "MB_UPF", "127.0.0.19", "");
    char *list = ogs_msprintf("%s,%s,%s,%s", new_upf, configured, plain_upf, no_info);
    OpenAPI_search_result_t *result = search_result(list);
    ogs_pfcp_node_t *node;
    char buf[OGS_ADDRSTRLEN];

    CHECK(result != NULL);
    CHECK(number_of_peers() == 1);          /* smf.pfcp.client.upf */
    if (result) {
        CHECK(smf_mbs_upf_nrf_add_peers(result, false) == 2);   /* 127.0.0.17 and 127.0.0.19 */
        CHECK(number_of_peers() == 3);

        node = peer_at("127.0.0.17");
        CHECK(node != NULL);
        if (node) {
            CHECK(node->addr_list != NULL && OGS_PORT(node->addr_list) == OGS_PFCP_UDP_PORT);
            CHECK(node->num_of_dnn == 3);
            CHECK(node->num_of_dnn == 3 && strcmp(node->dnn[0], "internet") == 0);
            CHECK(node->num_of_dnn == 3 && strcmp(node->dnn[1], "mbs") == 0);
            CHECK(node->num_of_dnn == 3 && strcmp(node->dnn[2], "iptv") == 0);
        }

        node = peer_at("127.0.0.19");
        CHECK(node != NULL && node->num_of_dnn == 0);

        CHECK(peer_at("127.0.0.18") == NULL);   /* a UPF */
        node = peer_at("127.0.0.7");            /* the one of the configuration stays as it was */
        CHECK(node != NULL && node->num_of_dnn == 0);
        CHECK(node != NULL && node->addr_list != NULL && strcmp(OGS_ADDR(node->addr_list, buf), "127.0.0.7") == 0);

        /* the same answer again adds none */
        CHECK(smf_mbs_upf_nrf_add_peers(result, false) == 0);
        CHECK(number_of_peers() == 3);

        OpenAPI_search_result_free(result);
    }

    ogs_free(new_upf);
    ogs_free(configured);
    ogs_free(plain_upf);
    ogs_free(no_info);
    ogs_free(list);
}

/* An answer that is no success, or that holds no MB-UPF, adds none. */
static void test_b1db9256c0f6_an_answer_without_an_mb_upf_adds_no_peer(void)
{
    ogs_sbi_message_t message;
    OpenAPI_search_result_t *result;
    int peers = number_of_peers();

    memset(&message, 0, sizeof(message));
    message.res_status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
    smf_mbs_upf_nrf_handle_discover(&message);
    CHECK(number_of_peers() == peers);

    message.res_status = OGS_SBI_HTTP_STATUS_OK;
    smf_mbs_upf_nrf_handle_discover(&message);      /* no SearchResult */
    CHECK(number_of_peers() == peers);

    result = search_result("");
    CHECK(result != NULL);
    if (result) {
        CHECK(smf_mbs_upf_nrf_add_peers(result, false) == 0);
        OpenAPI_search_result_free(result);
    }
    CHECK(number_of_peers() == peers);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_b1db9256c0f6_the_mb_smf_asks_the_nrf_for_the_mb_upfs();
    test_b1db9256c0f6_the_discovery_is_a_setting_that_is_off_by_default();
    test_b1db9256c0f6_a_discovered_mb_upf_becomes_a_pfcp_peer();
    test_b1db9256c0f6_an_answer_without_an_mb_upf_adds_no_peer();

    smf_mbs_upf_nrf_close();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
