/*
 * Unit test of the MBS User Service API of the NEF (clause 5.26 of TS 29.522), which the NEF relays to the MBSF: the request
 * of the AF goes to nef_api_handle_request() of the API, the answer of the MBSF to nef_api_handle_response(); what the NEF asks of
 * the MBSF and what it answers the AF is what the test reads.
 * Self-contained (its own main, the harness of tests/unit/nef-rows-harness.c): `meson test nef-us-rows`.
 *
 * Rows of board 84 (card 775): the id of each is in the name of its test.
 */

#include "nef-rows-harness.h"
#include "nnef-relay-api.h"
#include "nnef-oauth2.h"
#include "rows-common.h"

#define US_LOC "http://mbsf.test/nmbsf-mbs-us/v1/mbs-user-services/us-1"
#define US_LOC_2 "http://mbsf.test/nmbsf-mbs-us/v1/mbs-user-services/us-2"
#define US_BODY(class) "{\"extServiceIds\":[\"urn:example:svc\"],\"servType\":\"BROADCAST\",\"servClass\":\"" class "\"," \
    "\"servAnnModes\":[\"PASSED_BACK\"],\"servNameDescs\":[{\"language\":\"en\",\"servName\":\"News\"}]}"

static void us_h(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    nef_api_handle_request(&nef_api_mbs_us, stream, message, request);
}

static void us_r(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    nef_api_handle_response(&nef_api_mbs_us, res, stream, response);
}

static void us_req(const char *method, const char *id, const char *body)
{
    rows_af_request(us_h, NEF_API_NAME_MBS_US, method, NEF_RESOURCE_NAME_MBS_USER_SERVICES, id, NULL, body);
}

static void us_ans(int status, const char *location, const char *body)
{
    rows_producer_answers_last(us_r, status, location, body);
}

static void reset(void)
{
    rows_clear();
    rows_af_clear();
    nef_res_remove_all();
    ogs_sbi_oauth2_config()->require_token = false;
}

static void us_create(const char *body, const char *location)
{
    rows_clear_out();
    us_req(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    us_ans(201, location, body);
    rows_clear_out();
}

/*
 * TS 29.522 V19.7.0 clause 5.26.2.2.3.1: “This method shall support the request data structures specified in table 5.26.2.2.3.1-2 and the response data structures and response codes specified in table 5.26.2.2.3.1-3.”
 * TS 29.522 V19.7.0 clause 5.26.2.2.3.1: “Table 5.26.2.2.3.1-2: Data structures supported by the GET Request Body on this resource”
 * TS 29.522 V19.7.0 Table 5.26.2.2.3.1-3: “array(MBSUserService) | M | 0..N | 200 OK | Successful case. All the active MBS User Services managed by the NEF are returned.”
 * The GET on the collection takes no request body (a body sent with it is not read) and answers 200 with the array of the MBS User
 * Services that the NEF manages, with none, one or more items; a method that the collection has not is answered with 405.
 */
static void test_f2fa44123a7b_the_get_on_the_collection_takes_no_body_and_returns_the_array_of_the_user_services(void)
{
    cJSON *doc = NULL;

    reset();
    us_req(OGS_SBI_HTTP_METHOD_GET, NULL, "not json at all");
    CHECK_INT(200, sent.status);
    CHECK_STR("[]", sent.body);
    CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, sent.content_type);
    CHECK_INT(0, out.requests);

    us_create(US_BODY("urn:example:one"), US_LOC);
    us_create(US_BODY("urn:example:two"), US_LOC_2);
    rows_clear();
    us_req(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(cJSON_IsArray(doc));
    CHECK_INT(2, cJSON_GetArraySize(doc));
    CHECK_STR("urn:example:one", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(doc, 0), "servClass")));
    CHECK_STR("urn:example:two", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(doc, 1), "servClass")));
    cJSON_Delete(doc);

    us_req(OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL);
    CHECK_INT(405, sent.status);
    us_req(OGS_SBI_HTTP_METHOD_PUT, NULL, US_BODY("urn:example:three"));
    CHECK_INT(405, sent.status);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.26.7.2: “In this Release of the specification, there are no additional protocol errors applicable for the MBSUserService API.”
 * The NEF adds no protocol error to the API: every cause with which it refuses a request of the API is one of Table 5.2.7.2-1 of
 * TS 29.500 with the status code of the table (a refusal for which the table has no cause carries none).
 */
static void test_e4c27a83e4cc_the_user_service_api_adds_no_protocol_error_of_its_own(void)
{
    static const char *const bodies[] = {
        NULL, "", "[]", "{}", "not json", "{\"servType\":\"BROADCAST\"}", "{\"extServiceIds\":[],\"servType\":\"NO_SUCH_TYPE\"}",
        "{\"extServiceIds\":[\"x\"],\"servType\":1}", "{\"extServiceIds\":\"x\"}",
    };
    size_t i;
    int refused = 0;

    reset();
    for (i = 0; i < sizeof(bodies) / sizeof(bodies[0]); i++) {
        rows_clear();
        us_req(OGS_SBI_HTTP_METHOD_POST, NULL, bodies[i]);
        if (sent.answers && sent.status >= 400) {
            refused++;
            CHECK(rows_common_error_listed(sent.status, sent.cause));
        }
        rows_clear();
        us_req(OGS_SBI_HTTP_METHOD_PUT, "no-such-service", bodies[i]);
        if (sent.answers && sent.status >= 400) {
            refused++;
            CHECK(rows_common_error_listed(sent.status, sent.cause));
        }
    }
    CHECK(refused >= 8);

    /* a user service that the NEF does not hold, and the methods that no resource has */
    us_req(OGS_SBI_HTTP_METHOD_GET, "no-such-service", NULL);
    CHECK_INT(404, sent.status);
    CHECK(rows_common_error_listed(sent.status, sent.cause));
    us_req(OGS_SBI_HTTP_METHOD_DELETE, "no-such-service", NULL);
    CHECK_INT(404, sent.status);
    CHECK(rows_common_error_listed(sent.status, sent.cause));
    us_req(OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL);
    CHECK_INT(405, sent.status);
    CHECK(rows_common_error_listed(sent.status, sent.cause));
    reset();
}

int main(void)
{
    if (rows_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NEF context\n");
        return 2;
    }

    test_f2fa44123a7b_the_get_on_the_collection_takes_no_body_and_returns_the_array_of_the_user_services();
    test_e4c27a83e4cc_the_user_service_api_adds_no_protocol_error_of_its_own();

    rows_teardown();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
