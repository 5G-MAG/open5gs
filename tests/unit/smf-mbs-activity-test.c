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

#include "smf-mbs-harness.h"
#include "mbs-activity.h"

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
    "  info:\n    - s_nssai:\n        - sst: 1\n          dnn:\n            - internet\n"
    "  mbsInactivityTime: 30\n";

#define MBS_SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"
#define SUBSCRIPTIONS MBS_SESSIONS "/contexts/subscriptions"
#define UPDATE MBS_SESSIONS "/contexts/update"
#define SMF_NOTIFY "http://127.0.0.55:7777/smf/context"

#define FORWARD OGS_PFCP_APPLY_ACTION_FSSM
#define BUFFER_AND_NOTIFY (OGS_PFCP_APPLY_ACTION_BUFF | OGS_PFCP_APPLY_ACTION_NOCP)

typedef struct test_session_s {
    char service_id[8];
    char uri[128];
    ogs_pfcp_node_t *mb_upf;
    uint64_t seid;          /* that the MB-SMF gave */
    int64_t timer;          /* the User Plane Inactivity Timer of the establishment, -1 for none */
} test_session_t;

static int64_t timer_of(const ogs_pfcp_tlv_user_plane_inactivity_timer_t *ie)
{
    uint32_t seconds = 0;

    if (!ie->presence || ie->len != sizeof(seconds))
        return -1;
    memcpy(&seconds, ie->data, sizeof(seconds));
    return be32toh(seconds);
}

/* \p rest: more attributes of the session, "" for none */
static test_session_t create_session(const char *service_type, const char *rest)
{
    test_session_t session;
    char body[768];
    cJSON *json = NULL;
    ogs_pfcp_f_seid_t f_seid;

    memset(&session, 0, sizeof(session));
    ogs_snprintf(body, sizeof(body), "{\"mbsSession\":{\"serviceType\":\"%s\","
            "\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}%s}}",
            service_type, rest);
    receive_request("POST", MBS_SESSIONS, body, NULL);
    CHECK(num_of_pfcp_sent == 1);
    ogs_assert(num_of_pfcp_sent && pfcp_sent[0].message->h.type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    session.mb_upf = pfcp_sent[0].node;
    session.timer = timer_of(&pfcp_sent[0].message->pfcp_session_establishment_request.user_plane_inactivity_timer);
    memcpy(&f_seid, pfcp_sent[0].message->pfcp_session_establishment_request.cp_f_seid.data, 9);
    session.seid = be64toh(f_seid.seid);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location);
    ogs_assert(answer.location);
    ogs_cpystrn(session.uri, strstr(answer.location, MBS_SESSIONS), sizeof(session.uri));
    json = answer_json();
    if (jpath(json, "mbsSession.mbsSessionId.tmgi.mbsServiceId"))
        ogs_cpystrn(session.service_id, jpath(json, "mbsSession.mbsSessionId.tmgi.mbsServiceId")->valuestring,
                sizeof(session.service_id));
    cJSON_Delete(json);
    return session;
}

static void release_session(const test_session_t *session)
{
    receive_request("DELETE", session->uri, NULL, NULL);
    mb_upf_accept_all();
    forget_sent();
}

static void subscribe(const test_session_t *session)
{
    char body[512];

    ogs_snprintf(body, sizeof(body), "{\"subscription\":{\"nfcInstanceId\":\"smf-2\",\"mbsSessionId\":{\"tmgi\":{"
            "\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},\"notifyUri\":\"" SMF_NOTIFY "\","
            "\"eventList\":[{\"eventType\":\"STATUS_INFO\",\"reportingMode\":\"CONTINUOUS\"}]}}", session->service_id);
    CHECK(receive_request("POST", SUBSCRIPTIONS, body, NULL) == OGS_SBI_HTTP_STATUS_CREATED);
}

static void inactivity_report(const test_session_t *session)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));

    message->pfcp_session_report_request.report_type.presence = 1;
    message->pfcp_session_report_request.report_type.u8 = 0x08;     /* UPIR */
    mb_upf_report(session->mb_upf, session->seid, message);
    CHECK(mb_upf_report_cause == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
}

static void data_report(const test_session_t *session)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));

    message->pfcp_session_report_request.report_type.presence = 1;
    message->pfcp_session_report_request.report_type.u8 = 0x01;     /* DLDR */
    message->pfcp_session_report_request.downlink_data_report.presence = 1;
    message->pfcp_session_report_request.downlink_data_report.pdr_id.presence = 1;
    message->pfcp_session_report_request.downlink_data_report.pdr_id.u16 = 1;
    mb_upf_report(session->mb_upf, session->seid, message);
    CHECK(mb_upf_report_cause == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
}

/* The Apply Action that the only request to the MB-UPF gives to its FARs, 0 when there is none, and its timer */
static uint16_t apply_action(int64_t *timer)
{
    ogs_pfcp_session_modification_request_t *req = NULL;

    *timer = -1;
    CHECK(num_of_pfcp_sent == 1);
    if (num_of_pfcp_sent != 1 || pfcp_sent[0].message->h.type != OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE)
        return 0;
    req = &pfcp_sent[0].message->pfcp_session_modification_request;
    *timer = timer_of(&req->user_plane_inactivity_timer);
    return req->update_far[0].presence && req->update_far[0].apply_action.presence ? req->update_far[0].apply_action.u16 : 0;
}

/* Whether the subscribed SMF was told of the status, and only of it */
static bool smf_was_told(const char *status)
{
    sent_request_t *request = find_sent("POST", SMF_NOTIFY);
    cJSON *json = sent_json(request);
    bool told = jstr_is(json, "reportList.0.statusInfo", status);

    cJSON_Delete(json);
    if (request)
        request->answered = true;
    return told && !find_sent("POST", SMF_NOTIFY);
}

static bool status_is(const test_session_t *session, const char *status)
{
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_seid(session->seid);

    return mbs_sess && strcmp(OpenAPI_mbs_session_activity_status_ToString(mbs_sess->activity_status), status) == 0;
}

/* TS 23.247 V19.3.0 clause 7.2.5.1: “when it receives the notification from MB-UPF in the case that there is no
 * downlink data to be transmitted for some duration” is the deactivation, and the activation comes with the first data
 * */
static void test_deactivation_and_activation_by_traffic(void)
{
    test_session_t session = create_session("MULTICAST", ",\"tmgiAllocReq\":true");
    int64_t timer;

    CHECK(session.timer == 30);
    subscribe(&session);
    data_report(&session);      /* nothing was asked for */
    CHECK(num_of_pfcp_sent == 0 && status_is(&session, "ACTIVE"));

    inactivity_report(&session);
    CHECK(apply_action(&timer) == BUFFER_AND_NOTIFY && timer == -1);
    CHECK(smf_was_told("INACTIVE") && status_is(&session, "INACTIVE"));
    mb_upf_accept_all();
    inactivity_report(&session);
    CHECK(num_of_pfcp_sent == 0 && !find_sent("POST", SMF_NOTIFY));

    data_report(&session);
    CHECK(apply_action(&timer) == FORWARD && timer == 30);
    CHECK(smf_was_told("ACTIVE") && status_is(&session, "ACTIVE"));
    mb_upf_accept_all();
    data_report(&session);
    CHECK(num_of_pfcp_sent == 0 && !find_sent("POST", SMF_NOTIFY));

    inactivity_report(&session);
    CHECK(apply_action(&timer) == BUFFER_AND_NOTIFY && smf_was_told("INACTIVE"));
    mb_upf_accept_all();
    release_session(&session);
}

/* The AF activates and deactivates the session too. TS 23.247 V19.3.0 clause 7.2.5.3: “If the MBS session is to be
 * activated via the AF request directly, the Buffered Downlink traffic detection is not needed” (step 2) */
static void test_the_af_deactivates_and_activates(void)
{
    test_session_t session = create_session("MULTICAST", ",\"tmgiAllocReq\":true");
    int64_t timer;

#define PATCH_STATUS(status) receive_request("PATCH", session.uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\"," \
            "\"value\":\"" status "\"}]", OGS_SBI_CONTENT_PATCH_TYPE)
    PATCH_STATUS("INACTIVE");
    CHECK(apply_action(&timer) == OGS_PFCP_APPLY_ACTION_DROP);
    mb_upf_accept_all();
    data_report(&session);
    inactivity_report(&session);
    CHECK(num_of_pfcp_sent == 0 && status_is(&session, "INACTIVE"));
    PATCH_STATUS("ACTIVE");
    CHECK(apply_action(&timer) == FORWARD && timer == 30);
    mb_upf_accept_all();

    /* the AF deactivates a session that has no traffic: the traffic does not activate it any more */
    inactivity_report(&session);
    mb_upf_accept_all();
    PATCH_STATUS("INACTIVE");
    CHECK(apply_action(&timer) == OGS_PFCP_APPLY_ACTION_DROP);
    mb_upf_accept_all();
    data_report(&session);
    CHECK(num_of_pfcp_sent == 0 && status_is(&session, "INACTIVE"));
    release_session(&session);
}

/* One MBS session, one activity status: it goes when no part has traffic, and comes back with the traffic of any */
static void test_location_dependent_session(void)
{
#define AREA(tac) ",\"locationDependent\":true,\"mbsServiceArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}," \
    "\"tac\":\"" tac "\"}]}"
    test_session_t a, b;
    char id[256];
    int64_t timer;
    cJSON *json = NULL;

    CHECK(receive_request("POST", "/nmbsmf-tmgi/v1/tmgi", "{\"tmgiNumber\":1}", NULL) == OGS_SBI_HTTP_STATUS_OK);
    json = answer_json();
    ogs_assert(jpath(json, "tmgiList.0.mbsServiceId"));

    ogs_snprintf(id, sizeof(id), ",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\","
            "\"mnc\":\"70\"}}}" AREA("000001"), jpath(json, "tmgiList.0.mbsServiceId")->valuestring);
    cJSON_Delete(json);
    a = create_session("MULTICAST", id);
    *strstr(id, "000001") = '1';        /* the TAC 100001 */
    b = create_session("MULTICAST", id);

    inactivity_report(&a);
    CHECK(apply_action(&timer) == 0 && timer == 30);        /* watched on */
    mb_upf_accept_all();
    CHECK(status_is(&a, "ACTIVE") && status_is(&b, "ACTIVE"));
    inactivity_report(&b);
    CHECK(num_of_pfcp_sent == 2);
    mb_upf_accept_all();
    CHECK(status_is(&a, "INACTIVE") && status_is(&b, "INACTIVE"));
    data_report(&a);
    CHECK(num_of_pfcp_sent == 2);
    mb_upf_accept_all();
    CHECK(status_is(&a, "ACTIVE") && status_is(&b, "ACTIVE"));
    release_session(&a);
    release_session(&b);
}

/* "MBS Session deactivation procedure is for multicast only." */
static void test_a_broadcast_session_is_not_watched(void)
{
    test_session_t session = create_session("BROADCAST", ",\"tmgiAllocReq\":true,\"mbsServiceArea\":{\"taiList\":[{"
            "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000001\"}]}");

    CHECK(session.timer == -1);
    inactivity_report(&session);
    CHECK(num_of_pfcp_sent == 0);
    release_session(&session);
}

static void test_configuration(void)
{
    CHECK(!smf_mbs_inactivity_time_configure(NULL) && !smf_mbs_inactivity_time_configure("0"));
    CHECK(!smf_mbs_inactivity_time_configure("-5") && !smf_mbs_inactivity_time_configure("5s"));
    CHECK(!smf_mbs_inactivity_time_configure("4294967296"));
    CHECK(smf_mbs_inactivity_time_configure("30") && smf_self()->mbs_inactivity_time == 30);
    smf_self()->mbs_inactivity_time = 0;        /* not configured */
    {
        test_session_t session = create_session("MULTICAST", ",\"tmgiAllocReq\":true");

        CHECK(session.timer == -1);
        inactivity_report(&session);
        CHECK(num_of_pfcp_sent == 0 && status_is(&session, "ACTIVE"));
        release_session(&session);
    }
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_deactivation_and_activation_by_traffic();
    test_the_af_deactivates_and_activates();
    test_location_dependent_session();
    test_a_broadcast_session_is_not_watched();
    test_configuration();

    printf("smf-mbs-activity: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
