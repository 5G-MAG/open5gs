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

/* The IPTV configurations of the AFs, with a fake UDM and a fake UDR (TS 29.522 V19.8.0 clauses 4.4.18 and 5.9) */

#include "nef-fixture.h"

#define NORTHBOUND "http://127.0.0.122:7777"
#define CONFIGURATIONS "/3gpp-iptvconfiguration/v1/af-1/configurations"
#define UDR "nudr-dr/v1/application-data/iptvConfigData/"
#define CONTROLS "'multiAccCtrls':{'a':{'multicastV4Addr':'239.1.1.1','accStatus':'FULLY_ALLOWED'}}"
#define UE "'gpsi':'msisdn-34600000001'"
#define GROUP "'exterGroupId':'band@example.org'"
#define BODY(who, more) "{" who ",'afAppId':'tv'," CONTROLS ",'suppFeat':'3'" more "}"

static int status_of(ogs_pool_id_t s)
{
    return response_of(s) ? response_of(s)->status : 0;
}

/* The next request to another NF is this one; it answers */
static void expect(const char *method, const char *uri, const char *json, int status, const char *body)
{
    sent_t *r = next_request();

    CHECK(r && !strcmp(r->method, method) && !strncmp(r->uri, uri, strlen(uri)));
    if (r && strncmp(r->uri, uri, strlen(uri)))
        fprintf(stderr, "    %s\n", r->uri);
    if (json)
        CHECK(has(r, "", json));
    if (r)
        answer(r, status, body, NULL);
}

/* The UDR does not have it: it is asked for what the NEF does not have */
static void expect_unknown(const char *method, const char *path)
{
    ogs_pool_id_t s = af_sends(method, path, NULL);

    expect("GET", fmt("nudr-dr/v1/application-data/iptvConfigData?config-ids=%s", strrchr(path, '/') + 1), NULL, 200, "[]");
    CHECK(status_of(s) == 404);
}

/* The path of a new configuration of a UE */
static char *created(const char *body)
{
    ogs_pool_id_t s = af_sends("POST", CONFIGURATIONS, body);
    sent_t *r;

    expect("GET", "nudm-sdm/v2/msisdn-34600000001/id-translation-result", NULL, 200, "{'supi':'imsi-1'}");
    expect("PUT", UDR, NULL, 201, "{}");
    r = response_of(s);
    CHECK(r && r->status == 201 && r->location && !strncmp(r->location, NORTHBOUND CONFIGURATIONS "/", strlen(NORTHBOUND CONFIGURATIONS "/")));
    return strdup(r && r->location ? r->location + strlen(NORTHBOUND) : "/");
}

static void test_life_of_a_configuration(void)
{
    ogs_pool_id_t s = af_sends("POST", CONFIGURATIONS, BODY(UE, ",'dnn':'iptv','snssai':{'sst':1},'mtcProviderId':'m'"));
    const char *ref;
    char *path;

    expect("GET", "nudm-sdm/v2/msisdn-34600000001/id-translation-result?af-id=af-1", NULL, 200, "{'supi':'imsi-1'}");
    CHECK(!response_of(s));
    expect("PUT", UDR, "{'supi':'imsi-1','dnn':'iptv','snssai':{'sst':1},'afAppId':'tv'," CONTROLS "}", 201, "{}");
    CHECK(status_of(s) == 201 && has(response_of(s), "/suppFeat", "'0'") && has(response_of(s), "/gpsi", "'msisdn-34600000001'"));
    CHECK(!strcmp(string_at(response_of(s), "/self"), response_of(s)->location));
    path = strdup(response_of(s)->location + strlen(NORTHBOUND));
    ref = strrchr(path, '/') + 1;

    s = af_sends("GET", path, NULL);
    CHECK(status_of(s) == 200 && has(response_of(s), "/dnn", "'iptv'"));
    s = af_sends("GET", CONFIGURATIONS, NULL);
    CHECK(status_of(s) == 200 && has(response_of(s), "/0/afAppId", "'tv'") && has(response_of(s), "/1", NULL));
    /* another AF does not see it */
    s = af_sends("GET", "/3gpp-iptvconfiguration/v1/af-2/configurations", NULL);
    CHECK(status_of(s) == 200 && has(response_of(s), "", "[]"));
    CHECK(status_of(af_sends("GET", fmt("/3gpp-iptvconfiguration/v1/af-2/configurations/%s", ref), NULL)) == 404);

    s = af_sends("PATCH", path, "{'multiAccCtrls':{'a':null,'b':{'srcIpv4Addr':'192.0.2.1','multicastV4Addr':'232.1.1.1','accStatus':'NO_ALLOWED'}}}");
    expect("PATCH", fmt(UDR "%s", ref),
            "{'multiAccCtrls':{'a':null,'b':{'srcIpv4Addr':'192.0.2.1','multicastV4Addr':'232.1.1.1','accStatus':'NO_ALLOWED'}}}", 200, "{}");
    CHECK(status_of(s) == 200 && has(response_of(s), "/multiAccCtrls/b/accStatus", "'NO_ALLOWED'") && has(response_of(s), "/multiAccCtrls/a", NULL));
    /* nothing would remain */
    s = af_sends("PATCH", path, "{'multiAccCtrls':{'b':null}}");
    CHECK(status_of(s) == 400 && !next_request());

    s = af_sends("PUT", path, BODY(UE, ",'dnn':'iptv','snssai':{'sst':1}"));
    expect("PUT", fmt(UDR "%s", ref), "{'supi':'imsi-1','dnn':'iptv','snssai':{'sst':1},'afAppId':'tv'," CONTROLS "}", 200, "{}");
    CHECK(status_of(s) == 200 && has(response_of(s), "/mtcProviderId", NULL) && string_at(response_of(s), "/self"));
    s = af_sends("PUT", path, BODY(UE, ",'dnn':'other','snssai':{'sst':1}"));
    CHECK(status_of(s) == 403 && has(response_of(s), "/invalidParams/0/param", "'/dnn'"));
    s = af_sends("PUT", path, BODY(UE, ",'dnn':'iptv'"));
    CHECK(status_of(s) == 403 && has(response_of(s), "/invalidParams/0/param", "'/snssai'"));
    s = af_sends("PUT", path, BODY(GROUP, ",'dnn':'iptv','snssai':{'sst':1}"));
    CHECK(status_of(s) == 403 && !next_request());

    /* what the UDR does not change stays as it was */
    s = af_sends("PATCH", path, "{'multiAccCtrls':{'a':{'multicastV4Addr':'239.1.1.1','accStatus':'NO_ALLOWED'}}}");
    expect("PATCH", UDR, NULL, 503, NULL);
    CHECK(status_of(s) == 503);
    s = af_sends("GET", path, NULL);
    CHECK(has(response_of(s), "/multiAccCtrls/a/accStatus", "'FULLY_ALLOWED'"));
    s = af_sends("DELETE", path, NULL);
    expect("DELETE", fmt(UDR "%s", ref), NULL, 500, NULL);
    CHECK(status_of(s) == 500 && status_of(af_sends("GET", path, NULL)) == 200);

    s = af_sends("DELETE", path, NULL);
    expect("DELETE", fmt(UDR "%s", ref), NULL, 204, NULL);
    CHECK(status_of(s) == 204);
    expect_unknown("GET", path);
    free(path);
}

/* The NEF starts again, and the UDR has the configuration that the AF uses */
static void restart(void)
{
    fixture_teardown();
    fixture_setup(NULL);
}

static void test_recovery(void)
{
#define STORED "[{'supi':'imsi-1','dnn':'iptv','afAppId':'tv'," CONTROLS ",'resUri':'http://a/1'}]"
    char *path = created(BODY(UE, ",'dnn':'iptv'"));
    const char *ref = strrchr(path, '/') + 1;
    char *query = strdup(fmt("nudr-dr/v1/application-data/iptvConfigData?config-ids=%s", ref));
    ogs_pool_id_t s, other;
    sent_t *r;

    restart();
    /* only for its AF, and only an identity that the NEF can have given */
    CHECK(status_of(af_sends("GET", fmt("/3gpp-iptvconfiguration/v1/af-2/configurations/%s", ref), NULL)) == 404);
    CHECK(status_of(af_sends("GET", fmt(CONFIGURATIONS "/%.36s", ref), NULL)) == 404);
    CHECK(status_of(af_sends("GET", CONFIGURATIONS "/a", NULL)) == 404 && !next_request());

    /* a wrong request does not ask for it */
    CHECK(status_of(af_sends("PATCH", path, "{'multiAccCtrls':1}")) == 400 && !next_request());

    /* two requests at the same time: there is one resource, and one is done after the other */
    s = af_sends("PATCH", path, "{'multiAccCtrls':{'a':{'multicastV4Addr':'239.1.1.1','accStatus':'NO_ALLOWED'}}}");
    other = af_sends("GET", path, NULL);
    expect("GET", query, NULL, 200, STORED);
    expect("GET", query, NULL, 200, STORED);
    expect("GET", "nudm-sdm/v2/imsi-1/id-translation-result?af-id=af-1", NULL, 200, "{'supi':'imsi-1','gpsi':'msisdn-34600000001'}");
    expect("GET", "nudm-sdm/v2/imsi-1/id-translation-result?af-id=af-1", NULL, 200, "{'supi':'imsi-1','gpsi':'msisdn-34600000001'}");
    CHECK(!response_of(s) && !response_of(other));
    expect("PATCH", fmt(UDR "%s", ref), NULL, 200, "{}");
    CHECK(status_of(s) == 200 && status_of(other) == 200);
    CHECK(has(response_of(other), "/multiAccCtrls/a/accStatus", "'NO_ALLOWED'") && has(response_of(other), "/gpsi", "'msisdn-34600000001'"));
    CHECK(has(response_of(other), "/suppFeat", "'0'") && !strcmp(string_at(response_of(other), "/self") + strlen(NORTHBOUND), path));
    CHECK(has(response_of(other), "/supi", NULL) && has(response_of(other), "/resUri", NULL));
    s = af_sends("GET", CONFIGURATIONS, NULL);
    CHECK(has(response_of(s), "/0/afAppId", "'tv'") && has(response_of(s), "/1", NULL));
    s = af_sends("PUT", path, BODY(UE, ",'dnn':'iptv'"));
    expect("PUT", fmt(UDR "%s", ref), "{'supi':'imsi-1','dnn':'iptv','afAppId':'tv'," CONTROLS "}", 200, "{}");
    CHECK(status_of(s) == 200);

    restart();
    s = af_sends("DELETE", path, NULL);
    expect("GET", query, NULL, 200, "[{'interGroupId':'00000001-001-01-0a','afAppId':'tv'," CONTROLS "}]");
    r = next_request();
    CHECK(r && !strncmp(r->uri, "nudm-sdm/v2/group-data/group-identifiers?", strlen("nudm-sdm/v2/group-data/group-identifiers?")));
    CHECK(r && strstr(r->uri, "int-group-id=00000001-001-01-0a"));
    answer(r, 200, "{'extGroupId':'extgroupid-band@example.org'}", NULL);
    expect("DELETE", fmt(UDR "%s", ref), NULL, 500, NULL);
    CHECK(status_of(s) == 500);
    CHECK(has(response_of(af_sends("GET", path, NULL)), "/exterGroupId", "'band@example.org'"));
    s = af_sends("DELETE", path, NULL);
    expect("DELETE", fmt(UDR "%s", ref), NULL, 204, NULL);
    CHECK(status_of(s) == 204);

    /* the UDR or the UDM cannot tell it */
    s = af_sends("GET", path, NULL);
    expect("GET", query, NULL, 503, NULL);
    CHECK(status_of(s) == 503);
    s = af_sends("GET", path, NULL);
    expect("GET", query, NULL, 200, STORED);
    expect("GET", "nudm-sdm/v2/imsi-1/", NULL, 403, "{'cause':'AF_NOT_ALLOWED'}");
    CHECK(status_of(s) == 403);
    s = af_sends("GET", path, NULL);
    expect("GET", query, NULL, 200, STORED);
    expect("GET", "nudm-sdm/v2/imsi-1/", NULL, 200, "{'supi':'imsi-1'}");
    CHECK(status_of(s) == 500);
    expect_unknown("GET", path);
    free(query);
    free(path);
}

static void test_group(void)
{
    ogs_pool_id_t s = af_sends("POST", CONFIGURATIONS, BODY(GROUP, ""));
    sent_t *r = next_request();
    char *path;

    CHECK(r && !strncmp(r->uri, "nudm-sdm/v2/group-data/group-identifiers?", strlen("nudm-sdm/v2/group-data/group-identifiers?")));
    CHECK(r && strstr(r->uri, "ext-group-id=extgroupid-band@example.org"));
    answer(r, 200, "{'intGroupId':'00000001-001-01-0a'}", NULL);
    expect("PUT", UDR, "{'interGroupId':'00000001-001-01-0a','afAppId':'tv'," CONTROLS "}", 201, "{}");
    CHECK(status_of(s) == 201 && has(response_of(s), "/exterGroupId", "'band@example.org'"));
    path = strdup(response_of(s)->location + strlen(NORTHBOUND));
    s = af_sends("DELETE", path, NULL);
    /* the UDR lost it */
    expect("DELETE", UDR, NULL, 404, NULL);
    CHECK(status_of(s) == 204);
    free(path);
}

static void test_wrong_bodies(void)
{
    static const char *const bodies[] = {
        "{'afAppId':'tv'," CONTROLS ",'suppFeat':'0'}",
        BODY(UE "," GROUP, ""),
        "{" UE "," CONTROLS ",'suppFeat':'0'}",
        "{" UE ",'afAppId':'tv','suppFeat':'0'}",
        "{" UE ",'afAppId':'tv'," CONTROLS "}",
        "{" UE ",'afAppId':'tv','multiAccCtrls':{},'suppFeat':'0'}",
        "{" UE ",'afAppId':'tv','multiAccCtrls':{'a':{'multicastV4Addr':'10.1.1.1','accStatus':'FULLY_ALLOWED'}},'suppFeat':'0'}",
        "{" UE ",'afAppId':'tv','multiAccCtrls':{'a':{'multicastV4Addr':'239.1.1.1'}},'suppFeat':'0'}",
        BODY("'exterGroupId':'band'", ""),
        BODY("'gpsi':'a/b'", ""),
    };
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(bodies); i++) {
        CHECK(status_of(af_sends("POST", CONFIGURATIONS, bodies[i])) == 400);
        CHECK(!next_request());
    }
    CHECK(status_of(af_sends("DELETE", CONFIGURATIONS, NULL)) == 405);
    CHECK(status_of(af_sends("GET", "/3gpp-iptvconfiguration/v1/af-1/other", NULL)) == 404);
}

static void test_failures(void)
{
    ogs_pool_id_t s = af_sends("POST", CONFIGURATIONS, BODY(UE, ""));
    char *path;

    expect("GET", "nudm-sdm/v2/", NULL, 404, "{'cause':'USER_NOT_FOUND'}");
    CHECK(status_of(s) == 404 && !next_request());
    s = af_sends("POST", CONFIGURATIONS, BODY(UE, ""));
    expect("GET", "nudm-sdm/v2/", NULL, 403, "{'cause':'AF_NOT_ALLOWED'}");
    CHECK(status_of(s) == 403);
    s = af_sends("POST", CONFIGURATIONS, BODY(UE, ""));
    expect("GET", "nudm-sdm/v2/", NULL, 200, "{}");
    CHECK(status_of(s) == 500);
    s = af_sends("POST", CONFIGURATIONS, BODY(UE, ""));
    expect("GET", "nudm-sdm/v2/", NULL, 200, "{'supi':'imsi-1'}");
    expect("PUT", UDR, NULL, 500, NULL);
    CHECK(status_of(s) == 500 && !next_request());

    /* the UDR can have what it did not answer to */
    s = af_sends("POST", CONFIGURATIONS, BODY(UE, ""));
    expect("GET", "nudm-sdm/v2/", NULL, 200, "{'supi':'imsi-1'}");
    answer_nothing(next_request());
    CHECK(status_of(s) == 504);
    expect("DELETE", UDR, NULL, 204, NULL);

    /* the AF leaves */
    s = af_sends("POST", CONFIGURATIONS, BODY(UE, ""));
    expect("GET", "nudm-sdm/v2/", NULL, 200, "{'supi':'imsi-1'}");
    lose_stream(s);
    expect("PUT", UDR, NULL, 201, "{}");
    expect("DELETE", UDR, NULL, 204, NULL);
    CHECK(has(response_of(af_sends("GET", CONFIGURATIONS, NULL)), "", "[]"));

    path = created(BODY(UE, ""));
    s = af_sends("DELETE", path, NULL);
    expect("DELETE", UDR, NULL, 204, NULL);
    CHECK(status_of(s) == 204);
    free(path);
}

/* The AF of the URI is the one that the configuration must allow */
static void test_authorization(void)
{
    fixture_teardown();
    fixture_setup("  af:\n    - id: af-1\n      service_name: 3gpp-iptvconfiguration\n    - id: af-2\n      service_name: 3gpp-mbs-tmgi\n");
    CHECK(status_of(af_sends("POST", "/3gpp-iptvconfiguration/v1/af-2/configurations", BODY(UE, ""))) == 403);
    CHECK(status_of(af_sends("GET", "/3gpp-iptvconfiguration/v1/af-3/configurations", NULL)) == 403);
    CHECK(status_of(af_sends("GET", CONFIGURATIONS, NULL)) == 200);
}

int main(void)
{
    fixture_setup(NULL);
    test_life_of_a_configuration();
    test_recovery();
    test_group();
    test_wrong_bodies();
    test_failures();
    test_authorization();
    CHECK(num_of_unseen() == 0);
    fixture_teardown();

    printf("nef-iptv: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
