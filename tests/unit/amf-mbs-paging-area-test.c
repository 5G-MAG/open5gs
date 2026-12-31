/*
 * Unit tests of the paging area of the Multicast Group Paging that the AMF builds for the CM-IDLE UEs of an
 * EnableGroupReachability request (src/amf/namf-handler.c): the registration areas of the UEs, restricted to the MBS service
 * area when the request has one.
 *
 * Cases of board 84: 39471c6a373a (the paging area covers all the registration areas of the CM-IDLE UEs and is restricted to
 * the MBS service area; the message gives the UE list and the MBS service area; a node without MBS is paged for each UE),
 * 3c701f1a66af (mbsServiceArea), 4e66f3395c59 (mbsServiceAreaInfoList).
 *
 * Self-contained (its own main): `meson test amf-mbs-paging-area`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "namf-build.h"
#include "namf-handler.h"
#include "ngap-build.h"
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
    "  mbs:\n"
    "    gnb_ids_without_mbs: [ 7, 0x10 ]\n"
    "    paging_strategy:\n"
    "      - five_qi: [ 1, 2 ]\n"
    "        retransmissions: 2\n"
    "        interval: 5\n"
    "        paging_priority: 2\n"
    "      - arp_priority_level: [ 1, 2 ]\n"
    "        retransmissions: 1\n"
    "        interval: 3\n"
    "        paging_priority: 1\n"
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
    "      tac: 10\n"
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
    char dir[] = "/tmp/amf-mbs-paging-area-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbs-paging-area", "-c", path, NULL };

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


static ogs_5gs_tai_t make_tai(uint32_t tac)
{
    ogs_5gs_tai_t tai;

    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&tai.plmn_id, 999, 70, 2);
    tai.tac.v = tac;
    return tai;
}

static bool paging_has(const amf_mt_paging_t *paging, uint32_t tac)
{
    int num = 0, i;
    const ogs_5gs_tai_t *tais = amf_namf_mt_paging_tais(paging, &num);

    for (i = 0; i < num; i++)
        if (tais[i].tac.v == tac)
            return true;
    return false;
}

static int paging_num(const amf_mt_paging_t *paging)
{
    int num = 0;

    amf_namf_mt_paging_tais(paging, &num);
    return num;
}

/* An EnableGroupReachability request as the AMF receives it, from its JSON */
static OpenAPI_enable_group_reachability_req_data_t *request_from(const char *extra)
{
    char text[2400];
    cJSON *json;
    OpenAPI_enable_group_reachability_req_data_t *request;

    snprintf(text, sizeof(text),
            "{\"ueInfoList\":[{\"ueList\":[\"imsi-999700000000001\"]}],"
            "\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}%s%s}",
            extra ? "," : "", extra ? extra : "");
    json = cJSON_Parse(text);
    request = json ? OpenAPI_enable_group_reachability_req_data_parseFromJSON(json) : NULL;
    if (json) cJSON_Delete(json);
    return request;
}

#define TAI_JSON(tac) "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"" tac "\"}"

/*
 * TS 23.247 V19.3.0 clause 7.2.5.2: “If AMF determines that there are UEs in CM-IDLE state and involved in the multicast MBS Session, the AMF figures out the paging area covering all the registration areas of those UE(s), which need to be paged. The paging area needs to be further restricted to be within the MBS service area if received in step 3.”
 */
static void test_39471c6a373a_paging_area_is_the_registration_areas(void)
{
    ogs_5gs_tai_t area[8], ue;
    int n;

    /* the served TAI entry that holds the TAI of a UE is its registration area (TACs 1, 2 and 3; 10 is another one) */
    ue = make_tai(2);
    n = amf_registration_area_tais(&ue, area, 8);
    CHECK(n == 3);
    ue = make_tai(10);
    n = amf_registration_area_tais(&ue, area, 8);
    CHECK(n == 1 && area[0].tac.v == 10);
    ue = make_tai(99);
    CHECK(amf_registration_area_tais(&ue, area, 8) == -1);
    ue = make_tai(1);
    CHECK(amf_registration_area_tais(&ue, area, 2) == 2);

    {
        OpenAPI_enable_group_reachability_req_data_t *request = request_from(NULL);
        amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 8);

        CHECK(request && paging);
        /* a UE last seen in TAC 2 pages the three TACs of its registration area, not only the TAC it was last seen in */
        ue = make_tai(2);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
        CHECK(paging_num(paging) == 3 && paging_has(paging, 1) && paging_has(paging, 2) && paging_has(paging, 3));
        /* another UE of the same registration area adds nothing */
        ue = make_tai(3);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
        CHECK(paging_num(paging) == 3);
        /* a UE of another registration area adds that one */
        ue = make_tai(10);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
        CHECK(paging_num(paging) == 4 && paging_has(paging, 10));
        /* a UE whose TAI no served TAI holds is paged where it was last seen */
        ue = make_tai(99);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
        CHECK(paging_num(paging) == 5 && paging_has(paging, 99));
        amf_namf_mt_paging_free(paging);
        OpenAPI_enable_group_reachability_req_data_free(request);
    }

    /* the area cannot hold more TAIs than the NGAP message can: the UE that does not fit is not paged */
    {
        OpenAPI_enable_group_reachability_req_data_t *request = request_from(NULL);
        amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 2);

        ue = make_tai(2);
        CHECK(!amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
        CHECK(paging_num(paging) <= 2);
        amf_namf_mt_paging_free(paging);
        OpenAPI_enable_group_reachability_req_data_free(request);
    }
}

/*
 * TS 23.247 V19.3.0 clause 7.2.5.2: “The paging area needs to be further restricted to be within the MBS service area if received in step 3.”
 *
 * TS 29.518 V19.8.0 clause 6.3.6.2.7: “MBS Service Area for a local MBS session”
 */
static void test_3c701f1a66af_paging_area_is_inside_the_service_area(void)
{
    ogs_5gs_tai_t ue;

    {   /* a TAI list: of the registration area of TACs 1, 2 and 3 only TAC 2 is inside */
        OpenAPI_enable_group_reachability_req_data_t *request =
                request_from("\"mbsServiceArea\":{\"taiList\":[" TAI_JSON("000002") "]}");
        amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 8);

        CHECK(request && request->mbs_service_area);
        ue = make_tai(1);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
        CHECK(paging_num(paging) == 1 && paging_has(paging, 2));
        /* a UE whose registration area has nothing inside the area is not paged at all */
        ue = make_tai(10);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
        CHECK(paging_num(paging) == 1 && !paging_has(paging, 10));
        amf_namf_mt_paging_free(paging);
        OpenAPI_enable_group_reachability_req_data_free(request);
    }
    {   /* the TAI that comes with a cell of the NCGI list counts as well */
        OpenAPI_enable_group_reachability_req_data_t *request = request_from(
                "\"mbsServiceArea\":{\"ncgiList\":[{\"tai\":" TAI_JSON("000003") ",\"cellList\":["
                "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"nrCellId\":\"000000010\"}]}]}");
        amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 8);

        CHECK(request && request->mbs_service_area);
        ue = make_tai(1);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
        CHECK(paging_num(paging) == 1 && paging_has(paging, 3));
        amf_namf_mt_paging_free(paging);
        OpenAPI_enable_group_reachability_req_data_free(request);
    }
    {   /* an area that names no TAI does not narrow the choice */
        OpenAPI_enable_group_reachability_req_data_t *request = request_from("\"mbsServiceArea\":{}");
        amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 8);

        ue = make_tai(1);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
        CHECK(paging_num(paging) == 3);
        amf_namf_mt_paging_free(paging);
        OpenAPI_enable_group_reachability_req_data_free(request);
    }
}

/*
 * TS 29.518 V19.8.0 clause 6.3.6.2.7: “List of MBS Service Area and related Area Session ID for location dependent content.”
 *
 * TS 23.247 V19.3.0 clause 7.2.5.2: “The paging area needs to be further restricted to be within the MBS service area if received in step 3.”
 */
static void test_4e66f3395c59_paging_area_is_inside_the_areas_of_the_list(void)
{
    ogs_5gs_tai_t ue;
    OpenAPI_enable_group_reachability_req_data_t *request = request_from(
            "\"mbsServiceAreaInfoList\":[{\"areaSessionId\":1,\"mbsServiceArea\":{\"taiList\":[" TAI_JSON("000001") "]}},"
            "{\"areaSessionId\":2,\"mbsServiceArea\":{\"taiList\":[" TAI_JSON("00000A") "]}}]");
    amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 8);

    CHECK(request && request->mbs_service_area_info_list && request->mbs_service_area_info_list->count == 2);
    /* the service area of a location dependent session is the union of the areas of the list */
    ue = make_tai(3);
    CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
    ue = make_tai(10);
    CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
    CHECK(paging_num(paging) == 2 && paging_has(paging, 1) && paging_has(paging, 10));
    amf_namf_mt_paging_free(paging);
    OpenAPI_enable_group_reachability_req_data_free(request);
}

/* The MULTICAST GROUP PAGING messages that the AMF handed to the senders, with the node each went to */
static struct { amf_gnb_t *gnb; ogs_pkbuf_t *pkbuf; } sent[16];
static int num_sent;

static int record_sender(amf_gnb_t *gnb, ogs_pkbuf_t *pkbuf)
{
    if (num_sent < (int)OGS_ARRAY_SIZE(sent)) {
        sent[num_sent].gnb = gnb;
        sent[num_sent++].pkbuf = pkbuf;
    } else
        ogs_pkbuf_free(pkbuf);
    return OGS_OK;
}

static void forget_sent(void)
{
    while (num_sent > 0)
        ogs_pkbuf_free(sent[--num_sent].pkbuf);
}

static amf_gnb_t *add_gnb(uint32_t gnb_id, int num_of_tacs, const uint32_t *tacs)
{
    amf_gnb_t *gnb = ogs_calloc(1, sizeof(*gnb));
    int i;

    gnb->gnb_id = gnb_id;
    gnb->id = (ogs_pool_id_t)gnb_id;
    gnb->num_of_supported_ta_list = num_of_tacs;
    for (i = 0; i < num_of_tacs; i++) {
        gnb->supported_ta_list[i].tac.v = tacs[i];
        gnb->supported_ta_list[i].num_of_bplmn_list = 1;
        ogs_plmn_id_build(&gnb->supported_ta_list[i].bplmn_list[0].plmn_id, 999, 70, 2);
    }
    ogs_list_add(&amf_self()->gnb_list, gnb);
    return gnb;
}

static void remove_gnb(amf_gnb_t *gnb)
{
    ogs_list_remove(&amf_self()->gnb_list, gnb);
    ogs_free(gnb);
}

/* The MULTICAST GROUP PAGING of \p pkbuf, decoded into \p pdu (to be freed by the caller) */
static NGAP_MulticastGroupPaging_t *decode_group_paging(ogs_pkbuf_t *pkbuf, NGAP_NGAP_PDU_t *pdu)
{
    memset(pdu, 0, sizeof(*pdu));
    if (ogs_ngap_decode(pdu, pkbuf) != OGS_OK)
        return NULL;
    if (pdu->present != NGAP_NGAP_PDU_PR_initiatingMessage ||
            pdu->choice.initiatingMessage->procedureCode != NGAP_ProcedureCode_id_MulticastGroupPaging)
        return NULL;
    return pdu->choice.initiatingMessage->value.choice.MulticastGroupPaging;
}

static NGAP_MulticastGroupPagingIEs_t *group_paging_ie(NGAP_MulticastGroupPaging_t *message, long id)
{
    int i;

    for (i = 0; message && i < OGS_ASN_LIST_COUNT(message->protocolIEs); i++) {
        NGAP_MulticastGroupPagingIEs_t *ie = OGS_ASN_LIST_GET(message->protocolIEs, i);

        if (ie->id == id)
            return ie;
    }
    return NULL;
}

/* The UE Identity Index Values of the UE Paging List of the area item \p item, in order; -1 when the item has no list */
static int paging_list_ue_ids(NGAP_MulticastGroupPaging_t *message, int item, int *ue_ids, int max)
{
    NGAP_MulticastGroupPagingIEs_t *ie = group_paging_ie(message, NGAP_ProtocolIE_ID_id_MulticastGroupPagingAreaList);
    NGAP_MulticastGroupPagingAreaItem_t *area_item = NULL;
    int i;

    if (!ie || item >= ie->value.choice.MulticastGroupPagingAreaList->list.count)
        return -1;
    area_item = ie->value.choice.MulticastGroupPagingAreaList->list.array[item];
    if (!area_item->uE_PagingList)
        return -1;
    for (i = 0; i < area_item->uE_PagingList->list.count && i < max; i++) {
        const BIT_STRING_t *index = &area_item->uE_PagingList->list.array[i]->uEIdentityIndexValue->choice.indexLength10;

        ue_ids[i] = (index->buf[0] << 2) | (index->buf[1] >> 6);
    }
    return area_item->uE_PagingList->list.count;
}

/*
 * TS 23.247 V19.3.0 clause 7.2.5.2: "The AMF sends a Multicast Group paging request message to the NG-RAN node(s) belonging to
 * this Multicast Paging Area with the involved UE list and TMGI as the identifier to be paged if the related NG-RAN node(s)
 * support MBS."
 *
 * TS 38.413 V19.4.0 clause 8.5.2.2: "If the UE Paging List IE is included in the MULTICAST GROUP PAGING message, the NG-RAN node
 * shall, if supported, use it according to TS 38.304 [12]."
 *
 * TS 38.304 V19.3.0 clause 7.1: "- 5G-S-TMSI mod 1024"
 */
static void test_39471c6a373a_the_group_paging_lists_the_ues_of_each_paging_area(void)
{
    static const uint32_t tacs_a[] = { 1, 2, 3, 10 };
    uint32_t tacs_b[10], tacs_c[10];
    ogs_tmgi_t tmgi;
    ogs_5gs_tai_t ue;
    OpenAPI_enable_group_reachability_req_data_t *request = request_from(NULL);
    amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 1024);
    amf_gnb_t *a, *b, *c;
    NGAP_NGAP_PDU_t pdu;
    NGAP_MulticastGroupPaging_t *message;
    int ue_ids[32], n, i;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)"000001";
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    for (i = 0; i < 10; i++) {
        tacs_b[i] = 100 + i;
        tacs_c[i] = 110 + i;
    }
    a = add_gnb(1, 4, tacs_a);
    amf_namf_mbs_comm_set_ngap_sender(record_sender);

    /* A and C have the same 5G-S-TMSI mod 1024 (0x12345678 mod 1024 is 632), B has 6: the value is listed once */
    ue = make_tai(2);
    CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 0x12345678, 0));
    ue = make_tai(10);
    CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1030, 0));
    ue = make_tai(3);
    CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 0x12345678 + 1024, 0));
    CHECK(amf_namf_mt_page(&tmgi, paging) == OGS_OK);
    CHECK(num_sent == 1 && sent[0].gnb == a);
    message = num_sent ? decode_group_paging(sent[0].pkbuf, &pdu) : NULL;
    CHECK(message != NULL);
    n = paging_list_ue_ids(message, 0, ue_ids, 32);
    CHECK(n == 2 && ue_ids[0] == 632 && ue_ids[1] == 6);
    if (message)
        ogs_ngap_free(&pdu);
    forget_sent();
    amf_namf_mt_paging_free(paging);

    /* a paging area of 20 TAIs is two area items (16 and 4 TAIs): each lists the UEs of its TAIs */
    paging = amf_namf_mt_paging_create(request, 1024);
    b = add_gnb(2, 10, tacs_b);
    c = add_gnb(3, 10, tacs_c);
    for (i = 0; i < 20; i++) {
        ue = make_tai(100 + i);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 2000 + i, 0));
    }
    CHECK(amf_namf_mt_page(&tmgi, paging) == OGS_OK);
    CHECK(num_sent == 2 && sent[0].gnb == b && sent[1].gnb == c);
    message = num_sent ? decode_group_paging(sent[0].pkbuf, &pdu) : NULL;
    CHECK(message != NULL);
    n = paging_list_ue_ids(message, 0, ue_ids, 32);
    CHECK(n == 16 && ue_ids[0] == 976 && ue_ids[15] == 991);
    n = paging_list_ue_ids(message, 1, ue_ids, 32);
    CHECK(n == 4 && ue_ids[0] == 992 && ue_ids[3] == 995);
    if (message)
        ogs_ngap_free(&pdu);
    forget_sent();
    amf_namf_mt_paging_free(paging);

    amf_namf_mbs_comm_set_ngap_sender(NULL);
    remove_gnb(a);
    remove_gnb(b);
    remove_gnb(c);
    OpenAPI_enable_group_reachability_req_data_free(request);
}

/*
 * TS 38.413 V19.4.0 clause 8.5.2.2: "If the MBS Service Area IE is included in the MULTICAST GROUP PAGING message, the NG-RAN node
 * shall take it into account during multicast group paging, as specified in TS 23.247 [44]."
 *
 * TS 23.247 V19.3.0 clause 7.2.5.2: "The paging area needs to be further restricted to be within the MBS service area if
 * received in step 3."
 */
static void test_39471c6a373a_the_group_paging_gives_the_mbs_service_area(void)
{
    static const uint32_t tacs[] = { 1, 2, 3, 10 };
    ogs_tmgi_t tmgi;
    ogs_5gs_tai_t ue = make_tai(1);
    amf_gnb_t *gnb = add_gnb(1, 4, tacs);
    OpenAPI_enable_group_reachability_req_data_t *request;
    amf_mt_paging_t *paging;
    NGAP_NGAP_PDU_t pdu;
    NGAP_MulticastGroupPaging_t *message;
    NGAP_MulticastGroupPagingIEs_t *ie;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)"000001";
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    amf_namf_mbs_comm_set_ngap_sender(record_sender);

    /* a request without an MBS service area: the message has none */
    request = request_from(NULL);
    paging = amf_namf_mt_paging_create(request, 1024);
    CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
    CHECK(amf_namf_mt_page(&tmgi, paging) == OGS_OK && num_sent == 1);
    message = num_sent ? decode_group_paging(sent[0].pkbuf, &pdu) : NULL;
    CHECK(message && !group_paging_ie(message, NGAP_ProtocolIE_ID_id_MBS_ServiceArea));
    if (message)
        ogs_ngap_free(&pdu);
    forget_sent();
    amf_namf_mt_paging_free(paging);
    OpenAPI_enable_group_reachability_req_data_free(request);

    /* mbsServiceArea: the one area, not location dependent */
    request = request_from("\"mbsServiceArea\":{\"taiList\":[" TAI_JSON("000002") "]}");
    paging = amf_namf_mt_paging_create(request, 1024);
    CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
    CHECK(amf_namf_mt_page(&tmgi, paging) == OGS_OK && num_sent == 1);
    message = num_sent ? decode_group_paging(sent[0].pkbuf, &pdu) : NULL;
    ie = group_paging_ie(message, NGAP_ProtocolIE_ID_id_MBS_ServiceArea);
    CHECK(ie && ie->value.choice.MBS_ServiceArea->present == NGAP_MBS_ServiceArea_PR_locationindependent);
    if (ie && ie->value.choice.MBS_ServiceArea->present == NGAP_MBS_ServiceArea_PR_locationindependent) {
        NGAP_MBS_ServiceAreaInformation_t *info = ie->value.choice.MBS_ServiceArea->choice.locationindependent;

        CHECK(info->mBS_ServiceAreaTAIList && info->mBS_ServiceAreaTAIList->list.count == 1);
    }
    if (message)
        ogs_ngap_free(&pdu);
    forget_sent();
    amf_namf_mt_paging_free(paging);
    OpenAPI_enable_group_reachability_req_data_free(request);

    /* mbsServiceAreaInfoList: each area with its Area Session ID, location dependent */
    request = request_from(
            "\"mbsServiceAreaInfoList\":[{\"areaSessionId\":1,\"mbsServiceArea\":{\"taiList\":[" TAI_JSON("000001") "]}},"
            "{\"areaSessionId\":2,\"mbsServiceArea\":{\"taiList\":[" TAI_JSON("00000A") "]}}]");
    paging = amf_namf_mt_paging_create(request, 1024);
    CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
    CHECK(amf_namf_mt_page(&tmgi, paging) == OGS_OK && num_sent == 1);
    message = num_sent ? decode_group_paging(sent[0].pkbuf, &pdu) : NULL;
    ie = group_paging_ie(message, NGAP_ProtocolIE_ID_id_MBS_ServiceArea);
    CHECK(ie && ie->value.choice.MBS_ServiceArea->present == NGAP_MBS_ServiceArea_PR_locationdependent);
    if (ie && ie->value.choice.MBS_ServiceArea->present == NGAP_MBS_ServiceArea_PR_locationdependent) {
        NGAP_MBS_ServiceAreaInformationList_t *list = ie->value.choice.MBS_ServiceArea->choice.locationdependent;

        CHECK(list->list.count == 2);
        CHECK(list->list.count == 2 && list->list.array[0]->mBS_AreaSessionID == 1 &&
                list->list.array[1]->mBS_AreaSessionID == 2);
    }
    if (message)
        ogs_ngap_free(&pdu);
    forget_sent();
    amf_namf_mt_paging_free(paging);
    OpenAPI_enable_group_reachability_req_data_free(request);

    amf_namf_mbs_comm_set_ngap_sender(NULL);
    remove_gnb(gnb);
}

/* A registered UE with the 5G-TMSI \p m_tmsi, last seen in the TA with the TAC \p tac, on an NG connection of \p gnb */
static amf_ue_t *add_ue(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, uint32_t m_tmsi, uint32_t tac)
{
    ran_ue_t *ran_ue = ran_ue_add(gnb, ran_ue_ngap_id);
    amf_ue_t *amf_ue = NULL;

    ogs_assert(ran_ue);
    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue->current.guti.m_tmsi = m_tmsi;
    amf_ue->nr_tai = make_tai(tac);
    return amf_ue;
}

static void remove_ue(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    amf_ue_remove(amf_ue);
    if (ran_ue)
        ran_ue_remove(ran_ue);
}

/* The procedure code of the NGAP message \p pkbuf, -1 if it is not an initiating message; of a Paging the number of the TAIs of its
 * TAI list, the 5G-TMSI and the Paging Priority level (left as it is when there is none) */
static int paging_procedure(ogs_pkbuf_t *pkbuf, int *num_of_tai, uint32_t *m_tmsi, int *priority)
{
    NGAP_NGAP_PDU_t pdu;
    int procedure = -1, i;

    memset(&pdu, 0, sizeof(pdu));
    if (ogs_ngap_decode(&pdu, pkbuf) != OGS_OK)
        return -1;
    if (pdu.present == NGAP_NGAP_PDU_PR_initiatingMessage) {
        procedure = pdu.choice.initiatingMessage->procedureCode;
        if (procedure == NGAP_ProcedureCode_id_Paging) {
            NGAP_Paging_t *paging = pdu.choice.initiatingMessage->value.choice.Paging;

            for (i = 0; i < OGS_ASN_LIST_COUNT(paging->protocolIEs); i++) {
                NGAP_PagingIEs_t *ie = OGS_ASN_LIST_GET(paging->protocolIEs, i);

                if (ie->id == NGAP_ProtocolIE_ID_id_TAIListForPaging)
                    *num_of_tai = ie->value.choice.TAIListForPaging->list.count;
                else if (ie->id == NGAP_ProtocolIE_ID_id_PagingPriority)
                    *priority = *ie->value.choice.PagingPriority + 1;
                else if (ie->id == NGAP_ProtocolIE_ID_id_UEPagingIdentity)
                    ogs_asn_OCTET_STRING_to_uint32(
                            &ie->value.choice.UEPagingIdentity->choice.fiveG_S_TMSI->fiveG_TMSI, m_tmsi);
            }
        }
    }
    ogs_ngap_free(&pdu);
    return procedure;
}

/*
 * TS 23.247 V19.3.0 clause 7.2.5.2: "If the AMF knows that the NG-RAN node(s) do not support MBS based on configuration, the AMF sends
 * Paging message(s) to the NG-RAN node(s) per UE as described in step 4b in clause 4.2.3.3 of TS 23.502 [6]."
 *
 * TS 23.502 V19.10.0 clause 4.2.3.3: "the AMF sends a Paging message (NAS ID for paging, Registration Area list, Paging DRX length,
 * Paging Priority, access associated to the PDU Session, Enhanced Coverage Restricted information, WUS Assistance Information) to
 * (R)AN node(s) belonging to the Registration Area(s) in which the UE is registered"
 */
static void test_39471c6a373a_a_node_without_mbs_is_paged_for_each_ue(void)
{
    static const uint32_t tacs_mbs[] = { 1, 2, 3, 10 }, tacs_plain[] = { 3, 10 };
    ogs_tmgi_t tmgi;
    OpenAPI_enable_group_reachability_req_data_t *request = request_from(NULL);
    amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 1024);
    amf_gnb_t *with_mbs = add_gnb(1, 4, tacs_mbs), *without = add_gnb(7, 2, tacs_plain), *without_hex = add_gnb(0x10, 1, tacs_plain);
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));
    amf_gnb_t *ue_gnb = NULL;
    amf_ue_t *a, *b;
    ogs_5gs_tai_t tai;
    int i, to_without = 0, to_without_hex = 0, to_with = 0, groups = 0, groups_to_plain = 0, pagings = 0;
    int num_of_tai[8];
    uint32_t m_tmsi[8];

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)"000001";
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);

    /* the UEs are on the connection of a node that serves no TA of the paging */
    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(1001);
    ue_gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(ue_gnb);
    ue_gnb->max_num_of_ostreams = 2;
    a = add_ue(ue_gnb, 1, 0x1111, 2);
    b = add_ue(ue_gnb, 2, 0x2222, 10);

    CHECK(!amf_gnb_without_mbs(with_mbs) && amf_gnb_without_mbs(without) && amf_gnb_without_mbs(without_hex));

    tai = make_tai(2);
    CHECK(amf_namf_mt_paging_add_ue(paging, &tai, a->current.guti.m_tmsi, a->id));
    tai = make_tai(10);
    CHECK(amf_namf_mt_paging_add_ue(paging, &tai, b->current.guti.m_tmsi, b->id));
    amf_namf_mbs_comm_set_ngap_sender(record_sender);
    CHECK(amf_namf_mt_page(&tmgi, paging) == OGS_OK);

    /* a node that supports MBS gets the Multicast Group Paging, the nodes that do not get a Paging for each UE of their TAs */
    for (i = 0; i < num_sent; i++) {
        int n = 0;
        uint32_t t = 0;
        int priority = 0;
        int procedure = paging_procedure(sent[i].pkbuf, &n, &t, &priority);

        if (procedure == NGAP_ProcedureCode_id_MulticastGroupPaging) {
            if (sent[i].gnb == with_mbs)
                groups++;
            else
                groups_to_plain++;
        } else if (procedure == NGAP_ProcedureCode_id_Paging) {
            if (sent[i].gnb == without)
                to_without++;
            else if (sent[i].gnb == without_hex)
                to_without_hex++;
            else if (sent[i].gnb == with_mbs)
                to_with++;
            if (pagings < 8) {
                num_of_tai[pagings] = n;
                m_tmsi[pagings] = t;
            }
            pagings++;
        }
    }
    CHECK(groups == 1 && groups_to_plain == 0 && to_with == 0);
    /* the node of TACs 3 and 10 has both UEs, the node of TAC 3 the one that is registered in TACs 1, 2 and 3 */
    CHECK(to_without == 2 && to_without_hex == 1 && pagings == 3);
    /* the Registration Area list of the Paging of a UE: TACs 1, 2 and 3 for the UE last seen in 2, TAC 10 for the other */
    CHECK(pagings == 3 && m_tmsi[0] == 0x1111 && num_of_tai[0] == 3 && m_tmsi[1] == 0x2222 && num_of_tai[1] == 1 &&
            m_tmsi[2] == 0x1111 && num_of_tai[2] == 3);
    forget_sent();

    amf_namf_mbs_comm_set_ngap_sender(NULL);
    amf_namf_mt_paging_free(paging);
    OpenAPI_enable_group_reachability_req_data_free(request);
    remove_ue(a);
    remove_ue(b);
    amf_gnb_remove(ue_gnb);
    remove_gnb(with_mbs);
    remove_gnb(without);
    remove_gnb(without_hex);
}

/* the ARP of a request as the JSON of the attribute gives it */
#define ARP_JSON(level) "\"arp\":{\"priorityLevel\":" #level ",\"preemptCap\":\"NOT_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}"

/*
 * TS 29.518 V19.8.0 clause 6.3.6.2.7: "This IE when present shall indicate the most demanding 5QI of all MBS QoS Flow within the MBS
 * session."
 *
 * TS 23.502 V19.10.0 clause 4.2.3.3: "Different paging strategies may be configured in the AMF for different combinations of DNN,
 * Paging Policy Indicator (if supported), ARP and 5QI."
 */
static void test_11238b31bd4a_the_5qi_of_the_request_selects_the_paging_strategy(void)
{
    const amf_mbs_paging_strategy_t *strategy;

    /* the first entry that matches: 5QI 1 and 2 are the first entry, a priority level 1 and 2 the second */
    strategy = amf_mbs_paging_strategy_find(true, 1, false, 0);
    CHECK(strategy && strategy->retransmissions == 2 && strategy->interval == 5 && strategy->paging_priority == 2);
    strategy = amf_mbs_paging_strategy_find(true, 2, true, 1);
    CHECK(strategy && strategy->retransmissions == 2);
    strategy = amf_mbs_paging_strategy_find(true, 9, true, 2);
    CHECK(strategy && strategy->retransmissions == 1 && strategy->interval == 3 && strategy->paging_priority == 1);
    /* a 5QI that no entry names, and a request without any of the two */
    CHECK(amf_mbs_paging_strategy_find(true, 9, false, 0) == NULL);
    CHECK(amf_mbs_paging_strategy_find(false, 0, false, 0) == NULL);
    CHECK(amf_mbs_paging_strategy_find(true, 9, true, 5) == NULL);

    {   /* the 5QI of a request */
        OpenAPI_enable_group_reachability_req_data_t *request = request_from("\"5qi\":1");
        amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 8);
        ogs_5gs_tai_t ue = make_tai(1);
        ogs_tmgi_t tmgi;

        memset(&tmgi, 0, sizeof(tmgi));
        tmgi.mbs_service_id = (char *)"000001";
        CHECK(request && request->is__5qi && request->_5qi == 1);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
        /* the strategy of the 5QI repeats the paging twice: kept; one that has no strategy is not */
        CHECK(amf_namf_mt_paging_retry_start(&tmgi, paging) != 0);
        amf_namf_mt_paging_retry_remove_all();
        OpenAPI_enable_group_reachability_req_data_free(request);
    }
}

/*
 * TS 29.518 V19.8.0 clause 6.3.6.2.7: "This IE when present shall indicate the most demanding Allocation and Retention Priority of
 * all MBS QoS Flow within the MBS session."
 *
 * TS 23.247 V19.3.0 clause 6.12: "The AMF may take the received ARP and 5QI into consideration in paging differentiation."
 */
static void test_272b4e434a22_the_arp_of_the_request_selects_the_paging_strategy(void)
{
    ogs_tmgi_t tmgi;
    ogs_5gs_tai_t ue = make_tai(1);
    OpenAPI_enable_group_reachability_req_data_t *request = request_from(ARP_JSON(2));
    amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 8);

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)"000001";
    CHECK(request && request->arp && request->arp->priority_level == 2);
    CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
    CHECK(amf_namf_mt_paging_retry_start(&tmgi, paging) != 0);
    amf_namf_mt_paging_retry_remove_all();
    OpenAPI_enable_group_reachability_req_data_free(request);

    /* a priority level that no entry names: no strategy, the paging is not repeated and stays with the caller */
    request = request_from(ARP_JSON(5));
    paging = amf_namf_mt_paging_create(request, 8);
    CHECK(amf_namf_mt_paging_add_ue(paging, &ue, 1, 0));
    CHECK(amf_namf_mt_paging_retry_start(&tmgi, paging) == 0);
    amf_namf_mt_paging_free(paging);
    OpenAPI_enable_group_reachability_req_data_free(request);
}

/*
 * TS 23.502 V19.10.0 clause 4.2.3.3: "paging retransmission scheme (e.g. how frequently the paging is repeated or with what time
 * interval)"
 *
 * TS 23.502 V19.10.0 clause 4.2.3.3: "One Paging Priority level can be used for multiple ARP values."
 */
static void test_825366fe77d9_the_strategy_gives_the_priority_and_repeats_the_paging(void)
{
    static const uint32_t tacs_mbs[] = { 1, 2, 3, 10 }, tacs_plain[] = { 3, 10 };
    ogs_tmgi_t tmgi;
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));
    amf_gnb_t *with_mbs = add_gnb(1, 4, tacs_mbs), *without = add_gnb(7, 2, tacs_plain), *ue_gnb;
    amf_ue_t *a, *b;
    ran_ue_t *ran_ue_a;
    ogs_5gs_tai_t tai;
    uint32_t id;
    int i, n, priority, group = 0, per_ue = 0, priority_of_ue = 0;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)"000001";
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(1001);
    ue_gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(ue_gnb);
    ue_gnb->max_num_of_ostreams = 2;
    a = add_ue(ue_gnb, 1, 0x1111, 2);
    b = add_ue(ue_gnb, 2, 0x2222, 10);
    ran_ue_a = ran_ue_find_by_ran_ue_ngap_id(ue_gnb, 1);
    amf_namf_mbs_comm_set_ngap_sender(record_sender);

    {   /* the strategy of 5QI 1: Paging Priority 2 for the Paging of a UE, and the paging twice more, 5 seconds apart */
        OpenAPI_enable_group_reachability_req_data_t *request = request_from("\"5qi\":1");
        amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 1024);

        tai = make_tai(2);
        CHECK(amf_namf_mt_paging_add_ue(paging, &tai, 0x1111, a->id));
        tai = make_tai(10);
        CHECK(amf_namf_mt_paging_add_ue(paging, &tai, 0x2222, b->id));
        CHECK(amf_namf_mt_page(&tmgi, paging) == OGS_OK);
        for (i = 0; i < num_sent; i++) {
            int t = 0;
            uint32_t m = 0;

            priority = 0;
            if (paging_procedure(sent[i].pkbuf, &t, &m, &priority) == NGAP_ProcedureCode_id_Paging)
                priority_of_ue = priority;
        }
        CHECK(num_sent == 3 && priority_of_ue == 2);
        forget_sent();

        id = amf_namf_mt_paging_retry_start(&tmgi, paging);
        CHECK(id != 0);
        amf_namf_mt_paging_retry_expire(id);
        CHECK(num_sent == 3);
        forget_sent();

        /* the UE that has come out of CM-IDLE is not paged again: the Multicast Group Paging lists one UE and the node without MBS
         * gets one Paging */
        amf_ue_associate_ran_ue(a, ran_ue_a);
        amf_namf_mt_paging_retry_expire(id);
        for (i = 0; i < num_sent; i++) {
            NGAP_NGAP_PDU_t pdu;
            NGAP_MulticastGroupPaging_t *message = decode_group_paging(sent[i].pkbuf, &pdu);
            int ue_ids[4];

            if (message) {
                n = paging_list_ue_ids(message, 0, ue_ids, 4);
                group += (n == 1 && ue_ids[0] == 0x2222 % 1024);
                ogs_ngap_free(&pdu);
            } else
                per_ue++;
        }
        CHECK(num_sent == 2 && group == 1 && per_ue == 1);
        forget_sent();

        /* the repetitions are used up: the paging is gone */
        amf_namf_mt_paging_retry_expire(id);
        CHECK(num_sent == 0);
        OpenAPI_enable_group_reachability_req_data_free(request);
    }

    {   /* a request that no strategy matches: no Paging Priority */
        OpenAPI_enable_group_reachability_req_data_t *request = request_from(NULL);
        amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 1024);

        priority_of_ue = 0;
        tai = make_tai(10);
        CHECK(amf_namf_mt_paging_add_ue(paging, &tai, 0x2222, b->id));
        CHECK(amf_namf_mt_page(&tmgi, paging) == OGS_OK);
        for (i = 0; i < num_sent; i++) {
            int t = 0;
            uint32_t m = 0;

            priority = 0;
            if (paging_procedure(sent[i].pkbuf, &t, &m, &priority) == NGAP_ProcedureCode_id_Paging)
                priority_of_ue = priority;
        }
        CHECK(num_sent == 2 && priority_of_ue == 0);
        forget_sent();
        amf_namf_mt_paging_free(paging);
        OpenAPI_enable_group_reachability_req_data_free(request);
    }

    amf_namf_mbs_comm_set_ngap_sender(NULL);
    amf_namf_mt_paging_retry_remove_all();
    remove_ue(a);
    remove_ue(b);
    amf_gnb_remove(ue_gnb);
    remove_gnb(with_mbs);
    remove_gnb(without);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_39471c6a373a_paging_area_is_the_registration_areas();
    test_3c701f1a66af_paging_area_is_inside_the_service_area();
    test_4e66f3395c59_paging_area_is_inside_the_areas_of_the_list();
    test_39471c6a373a_the_group_paging_lists_the_ues_of_each_paging_area();
    test_39471c6a373a_the_group_paging_gives_the_mbs_service_area();
    test_39471c6a373a_a_node_without_mbs_is_paged_for_each_ue();
    test_11238b31bd4a_the_5qi_of_the_request_selects_the_paging_strategy();
    test_272b4e434a22_the_arp_of_the_request_selects_the_paging_strategy();
    test_825366fe77d9_the_strategy_gives_the_priority_and_repeats_the_paging();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbs-paging-area: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
