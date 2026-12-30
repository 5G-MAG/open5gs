/*
 * Unit tests of the rows of the data types and of the errors of the Nnef_MBSSession API of the NEF that no other test names
 * (TS 29.522 V19.7.0 clauses 5.20.5 and 5.20.7, 4.4.29.3 and 4.4.29.4), by the entry points of the NEF: the request of the AF goes to
 * nef_session_handle_request() or nef_pp_handle_request(), the answers of the MB-SMF and of the UDM to the handlers of the responses;
 * what the NEF asks of the producers and what it answers the AF is what the test reads.
 * Self-contained (its own main, the harness of tests/unit/nef-rows-harness.c): `meson test nef-types-rows`.
 *
 * Rows of board 84 (cards 812 and 810): the id of each is in the name of its test.
 */

#include "nef-rows-harness.h"
#include "nnef-session.h"
#include "nnef-pp.h"
#include "rows-common.h"

#define SESS NEF_API_NAME_MBS_SESSION
#define SESSIONS NEF_RESOURCE_NAME_MBS_SESSIONS
#define SUBSCS NEF_RESOURCE_NAME_MBS_SESSION_SUBSCS

#define AF_URI "http://127.77.0.98:9/n"
#define MBSMF_LOC "http://mbsmf.test/nmbsmf-mbssession/v1/mbs-sessions/s-1"
#define MBSMF_SUB_LOC "http://mbsmf.test/nmbsmf-mbssession/v1/mbs-sessions/subscriptions/sub-1"
#define TMGI "{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}"
#define SESSION_ID "\"mbsSessionId\":{\"tmgi\":" TMGI "}"
#define SUBSC_EVENTS "\"eventList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}]"

static void s_req(const char *method, const char *seg1, const char *seg2, const char *body)
{
    rows_af_request(nef_session_handle_request, SESS, method, SESSIONS, seg1, seg2, body);
}

static void pp_req(const char *method, const char *id, const char *body)
{
    rows_af_request(nef_pp_handle_request, SESS, method, NEF_RESOURCE_NAME_MBS_PP, id, NULL, body);
}

static void sub_req(const char *method, const char *seg2, const char *body)
{
    rows_af_request(nef_session_handle_request, SESS, method, SESSIONS, SUBSCS, seg2, body);
}

static void s_ans(int status, const char *location, const char *body)
{
    rows_producer_answers_last(nef_session_handle_response, status, location, body);
}

static void reset(void)
{
    rows_clear();
    rows_af_clear();
    nef_res_remove_all();
    nef_self()->mbs_policy_authorization = false;
    nef_self()->mbs_pcf_binding_lookup = false;
}

static cJSON *answer_json(void)
{
    return sent.body ? cJSON_Parse(sent.body) : NULL;
}

static const char *member_string(cJSON *doc, const char *name)
{
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(doc, name));
}

/*
 * TS 29.522 V19.7.0 Table 5.20.5.2.2-1: “suppFeat | SupportedFeatures | C | 0..1 | Contains the list of supported features. This attribute shall be provided in the HTTP POST request to create a new MBS session, if feature negotiation needs to take place. |”
 * TS 29.522 V19.7.0 Table 5.20.5.2.3-1: “suppFeat | SupportedFeatures | C | 0..1 | Contains the list of supported features. This attribute shall be provided in the HTTP POST response to a request to create a new MBS session, if it was present in the corresponding HTTP POST request. |”
 * The features of the AF are in the creation request when the negotiation needs to take place, and the answer to the creation has the
 * features that both the AF and the NEF support exactly when the request had them: the NEF supports the features 5MBS2 (1) and
 * ReducedMbsServArea (2) of the API, not enNB1 (4), so the AF that lists all of them gets 3; the AF that lists none gets none.
 */
static void test_2d028d734fab_3e78ffc46c05_the_features_of_the_creation_request_are_answered_with_the_common_ones(void)
{
    static const struct { const char *asked; const char *got; } cases[] = {
        { "1", "1" }, { "2", "2" }, { "3", "3" }, { "7", "3" }, { "4", "0" }, { "0", "0" },
    };
    cJSON *doc = NULL;
    char *body = NULL;
    size_t i;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        reset();
        body = ogs_msprintf("{\"afId\":\"af-1\",\"suppFeat\":\"%s\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID "}}",
                cases[i].asked);
        s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, body);
        ogs_free(body);
        CHECK_INT(1, out.requests);
        s_ans(201, MBSMF_LOC, "{\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID "}}");
        CHECK_INT(201, sent.status);
        doc = answer_json();
        CHECK_STR(cases[i].got, member_string(doc, "suppFeat"));
        cJSON_Delete(doc);
    }

    /* no features in the request, none in the answer */
    reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID "}}");
    s_ans(201, MBSMF_LOC, "{\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID "}}");
    CHECK_INT(201, sent.status);
    doc = answer_json();
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "suppFeat") == NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "mbsSession") != NULL);
    cJSON_Delete(doc);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.20.5.2.2-1: “mbsSession | MbsSession | M | 1 | MBS session to be created. |”
 * The MbsSession of the creation request is mandatory: a body without it, or with something that is no MbsSession, is refused with
 * 400 and nothing goes to the MB-SMF.
 */
static void test_c04ae077e98c_the_mbs_session_is_mandatory_in_the_creation_request(void)
{
    reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{\"afId\":\"af-1\"}");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_STR("mbsSession", sent.detail);
    CHECK_INT(0, out.requests);

    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{\"afId\":\"af-1\",\"mbsSession\":\"BROADCAST\"}");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", sent.cause);
    CHECK_INT(0, out.requests);

    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID "}}");
    CHECK_INT(1, out.requests);
    CHECK_INT(0, sent.answers);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.20.5.2.4-1: “subscription | MbsSessionSubscription | M | 1 | Represents the parameters of the MBS Session Status subscription to be created |”
 * TS 29.522 V19.7.0 Table 5.20.5.2.4-1: “afId | string | M | 1 | Contains the identifier of the AF that is sending the request. |”
 * The MbsSessionSubsc of a subscription request has the afId and the subscription, both mandatory: a body without one of them, or with
 * a subscription that is no object, is refused with 400 and nothing goes to the MB-SMF.
 */
static void test_dd5752080547_the_subscription_is_mandatory_in_the_status_subscription_request(void)
{
    reset();
    sub_req(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"afId\":\"af-1\"}");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_STR("subscription", sent.detail);
    CHECK_INT(0, out.requests);

    sub_req(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"subscription\":{" SESSION_ID "," SUBSC_EVENTS ",\"notifyUri\":\"" AF_URI "\"}}");
    CHECK_INT(400, sent.status);
    CHECK_STR("afId", sent.detail);
    CHECK_INT(0, out.requests);

    sub_req(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"afId\":\"af-1\",\"subscription\":\"events\"}");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", sent.cause);
    CHECK_INT(0, out.requests);

    sub_req(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"afId\":\"af-1\",\"subscription\":{" SESSION_ID "," SUBSC_EVENTS ",\"notifyUri\":\"" AF_URI "\"}}");
    CHECK_INT(1, out.requests);
    CHECK_STR("subscriptions", out.res1);
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.20.5.2.4-1: “subscriptionId | string | C | 0..1 | Contains the identifier of the created Individual MBS Session Subscription resource. This attribute shall only be present in the HTTP POST response to an MBS session creation request. |”
 * The identifier of the created Individual MBS Session Subscription resource is given in the answer to the creation of the
 * subscription, and it is the last segment of the Location of the new resource. What the AF gave as subscriptionId in its request is
 * not the identifier (the NEF has its own) and is not passed on to the MB-SMF. Implementation choice, the specification is silent on the
 * representation that the retrieval gives: the NEF gives the identifier in it as well, so that the AF can tell the subscriptions of the
 * collection apart.
 */
static void test_770bea38ad82_the_created_subscription_is_answered_with_its_identifier(void)
{
    nef_res_t *res = NULL;
    cJSON *doc = NULL;
    const char *slash = NULL;

    reset();
    rows_clear_out();
    sub_req(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"afId\":\"af-1\",\"subscriptionId\":\"mine\",\"subscription\":{" SESSION_ID "," SUBSC_EVENTS
            ",\"notifyUri\":\"" AF_URI "\"}}");
    res = out.res;
    CHECK(res != NULL);
    CHECK_LACKS(out.body, "subscriptionId");
    CHECK_LACKS(out.body, "mine");
    s_ans(201, MBSMF_SUB_LOC, "{\"subscription\":{" SESSION_ID "," SUBSC_EVENTS ",\"expiryTime\":\"2030-02-01T00:00:00Z\"}}");
    CHECK_INT(201, sent.status);
    doc = answer_json();
    CHECK(member_string(doc, "subscriptionId") != NULL);
    CHECK_STR(res ? res->res_id : "", member_string(doc, "subscriptionId"));
    slash = sent.location ? strrchr(sent.location, '/') : NULL;
    CHECK(slash != NULL);
    CHECK_STR(slash ? slash + 1 : "", member_string(doc, "subscriptionId"));
    cJSON_Delete(doc);

    /* the retrieval of the subscription: implementation choice */
    rows_clear();
    sub_req(OGS_SBI_HTTP_METHOD_GET, res ? res->res_id : "x", NULL);
    CHECK_INT(200, sent.status);
    doc = answer_json();
    CHECK_STR(res ? res->res_id : "", member_string(doc, "subscriptionId"));
    cJSON_Delete(doc);
    reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.20.7.2: “In this Release of the specification, there are no additional protocol errors applicable for the MBSSession API.”
 * TS 29.522 V19.7.0 clause 5.20.7.3: “The application errors defined for the MBSSession API are listed in table 5.20.7.3-1.”
 * TS 29.522 V19.7.0 Table 5.20.7.3-1: “MBS_SESSION_CONTEXT_NOT_FOUND | 404 Not Found | The targeted Individual MBS Session does not exist.”
 * The NEF adds no protocol error to the API: every cause with which it refuses a request of the API is one of Table 5.2.7.2-1 of
 * TS 29.500 with the status code of the table, or an application error of Table 5.20.7.3-1 of the API with its status code; the
 * application error of the MB-SMF for an unknown session is the one of the API (MBS_SESSION_CONTEXT_NOT_FOUND), not its own cause.
 */
static int session_error_listed(int status, const char *cause)
{
    static const rows_common_error_t application[] = {
        { "INVALID_MBS_SERVICE_INFO", 400 }, { "FILTER_RESTRICTIONS_NOT_OBSERVED", 400 }, { "MBS_SERVICE_AREA_TOO_LARGE", 403 },
        { "MBS_SERVICE_AREA_NOT_SUPPORTED", 403 }, { "MBS_SERVICE_INFO_NOT_AUTHORIZED", 403 }, { "MBS_SESSION_ALREADY_CREATED", 403 },
        { "OVERLAPPING_MBS_SERVICE_AREA", 403 }, { "UNKNOWN_TMGI", 404 }, { "MBS_SESSION_CONTEXT_NOT_FOUND", 404 },
        { "UNKNOWN_MBS_SERVICE_AREA", 404 }, { NULL, 0 }
    };
    int i;

    if (rows_common_error_listed(status, cause))
        return 1;
    for (i = 0; application[i].cause; i++) {
        if (application[i].status == status && !strcmp(application[i].cause, cause))
            return 1;
    }
    return 0;
}

static void test_6bf17fb8a692_the_session_api_adds_no_protocol_error_of_its_own(void)
{
    static const char *const bodies[] = {
        NULL,
        "{}",
        "{\"afId\":\"af-1\"}",
        "{\"afId\":1,\"mbsSession\":{}}",
        "{\"afId\":\"af-1\",\"mbsSession\":1}",
        "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"NOT_A_TYPE\"}}",
        "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"}}",
        "{\"afId\":\"af-1\",\"subscription\":1}",
    };
    size_t i;
    nef_res_t *res = NULL;

    reset();
    for (i = 0; i < sizeof(bodies) / sizeof(bodies[0]); i++) {
        s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, bodies[i]);
        CHECK(sent.status >= 400 || sent.answers == 0);
        if (sent.answers) {
            CHECK(session_error_listed(sent.status, sent.cause));
        } else {
            nef_res_remove_all();
        }
        sub_req(OGS_SBI_HTTP_METHOD_POST, NULL, bodies[i]);
        if (sent.answers)
            CHECK(session_error_listed(sent.status, sent.cause));
        else
            nef_res_remove_all();
    }

    /* a session and a subscription the NEF does not hold */
    sub_req(OGS_SBI_HTTP_METHOD_GET, "no-such-subscription", NULL);
    CHECK_INT(404, sent.status);
    CHECK(session_error_listed(sent.status, sent.cause));
    s_req(OGS_SBI_HTTP_METHOD_DELETE, "no-such-session", NULL, NULL);
    CHECK_INT(404, sent.status);
    CHECK(session_error_listed(sent.status, sent.cause));

    /* the answers of the MB-SMF: the cause for the session it does not know is that of the API */
    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID "}}");
    res = out.res;
    CHECK(res != NULL);
    s_ans(201, MBSMF_LOC, "{\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID "}}");
    CHECK_INT(201, sent.status);
    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_GET, res ? res->res_id : "x", NULL, NULL);
    sub_req(OGS_SBI_HTTP_METHOD_POST, NULL, "{\"afId\":\"af-1\",\"subscription\":{" SESSION_ID "," SUBSC_EVENTS ",\"notifyUri\":\"" AF_URI "\"}}");
    s_ans(404, NULL, "{\"status\":404,\"cause\":\"UNKNOWN_MBS_SESSION\"}");
    CHECK_INT(404, sent.status);
    CHECK_STR("MBS_SESSION_CONTEXT_NOT_FOUND", sent.cause ? sent.cause : rows_json_string(sent.body, "cause"));
    CHECK(session_error_listed(sent.status, rows_json_string(sent.body, "cause")));
    reset();
}

/*
 * TS 29.522 V19.7.0 Table 5.20.2.7.3.2-2: “MbsPpData | M | 1 | Represents the updated Individual MBS Parameters Provisioning resource representation.”
 * The PUT on an Individual MBS Parameters Provisioning resource takes the MbsPpData as its body, and the body is mandatory: a PUT
 * without it, or without the afId of the MbsPpData, is refused with 400 and nothing goes to the UDM; with the MbsPpData the update
 * is provisioned at the UDM.
 */
static void test_3edf290502ef_the_put_on_the_provisioning_takes_the_mbs_pp_data(void)
{
    nef_res_t *res = NULL;
    const char *auth = "{\"extGroupId\":\"extgroupid-g1@example.com\",\"mbsSessionIdList\":{\"5mbsSessionIds\":[{\"tmgi\":" TMGI "}]}}";
    char *body = ogs_msprintf("{\"afId\":\"af-1\",\"mbsSessAuthData\":%s}", auth), *update = NULL;

    reset();
    rows_clear_out();
    pp_req(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    res = out.res;
    CHECK(res != NULL);
    rows_producer_answers_last(nef_pp_handle_response, 204, NULL, NULL);
    CHECK_INT(201, sent.status);
    rows_clear();
    rows_clear_out();

    pp_req(OGS_SBI_HTTP_METHOD_PUT, res ? res->res_id : "x", NULL);
    CHECK_INT(400, sent.status);
    CHECK_INT(0, out.requests);
    pp_req(OGS_SBI_HTTP_METHOD_PUT, res ? res->res_id : "x", "{\"mbsSessAuthData\":" "{}}");
    CHECK_INT(400, sent.status);
    CHECK_INT(0, out.requests);
    pp_req(OGS_SBI_HTTP_METHOD_PUT, res ? res->res_id : "x", "\"MbsPpData\"");
    CHECK_INT(400, sent.status);
    CHECK_INT(0, out.requests);

    /* with the MbsPpData (here for another session of the group) the update goes to the UDM */
    rows_clear();
    update = ogs_msprintf("{\"afId\":\"af-1\",\"mbsSessAuthData\":{\"extGroupId\":\"extgroupid-g1@example.com\","
            "\"mbsSessionIdList\":{\"5mbsSessionIds\":[{\"tmgi\":{\"mbsServiceId\":\"000002\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}]}}}");
    pp_req(OGS_SBI_HTTP_METHOD_PUT, res ? res->res_id : "x", update);
    CHECK_INT(1, out.requests);
    CHECK_INT(0, sent.answers);
    rows_producer_answers_last(nef_pp_handle_response, 204, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_JSON(update, sent.body);
    ogs_free(update);
    ogs_free(body);
    reset();
}

int main(void)
{
    if (rows_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NEF context\n");
        return 2;
    }

    test_2d028d734fab_3e78ffc46c05_the_features_of_the_creation_request_are_answered_with_the_common_ones();
    test_c04ae077e98c_the_mbs_session_is_mandatory_in_the_creation_request();
    test_dd5752080547_the_subscription_is_mandatory_in_the_status_subscription_request();
    test_770bea38ad82_the_created_subscription_is_answered_with_its_identifier();
    test_6bf17fb8a692_the_session_api_adds_no_protocol_error_of_its_own();
    test_3edf290502ef_the_put_on_the_provisioning_takes_the_mbs_pp_data();

    rows_teardown();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
