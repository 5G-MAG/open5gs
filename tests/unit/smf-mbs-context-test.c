/*
 * 5G-MAG Reference Tools
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/* The multicast MBS session context: ContextStatusSubscribe, Unsubscribe and Notify of the MB-SMF */

#include "smf-mbs-harness.h"
#include "mbs-join.h"
#include "mbs-subsc.h"

static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 16\n    mbs:\n      mbs_sessions: 8\n"
    "smf:\n"
    "  sbi:\n    server:\n      - address: 127.0.0.4\n        port: 7777\n"
    "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
    "  pfcp:\n    server:\n      - address: 127.0.0.4\n    client:\n      upf:\n        - address: 127.0.0.7\n"
    "  gtpc:\n    server:\n      - address: 127.0.0.4\n"
    "  gtpu:\n    server:\n      - address: 127.0.0.4\n"
    "  session:\n    - subnet: 10.45.0.0/16\n      gateway: 10.45.0.1\n"
    "  dns:\n    - 8.8.8.8\n"
    "  serving:\n    - plmn_id:\n        mcc: 999\n        mnc: 70\n"
    "  info:\n    - s_nssai:\n        - sst: 1\n          dnn:\n            - internet\n";

#define MBS_SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"
#define SUBSCRIPTIONS MBS_SESSIONS "/contexts/subscriptions"
#define NOTIFY_PATH "/smf-1/context-events"

#define ALL_EVENTS "{\"eventType\":\"QOS_INFO\",\"immediateReportInd\":true,\"reportingMode\":\"CONTINUOUS\"}," \
    "{\"eventType\":\"STATUS_INFO\",\"immediateReportInd\":true,\"reportingMode\":\"CONTINUOUS\"}," \
    "{\"eventType\":\"SERVICE_AREA_INFO\",\"immediateReportInd\":true,\"reportingMode\":\"CONTINUOUS\"}," \
    "{\"eventType\":\"SESSION_RELEASE\",\"immediateReportInd\":true,\"reportingMode\":\"CONTINUOUS\"}," \
    "{\"eventType\":\"MULT_TRANS_ADD_CHANGE\",\"immediateReportInd\":true,\"reportingMode\":\"CONTINUOUS\"}," \
    "{\"eventType\":\"SECURITY_INFO\",\"immediateReportInd\":true,\"reportingMode\":\"CONTINUOUS\"}"

#define TAI(tac) "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"" tac "\"}"

typedef struct test_session_s {
    char service_id[8];     /* of its TMGI */
    char uri[128];          /* its resource, as the consumer of the creation sees it */
} test_session_t;

/* Creates an MBS session with two QoS flows of 5QI 9 and 5 that the MB-UPF accepts. \p tmgi NULL asks for one. */
static test_session_t create_session(const char *service_type, const char *tac, const char *tmgi)
{
    test_session_t session;
    cJSON *json = NULL;
    char body[1024], id[256];

    memset(&session, 0, sizeof(session));
    if (tmgi)
        ogs_snprintf(id, sizeof(id), "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\","
                "\"mnc\":\"70\"}}}", tmgi);
    else
        ogs_snprintf(id, sizeof(id), "\"tmgiAllocReq\":true");
    ogs_snprintf(body, sizeof(body), "{\"mbsSession\":{%s,\"serviceType\":\"%s\",%s\"anyUeInd\":true,"
            "\"startTime\":\"2030-01-01T10:00:00Z\","
            "\"mbsServiceArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"%s\"}]},"
            "\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}},"
            "\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":5}}}}},\"supportedFeatures\":\"5\"}",
            id, service_type, tmgi ? "\"locationDependent\":true," : "", tac);
    receive_request("POST", MBS_SESSIONS, body, NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location);
    if (answer.location)
        ogs_cpystrn(session.uri, strstr(answer.location, MBS_SESSIONS), sizeof(session.uri));
    json = answer_json();
    /* TS 29.500 V19.7.1 clause 6.6.2: the features that both have, of MOCNS and REDCAP */
    CHECK(jpath(json, "supportedFeatures") && !strcmp(jpath(json, "supportedFeatures")->valuestring, "1"));
    if (jpath(json, "mbsSession.mbsSessionId.tmgi.mbsServiceId"))
        ogs_cpystrn(session.service_id, jpath(json, "mbsSession.mbsSessionId.tmgi.mbsServiceId")->valuestring,
                sizeof(session.service_id));
    cJSON_Delete(json);
    forget_sent();
    return session;
}

static void release_session(const test_session_t *session)
{
    CHECK(receive_request("DELETE", session->uri, NULL, NULL) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    mb_upf_accept_all();
}

/* Subscribes to \p events of a session; the subscription resource is left in \p uri. \p more has other attributes. */
static int subscribe(const char *service_id, const char *events, const char *more, char *uri, size_t size)
{
    char body[2048];

    ogs_snprintf(body, sizeof(body), "{\"subscription\":{\"nfcInstanceId\":\"12345678-1234-41ef-8000-000000000001\","
            "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"eventList\":[%s],\"notifyUri\":\"http://127.0.0.5:7777" NOTIFY_PATH "\"%s}}", service_id, events, more);
    receive_request("POST", SUBSCRIPTIONS, body, NULL);
    if (answer.location && uri)
        ogs_cpystrn(uri, strstr(answer.location, SUBSCRIPTIONS), size);
    return answer.status;
}

static int patch(const char *uri, const char *items)
{
    int status = receive_request("PATCH", uri, items, OGS_SBI_CONTENT_PATCH_TYPE);

    mb_upf_accept_all();
    return status;
}

/* The notifications sent, and the only report of the only one */
static int num_of_notifications(void)
{
    int i, n = 0;

    for (i = 0; i < num_of_sent; i++)
        if (strstr(sent[i].uri, NOTIFY_PATH))
            n++;
    return n;
}

static cJSON *take_notification(void)
{
    sent_request_t *request = find_sent("POST", NOTIFY_PATH);
    cJSON *json = num_of_notifications() == 1 ? sent_json(request) : NULL;

    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    forget_sent();
    return json;
}

static void test_subscription_gives_the_context(void)
{
    test_session_t session = create_session("MULTICAST", "000001", NULL);
    char uri[128] = "";
    cJSON *json = NULL;

    CHECK(subscribe(session.service_id, ALL_EVENTS, ",\"notifyCorrelationId\":\"c-1\"", uri, sizeof(uri)) ==
            OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(strlen(uri) > strlen(SUBSCRIPTIONS "/"));
    json = answer_json();
    CHECK(cJSON_GetArraySize(jpath(json, "subscription.eventList")) == 6);
    CHECK(jstr_is(json, "subscription.notifyCorrelationId", "c-1"));

    CHECK(cJSON_GetArraySize(jpath(json, "reportList")) == 3);
    CHECK(jstr_is(json, "reportList.0.eventType", "QOS_INFO"));
    CHECK(cJSON_GetArraySize(jpath(json, "reportList.0.qosInfo.qosFlowsAddModRequestList")) == 2);
    CHECK(jnum_is(json, "reportList.0.qosInfo.qosFlowsAddModRequestList.0.qfi", 1));
    CHECK(jnum_is(json, "reportList.0.qosInfo.qosFlowsAddModRequestList.0.qosFlowProfile.5qi", 9));
    CHECK(jnum_is(json, "reportList.0.qosInfo.qosFlowsAddModRequestList.1.qosFlowProfile.5qi", 5));
    CHECK(jpath(json, "reportList.0.qosInfo.qosFlowsRelRequestList") == NULL);
    CHECK(jstr_is(json, "reportList.1.eventType", "STATUS_INFO") && jstr_is(json, "reportList.1.statusInfo", "ACTIVE"));
    CHECK(jstr_is(json, "reportList.2.eventType", "SERVICE_AREA_INFO"));
    CHECK(jstr_is(json, "reportList.2.mbsServiceArea.taiList.0.tac", "000001"));

    CHECK(jstr_is(json, "mbsContextInfo.startTime", "2030-01-01T10:00:00Z"));
    CHECK(cJSON_IsTrue(jpath(json, "mbsContextInfo.anyUeInd")));
    CHECK(jnum_is(json, "mbsContextInfo.cTeid", mb_upf_c_teid));
    CHECK(jstr_is(json, "mbsContextInfo.llSsm.sourceIpAddr.ipv4Addr", "127.0.0.7"));
    CHECK(jstr_is(json, "mbsContextInfo.mbsServiceArea.taiList.0.tac", "000001"));
    cJSON_Delete(json);

    release_session(&session);
    forget_sent();
}

static void test_events_are_notified(void)
{
    test_session_t session = create_session("MULTICAST", "000001", NULL);
    ogs_sbi_nf_instance_t mb_smf = { .id = (char *)"2cb58eca-4e84-41ed-aa10-9f892634b770", .nf_type = OpenAPI_nf_type_MB_SMF };
    ogs_sbi_nf_instance_t *collocated = ogs_sbi_self()->collocated_instance;
    char uri[128] = "";
    cJSON *json = NULL;

    CHECK(subscribe(session.service_id, ALL_EVENTS, ",\"notifyCorrelationId\":\"c-1\"", uri, sizeof(uri)) ==
            OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(num_of_notifications() == 0);

    ogs_sbi_self()->collocated_instance = &mb_smf;
    CHECK(patch(session.uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"INACTIVE\"}]") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_sbi_self()->collocated_instance = collocated;
    CHECK(strcmp(find_sent("POST", NOTIFY_PATH) ? find_sent("POST", NOTIFY_PATH)->peer_info : "", "srcinst=2cb58eca-4e84-41ed-aa10-9f892634b770") == 0);
    json = take_notification();
    CHECK(jstr_is(json, "notifyCorrelationId", "c-1"));
    CHECK(cJSON_GetArraySize(jpath(json, "reportList")) == 1);
    CHECK(jstr_is(json, "reportList.0.eventType", "STATUS_INFO") && jstr_is(json, "reportList.0.statusInfo", "INACTIVE"));
    CHECK(cJSON_IsString(jpath(json, "reportList.0.timeStamp")));
    cJSON_Delete(json);
    /* no change, no event */
    patch(session.uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"INACTIVE\"}]");
    CHECK(num_of_notifications() == 0);
    forget_sent();

    /* a flow is modified, one is removed and one is added, and the area is another one: one notification */
    CHECK(patch(session.uri, "[{\"op\":\"replace\",\"path\":\"/mbsServInfo/mbsMediaComps/1/mbsQoSReq/5qi\",\"value\":8},"
                "{\"op\":\"remove\",\"path\":\"/mbsServInfo/mbsMediaComps/2\"},"
                "{\"op\":\"add\",\"path\":\"/mbsServInfo/mbsMediaComps/3\",\"value\":{\"mbsMedCompNum\":3,"
                "\"mbsQoSReq\":{\"5qi\":7}}},"
                "{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":{\"taiList\":[" TAI("000002") "]}}]") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    json = take_notification();
    CHECK(cJSON_GetArraySize(jpath(json, "reportList")) == 2);
    CHECK(jstr_is(json, "reportList.0.eventType", "QOS_INFO"));
    CHECK(cJSON_GetArraySize(jpath(json, "reportList.0.qosInfo.qosFlowsAddModRequestList")) == 2);
    CHECK(jnum_is(json, "reportList.0.qosInfo.qosFlowsAddModRequestList.0.qosFlowProfile.5qi", 8));
    CHECK(jnum_is(json, "reportList.0.qosInfo.qosFlowsAddModRequestList.1.qosFlowProfile.5qi", 7));
    CHECK(cJSON_GetArraySize(jpath(json, "reportList.0.qosInfo.qosFlowsRelRequestList")) == 1);
    CHECK(jnum_is(json, "reportList.0.qosInfo.qosFlowsRelRequestList.0", 2));
    CHECK(jstr_is(json, "reportList.1.eventType", "SERVICE_AREA_INFO"));
    CHECK(jstr_is(json, "reportList.1.mbsServiceArea.taiList.0.tac", "000002"));
    cJSON_Delete(json);

    release_session(&session);
    json = take_notification();
    CHECK(cJSON_GetArraySize(jpath(json, "reportList")) == 1 && jstr_is(json, "reportList.0.eventType", "SESSION_RELEASE"));
    cJSON_Delete(json);
    CHECK(receive_request("DELETE", uri, NULL, NULL) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
}

/* TS 29.532 V19.3.0 clause 5.3.2.9.2: "If the NF Service Consumer has requested One-time Reporting and if the MB-SMF has
 * included the current status of the events subscribed in the response, then the MB-SMF shall not do any subsequent event
 * notification for the subscribed events." */
static void test_one_time_reporting(void)
{
    test_session_t session = create_session("MULTICAST", "000001", NULL);
    const char *inactive = "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"INACTIVE\"}]";
    const char *active = "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"ACTIVE\"}]";

    CHECK(subscribe(session.service_id, "{\"eventType\":\"STATUS_INFO\",\"immediateReportInd\":true,"
                "\"reportingMode\":\"ONE_TIME\"}", "", NULL, 0) == OGS_SBI_HTTP_STATUS_CREATED);
    patch(session.uri, inactive);
    CHECK(num_of_notifications() == 0);

    CHECK(subscribe(session.service_id, "{\"eventType\":\"STATUS_INFO\",\"reportingMode\":\"ONE_TIME\"}", "", NULL, 0) ==
            OGS_SBI_HTTP_STATUS_CREATED);
    patch(session.uri, active);
    CHECK(num_of_notifications() == 1);
    patch(session.uri, inactive);
    CHECK(num_of_notifications() == 1);

    release_session(&session);
    forget_sent();
}

static void test_subscriptions_that_are_refused(void)
{
    test_session_t session = create_session("MULTICAST", "000001", NULL);
    test_session_t broadcast = create_session("BROADCAST", "000001", NULL);
    cJSON *json = NULL;

    CHECK(subscribe("ffffff", ALL_EVENTS, "", NULL, 0) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    json = answer_json();
    CHECK(jstr_is(json, "cause", "UNKNOWN_MBS_SESSION"));
    cJSON_Delete(json);
    CHECK(subscribe(broadcast.service_id, ALL_EVENTS, "", NULL, 0) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(subscribe(session.service_id, "", "", NULL, 0) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(subscribe(session.service_id, "{\"eventType\":\"SOMETHING_ELSE\"}", "", NULL, 0) ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(subscribe(session.service_id, ALL_EVENTS, ",\"expiryTime\":\"tomorrow\"", NULL, 0) ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);

    /* "If the NF Service Consumer has included more than one event in the subscription creation request and some of the
     * events cannot be subscribed, the MB-SMF shall accept the request" */
    CHECK(subscribe(session.service_id, "{\"eventType\":\"SOMETHING_ELSE\"},{\"eventType\":\"SESSION_RELEASE\"}", "",
                NULL, 0) == OGS_SBI_HTTP_STATUS_CREATED);
    json = answer_json();
    CHECK(cJSON_GetArraySize(jpath(json, "subscription.eventList")) == 1);
    CHECK(jstr_is(json, "subscription.eventList.0.eventType", "SESSION_RELEASE"));
    CHECK(jpath(json, "reportList") == NULL);
    cJSON_Delete(json);

    release_session(&session);
    release_session(&broadcast);
    forget_sent();
}

static void test_subscription_is_modified_and_deleted(void)
{
    test_session_t session = create_session("MULTICAST", "000001", NULL);
    char uri[128] = "";
    cJSON *json = NULL;

    CHECK(subscribe(session.service_id, ALL_EVENTS, "", uri, sizeof(uri)) == OGS_SBI_HTTP_STATUS_CREATED);

    /* another SMF of the set takes it over */
    CHECK(patch(uri, "[{\"op\":\"replace\",\"path\":\"/nfcInstanceId\",\"value\":"
                "\"12345678-1234-41ef-8000-000000000002\"},{\"op\":\"replace\",\"path\":\"/notifyUri\",\"value\":"
                "\"http://127.0.0.6:7777/smf-2\"},{\"op\":\"replace\",\"path\":\"/eventList\",\"value\":"
                "[{\"eventType\":\"STATUS_INFO\"}]},"
                "{\"op\":\"add\",\"path\":\"/expiryTime\",\"value\":\"2099-01-01T00:00:00Z\"}]") == OGS_SBI_HTTP_STATUS_OK);
    json = answer_json();
    CHECK(jstr_is(json, "nfcInstanceId", "12345678-1234-41ef-8000-000000000002"));
    CHECK(jstr_is(json, "expiryTime", "2099-01-01T00:00:00Z") && cJSON_GetArraySize(jpath(json, "eventList")) == 1);
    cJSON_Delete(json);
    patch(session.uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"INACTIVE\"}]");
    CHECK(num_of_notifications() == 0 && find_sent("POST", "http://127.0.0.6:7777/smf-2") != NULL);
    forget_sent();

    CHECK(patch(uri, "[{\"op\":\"remove\",\"path\":\"/mbsSessionId\"}]") == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK(patch(uri, "[{\"op\":\"remove\",\"path\":\"/notifyUri\"}]") == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(patch(uri, "[{\"op\":\"replace\",\"path\":\"/expiryTime\",\"value\":\"soon\"}]") ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);

    CHECK(receive_request("DELETE", uri, NULL, NULL) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(receive_request("DELETE", uri, NULL, NULL) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    json = answer_json();
    CHECK(jstr_is(json, "cause", "SUBSCRIPTION_NOT_FOUND"));
    cJSON_Delete(json);

    release_session(&session);
    CHECK(find_sent("POST", "smf-2") == NULL);
    forget_sent();
}

static void test_subscription_expires(void)
{
    test_session_t session = create_session("MULTICAST", "000001", NULL);
    char uri[128] = "";

    CHECK(subscribe(session.service_id, ALL_EVENTS, ",\"expiryTime\":\"2020-01-01T00:00:00Z\"", uri, sizeof(uri)) ==
            OGS_SBI_HTTP_STATUS_CREATED);
    release_session(&session);
    CHECK(num_of_notifications() == 0);
    forget_sent();
}

/* "For a location dependent MBS service, the ContextStatusSubscribe service operation is performed per MBS session." */
static void test_location_dependent_session(void)
{
    test_session_t parts[2];
    char uri[128] = "", service_id[8] = "";
    cJSON *json = NULL;

    CHECK(receive_request("POST", "/nmbsmf-tmgi/v1/tmgi", "{\"tmgiNumber\":1}", NULL) == OGS_SBI_HTTP_STATUS_OK);
    json = answer_json();
    if (jpath(json, "tmgiList.0.mbsServiceId"))
        ogs_cpystrn(service_id, jpath(json, "tmgiList.0.mbsServiceId")->valuestring, sizeof(service_id));
    cJSON_Delete(json);
    parts[0] = create_session("MULTICAST", "000001", service_id);
    CHECK(subscribe(service_id, ALL_EVENTS, "", uri, sizeof(uri)) == OGS_SBI_HTTP_STATUS_CREATED);
    json = answer_json();
    CHECK(cJSON_GetArraySize(jpath(json, "mbsContextInfo.mbsServiceAreaInfoList")) == 1);
    CHECK(jpath(json, "mbsContextInfo.mbsServiceArea") == NULL);
    CHECK(jnum_is(json, "reportList.2.mbsServiceAreaInfoList.1.areaSessionId", 1));
    cJSON_Delete(json);

    {
        /* the notification of the new part is among what the creation sends */
        char body[1024];

        ogs_snprintf(body, sizeof(body), "{\"mbsSession\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\","
                "\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},\"serviceType\":\"MULTICAST\",\"locationDependent\":true,"
                "\"mbsServiceArea\":{\"taiList\":[" TAI("000002") "],\"intendedServAreaList\":[\"AQIDBA==\"]}}}", service_id);
        receive_request("POST", MBS_SESSIONS, body, NULL);
        mb_upf_accept_all();
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location);
        ogs_cpystrn(parts[1].uri, strstr(answer.location, MBS_SESSIONS), sizeof(parts[1].uri));
    }
    json = take_notification();
    CHECK(jstr_is(json, "reportList.0.eventType", "SERVICE_AREA_INFO"));
    CHECK(cJSON_GetArraySize(jpath(json, "reportList.0.mbsServiceAreaInfoList")) == 2);
    CHECK(jstr_is(json, "reportList.0.mbsServiceAreaInfoList.2.mbsServiceArea.taiList.0.tac", "000002"));
    CHECK(jstr_is(json, "reportList.0.mbsServiceAreaInfoList.2.mbsServiceArea.intendedServAreaList.0", "AQIDBA=="));
    cJSON_Delete(json);

    /* the subscription outlives the part it was made with */
    release_session(&parts[0]);
    json = take_notification();
    CHECK(jstr_is(json, "reportList.0.eventType", "SERVICE_AREA_INFO"));
    CHECK(cJSON_GetArraySize(jpath(json, "reportList.0.mbsServiceAreaInfoList")) == 1);
    CHECK(jpath(json, "reportList.0.mbsServiceAreaInfoList.2") != NULL);
    cJSON_Delete(json);
    release_session(&parts[1]);
    json = take_notification();
    CHECK(jstr_is(json, "reportList.0.eventType", "SESSION_RELEASE"));
    cJSON_Delete(json);
    CHECK(receive_request("DELETE", uri, NULL, NULL) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
}

/* TS 23.247 V19.3.0 clause 6.13: "The MB-SMF provides the security context in the Nmbsmf_MBSSession_ContextStatusSubscribe
 * response message and in the Nmbsmf_MBSSession_ContextStatusNotify request message." */
static void test_security_context(void)
{
#define SESSION(service_type, context) "{\"mbsSession\":{\"serviceType\":\"" service_type "\",\"tmgiAllocReq\":true," \
    "\"mbsServiceArea\":{\"taiList\":[" TAI("000001") "]},\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," \
    "\"mbsQoSReq\":{\"5qi\":9}}}},\"mbsSecurityContext\":" context "}}"
#define KEY_1 "{\"keyDomainId\":\"AQEB\",\"mskId\":\"AQEBAQ==\",\"msk\":\"AQEBAQEBAQEBAQEBAQEBAQ==\",\"mtkId\":\"CQk=\"," \
    "\"mtk\":\"CQkJCQkJCQkJCQkJCQkJCQ==\",\"mskLifetime\":\"2030-01-01T00:00:00Z\"}"
#define KEY_2 "{\"keyDomainId\":\"AQEB\",\"mskId\":\"AgICAg==\",\"msk\":\"AgICAgICAgICAgICAgICAg==\"}"
#define KEY_LIST "reportList.0.mbsSecurityContext.keyList."
    static const char *const refused[] = {
        "{\"keyList\":{}}",
        "{\"keyList\":{\"a\":{\"keyDomainId\":\"AQEB\",\"mskId\":\"AQEBAQ==\"}}}",                    /* no MSK */
        "{\"keyList\":{\"a\":{\"keyDomainId\":\"AQEB\",\"mskId\":\"AQEB\",\"msk\":\"AQEBAQEBAQEBAQEBAQEBAQ==\"}}}",         /* 3 octets */
        "{\"keyList\":{\"a\":{\"keyDomainId\":\"AQEB\",\"mskId\":\"AQEBAQ==\",\"msk\":\"AQEBAQEBAQEBAQEBAQEB\"}}}",     /* 15 octets */
        "{\"keyList\":{\"a\":{\"keyDomainId\":\"AQEB\",\"mskId\":\"AQEBAQ==\",\"msk\":\"AQEBAQEBAQEBAQEBAQEBAQ==\",\"mtkId\":\"AQE=\"}}}",
        "{\"keyList\":{\"012345678901234567890123456789012\":" KEY_1 "}}",
    };
    char uri[128] = "", session[128] = "", service_id[8] = "", items[512];
    cJSON *json = NULL;
    size_t i;

    CHECK(receive_request("POST", MBS_SESSIONS, SESSION("BROADCAST", "{\"keyList\":{\"a\":" KEY_1 "}}"), NULL) ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(num_of_pfcp_sent == 0);
    receive_request("POST", MBS_SESSIONS, SESSION("MULTICAST", "{\"keyList\":{\"a\":" KEY_1 "}}"), NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location);
    if (!answer.location)
        return;
    ogs_cpystrn(session, strstr(answer.location, MBS_SESSIONS), sizeof(session));
    json = answer_json();
    ogs_cpystrn(service_id, jpath(json, "mbsSession.mbsSessionId.tmgi.mbsServiceId")->valuestring, sizeof(service_id));
    cJSON_Delete(json);

    CHECK(subscribe(service_id, "{\"eventType\":\"SECURITY_INFO\",\"immediateReportInd\":true,\"reportingMode\":"
                "\"CONTINUOUS\"}", "", uri, sizeof(uri)) == OGS_SBI_HTTP_STATUS_CREATED);
    json = answer_json();
    CHECK(jstr_is(json, "reportList.0.eventType", "SECURITY_INFO"));
    CHECK(jstr_is(json, KEY_LIST "a.keyDomainId", "AQEB") && jstr_is(json, KEY_LIST "a.mskId", "AQEBAQ=="));
    CHECK(jstr_is(json, KEY_LIST "a.msk", "AQEBAQEBAQEBAQEBAQEBAQ==") && jstr_is(json, KEY_LIST "a.mtk", "CQkJCQkJCQkJCQkJCQkJCQ=="));
    CHECK(jstr_is(json, KEY_LIST "a.mskLifetime", "2030-01-01T00:00:00Z"));
    cJSON_Delete(json);
    forget_sent();

    for (i = 0; i < OGS_ARRAY_SIZE(refused); i++) {
        ogs_snprintf(items, sizeof(items), "[{\"op\":\"replace\",\"path\":\"/mbsSecurityContext\",\"value\":%s}]", refused[i]);
        CHECK(patch(session, items) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    }
    CHECK(num_of_notifications() == 0);

    /* a new MSK; the same again is no change */
    CHECK(patch(session, "[{\"op\":\"replace\",\"path\":\"/mbsSecurityContext/keyList/a\",\"value\":" KEY_2 "}]") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    json = take_notification();
    CHECK(cJSON_GetArraySize(jpath(json, "reportList")) == 1);
    CHECK(jstr_is(json, KEY_LIST "a.msk", "AgICAgICAgICAgICAgICAg==") && !jpath(json, KEY_LIST "a.mtk"));
    cJSON_Delete(json);
    CHECK(patch(session, "[{\"op\":\"replace\",\"path\":\"/mbsSecurityContext\",\"value\":{\"keyList\":{\"a\":" KEY_2
                "}}}]") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(num_of_notifications() == 0);
    receive_request("DELETE", session, NULL, NULL);
    mb_upf_accept_all();
    forget_sent();
}

/* The keys are of the MBS session: a part created without them has those that the other part was given */
static void test_security_of_a_location_dependent_session(void)
{
#define PART "{\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"locationDependent\":true,\"mbsSessionId\":{\"tmgi\":{" \
    "\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},\"mbsServiceArea\":{\"taiList\":[{\"plmnId\":{" \
    "\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"00000%d\"}]}%s}}"
    static const char *const context[] = { ",\"mbsSecurityContext\":{\"keyList\":{\"a\":" KEY_1 "}}", "" };
    char service_id[8] = "", part[2][128], uri[128] = "", body[1024];
    cJSON *json = NULL;
    int i;

    CHECK(receive_request("POST", "/nmbsmf-tmgi/v1/tmgi", "{\"tmgiNumber\":1}", NULL) == OGS_SBI_HTTP_STATUS_OK);
    json = answer_json();
    ogs_assert(jpath(json, "tmgiList.0.mbsServiceId"));
    ogs_cpystrn(service_id, jpath(json, "tmgiList.0.mbsServiceId")->valuestring, sizeof(service_id));
    cJSON_Delete(json);
    for (i = 0; i < 2; i++) {
        ogs_snprintf(body, sizeof(body), PART, service_id, i + 1, context[i]);
        receive_request("POST", MBS_SESSIONS, body, NULL);
        mb_upf_accept_all();
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
        ogs_assert(answer.location);
        ogs_cpystrn(part[i], strstr(answer.location, MBS_SESSIONS), sizeof(part[i]));
    }
    receive_request("DELETE", part[0], NULL, NULL);
    mb_upf_accept_all();
    CHECK(subscribe(service_id, "{\"eventType\":\"SECURITY_INFO\",\"immediateReportInd\":true,\"reportingMode\":"
                "\"CONTINUOUS\"}", "", uri, sizeof(uri)) == OGS_SBI_HTTP_STATUS_CREATED);
    json = answer_json();
    CHECK(jstr_is(json, KEY_LIST "a.mskId", "AQEBAQ=="));
    cJSON_Delete(json);
    receive_request("DELETE", part[1], NULL, NULL);
    mb_upf_accept_all();
    forget_sent();
}

/* TS 23.247 V19.3.0 clause 6.5.2: "In SNPN (Stand-alone Non-Public Network), TMGI is used together with NID (Network Identifier)
 * defined in TS 23.003 [12] to identify an MBS Session." */
static void test_session_of_an_snpn(void)
{
#define SUBSCRIPTION_WITH_NID "{\"subscription\":{\"nfcInstanceId\":\"smf-2\",\"mbsSessionId\":{\"tmgi\":{" \
    "\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}},\"nid\":\"%s\"},\"notifyUri\":" \
    "\"http://127.0.0.5:7777" NOTIFY_PATH "\",\"eventList\":[{\"eventType\":\"STATUS_INFO\",\"reportingMode\":\"CONTINUOUS\"}]}}"
    test_session_t session;
    char body[1024];
    cJSON *json = NULL;

    smf_self()->nid = ogs_strdup("0000007ed9d");
    session = create_session("MULTICAST", "000001", NULL);
    ogs_snprintf(body, sizeof(body), SUBSCRIPTION_WITH_NID, session.service_id, "0000007ed9e");
    CHECK(receive_request("POST", SUBSCRIPTIONS, body, NULL) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    ogs_snprintf(body, sizeof(body), SUBSCRIPTION_WITH_NID, session.service_id, "0000007ED9D");
    CHECK(receive_request("POST", SUBSCRIPTIONS, body, NULL) == OGS_SBI_HTTP_STATUS_CREATED);
    json = answer_json();
    CHECK(jstr_is(json, "subscription.mbsSessionId.nid", "0000007ed9d"));
    cJSON_Delete(json);
    release_session(&session);
    forget_sent();
    ogs_free(smf_self()->nid);
    smf_self()->nid = NULL;

    session = create_session("MULTICAST", "000001", NULL);
    ogs_snprintf(body, sizeof(body), SUBSCRIPTION_WITH_NID, session.service_id, "0000007ed9d");
    CHECK(receive_request("POST", SUBSCRIPTIONS, body, NULL) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    release_session(&session);
    forget_sent();
}

/* TS 29.500 V19.6.0 clause 6.10.9.1: the notification goes to the Location of the redirection. That of a 308 Permanent
 * Redirect is the notification URI from then on. */
static void test_the_consumer_redirects(void)
{
    test_session_t session = create_session("MULTICAST", "000001", NULL);

    CHECK(subscribe(session.service_id, "{\"eventType\":\"STATUS_INFO\"}", "", NULL, 0) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(patch(session.uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"INACTIVE\"}]") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    answer_sent(find_sent("POST", "127.0.0.5:7777" NOTIFY_PATH), OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT,
            "http://127.0.0.6:7777" NOTIFY_PATH, NULL);
    CHECK(num_of_notifications() == 2 && strcmp(sent[num_of_sent - 1].uri, "http://127.0.0.6:7777" NOTIFY_PATH) == 0);
    answer_sent(&sent[num_of_sent - 1], OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    forget_sent();
    CHECK(patch(session.uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"ACTIVE\"}]") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    answer_sent(find_sent("POST", "127.0.0.5:7777" NOTIFY_PATH), OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT,
            "http://127.0.0.7:7777/moved", NULL);
    answer_sent(find_sent("POST", "http://127.0.0.7:7777/moved"), OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    forget_sent();
    patch(session.uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"INACTIVE\"}]");
    CHECK(num_of_sent == 1 && find_sent("POST", "http://127.0.0.7:7777/moved"));
    release_session(&session);
    forget_sent();
}

/* The same of the StatusNotify that tells the delivery status of a broadcast session */
static void test_a_status_subscriber_redirects(void)
{
    test_session_t session = create_session("BROADCAST", "000001", NULL);
    char body[512];

    ogs_snprintf(body, sizeof(body), "{\"subscription\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{"
            "\"mcc\":\"999\",\"mnc\":\"70\"}}},\"eventList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}],\"notifyUri\":"
            "\"http://127.0.0.5:7777" NOTIFY_PATH "\"}}", session.service_id);
    receive_request("POST", MBS_SESSIONS "/subscriptions", body, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    smf_mbs_sess_report_broadcast_delivery_status(ogs_list_last(&smf_self()->smf_mbs_sess_list),
            OpenAPI_broadcast_delivery_status_STARTED);
    answer_sent(find_sent("POST", "127.0.0.5:7777" NOTIFY_PATH), OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT,
            "http://127.0.0.7:7777/moved", NULL);
    CHECK(find_sent("POST", "http://127.0.0.7:7777/moved") != NULL);
    answer_sent(find_sent("POST", "http://127.0.0.7:7777/moved"), OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    forget_sent();
    release_session(&session);
    CHECK(find_sent("POST", "http://127.0.0.7:7777/moved") != NULL);
    forget_sent();
}

/* The Apply Action that the only request to the MB-UPF gives, 0 without a request */
static uint16_t apply_action_asked(void)
{
    ogs_pfcp_tlv_update_far_t *far = NULL;
    uint16_t action = 0;

    CHECK(num_of_pfcp_sent <= 1);
    if (num_of_pfcp_sent && pfcp_sent[0].message->h.type == OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE) {
        far = &pfcp_sent[0].message->pfcp_session_modification_request.update_far[0];
        action = far->presence && far->apply_action.presence ? far->apply_action.u16 : 0;
    }
    mb_upf_accept_all();
    return action;
}

/* TS 23.247 V19.3.0 clause 7.2.2.2: “if the SMF is the last remaining SMF that is subscribed for the MBS Session
 * notification from the MB-SMF, i.e. if it is the last UE leaving the MBS session, the MB-SMF requests the MB-UPF to stop
 * forwarding the multicast MBS session data” (step 12) */
static void test_the_last_smf_unsubscribes(void)
{
#define SSM_SESSION(more) "{\"mbsSession\":{\"tmgiAllocReq\":true,\"serviceType\":\"MULTICAST\",\"mbsSessionId\":{\"ssm\":" \
    "{\"sourceIpAddr\":{\"ipv4Addr\":\"192.0.2.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}" more "}}"
    const char *events = "{\"eventType\":\"STATUS_INFO\",\"reportingMode\":\"CONTINUOUS\"}";
    char uri[128], first[128] = "", second[128] = "", tmgi[8] = "";
    smf_mbs_sess_t *mbs_sess = NULL;
    cJSON *json = NULL;
    int tunnel;

    for (tunnel = 0; tunnel < 2; tunnel++) {
        receive_request("POST", MBS_SESSIONS, tunnel ? SSM_SESSION(",\"ingressTunAddrReq\":true") : SSM_SESSION(""), NULL);
        mb_upf_accept_all();
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location);
        ogs_assert(answer.location);
        ogs_cpystrn(uri, strstr(answer.location, MBS_SESSIONS), sizeof(uri));
        json = answer_json();
        ogs_assert(jpath(json, "mbsSession.tmgi.mbsServiceId"));
        ogs_cpystrn(tmgi, jpath(json, "mbsSession.tmgi.mbsServiceId")->valuestring, sizeof(tmgi));
        cJSON_Delete(json);
        mbs_sess = smf_mbs_sess_find_by_mbs_session_ref(strrchr(uri, '/') + 1);
        ogs_assert(mbs_sess);

        CHECK(subscribe(tmgi, events, "", first, sizeof(first)) == OGS_SBI_HTTP_STATUS_CREATED);
        CHECK(subscribe(tmgi, events, "", second, sizeof(second)) == OGS_SBI_HTTP_STATUS_CREATED);
        CHECK(receive_request("DELETE", first, NULL, NULL) == OGS_SBI_HTTP_STATUS_NO_CONTENT && num_of_pfcp_sent == 0);
        CHECK(receive_request("DELETE", second, NULL, NULL) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        if (tunnel) {
            /* unicast transport from the content provider: nothing is asked */
            CHECK(num_of_pfcp_sent == 0);
            receive_request("DELETE", uri, NULL, NULL);
            mb_upf_accept_all();
            forget_sent();
            break;
        }
        CHECK(apply_action_asked() == OGS_PFCP_APPLY_ACTION_DROP);

        /* an activation does not make it forward; the next SMF does */
        CHECK(patch(uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"INACTIVE\"}]") ==
                OGS_SBI_HTTP_STATUS_NO_CONTENT);
        receive_request("PATCH", uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"ACTIVE\"}]",
                OGS_SBI_CONTENT_PATCH_TYPE);
        CHECK(apply_action_asked() == 0);
        CHECK(subscribe(tmgi, events, "", first, sizeof(first)) == OGS_SBI_HTTP_STATUS_CREATED);
        CHECK(apply_action_asked() == OGS_PFCP_APPLY_ACTION_FSSM);

        /* a joined UE of this SMF counts as one */
        smf_mbs_sess_add_joined_ue(mbs_sess, 77);
        CHECK(receive_request("DELETE", first, NULL, NULL) == OGS_SBI_HTTP_STATUS_NO_CONTENT && num_of_pfcp_sent == 0);
        smf_mbs_sess_remove_joined_ue(mbs_sess, 77);
        CHECK(apply_action_asked() == OGS_PFCP_APPLY_ACTION_DROP);
        smf_mbs_sess_add_joined_ue(mbs_sess, 77);
        CHECK(apply_action_asked() == OGS_PFCP_APPLY_ACTION_FSSM);
        smf_mbs_sess_remove_joined_ue(mbs_sess, 77);
        mb_upf_accept_all();
        receive_request("DELETE", uri, NULL, NULL);
        mb_upf_accept_all();
        forget_sent();
    }
}

/* The answers of a consumer to a notification, and whether TS 29.500 V19.7.1 clause 6.2.3 ends the subscription with them */
static const struct {
    int status;
    const char *body;
    bool ends;
} notification_answers[] = {
    { 503, "{\"status\":503,\"cause\":\"NF_CONGESTION\"}", false },
    { 400, "{\"status\":400,\"cause\":\"MANDATORY_IE_INCORRECT\"}", false },
    { 400, NULL, false },
    { 400, "{\"status\":400,\"cause\":\"RESOURCE_CONTEXT_NOT_FOUND\"}", true },
    { 404, "{\"status\":404,\"cause\":\"SUBSCRIPTION_NOT_FOUND\"}", true },
    { 404, NULL, true },
};

static void test_the_consumer_forgot_the_subscription(void)
{
    test_session_t session = create_session("MULTICAST", "000001", NULL);
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(notification_answers); i++) {
        char uri[128] = "";

        CHECK(subscribe(session.service_id, "{\"eventType\":\"STATUS_INFO\"}", "", uri, sizeof(uri)) == 201);
        patch(session.uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"INACTIVE\"}]");
        CHECK(num_of_notifications() == 1);
        answer_sent(find_sent("POST", NOTIFY_PATH), notification_answers[i].status, NULL, notification_answers[i].body);
        forget_sent();
        patch(session.uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"ACTIVE\"}]");
        CHECK(num_of_notifications() == (notification_answers[i].ends ? 0 : 1));
        forget_sent();
        CHECK(receive_request("DELETE", uri, NULL, NULL) == (notification_answers[i].ends ? 404 : 204));
    }
    release_session(&session);
    forget_sent();
}

/* The one that forgot was the last SMF of the MBS session: the MB-UPF stops forwarding, as when it unsubscribes */
static void test_the_last_smf_forgot_the_subscription(void)
{
    char uri[128], subscription[128] = "", tmgi[8] = "";
    cJSON *json = NULL;

    receive_request("POST", MBS_SESSIONS, SSM_SESSION(""), NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location);
    ogs_assert(answer.location);
    ogs_cpystrn(uri, strstr(answer.location, MBS_SESSIONS), sizeof(uri));
    json = answer_json();
    ogs_assert(jpath(json, "mbsSession.tmgi.mbsServiceId"));
    ogs_cpystrn(tmgi, jpath(json, "mbsSession.tmgi.mbsServiceId")->valuestring, sizeof(tmgi));
    cJSON_Delete(json);
    CHECK(subscribe(tmgi, "{\"eventType\":\"STATUS_INFO\"}", "", subscription, sizeof(subscription)) == 201);
    receive_request("PATCH", uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"INACTIVE\"}]",
            OGS_SBI_CONTENT_PATCH_TYPE);
    mb_upf_accept_all();
    receive_request("PATCH", uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"ACTIVE\"}]",
            OGS_SBI_CONTENT_PATCH_TYPE);
    CHECK(apply_action_asked() == OGS_PFCP_APPLY_ACTION_FSSM);
    CHECK(num_of_notifications() > 0);
    answer_sent(find_sent("POST", NOTIFY_PATH), 404, NULL, NULL);
    CHECK(apply_action_asked() == OGS_PFCP_APPLY_ACTION_DROP);
    receive_request("DELETE", uri, NULL, NULL);
    mb_upf_accept_all();
    forget_sent();
}

static void test_a_status_subscriber_forgot_the_subscription(void)
{
    test_session_t session = create_session("BROADCAST", "000001", NULL);
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(notification_answers); i++) {
        char body[512], uri[128];

        ogs_snprintf(body, sizeof(body), "{\"subscription\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{"
                "\"mcc\":\"999\",\"mnc\":\"70\"}}},\"eventList\":[{\"eventType\":\"BROADCAST_DELIVERY_STATUS\"}],"
                "\"notifyUri\":\"http://127.0.0.5:7777" NOTIFY_PATH "\"}}", session.service_id);
        receive_request("POST", MBS_SESSIONS "/subscriptions", body, NULL);
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location);
        ogs_cpystrn(uri, strstr(answer.location, MBS_SESSIONS), sizeof(uri));
        smf_mbs_sess_report_broadcast_delivery_status(ogs_list_last(&smf_self()->smf_mbs_sess_list),
                OpenAPI_broadcast_delivery_status_STARTED);
        CHECK(num_of_notifications() == 1);
        answer_sent(find_sent("POST", NOTIFY_PATH), notification_answers[i].status, NULL, notification_answers[i].body);
        forget_sent();
        CHECK(receive_request("DELETE", uri, NULL, NULL) == (notification_answers[i].ends ? 404 : 204));
    }
    release_session(&session);
    forget_sent();
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_subscription_gives_the_context();
    test_events_are_notified();
    test_one_time_reporting();
    test_subscriptions_that_are_refused();
    test_subscription_is_modified_and_deleted();
    test_subscription_expires();
    test_location_dependent_session();
    test_security_context();
    test_security_of_a_location_dependent_session();
    test_session_of_an_snpn();
    test_the_consumer_redirects();
    test_a_status_subscriber_redirects();
    test_the_last_smf_unsubscribes();
    test_the_consumer_forgot_the_subscription();
    test_the_last_smf_forgot_the_subscription();
    test_a_status_subscriber_forgot_the_subscription();

    printf("smf-mbs-context: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
