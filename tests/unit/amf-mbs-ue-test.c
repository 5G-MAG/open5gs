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
#include "nsmf-handler.h"
#include "nnrf-handler.h"
#include "nas-path.h"
#include "sbi-path.h"
#include "ngap-handler.h"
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
    amf_ue->allowed_nssai.num_of_s_nssai = 1;
    amf_ue->allowed_nssai.s_nssai[0].sst = 1;
    amf_ue->allowed_nssai.s_nssai[0].sd.v = OGS_S_NSSAI_NO_SD_VALUE;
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

/* The header of a PDU SESSION MODIFICATION COMMAND of the PDU session TEST_PSI */
static ogs_pkbuf_t *modification_command(void)
{
    static const uint8_t gsm[] = { OGS_NAS_EXTENDED_PROTOCOL_DISCRIMINATOR_5GSM, TEST_PSI, 0,
        OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND };
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, sizeof(gsm));

    ogs_assert(pkbuf);
    ogs_pkbuf_put_data(pkbuf, gsm, sizeof(gsm));
    return pkbuf;
}

/* Whether the AMF sent the gNB one DOWNLINK NAS TRANSPORT and nothing else since the last call */
static bool sent_one_downlink_nas_transport(amf_gnb_t *gnb)
{
    ogs_pkbuf_t *pkbuf;
    int total = 0, transports = 0;

    while ((pkbuf = sent_to_gnb(gnb)) != NULL) {
        ogs_ngap_message_t pdu;

        total++;
        if (ogs_ngap_decode(&pdu, pkbuf) == OGS_OK && pdu.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
                pdu.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_DownlinkNASTransport)
            transports++;
        ogs_ngap_free(&pdu);
        ogs_pkbuf_free(pkbuf);
    }
    return total == 1 && transports == 1;
}

/* An N1N2MessageTransfer of the PDU session TEST_PSI with a PDU SESSION MODIFICATION COMMAND alone */
static int n1_only_modification(void)
{
    ogs_sbi_message_t message;
    OpenAPI_n1_n2_message_transfer_req_data_t req;
    OpenAPI_n1_message_container_t container;
    OpenAPI_ref_to_binary_data_t content;
    int rv;

    memset(&content, 0, sizeof(content));
    content.content_id = (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
    memset(&container, 0, sizeof(container));
    container.n1_message_class = OpenAPI_n1_message_class_SM;
    container.n1_message_content = &content;
    memset(&req, 0, sizeof(req));
    req.is_pdu_session_id = true;
    req.pdu_session_id = TEST_PSI;
    req.n1_message_container = &container;

    memset(&message, 0, sizeof(message));
    message.h.resource.component[1] = (char *)TEST_SUPI;
    message.N1N2MessageTransferReqData = &req;
    message.part[0].content_id = content.content_id;
    message.part[0].pkbuf = modification_command();
    message.num_of_part = 1;

    rv = amf_namf_comm_handle_n1_n2_message_transfer(test_stream_init(), &message);
    ogs_pkbuf_free(message.part[0].pkbuf);
    return rv;
}

/* TS 23.502 V19.10.0 clause 4.3.3.2: "or if only N1 SM container is received in step 4 from AMF, RAN transports only the N1 SM
 * container to the UE." A PDU SESSION MODIFICATION COMMAND without N2 SM information, in the answer of the SMF or in a transfer
 * of its own, goes to the UE in a DOWNLINK NAS TRANSPORT, and the PDU session stays. */
static void test_n1_only_modification_is_taken(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1);
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    OpenAPI_sm_context_updated_data_t updated;
    OpenAPI_ref_to_binary_data_t n1;
    ogs_sbi_message_t message;
    amf_sess_t *sess;

    ran_ue->initial_context_setup_response_received = true;
    CHECK(n1_only_modification() == OGS_OK);
    CHECK(test_status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(sent_one_downlink_nas_transport(gnb));
    sess = amf_sess_find_by_psi(amf_ue, TEST_PSI);
    CHECK(sess != NULL);
    if (!sess)
        sess = amf_sess_add(amf_ue, TEST_PSI);

    memset(&n1, 0, sizeof(n1));
    n1.content_id = (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
    memset(&updated, 0, sizeof(updated));
    updated.n1_sm_msg = &n1;
    memset(&message, 0, sizeof(message));
    message.res_status = OGS_SBI_HTTP_STATUS_OK;
    message.SmContextUpdatedData = &updated;
    message.part[0].content_id = n1.content_id;
    message.part[0].pkbuf = modification_command();
    message.num_of_part = 1;
    CHECK(amf_nsmf_pdusession_handle_update_sm_context(amf_ue, ran_ue, sess, AMF_UPDATE_SM_CONTEXT_MODIFIED, &message) ==
            OGS_OK);
    CHECK(sent_one_downlink_nas_transport(gnb));
    ogs_pkbuf_free(message.part[0].pkbuf);

    /* the context of the UE is not set up yet: kept */
    ran_ue->initial_context_setup_response_received = false;
    CHECK(n1_only_modification() == OGS_OK);
    sess = amf_sess_find_by_psi(amf_ue, TEST_PSI);
    CHECK(sess && sess->gsm_message.type == OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND && sess->gsm_message.n1buf &&
            !sess->gsm_message.n2buf);
    CHECK(sent_to_gnb(gnb) == NULL);
    if (sess)
        AMF_SESS_CLEAR_5GSM_MESSAGE(sess);

    remove_ue(amf_ue);
}

#define TEST_NOTIFY_URI "http://127.0.0.4:7777/namf-mt/v1/ue-reachability-info-notify/1"
/* with the location of the UE */
#define REACHABLE "{\"reachableUeList\":[{\"ueList\":[\"" TEST_SUPI "\"],\"userLocation\":{\"nrLocation\":{\"tai\":" \
    "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"},"
#define UNREACHABLE "{\"unreachableUeList\":[\"" TEST_SUPI "\"]}"

/* The notifications sent: how many, and the URI and the body, without its blanks, of the last one */
static int num_notified;
static char notified_uri[256], notified[512];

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
    CHECK(!strcmp(notified_uri, TEST_NOTIFY_URI) && !strncmp(notified, REACHABLE, strlen(REACHABLE)));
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
    CHECK(!strncmp(notified, REACHABLE, strlen(REACHABLE)));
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

/* The SMF of the PDU session has its context */
static void store_session_context(amf_sess_t *sess)
{
    ogs_sockaddr_t *addr = NULL;

    ogs_assert(OGS_OK == ogs_getaddrinfo(&addr, AF_UNSPEC, "127.0.0.4", 7777, 0));
    if (!ogs_sbi_client_find(OpenAPI_uri_scheme_http, NULL, 7777, addr, NULL))
        ogs_assert(ogs_sbi_client_add(OpenAPI_uri_scheme_http, NULL, 7777, addr, NULL));
    ogs_freeaddrinfo(addr);
    STORE_SESSION_CONTEXT(sess, "http://127.0.0.4:7777/nsmf-pdusession/v1/sm-contexts/1", "1");
}

/* The user location information of the NR cell \p cell_id, in TAC 1 */
static NGAP_UserLocationInformation_t *user_location(uint64_t cell_id)
{
    NGAP_UserLocationInformation_t *location = CALLOC(1, sizeof(*location));
    NGAP_UserLocationInformationNR_t *nr = CALLOC(1, sizeof(*nr));
    ogs_nr_cgi_t nr_cgi;
    ogs_5gs_tai_t tai;

    ogs_assert(location && nr);
    nr->nR_CGI = CALLOC(1, sizeof(*nr->nR_CGI));
    nr->tAI = CALLOC(1, sizeof(*nr->tAI));
    ogs_assert(nr->nR_CGI && nr->tAI);
    memset(&nr_cgi, 0, sizeof(nr_cgi));
    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&nr_cgi.plmn_id, 999, 70, 2);
    ogs_plmn_id_build(&tai.plmn_id, 999, 70, 2);
    nr_cgi.cell_id = cell_id;
    tai.tac.v = 1;
    ogs_ngap_nr_cgi_to_ASN(&nr_cgi, nr->nR_CGI);
    ogs_ngap_5gs_tai_to_ASN(&tai, nr->tAI);
    location->present = NGAP_UserLocationInformation_PR_userLocationInformationNR;
    location->choice.userLocationInformationNR = nr;
    return location;
}

/* The HANDOVER NOTIFY of the NG connection \p target, from the NR cell \p cell_id */
static void handover_notify(amf_gnb_t *gnb, ran_ue_t *target, uint64_t cell_id)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_HandoverNotify_t *notify = CALLOC(1, sizeof(*notify));
    NGAP_HandoverNotifyIEs_t *ie[3];
    int i;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(*pdu.choice.initiatingMessage));
    ogs_assert(notify && pdu.choice.initiatingMessage);
    pdu.choice.initiatingMessage->procedureCode = NGAP_ProcedureCode_id_HandoverNotification;
    pdu.choice.initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_HandoverNotify;
    pdu.choice.initiatingMessage->value.choice.HandoverNotify = notify;
    notify->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_HandoverNotify);
    ogs_assert(notify->protocolIEs);
    for (i = 0; i < 3; i++) {
        ie[i] = CALLOC(1, sizeof(*ie[i]));
        ogs_assert(ie[i]);
        ASN_SEQUENCE_ADD(notify->protocolIEs, ie[i]);
    }
    ie[0]->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie[0]->value.present = NGAP_HandoverNotifyIEs__value_PR_AMF_UE_NGAP_ID;
    ie[0]->value.choice.AMF_UE_NGAP_ID = CALLOC(1, sizeof(NGAP_AMF_UE_NGAP_ID_t));
    ogs_assert(ie[0]->value.choice.AMF_UE_NGAP_ID);
    asn_uint642INTEGER(ie[0]->value.choice.AMF_UE_NGAP_ID, target->amf_ue_ngap_id);
    ie[1]->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie[1]->value.present = NGAP_HandoverNotifyIEs__value_PR_RAN_UE_NGAP_ID;
    ie[1]->value.choice.RAN_UE_NGAP_ID = CALLOC(1, sizeof(NGAP_RAN_UE_NGAP_ID_t));
    ogs_assert(ie[1]->value.choice.RAN_UE_NGAP_ID);
    *ie[1]->value.choice.RAN_UE_NGAP_ID = target->ran_ue_ngap_id;
    ie[2]->id = NGAP_ProtocolIE_ID_id_UserLocationInformation;
    ie[2]->value.present = NGAP_HandoverNotifyIEs__value_PR_UserLocationInformation;
    ie[2]->value.choice.UserLocationInformation = user_location(cell_id);

    ngap_handle_handover_notification(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

static void set_algorithms(BIT_STRING_t *algorithms)
{
    algorithms->size = 2;
    algorithms->buf = CALLOC(1, algorithms->size);
    ogs_assert(algorithms->buf);
}

/* The PATH SWITCH REQUEST of the PDU session TEST_PSI, from the NR cell \p cell_id */
static void path_switch_request(amf_gnb_t *gnb, ran_ue_t *ran_ue, uint64_t cell_id)
{
    NGAP_NGAP_PDU_t pdu;
    NGAP_PathSwitchRequest_t *request = CALLOC(1, sizeof(*request));
    NGAP_PathSwitchRequestIEs_t *ie[5];
    NGAP_UESecurityCapabilities_t *capabilities = CALLOC(1, sizeof(*capabilities));
    NGAP_PDUSessionResourceToBeSwitchedDLList_t *list = CALLOC(1, sizeof(*list));
    NGAP_PDUSessionResourceToBeSwitchedDLItem_t *item = CALLOC(1, sizeof(*item));
    int i;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(*pdu.choice.initiatingMessage));
    ogs_assert(request && capabilities && list && item && pdu.choice.initiatingMessage);
    pdu.choice.initiatingMessage->procedureCode = NGAP_ProcedureCode_id_PathSwitchRequest;
    pdu.choice.initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_PathSwitchRequest;
    pdu.choice.initiatingMessage->value.choice.PathSwitchRequest = request;
    request->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_PathSwitchRequest);
    ogs_assert(request->protocolIEs);
    for (i = 0; i < 5; i++) {
        ie[i] = CALLOC(1, sizeof(*ie[i]));
        ogs_assert(ie[i]);
        ASN_SEQUENCE_ADD(request->protocolIEs, ie[i]);
    }
    ie[0]->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie[0]->value.present = NGAP_PathSwitchRequestIEs__value_PR_RAN_UE_NGAP_ID;
    ie[0]->value.choice.RAN_UE_NGAP_ID = CALLOC(1, sizeof(NGAP_RAN_UE_NGAP_ID_t));
    ogs_assert(ie[0]->value.choice.RAN_UE_NGAP_ID);
    *ie[0]->value.choice.RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;
    ie[1]->id = NGAP_ProtocolIE_ID_id_SourceAMF_UE_NGAP_ID;
    ie[1]->value.present = NGAP_PathSwitchRequestIEs__value_PR_AMF_UE_NGAP_ID;
    ie[1]->value.choice.AMF_UE_NGAP_ID = CALLOC(1, sizeof(NGAP_AMF_UE_NGAP_ID_t));
    ogs_assert(ie[1]->value.choice.AMF_UE_NGAP_ID);
    asn_uint642INTEGER(ie[1]->value.choice.AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    ie[2]->id = NGAP_ProtocolIE_ID_id_UserLocationInformation;
    ie[2]->value.present = NGAP_PathSwitchRequestIEs__value_PR_UserLocationInformation;
    ie[2]->value.choice.UserLocationInformation = user_location(cell_id);
    set_algorithms(&capabilities->nRencryptionAlgorithms);
    set_algorithms(&capabilities->nRintegrityProtectionAlgorithms);
    set_algorithms(&capabilities->eUTRAencryptionAlgorithms);
    set_algorithms(&capabilities->eUTRAintegrityProtectionAlgorithms);
    ie[3]->id = NGAP_ProtocolIE_ID_id_UESecurityCapabilities;
    ie[3]->value.present = NGAP_PathSwitchRequestIEs__value_PR_UESecurityCapabilities;
    ie[3]->value.choice.UESecurityCapabilities = capabilities;
    item->pDUSessionID = TEST_PSI;
    ogs_assert(OCTET_STRING_fromBuf(&item->pathSwitchRequestTransfer,
                (const char *)test_transfer, sizeof(test_transfer)) == 0);
    ASN_SEQUENCE_ADD(&list->list, item);
    ie[4]->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceToBeSwitchedDLList;
    ie[4]->value.present = NGAP_PathSwitchRequestIEs__value_PR_PDUSessionResourceToBeSwitchedDLList;
    ie[4]->value.choice.PDUSessionResourceToBeSwitchedDLList = list;

    ngap_handle_path_switch_request(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

/* Whether the last request for the SMF, of \p count that the PDU session has under way, says that the UE is in the cell */
static bool update_tells_the_cell(amf_sess_t *sess, int count, const char *cell_id)
{
    ogs_sbi_xact_t *xact = ogs_list_last(&sess->sbi.xact_list);
    char text[64];

    if (!xact || !xact->request || !xact->request->http.content || ogs_list_count(&sess->sbi.xact_list) != count)
        return false;
    snprintf(text, sizeof(text), "\"%s\"", cell_id);
    return memmem(xact->request->http.content, xact->request->http.content_length, "\"ueLocation\"", 12) &&
        memmem(xact->request->http.content, xact->request->http.content_length, text, strlen(text));
}

/* TS 23.247 V19.3.0 clause 7.2.4.2.3: "When the AMF receives the User Location Information from target RAN node via the Path
 * Switch Request message or Handover Notify message, the AMF provide it to the SMF." and clause 7.2.4.2.1: "The SMF check
 * whether the UE is inside MBS service areas of the location dependent MBS session by comparing the User Location Information
 * of the UE provided by the AMF with the MBS service areas received from the NRF." The AMF tells the SMF where the UE is when
 * it sends a PDU SESSION MODIFICATION REQUEST, asks for its user plane and completes a handover. */
static void test_smf_is_told_where_the_ue_is(amf_gnb_t *gnb)
{
    uint8_t gsm[] = { OGS_NAS_EXTENDED_PROTOCOL_DISCRIMINATOR_5GSM, TEST_PSI, 1,
        OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST };
    amf_ue_t *amf_ue = add_ue(gnb, 1);
    amf_sess_t *sess = amf_sess_find_by_psi(amf_ue, TEST_PSI);
    ran_ue_t *source = ran_ue_find_by_id(amf_ue->ran_ue_id), *target = NULL;
    ogs_nas_5gs_ul_nas_transport_t transport;
    ogs_pkbuf_t *pkbuf;

    store_session_context(sess);
    ogs_plmn_id_build(&amf_ue->nr_tai.plmn_id, 999, 70, 2);
    amf_ue->nr_tai.tac.v = 1;
    ogs_plmn_id_build(&amf_ue->nr_cgi.plmn_id, 999, 70, 2);

    /* a PDU SESSION MODIFICATION REQUEST */
    amf_ue->nr_cgi.cell_id = 0x11;
    memset(&transport, 0, sizeof(transport));
    transport.payload_container_type.value = OGS_NAS_PAYLOAD_CONTAINER_N1_SM_INFORMATION;
    transport.payload_container.length = sizeof(gsm);
    transport.payload_container.buffer = gsm;
    transport.presencemask = OGS_NAS_5GS_UL_NAS_TRANSPORT_PDU_SESSION_ID_PRESENT;
    transport.pdu_session_id = TEST_PSI;
    CHECK(gmm_handle_ul_nas_transport(source, amf_ue, &transport) == OGS_OK);
    CHECK(update_tells_the_cell(sess, 1, "000000011"));

    /* a Service Request */
    amf_ue->nr_cgi.cell_id = 0x12;
    amf_sbi_send_activating_session(source, sess, AMF_UPDATE_SM_CONTEXT_ACTIVATED);
    CHECK(update_tells_the_cell(sess, 2, "000000012"));

    /* an N2 handover */
    target = ran_ue_add(gnb, 2);
    ogs_assert(target);
    target->source_ue_id = source->id;
    target->amf_ue_id = amf_ue->id;
    handover_notify(gnb, target, 0x13);
    CHECK(update_tells_the_cell(sess, 3, "000000013"));

    /* an Xn handover */
    amf_ue->security_context_available = 1;
    amf_ue->mac_failed = 0;
    amf_ue->nas.ue.ksi = 1;
    path_switch_request(gnb, target, 0x14);
    CHECK(update_tells_the_cell(sess, 4, "000000014"));

    while ((pkbuf = sent_to_gnb(gnb)) != NULL)
        ogs_pkbuf_free(pkbuf);
    ran_ue_remove(source);
    remove_ue(amf_ue);
}

/* A PDU SESSION RESOURCE MODIFY RESPONSE that has the PDU session TEST_PSI in the Failed to Modify List, and nothing else */
static void modification_failed(amf_gnb_t *gnb, ran_ue_t *ran_ue)
{
    static const uint8_t transfer[] = { 0x00, 0x00 };
    NGAP_NGAP_PDU_t pdu;
    NGAP_PDUSessionResourceModifyResponse_t *response = CALLOC(1, sizeof(*response));
    NGAP_PDUSessionResourceModifyResponseIEs_t *ie[3];
    NGAP_PDUSessionResourceFailedToModifyListModRes_t *list = CALLOC(1, sizeof(*list));
    NGAP_PDUSessionResourceFailedToModifyItemModRes_t *item = CALLOC(1, sizeof(*item));
    int i;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome = CALLOC(1, sizeof(*pdu.choice.successfulOutcome));
    ogs_assert(response && list && item && pdu.choice.successfulOutcome);
    pdu.choice.successfulOutcome->procedureCode = NGAP_ProcedureCode_id_PDUSessionResourceModify;
    pdu.choice.successfulOutcome->value.present = NGAP_SuccessfulOutcome__value_PR_PDUSessionResourceModifyResponse;
    pdu.choice.successfulOutcome->value.choice.PDUSessionResourceModifyResponse = response;
    response->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_PDUSessionResourceModifyResponse);
    ogs_assert(response->protocolIEs);
    for (i = 0; i < 3; i++) {
        ie[i] = CALLOC(1, sizeof(*ie[i]));
        ogs_assert(ie[i]);
        ASN_SEQUENCE_ADD(response->protocolIEs, ie[i]);
    }
    ie[0]->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie[0]->value.present = NGAP_PDUSessionResourceModifyResponseIEs__value_PR_AMF_UE_NGAP_ID;
    ie[0]->value.choice.AMF_UE_NGAP_ID = CALLOC(1, sizeof(NGAP_AMF_UE_NGAP_ID_t));
    ogs_assert(ie[0]->value.choice.AMF_UE_NGAP_ID);
    asn_uint642INTEGER(ie[0]->value.choice.AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);
    ie[1]->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie[1]->value.present = NGAP_PDUSessionResourceModifyResponseIEs__value_PR_RAN_UE_NGAP_ID;
    ie[1]->value.choice.RAN_UE_NGAP_ID = CALLOC(1, sizeof(NGAP_RAN_UE_NGAP_ID_t));
    ogs_assert(ie[1]->value.choice.RAN_UE_NGAP_ID);
    *ie[1]->value.choice.RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;
    item->pDUSessionID = TEST_PSI;
    OCTET_STRING_fromBuf(&item->pDUSessionResourceModifyUnsuccessfulTransfer, (const char *)transfer, sizeof(transfer));
    ASN_SEQUENCE_ADD(&list->list, item);
    ie[2]->id = NGAP_ProtocolIE_ID_id_PDUSessionResourceFailedToModifyListModRes;
    ie[2]->value.present = NGAP_PDUSessionResourceModifyResponseIEs__value_PR_PDUSessionResourceFailedToModifyListModRes;
    ie[2]->value.choice.PDUSessionResourceFailedToModifyListModRes = list;

    ngap_handle_pdu_session_resource_modify_response(gnb, &pdu);
    ogs_ngap_free(&pdu);
}

/* TS 38.413 V19.4.0 clause 8.2.3.2: "Upon reception of the PDU SESSION RESOURCE MODIFY RESPONSE message the AMF shall, for each
 * PDU session indicated in the PDU Session ID IE, transfer transparently the PDU Session Resource Modify Response Transfer IE
 * or PDU Session Resource Modify Unsuccessful Transfer IE to each SMF associated with the concerned PDU session." */
static void test_failed_modification_goes_to_the_smf(amf_gnb_t *gnb)
{
    amf_ue_t *amf_ue = add_ue(gnb, 1);
    amf_sess_t *sess = amf_sess_find_by_psi(amf_ue, TEST_PSI);
    ogs_sbi_xact_t *xact;

    store_session_context(sess);
    modification_failed(gnb, ran_ue_find_by_id(amf_ue->ran_ue_id));
    CHECK(sent_to_gnb(gnb) == NULL);
    xact = ogs_list_last(&sess->sbi.xact_list);
    CHECK(xact && ogs_list_count(&sess->sbi.xact_list) == 1);
    CHECK(xact && xact->request && xact->request->http.content &&
            memmem(xact->request->http.content, xact->request->http.content_length, "\"PDU_RES_MOD_FAIL\"", 18));
    remove_ue(amf_ue);
}

/* A UE with the PDU sessions 5, 6 and 7, which the SMF has, and a \p message of it with a PDU session status of \p psimask, or
 * with an uplink data status when it is \p uplink */
static amf_ue_t *send_session_status(amf_gnb_t *gnb, uint8_t message, uint16_t psimask, bool uplink)
{
    const uint16_t psi_bits = (uint16_t)(psimask << 8 | psimask >> 8);
    amf_ue_t *amf_ue = add_ue(gnb, 1);
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    ogs_nas_5gs_registration_request_t registration;
    ogs_nas_5gs_service_request_t service;
    int psi;

    for (psi = 5; psi <= 7; psi++) {
        amf_sess_t *sess = psi == TEST_PSI ? amf_sess_find_by_psi(amf_ue, psi) : amf_sess_add(amf_ue, psi);

        ogs_assert(sess);
        store_session_context(sess);
    }
    ogs_plmn_id_build(&amf_ue->nr_tai.plmn_id, 999, 70, 2);
    amf_ue->nr_tai.tac.v = 1;
    ogs_plmn_id_build(&amf_ue->nr_cgi.plmn_id, 999, 70, 2);
    amf_ue->policy_association.id = ogs_strdup("1");        /* the PCF is not asked for the policy of the UE */
    amf_ue->nas.message_type = message;

    if (message == OGS_NAS_5GS_SERVICE_REQUEST) {
        memset(&service, 0, sizeof(service));
        service.presencemask = uplink ? OGS_NAS_5GS_SERVICE_REQUEST_UPLINK_DATA_STATUS_PRESENT :
            OGS_NAS_5GS_SERVICE_REQUEST_PDU_SESSION_STATUS_PRESENT;
        service.pdu_session_status.length = service.uplink_data_status.length = 2;
        service.pdu_session_status.psi = service.uplink_data_status.psi = psi_bits;
        CHECK(gmm_handle_service_update(ran_ue, amf_ue, &service) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    } else {
        memset(&registration, 0, sizeof(registration));
        registration.presencemask = uplink ? OGS_NAS_5GS_REGISTRATION_REQUEST_UPLINK_DATA_STATUS_PRESENT :
            OGS_NAS_5GS_REGISTRATION_REQUEST_PDU_SESSION_STATUS_PRESENT;
        registration.pdu_session_status.length = registration.uplink_data_status.length = 2;
        registration.pdu_session_status.psi = registration.uplink_data_status.psi = psi_bits;
        CHECK(gmm_handle_registration_update(ran_ue, amf_ue, &registration) == OGS_5GMM_CAUSE_REQUEST_ACCEPTED);
    }
    return amf_ue;
}

/* Whether the AMF has sent one message for the UE, with the PDU sessions of \p psimask in its PDU session status and, unless it
 * is 0, those of \p failed in its PDU session reactivation result */
static bool sent_session_status(amf_gnb_t *gnb, uint16_t psimask, uint16_t failed)
{
    uint8_t ie[] = { 0x50, 2, psimask & 0xff, psimask >> 8 };
    uint8_t result[] = { 0x26, 2, failed & 0xff, failed >> 8 };
    ogs_pkbuf_t *pkbuf = sent_to_gnb(gnb);
    bool found;

    if (!pkbuf)
        return false;
    found = memmem(pkbuf->data, pkbuf->len, ie, sizeof(ie)) != NULL && !ogs_list_first(&gnb->sctp.write_queue) &&
        (!failed || memmem(pkbuf->data, pkbuf->len, result, sizeof(result)));
    ogs_pkbuf_free(pkbuf);
    return found;
}

/* TS 24.501 V19.8.0 clause 5.6.1.4.1: "perform a local release of all those PDU sessions which are not in 5GSM state PDU SESSION
 * INACTIVE on the AMF side associated with the access type the SERVICE REQUEST message is sent over, but are indicated by the UE
 * as being in 5GSM state PDU SESSION INACTIVE; and" "request the SMF to perform a local release of all those PDU sessions." The
 * registration does it too (clause 5.5.1.3.4), and the AMF releases them also when the SMF does not answer. */
static void test_sessions_that_the_ue_does_not_have_are_released(amf_gnb_t *gnb)
{
    static const uint8_t messages[] = { OGS_NAS_5GS_SERVICE_REQUEST, OGS_NAS_5GS_REGISTRATION_REQUEST };
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(messages); i++) {
        amf_ue_t *amf_ue = send_session_status(gnb, messages[i], 1 << 6, false);
        ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
        amf_sess_t *gone = amf_sess_find_by_psi(amf_ue, 5), *silent = amf_sess_find_by_psi(amf_ue, 7);
        ogs_sbi_xact_t *xact = ogs_list_first(&gone->sbi.xact_list);
        int state;

        CHECK(amf_sess_xact_count(amf_ue) == 2 && xact && ogs_list_first(&silent->sbi.xact_list));
        CHECK(ogs_list_empty(&amf_sess_find_by_psi(amf_ue, 6)->sbi.xact_list));
        if (!xact)
            continue;
        CHECK(strstr(xact->request->h.uri, "/sm-contexts/1/release") &&
                strstr(xact->request->http.content, "\"PDU_SESSION_STATUS_MISMATCH\""));
        CHECK(!ogs_list_first(&gnb->sctp.write_queue));

        /* one release is answered and the other is not: then the UE is */
        state = xact->state;
        ogs_sbi_xact_remove(xact);
        CHECK(amf_nsmf_pdusession_handle_release_sm_context(amf_ue, ran_ue, gone, state) == OGS_OK);
        CHECK(!ogs_list_first(&gnb->sctp.write_queue));
        amf_nnrf_handle_failed_amf_discovery(ogs_list_first(&silent->sbi.xact_list));
        CHECK(!amf_sess_find_by_psi(amf_ue, 5) && amf_sess_find_by_psi(amf_ue, 6) && !amf_sess_find_by_psi(amf_ue, 7));
        CHECK(sent_session_status(gnb, 1 << 6, 0));
        remove_ue(amf_ue);
    }
}

/* The answer of the SMF, with \p status, to the request that the session has under way */
static void smf_fails(amf_ue_t *amf_ue, amf_sess_t *sess, int status)
{
    ogs_sbi_xact_t *xact = ogs_list_first(&sess->sbi.xact_list);
    ogs_sbi_message_t message;
    int state;

    CHECK(xact != NULL);
    if (!xact)
        return;
    state = xact->state;
    ogs_sbi_xact_remove(xact);
    memset(&message, 0, sizeof(message));
    message.res_status = status;
    amf_nsmf_pdusession_handle_update_sm_context(
            amf_ue, ran_ue_find_by_id(amf_ue->ran_ue_id), sess, state, &message);
}

/* TS 38.413 V19.4.0 clause 8.3.2.2: "The UE Context Release procedure should be initiated upon reception of a UE CONTEXT RELEASE
 * REQUEST message with the Cause IE set to a value different than" with any answer of the SMFs to the deactivation, as that of
 * one that has the PDU session under release, or with none. */
static void test_ue_context_is_released_without_the_deactivation(amf_gnb_t *gnb)
{
    int answered;

    for (answered = 0; answered <= 1; answered++) {
        amf_ue_t *amf_ue = add_ue(gnb, 1);
        ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
        amf_sess_t *first = amf_sess_find_by_psi(amf_ue, TEST_PSI), *second = amf_sess_add(amf_ue, TEST_PSI + 1);
        ogs_ngap_message_t pdu;
        ogs_pkbuf_t *pkbuf;

        store_session_context(first);
        store_session_context(second);
        ran_ue->deactivation.group = NGAP_Cause_PR_radioNetwork;
        ran_ue->deactivation.cause = NGAP_CauseRadioNetwork_release_due_to_ngran_generated_reason;
        amf_sbi_send_deactivate_all_sessions(ran_ue, amf_ue, AMF_UPDATE_SM_CONTEXT_DEACTIVATED,
                ran_ue->deactivation.group, ran_ue->deactivation.cause);
        CHECK(amf_sess_xact_count(amf_ue) == 2);

        smf_fails(amf_ue, first, OGS_SBI_HTTP_STATUS_FORBIDDEN);
        CHECK(!ogs_list_first(&gnb->sctp.write_queue));
        if (answered)
            smf_fails(amf_ue, second, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT);
        else
            amf_nnrf_handle_failed_amf_discovery(ogs_list_first(&second->sbi.xact_list));

        pkbuf = sent_to_gnb(gnb);
        CHECK(pkbuf && !ogs_list_first(&gnb->sctp.write_queue));
        if (pkbuf) {
            CHECK(ogs_ngap_decode(&pdu, pkbuf) == OGS_OK && pdu.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
                    pdu.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_UEContextRelease);
            ogs_ngap_free(&pdu);
            ogs_pkbuf_free(pkbuf);
        }
        remove_ue(amf_ue);
    }
}

/* TS 24.501 V19.8.0 clause 5.6.1.4.1: "If the user-plane resources cannot be established for a PDU session, the AMF shall include
 * the PDU session reactivation result IE in the SERVICE ACCEPT message indicating that user-plane resources for the
 * corresponding PDU session cannot be re-established". The UE asks for the PDU sessions 5, that the SMF activates, 6, that the
 * SMF does not have, 7, that the SMF cannot activate, and 9, that the AMF does not have. */
static void test_ue_is_told_of_the_sessions_that_are_not_activated(amf_gnb_t *gnb)
{
    static const uint8_t messages[] = { OGS_NAS_5GS_SERVICE_REQUEST, OGS_NAS_5GS_REGISTRATION_REQUEST };
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(messages); i++) {
        amf_ue_t *amf_ue = send_session_status(gnb, messages[i], 1 << 5 | 1 << 6 | 1 << 7 | 1 << 9, true);
        amf_sess_t *active = amf_sess_find_by_psi(amf_ue, 5);
        ogs_pkbuf_t *transfer = ogs_pkbuf_alloc(NULL, 3);

        ran_ue_find_by_id(amf_ue->ran_ue_id)->initial_context_setup_request_sent = true;
        CHECK(amf_sess_xact_count(amf_ue) == 3);
        ogs_pkbuf_put_data(transfer, test_transfer, 3);
        AMF_SESS_STORE_N2_TRANSFER(active, pdu_session_resource_setup_request, transfer);
        ogs_sbi_xact_remove(ogs_list_first(&active->sbi.xact_list));

        smf_fails(amf_ue, amf_sess_find_by_psi(amf_ue, 6), OGS_SBI_HTTP_STATUS_NOT_FOUND);
        CHECK(!ogs_list_first(&gnb->sctp.write_queue));
        smf_fails(amf_ue, amf_sess_find_by_psi(amf_ue, 7), OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT);
        CHECK(!amf_sess_find_by_psi(amf_ue, 6) && amf_sess_find_by_psi(amf_ue, 7));
        CHECK(sent_session_status(gnb, 1 << 5 | 1 << 7, 1 << 6 | 1 << 7 | 1 << 9));
        CHECK(!active->transfer.pdu_session_resource_setup_request);
        remove_ue(amf_ue);

        /* no answer of any SMF */
        amf_ue = send_session_status(gnb, messages[i], 1 << 5, true);
        amf_ue->nas.present.pdu_session_status = 1;
        amf_nnrf_handle_failed_amf_discovery(ogs_list_first(&amf_sess_find_by_psi(amf_ue, 5)->sbi.xact_list));
        CHECK(sent_session_status(gnb, 1 << 5 | 1 << 6 | 1 << 7, 1 << 5));

        /* a PDU session that the SMF has not created is not one of the AMF */
        CLEAR_SESSION_CONTEXT(amf_sess_find_by_psi(amf_ue, 7));
        CHECK(nas_5gs_send_service_accept(amf_ue) == OGS_OK);
        CHECK(sent_session_status(gnb, 1 << 5 | 1 << 6, 1 << 5));
        remove_ue(amf_ue);
    }
}

/* TS 24.501 V19.8.0 clause 6.4.1.2: "If the UE is registered to a network which does not support ATSSS, the UE shall not request
 * to establish an MA PDU session." The message goes back to the UE that does it, and no SMF is asked. */
static void test_ma_pdu_request_is_sent_back(amf_gnb_t *gnb)
{
    uint8_t gsm[] = { OGS_NAS_EXTENDED_PROTOCOL_DISCRIMINATOR_5GSM, 0, 1,
        OGS_NAS_5GS_PDU_SESSION_ESTABLISHMENT_REQUEST, 0xff, 0xff };
    amf_ue_t *amf_ue = add_ue(gnb, 1);
    ogs_nas_5gs_ul_nas_transport_t transport;
    ogs_pkbuf_t *pkbuf;
    int psi;

    store_session_context(amf_sess_find_by_psi(amf_ue, TEST_PSI));
    for (psi = TEST_PSI; psi <= TEST_PSI + 1; psi++) {
        gsm[1] = psi;
        memset(&transport, 0, sizeof(transport));
        transport.payload_container_type.value = OGS_NAS_PAYLOAD_CONTAINER_N1_SM_INFORMATION;
        transport.payload_container.length = sizeof(gsm);
        transport.payload_container.buffer = gsm;
        transport.presencemask = OGS_NAS_5GS_UL_NAS_TRANSPORT_PDU_SESSION_ID_PRESENT |
            OGS_NAS_5GS_UL_NAS_TRANSPORT_REQUEST_TYPE_PRESENT;
        transport.pdu_session_id = psi;
        transport.request_type.value = OGS_NAS_5GS_REQUEST_TYPE_MA_PDU_REQUEST;
        CHECK(gmm_handle_ul_nas_transport(ran_ue_find_by_id(amf_ue->ran_ue_id), amf_ue, &transport) == OGS_ERROR);
        pkbuf = sent_to_gnb(gnb);
        CHECK(pkbuf && memmem(pkbuf->data, pkbuf->len, gsm, sizeof(gsm)));
        if (pkbuf)
            ogs_pkbuf_free(pkbuf);
        CHECK(amf_sess_xact_count(amf_ue) == 0);
    }
    /* the PDU session that the UE has stays, and there is no other */
    CHECK(amf_sess_find_by_psi(amf_ue, TEST_PSI) && !amf_sess_find_by_psi(amf_ue, TEST_PSI + 1));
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
    test_n1_only_modification_is_taken(gnb);
    test_failed_modification_goes_to_the_smf(gnb);
    test_smf_is_told_where_the_ue_is(gnb);
    test_sessions_that_the_ue_does_not_have_are_released(gnb);
    test_ue_context_is_released_without_the_deactivation(gnb);
    test_ue_is_told_of_the_sessions_that_are_not_activated(gnb);
    test_ma_pdu_request_is_sent_back(gnb);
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
