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

#include <regex.h>

#define TOKEN_URI "/oauth2/token"
#define RETRIEVE_KEY_URI "/oauth2/retrieve-key"

static void handle_token(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request);
static void handle_retrieve_key(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request);

bool nrf_access_token_handles(const ogs_sbi_request_t *request)
{
    ogs_assert(request);

    return ogs_sbi_oauth2_config()->enabled && request->h.uri && !strncmp(request->h.uri, "/oauth2/", strlen("/oauth2/"));
}

static bool has_content_type(const ogs_sbi_request_t *request, const char *type)
{
    const char *value = ogs_sbi_header_find(request->http.headers, OGS_SBI_CONTENT_TYPE);
    size_t len = strlen(type);

    return value && !ogs_strncasecmp(value, type, len) && strchr("; \t", value[len]);
}

void nrf_access_token_handle_request(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request)
{
    bool is_token = false;

    ogs_assert(stream);
    ogs_assert(request);

    is_token = !strcmp(request->h.uri, TOKEN_URI);
    if (!is_token && strcmp(request->h.uri, RETRIEVE_KEY_URI)) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Not found", request->h.uri,
                "RESOURCE_URI_STRUCTURE_NOT_FOUND"));
        return;
    }
    if (strcmp(request->h.method, OGS_SBI_HTTP_METHOD_POST)) {
        ogs_assert(true == ogs_sbi_server_send_method_not_allowed(stream, NULL, OGS_SBI_HTTP_METHOD_POST));
        return;
    }
    if (!has_content_type(request, is_token ? OGS_SBI_CONTENT_FORM_TYPE : OGS_SBI_CONTENT_JSON_TYPE)) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE, NULL, "Unsupported media type",
                is_token ? OGS_SBI_CONTENT_FORM_TYPE : OGS_SBI_CONTENT_JSON_TYPE, NULL));
        return;
    }
    if (is_token)
        handle_token(stream, request);
    else
        handle_retrieve_key(stream, request);
}

/* === Access token request === */

/* Why there is no token: an AccessTokenErr or, if a parameter is needed, a ProblemDetails with it */
typedef struct refusal_s {
    const char *error;
    const char *description;
    const char *missing;
} refusal_t;

static cJSON *parse_form(const char *content, size_t len, refusal_t *refusal);
static cJSON *build_claims(const cJSON *form, refusal_t *refusal);
static bool is_from_consumer(const ogs_sbi_request_t *request, const cJSON *form, refusal_t *refusal);
static void send_refusal(ogs_sbi_stream_t *stream, const refusal_t *refusal);

static bool refuse(refusal_t *refusal, const char *error, const char *description)
{
    refusal->error = error;
    refusal->description = description;
    return false;
}

static void handle_token(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request)
{
    const ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();
    refusal_t refusal;
    cJSON *form = NULL, *claims = NULL, *header = NULL, *body = NULL;
    char *token = NULL;
    const char *scope = NULL;

    memset(&refusal, 0, sizeof(refusal));
    form = parse_form(request->http.content, request->http.content_length, &refusal);
    claims = form && is_from_consumer(request, form, &refusal) ? build_claims(form, &refusal) : NULL;
    if (!claims) {
        ogs_warn("[%s] No access token: %s (%s)", ogs_sbi_json_get_string(form, "nfInstanceId") ? ogs_sbi_json_get_string(form, "nfInstanceId") : "",
                refusal.missing ? refusal.missing : refusal.error, refusal.description);
        send_refusal(stream, &refusal);
        cJSON_Delete(form);
        return;
    }

    /* TS 33.210 clause 6.3.3: "kid", and "x5t#S256" if the key has a certificate */
    header = cJSON_CreateObject();
    ogs_assert(header);
    cJSON_AddStringToObject(header, "typ", "JWT");
    cJSON_AddStringToObject(header, "kid", config->private_key->kid);
    if (config->private_key->x5t_s256)
        cJSON_AddStringToObject(header, "x5t#S256", config->private_key->x5t_s256);
    token = ogs_sbi_jwt_sign(config->private_key, header, claims);
    cJSON_Delete(header);

    if (token) {
        ogs_sbi_message_t message;
        ogs_sbi_response_t *response = NULL;
        char *text = NULL;

        body = cJSON_CreateObject();
        ogs_assert(body);
        cJSON_AddStringToObject(body, "access_token", token);
        cJSON_AddStringToObject(body, "token_type", "Bearer");
        cJSON_AddNumberToObject(body, "expires_in", config->token_duration);
        scope = ogs_sbi_json_get_string(claims, "scope");
        if (strcmp(scope, ogs_sbi_json_get_string(form, "scope")))
            cJSON_AddStringToObject(body, "scope", scope);
        text = cJSON_PrintUnformatted(body);
        ogs_assert(text);

        memset(&message, 0, sizeof(message));
        response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_OK);
        ogs_assert(response);
        response->http.content = ogs_strdup(text);
        response->http.content_length = strlen(text);
        cJSON_free(text);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
        /* RFC 6749 section 5.1 */
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CACHE_CONTROL, "no-store");
        ogs_sbi_header_set(response->http.headers, OGS_SBI_PRAGMA, "no-cache");
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
        cJSON_Delete(body);
        ogs_free(token);
    } else
        ogs_assert(true == ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL, "The access token cannot be signed", NULL, NULL));

    cJSON_Delete(claims);
    cJSON_Delete(form);
}

/*
 * TS 29.510 V19.8.0 clause 5.4.2.2.1: “The NRF may verify that the input attributes (e.g. NF type) in the access token request match with the
 * corresponding ones in the public key certificate of the NF service consumer.”
 */
static bool is_from_consumer(const ogs_sbi_request_t *request, const cJSON *form, refusal_t *refusal)
{
    const char *id = ogs_sbi_json_get_string(form, "nfInstanceId");

    if (id && request->cca_subject && ogs_strcasecmp(request->cca_subject, id))
        return refuse(refusal, "invalid_client", "nfInstanceId is not the one of the client credentials assertion");
    if (id && !ogs_sbi_oauth2_is_from(request, id))
        return refuse(refusal, "invalid_client", "nfInstanceId is not the one of the certificate");
    return true;
}

/*
 * TS 29.510 V19.8.0 clause 5.4.2.2.1: “the NRF shall return "400 Bad Request" or "401 Unauthorized" status code, including in the response content
 * a JSON object that provides details about the specific error that occurred.”
 */
static void send_refusal(ogs_sbi_stream_t *stream, const refusal_t *refusal)
{
    cJSON *body = cJSON_CreateObject();

    ogs_assert(body);
    if (refusal->missing) {
        cJSON *params = NULL, *param = cJSON_CreateObject();

        ogs_assert(param);
        cJSON_AddNumberToObject(body, "status", OGS_SBI_HTTP_STATUS_FORBIDDEN);
        cJSON_AddStringToObject(body, "title", "Missing parameter");
        cJSON_AddStringToObject(body, "detail", refusal->description);
        cJSON_AddStringToObject(body, "cause", "MISSING_PARAMETER");
        params = cJSON_AddArrayToObject(body, "invalidParams");
        ogs_assert(params);
        cJSON_AddStringToObject(param, "param", refusal->missing);
        cJSON_AddItemToArray(params, param);
        ogs_assert(true == ogs_sbi_server_send_json(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, OGS_SBI_CONTENT_PROBLEM_TYPE, NULL, body));
    } else {
        cJSON_AddStringToObject(body, "error", refusal->error);
        cJSON_AddStringToObject(body, "error_description", refusal->description);
        ogs_assert(true == ogs_sbi_server_send_json(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, OGS_SBI_CONTENT_JSON_TYPE, NULL, body));
    }
    cJSON_Delete(body);
}

/* === The parameters of the request === */

/* Those that are an object or an array in JSON; "targetNsiList" is repeated instead, once for each of its elements */
static const char *const json_parameter[] = {
    "requesterPlmn", "requesterPlmnList", "requesterSnssaiList", "requesterSnpnList", "targetPlmn", "targetSnpn", "targetSnssaiList", NULL
};
#define REPEATED_PARAMETER "targetNsiList"

static char *form_decode(const char *text, size_t len)
{
    char *decoded = ogs_malloc(len + 1), *q = decoded;
    size_t i;

    ogs_assert(decoded);
    for (i = 0; i < len; i++) {
        if (text[i] == '+') {
            *q++ = ' ';
        } else if (text[i] == '%') {
            unsigned int c = 0;

            if (i + 2 >= len || !isxdigit((unsigned char)text[i + 1]) || !isxdigit((unsigned char)text[i + 2])) {
                ogs_free(decoded);
                return NULL;
            }
            sscanf(text + i + 1, "%2x", &c);
            i += 2;
            *q++ = c;
        } else
            *q++ = text[i];
        /* Whoever reads the value would not see what comes after a zero */
        if (!q[-1]) {
            ogs_free(decoded);
            return NULL;
        }
    }
    *q = 0;
    return decoded;
}

static bool add_parameter(cJSON *form, const char *name, const char *value)
{
    cJSON *item = NULL, *list = ogs_sbi_json_get(form, name);
    int i;

    if (!strcmp(name, REPEATED_PARAMETER)) {
        if (!list)
            list = cJSON_AddArrayToObject(form, name);
        ogs_assert(list);
        cJSON_AddItemToArray(list, cJSON_CreateString(value));
        return true;
    }
    /* RFC 6749 section 3.2: "Request and response parameters MUST NOT be included more than once." */
    if (list)
        return false;
    for (i = 0; json_parameter[i] && !item; i++) {
        if (!strcmp(name, json_parameter[i])) {
            item = cJSON_Parse(value);
            if (!item)
                return false;
        }
    }
    if (!item)
        item = cJSON_CreateString(value);
    ogs_assert(item);
    cJSON_AddItemToObject(form, name, item);
    return true;
}

static cJSON *parse_form(const char *content, size_t len, refusal_t *refusal)
{
    const char *end = content + len;
    cJSON *form = cJSON_CreateObject();
    bool ok = true;

    ogs_assert(form);
    while (ok && content && content < end) {
        const char *amp = memchr(content, '&', end - content), *next = amp ? amp : end, *equal = memchr(content, '=', next - content);

        if (next > content) {
            char *name = form_decode(content, (equal ? equal : next) - content);
            char *value = equal ? form_decode(equal + 1, next - equal - 1) : ogs_strdup("");

            ok = name && value && add_parameter(form, name, value);
            if (name)
                ogs_free(name);
            if (value)
                ogs_free(value);
        }
        content = next + 1;
    }
    if (!ok) {
        refuse(refusal, "invalid_request", "A parameter is malformed or repeated");
        cJSON_Delete(form);
        return NULL;
    }
    return form;
}

/* === Authorization === */

/* The NF service consumer, with what its NFProfile or the request say about it */
typedef struct consumer_s {
    ogs_sbi_nf_instance_t *nf_instance;
    const char *type;
    const cJSON *plmns;         /* Arrays */
    const cJSON *snpns;
    const cJSON *snssais;
    const char *fqdn;
} consumer_t;

static bool check_parameters(const cJSON *form, refusal_t *refusal);
static bool find_consumer(consumer_t *consumer, const cJSON *form, refusal_t *refusal);
static bool is_target(const ogs_sbi_nf_instance_t *nf_instance, const cJSON *form);
static cJSON *build_scope_audience(const consumer_t *consumer, const cJSON *form, const char *scope, bool *offered, bool *restricted,
        const char **missing);

static bool is_text(const cJSON *form, const char *name)
{
    const cJSON *item = ogs_sbi_json_get(form, name);

    return cJSON_IsString(item) && item->valuestring[0];
}

/* The items of a that are in b too, which is freed; b can be NULL */
static cJSON *intersect(const cJSON *a, cJSON *b)
{
    cJSON *result = cJSON_CreateArray();
    const cJSON *i, *j;

    ogs_assert(result);
    cJSON_ArrayForEach(i, a)
        cJSON_ArrayForEach(j, b)
            if (!strcmp(i->valuestring, j->valuestring)) {
                cJSON_AddItemToArray(result, cJSON_Duplicate(i, 1));
                break;
            }
    cJSON_Delete(b);
    return result;
}

static char *add_scope(char *granted, const char *scope)
{
    granted = granted ? ogs_mstrcatf(granted, " %s", scope) : ogs_strdup(scope);
    ogs_assert(granted);
    return granted;
}

/*
 * The claims of the access token (TS 29.510 V19.8.0 table 6.3.5.2.4-1). Of the scopes of the request, the ones that the consumer is authorized for are
 * granted; the token is for the NF type if every NF of that type lets the consumer in, and for the NF instances that do so otherwise.
 */
static cJSON *build_claims(const cJSON *form, refusal_t *refusal)
{
    static const char *const copied[][2] = {
        { "targetPlmn", "producerPlmnId" }, { "targetSnpn", "producerSnpnId" }, { "targetSnssaiList", "producerSnssaiList" },
        { "targetNsiList", "producerNsiList" }, { "targetNfSetId", "producerNfSetId" }, { "targetNfServiceSetId", "producerNfServiceSetId" },
    };
    consumer_t consumer;
    cJSON *claims = NULL, *audience = NULL;
    char *scopes = NULL, *scope = NULL, *next = NULL, *granted = NULL;
    const char *missing = NULL;
    bool offered = false, restricted = false;
    int64_t now = ogs_sbi_jwt_now();
    int i;

    if (!check_parameters(form, refusal) || !find_consumer(&consumer, form, refusal))
        return NULL;

    scopes = ogs_strdup(ogs_sbi_json_get_string(form, "scope"));
    ogs_assert(scopes);
    for (scope = strtok_r(scopes, " ", &next); scope; scope = strtok_r(NULL, " ", &next)) {
        bool partly = false;
        cJSON *producers = build_scope_audience(&consumer, form, scope, &offered, &partly, &missing);

        if (!producers)
            continue;
        if (audience) {
            /* One token: only the NFs that let the consumer use all its scopes */
            cJSON *both = intersect(audience, producers);

            if (!cJSON_GetArraySize(both)) {
                cJSON_Delete(both);
                continue;
            }
            partly = partly || cJSON_GetArraySize(both) != cJSON_GetArraySize(audience);
            cJSON_Delete(audience);
            audience = both;
        } else
            audience = producers;
        restricted = restricted || partly;
        granted = add_scope(granted, scope);
    }
    ogs_free(scopes);

    if (!granted) {
        if (missing) {
            refusal->missing = missing;
            refusal->description = "It is needed to authorize the NF service consumer";
        } else if (offered) {
            refuse(refusal, "unauthorized_client", "The NF service producers do not allow this NF service consumer");
        } else
            refuse(refusal, "invalid_scope", "There is no such NF service producer");
        return NULL;
    }

    claims = cJSON_CreateObject();
    ogs_assert(claims);
    cJSON_AddStringToObject(claims, "iss", ogs_sbi_self()->nf_instance->id);
    cJSON_AddStringToObject(claims, "sub", consumer.nf_instance->id);
    if (is_text(form, "targetNfInstanceId") || restricted) {
        cJSON_AddItemToObject(claims, "aud", audience);
    } else {
        cJSON_AddStringToObject(claims, "aud", ogs_sbi_json_get_string(form, "targetNfType"));
        cJSON_Delete(audience);
    }
    cJSON_AddStringToObject(claims, "scope", granted);
    ogs_free(granted);
    cJSON_AddNumberToObject(claims, "iat", now);
    cJSON_AddNumberToObject(claims, "exp", now + ogs_sbi_oauth2_config()->token_duration);
    if (ogs_sbi_json_get(form, "requesterPlmn"))
        cJSON_AddItemToObject(claims, "consumerPlmnId", cJSON_Duplicate(ogs_sbi_json_get(form, "requesterPlmn"), 1));
    for (i = 0; i < OGS_ARRAY_SIZE(copied); i++)
        if (ogs_sbi_json_get(form, copied[i][0]))
            cJSON_AddItemToObject(claims, copied[i][1], cJSON_Duplicate(ogs_sbi_json_get(form, copied[i][0]), 1));
    return claims;
}

/* The pattern of "scope" in TS 29.510 V19.8.0 table 6.3.5.2.2-1 */
static bool is_scope(const char *scope)
{
    const char *p;

    for (p = scope; *p; p++) {
        if (*p == ' ') {
            if (p == scope || p[-1] == ' ' || !p[1])
                return false;
        } else if (!isalnum((unsigned char)*p) && !strchr("_:-", *p))
            return false;
    }
    return p != scope;
}

static bool is_plmn(const cJSON *plmn)
{
    const char *mcc = ogs_sbi_json_get_string(plmn, "mcc"), *mnc = ogs_sbi_json_get_string(plmn, "mnc");

    return mcc && mnc && strlen(mcc) == 3 && strspn(mcc, "0123456789") == 3 && (strlen(mnc) == 2 || strlen(mnc) == 3) &&
        strspn(mnc, "0123456789") == strlen(mnc);
}

static bool is_snpn(const cJSON *snpn)
{
    return is_plmn(snpn) && ogs_sbi_json_get_string(snpn, "nid");
}

static bool is_snssai(const cJSON *snssai)
{
    const cJSON *sd = ogs_sbi_json_get(snssai, "sd");

    return ogs_sbi_json_is_integer(ogs_sbi_json_get(snssai, "sst"), 0, 255) &&
        (!sd || (cJSON_IsString(sd) && strlen(sd->valuestring) == 6 && strspn(sd->valuestring, "0123456789abcdefABCDEF") == 6));
}

static bool is_list_of(const cJSON *list, bool (*is_item)(const cJSON *item))
{
    const cJSON *item;

    if (!cJSON_IsArray(list) || !list->child)
        return false;
    cJSON_ArrayForEach(item, list)
        if (!is_item(item))
            return false;
    return true;
}

static bool check_parameters(const cJSON *form, refusal_t *refusal)
{
    static const struct {
        const char *name;
        bool (*is_item)(const cJSON *item);
        bool is_list;
    } parameter[] = {
        { "requesterPlmn", is_plmn, false }, { "requesterPlmnList", is_plmn, true }, { "requesterSnssaiList", is_snssai, true },
        { "requesterSnpnList", is_snpn, true }, { "targetPlmn", is_plmn, false }, { "targetSnpn", is_snpn, false },
        { "targetSnssaiList", is_snssai, true },
    };
    static const char *const nf_type[] = { "nfType", "targetNfType" };
    static const char *const nf_instance_id[] = { "nfInstanceId", "targetNfInstanceId" };
    const char *grant_type = ogs_sbi_json_get_string(form, "grant_type"), *scope = ogs_sbi_json_get_string(form, "scope");
    int i;

    if (!grant_type)
        return refuse(refusal, "invalid_request", "No grant_type");
    if (strcmp(grant_type, "client_credentials"))
        return refuse(refusal, "unsupported_grant_type", "grant_type is not client_credentials");
    if (!is_text(form, "nfInstanceId"))
        return refuse(refusal, "invalid_request", "No nfInstanceId");
    if (!scope)
        return refuse(refusal, "invalid_request", "No scope");
    if (!is_scope(scope))
        return refuse(refusal, "invalid_scope", "scope is malformed");
    if (!ogs_sbi_json_get(form, "targetNfInstanceId") && !ogs_sbi_json_get(form, "targetNfType"))
        return refuse(refusal, "invalid_request", "No targetNfInstanceId nor targetNfType");
    for (i = 0; i < OGS_ARRAY_SIZE(nf_instance_id); i++)
        if (ogs_sbi_json_get(form, nf_instance_id[i]) && !ogs_sbi_is_uuid(ogs_sbi_json_get_string(form, nf_instance_id[i])))
            return refuse(refusal, "invalid_request", "An NF Instance ID is not a UUID");
    for (i = 0; i < OGS_ARRAY_SIZE(nf_type); i++)
        if (ogs_sbi_json_get(form, nf_type[i]) && !OpenAPI_nf_type_FromString((char *)ogs_sbi_json_get_string(form, nf_type[i])))
            return refuse(refusal, "invalid_request", "An NF type is unknown");
    for (i = 0; i < OGS_ARRAY_SIZE(parameter); i++) {
        const cJSON *item = ogs_sbi_json_get(form, parameter[i].name);

        if (item && !(parameter[i].is_list ? is_list_of(item, parameter[i].is_item) : parameter[i].is_item(item)))
            return refuse(refusal, "invalid_request", parameter[i].name);
    }
    return true;
}

static ogs_sbi_nf_instance_t *find_nf_instance(const char *id)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance)
        if (nf_instance->id && nf_instance->profile && !ogs_strcasecmp(nf_instance->id, id))
            return nf_instance;
    return NULL;
}

static bool same_plmn(const cJSON *a, const cJSON *b)
{
    const char *nid_a = ogs_sbi_json_get_string(a, "nid"), *nid_b = ogs_sbi_json_get_string(b, "nid");

    return is_plmn(a) && is_plmn(b) && !strcmp(ogs_sbi_json_get_string(a, "mcc"), ogs_sbi_json_get_string(b, "mcc")) &&
        !strcmp(ogs_sbi_json_get_string(a, "mnc"), ogs_sbi_json_get_string(b, "mnc")) &&
        (nid_a && nid_b ? !ogs_strcasecmp(nid_a, nid_b) : !nid_a && !nid_b);
}

static uint32_t sd_of(const cJSON *snssai)
{
    const char *sd = ogs_sbi_json_get_string(snssai, "sd");

    return sd ? strtoul(sd, NULL, 16) : OGS_S_NSSAI_NO_SD_VALUE;
}

/* The first one can be the ExtSnssai of an NFProfile, with ranges of SD or a wildcard */
static bool same_snssai(const cJSON *ext, const cJSON *snssai)
{
    const cJSON *sst_a = ogs_sbi_json_get(ext, "sst"), *sst_b = ogs_sbi_json_get(snssai, "sst"), *range;
    uint32_t sd = sd_of(snssai);

    if (!ogs_sbi_json_is_integer(sst_a, 0, 255) || !ogs_sbi_json_is_equal(sst_a, sst_b))
        return false;
    if (cJSON_IsTrue(ogs_sbi_json_get(ext, "wildcardSd")))
        return true;
    cJSON_ArrayForEach(range, ogs_sbi_json_get(ext, "sdRanges")) {
        const char *start = ogs_sbi_json_get_string(range, "start"), *end = ogs_sbi_json_get_string(range, "end");

        if (sd != OGS_S_NSSAI_NO_SD_VALUE && start && end && sd >= strtoul(start, NULL, 16) && sd <= strtoul(end, NULL, 16))
            return true;
    }
    return !ogs_sbi_json_get(ext, "sdRanges") && sd_of(ext) == sd;
}

static bool lists_match(const cJSON *a, const cJSON *b, bool (*same)(const cJSON *a, const cJSON *b))
{
    const cJSON *i, *j;

    cJSON_ArrayForEach(i, a)
        cJSON_ArrayForEach(j, b)
            if (same(i, j))
                return true;
    return false;
}

static bool contains(const cJSON *list, const cJSON *item, bool (*same)(const cJSON *a, const cJSON *b))
{
    const cJSON *i;

    cJSON_ArrayForEach(i, list)
        if (same(i, item))
            return true;
    return false;
}

/*
 * What the request says of the consumer has to be what the consumer registered.
 *
 * [Implementation-defined] Jaime (UPV): TS 33.501 V19.7.0 clause 13.4.1.1.2 lets the NRF compare it with the certificate or with the NFProfile. The
 * NFProfile is always there, so a consumer that is not registered has no token, and what does not match is an "invalid_client".
 */
static bool find_consumer(consumer_t *consumer, const cJSON *form, refusal_t *refusal)
{
    const cJSON *profile, *param, *item;
    const char *type = ogs_sbi_json_get_string(form, "nfType"), *fqdn = ogs_sbi_json_get_string(form, "requesterFqdn");

    memset(consumer, 0, sizeof(*consumer));
    consumer->nf_instance = find_nf_instance(ogs_sbi_json_get_string(form, "nfInstanceId"));
    if (!consumer->nf_instance)
        return refuse(refusal, "invalid_client", "The NF service consumer is not registered");
    profile = consumer->nf_instance->profile;
    consumer->type = OpenAPI_nf_type_ToString(consumer->nf_instance->nf_type);
    consumer->plmns = ogs_sbi_json_get(profile, "plmnList");
    consumer->snpns = ogs_sbi_json_get(profile, "snpnList");
    consumer->snssais = ogs_sbi_json_get(profile, "sNssais");
    consumer->fqdn = ogs_sbi_json_get_string(profile, "fqdn");

    if (type && strcmp(type, consumer->type))
        return refuse(refusal, "invalid_client", "nfType is not the one of the NFProfile");
    if (fqdn && consumer->fqdn && ogs_strcasecmp(fqdn, consumer->fqdn))
        return refuse(refusal, "invalid_client", "requesterFqdn is not the one of the NFProfile");
    if (!consumer->fqdn)
        consumer->fqdn = fqdn;

    param = ogs_sbi_json_get(form, "requesterPlmn");
    if (param && consumer->plmns && !contains(consumer->plmns, param, same_plmn))
        return refuse(refusal, "invalid_client", "requesterPlmn is not of the NFProfile");
    param = ogs_sbi_json_get(form, "requesterPlmnList");
    cJSON_ArrayForEach(item, param)
        if (consumer->plmns && !contains(consumer->plmns, item, same_plmn))
            return refuse(refusal, "invalid_client", "requesterPlmnList is not of the NFProfile");
    param = ogs_sbi_json_get(form, "requesterSnpnList");
    cJSON_ArrayForEach(item, param)
        if (!contains(consumer->snpns, item, same_plmn))
            return refuse(refusal, "invalid_client", "requesterSnpnList is not of the NFProfile");
    if (param)
        consumer->snpns = param;
    param = ogs_sbi_json_get(form, "requesterSnssaiList");
    cJSON_ArrayForEach(item, param)
        if (consumer->snssais && !contains(consumer->snssais, item, same_snssai))
            return refuse(refusal, "invalid_client", "requesterSnssaiList is not of the NFProfile");
    if (param)
        consumer->snssais = param;
    return true;
}

static bool is_allowed(const consumer_t *consumer, const ogs_sbi_nf_instance_t *producer, const cJSON *service, const char **missing);
static bool is_operation_allowed(const consumer_t *consumer, const cJSON *service, const char *scope);

/* The producers have the attributes of the services in one of these two */
static bool next_service(const cJSON *profile, const cJSON **service)
{
    const cJSON *list = NULL;

    if (*service) {
        *service = (*service)->next;
        return *service != NULL;
    }
    list = ogs_sbi_json_get(profile, "nfServiceList");
    if (!list)
        list = ogs_sbi_json_get(profile, "nfServices");
    *service = list ? list->child : NULL;
    return *service != NULL;
}

/*
 * The NF Instance IDs of the producers that let the consumer use the scope, NULL if there are none. offered is set if there is some that has it,
 * restricted if there is some that does not let the consumer, and missing if it cannot be known.
 */
static cJSON *build_scope_audience(const consumer_t *consumer, const cJSON *form, const char *scope, bool *offered, bool *restricted,
        const char **missing)
{
    /* TS 29.501 V19.5.0 clause 4.10: the scopes of the resources and operations begin with the name of the service */
    size_t len = strcspn(scope, ":");
    cJSON *audience = cJSON_CreateArray();
    ogs_sbi_nf_instance_t *producer = NULL;

    ogs_assert(audience);
    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, producer) {
        const cJSON *service = NULL;
        bool has = false, allowed = false;

        if (!is_target(producer, form))
            continue;
        while (next_service(producer->profile, &service)) {
            const char *name = ogs_sbi_json_get_string(service, "serviceName");
            const char *set = ogs_sbi_json_get_string(form, "targetNfServiceSetId");

            if (!name || strlen(name) != len || memcmp(name, scope, len))
                continue;
            if (set) {
                const cJSON *item;
                bool found = false;

                cJSON_ArrayForEach(item, ogs_sbi_json_get(service, "nfServiceSetIdList"))
                    found = found || (cJSON_IsString(item) && !strcmp(item->valuestring, set));
                if (!found)
                    continue;
            }
            has = true;
            if (is_allowed(consumer, producer, service, missing) && (!scope[len] || is_operation_allowed(consumer, service, scope)))
                allowed = true;
        }
        *offered = *offered || has;
        if (allowed)
            cJSON_AddItemToArray(audience, cJSON_CreateString(producer->id));
        else if (has)
            *restricted = true;
    }
    if (!cJSON_GetArraySize(audience)) {
        cJSON_Delete(audience);
        return NULL;
    }
    return audience;
}

static bool is_target(const ogs_sbi_nf_instance_t *nf_instance, const cJSON *form)
{
    const char *id = ogs_sbi_json_get_string(form, "targetNfInstanceId"), *type = ogs_sbi_json_get_string(form, "targetNfType");
    const char *set = ogs_sbi_json_get_string(form, "targetNfSetId");
    const cJSON *plmn = ogs_sbi_json_get(form, "targetPlmn"), *snpn = ogs_sbi_json_get(form, "targetSnpn");
    const cJSON *snssais = ogs_sbi_json_get(form, "targetSnssaiList"), *nsis = ogs_sbi_json_get(form, REPEATED_PARAMETER);
    const cJSON *profile = nf_instance->profile, *list, *item;
    bool found = false;

    if (!profile || !nf_instance->id)
        return false;
    if (id && ogs_strcasecmp(nf_instance->id, id))
        return false;
    if (type && strcmp(OpenAPI_nf_type_ToString(nf_instance->nf_type), type))
        return false;
    /* Without a list, the NF serves the PLMNs of the NRF, any slice, and no NSI in particular */
    list = ogs_sbi_json_get(profile, "plmnList");
    if (plmn && list) {
        found = contains(list, plmn, same_plmn);
    } else if (plmn) {
        ogs_plmn_id_t plmn_id;
        int i;

        ogs_plmn_id_build(&plmn_id, atoi(ogs_sbi_json_get_string(plmn, "mcc")), atoi(ogs_sbi_json_get_string(plmn, "mnc")),
                strlen(ogs_sbi_json_get_string(plmn, "mnc")));
        for (i = 0; i < ogs_local_conf()->num_of_serving_plmn_id; i++)
            found = found || !memcmp(&plmn_id, &ogs_local_conf()->serving_plmn_id[i], sizeof(plmn_id));
    }
    if (plmn && !found)
        return false;
    if (snpn && !contains(ogs_sbi_json_get(profile, "snpnList"), snpn, same_plmn))
        return false;
    list = ogs_sbi_json_get(profile, "sNssais");
    if (snssais && list && !lists_match(list, snssais, same_snssai))
        return false;
    if (nsis) {
        const cJSON *nsi;

        found = false;
        cJSON_ArrayForEach(item, ogs_sbi_json_get(profile, "nsiList"))
            cJSON_ArrayForEach(nsi, nsis)
                found = found || (cJSON_IsString(item) && !strcmp(item->valuestring, nsi->valuestring));
        if (!found)
            return false;
    }
    if (set) {
        found = false;
        cJSON_ArrayForEach(item, ogs_sbi_json_get(profile, "nfSetIdList"))
            found = found || (cJSON_IsString(item) && !strcmp(item->valuestring, set));
        if (!found)
            return false;
    }
    return true;
}

/*
 * TS 29.510 V19.8.0 table 6.1.6.2.2-1: “If this attribute is present in the NFService and in the NF profile, the attribute from the
 * NFService shall prevail.”
 */
static const cJSON *get_allowed(const ogs_sbi_nf_instance_t *producer, const cJSON *service, const char *name)
{
    const cJSON *list = ogs_sbi_json_get(service, name);

    return list ? list : ogs_sbi_json_get(producer->profile, name);
}

/*
 * [Implementation-defined] Jaime (UPV): the patterns are of the NFs, and some of a few octets, like nested repetitions, take all the memory when
 * they are compiled. The ones that repeat more than this, or with back references, match nothing.
 */
#define MAX_REPETITIONS 4096

static bool is_cheap(const char *pattern)
{
    unsigned long repetitions = 1;
    const char *p;

    if (strlen(pattern) > 256)
        return false;
    for (p = pattern; *p; p++) {
        if (*p == '\\') {
            if (!*++p || isdigit((unsigned char)*p))
                return false;
            continue;
        }
        if (*p == '{') {
            unsigned long most = 0;

            for (; *p && *p != '}'; p++)
                if (isdigit((unsigned char)p[1]) && !isdigit((unsigned char)*p))
                    most = ogs_max(most, strtoul(p + 1, NULL, 10));
            repetitions *= ogs_max(most, 1);
            if (most > MAX_REPETITIONS || repetitions > MAX_REPETITIONS || !*p)
                return false;
        }
    }
    return true;
}

static bool domain_matches(const cJSON *patterns, const char *fqdn)
{
    const cJSON *pattern;

    cJSON_ArrayForEach(pattern, patterns) {
        regex_t regex;
        bool matches;

        if (!cJSON_IsString(pattern) || !is_cheap(pattern->valuestring) || regcomp(&regex, pattern->valuestring, REG_EXTENDED | REG_NOSUB))
            continue;
        matches = !regexec(&regex, fqdn, 0, NULL, 0);
        regfree(&regex);
        if (matches)
            return true;
    }
    return false;
}

/*
 * [Not implemented] Jaime (UPV): "allowedRuleSet" and "allowedScopesRuleSet", which are of the optional feature Allowed-ruleset of TS 29.510
 * clause 6.1.9 that this NRF does not indicate.
 */
static bool is_allowed(const consumer_t *consumer, const ogs_sbi_nf_instance_t *producer, const cJSON *service, const char **missing)
{
    const cJSON *types = get_allowed(producer, service, "allowedNfTypes"), *plmns = get_allowed(producer, service, "allowedPlmns");
    const cJSON *snpns = get_allowed(producer, service, "allowedSnpns"), *domains = get_allowed(producer, service, "allowedNfDomains");
    const cJSON *nssais = get_allowed(producer, service, "allowedNssais"), *item;
    bool found = false;

    if (types) {
        cJSON_ArrayForEach(item, types)
            found = found || (cJSON_IsString(item) && !strcmp(item->valuestring, consumer->type));
        if (!found)
            return false;
    }
    if (consumer->snpns) {
        /* "no SNPN, other than the SNPN(s) registered in the snpnList attribute of the NF Profile" */
        if (!lists_match(ogs_sbi_json_get(producer->profile, "snpnList"), consumer->snpns, same_plmn) && !lists_match(snpns, consumer->snpns, same_plmn))
            return false;
    } else if (plmns && consumer->plmns) {
        /* "the PLMN ID(s) registered in the NF Profile shall be considered to be allowed to access the service instance" */
        if (!lists_match(plmns, consumer->plmns, same_plmn) &&
                !lists_match(ogs_sbi_json_get(producer->profile, "plmnList"), consumer->plmns, same_plmn))
            return false;
    }
    if (domains) {
        if (!consumer->fqdn) {
            *missing = "requesterFqdn";
            return false;
        }
        if (!domain_matches(domains, consumer->fqdn))
            return false;
    }
    if (nssais) {
        /*
         * TS 29.510 V19.8.0 clause 5.4.2.2.1: “If based on operator policy the required information used to authorize the access token request, e.g.
         * requesterSnssaiList, is not included, the NRF may return "403 Forbidden" status code with the ProblemDetails IE indicating that the
         * missing information shall be provided.”
         */
        if (!consumer->snssais) {
            *missing = "requesterSnssaiList";
            return false;
        }
        if (!lists_match(nssais, consumer->snssais, same_snssai))
            return false;
    }
    return true;
}

static bool lists_scope(const cJSON *map, const char *key, const char *scope)
{
    const cJSON *entry, *item;

    cJSON_ArrayForEach(entry, map)
        if (!ogs_strcasecmp(entry->string, key))
            cJSON_ArrayForEach(item, entry)
                if (cJSON_IsString(item) && !strcmp(item->valuestring, scope))
                    return true;
    return false;
}

static bool has_key(const cJSON *map, const char *key)
{
    const cJSON *entry;

    cJSON_ArrayForEach(entry, map)
        if (!ogs_strcasecmp(entry->string, key))
            return true;
    return false;
}

/* A scope of a resource or an operation is only granted if the producer has it for the consumer (TS 29.510 V19.8.0 table 6.1.6.2.3-1) */
static bool is_operation_allowed(const consumer_t *consumer, const cJSON *service, const char *scope)
{
    const cJSON *per_type = ogs_sbi_json_get(service, "allowedOperationsPerNfType");
    const cJSON *per_instance = ogs_sbi_json_get(service, "allowedOperationsPerNfInstance");
    const char *id = consumer->nf_instance->id;

    if (cJSON_IsTrue(ogs_sbi_json_get(service, "allowedOperationsPerNfInstanceOverrides")) && has_key(per_instance, id))
        return lists_scope(per_instance, id, scope);
    return lists_scope(per_type, consumer->type, scope) || lists_scope(per_instance, id, scope);
}

/* === Key retrieval === */

/*
 * TS 29.510 V19.8.0 clause 5.4.2.3: the key with which the NF service producers validate the access tokens.
 */
static void handle_retrieve_key(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request)
{
    ogs_sbi_jwt_key_t *key = ogs_sbi_oauth2_config()->private_key;
    cJSON *body = request->http.content ? cJSON_Parse(request->http.content) : NULL, *response = NULL;
    const char *issuer = ogs_sbi_json_get_string(body, "issuer");
    const cJSON *header = ogs_sbi_json_get(body, "headerParameters");
    const char *kid = ogs_sbi_json_get_string(header, "kid"), *x5t = ogs_sbi_json_get_string(header, "x5t#S256");
    char *raw = NULL;

    if (!issuer || !cJSON_IsObject(header)) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL, "No issuer or headerParameters", NULL,
                body ? "MANDATORY_IE_MISSING" : "INVALID_MSG_FORMAT"));
    } else if (ogs_strcasecmp(issuer, ogs_sbi_self()->nf_instance->id)) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Unknown issuer", NULL, "UNKNOWN_ISSUER"));
    } else if ((!kid && !x5t) || (kid && strcmp(kid, key->kid)) || (x5t && (!key->x5t_s256 || strcmp(x5t, key->x5t_s256)))) {
        ogs_assert(true == ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL, "The key cannot be identified", NULL, "KEY_IDENTIFICATION_FAIL"));
    } else {
        response = cJSON_CreateObject();
        ogs_assert(response);
        raw = ogs_sbi_jwt_key_public_to_base64(key);
        cJSON_AddStringToObject(response, "rawPubKey", raw);
        ogs_free(raw);
        ogs_assert(true == ogs_sbi_server_send_json(stream, OGS_SBI_HTTP_STATUS_OK, OGS_SBI_CONTENT_JSON_TYPE, NULL, response));
        cJSON_Delete(response);
    }
    cJSON_Delete(body);
}

/* === NFProfile === */

void nrf_access_token_set_profile(ogs_sbi_nf_instance_t *nf_instance, cJSON *profile)
{
    ogs_assert(nf_instance);
    ogs_assert(profile);

    cJSON_Delete(nf_instance->profile);
    nf_instance->profile = profile;
}
