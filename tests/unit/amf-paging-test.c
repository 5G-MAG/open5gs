/*
 * Unit tests of the paging of a UE in CM-IDLE (src/amf/ngap-path.c). The NGAP messages the AMF sends are read back from
 * the write queue of each gNB.
 * Runs on its own with `meson test amf-paging`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "ngap-path.h"
#include "metrics.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* Two Registration Areas: TACs 1 to 3, and 20 TACs */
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
    "      tac: [1, 2, 3]\n"
    "  tai:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      tac: [10-25, 30-33]\n"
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
    char dir[] = "/tmp/amf-paging-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-paging", "-c", path, NULL };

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

/* A gNB with the gNB ID in the TACs, 0 at the end */
static amf_gnb_t *add_gnb(uint32_t gnb_id, const int *tac)
{
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));
    amf_gnb_t *gnb = NULL;
    int i;

    ogs_assert(addr);
    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(1000 + gnb_id);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 2;
    gnb->gnb_id = gnb_id;
    gnb->num_of_supported_ta_list = 0;
    for (i = 0; tac[i]; i++) {
        gnb->supported_ta_list[i].tac.v = tac[i];
        gnb->supported_ta_list[i].num_of_bplmn_list = 1;
        ogs_plmn_id_build(&gnb->supported_ta_list[i].bplmn_list[0].plmn_id, 999, 70, 2);
        gnb->num_of_supported_ta_list++;
    }
    return gnb;
}

/* A UE in CM-IDLE, last seen in the TAC, with this 5G-TMSI and DRX value */
static amf_ue_t *add_idle_ue(amf_gnb_t *gnb, int number, uint32_t tac, uint32_t m_tmsi, uint8_t drx)
{
    ran_ue_t *ran_ue = ran_ue_add(gnb, number);
    amf_ue_t *amf_ue = NULL;
    char supi[32];

    ogs_assert(ran_ue);
    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    ran_ue_remove(ran_ue);
    amf_ue->ran_ue_id = OGS_INVALID_POOL_ID;
    snprintf(supi, sizeof(supi), "imsi-99970%010d", number);
    amf_ue_set_supi(amf_ue, supi);
    ogs_plmn_id_build(&amf_ue->nr_tai.plmn_id, 999, 70, 2);
    amf_ue->nr_tai.tac.v = tac;
    amf_ue->current.guti.m_tmsi = m_tmsi;
    amf_ue->drx.value = drx;
    return amf_ue;
}

/* The next NGAP message that the AMF wrote for the gNB, decoded: false when there is none */
static bool sent_to_gnb(amf_gnb_t *gnb, ogs_ngap_message_t *pdu)
{
    ogs_pkbuf_t *pkbuf = ogs_list_first(&gnb->sctp.write_queue);

    if (!pkbuf)
        return false;
    ogs_list_remove(&gnb->sctp.write_queue, pkbuf);
    CHECK(ogs_ngap_decode(pdu, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);
    return true;
}

static bool nothing_sent_to(amf_gnb_t *gnb)
{
    return ogs_list_first(&gnb->sctp.write_queue) == NULL;
}

/* A PAGING: its 5G-TMSI, how many TAIs and the first TAC, the Paging DRX and the Paging Priority, -1 without them */
typedef struct {
    uint32_t m_tmsi;
    int num_of_tai, first_tac, drx, priority;
} paging_t;

static bool next_paging(amf_gnb_t *gnb, paging_t *paging)
{
    ogs_ngap_message_t pdu;
    NGAP_Paging_t *msg = NULL;
    ogs_5gs_tai_t tai;
    int i;

    memset(paging, 0, sizeof(*paging));
    paging->drx = paging->priority = -1;
    if (!sent_to_gnb(gnb, &pdu))
        return false;
    CHECK(pdu.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_Paging);
    if (pdu.choice.initiatingMessage->procedureCode != NGAP_ProcedureCode_id_Paging) {
        ogs_ngap_free(&pdu);
        return false;
    }
    msg = pdu.choice.initiatingMessage->value.choice.Paging;
    for (i = 0; i < OGS_ASN_LIST_COUNT(msg->protocolIEs); i++) {
        NGAP_PagingIEs_t *ie = OGS_ASN_LIST_GET(msg->protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_UEPagingIdentity) {
            ogs_asn_OCTET_STRING_to_uint32(
                    &ie->value.choice.UEPagingIdentity->choice.fiveG_S_TMSI->fiveG_TMSI, &paging->m_tmsi);
        } else if (ie->id == NGAP_ProtocolIE_ID_id_TAIListForPaging) {
            paging->num_of_tai = ie->value.choice.TAIListForPaging->list.count;
            ogs_ngap_ASN_to_5gs_tai(ie->value.choice.TAIListForPaging->list.array[0]->tAI, &tai);
            paging->first_tac = tai.tac.v;
        } else if (ie->id == NGAP_ProtocolIE_ID_id_PagingDRX) {
            paging->drx = *ie->value.choice.PagingDRX;
        } else if (ie->id == NGAP_ProtocolIE_ID_id_PagingPriority) {
            paging->priority = *ie->value.choice.PagingPriority;
        }
    }
    ogs_ngap_free(&pdu);
    return true;
}

static amf_gnb_t *gnb_1, *gnb_3, *gnb_30, *gnb_99;

/* TS 23.502 V19.10.0 clause 4.2.3.3: "(R)AN node(s) belonging to the Registration Area(s) in which the UE is registered"
 * get the PAGING, wherever in it the UE was last seen */
static void test_a_ue_is_paged_in_its_registration_area(void)
{
    amf_ue_t *amf_ue = add_idle_ue(gnb_1, 1, 1, 0x12345678, 0);
    paging_t paging;

    CHECK(ngap_send_paging(amf_ue) == OGS_OK);
    CHECK(next_paging(gnb_1, &paging) && paging.m_tmsi == 0x12345678 && paging.num_of_tai == 3 && paging.priority == -1);
    CHECK(next_paging(gnb_3, &paging) && paging.num_of_tai == 3);
    CHECK(next_paging(gnb_99, &paging) && paging.num_of_tai == 3);
    CHECK(nothing_sent_to(gnb_1) && nothing_sent_to(gnb_3) && nothing_sent_to(gnb_30));

    /* 20 TAIs, in messages of 16 at the most: the last four are those of the gNB */
    amf_ue->nr_tai.tac.v = 12;
    CHECK(ngap_send_paging(amf_ue) == OGS_OK);
    CHECK(next_paging(gnb_30, &paging) && paging.num_of_tai == 4 && paging.first_tac == 30);
    CHECK(nothing_sent_to(gnb_1) && nothing_sent_to(gnb_3) && nothing_sent_to(gnb_30));

    amf_ue_remove(amf_ue);
}

int main(void)
{
    static const int tac_1[] = { 1, 0 }, tac_3[] = { 40, 3, 0 }, tac_30[] = { 30, 0 }, tac_99[] = { 2, 3, 0 };

    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }
    gnb_1 = add_gnb(1, tac_1);
    gnb_3 = add_gnb(3, tac_3);
    gnb_30 = add_gnb(30, tac_30);
    gnb_99 = add_gnb(99, tac_99);

    test_a_ue_is_paged_in_its_registration_area();

    amf_gnb_remove(gnb_1);
    amf_gnb_remove(gnb_3);
    amf_gnb_remove(gnb_30);
    amf_gnb_remove(gnb_99);
    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-paging: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
