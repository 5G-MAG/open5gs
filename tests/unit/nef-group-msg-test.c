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

/* Nnef_MBSGroupMsgDelivery: the message as a file for a fake MBSF, and its status (TS 29.522 clause 5.29) */

#include "nef-fixture.h"
#include "resource.h"

#define DELIVERIES "/3gpp-mbs-group-msg/v1/deliveries"
#define NORTHBOUND "http://127.0.0.122:7777"
#define FILES NORTHBOUND "/nef-mbs-object/v1/objects/"

#define MBSF "http://127.0.0.40:7777"
#define MBSF_ID "7a1f0c4e-0001-41f0-8000-00000000000f"
#define MBSF_SERVICE MBSF "/nmbsf-mbs-us/v1/mbs-user-services/us-7"
#define MBSF_SESSION MBSF "/nmbsf-mbs-ud-ingest/v1/sessions/in-7"
#define MBSF_SUBSCRIPTION MBSF "/nmbsf-mbs-ud-ingest/v1/status-subscriptions/su-7"
#define AF_URI "http://127.0.0.30:8080/message"

#define PLMN "{'mcc':'999','mnc':'70'}"
#define TAI(tac) "{'plmnId':" PLMN ",'tac':'" tac "'}"
#define STREET(name) "{'civicAddressList':[{'country':'ES','A3':'Valencia','A6':'" name "'}]}"
#define START_TIME "2099-01-01T00:00:00Z"
#define END_TIME "2099-01-01T01:00:00Z"
#define GROUP "extgroupid-meters@example.org"
#define AREA STREET("Colon")
/* "message one", "message two" */
#define ONE "bWVzc2FnZSBvbmU="
#define TWO "bWVzc2FnZSB0d28="
#define DELIVERY(payload, area, start, end) "'extGroupId':'" GROUP "','payload':'" payload "','mbsServArea':" area "," \
    "'startTime':'" start "','endTime':'" end "','notifUri':'" AF_URI "'"
#define USUAL DELIVERY(ONE, AREA, START_TIME, END_TIME)

static const char config[] =
    "  group_message:\n"
    "    max_bit_rate: 300 Kbps\n"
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

static ogs_pool_id_t create(const char *delivery)
{
    return af_sends("POST", DELIVERIES, fmt("{'afId':'af-1',%s}", delivery));
}

/* A delivery that is accepted; uri: of the notifications of the MBSF */
static char *have_delivery(const char *delivery, char **uri)
{
    ogs_pool_id_t s = create(delivery);
    sent_t *r;

    answer_from(next_request(), MBSF_ID, 201, "{}", MBSF_SERVICE);
    answer(next_request(), 201, "{}", MBSF_SESSION);
    r = next_request();
    *uri = strdup(string_at(r, "/notifUri"));
    answer(r, 201, "{}", MBSF_SUBSCRIPTION);
    answer(next_request(), 204, NULL, NULL);
    CHECK(status_of(s) == 201 && response_of(s)->location);
    return strdup(response_of(s)->location + strlen(NORTHBOUND));
}

static void expect_deletion(const char *uri)
{
    sent_t *r = next_request();

    CHECK(r && !strcmp(r->method, "DELETE") && !strcmp(r->uri, uri));
    answer(r, 204, NULL, NULL);
}

static void delete(char *path)
{
    ogs_pool_id_t s = af_sends("DELETE", path, NULL);

    expect_deletion(MBSF_SESSION);
    CHECK(status_of(s) == 204);
    expect_deletion(MBSF_SUBSCRIPTION);
    expect_deletion(MBSF_SERVICE);
    free(path);
}

static int notify(const char *uri, const char *event)
{
    return status_of(give_request("POST", uri, "application/json", fmt("{'mbsIngSessionId':'in-7','eventNotifs':["
                    "{'statusEvent':'%s','timeStamp':'2026-01-01T00:00:00Z'}]}", event)));
}

/* What the MBSTF pulls */
static bool file_is(const char *path, const char *content)
{
    ogs_pool_id_t s = af_sends("GET", path + strlen(NORTHBOUND), NULL);
    sent_t *r = response_of(s);

    return r && r->status == 200 && !strcmp(r->content_type, "application/octet-stream") &&
        r->content_length == strlen(content) && !memcmp(r->content, content, strlen(content));
}

static void test_creation(void)
{
    ogs_pool_id_t s = create(USUAL ",'nrRedCapUeInfo':'NR_REDCAP_UE_ONLY','delStatus':true");
    sent_t *r;
    char *file, *path;

    r = next_request();
    CHECK(r && !strcmp(r->method, "POST") && !strcmp(r->uri, "nmbsf-mbs-us/v1/mbs-user-services"));
    CHECK(has(r, "", "{'extServiceIds':['acct:" GROUP "'],'servType':'BROADCAST',"
            "'servClass':'urn:oma:bcast:oma_bsc:st:1.0','servAnnModes':['PASSED_BACK'],"
            "'servNameDescs':[{'language':'en','servName':'" GROUP "'}]}"));
    answer_from(r, MBSF_ID, 201, "{}", MBSF_SERVICE);

    r = next_request();
    CHECK(r && !strcmp(r->method, "POST") && !strcmp(r->uri, "nmbsf-mbs-ud-ingest/v1/sessions"));
    CHECK(r && r->target && !strcmp(r->target, MBSF_ID));
    CHECK(!strcmp(string_at(r, "/mbsDisSessInfos/1/objDistrInfo/objIngUri"), FILES));
    file = strdup(string_at(r, "/mbsDisSessInfos/1/objDistrInfo/objAcqIds/0"));
    CHECK(has(r, "", fmt("{'mbsUserServId':'us-7','mbsDisSessInfos':{'1':{'distrMethod':'OBJECT',"
            "'maxContBitRate':'300 Kbps','objDistrInfo':{'operatingMode':'SINGLE','objAcqMethod':'PULL',"
            "'objAcqIds':['%s'],'objIngUri':'" FILES "'},'tgtServAreas':{'taiList':[" TAI("000002") "]},"
            "'nrRedCapUeInfo':'NR_REDCAP_UE_ONLY'}},'actPeriods':[{'startTime':'" START_TIME "','stopTime':'" END_TIME "'}],"
            "'suppFeat':'5'}", file)));
    /* the file can be read already now */
    CHECK(file_is(fmt(FILES "%s", file), "message one"));
    CHECK(!response_of(s));
    answer(r, 201, "{}", MBSF_SESSION);

    r = next_request();
    CHECK(r && !strcmp(r->uri, "nmbsf-mbs-ud-ingest/v1/status-subscriptions"));
    CHECK(has(r, "/mbsIngSessionId", "'in-7'"));
    CHECK(has(r, "/eventSubscs/0", "{'statusEvent':'USER_DATA_ING_SESS_TERMINATED'}"));
    answer(r, 201, "{}", MBSF_SUBSCRIPTION);

    /* the announcement for the AF comes in the answer to an update */
    r = next_request();
    CHECK(r && !strcmp(r->method, "PATCH") && !strcmp(r->uri, MBSF_SESSION));
    CHECK(has(r, "", "{'actPeriods':[{'startTime':'" START_TIME "','stopTime':'" END_TIME "'}]}"));
    answer(r, 200, "{'mbsUserServiceAnmt':{'class':'x'}}", NULL);

    CHECK(status_of(s) == 201);
    CHECK(has(response_of(s), "", "{" USUAL ",'nrRedCapUeInfo':'NR_REDCAP_UE_ONLY','mbsUserServAnmt':{'class':'x'}}"));
    CHECK(!strncmp(response_of(s)->location, NORTHBOUND DELIVERIES "/", strlen(NORTHBOUND DELIVERIES "/")));
    path = strdup(response_of(s)->location + strlen(NORTHBOUND));

    s = af_sends("GET", path, NULL);
    CHECK(status_of(s) == 200 && has(response_of(s), "", "{" USUAL ",'nrRedCapUeInfo':'NR_REDCAP_UE_ONLY'}"));
    s = af_sends("GET", DELIVERIES, NULL);
    CHECK(status_of(s) == 200 && has(response_of(s), "/0/extGroupId", "'" GROUP "'"));

    delete(path);
    s = af_sends("GET", fmt("/nef-mbs-object/v1/objects/%s", file), NULL);
    CHECK(status_of(s) == 404);
    s = af_sends("GET", DELIVERIES, NULL);
    CHECK(has(response_of(s), "", "[]"));
    free(file);
}

/* What was created before the step that fails is deleted. */
static void test_a_creation_that_fails_is_undone(void)
{
    static const char *const created[] = { MBSF_SERVICE, MBSF_SESSION, MBSF_SUBSCRIPTION };
    ogs_pool_id_t s;
    int step, i;

    for (step = 0; step < 3; step++) {
        s = create(USUAL);
        for (i = 0; i < step; i++)
            answer(next_request(), 201, "{}", created[i]);
        answer(next_request(), 403, step == 1 ? "{'causes':{'1':{'cause':'MBS_SERVICE_AREA_NOT_SUPPORTED'}}}" : NULL,
                NULL);
        CHECK(status_of(s) == 403);
        CHECK(has(response_of(s), "/cause", step == 1 ? "'MBS_SERVICE_AREA_NOT_SUPPORTED'" : NULL));
        for (i = step - 1; i >= 0; i--)
            expect_deletion(created[i]);
        CHECK(!next_request());
    }

    s = create(USUAL);
    lose_stream(s);
    for (i = 0; i < 3; i++)
        answer(next_request(), 201, "{}", created[i]);
    answer(next_request(), 500, NULL, NULL);
    for (i = 2; i >= 0; i--)
        expect_deletion(created[i]);
    s = af_sends("GET", DELIVERIES, NULL);
    CHECK(has(response_of(s), "", "[]"));
}

static void test_update(void)
{
    char *uri, *path = have_delivery(USUAL, &uri), *file;
    ogs_pool_id_t s;
    sent_t *r;

    /* the same file with another message: the MBSF is told that it changes */
    s = af_sends("PATCH", path, "{'payload':'" TWO "','extGroupId':'extgroupid-other@example.org'}");
    r = next_request();
    CHECK(r && !strcmp(r->method, "PATCH") && !strcmp(r->uri, MBSF_SESSION));
    CHECK(has(r, "/actPeriods", NULL) && has(r, "/mbsDisSessInfos/1/tgtServAreas", NULL));
    CHECK(has(r, "/mbsDisSessInfos/1/maxContBitRate", "'300 Kbps'"));
    file = strdup(fmt(FILES "%s", string_at(r, "/mbsDisSessInfos/1/objDistrInfo/objAcqIds/0")));
    CHECK(file_is(file, "message two"));
    answer(r, 403, NULL, NULL);
    CHECK(status_of(s) == 403);
    CHECK(file_is(file, "message one"));

    s = af_sends("PATCH", path, "{'payload':'" TWO "'}");
    answer(next_request(), 204, NULL, NULL);
    CHECK(status_of(s) == 200 && has(response_of(s), "", "{" DELIVERY(TWO, AREA, START_TIME, END_TIME) "}"));
    CHECK(file_is(file, "message two"));

    /* another area, in tracking areas, and another end */
    s = af_sends("PATCH", path, "{'mbsServArea':{'taiList':[" TAI("000009") "]},'endTime':'2099-01-01T02:00:00Z'}");
    r = next_request();
    CHECK(has(r, "", "{'actPeriods':[{'startTime':'" START_TIME "','stopTime':'2099-01-01T02:00:00Z'}],"
            "'mbsDisSessInfos':{'1':{'distrMethod':'OBJECT','maxContBitRate':'300 Kbps',"
            "'tgtServAreas':{'taiList':[" TAI("000009") "]}}}}"));
    answer(r, 200, "{'mbsUserServiceAnmt':{'class':'y'}}", NULL);
    CHECK(status_of(s) == 200 && has(response_of(s), "/mbsUserServAnmt", "{'class':'y'}"));
    CHECK(has(response_of(s), "/mbsServArea", "{'taiList':[" TAI("000009") "]}"));

    /* the notifications of the NEF go to another URI, that the MBSF does not know */
    s = af_sends("PATCH", path, "{'notifUri':'http://127.0.0.31/other'}");
    CHECK(status_of(s) == 200 && !next_request());
    s = af_sends("PATCH", path, "{'endTime':'2098-01-01T02:00:00Z'}");
    CHECK(status_of(s) == 400 && has(response_of(s), "/invalidParams/0/param", "'/endTime'"));
    s = af_sends("PATCH", path, "{'mbsServArea':" STREET("Unknown") "}");
    CHECK(status_of(s) == 403 && has(response_of(s), "/cause", "'MBS_SERVICE_AREA_NOT_SUPPORTED'"));
    s = af_sends("PATCH", path, "{'payload':null}");
    CHECK(status_of(s) == 400 && has(response_of(s), "/cause", "'MANDATORY_IE_MISSING'"));
    CHECK(!next_request());

    free(file);
    free(uri);
    delete(path);
}

/*
 * servAreaWithoutMbs, in TS 29.522 V19.8.0 table 5.29.5.2.3-1: “Contains the service area without MBS capability.”
 * It is what is not in the area of TS 29.580 V19.6.0 table 6.2.6.2.2-1: “the corresponding retained (reduced) MBS Service Area”
 */
static void test_area_without_mbs(void)
{
#define RETAINED(area) "{'redMbsServAreaInfo':{'1':{'reducedMbsServArea':" area "}}}"
#define CELL(id) "{'plmnId':" PLMN ",'nrCellId':'" id "'}"
#define CELLS(tac, list) "{'tai':" TAI(tac) ",'cellList':[" list "]}"
#define ADDRESS(name) "{'country':'ES','A3':'Valencia','A6':'" name "'}"
    static const struct {
        const char *area, *answer, *without;
    } cases[] = {
        /* tracking areas and cells */
        { "{'taiList':[" TAI("00000a") "," TAI("000009") "]}", RETAINED("{'taiList':[" TAI("00000A") "]}"),
            "{'taiList':[" TAI("000009") "]}" },
        { "{'taiList':[" TAI("000001") "]}", RETAINED("{'taiList':[" TAI("000001") "]}"), NULL },
        { "{'taiList':[" TAI("000001") "]}", "{}", NULL },
        { "{'ncgiList':[" CELLS("000001", CELL("000000001") "," CELL("000000002")) ","
                CELLS("000002", CELL("000000003")) "," CELLS("000003", CELL("000000004")) "]}",
            RETAINED("{'ncgiList':[" CELLS("000001", CELL("000000001")) "],'taiList':[" TAI("000002") "]}"),
            "{'ncgiList':[" CELLS("000001", CELL("000000002")) "," CELLS("000003", CELL("000000004")) "]}" },
        /* places: what the operator does not know, and what is left out */
        { "{'civicAddressList':[" ADDRESS("Colon") "," ADDRESS("Unknown") "]}", "{}",
            "{'civicAddressList':[" ADDRESS("Unknown") "]}" },
        { "{'civicAddressList':[" ADDRESS("Colon") "," ADDRESS("Unknown") "," ADDRESS("Camino de Vera") "]}",
            RETAINED("{'taiList':[" TAI("000001") "]}"),
            "{'civicAddressList':[" ADDRESS("Unknown") "," ADDRESS("Colon") "]}" },
        { "{'civicAddressList':[" ADDRESS("Colon") "," ADDRESS("Camino de Vera") "]}",
            RETAINED("{'taiList':[" TAI("000001") "]}"), "{'civicAddressList':[" ADDRESS("Colon") "]}" },
    };
    ogs_pool_id_t s;
    char *uri, *path;
    sent_t *r;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        s = create(fmt("'extGroupId':'" GROUP "','payload':'" ONE "','mbsServArea':%s,'startTime':'" START_TIME "',"
                    "'endTime':'" END_TIME "','notifUri':'" AF_URI "'", cases[i].area));
        answer_from(next_request(), MBSF_ID, 201, "{}", MBSF_SERVICE);
        answer(next_request(), 201, "{}", MBSF_SESSION);
        answer(next_request(), 201, "{}", MBSF_SUBSCRIPTION);
        answer(next_request(), 200, cases[i].answer, NULL);
        CHECK(status_of(s) == 201 && has(response_of(s), "/servAreaWithoutMbs", cases[i].without));
        CHECK(has(response_of(s), "/mbsServArea", cases[i].area));
        path = strdup(response_of(s)->location + strlen(NORTHBOUND));

        /* only the responses of the creation and of the modification have it */
        s = af_sends("GET", path, NULL);
        CHECK(status_of(s) == 200 && has(response_of(s), "/servAreaWithoutMbs", NULL));
        delete(path);
    }

    /* over NR NTN: TS 23.247 clause 6.21 */
    s = create(DELIVERY(ONE, "{'geographicAreaList':[{'shape':'POINT','point':{'lat':39.48,'lon':-0.34}}]}",
                START_TIME, END_TIME));
    answer_from(next_request(), MBSF_ID, 201, "{}", MBSF_SERVICE);
    r = next_request();
    CHECK(has(r, "/mbsDisSessInfos/1/tgtServAreas",
            "{'taiList':[" TAI("000003") "],'intendedServAreaList':['gxwTHT/hDQAAgA==']}"));
    answer(r, 403, NULL, NULL);
    expect_deletion(MBSF_SERVICE);
    CHECK(status_of(s) == 403);

    path = have_delivery(USUAL, &uri);
    s = af_sends("PATCH", path, "{'mbsServArea':{'taiList':[" TAI("000008") "," TAI("000009") "]}}");
    answer(next_request(), 200, RETAINED("{'taiList':[" TAI("000009") "]}"), NULL);
    CHECK(status_of(s) == 200 && has(response_of(s), "/servAreaWithoutMbs", "{'taiList':[" TAI("000008") "]}"));
    free(uri);
    delete(path);
}

static void test_status(void)
{
    static const struct {
        const char *event[3];
        const char *status;
        bool is_over;
    } cases[] = {
        { { "USER_DATA_ING_SESS_TERMINATED" }, "true", true },
        { { "SESSION_TERMINATED" }, "true", true },
        { { "DATA_INGEST_FAILURE" }, "false", false },
        /* the AF is told once */
        { { "DIST_SESS_SERV_MNGT_FAILURE", "DIST_SESS_POL_CRTL_FAILURE", "USER_DATA_ING_SESS_TERMINATED" },
            "false", true },
        { { "DIST_SESS_STARTED" }, NULL, false },
    };
    char *uri, *path;
    sent_t *n;
    int i, j;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        path = have_delivery(USUAL, &uri);
        for (j = 0; j < 3 && cases[i].event[j]; j++)
            CHECK(notify(uri, cases[i].event[j]) == 204);
        n = next_notification();
        CHECK(!n == !cases[i].status);
        if (n) {
            CHECK(!strcmp(n->uri, AF_URI) && has(n, "", fmt("{'delStatus':%s}", cases[i].status)));
            af_answers(n, 204, NULL);
        }
        CHECK(!next_notification());

        if (cases[i].is_over) {
            /* nothing is left of it */
            expect_deletion(MBSF_SESSION);
            expect_deletion(MBSF_SUBSCRIPTION);
            expect_deletion(MBSF_SERVICE);
            CHECK(status_of(af_sends("GET", path, NULL)) == 404);
            CHECK(notify(uri, "DIST_SESS_STARTED") == 404);
            free(path);
        } else {
            delete(path);
        }
        free(uri);
    }
}

static void test_end_that_the_mbsf_does_not_notify(void)
{
    char *uri, *end = strdup(time_in(100));
    char *path = have_delivery(fmt("'extGroupId':'" GROUP "','payload':'" ONE "','mbsServArea':" AREA ","
                "'startTime':'2020-01-01T00:00:00Z','endTime':'%s','notifUri':'" AF_URI "'", end), &uri);
    nef_resource_t *resource = nef_resource_first(NEF_RESOURCE_GROUP_MESSAGE);
    sent_t *n;

    /* not before a minute after the end */
    run_timers(150);
    CHECK(!next_notification());
    CHECK(resource && resource->t_expiry && resource->t_expiry->running);
    nef_resource_set_expiry(resource, ogs_time_now(), resource->expired);
    run_timers(10);
    n = next_notification();
    CHECK(has(n, "", "{'delStatus':false}"));
    af_answers(n, 204, NULL);
    expect_deletion(MBSF_SESSION);
    expect_deletion(MBSF_SUBSCRIPTION);
    expect_deletion(MBSF_SERVICE);
    CHECK(status_of(af_sends("GET", path, NULL)) == 404);
    free(uri);
    free(path);
    free(end);
}

static void test_requests_with_errors(void)
{
    static const struct {
        const char *delivery, *cause, *param;
    } cases[] = {
        { "'extGroupId':'" GROUP "'", "'MANDATORY_IE_MISSING'", "'/payload'" },
        { "'extGroupId':'meters','payload':'" ONE "'", "'MANDATORY_IE_INCORRECT'", "'/extGroupId'" },
        { DELIVERY("not base64!", AREA, START_TIME, END_TIME), "'MANDATORY_IE_INCORRECT'", "'/payload'" },
        { DELIVERY(ONE, "{}", START_TIME, END_TIME), "'MANDATORY_IE_INCORRECT'", "'/mbsServArea'" },
        { DELIVERY(ONE, "{'taiList':[" TAI("000001") "],'civicAddressList':[{'country':'ES'}]}", START_TIME, END_TIME),
            "'MANDATORY_IE_INCORRECT'", "'/mbsServArea'" },
        { DELIVERY(ONE, AREA, END_TIME, START_TIME), "'MANDATORY_IE_INCORRECT'", "'/endTime'" },
        { DELIVERY(ONE, AREA, "2020-01-01T00:00:00Z", "2020-01-02T00:00:00Z"), "'MANDATORY_IE_INCORRECT'",
            "'/endTime'" },
    };
    ogs_pool_id_t s;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        s = create(cases[i].delivery);
        CHECK(status_of(s) == 400);
        CHECK(has(response_of(s), "/cause", cases[i].cause));
        CHECK(has(response_of(s), "/invalidParams/0/param", cases[i].param));
    }
    s = create(DELIVERY(ONE, STREET("Unknown"), START_TIME, END_TIME));
    CHECK(status_of(s) == 403 && has(response_of(s), "/cause", "'MBS_SERVICE_AREA_NOT_SUPPORTED'"));
    CHECK(!next_request());
}

/* === The NEF pushes the file ============================================== */

#define INGEST "http://127.0.0.41:8080/ingest/7"
#define WITH_INGEST_URI "{'mbsDisSessInfos':{'1':{'objDistrInfo':{'objIngUri':'" INGEST "'}}}," \
    "'mbsUserServiceAnmt':{'class':'x'}}"

/* A PUT of this message to the MBSTF, that answers with status, or not at all if it is 0 */
static void expect_push(const char *content, int status)
{
    nef_resource_t *resource = nef_resource_first(NEF_RESOURCE_GROUP_MESSAGE);
    sent_t *n = next_notification();

    CHECK(n && !strcmp(n->method, "PUT") && !strcmp(n->uri, fmt(INGEST "/%s", resource->ref)));
    CHECK(n && !strcmp(n->content_type, "application/octet-stream") && n->content_length == strlen(content) &&
            !memcmp(n->content, content, strlen(content)));
    af_answers(n, status, NULL);
}

static char *have_pushed_delivery(char **uri, int status)
{
    ogs_pool_id_t s = create(USUAL);
    sent_t *r;

    answer_from(next_request(), MBSF_ID, 201, "{}", MBSF_SERVICE);
    r = next_request();
    CHECK(has(r, "/mbsDisSessInfos/1/objDistrInfo", "{'operatingMode':'SINGLE','objAcqMethod':'PUSH','objAcqIds':[]}"));
    answer(r, 201, WITH_INGEST_URI, MBSF_SESSION);
    r = next_request();
    *uri = strdup(string_at(r, "/notifUri"));
    CHECK(has(r, "/eventSubscs/4", "{'statusEvent':'DIST_SESS_STARTING'}"));
    CHECK(!next_notification());
    answer(r, 201, "{}", MBSF_SUBSCRIPTION);
    CHECK(status_of(s) == 201);
    expect_push("message one", status);
    return strdup(response_of(s)->location + strlen(NORTHBOUND));
}

static void test_push_and_cancellation(void)
{
    char *uri, *path = have_pushed_delivery(&uri, 201);
    ogs_pool_id_t s;
    sent_t *n;

    /* the MBSTF has it already */
    CHECK(notify(uri, "DIST_SESS_STARTED") == 204);
    CHECK(!next_notification());

    s = af_sends("DELETE", path, NULL);
    n = next_notification();
    CHECK(n && !strcmp(n->method, "DELETE") && !strncmp(n->uri, INGEST "/", strlen(INGEST "/")) && !n->content);
    af_answers(n, 204, NULL);
    expect_deletion(MBSF_SESSION);
    CHECK(status_of(s) == 204);
    expect_deletion(MBSF_SUBSCRIPTION);
    expect_deletion(MBSF_SERVICE);
    free(uri);
    free(path);
}

static void test_push_of_another_message(void)
{
    char *uri, *path = have_pushed_delivery(&uri, 201);
    ogs_pool_id_t s = af_sends("PATCH", path, "{'payload':'" TWO "'}");
    nef_resource_t *resource = nef_resource_first(NEF_RESOURCE_GROUP_MESSAGE);
    sent_t *first, *r;

    /* the MBSF does not need to know it */
    CHECK(status_of(s) == 200 && !next_request());

    /* the messages that come while the MBSTF does not answer: only the last one is pushed */
    first = next_notification();
    CHECK(first && !strcmp(first->content, "message two"));
    CHECK(status_of(af_sends("PATCH", path, "{'payload':'" ONE "'}")) == 200);
    CHECK(!next_notification());
    af_answers(first, 204, NULL);
    CHECK(!nef_json_is_true(resource->upstream, "isPushed"));
    expect_push("message one", 204);
    CHECK(nef_json_is_true(resource->upstream, "isPushed"));

    /* a change that the MBSF refuses */
    s = af_sends("PATCH", path, "{'payload':'" TWO "','endTime':'2099-01-01T02:00:00Z'}");
    r = next_request();
    CHECK(has(r, "/mbsDisSessInfos", NULL));
    answer(r, 403, NULL, NULL);
    CHECK(status_of(s) == 403 && !next_notification());

    s = af_sends("DELETE", path, NULL);
    CHECK((r = next_notification()) && !strcmp(r->method, "DELETE"));
    af_answers(r, 204, NULL);
    expect_deletion(MBSF_SESSION);
    CHECK(status_of(s) == 204);
    expect_deletion(MBSF_SUBSCRIPTION);
    expect_deletion(MBSF_SERVICE);
    free(uri);
    free(path);
}

/* It is pushed again at the start; without it in the MBSTF the delivery is not successful. */
static void test_push_that_the_mbstf_does_not_take(void)
{
    static const int second[] = { 201, 503 };
    char *uri, *path;
    sent_t *n;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(second); i++) {
        path = have_pushed_delivery(&uri, i ? 0 : 404);
        CHECK(notify(uri, "DIST_SESS_STARTING") == 204);
        expect_push("message one", second[i]);
        CHECK(notify(uri, "USER_DATA_ING_SESS_TERMINATED") == 204);
        n = next_notification();
        CHECK(has(n, "", i ? "{'delStatus':false}" : "{'delStatus':true}"));
        af_answers(n, 204, NULL);
        /* it is over, there is nothing to cancel */
        CHECK(!next_notification());
        expect_deletion(MBSF_SESSION);
        expect_deletion(MBSF_SUBSCRIPTION);
        expect_deletion(MBSF_SERVICE);
        free(uri);
        free(path);
    }
}

/* The MBSF may give the ingest URI only in the answer to the update; without it nothing can be pushed. */
static void test_ingest_uri_that_comes_later(void)
{
    static const struct {
        const char *answer;
        int status;
    } cases[] = {
        { WITH_INGEST_URI, 201 },
        { "{'mbsUserServiceAnmt':{'class':'x'}}", 500 },
    };
    ogs_pool_id_t s;
    sent_t *n;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        s = create(USUAL);
        answer_from(next_request(), MBSF_ID, 201, "{}", MBSF_SERVICE);
        answer(next_request(), 201, "{'mbsUserServiceAnmt':{'class':'x'}}", MBSF_SESSION);
        answer(next_request(), 201, "{}", MBSF_SUBSCRIPTION);
        answer(next_request_to(MBSF_SESSION), 200, cases[i].answer, NULL);
        CHECK(status_of(s) == cases[i].status);
        if (cases[i].status == 201) {
            expect_push("message one", 201);
            af_sends("DELETE", response_of(s)->location + strlen(NORTHBOUND), NULL);
            CHECK((n = next_notification()) && !strcmp(n->method, "DELETE"));
            af_answers(n, 0, NULL);
            expect_deletion(MBSF_SESSION);
            expect_deletion(MBSF_SUBSCRIPTION);
        } else {
            CHECK(!next_notification());
            expect_deletion(MBSF_SUBSCRIPTION);
            expect_deletion(MBSF_SESSION);
        }
        expect_deletion(MBSF_SERVICE);
    }
}

int main(void)
{
    fixture_setup(config);

    test_creation();
    test_a_creation_that_fails_is_undone();
    test_update();
    test_area_without_mbs();
    test_status();
    test_end_that_the_mbsf_does_not_notify();
    test_requests_with_errors();

    nef_self()->group_message.is_push = true;
    test_push_and_cancellation();
    test_push_of_another_message();
    test_push_that_the_mbstf_does_not_take();
    test_ingest_uri_that_comes_later();
    CHECK(num_of_unseen() == 0);

    fixture_teardown();

    printf("nef-group-msg: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
