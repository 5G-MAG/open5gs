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


/* JSON Web Tokens: only the ones that are signed with the key, and with its algorithm, are valid. */

#include "ogs-sbi.h"
#include "sbi-keys.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define NF_ID "0cb58eca-4e84-41ed-aa10-9f892634b770"

/* The token parses, and its signature is the one of the key */
static bool valid(const char *token, ogs_sbi_jwt_key_t *key)
{
    ogs_sbi_jwt_t jwt;
    bool rc;

    if (ogs_sbi_jwt_parse(&jwt, token) != OGS_OK)
        return false;
    rc = ogs_sbi_jwt_verify(&jwt, key);
    ogs_sbi_jwt_clear(&jwt);
    return rc;
}

static bool parses(const char *token)
{
    ogs_sbi_jwt_t jwt;

    if (ogs_sbi_jwt_parse(&jwt, token) != OGS_OK)
        return false;
    ogs_sbi_jwt_clear(&jwt);
    return true;
}

/* The JOSE header and the claims as they are written, with a signature that is not one */
static char *raw_token(const char *header, const char *claims, const char *signature)
{
    char *header64 = ogs_sbi_base64url_encode((const uint8_t *)header, strlen(header));
    char *claims64 = ogs_sbi_base64url_encode((const uint8_t *)claims, strlen(claims));
    char *token = ogs_msprintf("%s.%s.%s", header64, claims64, signature);

    ogs_free(header64);
    ogs_free(claims64);
    return token;
}

static bool raw_parses(const char *header, const char *claims, const char *signature)
{
    char *token = raw_token(header, claims, signature);
    bool rc = parses(token);

    ogs_free(token);
    return rc;
}

static void test_base64url(void)
{
    static const uint8_t data[] = { 0xfb, 0xff, 0x00, 0x10 };
    size_t len = 0;
    char *text = ogs_sbi_base64url_encode(data, sizeof(data));
    uint8_t *back = ogs_sbi_base64url_decode(text, strlen(text), &len);

    CHECK(!strcmp(text, "-_8AEA"));
    CHECK(back && len == sizeof(data) && !memcmp(back, data, len) && back[len] == 0);
    ogs_free(text);
    ogs_free(back);

    CHECK(!ogs_sbi_base64url_decode("A", 1, &len));
    CHECK(!ogs_sbi_base64url_decode("AA==", 4, &len));
    CHECK(!ogs_sbi_base64url_decode("+/8AEA", 6, &len));
    CHECK(!ogs_sbi_base64url_decode("AA A", 4, &len));
    /* The bits that are not data have to be zero */
    CHECK(!ogs_sbi_base64url_decode("-_8AEB", 6, &len));
}

static void test_sign_and_verify(const char *name, EVP_PKEY *pkey, const char *alg)
{
    char private_file[32], public_file[32], *token, *changed;
    ogs_sbi_jwt_key_t *private_key, *public_key, *other;
    cJSON *claims = cJSON_Parse("{\"iss\":\"a\",\"exp\":10}");
    ogs_sbi_jwt_t jwt;
    int64_t date = 0;
    int i;

    key_write(name, pkey);
    snprintf(private_file, sizeof(private_file), "%s.key", name);
    snprintf(public_file, sizeof(public_file), "%s.pub", name);
    private_key = ogs_sbi_jwt_key_load_private(key_path(private_file), NULL);
    public_key = ogs_sbi_jwt_key_load_public(key_path(public_file));
    other = ogs_sbi_jwt_key_load_public(key_path("other.pub"));
    ogs_assert(private_key && public_key && other);
    CHECK(!strcmp(private_key->alg, alg));
    CHECK(!strcmp(private_key->kid, public_key->kid));
    CHECK(strcmp(private_key->kid, other->kid));

    /* The length of an ECDSA signature does not change with the values of r and s */
    for (i = 0; i < 64; i++) {
        token = ogs_sbi_jwt_sign(private_key, NULL, claims);
        ogs_assert(token);
        CHECK(valid(token, public_key));
        CHECK(!valid(token, other));
        ogs_free(token);
    }

    token = ogs_sbi_jwt_sign(private_key, NULL, claims);
    CHECK(ogs_sbi_jwt_parse(&jwt, token) == OGS_OK);
    CHECK(!strcmp(ogs_sbi_json_get_string(jwt.header, "alg"), alg));
    CHECK(!strcmp(ogs_sbi_json_get_string(jwt.claims, "iss"), "a"));
    CHECK(ogs_sbi_jwt_get_date(jwt.claims, "exp", &date) && date == 10);
    CHECK(!ogs_sbi_jwt_get_date(jwt.claims, "iss", &date));
    CHECK(!ogs_sbi_jwt_get_date(jwt.claims, "nbf", &date));
    ogs_sbi_jwt_clear(&jwt);

    /* Another claim with the same signature */
    changed = raw_token("{}", "{\"iss\":\"b\",\"exp\":10}", "AAAA");
    {
        char *first = ogs_strndup(token, strchr(token, '.') - token);
        char *claims64 = ogs_strndup(strchr(changed, '.') + 1, strrchr(changed, '.') - strchr(changed, '.') - 1);
        char *forged = ogs_msprintf("%s.%s%s", first, claims64, strrchr(token, '.'));

        CHECK(parses(forged));
        CHECK(!valid(forged, public_key));
        ogs_free(first);
        ogs_free(claims64);
        ogs_free(forged);
    }
    ogs_free(changed);
    ogs_free(token);
    cJSON_Delete(claims);
    ogs_sbi_jwt_key_free(private_key);
    ogs_sbi_jwt_key_free(public_key);
    ogs_sbi_jwt_key_free(other);
}

/* The signature is right, but not with the algorithm of the key; HS256 with the public key as secret is the known attack */
static void test_algorithm(void)
{
    ogs_sbi_jwt_key_t *key = ogs_sbi_jwt_key_load_public(key_path("p256.pub"));
    char *token;

    ogs_assert(key);
    token = raw_token("{\"alg\":\"none\"}", "{}", "");
    CHECK(!valid(token, key));
    ogs_free(token);
    token = raw_token("{\"alg\":\"none\"}", "{}", "AAAA");
    CHECK(!valid(token, key));
    ogs_free(token);
    token = raw_token("{\"alg\":\"HS256\"}", "{}", "AAAA");
    CHECK(!valid(token, key));
    ogs_free(token);
    token = raw_token("{}", "{}", "AAAA");
    CHECK(!valid(token, key));
    ogs_free(token);
    ogs_sbi_jwt_key_free(key);
}

/* The right signature of the RSA key, with SHA-256, under a header that has another algorithm */
static void test_algorithm_of_a_right_signature(EVP_PKEY *pkey)
{
    static const char *algs[] = { "RS256", "RS384", "PS256", "HS256", "none" };
    ogs_sbi_jwt_key_t *key = ogs_sbi_jwt_key_load_public(key_path("rsa.pub"));
    int i;

    ogs_assert(key);
    for (i = 0; i < OGS_ARRAY_SIZE(algs); i++) {
        char *header = ogs_msprintf("{\"alg\":\"%s\"}", algs[i]), *input = raw_token(header, "{}", ""), *signature64, *token;
        EVP_MD_CTX *ctx = EVP_MD_CTX_new();
        uint8_t signature[256];
        size_t len = sizeof(signature);

        input[strlen(input) - 1] = 0;
        ogs_assert(EVP_DigestSignInit(ctx, NULL, EVP_sha256(), NULL, pkey) == 1);
        ogs_assert(EVP_DigestSign(ctx, signature, &len, (const uint8_t *)input, strlen(input)) == 1);
        signature64 = ogs_sbi_base64url_encode(signature, len);
        token = raw_token(header, "{}", signature64);
        CHECK(valid(token, key) == (i == 0));
        EVP_MD_CTX_free(ctx);
        ogs_free(header);
        ogs_free(input);
        ogs_free(signature64);
        ogs_free(token);
    }
    ogs_sbi_jwt_key_free(key);
}

/* A token whose parts are not too long, but the whole of it can be */
static bool long_token_parses(int len)
{
    char *header, *claims;
    bool rc;

    len = len * 3 / 8;
    header = ogs_msprintf("{\"alg\":\"ES256\",\"a\":\"%0*d\"}", len, 0);
    claims = ogs_msprintf("{\"a\":\"%0*d\"}", len, 0);
    rc = raw_parses(header, claims, "AAAA");
    ogs_free(header);
    ogs_free(claims);
    return rc;
}

static void test_hostile_text(void)
{
    char *longest = ogs_malloc(OGS_SBI_JWT_MAX_LEN + 2);
    const char *header = "{\"alg\":\"ES256\"}";

    CHECK(raw_parses(header, "{}", "AAAA"));
    CHECK(!raw_parses(header, "{}", ""));
    CHECK(!raw_parses(header, "[]", "AAAA"));
    CHECK(!raw_parses(header, "{\"a\":1} 2", "AAAA"));
    CHECK(!raw_parses(header, "{\"a\":1,\"a\":2}", "AAAA"));
    CHECK(!raw_parses("{\"alg\":\"ES256\",\"alg\":\"none\"}", "{}", "AAAA"));
    CHECK(!raw_parses("{\"alg\":\"ES256\",\"crit\":[\"b64\"],\"b64\":false}", "{}", "AAAA"));
    CHECK(!raw_parses("{\"alg\":\"ES256\",\"jwk\":{\"kty\":\"EC\"}}", "{}", "AAAA"));
    CHECK(!parses(""));
    CHECK(!parses("."));
    CHECK(!parses(".."));
    CHECK(!parses("e30.e30"));
    CHECK(!parses("e30.e30.AAAA.AAAA"));
    memset(longest, 'A', OGS_SBI_JWT_MAX_LEN + 1);
    longest[OGS_SBI_JWT_MAX_LEN + 1] = 0;
    CHECK(!parses(longest));
    ogs_free(longest);
    CHECK(long_token_parses(OGS_SBI_JWT_MAX_LEN - 100));
    CHECK(!long_token_parses(OGS_SBI_JWT_MAX_LEN));
}

static void test_files(void)
{
    EVP_PKEY *p256 = key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1), *small = key_write("rsa1024", key_generate(EVP_PKEY_RSA, 1024));
    EVP_PKEY *p521 = key_write("p521", key_generate(EVP_PKEY_EC, NID_secp521r1));
    X509 *ca, *cert;
    ogs_sbi_jwt_key_t *key;

    key_write("nf", p256);
    ca = cert_write("ca", p521, NULL, NULL, NULL, 3600);
    cert = cert_write("nf", p256, "DNS:nf.example,URI:http://example/,URI:urn:uuid:0CB58ECA-4e84-41ed-aa10-9f892634b770", ca, p521, 3600);

    key = ogs_sbi_jwt_key_load_private(key_path("nf.key"), key_path("nf.crt"));
    CHECK(key && key->cert && key->chain && sk_X509_num(key->chain) == 1 && key->x5t_s256);
    CHECK(key && key->nf_instance_id && !strcmp(key->nf_instance_id, NF_ID));
    ogs_sbi_jwt_key_free(key);

    key = ogs_sbi_jwt_key_load_public(key_path("nf.crt"));
    CHECK(key && key->cert && !strcmp(key->nf_instance_id, NF_ID));
    ogs_sbi_jwt_key_free(key);

    /* Not the key of the certificate, too short, a curve with no algorithm here, and no key at all */
    CHECK(!ogs_sbi_jwt_key_load_private(key_path("p256.key"), key_path("nf.crt")));
    CHECK(!ogs_sbi_jwt_key_load_private(key_path("rsa1024.key"), NULL));
    CHECK(!ogs_sbi_jwt_key_load_private(key_path("p521.key"), NULL));
    CHECK(!ogs_sbi_jwt_key_load_private(key_path("nf.crt"), NULL));
    CHECK(!ogs_sbi_jwt_key_load_private(key_path("none"), NULL));
    CHECK(!ogs_sbi_jwt_key_load_public(key_path("none")));

    CHECK(ogs_sbi_is_uuid(NF_ID));
    CHECK(!ogs_sbi_is_uuid("0cb58eca-4e84-41ed-aa10-9f892634b77"));
    CHECK(!ogs_sbi_is_uuid("0cb58eca-4e84-41ed-aa10-9f892634b77g"));
    CHECK(!ogs_sbi_is_uuid(NULL));

    X509_free(cert);
    X509_free(ca);
    EVP_PKEY_free(p256);
    EVP_PKEY_free(small);
    EVP_PKEY_free(p521);
}

int main(void)
{
    EVP_PKEY *pkey;

    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_FATAL);
    keys_init();

    test_base64url();
    pkey = key_write("other", key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1));
    EVP_PKEY_free(pkey);
    pkey = key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1);
    test_sign_and_verify("p256", pkey, "ES256");
    EVP_PKEY_free(pkey);
    pkey = key_generate(EVP_PKEY_EC, NID_secp384r1);
    test_sign_and_verify("p384", pkey, "ES384");
    EVP_PKEY_free(pkey);
    pkey = key_generate(EVP_PKEY_RSA, 2048);
    test_sign_and_verify("rsa", pkey, "RS256");
    test_algorithm_of_a_right_signature(pkey);
    EVP_PKEY_free(pkey);
    test_algorithm();
    test_hostile_text();
    test_files();

    keys_final();
    ogs_core_terminate();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
