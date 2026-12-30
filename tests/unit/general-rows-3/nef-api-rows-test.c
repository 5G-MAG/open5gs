/*
 * Unit tests of the rows of the northbound APIs of the NEF that no other test names (TS 29.522 V19.7.0 clauses 5.20 for the
 * MBSSession API, 5.26 for the MBSUserService API and 5.27 for the MBSUserDataIngestSession API): the resources, the methods, the
 * URI variables, the query parameters, the request bodies, the answers and the notifications of their tables. The request of the AF
 * goes to the entry point of the API (nef_session_handle_request(), nef_pp_handle_request() or nef_api_handle_request()) as the
 * SBI server hands it over, the answer of the producer to the handler of the responses; what the NEF asks of the producer and what it
 * answers the AF is what the test reads.
 * Self-contained (its own main, the harness of tests/unit/nef-rows-harness.c): `meson test nef-api-rows`.
 *
 * Rows of board 84 (cards 857, 864 and 867): the id of each is in the name of its test.
 */

#include "nef-rows-harness.h"
#include "nnef-session.h"
#include "nnef-pp.h"
#include "nnef-relay-api.h"

#define SESS NEF_API_NAME_MBS_SESSION
#define SESSIONS NEF_RESOURCE_NAME_MBS_SESSIONS
#define SUBSCS NEF_RESOURCE_NAME_MBS_SESSION_SUBSCS

#define AF_URI "http://127.77.0.98:9/n"
#define MBSMF_LOC "http://mbsmf.test/nmbsmf-mbssession/v1/mbs-sessions/s-1"
#define MBSMF_SUB_LOC "http://mbsmf.test/nmbsmf-mbssession/v1/mbs-sessions/subscriptions/sub-1"
#define NEF_SESSIONS_URI "http://nef.test/3gpp-mbs-session/v1/mbs-sessions/"
#define US_LOC "http://mbsf.test/nmbsf-mbs-us/v1/mbs-user-services/us-1"
#define ING_LOC "http://mbsf.test/nmbsf-mbs-ud-ingest/v1/sessions/ing-1"
#define SUB_LOC "http://mbsf.test/nmbsf-mbs-ud-ingest/v1/status-subscriptions/sub-1"

#define TMGI "{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}"
#define SESSION_ID "\"mbsSessionId\":{\"tmgi\":" TMGI "}"
#define SUBSC_EVENTS "\"eventList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}]"
#define AF_CREATE(extra) "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID extra "}}"
#define MBSMF_ANSWER(extra) "{\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID extra "}}"
#define AF_SUBSC(extra) "{\"afId\":\"af-1\",\"subscription\":{" SESSION_ID "," SUBSC_EVENTS ",\"notifyUri\":\"" AF_URI "\"" extra "}}"
#define AREA_PATCH "[{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":{\"taiList\":" \
    "[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}}]"

#define US_BODY "{\"extServiceIds\":[\"urn:example:svc\"],\"servType\":\"BROADCAST\",\"servClass\":\"urn:example:class\"," \
    "\"servAnnModes\":[\"PASSED_BACK\"],\"servNameDescs\":[{\"language\":\"en\",\"servName\":\"News\"}]}"
#define US_BODY_2 "{\"extServiceIds\":[\"urn:example:svc\"],\"servType\":\"BROADCAST\",\"servClass\":\"urn:example:other\"," \
    "\"servAnnModes\":[\"PASSED_BACK\"],\"servNameDescs\":[{\"language\":\"en\",\"servName\":\"News\"}]}"
#define DIST_INFOS "\"mbsDisSessInfos\":{\"d1\":{\"distrMethod\":\"OBJECT\",\"maxContBitRate\":\"1 Mbps\"}}"
#define PROBLEM "{\"status\":404,\"cause\":\"CONTEXT_NOT_FOUND\",\"detail\":\"no such resource at the MBSF\"}"

/* The string at the path of the members p1 to p4 (the unused ones are NULL) of \p doc, NULL when there is none */
static const char *at(cJSON *doc, const char *p1, const char *p2, const char *p3, const char *p4)
{
    const char *path[4] = { p1, p2, p3, p4 };
    int i;

    for (i = 0; i < 4 && path[i] && doc; i++)
        doc = cJSON_GetObjectItemCaseSensitive(doc, path[i]);

    return cJSON_GetStringValue(doc);
}

/* ---------------------------------------------------------------- the entry points by API */

static void s_req(const char *method, const char *seg1, const char *seg2, const char *body)
{
    rows_af_request(nef_session_handle_request, SESS, method, SESSIONS, seg1, seg2, body);
}

static void s_ans(int status, const char *location, const char *body)
{
    rows_producer_answers_last(nef_session_handle_response, status, location, body);
}

static void pp_req(const char *method, const char *id, const char *body)
{
    rows_af_request(nef_session_handle_request, SESS, method, NEF_RESOURCE_NAME_MBS_PP, id, NULL, body);
}

static void pp_ans(int status, const char *body)
{
    rows_producer_answers_last(nef_pp_handle_response, status, NULL, body);
}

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
    nef_self()->mbs_policy_authorization = false;
    nef_self()->mbs_pcf_binding_lookup = false;
    ogs_sbi_oauth2_config()->require_token = false;
}

/* ---------------------------------------------------------------- the resources the AF has created */

/* A session created without the PCF; the answer of the MB-SMF is \p answer */
static nef_res_t *session_create(void)
{
    nef_res_t *res = NULL;

    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(""));
    res = out.res;
    s_ans(201, MBSMF_LOC, MBSMF_ANSWER(""));
    rows_clear_out();

    return res;
}

/* A subscription created alone (sub-1 at the MB-SMF) */
static nef_res_t *subsc_create(void)
{
    nef_res_t *res = NULL;

    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, SUBSCS, NULL, AF_SUBSC(""));
    res = out.res;
    s_ans(201, MBSMF_SUB_LOC, "{\"subscription\":{" SESSION_ID "," SUBSC_EVENTS ",\"expiryTime\":\"2030-02-01T00:00:00Z\"}}");
    rows_clear_out();

    return res;
}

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
            "\"notifUri\":\"http://nef.test/nnef-callback/v1/mbs-ud-ingest-status-notify/x\"}");

    rows_clear_out();
    sub_req(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    res = out.res;
    sub_ans(201, SUB_LOC, answer);
    rows_clear_out();
    ogs_free(body);
    ogs_free(answer);

    return res;
}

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

/* The request that the NEF made of the producer is the \p method one, without a query parameter, and the AF has not been answered */
static void served_without_query(const char *method)
{
    CHECK_INT(1, out.requests);
    CHECK_STR(method, out.method);
    CHECK(out.query == NULL);
    CHECK_INT(0, sent.answers);
}

/* The URI of an answer has the form of the table: \p prefix, then the identifier of the resource the NEF created */
static void location_has_form(const char *prefix, const char *id)
{
    char *expected = ogs_msprintf("%s%s", prefix, id ? id : "(none)");

    CHECK_STR(expected, sent.location);
    ogs_free(expected);
}

/* ---------------------------------------------------------------- the MBSSession API: the resources and the methods */

/*
 * TS 29.522 V19.7.0 clause 5.20.2.1: “Table 5.20.2.1-1 provides an overview of the resources and applicable HTTP methods.”
 * Figure 5.20.2.1-1: Resource URI structure of the MBSSession API: below {apiRoot}/3gpp-mbs-session/v1 the resources are
 * /mbs-sessions, /mbs-sessions/{mbsSessionRef}, /mbs-sessions/subscriptions, /mbs-sessions/subscriptions/{subscriptionId}, /mbs-pp
 * and /mbs-pp/{mbsPpId}. Each is served with the methods of its row and goes where it belongs (the MB-SMF for the sessions and
 * the subscriptions, the UDM for the provisionings), and a path of another structure is 404 with the application error
 * RESOURCE_URI_STRUCTURE_NOT_FOUND and nothing is asked of a producer.
 */
static void test_fb6df3714473_the_resources_of_the_session_api_are_those_of_the_uri_structure(void)
{
    nef_res_t *session = NULL, *subsc = NULL;
    cJSON *doc = NULL;

    reset();
    session = session_create();
    subsc = subsc_create();
    CHECK(session != NULL && subsc != NULL);

    /* the collection of the sessions takes the creation, the individual session the modification and the deletion */
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(""));
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR("mbs-sessions", out.res0);
    CHECK(out.res1 == NULL);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, session->res_id, NULL, AREA_PATCH);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_STR("s-1", out.res1);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_DELETE, session->res_id, NULL, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("s-1", out.res1);

    /* the collection of the subscriptions is read by the NEF, takes the creation, and each subscription is read and deleted */
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_GET, SUBSCS, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_INT(0, out.requests);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(cJSON_IsArray(doc) && cJSON_GetArraySize(doc) == 1);
    cJSON_Delete(doc);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, SUBSCS, NULL, AF_SUBSC(""));
    CHECK_INT(1, out.requests);
    CHECK_STR("subscriptions", out.res1);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_GET, SUBSCS, subsc->res_id, NULL);
    CHECK_INT(200, sent.status);
    CHECK_STR(subsc->res_id, rows_json_string(sent.body, "subscriptionId"));
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_DELETE, SUBSCS, subsc->res_id, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("sub-1", out.res2);

    /* the provisionings go to the UDM; the collection is read by the NEF */
    rows_clear();
    pp_req(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_INT(0, out.requests);
    CHECK(sent.body != NULL && sent.body[0] == '[');

    /* a path that the figure does not have */
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_GET, session->res_id, "x", NULL);
    CHECK_INT(404, sent.status);
    CHECK_STR("RESOURCE_URI_STRUCTURE_NOT_FOUND", sent.cause);
    CHECK_INT(0, out.requests);
    rows_clear();
    rows_af_request(nef_session_handle_request, SESS, OGS_SBI_HTTP_METHOD_GET, "sessions", NULL, NULL, NULL);
    CHECK_INT(404, sent.status);
    CHECK_STR("RESOURCE_URI_STRUCTURE_NOT_FOUND", sent.cause);
    CHECK_INT(0, out.requests);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.20.2.1-1: “MBS Session Subscriptions | /mbs-sessions/subscriptions | GET | Retrieve all the MBS Session Subscriptions”
 * TS 29.522 V19.7.0 Table 5.20.2.4.3.1-3: “array(MbsSessionSubsc) | M | 0..N | 200 OK | Successful case. All the MBS Session Subscription resources managed by the NEF are returned.”
 * The AF retrieves all the MBS Session Subscriptions: a GET on the collection of the subscriptions is answered 200 by the NEF
 * from its own store with the array of the subscriptions it manages (an empty array when there is none), each of them the
 * MbsSessionSubsc with the afId and the subscriptionId that the NEF assigned, and no request goes to the MB-SMF.
 */
static void test_ab600182bad1_the_get_on_the_subscriptions_returns_all_the_subscriptions_the_nef_manages(void)
{
    nef_res_t *first = NULL, *second = NULL;
    cJSON *doc = NULL, *item = NULL;
    int found = 0;

    reset();
    s_req(OGS_SBI_HTTP_METHOD_GET, SUBSCS, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_STR("[]", sent.body);

    first = subsc_create();
    second = subsc_create();
    CHECK(first != NULL && second != NULL && first != second);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_GET, SUBSCS, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_INT(0, out.requests);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(cJSON_IsArray(doc));
    CHECK_INT(2, cJSON_GetArraySize(doc));
    cJSON_ArrayForEach(item, doc) {
        const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "subscriptionId"));

        CHECK_STR("af-1", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "afId")));
        CHECK(cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(item, "subscription")));
        if (id && first && second && (!strcmp(id, first->res_id) || !strcmp(id, second->res_id)))
            found++;
    }
    CHECK_INT(2, found);
    cJSON_Delete(doc);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.20.2.1-1: “Individual MBS Session Subscription | /mbs-sessions/subscriptions/{subscriptionId} | GET | Retrieve an existing Individual MBS Session Subscription resource.”
 * TS 29.522 V19.7.0 Table 5.20.2.5.2-1: “subscriptionId | string | Identifier of the Individual MBS Session Subscription resource.”
 * The subscription is addressed by the identifier that the NEF assigned (the one of the Location of its creation), which the GET
 * on {subscriptionId} answers 200 with its representation; another identifier is 404, and the individual subscription takes
 * the GET and the DELETE only.
 */
static void test_f8134fcc674a_the_individual_subscription_is_addressed_by_the_identifier_the_nef_assigned(void)
{
    nef_res_t *subsc = NULL;
    char *id = NULL;
    int method;
    static const char *const refused[] = { OGS_SBI_HTTP_METHOD_POST, OGS_SBI_HTTP_METHOD_PUT, OGS_SBI_HTTP_METHOD_PATCH, NULL };

    reset();
    subsc = subsc_create();
    CHECK(subsc != NULL);
    id = ogs_strdup(subsc->res_id);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_GET, SUBSCS, id, NULL);
    CHECK_INT(200, sent.status);
    CHECK_STR(id, rows_json_string(sent.body, "subscriptionId"));
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_GET, SUBSCS, "no-such-subscription", NULL);
    CHECK_INT(404, sent.status);
    for (method = 0; refused[method]; method++) {
        rows_clear();
        s_req(refused[method], SUBSCS, id, "{}");
        CHECK_INT(405, sent.status);
        CHECK_INT(0, out.requests);
    }
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_DELETE, SUBSCS, id, NULL);
    CHECK_INT(1, out.requests);
    ogs_free(id);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.20.2.3.2-1: “mbsSessionRef | string | Contains the identifier of the Individual MBS Session resource assigned by the NEF.”
 * The Individual MBS Session is addressed by the mbsSessionRef that the NEF assigned: the identifier of the Location of the
 * creation is the one that a PATCH or a DELETE on {mbsSessionRef} is served for, and another one is 404 with the cause
 * MBS_SESSION_CONTEXT_NOT_FOUND; the resource takes the PATCH and the DELETE only.
 */
static void test_42349c24fc6e_the_individual_session_is_addressed_by_the_session_reference_the_nef_assigned(void)
{
    nef_res_t *res = NULL;
    char *id = NULL;

    reset();
    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(""));
    res = out.res;
    s_ans(201, MBSMF_LOC, MBSMF_ANSWER(""));
    CHECK(res != NULL);
    id = ogs_strdup(res->res_id);
    location_has_form(NEF_SESSIONS_URI, id);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, id, NULL, AREA_PATCH);
    CHECK_INT(1, out.requests);
    CHECK_STR("s-1", out.res1);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, "no-such-session", NULL, AREA_PATCH);
    CHECK_INT(404, sent.status);
    CHECK_STR("MBS_SESSION_CONTEXT_NOT_FOUND", sent.cause);
    CHECK_INT(0, out.requests);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_GET, id, NULL, NULL);
    CHECK_INT(405, sent.status);
    CHECK_INT(0, out.requests);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    ogs_free(id);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.20.2.2.2-1: “apiRoot | string | See clause 5.20.1.”
 * The collection of the sessions is served below the apiRoot of the server that took the request: the URI of the resource that a
 * creation made is that apiRoot, the apiName 3gpp-mbs-session, the version v1, mbs-sessions and the identifier of the resource.
 */
static void test_e6167a0f40a6_the_collection_of_the_sessions_is_served_below_the_api_root(void)
{
    nef_res_t *res = NULL;

    reset();
    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(""));
    res = out.res;
    s_ans(201, MBSMF_LOC, MBSMF_ANSWER(""));
    CHECK_INT(201, sent.status);
    CHECK(res != NULL);
    location_has_form(NEF_SESSIONS_URI, res ? res->res_id : NULL);
    CHECK_HAS(sent.location, "/3gpp-mbs-session/v1/mbs-sessions/");
    CHECK_LACKS(sent.location, "mbsmf.test");
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.20.2.4.2-1: “apiRoot | string | See clause 5.20.1.”
 * The collection of the subscriptions is served below the apiRoot of the server that took the request: the URI of the
 * subscription that a creation made is that apiRoot, 3gpp-mbs-session, v1, mbs-sessions/subscriptions and the identifier of the
 * resource the NEF created.
 */
static void test_0625864290e7_the_collection_of_the_subscriptions_is_served_below_the_api_root(void)
{
    nef_res_t *res = NULL;

    reset();
    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, SUBSCS, NULL, AF_SUBSC(""));
    res = out.res;
    s_ans(201, MBSMF_SUB_LOC, "{\"subscription\":{" SESSION_ID "," SUBSC_EVENTS "}}");
    CHECK_INT(201, sent.status);
    CHECK(res != NULL);
    location_has_form(NEF_SESSIONS_URI "subscriptions/", res ? res->res_id : NULL);
    CHECK_LACKS(sent.location, "mbsmf.test");
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.20.2.1-1: “Individual MBS Session | /mbs-sessions/{mbsSessionRef} | DELETE | Delete an existing Individual MBS Session resource.”
 * The deletion of the Individual MBS Session needs no custom operation and no request body of its own: the resource below an
 * individual session that a custom operation would be (a POST on {mbsSessionRef}/update, terminate or any name) is of no
 * structure the NEF serves, and the individual session itself is a document that takes the PATCH and the DELETE only.
 * TS 29.522 V19.7.0 clause 5.20.2.3.4: “There are no resource custom operations defined for this resource in this release of the specification.”
 */
static void test_a61f0254dace_the_individual_session_has_no_custom_operation(void)
{
    nef_res_t *res = NULL;
    static const char *const names[] = { "update", "terminate", "release", "modify", NULL };
    int i;

    reset();
    res = session_create();
    CHECK(res != NULL);
    for (i = 0; names[i]; i++) {
        rows_clear();
        s_req(OGS_SBI_HTTP_METHOD_POST, res->res_id, names[i], "{}");
        CHECK_INT(404, sent.status);
        CHECK_STR("RESOURCE_URI_STRUCTURE_NOT_FOUND", sent.cause);
        CHECK_INT(0, out.requests);
    }
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, res->res_id, NULL, "{}");
    CHECK_INT(405, sent.status);
    CHECK_INT(0, out.requests);
    reset();
}

/* ---------------------------------------------------------------- the MBSSession API: the query parameters */

/*
 * TS 29.522 V19.7.0 clause 5.20.2.2.3.1: “This method shall support the URI query parameters specified in table 5.20.2.2.3.1-1.”
 * TS 29.522 V19.7.0 Table 5.20.2.2.3.1-1: “N/A | | | | |”
 * The POST on the sessions has no query parameter to support: the request without any is the complete one, and the NEF asks the
 * MB-SMF for the creation without a query parameter either.
 */
static void test_cbf2b40c34c5_the_post_on_the_sessions_needs_no_query_parameter(void)
{
    reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(""));
    served_without_query(OGS_SBI_HTTP_METHOD_POST);
    CHECK_STR("mbs-sessions", out.res0);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.20.2.3.3.1: “This method shall support the URI query parameters specified in table 5.20.2.3.3.1-1.”
 * TS 29.522 V19.7.0 Table 5.20.2.3.3.1-1: “n/a | | | | |”
 * The PATCH on the Individual MBS Session has no query parameter to support: the request without any is the complete one, and the
 * NEF asks the MB-SMF for the modification without a query parameter either.
 */
static void test_efc1ff9525f2_the_patch_on_the_individual_session_needs_no_query_parameter(void)
{
    nef_res_t *res = NULL;

    reset();
    res = session_create();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, AREA_PATCH);
    served_without_query(OGS_SBI_HTTP_METHOD_PATCH);
    CHECK_STR("s-1", out.res1);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.20.2.3.3.3: “This method shall support the URI query parameters specified in table 5.20.2.3.3.3-1.”
 * TS 29.522 V19.7.0 Table 5.20.2.3.3.3-1: “n/a | | | | |”
 * The DELETE on the Individual MBS Session has no query parameter to support: the request without any is the complete one, and the
 * NEF asks the MB-SMF for the release without a query parameter either.
 */
static void test_14a1808c9e4e_the_delete_on_the_individual_session_needs_no_query_parameter(void)
{
    nef_res_t *res = NULL;

    reset();
    res = session_create();
    s_req(OGS_SBI_HTTP_METHOD_DELETE, res->res_id, NULL, NULL);
    served_without_query(OGS_SBI_HTTP_METHOD_DELETE);
    CHECK_STR("s-1", out.res1);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.20.2.4.3.2: “This method shall support the URI query parameters specified in table 5.20.2.4.3.2-1.”
 * TS 29.522 V19.7.0 Table 5.20.2.4.3.2-1: “n/a | | | | |”
 * The POST on the subscriptions has no query parameter to support: the request without any is the complete one, and the NEF asks
 * the MB-SMF for the subscription without a query parameter either.
 */
static void test_ef51fc454f4f_the_post_on_the_subscriptions_needs_no_query_parameter(void)
{
    reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, SUBSCS, NULL, AF_SUBSC(""));
    served_without_query(OGS_SBI_HTTP_METHOD_POST);
    CHECK_STR("subscriptions", out.res1);
    reset();
}

/* ---------------------------------------------------------------- the MBSSession API: the request bodies */

/*
 * TS 29.522 V19.7.0 Table 5.20.2.3.3.1-2: “array(PatchItem) | M | 1..N | Represents the list of modifications to be applied to the concerned existing Individual MBS Session resource, as specified in clause 4.6.1.1.3 of 3GPP TS 29.501 [32].”
 * The body of the PATCH is an array of PatchItem, one to any number: the array is relayed to the MB-SMF as the JSON Patch it is;
 * a body that is no array, an array without item, an item without its op or its path and a request without body are refused 400
 * and nothing goes to the MB-SMF.
 */
static void test_5366bd8fc408_the_body_of_the_patch_is_an_array_of_one_or_more_patch_items(void)
{
    nef_res_t *res = NULL;
    static const char two_items[] = "[{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":{\"taiList\":"
        "[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}},{\"op\":\"replace\",\"path\":\"/mbsServiceArea\","
        "\"value\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000002\"}]}}]";
    cJSON *doc = NULL;

    reset();
    res = session_create();
    CHECK(res != NULL);

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, AREA_PATCH);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_CONTENT_PATCH_TYPE, out.content_type);
    doc = out.body ? cJSON_Parse(out.body) : NULL;
    CHECK(cJSON_IsArray(doc) && cJSON_GetArraySize(doc) == 1);
    CHECK_STR("replace", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(doc, 0), "op")));
    CHECK_STR("/mbsServiceArea", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(doc, 0), "path")));
    cJSON_Delete(doc);

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, two_items);
    CHECK_INT(1, out.requests);
    doc = out.body ? cJSON_Parse(out.body) : NULL;
    CHECK(cJSON_IsArray(doc) && cJSON_GetArraySize(doc) == 2);
    cJSON_Delete(doc);

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, "{\"op\":\"replace\",\"path\":\"/mbsServiceArea\"}");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", sent.cause);
    CHECK_INT(0, out.requests);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, "[]");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", sent.cause);
    CHECK_INT(0, out.requests);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, "[{\"op\":\"replace\"}]");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_INT(0, out.requests);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, "[{\"path\":\"/mbsServiceArea\"}]");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_INT(0, out.requests);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, NULL);
    CHECK_INT(400, sent.status);
    CHECK_INT(0, out.requests);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.20.2.2.3.1-2: “MbsSessionCreateReq | M | 1 | Representation of the MBS session to be created at the NEF.”
 * The body of the POST on the sessions is the MbsSessionCreateReq, which is mandatory: its MbsSession is relayed to the MB-SMF
 * with the service type of the AF; a body that is no JSON object, an empty object and an object without the afId or the
 * mbsSession are refused 400 and nothing goes to the MB-SMF.
 */
static void test_7af80e3d10aa_the_body_of_the_post_on_the_sessions_is_the_session_creation_request(void)
{
    reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(""));
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, out.method);
    {
        cJSON *relayed = cJSON_Parse(out.body);
        cJSON *session = cJSON_GetObjectItemCaseSensitive(relayed, "mbsSession");

        CHECK(session != NULL);
        CHECK_STR("BROADCAST", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(session, "serviceType")));
        CHECK(cJSON_GetObjectItemCaseSensitive(relayed, "afId") == NULL);
        cJSON_Delete(relayed);
    }

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "[]");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", sent.cause);
    CHECK_INT(0, out.requests);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{}");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_STR("afId", sent.detail);
    CHECK_INT(0, out.requests);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{\"afId\":\"af-1\"}");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_STR("mbsSession", sent.detail);
    CHECK_INT(0, out.requests);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, NULL);
    CHECK_INT(400, sent.status);
    CHECK_INT(0, out.requests);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.20.2.4.3.2-2: “MbsSessionSubsc | M | 1 | Representation of the MBS session to be created at the NEF.”
 * The body of the POST on the subscriptions is the MbsSessionSubsc, which is mandatory: the subscription of the AF is relayed to
 * the MB-SMF with the callback of the NEF in place of the notification URI of the AF; a body that is no JSON object, one without
 * the afId or the subscription are refused 400 and nothing goes to the MB-SMF.
 */
static void test_966b9691b4ca_the_body_of_the_post_on_the_subscriptions_is_the_session_subscription(void)
{
    reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, SUBSCS, NULL, AF_SUBSC(""));
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR("subscriptions", out.res1);
    CHECK_HAS(out.body, "\"subscription\"");
    CHECK_HAS(out.body, "/nnef-callback/v1/mbs-session-status-notify/");
    CHECK_LACKS(out.body, AF_URI);

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, SUBSCS, NULL, "[]");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", sent.cause);
    CHECK_INT(0, out.requests);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, SUBSCS, NULL, "{\"subscription\":{}}");
    CHECK_INT(400, sent.status);
    CHECK_STR("afId", sent.detail);
    CHECK_INT(0, out.requests);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, SUBSCS, NULL, "{\"afId\":\"af-1\"}");
    CHECK_INT(400, sent.status);
    CHECK_STR("subscription", sent.detail);
    CHECK_INT(0, out.requests);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, SUBSCS, NULL, NULL);
    CHECK_INT(400, sent.status);
    CHECK_INT(0, out.requests);
    reset();
}

/* ---------------------------------------------------------------- the MBSSession API: the parameters provisionings */

/* A provisioning of the AF "af-1" for the session 1 of a group, provisioned at the UDM; the resource of the NEF is returned */
#define PLMN "{\"mcc\":\"999\",\"mnc\":\"70\"}"
#define PP_TMGI "{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":" PLMN "}}"
#define PP_AUTH "{\"extGroupId\":\"extgroupid-g1@example.com\",\"mbsSessionIdList\":{\"5mbsSessionIds\":[" PP_TMGI "]}}"
#define PP_DATA "{\"afId\":\"af-1\",\"mbsSessAuthData\":" PP_AUTH "}"

static nef_res_t *pp_create(void)
{
    nef_res_t *res = NULL;

    rows_clear_out();
    pp_req(OGS_SBI_HTTP_METHOD_POST, NULL, PP_DATA);
    res = out.res;
    pp_ans(204, NULL);
    rows_clear_out();

    return res;
}

/*
 * TS 29.522 V19.7.0 Table 5.20.2.1-1: “MBS Parameters Provisionings | /mbs-pp | GET | Retrieve all the MBS Parameters Provisioning resources.”
 * The GET on /mbs-pp retrieves all the MBS Parameters Provisioning resources: the NEF answers 200 from its own store with the
 * array of the MbsPpData it manages, which is empty without any, and nothing is asked of the UDM.
 */
static void test_2626ae94e1de_the_get_on_the_provisionings_retrieves_all_the_provisionings_the_nef_manages(void)
{
    cJSON *doc = NULL;

    reset();
    pp_req(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_STR("[]", sent.body);
    CHECK_INT(0, out.requests);

    CHECK(pp_create() != NULL);
    CHECK(pp_create() != NULL);
    rows_clear();
    pp_req(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_INT(0, out.requests);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(cJSON_IsArray(doc));
    CHECK_INT(2, cJSON_GetArraySize(doc));
    CHECK_STR("af-1", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(doc, 0), "afId")));
    CHECK(cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(doc, 1), "mbsSessAuthData")));
    cJSON_Delete(doc);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.20.2.1-1: “Individual MBS Parameters Provisioning | /mbs-pp/{mbsPpId} | GET | Retrieve an existing individual MBS Parameters Provisioning resource.”
 * The GET on /mbs-pp/{mbsPpId} retrieves the existing provisioning: the NEF answers 200 from its own store with the MbsPpData the
 * AF provisioned, and an identifier that names none is 404.
 */
static void test_ff19d9292bfb_the_get_on_an_individual_provisioning_retrieves_the_provisioning(void)
{
    nef_res_t *res = NULL;

    reset();
    res = pp_create();
    CHECK(res != NULL);
    rows_clear();
    pp_req(OGS_SBI_HTTP_METHOD_GET, res->res_id, NULL);
    CHECK_INT(200, sent.status);
    CHECK_JSON(PP_DATA, sent.body);
    CHECK_INT(0, out.requests);
    rows_clear();
    pp_req(OGS_SBI_HTTP_METHOD_GET, "no-such-provisioning", NULL);
    CHECK_INT(404, sent.status);
    reset();
}

/* ---------------------------------------------------------------- the MBSUserService API */

/*
 * TS 29.522 V19.7.0 clause 5.26.2.3.3.3: “This method shall support the URI query parameters specified in table 5.26.2.3.3.3-1.”
 * TS 29.522 V19.7.0 Table 5.26.2.3.3.3-1: “n/a | | | | |”
 * The PATCH on the Individual MBS User Service has no query parameter to support: the request without any is the complete one,
 * and the NEF asks the MBSF for the modification without a query parameter either.
 */
static void test_04ba3aa5bc7d_the_patch_on_the_user_service_needs_no_query_parameter(void)
{
    nef_res_t *us = NULL;

    reset();
    us = us_create();
    us_req(OGS_SBI_HTTP_METHOD_PATCH, us->res_id, "{\"servClass\":\"urn:example:other\"}");
    served_without_query(OGS_SBI_HTTP_METHOD_PATCH);
    CHECK_STR("us-1", out.res1);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.26.2.3.3.2: “This method shall support the URI query parameters specified in table 5.26.2.3.3.2-1.”
 * TS 29.522 V19.7.0 Table 5.26.2.3.3.2-1: “n/a | | | | |”
 * The PUT on the Individual MBS User Service has no query parameter to support: the request without any is the complete one,
 * and the NEF asks the MBSF for the update without a query parameter either.
 */
static void test_78753ff01128_the_put_on_the_user_service_needs_no_query_parameter(void)
{
    nef_res_t *us = NULL;

    reset();
    us = us_create();
    us_req(OGS_SBI_HTTP_METHOD_PUT, us->res_id, US_BODY_2);
    served_without_query(OGS_SBI_HTTP_METHOD_PUT);
    CHECK_STR("us-1", out.res1);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.26.2.3.3.2-2: “MBSUserService | M | 1 | Contains the updated representation of the Individual MBS User Service resource that is to be updated.”
 * The body of the PUT on the Individual MBS User Service is the MBSUserService, which is mandatory: the representation is relayed
 * to the MBSF as it is, as application/json; a request without body, a body that is no JSON object and an object without a
 * mandatory attribute are refused 400 and nothing goes to the MBSF.
 */
static void test_6a2710061748_the_body_of_the_put_on_the_user_service_is_the_mbs_user_service(void)
{
    nef_res_t *us = NULL;

    reset();
    us = us_create();
    us_req(OGS_SBI_HTTP_METHOD_PUT, us->res_id, US_BODY_2);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, out.content_type);
    CHECK_JSON(US_BODY_2, out.body);

    rows_clear();
    us_req(OGS_SBI_HTTP_METHOD_PUT, us->res_id, NULL);
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_INT(0, out.requests);
    rows_clear();
    us_req(OGS_SBI_HTTP_METHOD_PUT, us->res_id, "[]");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", sent.cause);
    CHECK_INT(0, out.requests);
    rows_clear();
    us_req(OGS_SBI_HTTP_METHOD_PUT, us->res_id, "{\"servType\":\"BROADCAST\"}");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_INT(0, out.requests);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.26.2.3.3.3-2: “MBSUserServicePatch | M | 1 | Contains the parameters to request the modification of the Individual MBS User Service resource.”
 * The body of the PATCH on the Individual MBS User Service is the MBSUserServicePatch, which is mandatory: it is relayed to the
 * MBSF as a JSON Merge Patch; a request without body and a body that is no JSON object are refused 400 and nothing goes to the MBSF.
 */
static void test_10ce8cccffd1_the_body_of_the_patch_on_the_user_service_is_the_mbs_user_service_patch(void)
{
    nef_res_t *us = NULL;

    reset();
    us = us_create();
    us_req(OGS_SBI_HTTP_METHOD_PATCH, us->res_id, "{\"servClass\":\"urn:example:other\"}");
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_CONTENT_MERGE_PATCH_TYPE, out.content_type);
    CHECK_STR("{\"servClass\":\"urn:example:other\"}", out.body);

    rows_clear();
    us_req(OGS_SBI_HTTP_METHOD_PATCH, us->res_id, NULL);
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_INT(0, out.requests);
    rows_clear();
    us_req(OGS_SBI_HTTP_METHOD_PATCH, us->res_id, "[]");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", sent.cause);
    CHECK_INT(0, out.requests);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.26.2.3.3.2-3: “n/a | | | 204 No Content | Successful case. The concerned Individual MBS User Service resource is successfully updated and no content is returned in the response body.”
 * When the MBSF has updated the MBS User Service and returns no content, the PUT is answered 204 with no body.
 */
static void test_b8eb654a6831_the_put_on_the_user_service_is_answered_204_without_content(void)
{
    nef_res_t *us = NULL;

    reset();
    us = us_create();
    us_req(OGS_SBI_HTTP_METHOD_PUT, us->res_id, US_BODY_2);
    CHECK_INT(0, sent.answers);
    us_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.26.2.3.3.3-3: “MBSUserService | M | 1 | 200 OK | Successful case. The concerned Individual MBS User Service resource is successfully modified and a representation of the updated resource is returned in the response body.”
 * When the MBSF has modified the MBS User Service and returns the updated representation, the PATCH is answered 200 with the
 * MBSUserService of the MBSF.
 */
static void test_5066aa90adc3_the_patch_on_the_user_service_is_answered_200_with_the_updated_representation(void)
{
    nef_res_t *us = NULL;

    reset();
    us = us_create();
    us_req(OGS_SBI_HTTP_METHOD_PATCH, us->res_id, "{\"servClass\":\"urn:example:other\"}");
    CHECK_INT(0, sent.answers);
    us_ans(200, NULL, US_BODY_2);
    CHECK_INT(200, sent.status);
    CHECK_JSON(US_BODY_2, sent.body);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.26.2.3.3.3: “This method shall support the request data structures specified in table 5.26.2.3.3.3-2 and the response data structures and response codes specified in table 5.26.2.3.3.3-3.”
 * The PATCH on the Individual MBS User Service takes the MBSUserServicePatch and answers with what the MBSF answers: 200 with the
 * MBSUserService, 204 without content, and the error of the MBSF with its status and its ProblemDetails.
 */
static void test_197dc0a489bc_the_patch_on_the_user_service_takes_the_patch_and_answers_with_the_tables_responses(void)
{
    nef_res_t *us = NULL;

    reset();
    us = us_create();
    us_req(OGS_SBI_HTTP_METHOD_PATCH, us->res_id, "{\"servClass\":\"urn:example:other\"}");
    CHECK_STR(OGS_SBI_CONTENT_MERGE_PATCH_TYPE, out.content_type);
    us_ans(200, NULL, US_BODY_2);
    CHECK_INT(200, sent.status);
    CHECK_STR("urn:example:other", rows_json_string(sent.body, "servClass"));
    us_req(OGS_SBI_HTTP_METHOD_PATCH, us->res_id, "{\"servClass\":\"urn:example:class\"}");
    us_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    us_req(OGS_SBI_HTTP_METHOD_PATCH, us->res_id, "{\"servClass\":\"urn:example:class\"}");
    us_ans(404, NULL, PROBLEM);
    CHECK_INT(404, sent.status);
    CHECK_STR("CONTEXT_NOT_FOUND", rows_json_string(sent.body, "cause"));
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.26.2.3.3.2: “This method shall support the request data structures specified in table 5.26.2.3.3.2-2 and the response data structures and response codes specified in table 5.26.2.3.3.2-3.”
 * The PUT on the Individual MBS User Service takes the MBSUserService and answers with what the MBSF answers: 200 with the
 * MBSUserService, 204 without content, and the error of the MBSF with its status and its ProblemDetails.
 */
static void test_cc29a407775b_the_put_on_the_user_service_takes_the_service_and_answers_with_the_tables_responses(void)
{
    nef_res_t *us = NULL;

    reset();
    us = us_create();
    us_req(OGS_SBI_HTTP_METHOD_PUT, us->res_id, US_BODY_2);
    CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, out.content_type);
    us_ans(200, NULL, US_BODY_2);
    CHECK_INT(200, sent.status);
    CHECK_JSON(US_BODY_2, sent.body);
    us_req(OGS_SBI_HTTP_METHOD_PUT, us->res_id, US_BODY);
    us_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    us_req(OGS_SBI_HTTP_METHOD_PUT, us->res_id, US_BODY);
    us_ans(404, NULL, PROBLEM);
    CHECK_INT(404, sent.status);
    CHECK_STR("CONTEXT_NOT_FOUND", rows_json_string(sent.body, "cause"));
    reset();
}

/* ---------------------------------------------------------------- the MBSUserDataIngestSession API */

/*
 * TS 29.522 V19.7.0 clause 5.27.2.2.3.2: “This method shall support the URI query parameters specified in table 5.27.2.2.3.2-1.”
 * TS 29.522 V19.7.0 Table 5.27.2.2.3.2-1: “n/a | | | | |”
 * The POST on the sessions has no query parameter to support: the request without any is the complete one, and the NEF asks the
 * MBSF for the creation without a query parameter either.
 */
static void test_dbb080ba8ce9_the_post_on_the_ingest_sessions_needs_no_query_parameter(void)
{
    nef_res_t *us = NULL;
    char *body = NULL;

    reset();
    us = us_create();
    body = ogs_msprintf("{\"mbsUserServId\":\"%s\",%s}", us->res_id, DIST_INFOS);
    ing_req(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    served_without_query(OGS_SBI_HTTP_METHOD_POST);
    CHECK_STR("sessions", out.res0);
    ogs_free(body);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.3.3.2: “This method shall support the URI query parameters specified in table 5.27.2.3.3.2-1.”
 * TS 29.522 V19.7.0 Table 5.27.2.3.3.2-1: “n/a | | | | |”
 * The PUT on the Individual MBS User Data Ingest Session has no query parameter to support: the request without any is the
 * complete one, and the NEF asks the MBSF for the update without a query parameter either.
 */
static void test_61f7670ee0b1_the_put_on_the_ingest_session_needs_no_query_parameter(void)
{
    chain_t c;
    char *body = NULL;

    reset();
    c = chain_create();
    body = ogs_msprintf("{\"mbsUserServId\":\"%s\",%s}", c.us->res_id, DIST_INFOS);
    ing_req(OGS_SBI_HTTP_METHOD_PUT, c.ing->res_id, body);
    served_without_query(OGS_SBI_HTTP_METHOD_PUT);
    CHECK_STR("ing-1", out.res1);
    ogs_free(body);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.3.3.3: “This method shall support the URI query parameters specified in table 5.27.2.3.3.3-1.”
 * TS 29.522 V19.7.0 Table 5.27.2.3.3.3-1: “n/a | | | | |”
 * The PATCH on the Individual MBS User Data Ingest Session has no query parameter to support: the request without any is the
 * complete one, and the NEF asks the MBSF for the modification without a query parameter either.
 */
static void test_0a268736be93_the_patch_on_the_ingest_session_needs_no_query_parameter(void)
{
    chain_t c;

    reset();
    c = chain_create();
    ing_req(OGS_SBI_HTTP_METHOD_PATCH, c.ing->res_id, "{\"actPeriods\":null}");
    served_without_query(OGS_SBI_HTTP_METHOD_PATCH);
    CHECK_STR("ing-1", out.res1);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.27.2.2.3.2-2: “MBSUserDataIngSession | M | 1 | Contains the parameters to request the creation of a new MBS User Data Ingest Session at the NEF.”
 * The body of the POST on the sessions is the MBSUserDataIngSession, which is mandatory: the NEF relays it to the MBSF with the
 * user service named by the identifier of the MBSF; a request without body, a body that is no JSON object and an object without
 * a mandatory attribute are refused 400 and nothing goes to the MBSF.
 */
static void test_070d617a0eff_the_body_of_the_post_on_the_ingest_sessions_is_the_ingest_session(void)
{
    nef_res_t *us = NULL;
    char *body = NULL;

    reset();
    us = us_create();
    body = ogs_msprintf("{\"mbsUserServId\":\"%s\",%s}", us->res_id, DIST_INFOS);
    ing_req(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsf-mbs-ud-ingest", out.service_name);
    CHECK_STR("us-1", rows_json_string(out.body, "mbsUserServId"));
    CHECK_HAS(out.body, "\"mbsDisSessInfos\"");
    ogs_free(body);

    rows_clear();
    ing_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL);
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_INT(0, out.requests);
    rows_clear();
    ing_req(OGS_SBI_HTTP_METHOD_POST, NULL, "[]");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", sent.cause);
    CHECK_INT(0, out.requests);
    rows_clear();
    ing_req(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"mbsUserServId\":\"x\"}");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_INT(0, out.requests);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.27.2.3.3.2-2: “MBSUserDataIngSession | M | 1 | Contains the updated representation of the Individual MBS User Data Ingest Session resource that is to be updated.”
 * The body of the PUT on the Individual MBS User Data Ingest Session is the MBSUserDataIngSession, which is mandatory: it is
 * relayed to the MBSF with the user service named by the identifier of the MBSF; a request without body and a body that is no JSON
 * object are refused 400 and nothing goes to the MBSF.
 */
static void test_06b14a0899e0_the_body_of_the_put_on_the_ingest_session_is_the_ingest_session(void)
{
    chain_t c;
    char *body = NULL;

    reset();
    c = chain_create();
    body = ogs_msprintf("{\"mbsUserServId\":\"%s\",%s}", c.us->res_id, DIST_INFOS);
    ing_req(OGS_SBI_HTTP_METHOD_PUT, c.ing->res_id, body);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, out.content_type);
    CHECK_STR("us-1", rows_json_string(out.body, "mbsUserServId"));
    CHECK_HAS(out.body, "\"mbsDisSessInfos\"");
    ogs_free(body);

    rows_clear();
    ing_req(OGS_SBI_HTTP_METHOD_PUT, c.ing->res_id, NULL);
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_INT(0, out.requests);
    rows_clear();
    ing_req(OGS_SBI_HTTP_METHOD_PUT, c.ing->res_id, "[]");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", sent.cause);
    CHECK_INT(0, out.requests);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.27.2.3.3.2-3: “MBSUserDataIngSession | M | 1 | 200 OK | Successful case. The concerned Individual MBS User Data Ingest Session resource is successfully updated and a representation of the updated resource is returned in the response body.”
 * When the MBSF has updated the ingest session and returns the updated representation, the PUT is answered 200 with the
 * MBSUserDataIngSession, in which the user service is named by the identifier the NEF assigned.
 */
static void test_3d0058060b61_the_put_on_the_ingest_session_is_answered_200_with_the_updated_representation(void)
{
    chain_t c;
    char *body = NULL, *answer = NULL;

    reset();
    c = chain_create();
    body = ogs_msprintf("{\"mbsUserServId\":\"%s\",%s}", c.us->res_id, DIST_INFOS);
    answer = ogs_msprintf("{\"mbsUserServId\":\"us-1\",%s,\"mbsUserServiceAnmtUrl\":\"http://example.test/a\"}", DIST_INFOS);
    ing_req(OGS_SBI_HTTP_METHOD_PUT, c.ing->res_id, body);
    CHECK_INT(0, sent.answers);
    ing_ans(200, NULL, answer);
    CHECK_INT(200, sent.status);
    CHECK_STR(c.us->res_id, rows_json_string(sent.body, "mbsUserServId"));
    CHECK_STR("http://example.test/a", rows_json_string(sent.body, "mbsUserServiceAnmtUrl"));
    CHECK_HAS(sent.body, "\"mbsDisSessInfos\"");
    ogs_free(body);
    ogs_free(answer);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.27.2.3.3.2-3: “n/a | | | 204 No Content | Successful case. The concerned Individual MBS User Data Ingest Session resource is successfully updated and no content is returned in the response body.”
 * When the MBSF has updated the ingest session and returns no content, the PUT is answered 204 with no body.
 */
static void test_eacbac8740ec_the_put_on_the_ingest_session_is_answered_204_without_content(void)
{
    chain_t c;
    char *body = NULL;

    reset();
    c = chain_create();
    body = ogs_msprintf("{\"mbsUserServId\":\"%s\",%s}", c.us->res_id, DIST_INFOS);
    ing_req(OGS_SBI_HTTP_METHOD_PUT, c.ing->res_id, body);
    CHECK_INT(0, sent.answers);
    ing_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    ogs_free(body);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.2.3.2: “This method shall support the request data structures specified in table 5.27.2.2.3.2-2 and the response data structures and response codes specified in table 5.27.2.2.3.2-3.”
 * The POST on the sessions takes the MBSUserDataIngSession and answers with what the MBSF answers: 201 with the
 * MBSUserDataIngSession and the Location of the resource of the NEF, and the error of the MBSF with its status and ProblemDetails.
 */
static void test_8709579c53b2_e1cdea2699b1_2b3b70ad5c9e_the_post_on_the_ingest_sessions_takes_the_session_and_answers_201_with_its_location(void)
{
    nef_res_t *us = NULL, *res = NULL;
    char *body = NULL, *answer = NULL;

    reset();
    us = us_create();
    body = ogs_msprintf("{\"mbsUserServId\":\"%s\",%s}", us->res_id, DIST_INFOS);
    answer = ogs_msprintf("{\"mbsUserServId\":\"us-1\",%s}", DIST_INFOS);
    ing_req(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    res = out.res;
    ing_ans(201, ING_LOC, answer);
    CHECK_INT(201, sent.status);
    CHECK_STR(us->res_id, rows_json_string(sent.body, "mbsUserServId"));
    CHECK(res != NULL);
    location_has_form("http://nef.test/3gpp-mbs-ud-ingest/v1/sessions/", res ? res->res_id : NULL);
    CHECK_LACKS(sent.location, "ing-1");
    CHECK_LACKS(sent.location, "mbsf.test");

    rows_clear();
    ing_req(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    ing_ans(403, NULL, PROBLEM);
    CHECK_INT(403, sent.status);
    CHECK_STR("CONTEXT_NOT_FOUND", rows_json_string(sent.body, "cause"));
    ogs_free(body);
    ogs_free(answer);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.3.3.2: “This method shall support the request data structures specified in table 5.27.2.3.3.2-2 and the response data structures and response codes specified in table 5.27.2.3.3.2-3.”
 * The PUT on the Individual MBS User Data Ingest Session takes the MBSUserDataIngSession and answers with what the MBSF answers:
 * 200 with the MBSUserDataIngSession, 204 without content, and the error of the MBSF with its status and ProblemDetails.
 */
static void test_94efc909757b_the_put_on_the_ingest_session_takes_the_session_and_answers_with_the_tables_responses(void)
{
    chain_t c;
    char *body = NULL, *answer = NULL;

    reset();
    c = chain_create();
    body = ogs_msprintf("{\"mbsUserServId\":\"%s\",%s}", c.us->res_id, DIST_INFOS);
    answer = ogs_msprintf("{\"mbsUserServId\":\"us-1\",%s}", DIST_INFOS);
    ing_req(OGS_SBI_HTTP_METHOD_PUT, c.ing->res_id, body);
    ing_ans(200, NULL, answer);
    CHECK_INT(200, sent.status);
    CHECK_STR(c.us->res_id, rows_json_string(sent.body, "mbsUserServId"));
    ing_req(OGS_SBI_HTTP_METHOD_PUT, c.ing->res_id, body);
    ing_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    ing_req(OGS_SBI_HTTP_METHOD_PUT, c.ing->res_id, body);
    ing_ans(404, NULL, PROBLEM);
    CHECK_INT(404, sent.status);
    CHECK_STR("CONTEXT_NOT_FOUND", rows_json_string(sent.body, "cause"));
    ogs_free(body);
    ogs_free(answer);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.27.2.3.3.3: “This method shall support the request data structures specified in table 5.27.2.3.3.3-2 and the response data structures and response codes specified in table 5.27.2.3.3.3-3.”
 * The PATCH on the Individual MBS User Data Ingest Session takes the patch and answers with what the MBSF answers: 200 with the
 * MBSUserDataIngSession, 204 without content, and the error of the MBSF with its status and ProblemDetails.
 */
static void test_c34033f37c63_the_patch_on_the_ingest_session_takes_the_patch_and_answers_with_the_tables_responses(void)
{
    chain_t c;
    char *answer = NULL;

    reset();
    c = chain_create();
    answer = ogs_msprintf("{\"mbsUserServId\":\"us-1\",%s}", DIST_INFOS);
    ing_req(OGS_SBI_HTTP_METHOD_PATCH, c.ing->res_id, "{\"actPeriods\":null}");
    CHECK_STR(OGS_SBI_CONTENT_MERGE_PATCH_TYPE, out.content_type);
    CHECK_STR("{\"actPeriods\":null}", out.body);
    ing_ans(200, NULL, answer);
    CHECK_INT(200, sent.status);
    CHECK_STR(c.us->res_id, rows_json_string(sent.body, "mbsUserServId"));
    ing_req(OGS_SBI_HTTP_METHOD_PATCH, c.ing->res_id, "{\"actPeriods\":null}");
    ing_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    ing_req(OGS_SBI_HTTP_METHOD_PATCH, c.ing->res_id, "{\"actPeriods\":null}");
    ing_ans(404, NULL, PROBLEM);
    CHECK_INT(404, sent.status);
    CHECK_STR("CONTEXT_NOT_FOUND", rows_json_string(sent.body, "cause"));
    ogs_free(answer);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.27.2.2.2-1: “apiRoot | string | See clause 5.27.1.”
 * The collection of the ingest sessions is served below the apiRoot of the server that took the request: the identifier of the
 * session that a creation made is the one the NEF assigned, in the URI of that apiRoot, 3gpp-mbs-ud-ingest, v1 and sessions.
 */
static void test_4a5ad48152dc_the_collection_of_the_ingest_sessions_is_served_below_the_api_root(void)
{
    nef_res_t *us = NULL, *res = NULL;
    char *body = NULL;

    reset();
    us = us_create();
    body = ogs_msprintf("{\"mbsUserServId\":\"%s\",%s}", us->res_id, DIST_INFOS);
    ing_req(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    res = out.res;
    ing_ans(201, ING_LOC, "{\"mbsUserServId\":\"us-1\"," DIST_INFOS "}");
    CHECK_INT(201, sent.status);
    CHECK(res != NULL);
    location_has_form("http://nef.test/3gpp-mbs-ud-ingest/v1/sessions/", res ? res->res_id : NULL);
    ogs_free(body);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.27.2.3.2-1: “sessionId | string | Contains the unique identifier of the Individual MBS User Data Ingest Session resource assigned by the NEF.”
 * The Individual MBS User Data Ingest Session is addressed by the sessionId that the NEF assigned: the retrieval of it by that
 * identifier is made at the MBSF by the identifier of the MBSF, and an identifier that names none is 404.
 */
static void test_2b1c25b26d33_the_individual_ingest_session_is_addressed_by_the_identifier_the_nef_assigned(void)
{
    chain_t c;

    reset();
    c = chain_create();
    ing_req(OGS_SBI_HTTP_METHOD_GET, c.ing->res_id, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_GET, out.method);
    CHECK_STR("sessions", out.res0);
    CHECK_STR("ing-1", out.res1);
    rows_clear();
    ing_req(OGS_SBI_HTTP_METHOD_GET, "no-such-session", NULL);
    CHECK_INT(404, sent.status);
    CHECK_INT(0, out.requests);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.27.2.4.2-1: “apiRoot | string | See clause 5.27.1.”
 * The collection of the status subscriptions is served below the apiRoot of the server that took the request: the identifier of
 * the subscription that a creation made is the one the NEF assigned, in the URI of that apiRoot, 3gpp-mbs-ud-ingest, v1 and
 * status-subscriptions.
 */
static void test_f208db396e39_the_collection_of_the_status_subscriptions_is_served_below_the_api_root(void)
{
    nef_res_t *res = NULL;
    chain_t c;
    char *body = NULL;

    reset();
    c.us = us_create();
    c.ing = ing_create(c.us);
    body = ogs_msprintf("{\"mbsIngSessionId\":\"%s\",\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}],"
            "\"notifUri\":\"" AF_URI "\"}", c.ing->res_id);
    sub_req(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    res = out.res;
    sub_ans(201, SUB_LOC, "{\"mbsIngSessionId\":\"ing-1\",\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}],"
            "\"notifUri\":\"http://nef.test/nnef-callback/v1/mbs-ud-ingest-status-notify/x\"}");
    CHECK_INT(201, sent.status);
    CHECK(res != NULL);
    location_has_form("http://nef.test/3gpp-mbs-ud-ingest/v1/status-subscriptions/", res ? res->res_id : NULL);
    ogs_free(body);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.27.2.5.2-1: “sessionId | string | Contains the unique identifier of the Individual MBS User Data Ingest Session Status Subscription resource assigned by the NEF.”
 * The Individual MBS User Data Ingest Session Status Subscription is addressed by the subscriptionId that the NEF assigned: the
 * retrieval of it by that identifier is made at the MBSF by the identifier of the MBSF, and an identifier that names none is 404.
 */
static void test_60db3511e90f_the_individual_status_subscription_is_addressed_by_the_identifier_the_nef_assigned(void)
{
    chain_t c;

    reset();
    c = chain_create();
    sub_req(OGS_SBI_HTTP_METHOD_GET, c.sub->res_id, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_GET, out.method);
    CHECK_STR("status-subscriptions", out.res0);
    CHECK_STR("sub-1", out.res1);
    rows_clear();
    sub_req(OGS_SBI_HTTP_METHOD_GET, "no-such-subscription", NULL);
    CHECK_INT(404, sent.status);
    CHECK_INT(0, out.requests);
    reset();
}

/* ---------------------------------------------------------------- the update of the session: what the AF may modify */

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.3: “In order to request the modification of an existing MBS Session, an AF shall send a Nnef_MBSSession_Update request using the HTTP PATCH method and targeting the URI of the corresponding "Individual MBS Session" resource and the request message body including an array of PatchItem data structure(s) containing the requested modifications. For a multicast or a broadcast MBS session, only the "mbsServiceArea" attribute, and/or the "mbsServInfo" attribute may be modified. For a multicast MBS session, the "activityStatus" attribute may also be modified. For a broadcast MBS session, the "mbsFsaIdList" attribute may also be modified.”
 * The attributes that the AF may modify of a broadcast session are asked of the MB-SMF as the AF gave them: the MBS service area,
 * the MBS service information, or both in one request, each as the PatchItem the AF sent (the NEF does not interact with the PCF
 * here, so nothing is asked of it). The MB-SMF is the one that answers, and the AF gets its answer.
 */
static void test_410cd7420622_the_service_area_and_the_service_information_are_modified_at_the_mbsmf(void)
{
    nef_res_t *res = NULL;
    static const char info[] = "[{\"op\":\"replace\",\"path\":\"/mbsServInfo\",\"value\":{\"mbsSessionAmbr\":\"2 Mbps\"}}]";
    static const char both[] = "[{\"op\":\"replace\",\"path\":\"/mbsServInfo\",\"value\":{\"mbsSessionAmbr\":\"3 Mbps\"}},"
        "{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},"
        "\"tac\":\"000003\"}]}}]";

    reset();
    res = session_create();
    CHECK(res != NULL);

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, AREA_PATCH);
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_STR("s-1", out.res1);
    CHECK_JSON(AREA_PATCH, out.body);
    s_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, info);
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_JSON(info, out.body);
    s_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, both);
    CHECK_INT(1, out.requests);
    CHECK_JSON(both, out.body);
    s_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.3: “In order to request the modification of an existing MBS Session, an AF shall send a Nnef_MBSSession_Update request using the HTTP PATCH method and targeting the URI of the corresponding "Individual MBS Session" resource and the request message body including an array of PatchItem data structure(s) containing the requested modifications. For a multicast or a broadcast MBS session, only the "mbsServiceArea" attribute, and/or the "mbsServInfo" attribute may be modified. For a multicast MBS session, the "activityStatus" attribute may also be modified. For a broadcast MBS session, the "mbsFsaIdList" attribute may also be modified.”
 * The list of the MBS FSA IDs of a broadcast session is modified at the MB-SMF as the AF gave it, and the AF gets the answer of
 * the MB-SMF.
 */
static void test_8257a96f067d_the_fsa_id_list_of_a_broadcast_session_is_modified_at_the_mbsmf(void)
{
    nef_res_t *res = NULL;
    static const char fsa[] = "[{\"op\":\"replace\",\"path\":\"/mbsFsaIdList\",\"value\":[\"000001\",\"000002\"]}]";

    reset();
    res = session_create();
    CHECK(res != NULL);

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, fsa);
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_STR("s-1", out.res1);
    CHECK_STR(OGS_SBI_CONTENT_PATCH_TYPE, out.content_type);
    CHECK_JSON(fsa, out.body);
    CHECK_INT(0, sent.answers);
    s_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, fsa);
    s_ans(403, NULL, "{\"status\":403,\"cause\":\"MBS_SERVICE_AREA_NOT_SUPPORTED\"}");
    CHECK_INT(403, sent.status);
    CHECK_STR("MBS_SERVICE_AREA_NOT_SUPPORTED", rows_json_string(sent.body, "cause"));
    reset();
}

/* ---------------------------------------------------------------- the data models of the APIs */

#define PLMN_JSON "{\"mcc\":\"999\",\"mnc\":\"70\"}"
/* the same provisioning with the service 2: a modification that changes what the UDM holds */
#define PP_TMGI2 "{\"tmgi\":{\"mbsServiceId\":\"000002\",\"plmnId\":" PLMN "}}"
#define PP_AUTH2 "{\"extGroupId\":\"extgroupid-g1@example.com\",\"mbsSessionIdList\":{\"5mbsSessionIds\":[" PP_TMGI2 "]}}"
#define PP_DATA2 "{\"afId\":\"af-1\",\"mbsSessAuthData\":" PP_AUTH2 "}"

/*
 * TS 29.522 V19.7.0 Table 5.20.5.1-1: “MbsSessionCreateReq | 5.20.5.2.2 | Represents the parameters to request MBS Session creation. |”
 * TS 29.522 V19.7.0 Table 5.20.5.1-1: “MbsSessionSubsc | 5.20.5.2.4 | Represents an MBS Session Subscription. |”
 * TS 29.522 V19.7.0 Table 5.20.5.1-1: “MbsSessionStatusNotif | 5.20.5.2.5 | Represents an MBS Session Status notification. |”
 * TS 29.522 V19.7.0 Table 5.20.5.1-1: “MbsPpData | 5.20.5.2.6 | Represents MBS Parameters Provisioning data. |”
 * TS 29.522 V19.7.0 Table 5.20.5.1-1: “MbsSessionUpdateResp | 5.20.5.2.10 | Represents MBS Session update related information. | ReducedMbsServArea”
 * Each data type of the MBSSession API is the representation of its message: the MbsSessionCreateReq of the AF is relayed with its
 * MbsSession and answered with the MbsSessionCreateRsp that holds the MbsSession and the negotiated SupportedFeatures; the
 * MbsSessionSubsc is answered with the subscription, its DateTime and the identifier of the NEF; the MbsSessionStatusNotif reaches
 * the AF with the MbsSessionEventReportList of the MB-SMF; the MbsPpData is answered as the AF gave it and the MbsPpDataPatch
 * modifies it; the MbsSessionUpdateResp has the reduced MBS service area when the feature is negotiated. The re-used PatchItem, Tmgi
 * (inside the MbsSessionId), MbsServiceArea, ProblemDetails and Uri (the notification URI) are those of the tables.
 */
static void test_3afa02425107_367564aa56d6_d8bd81190c8a_the_data_types_of_the_session_api_are_used_as_the_tables_say(void)
{
    nef_res_t *res = NULL, *subsc = NULL, *pp = NULL;
    cJSON *doc = NULL;
    static const char reduced[] = "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"redMbsServArea\":{\"taiList\":"
        "[{\"plmnId\":" PLMN_JSON ",\"tac\":\"000001\"}]}}}";

    /* MbsSessionCreateReq with the SupportedFeatures, and the MbsSessionCreateRsp of the answer */
    reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL,
            "{\"afId\":\"af-1\",\"suppFeat\":\"3\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID "}}");
    res = out.res;
    CHECK(res != NULL);
    doc = out.body ? cJSON_Parse(out.body) : NULL;
    CHECK_STR("BROADCAST", at(doc, "mbsSession", "serviceType", NULL, NULL));
    cJSON_Delete(doc);
    s_ans(201, MBSMF_LOC, MBSMF_ANSWER(""));
    CHECK_INT(201, sent.status);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK_STR("3", at(doc, "suppFeat", NULL, NULL, NULL));
    CHECK_STR("000001", at(doc, "mbsSession", "mbsSessionId", "tmgi", "mbsServiceId"));
    cJSON_Delete(doc);

    /* MbsSessionUpdateResp: the PatchItem of the AF, the reduced MbsServiceArea of the MB-SMF in the 200 */
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, AREA_PATCH);
    s_ans(200, NULL, reduced);
    CHECK_INT(200, sent.status);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(doc, "reducedMbsServArea")));
    cJSON_Delete(doc);

    /* MbsSessionSubsc: the Uri of the notification is the AF's and does not go to the MB-SMF, the DateTime is the MB-SMF's */
    reset();
    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, SUBSCS, NULL, AF_SUBSC(""));
    subsc = out.res;
    CHECK(subsc != NULL);
    CHECK_LACKS(out.body, AF_URI);
    s_ans(201, MBSMF_SUB_LOC, "{\"subscription\":{" SESSION_ID "," SUBSC_EVENTS ",\"expiryTime\":\"2030-02-01T00:00:00Z\"}}");
    CHECK_INT(201, sent.status);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK_STR("af-1", at(doc, "afId", NULL, NULL, NULL));
    CHECK_STR(subsc ? subsc->res_id : "", at(doc, "subscriptionId", NULL, NULL, NULL));
    CHECK_STR("2030-02-01T00:00:00Z", at(doc, "subscription", "expiryTime", NULL, NULL));
    cJSON_Delete(doc);

    /* MbsSessionStatusNotif: the MbsSessionEventReportList of the MB-SMF reaches the AF at its Uri */
    rows_clear();
    rows_notification(nef_session_handle_notification, NEF_CALLBACK_RESOURCE_SESSION_STATUS, subsc->res_id,
            "{\"eventList\":{\"eventReportList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\",\"broadcastDelStatus\":\"STARTED\","
            "\"timeStamp\":\"2030-01-01T10:00:00Z\"}]}}");
    CHECK_INT(1, peer.requests);
    CHECK_STR(AF_URI, peer.uri);
    doc = peer.body ? cJSON_Parse(peer.body) : NULL;
    CHECK_STR("BROADCAST_DELIVERY_STATUS", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(
            cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "eventList"), "eventReportList"), 0), "eventType")));
    cJSON_Delete(doc);

    /* MbsPpData and MbsPpDataPatch */
    reset();
    rows_clear_out();
    pp_req(OGS_SBI_HTTP_METHOD_POST, NULL, PP_DATA);
    pp = out.res;
    CHECK(pp != NULL);
    pp_ans(204, NULL);
    CHECK_INT(201, sent.status);
    CHECK_JSON(PP_DATA, sent.body);
    rows_clear();
    pp_req(OGS_SBI_HTTP_METHOD_PATCH, pp ? pp->res_id : "x", "{\"mbsSessAuthData\":" PP_AUTH2 "}");
    pp_ans(204, NULL);
    CHECK_INT(200, sent.status);
    CHECK_JSON(PP_DATA2, sent.body);

    /* ProblemDetails: an error of the MB-SMF is relayed with its status and the members of the data type */
    reset();
    res = session_create();
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_DELETE, res->res_id, NULL, NULL);
    s_ans(404, NULL, "{\"status\":404,\"cause\":\"UNKNOWN_MBS_SESSION\",\"detail\":\"no such session\"}");
    CHECK_INT(404, sent.status);
    CHECK_STR("MBS_SESSION_CONTEXT_NOT_FOUND", rows_json_string(sent.body, "cause"));
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.26.5.1-2: “MBSUserService | 3GPP TS 29.580 [66] | Represents MBS User Service parameters. |”
 * TS 29.522 V19.7.0 Table 5.26.5.1-2: “MBSUserServicePatch | 3GPP TS 29.580 [66] | Represents the requested modifications to an MBS User Service resource representation. |”
 * The MBSUserService API has no data type of its own: the MBSUserService of TS 29.580 is the body of the creation and of the
 * replacement, relayed to the MBSF and answered as the MBSF gave it, and the MBSUserServicePatch is the body of the modification,
 * relayed as a merge patch.
 */
static void test_28dfe951a0a5_d51d76f8b095_e318aae8eb11_the_data_types_of_the_user_service_api_are_used_as_the_tables_say(void)
{
    nef_res_t *us = NULL;

    reset();
    rows_clear_out();
    us_req(OGS_SBI_HTTP_METHOD_POST, NULL, US_BODY);
    us = out.res;
    CHECK_JSON(US_BODY, out.body);
    us_ans(201, US_LOC, US_BODY);
    CHECK_INT(201, sent.status);
    CHECK_JSON(US_BODY, sent.body);

    rows_clear();
    us_req(OGS_SBI_HTTP_METHOD_PUT, us->res_id, US_BODY_2);
    CHECK_JSON(US_BODY_2, out.body);
    us_ans(200, NULL, US_BODY_2);
    CHECK_INT(200, sent.status);
    CHECK_JSON(US_BODY_2, sent.body);

    rows_clear();
    us_req(OGS_SBI_HTTP_METHOD_PATCH, us->res_id, "{\"servClass\":\"urn:example:class\"}");
    CHECK_STR(OGS_SBI_CONTENT_MERGE_PATCH_TYPE, out.content_type);
    CHECK_JSON("{\"servClass\":\"urn:example:class\"}", out.body);
    us_ans(200, NULL, US_BODY);
    CHECK_INT(200, sent.status);
    CHECK_JSON(US_BODY, sent.body);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.27.5.1-2: “MBSUserDataIngSession | 3GPP TS 29.580 [66] | Represents MBS User Data Ingest Session parameters. |”
 * TS 29.522 V19.7.0 Table 5.27.5.1-2: “MBSUserDataIngStatNotif | 3GPP TS 29.580 [66] | Represents an MBS User Data Ingest Session Status Notification. |”
 * TS 29.522 V19.7.0 Table 5.27.5.1-2: “MBSUserDataIngStatSubsc | 3GPP TS 29.580 [66] | Represents an MBS User Data Ingest Session Status Subscription. |”
 * The MBSUserDataIngestSession API has no data type of its own: the MBSUserDataIngSession is the body of the creation, the
 * replacement and the answers, the MBSUserDataIngSessionPatch the merge patch of the modification, the MBSUserDataIngStatSubsc
 * the body of the status subscription (and its patch the merge patch of its modification), the MBSUserDataIngStatNotif the
 * notification that reaches the AF, and the ProblemDetailsMBS of the MBSF is relayed as it is.
 */
static void test_397ef9bdfb7d_a6e038ed17a6_a0b067d3f39f_the_data_types_of_the_ingest_session_api_are_used_as_the_tables_say(void)
{
    chain_t c;
    char *body = NULL, *answer = NULL;

    reset();
    c = chain_create();
    body = ogs_msprintf("{\"mbsUserServId\":\"%s\",%s}", c.us->res_id, DIST_INFOS);
    answer = ogs_msprintf("{\"mbsUserServId\":\"us-1\",%s}", DIST_INFOS);

    /* MBSUserDataIngSession: the replacement is relayed with the user service named by the MBSF, answered with the NEF's */
    ing_req(OGS_SBI_HTTP_METHOD_PUT, c.ing->res_id, body);
    CHECK_STR("us-1", rows_json_string(out.body, "mbsUserServId"));
    CHECK_HAS(out.body, "\"mbsDisSessInfos\"");
    ing_ans(200, NULL, answer);
    CHECK_INT(200, sent.status);
    CHECK_STR(c.us->res_id, rows_json_string(sent.body, "mbsUserServId"));

    /* MBSUserDataIngSessionPatch: a merge patch */
    rows_clear();
    ing_req(OGS_SBI_HTTP_METHOD_PATCH, c.ing->res_id, "{\"actPeriods\":null}");
    CHECK_STR(OGS_SBI_CONTENT_MERGE_PATCH_TYPE, out.content_type);
    CHECK_JSON("{\"actPeriods\":null}", out.body);
    ing_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);

    /* MBSUserDataIngStatSubsc and its patch */
    rows_clear();
    sub_req(OGS_SBI_HTTP_METHOD_PATCH, c.sub->res_id, "{\"eventSubscs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}]}");
    CHECK_STR(OGS_SBI_CONTENT_MERGE_PATCH_TYPE, out.content_type);
    CHECK_STR("status-subscriptions", out.res0);
    CHECK_STR("sub-1", out.res1);
    sub_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);

    /* MBSUserDataIngStatNotif: to the AF, naming the session by the id of the NEF */
    rows_clear();
    rows_notification(nef_api_handle_notification, NEF_CALLBACK_RESOURCE_INGEST_STATUS, c.sub->res_id,
            "{\"mbsIngSessionId\":\"ing-1\",\"eventNotifs\":[{\"statusEvent\":\"DIST_SESS_STARTED\"}]}");
    CHECK_INT(1, peer.requests);
    CHECK_STR(c.ing->res_id, rows_json_string(peer.body, "mbsIngSessionId"));

    /* ProblemDetailsMBS: the status and the members of the MBSF's error reach the AF */
    rows_clear();
    ing_req(OGS_SBI_HTTP_METHOD_GET, c.ing->res_id, NULL);
    ing_ans(404, NULL, PROBLEM);
    CHECK_INT(404, sent.status);
    CHECK_STR("CONTEXT_NOT_FOUND", rows_json_string(sent.body, "cause"));
    CHECK_STR("no such resource at the MBSF", rows_json_string(sent.body, "detail"));
    ogs_free(body);
    ogs_free(answer);
    reset();
}

int main(void)
{
    if (rows_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NEF context\n");
        return 2;
    }

    test_fb6df3714473_the_resources_of_the_session_api_are_those_of_the_uri_structure();
    test_ab600182bad1_the_get_on_the_subscriptions_returns_all_the_subscriptions_the_nef_manages();
    test_f8134fcc674a_the_individual_subscription_is_addressed_by_the_identifier_the_nef_assigned();
    test_42349c24fc6e_the_individual_session_is_addressed_by_the_session_reference_the_nef_assigned();
    test_e6167a0f40a6_the_collection_of_the_sessions_is_served_below_the_api_root();
    test_0625864290e7_the_collection_of_the_subscriptions_is_served_below_the_api_root();
    test_a61f0254dace_the_individual_session_has_no_custom_operation();
    test_cbf2b40c34c5_the_post_on_the_sessions_needs_no_query_parameter();
    test_efc1ff9525f2_the_patch_on_the_individual_session_needs_no_query_parameter();
    test_14a1808c9e4e_the_delete_on_the_individual_session_needs_no_query_parameter();
    test_ef51fc454f4f_the_post_on_the_subscriptions_needs_no_query_parameter();
    test_5366bd8fc408_the_body_of_the_patch_is_an_array_of_one_or_more_patch_items();
    test_7af80e3d10aa_the_body_of_the_post_on_the_sessions_is_the_session_creation_request();
    test_966b9691b4ca_the_body_of_the_post_on_the_subscriptions_is_the_session_subscription();
    test_2626ae94e1de_the_get_on_the_provisionings_retrieves_all_the_provisionings_the_nef_manages();
    test_ff19d9292bfb_the_get_on_an_individual_provisioning_retrieves_the_provisioning();
    test_04ba3aa5bc7d_the_patch_on_the_user_service_needs_no_query_parameter();
    test_78753ff01128_the_put_on_the_user_service_needs_no_query_parameter();
    test_6a2710061748_the_body_of_the_put_on_the_user_service_is_the_mbs_user_service();
    test_10ce8cccffd1_the_body_of_the_patch_on_the_user_service_is_the_mbs_user_service_patch();
    test_b8eb654a6831_the_put_on_the_user_service_is_answered_204_without_content();
    test_5066aa90adc3_the_patch_on_the_user_service_is_answered_200_with_the_updated_representation();
    test_197dc0a489bc_the_patch_on_the_user_service_takes_the_patch_and_answers_with_the_tables_responses();
    test_cc29a407775b_the_put_on_the_user_service_takes_the_service_and_answers_with_the_tables_responses();
    test_dbb080ba8ce9_the_post_on_the_ingest_sessions_needs_no_query_parameter();
    test_61f7670ee0b1_the_put_on_the_ingest_session_needs_no_query_parameter();
    test_0a268736be93_the_patch_on_the_ingest_session_needs_no_query_parameter();
    test_070d617a0eff_the_body_of_the_post_on_the_ingest_sessions_is_the_ingest_session();
    test_06b14a0899e0_the_body_of_the_put_on_the_ingest_session_is_the_ingest_session();
    test_3d0058060b61_the_put_on_the_ingest_session_is_answered_200_with_the_updated_representation();
    test_eacbac8740ec_the_put_on_the_ingest_session_is_answered_204_without_content();
    test_8709579c53b2_e1cdea2699b1_2b3b70ad5c9e_the_post_on_the_ingest_sessions_takes_the_session_and_answers_201_with_its_location();
    test_94efc909757b_the_put_on_the_ingest_session_takes_the_session_and_answers_with_the_tables_responses();
    test_c34033f37c63_the_patch_on_the_ingest_session_takes_the_patch_and_answers_with_the_tables_responses();
    test_4a5ad48152dc_the_collection_of_the_ingest_sessions_is_served_below_the_api_root();
    test_2b1c25b26d33_the_individual_ingest_session_is_addressed_by_the_identifier_the_nef_assigned();
    test_f208db396e39_the_collection_of_the_status_subscriptions_is_served_below_the_api_root();
    test_60db3511e90f_the_individual_status_subscription_is_addressed_by_the_identifier_the_nef_assigned();

    test_410cd7420622_the_service_area_and_the_service_information_are_modified_at_the_mbsmf();
    test_8257a96f067d_the_fsa_id_list_of_a_broadcast_session_is_modified_at_the_mbsmf();
    test_3afa02425107_367564aa56d6_d8bd81190c8a_the_data_types_of_the_session_api_are_used_as_the_tables_say();
    test_28dfe951a0a5_d51d76f8b095_e318aae8eb11_the_data_types_of_the_user_service_api_are_used_as_the_tables_say();
    test_397ef9bdfb7d_a6e038ed17a6_a0b067d3f39f_the_data_types_of_the_ingest_session_api_are_used_as_the_tables_say();

    rows_teardown();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
