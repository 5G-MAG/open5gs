/*
 * The checks of a request of an AF to a northbound API of the NEF that no API makes for itself: 406, 411, 429 and the 405 with the
 * Allow header.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.29.7.1.
 */
#include "nnef-request.h"
#include "relay.h"

/* The northbound APIs of the NEF, as the names that nef.unavailable takes after "nf" */
static const char *const api_names[] = {
    NEF_API_NAME_MBS_US, NEF_API_NAME_MBS_UD_INGEST, NEF_API_NAME_MBS_TMGI, NEF_API_NAME_MBS_SESSION, NEF_API_NAME_MBS_GROUP_MSG,
    NEF_API_NAME_IPTV
};

static struct {
    bool content_length_required;
    int max_requests_per_second;
    int64_t window;         /* the second that is counted */
    int count;              /* the requests of that second */
    bool unavailable_nf;    /* the NEF is out of service */
    unsigned unavailable_apis;  /* the bits of api_names[] that are out of service */
} self = { true, 0, 0, 0, false, 0 };

/*
 * The NF, or the NEF APIs, that the operator has put out of service, as the value of nef.unavailable: "nf", or the names of the APIs
 * separated by commas or blanks. A name that is neither is an error.
 */
int nef_request_parse_unavailable(const char *value)
{
    char *copy, *saveptr = NULL, *name;
    bool nf = false;
    unsigned apis = 0;
    int i;

    if (!value || !*value) {
        ogs_error("`nef.unavailable` names `nf` or the NEF APIs that are out of service");
        return OGS_ERROR;
    }
    copy = ogs_strdup(value);
    ogs_assert(copy);
    for (name = strtok_r(copy, ", \t", &saveptr); name; name = strtok_r(NULL, ", \t", &saveptr)) {
        if (!strcmp(name, "nf")) {
            nf = true;
            continue;
        }
        for (i = 0; i < (int)OGS_ARRAY_SIZE(api_names); i++)
            if (!strcmp(name, api_names[i]))
                break;
        if (i == (int)OGS_ARRAY_SIZE(api_names)) {
            ogs_error("`nef.unavailable` has `%s`, which is neither `nf` nor a northbound API of the NEF", name);
            ogs_free(copy);
            return OGS_ERROR;
        }
        apis |= 1u << i;
    }
    ogs_free(copy);
    nef_request_set_unavailable(nf, apis);

    return OGS_OK;
}

void nef_request_set_unavailable(bool nf, unsigned apis)
{
    self.unavailable_nf = nf;
    self.unavailable_apis = apis;
}

void nef_request_set(bool content_length_required, int max_requests_per_second)
{
    self.content_length_required = content_length_required;
    self.max_requests_per_second = max_requests_per_second;
    self.window = 0;
    self.count = 0;
}

bool nef_request_content_length_required(void)
{
    return self.content_length_required;
}

int nef_request_max_per_second(void)
{
    return self.max_requests_per_second;
}

int nef_request_parse_config(ogs_yaml_iter_t *iter)
{
    ogs_yaml_iter_t request_iter;
    bool content_length_required = self.content_length_required;
    int max_requests_per_second = self.max_requests_per_second;

    ogs_yaml_iter_recurse(iter, &request_iter);
    while (ogs_yaml_iter_next(&request_iter)) {
        const char *key = ogs_yaml_iter_key(&request_iter);
        const char *v = ogs_yaml_iter_value(&request_iter);

        ogs_assert(key);
        if (!strcmp(key, "content_length_required")) {
            content_length_required = v && (!strcmp(v, "true") || !strcmp(v, "yes") || !strcmp(v, "1"));
        } else if (!strcmp(key, "max_requests_per_second")) {
            if (!v || atoi(v) < 0) {
                ogs_error("`nef.request.max_requests_per_second` is a number of requests, 0 for no limit");
                return OGS_ERROR;
            }
            max_requests_per_second = atoi(v);
        } else {
            ogs_warn("unknown key `nef.request.%s`", key);
        }
    }
    nef_request_set(content_length_required, max_requests_per_second);

    return OGS_OK;
}

static ogs_sbi_response_t *problem_response(int status, const char *title, const char *detail, const char *cause)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();
    cJSON *problem = cJSON_CreateObject();

    ogs_assert(response);
    ogs_assert(problem);
    response->status = status;
    cJSON_AddStringToObject(problem, "title", title);
    cJSON_AddNumberToObject(problem, "status", status);
    if (detail)
        cJSON_AddStringToObject(problem, "detail", detail);
    if (cause)
        cJSON_AddStringToObject(problem, "cause", cause);
    response->http.content = cJSON_PrintUnformatted(problem);
    ogs_assert(response->http.content);
    response->http.content_length = strlen(response->http.content);
    cJSON_Delete(problem);
    ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_PROBLEM_TYPE);

    return response;
}

/* The media range \p range (up to its parameters) of the Accept header names the type of the answers of the NEF */
static bool range_takes_json(const char *range, size_t len)
{
    static const char *const takes[] = { "application/json", "application/problem+json", "application/*", "*/*" };
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(takes); i++)
        if (len == strlen(takes[i]) && !ogs_strncasecmp(range, takes[i], len))
            return true;
    return false;
}

/* A range with the quality value 0 is a range that is not acceptable */
static bool quality_is_zero(const char *params)
{
    const char *q = strstr(params, "q=");

    return q && atof(q + 2) <= 0.0;
}

/*
 * An Accept header that takes no JSON: none of its media ranges is application/json, application/problem+json, the range of all the
 * application types or the range of all types, with a quality value above 0.
 */
static bool accept_is_not_acceptable(const char *accept)
{
    const char *p = accept;

    while (*p) {
        size_t len, rlen;
        const char *end;
        char params[64];

        while (*p == ' ' || *p == ',')
            p++;
        end = strchr(p, ',');
        len = end ? (size_t)(end - p) : strlen(p);
        if (len == 0)
            break;
        rlen = strcspn(p, ";,");
        if (rlen > len)
            rlen = len;
        while (rlen > 0 && p[rlen - 1] == ' ')
            rlen--;
        params[0] = '\0';
        if (rlen < len) {
            size_t plen = len - rlen - 1;

            if (plen >= sizeof(params))
                plen = sizeof(params) - 1;
            memcpy(params, p + rlen + 1, plen);
            params[plen] = '\0';
        }
        if (range_takes_json(p, rlen) && !quality_is_zero(params))
            return false;
        p += len;
    }
    return true;
}

ogs_sbi_response_t *nef_request_check(const ogs_sbi_request_t *request, int64_t now)
{
    ogs_sbi_response_t *response = NULL;
    const char *method, *accept;

    ogs_assert(request);
    method = request->h.method;
    if (!method)
        return NULL;

    /*
     * Why: an NEF that the operator has taken out of service, or one of its APIs, answers 500 with the cause that tells the requester
     * to select another NF or another NF service at once; the request is not counted by the limits below.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2.
     */
    if (self.unavailable_nf)
        return problem_response(OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "Internal Server Error", "The NEF is not available",
                "NF_FAILOVER");
    if (self.unavailable_apis) {
        int i;

        for (i = 0; i < (int)OGS_ARRAY_SIZE(api_names); i++)
            if ((self.unavailable_apis & (1u << i)) && nef_uri_is_service(request->h.uri, api_names[i]))
                return problem_response(OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "Internal Server Error",
                        "The NEF service is not available", "NF_SERVICE_FAILOVER");
    }

    /*
     * Excessive traffic that may lead to an overload: the requests over the limit of a second are refused and the client is told to wait.
     * Basis: 3GPP TS 29.122 V19.8.0, clause 5.2.6.
     */
    if (self.max_requests_per_second > 0) {
        if (now != self.window) {
            self.window = now;
            self.count = 0;
        }
        if (++self.count > self.max_requests_per_second) {
            response = problem_response(OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS, "Too Many Requests", NULL,
                    nef_error_cause_default(OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS));
            ogs_sbi_header_set(response->http.headers, "Retry-After", "1");
            return response;
        }
    }

    /*
     * A GET whose Accept header names no content format that the NEF answers with is not acceptable.
     * Basis: 3GPP TS 29.122 V19.8.0, clause 5.2.6.
     */
    if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
        accept = ogs_sbi_oauth2_header_get(request->http.headers, "accept");
        if (accept && *accept && accept_is_not_acceptable(accept))
            return problem_response(OGS_SBI_HTTP_STATUS_NOT_ACCEPTABLE, "Not Acceptable", accept, NULL);
        return NULL;
    }

    /*
     * A POST, PUT or PATCH that has a body and no Content-Length header is refused.
     * Basis: 3GPP TS 29.122 V19.8.0, clause 5.2.6.
     */
    if (self.content_length_required &&
            (!strcmp(method, OGS_SBI_HTTP_METHOD_POST) || !strcmp(method, OGS_SBI_HTTP_METHOD_PUT) ||
             !strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) &&
            request->http.content && request->http.content_length > 0 &&
            !ogs_sbi_oauth2_header_get(request->http.headers, "content-length"))
        return problem_response(OGS_SBI_HTTP_STATUS_LENGTH_REQUIRED, "Length Required", NULL, NULL);

    return NULL;
}

bool nef_request_reject(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request)
{
    ogs_sbi_response_t *response;

    ogs_assert(stream);
    ogs_assert(request);

    response = nef_request_check(request, (int64_t)time(NULL));
    if (!response)
        return false;

    /* the request is answered here, it must not reach the APIs as well */
    if (!ogs_sbi_server_send_response(stream, response))
        ogs_error("Cannot send the refusal of a request");
    return true;
}

/*
 * A method that the target resource does not have is answered 405 with the methods it has in the Allow header.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.2.2.
 */
ogs_sbi_response_t *nef_method_not_allowed_response(const ogs_sbi_message_t *message, const char *allow)
{
    ogs_sbi_response_t *response;

    ogs_assert(allow);
    response = problem_response(OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Method Not Allowed", message ? message->h.method : NULL, NULL);
    ogs_sbi_header_set(response->http.headers, OGS_SBI_ALLOW, allow);

    return response;
}

bool nef_relay_send_method_not_allowed(ogs_sbi_stream_t *stream, const ogs_sbi_message_t *message, const char *allow)
{
    ogs_error("Invalid HTTP method [%s]", message && message->h.method ? message->h.method : "");
    return ogs_sbi_server_send_response(stream, nef_method_not_allowed_response(message, allow));
}
