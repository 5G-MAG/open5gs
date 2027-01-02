/*
 * Copyright (C) 2019-2025 by Sukchan Lee <acetcom@gmail.com>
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

static int sepp_discover_handler(
        int status, ogs_sbi_response_t *response, void *data);

static void build_default_discovery_parameter(
        ogs_sbi_request_t *request,
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option);

/*
 * TS 29.500 V19.7.1 clause 5.2.7.2: “If the received HTTP request contains
 * unsupported content format, the NF shall reject the HTTP request with the
 * HTTP status code "415 Unsupported Media Type".”
 */
static bool is_supported_content(const ogs_sbi_request_t *request)
{
    static const char *types[] = {
        OGS_SBI_CONTENT_JSON_TYPE, OGS_SBI_CONTENT_PROBLEM_TYPE,
        OGS_SBI_CONTENT_PATCH_TYPE, OGS_SBI_CONTENT_MERGE_PATCH_TYPE,
        OGS_SBI_CONTENT_3GPPHAL_TYPE, OGS_SBI_CONTENT_MULTIPART_TYPE,
        OGS_SBI_CONTENT_FORM_TYPE,
    };
    const char *type =
        ogs_sbi_header_find(request->http.headers, OGS_SBI_CONTENT_TYPE);
    size_t len;
    int i;

    if (!request->http.content_length || !type)
        return true;
    len = strcspn(type, "; \t");
    for (i = 0; i < OGS_ARRAY_SIZE(types); i++)
        if (len == strlen(types[i]) && !ogs_strncasecmp(type, types[i], len))
            return true;
    return false;
}

/*
 * TS 29.500 V19.7.1 clause 5.2.7.2: “A request using an HTTP method which is not supported by any resource of a given 5GC SBI API shall be rejected with the HTTP status code "501 Not Implemented".”
 *
 * The methods are the ones that the OpenAPI specification of each API has (Release 19). An API that is not here uses all the ones of clause 5.2.7.1, or it
 * is not of 3GPP.
 */
static bool uri_is_of_service(const char *uri, const char *service)
{
    size_t len = strlen(service);

    /* The target of a request is a path (RFC 9112 section 3.2.1). Any other form is not taken as of a service here. */
    return uri[0] == '/' && !strncmp(uri + 1, service, len) && strchr("/?#", uri[1 + len]);
}

static bool is_supported_method(const ogs_sbi_request_t *request)
{
    static const struct {
        const char *service;
        const char *methods;
    } apis[] = {
        { "namf-comm", "POST PUT DELETE" },
        { "namf-evts", "POST PATCH DELETE" },
        { "namf-loc", "POST" },
        { "namf-mbs-bc", "POST DELETE" },
        { "namf-mbs-comm", "POST" },
        { "namf-mt", "GET POST PUT" },
        { "nausf-auth", "POST PUT DELETE" },
        { "nmbsmf-mbssession", "POST PATCH DELETE" },
        { "nmbsmf-tmgi", "POST DELETE" },
        { "nnrf-disc", "GET POST DELETE" },
        { "nnssf-nsselection", "GET" },
        { "npcf-am-policy-control", "GET POST DELETE" },
        { "npcf-bdtpolicycontrol", "GET POST PATCH DELETE" },
        { "npcf-mbspolicyauth", "GET POST PATCH DELETE" },
        { "npcf-mbspolicycontrol", "GET POST DELETE" },
        { "npcf-smpolicycontrol", "GET POST" },
        { "nsmf-pdusession", "POST" },
        { "nudm-ueau", "GET POST PUT" },
    };
    const char *methods = "GET POST PUT PATCH DELETE OPTIONS";
    const char *method = request->h.method, *found = NULL;
    int i;

    if (!method || !request->h.uri)
        return true;
    for (i = 0; i < OGS_ARRAY_SIZE(apis); i++)
        if (uri_is_of_service(request->h.uri, apis[i].service))
            methods = apis[i].methods;

    for (found = methods; *found; found += strspn(found, " ")) {
        size_t len = strcspn(found, " ");

        if (len == strlen(method) && !strncmp(found, method, len))
            return true;
        found += len;
    }
    return false;
}

/*
 * RFC 9110 section 12.5.1. What a GET gives is JSON, or JSON with the links of
 * TS 29.501. The weight of a type can only leave it out when it is zero.
 */
static bool is_acceptable(const ogs_sbi_request_t *request)
{
    static const char *types[] = {
        "*/*", "application/*",
        OGS_SBI_CONTENT_JSON_TYPE, OGS_SBI_CONTENT_3GPPHAL_TYPE,
    };
    const char *p = ogs_sbi_header_find(request->http.headers, OGS_SBI_ACCEPT);
    int i;

    if (!p || !request->h.method ||
        strcmp(request->h.method, OGS_SBI_HTTP_METHOD_GET))
        return true;

    for (p += strspn(p, ", \t"); *p; p += strspn(p, ", \t")) {
        size_t all = strcspn(p, ","), len = strcspn(p, ",; \t");
        const char *q = NULL;

        for (i = 0; i < OGS_ARRAY_SIZE(types); i++)
            if (len == strlen(types[i]) && !ogs_strncasecmp(p, types[i], len))
                break;
        for (q = p + len; q < p + all; q++)
            if (!ogs_strncasecmp(q, "q=", 2) && strchr("; \t", q[-1]))
                break;
        if (i < OGS_ARRAY_SIZE(types) && (q >= p + all || atof(q + 2) > 0))
            return true;
        p += all;
    }
    return false;
}

static void send_unsupported_content(
        ogs_sbi_stream_t *stream, const ogs_sbi_request_t *request)
{
    OpenAPI_problem_details_t problem;
    ogs_sbi_message_t message;
    ogs_sbi_response_t *response = NULL;

    memset(&problem, 0, sizeof(problem));
    problem.is_status = true;
    problem.status = OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE;
    problem.title = (char *)"Unsupported Media Type";
    memset(&message, 0, sizeof(message));
    message.http.content_type = (char *)OGS_SBI_CONTENT_PROBLEM_TYPE;
    message.ProblemDetails = &problem;

    response = ogs_sbi_build_response(&message, problem.status);
    ogs_assert(response);
    /*
     * [Implementation-defined] Jaime (UPV): Accept-Patch has the patch
     * documents that the NF reads, and not the one of the target resource,
     * which is not known until the request is parsed.
     */
    if (request->h.method &&
        !strcmp(request->h.method, OGS_SBI_HTTP_METHOD_PATCH))
        ogs_sbi_header_set(response->http.headers, OGS_SBI_ACCEPT_PATCH,
                OGS_SBI_CONTENT_PATCH_TYPE ", "
                OGS_SBI_CONTENT_MERGE_PATCH_TYPE);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

/*
 * TS 29.501 V19.5.0 clause 6.2: “The occurrence of the same name (or key) twice
 * within such a structure shall be an error and the message shall be rejected.”
 * The parts of a multipart content are looked at when they are parsed.
 */
static bool has_repeated_name(const ogs_sbi_request_t *request)
{
    const char *type =
        ogs_sbi_header_find(request->http.headers, OGS_SBI_CONTENT_TYPE);
    cJSON *json = NULL;
    bool found = false;

    if (!request->http.content || !type || !strstr(type, "json"))
        return false;
    json = cJSON_ParseWithLength(
            request->http.content, request->http.content_length);
    found = ogs_sbi_json_has_repeated_name(json);
    cJSON_Delete(json);
    return found;
}

int ogs_sbi_server_handler(ogs_sbi_request_t *request, void *data)
{
    ogs_event_t *e = NULL;
    ogs_sbi_stream_t *stream = NULL;
    int rv;

    ogs_assert(request);
    ogs_assert(data);

    if (!is_supported_content(request)) {
        ogs_error("[%s] %s: unsupported Content-Type",
                request->h.method, request->h.uri);
        stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(data));
        ogs_assert(stream);
        send_unsupported_content(stream, request);
        return OGS_OK;
    }

    /*
     * A request that carries a Client Credentials Assertion is answered 403 by the NF itself when the assertion does not hold (or does
     * not match the access token), before the request reaches the state machine.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 6.7.5.2.
     */
    if (ogs_sbi_oauth2_cca_reject(request, data))
        return OGS_OK;

    /*
     * An NF that is set to require an access token answers a request that has none, or an invalid one, itself: 401 or 403 with
     * the challenge, before the request reaches the state machine (nothing changes without "oauth2.require_token").
     * Basis: 3GPP TS 29.500 V19.7.1, clause 6.7.3.
     */
    if (ogs_sbi_oauth2_config()->require_token &&
            ogs_sbi_oauth2_server_reject(request, data))
        return OGS_OK;

    stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(data));
    ogs_assert(stream);
    if (!ogs_sbi_availability_admit(request, stream))
        return OGS_OK;

    if (!is_supported_method(request) || !is_acceptable(request)) {
        int status = is_supported_method(request) ?
            OGS_SBI_HTTP_STATUS_NOT_ACCEPTABLE :
            OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED;

        stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(data));
        ogs_assert(stream);
        ogs_assert(true == ogs_sbi_server_send_error(stream, status, NULL,
                status == OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED ?
                    "Not Implemented" : "Not Acceptable",
                request->h.method, NULL));
        return OGS_OK;
    }

    /* The JSON of a request is looked at after the checks that cost nothing, and after the ones of the access token */
    if (has_repeated_name(request)) {
        ogs_error("[%s] %s: repeated names in the JSON content",
                request->h.method, request->h.uri);
        stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(data));
        ogs_assert(stream);
        ogs_assert(true == ogs_sbi_server_send_error(stream,
                OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL, "Invalid content",
                "An object has the same name twice", "INVALID_MSG_FORMAT"));
        return OGS_OK;
    }

    e = ogs_event_new(OGS_EVENT_SBI_SERVER);
    ogs_assert(e);

    e->sbi.request = request;
    e->sbi.data = data;

    rv = ogs_queue_push(ogs_app()->queue, e);
    if (rv != OGS_OK) {
        ogs_error("ogs_queue_push() failed:%d", (int)rv);
        ogs_sbi_request_free(request);
        ogs_event_free(e);
        return OGS_ERROR;
    }

    return OGS_OK;
}

int ogs_sbi_client_handler(
        int status, ogs_sbi_response_t *response, void *data)
{
    ogs_event_t *e = NULL;
    int rv;

    if (status != OGS_OK) {
        ogs_log_message(
                status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "ogs_sbi_client_handler() failed [%d]", status);
        return OGS_ERROR;
    }

    ogs_assert(response);

    e = ogs_event_new(OGS_EVENT_SBI_CLIENT);
    ogs_assert(e);
    e->sbi.response = response;
    e->sbi.data = data;

    rv = ogs_queue_push(ogs_app()->queue, e);
    if (rv != OGS_OK) {
        ogs_error("ogs_queue_push() failed:%d", (int)rv);
        ogs_sbi_response_free(response);
        ogs_event_free(e);
        return OGS_ERROR;
    }

    return OGS_OK;
}

/*
 * TS 29.500 V19.7.1 table 5.2.7.2-1: the NF instance has not done anything with
 * the request, and another one can.
 */
static bool is_refused_by_instance(const ogs_sbi_response_t *response)
{
    static const char *causes[] = {
        "TARGET_NF_NOT_REACHABLE", "NF_FAILOVER", "NF_SERVICE_FAILOVER",
    };
    cJSON *body = NULL;
    const char *cause = NULL;
    bool rc = false;
    int i;

    if (response->status == OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE ||
        response->status == OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS)
        return true;
    if (response->status != OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT &&
        response->status != OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR)
        return false;

    body = response->http.content ? cJSON_Parse(response->http.content) : NULL;
    cause = ogs_sbi_json_get_string(body, "cause");
    for (i = 0; cause && i < OGS_ARRAY_SIZE(causes); i++)
        if (!strcmp(cause, causes[i]))
            rc = true;
    cJSON_Delete(body);
    return rc;
}

/* The destination of the request is the NF instance that it is sent to now (TS 29.500 V19.7.1 clause 5.2.3.2.21) */
static void reset_peer_destination(
        ogs_sbi_request_t *request, const char *nf_instance_id)
{
    ogs_sbi_peer_info_t info;
    const char *value = ogs_sbi_header_find(
            request->http.headers, OGS_SBI_CUSTOM_NF_PEER_INFO);

    if (value && ogs_sbi_peer_info_parse(&info, value)) {
        char *built = NULL;

        info.dstinst[0] = info.dstservinst[0] = info.dstfqdn[0] = '\0';
        built = ogs_sbi_peer_info_build(&info);
        ogs_sbi_header_replace(
                request->http.headers, OGS_SBI_CUSTOM_NF_PEER_INFO, built);
        if (built)
            ogs_free(built);
    }
    ogs_sbi_request_set_peer_destination(request, nf_instance_id, NULL);
}

/*
 * TS 29.500 V19.7.1 clause 6.4.2.1: “If possible, traffic diversion shall
 * always be preferred to throttling”. It is possible for the request that
 * chooses the NF instance: the ones that follow are for what it has there.
 * The NF instance that takes it is chosen as the first one is, by priority
 * and weight (TS 29.510 V19.8.0 Table 6.1.6.2.2-1), among those that were not
 * asked. [Implementation-defined] Jaime (UPV): each one is asked once, until
 * one takes the request.
 */
static bool divert(ogs_sbi_xact_t *xact, const ogs_sbi_response_t *response)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_client_t *client = NULL;
    ogs_sbi_request_t *request = xact->request;
    OpenAPI_nf_type_e nf_type =
        ogs_sbi_service_name_to_nf_type(xact->service_name);
    char **asked = NULL;
    int num_of_asked = 0;

    if (!xact->selected_nf_instance_id || !request->h.service.name ||
        !is_refused_by_instance(response))
        return false;

    /* The ones asked before, and the one that refused it now */
    num_of_asked = xact->num_of_asked_nf_instance_id + 1;
    asked = ogs_realloc(xact->asked_nf_instance_id, num_of_asked * sizeof(*asked));
    ogs_assert(asked);
    xact->asked_nf_instance_id = asked;
    asked[num_of_asked - 1] = ogs_strdup(xact->selected_nf_instance_id);
    ogs_assert(asked[num_of_asked - 1]);
    xact->num_of_asked_nf_instance_id = num_of_asked;

    /* One without a client for the service is left out, as it cannot take the request */
    while (!client) {
        nf_instance = ogs_sbi_nf_instance_select_another(nf_type,
                xact->requester_nf_type, xact->discovery_option,
                ogs_random32(), (const char *const *)asked, num_of_asked);
        if (!nf_instance)
            break;
        client = ogs_sbi_client_find_by_service_name(nf_instance,
                request->h.service.name, request->h.api.version);
        if (!client) {
            asked = ogs_realloc(asked, (num_of_asked + 1) * sizeof(*asked));
            ogs_assert(asked);
            xact->asked_nf_instance_id = asked;
            asked[num_of_asked] = ogs_strdup(nf_instance->id);
            ogs_assert(asked[num_of_asked]);
            xact->num_of_asked_nf_instance_id = ++num_of_asked;
        }
    }
    if (!client)
        return false;

    ogs_warn("[%s] %s: status %d, now to [%s]", request->h.method,
            request->h.uri, response->status, nf_instance->id);
    ogs_free(xact->selected_nf_instance_id);
    xact->selected_nf_instance_id = ogs_strdup(nf_instance->id);
    ogs_assert(xact->selected_nf_instance_id);
    OGS_SBI_SETUP_NF_INSTANCE(
            xact->sbi_object->service_name_array[xact->service_name],
            nf_instance);
    ogs_free(request->h.uri);
    request->h.uri = NULL;
    /* It can be only for the other one */
    ogs_sbi_header_replace(
            request->http.headers, OGS_SBI_AUTHORIZATION, NULL);
    reset_peer_destination(request, nf_instance->id);
    return ogs_sbi_send_request_with_sepp_discovery(client, xact);
}

/*
 * The response to the request of a transaction, whose id is data. It is sent
 * to another NF instance, if the one that it was sent to was too busy for it,
 * before the NF gets it.
 */
static int xact_handler(int status, ogs_sbi_response_t *response, void *data)
{
    ogs_sbi_xact_t *xact = NULL;

    if (status != OGS_OK)
        return ogs_sbi_client_handler(status, response, data);

    xact = ogs_sbi_xact_find_by_id(OGS_POINTER_TO_UINT(data));
    if (xact && xact->request && divert(xact, response)) {
        ogs_sbi_response_free(response);
        return OGS_OK;
    }
    return ogs_sbi_client_handler(status, response, data);
}

static int client_discover_cb(
        int status, ogs_sbi_response_t *response, void *data)
{
    int rv;
    ogs_event_t *e = NULL;

    ogs_sbi_xact_t *xact = NULL;
    ogs_pool_id_t xact_id = 0;
    ogs_sbi_object_t *sbi_object = NULL;
    OpenAPI_service_name_e service_name = OpenAPI_service_name_NULL;
    ogs_sbi_discovery_option_t *discovery_option = NULL;
    OpenAPI_nf_type_e target_nf_type = OpenAPI_nf_type_NULL;
    OpenAPI_nf_type_e requester_nf_type = OpenAPI_nf_type_NULL;

    ogs_hash_index_t *hi = NULL;
    char *producer_id = NULL;

    xact_id = OGS_POINTER_TO_UINT(data);
    ogs_assert(xact_id >= OGS_MIN_POOL_ID && xact_id <= OGS_MAX_POOL_ID);

    xact = ogs_sbi_xact_find_by_id(xact_id);
    if (!xact) {
        ogs_error("SBI transaction has already been removed");
        if (response)
            ogs_sbi_response_free(response);
        return OGS_ERROR;
    }

    sbi_object = xact->sbi_object;
    ogs_assert(sbi_object);
    service_name = xact->service_name;
    ogs_assert(service_name);
    target_nf_type = ogs_sbi_service_name_to_nf_type(service_name);
    ogs_assert(target_nf_type);
    requester_nf_type = xact->requester_nf_type;
    ogs_assert(requester_nf_type);

    discovery_option = xact->discovery_option;

    if (status != OGS_OK) {
        ogs_log_message(
                status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "ogs_sbi_client_handler() failed [%d]", status);
        ogs_sbi_xact_remove(xact);
        return OGS_ERROR;
    }

    ogs_assert(response);

    /* Check if 3gpp-Sbi-Producer-Id in HTTP2 Header */
    for (hi = ogs_hash_first(response->http.headers);
            hi; hi = ogs_hash_next(hi)) {
        if (!ogs_strcasecmp(ogs_hash_this_key(hi), OGS_SBI_CUSTOM_PRODUCER_ID)) {
            producer_id = ogs_hash_this_val(hi);
            break;
        }
    }

    /* Added newly discovered NF Instance */
    if (producer_id) {
        ogs_sbi_nf_instance_t *nf_instance =
            ogs_sbi_nf_instance_find(producer_id);
        if (!nf_instance) {
            nf_instance = ogs_sbi_nf_instance_add();
            ogs_assert(nf_instance);

            ogs_sbi_nf_instance_set_id(nf_instance, producer_id);
            ogs_sbi_nf_instance_set_type(nf_instance, target_nf_type);

            switch (target_nf_type) {
            case OpenAPI_nf_type_SMF:
                if (discovery_option &&
                    discovery_option->num_of_snssais && discovery_option->dnn &&
                    discovery_option->tai_presence == true) {
    /*
     * If we assume that SMF is executed first and then AMF is executed,
     * AMF will not have SMF information, so it needs to discover SMF
     * through NFDiscovery instead of the subscription notification.
     *
     * Let's assume that in smfInfo, TAC is set to 1 and 2, and two SMFs are
     * executed. In this case, TAI will be added to the discovery option and
     * will be performed during the NFDiscovery process.
     *
     * If the first SMF is discovered with TAC 1 in conjunction with SCP,
     * AMF will remember this SMF through Producer-Id. However, if the second
     * SMF with TAC 2 is discovered, the previously discovered SMF with TAC 1
     * will be selected.
     *
     * Therefore, to avoid such a situation, we reflect the contents of
     * the discovery option in NFProfile. For SMF, we record the s_nssai, dnn,
     * and tai information in the ogs_sbi_smf_info_t structure, which is created
     * as ogs_sbi_nf_info_t. Then, when we try to find the second SMF
     * with TAC 2, we compare these values in the amf_sbi_select_nf() function,
     * allowing us to discover a new SMF.
     */
                    ogs_sbi_nf_info_t *nf_info = NULL;
                    ogs_sbi_smf_info_t *smf_info = NULL;

                    nf_info = ogs_sbi_nf_info_add(
                            &nf_instance->nf_info_list, OpenAPI_nf_type_SMF);
                    ogs_assert(nf_info);

                    smf_info = &nf_info->smf;
                    ogs_assert(smf_info);

                    smf_info->slice[0].dnn[0] =
                        ogs_strdup(discovery_option->dnn);
                    ogs_assert(smf_info->slice[0].dnn[0]);
                    smf_info->slice[0].num_of_dnn++;

                    memcpy(&smf_info->slice[0].s_nssai,
                            &discovery_option->snssais[0],
                            sizeof(ogs_s_nssai_t));
                    smf_info->num_of_slice++;

                    memcpy(&smf_info->nr_tai[0],
                            &discovery_option->tai, sizeof(ogs_5gs_tai_t));
                    smf_info->num_of_nr_tai++;
                }
                break;
            default:
                break;
            }

            ogs_sbi_nf_fsm_init(nf_instance);

            ogs_info("[%s] (SCP-discover) NF registered [%s]",
                    nf_instance->nf_type ?
                        OpenAPI_nf_type_ToString(nf_instance->nf_type) : "NULL",
                    nf_instance->id);
        } else {
            ogs_warn("[%s] (SCP-discover) NF has already been added [%s]",
                    OpenAPI_nf_type_ToString(nf_instance->nf_type),
                    nf_instance->id);
            if (!OGS_FSM_CHECK(&nf_instance->sm, ogs_sbi_nf_state_registered)) {
                ogs_error("[%s] (SCP-discover) NF invalid state [%s]",
                        OpenAPI_nf_type_ToString(nf_instance->nf_type),
                        nf_instance->id);
            }
        }

        OGS_SBI_SETUP_NF_INSTANCE(
                sbi_object->service_name_array[service_name], nf_instance);
    }

    e = ogs_event_new(OGS_EVENT_SBI_CLIENT);
    ogs_assert(e);
    e->sbi.response = response;
    e->sbi.data = data;

    rv = ogs_queue_push(ogs_app()->queue, e);
    if (rv != OGS_OK) {
        ogs_error("ogs_queue_push() failed:%d", (int)rv);
        ogs_sbi_response_free(response);
        ogs_event_free(e);
        return OGS_ERROR;
    }

    return OGS_OK;
}

void ogs_sbi_set_discovery_mbs_headers(
        ogs_sbi_request_t *request, ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_assert(request);

    if (!discovery_option)
        return;

    /* The value of a discovery header is encoded as the discovery parameter is: the JSON array of the MbsSessionId and the number of
     * the Area Session ID.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.3.2.7. */
    if (discovery_option->mbs_session_id_list)
        ogs_sbi_header_set(request->http.headers,
                OGS_SBI_CUSTOM_DISCOVERY_MBS_SESSION_ID_LIST,
                discovery_option->mbs_session_id_list);

    if (discovery_option->has_area_session_id) {
        char v[8];

        ogs_snprintf(v, sizeof(v), "%u", discovery_option->area_session_id);
        ogs_sbi_header_set(request->http.headers,
                OGS_SBI_CUSTOM_DISCOVERY_AREA_SESSION_ID, v);
    }
}

/*
 * The tai-list of a discovery goes to the SCP in a header named after the parameter, percent-encoded as the tai is.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.3.2.7.
 */
static void set_discovery_tai_list_header(
        ogs_sbi_request_t *request, ogs_sbi_discovery_option_t *discovery_option)
{
    char *v, *encoded;

    if (!discovery_option || !discovery_option->num_of_tai_list)
        return;

    v = ogs_sbi_discovery_option_build_tai_list(discovery_option);
    encoded = v ? ogs_sbi_url_encode(v) : NULL;

    if (encoded)
        ogs_sbi_header_set(request->http.headers,
                OGS_SBI_CUSTOM_DISCOVERY_TAI_LIST, encoded);
    else
        ogs_error("build failed: tai-list(%d)",
                discovery_option->num_of_tai_list);
    if (encoded)
        ogs_free(encoded);
    if (v)
        ogs_free(v);
}

/*
 * The supported-features of a discovery go to the SCP in a header named after the parameter, as the parameter has them.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.3.2.7.
 */
static void set_discovery_supported_features_header(
        ogs_sbi_request_t *request, ogs_sbi_discovery_option_t *discovery_option)
{
    char *v;

    if (!discovery_option || !discovery_option->supported_features)
        return;

    v = ogs_uint64_to_string(discovery_option->supported_features);
    if (v) {
        ogs_sbi_header_set(request->http.headers,
                OGS_SBI_CUSTOM_DISCOVERY_SUPPORTED_FEATURES, v);
        ogs_free(v);
    } else
        ogs_error("ogs_uint64_to_string[0x%llx] failed",
                (long long)discovery_option->supported_features);
}

int ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact)
{
    bool rc;
    ogs_sbi_client_t *client = NULL, *scp_client = NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_sbi_object_t *sbi_object = NULL;
    OpenAPI_service_name_e service_name = OpenAPI_service_name_NULL;
    ogs_sbi_discovery_option_t *discovery_option = NULL;
    ogs_sbi_request_t *request = NULL;

    OpenAPI_nf_type_e target_nf_type = OpenAPI_nf_type_NULL;
    OpenAPI_nf_type_e requester_nf_type = OpenAPI_nf_type_NULL;
    char *apiroot = NULL;

    sbi_object = xact->sbi_object;
    ogs_assert(sbi_object);
    service_name = xact->service_name;
    ogs_assert(service_name);
    target_nf_type = ogs_sbi_service_name_to_nf_type(service_name);
    ogs_assert(target_nf_type);
    requester_nf_type = xact->requester_nf_type;
    ogs_assert(requester_nf_type);
    request = xact->request;
    ogs_assert(request);

    /*
     * If the NF associated this transaction with an inbound server
     * stream (by assigning xact->assoc_stream_id before calling us),
     * register the transaction on that stream's outbound xact list.
     *
     * When the inbound stream is later closed by the peer (HTTP/2
     * RST_STREAM, connection drop) before the upstream NF response
     * arrives, stream_remove() walks the list and cancels every
     * outstanding transaction. The response timer is returned to
     * the pool immediately rather than holding a slot until the
     * SBI client wait timeout, so a burst of short-lived inbound
     * requests cannot pile up enough pending timers to exhaust the
     * pool (issues #4472 and #4473).
     *
     * Transactions with no inbound stream (e.g. NRF discovery
     * initiated by the NF itself, status notifications) leave
     * assoc_stream_id at OGS_INVALID_POOL_ID and the helper is a
     * no-op (returns OGS_OK).
     *
     * If attach reports failure (originating stream already
     * closed), we DO NOT abort the upstream send and we DO NOT
     * propagate the failure to the NF caller: most NF wrappers
     * treat any non-OK return as a hard send failure and remove
     * the transaction, which would orphan an upstream request
     * already on the wire. The diagnostic context (xact id,
     * stream id, service type, file:line) is already emitted by
     * ogs_sbi_server_attach_xact() itself and by the ogs_error()
     * below, so the situation is observable without changing the
     * caller-visible return code. If a response later arrives,
     * the NF response handler will see no stream and drop it
     * through the existing "STREAM has already been removed"
     * path.
     */
    if (ogs_sbi_server_attach_xact(xact) != OGS_OK) {
        ogs_error("ogs_sbi_discover_and_send: attach failed, "
                "proceeding with upstream send "
                "[xact:%d,assoc_stream_id:%d,service:%s]",
                (int)xact->id, (int)xact->assoc_stream_id,
                OpenAPI_service_name_ToString(service_name));
        /* fall through — upstream send must still happen */
    }

    discovery_option = xact->discovery_option;

    /* SCP Availability */
    if (ogs_sbi_self()->client_delegated_config.nrf.disc ==
            OGS_SBI_CLIENT_DELEGATED_AUTO) {
        scp_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance);
    } else if (ogs_sbi_self()->client_delegated_config.nrf.disc ==
            OGS_SBI_CLIENT_DELEGATED_YES) {
        scp_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance);
        ogs_assert(scp_client);
    }

/*
 * Issue #3470
 *
 * Previously, nf_instance pointers were stored in nf_type_array and
 * service_name_array. This led to a dangling pointer problem when an
 * nf_instance was removed via ogs_sbi_nf_instance_remove().
 *
 * To resolve this, we now store nf_instance_id instead, and use
 * ogs_sbi_nf_instance_find(nf_instance_id) to verify the validity of an
 * nf_instance.
 */
    nf_instance = OGS_SBI_GET_NF_INSTANCE(
            sbi_object->service_name_array[service_name]);
    ogs_debug("OGS_SBI_GET_NF_INSTANCE [nf_instance:%p,service_name:%s]",
            nf_instance, OpenAPI_service_name_ToString(service_name));
    if (!nf_instance) {
        nf_instance = ogs_sbi_nf_instance_find_by_discovery_param(
                        target_nf_type, requester_nf_type, discovery_option);
        ogs_debug("ogs_sbi_nf_instance_find_by_discovery_param() "
                "[nf_instance:%p,service_name:%s]",
                nf_instance, OpenAPI_service_name_ToString(service_name));
        if (nf_instance)
            OGS_SBI_SETUP_NF_INSTANCE(
                    sbi_object->service_name_array[service_name], nf_instance);
        if (nf_instance && !request->h.uri && !xact->selected_nf_instance_id) {
            xact->selected_nf_instance_id = ogs_strdup(nf_instance->id);
            ogs_assert(xact->selected_nf_instance_id);
        }
    }

    /*
     * The NF instance that the request is sent to is its destination.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.3.2.21.
     */
    if (request->h.uri == NULL && nf_instance)
        ogs_sbi_request_set_peer_destination(request, nf_instance->id, NULL);
    else if (request->h.uri == NULL && discovery_option && discovery_option->target_nf_instance_id)
        ogs_sbi_request_set_peer_destination(request, discovery_option->target_nf_instance_id, NULL);

    /* Target Client */
    if (request->h.uri == NULL) {
        if (nf_instance) {
            client = ogs_sbi_client_find_by_service_name(nf_instance,
                    request->h.service.name, request->h.api.version);
        }
    } else {
        OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
        char *fqdn = NULL;
        uint16_t fqdn_port = 0;
        ogs_sockaddr_t *addr = NULL, *addr6 = NULL;

        rc = ogs_sbi_getaddr_from_uri(
                &scheme, &fqdn, &fqdn_port, &addr, &addr6, request->h.uri);
        if (rc == false || scheme == OpenAPI_uri_scheme_NULL) {
            ogs_error("Invalid URL [%s]", request->h.uri);
            return OGS_ERROR;
        }
        client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);

        ogs_free(fqdn);
        ogs_freeaddrinfo(addr);
        ogs_freeaddrinfo(addr6);

        if (!client) {
            ogs_fatal("No Client : [%s]", request->h.uri);
            ogs_assert_if_reached();
        }
    }

    if (scp_client) {
        /*************************
         * INDIRECT COMMUNICATION
         *************************/
        build_default_discovery_parameter(
            request, service_name, discovery_option);

        if (client) {
            /*
             * If `client` instance is available,
             * 3gpp-Sbi-Target-apiRoot is added to HTTP header.
             */
            apiroot = ogs_sbi_client_apiroot(client);
            ogs_assert(apiroot);

            ogs_debug("apiroot [%s]", apiroot);
            ogs_sbi_header_set(request->http.headers,
                    OGS_SBI_CUSTOM_TARGET_APIROOT, apiroot);

            ogs_free(apiroot);

            rc = ogs_sbi_client_send_via_scp_or_sepp(
                    scp_client, ogs_sbi_client_handler, request,
                    OGS_UINT_TO_POINTER(xact->id));
            ogs_expect(rc == true);
            return (rc == true) ? OGS_OK : OGS_ERROR;

        } else {
            /*
             * If no `client` instance,
             *
             * Discovery-*** is added to HTTP header.
             */
            if (discovery_option &&
                discovery_option->target_nf_instance_id) {
                ogs_debug("target_nf_instance_id [%s]",
                        discovery_option->target_nf_instance_id);
                ogs_sbi_header_set(request->http.headers,
                        OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_INSTANCE_ID,
                        discovery_option->target_nf_instance_id);
            } else if (nf_instance && nf_instance->id) {
                ogs_sbi_header_set(request->http.headers,
                        OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_INSTANCE_ID,
                        nf_instance->id);
                ogs_debug("nf_instance->id [%s]", nf_instance->id);
            }

            if (discovery_option && discovery_option->num_of_snssais) {
                bool rc = false;
                char *v = ogs_sbi_discovery_option_build_snssais(
                        discovery_option);
                ogs_expect(v);

                if (v) {
                    char *encoded = ogs_sbi_url_encode(v);
                    ogs_expect(encoded);
                    ogs_debug("snssai [%s]", v);

                    if (encoded) {
            /*
             * In http.params, the CURL library automatically encodes the URL.
             * http.headers implements open5gs to directly encode URLs.
             *
             * Since it is http.headers,
             * we need to encode `v` using ogs_sbi_url_encode();
             */
                        ogs_sbi_header_set(request->http.headers,
                                OGS_SBI_CUSTOM_DISCOVERY_SNSSAIS, encoded);
                        ogs_free(encoded);

                        rc = true;
                    }
                    ogs_free(v);
                }

                if (rc == false)
                    ogs_error("build failed: snssais(%d)[SST:%d SD:0x%x]",
                                discovery_option->num_of_snssais,
                                discovery_option->snssais[0].sst,
                                discovery_option->snssais[0].sd.v);
            }

            if (discovery_option && discovery_option->dnn) {
                ogs_debug("dnn [%s]", discovery_option->dnn);
                ogs_sbi_header_set(request->http.headers,
                        OGS_SBI_CUSTOM_DISCOVERY_DNN, discovery_option->dnn);
            }

            if (discovery_option && discovery_option->tai_presence) {
                bool rc = false;
                char *v = ogs_sbi_discovery_option_build_tai(discovery_option);
                ogs_expect(v);


                if (v) {
                    char *encoded = ogs_sbi_url_encode(v);
                    ogs_expect(encoded);
                    ogs_debug("tai [%s]", v);

                    if (encoded) {
                        ogs_sbi_header_set(request->http.headers,
                                OGS_SBI_CUSTOM_DISCOVERY_TAI, encoded);
                        ogs_free(encoded);

                        rc = true;
                    }
                    ogs_free(v);
                }

                if (rc == false)
                    ogs_error("build failed: tai[PLMN_ID:%06x,TAC:%d]",
                                ogs_plmn_id_hexdump(
                                    &discovery_option->tai.plmn_id),
                                discovery_option->tai.tac.v);
            }

            if (discovery_option && discovery_option->preferred_tai_presence) {
                char *v = ogs_sbi_discovery_option_build_preferred_tai(discovery_option);
                char *encoded = v ? ogs_sbi_url_encode(v) : NULL;

                if (encoded)
                    ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_PREFERRED_TAI, encoded);
                else
                    ogs_error("build failed: preferred-tai");
                if (encoded)
                    ogs_free(encoded);
                if (v)
                    ogs_free(v);
            }

            if (discovery_option && discovery_option->preferred_nf_instances)
                ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_PREFERRED_NF_INSTANCES,
                        discovery_option->preferred_nf_instances);

            if (discovery_option && discovery_option->preferred_locality)
                ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_PREFERRED_LOCALITY,
                        discovery_option->preferred_locality);

            if (discovery_option && discovery_option->num_of_preferred_collocated_nf_types) {
                char *v = ogs_sbi_discovery_option_build_preferred_collocated_nf_types(discovery_option);

                ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_PREFERRED_COLLOCATED_NF_TYPES, v);
                ogs_free(v);
            }

            if (discovery_option && discovery_option->pgw_ind_presence)
                ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_PGW_IND,
                        discovery_option->pgw_ind ? "true" : "false");

            if (discovery_option && discovery_option->preferred_pgw_ind_presence)
                ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_PREFERRED_PGW_IND,
                        discovery_option->preferred_pgw_ind ? "true" : "false");

            if (discovery_option && discovery_option->upf_iwk_eps_ind_presence)
                ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_UPF_IWK_EPS_IND,
                        discovery_option->upf_iwk_eps_ind ? "true" : "false");

            if (discovery_option && discovery_option->amf_region_id_presence) {
                char *v = ogs_sbi_discovery_option_build_amf_region_id(discovery_option);

                ogs_debug("amf-region-id [%s]", v);
                ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_AMF_REGION_ID, v);
                ogs_free(v);
            }

            if (discovery_option && discovery_option->amf_set_id_presence) {
                char *v = ogs_sbi_discovery_option_build_amf_set_id(discovery_option);

                ogs_debug("amf-set-id [%s]", v);
                ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_AMF_SET_ID, v);
                ogs_free(v);
            }

            if (discovery_option && discovery_option->guami_presence) {
                bool rc = false;
                char *v = ogs_sbi_discovery_option_build_guami(discovery_option);
                ogs_expect(v);

                if (v) {
                    char *encoded = ogs_sbi_url_encode(v);
                    ogs_expect(encoded);
                    ogs_debug("guami [%s]", v);

                    if (encoded) {
                        ogs_sbi_header_set(request->http.headers,
                                OGS_SBI_CUSTOM_DISCOVERY_GUAMI, encoded);
                        ogs_free(encoded);

                        rc = true;
                    }
                    ogs_free(v);
                }

                if (rc == false)
                    ogs_error("build failed: guami[PLMN_ID:%06x,AMF_ID:%x]",
                                ogs_plmn_id_hexdump(
                                    &discovery_option->guami.plmn_id),
                                ogs_amf_id_hexdump(
                                    &discovery_option->guami.amf_id));
            }

            if (discovery_option &&
                discovery_option->requester_features) {
                char *v = ogs_uint64_to_string(
                        discovery_option->requester_features);
                if (!v) {
                    ogs_error("ogs_uint64_to_string[0x%llx] failed",
                            (long long)discovery_option->requester_features);
                    return OGS_ERROR;
                }

                ogs_sbi_header_set(request->http.headers,
                        OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_FEATURES, v);
                ogs_free(v);
            }

            if (discovery_option && discovery_option->hnrf_uri) {
                ogs_debug("hnrf_uri [%s]", discovery_option->hnrf_uri);
                ogs_sbi_header_set(request->http.headers,
                        OGS_SBI_CUSTOM_DISCOVERY_HNRF_URI,
                        discovery_option->hnrf_uri);
            }

            ogs_sbi_set_discovery_mbs_headers(request, discovery_option);
            set_discovery_tai_list_header(request, discovery_option);
            set_discovery_supported_features_header(request, discovery_option);

            rc = ogs_sbi_client_send_via_scp_or_sepp(
                    scp_client, client_discover_cb, request,
                    OGS_UINT_TO_POINTER(xact->id));
            ogs_expect(rc == true);
            return (rc == true) ? OGS_OK : OGS_ERROR;
        }

    } else if (client) {
        /***********************
         * DIRECT COMMUNICATION
         ***********************/

        /* If `client` instance is available, use direct communication */
        rc = ogs_sbi_send_request_with_sepp_discovery(client, xact);
        ogs_expect(rc == true);
        return (rc == true) ? OGS_OK : OGS_ERROR;

    } else {
        /**********************************************
         * No SCP and Client, Use NRF for NF-Discovery
         **********************************************/
        return ogs_sbi_discover_only(xact);
    }

    return OGS_OK;
}

int ogs_sbi_discover_only(ogs_sbi_xact_t *xact)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_sbi_object_t *sbi_object = NULL;
    OpenAPI_service_name_e service_name = OpenAPI_service_name_NULL;
    ogs_sbi_discovery_option_t *discovery_option = NULL;

    OpenAPI_nf_type_e target_nf_type = OpenAPI_nf_type_NULL;
    OpenAPI_nf_type_e requester_nf_type = OpenAPI_nf_type_NULL;

    sbi_object = xact->sbi_object;
    ogs_assert(sbi_object);
    service_name = xact->service_name;
    ogs_assert(service_name);
    target_nf_type = ogs_sbi_service_name_to_nf_type(service_name);
    ogs_assert(target_nf_type);
    requester_nf_type = xact->requester_nf_type;
    ogs_assert(requester_nf_type);

    discovery_option = xact->discovery_option;

    /* NRF NF-Instance */
    nf_instance = ogs_sbi_self()->nrf_instance;
    if (nf_instance) {
        bool rc;
        ogs_sbi_client_t *client = NULL;
        ogs_sbi_request_t *request = NULL;

        ogs_warn("Try to discover [%s]",
                OpenAPI_service_name_ToString(service_name));

        client = NF_INSTANCE_CLIENT(nf_instance);
        if (!client) {
            ogs_error("No Client");
            return OGS_NOTFOUND;
        }

        request = ogs_nnrf_disc_build_discover(
                    target_nf_type, requester_nf_type, discovery_option);
        if (!request) {
            ogs_error("ogs_nnrf_disc_build_discover() failed");
            return OGS_ERROR;
        }

        rc = ogs_sbi_client_send_request(
                client, ogs_sbi_client_handler, request,
                OGS_UINT_TO_POINTER(xact->id));
        ogs_expect(rc == true);

        ogs_sbi_request_free(request);

        return (rc == true) ? OGS_OK : OGS_ERROR;
    }

    ogs_error("Cannot discover [%s]",
            OpenAPI_service_name_ToString(service_name));

    return OGS_NOTFOUND;
}

bool ogs_sbi_send_request_to_nf_instance(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_xact_t *xact)
{
    ogs_sbi_request_t *request = NULL;
    ogs_sbi_client_t *client = NULL;

    ogs_assert(xact);
    request = xact->request;
    ogs_assert(request);

    ogs_assert(nf_instance);

    /* The NF instance is the destination of the request (TS 29.500 clause 5.2.3.2.21) */
    if (request->h.uri == NULL)
        ogs_sbi_request_set_peer_destination(request, nf_instance->id, NULL);

    if (request->h.uri == NULL) {
        client = ogs_sbi_client_find_by_service_name(nf_instance,
                request->h.service.name, request->h.api.version);
        if (!client) {
            ogs_error("[%s:%s] Cannot find client [%s:%s]",
                    OpenAPI_nf_type_ToString(nf_instance->nf_type),
                    nf_instance->id,
                    request->h.service.name, request->h.api.version);
            ogs_sbi_xact_remove(xact);
            return false;
        }
    } else {

        /*********************************************************
         *
         * DEPRECATED
         *
         ********************************************************/

        ogs_fatal("[%s] %s", request->h.method, request->h.uri);
        ogs_assert_if_reached();

#if 0
        bool rc;
        OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
        char *fqdn = NULL;
        uint16_t fqdn_port = 0;
        ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
        char buf[OGS_ADDRSTRLEN];

        rc = ogs_sbi_getaddr_from_uri(
                &scheme, &fqdn, &fqdn_port, &addr, &addr6, request->h.uri);
        if (rc == false || scheme == OpenAPI_uri_scheme_NULL) {
            ogs_error("[%s:%s] Invalid URL [%s]",
                    OpenAPI_nf_type_ToString(nf_instance->nf_type),
                    nf_instance->id, request->h.uri);
            return false;
        }
        client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client) {
            ogs_error("[%s:%s] Cannot find client [%s:%d]",
                    OpenAPI_nf_type_ToString(nf_instance->nf_type),
                    nf_instance->id,
                    OGS_ADDR(addr, buf), OGS_PORT(addr));
            ogs_free(fqdn);
            ogs_freeaddrinfo(addr);
            ogs_freeaddrinfo(addr6);
            return false;
        }

        ogs_free(fqdn);
        ogs_freeaddrinfo(addr);
        ogs_freeaddrinfo(addr6);
#endif
    }

    if (ogs_sbi_send_request_with_sepp_discovery(client, xact) == false) {
        ogs_sbi_xact_remove(xact);
        return false;
    }

    return true;
}

bool ogs_sbi_send_request_with_sepp_discovery(
        ogs_sbi_client_t *client, ogs_sbi_xact_t *xact)
{
    bool rc;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(xact);
    request = xact->request;
    ogs_assert(request);

    ogs_assert(client);

    if (client->fqdn && ogs_sbi_fqdn_in_vplmn(client->fqdn) == true) {
        ogs_sbi_client_t *sepp_client = NULL, *nrf_client = NULL;

        /* Visited Network requires SEPP */
        sepp_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->sepp_instance);
        nrf_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->nrf_instance);

        if (!sepp_client && !nrf_client) {

            ogs_error("No SEPP(%p) and NRF(%p) [%s]",
                    sepp_client, nrf_client, client->fqdn);

            return false;

        } else if (!sepp_client) {

            ogs_sbi_request_t *nrf_request = NULL;

            xact->target_apiroot = ogs_sbi_client_apiroot(client);
            if (!xact->target_apiroot) {
                ogs_error("ogs_strdup(xact->target_apiroot) failed");
                return false;
            }

            nrf_request = ogs_nnrf_disc_build_discover(
                        OpenAPI_nf_type_SEPP, xact->requester_nf_type, NULL);
            if (!nrf_request) {
                ogs_error("ogs_nnrf_disc_build_discover() failed");
                return false;
            }

            rc = ogs_sbi_client_send_request(
                    nrf_client, sepp_discover_handler, nrf_request,
                    OGS_UINT_TO_POINTER(xact->id));
            if (rc == false) {
                ogs_error("ogs_sbi_client_send_request() failed");
            }

            ogs_sbi_request_free(nrf_request);

            return rc;
        }
    }

    rc = ogs_sbi_send_request_to_client(
            client, xact_handler, request,
            OGS_UINT_TO_POINTER(xact->id));
    if (rc == false) {
        ogs_error("ogs_sbi_send_request_to_client() failed");
    }

    return rc;
}

bool ogs_sbi_send_request_to_client(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    bool rc;
    ogs_sbi_client_t *scp_client = NULL, *sepp_client = NULL;
    ogs_sbi_client_t *scp_or_sepp = NULL;
    char *apiroot = NULL;

    /*
     * If the HTTP2 Server's EndPoint is known,
     * 3gpp-Sbi-Target-apiRoot should always be included in the HTTP2 Request.
     */
    ogs_assert(client);
    ogs_assert(request);

    /* The FQDN of the server is the destination of the request when its instance is not known (TS 29.500 clause 5.2.3.2.21) */
    ogs_sbi_request_set_peer_destination(request, NULL, client->fqdn);

    scp_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance);
    sepp_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->sepp_instance);

    if (scp_client && scp_client != client) {

        /*************************
         * INDIRECT COMMUNICATION
         *************************/
        scp_or_sepp = scp_client;

    } else if (client->fqdn && ogs_sbi_fqdn_in_vplmn(client->fqdn) == true) {

        /***************************
         * SEPP for Visited Network
         ***************************/
        if (sepp_client && sepp_client != client) {
            scp_or_sepp = sepp_client;
        } else {
            ogs_error("No SEPP [%s]", client->fqdn);
            return false;
        }
    }

    if (scp_or_sepp) {

        /* Added 3gpp-Sbi-Target-apiRoot to HTTP header */
        apiroot = ogs_sbi_client_apiroot(client);
        ogs_assert(apiroot);

        ogs_sbi_header_set(request->http.headers,
                OGS_SBI_CUSTOM_TARGET_APIROOT, apiroot);

        ogs_free(apiroot);

        rc = ogs_sbi_client_send_via_scp_or_sepp(
                scp_or_sepp, client_cb, request, data);
        ogs_expect(rc == true);

    } else {

        /***********************
         * DIRECT COMMUNICATION
         ***********************/

        /* Direct communication since `client' instance is always available */
        rc = ogs_sbi_client_send_request(
                client, client_cb, request, data);
        ogs_expect(rc == true);

    }

    return rc;
}

bool ogs_sbi_send_request_to_nrf(
        OpenAPI_service_name_e nrf_service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, void *data)
{
    bool rc;
    ogs_sbi_client_t *nrf_client = NULL, *scp_client = NULL;
    ogs_sbi_client_delegated_mode_e mode = OGS_SBI_CLIENT_DELEGATED_AUTO;

    ogs_assert(nrf_service_name);
    ogs_assert(request);

    scp_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance);
    nrf_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->nrf_instance);

    /* Decide which delegated mode to use */
    if (nrf_service_name == OpenAPI_service_name_nnrf_nfm)
        mode = ogs_sbi_self()->client_delegated_config.nrf.nfm;
    else if (nrf_service_name == OpenAPI_service_name_nnrf_disc)
        mode = ogs_sbi_self()->client_delegated_config.nrf.disc;
    /* else if it's some other Nnrf service, fallback to AUTO or keep default */

    switch (mode) {
    case OGS_SBI_CLIENT_DELEGATED_NO:
        /* NO => Direct communication (NRF must exist) */
        if (!nrf_client) {
            ogs_fatal("[No-NRF] Cannot send request [%s:%s:%s]",
                OpenAPI_service_name_ToString(nrf_service_name),
                request->h.service.name, request->h.api.version);
            ogs_assert_if_reached();
            return false;
        }
        /* Send directly to NRF */
        ogs_sbi_request_set_peer_destination(request, NF_INSTANCE_ID(ogs_sbi_self()->nrf_instance), nrf_client->fqdn);
        rc = ogs_sbi_client_send_request(nrf_client, client_cb,
                                         request, data);
        ogs_expect(rc == true);
        break;

    case OGS_SBI_CLIENT_DELEGATED_YES:
        /* YES => Indirect communication (SCP must exist) */
        if (!scp_client) {
            ogs_fatal("[No-SCP] Cannot send request [%s:%s:%s]",
                OpenAPI_service_name_ToString(nrf_service_name),
                request->h.service.name, request->h.api.version);
            ogs_assert_if_reached();
            return false;
        }
        /* Indirect via SCP, build discovery parameter if needed */
        build_default_discovery_parameter(request, nrf_service_name,
                                          discovery_option);
        rc = ogs_sbi_client_send_via_scp_or_sepp(scp_client, client_cb,
                                                 request, data);
        ogs_expect(rc == true);
        break;

    case OGS_SBI_CLIENT_DELEGATED_AUTO:
    default:
        /*
         * AUTO => If SCP is present, use it; otherwise direct.
         */
        if (scp_client) {
            build_default_discovery_parameter(request, nrf_service_name,
                                              discovery_option);
            rc = ogs_sbi_client_send_via_scp_or_sepp(scp_client, client_cb,
                                                     request, data);
            ogs_expect(rc == true);
        } else if (nrf_client) {
            ogs_sbi_request_set_peer_destination(request,
                    NF_INSTANCE_ID(ogs_sbi_self()->nrf_instance), nrf_client->fqdn);
            rc = ogs_sbi_client_send_request(nrf_client, client_cb,
                                             request, data);
            ogs_expect(rc == true);
        } else {
            ogs_fatal("[No-NRF:No-SCP] Cannot send request [%s:%s:%s]",
                OpenAPI_service_name_ToString(nrf_service_name),
                request->h.service.name, request->h.api.version);
            ogs_assert_if_reached();
            return false;
        }
        break;
    }

    return rc;
}

bool ogs_sbi_send_response(ogs_sbi_stream_t *stream, int status)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(stream);

    memset(&sendmsg, 0, sizeof(sendmsg));

    response = ogs_sbi_build_response(&sendmsg, status);
    if (!response) {
        ogs_error("ogs_sbi_build_response() failed");
        return false;
    }

    return ogs_sbi_server_send_response(stream, response);
}

static int sepp_discover_handler(
        int status, ogs_sbi_response_t *response, void *data)
{
    int rv;
    char *strerror = NULL;
    ogs_sbi_message_t message;

    ogs_sbi_xact_t *xact = NULL;
    ogs_pool_id_t xact_id = 0;

    ogs_sbi_request_t *request = NULL;
    ogs_sbi_client_t *scp_client = NULL, *sepp_client = NULL;

    xact_id = OGS_POINTER_TO_UINT(data);
    ogs_assert(xact_id >= OGS_MIN_POOL_ID && xact_id <= OGS_MAX_POOL_ID);

    xact = ogs_sbi_xact_find_by_id(xact_id);
    if (!xact) {
        ogs_error("SBI transaction has already been removed");
        if (response)
            ogs_sbi_response_free(response);

        return OGS_ERROR;
    }

    if (status != OGS_OK) {
        ogs_log_message(
                status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "sepp_discover_handler() failed [%d]", status);

        if (response)
            ogs_sbi_response_free(response);

        ogs_sbi_xact_remove(xact);

        return OGS_ERROR;
    }

    ogs_assert(response);
    request = xact->request;
    ogs_assert(request);

    rv = ogs_sbi_parse_response(&message, response);
    if (rv != OGS_OK) {
        strerror = ogs_msprintf("cannot parse HTTP response");
        goto cleanup;
    }

    if (message.res_status != OGS_SBI_HTTP_STATUS_OK) {
        strerror = ogs_msprintf("NF-Discover failed [%d]", message.res_status);
        goto cleanup;
    }

    if (!message.SearchResult) {
        strerror = ogs_msprintf("No SearchResult");
        goto cleanup;
    }
    if (!message.SearchResult->validity_period) {
        strerror = ogs_msprintf("No SearchResult.validity_period");
        goto cleanup;
    }
    if (!message.SearchResult->nf_instances) {
        strerror = ogs_msprintf("No SearchResult.nf_instances");
        goto cleanup;
    }

    ogs_nnrf_disc_handle_nf_discover_search_result(message.SearchResult);

    /*****************************
     * Check if SEPP is discovered
     *****************************/
    sepp_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->sepp_instance);
    if (!sepp_client) {
        strerror = ogs_msprintf("No SEPP");
        goto cleanup;
    }

    /* Added 3gpp-Sbi-Target-apiRoot to HTTP header */
    ogs_sbi_header_set(request->http.headers,
            OGS_SBI_CUSTOM_TARGET_APIROOT, xact->target_apiroot);

    /**********************************************************************
     * SCP should be checked considering 'discovery.delegated:no' situation
     **********************************************************************/
    scp_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance);

    if (false == ogs_sbi_client_send_via_scp_or_sepp(
                scp_client ? scp_client : sepp_client,
                ogs_sbi_client_handler, request,
                OGS_UINT_TO_POINTER(xact->id))) {
        strerror = ogs_msprintf("ogs_sbi_client_send_via_scp_or_sepp() failed");
        goto cleanup;
    }

    ogs_sbi_response_free(response);
    ogs_sbi_message_free(&message);

    return OGS_OK;

cleanup:
    ogs_assert(strerror);
    ogs_error("%s", strerror);

    ogs_free(strerror);

    ogs_sbi_xact_remove(xact);

    ogs_sbi_response_free(response);
    ogs_sbi_message_free(&message);

    return OGS_ERROR;
}

static void build_default_discovery_parameter(
        ogs_sbi_request_t *request,
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option)
{
    OpenAPI_nf_type_e target_nf_type = OpenAPI_nf_type_NULL;
    OpenAPI_nf_type_e requester_nf_type = OpenAPI_nf_type_NULL;
    ogs_sbi_discovery_option_t *local_discovery_option = NULL;

    ogs_assert(service_name);
    target_nf_type = ogs_sbi_service_name_to_nf_type(service_name);
    ogs_assert(target_nf_type);
    requester_nf_type = NF_INSTANCE_TYPE(ogs_sbi_self()->nf_instance);
    ogs_assert(requester_nf_type);

    /*
     * Insert one service-name in the discovery option
     * in the function below.
     *
     * - ogs_sbi_xact_add()
     * - ogs_sbi_send_notification_request()
     */
    if (!discovery_option) {
        local_discovery_option = ogs_sbi_discovery_option_new();
        ogs_assert(local_discovery_option);

        discovery_option = local_discovery_option;
    }

    if (!discovery_option->num_of_service_names) {
        ogs_sbi_discovery_option_add_service_names(
                discovery_option, service_name);
    }

    ogs_sbi_header_set(request->http.headers,
            OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_TYPE,
            OpenAPI_nf_type_ToString(target_nf_type));

    /* Instead of Discovery-requester-nf-type,
     * Open5GS uses User-Agent for requester-nf-type */

    if (discovery_option) {
        if (discovery_option->requester_nf_instance_id) {
            ogs_sbi_header_set(request->http.headers,
                    OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_NF_INSTANCE_ID,
                    discovery_option->requester_nf_instance_id);
        }
        if (discovery_option->num_of_service_names) {
            bool rc = false;

            /* send array items separated by a comma */
            char *v = ogs_sbi_discovery_option_build_service_names(
                        discovery_option);
            ogs_expect(v);

            if (v) {
                char *encoded = ogs_sbi_url_encode(v);
                ogs_expect(encoded);

                if (encoded) {
            /*
             * In http.params, the CURL library automatically encodes the URL.
             * http.headers implements open5gs to directly encode URLs.
             *
             * Since it is http.headers,
             * we need to encode `v` using ogs_sbi_url_encode();
             */
                    ogs_sbi_header_set(request->http.headers,
                            OGS_SBI_CUSTOM_DISCOVERY_SERVICE_NAMES, encoded);
                    ogs_free(encoded);

                    rc = true;
                }
                ogs_free(v);

            }

            if (rc == false)
                ogs_warn("invalid service names failed[%d:%s]",
                            discovery_option->num_of_service_names,
                            OpenAPI_service_name_ToString(
                                discovery_option->service_names[0]));
        }

        if (discovery_option->num_of_target_plmn_list) {
            char *v = ogs_sbi_discovery_option_build_plmn_list(
                    discovery_option->target_plmn_list,
                    discovery_option->num_of_target_plmn_list);
            if (v) {
                ogs_sbi_header_set(request->http.headers,
                        OGS_SBI_CUSTOM_DISCOVERY_TARGET_PLMN_LIST, v);
                ogs_free(v);
            } else {
                ogs_warn("invalid target-plmn-list failed[%d:%06x]",
                            discovery_option->num_of_target_plmn_list,
                            ogs_plmn_id_hexdump(
                                &discovery_option->target_plmn_list[0]));
            }
        }

        if (discovery_option->num_of_requester_plmn_list) {
            char *v = ogs_sbi_discovery_option_build_plmn_list(
                    discovery_option->requester_plmn_list,
                    discovery_option->num_of_requester_plmn_list);
            if (v) {
                ogs_sbi_header_set(request->http.headers,
                        OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_PLMN_LIST, v);
                ogs_free(v);
            } else {
                ogs_warn("invalid target-plmn-list failed[%d:%06x]",
                            discovery_option->num_of_requester_plmn_list,
                            ogs_plmn_id_hexdump(
                                &discovery_option->requester_plmn_list[0]));
            }
        }

        /* the information of the requester and the S-NSSAIs per PLMN, in the 3gpp-Sbi-Discovery headers as the query has them */
        if (discovery_option->requester_nf_instance_fqdn)
            ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_NF_INSTANCE_FQDN,
                    discovery_option->requester_nf_instance_fqdn);
        if (discovery_option->nef_id)
            ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_NEF_ID,
                    discovery_option->nef_id);
        if (discovery_option->num_of_requester_snssais) {
            char *v = ogs_sbi_discovery_option_build_snssai_array_ext(
                    discovery_option->requester_snssais, discovery_option->requester_snssais_ext,
                    discovery_option->num_of_requester_snssais);
            char *encoded = v ? ogs_sbi_url_encode(v) : NULL;

            if (encoded)
                ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_SNSSAIS, encoded);
            if (encoded)
                ogs_free(encoded);
            if (v)
                ogs_free(v);
        }
        if (discovery_option->num_of_additional_snssais) {
            char *v = ogs_sbi_discovery_option_build_snssai_array_ext(
                    discovery_option->additional_snssais, discovery_option->additional_snssais_ext,
                    discovery_option->num_of_additional_snssais);
            char *encoded = v ? ogs_sbi_url_encode(v) : NULL;

            if (encoded)
                ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_ADDITIONAL_SNSSAIS, encoded);
            if (encoded)
                ogs_free(encoded);
            if (v)
                ogs_free(v);
        }
        if (discovery_option->num_of_plmn_specific_snssai_list) {
            char *v = ogs_sbi_discovery_option_build_plmn_snssai_list(
                    discovery_option->plmn_specific_snssai_list, discovery_option->num_of_plmn_specific_snssai_list);
            char *encoded = v ? ogs_sbi_url_encode(v) : NULL;

            if (encoded)
                ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_PLMN_SPECIFIC_SNSSAI_LIST, encoded);
            if (encoded)
                ogs_free(encoded);
            if (v)
                ogs_free(v);
        }
        if (discovery_option->num_of_requester_plmn_specific_snssai_list) {
            char *v = ogs_sbi_discovery_option_build_plmn_snssai_list(
                    discovery_option->requester_plmn_specific_snssai_list,
                    discovery_option->num_of_requester_plmn_specific_snssai_list);
            char *encoded = v ? ogs_sbi_url_encode(v) : NULL;

            if (encoded)
                ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_PLMN_SPECIFIC_SNSSAI_LIST,
                        encoded);
            if (encoded)
                ogs_free(encoded);
            if (v)
                ogs_free(v);
        }
    }

    if (local_discovery_option)
        ogs_sbi_discovery_option_free(local_discovery_option);
}
