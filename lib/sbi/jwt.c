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

#include <math.h>

#include <openssl/bio.h>
#include <openssl/ec.h>
#include <openssl/ecdsa.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

#define MIN_RSA_BITS 2048

/* === Base64url === */

char *ogs_sbi_base64url_encode(const uint8_t *data, size_t len)
{
    char *text = NULL, *p;
    int n;

    ogs_assert(data || !len);
    ogs_assert(len < INT_MAX / 2);

    text = ogs_malloc(4 * ((len + 2) / 3) + 1);
    ogs_assert(text);
    text[0] = 0;
    n = len ? EVP_EncodeBlock((unsigned char *)text, data, len) : 0;
    while (n && text[n - 1] == '=')
        text[--n] = 0;
    for (p = text; *p; p++) {
        if (*p == '+')
            *p = '-';
        else if (*p == '/')
            *p = '_';
    }
    return text;
}

uint8_t *ogs_sbi_base64url_decode(const char *text, size_t text_len, size_t *len)
{
    char *base64 = NULL, *check = NULL;
    uint8_t *data = NULL;
    size_t i, padding = (4 - text_len % 4) % 4;
    int n;

    ogs_assert(text);
    ogs_assert(len);

    if (text_len % 4 == 1 || text_len > OGS_SBI_JWT_MAX_LEN)
        return NULL;

    base64 = ogs_malloc(text_len + padding + 1);
    ogs_assert(base64);
    for (i = 0; i < text_len; i++) {
        if (text[i] == '-') {
            base64[i] = '+';
        } else if (text[i] == '_') {
            base64[i] = '/';
        } else if ((text[i] >= 'A' && text[i] <= 'Z') || (text[i] >= 'a' && text[i] <= 'z') || (text[i] >= '0' && text[i] <= '9')) {
            base64[i] = text[i];
        } else {
            ogs_free(base64);
            return NULL;
        }
    }
    memset(base64 + text_len, '=', padding);
    base64[text_len + padding] = 0;

    data = ogs_malloc((text_len + padding) / 4 * 3 + 1);
    ogs_assert(data);
    n = text_len ? EVP_DecodeBlock(data, (unsigned char *)base64, text_len + padding) : 0;
    ogs_free(base64);
    if (n < 0) {
        ogs_free(data);
        return NULL;
    }
    *len = n - padding;
    data[*len] = 0;

    /* The same data has only one text: the last character has no bits set that are not data */
    check = ogs_sbi_base64url_encode(data, *len);
    if (strlen(check) != text_len || memcmp(check, text, text_len)) {
        ogs_free(data);
        data = NULL;
    }
    ogs_free(check);
    return data;
}

/* === Keys === */

static const char *alg_of_pkey(EVP_PKEY *pkey);
static char *sha256_base64url(const uint8_t *data, size_t len);
static ogs_sbi_jwt_key_t *key_new(EVP_PKEY *pkey, X509 *cert, const char *name);
static void log_openssl_error(const char *what, const char *file);

ogs_sbi_jwt_key_t *ogs_sbi_jwt_key_load_private(const char *key_file, const char *cert_file)
{
    ogs_sbi_jwt_key_t *key = NULL;
    STACK_OF(X509) *chain = NULL;
    EVP_PKEY *pkey = NULL;
    X509 *cert = NULL;
    BIO *bio = NULL;

    ogs_assert(key_file);

    bio = BIO_new_file(key_file, "r");
    if (bio)
        /* No callback would ask the terminal for the password of an encrypted key */
        pkey = PEM_read_bio_PrivateKey(bio, NULL, NULL, (void *)"");
    BIO_free(bio);
    if (!pkey) {
        log_openssl_error("private key", key_file);
        return NULL;
    }

    if (cert_file) {
        cert = ogs_sbi_x509_load(cert_file, &chain);
        if (!cert) {
            log_openssl_error("certificate", cert_file);
            EVP_PKEY_free(pkey);
            return NULL;
        }
        if (X509_check_private_key(cert, pkey) != 1) {
            ogs_error("The private key [%s] is not the one of the certificate [%s]", key_file, cert_file);
            ERR_clear_error();
            sk_X509_pop_free(chain, X509_free);
            X509_free(cert);
            EVP_PKEY_free(pkey);
            return NULL;
        }
    }

    key = key_new(pkey, cert, key_file);
    if (key)
        key->chain = chain;
    else
        sk_X509_pop_free(chain, X509_free);
    return key;
}

ogs_sbi_jwt_key_t *ogs_sbi_jwt_key_load_public(const char *file)
{
    EVP_PKEY *pkey = NULL;
    X509 *cert = NULL;
    BIO *bio = NULL;

    ogs_assert(file);

    cert = ogs_sbi_x509_load(file, NULL);
    if (cert) {
        pkey = X509_get_pubkey(cert);
    } else {
        ERR_clear_error();
        bio = BIO_new_file(file, "r");
        if (bio)
            pkey = PEM_read_bio_PUBKEY(bio, NULL, NULL, NULL);
        BIO_free(bio);
    }
    if (!pkey) {
        log_openssl_error("public key or certificate", file);
        X509_free(cert);
        return NULL;
    }
    return key_new(pkey, cert, file);
}

ogs_sbi_jwt_key_t *ogs_sbi_jwt_key_from_cert(X509 *cert)
{
    EVP_PKEY *pkey = NULL;

    ogs_assert(cert);

    pkey = X509_get_pubkey(cert);
    if (!pkey) {
        ERR_clear_error();
        return NULL;
    }
    X509_up_ref(cert);
    return key_new(pkey, cert, "certificate");
}

void ogs_sbi_jwt_key_set_kid(ogs_sbi_jwt_key_t *key, const char *kid)
{
    ogs_assert(key);
    ogs_assert(kid);

    ogs_free(key->kid);
    key->kid = ogs_strdup(kid);
    ogs_assert(key->kid);
}

void ogs_sbi_jwt_key_free(ogs_sbi_jwt_key_t *key)
{
    if (!key)
        return;

    EVP_PKEY_free(key->pkey);
    X509_free(key->cert);
    sk_X509_pop_free(key->chain, X509_free);
    if (key->kid)
        ogs_free(key->kid);
    if (key->x5t_s256)
        ogs_free(key->x5t_s256);
    if (key->nf_instance_id)
        ogs_free(key->nf_instance_id);
    ogs_free(key);
}

char *ogs_sbi_jwt_key_public_to_base64(ogs_sbi_jwt_key_t *key)
{
    unsigned char *der = NULL;
    char *text = NULL;
    int len;

    ogs_assert(key);

    len = i2d_PUBKEY(key->pkey, &der);
    ogs_assert(len > 0);
    text = ogs_malloc(4 * ((len + 2) / 3) + 1);
    ogs_assert(text);
    EVP_EncodeBlock((unsigned char *)text, der, len);
    OPENSSL_free(der);
    return text;
}

bool ogs_sbi_is_uuid(const char *text)
{
    int i;

    if (!text || strlen(text) != OGS_UUID_FORMATTED_LENGTH)
        return false;
    for (i = 0; i < OGS_UUID_FORMATTED_LENGTH; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (text[i] != '-')
                return false;
        } else if (!isxdigit((unsigned char)text[i]))
            return false;
    }
    return true;
}

char *ogs_sbi_x509_nf_instance_id(X509 *cert, int index)
{
#define URN_UUID "urn:uuid:"
    GENERAL_NAMES *names = NULL;
    char *id = NULL, *p;
    int i;

    ogs_assert(cert);

    names = X509_get_ext_d2i(cert, NID_subject_alt_name, NULL, NULL);
    for (i = 0; i < sk_GENERAL_NAME_num(names) && !id; i++) {
        const GENERAL_NAME *name = sk_GENERAL_NAME_value(names, i);
        const ASN1_IA5STRING *uri;
        char text[sizeof(URN_UUID) + OGS_UUID_FORMATTED_LENGTH];

        if (name->type != GEN_URI)
            continue;
        uri = name->d.uniformResourceIdentifier;
        if (ASN1_STRING_length(uri) != sizeof(text) - 1)
            continue;
        memcpy(text, ASN1_STRING_get0_data(uri), sizeof(text) - 1);
        text[sizeof(text) - 1] = 0;
        if (ogs_strncasecmp(text, URN_UUID, strlen(URN_UUID)) || !ogs_sbi_is_uuid(text + strlen(URN_UUID)) || index--)
            continue;
        id = ogs_strdup(text + strlen(URN_UUID));
        ogs_assert(id);
        for (p = id; *p; p++)
            *p = tolower((unsigned char)*p);
    }
    GENERAL_NAMES_free(names);
    ERR_clear_error();
    return id;
}

/* RFC 9310 section 4: NFTypes ::= SEQUENCE SIZE (1..MAX) OF NFType, and NFType ::= IA5String (SIZE (1..32)) */
bool ogs_sbi_x509_has_nf_type(X509 *cert, const char *nf_type)
{
#define ID_PE_NFTYPE "1.3.6.1.5.5.7.1.34"
    ASN1_OBJECT *oid = OBJ_txt2obj(ID_PE_NFTYPE, 1);
    ASN1_SEQUENCE_ANY *types = NULL;
    int index, i;
    bool found = false;

    ogs_assert(cert);
    ogs_assert(nf_type);
    ogs_assert(oid);

    index = X509_get_ext_by_OBJ(cert, oid, -1);
    if (index >= 0) {
        const ASN1_OCTET_STRING *value = X509_EXTENSION_get_data(X509_get_ext(cert, index));
        const unsigned char *p = ASN1_STRING_get0_data(value);

        types = d2i_ASN1_SEQUENCE_ANY(NULL, &p, ASN1_STRING_length(value));
    }
    for (i = 0; i < sk_ASN1_TYPE_num(types) && !found; i++) {
        const ASN1_TYPE *type = sk_ASN1_TYPE_value(types, i);

        found = type->type == V_ASN1_IA5STRING && ASN1_STRING_length(type->value.ia5string) == (int)strlen(nf_type) &&
            !memcmp(ASN1_STRING_get0_data(type->value.ia5string), nf_type, strlen(nf_type));
    }
    sk_ASN1_TYPE_pop_free(types, ASN1_TYPE_free);
    ASN1_OBJECT_free(oid);
    ERR_clear_error();
    return found;
}

/* The key takes pkey and cert */
static ogs_sbi_jwt_key_t *key_new(EVP_PKEY *pkey, X509 *cert, const char *name)
{
    ogs_sbi_jwt_key_t *key = NULL;
    const char *alg = alg_of_pkey(pkey);
    unsigned char *der = NULL;
    int len;

    len = alg ? i2d_PUBKEY(pkey, &der) : -1;
    if (len <= 0) {
        ogs_error("[%s] is not an EC key on P-256 or P-384, nor an RSA key of %d bits or more", name, MIN_RSA_BITS);
        ERR_clear_error();
        EVP_PKEY_free(pkey);
        X509_free(cert);
        return NULL;
    }

    key = ogs_calloc(1, sizeof(*key));
    ogs_assert(key);
    key->pkey = pkey;
    key->cert = cert;
    key->alg = alg;
    key->kid = sha256_base64url(der, len);
    OPENSSL_free(der);

    if (cert) {
        der = NULL;
        len = i2d_X509(cert, &der);
        ogs_assert(len > 0);
        key->x5t_s256 = sha256_base64url(der, len);
        OPENSSL_free(der);
        key->nf_instance_id = ogs_sbi_x509_nf_instance_id(cert, 0);
    }
    return key;
}

static const char *alg_of_pkey(EVP_PKEY *pkey)
{
    int nid = NID_undef;

    switch (EVP_PKEY_base_id(pkey)) {
    case EVP_PKEY_RSA:
        return EVP_PKEY_bits(pkey) >= MIN_RSA_BITS ? "RS256" : NULL;
    case EVP_PKEY_EC:
        break;
    default:
        return NULL;
    }
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
    {
        char group[64];

        if (EVP_PKEY_get_group_name(pkey, group, sizeof(group), NULL) == 1)
            nid = OBJ_txt2nid(group);
    }
#else
    nid = EC_GROUP_get_curve_name(EC_KEY_get0_group(EVP_PKEY_get0_EC_KEY(pkey)));
#endif
    return nid == NID_X9_62_prime256v1 ? "ES256" : nid == NID_secp384r1 ? "ES384" : NULL;
}

static char *sha256_base64url(const uint8_t *data, size_t len)
{
    uint8_t digest[EVP_MAX_MD_SIZE];
    unsigned int digest_len = 0;

    ogs_assert(EVP_Digest(data, len, digest, &digest_len, EVP_sha256(), NULL) == 1);
    return ogs_sbi_base64url_encode(digest, digest_len);
}

/* The first certificate of the file, and the rest in chain unless it is NULL */
X509 *ogs_sbi_x509_load(const char *file, STACK_OF(X509) **chain)
{
    BIO *bio = BIO_new_file(file, "r");
    X509 *cert = NULL, *next = NULL;

    if (!bio)
        return NULL;
    cert = PEM_read_bio_X509(bio, NULL, NULL, NULL);
    while (cert && chain && (next = PEM_read_bio_X509(bio, NULL, NULL, NULL))) {
        if (!*chain)
            *chain = sk_X509_new_null();
        ogs_assert(*chain);
        ogs_assert(sk_X509_push(*chain, next) > 0);
    }
    if (cert)
        ERR_clear_error();  /* The end of the file */
    BIO_free(bio);
    return cert;
}

static void log_openssl_error(const char *what, const char *file)
{
    char reason[256];

    ERR_error_string_n(ERR_peek_last_error(), reason, sizeof(reason));
    ERR_clear_error();
    ogs_error("Cannot read the %s of [%s]: %s", what, file, reason);
}

/* === Signature === */

static uint8_t *ecdsa_from_der(const uint8_t *der, size_t der_len, size_t n);
static uint8_t *ecdsa_to_der(const uint8_t *raw, size_t raw_len, size_t *der_len);

static const EVP_MD *md_of_alg(const char *alg)
{
    return !strcmp(alg, "ES384") ? EVP_sha384() : EVP_sha256();
}

/* The length of r, and of s, in the signature of RFC 7518 section 3.4; 0 if it is not ECDSA */
static size_t ecdsa_len_of_alg(const char *alg)
{
    return !strcmp(alg, "ES256") ? 32 : !strcmp(alg, "ES384") ? 48 : 0;
}

char *ogs_sbi_jwt_sign(ogs_sbi_jwt_key_t *key, const cJSON *header, const cJSON *claims)
{
    cJSON *jose = NULL;
    char *text = NULL, *header64 = NULL, *claims64 = NULL, *signature64 = NULL, *input = NULL, *token = NULL;
    uint8_t *signature = NULL;
    size_t signature_len = 0, n;
    EVP_MD_CTX *ctx = NULL;

    ogs_assert(key);
    ogs_assert(claims);

    jose = header ? cJSON_Duplicate(header, 1) : cJSON_CreateObject();
    ogs_assert(jose);
    ogs_assert(cJSON_AddStringToObject(jose, "alg", key->alg));
    text = cJSON_PrintUnformatted(jose);
    ogs_assert(text);
    header64 = ogs_sbi_base64url_encode((uint8_t *)text, strlen(text));
    cJSON_free(text);
    cJSON_Delete(jose);

    text = cJSON_PrintUnformatted(claims);
    ogs_assert(text);
    claims64 = ogs_sbi_base64url_encode((uint8_t *)text, strlen(text));
    cJSON_free(text);

    input = ogs_msprintf("%s.%s", header64, claims64);
    ogs_assert(input);

    ctx = EVP_MD_CTX_new();
    ogs_assert(ctx);
    if (EVP_DigestSignInit(ctx, NULL, md_of_alg(key->alg), NULL, key->pkey) == 1 &&
            EVP_DigestSignUpdate(ctx, input, strlen(input)) == 1 &&
            EVP_DigestSignFinal(ctx, NULL, &signature_len) == 1) {
        signature = ogs_malloc(signature_len);
        ogs_assert(signature);
        if (EVP_DigestSignFinal(ctx, signature, &signature_len) != 1) {
            ogs_free(signature);
            signature = NULL;
        }
    }
    EVP_MD_CTX_free(ctx);

    n = ecdsa_len_of_alg(key->alg);
    if (signature && n) {
        uint8_t *raw = ecdsa_from_der(signature, signature_len, n);

        ogs_free(signature);
        signature = raw;
        signature_len = 2 * n;
    }

    if (signature) {
        signature64 = ogs_sbi_base64url_encode(signature, signature_len);
        token = ogs_msprintf("%s.%s", input, signature64);
        ogs_assert(token);
        ogs_free(signature64);
        ogs_free(signature);
    } else {
        ogs_error("Cannot sign a token");
        ERR_clear_error();
    }
    ogs_free(header64);
    ogs_free(claims64);
    ogs_free(input);
    return token;
}

bool ogs_sbi_jwt_verify(const ogs_sbi_jwt_t *jwt, ogs_sbi_jwt_key_t *key)
{
    const char *alg;
    uint8_t *der = NULL;
    const uint8_t *signature;
    size_t signature_len, n;
    EVP_MD_CTX *ctx = NULL;
    bool rc = false;

    ogs_assert(jwt);
    ogs_assert(key);

    alg = ogs_sbi_json_get_string(jwt->header, "alg");
    if (!alg || strcmp(alg, key->alg))
        return false;

    signature = jwt->signature;
    signature_len = jwt->signature_len;
    n = ecdsa_len_of_alg(key->alg);
    if (n) {
        if (signature_len != 2 * n)
            return false;
        der = ecdsa_to_der(signature, signature_len, &signature_len);
        signature = der;
    }

    ctx = EVP_MD_CTX_new();
    ogs_assert(ctx);
    rc = signature && EVP_DigestVerifyInit(ctx, NULL, md_of_alg(key->alg), NULL, key->pkey) == 1 &&
        EVP_DigestVerifyUpdate(ctx, jwt->signing_input, strlen(jwt->signing_input)) == 1 &&
        EVP_DigestVerifyFinal(ctx, (unsigned char *)signature, signature_len) == 1;
    EVP_MD_CTX_free(ctx);
    ERR_clear_error();
    OPENSSL_free(der);
    return rc;
}

static uint8_t *ecdsa_from_der(const uint8_t *der, size_t der_len, size_t n)
{
    ECDSA_SIG *sig = d2i_ECDSA_SIG(NULL, &der, der_len);
    const BIGNUM *r = NULL, *s = NULL;
    uint8_t *raw = NULL;

    if (!sig)
        return NULL;
    ECDSA_SIG_get0(sig, &r, &s);
    raw = ogs_malloc(2 * n);
    ogs_assert(raw);
    ogs_assert(BN_bn2binpad(r, raw, n) == (int)n);
    ogs_assert(BN_bn2binpad(s, raw + n, n) == (int)n);
    ECDSA_SIG_free(sig);
    return raw;
}

/* To be freed with OPENSSL_free() */
static uint8_t *ecdsa_to_der(const uint8_t *raw, size_t raw_len, size_t *der_len)
{
    ECDSA_SIG *sig = ECDSA_SIG_new();
    BIGNUM *r = BN_bin2bn(raw, raw_len / 2, NULL), *s = BN_bin2bn(raw + raw_len / 2, raw_len / 2, NULL);
    unsigned char *der = NULL;
    int len;

    ogs_assert(sig && r && s);
    ogs_assert(ECDSA_SIG_set0(sig, r, s) == 1);
    len = i2d_ECDSA_SIG(sig, &der);
    ECDSA_SIG_free(sig);
    if (len <= 0)
        return NULL;
    *der_len = len;
    return der;
}

/* === Parsing === */

static cJSON *parse_object(const char *text, size_t len);

int ogs_sbi_jwt_parse(ogs_sbi_jwt_t *jwt, const char *text)
{
    const char *payload, *signature;

    ogs_assert(jwt);
    ogs_assert(text);

    memset(jwt, 0, sizeof(*jwt));

    if (strlen(text) > OGS_SBI_JWT_MAX_LEN)
        return OGS_ERROR;
    payload = strchr(text, '.');
    signature = payload ? strchr(payload + 1, '.') : NULL;
    if (!signature || strchr(signature + 1, '.'))
        return OGS_ERROR;

    jwt->header = parse_object(text, payload - text);
    jwt->claims = parse_object(payload + 1, signature - payload - 1);
    jwt->signature = ogs_sbi_base64url_decode(signature + 1, strlen(signature + 1), &jwt->signature_len);
    jwt->signing_input = ogs_strndup(text, signature - text);
    ogs_assert(jwt->signing_input);

    /*
     * RFC 7515 section 4.1.11: a "crit" header parameter lists extensions that the recipient has to understand, and none is; TS 33.210 clause
     * 6.3.3.1 does not allow "jwk".
     */
    if (!jwt->header || !jwt->claims || !jwt->signature || !jwt->signature_len ||
            ogs_sbi_json_get(jwt->header, "crit") || ogs_sbi_json_get(jwt->header, "jwk")) {
        ogs_sbi_jwt_clear(jwt);
        return OGS_ERROR;
    }
    return OGS_OK;
}

void ogs_sbi_jwt_clear(ogs_sbi_jwt_t *jwt)
{
    ogs_assert(jwt);

    cJSON_Delete(jwt->header);
    cJSON_Delete(jwt->claims);
    if (jwt->signature)
        ogs_free(jwt->signature);
    if (jwt->signing_input)
        ogs_free(jwt->signing_input);
    memset(jwt, 0, sizeof(*jwt));
}

bool ogs_sbi_jwt_get_date(const cJSON *claims, const char *name, int64_t *date)
{
    const cJSON *item = ogs_sbi_json_get(claims, name);

    ogs_assert(date);

    /* Up to the year 9999 */
    if (!cJSON_IsNumber(item) || !(item->valuedouble >= 0 && item->valuedouble <= 253402300799.0) ||
            item->valuedouble - (int64_t)item->valuedouble > 0)
        return false;
    *date = item->valuedouble;
    return true;
}

int64_t ogs_sbi_jwt_now(void)
{
    return ogs_time_sec(ogs_time_now());
}

/* RFC 7515 section 4 and RFC 7519 section 4: a member that is repeated makes it invalid */
static cJSON *parse_object(const char *text, size_t len)
{
    const char *end = NULL;
    uint8_t *json = NULL;
    size_t json_len = 0;
    cJSON *object = NULL, *a, *b;
    bool ok = false;

    json = ogs_sbi_base64url_decode(text, len, &json_len);
    if (!json)
        return NULL;
    /* Only the object, with no zero or anything else after it */
    object = cJSON_ParseWithLengthOpts((char *)json, json_len + 1, &end, 1);
    ok = cJSON_IsObject(object) && strlen((char *)json) == json_len;
    for (a = ok ? object->child : NULL; a && ok; a = a->next)
        for (b = a->next; b && ok; b = b->next)
            ok = strcmp(a->string, b->string) != 0;
    ogs_free(json);
    if (!ok) {
        cJSON_Delete(object);
        return NULL;
    }
    return object;
}
