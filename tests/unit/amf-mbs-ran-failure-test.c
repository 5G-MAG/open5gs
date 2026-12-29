/*
 * Unit tests of the Namf_MBSCommunication N2MessageTransfer distribution of the AMF (src/amf/namf-handler.c): the failures
 * that the AMF itself detects for the NG-RAN nodes named by the MB-SMF (no association, the hand over fails) are
 * notified to the MB-SMF in a Notify request, with the ranFailureIndication and no ranFailureCause.
 *
 * Cases of board 84: 2751a174933e (ranFailureIndication, shall) and ba584e04c33a (the AMF shall report failures of the
 * N2 procedure with an NG RAN node of the list, shall). f3ea636e5fd2 (the failureList of the 200 OK, may) is not done: the
 * clause lets the AMF report in the 200 OK or in a subsequent Notify request, and the Notify request is used.
 *
 * Self-contained (its own main): `meson test amf-mbs-ran-failure`.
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
    char dir[] = "/tmp/amf-mbs-ran-failure-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbs-ran-failure", "-c", path, NULL };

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

static bool fail_sending;

static int record_sender(amf_gnb_t *gnb, ogs_pkbuf_t *pkbuf)
{
    (void)gnb;
    ogs_pkbuf_free(pkbuf);
    return fail_sending ? OGS_ERROR : OGS_OK;
}

#define RAN_ID_JSON(value) "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"" value "\"}}"

/* An N2MessageTransfer request as the AMF receives it, from its JSON */
static OpenAPI_mbs_n2_message_transfer_req_data_t *n2_message_transfer_request(
        const char *features, const char *ran_ids_json, const char *notify_uri, const char *correlation_id)
{
    char text[1200];
    cJSON *json;
    OpenAPI_mbs_n2_message_transfer_req_data_t *request;
    size_t n;

    snprintf(text, sizeof(text),
            "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_ACT_REQ\",\"ngapData\":{\"contentId\":\"c\"}}}");
    if (features) {
        n = strlen(text);
        snprintf(text + n - 1, sizeof(text) - n + 1, ",\"supportedFeatures\":\"%s\"}", features);
    }
    if (ran_ids_json) {
        n = strlen(text);
        snprintf(text + n - 1, sizeof(text) - n + 1, ",\"ranNodeIdList\":%s}", ran_ids_json);
    }
    if (notify_uri) {
        n = strlen(text);
        snprintf(text + n - 1, sizeof(text) - n + 1, ",\"notifyUri\":\"%s\"}", notify_uri);
    }
    if (correlation_id) {
        n = strlen(text);
        snprintf(text + n - 1, sizeof(text) - n + 1, ",\"notifyCorrelationId\":\"%s\"}", correlation_id);
    }
    json = cJSON_Parse(text);
    request = json ? OpenAPI_mbs_n2_message_transfer_req_data_parseFromJSON(json) : NULL;
    if (json) cJSON_Delete(json);
    return request;
}

/* The notifications the AMF sent */
static ogs_sbi_request_t *notification[4];
static char *notification_uri[4];
static int num_notification;

static int record_notify_sender(const char *notify_uri, ogs_sbi_request_t *request)
{
    if (num_notification < (int)OGS_ARRAY_SIZE(notification)) {
        notification_uri[num_notification] = ogs_strdup(notify_uri);
        notification[num_notification++] = request;
    } else {
        ogs_sbi_request_free(request);
    }
    return OGS_OK;
}

static void forget_notifications(void)
{
    int i;

    for (i = 0; i < num_notification; i++) {
        ogs_free(notification_uri[i]);
        ogs_sbi_request_free(notification[i]);
    }
    num_notification = 0;
}

static const char *content_of(int index)
{
    return index < num_notification && notification[index]->http.content ? notification[index]->http.content : "";
}

static int count_of(const char *haystack, const char *needle)
{
    int n = 0;

    for (; (haystack = strstr(haystack, needle)) != NULL; haystack += strlen(needle))
        n++;
    return n;
}

/*
 * TS 29.518 V19.8.0 clause 5.7.2.2: “If the AMF supports the RAN-ID-LIST feature (see clause 6.6.8), and if the request included a list of NG RAN node IDs and a notification URI where to be notified about failures, the AMF shall report failure(s) of the N2 MBS related N2 procedure with an NG RAN node in this list by including the failureList IE in the "200 OK" response or in a subsequent Notify request towards the notification URI received in the request.”
 *
 * TS 29.518 V19.8.0 clause 5.7.2.3: “one or more failures including, for each failure, the related NG-RAN Node ID and failure cause.”
 *
 * TS 29.518 V19.8.0 clause 6.6.6.2.6: “This IE shall be present if the AMF cannot deliver the MBS related N2 message to the NG-RAN node. (NOTE)”
 *
 * TS 29.518 V19.8.0 clause 6.6.6.2.6: “NOTE: Either the ranFailureCause IE or the ranFailureIndication IE shall be present.”
 *
 * TS 29.518 V19.8.0 clause 6.6.6.3.4: “The AMF cannot reach the NG RAN node when sending the MBS related N2 message.”
 *
 * The AMF reports in a Notify request, which the clause allows in place of the failureList of the 200 OK.
 */
static void test_2751a174933e_amf_failures_are_notified(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    amf_gnb_t *a = make_gnb(0x100), *b = make_gnb(0x200);
    OpenAPI_mbs_n2_message_transfer_req_data_t *request;
    amf_mbs_comm_result_t result;
    ogs_pkbuf_t *pdu = ogs_pkbuf_alloc(NULL, 8);

    ogs_pkbuf_put_data(pdu, "\x01\x02\x03\x04", 4);
    amf_namf_mbs_comm_set_ngap_sender(record_sender);
    amf_namf_mbs_comm_set_notify_sender(record_notify_sender);
    ogs_list_add(&amf_self()->gnb_list, a);
    ogs_list_add(&amf_self()->gnb_list, b);

    /* the list names A (connected), 0x500 (no association) and B (connected): only the node with no association fails */
    request = n2_message_transfer_request("1",
            "[" RAN_ID_JSON("000100") "," RAN_ID_JSON("000500") "," RAN_ID_JSON("000200") "]",
            "http://127.0.0.30:9999/notify", "corr-7");
    CHECK(request && request->ran_node_id_list && request->ran_node_id_list->count == 3);
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    CHECK(result.sent == 2 && result.not_connected == 1 && result.send_failed == 0);
    CHECK(result.failures == NULL);
    CHECK(num_notification == 1);
    if (num_notification == 1) {
        const char *c = content_of(0);

        CHECK(strcmp(notification_uri[0], "http://127.0.0.30:9999/notify") == 0);
        CHECK(strstr(c, "\"000001\"") != NULL);
        CHECK(strstr(c, "\"failureList\"") != NULL);
        CHECK(strstr(c, "\"gNBValue\":\"000500\"") != NULL);
        CHECK(strstr(c, "\"000100\"") == NULL && strstr(c, "\"000200\"") == NULL);
        CHECK(count_of(c, "\"ranFailureIndication\":\"NG_RAN_NOT_REACHABLE\"") == 1);
        CHECK(strstr(c, "\"ranFailureCause\"") == NULL);
        CHECK(strstr(c, "\"notifyCorrelationId\":\"corr-7\"") != NULL);
    }
    forget_notifications();
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* a hand over that fails is a node the AMF cannot reach as well: one Notify request names both nodes */
    fail_sending = true;
    request = n2_message_transfer_request("1", "[" RAN_ID_JSON("000100") "," RAN_ID_JSON("000200") "]",
            "http://127.0.0.30:9999/notify", NULL);
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    CHECK(result.sent == 0 && result.send_failed == 2);
    CHECK(num_notification == 1);
    if (num_notification == 1) {
        const char *c = content_of(0);

        CHECK(strstr(c, "\"gNBValue\":\"000100\"") != NULL && strstr(c, "\"gNBValue\":\"000200\"") != NULL);
        CHECK(count_of(c, "\"ranFailureIndication\":\"NG_RAN_NOT_REACHABLE\"") == 2);
        CHECK(strstr(c, "\"notifyCorrelationId\"") == NULL);
    }
    forget_notifications();
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);
    fail_sending = false;

    /* nothing failed: no Notify request (the failureList is 1..N, never empty) */
    request = n2_message_transfer_request("1", "[" RAN_ID_JSON("000100") "]", "http://127.0.0.30:9999/notify", NULL);
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    CHECK(result.sent == 1 && num_notification == 0);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* without a notification URI the consumer asked for no report */
    request = n2_message_transfer_request("1", "[" RAN_ID_JSON("000500") "]", NULL, NULL);
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    CHECK(result.not_connected == 1 && num_notification == 0 && result.failures == NULL);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* without the RAN-ID-LIST feature of the consumer the list is not applied, so nothing of it is reported */
    request = n2_message_transfer_request(NULL, "[" RAN_ID_JSON("000500") "]", "http://127.0.0.30:9999/notify", NULL);
    amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
    CHECK(num_notification == 0 && result.failures == NULL);
    OpenAPI_mbs_n2_message_transfer_req_data_free(request);

    /* a node of the registry that fails is not a node "in this list" of the request: no report, with the feature and the URI */
    {
        amf_mbs_multicast_gnb_context_t *ctx = amf_mbs_multicast_gnb_context_create(&t1, NULL, false, 0, a);

        ctx->established = true;
        fail_sending = true;
        request = n2_message_transfer_request("1", NULL, "http://127.0.0.30:9999/notify", NULL);
        amf_namf_mbs_comm_distribute_request(request, &t1, pdu, &result);
        CHECK(result.known && result.send_failed == 1 && num_notification == 0 && result.failures == NULL);
        OpenAPI_mbs_n2_message_transfer_req_data_free(request);
        fail_sending = false;
        amf_mbs_multicast_gnb_context_release(&t1, NULL, false, 0, a);
    }

    ogs_list_remove(&amf_self()->gnb_list, a);
    ogs_list_remove(&amf_self()->gnb_list, b);
    amf_namf_mbs_comm_set_ngap_sender(NULL);
    amf_namf_mbs_comm_set_notify_sender(NULL);
    ogs_pkbuf_free(pdu);
    ogs_free(a);
    ogs_free(b);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_2751a174933e_amf_failures_are_notified();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbs-ran-failure: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
