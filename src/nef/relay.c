/*
 * Copyright (C) 2026 by 5G-MAG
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

#include "relay.h"
#include "nnef-redirect.h"

ogs_sbi_request_t *nef_relay_build_request(nef_res_t *res, void *data)
{
    nef_relay_t *relay = data;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(relay);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)relay->method;
    message.h.service.name = (char *)relay->service_name;
    message.h.api.version = (char *)(relay->api_version ? relay->api_version : OGS_SBI_API_V1);
    message.h.resource.component[0] = (char *)relay->resource;
    message.h.resource.component[1] = (char *)relay->res_id;
    message.h.resource.component[2] = (char *)relay->res_id2;

    request = ogs_sbi_build_request(&message);
    ogs_assert(request);

    /*
     * The binding of a PCF that the BSF named is the Routing Binding Indication of the requests that go to it.
     * Basis: 3GPP TS 29.513 V19.7.0, clause 8.6.2.2.
     */
    if (relay->routing_binding)
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_ROUTING_BINDING, relay->routing_binding);

    if (relay->query_name && relay->query_value)
        ogs_sbi_header_set(request->http.params, relay->query_name, relay->query_value);
    if (relay->query_name2 && relay->query_value2)
        ogs_sbi_header_set(request->http.params, relay->query_name2, relay->query_value2);

    if (relay->body) {
        request->http.content = ogs_strdup(relay->body);
        ogs_assert(request->http.content);
        request->http.content_length = strlen(relay->body);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE,
                relay->content_type ? relay->content_type : OGS_SBI_CONTENT_JSON_TYPE);
    }

    return request;
}

/* The path of \p uri, without scheme and authority, and without its first '/' */
static const char *path_start(const char *uri)
{
    const char *p = uri;

    if (!p)
        return NULL;
    if (*p != '/') {
        p = strstr(p, "://");
        if (!p)
            return NULL;
        p = strchr(p + 3, '/');
        if (!p)
            return NULL;
    }
    return p + 1;
}

bool nef_uri_is_service(const char *uri, const char *service_name)
{
    const char *p = path_start(uri);
    size_t len;

    if (!p || !service_name)
        return false;
    len = strlen(service_name);

    return !strncmp(p, service_name, len) && (p[len] == '/' || p[len] == '\0' || p[len] == '?');
}

bool nef_uri_is_northbound(const char *uri)
{
    return nef_uri_is_service(uri, NEF_API_NAME_MBS_US) ||
           nef_uri_is_service(uri, NEF_API_NAME_MBS_UD_INGEST) ||
           nef_uri_is_service(uri, NEF_API_NAME_MBS_TMGI) ||
           nef_uri_is_service(uri, NEF_API_NAME_MBS_SESSION) ||
           nef_uri_is_service(uri, NEF_API_NAME_MBS_GROUP_MSG) ||
           nef_uri_is_service(uri, NEF_API_NAME_IPTV);
}

bool nef_uri_is_callback(const char *uri)
{
    return nef_uri_is_service(uri, NEF_CALLBACK_API_NAME);
}

char *nef_callback_uri(ogs_sbi_server_t *server, const char *res_id)
{
    return nef_callback_uri_of(server, NEF_CALLBACK_RESOURCE_INGEST_STATUS, res_id);
}

char *nef_callback_uri_of(ogs_sbi_server_t *server, const char *resource, const char *res_id)
{
    ogs_sbi_header_t h;

    ogs_assert(server);
    ogs_assert(resource);
    ogs_assert(res_id);

    memset(&h, 0, sizeof(h));
    h.service.name = (char *)NEF_CALLBACK_API_NAME;
    h.api.version = (char *)OGS_SBI_API_V1;
    h.resource.component[0] = (char *)resource;
    h.resource.component[1] = (char *)res_id;

    return ogs_sbi_server_uri(server, &h);
}

ogs_sbi_request_t *nef_relay_build_notification(const char *uri, const char *body)
{
    ogs_sbi_request_t *request = NULL;

    ogs_assert(uri);
    ogs_assert(body);

    request = ogs_sbi_request_new();
    ogs_assert(request);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    ogs_assert(request->h.method);
    request->h.uri = ogs_strdup(uri);
    ogs_assert(request->h.uri);
    request->http.content = ogs_strdup(body);
    ogs_assert(request->http.content);
    request->http.content_length = strlen(body);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_ACCEPT, OGS_SBI_CONTENT_PROBLEM_TYPE);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_USER_AGENT, OpenAPI_nf_type_ToString(OpenAPI_nf_type_NEF));

    return request;
}

bool nef_json_replace_string(cJSON *doc, const char *member, const char *value)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(doc, member), *replacement = NULL;

    if (!cJSON_IsString(item))
        return false;

    replacement = cJSON_CreateString(value);
    ogs_assert(replacement);
    cJSON_ReplaceItemInObjectCaseSensitive(doc, member, replacement);

    return true;
}

char *nef_uri_last_segment(const char *uri)
{
    const char *p = path_start(uri), *end = NULL, *start = NULL;

    if (!p)
        return NULL;

    end = p + strcspn(p, "?#");
    while (end > p && end[-1] == '/')
        end--;
    start = end;
    while (start > p && start[-1] != '/')
        start--;
    if (start == end)
        return NULL;

    return ogs_strndup(start, end - start);
}

const char *nef_json_missing_member(cJSON *doc, const char *const names[])
{
    int i;

    for (i = 0; names[i]; i++) {
        if (!cJSON_GetObjectItemCaseSensitive(doc, names[i]))
            return names[i];
    }

    return NULL;
}

void nef_relay_send(ogs_sbi_stream_t *stream, int status, const char *content_type, const char *location, const char *body)
{
    ogs_sbi_response_t *response = NULL;

    ogs_assert(stream);

    response = ogs_sbi_response_new();
    ogs_assert(response);
    response->status = status;

    if (location)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_LOCATION, location);
    if (body) {
        response->http.content = ogs_strdup(body);
        ogs_assert(response->http.content);
        response->http.content_length = strlen(body);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE,
                content_type ? content_type : OGS_SBI_CONTENT_JSON_TYPE);
    }

    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

void nef_relay_producer_error(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *content_type = NULL;

    ogs_assert(stream);
    ogs_assert(response);

    if (response->http.content && response->http.content_length) {
        content_type = ogs_sbi_header_get(response->http.headers, OGS_SBI_CONTENT_TYPE);
        nef_relay_send(stream, response->status, content_type, NULL, response->http.content);
    } else {
        char *problem = ogs_msprintf("{\"status\":%d}", response->status);

        ogs_assert(problem);
        nef_relay_send(stream, response->status, OGS_SBI_CONTENT_PROBLEM_TYPE, NULL, problem);
        ogs_free(problem);
    }
}

static int client_notify_cb(int status, ogs_sbi_response_t *response, void *data)
{
    if (status != OGS_OK) {
        ogs_log_message(status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "The notification to the AF failed [%d]", status);
        return OGS_ERROR;
    }

    ogs_assert(response);
    if (response->status < 200 || response->status >= 300)
        ogs_error("The AF did not accept the notification: status [%d] %.300s", response->status,
                response->http.content ? response->http.content : "");
    ogs_sbi_response_free(response);

    return OGS_OK;
}

bool nef_relay_notify_af(const char *uri, const char *body)
{
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    ogs_sbi_client_t *client = NULL;
    ogs_sbi_request_t *request = NULL;
    bool rc;

    if (!ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &port, &addr, &addr6, (char *)uri) || scheme == OpenAPI_uri_scheme_NULL) {
        ogs_error("The notification URI of the AF is not valid [%s]", uri);
        return false;
    }

    client = ogs_sbi_client_find(scheme, fqdn, port, addr, addr6);
    if (!client)
        client = ogs_sbi_client_add(scheme, fqdn, port, addr, addr6);
    if (fqdn)
        ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);
    if (!client) {
        ogs_error("No client for the notification URI of the AF [%s]", uri);
        return false;
    }

    request = nef_relay_build_notification(uri, body);
    rc = ogs_sbi_send_request_to_client(client, client_notify_cb, request, NULL);
    ogs_sbi_request_free(request);

    return rc;
}

/*
 * An operation takes the media type its API defines: JSON, and for PATCH the patch document of the API (the OpenAPI files of TS 29.522).
 * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2.
 */
const char *nef_request_media_type(const char *api_name, const char *method, const char *resource)
{
    ogs_assert(api_name);
    ogs_assert(method);

    if (!strcmp(method, OGS_SBI_HTTP_METHOD_POST) || !strcmp(method, OGS_SBI_HTTP_METHOD_PUT))
        return OGS_SBI_CONTENT_JSON_TYPE;
    if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
        /* the MBS session API takes a JSON Patch on its sessions, the others a JSON Merge Patch */
        if (!strcmp(api_name, NEF_API_NAME_MBS_SESSION) && resource && !strcmp(resource, NEF_RESOURCE_NAME_MBS_SESSIONS))
            return OGS_SBI_CONTENT_PATCH_TYPE;
        return OGS_SBI_CONTENT_MERGE_PATCH_TYPE;
    }
    return NULL;
}

/* Whether the media type of a Content-Type field value (without its parameters) is \p expected */
static bool media_type_is(const char *content_type, const char *expected)
{
    size_t len;

    while (*content_type == ' ' || *content_type == '\t')
        content_type++;
    len = strcspn(content_type, "; \t");
    return len == strlen(expected) && !ogs_strncasecmp(content_type, expected, len);
}

ogs_sbi_response_t *nef_media_type_check(const ogs_sbi_request_t *request, const char *api_name, const char *resource)
{
    const char *expected, *content_type;
    ogs_sbi_response_t *response;
    cJSON *problem;

    ogs_assert(request);
    if (!request->h.method || !request->http.content || request->http.content_length == 0)
        return NULL;
    expected = nef_request_media_type(api_name, request->h.method, resource);
    content_type = ogs_sbi_oauth2_header_get(request->http.headers, OGS_SBI_CONTENT_TYPE);
    if (!expected || !content_type || media_type_is(content_type, expected))
        return NULL;

    response = ogs_sbi_response_new();
    ogs_assert(response);
    response->status = OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE;
    problem = cJSON_CreateObject();
    ogs_assert(problem);
    cJSON_AddStringToObject(problem, "title", "Unsupported Media Type");
    cJSON_AddNumberToObject(problem, "status", OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE);
    cJSON_AddStringToObject(problem, "detail", expected);
    response->http.content = cJSON_PrintUnformatted(problem);
    ogs_assert(response->http.content);
    response->http.content_length = strlen(response->http.content);
    cJSON_Delete(problem);
    ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_PROBLEM_TYPE);
    if (!strcmp(request->h.method, OGS_SBI_HTTP_METHOD_PATCH))
        ogs_sbi_header_set(response->http.headers, "Accept-Patch", expected);
    return response;
}

/*
 * The errors whose note in table 5.2.7.2-1 asks for the IE or the query parameter at fault in invalidParams.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2.
 */
static bool cause_names_invalid_param(const char *cause)
{
    static const char *const causes[] = {
        "INVALID_QUERY_PARAM", "MANDATORY_QUERY_PARAM_INCORRECT", "OPTIONAL_QUERY_PARAM_INCORRECT", "MANDATORY_QUERY_PARAM_MISSING",
        "MANDATORY_IE_INCORRECT", "OPTIONAL_IE_INCORRECT", "MANDATORY_IE_MISSING", "MISSING_PARAMETER", NULL
    };
    int i;

    for (i = 0; cause && causes[i]; i++) {
        if (!strcmp(cause, causes[i]))
            return true;
    }

    return false;
}

char *nef_json_pointer_of_name(const char *name)
{
    char *pointer = NULL;
    const char *p = NULL;
    size_t len = 0;

    ogs_assert(name);
    /* the name of a data type, and the label of an API, stand for the body as a whole */
    if (*name >= 'A' && *name <= 'Z')
        return ogs_strdup("");

    for (p = name; *p; p++)
        len += (*p == '~' || *p == '/') ? 2 : 1;
    pointer = ogs_malloc(len + 2);
    ogs_assert(pointer);
    len = 0;
    pointer[len++] = '/';
    for (p = name; *p; p++) {
        if (*p == '.') {
            pointer[len++] = '/';
        } else if (*p == '~') {
            pointer[len++] = '~';
            pointer[len++] = '0';
        } else if (*p == '/') {
            pointer[len++] = '~';
            pointer[len++] = '1';
        } else {
            pointer[len++] = *p;
        }
    }
    pointer[len] = '\0';

    return pointer;
}

/*
 * Why: the protocol and application errors of the table apply to the status codes that the NEF answers, so a 429, a 500, a 502 and a
 * 503 carry the cause that tells what the NEF could not do: the traffic that may lead to an overload, a failure of the NEF, the answer
 * of a server that the NEF asked, and the congestion of the NEF service (the limits of the NEF on its resources and on the requests
 * that it serves at the same time); a 504 carries the cause of a target NF that cannot be reached.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2.
 */
const char *nef_error_cause_default(int status)
{
    switch (status) {
    case OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS:
        return "NF_CONGESTION_RISK";
    case OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR:
        return "UNSPECIFIED_NF_FAILURE";
    case NEF_HTTP_STATUS_BAD_GATEWAY:
        return "INBOUND_SERVER_ERROR";
    case OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE:
        return "NF_SERVICE_CONGESTION";
    case OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT:
        return "TARGET_NF_NOT_REACHABLE";
    default:
        return NULL;
    }
}

/*
 * The detail of the error of a check is the IE at fault: the name of an attribute, or of the attributes down to it joined by dots, or the
 * name of the data type of the body.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2.
 */
const char *nef_relay_error_cause(int status, const char *cause)
{
    return cause ? cause : nef_error_cause_default(status);
}

bool nef_relay_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message, const char *title,
        const char *detail, const char *cause)
{
    char *pointer = NULL;
    bool done;

    cause = nef_relay_error_cause(status, cause);

    /* A resource this NEF does not hold is for the alternative NEF when nef.redirect names one; an error of the path is not that.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 5.20.2.3.3.3. */
    if (status == OGS_SBI_HTTP_STATUS_NOT_FOUND && (!cause || strcmp(cause, "RESOURCE_URI_STRUCTURE_NOT_FOUND")) &&
            nef_redirect_answer(stream, false))
        return true;

    if (!detail || !cause_names_invalid_param(cause))
        return ogs_sbi_server_send_error(stream, status, message, title, detail, cause);

    pointer = nef_json_pointer_of_name(detail);
    done = ogs_sbi_server_send_invalid_param(stream, status, message, title, detail, cause, pointer, title);
    ogs_free(pointer);

    return done;
}

/*
 * A body that cannot be parsed has an invalid format; the body of a request is JSON for every operation of the northbound APIs.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2.
 */
bool nef_request_body_malformed(const ogs_sbi_request_t *request)
{
    cJSON *doc = NULL;

    ogs_assert(request);
    if (!request->http.content || request->http.content_length == 0)
        return false;

    doc = cJSON_Parse(request->http.content);
    cJSON_Delete(doc);

    return doc == NULL;
}
