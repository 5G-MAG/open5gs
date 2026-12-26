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
static void test_3b33d851cc1e_1ab6e110522a_the_subscription_of_the_creation_request_needs_the_events_and_the_uri(void)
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
static void test_03d6824f136d_1ab6e110522a_28fe219f522c_the_nef_creates_the_application_session_context_at_the_pcf(void)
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

static void test_d4346ead842c_the_creation_of_the_context_is_a_post_on_the_contexts_of_the_pcf(void)
{
    s_reset();
    nef_self()->mbs_policy_authorization = true;
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO));
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, out.method);
    CHECK_STR("contexts", out.res0);
    CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, out.content_type);
    CHECK_HAS(out.body, "\"mbsServInfo\"");
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “At the reception of this HTTP POST request for MBS session creation”
 * When the NEF interacts with the PCF and received no MBS session identifier, or a TMGI allocation request, it requests the TMGI
 * allocation to the MB-SMF with the Nmbsmf_TMGI API before it asks the PCF, and the PCF is asked for the session with that TMGI.
 */
static void test_47e57498435a_the_nef_allocates_the_tmgi_at_the_mbsmf_before_it_asks_the_pcf(void)
{
    s_reset();
    nef_self()->mbs_policy_authorization = true;
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL,
            "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,\"mbsServInfo\":" SERV_INFO "}}");
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-tmgi", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, out.method);
    CHECK_HAS(out.body, "\"tmgiNumber\":1");

    s_ans(200, NULL, "{\"tmgiList\":[" TMGI "],\"expirationTime\":\"2030-01-01T00:00:00Z\"}");
    CHECK_INT(2, out.requests);
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    CHECK_JSON(TMGI, jget(jget(out.body, "mbsSessionId", NULL), "tmgi", NULL));

    /* an identifier without a request to allocate one needs no allocation */
    s_reset();
    nef_self()->mbs_policy_authorization = true;
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO));
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “Upon reception of a successful response from the MB-SMF and successful MBS session creation at the NEF, the NEF shall return a Nnef_MBSSession_Create response”
 * The creation response has the allocated TMGI within the "tmgi" attribute of the MbsSession when the request asked for the
 * allocation.
 */
static void test_f4c2e4fed128_the_created_session_has_the_tmgi_that_was_allocated(void)
{
    s_reset();
    nef_self()->mbs_policy_authorization = true;
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL,
            "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,\"mbsServInfo\":" SERV_INFO "}}");
    s_ans(200, NULL, "{\"tmgiList\":[" TMGI "],\"expirationTime\":\"2030-01-01T00:00:00Z\"}");
    s_ans(201, PCF_LOC, "{" SESSION_ID ",\"mbsServInfo\":" SERV_INFO "}");
    s_ans(201, MBSMF_LOC, "{\"mbsSession\":{\"serviceType\":\"BROADCAST\"}}");
    CHECK_INT(201, sent.status);
    CHECK_JSON(TMGI, jget(jget(sent.body, "mbsSession", NULL), "tmgi", NULL));
    CHECK_STR("\"2030-01-01T00:00:00Z\"", jget(jget(sent.body, "mbsSession", NULL), "expirationTime", NULL));
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “At the reception of this HTTP POST request for MBS session creation”
 * For a session of a location dependent MBS the NEF asks the BSF for the PCF that already serves the sessions of that MBS, by the
 * MBS session identifier, and uses the PCF that the BSF names for the policy authorization.
 */
static void test_50248ff8b7ec_the_nef_uses_the_pcf_that_the_bsf_names(void)
{
    s_reset();
    nef_self()->mbs_policy_authorization = true;
    nef_self()->mbs_pcf_binding_lookup = true;
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO ",\"locationDependent\":true"));
    CHECK_INT(1, out.requests);
    CHECK_STR("nbsf-management", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_GET, out.method);
    CHECK_STR("pcf-mbs-bindings", out.res0);
    CHECK_HAS(out.query, "mbs-session-id=");

    s_ans(200, NULL, "[{\"pcfId\":\"" PCF_NF_ID "\",\"bindLevel\":\"NF_INSTANCE\"}]");
    CHECK_INT(2, out.requests);
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    CHECK_STR(PCF_NF_ID, out.target_nf);
    CHECK_HAS(out.routing_binding, "nfinst=" PCF_NF_ID);

    /* the context of the session is later asked of that PCF only */
    s_ans(201, PCF_LOC, "{" SESSION_ID ",\"mbsServInfo\":" SERV_INFO "}");
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    s_reset();
}

/*
 * The PCF may give a Binding Indication in its answers: the NEF uses it, instead of what the BSF said, for the later requests to the PCF
 * (the modification and the deletion of the context); the first Binding Indication of the header is the one, and it needs the entity
 * that its level is about.
 *
 * TS 29.513 V19.7.0 clause 8.6.2.2: “For an ongoing NF service session, the PCF may provide SBA Binding Indication to the NF (see clause 6.3.1.0 of 3GPP TS 23.501 [2]). This SBA Binding Indication shall then be used instead of any PCF information received from the BSF.”
 * TS 29.500 V19.7.1 clause 5.2.3.2.6: “This header contains a comma-delimited list of Binding Indications from an HTTP server for storage and subsequent use by an HTTP client (see clause 6.12).”
 */
static void test_936d728d6b_the_binding_indication_of_the_pcf_replaces_the_one_of_the_bsf(void)
{
    nef_res_t *res = NULL;

    s_reset();
    nef_self()->mbs_policy_authorization = true;
    nef_self()->mbs_pcf_binding_lookup = true;
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO ",\"locationDependent\":true"));
    res = out.res;
    s_ans(200, NULL, "[{\"pcfId\":\"" PCF_NF_ID "\",\"pcfSetId\":\"set1.pcfset.5gc.mnc070.mcc999\",\"bindLevel\":\"NF_INSTANCE\"}]");
    CHECK_STR("bl=nf-instance; nfinst=" PCF_NF_ID "; nfset=set1.pcfset.5gc.mnc070.mcc999", out.routing_binding);

    /* the PCF creates the context and gives its binding: the first indication of the header, with the entities of its level only */
    rows_answer_binding = "bl=nf-set;nfset=set1.pcfset.5gc.mnc070.mcc999;recoverytime=\"Tue, 04 Feb 2020 08:49:37 GMT\"; "
            "nfinst=" PCF_NF_ID ";group=true,bl=nf-set; nfset=other";
    s_ans(201, PCF_LOC, "{" SESSION_ID ",\"mbsServInfo\":" SERV_INFO "}");
    rows_answer_binding = NULL;
    s_ans(201, MBSMF_LOC, MBSMF_ANSWER(""));
    CHECK(res && res->pcf_binding != NULL);
    if (res && res->pcf_binding)
        CHECK_STR("bl=nf-set; nfset=set1.pcfset.5gc.mnc070.mcc999; nfinst=" PCF_NF_ID, res->pcf_binding);

    /* a modification: the request to the PCF has it, and the answer has another one */
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, "[{\"op\":\"replace\",\"path\":\"/mbsServInfo\",\"value\":" SERV_INFO_2 "}]");
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    CHECK_STR("bl=nf-set; nfset=set1.pcfset.5gc.mnc070.mcc999; nfinst=" PCF_NF_ID, out.routing_binding);
    rows_answer_binding = "bl=nf-set; nfset=set2";
    s_ans(200, NULL, "{}");
    rows_answer_binding = NULL;
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    s_ans(204, NULL, NULL);

    /* the deletion: the context at the PCF is deleted with the last binding */
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_DELETE, res->res_id, NULL, NULL);
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("bl=nf-set; nfset=set2", out.routing_binding);
    s_reset();

    /* an indication that is not about an entity, or that does not start with the level, is not taken */
    nef_self()->mbs_policy_authorization = true;
    nef_self()->mbs_pcf_binding_lookup = true;
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO ",\"locationDependent\":true"));
    res = out.res;
    s_ans(200, NULL, "[{\"pcfId\":\"" PCF_NF_ID "\",\"bindLevel\":\"NF_INSTANCE\"}]");
    rows_answer_binding = "bl=nf-set";
    s_ans(201, PCF_LOC, "{" SESSION_ID ",\"mbsServInfo\":" SERV_INFO "}");
    rows_answer_binding = NULL;
    s_ans(201, MBSMF_LOC, MBSMF_ANSWER(""));
    CHECK(res && res->pcf_binding != NULL);
    if (res && res->pcf_binding)
        CHECK_STR("bl=nf-instance; nfinst=" PCF_NF_ID, res->pcf_binding);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “At the reception of this HTTP POST request for MBS session creation”
 * Without a PCF that already serves the sessions of the MBS, or without the BSF (lookup not set, no PCF named, no answer of the
 * BSF), the PCF is the instance the NRF discovery selects: the request names no instance.
 */
static void test_a97b06c33a16_the_pcf_is_discovered_at_the_nrf_when_the_bsf_names_none(void)
{
    nef_res_t *res = NULL;

    s_reset();
    nef_self()->mbs_policy_authorization = true;
    /* the lookup is not set */
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO ",\"locationDependent\":true"));
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    CHECK(out.target_nf == NULL);

    /* the BSF names none */
    nef_self()->mbs_pcf_binding_lookup = true;
    rows_clear();
    nef_res_remove_all();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO ",\"locationDependent\":true"));
    CHECK_STR("nbsf-management", out.service_name);
    s_ans(200, NULL, "[]");
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    CHECK(out.target_nf == NULL);

    /* the BSF does not answer */
    rows_clear();
    nef_res_remove_all();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO ",\"locationDependent\":true"));
    res = out.res;
    CHECK_STR("nbsf-management", out.service_name);
    CHECK(res && nef_session_request_timeout(res, rows_stream()));
    CHECK_INT(2, out.requests);
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    CHECK(out.target_nf == NULL);
    s_reset();
}

/*
 * TS 29.513 V19.7.0 clause 8.6.2.1: “The AF/NEF/MBSF performs discovery and selection of the PCF for an MBS session.”
 * TS 29.513 V19.7.0 clause 8.6.2.1: “The AF/NEF/MBSF selects a PCF instance based on the available PCF instances (obtained from the NRF or locally configured in the NEF/MBSF) and depending on operator's policies.”
 * The NEF discovers and selects the PCF instance for an MBS session: the one the BSF names where the MBS is location dependent and
 * a PCF serves it already, otherwise one of the NRF discovery of the service npcf-mbspolicyauth.
 */
static void test_2757c28bb227_the_nef_selects_the_pcf_by_the_bsf_or_the_nrf(void)
{
    s_reset();
    nef_self()->mbs_policy_authorization = true;
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO));
    CHECK(out.service == OpenAPI_service_name_npcf_mbspolicyauth);
    CHECK(out.target_nf == NULL);

    nef_self()->mbs_pcf_binding_lookup = true;
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO ",\"locationDependent\":true"));
    CHECK(out.service == OpenAPI_service_name_nbsf_management);
    s_ans(200, NULL, "[{\"pcfId\":\"" PCF_NF_ID "\",\"bindLevel\":\"NF_INSTANCE\"}]");
    CHECK(out.service == OpenAPI_service_name_npcf_mbspolicyauth);
    CHECK_STR(PCF_NF_ID, out.target_nf);
    s_reset();
}

static void test_59f7c7c3bf64_the_pcf_instance_is_selected_among_those_of_the_nrf(void)
{
    s_reset();
    nef_self()->mbs_policy_authorization = true;
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO));
    CHECK_INT(1, out.requests);
    CHECK(out.service == OpenAPI_service_name_npcf_mbspolicyauth);
    /* a discovery without a named instance: the NRF returns the PCF instances and the selection is made among them */
    CHECK(out.target_nf == NULL);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “At the reception of this HTTP POST request for MBS session creation”
 * With the authorization of the PCF successful, or when the NEF does not interact with the PCF, the NEF requests the creation of the
 * MBS session at the MB-SMF with the Nmbsmf_MBSSession API; the AF's identifier is not part of that request, and what the PCF
 * returned is.
 */
static void test_7394e3ee48ce_0e96c5e703a4_the_nef_creates_the_session_at_the_mbsmf(void)
{
    s_reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(""));
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, out.method);
    CHECK_STR("mbs-sessions", out.res0);
    CHECK(out.res1 == NULL);
    CHECK(jget(out.body, "afId", NULL) == NULL);
    CHECK_STR("\"BROADCAST\"", jget(out.body, "mbsSession", "serviceType"));

    s_reset();
    nef_self()->mbs_policy_authorization = true;
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO));
    s_ans(201, PCF_LOC, "{" SESSION_ID ",\"mbsServInfo\":" SERV_INFO ",\"areaSessPolId\":7,\"contactPcfInd\":true}");
    CHECK_INT(2, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR("7", jget(out.body, "mbsSession", "areaSessionPolicyId"));
    CHECK_STR("true", jget(out.body, "mbsSession", "contactPcfInd"));
    s_reset();
}

/* ---------------------------------------------------------------- the creation: the answer to the AF */

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “Upon reception of a successful response from the MB-SMF and successful MBS session creation at the NEF, the NEF shall return a Nnef_MBSSession_Create response”
 * After the MB-SMF has created the session the NEF answers 201 with the Location of the Individual MBS Session resource it created
 * and the MbsSessionCreateRsp with the mbsSession; the AF is not answered before.
 */
static void test_2c216e0eecd9_ed8aea406f09_23dfb5caa57c_04774065c1db_a8849aaf00bf_1dcd175ce298_the_creation_is_answered_201_with_the_location_and_the_session(void)
{
    nef_res_t *res = NULL;
    char *location = NULL;

    s_reset();
    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(""));
    res = out.res;
    CHECK_INT(0, sent.answers);
    s_ans(201, MBSMF_LOC, MBSMF_ANSWER(""));
    CHECK_INT(1, sent.answers);
    CHECK_INT(201, sent.status);
    location = res ? ogs_msprintf(NEF_SESSIONS_URI "%s", res->res_id) : NULL;
    CHECK_STR(location ? location : "", sent.location);
    CHECK_STR("\"BROADCAST\"", jget(sent.body, "mbsSession", "serviceType"));
    CHECK(res && res->producer_uri && !strcmp(res->producer_uri, MBSMF_LOC));
    if (location)
        ogs_free(location);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “Upon reception of a successful response from the MB-SMF and successful MBS session creation at the NEF, the NEF shall return a Nnef_MBSSession_Create response”
 * The created session returned to the AF has the area session ID the MB-SMF assigned, within the 'areaSessionId' attribute, for a
 * location dependent MBS.
 */
static void test_803b1102745b_the_area_session_id_of_the_mbsmf_is_in_the_created_session(void)
{
    s_reset();
    create_direct(AF_CREATE(",\"locationDependent\":true"), MBSMF_ANSWER(",\"locationDependent\":true,\"areaSessionId\":5"));
    CHECK_INT(201, sent.status);
    CHECK_STR("5", jget(sent.body, "mbsSession", "areaSessionId"));
    CHECK_STR("true", jget(sent.body, "mbsSession", "locationDependent"));
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “Upon reception of a successful response from the MB-SMF and successful MBS session creation at the NEF, the NEF shall return a Nnef_MBSSession_Create response”
 * The created session returned to the AF has the ingress MB-UPF tunnel information within the 'ingressTunAddr' attribute where
 * unicast transport is used over N6mb/Nmb9.
 */
static void test_f1cea8d69269_the_ingress_tunnel_address_of_the_mbsmf_is_in_the_created_session(void)
{
    s_reset();
    create_direct(AF_CREATE(",\"ingressTunAddrReq\":true"),
            MBSMF_ANSWER(",\"ingressTunAddr\":[{\"ipv4Addr\":\"192.0.2.1\",\"portNumber\":5000}]"));
    CHECK_INT(201, sent.status);
    CHECK_JSON("[{\"ipv4Addr\":\"192.0.2.1\",\"portNumber\":5000}]", jget(sent.body, "mbsSession", "ingressTunAddr"));
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “Upon reception of a successful response from the MB-SMF and successful MBS session creation at the NEF, the NEF shall return a Nnef_MBSSession_Create response”
 * The creation response has the list of the MBS session status event reports within the "eventList" attribute, if available: the
 * list the MB-SMF returned, and none where it returned none.
 */
static void test_822883ab03a0_724535cf35c5_the_event_list_of_the_mbsmf_is_in_the_creation_response(void)
{
    s_reset();
    create_direct(AF_CREATE(""), "{\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID "},\"eventList\":{\"eventReportList\":"
            "[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\",\"broadcastDelStatus\":\"STARTED\"}]}}");
    CHECK_INT(201, sent.status);
    CHECK_JSON("{\"eventReportList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\",\"broadcastDelStatus\":\"STARTED\"}]}",
            jget(sent.body, "eventList", NULL));

    s_reset();
    create_direct(AF_CREATE(""), MBSMF_ANSWER(""));
    CHECK_INT(201, sent.status);
    CHECK(jget(sent.body, "eventList", NULL) == NULL);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “Upon reception of a successful response from the MB-SMF and successful MBS session creation at the NEF, the NEF shall return a Nnef_MBSSession_Create response”
 * With the ReducedMbsServArea feature supported and the service area reduced by the MB-SMF, the reduced MBS service area is within
 * the 'redMbsServArea' or the 'extRedMbsServArea' attribute of the created session; an AF that did not negotiate the feature is not
 * told.
 */
#define REDUCED_AREA ",\"redMbsServArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}"

static void test_8cf3c0c9f43c_1b6464712a2a_the_reduced_area_is_in_the_creation_response_with_the_feature(void)
{
    s_reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL,
            "{\"afId\":\"af-1\",\"suppFeat\":\"2\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID "}}");
    s_ans(201, MBSMF_LOC, MBSMF_ANSWER("") );
    CHECK_INT(201, sent.status);
    CHECK_STR("\"2\"", jget(sent.body, "suppFeat", NULL));
    s_reset();

    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL,
            "{\"afId\":\"af-1\",\"suppFeat\":\"2\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID "}}");
    s_ans(201, MBSMF_LOC, "{\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID REDUCED_AREA "}}");
    CHECK_INT(201, sent.status);
    CHECK(jget(sent.body, "mbsSession", "redMbsServArea") != NULL);
    CHECK_HAS(jget(sent.body, "mbsSession", "redMbsServArea"), "\"tac\":\"000001\"");
    s_reset();

    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(""));
    s_ans(201, MBSMF_LOC, "{\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID REDUCED_AREA "}}");
    CHECK_INT(201, sent.status);
    CHECK(jget(sent.body, "mbsSession", "redMbsServArea") == NULL);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “If the MBS session creation request contained a request to also create a subscription to MBS session status event(s) within the "mbsSessionSubsc" attribute”
 * When the creation request contains a request for a subscription to the status events, the NEF creates the 'Individual MBS
 * Session Subscription' resource as well and returns a representation of it within the 'mbsSessionSubsc' attribute of the MbsSession,
 * naming the resource of the NEF.
 */
static void test_2a834d1fffa1_057ba3d74606_the_nef_creates_the_subscription_with_the_session(void)
{
    nef_res_t *res = NULL, *sub = NULL;
    char *uri = NULL;

    s_reset();
    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsSessionSubsc\":{" SUBSC_EVENTS ",\"notifyUri\":\"" AF_URI "\"}"));
    res = out.res;
    s_ans(201, MBSMF_LOC, MBSMF_ANSWER(",\"mbsSessionSubsc\":{" SUBSC_EVENTS ",\"mbsSessionSubscUri\":\"" MBSMF_SUB_LOC "\"}"));
    CHECK_INT(201, sent.status);
    sub = res && res->link_id ? nef_res_find_by_id(res->link_id) : NULL;
    CHECK(sub != NULL);
    uri = sub ? ogs_msprintf(NEF_SESSIONS_URI "subscriptions/%s", sub->res_id) : NULL;
    CHECK_STR(uri ? uri : "", rows_json_string(jget(sent.body, "mbsSession", "mbsSessionSubsc"), "mbsSessionSubscUri"));
    CHECK_STR(sub ? sub->res_id : "", rows_json_string(jget(sent.body, "mbsSession", "mbsSessionSubsc"), "subscriptionId"));
    CHECK_LACKS(sent.body, AF_URI);
    CHECK(sub && sub->producer_uri && !strcmp(sub->producer_uri, MBSMF_SUB_LOC));

    /* the subscription is a resource of the NEF the AF can retrieve */
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_GET, SUBSCS, sub ? sub->res_id : "x", NULL);
    CHECK_INT(200, sent.status);
    CHECK_STR(sub ? sub->res_id : "", rows_json_string(sent.body, "subscriptionId"));
    if (uri)
        ogs_free(uri);
    s_reset();
}

/* ---------------------------------------------------------------- the errors of the creation */

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.3: “On failure or if the NEF receives an error responsefrom the PCF or the MB-SMF, the NEF shall take proper error handling actions, as specified in clause 5.20.7, and respond to the AF with an appropriate error status code.”
 * An error response of the PCF or the MB-SMF is answered to the AF with its status code and its ProblemDetails, where the cause is
 * one the API of the NEF names differently it is the API's, and a session whose creation failed is not kept.
 */
static void test_662903c0caf3_an_error_of_the_pcf_or_the_mbsmf_is_answered_to_the_af(void)
{
    nef_res_t *res = NULL;
    char *id = NULL;

    s_reset();
    nef_self()->mbs_policy_authorization = true;
    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO));
    res = out.res;
    id = res ? ogs_strdup(res->res_id) : NULL;
    s_ans(403, NULL, "{\"status\":403,\"cause\":\"MBS_SERVICE_INFO_NOT_AUTHORIZED\"}");
    CHECK_INT(403, sent.status);
    CHECK_STR("MBS_SERVICE_INFO_NOT_AUTHORIZED", rows_json_string(sent.body, "cause"));
    CHECK(id && nef_res_find(NEF_RES_MBS_SESSION, id) == NULL);
    if (id)
        ogs_free(id);

    s_reset();
    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(""));
    res = out.res;
    id = res ? ogs_strdup(res->res_id) : NULL;
    s_ans(400, NULL, "{\"status\":400,\"cause\":\"FILTER_RESTRICTIONS_NOT_RESPECTED\"}");
    CHECK_INT(400, sent.status);
    CHECK_STR("FILTER_RESTRICTIONS_NOT_OBSERVED", rows_json_string(sent.body, "cause"));
    CHECK(id && nef_res_find(NEF_RES_MBS_SESSION, id) == NULL);
    if (id)
        ogs_free(id);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “On failure or if the NEF receives an error code from the PCF, the NRF or the MB-SMF, the NEF shall take proper error handling actions, as specified in clause 5.20.7, and respond to the AF with an appropriate error status code.”
 * When the MB-SMF refuses the creation after the PCF created the context and the NEF allocated the TMGI, the AF is answered with the
 * error, and what the NEF did before is released: the context at the PCF is deleted and the TMGI is deallocated at the MB-SMF.
 */
static void test_949c4f0c0412_the_failed_creation_releases_the_context_and_the_tmgi(void)
{
    s_reset();
    nef_self()->mbs_policy_authorization = true;
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsServInfo\":" SERV_INFO));
    s_ans(201, PCF_LOC, "{" SESSION_ID ",\"mbsServInfo\":" SERV_INFO "}");
    CHECK_INT(2, out.requests);
    s_ans(500, NULL, "{\"status\":500,\"cause\":\"SYSTEM_FAILURE\"}");
    CHECK_INT(500, sent.status);
    CHECK_INT(3, out.requests);
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("contexts", out.res0);
    CHECK_STR("ctx-1", out.res1);

    s_reset();
    nef_self()->mbs_policy_authorization = true;
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL,
            "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"tmgiAllocReq\":true,\"mbsServInfo\":" SERV_INFO "}}");
    s_ans(200, NULL, "{\"tmgiList\":[" TMGI "],\"expirationTime\":\"2030-01-01T00:00:00Z\"}");
    s_ans(201, PCF_LOC, "{" SESSION_ID ",\"mbsServInfo\":" SERV_INFO "}");
    CHECK_INT(3, out.requests);
    s_ans(500, NULL, "{\"status\":500,\"cause\":\"SYSTEM_FAILURE\"}");
    CHECK_INT(500, sent.status);
    CHECK_INT(5, out.requests);
    CHECK_STR("nmbsmf-tmgi", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_HAS(out.query, "000001");
    s_reset();
}

/* ---------------------------------------------------------------- the modification */

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.3: “At the reception of this HTTP PATCH request for MBS session modification”
 * The modification of the session is requested at the MB-SMF with the Nmbsmf_MBSSession API, directly when the NEF did not
 * interact with the PCF, and after the PCF has authorized the new service information when it did.
 */
static void test_c3c48420cd2e_6858392d1b2a_the_nef_modifies_the_session_at_the_mbsmf(void)
{
    nef_res_t *res = NULL;
    static const char patch[] = "[{\"op\":\"replace\",\"path\":\"/serviceType\",\"value\":\"BROADCAST\"}]";

    s_reset();
    res = create_direct(AF_CREATE(""), MBSMF_ANSWER(""));
    CHECK(res != NULL);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, patch);
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_STR("mbs-sessions", out.res0);
    CHECK_STR("s-1", out.res1);
    CHECK_STR("application/json-patch+json", out.content_type);
    CHECK_JSON(patch, out.body);

    /* with the PCF: it authorizes the new service information first */
    s_reset();
    res = create_with_pcf();
    CHECK(res != NULL);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL,
            "[{\"op\":\"replace\",\"path\":\"/mbsServInfo\",\"value\":" SERV_INFO_2 "}]");
    CHECK_INT(1, out.requests);
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    s_ans(200, NULL, "{}");
    CHECK_INT(2, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_STR("s-1", out.res1);
    s_reset();
}

/*
 * TS 29.513 V19.7.0 clause 5.7.3.1: “The MBS Policy Association Modification procedure may be initiated by the AF/NEF/MBSF.”
 * TS 29.537 V19.3.0 clause 6.2.3.3.3.2: “This method enables an NF service consumer (e.g. NEF, MBSF, AF) to request the modification of an existing "Individual MBS Application Session Context" resource at the PCF.”
 * The NEF initiates the modification of the MBS policy association at the PCF: the new service information of the AF goes to the
 * PCF as a PATCH on the context the NEF created, as a merge patch with what changed in the service information (the attribute the
 * AF changed, not the attributes that stay).
 */
static void test_346e2d486351_e2ceb4f61562_the_nef_modifies_the_application_session_context_at_the_pcf(void)
{
    nef_res_t *res = NULL;

    s_reset();
    res = create_with_pcf();
    CHECK(res != NULL);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL,
            "[{\"op\":\"replace\",\"path\":\"/mbsServInfo\",\"value\":" SERV_INFO_2 "}]");
    CHECK_INT(1, out.requests);
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_STR("contexts", out.res0);
    CHECK_STR("ctx-1", out.res1);
    CHECK_STR(OGS_SBI_CONTENT_MERGE_PATCH_TYPE, out.content_type);
    CHECK_JSON("{\"mbsServInfo\":{\"mbsSessionAmbr\":\"2 Mbps\"}}", out.body);
    CHECK_INT(0, sent.answers);
    s_reset();
}

static void test_26f5f83298ca_the_modification_of_the_policy_association_is_initiated_by_the_nef(void)
{
    nef_res_t *res = NULL;

    s_reset();
    res = create_with_pcf();
    rows_clear();
    /* a modification that does not touch the service information is not one of the policy association */
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"ACTIVE\"}]");
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);

    /* one that does is initiated by the NEF at the PCF */
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL,
            "[{\"op\":\"replace\",\"path\":\"/mbsServInfo\",\"value\":" SERV_INFO_2 "}]");
    CHECK_INT(1, out.requests);
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.3: “At the reception of this HTTP PATCH request for MBS session modification”
 * When the PCF returns the indication that it shall be contacted within 'contactPcfInd', the NEF relays the indication to the
 * MB-SMF within the modification; without it the modification goes as the AF gave it.
 */
static void test_f087fe965549_the_contact_pcf_indication_is_relayed_to_the_mbsmf(void)
{
    nef_res_t *res = NULL;
    static const char patch[] = "[{\"op\":\"replace\",\"path\":\"/mbsServInfo\",\"value\":" SERV_INFO_2 "}]";

    s_reset();
    res = create_with_pcf();
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, patch);
    s_ans(200, NULL, "{\"contactPcfInd\":true}");
    CHECK_INT(2, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_HAS(out.body, "{\"op\":\"add\",\"path\":\"/contactPcfInd\",\"value\":true}");
    CHECK_HAS(out.body, "/mbsServInfo");

    s_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, patch);
    s_ans(200, NULL, "{}");
    CHECK_LACKS(out.body, "contactPcfInd");
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.3: “For a multicast MBS session, the "activityStatus" attribute may also be modified.”
 * For a multicast session the 'activityStatus' attribute may also be modified: the modification the AF requests reaches the MB-SMF.
 */
static void test_2c1a7ac00340_the_activity_status_of_a_multicast_session_is_modified_at_the_mbsmf(void)
{
    nef_res_t *res = NULL;
    static const char patch[] = "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"ACTIVE\"}]";

    s_reset();
    res = create_direct("{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"mbsSessionId\":{\"ssm\":{\"destIpAddr\":"
            "{\"ipv4Addr\":\"232.1.1.1\"}}},\"activityStatus\":\"INACTIVE\"}}",
            "{\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"mbsSessionId\":{\"ssm\":{\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}}}");
    CHECK(res != NULL);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, patch);
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_STR("s-1", out.res1);
    CHECK_JSON(patch, out.body);
    s_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.3: “Upon reception of a successful response from the MB-SMF and successful MBS session modification, the NEF shall return a Nnef_MBSSession_Update response with an”
 * After the MB-SMF modified the session the NEF answers 204; with the ReducedMbsServArea feature supported and the updated area
 * only partially accepted (the MB-SMF reduced it) it answers 200 with the reduced area within the MbsSessionUpdateResp, and 204
 * where the area was fully accepted or the AF did not negotiate the feature.
 */
static void test_c72bc0256457_396ce0c22945_f974542cc7e5_67b1ad703075_the_update_is_answered_204_or_200_with_the_reduced_area(void)
{
    nef_res_t *res = NULL;
    static const char patch[] = "[{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":{\"taiList\":"
        "[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"},{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},"
        "\"tac\":\"000002\"}]}}]";
    static const char reduced[] = "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"redMbsServArea\":{\"taiList\":"
        "[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}}}";

    /* the feature negotiated: fully accepted, 204; reduced, 200 with the area */
    s_reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL,
            "{\"afId\":\"af-1\",\"suppFeat\":\"2\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID "}}");
    res = out.res;
    s_ans(201, MBSMF_LOC, MBSMF_ANSWER(""));
    CHECK(res != NULL);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, patch);
    s_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, patch);
    s_ans(200, NULL, reduced);
    CHECK_INT(200, sent.status);
    CHECK_JSON("{\"reducedMbsServArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}}", sent.body);

    /* the feature not negotiated: the AF is not told */
    s_reset();
    res = create_direct(AF_CREATE(""), MBSMF_ANSWER(""));
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL, patch);
    s_ans(200, NULL, reduced);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    s_reset();
}

static void test_fd59ec1a9ec9_the_partly_accepted_area_is_answered_200_with_the_update_response(void)
{
    nef_res_t *res = NULL;

    s_reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL,
            "{\"afId\":\"af-1\",\"suppFeat\":\"2\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID "}}");
    res = out.res;
    s_ans(201, MBSMF_LOC, MBSMF_ANSWER(""));
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, NULL,
            "[{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},"
            "\"tac\":\"000001\"},{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000002\"}]}}]");
    s_ans(200, NULL, "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"redMbsServArea\":{\"taiList\":"
            "[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000002\"}]}}}");
    CHECK_INT(200, sent.status);
    CHECK_HAS(sent.body, "\"reducedMbsServArea\"");
    CHECK_HAS(sent.body, "\"tac\":\"000002\"");
    CHECK_LACKS(sent.body, "\"tac\":\"000001\"");
    s_reset();
}

/* ---------------------------------------------------------------- the deletion */

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.4: “At the reception of this HTTP DELETE request for MBS session deletion”
 * When the NEF interacted with the PCF at the creation, a deletion request makes the NEF delete the MBS Application Session Context
 * at the PCF, and then request the deletion of the MBS session at the MB-SMF.
 */
static void test_63f6979fb23a_000db90ce496_the_deletion_removes_the_context_at_the_pcf_and_then_the_session_at_the_mbsmf(void)
{
    nef_res_t *res = NULL;
    char *id = NULL;

    s_reset();
    res = create_with_pcf();
    id = ogs_strdup(res->res_id);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("contexts", out.res0);
    CHECK_STR("ctx-1", out.res1);
    CHECK_INT(0, sent.answers);

    s_ans(204, NULL, NULL);
    CHECK_INT(2, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("s-1", out.res1);
    CHECK_INT(0, sent.answers);

    s_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(nef_res_find(NEF_RES_MBS_SESSION, id) == NULL);
    ogs_free(id);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.4: “At the reception of this HTTP DELETE request for MBS session deletion”
 * A deletion request makes the NEF request the deletion of the corresponding MBS session at the MB-SMF.
 */
static void test_754972f2bf93_69da41556430_the_deletion_removes_the_session_at_the_mbsmf(void)
{
    nef_res_t *res = NULL;

    s_reset();
    res = create_direct(AF_CREATE(""), MBSMF_ANSWER(""));
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_DELETE, res->res_id, NULL, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("mbs-sessions", out.res0);
    CHECK_STR("s-1", out.res1);
    CHECK(out.body == NULL);
    s_reset();
}

static void test_7debc6d233c1_the_deletion_of_the_context_is_a_delete_on_the_context_of_the_pcf(void)
{
    nef_res_t *res = NULL;

    s_reset();
    res = create_with_pcf();
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_DELETE, res->res_id, NULL, NULL);
    CHECK_STR("npcf-mbspolicyauth", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("contexts", out.res0);
    CHECK_STR("ctx-1", out.res1);
    CHECK(out.body == NULL);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.4: “Upon success, the NEF shall return a Nnef_MBSSession_Delete response with an HTTP "204 No Content" status code.On failure or if the NEF receives an error responsefrom the PCF or the MB-SMF, the NEF shall take proper error handling actions, as specified in clause 5.20.7, and respond to the AF with an appropriate error status code.”
 * On success the deletion is answered 204; an error response from the PCF or the MB-SMF is answered to the AF with its status code
 * and the ProblemDetails (the cause the API of the NEF names differently is the API's), and the session stays.
 */
static void test_b2d8eb8409b0_6b457c3bd320_the_deletion_is_answered_204_and_an_error_is_relayed(void)
{
    nef_res_t *res = NULL;
    char *id = NULL;

    s_reset();
    res = create_direct(AF_CREATE(""), MBSMF_ANSWER(""));
    id = ogs_strdup(res->res_id);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    s_ans(404, NULL, "{\"status\":404,\"cause\":\"UNKNOWN_MBS_SESSION\"}");
    CHECK_INT(404, sent.status);
    CHECK_STR("MBS_SESSION_CONTEXT_NOT_FOUND", rows_json_string(sent.body, "cause"));
    CHECK(nef_res_find(NEF_RES_MBS_SESSION, id) == res);

    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    s_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    CHECK(nef_res_find(NEF_RES_MBS_SESSION, id) == NULL);
    ogs_free(id);

    /* the PCF refuses the deletion of its context */
    s_reset();
    res = create_with_pcf();
    id = ogs_strdup(res->res_id);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_DELETE, id, NULL, NULL);
    s_ans(404, NULL, "{\"status\":404,\"cause\":\"MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND\"}");
    CHECK_INT(404, sent.status);
    CHECK_STR("MBS_SESSION_CONTEXT_NOT_FOUND", rows_json_string(sent.body, "cause"));
    CHECK(nef_res_find(NEF_RES_MBS_SESSION, id) == res);
    ogs_free(id);
    s_reset();
}

/* ---------------------------------------------------------------- the subscription */

#define AF_SUBSC(extra) "{\"afId\":\"af-1\",\"subscription\":{" SESSION_ID "," SUBSC_EVENTS ",\"notifyUri\":\"" AF_URI "\"" extra "}}"

/* A subscription created alone (sub-1 at the MB-SMF) */
static nef_res_t *subscribe(void)
{
    nef_res_t *res = NULL;

    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, SUBSCS, NULL, AF_SUBSC(""));
    res = out.res;
    s_ans(201, MBSMF_SUB_LOC, "{\"subscription\":{" SESSION_ID "," SUBSC_EVENTS ",\"expiryTime\":\"2030-02-01T00:00:00Z\"}}");

    return res;
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.5: “On successful MBS session subscription creation, the NEF shall return a Nnef_MBSSession_StatusSubscribe response with an HTTP "201 Created" status code to the”
 * On the creation of a subscription the NEF answers 201 with the Location of the 'Individual MBS Session Subscription' resource and
 * the representation of it within the MbsSessionSubsc data structure (the AF's own notification URI is not returned).
 */
static void test_09e4be7355cd_7cd8c66a2476_4491b3ace552_6a5d11c4989d_5f5d0380bf1d_the_subscription_is_answered_201_with_the_location_and_the_representation(void)
{
    nef_res_t *res = NULL;
    char *location = NULL;

    s_reset();
    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, SUBSCS, NULL, AF_SUBSC(""));
    res = out.res;
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, out.method);
    CHECK_STR("mbs-sessions", out.res0);
    CHECK_STR("subscriptions", out.res1);
    CHECK_HAS(out.body, "/nnef-callback/v1/mbs-session-status-notify/");
    CHECK_LACKS(out.body, AF_URI);
    CHECK_INT(0, sent.answers);

    s_ans(201, MBSMF_SUB_LOC, "{\"subscription\":{" SESSION_ID "," SUBSC_EVENTS ",\"expiryTime\":\"2030-02-01T00:00:00Z\"}}");
    CHECK_INT(201, sent.status);
    location = res ? ogs_msprintf(NEF_SESSIONS_URI "subscriptions/%s", res->res_id) : NULL;
    CHECK_STR(location ? location : "", sent.location);
    CHECK_STR("af-1", rows_json_string(sent.body, "afId"));
    CHECK_STR(res ? res->res_id : "", rows_json_string(sent.body, "subscriptionId"));
    CHECK(jget(sent.body, "subscription", NULL) != NULL);
    CHECK_STR("\"2030-02-01T00:00:00Z\"", jget(jget(sent.body, "subscription", NULL), "expiryTime", NULL));
    CHECK_LACKS(sent.body, AF_URI);
    if (location)
        ogs_free(location);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.6: “On successful deletion of the subscription, the NEF shall return a Nnef_MBSSession_StatusUnsubcribe response with an HTTP "204 No Content" status code.”
 * On the deletion of the subscription the NEF requests it at the MB-SMF and, once the MB-SMF deleted it, answers 204 and no longer
 * has the subscription.
 */
static void test_db0be086c147_16583bb9d048_the_deletion_of_the_subscription_is_answered_204(void)
{
    nef_res_t *res = NULL;
    char *id = NULL;

    s_reset();
    res = subscribe();
    id = ogs_strdup(res->res_id);
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_DELETE, SUBSCS, id, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("mbs-sessions", out.res0);
    CHECK_STR("subscriptions", out.res1);
    CHECK_STR("sub-1", out.res2);
    s_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    CHECK(nef_res_find(NEF_RES_MBS_SESSION_SUBSC, id) == NULL);
    ogs_free(id);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.5: “On failure or if the NEF receives an error responsefrom the MB-SMF, the NEF shall take proper error handling actions, as specified in clause 5.20.7, and respond to the AF with an appropriate error status code.”
 * An error response from the MB-SMF to the creation of a subscription is answered to the AF with its status code and ProblemDetails,
 * and the subscription is not kept.
 */
static void test_e5e578de90ec_an_error_of_the_mbsmf_on_the_subscription_is_answered_to_the_af(void)
{
    nef_res_t *res = NULL;
    char *id = NULL;

    s_reset();
    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, SUBSCS, NULL, AF_SUBSC(""));
    res = out.res;
    id = res ? ogs_strdup(res->res_id) : NULL;
    s_ans(404, NULL, "{\"status\":404,\"cause\":\"UNKNOWN_MBS_SESSION\"}");
    CHECK_INT(404, sent.status);
    CHECK_STR("MBS_SESSION_CONTEXT_NOT_FOUND", rows_json_string(sent.body, "cause"));
    CHECK(id && nef_res_find(NEF_RES_MBS_SESSION_SUBSC, id) == NULL);
    if (id)
        ogs_free(id);
    s_reset();
}

/* ---------------------------------------------------------------- the notification */

static const char status_notification[] = "{\"eventList\":{\"eventReportList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\","
    "\"timeStamp\":\"2030-01-01T10:00:00Z\",\"broadcastDelStatus\":\"STARTED\"}]}}";

/* A subscription of the AF, the notification of the MB-SMF for it; the report of the event list that the NEF posted to the AF (NULL: none) */
static cJSON *notify_af(nef_res_t **subscription)
{
    nef_res_t *res = subscribe();
    cJSON *doc = NULL;

    rows_clear();
    rows_notification(nef_session_handle_notification, NEF_CALLBACK_RESOURCE_SESSION_STATUS, res->res_id, status_notification);
    doc = peer.body ? cJSON_Parse(peer.body) : NULL;
    if (subscription)
        *subscription = res;

    return cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "eventList"), "eventReportList"), 0) ?
            doc : (cJSON_Delete(doc), NULL);
}

static cJSON *first_report(cJSON *doc)
{
    return cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "eventList"), "eventReportList"), 0);
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.7: “This procedure is used by the NEF to send MBS session status event(s) notifications to a previously subscribed AF.”
 * The NEF sends the MBS session status event notifications to a subscribed AF: the MB-SMF's notification for a subscription is a POST
 * to the notification URI the AF gave at the creation of the subscription, and the MB-SMF is answered 204; the notification of a
 * subscription the NEF does not hold, or without the list of events, is not passed on.
 */
static void test_0052e0874b08_488d5ca1260f_0900b7e75640_ca6e74523d43_99dc34a1f76d_f129d31af058_b1386c267f69_the_nef_posts_the_status_notification_to_the_subscribed_af(void)
{
    nef_res_t *res = NULL;
    cJSON *doc = NULL;

    s_reset();
    doc = notify_af(&res);
    CHECK(doc != NULL);
    CHECK_INT(1, peer.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, peer.method);
    CHECK_STR(AF_URI, peer.uri);
    CHECK_STR(OGS_SBI_CONTENT_JSON_TYPE, peer.content_type);
    CHECK_INT(204, sent.status);
    cJSON_Delete(doc);

    rows_clear();
    rows_notification(nef_session_handle_notification, NEF_CALLBACK_RESOURCE_SESSION_STATUS, "unknown", status_notification);
    CHECK_INT(0, peer.requests);
    CHECK_INT(404, sent.status);
    rows_clear();
    rows_notification(nef_session_handle_notification, NEF_CALLBACK_RESOURCE_SESSION_STATUS, res->res_id, "{\"other\":1}");
    CHECK_INT(0, peer.requests);
    CHECK_INT(400, sent.status);
    CHECK_STR("MANDATORY_IE_MISSING", sent.cause);
    s_reset();
}

/*
 * When the session ends the subscription made with it stays for as long as a message may take, because the MB-SMF notifies the last
 * events of the session (that the broadcast ended) after it: the notification is passed on to the AF, and the subscription goes when
 * the wait is over.
 *
 * TS 29.532 V19.3.0 clause 5.3.2.8.1: “The StatusNotify service operation shall be used by the MB-SMF to notify a subscribed NF Service Consumer (e.g. NEF, MBSF or AF) about the change in the status of the MBS session”
 */
static void test_1ef4df495b_the_subscription_of_a_session_that_ended_gets_its_last_events(void)
{
    nef_res_t *res = NULL, *sub = NULL;
    char *sub_id = NULL;

    s_reset();
    rows_clear_out();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL, NULL, AF_CREATE(",\"mbsSessionSubsc\":{" SUBSC_EVENTS ",\"notifyUri\":\"" AF_URI "\"}"));
    res = out.res;
    s_ans(201, MBSMF_LOC, MBSMF_ANSWER(",\"mbsSessionSubsc\":{" SUBSC_EVENTS ",\"mbsSessionSubscUri\":\"" MBSMF_SUB_LOC "\"}"));
    sub = res && res->link_id ? nef_res_find_by_id(res->link_id) : NULL;
    CHECK(sub != NULL);
    sub_id = sub ? ogs_strdup(sub->res_id) : NULL;

    /* the AF deletes the session: the subscription waits */
    rows_clear();
    s_req(OGS_SBI_HTTP_METHOD_DELETE, res->res_id, NULL, NULL);
    s_ans(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sub_id && nef_res_find(NEF_RES_MBS_SESSION_SUBSC, sub_id) != NULL);

    /* the last events reach the AF */
    rows_clear();
    rows_notification(nef_session_handle_notification, NEF_CALLBACK_RESOURCE_SESSION_STATUS, sub_id, status_notification);
    CHECK_INT(1, peer.requests);
    CHECK_STR(AF_URI, peer.uri);
    CHECK_INT(204, sent.status);

    /* the wait is over */
    sub = sub_id ? nef_res_find(NEF_RES_MBS_SESSION_SUBSC, sub_id) : NULL;
    CHECK(sub != NULL && sub->timer != NULL);
    if (sub)
        nef_session_subsc_ended(sub);
    CHECK(sub_id && nef_res_find(NEF_RES_MBS_SESSION_SUBSC, sub_id) == NULL);
    rows_clear();
    rows_notification(nef_session_handle_notification, NEF_CALLBACK_RESOURCE_SESSION_STATUS, sub_id, status_notification);
    CHECK_INT(0, peer.requests);
    CHECK_INT(404, sent.status);

    if (sub_id)
        ogs_free(sub_id);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.20.4.2.1: “The MBS Session Status Notification is used by the NEF to report MBS session status information to a subscribed AF.”
 * The MBS Session Status Notification reports the MBS session status information to the subscribed AF, whatever the event: a report
 * of another event type goes to the AF as well.
 */
static void test_300b34c799ce_556a0e8a9af9_the_status_notification_reports_the_session_status_to_the_subscribed_af(void)
{
    nef_res_t *res = NULL;

    s_reset();
    res = subscribe();
    rows_clear();
    rows_notification(nef_session_handle_notification, NEF_CALLBACK_RESOURCE_SESSION_STATUS, res->res_id,
            "{\"eventList\":{\"eventReportList\":[{\"eventType\":\"MBS_REL_TMGI_EXPIRY\"}]}}");
    CHECK_INT(1, peer.requests);
    CHECK_STR(AF_URI, peer.uri);
    CHECK_HAS(peer.body, "\"eventType\":\"MBS_REL_TMGI_EXPIRY\"");
    CHECK_INT(204, sent.status);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.7: “In order to send an MBS Session status event(s) notification, the NEF shall send a Nnef_MBSSession_StatusNotify request to the AF using the HTTP POST method”
 * The MbsSessionStatusNotif has the eventList with the MbsSessionEventReportList, whose eventReportList has the reports of the
 * events, each with its eventType.
 */
static void test_2f35d11b545a_411b29d3d7a3_the_notification_has_the_event_list_with_the_event_type_of_each_report(void)
{
    cJSON *doc = NULL;

    s_reset();
    doc = notify_af(NULL);
    CHECK(doc != NULL);
    CHECK_STR("BROADCAST_DELIVERY_STATUS", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first_report(doc), "eventType")));
    CHECK_INT(1, cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "eventList"),
            "eventReportList")));
    cJSON_Delete(doc);
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.7: “In order to send an MBS Session status event(s) notification, the NEF shall send a Nnef_MBSSession_StatusNotify request to the AF using the HTTP POST method”
 * A report of the event BROADCAST_DELIVERY_STATUS has the broadcast delivery status (STARTED or TERMINATED) within the
 * 'broadcastDelStatus' attribute.
 */
static void test_5f50ee9059e5_the_report_has_the_broadcast_delivery_status(void)
{
    nef_res_t *res = NULL;
    cJSON *doc = NULL;

    s_reset();
    doc = notify_af(NULL);
    CHECK(doc != NULL);
    CHECK_STR("STARTED", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first_report(doc), "broadcastDelStatus")));
    cJSON_Delete(doc);

    s_reset();
    res = subscribe();
    rows_clear();
    rows_notification(nef_session_handle_notification, NEF_CALLBACK_RESOURCE_SESSION_STATUS, res->res_id,
            "{\"eventList\":{\"eventReportList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\",\"broadcastDelStatus\":\"TERMINATED\"}]}}");
    CHECK_HAS(peer.body, "\"broadcastDelStatus\":\"TERMINATED\"");
    s_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.7: “In order to send an MBS Session status event(s) notification, the NEF shall send a Nnef_MBSSession_StatusNotify request to the AF using the HTTP POST method”
 * The report has the time at which the event is generated within the "timeStamp" attribute, if available: the one the MB-SMF gave is
 * passed on, and none is added where it gave none.
 */
static void test_7cc74584e10a_the_report_keeps_the_time_stamp_of_the_event(void)
{
    nef_res_t *res = NULL;
    cJSON *doc = NULL;

    s_reset();
    doc = notify_af(NULL);
    CHECK(doc != NULL);
    CHECK_STR("2030-01-01T10:00:00Z", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first_report(doc), "timeStamp")));
    cJSON_Delete(doc);

    s_reset();
    res = subscribe();
    rows_clear();
    rows_notification(nef_session_handle_notification, NEF_CALLBACK_RESOURCE_SESSION_STATUS, res->res_id,
            "{\"eventList\":{\"eventReportList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\",\"broadcastDelStatus\":\"STARTED\"}]}}");
    CHECK_INT(1, peer.requests);
    CHECK_LACKS(peer.body, "timeStamp");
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
    test_3b33d851cc1e_1ab6e110522a_the_subscription_of_the_creation_request_needs_the_events_and_the_uri();

    test_94e36f8e06f2_the_nef_interacts_with_the_pcf_only_when_it_decides_to();
    test_03d6824f136d_1ab6e110522a_28fe219f522c_the_nef_creates_the_application_session_context_at_the_pcf();
    test_d4346ead842c_the_creation_of_the_context_is_a_post_on_the_contexts_of_the_pcf();
    test_47e57498435a_the_nef_allocates_the_tmgi_at_the_mbsmf_before_it_asks_the_pcf();
    test_f4c2e4fed128_the_created_session_has_the_tmgi_that_was_allocated();
    test_50248ff8b7ec_the_nef_uses_the_pcf_that_the_bsf_names();
    test_936d728d6b_the_binding_indication_of_the_pcf_replaces_the_one_of_the_bsf();
    test_a97b06c33a16_the_pcf_is_discovered_at_the_nrf_when_the_bsf_names_none();
    test_2757c28bb227_the_nef_selects_the_pcf_by_the_bsf_or_the_nrf();
    test_59f7c7c3bf64_the_pcf_instance_is_selected_among_those_of_the_nrf();
    test_7394e3ee48ce_0e96c5e703a4_the_nef_creates_the_session_at_the_mbsmf();

    test_2c216e0eecd9_ed8aea406f09_23dfb5caa57c_04774065c1db_a8849aaf00bf_1dcd175ce298_the_creation_is_answered_201_with_the_location_and_the_session();
    test_803b1102745b_the_area_session_id_of_the_mbsmf_is_in_the_created_session();
    test_f1cea8d69269_the_ingress_tunnel_address_of_the_mbsmf_is_in_the_created_session();
    test_822883ab03a0_724535cf35c5_the_event_list_of_the_mbsmf_is_in_the_creation_response();
    test_8cf3c0c9f43c_1b6464712a2a_the_reduced_area_is_in_the_creation_response_with_the_feature();
    test_2a834d1fffa1_057ba3d74606_the_nef_creates_the_subscription_with_the_session();
    test_662903c0caf3_an_error_of_the_pcf_or_the_mbsmf_is_answered_to_the_af();
    test_949c4f0c0412_the_failed_creation_releases_the_context_and_the_tmgi();

    test_c3c48420cd2e_6858392d1b2a_the_nef_modifies_the_session_at_the_mbsmf();
    test_346e2d486351_e2ceb4f61562_the_nef_modifies_the_application_session_context_at_the_pcf();
    test_26f5f83298ca_the_modification_of_the_policy_association_is_initiated_by_the_nef();
    test_f087fe965549_the_contact_pcf_indication_is_relayed_to_the_mbsmf();
    test_2c1a7ac00340_the_activity_status_of_a_multicast_session_is_modified_at_the_mbsmf();
    test_c72bc0256457_396ce0c22945_f974542cc7e5_67b1ad703075_the_update_is_answered_204_or_200_with_the_reduced_area();
    test_fd59ec1a9ec9_the_partly_accepted_area_is_answered_200_with_the_update_response();

    test_63f6979fb23a_000db90ce496_the_deletion_removes_the_context_at_the_pcf_and_then_the_session_at_the_mbsmf();
    test_754972f2bf93_69da41556430_the_deletion_removes_the_session_at_the_mbsmf();
    test_7debc6d233c1_the_deletion_of_the_context_is_a_delete_on_the_context_of_the_pcf();
    test_b2d8eb8409b0_6b457c3bd320_the_deletion_is_answered_204_and_an_error_is_relayed();

    test_09e4be7355cd_7cd8c66a2476_4491b3ace552_6a5d11c4989d_5f5d0380bf1d_the_subscription_is_answered_201_with_the_location_and_the_representation();
    test_db0be086c147_16583bb9d048_the_deletion_of_the_subscription_is_answered_204();
    test_e5e578de90ec_an_error_of_the_mbsmf_on_the_subscription_is_answered_to_the_af();
    test_0052e0874b08_488d5ca1260f_0900b7e75640_ca6e74523d43_99dc34a1f76d_f129d31af058_b1386c267f69_the_nef_posts_the_status_notification_to_the_subscribed_af();
    test_1ef4df495b_the_subscription_of_a_session_that_ended_gets_its_last_events();
    test_300b34c799ce_556a0e8a9af9_the_status_notification_reports_the_session_status_to_the_subscribed_af();
    test_2f35d11b545a_411b29d3d7a3_the_notification_has_the_event_list_with_the_event_type_of_each_report();
    test_5f50ee9059e5_the_report_has_the_broadcast_delivery_status();
    test_7cc74584e10a_the_report_keeps_the_time_stamp_of_the_event();

    rows_teardown();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
