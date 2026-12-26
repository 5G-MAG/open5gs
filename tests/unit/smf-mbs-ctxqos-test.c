/*
 * Unit tests of the QoS information that the MB-SMF reports to the subscribers of the context of a multicast MBS session
 * (src/smf/mbs-ctxsubsc.c, the QosFlowProfile of the ContextStatusNotify). Functions that take their input as arguments:
 * neither a peer nor a running SMF is needed.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-ctxqos`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "n4mb-build.h"
#include "smf-sm.h"
#include "sbi-path.h"
#include "pfcp-path.h"
#include "n4mb-handler.h"
#include "n4mb-handler.h"
#include "ngap-build.h"
#include "namf-build.h"
#include "namf-handler.h"
#include "nmbsmf-handler.h"
#include "mbs-update.h"
#include "mbs-subsc.h"
#include "mbs-ctxsubsc.h"
#include "mbs-n3mb.h"
#include "mbs-restore.h"
#include "mbs-charging.h"
#include "mbs-pcf.h"
#include "mbs-pcc.h"
#include "mbs-qosflow.h"
#include "asn_internal.h"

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


/* A configuration that gives the SMF context what the MBS functions read: two tracking areas of two
 * PLMNs (the first listed is 001/01), one slice. No socket is opened. */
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
    "  mbsAcceptForeignTmgi: true\n"
    "  mbsFsaIds:\n"
    "    - 00A001\n"
    "    - 00a002\n"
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
    "          tac: 1\n"
    "        - plmn_id:\n"
    "            mcc: 002\n"
    "            mnc: 02\n"
    "          tac: 2\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-mbs-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-mbs", "-c", path, NULL };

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



static smf_mbs_sess_t *make_session(void)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    smf_mbs_sess_t *mbs_sess;

    ogs_free(expiration);
    if (!tmgi) return NULL;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "MULTICAST", NULL, NULL, false, NULL);
    if (!mbs_sess) return NULL;
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    return mbs_sess;
}

static smf_mbs_qos_flow_t *add_flow(smf_mbs_sess_t *mbs_sess, uint8_t qfi, uint8_t five_qi)
{
    smf_mbs_qos_flow_t *flow = ogs_calloc(1, sizeof(*flow));

    ogs_assert(flow);
    flow->qfi = qfi;
    flow->five_qi = five_qi;
    flow->arp_present = true;
    flow->arp_priority_level = 5;
    ogs_list_add(&mbs_sess->mbs_qos_flow_list, flow);
    return flow;
}

/* The ContextStatusNotify request for the QOS_INFO report of the session, as it goes to the subscriber */
static ogs_sbi_request_t *qos_notify(smf_mbs_sess_t *mbs_sess, const smf_mbs_ctx_qos_snapshot_t *before)
{
    smf_mbs_ctx_subsc_t subsc;
    OpenAPI_context_status_event_report_t *report =
        smf_mbs_ctx_event_report_build(mbs_sess, OpenAPI_context_status_event_type_QOS_INFO, before);

    if (!report)
        return NULL;
    memset(&subsc, 0, sizeof(subsc));
    subsc.id = (char *)"1";
    subsc.events = SMF_MBS_CTX_EVENT(OpenAPI_context_status_event_type_QOS_INFO);
    subsc.notify_uri = (char *)"http://127.0.0.1:7792/nsmf-callback/v1/mbs-context-status-notify";
    return smf_mbs_ctx_subsc_build_notify(&subsc, report);
}

/* The QosFlowProfile of the flow in the body of the request, NULL when the flow is not in it */
static cJSON *profile_in(cJSON *body, int qfi)
{
    cJSON *reports = cJSON_GetObjectItemCaseSensitive(body, "reportList"), *report, *info, *list, *item;

    report = cJSON_GetArrayItem(reports, 0);
    info = cJSON_GetObjectItemCaseSensitive(report, "qosInfo");
    list = cJSON_GetObjectItemCaseSensitive(info, "qosFlowsAddModRequestList");
    cJSON_ArrayForEach(item, list)
        if (cJSON_GetObjectItemCaseSensitive(item, "qfi") &&
                cJSON_GetObjectItemCaseSensitive(item, "qfi")->valueint == qfi)
            return cJSON_GetObjectItemCaseSensitive(item, "qosFlowProfile");
    return NULL;
}

static uint64_t rate_of(cJSON *object, const char *name)
{
    cJSON *member = cJSON_GetObjectItemCaseSensitive(object, name);

    return cJSON_IsString(member) ? ogs_sbi_bitrate_from_string(member->valuestring) : 0;
}

/* Cases 2be969bf50d2, 1123cd80665d and 5944f1295bc1: the QosFlowProfile of a GBR MBS QoS flow has the GbrQosFlowInformation with
 * the downlink maximum and guaranteed bit rates, and no uplink ones (the type of TS 29.532 has none); the characteristics of
 * the 5QI that differ from its table are in the nonDynamic5Qi.
 * TS 29.532 V19.3.0 clause 6.2.6.2.21: "This IE shall be present when establishing a GBR MBS QoS flow or if the GBR MBS QoS flow information is modified."
 * TS 29.532 V19.3.0 clause 6.2.6.2.22: "Maximum Bit Rate in Downlink. See 3GPP TS 23.501 [2]."
 * TS 29.532 V19.3.0 clause 6.2.6.2.22: "Guaranteed Bit Rate in Downlink. See 3GPP TS 23.501 [2]." */
static void test_2be969bf50d2_1123cd80665d_5944f1295bc1_a_gbr_flow_has_its_rates_in_the_qos_info(void)
{
    smf_mbs_sess_t *mbs_sess = make_session();
    smf_mbs_qos_flow_t *flow;
    smf_mbs_ctx_qos_snapshot_t before;
    ogs_sbi_request_t *request;
    ogs_sbi_message_t message;
    cJSON *body, *profile, *gbr, *non_dynamic;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    flow = add_flow(mbs_sess, 1, 2);
    flow->gbr = true;
    flow->mfbr = 4000000;
    flow->gfbr = 2000000;
    flow->has_aver_window = true;
    flow->aver_window = 1500;
    add_flow(mbs_sess, 2, 9);

    request = qos_notify(mbs_sess, NULL);
    CHECK(request != NULL);
    if (!request) { smf_mbs_sess_release(mbs_sess); return; }
    body = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    CHECK(body != NULL);
    profile = body ? profile_in(body, 1) : NULL;
    CHECK(profile != NULL);
    if (profile) {
        gbr = cJSON_GetObjectItemCaseSensitive(profile, "gbrQosFlowInfo");
        CHECK(gbr != NULL);
        CHECK(rate_of(gbr, "maxFbrDl") == 4000000 && rate_of(gbr, "guaFbrDl") == 2000000);
        CHECK(!cJSON_GetObjectItemCaseSensitive(gbr, "maxFbrUl") && !cJSON_GetObjectItemCaseSensitive(gbr, "guaFbrUl"));
        non_dynamic = cJSON_GetObjectItemCaseSensitive(profile, "nonDynamic5Qi");
        CHECK(non_dynamic != NULL && cJSON_GetObjectItemCaseSensitive(non_dynamic, "averWindow") &&
                cJSON_GetObjectItemCaseSensitive(non_dynamic, "averWindow")->valueint == 1500);
    }
    /* the non-GBR flow has no GBR information, and no characteristics of its own */
    profile = body ? profile_in(body, 2) : NULL;
    CHECK(profile != NULL && !cJSON_GetObjectItemCaseSensitive(profile, "gbrQosFlowInfo") &&
            !cJSON_GetObjectItemCaseSensitive(profile, "nonDynamic5Qi") &&
            !cJSON_GetObjectItemCaseSensitive(profile, "dynamic5Qi"));

    /* the subscriber takes the request, in the models of Nmbsmf_MBSSession that have no uplink rate */
    cJSON_Delete(body);
    request->h.uri = ogs_strdup("/nsmf-callback/v1/mbs-context-status-notify");
    memset(&message, 0, sizeof(message));
    CHECK(ogs_sbi_parse_request(&message, request) == OGS_OK);
    CHECK(message.ContextStatusNotifyReqData != NULL);
    if (message.ContextStatusNotifyReqData && message.ContextStatusNotifyReqData->report_list &&
            message.ContextStatusNotifyReqData->report_list->first) {
        OpenAPI_context_status_event_report_t *report = message.ContextStatusNotifyReqData->report_list->first->data;
        OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *item =
            report && report->qos_info && report->qos_info->qos_flows_add_mod_request_list ?
                report->qos_info->qos_flows_add_mod_request_list->first->data : NULL;

        CHECK(item && item->qos_flow_profile && item->qos_flow_profile->gbr_qos_flow_info);
        if (item && item->qos_flow_profile && item->qos_flow_profile->gbr_qos_flow_info) {
            OpenAPI_nmbsmf_gbr_qos_flow_information_t *info = item->qos_flow_profile->gbr_qos_flow_info;

            CHECK(ogs_sbi_bitrate_from_string(info->max_fbr_dl) == 4000000);
            CHECK(ogs_sbi_bitrate_from_string(info->gua_fbr_dl) == 2000000);
        }
    }
    ogs_sbi_message_free(&message);
    ogs_sbi_request_free(request);

    /* a change of the rates is a modification of the flow, no change is no report */
    smf_mbs_ctx_qos_snapshot(mbs_sess, &before);
    CHECK(smf_mbs_ctx_event_report_build(mbs_sess, OpenAPI_context_status_event_type_QOS_INFO, &before) == NULL);
    flow->gfbr = 1000000;
    request = qos_notify(mbs_sess, &before);
    CHECK(request != NULL);
    if (request) {
        body = request->http.content ? cJSON_Parse(request->http.content) : NULL;
        profile = body ? profile_in(body, 1) : NULL;
        gbr = profile ? cJSON_GetObjectItemCaseSensitive(profile, "gbrQosFlowInfo") : NULL;
        CHECK(gbr != NULL && rate_of(gbr, "guaFbrDl") == 1000000);
        CHECK(body && !profile_in(body, 2));
        cJSON_Delete(body);
        ogs_sbi_request_free(request);
    }
    smf_mbs_sess_release(mbs_sess);
}

/* Case 265ed5932c3f: the GbrQosFlowInformation of a GBR MBS QoS flow has the maxPacketLossRateDl that the operator configures for its 5QI, and
 * no maxPacketLossRateUl (the flow has no uplink); the subscriber takes it from there. Without one configured, or for a flow that is not GBR,
 * it is left out.
 * TS 29.532 V19.3.0 clause 6.2.6.2.22: "Maximum rate for lost packets that can be tolerated in the downlink direction. See 3GPP TS 23.501 [2]." */
static void test_265ed5932c3f_max_packet_loss_rate_in_the_gbr_qos_flow_information(void)
{
    smf_mbs_sess_t *mbs_sess = make_session();
    smf_mbs_qos_flow_t *flow;
    ogs_sbi_request_t *request;
    ogs_sbi_message_t message;
    cJSON *body, *profile, *gbr;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    flow = add_flow(mbs_sess, 1, 2);
    flow->gbr = true;
    flow->mfbr = 4000000;
    flow->gfbr = 2000000;
    add_flow(mbs_sess, 2, 9);

    /* none configured: left out */
    smf_mbs_packet_loss_rate_reset();
    request = qos_notify(mbs_sess, NULL);
    CHECK(request != NULL);
    if (request) {
        body = request->http.content ? cJSON_Parse(request->http.content) : NULL;
        profile = body ? profile_in(body, 1) : NULL;
        gbr = profile ? cJSON_GetObjectItemCaseSensitive(profile, "gbrQosFlowInfo") : NULL;
        CHECK(gbr != NULL && !cJSON_GetObjectItemCaseSensitive(gbr, "maxPacketLossRateDl"));
        cJSON_Delete(body);
        ogs_sbi_request_free(request);
    }

    CHECK(smf_mbs_packet_loss_rate_configure("2", "15"));
    CHECK(smf_mbs_packet_loss_rate_configure("9", "5"));
    request = qos_notify(mbs_sess, NULL);
    CHECK(request != NULL);
    if (request) {
        body = request->http.content ? cJSON_Parse(request->http.content) : NULL;
        profile = body ? profile_in(body, 1) : NULL;
        gbr = profile ? cJSON_GetObjectItemCaseSensitive(profile, "gbrQosFlowInfo") : NULL;
        CHECK(gbr != NULL && cJSON_GetObjectItemCaseSensitive(gbr, "maxPacketLossRateDl") &&
                cJSON_GetObjectItemCaseSensitive(gbr, "maxPacketLossRateDl")->valueint == 15);
        CHECK(gbr != NULL && !cJSON_GetObjectItemCaseSensitive(gbr, "maxPacketLossRateUl"));
        /* the flow that is not GBR has no GbrQosFlowInformation, its 5QI being in the table */
        profile = body ? profile_in(body, 2) : NULL;
        CHECK(profile != NULL && !cJSON_GetObjectItemCaseSensitive(profile, "gbrQosFlowInfo"));
        cJSON_Delete(body);

        request->h.uri = ogs_strdup("/nsmf-callback/v1/mbs-context-status-notify");
        memset(&message, 0, sizeof(message));
        CHECK(ogs_sbi_parse_request(&message, request) == OGS_OK);
        if (message.ContextStatusNotifyReqData && message.ContextStatusNotifyReqData->report_list &&
                message.ContextStatusNotifyReqData->report_list->first) {
            OpenAPI_context_status_event_report_t *report = message.ContextStatusNotifyReqData->report_list->first->data;
            OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *item =
                report && report->qos_info && report->qos_info->qos_flows_add_mod_request_list ?
                    report->qos_info->qos_flows_add_mod_request_list->first->data : NULL;

            CHECK(item && item->qos_flow_profile && item->qos_flow_profile->gbr_qos_flow_info &&
                    item->qos_flow_profile->gbr_qos_flow_info->is_max_packet_loss_rate_dl &&
                    item->qos_flow_profile->gbr_qos_flow_info->max_packet_loss_rate_dl == 15);
        }
        ogs_sbi_message_free(&message);
        ogs_sbi_request_free(request);
    }
    smf_mbs_packet_loss_rate_reset();
    smf_mbs_sess_release(mbs_sess);
}

/* Case 17c571628ccf: a dynamically assigned 5QI has its QoS characteristics in the dynamic5Qi of the QosFlowProfile.
 * TS 29.532 V19.3.0 clause 6.2.6.2.21: "When present, this IE shall indicate the QoS Characteristics for a Non-standardised or not pre-configured 5QI for downlink." */
static void test_17c571628ccf_a_dynamic_5qi_has_its_characteristics_in_the_qos_info(void)
{
    smf_mbs_sess_t *mbs_sess = make_session();
    smf_mbs_qos_flow_t *flow;
    ogs_sbi_request_t *request;
    cJSON *body, *profile, *dynamic;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    flow = add_flow(mbs_sess, 1, 130);
    flow->dynamic_5qi = true;
    flow->has_priority_level = true;
    flow->priority_level = 20;
    flow->packet_delay_budget = 100;
    flow->per_scalar = 1;
    flow->per_exponent = 3;

    request = qos_notify(mbs_sess, NULL);
    CHECK(request != NULL);
    if (!request) { smf_mbs_sess_release(mbs_sess); return; }
    body = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    profile = body ? profile_in(body, 1) : NULL;
    CHECK(profile != NULL && cJSON_GetObjectItemCaseSensitive(profile, "5qi") &&
            cJSON_GetObjectItemCaseSensitive(profile, "5qi")->valueint == 130);
    dynamic = profile ? cJSON_GetObjectItemCaseSensitive(profile, "dynamic5Qi") : NULL;
    CHECK(dynamic != NULL);
    if (dynamic) {
        CHECK(cJSON_GetObjectItemCaseSensitive(dynamic, "resourceType") &&
                !strcmp(cJSON_GetObjectItemCaseSensitive(dynamic, "resourceType")->valuestring, "NON_GBR"));
        CHECK(cJSON_GetObjectItemCaseSensitive(dynamic, "priorityLevel")->valueint == 20);
        CHECK(cJSON_GetObjectItemCaseSensitive(dynamic, "packetDelayBudget")->valueint == 100);
        CHECK(!strcmp(cJSON_GetObjectItemCaseSensitive(dynamic, "packetErrRate")->valuestring, "1E-3"));
    }
    CHECK(profile && !cJSON_GetObjectItemCaseSensitive(profile, "nonDynamic5Qi") &&
            !cJSON_GetObjectItemCaseSensitive(profile, "gbrQosFlowInfo"));
    cJSON_Delete(body);
    ogs_sbi_request_free(request);
    smf_mbs_sess_release(mbs_sess);
}

int main(void)
{
    /* ogs_app_initialize() initialises the core library itself */
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_2be969bf50d2_1123cd80665d_5944f1295bc1_a_gbr_flow_has_its_rates_in_the_qos_info();
    test_265ed5932c3f_max_packet_loss_rate_in_the_gbr_qos_flow_information();
    test_17c571628ccf_a_dynamic_5qi_has_its_characteristics_in_the_qos_info();

    printf("smf-mbs-ctxqos: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
