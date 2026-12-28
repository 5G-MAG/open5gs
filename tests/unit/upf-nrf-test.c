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

/* The registration of the UPF and of its MB-UPF in the NRF: TS 29.510 V19.8.0 clause 6.1.6.2.94, and TS 23.502 V19.10.0
 * clause 4.17.6.2, step 5 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-gtp.h"
#include "ogs-pfcp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "event.h"
#include "nrf-path.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define UPF_CONFIG \
    "logger:\n  level: fatal\n" \
    "global:\n  max:\n    ue: 64\n" \
    "upf:\n" \
    "  pfcp:\n    server:\n      - address: 127.0.0.7\n" \
    "  gtpu:\n    server:\n      - address: 127.0.0.7\n" \
    "  session:\n    - subnet: 10.45.0.0/16\n      gateway: 10.45.0.1\n"
#define NRF_CONFIG "  sbi:\n    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
#define INFO_CONFIG \
    "  mbUpfInfo:\n" \
    "    s_nssai:\n      - sst: 1\n        dnn: internet\n" \
    "      - sst: 2\n        sd: \"00000a\"\n        dnn:\n          - mbs\n          - tv\n" \
    "    taiList:\n      - plmn_id:\n          mcc: 001\n          mnc: 01\n        tac: \"000001\"\n" \
    "    mbSmfServingArea: north\n" \
    "    priority: 3\n"

/* === The NRF === */

typedef struct sent_request_s {
    char method[8];
    char *uri, *body;
    ogs_sbi_client_cb_f cb;
    void *data;
} sent_request_t;

static sent_request_t sent[32];
static int num_of_sent;

bool ogs_sbi_client_send_request(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    sent_request_t *s = &sent[num_of_sent++];

    ogs_assert(num_of_sent < (int)OGS_ARRAY_SIZE(sent));
    memset(s, 0, sizeof(*s));
    ogs_cpystrn(s->method, request->h.method, sizeof(s->method));
    if (!request->h.uri)
        request->h.uri = ogs_sbi_client_uri(client, &request->h);
    s->uri = ogs_strdup(request->h.uri);
    s->body = ogs_strdup(request->http.content ? request->http.content : "");
    s->cb = client_cb;
    s->data = data;
    return true;
}

static void forget_sent(void)
{
    while (num_of_sent) {
        num_of_sent--;
        ogs_free(sent[num_of_sent].uri);
        ogs_free(sent[num_of_sent].body);
    }
}

static void handle_events(void)
{
    ogs_event_t *e = NULL;

    while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK) {
        CHECK(e->id < UPF_EVT_BASE);
        upf_nrf_handle_event(e);
        ogs_event_free(e);
    }
}

static void answer_sent(sent_request_t *s, int status, bool with_profile)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    ogs_assert(response);
    response->status = status;
    response->h.method = ogs_strdup(s->method);
    response->h.uri = ogs_strdup(s->uri);
    if (with_profile) {
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
        response->http.content = ogs_strdup(s->body);
        response->http.content_length = strlen(s->body);
    }
    ogs_assert(s->cb(OGS_OK, response, s->data) == OGS_OK);
    handle_events();
}

static void timer_expires(int timer_id)
{
    ogs_event_t e;

    memset(&e, 0, sizeof(e));
    e.id = OGS_EVENT_SBI_TIMER;
    e.timer_id = timer_id;
    e.sbi.data = ogs_sbi_self()->nrf_instance;
    upf_nrf_handle_event(&e);
}

static cJSON *item(cJSON *json, const char *path)
{
    char copy[128], *save = NULL, *key = NULL;

    ogs_cpystrn(copy, path, sizeof(copy));
    for (key = strtok_r(copy, ".", &save); key && json; key = strtok_r(NULL, ".", &save))
        json = cJSON_IsArray(json) ? cJSON_GetArrayItem(json, atoi(key)) : cJSON_GetObjectItemCaseSensitive(json, key);
    return json;
}

static bool str_is(cJSON *json, const char *path, const char *value)
{
    cJSON *found = item(json, path);

    return cJSON_IsString(found) && !strcmp(found->valuestring, value);
}

static bool num_is(cJSON *json, const char *path, int value)
{
    cJSON *found = item(json, path);

    return cJSON_IsNumber(found) && found->valueint == value;
}

/* === The UPF === */

static ogs_sockaddr_t *pfcp_address;

/* Another configuration, in place of the one that the UPF started with */
static int start(const char *config)
{
    static yaml_document_t document[16];
    static int num;
    yaml_parser_t parser;

    ogs_assert(num < (int)OGS_ARRAY_SIZE(document));
    ogs_assert(yaml_parser_initialize(&parser));
    yaml_parser_set_input_string(&parser, (const unsigned char *)config, strlen(config));
    ogs_assert(yaml_parser_load(&parser, &document[num]));
    yaml_parser_delete(&parser);
    ogs_app()->document = &document[num++];
    return upf_nrf_init();
}

static int setup(void)
{
    char path[] = "/tmp/upf-nrf-test-XXXXXX";
    const char *argv[] = { "upf-nrf", "-c", path, NULL };
    int fd = mkstemp(path), rv;

    if (fd < 0 || write(fd, UPF_CONFIG, strlen(UPF_CONFIG)) != (ssize_t)strlen(UPF_CONFIG))
        return OGS_ERROR;
    close(fd);
    rv = ogs_app_initialize(NULL, path, argv);
    unlink(path);
    if (rv != OGS_OK || ogs_app_parse_local_conf("upf") != OGS_OK)
        return OGS_ERROR;
    ogs_gtp_context_init(OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    upf_context_init();
    /* as when its socket is open */
    ogs_assert(OGS_OK == ogs_addaddrinfo(&pfcp_address, AF_INET, "127.0.0.7", 8805, 0));
    ogs_pfcp_self()->pfcp_addr = pfcp_address;
    return OGS_OK;
}

static void end(void)
{
    upf_nrf_final();
    forget_sent();
}

static void test_no_registration(void)
{
    CHECK(start(UPF_CONFIG) == OGS_OK);
    upf_nrf_open();
    upf_nrf_deregister();
    CHECK(num_of_sent == 0);
    end();
}

static void test_registration(void)
{
    char upf_id[64], mb_upf_id[64];
    cJSON *json = NULL;

    CHECK(start(UPF_CONFIG NRF_CONFIG INFO_CONFIG) == OGS_OK);
    upf_nrf_open();

    CHECK(num_of_sent == 1 && !strcmp(sent[0].method, "PUT") && strstr(sent[0].uri, "/nnrf-nfm/v1/nf-instances/"));
    json = cJSON_Parse(sent[0].body);
    CHECK(str_is(json, "nfType", "UPF") && str_is(json, "ipv4Addresses.0", "127.0.0.7"));
    CHECK(str_is(json, "collocatedNfInstances.0.nfType", "MB_UPF") && !item(json, "mbUpfInfoList"));
    ogs_assert(item(json, "nfInstanceId") && item(json, "collocatedNfInstances.0.nfInstanceId"));
    ogs_cpystrn(upf_id, item(json, "nfInstanceId")->valuestring, sizeof(upf_id));
    ogs_cpystrn(mb_upf_id, item(json, "collocatedNfInstances.0.nfInstanceId")->valuestring, sizeof(mb_upf_id));
    cJSON_Delete(json);

    /* the NRF does not answer, and then it does */
    timer_expires(OGS_TIMER_NF_INSTANCE_REGISTRATION_INTERVAL);
    CHECK(num_of_sent == 2 && strstr(sent[1].uri, upf_id));
    answer_sent(&sent[1], OGS_SBI_HTTP_STATUS_CREATED, true);
    CHECK(num_of_sent == 3 && !strcmp(sent[2].method, "PUT") && strstr(sent[2].uri, mb_upf_id));
    json = cJSON_Parse(sent[2].body);
    CHECK(str_is(json, "nfType", "MB_UPF") && str_is(json, "ipv4Addresses.0", "127.0.0.7"));
    CHECK(str_is(json, "nfStatus", "REGISTERED") && str_is(json, "collocatedNfInstances.0.nfInstanceId", upf_id));
#define INFO "mbUpfInfoList.1."
    CHECK(num_is(json, INFO "sNssaiMbUpfInfoList.0.sNssai.sst", 1) && !item(json, INFO "sNssaiMbUpfInfoList.0.sNssai.sd"));
    CHECK(str_is(json, INFO "sNssaiMbUpfInfoList.0.dnnUpfInfoList.0.dnn", "internet"));
    CHECK(str_is(json, INFO "sNssaiMbUpfInfoList.1.sNssai.sd", "00000a"));
    CHECK(str_is(json, INFO "sNssaiMbUpfInfoList.1.dnnUpfInfoList.1.dnn", "tv"));
    CHECK(str_is(json, INFO "taiList.0.tac", "000001") && str_is(json, INFO "taiList.0.plmnId.mnc", "01"));
    CHECK(str_is(json, INFO "mbSmfServingArea.0", "north") && num_is(json, INFO "priority", 3));
    CHECK(item(json, INFO "supportedPfcpFeatures") && strlen(item(json, INFO "supportedPfcpFeatures")->valuestring) ==
            2 * (size_t)ogs_pfcp_self()->up_function_features_len);
    cJSON_Delete(json);
    answer_sent(&sent[2], OGS_SBI_HTTP_STATUS_CREATED, true);
    CHECK(num_of_sent == 3);

    timer_expires(OGS_TIMER_NF_INSTANCE_HEARTBEAT_INTERVAL);
    CHECK(num_of_sent == 5 && !strcmp(sent[3].method, "PATCH") && strstr(sent[3].uri, upf_id));
    CHECK(num_of_sent == 5 && !strcmp(sent[4].method, "PATCH") && strstr(sent[4].uri, mb_upf_id));
    answer_sent(&sent[3], OGS_SBI_HTTP_STATUS_NO_CONTENT, false);
    /* the NRF has lost it */
    answer_sent(&sent[4], OGS_SBI_HTTP_STATUS_NOT_FOUND, false);
    CHECK(num_of_sent == 6 && !strcmp(sent[5].method, "PUT") && strstr(sent[5].uri, mb_upf_id));
    answer_sent(&sent[5], OGS_SBI_HTTP_STATUS_CREATED, true);

    upf_nrf_deregister();
    CHECK(num_of_sent == 8 && !strcmp(sent[6].method, "DELETE") && !strcmp(sent[7].method, "DELETE"));
    /* answered when the state machine has ended */
    if (num_of_sent == 8)
        answer_sent(&sent[7], OGS_SBI_HTTP_STATUS_NO_CONTENT, false);
    CHECK(num_of_sent == 8);
    end();
}

static void test_upf_alone(void)
{
    CHECK(start(UPF_CONFIG NRF_CONFIG) == OGS_OK);
    upf_nrf_open();
    CHECK(num_of_sent == 1 && !strstr(sent[0].body, "MB_UPF"));
    answer_sent(&sent[0], OGS_SBI_HTTP_STATUS_CREATED, true);
    CHECK(num_of_sent == 1);
    end();
}

static void test_configuration(void)
{
    static const char *wrong[] = {
        UPF_CONFIG INFO_CONFIG,
        UPF_CONFIG NRF_CONFIG "  mbUpfInfo:\n    priority: 1\n",
        UPF_CONFIG NRF_CONFIG "  mbUpfInfo:\n    s_nssai:\n      - sst: 1\n",
        UPF_CONFIG NRF_CONFIG "  mbUpfInfo:\n    s_nssai:\n      - sst: 256\n        dnn: internet\n",
        UPF_CONFIG NRF_CONFIG "  mbUpfInfo:\n    s_nssai:\n      - sst: 1\n        sd: 1\n        dnn: internet\n",
        UPF_CONFIG NRF_CONFIG INFO_CONFIG "    capacity: 1\n",
        UPF_CONFIG NRF_CONFIG "  mbUpfInfo:\n    priority: 65536\n    s_nssai:\n      - sst: 1\n        dnn: internet\n",
        UPF_CONFIG NRF_CONFIG "  mbUpfInfo:\n    taiList:\n      - tac: \"000001\"\n    s_nssai:\n      - sst: 1\n"
            "        dnn: internet\n",
        UPF_CONFIG NRF_CONFIG "  mbUpfInfo:\n    taiList:\n      - plmn_id:\n          mcc: 1\n          mnc: 01\n        tac: \"000001\"\n"
            "    s_nssai:\n      - sst: 1\n"
            "        dnn: internet\n",
    };
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(wrong); i++) {
        CHECK(start(wrong[i]) != OGS_OK);
        end();
    }
}

int main(void)
{
    if (setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the UPF\n");
        return 2;
    }

    test_no_registration();
    test_registration();
    test_upf_alone();
    test_configuration();

    printf("upf-nrf: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
