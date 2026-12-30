/*
 * Unit tests of the rows of the Nnef_MBSTMGI API of the NEF that no other test names (TS 29.522 V19.7.0 clauses 5.19 and 4.4.29.2),
 * by the entry points of the NEF: the request of the AF goes to nef_tmgi_handle_request() as the HTTP server hands it over (the
 * header parsed from the request URI), the answer of the MB-SMF to nef_tmgi_handle_response(); what the NEF asks of the MB-SMF and
 * what it answers to the AF and posts to the notification URI is what the test reads.
 * Self-contained (its own main, the harness of tests/unit/nef-rows-harness.c): `meson test nef-tmgi-rows`.
 *
 * Rows of board 84 (card 810 and 857): the id of each is in the name of its test.
 */

#include "nef-rows-harness.h"
#include "nnef-tmgi.h"
#include "nnef-area.h"
#include "rows-common.h"

#define TMGI_X "{\"mbsServiceId\":\"AB0001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}"
#define ALLOCATED "{\"tmgiList\":[" TMGI_X "],\"expirationTime\":\"2031-01-01T00:00:00Z\"}"
#define NOTIF_URI "http://127.77.0.99:9/n"
#define ALLOC_REQUEST "{\"afId\":\"af-1\",\"tmgiParams\":{\"tmgiNumber\":1},\"notificationUri\":\"" NOTIF_URI "\"}"

/* The AF request as the SBI server hands it to the NEF: the header is parsed from the URI of the request */
static void serve(const char *method, const char *uri, const char *body)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup(uri);
    if (body) {
        request->http.content = ogs_strdup(body);
        request->http.content_length = strlen(body);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }
    {
        ogs_sbi_message_t message;

        ogs_assert(ogs_sbi_parse_header(&message, &request->h) == OGS_OK);
        rows_clear_answer();
        nef_tmgi_handle_request(rows_stream(), &message, request);
    }
    ogs_sbi_request_free(request);
}

static void answer(int status, const char *body)
{
    rows_producer_answers_last(nef_tmgi_handle_response, status, NULL, body);
}

static void reset(void)
{
    rows_clear();
    rows_af_clear();
    nef_res_remove_all();
}

static cJSON *answer_json(void)
{
    return sent.body ? cJSON_Parse(sent.body) : NULL;
}

/*
 * TS 29.522 V19.7.0 clause 5.19.3.2.2: “This operation shall support the request and response data structures and response codes specified in table 5.19.3.2.2-1 and table 5.19.3.2.2-2.”
 * TS 29.522 V19.7.0 Table 5.19.3.2.2-1: “TmgiAllocRequest | M | 1 | Represents the parameters to request the allocation of TMGI(s) for new MBS session(s) or the refresh of the expiry time of already allocated MBS TMGI(s).”
 * TS 29.522 V19.7.0 Table 5.19.3.2.2-2: “TmgiAllocResponse | M | 1 | 200 OK | Successful case: The TMGI allocation information (e.g. allocated MBS TMGIs, expiry time) or the refreshed expiry time for the concerned already allocated MBS TMGI(s) is/are returned to the requesting AF.”
 * TS 29.522 V19.7.0 Table 5.19.3.2.2-2: “ProblemDetailsTmgiAlloc | O | 0..1 | 403 Forbidden | (NOTE 2)”
 * The Allocate operation takes the TmgiAllocRequest and answers with the TmgiAllocResponse and the 200 status code when the MB-SMF
 * allocated the TMGIs; each refusal is a ProblemDetails with its status code (400 for a request that is not one, 403 for an AF that is
 * not authorized or an area that no single MB-SMF serves, 501 for an attribute of a feature the NEF does not offer, 502 for an
 * answer of the MB-SMF that is no allocation), and nothing goes to the MB-SMF for a request the NEF refuses.
 */
static void test_eb635097f71c_5633d6b68d99_the_allocate_operation_takes_the_request_and_answers_with_the_response_or_the_refusal(void)
{
    cJSON *doc = NULL;

    reset();
    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate", ALLOC_REQUEST);
    CHECK_INT(0, sent.answers);
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-tmgi", out.service_name);
    CHECK_JSON("{\"tmgiNumber\":1}", out.body);
    answer(OGS_SBI_HTTP_STATUS_OK, ALLOCATED);
    CHECK_INT(1, sent.answers);
    CHECK_INT(200, sent.status);
    CHECK_STR("application/json", sent.content_type);
    doc = answer_json();
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "tmgiInfo") != NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "tmgiInfo"), "tmgiList") != NULL);
    cJSON_Delete(doc);

    /* a request that is no TmgiAllocRequest: no body, or the mandatory attributes missing */
    reset();
    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate", NULL);
    CHECK_INT(400, sent.status);
    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate", "{\"tmgiParams\":{}}");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate", "{\"afId\":\"af-1\"}");
    CHECK_INT(400, sent.status);
    CHECK_STR("tmgiParams", sent.detail);
    CHECK_INT(0, out.requests);

    /* an AF that is not authorized, and an attribute of a feature that the NEF does not offer */
    CHECK(nef_af_add("af-9"));
    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate", ALLOC_REQUEST);
    CHECK_INT(403, sent.status);
    CHECK_INT(0, out.requests);
    rows_af_clear();
    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate",
            "{\"afId\":\"af-1\",\"tmgiParams\":{},\"requestTestNotification\":true}");
    CHECK_INT(501, sent.status);
    CHECK_INT(0, out.requests);

    /* an answer of the MB-SMF that is no allocation */
    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate", ALLOC_REQUEST);
    CHECK_INT(1, out.requests);
    answer(OGS_SBI_HTTP_STATUS_OK, "{\"unexpected\":1");
    CHECK(sent.status >= 500 && sent.status < 600);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.19.3.1: “The structure of the custom operation URIs of the MBSTMGI API is shown in Figure 5.19.3.1-1.”
 * TS 29.522 V19.7.0 Table 5.19.3.1-1: “Allocate | /allocate | POST | Request the allocation of TMGI(s) for new MBS session(s) or the refresh of the expiry time of already allocated TMGI(s).”
 * TS 29.522 V19.7.0 Table 5.19.3.1-1: “Deallocate | /deallocate | POST | Request the deallocation of TMGI(s).”
 * The API is served under the API name 3gpp-mbs-tmgi and its version v1, with the two custom operations below it: a POST on
 * {apiRoot}/3gpp-mbs-tmgi/v1/allocate and on .../deallocate is the operation, and no other segment is an operation of the API (404
 * with RESOURCE_URI_STRUCTURE_NOT_FOUND), nor is another method of the operation (405).
 */
static void test_608f3fc40000_the_api_has_the_two_custom_operations_allocate_and_deallocate_below_its_uri(void)
{
    reset();
    CHECK_STR("3gpp-mbs-tmgi", NEF_API_NAME_MBS_TMGI);
    CHECK(nef_uri_is_northbound("/3gpp-mbs-tmgi/v1/allocate"));
    CHECK(nef_uri_is_northbound("/3gpp-mbs-tmgi/v1/deallocate"));

    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate", ALLOC_REQUEST);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, out.method);
    CHECK_STR("tmgi", out.res0);
    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/deallocate", "{\"afId\":\"af-1\",\"tmgis\":[" TMGI_X "]}");
    CHECK_INT(2, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);

    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/refresh", ALLOC_REQUEST);
    CHECK_INT(404, sent.status);
    CHECK_STR("RESOURCE_URI_STRUCTURE_NOT_FOUND", sent.cause);
    CHECK_INT(2, out.requests);
    serve(OGS_SBI_HTTP_METHOD_GET, "/3gpp-mbs-tmgi/v1/allocate", NULL);
    CHECK_INT(405, sent.status);
    CHECK_INT(2, out.requests);
    serve(OGS_SBI_HTTP_METHOD_PUT, "/3gpp-mbs-tmgi/v1/deallocate", "{\"afId\":\"af-1\",\"tmgis\":[" TMGI_X "]}");
    CHECK_INT(405, sent.status);
    CHECK_INT(2, out.requests);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.19.7.2: “In this Release of the specification, there are no additional protocol errors applicable for the MBSTMGI API.”
 * TS 29.500 V19.7.1 Table 5.2.7.2-1: “MANDATORY_IE_MISSING | 400 Bad Request | A mandatory IE (within the JSON body or within the variable part of an "apiSpecificResourceUriPart" or within an HTTP header), or conditional IE but mandatory required, for an HTTP method is not included in the request. (NOTE 1)”
 * TS 29.500 V19.7.1 Table 5.2.7.2-1: “RESOURCE_URI_STRUCTURE_NOT_FOUND | 404 Not Found | The request is rejected because a path segmentof an "apiSpecificResourceUriPart" (as defined in clause 4.4.1 of TS 29.501 [5]) neither matches the format of an expected known variable part nor matches the name of an expected fixed part, and therefore is not found in the NF. (NOTE 5)”
 * The NEF adds no protocol error to the API: every cause with which it refuses a request of the API is one of Table 5.2.7.2-1 of
 * TS 29.500, with the status code that the table gives it (a refusal for which the table has no cause carries none).
 */
static void test_458e593f156d_the_tmgi_api_adds_no_protocol_error_of_its_own(void)
{
    static const char *const bodies[] = {
        NULL,
        "{}",
        "{\"afId\":\"af-1\"}",
        "{\"afId\":1,\"tmgiParams\":{}}",
        "{\"afId\":\"af-1\",\"tmgiParams\":1}",
        "{\"afId\":\"af-1\",\"tmgiParams\":{},\"notificationUri\":7}",
        "{\"afId\":\"af-1\",\"tmgiParams\":{},\"mbsServiceArea\":{\"taiList\":[]},\"extMbsServiceArea\":{}}",
        "{\"afId\":\"af-1\",\"tmgiParams\":{},\"websockNotifConfig\":{}}",
        NULL
    };
    int i, refused = 0;

    reset();
    for (i = 0; bodies[i] || i == 0; i++) {
        serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate", bodies[i]);
        CHECK(sent.status >= 400);
        CHECK(sent.cause != NULL || sent.status == 501);
        CHECK(rows_common_error_listed(sent.status, sent.cause));
        refused++;
        serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/deallocate", bodies[i]);
        CHECK(sent.status >= 400);
        CHECK(rows_common_error_listed(sent.status, sent.cause));
        refused++;
    }
    CHECK(refused >= 16);

    /* a path that is none of the operations, an AF that is not authorized, an answer of the MB-SMF that is no TmgiAllocated */
    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/other", "{}");
    CHECK_INT(404, sent.status);
    CHECK(rows_common_error_listed(sent.status, sent.cause));
    CHECK(nef_af_add("af-9"));
    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate", ALLOC_REQUEST);
    CHECK_INT(403, sent.status);
    CHECK(rows_common_error_listed(sent.status, sent.cause));
    rows_af_clear();
    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate", ALLOC_REQUEST);
    answer(OGS_SBI_HTTP_STATUS_OK, "not json");
    CHECK_INT(502, sent.status);
    CHECK(sent.cause != NULL);
    CHECK(rows_common_error_listed(sent.status, sent.cause));
    CHECK_STR("INBOUND_SERVER_ERROR", sent.cause);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.19.5.4.1-1: “ProblemDetails | 1 | Contains additional error related information. |”
 * TS 29.522 V19.7.0 Table 5.19.5.4.1-1: “ReducedMbsServArea | 0..1 | Contains the reduced MBS Service Area information. |”
 * The problem details of the refusal of an allocation for an area carry the members of the ProblemDetails (the title, the status
 * code and the cause) next to the reduced area, and the media type of the answer is that of the problem details.
 */
static void test_d26ed26f2215_the_refusal_of_an_allocation_has_the_members_of_the_problem_details(void)
{
    cJSON *reduced = cJSON_Parse("{\"reducedMbsServArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}}");
    cJSON *doc = NULL;
    char *text = NULL;
    nef_area_cover_e covers[] = { NEF_AREA_TOO_LARGE, NEF_AREA_NOT_SUPPORTED };
    int i;

    for (i = 0; i < 2; i++) {
        text = nef_area_problem(covers[i], covers[i] == NEF_AREA_TOO_LARGE ? reduced : NULL);
        CHECK(text != NULL);
        doc = text ? cJSON_Parse(text) : NULL;
        CHECK(cJSON_IsString(cJSON_GetObjectItemCaseSensitive(doc, "title")));
        CHECK(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(doc, "status")));
        CHECK_INT(403, cJSON_GetObjectItemCaseSensitive(doc, "status") ? cJSON_GetObjectItemCaseSensitive(doc, "status")->valueint : 0);
        CHECK_STR(nef_area_cause(covers[i]), cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(doc, "cause")));
        CHECK((cJSON_GetObjectItemCaseSensitive(doc, "reducedMbsServArea") != NULL) == (covers[i] == NEF_AREA_TOO_LARGE));
        cJSON_Delete(doc);
        cJSON_free(text);
    }
    cJSON_Delete(reduced);

    /* on the wire: the answer to the AF is the 403 with the media type of the problem details */
    reset();
    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{},\"extMbsServiceArea\":{\"civicAddressList\":[{\"country\":\"XX\"}]}}");
    CHECK_INT(403, sent.status);
    CHECK_STR("application/problem+json", sent.content_type);
    doc = answer_json();
    CHECK_STR("MBS_SERVICE_AREA_NOT_SUPPORTED", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(doc, "cause")));
    CHECK(cJSON_IsString(cJSON_GetObjectItemCaseSensitive(doc, "title")));
    CHECK_INT(403, cJSON_GetObjectItemCaseSensitive(doc, "status") ? cJSON_GetObjectItemCaseSensitive(doc, "status")->valueint : 0);
    cJSON_Delete(doc);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.19.4.2.3.1: “This method shall support the request data structures specified in table 5.19.4.2.3.1-1 and the response data structures and response codes specified in table 5.19.4.2.3.1-2.”
 * TS 29.522 V19.7.0 Table 5.19.4.2.3.1-1: “ExpiryNotif | M | 1 | Represents the MBS TMGI(s) timer expiry notification information (e.g. list of MBS TMGI(s) for which the timer has expired).”
 * TS 29.522 V19.7.0 Table 5.19.4.2.3.1-2: “n/a | | | 204 No Content | The notification is received successfully.”
 * TS 29.522 V19.7.0 Table 5.19.5.2.5-1: “tmgis | array(Tmgi) | M | 1..N | Contains the list of previously allocated MBS TMGI(s) for which the timer expired. |”
 * TS 29.522 V19.7.0 clause 5.19.4.2.2: “The Callback URI "{notificationUri}" shall be used with the callback URI variables defined in table 5.19.4.2.2-1.”
 * The notification of the timer expiry is a POST to the notification URI of the AF with the ExpiryNotif as its body; the AF takes it
 * with 204, and an answer of the AF that is no success, or a failure of the exchange, leaves the NEF without the record of the
 * TMGIs (the TMGIs have expired once, they are not notified again).
 */
static void test_4bd366915a35_40d350275718_41c67f04ebe8_7bea9108c653_2abee805e92a_the_expiry_notification_is_a_post_with_the_expiry_notif_and_the_af_answers_204(void)
{
    nef_res_t *rec = NULL;
    ogs_sbi_response_t *response = NULL;
    int round;

    for (round = 0; round < 3; round++) {
        reset();
        serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate", ALLOC_REQUEST);
        answer(OGS_SBI_HTTP_STATUS_OK, ALLOCATED);
        CHECK_INT(1, nef_res_count(NEF_RES_TMGI_ALLOC));
        rec = ogs_list_first(&nef_self()->res_list[NEF_RES_TMGI_ALLOC]);
        CHECK(rec != NULL);
        if (!rec)
            break;
        rows_clear_peer();
        nef_tmgi_expired(rec);
        CHECK_INT(1, peer.requests);
        CHECK_STR(OGS_SBI_HTTP_METHOD_POST, peer.method);
        CHECK_STR(NOTIF_URI, peer.uri);
        CHECK_JSON("{\"tmgis\":[" TMGI_X "]}", peer.body);
        CHECK_INT(0, nef_res_count(NEF_RES_TMGI_ALLOC));
        CHECK(peer.cb != NULL);
        if (!peer.cb)
            continue;
        if (round == 2) {
            /* the exchange failed: the callback is told so */
            CHECK(peer.cb(OGS_ERROR, NULL, peer.data) != OGS_OK);
            continue;
        }
        response = ogs_sbi_response_new();
        ogs_assert(response);
        response->status = round == 0 ? OGS_SBI_HTTP_STATUS_NO_CONTENT : OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR;
        CHECK(peer.cb(OGS_OK, response, peer.data) == OGS_OK);
    }
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.19.5.1: “Table 5.19.5.1-2 specifies data types re-used by the MBSTMGI API from other specifications, including a reference to their respective specifications and when needed, a short description of their use within the MBSTMGI API.”
 * TS 29.522 V19.7.0 Table 5.19.5.1-2: “Tmgi | 3GPP TS 29.571 [8] | Contains a TMGI. |”
 * TS 29.522 V19.7.0 Table 5.19.5.1-2: “TmgiAllocate | 3GPP TS 29.532 [52] | Contains parameters to initiate a TMGI(s) allocation request or the refresh of the expiry time of already allocated TMGI(s). |”
 * TS 29.522 V19.7.0 Table 5.19.5.1-2: “TmgiAllocated | 3GPP TS 29.532 [52] | Contains the TMGI(s) allocation information or the refreshed expiry time for already allocated TMGI(s). |”
 * Each of the re-used data types is used as the table says: the TmgiAllocate of the request goes to the MB-SMF as it is, the
 * TmgiAllocated of the MB-SMF is the tmgiInfo of the answer, the Tmgi of the deallocation goes to the MB-SMF as the tmgi-list, the
 * SupportedFeatures is negotiated, the Uri is the notification URI of the expiry, the WebsockNotifConfig is not accepted without its
 * feature, the ProblemDetails is the body of every refusal.
 */
static void test_196bee4c8548_3d3ceb6141a8_the_data_types_re_used_by_the_tmgi_api_are_used_as_the_table_says(void)
{
    cJSON *doc = NULL, *info = NULL;

    reset();
    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate",
            "{\"afId\":\"af-1\",\"tmgiParams\":{\"tmgiNumber\":3},\"suppFeat\":\"ff\",\"notificationUri\":\"" NOTIF_URI "\"}");
    CHECK_JSON("{\"tmgiNumber\":3}", out.body);                     /* TmgiAllocate */
    answer(OGS_SBI_HTTP_STATUS_OK, ALLOCATED);
    doc = answer_json();
    info = cJSON_GetObjectItemCaseSensitive(doc, "tmgiInfo");       /* TmgiAllocated */
    CHECK(info != NULL);
    CHECK_STR("AB0001", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(
            cJSON_GetObjectItemCaseSensitive(info, "tmgiList"), 0), "mbsServiceId")));
    CHECK_STR("0", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(doc, "suppFeat")));   /* SupportedFeatures */
    cJSON_Delete(doc);
    CHECK_INT(1, nef_res_count(NEF_RES_TMGI_ALLOC));                /* the Uri of the expiry notification is kept with the TMGIs */
    {
        nef_res_t *rec = ogs_list_first(&nef_self()->res_list[NEF_RES_TMGI_ALLOC]);

        CHECK(rec && rec->af_notif_uri && !strcmp(rec->af_notif_uri, NOTIF_URI));
    }

    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/deallocate", "{\"afId\":\"af-1\",\"tmgis\":[" TMGI_X "]}");
    CHECK_STR("tmgi", out.res0);                                    /* Tmgi */
    CHECK_HAS(out.query, "tmgi-list=");
    CHECK_HAS(out.query, "AB0001");

    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{},\"websockNotifConfig\":{}}");
    CHECK_INT(501, sent.status);                                    /* WebsockNotifConfig */
    serve(OGS_SBI_HTTP_METHOD_POST, "/3gpp-mbs-tmgi/v1/allocate", "{\"afId\":\"af-1\",\"tmgiParams\":{},\"notificationUri\":5}");
    CHECK_INT(400, sent.status);
    CHECK_STR("notificationUri", sent.detail);                      /* Uri */
    reset();
}

int main(void)
{
    if (rows_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NEF context\n");
        return 2;
    }

    test_eb635097f71c_5633d6b68d99_the_allocate_operation_takes_the_request_and_answers_with_the_response_or_the_refusal();
    test_608f3fc40000_the_api_has_the_two_custom_operations_allocate_and_deallocate_below_its_uri();
    test_458e593f156d_the_tmgi_api_adds_no_protocol_error_of_its_own();
    test_d26ed26f2215_the_refusal_of_an_allocation_has_the_members_of_the_problem_details();
    test_4bd366915a35_40d350275718_41c67f04ebe8_7bea9108c653_2abee805e92a_the_expiry_notification_is_a_post_with_the_expiry_notif_and_the_af_answers_204();
    test_196bee4c8548_3d3ceb6141a8_the_data_types_re_used_by_the_tmgi_api_are_used_as_the_table_says();

    rows_teardown();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
