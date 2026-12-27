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

#include <openssl/err.h>
#include <openssl/x509v3.h>

#define DEFAULT_DURATION 60
#define MAX_DURATION 86400
/* The certificate of the consumer, and the CAs up to the root */
#define MAX_NUM_OF_CERT 8

static ogs_sbi_cca_config_t config;
/* Of this NF, and of the one that is with it */
static char *identity[2];

ogs_sbi_cca_config_t *ogs_sbi_cca_config(void)
{
    return &config;
}

void ogs_sbi_cca_init(void)
{
    memset(&config, 0, sizeof(config));
    memset(identity, 0, sizeof(identity));
}

void ogs_sbi_cca_final(void)
{
    int i;

    ogs_sbi_jwt_key_free(config.private_key);
    X509_STORE_free(config.store);
    memset(&config, 0, sizeof(config));
    for (i = 0; i < OGS_ARRAY_SIZE(identity); i++) {
        if (identity[i])
            ogs_free(identity[i]);
        identity[i] = NULL;
    }
}

/* === Configuration === */

static int check_config(const char *private_key, const char *cert, const char *cacert);

int ogs_sbi_cca_parse_config(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t iter;
    const char *private_key = NULL, *cert = NULL, *cacert = NULL;

    ogs_assert(parent);

    config.duration = DEFAULT_DURATION;

    ogs_yaml_iter_recurse(parent, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter);

        ogs_assert(key);
        if (!strcmp(key, "private_key")) {
            private_key = ogs_yaml_iter_value(&iter);
        } else if (!strcmp(key, "cert")) {
            cert = ogs_yaml_iter_value(&iter);
        } else if (!strcmp(key, "cacert")) {
            cacert = ogs_yaml_iter_value(&iter);
        } else if (!strcmp(key, "required")) {
            config.required = ogs_yaml_iter_bool(&iter);
        } else if (!strcmp(key, "duration")) {
            const char *v = ogs_yaml_iter_value(&iter);

            config.duration = v ? atoi(v) : 0;
        } else {
            ogs_error("unknown key `%s` in sbi.client_credentials", key);
            return OGS_ERROR;
        }
    }
    return check_config(private_key, cert, cacert);
}

static int check_config(const char *private_key, const char *cert, const char *cacert)
{
    if (!private_key != !cert) {
        ogs_error("sbi.client_credentials needs both private_key and cert");
        return OGS_ERROR;
    }
    if (config.required && !cacert) {
        ogs_error("sbi.client_credentials.required needs cacert");
        return OGS_ERROR;
    }
    if (config.duration < 1 || config.duration > MAX_DURATION) {
        ogs_error("sbi.client_credentials.duration is not from 1 to %d seconds", MAX_DURATION);
        return OGS_ERROR;
    }
    if (private_key) {
        config.private_key = ogs_sbi_jwt_key_load_private(private_key, cert);
        if (!config.private_key)
            return OGS_ERROR;
        if (!config.private_key->nf_instance_id) {
            ogs_error("[%s] has no NF Instance ID, as a urn:uuid in its subjectAltName", cert);
            return OGS_ERROR;
        }
        if (ogs_sbi_identity_from_cert(config.private_key->cert, cert) != OGS_OK)
            return OGS_ERROR;
    }
    if (cacert) {
        config.store = X509_STORE_new();
        ogs_assert(config.store);
        if (X509_STORE_load_locations(config.store, cacert, NULL) != 1) {
            ogs_error("[%s] cannot be read as the certificates of the CAs", cacert);
            ERR_clear_error();
            return OGS_ERROR;
        }
    }
    return OGS_OK;
}

/*
 * [Implementation-defined] Jaime (UPV): an NF makes its NF Instance ID when it starts, but the certificate has to have it, so an NF whose
 * certificate has one uses that one.
 */
int ogs_sbi_identity_from_cert(X509 *cert, const char *name)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_self()->nf_instance;
    int i;

    ogs_assert(cert);
    ogs_assert(name);

    for (i = 0; i < OGS_ARRAY_SIZE(identity); i++) {
        char *id = ogs_sbi_x509_nf_instance_id(cert, i);

        if (!id)
            break;
        if (identity[i] && strcmp(identity[i], id)) {
            ogs_error("[%s] is of the NF Instance ID [%s], but there is another certificate that is of [%s]", name, id, identity[i]);
            ogs_free(id);
            return OGS_ERROR;
        }
        if (identity[i])
            ogs_free(identity[i]);
        identity[i] = id;
        if (i == 0) {
            if (nf_instance->id)
                ogs_free(nf_instance->id);
            nf_instance->id = NULL;
            ogs_sbi_nf_instance_set_id(nf_instance, id);
        }
    }
    return OGS_OK;
}

const char *ogs_sbi_identity_of_collocated(void)
{
    return identity[1];
}

/* === Consumer === */

void ogs_sbi_cca_add(const ogs_sbi_client_t *client, ogs_sbi_request_t *request)
{
    OpenAPI_nf_type_e nf_type = NF_INSTANCE_TYPE(ogs_sbi_self()->nf_instance);
    OpenAPI_nf_type_e audience[3];
    OpenAPI_service_name_e service;
    char *assertion = NULL;
    int n = 0;

    ogs_assert(client);
    ogs_assert(request);
    ogs_assert(request->h.uri);

    /* The SCP and the SEPP forward the one of the consumer, and the access token request has the one of the NF that asks for it */
    if (!config.private_key || nf_type == OpenAPI_nf_type_SCP || nf_type == OpenAPI_nf_type_SEPP || ogs_sbi_uri_has_secrets(request->h.uri))
        return;
    /* A notification is not a request of an NF service consumer */
    if (ogs_sbi_header_find(request->http.headers, OGS_SBI_CUSTOM_CALLBACK))
        return;
    service = ogs_sbi_service_from_uri(request->h.uri, NULL);
    if (!service)
        return;

    audience[n++] = ogs_sbi_service_name_to_nf_type(service);
    /* The SCP can ask the NRF for the access token with it (TS 33.501 V19.7.0 clause 13.4.1.3.2) */
    if (audience[0] != OpenAPI_nf_type_NRF && client == NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance))
        audience[n++] = OpenAPI_nf_type_NRF;
    audience[n] = OpenAPI_nf_type_NULL;

    assertion = ogs_sbi_cca_create(ogs_sbi_access_token_consumer(service)->id, audience);
    ogs_sbi_header_replace(request->http.headers, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS, assertion);
    if (assertion)
        ogs_free(assertion);
}

void ogs_sbi_cca_add_of_proxy(ogs_sbi_request_t *request)
{
    const OpenAPI_nf_type_e audience[] = { OpenAPI_nf_type_NRF, OpenAPI_nf_type_NULL };
    const ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_self()->nf_instance;
    char *assertion = NULL;

    ogs_assert(request);

    if (nf_instance->nf_type != OpenAPI_nf_type_SCP && nf_instance->nf_type != OpenAPI_nf_type_SEPP)
        return;
    assertion = ogs_sbi_cca_create(nf_instance->id, audience);
    if (assertion) {
        ogs_sbi_header_replace(request->http.headers, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS, assertion);
        ogs_free(assertion);
    }
}

static void add_cert(cJSON *x5c, X509 *cert)
{
    unsigned char *der = NULL;
    int len = i2d_X509(cert, &der);
    char *text = NULL;

    ogs_assert(len > 0);
    /* RFC 7515 section 4.1.6: this one is base64, and not base64url */
    text = ogs_malloc(4 * ((len + 2) / 3) + 1);
    ogs_assert(text);
    EVP_EncodeBlock((unsigned char *)text, der, len);
    cJSON_AddItemToArray(x5c, cJSON_CreateString(text));
    ogs_free(text);
    OPENSSL_free(der);
}

char *ogs_sbi_cca_create(const char *nf_instance_id, const OpenAPI_nf_type_e *audience)
{
    cJSON *header = NULL, *claims = NULL, *x5c = NULL, *aud = NULL;
    char *assertion = NULL;
    int64_t now = ogs_sbi_jwt_now();
    int i;

    ogs_assert(nf_instance_id);
    ogs_assert(audience);

    if (!config.private_key)
        return NULL;

    header = cJSON_CreateObject();
    claims = cJSON_CreateObject();
    ogs_assert(header && claims);
    cJSON_AddStringToObject(header, "typ", "JWT");
    x5c = cJSON_AddArrayToObject(header, "x5c");
    ogs_assert(x5c);
    add_cert(x5c, config.private_key->cert);
    for (i = 0; i < sk_X509_num(config.private_key->chain); i++)
        add_cert(x5c, sk_X509_value(config.private_key->chain, i));

    cJSON_AddStringToObject(claims, "sub", nf_instance_id);
    cJSON_AddNumberToObject(claims, "iat", now);
    cJSON_AddNumberToObject(claims, "exp", now + config.duration);
    aud = cJSON_AddArrayToObject(claims, "aud");
    ogs_assert(aud);
    for (; *audience; audience++)
        cJSON_AddItemToArray(aud, cJSON_CreateString(OpenAPI_nf_type_ToString(*audience)));

    assertion = ogs_sbi_jwt_sign(config.private_key, header, claims);
    cJSON_Delete(header);
    cJSON_Delete(claims);
    return assertion;
}

/* === Producer and NRF === */

static const char *verify(const char *assertion, char **subject);

bool ogs_sbi_cca_authenticate(ogs_sbi_request_t *request, ogs_sbi_stream_t *stream)
{
    OpenAPI_nf_type_e nf_type = NF_INSTANCE_TYPE(ogs_sbi_self()->nf_instance);
    const char *assertion = NULL, *error = NULL, *interface = NULL;

    ogs_assert(request);
    ogs_assert(stream);

    if (!config.store || nf_type == OpenAPI_nf_type_SCP || nf_type == OpenAPI_nf_type_SEPP)
        return true;
    interface = ogs_sbi_server_from_stream(stream)->interface;
    if (interface && !strcmp(interface, OGS_SBI_INTERFACE_NAME_NORTHBOUND))
        return true;

    assertion = ogs_sbi_header_find(request->http.headers, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS);
    if (assertion) {
        error = verify(assertion, &request->cca_subject);
    } else if (config.required && (ogs_sbi_uri_has_secrets(request->h.uri) || ogs_sbi_service_from_uri(request->h.uri, NULL)))
        error = "No client credentials assertion";
    if (!error)
        return true;

    /*
     * TS 29.500 V19.7.1 clause 6.7.5.1: “If the verification of the CCA fails at the receiving entity (e.g. NRF or NF service producer), a "403
     * Forbidden" response shall be returned with the cause attribute set to "CCA_VERIFICATION_FAILURE".”
     */
    ogs_warn("[%s] %s: %s", request->h.method, request->h.uri, error);
    ogs_expect(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, NULL, "Forbidden", error, "CCA_VERIFICATION_FAILURE"));
    return false;
}

static STACK_OF(X509) *parse_x5c(const cJSON *x5c);
static bool is_trusted(STACK_OF(X509) *chain);
static bool is_for_this_nf(const cJSON *aud);
static bool is_subject(X509 *cert, const char *sub);

/*
 * The four checks of TS 33.501 V19.7.0 clause 13.3.8.3. The answer is what is wrong, or NULL.
 *
 * [Not implemented] Jaime (UPV): "x5u", the URL of the certificate, instead of "x5c": the NF would send a request to any URL that whoever has not
 * been authenticated yet says. TS 33.501 V19.7.0 clause 13.3.8.2 leaves the choice to the consumer, and TS 33.210 clause 6.3.3 has both of them.
 */
static const char *verify(const char *assertion, char **subject)
{
    ogs_sbi_jwt_t jwt;
    ogs_sbi_jwt_key_t *key = NULL;
    STACK_OF(X509) *chain = NULL;
    const char *error = NULL, *sub = NULL;
    int64_t now = ogs_sbi_jwt_now(), iat = 0, exp = 0;

    if (ogs_sbi_jwt_parse(&jwt, assertion) != OGS_OK)
        return "The client credentials assertion is malformed";
    sub = ogs_sbi_json_get_string(jwt.claims, "sub");
    chain = parse_x5c(ogs_sbi_json_get(jwt.header, "x5c"));

    if (!chain) {
        error = "The client credentials assertion has no certificate in x5c";
    } else if (!is_trusted(chain)) {
        error = "The certificate of the client credentials assertion is not trusted";
    } else if (!(key = ogs_sbi_jwt_key_from_cert(sk_X509_value(chain, 0))) || !ogs_sbi_jwt_verify(&jwt, key)) {
        error = "The signature of the client credentials assertion is wrong";
    } else if (!ogs_sbi_jwt_get_date(jwt.claims, "exp", &exp) || exp <= now) {
        error = "The client credentials assertion has expired";
    } else if (!ogs_sbi_jwt_get_date(jwt.claims, "iat", &iat) || iat > now + OGS_SBI_JWT_CLOCK_SKEW || iat > exp) {
        error = "The timestamp of the client credentials assertion is wrong";
    } else if (!is_for_this_nf(ogs_sbi_json_get(jwt.claims, "aud"))) {
        error = "The client credentials assertion is for another NF type";
    } else if (!sub || !is_subject(sk_X509_value(chain, 0), sub)) {
        error = "The certificate of the client credentials assertion is of another NF";
    } else {
        ogs_assert(!*subject);
        *subject = ogs_strdup(sub);
    }

    ogs_sbi_jwt_key_free(key);
    sk_X509_pop_free(chain, X509_free);
    ogs_sbi_jwt_clear(&jwt);
    return error;
}

static STACK_OF(X509) *parse_x5c(const cJSON *x5c)
{
    STACK_OF(X509) *chain = NULL;
    const cJSON *item;

    if (!cJSON_IsArray(x5c) || !x5c->child || cJSON_GetArraySize(x5c) > MAX_NUM_OF_CERT)
        return NULL;
    chain = sk_X509_new_null();
    ogs_assert(chain);
    cJSON_ArrayForEach(item, x5c) {
        X509 *cert = NULL;

        if (cJSON_IsString(item) && item->valuestring[0]) {
            size_t text_len = strlen(item->valuestring);
            unsigned char *der = ogs_malloc(text_len);
            const unsigned char *p = der, *q = (const unsigned char *)item->valuestring + text_len;
            int len;

            ogs_assert(der);
            len = EVP_DecodeBlock(der, (const unsigned char *)item->valuestring, text_len);
            /* It counts the padding */
            while (len > 0 && *--q == '=')
                len--;
            cert = len > 0 ? d2i_X509(NULL, &p, len) : NULL;
            if (cert && p != der + len) {
                X509_free(cert);
                cert = NULL;
            }
            ogs_free(der);
        }
        if (!cert) {
            ERR_clear_error();
            sk_X509_pop_free(chain, X509_free);
            return NULL;
        }
        ogs_assert(sk_X509_push(chain, cert) > 0);
    }
    return chain;
}

static bool is_trusted(STACK_OF(X509) *chain)
{
    X509_STORE_CTX *ctx = X509_STORE_CTX_new();
    bool rc = false;

    ogs_assert(ctx);
    if (X509_STORE_CTX_init(ctx, config.store, sk_X509_value(chain, 0), chain) == 1)
        rc = X509_verify_cert(ctx) == 1;
    if (!rc)
        ogs_warn("Client credentials assertion: %s", X509_verify_cert_error_string(X509_STORE_CTX_get_error(ctx)));
    X509_STORE_CTX_free(ctx);
    ERR_clear_error();
    return rc;
}

static bool is_for_this_nf(const cJSON *aud)
{
    const ogs_sbi_nf_instance_t *self[] = { ogs_sbi_self()->nf_instance, ogs_sbi_self()->collocated_instance };
    const cJSON *item;
    int i;

    if (!cJSON_IsArray(aud))
        return false;
    cJSON_ArrayForEach(item, aud)
        for (i = 0; i < OGS_ARRAY_SIZE(self); i++)
            if (self[i] && cJSON_IsString(item) && !strcmp(item->valuestring, OpenAPI_nf_type_ToString(self[i]->nf_type)))
                return true;
    return false;
}

static bool is_subject(X509 *cert, const char *sub)
{
    char *id = NULL;
    bool found = false;
    int i;

    for (i = 0; !found && (id = ogs_sbi_x509_nf_instance_id(cert, i)); i++) {
        found = !ogs_strcasecmp(id, sub);
        ogs_free(id);
    }
    return found;
}
