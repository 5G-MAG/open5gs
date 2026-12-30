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


#include "ogs-sbi.h"

static char *redirecting_proxy(const ogs_sbi_response_t *response);
static char *redirected_uri(
        const ogs_sbi_request_t *request, const char *location);

bool ogs_sbi_is_redirection(int status)
{
    return status == OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT ||
        status == OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT;
}

/*
 * TS 29.500 V19.7.1 clause 6.10.9.1: “The HTTP client should then send the HTTP
 * request towards the new target NF service instance using the same or a
 * different SCP.”
 */
ogs_sbi_client_t *ogs_sbi_redirect(ogs_sbi_request_t *request,
        const ogs_sbi_response_t *response, bool *is_proxy)
{
    ogs_sbi_client_t *client = NULL;
    const char *location = NULL;
    char *proxy = NULL, *uri = NULL;
    bool has_params;

    ogs_assert(request);
    ogs_assert(request->h.uri);
    ogs_assert(response);
    ogs_assert(is_proxy);

    has_params = ogs_hash_count(request->http.params) > 0;

    /* The parameters are added to the URI each time that it is sent, and the Location can have them too */
    if (has_params)
        request->h.uri[strcspn(request->h.uri, "?")] = 0;

    proxy = redirecting_proxy(response);
    *is_proxy = proxy != NULL;
    if (proxy) {
        client = ogs_sbi_client_from_uri(proxy);
        ogs_free(proxy);
        return client;
    }

    location = ogs_sbi_header_find(response->http.headers, OGS_SBI_LOCATION);
    if (location)
        client = ogs_sbi_client_from_uri(location);
    if (!client) {
        ogs_error("[%s] %s: redirected without a valid Location",
                request->h.method, request->h.uri);
        return NULL;
    }
    uri = redirected_uri(request, location);
    if (has_params)
        uri[strcspn(uri, "?")] = 0;
    ogs_free(request->h.uri);
    request->h.uri = uri;
    return client;
}

/*
 * TS 29.500 V19.7.1 clause 6.10.9.1: “it shall use the apiRoot included in
 * targetScp IE as the apiRoot of the request URI to retransmit the HTTP request
 * message via the alternative SCP”, whatever the Location says, and the same
 * for targetSepp. The apiRoot, to be freed; NULL for another cause.
 */
static char *redirecting_proxy(const ogs_sbi_response_t *response)
{
    cJSON *body = response->http.content ?
        cJSON_Parse(response->http.content) : NULL;
    const char *cause = ogs_sbi_json_get_string(body, "cause");
    const char *proxy = NULL;
    char *apiroot = NULL;

    if (cause && !strcmp(cause, "SCP_REDIRECTION"))
        proxy = ogs_sbi_json_get_string(body, "targetScp");
    else if (cause && !strcmp(cause, "SEPP_REDIRECTION"))
        proxy = ogs_sbi_json_get_string(body, "targetSepp");
    if (proxy)
        apiroot = ogs_strdup(proxy);
    cJSON_Delete(body);
    return apiroot;
}

/*
 * The Location can be the apiRoot only: TS 29.537 V19.4.0 clause 6.1.3.2.3.1:
 * “Contains the URI (i.e. "apiRoot") of the PCF currently handling the MBS
 * Session and towards which the request is redirected.” The path from the
 * service on is then the one of the request.
 */
static char *redirected_uri(
        const ogs_sbi_request_t *request, const char *location)
{
    char *service = NULL, *uri = NULL;
    const char *path = NULL;
    int len = strlen(location);

    if (!request->h.service.name)
        return ogs_strdup(location);

    service = ogs_msprintf("/%s/", request->h.service.name);
    ogs_assert(service);
    path = strstr(request->h.uri, service);
    if (!path || strstr(location, service)) {
        uri = ogs_strdup(location);
    } else {
        if (len && location[len - 1] == '/')
            len--;
        uri = ogs_msprintf("%.*s%s", len, location, path);
    }
    ogs_free(service);
    ogs_assert(uri);
    return uri;
}

ogs_sbi_client_t *ogs_sbi_client_from_uri(const char *uri)
{
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    ogs_sbi_client_t *client = NULL;

    ogs_assert(uri);

    if (!ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &fqdn_port, &addr, &addr6,
                (char *)uri) || scheme == OpenAPI_uri_scheme_NULL) {
        ogs_error("Invalid URI [%s]", uri);
    } else {
        client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client)
            client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client)
            ogs_error("ogs_sbi_client_add() failed [%s]", uri);
    }
    if (fqdn)
        ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);
    return client;
}
