/*
 * The harness of the unit tests of the rows of the NEF (board 84), see nef-rows-harness.h.
 */

#include "nef-rows-harness.h"

int checks, failures;

rows_answer_t sent;
rows_out_t out;
rows_peer_t peer;

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n"
    "nef:\n"
    "  external_areas:\n"
    "    - name: Geneva\n"
    "      civic:\n"
    "        country: CH\n"
    "        A1: GE\n"
    "      box:\n"
    "        min_lat: 46.10\n"
    "        max_lat: 46.40\n"
    "        min_lon: 5.95\n"
    "        max_lon: 6.30\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 999\n"
    "            mnc: 70\n"
    "          tac: 1\n"
    "      ncgi:\n"
    "        - plmn_id:\n"
    "            mcc: 999\n"
    "            mnc: 70\n"
    "          tac: 1\n"
    "          nr_cell_id: 00000001A\n"
    "    - name: Vaud\n"
    "      civic:\n"
    "        country: CH\n"
    "        A1: VD\n"
    "      box:\n"
    "        min_lat: 46.30\n"
    "        max_lat: 46.90\n"
    "        min_lon: 6.10\n"
    "        max_lon: 7.20\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 999\n"
    "            mnc: 70\n"
    "          tac: 2\n"
    "  group_msg_delivery:\n"
    "    service_id_prefix: \"urn:example:group:\"\n"
    "    service_class: urn:example:class\n"
    "    service_name: Group messages\n"
    "    service_language: en\n"
    "    service_announcement_modes:\n"
    "      - PASSED_BACK\n"
    "    max_content_bit_rate: 1 Mbps\n"
    "    object_server:\n"
    "      address: 127.77.0.17\n"
    "      port: 7778\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.16\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.10:7777\n";

int rows_setup(void)
{
    const char *tmp = getenv("TMPDIR");
    char dir[256], path[300];
    FILE *fp;
    const char *argv[] = { "nef", "-c", path, NULL };

    snprintf(dir, sizeof(dir), "%s/nef-rows-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/nef.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("nef") != OGS_OK) return OGS_ERROR;
    ogs_sbi_context_init(OpenAPI_nf_type_NEF);
    nef_context_init();
    if (ogs_sbi_context_parse_config("nef", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (nef_context_parse_config() != OGS_OK) return OGS_ERROR;
    nef_sbi_build_nf_instance();
    return OGS_OK;
}

void rows_teardown(void)
{
    rows_clear();
    rows_af_clear();
    nef_context_final();
}

static void set(char **dst, const char *value)
{
    if (*dst)
        ogs_free(*dst);
    *dst = value ? ogs_strdup(value) : NULL;
}

void rows_clear_answer(void)
{
    set(&sent.content_type, NULL);
    set(&sent.location, NULL);
    set(&sent.body, NULL);
    set(&sent.title, NULL);
    set(&sent.detail, NULL);
    set(&sent.cause, NULL);
    memset(&sent, 0, sizeof(sent));
}

void rows_clear_out(void)
{
    set(&out.area, NULL);
    set(&out.target_nf, NULL);
    set(&out.method, NULL);
    set(&out.service_name, NULL);
    set(&out.version, NULL);
    set(&out.res0, NULL);
    set(&out.res1, NULL);
    set(&out.res2, NULL);
    set(&out.content_type, NULL);
    set(&out.body, NULL);
    set(&out.routing_binding, NULL);
    set(&out.query, NULL);
    memset(&out, 0, sizeof(out));
}

void rows_clear_peer(void)
{
    set(&peer.method, NULL);
    set(&peer.uri, NULL);
    set(&peer.content_type, NULL);
    set(&peer.body, NULL);
    memset(&peer, 0, sizeof(peer));
}

void rows_clear(void)
{
    rows_clear_answer();
    rows_clear_out();
    rows_clear_peer();
}

void rows_af_clear(void)
{
    nef_af_t *af = NULL, *next = NULL;

    ogs_list_for_each_safe(&nef_self()->af_list, next, af) {
        ogs_list_remove(&nef_self()->af_list, af);
        ogs_free(af->id);
        ogs_free(af);
    }
}

bool rows_has(const char *text, const char *part)
{
    return text && strstr(text, part) != NULL;
}

const char *rows_json_string(const char *text, const char *name)
{
    static char buffer[1024];
    cJSON *doc = text ? cJSON_Parse(text) : NULL, *member = cJSON_GetObjectItemCaseSensitive(doc, name);
    const char *value = NULL;

    if (cJSON_IsString(member)) {
        snprintf(buffer, sizeof(buffer), "%s", member->valuestring);
        value = buffer;
    }
    cJSON_Delete(doc);

    return value;
}

/* ---------------------------------------------------------------- the wraps */

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
bool __wrap_ogs_sbi_server_send_invalid_param(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause, const char *pointer, const char *reason);
ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream);
char *__wrap_ogs_sbi_server_uri(ogs_sbi_server_t *server, ogs_sbi_header_t *h);
int __wrap_nef_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data), nef_res_t *res, ogs_sbi_stream_t *stream, void *data);
int __wrap_nef_sbi_discover_for_area(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data), nef_res_t *res, ogs_sbi_stream_t *stream, void *data,
        const char *area_text);
ogs_sbi_client_t *__wrap_ogs_sbi_client_find_or_add_by_uri(const char *uri);
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request,
        void *data);
ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *location = response->http.headers ?
        ogs_hash_get(response->http.headers, OGS_SBI_LOCATION, OGS_HASH_KEY_STRING) : NULL;
    const char *type = response->http.headers ?
        ogs_hash_get(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_HASH_KEY_STRING) : NULL;
    int answers = sent.answers + 1;

    (void)stream;
    rows_clear_answer();
    sent.answers = answers;
    sent.status = response->status;
    sent.location = location ? ogs_strdup(location) : NULL;
    sent.content_type = type ? ogs_strdup(type) : NULL;
    sent.body = response->http.content ? ogs_strndup(response->http.content, response->http.content_length) : NULL;
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    int answers = sent.answers + 1;

    (void)stream;
    (void)message;
    rows_clear_answer();
    sent.answers = answers;
    sent.status = status;
    sent.error = true;
    sent.title = title ? ogs_strdup(title) : NULL;
    sent.detail = detail ? ogs_strdup(detail) : NULL;
    sent.cause = cause ? ogs_strdup(cause) : NULL;
    return true;
}

bool __wrap_ogs_sbi_server_send_invalid_param(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause, const char *pointer, const char *reason)
{
    (void)pointer;
    (void)reason;
    return __wrap_ogs_sbi_server_send_error(stream, status, message, title, detail, cause);
}

static ogs_sbi_server_t fake_server;

ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream)
{
    (void)stream;
    return &fake_server;
}

char *__wrap_ogs_sbi_server_uri(ogs_sbi_server_t *server, ogs_sbi_header_t *h)
{
    int i;
    char *uri = ogs_msprintf("http://nef.test/%s/%s", h->service.name, h->api.version);

    (void)server;
    for (i = 0; i < OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT && h->resource.component[i]; i++) {
        char *next = ogs_msprintf("%s/%s", uri, h->resource.component[i]);

        ogs_free(uri);
        uri = next;
    }
    return uri;
}

/* The request of the NEF to a producer is built where the NEF has it on its stack: what is of it for the test is kept */
static void keep_request(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data), nef_res_t *res, void *data, const char *area_text)
{
    ogs_sbi_request_t *request = build(res, data);
    int requests = out.requests + 1;
    const char *type = NULL, *binding = NULL;
    char *query = NULL;
    ogs_hash_index_t *hi = NULL;

    ogs_assert(request);
    rows_clear_out();
    out.requests = requests;
    out.service = service_name;
    out.res = res;
    out.data = data;
    if (area_text) {
        out.for_area = true;
        out.area = ogs_strdup(area_text);
    }
    if (discovery_option) {
        out.features = discovery_option->supported_features;
        out.target_nf = discovery_option->target_nf_instance_id ? ogs_strdup(discovery_option->target_nf_instance_id) : NULL;
        ogs_sbi_discovery_option_free(discovery_option);
    }
    out.method = ogs_strdup(request->h.method);
    out.service_name = request->h.service.name ? ogs_strdup(request->h.service.name) : NULL;
    out.version = request->h.api.version ? ogs_strdup(request->h.api.version) : NULL;
    out.res0 = request->h.resource.component[0] ? ogs_strdup(request->h.resource.component[0]) : NULL;
    out.res1 = request->h.resource.component[1] ? ogs_strdup(request->h.resource.component[1]) : NULL;
    out.res2 = request->h.resource.component[2] ? ogs_strdup(request->h.resource.component[2]) : NULL;
    type = ogs_sbi_header_get(request->http.headers, OGS_SBI_CONTENT_TYPE);
    out.content_type = type ? ogs_strdup(type) : NULL;
    binding = ogs_sbi_header_get(request->http.headers, OGS_SBI_CUSTOM_ROUTING_BINDING);
    out.routing_binding = binding ? ogs_strdup(binding) : NULL;
    out.body = request->http.content ? ogs_strndup(request->http.content, request->http.content_length) : NULL;
    for (hi = request->http.params ? ogs_hash_first(request->http.params) : NULL; hi; hi = ogs_hash_next(hi)) {
        char *next = ogs_msprintf("%s%s%s=%s", query ? query : "", query ? "&" : "", (const char *)ogs_hash_this_key(hi),
                (const char *)ogs_hash_this_val(hi));

        if (query)
            ogs_free(query);
        query = next;
    }
    out.query = query;
    ogs_sbi_request_free(request);
}

int __wrap_nef_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data), nef_res_t *res, ogs_sbi_stream_t *stream, void *data)
{
    (void)stream;
    keep_request(service_name, discovery_option, build, res, data, NULL);
    return OGS_OK;
}

int __wrap_nef_sbi_discover_for_area(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data), nef_res_t *res, ogs_sbi_stream_t *stream, void *data,
        const char *area_text)
{
    (void)stream;
    keep_request(service_name, discovery_option, build, res, data, area_text);
    return OGS_OK;
}

static int dummy_client;

ogs_sbi_client_t *__wrap_ogs_sbi_client_find_or_add_by_uri(const char *uri)
{
    (void)uri;
    return (ogs_sbi_client_t *)&dummy_client;       /* never read: the sending is caught */
}

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request,
        void *data)
{
    const char *type = ogs_sbi_header_get(request->http.headers, OGS_SBI_CONTENT_TYPE);
    int requests = peer.requests + 1;

    (void)client;
    rows_clear_peer();
    peer.requests = requests;
    peer.method = ogs_strdup(request->h.method);
    peer.uri = ogs_strdup(request->h.uri);
    peer.content_type = type ? ogs_strdup(type) : NULL;
    peer.body = request->http.content ? ogs_strndup(request->http.content, request->http.content_length) : NULL;
    peer.cb = client_cb;
    peer.data = data;
    return true;
}

static int stream_dummy;

ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream)
{
    (void)stream;
    return 7;
}

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    return id == 7 ? (void *)&stream_dummy : NULL;
}

ogs_sbi_stream_t *rows_stream(void)
{
    return (ogs_sbi_stream_t *)&stream_dummy;      /* never read: the sending is caught */
}

/* ---------------------------------------------------------------- the AF and the producers */

void rows_af_request(rows_request_f handler, const char *service, const char *method, const char *seg0, const char *seg1,
        const char *seg2, const char *body)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    char *uri = ogs_msprintf("/%s/v1/%s%s%s%s%s", service, seg0, seg1 ? "/" : "", seg1 ? seg1 : "", seg2 ? "/" : "",
            seg2 ? seg2 : "");

    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = uri;
    if (body) {
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)method;
    message.h.uri = request->h.uri;
    message.h.service.name = (char *)service;
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)seg0;
    message.h.resource.component[1] = (char *)seg1;
    message.h.resource.component[2] = (char *)seg2;
    rows_clear_answer();
    handler(rows_stream(), &message, request);
    ogs_sbi_request_free(request);
}

const char *rows_answer_binding = NULL;

void rows_producer_answers(rows_response_f handler, nef_res_t *res, const char *method, int status, const char *location,
        const char *body)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    ogs_assert(response);
    ogs_assert(res);
    response->status = status;
    response->h.method = ogs_strdup(method);
    if (location)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_LOCATION, location);
    if (rows_answer_binding)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CUSTOM_BINDING, rows_answer_binding);
    if (body) {
        response->http.content = ogs_strdup(body);
        response->http.content_length = strlen(body);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }
    rows_clear_answer();
    handler(res, rows_stream(), response);
    ogs_sbi_response_free(response);
}

void rows_producer_answers_last(rows_response_f handler, int status, const char *location, const char *body)
{
    char *method = out.method ? ogs_strdup(out.method) : NULL;
    nef_res_t *res = out.res;

    ogs_assert(method);
    rows_producer_answers(handler, res, method, status, location, body);
    ogs_free(method);
}

void rows_notification(rows_request_f handler, const char *resource, const char *id, const char *body)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    ogs_assert(request);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->http.content = ogs_strdup(body);
    request->http.content_length = strlen(body);
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)NEF_CALLBACK_API_NAME;
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)resource;
    message.h.resource.component[1] = (char *)id;
    rows_clear_answer();
    handler(rows_stream(), &message, request);
    ogs_sbi_request_free(request);
}
