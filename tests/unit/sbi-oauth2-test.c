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
 * A producer with token-based authorization: it only accepts the requests with a token that the NRF gave for it.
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
#define OTHER_ID "1cb58eca-4e84-41ed-aa10-9f892634b770"
#define PRODUCER_PORT 18087
#define NRF_PORT 18088

static ogs_sbi_jwt_key_t *nrf_key, *other_key;

static void test_init(void)
{
    static char file[64];
    const char *argv[] = { "sbi-oauth2", "-c", file, NULL };
    FILE *fp;

    EVP_PKEY_free(key_write("nrf", key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1)));
    EVP_PKEY_free(key_write("other", key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1)));
    snprintf(file, sizeof(file), "%s", key_path("test.yaml"));
    fp = fopen(file, "w");
    ogs_assert(fp);
    fprintf(fp, "logger:\n  level: fatal\n"
            "smf:\n  sbi:\n"
            "    server:\n      - address: 127.0.0.1\n        port: %d\n"
            "    client:\n      nrf:\n        - uri: http://127.0.0.1:%d\n"
            "    oauth2:\n      issuer: %s\n      nrf_key:\n        - %s\n",
            PRODUCER_PORT, NRF_PORT, NRF_ID, key_path("nrf.pub"));
    fclose(fp);

    ogs_assert(ogs_app_initialize(NULL, NULL, argv) == OGS_OK);
    ogs_assert(ogs_app_parse_local_conf("smf") == OGS_OK);
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    ogs_assert(ogs_sbi_context_parse_config("smf", "nrf", "scp") == OGS_OK);
    nrf_key = ogs_sbi_jwt_key_load_private(key_path("nrf.key"), NULL);
    other_key = ogs_sbi_jwt_key_load_private(key_path("other.key"), NULL);
    ogs_assert(nrf_key && other_key);
    ogs_plmn_id_build(&ogs_local_conf()->serving_plmn_id[0], 999, 70, 2);
    ogs_local_conf()->num_of_serving_plmn_id = 1;
}

/* === Producer === */

static struct {
    int num;
    int status;
    char challenge[512];
    char cause[64];
    char param[64];
} answer;

static bool fake_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *challenge = ogs_sbi_header_get(response->http.headers, OGS_SBI_WWW_AUTHENTICATE);
    cJSON *body = response->http.content ? cJSON_Parse(response->http.content) : NULL;
    const cJSON *param = cJSON_GetArrayItem(ogs_sbi_json_get(body, "invalidParams"), 0);

    answer.num++;
    answer.status = response->status;
    snprintf(answer.challenge, sizeof(answer.challenge), "%s", challenge ? challenge : "");
    snprintf(answer.cause, sizeof(answer.cause), "%s", ogs_sbi_json_get_string(body, "cause") ? ogs_sbi_json_get_string(body, "cause") : "");
    snprintf(answer.param, sizeof(answer.param), "%s", ogs_sbi_json_get_string(param, "param") ? ogs_sbi_json_get_string(param, "param") : "");
    cJSON_Delete(body);
    ogs_sbi_response_free(response);
    return true;
}

static ogs_sbi_server_actions_t fake_actions = { .send_response = fake_send_response };
static ogs_sbi_server_t fake_server = { .scheme = OpenAPI_uri_scheme_http, .actions = &fake_actions };
static ogs_sbi_stream_common_t fake_stream = { .id = 1000, .server = &fake_server };

/* The NF accepts a request with this header field; if it does not, the answer is in answer */
static bool authorized(const char *path, const char *authorization)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    bool rc;

    memset(&answer, 0, sizeof(answer));
    request->h.method = ogs_strdup("POST");
    request->h.uri = ogs_strdup(path);
    if (authorization)
        ogs_sbi_header_set(request->http.headers, "authorization", authorization);
    rc = ogs_sbi_oauth2_authorize(request, (ogs_sbi_stream_t *)&fake_stream);
    CHECK(answer.num == (rc ? 0 : 1));
    ogs_sbi_request_free(request);
    return rc;
}

#define SM_CONTEXTS "/nsmf-pdusession/v1/sm-contexts"

/* The same with a token of these claims, which is signed with the key; exp is relative */
static bool accepted(ogs_sbi_jwt_key_t *key, const char *json, int exp)
{
    cJSON *claims = cJSON_Parse(json), *header = cJSON_CreateObject();
    char *token, *authorization;
    bool rc;

    ogs_assert(claims);
    if (exp)
        cJSON_AddNumberToObject(claims, "exp", ogs_sbi_jwt_now() + exp);
    cJSON_AddStringToObject(header, "kid", key->kid);
    token = ogs_sbi_jwt_sign(key, header, claims);
    authorization = ogs_msprintf("bearer %s", token);
    rc = authorized(SM_CONTEXTS, authorization);
    ogs_free(authorization);
    ogs_free(token);
    cJSON_Delete(header);
    cJSON_Delete(claims);
    return rc;
}

#define CLAIMS(iss, aud, scope, more) \
    "{\"iss\":\"" iss "\",\"sub\":\"" OTHER_ID "\",\"aud\":" aud ",\"scope\":\"" scope "\"" more "}"

static void test_producer(void)
{
    ogs_sockaddr_t *addr = NULL;
    char *by_instance;

    ogs_assert(ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", 7777, 0) == OGS_OK);
    fake_server.node.addr = addr;

    /* The token */
    CHECK(accepted(nrf_key, CLAIMS(NRF_ID, "\"SMF\"", "nsmf-pdusession", ""), 60));
    CHECK(accepted(nrf_key, CLAIMS("0CB58ECA-4e84-41ed-aa10-9f892634b770", "\"SMF\"", "nsmf-nic nsmf-pdusession", ",\"other\":1"), 60));
    by_instance = ogs_msprintf("{\"iss\":\"%s\",\"sub\":\"a\",\"aud\":[\"%s\",\"%s\"],\"scope\":\"nsmf-pdusession\"}",
            NRF_ID, OTHER_ID, ogs_sbi_self()->nf_instance->id);
    CHECK(accepted(nrf_key, by_instance, 60));
    ogs_free(by_instance);
    CHECK(accepted(nrf_key, CLAIMS(NRF_ID, "\"SMF\"", "nsmf-pdusession", ",\"producerPlmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}"), 60));

    /* No token, or one that is not valid */
    CHECK(!authorized(SM_CONTEXTS, NULL));
    CHECK(answer.status == 401 && !strcmp(answer.challenge, "Bearer realm=\"http://127.0.0.1:7777/nsmf-pdusession/v1\"") && !answer.cause[0]);
    CHECK(!authorized(SM_CONTEXTS, "Basic YTpi"));
    CHECK(answer.status == 401 && strstr(answer.challenge, "error=\"invalid_token\""));
    CHECK(!authorized(SM_CONTEXTS, "Bearer a.b.c"));
    CHECK(answer.status == 401 && strstr(answer.challenge, "error=\"invalid_token\""));
    CHECK(!accepted(other_key, CLAIMS(NRF_ID, "\"SMF\"", "nsmf-pdusession", ""), 60));
    CHECK(answer.status == 401 && strstr(answer.challenge, "error=\"invalid_token\""));
    CHECK(!accepted(nrf_key, CLAIMS(NRF_ID, "\"SMF\"", "nsmf-pdusession", ""), -1));
    CHECK(answer.status == 401 && strstr(answer.challenge, "error=\"invalid_token\"") && !answer.cause[0]);
    CHECK(!accepted(nrf_key, CLAIMS(NRF_ID, "\"SMF\"", "nsmf-pdusession", ",\"nbf\":253402300000"), 60));
    CHECK(answer.status == 401);

    /* Claims that are missing */
    CHECK(!accepted(nrf_key, CLAIMS(NRF_ID, "\"SMF\"", "nsmf-pdusession", ""), 0));
    CHECK(answer.status == 401 && !strcmp(answer.cause, "ACCESS_TOKEN_CLAIM_MISSING") && !strcmp(answer.param, "exp"));
    CHECK(!accepted(nrf_key, "{\"sub\":\"a\",\"aud\":\"SMF\",\"scope\":\"nsmf-pdusession\"}", 60));
    CHECK(answer.status == 401 && !strcmp(answer.param, "iss"));
    CHECK(!accepted(nrf_key, "{\"iss\":\"" NRF_ID "\",\"aud\":\"SMF\",\"scope\":\"nsmf-pdusession\"}", 60));
    CHECK(answer.status == 401 && !strcmp(answer.param, "sub"));
    CHECK(!accepted(nrf_key, "{\"iss\":\"" NRF_ID "\",\"sub\":\"a\",\"scope\":\"nsmf-pdusession\"}", 60));
    CHECK(answer.status == 401 && !strcmp(answer.param, "aud"));
    CHECK(!accepted(nrf_key, "{\"iss\":\"" NRF_ID "\",\"sub\":\"a\",\"aud\":\"SMF\"}", 60));
    CHECK(answer.status == 401 && !strcmp(answer.param, "scope"));

    /* A token for something else */
    CHECK(!accepted(nrf_key, CLAIMS(OTHER_ID, "\"SMF\"", "nsmf-pdusession", ""), 60));
    CHECK(answer.status == 403 && !strcmp(answer.cause, "ACCESS_TOKEN_CLAIM_MISMATCH") && !strcmp(answer.param, "iss"));
    CHECK(!accepted(nrf_key, CLAIMS(NRF_ID, "\"AMF\"", "nsmf-pdusession", ""), 60));
    CHECK(answer.status == 403 && !strcmp(answer.param, "aud"));
    CHECK(!accepted(nrf_key, CLAIMS(NRF_ID, "[\"" OTHER_ID "\"]", "nsmf-pdusession", ""), 60));
    CHECK(answer.status == 403 && !strcmp(answer.param, "aud"));
    CHECK(!accepted(nrf_key, CLAIMS(NRF_ID, "[\"SMF\"]", "nsmf-pdusession", ""), 60));
    CHECK(!accepted(nrf_key, CLAIMS(NRF_ID, "\"SMF\"", "nsmf-pdusession", ",\"producerPlmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"), 60));
    CHECK(answer.status == 403 && !strcmp(answer.param, "producerPlmnId"));
    CHECK(!accepted(nrf_key, CLAIMS(NRF_ID, "\"SMF\"", "nsmf-pdusession", ",\"producerNfSetId\":\"set1\""), 60));
    CHECK(answer.status == 403 && !strcmp(answer.param, "producerNfSetId"));
    CHECK(!accepted(nrf_key, CLAIMS(NRF_ID, "\"SMF\"", "nsmf-pdusession-other nsmf", ""), 60));
    CHECK(answer.status == 403 && strstr(answer.challenge, "error=\"insufficient_scope\", scope=\"nsmf-pdusession\""));

    /* The slices that the NF serves */
    ogs_sbi_self()->nf_instance->s_nssai[0].sst = 1;
    ogs_sbi_self()->nf_instance->s_nssai[0].sd.v = 0x10;
    ogs_sbi_self()->nf_instance->num_of_s_nssai = 1;
    CHECK(accepted(nrf_key, CLAIMS(NRF_ID, "\"SMF\"", "nsmf-pdusession", ",\"producerSnssaiList\":[{\"sst\":2},{\"sst\":1,\"sd\":\"000010\"}]"), 60));
    CHECK(!accepted(nrf_key, CLAIMS(NRF_ID, "\"SMF\"", "nsmf-pdusession", ",\"producerSnssaiList\":[{\"sst\":1}]"), 60));
    CHECK(answer.status == 403 && !strcmp(answer.param, "producerSnssaiList"));
    ogs_sbi_self()->nf_instance->num_of_s_nssai = 0;

    /* The notifications and the services of the NRF do not have a token, and what is not a service is for the NF to reject */
    CHECK(authorized("/nsmf-callback/v1/sdmsubscription-notify/imsi-1", NULL));
    CHECK(authorized("/nnrf-nfm/v1/nf-status-notify", NULL));
    CHECK(authorized("/nmbsmf-mbssession/v1/mbs-context-status-notify/1", NULL));
    CHECK(authorized("/nnrf-disc/v1/nf-instances", NULL));
    CHECK(authorized("/none/v1/a", NULL));
    CHECK(!authorized("/nmbsmf-mbssession/v1/mbs-sessions", NULL));
    CHECK(!authorized("/nmbsmf-mbssession/v1/mbs-sessions/mbs-context-status-notify", NULL));
    CHECK(!authorized("http://127.0.0.1/nmbsmf-tmgi/v1/tmgi?a=b", NULL));

    /* It is optional, but it cannot be wrong */
    ogs_sbi_oauth2_config()->required = false;
    CHECK(authorized(SM_CONTEXTS, NULL));
    CHECK(!authorized(SM_CONTEXTS, "Bearer a.b.c"));
    ogs_sbi_oauth2_config()->required = true;

    ogs_sbi_oauth2_config()->enabled = false;
    CHECK(authorized(SM_CONTEXTS, NULL));
    ogs_sbi_oauth2_config()->enabled = true;

    ogs_freeaddrinfo(addr);
}

int main(void)
{
    keys_init();
    test_init();

    test_producer();

    ogs_sbi_server_stop_all();
    ogs_sbi_context_final();
    ogs_sbi_jwt_key_free(nrf_key);
    ogs_sbi_jwt_key_free(other_key);
    ogs_app_terminate();
    keys_final();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
