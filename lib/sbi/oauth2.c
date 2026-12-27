/*
 * OAuth 2.0 access tokens of the service based interface: keys and JWS (ES256), the claims, the Nnrf_AccessToken messages,
 * the configuration, the check of a request at the NF service producer and the token cache of the NF service consumer.
 *
 * Basis: 3GPP TS 29.510 V19.8.0 clauses 5.4 and 6.3, 3GPP TS 29.500 V19.7.1 clause 6.7.3, 3GPP TS 33.501 V19.7.0 clause
 * 13.4.1, 3GPP TS 33.210 V19.3.0 clause 6.3.3.
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify it under the terms of the GNU Affero General Public
 * License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later
 * version.
 */

#include "ogs-sbi.h"

#include <openssl/bn.h>
#include <openssl/ecdsa.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

struct ogs_sbi_oauth2_key_s {
    EVP_PKEY *pkey;
};

/* ---------------------------------------------------------------- base64 and base64url */

static const char b64_std[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const char b64_url[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static char *base64_encode(const void *data, size_t length, bool url)
{
    const uint8_t *in = data;
    const char *alphabet = url ? b64_url : b64_std;
    size_t i, o = 0;
    char *out = ogs_malloc(((length + 2) / 3) * 4 + 1);

    ogs_assert(out);
    for (i = 0; i + 2 < length; i += 3) {
        out[o++] = alphabet[in[i] >> 2];
        out[o++] = alphabet[((in[i] & 3) << 4) | (in[i+1] >> 4)];
        out[o++] = alphabet[((in[i+1] & 15) << 2) | (in[i+2] >> 6)];
        out[o++] = alphabet[in[i+2] & 63];
    }
    if (i + 1 == length) {
        out[o++] = alphabet[in[i] >> 2];
        out[o++] = alphabet[(in[i] & 3) << 4];
        if (!url) { out[o++] = '='; out[o++] = '='; }
    } else if (i + 2 == length) {
        out[o++] = alphabet[in[i] >> 2];
        out[o++] = alphabet[((in[i] & 3) << 4) | (in[i+1] >> 4)];
        out[o++] = alphabet[(in[i+1] & 15) << 2];
        if (!url) out[o++] = '=';
    }
    out[o] = '\0';
    return out;
}

static int b64_value(char c, bool url)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == (url ? '-' : '+')) return 62;
    if (c == (url ? '_' : '/')) return 63;
    return -1;
}

/* The standard alphabet accepts the padding, the url alphabet takes none (RFC 7515 appendix C) */
static uint8_t *base64_decode(const char *text, size_t *length, bool url)
{
    size_t n, i, o = 0;
    uint32_t acc = 0;
    int bits = 0;
    uint8_t *out;

    ogs_assert(text);
    ogs_assert(length);

    n = strlen(text);
    if (!url) {
        while (n && text[n-1] == '=') n--;
    }
    if (n % 4 == 1) return NULL;

    out = ogs_malloc(n / 4 * 3 + 4);
    ogs_assert(out);
    for (i = 0; i < n; i++) {
        int v = b64_value(text[i], url);
        if (v < 0) {
            ogs_free(out);
            return NULL;
        }
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[o++] = (uint8_t)((acc >> bits) & 0xff);
        }
    }
    out[o] = '\0';
    *length = o;
    return out;
}

char *ogs_sbi_oauth2_base64url_encode(const void *data, size_t length)
{
    return base64_encode(data, length, true);
}

uint8_t *ogs_sbi_oauth2_base64url_decode(const char *text, size_t *length)
{
    return base64_decode(text, length, true);
}

/* ---------------------------------------------------------------- keys */

static bool key_is_p256(EVP_PKEY *pkey)
{
    char group[64];
    size_t group_len = 0;

    if (EVP_PKEY_base_id(pkey) != EVP_PKEY_EC) return false;
    if (!EVP_PKEY_get_group_name(pkey, group, sizeof(group), &group_len))
        return false;
    return strcmp(group, "prime256v1") == 0;
}

static ogs_sbi_oauth2_key_t *key_wrap(EVP_PKEY *pkey, const char *file)
{
    ogs_sbi_oauth2_key_t *key;

    if (!pkey) {
        ogs_error("[%s] No usable key", file ? file : "(memory)");
        return NULL;
    }
    if (!key_is_p256(pkey)) {
        ogs_error("[%s] The key is not an EC key on P-256 (ES256, "
                "TS 33.210 clause 6.3.3.1)", file ? file : "(memory)");
        EVP_PKEY_free(pkey);
        return NULL;
    }
    key = ogs_calloc(1, sizeof(*key));
    ogs_assert(key);
    key->pkey = pkey;
    return key;
}

ogs_sbi_oauth2_key_t *ogs_sbi_oauth2_key_load_private(const char *pem_file)
{
    BIO *bio;
    EVP_PKEY *pkey;

    ogs_assert(pem_file);
    bio = BIO_new_file(pem_file, "r");
    if (!bio) {
        ogs_error("Cannot open the private key [%s]", pem_file);
        return NULL;
    }
    pkey = PEM_read_bio_PrivateKey(bio, NULL, NULL, NULL);
    BIO_free(bio);
    return key_wrap(pkey, pem_file);
}

ogs_sbi_oauth2_key_t *ogs_sbi_oauth2_key_load_public(const char *pem_file)
{
    BIO *bio;
    EVP_PKEY *pkey;
    X509 *x509;

    ogs_assert(pem_file);
    bio = BIO_new_file(pem_file, "r");
    if (!bio) {
        ogs_error("Cannot open the public key or certificate [%s]", pem_file);
        return NULL;
    }
    pkey = PEM_read_bio_PUBKEY(bio, NULL, NULL, NULL);
    if (!pkey) {
        BIO_reset(bio);
        x509 = PEM_read_bio_X509(bio, NULL, NULL, NULL);
        if (x509) {
            pkey = X509_get_pubkey(x509);
            X509_free(x509);
        }
    }
    BIO_free(bio);
    ERR_clear_error();
    return key_wrap(pkey, pem_file);
}

char *ogs_sbi_oauth2_key_raw_public_key(ogs_sbi_oauth2_key_t *key)
{
    unsigned char *der = NULL;
    int len;
    char *text;

    ogs_assert(key);
    len = i2d_PUBKEY(key->pkey, &der);
    if (len <= 0) return NULL;
    text = base64_encode(der, (size_t)len, false);
    OPENSSL_free(der);
    return text;
}

ogs_sbi_oauth2_key_t *ogs_sbi_oauth2_key_from_raw_public_key(const char *base64)
{
    size_t length = 0;
    uint8_t *der;
    const unsigned char *p;
    EVP_PKEY *pkey;

    ogs_assert(base64);
    der = base64_decode(base64, &length, false);
    if (!der) return NULL;
    p = der;
    pkey = d2i_PUBKEY(NULL, &p, (long)length);
    ogs_free(der);
    ERR_clear_error();
    return key_wrap(pkey, NULL);
}

void ogs_sbi_oauth2_key_free(ogs_sbi_oauth2_key_t *key)
{
    if (!key) return;
    if (key->pkey) EVP_PKEY_free(key->pkey);
    ogs_free(key);
}

/* ---------------------------------------------------------------- JWS, ES256 */

#define ES256_RAW_LEN 64        /* R and S, 32 bytes each (RFC 7518 clause 3.4) */

/* DER ECDSA-Sig-Value -> R || S */
static bool ecdsa_der_to_raw(const uint8_t *der, size_t der_len, uint8_t *raw)
{
    const unsigned char *p = der;
    ECDSA_SIG *sig = d2i_ECDSA_SIG(NULL, &p, (long)der_len);
    const BIGNUM *r, *s;
    bool ok = false;

    if (!sig) return false;
    ECDSA_SIG_get0(sig, &r, &s);
    if (BN_bn2binpad(r, raw, 32) == 32 && BN_bn2binpad(s, raw + 32, 32) == 32)
        ok = true;
    ECDSA_SIG_free(sig);
    return ok;
}

/* R || S -> DER ECDSA-Sig-Value (allocated by OpenSSL) */
static unsigned char *ecdsa_raw_to_der(const uint8_t *raw, int *der_len)
{
    ECDSA_SIG *sig = ECDSA_SIG_new();
    BIGNUM *r = BN_bin2bn(raw, 32, NULL);
    BIGNUM *s = BN_bin2bn(raw + 32, 32, NULL);
    unsigned char *der = NULL;

    if (!sig || !r || !s || !ECDSA_SIG_set0(sig, r, s)) {
        if (r) BN_free(r);
        if (s) BN_free(s);
        if (sig) ECDSA_SIG_free(sig);
        return NULL;
    }
    *der_len = i2d_ECDSA_SIG(sig, &der);
    ECDSA_SIG_free(sig);
    if (*der_len <= 0) return NULL;
    return der;
}

/* The compact serialization of the payload under the header that is given (the object is freed here) */
static char *jws_sign_header(ogs_sbi_oauth2_key_t *private_key, cJSON *header, const char *payload)
{
    char *header_json, *header_b64, *payload_b64, *signing_input, *sig_b64, *token;
    EVP_MD_CTX *ctx;
    size_t der_len = 0;
    uint8_t *der;
    uint8_t raw[ES256_RAW_LEN];

    ogs_assert(private_key);
    ogs_assert(header);
    ogs_assert(payload);

    header_json = cJSON_PrintUnformatted(header);
    cJSON_Delete(header);
    ogs_assert(header_json);

    header_b64 = base64_encode(header_json, strlen(header_json), true);
    payload_b64 = base64_encode(payload, strlen(payload), true);
    ogs_free(header_json);
    signing_input = ogs_msprintf("%s.%s", header_b64, payload_b64);
    ogs_free(header_b64);
    ogs_free(payload_b64);
    ogs_assert(signing_input);

    ctx = EVP_MD_CTX_new();
    ogs_assert(ctx);
    if (EVP_DigestSignInit(ctx, NULL, EVP_sha256(), NULL, private_key->pkey) != 1 ||
            EVP_DigestSign(ctx, NULL, &der_len,
                (const unsigned char *)signing_input, strlen(signing_input)) != 1) {
        ogs_error("EVP_DigestSign() failed");
        EVP_MD_CTX_free(ctx);
        ogs_free(signing_input);
        ERR_clear_error();
        return NULL;
    }
    der = ogs_malloc(der_len);
    ogs_assert(der);
    if (EVP_DigestSign(ctx, der, &der_len,
                (const unsigned char *)signing_input, strlen(signing_input)) != 1 ||
            !ecdsa_der_to_raw(der, der_len, raw)) {
        ogs_error("The signature cannot be built");
        EVP_MD_CTX_free(ctx);
        ogs_free(der);
        ogs_free(signing_input);
        ERR_clear_error();
        return NULL;
    }
    EVP_MD_CTX_free(ctx);
    ogs_free(der);

    sig_b64 = base64_encode(raw, sizeof(raw), true);
    token = ogs_msprintf("%s.%s", signing_input, sig_b64);
    ogs_free(signing_input);
    ogs_free(sig_b64);
    return token;
}

char *ogs_sbi_oauth2_jws_sign(
        ogs_sbi_oauth2_key_t *private_key, const char *kid, const char *payload)
{
    cJSON *header = cJSON_CreateObject();

    ogs_assert(header);
    cJSON_AddStringToObject(header, "alg", "ES256");
    cJSON_AddStringToObject(header, "typ", "JWT");
    if (kid) cJSON_AddStringToObject(header, "kid", kid);
    return jws_sign_header(private_key, header, payload);
}

int ogs_sbi_oauth2_jws_verify(
        ogs_sbi_oauth2_key_t *public_key, const char *expected_kid,
        const char *token, char **payload, char **kid)
{
    const char *dot1, *dot2;
    char *header_b64 = NULL, *signing_input = NULL;
    uint8_t *header_raw = NULL, *payload_raw = NULL, *sig_raw = NULL;
    size_t header_len = 0, payload_len = 0, sig_len = 0;
    cJSON *header = NULL, *alg, *jwk, *hkid;
    EVP_MD_CTX *ctx;
    unsigned char *der;
    int der_len = 0, rv = OGS_ERROR;
    char *kid_copy = NULL;

    ogs_assert(public_key);
    ogs_assert(token);
    ogs_assert(payload);
    *payload = NULL;
    if (kid) *kid = NULL;

    dot1 = strchr(token, '.');
    if (!dot1) return OGS_ERROR;
    dot2 = strchr(dot1 + 1, '.');
    if (!dot2 || strchr(dot2 + 1, '.')) return OGS_ERROR;

    header_b64 = ogs_strndup(token, (size_t)(dot1 - token));
    signing_input = ogs_strndup(token, (size_t)(dot2 - token));
    {
        char *payload_b64 = ogs_strndup(dot1 + 1, (size_t)(dot2 - dot1 - 1));
        header_raw = base64_decode(header_b64, &header_len, true);
        payload_raw = base64_decode(payload_b64, &payload_len, true);
        ogs_free(payload_b64);
    }
    sig_raw = base64_decode(dot2 + 1, &sig_len, true);
    if (!header_raw || !payload_raw || !sig_raw || sig_len != ES256_RAW_LEN)
        goto done;

    /* The header of an access token takes ES256 only (so never "none"), no "jwk", and the "kid" it names has to be the expected one.
     * Basis: 3GPP TS 33.210 V19.3.0, clause 6.3.3.1. */
    header = cJSON_Parse((const char *)header_raw);
    if (!header || !cJSON_IsObject(header)) goto done;
    alg = cJSON_GetObjectItemCaseSensitive(header, "alg");
    if (!cJSON_IsString(alg) || strcmp(alg->valuestring, "ES256") != 0) goto done;
    jwk = cJSON_GetObjectItemCaseSensitive(header, "jwk");
    if (jwk) goto done;
    hkid = cJSON_GetObjectItemCaseSensitive(header, "kid");
    if (hkid && !cJSON_IsString(hkid)) goto done;
    if (expected_kid && (!hkid || strcmp(hkid->valuestring, expected_kid) != 0))
        goto done;
    if (hkid) kid_copy = ogs_strdup(hkid->valuestring);

    der = ecdsa_raw_to_der(sig_raw, &der_len);
    if (!der) goto done;
    ctx = EVP_MD_CTX_new();
    ogs_assert(ctx);
    if (EVP_DigestVerifyInit(ctx, NULL, EVP_sha256(), NULL, public_key->pkey) == 1 &&
            EVP_DigestVerify(ctx, der, (size_t)der_len,
                (const unsigned char *)signing_input, strlen(signing_input)) == 1)
        rv = OGS_OK;
    EVP_MD_CTX_free(ctx);
    OPENSSL_free(der);
    ERR_clear_error();

done:
    if (rv == OGS_OK) {
        *payload = ogs_strdup((const char *)payload_raw);
        if (kid) *kid = kid_copy; else if (kid_copy) ogs_free(kid_copy);
    } else if (kid_copy) {
        ogs_free(kid_copy);
    }
    if (header) cJSON_Delete(header);
    if (header_b64) ogs_free(header_b64);
    if (signing_input) ogs_free(signing_input);
    if (header_raw) ogs_free(header_raw);
    if (payload_raw) ogs_free(payload_raw);
    if (sig_raw) ogs_free(sig_raw);
    return rv;
}

/* ---------------------------------------------------------------- claims */

static void json_add_plmn(cJSON *object, const char *name, const char *mcc, const char *mnc)
{
    cJSON *plmn;

    if (!mcc || !mnc) return;
    plmn = cJSON_AddObjectToObject(object, name);
    ogs_assert(plmn);
    cJSON_AddStringToObject(plmn, "mcc", mcc);
    cJSON_AddStringToObject(plmn, "mnc", mnc);
}

static cJSON *json_snssai_list(const ogs_s_nssai_t *list, int num)
{
    cJSON *array = cJSON_CreateArray();
    int i;

    ogs_assert(array);
    for (i = 0; i < num; i++) {
        cJSON *item = cJSON_CreateObject();
        ogs_assert(item);
        cJSON_AddNumberToObject(item, "sst", list[i].sst);
        if (list[i].sd.v != OGS_S_NSSAI_NO_SD_VALUE) {
            char *sd = ogs_s_nssai_sd_to_string(list[i].sd);
            ogs_assert(sd);
            cJSON_AddStringToObject(item, "sd", sd);
            ogs_free(sd);
        }
        cJSON_AddItemToArray(array, item);
    }
    return array;
}

static int json_parse_snssai_list(cJSON *array, ogs_s_nssai_t *list, int max)
{
    cJSON *item;
    int n = 0;

    if (!cJSON_IsArray(array)) return -1;
    cJSON_ArrayForEach(item, array) {
        cJSON *sst = cJSON_GetObjectItemCaseSensitive(item, "sst");
        cJSON *sd = cJSON_GetObjectItemCaseSensitive(item, "sd");

        if (!cJSON_IsNumber(sst)) return -1;
        if (n >= max) break;
        list[n].sst = (uint8_t)sst->valuedouble;
        list[n].sd.v = OGS_S_NSSAI_NO_SD_VALUE;
        if (cJSON_IsString(sd)) list[n].sd = ogs_s_nssai_sd_from_string(sd->valuestring);
        n++;
    }
    return n;
}

static bool json_parse_plmn(cJSON *object, char **mcc, char **mnc)
{
    cJSON *m, *n;

    if (!cJSON_IsObject(object)) return false;
    m = cJSON_GetObjectItemCaseSensitive(object, "mcc");
    n = cJSON_GetObjectItemCaseSensitive(object, "mnc");
    if (!cJSON_IsString(m) || !cJSON_IsString(n)) return false;
    *mcc = ogs_strdup(m->valuestring);
    *mnc = ogs_strdup(n->valuestring);
    return true;
}

char *ogs_sbi_oauth2_claims_build(const ogs_sbi_oauth2_claims_t *claims)
{
    cJSON *item;
    char *json;

    ogs_assert(claims);
    item = cJSON_CreateObject();
    ogs_assert(item);

    if (claims->iss) cJSON_AddStringToObject(item, "iss", claims->iss);
    if (claims->sub) cJSON_AddStringToObject(item, "sub", claims->sub);
    if (claims->num_of_aud_id) {
        cJSON *aud = cJSON_AddArrayToObject(item, "aud");
        int i;

        ogs_assert(aud);
        for (i = 0; i < claims->num_of_aud_id; i++)
            cJSON_AddItemToArray(aud, cJSON_CreateString(claims->aud_id[i]));
    } else if (claims->aud_nf_type) {
        cJSON_AddStringToObject(item, "aud",
                OpenAPI_nf_type_ToString(claims->aud_nf_type));
    }
    if (claims->scope) cJSON_AddStringToObject(item, "scope", claims->scope);
    cJSON_AddNumberToObject(item, "exp", (double)claims->exp);
    if (claims->is_iat) cJSON_AddNumberToObject(item, "iat", (double)claims->iat);
    json_add_plmn(item, "consumerPlmnId", claims->consumer_mcc, claims->consumer_mnc);
    json_add_plmn(item, "producerPlmnId", claims->producer_mcc, claims->producer_mnc);
    if (claims->num_of_producer_snssai)
        cJSON_AddItemToObject(item, "producerSnssaiList",
                json_snssai_list(claims->producer_snssai, claims->num_of_producer_snssai));
    if (claims->producer_nf_set_id)
        cJSON_AddStringToObject(item, "producerNfSetId", claims->producer_nf_set_id);
    if (claims->source_nf_instance_id)
        cJSON_AddStringToObject(item, "sourceNfInstanceId", claims->source_nf_instance_id);

    json = cJSON_PrintUnformatted(item);
    cJSON_Delete(item);
    return json;
}

int ogs_sbi_oauth2_claims_parse(const char *payload, ogs_sbi_oauth2_claims_t *claims)
{
    cJSON *item, *v;
    int rv = OGS_ERROR;

    ogs_assert(payload);
    ogs_assert(claims);
    memset(claims, 0, sizeof(*claims));

    item = cJSON_Parse(payload);
    if (!item || !cJSON_IsObject(item)) goto done;

    v = cJSON_GetObjectItemCaseSensitive(item, "iss");
    if (v) { if (!cJSON_IsString(v)) goto done; claims->iss = ogs_strdup(v->valuestring); }
    v = cJSON_GetObjectItemCaseSensitive(item, "sub");
    if (v) { if (!cJSON_IsString(v)) goto done; claims->sub = ogs_strdup(v->valuestring); }
    v = cJSON_GetObjectItemCaseSensitive(item, "scope");
    if (v) { if (!cJSON_IsString(v)) goto done; claims->scope = ogs_strdup(v->valuestring); }
    v = cJSON_GetObjectItemCaseSensitive(item, "exp");
    if (v) { if (!cJSON_IsNumber(v)) goto done; claims->exp = (int64_t)v->valuedouble; }
    else claims->exp = -1;      /* absent: told apart from the epoch by ogs_sbi_oauth2_claims_missing() */
    v = cJSON_GetObjectItemCaseSensitive(item, "iat");
    if (v) { if (!cJSON_IsNumber(v)) goto done; claims->is_iat = true; claims->iat = (int64_t)v->valuedouble; }

    v = cJSON_GetObjectItemCaseSensitive(item, "aud");
    if (v) {
        if (cJSON_IsString(v)) {
            claims->is_aud = true;
            claims->aud_nf_type = OpenAPI_nf_type_FromString(v->valuestring);
        } else if (cJSON_IsArray(v)) {
            cJSON *id;
            claims->is_aud = true;
            cJSON_ArrayForEach(id, v) {
                if (!cJSON_IsString(id)) goto done;
                if (claims->num_of_aud_id < OGS_SBI_OAUTH2_MAX_AUDIENCE)
                    claims->aud_id[claims->num_of_aud_id++] = ogs_strdup(id->valuestring);
            }
        } else {
            goto done;
        }
    }

    v = cJSON_GetObjectItemCaseSensitive(item, "consumerPlmnId");
    if (v && !json_parse_plmn(v, &claims->consumer_mcc, &claims->consumer_mnc)) goto done;
    v = cJSON_GetObjectItemCaseSensitive(item, "producerPlmnId");
    if (v && !json_parse_plmn(v, &claims->producer_mcc, &claims->producer_mnc)) goto done;
    v = cJSON_GetObjectItemCaseSensitive(item, "producerSnssaiList");
    if (v) {
        int n = json_parse_snssai_list(v, claims->producer_snssai, OGS_SBI_OAUTH2_MAX_SNSSAI);
        if (n < 0) goto done;
        claims->num_of_producer_snssai = n;
    }
    v = cJSON_GetObjectItemCaseSensitive(item, "producerNfSetId");
    if (v) { if (!cJSON_IsString(v)) goto done; claims->producer_nf_set_id = ogs_strdup(v->valuestring); }
    v = cJSON_GetObjectItemCaseSensitive(item, "sourceNfInstanceId");
    if (v) { if (!cJSON_IsString(v)) goto done; claims->source_nf_instance_id = ogs_strdup(v->valuestring); }

    rv = OGS_OK;
done:
    if (item) cJSON_Delete(item);
    if (rv != OGS_OK) ogs_sbi_oauth2_claims_clear(claims);
    return rv;
}

char *ogs_sbi_oauth2_claims_missing(const ogs_sbi_oauth2_claims_t *claims)
{
    char buf[64];
    char *p = buf;

    ogs_assert(claims);
    buf[0] = '\0';
#define ADD_MISSING(__cOND, __nAME) \
    if (__cOND) p += snprintf(p, sizeof(buf) - (size_t)(p - buf), "%s%s", p == buf ? "" : " ", __nAME)
    ADD_MISSING(!claims->iss, "iss");
    ADD_MISSING(!claims->sub, "sub");
    ADD_MISSING(!claims->is_aud, "aud");
    ADD_MISSING(!claims->scope, "scope");
    ADD_MISSING(claims->exp < 0, "exp");
#undef ADD_MISSING
    return buf[0] ? ogs_strdup(buf) : NULL;
}

void ogs_sbi_oauth2_claims_clear(ogs_sbi_oauth2_claims_t *claims)
{
    int i;

    if (!claims) return;
    if (claims->iss) ogs_free(claims->iss);
    if (claims->sub) ogs_free(claims->sub);
    for (i = 0; i < claims->num_of_aud_id; i++) ogs_free(claims->aud_id[i]);
    if (claims->scope) ogs_free(claims->scope);
    if (claims->consumer_mcc) ogs_free(claims->consumer_mcc);
    if (claims->consumer_mnc) ogs_free(claims->consumer_mnc);
    if (claims->producer_mcc) ogs_free(claims->producer_mcc);
    if (claims->producer_mnc) ogs_free(claims->producer_mnc);
    if (claims->producer_nf_set_id) ogs_free(claims->producer_nf_set_id);
    if (claims->source_nf_instance_id) ogs_free(claims->source_nf_instance_id);
    memset(claims, 0, sizeof(*claims));
}

bool ogs_sbi_oauth2_scope_has(const char *scope, const char *token)
{
    size_t len;
    const char *p;

    if (!scope || !token || !*token) return false;
    len = strlen(token);
    for (p = scope; *p; ) {
        const char *end;

        while (*p == ' ') p++;
        end = p;
        while (*end && *end != ' ') end++;
        if ((size_t)(end - p) == len && strncmp(p, token, len) == 0) return true;
        p = end;
    }
    return false;
}

/*
 * The resource and operation level scopes that a service API defines. The scopes of the APIs that are not listed are not known to
 * the NRF: it refuses them as an invalid scope.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.9.
 */
static const struct {
    const char *service;
    const char *resources[4];
} resource_scope_table[] = {
    { "nmbsmf-mbssession", { "mbs-sessions", "mbs-contexts", NULL, NULL } },
};

bool ogs_sbi_oauth2_resource_scope_is_defined(const char *service, const char *resource)
{
    size_t i;
    int j;

    if (!service || !resource) return false;
    for (i = 0; i < OGS_ARRAY_SIZE(resource_scope_table); i++) {
        if (strcmp(resource_scope_table[i].service, service) != 0) continue;
        for (j = 0; resource_scope_table[i].resources[j]; j++)
            if (strcmp(resource_scope_table[i].resources[j], resource) == 0) return true;
    }
    return false;
}

/* ---------------------------------------------------------------- AccessTokenReq (x-www-form-urlencoded) */

/* The reserved characters of a form value are percent-encoded and the space becomes '+' (TS 29.510 clause 6.3.5.2.2) */
static char *form_encode(const char *text)
{
    char *out = ogs_malloc(strlen(text) * 3 + 1), *o = out;
    const char *p;

    ogs_assert(out);
    for (p = text; *p; p++) {
        unsigned char c = (unsigned char)*p;

        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                c == '-' || c == '_' || c == '.' || c == '~') {
            *o++ = (char)c;
        } else if (c == ' ') {
            *o++ = '+';
        } else {
            *o++ = '%';
            *o++ = "0123456789ABCDEF"[c >> 4];
            *o++ = "0123456789ABCDEF"[c & 15];
        }
    }
    *o = '\0';
    return out;
}

static void form_add(char **body, const char *name, const char *value)
{
    char *encoded = form_encode(value), *next;

    next = ogs_msprintf("%s%s%s=%s", *body ? *body : "", *body ? "&" : "", name, encoded);
    ogs_free(encoded);
    if (*body) ogs_free(*body);
    *body = next;
}

static void form_add_json(char **body, const char *name, cJSON *item)
{
    char *json = cJSON_PrintUnformatted(item);

    cJSON_Delete(item);
    ogs_assert(json);
    form_add(body, name, json);
    ogs_free(json);
}

static cJSON *plmn_object(const char *mcc, const char *mnc)
{
    cJSON *plmn = cJSON_CreateObject();

    ogs_assert(plmn);
    cJSON_AddStringToObject(plmn, "mcc", mcc);
    cJSON_AddStringToObject(plmn, "mnc", mnc);
    return plmn;
}

char *ogs_sbi_oauth2_token_req_build(const ogs_sbi_oauth2_token_req_t *req)
{
    char *body = NULL;

    ogs_assert(req);
    form_add(&body, "grant_type", req->grant_type ? req->grant_type : "client_credentials");
    if (req->nf_instance_id) form_add(&body, "nfInstanceId", req->nf_instance_id);
    if (req->nf_type) form_add(&body, "nfType", OpenAPI_nf_type_ToString(req->nf_type));
    if (req->target_nf_type) form_add(&body, "targetNfType", OpenAPI_nf_type_ToString(req->target_nf_type));
    if (req->scope) form_add(&body, "scope", req->scope);
    if (req->target_nf_instance_id) form_add(&body, "targetNfInstanceId", req->target_nf_instance_id);
    if (req->requester_mcc && req->requester_mnc)
        form_add_json(&body, "requesterPlmn", plmn_object(req->requester_mcc, req->requester_mnc));
    if (req->target_mcc && req->target_mnc)
        form_add_json(&body, "targetPlmn", plmn_object(req->target_mcc, req->target_mnc));
    if (req->num_of_requester_snssai)
        form_add_json(&body, "requesterSnssaiList",
                json_snssai_list(req->requester_snssai, req->num_of_requester_snssai));
    if (req->num_of_target_snssai)
        form_add_json(&body, "targetSnssaiList",
                json_snssai_list(req->target_snssai, req->num_of_target_snssai));
    if (req->target_nf_set_id) form_add(&body, "targetNfSetId", req->target_nf_set_id);
    if (req->requester_fqdn) form_add(&body, "requesterFqdn", req->requester_fqdn);
    return body;
}

int ogs_sbi_oauth2_token_req_parse(const char *body, ogs_sbi_oauth2_token_req_t *req)
{
    char *copy, *saveptr = NULL, *pair;

    ogs_assert(body);
    ogs_assert(req);
    memset(req, 0, sizeof(*req));

    copy = ogs_strdup(body);
    ogs_assert(copy);
    for (pair = ogs_strtok_r(copy, "&", &saveptr); pair; pair = ogs_strtok_r(NULL, "&", &saveptr)) {
        char *eq = strchr(pair, '='), *name, *value;
        cJSON *json;

        if (!eq) continue;
        *eq = '\0';
        name = ogs_sbi_url_decode(pair);
        value = ogs_sbi_url_decode(eq + 1);
        ogs_assert(name && value);

        if (!strcmp(name, "grant_type")) {
            if (!req->grant_type) req->grant_type = ogs_strdup(value);
        } else if (!strcmp(name, "nfInstanceId")) {
            if (!req->nf_instance_id) req->nf_instance_id = ogs_strdup(value);
        } else if (!strcmp(name, "nfType")) {
            req->nf_type = OpenAPI_nf_type_FromString(value);
        } else if (!strcmp(name, "targetNfType")) {
            req->target_nf_type = OpenAPI_nf_type_FromString(value);
        } else if (!strcmp(name, "scope")) {
            if (!req->scope) req->scope = ogs_strdup(value);
        } else if (!strcmp(name, "targetNfInstanceId")) {
            if (!req->target_nf_instance_id) req->target_nf_instance_id = ogs_strdup(value);
        } else if (!strcmp(name, "targetNfSetId")) {
            if (!req->target_nf_set_id) req->target_nf_set_id = ogs_strdup(value);
        } else if (!strcmp(name, "requesterFqdn")) {
            if (!req->requester_fqdn) req->requester_fqdn = ogs_strdup(value);
        } else if (!strcmp(name, "requesterPlmn") || !strcmp(name, "targetPlmn")) {
            json = cJSON_Parse(value);
            if (json) {
                if (!strcmp(name, "requesterPlmn"))
                    json_parse_plmn(json, &req->requester_mcc, &req->requester_mnc);
                else
                    json_parse_plmn(json, &req->target_mcc, &req->target_mnc);
                cJSON_Delete(json);
            }
        } else if (!strcmp(name, "requesterSnssaiList") || !strcmp(name, "targetSnssaiList")) {
            json = cJSON_Parse(value);
            if (json) {
                int n;
                if (!strcmp(name, "requesterSnssaiList")) {
                    n = json_parse_snssai_list(json, req->requester_snssai, OGS_SBI_OAUTH2_MAX_SNSSAI);
                    if (n > 0) req->num_of_requester_snssai = n;
                } else {
                    n = json_parse_snssai_list(json, req->target_snssai, OGS_SBI_OAUTH2_MAX_SNSSAI);
                    if (n > 0) req->num_of_target_snssai = n;
                }
                cJSON_Delete(json);
            }
        }
        /* TS 29.510 clause 5.4.2.2.1: a parameter that is not supported is ignored */
        ogs_free(name);
        ogs_free(value);
    }
    ogs_free(copy);
    return OGS_OK;
}

int ogs_sbi_oauth2_token_req_parse_json(const char *json, ogs_sbi_oauth2_token_req_t *req)
{
    cJSON *item, *v;

    ogs_assert(json);
    ogs_assert(req);
    memset(req, 0, sizeof(*req));

    item = cJSON_Parse(json);
    if (!item || !cJSON_IsObject(item)) {
        if (item) cJSON_Delete(item);
        return OGS_ERROR;
    }
#define JSON_STRING(__nAME, __mEMBER) do { \
        v = cJSON_GetObjectItemCaseSensitive(item, __nAME); \
        if (v) { \
            if (!cJSON_IsString(v)) goto error; \
            req->__mEMBER = ogs_strdup(v->valuestring); \
        } \
    } while (0)
    JSON_STRING("grant_type", grant_type);
    JSON_STRING("nfInstanceId", nf_instance_id);
    JSON_STRING("scope", scope);
    JSON_STRING("targetNfInstanceId", target_nf_instance_id);
    JSON_STRING("targetNfSetId", target_nf_set_id);
    JSON_STRING("requesterFqdn", requester_fqdn);
#undef JSON_STRING
    v = cJSON_GetObjectItemCaseSensitive(item, "nfType");
    if (v) { if (!cJSON_IsString(v)) goto error; req->nf_type = OpenAPI_nf_type_FromString(v->valuestring); }
    v = cJSON_GetObjectItemCaseSensitive(item, "targetNfType");
    if (v) { if (!cJSON_IsString(v)) goto error; req->target_nf_type = OpenAPI_nf_type_FromString(v->valuestring); }
    v = cJSON_GetObjectItemCaseSensitive(item, "requesterPlmn");
    if (v && !json_parse_plmn(v, &req->requester_mcc, &req->requester_mnc)) goto error;
    v = cJSON_GetObjectItemCaseSensitive(item, "targetPlmn");
    if (v && !json_parse_plmn(v, &req->target_mcc, &req->target_mnc)) goto error;
    v = cJSON_GetObjectItemCaseSensitive(item, "requesterSnssaiList");
    if (v) {
        int n = json_parse_snssai_list(v, req->requester_snssai, OGS_SBI_OAUTH2_MAX_SNSSAI);
        if (n < 0) goto error;
        req->num_of_requester_snssai = n;
    }
    v = cJSON_GetObjectItemCaseSensitive(item, "targetSnssaiList");
    if (v) {
        int n = json_parse_snssai_list(v, req->target_snssai, OGS_SBI_OAUTH2_MAX_SNSSAI);
        if (n < 0) goto error;
        req->num_of_target_snssai = n;
    }
    cJSON_Delete(item);
    return OGS_OK;

error:
    cJSON_Delete(item);
    ogs_sbi_oauth2_token_req_clear(req);
    return OGS_ERROR;
}

void ogs_sbi_oauth2_token_req_clear(ogs_sbi_oauth2_token_req_t *req)
{
    if (!req) return;
    if (req->grant_type) ogs_free(req->grant_type);
    if (req->nf_instance_id) ogs_free(req->nf_instance_id);
    if (req->scope) ogs_free(req->scope);
    if (req->target_nf_instance_id) ogs_free(req->target_nf_instance_id);
    if (req->requester_mcc) ogs_free(req->requester_mcc);
    if (req->requester_mnc) ogs_free(req->requester_mnc);
    if (req->target_mcc) ogs_free(req->target_mcc);
    if (req->target_mnc) ogs_free(req->target_mnc);
    if (req->target_nf_set_id) ogs_free(req->target_nf_set_id);
    if (req->requester_fqdn) ogs_free(req->requester_fqdn);
    memset(req, 0, sizeof(*req));
}

const char *ogs_sbi_oauth2_header_get(ogs_hash_t *headers, const char *name)
{
    ogs_hash_index_t *hi;

    if (!headers) return NULL;
    for (hi = ogs_hash_first(headers); hi; hi = ogs_hash_next(hi))
        if (!ogs_strcasecmp(ogs_hash_this_key(hi), name))
            return ogs_hash_this_val(hi);
    return NULL;
}

const char *ogs_sbi_oauth2_request_resource(const ogs_sbi_request_t *request)
{
    const char *p, *end;
    size_t len;

    if (!request || !request->h.uri || !request->h.method ||
            strcmp(request->h.method, OGS_SBI_HTTP_METHOD_POST) != 0)
        return NULL;

    p = request->h.uri;
    /* a full URI carries the scheme and the authority in front of the path */
    if (p[0] != '/') {
        p = strstr(p, "://");
        if (!p) return NULL;
        p = strchr(p + 3, '/');
        if (!p) return NULL;
    }
    end = p + strcspn(p, "?#");
    len = (size_t)(end - p);
    if (len == strlen(OGS_SBI_OAUTH2_TOKEN_URI) && !strncmp(p, OGS_SBI_OAUTH2_TOKEN_URI, len))
        return OGS_SBI_OAUTH2_RESOURCE_TOKEN;
    if (len == strlen(OGS_SBI_OAUTH2_RETRIEVE_KEY_URI) && !strncmp(p, OGS_SBI_OAUTH2_RETRIEVE_KEY_URI, len))
        return OGS_SBI_OAUTH2_RESOURCE_RETRIEVE_KEY;
    return NULL;
}

/* ---------------------------------------------------------------- AccessTokenRsp, AccessTokenErr, RetrieveKey* */

static char *json_print_and_delete(cJSON *item)
{
    char *json = cJSON_PrintUnformatted(item);

    cJSON_Delete(item);
    return json;
}

char *ogs_sbi_oauth2_token_rsp_build(const char *access_token, int expires_in, const char *scope)
{
    cJSON *item = cJSON_CreateObject();

    ogs_assert(item);
    ogs_assert(access_token);
    cJSON_AddStringToObject(item, "access_token", access_token);
    cJSON_AddStringToObject(item, "token_type", "Bearer");
    if (expires_in >= 0) cJSON_AddNumberToObject(item, "expires_in", expires_in);
    if (scope) cJSON_AddStringToObject(item, "scope", scope);
    return json_print_and_delete(item);
}

int ogs_sbi_oauth2_token_rsp_parse(const char *json, char **access_token, int *expires_in, char **scope)
{
    cJSON *item, *v;
    int rv = OGS_ERROR;

    ogs_assert(json);
    ogs_assert(access_token);
    *access_token = NULL;
    if (scope) *scope = NULL;
    if (expires_in) *expires_in = -1;

    item = cJSON_Parse(json);
    if (!item) return OGS_ERROR;
    v = cJSON_GetObjectItemCaseSensitive(item, "access_token");
    if (!cJSON_IsString(v)) goto done;
    *access_token = ogs_strdup(v->valuestring);
    v = cJSON_GetObjectItemCaseSensitive(item, "token_type");
    if (!cJSON_IsString(v) || ogs_strcasecmp(v->valuestring, "Bearer") != 0) goto done;
    v = cJSON_GetObjectItemCaseSensitive(item, "expires_in");
    if (v && expires_in) {
        if (!cJSON_IsNumber(v)) goto done;
        *expires_in = (int)v->valuedouble;
    }
    v = cJSON_GetObjectItemCaseSensitive(item, "scope");
    if (v && scope) {
        if (!cJSON_IsString(v)) goto done;
        *scope = ogs_strdup(v->valuestring);
    }
    rv = OGS_OK;
done:
    cJSON_Delete(item);
    if (rv != OGS_OK) {
        if (*access_token) { ogs_free(*access_token); *access_token = NULL; }
        if (scope && *scope) { ogs_free(*scope); *scope = NULL; }
    }
    return rv;
}

char *ogs_sbi_oauth2_token_err_build(const char *error, const char *error_description)
{
    cJSON *item = cJSON_CreateObject();

    ogs_assert(item);
    ogs_assert(error);
    cJSON_AddStringToObject(item, "error", error);
    if (error_description) cJSON_AddStringToObject(item, "error_description", error_description);
    return json_print_and_delete(item);
}

int ogs_sbi_oauth2_token_err_parse(const char *json, char **error, char **error_description)
{
    cJSON *item, *v;

    ogs_assert(json);
    ogs_assert(error);
    *error = NULL;
    if (error_description) *error_description = NULL;
    item = cJSON_Parse(json);
    if (!item) return OGS_ERROR;
    v = cJSON_GetObjectItemCaseSensitive(item, "error");
    if (!cJSON_IsString(v)) { cJSON_Delete(item); return OGS_ERROR; }
    *error = ogs_strdup(v->valuestring);
    v = cJSON_GetObjectItemCaseSensitive(item, "error_description");
    if (cJSON_IsString(v) && error_description) *error_description = ogs_strdup(v->valuestring);
    cJSON_Delete(item);
    return OGS_OK;
}

char *ogs_sbi_oauth2_retrieve_key_req_build(const char *issuer, const char *kid)
{
    cJSON *item = cJSON_CreateObject(), *params;

    ogs_assert(item);
    ogs_assert(issuer);
    cJSON_AddStringToObject(item, "issuer", issuer);
    params = cJSON_AddObjectToObject(item, "headerParameters");
    ogs_assert(params);
    if (kid) cJSON_AddStringToObject(params, "kid", kid);
    return json_print_and_delete(item);
}

int ogs_sbi_oauth2_retrieve_key_req_parse(const char *json, char **issuer, char **kid)
{
    cJSON *item, *v, *params;

    ogs_assert(json);
    ogs_assert(issuer);
    *issuer = NULL;
    if (kid) *kid = NULL;
    item = cJSON_Parse(json);
    if (!item) return OGS_ERROR;
    v = cJSON_GetObjectItemCaseSensitive(item, "issuer");
    params = cJSON_GetObjectItemCaseSensitive(item, "headerParameters");
    /* issuer and headerParameters (with at least one parameter) are mandatory (table 6.3.5.2.7-1) */
    if (!cJSON_IsString(v) || !cJSON_IsObject(params) || !params->child) {
        cJSON_Delete(item);
        return OGS_ERROR;
    }
    *issuer = ogs_strdup(v->valuestring);
    v = cJSON_GetObjectItemCaseSensitive(params, "kid");
    if (cJSON_IsString(v) && kid) *kid = ogs_strdup(v->valuestring);
    cJSON_Delete(item);
    return OGS_OK;
}

char *ogs_sbi_oauth2_retrieve_key_rsp_build(const char *raw_public_key)
{
    cJSON *item = cJSON_CreateObject();

    ogs_assert(item);
    ogs_assert(raw_public_key);
    cJSON_AddStringToObject(item, "rawPubKey", raw_public_key);
    return json_print_and_delete(item);
}

int ogs_sbi_oauth2_retrieve_key_rsp_parse(const char *json, char **raw_public_key)
{
    cJSON *item, *v;

    ogs_assert(json);
    ogs_assert(raw_public_key);
    *raw_public_key = NULL;
    item = cJSON_Parse(json);
    if (!item) return OGS_ERROR;
    v = cJSON_GetObjectItemCaseSensitive(item, "rawPubKey");
    if (cJSON_IsString(v)) *raw_public_key = ogs_strdup(v->valuestring);
    cJSON_Delete(item);
    return *raw_public_key ? OGS_OK : OGS_ERROR;
}

/* ---------------------------------------------------------------- configuration */

static ogs_sbi_oauth2_config_t config;
static ogs_sbi_oauth2_key_t *signing_key, *issuer_key;
static bool signing_key_tried, issuer_key_tried;

ogs_sbi_oauth2_config_t *ogs_sbi_oauth2_config(void)
{
    return &config;
}

int ogs_sbi_oauth2_parse_config(ogs_yaml_iter_t *oauth2_iter)
{
    ogs_assert(oauth2_iter);

    while (ogs_yaml_iter_next(oauth2_iter)) {
        const char *key = ogs_yaml_iter_key(oauth2_iter);

        ogs_assert(key);
        if (!strcmp(key, "enabled")) {
            config.enabled = ogs_yaml_iter_bool(oauth2_iter);
        } else if (!strcmp(key, "private_key")) {
            config.private_key = ogs_yaml_iter_value(oauth2_iter);
        } else if (!strcmp(key, "public_key") || !strcmp(key, "cert")) {
            config.public_key = ogs_yaml_iter_value(oauth2_iter);
        } else if (!strcmp(key, "kid")) {
            config.kid = ogs_yaml_iter_value(oauth2_iter);
        } else if (!strcmp(key, "token_lifetime")) {
            const char *v = ogs_yaml_iter_value(oauth2_iter);
            if (v) config.token_lifetime = atoi(v);
        } else if (!strcmp(key, "require_token")) {
            config.require_token = ogs_yaml_iter_bool(oauth2_iter);
        } else if (!strcmp(key, "require_resource_scopes")) {
            config.require_resource_scopes = ogs_yaml_iter_bool(oauth2_iter);
        } else if (!strcmp(key, "issuer")) {
            config.issuer = ogs_yaml_iter_value(oauth2_iter);
        } else if (!strcmp(key, "issuer_public_key") || !strcmp(key, "issuer_cert")) {
            config.issuer_public_key = ogs_yaml_iter_value(oauth2_iter);
        } else if (!strcmp(key, "require_requester_info")) {
            config.require_requester_info = ogs_yaml_iter_bool(oauth2_iter);
        } else if (!strcmp(key, "use_token")) {
            config.use_token = ogs_yaml_iter_bool(oauth2_iter);
        } else if (!strcmp(key, "token_per_instance")) {
            config.token_per_instance = ogs_yaml_iter_bool(oauth2_iter);
        } else if (!strcmp(key, "client_credentials_key")) {
            config.client_credentials_key = ogs_yaml_iter_value(oauth2_iter);
        } else if (!strcmp(key, "client_credentials_cert")) {
            config.client_credentials_cert = ogs_yaml_iter_value(oauth2_iter);
        } else if (!strcmp(key, "client_credentials_lifetime")) {
            const char *v = ogs_yaml_iter_value(oauth2_iter);
            if (v) config.client_credentials_lifetime = atoi(v);
        } else if (!strcmp(key, "client_credentials_trust_anchors")) {
            config.client_credentials_trust_anchors = ogs_yaml_iter_value(oauth2_iter);
        } else {
            ogs_warn("unknown oauth2 key `%s`", key);
        }
    }
    if (config.token_lifetime <= 0) config.token_lifetime = OGS_SBI_OAUTH2_DEFAULT_LIFETIME;
    if (config.client_credentials_lifetime <= 0)
        config.client_credentials_lifetime = OGS_SBI_OAUTH2_CCA_DEFAULT_LIFETIME;
    return OGS_OK;
}

ogs_sbi_oauth2_key_t *ogs_sbi_oauth2_signing_key(void)
{
    if (!signing_key && !signing_key_tried && config.private_key) {
        signing_key_tried = true;
        signing_key = ogs_sbi_oauth2_key_load_private(config.private_key);
    }
    return signing_key;
}

ogs_sbi_oauth2_key_t *ogs_sbi_oauth2_issuer_key(void)
{
    if (!issuer_key && !issuer_key_tried && config.issuer_public_key) {
        issuer_key_tried = true;
        issuer_key = ogs_sbi_oauth2_key_load_public(config.issuer_public_key);
    }
    return issuer_key;
}

static void consumer_final(void);
static void cca_final(void);

void ogs_sbi_oauth2_final(void)
{
    consumer_final();
    cca_final();
    ogs_sbi_oauth2_key_free(signing_key);
    ogs_sbi_oauth2_key_free(issuer_key);
    signing_key = issuer_key = NULL;
    signing_key_tried = issuer_key_tried = false;
    ogs_sbi_oauth2_cache_clear();
    memset(&config, 0, sizeof(config));
}

/* ---------------------------------------------------------------- the NF service producer */

/*
 * The WWW-Authenticate challenge (TS 29.500 clause 6.7.3): scheme Bearer (RFC 6750), realm the URI of the service for which the
 * access failed, error only when a token was in the request, scope for insufficient_scope.
 */
static char *challenge(const char *realm, const char *error, const char *scope)
{
    char *header = ogs_msprintf("Bearer realm=\"%s\"", realm ? realm : "");
    char *next;

    ogs_assert(header);
    if (error) {
        next = ogs_msprintf("%s, error=\"%s\"", header, error);
        ogs_free(header);
        header = next;
    }
    if (scope) {
        next = ogs_msprintf("%s, scope=\"%s\"", header, scope);
        ogs_free(header);
        header = next;
    }
    return header;
}

static void reject(ogs_sbi_oauth2_result_t *result, int status, char *www_authenticate,
        const char *cause, const char *invalid_param, const char *detail)
{
    result->status = status;
    result->www_authenticate = www_authenticate;
    result->cause = cause;
    result->invalid_param = invalid_param ? ogs_strdup(invalid_param) : NULL;
    result->detail = detail ? ogs_strdup(detail) : NULL;
}

void ogs_sbi_oauth2_check_request(
        const ogs_sbi_oauth2_check_t *check, const char *authorization, ogs_sbi_oauth2_result_t *result)
{
    const char *token;
    char *payload = NULL, *missing = NULL;
    ogs_sbi_oauth2_claims_t *claims;
    bool audience_ok = false;
    int i;

    ogs_assert(check);
    ogs_assert(result);
    memset(result, 0, sizeof(*result));
    claims = &result->claims;

    /* A request without a token is rejected with a challenge that has a realm and no "error" attribute.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 6.7.3. */
    if (!authorization || ogs_strncasecmp(authorization, "Bearer ", 7) != 0) {
        reject(result, OGS_SBI_HTTP_STATUS_UNAUTHORIZED, challenge(check->realm, NULL, NULL),
                NULL, NULL, "No access token");
        return;
    }
    token = authorization + 7;
    while (*token == ' ') token++;

    if (!check->key) {
        reject(result, OGS_SBI_HTTP_STATUS_UNAUTHORIZED, challenge(check->realm, "invalid_token", NULL),
                NULL, NULL, "No key to verify the access token");
        return;
    }

    /* The integrity of the token is verified first, then its claims.
     * Basis: 3GPP TS 33.501 V19.7.0, clause 13.4.1.1.2. */
    if (ogs_sbi_oauth2_jws_verify(check->key, NULL, token, &payload, NULL) != OGS_OK) {
        reject(result, OGS_SBI_HTTP_STATUS_UNAUTHORIZED, challenge(check->realm, "invalid_token", NULL),
                NULL, NULL, "Invalid access token");
        return;
    }
    if (ogs_sbi_oauth2_claims_parse(payload, claims) != OGS_OK) {
        ogs_free(payload);
        reject(result, OGS_SBI_HTTP_STATUS_UNAUTHORIZED, challenge(check->realm, "invalid_token", NULL),
                NULL, NULL, "Malformed claims");
        return;
    }
    ogs_free(payload);

    missing = ogs_sbi_oauth2_claims_missing(claims);
    if (missing) {
        reject(result, OGS_SBI_HTTP_STATUS_UNAUTHORIZED, challenge(check->realm, "invalid_token", NULL),
                "ACCESS_TOKEN_CLAIM_MISSING", missing, "Claim missing in the access token");
        ogs_free(missing);
        return;
    }

    /* The issuer claim has to be the NRF that is allowed to issue tokens to this NF, and the token must not have expired.
     * Basis: 3GPP TS 33.501 V19.7.0, clause 13.4.1.1.2. */
    if (check->issuer && strcmp(claims->iss, check->issuer) != 0) {
        reject(result, OGS_SBI_HTTP_STATUS_UNAUTHORIZED, challenge(check->realm, "invalid_token", NULL),
                NULL, NULL, "Unexpected issuer");
        return;
    }
    if (check->now >= claims->exp) {
        reject(result, OGS_SBI_HTTP_STATUS_UNAUTHORIZED, challenge(check->realm, "invalid_token", NULL),
                NULL, NULL, "The access token has expired");
        return;
    }

    /* The audience claim is the own NF instance id or the own NF type; a mismatch is a 403 with ACCESS_TOKEN_CLAIM_MISMATCH.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 6.7.3. */
    if (claims->num_of_aud_id) {
        for (i = 0; i < claims->num_of_aud_id; i++)
            if (check->own_nf_instance_id && !strcmp(claims->aud_id[i], check->own_nf_instance_id))
                audience_ok = true;
    } else if (claims->aud_nf_type && claims->aud_nf_type == check->own_nf_type) {
        audience_ok = true;
    }
    if (!audience_ok) {
        reject(result, OGS_SBI_HTTP_STATUS_FORBIDDEN, challenge(check->realm, "invalid_token", NULL),
                "ACCESS_TOKEN_CLAIM_MISMATCH", "aud", "The audience is not this NF");
        return;
    }

    /* A list of S-NSSAIs in the claims: at least one has to be served by this NF.
     * Basis: 3GPP TS 33.501 V19.7.0, clause 13.4.1.1.2. */
    if (claims->num_of_producer_snssai && check->num_of_own_snssai) {
        bool served = false;
        int j;

        for (i = 0; i < claims->num_of_producer_snssai && !served; i++)
            for (j = 0; j < check->num_of_own_snssai && !served; j++)
                if (claims->producer_snssai[i].sst == check->own_snssai[j].sst &&
                    claims->producer_snssai[i].sd.v == check->own_snssai[j].sd.v)
                    served = true;
        if (!served) {
            reject(result, OGS_SBI_HTTP_STATUS_FORBIDDEN, challenge(check->realm, "invalid_token", NULL),
                    "ACCESS_TOKEN_CLAIM_MISMATCH", "producerSnssaiList", "No S-NSSAI of the token is served");
            return;
        }
    }

    /* A token without the scope of the service is a 403 with error "insufficient_scope" and the scope that is needed.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 6.7.3. */
    if (check->service_name && !ogs_sbi_oauth2_scope_has(claims->scope, check->service_name)) {
        char *needed = check->operation_scope ?
            ogs_msprintf("%s %s", check->service_name, check->operation_scope) : ogs_strdup(check->service_name);

        ogs_assert(needed);
        reject(result, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                challenge(check->realm, "insufficient_scope", needed),
                NULL, NULL, "The access token does not carry the scope of the service");
        ogs_free(needed);
        return;
    }

    /* An operation with a resource level scope needs that scope as well as the name of the service, when the NF is set to ask for it:
     * the two together grant access to the operations on resources that require a specific authorization, and the scopes that are
     * necessary are named in the challenge.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 6.7.3. */
    if (check->service_name && check->operation_scope && !ogs_sbi_oauth2_scope_has(claims->scope, check->operation_scope)) {
        char *needed = ogs_msprintf("%s %s", check->service_name, check->operation_scope);

        ogs_assert(needed);
        reject(result, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                challenge(check->realm, "insufficient_scope", needed),
                NULL, NULL, "The access token does not carry the scope of the operation");
        ogs_free(needed);
        return;
    }

    result->status = 0;
}

void ogs_sbi_oauth2_result_clear(ogs_sbi_oauth2_result_t *result)
{
    if (!result) return;
    if (result->www_authenticate) ogs_free(result->www_authenticate);
    if (result->invalid_param) ogs_free(result->invalid_param);
    if (result->detail) ogs_free(result->detail);
    ogs_sbi_oauth2_claims_clear(&result->claims);
    memset(result, 0, sizeof(*result));
}

/* ---------------------------------------------------------------- the check of a request at the NF service producer */

/* A path segment of the request URI: the start and the length of the segment that begins at *path; *path moves to the next */
static bool next_segment(const char **path, const char **segment, size_t *length)
{
    const char *p = *path;

    if (!p || *p != '/') return false;
    p++;
    *segment = p;
    p += strcspn(p, "/?#");
    *length = (size_t)(p - *segment);
    *path = p;
    return true;
}

static bool segment_is(const char *segment, size_t length, const char *name)
{
    return length == strlen(name) && strncmp(segment, name, length) == 0;
}

/*
 * The operations of the Nmbsmf_MBSSession API, with the paths and the methods of its OpenAPI file, and the scope that the security
 * of each names besides the service name: Create, Update, Release (Delete), StatusSubscribe, StatusSubscribeMod and
 * StatusUnSubscribe are for "mbs-sessions"; ContextUpdate, ContextStatusSubscribe, ContextStatusSubscribeMod and
 * ContextStatusUnSubscribe are for "mbs-contexts". A request that is none of them (another method or path) has no scope.
 */
static const char *mbssession_operation_scope(const char *method, const char *path)
{
    const char *sessions = "nmbsmf-mbssession:mbs-sessions", *contexts = "nmbsmf-mbssession:mbs-contexts";
    const char *segment[5];
    size_t length[5];
    int n = 0, i;
    bool post = !strcmp(method, OGS_SBI_HTTP_METHOD_POST);
    bool modify = !strcmp(method, OGS_SBI_HTTP_METHOD_PATCH) || !strcmp(method, OGS_SBI_HTTP_METHOD_DELETE);

    while (n < 5 && next_segment(&path, &segment[n], &length[n])) n++;
    if (n == 0 || n > 4) return NULL;
    /* the path ends here, or at a query or a fragment */
    if (*path != '\0' && *path != '?' && *path != '#') return NULL;
    for (i = 0; i < n; i++)
        if (length[i] == 0) return NULL;
    if (!segment_is(segment[0], length[0], "mbs-sessions")) return NULL;

    switch (n) {
    case 1:     /* /mbs-sessions: Create */
        return post ? sessions : NULL;
    case 2:
        /* /mbs-sessions/subscriptions: StatusSubscribe; /mbs-sessions/contexts is no resource of the API */
        if (segment_is(segment[1], length[1], "subscriptions")) return post ? sessions : NULL;
        if (segment_is(segment[1], length[1], "contexts")) return NULL;
        /* /mbs-sessions/{mbsSessionRef}: Update, Release */
        return modify ? sessions : NULL;
    case 3:
        /* /mbs-sessions/subscriptions/{subscriptionId}: StatusSubscribeMod, StatusUnSubscribe */
        if (segment_is(segment[1], length[1], "subscriptions")) return modify ? sessions : NULL;
        if (!segment_is(segment[1], length[1], "contexts")) return NULL;
        /* /mbs-sessions/contexts/update: ContextUpdate; /mbs-sessions/contexts/subscriptions: ContextStatusSubscribe */
        if (segment_is(segment[2], length[2], "update") || segment_is(segment[2], length[2], "subscriptions"))
            return post ? contexts : NULL;
        return NULL;
    case 4:
        /* /mbs-sessions/contexts/subscriptions/{subscriptionId}: ContextStatusSubscribeMod, ContextStatusUnSubscribe */
        if (segment_is(segment[1], length[1], "contexts") && segment_is(segment[2], length[2], "subscriptions"))
            return modify ? contexts : NULL;
        return NULL;
    default:
        return NULL;
    }
}

const char *ogs_sbi_oauth2_operation_scope(const char *service, const char *method, const char *path)
{
    if (!service || !method || !path) return NULL;
    if (strcmp(service, "nmbsmf-mbssession") == 0) return mbssession_operation_scope(method, path);
    return NULL;
}

bool ogs_sbi_oauth2_request_service(
        const ogs_sbi_request_t *request, char *service, size_t service_size, char *version, size_t version_size)
{
    const char *path, *segment;
    size_t length;
    int service_id;

    if (!request || !request->h.uri) return false;
    path = request->h.uri;
    /* a full URI carries the scheme and the authority in front of the path */
    if (path[0] != '/') {
        path = strstr(path, "://");
        if (!path) return false;
        path = strchr(path + 3, '/');
        if (!path) return false;
    }

    if (!next_segment(&path, &segment, &length) || length == 0 || length >= service_size) return false;
    memcpy(service, segment, length);
    service[length] = '\0';
    if (!next_segment(&path, &segment, &length) || length == 0 || length >= version_size) return false;
    memcpy(version, segment, length);
    version[length] = '\0';

    /* the id of a service name; the ones from 1000 on are internal (the callbacks) and no ServiceName of TS 29.510 */
    service_id = ogs_sbi_service_name_id_from_string(service);
    if (service_id == OpenAPI_service_name_NULL || service_id >= 1000) return false;
    /* the NRF decides on its own services; the endpoints of Nnrf_AccessToken are the way to a token */
    if (!strncmp(service, "nnrf-", 5)) return false;

    /* the notify operations: OAuth 2.0 access token is not used. Basis: 3GPP TS 29.500 V19.7.1, clause 6.7.3. */
    while (next_segment(&path, &segment, &length))
        if (length >= 6 && !strncmp(segment + length - 6, "notify", 6)) return false;
    return true;
}

/* The part of the URI of a request after the service name and the version of the API, "/mbs-sessions/..."; "" if there is none */
static const char *request_path_after_version(const ogs_sbi_request_t *request)
{
    const char *path = request->h.uri, *segment;
    size_t length;

    if (!path) return "";
    if (path[0] != '/') {
        path = strstr(path, "://");
        if (!path) return "";
        path = strchr(path + 3, '/');
        if (!path) return "";
    }
    if (!next_segment(&path, &segment, &length) || !next_segment(&path, &segment, &length)) return "";
    return path;
}

void ogs_sbi_oauth2_own_identity(const char *service, const char **nf_instance_id, OpenAPI_nf_type_e *nf_type)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    ogs_collocated_nf_instance_t *collocated = NULL;
    OpenAPI_nf_type_e offered_by = OpenAPI_nf_type_NULL;
    int service_id;

    ogs_assert(nf_instance_id);
    ogs_assert(nf_type);
    *nf_instance_id = self ? self->id : NULL;
    *nf_type = self ? self->nf_type : OpenAPI_nf_type_NULL;
    if (!self || !service) return;

    /* the audience of a token for a service of a collocated NF instance names that instance (the MB-SMF of an SMF process) */
    service_id = ogs_sbi_service_name_id_from_string(service);
    if (service_id != OpenAPI_service_name_NULL && service_id < 1000)
        offered_by = ogs_sbi_service_name_to_nf_type(service_id);
    if (offered_by == OpenAPI_nf_type_NULL || offered_by == self->nf_type) return;
    ogs_list_for_each(&self->collocated_nf_list, collocated) {
        if (ogs_nf_type_from_collocated_nf_type(collocated->nf_type) == offered_by) {
            *nf_instance_id = collocated->nf_instance_id;
            *nf_type = offered_by;
            return;
        }
    }
}

ogs_sbi_response_t *ogs_sbi_oauth2_build_rejection(const ogs_sbi_oauth2_result_t *result)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();
    cJSON *problem, *params, *param;
    char *names, *saveptr = NULL, *name;

    ogs_assert(result);
    ogs_assert(response);
    response->status = result->status;
    if (result->www_authenticate)
        ogs_sbi_header_set(response->http.headers, "WWW-Authenticate", result->www_authenticate);
    if (!result->cause) return response;

    /* a claim that is missing or does not match is named in invalidParams. Basis: 3GPP TS 29.500 V19.7.1, clause 6.7.3. */
    problem = cJSON_CreateObject();
    ogs_assert(problem);
    cJSON_AddStringToObject(problem, "title", result->status == OGS_SBI_HTTP_STATUS_UNAUTHORIZED ?
            "Claim missing in the access token" : "Claim of the access token does not match");
    cJSON_AddNumberToObject(problem, "status", result->status);
    if (result->detail) cJSON_AddStringToObject(problem, "detail", result->detail);
    cJSON_AddStringToObject(problem, "cause", result->cause);
    if (result->invalid_param) {
        params = cJSON_AddArrayToObject(problem, "invalidParams");
        ogs_assert(params);
        names = ogs_strdup(result->invalid_param);
        for (name = strtok_r(names, " ", &saveptr); name; name = strtok_r(NULL, " ", &saveptr)) {
            param = cJSON_CreateObject();
            ogs_assert(param);
            cJSON_AddStringToObject(param, "param", name);
            cJSON_AddStringToObject(param, "reason", result->status == OGS_SBI_HTTP_STATUS_UNAUTHORIZED ?
                    "missing claim" : "mismatching claim");
            cJSON_AddItemToArray(params, param);
        }
        ogs_free(names);
    }
    response->http.content = cJSON_PrintUnformatted(problem);
    ogs_assert(response->http.content);
    response->http.content_length = strlen(response->http.content);
    cJSON_Delete(problem);
    ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_PROBLEM_TYPE);
    return response;
}

ogs_sbi_response_t *ogs_sbi_oauth2_server_check(
        const ogs_sbi_request_t *request, const char *api_root,
        const char *own_nf_instance_id, OpenAPI_nf_type_e own_nf_type, int64_t now)
{
    ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();
    ogs_sbi_oauth2_check_t check;
    ogs_sbi_oauth2_result_t result;
    ogs_sbi_response_t *response;
    char service[64], version[16], *realm;

    ogs_assert(request);
    ogs_assert(api_root);
    if (!ogs_sbi_oauth2_request_service(request, service, sizeof(service), version, sizeof(version)))
        return NULL;

    realm = ogs_msprintf("%s/%s/%s", api_root, service, version);
    memset(&check, 0, sizeof(check));
    check.own_nf_instance_id = own_nf_instance_id;
    check.own_nf_type = own_nf_type;
    check.service_name = service;
    /* the resource level scope of the operation of the request, when the NF is set to require it
     * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.9. */
    if (config->require_resource_scopes)
        check.operation_scope = ogs_sbi_oauth2_operation_scope(service, request->h.method, request_path_after_version(request));
    check.realm = realm;
    check.issuer = config->issuer;
    check.key = ogs_sbi_oauth2_issuer_key();
    check.now = now;
    ogs_sbi_oauth2_check_request(&check, ogs_sbi_oauth2_header_get(request->http.headers, "Authorization"), &result);
    ogs_free(realm);
    if (result.status == 0) {
        ogs_sbi_oauth2_result_clear(&result);
        return NULL;
    }

    ogs_warn("[%s] Access token rejected [%d] %s", service, result.status, result.detail ? result.detail : "");
    response = ogs_sbi_oauth2_build_rejection(&result);
    ogs_sbi_oauth2_result_clear(&result);
    return response;
}

bool ogs_sbi_oauth2_server_reject(ogs_sbi_request_t *request, void *data)
{
    ogs_sbi_stream_t *stream;
    ogs_sbi_server_t *server;
    ogs_sbi_response_t *response;
    char service[64], version[16], *api_root;
    const char *own_nf_instance_id = NULL;
    OpenAPI_nf_type_e own_nf_type = OpenAPI_nf_type_NULL;

    ogs_assert(request);
    ogs_assert(data);
    if (!ogs_sbi_oauth2_config()->require_token) return false;
    if (!ogs_sbi_oauth2_request_service(request, service, sizeof(service), version, sizeof(version)))
        return false;

    stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(data));
    if (!stream) {
        ogs_error("STREAM has already been removed [%d]", (int)OGS_POINTER_TO_UINT(data));
        return false;
    }
    server = ogs_sbi_server_from_stream(stream);
    api_root = ogs_sbi_server_uri(server, NULL);
    ogs_assert(api_root);
    ogs_sbi_oauth2_own_identity(service, &own_nf_instance_id, &own_nf_type);

    response = ogs_sbi_oauth2_server_check(request, api_root, own_nf_instance_id, own_nf_type, (int64_t)time(NULL));
    ogs_free(api_root);
    if (!response) return false;
    /* the request is answered either way, it must not reach the state machine as well */
    if (!ogs_sbi_server_send_response(stream, response))
        ogs_error("Cannot send the rejection of a request [%s]", service);
    return true;
}

/* ---------------------------------------------------------------- Client Credentials Assertion */

#define CCA_NF_INSTANCE_URN_PREFIX "urn:uuid:"
#define CCA_CACHE_SIZE 16

typedef struct cca_cache_entry_s {
    OpenAPI_nf_type_e audience;
    char *cca;
    int64_t exp;
} cca_cache_entry_t;

static cca_cache_entry_t cca_cache[CCA_CACHE_SIZE];
static ogs_sbi_oauth2_key_t *cca_key;
static bool cca_key_tried;
static char *cca_x5c;                   /* the JSON text of the x5c array of the chain of this NF */
static bool cca_x5c_tried;

static void cca_final(void)
{
    int i;

    for (i = 0; i < CCA_CACHE_SIZE; i++) {
        if (cca_cache[i].cca) ogs_free(cca_cache[i].cca);
        memset(&cca_cache[i], 0, sizeof(cca_cache[i]));
    }
    ogs_sbi_oauth2_key_free(cca_key);
    cca_key = NULL;
    cca_key_tried = false;
    if (cca_x5c) ogs_free(cca_x5c);
    cca_x5c = NULL;
    cca_x5c_tried = false;
}

/* The certificates of a PEM file, in the order of the file, as the base64 (not base64url) of their DER, for the x5c of the header */
static char *cca_chain_from_file(const char *pem_file)
{
    BIO *bio = BIO_new_file(pem_file, "r");
    cJSON *array;
    X509 *x509;
    char *text;

    if (!bio) {
        ogs_error("Cannot open the certificate of the client credentials [%s]", pem_file);
        return NULL;
    }
    array = cJSON_CreateArray();
    ogs_assert(array);
    while ((x509 = PEM_read_bio_X509(bio, NULL, NULL, NULL)) != NULL) {
        unsigned char *der = NULL;
        int len = i2d_X509(x509, &der);

        if (len > 0) {
            char *b64 = base64_encode(der, (size_t)len, false);

            if (b64) {
                cJSON_AddItemToArray(array, cJSON_CreateString(b64));
                ogs_free(b64);
            }
            OPENSSL_free(der);
        }
        X509_free(x509);
    }
    BIO_free(bio);
    ERR_clear_error();
    if (cJSON_GetArraySize(array) == 0) {
        ogs_error("No certificate in [%s]", pem_file);
        cJSON_Delete(array);
        return NULL;
    }
    text = cJSON_PrintUnformatted(array);
    cJSON_Delete(array);
    return text;
}

/*
 * Why: the consumer proves who it is to the NRF and to the NF service producer with an assertion that it signs with its own key,
 * which carries its NF instance ID as the subject, the time it was made and when it expires, and the NF type of its receiver.
 * Basis: 3GPP TS 33.501 V19.7.0, clause 13.3.8.2.
 */
char *ogs_sbi_oauth2_cca_build(OpenAPI_nf_type_e audience, int64_t now)
{
    ogs_sbi_oauth2_config_t *cfg = ogs_sbi_oauth2_config();
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    cca_cache_entry_t *entry = NULL;
    cJSON *header, *payload, *x5c;
    char *payload_text, *cca;
    int i;

    if (!cfg->client_credentials_key || !cfg->client_credentials_cert || !audience || !self || !self->id)
        return NULL;

    for (i = 0; i < CCA_CACHE_SIZE; i++) {
        if (cca_cache[i].cca && cca_cache[i].audience == audience) {
            if (now + OGS_SBI_OAUTH2_RENEW_MARGIN < cca_cache[i].exp)
                return ogs_strdup(cca_cache[i].cca);
            entry = &cca_cache[i];
            break;
        }
        if (!entry && !cca_cache[i].cca) entry = &cca_cache[i];
    }

    if (!cca_key && !cca_key_tried) {
        cca_key_tried = true;
        cca_key = ogs_sbi_oauth2_key_load_private(cfg->client_credentials_key);
    }
    if (!cca_x5c && !cca_x5c_tried) {
        cca_x5c_tried = true;
        cca_x5c = cca_chain_from_file(cfg->client_credentials_cert);
    }
    if (!cca_key || !cca_x5c) return NULL;

    header = cJSON_CreateObject();
    ogs_assert(header);
    cJSON_AddStringToObject(header, "alg", "ES256");
    cJSON_AddStringToObject(header, "typ", "JWT");
    x5c = cJSON_Parse(cca_x5c);
    ogs_assert(x5c);
    cJSON_AddItemToObject(header, "x5c", x5c);

    payload = cJSON_CreateObject();
    ogs_assert(payload);
    cJSON_AddStringToObject(payload, "sub", self->id);
    cJSON_AddNumberToObject(payload, "iat", (double)now);
    cJSON_AddNumberToObject(payload, "exp", (double)(now + cfg->client_credentials_lifetime));
    cJSON_AddStringToObject(payload, "aud", OpenAPI_nf_type_ToString(audience));
    payload_text = cJSON_PrintUnformatted(payload);
    cJSON_Delete(payload);
    ogs_assert(payload_text);

    cca = jws_sign_header(cca_key, header, payload_text);
    ogs_free(payload_text);
    if (!cca) return NULL;

    if (entry) {
        if (entry->cca) ogs_free(entry->cca);
        entry->audience = audience;
        entry->cca = ogs_strdup(cca);
        entry->exp = now + cfg->client_credentials_lifetime;
    }
    return cca;
}

OpenAPI_nf_type_e ogs_sbi_oauth2_cca_audience(const ogs_sbi_request_t *request)
{
    OpenAPI_nf_type_e target = OpenAPI_nf_type_NULL;
    char scope[64];
    const char *path;

    ogs_assert(request);
    if (ogs_sbi_oauth2_request_needs_token(request, &target, scope, sizeof(scope)))
        return target;
    if (!request->h.uri) return OpenAPI_nf_type_NULL;
    path = request->h.uri;
    if (path[0] != '/') {
        path = strstr(path, "://");
        if (!path) return OpenAPI_nf_type_NULL;
        path = strchr(path + 3, '/');
        if (!path) return OpenAPI_nf_type_NULL;
    }
    /* the services and the endpoints of the NRF */
    if (!strncmp(path, "/nnrf-", 6) || !strncmp(path, "/oauth2/", 8)) return OpenAPI_nf_type_NRF;
    return OpenAPI_nf_type_NULL;
}

void ogs_sbi_oauth2_cca_add_header(ogs_sbi_request_t *request, OpenAPI_nf_type_e audience, int64_t now)
{
    char *cca;

    ogs_assert(request);
    if (!audience) return;
    if (ogs_sbi_oauth2_header_get(request->http.headers, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS)) return;
    cca = ogs_sbi_oauth2_cca_build(audience, now);
    if (!cca) return;
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS, cca);
    ogs_free(cca);
}

/* The NF instance ID that the subjectAltName of the certificate has as a URI-ID, as the URN of TS 33.310; NULL if it has none */
static bool cca_subject_matches_certificate(X509 *cert, const char *subject)
{
    GENERAL_NAMES *names = X509_get_ext_d2i(cert, NID_subject_alt_name, NULL, NULL);
    bool match = false;
    int i;

    if (!names) return false;
    for (i = 0; i < sk_GENERAL_NAME_num(names) && !match; i++) {
        const GENERAL_NAME *name = sk_GENERAL_NAME_value(names, i);
        const unsigned char *uri;
        size_t length, prefix = strlen(CCA_NF_INSTANCE_URN_PREFIX);

        if (name->type != GEN_URI) continue;
        uri = ASN1_STRING_get0_data(name->d.uniformResourceIdentifier);
        length = (size_t)ASN1_STRING_length(name->d.uniformResourceIdentifier);
        if (length > prefix && strncasecmp((const char *)uri, CCA_NF_INSTANCE_URN_PREFIX, prefix) == 0) {
            uri += prefix;
            length -= prefix;
        }
        if (length == strlen(subject) && strncasecmp((const char *)uri, subject, length) == 0)
            match = true;
    }
    GENERAL_NAMES_free(names);
    return match;
}

/* The x5c of the header of a JWS as certificates, the first one the one that signed; NULL when there is none or one cannot be read */
static STACK_OF(X509) *cca_certificates(const char *cca)
{
    const char *dot = strchr(cca, '.');
    char *header_b64;
    uint8_t *header_raw;
    size_t header_len = 0;
    cJSON *header, *x5c, *item;
    STACK_OF(X509) *chain = NULL;

    if (!dot) return NULL;
    header_b64 = ogs_strndup(cca, (size_t)(dot - cca));
    header_raw = base64_decode(header_b64, &header_len, true);
    ogs_free(header_b64);
    if (!header_raw) return NULL;
    header = cJSON_Parse((const char *)header_raw);
    ogs_free(header_raw);
    if (!header) return NULL;
    x5c = cJSON_GetObjectItemCaseSensitive(header, "x5c");
    if (!cJSON_IsArray(x5c) || cJSON_GetArraySize(x5c) < 1) {
        cJSON_Delete(header);
        return NULL;
    }
    chain = sk_X509_new_null();
    cJSON_ArrayForEach(item, x5c) {
        size_t length = 0;
        uint8_t *der;
        const unsigned char *p;
        X509 *x509;

        if (!cJSON_IsString(item)) goto fail;
        der = base64_decode(item->valuestring, &length, false);
        if (!der) goto fail;
        p = der;
        x509 = d2i_X509(NULL, &p, (long)length);
        ogs_free(der);
        if (!x509) goto fail;
        sk_X509_push(chain, x509);
    }
    cJSON_Delete(header);
    return chain;
fail:
    cJSON_Delete(header);
    sk_X509_pop_free(chain, X509_free);
    ERR_clear_error();
    return NULL;
}

int ogs_sbi_oauth2_cca_verify(
        const char *cca, const char *trust_anchors_file, OpenAPI_nf_type_e own_nf_type, int64_t now, char **subject)
{
    STACK_OF(X509) *chain = NULL, *untrusted = NULL;
    X509_STORE *store = NULL;
    X509_STORE_CTX *ctx = NULL;
    X509 *leaf;
    ogs_sbi_oauth2_key_t *key = NULL;
    char *payload = NULL;
    cJSON *claims = NULL, *sub, *exp, *aud;
    bool aud_ok = false;
    int rv = OGS_ERROR, i;

    ogs_assert(cca);
    ogs_assert(subject);
    *subject = NULL;

    /*
     * Why: a receiver that cannot check an assertion does not accept it. The trust anchors are those of the file that the
     * operator names; TS 33.501 refers to the certificate profile of TS 33.310 and to no store of them.
     * Basis: 3GPP TS 33.501 V19.7.0, clause 13.3.8.3.
     */
    if (!trust_anchors_file) return OGS_ERROR;

    chain = cca_certificates(cca);
    if (!chain) return OGS_ERROR;
    leaf = sk_X509_value(chain, 0);

    /* the certificate that signed leads to a trust anchor, at the time of the check */
    store = X509_STORE_new();
    ctx = X509_STORE_CTX_new();
    untrusted = sk_X509_new_null();
    ogs_assert(store && ctx && untrusted);
    for (i = 1; i < sk_X509_num(chain); i++)
        sk_X509_push(untrusted, sk_X509_value(chain, i));
    if (X509_STORE_load_locations(store, trust_anchors_file, NULL) != 1) {
        ogs_error("Cannot read the trust anchors [%s]", trust_anchors_file);
        goto done;
    }
    if (X509_STORE_CTX_init(ctx, store, leaf, untrusted) != 1) goto done;
    X509_STORE_CTX_set_time(ctx, 0, (time_t)now);
    if (X509_verify_cert(ctx) != 1) {
        ogs_warn("The certificate of the assertion does not verify [%s]",
                X509_verify_cert_error_string(X509_STORE_CTX_get_error(ctx)));
        goto done;
    }

    /* the signature of the JWS verifies with the key of that certificate */
    key = key_wrap(X509_get_pubkey(leaf), NULL);
    if (!key) goto done;
    if (ogs_sbi_oauth2_jws_verify(key, NULL, cca, &payload, NULL) != OGS_OK) goto done;

    claims = cJSON_Parse(payload);
    if (!claims || !cJSON_IsObject(claims)) goto done;
    sub = cJSON_GetObjectItemCaseSensitive(claims, "sub");
    exp = cJSON_GetObjectItemCaseSensitive(claims, "exp");
    aud = cJSON_GetObjectItemCaseSensitive(claims, "aud");
    if (!cJSON_IsString(sub) || !cJSON_IsNumber(exp)) goto done;

    /* it has not expired, the timestamp (iat) is not validated, and the audience is the NF type of the receiver */
    if (now >= (int64_t)exp->valuedouble) goto done;
    if (cJSON_IsString(aud)) {
        aud_ok = OpenAPI_nf_type_FromString(aud->valuestring) == own_nf_type;
    } else if (cJSON_IsArray(aud)) {
        cJSON *item;

        cJSON_ArrayForEach(item, aud)
            if (cJSON_IsString(item) && OpenAPI_nf_type_FromString(item->valuestring) == own_nf_type)
                aud_ok = true;
    }
    if (!aud_ok) goto done;

    /* the NF instance ID of the subject is the one of the certificate */
    if (!cca_subject_matches_certificate(leaf, sub->valuestring)) goto done;

    *subject = ogs_strdup(sub->valuestring);
    rv = OGS_OK;
done:
    if (claims) cJSON_Delete(claims);
    if (payload) ogs_free(payload);
    ogs_sbi_oauth2_key_free(key);
    if (ctx) X509_STORE_CTX_free(ctx);
    if (store) X509_STORE_free(store);
    if (untrusted) sk_X509_free(untrusted);
    sk_X509_pop_free(chain, X509_free);
    ERR_clear_error();
    return rv;
}

static ogs_sbi_response_t *cca_rejection(const char *cause, const char *detail)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();
    cJSON *problem = cJSON_CreateObject();

    ogs_assert(response);
    ogs_assert(problem);
    response->status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
    cJSON_AddStringToObject(problem, "title", "Client credentials assertion");
    cJSON_AddNumberToObject(problem, "status", OGS_SBI_HTTP_STATUS_FORBIDDEN);
    cJSON_AddStringToObject(problem, "detail", detail);
    cJSON_AddStringToObject(problem, "cause", cause);
    response->http.content = cJSON_PrintUnformatted(problem);
    ogs_assert(response->http.content);
    response->http.content_length = strlen(response->http.content);
    cJSON_Delete(problem);
    ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_PROBLEM_TYPE);
    return response;
}

/*
 * Why: the receiver verifies the assertion that comes with a request, and the one of the source NF that an SCP adds; a request whose
 * assertion fails is refused with 403 and the cause that tells which, and the subject of an access token has to be the one of
 * the assertion (and its sourceNfInstanceId the one of the source NF).
 * Basis: 3GPP TS 29.500 V19.7.1, clause 6.7.5.2.
 */
ogs_sbi_response_t *ogs_sbi_oauth2_cca_check(
        const ogs_sbi_request_t *request, OpenAPI_nf_type_e own_nf_type, int64_t now)
{
    ogs_sbi_oauth2_config_t *cfg = ogs_sbi_oauth2_config();
    const char *cca, *source_cca, *authorization;
    char *cca_subject = NULL, *source_subject = NULL;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(request);
    cca = ogs_sbi_oauth2_header_get(request->http.headers, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS);
    source_cca = ogs_sbi_oauth2_header_get(request->http.headers, OGS_SBI_CUSTOM_SOURCE_NF_CLIENT_CREDENTIALS);
    if (!cca && !source_cca) return NULL;

    /* a notification: the assertion is for the NF service producer, and the consumer of a notification is not one */
    if (ogs_sbi_oauth2_header_get(request->http.headers, OGS_SBI_CUSTOM_CALLBACK)) return NULL;

    if (cca && ogs_sbi_oauth2_cca_verify(cca, cfg->client_credentials_trust_anchors, own_nf_type, now, &cca_subject) != OGS_OK)
        return cca_rejection("CCA_VERIFICATION_FAILURE", "The client credentials assertion cannot be verified");
    if (source_cca && ogs_sbi_oauth2_cca_verify(
                source_cca, cfg->client_credentials_trust_anchors, own_nf_type, now, &source_subject) != OGS_OK) {
        response = cca_rejection("SOURCE_NF_CCA_VERIFICATION_FAILURE",
                "The client credentials assertion of the source NF cannot be verified");
        goto done;
    }

    /* the claims of the access token are read only from a token that verifies with the key of its issuer */
    authorization = ogs_sbi_oauth2_header_get(request->http.headers, "Authorization");
    if (authorization && ogs_strncasecmp(authorization, "Bearer ", 7) == 0 && ogs_sbi_oauth2_issuer_key()) {
        const char *token = authorization + 7;
        char *payload = NULL;
        ogs_sbi_oauth2_claims_t claims;

        while (*token == ' ') token++;
        if (ogs_sbi_oauth2_jws_verify(ogs_sbi_oauth2_issuer_key(), NULL, token, &payload, NULL) == OGS_OK) {
            if (ogs_sbi_oauth2_claims_parse(payload, &claims) == OGS_OK) {
                if (cca_subject && claims.sub && strcasecmp(claims.sub, cca_subject) != 0)
                    response = cca_rejection("TOKEN_CCA_MISMATCH",
                            "The subject of the access token is not the one of the client credentials assertion");
                else if (source_subject && claims.source_nf_instance_id &&
                        strcasecmp(claims.source_nf_instance_id, source_subject) != 0)
                    response = cca_rejection("TOKEN_SOURCE_NF_CCA_MISMATCH",
                            "The source NF of the access token is not the one of the client credentials assertion of the source NF");
                ogs_sbi_oauth2_claims_clear(&claims);
            }
            ogs_free(payload);
        }
    }

done:
    if (cca_subject) ogs_free(cca_subject);
    if (source_subject) ogs_free(source_subject);
    return response;
}

bool ogs_sbi_oauth2_cca_reject(ogs_sbi_request_t *request, void *data)
{
    ogs_sbi_stream_t *stream;
    ogs_sbi_response_t *response;
    char service[64], version[16];
    const char *own_nf_instance_id = NULL;
    OpenAPI_nf_type_e own_nf_type = OpenAPI_nf_type_NULL;

    ogs_assert(request);
    ogs_assert(data);
    if (!ogs_sbi_oauth2_header_get(request->http.headers, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS) &&
            !ogs_sbi_oauth2_header_get(request->http.headers, OGS_SBI_CUSTOM_SOURCE_NF_CLIENT_CREDENTIALS))
        return false;

    /* the NF type of the receiver: the one that offers the service of the request (an MB-SMF in an SMF process), else the NF itself */
    if (ogs_sbi_oauth2_request_service(request, service, sizeof(service), version, sizeof(version)))
        ogs_sbi_oauth2_own_identity(service, &own_nf_instance_id, &own_nf_type);
    if (!own_nf_type && ogs_sbi_self()->nf_instance)
        own_nf_type = ogs_sbi_self()->nf_instance->nf_type;

    response = ogs_sbi_oauth2_cca_check(request, own_nf_type, (int64_t)time(NULL));
    if (!response) return false;

    stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(data));
    if (!stream) {
        ogs_error("STREAM has already been removed [%d]", (int)OGS_POINTER_TO_UINT(data));
        ogs_sbi_response_free(response);
        return false;
    }
    ogs_warn("Client credentials assertion rejected [%d]", response->status);
    if (!ogs_sbi_server_send_response(stream, response))
        ogs_error("Cannot send the rejection of a request");
    return true;
}

/* ---------------------------------------------------------------- the token cache of the NF service consumer */

typedef struct token_entry_s {
    ogs_lnode_t lnode;
    OpenAPI_nf_type_e target_nf_type;
    char *instance_id;              /* the producer instance of a token for one instance; NULL for a token of an NF type */
    char *scope;
    char *token;
    int64_t expires;                /* seconds since the epoch */
} token_entry_t;

static OGS_LIST(token_list);

static token_entry_t *token_find(OpenAPI_nf_type_e target_nf_type, const char *instance_id, const char *scope)
{
    token_entry_t *entry;

    ogs_list_for_each(&token_list, entry) {
        if (entry->target_nf_type != target_nf_type || strcmp(entry->scope, scope) != 0) continue;
        if ((entry->instance_id == NULL) != (instance_id == NULL)) continue;
        if (!instance_id || !strcmp(entry->instance_id, instance_id)) return entry;
    }
    return NULL;
}

static void token_free(token_entry_t *entry)
{
    ogs_list_remove(&token_list, entry);
    if (entry->instance_id) ogs_free(entry->instance_id);
    ogs_free(entry->scope);
    ogs_free(entry->token);
    ogs_free(entry);
}

static const char *cache_get(OpenAPI_nf_type_e target_nf_type, const char *instance_id, const char *scope, int64_t now)
{
    token_entry_t *entry = token_find(target_nf_type, instance_id, scope);

    if (!entry) return NULL;
    if (now + OGS_SBI_OAUTH2_RENEW_MARGIN >= entry->expires) {
        token_free(entry);
        return NULL;
    }
    return entry->token;
}

static void cache_put(
        OpenAPI_nf_type_e target_nf_type, const char *instance_id, const char *scope, const char *token, int expires_in,
        int64_t now)
{
    token_entry_t *entry = token_find(target_nf_type, instance_id, scope);

    ogs_assert(scope);
    ogs_assert(token);
    if (!entry) {
        entry = ogs_calloc(1, sizeof(*entry));
        ogs_assert(entry);
        entry->target_nf_type = target_nf_type;
        entry->instance_id = instance_id ? ogs_strdup(instance_id) : NULL;
        entry->scope = ogs_strdup(scope);
        ogs_list_add(&token_list, entry);
    } else {
        ogs_free(entry->token);
    }
    entry->token = ogs_strdup(token);
    /* Without expires_in the lifetime is not known, so the default lifetime is the limit.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 5.4.2.2.1. */
    entry->expires = now + (expires_in > 0 ? expires_in : OGS_SBI_OAUTH2_DEFAULT_LIFETIME);
}

static void cache_remove(OpenAPI_nf_type_e target_nf_type, const char *instance_id, const char *scope)
{
    token_entry_t *entry = token_find(target_nf_type, instance_id, scope);

    if (entry) token_free(entry);
}

const char *ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_e target_nf_type, const char *scope, int64_t now)
{
    return cache_get(target_nf_type, NULL, scope, now);
}

void ogs_sbi_oauth2_cache_put(
        OpenAPI_nf_type_e target_nf_type, const char *scope, const char *token, int expires_in, int64_t now)
{
    cache_put(target_nf_type, NULL, scope, token, expires_in, now);
}

void ogs_sbi_oauth2_cache_remove(OpenAPI_nf_type_e target_nf_type, const char *scope)
{
    cache_remove(target_nf_type, NULL, scope);
}

const char *ogs_sbi_oauth2_cache_get_instance(const char *target_nf_instance_id, const char *scope, int64_t now)
{
    ogs_assert(target_nf_instance_id);
    return cache_get(OpenAPI_nf_type_NULL, target_nf_instance_id, scope, now);
}

void ogs_sbi_oauth2_cache_put_instance(
        const char *target_nf_instance_id, const char *scope, const char *token, int expires_in, int64_t now)
{
    ogs_assert(target_nf_instance_id);
    cache_put(OpenAPI_nf_type_NULL, target_nf_instance_id, scope, token, expires_in, now);
}

void ogs_sbi_oauth2_cache_remove_instance(const char *target_nf_instance_id, const char *scope)
{
    ogs_assert(target_nf_instance_id);
    cache_remove(OpenAPI_nf_type_NULL, target_nf_instance_id, scope);
}

void ogs_sbi_oauth2_cache_clear(void)
{
    token_entry_t *entry, *next;

    ogs_list_for_each_safe(&token_list, next, entry)
        token_free(entry);
}

/* ---------------------------------------------------------------- the NF service consumer: a token before the request */

static ogs_sbi_request_t *build_token_request(
        OpenAPI_nf_type_e target_nf_type, const char *target_nf_instance_id, const char *scope)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    ogs_sbi_oauth2_token_req_t req;
    ogs_sbi_request_t *request;
    char *mcc = NULL, *mnc = NULL;

    ogs_assert(scope);
    ogs_assert(self);
    memset(&req, 0, sizeof(req));
    req.grant_type = (char *)"client_credentials";
    req.nf_instance_id = self->id;
    if (target_nf_instance_id) {
        /*
         * for a specific producer instance the request names it; the NF types are for a request for an NF type.
         * Basis: 3GPP TS 29.510 V19.8.0, clause 6.3.5.2.2.
         */
        req.target_nf_instance_id = (char *)target_nf_instance_id;
    } else {
        req.nf_type = self->nf_type;
        req.target_nf_type = target_nf_type;
    }
    req.scope = (char *)scope;
    if (self->num_of_plmn_id) {
        mcc = ogs_plmn_id_mcc_string(&self->plmn_id[0]);
        mnc = ogs_plmn_id_mnc_string(&self->plmn_id[0]);
        req.requester_mcc = mcc;
        req.requester_mnc = mnc;
    }

    request = ogs_sbi_request_new();
    if (!request) {
        if (mcc) ogs_free(mcc);
        if (mnc) ogs_free(mnc);
        return NULL;
    }
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->http.content = ogs_sbi_oauth2_token_req_build(&req);
    ogs_assert(request->http.content);
    request->http.content_length = strlen(request->http.content);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, "application/x-www-form-urlencoded");
    ogs_sbi_header_set(request->http.headers, OGS_SBI_ACCEPT, OGS_SBI_CONTENT_JSON_TYPE);
    /* the request to the NRF carries the assertion of this NF as well, when it has one */
    if (config.client_credentials_key)
        ogs_sbi_oauth2_cca_add_header(request, OpenAPI_nf_type_NRF, (int64_t)time(NULL));
    if (mcc) ogs_free(mcc);
    if (mnc) ogs_free(mnc);
    return request;
}

ogs_sbi_request_t *ogs_sbi_oauth2_build_token_request(OpenAPI_nf_type_e target_nf_type, const char *scope)
{
    return build_token_request(target_nf_type, NULL, scope);
}

ogs_sbi_request_t *ogs_sbi_oauth2_build_token_request_instance(const char *target_nf_instance_id, const char *scope)
{
    ogs_assert(target_nf_instance_id);
    return build_token_request(OpenAPI_nf_type_NULL, target_nf_instance_id, scope);
}

bool ogs_sbi_oauth2_request_needs_token(
        const ogs_sbi_request_t *request, OpenAPI_nf_type_e *target_nf_type, char *scope, size_t scope_size)
{
    char service[64], version[16];
    int service_id;

    ogs_assert(target_nf_type);
    ogs_assert(scope);
    if (!ogs_sbi_oauth2_request_service(request, service, sizeof(service), version, sizeof(version)))
        return false;
    service_id = ogs_sbi_service_name_id_from_string(service);
    *target_nf_type = ogs_sbi_service_name_to_nf_type(service_id);
    if (*target_nf_type == OpenAPI_nf_type_NULL || strlen(service) >= scope_size) return false;
    strcpy(scope, service);
    return true;
}

/* A request that waits for its token, with what it was to be sent with */
typedef struct held_s {
    ogs_lnode_t lnode;
    ogs_sbi_client_t *client;
    ogs_sbi_client_cb_f cb;
    void *data;
    ogs_sbi_request_t *request;         /* a copy: the caller frees its own when ogs_sbi_client_send_request() returns */
    OpenAPI_nf_type_e target_nf_type;
    char instance_id[64];               /* the producer instance of a token for one instance, empty for an NF type */
    char scope[64];
    char *token;                        /* set when the answer of the NRF is in, NULL if there is none */
} held_t;

static OGS_LIST(held_list);             /* the requests that wait for the answer of the NRF */
static OGS_LIST(release_list);          /* the requests whose answer is in, they go from the timer */
static ogs_timer_t *release_timer;

/* What the callback of the token request needs: for which token it was sent */
typedef struct fetch_s {
    OpenAPI_nf_type_e target_nf_type;
    char instance_id[64];
    char scope[64];
} fetch_t;

/* What the callback of a request that was sent with a token needs: to tell the caller, and to drop the token on a challenge */
typedef struct sent_s {
    ogs_sbi_client_cb_f cb;
    void *data;
    OpenAPI_nf_type_e target_nf_type;
    char instance_id[64];
    char scope[64];
    char *token;
} sent_t;

static void held_free(held_t *held)
{
    if (held->request) ogs_sbi_request_free(held->request);
    if (held->token) ogs_free(held->token);
    ogs_free(held);
}

static void consumer_final(void)
{
    held_t *held = NULL, *next = NULL;

    ogs_list_for_each_safe(&held_list, next, held) {
        ogs_list_remove(&held_list, held);
        held_free(held);
    }
    ogs_list_for_each_safe(&release_list, next, held) {
        ogs_list_remove(&release_list, held);
        held_free(held);
    }
    if (release_timer) {
        ogs_timer_delete(release_timer);
        release_timer = NULL;
    }
}

static ogs_sbi_request_t *request_copy(const ogs_sbi_request_t *src)
{
    ogs_sbi_request_t *dst = ogs_sbi_request_new();
    ogs_hash_index_t *hi;

    if (!dst) return NULL;
    dst->h.method = ogs_strdup(src->h.method);
    dst->h.uri = ogs_strdup(src->h.uri);
    for (hi = ogs_hash_first(src->http.headers); hi; hi = ogs_hash_next(hi))
        ogs_sbi_header_set(dst->http.headers, (const char *)ogs_hash_this_key(hi), (const char *)ogs_hash_this_val(hi));
    for (hi = ogs_hash_first(src->http.params); hi; hi = ogs_hash_next(hi))
        ogs_sbi_header_set(dst->http.params, (const char *)ogs_hash_this_key(hi), (const char *)ogs_hash_this_val(hi));
    if (src->http.content && src->http.content_length) {
        dst->http.content = ogs_malloc(src->http.content_length + 1);
        ogs_assert(dst->http.content);
        memcpy(dst->http.content, src->http.content, src->http.content_length);
        dst->http.content[src->http.content_length] = '\0';
        dst->http.content_length = src->http.content_length;
    }
    return dst;
}

/*
 * The callback of a request that carries a token: a producer that answers 401 or 403 with a Bearer challenge has refused the token,
 * so it is not used again (the caller gets the answer as it is, the request is not repeated).
 * Basis: 3GPP TS 29.500 V19.7.1, clause 6.7.3.
 */
static int sent_cb(int status, ogs_sbi_response_t *response, void *data)
{
    sent_t *sent = data;
    int rv;

    if (response && (response->status == OGS_SBI_HTTP_STATUS_UNAUTHORIZED ||
                response->status == OGS_SBI_HTTP_STATUS_FORBIDDEN)) {
        const char *challenge = ogs_sbi_oauth2_header_get(response->http.headers, OGS_SBI_OAUTH2_WWW_AUTHENTICATE);

        if (challenge && !ogs_strncasecmp(challenge, "Bearer", 6)) {
            const char *cached = sent->instance_id[0] ?
                ogs_sbi_oauth2_cache_get_instance(sent->instance_id, sent->scope, 0) :
                ogs_sbi_oauth2_cache_get(sent->target_nf_type, sent->scope, 0);

            /* a newer token of another request stays */
            if (cached && sent->token && !strcmp(cached, sent->token)) {
                if (sent->instance_id[0])
                    ogs_sbi_oauth2_cache_remove_instance(sent->instance_id, sent->scope);
                else
                    ogs_sbi_oauth2_cache_remove(sent->target_nf_type, sent->scope);
            }
            ogs_warn("[%s] The access token was refused [%d]", sent->scope, response->status);
        }
    }
    rv = sent->cb(status, response, sent->data);
    if (sent->token) ogs_free(sent->token);
    ogs_free(sent);
    return rv;
}

/* Sends a request with the token: the Authorization header, and the callback that watches the answer */
static bool send_with_token(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data,
        OpenAPI_nf_type_e target_nf_type, const char *instance_id, const char *scope, const char *token)
{
    sent_t *sent = ogs_calloc(1, sizeof(*sent));
    char *authorization = ogs_msprintf("Bearer %s", token);
    bool rc;

    ogs_assert(sent);
    ogs_assert(authorization);
    if (!ogs_sbi_oauth2_header_get(request->http.headers, "Authorization"))
        ogs_sbi_header_set(request->http.headers, "Authorization", authorization);
    ogs_free(authorization);
    sent->cb = client_cb;
    sent->data = data;
    sent->target_nf_type = target_nf_type;
    if (instance_id) strncpy(sent->instance_id, instance_id, sizeof(sent->instance_id) - 1);
    strncpy(sent->scope, scope, sizeof(sent->scope) - 1);
    sent->token = ogs_strdup(token);
    rc = ogs_sbi_client_send_request_direct(client, sent_cb, request, sent);
    if (!rc) {
        ogs_free(sent->token);
        ogs_free(sent);
    }
    return rc;
}

static bool client_is_known(ogs_sbi_client_t *client)
{
    ogs_sbi_client_t *c = NULL;

    ogs_list_for_each(&ogs_sbi_self()->client_list, c)
        if (c == client) return true;
    return false;
}

/*
 * The requests whose token is there are sent from a timer, not from the callback of the token request: the callback runs inside
 * the processing of the HTTP client (a request that is added to the client from there is not started until the next one comes).
 */
static void release_held(void *data)
{
    held_t *held = NULL, *next = NULL;

    ogs_list_for_each_safe(&release_list, next, held) {
        bool rc;

        ogs_list_remove(&release_list, held);
        if (!client_is_known(held->client)) {
            held_free(held);
            continue;
        }
        if (held->token)
            rc = send_with_token(held->client, held->cb, held->request, held->data,
                    held->target_nf_type, held->instance_id[0] ? held->instance_id : NULL, held->scope, held->token);
        else
            rc = ogs_sbi_client_send_request_direct(held->client, held->cb, held->request, held->data);
        if (!rc) {
            ogs_error("The request that waited for its access token cannot be sent");
            held->cb(OGS_ERROR, NULL, held->data);
        }
        held_free(held);
    }
}

/* The answer of the NRF: the token (or none) for the requests that wait for it */
static int token_cb(int status, ogs_sbi_response_t *response, void *data)
{
    fetch_t *fetch = data;
    char *token = NULL, *scope_granted = NULL;
    int expires_in = -1;
    held_t *held = NULL, *next = NULL;
    bool any = false;

    if (status == OGS_OK && response && response->status == OGS_SBI_HTTP_STATUS_OK && response->http.content &&
            ogs_sbi_oauth2_token_rsp_parse(response->http.content, &token, &expires_in, &scope_granted) == OGS_OK) {
        if (fetch->instance_id[0])
            ogs_sbi_oauth2_cache_put_instance(fetch->instance_id, fetch->scope, token, expires_in, (int64_t)time(NULL));
        else
            ogs_sbi_oauth2_cache_put(fetch->target_nf_type, fetch->scope, token, expires_in, (int64_t)time(NULL));
    } else {
        /* the request is sent without a token, and the producer answers it as it sees fit */
        ogs_warn("[%s] No access token from the NRF [%d:%d]", fetch->scope, status, response ? response->status : 0);
    }
    if (scope_granted) ogs_free(scope_granted);
    if (response) ogs_sbi_response_free(response);

    ogs_list_for_each_safe(&held_list, next, held) {
        if (held->target_nf_type != fetch->target_nf_type || strcmp(held->instance_id, fetch->instance_id) != 0 ||
                strcmp(held->scope, fetch->scope) != 0)
            continue;
        ogs_list_remove(&held_list, held);
        held->token = token ? ogs_strdup(token) : NULL;
        ogs_list_add(&release_list, held);
        any = true;
    }
    if (any) {
        if (!release_timer) {
            release_timer = ogs_timer_add(ogs_app()->timer_mgr, release_held, NULL);
            ogs_assert(release_timer);
        }
        ogs_timer_start(release_timer, 1);
    }
    if (token) ogs_free(token);
    ogs_free(fetch);
    return OGS_OK;
}

/* The NF instance that the client belongs to, other than an NRF: the producer of a request that goes through the client */
static ogs_sbi_nf_instance_t *instance_of_client(ogs_sbi_client_t *client)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_nf_service_t *nf_service = NULL;

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        if (nf_instance->nf_type == OpenAPI_nf_type_NRF || !nf_instance->id) continue;
        if (NF_INSTANCE_CLIENT(nf_instance) == client) return nf_instance;
        ogs_list_for_each(&nf_instance->nf_service_list, nf_service)
            if (nf_service->client == client) return nf_instance;
    }
    return NULL;
}

bool ogs_sbi_oauth2_consumer_send(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data, bool *rc)
{
    OpenAPI_nf_type_e target_nf_type;
    char scope[64];
    char instance_id[64] = "";
    const char *token;
    ogs_sbi_nf_instance_t *nrf_instance = ogs_sbi_self()->nrf_instance;
    ogs_sbi_client_t *nrf_client = nrf_instance ? NF_INSTANCE_CLIENT(nrf_instance) : NULL;
    ogs_sbi_request_t *token_request;
    held_t *held = NULL, *other = NULL;
    fetch_t *fetch;
    char *api_root;
    bool fetching = false;

    ogs_assert(rc);
    /* a request that has an Authorization header, or needs none, is the caller's: it goes as it is */
    if (ogs_sbi_oauth2_header_get(request->http.headers, "Authorization")) return false;
    if (!ogs_sbi_oauth2_request_needs_token(request, &target_nf_type, scope, sizeof(scope))) return false;

    /*
     * With token_per_instance the token is the one of the producer instance of the request, when that instance is known (the NF
     * instance that owns the client); otherwise it is the one of the NF type.
     * Basis: 3GPP TS 33.501 V19.7.0, clause 13.4.1.1.2.
     */
    if (ogs_sbi_oauth2_config()->token_per_instance) {
        ogs_sbi_nf_instance_t *producer = instance_of_client(client);

        if (producer && strlen(producer->id) < sizeof(instance_id)) strcpy(instance_id, producer->id);
    }

    token = instance_id[0] ?
        ogs_sbi_oauth2_cache_get_instance(instance_id, scope, (int64_t)time(NULL)) :
        ogs_sbi_oauth2_cache_get(target_nf_type, scope, (int64_t)time(NULL));
    if (token) {
        *rc = send_with_token(client, client_cb, request, data, target_nf_type,
                instance_id[0] ? instance_id : NULL, scope, token);
        return true;
    }

    if (!nrf_client) {
        ogs_warn("[%s] No NRF to ask for an access token", scope);
        return false;
    }

    /* the request waits for the token; one token request serves all the requests that wait for the same token */
    held = ogs_calloc(1, sizeof(*held));
    ogs_assert(held);
    held->client = client;
    held->cb = client_cb;
    held->data = data;
    held->request = request_copy(request);
    held->target_nf_type = target_nf_type;
    strcpy(held->instance_id, instance_id);
    strncpy(held->scope, scope, sizeof(held->scope) - 1);
    if (!held->request) {
        held_free(held);
        return false;
    }
    ogs_list_for_each(&held_list, other)
        if (other->target_nf_type == target_nf_type && strcmp(other->instance_id, instance_id) == 0 &&
                strcmp(other->scope, scope) == 0)
            fetching = true;
    ogs_list_add(&held_list, held);
    *rc = true;
    if (fetching) return true;

    token_request = instance_id[0] ?
        ogs_sbi_oauth2_build_token_request_instance(instance_id, scope) :
        ogs_sbi_oauth2_build_token_request(target_nf_type, scope);
    api_root = ogs_sbi_client_apiroot(nrf_client);
    if (!token_request || !api_root) {
        if (token_request) ogs_sbi_request_free(token_request);
        if (api_root) ogs_free(api_root);
        ogs_list_remove(&held_list, held);
        held_free(held);
        return false;
    }
    token_request->h.uri = ogs_msprintf("%s%s", api_root, OGS_SBI_OAUTH2_TOKEN_URI);
    ogs_free(api_root);
    fetch = ogs_calloc(1, sizeof(*fetch));
    ogs_assert(fetch);
    fetch->target_nf_type = target_nf_type;
    strcpy(fetch->instance_id, instance_id);
    strncpy(fetch->scope, scope, sizeof(fetch->scope) - 1);
    if (!ogs_sbi_client_send_request_direct(nrf_client, token_cb, token_request, fetch)) {
        ogs_error("[%s] Cannot send the access token request", scope);
        ogs_free(fetch);
        ogs_sbi_request_free(token_request);
        ogs_list_remove(&held_list, held);
        held_free(held);
        return false;
    }
    ogs_sbi_request_free(token_request);
    return true;
}
