/*
 * Unit tests of the paging of UEs in CM-IDLE (src/amf/ngap-path.c, src/amf/group-paging.c): that of one UE in its
 * Registration Area, and that of the group of a multicast MBS session, by MULTICAST GROUP PAGING or, in the NG-RAN nodes
 * without MBS, by PAGING. The NGAP messages the AMF sends are read back from the write queue of each gNB.
 * Runs on its own with `meson test amf-paging`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "namf-handler.h"
#include "sbi-path.h"
#include "ngap-path.h"
#include "gmm-handler.h"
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
    "    ue: 8192\n"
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
    "  mbs:\n"
    "    gnb_without_mbs: [0x63, 100]\n"
    "    paging_priority:\n"
    "      1: 1\n"
    "      2: 3\n"
    "    paging_strategy:\n"
    "      - 5qi: [1, 65]\n"
    "        arp: 2\n"
    "        attempts: 2\n"
    "        interval: 3\n"
    "      - 5qi: 65\n"
    "        attempts: 4\n"
    "        interval: 1\n"
    "      - arp: [1, 3]\n"
    "        attempts: 1\n"
    "        interval: 9\n"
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

/* A request on a recorded stream: the status of its answer */
static struct {
    ogs_sbi_stream_common_t common;
} test_stream;
static ogs_sbi_server_t test_server;
static ogs_sbi_server_actions_t test_server_actions;
static int test_status;

static bool test_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    test_status = response->status;
    ogs_sbi_response_free(response);
    return true;
}

static ogs_sbi_stream_t *test_stream_init(void)
{
    memset(&test_server_actions, 0, sizeof(test_server_actions));
    test_server_actions.send_response = test_send_response;
    memset(&test_server, 0, sizeof(test_server));
    test_server.actions = &test_server_actions;
    memset(&test_stream, 0, sizeof(test_stream));
    test_stream.common.server = &test_server;
    test_status = 0;
    return (ogs_sbi_stream_t *)&test_stream;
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

/* A MULTICAST GROUP PAGING: the MBS Service Area it has, and its paging areas */
typedef struct {
    int service_area;       /* NGAP_MBS_ServiceArea_PR */
    int num_of_area;
    struct {
        int num_of_tai, first_tac;
        int num_of_ue;      /* -1: no UE Paging List */
        struct {
            int index, drx;
        } ue[4];
    } area[4];
} group_paging_t;

static bool next_group_paging(amf_gnb_t *gnb, group_paging_t *paging)
{
    ogs_ngap_message_t pdu;
    NGAP_MulticastGroupPaging_t *msg = NULL;
    ogs_5gs_tai_t tai;
    int i, j, k;

    memset(paging, 0, sizeof(*paging));
    if (!sent_to_gnb(gnb, &pdu))
        return false;
    CHECK(pdu.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_MulticastGroupPaging);
    if (pdu.choice.initiatingMessage->procedureCode != NGAP_ProcedureCode_id_MulticastGroupPaging) {
        ogs_ngap_free(&pdu);
        return false;
    }
    msg = pdu.choice.initiatingMessage->value.choice.MulticastGroupPaging;
    for (i = 0; i < OGS_ASN_LIST_COUNT(msg->protocolIEs); i++) {
        NGAP_MulticastGroupPagingIEs_t *ie = OGS_ASN_LIST_GET(msg->protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_MBS_ServiceArea)
            paging->service_area = ie->value.choice.MBS_ServiceArea->present;
        if (ie->id != NGAP_ProtocolIE_ID_id_MulticastGroupPagingAreaList)
            continue;
        paging->num_of_area = ie->value.choice.MulticastGroupPagingAreaList->list.count;
        for (j = 0; j < paging->num_of_area && j < 4; j++) {
            NGAP_MulticastGroupPagingAreaItem_t *item =
                ie->value.choice.MulticastGroupPagingAreaList->list.array[j];

            paging->area[j].num_of_tai = item->multicastGroupPagingArea->mBS_AreaTAIList->list.count;
            ogs_ngap_ASN_to_5gs_tai(item->multicastGroupPagingArea->mBS_AreaTAIList->list.array[0], &tai);
            paging->area[j].first_tac = tai.tac.v;
            paging->area[j].num_of_ue = item->uE_PagingList ? item->uE_PagingList->list.count : -1;
            for (k = 0; k < paging->area[j].num_of_ue && k < 4; k++) {
                NGAP_UE_PagingItem_t *ue = item->uE_PagingList->list.array[k];
                uint8_t *buf = ue->uEIdentityIndexValue->choice.indexLength10.buf;

                paging->area[j].ue[k].index = (buf[0] << 2) | (buf[1] >> 6);
                paging->area[j].ue[k].drx = ue->pagingDRX ? *ue->pagingDRX : -1;
            }
        }
    }
    ogs_ngap_free(&pdu);
    return true;
}

static int num_notified;

bool __wrap_ogs_sbi_send_request_to_client(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data);
bool __wrap_ogs_sbi_send_request_to_client(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data)
{
    num_notified++;
    return true;
}

/* The PDU sessions the AMF asked the SMF to activate */
static int num_activated, activated_psi;

void __wrap_amf_sbi_send_activating_session(ran_ue_t *ran_ue, amf_sess_t *sess, int state);
void __wrap_amf_sbi_send_activating_session(ran_ue_t *ran_ue, amf_sess_t *sess, int state)
{
    num_activated++;
    activated_psi = sess->psi;
}

/* An EnableGroupReachability with this JSON; the status of the answer */
static int enable_group_reachability(const char *json)
{
    cJSON *item = cJSON_Parse(json);
    ogs_sbi_message_t message;

    ogs_assert(item);
    memset(&message, 0, sizeof(message));
    message.EnableGroupReachabilityReqData = OpenAPI_enable_group_reachability_req_data_parseFromJSON(item);
    cJSON_Delete(item);
    ogs_assert(message.EnableGroupReachabilityReqData);
    amf_namf_mt_handle_enable_group_reachability(test_stream_init(), &message);
    OpenAPI_enable_group_reachability_req_data_free(message.EnableGroupReachabilityReqData);
    return test_status;
}

static void end_group_pagings(void)
{
    amf_mbs_group_paging_t *paging = NULL;

    while ((paging = ogs_list_first(&amf_self()->amf_mbs_group_paging_list)))
        amf_mbs_group_paging_remove(paging);
}

#define PLMN "\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}"
#define TAI(__tac) "{" PLMN ",\"tac\":\"" __tac "\"}"
#define TMGI "\"tmgi\":{\"mbsServiceId\":\"000001\"," PLMN "}"
#define UES(__list) "\"ueInfoList\":[{\"ueList\":[" __list "]}]"
#define UE_1 "\"imsi-999700000000001\""
#define UE_2 "\"imsi-999700000000002\""
#define UE_3 "\"imsi-999700000000003\""
#define URI "\"reachabilityNotifyUri\":\"http://127.0.0.4:7777/reachable\""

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

/* TS 23.247 V19.3.0 clause 7.2.5.2: "the AMF figures out the paging area covering all the registration areas of those
 * UE(s), which need to be paged", with their list */
static void test_the_group_paging_has_the_areas_and_the_ues(void)
{
    amf_ue_t *ue_1 = add_idle_ue(gnb_1, 1, 1, 1024 + 5, 0), *ue_2 = add_idle_ue(gnb_1, 2, 3, 2048 + 1023, 3);
    amf_ue_t *ue_3 = add_idle_ue(gnb_1, 3, 12, 7, 1);
    group_paging_t paging;

    CHECK(enable_group_reachability("{" UES(UE_1 "," UE_2 "," UE_3) "," TMGI "," URI "}") == OGS_SBI_HTTP_STATUS_OK);

    /* the registration area of UE 1 and UE 2, in the gNBs with one of its TAIs */
    CHECK(next_group_paging(gnb_1, &paging));
    CHECK(paging.service_area == NGAP_MBS_ServiceArea_PR_NOTHING && paging.num_of_area == 1);
    CHECK(paging.area[0].num_of_tai == 3 && paging.area[0].num_of_ue == 2);
    CHECK((paging.area[0].ue[0].index == 5 && paging.area[0].ue[0].drx == -1 &&
           paging.area[0].ue[1].index == 1023 && paging.area[0].ue[1].drx == NGAP_PagingDRX_v128) ||
          (paging.area[0].ue[1].index == 5 && paging.area[0].ue[1].drx == -1 &&
           paging.area[0].ue[0].index == 1023 && paging.area[0].ue[0].drx == NGAP_PagingDRX_v128));
    CHECK(next_group_paging(gnb_3, &paging) && paging.num_of_area == 1 && paging.area[0].num_of_ue == 2);

    /* that of UE 3, of 20 TAIs: only the item with those of the gNB */
    CHECK(next_group_paging(gnb_30, &paging) && paging.num_of_area == 1);
    CHECK(paging.area[0].num_of_tai == 4 && paging.area[0].first_tac == 30);
    CHECK(paging.area[0].num_of_ue == 1 && paging.area[0].ue[0].index == 7);
    CHECK(paging.area[0].ue[0].drx == NGAP_PagingDRX_v32);
    CHECK(nothing_sent_to(gnb_1) && nothing_sent_to(gnb_3) && nothing_sent_to(gnb_30));

    while (!nothing_sent_to(gnb_99)) {
        paging_t each;
        CHECK(next_paging(gnb_99, &each));
    }
    end_group_pagings();
    amf_ue_remove(ue_1);
    amf_ue_remove(ue_2);
    amf_ue_remove(ue_3);
}

/* TS 23.247 V19.3.0 clause 7.2.5.2: "The paging area needs to be further restricted to be within the MBS service area if
 * received in step 3." */
static void test_the_paging_area_is_within_the_mbs_service_area(void)
{
    amf_ue_t *ue_1 = add_idle_ue(gnb_1, 1, 1, 5, 0), *ue_3 = add_idle_ue(gnb_1, 3, 12, 7, 0);
    group_paging_t paging;
    paging_t each;

    /* TAC 3, and a cell in TAC 31 */
    CHECK(enable_group_reachability("{" UES(UE_1 "," UE_3) "," TMGI "," URI ",\"mbsServiceArea\":{\"taiList\":[" TAI("000003")
                "],\"ncgiList\":[{\"tai\":" TAI("00001f") ",\"cellList\":[{" PLMN ",\"nrCellId\":\"000000010\"}]}]}}") ==
            OGS_SBI_HTTP_STATUS_OK);
    CHECK(nothing_sent_to(gnb_1));
    CHECK(next_group_paging(gnb_3, &paging));
    CHECK(paging.service_area == NGAP_MBS_ServiceArea_PR_locationindependent && paging.num_of_area == 1);
    CHECK(paging.area[0].num_of_tai == 1 && paging.area[0].first_tac == 3 && paging.area[0].ue[0].index == 5);
    CHECK(nothing_sent_to(gnb_30));     /* it has TAC 30 only */
    CHECK(next_paging(gnb_99, &each) && each.num_of_tai == 1 && each.first_tac == 3 && nothing_sent_to(gnb_99));
    end_group_pagings();

    /* one area for each Area Session ID: TAC 2 and TAC 30 */
    CHECK(enable_group_reachability("{" UES(UE_1 "," UE_3) "," TMGI "," URI ",\"mbsServiceAreaInfoList\":["
                "{\"areaSessionId\":1,\"mbsServiceArea\":{\"taiList\":[" TAI("000002") "]}},"
                "{\"areaSessionId\":2,\"mbsServiceArea\":{\"taiList\":[" TAI("00001e") "]}}]}") ==
            OGS_SBI_HTTP_STATUS_OK);
    CHECK(next_group_paging(gnb_30, &paging));
    CHECK(paging.service_area == NGAP_MBS_ServiceArea_PR_locationdependent && paging.num_of_area == 1);
    CHECK(paging.area[0].num_of_tai == 1 && paging.area[0].first_tac == 30 && paging.area[0].ue[0].index == 7);
    CHECK(next_paging(gnb_99, &each) && each.num_of_tai == 1 && each.first_tac == 2);
    CHECK(nothing_sent_to(gnb_1) && nothing_sent_to(gnb_3) && nothing_sent_to(gnb_99));
    end_group_pagings();

    /* nobody can be in the area: reported at once */
    num_notified = 0;
    CHECK(enable_group_reachability("{" UES(UE_1) "," TMGI "," URI ",\"mbsServiceArea\":{\"taiList\":[" TAI("00001e")
                "]}}") == OGS_SBI_HTTP_STATUS_OK);
    CHECK(nothing_sent_to(gnb_30) && num_notified == 1 && !ogs_list_first(&amf_self()->amf_mbs_group_paging_list));

    /* an area without cells and TAIs */
    CHECK(enable_group_reachability("{" UES(UE_1) "," TMGI ",\"mbsServiceArea\":{\"taiList\":[]}}") ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);

    amf_ue_remove(ue_1);
    amf_ue_remove(ue_3);
}

/* TS 23.247 V19.3.0 clause 7.2.5.2: "If the AMF knows that the NG-RAN node(s) do not support MBS based on configuration,
 * the AMF sends Paging message(s) to the NG-RAN node(s) per UE", with the priority that the operator gives to the ARP */
static void test_each_ue_is_paged_in_a_node_without_mbs(void)
{
    amf_ue_t *ue_1 = add_idle_ue(gnb_1, 1, 1, 0x11, 0), *ue_2 = add_idle_ue(gnb_1, 2, 3, 0x22, 4);
    group_paging_t group;
    paging_t paging[2];

    CHECK(enable_group_reachability("{" UES(UE_1 "," UE_2) "," TMGI "," URI ",\"5qi\":65,\"arp\":{\"priorityLevel\":2,"
                "\"preemptCap\":\"NOT_PREEMPT\",\"preemptVuln\":\"PREEMPTABLE\"}}") == OGS_SBI_HTTP_STATUS_OK);
    CHECK(next_paging(gnb_99, &paging[0]) && next_paging(gnb_99, &paging[1]) && nothing_sent_to(gnb_99));
    CHECK(paging[0].m_tmsi + paging[1].m_tmsi == 0x33 && paging[0].m_tmsi != paging[1].m_tmsi);
    CHECK(paging[0].drx + paging[1].drx == -1 + NGAP_PagingDRX_v256);
    CHECK(paging[0].num_of_tai == 3 && paging[1].num_of_tai == 3);
    CHECK(paging[0].priority == NGAP_PagingPriority_priolevel3 && paging[1].priority == NGAP_PagingPriority_priolevel3);
    CHECK(next_group_paging(gnb_1, &group) && nothing_sent_to(gnb_1));
    CHECK(next_group_paging(gnb_3, &group) && nothing_sent_to(gnb_3));
    end_group_pagings();

    /* an ARP to which the operator gives no priority */
    CHECK(enable_group_reachability("{" UES(UE_1) "," TMGI "," URI ",\"arp\":{\"priorityLevel\":9,"
                "\"preemptCap\":\"NOT_PREEMPT\",\"preemptVuln\":\"PREEMPTABLE\"}}") == OGS_SBI_HTTP_STATUS_OK);
    CHECK(next_paging(gnb_99, &paging[0]) && paging[0].priority == -1);
    CHECK(next_group_paging(gnb_1, &group) && next_group_paging(gnb_3, &group));
    end_group_pagings();

    amf_ue_remove(ue_1);
    amf_ue_remove(ue_2);
}

/* TS 23.247 V19.3.0 clause 6.12: "The AMF may take the received ARP and 5QI into consideration in paging
 * differentiation.", here the first strategy of the operator for them */
static void test_the_group_is_paged_with_the_strategy_of_the_session(void)
{
#define ARP(__level) ",\"arp\":{\"priorityLevel\":" #__level ",\"preemptCap\":\"NOT_PREEMPT\",\"preemptVuln\":\"PREEMPTABLE\"}"
    static const struct {
        const char *qos;
        int attempts, interval;
    } cases[] = {
        { ",\"5qi\":65" ARP(2), 2, 3 },
        { ",\"5qi\":1" ARP(2), 2, 3 },
        { ",\"5qi\":65" ARP(9), 4, 1 },
        { ",\"5qi\":65" ARP(1), 4, 1 },
        { ",\"5qi\":65", 4, 1 },
        { ",\"5qi\":9" ARP(3), 1, 9 },
        { ARP(1), 1, 9 },
        { ",\"5qi\":9" ARP(2), 3, 5 },
        { ",\"5qi\":1", 3, 5 },
        { "", 3, 5 },
    };
    amf_ue_t *amf_ue = add_idle_ue(gnb_1, 1, 1, 0x11, 0);
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        char json[512];
        amf_mbs_group_paging_t *paging = NULL;
        group_paging_t group;
        paging_t each;
        ogs_time_t left;
        int sent = 0;

        num_notified = 0;
        snprintf(json, sizeof(json), "{" UES(UE_1) "," TMGI "," URI "%s}", cases[i].qos);
        CHECK(enable_group_reachability(json) == OGS_SBI_HTTP_STATUS_OK);
        while ((paging = ogs_list_first(&amf_self()->amf_mbs_group_paging_list)) && sent < 10) {
            left = paging->timer->timeout - ogs_get_monotonic_time();
            CHECK(paging->timer->running && num_notified == 0);
            CHECK(left <= ogs_time_from_sec(cases[i].interval) && left > ogs_time_from_sec(cases[i].interval) - 500000);
            CHECK(next_group_paging(gnb_1, &group) && nothing_sent_to(gnb_1) && next_group_paging(gnb_3, &group));
            CHECK(next_paging(gnb_99, &each));
            sent++;
            amf_namf_mt_handle_group_paging_timeout(paging->id);
        }
        CHECK(sent == cases[i].attempts);
        CHECK(num_notified == 1 && nothing_sent_to(gnb_1));     /* it did not answer */
    }

    amf_ue_remove(amf_ue);
#undef ARP
}

/* The result of reading this amf.mbs section */
static int parse_mbs_config(const char *mbs)
{
    char yaml[512];
    yaml_document_t document, *saved = ogs_app()->document;
    yaml_parser_t parser;
    int rv;

    snprintf(yaml, sizeof(yaml), "amf: { mbs: { %s } }", mbs);
    ogs_assert(yaml_parser_initialize(&parser));
    yaml_parser_set_input_string(&parser, (const unsigned char *)yaml, strlen(yaml));
    ogs_assert(yaml_parser_load(&parser, &document));
    ogs_app()->document = &document;
    rv = amf_context_parse_config();
    ogs_app()->document = saved;
    yaml_document_delete(&document);
    yaml_parser_delete(&parser);
    return rv;
}

static void test_an_invalid_paging_strategy_is_refused(void)
{
    static const char *invalid[] = {
        "3",
        "{ attempts: 3 }",
        "{ interval: 3 }",
        "{ attempts: 0, interval: 3 }",
        "{ attempts: 101, interval: 3 }",
        "{ attempts: 3, interval: 0 }",
        "{ attempts: 3, interval: 3601 }",
        "{ attempts: 3, interval: 3, 5qi: 256 }",
        "{ attempts: 3, interval: 3, 5qi: [1, 1] }",
        "{ attempts: 3, interval: 3, 5qi: [] }",
        "{ attempts: 3, interval: 3, 5qi: { 1: 1 } }",
        "{ attempts: 3, interval: 3, arp: 0 }",
        "{ attempts: 3, interval: 3, arp: [1, 16] }",
        "{ attempts: 3, interval: 3, qfi: 1 }",
        "[{ attempts: 3, interval: 3 }, { attempts: 3 }]",
    };
    char mbs[128];
    int i, num = amf_self()->num_of_mbs_paging_strategy;

    for (i = 0; i < OGS_ARRAY_SIZE(invalid); i++) {
        snprintf(mbs, sizeof(mbs), "paging_strategy: %s", invalid[i]);
        if (parse_mbs_config(mbs) != OGS_ERROR) {
            failures++;
            fprintf(stderr, "FAIL %s:%d: accepted %s\n", __FILE__, __LINE__, invalid[i]);
        }
        checks++;
    }
    CHECK(amf_self()->num_of_mbs_paging_strategy == num + 1);   /* the first of the last list */

    CHECK(parse_mbs_config("paging_strategy: { attempts: 3, interval: 3, 5qi: 255, arp: 15 }") == OGS_OK);
    CHECK(amf_self()->num_of_mbs_paging_strategy == num + 2);
    amf_self()->num_of_mbs_paging_strategy = num;
}

/* More UEs than maxnoofUEsforPaging. TS 38.413 V19.4.0 clause 8.5.2.2: "If absent, the
 * NG-RAN node shall perform multicast group paging of the MBS session in all paging occasions" */
static void test_a_group_too_large_for_the_ue_paging_list(void)
{
    enum { NUM = 4097 };
    amf_ue_t **ue = ogs_calloc(NUM, sizeof(*ue));
    char *json = ogs_calloc(NUM, 32);
    group_paging_t group;
    paging_t paging;
    int i, len;

    ogs_assert(ue && json);
    len = sprintf(json, "{" TMGI "," URI ",\"ueInfoList\":[{\"ueList\":[");
    for (i = 0; i < NUM; i++) {
        ue[i] = add_idle_ue(gnb_1, i + 1, 1, i + 1, 0);
        len += sprintf(json + len, "%s\"imsi-99970%010d\"", i ? "," : "", i + 1);
    }
    strcpy(json + len, "]}]}");

    CHECK(enable_group_reachability(json) == OGS_SBI_HTTP_STATUS_OK);
    CHECK(next_group_paging(gnb_1, &group) && group.num_of_area == 1 && group.area[0].num_of_ue == -1);
    CHECK(next_group_paging(gnb_3, &group));
    amf_ue_remove(ue[NUM - 1]);
    while (!nothing_sent_to(gnb_99) && next_paging(gnb_99, &paging))
        ;
    amf_namf_mt_handle_group_paging_timeout(
            ((amf_mbs_group_paging_t *)ogs_list_first(&amf_self()->amf_mbs_group_paging_list))->id);
    CHECK(next_group_paging(gnb_1, &group) && group.area[0].num_of_ue == 4096);
    CHECK(next_group_paging(gnb_3, &group));
    while (!nothing_sent_to(gnb_99) && next_paging(gnb_99, &paging))
        ;
    end_group_pagings();

    for (i = 0; i < NUM - 1; i++)
        amf_ue_remove(ue[i]);
    ogs_free(ue);
    ogs_free(json);
}

/* TS 23.247 V19.3.0 clause 7.2.5.2: "Based on the received PDU Session ID in step 3, the AMF identifies the related SMF and
 * invokes Nsmf_PDUSession_UpdateSMContext request." or, with the address, it is notified instead */
static void test_the_session_of_a_paged_ue_is_activated(void)
{
    amf_ue_t *amf_ue = add_idle_ue(gnb_1, 1, 1, 0x11, 0);
    ran_ue_t *ran_ue = NULL;
    amf_sess_t *sess = amf_sess_add(amf_ue, 5);
    ogs_nas_5gs_service_request_t request;
    ogs_nas_5gs_registration_request_t registration;
    ogs_pkbuf_t *pkbuf = NULL;

    ogs_assert(sess);
    STORE_SESSION_CONTEXT(sess, "http://127.0.0.4:7777/nsmf-pdusession/v1/sm-contexts/1", "1");
    memset(&request, 0, sizeof(request));

    CHECK(enable_group_reachability("{\"ueInfoList\":[{\"ueList\":[" UE_1 "],\"pduSessionId\":5}]," TMGI "}") ==
            OGS_SBI_HTTP_STATUS_OK);
    ran_ue = ran_ue_add(gnb_1, 1);
    ogs_assert(ran_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    num_activated = 0;
    CHECK(gmm_handle_service_update(ran_ue, amf_ue, &request) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    CHECK(num_activated == 1 && activated_psi == 5);
    end_group_pagings();

    /* one the UE asks for itself is activated once */
    amf_ue_deassociate_ran_ue(amf_ue, ran_ue);
    CHECK(enable_group_reachability("{\"ueInfoList\":[{\"ueList\":[" UE_1 "],\"pduSessionId\":5}]," TMGI "}") ==
            OGS_SBI_HTTP_STATUS_OK);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    memset(&registration, 0, sizeof(registration));
    registration.presencemask = OGS_NAS_5GS_REGISTRATION_REQUEST_UPLINK_DATA_STATUS_PRESENT;
    registration.uplink_data_status.length = 2;
    registration.uplink_data_status.psi = 1 << (5 + 8);
    num_activated = 0;
    CHECK(gmm_handle_registration_update(ran_ue, amf_ue, &registration) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    CHECK(num_activated == 1);
    end_group_pagings();

    /* with the notification address the SMF is notified and does it */
    amf_ue_deassociate_ran_ue(amf_ue, ran_ue);
    CHECK(enable_group_reachability("{\"ueInfoList\":[{\"ueList\":[" UE_1 "],\"pduSessionId\":5}]," TMGI "," URI "}") ==
            OGS_SBI_HTTP_STATUS_OK);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    num_activated = num_notified = 0;
    CHECK(gmm_handle_service_update(ran_ue, amf_ue, &request) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    CHECK(num_activated == 0 && num_notified == 1);
    end_group_pagings();

    amf_ue_remove(amf_ue);
    ran_ue_remove(ran_ue);
    while ((pkbuf = ogs_list_first(&gnb_1->sctp.write_queue))) {
        ogs_list_remove(&gnb_1->sctp.write_queue, pkbuf);
        ogs_pkbuf_free(pkbuf);
    }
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
    gnb_99 = add_gnb(99, tac_99);       /* without MBS */

    test_a_ue_is_paged_in_its_registration_area();
    test_the_group_paging_has_the_areas_and_the_ues();
    test_the_paging_area_is_within_the_mbs_service_area();
    test_each_ue_is_paged_in_a_node_without_mbs();
    test_the_group_is_paged_with_the_strategy_of_the_session();
    test_an_invalid_paging_strategy_is_refused();
    test_a_group_too_large_for_the_ue_paging_list();
    test_the_session_of_a_paged_ue_is_activated();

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
