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

/* What one access token gives access to */
typedef struct access_s {
    ogs_lnode_t lnode;

    ogs_sbi_nf_instance_t *consumer;    /* The NF of this process that is the consumer */
    OpenAPI_nf_type_e target_type;
    char *target_id;                    /* NULL: the token is for any NF of the type */
    char *scope;

    char *token;                        /* NULL: there is none */
    ogs_time_t expiry;

    bool asking;
    ogs_list_t waiting;                 /* The requests that need the token that is being asked for */
} access_t;

typedef struct pending_s {
    ogs_lnode_t lnode;                  /* In access->waiting */
    ogs_lnode_t node;                   /* In pending_list */

    access_t *access;
    ogs_sbi_client_t *client;
    ogs_sbi_client_cb_f client_cb;
    ogs_sbi_request_t *request;
    void *data;

    char *token;                        /* The one that was sent */
    bool delegated;                     /* The SCP asks for the token */
    bool repeated;
    bool finished;
} pending_t;

static ogs_list_t access_list;
static ogs_list_t pending_list;
static ogs_timer_t *t_release;

static pending_t *pending_of(ogs_lnode_t *node)
{
    return ogs_container_of(node, pending_t, node);
}

static void release_finished(void *data);
static void access_free(access_t *access);
static void pending_free(pending_t *pending);

void ogs_sbi_access_token_init(void)
{
    ogs_list_init(&access_list);
    ogs_list_init(&pending_list);
    t_release = NULL;
}

void ogs_sbi_access_token_final(void)
{
    access_t *access = NULL, *next_access = NULL;
    ogs_lnode_t *node = NULL, *next_node = NULL;

    ogs_list_for_each_safe(&pending_list, next_node, node)
        pending_free(pending_of(node));
    ogs_list_for_each_safe(&access_list, next_access, access)
        access_free(access);
    if (t_release)
        ogs_timer_delete(t_release);
    t_release = NULL;
}

/* === Requests with an access token === */

static access_t *access_find_or_add(ogs_sbi_nf_instance_t *consumer, OpenAPI_nf_type_e target_type, const char *target_id, const char *scope);
static bool add_resource_scope(pending_t *pending);
static bool has_token(access_t *access);
static bool send_pending(pending_t *pending);
static bool ask_token(access_t *access);
static int response_cb(int status, ogs_sbi_response_t *response, void *data);
static void finish(pending_t *pending, int status, ogs_sbi_response_t *response);

bool ogs_sbi_access_token_is_needed(const ogs_sbi_request_t *request)
{
    OpenAPI_nf_type_e nf_type = NF_INSTANCE_TYPE(ogs_sbi_self()->nf_instance);

    ogs_assert(request);

    /* These are not consumers of the services that they ask for */
    if (nf_type == OpenAPI_nf_type_NRF || nf_type == OpenAPI_nf_type_SCP || nf_type == OpenAPI_nf_type_SEPP)
        return false;
    if (!ogs_sbi_oauth2_config()->enabled || ogs_sbi_header_find(request->http.headers, OGS_SBI_AUTHORIZATION))
        return false;
    /* TS 29.500 V19.7.1 clause 5.2.3.2.3: the notifications have this header field */
    if (ogs_sbi_header_find(request->http.headers, OGS_SBI_CUSTOM_CALLBACK))
        return false;
    ogs_assert(request->h.uri);
    return ogs_sbi_oauth2_service_from_uri(request->h.uri, NULL) != OpenAPI_service_name_NULL;
}

bool ogs_sbi_access_token_send_request(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data)
{
    OpenAPI_service_name_e service;
    ogs_sbi_nf_instance_t *consumer = NULL;
    pending_t *pending = NULL;
    const ogs_sbi_nf_instance_t *target = NULL;

    ogs_assert(client);
    ogs_assert(client_cb);
    ogs_assert(request);

    service = ogs_sbi_oauth2_service_from_uri(request->h.uri, NULL);
    ogs_assert(service);
    consumer = ogs_sbi_access_token_consumer(service);

    pending = ogs_calloc(1, sizeof(*pending));
    ogs_assert(pending);
    pending->request = ogs_sbi_request_copy(request);
    if (!pending->request) {
        ogs_free(pending);
        return false;
    }
    pending->client = client;
    OGS_OBJECT_REF(client);
    pending->client_cb = client_cb;
    pending->data = data;
    ogs_list_add(&pending_list, &pending->node);

    /* TS 29.500 V19.7.1 clause 6.10.2.5: without the target apiRoot, the SCP selects the NF service producer */
    pending->delegated = client == NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance) &&
        !ogs_sbi_header_find(request->http.headers, OGS_SBI_CUSTOM_TARGET_APIROOT);

    if (ogs_sbi_oauth2_config()->by_nf_instance && !pending->delegated)
        target = ogs_sbi_target_nf_instance(client, request);
    pending->access = access_find_or_add(
            consumer, ogs_sbi_service_name_to_nf_type(service), target ? target->id : NULL,
            OpenAPI_service_name_ToString(service));
    if (ogs_sbi_oauth2_config()->resource_scopes)
        add_resource_scope(pending);

    if (pending->delegated) {
        /*
         * TS 29.500 V19.7.1 clause 6.10.11.2.1: the SCP asks for the token with what is in these header fields.
         */
        ogs_sbi_header_replace(pending->request->http.headers, OGS_SBI_CUSTOM_ACCESS_SCOPE, pending->access->scope);
        ogs_sbi_header_replace(pending->request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_NF_INSTANCE_ID, consumer->id);
    }

    if (!has_token(pending->access) && !pending->delegated) {
        if (!pending->access->asking && !ask_token(pending->access)) {
            pending_free(pending);
            return false;
        }
        ogs_list_add(&pending->access->waiting, pending);
        return true;
    }
    if (!send_pending(pending)) {
        pending_free(pending);
        return false;
    }
    return true;
}

/* False if the request does not have one, or it is already in the token */
static bool add_resource_scope(pending_t *pending)
{
    access_t *access = pending->access;
    const char *resource_scope = ogs_sbi_resource_scope(pending->request->h.method, pending->request->h.uri);
    char *scope = NULL;

    if (!resource_scope || ogs_sbi_resource_scope_is_granted(access->scope, resource_scope))
        return false;
    scope = ogs_msprintf("%s %s", access->scope, resource_scope);
    ogs_assert(scope);
    pending->access = access_find_or_add(access->consumer, access->target_type, access->target_id, scope);
    ogs_free(scope);
    return true;
}

/* The NF Instance ID is in the subject of the token: the MB-SMF is not the SMF, although they can be in the same process */
ogs_sbi_nf_instance_t *ogs_sbi_access_token_consumer(OpenAPI_service_name_e service)
{
    ogs_sbi_nf_instance_t *collocated = ogs_sbi_self()->collocated_instance;

    if (NF_INSTANCE_TYPE(collocated) == OpenAPI_nf_type_MB_SMF &&
            (service == OpenAPI_service_name_namf_mbs_bc || service == OpenAPI_service_name_namf_mbs_comm ||
             service == OpenAPI_service_name_npcf_mbspolicycontrol))
        return collocated;
    return ogs_sbi_self()->nf_instance;
}

static access_t *access_find_or_add(ogs_sbi_nf_instance_t *consumer, OpenAPI_nf_type_e target_type, const char *target_id, const char *scope)
{
    access_t *access = NULL, *next_access = NULL, *found = NULL;

    ogs_list_for_each_safe(&access_list, next_access, access) {
        ogs_lnode_t *node = NULL;
        bool used = access->asking;

        if (access->consumer == consumer && access->target_type == target_type && !strcmp(access->scope, scope) &&
                (target_id ? access->target_id && !strcmp(access->target_id, target_id) : !access->target_id)) {
            found = access;
            continue;
        }
        ogs_list_for_each(&pending_list, node)
            used = used || pending_of(node)->access == access;
        if (!used && !has_token(access))
            access_free(access);
    }
    if (found)
        return found;

    access = ogs_calloc(1, sizeof(*access));
    ogs_assert(access);
    access->consumer = consumer;
    access->target_type = target_type;
    if (target_id)
        access->target_id = ogs_strdup(target_id);
    access->scope = ogs_strdup(scope);
    ogs_list_add(&access_list, access);
    return access;
}

static void access_free(access_t *access)
{
    ogs_list_remove(&access_list, access);
    if (access->target_id)
        ogs_free(access->target_id);
    if (access->token)
        ogs_free(access->token);
    ogs_free(access->scope);
    ogs_free(access);
}

static bool has_token(access_t *access)
{
    if (access->token && ogs_time_now() >= access->expiry) {
        ogs_free(access->token);
        access->token = NULL;
    }
    return access->token != NULL;
}

static void set_token(access_t *access, char *token, int seconds)
{
    if (access->token)
        ogs_free(access->token);
    access->token = token;
    access->expiry = ogs_time_now() + ogs_time_from_sec(seconds);
}

/* The token is the one of pending->access, if it has one */
static bool send_pending(pending_t *pending)
{
    ogs_sbi_request_t *request = pending->request;

    if (pending->token)
        ogs_free(pending->token);
    pending->token = NULL;
    ogs_sbi_header_replace(request->http.headers, OGS_SBI_AUTHORIZATION, NULL);
    if (has_token(pending->access)) {
        char *authorization = ogs_msprintf("Bearer %s", pending->access->token);

        ogs_assert(authorization);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_AUTHORIZATION, authorization);
        ogs_free(authorization);
        pending->token = ogs_strdup(pending->access->token);
    }

    if (!ogs_sbi_client_transmit(pending->client, response_cb, request, pending))
        return false;

    /* They are in the URI now, if the request is sent again */
    ogs_sbi_http_hash_free(request->http.params);
    request->http.params = ogs_hash_make();
    ogs_assert(request->http.params);
    return true;
}

static void keep_token_of_scp(access_t *access, const ogs_sbi_response_t *response);

/* Now, or when the NRF gives the token */
static bool send_with_token(pending_t *pending)
{
    access_t *access = pending->access;

    if (has_token(access))
        return send_pending(pending);
    if (!access->asking && !ask_token(access))
        return false;
    ogs_list_add(&access->waiting, pending);
    return true;
}

static int response_cb(int status, ogs_sbi_response_t *response, void *data)
{
    pending_t *pending = data;
    access_t *access = NULL;

    ogs_assert(pending);
    access = pending->access;

    if (status != OGS_OK) {
        finish(pending, status, response);
        return OGS_OK;
    }
    ogs_assert(response);
    if (pending->delegated)
        keep_token_of_scp(access, response);

    if (!ogs_sbi_oauth2_is_challenge(response)) {
        finish(pending, status, response);
        return OGS_OK;
    }

    /* Another producer can take a token with only the name of the service */
    if (response->status == OGS_SBI_HTTP_STATUS_FORBIDDEN && !pending->repeated &&
            strstr(ogs_sbi_header_find(response->http.headers, OGS_SBI_WWW_AUTHENTICATE), "insufficient_scope") && add_resource_scope(pending)) {
        pending->repeated = true;
        if (pending->delegated)
            ogs_sbi_header_replace(pending->request->http.headers, OGS_SBI_CUSTOM_ACCESS_SCOPE, pending->access->scope);
        if (pending->delegated ? send_pending(pending) : send_with_token(pending))
            ogs_sbi_response_free(response);
        else
            finish(pending, status, response);
        return OGS_OK;
    }

    /* The token is not good for this, unless there is another one already */
    if (pending->token && access->token && !strcmp(pending->token, access->token)) {
        ogs_free(access->token);
        access->token = NULL;
    }
    /*
     * TS 29.500 V19.7.1 clause 6.7.3: “The NF service consumer may repeat the same request with a new OAuth 2.0 access token.” The one that the SCP
     * asked for has been repeated by the SCP, and another token with the same scope does not help when the scope is not enough.
     */
    if (response->status == OGS_SBI_HTTP_STATUS_UNAUTHORIZED && !pending->repeated && (pending->token || !pending->delegated)) {
        pending->repeated = true;
        if (pending->delegated ? send_pending(pending) : send_with_token(pending)) {
            ogs_sbi_response_free(response);
            return OGS_OK;
        }
    }
    finish(pending, status, response);
    return OGS_OK;
}

/*
 * TS 29.500 V19.7.1 clause 6.10.11.2.1: “The NF service consumer should store the access token received in a service response and use it in
 * subsequent service requests as defined above.”
 */
static void keep_token_of_scp(access_t *access, const ogs_sbi_response_t *response)
{
    const char *token = ogs_sbi_oauth2_bearer(ogs_sbi_header_find(response->http.headers, OGS_SBI_CUSTOM_ACCESS_TOKEN));
    const cJSON *aud = NULL;
    const char *scope = NULL;
    ogs_sbi_jwt_t jwt;
    int64_t exp = 0;

    if (!token || ogs_sbi_jwt_parse(&jwt, token) != OGS_OK)
        return;
    aud = ogs_sbi_json_get(jwt.claims, "aud");
    scope = ogs_sbi_json_get_string(jwt.claims, "scope");
    /* The next request can be for another producer: only a token for all the NFs of the type can be used */
    if (cJSON_IsString(aud) && !strcmp(aud->valuestring, OpenAPI_nf_type_ToString(access->target_type)) &&
            scope && !strcmp(scope, access->scope) && !ogs_sbi_json_get(jwt.claims, "producerSnssaiList") &&
            !ogs_sbi_json_get(jwt.claims, "producerNfSetId") && ogs_sbi_jwt_get_date(jwt.claims, "exp", &exp) &&
            exp > ogs_sbi_jwt_now())
        set_token(access, ogs_strdup(token), ogs_min(exp - ogs_sbi_jwt_now(), INT_MAX));
    ogs_sbi_jwt_clear(&jwt);
}

/*
 * The connection, and its client, are in use by the caller of the callbacks: what the request has is released later.
 */
static void finish(pending_t *pending, int status, ogs_sbi_response_t *response)
{
    ogs_assert(!pending->finished);
    pending->finished = true;
    pending->client_cb(status, response, pending->data);

    if (!t_release)
        t_release = ogs_timer_add(ogs_app()->timer_mgr, release_finished, NULL);
    if (t_release)
        ogs_timer_start(t_release, ogs_time_from_msec(1));
}

static void release_finished(void *data)
{
    ogs_lnode_t *node = NULL, *next_node = NULL;

    ogs_list_for_each_safe(&pending_list, next_node, node) {
        pending_t *pending = pending_of(node);

        if (pending->finished)
            pending_free(pending);
    }
}

static void pending_free(pending_t *pending)
{
    ogs_list_remove(&pending_list, &pending->node);
    ogs_sbi_request_free(pending->request);
    ogs_sbi_client_remove(pending->client);     /* It takes the reference off */
    if (pending->token)
        ogs_free(pending->token);
    ogs_free(pending);
}

/* === Access token request === */

static int token_cb(int status, ogs_sbi_response_t *response, void *data);
static ogs_sbi_response_t *build_denied(const pending_t *pending, const ogs_sbi_response_t *response);

static bool ask_token(access_t *access)
{
    ogs_sbi_client_t *client = NF_INSTANCE_CLIENT(ogs_sbi_self()->nrf_instance);
    ogs_sbi_request_t *request = NULL;
    char *apiroot = NULL, *assertion = NULL;
    const OpenAPI_nf_type_e audience[] = { OpenAPI_nf_type_NRF, OpenAPI_nf_type_NULL };
    bool rc = false;

    if (!client)
        client = NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance);
    if (!client) {
        ogs_error("There is no NRF to ask for an access token");
        return false;
    }

    request = ogs_sbi_access_token_build_request(
            access->consumer->id, access->consumer->nf_type, access->target_id, access->target_type, access->scope);
    if (!request)
        return false;
    apiroot = ogs_sbi_client_apiroot(client);
    ogs_assert(apiroot);
    request->h.uri = ogs_msprintf("%s/%s", apiroot, OGS_SBI_ACCESS_TOKEN_PATH);
    ogs_assert(request->h.uri);
    ogs_free(apiroot);
    assertion = ogs_sbi_cca_create(access->consumer->id, audience);
    ogs_sbi_header_replace(request->http.headers, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS, assertion);
    if (assertion)
        ogs_free(assertion);

    rc = ogs_sbi_send_request_to_nrf(OpenAPI_service_name_nnrf_oauth2, NULL, token_cb, request, access);
    access->asking = rc;
    ogs_sbi_request_free(request);
    return rc;
}

static int token_cb(int status, ogs_sbi_response_t *response, void *data)
{
    access_t *access = data;
    pending_t *pending = NULL, *next_pending = NULL;
    ogs_list_t waiting;
    char *token = NULL;
    int seconds = 0;

    ogs_assert(access);
    access->asking = false;

    if (status == OGS_OK && response->status == OGS_SBI_HTTP_STATUS_OK) {
        token = ogs_sbi_access_token_parse_response(response, &seconds);
        if (token)
            set_token(access, token, seconds);
    }
    if (!token)
        ogs_warn("No access token of the NRF for [%s:%s]: %d", access->target_id ? access->target_id :
                OpenAPI_nf_type_ToString(access->target_type), access->scope, status == OGS_OK ? response->status : status);

    /* Any of them can need another token, and wait again */
    ogs_list_copy(&waiting, &access->waiting);
    ogs_list_init(&access->waiting);
    ogs_list_for_each_safe(&waiting, next_pending, pending) {
        if (token) {
            if (!send_pending(pending))
                finish(pending, OGS_ERROR, NULL);
        } else if (status == OGS_OK) {
            finish(pending, OGS_OK, build_denied(pending, response));
        } else
            finish(pending, status, NULL);
    }
    if (response)
        ogs_sbi_response_free(response);
    return OGS_OK;
}

/*
 * [Implementation-defined] Jaime (UPV): the NF gets what the SCP would answer, a 403 with the cause ACCESS_TOKEN_DENIED of TS 29.500 V19.7.1 table
 * 5.2.7.2-1, or a 503 if the NRF has not decided; no clause says what an NF does with a service request for which it has no token.
 */
static ogs_sbi_response_t *build_denied(const pending_t *pending, const ogs_sbi_response_t *nrf)
{
    bool denied = nrf->status >= 400 && nrf->status < 500 && nrf->status != OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS;
    ogs_sbi_response_t *response = ogs_sbi_response_new();
    cJSON *problem = cJSON_CreateObject();
    char *text = NULL;

    ogs_assert(response && problem);
    response->status = denied ? OGS_SBI_HTTP_STATUS_FORBIDDEN : OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE;
    response->h.method = ogs_strdup(pending->request->h.method);
    response->h.uri = ogs_strdup(pending->request->h.uri);
    cJSON_AddNumberToObject(problem, "status", response->status);
    cJSON_AddStringToObject(problem, "title", "No access token");
    if (denied)
        cJSON_AddStringToObject(problem, "cause", "ACCESS_TOKEN_DENIED");
    text = cJSON_PrintUnformatted(problem);
    ogs_assert(text);
    cJSON_Delete(problem);
    response->http.content = ogs_strdup(text);
    response->http.content_length = strlen(text);
    cJSON_free(text);
    ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_PROBLEM_TYPE);
    return response;
}

ogs_sbi_request_t *ogs_sbi_access_token_build_request(
        const char *nf_instance_id, OpenAPI_nf_type_e nf_type, const char *target_id, OpenAPI_nf_type_e target_type, const char *scope)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    char *form = NULL;

    if (!request)
        return NULL;

    form = ogs_sbi_form_add(form, "grant_type", "client_credentials");
    form = ogs_sbi_form_add(form, "nfInstanceId", nf_instance_id);
    if (nf_type)
        form = ogs_sbi_form_add(form, "nfType", OpenAPI_nf_type_ToString(nf_type));
    if (target_id)
        form = ogs_sbi_form_add(form, "targetNfInstanceId", target_id);
    else
        form = ogs_sbi_form_add(form, "targetNfType", OpenAPI_nf_type_ToString(target_type));
    form = ogs_sbi_form_add(form, "scope", scope);

    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->http.content = form;
    request->http.content_length = strlen(form);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_FORM_TYPE);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_USER_AGENT, OpenAPI_nf_type_ToString(NF_INSTANCE_TYPE(ogs_sbi_self()->nf_instance)));
    ogs_sbi_header_set(request->http.headers, OGS_SBI_ACCEPT, OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);
    return request;
}

char *ogs_sbi_access_token_parse_response(const ogs_sbi_response_t *response, int *seconds)
{
    cJSON *body = NULL;
    const cJSON *expires_in = NULL;
    const char *token = NULL, *type = NULL;
    ogs_sbi_jwt_t jwt;
    char *copy = NULL;
    int64_t exp = 0, valid = 0;

    ogs_assert(response);
    ogs_assert(seconds);

    body = response->http.content ? cJSON_Parse(response->http.content) : NULL;
    token = ogs_sbi_json_get_string(body, "access_token");
    type = ogs_sbi_json_get_string(body, "token_type");
    expires_in = ogs_sbi_json_get(body, "expires_in");
    if (!token || !type || ogs_strcasecmp(type, "Bearer") || !ogs_sbi_is_token68(token)) {
        ogs_error("The access token response has no access token");
        cJSON_Delete(body);
        return NULL;
    }

    if (ogs_sbi_json_is_integer(expires_in, 1, INT_MAX)) {
        valid = expires_in->valuedouble;
    } else if (ogs_sbi_jwt_parse(&jwt, token) == OGS_OK) {
        /* TS 29.510 V19.8.0 table 6.3.5.2.3-1: it is optional, but the token has the time */
        if (ogs_sbi_jwt_get_date(jwt.claims, "exp", &exp))
            valid = ogs_min(exp - ogs_sbi_jwt_now(), INT_MAX);
        ogs_sbi_jwt_clear(&jwt);
    }
    /* A new one is asked before this one expires, or it could do so on the way to the producer */
    valid -= ogs_min(valid / 10, 30);
    if (valid > 0) {
        copy = ogs_strdup(token);
        *seconds = valid;
    } else
        ogs_error("The access token has expired");
    cJSON_Delete(body);
    return copy;
}

bool ogs_sbi_is_token68(const char *text)
{
    ogs_assert(text);

    if (!*text || strlen(text) > OGS_SBI_JWT_MAX_LEN)
        return false;
    for (; *text; text++)
        if (!isalnum((unsigned char)*text) && !strchr("-._~+/=", *text))
            return false;
    return true;
}

char *ogs_sbi_form_add(char *form, const char *name, const char *value)
{
    char *encoded = NULL, *q = NULL;

    ogs_assert(name);
    ogs_assert(value);

    q = encoded = ogs_malloc(3 * strlen(value) + 1);
    ogs_assert(encoded);
    for (; *value; value++) {
        if (isalnum((unsigned char)*value) || strchr("-._~", *value))
            *q++ = *value;
        else
            q += sprintf(q, "%%%02X", (unsigned char)*value);
    }
    *q = 0;

    form = form ? ogs_mstrcatf(form, "&%s=%s", name, encoded) : ogs_msprintf("%s=%s", name, encoded);
    ogs_assert(form);
    ogs_free(encoded);
    return form;
}

ogs_sbi_request_t *ogs_sbi_request_copy(const ogs_sbi_request_t *request)
{
    ogs_sbi_request_t *copy = ogs_sbi_request_new();
    ogs_hash_index_t *hi = NULL;

    ogs_assert(request);
    if (!copy)
        return NULL;

    ogs_assert(request->h.method && request->h.uri);
    copy->h.method = ogs_strdup(request->h.method);
    copy->h.uri = ogs_strdup(request->h.uri);
    for (hi = ogs_hash_first(request->http.headers); hi; hi = ogs_hash_next(hi))
        ogs_sbi_header_set(copy->http.headers, (const char *)ogs_hash_this_key(hi), (const char *)ogs_hash_this_val(hi));
    for (hi = ogs_hash_first(request->http.params); hi; hi = ogs_hash_next(hi))
        ogs_sbi_header_set(copy->http.params, (const char *)ogs_hash_this_key(hi), (const char *)ogs_hash_this_val(hi));
    if (request->http.content) {
        copy->http.content = ogs_malloc(request->http.content_length + 1);
        ogs_assert(copy->http.content);
        memcpy(copy->http.content, request->http.content, request->http.content_length);
        copy->http.content[request->http.content_length] = 0;
        copy->http.content_length = request->http.content_length;
    }
    return copy;
}
