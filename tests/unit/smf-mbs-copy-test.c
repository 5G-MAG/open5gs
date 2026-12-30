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
#include "mbs-join.h"
#include "mbs-context-update.h"
#include "mbs-assoc.h"
#include "mbs-n19mb.h"
#include "nas-path.h"
#include "gsm-command.h"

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

#define DISCOVERY "/nnrf-disc/v1/nf-instances"
#define SUBSCRIPTIONS "/nmbsmf-mbssession/v1/mbs-sessions/contexts/subscriptions"
#define MB_SMF_A "http://127.0.0.44:7777"
#define MB_SMF_A_ID "11111111-2222-41ed-8000-000000000001"
#define THE_SUBSCRIPTION MB_SMF_A SUBSCRIPTIONS "/77"

#define PLMN "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define TMGI(service_id) "{\"tmgi\":{\"mbsServiceId\":\"" service_id "\"," PLMN "}}"
#define AREA(tac) "{\"taiList\":[{" PLMN ",\"tac\":\"" tac "\"}]}"
#define LL_SSM(addr) "{\"sourceIpAddr\":{\"ipv4Addr\":\"127.0.0.9\"},\"destIpAddr\":{\"ipv4Addr\":\"" addr "\"}}"

/* The NRF finds the MB-SMF whose mbsSessionList has the session */
#define SEARCH_RESULT(service_id) "{\"validityPeriod\":30,\"nfInstances\":[{\"nfInstanceId\":\"" MB_SMF_A_ID "\"," \
    "\"nfType\":\"MB_SMF\",\"nfStatus\":\"REGISTERED\",\"ipv4Addresses\":[\"127.0.0.44\"]," \
    "\"mbSmfInfoList\":{\"1\":{\"mbsSessionList\":{\"1\":{\"mbsSessionId\":" TMGI(service_id) "}}}}," \
    "\"nfServiceList\":{\"s\":{\"serviceInstanceId\":\"s\",\"serviceName\":\"nmbsmf-mbssession\",\"versions\":[{" \
    "\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\"," \
    "\"ipEndPoints\":[{\"ipv4Address\":\"127.0.0.44\",\"port\":7777}]}}}]}"

#define CONTEXT_OF(service_id, expiry, info) "{\"subscription\":{\"nfcInstanceId\":\"x\",\"mbsSessionId\":" TMGI(service_id) "," \
    "\"eventList\":[{\"eventType\":\"QOS_INFO\"}],\"notifyUri\":\"http://127.0.0.4:7777/x\"" expiry "}," \
    "\"reportList\":[{\"eventType\":\"QOS_INFO\",\"timeStamp\":\"2030-01-01T10:00:00Z\",\"qosInfo\":{" \
    "\"qosFlowsAddModRequestList\":[{\"qfi\":3,\"qosFlowProfile\":{\"5qi\":9,\"arp\":{\"priorityLevel\":4," \
    "\"preemptCap\":\"MAY_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}}}]}}," \
    "{\"eventType\":\"STATUS_INFO\",\"timeStamp\":\"2030-01-01T10:00:00Z\",\"statusInfo\":\"INACTIVE\"}]," \
    "\"mbsContextInfo\":{\"anyUeInd\":true," info "}}"
#define CONTEXT(service_id) CONTEXT_OF(service_id, "", \
    "\"llSsm\":" LL_SSM("232.0.0.1") ",\"cTeid\":257,\"mbsServiceArea\":" AREA("000001"))

#define JOIN 1
#define LEAVE 2

static smf_sess_t *new_pdu_session(const char *supi)
{
    smf_ue_t *smf_ue = smf_ue_add_by_supi((char *)supi);
    smf_sess_t *sess = NULL;
    cJSON *json = cJSON_Parse("{\"mbsAllowed\":true}");

    ogs_assert(smf_ue);
    sess = smf_sess_add_by_psi(smf_ue, 1);
    ogs_assert(sess);
    sess->sm.state = (ogs_fsm_handler_t)smf_gsm_state_operational;
    ogs_plmn_id_build(&sess->nr_tai.plmn_id, 1, 1, 2);
    ogs_plmn_id_build(&sess->nr_cgi.plmn_id, 1, 1, 2);
    sess->nr_tai.tac.v = 1;
    sess->amf_nf_id = ogs_strdup("33333333-2222-41ed-8000-000000000001");
    smf_ue->mbs_subscription_data = OpenAPI_mbs_subscription_data_parseFromJSON(json);
    smf_ue->mbs_subscription_data_valid = true;
    cJSON_Delete(json);
    return sess;
}

static void run_queue(void)
{
    smf_event_t *e = NULL;

    while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK) {
        smf_state_operational(&smf_test_sm, e);
        ogs_event_free(e);
    }
}

/* A PDU SESSION MODIFICATION REQUEST (TS 24.501 V19.8.0 table 8.3.7.1.1) whose Requested MBS container has the TMGI, or for
 * ssm the source 192.0.2.1 and the destination 232.1.1.1. Returns the status of the answer, 0 if there is none yet. */
static int nas_request(smf_sess_t *sess, uint8_t operation, uint32_t service_id, bool ssm)
{
    uint8_t message[64] = { 0x2e, 1, 7, 0xc9, 0x70, 0 };
    uint8_t tmgi[] = { (uint8_t)(operation << 2 | 1), 6, service_id >> 16, service_id >> 8, service_id, 0x00, 0xf1, 0x10 };
    uint8_t ip[] = { (uint8_t)(operation << 2 | 2), 192, 0, 2, 1, 232, 1, 1, 1 };
    int length = ssm ? (int)sizeof(ip) : (int)sizeof(tmgi), count = answer.count;
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, OGS_NAS_HEADROOM + sizeof(message));

    message[6] = (uint8_t)length;
    memcpy(message + 7, ssm ? ip : tmgi, length);
    ogs_pkbuf_reserve(pkbuf, OGS_NAS_HEADROOM);
    ogs_pkbuf_put_data(pkbuf, message, 7 + length);
    nas_5gs_send_to_gsm(sess, ogs_sbi_stream_find_by_id(new_stream()), pkbuf);
    run_queue();
    return answer.count == count ? 0 : answer.status;
}

/* The UE answers the PDU SESSION MODIFICATION COMMANDs of the network */
static void ue_completes(smf_sess_t *sess)
{
    static const uint8_t message[] = { 0x2e, 1, OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED, 0xcc };
    int i;

    for (i = 0; smf_gsm_command_collides(sess) && i < 8; i++) {
        ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, OGS_NAS_HEADROOM + sizeof(message));

        ogs_pkbuf_reserve(pkbuf, OGS_NAS_HEADROOM);
        ogs_pkbuf_put_data(pkbuf, message, sizeof(message));
        nas_5gs_send_to_gsm(sess, ogs_sbi_stream_find_by_id(new_stream()), pkbuf);
        run_queue();
    }
    CHECK(ogs_list_empty(&sess->gsm_command_list));
}

/* What the UE gets: a COMMAND with the decision of the join, or 0 for another message */
static uint8_t join_decision(void)
{
    ogs_nas_5gs_message_t nas;
    ogs_pkbuf_t *copy = answer.n1 ? ogs_pkbuf_copy(answer.n1) : NULL;
    uint8_t decision = 0;

    if (!copy)
        return 0;
    memset(&nas, 0, sizeof(nas));
    if (ogs_nas_5gsm_decode(&nas, copy) == OGS_OK &&
            nas.gsm.h.message_type == OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND &&
            nas.gsm.pdu_session_modification_command.received_mbs_container.length)
        decision = nas.gsm.pdu_session_modification_command.received_mbs_container.buffer ?
            ((uint8_t *)nas.gsm.pdu_session_modification_command.received_mbs_container.buffer)[0] & 0x7 : 0;
    ogs_pkbuf_free(copy);
    return decision;
}
#define DECISION_ACCEPTED 2

static smf_mbs_sess_t *copy_of(const char *service_id)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess)
        if (mbs_sess->tmgi && !strcasecmp(mbs_sess->tmgi->mbs_service_id, service_id))
            return mbs_sess;
    return NULL;
}

/* The path of the notifyUri that the SMF subscribed with */
static void notify_path(const sent_request_t *s, char *path, size_t size)
{
    cJSON *json = sent_json(s), *uri = jpath(json, "subscription.notifyUri");

    path[0] = '\0';
    if (cJSON_IsString(uri) && strstr(uri->valuestring, "/nmbsmf"))
        ogs_cpystrn(path, strstr(uri->valuestring, "/nmbsmf"), size);
    cJSON_Delete(json);
}

static int notify(const char *path, const char *report)
{
    char body[1024];

    ogs_snprintf(body, sizeof(body), "{\"reportList\":[{\"timeStamp\":\"2030-01-01T10:00:00Z\",%s}]}", report);
    return receive_request("POST", path, body, NULL);
}

static void end(smf_sess_t *sess)
{
    smf_mbs_leave_all(sess->id);
    smf_sess_remove(sess);
}

/* The time that a copy without UEs is kept passes */
static void idle_time_passes(void)
{
    ogs_time_t until = ogs_time_now() + ogs_time_from_sec(11);

    while (ogs_time_now() < until) {
        ogs_usleep(100000);
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
        run_queue();
    }
}

/* TS 23.247 V19.3.0 clause 7.2.1.3 steps 2 and 3; clause 7.2.2.2 step 12; clause 7.2.5; clause 7.2.6 */
static void test_join_of_a_session_of_another_mb_smf(void)
{
    smf_sess_t *sess = new_pdu_session("imsi-001010000000001"), *other = new_pdu_session("imsi-001010000000002");
    sent_request_t *request = NULL;
    smf_mbs_sess_t *copy = NULL;
    smf_mbs_qos_flow_t *flow = NULL;
    cJSON *json = NULL;
    char path[128];

    forget_sent();
    CHECK(nas_request(sess, JOIN, 0xabcd01, false) == 0);
    request = find_sent("GET", DISCOVERY);
    CHECK(request && strstr(request->uri, "target-nf-type=MB_SMF") && strstr(request->uri, "ABCD01"));
    if (!request)
        return;
    answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, SEARCH_RESULT("ABCD01"));

    /* to all the events */
    request = find_sent("POST", MB_SMF_A SUBSCRIPTIONS);
    CHECK(request != NULL);
    if (!request)
        return;
    json = sent_json(request);
    CHECK(cJSON_GetArraySize(jpath(json, "subscription.eventList")) == 6);
    CHECK(jstr_is(json, "subscription.eventList.0.reportingMode", "CONTINUOUS"));
    CHECK(jstr_is(json, "subscription.nfcInstanceId", ogs_sbi_self()->nf_instance->id));
    CHECK(jstr_is(json, "subscription.mbsSessionId.tmgi.mbsServiceId", "abcd01") ||
            jstr_is(json, "subscription.mbsSessionId.tmgi.mbsServiceId", "ABCD01"));
    cJSON_Delete(json);
    notify_path(request, path, sizeof(path));
    CHECK(path[0]);

    /* another UE joins meanwhile: it waits for the same answer */
    CHECK(nas_request(other, JOIN, 0xabcd01, false) == 0);
    CHECK(find_sent("GET", DISCOVERY) == NULL);

    answer.count = 0;
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, THE_SUBSCRIPTION, CONTEXT("ABCD01"));
    CHECK(answer.count == 2 && answer.status == OGS_SBI_HTTP_STATUS_OK && join_decision() == DECISION_ACCEPTED);
    copy = copy_of("ABCD01");
    CHECK(copy && copy->context_copy_id && smf_mbs_sess_num_joined_ues(copy) == 2);
    if (!copy)
        return;
    CHECK(copy->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE);
    CHECK(copy->upf->c_teid == 257 && copy->mbs_service_area && copy->any_ue_ind);
    flow = ogs_list_first(&copy->mbs_qos_flow_list);
    CHECK(flow && flow->qfi == 3 && flow->five_qi == 9 && flow->arp_priority_level == 4);

    /* its context follows the MB-SMF */
    CHECK(notify(path, "\"eventType\":\"STATUS_INFO\",\"statusInfo\":\"ACTIVE\"") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(copy->activity_status == OpenAPI_mbs_session_activity_status_ACTIVE);
    CHECK(notify(path, "\"eventType\":\"MULT_TRANS_ADD_CHANGE\",\"multicastTransAddInfo\":{\"llSsm\":"
                LL_SSM("232.0.0.2") ",\"cTeid\":300}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(copy->upf->c_teid == 300);
    CHECK(notify(path, "\"eventType\":\"SERVICE_AREA_INFO\",\"mbsServiceArea\":" AREA("000009")) ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(!smf_mbs_sess_serves_location(copy, &sess->nr_tai, &sess->nr_cgi));
    CHECK(notify(path, "\"eventType\":\"QOS_INFO\",\"qosInfo\":{\"qosFlowsAddModRequestList\":[{\"qfi\":4,"
                "\"qosFlowProfile\":{\"5qi\":2,\"gbrQosFlowInfo\":{\"maxFbrDl\":\"4 Mbps\",\"guaFbrDl\":\"3 Mbps\","
                "\"maxPacketLossRateDl\":15}}}],"
                "\"qosFlowsRelRequestList\":[3]}") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(copy->mbs_security_context == NULL);
    CHECK(notify(path, "\"eventType\":\"SECURITY_INFO\",\"mbsSecurityContext\":{\"keyList\":{\"a\":{\"keyDomainId\":\"AQEB\","
                "\"mskId\":\"AQEBAQ==\",\"msk\":\"AQEBAQEBAQEBAQEBAQEBAQ==\"}}}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(copy->mbs_security_context && copy->mbs_security_context->key_list->count == 1);
    flow = ogs_list_first(&copy->mbs_qos_flow_list);
    CHECK(flow && flow->qfi == 4 && flow->five_qi == 2 && !ogs_list_next(flow));
    CHECK(flow && flow->gbr && flow->mfbr == 4000000 && flow->gfbr == 3000000);
    CHECK(flow && flow->max_packet_loss_rate_present && flow->max_packet_loss_rate == 15);

    /* it is no session of this MB-SMF for the others */
    CHECK(receive_request("GET", "/nmbsmf-mbssession/v1/mbs-sessions/1", NULL, NULL) != OGS_SBI_HTTP_STATUS_OK);

    /* the subscription ends with the last UE, not before */
    ue_completes(sess);
    ue_completes(other);
    forget_sent();
    CHECK(nas_request(other, LEAVE, 0xabcd01, false) == OGS_SBI_HTTP_STATUS_OK);
    CHECK(smf_mbs_sess_num_joined_ues(copy) == 1);
    idle_time_passes();
    CHECK(find_sent("DELETE", THE_SUBSCRIPTION) == NULL && copy_of("ABCD01") == copy);
    CHECK(nas_request(sess, LEAVE, 0xabcd01, false) == OGS_SBI_HTTP_STATUS_OK);
    idle_time_passes();
    request = find_sent("DELETE", THE_SUBSCRIPTION);
    CHECK(request != NULL && copy_of("ABCD01") == NULL);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    CHECK(notify(path, "\"eventType\":\"STATUS_INFO\",\"statusInfo\":\"ACTIVE\"") == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    end(sess);
    end(other);
}

/* Discovers and subscribes for a join, up to the request to the MB-SMF */
static sent_request_t *join_up_to_the_subscription(smf_sess_t *sess, uint32_t service_id, const char *search_result)
{
    sent_request_t *request = NULL;

    forget_sent();
    CHECK(nas_request(sess, JOIN, service_id, false) == 0);
    request = find_sent("GET", DISCOVERY);
    CHECK(request != NULL);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, search_result);
    request = find_sent("POST", SUBSCRIPTIONS);
    CHECK(request != NULL);
    ogs_assert(request);
    return request;
}

/* TS 23.247 V19.3.0 clause 7.2.2.3: "the SMF initiates procedures to remove all joined UEs from the MBS session" */
static void test_release_at_the_mb_smf(void)
{
    smf_sess_t *sess = new_pdu_session("imsi-001010000000003");
    sent_request_t *request = join_up_to_the_subscription(sess, 0xabcd02, SEARCH_RESULT("ABCD02"));
    char path[128];

    notify_path(request, path, sizeof(path));
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, THE_SUBSCRIPTION, CONTEXT("ABCD02"));
    CHECK(copy_of("ABCD02") && smf_mbs_sess_num_joined_ues(copy_of("ABCD02")) == 1);
    forget_sent();
    CHECK(notify(path, "\"eventType\":\"SESSION_RELEASE\"") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(copy_of("ABCD02") == NULL && smf_mbs_num_sessions_joined_by(sess->id) == 0);
    CHECK(num_of_sent > 0);     /* the UE is told */
    CHECK(find_sent("DELETE", SUBSCRIPTIONS) == NULL);
    CHECK(notify(path, "\"eventType\":\"SESSION_RELEASE\"") == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    end(sess);
}

/* "the SMF may reject the join request" (TS 23.247 V19.3.0 clause 7.2.1.3 step 2) */
static void test_joins_that_find_no_context(void)
{
    smf_sess_t *sess = new_pdu_session("imsi-001010000000004");
    sent_request_t *request = NULL;
    int count;

    /* no MB-SMF has it, or one that does not have this session */
    forget_sent();
    CHECK(nas_request(sess, JOIN, 0xabcd03, false) == 0);
    request = find_sent("GET", DISCOVERY);
    CHECK(request != NULL);
    count = answer.count;
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, "{\"validityPeriod\":30,\"nfInstances\":[]}");
    CHECK(answer.count == count + 1 && join_decision() != DECISION_ACCEPTED && copy_of("ABCD03") == NULL);
    CHECK(find_sent("POST", SUBSCRIPTIONS) == NULL);

    /* the NRF does not answer well */
    forget_sent();
    CHECK(nas_request(sess, JOIN, 0xabcd03, false) == 0);
    request = find_sent("GET", DISCOVERY);
    CHECK(request != NULL);
    count = answer.count;
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL, "{\"status\":500}");
    CHECK(answer.count == count + 1 && join_decision() != DECISION_ACCEPTED);

    /* the MB-SMF refuses the subscription */
    request = join_up_to_the_subscription(sess, 0xabcd03, SEARCH_RESULT("ABCD03"));
    count = answer.count;
    answer_sent(request, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "{\"status\":404,\"cause\":\"UNKNOWN_MBS_SESSION\"}");
    CHECK(answer.count == count + 1 && join_decision() != DECISION_ACCEPTED && copy_of("ABCD03") == NULL);

    /* the PDU session ends while its join waits */
    request = join_up_to_the_subscription(sess, 0xabcd03, SEARCH_RESULT("ABCD03"));
    end(sess);
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, THE_SUBSCRIPTION, CONTEXT("ABCD03"));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(copy_of("ABCD03") && smf_mbs_sess_num_joined_ues(copy_of("ABCD03")) == 0);
    idle_time_passes();
    CHECK(copy_of("ABCD03") == NULL && find_sent("DELETE", THE_SUBSCRIPTION) != NULL);
}

/* The request sent again takes the place of the first */
static void test_a_join_sent_again_while_it_waits(void)
{
    smf_sess_t *sess = new_pdu_session("imsi-001010000000005");
    sent_request_t *request = join_up_to_the_subscription(sess, 0xabcd04, SEARCH_RESULT("ABCD04"));

    CHECK(nas_request(sess, JOIN, 0xabcd04, false) == OGS_SBI_HTTP_STATUS_NO_CONTENT);  /* of the first */
    answer.count = 0;
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, THE_SUBSCRIPTION, CONTEXT("ABCD04"));
    CHECK(answer.count == 1 && join_decision() == DECISION_ACCEPTED);
    CHECK(copy_of("ABCD04") && smf_mbs_sess_num_joined_ues(copy_of("ABCD04")) == 1);
    end(sess);
    idle_time_passes();
}

/* TS 29.500 V19.6.0 clause 6.10.9.1: the request goes to the Location of the redirection */
static void test_the_mb_smf_redirects(void)
{
    smf_sess_t *sess = new_pdu_session("imsi-001010000000006");
    sent_request_t *request = join_up_to_the_subscription(sess, 0xabcd05, SEARCH_RESULT("ABCD05"));

    answer_sent(request, OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT, "http://127.0.0.45:7777" SUBSCRIPTIONS, NULL);
    request = find_sent("POST", "http://127.0.0.45:7777" SUBSCRIPTIONS);
    CHECK(request && strstr(request->body, "notifyUri"));
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, "http://127.0.0.45:7777" SUBSCRIPTIONS "/78", CONTEXT("ABCD05"));
    CHECK(copy_of("ABCD05") && smf_mbs_sess_num_joined_ues(copy_of("ABCD05")) == 1);
    forget_sent();
    end(sess);
    idle_time_passes();
    CHECK(find_sent("DELETE", "http://127.0.0.45:7777" SUBSCRIPTIONS "/78") != NULL);

    /* two servers that redirect to each other end in a refusal */
    sess = new_pdu_session("imsi-001010000000006");
    request = join_up_to_the_subscription(sess, 0xabcd05, SEARCH_RESULT("ABCD05"));
    answer.count = 0;
    while (request) {
        CHECK(num_of_sent < 16);
        answer_sent(request, OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT, "http://127.0.0.46:7777" SUBSCRIPTIONS, NULL);
        request = find_sent("POST", SUBSCRIPTIONS);
    }
    CHECK(answer.count == 1 && copy_of("ABCD05") == NULL);
    end(sess);
}

/* TS 29.532 V19.3.0 clause 5.3.2.9.2: "The NF Service Consumer may update the subscription before the Expiry time to extend
 * the subscription lifetime." */
static void test_the_subscription_is_renewed(void)
{
    smf_sess_t *sess = new_pdu_session("imsi-001010000000007");
    sent_request_t *request = join_up_to_the_subscription(sess, 0xabcd06, SEARCH_RESULT("ABCD06"));
    char body[2048], *expiry = ogs_sbi_gmtime_string(ogs_time_now() + ogs_time_from_sec(5));
    ogs_time_t until = ogs_time_now() + ogs_time_from_sec(5);
    cJSON *json = NULL;

    ogs_snprintf(body, sizeof(body), CONTEXT_OF("ABCD06", ",\"expiryTime\":\"%s\"",
                "\"mbsServiceArea\":" AREA("000001")), expiry);
    ogs_free(expiry);
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, THE_SUBSCRIPTION, body);
    CHECK(copy_of("ABCD06") && smf_mbs_sess_num_joined_ues(copy_of("ABCD06")) == 1);
    CHECK(find_sent("PATCH", THE_SUBSCRIPTION) == NULL);
    while (ogs_time_now() < until && !find_sent("PATCH", THE_SUBSCRIPTION)) {
        ogs_usleep(50000);
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
        run_queue();
    }
    request = find_sent("PATCH", THE_SUBSCRIPTION);
    CHECK(request != NULL);
    json = sent_json(request);
    CHECK(jstr_is(json, "0.op", "replace") && jstr_is(json, "0.path", "/expiryTime") && jpath(json, "0.value"));
    cJSON_Delete(json);

    /* the MB-SMF does not know it any more: the SMF subscribes again and the UE stays */
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "{\"status\":404}");
    request = find_sent("POST", MB_SMF_A SUBSCRIPTIONS);
    CHECK(request != NULL);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, MB_SMF_A SUBSCRIPTIONS "/79", CONTEXT("ABCD06"));
    CHECK(copy_of("ABCD06") && smf_mbs_sess_num_joined_ues(copy_of("ABCD06")) == 1 && copy_of("ABCD06")->upf->c_teid == 257);
    CHECK(copy_of("ABCD06") && ogs_list_count(&copy_of("ABCD06")->mbs_qos_flow_list) == 1);
    end(sess);
    idle_time_passes();
}

/* A location dependent session: a part for each MBS service area, and the UE joins the one it is in */
static void test_location_dependent_session(void)
{
#define PART(id, tac) "\"" id "\":{\"areaSessionId\":" id ",\"mbsServiceArea\":" AREA(tac) "}"
    smf_sess_t *sess = new_pdu_session("imsi-001010000000008");
    sent_request_t *request = join_up_to_the_subscription(sess, 0xabcd07, SEARCH_RESULT("ABCD07"));
    smf_mbs_sess_t *part = NULL;
    char path[128];

    notify_path(request, path, sizeof(path));
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, THE_SUBSCRIPTION, CONTEXT_OF("ABCD07", "",
                "\"mbsServiceAreaInfoList\":{" PART("5", "000002") "," PART("6", "000001") "}"));
    CHECK(join_decision() == DECISION_ACCEPTED);
    part = smf_mbs_sess_find_joined_by_tmgi(copy_of("ABCD07")->tmgi, sess->id);
    CHECK(part && part->location_dependent && part->area_session_id == 6);
    CHECK(part && ogs_list_count(&part->mbs_qos_flow_list) == 1);

    /* a part is added and the one of the UE ends */
    CHECK(notify(path, "\"eventType\":\"SERVICE_AREA_INFO\",\"mbsServiceAreaInfoList\":{" PART("5", "000002") ","
                PART("8", "000003") "}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(smf_mbs_num_sessions_joined_by(sess->id) == 0);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == 2);
    end(sess);
    idle_time_passes();
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == 0);
}

/* An Area Session ID that is no Uint16 (TS 29.571 V19.8.0 table 5.9.2-1) is of no area, and without any the context is of no use */
static void test_context_without_a_valid_area(void)
{
    smf_sess_t *sess = new_pdu_session("imsi-001010000000009");
    sent_request_t *request = join_up_to_the_subscription(sess, 0xabcd17, SEARCH_RESULT("ABCD17"));
    int count = answer.count;

    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, THE_SUBSCRIPTION, CONTEXT_OF("ABCD17", "",
                "\"llSsm\":" LL_SSM("232.0.0.1") ",\"cTeid\":257,\"mbsServiceAreaInfoList\":{" PART("70000", "000001") "}"));
    CHECK(answer.count == count + 1 && join_decision() != DECISION_ACCEPTED && copy_of("ABCD17") == NULL);
    CHECK(find_sent("DELETE", THE_SUBSCRIPTION) != NULL);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == 0);
    end(sess);
}

/* TS 23.247 V19.3.0 clause 7.2.1.3: “the SMF invokes Nmbsmf_MBSSession_ContextUpdate request (MBS Session ID, [DL
 * tunnel info]) towards the MB-SMF” (step 11b) */
static void test_the_smf_asks_for_the_delivery_to_a_upf(void)
{
    smf_sess_t *sess = new_pdu_session("imsi-001010000000010");
    sent_request_t *request = join_up_to_the_subscription(sess, 0xabcd09, SEARCH_RESULT("ABCD09"));
    smf_mbs_sess_t *copy = NULL;
    cJSON *json = NULL;
    ogs_ip_t addr;

    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, THE_SUBSCRIPTION, CONTEXT("ABCD09"));
    copy = copy_of("ABCD09");
    ogs_assert(copy);
    memset(&addr, 0, sizeof(addr));
    addr.ipv4 = 1;
    addr.addr = inet_addr("10.20.30.40");
    CHECK(smf_mbs_context_update_send(copy, OpenAPI_context_update_action_START, &addr, 0x11223344));
    request = find_sent("POST", MB_SMF_A "/nmbsmf-mbssession/v1/mbs-sessions/contexts/update");
    CHECK(request != NULL);
    json = sent_json(request);
    CHECK(jstr_is(json, "requestedAction", "START") && jstr_is(json, "dlTunnelInfo", "VwAJAKkRIjNEChQeKA=="));
    CHECK(jstr_is(json, "nfcInstanceId", ogs_sbi_self()->nf_instance->id) && !jpath(json, "areaSessionId"));
    cJSON_Delete(json);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);

    /* multicast transport: its address comes in the answer */
    CHECK(smf_mbs_context_update_send(copy, OpenAPI_context_update_action_START, NULL, 0));
    request = find_sent("POST", "/contexts/update");
    CHECK(request && !strstr(request->body, "dlTunnelInfo"));
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, "{\"llSsm\":" LL_SSM("232.0.0.7") ",\"cTeid\":777}");
    CHECK(copy->upf->c_teid == 777 && copy->upf->ll_ssm.dest_ip_addr.addr == inet_addr("232.0.0.7"));
    end(sess);
    idle_time_passes();
}

/* What a UPF answers of its N19mb DL tunnel of the MBS session; \p teid 0: the tunnel ends */
static void upf_says(smf_mbs_sess_t *copy, ogs_pfcp_node_t *upf, uint32_t teid, bool is_new)
{
    ogs_pfcp_mbs_n4_information_t info;

    memset(&info, 0, sizeof(info));
    if (teid) {
        info.n19mb_dl_tunnel.ipv4 = 1;
        info.n19mb_dl_tunnel.addr = inet_addr("10.20.30.40");
        info.n19mb_dl_tunnel.teid = teid;
        info.n19mb_dl_tunnel_len = 9;
        info.flags.new_n19mb_dl_tunnel = is_new;
    } else {
        info.flags.n19mb_dl_tunnel_removal = 1;
    }
    forget_sent();
    smf_mbs_n19mb_take(copy, upf, &info);
}

/* The last ContextUpdate has the action, and the F-TEID of the UPF */
static sent_request_t *context_update_sent(const char *action, const char *f_teid)
{
    sent_request_t *request = find_sent("POST", MB_SMF_A "/nmbsmf-mbssession/v1/mbs-sessions/contexts/update");
    cJSON *json = request ? sent_json(request) : NULL;

    CHECK(json && jstr_is(json, "requestedAction", action) && jstr_is(json, "dlTunnelInfo", f_teid));
    cJSON_Delete(json);
    return request;
}

/* The N19mb DL tunnels of the UPFs of the PDU sessions: TS 23.247 V19.3.0 clause 7.2.1.3 steps 11b to 11d, and clause 7.2.2.2 for
 * their end */
static void test_the_tunnels_of_the_upfs_go_to_the_mb_smf(void)
{
#define F_TEID "VwAJAKkRIjNEChQeKA=="
#define ANOTHER_F_TEID "VwAJAKkRIjNFChQeKA=="
    smf_sess_t *sess = new_pdu_session("imsi-001010000000011");
    sent_request_t *request = join_up_to_the_subscription(sess, 0xabcd0a, SEARCH_RESULT("ABCD0A"));
    ogs_pfcp_node_t *upf = ogs_list_first(&ogs_pfcp_self()->pfcp_peer_list);
    smf_mbs_sess_t *copy = NULL;

    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, THE_SUBSCRIPTION, CONTEXT("ABCD0A"));
    copy = copy_of("ABCD0A");
    ogs_assert(copy && upf);

    upf_says(copy, upf, 0x11223344, true);
    request = context_update_sent("START", F_TEID);
    CHECK(smf_mbs_n19mb_find(copy, upf) != NULL);
    /* the MB-SMF refuses it: the PDU sessions ask for the tunnel again, and the MB-SMF is asked again */
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL, "{\"status\":500}");
    CHECK(smf_mbs_n19mb_find(copy, upf) == NULL);
    upf_says(copy, upf, 0x11223344, false);
    request = context_update_sent("START", F_TEID);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    CHECK(smf_mbs_n19mb_find(copy, upf) != NULL);
    /* it has it already */
    upf_says(copy, upf, 0x11223344, false);
    CHECK(num_of_sent == 0);

    /* the UPF has another tunnel after a restart: the first one ends */
    smf_mbs_n19mb_forget(copy, upf);
    CHECK(smf_mbs_n19mb_find(copy, upf) == NULL);
    upf_says(copy, upf, 0x11223345, true);
    CHECK(num_of_sent == 2 && sent[0].body && strstr(sent[0].body, "TERMINATE") && strstr(sent[0].body, F_TEID));
    answer_sent(&sent[0], OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    context_update_sent("START", ANOTHER_F_TEID);

    /* the last PDU session of the UPF left */
    upf_says(copy, upf, 0, false);
    context_update_sent("TERMINATE", ANOTHER_F_TEID);
    CHECK(smf_mbs_n19mb_find(copy, upf) == NULL);
    end(sess);
}

static int num_of_flows(smf_sess_t *sess, smf_mbs_sess_t *copy)
{
    smf_mbs_assoc_t *assoc = smf_mbs_assoc_find(sess, copy);

    return assoc ? ogs_list_count(&assoc->flow_list) : -1;
}

static smf_mbs_sess_t *with_another_ssm;

void __wrap_smf_mbs_individual_multicast_changed(smf_mbs_sess_t *mbs_sess);
void __wrap_smf_mbs_individual_multicast_changed(smf_mbs_sess_t *mbs_sess)
{
    with_another_ssm = mbs_sess;
}

#define AMF_ID "33333333-2222-41ed-8000-000000000001"
#define AMF_SERVICE(name) "\"" name "\":{\"serviceInstanceId\":\"" name "\",\"serviceName\":\"" name "\",\"versions\":[{" \
    "\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\"," \
    "\"ipEndPoints\":[{\"ipv4Address\":\"127.0.0.5\",\"port\":7777}]}"
#define AMF "{\"nfInstanceId\":\"" AMF_ID "\",\"nfType\":\"AMF\",\"nfStatus\":\"REGISTERED\"," \
    "\"ipv4Addresses\":[\"127.0.0.5\"],\"amfInfo\":{\"amfRegionId\":\"02\",\"amfSetId\":\"001\",\"guamiList\":[{" PLMN \
    ",\"amfId\":\"020041\"}]},\"nfServiceList\":{" AMF_SERVICE("namf-evts") "," AMF_SERVICE("namf-comm") "}}"

/* What the MB-SMF says of the MBS session is brought to the PDU sessions that joined it, as with a session of this MB-SMF:
 * TS 23.247 V19.3.0 clause 7.2.6 for the QoS, the area and the MSK, and clauses 7.2.5.2 and 7.2.5.3 for the activity */
static void test_the_pdu_sessions_follow_the_mb_smf(void)
{
    smf_sess_t *sess = new_pdu_session("imsi-001010000000012");
    sent_request_t *request = join_up_to_the_subscription(sess, 0xabcd0b, SEARCH_RESULT("ABCD0B"));
    smf_mbs_sess_t *copy = NULL;
    smf_mbs_assoc_t *assoc = NULL;
    char path[128];

    sess->pfcp_node = ogs_list_first(&ogs_pfcp_self()->pfcp_peer_list);
    sess->up_cnx_state = OpenAPI_up_cnx_state_DEACTIVATED;
    CHECK(smf_mbs_individual_delivery_configure("true", NULL, NULL));
    CHECK(receive_request("POST", "/nnrf-nfm/v1/nf-status-notify", "{\"event\":\"NF_REGISTERED\",\"nfInstanceUri\":"
                "\"http://127.0.0.10:7777/nnrf-nfm/v1/nf-instances/" AMF_ID "\",\"nfProfile\":" AMF "}", NULL) ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    notify_path(request, path, sizeof(path));
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, THE_SUBSCRIPTION, CONTEXT("ABCD0B"));
    copy = copy_of("ABCD0B");
    ogs_assert(copy);
    assoc = smf_mbs_assoc_find(sess, copy);
    CHECK(assoc && !assoc->active && num_of_flows(sess, copy) == 1);
    if (!assoc)
        return;

    CHECK(notify(path, "\"eventType\":\"STATUS_INFO\",\"statusInfo\":\"ACTIVE\"") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(assoc->active);
    CHECK(notify(path, "\"eventType\":\"STATUS_INFO\",\"statusInfo\":\"INACTIVE\"") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(!assoc->active);

    CHECK(notify(path, "\"eventType\":\"QOS_INFO\",\"qosInfo\":{\"qosFlowsAddModRequestList\":[{\"qfi\":4,"
                "\"qosFlowProfile\":{\"5qi\":9}}]}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(num_of_flows(sess, copy) == 2);

    /* "the SMF updates the subscription with the new MBS Service Area as area of interest" */
    forget_sent();
    CHECK(notify(path, "\"eventType\":\"SERVICE_AREA_INFO\",\"mbsServiceArea\":" AREA("000009")) ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    request = find_sent("POST", "/namf-evts/v1/subscriptions");
    CHECK(request && strstr(request->body, "000009"));

    forget_sent();
    CHECK(notify(path, "\"eventType\":\"SECURITY_INFO\",\"mbsSecurityContext\":{\"keyList\":{\"a\":{\"keyDomainId\":\"AQEB\","
                "\"mskId\":\"AQEBAQ==\",\"msk\":\"AQEBAQEBAQEBAQEBAQEBAQ==\"}}}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(find_sent("POST", "/n1-n2-messages") != NULL);

    CHECK(notify(path, "\"eventType\":\"MULT_TRANS_ADD_CHANGE\",\"multicastTransAddInfo\":{\"llSsm\":"
                LL_SSM("232.0.0.8") ",\"cTeid\":301}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(with_another_ssm == copy && copy->upf->c_teid == 301);

    end(sess);
    CHECK(smf_mbs_individual_delivery_configure(NULL, NULL, NULL));
}

/* A PDU SESSION ESTABLISHMENT REQUEST that joins (TS 24.501 V19.8.0 clause 6.4.1.2) waits for the context as well */
static void test_join_with_the_establishment(void)
{
    /* the integrity protection maximum data rate, the type IPv4, and a Requested MBS container that joins ABCD0C */
    static const uint8_t message[] = {
        0x2e, 1, 7, 0xc1, 0xff, 0xff, 0x91, 0x70, 0x00, 0x08, 0x05, 6, 0xab, 0xcd, 0x0c, 0x00, 0xf1, 0x10 };
    smf_sess_t *sess = new_pdu_session("imsi-001010000000013");
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, OGS_NAS_HEADROOM + sizeof(message));
    sent_request_t *request = NULL;

    sess->sm.state = (ogs_fsm_handler_t)smf_gsm_state_initial;
    ogs_pkbuf_reserve(pkbuf, OGS_NAS_HEADROOM);
    ogs_pkbuf_put_data(pkbuf, message, sizeof(message));
    forget_sent();
    nas_5gs_send_to_gsm(sess, ogs_sbi_stream_find_by_id(new_stream()), pkbuf);
    run_queue();
    request = find_sent("GET", DISCOVERY);
    CHECK(request && strstr(request->uri, "MB_SMF") && strstr(request->uri, "ABCD0C") && num_of_sent == 1);
    if (!request)
        return;
    answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, SEARCH_RESULT("ABCD0C"));
    request = find_sent("POST", SUBSCRIPTIONS);
    CHECK(request && !sess->nas.requested_mbs_container.length);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, THE_SUBSCRIPTION, CONTEXT("ABCD0C"));
    /* the establishment goes on, and the join finds the MBS session */
    CHECK(sess->nas.requested_mbs_container.length == 8 && copy_of("ABCD0C") != NULL);
    end(sess);
}

/* A UE that names the session by its source specific IP multicast address: the SMF learns its TMGI */
static void test_join_by_ssm(void)
{
#define SSM "{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"192.0.2.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}"
    smf_sess_t *sess = new_pdu_session("imsi-001010000000009");
    sent_request_t *request = NULL;
    char result[2048], *id = NULL;
    const char *search = SEARCH_RESULT("ABCD08");

    forget_sent();
    CHECK(nas_request(sess, JOIN, 0, true) == 0);
    request = find_sent("GET", DISCOVERY);
    CHECK(request && strstr(request->uri, "232.1.1.1"));
    id = strstr(search, TMGI("ABCD08"));
    ogs_assert(id);
    ogs_snprintf(result, sizeof(result), "%.*s" SSM "%s", (int)(id - search), search, id + strlen(TMGI("ABCD08")));
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, result);
    request = find_sent("POST", SUBSCRIPTIONS);
    CHECK(request && strstr(request->body, "232.1.1.1"));
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, THE_SUBSCRIPTION, "{\"subscription\":{\"nfcInstanceId\":\"x\","
                "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"ABCD08\"," PLMN "},\"ssm\":{\"sourceIpAddr\":{"
                "\"ipv4Addr\":\"192.0.2.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}},\"eventList\":[{\"eventType\":"
                "\"QOS_INFO\"}],\"notifyUri\":\"http://127.0.0.4:7777/x\"},\"mbsContextInfo\":{\"anyUeInd\":true}}");
    CHECK(join_decision() == DECISION_ACCEPTED);
    CHECK(copy_of("ABCD08") && copy_of("ABCD08")->ssm && smf_mbs_sess_num_joined_ues(copy_of("ABCD08")) == 1);
    end(sess);
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    ogs_sbi_nf_instance_build_default(ogs_sbi_self()->nf_instance);
    test_join_of_a_session_of_another_mb_smf();
    test_release_at_the_mb_smf();
    test_joins_that_find_no_context();
    test_a_join_sent_again_while_it_waits();
    test_the_mb_smf_redirects();
    test_the_subscription_is_renewed();
    test_location_dependent_session();
    test_context_without_a_valid_area();
    test_the_smf_asks_for_the_delivery_to_a_upf();
    test_the_tunnels_of_the_upfs_go_to_the_mb_smf();
    test_the_pdu_sessions_follow_the_mb_smf();
    test_join_with_the_establishment();
    test_join_by_ssm();

    printf("smf-mbs-copy: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
