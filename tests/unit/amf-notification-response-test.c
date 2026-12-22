/*
 * Unit test of the NOTIFICATION RESPONSE handling of the AMF (src/amf/gmm-sm.c, gmm-handler.c): the PDU session status
 * of the UE makes the AMF release the PDU sessions that it holds but that the UE reports PDU SESSION INACTIVE, and
 * request the SMF to release them (the SMF then removes the UE from their multicast MBS sessions).
 *
 * Case of board 84: 23004ab6fded (card 370, shall). The sessions of multi-access PDU sessions (item b) are not covered:
 * open5gs has no MA PDU session.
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

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_23004ab6fded_notification_response_releases_the_sessions_the_ue_holds_inactive();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-notification-response: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
