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

#include "af-token.h"

#define MAX_NUM_OF_KEY 8

static struct {
    bool enabled;
    const char *issuer[MAX_NUM_OF_KEY];
    int num_of_issuer;
    ogs_sbi_jwt_key_t *key[MAX_NUM_OF_KEY];
    int num_of_key;
    const char *audience;
} config;

/* === Configuration ======================================================== */

int nef_af_token_parse_config(ogs_yaml_iter_t *parent)
{
    const char *file[MAX_NUM_OF_KEY];
    ogs_yaml_iter_t iter;
    int num_of_file = 0, i;

    ogs_assert(parent);
    nef_af_token_final();

    ogs_yaml_iter_recurse(parent, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter);

        ogs_assert(key);
        if (!strcmp(key, "issuer")) {
            config.num_of_issuer = ogs_sbi_oauth2_yaml_strings(
                    &iter, config.issuer, MAX_NUM_OF_KEY);
        } else if (!strcmp(key, "key")) {
            num_of_file = ogs_sbi_oauth2_yaml_strings(
                    &iter, file, MAX_NUM_OF_KEY);
        } else if (!strcmp(key, "audience")) {
            config.audience = ogs_yaml_iter_value(&iter);
        } else {
            ogs_error("unknown key `%s` in nef.northbound.oauth2", key);
            return OGS_ERROR;
        }
    }
    if (config.num_of_issuer < 1 || num_of_file < 1 ||
        !config.audience || !*config.audience) {
        ogs_error("nef.northbound.oauth2 needs the `issuer` and the public `key` of the authorization server, up to %d of each, "
                "and the `audience` of the tokens for the NEF", MAX_NUM_OF_KEY);
        return OGS_ERROR;
    }
    for (i = 0; i < num_of_file; i++) {
        config.key[i] = ogs_sbi_jwt_key_load_public(file[i]);
        if (!config.key[i]) {
            ogs_error("nef.northbound.oauth2.key [%s] cannot be read as a public key", file[i]);
            return OGS_ERROR;
        }
        config.num_of_key++;
    }
    config.enabled = true;

    return OGS_OK;
}

void nef_af_token_final(void)
{
    int i;

    for (i = 0; i < config.num_of_key; i++)
        ogs_sbi_jwt_key_free(config.key[i]);
    memset(&config, 0, sizeof(config));
}

/* === Validation =========================================================== */

static const char *client_of(const ogs_sbi_jwt_t *jwt, const char **reason);
static bool is_signed(const ogs_sbi_jwt_t *jwt);
static bool is_issuer(const char *iss);
static bool is_audience(const cJSON *aud);
static void challenge(nef_txn_t *txn, const nef_api_t *api,
        ogs_sbi_server_t *server, const char *error, const char *reason);

bool nef_af_token_authorize(nef_txn_t *txn, const ogs_sbi_request_t *request,
        const nef_api_t *api, ogs_sbi_server_t *server)
{
    const char *authorization = NULL, *token = NULL, *client = NULL;
    const char *reason = "The credentials are not an access token";
    ogs_sbi_jwt_t jwt;

    ogs_assert(txn);
    ogs_assert(request);
    ogs_assert(api);
    ogs_assert(server);

    /* the NFs have the tokens of the NRF, in the SBI server; and the MBSF gets files without them */
    if (!config.enabled || !api->service_name || !server->interface)
        return true;

    authorization = ogs_sbi_header_find(
            request->http.headers, OGS_SBI_AUTHORIZATION);
    if (!authorization) {
        /* no error code, as there are no credentials */
        challenge(txn, api, server, NULL, "No access token");
        return false;
    }

    token = ogs_sbi_oauth2_bearer(authorization);
    if (token && ogs_sbi_jwt_parse(&jwt, token) == OGS_OK) {
        client = client_of(&jwt, &reason);
        if (client)
            txn->client_id = ogs_strdup(client);
        ogs_sbi_jwt_clear(&jwt);
    }
    if (!txn->client_id) {
        challenge(txn, api, server, "invalid_token", reason);
        return false;
    }
    return true;
}

/* The AF, NULL if the token is not valid. Nothing of it is used before its signature. */
static const char *client_of(const ogs_sbi_jwt_t *jwt, const char **reason)
{
    const cJSON *claims = jwt->claims;
    const char *client = nef_json_string(claims, "client_id");
    int64_t exp = 0, nbf = 0;

    if (!client)
        client = nef_json_string(claims, "sub");

    if (!is_signed(jwt))
        *reason = "The signature is not of the authorization server";
    else if (!is_issuer(nef_json_string(claims, "iss")))
        *reason = "Another server issued the access token";
    else if (!is_audience(cJSON_GetObjectItemCaseSensitive(claims, "aud")))
        *reason = "The access token is not for the NEF";
    else if (!ogs_sbi_jwt_get_date(claims, "exp", &exp) ||
            exp <= ogs_sbi_jwt_now())
        *reason = "The access token has expired";
    else if (cJSON_GetObjectItemCaseSensitive(claims, "nbf") &&
            (!ogs_sbi_jwt_get_date(claims, "nbf", &nbf) ||
             nbf > ogs_sbi_jwt_now()))
        *reason = "The access token is not valid yet";
    else if (!client || !*client)
        *reason = "The access token does not tell the AF";
    else
        return client;

    return NULL;
}

static bool is_signed(const ogs_sbi_jwt_t *jwt)
{
    int i;

    for (i = 0; i < config.num_of_key; i++)
        if (ogs_sbi_jwt_verify(jwt, config.key[i]))
            return true;
    return false;
}

static bool is_issuer(const char *iss)
{
    int i;

    for (i = 0; iss && i < config.num_of_issuer; i++)
        if (!strcmp(iss, config.issuer[i]))
            return true;
    return false;
}

/* RFC 7519 section 4.1.3: one, or a list */
static bool is_audience(const cJSON *aud)
{
    const cJSON *item = NULL;

    if (cJSON_IsString(aud))
        return !strcmp(aud->valuestring, config.audience);
    cJSON_ArrayForEach(item, aud)
        if (cJSON_IsString(item) &&
            !strcmp(item->valuestring, config.audience))
            return true;
    return false;
}

/* The WWW-Authenticate of a bearer token */
static void challenge(nef_txn_t *txn, const nef_api_t *api,
        ogs_sbi_server_t *server, const char *error, const char *reason)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(txn->stream_id);
    ogs_sbi_message_t message;
    OpenAPI_problem_details_t problem;
    ogs_sbi_response_t *response = NULL;
    char *uri = ogs_sbi_server_uri(server, NULL), *value = NULL;

    ogs_assert(uri);
    ogs_warn("%s: %s", api->name, reason);

    memset(&problem, 0, sizeof(problem));
    problem.is_status = true;
    problem.status = OGS_SBI_HTTP_STATUS_UNAUTHORIZED;
    problem.detail = (char *)reason;
    memset(&message, 0, sizeof(message));
    message.http.content_type = (char *)OGS_SBI_CONTENT_PROBLEM_TYPE;
    message.ProblemDetails = &problem;
    response = ogs_sbi_build_response(
            &message, OGS_SBI_HTTP_STATUS_UNAUTHORIZED);
    ogs_assert(response);

    value = ogs_msprintf("Bearer realm=\"%s/%s/%s\"%s%s%s",
            uri, api->name, OGS_SBI_API_V1,
            error ? ", error=\"" : "", error ? error : "", error ? "\"" : "");
    ogs_assert(value);
    ogs_sbi_header_set(
            response->http.headers, OGS_SBI_WWW_AUTHENTICATE, value);
    ogs_free(value);
    ogs_free(uri);

    if (stream)
        ogs_expect(true == ogs_sbi_server_send_response(stream, response));
    else
        ogs_sbi_response_free(response);
    nef_txn_remove(txn);
}
