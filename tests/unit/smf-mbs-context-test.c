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

/* The notifications of the MB-SMF */

#include "smf-mbs-harness.h"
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
#define NOTIFY_PATH "/smf-1/context-events"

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
            "\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":5}}}}}}",
            id, service_type, tmgi ? "\"locationDependent\":true," : "", tac);
    receive_request("POST", MBS_SESSIONS, body, NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location);
    if (answer.location)
        ogs_cpystrn(session.uri, strstr(answer.location, MBS_SESSIONS), sizeof(session.uri));
    json = answer_json();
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

/* TS 29.500 V19.6.0 clause 6.10.9.1: the StatusNotify of the delivery status of a broadcast session goes to the Location of the
 * redirection */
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

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_a_status_subscriber_redirects();

    printf("smf-mbs-context: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
