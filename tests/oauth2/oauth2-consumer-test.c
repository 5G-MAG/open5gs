/*
 * Test of the NF service consumer side of OAuth 2.0 (lib/sbi/oauth2.c, lib/sbi/client.c): a request to the API of a service
 * obtains an access token from the NRF first, keeps it for the next requests, sends it as a Bearer token, and does not use it
 * again once the producer has answered with a Bearer challenge.
 *
 * One process, one HTTP/2 server on the loopback address that stands for the NRF (the token endpoint) and for the producer (an
 * API that checks the token with ogs_sbi_oauth2_server_reject(), as ogs_sbi_server_handler() does) at the same time. The
 * requests go through the real HTTP/2 client of lib/sbi. Self-contained (its own main): `meson test oauth2-consumer`. The key
 * is generated here, nothing secret is checked in.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"

#include <openssl/evp.h>
#include <openssl/pem.h>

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

#define TEST_PORT 18177
#define NRF_ID "f7a3b1f2-0000-4000-8000-000000000001"
#define SDM "http://127.0.0.1:18177/nudm-sdm/v2/imsi-001010000000001/nssai"
/* a second producer, on another loopback address: another client, and an NF instance of its own */
#define SDM2 "http://127.0.0.2:18177/nudm-sdm/v2/imsi-001010000000002/nssai"
#define PRODUCER2_ID "f7a3b1f2-0000-4000-8000-000000000002"

static char dir[] = "/tmp/oauth2-consumer-test-XXXXXX";
static ogs_sbi_oauth2_key_t *nrf_key;

/* what the server saw and what it is told to do */
static int num_of_token_requests, num_of_api_requests, num_of_other_requests;
static ogs_sbi_oauth2_token_req_t last_token_req;
static char token_targets[8][64];       /* targetNfInstanceId of each token request, in the order they came */
static char *last_authorization;        /* the Authorization header of the last request to the API */
static int token_lifetime = 600;
static bool token_refused;              /* answer the token request with invalid_scope */
static char *last_authorization2;       /* the Authorization header that the second producer received */
static int force_status;                /* answer the next API request with this status and the challenge below */
static const char *force_challenge;     /* the WWW-Authenticate header of that answer, NULL for none */
static bool replace_token_first;        /* another request has stored a newer token by the time the refusal arrives */
#define BEARER_CHALLENGE "Bearer realm=\"x\", error=\"invalid_token\""
#define NEWER_TOKEN "newer.token.value"

static void answer(void *data, int status, const char *content_type, const char *content, const char *challenge)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(OGS_POINTER_TO_UINT(data));
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    ogs_assert(stream);
    ogs_assert(response);
    response->status = status;
    if (content) {
        response->http.content = ogs_strdup(content);
        response->http.content_length = strlen(content);
        ogs_sbi_header_set(response->http.headers, "Content-Type", content_type);
    }
    if (challenge) ogs_sbi_header_set(response->http.headers, "WWW-Authenticate", challenge);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

static int server_cb(ogs_sbi_request_t *request, void *data)
{
    const char *resource = ogs_sbi_oauth2_request_resource(request);
    const char *authorization = ogs_sbi_oauth2_header_get(request->http.headers, "Authorization");

    if (resource && !strcmp(resource, OGS_SBI_OAUTH2_RESOURCE_TOKEN)) {
        /* the NRF: the token for what is asked, signed with the key of the test */
        ogs_sbi_oauth2_claims_t claims;
        char *payload, *token, *body;

        if (num_of_token_requests < 8) token_targets[num_of_token_requests][0] = '\0';
        num_of_token_requests++;
        ogs_sbi_oauth2_token_req_clear(&last_token_req);
        if (ogs_sbi_oauth2_token_req_parse(request->http.content, &last_token_req) != OGS_OK || authorization) {
            answer(data, 400, "application/json", "{\"error\":\"invalid_request\"}", NULL);
            return OGS_OK;
        }
        if (num_of_token_requests <= 8 && last_token_req.target_nf_instance_id)
            snprintf(token_targets[num_of_token_requests - 1], sizeof(token_targets[0]), "%s", last_token_req.target_nf_instance_id);
        if (token_refused) {
            answer(data, 400, "application/json", "{\"error\":\"invalid_scope\"}", NULL);
            return OGS_OK;
        }
        memset(&claims, 0, sizeof(claims));
        claims.iss = (char *)NRF_ID;
        claims.sub = last_token_req.nf_instance_id;
        claims.is_aud = true;
        if (last_token_req.target_nf_instance_id) {
            /* a token for one producer instance: the audience is that instance */
            claims.aud_id[0] = last_token_req.target_nf_instance_id;
            claims.num_of_aud_id = 1;
        } else {
            claims.aud_nf_type = last_token_req.target_nf_type;
        }
        claims.scope = last_token_req.scope;
        claims.exp = (int64_t)time(NULL) + token_lifetime;
        payload = ogs_sbi_oauth2_claims_build(&claims);
        token = ogs_sbi_oauth2_jws_sign(nrf_key, NULL, payload);
        body = ogs_sbi_oauth2_token_rsp_build(token, token_lifetime, NULL);
        answer(data, 200, "application/json", body, NULL);
        ogs_free(body);
        ogs_free(token);
        ogs_free(payload);
        return OGS_OK;
    }

    if (strstr(request->h.uri, "imsi-001010000000002")) {
        /* the second producer of the test: it has an identity of its own, so this process does not check the token as its own */
        num_of_api_requests++;
        if (last_authorization2) ogs_free(last_authorization2);
        last_authorization2 = authorization ? ogs_strdup(authorization) : NULL;
        answer(data, authorization && !strncmp(authorization, "Bearer ", 7) ? 200 : 401, "application/json", "{}", NULL);
        return OGS_OK;
    }

    if (strstr(request->h.uri, "/nudm-sdm/v2/") && !strstr(request->h.uri, "notify")) {
        /* the producer: the check of ogs_sbi_server_handler() */
        if (ogs_sbi_oauth2_server_reject(request, data))
            return OGS_OK;
        num_of_api_requests++;
        if (last_authorization) ogs_free(last_authorization);
        last_authorization = authorization ? ogs_strdup(authorization) : NULL;
        if (force_status) {
            int status = force_status;

            force_status = 0;
            if (replace_token_first)
                ogs_sbi_oauth2_cache_put(OpenAPI_nf_type_UDM, "nudm-sdm", NEWER_TOKEN, 600, (int64_t)time(NULL));
            replace_token_first = false;
            answer(data, status, "application/json", "{}", force_challenge);
            return OGS_OK;
        }
        answer(data, 200, "application/json", "{}", NULL);
        return OGS_OK;
    }

    num_of_other_requests++;
    answer(data, 200, "application/json", "{}", NULL);
    return OGS_OK;
}

/* the answers that the requests got, in the order they came */
#define MAX_ANSWERS 16
static struct {
    int rv;
    int status;
    uintptr_t id;
} answers[MAX_ANSWERS];
static int num_of_answers;

static int client_cb(int status, ogs_sbi_response_t *response, void *data)
{
    ogs_assert(num_of_answers < MAX_ANSWERS);
    answers[num_of_answers].rv = status;
    answers[num_of_answers].status = response ? response->status : 0;
    answers[num_of_answers].id = (uintptr_t)data;
    num_of_answers++;
    if (response) ogs_sbi_response_free(response);
    return OGS_OK;
}

static ogs_sbi_client_t *client, *client2;

static void send_request_via(ogs_sbi_client_t *via, const char *method, const char *uri, const char *authorization, uintptr_t id)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup(uri);
    if (authorization) ogs_sbi_header_set(request->http.headers, "Authorization", authorization);
    ogs_assert(true == ogs_sbi_client_send_request(via, client_cb, request, (void *)id));
    ogs_sbi_request_free(request);
}

static void send_request(const char *method, const char *uri, const char *authorization, uintptr_t id)
{
    send_request_via(client, method, uri, authorization, id);
}

/* drives the HTTP/2 server and client (one poll loop) until the answers are in */
static bool wait_for_answers(int expected)
{
    int i;

    for (i = 0; i < 500 && num_of_answers < expected; i++) {
        ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(10));
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
    }
    /* a little longer, to see that no more than expected comes */
    for (i = 0; i < 5; i++) {
        ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(10));
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
    }
    return num_of_answers == expected;
}

static void reset(void)
{
    num_of_token_requests = num_of_api_requests = num_of_other_requests = 0;
    num_of_answers = 0;
    force_status = 0;
    force_challenge = BEARER_CHALLENGE;
    replace_token_first = false;
    token_refused = false;
    token_lifetime = 600;
    if (last_authorization) { ogs_free(last_authorization); last_authorization = NULL; }
    if (last_authorization2) { ogs_free(last_authorization2); last_authorization2 = NULL; }
    ogs_sbi_oauth2_cache_clear();
}

/*
 * TS 29.500 V19.7.1 clause 6.7.3: “When Oauth2 authorization is used, the NF service consumer shall use the token received from NRF as a "Bearer" token and include it in the Authorization header of the HTTP service requests, as described in IETF RFC 6750 [23] clause 2.1.”
 * TS 29.510 V19.8.0 clause 6.3.5.2.2: “scope | string | M | 1 | This IE shall contain the scopes requested by the NF service consumer.”
 * TS 29.500 V19.7.1 clause 6.7.3: “All NFs and the NRF shall support the OAuth 2.0 authorization framework with "Client Credentials" grant type as specified in clause 4.4 of IETF RFC 6749 [22] , except that there is no "Authorization" HTTP request header in the access token request.”
 */
static void test_ac52d84fc86b_token_before_the_request(void)
{
    reset();
    send_request("GET", SDM, NULL, 1);
    CHECK(wait_for_answers(1));
    CHECK(answers[0].rv == OGS_OK && answers[0].status == 200 && answers[0].id == 1);
    /* the token request: the consumer, what it asks for */
    CHECK(num_of_token_requests == 1);
    CHECK_STR("client_credentials", last_token_req.grant_type);
    CHECK_STR(ogs_sbi_self()->nf_instance->id, last_token_req.nf_instance_id);
    CHECK(last_token_req.nf_type == OpenAPI_nf_type_UDM);
    CHECK(last_token_req.target_nf_type == OpenAPI_nf_type_UDM);
    CHECK_STR("nudm-sdm", last_token_req.scope);
    CHECK_STR("001", last_token_req.requester_mcc);
    /* the request itself carried the token (the producer would have refused it otherwise) */
    CHECK(num_of_api_requests == 1);
    CHECK(last_authorization && strncmp(last_authorization, "Bearer ", 7) == 0);
}

/*
 * TS 33.501 V19.7.0 clause 13.4.1.1.2: “The NF Service Consumer may store the received token(s). Stored tokens may be re-used for accessing service(s) from NF Service Producer NF type listed in claims (scope, audience) during their validity time.”
 */
static void test_token_is_kept(void)
{
    reset();
    send_request("GET", SDM, NULL, 1);
    CHECK(wait_for_answers(1));
    send_request("GET", SDM, NULL, 2);
    CHECK(wait_for_answers(2));
    CHECK(answers[1].status == 200);
    CHECK(num_of_token_requests == 1);
    CHECK(num_of_api_requests == 2);

    /* requests that arrive while the token is on its way wait for it, and ask for no token of their own */
    reset();
    send_request("GET", SDM, NULL, 1);
    send_request("GET", SDM, NULL, 2);
    send_request("GET", SDM, NULL, 3);
    CHECK(wait_for_answers(3));
    CHECK(answers[0].status == 200 && answers[1].status == 200 && answers[2].status == 200);
    CHECK(num_of_token_requests == 1);
    CHECK(num_of_api_requests == 3);

    /* a token that expires within the renewal margin is not kept */
    reset();
    token_lifetime = OGS_SBI_OAUTH2_RENEW_MARGIN - 1;
    send_request("GET", SDM, NULL, 1);
    CHECK(wait_for_answers(1));
    send_request("GET", SDM, NULL, 2);
    CHECK(wait_for_answers(2));
    CHECK(num_of_token_requests == 2);
    CHECK(answers[0].status == 200 && answers[1].status == 200);
}

/*
 * TS 29.500 V19.7.1 clause 6.7.3: “When an NF service consumer receives a "401 Unauthorized" or a "403 Forbidden" status code with a "WWW-Authenticate" header containing "Bearer" as the scheme for challenge it shall not repeat the same request without an OAuth2.0 access token or with an access token that has been already used. The NF service consumer may repeat the same request with a new OAuth 2.0 access token.”
 */
static void test_challenge_drops_the_token(void)
{
    reset();
    send_request("GET", SDM, NULL, 1);
    CHECK(wait_for_answers(1));
    CHECK(num_of_token_requests == 1);

    /* the producer refuses the token: the answer reaches the caller, the request is not repeated, the token is not used again */
    force_status = 401;
    send_request("GET", SDM, NULL, 2);
    CHECK(wait_for_answers(2));
    CHECK(answers[1].status == 401 && answers[1].id == 2);
    CHECK(num_of_api_requests == 2);
    CHECK(num_of_token_requests == 1);
    send_request("GET", SDM, NULL, 3);
    CHECK(wait_for_answers(3));
    CHECK(answers[2].status == 200);
    CHECK(num_of_token_requests == 2);
    CHECK(num_of_api_requests == 3);

    /* the same for a 403 */
    force_status = 403;
    send_request("GET", SDM, NULL, 4);
    CHECK(wait_for_answers(4));
    CHECK(answers[3].status == 403);
    send_request("GET", SDM, NULL, 5);
    CHECK(wait_for_answers(5));
    CHECK(answers[4].status == 200);
    CHECK(num_of_token_requests == 3);
}

/*
 * TS 29.500 V19.7.1 clause 6.7.3: “When an NF service consumer receives a "401 Unauthorized" or a "403 Forbidden" status code with a "WWW-Authenticate" header containing "Bearer" as the scheme for challenge it shall not repeat the same request without an OAuth2.0 access token or with an access token that has been already used. The NF service consumer may repeat the same request with a new OAuth 2.0 access token.”
 * Only a Bearer challenge says that the token was refused: the same status without a challenge, or with another scheme, is an answer of
 * the application and the token stays. A token that another request has stored in the meantime is not the one that was refused.
 */
static void test_only_a_bearer_challenge_drops_the_token(void)
{
    reset();
    send_request("GET", SDM, NULL, 1);
    CHECK(wait_for_answers(1));
    CHECK(num_of_token_requests == 1);

    force_status = 403;
    force_challenge = NULL;
    send_request("GET", SDM, NULL, 2);
    CHECK(wait_for_answers(2));
    CHECK(answers[1].status == 403);
    force_status = 401;
    force_challenge = "Basic realm=\"x\"";
    send_request("GET", SDM, NULL, 3);
    CHECK(wait_for_answers(3));
    CHECK(answers[2].status == 401);
    send_request("GET", SDM, NULL, 4);
    CHECK(wait_for_answers(4));
    CHECK(answers[3].status == 200);
    CHECK(num_of_token_requests == 1);
    CHECK(num_of_api_requests == 4);

    /* the refusal is of the token that was sent, not of the newer one that is stored now */
    force_status = 401;
    force_challenge = BEARER_CHALLENGE;
    replace_token_first = true;
    send_request("GET", SDM, NULL, 5);
    CHECK(wait_for_answers(5));
    CHECK(answers[4].status == 401);
    CHECK_STR(NEWER_TOKEN, ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_UDM, "nudm-sdm", 0));
    CHECK(num_of_token_requests == 1);
}

/*
 * TS 29.510 V19.8.0 clause 5.4.2.2.1: “If the access token request fails at the NRF, the NRF shall return "400 Bad Request" or "401 Unauthorized" status code, including in the response content a JSON object that provides details about the specific error that occurred.”
 * When the NRF gives no token the request is sent as it is (the producer decides), and the answer comes back to the caller.
 */
static void test_no_token_from_the_nrf(void)
{
    reset();
    token_refused = true;
    send_request("GET", SDM, NULL, 1);
    CHECK(wait_for_answers(1));
    CHECK(num_of_token_requests == 1);
    CHECK(answers[0].rv == OGS_OK && answers[0].status == 401 && answers[0].id == 1);
    CHECK(num_of_api_requests == 0);
    /* nothing is kept: the next request asks again */
    token_refused = false;
    send_request("GET", SDM, NULL, 2);
    CHECK(wait_for_answers(2));
    CHECK(num_of_token_requests == 2);
    CHECK(answers[1].status == 200);
}

/*
 * TS 29.500 V19.7.1 clause 6.7.3: “For request/response semantics service operations and for the subscribe and unsubscribe operations of subscribe/notify semantics service operations, an NF service consumer may use OAuth 2.0 for the authorization of the API access, based on local configuration.”
 * TS 29.500 V19.7.1 clause 6.7.3: “For the notify operation of subscribe/notify semantics service operations, in this release of this specification OAuth 2.0 access token is not used.”
 */
static void test_what_needs_no_token(void)
{
    ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();

    /* the NRF services, and a notification: sent as they are, no token is asked for */
    reset();
    send_request("GET", "http://127.0.0.1:18177/nnrf-disc/v1/nf-instances?target-nf-type=UDM&requester-nf-type=AMF", NULL, 1);
    send_request("POST", "http://127.0.0.1:18177/nudm-sdm/v2/imsi-001010000000001/sdm-change-notify", NULL, 2);
    CHECK(wait_for_answers(2));
    CHECK(num_of_token_requests == 0);
    CHECK(num_of_other_requests == 2);

    /* a request that carries an Authorization header already is the caller's own choice */
    reset();
    send_request("GET", SDM, "Bearer made.by.caller", 1);
    CHECK(wait_for_answers(1));
    CHECK(num_of_token_requests == 0);
    CHECK(answers[0].status == 401);
    CHECK(num_of_api_requests == 0);

    /* without "use_token" the consumer asks for nothing and sends nothing extra */
    reset();
    config->use_token = false;
    config->require_token = false;
    send_request("GET", SDM, NULL, 1);
    CHECK(wait_for_answers(1));
    CHECK(num_of_token_requests == 0);
    CHECK(answers[0].status == 200);
    CHECK(num_of_api_requests == 1);
    CHECK(last_authorization == NULL);
    config->use_token = true;
    config->require_token = true;
}

/*
 * TS 29.510 V19.8.0 clause 5.4.2.2.1: “The NF Service Consumer shall send a POST request to the "Token Endpoint", as described in IETF RFC 6749 [16], clause 3.2.”
 */
static void test_token_request_message(void)
{
    ogs_sbi_request_t *request = ogs_sbi_oauth2_build_token_request(OpenAPI_nf_type_MB_SMF, "nmbsmf-tmgi");
    ogs_sbi_oauth2_token_req_t req;

    CHECK(request != NULL);
    if (!request) return;
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, request->h.method);
    CHECK_STR("application/x-www-form-urlencoded", ogs_sbi_oauth2_header_get(request->http.headers, "Content-Type"));
    CHECK_STR("application/json", ogs_sbi_oauth2_header_get(request->http.headers, "Accept"));
    CHECK(ogs_sbi_oauth2_header_get(request->http.headers, "Authorization") == NULL);
    CHECK(request->http.content && request->http.content_length == strlen(request->http.content));
    CHECK(request->http.content && ogs_sbi_oauth2_token_req_parse(request->http.content, &req) == OGS_OK);
    CHECK_STR("nmbsmf-tmgi", req.scope);
    CHECK(req.target_nf_type == OpenAPI_nf_type_MB_SMF);
    CHECK_STR(ogs_sbi_self()->nf_instance->id, req.nf_instance_id);
    ogs_sbi_oauth2_token_req_clear(&req);
    ogs_sbi_request_free(request);
}

/*
 * TS 33.501 V19.7.0 clause 13.4.1.1.2: “1. The NF Service Consumer shall request an access token from the NRF for a specific NF Service Producer instance / NF Service Producer service instance. The request shall include the NF Instance Id(s) of the requested NF Service Producer, the expected NF Service name, optionally "additional scope" information (allowed resources and allowed actions (service operations) on the resources) and NF Instance Id of the NF Service Consumer.”
 * TS 33.501 V19.7.0 clause 13.4.1.1.2: “The NF Service Consumer may store the received token(s). Stored tokens may be re-used for accessing service(s) from NF Instance Id or several NF Instance Id(s) of the requested NF Service Producer instance listed in claims (scope, audience) during their validity time.”
 * TS 29.510 V19.8.0 clause 6.3.5.2.2: “This IE shall be included when the access token request is for an NF type and not for a specific NF / NF service instance. When present, this IE shall contain the NF type of the NF service producer.”
 * The setting token_per_instance (the consumer may ask for a token of one instance, instead of the NF type): the producer of a request is the NF instance whose client the request goes through; the token request names it and no NF type, the token is kept for that instance and for no other, and a refusal of the token drops it.
 */
static void test_token_for_the_instance(void)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();
    ogs_sbi_request_t *request;
    ogs_sbi_oauth2_token_req_t req;
    const int64_t now = (int64_t)time(NULL);

    /* in this process the client of the producer is the client of the NF instance of the process itself */
    self->client = client;

    /* off: the token is the one of the NF type, as before */
    reset();
    send_request("GET", SDM, NULL, 1);
    CHECK(wait_for_answers(1));
    CHECK(last_token_req.target_nf_instance_id == NULL);
    CHECK(last_token_req.target_nf_type == OpenAPI_nf_type_UDM);

    /* on */
    config->token_per_instance = true;
    reset();
    send_request("GET", SDM, NULL, 1);
    CHECK(wait_for_answers(1));
    CHECK(answers[0].rv == OGS_OK && answers[0].status == 200);
    CHECK(num_of_token_requests == 1);
    CHECK_STR(self->id, last_token_req.target_nf_instance_id);
    CHECK_STR(self->id, last_token_req.nf_instance_id);
    CHECK_STR("nudm-sdm", last_token_req.scope);
    CHECK(last_token_req.target_nf_type == OpenAPI_nf_type_NULL);
    CHECK(last_token_req.nf_type == OpenAPI_nf_type_NULL);
    CHECK(num_of_api_requests == 1);
    CHECK(last_authorization && strncmp(last_authorization, "Bearer ", 7) == 0);

    /* kept for the instance, not for the NF type */
    send_request("GET", SDM, NULL, 2);
    CHECK(wait_for_answers(2));
    CHECK(num_of_token_requests == 1);
    CHECK(num_of_api_requests == 2);
    CHECK(ogs_sbi_oauth2_cache_get_instance(self->id, "nudm-sdm", now) != NULL);
    CHECK(ogs_sbi_oauth2_cache_get_instance("4e0b2760-0356-42c4-b739-8d6aaa491bff", "nudm-sdm", now) == NULL);
    CHECK(ogs_sbi_oauth2_cache_get(OpenAPI_nf_type_UDM, "nudm-sdm", now) == NULL);

    /* a Bearer challenge drops the token of the instance */
    force_status = 403;
    send_request("GET", SDM, NULL, 3);
    CHECK(wait_for_answers(3));
    CHECK(answers[2].status == 403);
    CHECK(ogs_sbi_oauth2_cache_get_instance(self->id, "nudm-sdm", now) == NULL);
    send_request("GET", SDM, NULL, 4);
    CHECK(wait_for_answers(4));
    CHECK(answers[3].status == 200);
    CHECK(num_of_token_requests == 2);

    /*
     * two producers, each with its own client: a token for each of them, not one token for both (the token of an instance is
     * not good for another instance), also for requests that wait for their token together
     */
    {
        ogs_sbi_nf_instance_t *producer2 = ogs_sbi_nf_instance_add();

        ogs_sbi_nf_instance_set_id(producer2, (char *)PRODUCER2_ID);
        ogs_sbi_nf_instance_set_type(producer2, OpenAPI_nf_type_UDM);
        producer2->client = client2;
        reset();
        send_request("GET", SDM, NULL, 1);
        send_request_via(client2, "GET", SDM2, NULL, 2);
        send_request("GET", SDM, NULL, 3);
        CHECK(wait_for_answers(3));
        CHECK(answers[0].status == 200 && answers[1].status == 200 && answers[2].status == 200);
        CHECK(num_of_token_requests == 2);
        CHECK((!strcmp(token_targets[0], self->id) && !strcmp(token_targets[1], PRODUCER2_ID)) ||
                (!strcmp(token_targets[0], PRODUCER2_ID) && !strcmp(token_targets[1], self->id)));
        CHECK(ogs_sbi_oauth2_cache_get_instance(PRODUCER2_ID, "nudm-sdm", now) != NULL);
        /* the second producer got its own token, the one kept for it, not the one of the first */
        {
            const char *kept2 = ogs_sbi_oauth2_cache_get_instance(PRODUCER2_ID, "nudm-sdm", now);
            const char *kept1 = ogs_sbi_oauth2_cache_get_instance(self->id, "nudm-sdm", now);

            CHECK(kept2 && kept1 && strcmp(kept1, kept2) != 0);
            CHECK(last_authorization2 && kept2 && !strcmp(last_authorization2 + 7, kept2));
        }
        CHECK(ogs_sbi_oauth2_cache_get_instance(self->id, "nudm-sdm", now) != NULL);
        producer2->client = NULL;
        ogs_sbi_nf_instance_remove(producer2);
    }

    /* a client that no NF instance owns: the token of the NF type */
    self->client = NULL;
    reset();
    send_request("GET", SDM, NULL, 1);
    CHECK(wait_for_answers(1));
    CHECK(last_token_req.target_nf_instance_id == NULL);
    CHECK(last_token_req.target_nf_type == OpenAPI_nf_type_UDM);
    config->token_per_instance = false;

    /* the message of a token request for an instance: the instance, the service, the consumer; no NF types */
    request = ogs_sbi_oauth2_build_token_request_instance("4e0b2760-0356-42c4-b739-8d6aaa491b99", "nmbsmf-tmgi");
    CHECK(request != NULL);
    if (request) {
        CHECK(ogs_sbi_oauth2_token_req_parse(request->http.content, &req) == OGS_OK);
        CHECK_STR("4e0b2760-0356-42c4-b739-8d6aaa491b99", req.target_nf_instance_id);
        CHECK_STR("nmbsmf-tmgi", req.scope);
        CHECK_STR(self->id, req.nf_instance_id);
        CHECK(req.nf_type == OpenAPI_nf_type_NULL && req.target_nf_type == OpenAPI_nf_type_NULL);
        ogs_sbi_oauth2_token_req_clear(&req);
        ogs_sbi_request_free(request);
    }
}

static int setup(void)
{
    char path[96], keyfile[96];
    const char *argv[] = { "oauth2-consumer", "-c", path, NULL };
    ogs_sockaddr_t *addr = NULL;
    ogs_sbi_server_t *server;
    ogs_sbi_oauth2_config_t *config;
    EVP_PKEY *pkey;
    FILE *fp;
    char *pubfile;

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/udm.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs("logger:\n  level: error\nglobal:\n  max:\n    ue: 1024\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    if (ogs_app_parse_local_conf("udm") != OGS_OK) return OGS_ERROR;
    ogs_sbi_context_init(OpenAPI_nf_type_UDM);

    /* the key of the NRF: the NF takes its public key as the one to check tokens with */
    snprintf(keyfile, sizeof(keyfile), "%s/nrf.pem", dir);
    pkey = EVP_EC_gen("P-256");
    fp = fopen(keyfile, "w");
    if (!pkey || !fp) return OGS_ERROR;
    PEM_write_PrivateKey(fp, pkey, NULL, NULL, 0, NULL, NULL);
    fclose(fp);
    pubfile = ogs_msprintf("%s/nrf.pub.pem", dir);
    fp = fopen(pubfile, "w");
    if (!fp) return OGS_ERROR;
    PEM_write_PUBKEY(fp, pkey);
    fclose(fp);
    EVP_PKEY_free(pkey);
    nrf_key = ogs_sbi_oauth2_key_load_private(keyfile);
    if (!nrf_key) return OGS_ERROR;

    /* the NF: a consumer and, in this process, a producer as well */
    config = ogs_sbi_oauth2_config();
    config->use_token = true;
    config->require_token = true;
    config->issuer = NRF_ID;
    config->issuer_public_key = pubfile;

    /* the server (NRF and producer) and the client of the consumer to both */
    if (ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", TEST_PORT, 0) != OGS_OK) return OGS_ERROR;
    server = ogs_sbi_server_add("test", OpenAPI_uri_scheme_http, addr, NULL);
    if (!server) return OGS_ERROR;
    ogs_freeaddrinfo(addr);
    /* the server of the second producer: on 127.0.0.2 */
    if (ogs_getaddrinfo(&addr, AF_INET, "127.0.0.2", TEST_PORT, 0) != OGS_OK) return OGS_ERROR;
    server = ogs_sbi_server_add("test2", OpenAPI_uri_scheme_http, addr, NULL);
    if (!server) return OGS_ERROR;
    ogs_freeaddrinfo(addr);
    if (ogs_sbi_server_start_all(server_cb) != OGS_OK) return OGS_ERROR;

    if (ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", TEST_PORT, 0) != OGS_OK) return OGS_ERROR;
    client = ogs_sbi_client_add(OpenAPI_uri_scheme_http, NULL, 0, addr, NULL);
    ogs_freeaddrinfo(addr);
    if (!client) return OGS_ERROR;
    ogs_sbi_self()->nrf_instance->client = client;
    /* the NRF has an id, as when it is learnt from the SCP or from the configuration: it is not a producer of a token */
    ogs_sbi_nf_instance_set_id(ogs_sbi_self()->nrf_instance, (char *)NRF_ID);

    /* the client of the second producer of the test of the tokens of instances */
    if (ogs_getaddrinfo(&addr, AF_INET, "127.0.0.2", TEST_PORT, 0) != OGS_OK) return OGS_ERROR;
    client2 = ogs_sbi_client_add(OpenAPI_uri_scheme_http, NULL, 0, addr, NULL);
    ogs_freeaddrinfo(addr);
    if (!client2) return OGS_ERROR;

    /* the PLMN of the consumer */
    ogs_plmn_id_build(&ogs_sbi_self()->nf_instance->plmn_id[0], 1, 1, 2);
    ogs_sbi_self()->nf_instance->num_of_plmn_id = 1;
    return OGS_OK;
}

int main(void)
{
    char cmd[128];

    if (setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up\n");
        return 2;
    }

    test_token_request_message();
    test_ac52d84fc86b_token_before_the_request();
    test_token_is_kept();
    test_challenge_drops_the_token();
    test_only_a_bearer_challenge_drops_the_token();
    test_no_token_from_the_nrf();
    test_what_needs_no_token();
    test_token_for_the_instance();

    reset();
    ogs_sbi_oauth2_token_req_clear(&last_token_req);
    ogs_sbi_oauth2_key_free(nrf_key);
    ogs_sbi_server_stop_all();
    snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
    if (system(cmd) != 0) fprintf(stderr, "cannot remove %s\n", dir);

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
