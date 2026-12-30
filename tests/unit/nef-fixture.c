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

#include <unistd.h>

#include "nef-fixture.h"

int checks, failures;

#define MAX_SENT 512

static ogs_fsm_t nef_sm;

typedef struct fake_stream_s {
    ogs_sbi_stream_common_t common;     /* must be first */
} fake_stream_t;

static fake_stream_t streams[MAX_SENT];
static int num_of_stream;
static sent_t responses[MAX_SENT];
static sent_t requests[MAX_SENT], notifications[MAX_SENT];
static int num_of_request, num_of_notification;
const char *af_accept;
const char *af_authorization;
static ogs_sbi_client_cb_f notification_cb[MAX_SENT];
static void *notification_data[MAX_SENT];

/* === The SBI server and its streams ======================================= */

static bool fake_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);

static const ogs_sbi_server_actions_t fake_actions = { .send_response = fake_send_response };

int __wrap_ogs_sbi_server_start_all(int (*cb)(ogs_sbi_request_t *request, void *data))
{
    ogs_sbi_server_t *server = NULL;

    ogs_list_for_each(&ogs_sbi_self()->server_list, server)
        server->actions = &fake_actions;
    return OGS_OK;
}

void __wrap_ogs_sbi_server_stop_all(void)
{
}

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    return id >= 1 && id <= num_of_stream && streams[id - 1].common.id ? &streams[id - 1] : NULL;
}

static char *header_dup(ogs_hash_t *headers, const char *name)
{
    ogs_hash_index_t *hi;

    for (hi = ogs_hash_first(headers); hi; hi = ogs_hash_next(hi))
        if (!ogs_strcasecmp(ogs_hash_this_key(hi), name))
            return strdup(ogs_hash_this_val(hi));
    return NULL;
}

static void keep(sent_t *sent, ogs_sbi_http_message_t *http)
{
    sent->user_agent = header_dup(http->headers, OGS_SBI_USER_AGENT);
    sent->content_type = header_dup(http->headers, OGS_SBI_CONTENT_TYPE);
    sent->location = header_dup(http->headers, OGS_SBI_LOCATION);
    sent->challenge = header_dup(http->headers, "WWW-Authenticate");
    sent->routing_binding = header_dup(http->headers, "3gpp-Sbi-Routing-Binding");
    if (http->content) {
        sent->content = malloc(http->content_length + 1);
        memcpy(sent->content, http->content, http->content_length);
        sent->content[http->content_length] = 0;
        sent->content_length = http->content_length;
        sent->json = cJSON_Parse(sent->content);
    }
}

static bool fake_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    fake_stream_t *s = (fake_stream_t *)stream;
    sent_t *sent = &responses[s->common.id - 1];

    CHECK(!sent->status);       /* one response for a request */
    sent->status = response->status;
    sent->id = s->common.id;
    keep(sent, &response->http);
    ogs_sbi_response_free(response);
    return true;
}

sent_t *response_of(ogs_pool_id_t stream_id)
{
    return responses[stream_id - 1].status ? &responses[stream_id - 1] : NULL;
}

void lose_stream(ogs_pool_id_t stream_id)
{
    streams[stream_id - 1].common.id = 0;
}

/* === The other NFs and the AF ============================================= */

static int compare_params(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* With the parameters in alphabetical order: a hash has none */
static void keep_request(sent_t *sent, ogs_sbi_request_t *request)
{
    ogs_hash_index_t *hi;
    char uri[4096], *params[8];
    int i, num_of_param = 0;

    if (request->h.uri) {
        snprintf(uri, sizeof(uri), "%s", request->h.uri);
    } else {
        snprintf(uri, sizeof(uri), "%s/%s", request->h.service.name, request->h.api.version);
        for (i = 0; request->h.resource.component[i]; i++)
            snprintf(uri + strlen(uri), sizeof(uri) - strlen(uri), "/%s", request->h.resource.component[i]);
    }
    for (hi = ogs_hash_first(request->http.params); hi; hi = ogs_hash_next(hi)) {
        ogs_assert(num_of_param < OGS_ARRAY_SIZE(params));
        params[num_of_param++] = ogs_msprintf(
                "%s=%s", (const char *)ogs_hash_this_key(hi), (const char *)ogs_hash_this_val(hi));
    }
    qsort(params, num_of_param, sizeof(params[0]), compare_params);
    for (i = 0; i < num_of_param; i++) {
        snprintf(uri + strlen(uri), sizeof(uri) - strlen(uri), "%s%s", i ? "&" : "?", params[i]);
        ogs_free(params[i]);
    }

    sent->method = strdup(request->h.method);
    sent->uri = strdup(uri);
    keep(sent, &request->http);
}

static cJSON *factors_of(const ogs_sbi_discovery_option_t *option)
{
    cJSON *factors = cJSON_CreateObject();
    ogs_hash_t *hash = ogs_hash_make();
    ogs_hash_index_t *hi;

    ogs_sbi_discovery_option_set_mbs_params(option, hash, NULL);
    ogs_sbi_discovery_option_set_more_params(option, hash, NULL);
    for (hi = ogs_hash_first(hash); hi; hi = ogs_hash_next(hi)) {
        cJSON *value = cJSON_Parse(ogs_hash_this_val(hi));

        cJSON_AddItemToObject(factors, ogs_hash_this_key(hi), value ? value : cJSON_CreateString(ogs_hash_this_val(hi)));
    }
    ogs_sbi_http_hash_free(hash);
    if (option->num_of_snssais)
        cJSON_AddNumberToObject(factors, "sst", option->snssais[0].sst);
    if (option->dnn)
        cJSON_AddStringToObject(factors, "dnn", option->dnn);
    return factors;
}

int __wrap_ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact)
{
    sent_t *sent = &requests[num_of_request++];

    ogs_assert(num_of_request <= MAX_SENT);
    keep_request(sent, xact->request);
    sent->id = xact->id;
    if (xact->discovery_option->target_nf_instance_id)
        sent->target = strdup(xact->discovery_option->target_nf_instance_id);
    sent->factors = factors_of(xact->discovery_option);
    return OGS_OK;
}

bool __wrap_ogs_sbi_client_send_request(ogs_sbi_client_t *client, ogs_sbi_client_cb_f cb,
        ogs_sbi_request_t *request, void *data)
{
    sent_t *sent = &notifications[num_of_notification];

    ogs_assert(num_of_notification < MAX_SENT);
    keep_request(sent, request);
    sent->id = num_of_notification;
    sent->is_http1 = client->http_upgrade;
    CHECK(client->is_untrusted == client->http_upgrade);    /* An AF */
    CHECK(ogs_sbi_header_get(request->http.headers, OGS_SBI_USER_AGENT) &&
            !strcmp(ogs_sbi_header_get(request->http.headers, OGS_SBI_USER_AGENT), "NEF"));
    notification_cb[num_of_notification] = cb;
    notification_data[num_of_notification] = data;
    num_of_notification++;
    return true;
}

static sent_t *next_of(sent_t *list, int num)
{
    int i;

    for (i = 0; i < num; i++) {
        if (!list[i].is_seen) {
            list[i].is_seen = true;
            return &list[i];
        }
    }
    return NULL;
}

sent_t *next_request(void)
{
    return next_of(requests, num_of_request);
}

sent_t *next_request_to(const char *part)
{
    int i;

    for (i = 0; i < num_of_request; i++)
        if (!requests[i].is_seen)
            break;
    return i < num_of_request && strstr(requests[i].uri, part) ? next_request() : NULL;
}

sent_t *next_notification(void)
{
    return next_of(notifications, num_of_notification);
}

int num_of_unseen(void)
{
    int i, count = 0;

    for (i = 0; i < num_of_request; i++)
        if (!requests[i].is_seen) count++;
    for (i = 0; i < num_of_notification; i++)
        if (!notifications[i].is_seen) count++;
    return count;
}

/* JSON with quotation marks */
static char *quoted(const char *json)
{
    char *copy = strdup(json), *c;

    for (c = copy; *c; c++)
        if (*c == '\'') *c = '"';
    return copy;
}

static ogs_sbi_response_t *make_response(int status, const char *json, const char *location)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    response->status = status;
    if (location)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_LOCATION, location);
    if (json) {
        char *content = quoted(json);

        response->http.content = ogs_strdup(content);
        response->http.content_length = strlen(content);
        free(content);
    }
    return response;
}

static const char *next_binding;

void bind_next_answer(const char *binding)
{
    next_binding = binding;
}

void answer_from(sent_t *request, const char *nf_instance_id, int status, const char *json, const char *location)
{
    nef_event_t *e;
    ogs_sbi_xact_t *xact;

    CHECK(request != NULL);
    if (!request) return;

    xact = ogs_sbi_xact_find_by_id(request->id);
    if (xact && nf_instance_id) {
        ogs_free(xact->sbi_object->service_name_array[xact->service_name].nf_instance_id);
        xact->sbi_object->service_name_array[xact->service_name].nf_instance_id = ogs_strdup(nf_instance_id);
    }

    e = nef_event_new(OGS_EVENT_SBI_CLIENT);
    e->h.sbi.response = make_response(status, json, location);
    if (next_binding)
        ogs_sbi_header_set(e->h.sbi.response->http.headers, "3gpp-Sbi-Binding", next_binding);
    next_binding = NULL;
    e->h.sbi.response->h.method = ogs_strdup(request->method);
    e->h.sbi.response->h.uri = strstr(request->uri, "://") ?
        ogs_strdup(request->uri) : ogs_msprintf("http://127.0.0.4:7777/%s", request->uri);
    e->h.sbi.data = OGS_UINT_TO_POINTER(request->id);
    dispatch(e);
}

void answer(sent_t *request, int status, const char *json, const char *location)
{
    answer_from(request, NULL, status, json, location);
}

void answer_nothing(sent_t *request)
{
    nef_event_t *e;

    CHECK(request != NULL);
    if (!request) return;

    e = nef_event_new(OGS_EVENT_SBI_TIMER);
    e->h.timer_id = OGS_TIMER_SBI_CLIENT_WAIT;
    e->h.sbi.data = OGS_UINT_TO_POINTER(request->id);
    dispatch(e);
}

void af_answers(sent_t *notification, int status, const char *location)
{
    CHECK(notification != NULL);
    if (!notification) return;

    notification_cb[notification->id](status ? OGS_OK : OGS_ERROR,
            status ? make_response(status, NULL, location) : NULL, notification_data[notification->id]);
}

/* === Time ================================================================= */

static void run_queue(void)
{
    nef_event_t *e = NULL;

    while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK)
        dispatch(e);
}

void expire_timers(int msec)
{
    ogs_msleep(msec);
    ogs_timer_mgr_expire(ogs_app()->timer_mgr);
}

void run_timers(int msec)
{
    expire_timers(msec);
    run_queue();
}

const char *time_in(int msec)
{
    static char buf[OGS_SBI_RFC7231_DATE_LEN + 32];
    char *s = ogs_sbi_gmtime_string(ogs_time_now() + ogs_time_from_msec(msec));

    snprintf(buf, sizeof(buf), "%s", s);
    ogs_free(s);
    return buf;
}

/* === JSON ================================================================= */

static const cJSON *json_at(const cJSON *json, const char *pointer)
{
    char token[128];

    while (json && *pointer == '/') {
        size_t len = strcspn(++pointer, "/");

        snprintf(token, sizeof(token), "%.*s", (int)len, pointer);
        json = cJSON_IsArray(json) ? cJSON_GetArrayItem(json, atoi(token)) :
            cJSON_GetObjectItemCaseSensitive(json, token);
        pointer += len;
    }
    return json;
}

bool has(const sent_t *sent, const char *pointer, const char *json)
{
    const cJSON *value = sent ? json_at(sent->json, pointer) : NULL;
    cJSON *expected;
    char *copy;
    bool rc;

    if (!json) return sent && !value;

    copy = quoted(json);
    expected = cJSON_Parse(copy);
    ogs_assert(expected);
    rc = value && cJSON_Compare(value, expected, true);
    if (!rc) {
        char *got = value ? cJSON_PrintUnformatted(value) :
            sent && sent->json ? cJSON_PrintUnformatted(sent->json) : NULL;

        fprintf(stderr, "  %s: %s\n  not %s\n", pointer, got ? got : "nothing", copy);
        ogs_free(got);
    }
    cJSON_Delete(expected);
    free(copy);
    return rc;
}

const char *string_at(const sent_t *sent, const char *pointer)
{
    const cJSON *value = sent ? json_at(sent->json, pointer) : NULL;

    return cJSON_IsString(value) ? value->valuestring : "";
}

const char *fmt(const char *format, ...)
{
    static char buf[8][4096];
    static int next;
    va_list ap;

    next = (next + 1) % 8;
    va_start(ap, format);
    vsnprintf(buf[next], sizeof(buf[next]), format, ap);
    va_end(ap);
    return buf[next];
}

/* === The NEF ============================================================== */

static const char base_config[] =
    "logger:\n"
    "  level: fatal\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
    "nef:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.21\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.201:7777\n"
    "  northbound:\n"
    "    server:\n"
    "      - address: 127.0.0.22\n"
    "        port: 7777\n"
    "        advertise: 127.0.0.122:7777\n";

void fixture_setup(const char *extra_config)
{
    char dir[] = "/tmp/nef-test-XXXXXX";
    static char path[64];
    const char *argv[] = { "nef-test", "-c", path, NULL };
    FILE *fp;

    ogs_assert(mkdtemp(dir));
    snprintf(path, sizeof(path), "%s/nef.yaml", dir);
    fp = fopen(path, "w");
    ogs_assert(fp);
    fputs(base_config, fp);
    if (extra_config) fputs(extra_config, fp);
    fclose(fp);

    ogs_assert(ogs_app_initialize(NULL, path, argv) == OGS_OK);
    unlink(path);
    rmdir(dir);

    ogs_assert(ogs_app_parse_local_conf("nef") == OGS_OK);
    ogs_sbi_context_init(OpenAPI_nf_type_NEF);
    nef_context_init();
    ogs_assert(ogs_sbi_context_parse_config("nef", "nrf", "scp") == OGS_OK);
    ogs_assert(nef_context_parse_config() == OGS_OK);
    ogs_assert(nef_sbi_open() == OGS_OK);

    ogs_fsm_init(&nef_sm, nef_state_initial, nef_state_final, 0);
}

/* So that what the core library reports at the end is of the NEF */
static void free_json(sent_t *list)
{
    int i;

    for (i = 0; i < MAX_SENT; i++) {
        cJSON_Delete(list[i].json);
        list[i].json = NULL;
    }
}

void fixture_teardown(void)
{
    free_json(responses);
    free_json(requests);
    free_json(notifications);

    ogs_fsm_fini(&nef_sm, 0);
    nef_context_final();
    ogs_sbi_context_final();
    ogs_app_terminate();
}

void dispatch(nef_event_t *e)
{
    ogs_fsm_dispatch(&nef_sm, e);
    ogs_event_free(e);
}

static ogs_pool_id_t give(ogs_sbi_server_t *server, const char *method, const char *uri, const char *content_type,
        const char *content)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    nef_event_t *e = nef_event_new(OGS_EVENT_SBI_SERVER);
    fake_stream_t *stream = &streams[num_of_stream++];

    ogs_assert(num_of_stream <= MAX_SENT);
    stream->common.id = num_of_stream;
    stream->common.server = server;

    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup(uri);
    /* the names of HTTP/2 are in lower case */
    if (content_type)
        ogs_sbi_header_set(request->http.headers,
                server->interface ? OGS_SBI_CONTENT_TYPE : "content-type", content_type);
    if (server->interface && af_accept)
        ogs_sbi_header_set(request->http.headers, "accept", af_accept);
    if (af_authorization)
        ogs_sbi_header_set(request->http.headers, "authorization", af_authorization);
    if (content) {
        char *copy = quoted(content);

        request->http.content = ogs_strdup(copy);
        request->http.content_length = strlen(copy);
        free(copy);
    }

    e->h.sbi.request = request;
    e->h.sbi.data = OGS_UINT_TO_POINTER(stream->common.id);
    dispatch(e);
    ogs_sbi_request_free(request);

    return stream->common.id;
}

ogs_pool_id_t give_request(const char *method, const char *uri, const char *content_type, const char *content)
{
    return give(ogs_sbi_server_first(), method, uri, content_type, content);
}

ogs_pool_id_t af_sends(const char *method, const char *path, const char *content)
{
    /* the first one is the peer that has the HTTP/1.1 connections */
    return give(ogs_sbi_server_first_by_interface(OGS_SBI_INTERFACE_NAME_NORTHBOUND), method, path,
            strcmp(method, "PATCH") ? "application/json" :
                content && content[0] == '[' ? "application/json-patch+json" : "application/merge-patch+json",
            content);
}
