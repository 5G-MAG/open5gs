/*
 * Unit test of the authorization server of the NRF (Nnrf_AccessToken, src/nrf/oauth2-handler.c): the access token request, the
 * answers to a request that cannot be served and the Retrieve Key Request custom operation.
 *
 * The NRF context is set up from a configuration with an "oauth2" section; the NF instances (the NF service consumers and the
 * NF service producers) are registered by hand, as the NRF state machine registers them. The tokens that the NRF issues are
 * verified here with the library of lib/sbi and with the key that the NRF hands out. Self-contained (its own main): it runs
 * on its own with `meson test nrf-oauth2`. The key is generated here, nothing secret is checked in.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "oauth2-handler.h"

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

static const char *AMF_ID = "4e0b2760-0356-42c4-b739-8d6aaa491b63";
static const char *SMF_ID = "4e0b2760-0356-42c4-b739-8d6aaa491b64";
static const char *NEF_ID = "4e0b2760-0356-42c4-b739-8d6aaa491b65";
static const char *UDM_ID = "4e0b2760-0356-42c4-b739-8d6aaa491b71";
static const char *MBSMF_ID = "4e0b2760-0356-42c4-b739-8d6aaa491b72";
static const char *PCF_ID = "4e0b2760-0356-42c4-b739-8d6aaa491b73";
static const char *AMF_MBS_ID = "4e0b2760-0356-42c4-b739-8d6aaa491b74";
static const char *PCF_MBS_ID = "4e0b2760-0356-42c4-b739-8d6aaa491b75";
static const char *CHF_ID = "4e0b2760-0356-42c4-b739-8d6aaa491b76";
static const char *BSF_ID = "4e0b2760-0356-42c4-b739-8d6aaa491b77";
static const char *UNKNOWN_ID = "4e0b2760-0356-42c4-b739-8d6aaa491bff";

#define FORM "application/x-www-form-urlencoded"
#define NOW 1700000000

static char dir[] = "/tmp/nrf-oauth2-test-XXXXXX";
static ogs_sbi_oauth2_key_t *nrf_key;       /* the public key of the NRF, as the NRF hands it out */

#define CONFIG_TEMPLATE \
    "logger:\n" \
    "  level: error\n" \
    "global:\n" \
    "  max:\n" \
    "    ue: 1024\n" \
    "nrf:\n" \
    "  sbi:\n" \
    "    server:\n" \
    "      - address: 127.0.0.10\n" \
    "        port: 7777\n" \
    "  oauth2:\n" \
    "    enabled: true\n" \
    "    private_key: %s/nrf.pem\n" \
    "    kid: nrf-key-1\n" \
    "    token_lifetime: 600\n" \
    "    require_requester_info: true\n" \
    "    token_per_instance: true\n" \
    "    require_resource_scopes: true\n"

static int nrf_setup(void)
{
    char path[96], cmd[160];
    char *config;
    FILE *fp;
    const char *argv[] = { "nrf-oauth2", "-c", path, NULL };
    EVP_PKEY *pkey;

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(cmd, sizeof(cmd), "%s/nrf.pem", dir);
    pkey = EVP_EC_gen("P-256");
    fp = fopen(cmd, "w");
    if (!pkey || !fp) return OGS_ERROR;
    PEM_write_PrivateKey(fp, pkey, NULL, NULL, 0, NULL, NULL);
    fclose(fp);
    EVP_PKEY_free(pkey);

    snprintf(path, sizeof(path), "%s/nrf.yaml", dir);
    config = ogs_msprintf(CONFIG_TEMPLATE, dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(config, fp);
    fclose(fp);
    ogs_free(config);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    if (ogs_app_parse_local_conf("nrf") != OGS_OK) return OGS_ERROR;
    ogs_sbi_context_init(OpenAPI_nf_type_NRF);
    nrf_context_init();
    if (ogs_sbi_context_parse_config("nrf", NULL, NULL) != OGS_OK) return OGS_ERROR;
    if (nrf_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

static void cleanup_files(void)
{
    char cmd[128];

    snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
    if (system(cmd) != 0) fprintf(stderr, "cannot remove %s\n", dir);
}

/* An NF instance as the NRF holds it after the NFRegister: id, type, status, PLMN, allowed NF types and services */
static ogs_sbi_nf_instance_t *add_nf(const char *id, OpenAPI_nf_type_e nf_type, uint16_t mcc, uint16_t mnc)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_add();

    ogs_assert(nf_instance);
    ogs_sbi_nf_instance_set_id(nf_instance, (char *)id);
    ogs_sbi_nf_instance_set_type(nf_instance, nf_type);
    ogs_sbi_nf_instance_set_status(nf_instance, OpenAPI_nf_status_REGISTERED);
    ogs_plmn_id_build(&nf_instance->plmn_id[0], mcc, mnc, 2);
    nf_instance->num_of_plmn_id = 1;
    return nf_instance;
}

static ogs_sbi_nf_service_t *add_service(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_service_name_e name, OpenAPI_nf_type_e allowed1, OpenAPI_nf_type_e allowed2)
{
    ogs_sbi_nf_service_t *service = ogs_sbi_nf_service_add(
            nf_instance, (char *)OpenAPI_service_name_ToString(name), name, OpenAPI_uri_scheme_http);

    ogs_assert(service);
    if (allowed1) ogs_sbi_nf_service_add_allowed_nf_type(service, allowed1);
    if (allowed2) ogs_sbi_nf_service_add_allowed_nf_type(service, allowed2);
    return service;
}

static void setup_nf_instances(void)
{
    ogs_sbi_nf_instance_t *nf;

    add_nf(AMF_ID, OpenAPI_nf_type_AMF, 1, 1);
    add_nf(SMF_ID, OpenAPI_nf_type_SMF, 1, 1);
    add_nf(NEF_ID, OpenAPI_nf_type_NEF, 1, 1);

    /* a UDM whose Nudm_UEContextManagement is for the AMF only; Nudm_SubscriberDataManagement is for the AMF and the SMF */
    nf = add_nf(UDM_ID, OpenAPI_nf_type_UDM, 1, 1);
    add_service(nf, OpenAPI_service_name_nudm_sdm, OpenAPI_nf_type_AMF, OpenAPI_nf_type_SMF);
    add_service(nf, OpenAPI_service_name_nudm_uecm, OpenAPI_nf_type_AMF, OpenAPI_nf_type_NULL);

    /* a PCF that, as an NF instance, allows the SMF only (the allowedNfTypes of its profile) */
    nf = add_nf(PCF_ID, OpenAPI_nf_type_PCF, 1, 1);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf, OpenAPI_nf_type_SMF);
    add_service(nf, OpenAPI_service_name_npcf_smpolicycontrol, OpenAPI_nf_type_NULL, OpenAPI_nf_type_NULL);

    /* an MB-SMF whose Nmbsmf_TMGI is for the NEF; Nmbsmf_MBSSession has no restriction; and an instance that allows only the AMF */
    nf = add_nf(MBSMF_ID, OpenAPI_nf_type_MB_SMF, 1, 1);
    add_service(nf, OpenAPI_service_name_nmbsmf_tmgi, OpenAPI_nf_type_NEF, OpenAPI_nf_type_NULL);
    add_service(nf, OpenAPI_service_name_nmbsmf_mbssession, OpenAPI_nf_type_NULL, OpenAPI_nf_type_NULL);

    /* an AMF with its MBS services and a PCF with its MBS services, no restriction */
    nf = add_nf(AMF_MBS_ID, OpenAPI_nf_type_AMF, 1, 1);
    add_service(nf, OpenAPI_service_name_namf_mbs_comm, OpenAPI_nf_type_NULL, OpenAPI_nf_type_NULL);
    add_service(nf, OpenAPI_service_name_namf_mbs_bc, OpenAPI_nf_type_NULL, OpenAPI_nf_type_NULL);
    nf = add_nf(PCF_MBS_ID, OpenAPI_nf_type_PCF, 1, 1);
    add_service(nf, OpenAPI_service_name_npcf_mbspolicycontrol, OpenAPI_nf_type_NULL, OpenAPI_nf_type_NULL);
    add_service(nf, OpenAPI_service_name_npcf_mbspolicyauth, OpenAPI_nf_type_NULL, OpenAPI_nf_type_NULL);

    /* a CHF whose profile allows two slices to access it (allowedNssais): SST 1 and SST 2 with SD 010203 */
    nf = add_nf(CHF_ID, OpenAPI_nf_type_CHF, 1, 1);
    add_service(nf, OpenAPI_service_name_nchf_convergedcharging, OpenAPI_nf_type_NULL, OpenAPI_nf_type_NULL);
    nf->allowed_nssai[0].sst = 1;
    nf->allowed_nssai[0].sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    nf->allowed_nssai[1].sst = 2;
    nf->allowed_nssai[1].sd.v = 0x010203;
    nf->num_of_allowed_nssai = 2;

    /* a BSF with one allowed slice, whose service is for the SMF only */
    nf = add_nf(BSF_ID, OpenAPI_nf_type_BSF, 1, 1);
    add_service(nf, OpenAPI_service_name_nbsf_management, OpenAPI_nf_type_SMF, OpenAPI_nf_type_NULL);
    nf->allowed_nssai[0].sst = 1;
    nf->allowed_nssai[0].sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    nf->num_of_allowed_nssai = 1;
}

static char *form(const char *nf_instance_id, const char *nf_type, const char *extra)
{
    return ogs_msprintf("grant_type=client_credentials&nfInstanceId=%s&nfType=%s%s%s",
            nf_instance_id, nf_type, extra ? "&" : "", extra ? extra : "");
}

static nrf_oauth2_reply_t token(const char *content_type, const char *body)
{
    nrf_oauth2_reply_t reply;

    nrf_oauth2_token(content_type, body, NOW, &reply);
    return reply;
}

/* The request is refused with an AccessTokenErr that carries the error (TS 29.510 clause 6.3.5.2.5) */
static void expect_error(const char *what, const char *body, int status, const char *error)
{
    nrf_oauth2_reply_t reply = token(FORM, body);
    char *err = NULL, *desc = NULL;

    checks++;
    if (reply.status != status || !reply.content ||
            ogs_sbi_oauth2_token_err_parse(reply.content, &err, &desc) != OGS_OK ||
            strcmp(err, error) != 0 || !reply.no_store) {
        failures++;
        fprintf(stderr, "FAIL %s: status %d error [%s] no_store %d, expected %d [%s]\n", what, reply.status, err ? err : "-",
                reply.no_store, status, error);
    }
    if (err) ogs_free(err);
    if (desc) ogs_free(desc);
    nrf_oauth2_reply_clear(&reply);
}

/* An access token that the NRF issued: verified with the key of the NRF, its claims parsed */
static bool verify_token(
        const nrf_oauth2_reply_t *reply, ogs_sbi_oauth2_claims_t *claims, char **scope_in_rsp, int *expires_in)
{
    char *access_token = NULL, *payload = NULL, *kid = NULL;
    bool ok = false;

    memset(claims, 0, sizeof(*claims));
    *scope_in_rsp = NULL;
    if (reply->status != 200 || !reply->content) return false;
    if (ogs_sbi_oauth2_token_rsp_parse(reply->content, &access_token, expires_in, scope_in_rsp) != OGS_OK) return false;
    if (ogs_sbi_oauth2_jws_verify(nrf_key, "nrf-key-1", access_token, &payload, &kid) == OGS_OK &&
            ogs_sbi_oauth2_claims_parse(payload, claims) == OGS_OK)
        ok = true;
    if (access_token) ogs_free(access_token);
    if (payload) ogs_free(payload);
    if (kid) ogs_free(kid);
    return ok;
}

/*
 * TS 29.510 V19.8.0 clause 5.4.2.2.1: “On success, "200 OK" shall be returned, the content of the POST response shall contain the requested access token and the token type set to value "Bearer".”
 * TS 29.510 V19.8.0 clause 5.4.2.2.1: “- should contain the expiration time for the token as indicated in IETF RFC 6749 [16] unless the expiration time of the token is made available by other means (e.g. deployment-specific documentation); and”
 * TS 33.501 V19.7.0 clause 13.4.1.1.2: “The claims in the token shall include the NF Instance Id of NRF (issuer), NF Instance Id of the NF Service Consumer (subject), NF type of the NF Service Producer (audience), expected service name(s) (scope), expiration time (expiration)”
 */
static void test_token_for_an_nf_type(void)
{
    char *body = form(AMF_ID, "AMF", "targetNfType=UDM&scope=nudm-sdm&requesterPlmn=%7B%22mcc%22%3A%22001%22%2C%22mnc%22%3A%2201%22%7D");
    nrf_oauth2_reply_t reply = token(FORM, body);
    ogs_sbi_oauth2_claims_t claims;
    char *scope = NULL;
    int expires_in = 0;

    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    CHECK_STR(ogs_sbi_self()->nf_instance->id, claims.iss);
    CHECK_STR(AMF_ID, claims.sub);
    CHECK(claims.is_aud && claims.aud_nf_type == OpenAPI_nf_type_UDM && claims.num_of_aud_id == 0);
    CHECK_STR("nudm-sdm", claims.scope);
    CHECK(claims.exp == NOW + 600);
    CHECK(claims.is_iat && claims.iat == NOW);
    CHECK_STR("001", claims.consumer_mcc);
    CHECK_STR("01", claims.consumer_mnc);
    CHECK(expires_in == 600);
    /* the scope is the one that was asked for: it is not repeated in the response */
    CHECK(scope == NULL);
    CHECK(ogs_sbi_oauth2_claims_missing(&claims) == NULL);
    ogs_sbi_oauth2_claims_clear(&claims);
    if (scope) ogs_free(scope);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);
}

/*
 * TS 33.501 V19.7.0 clause 13.4.1.1.2: “The claims in the token shall include the NF Instance Id of NRF (issuer), NF Instance Id of the NF Service Consumer (subject), NF Instance Id or several NF Instance Id(s) of the requested NF Service Producer (audience)”
 * TS 29.510 V19.8.0 clause 6.3.5.2.2: “targetNfInstanceId | NfInstanceId | C | 0..1 | This IE shall be included, if available and if it is an access token request for a specific NF Service Producer.”
 */
static void test_token_for_an_nf_instance(void)
{
    char *extra = ogs_msprintf("targetNfInstanceId=%s&scope=nmbsmf-tmgi", MBSMF_ID);
    char *body = form(NEF_ID, "NEF", extra);
    nrf_oauth2_reply_t reply = token(FORM, body);
    ogs_sbi_oauth2_claims_t claims;
    char *scope = NULL;
    int expires_in = 0;

    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    CHECK_STR(NEF_ID, claims.sub);
    CHECK(claims.is_aud && claims.num_of_aud_id == 1);
    CHECK(claims.num_of_aud_id == 1 && strcmp(claims.aud_id[0], MBSMF_ID) == 0);
    CHECK_STR("nmbsmf-tmgi", claims.scope);
    ogs_sbi_oauth2_claims_clear(&claims);
    if (scope) ogs_free(scope);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);
    ogs_free(extra);

    /* the token request of a consumer that the producer does not allow is not served (NEF is the only type allowed there) */
    extra = ogs_msprintf("targetNfInstanceId=%s&scope=nmbsmf-tmgi", MBSMF_ID);
    body = form(SMF_ID, "SMF", extra);
    expect_error("an SMF asks for the TMGI service of the MB-SMF", body, 400, "unauthorized_client");
    ogs_free(body);
    ogs_free(extra);

    /* the instance of the audience has to be one the NRF knows, and of the type the request names */
    extra = ogs_msprintf("targetNfInstanceId=%s&scope=nmbsmf-tmgi", UNKNOWN_ID);
    body = form(NEF_ID, "NEF", extra);
    expect_error("unknown target instance", body, 400, "invalid_request");
    ogs_free(body);
    ogs_free(extra);
    extra = ogs_msprintf("targetNfInstanceId=%s&targetNfType=UDM&scope=nmbsmf-tmgi", MBSMF_ID);
    body = form(NEF_ID, "NEF", extra);
    expect_error("target instance of another type", body, 400, "invalid_request");
    ogs_free(body);
    ogs_free(extra);
}

/*
 * TS 29.510 V19.8.0 clause 5.4.2.2.1: “- shall contain the NF service name(s) of the requested NF service producer(s), if it is different from the scope included in the access token request”
 * TS 33.501 V19.7.0 clause 13.4.1.1.2: “If the NF Service Consumer is not authorized, the NRF shall not issue an access token to the NF Service Consumer.”
 * TS 29.510 V19.8.0 clause 6.3.5.2.2: “NOTE 3: An access token request should be rejected if the requester NF is not allowed to access the target NF based on the authorization parameters in the NF profile of the target NF.”
 */
static void test_scope_and_authorization(void)
{
    char *body = form(AMF_ID, "AMF", "targetNfType=UDM&scope=nudm-sdm+nudm-uecm");
    nrf_oauth2_reply_t reply = token(FORM, body);
    ogs_sbi_oauth2_claims_t claims;
    char *scope = NULL;
    int expires_in = 0;

    /* both services are allowed for an AMF */
    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    CHECK_STR("nudm-sdm nudm-uecm", claims.scope);
    CHECK(scope == NULL);
    ogs_sbi_oauth2_claims_clear(&claims);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);

    /* the SMF is allowed for one of the two: the token carries that one, and the response says so */
    body = form(SMF_ID, "SMF", "targetNfType=UDM&scope=nudm-sdm+nudm-uecm");
    reply = token(FORM, body);
    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    CHECK_STR("nudm-sdm", claims.scope);
    CHECK_STR("nudm-sdm", scope);
    ogs_sbi_oauth2_claims_clear(&claims);
    if (scope) ogs_free(scope);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);

    /* the SMF is allowed for none of what it asks: no token */
    body = form(SMF_ID, "SMF", "targetNfType=UDM&scope=nudm-uecm");
    expect_error("not allowed", body, 400, "unauthorized_client");
    ogs_free(body);

    /* a service that no producer of the type offers, and a name that is no service name, are an invalid scope */
    body = form(AMF_ID, "AMF", "targetNfType=UDM&scope=nsmf-pdusession");
    expect_error("service no UDM offers", body, 400, "invalid_scope");
    ogs_free(body);
    body = form(AMF_ID, "AMF", "targetNfType=UDM&scope=not-a-service");
    expect_error("not a service name", body, 400, "invalid_scope");
    ogs_free(body);
    body = form(AMF_ID, "AMF", "targetNfType=UDM&scope=nudm-sdm+not-a-service");
    expect_error("one name that is no service name", body, 400, "invalid_scope");
    ogs_free(body);
    /* no producer of that type is registered at all */
    body = form(AMF_ID, "AMF", "targetNfType=NSSF&scope=nnssf-nsselection");
    expect_error("no NSSF", body, 400, "invalid_scope");
    ogs_free(body);

    /* the NF types that the NF profile of the producer allows: the SMF is one, the AMF is not */
    body = form(SMF_ID, "SMF", "targetNfType=PCF&scope=npcf-smpolicycontrol");
    reply = token(FORM, body);
    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    CHECK_STR("npcf-smpolicycontrol", claims.scope);
    ogs_sbi_oauth2_claims_clear(&claims);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);
    body = form(AMF_ID, "AMF", "targetNfType=PCF&scope=npcf-smpolicycontrol");
    expect_error("an AMF asks for the PCF of the SMF", body, 400, "unauthorized_client");
    ogs_free(body);
}

/*
 * TS 29.518 V19.8.0 clause 6.6.9: “If Oauth2 authorization is used, an NF Service Consumer, prior to consuming services offered by the Namf_ MBSCommunication API, shall obtain a "token" from the authorization server, by invoking the Access Token Request service, as described in TS 29.510 [29], clause 5.4.2.2.”
 * TS 29.518 V19.8.0 clause 6.6.9: “The Namf_ MBSCommunication API defines scopes for OAuth2 authorization as specified in TS 33.501 [27]; it defines a single scope consisting on the name of the service (i.e., "namf-mbs-comm"), and it does not define any additional scopes at resource or operation level.”
 * TS 29.518 V19.8.0 clause 6.5.9: “The Namf_MBSBroadcast API defines a single scope "namf-mbs-bc" for the entire service, and it does not define any additional scopes at resource or operation level.”
 * TS 29.532 V19.3.0 clause 6.1.9: “The Nmbsmf_TMGI API defines a single scope "nmbsmf-tmgi" for the entire service, and it does not define any additional scopes at resource or operation level.”
 * TS 29.537 V19.4.0 clause 6.1.9: “The Npcf_MBSPolicyControl API defines a single scope "npcf-mbspolicycontrol" for the entire service, and it does not define any additional scopes at resource or operation level.”
 * TS 29.537 V19.4.0 clause 6.2.9: “The Npcf_MBSPolicyAuthorization API defines a single scope "npcf-mbspolicyauth" for the entire service, and it does not define any additional scopes at resource or operation level.”
 * Each of the MBS APIs has the name of its service as the scope, and the NRF gives a token for it; a resource or operation level scope that the API does not define is no scope.
 */
static void test_a50fd917e5d9_df48b77f1517_fd8346b17165_1a499fe71a40_049a08b02d10_71daddbb2731_e2006368d612_3279209e4401_f15d31799b8d_mbs_api_single_scopes(void)
{
    static const struct {
        const char *service;
        OpenAPI_nf_type_e nf_type;
    } apis[] = {
        { "namf-mbs-comm", OpenAPI_nf_type_AMF },
        { "namf-mbs-bc", OpenAPI_nf_type_AMF },
        { "nmbsmf-tmgi", OpenAPI_nf_type_MB_SMF },
        { "npcf-mbspolicycontrol", OpenAPI_nf_type_PCF },
        { "npcf-mbspolicyauth", OpenAPI_nf_type_PCF },
    };
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(apis); i++) {
        char *extra = ogs_msprintf("targetNfType=%s&scope=%s", OpenAPI_nf_type_ToString(apis[i].nf_type), apis[i].service);
        char *body = form(NEF_ID, "NEF", extra);
        nrf_oauth2_reply_t reply = token(FORM, body);
        ogs_sbi_oauth2_claims_t claims;
        char *scope = NULL;
        int expires_in = 0;

        CHECK(verify_token(&reply, &claims, &scope, &expires_in));
        CHECK_STR(apis[i].service, claims.scope);
        CHECK(claims.is_aud && claims.aud_nf_type == apis[i].nf_type);
        CHECK(scope == NULL);
        ogs_sbi_oauth2_claims_clear(&claims);
        nrf_oauth2_reply_clear(&reply);
        ogs_free(body);
        ogs_free(extra);

        /* a scope under the service name that the API does not define */
        extra = ogs_msprintf("targetNfType=%s&scope=%s%%3Aresources", OpenAPI_nf_type_ToString(apis[i].nf_type), apis[i].service);
        body = form(NEF_ID, "NEF", extra);
        expect_error(apis[i].service, body, 400, "invalid_scope");
        ogs_free(body);
        ogs_free(extra);
    }
}

/*
 * TS 29.532 V19.3.0 clause 6.2.9: “The Nmbsmf_MBSSession API defines the following scopes for OAuth2 authorization.”
 * TS 29.532 V19.3.0 clause 6.2.9: “"nmbsmf-mbssession" | Access to the Nmbsmf_MBSSession API”
 * TS 29.532 V19.3.0 clause 6.2.9: “"nmbsmf-mbssession:mbs-sessions" | Access to service operations applying to MBS session resources, i.e. Create, Update, Delete, StatusSubscribe, StatusUnsubscribe”
 * TS 29.532 V19.3.0 clause 6.2.9: “"nmbsmf-mbssession:mbs-contexts" | Access to service operations applying to MBS session context resources, i.e. ContextUpdate, ContextStatusSubscribe, ContextStatusUnsubscribe”
 * TS 29.510 V19.8.0 clause 6.3.5.2.2: “The scopes shall consist of a list of NF service name(s) of the NF service producer(s) or resource/operation-level scopes defined by each service API, separated by whitespaces, as described in IETF RFC 6749 [16], clause 3.3.”
 * The three scopes of the API are asked for together and the token carries them; a scope of another API under the name of this one is not one.
 */
static void test_6cf9185376c6_8d0a4b14788b_265774f22de9_mbs_session_resource_scopes(void)
{
    char *body = form(NEF_ID, "NEF",
            "targetNfType=MB_SMF&scope=nmbsmf-mbssession+nmbsmf-mbssession%3Ambs-sessions+nmbsmf-mbssession%3Ambs-contexts");
    nrf_oauth2_reply_t reply = token(FORM, body);
    ogs_sbi_oauth2_claims_t claims;
    char *scope = NULL;
    int expires_in = 0;

    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    CHECK_STR("nmbsmf-mbssession nmbsmf-mbssession:mbs-sessions nmbsmf-mbssession:mbs-contexts", claims.scope);
    CHECK(scope == NULL);
    ogs_sbi_oauth2_claims_clear(&claims);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);

    /* one of them alone, with the colon not encoded */
    body = form(NEF_ID, "NEF", "targetNfType=MB_SMF&scope=nmbsmf-mbssession nmbsmf-mbssession:mbs-contexts");
    reply = token(FORM, body);
    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    CHECK_STR("nmbsmf-mbssession nmbsmf-mbssession:mbs-contexts", claims.scope);
    ogs_sbi_oauth2_claims_clear(&claims);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);

    /* a scope that this API does not define, and one of the other API of the MB-SMF */
    body = form(NEF_ID, "NEF", "targetNfType=MB_SMF&scope=nmbsmf-mbssession%3Ambs-sessions-x");
    expect_error("undefined suffix", body, 400, "invalid_scope");
    ogs_free(body);
    body = form(NEF_ID, "NEF", "targetNfType=MB_SMF&scope=nmbsmf-tmgi%3Ambs-sessions");
    expect_error("suffix of another API", body, 400, "invalid_scope");
    ogs_free(body);
    body = form(NEF_ID, "NEF", "targetNfType=MB_SMF&scope=%3Ambs-sessions");
    expect_error("no service name", body, 400, "invalid_scope");
    ogs_free(body);
}

/* An MB-SMF as an NF registers it: the NFProfile with the JSON text of the members of its NF service (after nfServiceStatus), or nothing */
static ogs_sbi_nf_instance_t *register_producer(const char *id, const char *service_members)
{
    ogs_sbi_nf_instance_t *nf_instance = add_nf(id, OpenAPI_nf_type_MB_SMF, 1, 1);
    char *text = ogs_msprintf("{\"nfInstanceId\":\"%s\",\"nfType\":\"MB_SMF\",\"nfStatus\":\"REGISTERED\",\"nfServices\":["
            "{\"serviceInstanceId\":\"s1\",\"serviceName\":\"nmbsmf-mbssession\",\"versions\":[{\"apiVersionInUri\":\"v1\","
            "\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\"%s}]}", id, service_members);
    cJSON *json = cJSON_Parse(text);
    OpenAPI_nf_profile_t *profile = json ? OpenAPI_nf_profile_parseFromJSON(json) : NULL;

    CHECK(profile != NULL);
    if (profile) {
        CHECK(ogs_nnrf_nfm_handle_nf_profile(nf_instance, profile) == true);
        OpenAPI_nf_profile_free(profile);
    }
    if (json)
        cJSON_Delete(json);
    ogs_free(text);
    return nf_instance;
}

/* the scopes of the token that the NRF gives to the consumer for the scopes asked for ("" when it refuses the request) */
static const char *granted_scopes(const char *consumer_id, const char *consumer_type, const char *producer_id)
{
    static char granted[256];
    char *extra = ogs_msprintf("targetNfInstanceId=%s&scope=nmbsmf-mbssession+nmbsmf-mbssession%%3Ambs-sessions+"
            "nmbsmf-mbssession%%3Ambs-contexts", producer_id);
    char *body = form(consumer_id, consumer_type, extra);
    nrf_oauth2_reply_t reply = token(FORM, body);
    ogs_sbi_oauth2_claims_t claims;
    char *scope = NULL;
    int expires_in = 0;

    granted[0] = '\0';
    if (verify_token(&reply, &claims, &scope, &expires_in)) {
        snprintf(granted, sizeof(granted), "%s", claims.scope ? claims.scope : "");
        ogs_sbi_oauth2_claims_clear(&claims);
    }
    if (scope)
        ogs_free(scope);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);
    ogs_free(extra);
    return granted;
}

/*
 * An NF service that registers the operations allowed per NF type and per NF instance has them as the scopes that the NRF grants:
 * a scope is granted when it is in the scopes of the NF type of the consumer or in those of its NF instance; with
 * allowedOperationsPerNfInstanceOverrides true the scopes of the NF instance of the consumer are the only ones when it is in the map; and
 * an NF type or an NF instance that is in none of the maps is not allowed to access the NF service.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.3: “If attribute "allowedOperationsPerNfInstanceOverrides" is absent, or set to false, the NRF shall only grant such scope in the access token, if the scope is present in either "allowedOperationsPerNfType", for the specific NF type of the NF Service Consumer, or in "allowedOperationsPerNfInstance", for the specific NF instance ID of the NF Service Consumer.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.3: “If attribute "allowedOperationsPerNfInstanceOverrides" is present and set to true, the NRF shall grant such scope in the access token, if the scope is included in the "allowedOperationsPerNfInstance" attribute for the NF Instance ID of the NF Service Consumer.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.3: “If attribute "allowedOperationsPerNfInstanceOverrides" is present and set to true, but the NF Instance ID of the NF Service Consumer is not included in attribute "allowedOperationsPerNfInstance", the NRF shall grant such scope if it is present in the "allowedOperationsPerNfType" for the specific NF type of the NF Service Consumer.”
 * TS 29.510 V19.8.0 clause 6.1.6.2.3: “When at least one of these IEs is present, these IEs shall indicate all the NF types or NF instances allowed to access the NF service instance, with all the corresponding scopes (i.e. the service-level scope and resource/operation specific scopes) allowed for each NF type or NF instance, i.e. any NF type or NF instance not listed in these IEs is disallowed to access the NF service instance.”
 */
static void test_88abee9def38_the_scopes_of_a_token_follow_the_operations_that_the_nf_service_allows_per_nf_type_and_instance(void)
{
    static const char *p1_id = "4e0b2760-0356-42c4-b739-8d6aaa491c01";
    static const char *p2_id = "4e0b2760-0356-42c4-b739-8d6aaa491c02";
    static const char *p3_id = "4e0b2760-0356-42c4-b739-8d6aaa491c03";
    char members[1024];

    /* the NF type NEF has the scopes of sessions, the AMF instance the scopes of contexts */
    snprintf(members, sizeof(members), ",\"allowedOperationsPerNfType\":{\"NEF\":[\"nmbsmf-mbssession\",\"nmbsmf-mbssession:mbs-sessions\"]},"
            "\"allowedOperationsPerNfInstance\":{\"%s\":[\"nmbsmf-mbssession\",\"nmbsmf-mbssession:mbs-contexts\"]}", AMF_ID);
    register_producer(p1_id, members);
    CHECK_STR("nmbsmf-mbssession nmbsmf-mbssession:mbs-sessions", granted_scopes(NEF_ID, "NEF", p1_id));
    CHECK_STR("nmbsmf-mbssession nmbsmf-mbssession:mbs-contexts", granted_scopes(AMF_ID, "AMF", p1_id));
    /* an NF type and an NF instance that the maps do not have: not allowed to access the service */
    CHECK_STR("", granted_scopes(AMF_MBS_ID, "AMF", p1_id));
    CHECK_STR("", granted_scopes(SMF_ID, "SMF", p1_id));

    /* the scopes of the NF type AMF are all three; the AMF instance has its own; the override is true */
    snprintf(members, sizeof(members), ",\"allowedOperationsPerNfType\":{\"AMF\":[\"nmbsmf-mbssession\",\"nmbsmf-mbssession:mbs-sessions\","
            "\"nmbsmf-mbssession:mbs-contexts\"]},\"allowedOperationsPerNfInstance\":{\"%s\":[\"nmbsmf-mbssession\"]},"
            "\"allowedOperationsPerNfInstanceOverrides\":true", AMF_ID);
    register_producer(p2_id, members);
    CHECK_STR("nmbsmf-mbssession", granted_scopes(AMF_ID, "AMF", p2_id));
    CHECK_STR("nmbsmf-mbssession nmbsmf-mbssession:mbs-sessions nmbsmf-mbssession:mbs-contexts", granted_scopes(AMF_MBS_ID, "AMF", p2_id));
    CHECK_STR("", granted_scopes(NEF_ID, "NEF", p2_id));

    /* without the override the scopes of the NF type and those of the NF instance are all allowed */
    snprintf(members, sizeof(members), ",\"allowedOperationsPerNfType\":{\"AMF\":[\"nmbsmf-mbssession\",\"nmbsmf-mbssession:mbs-sessions\"]},"
            "\"allowedOperationsPerNfInstance\":{\"%s\":[\"nmbsmf-mbssession:mbs-contexts\"]},"
            "\"allowedOperationsPerNfInstanceOverrides\":false", AMF_ID);
    register_producer(p3_id, members);
    CHECK_STR("nmbsmf-mbssession nmbsmf-mbssession:mbs-sessions nmbsmf-mbssession:mbs-contexts", granted_scopes(AMF_ID, "AMF", p3_id));
    CHECK_STR("nmbsmf-mbssession nmbsmf-mbssession:mbs-sessions", granted_scopes(AMF_MBS_ID, "AMF", p3_id));
}

/* A request that the NRF refuses with a ProblemDetails (not an AccessTokenErr): the status, the cause and the first invalid parameter */
static void expect_problem(const char *what, const char *body, int status, const char *cause, const char *param)
{
    nrf_oauth2_reply_t reply = token(FORM, body);
    cJSON *item = reply.content ? cJSON_Parse(reply.content) : NULL;
    cJSON *v, *params, *first;

    CHECK(reply.status == status);
    CHECK(item != NULL);
    CHECK(reply.content_type && !strcmp(reply.content_type, OGS_SBI_CONTENT_PROBLEM_TYPE));
    if (item) {
        v = cJSON_GetObjectItemCaseSensitive(item, "cause");
        CHECK(cJSON_IsString(v) && !strcmp(v->valuestring, cause));
        v = cJSON_GetObjectItemCaseSensitive(item, "status");
        CHECK(cJSON_IsNumber(v) && v->valueint == status);
        params = cJSON_GetObjectItemCaseSensitive(item, "invalidParams");
        first = cJSON_IsArray(params) ? cJSON_GetArrayItem(params, 0) : NULL;
        v = first ? cJSON_GetObjectItemCaseSensitive(first, "param") : NULL;
        checks++;
        if (!cJSON_IsString(v) || strcmp(v->valuestring, param) != 0) {
            failures++;
            fprintf(stderr, "FAIL %s: invalidParams param [%s], expected [%s]\n", what,
                    cJSON_IsString(v) ? v->valuestring : "(none)", param);
        }
        cJSON_Delete(item);
    }
    nrf_oauth2_reply_clear(&reply);
}

/*
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “S-NSSAI of the allowed slices to access the NF instance. If not provided, any slice is allowed to access the NF.”
 * TS 29.510 V19.8.0 clause 6.3.5.2.2: “This may be used by the NRF to validate that the requester NF service consumer is allowed to access the target NF Service Producer.”
 * TS 29.510 V19.8.0 clause 6.3.5.2.2: “NOTE 3: An access token request should be rejected if the requester NF is not allowed to access the target NF based on the authorization parameters in the NF profile of the target NF.”
 * A producer whose profile has allowedNssais gives a token to a consumer that names, in requesterSnssaiList, at least one of those slices.
 */
static void test_requester_slices(void)
{
    ogs_sbi_oauth2_claims_t claims;
    nrf_oauth2_reply_t reply;
    char *body, *scope = NULL;
    int expires_in = 0;

    /* one slice of the list is an allowed slice (with and without SD) */
    body = form(NEF_ID, "NEF", "targetNfType=CHF&scope=nchf-convergedcharging&requesterSnssaiList=%5B%7B%22sst%22%3A1%7D%5D");
    reply = token(FORM, body);
    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    CHECK_STR("nchf-convergedcharging", claims.scope);
    ogs_sbi_oauth2_claims_clear(&claims);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);
    body = form(NEF_ID, "NEF",
            "targetNfType=CHF&scope=nchf-convergedcharging&requesterSnssaiList="
            "%5B%7B%22sst%22%3A3%7D%2C%7B%22sst%22%3A2%2C%22sd%22%3A%22010203%22%7D%5D");
    reply = token(FORM, body);
    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    ogs_sbi_oauth2_claims_clear(&claims);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);

    /* none is: not allowed; SST 2 without the SD is not the slice SST 2 with SD 010203 */
    body = form(NEF_ID, "NEF", "targetNfType=CHF&scope=nchf-convergedcharging&requesterSnssaiList=%5B%7B%22sst%22%3A3%7D%5D");
    expect_error("slice not allowed", body, 400, "unauthorized_client");
    ogs_free(body);
    body = form(NEF_ID, "NEF", "targetNfType=CHF&scope=nchf-convergedcharging&requesterSnssaiList=%5B%7B%22sst%22%3A2%7D%5D");
    expect_error("SD differs", body, 400, "unauthorized_client");
    ogs_free(body);

    /* a producer without allowedNssais allows any slice */
    body = form(AMF_ID, "AMF", "targetNfType=UDM&scope=nudm-sdm&requesterSnssaiList=%5B%7B%22sst%22%3A3%7D%5D");
    reply = token(FORM, body);
    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    ogs_sbi_oauth2_claims_clear(&claims);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);
}

/*
 * TS 29.510 V19.8.0 clause 5.4.2.2.1: “- If based on operator policy the required information used to authorize the access token request, e.g. requesterSnssaiList, is not included, the NRF may return "403 Forbidden" status code with the ProblemDetails IE indicating that the missing information shall be provided.”
 * TS 29.510 V19.8.0 clause 6.3.4.2.2: “ProblemDetails | O | 0..1 | 403 Forbidden | This response shall be returned if the requester NF is not allowed to request token for the NF being requested, and the "cause" attribute shall be set to: - "MISSING_PARAMETER" to indicate the missing requester's information. The missing parameter shall be indicated in "invalidParams" attribute of ProblemDetails.”
 * TS 29.510 V19.8.0 clause 6.3.5.2.2: “NOTE 3: An access token request should be rejected if the requester NF is not allowed to access the target NF based on the authorization parameters in the NF profile of the target NF. The authorization parameters in NF Profile are those used by NRF to determine whether a given NF Instance / NF Service Instance can be discovered by an NF Service Consumer in order to consume its offered services (e.g. "allowedNfTypes", "allowedNfDomains", etc.). Based on operator's policies, an access token request not including the requester's information necessary to validate the authorization parameters in the target NF Profile may be rejected.”
 * With the policy require_requester_info of the oauth2 section set, a request without requesterSnssaiList for a producer whose profile has allowedNssais is refused with 403 MISSING_PARAMETER naming that parameter. Without it the request is authorized as before.
 */
static void test_missing_requester_information(void)
{
    ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();
    ogs_sbi_oauth2_claims_t claims;
    nrf_oauth2_reply_t reply;
    char *body, *scope = NULL;
    int expires_in = 0;

    /* no policy: no requesterSnssaiList is no objection */
    body = form(NEF_ID, "NEF", "targetNfType=CHF&scope=nchf-convergedcharging");
    reply = token(FORM, body);
    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    ogs_sbi_oauth2_claims_clear(&claims);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);

    config->require_requester_info = true;
    expect_problem("no requesterSnssaiList", body = form(NEF_ID, "NEF", "targetNfType=CHF&scope=nchf-convergedcharging"),
            403, "MISSING_PARAMETER", "requesterSnssaiList");
    ogs_free(body);
    /* a specific producer instance too */
    body = form(NEF_ID, "NEF", "targetNfInstanceId=4e0b2760-0356-42c4-b739-8d6aaa491b76&scope=nchf-convergedcharging");
    expect_problem("instance", body, 403, "MISSING_PARAMETER", "requesterSnssaiList");
    ogs_free(body);

    /* the list is there: the decision is the one on the slices; a producer with no allowedNssais needs nothing */
    body = form(NEF_ID, "NEF", "targetNfType=CHF&scope=nchf-convergedcharging&requesterSnssaiList=%5B%7B%22sst%22%3A1%7D%5D");
    reply = token(FORM, body);
    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    ogs_sbi_oauth2_claims_clear(&claims);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);
    body = form(NEF_ID, "NEF", "targetNfType=CHF&scope=nchf-convergedcharging&requesterSnssaiList=%5B%7B%22sst%22%3A3%7D%5D");
    expect_error("slice not allowed", body, 400, "unauthorized_client");
    ogs_free(body);
    body = form(AMF_ID, "AMF", "targetNfType=UDM&scope=nudm-sdm");
    reply = token(FORM, body);
    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    ogs_sbi_oauth2_claims_clear(&claims);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);

    /* a consumer that the profile does not allow by NF type is not allowed whatever it adds: the answer is unauthorized_client */
    body = form(NEF_ID, "NEF", "targetNfType=BSF&scope=nbsf-management");
    expect_error("not allowed by type", body, 400, "unauthorized_client");
    ogs_free(body);
    config->require_requester_info = false;
}

/*
 * TS 29.510 V19.8.0 clause 5.4.2.2.1: “The NRF may verify that the input attributes (e.g. NF type) in the access token request match with the corresponding ones in the public key certificate of the NF service consumer. If the verification is successful, other authorization check shall be performed, otherwise, the request shall be rejected immediately with "400 Bad Request" status code, and "error" attribute set to "invalid_client".”
 * TS 33.501 V19.7.0 clause 13.4.1.1.2: “The NRF shall verify that the input parameters NF Instance ID and NF type as well as PLMN ID(s), if available, in the access token request match with the corresponding ones in the public key certificate of the NF Service Consumer or those in the NF profile of the NF Service Consumer.”
 */
static void test_consumer_identity(void)
{
    char *body = form(UNKNOWN_ID, "AMF", "targetNfType=UDM&scope=nudm-sdm");

    expect_error("unknown consumer", body, 400, "invalid_client");
    ogs_free(body);
    body = form(AMF_ID, "SMF", "targetNfType=UDM&scope=nudm-sdm");
    expect_error("NF type that is not the registered one", body, 400, "invalid_client");
    ogs_free(body);
    body = form(AMF_ID, "AMF", "targetNfType=UDM&scope=nudm-sdm&requesterPlmn=%7B%22mcc%22%3A%22999%22%2C%22mnc%22%3A%2201%22%7D");
    expect_error("PLMN that is not the registered one", body, 400, "invalid_client");
    ogs_free(body);
}

/*
 * TS 29.510 V19.8.0 clause 6.3.5.2.2: “grant_type | string | M | 1 | This IE shall contain the grant type as "client_credentials". Enum: "client_credentials"”
 * TS 29.510 V19.8.0 clause 6.3.5.2.2: “nfInstanceId | NfInstanceId | M | 1 | This IE shall contain the NF instance id of the NF service consumer.”
 * TS 29.510 V19.8.0 clause 6.3.5.2.2: “NOTE 2: Though scope attribute is optional as per IETF RFC 6749 [16], it is mandatory for 3GPP as per TS 33.501 [15].”
 * TS 29.510 V19.8.0 clause 6.3.4.2.2: “See IETF RFC 6749 [16] clause 5.2. The specific error shall be indicated in the "error" attribute of the AccessTokenErr data type, containing any of the values: - invalid_request - invalid_client - invalid_grant - unauthorized_client - unsupported_grant_type - invalid_scope”
 */
static void test_malformed_requests(void)
{
    nrf_oauth2_reply_t reply;

    expect_error("no grant_type", "nfInstanceId=4e0b2760-0356-42c4-b739-8d6aaa491b63&nfType=AMF&targetNfType=UDM&scope=nudm-sdm",
            400, "invalid_request");
    expect_error("another grant type",
            "grant_type=password&nfInstanceId=4e0b2760-0356-42c4-b739-8d6aaa491b63&nfType=AMF&targetNfType=UDM&scope=nudm-sdm",
            400, "unsupported_grant_type");
    expect_error("no nfInstanceId", "grant_type=client_credentials&nfType=AMF&targetNfType=UDM&scope=nudm-sdm", 400, "invalid_request");
    expect_error("no scope",
            "grant_type=client_credentials&nfInstanceId=4e0b2760-0356-42c4-b739-8d6aaa491b63&nfType=AMF&targetNfType=UDM",
            400, "invalid_request");
    expect_error("neither a target NF type nor a target instance",
            "grant_type=client_credentials&nfInstanceId=4e0b2760-0356-42c4-b739-8d6aaa491b63&nfType=AMF&scope=nudm-sdm",
            400, "invalid_request");
    expect_error("an empty body", "", 400, "invalid_request");

    /* a body that is not of the content type it says */
    reply = token("application/json", "grant_type=client_credentials");
    CHECK(reply.status == 400 && reply.content && strstr(reply.content, "invalid_request") != NULL);
    nrf_oauth2_reply_clear(&reply);
    reply = token("text/plain", "grant_type=client_credentials");
    CHECK(reply.status == 400 && reply.content && strstr(reply.content, "invalid_request") != NULL);
    nrf_oauth2_reply_clear(&reply);
}

/*
 * TS 29.510 V19.8.0 clause 6.3.3.2.2: “The JSON format (IETF RFC 8259 [22]). The use of the JSON format shall be signalled by the content type "application/json". See also clause 5.4 of TS 29.500 [4].”
 * TS 29.510 V19.8.0 clause 5.4.2.2.1: “When certain parameters in the Access Token Request are not supported by the NRF, the NRF shall ignore the unsupported parameters and continue processing the request with the rest of the parameters.”
 */
static void test_content_types_and_unsupported_parameters(void)
{
    const char *json =
        "{\"grant_type\":\"client_credentials\",\"nfInstanceId\":\"4e0b2760-0356-42c4-b739-8d6aaa491b63\","
        "\"nfType\":\"AMF\",\"targetNfType\":\"UDM\",\"scope\":\"nudm-sdm\"}";
    nrf_oauth2_reply_t reply = token("application/json; charset=utf-8", json);
    ogs_sbi_oauth2_claims_t claims;
    char *scope = NULL, *body;
    int expires_in = 0;

    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    CHECK_STR("nudm-sdm", claims.scope);
    ogs_sbi_oauth2_claims_clear(&claims);
    nrf_oauth2_reply_clear(&reply);

    /* members that the NRF does not know are left out of the processing, the NSI list and a made up one here */
    body = form(AMF_ID, "AMF", "targetNfType=UDM&scope=nudm-sdm&targetNsiList=Slice+A&somethingNew=1&vendorId=ffff");
    reply = token(FORM, body);
    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    CHECK_STR("nudm-sdm", claims.scope);
    ogs_sbi_oauth2_claims_clear(&claims);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);

    /* the content type of a form body may be left out */
    body = form(AMF_ID, "AMF", "targetNfType=UDM&scope=nudm-sdm");
    reply = token(NULL, body);
    CHECK(verify_token(&reply, &claims, &scope, &expires_in));
    ogs_sbi_oauth2_claims_clear(&claims);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);
}

/*
 * TS 29.510 V19.8.0 clause 6.3.4.2.2: “Cache-Control | string | M | 1 | Enum: "no-store"”
 * TS 29.510 V19.8.0 clause 6.3.4.2.2: “Pragma | string | M | 1 | Enum: "no-cache"”
 */
static void test_response_headers(void)
{
    char *body = form(AMF_ID, "AMF", "targetNfType=UDM&scope=nudm-sdm");
    nrf_oauth2_reply_t reply = token(FORM, body);
    ogs_sbi_response_t *response;

    /* the 200 answer */
    CHECK(reply.status == 200 && reply.no_store);
    response = nrf_oauth2_build_response(&reply);
    CHECK(response != NULL);
    if (response) {
        CHECK(response->status == 200);
        CHECK_STR("no-store", ogs_sbi_oauth2_header_get(response->http.headers, "Cache-Control"));
        CHECK_STR("no-cache", ogs_sbi_oauth2_header_get(response->http.headers, "Pragma"));
        CHECK_STR("application/json", ogs_sbi_oauth2_header_get(response->http.headers, "Content-Type"));
        CHECK(response->http.content != NULL && response->http.content_length == strlen(response->http.content));
        ogs_sbi_response_free(response);
    }
    nrf_oauth2_reply_clear(&reply);
    ogs_free(body);

    /* the 400 answer */
    reply = token(FORM, "grant_type=password");
    response = nrf_oauth2_build_response(&reply);
    CHECK(response != NULL);
    if (response) {
        CHECK(response->status == 400);
        CHECK_STR("no-store", ogs_sbi_oauth2_header_get(response->http.headers, "Cache-Control"));
        CHECK_STR("no-cache", ogs_sbi_oauth2_header_get(response->http.headers, "Pragma"));
        ogs_sbi_response_free(response);
    }
    nrf_oauth2_reply_clear(&reply);
}

/*
 * TS 29.510 V19.8.0 clause 6.3.5.2.7: “issuer | NfInstanceId | M | 1 | Indicates the NF instance ID of the issuer of the access token being verified.”
 * TS 29.510 V19.8.0 clause 6.3.5.2.8: “rawPubKey | Bytes | C | 0..1 | When present, this IE shall contain the base64 encoded Raw Public Key used to validate the signature of the access token.”
 * TS 29.510 V19.8.0 clause 6.3.4.3.2: “RetrieveKeyRsp | M | 1 | 200 OK | This IE shall contain the key used to validate the OAuth 2.0 access token.”
 */
static void test_retrieve_key(void)
{
    char *req = ogs_sbi_oauth2_retrieve_key_req_build(ogs_sbi_self()->nf_instance->id, "nrf-key-1");
    nrf_oauth2_reply_t reply;
    char *raw = NULL, *body = form(AMF_ID, "AMF", "targetNfType=UDM&scope=nudm-sdm");
    nrf_oauth2_reply_t issued = token(FORM, body);
    ogs_sbi_oauth2_key_t *key;
    char *access_token = NULL, *payload = NULL;
    int expires_in = 0;

    nrf_oauth2_retrieve_key(req, &reply);
    CHECK(reply.status == 200);
    CHECK(reply.content && ogs_sbi_oauth2_retrieve_key_rsp_parse(reply.content, &raw) == OGS_OK);
    /* the key that the NRF hands out validates what the NRF signed (this is the key the producers use) */
    key = raw ? ogs_sbi_oauth2_key_from_raw_public_key(raw) : NULL;
    CHECK(key != NULL);
    CHECK(issued.status == 200 && issued.content &&
            ogs_sbi_oauth2_token_rsp_parse(issued.content, &access_token, &expires_in, NULL) == OGS_OK);
    CHECK(key && access_token && ogs_sbi_oauth2_jws_verify(key, "nrf-key-1", access_token, &payload, NULL) == OGS_OK);
    if (payload) ogs_free(payload);
    if (access_token) ogs_free(access_token);
    ogs_sbi_oauth2_key_free(key);
    if (raw) ogs_free(raw);
    nrf_oauth2_reply_clear(&reply);
    nrf_oauth2_reply_clear(&issued);
    ogs_free(body);
    ogs_free(req);
}

/*
 * TS 29.510 V19.8.0 clause 6.3.4.3.2: “ProblemDetails | O | 0..1 | 404 Not Found | The cause should be set to one of the following: - UNKNOWN_ISSUER”
 * TS 29.510 V19.8.0 clause 6.3.4.3.2: “ProblemDetails | O | 0..1 | 400 Bad Request | The cause should be set to one of the following: - KEY_IDENTIFICATION_FAIL This error may also be returned by an SCP or SEPP for errors they originate.”
 * TS 29.510 V19.8.0 clause 6.3.5.2.7: “headerParameters | map(string) | M | 1..N | Indicates header parameters identifying the key used to validate the signature of the access token.”
 */
static void test_retrieve_key_errors(void)
{
    nrf_oauth2_reply_t reply;
    char *req;

    /* an issuer that is not this NRF */
    req = ogs_sbi_oauth2_retrieve_key_req_build(UNKNOWN_ID, "nrf-key-1");
    nrf_oauth2_retrieve_key(req, &reply);
    CHECK(reply.status == 404);
    CHECK(reply.content && strstr(reply.content, "\"cause\":\"UNKNOWN_ISSUER\"") != NULL);
    CHECK_STR("application/problem+json", reply.content_type);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(req);

    /* a key that this NRF does not have */
    req = ogs_sbi_oauth2_retrieve_key_req_build(ogs_sbi_self()->nf_instance->id, "another-key");
    nrf_oauth2_retrieve_key(req, &reply);
    CHECK(reply.status == 400);
    CHECK(reply.content && strstr(reply.content, "\"cause\":\"KEY_IDENTIFICATION_FAIL\"") != NULL);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(req);

    /* no header parameter to find a key with */
    req = ogs_msprintf("{\"issuer\":\"%s\",\"headerParameters\":{}}", ogs_sbi_self()->nf_instance->id);
    nrf_oauth2_retrieve_key(req, &reply);
    CHECK(reply.status == 400);
    CHECK(reply.content && strstr(reply.content, "\"cause\":\"INVALID_MSG_FORMAT\"") != NULL);
    nrf_oauth2_reply_clear(&reply);
    ogs_free(req);
    nrf_oauth2_retrieve_key("not json", &reply);
    CHECK(reply.status == 400);
    nrf_oauth2_reply_clear(&reply);
}

/*
 * TS 29.510 V19.8.0 clause 5.4.2.2.1: “The NF Service Consumer shall send a POST request to the "Token Endpoint", as described in IETF RFC 6749 [16], clause 3.2.”
 * The NRF serves the endpoints only when it is configured to (the default is not to): a request for them is otherwise left to the
 * state machine, which answers as it always did.
 */
static void test_dispatch(void)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_strdup("/oauth2/token");
    CHECK_STR(OGS_SBI_OAUTH2_RESOURCE_TOKEN, nrf_oauth2_resource(request));
    ogs_sbi_oauth2_config()->enabled = false;
    CHECK(nrf_oauth2_resource(request) == NULL);
    ogs_sbi_oauth2_config()->enabled = true;
    ogs_free(request->h.uri);
    request->h.uri = ogs_strdup("/nnrf-disc/v1/nf-instances");
    CHECK(nrf_oauth2_resource(request) == NULL);
    ogs_sbi_request_free(request);
}

/*
 * TS 33.501 V19.7.0 clause 13.4.1.1.2: “NF Instance Id or several NF Instance Id(s) of the requested NF Service Producer (audience)”
 * The audience of a token for a service of a collocated NF instance (the MB-SMF of an SMF process) names that NF instance: the
 * producer of such a service takes its own identity from the instance that offers the service.
 */
static void test_own_identity(void)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    ogs_collocated_nf_instance_t *collocated;
    const char *id = NULL;
    OpenAPI_nf_type_e nf_type = OpenAPI_nf_type_NULL;

    /* the NF instance of the process offers its own services */
    ogs_sbi_oauth2_own_identity("nnrf-nfm", &id, &nf_type);
    CHECK_STR(self->id, id);
    CHECK(nf_type == OpenAPI_nf_type_NRF);
    /* a service of another NF type that no collocated NF instance offers: the process (the check then refuses a wrong audience) */
    ogs_sbi_oauth2_own_identity("nmbsmf-tmgi", &id, &nf_type);
    CHECK_STR(self->id, id);
    CHECK(nf_type == OpenAPI_nf_type_NRF);

    ogs_sbi_nf_instance_add_collocated_nf_type(self, OpenAPI_collocated_nf_type_MB_SMF);
    collocated = ogs_list_first(&self->collocated_nf_list);
    ogs_sbi_oauth2_own_identity("nmbsmf-tmgi", &id, &nf_type);
    CHECK(collocated && id && strcmp(id, collocated->nf_instance_id) == 0 && strcmp(id, self->id) != 0);
    CHECK(nf_type == OpenAPI_nf_type_MB_SMF);
    ogs_sbi_oauth2_own_identity("nmbsmf-mbssession", &id, &nf_type);
    CHECK(collocated && id && strcmp(id, collocated->nf_instance_id) == 0);
    ogs_sbi_oauth2_own_identity("nnrf-nfm", &id, &nf_type);
    CHECK_STR(self->id, id);
    CHECK(nf_type == OpenAPI_nf_type_NRF);
    /* what is no service name leaves the identity of the process */
    ogs_sbi_oauth2_own_identity("something-else", &id, &nf_type);
    CHECK_STR(self->id, id);

    ogs_list_remove(&self->collocated_nf_list, collocated);
    ogs_collocated_nf_instance_free(collocated);
}

/* The configuration of the authorization server (the "oauth2" section of the "nrf" mapping) */
static void test_configuration(void)
{
    ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();

    CHECK(config->enabled);
    CHECK_STR("nrf-key-1", config->kid);
    CHECK(config->token_lifetime == 600);
    CHECK(!config->require_token && !config->use_token);
    CHECK(ogs_sbi_oauth2_signing_key() != NULL);
    /* the policy is read from the section; the tests that follow start with it off */
    CHECK(config->require_requester_info);
    config->require_requester_info = false;
    CHECK(config->token_per_instance);
    config->token_per_instance = false;
    CHECK(config->require_resource_scopes);
    config->require_resource_scopes = false;
}

int main(void)
{
    ogs_sbi_nf_instance_t *self, *nf, *next;

    /* ogs_app_initialize() initialises the core library itself */
    if (nrf_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NRF context\n");
        return 2;
    }
    self = ogs_sbi_self()->nf_instance;
    {
        char *raw = NULL, *req = ogs_sbi_oauth2_retrieve_key_req_build(self->id, "nrf-key-1");
        nrf_oauth2_reply_t reply;

        nrf_oauth2_retrieve_key(req, &reply);
        if (reply.status != 200 || !reply.content || ogs_sbi_oauth2_retrieve_key_rsp_parse(reply.content, &raw) != OGS_OK) {
            fprintf(stderr, "FAIL: no key from the NRF\n");
            return 2;
        }
        nrf_key = ogs_sbi_oauth2_key_from_raw_public_key(raw);
        ogs_free(raw);
        ogs_free(req);
        nrf_oauth2_reply_clear(&reply);
        if (!nrf_key) return 2;
    }
    setup_nf_instances();

    test_configuration();
    test_token_for_an_nf_type();
    test_token_for_an_nf_instance();
    test_scope_and_authorization();
    test_a50fd917e5d9_df48b77f1517_fd8346b17165_1a499fe71a40_049a08b02d10_71daddbb2731_e2006368d612_3279209e4401_f15d31799b8d_mbs_api_single_scopes();
    test_6cf9185376c6_8d0a4b14788b_265774f22de9_mbs_session_resource_scopes();
    test_88abee9def38_the_scopes_of_a_token_follow_the_operations_that_the_nf_service_allows_per_nf_type_and_instance();
    test_requester_slices();
    test_missing_requester_information();
    test_consumer_identity();
    test_malformed_requests();
    test_content_types_and_unsupported_parameters();
    test_response_headers();
    test_retrieve_key();
    test_retrieve_key_errors();
    test_dispatch();
    test_own_identity();

    ogs_sbi_oauth2_key_free(nrf_key);
    ogs_list_for_each_safe(&ogs_sbi_self()->nf_instance_list, next, nf) {
        if (nf == self) continue;
        ogs_sbi_nf_service_remove_all(nf);
        ogs_sbi_nf_instance_remove(nf);
    }
    cleanup_files();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
