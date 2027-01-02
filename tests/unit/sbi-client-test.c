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


/* What the client does with the 429 and 503 responses, with HTTP servers of this process */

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
#define C 18103
#define ROOT_A "http://127.0.0.1:18101"
#define ROOT_B "http://127.0.0.1:18102"
#define ROOT_C "http://127.0.0.1:18103"

/* What each server answers, and the last request that it got */
static struct {
    int port;
    int status;
    const char *location;
    const char *body;
    const char *retry_after;
    const char *via;

    int num_of_request;
    char uri[128];
    char method[16];
    char content[32];
    char destination[OGS_SBI_PEER_INFO_LEN];      /* The NF instance of the 3gpp-Sbi-NF-Peer-Info header */
} server[3] = { { .port = A }, { .port = B }, { .port = C } };

static int server_cb(ogs_sbi_request_t *request, void *data)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(data));
    ogs_sbi_response_t *response = NULL;
    int port = OGS_PORT(ogs_sbi_server_from_stream(stream)->node.addr);
    int i = port == A ? 0 : port == B ? 1 : 2;

    server[i].num_of_request++;
    snprintf(server[i].uri, sizeof(server[i].uri), "%s", request->h.uri);
    snprintf(server[i].method, sizeof(server[i].method), "%s", request->h.method);
    snprintf(server[i].content, sizeof(server[i].content), "%s", request->http.content ? request->http.content : "");
    CHECK(ogs_hash_count(request->http.params) == 1);
    {
        ogs_sbi_peer_info_t info;
        const char *peer_info = ogs_sbi_header_find(request->http.headers, OGS_SBI_CUSTOM_NF_PEER_INFO);

        snprintf(server[i].destination, sizeof(server[i].destination), "%s",
                peer_info && ogs_sbi_peer_info_parse(&info, peer_info) ? info.dstinst : "");
    }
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
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_PATCH;
    message.h.service.name = (char *)"nmbsmf-mbssession";
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)"mbs-sessions";
    message.h.resource.component[1] = (char *)"7";
    request = ogs_sbi_build_request(&message);
    ogs_assert(request);
    request->http.content = ogs_strdup("{\"a\":1}");
    request->http.content_length = strlen(request->http.content);
    ogs_sbi_header_set(request->http.params, "name", "value");
    return request;
}

static ogs_sbi_client_t *client;
static ogs_sbi_object_t object;
static char sent_uri[128];      /* The last one, with the parameters */

/* Sends to the NF instance that is discovered, or to server A */
static bool is_discovered;

/* The status of the response that the NF gets from server A */
static int ask(void)
{
    ogs_sbi_xact_t *xact = ogs_sbi_xact_add(0, &object, OpenAPI_service_name_nmbsmf_mbssession, NULL, build, NULL, NULL);
    ogs_time_t end = ogs_get_monotonic_time() + ogs_time_from_sec(5);
    ogs_event_t *e = NULL;
    int status = 0;

    ogs_assert(xact);
    server[0].num_of_request = server[1].num_of_request = server[2].num_of_request = 0;
    if (is_discovered)
        CHECK(ogs_sbi_discover_and_send(xact) == OGS_OK);
    else
        CHECK(ogs_sbi_send_request_with_sepp_discovery(client, xact));
    while (!status && ogs_get_monotonic_time() < end) {
        ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(5));
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
        while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK) {
            CHECK(e->id == OGS_EVENT_SBI_CLIENT && OGS_POINTER_TO_UINT(e->sbi.data) == xact->id);
            status = e->sbi.response->status;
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

/* The server answers this, and then if the client sends it one more request */
static bool is_held_back(int status, const char *retry_after, const char *via)
{
    answers(0, status, NULL, NULL);
    server[0].retry_after = retry_after;
    server[0].via = via;
    client->overloaded_until = 0;
    CHECK(ask() == status && server[0].num_of_request == 1);
    answers(0, 200, NULL, NULL);
    server[0].retry_after = server[0].via = NULL;
    if (ask() == 200) {
        CHECK(server[0].num_of_request == 1);
        return false;
    }
    CHECK(server[0].num_of_request == 0);
    return true;
}

static ogs_sbi_nf_instance_t *add_mb_smf(const char *id, const char *uri)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_service_t *nf_service = NULL;

    ogs_sbi_nf_instance_set_id(nf_instance, (char *)id);
    ogs_sbi_nf_instance_set_type(nf_instance, OpenAPI_nf_type_MB_SMF);
    ogs_sbi_nf_instance_set_status(nf_instance, OpenAPI_nf_status_REGISTERED);
    nf_service = ogs_sbi_nf_service_add(nf_instance, (char *)id, OpenAPI_service_name_nmbsmf_mbssession, OpenAPI_uri_scheme_http);
    ogs_sbi_nf_service_add_version(nf_service, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0, NULL);
    nf_service->client = ogs_sbi_client_find_or_add_by_uri(uri);
    return nf_instance;
}

static void test_overload(void)
{
    ogs_sbi_nf_instance_t *a = NULL, *b = NULL;
    bool found = false;
    int i;

    CHECK(is_held_back(503, "20", NULL) && is_held_back(429, "20", NULL));
    CHECK(client->overloaded_until - ogs_get_monotonic_time() <= ogs_time_from_sec(20));
    CHECK(is_held_back(503, "Fri, 31 Dec 2100 23:59:59 GMT", NULL));
    CHECK(client->overloaded_until - ogs_get_monotonic_time() <= ogs_time_from_sec(600));
    CHECK(!is_held_back(503, "Fri, 31 Dec 1999 23:59:59 GMT", NULL) && !is_held_back(503, "-1", NULL) && !is_held_back(503, "a", NULL));
    CHECK(!is_held_back(503, NULL, NULL) && !is_held_back(500, "20", NULL));
    /* The server that is overloaded is another one */
    CHECK(!is_held_back(503, "20", "2.0 SCP-scp.example"));

    /* Another NF instance is preferred, if there is one */
    a = add_mb_smf("1cb58eca-4e84-41ed-aa10-9f892634b770", ROOT_A);
    CHECK(is_held_back(503, "20", NULL));
    CHECK(ogs_sbi_nf_instance_find_by_discovery_param(OpenAPI_nf_type_MB_SMF, OpenAPI_nf_type_NEF, NULL) == a);
    b = add_mb_smf("2cb58eca-4e84-41ed-aa10-9f892634b770", ROOT_B);
    CHECK(ogs_sbi_nf_instance_find_by_discovery_param(OpenAPI_nf_type_MB_SMF, OpenAPI_nf_type_NEF, NULL) == b);
    /* and when the time of the server is over, it is selected again (the choice among the NF instances that serve is weighted at random) */
    client->overloaded_until = 0;
    for (i = 0; i < 200; i++)
        if (ogs_sbi_nf_instance_find_by_discovery_param(OpenAPI_nf_type_MB_SMF, OpenAPI_nf_type_NEF, NULL) == a)
            found = true;
    CHECK(found);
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

    /* The NF instance of server A is chosen first, the other one comes after it in the list */
    ogs_sbi_nf_instance_find((char *)"1cb58eca-4e84-41ed-aa10-9f892634b770")->priority = 0;
    ogs_sbi_nf_instance_find((char *)"2cb58eca-4e84-41ed-aa10-9f892634b770")->priority = 1;
    is_discovered = true;
    client->overloaded_until = 0;
    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        forget_nf_instance();
        answers(0, cases[i].status, NULL, cases[i].body);
        answers(1, 200, NULL, NULL);
        CHECK(ask() == (cases[i].is_diverted ? 200 : cases[i].status));
        CHECK(server[0].num_of_request == 1 && server[1].num_of_request == cases[i].is_diverted);
        if (!cases[i].is_diverted)
            continue;
        CHECK(!strcmp(server[1].uri, "/nmbsmf-mbssession/v1/mbs-sessions/7"));
        CHECK(!strcmp(server[1].method, "PATCH") && !strcmp(server[1].content, "{\"a\":1}"));
        /* The destination is the instance that it is sent to now */
        CHECK(!strcmp(server[0].destination, "1cb58eca-4e84-41ed-aa10-9f892634b770") && !strcmp(server[1].destination, "2cb58eca-4e84-41ed-aa10-9f892634b770"));
        /* What follows is for the one that took it, which is the only one that can answer */
        answers(0, 200, NULL, NULL);
        answers(1, 503, NULL, NULL);
        CHECK(ask() == 503 && server[0].num_of_request == 0 && server[1].num_of_request == 1);
    }

    /* None takes it, or it is bound to the first one */
    forget_nf_instance();
    answers(0, 503, NULL, NULL);
    answers(1, 503, NULL, NULL);
    CHECK(ask() == 503 && server[0].num_of_request == 1 && server[1].num_of_request == 1);
    forget_nf_instance();
    answers(0, 200, NULL, NULL);
    CHECK(ask() == 200 && server[0].num_of_request == 1);
    answers(0, 503, NULL, NULL);
    answers(1, 200, NULL, NULL);
    CHECK(ask() == 503 && server[0].num_of_request == 1 && server[1].num_of_request == 0);
    forget_nf_instance();
    is_discovered = false;
}

/*
 * The NF instance that takes the request of an instance that is too busy is chosen as the first one is: by priority, and by weight among
 * those with the same priority, and not by the place in the list.
 *
 * TS 29.510 V19.8.0 Table 6.1.6.2.2-1: “The priority and capacity attributes shall be used for NF selection in the same way that priority and weight are used for server selection as defined in IETF RFC 2782 [23].”
 *
 * TS 29.510 V19.8.0 Table 6.1.6.2.2-1: “Priority (relative to other NFs of the same type) within the range 0 to 65535, to be used for NF selection; lower values indicate a higher priority.”
 */
static void test_diversion_by_priority(void)
{
    static const char *const id_a = "1cb58eca-4e84-41ed-aa10-9f892634b770";
    static const char *const id_b = "2cb58eca-4e84-41ed-aa10-9f892634b770";
    static const char *const id_c = "3cb58eca-4e84-41ed-aa10-9f892634b770";

    /* The list is A, B, C, each at a server of its own; the priorities are A first, then C, then B */
    add_mb_smf(id_c, ROOT_C);
    ogs_sbi_nf_instance_find((char *)id_a)->priority = 0;
    ogs_sbi_nf_instance_find((char *)id_b)->priority = 5;
    ogs_sbi_nf_instance_find((char *)id_c)->priority = 1;
    is_discovered = true;
    client->overloaded_until = 0;

    /* A is too busy: C is the next one, not B that follows A in the list */
    forget_nf_instance();
    answers(0, 503, NULL, NULL);
    answers(1, 200, NULL, NULL);
    answers(2, 200, NULL, NULL);
    CHECK(ask() == 200 && server[0].num_of_request == 1 && server[1].num_of_request == 0 && server[2].num_of_request == 1);
    CHECK(!strcmp(server[2].destination, id_c));

    /* C is too busy as well: B is the next one, and each one is asked once */
    forget_nf_instance();
    answers(2, 503, NULL, NULL);
    CHECK(ask() == 200 && server[0].num_of_request == 1 && server[1].num_of_request == 1 && server[2].num_of_request == 1);
    CHECK(!strcmp(server[1].destination, id_b));

    /* B is too busy as well: none is left */
    forget_nf_instance();
    answers(1, 503, NULL, NULL);
    CHECK(ask() == 503 && server[0].num_of_request == 1 && server[1].num_of_request == 1 && server[2].num_of_request == 1);

    forget_nf_instance();
    is_discovered = false;
}

int main(void)
{
    static char file[] = "/tmp/open5gs-test-XXXXXX";
    const char *argv[] = { "sbi-client", "-c", file, NULL };
    FILE *fp = fdopen(mkstemp(file), "w");

    ogs_assert(fp);
    fprintf(fp, "logger:\n  level: fatal\nnef:\n  sbi:\n    server:\n      - address: 127.0.0.1\n        port: %d\n"
            "      - address: 127.0.0.1\n        port: %d\n      - address: 127.0.0.1\n        port: %d\n"
            "    client:\n      nrf:\n        - uri: http://127.0.0.1:%d\n", A, B, C, B);
    fclose(fp);
    ogs_assert(ogs_app_initialize(NULL, NULL, argv) == OGS_OK);
    unlink(file);
    ogs_assert(ogs_app_parse_local_conf("nef") == OGS_OK);
    ogs_sbi_context_init(OpenAPI_nf_type_NEF);
    ogs_assert(ogs_sbi_context_parse_config("nef", "nrf", "scp") == OGS_OK);
    ogs_assert(ogs_sbi_server_start_all(server_cb) == OGS_OK);
    client = ogs_sbi_client_find_or_add_by_uri(ROOT_A);
    ogs_assert(client);

    test_overload();
    test_diversion();
    test_diversion_by_priority();

    ogs_sbi_server_stop_all();
    ogs_sbi_context_final();
    ogs_app_terminate();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
