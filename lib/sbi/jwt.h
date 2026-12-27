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

#if !defined(OGS_SBI_INSIDE) && !defined(OGS_SBI_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_SBI_JWT_H
#define OGS_SBI_JWT_H

#include <openssl/evp.h>
#include <openssl/x509.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * JSON Web Token (RFC 7519) in the JWS Compact Serialization (RFC 7515), signed with a private key. The algorithm comes from the key, never from
 * the token: ES256 for a P-256 key, ES384 for P-384 and RS256 for RSA.
 */

/* Longer than any token with a certificate chain; what is longer is not a token */
#define OGS_SBI_JWT_MAX_LEN 32768
/* [Implementation-defined] Jaime (UPV): how much "iat" can be ahead of the clock of the NF, in seconds; no clause gives a value */
#define OGS_SBI_JWT_CLOCK_SKEW 30

typedef struct ogs_sbi_jwt_key_s {
    ogs_lnode_t lnode;

    EVP_PKEY *pkey;
    X509 *cert;                 /* NULL if the key does not come with a certificate */
    STACK_OF(X509) *chain;      /* The rest of the certificates of the file, NULL if there are none */

    const char *alg;
    char *kid;                  /* RFC 7515 "kid": by default, the SHA-256 of the public key */
    char *x5t_s256;             /* RFC 7515 "x5t#S256", NULL without a certificate */
    char *nf_instance_id;       /* The urn:uuid of the certificate, NULL if there is none */
} ogs_sbi_jwt_key_t;

/* A private key in PEM; cert_file, or NULL, has its certificate, which can be followed by the chain up to the CA */
ogs_sbi_jwt_key_t *ogs_sbi_jwt_key_load_private(const char *key_file, const char *cert_file);
/* A public key, or a certificate, in PEM */
ogs_sbi_jwt_key_t *ogs_sbi_jwt_key_load_public(const char *file);
/* The public key of a certificate, whose reference count is increased */
ogs_sbi_jwt_key_t *ogs_sbi_jwt_key_from_cert(X509 *cert);
void ogs_sbi_jwt_key_set_kid(ogs_sbi_jwt_key_t *key, const char *kid);
void ogs_sbi_jwt_key_free(ogs_sbi_jwt_key_t *key);
/* The SubjectPublicKeyInfo in base64 */
char *ogs_sbi_jwt_key_public_to_base64(ogs_sbi_jwt_key_t *key);

/* The first certificate of a file in PEM, and the rest in chain, which can be NULL */
X509 *ogs_sbi_x509_load(const char *file, STACK_OF(X509) **chain);
/* The NF Instance IDs that a certificate has in its subjectAltName as urn:uuid, in lower case; NULL after the last one; to be freed */
char *ogs_sbi_x509_nf_instance_id(X509 *cert, int index);
/* The certificate has this NF type in its nfTypes extension (RFC 9310, that TS 33.310 clause 6.1.3c.3 makes mandatory) */
bool ogs_sbi_x509_has_nf_type(X509 *cert, const char *nf_type);

/* The text is a UUID */
bool ogs_sbi_is_uuid(const char *text);

/* The signed token. The JOSE header has alg, and what is in header, which can be NULL; to be freed */
char *ogs_sbi_jwt_sign(ogs_sbi_jwt_key_t *key, const cJSON *header, const cJSON *claims);

typedef struct ogs_sbi_jwt_s {
    cJSON *header;
    cJSON *claims;

    char *signing_input;
    uint8_t *signature;
    size_t signature_len;
} ogs_sbi_jwt_t;

/*
 * Split a token in its parts: OGS_OK, or OGS_ERROR if it is not a JWS with a JSON object as payload, or if its JOSE header has something that is
 * not supported. Nothing in it can be trusted until ogs_sbi_jwt_verify().
 */
int ogs_sbi_jwt_parse(ogs_sbi_jwt_t *jwt, const char *text);
/* The signature is the one of the key, and with its algorithm */
bool ogs_sbi_jwt_verify(const ogs_sbi_jwt_t *jwt, ogs_sbi_jwt_key_t *key);
void ogs_sbi_jwt_clear(ogs_sbi_jwt_t *jwt);

/* A NumericDate of RFC 7519 with no decimals */
bool ogs_sbi_jwt_get_date(const cJSON *claims, const char *name, int64_t *date);
int64_t ogs_sbi_jwt_now(void);

/* Base64url without padding (RFC 7515 section 2). The decoded data is followed by a zero that len does not count; NULL if the text is wrong */
char *ogs_sbi_base64url_encode(const uint8_t *data, size_t len);
uint8_t *ogs_sbi_base64url_decode(const char *text, size_t text_len, size_t *len);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_JWT_H */
