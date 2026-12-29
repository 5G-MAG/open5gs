/*
 * 5G-MAG Reference Tools
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "smf-mbs-harness.h"
#include "mbs-pcf.h"
#include "mbs-charging.h"
#include "mbs-chf.h"
#include "ngap-build.h"
#include "mbs-pcc.h"
#include "mbs-restore.h"

static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 16\n    mbs:\n      mbs_sessions: 8\n"
    "smf:\n"
    "  sbi:\n    server:\n      - address: 127.0.0.4\n        port: 7777\n"
    "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
    "  pfcp:\n    server:\n      - address: 127.0.0.4\n    client:\n      upf:\n        - address: 127.0.0.7\n"
    "  gtpc:\n    server:\n      - address: 127.0.0.4\n"
    "  gtpu:\n    server:\n      - address: 127.0.0.4\n"
    "  session:\n    - subnet: 10.45.0.0/16\n      gateway: 10.45.0.1\n"
    "  dns:\n    - 8.8.8.8\n"
    "  serving:\n    - plmn_id:\n        mcc: 999\n        mnc: 70\n"
    "  info:\n    - s_nssai:\n        - sst: 1\n          dnn:\n            - internet\n"
    "  mbsPolicyControl:\n    enabled: true\n    failureAction: reject\n";

#define MBS_SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"
#define POLICIES "/npcf-mbspolicycontrol/v1/mbs-policies"
#define POLICY_URI "http://127.0.0.13:7777" POLICIES "/42"
#define CONTEXT "\"mbsPolicyCtxtData\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\"," \
    "\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}}"
#define DECISION(attributes) "{" CONTEXT ",\"mbsPolicies\":{" attributes "}}"
#define RULE(id, precedence, port, qos) "\"" id "\":{\"mbsPccRuleId\":\"" id "\",\"precedence\":" precedence \
    ",\"mbsDlIpFlowInfo\":[\"permit out 17 from any to 232.0.0.1 " port "\"],\"refMbsQosDec\":[\"" qos "\"]}"
#define ARP "\"arp\":{\"priorityLevel\":3,\"preemptCap\":\"MAY_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}"
#define VIDEO(gbr) "\"video\":{\"mbsQosId\":\"video\",\"5qi\":2,\"mbrDl\":\"" gbr "\",\"gbrDl\":\"" gbr "\"," ARP "}"
#define DATA "\"data\":{\"mbsQosId\":\"data\",\"5qi\":9," ARP "}"

/* The request to the PCF that waits, after its discovery */
static sent_request_t *request_to_pcf(void)
{
    sent_request_t *search = find_sent("GET", "/nnrf-disc/v1/nf-instances");

    if (search)
        answer_sent(search, OGS_SBI_HTTP_STATUS_OK, NULL, "{\"validityPeriod\":3600,\"nfInstances\":[{"
                "\"nfInstanceId\":\"11111111-1111-41ee-8000-000000000013\",\"nfType\":\"PCF\",\"nfStatus\":\"REGISTERED\","
                "\"ipv4Addresses\":[\"127.0.0.13\"],\"nfServices\":[{\"serviceInstanceId\":\"policy\","
                "\"serviceName\":\"npcf-mbspolicycontrol\",\"versions\":[{\"apiVersionInUri\":\"v1\","
                "\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\","
                "\"ipEndPoints\":[{\"ipv4Address\":\"127.0.0.13\",\"port\":7777}]}]}]}");
    return find_sent("POST", POLICIES);
}

static smf_mbs_sess_t *the_session(void)
{
    return ogs_list_first(&smf_self()->smf_mbs_sess_list);
}

#define COMPONENT(number, qos) "\"" number "\":{\"mbsMedCompNum\":" number "," qos "}"
#define CREATE_WITH(components) "{\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":true," \
    "\"mbsServInfo\":{\"mbsMediaComps\":{" components "}}}}"

/* The Create \p body, that the PCF answers with \p decision. Returns the establishment sent to the MB-UPF, or NULL. */
static ogs_pfcp_session_establishment_request_t *create_session_with(const char *body, const char *decision)
{
    sent_request_t *request = NULL;

    CHECK(receive_request("POST", MBS_SESSIONS, body, NULL) == 0);
    request = request_to_pcf();
    CHECK(request && strstr(request->uri, POLICIES) && !strstr(request->uri, "/update"));
    CHECK(num_of_pfcp_sent == 0);
    if (!request)
        return NULL;
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, POLICY_URI, decision);
    if (num_of_pfcp_sent != 1 || pfcp_sent[0].message->h.type != OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE)
        return NULL;
    return &pfcp_sent[0].message->pfcp_session_establishment_request;
}

static ogs_pfcp_session_establishment_request_t *create_session(const char *decision)
{
    return create_session_with(CREATE_WITH(COMPONENT("1", "\"mbsQoSReq\":{\"5qi\":7}")), decision);
}

static void session_established(void)
{
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
}

static char *session_uri(void)
{
    static char uri[256];

    ogs_snprintf(uri, sizeof(uri), "%s/%s", MBS_SESSIONS, the_session()->mbs_session_ref);
    return uri;
}

/* The release: the association goes too, also when a report was on its way */
static void release_session(void)
{
    sent_request_t *request = NULL;

    CHECK(receive_request("DELETE", session_uri(), NULL, NULL) == 0);
    request = find_sent("DELETE", POLICIES "/42");
    CHECK(request != NULL);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(the_session() == NULL);
    forget_sent();
}

#define UPDATE_5QI(value) "[{\"op\":\"replace\",\"path\":\"/mbsServInfo/mbsMediaComps/1/mbsQoSReq/5qi\",\"value\":" value "}]"

/* The Update of the consumer, of its service information, that waits for the PCF; it answers \p decision */
static void update_session(const char *decision)
{
    sent_request_t *request = NULL;

    CHECK(receive_request("PATCH", session_uri(), "[{\"op\":\"replace\",\"path\":\"/mbsServInfo/mbsMediaComps/1/mbsQoSReq/5qi\","
                "\"value\":8}]", OGS_SBI_CONTENT_PATCH_TYPE) == 0);
    request = request_to_pcf();
    CHECK(request && strstr(request->uri, POLICIES "/42/update"));
    if (request) {
        cJSON *json = sent_json(request);

        CHECK(jstr_is(json, "mbsPcrts.0", "MBS_SESSION_UPDATE") && !jpath(json, "mbsErrorReport"));
        cJSON_Delete(json);
        answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, decision);
    }
}

/* The Update of the consumer that the PCF does not answer, and the read of the policy that follows */
static sent_request_t *update_without_answer(void)
{
    sent_request_t *request = NULL;

    CHECK(receive_request("PATCH", session_uri(), UPDATE_5QI("8"), OGS_SBI_CONTENT_PATCH_TYPE) == 0);
    request = find_sent("POST", POLICIES "/42/update");
    CHECK(request != NULL);
    ogs_assert(request);
    smf_mbs_pcf_timeout(the_session()->id, the_session()->pcf_serial);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT);
    time_out_sent(request);
    CHECK(the_session()->pcf_pending == SMF_MBS_PCF_OP_READ);
    request_to_pcf();
    request = find_sent("GET", POLICIES "/42");
    CHECK(request != NULL);
    ogs_assert(request);
    return request;
}

static ogs_pfcp_session_modification_request_t *modification(void)
{
    CHECK(num_of_pfcp_sent >= 1);
    if (!num_of_pfcp_sent || pfcp_sent[0].message->h.type != OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE)
        return NULL;
    return &pfcp_sent[0].message->pfcp_session_modification_request;
}

/* The report of failures that waits: that of \p rule, or of the decision for NULL */
static sent_request_t *check_report(const char *rule, const char *status, const char *code)
{
    sent_request_t *request = find_sent("POST", POLICIES "/42/update");
    cJSON *json = sent_json(request);

    CHECK(request != NULL);
    CHECK(!jpath(json, "mbsServInfo") && !jpath(json, "mbsPcrts"));
    CHECK(jstr_is(json, "mbsErrorReport.mbsReports.0.failureCode", code));
    if (rule) {
        CHECK(jstr_is(json, "mbsErrorReport.mbsReports.0.mbsPccRuleIds.0", rule));
        CHECK(jstr_is(json, "mbsErrorReport.mbsReports.0.mbsPccRuleStatus", status));
    } else {
        CHECK(!jpath(json, "mbsErrorReport.mbsReports.0.mbsPccRuleIds"));
        CHECK(!jpath(json, "mbsErrorReport.mbsReports.0.mbsPccRuleStatus"));
    }
    CHECK(!jpath(json, "mbsErrorReport.mbsReports.1"));
    cJSON_Delete(json);
    return request;
}

static bool filter_has(const ogs_pfcp_tlv_pdi_t *pdi, int i, const char *port)
{
    ogs_pfcp_sdf_filter_t filter;
    char text[128];

    if (!pdi->sdf_filter[i].presence || !ogs_pfcp_parse_sdf_filter(&filter, (void *)&pdi->sdf_filter[i]))
        return false;
    ogs_snprintf(text, sizeof(text), "%.*s", filter.flow_description_len, filter.flow_description);
    return strstr(text, port) != NULL;
}

static uint64_t mbr_of(const ogs_tlv_octet_t *ie)
{
    ogs_pfcp_bitrate_t bitrate;

    if (!ie->presence)
        return 0;
    ogs_pfcp_parse_bitrate(&bitrate, (ogs_tlv_octet_t *)ie);
    return bitrate.downlink;
}

/* The QoS flows of the N2 MBS session management information */
static NGAP_MBS_QoSFlowsToBeSetupList_t *n2_flows(NGAP_MBSSessionSetupOrModRequestTransfer_t *transfer)
{
    ogs_pkbuf_t *pkbuf = ngap_build_mbs_session_setup_or_modification_request_transfer(the_session(), NULL);
    int i;

    ogs_assert(pkbuf);
    ogs_assert(ogs_asn_decode(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, transfer, sizeof(*transfer),
                pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);
    for (i = 0; i < OGS_ASN_LIST_COUNT(transfer->protocolIEs); i++) {
        NGAP_MBSSessionSetupOrModRequestTransferIEs_t *ie =
            OGS_ASN_LIST_GET(transfer->protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_MBS_QoSFlowsToBeSetupModList ||
                ie->id == NGAP_ProtocolIE_ID_id_MBS_QoSFlowsToBeSetupList)
            return ie->value.choice.MBS_QoSFlowsToBeSetupList;
    }
    ogs_assert_if_reached();
}

/* TS 29.537 V19.4.0 clause 5.2.3.2.3: "Upon reception of an MBS PCC rule provisioning including the corresponding authorized
 * MBS QoS information from the PCF, the NF service consumer (MB-SMF) shall perform MBS QoS flow binding" */
static void test_the_rules_give_the_flows(void)
{
    ogs_pfcp_session_establishment_request_t *req = create_session(DECISION(
            "\"mbsPccRules\":{" RULE("r2", "20", "5002", "data") "," RULE("r1", "10", "5001", "video") "},"
            "\"mbsQosDecs\":{" VIDEO("3 Mbps") "," DATA "},\"authMbsSessAmbr\":\"5 Mbps\""));
    NGAP_MBSSessionSetupOrModRequestTransfer_t transfer;
    NGAP_MBS_QoSFlowsToBeSetupList_t *flows = NULL;
    NGAP_QosFlowLevelQosParameters_t *qos = NULL;

    CHECK(req != NULL);
    if (req) {
        CHECK(req->create_pdr[0].presence && req->create_pdr[1].presence && !req->create_pdr[2].presence);
        CHECK(req->create_pdr[0].precedence.u32 < req->create_pdr[1].precedence.u32);
        CHECK(filter_has(&req->create_pdr[0].pdi, 0, "5001") && filter_has(&req->create_pdr[1].pdi, 0, "5002"));
        CHECK(mbr_of(&req->create_qer[1].maximum_bitrate) == 3000000);
        CHECK(mbr_of(&req->create_qer[1].guaranteed_bitrate) == 3000000);
        CHECK(!req->create_qer[2].maximum_bitrate.presence && !req->create_qer[2].guaranteed_bitrate.presence);
        /* the MBS Session-AMBR is in the QER that the PDRs of the non-GBR flows have besides their own */
        CHECK(!req->create_qer[0].qos_flow_identifier.presence && !req->create_qer[3].presence);
        CHECK(mbr_of(&req->create_qer[0].maximum_bitrate) == 5000000);
        CHECK(!req->create_pdr[0].qer_id[1].presence && req->create_pdr[1].qer_id[1].u32 == req->create_qer[0].qer_id.u32);
    }
    session_established();
    CHECK(!find_sent("POST", POLICIES));        /* nothing to report */

    flows = n2_flows(&transfer);
    CHECK(flows->list.count == 2);
    qos = flows->list.array[0]->mBSqosFlowLevelQosParameters;
    CHECK(qos->qosCharacteristics->present == NGAP_QosCharacteristics_PR_nonDynamic5QI);
    CHECK(qos->qosCharacteristics->choice.nonDynamic5QI->fiveQI == 2);
    CHECK(!qos->qosCharacteristics->choice.nonDynamic5QI->averagingWindow);
    CHECK(qos->allocationAndRetentionPriority->priorityLevelARP == 3);
    CHECK(qos->gBR_QosInformation != NULL);
    CHECK(flows->list.array[1]->mBSqosFlowLevelQosParameters->qosCharacteristics->choice.nonDynamic5QI->fiveQI == 9);
    ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &transfer);
    release_session();
}

/* Without rules the MBS service information gives the flows */
static void test_a_decision_without_rules(void)
{
    ogs_pfcp_session_establishment_request_t *req = create_session(DECISION("\"authMbsSessAmbr\":\"5 Mbps\""));

    CHECK(req && req->create_pdr[0].presence && !req->create_pdr[1].presence);
    CHECK(req && mbr_of(&req->create_qer[0].maximum_bitrate) == 5000000);
    session_established();
    CHECK(the_session() && ((smf_mbs_qos_flow_t *)ogs_list_first(&the_session()->mbs_qos_flow_list))->five_qi == 7);
    release_session();
}

#define QOS_REF COMPONENT("1", "\"qosRef\":\"tv\"")
#define MEDIA_INFO COMPONENT("2", "\"mbsMediaInfo\":{\"mbsMedType\":\"VIDEO\",\"maxReqMbsBwDl\":\"3 Mbps\"}")
#define GBR_WITHOUT_RATES COMPONENT("3", "\"mbsQoSReq\":{\"5qi\":2,\"maxBitRate\":\"3 Mbps\"}")

/* TS 23.247 V19.3.0 clause 7.1.1.3: “The PCF determines whether the request is authorized and if the request is authorized, the PCF derives the required QoS parameters based on the received MBS Service Information and determines whether this QoS is allowed.”
 *
 * The MB-SMF gives the PCF the QoS reference, the media information and the GBR 5QI without its bit rates, and takes the QoS
 * from the rules. */
static void test_the_pcf_derives_the_qos(void)
{
    ogs_pfcp_session_establishment_request_t *req = NULL;
    sent_request_t *request = NULL;
    cJSON *json = NULL;

    CHECK(receive_request("POST", MBS_SESSIONS, CREATE_WITH(QOS_REF "," MEDIA_INFO "," GBR_WITHOUT_RATES), NULL) == 0);
    request = request_to_pcf();
    json = sent_json(request);
    CHECK(jstr_is(json, "mbsServInfo.mbsMediaComps.1.qosRef", "tv"));
    CHECK(jstr_is(json, "mbsServInfo.mbsMediaComps.2.mbsMediaInfo.mbsMedType", "VIDEO"));
    CHECK(jstr_is(json, "mbsServInfo.mbsMediaComps.3.mbsQoSReq.maxBitRate", "3 Mbps"));
    cJSON_Delete(json);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, POLICY_URI, DECISION(
                "\"mbsPccRules\":{" RULE("r1", "10", "5001", "video") "},\"mbsQosDecs\":{" VIDEO("3 Mbps") "}"));
    if (num_of_pfcp_sent == 1)
        req = &pfcp_sent[0].message->pfcp_session_establishment_request;
    CHECK(req && req->create_pdr[0].presence && !req->create_pdr[1].presence);
    CHECK(req && mbr_of(&req->create_qer[0].guaranteed_bitrate) == 3000000);
    session_established();

    /* an Update with a reference too */
    CHECK(receive_request("PATCH", session_uri(), "[{\"op\":\"replace\",\"path\":\"/mbsServInfo/mbsMediaComps/1/qosRef\","
                "\"value\":\"radio\"}]", OGS_SBI_CONTENT_PATCH_TYPE) == 0);
    request = request_to_pcf();
    json = sent_json(request);
    CHECK(jstr_is(json, "mbsServInfo.mbsMediaComps.1.qosRef", "radio"));
    cJSON_Delete(json);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, DECISION(
                "\"mbsQosDecs\":{\"video\":{\"mbsQosId\":\"video\",\"5qi\":9," ARP "}}"));
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK || answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(the_session() && ((smf_mbs_qos_flow_t *)ogs_list_first(&the_session()->mbs_qos_flow_list))->five_qi == 9);
    release_session();
}

static bool refused_for_the_service_info(void)
{
    return answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST && answer.body &&
        strstr(answer.body, "INVALID_MBS_SERVICE_INFO") != NULL;
}

/* INVALID_MBS_SERVICE_INFO, TS 29.532 V19.3.0 table 6.2.7.3-1: “The HTTP request is rejected because the provided MBS Service Information is invalid (e.g. invalid QoS reference), incorrect or insufficient to perform MBS policy authorization.”
 *
 * Nobody says the QoS of the reference: without policy control, with a PCF that gives no rule, and with one that denies the
 * association when the failure action is to allow. */
static void test_nobody_derives_the_qos(void)
{
    static const char *const bodies[] = { CREATE_WITH(QOS_REF), CREATE_WITH(MEDIA_INFO), CREATE_WITH(GBR_WITHOUT_RATES) };
    sent_request_t *request = NULL;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(bodies); i++) {
        smf_self()->mbs_pcf_enabled = false;
        receive_request("POST", MBS_SESSIONS, bodies[i], NULL);
        CHECK(refused_for_the_service_info() && !request_to_pcf() && the_session() == NULL);
        forget_sent();
        smf_self()->mbs_pcf_enabled = true;

        CHECK(create_session_with(bodies[i], DECISION("\"authMbsSessAmbr\":\"5 Mbps\"")) == NULL);
        CHECK(refused_for_the_service_info() && num_of_pfcp_sent == 0);
        request = find_sent("DELETE", POLICIES "/42");
        CHECK(request != NULL);
        if (request)
            answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
        CHECK(the_session() == NULL);
        forget_sent();
    }

    smf_self()->mbs_pcf_failure_action = SMF_MBS_PCF_FAILURE_ACTION_ALLOW;
    CHECK(receive_request("POST", MBS_SESSIONS, bodies[0], NULL) == 0);
    request = request_to_pcf();
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_FORBIDDEN, NULL, "{\"cause\":\"MBS_POLICY_CONTEXT_DENIED\"}");
    CHECK(refused_for_the_service_info() && num_of_pfcp_sent == 0 && the_session() == NULL);
    forget_sent();
    smf_self()->mbs_pcf_failure_action = SMF_MBS_PCF_FAILURE_ACTION_REJECT;
}

/* Rules with the same 5QI and ARP share a flow, whose GBR and MBR are the sum of theirs, unless a rule of another flow is
 * looked up between them */
static void test_binding(void)
{
    ogs_pfcp_session_establishment_request_t *req = create_session(DECISION(
            "\"mbsPccRules\":{" RULE("a", "10", "5001", "video") "," RULE("b", "11", "5002", "video") ","
            RULE("c", "12", "5003", "data") "," RULE("d", "13", "5004", "video") "},"
            "\"mbsQosDecs\":{" VIDEO("3 Mbps") "," DATA "}"));

    CHECK(req != NULL);
    if (req) {
        CHECK(req->create_pdr[2].presence && !req->create_pdr[3].presence);
        CHECK(filter_has(&req->create_pdr[0].pdi, 0, "5001") && filter_has(&req->create_pdr[0].pdi, 1, "5002"));
        CHECK(!req->create_pdr[0].pdi.sdf_filter[2].presence);
        CHECK(mbr_of(&req->create_qer[0].guaranteed_bitrate) == 6000000);
        CHECK(mbr_of(&req->create_qer[0].maximum_bitrate) == 6000000);
        CHECK(filter_has(&req->create_pdr[1].pdi, 0, "5003"));
        CHECK(filter_has(&req->create_pdr[2].pdi, 0, "5004"));
        CHECK(mbr_of(&req->create_qer[2].guaranteed_bitrate) == 3000000);
    }
    session_established();
    release_session();
}

/* TS 29.537 V19.4.0 table 6.1.6.2.9-1: the characteristics of a 5QI that is not standardized, and the values of the MBS QoS
 * decision that are not those of a standardized one */
static void test_qos_characteristics(void)
{
    ogs_pfcp_session_establishment_request_t *req = create_session(DECISION(
            "\"mbsPccRules\":{" RULE("a", "1", "5001", "dyn") "," RULE("b", "2", "5002", "own") "},"
            "\"mbsQosDecs\":{\"dyn\":{\"mbsQosId\":\"dyn\",\"5qi\":130,\"gbrDl\":\"1 Mbps\"},"
            "\"own\":{\"mbsQosId\":\"own\",\"5qi\":82,\"gbrDl\":\"1 Mbps\",\"mbrDl\":\"2 Mbps\",\"priorityLevel\":30,"
            "\"averWindow\":1000,\"mbsMaxDataBurstVol\":5000}},"
            "\"mbsQosChars\":{\"130\":{\"5qi\":130,\"resourceType\":\"CRITICAL_GBR\",\"priorityLevel\":25,"
            "\"packetDelayBudget\":15,\"packetErrorRate\":\"4E-6\",\"mbsMaxDataBurstVol\":300}}"));
    NGAP_MBSSessionSetupOrModRequestTransfer_t transfer;
    NGAP_MBS_QoSFlowsToBeSetupList_t *flows = NULL;
    NGAP_QosCharacteristics_t *characteristics = NULL;
    NGAP_NonDynamic5QIDescriptor_t *own = NULL;

    CHECK(req != NULL);
    session_established();
    flows = n2_flows(&transfer);
    CHECK(flows->list.count == 2);
    characteristics = flows->list.array[0]->mBSqosFlowLevelQosParameters->qosCharacteristics;
    CHECK(characteristics->present == NGAP_QosCharacteristics_PR_dynamic5QI);
    if (characteristics->present == NGAP_QosCharacteristics_PR_dynamic5QI) {
        NGAP_Dynamic5QIDescriptor_t *dynamic = characteristics->choice.dynamic5QI;

        CHECK(dynamic->priorityLevelQos == 25 && dynamic->packetDelayBudget == 30);
        CHECK(dynamic->packetErrorRate->pERScalar == 4 && dynamic->packetErrorRate->pERExponent == 6);
        CHECK(dynamic->fiveQI && *dynamic->fiveQI == 130);
        CHECK(dynamic->delayCritical && *dynamic->delayCritical == NGAP_DelayCritical_delay_critical);
        CHECK(dynamic->averagingWindow && *dynamic->averagingWindow == 2000);
        CHECK(dynamic->maximumDataBurstVolume && *dynamic->maximumDataBurstVolume == 300);
    }
    characteristics = flows->list.array[1]->mBSqosFlowLevelQosParameters->qosCharacteristics;
    CHECK(characteristics->present == NGAP_QosCharacteristics_PR_nonDynamic5QI);
    own = characteristics->choice.nonDynamic5QI;
    CHECK(own->fiveQI == 82 && own->priorityLevelQos && *own->priorityLevelQos == 30);
    CHECK(own->averagingWindow && *own->averagingWindow == 1000);
    CHECK(own->maximumDataBurstVolume && *own->maximumDataBurstVolume == 5000);
    ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &transfer);
    release_session();
}

/* TS 29.537 V19.4.0 clause 5.2.4.1: a new rule that fails is "INACTIVE". The answer to the report provides it well. */
static void test_a_new_rule_fails(void)
{
    ogs_pfcp_session_establishment_request_t *req = create_session(DECISION(
            "\"mbsPccRules\":{" RULE("good", "1", "5001", "data") "," RULE("bad", "2", "5002", "video") "},"
            "\"mbsQosDecs\":{" DATA "}"));
    ogs_pfcp_session_modification_request_t *mod = NULL;
    sent_request_t *report = NULL;

    CHECK(req && req->create_pdr[0].presence && !req->create_pdr[1].presence);
    CHECK(!find_sent("POST", POLICIES));        /* the session is not there yet */
    session_established();
    report = check_report("bad", "INACTIVE", "MBS_QOS_DECISION_ERROR");
    if (report)
        answer_sent(report, OGS_SBI_HTTP_STATUS_OK, NULL, DECISION("\"mbsQosDecs\":{" VIDEO("1 Mbps") "},"
                    "\"mbsPccRules\":{" RULE("bad", "2", "5002", "video") "}"));
    mod = modification();
    CHECK(mod && mod->create_pdr[0].presence && filter_has(&mod->create_pdr[0].pdi, 0, "5002"));
    CHECK(mod && !mod->remove_pdr[0].presence);
    mb_upf_accept_all();
    CHECK(!find_sent("POST", POLICIES));
    release_session();
}

/* No QoS the PCF did not authorize is used */
static void test_no_rule_can_be_installed(void)
{
    sent_request_t *request = NULL;

    CHECK(create_session(DECISION("\"mbsPccRules\":{" RULE("bad", "2", "5002", "none") "}")) == NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR && num_of_pfcp_sent == 0);
    request = find_sent("DELETE", POLICIES "/42");
    CHECK(request != NULL);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    CHECK(the_session() == NULL);
    forget_sent();
}

#define TWO_RULES DECISION("\"mbsPccRules\":{" RULE("r1", "10", "5001", "video") "," RULE("r2", "20", "5002", "data") "}," \
        "\"mbsQosDecs\":{" VIDEO("3 Mbps") "," DATA "}")

/* "if all these MBS PCC rule(s) are updated with the same values of the QoS parameters", the flow is modified */
static void test_the_answer_of_an_update_changes_the_flows(void)
{
    ogs_pfcp_session_modification_request_t *mod = NULL;
    smf_mbs_qos_flow_t *flow = NULL;
    uint8_t qfi;

    create_session(TWO_RULES);
    session_established();
    flow = ogs_list_first(&the_session()->mbs_qos_flow_list);
    qfi = flow->qfi;
    update_session(DECISION("\"mbsQosDecs\":{" VIDEO("4 Mbps") "},\"mbsPccRules\":{\"r1\":{\"mbsPccRuleId\":\"r1\","
                "\"precedence\":30,\"mbsDlIpFlowInfo\":[\"permit out 17 from any to 232.0.0.1 6001\"]}}"));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    mod = modification();
    CHECK(mod && !mod->create_pdr[0].presence && !mod->remove_pdr[0].presence);
    CHECK(mod && mod->update_qer[0].presence && !mod->update_qer[1].presence &&
            mbr_of(&mod->update_qer[0].maximum_bitrate) == 4000000);
    CHECK(mod && mod->update_pdr[0].presence && !mod->update_pdr[1].presence);
    CHECK(mod && filter_has(&mod->update_pdr[0].pdi, 0, "6001") && mod->update_pdr[0].pdi.source_interface.presence);
    CHECK(mod && mod->update_pdr[0].precedence.presence && mod->update_pdr[0].precedence.u32 == 31);
    ogs_list_for_each(&the_session()->mbs_qos_flow_list, flow)
        if (flow->five_qi == 2)
            CHECK(flow->qfi == qfi && flow->gfbr == 4000000);
    mb_upf_accept_all();

    /* the rules of the PCF stay when its answer has no decision */
    update_session("{" CONTEXT "}");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && num_of_pfcp_sent == 0);
    CHECK(ogs_list_count(&the_session()->mbs_qos_flow_list) == 2);
    release_session();
}

/* "retain the targeted existing MBS PCC rule(s) active in their current version (i.e. without any modification)" */
static void test_a_modification_fails(void)
{
    smf_mbs_qos_flow_t *flow = NULL;
    sent_request_t *report = NULL;

    create_session(TWO_RULES);
    session_established();
    update_session(DECISION("\"mbsPccRules\":{\"r2\":{\"mbsPccRuleId\":\"r2\",\"precedence\":300}}"));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && num_of_pfcp_sent == 0);
    CHECK(ogs_list_count(&the_session()->mbs_qos_flow_list) == 2);
    report = check_report("r2", "ACTIVE", "MBS_POLICY_PARAM_ERROR");

    /* a rule that is good again, by its old QoS decision */
    if (report)
        answer_sent(report, OGS_SBI_HTTP_STATUS_OK, NULL, DECISION("\"mbsPccRules\":{\"r2\":{\"mbsPccRuleId\":\"r2\","
                    "\"precedence\":21}}"));
    CHECK(modification() && modification()->update_pdr[0].precedence.u32 == 22);
    mb_upf_accept_all();
    CHECK(!find_sent("POST", POLICIES));

    /* a GBR QoS flow without its GFBR */
    update_session(DECISION("\"mbsQosDecs\":{\"data\":{\"mbsQosId\":\"data\",\"5qi\":1}}"));
    check_report("r2", "ACTIVE", "MBS_QOS_VALIDATION_FAILURE");
    ogs_list_for_each(&the_session()->mbs_qos_flow_list, flow)
        CHECK(flow->five_qi == 2 || flow->five_qi == 9);
    release_session();
}

/* "the removal of MBS PCC rule(s) shall not fail." */
static void test_removal(void)
{
    ogs_pfcp_session_modification_request_t *mod = NULL;

    create_session(TWO_RULES);
    session_established();
    update_session(DECISION("\"mbsPccRules\":{\"r1\":null}"));
    mod = modification();
    CHECK(mod && mod->remove_pdr[0].presence && !mod->remove_pdr[1].presence && !mod->create_pdr[0].presence);
    CHECK(ogs_list_count(&the_session()->mbs_qos_flow_list) == 1);
    mb_upf_accept_all();

    /* the last flow stays until there is another */
    update_session(DECISION("\"mbsPccRules\":{\"r2\":null}"));
    CHECK(num_of_pfcp_sent == 0 && ogs_list_count(&the_session()->mbs_qos_flow_list) == 1);
    CHECK(!find_sent("POST", POLICIES));
    update_session(DECISION("\"mbsPccRules\":{" RULE("r3", "1", "5003", "video") "}"));
    mod = modification();
    CHECK(mod && mod->remove_pdr[0].presence && mod->create_pdr[0].presence &&
            filter_has(&mod->create_pdr[0].pdi, 0, "5003"));
    CHECK(ogs_list_count(&the_session()->mbs_qos_flow_list) == 1);
    mb_upf_accept_all();
    release_session();
}

/* "were successfully installed but can no longer be enforced by the NF service consumer (MB-SMF)" */
static void test_the_mb_upf_refuses(void)
{
    create_session(TWO_RULES);
    session_established();
    update_session(DECISION("\"mbsQosDecs\":{" VIDEO("4 Mbps") "}"));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && num_of_pfcp_sent == 1);
    mb_upf_answer(&pfcp_sent[0], OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE);
    forget_pfcp_sent();
    check_report("r1", "INACTIVE", "RESOURCE_ALLOCATION_FAILURE");
    release_session();
}

/* The reports do not go on for ever, and an Update starts again */
static void test_the_reports_in_a_row(void)
{
    static const char *again = DECISION("\"mbsPccRules\":{" RULE("bad", "2", "5002", "none") "}");
    sent_request_t *report = NULL;
    int num = 0;

    create_session(DECISION("\"mbsPccRules\":{" RULE("r2", "1", "5001", "data") "," RULE("bad", "2", "5002", "none") "},"
                "\"mbsQosDecs\":{" DATA "}"));
    session_established();
    while ((report = find_sent("POST", POLICIES "/42/update")) && num < 10) {
        num++;
        answer_sent(report, OGS_SBI_HTTP_STATUS_OK, NULL, again);
    }
    CHECK(num == 3);
    update_session(again);
    check_report("bad", "INACTIVE", "MBS_QOS_DECISION_ERROR");
    release_session();
}

/* The MBS Session-AMBR limits several non-GBR flows, of the PCC rules, together: nothing to report to the PCF */
static void test_a_session_ambr_of_several_flows(void)
{
    ogs_pfcp_session_establishment_request_t *req = create_session(DECISION(
                "\"mbsPccRules\":{" RULE("a", "1", "5001", "data") "," RULE("b", "2", "5002", "other") "},"
                "\"mbsQosDecs\":{" DATA ",\"other\":{\"mbsQosId\":\"other\",\"5qi\":7}},\"authMbsSessAmbr\":\"5 Mbps\""));
    uint32_t common = 0;

    CHECK(req != NULL);
    if (req) {
        common = req->create_pdr[0].qer_id[1].u32;
        CHECK(common && req->create_pdr[0].qer_id[1].presence && req->create_pdr[1].qer_id[1].u32 == common);
        CHECK(req->create_pdr[0].qer_id[0].u32 != req->create_pdr[1].qer_id[0].u32);
    }
    session_established();
    CHECK(!find_sent("POST", POLICIES));
    release_session();
}

/* TS 29.537 V19.4.0 table 6.1.6.2.13-1, mbsRatingGrp */
static void test_charging_data(void)
{
    smf_mbs_rating_group_t groups[SMF_MBS_MAX_RATING_GROUPS];

    create_session(DECISION("\"mbsPccRules\":{\"a\":{\"mbsPccRuleId\":\"a\",\"refMbsQosDec\":[\"data\"],"
                "\"refMbsChgData\":[\"c\"]}},\"mbsQosDecs\":{" DATA "},"
                "\"mbsChargingData\":{\"c\":{\"mbsChgId\":\"c\",\"mbsRatingGrp\":4294967295}}"));
    session_established();
    CHECK(smf_mbs_pcc_rating_groups(the_session(), groups) == 1 && groups[0].id == 4294967295);
    CHECK(groups[0].duration && groups[0].volume);
    update_session(DECISION("\"mbsPccRules\":{\"a\":{\"mbsPccRuleId\":\"a\",\"refMbsChgData\":null}}"));
    CHECK(smf_mbs_pcc_rating_groups(the_session(), groups) == 0);
    release_session();
}

#define CHARGED(id, port, data) "\"" id "\":{\"mbsPccRuleId\":\"" id "\",\"mbsDlIpFlowInfo\":[\"permit out 17 from any to " \
    "239.0.0.1 " port "\"],\"refMbsQosDec\":[\"data\"],\"refMbsChgData\":[\"" data "\"]}"
#define CHARGING(id, group, more) "\"" id "\":{\"mbsChgId\":\"" id "\",\"mbsRatingGrp\":" group more "}"
#define TWO_GROUPS(more) DECISION("\"mbsPccRules\":{" CHARGED("a", "5001", "c") "," CHARGED("b", "5002", "d") "}," \
    "\"mbsQosDecs\":{" DATA "},\"mbsChargingData\":{" CHARGING("c", "10", more) "," \
    CHARGING("d", "20", ",\"meteringMethod\":\"DURATION\"") "}")
#define DURATION ",\"meteringMethod\":\"DURATION\""

/* The metering method: what the PCF asks for that cannot be counted is told to it */
static void test_metering_method(void)
{
    smf_mbs_rating_group_t groups[SMF_MBS_MAX_RATING_GROUPS];

    CHECK(!smf_mbs_chf_configure_metering_method(NULL) && !smf_mbs_chf_configure_metering_method("EVENT"));
    CHECK(!smf_mbs_chf_configure_metering_method("TIME"));

    /* the volume of one of two rating groups */
    create_session(TWO_GROUPS(",\"meteringMethod\":\"VOLUME\""));
    session_established();
    check_report(NULL, NULL, "NF_RESOURCES_UNAVAILABLE");
    CHECK(smf_mbs_pcc_rating_groups(the_session(), groups) == 2 && groups[0].id == 10 && groups[1].id == 20);
    CHECK(groups[0].duration && !groups[0].volume && groups[1].duration && !groups[1].volume);
    release_session();

    /* the default one has the volume, unless it is configured without it */
    create_session(TWO_GROUPS(""));
    session_established();
    check_report(NULL, NULL, "NF_RESOURCES_UNAVAILABLE");
    release_session();
    CHECK(smf_mbs_chf_configure_metering_method("DURATION"));
    create_session(TWO_GROUPS(""));
    session_established();
    CHECK(!find_sent("POST", POLICIES));
    release_session();
    CHECK(smf_mbs_chf_configure_metering_method("DURATION_VOLUME"));

    /* the same rating group twice is one, with what both count */
    create_session(DECISION("\"mbsPccRules\":{" CHARGED("a", "5001", "c") "," CHARGED("b", "5002", "d") "},"
                "\"mbsQosDecs\":{" DATA "},\"mbsChargingData\":{" CHARGING("c", "10", DURATION) ","
                CHARGING("d", "10", ",\"meteringMethod\":\"VOLUME\"") "}"));
    session_established();
    CHECK(!find_sent("POST", POLICIES));
    CHECK(smf_mbs_pcc_rating_groups(the_session(), groups) == 1 && groups[0].duration && groups[0].volume);
    release_session();

    /* events are not counted */
    create_session(DECISION("\"mbsPccRules\":{" CHARGED("a", "5001", "c") "," RULE("r2", "20", "5002", "data") "},"
                "\"mbsQosDecs\":{" DATA "},\"mbsChargingData\":{" CHARGING("c", "10", ",\"meteringMethod\":\"EVENT\"") "}"));
    session_established();
    check_report("a", "INACTIVE", "MBS_POLICY_PARAM_ERROR");
    release_session();
}

#define CHARGING_DATA "/nchf-convergedcharging/v3/chargingdata"
#define UNITS(group, container, rest) "multipleUnitUsage." group ".usedUnitContainer." container "." rest

/* TS 32.279 V19.0.0 table 6.1.1.2-1: the used units are those of a rating group */
static void test_usage_of_the_rating_groups(void)
{
    sent_request_t *request = NULL;
    cJSON *json = NULL;

    CHECK(smf_mbs_charging_configure("true", "1000000", "3600"));
    CHECK(smf_mbs_chf_configure("local", "http://127.0.0.20:7790", "7", "TERMINATE"));

    CHECK(create_session(TWO_GROUPS(DURATION)) == NULL);
    request = find_sent("POST", CHARGING_DATA);
    CHECK(request != NULL);
    ogs_assert(request);
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, "http://127.0.0.20:7790" CHARGING_DATA "/9",
            "{\"invocationTimeStamp\":\"2026-01-01T10:00:00Z\",\"invocationSequenceNumber\":1,"
            "\"supportedFeatures\":\"400000\"}");
    session_established();
    CHECK(!find_sent("POST", POLICIES));
    smf_mbs_chf_take_volume(the_session(), 1000);

    /* the PCF changes the charging data only: one rating group, with its volume from now on */
    answer_sent(update_without_answer(), OGS_SBI_HTTP_STATUS_OK, NULL,
            DECISION("\"mbsPccRules\":{" CHARGED("a", "5001", "c") "," CHARGED("b", "5002", "d") "},"
                "\"mbsQosDecs\":{" DATA "},\"mbsChargingData\":{" CHARGING("c", "10", ",\"meteringMethod\":\"VOLUME\"") ","
                CHARGING("d", "10", ",\"meteringMethod\":\"VOLUME\"") "}"));
    mb_upf_accept_all();
    CHECK(!find_sent("POST", POLICIES "/42/update"));
    smf_mbs_chf_take_volume(the_session(), 500);

    CHECK(receive_request("DELETE", session_uri(), NULL, NULL) == 0);
    answer_sent(find_sent("DELETE", POLICIES "/42"), OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    mb_upf_accept_all();
    request = find_sent("POST", CHARGING_DATA "/9/release");
    CHECK(request != NULL);
    json = sent_json(request);
    CHECK(cJSON_GetArraySize(jpath(json, "multipleUnitUsage")) == 2);
    CHECK(jnum_is(json, "multipleUnitUsage.0.ratingGroup", 10) && jnum_is(json, "multipleUnitUsage.1.ratingGroup", 20));
    /* the establishment in the MB-UPF, the change and the end */
    CHECK(cJSON_GetArraySize(jpath(json, "multipleUnitUsage.0.usedUnitContainer")) == 3);
    CHECK(cJSON_GetArraySize(jpath(json, "multipleUnitUsage.1.usedUnitContainer")) == 2);
    CHECK(jnum_is(json, UNITS("0", "0", "localSequenceNumber"), 1) && jnum_is(json, UNITS("1", "0", "localSequenceNumber"), 2));
    CHECK(jnum_is(json, UNITS("0", "1", "localSequenceNumber"), 3) && jnum_is(json, UNITS("1", "1", "localSequenceNumber"), 4));
    CHECK(jstr_is(json, UNITS("0", "1", "triggers.0.triggerType"), "MBS_SESSION_CONTEXT_UPDATE"));
    CHECK(jpath(json, UNITS("0", "1", "time")) && !jpath(json, UNITS("0", "1", "downlinkVolume")));
    CHECK(jpath(json, UNITS("1", "1", "time")) && !jpath(json, UNITS("1", "1", "downlinkVolume")));
    CHECK(!jpath(json, UNITS("0", "2", "time")) && jnum_is(json, UNITS("0", "2", "downlinkVolume"), 500));
    cJSON_Delete(json);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && !the_session());
    forget_sent();
}

/* TS 29.537 V19.4.0 clause 6.1.3.2.3.1: “Another PCF already serves the MBS Session.”, with the apiRoot of that PCF. It
 * has the association from then on; a 308 to an Update names another URI of it, and a 307 is for one request only. */
static void test_another_pcf_serves_the_session(void)
{
#define PCF(n) "http://127.0.0.1" n ":7777"
#define NO_DECISION "{" CONTEXT "}"
    static const char *create = "{\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":true,"
        "\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":7}}}}}}";
    sent_request_t *request = NULL;
    cJSON *json = NULL;
    int i;

    receive_request("POST", MBS_SESSIONS, create, NULL);
    answer_sent(request_to_pcf(), OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT, PCF("5"), NULL);
    request = find_sent("POST", PCF("5") POLICIES);
    CHECK(request && strcmp(request->uri, PCF("5") POLICIES) == 0);
    ogs_assert(request);
    json = sent_json(request);
    CHECK(jpath(json, "mbsSessionId.tmgi") && jpath(json, "mbsServInfo.mbsMediaComps.1"));
    cJSON_Delete(json);
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, PCF("5") POLICIES "/7", NO_DECISION);
    session_established();
    forget_sent();

    CHECK(receive_request("PATCH", session_uri(), UPDATE_5QI("8"), OGS_SBI_CONTENT_PATCH_TYPE) == 0);
    answer_sent(find_sent("POST", PCF("5") POLICIES "/7/update"), OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT,
            PCF("6") POLICIES "/7/update", NULL);
    request = find_sent("POST", PCF("6") POLICIES "/7/update");
    CHECK(request != NULL);
    ogs_assert(request);
    answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, NO_DECISION);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    forget_sent();

    CHECK(receive_request("PATCH", session_uri(), UPDATE_5QI("9"), OGS_SBI_CONTENT_PATCH_TYPE) == 0);
    request = find_sent("POST", PCF("5") POLICIES "/7/update");
    CHECK(request != NULL);
    ogs_assert(request);
    answer_sent(request, OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT, PCF("6") POLICIES "/42/update", NULL);
    answer_sent(find_sent("POST", PCF("6") POLICIES "/42/update"), OGS_SBI_HTTP_STATUS_OK, NULL, NO_DECISION);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    forget_sent();
    receive_request("DELETE", session_uri(), NULL, NULL);
    CHECK(find_sent("DELETE", PCF("6") POLICIES "/42") != NULL);
    answer_sent(find_sent("DELETE", PCF("6") POLICIES "/42"), OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && !the_session());
    forget_sent();

    /* PCFs that redirect to each other: the session is not created */
    receive_request("POST", MBS_SESSIONS, create, NULL);
    answer.status = 0;
    for (i = 0; i < 10 && (request = request_to_pcf()); i++)
        answer_sent(request, OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT, i % 2 ? PCF("5") : PCF("6"), NULL);
    CHECK(i < 10 && answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR && !the_session());
    forget_sent();
}

/* TS 29.537 V19.4.0 clause 6.1.3.3.3.1: the MB-SMF does not know what the PCF made of the Update */
static void test_the_policy_is_read_after_an_update_without_answer(void)
{
    ogs_pfcp_session_modification_request_t *mod = NULL;
    smf_mbs_qos_flow_t *flow = NULL;

    create_session(TWO_RULES);
    session_established();

    /* the policy is the one that the session has */
    answer_sent(update_without_answer(), OGS_SBI_HTTP_STATUS_OK, NULL, TWO_RULES);
    CHECK(num_of_pfcp_sent == 0 && !the_session()->pcf_pending && !find_sent("POST", POLICIES "/42/update"));

    /* the PCF took the Update: another bit rate, and only a rule */
    answer_sent(update_without_answer(), OGS_SBI_HTTP_STATUS_OK, NULL,
            DECISION("\"mbsPccRules\":{" RULE("r1", "10", "5001", "video") "},\"mbsQosDecs\":{" VIDEO("4 Mbps") "}"));
    mod = modification();
    CHECK(mod && mod->remove_pdr[0].presence && !mod->remove_pdr[1].presence && !mod->create_pdr[0].presence);
    CHECK(mod && mod->update_qer[0].presence && mbr_of(&mod->update_qer[0].maximum_bitrate) == 4000000);
    CHECK(ogs_list_count(&the_session()->mbs_qos_flow_list) == 1);
    flow = ogs_list_first(&the_session()->mbs_qos_flow_list);
    CHECK(flow && flow->five_qi == 2 && flow->gfbr == 4000000);
    mb_upf_accept_all();

    /* the read fails, or nobody answers it either: what there is stays, and it is not read again */
    answer_sent(update_without_answer(), OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL,
            "{\"status\":404,\"cause\":\"MBS_POLICY_ASSOCIATION_NOT_FOUND\"}");
    CHECK(num_of_pfcp_sent == 0 && !the_session()->pcf_pending);
    forget_sent();
    update_without_answer();
    smf_mbs_pcf_timeout(the_session()->id, the_session()->pcf_serial);
    CHECK(num_of_pfcp_sent == 0 && !the_session()->pcf_pending);

    /* an Update, or the release, does not wait for the read */
    forget_sent();
    update_without_answer();
    update_session("{" CONTEXT "}");
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    /* it is read after the Update */
    CHECK(the_session()->pcf_pending == SMF_MBS_PCF_OP_READ && find_sent("GET", POLICIES "/42"));
    forget_sent();
    update_without_answer();
    release_session();
}

/* An MB-UPF that is being restored has the QoS flows of its Establishment Request */
static void test_the_policy_is_applied_when_the_mb_upf_is_back(void)
{
    sent_request_t *request = NULL;
    ogs_pfcp_session_modification_request_t *mod = NULL;
    static const char *const policy = DECISION("\"mbsPccRules\":{" RULE("r1", "10", "5001", "video") "},"
            "\"mbsQosDecs\":{" VIDEO("4 Mbps") "}");

    create_session(TWO_RULES);
    session_established();
    request = update_without_answer();
    CHECK(smf_mbs_sess_restore_n4mb(the_session()->upf) == OGS_OK && num_of_pfcp_sent == 1);
    answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, policy);
    CHECK(num_of_pfcp_sent == 1 && !the_session()->pcf_pending && ogs_list_count(&the_session()->mbs_qos_flow_list) == 2);
    forget_sent();

    mb_upf_accept_all();
    CHECK(num_of_pfcp_sent == 0 && the_session()->pcf_pending == SMF_MBS_PCF_OP_READ);
    request_to_pcf();
    request = find_sent("GET", POLICIES "/42");
    CHECK(request != NULL);
    ogs_assert(request);
    answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, policy);
    mod = modification();
    CHECK(mod && mod->remove_pdr[0].presence && mod->update_qer[0].presence);
    CHECK(ogs_list_count(&the_session()->mbs_qos_flow_list) == 1 && !the_session()->pcf_pending);
    mb_upf_accept_all();
    release_session();
}

/* An MB-UPF that restarts while the PCF is asked is not told of the new flows: the Update is refused, and the session stays as it was */
static void test_an_update_while_the_mb_upf_restarts(void)
{
    sent_request_t *request = NULL;
    smf_mbs_qos_flow_t *flow = NULL;

    create_session(TWO_RULES);
    session_established();
    CHECK(receive_request("PATCH", session_uri(), UPDATE_5QI("8"), OGS_SBI_CONTENT_PATCH_TYPE) == 0);
    request = find_sent("POST", POLICIES "/42/update");
    CHECK(request != NULL);
    ogs_assert(request);
    CHECK(smf_mbs_sess_restore_n4mb(the_session()->upf) == OGS_OK && num_of_pfcp_sent == 1);
    answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL,
            DECISION("\"mbsPccRules\":{" RULE("r3", "30", "5003", "data") "}"));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR && strstr(answer.body, "SYSTEM_FAILURE"));
    CHECK(ogs_list_count(&the_session()->mbs_qos_flow_list) == 2 && num_of_pfcp_sent == 1);
    check_report("r3", "INACTIVE", "NF_RESOURCES_UNAVAILABLE");

    mb_upf_accept_all();
    CHECK(num_of_pfcp_sent == 0);
    flow = ogs_list_first(&the_session()->mbs_qos_flow_list);
    CHECK(flow && flow->five_qi == 2);
    release_session();
}

/* TS 29.513 V19.7.0 clause 8.6.1: “In addition, PCF information may also be locally configured in the MB-SMF.” */
static void test_the_pcf_of_the_configuration(void)
{
    sent_request_t *request = NULL;

    CHECK(!smf_mbs_pcf_configure("127.0.0.13:7777") && !smf_mbs_pcf_configure("http://127.0.0.13/a"));
    CHECK(!smf_mbs_pcf_configure("http://"));
    CHECK(smf_mbs_pcf_configure(PCF("7")));

    receive_request("POST", MBS_SESSIONS, CREATE_WITH(COMPONENT("1", "\"mbsQoSReq\":{\"5qi\":7}")), NULL);
    CHECK(!find_sent("GET", "/nnrf-disc/v1/nf-instances"));
    request = find_sent("POST", PCF("7") POLICIES);
    CHECK(request != NULL);
    ogs_assert(request);
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, PCF("7") POLICIES "/42", NO_DECISION);
    session_established();
    CHECK(receive_request("PATCH", session_uri(), UPDATE_5QI("8"), OGS_SBI_CONTENT_PATCH_TYPE) == 0);
    answer_sent(find_sent("POST", PCF("7") POLICIES "/42/update"), OGS_SBI_HTTP_STATUS_OK, NULL, NO_DECISION);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    release_session();

    /* nobody is there */
    receive_request("POST", MBS_SESSIONS, CREATE_WITH(COMPONENT("1", "\"mbsQoSReq\":{\"5qi\":7}")), NULL);
    request = find_sent("POST", PCF("7") POLICIES);
    CHECK(request != NULL);
    ogs_assert(request);
    request->cb(OGS_TIMEUP, NULL, request->data);
    handle_events();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT && !the_session());
    forget_sent();
    smf_mbs_pcf_final();
}

/* The NF that was selected for a service of the session is kept in the session, and goes with it */
static void test_nothing_is_left_of_a_session(void)
{
    size_t blocks[2];
    int i;

    for (i = 0; i < 2; i++) {
        create_session(DECISION("\"authMbsSessAmbr\":\"5 Mbps\""));
        session_established();
        release_session();
        smf_tmgi_deallocate(ogs_list_first(&smf_self()->tmgi_list));
        blocks[i] = talloc_total_blocks(__ogs_talloc_core);
    }
    CHECK(blocks[0] == blocks[1]);
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_the_rules_give_the_flows();
    test_a_decision_without_rules();
    test_the_pcf_derives_the_qos();
    test_nobody_derives_the_qos();
    test_binding();
    test_qos_characteristics();
    test_a_new_rule_fails();
    test_no_rule_can_be_installed();
    test_the_answer_of_an_update_changes_the_flows();
    test_a_modification_fails();
    test_removal();
    test_the_mb_upf_refuses();
    test_the_reports_in_a_row();
    test_a_session_ambr_of_several_flows();
    test_charging_data();
    test_metering_method();
    test_another_pcf_serves_the_session();
    test_the_policy_is_read_after_an_update_without_answer();
    test_the_policy_is_applied_when_the_mb_upf_is_back();
    test_an_update_while_the_mb_upf_restarts();
    test_the_pcf_of_the_configuration();
    test_nothing_is_left_of_a_session();
    test_usage_of_the_rating_groups();

    printf("smf-mbs-pcc: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
