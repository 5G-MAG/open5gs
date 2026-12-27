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

#include "redirect.h"
#include "model/redirect_response.h"

static struct {
    bool enabled;
    char *uri;                  /* the apiRoot of the other SCP, without a trailing "/" */
    int status;
} redirect;

void scp_redirect_reset(void)
{
    if (redirect.uri)
        ogs_free(redirect.uri);
    memset(&redirect, 0, sizeof(redirect));
}

bool scp_redirect_configure(const char *uri, const char *status)
{
    size_t len;
    int code = OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT;
    const char *authority;

    if (!uri || !ogs_sbi_uri_is_absolute_http(uri))
        return false;
    len = strlen(uri);
    while (len && uri[len - 1] == '/')
        len--;
    /* the apiRoot has no path: the path of the request goes on it */
    authority = strstr(uri, "://") + 3;
    if (memchr(authority, '/', len - (size_t)(authority - uri)))
        return false;
    if (status) {
        if (!strcmp(status, "308"))
            code = OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT;
        else if (strcmp(status, "307"))
            return false;
    }

    scp_redirect_reset();
    redirect.uri = ogs_strndup(uri, len);
    redirect.status = code;
    redirect.enabled = true;
    return true;
}

bool scp_redirect_is_enabled(void)
{
    return redirect.enabled;
}

/* The path of the request and its query, as a new string */
static char *request_tail(const ogs_sbi_request_t *request)
{
    ogs_hash_index_t *hi = NULL;
    char *tail = ogs_strdup(request->h.uri);
    bool first = true;

    ogs_assert(tail);
    if (!request->http.params)
        return tail;
    for (hi = ogs_hash_first(request->http.params); hi; hi = ogs_hash_next(hi)) {
        const char *key = ogs_hash_this_key(hi);
        const char *val = ogs_hash_this_val(hi);
        char *joined = ogs_msprintf("%s%c%s=%s", tail, first ? '?' : '&', key, val ? val : "");

        ogs_assert(joined);
        ogs_free(tail);
        tail = joined;
        first = false;
    }

    return tail;
}

ogs_sbi_response_t *scp_redirect_response(const ogs_sbi_request_t *request)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    OpenAPI_redirect_response_t *redirect_response = NULL;
    cJSON *item = NULL;
    char *tail = NULL, *text = NULL;

    if (!redirect.enabled || !request || !request->h.uri)
        return NULL;

    /* Why: the other SCP is where the request is to go; the Location (implementation specific) is the request URI of the
     * request with the apiRoot of that SCP, and the body names that SCP as the target.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 6.10.9.1. */
    tail = request_tail(request);
    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.http.location = ogs_msprintf("%s%s", redirect.uri, tail);
    ogs_assert(sendmsg.http.location);
    response = ogs_sbi_build_response(&sendmsg, redirect.status);
    ogs_assert(response);

    redirect_response = OpenAPI_redirect_response_create(ogs_strdup("SCP_REDIRECTION"), ogs_strdup(redirect.uri), NULL);
    ogs_assert(redirect_response);
    item = OpenAPI_redirect_response_convertToJSON(redirect_response);
    ogs_assert(item);
    text = cJSON_PrintUnformatted(item);
    ogs_assert(text);
    response->http.content = ogs_strdup(text);
    ogs_assert(response->http.content);
    response->http.content_length = strlen(response->http.content);
    ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);

    cJSON_free(text);
    cJSON_Delete(item);
    OpenAPI_redirect_response_free(redirect_response);
    ogs_free(sendmsg.http.location);
    ogs_free(tail);

    return response;
}
