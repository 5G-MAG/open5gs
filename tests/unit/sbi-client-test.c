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


/* What the client does with the 3xx, 429, 503 and 504 responses, and the server with the content and the method, with HTTP servers of this process */

#include <unistd.h>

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

#define A 18101
#define B 18102
#define ROOT_A "http://127.0.0.1:18101"
#define ROOT_B "http://127.0.0.1:18102"

/* What each server answers, and the last request that it got */
static struct {
    int port;
    int status;
    const char *location;
    const char *body;
    const char *retry_after;
    const char *via;
    bool is_silent;

    int num_of_request;
    char uri[128];
    char method[16];
    char content[32];
    char peer_info[128];
} server[2] = { { .port = A }, { .port = B } };

/* NULL: JSON, for the servers of this test. Otherwise it is for the common handler of the NFs */
static const char *content_type;
static char accept_patch[128];
static const char *method = OGS_SBI_HTTP_METHOD_PATCH;
static const char *accept_types;
static const char *service = "nmbsmf-mbssession";

static int server_cb(ogs_sbi_request_t *request, void *data)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(data));
    ogs_sbi_response_t *response = NULL;
    int i = OGS_PORT(ogs_sbi_server_from_stream(stream)->node.addr) == B;

    if (content_type)
        return ogs_sbi_server_handler(request, data);

    server[i].num_of_request++;
    snprintf(server[i].uri, sizeof(server[i].uri), "%s", request->h.uri);
    snprintf(server[i].method, sizeof(server[i].method), "%s", request->h.method);
    snprintf(server[i].content, sizeof(server[i].content), "%s", request->http.content ? request->http.content : "");
    ogs_cpystrn(server[i].peer_info, ogs_sbi_header_find(request->http.headers, OGS_SBI_CUSTOM_NF_PEER_INFO), sizeof(server[i].peer_info));
    CHECK(ogs_hash_count(request->http.params) == 1);
    if (server[i].is_silent)
        return OGS_OK;
    response = ogs_sbi_response_new();
    response->status = server[i].status;
    if (server[i].location)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_LOCATION, server[i].location);
    if (server[i].retry_after)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_RETRY_AFTER, server[i].retry_after);
    if (server[i].via)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_VIA, server[i].via);
    if (server[i].body) {
        response->http.content = ogs_strdup(server[i].body);
        response->http.content_length = strlen(server[i].body);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }
    ogs_assert(ogs_sbi_server_send_response(stream, response));
    return OGS_OK;
}

static ogs_sbi_request_t *build(void *context, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)method;
    message.h.service.name = (char *)service;
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)"mbs-sessions";
    message.h.resource.component[1] = (char *)"7";
    request = ogs_sbi_build_request(&message);
    ogs_assert(request);
    if (strcmp(service, "nmbsmf-mbssession"))    /* not the service of the transaction */
        request->h.uri = ogs_msprintf(ROOT_A "/%s/v1/mbs-sessions/7", service);
    request->http.content = ogs_strdup("{\"a\":1}");
    request->http.content_length = strlen(request->http.content);
    ogs_sbi_header_set(request->http.params, "name", "value");
    if (content_type)
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, content_type);
    if (accept_types)
        ogs_sbi_header_set(request->http.headers, OGS_SBI_ACCEPT, accept_types);
    return request;
}

static ogs_sbi_client_t *client;
static ogs_sbi_object_t object;
static char sent_uri[128];      /* The last one, with the parameters */

/* Sends to server A, or to the NF instance that is discovered */
static bool is_discovered;

/* The status of the response that the NF gets from server A, or from where it sends the request */
static int ask(bool redirected_by_nf)
{
    ogs_sbi_xact_t *xact = ogs_sbi_xact_add(0, &object, OpenAPI_service_name_nmbsmf_mbssession, NULL, build, NULL, NULL);
    ogs_time_t end = ogs_get_monotonic_time() + ogs_time_from_sec(5);
    ogs_event_t *e = NULL;
    int status = 0;

    ogs_assert(xact);
    xact->redirected_by_nf = redirected_by_nf;
    server[0].num_of_request = server[1].num_of_request = 0;
    if (is_discovered)
        CHECK(ogs_sbi_discover_and_send(xact) == OGS_OK);
    else
        CHECK(ogs_sbi_send_request_with_sepp_discovery(client, xact));
    while (!status && ogs_get_monotonic_time() < end) {
        ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(5));
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
        while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK) {
            if (e->id == OGS_EVENT_SBI_SERVER) {
                ogs_sbi_response_t *response = ogs_sbi_response_new();

                response->status = 200;
                ogs_assert(ogs_sbi_server_send_response(ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(e->sbi.data)), response));
                ogs_event_free(e);
                continue;
            }
            CHECK(e->id == OGS_EVENT_SBI_CLIENT && OGS_POINTER_TO_UINT(e->sbi.data) == xact->id);
            status = e->sbi.response->status;
            snprintf(accept_patch, sizeof(accept_patch), "%s", ogs_sbi_header_find(e->sbi.response->http.headers, OGS_SBI_ACCEPT_PATCH) ?
                    ogs_sbi_header_find(e->sbi.response->http.headers, OGS_SBI_ACCEPT_PATCH) : "");
            ogs_sbi_response_free(e->sbi.response);
            ogs_event_free(e);
        }
    }
    snprintf(sent_uri, sizeof(sent_uri), "%s", xact->request->h.uri);
    ogs_sbi_xact_remove(xact);
    return status;
}

static void answers(int i, int status, const char *location, const char *body)
{
    server[i].status = status;
    server[i].location = location;
    server[i].body = body;
}

static void test_redirection(void)
{
    /* The same request goes to the Location */
    answers(0, 307, ROOT_B "/nmbsmf-mbssession/v1/mbs-sessions/8", NULL);
    answers(1, 200, NULL, NULL);
    CHECK(ask(false) == 200 && server[0].num_of_request == 1 && server[1].num_of_request == 1);
    CHECK(!strcmp(server[1].uri, "/nmbsmf-mbssession/v1/mbs-sessions/8"));
    CHECK(!strcmp(server[1].method, "PATCH") && !strcmp(server[1].content, "{\"a\":1}"));

    /* which can be only an apiRoot */
    answers(0, 308, ROOT_B "/", NULL);
    CHECK(ask(false) == 200 && !strcmp(server[1].uri, "/nmbsmf-mbssession/v1/mbs-sessions/7"));
    CHECK(!strcmp(sent_uri, ROOT_B "/nmbsmf-mbssession/v1/mbs-sessions/7?name=value"));

    /* which can have the parameters of the request */
    answers(0, 307, ROOT_B "/nmbsmf-mbssession/v1/mbs-sessions/8?name=value", NULL);
    CHECK(ask(false) == 200 && !strcmp(sent_uri, ROOT_B "/nmbsmf-mbssession/v1/mbs-sessions/8?name=value"));

    /* Another SCP: the Location is not used */
    answers(0, 307, ROOT_A "/a", "{\"cause\":\"SCP_REDIRECTION\",\"targetScp\":\"" ROOT_B "\"}");
    CHECK(ask(false) == 200 && server[0].num_of_request == 1);
    CHECK(server[1].num_of_request == 1 && !strcmp(server[1].uri, "/nmbsmf-mbssession/v1/mbs-sessions/7"));

    /* The NF gets the redirection if it cannot be followed, or if it wants it */
    answers(0, 307, NULL, NULL);
    CHECK(ask(false) == 307 && server[0].num_of_request == 1 && server[1].num_of_request == 0);
    answers(0, 307, ROOT_B, NULL);
    CHECK(ask(true) == 307 && server[1].num_of_request == 0);

    /* Two servers that redirect to each other */
    answers(1, 307, ROOT_A, NULL);
    CHECK(ask(false) == 307 && server[0].num_of_request + server[1].num_of_request == OGS_SBI_MAX_REDIRECTIONS + 1);
}

/* The server answers this, and then if the client sends it one more request */
static bool is_held_back(int status, const char *retry_after, const char *via)
{
    answers(0, status, NULL, NULL);
    server[0].retry_after = retry_after;
    server[0].via = via;
    client->overloaded_until = 0;
    CHECK(ask(false) == status && server[0].num_of_request == 1);
    answers(0, 200, NULL, NULL);
    server[0].retry_after = server[0].via = NULL;
    if (ask(false) == 200) {
        CHECK(server[0].num_of_request == 1);
        return false;
    }
    CHECK(server[0].num_of_request == 0);
    return true;
}

static ogs_sbi_nf_instance_t *add_mb_smf(const char *id, const char *uri, int priority)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_service_t *nf_service = NULL;

    ogs_sbi_nf_instance_set_id(nf_instance, (char *)id);
    ogs_sbi_nf_instance_set_type(nf_instance, OpenAPI_nf_type_MB_SMF);
    ogs_sbi_nf_instance_set_status(nf_instance, OpenAPI_nf_status_REGISTERED);
    nf_service = ogs_sbi_nf_service_add(nf_instance, (char *)id, OpenAPI_service_name_nmbsmf_mbssession, OpenAPI_uri_scheme_http);
    ogs_sbi_nf_service_add_version(nf_service, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0, NULL);
    nf_service->client = ogs_sbi_client_from_uri(uri);
    nf_instance->priority = nf_service->priority = priority;
    return nf_instance;
}

static void test_overload(void)
{
    ogs_sbi_nf_instance_t *a = NULL, *b = NULL;

    CHECK(is_held_back(503, "20", NULL) && is_held_back(429, "20", NULL));
    CHECK(client->overloaded_until - ogs_get_monotonic_time() <= ogs_time_from_sec(20));
    CHECK(is_held_back(503, "Fri, 31 Dec 2100 23:59:59 GMT", NULL));
    CHECK(client->overloaded_until - ogs_get_monotonic_time() <= ogs_time_from_sec(600));
    CHECK(!is_held_back(503, "Fri, 31 Dec 1999 23:59:59 GMT", NULL) && !is_held_back(503, "-1", NULL) && !is_held_back(503, "a", NULL));
    CHECK(!is_held_back(503, NULL, NULL) && !is_held_back(500, "20", NULL));
    /* The server that is overloaded is another one */
    CHECK(!is_held_back(503, "20", "2.0 SCP-scp.example"));

    /* Another NF instance is preferred, if there is one */
    a = add_mb_smf("1cb58eca-4e84-41ed-aa10-9f892634b770", ROOT_A, 1);
    CHECK(is_held_back(503, "20", NULL));
    CHECK(ogs_sbi_nf_instance_find_by_discovery_param(OpenAPI_nf_type_MB_SMF, OpenAPI_nf_type_NEF, NULL) == a);
    b = add_mb_smf("2cb58eca-4e84-41ed-aa10-9f892634b770", ROOT_B, 2);
    CHECK(ogs_sbi_nf_instance_find_by_discovery_param(OpenAPI_nf_type_MB_SMF, OpenAPI_nf_type_NEF, NULL) == b);
    client->overloaded_until = 0;
    CHECK(ogs_sbi_nf_instance_find_by_discovery_param(OpenAPI_nf_type_MB_SMF, OpenAPI_nf_type_NEF, NULL) == a);
}

/* The next request chooses its NF instance */
static void forget_nf_instance(void)
{
    ogs_free(object.service_name_array[OpenAPI_service_name_nmbsmf_mbssession].nf_instance_id);
    memset(&object, 0, sizeof(object));
}

/* TS 29.500 V19.7.1 clause 6.4.2.1: “If possible, traffic diversion shall always be preferred to throttling” */
static void test_diversion(void)
{
    static const char unreachable[] = "{\"cause\":\"TARGET_NF_NOT_REACHABLE\"}";
    static const struct {
        int status;
        const char *body;
        bool is_diverted;
    } cases[] = {
        { 503, NULL, true }, { 429, NULL, true }, { 504, unreachable, true }, { 500, "{\"cause\":\"NF_FAILOVER\"}", true },
        { 504, "{\"cause\":\"TIMED_OUT_REQUEST\"}", false }, { 500, NULL, false }, { 404, unreachable, false },
    };
    int i;

    is_discovered = true;
    client->overloaded_until = 0;
    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        forget_nf_instance();
        answers(0, cases[i].status, NULL, cases[i].body);
        answers(1, 200, NULL, NULL);
        CHECK(ask(false) == (cases[i].is_diverted ? 200 : cases[i].status));
        CHECK(server[0].num_of_request == 1 && server[1].num_of_request == cases[i].is_diverted);
        if (!cases[i].is_diverted)
            continue;
        CHECK(!strcmp(server[1].uri, "/nmbsmf-mbssession/v1/mbs-sessions/7"));
        CHECK(!strcmp(server[1].method, "PATCH") && !strcmp(server[1].content, "{\"a\":1}"));
        /* What follows is for the one that took it, which is the only one that can answer */
        answers(0, 200, NULL, NULL);
        answers(1, 503, NULL, NULL);
        CHECK(ask(false) == 503 && server[0].num_of_request == 0 && server[1].num_of_request == 1);
    }

    /* None takes it, or it is bound to the first one */
    forget_nf_instance();
    answers(0, 503, NULL, NULL);
    answers(1, 503, NULL, NULL);
    CHECK(ask(false) == 503 && server[0].num_of_request == 1 && server[1].num_of_request == 1);
    forget_nf_instance();
    answers(0, 200, NULL, NULL);
    CHECK(ask(false) == 200 && server[0].num_of_request == 1);
    answers(0, 503, NULL, NULL);
    answers(1, 200, NULL, NULL);
    CHECK(ask(false) == 503 && server[0].num_of_request == 1 && server[1].num_of_request == 0);
    forget_nf_instance();
    is_discovered = false;
}

static void test_method(void)
{
    static const struct {
        const char *service;
        const char *method;
        bool is_supported;
    } cases[] = {
        { "nmbsmf-mbssession", "POST", true }, { "nmbsmf-mbssession", "PUT", false }, { "nmbsmf-mbssession", "GET", false },
        { "nsmf-pdusession", "POST", true }, { "nsmf-pdusession", "PATCH", false }, { "npcf-smpolicycontrol", "DELETE", false },
        { "nudr-dr", "PUT", true }, { "nudr-dr", "DELETE", true }, { "nother", "DELETE", true },
    };
    int i;

    content_type = "application/json";
    client->overloaded_until = 0;
    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        service = cases[i].service;
        method = cases[i].method;
        CHECK(ask(false) == (cases[i].is_supported ? 200 : 501));
    }
    service = "nmbsmf-mbssession";
    method = OGS_SBI_HTTP_METHOD_PATCH;
    content_type = NULL;
}

/* The method that the server gets is the one of the request, and one that the client does not know is not sent as another one */
static void test_method_of_the_request(void)
{
    static const char *const known[] = { "DELETE", "GET", "PATCH", "POST", "PUT", "OPTIONS" };
    static const char *const unknown[] = { "TRACE", "get", "" };
    ogs_sbi_request_t *request = NULL;
    int i;

    client->overloaded_until = 0;
    answers(0, 200, NULL, NULL);
    for (i = 0; i < OGS_ARRAY_SIZE(known); i++) {
        method = known[i];
        CHECK(ask(false) == 200 && server[0].num_of_request == 1 && !strcmp(server[0].method, known[i]));
    }
    for (i = 0; i < OGS_ARRAY_SIZE(unknown); i++) {
        method = unknown[i];
        request = build(NULL, NULL);
        CHECK(!ogs_sbi_client_send_request(client, ogs_sbi_client_handler, request, NULL));
        ogs_sbi_request_free(request);
        CHECK(ogs_list_count(&client->connection_list) == 0);
    }
    method = OGS_SBI_HTTP_METHOD_PATCH;
}

static void test_accept(void)
{
    static const struct {
        const char *types;
        int status;
    } cases[] = {
        { "application/json", 200 }, { "text/html, Application/JSON;q=0.5", 200 }, { "application/3gpphal+json", 200 },
        { "application/*", 200 }, { "text/plain,*/*;q=0.1", 200 }, { "application/json , application/problem+json", 200 },
        { "text/plain", 406 }, { "application/json;q=0", 406 }, { "application/problem+json", 406 }, { "application/jsonx", 406 },
        { "text/html; q=0.9, application/json; q=0.0", 406 },
    };
    int i;

    content_type = "application/json";
    service = "nudr-dr";
    client->overloaded_until = 0;
    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        accept_types = cases[i].types;
        method = OGS_SBI_HTTP_METHOD_GET;
        CHECK(ask(false) == cases[i].status);
        /* Only a GET has to be answered with a content */
        method = OGS_SBI_HTTP_METHOD_PATCH;
        CHECK(ask(false) == 200);
    }
    accept_types = NULL;
    service = "nmbsmf-mbssession";
    content_type = NULL;
}

static int last_result, last_status;
static char last_peer_info[256];

static int client_cb(int result, ogs_sbi_response_t *response, void *data)
{
    CHECK(last_result == -100);
    last_result = result;
    last_status = response ? response->status : 0;
    ogs_cpystrn(last_peer_info, response ? ogs_sbi_header_get(response->http.headers, OGS_SBI_CUSTOM_NF_PEER_INFO) : "", sizeof(last_peer_info));
    if (response)
        ogs_sbi_response_free(response);
    return OGS_OK;
}

/* What the callback of the client gets, within some seconds */
static int send_and_wait(int seconds)
{
    ogs_sbi_request_t *request = build(NULL, NULL);
    ogs_time_t end = ogs_get_monotonic_time() + ogs_time_from_sec(seconds);

    last_result = -100;
    CHECK(ogs_sbi_client_send_request(client, client_cb, request, NULL));
    ogs_sbi_request_free(request);
    while (last_result == -100 && ogs_get_monotonic_time() < end) {
        ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(5));
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
    }
    return last_result;
}

static void test_silent_server(void)
{
    client->overloaded_until = 0;
    server[0].is_silent = true;
    CHECK(send_and_wait(4) == OGS_TIMEUP);
    server[0].is_silent = false;
}

/* TS 29.500 V19.7.1 clause 6.13.3: the header field that tells which NFs send and receive the message */
static void test_peer_info(void)
{
    char *peers = ogs_msprintf("srcinst=%s; dstinst=1cb58eca-4e84-41ed-aa10-9f892634b770", ogs_sbi_self()->nf_instance->id);    /* add_mb_smf() */
    char *answer = ogs_msprintf("srcinst=%s; dstinst=%s", ogs_sbi_self()->nf_instance->id, ogs_sbi_self()->nf_instance->id);

    server[0].status = 200;
    CHECK(send_and_wait(4) == OGS_OK && last_status == 200);
    CHECK(!strcmp(server[0].peer_info, peers));
    CHECK(!strcmp(last_peer_info, answer));
    ogs_free(peers);
    ogs_free(answer);
}

/* The request is of the stream until the response has been sent */
static void test_queue_that_fails(void)
{
    int i;

    content_type = "application/json";
    ogs_queue_term(ogs_app()->queue);
    for (i = 0; i < 3; i++)
        CHECK(send_and_wait(4) == OGS_OK && last_status == 500);
    content_type = NULL;
}

static void test_header_set(void)
{
    ogs_hash_t *headers = ogs_hash_make();
    char key[] = "Name";
    size_t blocks;

    ogs_sbi_header_set(headers, key, "a");
    blocks = talloc_total_blocks(__ogs_talloc_core);
    ogs_sbi_header_set(headers, key, "b");
    ogs_sbi_header_set(headers, key, ogs_sbi_header_get(headers, key));
    CHECK(talloc_total_blocks(__ogs_talloc_core) == blocks);
    CHECK(ogs_hash_count(headers) == 1 && !strcmp(ogs_sbi_header_get(headers, key), "b"));
    ogs_sbi_header_set(headers, key, NULL);
    CHECK(ogs_hash_count(headers) == 0 && talloc_total_blocks(__ogs_talloc_core) < blocks);
    ogs_sbi_http_hash_free(headers);
}

static void test_content_type(void)
{
    static const char *supported[] = {
        "application/json-patch+json", "Application/JSON", "application/merge-patch+json; charset=utf-8", "multipart/related; boundary=a"
    };
    static const char *unsupported[] = { "text/plain", "application/xml", "application/jsonx", "application" };
    int i;

    client->overloaded_until = 0;
    for (i = 0; i < OGS_ARRAY_SIZE(supported); i++) {
        content_type = supported[i];
        CHECK(ask(false) == 200 && !accept_patch[0]);
    }
    for (i = 0; i < OGS_ARRAY_SIZE(unsupported); i++) {
        content_type = unsupported[i];
        CHECK(ask(false) == 415 && !strcmp(accept_patch, "application/json-patch+json, application/merge-patch+json"));
    }
    content_type = NULL;
}

int main(void)
{
    static char file[] = "/tmp/open5gs-test-XXXXXX";
    const char *argv[] = { "sbi-client", "-c", file, NULL };
    FILE *fp = fdopen(mkstemp(file), "w");

    ogs_assert(fp);
    fprintf(fp, "logger:\n  level: fatal\nnef:\n  time:\n    message:\n      duration: 1000\n  sbi:\n    server:\n      - address: 127.0.0.1\n        port: %d\n"
            "      - address: 127.0.0.1\n        port: %d\n    client:\n      nrf:\n        - uri: http://127.0.0.1:%d\n", A, B, B);
    fclose(fp);
    ogs_assert(ogs_app_initialize(NULL, NULL, argv) == OGS_OK);
    unlink(file);
    ogs_assert(ogs_app_parse_local_conf("nef") == OGS_OK);
    ogs_sbi_context_init(OpenAPI_nf_type_NEF);
    ogs_assert(ogs_sbi_context_parse_config("nef", "nrf", "scp") == OGS_OK);
    ogs_assert(ogs_sbi_server_start_all(server_cb) == OGS_OK);
    client = ogs_sbi_client_from_uri(ROOT_A);
    ogs_assert(client);

    test_redirection();
    test_overload();
    test_diversion();
    test_content_type();
    test_method();
    test_method_of_the_request();
    test_accept();
    test_silent_server();
    test_peer_info();
    test_header_set();
    test_queue_that_fails();

    ogs_sbi_server_stop_all();
    ogs_sbi_context_final();
    ogs_app_terminate();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
