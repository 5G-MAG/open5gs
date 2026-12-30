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
/* The TMGIs of the MB-SMF: how long one that was allocated, or that another MB-SMF allocated, is held */

#include "smf-mbs-harness.h"
#include "mbs-tmgi.h"

static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 16\n    mbs:\n      mbs_sessions: 8\n      tmgis: 8\n"
    "smf:\n"
    "  mbsServiceArea:\n    taiList:\n"
    "      - plmn_id:\n          mcc: 999\n          mnc: 70\n        tac: \"000001\"\n"
    "  mbsInfo:\n    tmgiRange:\n      start: \"100000\"\n      end: \"1fffff\"\n"
    "  sbi:\n    server:\n      - address: 127.0.0.4\n        port: 7777\n"
    "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
    "  pfcp:\n    server:\n      - address: 127.0.0.4\n    client:\n      upf:\n        - address: 127.0.0.7\n"
    "  gtpc:\n    server:\n      - address: 127.0.0.4\n"
    "  gtpu:\n    server:\n      - address: 127.0.0.4\n"
    "  session:\n    - subnet: 10.45.0.0/16\n      gateway: 10.45.0.1\n"
    "  dns:\n    - 8.8.8.8\n"
    "  serving:\n    - plmn_id:\n        mcc: 999\n        mnc: 70\n"
    "  info:\n    - s_nssai:\n        - sst: 1\n          dnn:\n            - internet\n";

#define TMGI_COLLECTION "/nmbsmf-tmgi/v1/tmgi"
#define MBS_SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"
#define SERVICE_INFO "\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}"

static char session_uri[128];

/* A Create whose MBS session is identified by \p id; the MB-UPF answers with \p cause. Returns the status of the answer. */
static int create_session(const char *id, const char *service_type, const char *more, uint8_t cause)
{
    char body[1024];
    int i;

    ogs_snprintf(body, sizeof(body),
            "{\"mbsSession\":{%s,\"serviceType\":\"%s\"%s," SERVICE_INFO "}}", id, service_type, more);
    receive_request("POST", MBS_SESSIONS, body, NULL);
    for (i = 0; i < num_of_pfcp_sent; i++)
        mb_upf_answer(&pfcp_sent[i], cause);
    forget_pfcp_sent();
    if (answer.status == OGS_SBI_HTTP_STATUS_CREATED) {
        ogs_assert(answer.location);
        ogs_cpystrn(session_uri, strstr(answer.location, MBS_SESSIONS), sizeof(session_uri));
    }
    return answer.status;
}

/* The TMGI of the last Create, as the mbsSessionId of another one */
static void take_tmgi(char *id, size_t size)
{
    cJSON *json = answer_json();
    char *tmgi = cJSON_PrintUnformatted(jpath(json, "mbsSession.tmgi"));

    ogs_assert(tmgi);
    ogs_snprintf(id, size, "\"mbsSessionId\":{\"tmgi\":%s}", tmgi);
    cJSON_free(tmgi);
    cJSON_Delete(json);
}

static void release_session(void)
{
    receive_request("DELETE", session_uri, NULL, NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    forget_sent();
}

static int deallocate(const char *id)
{
    char uri[256];

    /* "mbsSessionId":{"tmgi":T} */
    ogs_snprintf(uri, sizeof(uri), TMGI_COLLECTION "?tmgi-list=[%.*s]",
            (int)(strlen(id) - strlen("\"mbsSessionId\":{\"tmgi\":}")), id + strlen("\"mbsSessionId\":{\"tmgi\":"));
    receive_request("DELETE", uri, NULL, NULL);
    return answer.status;
}

/* TS 23.247 V19.3.0 clause 7.3.2: “It is possible for AF to stop MBS Session but keep TMGI allocated.” */
static void test_the_tmgi_outlives_the_session_it_was_allocated_with(void)
{
    char id[256];
    int i;

    CHECK(create_session("\"tmgiAllocReq\":true", "BROADCAST", "", OGS_PFCP_CAUSE_REQUEST_ACCEPTED) == 201);
    take_tmgi(id, sizeof(id));
    CHECK(deallocate(id) == 403);
    release_session();
    CHECK(smf_tmgi_count() == 1);

    /* TS 23.247 V19.3.0 clause 7.3.1: “It is possible for AF to allocate TMGI once but create the MBS Session for multiple times.” */
    for (i = 0; i < 2; i++) {
        CHECK(create_session(id, "BROADCAST", "", OGS_PFCP_CAUSE_REQUEST_ACCEPTED) == 201);
        release_session();
        CHECK(smf_tmgi_count() == 1);
    }

    CHECK(deallocate(id) == 204);
    CHECK(smf_tmgi_count() == 0);
    CHECK(create_session(id, "BROADCAST", "", OGS_PFCP_CAUSE_REQUEST_ACCEPTED) == 404);
}

static void expire(void)
{
    ogs_tmgi_t *tmgi = ogs_list_first(&smf_self()->tmgi_list);

    ogs_assert(tmgi && tmgi->expiration_time);
    ogs_free(tmgi->expiration_time);
    tmgi->expiration_time = ogs_strdup("2020-01-01T00:00:00Z");
}

static void test_the_tmgi_without_session_expires(void)
{
    CHECK(create_session("\"tmgiAllocReq\":true", "MULTICAST", "", OGS_PFCP_CAUSE_REQUEST_ACCEPTED) == 201);
    release_session();
    CHECK(smf_tmgi_count() == 1 && smf_tmgi_expiry_scheduled());
    expire();
    smf_tmgi_expiry_expired();
    CHECK(smf_tmgi_count() == 0 && !smf_tmgi_expiry_scheduled());

    /* one that expired during the session is given up with it */
    CHECK(create_session("\"tmgiAllocReq\":true", "MULTICAST", "", OGS_PFCP_CAUSE_REQUEST_ACCEPTED) == 201);
    expire();
    release_session();
    CHECK(smf_tmgi_count() == 0);
}

/* The consumer never knew the TMGI of a Create that failed */
static void test_the_tmgi_of_a_failed_create_is_given_up(void)
{
    CHECK(create_session("\"tmgiAllocReq\":true", "BROADCAST", "", OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE) == 500);
    CHECK(smf_tmgi_count() == 0);
}

#define OF_ANOTHER_MB_SMF "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"0dEaD1\"," \
    "\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}"
#define LOCATION_DEPENDENT ",\"locationDependent\":true,\"mbsServiceArea\":{\"taiList\":[" \
    "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}"

/* TS 23.247 V19.3.0 clause 7.3.4: “an MB-SMF shall accept TMGIs allocated by other MB-SMF.” */
static void test_the_tmgi_of_another_mb_smf(void)
{
    /* it goes with the session: the other MB-SMF is the one that can give it again */
    CHECK(create_session(OF_ANOTHER_MB_SMF, "BROADCAST", LOCATION_DEPENDENT, OGS_PFCP_CAUSE_REQUEST_ACCEPTED) == 201);
    CHECK(smf_tmgi_count() == 1);
    release_session();
    CHECK(smf_tmgi_count() == 0);

    /* only for a location dependent broadcast session */
    CHECK(create_session(OF_ANOTHER_MB_SMF, "BROADCAST", "", OGS_PFCP_CAUSE_REQUEST_ACCEPTED) == 404);
    CHECK(create_session(OF_ANOTHER_MB_SMF, "MULTICAST", LOCATION_DEPENDENT, OGS_PFCP_CAUSE_REQUEST_ACCEPTED) == 404);

    /* the operator's policy */
    CHECK(smf_mbs_foreign_tmgi_configure("false"));
    CHECK(create_session(OF_ANOTHER_MB_SMF, "BROADCAST", LOCATION_DEPENDENT, OGS_PFCP_CAUSE_REQUEST_ACCEPTED) == 404);
    CHECK(smf_mbs_foreign_tmgi_configure("true"));
    CHECK(smf_tmgi_count() == 0);
}

/* One of the MBS Service IDs that this MB-SMF allocates is not of another MB-SMF: it was deallocated, or it expired */
static void test_an_own_tmgi_that_is_no_longer_allocated(void)
{
    char id[256];

    CHECK(create_session("\"tmgiAllocReq\":true", "BROADCAST", "", OGS_PFCP_CAUSE_REQUEST_ACCEPTED) == 201);
    take_tmgi(id, sizeof(id));
    release_session();
    CHECK(create_session(id, "BROADCAST", LOCATION_DEPENDENT, OGS_PFCP_CAUSE_REQUEST_ACCEPTED) == 201);
    release_session();
    CHECK(deallocate(id) == 204);
    CHECK(create_session(id, "BROADCAST", LOCATION_DEPENDENT, OGS_PFCP_CAUSE_REQUEST_ACCEPTED) == 404);
}

#define TMGI_JSON(id) "{\"mbsServiceId\":\"" id "\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}"

/* TS 29.500 V19.7.1 table 5.2.7.2-1, row MANDATORY_QUERY_PARAM_INCORRECT. No TMGI of the list is deallocated. */
static void test_a_tmgi_list_with_something_else(void)
{
    static const char *others[] = {
        "5", "null", "\"100000\"", "{}", "{\"mbsServiceId\":\"100000\"}", TMGI_JSON("10000"), TMGI_JSON("10000g"),
        "{\"mbsServiceId\":\"100000\",\"plmnId\":{\"mcc\":\"99\",\"mnc\":\"70\"}}",
    };
    static const char *not_lists[] = { "", "5", "{}", "[]", "[", TMGI_JSON("100000") };
    char id[256], uri[512];
    const char *tmgi = id + strlen("\"mbsSessionId\":{\"tmgi\":");
    unsigned int i;

    CHECK(create_session("\"tmgiAllocReq\":true", "BROADCAST", "", OGS_PFCP_CAUSE_REQUEST_ACCEPTED) == 201);
    take_tmgi(id, sizeof(id));
    release_session();

    for (i = 0; i < OGS_ARRAY_SIZE(others) + OGS_ARRAY_SIZE(not_lists); i++) {
        cJSON *problem = NULL;

        if (i < OGS_ARRAY_SIZE(others))
            ogs_snprintf(uri, sizeof(uri), TMGI_COLLECTION "?tmgi-list=[%.*s,%s]", (int)strlen(tmgi) - 1, tmgi, others[i]);
        else
            ogs_snprintf(uri, sizeof(uri), TMGI_COLLECTION "?tmgi-list=%s", not_lists[i - OGS_ARRAY_SIZE(others)]);
        CHECK(receive_request("DELETE", uri, NULL, NULL) == 400);
        problem = answer_json();
        CHECK(jstr_is(problem, "cause", "MANDATORY_QUERY_PARAM_INCORRECT"));
        CHECK(jstr_is(problem, "invalidParams.0.param", "query: tmgi-list"));
        cJSON_Delete(problem);
        CHECK(smf_tmgi_count() == 1);
    }

    CHECK(deallocate(id) == 204);
    CHECK(smf_tmgi_count() == 0);
}

/* TS 29.500 V19.7.1 clause 5.2.9: “the invalidParams attribute indicating the unsupported query parameters;” */
static void test_unsupported_query_parameters(void)
{
    static const struct {
        const char *method, *uri, *body;
    } requests[] = {
        { "POST", TMGI_COLLECTION "?a=1", "{\"tmgiNumber\":1}" },
        { "DELETE", TMGI_COLLECTION "?a=1", NULL },
        { "POST", MBS_SESSIONS "?a=1", "{\"mbsSession\":{\"tmgiAllocReq\":true,\"serviceType\":\"BROADCAST\"}}" },
        { "POST", MBS_SESSIONS "?tmgi-list=1", "{\"mbsSession\":{\"tmgiAllocReq\":true,\"serviceType\":\"BROADCAST\"}}" },
    };
    unsigned int i;

    for (i = 0; i < OGS_ARRAY_SIZE(requests); i++) {
        cJSON *problem = NULL;

        CHECK(receive_request(requests[i].method, requests[i].uri, requests[i].body, NULL) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
        problem = answer_json();
        CHECK(jstr_is(problem, "cause", "INVALID_QUERY_PARAM"));
        CHECK(jstr_is(problem, "invalidParams.0.param", i == 3 ? "query: tmgi-list" : "query: a"));
        cJSON_Delete(problem);
        CHECK(smf_tmgi_count() == 0);
    }
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }
    ((ogs_pfcp_node_t *)ogs_list_first(&ogs_pfcp_self()->pfcp_peer_list))->up_function_features.mbsch = 1;
    ogs_sbi_nf_instance_build_default(ogs_sbi_self()->nf_instance);

    test_the_tmgi_outlives_the_session_it_was_allocated_with();
    test_the_tmgi_without_session_expires();
    test_the_tmgi_of_a_failed_create_is_given_up();
    test_the_tmgi_of_another_mb_smf();
    test_an_own_tmgi_that_is_no_longer_allocated();
    test_a_tmgi_list_with_something_else();
    test_unsupported_query_parameters();

    printf("smf-mbs-tmgi: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
