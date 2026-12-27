/*
 * Copyright (C) 2019,2024 by Sukchan Lee <acetcom@gmail.com>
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

extern const ogs_sbi_server_actions_t ogs_mhd_server_actions;
extern const ogs_sbi_server_actions_t ogs_nghttp2_server_actions;

static OGS_POOL(server_pool, ogs_sbi_server_t);

/* Last stream id handed out, shared by all HTTP backends */
static ogs_pool_id_t stream_id;

ogs_pool_id_t ogs_sbi_server_next_stream_id(void)
{
    return OGS_NEXT_ID(stream_id, OGS_MIN_POOL_ID, OGS_MAX_POOL_ID);
}

void ogs_sbi_server_init(int num_of_session_pool, int num_of_stream_pool)
{
    ogs_nghttp2_server_actions.init(num_of_session_pool, num_of_stream_pool);
    ogs_mhd_server_actions.init(num_of_session_pool, num_of_stream_pool);

    ogs_list_init(&ogs_sbi_self()->server_list);
    ogs_pool_init(&server_pool, ogs_app()->pool.nf);
}

void ogs_sbi_server_final(void)
{
    ogs_sbi_server_remove_all();

    ogs_pool_final(&server_pool);

    ogs_mhd_server_actions.cleanup();
    ogs_nghttp2_server_actions.cleanup();
}

static ogs_sbi_server_t *server_add(
        const ogs_sbi_server_actions_t *actions,
        const char *interface,
        OpenAPI_uri_scheme_e scheme, ogs_sockaddr_t *addr,
        ogs_sockopt_t *option)
{
    ogs_sbi_server_t *server = NULL;

    ogs_assert(actions);
    ogs_assert(addr);
    ogs_assert(scheme);

    ogs_pool_id_calloc(&server_pool, &server);
    ogs_assert(server);

    server->actions = actions;

    if (interface)
        server->interface = ogs_strdup(interface);

    server->scheme = scheme;

    if (ogs_sbi_self()->tls.server.private_key)
        server->private_key =
            ogs_strdup(ogs_sbi_self()->tls.server.private_key);
    if (ogs_sbi_self()->tls.server.cert)
        server->cert = ogs_strdup(ogs_sbi_self()->tls.server.cert);
    if (ogs_sbi_self()->tls.server.sslkeylog)
        server->sslkeylog = ogs_strdup(ogs_sbi_self()->tls.server.sslkeylog);

    server->verify_client = ogs_sbi_self()->tls.server.verify_client;
    if (ogs_sbi_self()->tls.server.verify_client_cacert)
        server->verify_client_cacert =
            ogs_strdup(ogs_sbi_self()->tls.server.verify_client_cacert);

    ogs_assert(OGS_OK == ogs_copyaddrinfo(&server->node.addr, addr));
    if (option)
        server->node.option = ogs_memdup(option, sizeof *option);

    ogs_list_add(&ogs_sbi_self()->server_list, server);

    return server;
}

ogs_sbi_server_t *ogs_sbi_server_add(
        const char *interface,
        OpenAPI_uri_scheme_e scheme, ogs_sockaddr_t *addr,
        ogs_sockopt_t *option)
{
    return server_add(
            &ogs_nghttp2_server_actions, interface, scheme, addr, option);
}

ogs_sbi_server_t *ogs_sbih1_server_add(
        const char *interface,
        OpenAPI_uri_scheme_e scheme, ogs_sockaddr_t *addr,
        ogs_sockopt_t *option)
{
    /* The MHD backend has no TLS support */
    ogs_assert(scheme == OpenAPI_uri_scheme_http);

    return server_add(
            &ogs_mhd_server_actions, interface, scheme, addr, option);
}

ogs_sbi_server_t *ogs_sbi_server_add_dual(
        const char *interface,
        OpenAPI_uri_scheme_e scheme, ogs_sockaddr_t *addr,
        ogs_sockopt_t *option)
{
    ogs_sbi_server_t *h2, *h1;

    /*
     * The MHD backend has no TLS of its own: with https the HTTP/2 server
     * terminates TLS for both protocols (ALPN) and passes the decrypted
     * HTTP/1.1 connections to its MHD peer, which speaks plain HTTP.
     */

    /* the HTTP/1.1 peer is added first so that it is started before the HTTP/2 server accepts */
    h1 = server_add(&ogs_mhd_server_actions, interface,
            OpenAPI_uri_scheme_http, addr, option);
    h1->no_listen = true;
    h1->tls_front = (scheme == OpenAPI_uri_scheme_https);
    h2 = server_add(&ogs_nghttp2_server_actions, interface, scheme, addr, option);
    h2->h1_peer = h1;

    return h2;
}

void ogs_sbi_server_remove(ogs_sbi_server_t *server)
{
    ogs_assert(server);

    ogs_list_remove(&ogs_sbi_self()->server_list, server);

    if (server->interface)
        ogs_free(server->interface);

    ogs_assert(server->node.addr);
    ogs_freeaddrinfo(server->node.addr);
    if (server->node.option)
        ogs_free(server->node.option);
    if (server->advertise)
        ogs_freeaddrinfo(server->advertise);

    if (server->verify_client_cacert)
        ogs_free(server->verify_client_cacert);
    if (server->private_key)
        ogs_free(server->private_key);
    if (server->cert)
        ogs_free(server->cert);
    if (server->sslkeylog)
        ogs_free(server->sslkeylog);

    ogs_pool_id_free(&server_pool, server);
}

void ogs_sbi_server_remove_all(void)
{
    ogs_sbi_server_t *server = NULL, *next_server = NULL;

    ogs_list_for_each_safe(&ogs_sbi_self()->server_list, next_server, server)
        ogs_sbi_server_remove(server);
}

void ogs_sbi_server_set_advertise(
        ogs_sbi_server_t *server, int family, ogs_sockaddr_t *advertise)
{
    ogs_sockaddr_t *addr = NULL;

    ogs_assert(server);
    ogs_assert(advertise);

    ogs_assert(OGS_OK == ogs_copyaddrinfo(&addr, advertise));
    if (family != AF_UNSPEC)
        ogs_filteraddrinfo(&addr, family);

    if (addr)
        server->advertise = addr;
}

int ogs_sbi_server_start_all(
        int (*cb)(ogs_sbi_request_t *request, void *data))
{
    ogs_sbi_server_t *server = NULL, *next_server = NULL;

    ogs_list_for_each_safe(&ogs_sbi_self()->server_list, next_server, server)
        if (server->actions->start(server, cb) != OGS_OK)
            return OGS_ERROR;

    return OGS_OK;
}

void ogs_sbi_server_graceful_shutdown_all(void)
{
    ogs_sbi_server_t *server = NULL, *next_server = NULL;

    ogs_list_for_each_safe(&ogs_sbi_self()->server_list, next_server, server)
        server->actions->graceful_shutdown(server);
}

void ogs_sbi_server_stop_all(void)
{
    ogs_sbi_server_t *server = NULL, *next_server = NULL;

    ogs_list_for_each_safe(&ogs_sbi_self()->server_list, next_server, server)
        server->actions->stop(server);
}

char *ogs_sbi_server_identity(void)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_self()->nf_instance;
    const char *id = NULL;
    char *identity = NULL;

    ogs_assert(nf_instance);
    id = nf_instance->id;
    if (nf_instance->fqdn && (nf_instance->nf_type == OpenAPI_nf_type_SCP ||
                nf_instance->nf_type == OpenAPI_nf_type_SEPP))
        id = nf_instance->fqdn;
    identity = ogs_msprintf("%s-%s",
            OpenAPI_nf_type_ToString(nf_instance->nf_type), id);
    ogs_assert(identity);
    return identity;
}

/*
 * TS 29.500 V19.7.1 clause 6.10.8.2: “the originator of an error (e.g. HTTP
 * server, SCP or SEPP) should include a Server header in the HTTP error
 * response”. An error with Via is of another one.
 */
static void set_originator(ogs_sbi_response_t *response)
{
    char *identity = NULL;

    ogs_assert(response);
    if (response->status < OGS_SBI_HTTP_STATUS_BAD_REQUEST ||
        !ogs_sbi_self()->nf_instance ||
        ogs_sbi_header_find(response->http.headers, OGS_SBI_SERVER) ||
        ogs_sbi_header_find(response->http.headers, OGS_SBI_VIA))
        return;

    identity = ogs_sbi_server_identity();
    ogs_sbi_header_set(response->http.headers, OGS_SBI_SERVER, identity);
    ogs_free(identity);
}

bool ogs_sbi_server_send_rspmem_persistent(
        ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    ogs_sbi_server_t *server = ogs_sbi_server_from_stream(stream);

    set_originator(response);
    return server->actions->send_rspmem_persistent(stream, response);
}

bool ogs_sbi_server_send_response(
        ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    ogs_sbi_server_t *server = ogs_sbi_server_from_stream(stream);

    set_originator(response);
    return server->actions->send_response(stream, response);
}

bool ogs_sbi_server_send_problem(
        ogs_sbi_stream_t *stream, OpenAPI_problem_details_t *problem)
{
    ogs_sbi_message_t message;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(stream);
    ogs_assert(problem);

    memset(&message, 0, sizeof(message));

    message.http.content_type = (char*)"application/problem+json";
    message.ProblemDetails = problem;

    response = ogs_sbi_build_response(&message, problem->status);
    ogs_assert(response);

    ogs_sbi_server_send_response(stream, response);

    return true;
}

static bool send_error_with_param(ogs_sbi_stream_t *stream,
        int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause,
        const char *param, const char *reason);

/*
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “"invalidParams" attribute shall be
 * included in the "ProblemDetails" data structure indicating unsupported,
 * missing or incorrect IE(s) or query parameter(s) or 3gpp-Sbi-Discovery-*
 * header(s).” They are the names in brackets of the detail, such as
 * "no [mbsSession.serviceType]"; NULL for another cause or without names.
 */
static OpenAPI_list_t *build_invalid_params(
        const char *cause, const char *detail)
{
    static const char *causes[] = {
        "MANDATORY_IE_MISSING", "MANDATORY_IE_INCORRECT",
        "OPTIONAL_IE_INCORRECT", "INVALID_QUERY_PARAM",
        "MANDATORY_QUERY_PARAM_MISSING", "MANDATORY_QUERY_PARAM_INCORRECT",
        "OPTIONAL_QUERY_PARAM_INCORRECT",
    };
    static const char *name_chars = "abcdefghijklmnopqrstuvwxyz"
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_./";
    OpenAPI_list_t *list = NULL;
    const char *p = NULL;
    bool is_query = false;
    int i, len;

    if (!cause || !detail)
        return NULL;
    for (i = 0; i < OGS_ARRAY_SIZE(causes) && strcmp(cause, causes[i]); i++) ;
    if (i == OGS_ARRAY_SIZE(causes))
        return NULL;
    is_query = strstr(cause, "QUERY_PARAM") != NULL;

    for (p = strchr(detail, '['); p; p = strchr(p + 1, '[')) {
        OpenAPI_invalid_param_t *param = NULL;
        char *name = NULL, *c = NULL;

        len = strspn(p + 1, name_chars);
        if (!len || p[1 + len] != ']')
            continue;
        name = ogs_msprintf("%s%.*s", is_query ? "query: " : "/", len, p + 1);
        ogs_assert(name);
        /* The attribute of a JSON body is a JSON Pointer */
        for (c = name; !is_query && *c; c++)
            if (*c == '.')
                *c = '/';
        param = OpenAPI_invalid_param_create(name, NULL);
        ogs_assert(param);
        if (!list) {
            list = OpenAPI_list_create();
            ogs_assert(list);
        }
        OpenAPI_list_add(list, param);
    }
    return list;
}

bool ogs_sbi_server_send_error(ogs_sbi_stream_t *stream,
        int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    return send_error_with_param(
            stream, status, message, title, detail, cause, NULL, NULL);
}

/*
 * The error names the IE or the query parameter at fault in invalidParams.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2.
 */
bool ogs_sbi_server_send_invalid_param(ogs_sbi_stream_t *stream,
        int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause,
        const char *param, const char *reason)
{
    ogs_assert(param);

    return send_error_with_param(
            stream, status, message, title, detail, cause, param, reason);
}

static bool send_error_with_param(ogs_sbi_stream_t *stream,
        int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause,
        const char *param, const char *reason)
{
    OpenAPI_problem_details_t problem;
    OpenAPI_invalid_param_t invalid_param;
    OpenAPI_list_t *invalid_params = NULL;
    OpenAPI_list_t *built = NULL;
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(stream);

    memset(&problem, 0, sizeof(problem));

    if (message) {
        problem.type = ogs_msprintf("/%s/%s",
                message->h.service.name, message->h.api.version);
        ogs_expect(problem.type);
        if (message->h.resource.component[1])
            problem.instance = ogs_msprintf("/%s/%s",
                    message->h.resource.component[0],
                    message->h.resource.component[1]);
        else
            problem.instance =
                    ogs_msprintf("/%s", message->h.resource.component[0]);
        ogs_expect(problem.instance);
    }
    if (status) {
        problem.is_status = true;
        problem.status = status;
    }
    problem.title = (char*)title;
    problem.detail = (char*)detail;
    problem.cause = (char*)cause;
    if (param) {
        memset(&invalid_param, 0, sizeof(invalid_param));
        invalid_param.param = (char*)param;
        invalid_param.reason = (char*)reason;
        invalid_params = OpenAPI_list_create();
        ogs_assert(invalid_params);
        OpenAPI_list_add(invalid_params, &invalid_param);
        problem.invalid_params = invalid_params;
    } else {
        /* Without the parameter, the names that the detail has in brackets */
        problem.invalid_params = built = build_invalid_params(cause, detail);
    }

    ogs_sbi_server_send_problem(stream, &problem);

    if (invalid_params)
        OpenAPI_list_free(invalid_params);
    OpenAPI_list_for_each(built, node)
        OpenAPI_invalid_param_free(node->data);
    OpenAPI_list_free(built);
    if (problem.type)
        ogs_free(problem.type);
    if (problem.instance)
        ogs_free(problem.instance);

    return true;
}

static bool is_mbs_service(const char *name);
static bool is_query_param_of(const ogs_sbi_message_t *message, const char *name);
static char *supported_features_of(const char *service_name);

/*
 * TS 29.500 V19.7.1 clause 5.2.9: “reject the request with a 400 Bad Request including a ProblemDetails IE with:”
 *
 * That is for the non-safe methods; in a GET the unknown ones are ignored.
 *
 * [Not implemented] Jaime (UPV): it is not done in the APIs that are not of MBS. Several of them have query parameters in
 * their non-safe methods that this NF does not use, such as the supported-features of a PATCH of Nudm and Nudr, and other
 * NFs that work with it now would be refused.
 */
bool ogs_sbi_server_refuse_query_params(ogs_sbi_stream_t *stream,
        const ogs_sbi_message_t *message, const ogs_sbi_request_t *request)
{
    OpenAPI_problem_details_t problem;
    OpenAPI_lnode_t *node = NULL;
    ogs_hash_index_t *hi = NULL;

    ogs_assert(stream);
    ogs_assert(message);
    ogs_assert(request);

    if (!is_mbs_service(message->h.service.name) || !message->h.method ||
        !strcmp(message->h.method, OGS_SBI_HTTP_METHOD_GET))
        return false;

    memset(&problem, 0, sizeof(problem));
    for (hi = ogs_hash_first(request->http.params); hi; hi = ogs_hash_next(hi)) {
        const char *name = ogs_hash_this_key(hi);

        if (is_query_param_of(message, name))
            continue;
        ogs_error("[%s] %s: unsupported query parameter [%s]",
                message->h.service.name, message->h.method, name);
        if (!problem.invalid_params)
            problem.invalid_params = OpenAPI_list_create();
        OpenAPI_list_add(problem.invalid_params, OpenAPI_invalid_param_create(ogs_msprintf("query: %s", name), NULL));
    }
    if (!problem.invalid_params)
        return false;

    problem.is_status = true;
    problem.status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
    problem.title = (char *)"Bad Request";
    problem.detail = (char *)"Unsupported query parameters";
    problem.cause = (char *)"INVALID_QUERY_PARAM";
    problem.supported_features = supported_features_of(message->h.service.name);
    ogs_sbi_server_send_problem(stream, &problem);

    OpenAPI_list_for_each(problem.invalid_params, node)
        OpenAPI_invalid_param_free(node->data);
    OpenAPI_list_free(problem.invalid_params);
    return true;
}

static bool is_mbs_service(const char *name)
{
    static const char *mbs_services[] = {
        "nmbsmf-tmgi", "nmbsmf-mbssession", "namf-mbs-bc", "namf-mbs-comm", "npcf-mbspolicycontrol", "npcf-mbspolicyauth",
    };
    int i;

    for (i = 0; name && i < OGS_ARRAY_SIZE(mbs_services); i++)
        if (!strcmp(name, mbs_services[i]))
            return true;
    return false;
}

/* TS 29.532 V19.3.0 table 6.1.3.2.3.2-1: the only one that a non-safe method of the MBS services has */
static bool is_query_param_of(const ogs_sbi_message_t *message, const char *name)
{
    return !strcmp(message->h.service.name, "nmbsmf-tmgi") &&
        !strcmp(message->h.method, OGS_SBI_HTTP_METHOD_DELETE) && !strcmp(name, OGS_SBI_PARAM_TMGI_LIST);
}

/* Those that this NF registers for the service, NULL without them */
static char *supported_features_of(const char *service_name)
{
    ogs_sbi_nf_service_t *nf_service = NULL;
    OpenAPI_service_name_e name = OpenAPI_service_name_FromString((char *)service_name);

    if (ogs_sbi_self()->nf_instance)
        ogs_list_for_each(&ogs_sbi_self()->nf_instance->nf_service_list, nf_service)
            if (nf_service->name == name)
                return nf_service->supported_features;
    return NULL;
}

static bool has_json(const ogs_sbi_request_t *request)
{
    const char *type =
        ogs_sbi_header_find(request->http.headers, OGS_SBI_CONTENT_TYPE);
    size_t len = type ? strcspn(type, "; \t") : 0;

    return len >= 5 && (!ogs_strncasecmp(type + len - 5, "/json", 5) ||
            !ogs_strncasecmp(type + len - 5, "+json", 5));
}

bool ogs_sbi_request_is_too_large(
        const ogs_sbi_request_t *request, uint64_t content_length)
{
    /*
     * TS 29.501 V19.5.0 clause 6.2: “The maximum size of the JSON body of any
     * HTTP request/response shall not exceed 16 million octets before
     * compression is applied, if any.”
     */
    static const uint64_t max_json = 16000000;
    /* The content is kept with a terminating NUL, so the whole maximum of 256 MB does not fit: it is refused as one past it is (and not 503) */
    static const uint64_t max = 256 * 1024 * 1024 - 1;

    return content_length > (has_json(request) ? max_json : max);
}

/*
 * TS 29.500 V19.7.1 clause 5.2.7.2: “If the received HTTP request contains
 * content larger than the NF is able to process, the NF shall reject the HTTP
 * request with the HTTP status code "413 Content Too Large".”
 */
bool ogs_sbi_server_send_too_large(
        ogs_sbi_stream_t *stream, const ogs_sbi_request_t *request)
{
    ogs_error("[%s] %s: the content is too large",
            request->h.method, request->h.uri);
    return ogs_sbi_server_send_error(stream,
            OGS_SBI_HTTP_STATUS_PAYLOAD_TOO_LARGE, NULL,
            "Content Too Large", "The content exceeds the maximum size",
            has_json(request) ? "MAX_JSON_SIZE_EXCEEDED" : NULL);
}

/* 405 with the methods of the target resource in an Allow header field (TS 29.500 clause 5.2.7.2). */
bool ogs_sbi_server_send_method_not_allowed(ogs_sbi_stream_t *stream,
        ogs_sbi_message_t *message, const char *allow)
{
    OpenAPI_problem_details_t problem;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(stream);
    ogs_assert(allow);

    memset(&problem, 0, sizeof(problem));
    problem.is_status = true;
    problem.status = OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED;
    problem.title = (char *)"Method Not Allowed";
    if (message)
        problem.detail = message->h.method;

    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.http.content_type = (char *)"application/problem+json";
    sendmsg.ProblemDetails = &problem;

    response = ogs_sbi_build_response(&sendmsg, problem.status);
    ogs_assert(response);
    ogs_sbi_header_set(response->http.headers, OGS_SBI_ALLOW, allow);

    return ogs_sbi_server_send_response(stream, response);
}

ogs_sbi_server_t *ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream)
{
    ogs_sbi_stream_common_t *common = (ogs_sbi_stream_common_t *)stream;

    ogs_assert(common);
    ogs_assert(common->server);

    return common->server;
}

ogs_pool_id_t ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream)
{
    ogs_sbi_stream_common_t *common = (ogs_sbi_stream_common_t *)stream;

    ogs_assert(common);

    return common->id;
}

void *ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    void *stream = NULL;

    /*
     * Ids are unique across the HTTP backends (see
     * ogs_sbi_stream_id_calloc()), so at most one backend finds the stream.
     */
    stream = ogs_nghttp2_server_actions.stream_find_by_id(id);
    if (!stream)
        stream = ogs_mhd_server_actions.stream_find_by_id(id);

    return stream;
}

int ogs_sbi_server_attach_xact(ogs_sbi_xact_t *xact)
{
    ogs_sbi_stream_t *stream = NULL;
    ogs_sbi_server_t *server = NULL;

    ogs_assert(xact);

    /*
     * Idempotent. NFs may set xact->assoc_stream_id and reach the
     * SBI path multiple times for retries; attaching twice would
     * corrupt the list, so we skip when already attached. This is
     * not an error in itself — return OK so the caller continues.
     */
    if (xact->to_stream_list) {
        ogs_error("ogs_sbi_server_attach_xact: already attached "
                "[xact:%d,assoc_stream_id:%d,service:%s]",
                (int)xact->id, (int)xact->assoc_stream_id,
                OpenAPI_service_name_ToString(xact->service_name));
        return OGS_OK;
    }

    /*
     * No associated stream is normal for self-initiated transactions
     * (NRF discovery from the NF itself, status notifications, etc.).
     * Silent skip, OK.
     */
    if (xact->assoc_stream_id < OGS_MIN_POOL_ID ||
        xact->assoc_stream_id > OGS_MAX_POOL_ID)
        return OGS_OK;

    /*
     * xact->assoc_stream_id is a "best-effort" linkage: it means
     * "if a response arrives and this stream is still alive,
     * deliver the response there." The stream is not required to
     * be alive at the moment the outbound transaction is sent.
     *
     * NFs are allowed to pass the same stream to discover_and_send()
     * even after that stream has already been used to answer the
     * original peer (and is therefore being closed). The common
     * case is a "respond then start follow-up" pattern, e.g. SMF
     * answering the AMF with HTTP 201 Created and then kicking off
     * Npcf_SMPolicyControl_Create.
     *
     * Two outcomes:
     *
     *   - Stream still alive: attach to its xact_list so the
     *     transaction is cancelled (and its response timer freed)
     *     if the peer later resets the stream. This is the
     *     #4472/#4473 protection path. Returns OGS_OK.
     *
     *   - Stream already gone: nothing to attach. Returns
     *     OGS_ERROR so the caller can log with its own context
     *     (NF name, UE/session id, etc.) and decide what to do.
     *     The caller may legitimately ignore the error and let
     *     the transaction proceed; the response (if any) will be
     *     dropped through the existing "STREAM has already been
     *     removed" path in the response handler.
     */
    stream = ogs_sbi_stream_find_by_id(xact->assoc_stream_id);
    if (!stream) {
        ogs_error("ogs_sbi_server_attach_xact: originating SBI stream "
                "already closed "
                "[xact:%d,assoc_stream_id:%d,service:%s]",
                (int)xact->id, (int)xact->assoc_stream_id,
                OpenAPI_service_name_ToString(xact->service_name));
        return OGS_NOTFOUND;
    }

    server = ogs_sbi_server_from_stream(stream);
    ogs_assert(server->actions->xact_attach);
    server->actions->xact_attach(stream, xact);

    return OGS_OK;
}

void ogs_sbi_server_detach_xact(ogs_sbi_xact_t *xact)
{
    ogs_assert(xact);

    /*
     * Idempotent. No-op when not attached, including transactions
     * that never had an inbound stream (NRF discovery, status
     * notifications) where to_stream_list stays NULL. This is
     * invoked unconditionally from ogs_sbi_xact_remove(), so
     * streamless transactions reach here on every cleanup.
     */
    if (!xact->to_stream_list)
        return;

    /*
     * Detaching only unlinks the xact from the list it was attached to,
     * which is the same operation in every backend, so no stream (which may
     * already be gone) is needed to select one.
     */
    ogs_assert(ogs_nghttp2_server_actions.xact_detach);
    ogs_nghttp2_server_actions.xact_detach(xact);
}

static ogs_sbi_server_t *ogs_sbi_server_find_by_interface(
        ogs_sbi_server_t *current, const char *interface)
{
    ogs_sbi_server_t *server = NULL;

    server = current ?
        ogs_list_next(current) : ogs_list_first(&ogs_sbi_self()->server_list);

    for (; server; server = ogs_list_next(server)) {
        if (interface == NULL) {
            if (server->interface == NULL)
                return server;
        } else {
            if (server->interface && strcmp(interface, server->interface) == 0)
                return server;
        }
    }

    return NULL;
}

ogs_sbi_server_t *ogs_sbi_server_first(void)
{
    return ogs_sbi_server_find_by_interface(NULL, NULL);
}

ogs_sbi_server_t *ogs_sbi_server_next(ogs_sbi_server_t *current)
{
    ogs_assert(current);
    return ogs_sbi_server_find_by_interface(current, NULL);
}

ogs_sbi_server_t *ogs_sbi_server_first_by_interface(const char *interface)
{
    ogs_assert(interface);
    return ogs_sbi_server_find_by_interface(NULL, interface);
}

ogs_sbi_server_t *ogs_sbi_server_next_by_interface(
        ogs_sbi_server_t *current, const char *interface)
{
    ogs_assert(current);
    ogs_assert(interface);
    return ogs_sbi_server_find_by_interface(current, interface);
}
