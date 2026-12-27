/*
 * Unit tests of the PDU session charging of 5G multicast services by the SMF (src/smf/pdu-chf.c): the Charging Data
 * Requests that the SMF sends to the CHF when a PDU session joins and leaves a multicast MBS session, their content, and
 * what the SMF does with the answers. The CHF of the tests builds and parses the requests and never sends them.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-pdu-chf`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "smf-sm.h"
#include "sbi-path.h"
#include "pdu-chf.h"
#include "mbs-join.h"
#include "mbs-indiv.h"
#include "metrics.h"

/* the SUPIs of the PDU sessions of the tests */
#define SUPI_91 "imsi-001011234567891"
#define SUPI_92 "imsi-001011234567892"
#define SUPI_93 "imsi-001011234567893"
#define SUPI_94 "imsi-001011234567894"
#define SUPI_95 "imsi-001011234567895"
#define SUPI_96 "imsi-001011234567896"
#define SUPI_97 "imsi-001011234567897"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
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

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n"
    "smf:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "        port: 7777\n"
    "  pfcp:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "    client:\n"
    "      upf:\n"
    "        - address: 127.0.0.7\n"
    "  gtpc:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  gtpu:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  session:\n"
    "    - subnet: 10.45.0.0/16\n"
    "      gateway: 10.45.0.1\n"
    "  dns:\n"
    "    - 8.8.8.8\n"
    "  info:\n"
    "    - s_nssai:\n"
    "        - sst: 1\n"
    "          sd: 1\n"
    "          dnn:\n"
    "            - internet\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 001\n"
    "            mnc: 01\n"
    "          tac: 1\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-pdu-chf-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-pdu-chf", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/smf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("smf") != OGS_OK) return OGS_ERROR;
    ogs_gtp_context_init(ogs_app()->pool.nf * OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    smf_context_init();
    if (ogs_gtp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_sbi_context_parse_config("smf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (smf_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

/* --- the CHF of the tests --- */

static struct {
    int sends;
    smf_pdu_chf_op_e op;
    char *component1;
    char *component2;
    cJSON *body;
} chf_test;

static bool chf_test_sender(smf_sess_t *sess, smf_pdu_chf_op_e op,
        ogs_sbi_request_t *(*build)(smf_sess_t *sess, void *data), void *data)
{
    ogs_sbi_request_t *request = build(sess, data);

    if (!request)
        return false;
    chf_test.sends++;
    chf_test.op = op;
    if (chf_test.component1) ogs_free(chf_test.component1);
    if (chf_test.component2) ogs_free(chf_test.component2);
    chf_test.component1 = request->h.resource.component[1] ? ogs_strdup(request->h.resource.component[1]) : NULL;
    chf_test.component2 = request->h.resource.component[2] ? ogs_strdup(request->h.resource.component[2]) : NULL;
    CHECK_STR("nchf-convergedcharging", request->h.service.name);
    CHECK_STR("chargingdata", request->h.resource.component[0]);
    if (chf_test.body)
        cJSON_Delete(chf_test.body);
    chf_test.body = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    ogs_sbi_request_free(request);
    return true;
}

static ogs_time_t clock_now;

static ogs_time_t test_clock(void)
{
    return clock_now;
}

static void answer(smf_sess_t *sess, smf_pdu_chf_op_e op, int status, const char *location, const char *body)
{
    ogs_sbi_message_t msg;
    cJSON *json = body ? cJSON_Parse(body) : NULL;

    memset(&msg, 0, sizeof(msg));
    msg.res_status = status;
    msg.http.location = (char *)location;
    if (json) {
        msg.ChargingDataResponse = OpenAPI_charging_data_response_parseFromJSON(json);
        cJSON_Delete(json);
    }
    smf_pdu_chf_handle_response(sess, SMF_PDU_CHF_XACT_FLAG | (int)op, &msg);
    if (msg.ChargingDataResponse)
        OpenAPI_charging_data_response_free(msg.ChargingDataResponse);
}

#define LOC "http://chf.example:7790/nchf-convergedcharging/v3/chargingdata/42"
#define RSP "{\"invocationTimeStamp\":\"2026-12-01T10:00:00Z\",\"invocationSequenceNumber\":1,\"supportedFeatures\":\"400000\"}"

static cJSON *jobj(cJSON *object, const char *key)
{
    return object ? cJSON_GetObjectItemCaseSensitive(object, key) : NULL;
}

static const char *jstr(cJSON *object, const char *key)
{
    cJSON *item = jobj(object, key);

    return item ? item->valuestring : NULL;
}

static cJSON *pdu_information(void)
{
    return jobj(jobj(chf_test.body, "pDUSessionChargingInformation"), "pduSessionInformation");
}

static cJSON *multicast_ids(void)
{
    return jobj(jobj(pdu_information(), "5GMulticastService"), "mBSSessionIdList");
}

static cJSON *first_container(void)
{
    return cJSON_GetArrayItem(jobj(cJSON_GetArrayItem(jobj(chf_test.body, "multipleUnitUsage"), 0), "usedUnitContainer"), 0);
}

static const char *trigger_of(cJSON *object)
{
    return jstr(cJSON_GetArrayItem(jobj(object, "triggers"), 0), "triggerType");
}

static smf_sess_t *make_sess(const char *supi, uint8_t psi)
{
    smf_ue_t *smf_ue = smf_ue_add_by_supi((char *)supi);
    smf_sess_t *sess;

    CHECK(smf_ue != NULL);
    if (!smf_ue)
        return NULL;
    sess = smf_sess_add_by_psi(smf_ue, psi);
    CHECK(sess != NULL);
    if (sess)
        sess->session.name = ogs_strdup("internet");
    return sess;
}

static smf_mbs_sess_t *make_mbs_sess(void)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    smf_mbs_sess_t *mbs_sess;

    ogs_free(expiration);
    CHECK(tmgi != NULL);
    if (!tmgi)
        return NULL;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "MULTICAST", NULL, NULL, false, NULL);
    CHECK(mbs_sess != NULL);
    return mbs_sess;
}

/* Cases ba53b877ac93 and the PDU session information of 4c1e3b99d8ba, b3831b684e47: the SMF that is configured for it
 * charges the PDU session of a multicast service. Without the configuration it sends nothing.
 * TS 32.255 V19.7.0 clause 5.1.2: "- The SMF may support PDU session charging of 5G multicast services."
 * TS 32.291 V19.7.0 Table 6.1.6.2.2.8-1: "5GMulticastService | 5GMulticastService | OC | 0..1 | 5G Multicast service information, if present, the 5G MBS service is used. | 5MBS_CH"
 * TS 32.291 V19.7.0 Table 6.1.6.2.2.24-1: "mBSSessionIdList | array(MbsSessionId) | M | 1..N | List of MBS session identifier (TMGI and/or SSM, and NID for an SNPN). | 5MBS_CH" */
static void test_ba53b877ac93_4c1e3b99d8ba_b3831b684e47_the_pdu_session_of_a_multicast_service_is_charged(void)
{
    smf_sess_t *sess = make_sess(SUPI_91, 5);
    smf_mbs_sess_t *mbs1 = make_mbs_sess();
    cJSON *ids, *info;

    if (!sess || !mbs1) return;
    smf_pdu_chf_set_sender(chf_test_sender);
    smf_pdu_chf_set_clock(test_clock);

    /* not configured: nothing */
    CHECK(!smf_pdu_chf_enabled());
    smf_pdu_chf_joined(sess, mbs1);
    CHECK(chf_test.sends == 0 && !smf_pdu_chf_active(sess) && smf_pdu_chf_pending(sess) == SMF_PDU_CHF_OP_NONE);
    smf_pdu_chf_left(sess, mbs1);

    /* the values that are not acceptable */
    CHECK(!smf_pdu_chf_configure(NULL, NULL, "7"));
    CHECK(!smf_pdu_chf_configure("dns", NULL, "7"));
    CHECK(!smf_pdu_chf_configure("nrf,local", "http://127.0.0.1:7790", "7"));
    CHECK(!smf_pdu_chf_configure("local", NULL, "7"));
    CHECK(!smf_pdu_chf_configure("local", "ftp://127.0.0.1", "7"));
    CHECK(!smf_pdu_chf_configure("nrf", NULL, NULL));
    CHECK(!smf_pdu_chf_configure("nrf", NULL, "0"));
    CHECK(!smf_pdu_chf_configure("nrf", NULL, "7x"));
    CHECK(!smf_pdu_chf_configure("nrf", NULL, "4294967296"));
    CHECK(!smf_pdu_chf_enabled());
    CHECK(smf_pdu_chf_configure("local", "http://127.0.0.1:7790", "4294967295"));
    CHECK(smf_pdu_chf_configure("nrf", NULL, "7"));
    CHECK(smf_pdu_chf_enabled());

    /* the first join opens the charging session: Charging Data Request [Initial] */
    clock_now = 1000 * OGS_USEC_PER_SEC;
    smf_pdu_chf_joined(sess, mbs1);
    CHECK(chf_test.sends == 1 && chf_test.op == SMF_PDU_CHF_OP_CREATE);
    CHECK(smf_pdu_chf_pending(sess) == SMF_PDU_CHF_OP_CREATE && !smf_pdu_chf_active(sess));
    CHECK(chf_test.component1 == NULL && chf_test.component2 == NULL);
    CHECK_STR(SUPI_91, jstr(chf_test.body, "subscriberIdentifier"));
    CHECK_STR("SMF", jstr(jobj(chf_test.body, "nfConsumerIdentification"), "nodeFunctionality"));
    CHECK(jobj(chf_test.body, "chargingId") && jobj(chf_test.body, "chargingId")->valueint == (int)sess->charging.id);
    CHECK(jobj(chf_test.body, "invocationSequenceNumber") && jobj(chf_test.body, "invocationSequenceNumber")->valueint == 1);
    CHECK_STR("400000", jstr(chf_test.body, "supportedFeatures"));
    CHECK(jobj(chf_test.body, "multipleUnitUsage") == NULL);
    info = pdu_information();
    CHECK(info && jobj(info, "pduSessionID") && jobj(info, "pduSessionID")->valueint == 5);
    CHECK_STR("internet", jstr(info, "dnnId"));
    ids = multicast_ids();
    CHECK(cJSON_GetArraySize(ids) == 1);
    CHECK(jobj(cJSON_GetArrayItem(ids, 0), "tmgi") != NULL);

    /* the CHF accepts: the charging session is open */
    answer(sess, SMF_PDU_CHF_OP_CREATE, 201, LOC, RSP);
    CHECK(smf_pdu_chf_active(sess) && smf_pdu_chf_pending(sess) == SMF_PDU_CHF_OP_NONE);
    CHECK(chf_test.sends == 1);

    smf_pdu_chf_sess_release(sess);
    CHECK(!smf_pdu_chf_active(sess));
    smf_mbs_sess_release(mbs1);
    smf_pdu_chf_set_sender(NULL);
}

/* Cases 88340ba68a83, 7ee794cdb9f0, 557bace4e8ee, e8e62f2f9b59, d59c72bc722a: a join is reported with the trigger of the join
 * and the sessions joined; a leave with the trigger of the leave and the time from the join to the leave of that session,
 * with the MBS session and the delivery method (shared until the UPF takes the individual delivery, see the test of the
 * change of the method).
 * TS 32.255 V19.7.0 clause 5.1.3: "- UE joining multicast MBS session."
 * TS 32.255 V19.7.0 clause 5.1.3: "- UE leaving multicast MBS session."
 * TS 32.255 V19.7.0 clause 5.1.3: "- The duration of time from UE joining to UE leaving multicast MBS session;"
 * TS 32.255 V19.7.0 clause 5.2.2.24.2: "11ch-a. The SMF sends Charging Data Request [Update] to CHF, with the trigger “Join Multicast MBS session”."
 * TS 32.255 V19.7.0 clause 5.2.2.24.4: "3ch-a. The SMF sends Charging Data Request [Update] to the CHF with the trigger “Leave multicast MBS session”."
 * TS 32.291 V19.7.0 Table 6.1.6.2.2.9-1: "mBSSessionID | MbsSessionId | OC | 0..1 | MBS session identifier (TMGI and/or SSM, and NID for an SNPN). | 5MBS_CH"
 * TS 32.291 V19.7.0 Table 6.1.6.2.2.9-1: "mBSDeliveryMethod | MbsDeliveryMethod | OC | 0..1 | MBS Delivery Method. | 5MBS_CH" */
static void test_88340ba68a83_7ee794cdb9f0_557bace4e8ee_the_join_and_the_leave_are_reported(void)
{
    smf_sess_t *sess = make_sess(SUPI_92, 6);
    smf_mbs_sess_t *mbs1 = make_mbs_sess(), *mbs2 = make_mbs_sess();
    cJSON *container, *information;

    if (!sess || !mbs1 || !mbs2) return;
    smf_pdu_chf_set_sender(chf_test_sender);
    smf_pdu_chf_set_clock(test_clock);
    CHECK(smf_pdu_chf_configure("nrf", NULL, "7"));

    clock_now = 1000 * OGS_USEC_PER_SEC;
    chf_test.sends = 0;
    smf_pdu_chf_joined(sess, mbs1);
    CHECK(chf_test.sends == 1 && chf_test.op == SMF_PDU_CHF_OP_CREATE);
    /* a join while the Initial is in flight waits for its answer */
    clock_now = 1010 * OGS_USEC_PER_SEC;
    smf_pdu_chf_joined(sess, mbs2);
    CHECK(chf_test.sends == 1);
    answer(sess, SMF_PDU_CHF_OP_CREATE, 201, LOC, RSP);
    CHECK(chf_test.sends == 2 && chf_test.op == SMF_PDU_CHF_OP_UPDATE);
    CHECK_STR("42", chf_test.component1);
    CHECK_STR("update", chf_test.component2);
    CHECK(jobj(chf_test.body, "invocationSequenceNumber") && jobj(chf_test.body, "invocationSequenceNumber")->valueint == 2);
    CHECK_STR("JOIN_MULTICAST", trigger_of(chf_test.body));
    CHECK(cJSON_GetArraySize(multicast_ids()) == 2);
    CHECK(jobj(chf_test.body, "multipleUnitUsage") == NULL);
    answer(sess, SMF_PDU_CHF_OP_UPDATE, 200, NULL, "{\"invocationTimeStamp\":\"2026-12-01T10:00:01Z\",\"invocationSequenceNumber\":2}");
    CHECK(smf_pdu_chf_pending(sess) == SMF_PDU_CHF_OP_NONE);

    /* the first MBS session is left after 90 seconds */
    clock_now = 1090 * OGS_USEC_PER_SEC;
    smf_pdu_chf_left(sess, mbs1);
    CHECK(chf_test.sends == 3 && chf_test.op == SMF_PDU_CHF_OP_UPDATE);
    CHECK_STR("LEAVE_MULTICAST", trigger_of(chf_test.body));
    CHECK(jobj(cJSON_GetArrayItem(jobj(chf_test.body, "multipleUnitUsage"), 0), "ratingGroup") &&
            jobj(cJSON_GetArrayItem(jobj(chf_test.body, "multipleUnitUsage"), 0), "ratingGroup")->valueint == 7);
    container = first_container();
    CHECK(container && jobj(container, "time") && jobj(container, "time")->valueint == 90);
    CHECK(container && jobj(container, "localSequenceNumber") != NULL);
    CHECK_STR("LEAVE_MULTICAST", trigger_of(container));
    information = jobj(container, "pDUContainerInformation");
    CHECK(jobj(jobj(information, "mBSSessionID"), "tmgi") != NULL);
    CHECK_STR("SHARED", jstr(information, "mBSDeliveryMethod"));
    /* the sessions that are still joined: the second only */
    CHECK(cJSON_GetArraySize(multicast_ids()) == 1);
    answer(sess, SMF_PDU_CHF_OP_UPDATE, 200, NULL, "{\"invocationTimeStamp\":\"2026-12-01T10:00:02Z\",\"invocationSequenceNumber\":3}");

    /* a leave of a session that was not joined is nothing to report */
    smf_pdu_chf_left(sess, mbs1);
    CHECK(chf_test.sends == 3);

    smf_pdu_chf_sess_release(sess);
    smf_mbs_sess_release(mbs1);
    smf_mbs_sess_release(mbs2);
    smf_pdu_chf_set_sender(NULL);
}

/* Case 9e748a71ea24: the time with each delivery method is counted apart: a change of the method closes the time of the
 * previous one.
 * TS 32.255 V19.7.0 clause 5.1.3: "- The duration of time using 5GC shared MBS traffic delivery method, and/or the duration of time using 5GC individual MBS traffic delivery method;"
 * TS 32.255 V19.7.0 clause 6.2.1.3: "MBS Delivery Method | OC | This field holds the MBS traffic delivery method (i.e. 5GC Shared MBS traffic delivery method and 5GC Individual MBS traffic delivery method referring to clause 4.1 of TS 23.247 [204]) for the multicast communication if present." */
static void test_9e748a71ea24_the_time_of_each_delivery_method_is_counted(void)
{
    smf_sess_t *sess = make_sess(SUPI_93, 7);
    smf_mbs_sess_t *mbs1 = make_mbs_sess();
    cJSON *container;

    if (!sess || !mbs1) return;
    smf_pdu_chf_set_sender(chf_test_sender);
    smf_pdu_chf_set_clock(test_clock);
    CHECK(smf_pdu_chf_configure("nrf", NULL, "7"));

    clock_now = 2000 * OGS_USEC_PER_SEC;
    chf_test.sends = 0;
    smf_pdu_chf_joined(sess, mbs1);
    answer(sess, SMF_PDU_CHF_OP_CREATE, 201, LOC, RSP);

    /* the same method again is no change */
    smf_pdu_chf_delivery_changed(sess, mbs1, SMF_PDU_CHF_DELIVERY_SHARED);
    CHECK(chf_test.sends == 1);

    clock_now = 2100 * OGS_USEC_PER_SEC;
    smf_pdu_chf_delivery_changed(sess, mbs1, SMF_PDU_CHF_DELIVERY_INDIVIDUAL);
    CHECK(chf_test.sends == 2 && chf_test.op == SMF_PDU_CHF_OP_UPDATE);
    CHECK_STR("MBS_DELIVERY_METHOD_CHANGE", trigger_of(chf_test.body));
    container = first_container();
    CHECK(container && jobj(container, "time") && jobj(container, "time")->valueint == 100);
    CHECK_STR("SHARED", jstr(jobj(container, "pDUContainerInformation"), "mBSDeliveryMethod"));
    CHECK_STR("MBS_DELIVERY_METHOD_CHANGE", trigger_of(container));
    answer(sess, SMF_PDU_CHF_OP_UPDATE, 200, NULL, "{\"invocationTimeStamp\":\"2026-12-01T10:00:01Z\",\"invocationSequenceNumber\":2}");

    clock_now = 2130 * OGS_USEC_PER_SEC;
    smf_pdu_chf_left(sess, mbs1);
    CHECK(chf_test.sends == 3);
    container = first_container();
    CHECK(container && jobj(container, "time") && jobj(container, "time")->valueint == 30);
    CHECK_STR("INDIVIDUAL", jstr(jobj(container, "pDUContainerInformation"), "mBSDeliveryMethod"));
    CHECK_STR("LEAVE_MULTICAST", trigger_of(container));

    smf_pdu_chf_sess_release(sess);
    smf_mbs_sess_release(mbs1);
    smf_pdu_chf_set_sender(NULL);
}

/* Case d59c72bc722a, with 9e748a71ea24: the MBS delivery method that the CHF is told of follows the PFCP session of the PDU session:
 * when the UPF accepts the association of the MBS session with it the multicast MBS session is delivered individually, and
 * shared again when it accepts the dissociation. A refusal of the UPF changes nothing.
 * TS 32.255 V19.7.0 clause 5.1.3: "- The duration of time using 5GC shared MBS traffic delivery method, and/or the duration of time using 5GC individual MBS traffic delivery method;"
 * TS 32.255 V19.7.0 clause 5.2.2.24.3: “xch-a. The SMF sends Charging Data Request [Update] to the CHF with the trigger "MBS delivery method change".” */
static void test_d59c72bc722a_the_answer_of_the_upf_changes_the_delivery_method(void)
{
    smf_sess_t *sess = make_sess(SUPI_95, 9);
    smf_mbs_sess_t *mbs1 = make_mbs_sess();
    cJSON *container;

    if (!sess || !mbs1) return;
    smf_pdu_chf_set_sender(chf_test_sender);
    smf_pdu_chf_set_clock(test_clock);
    CHECK(smf_pdu_chf_configure("nrf", NULL, "7"));

    clock_now = 3000 * OGS_USEC_PER_SEC;
    chf_test.sends = 0;
    CHECK(smf_mbs_sess_add_joined_ue(mbs1, sess->id));
    smf_pdu_chf_joined(sess, mbs1);
    answer(sess, SMF_PDU_CHF_OP_CREATE, 201, LOC, RSP);
    CHECK(chf_test.sends == 1);

    /* the UPF refuses the association: the method stays */
    clock_now = 3040 * OGS_USEC_PER_SEC;
    smf_mbs_indiv_handle_response(sess, mbs1->id, true, OGS_PFCP_CAUSE_REQUEST_REJECTED);
    CHECK(chf_test.sends == 1);

    /* it accepts: the 40 s that the session was delivered by the shared tunnel are closed */
    clock_now = 3100 * OGS_USEC_PER_SEC;
    smf_mbs_indiv_handle_response(sess, mbs1->id, true, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(chf_test.sends == 2 && chf_test.op == SMF_PDU_CHF_OP_UPDATE);
    CHECK_STR("MBS_DELIVERY_METHOD_CHANGE", trigger_of(chf_test.body));
    container = first_container();
    CHECK(container && jobj(container, "time") && jobj(container, "time")->valueint == 100);
    CHECK_STR("SHARED", jstr(jobj(container, "pDUContainerInformation"), "mBSDeliveryMethod"));
    answer(sess, SMF_PDU_CHF_OP_UPDATE, 200, NULL, "{\"invocationTimeStamp\":\"2026-12-01T10:00:01Z\",\"invocationSequenceNumber\":2}");

    /* the dissociation: the time of the individual delivery is closed */
    clock_now = 3160 * OGS_USEC_PER_SEC;
    smf_mbs_indiv_handle_response(sess, mbs1->id, false, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(chf_test.sends == 3 && chf_test.op == SMF_PDU_CHF_OP_UPDATE);
    container = first_container();
    CHECK(container && jobj(container, "time") && jobj(container, "time")->valueint == 60);
    CHECK_STR("INDIVIDUAL", jstr(jobj(container, "pDUContainerInformation"), "mBSDeliveryMethod"));

    smf_pdu_chf_sess_release(sess);
    smf_mbs_sess_release(mbs1);
    smf_pdu_chf_set_sender(NULL);
}

/* Case f867d5a4dfea: the usage of the individual delivery, the octets of multicast data that the UPF counted for the PDU session, is in
 * the container of the counts of that delivery, and not in those of the shared delivery. The leave of a UE whose individual delivery the
 * UPF is asked to end is reported with the usage that comes with the answer.
 * TS 32.255 V19.7.0 clause 5.1.3: “The SMF shall include the information of usage of per-UE PDU session for a 5GC individual MBS traffic delivery in charging information towards CHF.”
 * TS 32.291 V19.7.0 Table 6.1.6.2.1.10-1: “downlinkVolume | Uint64 | OC | 0..1 | This field holds the amount of used volume (bytes) in downlink direction. |” */
static void test_f867d5a4dfea_the_usage_of_the_individual_delivery_is_in_the_charging_information(void)
{
    smf_sess_t *sess = make_sess(SUPI_96, 10);
    smf_mbs_sess_t *mbs1 = make_mbs_sess();
    cJSON *container;

    if (!sess || !mbs1) return;
    smf_pdu_chf_set_sender(chf_test_sender);
    smf_pdu_chf_set_clock(test_clock);
    CHECK(smf_pdu_chf_configure("nrf", NULL, "7"));

    clock_now = 4000 * OGS_USEC_PER_SEC;
    chf_test.sends = 0;
    CHECK(smf_mbs_sess_add_joined_ue(mbs1, sess->id));
    smf_pdu_chf_joined(sess, mbs1);
    answer(sess, SMF_PDU_CHF_OP_CREATE, 201, LOC, RSP);

    /* usage that is reported while the delivery is shared is no usage of the individual one (the UPF has no URR then) */
    smf_pdu_chf_usage(sess, mbs1, 9);
    clock_now = 4050 * OGS_USEC_PER_SEC;
    smf_mbs_indiv_handle_response(sess, mbs1->id, true, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(chf_test.sends == 2);
    container = first_container();
    CHECK_STR("SHARED", jstr(jobj(container, "pDUContainerInformation"), "mBSDeliveryMethod"));
    CHECK(jobj(container, "downlinkVolume") == NULL);
    answer(sess, SMF_PDU_CHF_OP_UPDATE, 200, NULL, "{\"invocationTimeStamp\":\"2026-12-01T10:00:01Z\",\"invocationSequenceNumber\":2}");

    /* two usage reports of the individual delivery, then the end of the delivery by the answer of the UPF */
    smf_pdu_chf_usage(sess, mbs1, 1000);
    smf_pdu_chf_usage(sess, mbs1, 500);
    clock_now = 4150 * OGS_USEC_PER_SEC;
    smf_mbs_indiv_handle_response(sess, mbs1->id, false, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(chf_test.sends == 3);
    container = first_container();
    CHECK_STR("INDIVIDUAL", jstr(jobj(container, "pDUContainerInformation"), "mBSDeliveryMethod"));
    CHECK(jobj(container, "downlinkVolume") && (long)jobj(container, "downlinkVolume")->valuedouble == 1500);
    answer(sess, SMF_PDU_CHF_OP_UPDATE, 200, NULL, "{\"invocationTimeStamp\":\"2026-12-01T10:00:02Z\",\"invocationSequenceNumber\":3}");

    /* the next time of the individual delivery starts at zero; the UE leaves while the UPF is asked to end the delivery: the leave
     * waits for the usage that comes with the answer */
    clock_now = 4200 * OGS_USEC_PER_SEC;
    smf_mbs_indiv_handle_response(sess, mbs1->id, true, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(chf_test.sends == 4);
    answer(sess, SMF_PDU_CHF_OP_UPDATE, 200, NULL, "{\"invocationTimeStamp\":\"2026-12-01T10:00:03Z\",\"invocationSequenceNumber\":4}");
    smf_pdu_chf_usage(sess, mbs1, 300);
    clock_now = 4260 * OGS_USEC_PER_SEC;
    smf_pdu_chf_usage_awaited(sess, mbs1);
    CHECK(smf_mbs_sess_remove_joined_ue(mbs1, sess->id));
    smf_pdu_chf_left(sess, mbs1);
    CHECK(chf_test.sends == 4);
    smf_pdu_chf_usage(sess, mbs1, 200);
    clock_now = 4270 * OGS_USEC_PER_SEC;
    smf_mbs_indiv_handle_response(sess, mbs1->id, false, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(chf_test.sends == 5);
    CHECK_STR("LEAVE_MULTICAST", trigger_of(chf_test.body));
    container = first_container();
    CHECK_STR("INDIVIDUAL", jstr(jobj(container, "pDUContainerInformation"), "mBSDeliveryMethod"));
    CHECK(jobj(container, "time") && jobj(container, "time")->valueint == 70);
    CHECK(jobj(container, "downlinkVolume") && (long)jobj(container, "downlinkVolume")->valuedouble == 500);

    smf_pdu_chf_sess_release(sess);
    smf_mbs_sess_release(mbs1);
    smf_pdu_chf_set_sender(NULL);
}

/* Case 1d23616b361e: the part of the SMF that tells a joined session's delivery method (smf_mbs_indiv_set_delivery_observer() on the multicast
 * branch) calls smf_pdu_chf_delivery_observer(sess, mbs_sess, individual): the method of the join changes to individual or to shared, and a
 * session that is not joined (the charging ignores a join it does not know) or a method that is the one already is nothing.
 * TS 32.255 V19.7.0 clause 5.2.2.24.3: "After joining the multicast session, the UE may move from an NG-RAN supporting MBS to an NG-RAN not supporting MBS and vice versa, which requires the handover procedure to provide the appropriate delivery method and collect the corresponding charging information." */
static void test_1d23616b361e_the_delivery_observer_changes_the_method_of_the_join(void)
{
    smf_sess_t *sess = make_sess(SUPI_97, 11);
    smf_mbs_sess_t *mbs1 = make_mbs_sess(), *mbs2 = make_mbs_sess();
    cJSON *container;

    if (!sess || !mbs1 || !mbs2) return;
    smf_pdu_chf_set_sender(chf_test_sender);
    smf_pdu_chf_set_clock(test_clock);
    CHECK(smf_pdu_chf_configure("nrf", NULL, "7"));

    clock_now = 5000 * OGS_USEC_PER_SEC;
    chf_test.sends = 0;
    /* a method told before the join is nothing: the charging does not know the join */
    smf_pdu_chf_delivery_observer(sess, mbs1, true);
    CHECK(chf_test.sends == 0);
    smf_pdu_chf_joined(sess, mbs1);
    answer(sess, SMF_PDU_CHF_OP_CREATE, 201, LOC, RSP);
    CHECK(chf_test.sends == 1);

    /* shared again is no change; individual closes the time of the shared method */
    smf_pdu_chf_delivery_observer(sess, mbs1, false);
    CHECK(chf_test.sends == 1);
    clock_now = 5060 * OGS_USEC_PER_SEC;
    smf_pdu_chf_delivery_observer(sess, mbs1, true);
    CHECK(chf_test.sends == 2 && chf_test.op == SMF_PDU_CHF_OP_UPDATE);
    CHECK_STR("MBS_DELIVERY_METHOD_CHANGE", trigger_of(chf_test.body));
    container = first_container();
    CHECK(container && jobj(container, "time") && jobj(container, "time")->valueint == 60);
    CHECK_STR("SHARED", jstr(jobj(container, "pDUContainerInformation"), "mBSDeliveryMethod"));
    answer(sess, SMF_PDU_CHF_OP_UPDATE, 200, NULL, "{\"invocationTimeStamp\":\"2026-12-01T10:00:01Z\",\"invocationSequenceNumber\":2}");

    /* the way back closes the time of the individual method */
    clock_now = 5100 * OGS_USEC_PER_SEC;
    smf_pdu_chf_delivery_observer(sess, mbs1, false);
    CHECK(chf_test.sends == 3);
    container = first_container();
    CHECK(container && jobj(container, "time") && jobj(container, "time")->valueint == 40);
    CHECK_STR("INDIVIDUAL", jstr(jobj(container, "pDUContainerInformation"), "mBSDeliveryMethod"));

    /* another session of the PDU session that did not join is nothing */
    smf_pdu_chf_delivery_observer(sess, mbs2, true);
    CHECK(chf_test.sends == 3);

    smf_pdu_chf_sess_release(sess);
    smf_mbs_sess_release(mbs1);
    smf_mbs_sess_release(mbs2);
    smf_pdu_chf_set_sender(NULL);
}

/* The charging session ends with the PDU session: the sessions that are still joined count up to then, and the Termination
 * goes to the charging data of the Initial.
 * TS 32.255 V19.7.0 clause 6.2.1.2: "5G Multicast Service | OC | This field holds the 5G MBS service information, if present, the UE has joined the multicast service. It may have multiple occurrences." */
static void test_the_release_of_the_pdu_session_terminates_the_charging_session(void)
{
    smf_sess_t *sess = make_sess(SUPI_94, 8);
    smf_mbs_sess_t *mbs1 = make_mbs_sess();
    cJSON *container;

    if (!sess || !mbs1) return;
    smf_pdu_chf_set_sender(chf_test_sender);
    smf_pdu_chf_set_clock(test_clock);
    CHECK(smf_pdu_chf_configure("nrf", NULL, "7"));

    clock_now = 3000 * OGS_USEC_PER_SEC;
    chf_test.sends = 0;
    smf_pdu_chf_joined(sess, mbs1);
    answer(sess, SMF_PDU_CHF_OP_CREATE, 201, LOC, RSP);
    clock_now = 3060 * OGS_USEC_PER_SEC;
    smf_pdu_chf_sess_release(sess);
    CHECK(chf_test.sends == 2 && chf_test.op == SMF_PDU_CHF_OP_RELEASE);
    CHECK_STR("42", chf_test.component1);
    CHECK_STR("release", chf_test.component2);
    CHECK_STR("FINAL", trigger_of(chf_test.body));
    container = first_container();
    CHECK(container && jobj(container, "time") && jobj(container, "time")->valueint == 60);
    CHECK(cJSON_GetArraySize(multicast_ids()) == 1);
    CHECK(!smf_pdu_chf_active(sess));

    /* nothing is sent for a PDU session without a charging session */
    {
        smf_sess_t *other = make_sess(SUPI_95, 9);

        if (other) {
            chf_test.sends = 0;
            smf_pdu_chf_sess_release(other);
            CHECK(chf_test.sends == 0);
        }
    }
    smf_mbs_sess_release(mbs1);
    smf_pdu_chf_set_sender(NULL);
}

/* The join is not refused for the charging: a CHF that does not accept the Initial, or does not answer, leaves the PDU session
 * without a charging session, and the next join tries again. The CHF may disable a trigger. */
static void test_the_charging_of_a_join_does_not_depend_on_the_answer_of_the_chf(void)
{
    smf_sess_t *sess = make_sess(SUPI_96, 10);
    smf_mbs_sess_t *mbs1 = make_mbs_sess(), *mbs2 = make_mbs_sess(), *mbs3 = make_mbs_sess();

    if (!sess || !mbs1 || !mbs2 || !mbs3) return;
    smf_pdu_chf_set_sender(chf_test_sender);
    smf_pdu_chf_set_clock(test_clock);
    CHECK(smf_pdu_chf_configure("nrf", NULL, "7"));

    clock_now = 4000 * OGS_USEC_PER_SEC;
    chf_test.sends = 0;
    smf_pdu_chf_joined(sess, mbs1);
    CHECK(chf_test.sends == 1);
    answer(sess, SMF_PDU_CHF_OP_CREATE, 500, NULL, NULL);
    CHECK(!smf_pdu_chf_active(sess) && smf_pdu_chf_pending(sess) == SMF_PDU_CHF_OP_NONE);
    CHECK(chf_test.sends == 1);

    /* the next join opens it again, with both sessions */
    smf_pdu_chf_joined(sess, mbs2);
    CHECK(chf_test.sends == 2 && chf_test.op == SMF_PDU_CHF_OP_CREATE);
    CHECK(cJSON_GetArraySize(multicast_ids()) == 2);
    /* no answer in time */
    smf_pdu_chf_timeout(sess->id, 2);
    CHECK(!smf_pdu_chf_active(sess) && smf_pdu_chf_pending(sess) == SMF_PDU_CHF_OP_NONE);
    smf_pdu_chf_timeout(sess->id, 2);       /* an old timer is nothing */

    /* the CHF enables only the leave trigger */
    smf_pdu_chf_joined(sess, mbs3);
    CHECK(chf_test.sends == 3 && chf_test.op == SMF_PDU_CHF_OP_CREATE);
    answer(sess, SMF_PDU_CHF_OP_CREATE, 201, LOC,
            "{\"invocationTimeStamp\":\"2026-12-01T10:00:00Z\",\"invocationSequenceNumber\":3,\"supportedFeatures\":\"400000\","
            "\"triggers\":[{\"triggerType\":\"LEAVE_MULTICAST\",\"triggerCategory\":\"IMMEDIATE_REPORT\"}]}");
    CHECK(smf_pdu_chf_active(sess));
    smf_pdu_chf_delivery_changed(sess, mbs3, SMF_PDU_CHF_DELIVERY_INDIVIDUAL);
    CHECK(chf_test.sends == 3);                 /* disabled: no request, the time is kept for the next one */
    clock_now = 4050 * OGS_USEC_PER_SEC;
    smf_pdu_chf_left(sess, mbs1);
    CHECK(chf_test.sends == 4 && chf_test.op == SMF_PDU_CHF_OP_UPDATE);
    CHECK_STR("LEAVE_MULTICAST", trigger_of(chf_test.body));
    /* the container of the method change that was not reported goes with this request */
    CHECK(cJSON_GetArraySize(jobj(cJSON_GetArrayItem(jobj(chf_test.body, "multipleUnitUsage"), 0), "usedUnitContainer")) == 2);

    smf_pdu_chf_sess_release(sess);
    smf_mbs_sess_release(mbs1);
    smf_mbs_sess_release(mbs2);
    smf_mbs_sess_release(mbs3);
    smf_pdu_chf_set_sender(NULL);
}

int main(void)
{
    /* ogs_app_initialize() initialises the core library itself */
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }
    /* the UE and the PDU session of the tests count in the metrics of the SMF */
    smf_metrics_init();

    test_ba53b877ac93_4c1e3b99d8ba_b3831b684e47_the_pdu_session_of_a_multicast_service_is_charged();
    test_88340ba68a83_7ee794cdb9f0_557bace4e8ee_the_join_and_the_leave_are_reported();
    test_9e748a71ea24_the_time_of_each_delivery_method_is_counted();
    test_d59c72bc722a_the_answer_of_the_upf_changes_the_delivery_method();
    test_f867d5a4dfea_the_usage_of_the_individual_delivery_is_in_the_charging_information();
    test_1d23616b361e_the_delivery_observer_changes_the_method_of_the_join();
    test_the_release_of_the_pdu_session_terminates_the_charging_session();
    test_the_charging_of_a_join_does_not_depend_on_the_answer_of_the_chf();

    smf_metrics_final();
    printf("smf-pdu-chf: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
