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

#include "mbs-http.h"

#define HTTP_RETRY_AFTER "Retry-After"
#define HTTP_ACCEPT_PATCH "Accept-Patch"
#define MEDIA_TYPE_JSON "application/json"
#define MEDIA_TYPE_JSON_PATCH "application/json-patch+json"
#define MEDIA_TYPE_MULTIPART "multipart/related"
#define MEDIA_TYPE_PROBLEM "application/problem+json"
#define QUERY_TMGI_LIST "tmgi-list"
#define MAX_JSON_SIZE 16000000

typedef enum {
    API_NONE = 0,
    API_MBS_SESSION,
    API_TMGI,
} api_e;

static struct {
    int requests;           /* 0: no limit */
    int seconds;
    int64_t window_start;
    int count;
} rate_limit = { 0, 1, 0, 0 };

static struct {
    int requests;           /* 0: never overloaded */
    int seconds;
    int64_t window_start;
    int count;
} overload = { 0, 1, 0, 0 };

/* smf.mbsCongestionScope: whether the congestion that smf.mbsRateLimit and smf.mbsOverload stand for is that of the NF instance (the
 * causes NF_CONGESTION_RISK and NF_CONGESTION) or, the default, that of its service instance (NF_SERVICE_CONGESTION_RISK and
 * NF_SERVICE_CONGESTION) */
static bool congestion_of_nf;

/* What smf.mbsUnavailable puts out of service: the whole NF, or the services of the two APIs */
static struct {
    bool nf;
    bool mbs_session;
    bool tmgi;
} unavailable;

bool smf_mbs_http_configure_unavailable(const char *value)
{
    typeof(unavailable) parsed = { false, false, false };
    const char *p = value;

    if (!value)
        return false;
    while (*p) {
        size_t len;

        while (*p == ',' || isspace((unsigned char)*p))
            p++;
        if (!*p)
            break;
        len = strcspn(p, ", \t\n\r\v\f");
        if (len == 2 && !strncmp(p, "nf", len))
            parsed.nf = true;
        else if (len == strlen(OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION) &&
                !strncmp(p, OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION, len))
            parsed.mbs_session = true;
        else if (len == strlen(OGS_SBI_SERVICE_NAME_NMBSMF_TMGI) && !strncmp(p, OGS_SBI_SERVICE_NAME_NMBSMF_TMGI, len))
            parsed.tmgi = true;
        else
            return false;
        p += len;
    }
    unavailable = parsed;
    return true;
}

bool smf_mbs_http_configure_congestion_scope(const char *scope)
{
    if (!scope)
        return false;
    if (!strcmp(scope, "nf"))
        congestion_of_nf = true;
    else if (!strcmp(scope, "service"))
        congestion_of_nf = false;
    else
        return false;
    return true;
}

bool smf_mbs_http_configure_overload(int requests, int seconds)
{
    if (requests < 1 || seconds < 1)
        return false;
    overload.requests = requests;
    overload.seconds = seconds;
    overload.window_start = 0;
    overload.count = 0;
    return true;
}

bool smf_mbs_http_configure_rate_limit(int requests, int seconds)
{
    if (requests < 1 || seconds < 1)
        return false;
    rate_limit.requests = requests;
    rate_limit.seconds = seconds;
    rate_limit.window_start = 0;
    rate_limit.count = 0;
    return true;
}

void smf_mbs_http_reset(void)
{
    rate_limit.requests = 0;
    rate_limit.seconds = 1;
    rate_limit.window_start = 0;
    rate_limit.count = 0;
    overload.requests = 0;
    overload.seconds = 1;
    overload.window_start = 0;
    overload.count = 0;
    memset(&unavailable, 0, sizeof(unavailable));
    congestion_of_nf = false;
}

/* The API of a request URI "/{apiName}/{apiVersion}/..."; *version is the second segment (not terminated) of the length *version_len */
static api_e api_of(const char *uri, const char **version, size_t *version_len)
{
    const char *p = uri, *end;
    size_t len;
    api_e api;

    if (!p || *p != '/')
        return API_NONE;
    p++;
    end = strchr(p, '/');
    if (!end)
        return API_NONE;
    len = (size_t)(end - p);
    if (len == strlen(OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION) &&
            !strncmp(p, OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION, len))
        api = API_MBS_SESSION;
    else if (len == strlen(OGS_SBI_SERVICE_NAME_NMBSMF_TMGI) && !strncmp(p, OGS_SBI_SERVICE_NAME_NMBSMF_TMGI, len))
        api = API_TMGI;
    else
        return API_NONE;
    p = end + 1;
    *version = p;
    *version_len = strcspn(p, "/?#");
    return api;
}

static bool media_type_is(const char *value, const char *media_type)
{
    size_t len = strlen(media_type);

    while (*value == ' ')
        value++;
    return !ogs_strncasecmp(value, media_type, len) && (value[len] == '\0' || value[len] == ';' || value[len] == ' ');
}

/* Whether the Accept header field \p accept allows a JSON representation (the answers of the MB-SMF are application/json and
 * application/problem+json); a header field that is absent allows everything */
static bool accept_allows_json(const char *accept)
{
    const char *p = accept;

    if (!accept)
        return true;
    while (*p) {
        const char *end = strchr(p, ',');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        char range[64];
        size_t i = 0, start = 0;

        while (start < len && p[start] == ' ')
            start++;
        while (start + i < len && p[start + i] != ';' && p[start + i] != ' ' && i < sizeof(range) - 1) {
            range[i] = p[start + i];
            i++;
        }
        range[i] = '\0';
        if (!ogs_strcasecmp(range, "*/*") || !ogs_strcasecmp(range, "application/*") ||
                !ogs_strcasecmp(range, MEDIA_TYPE_JSON) || !ogs_strcasecmp(range, MEDIA_TYPE_PROBLEM))
            return true;
        if (!end)
            break;
        p = end + 1;
    }
    return false;
}

/* The size of the largest JSON part of a multipart/related body, 0 if it has none: the parts start after a line that is the
 * boundary delimiter, and end where the next delimiter starts */
static size_t multipart_json_size(const char *content, size_t length)
{
    const char *end = content + length, *p = content, *line_end, *headers_end, *body, *next;
    char delimiter[130], headers[512];
    size_t delimiter_len, headers_len, largest = 0;

    if (length >= 2 && !memcmp(p, "\r\n", 2))
        p += 2;
    line_end = memmem(p, (size_t)(end - p), "\r\n", 2);
    if (!line_end || line_end - p < 3 || (size_t)(line_end - p) + 2 > sizeof(delimiter) || memcmp(p, "--", 2))
        return 0;
    memcpy(delimiter, "\r\n", 2);
    memcpy(delimiter + 2, p, (size_t)(line_end - p));
    delimiter_len = (size_t)(line_end - p) + 2;

    p = line_end + 2;
    while (p < end) {
        headers_end = memmem(p, (size_t)(end - p), "\r\n\r\n", 4);
        if (!headers_end)
            break;
        body = headers_end + 4;
        next = memmem(body, (size_t)(end - body), delimiter, delimiter_len);

        headers_len = (size_t)(headers_end - p) < sizeof(headers) - 1 ? (size_t)(headers_end - p) : sizeof(headers) - 1;
        memcpy(headers, p, headers_len);
        headers[headers_len] = '\0';
        if (strcasestr(headers, MEDIA_TYPE_JSON)) {
            size_t size = (size_t)((next ? next : end) - body);

            if (size > largest)
                largest = size;
        }
        if (!next)
            break;
        p = next + delimiter_len;
        if (end - p < 2 || !memcmp(p, "--", 2))
            break;
        p += 2;
    }
    return largest;
}

/* Whether an object of the JSON \p item, or of an object or array inside it, has a name twice */
static bool json_has_repeated_name(const cJSON *item)
{
    const cJSON *child;
    ogs_hash_t *names = cJSON_IsObject(item) ? ogs_hash_make() : NULL;
    bool repeated = false;

    for (child = item->child; child && !repeated; child = child->next) {
        if (names && child->string) {
            if (ogs_hash_get(names, child->string, OGS_HASH_KEY_STRING))
                repeated = true;
            else
                ogs_hash_set(names, child->string, OGS_HASH_KEY_STRING, child);
        }
        if (!repeated && (cJSON_IsObject(child) || cJSON_IsArray(child)))
            repeated = json_has_repeated_name(child);
    }
    if (names)
        ogs_hash_destroy(names);
    return repeated;
}

/* The ProblemDetails of a protocol error with one more header field (Retry-After or Accept-Patch) */
static void send_problem_with_header(ogs_sbi_stream_t *stream, int status, const char *title, const char *detail,
        const char *cause, const char *header, const char *value)
{
    OpenAPI_problem_details_t problem;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response;

    memset(&problem, 0, sizeof(problem));
    problem.is_status = true;
    problem.status = status;
    problem.title = (char *)title;
    problem.detail = (char *)detail;
    problem.cause = (char *)cause;

    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.http.content_type = (char *)MEDIA_TYPE_PROBLEM;
    sendmsg.ProblemDetails = &problem;
    response = ogs_sbi_build_response(&sendmsg, status);
    ogs_assert(response);
    if (header && value)
        ogs_sbi_header_set(response->http.headers, header, value);
    if (!ogs_sbi_server_send_response(stream, response))
        ogs_error("The answer to a rejected request could not be sent");
}

/* The time in milliseconds of the 3gpp-Sbi-Sender-Timestamp ("Sun, 04 Aug 2019 08:49:37.845 GMT", the HTTP-date with milliseconds);
 * false when it is not in that form */
static bool sender_timestamp_msec(const char *text, int64_t *msec)
{
    struct tm tm;
    char date[26];
    const char *rest;
    int ms = 0, digits = 0;
    time_t seconds;

    if (!text || strlen(text) < 25)
        return false;
    memcpy(date, text, 25);
    date[25] = '\0';
    memset(&tm, 0, sizeof(tm));
    rest = strptime(date, "%a, %d %b %Y %H:%M:%S", &tm);
    if (!rest || *rest)
        return false;
    rest = text + 25;
    if (*rest == '.') {
        for (rest++; isdigit((unsigned char)*rest) && digits < 3; rest++, digits++)
            ms = ms * 10 + (*rest - '0');
        for (; digits < 3; digits++)
            ms *= 10;
        while (isdigit((unsigned char)*rest))
            rest++;
    }
    while (*rest == ' ')
        rest++;
    if (strcmp(rest, "GMT"))
        return false;
    seconds = timegm(&tm);
    if (seconds == (time_t)-1)
        return false;
    *msec = (int64_t)seconds * 1000 + ms;
    return true;
}

/* Whether the request, which has the 3gpp-Sbi-Sender-Timestamp and the 3gpp-Sbi-Max-Rsp-Time (milliseconds) of its client, is
 * one that the client no longer waits for at \p now (seconds); a request that has neither header, or one that cannot be read, is not */
static bool request_timed_out(const ogs_sbi_request_t *request, int64_t now)
{
    const char *sent = ogs_sbi_oauth2_header_get(request->http.headers, OGS_SBI_OPTIONAL_CUSTOM_SENDER_TIMESTAMP);
    const char *max = ogs_sbi_oauth2_header_get(request->http.headers, OGS_SBI_OPTIONAL_CUSTOM_MAX_RSP_TIME);
    int64_t sent_ms;
    char *end = NULL;
    long long max_ms;

    if (!sent || !max || !sender_timestamp_msec(sent, &sent_ms))
        return false;
    max_ms = strtoll(max, &end, 10);
    if (!*max || *end || max_ms < 0)
        return false;
    return now * 1000 > sent_ms + max_ms;
}

bool smf_mbs_http_reject_at(ogs_sbi_stream_t *stream, const ogs_sbi_request_t *request, int64_t now)
{
    const char *version = NULL;
    size_t version_len = 0;
    const char *method, *value;
    api_e api;
    bool has_body;
    ogs_hash_index_t *hi;

    ogs_assert(stream);
    ogs_assert(request);

    api = api_of(request->h.uri, &version, &version_len);
    if (api == API_NONE)
        return false;
    method = request->h.method ? request->h.method : "";

    /* Why: an MB-SMF, or one of its services, that the operator has put out of service rejects the request and tells its consumer to
     * select another, before anything else of the request is looked at.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
    if (unavailable.nf || (api == API_MBS_SESSION ? unavailable.mbs_session : unavailable.tmgi)) {
        ogs_warn("The %s is not available", unavailable.nf ? "Nmbsmf NF" : "Nmbsmf service");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL, "Internal Server Error",
                unavailable.nf ? "The NF is not available" : "The NF service is not available",
                unavailable.nf ? "NF_FAILOVER" : "NF_SERVICE_FAILOVER");
        return true;
    }

    /* Why: an MB-SMF that an operator has it consider overloaded rejects the requests of the APIs while the overload lasts, and
     * tells the consumer when to come back.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 6.4.2.2. */
    if (overload.requests > 0) {
        if (!overload.window_start || now < overload.window_start || now - overload.window_start >= overload.seconds) {
            overload.window_start = now;
            overload.count = 0;
        }
        if (++overload.count > overload.requests) {
            char retry[16];

            snprintf(retry, sizeof(retry), "%d",
                    (int)(overload.window_start + overload.seconds - now > 0 ? overload.window_start + overload.seconds - now : 1));
            ogs_warn("The Nmbsmf APIs are overloaded [more than %d requests in %d s]", overload.requests, overload.seconds);
            send_problem_with_header(stream, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "Service Unavailable",
                    "the Nmbsmf APIs are overloaded", congestion_of_nf ? "NF_CONGESTION" : "NF_SERVICE_CONGESTION", HTTP_RETRY_AFTER, retry);
            return true;
        }
    }

    /* Why: the API version of the URI that this MB-SMF does not serve is a protocol error of its own.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
    if (version_len != strlen(OGS_SBI_API_V1) || strncmp(version, OGS_SBI_API_V1, version_len)) {
        ogs_error("Not supported API version in [%s]", request->h.uri);
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL, "Not supported version",
                request->h.uri, "INVALID_API");
        return true;
    }

    /* Why: a request that has already timed out at its client (its Sender-Timestamp and Max-Rsp-Time say when) is not processed, as its
     * client no longer waits for the answer; it is rejected with 504 and the cause TIMED_OUT_REQUEST, before it counts for the limits.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 6.11.2.2. */
    if (request_timed_out(request, now)) {
        ogs_warn("The request [%s] has timed out at its client", request->h.uri);
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, "Gateway Timeout",
                "the request has timed out at the HTTP client", "TIMED_OUT_REQUEST");
        return true;
    }

    /* Why: an operator that does not want the MB-SMF to take more than a number of requests in a time makes it refuse them.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
    if (rate_limit.requests > 0) {
        if (!rate_limit.window_start || now < rate_limit.window_start ||
                now - rate_limit.window_start >= rate_limit.seconds) {
            rate_limit.window_start = now;
            rate_limit.count = 0;
        }
        if (rate_limit.count >= rate_limit.requests) {
            char retry[16];

            snprintf(retry, sizeof(retry), "%d",
                    (int)(rate_limit.window_start + rate_limit.seconds - now > 0 ?
                        rate_limit.window_start + rate_limit.seconds - now : 1));
            ogs_warn("Too many requests of the Nmbsmf APIs [%d in %d s]", rate_limit.requests, rate_limit.seconds);
            send_problem_with_header(stream, OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS, "Too Many Requests",
                    "excessive traffic of the Nmbsmf APIs", congestion_of_nf ? "NF_CONGESTION_RISK" : "NF_SERVICE_CONGESTION_RISK",
                    HTTP_RETRY_AFTER, retry);
            return true;
        }
        rate_limit.count++;
    }

    /* Why: the APIs have no resource that a GET reaches, and the GET of a client that accepts no JSON is not acceptable at all.
     * Basis: 3GPP TS 29.500 V19.7.1, clauses 5.2.7.1 and 5.2.7.2. */
    if (strcmp(method, OGS_SBI_HTTP_METHOD_POST) && strcmp(method, OGS_SBI_HTTP_METHOD_PATCH) &&
            strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
        if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET) &&
                !accept_allows_json(ogs_sbi_oauth2_header_get(request->http.headers, OGS_SBI_ACCEPT))) {
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_ACCEPTABLE, NULL, "Not Acceptable",
                    "the Nmbsmf APIs answer with application/json", NULL);
            return true;
        }
        ogs_error("Not implemented HTTP method [%s]", method);
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED, NULL, "Not Implemented", method, NULL);
        return true;
    }

    has_body = request->http.content && request->http.content_length;

    /* Why: a Content-Length that is not the size of the body received is a malformed request.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
    value = ogs_sbi_oauth2_header_get(request->http.headers, "Content-Length");
    if (value) {
        char *end = NULL;
        long long length = strtoll(value, &end, 10);

        if (!*value || *end || length < 0 || (size_t)length != (size_t)request->http.content_length) {
            ogs_error("Incorrect Content-Length [%s] for a body of [%d] octets", value, (int)request->http.content_length);
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_LENGTH_REQUIRED, NULL, "Length Required",
                    "the Content-Length does not match the body", "INCORRECT_LENGTH");
            return true;
        }
    }

    /* Why: a body that is not in the content format of the operation (JSON, JSON Patch for a PATCH, multipart for a ContextUpdate)
     * is refused. Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
    if (has_body) {
        bool patch = !strcmp(method, OGS_SBI_HTTP_METHOD_PATCH);
        const char *content_type = ogs_sbi_oauth2_header_get(request->http.headers, OGS_SBI_CONTENT_TYPE);

        bool accepted = content_type && media_type_is(content_type, patch ? MEDIA_TYPE_JSON_PATCH : MEDIA_TYPE_JSON);

        /* the ContextUpdate carries opaque N2 information in a multipart message (TS 29.532 V19.3.0 clause 6.2.2.4) */
        if (!accepted && content_type && !patch && api == API_MBS_SESSION && media_type_is(content_type, MEDIA_TYPE_MULTIPART))
            accepted = true;
        if (!accepted) {
            ogs_error("Unsupported content format [%s]", content_type ? content_type : "");
            send_problem_with_header(stream, OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE, "Unsupported Media Type",
                    content_type ? content_type : "no Content-Type", NULL,
                    patch ? HTTP_ACCEPT_PATCH : NULL, patch ? MEDIA_TYPE_JSON_PATCH : NULL);
            return true;
        }
    }

    /* Why: a JSON body of more than 16 million octets is larger than the MB-SMF processes (of the ContextUpdate it is the JSON part).
     * Basis: 3GPP TS 29.501 V19.5.0, clause 6.2; 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
    if (has_body) {
        const char *content_type = ogs_sbi_oauth2_header_get(request->http.headers, OGS_SBI_CONTENT_TYPE);
        size_t json_size = media_type_is(content_type, MEDIA_TYPE_MULTIPART) ?
            multipart_json_size(request->http.content, request->http.content_length) : request->http.content_length;

        if (json_size > MAX_JSON_SIZE) {
            ogs_error("The JSON body has [%zu] octets, more than [%d]", json_size, MAX_JSON_SIZE);
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_PAYLOAD_TOO_LARGE, NULL, "Content Too Large",
                    "the JSON body is larger than 16 million octets", "MAX_JSON_SIZE_EXCEEDED");
            return true;
        }
    }

    /* Why: a name that occurs twice in an object of a JSON body is an error and the message is rejected as one of invalid format
     * (the body that is not JSON at all is left to the parser).
     * Basis: 3GPP TS 29.501 V19.5.0, clause 6.2. */
    if (has_body) {
        const char *content_type = ogs_sbi_oauth2_header_get(request->http.headers, OGS_SBI_CONTENT_TYPE);

        if (!media_type_is(content_type, MEDIA_TYPE_MULTIPART)) {
            cJSON *json = cJSON_Parse(request->http.content);
            bool repeated = json && json_has_repeated_name(json);

            cJSON_Delete(json);
            if (repeated) {
                ogs_error("A name occurs twice in an object of the JSON body");
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL, "Invalid message format",
                        "a name occurs twice in an object of the JSON body", "INVALID_MSG_FORMAT");
                return true;
            }
        }
    }

    /* Why: the methods that change something refuse a query parameter that the API does not have; only the Deallocate of the
     * TMGI API has one (tmgi-list).
     * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.9. */
    if (request->http.params) {
        for (hi = ogs_hash_first(request->http.params); hi; hi = ogs_hash_next(hi)) {
            const char *key = ogs_hash_this_key(hi);

            if (api == API_TMGI && !strcmp(method, OGS_SBI_HTTP_METHOD_DELETE) && !strcmp(key, QUERY_TMGI_LIST))
                continue;
            {
                char *param = ogs_msprintf("query: %s", key);

                ogs_error("Unsupported query parameter [%s]", key);
                ogs_sbi_server_send_invalid_param(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL, "Unsupported query parameter",
                        key, "INVALID_QUERY_PARAM", param, "unsupported query parameter");
                ogs_free(param);
            }
            return true;
        }
    }

    return false;
}

bool smf_mbs_http_reject(ogs_sbi_stream_t *stream, const ogs_sbi_request_t *request)
{
    return smf_mbs_http_reject_at(stream, request, (int64_t)ogs_time_sec(ogs_time_now()));
}

bool smf_mbs_http_inbound_server_error(int inbound_status, int *status, const char **cause, const char **title)
{
    ogs_assert(status);
    ogs_assert(cause);
    ogs_assert(title);

    /* Why: the request of the consumer failed because a server that the MB-SMF accessed answered with an error of the server side
     * or with a 429, so the answer to the consumer is a 502 with the cause INBOUND_SERVER_ERROR.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 6.4.2.1. */
    if (inbound_status < 500 && inbound_status != OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS)
        return false;
    if (inbound_status > 599)
        return false;
    *status = SMF_MBS_HTTP_STATUS_BAD_GATEWAY;
    *cause = "INBOUND_SERVER_ERROR";
    *title = "Bad Gateway";
    return true;
}

bool smf_mbs_http_send_ie_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message, const char *title,
        const char *detail, const char *cause, const char *param)
{
    ogs_assert(stream);
    ogs_assert(param);

    /* Why: the error of an IE or of a query parameter names it in invalidParams.
     * Basis: 3GPP TS 29.500 V19.7.1, table 5.2.7.2-1, note 1. */
    return ogs_sbi_server_send_invalid_param(stream, status, message, title, detail, cause, param, title);
}

void smf_mbs_http_resource_not_found(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    ogs_assert(stream);
    ogs_assert(message);

    /* Why: a resource that no resource of the API matches does not exist, which is a 404 with its own cause.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
    ogs_error("Invalid resource name [%s]", message->h.resource.component[0] ? message->h.resource.component[0] : "");
    ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, message, "Not Found",
            message->h.resource.component[0], "RESOURCE_URI_STRUCTURE_NOT_FOUND");
}

bool smf_mbs_http_resource_uri_has_extra_segment(const ogs_sbi_message_t *message)
{
    char *const *component;

    ogs_assert(message);
    component = (char *const *)message->h.resource.component;

    if (message->h.service.name && !strcmp(message->h.service.name, OGS_SBI_SERVICE_NAME_NMBSMF_TMGI))
        return component[0] && !strcmp(component[0], OGS_SBI_RESOURCE_NAME_TMGI) && component[1] != NULL;

    if (!message->h.service.name || strcmp(message->h.service.name, OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION))
        return false;
    if (!component[0] || strcmp(component[0], OGS_SBI_RESOURCE_NAME_MBS_SESSIONS) || !component[1])
        return false;
    if (!strcmp(component[1], OGS_SBI_RESOURCE_NAME_CONTEXTS))
        return false;
    if (!strcmp(component[1], OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS))
        return component[3] != NULL;
    return component[2] != NULL;
}

void smf_mbs_http_subscription_not_found(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    ogs_assert(stream);
    ogs_assert(message);

    /* Why: the modification or the deletion of a subscription that is not held is a 404 with its own cause.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
    ogs_warn("Not found [%s]", message->h.uri ? message->h.uri : "");
    ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, message, "Not Found",
            "Unknown MBS session subscription", "SUBSCRIPTION_NOT_FOUND");
}

bool smf_mbs_http_answer_unparsable(ogs_sbi_stream_t *stream, const ogs_sbi_request_t *request)
{
    const char *version = NULL;
    size_t version_len = 0;

    ogs_assert(stream);
    ogs_assert(request);

    if (api_of(request->h.uri, &version, &version_len) == API_NONE)
        return false;

    /* Why: a body that cannot be parsed is a request with an invalid format.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
    ogs_error("cannot parse HTTP sbi_message");
    ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL, "Invalid message format",
            "the body of the request cannot be parsed", "INVALID_MSG_FORMAT");
    return true;
}

void smf_mbs_http_method_not_allowed(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, const char *allow)
{
    ogs_assert(stream);
    ogs_assert(allow);

    /* Why: the method is one of the API but not of the target resource, so the response lists the ones it has.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
    ogs_error("Invalid HTTP method [%s]", message && message->h.method ? message->h.method : "");
    if (!ogs_sbi_server_send_method_not_allowed(stream, message, allow))
        ogs_error("The answer to a method that is not allowed could not be sent");
}
