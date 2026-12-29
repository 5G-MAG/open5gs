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

/* The requests that an NF does not take, as its configuration says */

#include "ogs-app.h"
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

#define OTHER "http://127.0.0.24:7777"
#define OTHER_ID "5b1e3c7a-0a4f-41ef-8a5e-2f7f3f4f5a10"
#define BINDINGS "/nbsf-management/v1/pcf-mbs-bindings"
#define NORTHBOUND "/3gpp-mbs-session/v1/af/mbs-sessions"

/* === Configuration === */

static int configure(const char *text)
{
    yaml_parser_t parser;
    yaml_document_t document;
    ogs_yaml_iter_t iter;
    int rv;

    ogs_sbi_availability_final();
    ogs_assert(yaml_parser_initialize(&parser));
    yaml_parser_set_input_string(&parser, (const unsigned char *)text, strlen(text));
    ogs_assert(yaml_parser_load(&parser, &document));
    ogs_yaml_iter_init(&iter, &document);
    ogs_assert(ogs_yaml_iter_next(&iter));
    rv = ogs_sbi_availability_parse_config(&iter);
    yaml_document_delete(&document);
    yaml_parser_delete(&parser);
    return rv;
}

static void test_config(void)
{
    static const char *const wrong[] = {
        "{ out_of_service: nbsf }", "{ out_of_service: {a: b} }", "{ requests_per_second: 0 }", "{ requests_per_second: 5x }",
        "{ pending_requests: 0 }", "{ pending_requests: 10001 }", "{ limited_services: [nbsf-management] }",
        "{ pending_requests: 1, limited_services: true }", "{ pending_requests: 1, limited_services: [nbsf] }",
        "{ retry_after: 3601 }", "{ redirect: { permanent: true } }", "{ redirect: { uri: a } }", "{ other: 1 }",
        "{ redirect: { uri: \"" OTHER "\", nf_instance_id: a } }", "{ redirect: { uri: \"" OTHER "\", other: a } }",
    };
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(wrong); i++) {
        char *text = ogs_msprintf("availability: %s", wrong[i]);

        if (configure(text) == OGS_OK)
            fprintf(stderr, "%s\n", text);
        CHECK(configure(text) != OGS_OK);
        ogs_free(text);
    }
    CHECK(configure("availability: { out_of_service: false }") == OGS_OK);
}

/* === Requests === */

static struct {
    int num;
    int status;
    char cause[64], target_scp[64];
    char location[256], target[64], retry_after[16], server[64];
} answer;

static bool fake_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    cJSON *body = response->http.content ? cJSON_Parse(response->http.content) : NULL;
    const struct {
        char *value;
        size_t size;
        const char *text;
    } item[] = {
#define ITEM(name, text) { answer.name, sizeof(answer.name), text }
        ITEM(cause, ogs_sbi_json_get_string(body, "cause")), ITEM(target_scp, ogs_sbi_json_get_string(body, "targetScp")),
        ITEM(location, ogs_sbi_header_find(response->http.headers, OGS_SBI_LOCATION)),
        ITEM(target, ogs_sbi_header_find(response->http.headers, OGS_SBI_CUSTOM_TARGET_NF_ID)),
        ITEM(retry_after, ogs_sbi_header_find(response->http.headers, OGS_SBI_RETRY_AFTER)),
        ITEM(server, ogs_sbi_header_find(response->http.headers, OGS_SBI_SERVER)),
    };
    int i;

    answer.num++;
    answer.status = response->status;
    for (i = 0; i < OGS_ARRAY_SIZE(item); i++)
        snprintf(item[i].value, item[i].size, "%s", item[i].text ? item[i].text : "");
    cJSON_Delete(body);
    ogs_sbi_response_free(response);
    return true;
}

static ogs_sbi_server_actions_t fake_actions = { .send_response = fake_send_response };
static ogs_sbi_server_t fake_server = { .scheme = OpenAPI_uri_scheme_http, .actions = &fake_actions };

static ogs_sbi_request_t *request_of(const char *method, const char *uri, const char *name, const char *value)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup(uri);
    if (name)
        ogs_sbi_header_set(request->http.headers, name, value);
    fake_server.interface = strcmp(uri, NORTHBOUND) ? NULL : (char *)OGS_SBI_INTERFACE_NAME_NORTHBOUND;
    memset(&answer, 0, sizeof(answer));
    return request;
}

/* The requests that are not answered yet, but those out of this range of streams */
static ogs_pool_id_t first_pending = 0, next_stream = 1000;

void *ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    return first_pending && id >= first_pending ? &next_stream : NULL;
}

/* The status of the answer, 0 if the NF takes the request */
static int ask(const char *method, const char *uri, const char *name, const char *value)
{
    ogs_sbi_request_t *request = request_of(method, uri, name, value);
    ogs_sbi_stream_common_t stream = { .id = ++next_stream, .server = &fake_server, .request = request };
    bool rc = ogs_sbi_availability_admit(request, (ogs_sbi_stream_t *)&stream);

    CHECK(answer.num == (rc ? 0 : 1));
    ogs_sbi_request_free(request);
    return answer.status;
}

/* TS 29.500 V19.7.1 table 5.2.7.2-1: “The request is rejected due to the unavailability of the NF” */
static void test_out_of_service(void)
{
    ogs_sbi_availability_final();
    CHECK(ask("GET", BINDINGS, NULL, NULL) == 0);

    CHECK(configure("availability: { out_of_service: true, retry_after: 7 }") == OGS_OK);
    CHECK(ask("GET", BINDINGS, NULL, NULL) == 500 && !strcmp(answer.cause, "NF_FAILOVER") && !answer.retry_after[0]);
    CHECK(ask("POST", NORTHBOUND, NULL, NULL) == 503 && !answer.cause[0] && !strcmp(answer.retry_after, "7"));
    CHECK(ask("POST", "/nnrf-nfm/v1/nf-status-notify", NULL, NULL) == 0);

    CHECK(configure("availability: { out_of_service: [npcf-mbspolicycontrol, nbsf-management] }") == OGS_OK);
    CHECK(ask("GET", BINDINGS, NULL, NULL) == 500 && !strcmp(answer.cause, "NF_SERVICE_FAILOVER"));
    CHECK(ask("POST", "/npcf-mbspolicyauthorization/v1/contexts", NULL, NULL) == 0 && ask("POST", NORTHBOUND, NULL, NULL) == 0);
}

/* TS 29.500 V19.7.1 clause 6.4.2.3: “The HTTP header field "Retry-After" may be added in the response” */
static void test_rate(void)
{
    char name[16];
    int i;

    CHECK(configure("availability: { requests_per_second: 2, retry_after: 7 }") == OGS_OK);
#define FROM(name) OGS_SBI_CUSTOM_NF_PEER_INFO, "srcinst=" name
    CHECK(ask("GET", BINDINGS, FROM("a")) == 0 && ask("GET", BINDINGS, FROM("a")) == 0);
    CHECK(ask("GET", BINDINGS, FROM("a")) == 429 && !strcmp(answer.cause, "NF_CONGESTION_RISK") && !strcmp(answer.retry_after, "7"));
    CHECK(ask("GET", BINDINGS, FROM("b")) == 0);
    CHECK(ask("DELETE", BINDINGS "/1", FROM("a")) == 0);
    CHECK(ask("POST", "/nnrf-nfm/v1/nf-status-notify", FROM("a")) == 0);
    ogs_msleep(600);
    CHECK(ask("GET", BINDINGS, FROM("a")) == 0 && ask("GET", BINDINGS, FROM("a")) == 429);

    /* Without the peer information */
    CHECK(ask("GET", BINDINGS, OGS_SBI_USER_AGENT, "NEF") == 0 && ask("GET", BINDINGS, OGS_SBI_USER_AGENT, "NEF") == 0);
    CHECK(ask("GET", BINDINGS, OGS_SBI_USER_AGENT, "NEF") == 429 && ask("GET", BINDINGS, OGS_SBI_USER_AGENT, "SMF") == 0);
    CHECK(ask("GET", BINDINGS, OGS_SBI_CUSTOM_MESSAGE_PRIORITY, "24") == 0 && ask("GET", BINDINGS, NULL, NULL) == 0);
    CHECK(ask("GET", BINDINGS, OGS_SBI_CUSTOM_MESSAGE_PRIORITY, "24") == 429 && ask("GET", BINDINGS, OGS_SBI_CUSTOM_MESSAGE_PRIORITY, "23") == 0);

    /* An AF is one consumer, whatever NF it says that it is, and its priority does not count */
    CHECK(ask("POST", NORTHBOUND, FROM("c")) == 0 && ask("POST", NORTHBOUND, FROM("d")) == 0);
    CHECK(ask("POST", NORTHBOUND, FROM("e")) == 429 && !answer.cause[0] && !strcmp(answer.retry_after, "7"));
    CHECK(ask("POST", NORTHBOUND, OGS_SBI_CUSTOM_MESSAGE_PRIORITY, "0") == 429);
    CHECK(ask("GET", BINDINGS, FROM("c")) == 0 && ask("GET", BINDINGS, FROM("c")) == 0);
    CHECK(ask("POST", NORTHBOUND, OGS_SBI_USER_AGENT, "UDM") == 0 && ask("POST", NORTHBOUND, OGS_SBI_USER_AGENT, "UDM") == 0);
    CHECK(ask("GET", BINDINGS, OGS_SBI_USER_AGENT, "UDM") == 0);

    /* Only the last consumers are kept: the first one is as new */
    CHECK(ask("GET", BINDINGS, OGS_SBI_USER_AGENT, "AUSF") == 0 && ask("GET", BINDINGS, OGS_SBI_USER_AGENT, "AUSF") == 0);
    for (i = 0; i < 300; i++) {
        snprintf(name, sizeof(name), "%d", i);
        CHECK(ask("GET", BINDINGS, OGS_SBI_USER_AGENT, name) == 0);
    }
    CHECK(ask("GET", BINDINGS, OGS_SBI_USER_AGENT, "AUSF") == 0);
}

/* TS 29.500 V19.7.1 clause 6.4.2.2: “the HTTP header field "Retry-After" may be added in the response” */
static void test_pending(void)
{
    ogs_pool_id_t first;

    CHECK(configure("availability: { pending_requests: 2, retry_after: 7 }") == OGS_OK);
    first_pending = first = next_stream + 1;
    CHECK(ask("GET", BINDINGS, NULL, NULL) == 0 && ask("POST", NORTHBOUND, NULL, NULL) == 0);
    CHECK(ask("GET", BINDINGS, NULL, NULL) == 503 && !strcmp(answer.cause, "NF_CONGESTION") && !strcmp(answer.retry_after, "7"));
    CHECK(ask("POST", NORTHBOUND, NULL, NULL) == 503 && !answer.cause[0]);
    CHECK(ask("DELETE", BINDINGS "/1", NULL, NULL) == 0 && ask("POST", "/nnrf-nfm/v1/nf-status-notify", NULL, NULL) == 0);
    CHECK(ask("GET", BINDINGS, OGS_SBI_CUSTOM_MESSAGE_PRIORITY, "23") == 0 && ask("GET", BINDINGS, OGS_SBI_CUSTOM_MESSAGE_PRIORITY, "24") == 503);

    /* The first one is answered */
    first_pending = first + 1;
    CHECK(ask("GET", BINDINGS, NULL, NULL) == 0 && ask("GET", BINDINGS, NULL, NULL) == 503);

    /* What is rejected by its rate is not pending, and what is rejected as pending is not of the rate */
    CHECK(configure("availability: { pending_requests: 2, requests_per_second: 1 }") == OGS_OK);
    first_pending = next_stream + 1;
    CHECK(ask("GET", BINDINGS, FROM("a")) == 0 && ask("GET", BINDINGS, FROM("a")) == 429 && ask("GET", BINDINGS, FROM("b")) == 0);
    CHECK(ask("GET", BINDINGS, FROM("c")) == 503 && !answer.retry_after[0]);
    first_pending = 0;
    CHECK(ask("GET", BINDINGS, FROM("c")) == 0);
}

/* The limits of some services do not touch the others */
static void test_limited_services(void)
{
    CHECK(configure("availability: { requests_per_second: 1, pending_requests: 2, limited_services: [nbsf-management, nmbsmf-tmgi] }") == OGS_OK);
    CHECK(ask("GET", BINDINGS, NULL, NULL) == 0);
    CHECK(ask("GET", BINDINGS, NULL, NULL) == 429 && !strcmp(answer.cause, "NF_SERVICE_CONGESTION_RISK"));
    first_pending = next_stream + 1;
    CHECK(ask("POST", "/nmbsmf-tmgi/v1/tmgi", FROM("a")) == 0 && ask("GET", BINDINGS, FROM("b")) == 0);
    CHECK(ask("GET", BINDINGS, FROM("c")) == 503 && !strcmp(answer.cause, "NF_SERVICE_CONGESTION"));
    CHECK(ask("POST", "/nsmf-pdusession/v1/sm-contexts", NULL, NULL) == 0 && ask("POST", NORTHBOUND, NULL, NULL) == 0);
    first_pending = 0;
}

/* === Redirection === */

/* The NF answers with this status and body */
static int respond(const char *method, const char *uri, int status, const char *body)
{
    ogs_sbi_request_t *request = request_of(method, uri, NULL, NULL);
    ogs_sbi_stream_common_t stream = { .id = 1000, .server = &fake_server, .request = request };
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    ogs_sbi_header_set(request->http.params, "mbs-session-id", "{\"a\":1}");
    response->status = status;
    if (body) {
        response->http.content = ogs_strdup(body);
        response->http.content_length = strlen(body);
    }
    CHECK(ogs_sbi_server_send_response((ogs_sbi_stream_t *)&stream, response) && answer.num == 1);
    ogs_sbi_request_free(request);
    return answer.status;
}

/*
 * TS 29.500 V19.7.1 clause 6.10.9.1: “the URI of the target NF service instance towards which the request is redirected shall be given by the Location
 * header field of the 307 Temporary Redirect or 308 Permanent Redirect response.”
 */
static void test_redirect(void)
{
    ogs_sbi_nf_instance_t self = { .id = (char *)"1cb58eca", .nf_type = OpenAPI_nf_type_BSF };
    ogs_sbi_nf_instance_t *old = ogs_sbi_self()->nf_instance;

    ogs_sbi_self()->nf_instance = &self;
    ogs_sbi_availability_final();
    CHECK(respond("GET", BINDINGS, 404, "{\"cause\":\"a\"}") == 404 && !strcmp(answer.cause, "a") && !strcmp(answer.server, "BSF-1cb58eca"));

    CHECK(configure("availability: { redirect: { uri: \"" OTHER "/\", nf_instance_id: " OTHER_ID " } }") == OGS_OK);
    CHECK(respond("GET", BINDINGS, 404, "{\"cause\":\"a\"}") == 307 && !answer.cause[0] && !answer.server[0]);
    CHECK(!strcmp(answer.location, OTHER BINDINGS "?mbs-session-id=%7B%22a%22%3A1%7D") && !strcmp(answer.target, "nfinst=" OTHER_ID));
    CHECK(respond("PATCH", "http://127.0.0.1:80" BINDINGS "/1?b=c", 404, NULL) == 307 && !strcmp(answer.location, OTHER BINDINGS "/1?b=c"));
    CHECK(respond("GET", BINDINGS, 204, NULL) == 307 && respond("GET", BINDINGS, 200, "[]") == 307);
    CHECK(respond("GET", BINDINGS, 200, "[{}]") == 200 && respond("DELETE", BINDINGS "/1", 204, NULL) == 204);
    CHECK(respond("GET", BINDINGS, 404, "{\"cause\":\"RESOURCE_URI_STRUCTURE_NOT_FOUND\"}") == 404 && respond("GET", BINDINGS, 400, NULL) == 400);
    CHECK(respond("POST", "/nnrf-nfm/v1/nf-status-notify", 404, NULL) == 404);
    CHECK(respond("GET", NORTHBOUND, 404, NULL) == 404);    /* There is no URI for the AFs */

    CHECK(configure("availability: { redirect: { northbound_uri: \"" OTHER "\", nf_instance_id: " OTHER_ID ", permanent: true } }") == OGS_OK);
    CHECK(respond("GET", NORTHBOUND, 404, NULL) == 308 && !strncmp(answer.location, OTHER NORTHBOUND "?", strlen(OTHER NORTHBOUND "?")) &&
            !answer.target[0]);
    CHECK(respond("GET", BINDINGS, 404, NULL) == 404);

    /* The SCP does so with what it cannot forward */
    self.nf_type = OpenAPI_nf_type_SCP;
    CHECK(configure("availability: { redirect: { uri: \"" OTHER "\" } }") == OGS_OK);
    CHECK(respond("GET", BINDINGS, 504, "{\"cause\":\"TARGET_NF_NOT_REACHABLE\"}") == 307);
    CHECK(!strcmp(answer.cause, "SCP_REDIRECTION") && !strcmp(answer.target_scp, OTHER) && !strncmp(answer.location, OTHER BINDINGS, strlen(OTHER BINDINGS)));
    CHECK(respond("GET", BINDINGS, 404, "{\"cause\":\"a\"}") == 404);
    ogs_sbi_self()->nf_instance = old;
}

int main(void)
{
    ogs_pkbuf_config_t config;

    ogs_core_initialize();
    ogs_pkbuf_default_init(&config);
    ogs_pkbuf_default_create(&config);
    ogs_sbi_message_init(8, 8);
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_FATAL);

    test_config();
    test_out_of_service();
    test_rate();
    test_pending();
    test_limited_services();
    test_redirect();

    ogs_sbi_availability_final();
    ogs_sbi_message_final();
    ogs_pkbuf_default_destroy();
    ogs_core_terminate();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
