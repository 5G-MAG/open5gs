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

/* TS 29.500 V19.7.1 clause 6.8.4: “Requests without the "3gpp-Sbi-Message-Priority" header shall be assigned the default priority value of "24".” */
#define DEFAULT_PRIORITY 24
#define MAX_NUM_OF_SERVICE 8
#define MAX_NUM_OF_CONSUMER 256
#define MAX_RATE 100000
#define MAX_PENDING 10000
#define MAX_RETRY_AFTER 3600

/* What a consumer can still send in this second */
typedef struct consumer_s {
    ogs_lnode_t lnode;
    char *name;
    double allowance;
    ogs_time_t updated;
} consumer_t;

typedef struct service_list_s {
    OpenAPI_service_name_e name[MAX_NUM_OF_SERVICE];
    int num;
} service_list_t;

static struct {
    bool out_of_service;
    service_list_t out_of_service_list;                     /* Only these ones */
    int requests_per_second;                                /* Of each consumer; 0: no limit */
    int pending_requests;                                   /* Of all of them; 0: no limit */
    service_list_t limited;                                 /* The two limits are of these ones; empty: of all */
    int retry_after;                                        /* Seconds; 0: it is not told */
    char *uri, *northbound_uri;                             /* The apiRoot of the other instance; NULL: none */
    char *nf_instance_id;
    bool permanent;
} config;

static ogs_list_t consumer_list;
static ogs_pool_id_t *pending;  /* The streams of the requests admitted, up to config.pending_requests. An answered one is gone. */

/* === Configuration === */

static int parse_out_of_service(ogs_yaml_iter_t *parent);
static int parse_services(const char *key, const char *const *names, int num, service_list_t *list);
static int parse_redirect(ogs_yaml_iter_t *parent);
static bool parse_number(const char *key, const char *value, int max, int *number);

int ogs_sbi_availability_parse_config(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t iter;

    ogs_assert(parent);
    ogs_yaml_iter_recurse(parent, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter);
        int rv = OGS_OK;

        ogs_assert(key);
        if (!strcmp(key, "out_of_service"))
            rv = parse_out_of_service(&iter);
        else if (!strcmp(key, "requests_per_second"))
            rv = parse_number(key, ogs_yaml_iter_value(&iter), MAX_RATE, &config.requests_per_second) ? OGS_OK : OGS_ERROR;
        else if (!strcmp(key, "pending_requests"))
            rv = parse_number(key, ogs_yaml_iter_value(&iter), MAX_PENDING, &config.pending_requests) ? OGS_OK : OGS_ERROR;
        else if (!strcmp(key, "limited_services")) {
            const char *names[MAX_NUM_OF_SERVICE];

            rv = parse_services(key, names, ogs_sbi_oauth2_yaml_strings(&iter, names, MAX_NUM_OF_SERVICE), &config.limited);
        } else if (!strcmp(key, "retry_after"))
            rv = parse_number(key, ogs_yaml_iter_value(&iter), MAX_RETRY_AFTER, &config.retry_after) ? OGS_OK : OGS_ERROR;
        else if (!strcmp(key, "redirect"))
            rv = parse_redirect(&iter);
        else {
            ogs_error("unknown key `%s` in sbi.availability", key);
            rv = OGS_ERROR;
        }
        if (rv != OGS_OK)
            return rv;
    }
    if (config.limited.num && !config.requests_per_second && !config.pending_requests) {
        ogs_error("sbi.availability.limited_services has no limit: requests_per_second or pending_requests");
        return OGS_ERROR;
    }
    return OGS_OK;
}

/* A boolean, for the NF, or the names of some services */
static int parse_out_of_service(ogs_yaml_iter_t *parent)
{
    const char *names[MAX_NUM_OF_SERVICE];
    int num = ogs_sbi_oauth2_yaml_strings(parent, names, MAX_NUM_OF_SERVICE);

    if (num == 1 && (!strcmp(names[0], "true") || !strcmp(names[0], "false"))) {
        config.out_of_service = !strcmp(names[0], "true");
        return OGS_OK;
    }
    return parse_services("out_of_service", names, num, &config.out_of_service_list);
}

static int parse_services(const char *key, const char *const *names, int num, service_list_t *list)
{
    int i;

    for (i = 0; i < num; i++) {
        list->name[i] = OpenAPI_service_name_FromString((char *)names[i]);
        if (!list->name[i])
            break;
    }
    if (num <= 0 || i < num) {
        ogs_error("sbi.availability.%s is not a list of up to %d services", key, MAX_NUM_OF_SERVICE);
        return OGS_ERROR;
    }
    list->num = num;
    return OGS_OK;
}

static bool is_uri(const char *text);

static int parse_redirect(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t iter;

    ogs_yaml_iter_recurse(parent, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter), *v = ogs_yaml_iter_value(&iter);

        ogs_assert(key);
        if (!strcmp(key, "permanent")) {
            config.permanent = ogs_yaml_iter_bool(&iter);
        } else if (!strcmp(key, "nf_instance_id") && v && ogs_sbi_is_uuid(v)) {
            if (config.nf_instance_id)
                ogs_free(config.nf_instance_id);
            config.nf_instance_id = ogs_strdup(v);
        } else if ((!strcmp(key, "uri") || !strcmp(key, "northbound_uri")) && v && is_uri(v)) {
            char **uri = !strcmp(key, "uri") ? &config.uri : &config.northbound_uri;
            size_t len = strlen(v);

            while (len && v[len - 1] == '/')
                len--;
            if (*uri)
                ogs_free(*uri);
            *uri = ogs_strndup(v, len);
        } else {
            ogs_error("sbi.availability.redirect.%s is unknown, or its value is wrong: `%s`", key, v ? v : "");
            return OGS_ERROR;
        }
    }
    if (!config.uri && !config.northbound_uri) {
        ogs_error("sbi.availability.redirect has no uri");
        return OGS_ERROR;
    }
    return OGS_OK;
}

static bool is_uri(const char *text)
{
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    bool rc = ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &port, &addr, &addr6, (char *)text) && scheme != OpenAPI_uri_scheme_NULL;

    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);
    return rc;
}

static bool parse_number(const char *key, const char *value, int max, int *number)
{
    char *end = NULL;
    long n = value ? strtol(value, &end, 10) : 0;

    if (n < 1 || n > max || *end) {
        ogs_error("sbi.availability.%s is not 1 to %d: `%s`", key, max, value ? value : "");
        return false;
    }
    *number = n;
    return true;
}

static void consumer_remove(consumer_t *consumer);

void ogs_sbi_availability_final(void)
{
    consumer_t *consumer = NULL, *next = NULL;

    ogs_list_for_each_safe(&consumer_list, next, consumer)
        consumer_remove(consumer);
    if (pending)
        ogs_free(pending);
    pending = NULL;
    if (config.uri)
        ogs_free(config.uri);
    if (config.northbound_uri)
        ogs_free(config.northbound_uri);
    if (config.nf_instance_id)
        ogs_free(config.nf_instance_id);
    memset(&config, 0, sizeof(config));
}

/* === Requests === */

static bool is_northbound(ogs_sbi_stream_t *stream);
static bool is_listed(const service_list_t *list, OpenAPI_service_name_e service);
static ogs_pool_id_t *find_free_pending(void);
static bool is_over_the_rate(const ogs_sbi_request_t *request, bool northbound);
static bool is_exempt(const ogs_sbi_request_t *request, bool northbound);
static void reject(ogs_sbi_stream_t *stream, int status, const char *title, const char *cause);

bool ogs_sbi_availability_admit(ogs_sbi_request_t *request, ogs_sbi_stream_t *stream)
{
    OpenAPI_service_name_e service;
    ogs_pool_id_t *slot = NULL;
    bool northbound, of_service = config.limited.num > 0;

    ogs_assert(request);
    ogs_assert(stream);

    if (!config.out_of_service && !config.out_of_service_list.num && !config.requests_per_second && !config.pending_requests)
        return true;
    northbound = is_northbound(stream);
    service = northbound ? OpenAPI_service_name_NULL : ogs_sbi_service_from_uri(request->h.uri, NULL);
    /* A notification is about what this NF has asked for */
    if (!northbound && !service)
        return true;

    if (config.out_of_service || is_listed(&config.out_of_service_list, service)) {
        /* TS 29.122 V19.8.0 table 5.2.6-1 does not have the causes of the SBI for the AFs */
        if (northbound)
            reject(stream, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "Service Unavailable", NULL);
        /*
         * TS 29.500 V19.7.1 table 5.2.7.2-1: “The request is rejected due to the unavailability of the NF, and the requester may trigger an
         * immediate re-selection of an alternative NF based on this information.”
         */
        else
            reject(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "Out of service",
                    config.out_of_service ? "NF_FAILOVER" : "NF_SERVICE_FAILOVER");
        return false;
    }
    if (of_service && !is_listed(&config.limited, service))
        return true;
    /*
     * TS 29.500 V19.7.1 clause 6.4.2.2: “This status code should be sent when the NF Service Producer undergoes an overload situation, and it needs
     * to reject HTTP requests.”
     */
    if (config.pending_requests) {
        slot = find_free_pending();
        if (!slot && !is_exempt(request, northbound)) {
            reject(stream, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "Service Unavailable",
                    northbound ? NULL : of_service ? "NF_SERVICE_CONGESTION" : "NF_CONGESTION");
            return false;
        }
    }
    /*
     * TS 29.500 V19.7.1 clause 6.4.2.3: “This status code may be sent, if supported by the server, when the NF Service Producer detects that NF
     * Service Consumers are sending excessive traffic which, if continued over time, may lead to (or may increase) an overload situation in the NF
     * Service Producer.”
     */
    if (config.requests_per_second && is_over_the_rate(request, northbound) && !is_exempt(request, northbound)) {
        reject(stream, OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS, "Too Many Requests",
                northbound ? NULL : of_service ? "NF_SERVICE_CONGESTION_RISK" : "NF_CONGESTION_RISK");
        return false;
    }
    if (slot)
        *slot = ogs_sbi_id_from_stream(stream);
    return true;
}

static bool is_northbound(ogs_sbi_stream_t *stream)
{
    const char *interface = ogs_sbi_server_from_stream(stream)->interface;

    return interface && !strcmp(interface, OGS_SBI_INTERFACE_NAME_NORTHBOUND);
}

static bool is_listed(const service_list_t *list, OpenAPI_service_name_e service)
{
    int i;

    for (i = 0; service && i < list->num; i++)
        if (list->name[i] == service)
            return true;
    return false;
}

static ogs_pool_id_t *find_free_pending(void)
{
    int i;

    if (!pending)
        pending = ogs_calloc(config.pending_requests, sizeof(*pending));
    ogs_assert(pending);
    /* A stream is gone when its request is answered or its connection ends */
    for (i = 0; i < config.pending_requests; i++)
        if (!pending[i] || !ogs_sbi_stream_find_by_id(pending[i]))
            return &pending[i];
    return NULL;
}

static consumer_t *consumer_of(const ogs_sbi_request_t *request, bool northbound);

/* [Implementation-defined] Jaime (UPV): the limit is of each consumer, with the requests of one second at once at most. */
static bool is_over_the_rate(const ogs_sbi_request_t *request, bool northbound)
{
    consumer_t *consumer = consumer_of(request, northbound);
    ogs_time_t now = ogs_get_monotonic_time();

    consumer->allowance += (double)(now - consumer->updated) * config.requests_per_second / OGS_USEC_PER_SEC;
    consumer->allowance = ogs_min(consumer->allowance, config.requests_per_second);
    consumer->updated = now;
    if (consumer->allowance >= 1) {
        consumer->allowance--;
        return false;
    }
    return true;
}

/*
 * [Implementation-defined] Jaime (UPV): the DELETEs, which release resources, and the requests with a priority over the default one are never
 * rejected by the limits, but they count. The priority that an AF gives is not taken.
 */
static bool is_exempt(const ogs_sbi_request_t *request, bool northbound)
{
    const char *priority = northbound ? NULL : ogs_sbi_header_find(request->http.headers, OGS_SBI_CUSTOM_MESSAGE_PRIORITY);

    return !strcmp(request->h.method, OGS_SBI_HTTP_METHOD_DELETE) ||
        (priority && isdigit((unsigned char)*priority) && atoi(priority) < DEFAULT_PRIORITY);
}

/*
 * By its NF instance, or else by the User-Agent. An AF is not an NF, whatever it says. The least recent one goes out when there are too many. The list is from the least to the most recent.
 */
static consumer_t *consumer_of(const ogs_sbi_request_t *request, bool northbound)
{
    char *name = northbound ? NULL : ogs_sbi_peer_info_source(request->http.headers);
    const char *agent = ogs_sbi_header_find(request->http.headers, OGS_SBI_USER_AGENT);
    consumer_t *consumer = NULL;

    if (!name)
        name = ogs_msprintf("%s%s", northbound ? "AF " : "", agent ? agent : "");
    ogs_assert(name);
    ogs_list_for_each(&consumer_list, consumer)
        if (!strcmp(consumer->name, name))
            break;
    if (consumer) {
        ogs_free(name);
        ogs_list_remove(&consumer_list, consumer);
    } else {
        if (ogs_list_count(&consumer_list) >= MAX_NUM_OF_CONSUMER)
            consumer_remove(ogs_list_first(&consumer_list));
        consumer = ogs_calloc(1, sizeof(*consumer));
        ogs_assert(consumer);
        consumer->name = name;
        consumer->allowance = config.requests_per_second;
        consumer->updated = ogs_get_monotonic_time();
    }
    ogs_list_add(&consumer_list, consumer);
    return consumer;
}

static void consumer_remove(consumer_t *consumer)
{
    ogs_list_remove(&consumer_list, consumer);
    ogs_free(consumer->name);
    ogs_free(consumer);
}

static void reject(ogs_sbi_stream_t *stream, int status, const char *title, const char *cause)
{
    OpenAPI_problem_details_t problem;
    ogs_sbi_message_t message;
    ogs_sbi_response_t *response = NULL;
    char seconds[8];

    memset(&problem, 0, sizeof(problem));
    problem.is_status = true;
    problem.status = status;
    problem.title = (char *)title;
    problem.cause = (char *)cause;
    memset(&message, 0, sizeof(message));
    message.http.content_type = (char *)OGS_SBI_CONTENT_PROBLEM_TYPE;
    message.ProblemDetails = &problem;
    response = ogs_sbi_build_response(&message, status);
    ogs_assert(response);
    if (config.retry_after && status != OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR) {
        ogs_snprintf(seconds, sizeof(seconds), "%d", config.retry_after);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_RETRY_AFTER, seconds);
    }
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

/* === Redirection === */

static bool does_not_have_it(const ogs_sbi_request_t *request, const ogs_sbi_response_t *response);
static bool cannot_forward_it(const ogs_sbi_response_t *response);
static bool has_cause(const ogs_sbi_response_t *response, const char *const *causes);
static char *build_location(const char *apiroot, const ogs_sbi_request_t *request);
static void clear_response(ogs_sbi_response_t *response);

void ogs_sbi_availability_redirect(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    ogs_sbi_stream_common_t *common = (ogs_sbi_stream_common_t *)stream;
    const ogs_sbi_request_t *request = NULL;
    bool is_scp = NF_INSTANCE_TYPE(ogs_sbi_self()->nf_instance) == OpenAPI_nf_type_SCP;
    const char *apiroot = NULL;
    char *location = NULL;

    ogs_assert(stream);
    ogs_assert(response);

    if (!config.uri && !config.northbound_uri)
        return;
    request = common->request;
    apiroot = is_northbound(stream) ? config.northbound_uri : config.uri;
    if (!apiroot || !request || !request->h.uri || common->is_relayed)
        return;
    if (!is_scp && !is_northbound(stream) && !ogs_sbi_service_from_uri(request->h.uri, NULL))
        return;
    if (is_scp ? !cannot_forward_it(response) : !does_not_have_it(request, response))
        return;

    location = build_location(apiroot, request);
    clear_response(response);
    response->status = config.permanent ? OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT : OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT;
    ogs_sbi_header_set(response->http.headers, OGS_SBI_LOCATION, location);
    ogs_free(location);
    /*
     * TS 29.500 V19.7.1 clause 6.10.9.1: “An SCP may redirect an HTTP request towards a different SCP by sending a 307 Temporary Redirect or 308
     * Permanent Redirect response to the HTTP client including a RedirectResponse data structure (see TS 29.571 [13]) with the cause attribute set to
     * "SCP_REDIRECTION" and with the targetScp attribute indicating the apiRoot of the SCP towards which the request is redirected.”
     */
    if (is_scp) {
        cJSON *body = cJSON_CreateObject();
        char *text = NULL;

        ogs_assert(body);
        cJSON_AddStringToObject(body, "cause", "SCP_REDIRECTION");
        cJSON_AddStringToObject(body, "targetScp", apiroot);
        text = cJSON_PrintUnformatted(body);
        ogs_assert(text);
        response->http.content = ogs_strdup(text);
        response->http.content_length = strlen(text);
        cJSON_free(text);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
        cJSON_Delete(body);
    } else if (config.nf_instance_id && !is_northbound(stream)) {
        /* TS 29.500 V19.7.1 clause 5.2.3.2.13 */
        char *target = ogs_msprintf("nfinst=%s", config.nf_instance_id);

        ogs_assert(target);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CUSTOM_TARGET_NF_ID, target);
        ogs_free(target);
    }
}

/*
 * [Implementation-defined] Jaime (UPV): the 404 of a resource, but not of a path that the API does not have, and a GET that finds nothing.
 */
static bool does_not_have_it(const ogs_sbi_request_t *request, const ogs_sbi_response_t *response)
{
    static const char *const other[] = { "RESOURCE_URI_STRUCTURE_NOT_FOUND", NULL };

    if (response->status == OGS_SBI_HTTP_STATUS_NOT_FOUND)
        return !has_cause(response, other);
    if (strcmp(request->h.method, OGS_SBI_HTTP_METHOD_GET))
        return false;
    return response->status == OGS_SBI_HTTP_STATUS_NO_CONTENT ||
        (response->status == OGS_SBI_HTTP_STATUS_OK && response->http.content && !strcmp(response->http.content, "[]"));
}

/* [Implementation-defined] Jaime (UPV): what the SCP cannot send to a producer, that another SCP may reach */
static bool cannot_forward_it(const ogs_sbi_response_t *response)
{
    static const char *const causes[] = {
        "TARGET_NF_NOT_REACHABLE", "NRF_NOT_REACHABLE", "NF_DISCOVERY_FAILURE", "NF_DISCOVERY_ERROR", NULL };

    return response->status >= OGS_SBI_HTTP_STATUS_BAD_REQUEST && has_cause(response, causes);
}

static bool has_cause(const ogs_sbi_response_t *response, const char *const *causes)
{
    cJSON *body = response->http.content ? cJSON_Parse(response->http.content) : NULL;
    const char *cause = ogs_sbi_json_get_string(body, "cause");
    bool found = false;

    for (; cause && *causes; causes++)
        found = found || !strcmp(cause, *causes);
    cJSON_Delete(body);
    return found;
}

/* The path of the request, with the parameters that the server took out of it */
static char *build_location(const char *apiroot, const ogs_sbi_request_t *request)
{
    const char *path = strstr(request->h.uri, "://");
    char *query = NULL, *location = NULL;
    ogs_hash_index_t *hi = NULL;

    path = path ? path + strlen("://") + strcspn(path + strlen("://"), "/") : request->h.uri;
    for (hi = ogs_hash_first(request->http.params); hi && !strchr(path, '?'); hi = ogs_hash_next(hi))
        query = ogs_sbi_form_add(query, ogs_hash_this_key(hi), ogs_hash_this_val(hi));
    location = ogs_msprintf("%s%s%s%s", apiroot, path, query ? "?" : "", query ? query : "");
    ogs_assert(location);
    if (query)
        ogs_free(query);
    return location;
}

static void clear_response(ogs_sbi_response_t *response)
{
    if (response->http.content)
        ogs_free(response->http.content);
    response->http.content = NULL;
    response->http.content_length = 0;
    ogs_sbi_http_hash_free(response->http.headers);
    response->http.headers = ogs_hash_make();
    ogs_assert(response->http.headers);
}
