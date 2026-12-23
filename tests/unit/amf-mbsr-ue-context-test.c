/*
 * Unit test of the mbsrOperationAllowed attribute of the UeContext that the AMF gives and takes in the UE context
 * transfer (Namf_Communication, TS 29.518 clause 6.1.6.2.25).
 *
 * Case of board 84 (card 526): 7f2d4d6f8b6a (may).
 * The answer of the old AMF is caught by wrapping the sending of the response (ld --wrap); the new AMF reads a response
 * that is built from JSON.
 *
 * Self-contained (its own main): `meson test amf-mbsr-ue-context`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "namf-handler.h"
#include "metrics.h"

static int checks, failures;

/* the UE of the old AMF, and the one of the new AMF */
#define SUPI_OLD "imsi-999700000000071"
#define SUPI_NEW "imsi-999700000000072"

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
    char dir[] = "/tmp/amf-mbsr-ue-context-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbsr-ue-context", "-c", path, NULL };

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

/* An NG-RAN node connected to the AMF, with its own association */
static amf_gnb_t *add_gnb(uint32_t gnb_id, uint16_t port)
{
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));
    amf_gnb_t *gnb;

    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(port);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 2;
    ogs_plmn_id_build(&gnb->plmn_id, 999, 70, 2);
    CHECK(amf_gnb_set_gnb_id(gnb, gnb_id, 22) == OGS_OK);
    return gnb;
}




/* The last response of the AMF to the request of the consumer: the status and the body */
static int sent_status;
static char *sent_content;

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    sent_status = response->status;
    if (sent_content)
        ogs_free(sent_content);
    sent_content = response->http.content ? ogs_strdup(response->http.content) : NULL;
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    sent_status = status;
    if (sent_content)
        ogs_free(sent_content);
    sent_content = NULL;
    return true;
}

/* A UE of the AMF with the NG connection of \p gnb and the SUPI */
static amf_ue_t *add_ue(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, const char *supi)
{
    ran_ue_t *ran_ue = ran_ue_add(gnb, ran_ue_ngap_id);
    amf_ue_t *amf_ue;

    ogs_assert(ran_ue);
    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    amf_ue_set_supi(amf_ue, (char *)supi);
    return amf_ue;
}

/* The mbsrOperationAllowed of the subscription: the UE is allowed, within one TAI */
static const char *subscription_json =
    "{\"mbsrOperationAllowedInd\":true,"
    "\"mbsrLocationInfo\":{\"mbsrLocation\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}}";

static void set_subscription(amf_ue_t *amf_ue, const char *json_text)
{
    cJSON *json = cJSON_Parse(json_text);
    OpenAPI_mbsr_operation_allowed_t *data = json ? OpenAPI_mbsr_operation_allowed_parseFromJSON(json) : NULL;

    CHECK(data != NULL);
    if (json)
        cJSON_Delete(json);
    if (!data)
        return;
    amf_ue_set_mbsr_operation_allowed(amf_ue, data);
    OpenAPI_mbsr_operation_allowed_free(data);
}

/* The UeContext of the response that the old AMF sent for \p supi, as JSON, or NULL */
static cJSON *transferred_ue_context(const char *supi)
{
    ogs_sbi_message_t recvmsg;
    OpenAPI_ue_context_transfer_req_data_t request;
    cJSON *body, *ue_context;

    memset(&recvmsg, 0, sizeof(recvmsg));
    memset(&request, 0, sizeof(request));
    request.reason = OpenAPI_transfer_reason_INIT_REG;
    recvmsg.UeContextTransferReqData = &request;
    recvmsg.h.resource.component[1] = (char *)supi;

    sent_status = 0;
    if (sent_content) {
        ogs_free(sent_content);
        sent_content = NULL;
    }
    CHECK(amf_namf_comm_handle_ue_context_transfer_request((ogs_sbi_stream_t *)&recvmsg, &recvmsg) == OGS_OK);
    CHECK(sent_status == 200);
    CHECK(sent_content != NULL);
    if (!sent_content)
        return NULL;
    body = cJSON_Parse(sent_content);
    CHECK(body != NULL);
    if (!body)
        return NULL;
    ue_context = cJSON_DetachItemFromObjectCaseSensitive(body, "ueContext");
    cJSON_Delete(body);
    CHECK(ue_context != NULL);
    return ue_context;
}

/* TS 29.518 V19.8.0 clause 6.1.6.2.25: “Indicates whether the subscriber is allowed for MBSR operation as specified in clause 5.35A.4 of TS 23.501 [2], optionally, with corresponding location and time period.” */
static void test_7f2d4d6f8b6a_the_old_amf_gives_the_mbsr_operation_allowed_of_the_subscription(void)
{
    amf_gnb_t *gnb = add_gnb(0x100, 4501);
    amf_ue_t *amf_ue = add_ue(gnb, 71, SUPI_OLD);
    cJSON *ue_context, *allowed, *info, *locations;

    /* no subscription data of the MBSR operation: no attribute */
    ue_context = transferred_ue_context(SUPI_OLD);
    if (ue_context) {
        CHECK(cJSON_GetObjectItemCaseSensitive(ue_context, "mbsrOperationAllowed") == NULL);
        CHECK(cJSON_GetObjectItemCaseSensitive(ue_context, "supi") != NULL);
        cJSON_Delete(ue_context);
    }

    /* the subscription allows it within a location: the indication and the location are given */
    set_subscription(amf_ue, subscription_json);
    ue_context = transferred_ue_context(SUPI_OLD);
    if (ue_context) {
        allowed = cJSON_GetObjectItemCaseSensitive(ue_context, "mbsrOperationAllowed");
        CHECK(allowed != NULL);
        if (allowed) {
            CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(allowed, "mbsrOperationAllowedInd")));
            info = cJSON_GetObjectItemCaseSensitive(allowed, "mbsrLocationInfo");
            CHECK(info != NULL);
            locations = info ? cJSON_GetObjectItemCaseSensitive(info, "mbsrLocation") : NULL;
            CHECK(locations != NULL && cJSON_GetArraySize(locations) == 1);
        }
        cJSON_Delete(ue_context);
    }

    /* the subscription does not allow it: that is given as well */
    set_subscription(amf_ue, "{\"mbsrOperationAllowedInd\":false}");
    ue_context = transferred_ue_context(SUPI_OLD);
    if (ue_context) {
        allowed = cJSON_GetObjectItemCaseSensitive(ue_context, "mbsrOperationAllowed");
        CHECK(allowed != NULL);
        if (allowed) {
            CHECK(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(allowed, "mbsrOperationAllowedInd")));
            CHECK(cJSON_GetObjectItemCaseSensitive(allowed, "mbsrLocationInfo") == NULL);
        }
        cJSON_Delete(ue_context);
    }
}

/* The UeContextTransferRspData that the old AMF sent, from its JSON */
static OpenAPI_ue_context_transfer_rsp_data_t *transfer_response(const char *ue_context_json)
{
    char text[1200];
    cJSON *json;
    OpenAPI_ue_context_transfer_rsp_data_t *data;

    snprintf(text, sizeof(text), "{\"ueContext\":%s}", ue_context_json);
    json = cJSON_Parse(text);
    data = json ? OpenAPI_ue_context_transfer_rsp_data_parseFromJSON(json) : NULL;
    if (json)
        cJSON_Delete(json);
    return data;
}

/* TS 29.518 V19.8.0 clause 6.1.6.2.25: “Indicates whether the subscriber is allowed for MBSR operation as specified in clause 5.35A.4 of TS 23.501 [2], optionally, with corresponding location and time period.” */
static void test_7f2d4d6f8b6a_the_new_amf_takes_the_mbsr_operation_allowed_of_the_ue_context(void)
{
    amf_gnb_t *gnb = add_gnb(0x200, 4502);
    amf_ue_t *amf_ue = add_ue(gnb, 72, SUPI_NEW);
    ogs_sbi_message_t recvmsg;
    OpenAPI_ue_context_transfer_rsp_data_t *data;

    /* the UE context without the attribute leaves what the AMF has */
    data = transfer_response("{\"supi\":\"" SUPI_NEW "\"}");
    CHECK(data != NULL);
    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.UeContextTransferRspData = data;
    CHECK(amf_namf_comm_handle_ue_context_transfer_response(&recvmsg, amf_ue) == OGS_OK);
    CHECK(!amf_ue->mbsr.allowed && amf_ue->mbsr.operation_allowed == NULL);
    OpenAPI_ue_context_transfer_rsp_data_free(data);

    /* with it, the AMF knows the subscription as if it had read it itself: allowed, with a restriction, and the data */
    data = transfer_response(
            "{\"supi\":\"" SUPI_NEW "\",\"mbsrOperationAllowed\":" "{\"mbsrOperationAllowedInd\":true,"
            "\"mbsrLocationInfo\":{\"mbsrLocation\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}}}");
    CHECK(data != NULL);
    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.UeContextTransferRspData = data;
    CHECK(amf_namf_comm_handle_ue_context_transfer_response(&recvmsg, amf_ue) == OGS_OK);
    CHECK(amf_ue->mbsr.allowed && amf_ue->mbsr.restricted);
    CHECK(amf_ue->mbsr.operation_allowed != NULL && amf_ue->mbsr.operation_allowed->mbsr_location_info != NULL);
    OpenAPI_ue_context_transfer_rsp_data_free(data);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_7f2d4d6f8b6a_the_old_amf_gives_the_mbsr_operation_allowed_of_the_subscription();
    test_7f2d4d6f8b6a_the_new_amf_takes_the_mbsr_operation_allowed_of_the_ue_context();

    if (sent_content)
        ogs_free(sent_content);
    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbsr-ue-context: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
