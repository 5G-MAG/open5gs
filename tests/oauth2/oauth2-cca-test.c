/*
 * Test of the Client Credentials Assertion (CCA) of lib/sbi/oauth2.c: the assertion that an NF service consumer builds and signs,
 * its verification at the receiving NF (the certificate chain to a trust anchor, the signature, the expiration time, the audience
 * and the subject against the certificate), the 403 answers with the four causes, and the header on the requests of the consumer.
 *
 * Self-contained (its own main): `meson test oauth2-cca`. The keys and the certificates are generated here, nothing secret is
 * checked in.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"

#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_STR(expected, actual) do { \
    const char *a_ = (actual); \
    checks++; \
    if (!a_ || strcmp((expected), a_) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", \
                __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
} while (0)

#define SELF_ID "0a1b2c3d-0000-4000-8000-000000000001"
#define OTHER_ID "0a1b2c3d-0000-4000-8000-000000000002"
#define SOURCE_ID "0a1b2c3d-0000-4000-8000-000000000003"
#define NRF_ID "0a1b2c3d-0000-4000-8000-0000000000ff"

static char dir[] = "/tmp/oauth2-cca-test-XXXXXX";
static char *ca_file, *other_ca_file, *leaf_file, *leaf_key_file, *wrong_subject_file, *expired_file;
static char *nrf_pub_file;
static ogs_sbi_oauth2_key_t *nrf_key;
static long serial = 1;

static EVP_PKEY *gen_key(void)
{
    EVP_PKEY *key = EVP_EC_gen("P-256");

    ogs_assert(key);
    return key;
}

/* A certificate of the key signed by the issuer (self-signed without an issuer) with the NF instance ID as its URI-ID */
static X509 *make_cert(EVP_PKEY *key, X509 *issuer, EVP_PKEY *issuer_key, const char *cn, const char *nf_instance_id,
        long not_before, long not_after, bool is_ca)
{
    X509 *x = X509_new();
    X509V3_CTX ctx;
    X509_EXTENSION *ext;
    X509_NAME *name;

    ogs_assert(x);
    X509_set_version(x, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(x), serial++);
    X509_gmtime_adj(X509_getm_notBefore(x), not_before);
    X509_gmtime_adj(X509_getm_notAfter(x), not_after);
    X509_set_pubkey(x, key);
    name = X509_get_subject_name(x);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const unsigned char *)cn, -1, -1, 0);
    X509_set_issuer_name(x, issuer ? X509_get_subject_name(issuer) : name);

    X509V3_set_ctx_nodb(&ctx);
    X509V3_set_ctx(&ctx, issuer ? issuer : x, x, NULL, NULL, 0);
    ext = X509V3_EXT_conf_nid(NULL, &ctx, NID_basic_constraints, is_ca ? "critical,CA:TRUE" : "critical,CA:FALSE");
    ogs_assert(ext);
    X509_add_ext(x, ext, -1);
    X509_EXTENSION_free(ext);
    if (nf_instance_id) {
        char *san = ogs_msprintf("URI:urn:uuid:%s", nf_instance_id);

        ext = X509V3_EXT_conf_nid(NULL, &ctx, NID_subject_alt_name, san);
        ogs_free(san);
        ogs_assert(ext);
        X509_add_ext(x, ext, -1);
        X509_EXTENSION_free(ext);
    }
    ogs_assert(X509_sign(x, issuer_key ? issuer_key : key, EVP_sha256()) > 0);
    return x;
}

static char *write_pem(const char *name, X509 *cert, EVP_PKEY *key)
{
    char *path = ogs_msprintf("%s/%s", dir, name);
    FILE *fp = fopen(path, "w");

    ogs_assert(fp);
    if (cert) PEM_write_X509(fp, cert);
    if (key) PEM_write_PrivateKey(fp, key, NULL, NULL, 0, NULL, NULL);
    fclose(fp);
    return path;
}

static int setup(void)
{
    char path[96];
    const char *argv[] = { "oauth2-cca", "-c", path, NULL };
    FILE *fp;
    EVP_PKEY *ca_key = gen_key(), *other_key = gen_key(), *leaf_key = gen_key(), *wrong_key = gen_key(), *expired_key = gen_key();
    EVP_PKEY *nrf = gen_key();
    X509 *ca, *other_ca, *leaf, *wrong, *expired;
    ogs_sbi_oauth2_config_t *config;

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/amf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs("logger:\n  level: error\nglobal:\n  max:\n    ue: 1024\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    if (ogs_app_parse_local_conf("amf") != OGS_OK) return OGS_ERROR;
    ogs_sbi_context_init(OpenAPI_nf_type_AMF);
    ogs_sbi_nf_instance_set_id(ogs_sbi_self()->nf_instance, (char *)SELF_ID);

    ca = make_cert(ca_key, NULL, NULL, "ca", NULL, -3600, 3600 * 24, true);
    other_ca = make_cert(other_key, NULL, NULL, "other ca", NULL, -3600, 3600 * 24, true);
    leaf = make_cert(leaf_key, ca, ca_key, "amf", SELF_ID, -3600, 3600 * 24, false);
    wrong = make_cert(wrong_key, ca, ca_key, "amf wrong subject", OTHER_ID, -3600, 3600 * 24, false);
    expired = make_cert(expired_key, ca, ca_key, "amf expired", SELF_ID, -7200, -3600, false);
    ca_file = write_pem("ca.pem", ca, NULL);
    other_ca_file = write_pem("other-ca.pem", other_ca, NULL);
    leaf_file = write_pem("leaf.pem", leaf, NULL);
    leaf_key_file = write_pem("leaf-key.pem", NULL, leaf_key);
    wrong_subject_file = write_pem("wrong.pem", wrong, NULL);
    expired_file = write_pem("expired.pem", expired, NULL);

    /* the signing keys of the other two certificates, for the cases that build their own assertion */
    write_pem("wrong-key.pem", NULL, wrong_key);
    write_pem("expired-key.pem", NULL, expired_key);

    /* the NRF: an access token that this NF checks with its public key */
    nrf_pub_file = ogs_msprintf("%s/nrf.pub.pem", dir);
    fp = fopen(nrf_pub_file, "w");
    if (!fp) return OGS_ERROR;
    PEM_write_PUBKEY(fp, nrf);
    fclose(fp);
    {
        char *nrf_key_file = write_pem("nrf.pem", NULL, nrf);

        nrf_key = ogs_sbi_oauth2_key_load_private(nrf_key_file);
        ogs_free(nrf_key_file);
    }
    if (!nrf_key) return OGS_ERROR;

    config = ogs_sbi_oauth2_config();
    config->client_credentials_key = leaf_key_file;
    config->client_credentials_cert = leaf_file;
    config->client_credentials_lifetime = 300;
    config->client_credentials_trust_anchors = ca_file;
    config->issuer = NRF_ID;
    config->issuer_public_key = nrf_pub_file;

    X509_free(ca); X509_free(other_ca); X509_free(leaf); X509_free(wrong); X509_free(expired);
    EVP_PKEY_free(ca_key); EVP_PKEY_free(other_key); EVP_PKEY_free(leaf_key); EVP_PKEY_free(wrong_key);
    EVP_PKEY_free(expired_key); EVP_PKEY_free(nrf);
    return OGS_OK;
}

static char *problem_cause(ogs_sbi_response_t *response)
{
    cJSON *json = response && response->http.content ? cJSON_Parse(response->http.content) : NULL;
    cJSON *cause = json ? cJSON_GetObjectItemCaseSensitive(json, "cause") : NULL;
    char *text = cause && cJSON_IsString(cause) ? ogs_strdup(cause->valuestring) : NULL;

    if (json) cJSON_Delete(json);
    return text;
}

static ogs_sbi_request_t *request_with(const char *cca, const char *source_cca, const char *token)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    request->h.method = ogs_strdup("GET");
    request->h.uri = ogs_strdup("/nudm-sdm/v2/imsi-001010000000001/nssai");
    if (cca) ogs_sbi_header_set(request->http.headers, "3gpp-Sbi-Client-Credentials", cca);
    if (source_cca) ogs_sbi_header_set(request->http.headers, "3gpp-Sbi-Source-NF-Client-Credentials", source_cca);
    if (token) {
        char *value = ogs_msprintf("Bearer %s", token);

        ogs_sbi_header_set(request->http.headers, "Authorization", value);
        ogs_free(value);
    }
    return request;
}

static char *token_of(const char *sub, const char *source)
{
    ogs_sbi_oauth2_claims_t claims;
    char *payload, *token;

    memset(&claims, 0, sizeof(claims));
    claims.iss = (char *)NRF_ID;
    claims.sub = (char *)sub;
    claims.is_aud = true;
    claims.aud_nf_type = OpenAPI_nf_type_AMF;
    claims.scope = (char *)"nudm-sdm";
    claims.exp = (int64_t)time(NULL) + 600;
    claims.source_nf_instance_id = (char *)source;
    payload = ogs_sbi_oauth2_claims_build(&claims);
    token = ogs_sbi_oauth2_jws_sign(nrf_key, NULL, payload);
    ogs_free(payload);
    return token;
}

/* The response of a check as the status and the cause; NULL for no response */
static void expect_rejection(ogs_sbi_response_t *response, const char *cause)
{
    char *got;

    CHECK(response != NULL);
    if (!response) return;
    CHECK(response->status == 403);
    got = problem_cause(response);
    CHECK_STR(cause, got);
    if (got) ogs_free(got);
    ogs_sbi_response_free(response);
}

/*
 * TS 33.501 V19.7.0 clause 13.3.8.2: “CCAs shall be JSON Web Tokens as described in RFC 7519 [44] and are secured with digital signatures based on JSON Web Signature (JWS) as described in RFC 7515 [45].”
 * TS 33.501 V19.7.0 clause 13.3.8.2: “- the NF instance ID of the NF Service Consumer (subject);”
 * TS 33.501 V19.7.0 clause 13.3.8.2: “- A timestamp (iat) and an expiration time (exp), and”
 * TS 33.501 V19.7.0 clause 13.3.8.2: “- The NF type of the expected audience (audience), i.e. the type "NRF" and/or the NF type of the NF Service Producer.”
 * TS 33.501 V19.7.0 clause 13.3.8.2: “- the X.509 Certificate Chain (x5c) include the X.509 public key certificate or certificate chain used for signing the client authentication assertion.”
 */
static void test_the_consumer_builds_the_assertion(void)
{
    int64_t now = (int64_t)time(NULL);
    char *cca = ogs_sbi_oauth2_cca_build(OpenAPI_nf_type_UDM, now), *again;
    const char *dot;
    char *header_b64, *payload_b64;
    uint8_t *raw;
    size_t length = 0;
    cJSON *json;

    CHECK(cca != NULL);
    if (!cca) return;
    dot = strchr(cca, '.');
    CHECK(dot != NULL);
    header_b64 = ogs_strndup(cca, (size_t)(dot - cca));
    raw = ogs_sbi_oauth2_base64url_decode(header_b64, &length);
    json = raw ? cJSON_Parse((const char *)raw) : NULL;
    CHECK(json != NULL);
    if (json) {
        CHECK_STR("ES256", cJSON_GetObjectItemCaseSensitive(json, "alg")->valuestring);
        CHECK(cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(json, "x5c")));
        cJSON_Delete(json);
    }
    ogs_free(raw);
    ogs_free(header_b64);

    payload_b64 = ogs_strndup(dot + 1, (size_t)(strchr(dot + 1, '.') - dot - 1));
    raw = ogs_sbi_oauth2_base64url_decode(payload_b64, &length);
    json = raw ? cJSON_Parse((const char *)raw) : NULL;
    CHECK(json != NULL);
    if (json) {
        CHECK_STR(SELF_ID, cJSON_GetObjectItemCaseSensitive(json, "sub")->valuestring);
        CHECK_STR("UDM", cJSON_GetObjectItemCaseSensitive(json, "aud")->valuestring);
        CHECK((int64_t)cJSON_GetObjectItemCaseSensitive(json, "iat")->valuedouble == now);
        CHECK((int64_t)cJSON_GetObjectItemCaseSensitive(json, "exp")->valuedouble == now + 300);
        cJSON_Delete(json);
    }
    ogs_free(raw);
    ogs_free(payload_b64);

    /* the assertion is kept for the next request to the same audience, and made again for another */
    again = ogs_sbi_oauth2_cca_build(OpenAPI_nf_type_UDM, now + 1);
    CHECK(again != NULL && strcmp(again, cca) == 0);
    if (again) ogs_free(again);
    again = ogs_sbi_oauth2_cca_build(OpenAPI_nf_type_PCF, now);
    CHECK(again != NULL && strcmp(again, cca) != 0);
    if (again) ogs_free(again);
    /* and made again when it is about to expire */
    again = ogs_sbi_oauth2_cca_build(OpenAPI_nf_type_UDM, now + 295);
    CHECK(again != NULL && strcmp(again, cca) != 0);
    if (again) ogs_free(again);
    ogs_free(cca);
}

/*
 * TS 33.501 V19.7.0 clause 13.3.8.3: “It validates the signature of the JWS as described in RFC 7515 [45].”
 * TS 33.501 V19.7.0 clause 13.3.8.3: “If the receiving node is the NF Service Producer, the NF Service Producer validates the expiration time and it may validate the timestamp.”
 * TS 33.501 V19.7.0 clause 13.3.8.3: “It checks that the audience claim in the the CCA matches its own type.”
 * TS 33.501 V19.7.0 clause 13.3.8.3: “It verifies that the NF instance ID of the NFc in the CCA matches the NF instance ID in the public key certificate used for signing the CCA.”
 */
static void test_the_receiver_verifies_the_assertion(void)
{
    int64_t now = (int64_t)time(NULL);
    char *cca = ogs_sbi_oauth2_cca_build(OpenAPI_nf_type_UDM, now), *subject = NULL, *tampered;
    ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();
    char *dot1, *dot2;

    CHECK(cca != NULL);
    if (!cca) return;

    CHECK(ogs_sbi_oauth2_cca_verify(cca, ca_file, OpenAPI_nf_type_UDM, now, &subject) == OGS_OK);
    CHECK_STR(SELF_ID, subject);
    if (subject) ogs_free(subject);
    subject = NULL;

    /* the audience is the NF type of the receiver */
    CHECK(ogs_sbi_oauth2_cca_verify(cca, ca_file, OpenAPI_nf_type_PCF, now, &subject) == OGS_ERROR);
    CHECK(subject == NULL);

    /* the expiration time has passed (this assertion is the one of the previous test, kept: made at now + 295, it expires at now + 595) */
    CHECK(ogs_sbi_oauth2_cca_verify(cca, ca_file, OpenAPI_nf_type_UDM, now + 596, &subject) == OGS_ERROR);

    /* the certificate does not lead to a trust anchor of the file, and no file is no way to verify */
    CHECK(ogs_sbi_oauth2_cca_verify(cca, other_ca_file, OpenAPI_nf_type_UDM, now, &subject) == OGS_ERROR);
    CHECK(ogs_sbi_oauth2_cca_verify(cca, NULL, OpenAPI_nf_type_UDM, now, &subject) == OGS_ERROR);
    CHECK(ogs_sbi_oauth2_cca_verify(cca, "/nonexistent/anchors.pem", OpenAPI_nf_type_UDM, now, &subject) == OGS_ERROR);

    /* the signature does not verify when the claims are changed */
    tampered = ogs_strdup(cca);
    dot1 = strchr(tampered, '.');
    dot2 = strchr(dot1 + 1, '.');
    dot1[3] = dot1[3] == 'A' ? 'B' : 'A';
    CHECK(dot2 > dot1);
    CHECK(ogs_sbi_oauth2_cca_verify(tampered, ca_file, OpenAPI_nf_type_UDM, now, &subject) == OGS_ERROR);
    ogs_free(tampered);

    /* not a JWS, no certificate chain, and an unsigned token */
    CHECK(ogs_sbi_oauth2_cca_verify("not a jws", ca_file, OpenAPI_nf_type_UDM, now, &subject) == OGS_ERROR);
    {
        char *header = ogs_sbi_oauth2_base64url_encode("{\"alg\":\"ES256\"}", 15);
        char *payload = ogs_sbi_oauth2_base64url_encode("{\"sub\":\"x\"}", 11);
        char *no_x5c = ogs_msprintf("%s.%s.AAAA", header, payload);

        CHECK(ogs_sbi_oauth2_cca_verify(no_x5c, ca_file, OpenAPI_nf_type_UDM, now, &subject) == OGS_ERROR);
        ogs_free(no_x5c);
        ogs_free(header);
        ogs_free(payload);
    }

    /* the NF instance ID of the subject is not the one of the certificate */
    config->client_credentials_cert = wrong_subject_file;
    {
        /* a new key for the wrong certificate: the assertion is signed with the key of that certificate */
        char *key_path = ogs_msprintf("%s/wrong-key.pem", dir);
        const char *saved_key = config->client_credentials_key;
        char *wrong;

        ogs_sbi_oauth2_final();
        config = ogs_sbi_oauth2_config();
        config->client_credentials_key = key_path;
        config->client_credentials_cert = wrong_subject_file;
        config->client_credentials_lifetime = 300;
        config->client_credentials_trust_anchors = ca_file;
        config->issuer = NRF_ID;
        config->issuer_public_key = nrf_pub_file;
        wrong = ogs_sbi_oauth2_cca_build(OpenAPI_nf_type_UDM, now);
        CHECK(wrong != NULL);
        if (wrong) {
            CHECK(ogs_sbi_oauth2_cca_verify(wrong, ca_file, OpenAPI_nf_type_UDM, now, &subject) == OGS_ERROR);
            ogs_free(wrong);
        }

        /* a certificate that has expired */
        ogs_free(key_path);
        key_path = ogs_msprintf("%s/expired-key.pem", dir);
        ogs_sbi_oauth2_final();
        config = ogs_sbi_oauth2_config();
        config->client_credentials_key = key_path;
        config->client_credentials_cert = expired_file;
        config->client_credentials_lifetime = 300;
        config->client_credentials_trust_anchors = ca_file;
        config->issuer = NRF_ID;
        config->issuer_public_key = nrf_pub_file;
        wrong = ogs_sbi_oauth2_cca_build(OpenAPI_nf_type_UDM, now);
        CHECK(wrong != NULL);
        if (wrong) {
            CHECK(ogs_sbi_oauth2_cca_verify(wrong, ca_file, OpenAPI_nf_type_UDM, now, &subject) == OGS_ERROR);
            ogs_free(wrong);
        }
        ogs_free(key_path);
        ogs_sbi_oauth2_final();
        config = ogs_sbi_oauth2_config();
        config->client_credentials_key = saved_key;
        config->client_credentials_cert = leaf_file;
        config->client_credentials_lifetime = 300;
        config->client_credentials_trust_anchors = ca_file;
        config->issuer = NRF_ID;
        config->issuer_public_key = nrf_pub_file;
    }
    ogs_free(cca);
}

/*
 * TS 29.500 V19.7.1 clause 6.7.5.2: “If the verification of the 3gpp-Sbi-Client-Credentials fails at the receiving entity (e.g. NRF or NF service producer), a "403 Forbidden" response shall be returned with the cause attribute set to "CCA_VERIFICATION_FAILURE".”
 * TS 29.500 V19.7.1 clause 6.7.5.2: “If the verification of the 3gpp-Sbi-Source-NF-Client-Credentials fails at the receiving entity (e.g. NRF or NF service producer), a "403 Forbidden" response shall be returned with the cause attribute set to "SOURCE_NF_CCA_VERIFICATION_FAILURE".”
 * TS 29.500 V19.7.1 clause 6.7.5.2: “If the subject claim (i.e., the NF Instance Id of the NF Service Consumer) in the access token does not match the subject claim in the 3gpp-Sbi-Client-Credentials at the receiving entity (e.g. NRF or NF service producer), a "403 Forbidden" response shall be returned with the cause attribute set to "TOKEN_CCA_MISMATCH".”
 * TS 29.500 V19.7.1 clause 6.7.5.2: “If the sourceNfInstanceId claim (i.e., the NF Instance Id of the Source NF Instance) in the access token does not match the subject claim in the 3gpp-Sbi-Source-NF-Client-Credentials at the receiving entity (e.g. NRF or NF service producer), a "403 Forbidden" response shall be returned with the cause attribute set to "TOKEN_SOURCE_NF_CCA_MISMATCH ".”
 * TS 29.500 V19.7.1 clause 6.7.3: “For the notify operation of subscribe/notify semantics service operations, in this release of this specification OAuth 2.0 access token is not used.”
 */
static void test_the_receiver_answers_403_with_the_cause(void)
{
    int64_t now = (int64_t)time(NULL);
    char *cca = ogs_sbi_oauth2_cca_build(OpenAPI_nf_type_UDM, now);
    char *own_token, *other_token, *source_token, *bad;
    ogs_sbi_request_t *request;

    CHECK(cca != NULL);
    if (!cca) return;

    /* no assertion: nothing to refuse */
    request = request_with(NULL, NULL, NULL);
    CHECK(ogs_sbi_oauth2_cca_check(request, OpenAPI_nf_type_UDM, now) == NULL);
    ogs_sbi_request_free(request);

    /* an assertion that holds, with and without an access token of the same subject */
    own_token = token_of(SELF_ID, NULL);
    request = request_with(cca, NULL, NULL);
    CHECK(ogs_sbi_oauth2_cca_check(request, OpenAPI_nf_type_UDM, now) == NULL);
    ogs_sbi_request_free(request);
    request = request_with(cca, NULL, own_token);
    CHECK(ogs_sbi_oauth2_cca_check(request, OpenAPI_nf_type_UDM, now) == NULL);
    ogs_sbi_request_free(request);

    /* an assertion that does not verify */
    bad = ogs_strdup(cca);
    strchr(bad, '.')[3] ^= 1;
    request = request_with(bad, NULL, NULL);
    expect_rejection(ogs_sbi_oauth2_cca_check(request, OpenAPI_nf_type_UDM, now), "CCA_VERIFICATION_FAILURE");
    ogs_sbi_request_free(request);
    /* for another NF type than the audience */
    request = request_with(cca, NULL, NULL);
    expect_rejection(ogs_sbi_oauth2_cca_check(request, OpenAPI_nf_type_SMF, now), "CCA_VERIFICATION_FAILURE");
    ogs_sbi_request_free(request);

    /* the assertion of the source NF that an SCP adds does not verify */
    request = request_with(cca, bad, NULL);
    expect_rejection(ogs_sbi_oauth2_cca_check(request, OpenAPI_nf_type_UDM, now), "SOURCE_NF_CCA_VERIFICATION_FAILURE");
    ogs_sbi_request_free(request);
    ogs_free(bad);

    /* the subject of the access token is not the one of the assertion */
    other_token = token_of(OTHER_ID, NULL);
    request = request_with(cca, NULL, other_token);
    expect_rejection(ogs_sbi_oauth2_cca_check(request, OpenAPI_nf_type_UDM, now), "TOKEN_CCA_MISMATCH");
    ogs_sbi_request_free(request);

    /* the sourceNfInstanceId of the access token is not the subject of the assertion of the source NF */
    source_token = token_of(SELF_ID, SOURCE_ID);
    request = request_with(cca, cca, source_token);
    expect_rejection(ogs_sbi_oauth2_cca_check(request, OpenAPI_nf_type_UDM, now), "TOKEN_SOURCE_NF_CCA_MISMATCH");
    ogs_sbi_request_free(request);
    /* and when it is: the source NF here is this NF itself */
    ogs_free(source_token);
    source_token = token_of(SELF_ID, SELF_ID);
    request = request_with(cca, cca, source_token);
    CHECK(ogs_sbi_oauth2_cca_check(request, OpenAPI_nf_type_UDM, now) == NULL);
    ogs_sbi_request_free(request);

    /* a token that does not verify with the key of the issuer is the business of the check of the token, not of this one */
    request = request_with(cca, NULL, "not.a.token");
    CHECK(ogs_sbi_oauth2_cca_check(request, OpenAPI_nf_type_UDM, now) == NULL);
    ogs_sbi_request_free(request);

    /* a notification is not touched, whatever its assertion is */
    request = request_with("not a jws", NULL, NULL);
    ogs_sbi_header_set(request->http.headers, "3gpp-Sbi-Callback", "Nudm_SDM_Notification");
    CHECK(ogs_sbi_oauth2_cca_check(request, OpenAPI_nf_type_UDM, now) == NULL);
    ogs_sbi_request_free(request);

    ogs_free(own_token);
    ogs_free(other_token);
    ogs_free(source_token);
    ogs_free(cca);
}

/*
 * A receiver without trust anchors can verify no assertion: it answers the one that arrives as an assertion that fails.
 *
 * TS 33.501 V19.7.0 clause 13.3.8.3: “It validates the signature of the JWS as described in RFC 7515 [45].”
 */
static void test_a_receiver_without_trust_anchors_verifies_nothing(void)
{
    int64_t now = (int64_t)time(NULL);
    ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();
    const char *saved = config->client_credentials_trust_anchors;
    char *cca = ogs_sbi_oauth2_cca_build(OpenAPI_nf_type_UDM, now);
    ogs_sbi_request_t *request = request_with(cca, NULL, NULL);

    config->client_credentials_trust_anchors = NULL;
    expect_rejection(ogs_sbi_oauth2_cca_check(request, OpenAPI_nf_type_UDM, now), "CCA_VERIFICATION_FAILURE");
    config->client_credentials_trust_anchors = saved;
    ogs_sbi_request_free(request);
    ogs_free(cca);
}

/*
 * The request of the consumer carries the assertion, for the NF type of the receiver: the NF type of the service of the request,
 * and the NRF for its services and for the token endpoint.
 *
 * TS 29.500 V19.7.1 Table 5.2.3.2.1-1: “This header may be used by an NF Service Consumer to send Client Credentials Assertion to the NRF or to the NF Service Producer.”
 */
static void test_the_request_of_the_consumer_carries_the_assertion(void)
{
    int64_t now = (int64_t)time(NULL);
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    char *subject = NULL;

    request->h.method = ogs_strdup("GET");
    request->h.uri = ogs_strdup("http://127.0.0.1:7777/nudm-sdm/v2/imsi-001010000000001/nssai");
    CHECK(ogs_sbi_oauth2_cca_audience(request) == OpenAPI_nf_type_UDM);
    ogs_sbi_oauth2_cca_add_header(request, ogs_sbi_oauth2_cca_audience(request), now);
    CHECK(ogs_sbi_oauth2_header_get(request->http.headers, "3gpp-Sbi-Client-Credentials") != NULL);
    CHECK(ogs_sbi_oauth2_cca_verify(ogs_sbi_oauth2_header_get(request->http.headers, "3gpp-Sbi-Client-Credentials"),
                ca_file, OpenAPI_nf_type_UDM, now, &subject) == OGS_OK);
    CHECK_STR(SELF_ID, subject);
    if (subject) ogs_free(subject);
    ogs_sbi_request_free(request);

    request = ogs_sbi_request_new();
    request->h.uri = ogs_strdup("http://127.0.0.1:7777/nnrf-disc/v1/nf-instances?target-nf-type=UDM");
    CHECK(ogs_sbi_oauth2_cca_audience(request) == OpenAPI_nf_type_NRF);
    ogs_sbi_request_free(request);

    request = ogs_sbi_request_new();
    request->h.uri = ogs_strdup("http://127.0.0.1:7777/oauth2/token");
    CHECK(ogs_sbi_oauth2_cca_audience(request) == OpenAPI_nf_type_NRF);
    ogs_sbi_request_free(request);

    /* a notification has no receiver that an assertion is for */
    request = ogs_sbi_request_new();
    request->h.uri = ogs_strdup("http://127.0.0.1:7777/nsmf-callback/v1/sm-contexts/1/sm-context-status");
    CHECK(ogs_sbi_oauth2_cca_audience(request) == OpenAPI_nf_type_NULL);
    ogs_sbi_oauth2_cca_add_header(request, ogs_sbi_oauth2_cca_audience(request), now);
    CHECK(ogs_sbi_oauth2_header_get(request->http.headers, "3gpp-Sbi-Client-Credentials") == NULL);
    ogs_sbi_request_free(request);

    /* an NF without a key and a certificate for it sends none */
    {
        ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();
        const char *saved = config->client_credentials_key;

        config->client_credentials_key = NULL;
        request = ogs_sbi_request_new();
        request->h.uri = ogs_strdup("http://127.0.0.1:7777/nudm-sdm/v2/imsi-001010000000001/nssai");
        ogs_sbi_oauth2_cca_add_header(request, OpenAPI_nf_type_UDM, now + 1000);
        CHECK(ogs_sbi_oauth2_header_get(request->http.headers, "3gpp-Sbi-Client-Credentials") == NULL);
        ogs_sbi_request_free(request);
        config->client_credentials_key = saved;
    }
}

int main(void)
{
    char cmd[128];

    if (setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up\n");
        return 2;
    }

    test_the_consumer_builds_the_assertion();
    test_the_receiver_verifies_the_assertion();
    test_the_receiver_answers_403_with_the_cause();
    test_a_receiver_without_trust_anchors_verifies_nothing();
    test_the_request_of_the_consumer_carries_the_assertion();

    ogs_sbi_oauth2_key_free(nrf_key);
    snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
    if (system(cmd) != 0) fprintf(stderr, "cannot remove %s\n", dir);

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
