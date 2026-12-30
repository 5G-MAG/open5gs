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

/* Nnef_MBSSession: the sessions, their policy authorization and the events (TS 29.522 clause 5.20) */

#include "bounded.h"
#include "nef-fixture.h"

#include <math.h>

#define SESSIONS "/3gpp-mbs-session/v1/mbs-sessions"
#define SUBSCRIPTIONS SESSIONS "/subscriptions"
#define NORTHBOUND "http://127.0.0.122:7777"

#define PLMN "{'mcc':'999','mnc':'70'}"
#define TMGI(id) "{'mbsServiceId':'" id "','plmnId':" PLMN "}"
#define TAI(tac) "{'plmnId':" PLMN ",'tac':'" tac "'}"
#define SERVICE_INFO(rate) "{'mbsMediaComps':{'1':{'mbsMedCompNum':1," \
    "'mbsFlowDescs':['permit out udp from any to 239.0.0.1 5000'],'mbsQoSReq':{'5qi':9,'maxBitRate':'" rate "'}}}}"
#define EVENTS "'eventList':[{'eventType':'MBS_REL_TMGI_EXPIRY'},{'eventType':'BROADCAST_DELIVERY_STATUS'}]"
#define AF_URI "http://127.0.0.30:8080/status"

#define SMF_A "7a1f0c4e-0001-41f0-8000-00000000000a"
#define SMF_SESSION "http://127.0.0.4:7777/nmbsmf-mbssession/v1/mbs-sessions/7"
#define SMF_SUBSCRIPTION "http://127.0.0.4:7777/nmbsmf-mbssession/v1/mbs-sessions/subscriptions/9"
#define PCF_CONTEXT "http://127.0.0.13:7777/npcf-mbspolicyauth/v1/contexts/3"

static const char config[] =
    "  policy_authorization: true\n"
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
    "      ntn: true\n";

/* The NRF gives this MB-SMF, if it is asked. */
static void discover(void)
{
    sent_t *r = next_request_to("nnrf-disc");

    if (r)
        answer(r, 200, "{'validityPeriod':3600,'nfInstances':[{'nfInstanceId':'" SMF_A "','nfType':'SMF',"
                "'nfStatus':'REGISTERED','collocatedNfInstances':[{'nfInstanceId':'" SMF_A "','nfType':'MB_SMF'}],"
                "'ipv4Addresses':['127.0.0.4']}]}", NULL);
}

static ogs_pool_id_t create(const char *session, const char *more)
{
    ogs_pool_id_t s = af_sends("POST", SESSIONS, fmt("{'afId':'af-1','mbsSession':{%s}%s}", session, more));

    discover();
    return s;
}

/* The path of the resource that the NEF created */
static char *path_of(ogs_pool_id_t s)
{
    sent_t *r = response_of(s);

    CHECK(r && r->status == 201 && r->location && !strncmp(r->location, NORTHBOUND, strlen(NORTHBOUND)));
    return strdup(r && r->location ? r->location + strlen(NORTHBOUND) : "/");
}

/* A session that the MB-SMF accepts */
static char *have_session(const char *session)
{
    ogs_pool_id_t s = create(session, ",'suppFeat':'3'");

    answer_from(next_request(), SMF_A, 201, "{'mbsSession':{'serviceType':'BROADCAST'}}", SMF_SESSION);
    return path_of(s);
}

static int status_of(ogs_pool_id_t s)
{
    return response_of(s) ? response_of(s)->status : 0;
}

static ogs_pool_id_t patch(const char *path, const char *items)
{
    return af_sends("PATCH", path, items);
}

static void delete_session(char *path)
{
    ogs_pool_id_t s = af_sends("DELETE", path, NULL);

    answer(next_request(), 204, NULL, NULL);
    CHECK(status_of(s) == 204);
    free(path);
}

/* === Sessions ============================================================= */

static void test_creation(void)
{
    ogs_pool_id_t s;
    sent_t *r;
    char *path;

    s = create("'tmgiAllocReq':true,'serviceType':'BROADCAST','ingressTunAddrReq':true,"
            "'mbsServiceArea':{'taiList':[" TAI("000001") "]},'mbsFsaIdList':['0000AA'],"
            /* read only, of the MB-SMF, or of a feature that is not negotiated */
            "'areaSessionId':4,'contactPcfInd':true,'mbsSecurityContext':{},'associatedSessionId':'x'",
            ",'suppFeat':'2'");
    r = next_request();
    CHECK(r && !strcmp(r->method, "POST") && !strcmp(r->uri, "nmbsmf-mbssession/v1/mbs-sessions"));
    CHECK(has(r, "", "{'mbsSession':{'tmgiAllocReq':true,'serviceType':'BROADCAST','ingressTunAddrReq':true,"
            "'mbsServiceArea':{'taiList':[" TAI("000001") "]},'mbsFsaIdList':['0000AA']}}"));
    CHECK(!response_of(s));
    answer_from(r, SMF_A, 201, "{'mbsSession':{'tmgi':" TMGI("0000a1") ",'expirationTime':'2099-01-01T00:00:00Z',"
            "'serviceType':'BROADCAST','ingressTunAddr':[{'ipv4Addr':'10.0.0.1','portNumber':2152}],"
            "'mbsFsaIdList':['0000AA']}}", SMF_SESSION);
    CHECK(has(response_of(s), "", "{'mbsSession':{'tmgi':" TMGI("0000a1") ","
            "'expirationTime':'2099-01-01T00:00:00Z','mbsFsaIdList':['0000AA'],"
            "'ingressTunAddr':[{'ipv4Addr':'10.0.0.1','portNumber':2152}]},'suppFeat':'2'}"));
    path = path_of(s);
    CHECK(!strncmp(path, SESSIONS "/", strlen(SESSIONS "/")));

    s = af_sends("DELETE", path, NULL);
    r = next_request();
    CHECK(r && !strcmp(r->method, "DELETE") && !strcmp(r->uri, SMF_SESSION));
    CHECK(!response_of(s));
    answer(r, 204, NULL, NULL);
    CHECK(status_of(s) == 204);
    s = af_sends("DELETE", path, NULL);
    CHECK(status_of(s) == 404);
    CHECK(has(response_of(s), "/cause", "'MBS_SESSION_CONTEXT_NOT_FOUND'"));
    free(path);

    /* the TMGI is of this AF, in the MB-SMF that gave it */
    s = af_sends("POST", SESSIONS, "{'afId':'af-2','mbsSession':{'mbsSessionId':{'tmgi':" TMGI("0000a1") "},"
            "'serviceType':'BROADCAST'}}");
    CHECK(status_of(s) == 403);
    s = create("'mbsSessionId':{'tmgi':" TMGI("0000a1") "},'serviceType':'BROADCAST'", "");
    r = next_request();
    CHECK(r && r->target && !strcmp(r->target, SMF_A));
    answer_nothing(r);
    CHECK(status_of(s) == 504);
}

static void test_creation_that_the_mb_smf_refuses(void)
{
    static const struct {
        int status;
        const char *json;
        int expected;
        const char *cause;
    } cases[] = {
        { 403, "{'cause':'MBS_SESSION_ALREADY_CREATED'}", 403, "'MBS_SESSION_ALREADY_CREATED'" },
        { 403, "{'cause':'OVERLAPPING_MBS_SERVICE_AREA'}", 403, "'OVERLAPPING_MBS_SERVICE_AREA'" },
        { 404, "{'cause':'UNKNOWN_TMGI'}", 404, "'UNKNOWN_TMGI'" },
        { 400, "{'cause':'FILTER_RESTRICTIONS_NOT_RESPECTED'}", 400, "'FILTER_RESTRICTIONS_NOT_OBSERVED'" },
        { 400, "{'cause':'INVALID_MBS_SERVICE_INFO'}", 400, "'INVALID_MBS_SERVICE_INFO'" },
        /* a success without the resource */
        { 201, "{'mbsSession':{'serviceType':'BROADCAST'}}", 500, NULL },
    };
    ogs_pool_id_t s;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        s = create("'mbsSessionId':{'tmgi':" TMGI("0000b1") "},'serviceType':'BROADCAST'", "");
        answer(next_request(), cases[i].status, cases[i].json, NULL);
        CHECK(status_of(s) == cases[i].expected);
        if (cases[i].cause)
            CHECK(has(response_of(s), "/cause", cases[i].cause));
    }
}

static void test_requests_with_errors(void)
{
    static const struct {
        const char *session;
        const char *cause, *param;
    } cases[] = {
        { "'serviceType':'BROADCAST'", "'MANDATORY_IE_MISSING'", "'/mbsSession/mbsSessionId'" },
        { "'tmgiAllocReq':false,'serviceType':'BROADCAST'", "'MANDATORY_IE_MISSING'", "'/mbsSession/mbsSessionId'" },
        { "'tmgiAllocReq':true", "'MANDATORY_IE_MISSING'", "'/mbsSession/serviceType'" },
        { "'tmgiAllocReq':true,'serviceType':'UNICAST'", "'MANDATORY_IE_INCORRECT'", "'/mbsSession/serviceType'" },
        { "'tmgiAllocReq':true,'mbsSessionId':{'tmgi':" TMGI("0000b1") "},'serviceType':'BROADCAST'",
            "'OPTIONAL_IE_INCORRECT'", "'/mbsSession/tmgiAllocReq'" },
        { "'tmgiAllocReq':true,'serviceType':'BROADCAST','startTime':'tomorrow'",
            "'OPTIONAL_IE_INCORRECT'", "'/mbsSession/startTime'" },
        { "'tmgiAllocReq':true,'serviceType':'BROADCAST','mbsServInfo':" SERVICE_INFO("1 Mb"),
            "'OPTIONAL_IE_INCORRECT'", "'/mbsSession/mbsServInfo/mbsMediaComps/1/mbsQoSReq/maxBitRate'" },
        { "'mbsSessionId':{'ssm':{'sourceIpAddr':{'ipv4Addr':'10.0.0.300'},'destIpAddr':{'ipv4Addr':'232.0.0.1'}}},"
            "'serviceType':'MULTICAST'",
            "'MANDATORY_IE_INCORRECT'", "'/mbsSession/mbsSessionId/ssm/sourceIpAddr/ipv4Addr'" },
        { "'tmgiAllocReq':true,'serviceType':'BROADCAST','mbsSessionSubsc':{" EVENTS "}",
            "'MANDATORY_IE_MISSING'", "'/mbsSession/mbsSessionSubsc/notifyUri'" },
    };
    ogs_pool_id_t s;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        s = create(cases[i].session, "");
        CHECK(status_of(s) == 400);
        CHECK(has(response_of(s), "/cause", cases[i].cause));
        CHECK(has(response_of(s), "/invalidParams/0/param", cases[i].param));
    }
    CHECK(!next_request());
}

/* The answer to the AF when the MB-SMF keeps only the tracking area of the TAC */
static const sent_t *created_in_part(const char *external, const char *tac)
{
    char *path = NULL;
    ogs_pool_id_t s;

    s = create(fmt("'tmgiAllocReq':true,'serviceType':'BROADCAST','extMbsServiceArea':{%s}", external), ",'suppFeat':'2'");
    answer_from(next_request(), SMF_A, 201, fmt("{'mbsSession':{'serviceType':'BROADCAST','tmgi':" TMGI("0000c1") ","
            "'redMbsServArea':{'taiList':[" TAI("%s") "]}}}", tac), SMF_SESSION);
    path = path_of(s);
    delete_session(path);
    return response_of(s);
}

/* The metres from 39.48, -0.34 */
static void metres_from_place(const cJSON *point, double *east, double *north)
{
    *north = (cJSON_GetObjectItem(point, "lat")->valuedouble - 39.48) * 111319.5;
    *east = (cJSON_GetObjectItem(point, "lon")->valuedouble + 0.34) * 111319.5 * cos(39.48 * M_PI / 180);
}

/* TS 29.571 V19.8.0 clause 5.9.4.6: “When present, it shall contain the reduced MBS Service Area in which the MBS session has been created, which shall either be geographical area information or civic address information.” */
static void test_reduced_place_is_in_that_of_the_af(void)
{
#define CIRCLE(radius) "{'shape':'POINT_UNCERTAINTY_CIRCLE','point':{'lat':39.48,'lon':-0.34},'uncertainty':" radius "}"
    static const struct {
        const char *external, *tac, *reduced;
    } same[] = {
        /* the smaller of both */
        { "'geographicAreaList':[" CIRCLE("100") "]", "000003", "{'geographicAreaList':[" CIRCLE("100") "]}" },
        { "'geographicAreaList':[" CIRCLE("20000") "]", "000003", "{'geographicAreaList':[" CIRCLE("5000") "]}" },
        { "'civicAddressList':[{'A6':'Colon','HNO':'1'}]", "000002",
            "{'civicAddressList':[{'country':'ES','A3':'Valencia','A6':'Colon','HNO':'1'}]}" },
    };
    /* the bounds in metres of what is asked for */
    static const struct {
        const char *shape;
        double west, east, south, north, inner, outer;
    } cut[] = {
        { "'shape':'POLYGON','pointList':[{'lat':39.47,'lon':-0.44},{'lat':39.47,'lon':-0.34},{'lat':39.49,'lon':-0.34},"
            "{'lat':39.49,'lon':-0.44}]", -5000, 0, -1114, 1114, 0, 5000 },
        /* one that is not convex */
        { "'shape':'POLYGON','pointList':[{'lat':39.47,'lon':-0.44},{'lat':39.48,'lon':-0.34},{'lat':39.49,'lon':-0.44},"
            "{'lat':39.48,'lon':-0.36}]", -5000, 0, -1114, 1114, 0, 5000 },
        { "'shape':'POINT_UNCERTAINTY_ELLIPSE','point':{'lat':39.48,'lon':-0.34},'uncertaintyEllipse':{'semiMajor':9000,"
            "'semiMinor':1000,'orientationMajor':90},'confidence':90", -5000, 5000, -1000, 1000, 0, 5000 },
        { "'shape':'ELLIPSOID_ARC','point':{'lat':39.48,'lon':-0.34},'innerRadius':3000,'uncertaintyRadius':6000,"
            "'offsetAngle':0,'includedAngle':90,'confidence':90", 0, 5000, 0, 5000, 3000, 5000 },
        { "'shape':'POINT_UNCERTAINTY_CIRCLE','point':{'lat':39.48,'lon':-0.29},'uncertainty':1000",
            3290, 5000, -1000, 1000, 0, 5000 },
    };
    const cJSON *list = NULL, *point = NULL;
    const sent_t *created = NULL;
    double east, north;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(same); i++)
        CHECK(has(created_in_part(same[i].external, same[i].tac), "/mbsSession/extRedMbsServArea", same[i].reduced));
    for (i = 0; i < OGS_ARRAY_SIZE(cut); i++) {
        created = created_in_part(fmt("'geographicAreaList':[{%s}]", cut[i].shape), "000003");
        CHECK(has(created, "/mbsSession/extRedMbsServArea/geographicAreaList/0/shape", "'POLYGON'"));
        list = cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(created ? created->json : NULL,
                            "mbsSession"), "extRedMbsServArea"), "geographicAreaList"), 0);
        list = cJSON_GetObjectItem(list, "pointList");
        CHECK(cJSON_GetArraySize(list) >= 3 && cJSON_GetArraySize(list) <= 15);
        cJSON_ArrayForEach(point, list) {
            metres_from_place(point, &east, &north);
            CHECK(east >= cut[i].west - 1 && east <= cut[i].east + 1);
            CHECK(north >= cut[i].south - 1 && north <= cut[i].north + 1);
            CHECK(hypot(east, north) >= cut[i].inner - 1 && hypot(east, north) <= cut[i].outer + 1);
        }
    }
}

static void test_place(void)
{
    ogs_pool_id_t s;
    sent_t *r;
    char *path;

    s = create("'tmgiAllocReq':true,'serviceType':'BROADCAST',"
            "'extMbsServiceArea':{'civicAddressList':[{'country':'FR'}]}", "");
    CHECK(status_of(s) == 403);
    CHECK(has(response_of(s), "/cause", "'MBS_SERVICE_AREA_NOT_SUPPORTED'"));

    s = create("'tmgiAllocReq':true,'serviceType':'BROADCAST','extMbsServiceArea':{'civicAddressList':["
            "{'country':'ES','A3':'Valencia','A6':'Camino de Vera'},{'country':'ES','A3':'Valencia','A6':'Colon'}]}",
            ",'suppFeat':'2'");
    r = next_request();
    CHECK(has(r, "/mbsSession/mbsServiceArea", "{'taiList':[" TAI("000001") "," TAI("000002") "]}"));
    CHECK(has(r, "/mbsSession/extMbsServiceArea", NULL));
    answer_from(r, SMF_A, 201, "{'mbsSession':{'serviceType':'BROADCAST','tmgi':" TMGI("0000c1") ","
            "'redMbsServArea':{'taiList':[" TAI("000002") "]}}}", SMF_SESSION);
    /* what is left of the places of the AF */
    CHECK(has(response_of(s), "/mbsSession/extRedMbsServArea",
            "{'civicAddressList':[{'country':'ES','A3':'Valencia','A6':'Colon'}]}"));
    CHECK(has(response_of(s), "/mbsSession/redMbsServArea", NULL));
    path = path_of(s);

    s = patch(path, "[{'op':'replace','path':'/extMbsServiceArea','value':"
            "{'civicAddressList':[{'country':'ES','A3':'Valencia','A6':'Camino de Vera'}]}}]");
    r = next_request();
    CHECK(has(r, "", "[{'op':'replace','path':'/mbsServiceArea','value':{'taiList':[" TAI("000001") "]}}]"));
    answer(r, 204, NULL, NULL);
    CHECK(status_of(s) == 204);
    delete_session(path);
}

/*
 * TS 23.247 V19.3.0 clause 6.21: “The NR NTN Intended Service Area is used in NG-RAN to further restrict the MBS service area denoted by TAIs and/or cell IDs as defined in TS 38.300 [9].”
 *
 * The expected values are the areaCoordinates of TS 38.331 clause 6.3.1 in the unaligned PER, with the points that another encoder of the LPP gives.
 */
static void test_intended_service_area(void)
{
#define POINT(lat, lon) "{'lat':" lat ",'lon':" lon "}"
#define SHAPE(name, attributes) "{'shape':'" name "','point':" attributes "}"
    static const struct {
        const char *service, *area, *tais, *intended;
    } cases[] = {
        { "'serviceType':'BROADCAST'", "{'shape':'POLYGON','pointList':[" POINT("39.47", "-0.35") ","
            POINT("39.47", "-0.33") "," POINT("39.49", "-0.34") "," POINT("39.485", "-0.345") "]}",
            "[" TAI("000003") "]", "['DInBFLP+AkHBFLP+H2HBTvP+ENHBQGP+CYgA']" },
        { "'serviceType':'BROADCAST'", SHAPE("POINT", POINT("39.48", "-0.34")),
            "[" TAI("000003") "]", "['gxwTHT/hDQAAgA==']" },
        /* 120 m: 3 steps of 50 m */
        { "'serviceType':'BROADCAST'", SHAPE("POINT_UNCERTAINTY_CIRCLE", POINT("39.48", "-0.34") ",'uncertainty':120"),
            "[" TAI("000003") "]", "['gxwTHT/hDQABgA==']" },
        { "'serviceType':'BROADCAST'", SHAPE("ELLIPSOID_ARC", POINT("39.48", "-0.34") ",'innerRadius':300,"
                "'uncertaintyRadius':100,'offsetAngle':0,'includedAngle':90,'confidence':90"),
            "[" TAI("000003") "]", "['gxwTHT/hDQAEAA==']" },
        /* the south and the east, and two areas */
        { "'serviceType':'BROADCAST'", SHAPE("POINT_UNCERTAINTY_CIRCLE", POINT("-33.9", "18.4") ",'uncertainty':200") ","
            SHAPE("POINT", POINT("39.48", "-0.34")),
            "[" TAI("000003") "," TAI("000004") "]", "['g1gbTsaKzwACAA==','gxwTHT/hDQAAgA==']" },
        /* only a broadcast session that does not depend on the location is over NR NTN */
        { "'serviceType':'MULTICAST'", SHAPE("POINT", POINT("39.48", "-0.34")), "[" TAI("000003") "]", NULL },
        { "'serviceType':'BROADCAST','locationDependent':true", SHAPE("POINT", POINT("39.48", "-0.34")),
            "[" TAI("000003") "]", NULL },
    };
    ogs_pool_id_t s;
    sent_t *r;
    char *path;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        s = create(fmt("'tmgiAllocReq':true,%s,'extMbsServiceArea':{'geographicAreaList':[%s]}",
                    cases[i].service, cases[i].area), "");
        r = next_request();
        CHECK(has(r, "/mbsSession/mbsServiceArea/taiList", cases[i].tais));
        CHECK(has(r, "/mbsSession/mbsServiceArea/intendedServAreaList", cases[i].intended));
        answer_from(r, SMF_A, 201, "{'mbsSession':{'serviceType':'BROADCAST','tmgi':" TMGI("0000c2") "}}", SMF_SESSION);
        CHECK(status_of(s) == 201);
        delete_session(path_of(s));
    }

    /* an update of the area changes it too */
    s = create("'tmgiAllocReq':true,'serviceType':'BROADCAST','extMbsServiceArea':{'geographicAreaList':["
            SHAPE("POINT", POINT("39.48", "-0.34")) "]}", "");
    answer_from(next_request(), SMF_A, 201, "{'mbsSession':{'serviceType':'BROADCAST','tmgi':" TMGI("0000c3") "}}",
            SMF_SESSION);
    path = path_of(s);
    s = patch(path, "[{'op':'add','path':'/mbsFsaIdList','value':['0000AA']}]");
    r = next_request();
    CHECK(has(r, "", "[{'op':'add','path':'/mbsFsaIdList','value':['0000AA']}]"));
    answer(r, 204, NULL, NULL);
    CHECK(status_of(s) == 204);
    s = patch(path, "[{'op':'replace','path':'/extMbsServiceArea','value':{'geographicAreaList':["
            SHAPE("POINT_UNCERTAINTY_CIRCLE", POINT("39.48", "-0.34") ",'uncertainty':120") "]}}]");
    r = next_request();
    CHECK(has(r, "", "[{'op':'replace','path':'/mbsServiceArea','value':{'taiList':[" TAI("000003") "],"
            "'intendedServAreaList':['gxwTHT/hDQABgA==']}}]"));
    answer(r, 204, NULL, NULL);
    CHECK(status_of(s) == 204);
}

static void test_update(void)
{
    char *path = have_session("'mbsSessionId':{'tmgi':" TMGI("0000d1") "},'serviceType':'BROADCAST',"
            "'mbsServiceArea':{'taiList':[" TAI("000001") "]},'mbsFsaIdList':['0000AA']");
    ogs_pool_id_t s;
    sent_t *r;

    s = patch(path, "[{'op':'add','path':'/mbsServiceArea/taiList/-','value':" TAI("000002") "},"
            "{'op':'remove','path':'/mbsFsaIdList'}]");
    r = next_request();
    CHECK(r && !strcmp(r->method, "PATCH") && !strcmp(r->uri, SMF_SESSION));
    CHECK(r && !strcmp(r->content_type, "application/json-patch+json"));
    CHECK(has(r, "", "[{'op':'replace','path':'/mbsServiceArea','value':{'taiList':["
            TAI("000001") "," TAI("000002") "]}},{'op':'remove','path':'/mbsFsaIdList'}]"));
    answer(r, 200, "{'mbsSession':{'serviceType':'BROADCAST','redMbsServArea':{'taiList':[" TAI("000001") "]}}}", NULL);
    CHECK(status_of(s) == 200);
    CHECK(has(response_of(s), "", "{'reducedMbsServArea':{'taiList':[" TAI("000001") "]}}"));

    /* an update that the MB-SMF refuses changes nothing: the next one starts from the same session */
    s = patch(path, "[{'op':'replace','path':'/mbsServiceArea','value':{'taiList':[" TAI("000009") "]}}]");
    answer(next_request(), 403, "{'cause':'OVERLAPPING_MBS_SERVICE_AREA'}", NULL);
    CHECK(status_of(s) == 403);
    CHECK(has(response_of(s), "/cause", "'OVERLAPPING_MBS_SERVICE_AREA'"));
    s = patch(path, "[{'op':'test','path':'/mbsServiceArea/taiList/1','value':" TAI("000002") "}]");
    CHECK(status_of(s) == 204);

    s = patch(path, "[{'op':'replace','path':'/serviceType','value':'MULTICAST'}]");
    CHECK(status_of(s) == 403);
    CHECK(has(response_of(s), "/cause", "'MODIFICATION_NOT_ALLOWED'"));
    CHECK(has(response_of(s), "/invalidParams/0/param", "'/0'"));
    s = patch(path, "[{'op':'add','path':'/activityStatus','value':'ACTIVE'}]");
    CHECK(status_of(s) == 403);
    s = patch(path, "[{'op':'remove','path':'/mbsFsaIdList'}]");
    CHECK(status_of(s) == 400);
    s = patch(path, "[{'op':'replace','path':'/mbsServiceArea','value':{'taiList':[]}}]");
    CHECK(status_of(s) == 400);
    s = patch(path, "[]");
    CHECK(status_of(s) == 400);
    s = af_sends("PATCH", path, "{}");
    CHECK(status_of(s) == 415);
    CHECK(!next_request());

    delete_session(path);

    path = have_session("'mbsSessionId':{'tmgi':" TMGI("0000d2") "},'serviceType':'MULTICAST'");
    s = patch(path, "[{'op':'add','path':'/activityStatus','value':'INACTIVE'}]");
    r = next_request();
    CHECK(has(r, "", "[{'op':'add','path':'/activityStatus','value':'INACTIVE'}]"));
    answer(r, 204, NULL, NULL);
    CHECK(status_of(s) == 204);
    s = patch(path, "[{'op':'add','path':'/mbsFsaIdList','value':['0000AA']}]");
    CHECK(status_of(s) == 403);
    delete_session(path);
}

static void test_requests_that_cross(void)
{
    char *path = have_session("'mbsSessionId':{'tmgi':" TMGI("0000e1") "},'serviceType':'MULTICAST'");
    ogs_pool_id_t update, deletion, late;
    sent_t *r;

    update = patch(path, "[{'op':'add','path':'/activityStatus','value':'INACTIVE'}]");
    r = next_request();
    deletion = af_sends("DELETE", path, NULL);
    late = patch(path, "[{'op':'add','path':'/activityStatus','value':'ACTIVE'}]");
    CHECK(!next_request());
    answer(r, 204, NULL, NULL);
    CHECK(status_of(update) == 204);
    r = next_request();
    CHECK(r && !strcmp(r->method, "DELETE"));
    CHECK(!next_request() && !response_of(deletion) && !response_of(late));
    answer(r, 204, NULL, NULL);
    CHECK(status_of(deletion) == 204);
    CHECK(status_of(late) == 404);
    CHECK(has(response_of(late), "/cause", "'MBS_SESSION_CONTEXT_NOT_FOUND'"));
    free(path);
}

static void test_deletion_that_fails(void)
{
    char *path = have_session("'mbsSessionId':{'tmgi':" TMGI("0000e2") "},'serviceType':'MULTICAST'");
    ogs_pool_id_t s = af_sends("DELETE", path, NULL);

    answer(next_request(), 503, NULL, NULL);
    CHECK(status_of(s) == 503);
    /* it is still there, and the MB-SMF may have lost it */
    s = af_sends("DELETE", path, NULL);
    answer(next_request(), 404, "{'cause':'UNKNOWN_MBS_SESSION'}", NULL);
    CHECK(status_of(s) == 204);
    free(path);
}

static void test_creation_that_nobody_waits_for(void)
{
    ogs_pool_id_t s = create("'mbsSessionId':{'tmgi':" TMGI("0000e3") "},'serviceType':'MULTICAST'", "");
    sent_t *r = next_request();

    lose_stream(s);
    answer_from(r, SMF_A, 201, "{'mbsSession':{'serviceType':'MULTICAST'}}", SMF_SESSION);
    r = next_request();
    CHECK(r && !strcmp(r->method, "DELETE") && !strcmp(r->uri, SMF_SESSION));
    answer(r, 204, NULL, NULL);
}

/* === Policy authorization ================================================= */

static void test_policy_authorization(void)
{
    ogs_pool_id_t s;
    sent_t *r;
    char *path;

    s = create("'tmgiAllocReq':true,'serviceType':'BROADCAST','dnn':'internet','snssai':{'sst':1},"
            "'mbsServInfo':" SERVICE_INFO("1 Mbps"), "");
    r = next_request();
    CHECK(r && !strcmp(r->uri, "nmbsmf-tmgi/v1/tmgi"));
    CHECK(has(r, "", "{'tmgiNumber':1}"));
    answer_from(r, SMF_A, 200,
            "{'tmgiList':[" TMGI("0000f1") "],'expirationTime':'2099-01-01T00:00:00Z'}", NULL);
    r = next_request();
    CHECK(r && !strcmp(r->method, "POST") && !strcmp(r->uri, "npcf-mbspolicyauth/v1/contexts"));
    CHECK(has(r, "", "{'mbsSessionId':{'tmgi':" TMGI("0000f1") "},'mbsServInfo':" SERVICE_INFO("1 Mbps") ","
            "'dnn':'internet','snssai':{'sst':1}}"));
    answer(r, 201, "{}", PCF_CONTEXT);
    r = next_request();
    CHECK(r && !strcmp(r->uri, "nmbsmf-mbssession/v1/mbs-sessions") && r->target && !strcmp(r->target, SMF_A));
    /* the PCF has the service information, not the MB-SMF */
    CHECK(has(r, "", "{'mbsSession':{'mbsSessionId':{'tmgi':" TMGI("0000f1") "},'serviceType':'BROADCAST',"
            "'dnn':'internet','snssai':{'sst':1}}}"));
    answer_from(r, SMF_A, 201, "{'mbsSession':{'serviceType':'BROADCAST'}}", SMF_SESSION);
    CHECK(has(response_of(s), "/mbsSession/tmgi", TMGI("0000f1")));
    CHECK(has(response_of(s), "/mbsSession/expirationTime", "'2099-01-01T00:00:00Z'"));
    CHECK(has(response_of(s), "/mbsSession/mbsServInfo", SERVICE_INFO("1 Mbps")));
    path = path_of(s);

    /* the PCF first, and its indication goes to the MB-SMF */
    s = patch(path, "[{'op':'replace','path':'/mbsServInfo/mbsMediaComps/1/mbsQoSReq/maxBitRate','value':'2 Mbps'}]");
    r = next_request();
    CHECK(r && !strcmp(r->method, "PATCH") && !strcmp(r->uri, PCF_CONTEXT));
    CHECK(r && !strcmp(r->content_type, "application/merge-patch+json"));
    CHECK(has(r, "", "{'mbsServInfo':{'mbsMediaComps':{'1':{'mbsQoSReq':{'maxBitRate':'2 Mbps'}}}}}"));
    answer(r, 200, "{'contactPcfInd':true}", NULL);
    r = next_request();
    CHECK(r && !strcmp(r->uri, SMF_SESSION));
    CHECK(has(r, "", "[{'op':'add','path':'/contactPcfInd','value':true}]"));
    /* and it is undone if the MB-SMF fails */
    answer(r, 500, NULL, NULL);
    CHECK(status_of(s) == 500);
    r = next_request();
    CHECK(r && !strcmp(r->uri, PCF_CONTEXT));
    CHECK(has(r, "", "{'mbsServInfo':{'mbsMediaComps':{'1':{'mbsQoSReq':{'maxBitRate':'1 Mbps'}}}}}"));
    answer(r, 204, NULL, NULL);

    /* without an indication the MB-SMF has nothing to do */
    s = patch(path, "[{'op':'replace','path':'/mbsServInfo/mbsMediaComps/1/mbsQoSReq/maxBitRate','value':'3 Mbps'}]");
    answer(next_request(), 204, NULL, NULL);
    CHECK(status_of(s) == 204);
    CHECK(!next_request());
    s = patch(path, "[{'op':'replace','path':'/mbsServInfo/mbsMediaComps/1/mbsQoSReq/maxBitRate','value':'9 Gbps'}]");
    answer(next_request(), 403, "{'cause':'MBS_SERVICE_INFO_NOT_AUTHORIZED'}", NULL);
    CHECK(status_of(s) == 403);
    CHECK(has(response_of(s), "/cause", "'MBS_SERVICE_INFO_NOT_AUTHORIZED'"));
    CHECK(!next_request());

    s = af_sends("DELETE", path, NULL);
    r = next_request();
    CHECK(r && !strcmp(r->method, "DELETE") && !strcmp(r->uri, PCF_CONTEXT));
    answer(r, 204, NULL, NULL);
    r = next_request();
    CHECK(r && !strcmp(r->method, "DELETE") && !strcmp(r->uri, SMF_SESSION));
    answer(r, 204, NULL, NULL);
    CHECK(status_of(s) == 204);
    free(path);
}

static void test_a_creation_that_fails_is_undone(void)
{
    const char *session = "'tmgiAllocReq':true,'serviceType':'BROADCAST','mbsServInfo':" SERVICE_INFO("1 Mbps");
    ogs_pool_id_t s;
    sent_t *r;

    /* in the PCF */
    s = create(session, "");
    answer_from(next_request(), SMF_A, 200, "{'tmgiList':[" TMGI("0000f2") "]}", NULL);
    answer(next_request(), 403, "{'cause':'MBS_SERVICE_INFO_NOT_AUTHORIZED'}", NULL);
    CHECK(status_of(s) == 403);
    CHECK(has(response_of(s), "/cause", "'MBS_SERVICE_INFO_NOT_AUTHORIZED'"));
    r = next_request();
    CHECK(r && !strcmp(r->method, "DELETE") && !strncmp(r->uri, "nmbsmf-tmgi/v1/tmgi?tmgi-list=", 30));
    answer(r, 204, NULL, NULL);
    CHECK(!next_request());

    /* and in the MB-SMF */
    s = create(session, "");
    answer_from(next_request(), SMF_A, 200, "{'tmgiList':[" TMGI("0000f2") "]}", NULL);
    answer(next_request(), 201, "{}", PCF_CONTEXT);
    answer(next_request(), 503, NULL, NULL);
    CHECK(status_of(s) == 503);
    r = next_request();
    CHECK(r && !strcmp(r->method, "DELETE") && !strcmp(r->uri, PCF_CONTEXT));
    answer(r, 204, NULL, NULL);
    r = next_request();
    CHECK(r && !strcmp(r->method, "DELETE") && !strncmp(r->uri, "nmbsmf-tmgi/v1/tmgi?tmgi-list=", 30));
    answer(r, 204, NULL, NULL);
}

static void test_location_dependent_session(void)
{
    static const struct {
        int status;
        const char *json;
        const char *uri;
    } cases[] = {
        { 200, "[{'pcfFqdn':'pcf.example.org'}]", "http://pcf.example.org/npcf-mbspolicyauth/v1/contexts" },
        { 200, "[{'pcfIpEndPoints':[{'ipv6Address':'2001:db8::1','port':8080}]}]",
            "http://[2001:db8::1]:8080/npcf-mbspolicyauth/v1/contexts" },
        { 200, "[]", "npcf-mbspolicyauth/v1/contexts" },
        { 204, NULL, "npcf-mbspolicyauth/v1/contexts" },
        { 500, NULL, "npcf-mbspolicyauth/v1/contexts" },
    };
    ogs_pool_id_t s;
    sent_t *r;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        s = create("'mbsSessionId':{'tmgi':" TMGI("0000f3") "},'locationDependent':true,'serviceType':'BROADCAST',"
                "'mbsServiceArea':{'taiList':[" TAI("000001") "]},'mbsServInfo':" SERVICE_INFO("1 Mbps"), "");
        r = next_request();
        CHECK(r && !strcmp(r->method, "GET") && !strcmp(r->uri, "nbsf-management/v1/pcf-mbs-bindings?mbs-session-id="
                "{\"tmgi\":{\"mbsServiceId\":\"0000f3\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}"));
        answer(r, cases[i].status, cases[i].json, NULL);
        r = next_request();
        CHECK(r && !strcmp(r->uri, cases[i].uri));
        CHECK(has(r, "/reqForLocDepMbs", "true") && has(r, "/suppFeat", "'1'"));
        answer(r, 201, "{'areaSessPolId':5,'suppFeat':'1'}", PCF_CONTEXT);
        r = next_request();
        CHECK(has(r, "/mbsSession/areaSessionPolicyId", "5") && has(r, "/mbsSession/locationDependent", "true"));
        answer_from(r, SMF_A, 201, "{'mbsSession':{'serviceType':'BROADCAST','areaSessionId':2,"
                "'areaSessionPolicyId':5}}", SMF_SESSION);
        CHECK(status_of(s) == 201);
        CHECK(has(response_of(s), "/mbsSession/areaSessionId", "2"));
        CHECK(has(response_of(s), "/mbsSession/areaSessionPolicyId", NULL));

        s = af_sends("DELETE", response_of(s)->location + strlen(NORTHBOUND), NULL);
        answer(next_request(), 204, NULL, NULL);
        answer(next_request(), 204, NULL, NULL);
        CHECK(status_of(s) == 204);
    }
}

static bool is_bound(const sent_t *r, const char *routing_binding)
{
    return r && (routing_binding ? r->routing_binding && !strcmp(r->routing_binding, routing_binding) : !r->routing_binding);
}

/* TS 29.513 V19.7.0 clause 8.6.2.2: “If the NF received a PCF set ID or a PCF instance ID with a level of SBA binding as result of the Nbsf management service registration or discovery service operations, it should use that information as NF set level or NF instance level SBA Binding Indication to route requests to the PCF.” */
static void test_routing_to_the_pcf_of_the_bsf(void)
{
#define PCF_ID "54804518-4191-46b3-955c-ac631f953ed8"
#define PCF_SET "set1.pcfset.5gc.mnc070.mcc999"
#define OF_INSTANCE "bl=nf-instance; nfinst=" PCF_ID "; nfset=" PCF_SET
    static const struct {
        const char *binding;
        const char *routing_binding;
        const char *created;        /* 3gpp-Sbi-Binding of the PCF */
        const char *later;
    } cases[] = {
        { "'pcfId':'" PCF_ID "','pcfSetId':'" PCF_SET "','bindLevel':'NF_INSTANCE'", OF_INSTANCE, NULL, OF_INSTANCE },
        { "'pcfId':'" PCF_ID "','bindLevel':'NF_INSTANCE'", "bl=nf-instance; nfinst=" PCF_ID,
            "bl=nf-set;nfset=" PCF_SET ";recoverytime=\"Tue, 04 Feb 2020 08:49:37 GMT\"; nfinst=" PCF_ID ";group=true,"
                "bl=nf-set; nfset=other", "bl=nf-set; nfset=" PCF_SET "; nfinst=" PCF_ID },
        { "'pcfSetId':'" PCF_SET "','bindLevel':'NF_SET'", "bl=nf-set; nfset=" PCF_SET, "bl=nf-set",
            "bl=nf-set; nfset=" PCF_SET },
        { "'pcfId':'" PCF_ID "','pcfSetId':'" PCF_SET "','bindLevel':'NF_SET'", "bl=nf-set; nfset=" PCF_SET "; nfinst=" PCF_ID,
            "nfset=" PCF_SET "; nfinst=" PCF_ID, "bl=nf-set; nfset=" PCF_SET "; nfinst=" PCF_ID },
        { "'pcfId':'" PCF_ID "','pcfSetId':'" PCF_SET "'", NULL, NULL, NULL },
        { "'pcfId':'" PCF_ID "','bindLevel':'NF_SET'", NULL, NULL, NULL },
        { "'pcfSetId':'a;b','bindLevel':'NF_SET'", NULL, "bl=nf-instance; nfinst=" PCF_ID, "bl=nf-instance; nfinst=" PCF_ID },
    };
    ogs_pool_id_t s;
    sent_t *r;
    char *path;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        s = create("'mbsSessionId':{'tmgi':" TMGI("0000f4") "},'locationDependent':true,'serviceType':'BROADCAST',"
                "'mbsServiceArea':{'taiList':[" TAI("000001") "]},'mbsServInfo':" SERVICE_INFO("1 Mbps"), "");
        r = next_request();
        CHECK(is_bound(r, NULL));
        answer(r, 200, fmt("[{'pcfFqdn':'pcf.example.org',%s}]", cases[i].binding), NULL);
        r = next_request();
        CHECK(r && !strcmp(r->uri, "http://pcf.example.org/npcf-mbspolicyauth/v1/contexts") && is_bound(r, cases[i].routing_binding));
        bind_next_answer(cases[i].created);
        answer(r, 201, "{'areaSessPolId':5,'suppFeat':'1'}", PCF_CONTEXT);
        r = next_request();
        CHECK(is_bound(r, NULL));
        if (i == 1) {
            /* what was done in the PCF is undone there */
            answer(r, 403, NULL, NULL);
            r = next_request_to(PCF_CONTEXT);
            CHECK(r && !strcmp(r->method, "DELETE") && is_bound(r, cases[i].later));
            answer(r, 204, NULL, NULL);
            CHECK(status_of(s) == 403);
            continue;
        }
        answer_from(r, SMF_A, 201, "{'mbsSession':{'serviceType':'BROADCAST','areaSessionId':2,"
                "'areaSessionPolicyId':5}}", SMF_SESSION);
        CHECK(status_of(s) == 201);
        path = strdup(response_of(s)->location + strlen(NORTHBOUND));

        s = patch(path, "[{'op':'replace','path':'/mbsServInfo/mbsMediaComps/1/mbsQoSReq/maxBitRate','value':'2 Mbps'}]");
        r = next_request_to(PCF_CONTEXT);
        CHECK(r && !strcmp(r->method, "PATCH") && is_bound(r, cases[i].later));
        bind_next_answer(i ? NULL : "bl=nf-set; nfset=set2");
        answer(r, 204, NULL, NULL);
        CHECK(status_of(s) == 204);

        s = af_sends("DELETE", path, NULL);
        r = next_request();
        CHECK(r && !strcmp(r->method, "DELETE") && is_bound(r, i ? cases[i].later : "bl=nf-set; nfset=set2"));
        answer(r, 204, NULL, NULL);
        answer(next_request(), 204, NULL, NULL);
        CHECK(status_of(s) == 204);
        free(path);
    }
#undef PCF_ID
#undef PCF_SET
#undef OF_INSTANCE
}

/* The PCF that has the policy of the MBS session gets the request, even if the NRF gives another one with a better priority */
static void test_registered_pcf_of_the_bsf(void)
{
#define PCF(id, priority) "{\"nfInstanceId\":\"" id "\",\"nfType\":\"PCF\",\"nfStatus\":\"REGISTERED\",\"priority\":" priority \
    ",\"ipv4Addresses\":[\"127.0.0.13\"],\"nfServices\":[{\"serviceInstanceId\":\"1\",\"serviceName\":\"npcf-mbspolicyauth\"," \
    "\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\"}]}"
#define PCF_A "7a1f0c4e-0002-41f0-8000-00000000000a"
#define PCF_B "7a1f0c4e-0002-41f0-8000-00000000000b"
    static const char *const profiles[] = { PCF(PCF_B, "1"), PCF(PCF_A, "9") }, *const ids[] = { PCF_B, PCF_A };
    ogs_sbi_nf_instance_t *instances[2];
    ogs_sbi_xact_t *xact = NULL;
    const char *selected = NULL;
    sent_t *r = NULL;
    int i;

    for (i = 0; i < 2; i++) {
        cJSON *json = cJSON_Parse(profiles[i]);
        OpenAPI_nf_profile_t *profile = OpenAPI_nf_profile_parseFromJSON(json);

        instances[i] = ogs_sbi_nf_instance_add();
        ogs_sbi_nf_instance_set_id(instances[i], (char *)ids[i]);
        ogs_nnrf_nfm_handle_nf_profile(instances[i], profile);
        ogs_sbi_client_associate(instances[i]);
        OpenAPI_nf_profile_free(profile);
        cJSON_Delete(json);
    }

    create("'mbsSessionId':{'tmgi':" TMGI("0000f5") "},'locationDependent':true,'serviceType':'BROADCAST',"
            "'mbsServiceArea':{'taiList':[" TAI("000001") "]},'mbsServInfo':" SERVICE_INFO("1 Mbps"), "");
    answer(next_request(), 200, "[{'pcfFqdn':'pcf.example.org','pcfId':'" PCF_A "','bindLevel':'NF_INSTANCE'}]", NULL);
    r = next_request();
    CHECK(r && !strcmp(r->uri, "npcf-mbspolicyauth/v1/contexts") && r->target && !strcmp(r->target, PCF_A));
    CHECK(is_bound(r, "bl=nf-instance; nfinst=" PCF_A));
    xact = r ? ogs_sbi_xact_find_by_id(r->id) : NULL;
    selected = xact ? xact->sbi_object->service_name_array[xact->service_name].nf_instance_id : NULL;
    CHECK(selected && !strcmp(selected, PCF_A));
    answer(r, 403, NULL, NULL);

    for (i = 0; i < 2; i++)
        ogs_sbi_nf_instance_remove(instances[i]);
#undef PCF
#undef PCF_A
#undef PCF_B
}

static void test_without_policy_authorization(void)
{
    ogs_pool_id_t s;
    sent_t *r;

    nef_self()->policy_authorization = false;
    s = create("'tmgiAllocReq':true,'serviceType':'BROADCAST','mbsServInfo':" SERVICE_INFO("1 Mbps"), "");
    r = next_request();
    CHECK(r && !strcmp(r->uri, "nmbsmf-mbssession/v1/mbs-sessions"));
    CHECK(has(r, "/mbsSession/mbsServInfo", SERVICE_INFO("1 Mbps")));
    answer_nothing(r);
    CHECK(status_of(s) == 504);
    nef_self()->policy_authorization = true;
}

/* === Subscriptions ======================================================== */

/* What the MB-SMF sends, to the URI that the NEF gave it */
static int notify(const char *uri, const char *reports)
{
    return status_of(give_request("POST", uri, "application/json",
                fmt("{'eventList':{'eventReportList':[%s]}}", reports)));
}

static void test_subscription_with_the_session(void)
{
    ogs_pool_id_t s;
    sent_t *r, *n;
    char *path, *uri, *own, *ref;

    s = create("'mbsSessionId':{'tmgi':" TMGI("000111") "},'serviceType':'BROADCAST','mbsServInfo':"
            SERVICE_INFO("1 Mbps") ",'mbsSessionSubsc':{" EVENTS ",'notifyUri':'" AF_URI "','notifyCorrelationId':'c1'}",
            "");
    answer(next_request(), 201, "{}", PCF_CONTEXT);
    r = next_request();
    uri = strdup(string_at(r, "/mbsSession/mbsSessionSubsc/notifyUri"));
    CHECK(!strncmp(uri, "http://127.0.0.21:7777/nnef-callback/v1/", 40));
    CHECK(has(r, "/mbsSession/mbsSessionSubsc/notifyCorrelationId", NULL));
    answer_from(r, SMF_A, 201, "{'mbsSession':{'serviceType':'BROADCAST','mbsSessionSubsc':{" EVENTS ","
            "'mbsSessionSubscUri':'" SMF_SUBSCRIPTION "'}},'eventList':{'eventReportList':["
            "{'eventType':'BROADCAST_DELIVERY_STATUS','broadcastDelStatus':'STARTED'}]}}", SMF_SESSION);
    path = path_of(s);
    own = strdup(string_at(response_of(s), "/mbsSession/mbsSessionSubsc/mbsSessionSubscUri"));
    ref = strdup(string_at(response_of(s), "/mbsSession/mbsSessionSubsc/subscriptionId"));
    CHECK(!strncmp(own, NORTHBOUND SUBSCRIPTIONS "/", strlen(NORTHBOUND SUBSCRIPTIONS "/")));
    CHECK(strlen(own) > strlen(ref) && !strcmp(own + strlen(own) - strlen(ref), ref));
    CHECK(has(response_of(s), "/mbsSession/mbsSessionSubsc/notifyUri", NULL));
    CHECK(has(response_of(s), "/eventList", "{'eventReportList':[{'eventType':'BROADCAST_DELIVERY_STATUS',"
            "'broadcastDelStatus':'STARTED'}],'notifyCorrelationId':'c1'}"));

    /* both URIs that the AF may have */
    s = af_sends("GET", own + strlen(NORTHBOUND), NULL);
    CHECK(status_of(s) == 200);
    s = af_sends("GET", fmt("%s/subscriptions/%s", path, ref), NULL);
    CHECK(status_of(s) == 200);
    CHECK(has(response_of(s), "", "{'afId':'af-1','subscription':{" EVENTS "}}"));

    CHECK(notify(uri, "{'eventType':'BROADCAST_DELIVERY_STATUS','broadcastDelStatus':'TERMINATED'}") == 204);
    n = next_notification();
    CHECK(n && !strcmp(n->method, "POST") && !strcmp(n->uri, AF_URI) && n->is_http1);
    CHECK(has(n, "", "{'eventList':{'eventReportList':[{'eventType':'BROADCAST_DELIVERY_STATUS',"
            "'broadcastDelStatus':'TERMINATED'}],'notifyCorrelationId':'c1'}}"));
    af_answers(n, 204, NULL);

    /* the MB-SMF released the session: the one of the NEF goes too, with the context of the PCF */
    CHECK(notify(uri, "{'eventType':'MBS_REL_TMGI_EXPIRY'}") == 204);
    n = next_notification();
    CHECK(has(n, "/eventList/eventReportList/0/eventType", "'MBS_REL_TMGI_EXPIRY'"));
    af_answers(n, 204, NULL);
    r = next_request();
    CHECK(r && !strcmp(r->method, "DELETE") && !strcmp(r->uri, PCF_CONTEXT));
    answer(r, 204, NULL, NULL);
    s = af_sends("DELETE", path, NULL);
    CHECK(status_of(s) == 404);
    /* what the MB-SMF says of the session after its release */
    CHECK(notify(uri, "{'eventType':'BROADCAST_DELIVERY_STATUS','broadcastDelStatus':'TERMINATED'}") == 204);
    n = next_notification();
    CHECK(has(n, "/eventList/eventReportList/0/broadcastDelStatus", "'TERMINATED'"));
    af_answers(n, 204, NULL);
    run_timers(150);
    s = af_sends("GET", own + strlen(NORTHBOUND), NULL);
    CHECK(status_of(s) == 404);
    CHECK(notify(uri, "{'eventType':'BROADCAST_DELIVERY_STATUS'}") == 404);

    free(path);
    free(uri);
    free(own);
    free(ref);
}

static void test_subscription(void)
{
    char *path = have_session("'mbsSessionId':{'tmgi':" TMGI("000121") "},'serviceType':'BROADCAST'");
    char *expiry = strdup(time_in(100)), *first, *second, *uri;
    ogs_pool_id_t s;
    sent_t *r, *n;

    s = af_sends("POST", SUBSCRIPTIONS, "{'afId':'af-1','subscription':{" EVENTS ",'notifyUri':'" AF_URI "'}}");
    CHECK(status_of(s) == 400);
    CHECK(has(response_of(s), "/invalidParams/0/param", "'/subscription/mbsSessionId'"));

    s = af_sends("POST", SUBSCRIPTIONS, "{'afId':'af-1','subscription':{'mbsSessionId':{'tmgi':" TMGI("000121") "},"
            EVENTS ",'notifyUri':'" AF_URI "'}}");
    r = next_request();
    CHECK(r && !strcmp(r->method, "POST") && !strcmp(r->uri, "nmbsmf-mbssession/v1/mbs-sessions/subscriptions"));
    CHECK(r && r->target && !strcmp(r->target, SMF_A));
    CHECK(has(r, "/subscription/mbsSessionId", "{'tmgi':" TMGI("000121") "}"));
    uri = strdup(string_at(r, "/subscription/notifyUri"));
    answer(r, 201, "{'subscription':{'eventList':[{'eventType':'BROADCAST_DELIVERY_STATUS'}]},"
            "'eventList':{'eventReportList':[{'eventType':'BROADCAST_DELIVERY_STATUS','broadcastDelStatus':'STARTED'}]}}",
            SMF_SUBSCRIPTION);
    first = path_of(s);
    CHECK(!strncmp(first, SUBSCRIPTIONS "/", strlen(SUBSCRIPTIONS "/")));
    /* the events that the MB-SMF accepted */
    CHECK(has(response_of(s), "/subscription", "{'mbsSessionId':{'tmgi':" TMGI("000121") "},"
            "'eventList':[{'eventType':'BROADCAST_DELIVERY_STATUS'}]}"));
    n = next_notification();
    CHECK(has(n, "/eventList/eventReportList/0/broadcastDelStatus", "'STARTED'"));
    af_answers(n, 204, NULL);

    /* a second one, that expires */
    s = af_sends("POST", SUBSCRIPTIONS, "{'afId':'af-1','subscription':{'mbsSessionId':{'tmgi':" TMGI("000121") "},"
            EVENTS ",'notifyUri':'" AF_URI "'}}");
    answer(next_request(), 201, fmt("{'subscription':{" EVENTS ",'expiryTime':'%s'}}", expiry), SMF_SUBSCRIPTION "0");
    CHECK(has(response_of(s), "/subscription/expiryTime", fmt("'%s'", expiry)));
    second = path_of(s);
    s = af_sends("GET", SUBSCRIPTIONS, NULL);
    CHECK(status_of(s) == 200);
    CHECK(has(response_of(s), "/0/subscription/eventList/0/eventType", "'BROADCAST_DELIVERY_STATUS'"));
    CHECK(has(response_of(s), "/1/afId", "'af-1'") && has(response_of(s), "/2", NULL));
    run_timers(150);
    s = af_sends("GET", second, NULL);
    CHECK(status_of(s) == 404);

    s = af_sends("DELETE", first, NULL);
    r = next_request();
    CHECK(r && !strcmp(r->method, "DELETE") && !strcmp(r->uri, SMF_SUBSCRIPTION));
    answer(r, 204, NULL, NULL);
    CHECK(status_of(s) == 204);
    CHECK(notify(uri, "{'eventType':'BROADCAST_DELIVERY_STATUS'}") == 404);
    s = af_sends("GET", SUBSCRIPTIONS, NULL);
    CHECK(status_of(s) == 200 && has(response_of(s), "", "[]"));
    af_accept = "text/html";
    s = af_sends("GET", SUBSCRIPTIONS, NULL);
    CHECK(status_of(s) == 406);
    af_accept = "application/*";
    s = af_sends("GET", SUBSCRIPTIONS, NULL);
    CHECK(status_of(s) == 200);
    af_accept = NULL;

    s = af_sends("POST", SUBSCRIPTIONS, "{'afId':'af-1','subscription':{'mbsSessionId':{'tmgi':" TMGI("000121") "},"
            EVENTS ",'notifyUri':'" AF_URI "'}}");
    answer(next_request(), 404, "{'cause':'UNKNOWN_MBS_SESSION'}", NULL);
    CHECK(status_of(s) == 404);
    CHECK(has(response_of(s), "/cause", "'MBS_SESSION_CONTEXT_NOT_FOUND'"));

    delete_session(path);
    free(first);
    free(second);
    free(uri);
    free(expiry);
}

/* The session is released with the first of its two subscriptions that has a notification. */
static void test_release_of_a_session_with_two_subscriptions(void)
{
    ogs_pool_id_t s = create("'mbsSessionId':{'tmgi':" TMGI("000131") "},'serviceType':'BROADCAST','mbsSessionSubsc':{"
            EVENTS ",'notifyUri':'" AF_URI "'}", "");
    sent_t *r = next_request(), *n;
    char *uris[2], *path;
    int i;

    uris[1] = strdup(string_at(r, "/mbsSession/mbsSessionSubsc/notifyUri"));
    answer_from(r, SMF_A, 201, "{'mbsSession':{'serviceType':'BROADCAST','mbsSessionSubsc':{" EVENTS ","
            "'mbsSessionSubscUri':'" SMF_SUBSCRIPTION "'}}}", SMF_SESSION);
    path = path_of(s);
    s = af_sends("POST", SUBSCRIPTIONS, "{'afId':'af-1','subscription':{'mbsSessionId':{'tmgi':" TMGI("000131") "},"
            EVENTS ",'notifyUri':'" AF_URI "'}}");
    r = next_request();
    uris[0] = strdup(string_at(r, "/subscription/notifyUri"));
    answer(r, 201, "{'subscription':{" EVENTS "}}", SMF_SUBSCRIPTION "0");
    CHECK(status_of(s) == 201);

    for (i = 0; i < 2; i++) {
        CHECK(notify(uris[i], "{'eventType':'MBS_REL_TMGI_EXPIRY'}") == 204);
        n = next_notification();
        CHECK(has(n, "/eventList/eventReportList/0/eventType", "'MBS_REL_TMGI_EXPIRY'"));
        af_answers(n, 204, NULL);
        s = af_sends("DELETE", path, NULL);
        CHECK(status_of(s) == 404);
        CHECK(notify(uris[i], "{'eventType':'BROADCAST_DELIVERY_STATUS','broadcastDelStatus':'TERMINATED'}") == 204);
        n = next_notification();
        CHECK(has(n, "/eventList/eventReportList/0/broadcastDelStatus", "'TERMINATED'"));
        af_answers(n, 204, NULL);
    }
    CHECK(!next_request());
    run_timers(150);
    for (i = 0; i < 2; i++) {
        CHECK(notify(uris[i], "{'eventType':'BROADCAST_DELIVERY_STATUS'}") == 404);
        free(uris[i]);
    }
    free(path);
}

static void test_deletion_of_a_session_with_a_subscription(void)
{
    ogs_pool_id_t s = create("'mbsSessionId':{'tmgi':" TMGI("000132") "},'serviceType':'BROADCAST','mbsSessionSubsc':{"
            EVENTS ",'notifyUri':'" AF_URI "'}", "");
    sent_t *r = next_request(), *n;
    char *uri = strdup(string_at(r, "/mbsSession/mbsSessionSubsc/notifyUri")), *path;

    answer_from(r, SMF_A, 201, "{'mbsSession':{'serviceType':'BROADCAST','mbsSessionSubsc':{" EVENTS ","
            "'mbsSessionSubscUri':'" SMF_SUBSCRIPTION "'}}}", SMF_SESSION);
    path = path_of(s);
    s = af_sends("DELETE", path, NULL);
    answer(next_request(), 204, NULL, NULL);
    CHECK(status_of(s) == 204);

    /* the MB-SMF notifies the end after its answer */
    CHECK(notify(uri, "{'eventType':'BROADCAST_DELIVERY_STATUS','broadcastDelStatus':'TERMINATED'}") == 204);
    n = next_notification();
    CHECK(has(n, "/eventList/eventReportList/0/broadcastDelStatus", "'TERMINATED'"));
    af_answers(n, 204, NULL);
    run_timers(150);
    CHECK(notify(uri, "{'eventType':'BROADCAST_DELIVERY_STATUS'}") == 404);
    free(uri);
    free(path);
}

/* The MB-SMF with the lower value of priority is chosen, if the other does not have the features of the session. */
static void test_mb_smf_with_the_features_of_the_session(void)
{
#define MB_SMF(id, priority, features) "{'nfInstanceId':'" id "','nfType':'MB_SMF','nfStatus':'REGISTERED'," \
    "'priority':" priority ",'ipv4Addresses':['127.0.0.4'],'nfServices':[{'serviceInstanceId':'1'," \
    "'serviceName':'nmbsmf-mbssession','versions':[{'apiVersionInUri':'v1','apiFullVersion':'1.0.0'}]," \
    "'scheme':'http','nfServiceStatus':'REGISTERED','priority':" priority features "}]}"
#define AREA_MB_SMF(id, priority, tacs) "{'nfInstanceId':'" id "','nfType':'MB_SMF','nfStatus':'REGISTERED','priority':" priority "," \
    "'ipv4Addresses':['127.0.0.4'],'mbSmfInfoList':{'1':{'taiRangeList':[{'plmnId':" PLMN ",'tacRangeList':[{'pattern':'" tacs "'}]}]}}}"
#define SMF_C "7a1f0c4e-0001-41f0-8000-00000000000c"
#define SMF_D "7a1f0c4e-0001-41f0-8000-00000000000d"
    static const struct { const char *attribute, *target; } cases[] = {
        { "", SMF_C }, { ",'nrRedCapUeInfo':'NR_REDCAP_UE_ONLY'", SMF_D }, { ",'associatedSessionId':'x'", SMF_C },
    };
    ogs_sbi_nf_instance_t *nrf = ogs_sbi_self()->nrf_instance;
    sent_t *r;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        af_sends("POST", SESSIONS, fmt("{'afId':'af-1','mbsSession':{'tmgiAllocReq':true,'serviceType':'BROADCAST',"
                "'mbsServiceArea':{'taiList':[" TAI("000001") "]}%s},'suppFeat':'3'}", cases[i].attribute));
        answer(next_request_to("nnrf-disc"), 200, "{'validityPeriod':3600,'nfInstances':["
                MB_SMF(SMF_C, "4", ",'supportedFeatures':'1'") "," MB_SMF(SMF_D, "5", ",'supportedFeatures':'2'") "]}", NULL);
        r = next_request();
        CHECK(r && r->target && !strcmp(r->target, cases[i].target));
        CHECK(r && has(r, "/mbsSession/nrRedCapUeInfo", i == 1 ? "'NR_REDCAP_UE_ONLY'" : NULL));
        answer(r, 400, "{'status':400}", NULL);
    }

    /* The one of the lower priority does not have the area: its pattern is of another TAC, longer */
    af_sends("POST", SESSIONS, "{'afId':'af-1','mbsSession':{'tmgiAllocReq':true,'serviceType':'BROADCAST',"
            "'mbsServiceArea':{'taiList':[" TAI("54E0FF") "]}},'suppFeat':'3'}");
    answer(next_request_to("nnrf-disc"), 200, "{'validityPeriod':3600,'nfInstances':["
            AREA_MB_SMF(SMF_C, "4", "54E[0-9]") "," AREA_MB_SMF(SMF_D, "5", "^54E0[0-9A-F]{2}$") "]}", NULL);
    r = next_request();
    CHECK(r && r->target && !strcmp(r->target, SMF_D));
    answer(r, 400, "{'status':400}", NULL);

    /* Without an NRF, the SCP chooses with the same criteria */
    ogs_sbi_self()->nrf_instance = NULL;
    af_sends("POST", SESSIONS, "{'afId':'af-1','mbsSession':{'tmgiAllocReq':true,'serviceType':'BROADCAST',"
            "'snssai':{'sst':1},'dnn':'mbs','nrRedCapUeInfo':'NR_REDCAP_UE_ONLY','mbsServiceArea':{'taiList':[" TAI("000001") "],"
            "'ncgiList':[{'tai':" TAI("000001") ",'cellList':[{'plmnId':" PLMN ",'nrCellId':'000000010'}]}]}},'suppFeat':'3'}");
    r = next_request();
    CHECK(r && !r->target && r->factors);
    {
        cJSON *expected = cJSON_Parse("{\"tai-list\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}],"
                "\"preferred-features\":{\"nmbsmf-mbssession\":\"2\"},\"sst\":1,\"dnn\":\"mbs\"}");

        CHECK(r && cJSON_Compare(r->factors, expected, true));
        cJSON_Delete(expected);
    }
    answer(r, 400, "{'status':400}", NULL);
    ogs_sbi_self()->nrf_instance = nrf;
}

static bool update_of_a_nested_session(void)
{
    ogs_pool_id_t s;
    char *path;

    nef_self()->policy_authorization = false;
    path = have_session(fmt("'mbsSessionId':{'tmgi':" TMGI("0000d3") "},'serviceType':'MULTICAST','mbsServInfo':{"
                "'mbsMediaComps':{'1':{'mbsMedCompNum':1}},'unknown':%s}", nested(60)));
    s = patch(path, "[{'op':'add','path':'/activityStatus','value':'INACTIVE'}]");
    answer(next_request(), 204, NULL, NULL);
    CHECK(status_of(s) == 204);
    s = patch(path, fmt("[{'op':'test','path':'/mbsServInfo/unknown','value':%s}]", nested(60)));
    CHECK(status_of(s) == 204);
    return !failures;
}

static bool copies_in_a_session(void)
{
    char *path, *copies = copies_into_itself("/mbsServInfo", 40), *many;
    ogs_pool_id_t s;
    int i;

    nef_self()->policy_authorization = false;
    path = have_session("'mbsSessionId':{'tmgi':" TMGI("0000d4") "},'serviceType':'MULTICAST','mbsServInfo':{"
            "'mbsMediaComps':{'1':{'mbsMedCompNum':1}}}");
    s = patch(path, copies);
    CHECK(status_of(s) == 400);
    CHECK(has(response_of(s), "/cause", "'MANDATORY_IE_INCORRECT'"));
    s = patch(path, "[{'op':'test','path':'/mbsServInfo','value':{'mbsMediaComps':{'1':{'mbsMedCompNum':1}}}}]");
    CHECK(status_of(s) == 204);

    /* one operation over the limit */
    many = ogs_strdup("[");
    for (i = 0; i <= OGS_SBI_MAX_NUM_OF_PATCH_ITEM; i++)
        many = ogs_mstrcatf(many, "%s{\"op\":\"test\",\"path\":\"/serviceType\",\"value\":\"MULTICAST\"}", i ? "," : "");
    many = ogs_mstrcatf(many, "]");
    s = patch(path, many);
    CHECK(status_of(s) == 400);
    CHECK(!next_request());
    ogs_free(many);
    ogs_free(copies);
    return !failures;
}

static void test_nested_values(void)
{
    CHECK(is_bounded(copies_in_a_session));
    CHECK(is_bounded(update_of_a_nested_session));
}

int main(void)
{
    fixture_setup(config);
    ogs_local_conf()->time.message.duration = ogs_time_from_msec(100);
    CHECK(nef_self()->policy_authorization);

    test_creation();
    test_creation_that_the_mb_smf_refuses();
    test_requests_with_errors();
    test_place();
    test_reduced_place_is_in_that_of_the_af();
    test_mb_smf_with_the_features_of_the_session();
    test_intended_service_area();
    test_update();
    test_requests_that_cross();
    test_deletion_that_fails();
    test_creation_that_nobody_waits_for();

    test_policy_authorization();
    test_a_creation_that_fails_is_undone();
    test_location_dependent_session();
    test_routing_to_the_pcf_of_the_bsf();
    test_registered_pcf_of_the_bsf();
    test_without_policy_authorization();
    test_nested_values();

    test_subscription_with_the_session();
    test_subscription();
    test_release_of_a_session_with_two_subscriptions();
    test_deletion_of_a_session_with_a_subscription();
    CHECK(num_of_unseen() == 0);

    fixture_teardown();

    printf("nef-mbs-session: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
