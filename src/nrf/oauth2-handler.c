/*
 * The NRF as the authorization server of the service based interface (Nnrf_AccessToken).
 *
 * Basis: 3GPP TS 29.510 V19.8.0 clauses 5.4 and 6.3, 3GPP TS 33.501 V19.7.0 clause 13.4.1.
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify it under the terms of the GNU Affero General Public
 * License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later
 * version.
 */

#include "oauth2-handler.h"

#define MAX_SCOPE_TOKENS 32

void nrf_oauth2_reply_clear(nrf_oauth2_reply_t *reply)
{
    ogs_assert(reply);
    if (reply->content) ogs_free(reply->content);
    memset(reply, 0, sizeof(*reply));
}

/* An AccessTokenErr (TS 29.510 clause 6.3.5.2.5), with the headers of tables 6.3.4.2.2-3 and 6.3.4.2.2-4 */
static void reply_token_error(nrf_oauth2_reply_t *reply, const char *error, const char *description)
{
    memset(reply, 0, sizeof(*reply));
    reply->status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
    reply->content = ogs_sbi_oauth2_token_err_build(error, description);
    reply->content_type = OGS_SBI_CONTENT_JSON_TYPE;
    reply->no_store = true;
    ogs_warn("[Access Token Request] %s [%s]", error, description ? description : "");
}

/* A ProblemDetails; param, when given, is the one entry of invalidParams (the attribute that is missing or wrong) */
static void reply_problem_param(
        nrf_oauth2_reply_t *reply, int status, const char *title, const char *cause, const char *detail, const char *param)
{
    cJSON *item = cJSON_CreateObject();

    ogs_assert(item);
    memset(reply, 0, sizeof(*reply));
    cJSON_AddStringToObject(item, "title", title);
    cJSON_AddNumberToObject(item, "status", status);
    if (detail) cJSON_AddStringToObject(item, "detail", detail);
    cJSON_AddStringToObject(item, "cause", cause);
    if (param) {
        cJSON *array = cJSON_AddArrayToObject(item, "invalidParams");
        cJSON *entry = cJSON_CreateObject();

        ogs_assert(array);
        ogs_assert(entry);
        cJSON_AddStringToObject(entry, "param", param);
        cJSON_AddStringToObject(entry, "reason", detail ? detail : cause);
        cJSON_AddItemToArray(array, entry);
    }
    reply->status = status;
    reply->content = cJSON_PrintUnformatted(item);
    reply->content_type = OGS_SBI_CONTENT_PROBLEM_TYPE;
    cJSON_Delete(item);
    ogs_warn("[Nnrf_AccessToken] %d %s [%s]", status, cause, detail ? detail : "");
}

static void reply_problem(
        nrf_oauth2_reply_t *reply, int status, const char *title, const char *cause, const char *detail)
{
    reply_problem_param(reply, status, title, cause, detail, NULL);
}

static bool type_is_allowed(const OpenAPI_nf_type_e *list, int num, OpenAPI_nf_type_e nf_type)
{
    int i;

    /* an empty list does not restrict (the profile has no allowedNfTypes) */
    if (num == 0) return true;
    for (i = 0; i < num; i++)
        if (list[i] == nf_type) return true;
    return false;
}

/*
 * The authorization parameters of the NF profile of the producer, the ones the NRF uses to tell whether an NF can be discovered
 * by a consumer: allowedNfTypes of the NF instance and of the NF service.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.3.5.2.2 (NOTE 3 of table 6.3.5.2.2-1).
 */
static bool consumer_is_authorized(
        ogs_sbi_nf_instance_t *producer, ogs_sbi_nf_service_t *service, OpenAPI_nf_type_e consumer_nf_type)
{
    return type_is_allowed(producer->allowed_nf_type, producer->num_of_allowed_nf_type, consumer_nf_type) &&
            type_is_allowed(service->allowed_nf_type, service->num_of_allowed_nf_type, consumer_nf_type);
}

/* true if the member of the JSON object of a map of arrays is there; *has_scope tells whether its array has the scope */
static bool map_member_has(const cJSON *map, const char *key, bool case_insensitive, const char *scope, bool *has_scope)
{
    cJSON *member = NULL, *item = NULL;

    *has_scope = false;
    if (!map) return false;
    cJSON_ArrayForEach(member, map) {
        if (!member->string) continue;
        if (case_insensitive ? ogs_strcasecmp(member->string, key) != 0 : strcmp(member->string, key) != 0) continue;
        cJSON_ArrayForEach(item, member)
            if (cJSON_IsString(item) && item->valuestring && strcmp(item->valuestring, scope) == 0)
                *has_scope = true;
        return true;
    }
    return false;
}

/*
 * Why: an NF service that registers the operations it allows per NF type and per NF instance allows its consumers only the scopes
 * of their NF type or NF instance.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.3 (NOTE 11 of table 6.1.6.2.3-1).
 */
static bool scope_is_allowed(
        ogs_sbi_nf_service_t *service, OpenAPI_nf_type_e consumer_nf_type, const char *consumer_id, const char *scope)
{
    bool in_type = false, in_instance = false, instance_listed = false, has_scope;

    /* without both maps the scopes are not limited by the service */
    if (!service->allowed_operations_per_nf_type && !service->allowed_operations_per_nf_instance) return true;
    if (map_member_has(service->allowed_operations_per_nf_type, OpenAPI_nf_type_ToString(consumer_nf_type), false, scope, &has_scope))
        in_type = has_scope;
    if (consumer_id && map_member_has(service->allowed_operations_per_nf_instance, consumer_id, true, scope, &has_scope)) {
        instance_listed = true;
        in_instance = has_scope;
    }
    if (service->is_allowed_operations_per_nf_instance_overrides && service->allowed_operations_per_nf_instance_overrides)
        return instance_listed ? in_instance : in_type;
    return in_type || in_instance;
}

/*
 * The slices that the profile of the producer allows (allowedNssais) against the requesterSnssaiList of the request: allowed when
 * the profile has none, or the list has one of its slices; without a list the request is let through, unless the operator's
 * policy is to ask for it.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 5.4.2.2.1.
 */
typedef enum { SLICE_ALLOWED, SLICE_DENIED, SLICE_NEEDS_LIST } slice_decision_e;

static slice_decision_e slice_decision(ogs_sbi_nf_instance_t *producer, const ogs_sbi_oauth2_token_req_t *req)
{
    int i, j;

    if (producer->num_of_allowed_nssai == 0) return SLICE_ALLOWED;
    if (req->num_of_requester_snssai == 0)
        return ogs_sbi_oauth2_config()->require_requester_info ? SLICE_NEEDS_LIST : SLICE_ALLOWED;
    for (i = 0; i < req->num_of_requester_snssai; i++)
        for (j = 0; j < producer->num_of_allowed_nssai; j++)
            /* an allowed ExtSnssai with sdRanges or wildcardSd allows every S-NSSAI in them. Basis: 3GPP TS 29.571 V19.8.0, clause 5.4.4.66. */
            if (ogs_sbi_snssai_intersect(&req->requester_snssai[i], NULL,
                        &producer->allowed_nssai[j], &producer->allowed_nssai_ext[j], NULL, NULL))
                return SLICE_ALLOWED;
    return SLICE_DENIED;
}

static void check_producer(
        ogs_sbi_nf_instance_t *producer, int service_name, OpenAPI_nf_type_e consumer_nf_type, const char *consumer_id, const char *scope,
        const ogs_sbi_oauth2_token_req_t *req, bool *offered, bool *authorized, bool *needs_list)
{
    ogs_sbi_nf_service_t *service = ogs_sbi_nf_service_find_by_name(producer, service_name);

    if (!service) return;
    *offered = true;
    if (!consumer_is_authorized(producer, service, consumer_nf_type)) return;
    if (!scope_is_allowed(service, consumer_nf_type, consumer_id, scope)) return;
    switch (slice_decision(producer, req)) {
    case SLICE_ALLOWED:
        *authorized = true;
        break;
    case SLICE_NEEDS_LIST:
        *needs_list = true;
        break;
    default:
        break;
    }
}

/*
 * true if a producer allows the consumer the service: the NF instance target if there is one, any registered NF instance of
 * target_nf_type otherwise. *offered tells whether a producer offers the service at all.
 */
static bool service_is_authorized(
        ogs_sbi_nf_instance_t *target, OpenAPI_nf_type_e target_nf_type, int service_name,
        OpenAPI_nf_type_e consumer_nf_type, const char *consumer_id, const char *scope,
        const ogs_sbi_oauth2_token_req_t *req, bool *offered, bool *needs_list)
{
    ogs_sbi_nf_instance_t *candidate = NULL;
    bool authorized = false;

    *offered = false;
    *needs_list = false;
    if (target) {
        check_producer(target, service_name, consumer_nf_type, consumer_id, scope, req, offered, &authorized, needs_list);
        return authorized;
    }
    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, candidate) {
        if (NF_INSTANCE_EXCLUDED_FROM_DISCOVERY(candidate) || candidate->nf_type != target_nf_type)
            continue;
        check_producer(candidate, service_name, consumer_nf_type, consumer_id, scope, req, offered, &authorized, needs_list);
        if (authorized) break;
    }
    /* a producer that allows the consumer is enough: the missing list matters only when no producer does */
    if (authorized) *needs_list = false;
    return authorized;
}

static bool plmn_is_in_profile(ogs_sbi_nf_instance_t *nf_instance, const char *mcc, const char *mnc)
{
    ogs_plmn_id_t wanted;
    int i;

    /* a profile without PLMN ID has nothing to compare with */
    if (nf_instance->num_of_plmn_id == 0) return true;
    if (!mcc || !mnc || strlen(mcc) != 3 || strlen(mnc) < 2 || strlen(mnc) > 3) return false;
    memset(&wanted, 0, sizeof(wanted));
    ogs_plmn_id_build(&wanted, atoi(mcc), atoi(mnc), strlen(mnc));
    for (i = 0; i < nf_instance->num_of_plmn_id; i++)
        if (memcmp(&nf_instance->plmn_id[i], &wanted, sizeof(wanted)) == 0) return true;
    return false;
}

static bool content_type_is(const char *content_type, const char *media_type)
{
    size_t len = strlen(media_type);

    return content_type && ogs_strncasecmp(content_type, media_type, len) == 0 &&
            (content_type[len] == '\0' || content_type[len] == ';' || content_type[len] == ' ');
}

void nrf_oauth2_token(const char *content_type, const char *body, int64_t now, nrf_oauth2_reply_t *reply)
{
    ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();
    ogs_sbi_oauth2_key_t *key = ogs_sbi_oauth2_signing_key();
    ogs_sbi_oauth2_token_req_t req;
    ogs_sbi_oauth2_claims_t claims;
    ogs_sbi_nf_instance_t *consumer = NULL, *target = NULL;
    int i, n, denied = 0, needs_list_count = 0;
    char *scope_copy = NULL, *tokens[MAX_SCOPE_TOKENS], *granted = NULL, *payload = NULL, *access_token = NULL;
    char *response_content = NULL;
    OpenAPI_nf_type_e target_nf_type;

    ogs_assert(reply);
    memset(reply, 0, sizeof(*reply));
    memset(&req, 0, sizeof(req));

    if (!key) {
        reply_problem(reply, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "No signing key",
                "SYSTEM_FAILURE", "The NRF has no usable key to sign an access token with");
        return;
    }

    /* the form is the format of the request, the JSON format is supported as well (TS 29.510 clause 6.3.3.2.2) */
    if (!body || !*body) {
        reply_token_error(reply, "invalid_request", "No request body");
        return;
    }
    if (content_type_is(content_type, "application/json")) {
        if (ogs_sbi_oauth2_token_req_parse_json(body, &req) != OGS_OK) {
            reply_token_error(reply, "invalid_request", "The JSON body is not an access token request");
            return;
        }
    } else if (!content_type || content_type_is(content_type, "application/x-www-form-urlencoded")) {
        if (ogs_sbi_oauth2_token_req_parse(body, &req) != OGS_OK) {
            reply_token_error(reply, "invalid_request", "The body is not a form");
            return;
        }
    } else {
        reply_token_error(reply, "invalid_request", "Unsupported content type");
        return;
    }

    /* the mandatory members: grant_type, nfInstanceId and scope (TS 29.510 table 6.3.5.2.2-1 and its NOTE 2) */
    if (!req.grant_type) {
        reply_token_error(reply, "invalid_request", "No grant_type");
        goto done;
    }
    if (strcmp(req.grant_type, "client_credentials") != 0) {
        reply_token_error(reply, "unsupported_grant_type", "Only client_credentials is supported");
        goto done;
    }
    if (!req.nf_instance_id) {
        reply_token_error(reply, "invalid_request", "No nfInstanceId");
        goto done;
    }
    if (!req.scope || !*req.scope) {
        reply_token_error(reply, "invalid_request", "No scope");
        goto done;
    }

    /*
     * The consumer is the NF instance registered under nfInstanceId, with the NF type and the PLMN ID of its profile.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 5.4.2.2.1.
     */
    consumer = ogs_sbi_nf_instance_find(req.nf_instance_id);
    if (!consumer) {
        reply_token_error(reply, "invalid_client", "The NF instance is not registered");
        goto done;
    }
    if (req.nf_type && req.nf_type != consumer->nf_type) {
        reply_token_error(reply, "invalid_client", "The NF type is not the one of the NF profile");
        goto done;
    }
    if (req.requester_mcc && !plmn_is_in_profile(consumer, req.requester_mcc, req.requester_mnc)) {
        reply_token_error(reply, "invalid_client", "The PLMN ID is not one of the NF profile");
        goto done;
    }

    /* the producers: the NF instance of targetNfInstanceId, or the NF instances of targetNfType */
    if (req.target_nf_instance_id) {
        target = ogs_sbi_nf_instance_find(req.target_nf_instance_id);
        if (!target || NF_INSTANCE_EXCLUDED_FROM_DISCOVERY(target)) {
            reply_token_error(reply, "invalid_request", "The target NF instance is not registered");
            goto done;
        }
        if (req.target_nf_type && req.target_nf_type != target->nf_type) {
            reply_token_error(reply, "invalid_request", "The target NF instance is not of the target NF type");
            goto done;
        }
        target_nf_type = target->nf_type;
    } else if (req.target_nf_type) {
        target_nf_type = req.target_nf_type;
    } else {
        reply_token_error(reply, "invalid_request", "Neither targetNfType nor targetNfInstanceId");
        goto done;
    }

    /*
     * The scope is a list of service names; the token carries those of them that a producer offers and allows to the consumer.
     * Basis: 3GPP TS 33.501 V19.7.0, clause 13.4.1.1.2.
     */
    scope_copy = ogs_strdup(req.scope);
    ogs_assert(scope_copy);
    n = 0;
    {
        char *saveptr = NULL, *p;

        for (p = strtok_r(scope_copy, " ", &saveptr); p; p = strtok_r(NULL, " ", &saveptr)) {
            if (n >= MAX_SCOPE_TOKENS) {
                reply_token_error(reply, "invalid_scope", "Too many scopes");
                goto done;
            }
            tokens[n++] = p;
        }
    }
    for (i = 0; i < n; i++) {
        /*
         * A scope is a service name or, for an API that defines such scopes, "<service>:<resource>"; the service of a resource
         * level scope is the one that has to be offered and allowed.
         * Basis: 3GPP TS 29.510 V19.8.0, clause 6.3.5.2.2.
         */
        const char *colon = strchr(tokens[i], ':');
        char service[64];
        size_t service_len = colon ? (size_t)(colon - tokens[i]) : strlen(tokens[i]);
        int service_name;
        bool offered = false, authorized = false, needs_list = false;

        if (service_len == 0 || service_len >= sizeof(service)) {
            reply_token_error(reply, "invalid_scope", "The scope is not a service name");
            goto done;
        }
        memcpy(service, tokens[i], service_len);
        service[service_len] = '\0';
        service_name = ogs_sbi_service_name_id_from_string(service);

        /* the internal service ids (from 1000 on) are no ServiceName of TS 29.510 */
        if (service_name == OpenAPI_service_name_NULL || service_name >= 1000) {
            reply_token_error(reply, "invalid_scope", "The scope is not a service name");
            goto done;
        }
        if (colon && !ogs_sbi_oauth2_resource_scope_is_defined(service, colon + 1)) {
            reply_token_error(reply, "invalid_scope", "The scope is not defined by the API of the service");
            goto done;
        }
        authorized = service_is_authorized(
                target, target_nf_type, service_name, consumer->nf_type, consumer->id, tokens[i], &req, &offered, &needs_list);
        if (authorized) {
            /* a name given twice is granted once */
            if (!granted || !ogs_sbi_oauth2_scope_has(granted, tokens[i])) {
                char *joined = granted ? ogs_msprintf("%s %s", granted, tokens[i]) : ogs_strdup(tokens[i]);

                ogs_assert(joined);
                if (granted) ogs_free(granted);
                granted = joined;
            }
        } else if (needs_list) {
            needs_list_count++;
        } else if (offered) {
            denied++;
        }
    }
    if (!granted) {
        /*
         * The profile of a producer has allowedNssais and the request has no requesterSnssaiList: the missing information is named.
         * Basis: 3GPP TS 29.510 V19.8.0, clause 5.4.2.2.1.
         */
        if (needs_list_count)
            reply_problem_param(reply, OGS_SBI_HTTP_STATUS_FORBIDDEN, "Missing requester information", "MISSING_PARAMETER",
                    "The NF profile of the NF service producer limits the slices that may access it: requesterSnssaiList is needed",
                    "requesterSnssaiList");
        else if (denied)
            reply_token_error(reply, "unauthorized_client", "The NF service consumer is not allowed to access the service");
        else
            reply_token_error(reply, "invalid_scope", "No NF service producer offers the service");
        goto done;
    }

    /* the claims (TS 29.510 clause 6.3.5.2.4) and the token, signed with the key of the NRF */
    memset(&claims, 0, sizeof(claims));
    claims.iss = ogs_sbi_self()->nf_instance->id;
    claims.sub = consumer->id;
    claims.is_aud = true;
    if (target) {
        claims.aud_id[0] = target->id;
        claims.num_of_aud_id = 1;
    } else {
        claims.aud_nf_type = target_nf_type;
    }
    claims.scope = granted;
    claims.exp = now + config->token_lifetime;
    claims.is_iat = true;
    claims.iat = now;
    claims.consumer_mcc = req.requester_mcc;
    claims.consumer_mnc = req.requester_mnc;
    claims.producer_mcc = req.target_mcc;
    claims.producer_mnc = req.target_mnc;
    payload = ogs_sbi_oauth2_claims_build(&claims);
    ogs_assert(payload);
    access_token = ogs_sbi_oauth2_jws_sign(key, config->kid, payload);
    if (!access_token) {
        reply_problem(reply, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "Cannot sign the access token",
                "SYSTEM_FAILURE", NULL);
        goto done;
    }

    /*
     * The service names are in the response if they are not those of the request.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 5.4.2.2.1.
     */
    response_content = ogs_sbi_oauth2_token_rsp_build(
            access_token, config->token_lifetime, strcmp(granted, req.scope) != 0 ? granted : NULL);
    ogs_assert(response_content);
    memset(reply, 0, sizeof(*reply));
    reply->status = OGS_SBI_HTTP_STATUS_OK;
    reply->content = response_content;
    reply->content_type = OGS_SBI_CONTENT_JSON_TYPE;
    reply->no_store = true;
    ogs_info("[%s] Access token issued [aud:%s scope:%s]", consumer->id,
            target ? target->id : OpenAPI_nf_type_ToString(target_nf_type), granted);

done:
    if (access_token) ogs_free(access_token);
    if (payload) ogs_free(payload);
    if (granted) ogs_free(granted);
    if (scope_copy) ogs_free(scope_copy);
    ogs_sbi_oauth2_token_req_clear(&req);
}

void nrf_oauth2_retrieve_key(const char *body, nrf_oauth2_reply_t *reply)
{
    ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();
    ogs_sbi_oauth2_key_t *key = ogs_sbi_oauth2_signing_key(), *public_key = NULL;
    char *issuer = NULL, *kid = NULL, *raw = NULL;

    ogs_assert(reply);
    memset(reply, 0, sizeof(*reply));

    if (!key) {
        reply_problem(reply, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "No signing key",
                "SYSTEM_FAILURE", "The NRF has no key");
        return;
    }
    if (!body || ogs_sbi_oauth2_retrieve_key_req_parse(body, &issuer, &kid) != OGS_OK) {
        reply_problem(reply, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Not a RetrieveKeyReq", "INVALID_MSG_FORMAT",
                "issuer and headerParameters are mandatory");
        return;
    }

    /*
     * The NRF hands out the key of its own tokens: the issuer is this NRF, and the key is the one named by the header parameter.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.3.4.3.2.
     */
    if (strcmp(issuer, ogs_sbi_self()->nf_instance->id) != 0) {
        reply_problem(reply, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Unknown issuer", "UNKNOWN_ISSUER", issuer);
        goto done;
    }
    if ((config->kid || kid) && (!config->kid || !kid || strcmp(config->kid, kid) != 0)) {
        reply_problem(reply, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "No such key", "KEY_IDENTIFICATION_FAIL",
                "The header parameters do not identify a key of this NRF");
        goto done;
    }

    if (config->public_key) public_key = ogs_sbi_oauth2_key_load_public(config->public_key);
    raw = ogs_sbi_oauth2_key_raw_public_key(public_key ? public_key : key);
    if (!raw) {
        reply_problem(reply, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "Cannot encode the key", "SYSTEM_FAILURE", NULL);
        goto done;
    }
    reply->status = OGS_SBI_HTTP_STATUS_OK;
    reply->content = ogs_sbi_oauth2_retrieve_key_rsp_build(raw);
    reply->content_type = OGS_SBI_CONTENT_JSON_TYPE;

done:
    if (raw) ogs_free(raw);
    ogs_sbi_oauth2_key_free(public_key);
    if (issuer) ogs_free(issuer);
    if (kid) ogs_free(kid);
}

ogs_sbi_response_t *nrf_oauth2_build_response(const nrf_oauth2_reply_t *reply)
{
    ogs_sbi_response_t *response;

    ogs_assert(reply);
    response = ogs_sbi_response_new();
    if (!response) {
        ogs_error("ogs_sbi_response_new() failed");
        return NULL;
    }
    response->status = reply->status;
    if (reply->content) {
        response->http.content = ogs_strdup(reply->content);
        ogs_assert(response->http.content);
        response->http.content_length = strlen(response->http.content);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, reply->content_type);
    }
    if (reply->no_store) {
        ogs_sbi_header_set(response->http.headers, "Cache-Control", "no-store");
        ogs_sbi_header_set(response->http.headers, "Pragma", "no-cache");
    }
    return response;
}

const char *nrf_oauth2_resource(ogs_sbi_request_t *request)
{
    if (!ogs_sbi_oauth2_config()->enabled) return NULL;
    return ogs_sbi_oauth2_request_resource(request);
}

bool nrf_nnrf_handle_oauth2(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request, const char *resource)
{
    nrf_oauth2_reply_t reply;
    ogs_sbi_response_t *response;

    ogs_assert(stream);
    ogs_assert(request);
    ogs_assert(resource);

    if (!strcmp(resource, OGS_SBI_OAUTH2_RESOURCE_TOKEN))
        nrf_oauth2_token(ogs_sbi_oauth2_header_get(request->http.headers, OGS_SBI_CONTENT_TYPE),
                request->http.content, (int64_t)time(NULL), &reply);
    else
        nrf_oauth2_retrieve_key(request->http.content, &reply);

    response = nrf_oauth2_build_response(&reply);
    nrf_oauth2_reply_clear(&reply);
    if (!response) {
        ogs_assert(true == ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL, "Cannot build the response", NULL, NULL));
        return false;
    }
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    return true;
}
