/*
 * Unit tests of the retrieval of the MBS Session Policy Control Data of the UDR (src/udr/mbs-session-policy.c and the
 * message handling of lib/sbi): the resource of TS 29.519 clause 5.2.16 and the data types of clauses 5.4.2.31 and 5.4.2.32.
 * They need no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test udr-mbs-policy`. A test carries the board
 * case id of the sentence it checks in its name.
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "mbs-session-policy.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_INT(expected, actual) do { \
    long e_ = (long)(expected), a_ = (long)(actual); \
    checks++; \
    if (e_ != a_) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected %ld got %ld\n", __FILE__, __LINE__, e_, a_); \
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

#define SSM(source, destination) \
    "{\"mbsSessionId\":{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"" source "\"},\"destIpAddr\":{\"ipv4Addr\":\"" destination "\"}}}}"
#define SSM6(source, destination) \
    "{\"mbsSessionId\":{\"ssm\":{\"sourceIpAddr\":{\"ipv6Addr\":\"" source "\"},\"destIpAddr\":{\"ipv6Addr\":\"" destination "\"}}}}"

static double qi_at(OpenAPI_list_t *list, int index)
{
    OpenAPI_lnode_t *node;
    int i = 0;

    if (!list) return -1;
    OpenAPI_list_for_each(list, node)
        if (i++ == index) return *(double *)node->data;
    return -1;
}

/*
 * TS 29.519 V19.9.0 clause 5.2.16.3.1: “Successful case. The requested MBS Session Policy Control Data is successfully returned.” (case e898577385a5)
 * TS 29.519 V19.9.0 clause 5.4.2.31: “Contains the list of allowed 5QI(s) for an MBS PCC rule of the MBS Session.” (case ba9af3a486ed)
 * TS 29.519 V19.9.0 clause 5.4.2.31: “Contains the highest ARP level value allowed for any MBS PCC rule of the MBS Session.” (case ac722b8b1e3d)
 * TS 29.519 V19.9.0 clause 5.4.2.31: “Contains the maximum MBS Session-AMBR for all non-GBR QoS flows of an MBS session in the downlink.” (case 9d60d18e2abd)
 * TS 29.519 V19.9.0 clause 5.4.2.31: “Contains the maximum aggregated bitrate that can be provided across all the GBR QoS Flows for an MBS session in the downlink.” (case 4b74a1ac9de8)
 * The data that the operator provisioned for the session is answered with all its attributes: the allowed 5QIs, the highest
 * ARP level, the Session-AMBR and the aggregated GBR.
 */
static void test_bf280857f39d_get_200_data_e898577385a5(void)
{
    udr_mbs_answer_t answer;

    udr_mbs_sess_pol_get(SSM("10.0.0.1", "232.1.1.1"), NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data != NULL);
    if (answer.data) {
        CHECK(answer.data->_5qis && answer.data->_5qis->count == 2);
        CHECK_INT(1, qi_at(answer.data->_5qis, 0));
        CHECK_INT(2, qi_at(answer.data->_5qis, 1));
        CHECK(answer.data->is_max_mbs_arp_level);
        CHECK_INT(5, answer.data->max_mbs_arp_level);
        CHECK_STR("4 Mbps", answer.data->max_mbs_session_ambr);
        CHECK_STR("2 Mbps", answer.data->max_gbr);
        CHECK(answer.data->supp_feat == NULL);
    }
    udr_mbs_answer_clear(&answer);

    /* an attribute that the operator did not provision is not answered */
    udr_mbs_sess_pol_get(SSM6("2001:db8:0:0:0:0:0:1", "ff3e:0:0:0:0:0:8000:1"), NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->_5qis && answer.data->_5qis->count == 1);
    if (answer.data) {
        CHECK_INT(9, qi_at(answer.data->_5qis, 0));
        CHECK(!answer.data->is_max_mbs_arp_level);
        CHECK(answer.data->max_mbs_session_ambr == NULL);
        CHECK(answer.data->max_gbr == NULL);
    }
    udr_mbs_answer_clear(&answer);
}

/*
 * TS 29.519 V19.9.0 clause 5.4.2.32: “Contains the source specific multicast address used as MBS session identifier.” (case 93f5b1d6ef66)
 * TS 29.519 V19.9.0 clause 5.4.2.32: “Contains the AF application identifier.” (case 93f5b1d6ef66)
 * TS 29.519 V19.9.0 clause 5.4.2.32: “NOTE: Either the "mbsSessionId" attribute or the "afAppId" attribute shall be provided.” (case 93f5b1d6ef66)
 * The data is found by the source specific multicast address (the same IPv6 address in another notation too) or by the
 * AF application identifier, and by one of them only; another source or address finds nothing.
 */
static void test_identifier_93f5b1d6ef66(void)
{
    udr_mbs_answer_t answer;

    udr_mbs_sess_pol_get(SSM6("2001:db8::1", "ff3e::8000:1"), NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    udr_mbs_answer_clear(&answer);

    udr_mbs_sess_pol_get("{\"afAppId\":\"app-video\"}", NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->_5qis == NULL);
    if (answer.data) CHECK_STR("1 Mbps", answer.data->max_gbr);
    udr_mbs_answer_clear(&answer);

    /* source specific: another source, another destination, another application */
    udr_mbs_sess_pol_get(SSM("10.0.0.2", "232.1.1.1"), NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    CHECK(answer.data == NULL);
    udr_mbs_answer_clear(&answer);
    udr_mbs_sess_pol_get(SSM("10.0.0.1", "232.1.1.2"), NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    udr_mbs_answer_clear(&answer);
    udr_mbs_sess_pol_get("{\"afAppId\":\"app-other\"}", NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_NOT_FOUND, answer.status);
    udr_mbs_answer_clear(&answer);

    /* an identifier that has both, none, a TMGI, or an SSM address without its source is no MbsSessPolDataId of this data;
     * neither is text that is not JSON */
    udr_mbs_sess_pol_get("{\"afAppId\":\"app-video\",\"mbsSessionId\":{\"ssm\":{\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}}",
            NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    CHECK_STR("MANDATORY_IE_INCORRECT", answer.cause);
    udr_mbs_answer_clear(&answer);
    udr_mbs_sess_pol_get("{}", NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    udr_mbs_answer_clear(&answer);
    udr_mbs_sess_pol_get("{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}}",
            NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    udr_mbs_answer_clear(&answer);
    udr_mbs_sess_pol_get("{\"mbsSessionId\":{\"ssm\":{\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}}", NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    udr_mbs_answer_clear(&answer);
    udr_mbs_sess_pol_get("app-video", NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    udr_mbs_answer_clear(&answer);
    udr_mbs_sess_pol_get(NULL, NULL, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_BAD_REQUEST, answer.status);
    udr_mbs_answer_clear(&answer);
}

/*
 * TS 29.519 V19.9.0 clause 5.2.16.3.1: “This method shall support the URI query parameters specified in table 5.2.16.3.1-1.” (case 42d5dd6e4ea2)
 * TS 29.519 V19.9.0 clause 5.2.16.3.1: “The features supported by the NF service consumer.” (case 42d5dd6e4ea2)
 * TS 29.519 V19.9.0 clause 5.4.2.31: “This parameter shall be provided if feature negotiation needs to take place.”
 * TS 29.519 V19.9.0 clause 5.2.16.2: “Represents the identifier of the MBS Session Policy Control Data.” (case 0aba2bb561be)
 * The resource: GET /policy-data/mbs-session-pol-data/{polSessionId} with the optional supp-feat query parameter, whose
 * answer is the MbsSessPolCtrlData with the negotiated features when the consumer offered some.
 */
static void test_4b563437b5bd_wire_mbs_session_pol_data_42d5dd6e4ea2(void)
{
    ogs_sbi_message_t message, parsed;
    ogs_sbi_request_t *request;
    ogs_sbi_response_t *response;
    udr_mbs_answer_t answer;

    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);

    /* GET {apiRoot}/nudr-dr/v1/policy-data/mbs-session-pol-data/{polSessionId}?supp-feat=3 */
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_POLICY_DATA;
    message.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_MBS_SESSION_POL_DATA;
    message.h.resource.component[2] = (char *)"app-video";
    message.param.supp_feat = (char *)"3";
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    if (!request) return;
    CHECK_STR("mbs-session-pol-data", request->h.resource.component[1]);
    ogs_sbi_header_free(&request->h);
    memset(&request->h, 0, sizeof(request->h));
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
    request->h.uri = ogs_strdup("/nudr-dr/v1/policy-data/mbs-session-pol-data/app-video");
    CHECK_INT(OGS_OK, ogs_sbi_parse_request(&parsed, request));
    CHECK_STR("policy-data", parsed.h.resource.component[0]);
    CHECK_STR("mbs-session-pol-data", parsed.h.resource.component[1]);
    CHECK_STR("app-video", parsed.h.resource.component[2]);
    CHECK_STR("3", parsed.param.supp_feat);
    udr_mbs_sess_pol_get("{\"afAppId\":\"app-video\"}", parsed.param.supp_feat, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_OK, answer.status);
    CHECK(answer.data && answer.data->supp_feat != NULL);
    if (answer.data) CHECK_STR("0", answer.data->supp_feat);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    /* the 200 answer and its reading by the consumer */
    memset(&message, 0, sizeof(message));
    message.MbsSessPolCtrlData = answer.data;
    response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_OK);
    CHECK(response != NULL);
    if (response) {
        CHECK(response->http.content && strstr(response->http.content, "\"maxGbr\":\"1 Mbps\""));
        response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
        response->h.uri = ogs_strdup("http://udr.example/nudr-dr/v1/policy-data/mbs-session-pol-data/app-video");
        CHECK_INT(OGS_OK, ogs_sbi_parse_response(&parsed, response));
        CHECK(parsed.MbsSessPolCtrlData != NULL);
        if (parsed.MbsSessPolCtrlData) {
            CHECK_STR("1 Mbps", parsed.MbsSessPolCtrlData->max_gbr);
            CHECK_STR("0", parsed.MbsSessPolCtrlData->supp_feat);
        }
        ogs_sbi_message_free(&parsed);
        ogs_sbi_response_free(response);
    }
    udr_mbs_answer_clear(&answer);
}

int main(void)
{
    char dir[] = "/tmp/udr-mbs-policy-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "udr-mbs-policy", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/udr.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\n"
          "udr:\n"
          "  mbsSessionPolicy:\n"
          "    - ssmSource: 10.0.0.1\n"
          "      ssmDestination: 232.1.1.1\n"
          "      5qis: [1, 2]\n"
          "      maxMbsArpLevel: 5\n"
          "      maxMbsSessionAmbr: 4 Mbps\n"
          "      maxGbr: 2 Mbps\n"
          "    - ssmSource: 2001:db8::1\n"
          "      ssmDestination: ff3e::8000:1\n"
          "      5qis: [9]\n"
          "    - afAppId: app-video\n"
          "      maxGbr: 1 Mbps\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    udr_context_init();
    if (udr_context_parse_config() != OGS_OK) {
        fprintf(stderr, "FAIL: the udr.mbsSessionPolicy section is not accepted\n");
        return 2;
    }
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);

    test_bf280857f39d_get_200_data_e898577385a5();
    test_identifier_93f5b1d6ef66();
    test_4b563437b5bd_wire_mbs_session_pol_data_42d5dd6e4ea2();

    ogs_sbi_message_final();
    udr_context_final();
    printf("udr-mbs-policy: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
