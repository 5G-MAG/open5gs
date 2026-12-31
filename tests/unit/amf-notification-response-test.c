/*
 * Unit test of the NOTIFICATION RESPONSE handling of the AMF (src/amf/gmm-sm.c, gmm-handler.c): the PDU session status
 * of the UE makes the AMF release the PDU sessions that it holds but that the UE reports PDU SESSION INACTIVE, and
 * request the SMF to release them (the SMF then removes the UE from their multicast MBS sessions).
 *
 * Case of board 84: 23004ab6fded (card 370, shall). The multi-access PDU sessions (item b of clauses 5.5.1.3.4 and 5.6.3.3)
 * are covered by the cases 92b9a79f250b and e11bb7612587 (the REGISTRATION REQUEST, card 370) and f3da1d7bb6b2 and
 * 5f692a5fe2ca (the NOTIFICATION RESPONSE, card 508): the AMF holds the state of the user plane resources of an MA PDU
 * session per access, and the second access is only simulated by the test (owner decision F01/Q14).
 *
 * The same rule of the SERVICE REQUEST (clause 5.6.1.4.1) is covered by the cases bcdba931542b and 1030b45613b5 (card 737).
 *
 * Self-contained (its own main): `meson test amf-notification-response`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "event.h"
#include "gmm-handler.h"
#include "amf-sm.h"
#include "sbi-path.h"
#include "metrics.h"

static int checks, failures;

#define SUPI_REGISTRATION       "imsi-999700000000002"
#define SUPI_REGISTRATION_NON_3GPP "imsi-999700000000003"
#define SUPI_NOTIFICATION       "imsi-999700000000004"
#define SUPI_SERVICE_REQUEST    "imsi-999700000000005"
#define SUPI_SERVICE_REQUEST_NON_3GPP "imsi-999700000000006"

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
    "amf:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.5\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.201:7777\n"
    "  ngap:\n"
    "    server:\n"
    "      - address: 127.0.0.5\n"
    "  guami:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      amf_id:\n"
    "        region: 2\n"
    "        set: 1\n"
    "  tai:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      tac: 1\n"
    "  plmn_support:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      s_nssai:\n"
    "        - sst: 1\n"
    "  security:\n"
    "    integrity_order : [ NIA2, NIA1, NIA0 ]\n"
    "    ciphering_order : [ NEA0, NEA1, NEA2 ]\n"
    "  network_name:\n"
    "    full: Open5GS\n"
    "    short: Next\n"
    "  amf_name: open5gs-amf-test\n"
    "  time:\n"
    "    t3512:\n"
    "      value: 540\n";

static int amf_context_setup(void)
{
    char dir[] = "/tmp/amf-notification-response-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-notification-response", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/amf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("amf") != OGS_OK) return OGS_ERROR;
    amf_metrics_init();
    ogs_sbi_context_init(OpenAPI_nf_type_AMF);
    amf_context_init();
    if (ogs_sbi_context_parse_config("amf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (amf_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}


/* The requests that the AMF makes to the SMF to release a PDU session */
static int released_psi[16], num_released, released_state;

static void record_release(ran_ue_t *ran_ue, amf_sess_t *sess, int state, void *data)
{
    (void)ran_ue;
    (void)data;
    if (num_released < 16)
        released_psi[num_released] = sess->psi;
    num_released++;
    released_state = state;
}

/* The notices to the SMF that the resources of an MA PDU session over 3GPP access were released */
static int ma_released_psi[16], num_ma_released;

static void record_ma_release_3gpp(ran_ue_t *ran_ue, amf_sess_t *sess)
{
    (void)ran_ue;
    if (num_ma_released < 16)
        ma_released_psi[num_ma_released] = sess->psi;
    num_ma_released++;
}

/* The notices to the SMF that the resources of an MA PDU session over non-3GPP access were released */
static int ma_released_non_3gpp_psi[16], num_ma_released_non_3gpp;

static void record_ma_release_non_3gpp(ran_ue_t *ran_ue, amf_sess_t *sess)
{
    (void)ran_ue;
    if (num_ma_released_non_3gpp < 16)
        ma_released_non_3gpp_psi[num_ma_released_non_3gpp] = sess->psi;
    num_ma_released_non_3gpp++;
}

static bool was_ma_released_non_3gpp(int psi)
{
    int i;

    for (i = 0; i < num_ma_released_non_3gpp && i < 16; i++)
        if (ma_released_non_3gpp_psi[i] == psi)
            return true;
    return false;
}

static bool was_ma_released(int psi)
{
    int i;

    for (i = 0; i < num_ma_released && i < 16; i++)
        if (ma_released_psi[i] == psi)
            return true;
    return false;
}

static bool was_released(int psi)
{
    int i;

    for (i = 0; i < num_released && i < 16; i++)
        if (released_psi[i] == psi)
            return true;
    return false;
}

static amf_sess_t *add_session(amf_ue_t *amf_ue, uint8_t psi, bool in_smf)
{
    amf_sess_t *sess = amf_sess_add(amf_ue, psi);

    ogs_assert(sess);
    if (in_smf)
        sess->sm_context_ref = ogs_strdup("http://127.0.0.4:7777/nsmf-pdusession/v1/sm-contexts/1");
    return sess;
}

/* The UE sends a NOTIFICATION RESPONSE, integrity protected, to the AMF in 5GMM-REGISTERED */
static void notification_response(amf_ue_t *amf_ue, bool with_status, uint16_t active_psi_bits)
{
    amf_event_t e;
    ogs_nas_5gs_message_t message;
    ogs_nas_security_header_type_t h;

    memset(&e, 0, sizeof(e));
    memset(&message, 0, sizeof(message));
    memset(&h, 0, sizeof(h));
    h.integrity_protected = 1;
    h.ciphered = 1;

    message.gmm.h.message_type = OGS_NAS_5GS_NOTIFICATION_RESPONSE;
    if (with_status) {
        message.gmm.notification_response.presencemask = OGS_NAS_5GS_NOTIFICATION_RESPONSE_PDU_SESSION_STATUS_PRESENT;
        message.gmm.notification_response.pdu_session_status.length = 2;
        /* the octets of the IE: PSI(0..7) then PSI(8..15); the field is read as the NAS decoder leaves it */
        message.gmm.notification_response.pdu_session_status.psi = (active_psi_bits << 8) | (active_psi_bits >> 8);
    }

    e.h.id = AMF_EVENT_5GMM_MESSAGE;
    e.amf_ue_id = amf_ue->id;
    e.nas.type = h.type;
    e.nas.message = &message;

    num_released = 0;
    num_ma_released = 0;
    released_state = 0;
    gmm_state_registered(&amf_ue->sm, &e);
}

/* TS 24.501 V19.9.0 clause 5.6.3.3: "If the NOTIFICATION RESPONSE message includes the PDU session status information
 * element, then: a) for single access PDU sessions, the AMF shall: 1) perform a local release of all those PDU sessions
 * which are not in 5GSM state PDU SESSION INACTIVE on the AMF side associated with 3GPP access, but are indicated by
 * the UE in the PDU session status information element in the NOTIFICATION RESPONSE message as being in 5GSM state PDU
 * SESSION INACTIVE; and 2) shall request the SMF to perform a local release of all those PDU sessions associated with
 * 3GPP access. If any of those PDU sessions is associated with one or more multicast MBS sessions, the SMF shall
 * consider the UE as removed from the associated multicast MBS sessions". The PDU session status IE marks a PDU session
 * not in PDU SESSION INACTIVE with 1 (clause 9.11.3.44). */
static void test_23004ab6fded_notification_response_releases_the_sessions_the_ue_holds_inactive(void)
{
    amf_gnb_t *gnb;
    ran_ue_t *ran_ue;
    amf_ue_t *amf_ue;
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));

    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(2001);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 2;
    ran_ue = ran_ue_add(gnb, 1);
    ogs_assert(ran_ue);
    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    amf_ue_set_supi(amf_ue, "imsi-999700000000001");
    amf_ue->security_context_available = 1;
    amf_ue->mac_failed = 0;
    amf_ue->nas.ue.ksi = 0;

    /* PDU sessions 5 and 6 have a context in the SMF; 7 has none; the UE reports 5 and 7 not INACTIVE, 6 INACTIVE */
    add_session(amf_ue, 5, true);
    add_session(amf_ue, 6, true);
    add_session(amf_ue, 7, false);
    add_session(amf_ue, 8, true);
    amf_gmm_set_release_session(record_release);

    notification_response(amf_ue, true, (1 << 5) | (1 << 7));
    CHECK(was_released(6));
    CHECK(was_released(8));
    CHECK(!was_released(5));
    CHECK(!was_released(7));
    CHECK(num_released == 2);
    /* the release is the local release of the PDU session: no NAS message is waiting for its completion */
    CHECK(released_state == AMF_RELEASE_SM_CONTEXT_NO_STATE);

    /* without the PDU session status IE, nothing is released */
    notification_response(amf_ue, false, 0);
    CHECK(num_released == 0);

    /* the UE reports every PDU session not INACTIVE: nothing is released */
    notification_response(amf_ue, true, (1 << 5) | (1 << 6) | (1 << 7) | (1 << 8));
    CHECK(num_released == 0);

    amf_gmm_set_release_session(NULL);
    amf_ue_remove(amf_ue);
    ran_ue_remove(ran_ue);
    amf_gnb_remove(gnb);
}


static amf_ue_t *add_ue(amf_gnb_t **gnb_out, ran_ue_t **ran_ue_out, const char *supi, uint16_t port)
{
    amf_gnb_t *gnb;
    ran_ue_t *ran_ue;
    amf_ue_t *amf_ue;
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));

    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(port);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 2;
    ran_ue = ran_ue_add(gnb, 1);
    ogs_assert(ran_ue);
    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    amf_ue_set_supi(amf_ue, supi);
    amf_ue->security_context_available = 1;
    amf_ue->mac_failed = 0;
    amf_ue->nas.ue.ksi = 0;
    amf_ue->nas.access_type = OGS_ACCESS_TYPE_3GPP;
    *gnb_out = gnb;
    *ran_ue_out = ran_ue;
    return amf_ue;
}

static amf_sess_t *add_ma_session(amf_ue_t *amf_ue, uint8_t psi, bool up_3gpp, bool up_non_3gpp)
{
    amf_sess_t *sess = add_session(amf_ue, psi, true);

    sess->ma.is_ma = true;
    sess->ma.up_3gpp = up_3gpp;
    sess->ma.up_non_3gpp = up_non_3gpp;
    return sess;
}

/* The state of the four MA PDU sessions of the tests: 5 has resources over 3GPP access only, 6 over both accesses, 7 over
 * non-3GPP access only, 8 over both accesses */
static void add_ma_sessions(amf_ue_t *amf_ue, amf_sess_t *sess[4])
{
    sess[0] = add_ma_session(amf_ue, 5, true, false);
    sess[1] = add_ma_session(amf_ue, 6, true, true);
    sess[2] = add_ma_session(amf_ue, 7, false, true);
    sess[3] = add_ma_session(amf_ue, 8, true, true);
}

static void teardown(amf_gnb_t *gnb, ran_ue_t *ran_ue, amf_ue_t *amf_ue)
{
    amf_gmm_set_release_session(NULL);
    amf_gmm_set_ma_release_3gpp(NULL);
    amf_gmm_set_ma_release_non_3gpp(NULL);
    amf_ue_remove(amf_ue);
    ran_ue_remove(ran_ue);
    amf_gnb_remove(gnb);
}

/* TS 24.501 V19.9.0 clause 5.5.1.3.4: “i) for PDU sessions having user plane resources being established or established only on the access the REGISTRATION REQUEST message is sent over, the AMF shall perform a local release of all those PDU sessions. If the MA PDU session is associated with one or more multicast MBS sessions, the SMF shall consider the UE as removed from the associated multicast MBS sessions; and”
 * TS 24.501 V19.9.0 clause 5.5.1.3.4: “ii) for PDU sessions having user plane resources being established or established on both accesses, the AMF shall perform a local release on the user plane resources associated with the access type the REGISTRATION REQUEST message is sent over. If the REGISTRATION REQUEST message is sent over 3GPP access and the MA PDU session is associated with one or more multicast MBS sessions, the SMF shall consider the UE as removed from the associated multicast MBS sessions; and”
 * TS 24.501 V19.9.0 clause 5.5.1.3.2: “b) which MA PDU sessions are not inactive and having the corresponding user plane resources being established or established in the UE on the access the REGISTRATION REQUEST message is sent over.”
 * (the last one is what the UE marks in the PDU session status IE, so that a PDU session that the UE does not mark is one with no resources there). */
static void test_92b9a79f250b_e11bb7612587_registration_releases_the_ma_pdu_sessions_the_ue_has_no_resources_for(void)
{
    amf_gnb_t *gnb;
    ran_ue_t *ran_ue;
    amf_ue_t *amf_ue = add_ue(&gnb, &ran_ue, SUPI_REGISTRATION, 2002);
    amf_sess_t *s[4];
    ogs_nas_5gs_registration_request_t request;
    uint16_t marked;

    add_ma_sessions(amf_ue, s);
    amf_gmm_set_release_session(record_release);
    amf_gmm_set_ma_release_3gpp(record_ma_release_3gpp);
    ogs_plmn_id_build(&amf_ue->nr_tai.plmn_id, 999, 70, 2);
    amf_ue->nr_tai.tac.v = 1;

    /* over 3GPP access the UE marks the MA PDU session 8 and no other */
    marked = 1 << 8;
    memset(&request, 0, sizeof(request));
    request.presencemask = OGS_NAS_5GS_REGISTRATION_REQUEST_PDU_SESSION_STATUS_PRESENT;
    request.pdu_session_status.length = 2;
    request.pdu_session_status.psi = (marked << 8) | (marked >> 8);
    num_released = 0;
    num_ma_released = 0;
    CHECK(gmm_handle_registration_update(ran_ue, amf_ue, &request) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);

    /* i) resources over this access only: the PDU session is released and the SMF releases it too */
    CHECK(was_released(5));
    CHECK(released_state == AMF_RELEASE_SM_CONTEXT_REGISTRATION_ACCEPT);
    CHECK(!s[0]->ma.up_3gpp && !s[0]->ma.up_non_3gpp);
    /* ii) resources over both accesses: the resources over 3GPP access are released and the SMF is told, the PDU session stays */
    CHECK(!was_released(6));
    CHECK(was_ma_released(6));
    CHECK(!s[1]->ma.up_3gpp && s[1]->ma.up_non_3gpp);
    /* no resources over 3GPP access: a request over 3GPP access leaves the session as it is */
    CHECK(!was_released(7) && !was_ma_released(7));
    CHECK(!s[2]->ma.up_3gpp && s[2]->ma.up_non_3gpp);
    /* the session that the UE marks is left as it is */
    CHECK(!was_released(8) && !was_ma_released(8));
    CHECK(s[3]->ma.up_3gpp && s[3]->ma.up_non_3gpp);
    CHECK(num_released == 1 && num_ma_released == 1);

    /* the same request again releases nothing more */
    num_released = 0;
    num_ma_released = 0;
    CHECK(gmm_handle_registration_update(ran_ue, amf_ue, &request) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    CHECK(num_released == 0 && num_ma_released == 0);

    teardown(gnb, ran_ue, amf_ue);
}

/* The same clause for a REGISTRATION REQUEST over non-3GPP access (the second access is simulated by the test): case ii) takes
 * only the resources over non-3GPP access, and the SMF is not told, since the SMF considers the UE removed from the multicast
 * MBS sessions only for 3GPP access; case i) releases the PDU session with the resources over non-3GPP access only. */
static void test_e11bb7612587_registration_over_non_3gpp_access_releases_the_resources_of_that_access(void)
{
    amf_gnb_t *gnb;
    ran_ue_t *ran_ue;
    amf_ue_t *amf_ue = add_ue(&gnb, &ran_ue, SUPI_REGISTRATION_NON_3GPP, 2003);
    amf_sess_t *s[4];

    add_ma_sessions(amf_ue, s);
    amf_gmm_set_release_session(record_release);
    amf_gmm_set_ma_release_3gpp(record_ma_release_3gpp);
    amf_gmm_set_ma_release_non_3gpp(record_ma_release_non_3gpp);
    num_released = 0;
    num_ma_released = 0;
    num_ma_released_non_3gpp = 0;

    /* the UE marks the MA PDU session 5 over non-3GPP access (the AMF has none there) and no other */
    CHECK(gmm_ma_pdu_session_status(ran_ue, amf_ue, OGS_ACCESS_TYPE_NON_3GPP, 1 << 5,
            AMF_RELEASE_SM_CONTEXT_REGISTRATION_ACCEPT) == 3);

    CHECK(was_released(7));
    CHECK(!s[2]->ma.up_non_3gpp);
    CHECK(!was_released(6) && !was_released(8) && !was_released(5));
    CHECK(s[1]->ma.up_3gpp && !s[1]->ma.up_non_3gpp);
    CHECK(s[3]->ma.up_3gpp && !s[3]->ma.up_non_3gpp);
    CHECK(s[0]->ma.up_3gpp);
    CHECK(num_released == 1);
    CHECK(num_ma_released == 0);
    /* the clause of the REGISTRATION REQUEST has the AMF release locally, it does not ask the SMF to */
    CHECK(num_ma_released_non_3gpp == 0);

    teardown(gnb, ran_ue, amf_ue);
}

/* TS 24.501 V19.9.0 clause 5.6.3.3: “ii) request the SMF to perform a local release of all those MA PDU sessions. If the MA PDU session is associated with one or more multicast MBS sessions, the SMF shall consider the UE as removed from the associated multicast MBS sessions; and”
 * TS 24.501 V19.9.0 clause 5.6.3.3: “ii) request the SMF to perform a local release of 3GPP access user plane resources of all those MA PDU sessions. If the MA PDU session is associated with one or more MBS sessions, the SMF shall consider the UE as removed from the associated MBS sessions.”
 * (item 1) is for the MA PDU sessions with resources over the 3GPP access only, item 2) for those with resources over both accesses) */
static void test_f3da1d7bb6b2_5f692a5fe2ca_notification_response_releases_the_ma_pdu_sessions_over_3gpp_access(void)
{
    amf_gnb_t *gnb;
    ran_ue_t *ran_ue;
    amf_ue_t *amf_ue = add_ue(&gnb, &ran_ue, SUPI_NOTIFICATION, 2004);
    amf_sess_t *s[4], *single;

    add_ma_sessions(amf_ue, s);
    single = add_session(amf_ue, 9, true);
    amf_gmm_set_release_session(record_release);
    amf_gmm_set_ma_release_3gpp(record_ma_release_3gpp);

    /* the UE marks the MA PDU session 8 and the single access PDU session 9 */
    notification_response(amf_ue, true, (1 << 8) | (1 << 9));

    /* 1) resources over 3GPP access only: the PDU session is released, the SMF is asked to release it */
    CHECK(was_released(5));
    CHECK(released_state == AMF_RELEASE_SM_CONTEXT_NO_STATE);
    CHECK(!s[0]->ma.up_3gpp);
    /* 2) resources over both accesses: those over 3GPP access are released, the SMF is asked to do the same */
    CHECK(!was_released(6));
    CHECK(was_ma_released(6));
    CHECK(!s[1]->ma.up_3gpp && s[1]->ma.up_non_3gpp);
    /* the session with no resources over 3GPP access, the marked one and the single access one are left as they are */
    CHECK(!was_released(7) && !was_ma_released(7));
    CHECK(!was_released(8) && !was_ma_released(8));
    CHECK(!was_released(9));
    CHECK(num_released == 1 && num_ma_released == 1);
    (void)single;

    /* a single access PDU session that the UE reports INACTIVE is still released; an MA one is judged by its resources:
     * the MA PDU session 8 has resources over both accesses, so only those over 3GPP access go */
    notification_response(amf_ue, true, 0);
    CHECK(was_released(9));
    CHECK(!was_released(8) && was_ma_released(8));
    CHECK(!was_released(7) && !was_ma_released(7));
    CHECK(num_released == 1 && num_ma_released == 1);

    teardown(gnb, ran_ue, amf_ue);
}

/* The SERVICE ACCEPT that the AMF sends (the test does not send it) */
static int service_accepts;

int __wrap_nas_5gs_send_service_accept(amf_ue_t *amf_ue);
int __wrap_nas_5gs_send_service_accept(amf_ue_t *amf_ue)
{
    (void)amf_ue;
    service_accepts++;
    return OGS_OK;
}

/* The notice to the SMF as the real one makes it: a transaction of the PDU session with the state of the notice, which the SERVICE ACCEPT
 * does not wait for */
static void record_ma_release_3gpp_with_xact(ran_ue_t *ran_ue, amf_sess_t *sess)
{
    ogs_sbi_xact_t *xact = ogs_sbi_xact_add(sess->id, &sess->sbi, OpenAPI_service_name_nsmf_pdusession, NULL, NULL, sess, NULL);

    ogs_assert(xact);
    xact->state = AMF_UPDATE_SM_CONTEXT_MA_RELEASED;
    record_ma_release_3gpp(ran_ue, sess);
}

/* The UE sends a SERVICE REQUEST with the PDU session status IE (the PDU sessions in \p marked, bit n = PSI n), over the access of the UE */
static void service_request_with_status(ran_ue_t *ran_ue, amf_ue_t *amf_ue, uint16_t marked)
{
    ogs_nas_5gs_service_request_t request;

    memset(&request, 0, sizeof(request));
    request.presencemask = OGS_NAS_5GS_SERVICE_REQUEST_PDU_SESSION_STATUS_PRESENT;
    request.pdu_session_status.length = 2;
    request.pdu_session_status.psi = (marked << 8) | (marked >> 8);
    CHECK(gmm_handle_service_update(ran_ue, amf_ue, &request) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
}

/* Cases bcdba931542b and 1030b45613b5, from these clauses:
 * TS 24.501 V19.9.0 clause 5.6.1.4.1: "i) for all those MA PDU sessions without a PDN connection established as a user-plane resource, perform a local release of all those MA PDU sessions and request the SMF to perform a local release of all those MA PDU sessions. If the MA PDU session is associated with one or more multicast MBS sessions, the SMF shall consider the UE as removed from the associated multicast MBS sessions; and"
 * TS 24.501 V19.9.0 clause 5.6.1.4.1: "ii) request the SMF to perform a local release of user plane resources of all those PDU sessions on the access type the SERVICE REQUEST message is sent over. If the SERVICE REQUEST message is sent over 3GPP access and the MA PDU session is associated with one or more multicast MBS sessions, the SMF shall consider the UE as removed from the associated multicast MBS sessions."
 * An MA PDU session that the UE does not mark in the PDU session status IE of the SERVICE REQUEST has no user plane resources on the access of the
 * message: with resources on that access only the AMF releases the PDU session and asks the SMF to release it, with resources on both
 * accesses the AMF releases those of that access and, over 3GPP access, tells the SMF. A single access PDU session is judged as before,
 * and the SERVICE ACCEPT is sent when only the notice to the SMF about the resources is out. */
static void test_bcdba931542b_1030b45613b5_service_request_releases_the_ma_pdu_sessions_the_ue_has_no_resources_for(void)
{
    amf_gnb_t *gnb;
    ran_ue_t *ran_ue;
    amf_ue_t *amf_ue = add_ue(&gnb, &ran_ue, SUPI_SERVICE_REQUEST, 2005);
    amf_sess_t *s[4], *single;

    add_ma_sessions(amf_ue, s);
    single = add_session(amf_ue, 9, true);
    amf_gmm_set_release_session(record_release);
    amf_gmm_set_ma_release_3gpp(record_ma_release_3gpp_with_xact);

    /* over 3GPP access the UE marks the MA PDU session 8 and the single access PDU session 9 */
    num_released = 0;
    num_ma_released = 0;
    service_accepts = 0;
    service_request_with_status(ran_ue, amf_ue, (1 << 8) | (1 << 9));

    /* b) 1) i): resources over this access only: the PDU session is released and the SMF is asked to release it */
    CHECK(was_released(5));
    CHECK(released_state == AMF_RELEASE_SM_CONTEXT_SERVICE_ACCEPT);
    CHECK(!s[0]->ma.up_3gpp && !s[0]->ma.up_non_3gpp);
    /* b) 2): resources over both accesses: those over 3GPP access are released and the SMF is told, the PDU session stays */
    CHECK(!was_released(6));
    CHECK(was_ma_released(6));
    CHECK(!s[1]->ma.up_3gpp && s[1]->ma.up_non_3gpp);
    /* no resources over 3GPP access, marked, and the single access PDU session that the UE marks: left as they are */
    CHECK(!was_released(7) && !was_ma_released(7));
    CHECK(!was_released(8) && !was_ma_released(8));
    CHECK(s[3]->ma.up_3gpp && s[3]->ma.up_non_3gpp);
    CHECK(!was_released(9));
    CHECK(num_released == 1 && num_ma_released == 1);
    /* the SERVICE ACCEPT does not wait for the notice about the resources, which has no answer that sends it */
    CHECK(service_accepts == 1);

    /* a single access PDU session that the UE reports INACTIVE is still released, an MA one is judged by its resources */
    num_released = 0;
    num_ma_released = 0;
    service_accepts = 0;
    service_request_with_status(ran_ue, amf_ue, 0);
    CHECK(was_released(9));
    CHECK(!was_released(8) && was_ma_released(8));
    CHECK(!was_released(7) && !was_ma_released(7));
    CHECK(num_released == 1 && num_ma_released == 1);
    (void)single;

    teardown(gnb, ran_ue, amf_ue);
}

/* The notice to the SMF about the resources over non-3GPP access, as the real one makes it (a transaction of the state of the notice) */
static void record_ma_release_non_3gpp_with_xact(ran_ue_t *ran_ue, amf_sess_t *sess)
{
    ogs_sbi_xact_t *xact = ogs_sbi_xact_add(sess->id, &sess->sbi, OpenAPI_service_name_nsmf_pdusession, NULL, NULL, sess, NULL);

    ogs_assert(xact);
    xact->state = AMF_UPDATE_SM_CONTEXT_MA_RELEASED;
    record_ma_release_non_3gpp(ran_ue, sess);
}

/* Case 1030b45613b5, the half over non-3GPP access, from this clause:
 * TS 24.501 V19.9.0 clause 5.6.1.4.1: "ii) request the SMF to perform a local release of user plane resources of all those PDU sessions on the access type the SERVICE REQUEST message is sent over. If the SERVICE REQUEST message is sent over 3GPP access and the MA PDU session is associated with one or more multicast MBS sessions, the SMF shall consider the UE as removed from the associated multicast MBS sessions."
 * A SERVICE REQUEST over non-3GPP access (the second access is simulated by the test): the resources over non-3GPP access go, and the AMF
 * requests the SMF to release them locally for each MA PDU session that has resources on both accesses (the SMF removes the UE from the
 * multicast MBS sessions only for 3GPP access, so the request names the access), as it does over 3GPP access; the SERVICE ACCEPT does not
 * wait for it. */
static void test_1030b45613b5_service_request_over_non_3gpp_access_releases_the_resources_of_that_access(void)
{
    amf_gnb_t *gnb;
    ran_ue_t *ran_ue;
    amf_ue_t *amf_ue = add_ue(&gnb, &ran_ue, SUPI_SERVICE_REQUEST_NON_3GPP, 2006);
    amf_sess_t *s[4];

    add_ma_sessions(amf_ue, s);
    amf_ue->nas.access_type = OGS_ACCESS_TYPE_NON_3GPP;
    amf_gmm_set_release_session(record_release);
    amf_gmm_set_ma_release_3gpp(record_ma_release_3gpp_with_xact);
    amf_gmm_set_ma_release_non_3gpp(record_ma_release_non_3gpp_with_xact);
    num_released = 0;
    num_ma_released = 0;
    num_ma_released_non_3gpp = 0;
    service_accepts = 0;

    /* the UE marks the MA PDU session 5 over non-3GPP access (the AMF has none there) and no other */
    service_request_with_status(ran_ue, amf_ue, 1 << 5);

    CHECK(was_released(7));
    CHECK(released_state == AMF_RELEASE_SM_CONTEXT_SERVICE_ACCEPT);
    CHECK(!s[2]->ma.up_non_3gpp);
    CHECK(!was_released(6) && !was_released(8) && !was_released(5));
    CHECK(s[1]->ma.up_3gpp && !s[1]->ma.up_non_3gpp);
    CHECK(s[3]->ma.up_3gpp && !s[3]->ma.up_non_3gpp);
    CHECK(num_released == 1 && num_ma_released == 0);
    /* the SMF is asked to release the resources over non-3GPP access of the MA PDU sessions 6 and 8, which have resources on both */
    CHECK(num_ma_released_non_3gpp == 2 && was_ma_released_non_3gpp(6) && was_ma_released_non_3gpp(8));
    CHECK(service_accepts == 1);

    teardown(gnb, ran_ue, amf_ue);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_23004ab6fded_notification_response_releases_the_sessions_the_ue_holds_inactive();
    test_92b9a79f250b_e11bb7612587_registration_releases_the_ma_pdu_sessions_the_ue_has_no_resources_for();
    test_e11bb7612587_registration_over_non_3gpp_access_releases_the_resources_of_that_access();
    test_f3da1d7bb6b2_5f692a5fe2ca_notification_response_releases_the_ma_pdu_sessions_over_3gpp_access();
    test_bcdba931542b_1030b45613b5_service_request_releases_the_ma_pdu_sessions_the_ue_has_no_resources_for();
    test_1030b45613b5_service_request_over_non_3gpp_access_releases_the_resources_of_that_access();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-notification-response: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
