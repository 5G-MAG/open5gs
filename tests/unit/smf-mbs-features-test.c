/*
 * Unit tests of the optional features of the Nmbsmf_MBSSession API (src/smf/mbs-features.c): the features of the Create request are
 * read and compared with the ones the MB-SMF supports (MOCNS and REDCAP), the features both support are returned in the Create
 * response, and the response carries the event reports of the events the subscriber asked for in the Create request when the
 * information is there.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-features`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "smf-sm.h"
#include "sbi-path.h"
#include "nmbsmf-handler.h"
#include "mbs-session-id.h"
#include "mbs-subsc.h"
#include "mbs-features.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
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

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n"
    "smf:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "        port: 7777\n"
    "  pfcp:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "    client:\n"
    "      upf:\n"
    "        - address: 127.0.0.7\n"
    "  gtpc:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  gtpu:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  session:\n"
    "    - subnet: 10.45.0.0/16\n"
    "      gateway: 10.45.0.1\n"
    "  dns:\n"
    "    - 8.8.8.8\n"
    "  info:\n"
    "    - s_nssai:\n"
    "        - sst: 1\n"
    "          sd: 1\n"
    "          dnn:\n"
    "            - internet\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 001\n"
    "            mnc: 01\n"
    "          tac: 1\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-mbs-features-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-mbs-features", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/smf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("smf") != OGS_OK) return OGS_ERROR;
    ogs_gtp_context_init(ogs_app()->pool.nf * OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    smf_context_init();
    if (ogs_gtp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_sbi_context_parse_config("smf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (smf_context_parse_config() != OGS_OK) return OGS_ERROR;

    {
        ogs_socknode_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_list);
        if (!node) return OGS_ERROR;
        ogs_pfcp_self()->pfcp_addr = node->addr;
    }
    return OGS_OK;
}

/*
 * What the handler answers is caught at the server: the status and the cause of the error.
 */
typedef struct answer_s {
    bool answered;
    int status;
    char *cause;
    char *param;
} answer_t;

static answer_t answer;

static void answer_clear(void)
{
    ogs_free(answer.cause);
    ogs_free(answer.param);
    memset(&answer, 0, sizeof(answer));
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
bool __wrap_ogs_sbi_server_send_invalid_param(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause, const char *param, const char *reason);
ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    (void)stream;
    answer_clear();
    answer.answered = true;
    answer.status = response->status;
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)stream;
    (void)message;
    (void)title;
    (void)detail;
    answer_clear();
    answer.answered = true;
    answer.status = status;
    answer.cause = cause ? ogs_strdup(cause) : NULL;
    return true;
}

bool __wrap_ogs_sbi_server_send_invalid_param(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause, const char *param, const char *reason)
{
    (void)reason;
    __wrap_ogs_sbi_server_send_error(stream, status, message, title, detail, cause);
    answer.param = param ? ogs_strdup(param) : NULL;
    return true;
}

ogs_sbi_server_t *__wrap_ogs_sbi_server_from_stream(ogs_sbi_stream_t *stream)
{
    (void)stream;
    return NULL;        /* the first server is used: no socket is open */
}


static int fake_stream;     /* only its address is used */

#define FEATURE_MOCNS_ONLY "1"
#define FEATURE_REDCAP_ONLY "2"
#define FEATURES_BOTH "3"

/* Case 59a7f7a81dff.
 * TS 29.532 V19.3.0 clause 6.2.8: "They shall be negotiated using the extensibility mechanism defined in clause 6.6 of 3GPP TS 29.500 [4]."
 * TS 29.500 V19.7.1 clause 6.6.2: "The HTTP server shall determine the supported features for the corresponding resource by comparing the supported features indicated by the client with the supported features the HTTP server supports."
 * TS 29.571 V19.8.0 table 5.2.2-1: “The most significant character representing the highest-numbered features shall appear first in the string, and the character representing features 1 to 4 shall appear last in the string.”
 * The MB-SMF supports MOCNS (feature 1) and REDCAP (feature 2); what the client and the MB-SMF both support is the result, and
 * the string is read as the hexadecimal bitmask with feature 1 in the last character. */
static void test_59a7f7a81dff_features_are_negotiated(void)
{
    uint64_t features = 0;
    char *text;

    CHECK(smf_mbs_features_parse("1", &features) && features == 0x1);
    CHECK(smf_mbs_features_parse("2", &features) && features == 0x2);
    CHECK(smf_mbs_features_parse("0000000000000000000003", &features) && features == 0x3);
    CHECK(smf_mbs_features_parse("A", &features) && features == 0xa);
    CHECK(smf_mbs_features_parse("", &features) && features == 0);
    CHECK(!smf_mbs_features_parse("zz", &features));
    CHECK(!smf_mbs_features_parse("1 2", &features));

    CHECK(smf_mbs_features_negotiate(0x3) == 0x3);
    CHECK(smf_mbs_features_negotiate(0x1) == 0x1);
    CHECK(smf_mbs_features_negotiate(0x2) == 0x2);
    CHECK(smf_mbs_features_negotiate(0xa) == 0x2);
    CHECK(smf_mbs_features_negotiate(0x4) == 0);
    CHECK(smf_mbs_features_negotiate(0) == 0);

    /* the string of the response: the hexadecimal digits of the result, none when the result is empty */
    text = smf_mbs_features_to_string(0x3);
    CHECK_STR(FEATURES_BOTH, text);
    ogs_free(text);
    text = smf_mbs_features_to_string(0x2);
    CHECK_STR(FEATURE_REDCAP_ONLY, text);
    ogs_free(text);
    text = smf_mbs_features_to_string(0x1);
    CHECK_STR(FEATURE_MOCNS_ONLY, text);
    ogs_free(text);
    CHECK(smf_mbs_features_to_string(0) == NULL);
}

static OpenAPI_create_req_data_t *create_request_new(const char *supported_features)
{
    char json[512];
    cJSON *doc;
    OpenAPI_create_req_data_t *request;

    snprintf(json, sizeof(json),
        "{\"mbsSession\":{\"mbsSessionId\":{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.9.9.1\"},"
        "\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}},\"serviceType\":\"MULTICAST\"}%s%s%s}",
        supported_features ? ",\"supportedFeatures\":\"" : "", supported_features ? supported_features : "",
        supported_features ? "\"" : "");
    doc = cJSON_Parse(json);
    CHECK(doc != NULL);
    request = OpenAPI_create_req_data_parseFromJSON(doc);
    CHECK(request != NULL);
    cJSON_Delete(doc);
    return request;
}

/* Case 2230926a483c.
 * TS 29.532 V19.3.0 table 6.2.6.2.2-1: "This IE shall be present if at least one optional feature defined in clause 6.2.8 is supported."
 * TS 29.571 V19.8.0 table 5.2.2-1: “Each character in the string shall take a value of "0" to "9", "a" to "f" or "A" to "F"”
 * The Create request carries the features of the consumer: a value that is not a string of hexadecimal characters is an erroneous
 * input, which the MB-SMF answers with ERROR_INPUT_PARAMETERS (TS 29.532 V19.3.0 table 6.2.7.3-1). */
static void test_2230926a483c_create_reads_the_supported_features(void)
{
    ogs_sbi_message_t message;
    OpenAPI_create_req_data_t *request = create_request_new("zz");

    memset(&message, 0, sizeof(message));
    message.CreateReqData = request;
    answer_clear();
    CHECK(!smf_nmbsmf_handle_mbs_session_create((ogs_sbi_stream_t *)&fake_stream, &message));
    CHECK(answer.answered);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("ERROR_INPUT_PARAMETERS", answer.cause);
    OpenAPI_create_req_data_free(request);
    answer_clear();
}

#define CAUSE_OPTIONAL_IE_INCORRECT "OPTIONAL_IE_INCORRECT"
#define PARAM_INTENDED_SERV_AREA_LIST "/mbsSession/mbsServiceArea/intendedServAreaList"
#define CREATE_WITH_EMPTY_INTENDED_SERVICE_AREA \
    "{\"mbsSession\":{\"tmgiAllocReq\":true,\"serviceType\":\"BROADCAST\"," \
    "\"mbsServiceArea\":{\"intendedServAreaList\":[\"\"]}}}"

/* Case c589b1b78d9e: an optional IE with a value that cannot be processed is OPTIONAL_IE_INCORRECT, and the IE is in invalidParams.
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “An optional IE (within the JSON body or within an HTTP header) for an HTTP method was received with a semantically incorrect value that prevents successful processing of the service request.”
 * TS 29.500 V19.7.1 clause 5.2.7.2: “NOTE 1: "invalidParams" attribute shall be included in the "ProblemDetails" data structure indicating unsupported, missing or incorrect IE(s) or query parameter(s) or 3gpp-Sbi-Discovery-* header(s).” */
static void test_c589b1b78d9e_an_incorrect_optional_ie_is_named(void)
{
    ogs_sbi_message_t message;
    cJSON *doc = cJSON_Parse(CREATE_WITH_EMPTY_INTENDED_SERVICE_AREA);
    OpenAPI_create_req_data_t *request = doc ? OpenAPI_create_req_data_parseFromJSON(doc) : NULL;

    CHECK(request != NULL);
    cJSON_Delete(doc);
    if (!request)
        return;
    memset(&message, 0, sizeof(message));
    message.CreateReqData = request;
    answer_clear();
    CHECK(!smf_nmbsmf_handle_mbs_session_create((ogs_sbi_stream_t *)&fake_stream, &message));
    CHECK(answer.answered && answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR(CAUSE_OPTIONAL_IE_INCORRECT, answer.cause);
    CHECK_STR(PARAM_INTENDED_SERV_AREA_LIST, answer.param);
    OpenAPI_create_req_data_free(request);
    answer_clear();
}

#define NOTIFY_URI "http://127.0.91.50:9000/notify"

static smf_mbs_sess_t *session_new(void)
{
    smf_mbs_sess_create_result_e result;
    char *expiration = smf_tmgi_gen_expiration_time(3600);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    ogs_ssm_t *ssm = ogs_calloc(1, sizeof(*ssm));
    struct in_addr addr;
    smf_mbs_sess_t *mbs_sess;

    ogs_free(expiration);
    inet_pton(AF_INET, "232.1.1.1", &addr);
    ssm->dest_ip_addr.ipv4 = 1;
    ssm->dest_ip_addr.len = OGS_IPV4_LEN;
    ssm->dest_ip_addr.addr = addr.s_addr;
    inet_pton(AF_INET, "10.9.9.1", &addr);
    ssm->src_ip_addr.ipv4 = 1;
    ssm->src_ip_addr.len = OGS_IPV4_LEN;
    ssm->src_ip_addr.addr = addr.s_addr;
    mbs_sess = smf_mbs_sess_create(tmgi, true, ssm, "MULTICAST", NULL, NULL, false, &result);
    CHECK(mbs_sess != NULL && result == SMF_MBS_SESS_CREATE_OK);
    return mbs_sess;
}

/* Case 2230926a483c, 59a7f7a81dff and 4791d9de52df.
 * TS 29.500 V19.7.1 clause 6.6.2: "The HTTP server shall include the attribute of the SupportedFeatures data type defined in TS 29.571 [13] indicating those features in the representation of the resource it returns to the HTTP client in the HTTP response confirming the creation of the resource."
 * TS 29.532 V19.3.0 table 6.2.6.2.3-1: "Event reports, if corresponding information is available."
 * The Create response has the negotiated features, and the event report of the event the subscription of the Create request asks
 * for and for which the MB-SMF has the information (the ingress tunnel address); an event it has nothing to report for is left out. */
static void test_4791d9de52df_create_response_has_features_and_event_reports(void)
{
    smf_mbs_sess_t *mbs_sess = session_new();
    smf_mbs_subsc_t *subsc;
    OpenAPI_create_rsp_data_t *rsp;
    OpenAPI_mbs_session_event_report_t *report;

    /* no negotiated feature, no subscription and no ingress tunnel address: nothing to add */
    rsp = smf_mbs_sess_build_create_rsp_data(mbs_sess, NULL);
    CHECK(rsp != NULL);
    CHECK(rsp && rsp->supported_features == NULL);
    CHECK(rsp && rsp->event_list == NULL);
    OpenAPI_create_rsp_data_free(rsp);

    mbs_sess->supported_features = 0x3;
    rsp = smf_mbs_sess_build_create_rsp_data(mbs_sess, NULL);
    CHECK_STR(FEATURES_BOTH, rsp ? rsp->supported_features : NULL);
    OpenAPI_create_rsp_data_free(rsp);

    /* the subscription asks for the ingress tunnel event, and the ingress tunnel address is not known yet */
    subsc = smf_mbs_subsc_add(mbs_sess,
            SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_INGRESS_TUNNEL_ADD_CHANGE) |
            SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS), NOTIFY_URI, "corr-9", NULL, NULL);
    CHECK(subsc != NULL);
    rsp = smf_mbs_sess_build_create_rsp_data(mbs_sess, NULL);
    CHECK(rsp && rsp->event_list == NULL);
    OpenAPI_create_rsp_data_free(rsp);

    /* the address is known: the report of the event is in the response, with the notification correlation ID */
    CHECK(ogs_addaddrinfo(&mbs_sess->ingress_tun_addr, AF_INET, "10.20.30.40", 5004, 0) == OGS_OK);
    rsp = smf_mbs_sess_build_create_rsp_data(mbs_sess, NULL);
    CHECK(rsp && rsp->event_list != NULL);
    if (rsp && rsp->event_list) {
        CHECK_STR("corr-9", rsp->event_list->notify_correlation_id);
        CHECK(rsp->event_list->event_report_list && rsp->event_list->event_report_list->count == 1);
        report = rsp->event_list->event_report_list && rsp->event_list->event_report_list->count ?
            rsp->event_list->event_report_list->first->data : NULL;
        CHECK(report && report->event_type == OpenAPI_mbs_session_event_type_INGRESS_TUNNEL_ADD_CHANGE);
        CHECK(report && report->ingress_tun_addr_info && report->ingress_tun_addr_info->ingress_tun_addr &&
                report->ingress_tun_addr_info->ingress_tun_addr->count == 1);
        if (report && report->ingress_tun_addr_info && report->ingress_tun_addr_info->ingress_tun_addr &&
                report->ingress_tun_addr_info->ingress_tun_addr->count == 1) {
            OpenAPI_tunnel_address_t *tunnel = report->ingress_tun_addr_info->ingress_tun_addr->first->data;

            CHECK_STR("10.20.30.40", tunnel->ipv4_addr);
            CHECK(tunnel->port_number == 5004);
        }
    }
    OpenAPI_create_rsp_data_free(rsp);

    /* the subscription does not ask for the ingress tunnel event: no report */
    smf_mbs_subsc_remove_all(mbs_sess);
    subsc = smf_mbs_subsc_add(mbs_sess,
            SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS), NOTIFY_URI, NULL, NULL, NULL);
    CHECK(subsc != NULL);
    rsp = smf_mbs_sess_build_create_rsp_data(mbs_sess, NULL);
    CHECK(rsp && rsp->event_list == NULL);
    OpenAPI_create_rsp_data_free(rsp);

    smf_mbs_subsc_remove_all(mbs_sess);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_59a7f7a81dff_features_are_negotiated();
    test_2230926a483c_create_reads_the_supported_features();
    test_c589b1b78d9e_an_incorrect_optional_ie_is_named();
    test_4791d9de52df_create_response_has_features_and_event_reports();

    answer_clear();
    printf("smf-mbs-features: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
