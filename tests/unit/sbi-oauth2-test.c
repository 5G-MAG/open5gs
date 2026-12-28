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
 * An NF with token-based authorization. As a producer, it only accepts the requests with a token that the NRF gave for it; as a consumer, it asks
 * the NRF for the tokens, keeps them, and asks for another one when the producer does not take the one that it has. The NRF and the producer of
 * the second part are HTTP servers of this process.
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
static bool accepted_at(const char *path, ogs_sbi_jwt_key_t *key, const char *json, int exp)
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
    rc = authorized(path, authorization);
    ogs_free(authorization);
    ogs_free(token);
    cJSON_Delete(header);
    cJSON_Delete(claims);
    return rc;
}

static bool accepted(ogs_sbi_jwt_key_t *key, const char *json, int exp)
{
    return accepted_at(SM_CONTEXTS, key, json, exp);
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

    /* The management API of the AMF, by the name of the service and not by what the URI has */
    CHECK(!authorized("/namf-oam/v1/plmns", NULL));
    CHECK(answer.status == 401 && !strcmp(answer.challenge, "Bearer realm=\"http://127.0.0.1:7777/namf-oam/v1\""));
    CHECK(!accepted_at("/namf-oam/v1/plmns", nrf_key, CLAIMS(NRF_ID, "\"SMF\"", "namf-comm nsmf-pdusession", ""), 60));
    CHECK(answer.status == 403 && strstr(answer.challenge, "error=\"insufficient_scope\", scope=\"namf-oam\""));
    CHECK(accepted_at("/namf-oam/v1/plmns", nrf_key, CLAIMS(NRF_ID, "\"SMF\"", "namf-oam", ""), 60));
    CHECK(!accepted_at(SM_CONTEXTS "/namf-oam", nrf_key, CLAIMS(NRF_ID, "\"SMF\"", "namf-oam", ""), 60));
    CHECK(authorized("/nsmf-callback/v1/namf-oam", NULL));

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
    CHECK(authorized("/npcf-smpolicycontrol/v1/application-data-notify/1", NULL));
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

/*
 * TS 29.500 V19.7.1 clause 6.7.3: “those two scopes, together, grant access to those operations on resources that require a specific
 * authorization.”
 */
static void test_resource_scopes(void)
{
    static const struct { const char *method, *uri, *scopes; } cases[] = {
        { "POST", "/nmbsmf-mbssession/v1/mbs-sessions", "nmbsmf-mbssession:mbs-sessions" },
        { "PATCH", "http://127.0.0.1/nmbsmf-mbssession/v1/mbs-sessions/subscriptions/1?a=contexts", "nmbsmf-mbssession:mbs-sessions" },
        { "POST", "/nmbsmf-mbssession/v1/mbs-sessions/contexts/update", "nmbsmf-mbssession:mbs-contexts" },
        { "GET", "/nudm-sdm/v2/imsi-1/5mbs-data?a=b", "nudm-sdm:5mbs-data:read" },
        { "GET", "/nudm-sdm/v2/imsi-1/5mbs-data2", NULL }, { "GET", "/nudm-sdm/v2/imsi-1/am-data", NULL },
        { "GET", "/nudr-dr/v2/subscription-data/imsi-1/5mbs-data", "nudr-dr:subscription-data" },
        { "GET", "/nudr-dr/v2/policy-data/mbs-session-pol-data/1", "nudr-dr:policy-data nudr-dr:policy-data:mbs-session-pol-data:read" },
        { "POST", "/nmbsmf-tmgi/v1/tmgi", NULL }, { "POST", "/none/v1/mbs-sessions", NULL },
    };
    static const char service[] = CLAIMS(NRF_ID, "\"SMF\"", "nmbsmf-mbssession", "");
    static const char both[] = CLAIMS(NRF_ID, "\"SMF\"", "nmbsmf-mbssession nmbsmf-mbssession:mbs-sessions", "");
    const char *path = cases[0].uri;
    cJSON *profile = cJSON_Parse("{\"nfServices\":[{\"serviceName\":\"nmbsmf-mbssession\"},{\"serviceName\":\"nmbsmf-tmgi\"}],"
            "\"nfServiceList\":{\"1\":{\"serviceName\":\"nudr-dr\"}}}");
    ogs_sockaddr_t *addr = NULL;
    char *text = NULL;
    int i;

    ogs_assert(ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", 7777, 0) == OGS_OK);
    fake_server.node.addr = addr;
    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        const char *scopes = ogs_sbi_resource_scope(cases[i].method, cases[i].uri);

        CHECK(scopes == cases[i].scopes || (scopes && cases[i].scopes && !strcmp(scopes, cases[i].scopes)));
    }
    CHECK(ogs_sbi_resource_scope_is_granted("a b c", "c a") && !ogs_sbi_resource_scope_is_granted("a b", "a c"));

    CHECK(accepted_at(path, nrf_key, service, 60));
    ogs_sbi_oauth2_config()->resource_scopes = true;
    CHECK(!accepted_at(path, nrf_key, service, 60));
    CHECK(answer.status == 403 && strstr(answer.challenge,
                "error=\"insufficient_scope\", scope=\"nmbsmf-mbssession nmbsmf-mbssession:mbs-sessions\""));
    CHECK(accepted_at(path, nrf_key, both, 60));
    CHECK(!accepted_at("/nmbsmf-mbssession/v1/mbs-sessions/contexts/update", nrf_key, both, 60));
    CHECK(!accepted_at(path, nrf_key, CLAIMS(NRF_ID, "\"SMF\"", "nmbsmf-mbssession:mbs-sessions", ""), 60) &&
            strstr(answer.challenge, "scope=\"nmbsmf-mbssession\""));
    CHECK(accepted_at(SM_CONTEXTS, nrf_key, CLAIMS(NRF_ID, "\"SMF\"", "nsmf-pdusession", ""), 60));

    /* What the NRF needs to grant them */
    ogs_sbi_resource_scope_set_allowed(profile);
    text = cJSON_PrintUnformatted(profile);
    CHECK(!strcmp(text, "{\"nfServices\":[{\"serviceName\":\"nmbsmf-mbssession\",\"allowedOperationsPerNfType\":{"
                "\"SMF\":[\"nmbsmf-mbssession:mbs-contexts\"],\"AMF\":[\"nmbsmf-mbssession:mbs-contexts\"],"
                "\"NEF\":[\"nmbsmf-mbssession:mbs-sessions\"],\"MBSF\":[\"nmbsmf-mbssession:mbs-sessions\"],"
                "\"AF\":[\"nmbsmf-mbssession:mbs-sessions\"]}},{\"serviceName\":\"nmbsmf-tmgi\"}],\"nfServiceList\":{\"1\":{"
                "\"serviceName\":\"nudr-dr\",\"allowedOperationsPerNfType\":{\"UDM\":[\"nudr-dr:subscription-data\"],"
                "\"PCF\":[\"nudr-dr:policy-data\",\"nudr-dr:policy-data:mbs-session-pol-data:read\"]}}}}"));
    cJSON_free(text);
    cJSON_Delete(profile);
    {
        ogs_sbi_nf_instance_t *udr = ogs_sbi_nf_instance_add();
        ogs_sbi_request_t *request = NULL;

        ogs_sbi_nf_instance_set_id(udr, (char *)OTHER_ID);
        ogs_sbi_nf_instance_set_type(udr, OpenAPI_nf_type_UDR);
        ogs_sbi_nf_instance_set_status(udr, OpenAPI_nf_status_REGISTERED);
        ogs_sbi_nf_service_add_version(ogs_sbi_nf_service_add(udr, (char *)"1", OpenAPI_service_name_nudr_dr, OpenAPI_uri_scheme_http),
                OGS_SBI_API_V2, OGS_SBI_API_V2_0_0, NULL);
        request = ogs_nnrf_nfm_build_register_of(udr);
        CHECK(request && strstr(request->http.content, "\"UDM\":[\"nudr-dr:subscription-data\"]") &&
                strlen(request->http.content) == request->http.content_length);
        ogs_sbi_request_free(request);
        ogs_sbi_oauth2_config()->resource_scopes = false;
        request = ogs_nnrf_nfm_build_register_of(udr);
        CHECK(request && !strstr(request->http.content, "allowedOperations"));
        ogs_sbi_request_free(request);
        ogs_sbi_nf_instance_remove(udr);
    }
    ogs_freeaddrinfo(addr);
}

/* === Consumer === */

static struct {
    int num_of_request;
    char body[512];
    int status;                 /* What it answers if it is not 200 */
    int expires_in;
    const char *claims;         /* NULL: for the services of the SMF */
} nrf;

static struct {
    int num_of_request;
    int reject;                 /* How many of the next requests are rejected with a 401 */
    bool is_scope_insufficient; /* The rejected ones, with a 403 */
    char authorization[2][1024];/* The ones of the last two requests */
    char uri[256];
} producer;

static struct {
    int num;
    int status;
    char body[256];
} received;

static int nrf_cb(ogs_sbi_request_t *request, void *data)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(data));
    ogs_sbi_response_t *response = ogs_sbi_response_new();
    cJSON *body = cJSON_CreateObject(), *claims;
    char *token, *text;

    nrf.num_of_request++;
    CHECK(!strcmp(request->h.uri, "/oauth2/token"));
    CHECK(!ogs_sbi_header_find(request->http.headers, OGS_SBI_AUTHORIZATION));
    snprintf(nrf.body, sizeof(nrf.body), "%s", request->http.content ? request->http.content : "");
    response->status = nrf.status ? nrf.status : 200;
    if (nrf.status) {
        cJSON_AddStringToObject(body, "error", "unauthorized_client");
    } else {
        claims = cJSON_Parse(nrf.claims ? nrf.claims : CLAIMS(NRF_ID, "\"SMF\"", "nsmf-pdusession", ""));
        cJSON_AddNumberToObject(claims, "exp", ogs_sbi_jwt_now() + 60);
        cJSON_AddNumberToObject(claims, "number", nrf.num_of_request);
        token = ogs_sbi_jwt_sign(nrf_key, NULL, claims);
        cJSON_AddStringToObject(body, "access_token", token);
        cJSON_AddStringToObject(body, "token_type", "Bearer");
        if (nrf.expires_in)
            cJSON_AddNumberToObject(body, "expires_in", nrf.expires_in);
        ogs_free(token);
        cJSON_Delete(claims);
    }
    text = cJSON_PrintUnformatted(body);
    response->http.content = ogs_strdup(text);
    response->http.content_length = strlen(text);
    ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    cJSON_free(text);
    cJSON_Delete(body);
    ogs_assert(ogs_sbi_server_send_response(stream, response));
    return OGS_OK;
}

static int consumer_cb(int status, ogs_sbi_response_t *response, void *data)
{
    CHECK(data == &received);
    received.num++;
    received.status = status == OGS_OK ? response->status : status;
    received.body[0] = 0;
    if (response) {
        if (response->http.content)
            snprintf(received.body, sizeof(received.body), "%s", response->http.content);
        ogs_sbi_response_free(response);
    }
    return OGS_OK;
}

/* The requests that the common handler of the servers accepts are answered here, as an NF does with its events */
static void answer_events(void)
{
    ogs_event_t *e = NULL;

    while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK) {
        ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(e->sbi.data));
        ogs_sbi_response_t *response = ogs_sbi_response_new();
        const char *authorization = ogs_sbi_header_find(e->sbi.request->http.headers, OGS_SBI_AUTHORIZATION);

        producer.num_of_request++;
        memcpy(producer.authorization[1], producer.authorization[0], sizeof(producer.authorization[0]));
        snprintf(producer.authorization[0], sizeof(producer.authorization[0]), "%s", authorization ? authorization : "");
        snprintf(producer.uri, sizeof(producer.uri), "%s", e->sbi.request->h.uri);
        CHECK(e->sbi.request->http.content && !strcmp(e->sbi.request->http.content, "{\"a\":1}"));
        CHECK(ogs_hash_count(e->sbi.request->http.params) == 1);
        response->status = 200;
        if (producer.reject) {
            producer.reject--;
            response->status = producer.is_scope_insufficient ? 403 : 401;
            ogs_sbi_header_set(response->http.headers, OGS_SBI_WWW_AUTHENTICATE, producer.is_scope_insufficient ?
                    "Bearer realm=\"a\", error=\"insufficient_scope\", scope=\"a\"" : "Bearer realm=\"a\", error=\"invalid_token\"");
        }
        ogs_assert(ogs_sbi_server_send_response(stream, response));
        ogs_event_free(e);
    }
}

static ogs_sbi_client_t *producer_client;

static void ask(const char *path, const char *callback)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    request->h.method = ogs_strdup("POST");
    request->h.uri = ogs_msprintf("http://127.0.0.1:%d%s", PRODUCER_PORT, path);
    request->http.content = ogs_strdup("{\"a\":1}");
    request->http.content_length = strlen(request->http.content);
    ogs_sbi_header_set(request->http.params, "name", "value");
    if (callback)
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CUSTOM_CALLBACK, callback);
    CHECK(ogs_sbi_client_send_request(producer_client, consumer_cb, request, &received));
    ogs_sbi_request_free(request);
}

/* Until there are these answers, or none in five seconds */
static void run(int num_of_received)
{
    ogs_time_t end = ogs_get_monotonic_time() + ogs_time_from_sec(5);

    while (received.num < num_of_received && ogs_get_monotonic_time() < end) {
        ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(5));
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
        answer_events();
    }
}

static void clear(void)
{
    memset(&nrf, 0, sizeof(nrf));
    memset(&producer, 0, sizeof(producer));
    memset(&received, 0, sizeof(received));
    nrf.expires_in = 60;
}

static void test_consumer(void)
{
    ogs_sbi_server_t *server = NULL;
    ogs_sockaddr_t *addr = NULL;
    char expected[256];

    ogs_assert(ogs_sbi_server_start_all(ogs_sbi_server_handler) == OGS_OK);
    ogs_assert(ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", NRF_PORT, 0) == OGS_OK);
    server = ogs_sbi_server_add(NULL, OpenAPI_uri_scheme_http, addr, NULL);
    ogs_freeaddrinfo(addr);
    ogs_assert(server && server->actions->start(server, nrf_cb) == OGS_OK);
    ogs_assert(ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", PRODUCER_PORT, 0) == OGS_OK);
    producer_client = ogs_sbi_client_add(OpenAPI_uri_scheme_http, NULL, 0, addr, NULL);
    ogs_freeaddrinfo(addr);
    ogs_assert(producer_client);

    /* One token for the requests that need the same one */
    clear();
    ask(SM_CONTEXTS, NULL);
    ask(SM_CONTEXTS, NULL);
    run(2);
    CHECK(received.num == 2 && received.status == 200 && nrf.num_of_request == 1 && producer.num_of_request == 2);
    CHECK(!strncmp(producer.authorization[0], "Bearer ", 7) && !strcmp(producer.authorization[0], producer.authorization[1]));
    snprintf(expected, sizeof(expected), "grant_type=client_credentials&nfInstanceId=%s&nfType=SMF&targetNfType=SMF&scope=nsmf-pdusession",
            ogs_sbi_self()->nf_instance->id);
    CHECK(!strcmp(nrf.body, expected));
    ask(SM_CONTEXTS, NULL);
    run(3);
    CHECK(received.num == 3 && nrf.num_of_request == 1);

    /* The producer does not take it any more: the same request goes once with a new one, and it is the one that is kept */
    clear();
    producer.reject = 1;
    ask(SM_CONTEXTS, NULL);
    run(1);
    CHECK(received.num == 1 && received.status == 200 && nrf.num_of_request == 1 && producer.num_of_request == 2);
    CHECK(strcmp(producer.authorization[0], producer.authorization[1]) && producer.authorization[1][0]);
    ask(SM_CONTEXTS, NULL);
    run(2);
    CHECK(received.num == 2 && nrf.num_of_request == 1);

    /* And it is not repeated any more */
    clear();
    producer.reject = 10;
    ask(SM_CONTEXTS, NULL);
    run(1);
    CHECK(received.num == 1 && received.status == 401 && producer.num_of_request == 2 && nrf.num_of_request == 1);

    /* A token that expires */
    clear();
    nrf.expires_in = 1;
    ask(SM_CONTEXTS, NULL);
    run(1);
    ogs_msleep(1100);
    ask(SM_CONTEXTS, NULL);
    run(2);
    CHECK(received.num == 2 && received.status == 200 && nrf.num_of_request == 2);
    ogs_msleep(1100);

    /* The NRF does not give it, or does not say */
    clear();
    nrf.status = 400;
    ask(SM_CONTEXTS, NULL);
    run(1);
    CHECK(received.num == 1 && received.status == 403 && strstr(received.body, "ACCESS_TOKEN_DENIED") && producer.num_of_request == 0);
    nrf.status = 503;
    ask(SM_CONTEXTS, NULL);
    run(2);
    CHECK(received.num == 2 && received.status == 503 && producer.num_of_request == 0);

    /* The notifications do not have a token */
    clear();
    ask("/nsmf-callback/v1/sdmsubscription-notify/imsi-1", NULL);
    ask("/none/v1/a", NULL);
    run(2);
    CHECK(received.num == 2 && received.status == 200 && nrf.num_of_request == 0 && !producer.authorization[0][0] && !producer.authorization[1][0]);
    ask(SM_CONTEXTS, "Nudm_SDM_Notification");
    run(3);
    CHECK(received.num == 3 && received.status == 401 && nrf.num_of_request == 0);

    /* The token for one NF instance */
    clear();
    ogs_sbi_oauth2_config()->by_nf_instance = true;
    {
        ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_add();
        ogs_sbi_nf_instance_t *mb_smf = ogs_sbi_nf_instance_add();
        ogs_sbi_nf_service_t *nf_service;

        /* The MB-SMF has the address of the SMF, but not the service */
        ogs_sbi_nf_instance_set_id(mb_smf, (char *)"6cb58eca-4e84-41ed-aa10-9f892634b770");
        ogs_sbi_nf_instance_set_type(mb_smf, OpenAPI_nf_type_MB_SMF);
        nf_service = ogs_sbi_nf_service_add(mb_smf, (char *)"1", OpenAPI_service_name_nmbsmf_mbssession, OpenAPI_uri_scheme_http);
        OGS_SBI_SETUP_CLIENT(nf_service, producer_client);
        ogs_sbi_nf_instance_set_id(nf_instance, (char *)OTHER_ID);
        ogs_sbi_nf_instance_set_type(nf_instance, OpenAPI_nf_type_SMF);
        nf_service = ogs_sbi_nf_service_add(nf_instance, (char *)"1", OpenAPI_service_name_nsmf_pdusession, OpenAPI_uri_scheme_http);
        OGS_SBI_SETUP_CLIENT(nf_service, producer_client);
        ask(SM_CONTEXTS, NULL);
        run(1);
        CHECK(received.num == 1 && nrf.num_of_request == 1 && strstr(nrf.body, "&targetNfInstanceId=" OTHER_ID "&") && !strstr(nrf.body, "targetNfType"));
        ogs_sbi_nf_instance_remove(nf_instance);
        ogs_sbi_nf_instance_remove(mb_smf);
    }
    ogs_sbi_oauth2_config()->by_nf_instance = false;

    /* The scope of the resource, when the producer says that it needs it, or from the start; but not for a service that has none */
#define MBS_SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"
    clear();
    nrf.claims = CLAIMS(NRF_ID, "\"SMF\"", "nmbsmf-mbssession nmbsmf-mbssession:mbs-sessions", "");
    producer.reject = 1;
    producer.is_scope_insufficient = true;
    ask(MBS_SESSIONS, NULL);
    run(1);
    CHECK(received.num == 1 && received.status == 200 && nrf.num_of_request == 2 && producer.num_of_request == 2);
    CHECK(strstr(nrf.body, "&scope=nmbsmf-mbssession%20nmbsmf-mbssession%3Ambs-sessions") != NULL);
    producer.reject = 10;
    ask(MBS_SESSIONS, NULL);
    run(2);
    CHECK(received.num == 2 && received.status == 403 && nrf.num_of_request == 2 && producer.num_of_request == 4);
    producer.reject = 0;
    ogs_sbi_oauth2_config()->resource_scopes = true;
    ask(MBS_SESSIONS, NULL);
    run(3);
    CHECK(received.num == 3 && received.status == 200 && nrf.num_of_request == 3 && producer.num_of_request == 5);
    ogs_sbi_oauth2_config()->resource_scopes = false;
    clear();
    producer.reject = 10;
    producer.is_scope_insufficient = true;
    ask(SM_CONTEXTS, NULL);
    run(1);
    CHECK(received.num == 1 && received.status == 403 && producer.num_of_request == 1);

    /* What waits for a token when the NF stops is answered */
    clear();
    nrf.expires_in = 1;
    ask(SM_CONTEXTS, NULL);
    run(1);
    ogs_msleep(1100);
    ask(SM_CONTEXTS, NULL);
    ogs_sbi_client_stop_all();
    CHECK(received.num == 2 && received.status == OGS_DONE);
}

int main(void)
{
    keys_init();
    test_init();

    test_producer();
    test_resource_scopes();
    test_consumer();

    ogs_sbi_server_stop_all();
    ogs_sbi_context_final();
    ogs_sbi_jwt_key_free(nrf_key);
    ogs_sbi_jwt_key_free(other_key);
    ogs_app_terminate();
    keys_final();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
