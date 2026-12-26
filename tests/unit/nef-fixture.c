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

#define MAX_SENT 256

static ogs_fsm_t nef_sm;

typedef struct fake_stream_s {
    ogs_sbi_stream_common_t common;     /* must be first */
} fake_stream_t;

static fake_stream_t streams[MAX_SENT];
static int num_of_stream;
static sent_t responses[MAX_SENT];

/* === The SBI server and its streams ======================================= */

static bool fake_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);

static const ogs_sbi_server_actions_t fake_actions = { .send_response = fake_send_response };

int __wrap_ogs_sbi_server_start_all(int (*cb)(ogs_sbi_request_t *request, void *data))
{
    ogs_sbi_server_t *server;

    ogs_list_for_each(&ogs_sbi_self()->server_list, server)
        server->actions = &fake_actions;
    return OGS_OK;
}

void __wrap_ogs_sbi_server_stop_all(void)
{
}

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    return id >= 1 && id <= num_of_stream ? &streams[id - 1] : NULL;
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
    sent->content_type = header_dup(http->headers, OGS_SBI_CONTENT_TYPE);
    sent->location = header_dup(http->headers, OGS_SBI_LOCATION);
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
    "        - uri: http://127.0.0.201:7777\n";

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

void fixture_teardown(void)
{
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

ogs_pool_id_t give_request(const char *method, const char *uri, const char *content_type, const char *content)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    nef_event_t *e = nef_event_new(OGS_EVENT_SBI_SERVER);
    fake_stream_t *stream = &streams[num_of_stream++];

    ogs_assert(num_of_stream <= MAX_SENT);
    stream->common.id = num_of_stream;
    stream->common.server = ogs_sbi_server_first();

    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup(uri);
    if (content_type)
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, content_type);
    if (content) {
        request->http.content = ogs_strdup(content);
        request->http.content_length = strlen(content);
    }

    e->h.sbi.request = request;
    e->h.sbi.data = OGS_UINT_TO_POINTER(stream->common.id);
    dispatch(e);
    ogs_sbi_request_free(request);

    return stream->common.id;
}
