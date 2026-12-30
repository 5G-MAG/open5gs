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

/* Nnef_MBSUserService and Nnef_MBSUserDataIngestSession, with a fake MBSF (TS 29.522 clause 5.26, clause 5.27) */

#include "nef-fixture.h"

#define SERVICES "/3gpp-mbs-us/v1/mbs-user-services"
#define SESSIONS "/3gpp-mbs-ud-ingest/v1/sessions"
#define SUBSCRIPTIONS "/3gpp-mbs-ud-ingest/v1/status-subscriptions"
#define NORTHBOUND "http://127.0.0.122:7777"

#define MBSF "http://127.0.0.40:7777"
#define MBSF_ID "7a1f0c4e-0001-41f0-8000-00000000000f"
#define MBSF_SERVICE MBSF "/nmbsf-mbs-us/v1/mbs-user-services/us-7"
#define MBSF_SESSION MBSF "/nmbsf-mbs-ud-ingest/v1/sessions/in-7"
#define MBSF_SUBSCRIPTION MBSF "/nmbsf-mbs-ud-ingest/v1/status-subscriptions/su-7"
#define AF_URI "http://127.0.0.30:8080/ingest"

#define PLMN "{'mcc':'999','mnc':'70'}"
#define TMGI(id) "{'mbsServiceId':'" id "','plmnId':" PLMN "}"
#define TAI(tac) "{'plmnId':" PLMN ",'tac':'" tac "'}"
#define PLACES(streets) "{'civicAddressList':[" streets "]}"
#define STREET(name) "{'country':'ES','A3':'Valencia','A6':'" name "'}"

#define SERVICE "'extServiceIds':['urn:x:1'],'servType':'BROADCAST','servClass':'urn:oma:bcast:oma_bsc:sc:1.0'," \
    "'servAnnModes':['PASSED_BACK'],'servNameDescs':[{'language':'en','servName':'News'}]"
#define OBJECT "'distrMethod':'OBJECT','maxContBitRate':'1 Mbps','objDistrInfo':{'operatingMode':'SINGLE'," \
    "'objAcqMethod':'PULL','objAcqIds':['a.bin'],'objIngUri':'http://127.0.0.30/'}"

static const char config[] =
    /* this API does not tell which AF it is: some of them must have it */
    "  af:\n"
    "    - id: af-1\n"
    "      service_name: [ 3gpp-mb-us, 3gpp-mb-ud-ingest ]\n"
    "  area:\n"
    "    - tai:\n"
    "        plmn_id: { mcc: 999, mnc: 70 }\n"
    "        tac: 1\n"
    "      civic_address: { country: ES, A3: Valencia, A6: Camino de Vera }\n"
    "    - tai:\n"
    "        plmn_id: { mcc: 999, mnc: 70 }\n"
    "        tac: 2\n"
    "      civic_address: { country: ES, A3: Valencia, A6: Colon }\n"
    "    - tai:\n"
    "        plmn_id: { mcc: 999, mnc: 70 }\n"
    "        tac: 3\n"
    "      geographic_area: { circle: { lat: 39.48, lon: -0.34, radius: 5000 } }\n"
    "      ntn: true\n"
    "    - tai:\n"
    "        plmn_id: { mcc: 999, mnc: 70 }\n"
    "        tac: 4\n"
    "      geographic_area: { circle: { lat: -33.9, lon: 18.4, radius: 5000 } }\n"
    "      ntn: false\n";

static int status_of(ogs_pool_id_t s)
{
    return response_of(s) ? response_of(s)->status : 0;
}

static char *path_of(ogs_pool_id_t s)
{
    sent_t *r = response_of(s);

    CHECK(r && r->status == 201 && r->location && !strncmp(r->location, NORTHBOUND, strlen(NORTHBOUND)));
    return strdup(r && r->location ? r->location + strlen(NORTHBOUND) : "/");
}

static const char *id_of(const char *path)
{
    return strrchr(path, '/') + 1;
}

static char *have_service(void)
{
    ogs_pool_id_t s = af_sends("POST", SERVICES, "{" SERVICE "}");

    answer_from(next_request(), MBSF_ID, 201, "{" SERVICE "}", MBSF_SERVICE);
    return path_of(s);
}

/* A session of the service, with these distribution sessions */
static char *have_session(const char *service, const char *sessions)
{
    ogs_pool_id_t s = af_sends("POST", SESSIONS,
            fmt("{'mbsUserServId':'%s','mbsDisSessInfos':{%s},'suppFeat':'1C'}", id_of(service), sessions));

    answer_from(next_request(), MBSF_ID, 201,
            fmt("{'mbsUserServId':'us-7','mbsDisSessInfos':{%s},'suppFeat':'d'}", sessions), MBSF_SESSION);
    return path_of(s);
}

static void delete(char *path)
{
    ogs_pool_id_t s = af_sends("DELETE", path, NULL);

    answer(next_request(), 204, NULL, NULL);
    CHECK(status_of(s) == 204);
    free(path);
}

static void test_user_service(void)
{
    ogs_pool_id_t s;
    sent_t *r;
    char *path;

    s = af_sends("POST", SERVICES, "{" SERVICE ",'suppFeat':'0'}");
    r = next_request();
    CHECK(r && !strcmp(r->method, "POST") && !strcmp(r->uri, "nmbsf-mbs-us/v1/mbs-user-services"));
    CHECK(has(r, "", "{" SERVICE "}"));
    CHECK(!response_of(s));
    answer_from(r, MBSF_ID, 201, "{" SERVICE "}", MBSF_SERVICE);
    path = path_of(s);
    CHECK(!strncmp(path, SERVICES "/", strlen(SERVICES "/")));
    CHECK(has(response_of(s), "", "{" SERVICE ",'suppFeat':'0'}"));

    /* the MBSF is asked for it */
    s = af_sends("GET", path, NULL);
    r = next_request();
    CHECK(r && !strcmp(r->method, "GET") && !strcmp(r->uri, MBSF_SERVICE));
    answer(r, 200, "{" SERVICE ",'mainServLang':'es'}", NULL);
    CHECK(status_of(s) == 200);
    CHECK(has(response_of(s), "/mainServLang", "'es'"));
    s = af_sends("GET", SERVICES, NULL);
    CHECK(has(response_of(s), "", "[{" SERVICE ",'mainServLang':'es','suppFeat':'0'}]"));

    s = af_sends("PATCH", path, "{'servClass':'urn:other','mainServLang':null,'servType':'MULTICAST'}");
    r = next_request();
    CHECK(r && !strcmp(r->method, "PATCH") && !strcmp(r->uri, MBSF_SERVICE));
    CHECK(r && !strcmp(r->content_type, "application/merge-patch+json"));
    CHECK(has(r, "", "{'servClass':'urn:other','mainServLang':null}"));
    answer(r, 204, NULL, NULL);
    CHECK(status_of(s) == 204);
    s = af_sends("GET", SERVICES, NULL);
    CHECK(has(response_of(s), "/0/servClass", "'urn:other'"));
    CHECK(has(response_of(s), "/0/mainServLang", NULL));

    s = af_sends("PATCH", path, "{'servAnnModes':[]}");
    CHECK(status_of(s) == 400);
    s = af_sends("PUT", path, "{" SERVICE "}");
    r = next_request();
    CHECK(r && !strcmp(r->method, "PUT") && has(r, "", "{" SERVICE "}"));
    answer(r, 200, "{" SERVICE "}", NULL);
    CHECK(status_of(s) == 200);

    s = af_sends("DELETE", path, NULL);
    r = next_request();
    CHECK(r && !strcmp(r->method, "DELETE") && !strcmp(r->uri, MBSF_SERVICE));
    answer(r, 403, NULL, NULL);
    CHECK(status_of(s) == 403);
    delete(path);
    s = af_sends("GET", SERVICES, NULL);
    CHECK(has(response_of(s), "", "[]"));
}

static void test_user_service_with_errors(void)
{
    static const struct {
        const char *body, *cause, *param;
    } cases[] = {
        { "{'servType':'BROADCAST'}", "'MANDATORY_IE_MISSING'", "'/extServiceIds'" },
        { "{'extServiceIds':['urn:x:1'],'servType':'BROADCAST','servClass':'urn:x','servAnnModes':['PASSED_BACK'],"
            "'servNameDescs':[{'language':'en'}]}", "'MANDATORY_IE_MISSING'", "'/servNameDescs/0/servName'" },
    };
    ogs_pool_id_t s;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        s = af_sends("POST", SERVICES, cases[i].body);
        CHECK(status_of(s) == 400);
        CHECK(has(response_of(s), "/cause", cases[i].cause));
        CHECK(has(response_of(s), "/invalidParams/0/param", cases[i].param));
    }

    s = af_sends("POST", SERVICES, "{" SERVICE "}");
    answer_nothing(next_request());
    CHECK(status_of(s) == 504);
    s = af_sends("POST", SERVICES, "{" SERVICE "}");
    lose_stream(s);
    answer_from(next_request(), MBSF_ID, 201, "{" SERVICE "}", MBSF_SERVICE);
    answer(next_request(), 204, NULL, NULL);
    s = af_sends("GET", SERVICES, NULL);
    CHECK(has(response_of(s), "", "[]"));
}

static void test_ingest_session(void)
{
    char *service = have_service(), *path;
    const char *id = id_of(service);
    ogs_pool_id_t s;
    sent_t *r;

    s = af_sends("POST", SESSIONS, fmt("{'mbsUserServId':'%s','mbsDisSessInfos':{'a':{" OBJECT ","
            "'mbsDistSessionId':'x','extTgtServAreas':" PLACES(STREET("Camino de Vera") "," STREET("Colon")) "},"
            "'b':{" OBJECT ",'associatedSessionId':'net'}},"
            "'actPeriods':[{'startTime':'2099-01-01T00:00:00Z','stopTime':'2099-01-01T01:00:00Z'}],"
            "'suppFeat':'1C'}", id));
    r = next_request();
    CHECK(r && !strcmp(r->method, "POST") && !strcmp(r->uri, "nmbsf-mbs-ud-ingest/v1/sessions"));
    /* in the MBSF of its MBS User Service */
    CHECK(r && r->target && !strcmp(r->target, MBSF_ID));
    CHECK(has(r, "", "{'mbsUserServId':'us-7','mbsDisSessInfos':{'a':{" OBJECT ","
            "'tgtServAreas':{'taiList':[" TAI("000001") "," TAI("000002") "]}},"
            "'b':{" OBJECT ",'associatedSessionId':'net'}},"
            "'actPeriods':[{'startTime':'2099-01-01T00:00:00Z','stopTime':'2099-01-01T01:00:00Z'}],"
            /* the same features have other numbers in the MBSF */
            "'suppFeat':'d'}"));
    /* this MBSF does not have MBSPatchEnh; only one of the distribution sessions was created */
    answer_from(r, MBSF_ID, 201, "{'mbsUserServId':'us-7','mbsDisSessInfos':{'a':{" OBJECT ","
            "'mbsDistSessionId':'d1','mbsDistSessState':'INACTIVE','mbsSessionId':{'tmgi':" TMGI("0000a1") "},"
            "'tgtServAreas':{'taiList':[" TAI("000001") "," TAI("000002") "]}}},"
            "'failedDistSessions':{'causes':{'b':{'cause':'MBS_SERVICE_INFO_NOT_AUTHORIZED'}}},'suppFeat':'5'}",
            MBSF_SESSION);
    path = path_of(s);
    r = response_of(s);
    CHECK(has(r, "/mbsUserServId", fmt("'%s'", id)) && has(r, "/suppFeat", "'c'"));
    CHECK(has(r, "/mbsDisSessInfos/a/mbsDistSessionId", "'d1'"));
    CHECK(has(r, "/mbsDisSessInfos/a/mbsSessionId/tmgi", TMGI("0000a1")));
    CHECK(has(r, "/mbsDisSessInfos/a/tgtServAreas", NULL));
    CHECK(has(r, "/mbsDisSessInfos/a/extTgtServAreas", PLACES(STREET("Camino de Vera") "," STREET("Colon"))));
    CHECK(has(r, "/failedDistSessions/causes/b/cause", "'MBS_SERVICE_INFO_NOT_AUTHORIZED'"));

    s = af_sends("GET", path, NULL);
    r = next_request();
    CHECK(r && !strcmp(r->uri, MBSF_SESSION));
    answer(r, 200, "{'mbsUserServId':'us-7','mbsDisSessInfos':{'a':{" OBJECT ","
            "'mbsDistSessState':'ACTIVE','tgtServAreas':{'taiList':[" TAI("000001") "]}}}}", NULL);
    CHECK(status_of(s) == 200);
    CHECK(has(response_of(s), "/mbsDisSessInfos/a/mbsDistSessState", "'ACTIVE'"));
    CHECK(has(response_of(s), "/mbsDisSessInfos/a/tgtServAreas", NULL));
    CHECK(has(response_of(s), "/mbsUserServId", fmt("'%s'", id)) && has(response_of(s), "/suppFeat", "'c'"));

    /* without MBSPatchEnh no distribution session can be removed */
    s = af_sends("PATCH", path, "{'mbsDisSessInfos':{'a':null}}");
    CHECK(status_of(s) == 400);
    CHECK(has(response_of(s), "/cause", "'OPTIONAL_IE_INCORRECT'"));
    CHECK(!next_request());

    delete(path);
    delete(service);
}

static void test_ingest_session_update(void)
{
    char *service = have_service();
    char *path = have_session(service, "'a':{" OBJECT ",'mbsDistSessionId':'d1'},'b':{" OBJECT "}");
    ogs_pool_id_t s;
    sent_t *r;

    s = af_sends("PATCH", path, "{'mbsDisSessInfos':{'a':{'extTgtServAreas':" PLACES(STREET("Colon")) "},'b':null,"
            "'c':{" OBJECT "}}}");
    r = next_request();
    CHECK(r && !strcmp(r->method, "PATCH") && !strcmp(r->uri, MBSF_SESSION));
    /* with what the type of the distribution sessions has as mandatory */
    CHECK(has(r, "", "{'mbsDisSessInfos':{'a':{'distrMethod':'OBJECT','maxContBitRate':'1 Mbps',"
            "'tgtServAreas':{'taiList':[" TAI("000002") "]}},'b':null,'c':{" OBJECT "}}}"));
    answer(r, 200, "{'mbsUserServId':'us-7','mbsDisSessInfos':{'a':{" OBJECT ","
            "'tgtServAreas':{'taiList':[" TAI("000002") "]}},'c':{" OBJECT "}},"
            "'mbsUserServiceAnmtUrl':'http://127.0.0.40/an',"
            "'redMbsServAreaInfo':{'a':{'reducedMbsServArea':{'taiList':[" TAI("000002") "]}}}}", NULL);
    CHECK(status_of(s) == 200);
    r = response_of(s);
    CHECK(has(r, "/mbsDisSessInfos/b", NULL) && has(r, "/mbsDisSessInfos/c/distrMethod", "'OBJECT'"));
    CHECK(has(r, "/mbsUserServiceAnmtUrl", "'http://127.0.0.40/an'"));
    CHECK(has(r, "/redMbsServAreaInfo/a", "{'reducedExtMbsServArea':" PLACES(STREET("Colon")) "}"));

    /* the area goes away, and the periods change */
    s = af_sends("PATCH", path, "{'mbsDisSessInfos':{'a':{'extTgtServAreas':null}},"
            "'actPeriodsRepRule':{'startTime':'2099-01-01T00:00:00Z','duration':60,'repetitionInterval':3600}}");
    r = next_request();
    CHECK(has(r, "", "{'actPeriodsRepRule':{'startTime':'2099-01-01T00:00:00Z','duration':60,"
            "'repetitionInterval':3600},'mbsDisSessInfos':{'a':{'distrMethod':'OBJECT','maxContBitRate':'1 Mbps',"
            "'tgtServAreas':null}}}"));
    answer(r, 204, NULL, NULL);
    CHECK(status_of(s) == 204);

    s = af_sends("PATCH", path, "{'actPeriods':[{'startTime':'2099-01-01T00:00:00Z',"
            "'stopTime':'2099-01-01T01:00:00Z'}]}");
    CHECK(status_of(s) == 400);
    s = af_sends("PATCH", path, "{'mbsDisSessInfos':{'a':{'maxContBitRate':'fast'}}}");
    CHECK(status_of(s) == 400);
    CHECK(has(response_of(s), "/invalidParams/0/param", "'/mbsDisSessInfos/a/maxContBitRate'"));
    s = af_sends("PATCH", path, "{'mbsDisSessInfos':{'a':{'maxContBitRate':'1 Mbps'}}}");
    CHECK(status_of(s) == 204);
    CHECK(!next_request());

    /* a failure of the MBSF, with what failed in each distribution session */
    s = af_sends("PUT", path, fmt("{'mbsUserServId':'%s','mbsDisSessInfos':{'a':{" OBJECT ",'extTgtServAreas':"
            PLACES(STREET("Colon")) "}}}", id_of(service)));
    r = next_request();
    CHECK(r && !strcmp(r->method, "PUT") && has(r, "/mbsUserServId", "'us-7'"));
    answer(r, 403, "{'cause':'OVERLAPPING_MBS_SERVICE_AREA','causes':{'a':{'cause':'OVERLAPPING_MBS_SERVICE_AREA',"
            "'redMbsServArea':{'reducedMbsServArea':{'taiList':[{'plmnId':{'mcc':'999','mnc':'70'}}," TAI("000002") "]}}}}}", NULL);
    CHECK(status_of(s) == 403);
    CHECK(has(response_of(s), "/cause", "'OVERLAPPING_MBS_SERVICE_AREA'"));
    CHECK(has(response_of(s), "/causes/a/redMbsServArea/reducedExtMbsServArea", PLACES(STREET("Colon"))));
    CHECK(has(response_of(s), "/causes/a/redMbsServArea/reducedMbsServArea", NULL));

    delete(path);
    delete(service);
}

static void test_ingest_session_with_errors(void)
{
    static const struct {
        const char *session, *cause, *param;
    } cases[] = {
        { "", "'MANDATORY_IE_INCORRECT'", "'/mbsDisSessInfos'" },
        { "'a':{'distrMethod':'OBJECT'}", "'MANDATORY_IE_MISSING'", "'/mbsDisSessInfos/a/maxContBitRate'" },
        { "'a':{" OBJECT ",'pckDistrInfo':{'operatingMode':'PACKET_PROXY','pckIngMethod':'UNICAST',"
            "'ingEndpointAddrs':{}}}", "'OPTIONAL_IE_INCORRECT'", "'/mbsDisSessInfos/a/pckDistrInfo'" },
        /* only for a trusted AF */
        { "'a':{" OBJECT ",'tgtServAreas':{'taiList':[" TAI("000001") "]}}",
            "'OPTIONAL_IE_INCORRECT'", "'/mbsDisSessInfos/a/tgtServAreas'" },
    };
    char *service = have_service(), *multicast = NULL;
    ogs_pool_id_t s;
    sent_t *r = NULL;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        s = af_sends("POST", SESSIONS,
                fmt("{'mbsUserServId':'%s','mbsDisSessInfos':{%s}}", id_of(service), cases[i].session));
        CHECK(status_of(s) == 400);
        CHECK(has(response_of(s), "/cause", cases[i].cause));
        CHECK(has(response_of(s), "/invalidParams/0/param", cases[i].param));
    }

    s = af_sends("POST", SESSIONS, "{'mbsUserServId':'us-7','mbsDisSessInfos':{'a':{" OBJECT "}}}");
    CHECK(status_of(s) == 400);
    CHECK(has(response_of(s), "/invalidParams/0/param", "'/mbsUserServId'"));
    /* over NR NTN (TS 23.247 clause 6.21), and not */
    s = af_sends("POST", SESSIONS, fmt("{'mbsUserServId':'%s','mbsDisSessInfos':{'a':{" OBJECT ",'extTgtServAreas':"
            "{'geographicAreaList':[{'shape':'POINT','point':{'lat':39.48,'lon':-0.34}}]}},"
            "'b':{" OBJECT ",'extTgtServAreas':{'geographicAreaList':[{'shape':'POINT','point':{'lat':-33.9,'lon':18.4}}]}},"
            "'c':{" OBJECT ",'locationDependent':true,'extTgtServAreas':{'geographicAreaList':[{'shape':'POINT','point':"
            "{'lat':39.48,'lon':-0.34}}]}}}}", id_of(service)));
    r = next_request();
    CHECK(has(r, "/mbsDisSessInfos/a/tgtServAreas",
            "{'taiList':[" TAI("000003") "],'intendedServAreaList':['gxwTHT/hDQAAgA==']}"));
    CHECK(has(r, "/mbsDisSessInfos/b/tgtServAreas", "{'taiList':[" TAI("000004") "]}"));
    CHECK(has(r, "/mbsDisSessInfos/c/tgtServAreas", "{'taiList':[" TAI("000003") "]}"));
    answer(r, 403, NULL, NULL);
    CHECK(status_of(s) == 403);
    s = af_sends("POST", SERVICES, "{'extServiceIds':['urn:x:2'],'servType':'MULTICAST','servClass':'urn:x',"
            "'servAnnModes':['PASSED_BACK'],'servNameDescs':[{'language':'en','servName':'News'}]}");
    answer_from(next_request(), MBSF_ID, 201, "{'extServiceIds':['urn:x:2'],'servType':'MULTICAST','servClass':'urn:x',"
            "'servAnnModes':['PASSED_BACK'],'servNameDescs':[{'language':'en','servName':'News'}]}", MBSF_SERVICE);
    multicast = path_of(s);
    s = af_sends("POST", SESSIONS, fmt("{'mbsUserServId':'%s','mbsDisSessInfos':{'a':{" OBJECT ",'extTgtServAreas':"
            "{'geographicAreaList':[{'shape':'POINT','point':{'lat':39.48,'lon':-0.34}}]}}}}", id_of(multicast)));
    r = next_request();
    CHECK(has(r, "/mbsDisSessInfos/a/tgtServAreas", "{'taiList':[" TAI("000003") "]}"));
    answer(r, 403, NULL, NULL);
    CHECK(status_of(s) == 403);
    delete(multicast);
    /* the cause is of the feature MBSErrorHandling */
    s = af_sends("POST", SESSIONS, fmt("{'mbsUserServId':'%s','mbsDisSessInfos':{'a':{" OBJECT ","
            "'extTgtServAreas':" PLACES("{'country':'FR'}") "}},'suppFeat':'8'}", id_of(service)));
    CHECK(status_of(s) == 403 && has(response_of(s), "/cause", "'MBS_SERVICE_AREA_NOT_SUPPORTED'"));
    s = af_sends("POST", SESSIONS, fmt("{'mbsUserServId':'%s','mbsDisSessInfos':{'a':{" OBJECT ","
            "'extTgtServAreas':" PLACES("{'country':'FR'}") "}}}", id_of(service)));
    CHECK(status_of(s) == 403 && has(response_of(s), "/cause", NULL));
    CHECK(!next_request());

    delete(service);
}

static void test_status_subscription(void)
{
    char *service = have_service(), *session = have_session(service, "'a':{" OBJECT "}"), *path, *uri;
    ogs_pool_id_t s;
    sent_t *r, *n;

    s = af_sends("POST", SUBSCRIPTIONS, "{'mbsIngSessionId':'in-7','eventSubscs':[{'statusEvent':'SESSION_STARTED'}],"
            "'notifUri':'" AF_URI "'}");
    CHECK(status_of(s) == 400);
    CHECK(has(response_of(s), "/invalidParams/0/param", "'/mbsIngSessionId'"));

    s = af_sends("POST", SUBSCRIPTIONS, fmt("{'mbsIngSessionId':'%s',"
            "'eventSubscs':[{'statusEvent':'SESSION_STARTED','mbsDistSessionId':'d1'}],'notifUri':'" AF_URI "'}",
            id_of(session)));
    r = next_request();
    CHECK(r && !strcmp(r->uri, "nmbsf-mbs-ud-ingest/v1/status-subscriptions"));
    CHECK(r && r->target && !strcmp(r->target, MBSF_ID));
    CHECK(has(r, "/mbsIngSessionId", "'in-7'"));
    uri = strdup(string_at(r, "/notifUri"));
    CHECK(!strncmp(uri, "http://127.0.0.21:7777/nnef-callback/v1/", 40));
    answer_from(r, MBSF_ID, 201, fmt("{'mbsIngSessionId':'in-7','eventSubscs':[{'statusEvent':'SESSION_STARTED',"
            "'mbsDistSessionId':'d1'}],'notifUri':'%s'}", uri), MBSF_SUBSCRIPTION);
    path = path_of(s);
    CHECK(has(response_of(s), "", fmt("{'mbsIngSessionId':'%s','eventSubscs':[{'statusEvent':'SESSION_STARTED',"
            "'mbsDistSessionId':'d1'}],'notifUri':'" AF_URI "'}", id_of(session))));

    s = give_request("POST", uri, "application/json", "{'mbsIngSessionId':'in-7','eventNotifs':["
            "{'statusEvent':'SESSION_STARTED','mbsDisSessionId':'d1','timeStamp':'2026-01-01T00:00:00Z'}]}");
    CHECK(status_of(s) == 204);
    n = next_notification();
    CHECK(n && !strcmp(n->uri, AF_URI));
    CHECK(has(n, "", fmt("{'mbsIngSessionId':'%s','eventNotifs':[{'statusEvent':'SESSION_STARTED',"
            "'mbsDisSessionId':'d1','timeStamp':'2026-01-01T00:00:00Z'}]}", id_of(session))));
    af_answers(n, 204, NULL);
    s = give_request("POST", uri, "application/json", "{'mbsIngSessionId':'in-7','eventNotifs':[]}");
    CHECK(status_of(s) == 400);

    /* the AF moves: the MBSF does not have to know it */
    s = af_sends("PATCH", path, "{'notifUri':'http://127.0.0.31:8080/ingest'}");
    CHECK(status_of(s) == 204);
    CHECK(!next_request());
    s = af_sends("PATCH", path, "{'eventSubscs':[{'statusEvent':'SESSION_RELEASED'}]}");
    r = next_request();
    CHECK(has(r, "", "{'eventSubscs':[{'statusEvent':'SESSION_RELEASED'}]}"));
    answer(r, 204, NULL, NULL);
    CHECK(status_of(s) == 204);
    s = give_request("POST", uri, "application/json", "{'mbsIngSessionId':'in-7','eventNotifs':["
            "{'statusEvent':'SESSION_RELEASED','timeStamp':'2026-01-01T00:00:00Z'}]}");
    CHECK(status_of(s) == 204);
    n = next_notification();
    CHECK(n && !strcmp(n->uri, "http://127.0.0.31:8080/ingest"));
    af_answers(n, 204, NULL);

    s = af_sends("GET", path, NULL);
    r = next_request();
    CHECK(r && !strcmp(r->uri, MBSF_SUBSCRIPTION));
    answer(r, 200, "{'mbsIngSessionId':'in-7','eventSubscs':[{'statusEvent':'SESSION_RELEASED'}],"
            "'notifUri':'http://127.0.0.21:7777/x'}", NULL);
    CHECK(has(response_of(s), "/notifUri", "'http://127.0.0.31:8080/ingest'"));

    delete(path);
    s = give_request("POST", uri, "application/json", "{'mbsIngSessionId':'in-7','eventNotifs':["
            "{'statusEvent':'SESSION_RELEASED','timeStamp':'2026-01-01T00:00:00Z'}]}");
    CHECK(status_of(s) == 404);
    free(uri);
    delete(session);
    delete(service);
}

static void test_apis_that_no_af_may_use(void)
{
    static const char af[] = "[{'id':'af-1','service_name':'3gpp-mbs-session'}]";
    cJSON *list = nef_self()->af_list, *other = NULL;
    char *json = strdup(af), *c;

    for (c = json; *c; c++)
        if (*c == '\'') *c = '"';
    other = cJSON_Parse(json);
    nef_self()->af_list = other;
    CHECK(status_of(af_sends("POST", SERVICES, "{" SERVICE "}")) == 403);
    CHECK(status_of(af_sends("GET", SESSIONS, NULL)) == 403);
    nef_self()->af_list = list;
    cJSON_Delete(other);
    free(json);
}

int main(void)
{
    fixture_setup(config);

    test_user_service();
    test_user_service_with_errors();
    test_ingest_session();
    test_ingest_session_update();
    test_ingest_session_with_errors();
    test_status_subscription();
    test_apis_that_no_af_may_use();
    CHECK(num_of_unseen() == 0);

    fixture_teardown();

    printf("nef-mbs-ingest: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
