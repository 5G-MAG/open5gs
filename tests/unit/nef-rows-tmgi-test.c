/*
 * Unit test of the Nnef_MBSTMGI API of the NEF (TS 29.522 V19.7.0, clauses 4.4.29.2.2 to 4.4.29.2.4), by its entry points: the AF
 * request goes to nef_tmgi_handle_request(), the answer of the MB-SMF to nef_tmgi_handle_response(); what the NEF asks of the MB-SMF
 * and what it answers the AF is what the test reads.
 * Self-contained (its own main, the harness of nef-rows-harness.c): `meson test nef-rows-tmgi`.
 *
 * Cases of board 84 (function NEF, card 420): 20402385a680, 2b1b5cb0f06b, 62d77546ebc8, 89ef23670574, 8fb02d104c46, a8f0621f44ee,
 * bcaed03e2165 and c687938a6803.
 */

#include "nef-rows-harness.h"
#include "nnef-tmgi.h"
#include "nnef-area.h"

#define TMGI_X "{\"mbsServiceId\":\"AB0001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}"
#define ALLOCATED "{\"tmgiList\":[" TMGI_X "],\"expirationTime\":\"2031-01-01T00:00:00Z\"}"
#define NOTIF_URI "http://127.77.0.99:9/n"

static void tmgi_request(const char *op, const char *body)
{
    rows_af_request(nef_tmgi_handle_request, NEF_API_NAME_MBS_TMGI, OGS_SBI_HTTP_METHOD_POST, op, NULL, NULL, body);
}

static void tmgi_answer(int status, const char *body)
{
    rows_producer_answers_last(nef_tmgi_handle_response, status, NULL, body);
}

static void tmgi_reset(void)
{
    rows_clear();
    rows_af_clear();
    nef_res_remove_all();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.2.2: “Upon reception of a successful response from the MB-SMF as defined in 3GPP TS 29.532 [52], the NEF shall forward the received information (e.g. allocated MBS”
 * The MB-SMF answers the allocation with 200: the NEF answers the AF with 200 and a TmgiAllocResponse, whose tmgiInfo is what the
 * MB-SMF allocated (the TmgiAllocated of TS29532_Nmbsmf_TMGI.yaml: tmgiList, expirationTime), and whose suppFeat is the features of
 * the AF and the NEF in common when the AF listed its own. TS29522_MBSTMGI.yaml: TmgiAllocResponse requires tmgiInfo, suppFeat is optional.
 */
static void test_20402385a680_25a359e63a63_0ca517fb73a2_48df2636cbdb_the_allocation_answer_of_the_mb_smf_goes_to_the_af_as_tmgi_alloc_response(void)
{
    cJSON *doc = NULL, *info = NULL;

    tmgi_reset();
    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{\"tmgiNumber\":1},\"suppFeat\":\"3\",\"notificationUri\":\"" NOTIF_URI "\"}");
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-tmgi", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, out.method);
    CHECK_JSON("{\"tmgiNumber\":1}", out.body);
    CHECK_INT(0, sent.answers);

    tmgi_answer(OGS_SBI_HTTP_STATUS_OK, ALLOCATED);
    CHECK_INT(1, sent.answers);
    CHECK_INT(200, sent.status);
    CHECK_STR("application/json", sent.content_type);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(doc != NULL);
    info = cJSON_GetObjectItemCaseSensitive(doc, "tmgiInfo");
    CHECK(info != NULL);
    if (info) {
        char *text = cJSON_PrintUnformatted(info);

        CHECK_JSON(ALLOCATED, text);
        cJSON_free(text);
    }
    /* the NEF has no optional feature of the API: the features of both are none */
    CHECK_STR("0", rows_json_string(sent.body, "suppFeat"));
    cJSON_Delete(doc);

    /* an AF that listed no features gets none back */
    tmgi_reset();
    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{\"tmgiNumber\":1}}");
    tmgi_answer(OGS_SBI_HTTP_STATUS_OK, ALLOCATED);
    CHECK_INT(200, sent.status);
    CHECK_LACKS(sent.body, "suppFeat");
    CHECK_HAS(sent.body, "\"tmgiInfo\"");

    tmgi_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.2.3: “Upon reception of a successful response from the MB-SMF confirming the deallocation of the TMGI(s), the NEF shall forward this confirmation to the AF in a Nnef_MBSTMGI_Deallocation response message with an HTTP "204 No Content" status code.”
 * The MB-SMF confirms the deallocation with 204: the NEF stops watching the TMGIs and answers the AF 204, with no body.
 */
static void test_89ef23670574_1245bce081df_ccf29ea83c69_5231d315da6d_the_confirmation_of_the_mb_smf_is_forwarded_to_the_af_as_204(void)
{
    tmgi_reset();
    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{\"tmgiNumber\":1},\"notificationUri\":\"" NOTIF_URI "\"}");
    tmgi_answer(OGS_SBI_HTTP_STATUS_OK, ALLOCATED);
    CHECK_INT(200, sent.status);
    CHECK_INT(1, nef_res_count(NEF_RES_TMGI_ALLOC));

    tmgi_request("deallocate", "{\"afId\":\"af-1\",\"tmgis\":[" TMGI_X "]}");
    CHECK_INT(2, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("nmbsmf-tmgi", out.service_name);
    CHECK_STR("tmgi", out.res0);
    CHECK_HAS(out.query, "tmgi-list=");
    CHECK_INT(0, sent.answers);

    tmgi_answer(OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
    CHECK_INT(1, sent.answers);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    CHECK_INT(0, nef_res_count(NEF_RES_TMGI_ALLOC));

    /* what the MB-SMF answers with another status than 204 is no confirmation of the deallocation */
    tmgi_request("deallocate", "{\"afId\":\"af-1\",\"tmgis\":[" TMGI_X "]}");
    tmgi_answer(OGS_SBI_HTTP_STATUS_OK, NULL);
    CHECK_INT(502, sent.status);

    tmgi_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.2.2: “The NEF shall then check whether the AF is authorized to perform this operation or not as defined in clause 6.1.1 of 3GPP TS 23.247 [53].”
 * The AF is checked by the afId of the body before anything goes to the MB-SMF: an AF that is not authorized gets 403 for the
 * allocation and for the deallocation, an authorized one is served.
 */
static void test_a8f0621f44ee_the_nef_checks_the_af_before_it_asks_the_mb_smf(void)
{
    tmgi_reset();
    CHECK(nef_af_add("af-1"));

    tmgi_request("allocate", "{\"afId\":\"af-2\",\"tmgiParams\":{\"tmgiNumber\":1}}");
    CHECK_INT(403, sent.status);
    CHECK(sent.error);
    CHECK_INT(0, out.requests);

    tmgi_request("deallocate", "{\"afId\":\"af-2\",\"tmgis\":[" TMGI_X "]}");
    CHECK_INT(403, sent.status);
    CHECK_INT(0, out.requests);

    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{\"tmgiNumber\":1}}");
    CHECK_INT(0, sent.answers);
    CHECK_INT(1, out.requests);
    tmgi_request("deallocate", "{\"afId\":\"af-1\",\"tmgis\":[" TMGI_X "]}");
    CHECK_INT(2, out.requests);

    tmgi_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.2.2: “- within the "requestTestNotification" attribute, an indication on whether the NEF should send a test notification, if the "Notification_test_event" feature is”
 * The NEF supports none of the optional features of the API, so a request that carries the attribute of the feature
 * Notification_test_event is refused with 501 and the attribute named, and nothing goes to the MB-SMF (implementation choice, the
 * specification is silent on the NEF that does not offer the feature).
 */
static void test_62d77546ebc8_a_request_for_a_test_notification_is_refused_with_501(void)
{
    tmgi_reset();
    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{\"tmgiNumber\":1},\"requestTestNotification\":true}");
    CHECK_INT(501, sent.status);
    CHECK(sent.error);
    CHECK_STR("requestTestNotification", sent.detail);
    CHECK_INT(0, out.requests);

    /* the same request without the attribute is served */
    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{\"tmgiNumber\":1}}");
    CHECK_INT(0, sent.answers);
    CHECK_INT(1, out.requests);

    tmgi_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.2.2: “- within the either "mbsServiceArea" attribute or the "extMbsServiceArea" attribute, the MBS service area for the TMGI(s) to be allocated, which may be needed for a local MBS service.”
 * websockNotifConfig is of the feature Notification_websocket, which the NEF does not offer: 501. The MBS service area is in one
 * attribute, of the form of the attribute (mbsServiceArea internal, extMbsServiceArea external), and goes to the choice of the MB-SMF
 * that serves all of it. TS29522_MBSTMGI.yaml: TmgiAllocRequest is not both mbsServiceArea and extMbsServiceArea.
 */
static void test_c687938a6803_2e9d0e13f93e_the_websocket_and_the_service_area_of_an_allocation_request_are_checked(void)
{
    tmgi_reset();

    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{},\"websockNotifConfig\":{\"websocketUri\":\"ws://127.0.0.1:9/w\"}}");
    CHECK_INT(501, sent.status);
    CHECK_STR("websockNotifConfig", sent.detail);
    CHECK_INT(0, out.requests);

    /* the two forms of the area together, and an area in the attribute of the other form, are incorrect */
    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{},\"mbsServiceArea\":{\"taiList\":[]},"
            "\"extMbsServiceArea\":{\"civicAddressList\":[{\"country\":\"CH\"}]}}");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", sent.cause);
    CHECK_INT(0, out.requests);
    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{},\"mbsServiceArea\":{\"civicAddressList\":[{\"country\":\"CH\"}]}}");
    CHECK_INT(400, sent.status);
    CHECK_STR("mbsServiceArea", sent.detail);
    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{},\"extMbsServiceArea\":{\"taiList\":[]}}");
    CHECK_INT(400, sent.status);
    CHECK_STR("extMbsServiceArea", sent.detail);
    CHECK_INT(0, out.requests);

    /* an area of each form is taken: it goes to the discovery of the MB-SMF that serves all of it */
    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{},\"mbsServiceArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\","
            "\"mnc\":\"70\"},\"tac\":\"000001\"}]}}");
    CHECK_INT(0, sent.answers);
    CHECK_INT(1, out.requests);
    CHECK(out.for_area);
    CHECK_HAS(out.area, "taiList");
    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{},\"extMbsServiceArea\":{\"civicAddressList\":[{\"country\":\"CH\","
            "\"A1\":\"GE\"}]}}");
    CHECK_INT(0, sent.answers);
    CHECK_INT(2, out.requests);
    CHECK(out.for_area);
    CHECK_HAS(out.area, "civicAddressList");

    tmgi_reset();
}

/* An NRF answer with two MB-SMFs of the Nmbsmf_TMGI service, each serving the tracking area of its TAC */
static OpenAPI_search_result_t *two_mb_smfs(void)
{
    static const char *const text =
        "{\"validityPeriod\":30,\"nfInstances\":["
        "{\"nfInstanceId\":\"3a1b2c4d-0001-4000-8000-000000000001\",\"nfType\":\"MB_SMF\",\"nfStatus\":\"REGISTERED\","
        "\"ipv4Addresses\":[\"127.0.3.1\"],"
        "\"mbSmfInfoList\":{\"a\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}},"
        "\"nfServices\":[{\"serviceInstanceId\":\"s1\",\"serviceName\":\"nmbsmf-tmgi\","
        "\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\","
        "\"nfServiceStatus\":\"REGISTERED\",\"ipEndPoints\":[{\"ipv4Address\":\"127.0.3.1\",\"port\":80}]}]},"
        "{\"nfInstanceId\":\"3a1b2c4d-0002-4000-8000-000000000002\",\"nfType\":\"MB_SMF\",\"nfStatus\":\"REGISTERED\","
        "\"ipv4Addresses\":[\"127.0.3.2\"],"
        "\"mbSmfInfoList\":{\"a\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000003\"}]}},"
        "\"nfServices\":[{\"serviceInstanceId\":\"s1\",\"serviceName\":\"nmbsmf-tmgi\","
        "\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\","
        "\"nfServiceStatus\":\"REGISTERED\",\"ipEndPoints\":[{\"ipv4Address\":\"127.0.3.2\",\"port\":80}]}]}]}";
    cJSON *json = cJSON_Parse(text);
    OpenAPI_search_result_t *result = json ? OpenAPI_search_result_parseFromJSON(json) : NULL;

    cJSON_Delete(json);

    return result;
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.2.2: “- if the received MBS Service Area information cannot be covered by the MB-SMF Service Area of a single MB-SMF, the NEF shall reject the request and respond to”
 * The target MB-SMF is the one the NRF discovery selects (the discovery is asked for the Nmbsmf_TMGI service; with a service area it
 * is the discovery that judges the area); an area that no single MB-SMF covers is refused 403 with the cause
 * MBS_SERVICE_AREA_TOO_LARGE in the ProblemDetailsTmgiAlloc (ProblemDetails with the reduced area, TS29522_MBSTMGI.yaml), and an
 * area that some MB-SMF cannot be found for with MBS_SERVICE_AREA_NOT_SUPPORTED.
 */
static void test_2b1b5cb0f06b_074d582821f2_6fed6b158391_the_nef_discovers_the_mb_smf_and_refuses_an_area_no_single_mb_smf_covers(void)
{
    nef_res_t *res = NULL;
    ogs_sbi_xact_t *xact = NULL;
    OpenAPI_search_result_t *result = NULL;
    cJSON *problem = NULL;

    tmgi_reset();

    /* without an area the NRF is asked for the MB-SMF of the Nmbsmf_TMGI service */
    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{\"tmgiNumber\":1}}");
    CHECK_INT(1, out.requests);
    CHECK(!out.for_area);
    CHECK_INT(OpenAPI_service_name_nmbsmf_tmgi, out.service);

    /* with an area the discovery judges the area, and the TAIs 1 and 3 are served by two MB-SMFs, none of them by both */
    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{\"tmgiNumber\":1},\"mbsServiceArea\":{\"taiList\":["
            "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"},{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},"
            "\"tac\":\"000003\"}]}}");
    CHECK_INT(2, out.requests);
    CHECK(out.for_area);
    CHECK_INT(OpenAPI_service_name_nmbsmf_tmgi, out.service);
    res = out.res;
    CHECK(res != NULL);
    CHECK(res && res->kind == NEF_RES_TMGI_OP);

    result = two_mb_smfs();
    CHECK(result != NULL);
    if (res && result) {
        /* the answer of the NRF reaches the NEF with the transaction of the request */
        res->area_text = ogs_strdup(out.area);
        xact = ogs_sbi_xact_add(res->id, &res->sbi, OpenAPI_service_name_nmbsmf_tmgi, NULL, (ogs_sbi_build_f)nef_tmgi_build_allocate,
                res, (void *)"{\"tmgiNumber\":1}");
        CHECK(xact != NULL);
        if (xact) {
            xact->assoc_stream_id = 7;
            rows_clear_answer();
            CHECK(nef_tmgi_area_discovered(xact, result));
            CHECK_INT(1, sent.answers);
            CHECK_INT(403, sent.status);
            problem = sent.body ? cJSON_Parse(sent.body) : NULL;
            CHECK(problem != NULL);
            CHECK_STR("MBS_SERVICE_AREA_TOO_LARGE", cJSON_GetObjectItemCaseSensitive(problem, "cause") ?
                    cJSON_GetObjectItemCaseSensitive(problem, "cause")->valuestring : NULL);
            CHECK(cJSON_GetObjectItemCaseSensitive(problem, "reducedMbsServArea") != NULL);
            cJSON_Delete(problem);
        }
    }
    if (result)
        OpenAPI_search_result_free(result);
    tmgi_reset();

    /* the NRF has no MB-SMF: the area is not supported */
    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{\"tmgiNumber\":1},\"mbsServiceArea\":{\"taiList\":["
            "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}}");
    res = out.res;
    CHECK(res != NULL);
    if (res) {
        res->area_text = ogs_strdup(out.area);
        xact = ogs_sbi_xact_add(res->id, &res->sbi, OpenAPI_service_name_nmbsmf_tmgi, NULL, (ogs_sbi_build_f)nef_tmgi_build_allocate,
                res, (void *)"{\"tmgiNumber\":1}");
        CHECK(xact != NULL);
        if (xact) {
            xact->assoc_stream_id = 7;
            rows_clear_answer();
            CHECK(nef_tmgi_area_discovery_failed(xact, OGS_SBI_HTTP_STATUS_NOT_FOUND));
            CHECK_INT(403, sent.status);
            CHECK_HAS(sent.body, "MBS_SERVICE_AREA_NOT_SUPPORTED");
        }
    }

    tmgi_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.2.2: “On failure or if the NEF receives an error response from the MB-SMF, the NEF shall take proper error handling actions, as specified in clause 5.19.7, and respond to the AF with an appropriate error status code.”
 * The MB-SMF answers with an error: its status and its ProblemDetails are the answer of the NEF to the AF; an answer that is no
 * TmgiAllocated is a 502 (a failure of the exchange with the MB-SMF), and the NEF keeps nothing of the failed operation.
 */
static void test_bcaed03e2165_an_error_of_the_mb_smf_is_the_error_the_af_gets(void)
{
    tmgi_reset();

    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{\"tmgiNumber\":9},\"notificationUri\":\"" NOTIF_URI "\"}");
    tmgi_answer(OGS_SBI_HTTP_STATUS_FORBIDDEN, "{\"title\":\"no more TMGIs\",\"status\":403,\"cause\":\"TMGI_EXHAUSTED\"}");
    CHECK_INT(1, sent.answers);
    CHECK_INT(403, sent.status);
    CHECK_JSON("{\"title\":\"no more TMGIs\",\"status\":403,\"cause\":\"TMGI_EXHAUSTED\"}", sent.body);
    CHECK_INT(0, nef_res_count(NEF_RES_TMGI_ALLOC));

    /* an error without a body is told as a ProblemDetails with the status */
    tmgi_request("deallocate", "{\"afId\":\"af-1\",\"tmgis\":[" TMGI_X "]}");
    tmgi_answer(OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL);
    CHECK_INT(404, sent.status);
    CHECK_HAS(sent.body, "404");
    CHECK_STR("application/problem+json", sent.content_type);

    /* a success that is not what the operation answers with is invalid */
    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{\"tmgiNumber\":1}}");
    tmgi_answer(OGS_SBI_HTTP_STATUS_OK, "not json");
    CHECK_INT(502, sent.status);
    CHECK_STR("INBOUND_SERVER_ERROR", sent.cause);

    tmgi_reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.19.4.2.3.2: “If supported by both AF and NEF and successfully negotiated, the Notification of Allocated MBS TMGI(s) Timer Expiry may alternatively be delivered through the Websocket mechanism as defined in clause 5.2.5.4 of 3GPP TS 29.122 [4].”
 * The NEF negotiates no feature of the API with the AF (suppFeat 0), so the Websocket delivery is not in use: the notification of the
 * expiry goes by HTTP POST to the notification URI that the AF gave, with the TMGIs that ran out in the "tmgis" attribute.
 */
static void test_8fb02d104c46_the_expiry_is_notified_by_http_and_not_by_websocket(void)
{
    nef_res_t *rec = NULL;

    tmgi_reset();
    /* an AF that lists every feature gets none: the Websocket mechanism is not negotiated */
    tmgi_request("allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{\"tmgiNumber\":1},\"suppFeat\":\"ff\",\"notificationUri\":\"" NOTIF_URI "\"}");
    tmgi_answer(OGS_SBI_HTTP_STATUS_OK, ALLOCATED);
    CHECK_INT(200, sent.status);
    CHECK_STR("0", rows_json_string(sent.body, "suppFeat"));
    CHECK_INT(1, nef_res_count(NEF_RES_TMGI_ALLOC));

    rec = ogs_list_first(&nef_self()->res_list[NEF_RES_TMGI_ALLOC]);
    CHECK(rec != NULL);
    if (rec) {
        rows_clear_peer();
        nef_tmgi_expired(rec);
        CHECK_INT(1, peer.requests);
        CHECK_STR(OGS_SBI_HTTP_METHOD_POST, peer.method);
        CHECK_STR(NOTIF_URI, peer.uri);
        CHECK_STR("application/json", peer.content_type);
        CHECK_JSON("{\"tmgis\":[" TMGI_X "]}", peer.body);
    }
    CHECK_INT(0, nef_res_count(NEF_RES_TMGI_ALLOC));

    tmgi_reset();
}

int main(void)
{
    if (rows_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NEF context\n");
        return 2;
    }

    test_20402385a680_25a359e63a63_0ca517fb73a2_48df2636cbdb_the_allocation_answer_of_the_mb_smf_goes_to_the_af_as_tmgi_alloc_response();
    test_89ef23670574_1245bce081df_ccf29ea83c69_5231d315da6d_the_confirmation_of_the_mb_smf_is_forwarded_to_the_af_as_204();
    test_a8f0621f44ee_the_nef_checks_the_af_before_it_asks_the_mb_smf();
    test_62d77546ebc8_a_request_for_a_test_notification_is_refused_with_501();
    test_c687938a6803_2e9d0e13f93e_the_websocket_and_the_service_area_of_an_allocation_request_are_checked();
    test_2b1b5cb0f06b_074d582821f2_6fed6b158391_the_nef_discovers_the_mb_smf_and_refuses_an_area_no_single_mb_smf_covers();
    test_bcaed03e2165_an_error_of_the_mb_smf_is_the_error_the_af_gets();
    test_8fb02d104c46_the_expiry_is_notified_by_http_and_not_by_websocket();

    rows_teardown();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
