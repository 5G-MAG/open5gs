/*
 * Unit test of the OAuth 2.0 access token library of lib/sbi (lib/sbi/oauth2.c): the JWS of an access token (ES256), the claims,
 * the Nnrf_AccessToken messages, the check of a request at the NF service producer and the token cache of the NF service
 * consumer. Self-contained (its own main): it runs on its own with `meson test oauth2`.
 *
 * The keys are generated here, nothing secret is checked in.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"

#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ecdsa.h>
#include <openssl/bn.h>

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

static const char *NRF_ID = "f7a3b1f2-0000-4000-8000-000000000001";
static const char *SMF_ID = "f7a3b1f2-0000-4000-8000-000000000002";
static const char *MBSMF_ID = "f7a3b1f2-0000-4000-8000-000000000003";
static const char *REALM = "http://127.0.0.4:7777/nmbsmf-tmgi/v1";

static char dir[] = "/tmp/oauth2-test-XXXXXX";

static char *write_key_files(const char *name, bool ec_p256)
{
    EVP_PKEY *pkey = ec_p256 ? EVP_EC_gen("P-256") : EVP_EC_gen("P-384");
    char *path = ogs_msprintf("%s/%s.pem", dir, name);
    char *pub = ogs_msprintf("%s/%s.pub.pem", dir, name);
    FILE *fp;

    ogs_assert(pkey);
    fp = fopen(path, "w");
    ogs_assert(fp);
    PEM_write_PrivateKey(fp, pkey, NULL, NULL, 0, NULL, NULL);
    fclose(fp);
    fp = fopen(pub, "w");
    ogs_assert(fp);
    PEM_write_PUBKEY(fp, pkey);
    fclose(fp);
    EVP_PKEY_free(pkey);
    ogs_free(pub);
    return path;
}

static char *pub_path(const char *priv)
{
    char *p = ogs_strdup(priv);
    char *dot = strstr(p, ".pem");

    ogs_assert(dot);
    strcpy(dot, ".pub.pem");
    return p;
}

/* A token as the NRF builds it: iss the NRF, sub the consumer, aud the NF type or the instance ids of the producers */
static char *make_token(ogs_sbi_oauth2_key_t *key, const char *kid, const char *iss, const char *sub,
        OpenAPI_nf_type_e aud_type, const char *aud_id, const char *scope, int64_t exp)
{
    ogs_sbi_oauth2_claims_t claims;
    char *payload, *token;

    memset(&claims, 0, sizeof(claims));
    claims.iss = (char *)iss;
    claims.sub = (char *)sub;
    claims.is_aud = true;
    claims.aud_nf_type = aud_type;
    if (aud_id) {
        claims.aud_id[0] = (char *)aud_id;
        claims.num_of_aud_id = 1;
    }
    claims.scope = (char *)scope;
    claims.exp = exp;
    payload = ogs_sbi_oauth2_claims_build(&claims);
    token = ogs_sbi_oauth2_jws_sign(key, kid, payload);
    ogs_free(payload);
    return token;
}

/*
 * A JWS with a header of our choice and a valid ES256 signature over it, made here with OpenSSL directly: for the headers that
 * must be refused although the signature is good (so that the header check, not the signature check, refuses them).
 */
static char *forge_token(const char *priv_pem, const char *header_json, const char *payload)
{
    char *h = ogs_sbi_oauth2_base64url_encode(header_json, strlen(header_json));
    char *p = ogs_sbi_oauth2_base64url_encode(payload, strlen(payload));
    char *input = ogs_msprintf("%s.%s", h, p), *sig, *token;
    BIO *bio = BIO_new_file(priv_pem, "r");
    EVP_PKEY *pkey = PEM_read_bio_PrivateKey(bio, NULL, NULL, NULL);
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    size_t der_len = 0;
    unsigned char *der;
    const unsigned char *dp;
    ECDSA_SIG *es;
    uint8_t raw[64];

    ogs_assert(pkey && ctx);
    BIO_free(bio);
    ogs_assert(EVP_DigestSignInit(ctx, NULL, EVP_sha256(), NULL, pkey) == 1);
    ogs_assert(EVP_DigestSign(ctx, NULL, &der_len, (const unsigned char *)input, strlen(input)) == 1);
    der = ogs_malloc(der_len);
    ogs_assert(EVP_DigestSign(ctx, der, &der_len, (const unsigned char *)input, strlen(input)) == 1);
    dp = der;
    es = d2i_ECDSA_SIG(NULL, &dp, (long)der_len);
    ogs_assert(es);
    ogs_assert(BN_bn2binpad(ECDSA_SIG_get0_r(es), raw, 32) == 32);
    ogs_assert(BN_bn2binpad(ECDSA_SIG_get0_s(es), raw + 32, 32) == 32);
    ECDSA_SIG_free(es);
    ogs_free(der);
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(pkey);

    sig = ogs_sbi_oauth2_base64url_encode(raw, sizeof(raw));
    token = ogs_msprintf("%s.%s", input, sig);
    ogs_free(h);
    ogs_free(p);
    ogs_free(input);
    ogs_free(sig);
    return token;
}

static void test_base64url(void)
{
    const uint8_t data[] = { 0xfb, 0xff, 0xfe, 0x00, 0x01 };
    size_t length = 0;
    char *text = ogs_sbi_oauth2_base64url_encode(data, sizeof(data));
    uint8_t *back;

    /* RFC 7515 clause 2 and appendix C: URL-safe alphabet, no padding */
    CHECK_STR("-__-AAE", text);
    back = ogs_sbi_oauth2_base64url_decode(text, &length);
    CHECK(back && length == sizeof(data) && memcmp(back, data, length) == 0);
    if (back) ogs_free(back);
    ogs_free(text);
    CHECK(ogs_sbi_oauth2_base64url_decode("ab+/", &length) == NULL);
    CHECK(ogs_sbi_oauth2_base64url_decode("ab==", &length) == NULL);
    CHECK(ogs_sbi_oauth2_base64url_decode("a", &length) == NULL);
}

/*
 * TS 33.210 V19.3.0 clause 6.3.3.1: “The "alg" header parameter value ES256 (ECDSA using P-256 and SHA-256) shall be supported.”
 * TS 33.210 V19.3.0 clause 6.3.3.1: “The "none" "alg" header parameter value shall not be supported.”
 * TS 33.210 V19.3.0 clause 6.3.3.1: “The "jwk" header parameter shall not be supported.”
 * TS 33.210 V19.3.0 clause 6.3.3.1: “The "kid" header parameter shall be supported.”
 * TS 33.210 V19.3.0 clause 6.3.3.1: “If the "kid" header parameter is used, the end point shall check that the indicated "alg" matches the one specified by the parameters.”
 * TS 29.510 V19.8.0 clause 5.4.2.2.1: “The access token secured with a digital signature or a Message Authentication Code shall be converted to the JWS Compact Serialization encoding as a string as specified in clause 7.1 of IETF RFC 7515 [24].”
 */
static void test_jws(const char *priv, const char *other_priv, const char *p384)
{
    ogs_sbi_oauth2_key_t *key = ogs_sbi_oauth2_key_load_private(priv);
    char *pubfile = pub_path(priv), *other_pubfile = pub_path(other_priv);
    ogs_sbi_oauth2_key_t *pub = ogs_sbi_oauth2_key_load_public(pubfile);
    ogs_sbi_oauth2_key_t *other_pub = ogs_sbi_oauth2_key_load_public(other_pubfile);
    char *token, *payload = NULL, *kid = NULL, *tampered, *dot;
    const char *claims = "{\"iss\":\"x\",\"exp\":100}";

    CHECK(key && pub && other_pub);
    if (!key || !pub || !other_pub) return;

    token = ogs_sbi_oauth2_jws_sign(key, "k1", claims);
    CHECK(token != NULL);
    /* the JWS Compact Serialization: three base64url parts */
    CHECK(token && strchr(token, '.') && strrchr(token, '.') != strchr(token, '.'));
    CHECK(token && strchr(token, '=') == NULL && strchr(token, '+') == NULL && strchr(token, '/') == NULL);

    CHECK(ogs_sbi_oauth2_jws_verify(pub, NULL, token, &payload, &kid) == OGS_OK);
    CHECK_STR(claims, payload);
    CHECK_STR("k1", kid);
    if (payload) ogs_free(payload);
    if (kid) ogs_free(kid);
    payload = NULL;

    /* the "kid" is checked when one is expected */
    CHECK(ogs_sbi_oauth2_jws_verify(pub, "k1", token, &payload, NULL) == OGS_OK);
    if (payload) ogs_free(payload);
    CHECK(ogs_sbi_oauth2_jws_verify(pub, "k2", token, &payload, NULL) == OGS_ERROR && payload == NULL);

    /* another key does not verify it */
    CHECK(ogs_sbi_oauth2_jws_verify(other_pub, NULL, token, &payload, NULL) == OGS_ERROR);

    /* a payload changed after signing does not verify */
    tampered = ogs_strdup(token);
    dot = strchr(tampered, '.');
    dot[3] = dot[3] == 'A' ? 'B' : 'A';
    CHECK(ogs_sbi_oauth2_jws_verify(pub, NULL, tampered, &payload, NULL) == OGS_ERROR);
    ogs_free(tampered);

    /* a flipped bit in the signature does not verify */
    tampered = ogs_strdup(token);
    tampered[strlen(tampered) - 5] = tampered[strlen(tampered) - 5] == 'A' ? 'B' : 'A';
    CHECK(ogs_sbi_oauth2_jws_verify(pub, NULL, tampered, &payload, NULL) == OGS_ERROR);
    ogs_free(tampered);

    /* malformed serializations */
    CHECK(ogs_sbi_oauth2_jws_verify(pub, NULL, "abc", &payload, NULL) == OGS_ERROR);
    CHECK(ogs_sbi_oauth2_jws_verify(pub, NULL, "a.b", &payload, NULL) == OGS_ERROR);
    CHECK(ogs_sbi_oauth2_jws_verify(pub, NULL, "a.b.c.d", &payload, NULL) == OGS_ERROR);
    CHECK(ogs_sbi_oauth2_jws_verify(pub, NULL, "..", &payload, NULL) == OGS_ERROR);

    /* the forging helper itself gives a token that verifies when the header is the right one (so the refusals below are the header's) */
    tampered = forge_token(priv, "{\"alg\":\"ES256\",\"typ\":\"JWT\",\"kid\":\"k1\"}", claims);
    CHECK(ogs_sbi_oauth2_jws_verify(pub, "k1", tampered, &payload, NULL) == OGS_OK);
    if (payload) { ogs_free(payload); payload = NULL; }
    ogs_free(tampered);

    /* "none" is not supported, whatever the signature part holds; another algorithm is not ES256 */
    tampered = forge_token(priv, "{\"alg\":\"none\",\"typ\":\"JWT\"}", claims);
    CHECK(ogs_sbi_oauth2_jws_verify(pub, NULL, tampered, &payload, NULL) == OGS_ERROR);
    ogs_free(tampered);
    tampered = forge_token(priv, "{\"alg\":\"HS256\",\"typ\":\"JWT\"}", claims);
    CHECK(ogs_sbi_oauth2_jws_verify(pub, NULL, tampered, &payload, NULL) == OGS_ERROR);
    ogs_free(tampered);
    /* a "jwk" header parameter is not supported even with ES256 */
    tampered = forge_token(priv, "{\"alg\":\"ES256\",\"jwk\":{\"kty\":\"EC\"}}", claims);
    CHECK(ogs_sbi_oauth2_jws_verify(pub, NULL, tampered, &payload, NULL) == OGS_ERROR);
    ogs_free(tampered);

    /* only P-256 keys are accepted (ES256) */
    {
        char *p384pub = pub_path(p384);
        CHECK(ogs_sbi_oauth2_key_load_private(p384) == NULL);
        CHECK(ogs_sbi_oauth2_key_load_public(p384pub) == NULL);
        ogs_free(p384pub);
    }
    CHECK(ogs_sbi_oauth2_key_load_private("/nonexistent/key.pem") == NULL);

    /* the raw public key of RetrieveKeyRsp gives a key that verifies the token */
    {
        char *raw = ogs_sbi_oauth2_key_raw_public_key(key);
        ogs_sbi_oauth2_key_t *from_raw = raw ? ogs_sbi_oauth2_key_from_raw_public_key(raw) : NULL;

        CHECK(from_raw != NULL);
        CHECK(from_raw && ogs_sbi_oauth2_jws_verify(from_raw, NULL, token, &payload, NULL) == OGS_OK);
        if (payload) { ogs_free(payload); payload = NULL; }
        CHECK(ogs_sbi_oauth2_key_from_raw_public_key("not base64 !") == NULL);
        ogs_sbi_oauth2_key_free(from_raw);
        if (raw) ogs_free(raw);
    }

    ogs_free(token);
    ogs_free(pubfile);
    ogs_free(other_pubfile);
    ogs_sbi_oauth2_key_free(key);
    ogs_sbi_oauth2_key_free(pub);
    ogs_sbi_oauth2_key_free(other_pub);
}

/*
 * TS 29.510 V19.8.0 clause 6.3.5.2.4: “This IE shall contain the NF instance ID of the NF service consumer, corresponding to the standard "Subject" claim described in IETF RFC 7519 [25], clause 4.1.2.”
 * TS 29.510 V19.8.0 clause 6.3.5.4.1: “NFType | 1 | NF type | ”
 * TS 29.510 V19.8.0 clause 6.3.5.4.1: “array(NfInstanceId) | 1..N | Array of NF Instance Ids | ”
 */
static void test_claims(void)
{
    ogs_sbi_oauth2_claims_t claims, parsed;
    char *json, *missing;

    memset(&claims, 0, sizeof(claims));
    claims.iss = (char *)NRF_ID;
    claims.sub = (char *)SMF_ID;
    claims.is_aud = true;
    claims.aud_nf_type = OpenAPI_nf_type_MB_SMF;
    claims.scope = (char *)"nmbsmf-tmgi nmbsmf-mbssession";
    claims.exp = 2000;
    claims.is_iat = true;
    claims.iat = 1000;
    claims.producer_snssai[0].sst = 1;
    claims.producer_snssai[0].sd.v = 0xa08923;
    claims.producer_snssai[1].sst = 2;
    claims.producer_snssai[1].sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    claims.num_of_producer_snssai = 2;

    json = ogs_sbi_oauth2_claims_build(&claims);
    CHECK(json != NULL);
    CHECK(json && strstr(json, "\"aud\":\"MB_SMF\"") != NULL);
    CHECK(ogs_sbi_oauth2_claims_parse(json, &parsed) == OGS_OK);
    CHECK_STR(NRF_ID, parsed.iss);
    CHECK_STR(SMF_ID, parsed.sub);
    CHECK(parsed.is_aud && parsed.aud_nf_type == OpenAPI_nf_type_MB_SMF && parsed.num_of_aud_id == 0);
    CHECK_STR("nmbsmf-tmgi nmbsmf-mbssession", parsed.scope);
    CHECK(parsed.exp == 2000 && parsed.is_iat && parsed.iat == 1000);
    CHECK(parsed.num_of_producer_snssai == 2 && parsed.producer_snssai[0].sst == 1 &&
            parsed.producer_snssai[0].sd.v == 0xa08923 && parsed.producer_snssai[1].sst == 2 &&
            parsed.producer_snssai[1].sd.v == OGS_S_NSSAI_NO_SD_VALUE);
    missing = ogs_sbi_oauth2_claims_missing(&parsed);
    CHECK(missing == NULL);
    ogs_sbi_oauth2_claims_clear(&parsed);
    ogs_free(json);

    /* the audience as instance ids */
    memset(&claims, 0, sizeof(claims));
    claims.iss = (char *)NRF_ID;
    claims.sub = (char *)SMF_ID;
    claims.is_aud = true;
    claims.aud_id[0] = (char *)MBSMF_ID;
    claims.aud_id[1] = (char *)NRF_ID;
    claims.num_of_aud_id = 2;
    claims.scope = (char *)"nmbsmf-tmgi";
    claims.exp = 5;
    json = ogs_sbi_oauth2_claims_build(&claims);
    CHECK(ogs_sbi_oauth2_claims_parse(json, &parsed) == OGS_OK);
    CHECK(parsed.num_of_aud_id == 2 && !strcmp(parsed.aud_id[0], MBSMF_ID) && !strcmp(parsed.aud_id[1], NRF_ID));
    ogs_sbi_oauth2_claims_clear(&parsed);
    ogs_free(json);

    /* the mandatory claims that are absent are named */
    CHECK(ogs_sbi_oauth2_claims_parse("{\"iss\":\"a\",\"scope\":\"s\"}", &parsed) == OGS_OK);
    missing = ogs_sbi_oauth2_claims_missing(&parsed);
    CHECK_STR("sub aud exp", missing);
    if (missing) ogs_free(missing);
    ogs_sbi_oauth2_claims_clear(&parsed);

    CHECK(ogs_sbi_oauth2_claims_parse("[1]", &parsed) == OGS_ERROR);
    CHECK(ogs_sbi_oauth2_claims_parse("{\"exp\":\"soon\"}", &parsed) == OGS_ERROR);
    CHECK(ogs_sbi_oauth2_claims_parse("{\"aud\":5}", &parsed) == OGS_ERROR);

    CHECK(ogs_sbi_oauth2_scope_has("nmbsmf-tmgi nmbsmf-mbssession", "nmbsmf-mbssession"));
    CHECK(ogs_sbi_oauth2_scope_has("nmbsmf-tmgi", "nmbsmf-tmgi"));
    CHECK(!ogs_sbi_oauth2_scope_has("nmbsmf-tmgi-x", "nmbsmf-tmgi"));
    CHECK(!ogs_sbi_oauth2_scope_has("xnmbsmf-tmgi", "nmbsmf-tmgi"));
    CHECK(!ogs_sbi_oauth2_scope_has("", "nmbsmf-tmgi"));
    CHECK(!ogs_sbi_oauth2_scope_has(NULL, "nmbsmf-tmgi"));
}

/*
 * TS 29.510 V19.8.0 clause 6.3.5.2.2: “grant_type | string | M | 1 | This IE shall contain the grant type as "client_credentials". Enum: "client_credentials"”
 * TS 29.510 V19.8.0 clause 6.3.5.2.3: “token_type | string | M | 1 | This IE shall contain the token type, set to value "Bearer". Enum: "Bearer"”
 * TS 29.510 V19.8.0 clause 6.3.5.2.5: “error | string | M | 1 | This IE shall contain the error described in IETF RFC 6749 [16], clause 5.2. Enum: "invalid_request" "invalid_client" "invalid_grant" "unauthorized_client" "unsupported_grant_type" "invalid_scope"”
 */
static void test_messages(void)
{
    /* the example of TS 29.510 clause 6.3.5.2.2, after URL-encoding, with the NSI list left out (not supported) */
    const char *example =
        "grant_type=client_credentials&nfInstanceId=4e0b2760-0356-42c4-b739-8d6aaa491b63&nfType=AMF&targetNfType=UDM"
        "&scope=nudm-sdm+nudm-uecm+nudm-ueau&requesterPlmn=%7B%22mcc%22%3A%22123%22%2C%22mnc%22%3A%22456%22%7D"
        "&targetPlmn=%7B%22mcc%22%3A%22321%22%2C%22mnc%22%3A%22654%22%7D"
        "&targetSnssaiList=%5B%7B%22sst%22%3A1%2C%22sd%22%3A%22A08923%22%7D%2C%7B%22sst%22%3A2%7D%5D"
        "&targetNsiList=Slice+A%2C+instance+1&targetNsiList=Slice+B%2C+instance+2";
    ogs_sbi_oauth2_token_req_t req, req2;
    char *body, *access_token = NULL, *scope = NULL, *error = NULL, *desc = NULL, *issuer = NULL, *kid = NULL, *raw = NULL, *json;
    int expires_in = 0;

    CHECK(ogs_sbi_oauth2_token_req_parse(example, &req) == OGS_OK);
    CHECK_STR("client_credentials", req.grant_type);
    CHECK_STR("4e0b2760-0356-42c4-b739-8d6aaa491b63", req.nf_instance_id);
    CHECK(req.nf_type == OpenAPI_nf_type_AMF && req.target_nf_type == OpenAPI_nf_type_UDM);
    CHECK_STR("nudm-sdm nudm-uecm nudm-ueau", req.scope);
    CHECK_STR("123", req.requester_mcc);
    CHECK_STR("456", req.requester_mnc);
    CHECK_STR("321", req.target_mcc);
    CHECK_STR("654", req.target_mnc);
    CHECK(req.num_of_target_snssai == 2 && req.target_snssai[0].sst == 1 && req.target_snssai[0].sd.v == 0xa08923 &&
            req.target_snssai[1].sst == 2);

    /* what is built is what the NRF parses, with the reserved characters percent-encoded and the blank as '+' */
    body = ogs_sbi_oauth2_token_req_build(&req);
    CHECK(body != NULL);
    CHECK(body && strstr(body, "scope=nudm-sdm+nudm-uecm+nudm-ueau") != NULL);
    CHECK(body && strchr(body, '{') == NULL && strchr(body, '"') == NULL && strchr(body, ' ') == NULL);
    CHECK(body && ogs_sbi_oauth2_token_req_parse(body, &req2) == OGS_OK);
    CHECK_STR(req.nf_instance_id, req2.nf_instance_id);
    CHECK_STR(req.scope, req2.scope);
    CHECK(req2.nf_type == OpenAPI_nf_type_AMF && req2.target_nf_type == OpenAPI_nf_type_UDM);
    CHECK_STR("123", req2.requester_mcc);
    CHECK(req2.num_of_target_snssai == 2);
    ogs_sbi_oauth2_token_req_clear(&req2);
    ogs_free(body);
    ogs_sbi_oauth2_token_req_clear(&req);

    /* AccessTokenRsp */
    json = ogs_sbi_oauth2_token_rsp_build("a.b.c", 3600, NULL);
    CHECK(json && strstr(json, "\"token_type\":\"Bearer\"") != NULL);
    CHECK(json && strstr(json, "\"scope\"") == NULL);
    CHECK(ogs_sbi_oauth2_token_rsp_parse(json, &access_token, &expires_in, &scope) == OGS_OK);
    CHECK_STR("a.b.c", access_token);
    CHECK(expires_in == 3600 && scope == NULL);
    ogs_free(json);
    if (access_token) ogs_free(access_token);
    CHECK(ogs_sbi_oauth2_token_rsp_parse("{\"access_token\":\"x\",\"token_type\":\"mac\"}", &access_token, &expires_in, &scope) == OGS_ERROR);
    CHECK(access_token == NULL);
    json = ogs_sbi_oauth2_token_rsp_build("x", -1, "nmbsmf-tmgi");
    CHECK(json && strstr(json, "expires_in") == NULL);
    CHECK(ogs_sbi_oauth2_token_rsp_parse(json, &access_token, &expires_in, &scope) == OGS_OK);
    CHECK(expires_in == -1);
    CHECK_STR("nmbsmf-tmgi", scope);
    ogs_free(json);
    if (access_token) ogs_free(access_token);
    if (scope) ogs_free(scope);

    /* AccessTokenErr */
    json = ogs_sbi_oauth2_token_err_build("invalid_scope", "no such service");
    CHECK(ogs_sbi_oauth2_token_err_parse(json, &error, &desc) == OGS_OK);
    CHECK_STR("invalid_scope", error);
    CHECK_STR("no such service", desc);
    ogs_free(json);
    if (error) ogs_free(error);
    if (desc) ogs_free(desc);

    /* RetrieveKeyReq and RetrieveKeyRsp */
    json = ogs_sbi_oauth2_retrieve_key_req_build(NRF_ID, "k1");
    CHECK(ogs_sbi_oauth2_retrieve_key_req_parse(json, &issuer, &kid) == OGS_OK);
    CHECK_STR(NRF_ID, issuer);
    CHECK_STR("k1", kid);
    ogs_free(json);
    if (issuer) ogs_free(issuer);
    if (kid) ogs_free(kid);
    CHECK(ogs_sbi_oauth2_retrieve_key_req_parse("{\"issuer\":\"a\"}", &issuer, &kid) == OGS_ERROR);
    CHECK(ogs_sbi_oauth2_retrieve_key_req_parse("{\"issuer\":\"a\",\"headerParameters\":{}}", &issuer, &kid) == OGS_ERROR);
    json = ogs_sbi_oauth2_retrieve_key_rsp_build("MFkw");
    CHECK(ogs_sbi_oauth2_retrieve_key_rsp_parse(json, &raw) == OGS_OK);
    CHECK_STR("MFkw", raw);
    ogs_free(json);
    if (raw) ogs_free(raw);
    CHECK(ogs_sbi_oauth2_retrieve_key_rsp_parse("{}", &raw) == OGS_ERROR);
}

static void expect(const char *what, const ogs_sbi_oauth2_check_t *check, const char *authorization,
        int status, const char *www_authenticate, const char *cause)
{
    ogs_sbi_oauth2_result_t result;

    ogs_sbi_oauth2_check_request(check, authorization, &result);
    checks++;
    if (result.status != status) {
        failures++;
        fprintf(stderr, "FAIL [%s]: status %d, expected %d (%s)\n", what, result.status, status,
                result.detail ? result.detail : "");
    }
    checks++;
    if ((www_authenticate == NULL) != (result.www_authenticate == NULL) ||
            (www_authenticate && strcmp(www_authenticate, result.www_authenticate) != 0)) {
        failures++;
        fprintf(stderr, "FAIL [%s]: WWW-Authenticate [%s], expected [%s]\n", what,
                result.www_authenticate ? result.www_authenticate : "(none)", www_authenticate ? www_authenticate : "(none)");
    }
    checks++;
    if ((cause == NULL) != (result.cause == NULL) || (cause && strcmp(cause, result.cause) != 0)) {
        failures++;
        fprintf(stderr, "FAIL [%s]: cause [%s], expected [%s]\n", what, result.cause ? result.cause : "(none)",
                cause ? cause : "(none)");
    }
    ogs_sbi_oauth2_result_clear(&result);
}

/*
 * TS 29.500 V19.7.1 clause 6.7.3: “If an NF service producer rejects an API request without the OAuth2.0 access token or an API request with an invalid OAuth2.0 access token, it shall return the HTTP "401 Unauthorized" status code together with the "WWW-Authenticate" header as specified in IETF RFC 9110 [11], where:”
 * TS 29.500 V19.7.1 clause 6.7.3: “- the scheme for challenge in the "WWW-Authenticate" header shall be set to "Bearer" (IETF RFC 6750 [23]),”
 * TS 29.500 V19.7.1 clause 6.7.3: “- the "realm" attribute shall be set to the URI of the service (i.e. API URI) for which the access failed, in the case of request / response service operations,”
 * TS 29.500 V19.7.1 clause 6.7.3: “- the "error" attribute shall be set to "invalid_token", as described in IETF RFC 6750 [23], if the request contained a token which was deemed as invalid by the NF service producer (e.g. it is expired, malformed...); if the request did not contain a token, the "error" attribute shall not be included.”
 * TS 29.500 V19.7.1 clause 6.7.3: “If the request contains an invalid OAuth2.0 access token due to missing claims, the NF service producer may additionally include a ProblemDetails object in the 401 Unauthorized response with the cause attribute set to "ACCESS_TOKEN_CLAIM_MISSING" and with the invalidParams attribute indicating the missing claim name(s) necessary to access the protected resource (the invalidParams attribute may additionally indicate the "WWW-Authenticate" header as erroneous).”
 * TS 29.500 V19.7.1 clause 6.7.3: “If the request contains an invalid OAuth2.0 access token due to claims mismatch, the NF service producer may additionally include a ProblemDetails object in the "403 Forbidden" response with the cause attribute set to "ACCESS_TOKEN_CLAIM_MISMATCH" and with the invalidParams attribute indicating the mismatching claim name(s) necessary to access the protected resource (the invalidParams attribute may additionally indicate the "WWW-Authenticate" header as erroneous).”
 * TS 29.500 V19.7.1 clause 6.7.3: “If an NF service producer rejects an API request with an OAuth2.0 access token not having the required scopes to invoke the service operation, it shall return the HTTP "403 Forbidden" status code together with the "WWW-Authenticate" header, where:”
 * TS 29.500 V19.7.1 clause 6.7.3: “- the "error" attribute shall be set to "insufficient_scope" as described in IETF RFC 6750 [23],”
 * TS 29.500 V19.7.1 clause 6.7.3: “- the "scope" attribute shall be set with the scope(s) necessary to access the protected resource.”
 * TS 33.501 V19.7.0 clause 13.4.1.1.2: “- The NF Service Producer shall check that the identity in the issuer claim in the access token matches the identity of the OAuth 2.0 authorization server(s) (NRF or NRF Set) that is allowed to issue access tokens to this NF Service Producer.”
 * TS 33.501 V19.7.0 clause 13.4.1.1.2: “- It checks that the access token has not expired by verifying the expiration time in the access token against the current data/time It may decide to reject the issued access token based on "issued at" (iat) claim and local policy.”
 */
static void test_producer_check(const char *priv, const char *other_priv)
{
    ogs_sbi_oauth2_key_t *key = ogs_sbi_oauth2_key_load_private(priv);
    ogs_sbi_oauth2_key_t *other = ogs_sbi_oauth2_key_load_private(other_priv);
    char *pubfile = pub_path(priv);
    ogs_sbi_oauth2_key_t *pub = ogs_sbi_oauth2_key_load_public(pubfile);
    ogs_sbi_oauth2_check_t check;
    char *good, *auth;
    const int64_t now = 1000;
    ogs_sbi_oauth2_result_t result;

    CHECK(key && other && pub);
    if (!key || !other || !pub) return;

    memset(&check, 0, sizeof(check));
    check.own_nf_instance_id = MBSMF_ID;
    check.own_nf_type = OpenAPI_nf_type_MB_SMF;
    check.service_name = "nmbsmf-tmgi";
    check.realm = REALM;
    check.issuer = NRF_ID;
    check.key = pub;
    check.now = now;

    /* no token: 401 with the challenge and no "error" attribute */
    expect("no Authorization", &check, NULL, 401, "Bearer realm=\"http://127.0.0.4:7777/nmbsmf-tmgi/v1\"", NULL);
    expect("Basic scheme", &check, "Basic dXNlcjpwYXNz", 401, "Bearer realm=\"http://127.0.0.4:7777/nmbsmf-tmgi/v1\"", NULL);

    /* a token that is not one, or not signed by the NRF key */
    expect("garbage", &check, "Bearer not-a-token", 401,
            "Bearer realm=\"http://127.0.0.4:7777/nmbsmf-tmgi/v1\", error=\"invalid_token\"", NULL);
    auth = NULL;
    good = make_token(other, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, "nmbsmf-tmgi", now + 60);
    auth = ogs_msprintf("Bearer %s", good);
    expect("other key", &check, auth, 401,
            "Bearer realm=\"http://127.0.0.4:7777/nmbsmf-tmgi/v1\", error=\"invalid_token\"", NULL);
    ogs_free(auth);
    ogs_free(good);

    /* the good token, for the NF type and for the instance */
    good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, "nmbsmf-tmgi", now + 60);
    auth = ogs_msprintf("Bearer %s", good);
    expect("good, audience NF type", &check, auth, 0, NULL, NULL);
    ogs_sbi_oauth2_check_request(&check, auth, &result);
    CHECK_STR(SMF_ID, result.claims.sub);
    ogs_sbi_oauth2_result_clear(&result);
    ogs_free(auth);
    ogs_free(good);
    good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_NULL, MBSMF_ID, "nmbsmf-tmgi nmbsmf-mbssession", now + 60);
    auth = ogs_msprintf("Bearer %s", good);
    expect("good, audience instance", &check, auth, 0, NULL, NULL);
    ogs_free(auth);
    ogs_free(good);

    /* expired: now is not before exp */
    good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, "nmbsmf-tmgi", now);
    auth = ogs_msprintf("Bearer %s", good);
    expect("expired", &check, auth, 401,
            "Bearer realm=\"http://127.0.0.4:7777/nmbsmf-tmgi/v1\", error=\"invalid_token\"", NULL);
    ogs_free(auth);
    ogs_free(good);

    /* an issuer that is not the NRF of this NF */
    good = make_token(key, "k1", SMF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, "nmbsmf-tmgi", now + 60);
    auth = ogs_msprintf("Bearer %s", good);
    expect("wrong issuer", &check, auth, 401,
            "Bearer realm=\"http://127.0.0.4:7777/nmbsmf-tmgi/v1\", error=\"invalid_token\"", NULL);
    ogs_free(auth);
    ogs_free(good);

    /* a claim missing: 401, the cause and the names of the claims */
    {
        char *token = ogs_sbi_oauth2_jws_sign(key, "k1", "{\"iss\":\"f7a3b1f2-0000-4000-8000-000000000001\",\"scope\":\"nmbsmf-tmgi\",\"exp\":1060}");

        auth = ogs_msprintf("Bearer %s", token);
        expect("claims missing", &check, auth, 401,
                "Bearer realm=\"http://127.0.0.4:7777/nmbsmf-tmgi/v1\", error=\"invalid_token\"", "ACCESS_TOKEN_CLAIM_MISSING");
        ogs_sbi_oauth2_check_request(&check, auth, &result);
        CHECK_STR("sub aud", result.invalid_param);
        ogs_sbi_oauth2_result_clear(&result);
        ogs_free(auth);
        ogs_free(token);
    }

    /* the audience is another NF type or another instance: 403 with the cause */
    good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_PCF, NULL, "nmbsmf-tmgi", now + 60);
    auth = ogs_msprintf("Bearer %s", good);
    expect("audience NF type", &check, auth, 403,
            "Bearer realm=\"http://127.0.0.4:7777/nmbsmf-tmgi/v1\", error=\"invalid_token\"", "ACCESS_TOKEN_CLAIM_MISMATCH");
    ogs_sbi_oauth2_check_request(&check, auth, &result);
    CHECK_STR("aud", result.invalid_param);
    ogs_sbi_oauth2_result_clear(&result);
    ogs_free(auth);
    ogs_free(good);
    good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_NULL, SMF_ID, "nmbsmf-tmgi", now + 60);
    auth = ogs_msprintf("Bearer %s", good);
    expect("audience instance", &check, auth, 403,
            "Bearer realm=\"http://127.0.0.4:7777/nmbsmf-tmgi/v1\", error=\"invalid_token\"", "ACCESS_TOKEN_CLAIM_MISMATCH");
    ogs_free(auth);
    ogs_free(good);

    /* the token has the scope of another service: 403 insufficient_scope naming the scope that is needed */
    good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, "nmbsmf-mbssession", now + 60);
    auth = ogs_msprintf("Bearer %s", good);
    expect("insufficient scope", &check, auth, 403,
            "Bearer realm=\"http://127.0.0.4:7777/nmbsmf-tmgi/v1\", error=\"insufficient_scope\", scope=\"nmbsmf-tmgi\"", NULL);
    ogs_free(auth);
    ogs_free(good);

    /* the S-NSSAIs of the token: one has to be served by this NF */
    {
        ogs_sbi_oauth2_claims_t claims;
        char *payload, *token;

        memset(&claims, 0, sizeof(claims));
        claims.iss = (char *)NRF_ID;
        claims.sub = (char *)SMF_ID;
        claims.is_aud = true;
        claims.aud_nf_type = OpenAPI_nf_type_MB_SMF;
        claims.scope = (char *)"nmbsmf-tmgi";
        claims.exp = now + 60;
        claims.producer_snssai[0].sst = 1;
        claims.producer_snssai[0].sd.v = OGS_S_NSSAI_NO_SD_VALUE;
        claims.num_of_producer_snssai = 1;
        payload = ogs_sbi_oauth2_claims_build(&claims);
        token = ogs_sbi_oauth2_jws_sign(key, "k1", payload);
        auth = ogs_msprintf("Bearer %s", token);
        check.num_of_own_snssai = 1;
        check.own_snssai[0].sst = 2;
        check.own_snssai[0].sd.v = OGS_S_NSSAI_NO_SD_VALUE;
        expect("slice not served", &check, auth, 403,
                "Bearer realm=\"http://127.0.0.4:7777/nmbsmf-tmgi/v1\", error=\"invalid_token\"", "ACCESS_TOKEN_CLAIM_MISMATCH");
        check.own_snssai[0].sst = 1;
        expect("slice served", &check, auth, 0, NULL, NULL);
        check.num_of_own_snssai = 0;
        ogs_free(auth);
        ogs_free(token);
        ogs_free(payload);
    }

    /* no issuer configured: not checked; no key: nothing can be verified */
    good = make_token(key, "k1", SMF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, "nmbsmf-tmgi", now + 60);
    auth = ogs_msprintf("Bearer %s", good);
    check.issuer = NULL;
    expect("issuer not configured", &check, auth, 0, NULL, NULL);
    check.key = NULL;
    expect("no key", &check, auth, 401,
            "Bearer realm=\"http://127.0.0.4:7777/nmbsmf-tmgi/v1\", error=\"invalid_token\"", NULL);
    ogs_free(auth);
    ogs_free(good);

    ogs_free(pubfile);
    ogs_sbi_oauth2_key_free(key);
    ogs_sbi_oauth2_key_free(other);
    ogs_sbi_oauth2_key_free(pub);
}

/*
 * TS 29.518 V19.8.0 clause 6.6.9: “If Oauth2 authorization is used, an NF Service Consumer, prior to consuming services offered by the Namf_ MBSCommunication API, shall obtain a "token" from the authorization server, by invoking the Access Token Request service, as described in TS 29.510 [29], clause 5.4.2.2.”
 * TS 29.518 V19.8.0 clause 6.5.9: “If OAuth2 is used, an NF Service Consumer, prior to consuming services offered by the Namf_MBSBroadcast API, shall obtain a "token" from the authorization server, by invoking the Access Token Request service, as described in TS 29.510 [10], clause 5.4.2.2.”
 * TS 29.532 V19.3.0 clause 6.1.9: “If OAuth2 is used, an NF Service Consumer, prior to consuming services offered by the Nmbsmf_TMGI API, shall obtain a "token" from the authorization server, by invoking the Access Token Request service, as described in 3GPP TS 29.510 [10], clause 5.4.2.2.”
 * TS 29.532 V19.3.0 clause 6.2.9: “If OAuth2 is used, an NF Service Consumer, prior to consuming services offered by the Nmbsmf_MBSSession API, shall obtain a "token" from the authorization server, by invoking the Access Token Request service, as described in 3GPP TS 29.510 [10], clause 5.4.2.2.”
 * TS 29.537 V19.4.0 clause 6.1.9: “If OAuth2 is used, an NF Service Consumer, prior to consuming services offered by the Npcf_MBSPolicyControl API, shall obtain a "token" from the authorization server, by invoking the Access Token Request service, as described in 3GPP TS 29.510 [10], clause 5.4.2.2.”
 * TS 29.537 V19.4.0 clause 6.2.9: “If OAuth2 is used, an NF Service Consumer, prior to consuming services offered by the Npcf_MBSPolicyAuthorization API, shall obtain a "token" from the authorization server, by invoking the Access Token Request service, as described in 3GPP TS 29.510 [10], clause 5.4.2.2.”
 * TS 29.518 V19.8.0 clause 6.5.9: “The Namf_MBSBroadcast API defines a single scope "namf-mbs-bc" for the entire service, and it does not define any additional scopes at resource or operation level.”
 * TS 29.537 V19.4.0 clause 6.1.9: “The Npcf_MBSPolicyControl API defines a single scope "npcf-mbspolicycontrol" for the entire service, and it does not define any additional scopes at resource or operation level.”
 * TS 29.500 V19.7.1 clause 6.7.3: “- both, the service name of the NF Service, and a string that uniquely represents the type of operation (e.g. create/modify/read), the resource and the service; those two scopes, together, grant access to those operations on resources that require a specific authorization.”
 * For each of the APIs of the MBS services the consumer asks for the token of the service before the first request (the scope is the name of the service, the audience the NF type of the producer), and the producer takes the token of its service and no other: a token for another API of the MBS services is refused with insufficient_scope naming its own.
 */
static void test_93442c597901_fde7423a5c4e_2d286cd361ce_4969d2acba3b_dbc221b3530d_mbs_apis(const char *priv)
{
    static const struct {
        const char *service;
        OpenAPI_nf_type_e nf_type;
    } apis[] = {
        { "namf-mbs-comm", OpenAPI_nf_type_AMF },
        { "namf-mbs-bc", OpenAPI_nf_type_AMF },
        { "nmbsmf-tmgi", OpenAPI_nf_type_MB_SMF },
        { "nmbsmf-mbssession", OpenAPI_nf_type_MB_SMF },
        { "npcf-mbspolicycontrol", OpenAPI_nf_type_PCF },
        { "npcf-mbspolicyauth", OpenAPI_nf_type_PCF },
    };
    ogs_sbi_oauth2_key_t *key = ogs_sbi_oauth2_key_load_private(priv);
    char *pubfile = pub_path(priv);
    ogs_sbi_oauth2_key_t *pub = ogs_sbi_oauth2_key_load_public(pubfile);
    const int64_t now = 1000;
    int i;

    CHECK(key && pub);
    if (!key || !pub) return;
    for (i = 0; i < (int)OGS_ARRAY_SIZE(apis); i++) {
        ogs_sbi_request_t *request = ogs_sbi_request_new();
        OpenAPI_nf_type_e target = OpenAPI_nf_type_NULL;
        char scope[64], *realm, *other_service, *good, *auth, *expected;
        ogs_sbi_oauth2_check_t check;

        /* the consumer: the token that the request needs */
        request->h.method = ogs_strdup("POST");
        request->h.uri = ogs_msprintf("http://127.0.0.4:7777/%s/v1/resources", apis[i].service);
        CHECK(ogs_sbi_oauth2_request_needs_token(request, &target, scope, sizeof(scope)));
        CHECK(target == apis[i].nf_type);
        CHECK_STR(apis[i].service, scope);
        ogs_sbi_request_free(request);

        /* the producer: its service takes the token of its service */
        realm = ogs_msprintf("http://127.0.0.4:7777/%s/v1", apis[i].service);
        other_service = (char *)apis[(i + 1) % OGS_ARRAY_SIZE(apis)].service;
        memset(&check, 0, sizeof(check));
        check.own_nf_type = apis[i].nf_type;
        check.service_name = apis[i].service;
        check.realm = realm;
        check.issuer = NRF_ID;
        check.key = pub;
        check.now = now;
        good = make_token(key, "k1", NRF_ID, SMF_ID, apis[i].nf_type, NULL, apis[i].service, now + 60);
        auth = ogs_msprintf("Bearer %s", good);
        expect(apis[i].service, &check, auth, 0, NULL, NULL);
        ogs_free(auth);
        ogs_free(good);

        /* the token of another API of the MBS services */
        good = make_token(key, "k1", NRF_ID, SMF_ID, apis[i].nf_type, NULL, other_service, now + 60);
        auth = ogs_msprintf("Bearer %s", good);
        expected = ogs_msprintf("Bearer realm=\"%s\", error=\"insufficient_scope\", scope=\"%s\"", realm, apis[i].service);
        expect(other_service, &check, auth, 403, expected, NULL);
        ogs_free(expected);
        ogs_free(auth);
        ogs_free(good);
        ogs_free(realm);
    }

    /* Nmbsmf_MBSSession: a resource level scope alone does not give access, the name of the service has to be there as well */
    {
        ogs_sbi_oauth2_check_t check;
        const char *realm = "http://127.0.0.4:7777/nmbsmf-mbssession/v1";
        char *good, *auth, *expected;

        memset(&check, 0, sizeof(check));
        check.own_nf_type = OpenAPI_nf_type_MB_SMF;
        check.service_name = "nmbsmf-mbssession";
        check.realm = realm;
        check.issuer = NRF_ID;
        check.key = pub;
        check.now = now;
        good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, "nmbsmf-mbssession:mbs-sessions", now + 60);
        auth = ogs_msprintf("Bearer %s", good);
        expected = ogs_msprintf("Bearer realm=\"%s\", error=\"insufficient_scope\", scope=\"nmbsmf-mbssession\"", realm);
        expect("resource scope alone", &check, auth, 403, expected, NULL);
        ogs_free(expected);
        ogs_free(auth);
        ogs_free(good);
        good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL,
                "nmbsmf-mbssession nmbsmf-mbssession:mbs-sessions nmbsmf-mbssession:mbs-contexts", now + 60);
        auth = ogs_msprintf("Bearer %s", good);
        expect("service and resource scopes", &check, auth, 0, NULL, NULL);
        ogs_free(auth);
        ogs_free(good);
    }

    ogs_free(pubfile);
    ogs_sbi_oauth2_key_free(key);
    ogs_sbi_oauth2_key_free(pub);
}

/*
 * TS 33.501 V19.7.0 clause 13.4.1.1.2: “The NF Service Consumer may store the received token(s). Stored tokens may be re-used for accessing service(s) from NF Service Producer NF type listed in claims (scope, audience) during their validity time.”
 */
static void test_cache(void)
{
    const int64_t now = 5000;

    ogs_sbi_oauth2_cache_clear();
    CHECK(ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_MB_SMF, "nmbsmf-tmgi", now) == NULL);
    ogs_sbi_oauth2_cache_put(OpenAPI_nf_type_MB_SMF, "nmbsmf-tmgi", "tok1", 100, now);
    ogs_sbi_oauth2_cache_put(OpenAPI_nf_type_MB_SMF, "nmbsmf-mbssession", "tok2", 100, now);
    ogs_sbi_oauth2_cache_put(OpenAPI_nf_type_AMF, "nmbsmf-tmgi", "tok3", 100, now);
    CHECK_STR("tok1", ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_MB_SMF, "nmbsmf-tmgi", now + 50));
    CHECK_STR("tok2", ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_MB_SMF, "nmbsmf-mbssession", now + 50));
    CHECK_STR("tok3", ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_AMF, "nmbsmf-tmgi", now + 50));
    /* a token is renewed shortly before it expires, and an expired one is gone */
    CHECK(ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_MB_SMF, "nmbsmf-tmgi", now + 100 - OGS_SBI_OAUTH2_RENEW_MARGIN) == NULL);
    CHECK(ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_MB_SMF, "nmbsmf-tmgi", now + 50) == NULL);
    /* put replaces */
    ogs_sbi_oauth2_cache_put(OpenAPI_nf_type_MB_SMF, "nmbsmf-mbssession", "tok4", 100, now);
    CHECK_STR("tok4", ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_MB_SMF, "nmbsmf-mbssession", now + 1));
    ogs_sbi_oauth2_cache_remove(OpenAPI_nf_type_MB_SMF, "nmbsmf-mbssession");
    CHECK(ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_MB_SMF, "nmbsmf-mbssession", now + 1) == NULL);
    /* no expires_in: the default lifetime is the limit */
    ogs_sbi_oauth2_cache_put(OpenAPI_nf_type_PCF, "npcf-mbspolicycontrol", "tok5", -1, now);
    CHECK_STR("tok5", ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_PCF, "npcf-mbspolicycontrol", now + OGS_SBI_OAUTH2_DEFAULT_LIFETIME - 60));
    ogs_sbi_oauth2_cache_clear();
    CHECK(ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_AMF, "nmbsmf-tmgi", now + 1) == NULL);

    /* A token for one producer instance is kept per instance and scope; it is not the token of the NF type or of another instance */
    ogs_sbi_oauth2_cache_put_instance(MBSMF_ID, "nmbsmf-tmgi", "tok6", 100, now);
    ogs_sbi_oauth2_cache_put_instance(SMF_ID, "nmbsmf-tmgi", "tok7", 100, now);
    ogs_sbi_oauth2_cache_put(OpenAPI_nf_type_MB_SMF, "nmbsmf-tmgi", "tok8", 100, now);
    CHECK_STR("tok6", ogs_sbi_oauth2_cache_get_instance(MBSMF_ID, "nmbsmf-tmgi", now + 50));
    CHECK_STR("tok7", ogs_sbi_oauth2_cache_get_instance(SMF_ID, "nmbsmf-tmgi", now + 50));
    CHECK_STR("tok8", ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_MB_SMF, "nmbsmf-tmgi", now + 50));
    CHECK(ogs_sbi_oauth2_cache_get_instance(MBSMF_ID, "nmbsmf-mbssession", now + 50) == NULL);
    ogs_sbi_oauth2_cache_put_instance(MBSMF_ID, "nmbsmf-tmgi", "tok9", 100, now);
    CHECK_STR("tok9", ogs_sbi_oauth2_cache_get_instance(MBSMF_ID, "nmbsmf-tmgi", now + 50));
    CHECK(ogs_sbi_oauth2_cache_get_instance(MBSMF_ID, "nmbsmf-tmgi", now + 100 - OGS_SBI_OAUTH2_RENEW_MARGIN) == NULL);
    ogs_sbi_oauth2_cache_remove_instance(SMF_ID, "nmbsmf-tmgi");
    CHECK(ogs_sbi_oauth2_cache_get_instance(SMF_ID, "nmbsmf-tmgi", now + 1) == NULL);
    CHECK_STR("tok8", ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_MB_SMF, "nmbsmf-tmgi", now + 1));
    ogs_sbi_oauth2_cache_clear();
}

/*
 * TS 29.510 V19.8.0 clause 6.3.4.2.2: “This operation returns an OAuth 2.0 access token based on the input parameters provided. This custom operation shall use the HTTP POST method.”
 * TS 29.510 V19.8.0 clause 6.3.3.2.2: “The JSON format (IETF RFC 8259 [22]). The use of the JSON format shall be signalled by the content type "application/json".”
 */
static void test_request_helpers(void)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_sbi_oauth2_token_req_t req;
    const char *json =
        "{\"grant_type\":\"client_credentials\",\"nfInstanceId\":\"4e0b2760-0356-42c4-b739-8d6aaa491b63\","
        "\"nfType\":\"AMF\",\"targetNfType\":\"UDM\",\"scope\":\"nudm-sdm nudm-uecm\","
        "\"requesterPlmn\":{\"mcc\":\"123\",\"mnc\":\"456\"},"
        "\"targetSnssaiList\":[{\"sst\":1,\"sd\":\"A08923\"}]}";

    /* the URI of the token endpoint and of the custom operation, whatever the form of the URI */
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_strdup("/oauth2/token");
    CHECK_STR(OGS_SBI_OAUTH2_RESOURCE_TOKEN, ogs_sbi_oauth2_request_resource(request));
    ogs_free(request->h.uri);
    request->h.uri = ogs_strdup("http://127.0.0.10:7777/oauth2/retrieve-key?x=1");
    CHECK_STR(OGS_SBI_OAUTH2_RESOURCE_RETRIEVE_KEY, ogs_sbi_oauth2_request_resource(request));
    ogs_free(request->h.uri);
    /* any other request, and any other method, is not an Nnrf_AccessToken request */
    request->h.uri = ogs_strdup("/nnrf-nfm/v1/nf-instances");
    CHECK(ogs_sbi_oauth2_request_resource(request) == NULL);
    ogs_free(request->h.uri);
    request->h.uri = ogs_strdup("/oauth2/tokens");
    CHECK(ogs_sbi_oauth2_request_resource(request) == NULL);
    ogs_free(request->h.uri);
    request->h.uri = ogs_strdup("/oauth2/token");
    ogs_free(request->h.method);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
    CHECK(ogs_sbi_oauth2_request_resource(request) == NULL);
    CHECK(ogs_sbi_oauth2_request_resource(NULL) == NULL);

    /* a header field is found whatever the case of its name */
    CHECK(ogs_sbi_oauth2_header_get(request->http.headers, "Authorization") == NULL);
    ogs_sbi_header_set(request->http.headers, "authorization", "Bearer x.y.z");
    CHECK_STR("Bearer x.y.z", ogs_sbi_oauth2_header_get(request->http.headers, "Authorization"));
    CHECK(ogs_sbi_oauth2_header_get(NULL, "Authorization") == NULL);
    ogs_sbi_request_free(request);

    /* the JSON form of the request */
    CHECK(ogs_sbi_oauth2_token_req_parse_json(json, &req) == OGS_OK);
    CHECK_STR("client_credentials", req.grant_type);
    CHECK_STR("4e0b2760-0356-42c4-b739-8d6aaa491b63", req.nf_instance_id);
    CHECK(req.nf_type == OpenAPI_nf_type_AMF && req.target_nf_type == OpenAPI_nf_type_UDM);
    CHECK_STR("nudm-sdm nudm-uecm", req.scope);
    CHECK_STR("123", req.requester_mcc);
    CHECK_STR("456", req.requester_mnc);
    CHECK(req.num_of_target_snssai == 1 && req.target_snssai[0].sst == 1 && req.target_snssai[0].sd.v == 0xa08923);
    ogs_sbi_oauth2_token_req_clear(&req);
    CHECK(ogs_sbi_oauth2_token_req_parse_json("[1]", &req) == OGS_ERROR);
    CHECK(ogs_sbi_oauth2_token_req_parse_json("{\"scope\":3}", &req) == OGS_ERROR);
    CHECK(ogs_sbi_oauth2_token_req_parse_json("not json", &req) == OGS_ERROR);
}

/* A request of a consumer to the API of a service: the Authorization header as HTTP/2 sends it, in lower case */
static ogs_sbi_request_t *api_request_as(const char *method, const char *uri, const char *authorization)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup(uri);
    if (authorization) ogs_sbi_header_set(request->http.headers, "authorization", authorization);
    return request;
}

static ogs_sbi_request_t *api_request(const char *uri, const char *authorization)
{
    return api_request_as(OGS_SBI_HTTP_METHOD_POST, uri, authorization);
}

/*
 * One request through the check of the NF service producer: the answer (NULL: let through), its status, its challenge, and the
 * cause of its ProblemDetails, if any.
 */
static void expect_response_as(const char *method, const char *what, const char *uri, const char *authorization,
        int status, const char *www_authenticate, const char *cause)
{
    ogs_sbi_request_t *request = api_request_as(method, uri, authorization);
    ogs_sbi_response_t *response = ogs_sbi_oauth2_server_check(
            request, "http://127.0.0.4:7777", MBSMF_ID, OpenAPI_nf_type_MB_SMF, 1000);
    const char *challenge = response ? ogs_sbi_oauth2_header_get(response->http.headers, "WWW-Authenticate") : NULL;

    checks++;
    if ((!response && status != 0) || (response && response->status != status)) {
        failures++;
        fprintf(stderr, "FAIL [%s]: status %d, expected %d\n", what, response ? response->status : 0, status);
    }
    checks++;
    if ((challenge == NULL) != (www_authenticate == NULL) || (challenge && www_authenticate && strcmp(challenge, www_authenticate) != 0)) {
        failures++;
        fprintf(stderr, "FAIL [%s]: challenge [%s], expected [%s]\n", what, challenge ? challenge : "(none)",
                www_authenticate ? www_authenticate : "(none)");
    }
    checks++;
    if (cause) {
        char *needle = ogs_msprintf("\"cause\":\"%s\"", cause);

        if (!response || !response->http.content || !strstr(response->http.content, needle) ||
                strcmp(ogs_sbi_oauth2_header_get(response->http.headers, "Content-Type"), "application/problem+json") != 0) {
            failures++;
            fprintf(stderr, "FAIL [%s]: no ProblemDetails with cause %s: [%s]\n", what, cause,
                    response && response->http.content ? response->http.content : "(no content)");
        }
        ogs_free(needle);
    } else if (response && response->http.content) {
        failures++;
        fprintf(stderr, "FAIL [%s]: unexpected content [%s]\n", what, response->http.content);
    }
    if (response) ogs_sbi_response_free(response);
    ogs_sbi_request_free(request);
}

static void expect_response(const char *what, const char *uri, const char *authorization,
        int status, const char *www_authenticate, const char *cause)
{
    expect_response_as(OGS_SBI_HTTP_METHOD_POST, what, uri, authorization, status, www_authenticate, cause);
}

/*
 * TS 29.500 V19.7.1 clause 6.7.3: “An NF service producer shall decide to accept or reject an API request without the OAuth2.0 access token in the "Authorization" HTTP request header field, based on local configuration.”
 * TS 29.500 V19.7.1 clause 6.7.3: “For the notify operation of subscribe/notify semantics service operations, in this release of this specification OAuth 2.0 access token is not used.”
 */
static void test_93e521ff5849_68b038c24e35_5a28ac1fb1bc_server_check(const char *priv, const char *other_priv)
{
    ogs_sbi_oauth2_key_t *key = ogs_sbi_oauth2_key_load_private(priv);
    ogs_sbi_oauth2_key_t *other = ogs_sbi_oauth2_key_load_private(other_priv);
    char *pubfile = pub_path(priv), *good, *auth;
    ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();
    ogs_sbi_request_t *request;
    char service[64], version[16];
    const char *tmgi = "/nmbsmf-tmgi/v1/tmgi";
    const char *challenge = "Bearer realm=\"http://127.0.0.4:7777/nmbsmf-tmgi/v1\"";
    char *challenge_invalid = ogs_msprintf("%s, error=\"invalid_token\"", challenge);

    CHECK(key && other);
    if (!key || !other) return;

    /* the requests that a token protects: the API of a service, not the notifications, not the NRF, not what is no service */
    request = api_request(tmgi, NULL);
    CHECK(ogs_sbi_oauth2_request_service(request, service, sizeof(service), version, sizeof(version)));
    CHECK_STR("nmbsmf-tmgi", service);
    CHECK_STR("v1", version);
    ogs_sbi_request_free(request);
    request = api_request("/nmbsmf-tmgi/v1/tmgi?x=1", NULL);
    CHECK(ogs_sbi_oauth2_request_service(request, service, sizeof(service), version, sizeof(version)));
    CHECK_STR("v1", version);
    ogs_sbi_request_free(request);
    request = api_request("/nnrf-nfm/v1/nf-instances", NULL);
    CHECK(!ogs_sbi_oauth2_request_service(request, service, sizeof(service), version, sizeof(version)));
    ogs_sbi_request_free(request);
    request = api_request("/namf-callback/v1/imsi-001010000000001/sdm-change-notify", NULL);
    CHECK(!ogs_sbi_oauth2_request_service(request, service, sizeof(service), version, sizeof(version)));
    ogs_sbi_request_free(request);
    request = api_request("/nsmf-callback/v1/sm-contexts/1/update", NULL);
    CHECK(!ogs_sbi_oauth2_request_service(request, service, sizeof(service), version, sizeof(version)));
    ogs_sbi_request_free(request);
    request = api_request("/nchf-convergedcharging/v3/mbs-charging-notify/1", NULL);
    CHECK(!ogs_sbi_oauth2_request_service(request, service, sizeof(service), version, sizeof(version)));
    ogs_sbi_request_free(request);
    request = api_request("/oauth2/token", NULL);
    CHECK(!ogs_sbi_oauth2_request_service(request, service, sizeof(service), version, sizeof(version)));
    ogs_sbi_request_free(request);
    request = api_request("/something/v1/else", NULL);
    CHECK(!ogs_sbi_oauth2_request_service(request, service, sizeof(service), version, sizeof(version)));
    ogs_sbi_request_free(request);
    request = api_request("/nmbsmf-tmgi", NULL);
    CHECK(!ogs_sbi_oauth2_request_service(request, service, sizeof(service), version, sizeof(version)));
    ogs_sbi_request_free(request);

    /* the NF is set up to accept the tokens of one NRF, by its key */
    config->issuer = NRF_ID;
    config->issuer_public_key = pubfile;

    expect_response("no token", tmgi, NULL, 401, challenge, NULL);
    expect_response("not a bearer token", tmgi, "Basic dXNlcjpwYXNz", 401, challenge, NULL);
    expect_response("garbage", tmgi, "Bearer abc", 401, challenge_invalid, NULL);
    /* a request that no token protects is let through whatever it carries */
    expect_response("notification", "/nchf-convergedcharging/v3/mbs-charging-notify/1", NULL, 0, NULL, NULL);
    expect_response("the NRF API", "/nnrf-nfm/v1/nf-instances", NULL, 0, NULL, NULL);

    good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, "nmbsmf-tmgi", 1060);
    auth = ogs_msprintf("Bearer %s", good);
    expect_response("good token", tmgi, auth, 0, NULL, NULL);
    ogs_free(auth);
    ogs_free(good);

    good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, "nmbsmf-tmgi", 1000);
    auth = ogs_msprintf("Bearer %s", good);
    expect_response("expired", tmgi, auth, 401, challenge_invalid, NULL);
    ogs_free(auth);
    ogs_free(good);

    good = make_token(other, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, "nmbsmf-tmgi", 1060);
    auth = ogs_msprintf("Bearer %s", good);
    expect_response("signed by another key", tmgi, auth, 401, challenge_invalid, NULL);
    ogs_free(auth);
    ogs_free(good);

    /* the audience is another NF type: 403 with the cause */
    good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_UDM, NULL, "nmbsmf-tmgi", 1060);
    auth = ogs_msprintf("Bearer %s", good);
    expect_response("audience", tmgi, auth, 403, challenge_invalid, "ACCESS_TOKEN_CLAIM_MISMATCH");
    ogs_free(auth);
    ogs_free(good);

    /* the scope of another service: 403 insufficient_scope and the scope that is needed, no ProblemDetails */
    good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, "nmbsmf-mbssession", 1060);
    auth = ogs_msprintf("Bearer %s", good);
    {
        char *insufficient = ogs_msprintf("%s, error=\"insufficient_scope\", scope=\"nmbsmf-tmgi\"", challenge);

        expect_response("scope", tmgi, auth, 403, insufficient, NULL);
        ogs_free(insufficient);
    }
    ogs_free(auth);
    ogs_free(good);

    /* a token without a claim: 401 with the cause and the names of the claims */
    {
        ogs_sbi_oauth2_claims_t claims;
        char *payload, *token;
        ogs_sbi_request_t *r;
        ogs_sbi_response_t *response;

        memset(&claims, 0, sizeof(claims));
        claims.iss = (char *)NRF_ID;
        claims.sub = (char *)SMF_ID;
        claims.is_aud = true;
        claims.aud_nf_type = OpenAPI_nf_type_MB_SMF;
        claims.exp = 1060;          /* no scope */
        payload = ogs_sbi_oauth2_claims_build(&claims);
        token = ogs_sbi_oauth2_jws_sign(key, "k1", payload);
        auth = ogs_msprintf("Bearer %s", token);
        expect_response("claim missing", tmgi, auth, 401, challenge_invalid, "ACCESS_TOKEN_CLAIM_MISSING");
        r = api_request(tmgi, auth);
        response = ogs_sbi_oauth2_server_check(r, "http://127.0.0.4:7777", MBSMF_ID, OpenAPI_nf_type_MB_SMF, 1000);
        CHECK(response && response->http.content && strstr(response->http.content, "\"invalidParams\":[{\"param\":\"scope\"") != NULL);
        if (response) ogs_sbi_response_free(response);
        ogs_sbi_request_free(r);
        ogs_free(auth);
        ogs_free(token);
        ogs_free(payload);
    }

    /* the NF requires a token but has no key to check one with: every request to a protected API is refused */
    ogs_sbi_oauth2_final();
    config->issuer = NRF_ID;
    good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, "nmbsmf-tmgi", 1060);
    auth = ogs_msprintf("Bearer %s", good);
    expect_response("no key to check with", tmgi, auth, 401, challenge_invalid, NULL);
    expect_response("no key, no token", tmgi, NULL, 401, challenge, NULL);
    ogs_free(auth);
    ogs_free(good);

    ogs_sbi_oauth2_final();
    ogs_free(challenge_invalid);
    ogs_free(pubfile);
    ogs_sbi_oauth2_key_free(key);
    ogs_sbi_oauth2_key_free(other);
}


/*
 * The operations of the Nmbsmf_MBSSession API and the resource level scope of each: a path and a method of the OpenAPI file of the API
 * (its operationId), and the scope that its security names besides the service name.
 */
static const struct {
    const char *operation;
    const char *method;
    const char *path;
    const char *scope;
} mbssession_operations[] = {
    { "Create", "POST", "/mbs-sessions", "nmbsmf-mbssession:mbs-sessions" },
    { "Update", "PATCH", "/mbs-sessions/mbs1", "nmbsmf-mbssession:mbs-sessions" },
    { "Release", "DELETE", "/mbs-sessions/mbs1", "nmbsmf-mbssession:mbs-sessions" },
    { "ContextUpdate", "POST", "/mbs-sessions/contexts/update", "nmbsmf-mbssession:mbs-contexts" },
    { "StatusSubscribe", "POST", "/mbs-sessions/subscriptions", "nmbsmf-mbssession:mbs-sessions" },
    { "StatusSubscribeMod", "PATCH", "/mbs-sessions/subscriptions/sub1", "nmbsmf-mbssession:mbs-sessions" },
    { "StatusUnSubscribe", "DELETE", "/mbs-sessions/subscriptions/sub1", "nmbsmf-mbssession:mbs-sessions" },
    { "ContextStatusSubscribe", "POST", "/mbs-sessions/contexts/subscriptions", "nmbsmf-mbssession:mbs-contexts" },
    { "ContextStatusSubscribeMod", "PATCH", "/mbs-sessions/contexts/subscriptions/sub1", "nmbsmf-mbssession:mbs-contexts" },
    { "ContextStatusUnSubscribe", "DELETE", "/mbs-sessions/contexts/subscriptions/sub1", "nmbsmf-mbssession:mbs-contexts" },
};

/*
 * TS 29.532 V19.3.0 clause 6.2.9: “"nmbsmf-mbssession:mbs-sessions" | Access to service operations applying to MBS session resources, i.e. Create, Update, Delete, StatusSubscribe, StatusUnsubscribe”
 * TS 29.532 V19.3.0 clause 6.2.9: “"nmbsmf-mbssession:mbs-contexts" | Access to service operations applying to MBS session context resources, i.e. ContextUpdate, ContextStatusSubscribe, ContextStatusUnsubscribe”
 * TS 29.500 V19.7.1 clause 6.7.3: “- both, the service name of the NF Service, and a string that uniquely represents the type of operation (e.g. create/modify/read), the resource and the service; those two scopes, together, grant access to those operations on resources that require a specific authorization.”
 * TS 29.500 V19.7.1 clause 6.7.3: “- the "scope" attribute shall be set with the scope(s) necessary to access the protected resource.”
 * The setting require_resource_scopes makes the producer ask for those two scopes for an operation that has a resource level scope; without it only the service name is asked for.
 */
static void test_operation_scopes(const char *priv)
{
    ogs_sbi_oauth2_key_t *key = ogs_sbi_oauth2_key_load_private(priv);
    ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();
    char *pubfile = pub_path(priv);
    const char *realm = "http://127.0.0.4:7777/nmbsmf-mbssession/v1";
    const char *service_only = "nmbsmf-mbssession";
    const char *sessions = "nmbsmf-mbssession nmbsmf-mbssession:mbs-sessions";
    const char *contexts = "nmbsmf-mbssession nmbsmf-mbssession:mbs-contexts";
    size_t i;
    char *good, *auth, *uri, *expected;

    CHECK(key != NULL);
    if (!key) return;

    /* the operation of a request: the resource level scope of the API, for each operation of the API and for nothing else */
    for (i = 0; i < OGS_ARRAY_SIZE(mbssession_operations); i++) {
        const char *scope = ogs_sbi_oauth2_operation_scope(
                "nmbsmf-mbssession", mbssession_operations[i].method, mbssession_operations[i].path);

        checks++;
        if (!scope || strcmp(scope, mbssession_operations[i].scope) != 0) {
            failures++;
            fprintf(stderr, "FAIL [%s]: scope [%s], expected [%s]\n", mbssession_operations[i].operation,
                    scope ? scope : "(none)", mbssession_operations[i].scope);
        }
    }
    CHECK_STR("nmbsmf-mbssession:mbs-sessions", ogs_sbi_oauth2_operation_scope("nmbsmf-mbssession", "PATCH", "/mbs-sessions/mbs1?x=1"));
    CHECK(ogs_sbi_oauth2_operation_scope("nmbsmf-mbssession", "GET", "/mbs-sessions") == NULL);
    CHECK(ogs_sbi_oauth2_operation_scope("nmbsmf-mbssession", "PUT", "/mbs-sessions/mbs1") == NULL);
    CHECK(ogs_sbi_oauth2_operation_scope("nmbsmf-mbssession", "POST", "/mbs-sessions/mbs1") == NULL);
    CHECK(ogs_sbi_oauth2_operation_scope("nmbsmf-mbssession", "DELETE", "/mbs-sessions") == NULL);
    CHECK(ogs_sbi_oauth2_operation_scope("nmbsmf-mbssession", "POST", "/mbs-sessions/contexts") == NULL);
    CHECK(ogs_sbi_oauth2_operation_scope("nmbsmf-mbssession", "PATCH", "/mbs-sessions/contexts/update") == NULL);
    CHECK(ogs_sbi_oauth2_operation_scope("nmbsmf-mbssession", "POST", "/mbs-sessions/contexts/update/x") == NULL);
    CHECK(ogs_sbi_oauth2_operation_scope("nmbsmf-mbssession", "DELETE", "/mbs-sessions/subscriptions") == NULL);
    CHECK(ogs_sbi_oauth2_operation_scope("nmbsmf-mbssession", "POST", "/mbs-sessions/") == NULL);
    CHECK(ogs_sbi_oauth2_operation_scope("nmbsmf-mbssession", "POST", "/other") == NULL);
    CHECK(ogs_sbi_oauth2_operation_scope("nmbsmf-mbssession", "POST", "") == NULL);
    CHECK(ogs_sbi_oauth2_operation_scope("nmbsmf-mbssession", NULL, "/mbs-sessions") == NULL);
    CHECK(ogs_sbi_oauth2_operation_scope("nmbsmf-mbssession", "POST", NULL) == NULL);
    CHECK(ogs_sbi_oauth2_operation_scope("nudm-sdm", "POST", "/mbs-sessions") == NULL);
    CHECK(ogs_sbi_oauth2_operation_scope(NULL, "POST", "/mbs-sessions") == NULL);

    config->issuer = NRF_ID;
    config->issuer_public_key = pubfile;

    /* the setting off: the name of the service is enough, as before */
    CHECK(!config->require_resource_scopes);
    good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, service_only, 1060);
    auth = ogs_msprintf("Bearer %s", good);
    for (i = 0; i < OGS_ARRAY_SIZE(mbssession_operations); i++) {
        uri = ogs_msprintf("/nmbsmf-mbssession/v1%s", mbssession_operations[i].path);
        expect_response_as(mbssession_operations[i].method, mbssession_operations[i].operation, uri, auth, 0, NULL, NULL);
        ogs_free(uri);
    }
    ogs_free(auth);
    ogs_free(good);

    /* the setting on */
    config->require_resource_scopes = true;
    for (i = 0; i < OGS_ARRAY_SIZE(mbssession_operations); i++) {
        const char *needed = !strcmp(mbssession_operations[i].scope, "nmbsmf-mbssession:mbs-sessions") ? sessions : contexts;
        const char *other = needed == sessions ? contexts : sessions;

        uri = ogs_msprintf("/nmbsmf-mbssession/v1%s", mbssession_operations[i].path);
        expected = ogs_msprintf("Bearer realm=\"%s\", error=\"insufficient_scope\", scope=\"%s\"", realm, needed);

        /* the name of the service alone, and the scope of the other resources: refused, with both scopes that are needed */
        good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, service_only, 1060);
        auth = ogs_msprintf("Bearer %s", good);
        expect_response_as(mbssession_operations[i].method, mbssession_operations[i].operation, uri, auth, 403, expected, NULL);
        ogs_free(auth);
        ogs_free(good);
        good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, other, 1060);
        auth = ogs_msprintf("Bearer %s", good);
        expect_response_as(mbssession_operations[i].method, mbssession_operations[i].operation, uri, auth, 403, expected, NULL);
        ogs_free(auth);
        ogs_free(good);
        /* the scope of the resources without the name of the service: refused as well */
        good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, mbssession_operations[i].scope, 1060);
        auth = ogs_msprintf("Bearer %s", good);
        expect_response_as(mbssession_operations[i].method, mbssession_operations[i].operation, uri, auth, 403, expected, NULL);
        ogs_free(auth);
        ogs_free(good);
        /* the two scopes of the operation: allowed (also with the other resource scope besides) */
        good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, needed, 1060);
        auth = ogs_msprintf("Bearer %s", good);
        expect_response_as(mbssession_operations[i].method, mbssession_operations[i].operation, uri, auth, 0, NULL, NULL);
        ogs_free(auth);
        ogs_free(good);
        good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL,
                "nmbsmf-mbssession nmbsmf-mbssession:mbs-sessions nmbsmf-mbssession:mbs-contexts", 1060);
        auth = ogs_msprintf("Bearer %s", good);
        expect_response_as(mbssession_operations[i].method, mbssession_operations[i].operation, uri, auth, 0, NULL, NULL);
        ogs_free(auth);
        ogs_free(good);
        /* no token: 401 as before, without the error attribute */
        ogs_free(expected);
        expected = ogs_msprintf("Bearer realm=\"%s\"", realm);
        expect_response_as(mbssession_operations[i].method, mbssession_operations[i].operation, uri, NULL, 401, expected, NULL);
        ogs_free(expected);
        ogs_free(uri);
    }

    /* what is no operation of the API, and the other APIs, are asked for the service name only */
    good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, service_only, 1060);
    auth = ogs_msprintf("Bearer %s", good);
    expect_response_as("GET", "not an operation", "/nmbsmf-mbssession/v1/mbs-sessions", auth, 0, NULL, NULL);
    expect_response_as("PUT", "not an operation", "/nmbsmf-mbssession/v1/mbs-sessions/mbs1", auth, 0, NULL, NULL);
    ogs_free(auth);
    ogs_free(good);
    good = make_token(key, "k1", NRF_ID, SMF_ID, OpenAPI_nf_type_MB_SMF, NULL, "nmbsmf-tmgi", 1060);
    auth = ogs_msprintf("Bearer %s", good);
    expect_response_as("POST", "another API", "/nmbsmf-tmgi/v1/tmgi", auth, 0, NULL, NULL);
    ogs_free(auth);
    ogs_free(good);

    config->require_resource_scopes = false;
    ogs_sbi_oauth2_final();
    ogs_free(pubfile);
    ogs_sbi_oauth2_key_free(key);
}

int main(void)
{
    char *k1, *k2, *p384;
    char cmd[128];

    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_FATAL);
    ogs_sbi_message_init(8, 8);
    if (!mkdtemp(dir)) return 2;
    k1 = write_key_files("k1", true);
    k2 = write_key_files("k2", true);
    p384 = write_key_files("p384", false);

    test_base64url();
    test_jws(k1, k2, p384);
    test_claims();
    test_messages();
    test_producer_check(k1, k2);
    test_93442c597901_fde7423a5c4e_2d286cd361ce_4969d2acba3b_dbc221b3530d_mbs_apis(k1);
    test_cache();
    test_request_helpers();
    test_93e521ff5849_68b038c24e35_5a28ac1fb1bc_server_check(k1, k2);
    test_operation_scopes(k1);

    ogs_free(k1);
    ogs_free(k2);
    ogs_free(p384);
    snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
    if (system(cmd) != 0) fprintf(stderr, "cannot remove %s\n", dir);
    ogs_sbi_message_final();
    ogs_core_terminate();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
