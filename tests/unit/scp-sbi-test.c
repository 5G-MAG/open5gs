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


/*
 * The SCP between an NF service consumer and a producer, with the NRF: which errors are its own. The NRF
 * and the producer are HTTP servers of this process.
 */

#include <unistd.h>

#include "context.h"
#include "sbi-path.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define SCP_PORT 18090
#define NRF_PORT 18091
#define PRODUCER_PORT 18092
#define SMF_ID "1cb58eca-4e84-41ed-aa10-9f892634b770"
#define AMF_ID "2cb58eca-4e84-41ed-aa10-9f892634b770"

/* === NRF and producer === */

static struct {
    int num_of_token;
    char form[512];
    char assertion[64], discovery_assertion[64];
    char user_agent[32];
    int token_status;               /* What they answer */
    const char *token_body;
    int discovery_status;
    const char *discovery_body;     /* NULL: the producer */
} nrf;

static struct {
    int num;
    char authorization[64];
    char via[128];
    char user_agent[32];
    char routing_binding[128];
    const char *location;           /* In the answer */
    int status;
} producer;

static void get_header(char *value, size_t size, const ogs_sbi_request_t *request, const char *name)
{
    const char *header = ogs_sbi_header_find(request->http.headers, name);

    snprintf(value, size, "%s", header ? header : "");
}
#define GET_HEADER(value, request, name) get_header(value, sizeof(value), request, name)

static void answer(ogs_sbi_stream_t *stream, int status, const char *type, const char *body, const char *name, const char *value)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    response->status = status;
    if (body) {
        response->http.content = ogs_strdup(body);
        response->http.content_length = strlen(body);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, type);
    }
    if (name)
        ogs_sbi_header_set(response->http.headers, name, value);
    /* Not ogs_sbi_server_send_response(), which would say that this process, the SCP, is where the error comes from */
    ogs_assert(ogs_sbi_server_from_stream(stream)->actions->send_response(stream, response));
}

static int nrf_cb(ogs_sbi_request_t *request, void *data)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(data));

    if (!strcmp(request->h.uri, "/oauth2/token")) {
        nrf.num_of_token++;
        snprintf(nrf.form, sizeof(nrf.form), "%s", request->http.content);
        GET_HEADER(nrf.assertion, request, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS);
        GET_HEADER(nrf.user_agent, request, OGS_SBI_USER_AGENT);
        answer(stream, nrf.token_status, OGS_SBI_CONTENT_JSON_TYPE, nrf.token_body, NULL, NULL);
    } else if (!strncmp(request->h.uri, "/nnrf-disc/v1/nf-instances", strlen("/nnrf-disc/v1/nf-instances"))) {
        char *body = nrf.discovery_body ? ogs_strdup(nrf.discovery_body) : ogs_msprintf(
                "{\"validityPeriod\":30,\"nfInstances\":[{\"nfInstanceId\":\"%s\",\"nfType\":\"SMF\",\"nfStatus\":\"REGISTERED\","
                "\"ipv4Addresses\":[\"127.0.0.1\"],\"nfServices\":[{\"serviceInstanceId\":\"1\",\"serviceName\":\"nsmf-pdusession\","
                "\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\","
                "\"nfServiceStatus\":\"REGISTERED\",\"ipEndPoints\":[{\"ipv4Address\":\"127.0.0.1\",\"port\":%d}]}]}]}", SMF_ID, PRODUCER_PORT);

        GET_HEADER(nrf.discovery_assertion, request, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS);
        answer(stream, nrf.discovery_status, nrf.discovery_status == 200 ? OGS_SBI_CONTENT_JSON_TYPE : OGS_SBI_CONTENT_PROBLEM_TYPE, body, NULL, NULL);
        ogs_free(body);
    } else
        answer(stream, 404, NULL, NULL, NULL, NULL);
    return OGS_OK;
}

static int producer_cb(ogs_sbi_request_t *request, void *data)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(data));

    producer.num++;
    GET_HEADER(producer.authorization, request, OGS_SBI_AUTHORIZATION);
    GET_HEADER(producer.via, request, OGS_SBI_VIA);
    GET_HEADER(producer.user_agent, request, OGS_SBI_USER_AGENT);
    GET_HEADER(producer.routing_binding, request, OGS_SBI_CUSTOM_ROUTING_BINDING);
    if (producer.status == 401)
        answer(stream, 401, NULL, NULL, OGS_SBI_WWW_AUTHENTICATE, "Bearer realm=\"a\"");
    else
        answer(stream, producer.status, OGS_SBI_CONTENT_JSON_TYPE, "{\"a\":1}",
                producer.location ? OGS_SBI_LOCATION : OGS_SBI_CUSTOM_PRODUCER_ID, producer.location ? producer.location : "a");
    return OGS_OK;
}

/* === Consumer === */

static struct {
    bool done;
    int status;
    char cause[64];
    char param[64];
    char error[64];
    char server[64];
    char via[64];
    char token[64];
    char producer_id[64];
    char target_apiroot[64];
} received;

static int consumer_cb(int status, ogs_sbi_response_t *response, void *data)
{
    received.done = true;
    received.status = status == OGS_OK ? response->status : status;
    if (response) {
        cJSON *body = response->http.content ? cJSON_Parse(response->http.content) : NULL;
        const cJSON *params = ogs_sbi_json_get(body, "invalidParams");
        const struct {
            char *value;
            size_t size;
            const char *text;
        } item[] = {
#define ITEM(name, value) { received.name, sizeof(received.name), value }
            ITEM(cause, ogs_sbi_json_get_string(body, "cause")), ITEM(param, ogs_sbi_json_get_string(params ? params->child : NULL, "param")),
            ITEM(error, ogs_sbi_json_get_string(ogs_sbi_json_get(body, "accessTokenError"), "error")),
            ITEM(server, ogs_sbi_header_get(response->http.headers, OGS_SBI_SERVER)),
            ITEM(via, ogs_sbi_header_get(response->http.headers, OGS_SBI_VIA)),
            ITEM(token, ogs_sbi_header_get(response->http.headers, OGS_SBI_CUSTOM_ACCESS_TOKEN)),
            ITEM(producer_id, ogs_sbi_header_get(response->http.headers, OGS_SBI_CUSTOM_PRODUCER_ID)),
            ITEM(target_apiroot, ogs_sbi_header_get(response->http.headers, OGS_SBI_CUSTOM_TARGET_APIROOT)),
        };
        int i;

        for (i = 0; i < OGS_ARRAY_SIZE(item); i++)
            snprintf(item[i].value, item[i].size, "%s", item[i].text ? item[i].text : "");
        cJSON_Delete(body);
        ogs_sbi_response_free(response);
    }
    return OGS_OK;
}

static ogs_sbi_client_t *scp_client;

/* The status of the response to a request with delegated discovery and these header fields, as name and value, up to NULL */
static int ask(const char *header, ...)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_time_t end = ogs_get_monotonic_time() + ogs_time_from_sec(5);
    ogs_event_t *e = NULL;
    va_list ap;

    request->h.method = ogs_strdup("POST");
    request->h.uri = ogs_msprintf("http://127.0.0.1:%d/nsmf-pdusession/v1/sm-contexts", SCP_PORT);
    request->http.content = ogs_strdup("{}");
    request->http.content_length = 2;
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_USER_AGENT, "AMF-amf1");
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_TYPE, "SMF");
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_SERVICE_NAMES, "nsmf-pdusession");
    va_start(ap, header);
    for (; header; header = va_arg(ap, const char *))
        ogs_sbi_header_set(request->http.headers, header, va_arg(ap, const char *));
    va_end(ap);

    memset(&received, 0, sizeof(received));
    memset(&producer.num, 0, sizeof(producer.num));
    nrf.num_of_token = 0;
    CHECK(ogs_sbi_client_send_request(scp_client, consumer_cb, request, NULL));
    ogs_sbi_request_free(request);
    while (!received.done && ogs_get_monotonic_time() < end) {
        ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(5));
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
        while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK) {
            if (e->id == OGS_EVENT_SBI_CLIENT)
                ogs_sbi_response_free(e->sbi.response);
            ogs_event_free(e);
        }
    }
    CHECK(received.done);
    return received.status;
}

static void clear(void)
{
    nrf.token_status = nrf.discovery_status = producer.status = 200;
    nrf.discovery_body = NULL;
}

/* TS 29.500 V19.7.1 clause 6.10.4: “If the SCP changed the target URI when forwarding the request from the HTTP client to HTTP server (including when the SCP does so to re-send the request upon receiving a 3xx redirect message, see clause 6.10.9.1) and no "Location" header is included in the HTTP response (e.g. subsequent service request towards a created resource), the SCP shall include a "3gpp-Sbi-Target-apiRoot" header with value set to the apiRoot of the target HTTP server when forwarding the 2xx HTTP response, or an 4xx/5xx HTTP response including a 3gpp-Sbi-Response-Info header with "context-transferred" parameter set to value "true", to the NF as HTTP client.” */

static void test_target_of_the_answer(void)
{
#define PRODUCER "http://127.0.0.1:18092"
    clear();
    CHECK(ask(NULL) == 200 && !strcmp(received.target_apiroot, PRODUCER));
    CHECK(ask(OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_INSTANCE_ID, SMF_ID, NULL) == 200 && !strcmp(received.target_apiroot, PRODUCER));
    /* the consumer has chosen it */
    CHECK(ask(OGS_SBI_CUSTOM_TARGET_APIROOT, PRODUCER, NULL) == 200 && !received.target_apiroot[0]);
    producer.location = "/a";
    CHECK(ask(NULL) == 200 && !received.target_apiroot[0]);
    producer.location = NULL;
    producer.status = 404;
    CHECK(ask(NULL) == 404 && !received.target_apiroot[0]);
}

#define NF_SET "set1.smfset.5gc.mnc070.mcc999"
#define ROUTING_BINDING OGS_SBI_CUSTOM_ROUTING_BINDING, "bl=nf-set; nfset=" NF_SET

/* TS 29.500 V19.7.1 clause 6.12.1: “If an SCP receives a Routing Binding Indication within a service or notification request and decides to
 * forward that request to a next-hop SCP, it shall include the Routing Binding Indication in the forwarded request.” */
static void test_routing_binding(void)
{
    ogs_sockaddr_t *addr = NULL;

    clear();
    CHECK(ask(ROUTING_BINDING, NULL) == 200 && producer.num == 1 && !producer.routing_binding[0]);

    ogs_assert(ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", PRODUCER_PORT, 0) == OGS_OK);
    ogs_assert(ogs_sbi_self()->scp_instance && !NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance));
    OGS_SBI_SETUP_CLIENT(ogs_sbi_self()->scp_instance, ogs_sbi_client_add(OpenAPI_uri_scheme_http, NULL, 0, addr, NULL));
    ogs_freeaddrinfo(addr);
    CHECK(ask(ROUTING_BINDING, NULL) == 200 && !strcmp(producer.routing_binding, "bl=nf-set; nfset=" NF_SET));
    ogs_sbi_client_remove(NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance));
    ogs_sbi_self()->scp_instance->client = NULL;
}

static void test_errors(ogs_sbi_server_t *nrf_server, ogs_sbi_server_t *producer_server)
{
    clear();
    CHECK(ask(OGS_SBI_VIA, "2.0 SCP-other, 2.0 SCP-scp.example", NULL) == 400 && !strcmp(received.cause, "MSG_LOOP_DETECTED"));
    CHECK(ask(OGS_SBI_VIA, "2.0 SCP-scp.example.com", NULL) == 200 && !strcmp(producer.via, "2.0 SCP-scp.example.com, 2.0 SCP-scp.example"));

    nrf.discovery_status = 500;
    nrf.discovery_body = "{\"cause\":\"SYSTEM_FAILURE\"}";
    CHECK(ask(NULL) == 502 && !strcmp(received.cause, "NF_DISCOVERY_ERROR"));
    nrf.discovery_status = 403;
    nrf.discovery_body = "{\"cause\":\"MISSING_PARAMETER\"}";
    CHECK(ask(NULL) == 403 && !strcmp(received.cause, "MISSING_PARAMETER"));

    clear();
    producer_server->actions->stop(producer_server);
    ogs_sbi_server_remove(producer_server);
    CHECK(ask(NULL) == 504 && !strcmp(received.cause, "TARGET_NF_NOT_REACHABLE") && !strcmp(received.server, "SCP-scp.example"));
    ogs_sbi_nf_instance_remove(ogs_sbi_nf_instance_find((char *)SMF_ID));
    nrf.discovery_body = "{\"validityPeriod\":30,\"nfInstances\":[]}";
    CHECK(ask(NULL) == 400 && !strcmp(received.cause, "NF_DISCOVERY_FAILURE"));
    nrf_server->actions->stop(nrf_server);
    ogs_sbi_server_remove(nrf_server);
    CHECK(ask(NULL) == 504 && !strcmp(received.cause, "NRF_NOT_REACHABLE"));
}

static ogs_sbi_server_t *start_server(int port, int (*cb)(ogs_sbi_request_t *request, void *data))
{
    ogs_sockaddr_t *addr = NULL;
    ogs_sbi_server_t *server = NULL;

    ogs_assert(ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", port, 0) == OGS_OK);
    server = ogs_sbi_server_add(NULL, OpenAPI_uri_scheme_http, addr, NULL);
    ogs_freeaddrinfo(addr);
    ogs_assert(server && server->actions->start(server, cb) == OGS_OK);
    return server;
}

int main(void)
{
    static char file[] = "/tmp/open5gs-test-XXXXXX";
    const char *argv[] = { "scp-sbi", "-c", file, NULL };
    ogs_sockaddr_t *addr = NULL;
    ogs_sbi_server_t *nrf_server = NULL, *producer_server = NULL;
    FILE *fp = fdopen(mkstemp(file), "w");

    ogs_assert(fp);
    fprintf(fp, "logger:\n  level: fatal\nscp:\n  sbi:\n    server:\n      - address: 127.0.0.1\n        port: %d\n"
            "    client:\n      nrf:\n        - uri: http://127.0.0.1:%d\n", SCP_PORT, NRF_PORT);
    fclose(fp);
    ogs_assert(ogs_app_initialize(NULL, NULL, argv) == OGS_OK);
    unlink(file);
    ogs_assert(ogs_app_parse_local_conf("scp") == OGS_OK);
    ogs_sbi_context_init(OpenAPI_nf_type_SCP);
    scp_context_init();
    ogs_assert(ogs_sbi_context_parse_config("scp", "nrf", "next_scp") == OGS_OK);
    ogs_assert(scp_context_parse_config() == OGS_OK);
    ogs_assert(scp_sbi_open() == OGS_OK);
    if (ogs_sbi_self()->nf_instance->fqdn)
        ogs_free(ogs_sbi_self()->nf_instance->fqdn);
    ogs_sbi_self()->nf_instance->fqdn = ogs_strdup("scp.example");
    nrf_server = start_server(NRF_PORT, nrf_cb);
    producer_server = start_server(PRODUCER_PORT, producer_cb);
    ogs_assert(ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", SCP_PORT, 0) == OGS_OK);
    scp_client = ogs_sbi_client_add(OpenAPI_uri_scheme_http, NULL, 0, addr, NULL);
    ogs_freeaddrinfo(addr);

    test_target_of_the_answer();
    test_routing_binding();
    test_errors(nrf_server, producer_server);

    scp_sbi_close();
    scp_context_final();
    ogs_sbi_context_final();
    ogs_app_terminate();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
