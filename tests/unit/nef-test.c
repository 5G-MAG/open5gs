/*
 * Unit test of the NEF: the NF profile it registers at the NRF, the resources it manages for an AF, the AF check, and the
 * helpers that relay the bodies of the northbound APIs of TS 29.522 V19.7.0 (clauses 5.26 and 5.27) to the MBSF.
 * Self-contained (its own main): it runs on its own with `meson test nef`.
 *
 * The case ids are those of the board (ProjectTrackers board 84, function NEF, task #523 and #847).
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "sbi-path.h"
#include "relay.h"
#include "nnef-relay-api.h"
#include "nnef-tmgi.h"
#include "nnef-session.h"
#include "nnef-groupmsg.h"
#include "nnef-area.h"
#include "nnef-oauth2.h"
#include "nnef-request.h"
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

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n"
    "nef:\n"
    "  request:\n"
    "    max_requests_per_second: 3\n"
    "  external_areas:\n"
    "    - name: Geneva\n"
    "      civic:\n"
    "        country: CH\n"
    "        A1: GE\n"
    "      box:\n"
    "        min_lat: 46.10\n"
    "        max_lat: 46.40\n"
    "        min_lon: 5.95\n"
    "        max_lon: 6.30\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 999\n"
    "            mnc: 70\n"
    "          tac: 1\n"
    "      ncgi:\n"
    "        - plmn_id:\n"
    "            mcc: 999\n"
    "            mnc: 70\n"
    "          tac: 1\n"
    "          nr_cell_id: 00000001A\n"
    "    - name: Vaud\n"
    "      civic:\n"
    "        country: CH\n"
    "        A1: VD\n"
    "      box:\n"
    "        min_lat: 46.30\n"
    "        max_lat: 46.90\n"
    "        min_lon: 6.10\n"
    "        max_lon: 7.20\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 999\n"
    "            mnc: 70\n"
    "          tac: 2\n"
    "    - name: Liechtenstein\n"
    "      civic:\n"
    "        country: LI\n"
    "      box:\n"
    "        min_lat: 47.00\n"
    "        max_lat: 47.30\n"
    "        min_lon: 9.45\n"
    "        max_lon: 9.65\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 999\n"
    "            mnc: 70\n"
    "          tac: 3\n"
    "      intended_service_area:\n"
    "        - AAEC\n"
    "        - AwQF\n"
    "  group_msg_delivery:\n"
    "    service_id_prefix: \"urn:example:group:\"\n"
    "    service_class: urn:example:class\n"
    "    service_name: Group messages\n"
    "    service_language: en\n"
    "    service_announcement_modes:\n"
    "      - PASSED_BACK\n"
    "    max_content_bit_rate: 1 Mbps\n"
    "    object_server:\n"
    "      address: 127.77.0.17\n"
    "      port: 7778\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.16\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.10:7777\n";

static int nef_setup(void)
{
    char dir[] = "/tmp/nef-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "nef", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/nef.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("nef") != OGS_OK) return OGS_ERROR;
    ogs_sbi_context_init(OpenAPI_nf_type_NEF);
    nef_context_init();
    if (ogs_sbi_context_parse_config("nef", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (nef_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

static int count_allowed(const OpenAPI_nf_profile_t *profile, const char *type)
{
    OpenAPI_lnode_t *node;
    int n = 0;

    if (!profile->allowed_nf_types)
        return 0;
    OpenAPI_list_for_each(profile->allowed_nf_types, node) {
        if (node->data && !strcmp(OpenAPI_nf_type_ToString((OpenAPI_nf_type_e)(intptr_t)node->data), type))
            n++;
    }
    return n;
}

/*
 * The NEF registers at the NRF as an NF of its own type. An AF reaches the APIs of the NEF at the API URI of TS 29.522 V19.7.0
 * (clauses 5.26.1 and 5.27.1), so they are not NF services of the profile.
 */
static void test_nf_profile(void)
{
    OpenAPI_nf_profile_t *profile;

    nef_sbi_build_nf_instance();
    profile = ogs_nnrf_nfm_build_nf_profile(ogs_sbi_self()->nf_instance, OpenAPI_service_name_NULL, NULL, false);
    CHECK(profile != NULL);
    if (profile) {
        CHECK(profile->nf_type == OpenAPI_nf_type_NEF);
        CHECK(count_allowed(profile, "SCP") == 1);
        CHECK(count_allowed(profile, "AF") == 1);
        CHECK(profile->nf_services == NULL || profile->nf_services->count == 0);
        ogs_nnrf_nfm_free_nf_profile(profile);
    }
}

/*
 * TS 29.522 V19.7.0 clause 5.26.1: “"apiName" shall be set to "3gpp-mbs-us".”
 * TS 29.522 V19.7.0 clause 5.27.1: “"apiName" shall be set to "3gpp-mbs-ud-ingest".”
 */
static void test_api_names(void)
{
    CHECK(nef_uri_is_northbound("/3gpp-mbs-us/v1/mbs-user-services"));
    CHECK(nef_uri_is_northbound("http://127.0.0.16:7777/3gpp-mbs-ud-ingest/v1/sessions"));
    CHECK(nef_uri_is_northbound("/3gpp-mbs-us"));
    /* the spelling of the ServiceName enumeration of TS 29.510 is not an apiName of TS 29.522 */
    CHECK(!nef_uri_is_northbound("/3gpp-mb-us/v1/mbs-user-services"));
    CHECK(!nef_uri_is_northbound("/3gpp-mbs-usx/v1/mbs-user-services"));
    CHECK(!nef_uri_is_northbound("/nnrf-nfm/v1/nf-status-notify"));
    CHECK(!nef_uri_is_northbound(NULL));
    CHECK(nef_uri_is_service("/nmbsf-mbs-us/v1/mbs-user-services/1", "nmbsf-mbs-us"));
    CHECK(!nef_uri_is_service("/nmbsf-mbs-ud-ingest/v1/sessions", "nmbsf-mbs-us"));
}

/*
 * Cases ec75666e500f, 30967a5ae728, 182620187119, b792d16cda3a, 54d63c8f6ca0 and 3496cbb9f9a5. The API of a collection is
 * found by the API name and the collection name.
 * TS 29.522 V19.7.0 clause 5.26.2.2.2: “Resource URI: {apiRoot}/3gpp-mbs-us/v1/mbs-user-services”
 */
static void test_api_lookup(void)
{
    CHECK(nef_api_find("3gpp-mbs-us", "mbs-user-services") == &nef_api_mbs_us);
    CHECK(nef_api_find("3gpp-mbs-us", "sessions") == NULL);
    CHECK(nef_api_find("3gpp-mbs-ud-ingest", "mbs-user-services") == NULL);
    CHECK(nef_api_find(NULL, "mbs-user-services") == NULL);
    CHECK(nef_api_find_by_kind(NEF_RES_MBS_USER_SERVICE) == &nef_api_mbs_us);
    CHECK_STR("nmbsf-mbs-us", nef_api_mbs_us.sbi_name);
}

/*
 * Cases 2ea2ef0b9202, 5e24cb6a6259, fb1181356a0f, 62007230a20c, df54e46fecf2 and 24bc80335a1e. The ingest session API is found by
 * its own API name and the collection "sessions", and is relayed to the service of the MBSF that has the same name suffix.
 * TS 29.522 V19.7.0 clause 5.27.2.2.2: “Resource URI: {apiRoot}/3gpp-mbs-ud-ingest/v1/sessions”
 */
static void test_ingest_session_lookup(void)
{
    CHECK(nef_api_find("3gpp-mbs-ud-ingest", "sessions") == &nef_api_mbs_ingest_session);
    CHECK(nef_api_find("3gpp-mbs-us", "sessions") == NULL);
    CHECK(nef_api_find("3gpp-mbs-ud-ingest", "mbs-user-services") == NULL);
    CHECK(nef_api_find_by_kind(NEF_RES_MBS_INGEST_SESSION) == &nef_api_mbs_ingest_session);
    CHECK_STR("nmbsf-mbs-ud-ingest", nef_api_mbs_ingest_session.sbi_name);
    CHECK(nef_api_mbs_ingest_session.sbi_service == OpenAPI_service_name_nmbsf_mbs_ud_ingest);
    CHECK_STR("sessions", nef_api_mbs_ingest_session.collection);
}

/*
 * Cases 2392a3de1696 and cabd36a72378: the body of the creation is a MBSUserDataIngSession, whose required attributes are those
 * of its schema in TS 29.580 V19.6.0 (mbsUserServId and mbsDisSessInfos).
 * TS 29.522 V19.7.0 clause 4.4.29.6.2: “If the AF is authorized, the NEF shall then trigger the Nmbsf_MBSUserDataIngestSession API of the MBSF to request the creation of the corresponding MBS User Data Ingest Session at the MBSF, as specified in 3GPP TS 29.580 [66].”
 */
static void test_ingest_session_required(void)
{
    cJSON *doc;

    doc = cJSON_Parse("{\"mbsUserServId\":\"u1\",\"mbsDisSessInfos\":{\"a\":{}}}");
    CHECK(doc != NULL);
    CHECK(nef_json_missing_member(doc, nef_api_mbs_ingest_session.required) == NULL);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"mbsDisSessInfos\":{\"a\":{}}}");
    CHECK_STR("mbsUserServId", nef_json_missing_member(doc, nef_api_mbs_ingest_session.required));
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"mbsUserServId\":\"u1\"}");
    CHECK_STR("mbsDisSessInfos", nef_json_missing_member(doc, nef_api_mbs_ingest_session.required));
    cJSON_Delete(doc);
}

/*
 * The Location of the producer names the resource by its last path segment.
 * TS 29.522 V19.7.0 clause 5.26.2.3.2: “Resource URI: {apiRoot}/3gpp-mbs-us/v1/mbs-user-services/{mbsUserServId}”
 */
static void test_location_segment(void)
{
    char *id;

    id = nef_uri_last_segment("http://127.0.0.67:7777/nmbsf-mbs-us/v1/mbs-user-services/7");
    CHECK_STR("7", id);
    if (id) ogs_free(id);
    id = nef_uri_last_segment("/nmbsf-mbs-us/v1/mbs-user-services/abc-1/");
    CHECK_STR("abc-1", id);
    if (id) ogs_free(id);
    id = nef_uri_last_segment("/nmbsf-mbs-us/v1/mbs-user-services/42?x=1");
    CHECK_STR("42", id);
    if (id) ogs_free(id);
    CHECK(nef_uri_last_segment("http://host") == NULL);
    CHECK(nef_uri_last_segment(NULL) == NULL);
}

/*
 * The request of the creation carries an MBSUserService; its required attributes are those of the schema in TS 29.580 V19.6.0.
 * TS 29.522 V19.7.0 clause 5.26.2.2.3.2: “Contains the parameters to request the creation of a new MBS User Service at the NEF.”
 */
static void test_required_attributes(void)
{
    cJSON *doc;

    doc = cJSON_Parse("{\"extServiceIds\":[\"a\"],\"servType\":\"BROADCAST\",\"servClass\":\"c\","
            "\"servAnnModes\":[\"m\"],\"servNameDescs\":[]}");
    CHECK(doc != NULL);
    CHECK(nef_json_missing_member(doc, nef_api_mbs_us.required) == NULL);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"extServiceIds\":[\"a\"],\"servType\":\"BROADCAST\",\"servAnnModes\":[],\"servNameDescs\":[]}");
    CHECK_STR("servClass", nef_json_missing_member(doc, nef_api_mbs_us.required));
    cJSON_Delete(doc);

    doc = cJSON_Parse("{}");
    CHECK_STR("extServiceIds", nef_json_missing_member(doc, nef_api_mbs_us.required));
    cJSON_Delete(doc);
}

/*
 * Case 54d63c8f6ca0: PATCH with an application/merge-patch+json body (RFC 7386).
 * TS 29.522 V19.7.0 clause 5.26.2.3.3.3: “Successful case. The concerned Individual MBS User Service resource is successfully modified and a representation of the updated resource is returned in the response body.”
 */
static void test_merge_patch(void)
{
    cJSON *target = cJSON_Parse("{\"servClass\":\"c\",\"mainServLang\":\"en\",\"servNameDescs\":[1,2]}");
    cJSON *patch = cJSON_Parse("{\"servClass\":\"d\",\"mainServLang\":null,\"extra\":{\"a\":1}}");
    cJSON *expected = cJSON_Parse("{\"servClass\":\"d\",\"servNameDescs\":[1,2],\"extra\":{\"a\":1}}");

    target = nef_json_merge_patch(target, patch);
    CHECK(cJSON_Compare(target, expected, 1));
    cJSON_Delete(expected);
    cJSON_Delete(target);
    cJSON_Delete(patch);
}

/*
 * Case 3496cbb9f9a5: the NEF triggers the Nmbsf_MBSUserService service API of the MBSF with the method of the AF's request, on
 * the resource of the producer, with the body as it is.
 * TS 29.522 V19.7.0 clause 4.4.29.5.4: “If the AF is authorized, the NEF shall then trigger the Nmbsf_MBSUserService service API of the MBSF to request the update/modification of the corresponding MBS User Service at the MBSF, as specified in 3GPP TS 29.580 [66].”
 */
static void test_build_producer_request(void)
{
    nef_relay_t relay;
    ogs_sbi_request_t *request;

    memset(&relay, 0, sizeof(relay));
    relay.method = OGS_SBI_HTTP_METHOD_POST;
    relay.service_name = "nmbsf-mbs-us";
    relay.resource = "mbs-user-services";
    relay.content_type = OGS_SBI_CONTENT_JSON_TYPE;
    relay.body = "{\"servType\":\"BROADCAST\"}";
    request = nef_relay_build_request(NULL, &relay);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("POST", request->h.method);
        CHECK_STR("nmbsf-mbs-us", request->h.service.name);
        CHECK_STR("v1", request->h.api.version);
        CHECK_STR("mbs-user-services", request->h.resource.component[0]);
        CHECK(request->h.resource.component[1] == NULL);
        CHECK_STR("{\"servType\":\"BROADCAST\"}", request->http.content);
        CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, ogs_sbi_header_get(request->http.headers, OGS_SBI_CONTENT_TYPE));
        ogs_sbi_request_free(request);
    }

    memset(&relay, 0, sizeof(relay));
    relay.method = OGS_SBI_HTTP_METHOD_PATCH;
    relay.service_name = "nmbsf-mbs-us";
    relay.resource = "mbs-user-services";
    relay.res_id = "9";
    relay.content_type = OGS_SBI_CONTENT_MERGE_PATCH_TYPE;
    relay.body = "{\"servClass\":\"x\"}";
    request = nef_relay_build_request(NULL, &relay);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("PATCH", request->h.method);
        CHECK_STR("mbs-user-services", request->h.resource.component[0]);
        CHECK_STR("9", request->h.resource.component[1]);
        CHECK_STR(OGS_SBI_CONTENT_MERGE_PATCH_TYPE, ogs_sbi_header_get(request->http.headers, OGS_SBI_CONTENT_TYPE));
        ogs_sbi_request_free(request);
    }

    memset(&relay, 0, sizeof(relay));
    relay.method = OGS_SBI_HTTP_METHOD_DELETE;
    relay.service_name = "nmbsf-mbs-us";
    relay.resource = "mbs-user-services";
    relay.res_id = "9";
    request = nef_relay_build_request(NULL, &relay);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->http.content == NULL);
        ogs_sbi_request_free(request);
    }
}

/*
 * Case 10ec72f4fc09. The NEF keeps what it manages: a resource is found by the id the NEF assigned, and is gone after its
 * deletion.
 * TS 29.522 V19.7.0 clause 5.26.2.2.3.1: “Successful case. All the active MBS User Services managed by the NEF are returned.”
 */
static void test_resources(void)
{
    nef_res_t *a, *b;
    char *id_a;

    CHECK(nef_res_count(NEF_RES_MBS_USER_SERVICE) == 0);
    a = nef_res_add(NEF_RES_MBS_USER_SERVICE, "http://127.0.0.67:7777/nmbsf-mbs-us/v1/mbs-user-services/1", "{\"a\":1}");
    b = nef_res_add(NEF_RES_MBS_USER_SERVICE, "http://127.0.0.67:7777/nmbsf-mbs-us/v1/mbs-user-services/2", NULL);
    CHECK(a && b && a != b);
    CHECK(strcmp(a->res_id, b->res_id) != 0);
    CHECK(nef_res_count(NEF_RES_MBS_USER_SERVICE) == 2);
    CHECK(nef_res_find(NEF_RES_MBS_USER_SERVICE, a->res_id) == a);
    CHECK(nef_res_find(NEF_RES_MBS_USER_SERVICE, "nope") == NULL);
    CHECK(nef_res_find_by_id(a->id) == a);

    nef_res_set_body(b, "{\"b\":2}");
    CHECK_STR("{\"b\":2}", b->body);

    id_a = ogs_strdup(a->res_id);
    nef_res_remove(a);
    CHECK(nef_res_find(NEF_RES_MBS_USER_SERVICE, id_a) == NULL);
    CHECK(nef_res_count(NEF_RES_MBS_USER_SERVICE) == 1);
    ogs_free(id_a);

    nef_res_remove_all();
    CHECK(nef_res_count(NEF_RES_MBS_USER_SERVICE) == 0);
}

/*
 * With no list of authorised AFs every AF is; with one, only its members, and a request that names no AF is not.
 * TS 29.522 V19.7.0 clause 4.4.29.5.2: “The NEF shall then check whether the AF is authorized to perform this operation or not.”
 */
static void test_af_authorization(void)
{
    CHECK(nef_af_is_authorized(NULL));
    CHECK(nef_af_is_authorized("af-1"));
    CHECK(nef_af_add("af-1"));
    CHECK(!nef_af_add(""));
    CHECK(nef_af_is_authorized("af-1"));
    CHECK(!nef_af_is_authorized("af-2"));
    CHECK(!nef_af_is_authorized(NULL));
}

/*
 * The MBS User Service of a MBSUserDataIngSession is named by the id the NEF assigned to it (the AF has only that one), and the
 * MBSF knows it by its own: the NEF maps the id of the body in both directions and leaves an id it does not manage as it is.
 * TS 29.522 V19.7.0 clause 5.26.2.3.2: “Contains the unique identifier of the Individual MBS User Service resource assigned by the NEF.”
 */
static void test_reference_mapping(void)
{
    nef_res_t *svc = nef_res_add(NEF_RES_MBS_USER_SERVICE, "http://127.0.0.67:7777/nmbsf-mbs-us/v1/mbs-user-services/77", "{}");
    char *text = NULL;
    cJSON *doc = NULL;

    CHECK(svc != NULL);
    text = ogs_msprintf("{\"mbsUserServId\":\"%s\",\"mbsDisSessInfos\":{}}", svc->res_id);
    doc = cJSON_Parse(text);
    CHECK(nef_json_map_reference(doc, "mbsUserServId", NEF_RES_MBS_USER_SERVICE, true));
    CHECK_STR("77", cJSON_GetObjectItemCaseSensitive(doc, "mbsUserServId")->valuestring);
    CHECK(nef_json_map_reference(doc, "mbsUserServId", NEF_RES_MBS_USER_SERVICE, false));
    CHECK_STR(svc->res_id, cJSON_GetObjectItemCaseSensitive(doc, "mbsUserServId")->valuestring);
    cJSON_Delete(doc);
    ogs_free(text);

    doc = cJSON_Parse("{\"mbsUserServId\":\"not-managed\"}");
    CHECK(!nef_json_map_reference(doc, "mbsUserServId", NEF_RES_MBS_USER_SERVICE, true));
    CHECK(!nef_json_map_reference(doc, "mbsUserServId", NEF_RES_MBS_USER_SERVICE, false));
    CHECK_STR("not-managed", cJSON_GetObjectItemCaseSensitive(doc, "mbsUserServId")->valuestring);
    CHECK(!nef_json_map_reference(doc, "absent", NEF_RES_MBS_USER_SERVICE, true));
    cJSON_Delete(doc);

    CHECK_STR("mbsUserServId", nef_api_mbs_ingest_session.ref_member);
    CHECK(nef_api_mbs_ingest_session.ref_kind == NEF_RES_MBS_USER_SERVICE);
    CHECK(nef_api_mbs_us.ref_member == NULL);

    nef_res_remove_all();
}

static char *feat_of(cJSON *doc)
{
    cJSON *value = cJSON_GetObjectItemCaseSensitive(doc, "suppFeat");

    return cJSON_IsString(value) ? value->valuestring : NULL;
}

/*
 * The features of an API are numbered for that API, so the AF negotiates them with the NEF in the numbers of TS 29.522 (5MBS2 3,
 * MBSErrorHandling 4, MBSPatchEnh 5) and the NEF negotiates them with the MBSF in those of TS 29.580 (5MBS2 1, MBSErrorHandling 3,
 * MBSPatchEnh 4). A bitmask of the AF named 0x14 (features 3 and 5) is 0x9 (features 1 and 4) for the MBSF.
 * TS 29.571 V19.8.0 clause 5.2.2: “The list of features and their numbering (starting with 1) are defined separately for each API.”
 * TS 29.500 V19.7.1 clause 6.6.2: “This supported feature mechanism shall be applied separately for each API.”
 * TS 29.522 V19.7.0 clause 5.27.6: “This feature indicates the support of the enhancements to the PATCH method on the "Individual MBS User Data Ingest Session" resource to support individual map elements removal.”
 * TS 29.580 V19.6.0 clause 6.2.8: “This feature indicates the support of the enhancements to the PATCH method on the "Individual MBS User Data Ingest Session" resource to support individual map elements removal.”
 */
static void test_cd3bcebbdd17_ingest_features(void)
{
    const nef_api_t *api = &nef_api_mbs_ingest_session;
    unsigned bits = 99, effective = 99;
    bool named = true;
    cJSON *doc = NULL;

    CHECK(api->features != NULL);
    CHECK(nef_features_to_producer(api->features, 0x04) == 0x1);
    CHECK(nef_features_to_producer(api->features, 0x08) == 0x4);
    CHECK(nef_features_to_producer(api->features, 0x10) == 0x8);
    CHECK(nef_features_to_producer(api->features, 0x14) == 0x9);
    CHECK(nef_features_to_producer(api->features, 0x1c) == 0xd);
    /* the features 1 and 2 of the API of the NEF are void, and it has no more than the fifth */
    CHECK(nef_features_to_producer(api->features, 0x03) == 0);
    CHECK(nef_features_to_producer(api->features, 0xffffffe0) == 0);
    CHECK(nef_features_from_producer(api->features, 0x9) == 0x14);
    CHECK(nef_features_from_producer(api->features, 0xd) == 0x1c);
    /* MBSEventsExt, the second feature of the MBSF, is not one of the API of the NEF */
    CHECK(nef_features_from_producer(api->features, 0x2) == 0);
    CHECK(nef_features_from_producer(api->features, 0xf) == 0x1c);

    /* the request of the AF for the MBSF */
    doc = cJSON_Parse("{\"mbsUserServId\":\"x\",\"suppFeat\":\"14\"}");
    CHECK(nef_api_features_to_producer(api, doc, &bits, &named) == 0);
    CHECK(bits == 0x14 && named);
    CHECK_STR("9", feat_of(doc));
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"mbsUserServId\":\"x\",\"suppFeat\":\"3\"}");
    CHECK(nef_api_features_to_producer(api, doc, &bits, &named) == 0);
    CHECK(bits == 0 && named);
    CHECK_STR("0", feat_of(doc));
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"mbsUserServId\":\"x\"}");
    CHECK(nef_api_features_to_producer(api, doc, &bits, &named) == 0);
    CHECK(bits == 0 && !named && feat_of(doc) == NULL);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"suppFeat\":\"zz\"}");
    CHECK(nef_api_features_to_producer(api, doc, &bits, &named) < 0);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"suppFeat\":5}");
    CHECK(nef_api_features_to_producer(api, doc, &bits, &named) < 0);
    cJSON_Delete(doc);

    /* the answer of the MBSF for the AF: what both support, in the numbers of the API of the NEF */
    doc = cJSON_Parse("{\"suppFeat\":\"9\"}");
    CHECK(nef_api_features_to_af(api, doc, 0x14, true, &effective));
    CHECK(effective == 0x14);
    CHECK_STR("14", feat_of(doc));
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"suppFeat\":\"1\"}");
    CHECK(nef_api_features_to_af(api, doc, 0x14, true, &effective));
    CHECK(effective == 0x4);
    CHECK_STR("4", feat_of(doc));
    cJSON_Delete(doc);

    /* an MBSF that names none supports none; one that names a feature the AF did not is not answered it */
    doc = cJSON_Parse("{\"mbsUserServId\":\"x\"}");
    CHECK(nef_api_features_to_af(api, doc, 0x14, true, &effective));
    CHECK(effective == 0);
    CHECK_STR("0", feat_of(doc));
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"suppFeat\":\"d\"}");
    CHECK(nef_api_features_to_af(api, doc, 0x4, true, &effective));
    CHECK(effective == 0x4);
    CHECK_STR("4", feat_of(doc));
    cJSON_Delete(doc);

    /* an AF that named none is answered none */
    doc = cJSON_Parse("{\"suppFeat\":\"9\"}");
    CHECK(nef_api_features_to_af(api, doc, 0, false, &effective));
    CHECK(feat_of(doc) == NULL);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"mbsUserServId\":\"x\"}");
    CHECK(!nef_api_features_to_af(api, doc, 0, false, NULL));
    cJSON_Delete(doc);

    /* the MBS User Service API has no feature, so the NEF names none to the MBSF and answers none */
    CHECK(nef_api_mbs_us.features != NULL);
    CHECK(nef_features_to_producer(nef_api_mbs_us.features, 0xffffffff) == 0);
    doc = cJSON_Parse("{\"extServiceIds\":[],\"suppFeat\":\"5\"}");
    CHECK(nef_api_features_to_producer(&nef_api_mbs_us, doc, &bits, &named) == 0);
    CHECK(bits == 0 && named);
    CHECK_STR("0", feat_of(doc));
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"suppFeat\":\"1\"}");
    CHECK(nef_api_features_to_af(&nef_api_mbs_us, doc, 0, true, &effective));
    CHECK_STR("0", feat_of(doc));
    cJSON_Delete(doc);

    /* a status subscription carries no feature */
    CHECK(nef_api_mbs_ingest_subsc.features == NULL);
    doc = cJSON_Parse("{\"suppFeat\":\"14\"}");
    CHECK(nef_api_features_to_producer(&nef_api_mbs_ingest_subsc, doc, &bits, &named) == 0 && !named);
    CHECK_STR("14", feat_of(doc));
    CHECK(!nef_api_features_to_af(&nef_api_mbs_ingest_subsc, doc, 0, true, NULL));
    cJSON_Delete(doc);
}

/*
 * An attribute that belongs to a feature is sent only if the feature is supported: the NEF does not pass on to the MBSF what an AF
 * sent without having negotiated the feature, nor to the AF what the MBSF sent beyond the features all three support.
 * TS 29.500 V19.7.1 clause 6.6.2: “Such attributes or enumerated values shall only be sent and such procedures shall only be applied if the corresponding feature is supported.”
 * The attributes of the MBS User Data Ingest Session API by feature (5MBS2 is feature 3 of that API, MBSErrorHandling feature 4):
 * TS 29.522 V19.7.0 clause 5.27.6: “Support the provisioning of the Associated Session Identifier to enable 5MBS MOCN Network Sharing scenarios (e.g., MOCN with multiple broadcast MBS sessions transmitting the same content via different Core Networks).”
 * TS 29.522 V19.7.0 clause 5.27.6: “Support NR RedCap UE Information provisioning during MBS Distribution Session creation/update.”
 * TS 29.522 V19.7.0 clause 5.27.6: “Support the possibility for the active periods of an MBS User Data Ingest Session to be expressed in the form of a repetition rule.”
 * TS 29.522 V19.7.0 clause 5.27.6: “Support partial MBS Distribution Session creation/update failure management.”
 */
static const char *gated_session =
    "{\"mbsUserServId\":\"u1\",\"actPeriods\":[{\"startTime\":\"2026-01-01T00:00:00Z\"}],"
    "\"actPeriodsRepRule\":{\"x\":1},"
    "\"mbsDisSessInfos\":{\"k1\":{\"distrMethod\":\"PACKET\",\"associatedSessionId\":{\"a\":1},\"nrRedCapUeInfo\":\"NR_REDCAP_UE_ONLY\"},"
    "\"k2\":{\"distrMethod\":\"OBJECT\",\"nrRedCapUeInfo\":\"NR_REDCAP_UE_ONLY\"}},"
    "\"failedDistSessions\":{\"f\":1},\"redMbsServAreaInfo\":{\"k1\":{}},\"suppFeat\":\"1c\"}";

static int gated_count(cJSON *doc)
{
    cJSON *infos = cJSON_GetObjectItemCaseSensitive(doc, "mbsDisSessInfos"), *info;
    int n = 0;

    n += cJSON_GetObjectItemCaseSensitive(doc, "actPeriodsRepRule") != NULL;
    n += cJSON_GetObjectItemCaseSensitive(doc, "failedDistSessions") != NULL;
    n += cJSON_GetObjectItemCaseSensitive(doc, "redMbsServAreaInfo") != NULL;
    cJSON_ArrayForEach(info, infos) {
        n += cJSON_GetObjectItemCaseSensitive(info, "associatedSessionId") != NULL;
        n += cJSON_GetObjectItemCaseSensitive(info, "nrRedCapUeInfo") != NULL;
    }
    return n;
}

static void test_ingest_gated_attributes(void)
{
    const nef_api_t *api = &nef_api_mbs_ingest_session;
    cJSON *doc = cJSON_Parse(gated_session), *info;

    CHECK(gated_count(doc) == 6);
    /* no feature: all of them go, the rest stays */
    CHECK(nef_api_strip_ungranted(api, doc, 0) == 6);
    CHECK(gated_count(doc) == 0);
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "mbsUserServId") != NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "actPeriods") != NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "suppFeat") != NULL);
    info = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsDisSessInfos"), "k1");
    CHECK(cJSON_GetObjectItemCaseSensitive(info, "distrMethod") != NULL);
    CHECK(nef_api_strip_ungranted(api, doc, 0) == 0);
    cJSON_Delete(doc);

    /* 5MBS2 (feature 3): the repetition rule, the associated session id and the RedCap information stay */
    doc = cJSON_Parse(gated_session);
    CHECK(nef_api_strip_ungranted(api, doc, 0x4) == 2);
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "actPeriodsRepRule") != NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "failedDistSessions") == NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "redMbsServAreaInfo") == NULL);
    CHECK(gated_count(doc) == 4);
    cJSON_Delete(doc);

    /* MBSErrorHandling (feature 4) alone */
    doc = cJSON_Parse(gated_session);
    CHECK(nef_api_strip_ungranted(api, doc, 0x8) == 4);
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "failedDistSessions") != NULL);
    CHECK(gated_count(doc) == 2);
    cJSON_Delete(doc);

    /* both: nothing goes. The feature of the patch enhancement (5) has no attribute of its own */
    doc = cJSON_Parse(gated_session);
    CHECK(nef_api_strip_ungranted(api, doc, 0x4 | 0x8 | 0x10) == 0);
    CHECK(gated_count(doc) == 6);
    cJSON_Delete(doc);

    /* an API with no feature table, a body that is no object */
    doc = cJSON_Parse(gated_session);
    CHECK(nef_api_strip_ungranted(&nef_api_mbs_us, doc, 0) == 0);
    CHECK(nef_api_strip_ungranted(&nef_api_mbs_ingest_subsc, doc, 0) == 0);
    CHECK(gated_count(doc) == 6);
    cJSON_Delete(doc);
    doc = cJSON_Parse("[1]");
    CHECK(nef_api_strip_ungranted(api, doc, 0) == 0);
    cJSON_Delete(doc);
}

/*
 * What the producer takes: the attributes of features the AF did not negotiate are gone, the features are those of the producer, the
 * reference to the MBS User Service is that of the producer; any of these changes makes the body the NEF's own.
 */
static void test_ingest_request_mapping(void)
{
    const nef_api_t *api = &nef_api_mbs_ingest_session;
    cJSON *doc;

    /* the id is not one the NEF manages: left as it is, but the features changed (they are those of the MBSF now) */
    doc = cJSON_Parse("{\"mbsUserServId\":\"not-ours\",\"suppFeat\":\"9\"}");
    CHECK(nef_api_map_request(api, doc, 0x14, true));
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"mbsUserServId\":\"not-ours\"}");
    CHECK(!nef_api_map_request(api, doc, 0x14, false));
    cJSON_Delete(doc);

    /* an attribute of a feature the AF did not negotiate makes the body the NEF's own, even where nothing else changed */
    doc = cJSON_Parse("{\"mbsUserServId\":\"not-ours\",\"actPeriodsRepRule\":{}}");
    CHECK(nef_api_map_request(api, doc, 0, false));
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "actPeriodsRepRule") == NULL);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"mbsUserServId\":\"not-ours\",\"actPeriodsRepRule\":{}}");
    CHECK(!nef_api_map_request(api, doc, 0x4, false));
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "actPeriodsRepRule") != NULL);
    cJSON_Delete(doc);
}

/*
 * Cases 6aa4740db96d, 3984c8576b70 and 3a13cb2ef815: the status subscription API is found by its collection; the id of the ingest
 * session in its body is mapped like the id of the MBS User Service of a session, and the notification URI is the one the NEF
 * puts in its place.
 * TS 29.522 V19.7.0 clause 5.27.2.4.2: “Resource URI: {apiRoot}/3gpp-mbs-ud-ingest/v1/status-subscriptions”
 */
static void test_status_subscription_api(void)
{
    cJSON *doc;

    CHECK(nef_api_find("3gpp-mbs-ud-ingest", "status-subscriptions") == &nef_api_mbs_ingest_subsc);
    CHECK(nef_api_find("3gpp-mbs-us", "status-subscriptions") == NULL);
    CHECK(nef_api_find_by_kind(NEF_RES_MBS_INGEST_SUBSC) == &nef_api_mbs_ingest_subsc);
    CHECK_STR("nmbsf-mbs-ud-ingest", nef_api_mbs_ingest_subsc.sbi_name);
    CHECK_STR("status-subscriptions", nef_api_mbs_ingest_subsc.collection);
    CHECK_STR("mbsIngSessionId", nef_api_mbs_ingest_subsc.ref_member);
    CHECK(nef_api_mbs_ingest_subsc.ref_kind == NEF_RES_MBS_INGEST_SESSION);
    CHECK_STR("notifUri", nef_api_mbs_ingest_subsc.notif_member);
    CHECK(nef_api_mbs_ingest_session.notif_member == NULL);

    doc = cJSON_Parse("{\"mbsIngSessionId\":\"s\",\"eventSubscs\":[{}],\"notifUri\":\"http://af/n\"}");
    CHECK(nef_json_missing_member(doc, nef_api_mbs_ingest_subsc.required) == NULL);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"mbsIngSessionId\":\"s\",\"eventSubscs\":[{}]}");
    CHECK_STR("notifUri", nef_json_missing_member(doc, nef_api_mbs_ingest_subsc.required));
    cJSON_Delete(doc);
}

/*
 * The NEF is the notification endpoint of the MBSF: the URI it hands over names the subscription by the id the NEF assigned, and
 * the notification that arrives there is relayed to the URI the AF gave.
 * TS 29.522 V19.7.0 clause 5.27.4.2.2: “Callback reference provided by the AF during the creation/update/modification of the corresponding MBS User Data Ingest Session Status Subscription.”
 */
static void test_callback_uri(void)
{
    ogs_sbi_server_t *server = ogs_sbi_server_first();
    char *uri = NULL;
    cJSON *doc = NULL;

    CHECK(server != NULL);
    if (!server)
        return;

    uri = nef_callback_uri(server, "abc-1");
    CHECK(uri != NULL);
    if (uri) {
        CHECK(nef_uri_is_callback(uri));
        CHECK(strstr(uri, "/nnef-callback/v1/mbs-ud-ingest-status-notify/abc-1") != NULL);
        CHECK(!nef_uri_is_northbound(uri));
        ogs_free(uri);
    }
    CHECK(!nef_uri_is_callback("/3gpp-mbs-ud-ingest/v1/status-subscriptions"));
    CHECK(!nef_uri_is_callback(NULL));

    doc = cJSON_Parse("{\"notifUri\":\"http://af/n\",\"x\":1}");
    CHECK(nef_json_replace_string(doc, "notifUri", "http://nef/cb"));
    CHECK_STR("http://nef/cb", cJSON_GetObjectItemCaseSensitive(doc, "notifUri")->valuestring);
    CHECK(!nef_json_replace_string(doc, "absent", "y"));
    CHECK(!nef_json_replace_string(doc, "x", "y"));
    cJSON_Delete(doc);
}

/*
 * Case 9eb722a14314: the notification of the MBSF goes to the AF by POST with its body, and names the ingest session by the id the
 * NEF assigned.
 * TS 29.522 V19.7.0 clause 4.4.29.6.9: “the NEF shall relay this notification to the AF by sending a Nnef_MBSUserDataIngestSession_StatusNotify request message to the AF using the HTTP POST method”
 */
static void test_notification_request(void)
{
    ogs_sbi_request_t *request = nef_relay_build_notification("http://127.0.0.1:9/af/notify", "{\"a\":1}");
    nef_res_t *session = nef_res_add(NEF_RES_MBS_INGEST_SESSION, "http://127.0.0.67:7777/nmbsf-mbs-ud-ingest/v1/sessions/55", "{}");
    cJSON *doc = NULL;

    CHECK(request != NULL);
    if (request) {
        CHECK_STR("POST", request->h.method);
        CHECK_STR("http://127.0.0.1:9/af/notify", request->h.uri);
        CHECK_STR("{\"a\":1}", request->http.content);
        CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, ogs_sbi_header_get(request->http.headers, OGS_SBI_CONTENT_TYPE));
        /* TS 29.500 V19.7.1 table 5.2.2.2-1: “This header should be included in every HTTP/2 request sent over any SBI” */
        CHECK_STR("NEF", ogs_sbi_header_get(request->http.headers, OGS_SBI_USER_AGENT));
        ogs_sbi_request_free(request);
    }

    doc = cJSON_Parse("{\"mbsIngSessionId\":\"55\",\"eventNotifs\":[{}]}");
    CHECK(session != NULL);
    CHECK(nef_json_map_reference(doc, "mbsIngSessionId", NEF_RES_MBS_INGEST_SESSION, false));
    CHECK(session && !strcmp(cJSON_GetObjectItemCaseSensitive(doc, "mbsIngSessionId")->valuestring, session->res_id));
    cJSON_Delete(doc);
    nef_res_remove_all();
}

/*
 * Cases 76af33c03e38, a13fa1f87ec3 and 8935e79d2c43: the MBSTMGI API is not a relay of the same data types: the NEF takes the tmgiParams of the
 * TmgiAllocRequest to the Nmbsmf_TMGI allocation (POST /tmgi of the MB-SMF) and the tmgis of the TmgiDeallocRequest to its
 * deallocation (DELETE /tmgi with the tmgi-list query parameter).
 * TS 29.522 V19.7.0 clause 4.4.29.2.3: “If the AF is authorized, the NEF shall convey this MBS TMGI(s) deallocation request to the MB-SMF using the Nmbsmf_TMGI service API as defined in 3GPP TS 29.532 [52].”
 */
static void test_8935e79d2c43_tmgi_requests(void)
{
    ogs_sbi_request_t *request;
    cJSON *doc, *want, *got;
    const char *list;

    CHECK(nef_uri_is_northbound("/3gpp-mbs-tmgi/v1/allocate"));
    CHECK(!nef_uri_is_northbound("/3gpp-mbs-tmgi-x/v1/allocate"));

    request = nef_tmgi_build_allocate(NULL, (void *)"{\"tmgiNumber\":2}");
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("POST", request->h.method);
        CHECK_STR("nmbsmf-tmgi", request->h.service.name);
        CHECK_STR("tmgi", request->h.resource.component[0]);
        CHECK_STR("{\"tmgiNumber\":2}", request->http.content);
        ogs_sbi_request_free(request);
    }

    doc = cJSON_Parse("[{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}]");
    request = nef_tmgi_build_deallocate(NULL, doc);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("DELETE", request->h.method);
        CHECK_STR("tmgi", request->h.resource.component[0]);
        CHECK(request->http.content == NULL);
        list = ogs_sbi_header_get(request->http.params, "tmgi-list");
        CHECK(list != NULL);
        got = list ? cJSON_Parse(list) : NULL;
        want = cJSON_Parse("[{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}]");
        CHECK(got && cJSON_Compare(got, want, 1));
        cJSON_Delete(got);
        cJSON_Delete(want);
        ogs_sbi_request_free(request);
    }
    cJSON_Delete(doc);
}

/*
 * Case cbe359d82313: what the MB-SMF allocated goes to the AF in the tmgiInfo attribute of a TmgiAllocResponse, with the supported
 * features of the AF and NEF only when the AF named some.
 * TS 29.522 V19.7.0 clause 4.4.29.2.2: “within the "tmgiInfo" attribute, the MBS TMGI(s) allocation information or the refreshed expiry time for already allocated MBS TMGI(s); and”
 */
static void test_tmgi_response_wrap(void)
{
    char *text;
    cJSON *got, *want;

    text = nef_tmgi_wrap_allocated("{\"tmgiList\":[]}", NULL);
    CHECK(text != NULL);
    got = text ? cJSON_Parse(text) : NULL;
    want = cJSON_Parse("{\"tmgiInfo\":{\"tmgiList\":[]}}");
    CHECK(got && cJSON_Compare(got, want, 1));
    cJSON_Delete(got);
    cJSON_Delete(want);
    if (text)
        cJSON_free(text);

    text = nef_tmgi_wrap_allocated("{\"tmgiList\":[]}", "3");
    got = text ? cJSON_Parse(text) : NULL;
    want = cJSON_Parse("{\"tmgiInfo\":{\"tmgiList\":[]},\"suppFeat\":\"0\"}");
    CHECK(got && cJSON_Compare(got, want, 1));
    cJSON_Delete(got);
    cJSON_Delete(want);
    if (text)
        cJSON_free(text);

    CHECK(nef_tmgi_wrap_allocated("not json", NULL) == NULL);
}

/*
 * Cases 76af33c03e38 and a13fa1f87ec3: an allocation request carries afId and tmgiParams, a deallocation request afId and tmgis;
 * the attributes the NEF does not serve yet are refused 501 and not ignored.
 * TS 29.522 V19.7.0 clause 4.4.29.2.2: “within the "afId" attribute, the identifier of the AF that is sending the request;”
 */
static void test_3498352d7264_4bcec909c402_fb96e0b06585_tmgi_checks(void)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc;

    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgiParams\":{\"tmgiNumber\":1}}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"tmgiParams\":{}}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 400);
    CHECK_STR("afId", detail);
    CHECK_STR("MANDATORY_IE_MISSING", cause);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\"}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 400);
    CHECK_STR("tmgiParams", detail);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgiParams\":1}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 400);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgiParams\":{},\"mbsServiceArea\":{},\"extMbsServiceArea\":{}}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 400);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgiParams\":{},\"mbsServiceArea\":{\"taiList\":[]}}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgiParams\":{},\"notificationUri\":\"http://af/n\"}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgiParams\":{},\"notificationUri\":1}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 400);
    CHECK_STR("notificationUri", detail);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgiParams\":{},\"requestTestNotification\":true}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 501);
    CHECK_STR("requestTestNotification", detail);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgis\":[{\"mbsServiceId\":\"000001\"}]}");
    CHECK(nef_tmgi_check_deallocate(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgis\":[]}");
    CHECK(nef_tmgi_check_deallocate(doc, &detail, &cause) == 400);
    CHECK_STR("tmgis", detail);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"tmgis\":[{}]}");
    CHECK(nef_tmgi_check_deallocate(doc, &detail, &cause) == 400);
    CHECK_STR("afId", detail);
    cJSON_Delete(doc);
}

/* An MB-SMF of the NRF discovery with the TACs (999/70) it serves and, when range_start is not 0, a range of them */
static ogs_sbi_nf_instance_t *test_mb_smf(const unsigned *tacs, int num, unsigned range_start, unsigned range_end)
{
    ogs_sbi_nf_instance_t *instance = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_info_t *info = NULL;
    ogs_plmn_id_t plmn;
    int i;

    ogs_assert(instance);
    instance->nf_type = OpenAPI_nf_type_MB_SMF;
    info = ogs_sbi_nf_info_add(&instance->nf_info_list, OpenAPI_nf_type_MB_SMF);
    ogs_assert(info);
    ogs_plmn_id_build(&plmn, 999, 70, 2);
    for (i = 0; i < num; i++) {
        info->mb_smf.served.nr_tai[i].plmn_id = plmn;
        info->mb_smf.served.nr_tai[i].tac.v = tacs[i];
    }
    info->mb_smf.served.num_of_nr_tai = num;
    if (range_start) {
        info->mb_smf.served.nr_tai_range[0].plmn_id = plmn;
        info->mb_smf.served.nr_tai_range[0].num_of_tac_range = 1;
        info->mb_smf.served.nr_tai_range[0].start[0].v = range_start;
        info->mb_smf.served.nr_tai_range[0].end[0].v = range_end;
        info->mb_smf.served.num_of_nr_tai_range = 1;
    }

    return instance;
}

#define TEST_TAI(tac) "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"" tac "\"}"

/*
 * Cases ad61cc41925d and 3acc838c63ef: an allocation request may carry the MBS service area, in either form, which the NEF
 * translates when it is external; the NEF refuses an area that is of no form.
 * TS 29.522 V19.7.0 clause 4.4.29.2.2: “if the MBS Service Area information is provided via the "extMbsServiceArea" attribute, the NEF shall translate the received geographical area(s) or civic address(es) to a list of TAI(s) and/or cell ID(s);”
 */
static void test_tmgi_area_checks_ad61cc41925d(void)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc;

    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgiParams\":{},\"mbsServiceArea\":{\"taiList\":[" TEST_TAI("000001") "]}}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgiParams\":{},\"extMbsServiceArea\":{\"civicAddressList\":[{\"country\":\"CH\"}]}}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);

    /* an area that is not one of its form, or the one of the other form in the attribute of this one, is incorrect */
    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgiParams\":{},\"mbsServiceArea\":{}}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 400);
    CHECK_STR("mbsServiceArea", detail);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgiParams\":{},\"mbsServiceArea\":{\"civicAddressList\":[]}}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 400);
    CHECK_STR("mbsServiceArea", detail);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgiParams\":{},\"extMbsServiceArea\":{\"taiList\":[]}}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 400);
    CHECK_STR("extMbsServiceArea", detail);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgiParams\":{},\"mbsServiceArea\":{\"taiList\":[]},\"extMbsServiceArea\":{\"civicAddressList\":[]}}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 400);
    cJSON_Delete(doc);
}

/*
 * Cases ad61cc41925d and 997680afe766: the MB-SMF is the one among those the NRF discovered whose service area covers all of the
 * MBS service area, whether the AF gave tracking areas, cells, or geographical areas or civic addresses; an area that some MB-SMF
 * could cover with another is too large, and one that some part of which no MB-SMF covers is not supported.
 * TS 29.522 V19.7.0 clause 4.4.29.2.2: “the NEF shall determine the target MB-SMF either by querying the NRF to discover and select an MB-SMF (service) instance that can handle this request, or based on local configuration; and”
 * TS 29.522 V19.7.0 clause 4.4.29.2.2: “if the received MBS Service Area is not supported (e.g., the received MBS Service Area cannot be covered by the service area(s) of any MB-SMF), the NEF shall skip the following steps below and respond to the AF with an HTTP "403 Forbidden" status code with the response body including the "MBS_SERVICE_AREA_NOT_SUPPORTED" application error.”
 */
static void test_tmgi_area_selection_ad61cc41925d(void)
{
    static const unsigned a_tacs[] = { 1, 2 }, b_tacs[] = { 3 }, c_tacs[] = { 7 };
    ogs_sbi_nf_instance_t *a = test_mb_smf(a_tacs, 2, 0, 0), *b = test_mb_smf(b_tacs, 1, 10, 12), *c = test_mb_smf(c_tacs, 1, 0, 0);
    ogs_sbi_nf_instance_t *both[] = { a, b }, *only_c[] = { c };
    cJSON *area = NULL, *reduced = NULL;
    int selected = -1;

    /* the MB-SMF that serves all of the TAIs is the one; so is one that serves them by a range of TACs */
    area = cJSON_Parse("{\"taiList\":[" TEST_TAI("000001") "," TEST_TAI("000002") "]}");
    CHECK(nef_area_select_mb_smf(area, both, 2, &selected, &reduced) == NEF_AREA_COVERED);
    CHECK(selected == 0);
    CHECK(reduced == NULL);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"taiList\":[" TEST_TAI("00000b") "," TEST_TAI("000003") "]}");
    CHECK(nef_area_select_mb_smf(area, both, 2, &selected, &reduced) == NEF_AREA_COVERED);
    CHECK(selected == 1);
    cJSON_Delete(area);

    /* the cells name the TAI they are in */
    area = cJSON_Parse("{\"ncgiList\":[{\"tai\":" TEST_TAI("000001") ",\"cellList\":[]},{\"tai\":" TEST_TAI("000002") ",\"cellList\":[]}]}");
    CHECK(nef_area_select_mb_smf(area, both, 2, &selected, &reduced) == NEF_AREA_COVERED);
    CHECK(selected == 0);
    cJSON_Delete(area);

    /* the service area of a civic address or a geographical area is that of its translation: Geneva is TAC 1, Vaud TAC 2 */
    area = cJSON_Parse("{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"}]}");
    CHECK(nef_area_select_mb_smf(area, both, 2, &selected, &reduced) == NEF_AREA_COVERED);
    CHECK(selected == 0);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"geographicAreaList\":[{\"shape\":\"POINT\",\"point\":{\"lon\":6.14,\"lat\":46.20}}]}");
    CHECK(nef_area_select_mb_smf(area, only_c, 1, &selected, &reduced) == NEF_AREA_NOT_SUPPORTED);
    cJSON_Delete(area);

    /* a TAI that no MB-SMF serves, an area of no form, an external one the table does not cover, and no MB-SMF at all */
    area = cJSON_Parse("{\"taiList\":[" TEST_TAI("000001") "," TEST_TAI("000063") "]}");
    CHECK(nef_area_select_mb_smf(area, both, 2, &selected, &reduced) == NEF_AREA_NOT_SUPPORTED);
    CHECK(reduced == NULL);
    cJSON_Delete(area);
    area = cJSON_Parse("{}");
    CHECK(nef_area_select_mb_smf(area, both, 2, &selected, &reduced) == NEF_AREA_NOT_SUPPORTED);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"civicAddressList\":[{\"country\":\"FR\"}]}");
    CHECK(nef_area_select_mb_smf(area, both, 2, &selected, &reduced) == NEF_AREA_NOT_SUPPORTED);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"taiList\":[" TEST_TAI("000001") "]}");
    CHECK(nef_area_select_mb_smf(area, NULL, 0, &selected, &reduced) == NEF_AREA_NOT_SUPPORTED);
    cJSON_Delete(area);

    /* an MB-SMF with no TAI in its profile restricts nothing */
    {
        ogs_sbi_nf_instance_t *any = test_mb_smf(NULL, 0, 0, 0), *list[] = { any };

        area = cJSON_Parse("{\"taiList\":[" TEST_TAI("000063") "]}");
        CHECK(nef_area_select_mb_smf(area, list, 1, &selected, &reduced) == NEF_AREA_COVERED);
        cJSON_Delete(area);
        ogs_sbi_nf_instance_remove(any);
    }

    CHECK_STR("MBS_SERVICE_AREA_NOT_SUPPORTED", nef_area_cause(NEF_AREA_NOT_SUPPORTED));
    CHECK_STR("MBS_SERVICE_AREA_TOO_LARGE", nef_area_cause(NEF_AREA_TOO_LARGE));
    CHECK(nef_area_cause(NEF_AREA_COVERED) == NULL);

    ogs_sbi_nf_instance_remove(a);
    ogs_sbi_nf_instance_remove(b);
    ogs_sbi_nf_instance_remove(c);
}

/*
 * Cases 920ac39a9078, 947f41c98051, 50c878e80336 and 993772b09ed5: an area that no single MB-SMF covers is refused 403 with the
 * cause MBS_SERVICE_AREA_TOO_LARGE and, in the same body, the reduced area: the part the first MB-SMF serves in reducedMbsServArea (or
 * reducedExtMbsServArea for an external request) and each further part, which one MB-SMF serves, in reducedMbsServAreas
 * (reducedExtMbsServAreas); one of the single and one of the array attributes of the other form is never in the body.
 * TS 29.522 V19.7.0 clause 4.4.29.2.2: “if the received MBS Service Area information cannot be covered by the MB-SMF Service Area of a single MB-SMF, the NEF shall reject the request and respond to the AF with an HTTP "403 Forbidden" status code with the response body including the ProblemDetailsTmgiAlloc data structure containing:”
 * TS 29.522 V19.7.0 clause 5.19.5.2.6: “Represents the reduced MBS Service Area information that can be supported by a single MB-SMF.”
 * TS 29.522 V19.7.0 clause 5.19.5.2.6: “Represents the additional reduced MBS Service Areas.”
 * TS 29.522 V19.7.0 clause 5.19.5.2.6: “If the "reducedMbsServArea" attribute is present, then the "reducedExtMbsServAreas" attribute shall not be present.”
 */
static void test_6b00a42d6640_tmgi_area_too_large_920ac39a9078(void)
{
    static const unsigned a_tacs[] = { 1, 2 }, b_tacs[] = { 3 };
    ogs_sbi_nf_instance_t *a = test_mb_smf(a_tacs, 2, 0, 0), *b = test_mb_smf(b_tacs, 1, 0, 0), *both[] = { a, b };
    cJSON *area = NULL, *reduced = NULL, *body = NULL, *want = NULL;
    char *text = NULL;
    int selected = -1;

    area = cJSON_Parse("{\"taiList\":[" TEST_TAI("000003") "," TEST_TAI("000001") "," TEST_TAI("000002") "]}");
    CHECK(nef_area_select_mb_smf(area, both, 2, &selected, &reduced) == NEF_AREA_TOO_LARGE);
    CHECK(reduced != NULL);
    want = cJSON_Parse("{\"reducedMbsServArea\":{\"taiList\":[" TEST_TAI("000001") "," TEST_TAI("000002") "]},"
            "\"reducedMbsServAreas\":[{\"taiList\":[" TEST_TAI("000003") "]}]}");
    CHECK(reduced && cJSON_Compare(reduced, want, 1));
    cJSON_Delete(want);

    text = nef_area_problem(NEF_AREA_TOO_LARGE, reduced);
    CHECK(text != NULL);
    body = text ? cJSON_Parse(text) : NULL;
    CHECK_STR("MBS_SERVICE_AREA_TOO_LARGE", cJSON_GetObjectItemCaseSensitive(body, "cause") ? cJSON_GetObjectItemCaseSensitive(body, "cause")->valuestring : NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(body, "status") && cJSON_GetObjectItemCaseSensitive(body, "status")->valueint == 403);
    CHECK(cJSON_GetObjectItemCaseSensitive(body, "reducedMbsServArea") != NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(body, "reducedExtMbsServAreas") == NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(body, "reducedExtMbsServArea") == NULL);
    cJSON_Delete(body);
    cJSON_free(text);
    cJSON_Delete(reduced);
    cJSON_Delete(area);

    /* the cells are the parts, with the TAI each is in; of two MB-SMFs that serve one part each the first of them comes first */
    area = cJSON_Parse("{\"ncgiList\":[{\"tai\":" TEST_TAI("000003") ",\"cellList\":[]},{\"tai\":" TEST_TAI("000001") ",\"cellList\":[]}]}");
    CHECK(nef_area_select_mb_smf(area, both, 2, &selected, &reduced) == NEF_AREA_TOO_LARGE);
    want = cJSON_Parse("{\"reducedMbsServArea\":{\"ncgiList\":[{\"tai\":" TEST_TAI("000001") ",\"cellList\":[]}]},"
            "\"reducedMbsServAreas\":[{\"ncgiList\":[{\"tai\":" TEST_TAI("000003") ",\"cellList\":[]}]}]}");
    CHECK(reduced && cJSON_Compare(reduced, want, 1));
    cJSON_Delete(want);
    cJSON_Delete(reduced);
    reduced = NULL;
    cJSON_Delete(area);

    /* an area of the external form is reduced in the external form: Geneva is TAC 1 and served by X, Vaud is TAC 2 and served by Y */
    {
        static const unsigned x_tacs[] = { 1 }, y_tacs[] = { 2 };
        ogs_sbi_nf_instance_t *x = test_mb_smf(x_tacs, 1, 0, 0), *y = test_mb_smf(y_tacs, 1, 0, 0), *xy[] = { x, y };

        area = cJSON_Parse("{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"VD\"},{\"country\":\"CH\",\"A1\":\"GE\"}]}");
        CHECK(nef_area_select_mb_smf(area, xy, 2, &selected, &reduced) == NEF_AREA_TOO_LARGE);
        want = cJSON_Parse("{\"reducedExtMbsServArea\":{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"}]},"
                "\"reducedExtMbsServAreas\":[{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"VD\"}]}]}");
        CHECK(reduced && cJSON_Compare(reduced, want, 1));
        cJSON_Delete(want);
        cJSON_Delete(reduced);
        cJSON_Delete(area);
        ogs_sbi_nf_instance_remove(x);
        ogs_sbi_nf_instance_remove(y);
    }

    /* the answer for an area no MB-SMF serves has the cause and no reduced area */
    text = nef_area_problem(NEF_AREA_NOT_SUPPORTED, NULL);
    CHECK(text != NULL);
    body = text ? cJSON_Parse(text) : NULL;
    CHECK_STR("MBS_SERVICE_AREA_NOT_SUPPORTED", cJSON_GetObjectItemCaseSensitive(body, "cause") ? cJSON_GetObjectItemCaseSensitive(body, "cause")->valuestring : NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(body, "reducedMbsServArea") == NULL);
    cJSON_Delete(body);
    cJSON_free(text);
    CHECK(nef_area_problem(NEF_AREA_COVERED, NULL) == NULL);

    ogs_sbi_nf_instance_remove(a);
    ogs_sbi_nf_instance_remove(b);
}

/*
 * Cases 316c3dd4a086, ef825b833bfa and 9f3550d7c50e: the MB-SMF has no notification of the expiry of a TMGI, so the NEF watches the
 * expiry time the MB-SMF returned and notifies the AF that gave a notification URI; a refresh moves the TMGIs it names to the new
 * time, a deallocation ends the watch.
 * TS 29.522 V19.7.0 clause 4.4.29.2.4: “This procedure is used by the NEF to notify an already subscribed AF of timer expiry for previously allocated MBS TMGI(s).”
 */
static void test_tmgi_expiry_tracking(void)
{
    ogs_time_t now = ogs_time_now();
    char *later = ogs_sbi_gmtime_string(now + ogs_time_from_sec(60));
    char *text = NULL;
    cJSON *x = cJSON_Parse("{\"mbsServiceId\":\"AB0001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}");
    cJSON *y = cJSON_Parse("{\"mbsServiceId\":\"AB0002\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}");
    cJSON *z = cJSON_Parse("{\"mbsServiceId\":\"AB0003\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}");
    cJSON *list = cJSON_CreateArray(), *got = NULL, *want = NULL;
    nef_res_t *a, *b;
    ogs_time_t delay;

    CHECK(later != NULL);
    cJSON_AddItemToArray(list, cJSON_Duplicate(x, 1));
    cJSON_AddItemToArray(list, cJSON_Duplicate(y, 1));
    a = nef_tmgi_track("http://af/n", list, later);
    CHECK(a != NULL);
    CHECK(nef_res_count(NEF_RES_TMGI_ALLOC) == 1);

    /* the refresh of x, with no URI of its own, keeps the URI of the AF; y stays with the first record */
    cJSON_Delete(list);
    list = cJSON_CreateArray();
    cJSON_AddItemToArray(list, cJSON_Duplicate(x, 1));
    b = nef_tmgi_track(NULL, list, later);
    CHECK(b != NULL && b != a);
    CHECK(nef_res_count(NEF_RES_TMGI_ALLOC) == 2);
    CHECK(b && b->af_notif_uri && !strcmp(b->af_notif_uri, "http://af/n"));
    text = a ? nef_tmgi_expiry_notif(a) : NULL;
    got = text ? cJSON_Parse(text) : NULL;
    want = cJSON_CreateObject();
    cJSON_AddItemToObject(want, "tmgis", cJSON_CreateArray());
    cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(want, "tmgis"), cJSON_Duplicate(y, 1));
    CHECK(got && cJSON_Compare(got, want, 1));
    cJSON_Delete(got);
    cJSON_Delete(want);
    if (text)
        cJSON_free(text);

    /* a TMGI nobody asked a notification for is not watched */
    cJSON_Delete(list);
    list = cJSON_CreateArray();
    cJSON_AddItemToArray(list, cJSON_Duplicate(z, 1));
    CHECK(nef_tmgi_track(NULL, list, later) == NULL);
    CHECK(nef_res_count(NEF_RES_TMGI_ALLOC) == 2);

    /* the deallocation of y ends the first record, that of x the second */
    cJSON_Delete(list);
    list = cJSON_CreateArray();
    cJSON_AddItemToArray(list, cJSON_Duplicate(y, 1));
    nef_tmgi_untrack(list);
    CHECK(nef_res_count(NEF_RES_TMGI_ALLOC) == 1);
    cJSON_Delete(list);
    list = cJSON_CreateArray();
    cJSON_AddItemToArray(list, cJSON_Duplicate(x, 1));
    nef_tmgi_untrack(list);
    CHECK(nef_res_count(NEF_RES_TMGI_ALLOC) == 0);

    delay = nef_tmgi_expiry_delay(later, now);
    CHECK(delay > ogs_time_from_sec(58) && delay <= ogs_time_from_sec(61));
    CHECK(nef_tmgi_expiry_delay("2001-01-01T00:00:00Z", now) == 0);
    CHECK(nef_tmgi_expiry_delay("not a time", now) < 0);

    cJSON_Delete(list);
    cJSON_Delete(x);
    cJSON_Delete(y);
    cJSON_Delete(z);
    ogs_free(later);
    nef_res_remove_all();
}

static void test_tmgi_expiry_timer(void)
{
    cJSON *x = cJSON_Parse("{\"mbsServiceId\":\"AB0001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}");
    cJSON *list = cJSON_CreateArray();
    nef_res_t *rec;
    ogs_event_t *e = NULL;
    ogs_pool_id_t id = 0;

    /* a time that has passed is the notification of the AF at once: the timer queues the event that ends the record */
    cJSON_AddItemToArray(list, x);
    rec = nef_tmgi_track("http://127.77.0.99:9/n", list, "2001-01-01T00:00:00Z");
    CHECK(rec != NULL);
    id = rec ? rec->id : 0;
    ogs_msleep(20);
    ogs_timer_mgr_expire(ogs_app()->timer_mgr);
    CHECK(ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK && e != NULL);
    CHECK(e && e->id == NEF_EVT_TMGI_EXPIRY);
    CHECK(e && OGS_POINTER_TO_UINT(e->sbi.data) == id);
    CHECK(nef_res_find_by_id(id) == rec);
    if (rec)
        nef_tmgi_expired(rec);
    CHECK(nef_res_find_by_id(id) == NULL);
    CHECK(nef_res_count(NEF_RES_TMGI_ALLOC) == 0);
    if (e)
        ogs_event_free(e);
    cJSON_Delete(list);
    nef_res_remove_all();
}

static cJSON *parsed(const char *text)
{
    return text ? cJSON_Parse(text) : NULL;
}

/* whether the JSON text \p got is the document \p want */
static bool json_is(char *got, const char *want)
{
    cJSON *a = parsed(got), *b = parsed(want);
    bool same = a && b && cJSON_Compare(a, b, 1);

    cJSON_Delete(a);
    cJSON_Delete(b);
    if (got)
        cJSON_free(got);

    return same;
}

/*
 * The Associated Session ID and the NR RedCap UE information of a broadcast session are the AF's to give when it supports the feature
 * 5MBS2; they go to the MB-SMF in the MbsSession, with the features of the Nmbsmf_MBSSession API that carry them (MOCNS for the
 * associated session, REDCAP for the RedCap information). An AF that did not negotiate the feature does not send them, and what it
 * sent anyway is not passed on.
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “within the "associatedSessionId" attribute, the Associated Session ID; and”
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “within the "nrRedCapUeInfo" attribute, the NR RedCap UE Information.”
 * TS 29.532 V19.3.0 clause 6.2.8: “The NF service consumer may use the feature for selecting an MB-SMF supporting the NrRedCapUeInfo (as defined in 3GPP TS 29.571 [18]) and communicating the same to the NG-RAN.”
 */
static void test_session_5mbs2(void)
{
    cJSON *af;

    af = cJSON_Parse("{\"afId\":\"af\",\"suppFeat\":\"1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"associatedSessionId\":{\"a\":1},\"nrRedCapUeInfo\":\"NR_REDCAP_UE_ONLY\"}}");
    CHECK(json_is(nef_session_build_create(af, NULL, NULL, NULL),
            "{\"supportedFeatures\":\"3\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"associatedSessionId\":{\"a\":1},\"nrRedCapUeInfo\":\"NR_REDCAP_UE_ONLY\"}}"));
    cJSON_Delete(af);

    /* only the RedCap information: only the feature that carries it */
    af = cJSON_Parse("{\"afId\":\"af\",\"suppFeat\":\"3\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"nrRedCapUeInfo\":\"NON_REDCAP_UE_ONLY\"}}");
    CHECK(json_is(nef_session_build_create(af, NULL, NULL, NULL),
            "{\"supportedFeatures\":\"2\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"nrRedCapUeInfo\":\"NON_REDCAP_UE_ONLY\"}}"));
    cJSON_Delete(af);

    af = cJSON_Parse("{\"afId\":\"af\",\"suppFeat\":\"1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"associatedSessionId\":{\"a\":1}}}");
    CHECK(json_is(nef_session_build_create(af, NULL, NULL, NULL),
            "{\"supportedFeatures\":\"1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"associatedSessionId\":{\"a\":1}}}"));
    cJSON_Delete(af);

    /* the feature not negotiated (no suppFeat, or one without it): the attributes are not passed on, no feature is named */
    af = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"associatedSessionId\":{\"a\":1},\"nrRedCapUeInfo\":\"NR_REDCAP_UE_ONLY\"}}");
    CHECK(json_is(nef_session_build_create(af, NULL, NULL, NULL),
            "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true}}"));
    cJSON_Delete(af);
    af = cJSON_Parse("{\"afId\":\"af\",\"suppFeat\":\"2\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"nrRedCapUeInfo\":\"NR_REDCAP_UE_ONLY\"}}");
    CHECK(json_is(nef_session_build_create(af, NULL, NULL, NULL),
            "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true}}"));
    cJSON_Delete(af);

    /* the answer to the AF has them only where the feature was negotiated */
    {
        const char *rsp = "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgi\":{\"mbsServiceId\":\"000001\"},"
                "\"associatedSessionId\":{\"a\":1},\"nrRedCapUeInfo\":\"NR_REDCAP_UE_ONLY\"}}";

        CHECK(json_is(nef_session_af_create_rsp(rsp, NEF_SESSION_FEAT_5MBS2, true, NULL, NULL, NULL),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgi\":{\"mbsServiceId\":\"000001\"},"
                "\"associatedSessionId\":{\"a\":1},\"nrRedCapUeInfo\":\"NR_REDCAP_UE_ONLY\"},\"suppFeat\":\"1\"}"));
        CHECK(json_is(nef_session_af_create_rsp(rsp, 0, false, NULL, NULL, NULL),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgi\":{\"mbsServiceId\":\"000001\"}}}"));
    }
}

/*
 * The resources of the MBSSession API are the MBS sessions collection, its individual resources, and under the same
 * collection the subscriptions.
 * TS 29.522 V19.7.0 clause 5.20.2.5.2: “Resource URI: {apiRoot}/3gpp-mbs-session/v1/mbs-sessions/subscriptions/{subscriptionId}”
 */
static void test_session_route(void)
{
    CHECK(nef_session_route("mbs-sessions", NULL, NULL) == NEF_SESSION_ROUTE_SESSIONS);
    CHECK(nef_session_route("mbs-sessions", "5e6f", NULL) == NEF_SESSION_ROUTE_SESSION);
    CHECK(nef_session_route("mbs-sessions", "subscriptions", NULL) == NEF_SESSION_ROUTE_SUBSCS);
    CHECK(nef_session_route("mbs-sessions", "subscriptions", "7a") == NEF_SESSION_ROUTE_SUBSC);
    CHECK(nef_session_route("mbs-sessions", "5e6f", "x") == NEF_SESSION_ROUTE_NONE);
    CHECK(nef_session_route("mbs-pp", NULL, NULL) == NEF_SESSION_ROUTE_PP);
    CHECK(nef_session_route("mbs-pp", "9", NULL) == NEF_SESSION_ROUTE_PP);
    CHECK(nef_session_route("sessions", NULL, NULL) == NEF_SESSION_ROUTE_NONE);
    CHECK(nef_session_route(NULL, NULL, NULL) == NEF_SESSION_ROUTE_NONE);
}

/*
 * The creation request of an AF names the AF and describes the session.
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “within the "afId" attribute, the identifier of the AF that is sending the request; and”
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “within the "mbsSession" attribute, the characteristics of the MBS session that is to be created.”
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “within the "serviceType" attribute, the MBS service type (i.e. multicast or broadcast);”
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “within the "tmgiAllocReq" attribute, the TMGI allocation request indication, if the "mbsSessionId" attribute is either absent or does not contain a TMGI; and”
 */
static void test_session_checks(void)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc;

    doc = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"mbsSessionId\":{\"ssm\":{}}}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("afId", detail);
    CHECK_STR("MANDATORY_IE_MISSING", cause);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":1,\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("afId", detail);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\"}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("mbsSession", detail);
    CHECK_STR("MANDATORY_IE_MISSING", cause);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":[]}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"tmgiAllocReq\":true}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("mbsSession.serviceType", detail);
    cJSON_Delete(doc);

    /* an identifier or the request to allocate one: the MbsSession type has it as anyOf */
    doc = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("mbsSession.mbsSessionId", detail);
    CHECK_STR("MANDATORY_IE_MISSING", cause);
    cJSON_Delete(doc);

    /* a service area that is of no form is incorrect (the areas of each form are checked in test_966ec8456d24_session_area_910069203cdd) */
    doc = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"extMbsServiceArea\":{}}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("mbsSession.extMbsServiceArea", detail);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);
    cJSON_Delete(doc);

    /* the attributes of the feature 5MBS2 are the AF's to send: relayed when it negotiated the feature, dropped when it did not */
    doc = cJSON_Parse("{\"afId\":\"af\",\"suppFeat\":\"1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"associatedSessionId\":\"a\",\"nrRedCapUeInfo\":\"NR_REDCAP_UE_ONLY\"}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);

    /*
     * A status subscription of the creation request needs the notification URI to send the reports to.
     * TS 29.522 V19.7.0 clause 4.4.29.3.2: “within the "mbsSessionSubsc" attribute, the parameters to request the creation of a subscription to MBS session status event(s) reporting;”
     */
    doc = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"mbsSessionSubsc\":{\"eventList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}]}}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("mbsSession.mbsSessionSubsc.notifyUri", detail);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"mbsSessionSubsc\":{\"eventList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}],\"notifyUri\":\"http://af/n\"}}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);

    /*
     * The subscription request of the AF is the MbsSessionSubsc data structure.
     * TS 29.522 V19.7.0 clause 4.4.29.3.5: “with the request body including the MbsSessionSubsc data structure.”
     */
    doc = cJSON_Parse("{\"afId\":\"af\",\"subscription\":{\"mbsSessionId\":{\"tmgi\":{}},\"eventList\":[{}],\"notifyUri\":\"http://af/n\"}}");
    CHECK(nef_session_check_subsc(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"subscription\":{\"mbsSessionId\":{},\"eventList\":[{}],\"notifyUri\":\"http://af/n\"}}");
    CHECK(nef_session_check_subsc(doc, &detail, &cause) == 400);
    CHECK_STR("afId", detail);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\"}");
    CHECK(nef_session_check_subsc(doc, &detail, &cause) == 400);
    CHECK_STR("subscription", detail);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\",\"subscription\":{\"mbsSessionId\":{},\"notifyUri\":\"http://af/n\"}}");
    CHECK(nef_session_check_subsc(doc, &detail, &cause) == 400);
    CHECK_STR("subscription.eventList", detail);
    cJSON_Delete(doc);

    doc = cJSON_Parse("{\"afId\":\"af\",\"subscription\":{\"mbsSessionId\":{},\"eventList\":[{}]}}");
    CHECK(nef_session_check_subsc(doc, &detail, &cause) == 400);
    CHECK_STR("subscription.notifyUri", detail);
    cJSON_Delete(doc);

    /* the identifier of the session is required except in a creation request (TS 29.571 V19.8.0 table 5.9.4.7-1) */
    doc = cJSON_Parse("{\"afId\":\"af\",\"subscription\":{\"eventList\":[{}],\"notifyUri\":\"http://af/n\"}}");
    CHECK(nef_session_check_subsc(doc, &detail, &cause) == 400);
    CHECK_STR("subscription.mbsSessionId", detail);
    cJSON_Delete(doc);
}

/*
 * The features the NEF offers in the MBSSession API are negotiated with those of the AF.
 * TS 29.522 V19.7.0 clause 5.20.6: “This feature indicates the support of the MBS Service Area reduction functionality.”
 */
static void test_f3e1eccdf2f7_session_features(void)
{
    CHECK(nef_session_negotiate(NULL) == 0);
    CHECK(nef_session_negotiate("0") == 0);
    CHECK(nef_session_negotiate("1") == NEF_SESSION_FEAT_5MBS2);
    CHECK(nef_session_negotiate("2") == NEF_SESSION_FEAT_REDUCED_MBS_SERV_AREA);
    CHECK(nef_session_negotiate("3") == (NEF_SESSION_FEAT_5MBS2 | NEF_SESSION_FEAT_REDUCED_MBS_SERV_AREA));
    /* the third feature (the MTC provider) is of the parameters provisioning, which the NEF does not serve */
    CHECK(nef_session_negotiate("7") == (NEF_SESSION_FEAT_5MBS2 | NEF_SESSION_FEAT_REDUCED_MBS_SERV_AREA));
    CHECK(nef_session_negotiate("4") == 0);
    CHECK(nef_session_negotiate("zz") == 0);
}

static const char *const gm_request =
    "{\"afId\":\"af-1\",\"extGroupId\":\"extgid-1@example.com\",\"payload\":\"aGVsbG8=\","
    "\"mbsServArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]},"
    "\"startTime\":\"2030-01-01T10:00:00Z\",\"endTime\":\"2030-01-01T11:00:00Z\",\"notifUri\":\"http://af.example/n\"}";

/*
 * The MBSGroupMsgDelivery API is served at {apiRoot}/3gpp-mbs-group-msg/v1 with the collection of deliveries and the individual one.
 * TS 29.522 V19.7.0 clause 5.29.1: “"apiName" shall be set to "3gpp-mbs-group-msg".”
 * TS 29.522 V19.7.0 clause 5.29.2.3.2: “Resource URI: {apiRoot}/3gpp-mbs-group-msg/v1/deliveries/{delRef}”
 */
static void test_groupmsg_route(void)
{
    CHECK_STR("3gpp-mbs-group-msg", NEF_API_NAME_MBS_GROUP_MSG);
    CHECK(nef_uri_is_northbound("/3gpp-mbs-group-msg/v1/deliveries"));
    CHECK(nef_gm_route("deliveries", NULL, NULL) == NEF_GM_ROUTE_DELIVERIES);
    CHECK(nef_gm_route("deliveries", "abc", NULL) == NEF_GM_ROUTE_DELIVERY);
    CHECK(nef_gm_route("deliveries", "abc", "x") == NEF_GM_ROUTE_NONE);
    CHECK(nef_gm_route("other", NULL, NULL) == NEF_GM_ROUTE_NONE);
    CHECK(nef_gm_route(NULL, NULL, NULL) == NEF_GM_ROUTE_NONE);
}

/*
 * A delivery has the attributes of MbsGroupMsgDel that are mandatory, and a service area of one of the two forms; a geographical
 * or civic area is checked when the NEF translates it, and the 5MBS2 information of RedCap UEs is not served yet.
 * TS 29.522 V19.7.0 clause 5.29.5.2.3: “Contains the notification URI via which the AF desires to receive notifications on the status of this MBS Group Message Delivery.”
 */
static void test_groupmsg_checks(void)
{
    const char *detail = NULL, *cause = NULL;
    static const char *const required[] = { "extGroupId", "payload", "mbsServArea", "startTime", "endTime", "notifUri", NULL };
    cJSON *doc = cJSON_Parse(gm_request);
    int i;

    CHECK(nef_gm_check_create(doc, &detail, &cause) == 0);
    for (i = 0; required[i]; i++) {
        cJSON *copy = cJSON_Duplicate(doc, 1);

        cJSON_DeleteItemFromObjectCaseSensitive(copy, required[i]);
        CHECK(nef_gm_check_create(copy, &detail, &cause) == 400);
        CHECK_STR(required[i], detail);
        CHECK_STR("MANDATORY_IE_MISSING", cause);
        cJSON_Delete(copy);
    }
    cJSON_Delete(doc);

    doc = cJSON_Parse("[]");
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 400);
    cJSON_Delete(doc);

    /* the types */
    doc = cJSON_Parse(gm_request);
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "payload", cJSON_CreateString("not base64!"));
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("payload", detail);
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "payload", cJSON_CreateString("aGVsbG8="));
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "startTime", cJSON_CreateString("tomorrow"));
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("startTime", detail);
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "startTime", cJSON_CreateString("2030-01-01T10:00:00Z"));
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "mbsServArea", cJSON_Parse("{}"));
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("mbsServArea", detail);
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "mbsServArea", cJSON_Parse("{\"taiList\":[],\"geographicAreaList\":[]}"));
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 400);
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "mbsServArea", cJSON_Parse("{\"geographicAreaList\":[{}]}"));
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 0);
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "mbsServArea", cJSON_Parse("{\"ncgiList\":[{}]}"));
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 0);
    cJSON_AddStringToObject(doc, "nrRedCapUeInfo", "NR_REDCAP_UE_ONLY");
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 0);
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "nrRedCapUeInfo", cJSON_CreateNumber(1));
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("nrRedCapUeInfo", detail);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);
    cJSON_Delete(doc);

    /* a modification names what changes, and removes nothing */
    doc = cJSON_Parse("{\"endTime\":\"2030-01-01T12:00:00Z\",\"notifUri\":\"http://af.example/n2\"}");
    CHECK(nef_gm_check_patch(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"endTime\":null}");
    CHECK(nef_gm_check_patch(doc, &detail, &cause) == 400);
    CHECK_STR("endTime", detail);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"payload\":\"%%%\"}");
    CHECK(nef_gm_check_patch(doc, &detail, &cause) == 400);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"mbsServArea\":{\"civicAddressList\":[{}]}}");
    CHECK(nef_gm_check_patch(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);
}

/*
 * The representation of a delivery is what the AF sent less what only the NEF sets; the AF is not the source of the delivery
 * status, and the AF identifier is in creation requests only. The API has no feature.
 * TS 29.522 V19.7.0 clause 5.29.5.2.3: “Contains the identifier of the AF that is sending the request. This attribute shall be present only in MBS Group Message Delivery creation requests.”
 */
static void test_groupmsg_representation(void)
{
    cJSON *af = cJSON_Parse(gm_request), *rep = NULL;
    char *stored = NULL, *text = NULL;

    cJSON_AddBoolToObject(af, "delStatus", true);
    cJSON_AddStringToObject(af, "suppFeat", "7");
    stored = nef_gm_stored(af);
    rep = cJSON_Parse(stored);
    CHECK(cJSON_GetObjectItemCaseSensitive(rep, "afId") == NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(rep, "delStatus") == NULL);
    CHECK_STR("0", cJSON_GetObjectItemCaseSensitive(rep, "suppFeat")->valuestring);
    CHECK_STR("aGVsbG8=", cJSON_GetObjectItemCaseSensitive(rep, "payload")->valuestring);
    cJSON_Delete(rep);
    cJSON_Delete(af);

    /* the announcement of the MBS User Service the MBSF returned goes to the AF */
    text = nef_gm_af_representation(stored, "{\"mbsUserServId\":\"x\",\"mbsUserServiceAnmt\":{\"name\":\"a\"}}");
    rep = cJSON_Parse(text);
    CHECK_STR("a", cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(rep, "mbsUserServAnmt"), "name")->valuestring);
    cJSON_Delete(rep);
    cJSON_free(text);
    text = nef_gm_af_representation(stored, NULL);
    rep = cJSON_Parse(text);
    CHECK(cJSON_GetObjectItemCaseSensitive(rep, "mbsUserServAnmt") == NULL);
    cJSON_Delete(rep);
    cJSON_free(text);
    cJSON_free(stored);
}

/*
 * What the NEF provisions at the MBSF: a broadcast MBS User Service named by the group, and an ingest session with one distribution
 * session of the Object Distribution Method, a pull of the object the NEF serves, the service area of the request, and the start and
 * the end of the delivery as its active period.
 * TS 29.522 V19.7.0 clause 4.4.29.7.2: “the NEF may trigger MBS User Service and MBS User Data Ingest Session provisioning towards the MBSF using the Object Distribution Method, as specified 3GPP TS 29.580 [66] (see also 3GPP TS 26.502 [65]); and”
 * TS 23.247 V19.3.0 clause 7.5.1: “The NEF performs Application Service Provisioning by invoking Nmbsf_MBSUserService_Create and Nmbsf_MBSUserDataIngestSession_Create towards the MBSF using Object Distribution Method as specified in TS 26.502 [18].”
 * TS 29.581 V19.3.0 clause 6.1.6.3.4: “Each object ingested by the MBSTF is distributed once”
 */
static void test_groupmsg_provisioning(void)
{
    const nef_group_msg_conf_t *conf = &nef_self()->group_msg;
    cJSON *af = cJSON_Parse(gm_request), *doc = NULL, *info = NULL, *obj = NULL;
    char *stored = nef_gm_stored(af), *text = NULL, *base = NULL;

    CHECK(nef_group_msg_configured());
    CHECK(conf->num_ann_modes == 1);

    text = nef_gm_build_user_service(conf, "extgid-1@example.com");
    doc = cJSON_Parse(text);
    CHECK_STR("urn:example:group:extgid-1@example.com",
            cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(doc, "extServiceIds"), 0)->valuestring);
    CHECK_STR("BROADCAST", cJSON_GetObjectItemCaseSensitive(doc, "servType")->valuestring);
    CHECK_STR("urn:example:class", cJSON_GetObjectItemCaseSensitive(doc, "servClass")->valuestring);
    CHECK_STR("PASSED_BACK", cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(doc, "servAnnModes"), 0)->valuestring);
    info = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(doc, "servNameDescs"), 0);
    CHECK_STR("en", cJSON_GetObjectItemCaseSensitive(info, "language")->valuestring);
    CHECK_STR("Group messages", cJSON_GetObjectItemCaseSensitive(info, "servName")->valuestring);
    cJSON_Delete(doc);
    cJSON_free(text);

    base = nef_gm_object_base(conf);
    CHECK_STR("http://127.77.0.17:7778/nnef-object/v1/", base);
    text = nef_gm_build_ingest(conf, "us-1", stored, base, "del-1");
    doc = cJSON_Parse(text);
    CHECK_STR("us-1", cJSON_GetObjectItemCaseSensitive(doc, "mbsUserServId")->valuestring);
    info = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsDisSessInfos"), nef_gm_dist_key());
    CHECK(info != NULL);
    CHECK_STR("OBJECT", cJSON_GetObjectItemCaseSensitive(info, "distrMethod")->valuestring);
    CHECK_STR("1 Mbps", cJSON_GetObjectItemCaseSensitive(info, "maxContBitRate")->valuestring);
    obj = cJSON_GetObjectItemCaseSensitive(info, "objDistrInfo");
    CHECK_STR("SINGLE", cJSON_GetObjectItemCaseSensitive(obj, "operatingMode")->valuestring);
    CHECK_STR("PULL", cJSON_GetObjectItemCaseSensitive(obj, "objAcqMethod")->valuestring);
    CHECK_STR("del-1", cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(obj, "objAcqIds"), 0)->valuestring);
    CHECK_STR(base, cJSON_GetObjectItemCaseSensitive(obj, "objIngUri")->valuestring);
    CHECK(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(info, "tgtServAreas"), "taiList") != NULL);
    obj = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(doc, "actPeriods"), 0);
    CHECK_STR("2030-01-01T10:00:00Z", cJSON_GetObjectItemCaseSensitive(obj, "startTime")->valuestring);
    CHECK_STR("2030-01-01T11:00:00Z", cJSON_GetObjectItemCaseSensitive(obj, "stopTime")->valuestring);
    cJSON_Delete(doc);
    cJSON_free(text);
    ogs_free(base);

    /* the status events of the ingest session are subscribed with the callback of the NEF */
    text = nef_gm_build_status_subsc("ing-1", "dist-1", "http://nef/cb/1");
    doc = cJSON_Parse(text);
    CHECK_STR("ing-1", cJSON_GetObjectItemCaseSensitive(doc, "mbsIngSessionId")->valuestring);
    CHECK_STR("http://nef/cb/1", cJSON_GetObjectItemCaseSensitive(doc, "notifUri")->valuestring);
    /* the failures, the end of the session, and (case 625f06dc9bed) its establishment, which the creation of a delivery that starts now waits for */
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(doc, "eventSubscs")) == 6);
    CHECK_STR("USER_DATA_ING_SESS_STARTED",
            cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(doc, "eventSubscs"), 5), "statusEvent")->valuestring);
    CHECK_STR("DIST_SESS_SERV_MNGT_FAILURE",
            cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(doc, "eventSubscs"), 0), "statusEvent")->valuestring);
    CHECK_STR("dist-1",
            cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(doc, "eventSubscs"), 0), "mbsDistSessionId")->valuestring);
    cJSON_Delete(doc);
    cJSON_free(text);
    text = nef_gm_build_status_subsc("ing-1", NULL, "http://nef/cb/1");
    doc = cJSON_Parse(text);
    CHECK(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(doc, "eventSubscs"), 0), "mbsDistSessionId") == NULL);
    cJSON_Delete(doc);
    cJSON_free(text);

    cJSON_free(stored);
    cJSON_Delete(af);
}

/*
 * A modification of the times or of the service area goes to the MBSF as a patch of the ingest session; one of the payload, of the
 * notification URI alone has nothing for the MBSF. A service area replaces the former as a whole.
 * TS 29.522 V19.7.0 clause 4.4.29.7.3: “if the AF provides an updated MBS Service Area and it is in the form of geographical area(s) or civic address(es), the NEF shall translate this information into a list of TAI(s) and/or a list of cell ID(s) before sending the updated MBS Service Area information as part of MBS User Data Ingest Session modification towards the MBSF.”
 */
static void test_groupmsg_update(void)
{
    cJSON *af = cJSON_Parse(gm_request), *patch = NULL, *doc = NULL, *period = NULL;
    char *stored = nef_gm_stored(af), *text = NULL;

    patch = cJSON_Parse("{\"payload\":\"d29ybGQ=\",\"notifUri\":\"http://af.example/n2\"}");
    CHECK(nef_gm_build_ingest_patch(&nef_self()->group_msg, patch, stored) == NULL);
    cJSON_Delete(patch);

    patch = cJSON_Parse("{\"endTime\":\"2030-01-01T12:00:00Z\"}");
    text = nef_gm_build_ingest_patch(&nef_self()->group_msg, patch, stored);
    CHECK(text != NULL);
    doc = cJSON_Parse(text);
    period = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(doc, "actPeriods"), 0);
    CHECK_STR("2030-01-01T10:00:00Z", cJSON_GetObjectItemCaseSensitive(period, "startTime")->valuestring);
    CHECK_STR("2030-01-01T12:00:00Z", cJSON_GetObjectItemCaseSensitive(period, "stopTime")->valuestring);
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "mbsDisSessInfos") == NULL);
    cJSON_Delete(doc);
    cJSON_free(text);
    cJSON_Delete(patch);

    patch = cJSON_Parse("{\"mbsServArea\":{\"ncgiList\":[{}]}}");
    text = nef_gm_build_ingest_patch(&nef_self()->group_msg, patch, stored);
    doc = cJSON_Parse(text);
    period = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsDisSessInfos"),
                nef_gm_dist_key()), "tgtServAreas");
    CHECK(cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(period, "ncgiList")));
    CHECK(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(period, "taiList")));
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "actPeriods") == NULL);
    cJSON_Delete(doc);
    cJSON_free(text);
    cJSON_Delete(patch);

    cJSON_free(stored);
    cJSON_Delete(af);
}

/*
 * Cases 538d61aac182 and 39fdac2b6ff2: the map entry of a distribution session in the patch of the ingest session is of the data type
 * MBSDistributionSessionInfo, whose maxContBitRate and distrMethod are mandatory; the NEF does not negotiate the feature MBSPatchEnh,
 * whose data type has no mandatory member, so an entry with a change of the service area or of the NR RedCap UE information also
 * carries the two members, as they were provisioned (a patch of the times has no entry).
 * TS 29.580 V19.6.0 clause 6.2.6.2.4: “Contains the requested modifications/additions/removals to the set of MBS Distribution Session(s) composing the MBS User Data Ingest Session.”
 * TS 29.580 V19.6.0 clause 6.2.6.2.3: “Represents the maximum bit rate for content distribution in this MBS Distribution Session.”
 * TS 29.580 V19.6.0 clause 6.2.6.2.3: “Represents the distribution method for this MBS Distribution Session.”
 */
static void test_groupmsg_patch_mandatory_members_538d61aac182(void)
{
    const nef_group_msg_conf_t *conf = &nef_self()->group_msg;
    cJSON *af = cJSON_Parse(gm_request), *patch = NULL, *doc = NULL, *info = NULL;
    char *stored = nef_gm_stored(af), *text = NULL;
    static const char *const changes[] = {
        "{\"mbsServArea\":{\"ncgiList\":[{}]}}",
        "{\"nrRedCapUeInfo\":\"NON_REDCAP_UE_ONLY\"}",
        "{\"nrRedCapUeInfo\":\"NR_REDCAP_UE_ONLY\",\"mbsServArea\":{\"ncgiList\":[{}]}}",
    };
    size_t i;

    for (i = 0; i < sizeof(changes) / sizeof(changes[0]); i++) {
        patch = cJSON_Parse(changes[i]);
        text = nef_gm_build_ingest_patch(conf, patch, stored);
        CHECK(text != NULL);
        doc = text ? cJSON_Parse(text) : NULL;
        info = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsDisSessInfos"), nef_gm_dist_key());
        CHECK(info != NULL);
        CHECK_STR(conf->max_bit_rate, cJSON_GetObjectItemCaseSensitive(info, "maxContBitRate") ?
                cJSON_GetObjectItemCaseSensitive(info, "maxContBitRate")->valuestring : NULL);
        CHECK_STR("OBJECT", cJSON_GetObjectItemCaseSensitive(info, "distrMethod") ?
                cJSON_GetObjectItemCaseSensitive(info, "distrMethod")->valuestring : NULL);
        cJSON_Delete(doc);
        cJSON_free(text);
        cJSON_Delete(patch);
    }

    /* the times alone are no change of the distribution session */
    patch = cJSON_Parse("{\"endTime\":\"2030-01-01T12:00:00Z\"}");
    text = nef_gm_build_ingest_patch(conf, patch, stored);
    doc = text ? cJSON_Parse(text) : NULL;
    CHECK(doc != NULL && cJSON_GetObjectItemCaseSensitive(doc, "mbsDisSessInfos") == NULL);
    cJSON_Delete(doc);
    cJSON_free(text);
    cJSON_Delete(patch);

    cJSON_free(stored);
    cJSON_Delete(af);
}

/*
 * Case 538d61aac182: the NR RedCap UE information of a delivery goes to the MBSF in the distribution session of the ingest session,
 * in the creation and in a modification, and the NEF names the feature 5MBS2 to the MBSF, which answers with the features it
 * supports; without the feature the information is not sent in a modification.
 * TS 29.580 V19.6.0 clause 6.2.6.2.3: “Contains the NR RedCap UE Information. This attribute may be present only if the parent MBS User Service is of broadcast service type.”
 * TS 29.500 V19.7.1 clause 6.6.2: “Such attributes or enumerated values shall only be sent and such procedures shall only be applied if the corresponding feature is supported.”
 */
static void test_groupmsg_redcap_538d61aac182(void)
{
    const nef_group_msg_conf_t *conf = &nef_self()->group_msg;
    cJSON *af = cJSON_Parse(gm_request), *doc = NULL, *info = NULL, *patch = NULL;
    char *stored = NULL, *text = NULL;

    /* a delivery with the information: the distribution session has it, and the feature is named */
    cJSON_AddStringToObject(af, "nrRedCapUeInfo", "NR_REDCAP_UE_ONLY");
    stored = nef_gm_stored(af);
    text = nef_gm_build_ingest(conf, "us-1", stored, "http://nef/o/", "del-1");
    doc = cJSON_Parse(text);
    info = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsDisSessInfos"), nef_gm_dist_key());
    CHECK(cJSON_GetObjectItemCaseSensitive(info, "nrRedCapUeInfo") != NULL);
    CHECK_STR("NR_REDCAP_UE_ONLY", cJSON_GetObjectItemCaseSensitive(info, "nrRedCapUeInfo") ?
            cJSON_GetObjectItemCaseSensitive(info, "nrRedCapUeInfo")->valuestring : NULL);
    CHECK_STR("1", cJSON_GetObjectItemCaseSensitive(doc, "suppFeat") ? cJSON_GetObjectItemCaseSensitive(doc, "suppFeat")->valuestring : NULL);
    cJSON_Delete(doc);
    cJSON_free(text);
    cJSON_free(stored);
    cJSON_Delete(af);

    /* a delivery without it still names the feature (a later modification may carry it) and has no information */
    af = cJSON_Parse(gm_request);
    stored = nef_gm_stored(af);
    text = nef_gm_build_ingest(conf, "us-1", stored, "http://nef/o/", "del-1");
    doc = cJSON_Parse(text);
    info = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsDisSessInfos"), nef_gm_dist_key());
    CHECK(cJSON_GetObjectItemCaseSensitive(info, "nrRedCapUeInfo") == NULL);
    CHECK_STR("1", cJSON_GetObjectItemCaseSensitive(doc, "suppFeat") ? cJSON_GetObjectItemCaseSensitive(doc, "suppFeat")->valuestring : NULL);
    cJSON_Delete(doc);
    cJSON_free(text);

    /* a modification: the information alone is a patch of the distribution session; with an area it shares the session */
    patch = cJSON_Parse("{\"nrRedCapUeInfo\":\"NON_REDCAP_UE_ONLY\"}");
    text = nef_gm_build_ingest_patch(&nef_self()->group_msg, patch, stored);
    CHECK(text != NULL);
    doc = text ? cJSON_Parse(text) : NULL;
    info = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsDisSessInfos"), nef_gm_dist_key());
    CHECK_STR("NON_REDCAP_UE_ONLY", cJSON_GetObjectItemCaseSensitive(info, "nrRedCapUeInfo") ?
            cJSON_GetObjectItemCaseSensitive(info, "nrRedCapUeInfo")->valuestring : NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(info, "tgtServAreas") == NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "actPeriods") == NULL);
    cJSON_Delete(doc);
    cJSON_free(text);
    cJSON_Delete(patch);
    patch = cJSON_Parse("{\"nrRedCapUeInfo\":\"NON_REDCAP_UE_ONLY\",\"mbsServArea\":{\"ncgiList\":[{}]}}");
    text = nef_gm_build_ingest_patch(&nef_self()->group_msg, patch, stored);
    doc = text ? cJSON_Parse(text) : NULL;
    info = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsDisSessInfos"), nef_gm_dist_key());
    CHECK(cJSON_GetObjectItemCaseSensitive(info, "nrRedCapUeInfo") != NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(info, "tgtServAreas") != NULL);
    cJSON_Delete(doc);
    cJSON_free(text);
    cJSON_Delete(patch);
    cJSON_free(stored);
    cJSON_Delete(af);

    /* the features of the MBSF are those of the suppFeat of the ingest session it answered with */
    CHECK((nef_gm_mbsf_features("{\"mbsUserServId\":\"x\",\"suppFeat\":\"1\"}") & NEF_GM_FEAT_5MBS2) != 0);
    CHECK((nef_gm_mbsf_features("{\"suppFeat\":\"1a\"}") & NEF_GM_FEAT_5MBS2) == 0);
    CHECK((nef_gm_mbsf_features("{\"suppFeat\":\"3\"}") & NEF_GM_FEAT_5MBS2) != 0);
    CHECK(nef_gm_mbsf_features("{\"suppFeat\":\"0\"}") == 0);
    CHECK(nef_gm_mbsf_features("{\"mbsUserServId\":\"x\"}") == 0);
    CHECK(nef_gm_mbsf_features("not json") == 0);
    CHECK(nef_gm_mbsf_features(NULL) == 0);
}

/*
 * Cases a1c71ecc3b38 and 625f06dc9bed: the NEF asks the MBSF for the announcement of the MBS User Service when the creation of
 * the ingest session did not return it and it can: all the distribution sessions are ESTABLISHED or ACTIVE and the PASSED_BACK mode
 * is among the announcement modes of the user service. The request is a modification of the ingest session that changes nothing (it
 * states the active period again); what the MBSF answers to it, or to a modification of the AF, is kept with the ingest session,
 * so the representation of the delivery for the AF has it.
 * TS 29.522 V19.7.0 clause 5.29.5.2.3: “This attribute shall be present in the response to an MBS Group Message Delivery Creation request and may be present in the response to an MBS Group Message Delivery Modification request.”
 * TS 29.580 V19.6.0 clause 6.2.6.2.2: “This attribute may be present only in an HTTP PUT/PATCH response to an MBS User Data Ingest Session update/modification request and only if all the constituent MBS Distribution Session(s) are in the "ESTABLISHED" or "ACTIVE" state and the "PASSED_BACK" MBS User Service Announcement mode is provisioned within the MBS User Service Announcement mode(s) supported by the parent MBS User Service instance identified by the "mbsUserServId" attribute.”
 */
static void test_groupmsg_announcement_a1c71ecc3b38(void)
{
    const nef_group_msg_conf_t *conf = &nef_self()->group_msg;
    nef_group_msg_conf_t other = *conf;
    cJSON *af = cJSON_Parse(gm_request), *doc = NULL, *period = NULL;
    char *stored = nef_gm_stored(af), *text = NULL, *merged = NULL, *rep = NULL;
    const char *established = "{\"mbsUserServId\":\"x\",\"mbsDisSessInfos\":{\"k\":{\"mbsDistSessState\":\"ESTABLISHED\"}}}";

    /* due: every distribution session ESTABLISHED or ACTIVE, PASSED_BACK provisioned, no announcement yet */
    CHECK(nef_gm_announcement_due(conf, established));
    CHECK(nef_gm_announcement_due(conf, "{\"mbsDisSessInfos\":{\"a\":{\"mbsDistSessState\":\"ACTIVE\"},\"b\":{\"mbsDistSessState\":\"ESTABLISHED\"}}}"));
    CHECK(!nef_gm_announcement_due(conf, "{\"mbsDisSessInfos\":{\"a\":{\"mbsDistSessState\":\"ACTIVE\"},\"b\":{\"mbsDistSessState\":\"INACTIVE\"}}}"));
    CHECK(!nef_gm_announcement_due(conf, "{\"mbsDisSessInfos\":{\"a\":{}}}"));
    CHECK(!nef_gm_announcement_due(conf, "{\"mbsDisSessInfos\":{}}"));
    CHECK(!nef_gm_announcement_due(conf, "{\"mbsUserServId\":\"x\"}"));
    CHECK(!nef_gm_announcement_due(conf, "{\"mbsUserServiceAnmt\":{},\"mbsDisSessInfos\":{\"k\":{\"mbsDistSessState\":\"ACTIVE\"}}}"));
    CHECK(!nef_gm_announcement_due(conf, NULL));
    other.ann_modes[0] = (char *)"VIA_MBS_5";
    CHECK(!nef_gm_announcement_due(&other, established));

    /* the request restates the active period and nothing else */
    text = nef_gm_build_announcement_request(stored);
    CHECK(text != NULL);
    doc = text ? cJSON_Parse(text) : NULL;
    period = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(doc, "actPeriods"), 0);
    CHECK_STR("2030-01-01T10:00:00Z", cJSON_GetObjectItemCaseSensitive(period, "startTime") ?
            cJSON_GetObjectItemCaseSensitive(period, "startTime")->valuestring : NULL);
    CHECK_STR("2030-01-01T11:00:00Z", cJSON_GetObjectItemCaseSensitive(period, "stopTime") ?
            cJSON_GetObjectItemCaseSensitive(period, "stopTime")->valuestring : NULL);
    CHECK(cJSON_GetArraySize(doc) == 1);
    cJSON_Delete(doc);
    cJSON_free(text);

    /* the announcement of the answer goes into the ingest session representation, and from it into the one for the AF */
    merged = nef_gm_with_announcement(established, "{\"mbsUserServId\":\"x\",\"mbsUserServiceAnmt\":{\"name\":\"a\"}}");
    CHECK(merged != NULL);
    doc = merged ? cJSON_Parse(merged) : NULL;
    CHECK(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsUserServiceAnmt"), "name") != NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsDisSessInfos"), "k") != NULL);
    cJSON_Delete(doc);
    rep = nef_gm_af_representation(stored, merged);
    doc = cJSON_Parse(rep);
    CHECK(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsUserServAnmt"), "name") != NULL);
    cJSON_Delete(doc);
    cJSON_free(rep);
    CHECK(!nef_gm_announcement_due(conf, merged));
    cJSON_free(merged);

    /* an answer without it leaves the ingest session as it was, and one that replaces an announcement is the later one */
    CHECK(nef_gm_with_announcement(established, "{\"mbsUserServId\":\"x\"}") == NULL);
    CHECK(nef_gm_with_announcement(established, "not json") == NULL);
    CHECK(nef_gm_with_announcement(established, NULL) == NULL);
    merged = nef_gm_with_announcement("{\"mbsUserServiceAnmt\":{\"name\":\"old\"}}", "{\"mbsUserServiceAnmt\":{\"name\":\"new\"}}");
    doc = merged ? cJSON_Parse(merged) : NULL;
    CHECK_STR("new", cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsUserServiceAnmt"), "name") ?
            cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsUserServiceAnmt"), "name")->valuestring : NULL);
    cJSON_Delete(doc);
    cJSON_free(merged);
    /* an ingest session of the NEF that has none yet takes it too */
    merged = nef_gm_with_announcement(NULL, "{\"mbsUserServiceAnmt\":{\"name\":\"a\"}}");
    CHECK(merged != NULL);
    cJSON_free(merged);

    cJSON_free(stored);
    cJSON_Delete(af);
}

/*
 * Case 625f06dc9bed: the MBS User Service of a delivery has the PASSED_BACK announcement mode besides the ones the operator lists,
 * since the creation response of the AF has the announcement and the MBSF passes it back only for a user service that has it.
 * TS 29.522 V19.7.0 clause 5.29.5.2.3: “This attribute shall be present in the response to an MBS Group Message Delivery Creation request and may be present in the response to an MBS Group Message Delivery Modification request.”
 * TS 29.580 V19.6.0 clause 6.2.6.2.2: “This attribute may be present only in an HTTP PUT/PATCH response to an MBS User Data Ingest Session update/modification request and only if all the constituent MBS Distribution Session(s) are in the "ESTABLISHED" or "ACTIVE" state and the "PASSED_BACK" MBS User Service Announcement mode is provisioned within the MBS User Service Announcement mode(s) supported by the parent MBS User Service instance identified by the "mbsUserServId" attribute.”
 */
static void test_625f06dc9bed_passed_back_is_provisioned_besides_the_modes_of_the_operator(void)
{
    nef_group_msg_conf_t other = nef_self()->group_msg;
    cJSON *doc = NULL, *modes = NULL;
    char *text = NULL;
    int i;

    for (i = 0; i < NEF_GROUP_MSG_MAX_ANN_MODES; i++)
        other.ann_modes[i] = NULL;
    other.ann_modes[0] = (char *)"VIA_MBS_5";
    other.num_ann_modes = 1;
    CHECK(nef_group_msg_conf_add_passed_back(&other));
    CHECK(other.num_ann_modes == 2);
    CHECK_STR("VIA_MBS_5", other.ann_modes[0]);
    CHECK_STR("PASSED_BACK", other.ann_modes[1]);
    CHECK(nef_gm_announcement_due(&other, "{\"mbsDisSessInfos\":{\"k\":{\"mbsDistSessState\":\"ESTABLISHED\"}}}"));
    text = nef_gm_build_user_service(&other, "extgid-1@example.com");
    doc = cJSON_Parse(text);
    modes = cJSON_GetObjectItemCaseSensitive(doc, "servAnnModes");
    CHECK(cJSON_GetArraySize(modes) == 2);
    CHECK_STR("PASSED_BACK", cJSON_GetArrayItem(modes, 1)->valuestring);
    cJSON_Delete(doc);
    cJSON_free(text);

    /* the mode that is there stays one, and a list that is full has no room for it */
    CHECK(nef_group_msg_conf_add_passed_back(&other));
    CHECK(other.num_ann_modes == 2);
    ogs_free(other.ann_modes[1]);
    other.ann_modes[1] = NULL;
    other.num_ann_modes = NEF_GROUP_MSG_MAX_ANN_MODES;
    for (i = 1; i < NEF_GROUP_MSG_MAX_ANN_MODES; i++)
        other.ann_modes[i] = (char *)"VIA_MBS_5";
    CHECK(!nef_group_msg_conf_add_passed_back(&other));
}

/*
 * Case 625f06dc9bed: the creation of a delivery waits for the MBSF to establish it only when the start time of the delivery is not
 * after the present (the MBSF then establishes it at once), the distribution sessions are not ESTABLISHED yet, the MBSF has not
 * announced, PASSED_BACK is provisioned, and the wait the operator allows is not 0.
 * TS 26.502 V19.6.0 clause 4.6.1: “2. Shortly before the provisioned start date–time of the parent MBS User Data Ingest Session (or immediately if the start date–time is in the past at the point of provisioning) the MBS Distribution Session shall transition into the ESTABLISHED state.”
 */
static void test_625f06dc9bed_the_wait_is_for_a_delivery_that_starts_now_and_is_not_established(void)
{
    nef_group_msg_conf_t conf = nef_self()->group_msg, none = nef_self()->group_msg;
    cJSON *af = cJSON_Parse(gm_request);
    char *stored = nef_gm_stored(af);
    const char *inactive = "{\"mbsDisSessInfos\":{\"k\":{\"mbsDistSessState\":\"INACTIVE\"}}}";
    ogs_time_t before_start, after_start;

    CHECK(ogs_sbi_time_from_string(&before_start, (char *)"2029-12-31T00:00:00Z"));
    CHECK(ogs_sbi_time_from_string(&after_start, (char *)"2030-01-01T10:00:00Z"));
    CHECK(conf.ann_wait_ms == NEF_GROUP_MSG_ANN_WAIT_MS);

    /* the start time of the request is 2030-01-01T10:00:00Z: a delivery that starts later is not waited for */
    CHECK(!nef_gm_announcement_awaited(&conf, inactive, stored, before_start));
    CHECK(nef_gm_announcement_awaited(&conf, inactive, stored, after_start));
    CHECK(nef_gm_announcement_awaited(&conf, "{\"mbsDisSessInfos\":{\"k\":{}}}", stored, after_start));
    /* established, or being released, or announced already: nothing to wait for */
    CHECK(!nef_gm_announcement_awaited(&conf, "{\"mbsDisSessInfos\":{\"k\":{\"mbsDistSessState\":\"ESTABLISHED\"}}}", stored, after_start));
    CHECK(!nef_gm_announcement_awaited(&conf, "{\"mbsDisSessInfos\":{\"a\":{\"mbsDistSessState\":\"INACTIVE\"},"
            "\"b\":{\"mbsDistSessState\":\"ACTIVE\"}}}", stored, after_start));
    CHECK(!nef_gm_announcement_awaited(&conf, "{\"mbsDisSessInfos\":{\"k\":{\"mbsDistSessState\":\"DEACTIVATING\"}}}", stored, after_start));
    CHECK(!nef_gm_announcement_awaited(&conf, "{\"mbsUserServiceAnmt\":{},\"mbsDisSessInfos\":{\"k\":{\"mbsDistSessState\":\"INACTIVE\"}}}",
            stored, after_start));
    CHECK(!nef_gm_announcement_awaited(&conf, "{\"mbsDisSessInfos\":{}}", stored, after_start));
    CHECK(!nef_gm_announcement_awaited(&conf, "{\"mbsUserServId\":\"x\"}", stored, after_start));
    CHECK(!nef_gm_announcement_awaited(&conf, NULL, stored, after_start));
    CHECK(!nef_gm_announcement_awaited(&conf, inactive, NULL, after_start));
    /* the operator allows no wait, or the user service has no PASSED_BACK */
    none.ann_wait_ms = 0;
    CHECK(!nef_gm_announcement_awaited(&none, inactive, stored, after_start));
    none = conf;
    none.ann_modes[0] = (char *)"VIA_MBS_5";
    CHECK(!nef_gm_announcement_awaited(&none, inactive, stored, after_start));

    cJSON_free(stored);
    cJSON_Delete(af);
}

/*
 * The operator's table of areas is read from nef.external_areas: an entry has the civic address elements or the bounding box it
 * stands for and the TAIs and cells it translates to.
 * TS 29.522 V19.7.0 clause 4.4.29.7.2: “if the AF provides the MBS Service Area in the form of geographical area(s) or civic address(es), the NEF shall translate this information into a list of TAI(s) and/or a list of cell ID(s) before sending the MBS Service Area information as part of MBS User Data Ingest Session provisioning towards the MBSF.”
 */
static void test_area_table_6cf1317690b2(void)
{
    cJSON *got = NULL, *want = NULL, *area = NULL;

    CHECK(nef_area_table_count() == 3);

    /* a civic address of Geneva, with more elements than the entry has, is the TAI and the cell of the entry */
    area = cJSON_Parse("{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"ge\",\"A3\":\"Carouge\",\"STS\":\"Rue Ancienne\"}]}");
    got = nef_area_internal(area);
    want = cJSON_Parse("{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}],"
            "\"ncgiList\":[{\"tai\":{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"},"
            "\"cellList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"nrCellId\":\"00000001A\"}]}]}");
    CHECK(got != NULL);
    CHECK(got && cJSON_Compare(got, want, 1));
    cJSON_Delete(got);
    cJSON_Delete(want);
    cJSON_Delete(area);

    /* the country alone is every entry of that country; an address that contradicts the entries is none of them */
    area = cJSON_Parse("{\"civicAddressList\":[{\"country\":\"CH\"}]}");
    got = nef_area_internal(area);
    CHECK(got && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(got, "taiList")) == 2);
    cJSON_Delete(got);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"ZH\"}]}");
    CHECK(nef_area_internal(area) == NULL);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"civicAddressList\":[{\"A3\":\"Carouge\"}]}");
    CHECK(nef_area_internal(area) == NULL);
    cJSON_Delete(area);

    /* geographical areas: a point in the box, a circle that reaches the box, a polygon that overlaps it */
    area = cJSON_Parse("{\"geographicAreaList\":[{\"shape\":\"POINT\",\"point\":{\"lon\":6.14,\"lat\":46.20}}]}");
    got = nef_area_internal(area);
    CHECK(got && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(got, "taiList")) == 1);
    cJSON_Delete(got);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"geographicAreaList\":[{\"shape\":\"POINT\",\"point\":{\"lon\":8.54,\"lat\":47.37}}]}");
    CHECK(nef_area_internal(area) == NULL);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"geographicAreaList\":[{\"shape\":\"POINT_UNCERTAINTY_CIRCLE\",\"point\":{\"lon\":6.14,\"lat\":46.55},"
            "\"uncertainty\":30000}]}");
    got = nef_area_internal(area);
    CHECK(got && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(got, "taiList")) == 2);
    cJSON_Delete(got);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"geographicAreaList\":[{\"shape\":\"POINT_UNCERTAINTY_CIRCLE\",\"point\":{\"lon\":6.14,\"lat\":46.55},"
            "\"uncertainty\":1000}]}");
    got = nef_area_internal(area);
    CHECK(got && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(got, "taiList")) == 1);
    if (got)
        CHECK_STR("000002", cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(got, "taiList"), 0), "tac")->valuestring);
    cJSON_Delete(got);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"geographicAreaList\":[{\"shape\":\"POLYGON\",\"pointList\":[{\"lon\":6.2,\"lat\":46.0},"
            "{\"lon\":6.4,\"lat\":46.0},{\"lon\":6.3,\"lat\":46.15}]}]}");
    got = nef_area_internal(area);
    CHECK(got && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(got, "taiList")) == 1);
    cJSON_Delete(got);
    cJSON_Delete(area);

    /* an element that no entry matches makes the whole area untranslatable, never a smaller area; so does a shape the NEF does not know */
    area = cJSON_Parse("{\"geographicAreaList\":[{\"shape\":\"POINT\",\"point\":{\"lon\":6.14,\"lat\":46.20}},"
            "{\"shape\":\"POINT\",\"point\":{\"lon\":8.54,\"lat\":47.37}}]}");
    CHECK(nef_area_internal(area) == NULL);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"geographicAreaList\":[{\"shape\":\"LOCAL_2D_POINT_UNCERTAINTY_ELLIPSE\"}]}");
    CHECK(nef_area_internal(area) == NULL);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"geographicAreaList\":[{}]}");
    CHECK(nef_area_internal(area) == NULL);
    cJSON_Delete(area);

    /* an area in the internal form is its own translation; one that is neither form is none */
    area = cJSON_Parse("{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000009\"}]}");
    got = nef_area_internal(area);
    CHECK(got && cJSON_Compare(got, area, 1));
    cJSON_Delete(got);
    cJSON_Delete(area);
    area = cJSON_Parse("{}");
    CHECK(nef_area_internal(area) == NULL);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"geographicAreaList\":[],\"civicAddressList\":[]}");
    CHECK(nef_area_form(area) == NEF_AREA_FORM_INVALID);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"taiList\":[],\"civicAddressList\":[]}");
    CHECK(nef_area_form(area) == NEF_AREA_FORM_INVALID);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"civicAddressList\":[]}");
    CHECK(nef_area_form(area) == NEF_AREA_FORM_EXTERNAL);
    cJSON_Delete(area);
    area = cJSON_Parse("{\"ncgiList\":[]}");
    CHECK(nef_area_form(area) == NEF_AREA_FORM_INTERNAL);
    cJSON_Delete(area);
}

/*
 * Cases f5505576c30e and a29198337de9: an entry of the table that stands for an area covered over NR NTN names its NR NTN Intended
 * Service Areas (intended_service_area, Base64 as the Bytes of intendedServAreaList are), and the translation of a geographical
 * area that matches the entry has them together with the TAIs and cells; a civic address is no geographical area information, so
 * its translation has none.
 * TS 23.247 V19.3.0 clause 6.21: “Based on local configuration (e.g. related to the received geographical area from an AF), the NEF may determine that an MBS session is targeting a NR NTN network and may be configured to include the NR NTN Intended Service Area derived from the geographical area information in an MBS service area, and to provide this information to the MB-SMF as part of the MBS session creation procedure (see clause 7.1.1.2) and the MB-SMF then forwards the MBS Service Area during MBS Session Start procedures for Broadcast (see clause 7.3.1) towards the AMF.”
 * TS 23.247 V19.3.0 clause 7.1.1.2: “For broadcast communication, if the NEF/MBSF determines based on local configuration about the received service area that the MBS session is to be transmitted over NR NTN, and if the MBS service area received in step 8 is geographical area information, the MBS service area sent by the NEF/MBSF to MB-SMF may also include a NR NTN Intended Service Area in combination with a TAI list and/or cell ID list.”
 */
static void test_area_ntn_isa_f5505576c30e(void)
{
    cJSON *got = NULL, *area = NULL, *list = NULL;

    /* a point in the box of the entry: its TAI and its Intended Service Areas */
    area = cJSON_Parse("{\"geographicAreaList\":[{\"shape\":\"POINT\",\"point\":{\"lon\":9.52,\"lat\":47.14}}]}");
    got = nef_area_internal(area);
    CHECK(got != NULL);
    CHECK(got && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(got, "taiList")) == 1);
    list = got ? cJSON_GetObjectItemCaseSensitive(got, "intendedServAreaList") : NULL;
    CHECK(cJSON_GetArraySize(list) == 2);
    CHECK_STR("AAEC", cJSON_GetArrayItem(list, 0) ? cJSON_GetArrayItem(list, 0)->valuestring : NULL);
    CHECK_STR("AwQF", cJSON_GetArrayItem(list, 1) ? cJSON_GetArrayItem(list, 1)->valuestring : NULL);
    cJSON_Delete(got);
    cJSON_Delete(area);

    /* two points of the one entry have its Intended Service Areas once; with a point of an entry that has none they are the same */
    area = cJSON_Parse("{\"geographicAreaList\":[{\"shape\":\"POINT\",\"point\":{\"lon\":9.52,\"lat\":47.14}},"
            "{\"shape\":\"POINT\",\"point\":{\"lon\":9.50,\"lat\":47.10}},"
            "{\"shape\":\"POINT\",\"point\":{\"lon\":6.14,\"lat\":46.20}}]}");
    got = nef_area_internal(area);
    CHECK(got && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(got, "taiList")) == 2);
    CHECK(got && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(got, "intendedServAreaList")) == 2);
    cJSON_Delete(got);
    cJSON_Delete(area);

    /* an entry without Intended Service Areas gives none */
    area = cJSON_Parse("{\"geographicAreaList\":[{\"shape\":\"POINT\",\"point\":{\"lon\":6.14,\"lat\":46.20}}]}");
    got = nef_area_internal(area);
    CHECK(got != NULL);
    CHECK(got && cJSON_GetObjectItemCaseSensitive(got, "intendedServAreaList") == NULL);
    cJSON_Delete(got);
    cJSON_Delete(area);

    /* a civic address of the entry is not geographical area information: the TAI, and no Intended Service Area */
    area = cJSON_Parse("{\"civicAddressList\":[{\"country\":\"LI\"}]}");
    got = nef_area_internal(area);
    CHECK(got && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(got, "taiList")) == 1);
    CHECK(got && cJSON_GetObjectItemCaseSensitive(got, "intendedServAreaList") == NULL);
    cJSON_Delete(got);
    cJSON_Delete(area);
}

/*
 * A delivery whose service area is a geographical area or civic addresses is served: the area the MBSF gets as target service area
 * of the distribution session is the translation, and one the NEF cannot translate is a service area that is not supported.
 * TS 29.522 V19.7.0 clause 4.4.29.7.2: “if the AF provides the MBS Service Area in the form of geographical area(s) or civic address(es), the NEF shall translate this information into a list of TAI(s) and/or a list of cell ID(s) before sending the MBS Service Area information as part of MBS User Data Ingest Session provisioning towards the MBSF.”
 * TS 29.522 V19.7.0 clause 5.29.7.3: “The MBS Group Message Delivery creation/update request is rejected because the requested MBS Service Area is not supported by the 3GPP Core Network.”
 */
static void test_groupmsg_external_area_create_6cf1317690b2(void)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc = cJSON_Parse(gm_request), *info = NULL, *area = NULL;
    char *stored = NULL, *text = NULL;

    /* an external area passes the checks of the body */
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "mbsServArea",
            cJSON_Parse("{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"}]}"));
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 0);
    CHECK(nef_gm_check_area(doc, &detail, &cause) == 0);

    /* the representation keeps what the AF gave; the ingest session of the MBSF has the translation */
    stored = nef_gm_stored(doc);
    CHECK(strstr(stored, "civicAddressList") != NULL);
    text = nef_gm_build_ingest(&nef_self()->group_msg, "us-1", stored, "http://nef/o/", "del-1");
    CHECK(text != NULL);
    if (text) {
        info = cJSON_Parse(text);
        area = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(info,
                    "mbsDisSessInfos"), nef_gm_dist_key()), "tgtServAreas");
        CHECK(cJSON_GetObjectItemCaseSensitive(area, "civicAddressList") == NULL);
        CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(area, "taiList")) == 1);
        CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(area, "ncgiList")) == 1);
        cJSON_Delete(info);
        cJSON_free(text);
    }
    cJSON_free(stored);

    /* an area that no entry of the table covers is refused 403 MBS_SERVICE_AREA_NOT_SUPPORTED, before the MBSF is asked */
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "mbsServArea",
            cJSON_Parse("{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"ZH\"}]}"));
    CHECK(nef_gm_check_create(doc, &detail, &cause) == 0);
    CHECK(nef_gm_check_area(doc, &detail, &cause) == 403);
    CHECK_STR("MBS_SERVICE_AREA_NOT_SUPPORTED", cause);
    CHECK_STR("mbsServArea", detail);

    /* an area in the internal form is never refused by the table */
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "mbsServArea", cJSON_Parse("{\"taiList\":[{\"tac\":\"000009\"}]}"));
    CHECK(nef_gm_check_area(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);
}

/*
 * Case 2b2e6a4aa637: the response to a modification of a delivery tells the AF the part of the service area it asked for that has no
 * MBS capability, which is the part of it that the MBSF does not retain in the reduced MBS service area the MB-SMF accepted.
 * TS 29.522 V19.7.0 clause 5.29.5.2.3: “Contains the service area without MBS capability. This attribute may be present only in MBS Group Message Delivery creation/modification responses.”
 * TS 29.580 V19.6.0 clause 6.2.6.2.2: “Contains the MBS Distribution Session(s) for which the provided MBS Service Area was only partially accepted by the MB-SMF and the corresponding retained (reduced) MBS Service Area.”
 */
#define GM_T1 "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}"
#define GM_T2 "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000002\"}"
#define GM_T3 "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000003\"}"
#define GM_CELL(id) "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"nrCellId\":\"" id "\"}"

static void test_groupmsg_area_without_mbs_2b2e6a4aa637(void)
{
    cJSON *area = NULL, *kept = NULL, *got = NULL, *rep = NULL;
    char *text = NULL, *stored = NULL, answer[512];
    cJSON *af = cJSON_Parse(gm_request);

    /* what of an area the retained area does not have: tracking areas, and cells of a tracking area that is not retained whole */
    area = cJSON_Parse("{\"taiList\":[" GM_T1 "," GM_T2 "," GM_T3 "]}");
    kept = cJSON_Parse("{\"taiList\":[" GM_T2 "]}");
    got = nef_area_subtract(area, kept);
    CHECK(got && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(got, "taiList")) == 2);
    CHECK(got && cJSON_GetObjectItemCaseSensitive(got, "ncgiList") == NULL);
    cJSON_Delete(got);
    cJSON_Delete(area);
    cJSON_Delete(kept);

    area = cJSON_Parse("{\"ncgiList\":[{\"tai\":" GM_T1 ",\"cellList\":[" GM_CELL("00000001A") "," GM_CELL("00000001B") "]},"
            "{\"tai\":" GM_T2 ",\"cellList\":[" GM_CELL("00000002A") "]}]}");
    kept = cJSON_Parse("{\"ncgiList\":[{\"tai\":" GM_T1 ",\"cellList\":[" GM_CELL("00000001A") "]}],\"taiList\":[" GM_T2 "]}");
    got = nef_area_subtract(area, kept);
    CHECK(got && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(got, "ncgiList")) == 1);
    CHECK(got && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(got, "ncgiList"), 0),
                "cellList")) == 1);
    CHECK_STR("00000001B", got ? cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(
                    cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(got, "ncgiList"), 0), "cellList"), 0), "nrCellId")->valuestring : NULL);
    cJSON_Delete(got);
    cJSON_Delete(area);
    cJSON_Delete(kept);

    /* all of it retained: nothing is without MBS capability */
    area = cJSON_Parse("{\"taiList\":[" GM_T1 "]}");
    kept = cJSON_Parse("{\"taiList\":[" GM_T1 "," GM_T2 "]}");
    CHECK(nef_area_subtract(area, kept) == NULL);
    cJSON_Delete(area);
    cJSON_Delete(kept);

    /* the area of the modification, with the reduced area the MBSF answers for the distribution session of the delivery */
    snprintf(answer, sizeof(answer), "{\"redMbsServAreaInfo\":{\"%s\":{\"reducedMbsServArea\":{\"taiList\":[" GM_T1 "]}}}}",
            nef_gm_dist_key());
    text = nef_gm_area_without_mbs("{\"mbsServArea\":{\"taiList\":[" GM_T1 "," GM_T2 "]}}", answer);
    CHECK(text != NULL);
    if (text) {
        got = cJSON_Parse(text);
        CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(got, "taiList")) == 1);
        CHECK_STR("000002", cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(got, "taiList"), 0), "tac") ?
                cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(got, "taiList"), 0), "tac")->valuestring : NULL);
        cJSON_Delete(got);
        cJSON_free(text);
    }
    /* an area of the modification in the external form is the translation */
    text = nef_gm_area_without_mbs("{\"mbsServArea\":{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"},{\"country\":\"CH\",\"A1\":\"VD\"}]}}",
            answer);
    CHECK(text != NULL);
    if (text) {
        got = cJSON_Parse(text);
        CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(got, "taiList")) == 1);
        cJSON_Delete(got);
        cJSON_free(text);
    }
    /* the additional reduced areas are retained too */
    snprintf(answer, sizeof(answer), "{\"redMbsServAreaInfo\":{\"%s\":{\"reducedMbsServArea\":{\"taiList\":[" GM_T1 "]},"
            "\"reducedMbsServAreas\":[{\"taiList\":[" GM_T2 "]}]}}}", nef_gm_dist_key());
    CHECK(nef_gm_area_without_mbs("{\"mbsServArea\":{\"taiList\":[" GM_T1 "," GM_T2 "]}}", answer) == NULL);

    /* no reduced area for the distribution session, one for another session, no area in the modification: nothing */
    CHECK(nef_gm_area_without_mbs("{\"mbsServArea\":{\"taiList\":[" GM_T1 "]}}", "{\"mbsUserServId\":\"x\"}") == NULL);
    CHECK(nef_gm_area_without_mbs("{\"mbsServArea\":{\"taiList\":[" GM_T1 "]}}",
                "{\"redMbsServAreaInfo\":{\"other\":{\"reducedMbsServArea\":{\"taiList\":[" GM_T2 "]}}}}") == NULL);
    CHECK(nef_gm_area_without_mbs("{\"endTime\":\"2030-01-01T00:00:00Z\"}", answer) == NULL);
    CHECK(nef_gm_area_without_mbs("{\"mbsServArea\":{\"taiList\":[" GM_T1 "]}}", NULL) == NULL);

    /* the response to the AF has it, and the representation of a GET does not */
    stored = nef_gm_stored(af);
    text = nef_gm_af_representation_with(stored, NULL, "{\"taiList\":[" GM_T2 "]}");
    rep = cJSON_Parse(text);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(rep, "servAreaWithoutMbs"), "taiList")) == 1);
    cJSON_Delete(rep);
    cJSON_free(text);
    text = nef_gm_af_representation(stored, NULL);
    rep = cJSON_Parse(text);
    CHECK(cJSON_GetObjectItemCaseSensitive(rep, "servAreaWithoutMbs") == NULL);
    cJSON_Delete(rep);
    cJSON_free(text);
    cJSON_free(stored);
    cJSON_Delete(af);
}

/*
 * A modification that gives an external service area is translated before the MBSF gets it, and an area replaces the former as a
 * whole, whatever the form of either.
 * TS 29.522 V19.7.0 clause 4.4.29.7.3: “if the AF provides an updated MBS Service Area and it is in the form of geographical area(s) or civic address(es), the NEF shall translate this information into a list of TAI(s) and/or a list of cell ID(s) before sending the updated MBS Service Area information as part of MBS User Data Ingest Session modification towards the MBSF.”
 * TS 29.522 V19.7.0 clause 5.29.5.4.1: “Represents the external MBS Service Area (i.e., in the form of geographical area(s) or civic address(es)).”
 */
static void test_groupmsg_external_area_update_39fdac2b6ff2(void)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *af = cJSON_Parse(gm_request), *patch = NULL, *doc = NULL, *area = NULL, *rep = NULL;
    char *stored = nef_gm_stored(af), *text = NULL, *merged = NULL;

    patch = cJSON_Parse("{\"mbsServArea\":{\"geographicAreaList\":[{\"shape\":\"POINT\",\"point\":{\"lon\":6.14,\"lat\":46.20}}]}}");
    CHECK(nef_gm_check_patch(patch, &detail, &cause) == 0);
    CHECK(nef_gm_check_area(patch, &detail, &cause) == 0);
    text = nef_gm_build_ingest_patch(&nef_self()->group_msg, patch, stored);
    CHECK(text != NULL);
    doc = text ? cJSON_Parse(text) : NULL;
    area = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsDisSessInfos"),
                nef_gm_dist_key()), "tgtServAreas");
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(area, "taiList")) == 1);
    CHECK(cJSON_GetObjectItemCaseSensitive(area, "geographicAreaList") == NULL);
    CHECK(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(area, "intendedServAreaList")));
    cJSON_Delete(doc);
    cJSON_free(text);

    /* the representation of the AF has the new area as a whole, not the members of both forms */
    merged = nef_gm_stored_patched(stored, patch);
    rep = cJSON_Parse(merged);
    area = cJSON_GetObjectItemCaseSensitive(rep, "mbsServArea");
    CHECK(cJSON_GetObjectItemCaseSensitive(area, "taiList") == NULL);
    CHECK(cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(area, "geographicAreaList")));
    CHECK(cJSON_GetObjectItemCaseSensitive(rep, "payload") != NULL);
    cJSON_Delete(rep);
    cJSON_free(merged);
    cJSON_Delete(patch);

    /* an area that no entry covers is refused 403 MBS_SERVICE_AREA_NOT_SUPPORTED */
    patch = cJSON_Parse("{\"mbsServArea\":{\"civicAddressList\":[{\"country\":\"FR\"}]}}");
    CHECK(nef_gm_check_area(patch, &detail, &cause) == 403);
    CHECK_STR("MBS_SERVICE_AREA_NOT_SUPPORTED", cause);
    cJSON_Delete(patch);

    /* a patch without an area has nothing to translate */
    patch = cJSON_Parse("{\"endTime\":\"2030-01-01T12:00:00Z\"}");
    CHECK(nef_gm_check_area(patch, &detail, &cause) == 0);
    cJSON_Delete(patch);

    cJSON_free(stored);
    cJSON_Delete(af);
}

/*
 * The status the NEF reports is that of the delivery: a failure event of the ingest session is a failed delivery, and the end of the
 * session without one a successful delivery.
 * TS 29.522 V19.7.0 clause 5.29.5.2.6: “Indicate the status of Group Message Delivery. - "true": Successful delivery. - "false": Failed delivery.”
 * TS 23.247 V19.3.0 clause 7.5.1: “The Delivery Status indicates whether delivery of Group Message Payload is successful or not.”
 */
static void test_groupmsg_status(void)
{
    cJSON *doc = cJSON_Parse("{\"mbsIngSessionId\":\"i\",\"eventNotifs\":[{\"statusEvent\":\"USER_DATA_ING_SESS_STARTED\"}]}");
    char *text = NULL;

    CHECK(nef_gm_del_status(doc) == -1);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"eventNotifs\":[{\"statusEvent\":\"USER_DATA_ING_SESS_TERMINATED\"}]}");
    CHECK(nef_gm_del_status(doc) == 1);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"eventNotifs\":[{\"statusEvent\":\"SESSION_TERMINATED\"}]}");
    CHECK(nef_gm_del_status(doc) == 1);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"eventNotifs\":[{\"statusEvent\":\"DATA_INGEST_FAILURE\"}]}");
    CHECK(nef_gm_del_status(doc) == 0);
    cJSON_Delete(doc);
    /* a failure wins over the end in the same notification */
    doc = cJSON_Parse("{\"eventNotifs\":[{\"statusEvent\":\"USER_DATA_ING_SESS_TERMINATED\"},{\"statusEvent\":\"DIST_SESS_EST_FAILURE\"}]}");
    CHECK(nef_gm_del_status(doc) == 0);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{}");
    CHECK(nef_gm_del_status(doc) == -1);
    cJSON_Delete(doc);

    text = nef_gm_af_notif(true);
    CHECK_STR("{\"delStatus\":true}", text);
    cJSON_free(text);
    text = nef_gm_af_notif(false);
    CHECK_STR("{\"delStatus\":false}", text);
    cJSON_free(text);
}

static void test_23d3c7b4fe01_the_part_of_an_element_in_the_tiles_that_the_reduced_area_holds_is_told(void)
{
    /*
     * Case 23d3c7b4fe01: of an element of the request that the reduced area holds a part of, the part that lies in the tiles of the table
     * (the translation of the operator: Geneva is TAC 1 with its box, Vaud TAC 2 with its box, the boxes overlap) that the reduced area holds
     * whole goes in the form of the request: the element with the elements of the tile for a civic address, the element itself or the
     * rectangle of its box in the tile for a geographical area. What lies in a tile that the reduced area holds only a part of cannot be said.
     * TS 29.571 V19.8.0 clause 5.9.4.6: “This attribute shall be present if the requested MBS service area is not entirely contained within the service area of a single MB-SMF.”
     * TS 29.571 V19.8.0 clause 5.9.4.6: “When present, it shall contain the reduced MBS Service Area in which the MBS session has been created, which shall either be geographical area information or civic address information.”
     */
    {
        const char *only_t1 = "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"redMbsServArea\":{\"taiList\":[" GM_T1 "]}}}";
        const char *only_t2 = "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"redMbsServArea\":{\"taiList\":[" GM_T2 "]}}}";
        const char *country = "{\"civicAddressList\":[{\"country\":\"CH\"}]}";
        const char *polygon = "{\"geographicAreaList\":[{\"shape\":\"POLYGON\",\"pointList\":[{\"lon\":6.15,\"lat\":46.15},"
                "{\"lon\":6.25,\"lat\":46.15},{\"lon\":6.25,\"lat\":46.55},{\"lon\":6.15,\"lat\":46.55}]}]}";
        const char *overlap_point = "{\"geographicAreaList\":[{\"shape\":\"POINT\",\"point\":{\"lon\":6.2,\"lat\":46.35}}]}";
        unsigned f = NEF_SESSION_FEAT_REDUCED_MBS_SERV_AREA;

        /* Switzerland is Geneva and Vaud; the reduced area holds Geneva whole: the address of Geneva, Vaud is not told */
        CHECK(json_is(nef_session_af_create_rsp(only_t1, f, true, NULL, NULL, country),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\","
                "\"extRedMbsServArea\":{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"}]}},\"suppFeat\":\"2\"}"));
        CHECK(json_is(nef_session_af_create_rsp(only_t2, f, true, NULL, NULL, country),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\","
                "\"extRedMbsServArea\":{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"VD\"}]}},\"suppFeat\":\"2\"}"));
        /* a polygon over both boxes: the rectangle of the box of the polygon in the box of Geneva */
        CHECK(json_is(nef_session_af_create_rsp(only_t1, f, true, NULL, NULL, polygon),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"extRedMbsServArea\":{\"geographicAreaList\":[{\"shape\":\"POLYGON\","
                "\"pointList\":[{\"lon\":6.15,\"lat\":46.15},{\"lon\":6.25,\"lat\":46.15},{\"lon\":6.25,\"lat\":46.40},"
                "{\"lon\":6.15,\"lat\":46.40}]}]}},\"suppFeat\":\"2\"}"));
        /* a point in both boxes: the point, as Geneva holds it */
        CHECK(json_is(nef_session_af_create_rsp(only_t1, f, true, NULL, NULL, overlap_point),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\","
                "\"extRedMbsServArea\":{\"geographicAreaList\":[{\"shape\":\"POINT\",\"point\":{\"lon\":6.2,\"lat\":46.35}}]}},"
                "\"suppFeat\":\"2\"}"));
        /* no tile that the element has a part in is held whole: the area as the MB-SMF gave it */
        CHECK(json_is(nef_session_af_create_rsp("{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"redMbsServArea\":{\"taiList\":[" GM_T3 "]}}}",
                    f, true, NULL, NULL, country),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"redMbsServArea\":{\"taiList\":[" GM_T3 "]}},\"suppFeat\":\"2\"}"));
    }
}

/*
 * What the NEF sends the MB-SMF is the MbsSession of the AF in the CreateReqData of TS 29.532: the AF and the features of the
 * NEF API stay with the NEF, and the attributes the MB-SMF API adds to the data type are not the AF's to set.
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “the NEF shall interact with the MB-SMF using the Nmbsmf_MBSSession service API to request the creation of a corresponding MBS session at the MB-SMF as specified in 3GPP TS 29.532 [52];”
 */
/*
 * Case 722c8f8947de: the answer of an update of the service area of a session reduces the area in the form in which the AF gave it: an AF
 * that gave geographical areas or civic addresses in its update is told the reduced area as reducedExtMbsServArea (the elements that the
 * MB-SMF kept), and one that gave it in another form, or none, as reducedMbsServArea; the two are never together.
 * TS 29.522 V19.7.0 clause 5.20.5.2.10: “When present, it shall contain the reduced external MBS Service Area in which the MBS session has been updated.”
 * TS 29.522 V19.7.0 clause 5.20.5.2.10: “These attributes are mutually exclusive.”
 */
static void test_722c8f8947de_the_update_answer_names_the_reduced_area_in_the_external_form_of_the_update(void)
{
    const char *civic = "{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"},{\"country\":\"CH\",\"A1\":\"VD\"}]}";
    const char *tai = "{\"taiList\":[" GM_T1 "," GM_T2 "]}";
    const char *kept_geneva = "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"redMbsServArea\":{\"taiList\":[" GM_T1 "]}}}";
    const char *kept_other = "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"redMbsServArea\":{\"taiList\":[" GM_T3 "]}}}";
    const char *kept_ext = "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"extRedMbsServArea\":{\"civicAddressList\":[{\"country\":\"CH\"}]}}}";

    /* the AF gave civic addresses: the MB-SMF kept Geneva, and that is what it is told, in the form of its request */
    CHECK(json_is(nef_session_af_update_rsp(kept_geneva, civic),
            "{\"reducedExtMbsServArea\":{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"}]}}"));
    /* an AF that gave a service area in the other forms, or none in the update, is told the reduced area as before */
    CHECK(json_is(nef_session_af_update_rsp(kept_geneva, tai),
            "{\"reducedMbsServArea\":{\"taiList\":[" GM_T1 "]}}"));
    CHECK(json_is(nef_session_af_update_rsp(kept_geneva, NULL),
            "{\"reducedMbsServArea\":{\"taiList\":[" GM_T1 "]}}"));
    /* nothing of what the AF asked for is kept in a tile that can be told in its form: the area goes in the other attribute */
    CHECK(json_is(nef_session_af_update_rsp(kept_other, civic),
            "{\"reducedMbsServArea\":{\"taiList\":[" GM_T3 "]}}"));
    /* the area that the MB-SMF itself gave in the external form is told as it is, whatever the AF gave */
    CHECK(json_is(nef_session_af_update_rsp(kept_ext, civic),
            "{\"reducedExtMbsServArea\":{\"civicAddressList\":[{\"country\":\"CH\"}]}}"));
    /* an area that was not reduced is not told */
    CHECK(nef_session_af_update_rsp("{\"mbsSession\":{\"serviceType\":\"BROADCAST\"}}", civic) == NULL);
}

static void test_0c8ad09053d6_session_translation(void)
{
    cJSON *af = cJSON_Parse("{\"afId\":\"af\",\"suppFeat\":\"3\",\"mbsSession\":{\"serviceType\":\"BROADCAST\","
            "\"tmgiAllocReq\":true,\"contactPcfInd\":true,\"mbsSecurityContext\":{},\"areaSessionPolicyId\":3,"
            "\"mbsSessionSubsc\":{\"eventList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}],\"notifyUri\":\"http://af/n\"}}}");

    CHECK(json_is(nef_session_build_create(af, "http://nef/cb/1", NULL, NULL),
            "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"mbsSessionSubsc\":{\"eventList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}],\"notifyUri\":\"http://nef/cb/1\"}}}"));
    /* the document of the AF is left as it was */
    CHECK(cJSON_GetObjectItemCaseSensitive(af, "afId") != NULL);
    cJSON_Delete(af);

    af = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"mbsSessionId\":{\"ssm\":{}}}}");
    CHECK(json_is(nef_session_build_create(af, NULL, NULL, NULL),
            "{\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"mbsSessionId\":{\"ssm\":{}}}}"));
    cJSON_Delete(af);

    /*
     * The answer to the AF has the created session, and the reduced service area only when the AF and the NEF support it.
     * TS 29.522 V19.7.0 clause 4.4.29.3.2: “if the "ReducedMbsServArea" feature is supported and the MB-SMF reduced the MBS Service Area initially requested by the AF, the reduced MBS Service Area that can be supported by the MB-SMF within either the "redMbsServArea" attribute or the "extRedMbsServArea" attribute; and”
     */
    {
        const char *rsp = "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgi\":{\"mbsServiceId\":\"000001\"},"
                "\"redMbsServArea\":{\"taiList\":[]},\"contactPcfInd\":false,\"areaSessionPolicyId\":3,\"mbsSecurityContext\":{}},"
                "\"eventList\":{\"eventReportList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}]},\"supportedFeatures\":\"3\"}";

        CHECK(json_is(nef_session_af_create_rsp(rsp, 0, true, NULL, NULL, NULL),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgi\":{\"mbsServiceId\":\"000001\"}},"
                "\"eventList\":{\"eventReportList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}]},\"suppFeat\":\"0\"}"));
        CHECK(json_is(nef_session_af_create_rsp(rsp, NEF_SESSION_FEAT_REDUCED_MBS_SERV_AREA, true, NULL, NULL, NULL),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgi\":{\"mbsServiceId\":\"000001\"},"
                "\"redMbsServArea\":{\"taiList\":[]}},"
                "\"eventList\":{\"eventReportList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}]},\"suppFeat\":\"2\"}"));
        /* no suppFeat when the AF named no feature */
        CHECK(json_is(nef_session_af_create_rsp(rsp, 0, false, NULL, NULL, NULL),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgi\":{\"mbsServiceId\":\"000001\"}},"
                "\"eventList\":{\"eventReportList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}]}}"));
        CHECK(nef_session_af_create_rsp("{}", 0, false, NULL, NULL, NULL) == NULL);
        CHECK(nef_session_af_create_rsp("not json", 0, false, NULL, NULL, NULL) == NULL);
    }

    /*
     * Case 23d3c7b4fe01: to an AF that gave its service area as geographical areas or civic addresses the reduced area goes as the
     * extRedMbsServArea of the same form: the elements of the request that the MB-SMF kept whole (those it kept a part of are
     * told by that part, in the next test), and when no tile of the table is kept whole the reduced area goes as redMbsServArea,
     * which the specification names as the other way ("either"). The two are never together (TS 29.571 NOTE 3).
     * TS 29.522 V19.7.0 clause 4.4.29.3.2: “if the "ReducedMbsServArea" feature is supported and the MB-SMF reduced the MBS Service Area initially requested by the AF, the reduced MBS Service Area that can be supported by the MB-SMF within either the "redMbsServArea" attribute or the "extRedMbsServArea" attribute; and”
     * TS 29.571 V19.8.0 clause 5.9.4.6: “When present, it shall contain the reduced MBS Service Area in which the MBS session has been created, which shall either be geographical area information or civic address information.”
     */
    {
        const char *civic = "{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"},{\"country\":\"CH\",\"A1\":\"VD\"}]}";
        const char *geographic = "{\"geographicAreaList\":[{\"shape\":\"POINT\",\"point\":{\"lon\":6.14,\"lat\":46.20}},"
                "{\"shape\":\"POINT\",\"point\":{\"lon\":9.52,\"lat\":47.14}}]}";
        const char *kept_geneva = "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"redMbsServArea\":{\"taiList\":[" GM_T1 "]}}}";
        const char *kept_both = "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"redMbsServArea\":{\"taiList\":[" GM_T1 "," GM_T2 "]}}}";
        const char *kept_other = "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"redMbsServArea\":{\"taiList\":[" GM_T3 "]}}}";
        unsigned f = NEF_SESSION_FEAT_REDUCED_MBS_SERV_AREA;

        CHECK(json_is(nef_session_af_create_rsp(kept_geneva, f, true, NULL, NULL, civic),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\","
                "\"extRedMbsServArea\":{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"}]}},\"suppFeat\":\"2\"}"));
        CHECK(json_is(nef_session_af_create_rsp(kept_both, f, true, NULL, NULL, civic),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\","
                "\"extRedMbsServArea\":{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"},{\"country\":\"CH\",\"A1\":\"VD\"}]}},"
                "\"suppFeat\":\"2\"}"));
        CHECK(json_is(nef_session_af_create_rsp(kept_geneva, f, true, NULL, NULL, geographic),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\","
                "\"extRedMbsServArea\":{\"geographicAreaList\":[{\"shape\":\"POINT\",\"point\":{\"lon\":6.14,\"lat\":46.20}}]}},"
                "\"suppFeat\":\"2\"}"));
        /* no element of the request is whole in the reduced area: the area as the MB-SMF gave it */
        CHECK(json_is(nef_session_af_create_rsp(kept_other, f, true, NULL, NULL, civic),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"redMbsServArea\":{\"taiList\":[" GM_T3 "]}},\"suppFeat\":\"2\"}"));
        /* an AF that gave the area in the internal form, or none, has it as the MB-SMF gave it; one that does not support the feature has none */
        CHECK(json_is(nef_session_af_create_rsp(kept_geneva, f, true, NULL, NULL, "{\"taiList\":[" GM_T1 "," GM_T2 "]}"),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"redMbsServArea\":{\"taiList\":[" GM_T1 "]}},\"suppFeat\":\"2\"}"));
        CHECK(json_is(nef_session_af_create_rsp(kept_geneva, 0, true, NULL, NULL, civic),
                "{\"mbsSession\":{\"serviceType\":\"BROADCAST\"},\"suppFeat\":\"0\"}"));
    }

    /*
     * The URI of the subscription created with the session is that of the resource of the NEF, and its identifier is the
     * subscriptionId, as case 873b587f1515 says: the two specifications name the one information in two attributes, both are given.
     * TS 29.571 V19.8.0 clause 5.9.4.7: “When present, it shall contain the URI of the individual subscription resource.”
     * TS 29.522 V19.7.0 clause 4.4.29.3.2: “The "mbsSessionSubsc" attribute shall contains the identifier of the created "Individual MBS Session Subscription" resource within the "subscriptionId" attribute.”
     */
    CHECK(json_is(nef_session_af_create_rsp("{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"mbsSessionSubsc\":"
                    "{\"eventList\":[{}],\"mbsSessionSubscUri\":\"http://smf/mbs-sessions/subscriptions/7\"}}}", 0, false,
                    "http://nef/3gpp-mbs-session/v1/mbs-sessions/subscriptions/u1", NULL, NULL),
            "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"mbsSessionSubsc\":"
            "{\"eventList\":[{}],\"mbsSessionSubscUri\":\"http://nef/3gpp-mbs-session/v1/mbs-sessions/subscriptions/u1\","
            "\"subscriptionId\":\"u1\"}}}"));
    /* an identifier that the MB-SMF named is replaced: the identifier is the one of the resource of the NEF */
    CHECK(json_is(nef_session_af_create_rsp("{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"mbsSessionSubsc\":"
                    "{\"eventList\":[{}],\"subscriptionId\":\"7\"}}}", 0, false,
                    "http://nef/3gpp-mbs-session/v1/mbs-sessions/subscriptions/u1", NULL, NULL),
            "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"mbsSessionSubsc\":"
            "{\"eventList\":[{}],\"mbsSessionSubscUri\":\"http://nef/3gpp-mbs-session/v1/mbs-sessions/subscriptions/u1\","
            "\"subscriptionId\":\"u1\"}}}"));

    /*
     * The update answer carries the reduced MBS service area, if the MB-SMF reduced it.
     * TS 29.522 V19.7.0 clause 4.4.29.3.3: “an HTTP "200 OK" status code with the response body including the reduced MBS Service Area information within the MbsSessionUpdateResp data structure.”
     */
    CHECK(json_is(nef_session_af_update_rsp("{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"redMbsServArea\":{\"taiList\":[]}}}", NULL),
            "{\"reducedMbsServArea\":{\"taiList\":[]}}"));
    CHECK(json_is(nef_session_af_update_rsp("{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"extRedMbsServArea\":{}}}", NULL),
            "{\"reducedExtMbsServArea\":{}}"));
    CHECK(nef_session_af_update_rsp("{\"mbsSession\":{\"serviceType\":\"BROADCAST\"}}", NULL) == NULL);
    CHECK(nef_session_af_update_rsp(NULL, NULL) == NULL);

    /*
     * The subscription request goes to the MB-SMF with the NEF as its notification URI, and the AF has the resource back with the
     * identifier the NEF assigned (the notification URI is write-only).
     * TS 29.522 V19.7.0 clause 4.4.29.3.5: “with the request body including the MbsSessionSubsc data structure.”
     */
    af = cJSON_Parse("{\"afId\":\"af\",\"subscription\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\"}},"
            "\"eventList\":[{\"eventType\":\"MBS_REL_TMGI_EXPIRY\"}],\"notifyUri\":\"http://af/n\",\"notifyCorrelationId\":\"c\"}}");
    CHECK(json_is(nef_session_build_subscribe(af, "http://nef/cb/2"),
            "{\"subscription\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\"}},"
            "\"eventList\":[{\"eventType\":\"MBS_REL_TMGI_EXPIRY\"}],\"notifyUri\":\"http://nef/cb/2\",\"notifyCorrelationId\":\"c\"}}"));
    cJSON_Delete(af);
    CHECK(json_is(nef_session_af_subsc("{\"afId\":\"af\",\"subscription\":{\"mbsSessionId\":{},\"eventList\":[{}],"
                    "\"notifyUri\":\"http://af/n\",\"notifyCorrelationId\":\"c\",\"expiryTime\":\"2030-01-01T00:00:00Z\"}}", "u2"),
            "{\"afId\":\"af\",\"subscription\":{\"mbsSessionId\":{},\"eventList\":[{}],"
            "\"expiryTime\":\"2030-01-01T00:00:00Z\"},\"subscriptionId\":\"u2\"}"));

    /*
     * The events the MB-SMF subscribed and the expiry of the subscription are those the AF is told.
     * TS 29.532 V19.3.0 clause 5.3.2.6.2: “the list of MBS session events successfully subscribed; and”
     */
    CHECK(json_is(nef_session_subsc_answer("{\"afId\":\"af\",\"subscription\":{\"mbsSessionId\":{},\"eventList\":[{\"eventType\":\"A\"},{\"eventType\":\"B\"}],"
                    "\"notifyUri\":\"http://af/n\"}}",
                    "{\"subscription\":{\"eventList\":[{\"eventType\":\"A\"}],\"expiryTime\":\"2030-01-01T00:00:00Z\",\"notifyUri\":\"http://nef/cb\"},"
                    "\"eventList\":{\"eventReportList\":[{\"eventType\":\"A\"}]}}"),
            "{\"afId\":\"af\",\"subscription\":{\"mbsSessionId\":{},\"eventList\":[{\"eventType\":\"A\"}],"
            "\"notifyUri\":\"http://af/n\",\"expiryTime\":\"2030-01-01T00:00:00Z\"}}"));
    CHECK(nef_session_subsc_answer("not json", "{}") == NULL);

    /*
     * The notification of the MB-SMF reaches the AF as the status notification of the NEF API.
     * TS 29.522 V19.7.0 clause 4.4.29.3.7: “within the "eventList" attribute, the reported MBS session event(s) ) and the related information, encoded via the MbsSessionEventReportList data structure that shall contain:”
     */
    {
        cJSON *n = cJSON_Parse("{\"eventList\":{\"eventReportList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\","
                "\"broadcastDelStatus\":\"STARTED\"}]},\"other\":1}");

        CHECK(json_is(nef_session_af_notif(n),
                "{\"eventList\":{\"eventReportList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\",\"broadcastDelStatus\":\"STARTED\"}]}}"));
        cJSON_Delete(n);
        n = cJSON_Parse("{\"other\":1}");
        CHECK(nef_session_af_notif(n) == NULL);
        cJSON_Delete(n);
    }
}

/*
 * With the interplay with the PCF the NEF allocates the TMGI first when the AF did not name an MBS session identifier, then asks
 * the PCF to authorize the MBS service information, and sends the MB-SMF the session with that TMGI and what the PCF returned.
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “if the NEF did not receive an MBS Session Identifier or received a TMGI allocation request within the "tmgiAllocReq" attribute, the NEF shall request TMGI allocation to the MB-SMF using the Nmbsmf_TMGI service API, as specified in 3GPP TS 29.532 [52];”
 */
static void test_session_policy_authorization(void)
{
    cJSON *af = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"dnn\":\"internet\",\"snssai\":{\"sst\":1},\"mbsServInfo\":{\"mbsSessionAmbr\":\"1 Mbps\"}}}");
    const char *tmgi = "{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}";
    cJSON *pcf = NULL;

    /* the TMGI allocated by the MB-SMF and its expiry are what the NEF keeps of the first step */
    CHECK(json_is(nef_session_allocated("{\"tmgiList\":[{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}],"
            "\"expirationTime\":\"2030-01-01T00:00:00Z\"}"), "{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}},"
            "\"expirationTime\":\"2030-01-01T00:00:00Z\"}"));
    CHECK(nef_session_allocated("{\"tmgiList\":[]}") == NULL);
    CHECK(nef_session_allocated("not json") == NULL);

    /*
     * The context at the PCF is that of the MBS session identifier, the MBS service information and the DNN and S-NSSAI.
     * TS 29.537 V19.4.0 clause 5.3.2.2.2: “the MBS session identifier, within the "mbsSessionId" attribute;”
     */
    CHECK(json_is(nef_session_build_pcf_ctxt(af, tmgi),
            "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"mbsServInfo\":{\"mbsSessionAmbr\":\"1 Mbps\"},\"dnn\":\"internet\",\"snssai\":{\"sst\":1}}"));
    cJSON_Delete(af);

    af = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"mbsSessionId\":{\"ssm\":{}},"
            "\"locationDependent\":true,\"mbsServInfo\":{}}}");
    CHECK(json_is(nef_session_build_pcf_ctxt(af, NULL),
            "{\"mbsSessionId\":{\"ssm\":{}},\"mbsServInfo\":{},\"reqForLocDepMbs\":true,\"suppFeat\":\"1\"}"));
    cJSON_Delete(af);

    /* the session for the MB-SMF names the TMGI the NEF allocated, and carries the Area Session Policy ID and the indication of the PCF */
    af = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,\"mbsServInfo\":{}}}");
    pcf = cJSON_Parse("{\"mbsSessionId\":{},\"areaSessPolId\":7,\"contactPcfInd\":true}");
    CHECK(json_is(nef_session_build_create(af, NULL, tmgi, pcf),
            "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"mbsServInfo\":{},\"areaSessionPolicyId\":7,\"contactPcfInd\":true,"
            "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}}}"));
    cJSON_Delete(pcf);
    cJSON_Delete(af);

    /* the identifier of a multicast session the AF gave is kept with the TMGI allocated for it */
    af = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":true,"
            "\"mbsSessionId\":{\"ssm\":{\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}},\"mbsServInfo\":{}}}");
    CHECK(json_is(nef_session_build_create(af, NULL, tmgi, NULL),
            "{\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"mbsServInfo\":{},\"mbsSessionId\":{\"ssm\":{\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}},"
            "\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}}}"));
    CHECK(json_is(nef_session_build_pcf_ctxt(af, tmgi),
            "{\"mbsSessionId\":{\"ssm\":{\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}},"
            "\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},\"mbsServInfo\":{}}"));
    cJSON_Delete(af);

    /* the AF is answered with the TMGI that was allocated for it */
    CHECK(json_is(nef_session_af_create_rsp("{\"mbsSession\":{\"serviceType\":\"BROADCAST\"}}", 0, false, NULL,
                    "{\"tmgi\":{\"mbsServiceId\":\"000001\"},\"expirationTime\":\"2030-01-01T00:00:00Z\"}", NULL),
            "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgi\":{\"mbsServiceId\":\"000001\"},"
            "\"expirationTime\":\"2030-01-01T00:00:00Z\"}}"));

    /*
     * A modification of the MBS service information goes to the PCF as the MbsAppSessionCtxtPatch, as the value of the attribute;
     * what the AF changes elsewhere is for the MB-SMF alone.
     * TS 29.522 V19.7.0 clause 4.4.29.3.3: “if updated MBS Service Information is provided and the NEF decided to interact with the PCF during MBS Session Creation as specified in clause 4.4.29.3.2, the NEF shall also interact with the PCF for MBS policy authorization of the received updated MBS Service Information and the update of the corresponding MBS Application Session Context, as specified in 3GPP TS 29.537 [63];”
     */
    {
        char *patch = NULL, *held = NULL;
        cJSON *items = cJSON_Parse("[{\"op\":\"replace\",\"path\":\"/mbsServInfo\",\"value\":{\"mbsSessionAmbr\":\"2 Mbps\"}},"
                "{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"ACTIVE\"}]");

        CHECK(nef_session_pcf_patch(items, NULL, &patch, &held) == 1);
        CHECK(json_is(patch, "{\"mbsServInfo\":{\"mbsSessionAmbr\":\"2 Mbps\"}}"));
        CHECK(json_is(held, "{\"mbsSessionAmbr\":\"2 Mbps\"}"));
        cJSON_Delete(items);

        items = cJSON_Parse("[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"ACTIVE\"}]");
        patch = NULL;
        held = NULL;
        CHECK(nef_session_pcf_patch(items, NULL, &patch, &held) == 0 && patch == NULL && held == NULL);
        cJSON_Delete(items);

        /* the removal of the attribute as a whole is not passed on */
        items = cJSON_Parse("[{\"op\":\"remove\",\"path\":\"/mbsServInfo\"}]");
        CHECK(nef_session_pcf_patch(items, NULL, &patch, &held) == NEF_SESSION_PATCH_NOT_SERVED);
        cJSON_Delete(items);

        /*
         * The indication of the PCF goes on to the MB-SMF within the modifications.
         * TS 29.532 V19.3.0 clause 5.3.2.3.1: “the NF service consumer shall include the corresponding "contactPcfInd" attribute within the set of requested modifications.”
         */
        CHECK(json_is(nef_session_patch_contact_pcf("[{\"op\":\"replace\",\"path\":\"/mbsServInfo\",\"value\":{}}]"),
                "[{\"op\":\"replace\",\"path\":\"/mbsServInfo\",\"value\":{}},{\"op\":\"add\",\"path\":\"/contactPcfInd\",\"value\":true}]"));
    }

    /* the error of the PCF for a filter description is the error of the API of the NEF with the same meaning (TS 29.522 table 5.20.7.3-1) */
    CHECK(json_is(nef_session_af_problem("{\"status\":400,\"cause\":\"FILTER_RESTRICTIONS_NOT_RESPECTED\"}"),
            "{\"status\":400,\"cause\":\"FILTER_RESTRICTIONS_NOT_OBSERVED\"}"));
    CHECK(nef_session_af_problem("{\"status\":403,\"cause\":\"MBS_SERVICE_INFO_NOT_AUTHORIZED\"}") == NULL);
}

/*
 * An operation takes the media type that its API defines (application/json, and for PATCH the patch document: JSON Merge Patch for
 * the MBS user service, ingest session and group message APIs, JSON Patch for the MBS session API); a body of another media type is
 * rejected with 415, and a PATCH that is rejected for its patch document names the supported one in Accept-Patch.
 * TS 29.500 V19.7.1 clause 5.2.7.2: “If the received HTTP request contains unsupported content format, the NF shall reject the HTTP request with the HTTP status code "415 Unsupported Media Type".”
 * TS 29.500 V19.7.1 clause 5.2.7.2: “If the HTTP PATCH method is rejected due to unsupported patch document, the NF shall include the Accept-Patch header field set to the value of supported patch document media types for a target resource i.e. to "application/merge-patch+json" if the NF supports "JSON Merge Patch" and to "application/json-patch+json" if the NF supports "JSON Patch".”
 */
static void media_expect(const char *what, const char *api, const char *method, const char *resource,
        const char *content_type, const char *body, int status, const char *accept_patch)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_sbi_response_t *response;
    const char *got;

    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup("/x");
    if (content_type) ogs_sbi_header_set(request->http.headers, "content-type", content_type);
    if (body) {
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
    }
    response = nef_media_type_check(request, api, resource);
    checks++;
    if ((!response && status != 0) || (response && response->status != status)) {
        failures++;
        fprintf(stderr, "FAIL [%s]: status %d, expected %d\n", what, response ? response->status : 0, status);
    }
    got = response ? ogs_sbi_oauth2_header_get(response->http.headers, "Accept-Patch") : NULL;
    checks++;
    if ((got == NULL) != (accept_patch == NULL) || (got && accept_patch && strcmp(got, accept_patch) != 0)) {
        failures++;
        fprintf(stderr, "FAIL [%s]: Accept-Patch [%s], expected [%s]\n", what, got ? got : "(none)", accept_patch ? accept_patch : "(none)");
    }
    if (response) {
        checks++;
        if (!response->http.content || !strstr(response->http.content, "\"status\":415")) {
            failures++;
            fprintf(stderr, "FAIL [%s]: no ProblemDetails of status 415\n", what);
        }
        ogs_sbi_response_free(response);
    }
    ogs_sbi_request_free(request);
}

/*
 * For a session that is part of a location dependent MBS the NEF asks the BSF for the PCF that already serves the sessions of that MBS,
 * by the MBS session identifier, and uses the PCF the BSF names.
 * TS 29.522 V19.7.0 clause 4.4.29.3.2:
 * “the "locationDependent" attribute is present and set to "true"”
 * TS 29.522 V19.7.0 clause 4.4.29.3.2:
 * “if there is a PCF already serving the MBS Sessions of the location dependent MBS, the NEF shall use this PCF for MBS policy authorization of the received MBS Service Information;”
 */
static void test_session_pcf_binding(void)
{
    static const char id[] = "5f1d0e6c-7a52-41e1-8c3a-0b1f6d2a9e11";
    cJSON *af = NULL;
    char *text = NULL, *answer = NULL;
    const char *tmgi = "{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}";

    af = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"locationDependent\":true,\"mbsServInfo\":{}}}");
    CHECK(nef_session_is_location_dependent(af));
    cJSON_Delete(af);
    af = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"locationDependent\":false,\"mbsServInfo\":{}}}");
    CHECK(!nef_session_is_location_dependent(af));
    cJSON_Delete(af);
    af = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"mbsServInfo\":{}}}");
    CHECK(!nef_session_is_location_dependent(af));
    CHECK(nef_session_bsf_session_id(af, NULL) == NULL);
    cJSON_Delete(af);

    /*
     * The identifier is the one of the request, with the TMGI the NEF allocated when the AF named none.
     * TS 29.521 V19.7.0 clause 4.2.4.4:
     * “the identifier of the MBS Session to which the requested MBS Session binding is related, within the "mbs-session-id" query parameter; and”
     */
    af = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"locationDependent\":true,"
            "\"mbsSessionId\":{\"ssm\":{\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}},\"mbsServInfo\":{}}}");
    CHECK(json_is(nef_session_bsf_session_id(af, NULL), "{\"ssm\":{\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}"));
    CHECK(json_is(nef_session_bsf_session_id(af, tmgi),
            "{\"ssm\":{\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}},\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}"));
    cJSON_Delete(af);
    af = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"locationDependent\":true,\"tmgiAllocReq\":true,\"mbsServInfo\":{}}}");
    CHECK(json_is(nef_session_bsf_session_id(af, tmgi), "{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}"));
    CHECK(nef_session_bsf_session_id(af, NULL) == NULL);
    cJSON_Delete(af);

    /*
     * The BSF answers with the binding, which carries the instance identifier of the PCF if it is available.
     * TS 29.521 V19.7.0 clause 4.2.4.4:
     * “and if available, the related PCF Set Id and PCF instance Id”
     */
    answer = ogs_msprintf("[{\"mbsSessionId\":{\"ssm\":{}},\"pcfFqdn\":\"pcf.example.org\",\"pcfId\":\"%s\"}]", id);
    text = nef_session_bsf_pcf_id(answer);
    CHECK(text != NULL);
    if (text) {
        CHECK_STR(id, text);
        ogs_free(text);
    }
    ogs_free(answer);

    /*
     * No binding is an empty array; a binding without the instance identifier names the PCF by its address only, which the NEF does not use.
     * TS 29.521 V19.7.0 clause 4.2.4.4:
     * “if there is no PCF binding information for an MBS Session matching the received query parameters, the BSF shall respond with an HTTP "200 OK" response with an empty array (i.e. "[ ]" in JSON).”
     */
    CHECK(nef_session_bsf_pcf_id("[]") == NULL);
    CHECK(nef_session_bsf_pcf_id("[ ]") == NULL);
    CHECK(nef_session_bsf_pcf_id("[{\"mbsSessionId\":{},\"pcfFqdn\":\"pcf.example.org\"}]") == NULL);
    CHECK(nef_session_bsf_pcf_id("[{\"mbsSessionId\":{},\"pcfFqdn\":\"pcf.example.org\",\"pcfId\":7}]") == NULL);
    CHECK(nef_session_bsf_pcf_id("{\"pcfId\":\"x\"}") == NULL);
    CHECK(nef_session_bsf_pcf_id("not json") == NULL);
    CHECK(nef_session_bsf_pcf_id(NULL) == NULL);
}

/*
 * The Binding Indication that the PCF gives in the 3gpp-Sbi-Binding header becomes the Routing Binding Indication of the later requests:
 * the first of the comma-delimited list, that starts with its level, with the parameters that name the entity and not the others.
 *
 * TS 29.500 V19.7.1 clause 5.2.3.2.6: “This header contains a comma-delimited list of Binding Indications from an HTTP server for storage and subsequent use by an HTTP client (see clause 6.12).”
 */
static void test_session_pcf_binding_indication_936d728d6b(void)
{
    static const struct {
        const char *indication;
        const char *expected;
    } cases[] = {
        { "bl=nf-instance; nfinst=a1", "bl=nf-instance; nfinst=a1" },
        { "bl=nf-set;nfset=s1;recoverytime=\"Tue, 04 Feb 2020 08:49:37 GMT\"; nfinst=a1;group=true,bl=nf-set; nfset=other",
            "bl=nf-set; nfset=s1; nfinst=a1" },
        { "bl=nf-set; nfset=s1; scope=callback; nr=http://nf/cb", "bl=nf-set; nfset=s1" },
        { "bl=nf-set", NULL },
        { "nfset=s1; nfinst=a1", NULL },
        { "", NULL },
        { NULL, NULL },
    };
    char *text;
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(cases); i++) {
        text = nef_session_routing_binding_from(cases[i].indication);
        if (cases[i].expected) {
            CHECK_STR(cases[i].expected, text);
        } else {
            CHECK(text == NULL);
        }
        if (text)
            ogs_free(text);
    }
}

/*
 * Case d957f8104333: the PCF set identifier or the PCF instance identifier that the BSF names, with the level of the binding, is the
 * Routing Binding Indication of the requests to the PCF: the header 3gpp-Sbi-Routing-Binding with the binding level and the identifier
 * of its entity (the instance identifier, the set identifier for the set level; the instance level may name the set as well).
 * TS 29.513 V19.7.0 clause 8.6.2.2: “If the NF received a PCF set ID or a PCF instance ID with a level of SBA binding as result of the Nbsf management service registration or discovery service operations, it should use that information as NF set level or NF instance level SBA Binding Indication to route requests to the PCF.”
 * TS 29.500 V19.7.1 clause 5.2.3.2.5: “nfinst (NF instance): indicates an NF Instance ID, as defined in clause 5.2.2.2.2 in TS 29.510 [8]. This parameter shall be present if the binding level is set to "nf-instance", or if the binding level is set to "nfservice-instance" and the nfserviceset parameter is not included.”
 * TS 29.500 V19.7.1 clause 5.2.3.2.5: “nfset (NF set): indicates an NF Set ID, as defined in clause 28.12 in TS 23.003 [15]. This parameter shall be present if the binding level is set to "nf-set". It may be present otherwise (see clause 6.12.1).”
 * TS 29.500 V19.7.1 clause 5.2.3.2.5: “A token's value is a string, which contains a binding entity ID or a service name.”
 */
static void test_session_pcf_routing_binding_d957f8104333(void)
{
    static const char id[] = "5f1d0e6c-7a52-41e1-8c3a-0b1f6d2a9e11", set[] = "set1.pcfset.5gc.mnc070.mcc999";
    nef_relay_t relay;
    ogs_sbi_request_t *request;
    char *text = NULL, *answer = NULL;

    /* the instance level: the instance, and the set the instance belongs to when the BSF gives it */
    answer = ogs_msprintf("[{\"mbsSessionId\":{},\"pcfFqdn\":\"pcf.example.org\",\"pcfId\":\"%s\",\"pcfSetId\":\"%s\",\"bindLevel\":\"NF_INSTANCE\"}]", id, set);
    text = nef_session_bsf_routing_binding(answer);
    CHECK(text != NULL);
    if (text) {
        char *expected = ogs_msprintf("bl=nf-instance; nfinst=%s; nfset=%s", id, set);

        CHECK_STR(expected, text);
        ogs_free(expected);
        ogs_free(text);
    }
    ogs_free(answer);
    answer = ogs_msprintf("[{\"mbsSessionId\":{},\"pcfFqdn\":\"pcf.example.org\",\"pcfId\":\"%s\",\"bindLevel\":\"NF_INSTANCE\"}]", id);
    text = nef_session_bsf_routing_binding(answer);
    CHECK(text != NULL);
    if (text) {
        char *expected = ogs_msprintf("bl=nf-instance; nfinst=%s", id);

        CHECK_STR(expected, text);
        ogs_free(expected);
        ogs_free(text);
    }
    ogs_free(answer);

    /* the set level: the set, whatever instance the BSF names */
    answer = ogs_msprintf("[{\"mbsSessionId\":{},\"pcfFqdn\":\"pcf.example.org\",\"pcfId\":\"%s\",\"pcfSetId\":\"%s\",\"bindLevel\":\"NF_SET\"}]", id, set);
    text = nef_session_bsf_routing_binding(answer);
    CHECK(text != NULL);
    if (text) {
        char *expected = ogs_msprintf("bl=nf-set; nfset=%s", set);

        CHECK_STR(expected, text);
        ogs_free(expected);
        ogs_free(text);
    }
    ogs_free(answer);
    text = nef_session_bsf_routing_binding("[{\"mbsSessionId\":{},\"pcfFqdn\":\"pcf.example.org\",\"pcfSetId\":\"set1.pcfset.5gc.mnc070.mcc999\",\"bindLevel\":\"NF_SET\"}]");
    CHECK(text != NULL);
    if (text) {
        CHECK_STR("bl=nf-set; nfset=set1.pcfset.5gc.mnc070.mcc999", text);
        ogs_free(text);
    }

    /* no level, or no identifier that the level needs, or one that is no token of the header: no Routing Binding Indication */
    CHECK(nef_session_bsf_routing_binding("[{\"mbsSessionId\":{},\"pcfFqdn\":\"pcf.example.org\",\"pcfId\":\"x1\",\"pcfSetId\":\"s1\"}]") == NULL);
    CHECK(nef_session_bsf_routing_binding("[{\"mbsSessionId\":{},\"pcfFqdn\":\"pcf.example.org\",\"pcfSetId\":\"s1\",\"bindLevel\":\"NF_INSTANCE\"}]") == NULL);
    CHECK(nef_session_bsf_routing_binding("[{\"mbsSessionId\":{},\"pcfFqdn\":\"pcf.example.org\",\"pcfId\":\"x1\",\"bindLevel\":\"NF_SET\"}]") == NULL);
    CHECK(nef_session_bsf_routing_binding("[{\"mbsSessionId\":{},\"pcfFqdn\":\"pcf.example.org\",\"pcfId\":\"x1\",\"bindLevel\":\"NF_SERVICE_SET\"}]") == NULL);
    CHECK(nef_session_bsf_routing_binding("[{\"mbsSessionId\":{},\"pcfFqdn\":\"pcf.example.org\",\"pcfId\":\"x;bl=nf-set\",\"bindLevel\":\"NF_INSTANCE\"}]") == NULL);
    CHECK(nef_session_bsf_routing_binding("[{\"mbsSessionId\":{},\"pcfFqdn\":\"pcf.example.org\",\"pcfSetId\":\"a b\",\"bindLevel\":\"NF_SET\"}]") == NULL);
    CHECK(nef_session_bsf_routing_binding("[{\"mbsSessionId\":{},\"pcfFqdn\":\"pcf.example.org\",\"pcfId\":7,\"bindLevel\":\"NF_INSTANCE\"}]") == NULL);
    CHECK(nef_session_bsf_routing_binding("[]") == NULL);
    CHECK(nef_session_bsf_routing_binding("{\"pcfId\":\"x1\",\"bindLevel\":\"NF_INSTANCE\"}") == NULL);
    CHECK(nef_session_bsf_routing_binding("not json") == NULL);
    CHECK(nef_session_bsf_routing_binding(NULL) == NULL);

    /* the request to the PCF has the field when the binding gave the indication, and not otherwise */
    memset(&relay, 0, sizeof(relay));
    relay.method = OGS_SBI_HTTP_METHOD_PATCH;
    relay.service_name = "npcf-mbspolicyauth";
    relay.resource = "mbs-app-session-contexts";
    relay.res_id = "ctx-1";
    relay.content_type = OGS_SBI_CONTENT_MERGE_PATCH_TYPE;
    relay.body = "{}";
    relay.routing_binding = "bl=nf-set; nfset=set1.pcfset.5gc.mnc070.mcc999";
    request = nef_relay_build_request(NULL, &relay);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("bl=nf-set; nfset=set1.pcfset.5gc.mnc070.mcc999", ogs_sbi_header_get(request->http.headers, OGS_SBI_CUSTOM_ROUTING_BINDING));
        ogs_sbi_request_free(request);
    }
    relay.routing_binding = NULL;
    request = nef_relay_build_request(NULL, &relay);
    CHECK(request != NULL);
    if (request) {
        CHECK(ogs_sbi_header_get(request->http.headers, OGS_SBI_CUSTOM_ROUTING_BINDING) == NULL);
        ogs_sbi_request_free(request);
    }
}

/*
 * Cases 910069203cdd, 29aeb27c5fab and db56b28d6d9c: an MBS session creation carries the MBS service area in the attribute of its
 * form; the NEF translates an external area to the cells and tracking areas the MB-SMF takes, which is the only form it takes, and an
 * area that cannot be translated is one that the MB-SMFs do not support. The MB-SMF is chosen by the service area, as the creation
 * body has it.
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “if the MBS Service Area information is provided within the "extMbsServiceArea" attribute, the NEF shall translate the received geographical area(s) or civic address(es) to a list of cell ID(s) and/or list of TAI(s) before relaying it to the MB-SMF;”
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “if the NEF discovers the target MB-SMF based on the MBS Service Area and the received MBS Service Area information cannot be covered by the MB-SMF Service Area of a single MB-SMF, the NEF shall reject the request and respond to the AF with an HTTP "403 Forbidden" status code with the response body including the ProblemDetailsTmgiAlloc data structure containing:”
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “if the received MBS Service Area is not supported (e.g., the received MBS Service Area cannot be covered by the service area(s) of any MB-SMF), the NEF shall skip the following steps below and respond to the AF with an HTTP "403 Forbidden" status code with the response body including the "MBS_SERVICE_AREA_NOT_SUPPORTED" application error.”
 * TS 29.571 V19.8.0 clause 5.9.4.6: “This IE may be present only over the N33 interface; it shall not be present over other interfaces.”
 */
static void test_966ec8456d24_session_area_910069203cdd(void)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc = NULL, *af = NULL, *rsp = NULL, *area = NULL;
    char *text = NULL;

    /* both forms are accepted, each in its attribute */
    doc = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"mbsServiceArea\":{\"taiList\":[" TEST_TAI("000001") "]}}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"extMbsServiceArea\":{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"}]}}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 0);
    cJSON_Delete(doc);

    /* the area of the other form in an attribute, an area of no form, and both attributes are incorrect */
    doc = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"mbsServiceArea\":{\"civicAddressList\":[{\"country\":\"CH\"}]}}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("mbsSession.mbsServiceArea", detail);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"extMbsServiceArea\":{\"taiList\":[" TEST_TAI("000001") "]}}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 400);
    CHECK_STR("mbsSession.extMbsServiceArea", detail);
    cJSON_Delete(doc);
    doc = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"mbsServiceArea\":{\"taiList\":[" TEST_TAI("000001") "]},"
            "\"extMbsServiceArea\":{\"civicAddressList\":[{\"country\":\"CH\"}]}}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 400);
    cJSON_Delete(doc);

    /* an external area that no entry of the table translates is not supported */
    doc = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,"
            "\"extMbsServiceArea\":{\"civicAddressList\":[{\"country\":\"FR\"}]}}}");
    CHECK(nef_session_check_create(doc, &detail, &cause) == 403);
    CHECK_STR("MBS_SERVICE_AREA_NOT_SUPPORTED", cause);
    cJSON_Delete(doc);

    /* the MB-SMF gets the translation in the internal attribute, and no external area */
    af = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"locationDependent\":true,"
            "\"mbsSessionId\":{\"ssm\":{\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}},"
            "\"extMbsServiceArea\":{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"}]},\"mbsServInfo\":{}}}");
    text = nef_session_build_create(af, NULL, NULL, NULL);
    CHECK(text != NULL);
    rsp = cJSON_Parse(text);
    area = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(rsp, "mbsSession"), "mbsServiceArea");
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(area, "taiList")) == 1);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(area, "ncgiList")) == 1);
    CHECK(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(rsp, "mbsSession"), "extMbsServiceArea") == NULL);
    cJSON_Delete(rsp);
    cJSON_free(text);
    cJSON_Delete(af);

    /* an area in the internal form goes as it is */
    af = cJSON_Parse("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"MULTICAST\","
            "\"mbsSessionId\":{\"ssm\":{\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}},"
            "\"mbsServiceArea\":{\"taiList\":[" TEST_TAI("000005") "]}}}");
    text = nef_session_build_create(af, NULL, NULL, NULL);
    rsp = cJSON_Parse(text);
    area = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(rsp, "mbsSession"), "mbsServiceArea");
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(area, "taiList")) == 1);
    CHECK_STR("000005", cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(area, "taiList"), 0), "tac") ?
            cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(area, "taiList"), 0), "tac")->valuestring : NULL);
    cJSON_Delete(rsp);
    cJSON_free(text);
    cJSON_Delete(af);

    /* the area by which the MB-SMF is chosen: the one of the body to the MB-SMF, or that of the AF in the form it was given */
    text = nef_session_area_text("{\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"mbsServiceArea\":{\"taiList\":[" TEST_TAI("000005") "]}}}");
    CHECK(text != NULL);
    if (text) {
        doc = cJSON_Parse(text);
        CHECK(cJSON_GetObjectItemCaseSensitive(doc, "taiList") != NULL);
        cJSON_Delete(doc);
        cJSON_free(text);
    }
    text = nef_session_area_text("{\"mbsSession\":{\"extMbsServiceArea\":{\"civicAddressList\":[{\"country\":\"CH\"}]}}}");
    CHECK(text != NULL);
    if (text) {
        doc = cJSON_Parse(text);
        CHECK(cJSON_GetObjectItemCaseSensitive(doc, "civicAddressList") != NULL);
        cJSON_Delete(doc);
        cJSON_free(text);
    }
    CHECK(nef_session_area_text("{\"mbsSession\":{\"serviceType\":\"MULTICAST\"}}") == NULL);
    CHECK(nef_session_area_text("{\"mbsSession\":{\"mbsServiceArea\":{}}}") == NULL);
    CHECK(nef_session_area_text("not json") == NULL);
    CHECK(nef_session_area_text(NULL) == NULL);
}

/*
 * Case 734f808d726f: a modification of the MBS service area of a session names the external area as the AF has it, and goes to the
 * MB-SMF as the replacement of the internal one the whole area translates to; the other PatchItems go as they are.
 * TS 29.522 V19.7.0 clause 4.4.29.3.3: “if updated MBS Service Area information is provided within the "extMbsServiceArea" attribute, the NEF shall translate the received geographical area(s) or civic address(es) to a list of cell ID(s) and/or list of TAI(s) before relaying it to the MB-SMF.”
 */
static void test_session_area_patch_734f808d726f(void)
{
    static const char ge[] = "{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"}]}";
    cJSON *items = NULL, *out = NULL, *first = NULL, *held = NULL;
    char *patch = NULL, *now = NULL;
    int rv;

    /* the area replaced as a whole: the MB-SMF gets the translation of the new one, the NEF holds the new one */
    items = cJSON_Parse("[{\"op\":\"replace\",\"path\":\"/extMbsServiceArea\",\"value\":{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"VD\"}]}}]");
    rv = nef_session_area_patch(items, ge, &patch, &now);
    CHECK(rv > 0);
    out = patch ? cJSON_Parse(patch) : NULL;
    CHECK(cJSON_GetArraySize(out) == 1);
    first = cJSON_GetArrayItem(out, 0);
    CHECK_STR("add", cJSON_GetObjectItemCaseSensitive(first, "op") ? cJSON_GetObjectItemCaseSensitive(first, "op")->valuestring : NULL);
    CHECK_STR("/mbsServiceArea", cJSON_GetObjectItemCaseSensitive(first, "path") ? cJSON_GetObjectItemCaseSensitive(first, "path")->valuestring : NULL);
    CHECK_STR("000002", cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(
                    cJSON_GetObjectItemCaseSensitive(first, "value"), "taiList"), 0), "tac") ?
            cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(
                    cJSON_GetObjectItemCaseSensitive(first, "value"), "taiList"), 0), "tac")->valuestring : NULL);
    held = now ? cJSON_Parse(now) : NULL;
    CHECK(strstr(now ? now : "", "\"VD\"") != NULL && strstr(now ? now : "", "\"GE\"") == NULL);
    cJSON_Delete(held);
    cJSON_Delete(out);
    if (patch)
        cJSON_free(patch);
    if (now)
        cJSON_free(now);
    cJSON_Delete(items);

    /* an item below the attribute is applied to the area the NEF holds, and the other items are kept in their places */
    items = cJSON_Parse("[{\"op\":\"add\",\"path\":\"/extMbsServiceArea/civicAddressList/-\",\"value\":{\"country\":\"CH\",\"A1\":\"VD\"}},"
            "{\"op\":\"replace\",\"path\":\"/activationTime\",\"value\":\"2030-01-01T00:00:00Z\"}]");
    rv = nef_session_area_patch(items, ge, &patch, &now);
    CHECK(rv > 0);
    out = patch ? cJSON_Parse(patch) : NULL;
    CHECK(cJSON_GetArraySize(out) == 2);
    first = cJSON_GetArrayItem(out, 0);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(first, "value"), "taiList")) == 2);
    CHECK_STR("/activationTime", cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(out, 1), "path") ?
            cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(out, 1), "path")->valuestring : NULL);
    cJSON_Delete(out);
    if (patch)
        cJSON_free(patch);
    if (now)
        cJSON_free(now);
    cJSON_Delete(items);

    /* the area removed: the MB-SMF is told to remove the internal one, the NEF holds none */
    items = cJSON_Parse("[{\"op\":\"remove\",\"path\":\"/extMbsServiceArea\"}]");
    rv = nef_session_area_patch(items, ge, &patch, &now);
    CHECK(rv > 0);
    out = patch ? cJSON_Parse(patch) : NULL;
    first = cJSON_GetArrayItem(out, 0);
    CHECK_STR("remove", cJSON_GetObjectItemCaseSensitive(first, "op") ? cJSON_GetObjectItemCaseSensitive(first, "op")->valuestring : NULL);
    CHECK_STR("/mbsServiceArea", cJSON_GetObjectItemCaseSensitive(first, "path") ? cJSON_GetObjectItemCaseSensitive(first, "path")->valuestring : NULL);
    CHECK_STR("null", now);
    cJSON_Delete(out);
    if (patch)
        cJSON_free(patch);
    if (now)
        cJSON_free(now);
    cJSON_Delete(items);

    /* no item names the area; an area that no entry of the table translates; an item the held area cannot take; a value of no form */
    items = cJSON_Parse("[{\"op\":\"replace\",\"path\":\"/activationTime\",\"value\":\"2030-01-01T00:00:00Z\"}]");
    CHECK(nef_session_area_patch(items, ge, &patch, &now) == 0);
    CHECK(patch == NULL && now == NULL);
    cJSON_Delete(items);
    items = cJSON_Parse("[{\"op\":\"replace\",\"path\":\"/extMbsServiceArea\",\"value\":{\"civicAddressList\":[{\"country\":\"FR\"}]}}]");
    CHECK(nef_session_area_patch(items, ge, &patch, &now) == NEF_SESSION_PATCH_NOT_SUPPORTED);
    CHECK(patch == NULL && now == NULL);
    cJSON_Delete(items);
    items = cJSON_Parse("[{\"op\":\"remove\",\"path\":\"/extMbsServiceArea/civicAddressList/3\"}]");
    CHECK(nef_session_area_patch(items, ge, &patch, &now) == NEF_SESSION_PATCH_NOT_APPLICABLE);
    cJSON_Delete(items);
    items = cJSON_Parse("[{\"op\":\"add\",\"path\":\"/extMbsServiceArea/civicAddressList/-\",\"value\":{\"country\":\"CH\"}}]");
    CHECK(nef_session_area_patch(items, NULL, &patch, &now) == NEF_SESSION_PATCH_NOT_APPLICABLE);
    cJSON_Delete(items);
    items = cJSON_Parse("[{\"op\":\"replace\",\"path\":\"/extMbsServiceArea\",\"value\":{\"taiList\":[]}}]");
    CHECK(nef_session_area_patch(items, ge, &patch, &now) == NEF_SESSION_PATCH_NOT_APPLICABLE);
    cJSON_Delete(items);
}

/*
 * Case 362a9952a498 (POST), 64ed13941712 (PATCH) and df2ec8f35ffd (DELETE) of an MBS session: the failure cases of clause 5.20.7. The
 * PCF and the MB-SMF name some errors as their own APIs do, the AF is told the error of the API of the NEF that has the same meaning;
 * an error the table of the NEF has nothing similar for goes on as it is.
 * TS 29.522 V19.7.0 clause 4.4.29.3.3: “If the NEF received within an error response a "ProblemDetails" data structure with a "cause" attribute indicating an application error, the NEF shall relay this error response to the AF with a corresponding application error, when applicable.”
 * TS 29.522 V19.7.0 Table 5.20.7.3-1: “MBS_SESSION_CONTEXT_NOT_FOUND | 404 Not Found | The targeted Individual MBS Session does not exist.”
 * TS 29.532 V19.3.0 Table 6.2.7.3-1: “UNKNOWN_MBS_SESSION | 404 Not Found | This error indicates an unsuccessful MBS session update or release, if the MBS session to be updated or deleted is not found in the MB-SMF.”
 * TS 29.537 V19.4.0 Table 6.2.7.3-1: “MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND | 404 Not Found | The HTTP request is rejected because the targeted Individual MBS Application Session Context does not exist at the PCF.”
 */
static void test_c6544a12872c_session_error_causes_362a9952a498(void)
{
    /* the MB-SMF does not find the session, and neither does the PCF find its context */
    CHECK(json_is(nef_session_af_problem("{\"status\":404,\"cause\":\"UNKNOWN_MBS_SESSION\",\"title\":\"Not Found\"}"),
            "{\"status\":404,\"cause\":\"MBS_SESSION_CONTEXT_NOT_FOUND\",\"title\":\"Not Found\"}"));
    CHECK(json_is(nef_session_af_problem("{\"status\":404,\"cause\":\"MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND\"}"),
            "{\"status\":404,\"cause\":\"MBS_SESSION_CONTEXT_NOT_FOUND\"}"));
    /* the filter description of the MB-SMF is the one of the PCF: the same cause of the API of the NEF */
    CHECK(json_is(nef_session_af_problem("{\"status\":400,\"cause\":\"FILTER_RESTRICTIONS_NOT_RESPECTED\"}"),
            "{\"status\":400,\"cause\":\"FILTER_RESTRICTIONS_NOT_OBSERVED\"}"));
    /* what the table of the NEF has under the same name, or has nothing similar for, is not translated */
    CHECK(nef_session_af_problem("{\"status\":404,\"cause\":\"MBS_SESSION_CONTEXT_NOT_FOUND\"}") == NULL);
    CHECK(nef_session_af_problem("{\"status\":403,\"cause\":\"MBS_SESSION_ALREADY_CREATED\"}") == NULL);
    CHECK(nef_session_af_problem("{\"status\":400,\"cause\":\"ERROR_INPUT_PARAMETERS\"}") == NULL);
    CHECK(nef_session_af_problem("{\"status\":403,\"cause\":\"MBS_POLICY_CONTEXT_DENIED\"}") == NULL);
    CHECK(nef_session_af_problem("{\"status\":404}") == NULL);
    CHECK(nef_session_af_problem("not json") == NULL);
    CHECK(nef_session_af_problem(NULL) == NULL);
}

/*
 * Cases 4e18911085f7 and 70b0444f323b: the subscription made with an MBS session is the resource that a GET of the collection and of
 * the individual resource returns, so it holds what the MB-SMF confirmed in the answer to the creation, as a subscription of its own
 * does: the identifier of the session, and the events and the expiry time as the MB-SMF subscribed them.
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “return a representation of it in the HTTP POST response body within the "mbsSessionSubsc" attribute of the MbsSession data structure.”
 * TS 29.522 V19.7.0 Table 5.20.2.4.3.1-3: “All the MBS Session Subscription resources managed by the NEF are returned.”
 * TS 29.571 V19.8.0 Table 5.9.4.7-1: “Identifier of the MBS Session for which the subscription is created. This IE shall be present, except for an MBS session subscription request that is sent within an MBS session creation request.”
 */
static void test_session_subsc_of_creation_4e18911085f7(void)
{
    const char *stored = "{\"afId\":\"af\",\"subscription\":{\"eventList\":[{\"eventType\":\"A\"},{\"eventType\":\"B\"}],"
            "\"notifyUri\":\"http://af.example/notify\",\"notifyCorrelationId\":\"c1\"}}";
    const char *answer = "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"mbsSessionSubsc\":{"
            "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\"}},\"eventList\":[{\"eventType\":\"A\"}],"
            "\"expiryTime\":\"2030-01-01T00:00:00Z\",\"mbsSessionSubscUri\":\"http://mbsmf/subscriptions/7\"}}}";
    char *merged = NULL;

    /* the representation the GET returns carries the session identifier and what the MB-SMF confirmed, and not the URI to notify */
    merged = nef_session_subsc_of_creation(stored, answer);
    CHECK(merged != NULL);
    if (merged) {
        CHECK(json_is(nef_session_af_subsc(merged, "s1"),
                "{\"afId\":\"af\",\"subscription\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\"}},"
                "\"eventList\":[{\"eventType\":\"A\"}],\"expiryTime\":\"2030-01-01T00:00:00Z\"},\"subscriptionId\":\"s1\"}"));
        cJSON_free(merged);
    }

    /* an answer that holds no subscription leaves the stored one as the AF asked for it; one that is not a creation answer is refused */
    merged = nef_session_subsc_of_creation(stored, "{\"mbsSession\":{\"serviceType\":\"BROADCAST\"}}");
    CHECK(merged != NULL);
    if (merged) {
        CHECK(json_is(merged, stored));
    }
    CHECK(nef_session_subsc_of_creation("not json", answer) == NULL);
    CHECK(nef_session_subsc_of_creation("{\"afId\":\"af\"}", answer) == NULL);
}

/*
 * Case a07bc3fb1cd3: a modification inside the MBS service information, which the AF gives as the PatchItem of the JSON Patch, is a
 * modification of that attribute, so the PCF authorizes it and updates the MBS Application Session Context with it. The NEF holds the
 * MBS service information as it gave it to the PCF, applies the PatchItems to it, and sends the PCF what changed as the
 * MbsAppSessionCtxtPatch, a JSON Merge Patch: an element of an array goes in the array it is in, as the merge patch cannot name it.
 * TS 29.522 V19.7.0 clause 4.4.29.3.3: “For a multicast or a broadcast MBS session, only the "mbsServiceArea" attribute, and/or the "mbsServInfo" attribute may be modified.”
 * TS 29.522 V19.7.0 clause 4.4.29.3.3: “if updated MBS Service Information is provided and the NEF decided to interact with the PCF during MBS Session Creation as specified in clause 4.4.29.3.2, the NEF shall also interact with the PCF for MBS policy authorization of the received updated MBS Service Information and the update of the corresponding MBS Application Session Context, as specified in 3GPP TS 29.537 [63];”
 * TS 29.537 V19.4.0 clause 5.3.2.3.2: “the requested modifications to the MBS Service Information, within the "mbsServInfo" attribute.”
 * TS 29.501 V19.5.0 clause 4.6.1.1.3.2: “"JSON Merge Patch" does not support the modification of individual elements within an array.”
 */
static void test_session_pcf_patch_inside_a07bc3fb1cd3(void)
{
    static const char held[] = "{\"mbsSessionAmbr\":\"1 Mbps\",\"mbsMediaComps\":{\"1\":{\"mbsMediaCompNum\":1,"
            "\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 224.0.0.1\",\"permit out 17 from 10.0.0.2 to 224.0.0.1\"]}}}";
    char *patch = NULL, *now = NULL;
    cJSON *items = NULL;

    /* a member of the attribute */
    items = cJSON_Parse("[{\"op\":\"replace\",\"path\":\"/mbsServInfo/mbsSessionAmbr\",\"value\":\"2 Mbps\"}]");
    CHECK(nef_session_pcf_patch(items, held, &patch, &now) == 1);
    CHECK(json_is(patch, "{\"mbsServInfo\":{\"mbsSessionAmbr\":\"2 Mbps\"}}"));
    CHECK(json_is(now, "{\"mbsSessionAmbr\":\"2 Mbps\",\"mbsMediaComps\":{\"1\":{\"mbsMediaCompNum\":1,"
            "\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 224.0.0.1\",\"permit out 17 from 10.0.0.2 to 224.0.0.1\"]}}}"));
    cJSON_Delete(items);

    /* an element of a map is added, and one is removed: the removal is the null of the merge patch */
    items = cJSON_Parse("[{\"op\":\"add\",\"path\":\"/mbsServInfo/mbsMediaComps/2\",\"value\":{\"mbsMediaCompNum\":2}},"
            "{\"op\":\"remove\",\"path\":\"/mbsServInfo/mbsMediaComps/1\"}]");
    CHECK(nef_session_pcf_patch(items, held, &patch, &now) == 1);
    CHECK(json_is(patch, "{\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":null,\"2\":{\"mbsMediaCompNum\":2}}}}"));
    CHECK(json_is(now, "{\"mbsSessionAmbr\":\"1 Mbps\",\"mbsMediaComps\":{\"2\":{\"mbsMediaCompNum\":2}}}"));
    cJSON_Delete(items);

    /* an element of an array goes with the array: replaced, appended, inserted at an index, removed */
    items = cJSON_Parse("[{\"op\":\"replace\",\"path\":\"/mbsServInfo/mbsMediaComps/1/mbsFlowDescs/1\",\"value\":\"b\"},"
            "{\"op\":\"add\",\"path\":\"/mbsServInfo/mbsMediaComps/1/mbsFlowDescs/-\",\"value\":\"c\"},"
            "{\"op\":\"add\",\"path\":\"/mbsServInfo/mbsMediaComps/1/mbsFlowDescs/0\",\"value\":\"a\"},"
            "{\"op\":\"remove\",\"path\":\"/mbsServInfo/mbsMediaComps/1/mbsFlowDescs/1\"}]");
    CHECK(nef_session_pcf_patch(items, held, &patch, &now) == 1);
    CHECK(json_is(patch, "{\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsFlowDescs\":[\"a\",\"b\",\"c\"]}}}}"));
    CHECK(json_is(now, "{\"mbsSessionAmbr\":\"1 Mbps\",\"mbsMediaComps\":{\"1\":{\"mbsMediaCompNum\":1,\"mbsFlowDescs\":[\"a\",\"b\",\"c\"]}}}"));
    cJSON_Delete(items);

    /* what the other items change is not for the PCF, and the items apply in the order given */
    items = cJSON_Parse("[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"ACTIVE\"},"
            "{\"op\":\"add\",\"path\":\"/mbsServInfo/mbsSessionAmbr2\",\"value\":\"3 Mbps\"},"
            "{\"op\":\"move\",\"from\":\"/mbsServInfo/mbsSessionAmbr2\",\"path\":\"/mbsServInfo/mbsSessionAmbr\"},"
            "{\"op\":\"copy\",\"from\":\"/mbsServInfo/mbsSessionAmbr\",\"path\":\"/mbsServInfo/mbsSessionAmbr3\"},"
            "{\"op\":\"test\",\"path\":\"/mbsServInfo/mbsSessionAmbr3\",\"value\":\"3 Mbps\"}]");
    CHECK(nef_session_pcf_patch(items, held, &patch, &now) == 1);
    CHECK(json_is(patch, "{\"mbsServInfo\":{\"mbsSessionAmbr\":\"3 Mbps\",\"mbsSessionAmbr3\":\"3 Mbps\"}}"));
    cJSON_Delete(items);

    /* an item that sets the attribute back to what it is changes nothing, and the PCF is still asked */
    items = cJSON_Parse("[{\"op\":\"replace\",\"path\":\"/mbsServInfo/mbsSessionAmbr\",\"value\":\"1 Mbps\"}]");
    CHECK(nef_session_pcf_patch(items, held, &patch, &now) == 1);
    CHECK(json_is(patch, "{\"mbsServInfo\":{}}"));
    cJSON_Delete(items);

    /* a name that only starts like the attribute is another attribute */
    items = cJSON_Parse("[{\"op\":\"replace\",\"path\":\"/mbsServInfoOther\",\"value\":1}]");
    CHECK(nef_session_pcf_patch(items, held, &patch, &now) == 0);
    cJSON_Delete(items);

    /* the PatchItems that cannot be applied to what the PCF holds are refused as a whole (RFC 6902 clause 5), and nothing is passed on */
    items = cJSON_Parse("[{\"op\":\"replace\",\"path\":\"/mbsServInfo/mbsSessionAmbr\",\"value\":\"2 Mbps\"},"
            "{\"op\":\"replace\",\"path\":\"/mbsServInfo/mbsMediaComps/9/mbsMediaCompNum\",\"value\":9}]");
    patch = NULL;
    now = NULL;
    CHECK(nef_session_pcf_patch(items, held, &patch, &now) == NEF_SESSION_PATCH_NOT_APPLICABLE && patch == NULL && now == NULL);
    cJSON_Delete(items);
    items = cJSON_Parse("[{\"op\":\"test\",\"path\":\"/mbsServInfo/mbsSessionAmbr\",\"value\":\"9 Mbps\"}]");
    CHECK(nef_session_pcf_patch(items, held, &patch, &now) == NEF_SESSION_PATCH_NOT_APPLICABLE);
    cJSON_Delete(items);
    items = cJSON_Parse("[{\"op\":\"remove\",\"path\":\"/mbsServInfo/mbsMediaComps/1/mbsFlowDescs/5\"}]");
    CHECK(nef_session_pcf_patch(items, held, &patch, &now) == NEF_SESSION_PATCH_NOT_APPLICABLE);
    cJSON_Delete(items);
    items = cJSON_Parse("[{\"op\":\"add\",\"path\":\"/mbsServInfo/mbsMediaComps/1/mbsFlowDescs/7\",\"value\":\"x\"}]");
    CHECK(nef_session_pcf_patch(items, held, &patch, &now) == NEF_SESSION_PATCH_NOT_APPLICABLE);
    cJSON_Delete(items);
    items = cJSON_Parse("[{\"op\":\"replace\",\"path\":\"/mbsServInfo/mbsSessionAmbr\"}]");
    CHECK(nef_session_pcf_patch(items, held, &patch, &now) == NEF_SESSION_PATCH_NOT_APPLICABLE);
    cJSON_Delete(items);
    items = cJSON_Parse("[{\"op\":\"frobnicate\",\"path\":\"/mbsServInfo/mbsSessionAmbr\",\"value\":1}]");
    CHECK(nef_session_pcf_patch(items, held, &patch, &now) == NEF_SESSION_PATCH_NOT_APPLICABLE);
    cJSON_Delete(items);

    /* a copy or a move from outside the attribute needs what the NEF does not hold */
    items = cJSON_Parse("[{\"op\":\"copy\",\"from\":\"/mbsServiceArea\",\"path\":\"/mbsServInfo/area\"}]");
    CHECK(nef_session_pcf_patch(items, held, &patch, &now) == NEF_SESSION_PATCH_NOT_SERVED);
    cJSON_Delete(items);
}

/* The stream an error is answered on: the server only records the status and the body it was given to send */
static struct {
    ogs_sbi_stream_common_t common;
} error_stream;
static ogs_sbi_server_t error_server;
static ogs_sbi_server_actions_t error_actions;
static int error_status;
static char *error_body;

static bool error_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    error_status = response->status;
    if (error_body)
        ogs_free(error_body);
    error_body = response->http.content ? ogs_strdup(response->http.content) : NULL;
    ogs_sbi_response_free(response);

    return true;
}

static void error_reset(void)
{
    if (error_body)
        ogs_free(error_body);
    error_body = NULL;
    error_status = 0;
    memset(&error_actions, 0, sizeof(error_actions));
    error_actions.send_response = error_send_response;
    memset(&error_server, 0, sizeof(error_server));
    error_server.actions = &error_actions;
    memset(&error_stream, 0, sizeof(error_stream));
    error_stream.common.server = &error_server;
}

/* The member \p name of what the NEF answered (a ProblemDetails), NULL if there is none; \p doc is to be freed by the caller */
static cJSON *error_member(cJSON **doc, const char *name)
{
    *doc = error_body ? cJSON_Parse(error_body) : NULL;

    return cJSON_GetObjectItemCaseSensitive(*doc, name);
}

/*
 * Cases 06fc8968b79c (MBSSession API) and ec1645ba2297 (MBSGroupMsgDelivery API): what the checks of the NEF name as the IE at fault
 * is the JSON Pointer of invalidParams in the 400 of the causes whose note in table 5.2.7.2-1 asks for it; the other errors have none.
 * TS 29.522 V19.7.0 clause 5.29.7.1: “Protocol errors and application errors specified in clause 5.2.6 of 3GPP TS 29.122 [4] shall be supported for the HTTP status codes specified in table 5.2.6-1 of 3GPP TS 29.122 [4].”
 * TS 29.122 V19.8.0 clause 5.2.6: “The protocol and application errors in clause 5.2.7.2 of 3GPP TS 29.500 [44] are applicable for the above status codes for the APIs.”
 * TS 29.500 V19.7.1 clause 5.2.7.2: “NOTE 1: "invalidParams" attribute shall be included in the "ProblemDetails" data structure indicating unsupported, missing or incorrect IE(s) or query parameter(s) or 3gpp-Sbi-Discovery-* header(s).”
 * TS 29.571 V19.8.0 Table 5.2.4.6-1: “If the invalid parameter is an attribute in a JSON body, this IE shall contain the attribute's name and shall be encoded as a JSON Pointer.”
 */
static void test_error_names_the_invalid_ie_06fc8968b79c(void)
{
    cJSON *doc = NULL, *item = NULL;
    char *pointer = NULL;
    ogs_sbi_stream_t *stream = (ogs_sbi_stream_t *)&error_stream;

    /* the name of an attribute, or of the attributes down to it, or of the data type of the body as a whole */
    CHECK_STR("/afId", pointer = nef_json_pointer_of_name("afId"));
    ogs_free(pointer);
    CHECK_STR("/mbsSession/serviceType", pointer = nef_json_pointer_of_name("mbsSession.serviceType"));
    ogs_free(pointer);
    CHECK_STR("/mbsAuthData/mbsSessionIdList/5mbsSessionIds", pointer = nef_json_pointer_of_name("mbsAuthData.mbsSessionIdList.5mbsSessionIds"));
    ogs_free(pointer);
    CHECK_STR("", pointer = nef_json_pointer_of_name("MbsSessionCreateReq"));
    ogs_free(pointer);
    CHECK_STR("", pointer = nef_json_pointer_of_name("MBS User Service"));
    ogs_free(pointer);
    CHECK_STR("/a~1b~0c", pointer = nef_json_pointer_of_name("a/b~c"));
    ogs_free(pointer);

    /* a mandatory IE that is missing */
    error_reset();
    CHECK(nef_relay_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL, "Mandatory attribute missing",
            "mbsSession.serviceType", "MANDATORY_IE_MISSING"));
    CHECK(error_status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    item = error_member(&doc, "cause");
    CHECK(cJSON_IsString(item) && !strcmp(item->valuestring, "MANDATORY_IE_MISSING"));
    item = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(doc, "invalidParams"), 0), "param");
    CHECK(cJSON_IsString(item) && !strcmp(item->valuestring, "/mbsSession/serviceType"));
    cJSON_Delete(doc);

    /* an IE that is incorrect, in the body as a whole */
    error_reset();
    CHECK(nef_relay_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL, "Invalid request body", "MbsSessionCreateReq",
            "MANDATORY_IE_INCORRECT"));
    error_member(&doc, "cause");
    item = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(doc, "invalidParams"), 0), "param");
    CHECK(cJSON_IsString(item) && !strcmp(item->valuestring, ""));
    cJSON_Delete(doc);

    /* the errors that name no IE have no invalidParams, whatever the detail is */
    error_reset();
    CHECK(nef_relay_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Not found", "mbs-sessions/1",
            "MBS_SESSION_CONTEXT_NOT_FOUND"));
    CHECK(error_status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(error_member(&doc, "invalidParams") == NULL);
    cJSON_Delete(doc);
    error_reset();
    CHECK(nef_relay_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL, "Mandatory attribute missing", NULL,
            "MANDATORY_IE_MISSING"));
    CHECK(error_member(&doc, "invalidParams") == NULL);
    cJSON_Delete(doc);
    error_reset();
    CHECK(nef_relay_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, NULL, "AF not authorized", NULL, NULL));
    CHECK(error_status == OGS_SBI_HTTP_STATUS_FORBIDDEN && error_member(&doc, "cause") == NULL);
    cJSON_Delete(doc);
    error_reset();
}

/*
 * Cases 06fc8968b79c and ec1645ba2297: a body that cannot be parsed has an invalid format, which is a failure the NEF names with
 * its own cause; a body that is JSON, whatever its content, is for the check of the API.
 * TS 29.500 V19.7.1 clause 5.2.7.2: “INVALID_MSG_FORMAT | 400 Bad Request | The HTTP request has an invalid format.”
 */
static void test_malformed_body_06fc8968b79c(void)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    ogs_assert(request);
    CHECK(!nef_request_body_malformed(request));
    request->http.content = ogs_strdup("{\"afId\":\"af\"}");
    request->http.content_length = strlen(request->http.content);
    CHECK(!nef_request_body_malformed(request));
    ogs_free(request->http.content);
    request->http.content = ogs_strdup("[1,2]");
    request->http.content_length = strlen(request->http.content);
    CHECK(!nef_request_body_malformed(request));
    ogs_free(request->http.content);
    request->http.content = ogs_strdup("{\"afId\":");
    request->http.content_length = strlen(request->http.content);
    CHECK(nef_request_body_malformed(request));
    ogs_free(request->http.content);
    request->http.content = ogs_strdup("not json");
    request->http.content_length = strlen(request->http.content);
    CHECK(nef_request_body_malformed(request));
    ogs_free(request->http.content);
    request->http.content = ogs_strdup("");
    request->http.content_length = 0;
    CHECK(!nef_request_body_malformed(request));
    ogs_sbi_request_free(request);
}

/* A request of an AF as the HTTP/2 server hands it over: the header names are in lower case */
static ogs_sbi_request_t *af_request(const char *method, const char *accept, const char *content_length, const char *body)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup("/3gpp-mbs-session/v1/mbs-sessions");
    if (accept)
        ogs_sbi_header_set(request->http.headers, "accept", accept);
    if (content_length)
        ogs_sbi_header_set(request->http.headers, "content-length", content_length);
    if (body) {
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
    }
    return request;
}

static void request_expect(const char *what, ogs_sbi_request_t *request, int64_t now, int status, const char *retry_after)
{
    ogs_sbi_response_t *response = nef_request_check(request, now);
    const char *got;
    char text[32];

    checks++;
    if ((!response && status != 0) || (response && response->status != status)) {
        failures++;
        fprintf(stderr, "FAIL [%s]: status %d, expected %d\n", what, response ? response->status : 0, status);
    }
    if (response) {
        snprintf(text, sizeof(text), "\"status\":%d", status);
        checks++;
        if (!response->http.content || !strstr(response->http.content, text)) {
            failures++;
            fprintf(stderr, "FAIL [%s]: no ProblemDetails of status %d\n", what, status);
        }
        got = ogs_sbi_oauth2_header_get(response->http.headers, "Retry-After");
        checks++;
        if ((got == NULL) != (retry_after == NULL) || (got && retry_after && strcmp(got, retry_after) != 0)) {
            failures++;
            fprintf(stderr, "FAIL [%s]: Retry-After [%s], expected [%s]\n", what, got ? got : "(none)", retry_after ? retry_after : "(none)");
        }
        ogs_sbi_response_free(response);
    }
    ogs_sbi_request_free(request);
}

/*
 * Cases 70b0444f323b, 362a9952a498, 64ed13941712, df2ec8f35ffd, 06fc8968b79c and ec1645ba2297: the mandatory error codes of table 5.2.6-1
 * of TS 29.122 for the northbound APIs of the NEF: 406 for a GET whose Accept the NEF cannot satisfy, 411 for a POST, PUT or PATCH
 * with a body and no Content-Length, 429 when the rate of requests is over the limit that is configured (off by default), and the
 * Allow header of a 405.
 * TS 29.522 V19.7.0 clause 5.20.2.4.3.1: “The mandatory HTTP error status code for the GET method listed in table 5.2.6-1 of 3GPP TS 29.122 [4] also apply.”
 * TS 29.522 V19.7.0 clause 5.20.2.2.3.1: “The mandatory HTTP error status code for the POST method listed in table 5.2.6-1 of 3GPP TS 29.122 [4] also apply.”
 * TS 29.522 V19.7.0 clause 5.20.2.3.3.1: “The mandatory HTTP error status code for the PATCH method listed in table 5.2.6-1 of 3GPP TS 29.122 [4] also apply.”
 * TS 29.522 V19.7.0 clause 5.20.2.3.3.3: “The mandatory HTTP error status code for the DELETE method listed in Table 5.2.6-1 of 3GPP TS 29.122 [4] also apply.”
 * TS 29.522 V19.7.0 clause 5.29.7.1: “Protocol errors and application errors specified in clause 5.2.6 of 3GPP TS 29.122 [4] shall be supported for the HTTP status codes specified in table 5.2.6-1 of 3GPP TS 29.122 [4].”
 * TS 29.122 V19.8.0 clause 5.2.6: “The content format provided in the "Accept" header is not acceptable by the server.”
 * TS 29.122 V19.8.0 clause 5.2.6: “The code indicates that the server refuses to accept the request without a Content-Length header field.”
 * TS 29.122 V19.8.0 clause 5.2.6: “The code indicates that due to excessive traffic which, if continued over time, may lead to (or may increase) an overload situation.”
 * TS 29.122 V19.8.0 clause 5.2.6: “The HTTP header field "Retry-After" may be added in the response to indicate how long the client has to wait before making a new request.”
 * TS 29.500 V19.7.1 clause 5.2.2.2: “This header field shall be used to indicate methods supported by the target resource.”
 */
static void test_request_checks_06fc8968b79c(void)
{
    ogs_sbi_response_t *response = NULL;
    int64_t now = 1000;
    int i;

    /* the configuration: the limit of the test configuration is 3 requests in a second, a Content-Length is required by default */
    CHECK(nef_request_max_per_second() == 3);
    CHECK(nef_request_content_length_required());
    nef_request_set(true, 0);

    /* 406: only the GET, and only when no media range of the Accept header takes the JSON the NEF answers with */
    request_expect("GET without Accept", af_request("GET", NULL, NULL, NULL), now, 0, NULL);
    request_expect("GET Accept json", af_request("GET", "application/json", NULL, NULL), now, 0, NULL);
    request_expect("GET Accept problem", af_request("GET", "application/problem+json", NULL, NULL), now, 0, NULL);
    request_expect("GET Accept any", af_request("GET", "*/*", NULL, NULL), now, 0, NULL);
    request_expect("GET Accept application any", af_request("GET", "text/html, application/*;q=0.8", NULL, NULL), now, 0, NULL);
    request_expect("GET Accept json in a list", af_request("GET", "text/html;q=0.9, application/json;q=0.5", NULL, NULL), now, 0, NULL);
    request_expect("GET Accept xml", af_request("GET", "application/xml", NULL, NULL), now, 406, NULL);
    request_expect("GET Accept text", af_request("GET", "text/html, text/plain", NULL, NULL), now, 406, NULL);
    request_expect("GET Accept json refused by q", af_request("GET", "text/html, application/json;q=0", NULL, NULL), now, 406, NULL);
    request_expect("POST Accept xml", af_request("POST", "application/xml", "2", "{}"), now, 0, NULL);

    /* 411: a body without the Content-Length header, for the POST, the PUT and the PATCH only */
    request_expect("POST body without length", af_request("POST", NULL, NULL, "{\"a\":1}"), now, 411, NULL);
    request_expect("PUT body without length", af_request("PUT", NULL, NULL, "{\"a\":1}"), now, 411, NULL);
    request_expect("PATCH body without length", af_request("PATCH", NULL, NULL, "{\"a\":1}"), now, 411, NULL);
    request_expect("POST body with length", af_request("POST", NULL, "7", "{\"a\":1}"), now, 0, NULL);
    request_expect("POST without body", af_request("POST", NULL, NULL, NULL), now, 0, NULL);
    request_expect("DELETE body without length", af_request("DELETE", NULL, NULL, "{\"a\":1}"), now, 0, NULL);
    request_expect("GET body without length", af_request("GET", NULL, NULL, "{\"a\":1}"), now, 0, NULL);
    nef_request_set(false, 0);
    request_expect("POST body without length, not required", af_request("POST", NULL, NULL, "{\"a\":1}"), now, 0, NULL);
    nef_request_set(true, 0);

    /* 429: with the limit off no request is refused for its rate; with a limit of 3 in a second the fourth is, and the next second is a new one */
    for (i = 0; i < 10; i++)
        request_expect("limit off", af_request("GET", NULL, NULL, NULL), now, 0, NULL);
    nef_request_set(true, 3);
    for (i = 0; i < 3; i++)
        request_expect("within the limit", af_request("DELETE", NULL, NULL, NULL), now + 10, 0, NULL);
    request_expect("over the limit", af_request("DELETE", NULL, NULL, NULL), now + 10, 429, "1");
    request_expect("still over the limit", af_request("GET", NULL, NULL, NULL), now + 10, 429, "1");
    request_expect("the next second", af_request("GET", NULL, NULL, NULL), now + 11, 0, NULL);
    nef_request_set(true, 0);

    /* 405 with the Allow header of the target resource */
    response = nef_method_not_allowed_response(NULL, "GET, POST");
    CHECK(response != NULL);
    if (response) {
        CHECK(response->status == OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED);
        CHECK_STR("GET, POST", ogs_sbi_oauth2_header_get(response->http.headers, "Allow"));
        CHECK(response->http.content && strstr(response->http.content, "\"status\":405"));
        ogs_sbi_response_free(response);
    }
}

static void test_media_types(void)
{
    static const char *const merge_apis[] = { "3gpp-mbs-us", "3gpp-mbs-ud-ingest", "3gpp-mbs-group-msg" };
    int i;

    CHECK_STR("application/json", nef_request_media_type("3gpp-mbs-session", "POST", "mbs-sessions"));
    CHECK_STR("application/json-patch+json", nef_request_media_type("3gpp-mbs-session", "PATCH", "mbs-sessions"));
    CHECK_STR("application/json", nef_request_media_type("3gpp-mbs-tmgi", "POST", "allocate"));
    CHECK(nef_request_media_type("3gpp-mbs-session", "GET", "mbs-sessions") == NULL);
    CHECK(nef_request_media_type("3gpp-mbs-session", "DELETE", "mbs-sessions") == NULL);
    for (i = 0; i < (int)OGS_ARRAY_SIZE(merge_apis); i++) {
        CHECK_STR("application/json", nef_request_media_type(merge_apis[i], "POST", "x"));
        CHECK_STR("application/json", nef_request_media_type(merge_apis[i], "PUT", "x"));
        CHECK_STR("application/merge-patch+json", nef_request_media_type(merge_apis[i], "PATCH", "x"));

        media_expect(merge_apis[i], merge_apis[i], "POST", "x", "application/json", "{}", 0, NULL);
        media_expect(merge_apis[i], merge_apis[i], "POST", "x", "Application/JSON; charset=utf-8", "{}", 0, NULL);
        media_expect(merge_apis[i], merge_apis[i], "POST", "x", "text/plain", "{}", 415, NULL);
        media_expect(merge_apis[i], merge_apis[i], "POST", "x", "application/x-www-form-urlencoded", "a=b", 415, NULL);
        media_expect(merge_apis[i], merge_apis[i], "POST", "x", "application/jsonx", "{}", 415, NULL);
        media_expect(merge_apis[i], merge_apis[i], "PUT", "x", "application/merge-patch+json", "{}", 415, NULL);
        media_expect(merge_apis[i], merge_apis[i], "PATCH", "x", "application/merge-patch+json", "{}", 0, NULL);
        media_expect(merge_apis[i], merge_apis[i], "PATCH", "x", "application/json-patch+json", "[]", 415, "application/merge-patch+json");
        media_expect(merge_apis[i], merge_apis[i], "PATCH", "x", "application/json", "{}", 415, "application/merge-patch+json");
    }
    media_expect("session patch", "3gpp-mbs-session", "PATCH", "mbs-sessions", "application/json-patch+json", "[]", 0, NULL);
    media_expect("session patch merge", "3gpp-mbs-session", "PATCH", "mbs-sessions", "application/merge-patch+json", "{}", 415, "application/json-patch+json");
    media_expect("session post", "3gpp-mbs-session", "POST", "mbs-sessions", "application/json-patch+json", "[]", 415, NULL);
    media_expect("tmgi", "3gpp-mbs-tmgi", "POST", "allocate", "text/xml", "<a/>", 415, NULL);
    /* nothing to reject: no body, or no Content-Type to judge the body by (the content is parsed, and refused as a bad request) */
    media_expect("no body", "3gpp-mbs-session", "POST", "mbs-sessions", "text/plain", NULL, 0, NULL);
    media_expect("no content type", "3gpp-mbs-session", "POST", "mbs-sessions", NULL, "{}", 0, NULL);
    media_expect("delete", "3gpp-mbs-session", "DELETE", "mbs-sessions", "text/plain", "x", 0, NULL);
}

/* ------------------------------------------------------------------------------------------------------------ OAuth 2.0 */

static const char *OAUTH_NRF_ID = "f7a3b1f2-0000-4000-8000-000000000001";
static const char *OAUTH_AF_ID = "f7a3b1f2-0000-4000-8000-0000000000af";
static const char *OAUTH_API_ROOT = "http://127.0.0.16:7777";

/* a key pair of the NRF (P-256) in two files in a directory of its own, as the configuration names them */
static char *oauth_key_files(char *dir, size_t dir_size, char **pub)
{
    EVP_PKEY *pkey = EVP_EC_gen("P-256");
    char *priv = NULL;
    FILE *fp;

    snprintf(dir, dir_size, "/tmp/nef-oauth2-XXXXXX");
    if (!mkdtemp(dir)) return NULL;
    priv = ogs_msprintf("%s/nrf.pem", dir);
    *pub = ogs_msprintf("%s/nrf.pub.pem", dir);
    fp = fopen(priv, "w");
    if (!fp || !pkey) return NULL;
    PEM_write_PrivateKey(fp, pkey, NULL, NULL, 0, NULL, NULL);
    fclose(fp);
    fp = fopen(*pub, "w");
    if (!fp) return NULL;
    PEM_write_PUBKEY(fp, pkey);
    fclose(fp);
    EVP_PKEY_free(pkey);
    return priv;
}

/* The access token of the NRF for an AF: audience the NEF (its NF type or its instance id), the scope, the end of its life */
static char *oauth_bearer(ogs_sbi_oauth2_key_t *key, OpenAPI_nf_type_e aud_type, const char *aud_id, const char *scope, int64_t exp)
{
    ogs_sbi_oauth2_claims_t claims;
    char *payload, *token, *header;

    memset(&claims, 0, sizeof(claims));
    claims.iss = (char *)OAUTH_NRF_ID;
    claims.sub = (char *)OAUTH_AF_ID;
    claims.is_aud = true;
    claims.aud_nf_type = aud_type;
    if (aud_id) {
        claims.aud_id[0] = (char *)aud_id;
        claims.num_of_aud_id = 1;
    }
    claims.scope = (char *)scope;
    claims.exp = exp;
    payload = ogs_sbi_oauth2_claims_build(&claims);
    token = ogs_sbi_oauth2_jws_sign(key, "nrf-key-1", payload);
    header = ogs_msprintf("Bearer %s", token);
    ogs_free(payload);
    ogs_free(token);
    return header;
}

/*
 * One request of an AF through the check of the NEF: the status of the answer (0 when the request goes on), the challenge, and the
 * cause of its ProblemDetails (NULL when it has none).
 */
static void oauth_expect(const char *what, const char *uri, const char *authorization,
        int status, const char *challenge, const char *cause)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_sbi_response_t *response;
    const char *got;
    char *needle;

    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_strdup(uri);
    if (authorization) ogs_sbi_header_set(request->http.headers, "authorization", authorization);
    response = nef_oauth2_check(request, OAUTH_API_ROOT, 1000);

    checks++;
    if ((!response && status != 0) || (response && response->status != status)) {
        failures++;
        fprintf(stderr, "FAIL [%s]: status %d, expected %d\n", what, response ? response->status : 0, status);
    }
    got = response ? ogs_sbi_oauth2_header_get(response->http.headers, "WWW-Authenticate") : NULL;
    checks++;
    if ((got == NULL) != (challenge == NULL) || (got && strcmp(got, challenge) != 0)) {
        failures++;
        fprintf(stderr, "FAIL [%s]: challenge [%s], expected [%s]\n", what, got ? got : "(none)", challenge ? challenge : "(none)");
    }
    checks++;
    if (cause) {
        needle = ogs_msprintf("\"cause\":\"%s\"", cause);
        if (!response || !response->http.content || !strstr(response->http.content, needle)) {
            failures++;
            fprintf(stderr, "FAIL [%s]: no ProblemDetails with cause %s\n", what, cause);
        }
        ogs_free(needle);
    }
    if (response) ogs_sbi_response_free(response);
    ogs_sbi_request_free(request);
}

/*
 * The access to the NEF northbound APIs is authorized by OAuth2 with the client credentials grant, a token that the AF has obtained
 * beforehand; the NEF applies the rules of an NF service producer to it: a request with no token or an invalid one is 401, a token
 * of another audience is 403 with ACCESS_TOKEN_CLAIM_MISMATCH, a token without the scope is 403 insufficient_scope.
 * TS 29.522 V19.7.0 clause 6: “When CAPIF is not supported and/or not used, the access to the NEF Northbound APIs shall be authorized by means of OAuth2 protocol (see IETF RFC 6749 [13]), based on local configuration, using the "Client Credentials" authorization grant as defined in clause 12.4 of 3GPP TS 33.501 [6].”
 * TS 29.522 V19.7.0 clause 6: “When OAuth2 is used, a client shall obtain a "token" from the authorization server prior to consuming services offered by any NEF Northbound API.”
 * TS 33.501 V19.7.0 clause 12.4: “The NEF shall authorize the requests from AF using OAuth-based authorization mechanism, the specific authorization mechanisms shall follow the provisions given in RFC 6749 [43].”
 * TS 29.500 V19.7.1 clause 6.7.3: “If an NF service producer rejects an API request without the OAuth2.0 access token or an API request with an invalid OAuth2.0 access token, it shall return the HTTP "401 Unauthorized" status code together with the "WWW-Authenticate" header as specified in IETF RFC 9110 [11], where:”
 * TS 29.500 V19.7.1 clause 6.7.3: “If an NF service producer rejects an API request with an OAuth2.0 access token not having the required scopes to invoke the service operation, it shall return the HTTP "403 Forbidden" status code together with the "WWW-Authenticate" header, where:”
 * TS 29.500 V19.7.1 clause 6.7.3: “For the notify operation of subscribe/notify semantics service operations, in this release of this specification OAuth 2.0 access token is not used.”
 * The scope of the token is the service name of the API.
 * TS 29.522 V19.7.0 clause 7.2: “The NEF northbound APIs do not define any scopes for OAuth2 authorization in the present specification.”
 * TS 29.500 V19.7.1 clause 6.7.3: “- the service name of the NF Service; this scope grants generic access to a given API, for those operations on resources that don't require a specific authorization, or”
 * TS 29.510 names the services that the NEF offers, two of them differently from the API URI, so a token of either name is taken.
 * TS 29.510 V19.8.0 clause 6.1.6.3.11: “"3gpp-mb-us" | MBS User Service service offered by the NEF”
 * TS 29.522 V19.7.0 clause 5.26.1: “"apiName" shall be set to "3gpp-mbs-us".”
 */
static void test_oauth2_northbound(void)
{
    static const struct { const char *uri_name; const char *service_name; } apis[] = {
        { "3gpp-mbs-us", "3gpp-mb-us" },
        { "3gpp-mbs-ud-ingest", "3gpp-mb-ud-ingest" },
        { "3gpp-mbs-tmgi", "3gpp-mbs-tmgi" },
        { "3gpp-mbs-session", "3gpp-mbs-session" },
        { "3gpp-mbs-group-msg", "3gpp-mbs-group-msg" },
    };
    ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();
    char dir[40], *pub = NULL, *priv, cmd[64];
    ogs_sbi_oauth2_key_t *key;
    const char *self_id = ogs_sbi_self()->nf_instance->id;
    int i;

    priv = oauth_key_files(dir, sizeof(dir), &pub);
    CHECK(priv != NULL);
    if (!priv) return;
    key = ogs_sbi_oauth2_key_load_private(priv);
    CHECK(key != NULL);

    /* the NEF is set up to accept the tokens of one NRF, by its key */
    config->issuer = OAUTH_NRF_ID;
    config->issuer_public_key = pub;

    /* nothing changes without "oauth2.require_token": a request with no token goes on */
    config->require_token = false;
    oauth_expect("switch off", "/3gpp-mbs-session/v1/mbs-sessions", NULL, 0, NULL, NULL);
    config->require_token = true;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(apis); i++) {
        char *uri = ogs_msprintf("/%s/v1/resources/1", apis[i].uri_name);
        char *challenge = ogs_msprintf("Bearer realm=\"%s/%s/v1\"", OAUTH_API_ROOT, apis[i].uri_name);
        char *invalid = ogs_msprintf("%s, error=\"invalid_token\"", challenge);
        char *insufficient = ogs_msprintf("%s, error=\"insufficient_scope\", scope=\"%s\"", challenge, apis[i].uri_name);
        char *good, *other;

        /* no token, a token that is not a bearer token, and one that is not a token */
        oauth_expect(apis[i].uri_name, uri, NULL, 401, challenge, NULL);
        oauth_expect(apis[i].uri_name, uri, "Basic dXNlcjpwYXNz", 401, challenge, NULL);
        oauth_expect(apis[i].uri_name, uri, "Bearer abc", 401, invalid, NULL);

        /* a token of the service name of the API, for the NEF by its NF type or by its instance id */
        good = oauth_bearer(key, OpenAPI_nf_type_NEF, NULL, apis[i].uri_name, 1060);
        oauth_expect(apis[i].uri_name, uri, good, 0, NULL, NULL);
        ogs_free(good);
        good = oauth_bearer(key, OpenAPI_nf_type_NEF, self_id, apis[i].uri_name, 1060);
        oauth_expect(apis[i].uri_name, uri, good, 0, NULL, NULL);
        ogs_free(good);
        /* the name of TS 29.510 where it differs from the API URI */
        good = oauth_bearer(key, OpenAPI_nf_type_NEF, NULL, apis[i].service_name, 1060);
        oauth_expect(apis[i].service_name, uri, good, 0, NULL, NULL);
        ogs_free(good);

        /* expired: the token is invalid */
        good = oauth_bearer(key, OpenAPI_nf_type_NEF, NULL, apis[i].uri_name, 1000);
        oauth_expect(apis[i].uri_name, uri, good, 401, invalid, NULL);
        ogs_free(good);

        /* another audience: another NF type, or the instance id of another NF */
        good = oauth_bearer(key, OpenAPI_nf_type_UDM, NULL, apis[i].uri_name, 1060);
        oauth_expect(apis[i].uri_name, uri, good, 403, invalid, "ACCESS_TOKEN_CLAIM_MISMATCH");
        ogs_free(good);
        good = oauth_bearer(key, OpenAPI_nf_type_NEF, OAUTH_NRF_ID, apis[i].uri_name, 1060);
        oauth_expect(apis[i].uri_name, uri, good, 403, invalid, "ACCESS_TOKEN_CLAIM_MISMATCH");
        ogs_free(good);

        /* the scope of another API of the NEF: 403 with the scope that is needed */
        other = ogs_strdup(apis[(i + 1) % OGS_ARRAY_SIZE(apis)].uri_name);
        good = oauth_bearer(key, OpenAPI_nf_type_NEF, NULL, other, 1060);
        oauth_expect(apis[i].uri_name, uri, good, 403, insufficient, NULL);
        ogs_free(good);
        ogs_free(other);

        ogs_free(uri);
        ogs_free(challenge);
        ogs_free(invalid);
        ogs_free(insufficient);
    }

    /* the notifications to the NEF and the objects that the MBSTF pulls are no northbound API: no token is asked for */
    oauth_expect("notification", "/nnef-callback/v1/mbs-session-status-notify/1", NULL, 0, NULL, NULL);
    oauth_expect("object", "/nnef-object/v1/1", NULL, 0, NULL, NULL);
    oauth_expect("a path that is no API", "/something/v1/else", NULL, 0, NULL, NULL);

    config->require_token = false;
    ogs_sbi_oauth2_final();
    ogs_sbi_oauth2_key_free(key);
    ogs_free(priv);
    ogs_free(pub);
    snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
    if (system(cmd) != 0) fprintf(stderr, "cannot remove %s\n", dir);
}

/*
 * The NEF is the producer of the scope that the AF asks the NRF for, so, when it requires a token, its NF profile lists the services
 * it offers, under the names of TS 29.510; the AF is the consumer they are allowed to.
 * TS 29.510 V19.8.0 clause 6.1.6.3.11: “"3gpp-mbs-session" | Nnef_MBSSession Service offered by the NEF”
 * TS 29.510 V19.8.0 clause 6.1.6.3.11: “"3gpp-mbs-group-msg" | MBS Group Message Delivery service offered by the NEF”
 * TS 29.510 V19.8.0 clause 6.1.6.3.11: “"3gpp-mb-ud-ingest" | MBS User Data Ingest Session service offered by the NEF”
 * TS 29.510 V19.8.0 Table 6.1.6.3.11-1: “"3gpp-iptvconfiguration" | Nnef_IPTV_configuration Service offered by the NEF”
 */
static void test_oauth2_nf_services(void)
{
    ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_self()->nf_instance;
    static const OpenAPI_service_name_e services[] = {
        OpenAPI_service_name__3gpp_mb_us, OpenAPI_service_name__3gpp_mb_ud_ingest, OpenAPI_service_name__3gpp_mbs_tmgi,
        OpenAPI_service_name__3gpp_mbs_session, OpenAPI_service_name__3gpp_mbs_group_msg,
        OpenAPI_service_name__3gpp_iptvconfiguration,
    };
    int i;
    ogs_sbi_nf_service_t *service;

    /* off: no NF service (test_nf_profile) */
    config->require_token = false;
    nef_oauth2_build_nf_services(nf_instance);
    for (i = 0; i < (int)OGS_ARRAY_SIZE(services); i++)
        CHECK(ogs_sbi_nf_service_find_by_name(nf_instance, services[i]) == NULL);

    config->require_token = true;
    nef_oauth2_build_nf_services(nf_instance);
    for (i = 0; i < (int)OGS_ARRAY_SIZE(services); i++) {
        service = ogs_sbi_nf_service_find_by_name(nf_instance, services[i]);
        CHECK(service != NULL);
        if (!service) continue;
        CHECK(service->num_of_version == 1);
        CHECK(service->num_of_allowed_nf_type == 1 && service->allowed_nf_type[0] == OpenAPI_nf_type_AF);
    }
    /* a second call does not list them twice */
    nef_oauth2_build_nf_services(nf_instance);
    i = 0;
    ogs_list_for_each(&nf_instance->nf_service_list, service) i++;
    CHECK(i == (int)OGS_ARRAY_SIZE(services));

    config->require_token = false;
}

/*
 * TS 29.122 V19.8.0 clause 5.2.6: “The protocol and application errors in clause 5.2.7.2 of 3GPP TS 29.500 [44] are applicable for the above status codes for the APIs.”
 * TS 29.500 V19.7.1 clause 5.2.7.2: “The request is rejected due to excessive traffic which, if continued over time, may lead to (or may increase) an overload situation of the NF instance.”
 * TS 29.500 V19.7.1 clause 5.2.7.2: “The request is rejected due to unspecified reason at the NF.”
 * TS 29.500 V19.7.1 clause 5.2.7.2: “The request is rejected due to the receipt of an 5xx error from an inbound server that the NF Service Producer accessed while attempting to fulfil the request (see clause 6.4.2.1).”
 * TS 29.500 V19.7.1 clause 5.2.7.2: “The NF service instance experiences congestion and performs overload control, which does not allow the request to be processed.”
 * The errors of the NEF carry the cause of the table that fits their status: 429 NF_CONGESTION_RISK, 500 UNSPECIFIED_NF_FAILURE,
 * 502 INBOUND_SERVER_ERROR and 503 NF_SERVICE_CONGESTION; the statuses that have no cause of that kind have none.
 */
static void test_error_causes_06fc8968b79c_ec1645ba2297(void)
{
    ogs_sbi_response_t *response = NULL;
    int i;

    CHECK(!strcmp(nef_error_cause_default(429), "NF_CONGESTION_RISK"));
    CHECK(!strcmp(nef_error_cause_default(500), "UNSPECIFIED_NF_FAILURE"));
    CHECK(!strcmp(nef_error_cause_default(502), "INBOUND_SERVER_ERROR"));
    CHECK(!strcmp(nef_error_cause_default(503), "NF_SERVICE_CONGESTION"));
    CHECK(!strcmp(nef_error_cause_default(504), "TARGET_NF_NOT_REACHABLE"));
    CHECK(nef_error_cause_default(400) == NULL);
    CHECK(nef_error_cause_default(404) == NULL);
    CHECK(nef_error_cause_default(411) == NULL);

    /* the cause that nef_relay_send_error() puts in the answer: the one its caller gives, else the default of the status code */
    CHECK(!strcmp(nef_relay_error_cause(500, NULL), "UNSPECIFIED_NF_FAILURE"));
    CHECK(!strcmp(nef_relay_error_cause(502, NULL), "INBOUND_SERVER_ERROR"));
    CHECK(!strcmp(nef_relay_error_cause(503, NULL), "NF_SERVICE_CONGESTION"));
    CHECK(!strcmp(nef_relay_error_cause(504, NULL), "TARGET_NF_NOT_REACHABLE"));
    CHECK(!strcmp(nef_relay_error_cause(500, "NF_FAILOVER"), "NF_FAILOVER"));
    CHECK(!strcmp(nef_relay_error_cause(504, "TIMED_OUT_REQUEST"), "TIMED_OUT_REQUEST"));
    CHECK(nef_relay_error_cause(404, NULL) == NULL);
    CHECK(!strcmp(nef_relay_error_cause(404, "MBS_SESSION_CONTEXT_NOT_FOUND"), "MBS_SESSION_CONTEXT_NOT_FOUND"));

    /* the 429 of the rate limit has the cause in its ProblemDetails */
    nef_request_set(true, 1);
    for (i = 0; i < 2; i++) {
        ogs_sbi_request_t *request = af_request("DELETE", NULL, NULL, NULL);

        response = nef_request_check(request, 5000);
        ogs_sbi_request_free(request);
        if (i == 0)
            CHECK(response == NULL);
    }
    CHECK(response != NULL && response->status == 429);
    CHECK(response && response->http.content && strstr(response->http.content, "\"cause\":\"NF_CONGESTION_RISK\""));
    if (response)
        ogs_sbi_response_free(response);
    nef_request_set(true, 0);
}

/* The answer of nef_request_check() to a request of an API as the status and the cause; 0 and NULL for no answer */
static int unavailable_answer(const char *uri, char **cause)
{
    ogs_sbi_request_t *request = af_request("GET", NULL, NULL, NULL);
    ogs_sbi_response_t *response;
    int status = 0;

    ogs_free(request->h.uri);
    request->h.uri = ogs_strdup(uri);
    if (*cause)
        ogs_free(*cause);
    *cause = NULL;
    response = nef_request_check(request, 7000);
    ogs_sbi_request_free(request);
    if (response) {
        cJSON *json = response->http.content ? cJSON_Parse(response->http.content) : NULL;
        cJSON *item = json ? cJSON_GetObjectItemCaseSensitive(json, "cause") : NULL;

        status = response->status;
        if (item && cJSON_IsString(item))
            *cause = ogs_strdup(item->valuestring);
        if (json)
            cJSON_Delete(json);
        ogs_sbi_response_free(response);
    }
    return status;
}

/*
 * TS 29.500 V19.7.1 clause 5.2.7.2: “The request is rejected due to the unavailability of the NF, and the requester may trigger an immediate re-selection of an alternative NF based on this information.”
 * TS 29.500 V19.7.1 clause 5.2.7.2: “The request is rejected due to the unavailability of the NF service, and the requester may trigger an immediate re-selection of an alternative NF service based on this information.”
 * An NEF that the operator has put out of service answers every request of its APIs with 500 and NF_FAILOVER; one of its APIs, with 500
 * and NF_SERVICE_FAILOVER, and the other APIs are served. The NF comes before the service, and nothing is out of service by default.
 */
static void test_unavailable_c589b1b78d9e(void)
{
    char *cause = NULL;

    nef_request_set(true, 0);
    CHECK(unavailable_answer("/3gpp-mbs-session/v1/mbs-sessions", &cause) == 0);

    CHECK(nef_request_parse_unavailable("3gpp-mbs-session") == OGS_OK);
    CHECK(unavailable_answer("/3gpp-mbs-session/v1/mbs-sessions", &cause) == 500);
    CHECK_STR("NF_SERVICE_FAILOVER", cause);
    CHECK(unavailable_answer("/3gpp-mbs-tmgi/v1/tmgi-allocate", &cause) == 0);
    CHECK(unavailable_answer("/3gpp-mbs-us/v1/mbs-user-services", &cause) == 0);

    /* several, separated by a comma or blanks */
    CHECK(nef_request_parse_unavailable("3gpp-mbs-tmgi, 3gpp-mbs-us 3gpp-mbs-group-msg") == OGS_OK);
    CHECK(unavailable_answer("/3gpp-mbs-tmgi/v1/tmgi-allocate", &cause) == 500);
    CHECK_STR("NF_SERVICE_FAILOVER", cause);
    CHECK(unavailable_answer("/3gpp-mbs-us/v1/mbs-user-services", &cause) == 500);
    CHECK(unavailable_answer("/3gpp-mbs-group-msg/v1/deliveries", &cause) == 500);
    CHECK(unavailable_answer("/3gpp-mbs-session/v1/mbs-sessions", &cause) == 0);
    CHECK(unavailable_answer("/3gpp-mbs-ud-ingest/v1/sessions", &cause) == 0);

    /* the NF: every API, and before the service */
    CHECK(nef_request_parse_unavailable("3gpp-mbs-session nf") == OGS_OK);
    CHECK(unavailable_answer("/3gpp-mbs-session/v1/mbs-sessions", &cause) == 500);
    CHECK_STR("NF_FAILOVER", cause);
    CHECK(unavailable_answer("/3gpp-mbs-tmgi/v1/tmgi-allocate", &cause) == 500);
    CHECK_STR("NF_FAILOVER", cause);

    /* a name that is neither the NF nor an API of the NEF is refused, and what was set stays */
    CHECK(nef_request_parse_unavailable("nmbsmf-mbssession") == OGS_ERROR);
    CHECK(nef_request_parse_unavailable("") == OGS_ERROR);
    CHECK(unavailable_answer("/3gpp-mbs-tmgi/v1/tmgi-allocate", &cause) == 500);

    /* the request is answered before the limit counts it */
    nef_request_set_unavailable(false, 0);
    nef_request_set(true, 1);
    CHECK(unavailable_answer("/3gpp-mbs-session/v1/mbs-sessions", &cause) == 0);
    CHECK(nef_request_parse_unavailable("nf") == OGS_OK);
    CHECK(unavailable_answer("/3gpp-mbs-session/v1/mbs-sessions", &cause) == 500);
    CHECK(unavailable_answer("/3gpp-mbs-session/v1/mbs-sessions", &cause) == 500);
    nef_request_set_unavailable(false, 0);
    nef_request_set(true, 0);
    CHECK(unavailable_answer("/3gpp-mbs-session/v1/mbs-sessions", &cause) == 0);
    if (cause)
        ogs_free(cause);
}

/*
 * TS 29.532 V19.3.0 clause 5.3.2.3.1: “If the "indication that the PCF has to be contacted" shall be conveyed in the update request as defined in 3GPP TS 23.247 [14], the NF service consumer shall include the corresponding "contactPcfInd" attribute within the set of requested modifications.” (case 37ff23ade4df)
 * The NEF that has to convey the indication that the PCF has to be contacted adds it to the set of requested modifications that
 * it sends to the MB-SMF, with the modifications of the AF kept and in their order; there is nothing to add it to when there are none.
 */
static void test_37ff23ade4df_the_indication_is_in_the_set_of_requested_modifications(void)
{
    CHECK(json_is(nef_session_patch_contact_pcf("[{\"op\":\"replace\",\"path\":\"/mbsServInfo\",\"value\":{}},"
            "{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":{}}]"),
            "[{\"op\":\"replace\",\"path\":\"/mbsServInfo\",\"value\":{}},{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":{}},"
            "{\"op\":\"add\",\"path\":\"/contactPcfInd\",\"value\":true}]"));
    CHECK(nef_session_patch_contact_pcf(NULL) == NULL);
}

int main(void)
{
    if (nef_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NEF context\n");
        return 2;
    }

    test_nf_profile();
    test_api_names();
    test_api_lookup();
    test_ingest_session_lookup();
    test_ingest_session_required();
    test_reference_mapping();
    test_cd3bcebbdd17_ingest_features();
    test_ingest_gated_attributes();
    test_ingest_request_mapping();
    test_status_subscription_api();
    test_callback_uri();
    test_notification_request();
    test_8935e79d2c43_tmgi_requests();
    test_tmgi_response_wrap();
    test_3498352d7264_4bcec909c402_fb96e0b06585_tmgi_checks();
    test_tmgi_area_checks_ad61cc41925d();
    test_tmgi_area_selection_ad61cc41925d();
    test_6b00a42d6640_tmgi_area_too_large_920ac39a9078();
    test_tmgi_expiry_tracking();
    test_tmgi_expiry_timer();
    test_session_route();
    test_session_checks();
    test_f3e1eccdf2f7_session_features();
    test_session_5mbs2();
    test_0c8ad09053d6_session_translation();
    test_23d3c7b4fe01_the_part_of_an_element_in_the_tiles_that_the_reduced_area_holds_is_told();
    test_722c8f8947de_the_update_answer_names_the_reduced_area_in_the_external_form_of_the_update();
    test_session_policy_authorization();
    test_37ff23ade4df_the_indication_is_in_the_set_of_requested_modifications();
    test_session_pcf_binding();
    test_session_pcf_binding_indication_936d728d6b();
    test_session_pcf_routing_binding_d957f8104333();
    test_966ec8456d24_session_area_910069203cdd();
    test_session_area_patch_734f808d726f();
    test_c6544a12872c_session_error_causes_362a9952a498();
    test_session_subsc_of_creation_4e18911085f7();
    test_session_pcf_patch_inside_a07bc3fb1cd3();
    test_error_names_the_invalid_ie_06fc8968b79c();
    test_malformed_body_06fc8968b79c();
    test_request_checks_06fc8968b79c();
    test_error_causes_06fc8968b79c_ec1645ba2297();
    test_unavailable_c589b1b78d9e();
    test_groupmsg_route();
    test_groupmsg_checks();
    test_groupmsg_representation();
    test_groupmsg_provisioning();
    test_groupmsg_update();
    test_groupmsg_redcap_538d61aac182();
    test_groupmsg_patch_mandatory_members_538d61aac182();
    test_groupmsg_announcement_a1c71ecc3b38();
    test_625f06dc9bed_passed_back_is_provisioned_besides_the_modes_of_the_operator();
    test_625f06dc9bed_the_wait_is_for_a_delivery_that_starts_now_and_is_not_established();
    test_area_table_6cf1317690b2();
    test_area_ntn_isa_f5505576c30e();
    test_groupmsg_external_area_create_6cf1317690b2();
    test_groupmsg_area_without_mbs_2b2e6a4aa637();
    test_groupmsg_external_area_update_39fdac2b6ff2();
    test_groupmsg_status();
    test_location_segment();
    test_required_attributes();
    test_merge_patch();
    test_build_producer_request();
    test_resources();
    test_af_authorization();
    test_media_types();
    test_oauth2_northbound();
    test_oauth2_nf_services();

    nef_context_final();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
