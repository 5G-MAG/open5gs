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
 * Cases 76af33c03e38 and a13fa1f87ec3: the MBSTMGI API is not a relay of the same data types: the NEF takes the tmgiParams of the
 * TmgiAllocRequest to the Nmbsmf_TMGI allocation (POST /tmgi of the MB-SMF) and the tmgis of the TmgiDeallocRequest to its
 * deallocation (DELETE /tmgi with the tmgi-list query parameter).
 * TS 29.522 V19.7.0 clause 4.4.29.2.3: “If the AF is authorized, the NEF shall convey this MBS TMGI(s) deallocation request to the MB-SMF using the Nmbsmf_TMGI service API as defined in 3GPP TS 29.532 [52].”
 */
static void test_tmgi_requests(void)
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
static void test_tmgi_checks(void)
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

    doc = cJSON_Parse("{\"afId\":\"af\",\"tmgiParams\":{},\"mbsServiceArea\":{}}");
    CHECK(nef_tmgi_check_allocate(doc, &detail, &cause) == 501);
    CHECK_STR("mbsServiceArea", detail);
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
    test_status_subscription_api();
    test_callback_uri();
    test_notification_request();
    test_tmgi_requests();
    test_tmgi_response_wrap();
    test_tmgi_checks();
    test_tmgi_expiry_tracking();
    test_tmgi_expiry_timer();
    test_location_segment();
    test_required_attributes();
    test_merge_patch();
    test_build_producer_request();
    test_resources();
    test_af_authorization();

    nef_context_final();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
