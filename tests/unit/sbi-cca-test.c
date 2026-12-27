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


/*
 * The client credentials assertion: an NF signs who it is with the key of its certificate, and another NF or the NRF only takes it if it is the
 * one of a certificate of a CA that it trusts, it has not expired, and it is for them. The access token has to be of the same NF.
 */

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

#define NRF_ID "0cb58eca-4e84-41ed-aa10-9f892634b770"
#define SMF_ID "1cb58eca-4e84-41ed-aa10-9f892634b770"
#define MB_SMF_ID "2cb58eca-4e84-41ed-aa10-9f892634b770"
#define OTHER_ID "3cb58eca-4e84-41ed-aa10-9f892634b770"
#define SCP_ID "4cb58eca-4e84-41ed-aa10-9f892634b770"

static ogs_sbi_jwt_key_t *nrf_key;
static X509 *smf_cert, *other_cert, *scp_cert, *amf_cert;

/* The certificates of the NFs, of a CA; and one of the same NF, of another CA */
static void make_keys(void)
{
    EVP_PKEY *ca_key = key_write("ca", key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1));
    EVP_PKEY *bad_ca_key = key_write("bad-ca", key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1));
    EVP_PKEY *key = NULL;
    X509 *ca = cert_write("ca", ca_key, NULL, NULL, NULL, 3600), *bad_ca = cert_write("bad-ca", bad_ca_key, NULL, NULL, NULL, 3600);

    EVP_PKEY_free(key_write("nrf", key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1)));
    key = key_write("smf", key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1));
    smf_cert = cert_write("smf", key, "URI:urn:uuid:" SMF_ID ",URI:urn:uuid:" MB_SMF_ID, ca, ca_key, 3600);
    X509_free(cert_write("no-id", key, "DNS:smf.example", ca, ca_key, 3600));
    EVP_PKEY_free(key);
    key = key_write("other", key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1));
    scp_cert = cert_write_with_type("scp", key, "URI:urn:uuid:" SCP_ID, "SCP", ca, ca_key, 3600);
    amf_cert = cert_write_with_type("amf", key, "URI:urn:uuid:" SCP_ID, "AMF", ca, ca_key, 3600);
    other_cert = cert_write("other", key, "URI:urn:uuid:" OTHER_ID, ca, ca_key, 3600);
    X509_free(cert_write("expired", key, "URI:urn:uuid:" OTHER_ID, ca, ca_key, -60));
    X509_free(cert_write("bad", key, "URI:urn:uuid:" OTHER_ID, bad_ca, bad_ca_key, 3600));
    EVP_PKEY_free(key);
    EVP_PKEY_free(ca_key);
    EVP_PKEY_free(bad_ca_key);
    X509_free(ca);
    X509_free(bad_ca);
}

static void start(void)
{
    static char file[64];
    const char *argv[] = { "sbi-cca", "-c", file, NULL };
    FILE *fp;

    snprintf(file, sizeof(file), "%s", key_path("test.yaml"));
    fp = fopen(file, "w");
    ogs_assert(fp);
    fprintf(fp, "logger:\n  level: fatal\nsmf:\n  sbi:\n    server:\n      - address: 127.0.0.1\n"
            "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
            "    oauth2:\n      issuer: %s\n      nrf_key: %s\n"
            "    client_credentials:\n      private_key: %s\n      cert: %s\n      cacert: %s\n      duration: 20\n",
            NRF_ID, key_path("nrf.pub"), key_path("smf.key"), key_path("smf.crt"), key_path("ca.crt"));
    fclose(fp);
    ogs_assert(ogs_app_initialize(NULL, NULL, argv) == OGS_OK);
    ogs_assert(ogs_app_parse_local_conf("smf") == OGS_OK);
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    ogs_assert(ogs_sbi_context_parse_config("smf", "nrf", "scp") == OGS_OK);
    nrf_key = ogs_sbi_jwt_key_load_private(key_path("nrf.key"), NULL);
    ogs_assert(nrf_key);
}

/* === Producer === */

static struct {
    int status;
    char cause[64];
    char server[64];
} answer;

static bool fake_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    cJSON *body = response->http.content ? cJSON_Parse(response->http.content) : NULL;
    const char *cause = ogs_sbi_json_get_string(body, "cause"), *server = ogs_sbi_header_get(response->http.headers, OGS_SBI_SERVER);

    answer.status = response->status;
    snprintf(answer.cause, sizeof(answer.cause), "%s", cause ? cause : "");
    snprintf(answer.server, sizeof(answer.server), "%s", server ? server : "");
    cJSON_Delete(body);
    ogs_sbi_response_free(response);
    return true;
}

static ogs_sbi_server_actions_t fake_actions = { .send_response = fake_send_response };
static ogs_sbi_server_t fake_server = { .scheme = OpenAPI_uri_scheme_http, .actions = &fake_actions };
static ogs_sbi_stream_common_t fake_stream = { .id = 1000, .server = &fake_server };

/* The NF Instance ID that the request is from, "" if it is not known; NULL if the request is rejected */
static const char *subject_of(const char *assertion)
{
    static char subject[64];
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    bool rc;

    memset(&answer, 0, sizeof(answer));
    request->h.method = ogs_strdup("POST");
    request->h.uri = ogs_strdup("/nsmf-pdusession/v1/sm-contexts");
    if (assertion)
        ogs_sbi_header_set(request->http.headers, "3gpp-sbi-client-credentials", assertion);
    rc = ogs_sbi_cca_authenticate(request, (ogs_sbi_stream_t *)&fake_stream);
    CHECK(!rc == !!answer.status);
    snprintf(subject, sizeof(subject), "%s", request->cca_subject ? request->cca_subject : "");
    ogs_sbi_request_free(request);
    return rc ? subject : NULL;
}

/* An assertion with these claims, which is of the key and of the certificates of these files; exp and iat are from now */
static char *make(const char *key_name, const char *cert_name, const char *claims_json, int iat, int exp)
{
    char key_file[32], cert_file[32], *assertion;
    ogs_sbi_jwt_key_t *key, *own = ogs_sbi_cca_config()->private_key;
    cJSON *claims = cJSON_Parse(claims_json), *header = cJSON_CreateObject(), *x5c;
    unsigned char *der = NULL;
    char *text;
    int len;
    X509 *cert;

    ogs_assert(claims);
    snprintf(key_file, sizeof(key_file), "%s.key", key_name);
    key = ogs_sbi_jwt_key_load_private(key_path(key_file), NULL);
    ogs_assert(key && key != own);
    x5c = cJSON_AddArrayToObject(header, "x5c");
    if (cert_name) {
        snprintf(cert_file, sizeof(cert_file), "%s.crt", cert_name);
        cert = ogs_sbi_x509_load(key_path(cert_file), NULL);
        ogs_assert(cert);
        len = i2d_X509(cert, &der);
        text = ogs_malloc(2 * len);
        EVP_EncodeBlock((unsigned char *)text, der, len);
        cJSON_AddItemToArray(x5c, cJSON_CreateString(text));
        ogs_free(text);
        OPENSSL_free(der);
        X509_free(cert);
    }
    cJSON_AddNumberToObject(claims, "iat", ogs_sbi_jwt_now() + iat);
    cJSON_AddNumberToObject(claims, "exp", ogs_sbi_jwt_now() + exp);
    assertion = ogs_sbi_jwt_sign(key, header, claims);
    ogs_assert(assertion);
    cJSON_Delete(header);
    cJSON_Delete(claims);
    ogs_sbi_jwt_key_free(key);
    return assertion;
}

#define CLAIMS(sub, aud) "{\"sub\":\"" sub "\",\"aud\":" aud "}"

static bool rejected(char *assertion)
{
    bool rc = !subject_of(assertion) && answer.status == 403 && !strcmp(answer.cause, "CCA_VERIFICATION_FAILURE");

    ogs_free(assertion);
    return rc;
}

static bool is_other(char *assertion)
{
    const char *subject = subject_of(assertion);

    ogs_free(assertion);
    return subject && !strcmp(subject, OTHER_ID);
}

static void test_producer(void)
{
    CHECK(is_other(make("other", "other", CLAIMS(OTHER_ID, "[\"SMF\"]"), 0, 60)));
    CHECK(is_other(make("other", "other", CLAIMS(OTHER_ID, "[\"NRF\",\"SMF\"]"), -10, 60)));
    /* Of another NF, another CA, or with another key */
    CHECK(rejected(make("other", "other", CLAIMS(SMF_ID, "[\"SMF\"]"), 0, 60)));
    CHECK(!strcmp(answer.server, "SMF-" SMF_ID));
    CHECK(rejected(make("other", "bad", CLAIMS(OTHER_ID, "[\"SMF\"]"), 0, 60)));
    CHECK(rejected(make("other", "expired", CLAIMS(OTHER_ID, "[\"SMF\"]"), 0, 60)));
    CHECK(rejected(make("smf", "other", CLAIMS(OTHER_ID, "[\"SMF\"]"), 0, 60)));
    CHECK(rejected(make("other", NULL, CLAIMS(OTHER_ID, "[\"SMF\"]"), 0, 60)));
    CHECK(rejected(make("smf", "no-id", CLAIMS(SMF_ID, "[\"SMF\"]"), 0, 60)));
    /* For another NF, or for another time */
    CHECK(rejected(make("other", "other", CLAIMS(OTHER_ID, "[\"NRF\"]"), 0, 60)));
    CHECK(rejected(make("other", "other", CLAIMS(OTHER_ID, "\"SMF\""), 0, 60)));
    CHECK(rejected(make("other", "other", CLAIMS(OTHER_ID, "[\"SMF\"]"), -60, -1)));
    CHECK(rejected(make("other", "other", CLAIMS(OTHER_ID, "[\"SMF\"]"), 600, 660)));
    CHECK(rejected(ogs_strdup("a.b.c")));

    /* Without one, only if it is not required */
    CHECK(subject_of(NULL) && !strcmp(subject_of(NULL), ""));
    ogs_sbi_cca_config()->required = true;
    CHECK(!subject_of(NULL) && !strcmp(answer.cause, "CCA_VERIFICATION_FAILURE"));
    ogs_sbi_cca_config()->required = false;
}

/* === Access token === */

/* The request has a token for the NF, and these things about who it is from */
static bool authorized(const char *sub, const char *cca_subject, X509 *peer_cert, const char *via)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    cJSON *claims = cJSON_CreateObject();
    char *token, *authorization;
    bool rc;

    memset(&answer, 0, sizeof(answer));
    cJSON_AddStringToObject(claims, "iss", NRF_ID);
    cJSON_AddStringToObject(claims, "sub", sub);
    cJSON_AddStringToObject(claims, "aud", "SMF");
    cJSON_AddStringToObject(claims, "scope", "nsmf-pdusession");
    cJSON_AddNumberToObject(claims, "exp", ogs_sbi_jwt_now() + 60);
    token = ogs_sbi_jwt_sign(nrf_key, NULL, claims);
    authorization = ogs_msprintf("Bearer %s", token);
    request->h.method = ogs_strdup("POST");
    request->h.uri = ogs_strdup("/nsmf-pdusession/v1/sm-contexts");
    ogs_sbi_header_set(request->http.headers, "authorization", authorization);
    if (via)
        ogs_sbi_header_set(request->http.headers, "via", via);
    if (cca_subject)
        request->cca_subject = ogs_strdup(cca_subject);
    if (peer_cert) {
        X509_up_ref(peer_cert);
        request->peer_cert = peer_cert;
    }
    rc = ogs_sbi_oauth2_authorize(request, (ogs_sbi_stream_t *)&fake_stream);
    ogs_free(authorization);
    ogs_free(token);
    cJSON_Delete(claims);
    ogs_sbi_request_free(request);
    return rc;
}

static void test_token(void)
{
    X509 *no_id = ogs_sbi_x509_load(key_path("no-id.crt"), NULL);

    CHECK(authorized(OTHER_ID, NULL, NULL, NULL));
    CHECK(authorized(OTHER_ID, OTHER_ID, NULL, NULL));
    CHECK(!authorized(OTHER_ID, SMF_ID, NULL, NULL));
    CHECK(answer.status == 403 && !strcmp(answer.cause, "TOKEN_CCA_MISMATCH"));

    /* The certificate of the connection is of the consumer if there is no SCP */
    CHECK(authorized(OTHER_ID, NULL, other_cert, NULL));
    CHECK(authorized(MB_SMF_ID, NULL, smf_cert, NULL));
    CHECK(!authorized(OTHER_ID, NULL, smf_cert, NULL));
    CHECK(answer.status == 403 && !strcmp(answer.cause, "ACCESS_TOKEN_CLAIM_MISMATCH"));
    /* An SCP is known by its certificate, and not by what the request says */
    CHECK(authorized(OTHER_ID, NULL, scp_cert, "2.0 SCP-scp.example"));
    CHECK(!authorized(OTHER_ID, NULL, scp_cert, NULL));
    CHECK(!authorized(OTHER_ID, SMF_ID, scp_cert, "2.0 SCP-scp.example"));
    CHECK(answer.status == 403 && !strcmp(answer.cause, "TOKEN_CCA_MISMATCH"));
    CHECK(!authorized(OTHER_ID, NULL, amf_cert, "2.0 SCP-scp.example"));
    CHECK(answer.status == 403 && !strcmp(answer.cause, "ACCESS_TOKEN_CLAIM_MISMATCH"));
    CHECK(!authorized(OTHER_ID, NULL, smf_cert, "2.0 SCP-scp.example"));
    CHECK(authorized(OTHER_ID, NULL, other_cert, "2.0 SCP-scp.example"));
    CHECK(authorized(OTHER_ID, NULL, no_id, "2.0 SCP-scp.example"));
    CHECK(authorized(OTHER_ID, NULL, no_id, NULL));
    X509_free(no_id);
}

/* === Consumer === */

/* The assertion that the NF adds to a request, NULL if there is none; to be cleared */
static bool added(ogs_sbi_jwt_t *jwt, const char *uri, const char *callback)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    const char *assertion;

    request->h.method = ogs_strdup("POST");
    request->h.uri = ogs_strdup(uri);
    if (callback)
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_CALLBACK, callback);
    ogs_sbi_cca_add(NF_INSTANCE_CLIENT(ogs_sbi_self()->nrf_instance), request);
    assertion = ogs_sbi_header_get(request->http.headers, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS);
    if (assertion)
        CHECK(ogs_sbi_jwt_parse(jwt, assertion) == OGS_OK);
    ogs_sbi_request_free(request);
    return assertion;
}

static void test_consumer(void)
{
    ogs_sbi_jwt_t jwt;
    int64_t iat = 0, exp = 0;
    const OpenAPI_nf_type_e audience[] = { OpenAPI_nf_type_SMF, OpenAPI_nf_type_NRF, OpenAPI_nf_type_NULL };
    char *assertion = NULL;
    ogs_sbi_jwt_key_t *key = ogs_sbi_jwt_key_from_cert(smf_cert);

    CHECK(!strcmp(ogs_sbi_self()->nf_instance->id, SMF_ID));
    CHECK(!strcmp(ogs_sbi_collocated_nf_add(OpenAPI_nf_type_MB_SMF)->id, MB_SMF_ID));

    CHECK(added(&jwt, "http://127.0.0.1/namf-comm/v1/ue-contexts/a", NULL));
    CHECK(ogs_sbi_jwt_verify(&jwt, key));
    CHECK(!strcmp(ogs_sbi_json_get_string(jwt.claims, "sub"), SMF_ID));
    CHECK(cJSON_GetArraySize(ogs_sbi_json_get(jwt.claims, "aud")) == 1 &&
            !strcmp(ogs_sbi_json_get(jwt.claims, "aud")->child->valuestring, "AMF"));
    CHECK(ogs_sbi_jwt_get_date(jwt.claims, "iat", &iat) && ogs_sbi_jwt_get_date(jwt.claims, "exp", &exp) && exp == iat + 20);
    CHECK(cJSON_GetArraySize(ogs_sbi_json_get(jwt.header, "x5c")) == 2);
    ogs_sbi_jwt_clear(&jwt);

    CHECK(added(&jwt, "http://127.0.0.1/nnrf-nfm/v1/nf-instances/a", NULL));
    CHECK(!strcmp(ogs_sbi_json_get(jwt.claims, "aud")->child->valuestring, "NRF"));
    ogs_sbi_jwt_clear(&jwt);
    /* The MB-SMF is another NF */
    CHECK(added(&jwt, "http://127.0.0.1/namf-mbs-bc/v1/mbs-contexts", NULL));
    CHECK(!strcmp(ogs_sbi_json_get_string(jwt.claims, "sub"), MB_SMF_ID));
    ogs_sbi_jwt_clear(&jwt);

    /* A notification is not of a consumer */
    CHECK(!added(&jwt, "http://127.0.0.1/namf-callback/v1/a", NULL));
    CHECK(!added(&jwt, "http://127.0.0.1/namf-comm/v1/ue-contexts/a", "Nsmf_PDUSession_StatusNotify"));

    /* This NF takes its own assertions */
    assertion = ogs_sbi_cca_create(SMF_ID, audience);
    CHECK(subject_of(assertion) && !strcmp(subject_of(assertion), SMF_ID));
    ogs_free(assertion);
    ogs_sbi_jwt_key_free(key);
}

/* The SCP adds its own to its requests to the NRF, and none to the ones that it forwards */
static void test_scp(void)
{
    ogs_sbi_jwt_t jwt;
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    const char *assertion;

    ogs_sbi_self()->nf_instance->nf_type = OpenAPI_nf_type_SCP;

    CHECK(!added(&jwt, "http://127.0.0.1/nnrf-nfm/v1/nf-instances/a", NULL));

    request->h.method = ogs_strdup("PUT");
    request->h.uri = ogs_strdup("http://127.0.0.10:7777/nnrf-nfm/v1/nf-instances/" SMF_ID);
    CHECK(ogs_sbi_send_request_to_nrf(OpenAPI_service_name_nnrf_nfm, NULL, ogs_sbi_client_handler, request, NULL));
    assertion = ogs_sbi_header_get(request->http.headers, OGS_SBI_CUSTOM_CLIENT_CREDENTIALS);
    CHECK(assertion && ogs_sbi_jwt_parse(&jwt, assertion) == OGS_OK);
    if (assertion) {
        CHECK(!strcmp(ogs_sbi_json_get_string(jwt.claims, "sub"), SMF_ID));
        CHECK(!strcmp(ogs_sbi_json_get(jwt.claims, "aud")->child->valuestring, "NRF"));
        ogs_sbi_jwt_clear(&jwt);
    }
    ogs_sbi_request_free(request);

    ogs_sbi_self()->nf_instance->nf_type = OpenAPI_nf_type_SMF;
}

int main(void)
{
    ogs_sockaddr_t *addr = NULL;

    keys_init();
    make_keys();
    start();
    ogs_assert(ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", 7777, 0) == OGS_OK);
    fake_server.node.addr = addr;

    test_producer();
    test_token();
    test_consumer();
    test_scp();

    ogs_freeaddrinfo(addr);
    X509_free(smf_cert);
    X509_free(other_cert);
    X509_free(scp_cert);
    X509_free(amf_cert);
    ogs_sbi_jwt_key_free(nrf_key);
    ogs_sbi_context_final();
    ogs_app_terminate();
    keys_final();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
