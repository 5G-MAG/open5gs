/*
 * Row test of the MB-SMF (src/smf) for the QoS, the priority and the pre-emption of a multicast MBS session: the ARP of the MBS QoS
 * flows goes to the NG-RAN, which decides the admission and the pre-emption from it, and the MB-SMF takes the NG-RAN node that
 * released the session (cause "release due to pre-emption") out of its context.
 *
 * Every test name carries the 12-hex id of the requirement row of board 84 that it proves.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-preemption-row`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "smf-sm.h"
#include "metrics.h"
#include "mbs-update.h"
#include "ngap-build.h"
#include "namf-handler.h"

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
    "  nid: 0123456789A\n"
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
    const char *tmp = getenv("TMPDIR");
    char dir[256];
    char path[300];
    FILE *fp;
    const char *argv[] = { "smf-preemption-row", "-c", path, NULL };

    snprintf(dir, sizeof(dir), "%s/smf-preemption-row-XXXXXX", tmp && *tmp ? tmp : "/tmp");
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

static const char *const area_text =
    "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"1\"}]}";
static const char *const ran_a_text =
    "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000001\"}}";
static const char *const ran_b_text =
    "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000002\"}}";

/* A multicast MBS session as the Create handler leaves it, with the MBS QoS flows of \p serv_info */
static smf_mbs_sess_t *make_multicast_session(const char *serv_info)
{
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    smf_mbs_sess_t *mbs_sess;
    OpenAPI_mbs_service_info_t *info = NULL;
    smf_mbs_qos_flow_t *flow;
    uint8_t qfi = 1;
    cJSON *json;

    if (!tmgi) return NULL;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    if (!mbs_sess) return NULL;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    json = cJSON_Parse(serv_info);
    info = OpenAPI_mbs_service_info_parseFromJSON(json);
    cJSON_Delete(json);
    smf_mbs_qos_flows_from_service_info(info, &mbs_sess->mbs_qos_flow_list);
    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow)
        flow->qfi = qfi++;
    mbs_sess->mbs_serv_info_json = smf_mbs_service_info_to_json(info);
    if (info) OpenAPI_mbs_service_info_free(info);
    {
        cJSON *a = cJSON_Parse(area_text);
        OpenAPI_mbs_service_area_t *api_area = OpenAPI_mbs_service_area_parseFromJSON(a);

        cJSON_Delete(a);
        smf_mbs_service_area_from_openapi(api_area, &mbs_sess->mbs_service_area);
        mbs_sess->mbs_service_area_json = smf_mbs_service_area_to_json(api_area);
        OpenAPI_mbs_service_area_free(api_area);
    }
    smf_mbs_sess_create_mbs_data_forwarding(mbs_sess);
    return mbs_sess;
}

/* The ARP of the MBS QoS flow qfi in the MBS Distribution Setup Response Transfer of mbs_sess (what the NG-RAN reads) */
static int arp_in_distribution_setup(smf_mbs_sess_t *mbs_sess, long qfi, long *level, long *cap, long *vuln)
{
    NGAP_MBS_DistributionSetupResponseTransfer_t distribution;
    ogs_pkbuf_t *pkbuf = ngap_build_distribution_setup_response_transfer(mbs_sess, false);
    NGAP_MBS_QoSFlowsToBeSetupList_t *list;
    int n, found = 0;

    if (!pkbuf)
        return 0;
    memset(&distribution, 0, sizeof(distribution));
    CHECK(ogs_asn_decode(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &distribution, sizeof(distribution), pkbuf) == OGS_OK);
    list = distribution.mBS_QoSFlowsToBeSetupList;
    for (n = 0; list && n < list->list.count; n++) {
        NGAP_QosFlowLevelQosParameters_t *params;

        if (list->list.array[n]->mBSqosFlowIdentifier != qfi)
            continue;
        params = list->list.array[n]->mBSqosFlowLevelQosParameters;
        *level = params->allocationAndRetentionPriority->priorityLevelARP;
        *cap = params->allocationAndRetentionPriority->pre_emptionCapability;
        *vuln = params->allocationAndRetentionPriority->pre_emptionVulnerability;
        found = 1;
    }
    ogs_pkbuf_free(pkbuf);
    ogs_asn_free(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &distribution);
    return found;
}

/* The Notify of the AMF about the NG-RAN node ran_text, as the MB-SMF receives it (a POST to its callback resource) */
static int notify_failure(smf_mbs_sess_t *mbs_sess, const char *ran_text, int group, int value)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_sbi_message_t parsed;
    char *mcc = ogs_plmn_id_mcc_string(&mbs_sess->tmgi->plmn_id);
    char *mnc = ogs_plmn_id_mnc_string(&mbs_sess->tmgi->plmn_id);
    char text[1200];
    int removed = -2;

    snprintf(text, sizeof(text),
            "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"%s\",\"mnc\":\"%s\"}}},"
            "\"failureList\":[{\"ranId\":%s,\"ranFailureCause\":{\"group\":%d,\"value\":%d}}],"
            "\"notifyCorrelationId\":\"corr-1\"}", mbs_sess->tmgi->mbs_service_id, mcc, mnc, ran_text, group, value);
    ogs_free(mcc);
    ogs_free(mnc);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_strdup("/namf-mbs-comm/v1/mbs-comm-notify");
    request->http.content = ogs_strdup(text);
    request->http.content_length = strlen(text);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    memset(&parsed, 0, sizeof(parsed));
    CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
    if (parsed.MbsCommNotification)
        removed = smf_namf_take_mbs_comm_notification(parsed.MbsCommNotification);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);
    return removed;
}

/*
 * The 5G system applies QoS, priority and pre-emption to a broadcast/multicast service area: the MB-SMF gives the NG-RAN the ARP of
 * every MBS QoS flow of the session (priority level, pre-emption capability and vulnerability, which the NG-RAN admits and pre-empts
 * by), and an NG-RAN node that released the session because of a pre-emption, which the AMF reports with the NGAP cause "release due
 * to pre-emption" (radio network cause 46), is taken out of the MBS session context of the MB-SMF.
 *
 * The most demanding ARP and 5QI that go to the AMF with the Namf_MT_EnableGroupReachability request have their own test, in
 * smf-mbs (test_74872ea9326b_the_request_gives_the_most_demanding_arp_and_5qi).
 *
 * TS 22.261 V19.15.0 clause 6.13.2: “The 5G system shall be able to apply QoS, priority and pre-emption to a broadcast/multicast service area.”
 */
static void test_fac5f6373e80_the_arp_goes_to_the_ng_ran_and_a_preempted_node_leaves_the_context(void)
{
    static const char *const serv_info =
        "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9,\"reqMbsArp\":"
        "{\"priorityLevel\":3,\"preemptCap\":\"MAY_PREEMPT\",\"preemptVuln\":\"PREEMPTABLE\"}}},"
        "\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":5,\"reqMbsArp\":"
        "{\"priorityLevel\":1,\"preemptCap\":\"NOT_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}}}}}";
    smf_mbs_sess_t *mbs_sess = make_multicast_session(serv_info);
    long level = 0, cap = -1, vuln = -1;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;

    /* the NG-RAN reads the ARP of each flow from the MBS Distribution Setup Response Transfer */
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.src_ip_addr.ipv4 = 1;
    CHECK(arp_in_distribution_setup(mbs_sess, 1, &level, &cap, &vuln));
    CHECK(level == 3 && cap == NGAP_Pre_emptionCapability_may_trigger_pre_emption &&
            vuln == NGAP_Pre_emptionVulnerability_pre_emptable);
    CHECK(arp_in_distribution_setup(mbs_sess, 2, &level, &cap, &vuln));
    CHECK(level == 1 && cap == NGAP_Pre_emptionCapability_shall_not_trigger_pre_emption &&
            vuln == NGAP_Pre_emptionVulnerability_not_pre_emptable);

    /* the NG-RAN node b released the session because of a pre-emption: the MB-SMF takes it out, in the lists of both AMFs */
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_a_text);
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_b_text);
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-2", ran_b_text);
    CHECK(ogs_list_count(&mbs_sess->shared_node_list) == 3);
    CHECK(notify_failure(mbs_sess, ran_b_text, 0, NGAP_CauseRadioNetwork_release_due_to_pre_emption) == 2);
    CHECK(ogs_list_count(&mbs_sess->shared_node_list) == 1);
    CHECK(smf_mbs_sess_shared_node_find(mbs_sess, "amf-1", ran_a_text) != NULL);
    CHECK(smf_mbs_sess_shared_node_find(mbs_sess, "amf-1", ran_b_text) == NULL);
    CHECK(smf_mbs_sess_shared_node_find(mbs_sess, "amf-2", ran_b_text) == NULL);
    /* the same report again finds nothing to take out */
    CHECK(notify_failure(mbs_sess, ran_b_text, 0, NGAP_CauseRadioNetwork_release_due_to_pre_emption) == 0);
    CHECK(ogs_list_count(&mbs_sess->shared_node_list) == 1);

    smf_mbs_sess_release(mbs_sess);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }
    smf_metrics_init();

    test_fac5f6373e80_the_arp_goes_to_the_ng_ran_and_a_preempted_node_leaves_the_context();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
