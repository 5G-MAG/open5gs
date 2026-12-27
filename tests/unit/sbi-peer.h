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
 * What an NF has around it in a unit test: the consumers, whose requests go through its state machine as if they came from its HTTP server,
 * and the NFs that it asks, whose answers the test gives. No socket is opened. The executable is linked with --wrap of
 * ogs_sbi_stream_find_by_id and ogs_sbi_discover_and_send.
 */
#ifndef TEST_UNIT_SBI_PEER_H
#define TEST_UNIT_SBI_PEER_H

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

/* The answer of the NF to the last request */
static struct {
    int num;
    int status;
    char location[256];
    char content_type[64];
    char allow[64];
    char target[128];       /* 3gpp-Sbi-Target-Nf-Id */
    cJSON *body;
} answer;

/* The requests of the NF to other NFs that have no answer yet, in order */
static struct {
    ogs_pool_id_t xact_id;
    OpenAPI_service_name_e service;
    char method[16];
    char uri[1024];
    char query[512];                /* name=value& of each parameter */
    cJSON *body;
} asked[32];
static int num_of_asked;
static bool peer_unreachable;       /* ogs_sbi_discover_and_send() fails */

/* The operational state of the NF */
static ogs_fsm_handler_t nf_state;

static ogs_sbi_stream_common_t peer_stream = { .id = 1000 };
static bool peer_stream_closed;

/* The request that the NF handles now. As with the HTTP server, it is gone when it has an answer: its strings are not what they were. */
static ogs_sbi_request_t *peer_request;

static void spoil(char *text)
{
    if (text)
        memset(text, '?', strlen(text));
}

static void peer_request_end(void)
{
    int i;

    if (!peer_request)
        return;
    spoil(peer_request->h.method);
    spoil(peer_request->h.uri);
    for (i = 0; i < OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT; i++)
        spoil(peer_request->h.resource.component[i]);
    spoil(peer_request->http.content);
    peer_request = NULL;
}

static bool fake_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *location = ogs_sbi_header_get(response->http.headers, "Location");
    const char *type = ogs_sbi_header_get(response->http.headers, OGS_SBI_CONTENT_TYPE);
    const char *allow = ogs_sbi_header_get(response->http.headers, OGS_SBI_ALLOW);
    const char *target = ogs_sbi_header_get(response->http.headers, OGS_SBI_CUSTOM_TARGET_NF_ID);

    answer.num++;
    answer.status = response->status;
    snprintf(answer.location, sizeof(answer.location), "%s", location ? location : "");
    snprintf(answer.content_type, sizeof(answer.content_type), "%s", type ? type : "");
    snprintf(answer.allow, sizeof(answer.allow), "%s", allow ? allow : "");
    snprintf(answer.target, sizeof(answer.target), "%s", target ? target : "");
    cJSON_Delete(answer.body);
    answer.body = response->http.content ? cJSON_Parse(response->http.content) : NULL;
    ogs_sbi_response_free(response);
    peer_request_end();
    return true;
}

static ogs_sbi_server_actions_t fake_actions = { .send_response = fake_send_response };
static ogs_sbi_server_t fake_server = { .scheme = OpenAPI_uri_scheme_http, .actions = &fake_actions };

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    return id == peer_stream.id && !peer_stream_closed ? &peer_stream : NULL;
}

int __wrap_ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact);
int __wrap_ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact)
{
    ogs_sbi_request_t *request = xact->request;
    ogs_hash_index_t *hi = NULL;
    int i, n;

    if (peer_unreachable)
        return OGS_ERROR;
    ogs_assert(num_of_asked < (int)OGS_ARRAY_SIZE(asked));
    n = num_of_asked++;
    asked[n].xact_id = xact->id;
    asked[n].service = xact->service_name;
    snprintf(asked[n].method, sizeof(asked[n].method), "%s", request->h.method);
    if (request->h.uri) {
        snprintf(asked[n].uri, sizeof(asked[n].uri), "%s", request->h.uri);
    } else {
        int len = snprintf(asked[n].uri, sizeof(asked[n].uri), "http://peer/%s/%s", request->h.service.name, request->h.api.version);

        for (i = 0; i < OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT && request->h.resource.component[i]; i++)
            len += snprintf(asked[n].uri + len, sizeof(asked[n].uri) - len, "/%s", request->h.resource.component[i]);
    }
    asked[n].query[0] = 0;
    for (hi = ogs_hash_first(request->http.params); hi; hi = ogs_hash_next(hi)) {
        size_t len = strlen(asked[n].query);

        snprintf(asked[n].query + len, sizeof(asked[n].query) - len, "%s=%s&", (const char *)ogs_hash_this_key(hi),
                (const char *)ogs_hash_this_val(hi));
    }
    asked[n].body = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    return OGS_OK;
}

static void peer_init(const char *address, ogs_fsm_handler_t state)
{
    ogs_sockaddr_t *addr = NULL;

    ogs_assert(OGS_OK == ogs_getaddrinfo(&addr, AF_INET, address, 7777, 0));
    fake_server.node.addr = addr;
    peer_stream.server = &fake_server;
    nf_state = state;
}

/* A request of a consumer; query is "name=value", with "&" between several, or NULL. The state machine frees the request. */
static void request_with_query(const char *method, const char *path, const char *query, const char *content_type,
        const char *body)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_event_t *e = ogs_event_new(OGS_EVENT_SBI_SERVER);
    ogs_fsm_t sm;
    char *uri;

    ogs_assert(request && e);
    memset(&sm, 0, sizeof(sm));
    memset(answer.location, 0, sizeof(answer.location));
    answer.status = 0;
    uri = ogs_msprintf("http://127.0.0.1:7777/%s", path);
    request->h.method = ogs_strdup(method);
    request->h.uri = uri;
    if (query) {
        char *copy = ogs_strdup(query), *next = NULL, *name;

        for (name = strtok_r(copy, "&", &next); name; name = strtok_r(NULL, "&", &next)) {
            char *value = strchr(name, '=');

            *value++ = 0;
            ogs_sbi_header_set(request->http.params, name, value);
        }
        ogs_free(copy);
    }
    if (body) {
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, content_type ? content_type : OGS_SBI_CONTENT_JSON_TYPE);
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
    }
    e->sbi.request = request;
    e->sbi.data = OGS_UINT_TO_POINTER(peer_stream.id);
    peer_request = request;
    nf_state(&sm, e);
    peer_request = NULL;
    ogs_event_free(e);
    ogs_sbi_request_free(request);
}

static inline void request(const char *method, const char *path, const char *body)
{
    request_with_query(method, path, NULL, !strcmp(method, "PATCH") ? "application/merge-patch+json" : NULL, body);
}

/* The answer of another NF to one of the requests that wait for one */
static inline void answer_asked_number(int n, int status, const char *location, const char *body)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();
    ogs_event_t *e = ogs_event_new(OGS_EVENT_SBI_CLIENT);
    ogs_fsm_t sm;

    ogs_assert(response && e && num_of_asked > n);
    memset(&sm, 0, sizeof(sm));
    response->status = status;
    response->h.method = ogs_strdup(asked[n].method);
    response->h.uri = ogs_strdup(asked[n].uri);
    if (location)
        ogs_sbi_header_set(response->http.headers, "Location", location);
    if (body) {
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE,
                status < 300 ? OGS_SBI_CONTENT_JSON_TYPE : OGS_SBI_CONTENT_PROBLEM_TYPE);
        response->http.content = ogs_strdup(body);
        response->http.content_length = strlen(body);
    }
    e->sbi.response = response;
    e->sbi.data = OGS_UINT_TO_POINTER(asked[n].xact_id);
    cJSON_Delete(asked[n].body);
    num_of_asked--;
    memmove(&asked[n], &asked[n + 1], (num_of_asked - n) * sizeof(asked[0]));
    asked[num_of_asked].body = NULL;
    nf_state(&sm, e);
    ogs_event_free(e);
}

/* The answer to the first of them */
static inline void answer_asked(int status, const char *location, const char *body)
{
    answer_asked_number(0, status, location, body);
}

/* The time that a request to another NF waits; the usual one if it is 0 */
static inline void set_wait_time(ogs_time_t duration)
{
    static ogs_time_t usual;

    if (!usual)
        usual = ogs_local_conf()->time.message.sbi.client_wait_duration;
    ogs_local_conf()->time.message.sbi.client_wait_duration = duration ? duration : usual;
}

/* The timers whose time ended put their events in the queue */
static inline void expire_timers(void)
{
    ogs_usleep(1000);
    ogs_timer_mgr_expire(ogs_app()->timer_mgr);
}

/* The NF takes the events of its queue */
static inline void take_events(void)
{
    ogs_event_t *e = NULL;
    ogs_fsm_t sm;

    memset(&sm, 0, sizeof(sm));
    while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK) {
        nf_state(&sm, e);
        ogs_event_free(e);
    }
}

/* The member of a JSON document that a path of names, separated with '.', leads to; a number is the position in an array */
static cJSON *at(cJSON *json, const char *path)
{
    char *copy = ogs_strdup(path), *saveptr = NULL, *name;

    for (name = ogs_strtok_r(copy, ".", &saveptr); name && json; name = ogs_strtok_r(NULL, ".", &saveptr))
        json = cJSON_IsArray(json) ? cJSON_GetArrayItem(json, atoi(name)) : cJSON_GetObjectItemCaseSensitive(json, name);
    ogs_free(copy);
    return json;
}

static inline bool is_text(cJSON *json, const char *path, const char *value)
{
    cJSON *item = at(json, path);

    return cJSON_IsString(item) && !strcmp(item->valuestring, value);
}

static inline bool is_value(cJSON *json, const char *path, double value)
{
    cJSON *item = at(json, path);

    return cJSON_IsNumber(item) && item->valuedouble >= value && item->valuedouble <= value;
}

/* The member is the same as the JSON text */
static inline bool is_json(cJSON *json, const char *path, const char *text)
{
    cJSON *expected = cJSON_Parse(text), *item = *path ? at(json, path) : json;
    bool same = expected && item && cJSON_Compare(item, expected, 1);

    cJSON_Delete(expected);
    return same;
}

/* The configuration of the NF, from a file */
static int configure(const char *name, const char *config)
{
    char dir[] = "/tmp/sbi-peer-XXXXXX", path[64];
    const char *argv[] = { name, "-c", path, NULL };
    FILE *fp;
    int rv;

    if (!mkdtemp(dir))
        return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/%s.yaml", dir, name);
    fp = fopen(path, "w");
    if (!fp)
        return OGS_ERROR;
    fputs(config, fp);
    fclose(fp);
    rv = ogs_app_initialize(NULL, path, argv);
    unlink(path);
    rmdir(dir);
    return rv != OGS_OK ? rv : ogs_app_parse_local_conf(name);
}

#endif /* TEST_UNIT_SBI_PEER_H */
