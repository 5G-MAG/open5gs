/*
 * Unit test of the exchanges of the IPTV service of the PCF with the UDR that no SM policy association waits for
 * (src/pcf/iptv-sbi.c): the subscription to the changes that is asked again after a failure, and the IPTV configurations that are
 * fetched again for a session that was established while there was no subscription. The test drives the event loop of the PCF
 * (pcf_state_operational) with the answers of a UDR that it plays, and sees the requests that leave, the waits that start and
 * what the SMF is told.
 * Cases of board 84: 7f3fde23f542 and 0687bfce040f. Runs on its own with `meson test pcf-iptv-refresh`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "iptv.h"
#include "iptv-sbi.h"
#include "pcf-sm.h"
#include "nudr-build.h"
#include "nudr-handler.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_INT(expected, actual) do { \
    long e_ = (long)(expected), a_ = (long)(actual); \
    checks++; \
    if (e_ != a_) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected %ld got %ld\n", __FILE__, __LINE__, e_, a_); \
    } \
} while (0)

#define CHECK_STR(expected, actual) do { \
    const char *a_ = (actual); \
    checks++; \
    if (!a_ || strcmp((expected), a_) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", \
                __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
} while (0)

/* ---- the UDR, the timers and the SMF that the test plays ----------------------------------------------------------------- */

#define MAX_SENT 32
static struct {
    ogs_sbi_xact_t *xact;
    char method[16];
    char component0[64];
    char component1[64];
    char supis[128];
} sent[MAX_SENT];
static int num_sent;

/* what leaves for the UDR is recorded, nothing is sent */
int __wrap_ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact)
{
    const char *supis;

    ogs_assert(num_sent < MAX_SENT);
    sent[num_sent].xact = xact;
    snprintf(sent[num_sent].method, sizeof(sent[num_sent].method), "%s", xact->request->h.method);
    snprintf(sent[num_sent].component0, sizeof(sent[num_sent].component0), "%s", xact->request->h.resource.component[0]);
    snprintf(sent[num_sent].component1, sizeof(sent[num_sent].component1), "%s",
            xact->request->h.resource.component[1] ? xact->request->h.resource.component[1] : "");
    supis = ogs_sbi_header_get(xact->request->http.params, "supis");
    snprintf(sent[num_sent].supis, sizeof(sent[num_sent].supis), "%s", supis ? supis : "");
    num_sent++;
    return OGS_OK;
}

static int timers_added, timers_deleted, waits_started;
static long last_wait_seconds;
static ogs_pool_id_t last_timer_ex;

ogs_timer_t *__wrap_ogs_timer_add(ogs_timer_mgr_t *manager, void (*cb)(void *data), void *data)
{
    ogs_timer_t *timer = calloc(1, sizeof(*timer));

    timer->cb = cb;
    timer->data = data;
    last_timer_ex = OGS_POINTER_TO_UINT(data);
    timers_added++;
    return timer;
}

void __wrap_ogs_timer_start_debug(ogs_timer_t *timer, ogs_time_t duration, const char *file_line)
{
    waits_started++;
    last_wait_seconds = (long)(duration / ogs_time_from_sec(1));
}

void __wrap_ogs_timer_delete_debug(ogs_timer_t *timer, const char *file_line)
{
    timers_deleted++;
    free(timer);
}

#define MAX_TOLD 8
static char *told[MAX_TOLD];
static int num_told;

/* what the SMF is told leaves as a POST: the body is kept */
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data)
{
    ogs_assert(num_told < MAX_TOLD);
    told[num_told++] = ogs_strdup(request->http.content ? request->http.content : "");
    return true;
}

static void *stream_stub = (void *)0x1000;

ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream)
{
    return 7;
}

ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream)
{
    return ogs_sbi_server_first();
}

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    return stream_stub;
}

/* the answer of the UDR to the query of the establishment reaches the handler of the session */
static int establishment_answers;
static int establishment_status;
bool __wrap_pcf_nudr_dr_handle_query_iptv_config(pcf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    establishment_answers++;
    establishment_status = recvmsg->res_status;
    return true;
}

/* The answer of the UDR to a request that left (sent[i]); the body is the text of the list that answers a query */
static void answer(int i, int status, const char *uri, const char *body, const char *location)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();
    pcf_event_t *e = pcf_event_new(OGS_EVENT_SBI_CLIENT);
    ogs_fsm_t fsm;

    ogs_assert(response);
    ogs_assert(e);
    response->status = status;
    response->h.uri = ogs_strdup(uri);
    response->h.method = ogs_strdup(sent[i].method);
    if (body) {
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
        response->http.content = ogs_strdup(body);
        response->http.content_length = strlen(body);
    }
    if (location)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_LOCATION, location);
    e->h.sbi.response = response;
    e->h.sbi.data = OGS_UINT_TO_POINTER(sent[i].xact->id);
    memset(&fsm, 0, sizeof(fsm));
    pcf_state_operational(&fsm, e);
    ogs_event_free(e);
}

#define SUBS_URI "http://127.0.0.20:7777/nudr-dr/v1/application-data/subs-to-notify"
#define QUERY_URI "http://127.0.0.20:7777/nudr-dr/v1/application-data/iptvConfigData?supis=imsi-001010000000001"
#define SUBS_LOCATION "http://127.0.0.20:7777/nudr-dr/v1/application-data/subs-to-notify/1"

#define CHANNEL(group, status) "\"a\":{\"multicastV4Addr\":\"" group "\",\"accStatus\":\"" status "\"}"
#define CONFIG(res, entries) \
    "[{\"supi\":\"imsi-001010000000001\",\"afAppId\":\"iptv\",\"resUri\":\"" res "\",\"suppFeat\":\"0\",\"multiAccCtrls\":{" entries "}}]"
#define RES_C1 "http://udr.example/nudr-dr/v1/application-data/iptvConfigData/c1"

static OpenAPI_list_t *configs_from(const char *json)
{
    cJSON *array = cJSON_Parse(json), *item = NULL;
    OpenAPI_list_t *list = OpenAPI_list_create();

    cJSON_ArrayForEach(item, array) {
        OpenAPI_iptv_config_data_t *data = OpenAPI_iptv_config_data_parseFromJSON(item);

        ogs_assert(data);
        OpenAPI_list_add(list, data);
    }
    cJSON_Delete(array);
    return list;
}

static void configs_free(OpenAPI_list_t *list)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(list, node)
        OpenAPI_iptv_config_data_free(node->data);
    OpenAPI_list_free(list);
}

/*
 * An SM policy association that was established while the UDR gave no subscription: its rules are those of the configuration c1 (the
 * channel 232.1.1.1 is allowed), and no subscription covers it.
 */
static pcf_sess_t *unwatched_session(int psi)
{
    pcf_ue_sm_t *ue = pcf_ue_sm_find_by_supi("imsi-001010000000001");
    pcf_sess_t *sess = NULL;
    OpenAPI_list_t *configs = configs_from(CONFIG(RES_C1, CHANNEL("232.1.1.1", "FULLY_ALLOWED")));
    OpenAPI_sm_policy_decision_t decision;
    OpenAPI_list_t *pcc_rules = OpenAPI_list_create(), *triggers = OpenAPI_list_create();
    OpenAPI_lnode_t *node = NULL;

    if (!ue)
        ue = pcf_ue_sm_add("imsi-001010000000001");
    ogs_assert(ue);
    sess = pcf_sess_add(ue, psi);
    ogs_assert(sess);
    sess->dnn = ogs_strdup("iptv");
    sess->s_nssai.sst = 1;
    sess->s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    sess->sm_policy_id = ogs_strdup("sp-1");
    sess->notification_uri = ogs_strdup("http://smf.example/notify");
    sess->nsmf.client = (ogs_sbi_client_t *)0x2000;
    ogs_assert(pcf_iptv_is_wanted(sess));

    pcf_iptv_sess_add_configs(sess, configs);
    configs_free(configs);
    pcf_iptv_sess_make_rules(sess);
    memset(&decision, 0, sizeof(decision));
    pcf_iptv_sess_to_decision(sess, pcc_rules, &decision, triggers);
    OpenAPI_list_for_each(pcc_rules, node) {
        OpenAPI_map_t *map = node->data;

        if (map->value)
            ogs_sbi_free_pcc_rule(map->value);
        ogs_free(map);
    }
    OpenAPI_list_free(pcc_rules);
    OpenAPI_list_free(triggers);
    ogs_sbi_decision_free_traffic_control(&decision);
    return sess;
}

static void forget_session(pcf_sess_t *sess)
{
    sess->nsmf.client = NULL;
    pcf_sess_remove(sess);
}

static void reset_records(void)
{
    int i;

    num_sent = 0;
    for (i = 0; i < num_told; i++)
        ogs_free(told[i]);
    num_told = 0;
}

/*
 * TS 29.512 V19.7.0 clause C.3.6.1: “If the "WWC" feature is supported by the SMF and PCF as defined in clause 5.8, when the PCF fetches the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15] applicable for a SUPI or Internal Group Id during the PDU session establishment or receives the notification of the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15] applicable for a SUPI(s) and/or Internal Group Id(s) and/or DNN/S-NSSAI combination(s) during the PDU session modification, the PCF authorizes the Multicast Access Control information.”
 * TS 29.512 V19.7.0 clause C.3.3.2: “If the PCF fetches the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15], for each impacted PDU session, the PCF shall authorize a PCC rule as defined in Annex C.3.6.1 and provision it to the SMF in the HTTP POST message.”
 * The PCF receives the notifications of the UDR only when its subscription exists, so a subscription that the UDR refused is asked for
 * again, after a wait that grows; with the subscription made, the configurations of the sessions that were fetched without it are
 * fetched again, and the rules that result go to the SMF when they are not the ones the session has.
 */
static void test_subscription_asked_again_7f3fde23f542_0687bfce040f(void)
{
    pcf_sess_t *sess = unwatched_session(5);

    reset_records();
    CHECK(!sess->iptv.watched);
    CHECK(pcf_iptv_sess_waits_for_subscription(sess));

    /* the association was established when the UDR refused the subscription: the PCF asks again after a wait */
    CHECK(pcf_iptv_subs_begin());
    pcf_iptv_subs_failed();
    pcf_iptv_sbi_subs_failed();
    CHECK_INT(1, timers_added);
    CHECK_INT(1, waits_started);
    CHECK_INT(PCF_IPTV_SUBS_RETRY_FIRST_SECONDS, last_wait_seconds);

    /* the wait is over: the POST of the subscription goes to the UDR */
    pcf_iptv_ex_handle_retry(last_timer_ex);
    CHECK_INT(1, num_sent);
    CHECK_STR("POST", sent[0].method);
    CHECK_STR("application-data", sent[0].component0);
    CHECK_STR("subs-to-notify", sent[0].component1);

    /* refused again: the next wait is longer */
    answer(0, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, SUBS_URI, NULL, NULL);
    CHECK(!pcf_iptv_subs_is_active());
    CHECK_INT(2, waits_started);
    CHECK_INT(2 * PCF_IPTV_SUBS_RETRY_FIRST_SECONDS, last_wait_seconds);
    CHECK_INT(1, timers_added);

    pcf_iptv_ex_handle_retry(last_timer_ex);
    CHECK_INT(2, num_sent);
    CHECK_STR("POST", sent[1].method);

    /* the UDR creates it: the session whose configurations no subscription covered is queried again, with the query of the SUPI */
    answer(1, OGS_SBI_HTTP_STATUS_CREATED, SUBS_URI, NULL, SUBS_LOCATION);
    CHECK(pcf_iptv_subs_is_active());
    CHECK_INT(1, timers_deleted);
    CHECK_INT(3, num_sent);
    CHECK_STR("GET", sent[2].method);
    CHECK_STR("iptvConfigData", sent[2].component1);
    CHECK_STR("imsi-001010000000001", sent[2].supis);
    CHECK(sess->iptv.refreshing);
    CHECK(!pcf_iptv_sess_needs_refresh(sess));

    /* a change that the UDR notifies while the answer is awaited is kept, and goes over what the answer returns */
    {
        cJSON *json = cJSON_Parse("{\"resUri\":\"http://udr.example/nudr-dr/v1/application-data/iptvConfigData/c9\",\"iptvConfigData\":"
                "{\"supi\":\"imsi-001010000000001\",\"afAppId\":\"iptv\",\"multiAccCtrls\":{" CHANNEL("232.9.9.9", "FULLY_ALLOWED") "}}}");
        OpenAPI_application_data_change_notif_t *notif = OpenAPI_application_data_change_notif_parseFromJSON(json);
        pcf_iptv_rules_t old;

        cJSON_Delete(json);
        CHECK(notif != NULL);
        CHECK(!pcf_iptv_sess_change(sess, notif, &old));
        OpenAPI_application_data_change_notif_free(notif);
        CHECK_INT(0, num_told);
    }

    /* the UDR now holds 232.1.1.1 as not allowed, and 232.2.2.2 as allowed: the session gets the rules of that, and of the change */
    answer(2, OGS_SBI_HTTP_STATUS_OK, QUERY_URI,
            "[{\"supi\":\"imsi-001010000000001\",\"afAppId\":\"iptv\",\"resUri\":\"" RES_C1 "\",\"multiAccCtrls\":{"
            CHANNEL("232.1.1.1", "NO_ALLOWED") ",\"b\":{\"multicastV4Addr\":\"232.2.2.2\",\"accStatus\":\"FULLY_ALLOWED\"}}}]", NULL);
    CHECK(!sess->iptv.refreshing);
    CHECK(sess->iptv.watched);
    CHECK_INT(1, num_told);
    if (num_told) {
        CHECK(strstr(told[0], "232.1.1.1") != NULL);
        CHECK(strstr(told[0], "232.2.2.2") != NULL);
        CHECK(strstr(told[0], "232.9.9.9") != NULL);
        CHECK(strstr(told[0], "NOT_ALLOWED") != NULL);
    }
    {
        bool allowed = false;

        CHECK(pcf_iptv_rules_find(&sess->iptv.rules, NULL, "232.1.1.1", &allowed) && !allowed);
        CHECK(pcf_iptv_rules_find(&sess->iptv.rules, NULL, "232.2.2.2", &allowed) && allowed);
        CHECK(pcf_iptv_rules_find(&sess->iptv.rules, NULL, "232.9.9.9", &allowed) && allowed);
    }

    /* a session that the subscription covers is not queried again when the subscription is confirmed once more */
    reset_records();
    pcf_iptv_sbi_subs_done();
    CHECK_INT(0, num_sent);

    /* a new association finds the subscription active: no wait is left and nothing is asked */
    CHECK(!pcf_iptv_subs_begin());
    forget_session(sess);
    reset_records();
}

/*
 * TS 29.512 V19.7.0 clause C.3.6.1: “If the "WWC" feature is supported by the SMF and PCF as defined in clause 5.8, when the PCF fetches the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15] applicable for a SUPI or Internal Group Id during the PDU session establishment or receives the notification of the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15] applicable for a SUPI(s) and/or Internal Group Id(s) and/or DNN/S-NSSAI combination(s) during the PDU session modification, the PCF authorizes the Multicast Access Control information.”
 * A fetch of the configurations that the UDR does not answer leaves the rules of the session as they are, and is made again after a wait.
 * When the UDR holds no data any more (404) the session has no rules, and the SMF is told that the rules are removed.
 */
static void test_refresh_failed_and_empty_0687bfce040f(void)
{
    pcf_sess_t *sess = NULL;
    bool allowed = false;

    /* the subscription is active (the test before made it): a session established without it, say before, is queried */
    reset_records();
    sess = unwatched_session(6);
    pcf_iptv_sbi_subs_done();
    CHECK_INT(1, num_sent);
    CHECK_STR("GET", sent[0].method);

    /* the UDR answers an error: the rules stay, the PCF asks again after a wait, and the SMF is told nothing */
    waits_started = 0;
    answer(0, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, QUERY_URI, NULL, NULL);
    CHECK_INT(0, num_told);
    CHECK(!sess->iptv.refreshing);
    CHECK(!sess->iptv.watched);
    CHECK(pcf_iptv_rules_find(&sess->iptv.rules, NULL, "232.1.1.1", &allowed) && allowed);
    CHECK_INT(1, waits_started);
    CHECK_INT(PCF_IPTV_SUBS_RETRY_FIRST_SECONDS, last_wait_seconds);

    /* the wait is over: asked again; the UDR has no configuration for the user */
    pcf_iptv_ex_handle_retry(last_timer_ex);
    CHECK_INT(2, num_sent);
    CHECK_STR("GET", sent[1].method);
    answer(1, OGS_SBI_HTTP_STATUS_NOT_FOUND, QUERY_URI, NULL, NULL);
    CHECK(sess->iptv.watched);
    CHECK_INT(0, sess->iptv.rules.num_of_rule);
    CHECK_INT(1, num_told);
    if (num_told)
        CHECK(strstr(told[0], "null") != NULL);
    forget_session(sess);
    reset_records();
}

/*
 * TS 29.512 V19.7.0 clause C.3.6.1: “If the "WWC" feature is supported by the SMF and PCF as defined in clause 5.8, when the PCF fetches the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15] applicable for a SUPI or Internal Group Id during the PDU session establishment or receives the notification of the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15] applicable for a SUPI(s) and/or Internal Group Id(s) and/or DNN/S-NSSAI combination(s) during the PDU session modification, the PCF authorizes the Multicast Access Control information.”
 * The answers of the UDR about the application data (the IPTV configurations and the subscription) reach the PCF whatever the request
 * was for: the one that the SM policy association waits for goes to its handler, with the stream of the association.
 */
static void test_answer_of_the_establishment_reaches_the_session_0687bfce040f(void)
{
    pcf_ue_sm_t *ue = pcf_ue_sm_find_by_supi("imsi-001010000000001");
    pcf_sess_t *sess = pcf_sess_add(ue, 7);
    ogs_sbi_xact_t *xact = NULL;
    ogs_sbi_response_t *response = ogs_sbi_response_new();
    pcf_event_t *e = pcf_event_new(OGS_EVENT_SBI_CLIENT);
    ogs_fsm_t fsm;

    ogs_assert(sess);
    sess->smpolicycontrol_features |= (1ULL << (OGS_SBI_NPCF_SMPOLICYCONTROL_WWC - 1));
    xact = ogs_sbi_xact_add(sess->id, &sess->sbi, OpenAPI_service_name_nudr_dr, NULL,
            (ogs_sbi_build_f)pcf_nudr_dr_build_query_iptv_config, sess, (void *)(intptr_t)PCF_IPTV_QUERY_SUPI);
    CHECK(xact != NULL);
    xact->assoc_stream_id = 7;

    response->status = OGS_SBI_HTTP_STATUS_OK;
    response->h.uri = ogs_strdup(QUERY_URI);
    response->h.method = ogs_strdup("GET");
    ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    response->http.content = ogs_strdup("[]");
    response->http.content_length = 2;
    e->h.sbi.response = response;
    e->h.sbi.data = OGS_UINT_TO_POINTER(xact->id);
    memset(&fsm, 0, sizeof(fsm));
    establishment_answers = 0;
    pcf_state_operational(&fsm, e);
    ogs_event_free(e);

    CHECK_INT(1, establishment_answers);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, establishment_status);
    pcf_sess_remove(sess);
}

/* A PDU session that is established now: the UDR gave the SM policy data and the PCF goes on with the IPTV service */
static pcf_sess_t *establishing_session(int psi)
{
    pcf_ue_sm_t *ue = pcf_ue_sm_find_by_supi("imsi-001010000000001");
    pcf_sess_t *sess = pcf_sess_add(ue, psi);
    OpenAPI_sm_policy_data_t data;
    ogs_sbi_message_t message;

    ogs_assert(sess);
    sess->dnn = ogs_strdup("iptv");
    sess->s_nssai.sst = 1;
    sess->s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    ogs_assert(pcf_iptv_is_wanted(sess));
    memset(&data, 0, sizeof(data));
    memset(&message, 0, sizeof(message));
    message.h.resource.component[3] = (char *)OGS_SBI_RESOURCE_NAME_SM_DATA;
    message.SmPolicyData = &data;
    CHECK(pcf_nudr_dr_handle_query_sm_data(sess, stream_stub, &message));
    return sess;
}

/*
 * TS 29.512 V19.7.0 clause C.3.6.1: “If the "WWC" feature is supported by the SMF and PCF as defined in clause 5.8, when the PCF fetches the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15] applicable for a SUPI or Internal Group Id during the PDU session establishment or receives the notification of the Multicast Access Control information from the UDR as defined in 3GPP TS 29.519 [15] applicable for a SUPI(s) and/or Internal Group Id(s) and/or DNN/S-NSSAI combination(s) during the PDU session modification, the PCF authorizes the Multicast Access Control information.”
 * An association asks the UDR for the subscription once. When the UDR refuses it the association goes on with the query of the
 * configurations, the PCF asks again after a wait, and the sessions that were established without the subscription are
 * fetched again when it is made.
 */
static void test_establishment_refused_and_made_7f3fde23f542_0687bfce040f(void)
{
    pcf_sess_t *a, *b;
    bool allowed = false;

    pcf_iptv_subs_final();
    reset_records();
    a = unwatched_session(8);

    /* the UDR refuses the subscription that the association asks for: the next request is the query, and a wait starts */
    waits_started = 0;
    b = establishing_session(9);
    CHECK_INT(1, num_sent);
    CHECK_STR("POST", sent[0].method);
    CHECK_STR("subs-to-notify", sent[0].component1);
    answer(0, OGS_SBI_HTTP_STATUS_FORBIDDEN, SUBS_URI, NULL, NULL);
    CHECK_INT(2, num_sent);
    CHECK_STR("GET", sent[1].method);
    CHECK_STR("imsi-001010000000001", sent[1].supis);
    CHECK_INT(1, waits_started);
    CHECK_INT(PCF_IPTV_SUBS_RETRY_FIRST_SECONDS, last_wait_seconds);
    CHECK(!b->iptv.watched || !pcf_iptv_subs_is_active());
    CHECK(!a->iptv.refreshing);

    /* the wait is over and the UDR creates it: the session that no subscription covered is queried again */
    pcf_iptv_ex_handle_retry(last_timer_ex);
    CHECK_INT(3, num_sent);
    CHECK_STR("POST", sent[2].method);
    answer(2, OGS_SBI_HTTP_STATUS_CREATED, SUBS_URI, NULL, SUBS_LOCATION);
    CHECK(pcf_iptv_subs_is_active());
    CHECK_INT(4, num_sent);
    CHECK_STR("GET", sent[3].method);
    CHECK(a->iptv.refreshing);
    CHECK(pcf_iptv_rules_find(&a->iptv.rules, NULL, "232.1.1.1", &allowed) && allowed);
    pcf_sess_remove(b);
    forget_session(a);

    /* the UDR creates the subscription that an association asks for: that association goes on with its query and the other one is queried again */
    pcf_iptv_subs_final();
    reset_records();
    a = unwatched_session(8);
    b = establishing_session(9);
    CHECK_INT(1, num_sent);
    answer(0, OGS_SBI_HTTP_STATUS_CREATED, SUBS_URI, NULL, SUBS_LOCATION);
    CHECK(pcf_iptv_subs_is_active());
    CHECK_INT(3, num_sent);
    CHECK(a->iptv.refreshing);
    CHECK(!b->iptv.refreshing);
    pcf_sess_remove(b);
    forget_session(a);
    reset_records();
}

int main(void)
{
    char dir[] = "/tmp/pcf-iptv-refresh-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "pcf-iptv-refresh", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/pcf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\npcf:\n  sbi:\n    server:\n      - address: 127.0.0.13\n        port: 7777\n"
          "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    if (ogs_app_parse_local_conf("pcf") != OGS_OK) {
        fprintf(stderr, "FAIL: the local configuration is not accepted\n");
        return 2;
    }
    ogs_local_conf()->time.message.duration = ogs_time_from_msec(10000);
    ogs_sbi_context_init(OpenAPI_nf_type_PCF);
    ogs_sbi_message_init(32, 32);
    pcf_context_init();
    if (ogs_sbi_context_parse_config("pcf", "nrf", "scp") != OGS_OK || pcf_context_parse_config() != OGS_OK) {
        fprintf(stderr, "FAIL: the PCF configuration is not accepted\n");
        return 2;
    }

    test_subscription_asked_again_7f3fde23f542_0687bfce040f();
    test_refresh_failed_and_empty_0687bfce040f();
    test_answer_of_the_establishment_reaches_the_session_0687bfce040f();
    test_establishment_refused_and_made_7f3fde23f542_0687bfce040f();

    reset_records();
    pcf_context_final();
    ogs_sbi_context_final();
    printf("pcf-iptv-refresh: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
