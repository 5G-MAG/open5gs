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

/* The MBS parameters of Nnef_MBSSession, with a fake UDM (TS 29.522 clause 4.4.29.4) */

#include "nef-fixture.h"

#define PROVISIONINGS "/3gpp-mbs-session/v1/mbs-pp"
#define NORTHBOUND "http://127.0.0.122:7777"

#define PLMN "{'mcc':'999','mnc':'70'}"
#define ID(id) "{'tmgi':{'mbsServiceId':'" id "','plmnId':" PLMN "}}"
#define GROUP "extgroupid-band@example.org"
#define OTHER "extgroupid-choir@example.org"
#define AUTH(group, members, sessions) "'mbsSessAuthData':{'extGroupId':'" group "'" members "," \
    "'mbsSessionIdList':{'5mbsSessionIds':[" sessions "]}}"
#define MEMBERS(list) ",'gpsisList':{" list "}"
#define ASSIST(list) "'mbsSessAssistInfo':{'mbsSessAssistData':[" list "]}"
#define KEPT(id, ues) "{'mbsSessionId':" ID(id) ",'assistanceInfo':[" ues "]}"
#define UE1 "msisdn-34600000001"
#define UE2 "msisdn-34600000002"

static int status_of(ogs_pool_id_t s)
{
    return response_of(s) ? response_of(s)->status : 0;
}

static ogs_pool_id_t create(const char *data)
{
    return af_sends("POST", PROVISIONINGS, fmt("{'afId':'af-1',%s}", data));
}

static char *path_of(ogs_pool_id_t s)
{
    sent_t *r = response_of(s);

    CHECK(r && r->status == 201 && r->location && !strncmp(r->location, NORTHBOUND, strlen(NORTHBOUND)));
    return strdup(r && r->location ? r->location + strlen(NORTHBOUND) : "/");
}

/* The next request to the UDM is this one; it answers with the status. */
static void expect_with(const char *method, const char *path, const char *json, int status, const char *body)
{
    sent_t *r = next_request();

    CHECK(r && !strcmp(r->method, method));
    CHECK(r && !strcmp(r->uri, fmt("nudm-pp/v1/%s", path)));
    if (json) {
        CHECK(has(r, "", json));
        CHECK(r && !strcmp(r->content_type,
                    strcmp(method, "PUT") ? "application/merge-patch+json" : "application/json"));
    }
    if (r) answer(r, status, body, NULL);
}

static void expect(const char *method, const char *path, const char *json, int status)
{
    expect_with(method, path, json, status, NULL);
}

#define PP_DATA(ue) ue "/pp-data?af-instance-id=af-1"
#define MEMBERSHIP(group) "mbs-group-membership/" group
#define AUTHORIZED(sessions) "{'5mbsAuthorizationInfo':{'5mbsSessionIds':[" sessions "]}}"
#define NOT_AUTHORIZED "{'5mbsAuthorizationInfo':null}"
#define IS_KEPT(id, ue) "{'mbsAssistanceInfo':{'mbsSessionId':" ID(id) ",'assistanceInfo':['" ue "']}}"
#define NOT_KEPT "{'mbsAssistanceInfo':null}"

static void test_authorization_of_a_new_group(void)
{
    ogs_pool_id_t s = create(AUTH(GROUP, MEMBERS("'a':'" UE1 "','b':'" UE2 "'"), ID("0000a1")));
    char *path;

    expect("PATCH", MEMBERSHIP(GROUP), "{'multicastGroupMemb':['" UE1 "','" UE2 "'],'afInstanceId':'af-1'}", 404);
    expect("PUT", MEMBERSHIP(GROUP), "{'multicastGroupMemb':['" UE1 "','" UE2 "'],'afInstanceId':'af-1'}", 201);
    CHECK(!response_of(s));
    expect("PATCH", PP_DATA(GROUP), AUTHORIZED(ID("0000a1")), 204);
    path = path_of(s);
    CHECK(!strncmp(path, PROVISIONINGS "/", strlen(PROVISIONINGS "/")));
    CHECK(has(response_of(s), "", "{'afId':'af-1'," AUTH(GROUP, MEMBERS("'a':'" UE1 "','b':'" UE2 "'"), ID("0000a1"))
                "}"));

    s = af_sends("GET", path, NULL);
    CHECK(status_of(s) == 200 && has(response_of(s), "/mbsSessAuthData/extGroupId", "'" GROUP "'"));
    s = af_sends("GET", PROVISIONINGS, NULL);
    CHECK(status_of(s) == 200 && has(response_of(s), "/0/afId", "'af-1'") && has(response_of(s), "/1", NULL));

    /* a member less, and a session more */
    s = af_sends("PATCH", path, "{'mbsSessAuthData':{'gpsisList':{'b':null},'mbsSessionIdList':"
            "{'5mbsSessionIds':[" ID("0000a1") "," ID("0000a2") "]}}}");
    expect("PATCH", MEMBERSHIP(GROUP), "{'multicastGroupMemb':['" UE1 "'],'afInstanceId':'af-1'}", 204);
    expect("PATCH", PP_DATA(GROUP), AUTHORIZED(ID("0000a1") "," ID("0000a2")), 204);
    CHECK(status_of(s) == 200 && has(response_of(s), "/mbsSessAuthData/gpsisList", "{'a':'" UE1 "'}"));

    /* the group was not there before, so it goes too */
    s = af_sends("DELETE", path, NULL);
    expect("PATCH", PP_DATA(GROUP), NOT_AUTHORIZED, 204);
    expect("DELETE", MEMBERSHIP(GROUP) "?af-id=af-1", NULL, 204);
    CHECK(status_of(s) == 204);
    CHECK(status_of(af_sends("GET", path, NULL)) == 404);
    free(path);
}

static void test_two_provisionings_of_a_group(void)
{
    ogs_pool_id_t s = create(AUTH(GROUP, MEMBERS("'a':'" UE1 "'"), ID("0000b1"))), t;
    char *first, *second;

    expect("PATCH", MEMBERSHIP(GROUP), NULL, 404);
    expect("PUT", MEMBERSHIP(GROUP), NULL, 201);
    /* the second one starts before the first one ends, and does not say the members */
    t = create(AUTH(GROUP, "", ID("0000b2") "," ID("0000b1")));
    expect("PATCH", PP_DATA(GROUP), AUTHORIZED(ID("0000b1")), 204);
    expect("PATCH", PP_DATA(GROUP), AUTHORIZED(ID("0000b1") "," ID("0000b2")), 204);
    first = path_of(s);
    second = path_of(t);

    /* the group stays for the other one */
    s = af_sends("DELETE", first, NULL);
    expect("PATCH", PP_DATA(GROUP), AUTHORIZED(ID("0000b2") "," ID("0000b1")), 204);
    CHECK(status_of(s) == 204 && !next_request());
    s = af_sends("DELETE", second, NULL);
    expect("PATCH", PP_DATA(GROUP), NOT_AUTHORIZED, 404);
    expect("DELETE", MEMBERSHIP(GROUP) "?af-id=af-1", NULL, 404);
    CHECK(status_of(s) == 204);
    free(first);
    free(second);
}

static void test_change_of_group(void)
{
    ogs_pool_id_t s = create(AUTH(GROUP, "", ID("0000c1")));
    char *path;

    expect("PATCH", PP_DATA(GROUP), AUTHORIZED(ID("0000c1")), 204);
    path = path_of(s);
    s = af_sends("PUT", path, "{'afId':'af-1'," AUTH(OTHER, "", ID("0000c1")) "}");
    expect("PATCH", PP_DATA(OTHER), AUTHORIZED(ID("0000c1")), 204);
    expect("PATCH", PP_DATA(GROUP), NOT_AUTHORIZED, 204);
    CHECK(status_of(s) == 200 && !next_request());

    s = af_sends("PUT", path, "{'afId':'af-2'," AUTH(GROUP, "", ID("0000c1")) "}");
    CHECK(status_of(s) == 403);
    s = af_sends("PUT", path, "{'afId':'af-1'}");
    CHECK(status_of(s) == 400);

    /* a deletion that fails: the UDM still has it, and so does the NEF */
    s = af_sends("DELETE", path, NULL);
    expect("PATCH", PP_DATA(OTHER), NOT_AUTHORIZED, 503);
    CHECK(status_of(s) == 503);
    CHECK(status_of(af_sends("GET", path, NULL)) == 200);
    s = af_sends("DELETE", path, NULL);
    expect("PATCH", PP_DATA(OTHER), NOT_AUTHORIZED, 204);
    CHECK(status_of(s) == 204);
    free(path);
}

static void test_assistance(void)
{
    ogs_pool_id_t s = create(ASSIST(KEPT("0000d1", "'" UE1 "','" UE2 "'")) ",'suppFeat':'5','mtcProviderId':'mtc'");
    char *path;

    expect("PATCH", PP_DATA(UE1) "&mtc-provider-information=mtc", IS_KEPT("0000d1", UE1), 204);
    expect("PATCH", PP_DATA(UE2) "&mtc-provider-information=mtc", IS_KEPT("0000d1", UE2), 204);
    path = path_of(s);
    CHECK(has(response_of(s), "/suppFeat", "'5'"));

    s = af_sends("PATCH", path, "{'mbsSessAssistInfo':{'mbsSessAssistData':[" KEPT("0000d1", "'" UE2 "'") ","
            KEPT("0000d2", "'" UE2 "'") "]}}");
    expect("PATCH", PP_DATA(UE1) "&mtc-provider-information=mtc", NOT_KEPT, 204);
    expect("PATCH", PP_DATA(UE2) "&mtc-provider-information=mtc", IS_KEPT("0000d2", UE2), 204);
    CHECK(status_of(s) == 200);

    /* one session is taken out and another one put in: the UE has again the one that it keeps */
    s = af_sends("PATCH", path, "{'mbsSessAssistInfo':{'mbsSessAssistData':[" KEPT("0000d2", "'" UE2 "'") ","
            KEPT("0000d3", "'" UE2 "'") "]}}");
    expect("PATCH", PP_DATA(UE2) "&mtc-provider-information=mtc", NOT_KEPT, 204);
    expect("PATCH", PP_DATA(UE2) "&mtc-provider-information=mtc", IS_KEPT("0000d2", UE2), 204);
    expect("PATCH", PP_DATA(UE2) "&mtc-provider-information=mtc", IS_KEPT("0000d3", UE2), 204);
    CHECK(status_of(s) == 200);

    s = af_sends("DELETE", path, NULL);
    /* the UE has no subscription any more */
    expect("PATCH", PP_DATA(UE2) "&mtc-provider-information=mtc", NOT_KEPT, 404);
    CHECK(status_of(s) == 204);
    free(path);

    /* without the feature 5MBS2 it does not exist */
    s = create(ASSIST(KEPT("0000d1", "'" UE1 "'")));
    CHECK(status_of(s) == 400);
    CHECK(has(response_of(s), "/invalidParams/0/param", "'/mbsSessAuthData'"));
    CHECK(!next_request());
}

static void test_assistance_of_several_provisionings(void)
{
    ogs_pool_id_t s = create(ASSIST(KEPT("0000d1", "'" UE1 "'")) ",'suppFeat':'1'"), t;
    char *first, *second, *third;
    sent_t *r;

    expect("PATCH", PP_DATA(UE1), IS_KEPT("0000d1", UE1), 204);
    first = path_of(s);
    s = create(ASSIST(KEPT("0000d1", "'" UE1 "'") "," KEPT("0000d2", "'" UE1 "'")) ",'suppFeat':'1'");
    expect("PATCH", PP_DATA(UE1), IS_KEPT("0000d1", UE1), 204);
    expect("PATCH", PP_DATA(UE1), IS_KEPT("0000d2", UE1), 204);
    second = path_of(s);
    s = create(ASSIST(KEPT("0000d2", "'" UE1 "'")) ",'suppFeat':'1'");
    expect("PATCH", PP_DATA(UE1), IS_KEPT("0000d2", UE1), 204);
    third = path_of(s);

    /* the UE keeps what the others want, each session once */
    s = af_sends("DELETE", first, NULL);
    expect("PATCH", PP_DATA(UE1), NOT_KEPT, 204);
    expect("PATCH", PP_DATA(UE1), IS_KEPT("0000d1", UE1), 204);
    CHECK(!response_of(s));
    expect("PATCH", PP_DATA(UE1), IS_KEPT("0000d2", UE1), 204);
    CHECK(status_of(s) == 204 && !next_request());

    /* the last one that wants them is deleted before the UE has all of them again */
    s = af_sends("DELETE", third, NULL);
    expect("PATCH", PP_DATA(UE1), NOT_KEPT, 204);
    r = next_request();
    CHECK(has(r, "", IS_KEPT("0000d1", UE1)));
    t = af_sends("DELETE", second, NULL);
    if (r) answer(r, 204, NULL, NULL);
    CHECK(status_of(s) == 204);
    expect("PATCH", PP_DATA(UE1), NOT_KEPT, 204);
    CHECK(status_of(t) == 204 && !next_request());
    free(first);
    free(second);
    free(third);
}

static void test_a_provisioning_that_fails_is_undone(void)
{
    ogs_pool_id_t s = create(AUTH(GROUP, MEMBERS("'a':'" UE1 "'"), ID("0000e1")) ","
            ASSIST(KEPT("0000e1", "'" UE1 "','" UE2 "'")) ",'suppFeat':'1'"), t;
    char *path;

    expect("PATCH", MEMBERSHIP(GROUP), NULL, 404);
    expect("PUT", MEMBERSHIP(GROUP), NULL, 201);
    expect("PATCH", PP_DATA(GROUP), AUTHORIZED(ID("0000e1")), 204);
    expect("PATCH", PP_DATA(UE1), IS_KEPT("0000e1", UE1), 204);
    expect_with("PATCH", PP_DATA(UE2), IS_KEPT("0000e1", UE2), 404, "{'cause':'USER_NOT_FOUND'}");
    CHECK(status_of(s) == 404);
    /* one after the other, also if the UDM refuses one */
    expect("PATCH", PP_DATA(UE1), NOT_KEPT, 403);
    expect("PATCH", PP_DATA(GROUP), NOT_AUTHORIZED, 204);
    expect("DELETE", MEMBERSHIP(GROUP) "?af-id=af-1", NULL, 204);
    s = af_sends("GET", PROVISIONINGS, NULL);
    CHECK(has(response_of(s), "", "[]"));

    /* in an update, what there was before it */
    s = create(AUTH(GROUP, MEMBERS("'a':'" UE1 "'"), ID("0000e1")));
    expect("PATCH", MEMBERSHIP(GROUP), NULL, 204);
    expect("PATCH", PP_DATA(GROUP), NULL, 204);
    path = path_of(s);
    s = af_sends("PUT", path,
            "{'afId':'af-1'," AUTH(GROUP, MEMBERS("'a':'" UE2 "'"), ID("0000e2")) "}");
    expect("PATCH", MEMBERSHIP(GROUP), "{'multicastGroupMemb':['" UE2 "'],'afInstanceId':'af-1'}", 204);
    /* the UDM says that it did not modify it */
    expect_with("PATCH", PP_DATA(GROUP), AUTHORIZED(ID("0000e2")), 200,
            "{'report':[{'path':'/5mbsAuthorizationInfo'}]}");
    CHECK(status_of(s) == 403);
    expect("PATCH", MEMBERSHIP(GROUP), "{'multicastGroupMemb':['" UE1 "'],'afInstanceId':'af-1'}", 204);
    s = af_sends("GET", path, NULL);
    CHECK(has(response_of(s), "/mbsSessAuthData/gpsisList/a", "'" UE1 "'"));

    /* the group existed before */
    s = af_sends("DELETE", path, NULL);
    expect("PATCH", PP_DATA(GROUP), NOT_AUTHORIZED, 204);
    CHECK(status_of(s) == 204 && !next_request());
    free(path);

    /* a UE that lost a session has it again */
    s = create(ASSIST(KEPT("0000e1", "'" UE1 "'")) ",'suppFeat':'1'");
    expect("PATCH", PP_DATA(UE1), NULL, 204);
    path = path_of(s);
    s = af_sends("PUT", path, "{'afId':'af-1'," ASSIST(KEPT("0000e2", "'" UE1 "'")) ",'suppFeat':'1'}");
    expect("PATCH", PP_DATA(UE1), NOT_KEPT, 204);
    expect("PATCH", PP_DATA(UE1), IS_KEPT("0000e2", UE1), 403);
    CHECK(status_of(s) == 403);
    s = af_sends("DELETE", path, NULL);
    expect("PATCH", PP_DATA(UE1), NOT_KEPT, 204);
    expect("PATCH", PP_DATA(UE1), IS_KEPT("0000e1", UE1), 204);
    /* the deletion waited for it */
    CHECK(!response_of(s));
    expect("PATCH", PP_DATA(UE1), NOT_KEPT, 204);
    CHECK(status_of(s) == 204);
    free(path);

    /* a UDM out of reach is not asked for the rest */
    s = create(AUTH(GROUP, MEMBERS("'a':'" UE1 "'"), ID("0000e1")) ","
            ASSIST(KEPT("0000e1", "'" UE1 "','" UE2 "'")) ",'suppFeat':'1'");
    expect("PATCH", MEMBERSHIP(GROUP), NULL, 204);
    expect("PATCH", PP_DATA(GROUP), NULL, 204);
    expect("PATCH", PP_DATA(UE1), NULL, 204);
    answer_nothing(next_request());
    CHECK(status_of(s) == 504);
    answer_nothing(next_request());
    CHECK(!next_request());

    /* the group that it created stays for another provisioning */
    s = create(AUTH(GROUP, MEMBERS("'a':'" UE1 "'"), ID("0000e1")));
    expect("PATCH", MEMBERSHIP(GROUP), NULL, 404);
    expect("PUT", MEMBERSHIP(GROUP), NULL, 201);
    t = create(AUTH(GROUP, "", ID("0000e2")));
    expect("PATCH", PP_DATA(GROUP), NULL, 503);
    CHECK(status_of(s) == 503);
    expect("PATCH", PP_DATA(GROUP), NULL, 204);
    path = path_of(t);
    CHECK(!next_request());
    s = af_sends("DELETE", path, NULL);
    expect("PATCH", PP_DATA(GROUP), NOT_AUTHORIZED, 204);
    expect("DELETE", MEMBERSHIP(GROUP) "?af-id=af-1", NULL, 204);
    CHECK(status_of(s) == 204);
    free(path);

    s = create(AUTH(GROUP, "", ID("0000e1")));
    lose_stream(s);
    expect("PATCH", PP_DATA(GROUP), AUTHORIZED(ID("0000e1")), 204);
    expect("PATCH", PP_DATA(GROUP), NOT_AUTHORIZED, 204);
}

static void test_requests_with_errors(void)
{
    static const struct {
        const char *data, *cause, *param;
    } cases[] = {
        { "'suppFeat':'0'", "'MANDATORY_IE_MISSING'", "'/mbsSessAuthData'" },
        { AUTH("band", "", ID("0000f1")), "'MANDATORY_IE_INCORRECT'", "'/mbsSessAuthData/extGroupId'" },
        /* it would be another resource of the UDM */
        { AUTH("extgroupid-x/pp-data?y@example.org", "", ID("0000f1")),
            "'MANDATORY_IE_INCORRECT'", "'/mbsSessAuthData/extGroupId'" },
        { AUTH(GROUP, MEMBERS("'a':'msisdn-1/../x'"), ID("0000f1")),
            "'MANDATORY_IE_INCORRECT'", "'/mbsSessAuthData/gpsisList/a'" },
        { AUTH(GROUP, "", ""), "'MANDATORY_IE_INCORRECT'", "'/mbsSessAuthData/mbsSessionIdList/5mbsSessionIds'" },
        { ASSIST("") ",'suppFeat':'1'", "'MANDATORY_IE_INCORRECT'", "'/mbsSessAssistInfo/mbsSessAssistData'" },
    };
    ogs_pool_id_t s;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        s = create(cases[i].data);
        CHECK(status_of(s) == 400);
        CHECK(has(response_of(s), "/cause", cases[i].cause));
        CHECK(has(response_of(s), "/invalidParams/0/param", cases[i].param));
    }
    CHECK(!next_request());
}

int main(void)
{
    fixture_setup(NULL);

    test_authorization_of_a_new_group();
    test_two_provisionings_of_a_group();
    test_change_of_group();
    test_assistance();
    test_assistance_of_several_provisionings();
    test_a_provisioning_that_fails_is_undone();
    test_requests_with_errors();
    CHECK(num_of_unseen() == 0);

    fixture_teardown();

    printf("nef-mbs-pp: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
