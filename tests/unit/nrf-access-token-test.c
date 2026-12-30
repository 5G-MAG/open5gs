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


/* The NRF only gives an access token to the NF service consumers that the NF service producers let in, and only for what they let. */

#include "context.h"
#include "access-token.h"
#include "nrf-sm.h"
#include "sbi-keys.h"
#include "bounded.h"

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
#define AF_ID "2cb58eca-4e84-41ed-aa10-9f892634b770"
#define UDM_ID "3cb58eca-4e84-41ed-aa10-9f892634b770"
#define UDM2_ID "4cb58eca-4e84-41ed-aa10-9f892634b770"
#define UNKNOWN_ID "5cb58eca-4e84-41ed-aa10-9f892634b770"

static struct {
    int status;
    char allow[32];
    char cache_control[32];
    cJSON *body;
    cJSON *header;      /* Those of the token */
    cJSON *claims;
} answer;

static ogs_sbi_jwt_key_t *public_key;

/* The request that has no answer yet. The HTTP server frees it when it is answered, and the NF cannot use it after that. */
static ogs_sbi_request_t *served;

static bool fake_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *allow = ogs_sbi_header_get(response->http.headers, OGS_SBI_ALLOW);
    const char *cache_control = ogs_sbi_header_get(response->http.headers, OGS_SBI_CACHE_CONTROL);
    const char *token;
    ogs_sbi_jwt_t jwt;

    answer.status = response->status;
    snprintf(answer.allow, sizeof(answer.allow), "%s", allow ? allow : "");
    snprintf(answer.cache_control, sizeof(answer.cache_control), "%s", cache_control ? cache_control : "");
    answer.body = response->http.content ? cJSON_Parse(response->http.content) : NULL;
    token = ogs_sbi_json_get_string(answer.body, "access_token");
    if (token) {
        CHECK(ogs_sbi_jwt_parse(&jwt, token) == OGS_OK);
        CHECK(ogs_sbi_jwt_verify(&jwt, public_key));
        answer.header = cJSON_Duplicate(jwt.header, 1);
        answer.claims = cJSON_Duplicate(jwt.claims, 1);
        ogs_sbi_jwt_clear(&jwt);
    }
    ogs_sbi_response_free(response);
    if (served)
        ogs_sbi_request_free(served);
    served = NULL;
    return true;
}

static ogs_sbi_server_actions_t fake_actions = { .send_response = fake_send_response };
static ogs_sbi_server_t fake_server = { .scheme = OpenAPI_uri_scheme_http, .actions = &fake_actions };
static ogs_sbi_stream_common_t fake_stream = { .id = 1000, .server = &fake_server };

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    return &fake_stream;
}

static X509 *peer_cert;             /* That the consumer has in TLS */
static const char *cca_subject;     /* That its client credentials assertion has */

static int request(const char *method, const char *uri, const char *type, const char *body)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    cJSON_Delete(answer.body);
    cJSON_Delete(answer.header);
    cJSON_Delete(answer.claims);
    memset(&answer, 0, sizeof(answer));
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup(uri);
    if (type)
        ogs_sbi_header_set(request->http.headers, "content-type", type);
    if (body) {
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
    }
    if (peer_cert) {
        X509_up_ref(peer_cert);
        request->peer_cert = peer_cert;
    }
    if (cca_subject)
        request->cca_subject = ogs_strdup(cca_subject);
    CHECK(nrf_access_token_handles(request));
    nrf_access_token_handle_request((ogs_sbi_stream_t *)&fake_stream, request);
    ogs_sbi_request_free(request);
    return answer.status;
}

static int token(const char *form)
{
    return request("POST", "/oauth2/token", "application/x-www-form-urlencoded", form);
}

static bool is(const cJSON *object, const char *name, const char *value)
{
    const char *text = ogs_sbi_json_get_string(object, name);

    return text && !strcmp(text, value);
}

static bool is_error(int status, const char *error)
{
    return answer.status == status && is(answer.body, "error", error);
}

static void add_nf(const char *id, OpenAPI_nf_type_e type, const char *profile)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_find((char *)id);

    if (!nf_instance) {
        nf_instance = ogs_sbi_nf_instance_add();
        ogs_sbi_nf_instance_set_id(nf_instance, (char *)id);
        ogs_sbi_nf_instance_set_type(nf_instance, type);
    }
    nrf_access_token_set_profile(nf_instance, cJSON_Parse(profile));
}

#define BASE "grant_type=client_credentials&nfInstanceId=" SMF_ID "&nfType=SMF"

static void add_udm(const char *id, const char *of_profile, const char *of_service)
{
    char *profile = ogs_msprintf("{%s\"nfServices\":[{\"serviceName\":\"nudm-sdm\"%s},{\"serviceName\":\"nudm-uecm\"}]}", of_profile, of_service);

    add_nf(id, OpenAPI_nf_type_UDM, profile);
    ogs_free(profile);
}

static void test_authenticated(const char *name, const char *san, bool accepted)
{
    EVP_PKEY *pkey = key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1);

    peer_cert = cert_write(name, pkey, san, NULL, NULL, 3600);
    token(BASE "&targetNfType=UDM&scope=nudm-sdm");
    CHECK(accepted ? answer.status == 200 : is_error(400, "invalid_client"));
    X509_free(peer_cert);
    peer_cert = NULL;
    EVP_PKEY_free(pkey);
}

static void test_request(void)
{
    /* The parameters are as in the example of TS 29.510 V19.8.0 clause 6.3.5.2.2 */
    CHECK(token(BASE "&targetNfType=UDM&scope=nudm-sdm+nudm-uecm&requesterPlmn=%7B%22mcc%22%3A%22999%22%2C%22mnc%22%3A%2270%22%7D"
            "&targetPlmn=%7B%22mcc%22%3A%22999%22%2C%22mnc%22%3A%2270%22%7D&other=1") == 200);
    CHECK(!strcmp(answer.cache_control, "no-store") && is(answer.body, "token_type", "Bearer") && !ogs_sbi_json_get(answer.body, "scope"));
    CHECK(ogs_sbi_json_get(answer.body, "expires_in")->valueint == 100);
    CHECK(is(answer.header, "alg", "ES256") && is(answer.header, "kid", public_key->kid));
    CHECK(is(answer.claims, "iss", NRF_ID) && is(answer.claims, "sub", SMF_ID) && is(answer.claims, "aud", "UDM"));
    CHECK(is(answer.claims, "scope", "nudm-sdm nudm-uecm") && ogs_sbi_json_get(answer.claims, "exp")->valuedouble > ogs_sbi_jwt_now() + 90);
    CHECK(is(ogs_sbi_json_get(answer.claims, "producerPlmnId"), "mcc", "999") && is(ogs_sbi_json_get(answer.claims, "consumerPlmnId"), "mnc", "70"));

    CHECK(token(BASE "&targetNfInstanceId=" UDM_ID "&scope=nudm-sdm") == 200);
    CHECK(cJSON_GetArraySize(ogs_sbi_json_get(answer.claims, "aud")) == 1 &&
            !strcmp(ogs_sbi_json_get(answer.claims, "aud")->child->valuestring, UDM_ID));

    /* Of what is asked for, what there is; the response says so */
    CHECK(token(BASE "&targetNfType=UDM&scope=nudm-sdm%20nudm-ueau") == 200);
    CHECK(is(answer.claims, "scope", "nudm-sdm") && is(answer.body, "scope", "nudm-sdm") && is(answer.claims, "aud", "UDM"));

    token("nfInstanceId=" SMF_ID "&targetNfType=UDM&scope=nudm-sdm");
    CHECK(is_error(400, "invalid_request"));
    token("grant_type=password&nfInstanceId=" SMF_ID "&targetNfType=UDM&scope=nudm-sdm");
    CHECK(is_error(400, "unsupported_grant_type"));
    token("grant_type=client_credentials&targetNfType=UDM&scope=nudm-sdm");
    CHECK(is_error(400, "invalid_request"));
    token(BASE "&targetNfType=UDM");
    CHECK(is_error(400, "invalid_request"));
    token(BASE "&scope=nudm-sdm");
    CHECK(is_error(400, "invalid_request"));
    token(BASE "&targetNfType=UDM&scope=nudm-sdm&scope=nudm-uecm");
    CHECK(is_error(400, "invalid_request"));
    token(BASE "&targetNfType=UDM&scope=nudm-sdm&requesterPlmn=999");
    CHECK(is_error(400, "invalid_request"));
    token(BASE "&targetNfType=UDM&scope=nudm-sdm&other=%0");
    CHECK(is_error(400, "invalid_request"));
    token(BASE "&targetNfType=UDM&scope=nudm-sdm%00");
    CHECK(is_error(400, "invalid_request"));
    token(BASE "&targetNfType=none&scope=nudm-sdm");
    CHECK(is_error(400, "invalid_request"));
    token(BASE "&targetNfType=UDM&scope=nudm-sdm++nudm-uecm");
    CHECK(is_error(400, "invalid_scope"));
    token(BASE "&targetNfType=UDM&scope=nudm-ueau");
    CHECK(is_error(400, "invalid_scope"));
    token(NULL);
    CHECK(is_error(400, "invalid_request"));

    /* The consumer has to be who it says */
    token("grant_type=client_credentials&nfInstanceId=" UNKNOWN_ID "&nfType=SMF&targetNfType=UDM&scope=nudm-sdm");
    CHECK(is_error(400, "invalid_client"));
    token("grant_type=client_credentials&nfInstanceId=" SMF_ID "&nfType=AMF&targetNfType=UDM&scope=nudm-sdm");
    CHECK(is_error(400, "invalid_client"));
    token(BASE "&targetNfType=UDM&scope=nudm-sdm&requesterPlmn=%7B%22mcc%22%3A%22001%22%2C%22mnc%22%3A%2270%22%7D");
    CHECK(is_error(400, "invalid_client"));
    token(BASE "&targetNfType=UDM&scope=nudm-sdm&requesterSnssaiList=%5B%7B%22sst%22%3A3%7D%5D");
    CHECK(is_error(400, "invalid_client"));

    /* also in what authenticates it */
    test_authenticated("smf", "URI:urn:uuid:" SMF_ID, true);
    test_authenticated("udm", "URI:urn:uuid:" UDM_ID, false);
    test_authenticated("none", "DNS:udm.example", true);
    cca_subject = SMF_ID;
    CHECK(token(BASE "&targetNfType=UDM&scope=nudm-sdm") == 200);
    cca_subject = UDM_ID;
    token(BASE "&targetNfType=UDM&scope=nudm-sdm");
    CHECK(is_error(400, "invalid_client"));
    cca_subject = NULL;

    CHECK(request("GET", "/oauth2/token", NULL, NULL) == 405 && !strcmp(answer.allow, "POST"));
    CHECK(request("POST", "/oauth2/token", "application/json", "{}") == 415);
    CHECK(request("POST", "/oauth2/other", "application/json", "{}") == 404);
}

static bool token_with_a_large_pattern(void)
{
    token("grant_type=client_credentials&nfInstanceId=" AF_ID "&nfType=AF&targetNfType=UDM&scope=nudm-sdm&requesterFqdn=af.example");
    CHECK(is_error(400, "unauthorized_client"));
    return !failures;
}

/* Each attribute of the NFProfile, and that the one of the service prevails */
static void test_authorization(void)
{
#define SDM_OF_UDM BASE "&targetNfType=UDM&scope=nudm-sdm"
#define AF_SDM "grant_type=client_credentials&nfInstanceId=" AF_ID "&nfType=AF&targetNfType=UDM&scope=nudm-sdm"
    add_udm(UDM_ID, "\"allowedNfTypes\":[\"AMF\",\"SMF\"],", "");
    CHECK(token(SDM_OF_UDM) == 200);
    token(AF_SDM);
    CHECK(is_error(400, "unauthorized_client"));
    add_udm(UDM_ID, "\"allowedNfTypes\":[\"AMF\"],", ",\"allowedNfTypes\":[\"SMF\"]");
    CHECK(token(SDM_OF_UDM) == 200);
    add_udm(UDM_ID, "\"allowedNfTypes\":[\"SMF\"],", ",\"allowedNfTypes\":[\"AMF\"]");
    token(SDM_OF_UDM);
    CHECK(is_error(400, "unauthorized_client"));

    add_udm(UDM_ID, "", ",\"allowedPlmns\":[{\"mcc\":\"001\",\"mnc\":\"01\"}]");
    token(SDM_OF_UDM);
    CHECK(is_error(400, "unauthorized_client"));
    add_udm(UDM_ID, "\"plmnList\":[{\"mcc\":\"999\",\"mnc\":\"70\"}],", ",\"allowedPlmns\":[{\"mcc\":\"001\",\"mnc\":\"01\"}]");
    CHECK(token(SDM_OF_UDM) == 200);

    add_udm(UDM_ID, "", ",\"allowedNfDomains\":[\"^[a-z]+\\\\.example$\"]");
    CHECK(token(SDM_OF_UDM) == 200);
    token(AF_SDM);
    CHECK(answer.status == 403 && is(answer.body, "cause", "MISSING_PARAMETER") &&
            is(ogs_sbi_json_get(answer.body, "invalidParams")->child, "param", "requesterFqdn"));
    token(AF_SDM "&requesterFqdn=af.other");
    CHECK(is_error(400, "unauthorized_client"));
    CHECK(token(AF_SDM "&requesterFqdn=af.example") == 200);
    add_udm(UDM_ID, "", ",\"allowedNfDomains\":[\"^af\\\\.mnc[0-9]{3}\\\\.mcc[0-9]{3}$\"]");
    CHECK(token(AF_SDM "&requesterFqdn=af.mnc070.mcc999") == 200);
    /* A pattern that needs too much memory */
    add_udm(UDM_ID, "", ",\"allowedNfDomains\":[\"((af){1,100}){1,100}\"]");
    token(AF_SDM "&requesterFqdn=af.example");
    CHECK(is_error(400, "unauthorized_client"));
    add_udm(UDM_ID, "", ",\"allowedNfDomains\":[\"((((((((((((((((((((((((.+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+\"]");
    CHECK(is_bounded(token_with_a_large_pattern));

    add_udm(UDM_ID, "", ",\"allowedNssais\":[{\"sst\":1,\"sd\":\"000002\"}]");
    CHECK(token(SDM_OF_UDM) == 200);
    token(AF_SDM);
    CHECK(answer.status == 403 && is(ogs_sbi_json_get(answer.body, "invalidParams")->child, "param", "requesterSnssaiList"));
    CHECK(token(AF_SDM "&requesterSnssaiList=%5B%7B%22sst%22%3A1%2C%22sd%22%3A%22000002%22%7D%5D") == 200);
    token(AF_SDM "&requesterSnssaiList=%5B%7B%22sst%22%3A1%7D%5D");
    CHECK(is_error(400, "unauthorized_client"));
    add_udm(UDM_ID, "", ",\"allowedNssais\":[{\"sst\":1,\"sdRanges\":[{\"start\":\"000003\",\"end\":\"000009\"}]}]");
    token(SDM_OF_UDM);
    CHECK(is_error(400, "unauthorized_client"));

    /* An NF of an SNPN is only let in if it is the one of the producer, or one that it allows */
    add_nf(AF_ID, OpenAPI_nf_type_AF, "{\"snpnList\":[{\"mcc\":\"999\",\"mnc\":\"70\",\"nid\":\"00000000001\"}]}");
    add_udm(UDM_ID, "", "");
    token(AF_SDM);
    CHECK(is_error(400, "unauthorized_client"));
    add_udm(UDM_ID, "\"allowedSnpns\":[{\"mcc\":\"999\",\"mnc\":\"70\",\"nid\":\"00000000001\"}],", "");
    CHECK(token(AF_SDM) == 200);
    add_nf(AF_ID, OpenAPI_nf_type_AF, "{}");

    /* The scopes of the resources and operations */
#define OPERATION "nudm-sdm%3Aam-data%3Aread"
    add_udm(UDM_ID, "", "");
    CHECK(token(SDM_OF_UDM "+" OPERATION) == 200 && is(answer.body, "scope", "nudm-sdm"));
    add_udm(UDM_ID, "", ",\"allowedOperationsPerNfType\":{\"SMF\":[\"nudm-sdm:am-data:read\"]}");
    CHECK(token(SDM_OF_UDM "+" OPERATION) == 200 && is(answer.claims, "scope", "nudm-sdm nudm-sdm:am-data:read"));
    CHECK(token(AF_SDM "+" OPERATION) == 200 && is(answer.claims, "scope", "nudm-sdm"));
    add_udm(UDM_ID, "", ",\"allowedOperationsPerNfType\":{\"SMF\":[\"nudm-sdm:am-data:read\"]},"
            "\"allowedOperationsPerNfInstanceOverrides\":true,\"allowedOperationsPerNfInstance\":{\"" SMF_ID "\":[\"nudm-sdm:other\"]}");
    CHECK(token(SDM_OF_UDM "+" OPERATION) == 200 && is(answer.claims, "scope", "nudm-sdm"));

    /* Only one of the two UDMs lets the SMF in: the token is not good for the other one */
    add_udm(UDM_ID, "", "");
    add_udm(UDM2_ID, "", ",\"allowedNfTypes\":[\"AMF\"]");
    CHECK(token(SDM_OF_UDM) == 200 && cJSON_GetArraySize(ogs_sbi_json_get(answer.claims, "aud")) == 1 &&
            !strcmp(ogs_sbi_json_get(answer.claims, "aud")->child->valuestring, UDM_ID));

    /* The target */
    add_udm(UDM2_ID, "\"nfSetIdList\":[\"set2\"],\"sNssais\":[{\"sst\":2}],", "");
    CHECK(token(SDM_OF_UDM "&targetNfSetId=set2&targetSnssaiList=%5B%7B%22sst%22%3A2%7D%5D") == 200);
    CHECK(is(answer.claims, "producerNfSetId", "set2") && cJSON_GetArraySize(ogs_sbi_json_get(answer.claims, "producerSnssaiList")) == 1);
    token(SDM_OF_UDM "&targetNfSetId=set3");
    CHECK(is_error(400, "invalid_scope"));
    token(SDM_OF_UDM "&targetNsiList=a&targetNsiList=b");
    CHECK(is_error(400, "invalid_scope"));
    token(SDM_OF_UDM "&targetPlmn=%7B%22mcc%22%3A%22001%22%2C%22mnc%22%3A%2201%22%7D");
    CHECK(is_error(400, "invalid_scope"));
}

static int retrieve_key(const char *issuer, const char *parameter, const char *value)
{
    char body[512];

    snprintf(body, sizeof(body), "{\"issuer\":\"%s\",\"headerParameters\":{\"%s\":\"%s\"}}", issuer, parameter, value);
    return request("POST", "/oauth2/retrieve-key", "application/json", body);
}

static void test_retrieve_key(void)
{
    char *expected = ogs_sbi_jwt_key_public_to_base64(public_key);

    CHECK(retrieve_key(NRF_ID, "kid", public_key->kid) == 200 && is(answer.body, "rawPubKey", expected));
    CHECK(retrieve_key(NRF_ID, "kid", "other") == 400 && is(answer.body, "cause", "KEY_IDENTIFICATION_FAIL"));
    CHECK(retrieve_key(NRF_ID, "alg", "ES256") == 400 && is(answer.body, "cause", "KEY_IDENTIFICATION_FAIL"));
    CHECK(retrieve_key(SMF_ID, "kid", public_key->kid) == 404 && is(answer.body, "cause", "UNKNOWN_ISSUER"));
    CHECK(request("POST", "/oauth2/retrieve-key", "application/json", "{}") == 400 && is(answer.body, "cause", "MANDATORY_IE_MISSING"));
    CHECK(request("POST", "/oauth2/retrieve-key", "application/json", "{") == 400);
    ogs_free(expected);
}

/* A PUT or PATCH of the NF instance, as the HTTP server gives it to the NRF */
static int nf_request(const char *method, const char *type, const char *body)
{
    nrf_event_t *e = nrf_event_new(OGS_EVENT_SBI_SERVER);
    ogs_fsm_t sm;

    memset(&sm, 0, sizeof(sm));
    memset(&answer, 0, sizeof(answer));
    served = ogs_sbi_request_new();
    served->h.method = ogs_strdup(method);
    served->h.uri = ogs_strdup("/nnrf-nfm/v1/nf-instances/" UNKNOWN_ID);
    ogs_sbi_header_set(served->http.headers, OGS_SBI_CONTENT_TYPE, type);
    served->http.content = ogs_strdup(body);
    served->http.content_length = strlen(body);
    e->h.sbi.request = served;
    e->h.sbi.data = OGS_UINT_TO_POINTER(fake_stream.id);
    nrf_state_operational(&sm, e);
    ogs_event_free(e);
    cJSON_Delete(answer.body);
    answer.body = NULL;
    return answer.status;
}

static void test_registered_nf(void)
{
#define PROFILE "{\"nfInstanceId\":\"" UNKNOWN_ID "\",\"nfType\":\"SMF\",\"nfStatus\":\"REGISTERED\",\"ipv4Addresses\":[\"127.0.0.4\"]}"
    static const char form[] = "grant_type=client_credentials&nfInstanceId=" UNKNOWN_ID "&nfType=SMF&targetNfType=UDM&scope=nudm-sdm";
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    CHECK(token(form) != 200);
    CHECK(nf_request("PUT", OGS_SBI_CONTENT_JSON_TYPE, PROFILE) == 201);
    CHECK(token(form) == 200);
    CHECK(nf_request("PATCH", OGS_SBI_CONTENT_PATCH_TYPE, "[{\"op\":\"replace\",\"path\":\"/nfStatus\",\"value\":\"REGISTERED\"}]") == 204);
    CHECK(nf_request("PUT", OGS_SBI_CONTENT_JSON_TYPE, PROFILE) == 200);
    CHECK(token(form) == 200);

    CHECK(nf_request("PUT", OGS_SBI_CONTENT_MULTIPART_TYPE "; boundary=a", "--a\r\nContent-Type: application/json\r\n\r\n" PROFILE "\r\n--a--\r\n") == 200);
    nf_instance = ogs_sbi_nf_instance_find((char *)UNKNOWN_ID);
    CHECK(nf_instance && nf_instance->profile && is(nf_instance->profile, "nfInstanceId", UNKNOWN_ID));
    if (nf_instance)
        nrf_nf_fsm_fini(nf_instance);
}

int main(void)
{
    static char file[64];
    const char *argv[] = { "nrf-access-token", "-c", file, NULL };
    ogs_sbi_request_t *off;
    FILE *fp;

    keys_init();
    EVP_PKEY_free(key_write("nrf", key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1)));
    snprintf(file, sizeof(file), "%s", key_path("test.yaml"));
    fp = fopen(file, "w");
    ogs_assert(fp);
    fprintf(fp, "logger:\n  level: fatal\nnrf:\n  sbi:\n    server:\n      - address: 127.0.0.1\n"
            "    oauth2:\n      issuer: %s\n      private_key: %s\n      token_duration: 100\n", NRF_ID, key_path("nrf.key"));
    fclose(fp);
    ogs_assert(ogs_app_initialize(NULL, NULL, argv) == OGS_OK);
    ogs_assert(ogs_app_parse_local_conf("nrf") == OGS_OK);
    ogs_log_install_domain(&__nrf_log_domain, "nrf", OGS_LOG_FATAL);
    ogs_sbi_context_init(OpenAPI_nf_type_NRF);
    ogs_assert(ogs_sbi_context_parse_config("nrf", NULL, "scp") == OGS_OK);
    CHECK(!strcmp(ogs_sbi_self()->nf_instance->id, NRF_ID));
    ogs_plmn_id_build(&ogs_local_conf()->serving_plmn_id[0], 999, 70, 2);
    ogs_local_conf()->num_of_serving_plmn_id = 1;
    public_key = ogs_sbi_jwt_key_load_public(key_path("nrf.pub"));
    ogs_assert(public_key);

    add_nf(SMF_ID, OpenAPI_nf_type_SMF, "{\"fqdn\":\"smf.example\",\"plmnList\":[{\"mcc\":\"999\",\"mnc\":\"70\"}],"
            "\"sNssais\":[{\"sst\":1,\"sd\":\"000002\"}]}");
    add_nf(AF_ID, OpenAPI_nf_type_AF, "{}");
    add_udm(UDM_ID, "", "");

    test_request();
    test_authorization();
    test_retrieve_key();
    test_registered_nf();

    /* Without the configuration, the NRF does not have the service */
    ogs_sbi_oauth2_config()->enabled = false;
    off = ogs_sbi_request_new();
    off->h.uri = ogs_strdup("/oauth2/token");
    CHECK(!nrf_access_token_handles(off));
    ogs_sbi_request_free(off);

    cJSON_Delete(answer.body);
    cJSON_Delete(answer.header);
    cJSON_Delete(answer.claims);
    ogs_sbi_jwt_key_free(public_key);
    ogs_sbi_context_final();
    ogs_app_terminate();
    keys_final();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
