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

/* Nnef_MBSTMGI, and what the northbound APIs have in common (TS 29.522 clause 5.19) */

#include "nef-fixture.h"
#include "mbs-tmgi.h"

#define ALLOCATE "/3gpp-mbs-tmgi/v1/allocate"
#define DEALLOCATE "/3gpp-mbs-tmgi/v1/deallocate"

#define PLMN "{'mcc':'999','mnc':'70'}"
#define TMGI(id) "{'mbsServiceId':'" id "','plmnId':" PLMN "}"
#define TAI(tac) "{'plmnId':" PLMN ",'tac':'" tac "'}"

#define SMF_A "7a1f0c4e-0001-41f0-8000-00000000000a"
#define SMF_B "7a1f0c4e-0001-41f0-8000-00000000000b"

static const char config[] =
    "  af:\n"
    "    - id: af-1\n"
    "    - id: af-2\n"
    "      service_name:\n"
    "        - 3gpp-mbs-session\n"
    "        - 3gpp-mbs-tmgi\n"
    "    - id: af-3\n"
    "      service_name: 3gpp-mbs-session\n"
    "  area:\n"
    "    - tai:\n"
    "        plmn_id: { mcc: 999, mnc: 70 }\n"
    "        tac: 1\n"
    "      geographic_area:\n"
    "        circle: { lat: 39.4800, lon: -0.3400, radius: 500 }\n"
    "      civic_address: { country: ES, A3: Valencia, A6: Camino de Vera }\n"
    "    - tai:\n"
    "        plmn_id: { mcc: 999, mnc: 70 }\n"
    "        tac: 2\n"
    "      nr_cell_id: [ '000000010', '000000011' ]\n"
    "      geographic_area:\n"
    "        polygon:\n"
    "          - { lat: 39.4700, lon: -0.3800 }\n"
    "          - { lat: 39.4700, lon: -0.3700 }\n"
    "          - { lat: 39.4750, lon: -0.3700 }\n"
    "          - { lat: 39.4750, lon: -0.3800 }\n"
    "      civic_address: { country: ES, A3: Valencia, A6: Colon }\n";

/* The profile of an MB-SMF in the answer of the NRF */
#define MB_SMF(id, info) "{'nfInstanceId':'" id "','nfType':'SMF','nfStatus':'REGISTERED'," \
    "'collocatedNfInstances':[{'nfInstanceId':'" id "','nfType':'MB_SMF'}],'ipv4Addresses':['127.0.0.4']" info "}"
#define TAIS(list) ",'mbSmfInfoList':{'0':{'taiList':[" list "]}}"
#define FOUND(list) "{'validityPeriod':3600,'nfInstances':[" list "]}"

static ogs_pool_id_t allocate(const char *body)
{
    return af_sends("POST", ALLOCATE, body);
}

/* A TMGI for af_id from the MB-SMF nf_instance_id */
static void have_tmgi(const char *id, const char *af_id, const char *nf_instance_id, const char *time, const char *more)
{
    ogs_pool_id_t s = allocate(fmt("{'afId':'%s','tmgiParams':{'tmgiNumber':1}%s}", af_id, more));

    answer_from(next_request(), nf_instance_id, 200, fmt("{'tmgiList':[{'mbsServiceId':'%s','plmnId':" PLMN "}],"
            "'expirationTime':'%s'}", id, time), NULL);
    CHECK(response_of(s) && response_of(s)->status == 200);
}

static void deallocate(const char *id, const char *af_id)
{
    ogs_pool_id_t s = af_sends("POST", DEALLOCATE,
            fmt("{'afId':'%s','tmgis':[{'mbsServiceId':'%s','plmnId':" PLMN "}]}", af_id, id));

    answer(next_request(), 204, NULL, NULL);
    CHECK(response_of(s) && response_of(s)->status == 204);
}

static void test_allocation(void)
{
    const char *time = "2099-01-01T00:00:00Z";
    ogs_pool_id_t s = allocate("{'afId':'af-1','tmgiParams':{'tmgiNumber':2},'suppFeat':'3'}");
    sent_t *r = next_request();

    CHECK(r && !strcmp(r->method, "POST") && !strcmp(r->uri, "nmbsmf-tmgi/v1/tmgi"));
    CHECK(r && r->user_agent && !strcmp(r->user_agent, "NEF"));
    CHECK(has(r, "", "{'tmgiNumber':2}"));
    CHECK(!response_of(s));

    answer_from(r, SMF_A, 200, fmt("{'tmgiList':[" TMGI("0000a1") "," TMGI("0000a2") "],'expirationTime':'%s',"
            "'nid':'0123456789A'}", time), NULL);
    CHECK(response_of(s) && response_of(s)->status == 200);
    /* the feature Notification_websocket is not supported */
    CHECK(has(response_of(s), "", fmt("{'tmgiInfo':{'tmgiList':[" TMGI("0000a1") "," TMGI("0000a2") "],"
            "'expirationTime':'%s','nid':'0123456789A'},'suppFeat':'2'}", time)));

    s = allocate("{'afId':'af-1','tmgiParams':{'tmgiNumber':1}}");
    answer_from(next_request(), SMF_A, 200, fmt("{'tmgiList':[" TMGI("0000a3") "],'expirationTime':'%s'}", time), NULL);
    CHECK(has(response_of(s), "/suppFeat", NULL));

    deallocate("0000a1", "af-1");
    deallocate("0000a2", "af-1");
    deallocate("0000a3", "af-1");
}

static void test_refresh_goes_to_the_mb_smf_of_each_tmgi(void)
{
    ogs_pool_id_t s;
    sent_t *r;

    have_tmgi("0000b1", "af-1", SMF_A, "2099-01-01T00:00:00Z", "");
    have_tmgi("0000b2", "af-1", SMF_B, "2099-01-01T00:00:00Z", "");

    s = allocate("{'afId':'af-1','tmgiParams':{'tmgiNumber':1,'tmgiList':["
            TMGI("0000B1") "," TMGI("0000b2") "," TMGI("0000b9") "]}}");
    r = next_request();
    CHECK(r && r->target && !strcmp(r->target, SMF_A));
    CHECK(has(r, "", "{'tmgiList':[" TMGI("0000B1") "]}"));
    answer_from(r, SMF_A, 200, "{'tmgiList':[" TMGI("0000b1") "],'expirationTime':'2099-03-01T00:00:00Z'}", NULL);
    r = next_request();
    CHECK(r && r->target && !strcmp(r->target, SMF_B));
    CHECK(has(r, "", "{'tmgiList':[" TMGI("0000b2") "]}"));
    answer_from(r, SMF_B, 200, "{'tmgiList':[" TMGI("0000b2") "],'expirationTime':'2099-02-01T00:00:00Z'}", NULL);
    /* the NEF does not know who gave it */
    r = next_request();
    CHECK(r && !r->target);
    answer_from(r, SMF_B, 200, "{'tmgiList':[" TMGI("0000b9") "],'expirationTime':'2099-04-01T00:00:00Z'}", NULL);
    /* and the new one at last */
    r = next_request();
    CHECK(has(r, "", "{'tmgiNumber':1}"));
    CHECK(!response_of(s));
    answer_from(r, SMF_A, 200, "{'tmgiList':[" TMGI("0000b3") "],'expirationTime':'2099-05-01T00:00:00Z'}", NULL);

    CHECK(response_of(s) && response_of(s)->status == 200);
    CHECK(has(response_of(s), "/tmgiInfo/expirationTime", "'2099-02-01T00:00:00Z'"));
    CHECK(has(response_of(s), "/tmgiInfo/tmgiList",
            "[" TMGI("0000b1") "," TMGI("0000b2") "," TMGI("0000b9") "," TMGI("0000b3") "]"));

    /* the TMGIs of several MB-SMFs are deallocated in each one */
    s = af_sends("POST", DEALLOCATE, "{'afId':'af-1','tmgis':["
            TMGI("0000b1") "," TMGI("0000b2") "," TMGI("0000b9") "," TMGI("0000b3") "]}");
    r = next_request();
    CHECK(r && !strcmp(r->method, "DELETE") && r->target && !strcmp(r->target, SMF_A));
    CHECK(r && !strcmp(r->uri, "nmbsmf-tmgi/v1/tmgi?tmgi-list="
            "[{\"mbsServiceId\":\"0000b1\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}},"
            "{\"mbsServiceId\":\"0000b3\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}]"));
    answer(r, 204, NULL, NULL);
    CHECK(!response_of(s));
    r = next_request();
    CHECK(r && r->target && !strcmp(r->target, SMF_B));
    answer(r, 204, NULL, NULL);
    CHECK(response_of(s) && response_of(s)->status == 204);
}

static void test_a_refused_refresh_allocates_nothing(void)
{
    ogs_pool_id_t s = allocate("{'afId':'af-1','tmgiParams':{'tmgiNumber':1,'tmgiList':[" TMGI("0000c1") "]}}");

    answer(next_request(), 404, "{'status':404,'cause':'UNKNOWN_TMGI'}", NULL);
    CHECK(response_of(s) && response_of(s)->status == 404);
    CHECK(has(response_of(s), "/cause", "'UNKNOWN_TMGI'"));
    CHECK(response_of(s) && !strcmp(response_of(s)->content_type, "application/problem+json"));
    CHECK(!next_request());
}

static void test_tmgi_of_another_af(void)
{
    ogs_pool_id_t s;

    have_tmgi("0000d1", "af-1", SMF_A, "2099-01-01T00:00:00Z", "");
    s = allocate("{'afId':'af-2','tmgiParams':{'tmgiList':[" TMGI("0000d1") "]}}");
    CHECK(response_of(s) && response_of(s)->status == 403);
    s = af_sends("POST", DEALLOCATE, "{'afId':'af-2','tmgis':[" TMGI("0000d1") "]}");
    CHECK(response_of(s) && response_of(s)->status == 403);
    CHECK(!next_request());
    deallocate("0000d1", "af-1");
}

static void test_failures_of_the_mb_smf(void)
{
    static const struct {
        int status;
        const char *json;
        int expected;
        const char *cause;
    } cases[] = {
        { 500, "{'cause':'SYSTEM_FAILURE'}", 500, "'UNSPECIFIED_NF_FAILURE'" },
        { 503, NULL, 503, NULL },
        { 429, NULL, 503, NULL },
        { 504, NULL, 504, "'TARGET_NF_NOT_REACHABLE'" },
        { 403, "{'cause':'SOMETHING_INTERNAL'}", 403, NULL },
        { 200, "{'tmgiList':[" TMGI("0000e1") "]}", 500, "'UNSPECIFIED_NF_FAILURE'" },
    };
    ogs_pool_id_t s;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        s = allocate("{'afId':'af-1','tmgiParams':{'tmgiNumber':1}}");
        answer(next_request(), cases[i].status, cases[i].json, NULL);
        CHECK(response_of(s) && response_of(s)->status == cases[i].expected);
        CHECK(has(response_of(s), "/cause", cases[i].cause));
    }

    s = allocate("{'afId':'af-1','tmgiParams':{'tmgiNumber':1}}");
    answer_nothing(next_request());
    CHECK(response_of(s) && response_of(s)->status == 504);
}

static void test_mb_smf_that_covers_the_area(void)
{
    ogs_pool_id_t s = allocate("{'afId':'af-1','tmgiParams':{'tmgiNumber':1},"
            "'mbsServiceArea':{'taiList':[" TAI("000001") "," TAI("00000b") "]}}");
    sent_t *r = next_request();

    CHECK(r && !strcmp(r->method, "GET") && strstr(r->uri, "http://127.0.0.201:7777/nnrf-disc/v1/nf-instances?"));
    CHECK(r && strstr(r->uri, "target-nf-type=MB_SMF") && strstr(r->uri, "requester-nf-type=NEF"));
    answer(r, 200, FOUND(MB_SMF(SMF_A, TAIS(TAI("000001"))) ","
            MB_SMF(SMF_B, ",'mbSmfInfoList':{'0':{'taiList':[" TAI("000001") "]},'1':{'taiRangeList':[{'plmnId':" PLMN
                ",'tacRangeList':[{'start':'000002','end':'00000F'}]}]}}")), NULL);
    r = next_request();
    CHECK(r && r->target && !strcmp(r->target, SMF_B));
    answer_from(r, SMF_B, 200, "{'tmgiList':[" TMGI("0000f1") "],'expirationTime':'2099-01-01T00:00:00Z'}", NULL);
    CHECK(response_of(s) && response_of(s)->status == 200);
    deallocate("0000f1", "af-1");

    /* without a list, an MB-SMF serves any tracking area */
    s = allocate("{'afId':'af-1','tmgiParams':{'tmgiNumber':1},'mbsServiceArea':{'taiList':[" TAI("000001") "]}}");
    answer(next_request(), 200, FOUND(MB_SMF(SMF_A, ",'mbSmfInfoList':{'0':{}}")), NULL);
    r = next_request();
    CHECK(r && r->target && !strcmp(r->target, SMF_A));
    answer_nothing(r);

    s = allocate("{'afId':'af-1','tmgiParams':{'tmgiNumber':1},'mbsServiceArea':{'taiList':[" TAI("000001") "]}}");
    answer_nothing(next_request());
    CHECK(response_of(s) && response_of(s)->status == 503);
}

static void test_area_that_no_mb_smf_covers_alone(void)
{
    ogs_pool_id_t s = allocate("{'afId':'af-1','tmgiParams':{'tmgiNumber':1},'mbsServiceArea':{"
            "'taiList':[" TAI("000001") "," TAI("000003") "],'ncgiList':[{'tai':" TAI("000001") ","
            "'cellList':[{'plmnId':" PLMN ",'nrCellId':'000000010'}]}]}}");

    answer(next_request(), 200,
            FOUND(MB_SMF(SMF_A, TAIS(TAI("000003"))) "," MB_SMF(SMF_B, TAIS(TAI("000001")))), NULL);
    CHECK(response_of(s) && response_of(s)->status == 403);
    CHECK(has(response_of(s), "/cause", "'MBS_SERVICE_AREA_TOO_LARGE'"));
    CHECK(has(response_of(s), "/reducedMbsServArea", "{'taiList':[" TAI("000001") "],'ncgiList':[{'tai':"
            TAI("000001") ",'cellList':[{'plmnId':" PLMN ",'nrCellId':'000000010'}]}]}"));
    CHECK(has(response_of(s), "/reducedMbsServAreas", "[{'taiList':[" TAI("000003") "]}]"));
    CHECK(!next_request());

    s = allocate("{'afId':'af-1','tmgiParams':{'tmgiNumber':1},'mbsServiceArea':{'taiList':[" TAI("000009") "]}}");
    answer(next_request(), 200, FOUND(MB_SMF(SMF_A, TAIS(TAI("000003")))), NULL);
    CHECK(response_of(s) && response_of(s)->status == 403);
    CHECK(has(response_of(s), "/cause", "'MBS_SERVICE_AREA_NOT_SUPPORTED'"));
}

/* The area of the request in the places that the AF knows, and the tracking areas for which the NRF is asked */
static void test_places(void)
{
    static const struct {
        const char *area;
        bool tai_1, cells_2;
    } cases[] = {
        /* about 300 m from the centre of the circle, and about 900 */
        { "'geographicAreaList':[{'shape':'POINT','point':{'lat':39.4827,'lon':-0.34}}]", true, false },
        { "'geographicAreaList':[{'shape':'POINT','point':{'lat':39.4881,'lon':-0.34}}]", false, false },
        { "'geographicAreaList':[{'shape':'POINT_UNCERTAINTY_CIRCLE','point':{'lat':39.4881,'lon':-0.34},"
            "'uncertainty':500}]", true, false },
        { "'geographicAreaList':[{'shape':'POINT','point':{'lat':39.472,'lon':-0.375}}]", false, true },
        /* a polygon that crosses the one of the operator, without a vertex in it */
        { "'geographicAreaList':[{'shape':'POLYGON','pointList':[{'lat':39.46,'lon':-0.376},{'lat':39.46,'lon':-0.374},"
            "{'lat':39.49,'lon':-0.374},{'lat':39.49,'lon':-0.376}]}]", false, true },
        /* and one around both */
        { "'geographicAreaList':[{'shape':'POLYGON','pointList':[{'lat':39.4,'lon':-0.4},{'lat':39.4,'lon':-0.3},"
            "{'lat':39.5,'lon':-0.3},{'lat':39.5,'lon':-0.4}]}]", true, true },
        { "'geographicAreaList':[{'shape':'ELLIPSOID_ARC','point':{'lat':39.4881,'lon':-0.34},'innerRadius':300,"
            "'uncertaintyRadius':200,'offsetAngle':0,'includedAngle':90,'confidence':90}]", true, false },
        { "'civicAddressList':[{'country':'ES','A3':'valencia'}]", true, true },
        { "'civicAddressList':[{'A6':'Colon','HNO':'1'}]", false, true },
        { "'civicAddressList':[{'country':'ES','A3':'Madrid'}]", false, false },
        { "'civicAddressList':[{'HNO':'1'}]", false, false },
    };
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        ogs_pool_id_t s = allocate(fmt("{'afId':'af-1','tmgiParams':{'tmgiNumber':1},'extMbsServiceArea':{%s}}",
                    cases[i].area));

        if (!cases[i].tai_1 && !cases[i].cells_2) {
            CHECK(response_of(s) && response_of(s)->status == 403);
            CHECK(has(response_of(s), "/cause", "'MBS_SERVICE_AREA_NOT_SUPPORTED'"));
            continue;
        }

        /* what is refused shows the area: nobody serves it whole */
        answer(next_request(), 200, FOUND(MB_SMF(SMF_A, TAIS(TAI("000001"))) "," MB_SMF(SMF_B, TAIS(TAI("000002")))),
                NULL);
        if (cases[i].tai_1 && cases[i].cells_2) {
            CHECK(has(response_of(s), "/cause", "'MBS_SERVICE_AREA_TOO_LARGE'"));
            CHECK(has(response_of(s), "/reducedMbsServArea", NULL));
            if (strstr(cases[i].area, "civic")) {
                CHECK(has(response_of(s), "/reducedExtMbsServArea",
                        "{'civicAddressList':[{'country':'ES','A3':'Valencia','A6':'Camino de Vera'}]}"));
                CHECK(has(response_of(s), "/reducedExtMbsServAreas",
                        "[{'civicAddressList':[{'country':'ES','A3':'Valencia','A6':'Colon'}]}]"));
            } else {
                CHECK(has(response_of(s), "/reducedExtMbsServArea", "{'geographicAreaList':[{'shape':"
                        "'POINT_UNCERTAINTY_CIRCLE','point':{'lat':39.48,'lon':-0.34},'uncertainty':500}]}"));
                CHECK(has(response_of(s), "/reducedExtMbsServAreas/0/geographicAreaList/0",
                        "{'shape':'POLYGON','pointList':[{'lat':39.47,'lon':-0.38},{'lat':39.47,'lon':-0.37},"
                        "{'lat':39.475,'lon':-0.37},{'lat':39.475,'lon':-0.38}]}"));
            }
        } else {
            sent_t *r = next_request();

            CHECK(r && r->target && !strcmp(r->target, cases[i].tai_1 ? SMF_A : SMF_B));
            answer_nothing(r);
        }
    }
}

static void test_expiry_is_notified(void)
{
    const char *more = ",'notificationUri':'http://127.0.0.30:8080/expiry'";
    char *time = strdup(time_in(120)), *later = strdup(time_in(260));
    ogs_pool_id_t s;
    sent_t *n;

    s = allocate("{'afId':'af-1','tmgiParams':{'tmgiNumber':2},"
            "'notificationUri':'http://127.0.0.30:8080/expiry'}");
    answer_from(next_request(), SMF_A, 200, fmt("{'tmgiList':[" TMGI("000101") "," TMGI("000102") "],"
            "'expirationTime':'%s'}", time), NULL);
    CHECK(response_of(s) && response_of(s)->status == 200);
    have_tmgi("000103", "af-1", SMF_A, time, "");
    have_tmgi("000104", "af-1", SMF_A, time, more);
    /* the last one is refreshed */
    s = allocate("{'afId':'af-1','tmgiParams':{'tmgiList':[" TMGI("000104") "]}}");
    answer_from(next_request(), SMF_A, 200,
            fmt("{'tmgiList':[" TMGI("000104") "],'expirationTime':'%s'}", later), NULL);
    CHECK(!next_notification());

    run_timers(150);
    n = next_notification();
    CHECK(n && !strcmp(n->method, "POST") && !strcmp(n->uri, "http://127.0.0.30:8080/expiry"));
    CHECK(n && n->is_http1);
    CHECK(has(n, "", "{'tmgis':[" TMGI("000101") "," TMGI("000102") "]}"));
    CHECK(!next_notification());

    /* a redirection is followed once */
    af_answers(n, 307, "http://127.0.0.31:8080/other");
    n = next_notification();
    CHECK(n && !strcmp(n->uri, "http://127.0.0.31:8080/other"));
    CHECK(has(n, "/tmgis/1", TMGI("000102")));
    af_answers(n, 307, "http://127.0.0.31:8080/other");
    CHECK(!next_notification());

    run_timers(150);
    n = next_notification();
    CHECK(has(n, "", "{'tmgis':[" TMGI("000104") "]}"));
    af_answers(n, 0, NULL);
    CHECK(!next_notification());
    free(time);
    free(later);
}

static void test_expiry_with_a_clock_that_goes_back(void)
{
    cJSON *json = cJSON_Parse("{\"mbsServiceId\":\"000108\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}");
    nef_tmgi_t *tmgi = NULL;
    sent_t *n;

    have_tmgi("000108", "af-1", SMF_A, time_in(60), ",'notificationUri':'http://127.0.0.30:8080/expiry'");
    tmgi = nef_tmgi_find(json);
    CHECK(tmgi != NULL);
    if (tmgi)
        tmgi->expiration_time += ogs_time_from_msec(150);
    run_timers(80);
    CHECK(!next_notification());
    run_timers(200);
    n = next_notification();
    CHECK(has(n, "", "{'tmgis':[" TMGI("000108") "]}"));
    if (n)
        af_answers(n, 204, NULL);
    cJSON_Delete(json);
}

static void test_expiry_of_two_uris_and_a_refresh(void)
{
    char *time = strdup(time_in(60));
    bool is_one;
    sent_t *n;
    int i;

    have_tmgi("000105", "af-1", SMF_A, time, ",'notificationUri':'http://127.0.0.30:8080/one'");
    have_tmgi("000106", "af-1", SMF_A, time, ",'notificationUri':'http://127.0.0.30:8080/two'");
    have_tmgi("000107", "af-1", SMF_A, time, ",'notificationUri':'http://127.0.0.30:8080/three'");
    expire_timers(80);
    /* its timer already expired, but the NEF does not know it yet */
    have_tmgi("000107", "af-1", SMF_A, "2099-01-01T00:00:00Z", "");

    run_timers(0);
    /* in any order: the timers of one time do not start together */
    is_one = false;
    for (i = 0; i < 2; i++) {
        n = next_notification();
        is_one = i == 0 ? n && !strcmp(n->uri, "http://127.0.0.30:8080/one") : !is_one;
        CHECK(n && !strcmp(n->uri, is_one ? "http://127.0.0.30:8080/one" : "http://127.0.0.30:8080/two"));
        CHECK(has(n, "", is_one ? "{'tmgis':[" TMGI("000105") "]}" : "{'tmgis':[" TMGI("000106") "]}"));
        af_answers(n, 204, NULL);
    }
    CHECK(!next_notification());
    deallocate("000107", "af-1");
    free(time);
}

static bool have_client(int port)
{
    ogs_sbi_client_t *client = NULL;

    ogs_list_for_each(&ogs_sbi_self()->client_list, client)
        if (client->addr && OGS_PORT(client->addr) == port)
            return true;
    return false;
}

/* The URIs of the AFs do not take the clients of the NFs, and the client of an AF that has not answered yet stays */
static void test_notifications_to_many_afs(void)
{
    static ogs_lnode_t connection;
    ogs_sbi_client_t *busy = NULL, *of_nf = NULL;
    ogs_sockaddr_t *addr = NULL;
    sent_t *n;
    int i;

    for (i = 0; i < (int)ogs_app()->pool.nf + 6; i++) {
        have_tmgi("000112", "af-1", SMF_A, "2099-01-01T00:00:00Z",
                fmt(",'notificationUri':'http://127.0.0.31:%d/expiry','requestTestNotification':true,'suppFeat':'2'", 10000 + i));
        n = next_notification();
        CHECK(n != NULL);
        if (n)
            af_answers(n, 204, NULL);
        if (i == 0) {
            busy = ogs_list_last(&ogs_sbi_self()->client_list);
            ogs_list_add(&busy->connection_list, &connection);
        }
        deallocate("000112", "af-1");
    }
    CHECK(have_client(10000) && !have_client(10001) && have_client(10000 + i - 1));
    ogs_list_init(&busy->connection_list);

    ogs_assert(ogs_getaddrinfo(&addr, AF_INET, "127.0.0.4", 7788, 0) == OGS_OK);
    of_nf = ogs_sbi_client_add(OpenAPI_uri_scheme_http, NULL, 0, addr, NULL);
    CHECK(of_nf != NULL);
    if (of_nf)
        ogs_sbi_client_remove(of_nf);
    ogs_freeaddrinfo(addr);
}

static void test_test_notification(void)
{
    static const struct {
        const char *more;
        bool is_sent;
    } cases[] = {
        { ",'requestTestNotification':true,'suppFeat':'2'", true },
        { ",'requestTestNotification':false,'suppFeat':'2'", false },
        { ",'requestTestNotification':true", false },
        { ",'requestTestNotification':true,'suppFeat':'1'", false },
    };
    sent_t *n;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        have_tmgi("000111", "af-1", SMF_A, "2099-01-01T00:00:00Z",
                fmt(",'notificationUri':'http://127.0.0.30:8080/expiry'%s", cases[i].more));
        n = next_notification();
        CHECK(!n == !cases[i].is_sent);
        if (n) {
            CHECK(has(n, "", "{'subscription':'http://127.0.0.122:7777/3gpp-mbs-tmgi/v1/allocate'}"));
            af_answers(n, 204, NULL);
        }
        deallocate("000111", "af-1");
    }
}

static void test_requests_with_errors(void)
{
    static const struct {
        const char *body;
        const char *cause, *param;
    } cases[] = {
        { "{'tmgiParams':{'tmgiNumber':1}}", "'MANDATORY_IE_MISSING'", "'/afId'" },
        { "{'afId':'af-1'}", "'MANDATORY_IE_MISSING'", "'/tmgiParams'" },
        { "{'afId':1,'tmgiParams':{'tmgiNumber':1}}", "'MANDATORY_IE_INCORRECT'", "'/afId'" },
        { "{'afId':'af-1','tmgiParams':{}}", "'MANDATORY_IE_MISSING'", "'/tmgiParams/tmgiNumber'" },
        { "{'afId':'af-1','tmgiParams':{'tmgiNumber':0}}", "'MANDATORY_IE_INCORRECT'", "'/tmgiParams/tmgiNumber'" },
        { "{'afId':'af-1','tmgiParams':{'tmgiNumber':256}}", "'MANDATORY_IE_INCORRECT'", "'/tmgiParams/tmgiNumber'" },
        { "{'afId':'af-1','tmgiParams':{'tmgiNumber':1.5}}", "'MANDATORY_IE_INCORRECT'", "'/tmgiParams/tmgiNumber'" },
        { "{'afId':'af-1','tmgiParams':{'tmgiList':[]}}", "'MANDATORY_IE_INCORRECT'", "'/tmgiParams/tmgiList'" },
        { "{'afId':'af-1','tmgiParams':{'tmgiList':[{'mbsServiceId':'00001','plmnId':" PLMN "}]}}",
            "'MANDATORY_IE_INCORRECT'", "'/tmgiParams/tmgiList/0/mbsServiceId'" },
        { "{'afId':'af-1','tmgiParams':{'tmgiNumber':1},'notificationUri':'expiry'}",
            "'OPTIONAL_IE_INCORRECT'", "'/notificationUri'" },
        { "{'afId':'af-1','tmgiParams':{'tmgiNumber':1},'notificationUri':'http://user@af/expiry'}",
            "'OPTIONAL_IE_INCORRECT'", "'/notificationUri'" },
        { "{'afId':'af-1','tmgiParams':{'tmgiNumber':1},'suppFeat':'xyz'}", "'OPTIONAL_IE_INCORRECT'", "'/suppFeat'" },
        { "{'afId':'af-1','tmgiParams':{'tmgiNumber':1},'mbsServiceArea':{}}",
            "'MANDATORY_IE_MISSING'", "'/mbsServiceArea/ncgiList'" },
        { "{'afId':'af-1','tmgiParams':{'tmgiNumber':1},'mbsServiceArea':{'taiList':[" TAI("000001") "]},"
            "'extMbsServiceArea':{'civicAddressList':[{'country':'ES'}]}}",
            "'OPTIONAL_IE_INCORRECT'", "'/extMbsServiceArea'" },
        { "{'afId':'af-1','tmgiParams':{'tmgiNumber':1},'extMbsServiceArea':{'geographicAreaList':["
            "{'shape':'POLYGON','pointList':[{'lat':1,'lon':1},{'lat':1,'lon':2}]}]}}",
            "'OPTIONAL_IE_INCORRECT'", "'/extMbsServiceArea/geographicAreaList/0/pointList'" },
        { "{'afId':'af-1','tmgiParams':{'tmgiNumber':1},'extMbsServiceArea':{'geographicAreaList':["
            "{'shape':'POINT_UNCERTAINTY_CIRCLE','point':{'lat':1,'lon':1}}]}}",
            "'MANDATORY_IE_INCORRECT'", "'/extMbsServiceArea/geographicAreaList/0'" },
    };
    ogs_pool_id_t s;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        s = allocate(cases[i].body);
        CHECK(response_of(s) && response_of(s)->status == 400);
        CHECK(has(response_of(s), "/cause", cases[i].cause));
        CHECK(has(response_of(s), "/invalidParams/0/param", cases[i].param));
    }

    s = allocate("{'afId':");
    CHECK(response_of(s) && response_of(s)->status == 400);
    CHECK(has(response_of(s), "/cause", "'INVALID_MSG_FORMAT'"));
    s = give_request("POST", ALLOCATE, "text/plain", "{}");
    CHECK(response_of(s) && response_of(s)->status == 415);
    CHECK(!next_request());

    /* what is not of the schema is let through */
    s = allocate("{'afId':'af-1','tmgiParams':{'tmgiNumber':1,'other':1},'another':{}}");
    CHECK(has(next_request(), "", "{'tmgiNumber':1}"));
}

static void test_what_the_api_has_not(void)
{
    ogs_pool_id_t s;

    s = af_sends("PUT", ALLOCATE, "{}");
    CHECK(response_of(s) && response_of(s)->status == 501);
    s = af_sends("POST", "/3gpp-mbs-tmgi/v1/other", "{}");
    CHECK(response_of(s) && response_of(s)->status == 404);
    s = af_sends("POST", "/3gpp-mbs-tmgi/v1/allocate/1", "{}");
    CHECK(response_of(s) && response_of(s)->status == 404);
    s = af_sends("POST", "/3gpp-mbs-tmgi/v2/allocate", "{}");
    CHECK(response_of(s) && response_of(s)->status == 400);
    CHECK(has(response_of(s), "/cause", "'INVALID_API'"));
    /* the server of the AFs is only for them */
    s = af_sends("POST", "/nnrf-nfm/v1/nf-status-notify", "{}");
    CHECK(response_of(s) && response_of(s)->status == 400);
    CHECK(has(response_of(s), "/cause", "'INVALID_API'"));
}

static void test_af_that_is_not_authorized(void)
{
    ogs_pool_id_t s;

    s = allocate("{'afId':'af-3','tmgiParams':{'tmgiNumber':1}}");
    CHECK(response_of(s) && response_of(s)->status == 403);
    s = allocate("{'afId':'unknown','tmgiParams':{'tmgiNumber':1}}");
    CHECK(response_of(s) && response_of(s)->status == 403);
    CHECK(!next_request());
    s = allocate("{'afId':'af-2','tmgiParams':{'tmgiNumber':1}}");
    CHECK(!response_of(s));
    answer_nothing(next_request());
}

static void test_response_that_nobody_waits_for(void)
{
    ogs_pool_id_t s = allocate("{'afId':'af-1','tmgiParams':{'tmgiNumber':1}}");

    lose_stream(s);
    answer_from(next_request(), SMF_A, 200,
            "{'tmgiList':[" TMGI("000121") "],'expirationTime':'2099-01-01T00:00:00Z'}", NULL);
    CHECK(!response_of(s));
    deallocate("000121", "af-1");
}

int main(void)
{
    fixture_setup(config);

    test_allocation();
    test_refresh_goes_to_the_mb_smf_of_each_tmgi();
    test_a_refused_refresh_allocates_nothing();
    test_tmgi_of_another_af();
    test_failures_of_the_mb_smf();
    test_mb_smf_that_covers_the_area();
    test_area_that_no_mb_smf_covers_alone();
    test_places();
    test_expiry_is_notified();
    test_expiry_with_a_clock_that_goes_back();
    test_expiry_of_two_uris_and_a_refresh();
    test_test_notification();
    test_notifications_to_many_afs();
    test_requests_with_errors();
    test_what_the_api_has_not();
    test_af_that_is_not_authorized();
    test_response_that_nobody_waits_for();
    CHECK(num_of_unseen() == 0);

    fixture_teardown();

    printf("nef-mbs-tmgi: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
