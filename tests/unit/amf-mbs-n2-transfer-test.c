/*
 * Unit test of the answer of the AMF to the N2MessageTransfer request of the MB-SMF (Namf_MBSCommunication, multicast
 * MBS sessions) for an MBS session that the AMF does not know. The handler is called as the SBI server calls it; what it
 * answers is caught by wrapping the sending of the answer (ld --wrap), and the stream that the answer goes to is a stand-in
 * that the wrapped lookup of the stream by its id gives. The AMF answers a request that it handed to NG-RAN nodes when the
 * first of them has answered, which the test does as the NGAP handlers do. Runs on its own with
 * `meson test amf-mbs-n2-transfer`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "namf-handler.h"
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
    char dir[] = "/tmp/amf-mbs-n2-transfer-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbs-n2-transfer", "-c", path, NULL };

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

static ogs_tmgi_t make_tmgi(const char *service_id)
{
    ogs_tmgi_t tmgi;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)service_id;
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    return tmgi;
}

static amf_gnb_t *make_gnb(uint32_t gnb_id)
{
    amf_gnb_t *gnb = ogs_calloc(1, sizeof(*gnb));

    ogs_plmn_id_build(&gnb->plmn_id, 999, 70, 2);
    gnb->gnb_id = gnb_id;
    gnb->gnb_id_bit_length = 22;
    /* the gNB ID as the bit string of NG Setup carries it: left aligned in three octets */
    gnb->gnb_id_buf[0] = (gnb_id << 2) >> 16;
    gnb->gnb_id_buf[1] = (gnb_id << 2) >> 8;
    gnb->gnb_id_buf[2] = (gnb_id << 2);
    gnb->id = (ogs_pool_id_t)gnb_id;
    return gnb;
}

/* The nodes the N2 message was handed to, instead of an NGAP association */
static amf_gnb_t *sent_to[8];
static int num_sent_to;

/* The NID of the MBS Session ID of the MULTICAST SESSION ACTIVATION REQUEST that was sent to each node: empty when it has none */
static char sent_nid[8][16];

static int record_sender(amf_gnb_t *gnb, ogs_pkbuf_t *pkbuf)
{
    ogs_ngap_message_t decoded;
    int i;

    memset(&decoded, 0, sizeof(decoded));
    if (num_sent_to < (int)OGS_ARRAY_SIZE(sent_to))
        sent_nid[num_sent_to][0] = '\0';
    if (ogs_ngap_decode(&decoded, pkbuf) == OGS_OK &&
            decoded.present == NGAP_NGAP_PDU_PR_initiatingMessage &&
            decoded.choice.initiatingMessage->value.present == NGAP_InitiatingMessage__value_PR_MulticastSessionActivationRequest) {
        NGAP_MulticastSessionActivationRequest_t *m =
            decoded.choice.initiatingMessage->value.choice.MulticastSessionActivationRequest;

        for (i = 0; m && i < OGS_ASN_LIST_COUNT(m->protocolIEs); i++) {
            NGAP_MulticastSessionActivationRequestIEs_t *ie = OGS_ASN_LIST_GET(m->protocolIEs, i);

            if (ie->value.present == NGAP_MulticastSessionActivationRequestIEs__value_PR_MBS_SessionID &&
                    num_sent_to < (int)OGS_ARRAY_SIZE(sent_to)) {
                char *nid = ogs_ngap_ASN_to_mbs_session_nid(ie->value.choice.MBS_SessionID);

                if (nid) {
                    snprintf(sent_nid[num_sent_to], sizeof(sent_nid[0]), "%s", nid);
                    ogs_free(nid);
                }
            }
        }
    }
    ogs_ngap_free(&decoded);
    ogs_pkbuf_free(pkbuf);
    if (num_sent_to < (int)OGS_ARRAY_SIZE(sent_to))
        sent_to[num_sent_to++] = gnb;
    return OGS_OK;
}

static bool was_sent_to(const amf_gnb_t *gnb)
{
    int i;

    for (i = 0; i < num_sent_to; i++)
        if (sent_to[i] == gnb)
            return true;
    return false;
}

/* What the handler of the N2MessageTransfer answered: the status and the "cause" of its ProblemDetails */
static int answered_status;
static char answered_cause[64];
static int num_answers;

/* The stream of the request: the AMF keeps its id while it waits for the NG-RAN nodes and finds it again to answer */
#define STREAM_ID 77
static ogs_sbi_stream_common_t request_stream;

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    return id == STREAM_ID ? (void *)&request_stream : NULL;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    num_answers++;
    answered_status = status;
    snprintf(answered_cause, sizeof(answered_cause), "%s", cause ? cause : "");
    return true;
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    num_answers++;
    answered_status = response->status;
    answered_cause[0] = '\0';
    ogs_sbi_response_free(response);
    return true;
}

#define RAN_ID_JSON(value) "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"" value "\"}}"

/* The NID of the MBS Session ID of the next N2MessageTransfer request, NULL for none */
static const char *request_nid;

/* An N2MessageTransfer request as the AMF receives it, from its JSON: the session TMGI 000001, an activation, with the
 * RAN-ID-LIST feature and a list of nodes if they are given */
static OpenAPI_mbs_n2_message_transfer_req_data_t *n2_message_transfer_request(
        const char *ran_ids_json, int area_session_id)
{
    char text[1200], nid_json[64] = "";
    cJSON *json;
    OpenAPI_mbs_n2_message_transfer_req_data_t *request;

    if (request_nid)
        snprintf(nid_json, sizeof(nid_json), ",\"nid\":\"%s\"", request_nid);
    snprintf(text, sizeof(text),
            "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}%s},"
            "\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_ACT_REQ\",\"ngapData\":{\"contentId\":\"c\"}},"
            "\"supportedFeatures\":\"1\"%s%s}",
            nid_json,
            area_session_id >= 0 ? ",\"areaSessionId\":5" : "",
            "");
    if (ran_ids_json) {
        size_t n = strlen(text);

        snprintf(text + n - 1, sizeof(text) - n + 1, ",\"ranNodeIdList\":%s}", ran_ids_json);
    }
    json = cJSON_Parse(text);
    request = json ? OpenAPI_mbs_n2_message_transfer_req_data_parseFromJSON(json) : NULL;
    if (json) cJSON_Delete(json);
    return request;
}

/* The request of the MB-SMF to the AMF as the handler receives it: the JSON, and the N2 information as the binary part
 * its contentId names */
static int post_n2_message_transfer(OpenAPI_mbs_n2_message_transfer_req_data_t *request)
{
    ogs_sbi_message_t recvmsg;
    int rv;

    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.MbsN2MessageTransferReqData = request;
    recvmsg.num_of_part = 1;
    recvmsg.part[0].content_id = (char *)"c";
    recvmsg.part[0].pkbuf = ogs_pkbuf_alloc(NULL, 8);
    ogs_pkbuf_put_data(recvmsg.part[0].pkbuf, "\x01\x02\x03\x04", 4);

    num_answers = 0;
    answered_status = 0;
    answered_cause[0] = '\0';
    memset(&request_stream, 0, sizeof(request_stream));
    request_stream.id = STREAM_ID;
    rv = amf_namf_mbs_comm_handle_n2_message_transfer((ogs_sbi_stream_t *)&request_stream, &recvmsg);

    ogs_pkbuf_free(recvmsg.part[0].pkbuf);
    return rv;
}

/* TS 29.518 V19.8.0 clause 6.6.3.1.4.2.2: “When the MBS Session ID is not found in the NF Service Producer (i.e. AMF) the "cause" attribute shall be set to: - MBS_SESSION_NOT_FOUND” (response code 404 Not Found).
 * TS 29.518 V19.8.0 clause 6.6.7.3: “Indicates the MBS related N2 Message transfer has failed due to the MBS Session ID being unknown to the AMF.”
 * A request that is handed to NG-RAN nodes is answered with the first success of one of them (TS 29.518 V19.8.0 clause 5.7.2.2:
 * “The AMF should respond success when it receives the first successful response from the NG-RAN(s).”), the one for a session that
 * the AMF does not know at once. */
static void test_fbd4116fba2f_3bf53004b2f1_n2_message_transfer_of_an_unknown_session(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    amf_gnb_t *a = make_gnb(0x100);
    amf_mbs_multicast_gnb_context_t *ctx;
    OpenAPI_mbs_n2_message_transfer_req_data_t *request;

    amf_namf_mbs_comm_set_ngap_sender(record_sender);
    ogs_list_add(&amf_self()->gnb_list, a);

    /* nothing named, nothing stored: 404 with the cause of the table at once, and nothing is sent */
    num_sent_to = 0;
    request = n2_message_transfer_request(NULL, -1);
    CHECK(request != NULL);
    CHECK(post_n2_message_transfer(request) == OGS_OK);
    CHECK(num_answers == 1 && answered_status == 404);
    CHECK(strcmp(answered_cause, "MBS_SESSION_NOT_FOUND") == 0);
    CHECK(num_sent_to == 0);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* the node has established shared delivery of the session: the message is sent, and the 200 OK is for the answer of the node */
    ctx = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, a);
    ctx->established = true;
    request = n2_message_transfer_request(NULL, -1);
    CHECK(post_n2_message_transfer(request) == OGS_OK);
    CHECK(num_sent_to == 1 && was_sent_to(a));
    CHECK(num_answers == 0 && !ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    amf_namf_mbs_comm_ran_answered(a, &t1, NULL, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, NULL);
    CHECK(num_answers == 1 && answered_status == 200 && answered_cause[0] == '\0');
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* the session of another area is not the session stored: 404 at once */
    num_sent_to = 0;
    request = n2_message_transfer_request(NULL, 5);
    CHECK(request && request->is_area_session_id && request->area_session_id == 5);
    CHECK(post_n2_message_transfer(request) == OGS_OK);
    CHECK(num_answers == 1 && answered_status == 404 && strcmp(answered_cause, "MBS_SESSION_NOT_FOUND") == 0);
    CHECK(num_sent_to == 0);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);
    amf_mbs_multicast_gnb_context_release(&t1, NULL, false, 0, a);

    /* a list of nodes of the MB-SMF names the nodes to send to; the table does not ask for the session to be stored: the
     * message is sent and the 200 OK is for the answer of the node */
    num_sent_to = 0;
    request = n2_message_transfer_request("[" RAN_ID_JSON("000100") "]", -1);
    CHECK(request && request->ran_node_id_list);
    CHECK(post_n2_message_transfer(request) == OGS_OK);
    CHECK(num_sent_to == 1 && was_sent_to(a));
    CHECK(num_answers == 0);
    amf_namf_mbs_comm_ran_answered(a, &t1, NULL, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, NULL);
    CHECK(num_answers == 1 && answered_status == 200);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    amf_namf_mbs_comm_set_ngap_sender(NULL);
    ogs_list_remove(&amf_self()->gnb_list, a);
    ogs_free(a);
}

/* The N2 message of an N2MessageTransfer is for the NG-RAN nodes that have the session of the TMGI and the NID of the MBS Session
 * ID: an MBS session in an SNPN is identified by both, so a node that holds the TMGI under another NID, or under none, is not a
 * node of the session; a NID that is not eleven hexadecimal digits is a bad request.
 *
 * TS 29.518 V19.8.0 clause 5.7.2.2: “MBS Session ID (i.e. TMGI, or TMGI and NID for an MBS session in an SNPN);”
 * TS 29.571 V19.8.0 clause 5.9.4.1: “Network Identity used together with the TMGI to identify an MBS session in an SNPN”
 */
static void test_0489ebda6ff7_2003611b52ba_the_n2_message_transfer_goes_to_the_nodes_of_the_session_of_its_nid(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    amf_gnb_t *a = make_gnb(0x100), *b = make_gnb(0x200);
    amf_mbs_multicast_gnb_context_t *ctx_a, *ctx_b;
    OpenAPI_mbs_n2_message_transfer_req_data_t *request;

    amf_namf_mbs_comm_set_ngap_sender(record_sender);
    ogs_list_add(&amf_self()->gnb_list, a);
    ogs_list_add(&amf_self()->gnb_list, b);
    ctx_a = amf_mbs_multicast_gnb_context_create(&t1, "00000000001", false, 0, a);
    ctx_b = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, b);
    ctx_a->established = true;
    ctx_b->established = true;

    /* the NID of the request is that of the node A: the message is for A, and the answer of A is the success; the answer of the
     * node B for the session without a NID is not an answer to this request */
    request_nid = "00000000001";
    num_sent_to = 0;
    request = n2_message_transfer_request(NULL, -1);
    CHECK(request && request->mbs_session_id && request->mbs_session_id->nid);
    CHECK(post_n2_message_transfer(request) == OGS_OK);
    CHECK(num_sent_to == 1 && was_sent_to(a) && !was_sent_to(b));
    CHECK(strcmp(sent_nid[0], "00000000001") == 0);     /* the message names the NID of the session */
    CHECK(num_answers == 0 && !ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    amf_namf_mbs_comm_ran_answered(b, &t1, NULL, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, NULL);
    amf_namf_mbs_comm_ran_answered(a, &t1, "00000000002", OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, NULL);
    CHECK(num_answers == 0 && !ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    amf_namf_mbs_comm_ran_answered(a, &t1, "00000000001", OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, NULL);
    CHECK(num_answers == 1 && answered_status == 200);
    CHECK(ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* the digits of a NID are the same in either case */
    ctx_a->nid[10] = 'A';
    request_nid = "0000000000a";
    num_sent_to = 0;
    request = n2_message_transfer_request(NULL, -1);
    CHECK(post_n2_message_transfer(request) == OGS_OK);
    CHECK(num_sent_to == 1 && was_sent_to(a) && !was_sent_to(b));
    amf_namf_mbs_comm_ran_answered(a, &t1, "0000000000A", OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, NULL);
    CHECK(num_answers == 1 && answered_status == 200);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* a request without a NID is for the session without one: B */
    request_nid = NULL;
    num_sent_to = 0;
    request = n2_message_transfer_request(NULL, -1);
    CHECK(post_n2_message_transfer(request) == OGS_OK);
    CHECK(num_sent_to == 1 && was_sent_to(b) && !was_sent_to(a));
    CHECK(sent_nid[0][0] == '\0');                      /* a session without a NID has none in the message */
    amf_namf_mbs_comm_ran_answered(b, &t1, NULL, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, NULL);
    CHECK(num_answers == 1 && answered_status == 200);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* a NID that no node holds the session under is a session that the AMF does not know: 404 at once, nothing is sent */
    request_nid = "00000000002";
    num_sent_to = 0;
    request = n2_message_transfer_request(NULL, -1);
    CHECK(post_n2_message_transfer(request) == OGS_OK);
    CHECK(num_answers == 1 && answered_status == 404 && strcmp(answered_cause, "MBS_SESSION_NOT_FOUND") == 0);
    CHECK(num_sent_to == 0 && ogs_list_empty(&amf_self()->amf_mbs_comm_transfer_list));
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* a NID that is not eleven hexadecimal digits is a bad request */
    request_nid = "123";
    request = n2_message_transfer_request(NULL, -1);
    CHECK(request != NULL);
    CHECK(post_n2_message_transfer(request) == OGS_ERROR);
    CHECK(num_answers == 1 && answered_status == 400);
    CHECK(num_sent_to == 0);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);
    request_nid = NULL;

    amf_mbs_multicast_gnb_context_release(&t1, "0000000000A", false, 0, a);
    amf_mbs_multicast_gnb_context_release(&t1, NULL, false, 0, b);
    amf_namf_mbs_comm_set_ngap_sender(NULL);
    ogs_list_remove(&amf_self()->gnb_list, a);
    ogs_list_remove(&amf_self()->gnb_list, b);
    ogs_free(a);
    ogs_free(b);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_fbd4116fba2f_3bf53004b2f1_n2_message_transfer_of_an_unknown_session();
    test_0489ebda6ff7_2003611b52ba_the_n2_message_transfer_goes_to_the_nodes_of_the_session_of_its_nid();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbs-n2-transfer: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
