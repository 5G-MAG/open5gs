/*
 * OAuth 2.0 access tokens of the service based interface (client credentials grant).
 *
 * The NRF is the authorization server (Nnrf_AccessToken), an NF service consumer the client and an NF service producer the
 * resource server. Everything here is off by default and switched on per NF in its configuration file; an NF without an
 * "oauth2" section behaves exactly as before.
 *
 * Basis: 3GPP TS 29.510 V19.8.0 clauses 5.4 and 6.3, 3GPP TS 29.500 V19.7.1 clause 6.7.3, 3GPP TS 33.501 V19.7.0 clause
 * 13.4.1, 3GPP TS 33.210 V19.3.0 clause 6.3.3 (JWS profile: ES256, no "none", no "jwk", "kid").
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify it under the terms of the GNU Affero General Public
 * License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later
 * version.
 */

#if !defined(OGS_SBI_INSIDE) && !defined(OGS_SBI_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_SBI_OAUTH2_H
#define OGS_SBI_OAUTH2_H

#ifdef __cplusplus
extern "C" {
#endif

/* The URIs of the Nnrf_AccessToken service (TS 29.510 clause 6.3.2 and 6.3.4.1): {nrfApiRoot}/oauth2/token and /retrieve-key */
#define OGS_SBI_OAUTH2_API_NAME             "oauth2"
#define OGS_SBI_OAUTH2_RESOURCE_TOKEN       "token"
#define OGS_SBI_OAUTH2_RESOURCE_RETRIEVE_KEY "retrieve-key"
#define OGS_SBI_OAUTH2_TOKEN_URI            "/oauth2/token"
#define OGS_SBI_OAUTH2_RETRIEVE_KEY_URI     "/oauth2/retrieve-key"

/* The header field of a producer's challenge (TS 29.500 clause 6.7.3) */
#define OGS_SBI_OAUTH2_WWW_AUTHENTICATE     "WWW-Authenticate"

#define OGS_SBI_OAUTH2_DEFAULT_LIFETIME     3600
#define OGS_SBI_OAUTH2_CCA_DEFAULT_LIFETIME 300
/* A cached token is renewed this many seconds before its expiry */
#define OGS_SBI_OAUTH2_RENEW_MARGIN         10
#define OGS_SBI_OAUTH2_MAX_AUDIENCE         8
#define OGS_SBI_OAUTH2_MAX_SNSSAI           8

/* ---------------------------------------------------------------- keys and JWS (ES256) */

typedef struct ogs_sbi_oauth2_key_s ogs_sbi_oauth2_key_t;

/* A PEM file with an EC private key on P-256; NULL (and an error log) if the file or the key is not usable for ES256 */
ogs_sbi_oauth2_key_t *ogs_sbi_oauth2_key_load_private(const char *pem_file);
/* A PEM file with a public key, or with an X.509 certificate whose public key is used; the key has to be on P-256 */
ogs_sbi_oauth2_key_t *ogs_sbi_oauth2_key_load_public(const char *pem_file);
/* The public key as base64 of its SubjectPublicKeyInfo DER (RetrieveKeyRsp.rawPubKey, TS 29.510 clause 6.3.5.2.8) */
char *ogs_sbi_oauth2_key_raw_public_key(ogs_sbi_oauth2_key_t *key);
/* The public key from the base64 of a SubjectPublicKeyInfo DER */
ogs_sbi_oauth2_key_t *ogs_sbi_oauth2_key_from_raw_public_key(const char *base64);
void ogs_sbi_oauth2_key_free(ogs_sbi_oauth2_key_t *key);

char *ogs_sbi_oauth2_base64url_encode(const void *data, size_t length);
/* The decoded bytes (NUL terminated for convenience), *length their number; NULL on a character that is not base64url */
uint8_t *ogs_sbi_oauth2_base64url_decode(const char *text, size_t *length);

/* JWS Compact Serialization (RFC 7515 clause 7.1) of the payload with {"alg":"ES256","typ":"JWT","kid":kid} */
char *ogs_sbi_oauth2_jws_sign(
        ogs_sbi_oauth2_key_t *private_key, const char *kid, const char *payload);
/*
 * OGS_OK with the payload (allocated, to be freed) and the "kid" of the header (allocated, may stay NULL); OGS_ERROR when the
 * serialization is malformed, the "alg" is not ES256 (this includes "none"), a "jwk" header is present, or the signature does
 * not verify. expected_kid, if not NULL, has to equal the "kid" of the header.
 */
int ogs_sbi_oauth2_jws_verify(
        ogs_sbi_oauth2_key_t *public_key, const char *expected_kid,
        const char *token, char **payload, char **kid);

/* ---------------------------------------------------------------- the claims (TS 29.510 clause 6.3.5.2.4) */

typedef struct ogs_sbi_oauth2_claims_s {
    char *iss;                      /* NF instance id of the NRF */
    char *sub;                      /* NF instance id of the NF service consumer */
    /* aud: either the NF type of the producers or the NF instance ids of the producers */
    bool is_aud;                    /* the claim is present (an NF type or a list of instance ids) */
    OpenAPI_nf_type_e aud_nf_type;
    int num_of_aud_id;
    char *aud_id[OGS_SBI_OAUTH2_MAX_AUDIENCE];
    char *scope;                    /* the service names (and resource level scopes), blank separated */
    int64_t exp;                    /* seconds since the epoch */
    bool is_iat;
    int64_t iat;
    char *consumer_mcc, *consumer_mnc;    /* consumerPlmnId, optional */
    char *producer_mcc, *producer_mnc;    /* producerPlmnId, optional */
    int num_of_producer_snssai;           /* producerSnssaiList, optional */
    ogs_s_nssai_t producer_snssai[OGS_SBI_OAUTH2_MAX_SNSSAI];
    char *producer_nf_set_id;             /* producerNfSetId, optional */
    char *source_nf_instance_id;          /* sourceNfInstanceId, optional: the NF instance of the source NF when an SCP asked */
} ogs_sbi_oauth2_claims_t;

char *ogs_sbi_oauth2_claims_build(const ogs_sbi_oauth2_claims_t *claims);
/*
 * OGS_OK, or OGS_ERROR if the payload is not a JSON object or a claim has a wrong type. Missing claims are not an error here:
 * the caller finds them with ogs_sbi_oauth2_claims_missing(). *missing_names names those that are mandatory and absent.
 */
int ogs_sbi_oauth2_claims_parse(const char *payload, ogs_sbi_oauth2_claims_t *claims);
/* The mandatory claims (iss, sub, aud, scope, exp) that are absent, blank separated; NULL when all are there */
char *ogs_sbi_oauth2_claims_missing(const ogs_sbi_oauth2_claims_t *claims);
void ogs_sbi_oauth2_claims_clear(ogs_sbi_oauth2_claims_t *claims);
/* true if the blank separated scope contains the token */
bool ogs_sbi_oauth2_scope_has(const char *scope, const char *token);
/*
 * true if the API of the service defines the resource or operation level scope "<service>:<resource>" (the "securitySchemes" of
 * the API); only the APIs that this stack hosts and that define such scopes are known (Nmbsmf_MBSSession)
 */
bool ogs_sbi_oauth2_resource_scope_is_defined(const char *service, const char *resource);
/*
 * The resource level scope ("<service>:<resource>") that an operation of the API belongs to, from the security of the operations in
 * the OpenAPI file of the API; NULL for an API that defines none and for a request that is no operation of the API. method is the
 * HTTP method, path the part of the URI after the version of the API ("/mbs-sessions/{mbsSessionRef}"). Only the APIs that this
 * stack hosts and that define such scopes are known (Nmbsmf_MBSSession).
 */
const char *ogs_sbi_oauth2_operation_scope(const char *service, const char *method, const char *path);

/* ---------------------------------------------------------------- AccessTokenReq / Rsp / Err (TS 29.510 clauses 6.3.5.2.2, .3, .5) */

typedef struct ogs_sbi_oauth2_token_req_s {
    char *grant_type;
    char *nf_instance_id;
    OpenAPI_nf_type_e nf_type;
    OpenAPI_nf_type_e target_nf_type;
    char *scope;
    char *target_nf_instance_id;
    char *requester_mcc, *requester_mnc;   /* requesterPlmn */
    char *target_mcc, *target_mnc;         /* targetPlmn */
    char *target_nf_set_id;
    int num_of_requester_snssai;
    ogs_s_nssai_t requester_snssai[OGS_SBI_OAUTH2_MAX_SNSSAI];
    int num_of_target_snssai;
    ogs_s_nssai_t target_snssai[OGS_SBI_OAUTH2_MAX_SNSSAI];
    char *requester_fqdn;
} ogs_sbi_oauth2_token_req_t;

/* The application/x-www-form-urlencoded body of the request (NOTE 1 of table 6.3.5.2.2-1: key/value pairs, not a JSON object) */
char *ogs_sbi_oauth2_token_req_build(const ogs_sbi_oauth2_token_req_t *req);
/* OGS_OK, or OGS_ERROR when the body is not a form; mandatory members are checked by the NRF, not here */
int ogs_sbi_oauth2_token_req_parse(const char *body, ogs_sbi_oauth2_token_req_t *req);
void ogs_sbi_oauth2_token_req_clear(ogs_sbi_oauth2_token_req_t *req);

/* AccessTokenRsp as JSON; expires_in < 0 leaves it out, scope NULL leaves it out */
char *ogs_sbi_oauth2_token_rsp_build(const char *access_token, int expires_in, const char *scope);
int ogs_sbi_oauth2_token_rsp_parse(
        const char *json, char **access_token, int *expires_in, char **scope);
/* AccessTokenErr as JSON ("error" is one of invalid_request, invalid_client, invalid_grant, unauthorized_client,
 * unsupported_grant_type, invalid_scope) */
char *ogs_sbi_oauth2_token_err_build(const char *error, const char *error_description);
int ogs_sbi_oauth2_token_err_parse(const char *json, char **error, char **error_description);

/* RetrieveKeyReq / RetrieveKeyRsp (TS 29.510 clauses 6.3.5.2.7 and 6.3.5.2.8) */
char *ogs_sbi_oauth2_retrieve_key_req_build(const char *issuer, const char *kid);
int ogs_sbi_oauth2_retrieve_key_req_parse(const char *json, char **issuer, char **kid);
char *ogs_sbi_oauth2_retrieve_key_rsp_build(const char *raw_public_key);
int ogs_sbi_oauth2_retrieve_key_rsp_parse(const char *json, char **raw_public_key);

/* The members of AccessTokenReq from a JSON body (TS 29.510 clause 6.3.3.2.2: the JSON format is supported as well) */
int ogs_sbi_oauth2_token_req_parse_json(const char *json, ogs_sbi_oauth2_token_req_t *req);

/* The value of a header field of a request or response, whatever the case of its name; NULL if absent */
const char *ogs_sbi_oauth2_header_get(ogs_hash_t *headers, const char *name);
/*
 * OGS_SBI_OAUTH2_RESOURCE_TOKEN or OGS_SBI_OAUTH2_RESOURCE_RETRIEVE_KEY if the URI of the request is the one of the token
 * endpoint or of the Retrieve Key Request custom operation ({nrfApiRoot}/oauth2/token, {nrfApiRoot}/oauth2/retrieve-key),
 * NULL for any other request.
 */
const char *ogs_sbi_oauth2_request_resource(const ogs_sbi_request_t *request);

/* ---------------------------------------------------------------- configuration */

typedef struct ogs_sbi_oauth2_config_s {
    /* nrf.oauth2: the authorization server */
    bool enabled;
    const char *private_key;        /* PEM file of the signing key (P-256) */
    const char *public_key;         /* PEM file of the public key or certificate, for retrieve-key; derived from private_key if absent */
    const char *kid;
    int token_lifetime;             /* seconds, OGS_SBI_OAUTH2_DEFAULT_LIFETIME if absent */
    bool require_requester_info;    /* policy: refuse with 403 MISSING_PARAMETER a request that lacks the information that the profile of the producer needs */
    /* <nf>.oauth2: the resource server */
    bool require_token;             /* reject a request without a valid token */
    bool require_resource_scopes;   /* policy: a request to an operation that has a resource level scope needs that scope as well as the service name */
    const char *issuer;             /* NF instance id of the NRF that may issue the tokens of this NF */
    const char *issuer_public_key;  /* PEM file of the public key (or certificate) of that NRF */
    /* <nf>.oauth2: the client */
    bool use_token;                 /* obtain a token before a request to another NF */
    bool token_per_instance;        /* ask for the token of the producer instance of a request, not of its NF type */
    /* <nf>.oauth2: the Client Credentials Assertion (TS 33.501 clause 13.3.8) */
    const char *client_credentials_key;     /* PEM file of the private key (P-256) that signs the assertions of this NF */
    const char *client_credentials_cert;    /* PEM file with its certificate and then the chain up to (not with) the trust anchor */
    int client_credentials_lifetime;        /* seconds an assertion is valid, OGS_SBI_OAUTH2_CCA_DEFAULT_LIFETIME if absent */
    const char *client_credentials_trust_anchors;   /* PEM file with the certificates of the trust anchors of the assertions received */
} ogs_sbi_oauth2_config_t;

ogs_sbi_oauth2_config_t *ogs_sbi_oauth2_config(void);
/* Reads the members of an "oauth2" mapping (called by ogs_sbi_context_parse_config) */
int ogs_sbi_oauth2_parse_config(ogs_yaml_iter_t *oauth2_iter);
/* The keys named by the configuration, loaded on first use; NULL if none is configured or the file is not usable */
ogs_sbi_oauth2_key_t *ogs_sbi_oauth2_signing_key(void);
ogs_sbi_oauth2_key_t *ogs_sbi_oauth2_issuer_key(void);
void ogs_sbi_oauth2_final(void);

/* ---------------------------------------------------------------- the NF service producer (TS 29.500 clause 6.7.3) */

typedef struct ogs_sbi_oauth2_check_s {
    const char *own_nf_instance_id;
    OpenAPI_nf_type_e own_nf_type;
    const char *service_name;       /* the service the request is for: the scope the token has to carry */
    const char *operation_scope;    /* the resource level scope of the operation, if the NF requires it as well; NULL: only the service name */
    const char *realm;              /* the URI of the service (API URI) for which the access failed */
    const char *issuer;             /* the NF instance id the iss claim has to carry; NULL: not checked */
    ogs_sbi_oauth2_key_t *key;      /* the public key of the issuer */
    int64_t now;                    /* seconds since the epoch */
    int num_of_own_snssai;          /* the S-NSSAIs this NF serves; checked only if the token lists some */
    ogs_s_nssai_t own_snssai[OGS_SBI_OAUTH2_MAX_SNSSAI];
} ogs_sbi_oauth2_check_t;

typedef struct ogs_sbi_oauth2_result_s {
    int status;                     /* 0: the request is allowed; 401 or 403 otherwise */
    char *www_authenticate;         /* the WWW-Authenticate header field value, if any */
    const char *cause;              /* ProblemDetails cause (ACCESS_TOKEN_CLAIM_MISSING / _MISMATCH), if any */
    char *invalid_param;            /* the claim names for invalidParams, if any */
    char *detail;                   /* the reason, for the log and the ProblemDetails */
    ogs_sbi_oauth2_claims_t claims; /* the verified claims when status is 0 */
} ogs_sbi_oauth2_result_t;

/* authorization is the value of the Authorization header field of the request, or NULL */
void ogs_sbi_oauth2_check_request(
        const ogs_sbi_oauth2_check_t *check, const char *authorization, ogs_sbi_oauth2_result_t *result);
void ogs_sbi_oauth2_result_clear(ogs_sbi_oauth2_result_t *result);

/*
 * Whether a request is one for an API that an access token protects, and for which service and API version: the first two path
 * segments are the name of a service (a ServiceName of TS 29.510 clause 6.1.6.3.11) and the API version. Not protected are the
 * services of the NRF (Nnrf_NFManagement, Nnrf_NFDiscovery), the notify operations (a resource named like "...notify": OAuth 2.0
 * is not used for them) and what is no service (the callbacks of Namf and Nsmf, the Nnrf_AccessToken endpoints).
 */
bool ogs_sbi_oauth2_request_service(
        const ogs_sbi_request_t *request, char *service, size_t service_size, char *version, size_t version_size);
/*
 * The NF instance id and the NF type that the audience of a token for the service has to name: the NF instance of the process, or
 * the collocated NF instance (the MB-SMF of an SMF process) that offers the service.
 */
void ogs_sbi_oauth2_own_identity(const char *service, const char **nf_instance_id, OpenAPI_nf_type_e *nf_type);
/* The 401 or 403 response of TS 29.500 clause 6.7.3 for a rejected request (the challenge, and the ProblemDetails if there is a cause) */
ogs_sbi_response_t *ogs_sbi_oauth2_build_rejection(const ogs_sbi_oauth2_result_t *result);
/*
 * The check of a request at the NF service producer, with the NRF key and issuer of the configuration: NULL when the request may
 * go on (it needs no token, or it carries a valid one), otherwise the response that rejects it. api_root is the scheme and the
 * authority of the server that received it (the realm of the challenge is {api_root}/{service}/{version}). An NF that is set
 * to require a token and has no key to check one with rejects every request that a token protects.
 */
ogs_sbi_response_t *ogs_sbi_oauth2_server_check(
        const ogs_sbi_request_t *request, const char *api_root,
        const char *own_nf_instance_id, OpenAPI_nf_type_e own_nf_type, int64_t now);
/*
 * Called by ogs_sbi_server_handler() for each request when the NF requires a token: answers a request that the check rejects on
 * its stream (data is the stream id handed to the server callback) and returns true, so the request is not queued.
 */
bool ogs_sbi_oauth2_server_reject(ogs_sbi_request_t *request, void *data);

/* ---------------------------------------------------------------- Client Credentials Assertion (TS 33.501 clause 13.3.8) */

/*
 * The assertion of this NF for a receiver of the NF type: a JWS (ES256) with the claims sub (the NF instance ID of this NF), iat, exp
 * and aud (the NF type), whose header carries the certificate chain in x5c. NULL when the NF has no key and certificate for it
 * (oauth2.client_credentials_key and oauth2.client_credentials_cert). An assertion is made again when it is about to expire.
 */
char *ogs_sbi_oauth2_cca_build(OpenAPI_nf_type_e audience, int64_t now);
/* Adds 3gpp-Sbi-Client-Credentials to a request that the NF sends, when the NF has an assertion to give; the audience is the NF type of its receiver */
void ogs_sbi_oauth2_cca_add_header(ogs_sbi_request_t *request, OpenAPI_nf_type_e audience, int64_t now);
/* The NF type of the receiver of a request: the NF type of the service of its URI, or NRF for the endpoints of the NRF; NULL when unknown */
OpenAPI_nf_type_e ogs_sbi_oauth2_cca_audience(const ogs_sbi_request_t *request);
/*
 * OGS_OK when the assertion verifies: its certificate chain (x5c) leads to a trust anchor of the file, the signature of the JWS
 * verifies with the key of the certificate, the expiration time has not passed, the audience is the NF type of the receiver, and the
 * subject is the NF instance ID that the subjectAltName of the certificate has as a URI-ID. *subject is the subject then (to be freed).
 * A receiver without a file of trust anchors verifies nothing: OGS_ERROR.
 */
int ogs_sbi_oauth2_cca_verify(
        const char *cca, const char *trust_anchors_file, OpenAPI_nf_type_e own_nf_type, int64_t now, char **subject);
/*
 * The check of the Client Credentials Assertions of a request at its receiver: NULL when the request has none, or all verify
 * and match the claims of its access token; otherwise the 403 response with the cause CCA_VERIFICATION_FAILURE,
 * SOURCE_NF_CCA_VERIFICATION_FAILURE, TOKEN_CCA_MISMATCH or TOKEN_SOURCE_NF_CCA_MISMATCH. A notification is not touched (the
 * consumer of a notification is not the NF service producer the assertion is for).
 */
ogs_sbi_response_t *ogs_sbi_oauth2_cca_check(
        const ogs_sbi_request_t *request, OpenAPI_nf_type_e own_nf_type, int64_t now);
/* Called by ogs_sbi_server_handler() for each request: answers the request that the check rejects on its stream and returns true */
bool ogs_sbi_oauth2_cca_reject(ogs_sbi_request_t *request, void *data);

/* ---------------------------------------------------------------- the NF service consumer */

/*
 * The Access Token Request of this NF (TS 29.510 clause 5.4.2.2.1): POST, application/x-www-form-urlencoded, the NF instance id,
 * the NF type and the PLMN ID of this NF, the NF type of the producers and the scope (a service name); no Authorization header.
 * The URI is left for the sender: {nrfApiRoot}/oauth2/token.
 */
ogs_sbi_request_t *ogs_sbi_oauth2_build_token_request(OpenAPI_nf_type_e target_nf_type, const char *scope);
/* The same for a specific producer instance: its NF Instance Id and the consumer's, the scope; no NF type of either */
ogs_sbi_request_t *ogs_sbi_oauth2_build_token_request_instance(const char *target_nf_instance_id, const char *scope);
/*
 * The NF type of the producers and the scope (the service name) of the token that a request to an API needs; false for a request
 * that no token protects (the same ones that ogs_sbi_oauth2_request_service() leaves out) and for a service whose NF type is not known.
 */
bool ogs_sbi_oauth2_request_needs_token(
        const ogs_sbi_request_t *request, OpenAPI_nf_type_e *target_nf_type, char *scope, size_t scope_size);
/*
 * Sends a request to the API of a service with an access token: from the cache, or after a token request to the NRF, which holds
 * a copy of the request until the token is there. Called by ogs_sbi_client_send_request() when the NF uses tokens. Returns false
 * when the caller has to send the request as it is (it needs no token, or has one, or there is no NRF to ask); otherwise true, with
 * *rc telling whether the request was sent or held. The answer of a producer that challenges the token drops the token from the cache.
 */
bool ogs_sbi_oauth2_consumer_send(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data, bool *rc);

/* The token cache of the consumer: one token per (target NF type, scope) */
const char *ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_e target_nf_type, const char *scope, int64_t now);
void ogs_sbi_oauth2_cache_put(
        OpenAPI_nf_type_e target_nf_type, const char *scope, const char *token, int expires_in, int64_t now);
void ogs_sbi_oauth2_cache_remove(OpenAPI_nf_type_e target_nf_type, const char *scope);
/* The token of one producer instance (a token request with targetNfInstanceId): one per (instance, scope), apart from those of the NF types */
const char *ogs_sbi_oauth2_cache_get_instance(const char *target_nf_instance_id, const char *scope, int64_t now);
void ogs_sbi_oauth2_cache_put_instance(
        const char *target_nf_instance_id, const char *scope, const char *token, int expires_in, int64_t now);
void ogs_sbi_oauth2_cache_remove_instance(const char *target_nf_instance_id, const char *scope);
void ogs_sbi_oauth2_cache_clear(void);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_OAUTH2_H */
