/*
 * Unit tests of the NAS messages that the timers of the AMF repeat (src/amf/nas-path.c, src/amf/gmm-sm.c), read back from the write queue of the
 * gNB. Runs on its own with `meson test amf-nas-repeat`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "nas-path.h"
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
    "  amf_name: open5gs-amf-test\n"
    "  time:\n"
    "    t3512:\n"
    "      value: 540\n";

static int amf_context_setup(void)
{
    char dir[] = "/tmp/amf-nas-repeat-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-nas-repeat", "-c", path, NULL };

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

/* A UE on an NG connection, in TAC 1, with a NAS security context and a new 5G-GUTI, and in the state */
static amf_ue_t *add_ue(amf_gnb_t *gnb, void *state)
{
    ran_ue_t *ran_ue = ran_ue_add(gnb, 1);
    amf_ue_t *amf_ue = NULL;

    ogs_assert(ran_ue);
    ogs_plmn_id_build(&ran_ue->saved.nr_tai.plmn_id, 999, 70, 2);
    ran_ue->saved.nr_tai.tac.v = 1;
    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    amf_ue_set_supi(amf_ue, (char *)"imsi-999700000000001");
    amf_ue->guami = &amf_self()->served_guami[0];
    amf_ue->nas.access_type = OGS_ACCESS_TYPE_3GPP;
    amf_ue->selected_int_algorithm = OGS_NAS_SECURITY_ALGORITHMS_128_NIA2;
    amf_ue->selected_enc_algorithm = OGS_NAS_SECURITY_ALGORITHMS_128_NEA2;
    memset(amf_ue->knas_int, 0x11, sizeof(amf_ue->knas_int));
    memset(amf_ue->knas_enc, 0x22, sizeof(amf_ue->knas_enc));
    amf_ue->security_context_available = 1;
    amf_ue_new_guti(amf_ue);
    OGS_FSM_TRAN(&amf_ue->sm, state);
    amf_ue->allowed_nssai.num_of_s_nssai = 1;
    amf_ue->allowed_nssai.s_nssai[0].sst = 1;
    amf_ue->allowed_nssai.s_nssai[0].sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    return amf_ue;
}

static void remove_ue(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    amf_ue_remove(amf_ue);
    if (ran_ue)
        ran_ue_remove(ran_ue);
}

/* === What the AMF sends === */

/* The NAS message of the next DOWNLINK NAS TRANSPORT for the gNB, NULL if there is none */
static ogs_pkbuf_t *nas_sent(amf_gnb_t *gnb)
{
    ogs_pkbuf_t *pkbuf = ogs_list_first(&gnb->sctp.write_queue), *nas = NULL;
    NGAP_DownlinkNASTransport_t *transport = NULL;
    ogs_ngap_message_t pdu;
    int i;

    if (!pkbuf)
        return NULL;
    ogs_list_remove(&gnb->sctp.write_queue, pkbuf);
    ogs_assert(ogs_ngap_decode(&pdu, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);
    if (pdu.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
            pdu.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_DownlinkNASTransport)
        transport = pdu.choice.initiatingMessage->value.choice.DownlinkNASTransport;
    for (i = 0; transport && i < OGS_ASN_LIST_COUNT(transport->protocolIEs); i++) {
        NGAP_DownlinkNASTransport_IEs_t *ie = OGS_ASN_LIST_GET(transport->protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_NAS_PDU) {
            nas = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
            ogs_assert(nas);
            ogs_pkbuf_reserve(nas, OGS_NAS_HEADROOM);
            ogs_pkbuf_put_data(nas, ie->value.choice.NAS_PDU->buf, ie->value.choice.NAS_PDU->size);
        }
    }
    ogs_ngap_free(&pdu);
    return nas;
}

/* The time passes: \p ms, at most, until something is sent to the gNB */
static void wait_timers(amf_gnb_t *gnb, int ms)
{
    for (; ms > 0 && !ogs_list_first(&gnb->sctp.write_queue); ms -= 10) {
        amf_event_t *e = NULL;

        ogs_msleep(10);
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
        while (ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK && e) {
            ogs_fsm_t sm;

            memset(&sm, 0, sizeof(sm));
            amf_state_operational(&sm, e);
            ogs_event_free(e);
            e = NULL;
        }
    }
}

static int send_configuration_update_command(amf_ue_t *amf_ue)
{
    gmm_configuration_update_command_param_t param;

    memset(&param, 0, sizeof(param));
    param.acknowledgement_requested = param.guti = 1;
    return nas_5gs_send_configuration_update_command(amf_ue, &param);
}

/* === Tests === */

typedef struct repeated_s {
    amf_timer_e timer;
    void *state;                /* of the UE when the timer expires */
    int (*send)(amf_ue_t *amf_ue);
    uint8_t message_type;
    uint8_t security_header_type;
    uint32_t first_count;       /* NAS COUNT of the first one */
} repeated_t;

/* The UE takes the message with this NAS COUNT: the sequence number, the MAC and, once deciphered, the plain message, that is left in nas */
static bool is_protected(amf_ue_t *amf_ue, ogs_pkbuf_t *nas, uint8_t security_header_type, uint32_t count)
{
    uint8_t mac[4], received[4];

    if (nas->len < 10 || nas->data[0] != OGS_NAS_EXTENDED_PROTOCOL_DISCRIMINATOR_5GMM || nas->data[1] != security_header_type ||
            nas->data[6] != (count & 0xff))
        return false;
    memcpy(received, nas->data + 2, sizeof(received));
    ogs_pkbuf_pull(nas, 6);
    ogs_nas_mac_calculate(amf_ue->selected_int_algorithm, amf_ue->knas_int, count, OGS_ACCESS_TYPE_3GPP, OGS_NAS_SECURITY_DOWNLINK_DIRECTION, nas, mac);
    ogs_pkbuf_pull(nas, 1);
    if (security_header_type == OGS_NAS_SECURITY_HEADER_INTEGRITY_PROTECTED_AND_CIPHERED)
        ogs_nas_encrypt(amf_ue->selected_enc_algorithm, amf_ue->knas_enc, count, OGS_ACCESS_TYPE_3GPP, OGS_NAS_SECURITY_DOWNLINK_DIRECTION, nas);
    return !memcmp(mac, received, sizeof(mac));
}

static int send_de_registration_request(amf_ue_t *amf_ue)
{
    return nas_5gs_send_de_registration_request(amf_ue, OpenAPI_deregistration_reason_REREGISTRATION_REQUIRED, 0);
}

/* TS 24.501 V19.8.0 clause 4.4.3.1: “After each new or retransmitted outbound SECURITY PROTECTED 5GS NAS MESSAGE message, the sender shall increase the NAS COUNT number by one” */
static void test_each_copy_has_another_nas_count(amf_gnb_t *gnb)
{
#define CIPHERED OGS_NAS_SECURITY_HEADER_INTEGRITY_PROTECTED_AND_CIPHERED
#define NEW_CONTEXT OGS_NAS_SECURITY_HEADER_INTEGRITY_PROTECTED_AND_NEW_SECURITY_CONTEXT
#define PLAIN OGS_NAS_SECURITY_HEADER_PLAIN_NAS_MESSAGE
#define COUNT 0x1ff             /* the sequence number is 0 in the second copy */
    static const repeated_t cases[] = {
        { AMF_TIMER_T3522, gmm_state_registered, send_de_registration_request, OGS_NAS_5GS_DEREGISTRATION_REQUEST_TO_UE, CIPHERED, COUNT },
        { AMF_TIMER_T3550, gmm_state_initial_context_setup, nas_5gs_send_registration_accept, OGS_NAS_5GS_REGISTRATION_ACCEPT, CIPHERED, COUNT },
        { AMF_TIMER_T3555, gmm_state_registered, send_configuration_update_command, OGS_NAS_5GS_CONFIGURATION_UPDATE_COMMAND, CIPHERED, COUNT },
        { AMF_TIMER_T3560, gmm_state_security_mode, nas_5gs_send_security_mode_command, OGS_NAS_5GS_SECURITY_MODE_COMMAND, NEW_CONTEXT, 0 },
        { AMF_TIMER_T3560, gmm_state_authentication, nas_5gs_send_authentication_request, OGS_NAS_5GS_AUTHENTICATION_REQUEST, PLAIN, COUNT },
        { AMF_TIMER_T3570, gmm_state_registered, nas_5gs_send_identity_request, OGS_NAS_5GS_IDENTITY_REQUEST, PLAIN, COUNT },
    };
    int i, copy;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(cases); i++) {
        const repeated_t *c = &cases[i];
        amf_ue_t *amf_ue = add_ue(gnb, c->state);
        ogs_pkbuf_t *first = NULL;

        amf_ue->dl_count = COUNT;
        CHECK(c->send(amf_ue) == OGS_OK);
        amf_ue->ul_count.i32 = 7;
        for (copy = 0; copy < 3; copy++) {
            ogs_pkbuf_t *nas = nas_sent(gnb);
            uint32_t count = c->first_count + copy;
            bool good = nas && (c->security_header_type == PLAIN || is_protected(amf_ue, nas, c->security_header_type, count)) &&
                nas->len > 2 && nas->data[1] == PLAIN && nas->data[2] == c->message_type &&
                (!first || (nas->len == first->len && !memcmp(nas->data, first->data, nas->len)));

            if (!good)
                fprintf(stderr, "copy %d of the message 0x%02x of %s\n", copy, c->message_type, amf_timer_get_name(c->timer));
            CHECK(good);
            CHECK(amf_ue->dl_count == (c->security_header_type == PLAIN ? COUNT : count + 1));
            if (!first)
                first = nas;
            else if (nas)
                ogs_pkbuf_free(nas);
            wait_timers(gnb, 200);
        }
        CHECK(amf_ue->ul_count.i32 == 7);
        if (first)
            ogs_pkbuf_free(first);
        remove_ue(amf_ue);
        while ((first = nas_sent(gnb)))
            ogs_pkbuf_free(first);
    }
}

/* TS 24.501 V19.8.0 clause 5.4.4.6: “This retransmission is repeated four times, i.e. on the fifth expiry of timer T3555, the procedure shall be aborted.” */
static void test_configuration_update_command_is_repeated(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, gmm_state_registered);
    ogs_pkbuf_t *nas;
    int num;

    CHECK(send_configuration_update_command(amf_ue) == OGS_OK);
    for (num = 0; (nas = nas_sent(gnb)); num++) {
        ogs_pkbuf_free(nas);
        wait_timers(gnb, 200);
    }
    CHECK(num == 5);
    CHECK(!amf_ue->t3555.pkbuf);

    /* the UE is gone when the timer expires */
    CHECK(send_configuration_update_command(amf_ue) == OGS_OK);
    ogs_pkbuf_free(nas_sent(gnb));
    ran_ue_remove(ran_ue_find_by_id(amf_ue->ran_ue_id));
    amf_ue->ran_ue_id = OGS_INVALID_POOL_ID;
    CHECK(amf_ue->t3555.pkbuf);
    wait_timers(gnb, 200);
    CHECK(!amf_ue->t3555.pkbuf);
    remove_ue(amf_ue);
}

int main(void)
{
    static const amf_timer_e timers[] = { AMF_TIMER_T3522, AMF_TIMER_T3550, AMF_TIMER_T3555, AMF_TIMER_T3560, AMF_TIMER_T3570 };
    amf_gnb_t *gnb = NULL;
    ogs_sockaddr_t *addr = NULL;
    int i;

    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }
    for (i = 0; i < (int)OGS_ARRAY_SIZE(timers); i++)
        amf_timer_cfg(timers[i])->duration = ogs_time_from_msec(20);

    addr = ogs_calloc(1, sizeof(*addr));
    ogs_assert(addr);
    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(1001);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 2;

    test_each_copy_has_another_nas_count(gnb);
    test_configuration_update_command_is_repeated(gnb);

    amf_gnb_remove(gnb);
    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-nas-repeat: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
