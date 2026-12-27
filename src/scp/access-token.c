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


#include "access-token.h"

bool scp_access_token_is_needed(const scp_assoc_t *assoc, const ogs_sbi_request_t *request)
{
    ogs_assert(assoc);
    ogs_assert(request);

    /*
     * [Not implemented] Jaime (UPV): the access tokens for the producers of another PLMN, which are the ones of the NRF of that PLMN (TS 33.501
     * clause 13.4.1.2). The NRF here does not ask another NRF for them.
     */
    return ogs_sbi_oauth2_config()->enabled && assoc->service_name && !assoc->target_apiroot &&
        !ogs_sbi_header_find(request->http.headers, OGS_SBI_AUTHORIZATION) &&
        !ogs_sbi_header_find(request->http.headers, OGS_SBI_CUSTOM_CALLBACK) &&
        !ogs_sbi_header_find(request->http.headers, OGS_SBI_CUSTOM_TARGET_APIROOT) &&
        ogs_sbi_oauth2_service_from_uri(request->h.uri, NULL);
}

/* The nfInstanceId of an access token request (TS 29.510 V19.8.0 table 6.3.5.2.2-1), to be freed; empty if it is not there as such */
static char *requester_of(const ogs_sbi_request_t *request)
{
#define PARAMETER "nfInstanceId="
    const char *p = request->http.content;

    while (p && strncmp(p, PARAMETER, strlen(PARAMETER)))
        if ((p = strchr(p, '&')))
            p++;
    p = p ? p + strlen(PARAMETER) : "";
    return ogs_strndup(p, strcspn(p, "&"));
}

/*
 * [Implementation-defined] Jaime (UPV): the producer and the NRF only know the SCP, so the SCP compares the certificate of the consumer with who
 * the consumer says that it is: in its access token, in the request for one and in the discovery header field with which the SCP asks for one.
 * TS 33.501 V19.7.0 clause 13.3.2.2 relies for it on the “authentication between NF Service Consumer and SCP”.
 */
bool scp_access_token_check_consumer(const ogs_sbi_request_t *request, ogs_sbi_stream_t *stream)
{
    const char *requester = NULL, *token = NULL, *wrong = NULL;
    ogs_sbi_jwt_t jwt;

    ogs_assert(request);
    ogs_assert(stream);

    if (!ogs_sbi_oauth2_config()->enabled || !request->peer_cert)
        return true;

    requester = ogs_sbi_header_find(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_NF_INSTANCE_ID);
    if (requester && !ogs_sbi_oauth2_is_from(request, requester))
        wrong = OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_NF_INSTANCE_ID;

    token = ogs_sbi_oauth2_bearer(ogs_sbi_header_find(request->http.headers, OGS_SBI_AUTHORIZATION));
    if (!wrong && token && ogs_sbi_jwt_parse(&jwt, token) == OGS_OK) {
        const char *sub = ogs_sbi_json_get_string(jwt.claims, "sub");

        /* the producer verifies the rest */
        if (sub && !ogs_sbi_oauth2_is_from(request, sub))
            wrong = "sub";
        ogs_sbi_jwt_clear(&jwt);
    }

    if (!wrong && ogs_sbi_uri_has_secrets(request->h.uri)) {
        char *id = requester_of(request);

        ogs_assert(id);
        if (!ogs_sbi_oauth2_is_from(request, id))
            wrong = "nfInstanceId";
        ogs_free(id);
    }
    if (!wrong)
        return true;

    ogs_warn("[%s] %s: %s is not of the NF of the certificate", request->h.method, request->h.uri, wrong);
    ogs_expect(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, NULL, "Forbidden",
                "The certificate is of another NF", !strcmp(wrong, "sub") ? "ACCESS_TOKEN_CLAIM_MISMATCH" : NULL));
    return false;
}

const char *scp_access_token_missing_header(const scp_assoc_t *assoc)
{
    ogs_assert(assoc);

    return assoc->discovery_option->requester_nf_instance_id ? NULL : OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_NF_INSTANCE_ID;
}

/*
 * TS 29.500 V19.7.1 clause 6.10.11.2.2: “the SCP shall reject the service request with a 400 Bad Request response including a ProblemDetails IE”
 */
void scp_access_token_send_missing(ogs_sbi_stream_t *stream, const char *param)
{
    cJSON *problem = cJSON_CreateObject(), *params = NULL, *item = cJSON_CreateObject();

    ogs_assert(stream);
    ogs_assert(param);
    ogs_assert(problem && item);

    cJSON_AddNumberToObject(problem, "status", OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    cJSON_AddStringToObject(problem, "title", "The access token cannot be requested");
    cJSON_AddStringToObject(problem, "cause", "MISSING_ACCESS_TOKEN_INFO");
    params = cJSON_AddArrayToObject(problem, "invalidParams");
    ogs_assert(params);
    cJSON_AddStringToObject(item, "param", param);
    cJSON_AddItemToArray(params, item);
    ogs_expect(true == ogs_sbi_server_send_json(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, OGS_SBI_CONTENT_PROBLEM_TYPE, NULL, problem));
    cJSON_Delete(problem);
}

/* === Access token request === */

static int token_cb(int status, ogs_sbi_response_t *response, void *data);

/*
 * [Implementation-defined] Jaime (UPV): the SCP keeps no access tokens. The consumer keeps the one that it gets in 3gpp-Sbi-Access-Token, and
 * the SCP does not have to know whether another request with the same NF Instance ID comes from the same NF.
 */
bool scp_access_token_ask(ogs_sbi_client_t *nrf_client, scp_assoc_t *assoc, scp_access_token_forward_f forward)
{
    ogs_sbi_request_t *request = NULL;
    const char *scope = NULL, *assertion = NULL;
    char *apiroot = NULL;
    bool rc = false;

    ogs_assert(nrf_client);
    ogs_assert(assoc);
    ogs_assert(assoc->request);
    ogs_assert(assoc->discovery_option->requester_nf_instance_id);
    ogs_assert(forward);

    /*
     * TS 29.500 V19.7.1 clause 6.10.11.2.1: “The SCP should use the access scope information received in the 3gpp-Sbi-Access-Scope header to
     * determine the access scope required for access authorization for an incoming service request.”
     */
    scope = ogs_sbi_header_find(assoc->request->http.headers, OGS_SBI_CUSTOM_ACCESS_SCOPE);
    if (!scope)
        scope = OpenAPI_service_name_ToString(assoc->service_name);
    request = ogs_sbi_access_token_build_request(assoc->discovery_option->requester_nf_instance_id, assoc->requester_nf_type,
            ogs_sbi_oauth2_config()->by_nf_instance ? assoc->producer_id : NULL, assoc->target_nf_type, scope);
    if (!request)
        return false;
    apiroot = ogs_sbi_client_apiroot(nrf_client);
    ogs_assert(apiroot);
    request->h.uri = ogs_msprintf("%s/%s", apiroot, OGS_SBI_ACCESS_TOKEN_PATH);
    ogs_assert(request->h.uri);
    ogs_free(apiroot);
    /* TS 33.501 V19.7.0 clause 13.4.1.3.2: the NRF authenticates the consumer with it */
    assertion = ogs_sbi_header_find(assoc->request->http.headers, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS);
    if (assertion)
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS, assertion);

    assoc->forward = forward;
    rc = ogs_sbi_client_send_request(nrf_client, token_cb, request, assoc);
    ogs_sbi_request_free(request);
    return rc;
}

static bool grants(const ogs_sbi_response_t *response, OpenAPI_service_name_e service);
static void send_denied(ogs_sbi_stream_t *stream, const ogs_sbi_response_t *response);

static int token_cb(int status, ogs_sbi_response_t *response, void *data)
{
    scp_assoc_t *assoc = data;
    ogs_sbi_stream_t *stream = NULL;
    char *token = NULL;
    int seconds = 0;
    bool sent = false;

    ogs_assert(assoc);
    stream = ogs_sbi_stream_find_by_id(assoc->stream_id);

    if (!stream) {
        ogs_error("STREAM has already been removed [%d]", assoc->stream_id);
    } else if (status != OGS_OK) {
        ogs_error("No response of the NRF to the access token request [%d]", status);
        ogs_expect(true == ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, "The NRF is not reachable", NULL, "NRF_NOT_REACHABLE"));
    } else if (response->status == OGS_SBI_HTTP_STATUS_OK && grants(response, assoc->service_name) &&
            (token = ogs_sbi_access_token_parse_response(response, &seconds))) {
        assoc->access_token = ogs_msprintf("Bearer %s", token);
        ogs_assert(assoc->access_token);
        ogs_free(token);
        sent = assoc->forward(assoc);
        if (!sent)
            ogs_expect(true == ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL, "The request cannot be sent", NULL, NULL));
    } else
        send_denied(stream, response);

    if (!sent)
        scp_assoc_remove(assoc);
    if (response)
        ogs_sbi_response_free(response);
    return OGS_OK;
}

/* TS 29.500 V19.7.1 clause 6.10.11.2.2A: the token can have less than what was asked for. The scope is only in the response if it is another one */
static bool grants(const ogs_sbi_response_t *response, OpenAPI_service_name_e service)
{
    cJSON *body = response->http.content ? cJSON_Parse(response->http.content) : NULL;
    const char *scope = ogs_sbi_json_get_string(body, "scope");
    bool rc = !scope || ogs_sbi_oauth2_has_scope(scope, OpenAPI_service_name_ToString(service));

    cJSON_Delete(body);
    return rc;
}

static void send_denied(ogs_sbi_stream_t *stream, const ogs_sbi_response_t *response)
{
    cJSON *body = response->http.content ? cJSON_Parse(response->http.content) : NULL, *problem = NULL;
    const char *cause = ogs_sbi_json_get_string(body, "cause");

    ogs_warn("The NRF gives no access token [%d]", response->status);

    if (response->status == OGS_SBI_HTTP_STATUS_FORBIDDEN && cause && !strcmp(cause, "MISSING_PARAMETER")) {
        const cJSON *params = ogs_sbi_json_get(body, "invalidParams");
        const char *param = cJSON_IsArray(params) ? ogs_sbi_json_get_string(params->child, "param") : NULL;

        scp_access_token_send_missing(stream, param ? param : "3gpp-Sbi-Discovery");
        cJSON_Delete(body);
        return;
    }

    problem = cJSON_CreateObject();
    ogs_assert(problem);
    cJSON_AddNumberToObject(problem, "status", OGS_SBI_HTTP_STATUS_FORBIDDEN);
    cJSON_AddStringToObject(problem, "title", "No access token");
    cJSON_AddStringToObject(problem, "cause", "ACCESS_TOKEN_DENIED");
    if (ogs_sbi_json_get_string(body, "error"))
        cJSON_AddItemToObject(problem, "accessTokenError", cJSON_Duplicate(body, 1));
    ogs_expect(true == ogs_sbi_server_send_json(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, OGS_SBI_CONTENT_PROBLEM_TYPE, NULL, problem));
    cJSON_Delete(problem);
    cJSON_Delete(body);
}
