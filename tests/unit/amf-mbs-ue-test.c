/*
 * Unit tests of the AMF (src/amf) for one UE joined to a multicast MBS session: the N2 SM information the SMF sends it
 * at the activation of the session, and the group paging that reaches it in CM-IDLE. The NGAP messages the AMF sends
 * are read back from the write queue of the gNB.
 * Runs on its own with `meson test amf-mbs-ue`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "namf-handler.h"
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
    char dir[] = "/tmp/amf-mbs-ue-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbs-ue", "-c", path, NULL };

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

#define TEST_SUPI "imsi-999700000000001"
#define TEST_PSI 5

/* A registered UE on an NG connection, with the PDU session TEST_PSI */
static amf_ue_t *add_ue(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id)
{
    ran_ue_t *ran_ue = ran_ue_add(gnb, ran_ue_ngap_id);
    amf_ue_t *amf_ue = NULL;

    ogs_assert(ran_ue);
    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    amf_ue_set_supi(amf_ue, (char *)TEST_SUPI);
    ogs_assert(amf_sess_add(amf_ue, TEST_PSI));
    return amf_ue;
}

static void remove_ue(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    amf_ue_remove(amf_ue);
    if (ran_ue)
        ran_ue_remove(ran_ue);
}

/* The NGAP messages the AMF wrote for the gNB, oldest first: the next one, or NULL */
static ogs_pkbuf_t *sent_to_gnb(amf_gnb_t *gnb)
{
    ogs_pkbuf_t *pkbuf = ogs_list_first(&gnb->sctp.write_queue);

    if (pkbuf)
        ogs_list_remove(&gnb->sctp.write_queue, pkbuf);
    return pkbuf;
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

static const uint8_t test_transfer[] = { 0x00, 0x00, 0x00 };

/* An N1N2MessageTransfer of the PDU session TEST_PSI with N2 SM information of type PDU_RES_MOD_REQ and no N1 SM
 * information, as the SMF sends it for the activation of a multicast MBS session; the value the AMF returns */
static int n2_only_modification(void)
{
    ogs_sbi_message_t message;
    OpenAPI_n1_n2_message_transfer_req_data_t req;
    OpenAPI_n2_info_container_t container;
    OpenAPI_n2_sm_information_t sm_info;
    OpenAPI_n2_info_content_t content;
    OpenAPI_ref_to_binary_data_t ngap_data;
    int rv;

    memset(&ngap_data, 0, sizeof(ngap_data));
    ngap_data.content_id = (char *)OGS_SBI_CONTENT_NGAP_SM_ID;
    memset(&content, 0, sizeof(content));
    content.ngap_ie_type = OpenAPI_ngap_ie_type_PDU_RES_MOD_REQ;
    content.ngap_data = &ngap_data;
    memset(&sm_info, 0, sizeof(sm_info));
    sm_info.pdu_session_id = TEST_PSI;
    sm_info.n2_info_content = &content;
    memset(&container, 0, sizeof(container));
    container.n2_information_class = OpenAPI_n2_information_class_SM;
    container.sm_info = &sm_info;
    memset(&req, 0, sizeof(req));
    req.is_pdu_session_id = true;
    req.pdu_session_id = TEST_PSI;
    req.n2_info_container = &container;

    memset(&message, 0, sizeof(message));
    message.h.resource.component[1] = (char *)TEST_SUPI;
    message.N1N2MessageTransferReqData = &req;
    message.part[0].content_id = (char *)OGS_SBI_CONTENT_NGAP_SM_ID;
    message.part[0].pkbuf = ogs_pkbuf_alloc(NULL, sizeof(test_transfer));
    ogs_assert(message.part[0].pkbuf);
    ogs_pkbuf_put_data(message.part[0].pkbuf, test_transfer, sizeof(test_transfer));
    message.num_of_part = 1;

    rv = amf_namf_comm_handle_n1_n2_message_transfer(test_stream_init(), &message);
    ogs_pkbuf_free(message.part[0].pkbuf);
    return rv;
}

/* TS 23.247 V19.3.0 clause 7.2.5.2 step 4b: "the SMF invokes Namf_Communication_N1N2MessageTransfer (N2 SM information (PDU
 * Session ID, MBS Session ID, [QoS profile(s) for associated QoS flow(s)], [mapping information between the unicast QoS flow
 * and multicast QoS flow])) to the AMF for the UE which is identified in step 4a." and TS 38.413 V19.4.0 clause 9.2.1.5: the
 * NAS-PDU of a PDU Session Resource Modify Request Item is optional. The AMF takes the N2 SM information without N1 SM
 * information: it sends a PDU SESSION RESOURCE MODIFY REQUEST without NAS-PDU to a UE whose context is set up, keeps it for
 * one whose context is not yet, and answers 200. */
static void test_n2_only_modification_is_taken(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1);
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    amf_sess_t *sess = amf_sess_find_by_psi(amf_ue, TEST_PSI);
    NGAP_NGAP_PDU_t pdu;
    ogs_pkbuf_t *pkbuf;

    /* the context of the UE is not set up yet: the N2 SM information is kept */
    CHECK(n2_only_modification() == OGS_OK);
    CHECK(test_status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(sess->gsm_message.type == OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND);
    CHECK(sess->gsm_message.n1buf == NULL && sess->gsm_message.n2buf != NULL);
    CHECK(sent_to_gnb(gnb) == NULL);
    AMF_SESS_CLEAR_5GSM_MESSAGE(sess);

    /* set up: sent */
    ran_ue->initial_context_setup_response_received = true;
    CHECK(n2_only_modification() == OGS_OK);
    CHECK(test_status == OGS_SBI_HTTP_STATUS_OK);
    pkbuf = sent_to_gnb(gnb);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        memset(&pdu, 0, sizeof(pdu));
        CHECK(ogs_ngap_decode(&pdu, pkbuf) == OGS_OK);
        if (pdu.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
                pdu.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_PDUSessionResourceModify) {
            NGAP_PDUSessionResourceModifyRequest_t *request =
                pdu.choice.initiatingMessage->value.choice.PDUSessionResourceModifyRequest;
            NGAP_PDUSessionResourceModifyItemModReq_t *item = NULL;
            int i;

            for (i = 0; i < OGS_ASN_LIST_COUNT(request->protocolIEs); i++) {
                NGAP_PDUSessionResourceModifyRequestIEs_t *ie = OGS_ASN_LIST_GET(request->protocolIEs, i);

                if (ie->id == NGAP_ProtocolIE_ID_id_PDUSessionResourceModifyListModReq)
                    item = ie->value.choice.PDUSessionResourceModifyListModReq->list.array[0];
            }
            CHECK(item && item->pDUSessionID == TEST_PSI && item->nAS_PDU == NULL);
            CHECK(item && item->pDUSessionResourceModifyRequestTransfer.size == sizeof(test_transfer));
        } else {
            CHECK(!"not a PDU SESSION RESOURCE MODIFY REQUEST");
        }
        ogs_ngap_free(&pdu);
        ogs_pkbuf_free(pkbuf);
    }

    remove_ue(amf_ue);
}

#define TEST_NOTIFY_URI "http://127.0.0.4:7777/namf-mt/v1/ue-reachability-info-notify/1"
#define REACHABLE "{\"reachableUeList\":[{\"ueList\":[\"" TEST_SUPI "\"]}]}"
#define UNREACHABLE "{\"unreachableUeList\":[\"" TEST_SUPI "\"]}"

/* The notifications sent: how many, and the URI and the body, without its blanks, of the last one */
static int num_notified;
static char notified_uri[256], notified[256];

bool __wrap_ogs_sbi_send_request_to_client(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data);
bool __wrap_ogs_sbi_send_request_to_client(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data)
{
    const char *c;
    size_t len = 0;

    num_notified++;
    ogs_cpystrn(notified_uri, request->h.uri, sizeof(notified_uri));
    for (c = request->http.content; c && *c && len < sizeof(notified) - 1; c++)
        if (!strchr(" \t\n", *c))
            notified[len++] = *c;
    notified[len] = '\0';
    return true;
}

/* An EnableGroupReachability for the UE */
static void enable_group_reachability(void)
{
    OpenAPI_enable_group_reachability_req_data_t data;
    OpenAPI_ue_info_t ue_info;
    OpenAPI_tmgi_t tmgi;
    OpenAPI_plmn_id_t plmn_id;
    ogs_sbi_message_t message;

    memset(&plmn_id, 0, sizeof(plmn_id));
    plmn_id.mcc = (char *)"999";
    plmn_id.mnc = (char *)"70";
    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)"000001";
    tmgi.plmn_id = &plmn_id;
    memset(&ue_info, 0, sizeof(ue_info));
    ue_info.ue_list = OpenAPI_list_create();
    OpenAPI_list_add(ue_info.ue_list, (char *)TEST_SUPI);
    memset(&data, 0, sizeof(data));
    data.ue_info_list = OpenAPI_list_create();
    OpenAPI_list_add(data.ue_info_list, &ue_info);
    data.tmgi = &tmgi;
    data.reachability_notify_uri = (char *)TEST_NOTIFY_URI;
    memset(&message, 0, sizeof(message));
    message.EnableGroupReachabilityReqData = &data;

    CHECK(amf_namf_mt_handle_enable_group_reachability(test_stream_init(), &message) == OGS_OK);
    CHECK(test_status == OGS_SBI_HTTP_STATUS_OK);

    OpenAPI_list_free(ue_info.ue_list);
    OpenAPI_list_free(data.ue_info_list);
}

/* The time to answer the group paging that is under way ends */
static void group_paging_times_out(void)
{
    amf_mbs_group_paging_t *paging = ogs_list_first(&amf_self()->amf_mbs_group_paging_list);

    CHECK(paging != NULL);
    if (paging)
        amf_namf_mt_handle_group_paging_timeout(paging->id);
}

/* How many MULTICAST GROUP PAGING the gNB was sent since the last call */
static int group_pagings_sent_to(amf_gnb_t *gnb)
{
    int n = 0;
    ogs_pkbuf_t *pkbuf;

    while ((pkbuf = sent_to_gnb(gnb)) != NULL) {
        ogs_ngap_message_t pdu;

        if (ogs_ngap_decode(&pdu, pkbuf) == OGS_OK && pdu.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
                pdu.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_MulticastGroupPaging)
            n++;
        ogs_ngap_free(&pdu);
        ogs_pkbuf_free(pkbuf);
    }
    return n;
}

static void set_tac(amf_gnb_t *gnb, uint32_t tac)
{
    gnb->num_of_supported_ta_list = 1;
    gnb->supported_ta_list[0].tac.v = tac;
    gnb->supported_ta_list[0].num_of_bplmn_list = 1;
    ogs_plmn_id_build(&gnb->supported_ta_list[0].bplmn_list[0].plmn_id, 999, 70, 2);
}

/* The UE, in CM-IDLE, last seen in TAC 1 */
static amf_ue_t *add_idle_ue(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 2);
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    amf_ue_deassociate_ran_ue(amf_ue, ran_ue);
    ran_ue_remove(ran_ue);
    ogs_plmn_id_build(&amf_ue->nr_tai.plmn_id, 999, 70, 2);
    amf_ue->nr_tai.tac.v = 1;
    num_notified = 0;
    return amf_ue;
}

/* TS 23.247 V19.3.0 clause 7.2.5.2: "Based on the received UE reachability Notification Address in step 3, the AMF
 * identifies and notifies the related SMF of the UE(s), which are reachable now and the Location Information, by using
 * the Namf_MT_UEReachabilityInfoNotify message." and TS 24.501 V19.8.0 clause 4.4.4.3: "If a SERVICE REQUEST or CONTROL
 * PLANE SERVICE REQUEST message fails the integrity check and the UE has only non-emergency PDU sessions established, the
 * AMF shall send the SERVICE REJECT message with 5GMM cause #9 "UE identity cannot be derived by the network" and keep the
 * 5GMM-context and 5G NAS security context unchanged." A UE paged for a multicast MBS session is not reported reachable
 * when an NG connection names it, before its Service Request is checked, but when the Service Request is accepted. */
static void test_reachability_is_notified_at_the_service_accept(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_idle_ue(gnb);
    ran_ue_t *ran_ue = NULL;
    ogs_pkbuf_t *pkbuf;

    enable_group_reachability();

    /* an NG connection names the UE */
    ran_ue = ran_ue_add(gnb, 3);
    ogs_assert(ran_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    CHECK(num_notified == 0);
    CHECK(ogs_list_count(&amf_ue->mbs_reachability_list) == 1);

    /* its Service Request is accepted */
    CHECK(nas_5gs_send_service_accept(amf_ue) == OGS_OK);
    CHECK(num_notified == 1);
    CHECK(!strcmp(notified_uri, TEST_NOTIFY_URI) && !strcmp(notified, REACHABLE));
    while ((pkbuf = sent_to_gnb(gnb)) != NULL)
        ogs_pkbuf_free(pkbuf);

    /* nothing pending: nothing sent, nor paged */
    CHECK(nas_5gs_send_service_accept(amf_ue) == OGS_OK);
    while ((pkbuf = sent_to_gnb(gnb)) != NULL)
        ogs_pkbuf_free(pkbuf);
    while (ogs_list_first(&amf_self()->amf_mbs_group_paging_list))
        group_paging_times_out();
    CHECK(group_pagings_sent_to(gnb) == 0);
    CHECK(num_notified == 1);

    remove_ue(amf_ue);
}

/* TS 23.247 V19.3.0 clause 7.2.5.2 step 8a: "For UE(s) that do not respond to paging, the AMF informs the SMF of the paging
 * failure in Namf_MT_UEReachabilityInfoNotify." and step 3: "When later UE is reachable, the UE reachability Notification
 * Address is used by the AMF to identify and notify the related SMF." */
static void test_ue_that_does_not_answer_the_group_paging_is_reported(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_idle_ue(gnb);
    ran_ue_t *ran_ue = NULL;
    ogs_pkbuf_t *pkbuf;

    enable_group_reachability();
    CHECK(group_pagings_sent_to(gnb) == 1);

    /* paged twice more */
    group_paging_times_out();
    CHECK(group_pagings_sent_to(gnb) == 1);
    group_paging_times_out();
    CHECK(group_pagings_sent_to(gnb) == 1);
    CHECK(num_notified == 0);

    /* given up */
    group_paging_times_out();
    CHECK(group_pagings_sent_to(gnb) == 0);
    CHECK(num_notified == 1);
    CHECK(!strcmp(notified_uri, TEST_NOTIFY_URI) && !strcmp(notified, UNREACHABLE));
    CHECK(ogs_list_first(&amf_self()->amf_mbs_group_paging_list) == NULL);

    /* it comes later for another reason */
    ran_ue = ran_ue_add(gnb, 3);
    ogs_assert(ran_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    CHECK(nas_5gs_send_service_accept(amf_ue) == OGS_OK);
    CHECK(num_notified == 2);
    CHECK(!strcmp(notified, REACHABLE));
    while ((pkbuf = sent_to_gnb(gnb)) != NULL)
        ogs_pkbuf_free(pkbuf);

    remove_ue(amf_ue);
}

/* A UE that responded to the paging is not reported unreachable while its Service Request is under way, and one that is
 * paged again for a new request is reported for that one only. */
static void test_ue_that_answers_the_group_paging_is_not_reported_unreachable(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_idle_ue(gnb);
    ran_ue_t *ran_ue = NULL;
    int i;

    enable_group_reachability();
    enable_group_reachability();
    CHECK(ogs_list_count(&amf_ue->mbs_reachability_list) == 1);

    ran_ue = ran_ue_add(gnb, 3);
    ogs_assert(ran_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    CHECK(group_pagings_sent_to(gnb) == 2);
    for (i = 0; i < 6; i++)
        group_paging_times_out();
    CHECK(group_pagings_sent_to(gnb) == 0);
    CHECK(num_notified == 0);
    CHECK(ogs_list_first(&amf_self()->amf_mbs_group_paging_list) == NULL);

    remove_ue(amf_ue);
}

/* A UE that no NG-RAN node can page is reported at once, and a node that cannot be sent the paging does not keep the
 * others from it. */
static void test_group_paging_without_a_node(amf_gnb_t *gnb, amf_gnb_t *other)
{
    amf_ue_t *amf_ue = add_idle_ue(gnb);
    int fd = gnb->sctp.sock->fd;

    amf_ue->nr_tai.tac.v = 9;
    enable_group_reachability();
    CHECK(group_pagings_sent_to(gnb) == 0 && group_pagings_sent_to(other) == 0);
    CHECK(num_notified == 1);
    CHECK(!strcmp(notified, UNREACHABLE));
    CHECK(ogs_list_first(&amf_self()->amf_mbs_group_paging_list) == NULL);

    amf_ue->nr_tai.tac.v = 1;
    gnb->sctp.sock->fd = INVALID_SOCKET;
    enable_group_reachability();
    CHECK(group_pagings_sent_to(other) == 1);
    CHECK(num_notified == 1);
    gnb->sctp.sock->fd = fd;

    remove_ue(amf_ue);
}

static amf_gnb_t *add_gnb(uint16_t port)
{
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));
    amf_gnb_t *gnb = NULL;

    ogs_assert(addr);
    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(port);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 2;
    set_tac(gnb, 1);
    return gnb;
}

int main(void)
{
    amf_gnb_t *gnb = NULL, *other = NULL;

    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    gnb = add_gnb(1001);
    test_n2_only_modification_is_taken(gnb);
    test_reachability_is_notified_at_the_service_accept(gnb);
    test_ue_that_does_not_answer_the_group_paging_is_reported(gnb);
    test_ue_that_answers_the_group_paging_is_not_reported_unreachable(gnb);
    other = add_gnb(1002);
    test_group_paging_without_a_node(gnb, other);

    amf_gnb_remove(other);
    amf_gnb_remove(gnb);
    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbs-ue: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
