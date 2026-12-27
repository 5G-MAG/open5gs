/*
 * Unit tests of the consumption of the MBS Policy Decision of the PCF by the MB-SMF (src/smf/mbs-pcc.c): MBS PCC rules,
 * MBS QoS flow binding, the QoS parameters that reach the MB-UPF and the NG-RAN, and the error reports. Functions that
 * take their input as arguments: neither a peer nor a running SMF is needed.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-pcc`.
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
#include "mbs-n3mb.h"
#include "mbs-restore.h"
#include "mbs-charging.h"
#include "mbs-pcf.h"
#include "mbs-pcc.h"
#include "mbs-chf.h"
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


/* Parses the N4mb Session Establishment Request built for mbs_sess. The parsed IEs point into the packet,
 * so both are kept until the next call. */
static ogs_pfcp_message_t *build_and_parse_establishment(smf_mbs_sess_t *mbs_sess)
{
    static ogs_pfcp_message_t *message;
    static ogs_pkbuf_t *pkbuf;

    if (message) { ogs_pfcp_message_free(message); message = NULL; }
    if (pkbuf) { ogs_pkbuf_free(pkbuf); pkbuf = NULL; }

    pkbuf = smf_n4mb_build_session_establishment_request(mbs_sess, (ogs_pfcp_xact_t *)&message);
    if (!pkbuf) return NULL;
    {
        /* the builder returns the body; the transaction layer adds the header, so it is added here */
        ogs_pfcp_header_t h;
        memset(&h, 0, sizeof(h));
        h.version = 1;
        h.seid_presence = 1;
        h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
        h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
        ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
        memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
    }
    message = ogs_pfcp_parse_msg(pkbuf);
    return message;
}


static OpenAPI_patch_item_t *patch_item(OpenAPI_patch_operation_e op, const char *path, const char *from,
        const char *value_json)
{
    cJSON *value = value_json ? cJSON_Parse(value_json) : NULL;
    OpenAPI_any_type_t *any = value ? OpenAPI_any_type_create(value) : NULL;

    if (value) cJSON_Delete(value);
    return OpenAPI_patch_item_create(op, ogs_strdup(path), from ? ogs_strdup(from) : NULL, false, any);
}

static void free_patch_items(OpenAPI_list_t *items)
{
    OpenAPI_lnode_t *node;

    OpenAPI_list_for_each(items, node)
        OpenAPI_patch_item_free(node->data);
    OpenAPI_list_free(items);
}


static const char *const area_1_text =
    "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"1\"}]}";
static const char *const serv_info_2_text =
    "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}},"
    "\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":5}}}}";

/* A session as the Create handler leaves it: flows from the service information, QFIs in order, user plane
 * rules, the documents as sent. */
static smf_mbs_sess_t *make_session(const char *serv_info, const char *area)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    smf_mbs_sess_t *mbs_sess;
    OpenAPI_mbs_service_info_t *info = NULL;
    smf_mbs_qos_flow_t *flow;
    uint8_t qfi = 1;

    ogs_free(expiration);
    if (!tmgi) return NULL;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    if (!mbs_sess) return NULL;
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    {
        ogs_pfcp_node_t *node = NULL;
    }
    if (serv_info) {
        cJSON *json = cJSON_Parse(serv_info);
        info = OpenAPI_mbs_service_info_parseFromJSON(json);
        cJSON_Delete(json);
    }
    smf_mbs_qos_flows_from_service_info(info, &mbs_sess->mbs_qos_flow_list);
    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow)
        flow->qfi = qfi++;
    mbs_sess->mbs_serv_info_json = smf_mbs_service_info_to_json(info);
    if (info) OpenAPI_mbs_service_info_free(info);
    if (area) {
        cJSON *json = cJSON_Parse(area);
        OpenAPI_mbs_service_area_t *api_area = OpenAPI_mbs_service_area_parseFromJSON(json);
        cJSON_Delete(json);
        smf_mbs_service_area_from_openapi(api_area, &mbs_sess->mbs_service_area);
        mbs_sess->mbs_service_area_json = smf_mbs_service_area_to_json(api_area);
        OpenAPI_mbs_service_area_free(api_area);
    }
    smf_mbs_sess_create_mbs_data_forwarding(mbs_sess);
    /* the session is held by the MB-UPF, which knows its flows: a change of them goes in a Session Modification Request */
    mbs_sess->upf_n4mb_seid = 1;
    return mbs_sess;
}

static int count_flows(smf_mbs_sess_t *mbs_sess)
{
    return ogs_list_count(&mbs_sess->mbs_qos_flow_list);
}

static smf_mbs_qos_flow_t *flow_of(smf_mbs_sess_t *mbs_sess, const char *key)
{
    smf_mbs_qos_flow_t *flow;

    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow)
        if (flow->med_comp_num && strcmp(flow->med_comp_num, key) == 0)
            return flow;
    return NULL;
}

static smf_mbs_update_result_e update_with(smf_mbs_sess_t *mbs_sess, smf_mbs_update_t *update, const char **detail,
        OpenAPI_patch_operation_e op, const char *path, const char *value_json)
{
    OpenAPI_list_t *items = OpenAPI_list_create();
    smf_mbs_update_result_e result;

    OpenAPI_list_add(items, patch_item(op, path, NULL, value_json));
    result = smf_mbs_sess_update(mbs_sess, items, update, detail);
    free_patch_items(items);
    return result;
}

/* Parses the N4mb Session Modification Request built for the change of the flows of mbs_sess. */
static ogs_pfcp_message_t *build_and_parse_modification_of(smf_mbs_sess_t *mbs_sess, const smf_n4mb_modification_t *mod)
{
    static ogs_pfcp_message_t *message;
    static ogs_pkbuf_t *pkbuf;
    ogs_pfcp_header_t h;

    if (message) { ogs_pfcp_message_free(message); message = NULL; }
    if (pkbuf) { ogs_pkbuf_free(pkbuf); pkbuf = NULL; }

    pkbuf = smf_n4mb_build_session_modification_request(mbs_sess, mod);
    if (!pkbuf) return NULL;
    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.seid_presence = 1;
    h.type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
    h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
    message = ogs_pfcp_parse_msg(pkbuf);
    return message;
}

static ogs_pfcp_message_t *build_and_parse_modification(smf_mbs_sess_t *mbs_sess, const smf_mbs_flow_change_t *flows)
{
    smf_n4mb_modification_t mod;

    memset(&mod, 0, sizeof(mod));
    mod.flows = flows;
    return build_and_parse_modification_of(mbs_sess, &mod);
}


/* The N2 SM information of the MBS session, decoded: the QoS flow item of one QFI, NULL when there is none. The message
 * is kept until the next call. */
static NGAP_MBSSessionSetupOrModRequestTransfer_t ngap_message;
static bool ngap_message_valid;

static NGAP_MBS_QoSFlowsToBeSetupItem_t *ngap_flow_item(smf_mbs_sess_t *mbs_sess, long qfi)
{
    ogs_pkbuf_t *pkbuf;
    int i, n;

    if (ngap_message_valid) {
        ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &ngap_message);
        ngap_message_valid = false;
    }
    pkbuf = ngap_build_mbs_session_setup_or_modification_request_transfer(mbs_sess);
    if (!pkbuf)
        return NULL;
    memset(&ngap_message, 0, sizeof(ngap_message));
    CHECK(ogs_asn_decode(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &ngap_message, sizeof(ngap_message), pkbuf) ==
            OGS_OK);
    ogs_pkbuf_free(pkbuf);
    ngap_message_valid = true;
    for (i = 0; i < OGS_ASN_LIST_COUNT(ngap_message.protocolIEs); i++) {
        NGAP_MBSSessionSetupOrModRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(ngap_message.protocolIEs, i);

        if (ie->id != NGAP_ProtocolIE_ID_id_MBS_QoSFlowsToBeSetupModList)
            continue;
        for (n = 0; n < ie->value.choice.MBS_QoSFlowsToBeSetupList->list.count; n++) {
            NGAP_MBS_QoSFlowsToBeSetupItem_t *item = ie->value.choice.MBS_QoSFlowsToBeSetupList->list.array[n];

            if (item->mBSqosFlowIdentifier == qfi)
                return item;
        }
    }
    return NULL;
}

static long ngap_integer(const INTEGER_t *value)
{
    long out = -1;

    asn_INTEGER2long(value, &out);
    return out;
}

/* The Create QER of the PFCP session establishment with the QFI, NULL when there is none */
static ogs_pfcp_tlv_create_qer_t *create_qer_of(ogs_pfcp_message_t *msg, uint8_t qfi)
{
    ogs_pfcp_session_establishment_request_t *req = &msg->pfcp_session_establishment_request;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(req->create_qer) && req->create_qer[i].presence; i++)
        if (req->create_qer[i].qos_flow_identifier.presence && req->create_qer[i].qos_flow_identifier.u8 == qfi)
            return &req->create_qer[i];
    return NULL;
}

/* The bit rate of a Maximum Bitrate or Guaranteed Bitrate IE in the downlink, -1 when the IE is not there */
static long long bitrate_dl(const ogs_tlv_octet_t *ie, long long *uplink)
{
    ogs_pfcp_bitrate_t rate;

    if (!ie->presence || ie->len != OGS_PFCP_BITRATE_LEN)
        return -1;
    memset(&rate, 0, sizeof(rate));
    if (ogs_pfcp_parse_bitrate(&rate, (ogs_pfcp_tlv_mbr_t *)ie) != OGS_PFCP_BITRATE_LEN)
        return -1;
    if (uplink)
        *uplink = (long long)rate.uplink;
    return (long long)rate.downlink;
}

/* --- the MBS Policy Decision as JSON text, and its installation --- */

static OpenAPI_mbs_policy_decision_t *decision_of(const char *text)
{
    cJSON *json = cJSON_Parse(text);
    OpenAPI_mbs_policy_decision_t *decision = json ? OpenAPI_mbs_policy_decision_parseFromJSON(json) : NULL;

    if (json) cJSON_Delete(json);
    CHECK(decision != NULL);
    return decision;
}

/* Installs the decision with the flows replaced at once; the result is cleared by the caller */
static bool install(smf_mbs_sess_t *mbs_sess, const char *text, smf_mbs_pcc_result_t *result)
{
    OpenAPI_mbs_policy_decision_t *decision = decision_of(text);
    bool ok;

    if (!decision) {
        memset(result, 0, sizeof(*result));
        return false;
    }
    ok = smf_mbs_pcc_install(mbs_sess, decision, result, true);
    OpenAPI_mbs_policy_decision_free(decision);
    return ok;
}

static int count_rules_of(smf_mbs_sess_t *mbs_sess, const char *flow_key)
{
    OpenAPI_list_t *ids = smf_mbs_pcc_rule_ids_of_flow(mbs_sess, flow_key);
    OpenAPI_lnode_t *node;
    int n = 0;

    if (!ids)
        return 0;
    OpenAPI_list_for_each(ids, node) {
        n++;
        ogs_free(node->data);
    }
    OpenAPI_list_free(ids);
    return n;
}

/* The key of the flow that a rule is bound to, NULL for none; the key is that of the flow of the session */
static bool rule_is_in_flow(smf_mbs_sess_t *mbs_sess, const char *flow_key, const char *rule_id)
{
    OpenAPI_list_t *ids = smf_mbs_pcc_rule_ids_of_flow(mbs_sess, flow_key);
    OpenAPI_lnode_t *node;
    bool found = false;

    if (!ids)
        return false;
    OpenAPI_list_for_each(ids, node) {
        if (strcmp(node->data, rule_id) == 0)
            found = true;
        ogs_free(node->data);
    }
    OpenAPI_list_free(ids);
    return found;
}

/* The flow of a rule: its key, found by trying the keys of the flows of the session */
static smf_mbs_qos_flow_t *flow_of_rule(smf_mbs_sess_t *mbs_sess, const char *rule_id)
{
    smf_mbs_qos_flow_t *flow;

    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow)
        if (flow->med_comp_num && rule_is_in_flow(mbs_sess, flow->med_comp_num, rule_id))
            return flow;
    return NULL;
}

/* The report of the failures of a result as JSON: the MbsReport at index i */
static cJSON *report_of(smf_mbs_pcc_result_t *result)
{
    OpenAPI_mbs_error_report_t *report = smf_mbs_pcc_build_error_report(result);
    cJSON *json;

    if (!report)
        return NULL;
    json = OpenAPI_mbs_error_report_convertToJSON(report);
    OpenAPI_mbs_error_report_free(report);
    return json;
}

static cJSON *mbs_report(cJSON *report, int i)
{
    return cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(report, "mbsReports"), i);
}

static bool report_has_rule(cJSON *mbs_report_json, const char *rule_id)
{
    cJSON *ids = cJSON_GetObjectItemCaseSensitive(mbs_report_json, "mbsPccRuleIds"), *id;

    cJSON_ArrayForEach(id, ids)
        if (cJSON_IsString(id) && strcmp(id->valuestring, rule_id) == 0)
            return true;
    return false;
}

static const char *json_text(cJSON *object, const char *name)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);

    return cJSON_IsString(item) ? item->valuestring : NULL;
}

static const char *const arp_5 = "\"arp\":{\"priorityLevel\":5,\"preemptCap\":\"NOT_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}";
static const char *const arp_3 = "\"arp\":{\"priorityLevel\":3,\"preemptCap\":\"NOT_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}";

/* Cases 617fb3b6bdc9, f457b5b9e75d and 85587a880cd0: a decision with MBS PCC rules gives the MBS QoS flows of the
 * session: the rules with the same binding parameters are bound to one flow, each flow has a new QFI, a PDR and a QER at
 * the MB-UPF, and its QoS Flow Level QoS Parameters for the NG-RAN. The rules are bound in the order of their precedence.
 * TS 29.537 V19.4.0 clause 5.2.3.2.3: "Upon reception of an MBS PCC rule provisioning including the corresponding authorized MBS QoS information from the PCF, the NF service consumer (MB-SMF) shall perform MBS QoS flow binding as specified in clause 6.10 of 3GPP TS 23.247 [14]."
 * TS 29.537 V19.4.0 clause 5.2.3.2.3: "The NF service consumer (MB-SMF) shall assign a new MBS QFI if a new MBS QoS flow needs to be established and derive the MBS QoS profile required towards the Access Network, if applicable, and the MBS QoS information with PDRs towards the MB-UPF."
 * TS 29.513 V19.7.0 clause 6.5.3: "The selected MBS QoS flow shall have the same binding parameters (listed above) as the ones indicated by the MBS PCC rule."
 * TS 29.513 V19.7.0 clause 6.5.3: "The PCF shall supply the MBS PCC rule(s) to be installed, modified, or removed to the MB-SMF." */
static const char *const rules_decision =
    "{\"mbsPccRules\":{"
    "\"rule-1\":{\"mbsPccRuleId\":\"rule-1\",\"precedence\":20,\"refMbsQosDec\":[\"qos-1\"]},"
    "\"rule-2\":{\"mbsPccRuleId\":\"rule-2\",\"precedence\":30,\"refMbsQosDec\":[\"qos-1\"]},"
    "\"rule-3\":{\"mbsPccRuleId\":\"rule-3\",\"precedence\":10,\"refMbsQosDec\":[\"qos-2\"]}},"
    "\"mbsQosDecs\":{"
    "\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":9,\"arp\":{\"priorityLevel\":5,\"preemptCap\":\"NOT_PREEMPT\","
    "\"preemptVuln\":\"NOT_PREEMPTABLE\"}},"
    "\"qos-2\":{\"mbsQosId\":\"qos-2\",\"5qi\":5}}}";

static void test_617fb3b6bdc9_f457b5b9e75d_85587a880cd0_998b8f693769_4de2ddcd5f7b_rules_are_bound_to_qos_flows(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    smf_mbs_qos_flow_t *flow_1, *flow_3;
    ogs_pfcp_message_t *msg;
    NGAP_MBS_QoSFlowsToBeSetupItem_t *item;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    /* the flows of the MBS service information, before the rules */
    CHECK(count_flows(mbs_sess) == 2 && flow_of(mbs_sess, "1") && flow_of(mbs_sess, "2"));
    CHECK(!smf_mbs_pcc_active(mbs_sess));

    CHECK(install(mbs_sess, rules_decision, &result));
    CHECK(result.decision_applied && ogs_list_first(&result.failures) == NULL);
    /* one flow for the two rules of the same QoS, one for the other: the flows of the service information are gone */
    CHECK(smf_mbs_pcc_active(mbs_sess));
    CHECK(count_flows(mbs_sess) == 2);
    CHECK(!flow_of(mbs_sess, "1") && !flow_of(mbs_sess, "2"));
    CHECK(result.flow_change.num_added == 2 && result.flow_change.num_removed == 2);
    flow_1 = flow_of_rule(mbs_sess, "rule-1");
    flow_3 = flow_of_rule(mbs_sess, "rule-3");
    CHECK(flow_1 && flow_3 && flow_1 != flow_3);
    CHECK(flow_1 && flow_of_rule(mbs_sess, "rule-2") == flow_1);
    CHECK(flow_1 && flow_1->five_qi == 9 && flow_1->arp_present && flow_1->arp_priority_level == 5);
    CHECK(flow_3 && flow_3->five_qi == 5 && !flow_3->arp_present);
    /* the rule of the lowest precedence value is bound first: its flow has the first QFI */
    CHECK(flow_3 && flow_3->qfi == 1 && flow_1 && flow_1->qfi == 2);
    CHECK(flow_1 && flow_1->pdr && flow_1->pdr->qer && flow_1->pdr->qer->qfi == flow_1->qfi);
    CHECK(flow_3 && flow_3->pdr && flow_3->pdr->qer && flow_3->pdr->qer->qfi == flow_3->qfi);
    CHECK(flow_1 && count_rules_of(mbs_sess, flow_1->med_comp_num) == 2);

    /* the QoS information with the PDRs for the MB-UPF */
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg && flow_1 && flow_3) {
        CHECK(create_qer_of(msg, flow_1->qfi) != NULL);
        CHECK(create_qer_of(msg, flow_3->qfi) != NULL);
    }
    /* the QoS profile for the NG-RAN */
    item = flow_1 ? ngap_flow_item(mbs_sess, flow_1->qfi) : NULL;
    CHECK(item != NULL);
    if (item) {
        NGAP_QosFlowLevelQosParameters_t *params = item->mBSqosFlowLevelQosParameters;

        CHECK(params->qosCharacteristics->present == NGAP_QosCharacteristics_PR_nonDynamic5QI);
        CHECK(params->qosCharacteristics->choice.nonDynamic5QI->fiveQI == 9);
        CHECK(params->allocationAndRetentionPriority->priorityLevelARP == 5);
        CHECK(!params->gBR_QosInformation);
    }
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);
}

/* Cases aa472398310e and d15bbecee33c: the PCF gives all the rules of a flow the same change of a binding parameter: the
 * rules are not bound again, the flow keeps its QFI and its user plane rules and its QoS parameters change.
 * TS 29.513 V19.7.0 clause 6.5.3: "If the PCF requests the same change of the binding parameters values for all the MBS PCC rule(s) that are bound to the same MBS QoS Flow, the MB-SMF should not re-evaluate the binding of these MBS PCC rules, instead, the MB-SMF shall modify the QoS parameters values of the MBS QoS Flow accordingly."
 * TS 29.537 V19.4.0 clause 5.2.3.2.3: "the NF service consumer (MB-SMF) should not perform a new MBS QoS flow binding and simply modify this MBS QoS flow with the updated QoS parameters." */
static void test_aa472398310e_d15bbecee33c_the_same_change_of_all_the_rules_of_a_flow_modifies_it(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    smf_mbs_qos_flow_t *flow;
    uint8_t qfi;
    ogs_pfcp_pdr_t *pdr;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(install(mbs_sess, rules_decision, &result));
    smf_mbs_pcc_result_clear(&result);
    flow = flow_of_rule(mbs_sess, "rule-1");
    CHECK(flow != NULL);
    if (!flow) { smf_mbs_sess_release(mbs_sess); return; }
    qfi = flow->qfi;
    pdr = flow->pdr;

    /* the ARP of qos-1 changes, which both of its rules refer to */
    CHECK(install(mbs_sess,
                "{\"mbsQosDecs\":{\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":9,\"arp\":{\"priorityLevel\":3,"
                "\"preemptCap\":\"MAY_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}}}}", &result));
    CHECK(result.decision_applied && result.flows_changed);
    CHECK(result.flow_change.num_added == 0 && result.flow_change.num_removed == 0 && result.flow_change.qos_changed);
    flow = flow_of_rule(mbs_sess, "rule-1");
    CHECK(flow && flow->qfi == qfi && flow->pdr == pdr);
    CHECK(flow && flow->arp_priority_level == 3 && flow->arp_may_preempt);
    CHECK(flow && flow_of_rule(mbs_sess, "rule-2") == flow);
    CHECK(count_flows(mbs_sess) == 2);
    smf_mbs_pcc_result_clear(&result);

    /* a decision that changes nothing changes no flow */
    CHECK(install(mbs_sess,
                "{\"mbsQosDecs\":{\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":9,\"arp\":{\"priorityLevel\":3,"
                "\"preemptCap\":\"MAY_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}}}}", &result));
    CHECK(!result.flows_changed && !result.flow_change.qos_changed);
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);
}

/* Cases 03368f7b5989 and 617fb3b6bdc9: the binding parameters of one of the rules of a flow change: the binding of the rule is
 * evaluated again, and the rule is bound to another flow, a new one when no flow has its parameters; a rule that is alone
 * in its flow has the flow changed instead.
 * TS 29.513 V19.7.0 clause 6.5.3: "The re-evaluation may, for an MBS PCC rule, result in a new binding with another MBS QoS flow." */
static void test_03368f7b5989_617fb3b6bdc9_a4856cc444ff_a_rule_with_other_parameters_is_bound_again(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    smf_mbs_qos_flow_t *flow_1;
    uint8_t qfi;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(install(mbs_sess, rules_decision, &result));
    smf_mbs_pcc_result_clear(&result);
    flow_1 = flow_of_rule(mbs_sess, "rule-1");
    CHECK(flow_1 && flow_of_rule(mbs_sess, "rule-2") == flow_1);
    if (!flow_1) { smf_mbs_sess_release(mbs_sess); return; }
    qfi = flow_1->qfi;

    /* rule-2 refers to a QoS with another ARP: it leaves the flow of rule-1, which keeps its QFI, for a new flow */
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{\"rule-2\":{\"mbsPccRuleId\":\"rule-2\",\"precedence\":30,\"refMbsQosDec\":[\"qos-3\"]}},"
                "\"mbsQosDecs\":{\"qos-3\":{\"mbsQosId\":\"qos-3\",\"5qi\":9,\"arp\":{\"priorityLevel\":7,"
                "\"preemptCap\":\"NOT_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}}}}", &result));
    CHECK(result.decision_applied && result.flow_change.num_added == 1 && result.flow_change.num_removed == 0);
    CHECK(count_flows(mbs_sess) == 3);
    CHECK(flow_of_rule(mbs_sess, "rule-1") && flow_of_rule(mbs_sess, "rule-1")->qfi == qfi);
    CHECK(flow_of_rule(mbs_sess, "rule-2") && flow_of_rule(mbs_sess, "rule-2") != flow_of_rule(mbs_sess, "rule-1"));
    CHECK(flow_of_rule(mbs_sess, "rule-2") && flow_of_rule(mbs_sess, "rule-2")->arp_priority_level == 7);
    smf_mbs_pcc_result_clear(&result);

    /* back to the QoS of rule-1: rule-2 is alone in its flow, so it is the flow that changes back, the same change of all the
     * rules of the flow; the flow has its QFI still, and nothing is added or removed */
    {
        uint8_t qfi_2 = flow_of_rule(mbs_sess, "rule-2")->qfi;

        CHECK(install(mbs_sess,
                    "{\"mbsPccRules\":{\"rule-2\":{\"mbsPccRuleId\":\"rule-2\",\"precedence\":30,\"refMbsQosDec\":[\"qos-1\"]}}}",
                    &result));
        CHECK(result.flow_change.num_added == 0 && result.flow_change.num_removed == 0 && result.flow_change.qos_changed);
        CHECK(count_flows(mbs_sess) == 3);
        CHECK(flow_of_rule(mbs_sess, "rule-2") && flow_of_rule(mbs_sess, "rule-2")->qfi == qfi_2 &&
                flow_of_rule(mbs_sess, "rule-2")->arp_priority_level == 5);
    }
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);
}

/* Cases 63af1fff6a0b and ea1e84d47a45: the removal of a rule takes it out of its flow, and the flow is deleted with its last
 * rule; with no rule left the flows are those of the MBS service information again.
 * TS 29.513 V19.7.0 clause 6.5.3: "If an MBS PCC rule is removed, the MB-SMF shall remove the association of the MBS PCC rule to the MBS QoS flow to which the MBS PCC rule is associated."
 * TS 29.513 V19.7.0 clause 6.5.3: "If the last MBS PCC rule that is bound to an MBS QoS Flow is removed, the MB-SMF shall delete the MBS QoS Flow."
 * TS 29.537 V19.4.0 clause 5.2.4.1: "the removal of MBS PCC rule(s) shall not fail." */
static void test_63af1fff6a0b_ea1e84d47a45_a_removed_rule_leaves_its_flow_and_the_last_one_deletes_it(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    smf_mbs_qos_flow_t *flow_1;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(install(mbs_sess, rules_decision, &result));
    smf_mbs_pcc_result_clear(&result);
    flow_1 = flow_of_rule(mbs_sess, "rule-1");
    CHECK(flow_1 != NULL);
    if (!flow_1) { smf_mbs_sess_release(mbs_sess); return; }

    /* rule-1 goes: the flow stays for rule-2, and no flow is added or removed */
    CHECK(install(mbs_sess, "{\"mbsPccRules\":{\"rule-1\":null}}", &result));
    CHECK(result.decision_applied && !result.flow_change.num_added && !result.flow_change.num_removed);
    CHECK(count_flows(mbs_sess) == 2);
    CHECK(flow_of_rule(mbs_sess, "rule-1") == NULL);
    CHECK(flow_of_rule(mbs_sess, "rule-2") == flow_1 || flow_of_rule(mbs_sess, "rule-2") != NULL);
    CHECK(ogs_list_first(&result.failures) == NULL);
    smf_mbs_pcc_result_clear(&result);

    /* rule-2 goes: the flow goes with it, the flow of rule-3 stays */
    CHECK(install(mbs_sess, "{\"mbsPccRules\":{\"rule-2\":null}}", &result));
    CHECK(result.flow_change.num_removed == 1 && result.flow_change.num_added == 0);
    CHECK(count_flows(mbs_sess) == 1 && flow_of_rule(mbs_sess, "rule-3") != NULL);
    smf_mbs_pcc_result_clear(&result);

    /* an unknown rule is removed without a failure */
    CHECK(install(mbs_sess, "{\"mbsPccRules\":{\"rule-9\":null}}", &result));
    CHECK(ogs_list_first(&result.failures) == NULL && !result.flows_changed);
    smf_mbs_pcc_result_clear(&result);

    /* the last rule goes: the flows of the MBS service information come back */
    CHECK(install(mbs_sess, "{\"mbsPccRules\":{\"rule-3\":null}}", &result));
    CHECK(!smf_mbs_pcc_active(mbs_sess));
    CHECK(count_flows(mbs_sess) == 2 && flow_of(mbs_sess, "1") && flow_of(mbs_sess, "2"));
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);
}

/* Cases 2a95e7d7b1b6 and dbf021e84362: the GBR and the MBR of a GBR flow are the sums of those of the rules bound to it; they
 * are the guaranteed and maximum bit rate that the MB-UPF and the NG-RAN are given, and a rule that goes takes its part.
 * TS 29.537 V19.4.0 clause 5.2.3.2.3: "For GBR MBS QoS flows, the NF service consumer (MB-SMF) should set the MBS QoS flow's GBR to the sum of the GBR(s) of all the MBS PCC rule(s) that are active/installed and bound to that GBR MBS QoS flow, and the MBS QoS flow's MBR to the sum of the MBR(s) of all the MBS PCC rule(s) that are active/installed and bound to that GBR MBS QoS flow."
 * TS 29.537 V19.4.0 clause 5.2.3.2.3: "The NF service consumer (MB-SMF) shall also reserve the necessary resources for the guaranteed bitrate of the MBS PCC rule, if provided." */
static void test_2a95e7d7b1b6_dbf021e84362_the_gbr_of_a_flow_is_the_sum_of_that_of_its_rules(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    smf_mbs_qos_flow_t *flow;
    ogs_pfcp_message_t *msg;
    ogs_pfcp_tlv_create_qer_t *qer;
    NGAP_MBS_QoSFlowsToBeSetupItem_t *item;
    long long uplink = -1;
    uint8_t qfi = 0;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{"
                "\"rule-g1\":{\"mbsPccRuleId\":\"rule-g1\",\"precedence\":1,\"refMbsQosDec\":[\"qos-g1\"]},"
                "\"rule-g2\":{\"mbsPccRuleId\":\"rule-g2\",\"precedence\":2,\"refMbsQosDec\":[\"qos-g2\"]}},"
                "\"mbsQosDecs\":{"
                "\"qos-g1\":{\"mbsQosId\":\"qos-g1\",\"5qi\":2,\"gbrDl\":\"1 Mbps\",\"mbrDl\":\"2 Mbps\"},"
                "\"qos-g2\":{\"mbsQosId\":\"qos-g2\",\"5qi\":2,\"gbrDl\":\"2 Mbps\",\"mbrDl\":\"3 Mbps\"}}}", &result));
    CHECK(ogs_list_first(&result.failures) == NULL);
    CHECK(count_flows(mbs_sess) == 1);
    flow = flow_of_rule(mbs_sess, "rule-g1");
    CHECK(flow && flow_of_rule(mbs_sess, "rule-g2") == flow);
    CHECK(flow && flow->gbr && flow->gfbr == 3000000 && flow->mfbr == 5000000);
    smf_mbs_pcc_result_clear(&result);
    if (!flow) { smf_mbs_sess_release(mbs_sess); return; }
    qfi = flow->qfi;

    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    qer = msg ? create_qer_of(msg, qfi) : NULL;
    CHECK(qer != NULL);
    if (qer) {
        CHECK(bitrate_dl(&qer->guaranteed_bitrate, &uplink) == 3000000);
        CHECK(bitrate_dl(&qer->maximum_bitrate, &uplink) == 5000000);
    }
    item = ngap_flow_item(mbs_sess, qfi);
    CHECK(item && item->mBSqosFlowLevelQosParameters->gBR_QosInformation);
    if (item && item->mBSqosFlowLevelQosParameters->gBR_QosInformation) {
        NGAP_GBR_QosInformation_t *gbr = item->mBSqosFlowLevelQosParameters->gBR_QosInformation;

        CHECK(ngap_integer(&gbr->guaranteedFlowBitRateDL) == 3000000);
        CHECK(ngap_integer(&gbr->maximumFlowBitRateDL) == 5000000);
    }

    /* rule-g2 goes: the flow has the rates of rule-g1, and the QER of the MB-UPF is updated */
    CHECK(install(mbs_sess, "{\"mbsPccRules\":{\"rule-g2\":null}}", &result));
    flow = flow_of_rule(mbs_sess, "rule-g1");
    CHECK(flow && flow->qfi == qfi && flow->gfbr == 1000000 && flow->mfbr == 2000000);
    CHECK(result.flow_change.num_updated == 1 && result.flow_change.qos_changed);
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);
}

/* Case e2f40498578b: the MBS Session-AMBR that the PCF authorizes is given to the MB-UPF, as the maximum bit rate of the QER of the
 * flow of the non-GBR rules; it does not go to the NG-RAN.
 * TS 29.537 V19.4.0 clause 5.2.3.2.4: "Upon reception of the authorized MBS Session-AMBR from the PCF, the NF service consumer (MB-SMF) shall trigger the necessary procedures towards the MB-UPF for the provisioning and enforcement of the MBS Session-AMBR for the concerned MBS session." */
static void test_e2f40498578b_the_authorized_session_ambr_goes_to_the_mb_upf(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    smf_mbs_qos_flow_t *flow;
    ogs_pfcp_message_t *msg;
    ogs_pfcp_tlv_create_qer_t *qer;
    long long uplink = -1;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{\"rule-1\":{\"mbsPccRuleId\":\"rule-1\",\"refMbsQosDec\":[\"qos-1\"]}},"
                "\"mbsQosDecs\":{\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":9}},\"authMbsSessAmbr\":\"5 Mbps\"}", &result));
    CHECK(ogs_list_first(&result.failures) == NULL);
    flow = flow_of_rule(mbs_sess, "rule-1");
    CHECK(flow && !flow->gbr && flow->session_ambr == 5000000);
    msg = build_and_parse_establishment(mbs_sess);
    qer = (msg && flow) ? create_qer_of(msg, flow->qfi) : NULL;
    CHECK(qer != NULL);
    if (qer)
        CHECK(bitrate_dl(&qer->maximum_bitrate, &uplink) == 5000000);
    smf_mbs_pcc_result_clear(&result);

    /* another Session-AMBR is an Update QER */
    CHECK(install(mbs_sess, "{\"authMbsSessAmbr\":\"8 Mbps\"}", &result));
    flow = flow_of_rule(mbs_sess, "rule-1");
    CHECK(flow && flow->session_ambr == 8000000 && result.flow_change.num_updated == 1);
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);
}

/* The QER IDs of the list of a Create PDR or an Update PDR, in order; returns how many */
static int qer_id_list(const ogs_pfcp_tlv_qer_id_t *ids, size_t size, uint32_t out[2])
{
    size_t i;
    int n = 0;

    for (i = 0; i < size; i++) {
        if (!ids[i].presence)
            continue;
        if (n < 2)
            out[n] = ids[i].u32;
        n++;
    }
    return n;
}

static const ogs_pfcp_tlv_create_qer_t *create_qer_with_id(const ogs_pfcp_tlv_create_qer_t *list, int size, uint32_t id)
{
    int i;

    for (i = 0; i < size && list[i].presence; i++)
        if (list[i].qer_id.u32 == id)
            return &list[i];
    return NULL;
}

static const ogs_pfcp_tlv_update_qer_t *update_qer_with_id(const ogs_pfcp_session_modification_request_t *req, uint32_t id)
{
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(req->update_qer) && req->update_qer[i].presence; i++)
        if (req->update_qer[i].qer_id.u32 == id)
            return &req->update_qer[i];
    return NULL;
}

static bool removes_qer_with_id(const ogs_pfcp_session_modification_request_t *req, uint32_t id)
{
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(req->remove_qer) && req->remove_qer[i].presence; i++)
        if (req->remove_qer[i].qer_id.u32 == id)
            return true;
    return false;
}

/* How many IEs of an array of IEs are present */
#define COUNT_PRESENT(list) ({ int n_ = 0; size_t k_; \
        for (k_ = 0; k_ < OGS_ARRAY_SIZE(list); k_++) if ((list)[k_].presence) n_++; n_; })

#define E2F4_RULE(n, prec) \
    "\"rule-" #n "\":{\"mbsPccRuleId\":\"rule-" #n "\",\"precedence\":" #prec ",\"refMbsQosDec\":[\"qos-" #n "\"]}"
#define E2F4_QOS(n, qi) "\"qos-" #n "\":{\"mbsQosId\":\"qos-" #n "\",\"5qi\":" #qi "}"
#define E2F4_ONE_RULE "{\"mbsPccRules\":{" E2F4_RULE(1, 1) "},\"mbsQosDecs\":{" E2F4_QOS(1, 9) "},\"authMbsSessAmbr\":\"5 Mbps\"}"
#define E2F4_SECOND_RULE "{\"mbsPccRules\":{" E2F4_RULE(2, 2) "},\"mbsQosDecs\":{" E2F4_QOS(2, 8) "}}"
#define E2F4_TWO_RULES \
    "{\"mbsPccRules\":{" E2F4_RULE(1, 1) "," E2F4_RULE(2, 2) "},\"mbsQosDecs\":{" E2F4_QOS(1, 9) "," E2F4_QOS(2, 8) \
    "},\"authMbsSessAmbr\":\"5 Mbps\"}"
#define E2F4_ONE_FLOW_SERVICE_INFO "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}"

/* A decision of the rules rule-\p first to rule-\p last (and the removal of rule-\p removed, when it is not 0), each bound to a flow of its own
 * (rule-N, qos-N): the 5QIs 6 to 9 and the ARP priority levels differ, so that no two rules have the same binding parameters. The text is
 * at most \p size octets. The tests of the capacity of the PFCP session take the number of the rules from OGS_MAX_NUM_OF_QER. */
static void decision_of_rule_range(char *text, int size, int first, int last, int removed)
{
    int i, len = 0;

    len += snprintf(text + len, size - len, "{\"mbsPccRules\":{");
    if (removed)
        len += snprintf(text + len, size - len, "\"rule-%d\":null", removed);
    for (i = first; i <= last; i++)
        len += snprintf(text + len, size - len,
                "%s\"rule-%d\":{\"mbsPccRuleId\":\"rule-%d\",\"precedence\":%d,\"refMbsQosDec\":[\"qos-%d\"]}",
                (removed || i > first) ? "," : "", i, i, i, i);
    len += snprintf(text + len, size - len, "},\"mbsQosDecs\":{");
    for (i = first; i <= last; i++)
        len += snprintf(text + len, size - len,
                "%s\"qos-%d\":{\"mbsQosId\":\"qos-%d\",\"5qi\":%d,\"arp\":{\"priorityLevel\":%d,\"preemptCap\":\"NOT_PREEMPT\","
                "\"preemptVuln\":\"NOT_PREEMPTABLE\"}}", i > first ? "," : "", i, i, 6 + i % 4, 1 + i / 4);
    snprintf(text + len, size - len, "}}");
}

static void decision_of_rules(char *text, int size, int num_rules)
{
    decision_of_rule_range(text, size, 1, num_rules, 0);
}

/* Case e2f40498578b: the MBS Session-AMBR of two or more non-GBR flows is the Maximum Bitrate of one QER that the PDRs of all
 * of them name next to the QER of their own flow (and of the only non-GBR flow, on the QER of the flow); the QER is created,
 * updated and removed as the flows and the Session-AMBR come, change and go.
 * TS 29.537 V19.4.0 clause 5.2.3.2.4: “Upon reception of the authorized MBS Session-AMBR from the PCF, the NF service consumer (MB-SMF) shall trigger the necessary procedures towards the MB-UPF for the provisioning and enforcement of the MBS Session-AMBR for the concerned MBS session.”
 * TS 29.244 V19.6.0 table 7.5.2.5-1: “the Session-AMBR, for a QER that is referenced by all the PDRs of the non-GBR QoS flows of a PDU session” */
static void test_e2f40498578b_the_session_ambr_of_several_flows_is_one_qer_that_their_pdrs_name(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    smf_mbs_qos_flow_t *flow1, *flow2;
    ogs_pfcp_message_t *msg;
    ogs_pfcp_session_establishment_request_t *est;
    ogs_pfcp_session_modification_request_t *mod;
    const ogs_pfcp_tlv_create_qer_t *shared_ie, *own_ie;
    const ogs_pfcp_tlv_update_qer_t *update_ie;
    uint32_t ids[2], shared_id, own1_id, own2_id, old_shared_id;
    uint16_t pdr1_id;
    long long uplink = -1;
    int i;
    char text[8192], last_rule[16], kept_rule[16];

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    /* a session that the MB-UPF does not know yet: two non-GBR flows, the Session-AMBR on a QER of its own */
    mbs_sess->upf_n4mb_seid = 0;
    CHECK(install(mbs_sess, E2F4_TWO_RULES, &result));
    CHECK(ogs_list_first(&result.failures) == NULL);
    flow1 = flow_of_rule(mbs_sess, "rule-1");
    flow2 = flow_of_rule(mbs_sess, "rule-2");
    CHECK(count_flows(mbs_sess) == 2 && flow1 && flow2 && flow1->pdr && flow2->pdr);
    CHECK(mbs_sess->shared_qer != NULL && mbs_sess->shared_qer->qfi == 0 && mbs_sess->shared_qer->mbr.downlink == 5000000);
    CHECK(flow1 && flow1->pdr->qer_more[0] == mbs_sess->shared_qer && flow2 && flow2->pdr->qer_more[0] == mbs_sess->shared_qer);
    CHECK(flow1 && flow1->pdr->qer->mbr.downlink == 0 && flow2 && flow2->pdr->qer->mbr.downlink == 0);
    smf_mbs_pcc_result_clear(&result);
    if (!flow1 || !flow2 || !mbs_sess->shared_qer) { smf_mbs_sess_release(mbs_sess); return; }

    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (!msg) { smf_mbs_sess_release(mbs_sess); return; }
    est = &msg->pfcp_session_establishment_request;
    shared_id = mbs_sess->shared_qer->id;
    CHECK(COUNT_PRESENT(est->create_qer) == 3);
    shared_ie = create_qer_with_id(est->create_qer, OGS_ARRAY_SIZE(est->create_qer), shared_id);
    CHECK(shared_ie != NULL);
    if (shared_ie) {
        CHECK(!shared_ie->qos_flow_identifier.presence && !shared_ie->qer_indications.presence);
        CHECK(bitrate_dl(&shared_ie->maximum_bitrate, &uplink) == 5000000);
    }
    for (i = 0; i < 2; i++) {
        smf_mbs_qos_flow_t *flow = i ? flow2 : flow1;

        own_ie = create_qer_with_id(est->create_qer, OGS_ARRAY_SIZE(est->create_qer), flow->pdr->qer->id);
        CHECK(own_ie && own_ie->qos_flow_identifier.presence && own_ie->qos_flow_identifier.u8 == flow->qfi);
        CHECK(own_ie && !own_ie->maximum_bitrate.presence);
    }
    /* every Create PDR names the QER of its flow and then the shared QER */
    CHECK(COUNT_PRESENT(est->create_pdr) == 2);
    for (i = 0; i < 2 && est->create_pdr[i].presence; i++) {
        smf_mbs_qos_flow_t *flow = est->create_pdr[i].pdr_id.u16 == flow1->pdr->id ? flow1 : flow2;

        CHECK(qer_id_list(est->create_pdr[i].qer_id, OGS_ARRAY_SIZE(est->create_pdr[i].qer_id), ids) == 2);
        CHECK(ids[0] == flow->pdr->qer->id && ids[1] == shared_id);
    }
    smf_mbs_sess_release(mbs_sess);

    /* a session that the MB-UPF holds, with one non-GBR flow: the Session-AMBR is on the QER of the flow, as before */
    mbs_sess = make_session(E2F4_ONE_FLOW_SERVICE_INFO, area_1_text);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(install(mbs_sess, E2F4_ONE_RULE, &result));
    smf_mbs_pcc_result_clear(&result);
    flow1 = flow_of_rule(mbs_sess, "rule-1");
    CHECK(flow1 && flow1->pdr && flow1->pdr->qer->mbr.downlink == 5000000);
    CHECK(mbs_sess->shared_qer == NULL && flow1 && flow1->pdr->qer_more[0] == NULL);
    if (!flow1) { smf_mbs_sess_release(mbs_sess); return; }
    pdr1_id = flow1->pdr->id;
    own1_id = flow1->pdr->qer->id;

    /* a second non-GBR flow comes: the QER is created, the first PDR names it, and the QER of the first flow loses the rate */
    CHECK(install(mbs_sess, E2F4_SECOND_RULE, &result));
    CHECK(ogs_list_first(&result.failures) == NULL);
    flow2 = flow_of_rule(mbs_sess, "rule-2");
    CHECK(flow2 && flow2->pdr && mbs_sess->shared_qer && mbs_sess->shared_qer->mbr.downlink == 5000000);
    CHECK(result.flow_change.num_added == 1 && result.flow_change.shared_qer_created && !result.flow_change.shared_qer_updated);
    CHECK(result.flow_change.shared_qer_removed_id == 0);
    CHECK(result.flow_change.num_requalified == 1 && result.flow_change.requalified[0] == flow1->pdr);
    CHECK(result.flow_change.num_updated == 1 && result.flow_change.updated[0] == flow1->pdr &&
            result.flow_change.updated_mbr_removed[0]);
    if (!flow2 || !mbs_sess->shared_qer) { smf_mbs_pcc_result_clear(&result); smf_mbs_sess_release(mbs_sess); return; }
    shared_id = mbs_sess->shared_qer->id;
    own2_id = flow2->pdr->qer->id;
    msg = build_and_parse_modification(mbs_sess, &result.flow_change);
    CHECK(msg != NULL);
    if (msg) {
        mod = &msg->pfcp_session_modification_request;
        CHECK(COUNT_PRESENT(mod->create_qer) == 2);
        shared_ie = create_qer_with_id(mod->create_qer, OGS_ARRAY_SIZE(mod->create_qer), shared_id);
        CHECK(shared_ie && !shared_ie->qos_flow_identifier.presence && !shared_ie->qer_indications.presence);
        CHECK(shared_ie && bitrate_dl(&shared_ie->maximum_bitrate, &uplink) == 5000000);
        own_ie = create_qer_with_id(mod->create_qer, OGS_ARRAY_SIZE(mod->create_qer), own2_id);
        CHECK(own_ie && own_ie->qos_flow_identifier.presence && !own_ie->maximum_bitrate.presence);
        CHECK(mod->create_pdr[0].presence && !mod->create_pdr[1].presence);
        CHECK(qer_id_list(mod->create_pdr[0].qer_id, OGS_ARRAY_SIZE(mod->create_pdr[0].qer_id), ids) == 2 &&
                ids[0] == own2_id && ids[1] == shared_id);
        /* the PDR that stays names its own QER and the shared one, in an Update PDR that has nothing else */
        CHECK(mod->update_pdr[0].presence && !mod->update_pdr[1].presence && mod->update_pdr[0].pdr_id.u16 == pdr1_id);
        CHECK(qer_id_list(mod->update_pdr[0].qer_id, OGS_ARRAY_SIZE(mod->update_pdr[0].qer_id), ids) == 2 &&
                ids[0] == own1_id && ids[1] == shared_id);
        CHECK(!mod->update_pdr[0].pdi.presence && !mod->update_pdr[0].far_id.presence);
        update_ie = update_qer_with_id(mod, own1_id);
        CHECK(update_ie && update_ie->maximum_bitrate.presence && update_ie->maximum_bitrate.len == 0);
        CHECK(update_qer_with_id(mod, shared_id) == NULL);
    }
    smf_mbs_pcc_result_clear(&result);

    /* another Session-AMBR: the maximum bit rate of the shared QER alone is updated */
    CHECK(install(mbs_sess, "{\"authMbsSessAmbr\":\"8 Mbps\"}", &result));
    CHECK(mbs_sess->shared_qer && mbs_sess->shared_qer->id == shared_id && mbs_sess->shared_qer->mbr.downlink == 8000000);
    CHECK(result.flow_change.shared_qer_updated && !result.flow_change.shared_qer_created);
    CHECK(result.flow_change.num_updated == 0 && result.flow_change.num_requalified == 0 && result.flow_change.num_added == 0);
    msg = build_and_parse_modification(mbs_sess, &result.flow_change);
    CHECK(msg != NULL);
    if (msg) {
        mod = &msg->pfcp_session_modification_request;
        update_ie = update_qer_with_id(mod, shared_id);
        CHECK(update_ie && bitrate_dl(&update_ie->maximum_bitrate, &uplink) == 8000000);
        CHECK(!mod->update_qer[1].presence && !mod->update_pdr[0].presence && !mod->create_qer[0].presence);
    }
    smf_mbs_pcc_result_clear(&result);

    /* the second flow goes: the QER is removed, the PDR that stays names its own QER only, and that has the rate again */
    old_shared_id = shared_id;
    CHECK(install(mbs_sess, "{\"mbsPccRules\":{\"rule-2\":null}}", &result));
    CHECK(count_flows(mbs_sess) == 1 && mbs_sess->shared_qer == NULL);
    flow1 = flow_of_rule(mbs_sess, "rule-1");
    CHECK(flow1 && flow1->pdr->qer_more[0] == NULL && flow1->pdr->qer->mbr.downlink == 8000000);
    CHECK(result.flow_change.shared_qer_removed_id == old_shared_id && !result.flow_change.shared_qer_created);
    CHECK(result.flow_change.num_requalified == 1 && result.flow_change.requalified[0] == flow1->pdr);
    CHECK(result.flow_change.num_removed == 1 && result.flow_change.num_updated == 1);
    msg = build_and_parse_modification(mbs_sess, &result.flow_change);
    CHECK(msg != NULL);
    if (msg) {
        mod = &msg->pfcp_session_modification_request;
        CHECK(removes_qer_with_id(mod, old_shared_id) && removes_qer_with_id(mod, own2_id));
        CHECK(mod->update_pdr[0].presence && mod->update_pdr[0].pdr_id.u16 == pdr1_id);
        CHECK(qer_id_list(mod->update_pdr[0].qer_id, OGS_ARRAY_SIZE(mod->update_pdr[0].qer_id), ids) == 1 && ids[0] == own1_id);
        update_ie = update_qer_with_id(mod, own1_id);
        CHECK(update_ie && bitrate_dl(&update_ie->maximum_bitrate, &uplink) == 8000000);
    }
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);

    /* the QER of the Session-AMBR is one of the QERs of the session: with it one flow less than the session has QERs fits, and the rule of
     * the flow that does not fit is reported; without a Session-AMBR all the flows that the session has QERs for fit */
    mbs_sess = make_session(serv_info_2_text, area_1_text);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    mbs_sess->upf_n4mb_seid = 0;
    decision_of_rules(text, sizeof(text), OGS_MAX_NUM_OF_QER);
    {
        char *end = strrchr(text, '}');

        if (end) strcpy(end, ",\"authMbsSessAmbr\":\"5 Mbps\"}");
    }
    snprintf(last_rule, sizeof(last_rule), "rule-%d", OGS_MAX_NUM_OF_QER);
    snprintf(kept_rule, sizeof(kept_rule), "rule-%d", OGS_MAX_NUM_OF_QER - 1);
    CHECK(install(mbs_sess, text, &result));
    CHECK(count_flows(mbs_sess) == OGS_MAX_NUM_OF_QER - 1 && mbs_sess->shared_qer != NULL);
    CHECK(flow_of_rule(mbs_sess, kept_rule) != NULL && flow_of_rule(mbs_sess, last_rule) == NULL);
    CHECK(ogs_list_count(&mbs_sess->pfcp.qer_list) == OGS_MAX_NUM_OF_QER);
    {
        cJSON *report = report_of(&result);
        cJSON *entry = report ? mbs_report(report, 0) : NULL;

        CHECK(entry && report_has_rule(entry, last_rule) && !report_has_rule(entry, kept_rule));
        CHECK(entry && json_text(entry, "failureCode") &&
                strcmp(json_text(entry, "failureCode"), "NF_RESOURCES_UNAVAILABLE") == 0);
        if (report) cJSON_Delete(report);
    }
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);

    /* no Session-AMBR: no shared QER, as many flows as QERs */
    mbs_sess = make_session(serv_info_2_text, area_1_text);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    mbs_sess->upf_n4mb_seid = 0;
    decision_of_rules(text, sizeof(text), OGS_MAX_NUM_OF_QER);
    CHECK(install(mbs_sess, text, &result));
    CHECK(count_flows(mbs_sess) == OGS_MAX_NUM_OF_QER && mbs_sess->shared_qer == NULL);
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);
}

/* Cases 0c7a829bf046, 527e179cef3b, 9363bf24a758, 623d7b70f149 and 2badcff2370c: a rule that cannot be installed is reported with
 * the status INACTIVE and the failure code in an MbsReport of the MbsErrorReport; the other rules of the decision are
 * installed. A rule that refers to a QoS Decision that is not there, a GBR rule without a guaranteed bit rate, and the
 * rules whose flows do not fit in the session are such rules.
 * TS 29.537 V19.4.0 clause 5.2.4.1: “if the installation of one or more new MBS PCC rule(s) (i.e. MBS PCC rule(s) which were not successfully installed previously) fails, the NF service consumer (MB-SMF) shall set the "mbsPccRuleStatus" attribute to the value "INACTIVE";”
 * TS 29.537 V19.4.0 clause 5.2.4.1: “the affected MBS PCC rule(s), if the reported failure is at MBS PCC rule level, within the "mbsPccRuleIds" attribute; and”
 * TS 29.537 V19.4.0 clause 5.2.4.1: “the failure reason, if available, within the "failureCode" attribute;” */
static void test_0c7a829bf046_623d7b70f149_a_rule_that_cannot_be_installed_is_reported_inactive(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    cJSON *report, *first;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{"
                "\"rule-ok\":{\"mbsPccRuleId\":\"rule-ok\",\"precedence\":1,\"refMbsQosDec\":[\"qos-ok\"]},"
                "\"rule-no-qos\":{\"mbsPccRuleId\":\"rule-no-qos\",\"precedence\":2,\"refMbsQosDec\":[\"qos-missing\"]},"
                "\"rule-no-gbr\":{\"mbsPccRuleId\":\"rule-no-gbr\",\"precedence\":3,\"refMbsQosDec\":[\"qos-no-gbr\"]}},"
                "\"mbsQosDecs\":{\"qos-ok\":{\"mbsQosId\":\"qos-ok\",\"5qi\":9},"
                "\"qos-no-gbr\":{\"mbsQosId\":\"qos-no-gbr\",\"5qi\":2}}}", &result));
    CHECK(result.decision_applied);
    /* the rule that is fine is installed */
    CHECK(count_flows(mbs_sess) == 1 && flow_of_rule(mbs_sess, "rule-ok") != NULL);
    CHECK(flow_of_rule(mbs_sess, "rule-no-qos") == NULL && flow_of_rule(mbs_sess, "rule-no-gbr") == NULL);

    report = report_of(&result);
    CHECK(report != NULL);
    if (report) {
        int i, n = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(report, "mbsReports"));
        bool decision_error = false, validation = false;

        CHECK(n == 2);
        for (i = 0; i < n; i++) {
            first = mbs_report(report, i);
            CHECK(json_text(first, "mbsPccRuleStatus") && strcmp(json_text(first, "mbsPccRuleStatus"), "INACTIVE") == 0);
            if (json_text(first, "failureCode") && strcmp(json_text(first, "failureCode"), "MBS_QOS_DECISION_ERROR") == 0)
                decision_error = report_has_rule(first, "rule-no-qos");
            if (json_text(first, "failureCode") && strcmp(json_text(first, "failureCode"), "MBS_QOS_VALIDATION_FAILURE") == 0)
                validation = report_has_rule(first, "rule-no-gbr");
            CHECK(!report_has_rule(first, "rule-ok"));
        }
        CHECK(decision_error && validation);
        cJSON_Delete(report);
    }
    smf_mbs_pcc_result_clear(&result);

    /* a decision that is installed without a failure has no report */
    CHECK(install(mbs_sess, "{\"mbsPccRules\":{\"rule-no-qos\":null}}", &result));
    CHECK(report_of(&result) == NULL);
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);
}

/* Case 2badcff2370c, 0c7a829bf046 and c275c359bd43: a rule that was installed and can no longer be enforced is reported with the
 * status INACTIVE, and the modification of an active rule that fails leaves the rule as it was, reported with the failure.
 * TS 29.537 V19.4.0 clause 5.2.4.1: "retain the targeted existing MBS PCC rule(s) active in their current version (i.e. without any modification), unless the failure reason also impacts the current version of these existing MBS PCC rule(s); and"
 * TS 29.537 V19.4.0 clause 5.2.4.1: "report the modification failure to the PCF" */
static void test_2badcff2370c_c275c359bd43_the_failed_modification_of_an_active_rule_keeps_it(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    smf_mbs_qos_flow_t *flow;
    cJSON *report;
    uint8_t qfi;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{\"rule-1\":{\"mbsPccRuleId\":\"rule-1\",\"refMbsQosDec\":[\"qos-1\"]}},"
                "\"mbsQosDecs\":{\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":9}}}", &result));
    smf_mbs_pcc_result_clear(&result);
    flow = flow_of_rule(mbs_sess, "rule-1");
    CHECK(flow != NULL);
    if (!flow) { smf_mbs_sess_release(mbs_sess); return; }
    qfi = flow->qfi;

    /* the modification refers to a QoS Decision that is not there */
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{\"rule-1\":{\"mbsPccRuleId\":\"rule-1\",\"refMbsQosDec\":[\"qos-gone\"]}}}", &result));
    CHECK(result.decision_applied && !result.flows_changed);
    flow = flow_of_rule(mbs_sess, "rule-1");
    CHECK(flow && flow->qfi == qfi && flow->five_qi == 9);
    report = report_of(&result);
    CHECK(report != NULL);
    if (report) {
        cJSON *entry = mbs_report(report, 0);

        CHECK(entry && report_has_rule(entry, "rule-1"));
        CHECK(entry && json_text(entry, "mbsPccRuleStatus") && strcmp(json_text(entry, "mbsPccRuleStatus"), "ACTIVE") == 0);
        CHECK(entry && json_text(entry, "failureCode") && strcmp(json_text(entry, "failureCode"), "MBS_QOS_DECISION_ERROR") == 0);
        cJSON_Delete(report);
    }
    smf_mbs_pcc_result_clear(&result);

    /* the flows of rules that the MB-SMF cannot keep at the MB-UPF are reported INACTIVE with a failure code */
    {
        OpenAPI_mbs_error_report_t *error_report =
            smf_mbs_pcc_report_rules(mbs_sess, OpenAPI_mbs_failure_code_RESOURCE_ALLOCATION_FAILURE);
        OpenAPI_mbs_report_t *entry;

        CHECK(error_report != NULL);
        if (error_report) {
            entry = error_report->mbs_reports->first->data;
            CHECK(entry->mbs_pcc_rule_status == OpenAPI_mbs_pcc_rule_status_INACTIVE);
            CHECK(entry->failure_code == OpenAPI_mbs_failure_code_RESOURCE_ALLOCATION_FAILURE);
            CHECK(entry->mbs_pcc_rule_ids && entry->mbs_pcc_rule_ids->first &&
                    strcmp(entry->mbs_pcc_rule_ids->first->data, "rule-1") == 0);
            OpenAPI_mbs_error_report_free(error_report);
        }
    }
    smf_mbs_sess_release(mbs_sess);
}

/* Case bc62c162de69: when a rule does not fit the session (too many flows) the flow is not set up and the rules are reported;
 * the flows that are there stay as they were.
 * TS 29.513 V19.7.0 clause 6.5.3: "When an MBS QoS flow is removed, the MB-SMF shall report to the PCF that the MBS PCC rule(s) bound to this MBS QoS flow are removed." */
static void test_bc62c162de69_the_rules_of_flows_that_cannot_be_kept_are_reported(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    cJSON *report;
    char text[8192], last_rule[16];

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    /* two flows more than the session has user plane rules for (OGS_MAX_NUM_OF_QER), one for each rule */
    decision_of_rules(text, sizeof(text), OGS_MAX_NUM_OF_QER + 2);
    snprintf(last_rule, sizeof(last_rule), "rule-%d", OGS_MAX_NUM_OF_QER + 2);

    /* at the creation of the session: the MB-UPF does not know the flows of the service information, which go first */
    mbs_sess->upf_n4mb_seid = 0;
    CHECK(install(mbs_sess, text, &result));
    CHECK(count_flows(mbs_sess) == OGS_MAX_NUM_OF_QER);
    CHECK(flow_of_rule(mbs_sess, "rule-1") != NULL && flow_of_rule(mbs_sess, last_rule) == NULL);
    report = report_of(&result);
    CHECK(report != NULL);
    if (report) {
        cJSON *entry = mbs_report(report, 0);

        CHECK(entry && report_has_rule(entry, last_rule) && !report_has_rule(entry, "rule-1"));
        CHECK(entry && json_text(entry, "mbsPccRuleStatus") && strcmp(json_text(entry, "mbsPccRuleStatus"), "INACTIVE") == 0);
        CHECK(entry && json_text(entry, "failureCode") &&
                strcmp(json_text(entry, "failureCode"), "NF_RESOURCES_UNAVAILABLE") == 0);
        cJSON_Delete(report);
    }
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);

    /* a session that the MB-UPF holds, with two flows: the rules of OGS_MAX_NUM_OF_QER - 1 flows would need the QERs of OGS_MAX_NUM_OF_QER + 1
     * at once, which one message does not hold, so the decision is made in two: the two flows go and the others come */
    mbs_sess = make_session(serv_info_2_text, area_1_text);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    decision_of_rules(text, sizeof(text), OGS_MAX_NUM_OF_QER - 1);
    snprintf(last_rule, sizeof(last_rule), "rule-%d", OGS_MAX_NUM_OF_QER - 1);
    CHECK(install(mbs_sess, text, &result));
    CHECK(result.has_flow_change_first && result.flow_change_first.num_removed == 2 && result.flow_change_first.num_added == 0);
    CHECK(result.flow_change.num_added == OGS_MAX_NUM_OF_QER - 1 && result.flow_change.num_removed == 0);
    CHECK(count_flows(mbs_sess) == OGS_MAX_NUM_OF_QER - 1 && flow_of_rule(mbs_sess, "rule-1") && flow_of_rule(mbs_sess, "rule-2") &&
            flow_of_rule(mbs_sess, last_rule));
    report = report_of(&result);
    CHECK(report == NULL);
    if (report)
        cJSON_Delete(report);
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);
}

/* Case df607e5111ab: the removal of a rule is done with the other rules of its decision, of which those that the PFCP session cannot hold
 * (OGS_MAX_NUM_OF_QER QERs, those of the rules with the lowest precedence are left out) are reported; the flows that stay keep their QFIs.
 * TS 29.537 V19.4.0 clause 5.2.4.1: “the removal of MBS PCC rule(s) shall not fail. The NF service consumer (MB-SMF) shall retain the MBS PCC rule(s) removal request and perform the related necessary actions/procedures in the network when it is possible.” */
static void test_df607e5111ab_the_removal_of_a_rule_is_done_with_the_rules_that_the_session_cannot_hold(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    smf_mbs_qos_flow_t *flow;
    uint8_t qfi_2 = 0, qfi_3 = 0;
    cJSON *report;
    char text[8192], rule_a[16], rule_b[16], rule_c[16];

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    /* the flows of all the rules but one that the session has QERs for, installed before the MB-UPF holds the session */
    mbs_sess->upf_n4mb_seid = 0;
    decision_of_rules(text, sizeof(text), OGS_MAX_NUM_OF_QER - 1);
    CHECK(install(mbs_sess, text, &result));
    smf_mbs_pcc_result_clear(&result);
    CHECK(count_flows(mbs_sess) == OGS_MAX_NUM_OF_QER - 1);
    flow = flow_of_rule(mbs_sess, "rule-2");
    CHECK(flow != NULL);
    qfi_2 = flow ? flow->qfi : 0;
    flow = flow_of_rule(mbs_sess, "rule-3");
    CHECK(flow != NULL);
    qfi_3 = flow ? flow->qfi : 0;
    CHECK(flow_of_rule(mbs_sess, "rule-1") != NULL && qfi_2 != qfi_3);
    mbs_sess->upf_n4mb_seid = 1;

    /* the removal of rule-1 with three rules of three flows more: the QERs of the PFCP session hold the flows of the rules that stay and of
     * two of the new ones, and the last of the new rules is the one that does not fit */
    snprintf(rule_a, sizeof(rule_a), "rule-%d", OGS_MAX_NUM_OF_QER);
    snprintf(rule_b, sizeof(rule_b), "rule-%d", OGS_MAX_NUM_OF_QER + 1);
    snprintf(rule_c, sizeof(rule_c), "rule-%d", OGS_MAX_NUM_OF_QER + 2);
    decision_of_rule_range(text, sizeof(text), OGS_MAX_NUM_OF_QER, OGS_MAX_NUM_OF_QER + 2, 1);
    CHECK(install(mbs_sess, text, &result));
    CHECK(result.decision_applied);
    CHECK(count_flows(mbs_sess) == OGS_MAX_NUM_OF_QER);
    CHECK(flow_of_rule(mbs_sess, "rule-1") == NULL);
    /* the flows of the two other rules are those that were there */
    flow = flow_of_rule(mbs_sess, "rule-2");
    CHECK(flow && flow->qfi == qfi_2);
    flow = flow_of_rule(mbs_sess, "rule-3");
    CHECK(flow && flow->qfi == qfi_3);
    CHECK(flow_of_rule(mbs_sess, rule_a) != NULL && flow_of_rule(mbs_sess, rule_b) != NULL && flow_of_rule(mbs_sess, rule_c) == NULL);
    CHECK(result.has_flow_change_first && result.flow_change_first.num_removed == 1 && result.flow_change_first.num_added == 0);
    CHECK(result.flow_change.num_removed == 0 && result.flow_change.num_added == 2);
    report = report_of(&result);
    CHECK(report != NULL);
    if (report) {
        cJSON *entry = mbs_report(report, 0);

        CHECK(entry && report_has_rule(entry, rule_c) && !report_has_rule(entry, rule_a) && !report_has_rule(entry, "rule-1"));
        CHECK(entry && json_text(entry, "failureCode") &&
                strcmp(json_text(entry, "failureCode"), "NF_RESOURCES_UNAVAILABLE") == 0);
        cJSON_Delete(report);
    }
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);
}

/* Case df607e5111ab: a change of the rules whose flows that go and flows that come do not fit one N4mb Session Modification Request
 * is made in two, in turn: the flows that go leave in the first, those that come are created in the second. Nothing fails and
 * nothing is reported.
 * TS 29.537 V19.4.0 clause 5.2.4.1: “the removal of MBS PCC rule(s) shall not fail. The NF service consumer (MB-SMF) shall retain the MBS PCC rule(s) removal request and perform the related necessary actions/procedures in the network when it is possible.” */
static void test_df607e5111ab_a_change_that_does_not_fit_one_message_is_made_in_two(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    smf_mbs_qos_flow_t *flow;
    uint8_t qfi_2 = 0, qfi_3 = 0;
    char text[8192], rule_a[16], rule_b[16];

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    /* the flows of all the rules but one that the session has QERs for, installed before the MB-UPF holds the session */
    mbs_sess->upf_n4mb_seid = 0;
    decision_of_rules(text, sizeof(text), OGS_MAX_NUM_OF_QER - 1);
    CHECK(install(mbs_sess, text, &result));
    smf_mbs_pcc_result_clear(&result);
    flow = flow_of_rule(mbs_sess, "rule-2");
    qfi_2 = flow ? flow->qfi : 0;
    flow = flow_of_rule(mbs_sess, "rule-3");
    qfi_3 = flow ? flow->qfi : 0;
    CHECK(count_flows(mbs_sess) == OGS_MAX_NUM_OF_QER - 1 && qfi_2 && qfi_3);
    mbs_sess->upf_n4mb_seid = 1;

    /* the removal of rule-1 with two rules more: the flows that stay come together with the one that goes and the two that come in
     * OGS_MAX_NUM_OF_QER + 1 QERs, and OGS_MAX_NUM_OF_QER QERs alone */
    snprintf(rule_a, sizeof(rule_a), "rule-%d", OGS_MAX_NUM_OF_QER);
    snprintf(rule_b, sizeof(rule_b), "rule-%d", OGS_MAX_NUM_OF_QER + 1);
    decision_of_rule_range(text, sizeof(text), OGS_MAX_NUM_OF_QER, OGS_MAX_NUM_OF_QER + 1, 1);
    CHECK(install(mbs_sess, text, &result));
    CHECK(result.decision_applied);
    CHECK(result.has_flow_change_first);
    CHECK(result.flow_change_first.num_removed == 1 && result.flow_change_first.num_added == 0);
    CHECK(result.flow_change.num_removed == 0 && result.flow_change.num_added == 2);
    CHECK(ogs_list_first(&result.failures) == NULL);
    CHECK(count_flows(mbs_sess) == OGS_MAX_NUM_OF_QER);
    CHECK(flow_of_rule(mbs_sess, "rule-1") == NULL);
    flow = flow_of_rule(mbs_sess, "rule-2");
    CHECK(flow && flow->qfi == qfi_2);
    flow = flow_of_rule(mbs_sess, "rule-3");
    CHECK(flow && flow->qfi == qfi_3);
    CHECK(flow_of_rule(mbs_sess, rule_a) != NULL && flow_of_rule(mbs_sess, rule_b) != NULL);
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);
}

/* Case df607e5111ab: the removal of all the rules returns the session to the flows of its MBS service information. When those flows
 * do not fit the PFCP session even alone, the removal is retained: the rules and their flows go, the flows of the service information
 * that fit are made after them in a second message, and the flows that do not are reported.
 * TS 29.537 V19.4.0 clause 5.2.4.1: “the removal of MBS PCC rule(s) shall not fail. The NF service consumer (MB-SMF) shall retain the MBS PCC rule(s) removal request and perform the related necessary actions/procedures in the network when it is possible.” */
static void test_df607e5111ab_the_removal_of_all_the_rules_is_retained_when_the_service_information_does_not_fit(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    cJSON *report;
    char text[8192], comps[8192], last_comp[16];
    int i, len = 0;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    mbs_sess->upf_n4mb_seid = 0;
    decision_of_rules(text, sizeof(text), OGS_MAX_NUM_OF_QER - 1);
    CHECK(install(mbs_sess, text, &result));
    smf_mbs_pcc_result_clear(&result);
    CHECK(count_flows(mbs_sess) == OGS_MAX_NUM_OF_QER - 1);
    mbs_sess->upf_n4mb_seid = 1;
    /* the service information that an AF gave meanwhile has a flow more than the QERs of the session: the 5QIs 5 to 9 and the ARP priority
     * levels differ, so that no two components have the same binding parameters */
    len += snprintf(comps + len, sizeof(comps) - len, "{\"mbsMediaComps\":{");
    for (i = 1; i <= OGS_MAX_NUM_OF_QER + 1; i++)
        len += snprintf(comps + len, sizeof(comps) - len,
                "%s\"%d\":{\"mbsMedCompNum\":%d,\"mbsQoSReq\":{\"5qi\":%d,\"arp\":{\"priorityLevel\":%d,\"preemptCap\":\"NOT_PREEMPT\","
                "\"preemptVuln\":\"NOT_PREEMPTABLE\"}}}", i > 1 ? "," : "", i, i, 5 + i % 5, 1 + i / 5);
    snprintf(comps + len, sizeof(comps) - len, "}}");
    ogs_free(mbs_sess->mbs_serv_info_json);
    mbs_sess->mbs_serv_info_json = ogs_strdup(comps);
    snprintf(last_comp, sizeof(last_comp), "%d", OGS_MAX_NUM_OF_QER + 1);

    CHECK(install(mbs_sess, "{\"mbsPccRules\":null}", &result));
    CHECK(result.decision_applied);
    CHECK(!smf_mbs_pcc_active(mbs_sess));
    CHECK(result.has_flow_change_first && result.flow_change_first.num_removed == OGS_MAX_NUM_OF_QER - 1 &&
            result.flow_change_first.num_added == 0);
    CHECK(result.flow_change.num_added == OGS_MAX_NUM_OF_QER && result.flow_change.num_removed == 0);
    CHECK(count_flows(mbs_sess) == OGS_MAX_NUM_OF_QER);
    CHECK(flow_of(mbs_sess, "1") && flow_of(mbs_sess, "2") && flow_of(mbs_sess, "3") && flow_of(mbs_sess, "4") &&
            !flow_of(mbs_sess, last_comp));
    report = report_of(&result);
    CHECK(report != NULL);
    if (report) {
        cJSON *entry = mbs_report(report, 0);

        CHECK(entry && json_text(entry, "failureCode") &&
                strcmp(json_text(entry, "failureCode"), "NF_RESOURCES_UNAVAILABLE") == 0);
        cJSON_Delete(report);
    }
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);
}

/* Cases 0c7a829bf046 and 9363bf24a758: a failure of the decision as a whole is reported without rules: the MbsReport has the failure
 * code only. Several reports that wait are sent together.
 * TS 29.537 V19.4.0 clause 5.2.4.1: “In order to do so, the NF service consumer (MB-SMF) shall trigger the MBS Policy Association Update procedure defined in clause 5.2.2.3.2 and include within the "mbsErrorReport" attribute of the MbsPolicyCtxtDataUpdate data structure the necessary information on the failure(s) that occurred within one or more MBS Report instance(s), each one of them encoded using the MbsReport data structure that shall include:” */
static void test_0c7a829bf046_9363bf24a758_a_failure_of_the_decision_has_a_report_without_rules(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    cJSON *report;
    cJSON *queued;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(install(mbs_sess, "{\"authMbsSessAmbr\":\"5 mbps\"}", &result));
    report = report_of(&result);
    CHECK(report != NULL);
    if (report) {
        cJSON *entry = mbs_report(report, 0);

        CHECK(entry && !cJSON_GetObjectItemCaseSensitive(entry, "mbsPccRuleIds"));
        CHECK(entry && !cJSON_GetObjectItemCaseSensitive(entry, "mbsPccRuleStatus"));
        CHECK(entry && json_text(entry, "failureCode") &&
                strcmp(json_text(entry, "failureCode"), "MBS_POLICY_PARAM_ERROR") == 0);
        cJSON_Delete(report);
    }
    smf_mbs_pcc_result_clear(&result);

    /* the reports that wait go in one error report */
    smf_mbs_pcf_report_queue(mbs_sess, smf_mbs_pcc_report_rules(mbs_sess, OpenAPI_mbs_failure_code_NF_MALFUNCTION));
    CHECK(mbs_sess->pcf_report_json == NULL);   /* there are no rules bound: nothing to report */
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{\"rule-1\":{\"mbsPccRuleId\":\"rule-1\",\"refMbsQosDec\":[\"qos-1\"]}},"
                "\"mbsQosDecs\":{\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":9}}}", &result));
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_pcf_report_queue(mbs_sess, smf_mbs_pcc_report_rules(mbs_sess, OpenAPI_mbs_failure_code_NF_MALFUNCTION));
    smf_mbs_pcf_report_queue(mbs_sess, smf_mbs_pcc_report_rules(mbs_sess, OpenAPI_mbs_failure_code_RESOURCE_ALLOCATION_FAILURE));
    queued = mbs_sess->pcf_report_json ? cJSON_Parse(mbs_sess->pcf_report_json) : NULL;
    CHECK(queued != NULL);
    if (queued) {
        CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(queued, "mbsReports")) == 2);
        cJSON_Delete(queued);
    }
    smf_mbs_sess_release(mbs_sess);
}

/* Case 9d2b69e5b349: the MB-SMF keeps the Policy Control Request Triggers that the PCF provides, and
 * reports the trigger when the PCF armed it (or when the PCF gave no list).
 * TS 29.537 V19.4.0 clause 5.2.2.3.2: “the MBS Policy Control Request Triggers that are met, within the "mbsPcrts" attribute” */
static void test_9d2b69e5b349_7350a8b8bac5_856907465d78_the_triggers_of_the_pcf_are_kept(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    /* no list: the trigger is reported */
    CHECK(smf_mbs_pcc_trigger_armed(mbs_sess, OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE));
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{\"rule-1\":{\"mbsPccRuleId\":\"rule-1\",\"refMbsQosDec\":[\"qos-1\"]}},"
                "\"mbsQosDecs\":{\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":9}},\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}",
                &result));
    smf_mbs_pcc_result_clear(&result);
    CHECK(smf_mbs_pcc_trigger_armed(mbs_sess, OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE));
    smf_mbs_sess_release(mbs_sess);
}


/* The Maximum Bitrate and Guaranteed Bitrate IEs of the Update QER of the QER qer_id in the N4mb Session Modification Request
 * of the flow change: 1 when the QER has an Update QER, with the length of each IE (-1 when it is not there). */
static int update_qer_rates(smf_mbs_sess_t *mbs_sess, const smf_mbs_flow_change_t *change, uint32_t qer_id, int *mbr_len,
        int *gbr_len)
{
    ogs_pfcp_message_t *msg = build_and_parse_modification(mbs_sess, change);
    ogs_pfcp_session_modification_request_t *req;
    int i;

    if (!msg)
        return 0;
    req = &msg->pfcp_session_modification_request;
    for (i = 0; i < OGS_MAX_NUM_OF_QER && req->update_qer[i].presence; i++) {
        if (req->update_qer[i].qer_id.u32 != qer_id)
            continue;
        *mbr_len = req->update_qer[i].maximum_bitrate.presence ? (int)req->update_qer[i].maximum_bitrate.len : -1;
        *gbr_len = req->update_qer[i].guaranteed_bitrate.presence ? (int)req->update_qer[i].guaranteed_bitrate.len : -1;
        return 1;
    }
    return 0;
}

/* Cases 749facc3dbd3 and 5f87373b3f91: a rate that the update of the MBS service information takes away is taken from the
 * QER of the MB-UPF with an IE of null length; the rate that stays keeps its value in the Update QER.
 * TS 29.244 V19.6.0 clause 5.6.3: “updating the Rule including the IEs to be removed with a null length” */
static void test_749facc3dbd3_5f87373b3f91_a_removed_rate_is_removed_with_a_null_length(void)
{
    static const char *const gbr_and_non_gbr =
        "{\"mbsSessionAmbr\":\"1 Mbps\",\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":4,"
        "\"guarBitRate\":\"2 Mbps\",\"maxBitRate\":\"4.5 Mbps\"}},"
        "\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":9}}}}";
    smf_mbs_sess_t *mbs_sess = make_session(gbr_and_non_gbr, area_1_text);
    smf_mbs_update_t update;
    const char *detail = NULL;
    ogs_pfcp_pdr_t *gbr_pdr, *non_gbr_pdr;      /* the rules stay with a flow that stays; the flow structures do not */
    int mbr_len = 0, gbr_len = 0;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(flow_of(mbs_sess, "1") && flow_of(mbs_sess, "1")->pdr && flow_of(mbs_sess, "1")->pdr->qer);
    CHECK(flow_of(mbs_sess, "2") && flow_of(mbs_sess, "2")->pdr && flow_of(mbs_sess, "2")->pdr->qer);
    if (!flow_of(mbs_sess, "1") || !flow_of(mbs_sess, "2")) { smf_mbs_sess_release(mbs_sess); return; }
    gbr_pdr = flow_of(mbs_sess, "1")->pdr;
    non_gbr_pdr = flow_of(mbs_sess, "2")->pdr;
    CHECK(gbr_pdr->qer->mbr.downlink == 4500000 && gbr_pdr->qer->gbr.downlink == 2000000);
    CHECK(non_gbr_pdr->qer->mbr.downlink == 1000000);

    /* the Session-AMBR goes: the Maximum Bitrate of the QER of the non-GBR flow is taken away, and nothing else */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation__remove, "/mbsServInfo/mbsSessionAmbr", NULL) ==
            SMF_MBS_UPDATE_OK);
    CHECK(update.flow_change.num_updated == 1 && update.flow_change.updated[0] == non_gbr_pdr);
    CHECK(update.flow_change.updated_mbr_removed[0] && !update.flow_change.updated_gbr_removed[0]);
    CHECK(non_gbr_pdr->qer->mbr.downlink == 0);
    CHECK(update_qer_rates(mbs_sess, &update.flow_change, non_gbr_pdr->qer->id, &mbr_len, &gbr_len));
    CHECK(mbr_len == 0);        /* the IE is there, with no value */
    CHECK(gbr_len == -1);

    /* the GBR flow becomes a non-GBR one: both of its rates go, the Maximum Bitrate and the Guaranteed Bitrate */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace,
            "/mbsServInfo/mbsMediaComps/1/mbsQoSReq", "{\"5qi\":8}") == SMF_MBS_UPDATE_OK);
    CHECK(update.flow_change.num_updated == 1 && update.flow_change.updated[0] == gbr_pdr);
    CHECK(update.flow_change.updated_mbr_removed[0] && update.flow_change.updated_gbr_removed[0]);
    CHECK(update_qer_rates(mbs_sess, &update.flow_change, gbr_pdr->qer->id, &mbr_len, &gbr_len));
    CHECK(mbr_len == 0 && gbr_len == 0);
    smf_mbs_sess_release(mbs_sess);
}

/* Case 349aee201a6f and e3d51cf39a5b: the Priority Level, the Averaging Window of a GBR flow and the Maximum Data Burst Volume
 * of the QoS Decision override those of the 5QI in the descriptor that the NG-RAN is given, and they are binding parameters.
 * TS 38.413 V19.4.0 clause 9.3.1.28: "Averaging Window is specified in TS 23.501 [9]. When included, it overrides standardized or pre-configured value." */
static void test_349aee201a6f_e3d51cf39a5b_the_qos_decision_overrides_the_values_of_the_5qi(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    smf_mbs_qos_flow_t *flow;
    NGAP_MBS_QoSFlowsToBeSetupItem_t *item;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{\"rule-1\":{\"mbsPccRuleId\":\"rule-1\",\"refMbsQosDec\":[\"qos-1\"]}},"
                "\"mbsQosDecs\":{\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":82,\"gbrDl\":\"1 Mbps\",\"priorityLevel\":20,"
                "\"averWindow\":1500,\"mbsMaxDataBurstVol\":200}}}", &result));
    CHECK(ogs_list_first(&result.failures) == NULL);
    flow = flow_of_rule(mbs_sess, "rule-1");
    CHECK(flow && flow->gbr && flow->has_priority_level && flow->priority_level == 20);
    CHECK(flow && flow->has_aver_window && flow->aver_window == 1500);
    CHECK(flow && flow->has_max_data_burst_vol && flow->max_data_burst_vol == 200);
    item = flow ? ngap_flow_item(mbs_sess, flow->qfi) : NULL;
    CHECK(item != NULL);
    if (item) {
        NGAP_NonDynamic5QIDescriptor_t *descriptor =
            item->mBSqosFlowLevelQosParameters->qosCharacteristics->choice.nonDynamic5QI;

        CHECK(descriptor->fiveQI == 82);
        CHECK(descriptor->priorityLevelQos && *descriptor->priorityLevelQos == 20);
        CHECK(descriptor->averagingWindow && *descriptor->averagingWindow == 1500);
        CHECK(descriptor->maximumDataBurstVolume && *descriptor->maximumDataBurstVolume == 200);
    }
    smf_mbs_pcc_result_clear(&result);

    /* another Averaging Window is a change of the QoS of the flow, not another flow */
    CHECK(install(mbs_sess,
                "{\"mbsQosDecs\":{\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":82,\"gbrDl\":\"1 Mbps\",\"priorityLevel\":20,"
                "\"averWindow\":1000,\"mbsMaxDataBurstVol\":200}}}", &result));
    CHECK(result.flow_change.qos_changed && !result.flow_change.num_added && !result.flow_change.num_removed);
    flow = flow_of_rule(mbs_sess, "rule-1");
    CHECK(flow && flow->aver_window == 1000);
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);
}

/* Case 85587a880cd0: a dynamically assigned 5QI is described to the NG-RAN with its MBS QoS
 * Characteristics, in a dynamic 5QI descriptor; without the characteristics the rule is not installed.
 * TS 38.413 V19.4.0 clause 9.3.1.18: "This IE indicates the QoS Characteristics for a Non-standardised or not pre-configured 5QI for downlink and uplink." */
static void test_85587a880cd0_a_dynamic_5qi_has_a_dynamic_descriptor(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    smf_mbs_qos_flow_t *flow;
    NGAP_MBS_QoSFlowsToBeSetupItem_t *item;
    cJSON *report;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{\"rule-1\":{\"mbsPccRuleId\":\"rule-1\",\"refMbsQosDec\":[\"qos-1\"]}},"
                "\"mbsQosDecs\":{\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":130}},"
                "\"mbsQosChars\":{\"130\":{\"5qi\":130,\"priorityLevel\":25,\"resourceType\":\"NON_GBR\","
                "\"packetDelayBudget\":100,\"packetErrorRate\":\"1E-3\",\"mbsMaxDataBurstVol\":150}}}", &result));
    CHECK(ogs_list_first(&result.failures) == NULL);
    flow = flow_of_rule(mbs_sess, "rule-1");
    CHECK(flow && flow->dynamic_5qi && !flow->gbr && flow->five_qi == 130);
    item = flow ? ngap_flow_item(mbs_sess, flow->qfi) : NULL;
    CHECK(item != NULL);
    if (item) {
        NGAP_QosCharacteristics_t *characteristics = item->mBSqosFlowLevelQosParameters->qosCharacteristics;

        CHECK(characteristics->present == NGAP_QosCharacteristics_PR_dynamic5QI);
        if (characteristics->present == NGAP_QosCharacteristics_PR_dynamic5QI) {
            NGAP_Dynamic5QIDescriptor_t *descriptor = characteristics->choice.dynamic5QI;

            CHECK(descriptor->priorityLevelQos == 25);
            CHECK(descriptor->packetDelayBudget == 200);       /* units of 0.5 ms */
            CHECK(descriptor->packetErrorRate->pERScalar == 1 && descriptor->packetErrorRate->pERExponent == 3);
            CHECK(descriptor->fiveQI && *descriptor->fiveQI == 130);
            CHECK(!descriptor->delayCritical && !descriptor->averagingWindow);
        }
    }
    smf_mbs_pcc_result_clear(&result);

    /* a dynamically assigned 5QI of a GBR flow: delay critical, the Averaging Window (2000 ms without a value) */
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{\"rule-1\":{\"mbsPccRuleId\":\"rule-1\",\"refMbsQosDec\":[\"qos-2\"]}},"
                "\"mbsQosDecs\":{\"qos-2\":{\"mbsQosId\":\"qos-2\",\"5qi\":131,\"gbrDl\":\"1 Mbps\",\"mbsMaxDataBurstVol\":300}},"
                "\"mbsQosChars\":{\"131\":{\"5qi\":131,\"priorityLevel\":10,\"resourceType\":\"CRITICAL_GBR\","
                "\"packetDelayBudget\":10,\"packetErrorRate\":\"1E-5\",\"mbsMaxDataBurstVol\":400}}}", &result));
    CHECK(ogs_list_first(&result.failures) == NULL);
    flow = flow_of_rule(mbs_sess, "rule-1");
    CHECK(flow && flow->dynamic_5qi && flow->gbr && flow->delay_critical && flow->gfbr == 1000000);
    item = flow ? ngap_flow_item(mbs_sess, flow->qfi) : NULL;
    CHECK(item && item->mBSqosFlowLevelQosParameters->gBR_QosInformation);
    if (item && item->mBSqosFlowLevelQosParameters->qosCharacteristics->present == NGAP_QosCharacteristics_PR_dynamic5QI) {
        NGAP_Dynamic5QIDescriptor_t *descriptor =
            item->mBSqosFlowLevelQosParameters->qosCharacteristics->choice.dynamic5QI;

        CHECK(descriptor->delayCritical && *descriptor->delayCritical == NGAP_DelayCritical_delay_critical);
        CHECK(descriptor->averagingWindow && *descriptor->averagingWindow == 2000);
        CHECK(descriptor->maximumDataBurstVolume && *descriptor->maximumDataBurstVolume == 300);
    }
    smf_mbs_pcc_result_clear(&result);

    /* a dynamically assigned 5QI without its characteristics: the rule is not installed and reported */
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{\"rule-2\":{\"mbsPccRuleId\":\"rule-2\",\"refMbsQosDec\":[\"qos-3\"]}},"
                "\"mbsQosDecs\":{\"qos-3\":{\"mbsQosId\":\"qos-3\",\"5qi\":140}}}", &result));
    CHECK(flow_of_rule(mbs_sess, "rule-2") == NULL);
    report = report_of(&result);
    CHECK(report && report_has_rule(mbs_report(report, 0), "rule-2"));
    if (report)
        cJSON_Delete(report);
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);
}

/* --- charging: the CHF of the tests builds and parses the requests, never sends them --- */

static struct {
    int sends;
    cJSON *body;
} chf_test;

static bool chf_test_sender(smf_mbs_sess_t *mbs_sess, smf_mbs_chf_op_e op,
        ogs_sbi_request_t *(*build)(smf_mbs_sess_t *mbs_sess, void *data), void *data)
{
    ogs_sbi_request_t *request = build(mbs_sess, data);

    if (!request)
        return false;
    chf_test.sends++;
    if (chf_test.body)
        cJSON_Delete(chf_test.body);
    chf_test.body = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    ogs_sbi_request_free(request);
    return true;
}

static void chf_test_continue(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream)
{
}

/* The charging session of the MBS session is open at the CHF: the Initial is answered with 201 */
static void chf_test_open(smf_mbs_sess_t *mbs_sess)
{
    ogs_sbi_message_t msg;
    cJSON *json;
    bool go_on = false;

    CHECK(smf_mbs_chf_create_send(mbs_sess, NULL, &go_on) && go_on);
    memset(&msg, 0, sizeof(msg));
    msg.res_status = 201;
    msg.http.location = (char *)"http://chf.example:7790/nchf-convergedcharging/v3/chargingdata/42";
    json = cJSON_Parse("{\"invocationTimeStamp\":\"2026-12-01T10:00:00Z\",\"invocationSequenceNumber\":1}");
    msg.ChargingDataResponse = OpenAPI_charging_data_response_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(msg.ChargingDataResponse != NULL);
    smf_mbs_chf_handle_response(mbs_sess, (int)SMF_MBS_CHF_OP_CREATE, &msg);
    if (msg.ChargingDataResponse)
        OpenAPI_charging_data_response_free(msg.ChargingDataResponse);
}

/* The Termination of the session as JSON, after the usage of 5 octets and the end of a connection */
static cJSON *chf_test_container_after_usage(smf_mbs_sess_t *mbs_sess, cJSON **usage)
{
    cJSON *mu;

    smf_mbs_chf_take_volume(mbs_sess, 5);
    smf_mbs_chf_connection_event(mbs_sess, true, "{\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"000001\"},"
            "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}", false);
    CHECK(smf_mbs_chf_release_send(mbs_sess));
    mu = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(chf_test.body, "multipleUnitUsage"), 0);
    if (usage)
        *usage = mu;
    return cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(mu, "usedUnitContainer"), 0);
}

/* Case b617669286cc: the rating group and the metering method of the MBS charging data of the decision are those of the
 * charging of the session; without them the configured rating group and the pre-configured metering method apply.
 * TS 29.537 V19.4.0 clause 6.1.6.2.13: "Contains the identifier of the applicable rating group."
 * TS 29.537 V19.4.0 clause 6.1.6.2.13: "If the attribute is not present, then the metering method pre-configured at the MB-SMF shall be applicable as a default metering method." */
static void test_b617669286cc_the_decision_gives_the_rating_group_and_the_metering_method(void)
{
    smf_mbs_sess_t *mbs_sess;
    smf_mbs_pcc_result_t result;
    cJSON *usage = NULL, *container;
    OpenAPI_metering_method_e method;
    uint32_t rating_group = 0;

    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "TERMINATE"));
    CHECK(smf_mbs_charging_set_metering_method(NULL));
    smf_mbs_chf_set_sender(chf_test_sender);
    smf_mbs_chf_set_continue(chf_test_continue);

    /* a decision whose charging data has both: the usage is counted for rating group 99 and only its volume is metered */
    mbs_sess = make_session(serv_info_2_text, area_1_text);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{\"rule-1\":{\"mbsPccRuleId\":\"rule-1\",\"refMbsQosDec\":[\"qos-1\"],"
                "\"refMbsChgData\":[\"chg-1\"]}},"
                "\"mbsQosDecs\":{\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":9}},"
                "\"mbsChargingData\":{\"chg-1\":{\"mbsChgId\":\"chg-1\",\"mbsRatingGrp\":99,"
                "\"meteringMethod\":\"VOLUME\"}}}", &result));
    smf_mbs_pcc_result_clear(&result);
    CHECK(smf_mbs_pcc_charging(mbs_sess, &rating_group, &method) && rating_group == 99 &&
            method == OpenAPI_metering_method_VOLUME);
    CHECK(smf_mbs_charging_metering_method(mbs_sess) == OpenAPI_metering_method_VOLUME);
    chf_test_open(mbs_sess);
    container = chf_test_container_after_usage(mbs_sess, &usage);
    CHECK(usage && cJSON_GetObjectItemCaseSensitive(usage, "ratingGroup") &&
            cJSON_GetObjectItemCaseSensitive(usage, "ratingGroup")->valueint == 99);
    CHECK(container && cJSON_GetObjectItemCaseSensitive(container, "downlinkVolume") != NULL);
    CHECK(container && cJSON_GetObjectItemCaseSensitive(container, "time") == NULL);
    smf_mbs_sess_release(mbs_sess);

    /* the charging data without a metering method: the configured one, here DURATION, meters the time only */
    CHECK(smf_mbs_charging_set_metering_method("DURATION"));
    mbs_sess = make_session(serv_info_2_text, area_1_text);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{\"rule-1\":{\"mbsPccRuleId\":\"rule-1\",\"refMbsQosDec\":[\"qos-1\"],"
                "\"refMbsChgData\":[\"chg-1\"]}},"
                "\"mbsQosDecs\":{\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":9}},"
                "\"mbsChargingData\":{\"chg-1\":{\"mbsChgId\":\"chg-1\",\"mbsRatingGrp\":99}}}", &result));
    smf_mbs_pcc_result_clear(&result);
    CHECK(smf_mbs_charging_metering_method(mbs_sess) == OpenAPI_metering_method_DURATION);
    chf_test_open(mbs_sess);
    container = chf_test_container_after_usage(mbs_sess, &usage);
    CHECK(container && cJSON_GetObjectItemCaseSensitive(container, "time") != NULL);
    CHECK(container && cJSON_GetObjectItemCaseSensitive(container, "downlinkVolume") == NULL);
    smf_mbs_sess_release(mbs_sess);

    /* no decision: the rating group of the configuration, the default method that keeps the time and the volume */
    CHECK(smf_mbs_charging_set_metering_method(NULL));
    mbs_sess = make_session(serv_info_2_text, area_1_text);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(smf_mbs_charging_metering_method(mbs_sess) == OpenAPI_metering_method_DURATION_VOLUME);
    chf_test_open(mbs_sess);
    container = chf_test_container_after_usage(mbs_sess, &usage);
    CHECK(usage && cJSON_GetObjectItemCaseSensitive(usage, "ratingGroup") &&
            cJSON_GetObjectItemCaseSensitive(usage, "ratingGroup")->valueint == 7);
    CHECK(container && cJSON_GetObjectItemCaseSensitive(container, "time") != NULL);
    CHECK(container && cJSON_GetObjectItemCaseSensitive(container, "downlinkVolume") != NULL);
    smf_mbs_sess_release(mbs_sess);
    CHECK(!smf_mbs_charging_set_metering_method("MONTHLY"));
    smf_mbs_chf_set_sender(NULL);
}

/* A rating group is a Uint32, so the upper half of its values is taken from the decision and given to the CHF as it is.
 * TS 29.571 V19.8.0 clause 5.8.2: “Identifier of a Rating Group” */
static void test_rating_group_above_2147483647_goes_to_the_chf(void)
{
    smf_mbs_sess_t *mbs_sess;
    smf_mbs_pcc_result_t result;
    cJSON *usage = NULL, *container;
    OpenAPI_metering_method_e method;
    uint32_t rating_group = 0;

    CHECK(smf_mbs_chf_configure("nrf", NULL, "4294967295", "TERMINATE"));
    CHECK(smf_mbs_charging_set_metering_method(NULL));
    smf_mbs_chf_set_sender(chf_test_sender);
    smf_mbs_chf_set_continue(chf_test_continue);

    mbs_sess = make_session(serv_info_2_text, area_1_text);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{\"rule-1\":{\"mbsPccRuleId\":\"rule-1\",\"refMbsQosDec\":[\"qos-1\"],"
                "\"refMbsChgData\":[\"chg-1\"]}},"
                "\"mbsQosDecs\":{\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":9}},"
                "\"mbsChargingData\":{\"chg-1\":{\"mbsChgId\":\"chg-1\",\"mbsRatingGrp\":4294967295,"
                "\"meteringMethod\":\"VOLUME\"}}}", &result));
    smf_mbs_pcc_result_clear(&result);
    CHECK(smf_mbs_pcc_charging(mbs_sess, &rating_group, &method) && rating_group == 4294967295U);
    chf_test_open(mbs_sess);
    container = chf_test_container_after_usage(mbs_sess, &usage);
    CHECK(container != NULL);
    CHECK(usage && cJSON_GetObjectItemCaseSensitive(usage, "ratingGroup") &&
            (uint64_t)cJSON_GetObjectItemCaseSensitive(usage, "ratingGroup")->valuedouble == 4294967295ULL);
    smf_mbs_sess_release(mbs_sess);

    /* the configured rating group takes the same values */
    mbs_sess = make_session(serv_info_2_text, area_1_text);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    chf_test_open(mbs_sess);
    container = chf_test_container_after_usage(mbs_sess, &usage);
    CHECK(container != NULL);
    CHECK(usage && cJSON_GetObjectItemCaseSensitive(usage, "ratingGroup") &&
            (uint64_t)cJSON_GetObjectItemCaseSensitive(usage, "ratingGroup")->valuedouble == 4294967295ULL);
    smf_mbs_sess_release(mbs_sess);
    CHECK(!smf_mbs_chf_configure("nrf", NULL, "4294967296", "TERMINATE"));
    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "TERMINATE"));
}

/* Case 0c7a829bf046: the reports that wait for the PCF go in one request, the Update of the Association, and the answer to it
 * is the 200 of the Update.
 * TS 29.537 V19.4.0 clause 5.2.4.1: “In order to do so, the NF service consumer (MB-SMF) shall trigger the MBS Policy Association Update procedure defined in clause 5.2.2.3.2 and include within the "mbsErrorReport" attribute of the MbsPolicyCtxtDataUpdate data structure the necessary information on the failure(s) that occurred within one or more MBS Report instance(s), each one of them encoded using the MbsReport data structure that shall include:” */
static void test_0c7a829bf046_the_reports_that_wait_go_in_one_request(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_pcc_result_t result;
    smf_mbs_pcf_answer_t answer;
    cJSON *queued;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    /* a rule that cannot be installed, then a decision that fails as a whole: two reports wait */
    CHECK(install(mbs_sess,
                "{\"mbsPccRules\":{\"rule-1\":{\"mbsPccRuleId\":\"rule-1\",\"refMbsQosDec\":[\"qos-9\"]}},"
                "\"mbsQosDecs\":{}}", &result));
    smf_mbs_pcf_report_queue(mbs_sess, smf_mbs_pcc_build_error_report(&result));
    smf_mbs_pcc_result_clear(&result);
    CHECK(mbs_sess->pcf_report_json != NULL);
    queued = mbs_sess->pcf_report_json ? cJSON_Parse(mbs_sess->pcf_report_json) : NULL;
    CHECK(queued && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(queued, "mbsReports")) == 1);
    if (queued)
        cJSON_Delete(queued);

    CHECK(!install(mbs_sess, "{\"mbsPccRules\":{\"rule-2\":{\"mbsPccRuleId\":\"rule-2\"}}}", &result) ||
            ogs_list_first(&result.failures) != NULL);
    smf_mbs_pcf_report_queue(mbs_sess, smf_mbs_pcc_build_error_report(&result));
    smf_mbs_pcc_result_clear(&result);
    queued = mbs_sess->pcf_report_json ? cJSON_Parse(mbs_sess->pcf_report_json) : NULL;
    CHECK(queued && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(queued, "mbsReports")) == 2);
    if (queued)
        cJSON_Delete(queued);

    /* the flush needs a policy association: without one the reports wait */
    smf_mbs_pcf_report_flush(mbs_sess);
    CHECK(mbs_sess->pcf_report_json != NULL && mbs_sess->pcf_report_sent == NULL);

    /* the answer to the report is the 200 of the Update */
    smf_mbs_pcf_classify(SMF_MBS_PCF_OP_REPORT, 200, NULL, SMF_MBS_PCF_FAILURE_ACTION_REJECT, &answer);
    CHECK(answer.outcome == SMF_MBS_PCF_OUTCOME_OK);
    smf_mbs_pcf_classify(SMF_MBS_PCF_OP_REPORT, 204, NULL, SMF_MBS_PCF_FAILURE_ACTION_REJECT, &answer);
    CHECK(answer.outcome != SMF_MBS_PCF_OUTCOME_OK);
    smf_mbs_sess_release(mbs_sess);
}

/* Case c1aab1425090: a media component that names a QoS reference only has its QoS from the MBS Policy Decision of the PCF, which
 * resolves the reference; where no decision resolves it the reference is invalid.
 * TS 29.532 V19.3.0 clause 6.2.7.3: "The HTTP request is rejected because the provided MBS Service Information is invalid (e.g. invalid QoS reference), incorrect or insufficient to perform MBS policy authorization." */
static void test_c1aab1425090_a_qos_reference_is_resolved_by_the_decision_or_invalid(void)
{
    static const char *const ref_info =
        "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,"
        "\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 224.0.0.1 5004\"],\"qosRef\":\"ref1\"}}}";
    static const char *const ref_decision =
        "{\"mbsPccRules\":{\"rule-1\":{\"mbsPccRuleId\":\"rule-1\",\"refMbsQosDec\":[\"qos-1\"]}},"
        "\"mbsQosDecs\":{\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":7,\"arp\":{\"priorityLevel\":4,"
        "\"preemptCap\":\"NOT_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}}}}";
    smf_mbs_sess_t *mbs_sess = make_session(ref_info, area_1_text);
    smf_mbs_pcc_result_t result;
    smf_mbs_qos_flow_t *flow;
    OpenAPI_mbs_service_info_t *info;
    cJSON *json;
    const char *detail = NULL;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    /* the reference alone gives no QoS: the session has the flow of the default, and no decision resolves it */
    CHECK(count_flows(mbs_sess) == 1 && flow_of(mbs_sess, "1") == NULL);
    CHECK(smf_mbs_pcf_qos_reference_unresolved(mbs_sess));
    /* the decision of the PCF gives the QoS of the component: its 5QI and ARP are those of the flow */
    CHECK(install(mbs_sess, ref_decision, &result));
    flow = flow_of_rule(mbs_sess, "rule-1");
    CHECK(flow != NULL && count_flows(mbs_sess) == 1);
    CHECK(flow && flow->five_qi == 7 && flow->arp_present && flow->arp_priority_level == 4);
    CHECK(!smf_mbs_pcf_qos_reference_unresolved(mbs_sess));
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_sess_release(mbs_sess);

    /* a component with a 5QI of its own, or a media information, does not need the reference resolved */
    mbs_sess = make_session(serv_info_2_text, area_1_text);
    CHECK(mbs_sess != NULL);
    if (mbs_sess) {
        CHECK(!smf_mbs_pcf_qos_reference_unresolved(mbs_sess));
        smf_mbs_sess_release(mbs_sess);
    }

    /* without MBS policy control the service information with only a reference is rejected, with it the PCF decides */
    json = cJSON_Parse(ref_info);
    info = OpenAPI_mbs_service_info_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(info != NULL);
    if (!info) return;
    CHECK(smf_mbs_policy_control_configure("false", NULL));
    CHECK(!smf_nmbsmf_mbs_service_info_is_valid(info, &detail));
    CHECK(detail && strstr(detail, "qosRef") != NULL);
    CHECK(smf_mbs_policy_control_configure("true", "reject"));
    CHECK(smf_nmbsmf_mbs_service_info_is_valid(info, &detail));
    CHECK(smf_mbs_policy_control_configure("false", NULL));
    OpenAPI_mbs_service_info_free(info);
}


/* --- the optional attributes of the MBS Session Charging Information and of the usage that the CHF can use --- */

#define CHF_RAN1 "{\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"000001\"},\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}"
#define CHF_RAN2 "{\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"000002\"},\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}"
#define CHF_AMF_ID "0b9d3a4e-5f6c-4a7b-8c9d-0e1f2a3b4c5d"
#define CHF_UPF_ID "7c1e2f30-4a5b-4c6d-9e7f-8091a2b3c4d5"

static cJSON *jobj(cJSON *object, const char *key)
{
    return object ? cJSON_GetObjectItemCaseSensitive(object, key) : NULL;
}

/* The charging session of the MBS session is open, and the CHF supports 5MBS_CH: the later requests carry the MBS Session
 * Charging Information */
static void chf_ie_open(smf_mbs_sess_t *mbs_sess)
{
    ogs_sbi_message_t msg;
    cJSON *json;
    bool go_on = false;

    CHECK(smf_mbs_chf_create_send(mbs_sess, NULL, &go_on) && go_on);
    memset(&msg, 0, sizeof(msg));
    msg.res_status = 201;
    msg.http.location = (char *)"http://chf.example:7790/nchf-convergedcharging/v3/chargingdata/42";
    json = cJSON_Parse("{\"invocationTimeStamp\":\"2026-12-01T10:00:00Z\",\"invocationSequenceNumber\":1,"
            "\"supportedFeatures\":\"400000\"}");
    msg.ChargingDataResponse = OpenAPI_charging_data_response_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(msg.ChargingDataResponse != NULL);
    smf_mbs_chf_handle_response(mbs_sess, (int)SMF_MBS_CHF_OP_CREATE, &msg);
    if (msg.ChargingDataResponse)
        OpenAPI_charging_data_response_free(msg.ChargingDataResponse);
}

static smf_mbs_sess_t *chf_ie_session(bool multicast)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);

    CHECK(mbs_sess != NULL);
    if (mbs_sess && multicast) {
        ogs_free(mbs_sess->service_type);
        mbs_sess->service_type = ogs_strdup("MULTICAST");
        mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_ACTIVE;
    }
    return mbs_sess;
}

/* The Termination, after some usage, as the CHF receives it */
static cJSON *chf_ie_terminate(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_chf_take_volume(mbs_sess, 5);
    CHECK(smf_mbs_chf_release_send(mbs_sess));
    return chf_test.body;
}

/* Case 47eaa1086ac3: the MBS Session Charging Information names the AMF that serves the MBS session.
 * TS 32.291 V19.7.0 Table 6.1.6.2.14.6-1: “servingNetworkFunctionID | ServingNetworkFunctionID | OC | 0..1 | the serving Network Function identifier. |”
 * TS 32.279 V19.0.0 Table 6.2.1.2-1: "Serving Network Function Information | M | This field holds the Information of the serving network function: - AMF for the MBS sessions being served by MB-SMF in non-roaming" */
static void test_47eaa1086ac3_the_charging_information_names_the_serving_amf(void)
{
    smf_mbs_sess_t *mbs_sess;
    smf_mbs_amf_t *amf;
    cJSON *serving, *nf;

    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "TERMINATE"));
    smf_mbs_chf_set_sender(chf_test_sender);
    smf_mbs_chf_set_continue(chf_test_continue);

    /* a broadcast session: the AMF that holds its context */
    mbs_sess = chf_ie_session(false);
    if (!mbs_sess) return;
    amf = smf_mbs_sess_amf_add(mbs_sess);
    amf->nf_instance_id = ogs_strdup(CHF_AMF_ID);
    chf_test.sends = 0;
    chf_ie_open(mbs_sess);
    serving = jobj(jobj(chf_test.body, "mBSSessionChargingInformation"), "servingNetworkFunctionID");
    nf = jobj(serving, "servingNetworkFunctionInformation");
    CHECK(nf != NULL);
    CHECK_STR("AMF", jobj(nf, "nodeFunctionality") ? jobj(nf, "nodeFunctionality")->valuestring : NULL);
    CHECK_STR(CHF_AMF_ID, jobj(nf, "nFName") ? jobj(nf, "nFName")->valuestring : NULL);
    /* the AMF Identifier is not known whole (its pointer is not): it is not made up */
    CHECK(jobj(serving, "aMFId") == NULL);
    /* "IUT-": the Termination has it too */
    serving = jobj(jobj(chf_ie_terminate(mbs_sess), "mBSSessionChargingInformation"), "servingNetworkFunctionID");
    CHECK(jobj(serving, "servingNetworkFunctionInformation") != NULL);
    smf_mbs_sess_release(mbs_sess);

    /* a multicast session: the AMF of its shared delivery */
    mbs_sess = chf_ie_session(true);
    if (!mbs_sess) return;
    CHECK(smf_mbs_sess_shared_node_set(mbs_sess, CHF_AMF_ID, CHF_RAN1));
    chf_ie_open(mbs_sess);
    nf = jobj(jobj(jobj(chf_test.body, "mBSSessionChargingInformation"), "servingNetworkFunctionID"),
            "servingNetworkFunctionInformation");
    CHECK_STR(CHF_AMF_ID, jobj(nf, "nFName") ? jobj(nf, "nFName")->valuestring : NULL);
    smf_mbs_sess_release(mbs_sess);

    /* no AMF known: nothing is made up */
    mbs_sess = chf_ie_session(false);
    if (!mbs_sess) return;
    chf_ie_open(mbs_sess);
    CHECK(jobj(jobj(chf_test.body, "mBSSessionChargingInformation"), "servingNetworkFunctionID") == NULL);
    smf_mbs_sess_release(mbs_sess);
    smf_mbs_chf_set_sender(NULL);
}

/* Case 880558c85a07: the activity status of a multicast MBS session is in the Update and the Termination; the Initial, a
 * broadcast session and a session whose status was never set have none. The name on the wire is that of the OpenAPI file
 * of the Annex, which "takes precedence when being discrepant to other parts of the specification with respect to the
 * encoding of information elements" (TS 32.291 V19.7.0 clause A.1).
 * TS 32.291 V19.7.0 Table 6.1.6.2.14.6-1: “mBSSessionActivityStatus | MbsSessionActivityStatus | OC | 0..1 | the session activity status (active or inactive) of multicast MBS session. |”
 * TS 32.279 V19.0.0 Table 6.2.1.2-1: “MBS Session Activity Status | OC | This field holds the session activity status (active or inactive). May be provided if the "serviceType" attribute indicates a multicast MBS session.” */
static void test_880558c85a07_the_activity_status_of_a_multicast_session_is_reported(void)
{
    smf_mbs_sess_t *mbs_sess;
    cJSON *info, *trigger;

    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "TERMINATE"));
    smf_mbs_chf_set_sender(chf_test_sender);
    smf_mbs_chf_set_continue(chf_test_continue);

    mbs_sess = chf_ie_session(true);
    if (!mbs_sess) return;
    chf_test.sends = 0;
    chf_ie_open(mbs_sess);
    info = jobj(chf_test.body, "mBSSessionChargingInformation");
    CHECK(info != NULL && jobj(info, "mBSServiceActivityStatus") == NULL);      /* "-UT-" */

    /* the status goes inactive: an Update with the trigger and the new status */
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_INACTIVE;
    smf_mbs_chf_activity_changed(mbs_sess);
    CHECK(chf_test.sends == 2);
    info = jobj(chf_test.body, "mBSSessionChargingInformation");
    CHECK_STR("INACTIVE", jobj(info, "mBSServiceActivityStatus") ? jobj(info, "mBSServiceActivityStatus")->valuestring : NULL);
    trigger = cJSON_GetArrayItem(jobj(chf_test.body, "triggers"), 0);
    CHECK_STR("MBS_SESSION_ACTIVITY_STATUS_CHANGE_TO_INACTIVE",
            jobj(trigger, "triggerType") ? jobj(trigger, "triggerType")->valuestring : NULL);
    /* answered, the Termination carries the status it has then */
    {
        ogs_sbi_message_t msg;
        cJSON *json = cJSON_Parse("{\"invocationTimeStamp\":\"2026-12-01T10:00:01Z\",\"invocationSequenceNumber\":2}");

        memset(&msg, 0, sizeof(msg));
        msg.res_status = 200;
        msg.ChargingDataResponse = OpenAPI_charging_data_response_parseFromJSON(json);
        cJSON_Delete(json);
        smf_mbs_chf_handle_response(mbs_sess, (int)SMF_MBS_CHF_OP_UPDATE, &msg);
        if (msg.ChargingDataResponse)
            OpenAPI_charging_data_response_free(msg.ChargingDataResponse);
    }
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_ACTIVE;
    info = jobj(chf_ie_terminate(mbs_sess), "mBSSessionChargingInformation");
    CHECK_STR("ACTIVE", jobj(info, "mBSServiceActivityStatus") ? jobj(info, "mBSServiceActivityStatus")->valuestring : NULL);
    smf_mbs_sess_release(mbs_sess);

    /* a broadcast session has no activity status to report, nor does it have the trigger */
    mbs_sess = chf_ie_session(false);
    if (!mbs_sess) return;
    chf_ie_open(mbs_sess);
    chf_test.sends = 0;
    smf_mbs_chf_activity_changed(mbs_sess);
    CHECK(chf_test.sends == 0);
    info = jobj(chf_ie_terminate(mbs_sess), "mBSSessionChargingInformation");
    CHECK(info != NULL && jobj(info, "mBSServiceActivityStatus") == NULL);
    smf_mbs_sess_release(mbs_sess);
    smf_mbs_chf_set_sender(NULL);
}

/* Cases 65e038dc6079 and 1b0d4511ab50: the MB-UPF is named in the usage, when the MB-SMF knows its NF instance ID
 * (smf.mbsCharging.mbUpfId); a value that is no NF instance ID is refused. The service area does not list the MB-UPF: it lists the
 * UPFs and the gNBs that have established tunnels with it, and a broadcast MBS session has gNBs only.
 * TS 32.291 V19.7.0 Table 6.1.6.2.14.3-1: “mBUPFID | NfInstanceId | OC | 0..1 | identifier of MB-UPF |”
 * TS 32.279 V19.0.0 clause 5.1.3: “or a list of gNBs and UPFs that have established tunnels with MB-UPFs (clause 6.9 of TS 23.247 [9]).”
 * TS 32.279 V19.0.0 Table 6.1.1.2-1: “MB-UPF ID | OC | This field holds the MB-UPF identifier used to identify the MB-UPF. This field shall only be included when used units are reported per MB-UPF.” */
static void test_65e038dc6079_1b0d4511ab50_the_mb_upf_is_named_in_the_usage_only(void)
{
    smf_mbs_sess_t *mbs_sess;
    cJSON *usage;

    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "TERMINATE"));
    smf_mbs_chf_set_sender(chf_test_sender);
    smf_mbs_chf_set_continue(chf_test_continue);

    CHECK(!smf_mbs_chf_set_mb_upf_id("mb-upf"));
    CHECK(!smf_mbs_chf_set_mb_upf_id("7c1e2f30-4a5b-4c6d-9e7f-8091a2b3c4dZ"));
    CHECK(!smf_mbs_chf_set_mb_upf_id("7c1e2f3-04a5b-4c6d-9e7f-8091a2b3c4d5"));

    /* not configured: no identifier is made up */
    mbs_sess = chf_ie_session(false);
    if (!mbs_sess) return;
    chf_ie_open(mbs_sess);
    CHECK(jobj(jobj(jobj(chf_test.body, "mBSSessionChargingInformation"), "serviceArea"), "uPFIDs") == NULL);
    chf_ie_terminate(mbs_sess);
    usage = cJSON_GetArrayItem(jobj(chf_test.body, "multipleUnitUsage"), 0);
    CHECK(usage != NULL && jobj(usage, "mBUPFID") == NULL);
    smf_mbs_sess_release(mbs_sess);

    CHECK(smf_mbs_chf_set_mb_upf_id(CHF_UPF_ID));
    mbs_sess = chf_ie_session(false);
    if (!mbs_sess) return;
    chf_ie_open(mbs_sess);
    /* the MB-UPF has no tunnel with itself: the service area does not list it */
    CHECK(jobj(jobj(jobj(chf_test.body, "mBSSessionChargingInformation"), "serviceArea"), "uPFIDs") == NULL);
    chf_ie_terminate(mbs_sess);
    usage = cJSON_GetArrayItem(jobj(chf_test.body, "multipleUnitUsage"), 0);
    CHECK_STR(CHF_UPF_ID, jobj(usage, "mBUPFID") ? jobj(usage, "mBUPFID")->valuestring : NULL);
    smf_mbs_sess_release(mbs_sess);
    CHECK(smf_mbs_chf_set_mb_upf_id(NULL));
    smf_mbs_chf_set_sender(NULL);
}

/* Case b29913f2e49c: the NG-RAN nodes that have a connection with the MBS session, once each, are the gNBs of the service area.
 * TS 32.291 V19.7.0 Table 6.1.6.2.14.7-1: “ranNodeIDs | array(GlobalRanNodeId) | OC | 0..N | list of RAN Node IDs. |” */
static void test_b29913f2e49c_the_ran_nodes_of_the_session_are_in_the_service_area(void)
{
    smf_mbs_sess_t *mbs_sess;
    ogs_ip_t addr;
    bool changed = false;
    cJSON *ids;

    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "TERMINATE"));
    smf_mbs_chf_set_sender(chf_test_sender);
    smf_mbs_chf_set_continue(chf_test_continue);

    mbs_sess = chf_ie_session(false);
    if (!mbs_sess) return;
    chf_ie_open(mbs_sess);
    CHECK(jobj(jobj(jobj(chf_test.body, "mBSSessionChargingInformation"), "serviceArea"), "ranNodeIDs") == NULL);

    memset(&addr, 0, sizeof(addr));
    addr.ipv4 = 1;
    addr.addr = 0x0a000001;
    CHECK(smf_mbs_sess_dl_tunnel_set(mbs_sess, CHF_RAN1, &addr, 1, &changed) != NULL);
    smf_mbs_chf_take_volume(mbs_sess, 5);
    CHECK(smf_mbs_chf_release_send(mbs_sess));
    ids = jobj(jobj(jobj(chf_test.body, "mBSSessionChargingInformation"), "serviceArea"), "ranNodeIDs");
    CHECK(cJSON_GetArraySize(ids) == 1);
    CHECK(jobj(jobj(cJSON_GetArrayItem(ids, 0), "gNbId"), "gNBValue") != NULL);
    smf_mbs_sess_release(mbs_sess);

    /* a node with the tunnel and the shared delivery counts once; one more node makes two */
    mbs_sess = chf_ie_session(true);
    if (!mbs_sess) return;
    CHECK(smf_mbs_sess_dl_tunnel_set(mbs_sess, CHF_RAN1, &addr, 1, &changed) != NULL);
    CHECK(smf_mbs_sess_shared_node_set(mbs_sess, CHF_AMF_ID, CHF_RAN1));
    CHECK(smf_mbs_sess_shared_node_set(mbs_sess, CHF_AMF_ID, CHF_RAN2));
    chf_ie_open(mbs_sess);
    ids = jobj(jobj(jobj(chf_test.body, "mBSSessionChargingInformation"), "serviceArea"), "ranNodeIDs");
    CHECK(cJSON_GetArraySize(ids) == 2);
    /* the MBS service area of the AF stays beside them */
    CHECK(jobj(jobj(jobj(chf_test.body, "mBSSessionChargingInformation"), "serviceArea"), "mBSServiceArea") != NULL);
    smf_mbs_sess_release(mbs_sess);
    smf_mbs_chf_set_sender(NULL);
}

/* The NF that was selected for a service of the session is kept in the session, and goes with it */
static void test_nothing_is_left_of_a_session(void)
{
    size_t blocks[2];
    int i;

    for (i = 0; i < 2; i++) {
        smf_mbs_sess_t *mbs_sess = make_session(NULL, NULL);

        CHECK(mbs_sess != NULL);
        if (!mbs_sess) return;
        mbs_sess->sbi.nf_type_array[OpenAPI_nf_type_PCF].nf_instance_id = ogs_strdup("pcf-instance");
        mbs_sess->sbi.nf_type_array[OpenAPI_nf_type_CHF].nf_instance_id = ogs_strdup("chf-instance");
        mbs_sess->sbi.service_name_array[OpenAPI_service_name_npcf_mbspolicycontrol].nf_instance_id =
                ogs_strdup("pcf-instance");
        smf_mbs_sess_release(mbs_sess);
        blocks[i] = talloc_total_blocks(__ogs_talloc_core);
    }
    CHECK(blocks[0] == blocks[1]);
}

int main(void)
{
    /* ogs_app_initialize() initialises the core library itself */
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_617fb3b6bdc9_f457b5b9e75d_85587a880cd0_998b8f693769_4de2ddcd5f7b_rules_are_bound_to_qos_flows();
    test_aa472398310e_d15bbecee33c_the_same_change_of_all_the_rules_of_a_flow_modifies_it();
    test_03368f7b5989_617fb3b6bdc9_a4856cc444ff_a_rule_with_other_parameters_is_bound_again();
    test_63af1fff6a0b_ea1e84d47a45_a_removed_rule_leaves_its_flow_and_the_last_one_deletes_it();
    test_2a95e7d7b1b6_dbf021e84362_the_gbr_of_a_flow_is_the_sum_of_that_of_its_rules();
    test_e2f40498578b_the_authorized_session_ambr_goes_to_the_mb_upf();
    test_e2f40498578b_the_session_ambr_of_several_flows_is_one_qer_that_their_pdrs_name();
    test_0c7a829bf046_623d7b70f149_a_rule_that_cannot_be_installed_is_reported_inactive();
    test_2badcff2370c_c275c359bd43_the_failed_modification_of_an_active_rule_keeps_it();
    test_bc62c162de69_the_rules_of_flows_that_cannot_be_kept_are_reported();
    test_df607e5111ab_the_removal_of_a_rule_is_done_with_the_rules_that_the_session_cannot_hold();
    test_df607e5111ab_a_change_that_does_not_fit_one_message_is_made_in_two();
    test_df607e5111ab_the_removal_of_all_the_rules_is_retained_when_the_service_information_does_not_fit();
    test_0c7a829bf046_9363bf24a758_a_failure_of_the_decision_has_a_report_without_rules();
    test_9d2b69e5b349_7350a8b8bac5_856907465d78_the_triggers_of_the_pcf_are_kept();
    test_749facc3dbd3_5f87373b3f91_a_removed_rate_is_removed_with_a_null_length();
    test_349aee201a6f_e3d51cf39a5b_the_qos_decision_overrides_the_values_of_the_5qi();
    test_85587a880cd0_a_dynamic_5qi_has_a_dynamic_descriptor();
    test_b617669286cc_the_decision_gives_the_rating_group_and_the_metering_method();
    test_rating_group_above_2147483647_goes_to_the_chf();
    test_0c7a829bf046_the_reports_that_wait_go_in_one_request();
    test_c1aab1425090_a_qos_reference_is_resolved_by_the_decision_or_invalid();
    test_47eaa1086ac3_the_charging_information_names_the_serving_amf();
    test_880558c85a07_the_activity_status_of_a_multicast_session_is_reported();
    test_65e038dc6079_1b0d4511ab50_the_mb_upf_is_named_in_the_usage_only();
    test_b29913f2e49c_the_ran_nodes_of_the_session_are_in_the_service_area();
    test_nothing_is_left_of_a_session();

    printf("smf-mbs-pcc: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
