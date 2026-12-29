/*
 * Unit test of the Nnef_MBSSession API of the NEF (TS 29.522 V19.7.0, clauses 4.4.29.3 and 5.20), by its entry points: the request of
 * the AF goes to nef_session_handle_request(), the answers of the PCF, the BSF, the MB-SMF (TMGI allocation and MBS session) to
 * nef_session_handle_response(), the status notification of the MB-SMF to nef_session_handle_notification(); what the NEF asks of
 * the PCF, the BSF and the MB-SMF, what it answers the AF and what it posts to the notification URI of the AF is what the test reads.
 * Self-contained (its own main, the harness of nef-rows-harness.c): `meson test nef-rows-session`.
 *
 * Cases of board 84 (function NEF, cards 649, 845, 463 and 847): 26f5f83298ca, 2757c28bb227, 346e2d486351, 59f7c7c3bf64,
 * 6d223a16a82c (no test: the NEF does not retrieve the context at the PCF), 7debc6d233c1, d4346ead842c, 03d6824f136d, 09e4be7355cd,
 * 2a834d1fffa1, 2c1a7ac00340, 2c216e0eecd9, 3b33d851cc1e, 47e57498435a, 50248ff8b7ec, 59ef37bef95c, 5c94a4a4e6f6, 63f6979fb23a,
 * 662903c0caf3, 7394e3ee48ce, 754972f2bf93, 803b1102745b, 822883ab03a0, 8516c308811d, 8cf3c0c9f43c, 949c4f0c0412, 94e36f8e06f2,
 * a01c392d4d64, a4de631097a2, a97b06c33a16, a9a826f92c8c, b2d624d3931e, b2d8eb8409b0, c3c48420cd2e, c69b4d0496b6, c72bc0256457,
 * db0be086c147, e5e578de90ec, f087fe965549, f1cea8d69269, f4c2e4fed128, fd59ec1a9ec9, dc76067fa5e6, 5f50ee9059e5, 0052e0874b08,
 * 2f35d11b545a, 300b34c799ce and 7cc74584e10a.
 */

#include "nef-rows-harness.h"
#include "nnef-session.h"

#define SESS NEF_API_NAME_MBS_SESSION
#define SESSIONS NEF_RESOURCE_NAME_MBS_SESSIONS
#define SUBSCS NEF_RESOURCE_NAME_MBS_SESSION_SUBSCS

#define AF_URI "http://127.77.0.98:9/n"
#define MBSMF_LOC "http://mbsmf.test/nmbsmf-mbssession/v1/mbs-sessions/s-1"
#define MBSMF_SUB_LOC "http://mbsmf.test/nmbsmf-mbssession/v1/mbs-sessions/subscriptions/sub-1"
#define PCF_LOC "http://pcf.test/npcf-mbspolicyauth/v1/contexts/ctx-1"
#define NEF_SESSIONS_URI "http://nef.test/3gpp-mbs-session/v1/mbs-sessions/"
#define PCF_NF_ID "11111111-2222-3333-4444-555555555555"

#define TMGI "{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}"
#define SESSION_ID "\"mbsSessionId\":{\"tmgi\":" TMGI "}"
#define SERV_INFO "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1}},\"mbsSessionAmbr\":\"1 Mbps\"}"
#define SERV_INFO_2 "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1}},\"mbsSessionAmbr\":\"2 Mbps\"}"
#define SUBSC_EVENTS "\"eventList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}]"

/* The creation request of a broadcast session of the AF with the attributes \p extra (a list that starts with a comma, or none) */
#define AF_CREATE(extra) "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID extra "}}"
#define MBSMF_ANSWER(extra) "{\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID extra "}}"

static void s_req(const char *method, const char *seg1, const char *seg2, const char *body)
{
    rows_af_request(nef_session_handle_request, SESS, method, SESSIONS, seg1, seg2, body);
}

static void s_ans(int status, const char *location, const char *body)
{
    rows_producer_answers_last(nef_session_handle_response, status, location, body);
}

static void s_reset(void)
{
    rows_clear();
    rows_af_clear();
    nef_res_remove_all();
    nef_self()->mbs_policy_authorization = false;
    nef_self()->mbs_pcf_binding_lookup = false;
}

/* The text of the member \p b of the member \p a of the JSON \p text (the one of \p a when \p b is NULL), in a buffer until the next call */
static const char *jget(const char *text, const char *a, const char *b)
{
    static char buffer[2048];
    cJSON *doc = text ? cJSON_Parse(text) : NULL, *item = cJSON_GetObjectItemCaseSensitive(doc, a);
    char *printed = NULL;
    const char *value = NULL;

    if (b)
        item = cJSON_GetObjectItemCaseSensitive(item, b);
    if (item) {
        printed = cJSON_PrintUnformatted(item);
        snprintf(buffer, sizeof(buffer), "%s", printed);
        cJSON_free(printed);
        value = buffer;
    }
    cJSON_Delete(doc);

    return value;
}

/* A session created without the PCF; the AF has its answer */
static nef_res_t *create_direct(const char *af_body, const char *answer)
{
    nef_res_t *res = NULL;

    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, af_body);
    res = out.res;
    s_ans(201, MBSMF_LOC, answer);

    return res;
}

/* A session created with the PCF (the NEF is set to authorize the MBS service information): PCF context ctx-1, MB-SMF session s-1 */
static nef_res_t *create_with_pcf(void)
{
    nef_res_t *res = NULL;

    nef_self()->mbs_policy_authorization = true;
    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO));
    res = out.res;
    s_ans(201, PCF_LOC, "{" SESSION_ID ",\"mbsServInfo\":" SERV_INFO "}");
    s_ans(201, MBSMF_LOC, MBSMF_ANSWER(""));

    return res;
}

/* ---------------------------------------------------------------- the creation: the AF request */

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “The "mbsSession" attribute shall be encoded using the MbsSession data structure that shall contain”
 * The MbsSession of the request has the service type, which is required, and the session identifier or the TMGI allocation
 * request (the MBS session identifier, if available): what the AF gave goes to the MB-SMF; without them the request is refused.
 */
static void test_a4de631097a2_the_service_type_is_required_and_goes_to_the_mbsmf(void)
{
    s_reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{\"afId\":\"af-1\",\"mbsSession\":{" SESSION_ID "}}");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_STR("mbsSession.serviceType", sent.detail);
    CHECK_INT(0, out.requests);

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(""));
    CHECK_INT(1, out.requests);
    CHECK_STR("\"BROADCAST\"", jget(out.body, "mbsSession", "serviceType"));
    s_reset();
}

static void test_a9a826f92c8c_the_session_identifier_goes_to_the_mbsmf(void)
{
    s_reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(""));
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, out.method);
    CHECK_JSON(TMGI, jget(out.body, "mbsSession", "mbsSessionId") ? jget(jget(out.body, "mbsSession", "mbsSessionId"), "tmgi", NULL) :
            NULL);

    /* neither an identifier nor the request to allocate one: refused */
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"}}");
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_INT(0, out.requests);
    s_reset();
}

static void test_a01c392d4d64_the_tmgi_allocation_request_goes_to_the_mbsmf(void)
{
    s_reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL,
            "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,\"locationDependent\":true}}");
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR("true", jget(out.body, "mbsSession", "tmgiAllocReq"));
    CHECK_STR("true", jget(out.body, "mbsSession", "locationDependent"));
    CHECK_STR("\"BROADCAST\"", jget(out.body, "mbsSession", "serviceType"));
    s_reset();
}

static void test_b2d624d3931e_the_location_dependent_indication_goes_to_the_mbsmf_and_selects_the_bsf_lookup(void)
{
    s_reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"locationDependent\":true"));
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR("true", jget(out.body, "mbsSession", "locationDependent"));

    /* with the lookup set and the service information to authorize, the BSF is asked first, but only for a location dependent MBS */
    nef_self()->mbs_policy_authorization = true;
    nef_self()->mbs_pcf_binding_lookup = true;
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO ",\"locationDependent\":true"));
    CHECK_STR("nbsf-management", out.service_name);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO));
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “- for a multicast or a broadcast MBS session”
 * The termination time of the MBS session is an attribute of the MbsSession the AF may give; it goes to the MB-SMF as the AF gave it.
 */
static void test_59ef37bef95c_the_termination_time_goes_to_the_mbsmf(void)
{
    s_reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"terminationTime\":\"2030-01-01T11:00:00Z\""));
    CHECK_INT(1, out.requests);
    CHECK_STR("\"2030-01-01T11:00:00Z\"", jget(out.body, "mbsSession", "terminationTime"));
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “- for a multicast or a broadcast MBS session”
 * The activation time and the start time of the MBS session are attributes of the MbsSession the AF may give; they go to the
 * MB-SMF as the AF gave them.
 */
static void test_8516c308811d_the_activation_time_goes_to_the_mbsmf(void)
{
    s_reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"activationTime\":\"2030-01-01T10:00:00Z\",\"startTime\":\"2030-01-01T10:00:00Z\""));
    CHECK_INT(1, out.requests);
    CHECK_STR("\"2030-01-01T10:00:00Z\"", jget(out.body, "mbsSession", "activationTime"));
    CHECK_STR("\"2030-01-01T10:00:00Z\"", jget(out.body, "mbsSession", "startTime"));
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “- for a multicast or a broadcast MBS session”
 * The ingress transport address request indication is an attribute of the MbsSession the AF may give (named ingressAddrReq in the
 * text of TS 29.522, ingressTunAddrReq in the data type of TS 29.571); it goes to the MB-SMF as the AF gave it.
 */
static void test_5c94a4a4e6f6_the_ingress_address_request_goes_to_the_mbsmf(void)
{
    s_reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"ingressTunAddrReq\":true,\"ingressAddrReq\":true"));
    CHECK_INT(1, out.requests);
    CHECK_STR("true", jget(out.body, "mbsSession", "ingressTunAddrReq"));
    CHECK_STR("true", jget(out.body, "mbsSession", "ingressAddrReq"));
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “- within the "activityStatus" attribute, the MBS session activity status (i.e.”
 * The activity status and the any UE indication of a multicast MBS session are attributes of the MbsSession the AF may give; they
 * go to the MB-SMF as the AF gave them.
 */
static void test_c69b4d0496b6_the_activity_status_and_the_any_ue_indication_go_to_the_mbsmf(void)
{
    s_reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL,
            "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"mbsSessionId\":{\"ssm\":{\"destIpAddr\":"
            "{\"ipv4Addr\":\"232.1.1.1\"}}},\"activityStatus\":\"INACTIVE\",\"anyUeInd\":true}}");
    CHECK_INT(1, out.requests);
    CHECK_STR("\"INACTIVE\"", jget(out.body, "mbsSession", "activityStatus"));
    CHECK_STR("true", jget(out.body, "mbsSession", "anyUeInd"));
    CHECK_STR("\"MULTICAST\"", jget(out.body, "mbsSession", "serviceType"));
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “- within the "nrRedCapUeInfo" attribute, the NR RedCap UE Information.”
 * The NR RedCap UE information of a broadcast MBS session goes to the MB-SMF when the 5MBS2 feature was negotiated with the AF,
 * together with the feature of the MB-SMF API that carries it, and is not passed on when it was not.
 */
static void test_dc76067fa5e6_the_redcap_information_goes_to_the_mbsmf_only_with_the_5mbs2_feature(void)
{
    s_reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL,
            "{\"afId\":\"af-1\",\"suppFeat\":\"1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID
            ",\"nrRedCapUeInfo\":\"NR_REDCAP_UE_ONLY\"}}");
    CHECK_STR("\"NR_REDCAP_UE_ONLY\"", jget(out.body, "mbsSession", "nrRedCapUeInfo"));
    CHECK_STR("\"2\"", jget(out.body, "supportedFeatures", NULL));

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL,
            "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID
            ",\"nrRedCapUeInfo\":\"NR_REDCAP_UE_ONLY\"}}");
    CHECK(jget(out.body, "mbsSession", "nrRedCapUeInfo") == NULL);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “- for a multicast or a broadcast MBS session”
 * The AF may ask for the creation of a subscription to the MBS session status events within the 'mbsSessionSubsc' attribute:
 * the events and the notification URI are required, and the notification URI that goes to the MB-SMF is the one of the NEF.
 */
static void test_3b33d851cc1e_the_subscription_of_the_creation_request_needs_the_events_and_the_uri(void)
{
    s_reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsSessionSubsc\":{\"notifyUri\":\"" AF_URI "\"}"));
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_STR("mbsSession.mbsSessionSubsc.eventList", sent.detail);
    CHECK_INT(0, out.requests);

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsSessionSubsc\":{" SUBSC_EVENTS "}"));
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    CHECK_STR("mbsSession.mbsSessionSubsc.notifyUri", sent.detail);
    CHECK_INT(0, out.requests);

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsSessionSubsc\":{" SUBSC_EVENTS ",\"notifyUri\":\"" AF_URI "\"}"));
    CHECK_INT(1, out.requests);
    CHECK(jget(jget(out.body, "mbsSession", "mbsSessionSubsc"), "notifyUri", NULL) != NULL);
    CHECK_LACKS(out.body, AF_URI);
    CHECK_HAS(out.body, "/nnef-callback/v1/mbs-session-status-notify/");
    s_reset();
}

/* ---------------------------------------------------------------- the creation: the steps with the PCF, the BSF and the MB-SMF */

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “At the reception of this HTTP POST request for MBS session creation”
 * The NEF may decide to interact with the PCF for the policy authorization of the MBS service information: it does when it is set to
 * and the AF gave service information; otherwise the MB-SMF is asked at once.
 */
static void test_94e36f8e06f2_the_nef_interacts_with_the_pcf_only_when_it_decides_to(void)
{
    s_reset();
    /* not set to: the MB-SMF is asked, whatever the AF gave */
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO));
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);

    /* set to, but the AF gave no service information to authorize */
    nef_self()->mbs_policy_authorization = true;
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(""));
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);

    /* set to, with service information: the PCF first */
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO));
    CHECK_INT(1, out.requests);
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    s_reset();
}

/*
 * TS 29.537 V19.3.0 clause 6.1.3.2.3.1: “This method enables an NF service consumer (e.g.”
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “At the reception of this HTTP POST request for MBS session creation”
 * The NEF requests the creation of an MBS Application Session Context at the PCF, a POST on the contexts of the
 * Npcf_MBSPolicyAuthorization API, with the MBS session identifier, the MBS service information, the DNN and the S-NSSAI of the AF.
 */
static void test_03d6824f136d_the_nef_creates_the_application_session_context_at_the_pcf(void)
{
    nef_res_t *res = NULL;

    s_reset();
    nef_self()->mbs_policy_authorization = true;
    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL,
            AF_CREATE(",\"mbsServInfo\":" SERV_INFO ",\"dnn\":\"internet\",\"snssai\":{\"sst\":1}"));
    res = out.res;
    CHECK_INT(1, out.requests);
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, out.method);
    CHECK_STR("contexts", out.res0);
    CHECK(out.res1 == NULL);
    CHECK_JSON(TMGI, jget(jget(out.body, "mbsSessionId", NULL), "tmgi", NULL));
    CHECK_JSON(SERV_INFO, jget(out.body, "mbsServInfo", NULL));
    CHECK_STR("\"internet\"", jget(out.body, "dnn", NULL));
    CHECK_STR("{\"sst\":1}", jget(out.body, "snssai", NULL));
    CHECK_INT(0, sent.answers);

    /* the PCF authorized: the context is the one the NEF keeps for the session, and the MB-SMF is asked next */
    s_ans(201, PCF_LOC, "{" SESSION_ID ",\"mbsServInfo\":" SERV_INFO "}");
    CHECK_INT(2, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK(res && res->pcf_uri && !strcmp(res->pcf_uri, PCF_LOC));
    s_reset();
}

int main(void)
{
    if (rows_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NEF context\n");
        return 2;
    }

    test_a4de631097a2_the_service_type_is_required_and_goes_to_the_mbsmf();
    test_a9a826f92c8c_the_session_identifier_goes_to_the_mbsmf();
    test_a01c392d4d64_the_tmgi_allocation_request_goes_to_the_mbsmf();
    test_b2d624d3931e_the_location_dependent_indication_goes_to_the_mbsmf_and_selects_the_bsf_lookup();
    test_59ef37bef95c_the_termination_time_goes_to_the_mbsmf();
    test_8516c308811d_the_activation_time_goes_to_the_mbsmf();
    test_5c94a4a4e6f6_the_ingress_address_request_goes_to_the_mbsmf();
    test_c69b4d0496b6_the_activity_status_and_the_any_ue_indication_go_to_the_mbsmf();
    test_dc76067fa5e6_the_redcap_information_goes_to_the_mbsmf_only_with_the_5mbs2_feature();
    test_3b33d851cc1e_the_subscription_of_the_creation_request_needs_the_events_and_the_uri();

    test_94e36f8e06f2_the_nef_interacts_with_the_pcf_only_when_it_decides_to();
    test_03d6824f136d_the_nef_creates_the_application_session_context_at_the_pcf();





    rows_teardown();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
