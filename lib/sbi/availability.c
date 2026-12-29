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
} config;

static ogs_list_t consumer_list;
static ogs_pool_id_t *pending;  /* The streams of the requests admitted, up to config.pending_requests. An answered one is gone. */

/* === Configuration === */

static int parse_out_of_service(ogs_yaml_iter_t *parent);
static int parse_services(const char *key, const char *const *names, int num, service_list_t *list);
static int yaml_strings(ogs_yaml_iter_t *parent, const char **value, int max);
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

            rv = parse_services(key, names, yaml_strings(&iter, names, MAX_NUM_OF_SERVICE), &config.limited);
        } else if (!strcmp(key, "retry_after"))
            rv = parse_number(key, ogs_yaml_iter_value(&iter), MAX_RETRY_AFTER, &config.retry_after) ? OGS_OK : OGS_ERROR;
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

/* A string, or a list of up to max strings; -1 if it is something else or it has more */
static int yaml_strings(ogs_yaml_iter_t *parent, const char **value, int max)
{
    ogs_yaml_iter_t iter;
    int n = 0;

    ogs_yaml_iter_recurse(parent, &iter);
    if (ogs_yaml_iter_type(&iter) == YAML_MAPPING_NODE)
        return -1;
    do {
        const char *v = NULL;

        if (ogs_yaml_iter_type(&iter) == YAML_SEQUENCE_NODE && !ogs_yaml_iter_next(&iter))
            break;
        v = ogs_yaml_iter_value(&iter);
        if (!v || n == max)
            return -1;
        value[n++] = v;
    } while (ogs_yaml_iter_type(&iter) == YAML_SEQUENCE_NODE);
    return n;
}

/* A boolean, for the NF, or the names of some services */
static int parse_out_of_service(ogs_yaml_iter_t *parent)
{
    const char *names[MAX_NUM_OF_SERVICE];
    int num = yaml_strings(parent, names, MAX_NUM_OF_SERVICE);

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
    memset(&config, 0, sizeof(config));
}

/* === What the request is for === */

/* The resources that the NFs give in their callback URIs: what this NF has asked for, and not a service that it offers */
static bool is_notification(const ogs_sbi_message_t *message)
{
    static const struct {
        const char *service;
        const char *resource;   /* NULL: the service has only callbacks */
    } callback[] = {
        { OGS_SBI_SERVICE_NAME_NAMF_CALLBACK, NULL },
        { OGS_SBI_SERVICE_NAME_NSMF_CALLBACK, NULL },
        { "nnrf-nfm", OGS_SBI_RESOURCE_NAME_NF_STATUS_NOTIFY },
        { OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION, OGS_SBI_RESOURCE_NAME_MBS_CONTEXT_STATUS_NOTIFY },
        { "nchf-convergedcharging", OGS_SBI_RESOURCE_NAME_MBS_CHARGING_NOTIFY },
        { "nchf-convergedcharging", "pdu-session-charging-notify" },
        { OGS_SBI_SERVICE_NAME_NAMF_MBS_BC, OGS_SBI_RESOURCE_NAME_MBS_CONTEXT_STATUS_NOTIFY },
        { "namf-evts", "amf-event-notify" },
        { OGS_SBI_SERVICE_NAME_NAMF_MBS_COMM, OGS_SBI_RESOURCE_NAME_MBS_COMM_NOTIFY },
        { "namf-mt", OGS_SBI_RESOURCE_NAME_UE_REACHABILITY_INFO_NOTIFY },
        { "npcf-smpolicycontrol", OGS_SBI_RESOURCE_NAME_APPLICATION_DATA_NOTIFY },
    };
    int i;

    if (!message->h.service.name)
        return false;
    for (i = 0; i < OGS_ARRAY_SIZE(callback); i++) {
        if (strcmp(message->h.service.name, callback[i].service))
            continue;
        if (!callback[i].resource)
            return true;
        if (message->h.resource.component[0] && !strcmp(message->h.resource.component[0], callback[i].resource))
            return true;
    }
    return false;
}

/* The service that the URI is of, none if it is not one that this NF offers */
static OpenAPI_service_name_e service_from_uri(const char *uri)
{
    ogs_sbi_message_t message;
    ogs_sbi_header_t header;
    OpenAPI_service_name_e service = OpenAPI_service_name_NULL;
    char *query = NULL;

    memset(&header, 0, sizeof(header));
    header.uri = ogs_strdup(uri);
    ogs_assert(header.uri);
    query = strchr(header.uri, '?');
    if (query)
        *query = 0;

    if (ogs_sbi_parse_header(&message, &header) == OGS_OK && !is_notification(&message))
        service = OpenAPI_service_name_FromString(message.h.service.name);

    ogs_free(header.uri);
    ogs_sbi_header_free(&header);
    return service;
}

/* The NF instance of the 3gpp-Sbi-NF-Peer-Info header of the request (TS 29.500 V19.7.1 clause 5.2.3.2.21); NULL if it has none */
static char *peer_info_source(const ogs_sbi_request_t *request)
{
    ogs_sbi_peer_info_t info;
    const char *value = ogs_sbi_header_find(request->http.headers, OGS_SBI_CUSTOM_NF_PEER_INFO);

    if (!value || !ogs_sbi_peer_info_parse(&info, value) || !info.srcinst[0])
        return NULL;
    return ogs_strdup(info.srcinst);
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
    service = northbound ? OpenAPI_service_name_NULL : service_from_uri(request->h.uri);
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
    char *name = northbound ? NULL : peer_info_source(request);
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
