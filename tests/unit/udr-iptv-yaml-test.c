/*
 * Unit test of the provisioning of the IPTV configurations in udr.yaml (the section udr.iptvConfigData, src/udr/iptv-yaml.c):
 * the UDR holds each entry as the PUT of an Individual IPTV Configuration would (src/udr/iptv-config.c) and answers the query of
 * the IPTV Configurations (TS 29.519 clause 6.2.11) with them.
 *
 * Case of board 84 (card 468): 0d802e197325 (the UDR holds the IPTV configuration data). The operation of the store is tested
 * in udr-iptv-config; this test is about what udr.yaml gives it.
 *
 * Self-contained (its own main). The one argument is the configuration of the case: none for the good one, and the name of an
 * entry that the UDR has to refuse; `meson test udr-iptv-yaml` runs the good one and each refusal.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "iptv-config.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define PREFIX "logger:\n  level: error\nudr:\n  iptvConfigData:\n"

static const char *good_config = PREFIX
    "    - configurationId: iptv-a\n"
    "      supi: imsi-001010000000001\n"
    "      afAppId: app-a\n"
    "      dnn: iptv\n"
    "      snssai:\n"
    "        sst: 1\n"
    "        sd: 000001\n"
    "      multiAccCtrls:\n"
    "        ch1:\n"
    "          multicastV4Addr: 232.1.1.1\n"
    "          srcIpv4Addr: 10.0.0.1\n"
    "          accStatus: FULLY_ALLOWED\n"
    "        ch2:\n"
    "          multicastV6Addr: ff3e::8000:1\n"
    "          accStatus: NO_ALLOWED\n"
    "    - configurationId: iptv-b\n"
    "      interGroupId: group-1\n"
    "      afAppId: app-b\n"
    "      multiAccCtrls:\n"
    "        ch3:\n"
    "          multicastV4Addr: 232.2.2.2\n"
    "          accStatus: PREVIEW_ALLOWED\n"
    "    - configurationId: iptv-c\n"
    "      supi: imsi-001010000000002\n"
    "      afAppId: app-c\n"
    "      dnn: other\n"
    "      multiAccCtrls:\n"
    "        ch4:\n"
    "          multicastV4Addr: 232.3.3.3\n"
    "          accStatus: FULLY_ALLOWED\n";

static const struct {
    const char *name;
    const char *config;
} refused[] = {
    { "no-id", PREFIX
        "    - supi: imsi-001010000000001\n"
        "      afAppId: app-a\n"
        "      multiAccCtrls:\n"
        "        ch1:\n"
        "          multicastV4Addr: 232.1.1.1\n"
        "          accStatus: FULLY_ALLOWED\n" },
    { "supi-and-group", PREFIX
        "    - configurationId: iptv-a\n"
        "      supi: imsi-001010000000001\n"
        "      interGroupId: group-1\n"
        "      afAppId: app-a\n"
        "      multiAccCtrls:\n"
        "        ch1:\n"
        "          multicastV4Addr: 232.1.1.1\n"
        "          accStatus: FULLY_ALLOWED\n" },
    { "no-channel", PREFIX
        "    - configurationId: iptv-a\n"
        "      supi: imsi-001010000000001\n"
        "      afAppId: app-a\n" },
    { "same-id-twice", PREFIX
        "    - configurationId: iptv-a\n"
        "      supi: imsi-001010000000001\n"
        "      afAppId: app-a\n"
        "      multiAccCtrls:\n"
        "        ch1:\n"
        "          multicastV4Addr: 232.1.1.1\n"
        "          accStatus: FULLY_ALLOWED\n"
        "    - configurationId: iptv-a\n"
        "      supi: imsi-001010000000002\n"
        "      afAppId: app-b\n"
        "      multiAccCtrls:\n"
        "        ch2:\n"
        "          multicastV4Addr: 232.2.2.2\n"
        "          accStatus: FULLY_ALLOWED\n" },
    { "id-with-capitals", PREFIX
        "    - configurationId: IPTV_A\n"
        "      supi: imsi-001010000000001\n"
        "      afAppId: app-a\n"
        "      multiAccCtrls:\n"
        "        ch1:\n"
        "          multicastV4Addr: 232.1.1.1\n"
        "          accStatus: FULLY_ALLOWED\n" },
    { "unknown-access-status", PREFIX
        "    - configurationId: iptv-a\n"
        "      supi: imsi-001010000000001\n"
        "      afAppId: app-a\n"
        "      multiAccCtrls:\n"
        "        ch1:\n"
        "          multicastV4Addr: 232.1.1.1\n"
        "          accStatus: SOMETIMES\n" },
};

static int run(const char *config, bool expect_accepted, const char *name)
{
    char dir[] = "/tmp/udr-iptv-yaml-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "udr-iptv-yaml", "-c", path, NULL };
    int rv;

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/udr.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs(config, fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    udr_context_init();
    rv = udr_context_parse_config();
    if (!expect_accepted) {
        /* the UDR does not start with an IPTV configuration that it cannot hold */
        CHECK(rv != OGS_OK);
        udr_context_final();
        printf("udr-iptv-yaml %s: %d checks, %d failed\n", name, checks, failures);
        return failures ? 1 : 0;
    }
    if (rv != OGS_OK) {
        fprintf(stderr, "FAIL: the udr.iptvConfigData section is not accepted\n");
        return 2;
    }
    return -1;
}

static int answer_count(const udr_iptv_query_t *query, char *apps, size_t size)
{
    udr_iptv_answer_t answer;
    OpenAPI_lnode_t *node;
    int count = 0;

    memset(&answer, 0, sizeof(answer));
    udr_iptv_config_query(query, &answer);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    apps[0] = 0;
    OpenAPI_list_for_each(answer.list, node) {
        OpenAPI_iptv_config_data_t *data = node->data;

        count++;
        if (data && data->af_app_id)
            snprintf(apps + strlen(apps), size - strlen(apps), "%s%s", apps[0] ? "," : "", data->af_app_id);
    }
    udr_iptv_answer_clear(&answer);
    return count;
}

#define RES_URI_BASE "http://udr.example/nudr-dr/v1/application-data/iptvConfigData"

/*
 * TS 29.519 V19.9.0 clause 6.2.11.3.1: “The UDR shall return only Individual IPTV Configuration resource(s) that match one of the
 * provided DNN(s).”
 *
 * The configurations of udr.yaml are the resources that the query finds: by DNN, by SUPI, by Internal Group Identifier and by
 * the identifier of the configuration, each with its multicast access control entries as the section gave them.
 */
static void test_0d802e197325_the_configurations_of_the_udr_yaml_answer_the_query(void)
{
    udr_iptv_query_t query;
    udr_iptv_answer_t answer;
    char apps[128];
    OpenAPI_iptv_config_data_t *data;

    memset(&query, 0, sizeof(query));
    query.res_uri_base = RES_URI_BASE;
    query.dnns = "iptv";
    CHECK(answer_count(&query, apps, sizeof(apps)) == 1 && !strcmp(apps, "app-a"));

    query.dnns = NULL;
    query.supis = "imsi-001010000000001,imsi-001010000000002";
    CHECK(answer_count(&query, apps, sizeof(apps)) == 2);
    query.supis = NULL;
    query.inter_group_ids = "group-1";
    CHECK(answer_count(&query, apps, sizeof(apps)) == 1 && !strcmp(apps, "app-b"));
    query.inter_group_ids = NULL;
    query.config_ids = "iptv-c";
    CHECK(answer_count(&query, apps, sizeof(apps)) == 1 && !strcmp(apps, "app-c"));
    query.config_ids = "iptv-none";
    CHECK(answer_count(&query, apps, sizeof(apps)) == 0);

    /* the channels of the first configuration as the section gave them */
    memset(&query, 0, sizeof(query));
    query.res_uri_base = RES_URI_BASE;
    query.config_ids = "iptv-a";
    memset(&answer, 0, sizeof(answer));
    udr_iptv_config_query(&query, &answer);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    data = answer.list && answer.list->first ? answer.list->first->data : NULL;
    CHECK(data != NULL);
    if (data) {
        OpenAPI_lnode_t *node;
        bool ch1 = false, ch2 = false;

        CHECK(data->supi && !strcmp(data->supi, "imsi-001010000000001"));
        CHECK(data->dnn && !strcmp(data->dnn, "iptv"));
        CHECK(data->snssai && data->snssai->sst == 1 && data->snssai->sd && !strcmp(data->snssai->sd, "000001"));
        OpenAPI_list_for_each(data->multi_acc_ctrls, node) {
            OpenAPI_map_t *map = node->data;
            OpenAPI_multicast_access_control_t *control = map ? map->value : NULL;

            if (!control)
                continue;
            if (!strcmp(map->key, "ch1")) {
                ch1 = control->multicast_v4_addr && !strcmp(control->multicast_v4_addr, "232.1.1.1") &&
                    control->src_ipv4_addr && !strcmp(control->src_ipv4_addr, "10.0.0.1") &&
                    control->acc_status == OpenAPI_access_right_status_FULLY_ALLOWED;
            } else if (!strcmp(map->key, "ch2")) {
                ch2 = control->multicast_v6_addr && !strcmp(control->multicast_v6_addr, "ff3e::8000:1") &&
                    control->acc_status == OpenAPI_access_right_status_NO_ALLOWED;
            }
        }
        CHECK(ch1);
        CHECK(ch2);
    }
    udr_iptv_answer_clear(&answer);
}

int main(int argc, char **argv)
{
    int rv, i;

    if (argc > 1) {
        for (i = 0; i < (int)(sizeof(refused) / sizeof(refused[0])); i++)
            if (!strcmp(argv[1], refused[i].name))
                return run(refused[i].config, false, argv[1]);
        fprintf(stderr, "FAIL: no such case [%s]\n", argv[1]);
        return 2;
    }

    rv = run(good_config, true, "good");
    if (rv >= 0)
        return rv;
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);

    test_0d802e197325_the_configurations_of_the_udr_yaml_answer_the_query();

    ogs_sbi_message_final();
    udr_context_final();
    printf("udr-iptv-yaml: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
