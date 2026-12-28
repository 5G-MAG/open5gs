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
 * An NF service consumer, the SCP and a producer over TLS, each one with its certificate: the SCP relays only what is of the NF of the
 * certificate. The SCP is another process, because the server does the TLS handshake without going back to the event loop. The keys and the
 * certificates are made each time.
 */

#include <sys/wait.h>
#include <unistd.h>

#include "context.h"
#include "sbi-path.h"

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

#define SCP_PORT 18093
#define NRF_PORT 18094
#define PRODUCER_PORT 18095
#define SMF_ID "1cb58eca-4e84-41ed-aa10-9f892634b770"
#define AMF_ID "2cb58eca-4e84-41ed-aa10-9f892634b770"
#define SCP_ID "3cb58eca-4e84-41ed-aa10-9f892634b770"

static char config[] = "/tmp/open5gs-test-XXXXXX";

/* One turn of the event loop */
static void run_once(void)
{
    ogs_event_t *e = NULL;

    ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(5));
    ogs_timer_mgr_expire(ogs_app()->timer_mgr);
    while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK) {
        if (e->id == OGS_EVENT_SBI_CLIENT)
            ogs_sbi_response_free(e->sbi.response);
        ogs_event_free(e);
    }
}

/* === SCP === */

/* Until the test closes its end of \p control */
static void run_scp(int ready, int control)
{
    const char *argv[] = { "scp-tls", "-c", config, NULL };
    char c = 0;

    ogs_assert(ogs_app_initialize(NULL, NULL, argv) == OGS_OK);
    ogs_assert(ogs_app_parse_local_conf("scp") == OGS_OK);
    ogs_sbi_context_init(OpenAPI_nf_type_SCP);
    scp_context_init();
    ogs_assert(ogs_sbi_context_parse_config("scp", "nrf", "next_scp") == OGS_OK);
    ogs_assert(scp_context_parse_config() == OGS_OK);
    ogs_assert(scp_sbi_open() == OGS_OK);
    ogs_assert(write(ready, &c, 1) == 1);

    ogs_assert(ogs_nonblocking(control) == OGS_OK);
    while (read(control, &c, 1) != 0)
        run_once();

    scp_sbi_close();
    scp_context_final();
    ogs_sbi_context_final();
    ogs_app_terminate();
}

/* === NRF and producer === */

static struct {
    int num;
    char authorization[1024];
    bool from_scp;      /* By the certificate of the client */
} producer;

static void answer(ogs_sbi_stream_t *stream, int status, const char *body)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    response->status = status;
    if (body) {
        response->http.content = ogs_strdup(body);
        response->http.content_length = strlen(body);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }
    ogs_assert(ogs_sbi_server_send_response(stream, response));
}

static int server_cb(ogs_sbi_request_t *request, void *data)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(data));

    if (OGS_PORT(ogs_sbi_server_from_stream(stream)->node.addr) == PRODUCER_PORT) {
        const char *authorization = ogs_sbi_header_find(request->http.headers, OGS_SBI_AUTHORIZATION);

        producer.num++;
        snprintf(producer.authorization, sizeof(producer.authorization), "%s", authorization ? authorization : "");
        producer.from_scp = request->peer_cert && ogs_sbi_x509_has_nf_type(request->peer_cert, "SCP");
        answer(stream, 200, "{}");
    } else if (!strcmp(request->h.uri, "/oauth2/token")) {
        answer(stream, 200, "{\"access_token\":\"a.b.c\",\"token_type\":\"Bearer\",\"expires_in\":100}");
    } else if (!strncmp(request->h.uri, "/nnrf-disc/v1/nf-instances", strlen("/nnrf-disc/v1/nf-instances"))) {
        char *body = ogs_msprintf(
                "{\"validityPeriod\":30,\"nfInstances\":[{\"nfInstanceId\":\"" SMF_ID "\",\"nfType\":\"SMF\",\"nfStatus\":\"REGISTERED\","
                "\"ipv4Addresses\":[\"127.0.0.1\"],\"nfServices\":[{\"serviceInstanceId\":\"1\",\"serviceName\":\"nsmf-pdusession\","
                "\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"https\","
                "\"nfServiceStatus\":\"REGISTERED\",\"ipEndPoints\":[{\"ipv4Address\":\"127.0.0.1\",\"port\":%d}]}]}]}", PRODUCER_PORT);

        answer(stream, 200, body);
        ogs_free(body);
    } else
        answer(stream, 404, NULL);
    return OGS_OK;
}

/* === Consumers === */

/* A client of the SCP with the certificate of this NF */
static ogs_sbi_client_t *consumer(const char *name)
{
    ogs_sockaddr_t *addr = NULL;
    ogs_sbi_client_t *client = NULL;
    char file[32];

    ogs_assert(ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", SCP_PORT, 0) == OGS_OK);
    client = ogs_sbi_client_add(OpenAPI_uri_scheme_https, NULL, 0, addr, NULL);
    ogs_freeaddrinfo(addr);
    ogs_assert(client && client->private_key && client->cert);
    ogs_free(client->private_key);
    ogs_free(client->cert);
    snprintf(file, sizeof(file), "%s.key", name);
    client->private_key = ogs_strdup(key_path(file));
    snprintf(file, sizeof(file), "%s.crt", name);
    client->cert = ogs_strdup(key_path(file));
    return client;
}

static struct {
    bool done;
    int status;
    char cause[64];
} received;

static int consumer_cb(int status, ogs_sbi_response_t *response, void *data)
{
    received.done = true;
    received.status = status == OGS_OK ? response->status : status;
    if (response) {
        cJSON *body = response->http.content ? cJSON_Parse(response->http.content) : NULL;
        const char *cause = ogs_sbi_json_get_string(body, "cause");

        snprintf(received.cause, sizeof(received.cause), "%s", cause ? cause : "");
        cJSON_Delete(body);
        ogs_sbi_response_free(response);
    }
    return OGS_OK;
}

/* The status of the response to this NF, that says that it is requester, NULL if it does not, with this Authorization or without it */
static int ask(ogs_sbi_client_t *client, const char *requester, const char *authorization)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_time_t end = ogs_get_monotonic_time() + ogs_time_from_sec(5);

    request->h.method = ogs_strdup("POST");
    request->h.uri = ogs_msprintf("https://127.0.0.1:%d/nsmf-pdusession/v1/sm-contexts", SCP_PORT);
    request->http.content = ogs_strdup("{}");
    request->http.content_length = 2;
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_USER_AGENT, "AMF-amf1");
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_TYPE, "SMF");
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_SERVICE_NAMES, "nsmf-pdusession");
    if (requester)
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_NF_INSTANCE_ID, requester);
    if (authorization)
        ogs_sbi_header_set(request->http.headers, OGS_SBI_AUTHORIZATION, authorization);

    memset(&received, 0, sizeof(received));
    memset(&producer, 0, sizeof(producer));
    CHECK(ogs_sbi_client_transmit(client, consumer_cb, request, NULL));
    ogs_sbi_request_free(request);
    while (!received.done && ogs_get_monotonic_time() < end)
        run_once();
    CHECK(received.done);
    return received.status;
}

/* "Bearer" and a token of the AMF; the SCP does not verify who signs it */
static char *token_of_the_amf(void)
{
    ogs_sbi_jwt_key_t *key = ogs_sbi_jwt_key_load_private(key_path("amf.key"), NULL);
    cJSON *claims = cJSON_CreateObject();
    char *token = NULL, *authorization = NULL;

    ogs_assert(key);
    cJSON_AddStringToObject(claims, "sub", AMF_ID);
    token = ogs_sbi_jwt_sign(key, NULL, claims);
    ogs_assert(token);
    authorization = ogs_msprintf("Bearer %s", token);
    ogs_free(token);
    cJSON_Delete(claims);
    ogs_sbi_jwt_key_free(key);
    return authorization;
}

/* === Tests === */

static void test_nf_of_the_certificate(void)
{
    ogs_sbi_client_t *amf = consumer("amf");
    char *token = token_of_the_amf();

    CHECK(ask(amf, AMF_ID, NULL) == 200 && producer.num == 1 && producer.from_scp);
    CHECK(!strcmp(producer.authorization, "Bearer a.b.c"));
    CHECK(ask(amf, AMF_ID, token) == 200 && producer.num == 1 && !strcmp(producer.authorization, token));
    ogs_free(token);
}

static void test_nf_in_the_name_of_another_one(void)
{
    ogs_sbi_client_t *smf = consumer("smf");
    char *token = token_of_the_amf();

    CHECK(ask(smf, AMF_ID, NULL) == 403 && producer.num == 0);
    CHECK(ask(smf, NULL, token) == 403 && producer.num == 0);
    CHECK(!strcmp(received.cause, "ACCESS_TOKEN_CLAIM_MISMATCH"));
    ogs_free(token);
}

static void test_certificate_of_another_ca(void)
{
    CHECK(ask(consumer("intruder"), AMF_ID, NULL) == OGS_ERROR && producer.num == 0);
}

/* <name>.key and <name>.crt, of an NF at 127.0.0.1 */
static void write_nf(const char *name, const char *id, const char *nf_type, X509 *ca, EVP_PKEY *ca_key)
{
    EVP_PKEY *key = key_write(name, key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1));
    char san[64];

    snprintf(san, sizeof(san), "IP:127.0.0.1,URI:urn:uuid:%s", id);
    X509_free(cert_write_with_type(name, key, san, nf_type, ca, ca_key, 3600));
    EVP_PKEY_free(key);
}

static void write_certificates(void)
{
    EVP_PKEY *ca_key = key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1), *other_key = key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1);
    X509 *ca = cert_write("ca", ca_key, NULL, NULL, NULL, 3600), *other_ca = cert_write("other-ca", other_key, NULL, NULL, NULL, 3600);

    write_nf("scp", SCP_ID, "SCP", ca, ca_key);
    write_nf("amf", AMF_ID, "AMF", ca, ca_key);
    write_nf("smf", SMF_ID, "SMF", ca, ca_key);
    write_nf("intruder", AMF_ID, "AMF", other_ca, other_key);
    X509_free(ca);
    X509_free(other_ca);
    EVP_PKEY_free(ca_key);
    EVP_PKEY_free(other_key);
}

/* The configuration of an NF, up to its servers; the certificate is the one of its servers and of its clients */
static void write_section(FILE *fp, const char *section, const char *cert)
{
    char key_file[32], cert_file[32];

    snprintf(key_file, sizeof(key_file), "%s.key", cert);
    snprintf(cert_file, sizeof(cert_file), "%s.crt", cert);
    fprintf(fp, "%s:\n  default:\n    tls:\n"
            "      server:\n        private_key: %s\n        cert: %s\n        verify_client: true\n        verify_client_cacert: %s\n"
            "      client:\n        cacert: %s\n        client_private_key: %s\n        client_cert: %s\n"
            "  sbi:\n    client:\n      nrf:\n        - uri: http://127.0.0.1:%d\n    server:\n",
            section, key_path(key_file), key_path(cert_file), key_path("ca.crt"), key_path("ca.crt"), key_path(key_file), key_path(cert_file),
            NRF_PORT);
}

static void write_config(void)
{
    FILE *fp = fdopen(mkstemp(config), "w");

    ogs_assert(fp);
    fprintf(fp, "logger:\n  level: fatal\n");
    write_section(fp, "scp", "scp");
    fprintf(fp, "      - address: 127.0.0.1\n        port: %d\n        scheme: https\n    oauth2:\n      enabled: true\n", SCP_PORT);
    write_section(fp, "smf", "smf");
    fprintf(fp, "      - address: 127.0.0.1\n        port: %d\n        scheme: https\n", PRODUCER_PORT);
    fprintf(fp, "      - address: 127.0.0.1\n        port: %d\n        scheme: http\n", NRF_PORT);
    fclose(fp);
}

int main(void)
{
    const char *argv[] = { "scp-tls", "-c", config, NULL };
    int ready[2], control[2], status = 0;
    pid_t scp;
    char c;

    keys_init();
    write_certificates();
    write_config();

    ogs_assert(pipe(ready) == 0 && pipe(control) == 0);
    scp = fork();
    ogs_assert(scp >= 0);
    if (scp == 0) {
        close(control[1]);
        run_scp(ready[1], control[0]);
        return 0;
    }
    close(ready[1]);
    close(control[0]);

    ogs_assert(ogs_app_initialize(NULL, NULL, argv) == OGS_OK);
    ogs_assert(ogs_app_parse_local_conf("smf") == OGS_OK);
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    ogs_assert(ogs_sbi_context_parse_config("smf", "nrf", "scp") == OGS_OK);
    ogs_assert(ogs_sbi_server_start_all(server_cb) == OGS_OK);
    ogs_assert(read(ready[0], &c, 1) == 1);

    test_nf_of_the_certificate();
    test_nf_in_the_name_of_another_one();
    test_certificate_of_another_ca();

    close(control[1]);
    CHECK(waitpid(scp, &status, 0) == scp && status == 0);

    ogs_sbi_client_stop_all();
    ogs_sbi_server_stop_all();
    ogs_sbi_context_final();
    ogs_app_terminate();
    unlink(config);
    keys_final();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
