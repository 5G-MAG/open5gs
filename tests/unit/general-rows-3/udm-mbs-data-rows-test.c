/*
 * Unit test of the Nudm_SDM Get of the 5MBS subscription data of a UE (src/udm/nudr-build.c and src/udm/nudr-handler.c):
 * the UDM asks the UDR for the 5mbs-data resource of the SUPI (TS 29.505 clause 5.2.46) and answers the consumer with the
 * MbsSubscriptionData that the UDR gave (TS 29.503 clause 5.2.2.2.23).
 *
 * The request that goes to the UDR is the one that the UDM builds; the answer is what the handler sends on a fake SBI stream.
 * The consumer side (the SMF) is tested in tests/unit/smf-mbs-test.c, the data of the UDR in tests/unit/udr-mbs-subscription-test.c.
 *
 * Every test name carries the 12-hex id of the requirement row of board 84 that it proves.
 *
 * Self-contained (its own main): `meson test udm-mbs-data-rows`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "sbi-path.h"
#include "nudr-build.h"
#include "nudr-handler.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_INT(expected, actual) do { \
    int e_ = (expected), a_ = (actual); \
    checks++; \
    if (e_ != a_) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected %d got %d\n", __FILE__, __LINE__, e_, a_); \
    } \
} while (0)

#define CHECK_STR(expected, actual) do { \
    const char *a_ = (actual); \
    checks++; \
    if (!a_ || strcmp((expected), a_) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", \
                __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
} while (0)

/* ---- the fake SBI stream: what the handler sends is kept ---- */

static ogs_sbi_stream_common_t fake_stream;
static ogs_sbi_server_t fake_server;
static ogs_sbi_server_actions_t fake_actions;

static struct {
    int status;
    char *content_type;
    char *body;
    int count;
} answer;

static void answer_clear(void)
{
    ogs_free(answer.content_type);
    ogs_free(answer.body);
    memset(&answer, 0, sizeof(answer));
}

static bool fake_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *v;

    (void)stream;
    answer_clear();
    answer.status = response->status;
    if ((v = ogs_sbi_header_get(response->http.headers, OGS_SBI_CONTENT_TYPE)))
        answer.content_type = ogs_strdup(v);
    if (response->http.content)
        answer.body = ogs_strdup(response->http.content);
    answer.count++;
    ogs_sbi_response_free(response);
    return true;
}

static const char *SUPI = "imsi-001011234567892";

static void ue_init(udm_ue_t *udm_ue)
{
    memset(udm_ue, 0, sizeof(*udm_ue));
    udm_ue->supi = (char *)SUPI;
    ogs_plmn_id_build(&udm_ue->guami.plmn_id, 1, 1, 2);
}

/* the MbsSubscriptionData of TS 29.503 clause 6.1.6.2.84 as the UDR gives it */
static const char *MBS_DATA =
    "{\"mbsAllowed\":true,\"mbsSessionIdList\":[{\"tmgi\":{\"mbsServiceId\":\"000001\","
    "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}],\"ueMbsAssistanceInfo\":[{\"tmgi\":{\"mbsServiceId\":\"00000a\","
    "\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}]}";

/*
 * Case 677c34ce7b6b: the Get of the 5MBS subscription data. A GET of the 5mbs-data resource of the UE that the SMF sends to the UDM
 * goes on to the UDR as a GET of the 5mbs-data resource below the subscription data of the SUPI and of the PLMN of the UE.
 * TS 29.503 V19.7.0 clause 5.2.2.2.23: “1. The NF service consumer (e.g. SMF) sends a GET request to the resource representing the UE's 5MBS Subscription Data, with query parameters indicating the supported-features.”
 * TS 29.505 V19.6.0 clause 5.2.46.2: “Resource URI: {apiRoot}/nudr-dr/<apiVersion>/subscription-data/{ueId}/5mbs-data”
 */
static void test_677c34ce7b6b_the_get_of_the_5mbs_data_goes_to_the_udr_as_a_get_of_the_5mbs_data_resource(void)
{
    udm_ue_t udm_ue;
    ogs_sbi_message_t recvmsg;
    ogs_sbi_request_t *request;

    ue_init(&udm_ue);
    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    recvmsg.h.service.name = (char *)"nudm-sdm";
    recvmsg.h.resource.component[0] = (char *)SUPI;
    recvmsg.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_5MBS_DATA;

    request = udm_nudr_dr_build_query_subscription_provisioned(&udm_ue, &recvmsg);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR(OGS_SBI_HTTP_METHOD_GET, request->h.method);
        CHECK_STR("nudr-dr", request->h.service.name);
        CHECK_STR("subscription-data", request->h.resource.component[0]);
        CHECK_STR(SUPI, request->h.resource.component[1]);
        CHECK_STR("00101", request->h.resource.component[2]);
        CHECK_STR("provisioned-data", request->h.resource.component[3]);
        CHECK_STR("5mbs-data", request->h.resource.component[4]);
        CHECK(request->http.content == NULL);
        ogs_sbi_request_free(request);
    }
}

/*
 * Case 677c34ce7b6b: the answer. The MbsSubscriptionData that the UDR gives is the body of the 200 OK that the UDM sends.
 * TS 29.503 V19.7.0 clause 5.2.2.2.23: “2a. On Success, the UDM responds with "200 OK" with the message body containing the UE's 5MBS Subscription Data as relevant for the requesting NF service consumer.”
 * TS 29.503 V19.7.0 Table 6.1.3.31.3.1-3: “MbsSubscriptionData | M | 1 | 200 OK | Upon success, a response body containing the 5MBS Subscription Data shall be returned.”
 */
static void test_677c34ce7b6b_the_udm_answers_200_with_the_mbs_subscription_data_of_the_udr(void)
{
    udm_ue_t udm_ue;
    ogs_sbi_message_t recvmsg;
    cJSON *in = cJSON_Parse(MBS_DATA), *out, *list, *tmgi;

    ue_init(&udm_ue);
    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.res_status = OGS_SBI_HTTP_STATUS_OK;
    recvmsg.h.resource.component[4] = (char *)OGS_SBI_RESOURCE_NAME_5MBS_DATA;
    recvmsg.MbsSubscriptionData = OpenAPI_mbs_subscription_data_parseFromJSON(in);
    CHECK(recvmsg.MbsSubscriptionData != NULL);
    cJSON_Delete(in);

    answer_clear();
    CHECK(udm_nudr_dr_handle_subscription_provisioned(&udm_ue, (ogs_sbi_stream_t *)&fake_stream, UDM_SBI_NO_STATE, &recvmsg));
    CHECK_INT(1, answer.count);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    out = answer.body ? cJSON_Parse(answer.body) : NULL;
    CHECK(cJSON_IsObject(out));
    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(out, "mbsAllowed")));
    list = cJSON_GetObjectItemCaseSensitive(out, "mbsSessionIdList");
    CHECK(cJSON_GetArraySize(list) == 1);
    tmgi = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(list, 0), "tmgi");
    CHECK_STR("000001", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(tmgi, "mbsServiceId")));
    list = cJSON_GetObjectItemCaseSensitive(out, "ueMbsAssistanceInfo");
    CHECK(cJSON_GetArraySize(list) == 1);
    cJSON_Delete(out);

    OpenAPI_mbs_subscription_data_free(recvmsg.MbsSubscriptionData);
    answer_clear();
}

/*
 * Case 677c34ce7b6b: an answer of the UDR without the MbsSubscriptionData is not turned into a 200 OK for the consumer.
 * TS 29.503 V19.7.0 clause 5.2.2.2.23: “On failure, the appropriate HTTP status code indicating the error shall be returned and appropriate additional error information should be returned in the GET response body.”
 */
static void test_677c34ce7b6b_an_answer_of_the_udr_without_the_data_is_answered_with_an_error(void)
{
    udm_ue_t udm_ue;
    ogs_sbi_message_t recvmsg;

    ue_init(&udm_ue);
    memset(&recvmsg, 0, sizeof(recvmsg));
    recvmsg.res_status = OGS_SBI_HTTP_STATUS_OK;
    recvmsg.h.resource.component[4] = (char *)OGS_SBI_RESOURCE_NAME_5MBS_DATA;

    answer_clear();
    CHECK(!udm_nudr_dr_handle_subscription_provisioned(&udm_ue, (ogs_sbi_stream_t *)&fake_stream, UDM_SBI_NO_STATE, &recvmsg));
    CHECK_INT(1, answer.count);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK(answer.body && strstr(answer.body, "No MbsSubscriptionData") != NULL);
    answer_clear();
}

int main(void)
{
    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_FATAL);
    ogs_log_install_domain(&__udm_log_domain, "udm", OGS_LOG_FATAL);
    ogs_sbi_message_init(8, 8);
    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);

    memset(&fake_actions, 0, sizeof(fake_actions));
    fake_actions.send_response = fake_send_response;
    memset(&fake_server, 0, sizeof(fake_server));
    fake_server.actions = &fake_actions;
    memset(&fake_stream, 0, sizeof(fake_stream));
    fake_stream.server = &fake_server;

    test_677c34ce7b6b_the_get_of_the_5mbs_data_goes_to_the_udr_as_a_get_of_the_5mbs_data_resource();
    test_677c34ce7b6b_the_udm_answers_200_with_the_mbs_subscription_data_of_the_udr();
    test_677c34ce7b6b_an_answer_of_the_udr_without_the_data_is_answered_with_an_error();

    answer_clear();
    ogs_sbi_message_final();
    ogs_core_terminate();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
