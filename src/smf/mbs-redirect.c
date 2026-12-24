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
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "mbs-redirect.h"
#include "model/redirect_response.h"

/* The part of \p uri after its authority (the path and the query, with the leading "/"); "" for none */
static const char *path_and_query(const char *uri)
{
    const char *authority = strstr(uri, "://");

    if (!authority)
        return "";
    authority += 3;
    return strchr(authority, '/') ? strchr(authority, '/') : "";
}

/* \p uri without a trailing "/" and an absolute http or https URI with a host */
static bool is_absolute_http_uri(const char *uri)
{
    return (!strncmp(uri, "http://", 7) && uri[7] && uri[7] != '/') ||
           (!strncmp(uri, "https://", 8) && uri[8] && uri[8] != '/');
}

char *smf_mbs_redirect_target_uri(const char *request_uri, int status, const char *location, const char *body,
        size_t body_len, bool *permanent)
{
    OpenAPI_redirect_response_t *redirect = NULL;
    const char *other_proxy = NULL;
    char *target = NULL;

    ogs_assert(request_uri);
    ogs_assert(permanent);

    *permanent = false;
    if (status != OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT && status != OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT)
        return NULL;

    /* Why: a request that an SCP or a SEPP redirects goes to the apiRoot it names, and the Location header is not used.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 6.10.9.1. */
    if (body && body_len) {
        cJSON *json = cJSON_ParseWithLength(body, body_len);

        if (json) {
            redirect = OpenAPI_redirect_response_parseFromJSON(json);
            cJSON_Delete(json);
        }
        if (redirect && redirect->cause) {
            if (!strcmp(redirect->cause, "SCP_REDIRECTION"))
                other_proxy = redirect->target_scp;
            else if (!strcmp(redirect->cause, "SEPP_REDIRECTION"))
                other_proxy = redirect->target_sepp;
        }
    }

    if (other_proxy) {
        size_t len = strlen(other_proxy);

        while (len && other_proxy[len - 1] == '/')
            len--;
        if (len && is_absolute_http_uri(other_proxy))
            target = ogs_msprintf("%.*s%s", (int)len, other_proxy, path_and_query(request_uri));
        /* a request that goes through another proxy is not a change of the target: the URI stays */
    } else if (location && is_absolute_http_uri(location)) {
        target = ogs_strdup(location);
        *permanent = status == OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT;
    } else if (location && location[0] == '/' && location[1] != '/') {
        const char *authority = strstr(request_uri, "://");

        if (authority && is_absolute_http_uri(request_uri)) {
            const char *end = strchr(authority + 3, '/');
            size_t origin_len = end ? (size_t)(end - request_uri) : strlen(request_uri);

            target = ogs_msprintf("%.*s%s", (int)origin_len, request_uri, location);
            *permanent = status == OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT;
        }
    }

    if (redirect)
        OpenAPI_redirect_response_free(redirect);
    return target;
}

ogs_sbi_client_t *smf_mbs_redirect_client(const char *uri)
{
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    ogs_sbi_client_t *client = NULL;

    ogs_assert(uri);

    if (ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &fqdn_port, &addr, &addr6, (char *)uri) &&
            scheme != OpenAPI_uri_scheme_NULL) {
        client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client)
            client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
    }
    if (fqdn)
        ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);

    return client;
}

static void copy_hash(ogs_hash_t *to, ogs_hash_t *from)
{
    ogs_hash_index_t *hi = NULL;

    for (hi = ogs_hash_first(from); hi; hi = ogs_hash_next(hi)) {
        const char *key = ogs_hash_this_key(hi);
        const char *val = ogs_hash_this_val(hi);

        if (key && val)
            ogs_sbi_header_set(to, key, val);
    }
}

ogs_sbi_request_t *smf_mbs_redirect_clone_request(const ogs_sbi_request_t *request, const char *uri)
{
    ogs_sbi_request_t *clone = NULL;

    ogs_assert(request);
    ogs_assert(uri);
    ogs_assert(request->h.method);

    clone = ogs_sbi_request_new();
    if (!clone)
        return NULL;
    clone->h.method = ogs_strdup(request->h.method);
    clone->h.uri = ogs_strdup(uri);
    ogs_assert(clone->h.method);
    ogs_assert(clone->h.uri);
    copy_hash(clone->http.headers, request->http.headers);
    copy_hash(clone->http.params, request->http.params);
    if (request->http.content && request->http.content_length) {
        clone->http.content = ogs_malloc(request->http.content_length + 1);
        ogs_assert(clone->http.content);
        memcpy(clone->http.content, request->http.content, request->http.content_length);
        clone->http.content[request->http.content_length] = '\0';
        clone->http.content_length = request->http.content_length;
    }

    return clone;
}
