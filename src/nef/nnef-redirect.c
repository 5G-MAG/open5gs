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

#include "nnef-redirect.h"

/* \p uri without a trailing "/" and an absolute http or https URI with a host */
static bool is_absolute_http_uri(const char *uri)
{
    return (!strncmp(uri, "http://", 7) && uri[7] && uri[7] != '/') ||
           (!strncmp(uri, "https://", 8) && uri[8] && uri[8] != '/');
}

static struct {
    bool enabled;
    char *uri;                  /* the apiRoot, without a trailing "/" */
    char *nf_instance_id;
    int status;
    bool always;
} redirect;

/* the path and the query of the request being dispatched */
static char *request_tail;

void nef_redirect_end(void)
{
    if (request_tail) {
        ogs_free(request_tail);
        request_tail = NULL;
    }
}

void nef_redirect_begin(const ogs_sbi_request_t *request)
{
    ogs_hash_index_t *hi = NULL;
    char *tail = NULL;

    nef_redirect_end();
    if (!redirect.enabled || !request || !request->h.uri)
        return;

    tail = ogs_strdup(request->h.uri);
    ogs_assert(tail);
    if (request->http.params) {
        bool first = true;

        for (hi = ogs_hash_first(request->http.params); hi; hi = ogs_hash_next(hi)) {
            const char *key = ogs_hash_this_key(hi);
            const char *val = ogs_hash_this_val(hi);
            char *joined = ogs_msprintf("%s%c%s=%s", tail, first ? '?' : '&', key, val ? val : "");

            ogs_assert(joined);
            ogs_free(tail);
            tail = joined;
            first = false;
        }
    }
    request_tail = tail;
}

void nef_redirect_reset(void)
{
    nef_redirect_end();
    if (redirect.uri)
        ogs_free(redirect.uri);
    if (redirect.nf_instance_id)
        ogs_free(redirect.nf_instance_id);
    memset(&redirect, 0, sizeof(redirect));
}

bool nef_redirect_configure(const char *uri, const char *nf_instance_id, const char *status, const char *when)
{
    size_t len;
    int code = OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT;
    bool always = false;
    const char *authority;

    if (!uri || !is_absolute_http_uri(uri))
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
    if (when) {
        if (!strcmp(when, "always"))
            always = true;
        else if (strcmp(when, "unknownResource"))
            return false;
    }
    /* nfinst = 8HEXDIG "-" 4HEXDIG "-" 4HEXDIG "-" 4HEXDIG "-" 12HEXDIG (TS 29.500 clause 5.2.3.2.8) */
    if (nf_instance_id) {
        ogs_uuid_t uuid;

        if (ogs_uuid_parse(&uuid, nf_instance_id) != OGS_OK)
            return false;
    }

    nef_redirect_reset();
    redirect.uri = ogs_strndup(uri, len);
    redirect.nf_instance_id = nf_instance_id ? ogs_strdup(nf_instance_id) : NULL;
    redirect.status = code;
    redirect.always = always;
    redirect.enabled = true;
    return true;
}

bool nef_redirect_is_enabled(void)
{
    return redirect.enabled;
}

ogs_sbi_response_t *nef_redirect_response(bool resource_known)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    char *target_nf_id = NULL;

    if (!redirect.enabled || !request_tail || (resource_known && !redirect.always))
        return NULL;

    /* Why: the alternative NEF is where the request is to go, and the response says where.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 5.20.2.3.3.3. */
    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.http.location = ogs_msprintf("%s%s", redirect.uri, request_tail);
    ogs_assert(sendmsg.http.location);
    /* Why: the header names the NF instance ID as the parameter nfinst, not as the bare ID.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.3.2.13. */
    if (redirect.nf_instance_id) {
        target_nf_id = ogs_msprintf("nfinst=%s", redirect.nf_instance_id);
        ogs_assert(target_nf_id);
        sendmsg.http.custom.target_nf_id = target_nf_id;
    }
    response = ogs_sbi_build_response(&sendmsg, redirect.status);
    ogs_assert(response);
    ogs_free(sendmsg.http.location);
    if (target_nf_id)
        ogs_free(target_nf_id);

    return response;
}

bool nef_redirect_answer(ogs_sbi_stream_t *stream, bool resource_known)
{
    ogs_sbi_response_t *response = nef_redirect_response(resource_known);

    ogs_assert(stream);
    if (!response)
        return false;
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    return true;
}
