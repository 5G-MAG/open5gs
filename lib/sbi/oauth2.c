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

#define DEFAULT_TOKEN_DURATION 1800
#define MAX_TOKEN_DURATION 604800

static ogs_sbi_oauth2_config_t config;

ogs_sbi_oauth2_config_t *ogs_sbi_oauth2_config(void)
{
    return &config;
}

void ogs_sbi_oauth2_init(void)
{
    memset(&config, 0, sizeof(config));
}

void ogs_sbi_oauth2_final(void)
{
    int i;

    for (i = 0; i < config.num_of_issuer; i++)
        ogs_free(config.issuer[i]);
    for (i = 0; i < config.num_of_nrf_key; i++)
        ogs_sbi_jwt_key_free(config.nrf_key[i]);
    ogs_sbi_jwt_key_free(config.private_key);
    memset(&config, 0, sizeof(config));
}

/* === Configuration === */

static int check_config(const char *private_key, const char *cert, const char **nrf_key, int num_of_nrf_key);

int ogs_sbi_oauth2_parse_config(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t iter;
    const char *issuer[OGS_SBI_OAUTH2_MAX_NUM_OF_KEY], *nrf_key[OGS_SBI_OAUTH2_MAX_NUM_OF_KEY];
    const char *private_key = NULL, *cert = NULL;
    int i, num_of_issuer = 0, num_of_nrf_key = 0;

    ogs_assert(parent);

    config.enabled = true;
    config.required = true;
    config.token_duration = DEFAULT_TOKEN_DURATION;

    ogs_yaml_iter_recurse(parent, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter);

        ogs_assert(key);
        if (!strcmp(key, "enabled")) {
            config.enabled = ogs_yaml_iter_bool(&iter);
        } else if (!strcmp(key, "required")) {
            config.required = ogs_yaml_iter_bool(&iter);
        } else if (!strcmp(key, "resource_scopes")) {
            config.resource_scopes = ogs_yaml_iter_bool(&iter);
        } else if (!strcmp(key, "issuer")) {
            num_of_issuer = ogs_sbi_oauth2_yaml_strings(&iter, issuer, OGS_SBI_OAUTH2_MAX_NUM_OF_KEY);
        } else if (!strcmp(key, "nrf_key")) {
            num_of_nrf_key = ogs_sbi_oauth2_yaml_strings(&iter, nrf_key, OGS_SBI_OAUTH2_MAX_NUM_OF_KEY);
        } else if (!strcmp(key, "audience")) {
            const char *v = ogs_yaml_iter_value(&iter);

            if (v && !strcmp(v, "nf_instance")) {
                config.by_nf_instance = true;
            } else if (!v || strcmp(v, "nf_type")) {
                ogs_error("sbi.oauth2.audience is not `nf_type` or `nf_instance`: `%s`", v ? v : "");
                return OGS_ERROR;
            }
        } else if (!strcmp(key, "private_key")) {
            private_key = ogs_yaml_iter_value(&iter);
        } else if (!strcmp(key, "cert")) {
            cert = ogs_yaml_iter_value(&iter);
        } else if (!strcmp(key, "token_duration")) {
            const char *v = ogs_yaml_iter_value(&iter);

            config.token_duration = v ? atoi(v) : 0;
        } else {
            ogs_error("unknown key `%s` in sbi.oauth2", key);
            return OGS_ERROR;
        }
    }

    if (!config.enabled)
        return OGS_OK;
    if (num_of_issuer < 0 || num_of_nrf_key < 0) {
        ogs_error("sbi.oauth2.issuer and sbi.oauth2.nrf_key have up to %d values", OGS_SBI_OAUTH2_MAX_NUM_OF_KEY);
        return OGS_ERROR;
    }
    for (i = 0; i < num_of_issuer; i++) {
        if (!ogs_sbi_is_uuid(issuer[i])) {
            ogs_error("sbi.oauth2.issuer is not the NF Instance ID of an NRF: `%s`", issuer[i]);
            return OGS_ERROR;
        }
        config.issuer[config.num_of_issuer++] = ogs_strdup(issuer[i]);
    }
    return check_config(private_key, cert, nrf_key, num_of_nrf_key);
}

int ogs_sbi_oauth2_validate(void)
{
    const char *file = ogs_sbi_self()->tls.client.cert;
    ogs_sbi_server_t *server = NULL;

    if (!config.enabled)
        return OGS_OK;

    /* The other NFs compare the NF Instance ID of the token with the one of the certificate */
    if (file) {
        X509 *cert = ogs_sbi_x509_load(file, NULL);
        int rv;

        if (!cert) {
            ogs_error("[%s] cannot be read as a certificate", file);
            return OGS_ERROR;
        }
        rv = ogs_sbi_identity_from_cert(cert, file);
        X509_free(cert);
        if (rv != OGS_OK)
            return rv;
    }
    if (config.private_key && ogs_strcasecmp(ogs_sbi_self()->nf_instance->id, config.issuer[0])) {
        ogs_error("sbi.oauth2.issuer is not the NF Instance ID of the certificates of the NRF, [%s]", ogs_sbi_self()->nf_instance->id);
        return OGS_ERROR;
    }

    /* TS 33.501 V19.7.0 clause 13.3.2.1 */
    ogs_list_for_each(&ogs_sbi_self()->server_list, server)
        if (server->scheme != OpenAPI_uri_scheme_https)
            break;
    if (server)
        ogs_warn("The access tokens are sent without TLS: whoever reads one can use it");
    return OGS_OK;
}

int ogs_sbi_oauth2_yaml_strings(ogs_yaml_iter_t *parent, const char **value, int max)
{
    ogs_yaml_iter_t iter;
    int n = 0;

    ogs_assert(parent);
    ogs_assert(value);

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

/* What each NF needs is there, and it can be used, so that a mistake is seen when the NF starts and not in its first request */
static int check_config(const char *private_key, const char *cert, const char **nrf_key, int num_of_nrf_key)
{
    OpenAPI_nf_type_e nf_type = NF_INSTANCE_TYPE(ogs_sbi_self()->nf_instance);
    int i;

    /* The SCP and the SEPP offer no service that needs a token */
    if (nf_type == OpenAPI_nf_type_SCP || nf_type == OpenAPI_nf_type_SEPP)
        return OGS_OK;

    if (nf_type == OpenAPI_nf_type_NRF) {
        ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_self()->nf_instance;

        if (config.num_of_issuer != 1 || !private_key) {
            ogs_error("The NRF needs sbi.oauth2.issuer, with its NF Instance ID, and sbi.oauth2.private_key");
            return OGS_ERROR;
        }
        if (config.token_duration < 1 || config.token_duration > MAX_TOKEN_DURATION) {
            ogs_error("sbi.oauth2.token_duration is not from 1 to %d seconds", MAX_TOKEN_DURATION);
            return OGS_ERROR;
        }
        config.private_key = ogs_sbi_jwt_key_load_private(private_key, cert);
        if (!config.private_key)
            return OGS_ERROR;
        if (config.private_key->nf_instance_id && ogs_strcasecmp(config.private_key->nf_instance_id, config.issuer[0])) {
            ogs_error("The certificate of sbi.oauth2.cert is of the NF Instance ID [%s]", config.private_key->nf_instance_id);
            return OGS_ERROR;
        }
        /* TS 29.510 V19.8.0 table 6.3.5.2.4-1: "iss" is the NF Instance ID of the NRF, and it is the same after it starts again */
        ogs_free(nf_instance->id);
        nf_instance->id = NULL;
        ogs_sbi_nf_instance_set_id(nf_instance, config.issuer[0]);
        return OGS_OK;
    }

    if (!config.num_of_issuer || !num_of_nrf_key) {
        ogs_error("sbi.oauth2.issuer, with the NF Instance ID of the NRF, and sbi.oauth2.nrf_key, with its public key, are needed");
        return OGS_ERROR;
    }
    for (i = 0; i < num_of_nrf_key; i++) {
        config.nrf_key[i] = ogs_sbi_jwt_key_load_public(nrf_key[i]);
        if (!config.nrf_key[i])
            return OGS_ERROR;
        config.num_of_nrf_key++;
    }
    return OGS_OK;
}

/* === Which requests need a token === */

bool ogs_sbi_is_notification(const ogs_sbi_message_t *message)
{
    /* The resources that the NFs give in their callback URIs */
    static const struct {
        const char *service;
        const char *resource;   /* NULL: the service has only callbacks */
    } callback[] = {
        { OGS_SBI_SERVICE_NAME_NAMF_CALLBACK, NULL },
        { OGS_SBI_SERVICE_NAME_NSMF_CALLBACK, NULL },
        { "nnrf-nfm", OGS_SBI_RESOURCE_NAME_NF_STATUS_NOTIFY },
        { OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION, OGS_SBI_RESOURCE_NAME_MBS_CONTEXT_STATUS_NOTIFY },
        { "nchf-convergedcharging", OGS_SBI_RESOURCE_NAME_MBS_CHARGING_NOTIFY },
        { "nchf-convergedcharging", OGS_SBI_RESOURCE_NAME_PDU_SESSION_CHARGING_NOTIFY },
        { OGS_SBI_SERVICE_NAME_NAMF_MBS_BC, OGS_SBI_RESOURCE_NAME_MBS_CONTEXT_STATUS_NOTIFY },
        { "namf-evts", OGS_SBI_RESOURCE_NAME_AMF_EVENT_NOTIFY },
        { OGS_SBI_SERVICE_NAME_NAMF_MBS_COMM, OGS_SBI_RESOURCE_NAME_MBS_COMM_NOTIFY },
        { "namf-mt", OGS_SBI_RESOURCE_NAME_UE_REACHABILITY_INFO_NOTIFY },
        { "npcf-smpolicycontrol", OGS_SBI_RESOURCE_NAME_APPLICATION_DATA_NOTIFY },
    };
    int i;

    ogs_assert(message);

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

OpenAPI_service_name_e ogs_sbi_service_from_uri(const char *uri, char **version)
{
    ogs_sbi_message_t message;
    ogs_sbi_header_t header;
    OpenAPI_service_name_e service = OpenAPI_service_name_NULL;
    char *query = NULL;

    ogs_assert(uri);

    memset(&header, 0, sizeof(header));
    header.uri = ogs_strdup(uri);
    ogs_assert(header.uri);
    query = strchr(header.uri, '?');
    if (query)
        *query = 0;

    if (ogs_sbi_parse_header(&message, &header) == OGS_OK && !ogs_sbi_is_notification(&message))
        service = OpenAPI_service_name_FromString(message.h.service.name);
    if (service && version) {
        *version = ogs_strdup(message.h.api.version);
        ogs_assert(*version);
    }

    ogs_free(header.uri);
    ogs_sbi_header_free(&header);
    return service;
}

bool ogs_sbi_uri_is_of_service(const char *uri, const char *service, char **version)
{
    ogs_sbi_message_t message;
    ogs_sbi_header_t header;
    bool rc = false;

    ogs_assert(uri);
    ogs_assert(service);

    memset(&header, 0, sizeof(header));
    header.uri = (char *)uri;
    if (ogs_sbi_parse_header(&message, &header) == OGS_OK)
        rc = !strcmp(message.h.service.name, service);
    if (rc && version) {
        *version = ogs_strdup(message.h.api.version);
        ogs_assert(*version);
    }
    ogs_sbi_header_free(&header);
    return rc;
}

OpenAPI_service_name_e ogs_sbi_oauth2_service_from_uri(const char *uri, char **version)
{
    OpenAPI_service_name_e service = ogs_sbi_service_from_uri(uri, NULL);

    /*
     * TS 33.501 V19.7.0 clause 13.3.1.3 leaves the access token optional for the services of the NRF, whose consumers are the ones that do not have a
     * token yet.
     * [Implementation-defined] Jaime (UPV): the services of the NRF do not need an access token.
     */
    if (!service || ogs_sbi_service_name_to_nf_type(service) == OpenAPI_nf_type_NRF)
        return OpenAPI_service_name_NULL;
    return version ? ogs_sbi_service_from_uri(uri, version) : service;
}

/* === Producer: validation of the token === */

typedef struct reject_s {
    int status;
    const char *error;      /* "error" of the challenge of RFC 6750, NULL if there is no challenge */
    const char *cause;
    const char *param;      /* The claim that is wrong */
    const char *reason;
    const char *resource_scope; /* The one that the token does not have */
} reject_t;

static bool verify_token(const char *token, const ogs_sbi_request_t *request, const char *service, reject_t *reject);
static void send_reject(ogs_sbi_stream_t *stream, const char *service, const char *version, const reject_t *reject);

bool ogs_sbi_oauth2_authorize(ogs_sbi_request_t *request, ogs_sbi_stream_t *stream)
{
    const char *service = NULL, *authorization = NULL, *token = NULL, *interface = NULL;
    char *version = NULL;
    reject_t reject;
    bool rc = true;

    ogs_assert(request);
    ogs_assert(stream);

    if (!config.enabled || NF_INSTANCE_TYPE(ogs_sbi_self()->nf_instance) == OpenAPI_nf_type_NRF)
        return true;
    /* The AFs that are out of the trust domain do not have the tokens of the NRF: TS 29.522 has another authorization server for them */
    interface = ogs_sbi_server_from_stream(stream)->interface;
    if (interface && !strcmp(interface, OGS_SBI_INTERFACE_NAME_NORTHBOUND))
        return true;
    /* [Implementation-defined] Jaime (UPV): the management API of the AMF is not a service of 3GPP, and it needs a token of its own scope as the
     * services do: with that of a service, each consumer of the AMF could change the PLMNs that it serves. */
    if (ogs_sbi_uri_is_of_service(request->h.uri, OGS_SBI_SERVICE_NAME_NAMF_OAM, &version))
        service = OGS_SBI_SERVICE_NAME_NAMF_OAM;
    else
        service = OpenAPI_service_name_ToString(ogs_sbi_oauth2_service_from_uri(request->h.uri, &version));
    if (!version)
        return true;

    memset(&reject, 0, sizeof(reject));
    authorization = ogs_sbi_header_find(request->http.headers, OGS_SBI_AUTHORIZATION);
    if (!authorization) {
        rc = !config.required;
        reject.status = OGS_SBI_HTTP_STATUS_UNAUTHORIZED;
        reject.reason = "No access token";
    } else {
        token = ogs_sbi_oauth2_bearer(authorization);
        if (token) {
            rc = verify_token(token, request, service, &reject);
        } else {
            rc = false;
            reject.status = OGS_SBI_HTTP_STATUS_UNAUTHORIZED;
            reject.error = "invalid_token";
            reject.reason = "The credentials are not an access token";
        }
    }

    if (!rc) {
        ogs_warn("[%s] %s: %s%s%s", request->h.method, request->h.uri, reject.reason, reject.param ? ": " : "", reject.param ? reject.param : "");
        send_reject(stream, service, version, &reject);
    }
    ogs_free(version);
    return rc;
}

const char *ogs_sbi_oauth2_bearer(const char *header)
{
    static const char scheme[] = "Bearer";

    if (!header || ogs_strncasecmp(header, scheme, strlen(scheme)) || header[strlen(scheme)] != ' ')
        return NULL;
    header += strlen(scheme);
    header += strspn(header, " ");
    return *header ? header : NULL;
}

static bool invalid(reject_t *reject, const char *reason)
{
    reject->status = OGS_SBI_HTTP_STATUS_UNAUTHORIZED;
    reject->error = "invalid_token";
    reject->reason = reason;
    return false;
}

/*
 * TS 29.500 V19.7.1 clause 6.7.3: “with the cause attribute set to "ACCESS_TOKEN_CLAIM_MISSING" and with the invalidParams attribute indicating
 * the missing claim name(s) necessary to access the protected resource”
 */
static bool missing(reject_t *reject, const char *claim)
{
    reject->cause = "ACCESS_TOKEN_CLAIM_MISSING";
    reject->param = claim;
    return invalid(reject, "A claim of the access token is missing or wrong");
}

static bool mismatch(reject_t *reject, const char *claim)
{
    reject->status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
    reject->cause = "ACCESS_TOKEN_CLAIM_MISMATCH";
    reject->param = claim;
    reject->reason = "The access token is not for this request";
    return false;
}

static bool signed_by_nrf(const ogs_sbi_jwt_t *jwt);
static bool is_issuer(const char *iss);
static bool is_audience(const cJSON *aud);
static bool serves_snssai(const cJSON *list);
static bool serves_plmn(const cJSON *plmn);

static bool verify_token(const char *token, const ogs_sbi_request_t *request, const char *service, reject_t *reject)
{
    ogs_sbi_jwt_t jwt;
    const cJSON *claims, *aud, *snssais, *plmn;
    const char *iss, *sub, *scope, *resource_scope = ogs_sbi_resource_scope(request->h.method, request->h.uri);
    int64_t exp = 0, nbf = 0;
    bool rc = false;

    if (ogs_sbi_jwt_parse(&jwt, token) != OGS_OK)
        return invalid(reject, "The access token is malformed");
    claims = jwt.claims;
    iss = ogs_sbi_json_get_string(claims, "iss");
    sub = ogs_sbi_json_get_string(claims, "sub");
    aud = ogs_sbi_json_get(claims, "aud");
    scope = ogs_sbi_json_get_string(claims, "scope");
    snssais = ogs_sbi_json_get(claims, "producerSnssaiList");
    plmn = ogs_sbi_json_get(claims, "producerPlmnId");

    /* Nothing of the token is used before its signature */
    if (!signed_by_nrf(&jwt)) {
        invalid(reject, "The signature of the access token is not of the NRF");
    /* TS 29.510 V19.8.0 table 6.3.5.2.4-1: the claims that are mandatory */
    } else if (!iss) {
        missing(reject, "iss");
    } else if (!sub) {
        missing(reject, "sub");
    } else if (!aud) {
        missing(reject, "aud");
    } else if (!scope) {
        missing(reject, "scope");
    } else if (!ogs_sbi_jwt_get_date(claims, "exp", &exp)) {
        missing(reject, "exp");
    } else if (exp <= ogs_sbi_jwt_now()) {
        invalid(reject, "The access token has expired");
    } else if (ogs_sbi_json_get(claims, "nbf") && (!ogs_sbi_jwt_get_date(claims, "nbf", &nbf) || nbf > ogs_sbi_jwt_now())) {
        /* RFC 7519 section 4.1.5 */
        invalid(reject, "The access token is not valid yet");
    } else if (!is_issuer(iss)) {
        mismatch(reject, "iss");
    } else if (!is_audience(aud)) {
        mismatch(reject, "aud");
    } else if (!ogs_sbi_oauth2_is_from(request, sub)) {
        mismatch(reject, "sub");
    } else if (request->cca_subject && ogs_strcasecmp(request->cca_subject, sub)) {
        /*
         * TS 29.500 V19.7.1 clause 6.7.5.1: “If the subject claim (i.e., the NF Instance Id of the NF Service Consumer) in the access token does
         * not match the subject claim in the CCA at the receiving entity (e.g. NRF or NF service producer), a "403 Forbidden" response shall be
         * returned with the cause attribute set to "TOKEN_CCA_MISMATCH ".”
         */
        mismatch(reject, NULL);
        reject->cause = "TOKEN_CCA_MISMATCH";
    } else if (snssais && !serves_snssai(snssais)) {
        mismatch(reject, "producerSnssaiList");
    } else if (plmn && !serves_plmn(plmn)) {
        mismatch(reject, "producerPlmnId");
    /* This NF is in no SNPN and in no NF Set */
    } else if (ogs_sbi_json_get(claims, "producerSnpnId")) {
        mismatch(reject, "producerSnpnId");
    } else if (ogs_sbi_json_get(claims, "producerNfSetId")) {
        mismatch(reject, "producerNfSetId");
    } else if (!ogs_sbi_oauth2_has_scope(scope, service)) {
        reject->status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
        reject->error = "insufficient_scope";
        reject->reason = "The access token is not for this service";
    } else if (config.resource_scopes && resource_scope && !ogs_sbi_resource_scope_is_granted(scope, resource_scope)) {
        /*
         * TS 29.500 V19.7.1 clause 6.7.3: “both, the service name of the NF Service, and a string that uniquely represents the type of operation
         * (e.g. create/modify/read), the resource and the service; those two scopes, together, grant access to those operations on resources that
         * require a specific authorization.”
         * [Not implemented] Jaime (UPV): the APIs that are not of MBS have scopes of this kind too, and they are not asked for: TS 29.500 leaves it to
         * the producer.
         */
        reject->status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
        reject->error = "insufficient_scope";
        reject->reason = "The access token is not for this resource";
        reject->resource_scope = resource_scope;
    } else
        rc = true;

    ogs_sbi_jwt_clear(&jwt);
    return rc;
}

/*
 * RFC 7515 section 4.1.4: "kid" is a hint of the key. If it is the one of a key of the configuration, that key is the only one that is tried.
 */
static bool signed_by_nrf(const ogs_sbi_jwt_t *jwt)
{
    const char *kid = ogs_sbi_json_get_string(jwt->header, "kid");
    int i;

    for (i = 0; kid && i < config.num_of_nrf_key; i++)
        if (!strcmp(kid, config.nrf_key[i]->kid))
            return ogs_sbi_jwt_verify(jwt, config.nrf_key[i]);
    for (i = 0; i < config.num_of_nrf_key; i++)
        if (ogs_sbi_jwt_verify(jwt, config.nrf_key[i]))
            return true;
    return false;
}

static bool is_issuer(const char *iss)
{
    int i;

    for (i = 0; i < config.num_of_issuer; i++)
        if (!ogs_strcasecmp(iss, config.issuer[i]))
            return true;
    return false;
}

static bool is_audience_of(const cJSON *aud, const ogs_sbi_nf_instance_t *nf_instance)
{
    const cJSON *item;

    if (!nf_instance)
        return false;
    if (cJSON_IsString(aud))
        return !strcmp(aud->valuestring, OpenAPI_nf_type_ToString(nf_instance->nf_type));
    if (cJSON_IsArray(aud))
        cJSON_ArrayForEach(item, aud)
            if (cJSON_IsString(item) && nf_instance->id && !ogs_strcasecmp(item->valuestring, nf_instance->id))
                return true;
    return false;
}

/* TS 29.510 V19.8.0 table 6.3.5.2.4-1: an NF type, or a list of NF Instance IDs. This process can have two NFs. */
static bool is_audience(const cJSON *aud)
{
    return is_audience_of(aud, ogs_sbi_self()->nf_instance) || is_audience_of(aud, ogs_sbi_self()->collocated_instance);
}

/*
 * TS 33.501 V19.7.0 clause 13.4.1.1.2: in direct communication, the subject has to be the NF of the TLS certificate of the client.
 *
 * TS 33.501 V19.7.0 clause 13.3.2.2: “In indirect communication scenarios, the NF Service Producer and NF Service Consumer shall use implicit authentication by relying on authentication between NF Service Consumer and SCP, and between SCP and NF Service Producer, provided by the transport layer protection solution, NDS/IP, or physical security.”
 *
 * [Implementation-defined] Jaime (UPV): "Via" alone does not tell that the client is an SCP or a SEPP, since any NF can write it: its certificate
 * has to have that type in nfTypes, an extension that TS 33.310 clauses 6.1.3c.3 and 6.1.3c.4 make mandatory. The client credentials assertion, if
 * it is there, is compared too. A certificate with no NF Instance ID does not follow that profile, and it says nothing: there, only
 * sbi.client_credentials.required keeps out a token that is not of the consumer.
 */
bool ogs_sbi_oauth2_is_from(const ogs_sbi_request_t *request, const char *nf_instance_id)
{
    char *id = NULL;
    bool found = false;
    int i;

    if (!request->peer_cert)
        return true;
    if (ogs_sbi_header_find(request->http.headers, OGS_SBI_VIA) &&
        (ogs_sbi_x509_has_nf_type(request->peer_cert, OpenAPI_nf_type_ToString(OpenAPI_nf_type_SCP)) ||
         ogs_sbi_x509_has_nf_type(request->peer_cert, OpenAPI_nf_type_ToString(OpenAPI_nf_type_SEPP))))
        return true;
    for (i = 0; !found && (id = ogs_sbi_x509_nf_instance_id(request->peer_cert, i)); i++) {
        found = !ogs_strcasecmp(id, nf_instance_id);
        ogs_free(id);
    }
    return found || !i;
}

/* RFC 6749 section 3.3: a list of names separated by one space */
bool ogs_sbi_oauth2_has_scope(const char *scope, const char *service)
{
    size_t len = strlen(service);

    while (*scope) {
        size_t n = strcspn(scope, " ");

        if (n == len && !memcmp(scope, service, n))
            return true;
        scope += n;
        scope += strspn(scope, " ");
    }
    return false;
}

/* TS 33.501 V19.7.0 clause 13.4.1.1.2: the slices of the token have to have one that the NF serves; an NF with no S-NSSAI serves any */
static bool serves_snssai(const cJSON *list)
{
    const ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_self()->nf_instance;
    const cJSON *item;
    int i;

    if (!nf_instance->num_of_s_nssai)
        return true;
    cJSON_ArrayForEach(item, list) {
        const cJSON *sst = ogs_sbi_json_get(item, "sst");
        const char *sd = ogs_sbi_json_get_string(item, "sd");
        ogs_uint24_t value;

        if (!ogs_sbi_json_is_integer(sst, 0, 255))
            continue;
        value = ogs_s_nssai_sd_from_string(sd);
        for (i = 0; i < nf_instance->num_of_s_nssai; i++)
            if (nf_instance->s_nssai[i].sst == sst->valueint && nf_instance->s_nssai[i].sd.v == value.v)
                return true;
    }
    return false;
}

static bool serves_plmn(const cJSON *plmn)
{
    const char *mcc = ogs_sbi_json_get_string(plmn, "mcc"), *mnc = ogs_sbi_json_get_string(plmn, "mnc");
    ogs_plmn_id_t plmn_id;
    int i;

    if (!mcc || !mnc || strlen(mcc) != 3 || strlen(mnc) < 2 || strlen(mnc) > 3)
        return false;
    if (!ogs_local_conf()->num_of_serving_plmn_id)
        return true;
    ogs_plmn_id_build(&plmn_id, atoi(mcc), atoi(mnc), strlen(mnc));
    for (i = 0; i < ogs_local_conf()->num_of_serving_plmn_id; i++)
        if (!memcmp(&plmn_id, &ogs_local_conf()->serving_plmn_id[i], sizeof(plmn_id)))
            return true;
    return false;
}

/*
 * TS 29.500 V19.7.1 clause 6.7.3: “it shall return the HTTP "401 Unauthorized" status code together with the "WWW-Authenticate" header”
 */
static void send_reject(ogs_sbi_stream_t *stream, const char *service, const char *version, const reject_t *reject)
{
    ogs_sbi_message_t message;
    ogs_sbi_response_t *response = NULL;
    OpenAPI_problem_details_t problem;
    OpenAPI_invalid_param_t *param = NULL;
    char *server = NULL, *challenge = NULL;

    memset(&problem, 0, sizeof(problem));
    problem.is_status = true;
    problem.status = reject->status;
    problem.title = (char *)(reject->status == OGS_SBI_HTTP_STATUS_UNAUTHORIZED ? "Unauthorized" : "Forbidden");
    problem.detail = (char *)reject->reason;
    problem.cause = (char *)reject->cause;
    if (reject->param) {
        param = OpenAPI_invalid_param_create(ogs_strdup(reject->param), NULL);
        ogs_assert(param);
        problem.invalid_params = OpenAPI_list_create();
        ogs_assert(problem.invalid_params);
        OpenAPI_list_add(problem.invalid_params, param);
    }

    memset(&message, 0, sizeof(message));
    message.http.content_type = (char *)OGS_SBI_CONTENT_PROBLEM_TYPE;
    message.ProblemDetails = &problem;
    response = ogs_sbi_build_response(&message, reject->status);
    ogs_assert(response);

    if (reject->status == OGS_SBI_HTTP_STATUS_UNAUTHORIZED || reject->error) {
        server = ogs_sbi_server_uri(ogs_sbi_server_from_stream(stream), NULL);
        ogs_assert(server);
        challenge = ogs_msprintf("Bearer realm=\"%s/%s/%s\"", server, service, version);
        ogs_assert(challenge);
        if (reject->error)
            challenge = ogs_mstrcatf(challenge, ", error=\"%s\"", reject->error);
        if (reject->error && !strcmp(reject->error, "insufficient_scope"))
            challenge = ogs_mstrcatf(challenge, ", scope=\"%s%s%s\"", service, reject->resource_scope ? " " : "",
                    reject->resource_scope ? reject->resource_scope : "");
        ogs_assert(challenge);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_WWW_AUTHENTICATE, challenge);
        ogs_free(challenge);
        ogs_free(server);
    }

    ogs_expect(true == ogs_sbi_server_send_response(stream, response));

    OpenAPI_list_free(problem.invalid_params);
    OpenAPI_invalid_param_free(param);
}

bool ogs_sbi_oauth2_is_challenge(const ogs_sbi_response_t *response)
{
    const char *challenge;

    ogs_assert(response);

    if (response->status != OGS_SBI_HTTP_STATUS_UNAUTHORIZED && response->status != OGS_SBI_HTTP_STATUS_FORBIDDEN)
        return false;
    challenge = ogs_sbi_header_find(response->http.headers, OGS_SBI_WWW_AUTHENTICATE);
    for (; challenge && *challenge; challenge++)
        if (!ogs_strncasecmp(challenge, "Bearer", strlen("Bearer")))
            return true;
    return false;
}
