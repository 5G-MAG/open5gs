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

#include "northbound.h"
#include "af-token.h"
#include "group-msg.h"
#include "mbs-session.h"
#include "mbsf.h"

/* The notifications of the other NFs */
static const nef_route_t callback_routes[] = {
    { OGS_SBI_HTTP_METHOD_POST, NEF_CALLBACK_MBS_SESSION_STATUS "/{}",
        nef_handle_mbs_session_status, NEF_RESOURCE_MBS_SESSION_SUBSCRIPTION,
        .content_type = OGS_SBI_CONTENT_JSON_TYPE,
        .schema = &nef_schema_mbs_session_status_notify },
    { OGS_SBI_HTTP_METHOD_POST, NEF_CALLBACK_INGEST_STATUS "/{}",
        nef_handle_ingest_status, NEF_RESOURCE_INGEST_SUBSCRIPTION,
        .content_type = OGS_SBI_CONTENT_JSON_TYPE,
        .schema = &nef_schema_ingest_notification },
    { OGS_SBI_HTTP_METHOD_POST, NEF_CALLBACK_GROUP_MSG_STATUS "/{}",
        nef_handle_group_msg_status, NEF_RESOURCE_GROUP_MESSAGE,
        .content_type = OGS_SBI_CONTENT_JSON_TYPE,
        .schema = &nef_schema_ingest_notification },
    { NULL },
};

static const nef_api_t nef_callback_api = {
    .name = NEF_CALLBACK_API_NAME,
    .routes = callback_routes,
};

static const nef_api_t *const nef_apis[] = {
    &nef_api_mbs_tmgi,
    &nef_api_mbs_session,
    &nef_api_mbs_user_service,
    &nef_api_mbs_ingest,
    &nef_api_group_msg,
    &nef_api_group_msg_file,
    &nef_api_iptv,
    &nef_callback_api,
};

static bool is_enabled(const nef_api_t *api);
static ogs_sbi_server_t *server_of(ogs_pool_id_t stream_id);
static const char *first_segment(const char *uri, size_t *len);
static bool path_matches(const char *path, char *const *component,
        const char **variable, const char **af_id);
static void refuse_method(nef_txn_t *txn, const nef_api_t *api,
        const nef_route_t *same_path, const char *method);
static const char *header_of(ogs_hash_t *headers, const char *name);
static bool accepts_json(ogs_hash_t *headers);
static bool read_body(nef_txn_t *txn, ogs_sbi_request_t *request);
static bool af_is_authorized(const nef_txn_t *txn, const char *af_id);
static bool is_visible(const nef_txn_t *txn, const nef_resource_t *resource);

bool nef_northbound_handles(const char *uri)
{
    size_t len;
    const char *name = first_segment(uri, &len);
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(nef_apis); i++)
        if (strlen(nef_apis[i]->name) == len &&
            !strncmp(nef_apis[i]->name, name, len))
            return true;

    return false;
}

static const char *first_segment(const char *uri, size_t *len)
{
    const char *path = strstr(uri, "://");

    path = path ? strchr(path + 3, '/') : uri;
    if (path && *path == '/') path++;
    if (!path) path = "";

    *len = strcspn(path, "/?");
    return path;
}

void nef_northbound_handle_request(
        ogs_pool_id_t stream_id, ogs_sbi_request_t *request)
{
    const nef_api_t *api = NULL;
    const nef_route_t *route = NULL, *same_path = NULL;
    const char *variable = NULL, *af_id = NULL;
    ogs_sbi_message_t message;
    nef_resource_t *resource = NULL;
    nef_txn_t *txn = NULL;
    int i;

    ogs_assert(request);

    txn = nef_txn_add(stream_id);
    if (!txn) {
        ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(stream_id);

        ogs_assert(stream);
        ogs_assert(true == ogs_sbi_server_send_error(stream,
                OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, NULL,
                "Too many requests in progress", NULL, NULL));
        return;
    }

    if (ogs_sbi_parse_header(&message, &request->h) != OGS_OK) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "INVALID_API", "The URI has no API version");
        return;
    }

    for (i = 0; i < OGS_ARRAY_SIZE(nef_apis); i++)
        if (!strcmp(nef_apis[i]->name, message.h.service.name))
            api = nef_apis[i];
    if (!api || !is_enabled(api) ||
        (!api->service_name && !api->is_public &&
         server_of(stream_id)->interface) ||
        strcmp(message.h.api.version, OGS_SBI_API_V1) != 0) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "INVALID_API", "The API or its version is not supported");
        return;
    }

    if (!nef_af_token_authorize(txn, request, api, server_of(stream_id)))
        return;

    for (route = api->routes; route->method; route++) {
        if (same_path ? strcmp(route->path, same_path->path) != 0 :
                !path_matches(route->path,
                    message.h.resource.component, &variable, &af_id))
            continue;
        same_path = route;
        if (!strcmp(route->method, message.h.method))
            break;
    }
    if (!route->method) {
        refuse_method(txn, api, same_path, message.h.method);
        return;
    }

    txn->api = api;
    txn->route = route;
    if (variable)
        txn->variable = ogs_strdup(variable);
    if (af_id)
        txn->af_id = ogs_strdup(af_id);

    if (route->type && variable) {
        resource = nef_resource_find(route->type, variable);
        if (resource ? af_id && strcmp(resource->af_id, af_id) != 0 :
                !route->recover) {
            nef_resource_not_found(txn, route->type);
            return;
        }
        if (resource && !is_visible(txn, resource)) {
            nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN, NULL,
                    "The resource is of another AF");
            return;
        }
        if (resource) {
            txn->has_features = resource->has_features;
            txn->features = resource->features;
        }
    }

    if (!strcmp(route->method, OGS_SBI_HTTP_METHOD_GET) &&
        !route->content_type && !accepts_json(request->http.headers)) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_NOT_ACCEPTABLE, NULL,
                "The response can only be application/json");
        return;
    }

    if (!read_body(txn, request))
        return;

    if (resource)
        nef_resource_lock(resource, txn, route->handler);
    else if (route->type && variable)
        route->recover(txn);
    else
        route->handler(txn);
}

static bool path_matches(const char *path, char *const *component,
        const char **variable, const char **af_id)
{
    const char *found = NULL, *found_af_id = NULL;
    int i;

    for (i = 0; *path; i++) {
        size_t len = strcspn(path, "/");

        if (i == OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT || !component[i])
            return false;
        if (len == 2 && !strncmp(path, "{}", 2))
            found = component[i];
        else if (len == strlen(NEF_AF_ID) && !strncmp(path, NEF_AF_ID, len))
            found_af_id = component[i];
        else if (strlen(component[i]) != len ||
                strncmp(path, component[i], len) != 0)
            return false;

        path += len;
        if (*path == '/') path++;
    }
    if (i < OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT && component[i])
        return false;

    *variable = found;
    *af_id = found_af_id;
    return true;
}

/*
 * TS 29.500 V19.7.1 clause 5.2.7.2: “If the NF supports the HTTP method for several resources in the API, but not for the target resource of a given HTTP request, the NF shall reject the request with the HTTP status code "405 Method Not Allowed" and shall include in the response an Allow header field containing the supported method(s) for that resource.”
 */
static void refuse_method(nef_txn_t *txn, const nef_api_t *api,
        const nef_route_t *same_path, const char *method)
{
    const nef_route_t *route = NULL;
    ogs_sbi_stream_t *stream = NULL;
    ogs_sbi_message_t message;
    char allow[64] = "";
    bool is_supported = false;

    if (!same_path) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                "RESOURCE_URI_STRUCTURE_NOT_FOUND", NULL);
        return;
    }

    for (route = api->routes; route->method; route++) {
        if (!strcmp(route->method, method))
            is_supported = true;
        if (!strcmp(route->path, same_path->path))
            ogs_snprintf(allow + strlen(allow), sizeof(allow) - strlen(allow),
                    "%s%s", *allow ? ", " : "", route->method);
    }

    if (!is_supported) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED, NULL,
                "No resource of the API supports the method");
        return;
    }

    stream = ogs_sbi_stream_find_by_id(txn->stream_id);
    ogs_assert(stream);
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)method;
    ogs_assert(true ==
        ogs_sbi_server_send_method_not_allowed(stream, &message, allow));
    nef_txn_remove(txn);
}

/* As the client wrote its name: in HTTP/2, in lower case */
static const char *header_of(ogs_hash_t *headers, const char *name)
{
    ogs_hash_index_t *hi = NULL;

    for (hi = ogs_hash_first(headers); hi; hi = ogs_hash_next(hi))
        if (!ogs_strcasecmp(ogs_hash_this_key(hi), name))
            return ogs_hash_this_val(hi);

    return NULL;
}

static bool accepts_json(ogs_hash_t *headers)
{
    const char *accept = header_of(headers, OGS_SBI_ACCEPT);

    return !accept || strstr(accept, OGS_SBI_CONTENT_JSON_TYPE) ||
        strstr(accept, "application/*") || strstr(accept, "*/*");
}

/* Its form and what all the APIs have in common; false if it is refused */
static bool read_body(nef_txn_t *txn, ogs_sbi_request_t *request)
{
    const nef_route_t *route = txn->route;
    const char *content_type = NULL, *features = NULL, *af_id = txn->af_id;
    nef_schema_error_t error;

    if (route->schema) {
        content_type = header_of(
                request->http.headers, OGS_SBI_CONTENT_TYPE);
        if (!content_type ||
            strncmp(content_type, route->content_type,
                strlen(route->content_type)) != 0 ||
            !strchr("; ", content_type[strlen(route->content_type)])) {
            nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE,
                    NULL, route->content_type);
            return false;
        }

        if (request->http.content)
            txn->body = cJSON_ParseWithLength(
                    request->http.content, request->http.content_length);
        if (!txn->body) {
            nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    "INVALID_MSG_FORMAT", "The body is not JSON");
            return false;
        }

        if (!nef_schema_check(route->schema, txn->body, &error)) {
            nef_txn_fail_schema(txn, &error);
            return false;
        }

        if (cJSON_IsObject(txn->body)) {
            features = nef_json_string(txn->body, "suppFeat");
            if (!af_id)
                af_id = nef_json_string(txn->body, "afId");
        }
        /* the ones of a resource were negotiated when it was created */
        if (features && !txn->variable) {
            /* the last digits have the first features: TS 29.571 */
            size_t len = strlen(features);

            txn->has_features = true;
            txn->features = txn->api->features &
                strtoull(len > 16 ? features + len - 16 : features, NULL, 16);
        }
    }

    if (txn->client_id && af_id && strcmp(af_id, txn->client_id) != 0) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN, NULL,
                "The access token is of another AF");
        return false;
    }
    if (!af_id)
        af_id = txn->client_id;

    if (txn->api->service_name && !af_is_authorized(txn, af_id)) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN, NULL,
                "The AF is not authorized to use the API");
        return false;
    }

    return true;
}

/*
 * [Implementation-defined] Jaime (UPV): the AFs that may use each API are the ones of the configuration, all of them if
 * it has none. An API whose requests do not tell the AF is open if some AF of the configuration may use it.
 */
static bool af_is_authorized(const nef_txn_t *txn, const char *af_id)
{
    const char *service_name = NULL;
    const cJSON *af = NULL;

    /* the owner of a resource is the one that knows its URI */
    if (txn->variable) return true;
    if (!nef_self()->af_list) return true;

    service_name = OpenAPI_service_name_ToString(txn->api->service_name);
    cJSON_ArrayForEach(af, nef_self()->af_list) {
        const cJSON *allowed = cJSON_GetObjectItemCaseSensitive(
                af, "service_name");
        const cJSON *item = NULL;

        if (af_id && strcmp(nef_json_string(af, "id"), af_id) != 0)
            continue;
        if (!allowed)
            return true;
        if (cJSON_IsString(allowed) &&
            !strcmp(allowed->valuestring, service_name))
            return true;
        cJSON_ArrayForEach(item, allowed)
            if (cJSON_IsString(item) &&
                !strcmp(item->valuestring, service_name))
                return true;
    }

    return false;
}

/* An AF with an access token only has its resources */
static bool is_visible(const nef_txn_t *txn, const nef_resource_t *resource)
{
    const char *owner = resource->af_id ? resource->af_id : resource->client_id;

    return !txn->client_id || !owner || !strcmp(owner, txn->client_id);
}

/* === Registration ========================================================= */

static bool is_enabled(const nef_api_t *api)
{
    return !api->service_name ||
        ogs_sbi_nf_service_is_available(api->service_name);
}

/*
 * TS 29.122 V19.8.0 clause 5.2.7 keeps their features out of the NRF; the services have a name in it by TS 29.510 V19.8.0 clause 6.1.6.3.11.
 */
void nef_northbound_register(ogs_sbi_nf_instance_t *nf_instance)
{
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(nef_apis); i++) {
        ogs_sbi_nf_service_t *service = NULL;

        if (!nef_apis[i]->service_name || !is_enabled(nef_apis[i]))
            continue;

        service = ogs_sbi_nf_service_build_default(
                nf_instance, nef_apis[i]->service_name);
        ogs_assert(service);
        ogs_sbi_nf_service_add_version(
                service, OGS_SBI_API_V1, nef_apis[i]->version, NULL);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_AF);
    }
}

/* === What the APIs share ================================================== */

cJSON *nef_features_to_json(uint64_t features)
{
    char buf[17];

    ogs_snprintf(buf, sizeof(buf), "%llx", (unsigned long long)features);
    return cJSON_CreateString(buf);
}

void nef_add_features(const nef_txn_t *txn, cJSON *json)
{
    if (txn->has_features)
        nef_json_set(json, "suppFeat", nef_features_to_json(txn->features));
}

static char *resource_uri(ogs_sbi_server_t *server,
        const char *api_name, const char *path, const char *ref)
{
    ogs_sbi_header_t h;
    char *path_ref = NULL, *uri = NULL;

    if (ref)
        path_ref = ogs_msprintf("%s/%s", path, ref);

    memset(&h, 0, sizeof(h));
    h.service.name = (char *)api_name;
    h.api.version = (char *)OGS_SBI_API_V1;
    h.resource.component[0] = path_ref ? path_ref : (char *)path;

    uri = ogs_sbi_server_uri(server, &h);
    ogs_assert(uri);
    ogs_free(path_ref);

    return uri;
}

char *nef_resource_uri(ogs_pool_id_t stream_id,
        const char *api_name, const char *path, const char *ref)
{
    return resource_uri(server_of(stream_id), api_name, path, ref);
}

/* The server whose address and scheme the client knows */
static ogs_sbi_server_t *server_of(ogs_pool_id_t stream_id)
{
    ogs_sbi_stream_t *stream = NULL;
    ogs_sbi_server_t *server = NULL, *front = NULL;

    if (stream_id >= OGS_MIN_POOL_ID && stream_id <= OGS_MAX_POOL_ID)
        stream = ogs_sbi_stream_find_by_id(stream_id);
    if (!stream)
        return ogs_sbi_server_first();

    server = ogs_sbi_server_from_stream(stream);
    /* the HTTP/1.1 connections come through the HTTP/2 server */
    ogs_list_for_each(&ogs_sbi_self()->server_list, front)
        if (front->h1_peer == server)
            return front;

    return server;
}

char *nef_callback_uri(const char *path, const char *ref)
{
    return resource_uri(
            ogs_sbi_server_first(), NEF_CALLBACK_API_NAME, path, ref);
}

void nef_handle_get(nef_txn_t *txn)
{
    nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_OK,
            cJSON_Duplicate(txn->resource->body, true));
}

void nef_respond_collection(nef_txn_t *txn, nef_resource_type_e type)
{
    cJSON *collection = cJSON_CreateArray();
    nef_resource_t *resource = NULL;

    ogs_assert(collection);
    for (resource = nef_resource_first(type); resource;
            resource = nef_resource_next(resource))
        if (resource->body && is_visible(txn, resource))
            cJSON_AddItemToArray(
                    collection, cJSON_Duplicate(resource->body, true));

    nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_OK, collection);
}

int nef_failure_from_answer(const nef_answer_t *answer,
        const nef_cause_t *causes, cJSON **problem)
{
    const char *cause = nef_json_string(answer->json, "cause");
    int status;

    ogs_warn("Failure of another NF [%d:%s:%s]", answer->status,
            cause ? cause : "",
            nef_json_string(answer->json, "detail") ?
                nef_json_string(answer->json, "detail") : "");

    for (; cause && causes && causes->upstream; causes++) {
        if (!strcmp(causes->upstream, cause)) {
            *problem = nef_problem(causes->status, causes->cause, NULL);
            return causes->status;
        }
    }

    cause = NULL;
    switch (answer->status) {
    case OGS_SBI_HTTP_STATUS_BAD_REQUEST:
        status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        cause = "UNSPECIFIED_MSG_FAILURE";
        break;
    case OGS_SBI_HTTP_STATUS_FORBIDDEN:
    case OGS_SBI_HTTP_STATUS_NOT_FOUND:
        status = answer->status;
        break;
    case OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS:
    case OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE:
        status = OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE;
        break;
    /*
     * TS 29.500 V19.7.1 clause 6.10.8.2: “the SCP shall return a HTTP 504 Gateway Timeout response including the "problemDetails" with the "cause" attribute set to "TARGET_NF_NOT_REACHABLE"”
     */
    case OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT:
    case 0:
        status = OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT;
        cause = "TARGET_NF_NOT_REACHABLE";
        break;
    default:
        status = OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR;
        cause = "UNSPECIFIED_NF_FAILURE";
        break;
    }

    *problem = nef_problem(status, cause, NULL);
    return status;
}

void nef_txn_relay_failure(nef_txn_t *txn,
        const nef_answer_t *answer, const nef_cause_t *causes)
{
    cJSON *problem = NULL;
    int status = nef_failure_from_answer(answer, causes, &problem);

    nef_txn_respond_problem(txn, status, problem);
    nef_txn_remove(txn);
}
