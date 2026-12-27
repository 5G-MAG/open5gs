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


/* Keys and certificates of the tests of the authorization, made each time: none is in the repository. */
#ifndef TEST_UNIT_SBI_KEYS_H
#define TEST_UNIT_SBI_KEYS_H

#include <sys/stat.h>
#include <unistd.h>

#include <openssl/ec.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/x509v3.h>

#include "ogs-sbi.h"

static char keys_dir[] = "/tmp/open5gs-test-XXXXXX";

/* The path of a file of the test; up to eight at a time */
static inline const char *key_path(const char *name)
{
    static char path[8][64];
    static int n;

    n = (n + 1) % 8;
    snprintf(path[n], sizeof(path[n]), "%s/%s", keys_dir, name);
    return path[n];
}

static inline EVP_PKEY *key_generate(int type, int param)
{
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(type, NULL);
    EVP_PKEY *pkey = NULL;

    ogs_assert(ctx && EVP_PKEY_keygen_init(ctx) == 1);
    if (type == EVP_PKEY_EC)
        ogs_assert(EVP_PKEY_CTX_set_ec_paramgen_curve_nid(ctx, param) == 1);
    else if (type == EVP_PKEY_RSA)
        ogs_assert(EVP_PKEY_CTX_set_rsa_keygen_bits(ctx, param) == 1);
    ogs_assert(EVP_PKEY_keygen(ctx, &pkey) == 1);
    EVP_PKEY_CTX_free(ctx);
    return pkey;
}

/* The files <name>.key and <name>.pub */
static inline EVP_PKEY *key_write(const char *name, EVP_PKEY *pkey)
{
    char file[32];
    FILE *fp;

    snprintf(file, sizeof(file), "%s.key", name);
    fp = fopen(key_path(file), "w");
    ogs_assert(fp && PEM_write_PrivateKey(fp, pkey, NULL, NULL, 0, NULL, NULL) == 1);
    fclose(fp);
    snprintf(file, sizeof(file), "%s.pub", name);
    fp = fopen(key_path(file), "w");
    ogs_assert(fp && PEM_write_PUBKEY(fp, pkey) == 1);
    fclose(fp);
    return pkey;
}

/* The nfTypes extension (RFC 9310), with one type of less than 126 characters */
static inline void cert_add_nf_type(X509 *cert, const char *nf_type)
{
    char value[300];
    int n = snprintf(value, sizeof(value), "DER:30%02zx16%02zx", strlen(nf_type) + 2, strlen(nf_type));
    X509_EXTENSION *ext;

    for (; *nf_type; nf_type++)
        n += snprintf(value + n, sizeof(value) - n, "%02x", *nf_type);
    ext = X509V3_EXT_nconf(NULL, NULL, "1.3.6.1.5.5.7.1.34", value);
    ogs_assert(ext && X509_add_ext(cert, ext, -1) == 1);
    X509_EXTENSION_free(ext);
}

static inline void cert_add_ext(X509 *cert, X509 *issuer, int nid, const char *value)
{
    X509V3_CTX ctx;
    X509_EXTENSION *ext;

    X509V3_set_ctx_nodb(&ctx);
    X509V3_set_ctx(&ctx, issuer, cert, NULL, NULL, 0);
    ext = X509V3_EXT_conf_nid(NULL, &ctx, nid, value);
    ogs_assert(ext && X509_add_ext(cert, ext, -1) == 1);
    X509_EXTENSION_free(ext);
}

/*
 * The file <name>.crt with the certificate of pkey, and the one of its issuer if it is not self-signed. san and nf_type can be NULL. It is valid
 * until seconds from now.
 */
static inline X509 *cert_write_with_type(const char *name, EVP_PKEY *pkey, const char *san, const char *nf_type, X509 *issuer,
        EVP_PKEY *issuer_key, long seconds)
{
    static int serial;
    X509 *cert = X509_new();
    X509_NAME *subject = X509_get_subject_name(cert);
    char file[32];
    FILE *fp;

    X509_set_version(cert, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(cert), ++serial);
    X509_gmtime_adj(X509_getm_notBefore(cert), -7200);
    X509_gmtime_adj(X509_getm_notAfter(cert), seconds);
    X509_set_pubkey(cert, pkey);
    X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_ASC, (const unsigned char *)name, -1, -1, 0);
    X509_set_issuer_name(cert, issuer ? X509_get_subject_name(issuer) : subject);
    if (!issuer)
        cert_add_ext(cert, cert, NID_basic_constraints, "critical,CA:TRUE");
    if (san)
        cert_add_ext(cert, issuer ? issuer : cert, NID_subject_alt_name, san);
    if (nf_type)
        cert_add_nf_type(cert, nf_type);
    ogs_assert(X509_sign(cert, issuer ? issuer_key : pkey, EVP_sha256()) > 0);

    snprintf(file, sizeof(file), "%s.crt", name);
    fp = fopen(key_path(file), "w");
    ogs_assert(fp && PEM_write_X509(fp, cert) == 1);
    if (issuer)
        ogs_assert(PEM_write_X509(fp, issuer) == 1);
    fclose(fp);
    return cert;
}

static inline X509 *cert_write(const char *name, EVP_PKEY *pkey, const char *san, X509 *issuer, EVP_PKEY *issuer_key, long seconds)
{
    return cert_write_with_type(name, pkey, san, NULL, issuer, issuer_key, seconds);
}

static inline void keys_init(void)
{
    ogs_assert(mkdtemp(keys_dir));
}

static inline void keys_final(void)
{
    char command[64];

    snprintf(command, sizeof(command), "rm -rf %s", keys_dir);
    ogs_assert(system(command) == 0);
}

#endif /* TEST_UNIT_SBI_KEYS_H */
