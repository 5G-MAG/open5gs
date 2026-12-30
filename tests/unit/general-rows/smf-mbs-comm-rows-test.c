/*
 * Unit test of the rows of the Namf_MBSCommunication service (TS 29.518 clause 5.7.2 and clause 6.6) on the side of the MB-SMF,
 * the NF service consumer: the N2MessageTransfer request that it builds and sends to the AMF, and the Notify callback that it
 * serves. The request is built by the real builder and read back as the AMF reads it (ogs_sbi_parse_request()); the sending
 * of a request through the discovery is caught by wrapping ogs_sbi_discover_and_send() (ld --wrap), and the answers of the
 * callback are caught by wrapping the sending of responses. Self-contained (its own main): `meson test smf-mbs-comm-rows`.
 *
 * Rows of board 84, card 383.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "event.h"
#include "smf-sm.h"
#include "sbi-path.h"
#include "namf-build.h"
#include "n4mb-build.h"
#include "namf-handler.h"
#include "nmbsmf-handler.h"
#include "mbs-tmgi.h"
#include "ngap-build.h"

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
    "    ue: 1024\n"
    "    mbs:\n"
    "      mbs_sessions: 1024\n"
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
    "  mbsTmgiValidity: 600\n"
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
    char dir[] = "/tmp/smf-mbs-comm-rows-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "smf-mbs-comm-rows", "-c", path, NULL };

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

    /* the local PFCP address is learned when the socket is opened; here it is taken from the configuration */
    {
        ogs_socknode_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_list);
        if (!node) return OGS_ERROR;
        ogs_pfcp_self()->pfcp_addr = node->addr;
    }
    return OGS_OK;
}

/* The stream of a request of the AMF: the answer that the MB-SMF gives goes to the wrapped sending below */
#define STREAM_ID 5
static ogs_sbi_stream_common_t request_stream;

static int answered_status;                 /* of the last answer, 0 for none */
static char answered_cause[64];
static bool answered_with_body;

/* The requests that the MB-SMF handed to the discovery to be sent to an AMF: the last of them, and how many there were */
static ogs_sbi_request_t *sent_request;
static char sent_target[64];
static OpenAPI_service_name_e sent_service;
static int num_sent;

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message, const char *title,
        const char *detail, const char *cause);
void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id);
ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream);
int __wrap_ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    (void)stream;
    answered_status = response->status;
    answered_with_body = response->http.content != NULL || response->http.content_length > 0;
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message, const char *title,
        const char *detail, const char *cause)
{
    (void)stream;
    (void)message;
    (void)title;
    (void)detail;
    answered_status = status;
    snprintf(answered_cause, sizeof(answered_cause), "%s", cause ? cause : "");
    return true;
}

void *__wrap_ogs_sbi_stream_find_by_id(ogs_pool_id_t id)
{
    return id == STREAM_ID ? (void *)&request_stream : NULL;
}

ogs_pool_id_t __wrap_ogs_sbi_id_from_stream(ogs_sbi_stream_t *stream)
{
    (void)stream;
    return STREAM_ID;
}

int __wrap_ogs_sbi_discover_and_send(ogs_sbi_xact_t *xact)
{
    if (sent_request)
        ogs_sbi_request_free(sent_request);
    /* the request is kept for the test, the transaction is ended */
    sent_request = xact->request;
    xact->request = NULL;
    sent_service = xact->service_name;
    snprintf(sent_target, sizeof(sent_target), "%s",
            xact->discovery_option && xact->discovery_option->target_nf_instance_id ?
            xact->discovery_option->target_nf_instance_id : "");
    num_sent++;
    ogs_sbi_xact_remove(xact);
    return OGS_OK;
}

static const char *const ran_a_text =
    "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000001\"}}";
static const char *const ran_b_text =
    "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000002\"}}";

/* A multicast MBS session with its TMGI */
static smf_mbs_sess_t *new_multicast_session(void)
{
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    smf_mbs_sess_t *mbs_sess;

    if (!tmgi)
        return NULL;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    if (!mbs_sess)
        return NULL;
    /* the type of the session is the multicast one (as the tests of the MB-SMF make it) */
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    return mbs_sess;
}

/* What the AMF reads of the request of the MB-SMF: the request as the SBI server hands it to the AMF */
static bool read_as_the_amf(ogs_sbi_request_t *request, ogs_sbi_message_t *parsed)
{
    memset(parsed, 0, sizeof(*parsed));
    return ogs_sbi_parse_request(parsed, request) == OGS_OK;
}

/* The request that the MB-SMF builds for the transfer of \p ie_type to the AMF \p amf_id */
static ogs_sbi_request_t *build_transfer(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_ngap_ie_type_e ie_type, const char *amf_id)
{
    smf_namf_n2_transfer_param_t param;

    memset(&param, 0, sizeof(param));
    param.ngap_ie_type = ie_type;
    param.amf_instance_id = amf_id;
    return smf_namf_mbs_comm_build_n2_message_transfer(mbs_sess, &param);
}

/* The URI that the request is sent to at an AMF whose API root is http://127.0.0.5:7777 (what the client of the AMF makes of the
 * header of the request) */
static char *uri_at_amf(ogs_sbi_request_t *request)
{
    ogs_sockaddr_t *addr = NULL;
    char *uri;

    CHECK(ogs_getaddrinfo(&addr, AF_INET, "127.0.0.5", 7777, 0) == OGS_OK);
    uri = ogs_sbi_sockaddr_uri(OpenAPI_uri_scheme_http, addr, &request->h);
    ogs_freeaddrinfo(addr);
    return uri;
}

/*
 * The consumer sends its request as a POST to the transfer custom operation of the n2-messages resource, at the URI of the
 * API namf-mbs-comm v1 of the AMF.
 *
 * TS 29.518 V19.8.0 clause 6.6.1: “The Namf_MBSCommunication service shall use the Namf_MBSCommunication API.”
 * TS 29.518 V19.8.0 clause 6.6.1: “- The <apiName> shall be "namf-mbs-comm".”
 * TS 29.518 V19.8.0 clause 6.6.1: “- The <apiVersion> shall be "v1".”
 * TS 29.518 V19.8.0 clause 6.6.1: “- The <apiSpecificResourceUriPart> shall be set as described in clause 6.6.3.”
 * TS 29.518 V19.8.0 Table 6.6.3.1-1: “N2 Message Handler (Custom Operation) | /n2-messages/transfer | transfer (POST) | N2MessageTransfer”
 * TS 29.518 V19.8.0 Table 6.6.3.1.4.1-1: “transfer | /n2-messages/transfer | POST | N2MessageTransfer”
 * TS 29.518 V19.8.0 clause 5.7.2.2: “The NF Service Consumer shall invoke the service operation by sending a POST request to the URI of the "transfer" custom operation (see clause 6.6.3.1) of the AMF. See Figure 5.7.2.2-1.”
 */
static void test_0668faeb9a7d_1032c5e953f4_07e52ed6c2e5_bf7032a4e072_416bc3c4865b_58150871d588_fe9853b24020_the_request_is_a_post_to_the_transfer_operation_of_namf_mbs_comm_v1(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    OpenAPI_mbs_ngap_ie_type_e types[] = {
        OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, OpenAPI_mbs_ngap_ie_type_MBS_SES_DEACT_REQ,
        OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ };
    size_t i;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_a_text);
    for (i = 0; i < OGS_ARRAY_SIZE(types); i++) {
        ogs_sbi_request_t *request = build_transfer(mbs_sess, types[i], "amf-1");
        char *uri;

        CHECK(request != NULL);
        if (!request)
            continue;
        CHECK(request->h.method && strcmp(request->h.method, OGS_SBI_HTTP_METHOD_POST) == 0);
        uri = uri_at_amf(request);
        CHECK(uri && strcmp(uri, "http://127.0.0.5:7777/namf-mbs-comm/v1/n2-messages/transfer") == 0);
        ogs_free(uri);
        ogs_sbi_request_free(request);
    }
    smf_mbs_sess_release(mbs_sess);
}

/*
 * The request is multipart/related: the JSON part comes first, as the root, and the multipart message names its media type in
 * "type"; the binary part is a vnd.3gpp.ngap part with a Content-ID that the JSON refers to, and it holds the N2 information
 * of the MBS session (the NGAP transfer of the activation, the deactivation or the update, with the TMGI of the session).
 *
 * TS 29.518 V19.8.0 clause 6.6.2.4: “HTTP multipart messages shall be supported, to transfer opaque N2 Information MBS, in the following service operations (and HTTP messages):”
 * TS 29.518 V19.8.0 clause 6.6.2.4: “- N2MessageTransfer Request and Response (POST).”
 * TS 29.518 V19.8.0 clause 6.6.2.4: “HTTP multipart messages shall include one JSON body part and one binary body part comprising:”
 * TS 29.518 V19.8.0 clause 6.6.2.4: “- N2 payload (see clause 6.1.6.4).”
 * TS 29.518 V19.8.0 clause 6.6.2.4: “The JSON body part shall be the "root" body part of the multipart message. It shall be encoded as the first body part of the multipart message. The "Start" parameter does not need to be included.”
 * TS 29.518 V19.8.0 clause 6.6.2.4: “The multipart message shall include a "type" parameter (see IETF RFC 2387 [9]) specifying the media type of the root body part, i.e. "application/json".”
 * TS 29.518 V19.8.0 clause 6.6.2.2.2: “Multipart messages shall also be supported (see clause 6.6.2.4) using the content type "multipart/related", comprising:”
 * TS 29.518 V19.8.0 clause 6.6.2.2.2: “- one JSON body part with the "application/json" content type; and”
 * TS 29.518 V19.8.0 clause 6.6.2.2.2: “- one binary body part with 3gpp vendor specific content subtypes.”
 * TS 29.518 V19.8.0 Table 6.6.2.2.2-1: “vnd.3gpp.ngap | Binary encoded content, encoding NG Application Protocol (NGAP) IEs, as specified in clause 9.3 of TS 38.413 [9] (ASN.1 encoded).”
 */
static void test_25ec0efc7931_495f0c3b4764_c1bd4b819fa3_c4dad947456c_045748f50a8b_the_request_is_multipart_related_with_a_json_part_and_a_vnd_3gpp_ngap_part(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    ogs_sbi_request_t *request;
    ogs_sbi_message_t parsed;
    const char *content_type;
    char *first_part;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_a_text);
    request = build_transfer(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, "amf-1");
    CHECK(request != NULL);
    if (!request)
        return;

    content_type = ogs_hash_get(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_HASH_KEY_STRING);
    CHECK(content_type != NULL);
    CHECK(content_type && strncmp(content_type, "multipart/related", strlen("multipart/related")) == 0);
    CHECK(content_type && strstr(content_type, "type=\"application/json\"") != NULL);

    /* the first part of the body is the JSON part; the other one is the binary part with its content type and Content-ID */
    CHECK(request->http.content != NULL && request->http.content_length > 0);
    first_part = request->http.content ? strstr(request->http.content, "Content-Type: application/json") : NULL;
    CHECK(first_part != NULL);
    if (first_part) {
        const char *second = strstr(request->http.content, "Content-Type: application/vnd.3gpp.ngap");

        CHECK(second != NULL && second > first_part);
        CHECK(second != NULL && strstr(request->http.content, "Content-Id: ngap-sm") != NULL);
    }

    /* as the AMF reads it: the request data of the JSON part, and one binary part of the type vnd.3gpp.ngap that the data refers to */
    request->h.uri = ogs_strdup("/namf-mbs-comm/v1/n2-messages/transfer");
    CHECK(read_as_the_amf(request, &parsed));
    CHECK(parsed.MbsN2MessageTransferReqData != NULL);
    CHECK(parsed.num_of_part == 1);
    CHECK(parsed.part[0].content_type && strcmp(parsed.part[0].content_type, "application/vnd.3gpp.ngap") == 0);
    CHECK(parsed.MbsN2MessageTransferReqData && parsed.MbsN2MessageTransferReqData->n2_mbs_sm_info &&
            parsed.MbsN2MessageTransferReqData->n2_mbs_sm_info->ngap_data &&
            parsed.MbsN2MessageTransferReqData->n2_mbs_sm_info->ngap_data->content_id &&
            parsed.part[0].content_id &&
            strcmp(parsed.MbsN2MessageTransferReqData->n2_mbs_sm_info->ngap_data->content_id, parsed.part[0].content_id) == 0);
    if (parsed.num_of_part == 1 && parsed.part[0].pkbuf) {
        NGAP_MulticastSessionActivationRequestTransfer_t transfer;
        ogs_pkbuf_t *copy = ogs_pkbuf_alloc(NULL, parsed.part[0].pkbuf->len);
        ogs_tmgi_t got;

        memset(&transfer, 0, sizeof(transfer));
        memset(&got, 0, sizeof(got));
        ogs_pkbuf_put_data(copy, parsed.part[0].pkbuf->data, parsed.part[0].pkbuf->len);
        CHECK(ogs_asn_decode(&asn_DEF_NGAP_MulticastSessionActivationRequestTransfer, &transfer, sizeof(transfer), copy) == OGS_OK);
        CHECK(transfer.mBS_SessionID != NULL && transfer.mBS_SessionID->tMGI.size == 6);
        if (transfer.mBS_SessionID && transfer.mBS_SessionID->tMGI.size == 6) {
            ogs_ngap_ASN_to_5gs_tmgi(&transfer.mBS_SessionID->tMGI, &got);
            CHECK(got.mbs_service_id && ogs_strcasecmp(got.mbs_service_id, mbs_sess->tmgi->mbs_service_id) == 0);
            if (got.mbs_service_id)
                ogs_free(got.mbs_service_id);
        }
        ogs_asn_free(&asn_DEF_NGAP_MulticastSessionActivationRequestTransfer, &transfer);
        ogs_pkbuf_free(copy);
    }
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);
    smf_mbs_sess_release(mbs_sess);
}

/*
 * The callback URI of the Notify is the resource that the MB-SMF itself serves (the Callback URI variable notifyUri): the
 * request names it in notifyUri, with the API root of the SBI server of the MB-SMF and the resource of the callback.
 *
 * TS 29.518 V19.8.0 clause 6.6.5.2.2: “The Callback URI "{notifyUri}" shall be used with the callback URI variables defined in table 6.6.5.2.2-1.”
 * TS 29.518 V19.8.0 Table 6.6.5.2.2-1: “notifyUri | String formatted as URI with the Callback URI”
 */
static void test_4c9ecabc1651_the_notify_uri_of_the_request_is_the_callback_that_the_mb_smf_serves(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    ogs_sbi_request_t *request;
    ogs_sbi_message_t parsed;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_a_text);
    request = build_transfer(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, "amf-1");
    CHECK(request != NULL);
    if (!request)
        return;
    request->h.uri = ogs_strdup("/namf-mbs-comm/v1/n2-messages/transfer");
    CHECK(read_as_the_amf(request, &parsed));
    CHECK(parsed.MbsN2MessageTransferReqData != NULL);
    CHECK(parsed.MbsN2MessageTransferReqData && parsed.MbsN2MessageTransferReqData->notify_uri &&
            strcmp(parsed.MbsN2MessageTransferReqData->notify_uri, "http://127.0.0.4:7777/namf-mbs-comm/v1/mbs-comm-notify") == 0);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);
    smf_mbs_sess_release(mbs_sess);
}

/* The notification of the AMF, handed to the state machine of the MB-SMF as the SBI server does */
static void amf_posts_to(const char *uri, const char *method, const char *json)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    smf_event_t e;
    ogs_fsm_t fsm;

    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_strdup(uri);
    if (json) {
        request->http.content = ogs_strdup(json);
        request->http.content_length = strlen(json);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }

    answered_status = 0;
    answered_cause[0] = '\0';
    answered_with_body = false;
    memset(&e, 0, sizeof(e));
    memset(&fsm, 0, sizeof(fsm));
    e.h.id = OGS_EVENT_SBI_SERVER;
    e.h.sbi.request = request;
    e.h.sbi.data = OGS_UINT_TO_POINTER(STREAM_ID);
    smf_state_operational(&fsm, &e);
    ogs_sbi_request_free(request);
}

static void amf_posts_to_the_callback(const char *method, const char *json)
{
    amf_posts_to("/namf-mbs-comm/v1/mbs-comm-notify", method, json);
}

/*
 * The MB-SMF serves the Notify callback: a Notification of a session that it holds takes the NG-RAN node of the failure out of
 * its session and is answered "204 No Content" without a body; one without the mandatory attributes is a 400, and one of a
 * session that no multicast MBS session of the MB-SMF has is a 404 (both are of the status codes that table 5.2.7.1-1 of
 * TS 29.500 makes mandatory for the POST method, with the ProblemDetails of clause 5.2.7).
 *
 * TS 29.518 V19.8.0 clause 5.7.2.3: “2a. On success, the NF Service Consumer shall return a "204 No Content" response.”
 * TS 29.518 V19.8.0 clause 5.7.2.3: “2b. On failure or redirection, one of the HTTP status code listed in Table 6.6.5.2.3.1-3 shall be returned. For a 4xx/5xx response, the message body may contain a ProblemDetails attribute with the "cause" attribute set to one of the application errors listed in Table 6.6.5.2.3.1-3.”
 * TS 29.518 V19.8.0 Table 6.6.5.2.3.1-3: “n/a | | | 204 No Content |”
 * TS 29.518 V19.8.0 Table 6.6.5.2.3.1-3: “NOTE 1: The mandatory HTTP error status code for the POST method listed in Table 5.2.7.1-1 of TS 29.500 [4] also apply, with response body containing an object of ProblemDetails data type (see clause 5.2.7 of TS 29.500 [4]). NOTE 2: RedirectResponse may be inserted by an SCP, see clause 6.10.9.1 of TS 29.500 [4].”
 * TS 29.500 V19.7.1 Table 5.2.7.1-1: “400 Bad Request | M | M | M | M | M | M”
 * TS 29.500 V19.7.1 Table 5.2.7.1-1: “404 Not Found | M | M | M | M | M | M”
 */
static void test_d29ad1061f6b_5ab17ffd8d1e_the_notify_callback_answers_204_and_refuses_with_400_and_404(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    char json[640];
    int before;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_a_text);
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_b_text);
    before = ogs_list_count(&mbs_sess->shared_node_list);
    CHECK(before == 2);

    snprintf(json, sizeof(json),
            "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"%s\",\"mnc\":\"%s\"}}},"
            "\"failureList\":[{\"ranId\":%s,\"ranFailureCause\":{\"group\":0,\"value\":3}}]}",
            mbs_sess->tmgi->mbs_service_id, "001", "01", ran_b_text);

    /* the success: 204 with no content, and the node of the failure is out of the session */
    amf_posts_to_the_callback(OGS_SBI_HTTP_METHOD_POST, json);
    CHECK(answered_status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(!answered_with_body);
    CHECK(ogs_list_count(&mbs_sess->shared_node_list) == before - 1);

    /* no failureList, no mbsSessionId: 400 */
    snprintf(json, sizeof(json),
            "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}}",
            mbs_sess->tmgi->mbs_service_id);
    amf_posts_to_the_callback(OGS_SBI_HTTP_METHOD_POST, json);
    CHECK(answered_status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    snprintf(json, sizeof(json), "{\"failureList\":[{\"ranId\":%s,\"ranFailureCause\":{\"group\":0,\"value\":3}}]}", ran_a_text);
    amf_posts_to_the_callback(OGS_SBI_HTTP_METHOD_POST, json);
    CHECK(answered_status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(ogs_list_count(&mbs_sess->shared_node_list) == before - 1);

    /* a session that no multicast MBS session has: 404 */
    snprintf(json, sizeof(json),
            "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"FFFFFE\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
            "\"failureList\":[{\"ranId\":%s,\"ranFailureCause\":{\"group\":0,\"value\":3}}]}", ran_a_text);
    amf_posts_to_the_callback(OGS_SBI_HTTP_METHOD_POST, json);
    CHECK(answered_status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(ogs_list_count(&mbs_sess->shared_node_list) == before - 1);

    smf_mbs_sess_release(mbs_sess);
}

/*
 * The MB-SMF is the consumer of the N2MessageTransfer, and it invokes it at the activation of a multicast MBS session: the
 * transition into the active state sends the request for the activation, through the discovery, to each AMF that holds the
 * shared delivery of the session, addressed by its NF instance ID; the transition out of it sends the deactivation.
 *
 * TS 29.518 V19.8.0 clause 5.7.2.2: “The N2MessageTransfer service operation shall be used by the NF Service Consumer (e.g. MB-SMF) to request the AMF to transfer an MBS related N2 message to the NG-RAN nodes serving the multicast MBS session. It is used during the following procedures:”
 * TS 29.518 V19.8.0 clause 5.7.2.2: “- MBS session activation procedure (see clause 7.2.5.2 of TS 23.247 [55]);”
 * TS 23.247 V19.3.0 clause 7.2.5.2: “11. If the MB-SMF finds out there are shared tunnel established, step11-15 are performed. The MB-SMF invokes Namf_MBSCommunication_N2MessageTransfer Request (TMGI, N2 SM Information (Activation, TMGI)) to the AMF for those NG-RAN nodes, which have shared tunnel with MB-UPF. This step may be performed in parallel with step 2.”
 */
static void test_801ef41c82c2_b85029a7c0e8_the_mb_smf_invokes_the_n2_message_transfer_at_the_activation(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    ogs_sbi_message_t parsed;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_a_text);
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-2", ran_b_text);

    num_sent = 0;
    CHECK(smf_sbi_send_mbs_multicast_n2_message_transfer(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, false, NULL) == 0);
    /* one request for each of the AMFs of the shared delivery, the second to amf-2, to the service namf-mbs-comm */
    CHECK(num_sent == 2);
    CHECK(sent_service == OpenAPI_service_name_namf_mbs_comm);
    CHECK(strcmp(sent_target, "amf-2") == 0);
    CHECK(sent_request != NULL);
    if (sent_request) {
        sent_request->h.uri = ogs_strdup("/namf-mbs-comm/v1/n2-messages/transfer");
        CHECK(read_as_the_amf(sent_request, &parsed));
        CHECK(parsed.MbsN2MessageTransferReqData && parsed.MbsN2MessageTransferReqData->n2_mbs_sm_info &&
                parsed.MbsN2MessageTransferReqData->n2_mbs_sm_info->ngap_ie_type == OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ);
        ogs_sbi_message_free(&parsed);
    }

    num_sent = 0;
    CHECK(smf_sbi_send_mbs_multicast_n2_message_transfer(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_DEACT_REQ, false, NULL) == 0);
    CHECK(num_sent == 2);
    if (sent_request) {
        sent_request->h.uri = ogs_strdup("/namf-mbs-comm/v1/n2-messages/transfer");
        CHECK(read_as_the_amf(sent_request, &parsed));
        CHECK(parsed.MbsN2MessageTransferReqData && parsed.MbsN2MessageTransferReqData->n2_mbs_sm_info &&
                parsed.MbsN2MessageTransferReqData->n2_mbs_sm_info->ngap_ie_type == OpenAPI_mbs_ngap_ie_type_MBS_SES_DEACT_REQ);
        ogs_sbi_message_free(&parsed);
    }

    /* a session with no shared delivery has no AMF to send it to */
    smf_mbs_sess_release(mbs_sess);
    mbs_sess = new_multicast_session();
    CHECK(mbs_sess != NULL);
    if (mbs_sess) {
        num_sent = 0;
        CHECK(smf_sbi_send_mbs_multicast_n2_message_transfer(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, false, NULL) == 0);
        CHECK(num_sent == 0);
        smf_mbs_sess_release(mbs_sess);
    }
    if (sent_request) {
        ogs_sbi_request_free(sent_request);
        sent_request = NULL;
    }
}

/*
 * The MB-SMF serves the notification of the status of a broadcast MBS session that the AMF posts: when it cannot take it, it answers
 * with one of the HTTP status codes that the table of the response lists, the mandatory error status codes of the POST method of
 * TS 29.500 among them, with the ProblemDetails of clause 5.2.7: a notification without the MBS session identifier is a 400, one of a
 * session that the MB-SMF does not hold is a 404; one that it takes is answered 204 without a body.
 *
 * TS 29.518 V19.8.0 clause 5.6.2.5: “2b. On failure or redirection, one of the HTTP status code listed in Table 6.5.5.2.3.1-3 shall be returned. For a 4xx/5xx response, the message body may contain a ProblemDetails attribute with the "cause" attribute set to one of the application errors listed in Table 6.5.5.2.3.1-3.”
 * TS 29.518 V19.8.0 Table 6.5.5.2.3.1-3: “NOTE 1: The mandatory HTTP error status code for the POST method listed in Table 5.2.7.1-1 of TS 29.500 [4] also apply, with response body containing an object of ProblemDetails data type (see clause 5.2.7 of TS 29.500 [4]). NOTE 2: RedirectResponse may be inserted by an SCP, see clause 6.10.9.1 of TS 29.500 [4].”
 * TS 29.500 V19.7.1 Table 5.2.7.1-1: “400 Bad Request | M | M | M | M | M | M”
 * TS 29.500 V19.7.1 Table 5.2.7.1-1: “404 Not Found | M | M | M | M | M | M”
 */
static void test_098bfd254b27_a_status_notification_that_the_mb_smf_cannot_take_is_refused_with_400_or_404(void)
{
    smf_mbs_sess_t *mbs_sess = new_multicast_session();
    char json[512];

    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;
    snprintf(json, sizeof(json),
            "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
            "\"operationStatus\":\"MBS_SESSION_START_COMPLETE\"}", mbs_sess->tmgi->mbs_service_id);
    amf_posts_to("/namf-mbs-bc/v1/mbs-context-status-notify/1", OGS_SBI_HTTP_METHOD_POST, json);
    CHECK(answered_status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(!answered_with_body);

    amf_posts_to("/namf-mbs-bc/v1/mbs-context-status-notify/1", OGS_SBI_HTTP_METHOD_POST,
            "{\"operationStatus\":\"MBS_SESSION_START_COMPLETE\"}");
    CHECK(answered_status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);

    amf_posts_to("/namf-mbs-bc/v1/mbs-context-status-notify/1", OGS_SBI_HTTP_METHOD_POST,
            "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"FFFFFE\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
            "\"operationStatus\":\"MBS_SESSION_START_COMPLETE\"}");
    CHECK(answered_status == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    smf_mbs_sess_release(mbs_sess);
}

/*
 * The MB-SMF asks the MB-UPF to forward the data of an MBS session with multicast transport by setting the FSSM flag of the Apply Action
 * of the FAR together with the MBS Multicast Parameters, which name the destination interface and the Outer Header Creation that makes
 * the MB-UPF create a GTP-U header with the Low Layer SSM and the C-TEID of the session. The Session Establishment Request that the
 * MB-SMF builds for a session has such a FAR for each of its QoS flows.
 *
 * TS 29.244 V19.6.0 clause 5.2.3.1: “- using multicast transport, by setting the FSSM flag together with the MBS Multicast Parameters to forward the packets to a Low Layer source specific multicast address; and/or”
 * TS 29.244 V19.6.0 Table 7.5.2.3-1: “MBS Multicast Parameters | C | This IE shall be present when the Apply Action is set to "FSSM". This requests the MB-UPF to forward the MBS session data to a Low Layer SSM. | - | - | - | - | X | MBS Multicast Parameters”
 * TS 29.244 V19.6.0 Table 7.5.2.3-5: “Outer Header Creation | M | This IE shall instruct the MB-UPF to create a GTP-U header using the Low Layer SSM and the C-TEID allocated to the MBS session. | - | - | - | - | X | Outer Header Creation”
 */
static void test_1c9a3c08412c_the_create_far_has_the_fssm_flag_with_the_mbs_multicast_parameters(void)
{
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    smf_mbs_sess_t *mbs_sess;
    ogs_pfcp_message_t *message = NULL;
    ogs_pkbuf_t *pkbuf;
    ogs_pfcp_header_t h;

    CHECK(tmgi != NULL);
    if (!tmgi)
        return;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    CHECK(smf_mbs_sess_create_mbs_data_forwarding(mbs_sess));

    pkbuf = smf_n4mb_build_session_establishment_request(mbs_sess, (ogs_pfcp_xact_t *)&message);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        /* the transaction layer adds the header of the message; here it is added to parse the body */
        memset(&h, 0, sizeof(h));
        h.version = 1;
        h.seid_presence = 1;
        h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
        h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
        ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
        memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
        message = ogs_pfcp_parse_msg(pkbuf);
        CHECK(message != NULL);
    }
    if (message) {
        ogs_pfcp_tlv_create_far_t *far = &message->pfcp_session_establishment_request.create_far[0];

        CHECK(far->presence && far->apply_action.presence);
        CHECK((far->apply_action.u16 & OGS_PFCP_APPLY_ACTION_FSSM) != 0);
        CHECK((far->apply_action.u16 & (OGS_PFCP_APPLY_ACTION_DROP | OGS_PFCP_APPLY_ACTION_FORW | OGS_PFCP_APPLY_ACTION_BUFF)) == 0);
        CHECK(far->mbs_multicast_parameters.presence);
        CHECK(far->mbs_multicast_parameters.destination_interface.presence);
        CHECK(far->mbs_multicast_parameters.outer_header_creation.presence && far->mbs_multicast_parameters.outer_header_creation.len > 0);
        ogs_pfcp_message_free(message);
    }
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
    smf_mbs_sess_release(mbs_sess);
}

/* The area of one tracking area code, for the part of a location dependent MBS session */
static ogs_mbs_service_area_t *area_of_tac(const char *tac)
{
    ogs_mbs_service_area_t *area = ogs_calloc(1, sizeof(*area));
    ogs_tai_t *tai = ogs_calloc(1, sizeof(*tai));

    area->tai_list = ogs_calloc(1, sizeof(*area->tai_list));
    ogs_plmn_id_build(&tai->plmn_id, 1, 1, 2);
    tai->tac = ogs_strdup(tac);
    ogs_list_add(area->tai_list, tai);
    return area;
}

/* The representation that the 201 of the Create holds, as JSON */
static cJSON *representation_json(smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_ext_mbs_session_t *rep = smf_mbs_sess_build_representation(mbs_sess, NULL, NULL);
    cJSON *json = rep ? OpenAPI_ext_mbs_session_convertToJSON(rep) : NULL;

    if (rep)
        OpenAPI_ext_mbs_session_free(rep);
    return json;
}

/*
 * The 201 of the Create of a location dependent MBS session has the Area Session ID that the MB-SMF assigned to the part, and the
 * locationDependent attribute set to true; the 201 of a session that is not location dependent has neither.
 *
 * TS 29.571 V19.8.0 Table 5.9.4.6-1: “areaSessionId | AreaSessionId | C | 0..1 | This IE shall be present in a successful response to a request to create an instance of a Location dependent MBS session i.e. when the "locationDependent" attribute is present and set to "true" in the MBS session creation request. When present, it shall contain the Area Session ID assigned by the MB-SMF to the location dependent MBS session instance in the MBS Service Area. Read-Only: true”
 */
static void test_57647b2abcce_the_201_of_a_location_dependent_session_has_the_area_session_id_of_the_part(void)
{
    ogs_tmgi_t *shared = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    smf_mbs_sess_t *part1 = NULL, *part2 = NULL, *plain = NULL;
    cJSON *json, *item;

    CHECK(shared != NULL);
    if (!shared)
        return;
    part1 = smf_mbs_sess_create(shared, true, NULL, "MULTICAST", area_of_tac("1"), NULL, true, NULL);
    part2 = part1 ? smf_mbs_sess_create(shared, false, NULL, "MULTICAST", area_of_tac("3"), NULL, true, NULL) : NULL;
    CHECK(part1 != NULL && part2 != NULL);
    if (!part1 || !part2)
        return;
    CHECK(part1->area_session_id != part2->area_session_id);

    json = representation_json(part1);
    CHECK(json != NULL);
    if (json) {
        item = cJSON_GetObjectItemCaseSensitive(json, "locationDependent");
        CHECK(cJSON_IsTrue(item));
        item = cJSON_GetObjectItemCaseSensitive(json, "areaSessionId");
        CHECK(cJSON_IsNumber(item) && item->valueint == part1->area_session_id);
        cJSON_Delete(json);
    }
    json = representation_json(part2);
    CHECK(json != NULL);
    if (json) {
        item = cJSON_GetObjectItemCaseSensitive(json, "areaSessionId");
        CHECK(cJSON_IsNumber(item) && item->valueint == part2->area_session_id);
        cJSON_Delete(json);
    }

    plain = new_multicast_session();
    CHECK(plain != NULL);
    if (plain) {
        json = representation_json(plain);
        CHECK(json != NULL);
        if (json) {
            CHECK(cJSON_GetObjectItemCaseSensitive(json, "areaSessionId") == NULL);
            CHECK(!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "locationDependent")));
            cJSON_Delete(json);
        }
        smf_mbs_sess_release(plain);
    }
    smf_mbs_sess_release(part2);
    smf_mbs_sess_release(part1);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }
    request_stream.id = STREAM_ID;

    test_0668faeb9a7d_1032c5e953f4_07e52ed6c2e5_bf7032a4e072_416bc3c4865b_58150871d588_fe9853b24020_the_request_is_a_post_to_the_transfer_operation_of_namf_mbs_comm_v1();
    test_25ec0efc7931_495f0c3b4764_c1bd4b819fa3_c4dad947456c_045748f50a8b_the_request_is_multipart_related_with_a_json_part_and_a_vnd_3gpp_ngap_part();
    test_4c9ecabc1651_the_notify_uri_of_the_request_is_the_callback_that_the_mb_smf_serves();
    test_d29ad1061f6b_5ab17ffd8d1e_the_notify_callback_answers_204_and_refuses_with_400_and_404();
    test_098bfd254b27_a_status_notification_that_the_mb_smf_cannot_take_is_refused_with_400_or_404();
    test_801ef41c82c2_b85029a7c0e8_the_mb_smf_invokes_the_n2_message_transfer_at_the_activation();
    test_1c9a3c08412c_the_create_far_has_the_fssm_flag_with_the_mbs_multicast_parameters();
    test_57647b2abcce_the_201_of_a_location_dependent_session_has_the_area_session_id_of_the_part();

    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
