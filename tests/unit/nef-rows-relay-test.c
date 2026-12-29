/*
 * Unit test of the MBS User Service and MBS User Data Ingest Session APIs of the NEF (TS 29.522 V19.7.0, clauses 5.26 and 5.27),
 * which the NEF relays to the MBSF (TS 29.580): the request of the AF goes to nef_api_handle_request() of the API it names, the
 * answer of the MBSF to nef_api_handle_response(), the status notification of the MBSF to nef_api_handle_notification(); what the
 * NEF asks of the MBSF, what it answers the AF and what it posts to the notification URI of the AF is what the test reads.
 * Self-contained (its own main, the harness of nef-rows-harness.c): `meson test nef-rows-relay`.
 *
 * Cases of board 84 (function NEF, cards 483, 523 and 847): 16495434814d, 486b5f5643ea, 4d3f3e64306e, 5c648f62badb,
 * 7bc2c0ca7cf1, 82d5e7f51112, 98300a801657, 9bf7b6fa7782, a4b16ce9b4fb, a4c34018ed23, ddf3cd375867, df9d755f2c26,
 * f15caa2e9f1e, 1a3024813e08, 20d1f3cdb36e, 30c367bc0177, 7e6b57fe737a, 8b2f648a953f, a7aa688a7dc3, ba6248b04182,
 * d4f0e7b4355f, 0a5959c3bf3b, 231eb35b90af, 26a89bc7bdba, 2cc6c6447a0c, 2d1d3a5b82de, 30031ffb82fa, 31c3f919ab43,
 * 32848753e289, 376c8fe1af77, 5b94ec6ed264, 6a68a57baeb5, 71fc349f1047, 79f51a1ae90b, 7a28f959c610, 8645ca59def1 and
 * 9574a0ed3dcb.
 */

#include "nef-rows-harness.h"
#include "nnef-relay-api.h"
#include "nnef-oauth2.h"

#define AF_URI "http://127.77.0.98:9/n"
#define US_LOC "http://mbsf.test/nmbsf-mbs-us/v1/mbs-user-services/us-1"
#define ING_LOC "http://mbsf.test/nmbsf-mbs-ud-ingest/v1/sessions/ing-1"
#define SUB_LOC "http://mbsf.test/nmbsf-mbs-ud-ingest/v1/status-subscriptions/sub-1"

#define US_BODY "{\"extServiceIds\":[\"urn:example:svc\"],\"servType\":\"BROADCAST\",\"servClass\":\"urn:example:class\"," \
    "\"servAnnModes\":[\"PASSED_BACK\"],\"servNameDescs\":[{\"language\":\"en\",\"servName\":\"News\"}]}"
#define DIST_INFOS "\"mbsDisSessInfos\":{\"d1\":{\"distrMethod\":\"OBJECT\",\"maxContBitRate\":\"1 Mbps\"}}"
#define PROBLEM "{\"status\":404,\"cause\":\"CONTEXT_NOT_FOUND\",\"detail\":\"no such resource at the MBSF\"}"

/* ---------------------------------------------------------------- the entry points by API */

static void us_h(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    nef_api_handle_request(&nef_api_mbs_us, stream, message, request);
}

static void ing_h(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    nef_api_handle_request(&nef_api_mbs_ingest_session, stream, message, request);
}

static void sub_h(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    nef_api_handle_request(&nef_api_mbs_ingest_subsc, stream, message, request);
}

static void us_r(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    nef_api_handle_response(&nef_api_mbs_us, res, stream, response);
}

static void ing_r(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    nef_api_handle_response(&nef_api_mbs_ingest_session, res, stream, response);
}

static void sub_r(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    nef_api_handle_response(&nef_api_mbs_ingest_subsc, res, stream, response);
}

static void us_req(const char *method, const char *id, const char *body)
{
    rows_af_request(us_h, NEF_API_NAME_MBS_US, method, NEF_RESOURCE_NAME_MBS_USER_SERVICES, id, NULL, body);
}

static void ing_req(const char *method, const char *id, const char *body)
{
    rows_af_request(ing_h, NEF_API_NAME_MBS_UD_INGEST, method, NEF_RESOURCE_NAME_SESSIONS, id, NULL, body);
}

static void sub_req(const char *method, const char *id, const char *body)
{
    rows_af_request(sub_h, NEF_API_NAME_MBS_UD_INGEST, method, NEF_RESOURCE_NAME_STATUS_SUBSCRIPTIONS, id, NULL, body);
}

static void us_ans(int status, const char *location, const char *body)
{
    rows_producer_answers_last(us_r, status, location, body);
}

static void ing_ans(int status, const char *location, const char *body)
{
    rows_producer_answers_last(ing_r, status, location, body);
}

static void sub_ans(int status, const char *location, const char *body)
{
    rows_producer_answers_last(sub_r, status, location, body);
}

static void reset(void)
{
    rows_clear();
    rows_af_clear();
    nef_res_remove_all();
    ogs_sbi_oauth2_config()->require_token = false;
}

/* ---------------------------------------------------------------- the resources the AF has created */

/* An MBS User Service created through the NEF and provisioned at the MBSF (us-1) */
static nef_res_t *us_create(void)
{
    nef_res_t *res = NULL;

    rows_clear_out();
    us_req(OGS_SBI_HTTP_METHOD_POST, NULL, US_BODY);
    res = out.res;
    us_ans(201, US_LOC, US_BODY);
    rows_clear_out();
    return res;
}

/* An ingest session of \p us (ing-1) */
static nef_res_t *ing_create(nef_res_t *us)
{
    nef_res_t *res = NULL;
    char *body = ogs_msprintf("{\"mbsUserServId\":\"%s\",%s}", us->res_id, DIST_INFOS);
    char *answer = ogs_msprintf("{\"mbsUserServId\":\"us-1\",%s}", DIST_INFOS);

    rows_clear_out();
    ing_req(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    res = out.res;
    ing_ans(201, ING_LOC, answer);
    rows_clear_out();
    ogs_free(body);
    ogs_free(answer);
    return res;
}

/* A status subscription for \p ing (sub-1) whose notification URI is the AF's */
static nef_res_t *sub_create(nef_res_t *ing)
{
    nef_res_t *res = NULL;
    char *body = ogs_msprintf("{\"mbsIngSessionId\":\"%s\",\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}],"
            "\"notifUri\":\"" AF_URI "\"}", ing->res_id);
    char *answer = ogs_msprintf("{\"mbsIngSessionId\":\"ing-1\",\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}],"
            "\"notifUri\":\"http://nef.test/nnef-callback/v1/mbs-ud-ingest-status-notify/%s\"}", "x");

    rows_clear_out();
    sub_req(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    res = out.res;
    sub_ans(201, SUB_LOC, answer);
    rows_clear_out();
    ogs_free(body);
    ogs_free(answer);
    return res;
}

/* The three resources, the AF's view cleared */
typedef struct { nef_res_t *us, *ing, *sub; } chain_t;

static chain_t chain_create(void)
{
    chain_t c;

    c.us = us_create();
    c.ing = ing_create(c.us);
    c.sub = sub_create(c.ing);
    rows_clear();
    return c;
}

/* ---------------------------------------------------------------- card 483: the MBS User Data Ingest Session */

/*
 * TS 29.522 V19.7.0 clause 4.4.29.6.5: “Upon reception of a successful response from the MBSF, as defined in 3GPP TS 29.580 [66], the NEF shall return a Nnef_MBSUserDataIngestSession_Delete response message with an HTTP "204 No Content" status code, as specified in clause 5.27.2.3.3.4.”
 * The MBSF has deleted the ingest session: the AF is answered 204 with no body and the NEF no longer has the resource.
 */
static void test_16495434814d_the_deletion_of_an_ingest_session_is_answered_204(void)
{
    chain_t c;
    char *id = NULL;

    reset();
    c = chain_create();
    id = ogs_strdup(c.ing->res_id);
    ing_req(OGS_SBI_HTTP_METHOD_DELETE, id, NULL);
    CHECK_INT(0, sent.answers);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    ing_ans(204, NULL, NULL);
    CHECK_INT(1, sent.answers);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    CHECK(nef_res_find(NEF_RES_MBS_INGEST_SESSION, id) == NULL);
    ogs_free(id);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.6.4: “If the AF is authorized, the NEF shall then trigger the Nmbsf_MBSUserDataIngestSession service API of the MBSF to request the update/modification of the corresponding MBS User Data Ingest Session at the MBSF, as specified in 3GPP TS 29.580 [66].”
 * An authorized AF that updates an ingest session makes the NEF trigger the update at the MBSF, the PUT as a full replacement
 * and the PATCH as a merge patch, on the session the MBSF knows by its own id; the id of the user service the body names is
 * the one of the MBSF.
 */
static void test_486b5f5643ea_the_update_of_an_ingest_session_goes_to_the_mbsf(void)
{
    chain_t c;
    char *put = NULL;

    reset();
    c = chain_create();
    put = ogs_msprintf("{\"mbsUserServId\":\"%s\",%s}", c.us->res_id, DIST_INFOS);
    ing_req(OGS_SBI_HTTP_METHOD_PUT, c.ing->res_id, put);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PUT, out.method);
    CHECK_STR("nmbsf-mbs-ud-ingest", out.service_name);
    CHECK_STR("sessions", out.res0);
    CHECK_STR("ing-1", out.res1);
    CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, out.content_type);
    CHECK_STR("us-1", rows_json_string(out.body, "mbsUserServId"));
    ing_ans(204, NULL, NULL);

    rows_clear_out();
    ing_req(OGS_SBI_HTTP_METHOD_PATCH, c.ing->res_id, "{\"actPeriods\":null}");
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_STR("ing-1", out.res1);
    CHECK_STR(OGS_SBI_CONTENT_MERGE_PATCH_TYPE, out.content_type);
    CHECK_STR("{\"actPeriods\":null}", out.body);
    ogs_free(put);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.6.5: “If the AF is authorized, the NEF shall then trigger the Nmbsf_MBSUserDataIngestSession service API of the MBSF to request the deletion of the corresponding MBS User Data Ingest Session at the MBSF, as specified in 3GPP TS 29.580 [66].”
 * The deletion of a status subscription by an authorized AF is triggered at the MBSF on the subscription the MBSF knows by its
 * own id.
 */
static void test_4d3f3e64306e_the_deletion_of_a_status_subscription_goes_to_the_mbsf(void)
{
    chain_t c;

    reset();
    c = chain_create();
    sub_req(OGS_SBI_HTTP_METHOD_DELETE, c.sub->res_id, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("nmbsf-mbs-ud-ingest", out.service_name);
    CHECK_STR("status-subscriptions", out.res0);
    CHECK_STR("sub-1", out.res1);
    CHECK(out.body == NULL);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.6.4: “Upon reception of a successful response from the MBSF, as defined in 3GPP TS 29.580 [66], the NEF shall return a Nnef_MBSUserDataIngestSession_Update response”
 * When the MBSF has updated the ingest session the AF is answered 200 with the representation of the updated session, in which the
 * user service is named by the id the NEF assigned, or 204 when the MBSF answered without a body.
 */
static void test_5c648f62badb_the_update_of_an_ingest_session_is_answered_200_or_204(void)
{
    chain_t c;
    char *answer = NULL;

    reset();
    c = chain_create();
    ing_req(OGS_SBI_HTTP_METHOD_PATCH, c.ing->res_id, "{\"actPeriods\":null}");
    answer = ogs_msprintf("{\"mbsUserServId\":\"us-1\",%s,\"mbsUserServiceAnmtUrl\":\"http://example.test/a\"}", DIST_INFOS);
    ing_ans(200, NULL, answer);
    CHECK_INT(200, sent.status);
    CHECK_STR(c.us->res_id, rows_json_string(sent.body, "mbsUserServId"));
    CHECK_STR("http://example.test/a", rows_json_string(sent.body, "mbsUserServiceAnmtUrl"));
    CHECK_HAS(sent.body, "\"mbsDisSessInfos\"");

    ing_req(OGS_SBI_HTTP_METHOD_PATCH, c.ing->res_id, "{\"actPeriods\":null}");
    ing_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    ogs_free(answer);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.6.5: “If the AF is authorized, the NEF shall then trigger the Nmbsf_MBSUserDataIngestSession service API of the MBSF to request the deletion of the corresponding MBS User Data Ingest Session at the MBSF, as specified in 3GPP TS 29.580 [66].”
 * The deletion of an ingest session by an authorized AF is triggered at the MBSF on the session the MBSF knows by its own id.
 */
static void test_7bc2c0ca7cf1_the_deletion_of_an_ingest_session_goes_to_the_mbsf(void)
{
    chain_t c;

    reset();
    c = chain_create();
    ing_req(OGS_SBI_HTTP_METHOD_DELETE, c.ing->res_id, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("nmbsf-mbs-ud-ingest", out.service_name);
    CHECK_STR("sessions", out.res0);
    CHECK_STR("ing-1", out.res1);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.6.7: “Upon reception of a successful response from the MBSF, as defined in 3GPP TS 29.580 [66], the NEF shall return a”
 * When the MBSF has modified the status subscription the AF is answered 200 with the representation of the subscription, whose
 * notification URI is the AF's own and whose ingest session is named by the id the NEF assigned, or 204 when the MBSF answered
 * without a body.
 */
static void test_82d5e7f51112_the_modification_of_a_status_subscription_is_answered_200_or_204(void)
{
    chain_t c;
    char *body = NULL, *answer = NULL;

    reset();
    c = chain_create();
    body = ogs_msprintf("{\"mbsIngSessionId\":\"%s\",\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}],"
            "\"notifUri\":\"" AF_URI "\"}", c.ing->res_id);
    sub_req(OGS_SBI_HTTP_METHOD_PUT, c.sub->res_id, body);
    answer = ogs_msprintf("{\"mbsIngSessionId\":\"ing-1\",\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}],"
            "\"notifUri\":\"http://nef.test/nnef-callback/v1/mbs-ud-ingest-status-notify/%s\"}", c.sub->res_id);
    sub_ans(200, NULL, answer);
    CHECK_INT(200, sent.status);
    CHECK_STR(c.ing->res_id, rows_json_string(sent.body, "mbsIngSessionId"));
    CHECK_STR(AF_URI, rows_json_string(sent.body, "notifUri"));

    sub_req(OGS_SBI_HTTP_METHOD_PUT, c.sub->res_id, body);
    sub_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    ogs_free(body);
    ogs_free(answer);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.6.3: “If the AF is authorized, the NEF shall then trigger the Nmbsf_MBSUserDataIngestSession service API of the MBSF to request the retrieval of the corresponding MBS User Data Ingest Session at the MBSF, as specified in 3GPP TS 29.580 [66].”
 * The retrieval of an ingest session by an authorized AF is triggered at the MBSF on the session the MBSF knows by its own id.
 */
static void test_98300a801657_the_retrieval_of_an_ingest_session_goes_to_the_mbsf(void)
{
    chain_t c;

    reset();
    c = chain_create();
    ing_req(OGS_SBI_HTTP_METHOD_GET, c.ing->res_id, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_GET, out.method);
    CHECK_STR("nmbsf-mbs-ud-ingest", out.service_name);
    CHECK_STR("sessions", out.res0);
    CHECK_STR("ing-1", out.res1);
    CHECK(out.body == NULL);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.6.2: “On failure or if the NEF receives an error response from the MBSF, the NEF shall take proper error handling actions, as specified in clause 5.27.7, and respond to the AF with an appropriate error status code.”
 * An error response of the MBSF to an operation on an ingest session is answered to the AF with its status code and its
 * ProblemDetails; an answer that is not the one the creation needs (no Location) fails the creation with an error of the NEF
 * and leaves no resource behind.
 */
static void test_9bf7b6fa7782_an_error_of_the_mbsf_on_an_ingest_session_is_answered_to_the_af(void)
{
    chain_t c;
    nef_res_t *res = NULL;
    char *body = NULL, *id = NULL;

    reset();
    c = chain_create();
    ing_req(OGS_SBI_HTTP_METHOD_GET, c.ing->res_id, NULL);
    ing_ans(404, NULL, PROBLEM);
    CHECK_INT(404, sent.status);
    CHECK_JSON(PROBLEM, sent.body);
    CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, sent.content_type);

    ing_req(OGS_SBI_HTTP_METHOD_DELETE, c.ing->res_id, NULL);
    ing_ans(500, NULL, NULL);
    CHECK_INT(500, sent.status);
    CHECK_STR(OGS_SBI_CONTENT_PROBLEM_TYPE, sent.content_type);
    CHECK_HAS(sent.body, "\"status\":500");
    CHECK(nef_res_find(NEF_RES_MBS_INGEST_SESSION, c.ing->res_id) == c.ing);

    /* a creation that failed leaves nothing behind */
    body = ogs_msprintf("{\"mbsUserServId\":\"%s\",%s}", c.us->res_id, DIST_INFOS);
    rows_clear_out();
    ing_req(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    res = out.res;
    id = res ? ogs_strdup(res->res_id) : NULL;
    ing_ans(403, NULL, "{\"status\":403,\"cause\":\"MBS_USER_SERVICE_NOT_ALLOWED\"}");
    CHECK_INT(403, sent.status);
    CHECK(id && nef_res_find(NEF_RES_MBS_INGEST_SESSION, id) == NULL);
    if (id)
        ogs_free(id);
    ogs_free(body);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.6.4: “If the AF is authorized, the NEF shall then trigger the Nmbsf_MBSUserDataIngestSession service API of the MBSF to request the update/modification of the corresponding MBS User Data Ingest Session at the MBSF, as specified in 3GPP TS 29.580 [66].”
 * The update of a status subscription by an authorized AF is triggered at the MBSF on the subscription the MBSF knows by its own
 * id, with the notification URI of the NEF in place of the AF's.
 */
static void test_a4b16ce9b4fb_the_update_of_a_status_subscription_goes_to_the_mbsf(void)
{
    chain_t c;
    char *body = NULL;

    reset();
    c = chain_create();
    body = ogs_msprintf("{\"mbsIngSessionId\":\"%s\",\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}],"
            "\"notifUri\":\"" AF_URI "\"}", c.ing->res_id);
    sub_req(OGS_SBI_HTTP_METHOD_PUT, c.sub->res_id, body);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PUT, out.method);
    CHECK_STR("nmbsf-mbs-ud-ingest", out.service_name);
    CHECK_STR("status-subscriptions", out.res0);
    CHECK_STR("sub-1", out.res1);
    CHECK_STR("ing-1", rows_json_string(out.body, "mbsIngSessionId"));
    CHECK_HAS(out.body, "/nnef-callback/v1/mbs-ud-ingest-status-notify/");
    CHECK_LACKS(out.body, AF_URI);
    sub_ans(204, NULL, NULL);

    rows_clear_out();
    sub_req(OGS_SBI_HTTP_METHOD_PATCH, c.sub->res_id, "{\"notifUri\":\"" AF_URI "\"}");
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_STR(OGS_SBI_CONTENT_MERGE_PATCH_TYPE, out.content_type);
    CHECK_STR("sub-1", out.res1);
    CHECK_HAS(out.body, "/nnef-callback/v1/mbs-ud-ingest-status-notify/");
    CHECK_LACKS(out.body, AF_URI);
    ogs_free(body);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.6.9: “This procedure is used by the NEF to send MBS User Data Ingest Session status change notifications to a previously subscribed AF.”
 * A status notification of the MBSF for a subscription of the AF is sent to the notification URI of the AF, naming the ingest
 * session by the id the NEF assigned, and the MBSF is answered 204.
 */
static void test_a4c34018ed23_a_status_notification_of_the_mbsf_reaches_the_subscribed_af(void)
{
    chain_t c;
    char *note = NULL;

    reset();
    c = chain_create();
    note = ogs_strdup("{\"mbsIngSessionId\":\"ing-1\",\"eventNotifs\":[{\"statusEvent\":\"DIST_SESS_STARTED\","
            "\"timeStamp\":\"2030-01-01T10:00:00Z\"}]}");
    rows_notification(nef_api_handle_notification, NEF_CALLBACK_RESOURCE_INGEST_STATUS, c.sub->res_id, note);
    CHECK_INT(1, peer.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, peer.method);
    CHECK_STR(AF_URI, peer.uri);
    CHECK_STR(c.ing->res_id, rows_json_string(peer.body, "mbsIngSessionId"));
    CHECK_HAS(peer.body, "\"statusEvent\":\"DIST_SESS_STARTED\"");
    CHECK_HAS(peer.body, "2030-01-01T10:00:00Z");
    CHECK_INT(204, sent.status);

    /* a subscription the NEF does not hold is not notified */
    rows_clear();
    rows_notification(nef_api_handle_notification, NEF_CALLBACK_RESOURCE_INGEST_STATUS, "unknown", note);
    CHECK_INT(0, peer.requests);
    CHECK_INT(404, sent.status);
    ogs_free(note);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.6.8: “Upon reception of a successful response from the MBSF, as defined in 3GPP TS 29.580 [66], the NEF shall return a Nnef_MBSUserDataIngestSession_StatusUnsubscribe response message with an HTTP "204 No Content" status code, as specified in clause 5.27.2.5.3.4.”
 * When the MBSF has deleted the status subscription the AF is answered 204 with no body and the NEF no longer has it.
 */
static void test_ddf3cd375867_the_status_unsubscribe_is_answered_204(void)
{
    chain_t c;
    char *id = NULL;

    reset();
    c = chain_create();
    id = ogs_strdup(c.sub->res_id);
    sub_req(OGS_SBI_HTTP_METHOD_DELETE, id, NULL);
    sub_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    CHECK(nef_res_find(NEF_RES_MBS_INGEST_SUBSC, id) == NULL);
    ogs_free(id);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.6.3: “On failure or if the NEF receives an error code from the MBSF, the NEF shall take proper error handling actions, as specified in clause 5.27.7, and respond to the AF with an appropriate error status code.”
 * An error response of the MBSF to an operation on a status subscription is answered to the AF with its status code and its
 * ProblemDetails, and a subscription whose creation the MBSF refused is not kept.
 */
static void test_df9d755f2c26_an_error_of_the_mbsf_on_a_status_subscription_is_answered_to_the_af(void)
{
    chain_t c;
    nef_res_t *res = NULL;
    char *body = NULL, *id = NULL;

    reset();
    c = chain_create();
    sub_req(OGS_SBI_HTTP_METHOD_DELETE, c.sub->res_id, NULL);
    sub_ans(404, NULL, PROBLEM);
    CHECK_INT(404, sent.status);
    CHECK_JSON(PROBLEM, sent.body);
    CHECK(nef_res_find(NEF_RES_MBS_INGEST_SUBSC, c.sub->res_id) == c.sub);

    body = ogs_msprintf("{\"mbsIngSessionId\":\"%s\",\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}],"
            "\"notifUri\":\"" AF_URI "\"}", c.ing->res_id);
    rows_clear_out();
    sub_req(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    res = out.res;
    id = res ? ogs_strdup(res->res_id) : NULL;
    sub_ans(400, NULL, "{\"status\":400,\"cause\":\"INVALID_EVENT\"}");
    CHECK_INT(400, sent.status);
    CHECK_HAS(sent.body, "INVALID_EVENT");
    CHECK(id && nef_res_find(NEF_RES_MBS_INGEST_SUBSC, id) == NULL);
    if (id)
        ogs_free(id);
    ogs_free(body);
    reset();
}

int main(void)
{
    if (rows_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NEF context\n");
        return 2;
    }

    test_16495434814d_the_deletion_of_an_ingest_session_is_answered_204();
    test_486b5f5643ea_the_update_of_an_ingest_session_goes_to_the_mbsf();
    test_4d3f3e64306e_the_deletion_of_a_status_subscription_goes_to_the_mbsf();
    test_5c648f62badb_the_update_of_an_ingest_session_is_answered_200_or_204();
    test_7bc2c0ca7cf1_the_deletion_of_an_ingest_session_goes_to_the_mbsf();
    test_82d5e7f51112_the_modification_of_a_status_subscription_is_answered_200_or_204();
    test_98300a801657_the_retrieval_of_an_ingest_session_goes_to_the_mbsf();
    test_9bf7b6fa7782_an_error_of_the_mbsf_on_an_ingest_session_is_answered_to_the_af();
    test_a4b16ce9b4fb_the_update_of_a_status_subscription_goes_to_the_mbsf();
    test_a4c34018ed23_a_status_notification_of_the_mbsf_reaches_the_subscribed_af();
    test_ddf3cd375867_the_status_unsubscribe_is_answered_204();
    test_df9d755f2c26_an_error_of_the_mbsf_on_a_status_subscription_is_answered_to_the_af();



    rows_teardown();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
