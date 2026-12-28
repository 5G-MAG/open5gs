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
/* The redirection of the Nmbsmf requests to another MB-SMF of the MB-SMF set */

#include "smf-mbs-harness.h"
#include "mbs-redirect.h"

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
    "  mbsRedirect:\n"
    "    - uri: http://127.0.0.24:7777\n      nfInstanceId: 00000000-0000-41ed-8000-000000000024\n"
    "      tmgiRange:\n        start: \"200000\"\n        end: \"2fffff\"\n"
    "    - uri: https://mbsmf3.example\n      nfInstanceId: 00000000-0000-41ed-8000-000000000025\n"
    "      tmgiRange:\n        start: \"300000\"\n        end: \"3fffff\"\n"
    "  info:\n    - s_nssai:\n        - sst: 1\n          dnn:\n            - internet\n";

#define TMGI_COLLECTION "/nmbsmf-tmgi/v1/tmgi"
#define MBS_SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"
#define TMGI(id) "{\"mbsServiceId\":\"" id "\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}"
#define SECOND "http://127.0.0.24:7777"
#define THIRD "https://mbsmf3.example"

/* Whether the last answer sends the request to \p uri of the MB-SMF with the NF instance ID that ends in \p id */
static bool is_redirected(const char *uri, const char *id)
{
    char target[64];

    ogs_snprintf(target, sizeof(target), "nfinst=00000000-0000-41ed-8000-0000000000%s", id);
    return answer.status == OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT && answer.location && !strcmp(answer.location, uri) && !strcmp(answer.target_nf_id, target);
}

static bool is_not_found(const char *cause)
{
    cJSON *json = answer_json();
    bool found = answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND && !answer.target_nf_id[0] && jstr_is(json, "cause", cause);

    cJSON_Delete(json);
    return found;
}

/* The operations that name an MBS session or a TMGI in the request, for \p id */
static struct operation_s {
    const char *uri, *before, *after, *unknown;
} operations[] = {
    { TMGI_COLLECTION, "{\"tmgiList\":[", "]}", "UNKNOWN_TMGI" },
    { MBS_SESSIONS, "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"mbsSessionId\":{\"tmgi\":", "}}}", "UNKNOWN_TMGI" },
    { MBS_SESSIONS "/contexts/update", "{\"nfcInstanceId\":\"smf-2\",\"requestedAction\":\"START\",\"mbsSessionId\":{\"tmgi\":", "}}",
        "UNKNOWN_TMGI" },
    { MBS_SESSIONS "/subscriptions", "{\"subscription\":{\"eventList\":[{\"eventType\":\"MBS_REL_TMGI_EXPIRY\"}],"
        "\"notifyUri\":\"http://127.0.0.9/n\",\"mbsSessionId\":{\"tmgi\":", "}}}", "UNKNOWN_MBS_SESSION" },
    { MBS_SESSIONS "/contexts/subscriptions", "{\"subscription\":{\"nfcInstanceId\":\"smf-2\",\"eventList\":[{\"eventType\":"
        "\"STATUS_INFO\"}],\"notifyUri\":\"http://127.0.0.9/n\",\"mbsSessionId\":{\"tmgi\":", "}}}", "UNKNOWN_MBS_SESSION" },
};

static void operate(const struct operation_s *operation, const char *tmgi)
{
    char body[512];

    ogs_snprintf(body, sizeof(body), "%s%s%s", operation->before, tmgi, operation->after);
    receive_request("POST", operation->uri, body, NULL);
}

static void test_a_tmgi_of_another_range(void)
{
    char uri[128];
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(operations); i++) {
        operate(&operations[i], TMGI("2abcde"));
        ogs_snprintf(uri, sizeof(uri), SECOND "%s", operations[i].uri);
        CHECK(is_redirected(uri, "24"));
        operate(&operations[i], TMGI("300000"));
        ogs_snprintf(uri, sizeof(uri), THIRD "%s", operations[i].uri);
        CHECK(is_redirected(uri, "25"));

        /* of this MB-SMF, of nobody, and of another PLMN */
        operate(&operations[i], TMGI("1abcde"));
        CHECK(is_not_found(operations[i].unknown));
        operate(&operations[i], TMGI("400000"));
        CHECK(is_not_found(operations[i].unknown));
        operate(&operations[i], "{\"mbsServiceId\":\"2abcde\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}");
        CHECK(is_not_found(operations[i].unknown));
    }
    CHECK(num_of_pfcp_sent == 0);
}

/* A TMGI allocated here, with its MBS session or without */
static void test_a_tmgi_that_is_here(void)
{
    cJSON *json = NULL;
    char *tmgi = NULL, list[256];
    char session_uri[128];

    CHECK(receive_request("POST", MBS_SESSIONS, "{\"mbsSession\":{\"tmgiAllocReq\":true,\"serviceType\":\"MULTICAST\","
            "\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}}}", NULL) == 0);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location);
    ogs_assert(answer.location);
    ogs_cpystrn(session_uri, strstr(answer.location, MBS_SESSIONS), sizeof(session_uri));
    json = answer_json();
    tmgi = cJSON_PrintUnformatted(jpath(json, "mbsSession.tmgi"));
    cJSON_Delete(json);
    ogs_assert(tmgi);

    operate(&operations[3], tmgi);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);

    /* the TMGIs of a request are of two MB-SMFs: neither can answer it */
    ogs_snprintf(list, sizeof(list), "%s," TMGI("2abcde"), tmgi);
    operate(&operations[0], list);
    CHECK(is_not_found("UNKNOWN_TMGI"));
    operate(&operations[0], TMGI("2abcde") "," TMGI("3abcde"));
    CHECK(is_not_found("UNKNOWN_TMGI"));
    operate(&operations[0], TMGI("2abcde") "," TMGI("2abcdf"));
    CHECK(is_redirected(SECOND TMGI_COLLECTION, "24"));

    receive_request("DELETE", session_uri, NULL, NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    cJSON_free(tmgi);
}

/* The query of the request goes in the Location */
static void test_deallocate(void)
{
    char *encoded = ogs_sbi_url_encode("[" TMGI("2abcde") "," TMGI("2abcdf") "]"), uri[512];

    receive_request("DELETE", TMGI_COLLECTION "?tmgi-list=[" TMGI("2abcde") "," TMGI("2abcdf") "]", NULL, NULL);
    ogs_snprintf(uri, sizeof(uri), SECOND TMGI_COLLECTION "?tmgi-list=%s", encoded);
    CHECK(is_redirected(uri, "24"));
    ogs_free(encoded);
}

/* A TMGI of the other range that an MBS session of this MB-SMF uses (TS 23.247 V19.3.0 clause 7.3.4) is here */
static void test_a_tmgi_of_the_other_that_is_used_here(void)
{
    char uri[128];

    receive_request("POST", MBS_SESSIONS, "{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"locationDependent\":true,"
            "\"mbsServiceArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]},"
            "\"mbsSessionId\":{\"tmgi\":" TMGI("2abcde") "}}}", NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location);
    ogs_assert(answer.location);
    ogs_cpystrn(uri, strstr(answer.location, MBS_SESSIONS), sizeof(uri));

    operate(&operations[0], TMGI("2abcde") "," TMGI("2abcdf"));
    CHECK(is_not_found("UNKNOWN_TMGI"));

    receive_request("DELETE", uri, NULL, NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    forget_sent();
}

/* An MBS session named by its SSM has no TMGI to tell where it is */
static void test_an_ssm(void)
{
    receive_request("POST", MBS_SESSIONS "/contexts/update", "{\"nfcInstanceId\":\"smf-2\",\"requestedAction\":\"START\","
            "\"mbsSessionId\":{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.0.0.1\"}}}}",
            NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND && !answer.target_nf_id[0]);
}

static void test_configuration(void)
{
#define ID "  nfInstanceId: 00000000-0000-41ed-8000-000000000024\n"
#define RANGE(start, end) "  tmgiRange:\n    start: \"" start "\"\n    end: \"" end "\"\n"
    static const char *const wrong[] = {
        "uri: http://127.0.0.24\n",
        "- uri: http://127.0.0.24\n" RANGE("200000", "2fffff"),
        "- uri: http://127.0.0.24\n  nfInstanceId: smf-2\n" RANGE("200000", "2fffff"),
        "- uri: http://127.0.0.24\n" ID,
        "- uri: http://127.0.0.24/prefix\n" ID RANGE("200000", "2fffff"),
        "- uri: 127.0.0.24\n" ID RANGE("200000", "2fffff"),
        "- " "nfInstanceId: 00000000-0000-41ed-8000-000000000024\n" RANGE("200000", "2fffff"),
        "- uri: http://127.0.0.24\n" ID RANGE("200000", "100000"),
        "- uri: http://127.0.0.24\n" ID RANGE("2000", "2fff"),
        "- uri: http://127.0.0.24\n" ID RANGE("200000", "2fffff") "  other: 1\n",
    }, *const overlapping[] = {
        "- uri: http://127.0.0.24\n" ID RANGE("1fffff", "2fffff"),
        "- uri: http://127.0.0.24\n" ID RANGE("000000", "ffffff"),
        "- uri: http://127.0.0.24\n" ID RANGE("200000", "2fffff") "- uri: http://127.0.0.25\n" ID RANGE("2fffff", "3fffff"),
    };
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(wrong); i++) {
        smf_mbs_redirect_final();
        CHECK(!parses(smf_mbs_redirect_parse_config, wrong[i]));
    }
    for (i = 0; i < OGS_ARRAY_SIZE(overlapping); i++) {
        smf_mbs_redirect_final();
        CHECK(parses(smf_mbs_redirect_parse_config, overlapping[i]));
        CHECK(!smf_mbs_redirect_config_is_valid());
    }
    smf_mbs_redirect_final();
    CHECK(smf_mbs_redirect_config_is_valid());
    operate(&operations[0], TMGI("2abcde"));
    CHECK(is_not_found("UNKNOWN_TMGI"));
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_a_tmgi_of_another_range();
    test_a_tmgi_that_is_here();
    test_deallocate();
    test_a_tmgi_of_the_other_that_is_used_here();
    test_an_ssm();
    test_configuration();

    printf("smf-mbs-redirect: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
