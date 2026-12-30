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
static void test_5c648f62badb_1c3bb9172efb_1e93190253b2_the_update_of_an_ingest_session_is_answered_200_or_204(void)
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
static void test_a4c34018ed23_bc1493e50227_fd28d3a41f9c_a_status_notification_of_the_mbsf_reaches_the_subscribed_af(void)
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

/*
 * TS 29.522 V19.7.0 clause 4.4.29.6.3: “Upon reception of a successful response from the MBSF, as defined in 3GPP TS 29.580 [66], the NEF shall return a Nnef_MBSUserDataIngestSession_Retrieve”
 * When the MBSF has returned the ingest session the AF is answered 200 with the representation of the session, in which the user
 * service is named by the id the NEF assigned.
 */
static void test_f15caa2e9f1e_the_retrieval_of_an_ingest_session_is_answered_200_with_the_representation(void)
{
    chain_t c;
    char *answer = NULL;

    reset();
    c = chain_create();
    ing_req(OGS_SBI_HTTP_METHOD_GET, c.ing->res_id, NULL);
    answer = ogs_msprintf("{\"mbsUserServId\":\"us-1\",%s}", DIST_INFOS);
    ing_ans(200, NULL, answer);
    CHECK_INT(200, sent.status);
    CHECK_STR(c.us->res_id, rows_json_string(sent.body, "mbsUserServId"));
    CHECK_HAS(sent.body, "\"distrMethod\":\"OBJECT\"");
    ogs_free(answer);
    reset();
}

/* ---------------------------------------------------------------- card 523: the resources of the MBSUserDataIngestSession API */

/*
 * TS 29.522 V19.7.0 clause 5.27.2.1: “Modify an existing "Individual MBS User Data Ingest Session Status Subscription" resource managed by the NEF.”
 * A PATCH of an individual status subscription is relayed to the MBSF as a merge patch of the subscription the MBSF knows by its
 * own id, and the answer of the MBSF is the answer to the AF.
 */
static void test_1a3024813e08_the_patch_of_a_status_subscription_is_relayed_as_a_merge_patch(void)
{
    chain_t c;

    reset();
    c = chain_create();
    sub_req(OGS_SBI_HTTP_METHOD_PATCH, c.sub->res_id, "{\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_TERMINATED\"}]}");
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_STR("status-subscriptions", out.res0);
    CHECK_STR("sub-1", out.res1);
    CHECK_STR(OGS_SBI_CONTENT_MERGE_PATCH_TYPE, out.content_type);
    CHECK_HAS(out.body, "DIST_SESS_TERMINATED");
    sub_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.1: “This clause describes the structure for the Resource URIs as shown in figure 5.27.2.1-1 and the resources and HTTP methods used for the MBSUserDataIngestSession API.”
 * The API 3gpp-mbs-ud-ingest has the collections /sessions and /status-subscriptions, each with its individual resource under
 * {id}; the API is found by the collection, and the Location of a created resource names the collection and the id.
 */
static void test_20d1f3cdb36e_the_api_has_the_collections_with_their_individual_resources(void)
{
    chain_t c;
    char *expected = NULL;

    reset();
    CHECK(nef_api_find("3gpp-mbs-ud-ingest", "sessions") == &nef_api_mbs_ingest_session);
    CHECK(nef_api_find("3gpp-mbs-ud-ingest", "status-subscriptions") == &nef_api_mbs_ingest_subsc);
    CHECK(nef_api_find("3gpp-mbs-ud-ingest", "mbs-user-services") == NULL);
    CHECK(nef_api_find("3gpp-mbs-ud-ingest", "configurations") == NULL);

    c = chain_create();
    ing_req(OGS_SBI_HTTP_METHOD_GET, c.ing->res_id, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR("sessions", out.res0);
    sub_req(OGS_SBI_HTTP_METHOD_GET, c.sub->res_id, NULL);
    CHECK_STR("status-subscriptions", out.res0);

    /* an individual resource of one collection is not found under the other */
    rows_clear();
    sub_req(OGS_SBI_HTTP_METHOD_GET, c.ing->res_id, NULL);
    CHECK_INT(404, sent.status);
    CHECK_INT(0, out.requests);

    /* the Location of a creation */
    rows_clear();
    {
        char *body = ogs_msprintf("{\"mbsIngSessionId\":\"%s\",\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}],"
                "\"notifUri\":\"" AF_URI "\"}", c.ing->res_id);
        nef_res_t *res = NULL;

        sub_req(OGS_SBI_HTTP_METHOD_POST, NULL, body);
        res = out.res;
        sub_ans(201, SUB_LOC "-2", body);
        expected = res ? ogs_msprintf("http://nef.test/3gpp-mbs-ud-ingest/v1/status-subscriptions/%s", res->res_id) : NULL;
        CHECK_STR(expected ? expected : "", sent.location);
        ogs_free(body);
    }
    if (expected)
        ogs_free(expected);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.1: “Request the creation of a new MBS User Data Ingest Session Status Subscription.”
 * A POST on /status-subscriptions creates a status subscription for an ingest session of the NEF: the NEF requests it at the
 * MBSF with its own notification URI, and answers the AF 201 with the Location of the subscription it created.
 */
static void test_30c367bc0177_a_post_on_the_status_subscriptions_creates_a_subscription(void)
{
    chain_t c;
    nef_res_t *res = NULL;
    char *body = NULL, *location = NULL;

    reset();
    c = chain_create();
    body = ogs_msprintf("{\"mbsIngSessionId\":\"%s\",\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}],"
            "\"notifUri\":\"" AF_URI "\"}", c.ing->res_id);
    rows_clear_out();
    sub_req(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    res = out.res;
    CHECK(res != NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, out.method);
    CHECK_STR("nmbsf-mbs-ud-ingest", out.service_name);
    CHECK_STR("status-subscriptions", out.res0);
    CHECK_STR("ing-1", rows_json_string(out.body, "mbsIngSessionId"));
    CHECK_HAS(out.body, "/nnef-callback/v1/mbs-ud-ingest-status-notify/");
    CHECK_INT(0, sent.answers);

    sub_ans(201, SUB_LOC, body);
    CHECK_INT(201, sent.status);
    location = res ? ogs_msprintf("http://nef.test/3gpp-mbs-ud-ingest/v1/status-subscriptions/%s", res->res_id) : NULL;
    CHECK_STR(location ? location : "", sent.location);
    CHECK_STR(AF_URI, rows_json_string(sent.body, "notifUri"));
    if (location)
        ogs_free(location);
    ogs_free(body);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.1: “Delete an existing "Individual MBS User Data Ingest Session Status Subscription" resource managed by the NEF.”
 * A DELETE of an individual status subscription is relayed to the MBSF, and a subscription the NEF does not manage is answered 404.
 */
static void test_7e6b57fe737a_the_delete_of_a_status_subscription_is_relayed_and_an_unknown_one_is_404(void)
{
    chain_t c;

    reset();
    c = chain_create();
    sub_req(OGS_SBI_HTTP_METHOD_DELETE, c.sub->res_id, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("sub-1", out.res1);

    rows_clear();
    sub_req(OGS_SBI_HTTP_METHOD_DELETE, "no-such-subscription", NULL);
    CHECK_INT(404, sent.status);
    CHECK_INT(0, out.requests);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.1: “Retrieve an existing "Individual MBS User Data Ingest Session Status Subscription" resource managed by the NEF.”
 * A GET of an individual status subscription is relayed to the MBSF, and a subscription the NEF does not manage is answered 404.
 */
static void test_8b2f648a953f_the_get_of_a_status_subscription_is_relayed_and_an_unknown_one_is_404(void)
{
    chain_t c;
    char *answer = NULL;

    reset();
    c = chain_create();
    sub_req(OGS_SBI_HTTP_METHOD_GET, c.sub->res_id, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_GET, out.method);
    CHECK_STR("status-subscriptions", out.res0);
    CHECK_STR("sub-1", out.res1);
    answer = ogs_msprintf("{\"mbsIngSessionId\":\"ing-1\",\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}],"
            "\"notifUri\":\"http://nef.test/nnef-callback/v1/mbs-ud-ingest-status-notify/%s\"}", c.sub->res_id);
    sub_ans(200, NULL, answer);
    CHECK_INT(200, sent.status);
    CHECK_STR(AF_URI, rows_json_string(sent.body, "notifUri"));
    CHECK_STR(c.ing->res_id, rows_json_string(sent.body, "mbsIngSessionId"));

    rows_clear();
    sub_req(OGS_SBI_HTTP_METHOD_GET, "no-such-subscription", NULL);
    CHECK_INT(404, sent.status);
    CHECK_INT(0, out.requests);
    ogs_free(answer);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.1: “Retrieve all the active MBS User Data Ingest Session Status Subscription(s) managed by the NEF.”
 * A GET on /status-subscriptions returns the status subscriptions the NEF manages, from its own store and without a request to
 * the MBSF; with none it is the empty array.
 */
static void test_a7aa688a7dc3_the_get_of_the_status_subscriptions_returns_those_the_nef_manages(void)
{
    chain_t c;
    cJSON *doc = NULL;

    reset();
    sub_req(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_STR("[]", sent.body);

    c = chain_create();
    (void)c;
    rows_clear();
    sub_req(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_INT(0, out.requests);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(cJSON_IsArray(doc));
    CHECK_INT(1, cJSON_GetArraySize(doc));
    CHECK_STR(AF_URI, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(doc, 0), "notifUri")));
    cJSON_Delete(doc);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.26.2.1: “This clause describes the structure for the Resource URIs as shown in figure 5.26.2.1-1 and the resources and HTTP methods used for the MBSUserService API.”
 * The MBSUserService API is served under the API name 3gpp-mbs-us with the collection mbs-user-services and the individual
 * resource {mbsUserServId}, and relayed to the MBSF.
 */
static void test_ba6248b04182_9185b40acd4d_be733c9867ad_the_mbs_user_service_api_has_the_collection_and_the_individual_resource(void)
{
    nef_res_t *us = NULL;
    char *location = NULL;

    reset();
    CHECK(nef_api_find("3gpp-mbs-us", "mbs-user-services") == &nef_api_mbs_us);
    CHECK(nef_api_find("3gpp-mbs-us", "sessions") == NULL);
    CHECK_STR("nmbsf-mbs-us", nef_api_mbs_us.sbi_name);

    rows_clear_out();
    us_req(OGS_SBI_HTTP_METHOD_POST, NULL, US_BODY);
    us = out.res;
    CHECK_STR("nmbsf-mbs-us", out.service_name);
    CHECK_STR("mbs-user-services", out.res0);
    us_ans(201, US_LOC, US_BODY);
    CHECK_INT(201, sent.status);
    location = us ? ogs_msprintf("http://nef.test/3gpp-mbs-us/v1/mbs-user-services/%s", us->res_id) : NULL;
    CHECK_STR(location ? location : "", sent.location);

    us_req(OGS_SBI_HTTP_METHOD_GET, us ? us->res_id : "", NULL);
    CHECK_STR("mbs-user-services", out.res0);
    CHECK_STR("us-1", out.res1);
    if (location)
        ogs_free(location);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.1: “Update an existing "Individual MBS User Data Ingest Session Status Subscription" resource managed by the NEF.”
 * A PUT of an individual status subscription is relayed to the MBSF as a full replacement: the body must be complete (without
 * the notification URI it is refused with 400) and the MBSF is asked with the notification URI of the NEF.
 */
static void test_d4f0e7b4355f_the_put_of_a_status_subscription_is_checked_and_relayed(void)
{
    chain_t c;
    char *body = NULL;

    reset();
    c = chain_create();
    body = ogs_msprintf("{\"mbsIngSessionId\":\"%s\",\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}]}", c.ing->res_id);
    sub_req(OGS_SBI_HTTP_METHOD_PUT, c.sub->res_id, body);
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_INT(0, out.requests);
    ogs_free(body);

    body = ogs_msprintf("{\"mbsIngSessionId\":\"%s\",\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}],"
            "\"notifUri\":\"" AF_URI "\"}", c.ing->res_id);
    sub_req(OGS_SBI_HTTP_METHOD_PUT, c.sub->res_id, body);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PUT, out.method);
    CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, out.content_type);
    CHECK_STR("sub-1", out.res1);
    CHECK_HAS(out.body, "/nnef-callback/v1/mbs-ud-ingest-status-notify/");
    ogs_free(body);
    reset();
}

/* ---------------------------------------------------------------- card 847: the MBS User Service API and the status subscriptions */

/*
 * TS 29.522 V19.7.0 clause 4.4.29.5.5: “If the AF is authorized, the NEF shall then trigger the Nmbsf_MBSUserService service API of the MBSF to request the deletion of the corresponding MBS User Service at the MBSF, as specified in 3GPP TS 29.580 [66].”
 * The deletion of an MBS User Service by an authorized AF is triggered at the MBSF on the service the MBSF knows by its own id;
 * with a token required and none presented the request is refused before (401 of the check of the OAuth2 token).
 */
static void test_0a5959c3bf3b_the_deletion_of_an_mbs_user_service_goes_to_the_mbsf(void)
{
    nef_res_t *us = NULL;
    ogs_sbi_request_t *request = NULL;
    ogs_sbi_response_t *rejection = NULL;

    reset();
    us = us_create();
    us_req(OGS_SBI_HTTP_METHOD_DELETE, us->res_id, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("nmbsf-mbs-us", out.service_name);
    CHECK_STR("mbs-user-services", out.res0);
    CHECK_STR("us-1", out.res1);

    /* the request of an AF without the token that the NEF requires is not served */
    ogs_sbi_oauth2_config()->require_token = true;
    request = ogs_sbi_request_new();
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_DELETE);
    request->h.uri = ogs_msprintf("/3gpp-mbs-us/v1/mbs-user-services/%s", us->res_id);
    rejection = nef_oauth2_check(request, "http://nef.test", 1000);
    CHECK(rejection != NULL);
    CHECK_INT(401, rejection ? rejection->status : 0);
    if (rejection)
        ogs_sbi_response_free(rejection);
    ogs_sbi_request_free(request);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.5.3: “Upon reception of a successful response from the MBSF, as defined in 3GPP TS 29.580 [66], the NEF shall return a Nnef_MBSUserService_Retrieve response with an”
 * When the MBSF has returned the MBS User Service the AF is answered 200 with the representation of the service.
 */
static void test_231eb35b90af_the_retrieval_of_an_mbs_user_service_is_answered_200_with_the_representation(void)
{
    nef_res_t *us = NULL;

    reset();
    us = us_create();
    us_req(OGS_SBI_HTTP_METHOD_GET, us->res_id, NULL);
    us_ans(200, NULL, US_BODY);
    CHECK_INT(200, sent.status);
    CHECK_JSON(US_BODY, sent.body);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.5.3.2: “Contains the parameters to request the modification of an existing "Individual MBS User Data Ingest Session Status Subscription" resource.”
 * The request body of a PUT of a status subscription is MBSUserDataIngStatSubsc, mandatory with cardinality 1: a request without
 * a body or with a body that is not a JSON object is refused with 400 and nothing is asked of the MBSF.
 */
static void test_26a89bc7bdba_the_put_of_a_status_subscription_needs_the_body(void)
{
    chain_t c;

    reset();
    c = chain_create();
    sub_req(OGS_SBI_HTTP_METHOD_PUT, c.sub->res_id, NULL);
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_INT(0, out.requests);

    sub_req(OGS_SBI_HTTP_METHOD_PUT, c.sub->res_id, "[1,2]");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", sent.cause);
    CHECK_INT(0, out.requests);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.2.3.1: “All the active MBS User Data Ingest Sessions managed by the NEF are returned.”
 * A GET on /sessions answers 200 with the array of the ingest sessions the NEF manages, from its own store; with none it is the
 * empty array, and the MBSF is not asked.
 */
static void test_2cc6c6447a0c_the_get_of_the_sessions_returns_the_ingest_sessions_the_nef_manages(void)
{
    chain_t c;
    cJSON *doc = NULL;

    reset();
    ing_req(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_STR("[]", sent.body);

    c = chain_create();
    (void)c;
    rows_clear();
    ing_req(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_INT(0, out.requests);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(cJSON_IsArray(doc));
    CHECK_INT(1, cJSON_GetArraySize(doc));
    /* the AF sees the user service by the id the NEF assigned */
    CHECK_STR(c.us->res_id, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(doc, 0), "mbsUserServId")));
    cJSON_Delete(doc);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.2.2: “The NEF shall then check whether the AF is authorized to perform this operation or not”
 * The NEF checks whether the AF is authorized before it does anything: the bodies of these APIs name no AF, so with a list of
 * authorized AFs configured the request is refused with 403 and the MBSF is not asked; without a list it is served.
 */
static void test_2d1d3a5b82de_the_af_is_checked_before_the_request_is_relayed(void)
{
    reset();
    us_req(OGS_SBI_HTTP_METHOD_POST, NULL, US_BODY);
    CHECK_INT(1, out.requests);
    CHECK_INT(0, sent.status);
    rows_clear();
    nef_res_remove_all();

    CHECK(nef_af_add("af-1"));
    us_req(OGS_SBI_HTTP_METHOD_POST, NULL, US_BODY);
    CHECK_INT(403, sent.status);
    CHECK_INT(0, out.requests);
    ing_req(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(403, sent.status);
    sub_req(OGS_SBI_HTTP_METHOD_DELETE, "x", NULL);
    CHECK_INT(403, sent.status);
    CHECK_INT(0, out.requests);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.5.5: “Upon reception of a successful response from the MBSF, as defined in 3GPP TS 29.580 [66], the NEF shall return a Nnef_MBSUserService_Delete response with an HTTP "204 No Content" status code, as specified in clause 5.26.2.3.3.4.”
 * When the MBSF has deleted the MBS User Service the AF is answered 204 with no body and the NEF no longer has the service.
 */
static void test_30031ffb82fa_the_deletion_of_an_mbs_user_service_is_answered_204(void)
{
    nef_res_t *us = NULL;
    char *id = NULL;

    reset();
    us = us_create();
    id = ogs_strdup(us->res_id);
    us_req(OGS_SBI_HTTP_METHOD_DELETE, id, NULL);
    us_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    CHECK(nef_res_find(NEF_RES_MBS_USER_SERVICE, id) == NULL);
    ogs_free(id);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.5.4: “Upon reception of a successful response from the MBSF, as defined in 3GPP TS 29.580 [66], the NEF shall return a Nnef_MBSUserService_Update response with an”
 * When the MBSF has updated the MBS User Service the AF is answered with the status the MBSF gave: 200 with the representation
 * of the updated service, or 204 with no body.
 */
static void test_31c3f919ab43_0e3915e0d6a2_26bfac4faf2a_the_update_of_an_mbs_user_service_is_answered_200_or_204(void)
{
    nef_res_t *us = NULL;
    static const char changed[] = "{\"extServiceIds\":[\"urn:example:svc\"],\"servType\":\"BROADCAST\","
        "\"servClass\":\"urn:example:other\",\"servAnnModes\":[\"PASSED_BACK\"],"
        "\"servNameDescs\":[{\"language\":\"en\",\"servName\":\"News\"}]}";

    reset();
    us = us_create();
    us_req(OGS_SBI_HTTP_METHOD_PUT, us->res_id, changed);
    us_ans(200, NULL, changed);
    CHECK_INT(200, sent.status);
    CHECK_STR("urn:example:other", rows_json_string(sent.body, "servClass"));

    us_req(OGS_SBI_HTTP_METHOD_PATCH, us->res_id, "{\"servClass\":\"urn:example:class\"}");
    us_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    /* the representation the NEF keeps follows the merge patch the MBSF accepted without a body */
    CHECK_STR("urn:example:class", rows_json_string(us->body, "servClass"));
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.4.3.1: “This method allows an AF to retrieve all the active MBS User Data Ingest Session Status Subscriptions managed by the NEF.”
 * The AF retrieves all the active status subscriptions managed by the NEF: the answer is 200 with the array of them, from the
 * store of the NEF.
 */
static void test_32848753e289_the_af_retrieves_all_the_status_subscriptions_of_the_nef(void)
{
    chain_t c;
    cJSON *doc = NULL;

    reset();
    c = chain_create();
    sub_req(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(cJSON_IsArray(doc));
    CHECK_INT(1, cJSON_GetArraySize(doc));
    CHECK_STR(c.ing->res_id, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(doc, 0),
            "mbsIngSessionId")));
    cJSON_Delete(doc);
    CHECK_INT(0, out.requests);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.5.2: “On failure or if the NEF receives an error response from the MBSF, the NEF shall take proper error handling actions, as specified in clause 5.26.7, and respond to the AF with an appropriate error status code.”
 * An error response of the MBSF to an operation on an MBS User Service is answered to the AF with its status code and its
 * ProblemDetails, and a service whose creation the MBSF refused is not kept.
 */
static void test_376c8fe1af77_an_error_of_the_mbsf_on_an_mbs_user_service_is_answered_to_the_af(void)
{
    nef_res_t *us = NULL, *res = NULL;
    char *id = NULL;

    reset();
    us = us_create();
    us_req(OGS_SBI_HTTP_METHOD_GET, us->res_id, NULL);
    us_ans(404, NULL, PROBLEM);
    CHECK_INT(404, sent.status);
    CHECK_JSON(PROBLEM, sent.body);
    CHECK(nef_res_find(NEF_RES_MBS_USER_SERVICE, us->res_id) == us);

    rows_clear_out();
    us_req(OGS_SBI_HTTP_METHOD_POST, NULL, US_BODY);
    res = out.res;
    id = res ? ogs_strdup(res->res_id) : NULL;
    us_ans(500, NULL, "{\"status\":500,\"cause\":\"SYSTEM_FAILURE\"}");
    CHECK_INT(500, sent.status);
    CHECK_HAS(sent.body, "SYSTEM_FAILURE");
    CHECK(id && nef_res_find(NEF_RES_MBS_USER_SERVICE, id) == NULL);
    if (id)
        ogs_free(id);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.4.3.1: “This method shall support the request data structures specified in table 5.27.2.4.3.1-2 and the response data structures and response codes specified in table 5.27.2.4.3.1-3.”
 * The GET on the status subscriptions has no request body: a body sent with it is not read, and the response is 200 with the
 * array of MBSUserDataIngStatSubsc, the array being empty where the NEF manages none.
 */
static void test_5b94ec6ed264_the_get_on_the_status_subscriptions_takes_no_body_and_returns_the_array(void)
{
    reset();
    sub_req(OGS_SBI_HTTP_METHOD_GET, NULL, "not json at all");
    CHECK_INT(200, sent.status);
    CHECK_STR("[]", sent.body);
    CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, sent.content_type);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.5.4: “If the AF is authorized, the NEF shall then trigger the Nmbsf_MBSUserService service API of the MBSF to request the update/modification of the corresponding MBS User Service at the MBSF, as specified in 3GPP TS 29.580 [66].”
 * The update of an MBS User Service by an authorized AF is triggered at the MBSF on the service the MBSF knows by its own id, the
 * PUT with the representation and the PATCH as a merge patch.
 */
static void test_6a68a57baeb5_the_update_of_an_mbs_user_service_goes_to_the_mbsf(void)
{
    nef_res_t *us = NULL;

    reset();
    us = us_create();
    us_req(OGS_SBI_HTTP_METHOD_PUT, us->res_id, US_BODY);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PUT, out.method);
    CHECK_STR("nmbsf-mbs-us", out.service_name);
    CHECK_STR("mbs-user-services", out.res0);
    CHECK_STR("us-1", out.res1);
    CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, out.content_type);
    CHECK_JSON(US_BODY, out.body);
    us_ans(204, NULL, NULL);

    rows_clear_out();
    us_req(OGS_SBI_HTTP_METHOD_PATCH, us->res_id, "{\"servClass\":\"urn:example:other\"}");
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_STR(OGS_SBI_CONTENT_MERGE_PATCH_TYPE, out.content_type);
    CHECK_STR("us-1", out.res1);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.5.3: “If the AF is authorized, the NEF shall then trigger the Nmbsf_MBSUserService service API of the MBSF to request the retrieval of the corresponding MBS User Service at the MBSF, as specified in 3GPP TS 29.580 [66].”
 * The retrieval of an MBS User Service by an authorized AF is triggered at the MBSF on the service the MBSF knows by its own id.
 */
static void test_71fc349f1047_the_retrieval_of_an_mbs_user_service_goes_to_the_mbsf(void)
{
    nef_res_t *us = NULL;

    reset();
    us = us_create();
    us_req(OGS_SBI_HTTP_METHOD_GET, us->res_id, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_GET, out.method);
    CHECK_STR("nmbsf-mbs-us", out.service_name);
    CHECK_STR("us-1", out.res1);
    CHECK(out.body == NULL);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.5.3.2: “The concerned "Individual MBS User Data Ingest Session Status Subscription" resource is successfully updated, and no content is returned in the response body.”
 * When the MBSF has updated the status subscription and returns no content, the AF is answered 204 with no body.
 */
static void test_79f51a1ae90b_the_update_of_a_status_subscription_without_content_is_answered_204(void)
{
    chain_t c;
    char *body = NULL;

    reset();
    c = chain_create();
    body = ogs_msprintf("{\"mbsIngSessionId\":\"%s\",\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}],"
            "\"notifUri\":\"" AF_URI "\"}", c.ing->res_id);
    sub_req(OGS_SBI_HTTP_METHOD_PUT, c.sub->res_id, body);
    sub_ans(204, NULL, NULL);
    CHECK_INT(1, sent.answers);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    ogs_free(body);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.5.3.2: “The PATCH method allows an AF to update an existing "Individual MBS User Data Ingest Session Status Subscription" resource managed by the NEF.”
 * The sentence names the PATCH method for the update of an individual status subscription, in the clause of the PUT: the NEF
 * serves both, the PUT with the representation and the PATCH with a merge patch.
 */
static void test_7a28f959c610_the_update_of_a_status_subscription_is_served_by_put_and_patch(void)
{
    chain_t c;
    char *body = NULL;

    reset();
    c = chain_create();
    body = ogs_msprintf("{\"mbsIngSessionId\":\"%s\",\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}],"
            "\"notifUri\":\"" AF_URI "\"}", c.ing->res_id);
    sub_req(OGS_SBI_HTTP_METHOD_PUT, c.sub->res_id, body);
    CHECK_INT(0, sent.answers);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PUT, out.method);
    sub_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    sub_req(OGS_SBI_HTTP_METHOD_PATCH, c.sub->res_id, "{\"notifUri\":\"" AF_URI "\"}");
    CHECK_INT(0, sent.answers);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    sub_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    ogs_free(body);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.2.3.1: “This method shall support the URI query parameters specified in table 5.27.2.2.3.1-1.”
 * The table of the URI query parameters of the GET on /sessions is n/a: the method has none, so a GET without any is served,
 * with the array of the sessions.
 */
static void test_8645ca59def1_the_get_on_the_sessions_needs_no_query_parameter(void)
{
    reset();
    ing_req(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_STR("[]", sent.body);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.5.2: “If the AF is authorized, the NEF shall then trigger the Nmbsf_MBSUserService service API of the MBSF to request the creation of the corresponding MBS User Service at the MBSF, as specified in 3GPP TS 29.580 [66].”
 * The creation of an MBS User Service by an authorized AF is triggered at the MBSF, once the NEF has found the attributes the
 * MBSUserService data type requires in the body; with one missing it is refused with 400 and the MBSF is not asked.
 */
static void test_9574a0ed3dcb_the_creation_of_an_mbs_user_service_goes_to_the_mbsf(void)
{
    static const char *const required[] = { "extServiceIds", "servType", "servClass", "servAnnModes", "servNameDescs" };
    size_t i;

    reset();
    rows_clear_out();
    us_req(OGS_SBI_HTTP_METHOD_POST, NULL, US_BODY);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, out.method);
    CHECK_STR("nmbsf-mbs-us", out.service_name);
    CHECK_STR("mbs-user-services", out.res0);
    CHECK(out.res1 == NULL);
    CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, out.content_type);
    CHECK_JSON(US_BODY, out.body);

    for (i = 0; i < sizeof(required) / sizeof(required[0]); i++) {
        cJSON *doc = cJSON_Parse(US_BODY);
        char *text = NULL;

        cJSON_DeleteItemFromObjectCaseSensitive(doc, required[i]);
        text = cJSON_PrintUnformatted(doc);
        rows_clear();
        us_req(OGS_SBI_HTTP_METHOD_POST, NULL, text);
        CHECK_INT(400, sent.status);
        CHECK_STR(required[i], sent.detail);
        CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
        CHECK_INT(0, out.requests);
        cJSON_free(text);
        cJSON_Delete(doc);
    }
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
    test_5c648f62badb_1c3bb9172efb_1e93190253b2_the_update_of_an_ingest_session_is_answered_200_or_204();
    test_7bc2c0ca7cf1_the_deletion_of_an_ingest_session_goes_to_the_mbsf();
    test_82d5e7f51112_the_modification_of_a_status_subscription_is_answered_200_or_204();
    test_98300a801657_the_retrieval_of_an_ingest_session_goes_to_the_mbsf();
    test_9bf7b6fa7782_an_error_of_the_mbsf_on_an_ingest_session_is_answered_to_the_af();
    test_a4b16ce9b4fb_the_update_of_a_status_subscription_goes_to_the_mbsf();
    test_a4c34018ed23_bc1493e50227_fd28d3a41f9c_a_status_notification_of_the_mbsf_reaches_the_subscribed_af();
    test_ddf3cd375867_the_status_unsubscribe_is_answered_204();
    test_df9d755f2c26_an_error_of_the_mbsf_on_a_status_subscription_is_answered_to_the_af();
    test_f15caa2e9f1e_the_retrieval_of_an_ingest_session_is_answered_200_with_the_representation();

    test_1a3024813e08_the_patch_of_a_status_subscription_is_relayed_as_a_merge_patch();
    test_20d1f3cdb36e_the_api_has_the_collections_with_their_individual_resources();
    test_30c367bc0177_a_post_on_the_status_subscriptions_creates_a_subscription();
    test_7e6b57fe737a_the_delete_of_a_status_subscription_is_relayed_and_an_unknown_one_is_404();
    test_8b2f648a953f_the_get_of_a_status_subscription_is_relayed_and_an_unknown_one_is_404();
    test_a7aa688a7dc3_the_get_of_the_status_subscriptions_returns_those_the_nef_manages();
    test_ba6248b04182_9185b40acd4d_be733c9867ad_the_mbs_user_service_api_has_the_collection_and_the_individual_resource();
    test_d4f0e7b4355f_the_put_of_a_status_subscription_is_checked_and_relayed();

    test_0a5959c3bf3b_the_deletion_of_an_mbs_user_service_goes_to_the_mbsf();
    test_231eb35b90af_the_retrieval_of_an_mbs_user_service_is_answered_200_with_the_representation();
    test_26a89bc7bdba_the_put_of_a_status_subscription_needs_the_body();
    test_2cc6c6447a0c_the_get_of_the_sessions_returns_the_ingest_sessions_the_nef_manages();
    test_2d1d3a5b82de_the_af_is_checked_before_the_request_is_relayed();
    test_30031ffb82fa_the_deletion_of_an_mbs_user_service_is_answered_204();
    test_31c3f919ab43_0e3915e0d6a2_26bfac4faf2a_the_update_of_an_mbs_user_service_is_answered_200_or_204();
    test_32848753e289_the_af_retrieves_all_the_status_subscriptions_of_the_nef();
    test_376c8fe1af77_an_error_of_the_mbsf_on_an_mbs_user_service_is_answered_to_the_af();
    test_5b94ec6ed264_the_get_on_the_status_subscriptions_takes_no_body_and_returns_the_array();
    test_6a68a57baeb5_the_update_of_an_mbs_user_service_goes_to_the_mbsf();
    test_71fc349f1047_the_retrieval_of_an_mbs_user_service_goes_to_the_mbsf();
    test_79f51a1ae90b_the_update_of_a_status_subscription_without_content_is_answered_204();
    test_7a28f959c610_the_update_of_a_status_subscription_is_served_by_put_and_patch();
    test_8645ca59def1_the_get_on_the_sessions_needs_no_query_parameter();
    test_9574a0ed3dcb_the_creation_of_an_mbs_user_service_goes_to_the_mbsf();

    rows_teardown();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
