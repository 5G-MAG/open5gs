/*
 * Unit tests of the Npcf_MBSPolicyAuthorization service of the PCF (src/pcf/mbs-policy.c and the message handling of
 * lib/sbi): the MBS Application Session Context operations of TS 29.537 clause 5.3 and the bodies of clause 6.2. They
 * need no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test pcf-mbs-auth`. A test carries the
 * board case id of the sentence it checks in its name.
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "mbs-policy.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_INT(expected, actual) do { \
    long e_ = (long)(expected), a_ = (long)(actual); \
    checks++; \
    if (e_ != a_) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected %ld got %ld\n", __FILE__, __LINE__, e_, a_); \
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

#define SESSION "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000002\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}"
#define FLOW "\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 224.0.0.1 5004\"]"
#define AUDIO_COMP(num, bw) \
    "\"" #num "\":{\"mbsMedCompNum\":" #num "," FLOW ",\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\",\"maxReqMbsBwDl\":\"" bw "\"}}"
#define SERV_INFO(comps) "\"mbsServInfo\":{\"mbsMediaComps\":{" comps "}}"

static cJSON *json_or_die(const char *json)
{
    cJSON *item = cJSON_Parse(json);

    if (!item) {
        fprintf(stderr, "bad test JSON: %s\n", json);
        exit(2);
    }
    return item;
}

static OpenAPI_mbs_app_session_ctxt_t *app_ctxt(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_app_session_ctxt_t *data = OpenAPI_mbs_app_session_ctxt_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) {
        fprintf(stderr, "test JSON is not an MbsAppSessionCtxt: %s\n", json);
        exit(2);
    }
    return data;
}

static OpenAPI_mbs_app_session_ctxt_patch_t *app_patch(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_app_session_ctxt_patch_t *data = OpenAPI_mbs_app_session_ctxt_patch_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) {
        fprintf(stderr, "test JSON is not an MbsAppSessionCtxtPatch: %s\n", json);
        exit(2);
    }
    return data;
}

static OpenAPI_mbs_policy_ctxt_data_t *policy_ctxt(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_policy_ctxt_data_t *data = OpenAPI_mbs_policy_ctxt_data_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) exit(2);
    return data;
}

static void *map_get(OpenAPI_list_t *list, const char *key)
{
    OpenAPI_lnode_t *node;

    if (!list) return NULL;
    OpenAPI_list_for_each(list, node) {
        OpenAPI_map_t *kv = node->data;
        if (kv->key && !strcmp(kv->key, key)) return kv;
    }
    return NULL;
}

static int map_count(OpenAPI_list_t *list) { return list ? list->count : 0; }

static uint64_t bps(const char *s) { return s ? ogs_sbi_bitrate_from_string((char *)s) : 0; }

/* The MBS Policy Decision that the PCF holds for the MBS session of SESSION */
static const OpenAPI_mbs_policy_decision_t *held_decision(void)
{
    OpenAPI_mbs_policy_ctxt_data_t *req = policy_ctxt("{" SESSION "}");
    char *key = pcf_mbs_session_key(req->mbs_session_id, false, 0);
    const OpenAPI_mbs_policy_decision_t *decision = pcf_mbs_authorized_decision(key);

    OpenAPI_mbs_policy_ctxt_data_free(req);
    ogs_free(key);
    return decision;
}

static OpenAPI_mbs_qos_dec_t *held_qos(const char *id)
{
    const OpenAPI_mbs_policy_decision_t *decision = held_decision();
    OpenAPI_map_t *kv = decision ? map_get(decision->mbs_qos_decs, id) : NULL;

    return kv ? kv->value : NULL;
}

static char *create_ok(const char *json, pcf_mbs_answer_t *answer)
{
    OpenAPI_mbs_app_session_ctxt_t *req = app_ctxt(json);

    memset(answer, 0, sizeof(*answer));
    pcf_mbs_appctx_create(req, answer);
    OpenAPI_mbs_app_session_ctxt_free(req);
    return answer->appctx ? ogs_strdup(answer->appctx->id) : NULL;
}

static void create_fails(const char *json, int status, const char *cause)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_app_session_ctxt_t *req = app_ctxt(json);

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_create(req, &answer);
    OpenAPI_mbs_app_session_ctxt_free(req);
    CHECK_INT(status, answer.status);
    CHECK(answer.cause != NULL);
    if (answer.cause) CHECK_STR(cause, answer.cause);
    CHECK(answer.app_data == NULL);
    CHECK(answer.appctx == NULL);
    CHECK(held_decision() == NULL);
    pcf_mbs_answer_clear(&answer);
}

static void delete_ctx(const char *id)
{
    pcf_mbs_answer_t answer;

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_delete(id, &answer);
    pcf_mbs_answer_clear(&answer);
}

static void update_ctx(const char *id, const char *json, int status, bool contact, pcf_mbs_answer_t *answer)
{
    OpenAPI_mbs_app_session_ctxt_patch_t *req = app_patch(json);

    memset(answer, 0, sizeof(*answer));
    pcf_mbs_appctx_update(id, req, answer);
    OpenAPI_mbs_app_session_ctxt_patch_free(req);
    CHECK_INT(status, answer->status);
    if (status == OGS_SBI_HTTP_STATUS_OK) {
        CHECK(answer->app_data != NULL);
        if (answer->app_data) {
            CHECK(answer->app_data->is_contact_pcf_ind);
            CHECK_INT(contact ? 1 : 0, answer->app_data->contact_pcf_ind);
        }
    } else if (status == OGS_SBI_HTTP_STATUS_NO_CONTENT) {
        CHECK(answer->app_data == NULL);
    }
}

/*
 * The bodies of clause 6.2, as the SBI library reads and writes them.
 * TS 29.537 V19.4.0 clause 6.2.3.2.3.1: “Contains the parameters to create an Individual MBS Application Session Context for MBS policy authorization.” (case 2872abb0c88f)
 * TS 29.537 V19.4.0 clause 6.2.3.3.3.2: “Contains the parameters to request the modification of an existing Individual MBS Application Session Context resource.” (case 54ca311ee47b)
 * TS 29.537 V19.4.0 clause 6.2.3.2.3.1: “Successful case. An Individual MBS Application Session Context resource is successfully created and a representation of the created resource is returned in the response body. A Location header field containing the URI of the created resource is also included.” (case 37d8ddd19acc)
 * TS 29.537 V19.4.0 clause 6.2.3.3.3.2: “Successful case. The corresponding Individual MBS Application Session Context resource is successfully modified and a representation of the updated resource is returned in the response body.” (case 096eac999da8)
 */
static void test_wire_contexts_2872abb0c88f(void)
{
    ogs_sbi_message_t message, parsed;
    ogs_sbi_request_t *request;
    ogs_sbi_response_t *response;
    OpenAPI_mbs_app_session_ctxt_t *ctx;
    OpenAPI_mbs_app_session_ctxt_patch_t *patch;

    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);

    /* POST {apiRoot}/npcf-mbspolicyauth/v1/contexts */
    ctx = app_ctxt("{" SESSION "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) ",\"dnn\":\"mbs\",\"suppFeat\":\"1\"}");
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_npcf_mbspolicyauth);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_CONTEXTS;
    message.MbsAppSessionCtxt = ctx;
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    OpenAPI_mbs_app_session_ctxt_free(ctx);
    if (!request) return;
    CHECK_STR("npcf-mbspolicyauth", request->h.service.name);
    CHECK_STR("contexts", request->h.resource.component[0]);
    CHECK(request->http.content && strstr(request->http.content, "\"mbsSessionId\""));
    ogs_sbi_header_free(&request->h);
    memset(&request->h, 0, sizeof(request->h));
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_strdup("/npcf-mbspolicyauth/v1/contexts");
    CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
    CHECK(parsed.MbsAppSessionCtxt != NULL);
    CHECK(parsed.MbsAppSessionCtxtPatch == NULL);
    if (parsed.MbsAppSessionCtxt) {
        CHECK(parsed.MbsAppSessionCtxt->mbs_session_id && parsed.MbsAppSessionCtxt->mbs_session_id->tmgi);
        CHECK(parsed.MbsAppSessionCtxt->mbs_serv_info != NULL);
        CHECK_STR("mbs", parsed.MbsAppSessionCtxt->dnn);
        CHECK_STR("1", parsed.MbsAppSessionCtxt->supp_feat);
    }
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    /* PATCH {apiRoot}/npcf-mbspolicyauth/v1/contexts/{contextId} with the merge patch of the MbsAppSessionCtxtPatch */
    patch = app_patch("{" SERV_INFO(AUDIO_COMP(1, "3 Mbps")) "}");
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_PATCH;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_npcf_mbspolicyauth);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_CONTEXTS;
    message.h.resource.component[1] = (char *)"4711";
    message.http.content_type = (char *)OGS_SBI_CONTENT_MERGE_PATCH_TYPE;
    message.MbsAppSessionCtxtPatch = patch;
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    OpenAPI_mbs_app_session_ctxt_patch_free(patch);
    if (!request) return;
    ogs_sbi_header_free(&request->h);
    memset(&request->h, 0, sizeof(request->h));
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_PATCH);
    request->h.uri = ogs_strdup("/npcf-mbspolicyauth/v1/contexts/4711");
    CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
    CHECK_STR("4711", parsed.h.resource.component[1]);
    CHECK(parsed.MbsAppSessionCtxtPatch != NULL);
    CHECK(parsed.MbsAppSessionCtxt == NULL);
    if (parsed.MbsAppSessionCtxtPatch) CHECK(parsed.MbsAppSessionCtxtPatch->mbs_serv_info != NULL);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    /* the 201 Created with the representation, and the 200 OK of a modification with contactPcfInd */
    ctx = app_ctxt("{" SESSION ",\"areaSessPolId\":7,\"contactPcfInd\":true}");
    memset(&message, 0, sizeof(message));
    message.MbsAppSessionCtxt = ctx;
    message.http.location = (char *)"http://pcf.example/npcf-mbspolicyauth/v1/contexts/4711";
    response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(response != NULL);
    if (!response) { OpenAPI_mbs_app_session_ctxt_free(ctx); return; }
    response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    response->h.uri = ogs_strdup("http://pcf.example/npcf-mbspolicyauth/v1/contexts");
    CHECK_INT(OGS_OK, ogs_sbi_parse_response(&parsed, response));
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, parsed.res_status);
    CHECK(parsed.MbsAppSessionCtxt != NULL);
    if (parsed.MbsAppSessionCtxt) {
        CHECK(parsed.MbsAppSessionCtxt->is_area_sess_pol_id);
        CHECK_INT(7, parsed.MbsAppSessionCtxt->area_sess_pol_id);
    }
    ogs_sbi_message_free(&parsed);
    ogs_sbi_response_free(response);

    response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_OK);
    CHECK(response != NULL);
    if (response) {
        response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_PATCH);
        response->h.uri = ogs_strdup("http://pcf.example/npcf-mbspolicyauth/v1/contexts/4711");
        CHECK_INT(OGS_OK, ogs_sbi_parse_response(&parsed, response));
        CHECK(parsed.MbsAppSessionCtxt != NULL);
        CHECK(parsed.MbsAppSessionCtxtPatch == NULL);
        if (parsed.MbsAppSessionCtxt) {
            CHECK(parsed.MbsAppSessionCtxt->is_contact_pcf_ind);
            CHECK_INT(1, parsed.MbsAppSessionCtxt->contact_pcf_ind);
        }
        ogs_sbi_message_free(&parsed);
        ogs_sbi_response_free(response);
    }
    OpenAPI_mbs_app_session_ctxt_free(ctx);
}

/*
 * TS 29.537 V19.4.0 clause 5.3.2.2.2: “the PCF shall perform MBS policy authorization based on the MBS Service Information received from the NF service consumer and the operator policies that are pre-configured at the PCF and/or the MBS Session policy control data retrieved from the UDR. Then:” (case 76a4f9a18651)
 * TS 29.537 V19.4.0 clause 5.3.2.2.2: “the PCF shall store the generated MBS policies for the MBS session together with the corresponding MBS session ID, and if applicable and the "AreaSessPolicy" feature is supported, the corresponding Area Session Policy ID for an MBS Session that is an instance of a location-dependent MBS service;” (case 04d19b73dd9a)
 * TS 29.537 V19.4.0 clause 5.3.2.2.2: “the PCF shall create a new "Individual MBS Application Session Context" resource and respond to the NF service consumer with an HTTP "201 Created" status code, including an HTTP Location header field containing the URI of the created "Individual MBS Application Session Context" resource and the response body containing a representation of the created resource within the MbsAppSessionCtxt data structure; and” (case 6ed6d5d5ccca)
 * TS 29.537 V19.4.0 clause 6.2.6.2.2: “Contains the list of the supported features defined in clause 6.2.8. This parameter shall be provided if feature negotiation needs to take place.” (case 56fde7a5f392)
 * The policies are derived as for the MB-SMF (TS 29.513 clause 7.5.2), stored with the MBS session ID, and a later Npcf_MBSPolicyControl_Create of
 * that session without service information provisions them. The answer carries the features that were negotiated.
 */
static void test_create_201_stores_policies_6ed6d5d5ccca(void)
{
    pcf_mbs_answer_t answer, pans;
    OpenAPI_mbs_policy_ctxt_data_t *preq;
    OpenAPI_mbs_qos_dec_t *qos;
    char *id;

    id = create_ok("{" SESSION "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) ",\"dnn\":\"mbs\",\"snssai\":{\"sst\":1},\"suppFeat\":\"3\"}",
            &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(id != NULL);
    if (!id) { pcf_mbs_answer_clear(&answer); return; }
    CHECK(pcf_mbs_appctx_find(id) == answer.appctx);
    CHECK(answer.app_data != NULL);
    if (answer.app_data) {
        CHECK(answer.app_data->mbs_session_id != NULL);
        CHECK(answer.app_data->mbs_serv_info != NULL);
        CHECK_STR("mbs", answer.app_data->dnn);
        CHECK(answer.app_data->snssai != NULL);
        CHECK_STR("1", answer.app_data->supp_feat);          /* AreaSessPolicy only */
        CHECK(!answer.app_data->is_area_sess_pol_id);
        CHECK(!answer.app_data->is_contact_pcf_ind);
    }
    pcf_mbs_answer_clear(&answer);

    /* the derived policies are those of the MB-SMF's table 7.5.2-1: audio 5QI 1, the requested bit rate */
    CHECK(held_decision() != NULL);
    CHECK_INT(1, map_count(held_decision() ? held_decision()->mbs_pcc_rules : NULL));
    qos = held_qos("qos-1");
    CHECK(qos != NULL);
    if (qos) {
        CHECK_INT(1, qos->_5qi);
        CHECK_INT(2000000, bps(qos->mbr_dl));
    }

    /* the MB-SMF then creates its MBS Policy Association without service information */
    preq = policy_ctxt("{" SESSION "}");
    memset(&pans, 0, sizeof(pans));
    pcf_mbs_policy_create(preq, &pans);
    OpenAPI_mbs_policy_ctxt_data_free(preq);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, pans.status);
    CHECK(pans.data && pans.data->mbs_policies);
    if (pans.data && pans.data->mbs_policies) {
        OpenAPI_map_t *kv = map_get(pans.data->mbs_policies->mbs_qos_decs, "qos-1");

        CHECK(kv != NULL);
        if (kv) CHECK_INT(1, ((OpenAPI_mbs_qos_dec_t *)kv->value)->_5qi);
    }
    if (pans.policy) {
        char *pid = ogs_strdup(pans.policy->id);

        pcf_mbs_answer_clear(&pans);
        pcf_mbs_policy_delete(pid, &pans);
        ogs_free(pid);
    }
    pcf_mbs_answer_clear(&pans);

    delete_ctx(id);
    ogs_free(id);
}

/*
 * TS 29.537 V19.4.0 clause 5.3.2.2.2: “if the "AreaSessPolicy" feature is supported and the "request for location dependent MBS session" indication was present within the "reqForLocDepMbs" attribute and set to "true", the PCF shall assign an Area Session Policy ID within the "areaSessPolId" attribute for this MBS Session as an instance of a location-dependent MBS service;” (case 3ad3077fc657)
 * TS 29.537 V19.4.0 clause 6.2.6.2.2: “This attribute may be present only in the response to an MBS Application Session Context creation request.” (case 2b0e3597b29c)
 * The Area Session Policy ID is assigned when the feature was negotiated and the indication is true, and the MBS policies are then held under it.
 * The attribute is only in the response to the creation: not in the retrieval, and the indication of the request is not echoed.
 */
static void test_create_area_session_policy_id_3ad3077fc657(void)
{
    pcf_mbs_answer_t answer;
    char *id;
    int area;

    id = create_ok("{" SESSION "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) ",\"reqForLocDepMbs\":true,\"suppFeat\":\"1\"}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(answer.app_data && answer.app_data->is_area_sess_pol_id);
    CHECK(answer.app_data && !answer.app_data->is_req_for_loc_dep_mbs);
    area = answer.app_data ? answer.app_data->area_sess_pol_id : -1;
    CHECK(area >= 0);
    /* not under the key of the MBS session without area */
    CHECK(held_decision() == NULL);
    {
        OpenAPI_mbs_policy_ctxt_data_t *preq = policy_ctxt("{" SESSION "}");
        char *key = pcf_mbs_session_key(preq->mbs_session_id, true, area);

        CHECK(pcf_mbs_authorized_decision(key) != NULL);
        ogs_free(key);
        OpenAPI_mbs_policy_ctxt_data_free(preq);
    }
    pcf_mbs_answer_clear(&answer);

    /* the retrieval does not carry it */
    if (id) {
        memset(&answer, 0, sizeof(answer));
        pcf_mbs_appctx_get(id, &answer);
        CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
        CHECK(answer.app_data && !answer.app_data->is_area_sess_pol_id);
        CHECK(answer.app_data && !answer.app_data->is_req_for_loc_dep_mbs);
        pcf_mbs_answer_clear(&answer);
        delete_ctx(id);
        ogs_free(id);
    }

    /* the feature not negotiated: no Area Session Policy ID */
    id = create_ok("{" SESSION "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) ",\"reqForLocDepMbs\":true}", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(answer.app_data && !answer.app_data->is_area_sess_pol_id);
    CHECK(held_decision() != NULL);
    pcf_mbs_answer_clear(&answer);
    if (id) { delete_ctx(id); ogs_free(id); }
}

/*
 * TS 29.537 V19.4.0 clause 5.3.2.2.2: “if the provided MBS Service Information is invalid, incorrect or insufficient for the PCF to perform MBS policy authorization, the PCF shall reject the request with an HTTP "400 Bad Request" status code including the ProblemDetails data structure with the "cause" attribute set to "INVALID_MBS_SERVICE_INFO";” (case 966e391a8bf5)
 * TS 29.537 V19.4.0 clause 5.3.2.2.2: “if the MBS IP flow(s) description provided within the MBS Service Information cannot be handled by the PCF because the restrictions defined in clause 5.3.8 of 3GPP TS 29.214 [19] are not respected, the PCF shall reject the request with an HTTP "400 Bad Request" status code including the ProblemDetails data structure with the "cause" attribute set to "FILTER_RESTRICTIONS_NOT_RESPECTED"; and” (case 261d59c71b06)
 * TS 29.537 V19.4.0 clause 5.3.2.2.2: “if the provided MBS Service Information are not authorized, the PCF shall reject the request with an HTTP "403 Forbidden" status code including the MbsExtProblemDetails data structure that shall contain:” (case 59f0552455e8)
 * No resource is created and no policy is stored for a rejected request.
 */
static void test_create_rejections_966e391a8bf5(void)
{
    pcf_mbs_config_t *config = pcf_mbs_config();
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_app_session_ctxt_t *req;
    OpenAPI_map_t *kv;

    create_fails("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{}}}", OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            "INVALID_MBS_SERVICE_INFO");
    create_fails("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," FLOW "}}}}",
            OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MBS_SERVICE_INFO");
    create_fails("{" SESSION ",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,"
            "\"mbsFlowDescs\":[\"permit in 17 from 10.0.0.1 to 224.0.0.1 5004\"],"
            "\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\"}}}}}",
            OGS_SBI_HTTP_STATUS_BAD_REQUEST, "FILTER_RESTRICTIONS_NOT_RESPECTED");

    /* not authorized: above what the operator allows; the acceptable value is returned */
    config->max_bitrate = 1000000;
    req = app_ctxt("{" SESSION "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}");
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_create(req, &answer);
    OpenAPI_mbs_app_session_ctxt_free(req);
    config->max_bitrate = 0;
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK(answer.cause != NULL);
    if (answer.cause) CHECK_STR("MBS_SERVICE_INFO_NOT_AUTHORIZED", answer.cause);
    CHECK(answer.acceptable != NULL);
    if (answer.acceptable) {
        kv = NULL;
        CHECK(cJSON_GetObjectItemCaseSensitive(answer.acceptable, "accMaxMbsBw") != NULL);
    }
    CHECK(answer.app_data == NULL);
    CHECK(held_decision() == NULL);
    pcf_mbs_answer_clear(&answer);
    (void)kv;
}

/*
 * TS 29.537 V19.4.0 clause 5.3.2.3.2: “the PCF shall update the associated "Individual MBS Application Session Context" resource accordingly and respond to the NF service consumer with either an HTTP "200 OK" status code with the response body containing a representation of the updated resource within the MbsAppSessionCtxt data structure, or an HTTP "204 No Content" status code; and” (case ec744aa66b42)
 * TS 29.537 V19.4.0 clause 5.3.2.3.2: “if the authorized MBS policies have been changed, the PCF shall include the "contactPcfInd" attribute set to "true" within the returned MbsAppSessionCtxt data structure to indicate that the PCF shall be contacted, i.e. to indicate to the NF service consumer (e.g., MB-SMF) that it needs to trigger the MBS Policy Association Update procedure, as defined in clause 5.2.2.3, to receive updated MBS policies from the PCF;” (case d69c6b267913)
 * TS 29.537 V19.4.0 clause 5.3.2.3.2: “the PCF shall store the generated updated MBS policies for the MBS session, if any, together with the corresponding MBS session ID;” (case a955e2d2aa84)
 * A PATCH that changes the authorized policies is answered 200 with contactPcfInd "true"; one that changes nothing, or has no service
 * information, is answered 204. The patch is a merge patch: a component that it does not mention stays.
 */
static void test_update_200_contact_pcf_204_ec744aa66b42(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_qos_dec_t *qos;
    char *id = create_ok("{" SESSION "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}", &answer);

    CHECK(id != NULL);
    pcf_mbs_answer_clear(&answer);
    if (!id) return;

    /* a changed bit rate: 200 with contactPcfInd, and the stored policies follow */
    update_ctx(id, "{" SERV_INFO(AUDIO_COMP(1, "4 Mbps")) "}", OGS_SBI_HTTP_STATUS_OK, true, &answer);
    CHECK(answer.app_data && answer.app_data->mbs_serv_info != NULL);
    pcf_mbs_answer_clear(&answer);
    qos = held_qos("qos-1");
    CHECK(qos != NULL);
    if (qos) CHECK_INT(4000000, bps(qos->mbr_dl));

    /* the same again: nothing changed */
    update_ctx(id, "{" SERV_INFO(AUDIO_COMP(1, "4 Mbps")) "}", OGS_SBI_HTTP_STATUS_NO_CONTENT, false, &answer);
    pcf_mbs_answer_clear(&answer);

    /* no service information in the patch: nothing to authorize */
    update_ctx(id, "{}", OGS_SBI_HTTP_STATUS_NO_CONTENT, false, &answer);
    pcf_mbs_answer_clear(&answer);

    /* a component that is added: the one that the patch does not mention stays */
    update_ctx(id, "{" SERV_INFO(AUDIO_COMP(2, "1 Mbps")) "}", OGS_SBI_HTTP_STATUS_OK, true, &answer);
    pcf_mbs_answer_clear(&answer);
    CHECK_INT(2, map_count(held_decision() ? held_decision()->mbs_pcc_rules : NULL));
    qos = held_qos("qos-1");
    CHECK(qos != NULL);
    if (qos) CHECK_INT(4000000, bps(qos->mbr_dl));
    qos = held_qos("qos-2");
    CHECK(qos != NULL);
    if (qos) CHECK_INT(1000000, bps(qos->mbr_dl));

    /* a rejected patch changes nothing */
    {
        OpenAPI_mbs_app_session_ctxt_patch_t *req = app_patch("{\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{"
                "\"mbsMedCompNum\":1,\"mbsFlowDescs\":[\"permit in 17 from 10.0.0.1 to 224.0.0.1 5004\"]}}}}");

        memset(&answer, 0, sizeof(answer));
        pcf_mbs_appctx_update(id, req, &answer);
        OpenAPI_mbs_app_session_ctxt_patch_free(req);
        CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
        if (answer.cause) CHECK_STR("FILTER_RESTRICTIONS_NOT_RESPECTED", answer.cause);
        pcf_mbs_answer_clear(&answer);
    }
    qos = held_qos("qos-1");
    CHECK(qos != NULL);
    if (qos) CHECK_INT(4000000, bps(qos->mbr_dl));

    delete_ctx(id);
    ogs_free(id);
}

/*
 * TS 29.537 V19.4.0 clause 5.3.2.3.2: “if the targeted "Individual MBS Application Session Context" resource does not exist, the PCF shall reject the request with an HTTP "404 Not Found" status code including the ProblemDetails data structure with the "cause" attribute set to "MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND";” (case c20d7e7397da)
 * TS 29.537 V19.4.0 clause 5.3.2.4.2: “If the targeted Individual MBS Application Session Context does not exist, the PCF shall reject the request with an HTTP "404 Not Found" status code including the ProblemDetails data structure with the "cause" attribute set to "MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND".” (case 4dfa82902410)
 * The same cause for the retrieval of a context that does not exist.
 */
static void test_not_found_c20d7e7397da(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_app_session_ctxt_patch_t *patch = app_patch("{" SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_update("no-such-context", patch, &answer);
    OpenAPI_mbs_app_session_ctxt_patch_free(patch);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    CHECK(answer.cause != NULL);
    if (answer.cause) CHECK_STR("MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND", answer.cause);
    pcf_mbs_answer_clear(&answer);

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_delete("no-such-context", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    CHECK(answer.cause != NULL);
    if (answer.cause) CHECK_STR("MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND", answer.cause);
    pcf_mbs_answer_clear(&answer);

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_get("no-such-context", &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    CHECK(answer.cause != NULL);
    if (answer.cause) CHECK_STR("MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND", answer.cause);
    pcf_mbs_answer_clear(&answer);
}

/*
 * TS 29.537 V19.4.0 clause 5.3.2.4.2: “Upon success, the PCF shall respond with an HTTP "204 No Content" status code.” (case fe1552855f64)
 * TS 29.537 V19.4.0 clause 6.2.3.3.3.1: “Successful case. The requested Individual MBS Application Session Context resource is successfully returned.” (case ee47079a9f1f)
 * The deletion removes the context and the policies that it derived for the MBS session; the retrieval returns the stored resource.
 */
static void test_get_and_delete_fe1552855f64(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_ok("{" SESSION "," SERV_INFO(AUDIO_COMP(1, "2 Mbps")) ",\"dnn\":\"mbs\"}", &answer);

    CHECK(id != NULL);
    pcf_mbs_answer_clear(&answer);
    if (!id) return;

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_get(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.app_data != NULL);
    if (answer.app_data) {
        CHECK(answer.app_data->mbs_session_id != NULL);
        CHECK(answer.app_data->mbs_serv_info != NULL);
        CHECK_STR("mbs", answer.app_data->dnn);
    }
    pcf_mbs_answer_clear(&answer);

    CHECK(held_decision() != NULL);
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_delete(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NO_CONTENT, answer.status);
    CHECK(answer.cause == NULL);
    CHECK(answer.app_data == NULL);
    pcf_mbs_answer_clear(&answer);
    CHECK(pcf_mbs_appctx_find(id) == NULL);
    CHECK(held_decision() == NULL);

    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_delete(id, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    pcf_mbs_answer_clear(&answer);
    ogs_free(id);
}

/*
 * TS 29.537 V19.4.0 clause 5.3.2.2.2: “the MBS Service Information, if available, within the "mbsServInfo" attribute; and” (case 6ed6d5d5ccca)
 * A context of an MBS session that has no service information yet is created without policies; the service information arrives with an update.
 */
static void test_create_without_service_info_6ed6d5d5ccca(void)
{
    pcf_mbs_answer_t answer;
    char *id = create_ok("{" SESSION "}", &answer);

    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    CHECK(id != NULL);
    CHECK(answer.app_data && answer.app_data->mbs_serv_info == NULL);
    CHECK(answer.app_data && answer.app_data->supp_feat == NULL);
    CHECK(held_decision() == NULL);
    pcf_mbs_answer_clear(&answer);

    /* the service information arrives with the first update */
    update_ctx(id, "{" SERV_INFO(AUDIO_COMP(1, "2 Mbps")) "}", OGS_SBI_HTTP_STATUS_OK, true, &answer);
    pcf_mbs_answer_clear(&answer);
    CHECK(held_decision() != NULL);
    delete_ctx(id);
    ogs_free(id);
}

int main(void)
{
    char dir[] = "/tmp/pcf-mbs-auth-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "pcf-mbs-auth", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/pcf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    pcf_mbs_policy_init();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);

    test_wire_contexts_2872abb0c88f();
    test_create_201_stores_policies_6ed6d5d5ccca();
    test_create_area_session_policy_id_3ad3077fc657();
    test_create_rejections_966e391a8bf5();
    test_update_200_contact_pcf_204_ec744aa66b42();
    test_not_found_c20d7e7397da();
    test_get_and_delete_fe1552855f64();
    test_create_without_service_info_6ed6d5d5ccca();

    ogs_sbi_message_final();
    pcf_mbs_policy_final();
    printf("pcf-mbs-auth: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
