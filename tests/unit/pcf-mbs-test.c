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

/*
 * The Npcf_MBSPolicyControl and Npcf_MBSPolicyAuthorization services of the PCF (TS 29.537), with the BSF (TS 29.521) and the UDR
 * (TS 29.519) that they use.
 */
#include "sbi-path.h"
#include "pcf-sm.h"
#include "mbs-qos.h"
#include "mbs-policy.h"

#include "sbi-peer.h"

#define CONFIG_BASE \
    "logger:\n" \
    "  level: fatal\n" \
    "global:\n" \
    "  max:\n" \
    "    ue: 64\n" \
    "pcf:\n" \
    "  sbi:\n" \
    "    server:\n" \
    "      - address: 127.0.0.13\n" \
    "        port: 7777\n" \
    "    client:\n" \
    "      nrf:\n" \
    "        - uri: http://127.0.0.10:7777\n" \
    "  qos_profiles:\n" \
    "    - reference: live\n" \
    "      qos_index: 4\n" \
    "      gbr_downlink: 3000000\n" \
    "      mbr_downlink: 5000000\n" \
    "      precedence: 100\n" \
    "      arp:\n" \
    "        priority_level: 6\n" \
    "        pre_emption_capability: 2\n" \
    "        pre_emption_vulnerability: 1\n" \
    "    - reference: plain\n" \
    "      qos_index: 7\n"

#define CONFIG_POLICY \
    "  mbs:\n" \
    "    default_max_bit_rate: 7000000\n" \
    "    default_arp:\n" \
    "      priority_level: 11\n" \
    "      pre_emption_capability: 1\n" \
    "      pre_emption_vulnerability: 2\n" \
    "    reservation_priority:\n" \
    "      - priority: 16\n" \
    "        arp:\n" \
    "          priority_level: 2\n" \
    "          pre_emption_capability: 2\n" \
    "          pre_emption_vulnerability: 1\n" \
    "    qos_characteristics:\n" \
    "      - qos_index: 200\n" \
    "        resource_type: NON_CRITICAL_GBR\n" \
    "        priority_level: 30\n" \
    "        packet_delay_budget: 150\n" \
    "        packet_error_rate: 1E-4\n" \
    "        averaging_window: 1000\n" \
    "        max_data_burst_volume: 1500\n" \
    "    policy_data:\n" \
    "      - af_app_id: limited\n" \
    "        qos_index: [1, 2, 9]\n" \
    "        max_arp_level: 4\n" \
    "        max_session_ambr: 20000000\n" \
    "        max_gbr: 6000000\n" \
    "      - mbs_session_id:\n" \
    "          ssm:\n" \
    "            source: 10.0.0.1\n" \
    "            destination: 232.1.1.99\n" \
    "        qos_index: [9]\n" \
    "    charging:\n" \
    "      rating_group: 77\n" \
    "      metering_method: VOLUME\n"

#define TMGI(__id) "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"" __id "\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}"
#define SSM(__last) "\"mbsSessionId\":{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1." __last "\"}}}"
#define FLOW(__port) "\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 232.1.1.1 " __port "\"]"
#define COMP(__n, __more) "\"" __n "\":{\"mbsMedCompNum\":" __n "," __more "}"
#define SERV(__comps) "\"mbsServInfo\":{\"mbsMediaComps\":{" __comps "}}"

#define POLICIES "npcf-mbspolicycontrol/v1/mbs-policies"
#define CONTEXTS "npcf-mbspolicyauth/v1/contexts"

static char last_path[200];

/* The path of the resource that the last answer created */
static const char *created(void)
{
    const char *path = strstr(answer.location, "npcf-");

    snprintf(last_path, sizeof(last_path), "%s", path ? path : "none");
    return last_path;
}

static const char *sub(const char *path, const char *more)
{
    static char buf[256];

    snprintf(buf, sizeof(buf), "%s%s", path, more);
    return buf;
}

/* A new MBS policy association; the path of its resource */
static void create(const char *body, char *path)
{
    request("POST", POLICIES, body);
    snprintf(path, 200, "%s", created());
}

static void delete(const char *path)
{
    request("DELETE", path, NULL);
    CHECK(answer.status == 204);
}

static void check_rejected(const char *body, int status, const char *cause)
{
    request("POST", POLICIES, body);
    CHECK(answer.status == status);
    CHECK(!strcmp(answer.content_type, "application/problem+json"));
    CHECK(is_text(answer.body, "cause", cause));
    if (answer.status != status || !is_text(answer.body, "cause", cause))
        fprintf(stderr, "    %s\n", body);
}

/* 201 with the parameters received, the decision and the Location; GET gives the same and DELETE ends the association */
static void test_association_lifecycle(void)
{
    char path[200];

    create("{" TMGI("000001") ",\"dnn\":\"internet\",\"snssai\":{\"sst\":1}," SERV(COMP("1", FLOW("5004") ","
            "\"mbsQoSReq\":{\"5qi\":2,\"guarBitRate\":\"2 Mbps\",\"maxBitRate\":\"4 Mbps\","
            "\"reqMbsArp\":{\"priorityLevel\":5,\"preemptCap\":\"MAY_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}}")) "}", path);
    CHECK(answer.status == 201);
    CHECK(!strncmp(answer.location, "http://127.0.0.13:7777/" POLICIES "/", strlen("http://127.0.0.13:7777/" POLICIES "/")));
    CHECK(is_text(answer.body, "mbsPolicyCtxtData.dnn", "internet"));
    CHECK(is_text(answer.body, "mbsPolicyCtxtData.mbsSessionId.tmgi.mbsServiceId", "000001"));
    CHECK(at(answer.body, "mbsPolicyCtxtData.mbsServInfo.mbsMediaComps.1") != NULL);
    CHECK(!at(answer.body, "suppFeat"));
    CHECK(is_json(answer.body, "mbsPolicies", "{\"mbsPccRules\":{\"pcc-1\":{\"mbsPccRuleId\":\"pcc-1\","
            "\"mbsDlIpFlowInfo\":[\"permit out 17 from 10.0.0.1 to 232.1.1.1 5004\"],\"precedence\":1,\"refMbsQosDec\":[\"qos-1\"]}},"
            "\"mbsQosDecs\":{\"qos-1\":{\"mbsQosId\":\"qos-1\",\"5qi\":2,\"mbrDl\":\"4 Mbps\",\"gbrDl\":\"2 Mbps\","
            "\"arp\":{\"priorityLevel\":5,\"preemptCap\":\"MAY_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}}}}"));

    request("GET", path, NULL);
    CHECK(answer.status == 200 && is_value(answer.body, "mbsPolicies.mbsQosDecs.qos-1.5qi", 2));
    /* TS 29.500 V19.7.1 clause 5.2.9: “ignore the unsupported query parameters” in a GET, and “reject the request” in the others */
    request_with_query("GET", path, "a=1", NULL, NULL);
    CHECK(answer.status == 200);
    request_with_query("DELETE", path, "a=1", NULL, NULL);
    CHECK(answer.status == 400 && is_text(answer.body, "cause", "INVALID_QUERY_PARAM"));
    delete(path);
    request("GET", path, NULL);
    CHECK(answer.status == 404 && is_text(answer.body, "cause", "MBS_POLICY_ASSOCIATION_NOT_FOUND"));
    request("DELETE", path, NULL);
    CHECK(answer.status == 404 && is_text(answer.body, "cause", "MBS_POLICY_ASSOCIATION_NOT_FOUND"));
    request("POST", sub(path, "/update"), "{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}");
    CHECK(answer.status == 404 && is_text(answer.body, "cause", "MBS_POLICY_ASSOCIATION_NOT_FOUND"));

    request("GET", POLICIES, NULL);
    CHECK(answer.status == 405);
    request("DELETE", POLICIES "/1/update", NULL);
    CHECK(answer.status == 405);
    request("GET", POLICIES "/1/other", NULL);
    CHECK(answer.status == 404 && is_text(answer.body, "cause", "RESOURCE_URI_STRUCTURE_NOT_FOUND"));
}

/* TS 29.513 table 7.5.2-1: the 5QI and the bit rates of the media type, of the requested QoS and of the reference */
static void test_qos_derivation(void)
{
    char path[200];

    create("{" TMGI("000002") "," SERV(
            COMP("1", FLOW("5001") ",\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\",\"maxReqMbsBwDl\":\"128 Kbps\",\"minReqMbsBwDl\":\"64 Kbps\"}") ","
            COMP("2", FLOW("5002") ",\"mbsMediaInfo\":{\"mbsMedType\":\"VIDEO\",\"maxReqMbsBwDl\":\"1.5 Mbps\"}") ","
            COMP("3", FLOW("5003") ",\"mbsMediaInfo\":{\"mbsMedType\":\"DATA\",\"maxReqMbsBwDl\":\"1 Mbps\",\"minReqMbsBwDl\":\"1 Mbps\"}") ","
            COMP("4", FLOW("5004") ",\"qosRef\":\"live\"") ","
            COMP("5", FLOW("5005") ",\"mbsQoSReq\":{\"5qi\":200,\"guarBitRate\":\"1 Mbps\",\"averWindow\":1500}") ","
            COMP("6", FLOW("5006") ",\"mbsQoSReq\":{\"5qi\":3,\"guarBitRate\":\"1 Mbps\",\"averWindow\":2000}") ","
            COMP("7", FLOW("5007"))) "}", path);
    CHECK(answer.status == 201);
#define DEC "mbsPolicies.mbsQosDecs."
    CHECK(is_value(answer.body, DEC "qos-1.5qi", 1) && is_text(answer.body, DEC "qos-1.gbrDl", "64 Kbps"));
    CHECK(is_text(answer.body, DEC "qos-1.mbrDl", "128 Kbps"));
    CHECK(is_value(answer.body, DEC "qos-2.5qi", 2) && is_text(answer.body, DEC "qos-2.gbrDl", "1500 Kbps"));
    /* no guaranteed bit rate for a non-GBR 5QI */
    CHECK(is_value(answer.body, DEC "qos-3.5qi", 9) && !at(answer.body, DEC "qos-3.gbrDl") && at(answer.body, DEC "qos-3.mbrDl"));
    CHECK(is_value(answer.body, DEC "qos-4.5qi", 4) && is_text(answer.body, DEC "qos-4.gbrDl", "3 Mbps"));
    CHECK(is_text(answer.body, DEC "qos-4.mbrDl", "5 Mbps") && is_value(answer.body, DEC "qos-4.arp.priorityLevel", 6));
    /* the bit rate and the ARP that the operator configures when the request has none */
    CHECK(is_text(answer.body, DEC "qos-5.mbrDl", "7 Mbps") && is_value(answer.body, DEC "qos-5.arp.priorityLevel", 11));
    /* the averaging window only if it is not that of the 5QI */
    CHECK(is_value(answer.body, DEC "qos-5.averWindow", 1500) && !at(answer.body, DEC "qos-6.averWindow"));
    CHECK(is_value(answer.body, DEC "qos-7.5qi", 9));
    CHECK(is_json(answer.body, "mbsPolicies.mbsQosChars", "{\"200\":{\"5qi\":200,\"resourceType\":\"NON_CRITICAL_GBR\",\"priorityLevel\":30,"
            "\"packetDelayBudget\":150,\"packetErrorRate\":\"1E-4\",\"averWindow\":1000,\"mbsMaxDataBurstVol\":1500}}"));
    CHECK(is_value(answer.body, "mbsPolicies.mbsPccRules.pcc-7.precedence", 7));
    CHECK(!at(answer.body, "mbsPolicies.authMbsSessAmbr"));
    delete(path);
}

/* TS 29.571 table 5.9.4.6-1: the reservation priority of the component takes precedence; the requested ARP goes before it (TS 29.513 table 7.5.2-2) */
static void test_reservation_priority(void)
{
    char path[200];

    create("{" TMGI("000003") ",\"mbsServInfo\":{\"mbsSdfResPrio\":\"PRIO_16\",\"mbsSessionAmbr\":\"10 Mbps\",\"mbsMediaComps\":{"
            COMP("1", FLOW("5001") ",\"mbsMediaInfo\":{\"mbsMedType\":\"DATA\"}") ","
            COMP("2", FLOW("5002") ",\"mbsSdfResPrio\":\"PRIO_1\",\"mbsMediaInfo\":{\"mbsMedType\":\"DATA\"}") ","
            COMP("3", FLOW("5003") ",\"mbsQoSReq\":{\"5qi\":9,\"reqMbsArp\":{\"priorityLevel\":15,\"preemptCap\":\"NOT_PREEMPT\","
            "\"preemptVuln\":\"PREEMPTABLE\"}}") "}}}", path);
    CHECK(answer.status == 201);
    CHECK(is_json(answer.body, DEC "qos-1.arp", "{\"priorityLevel\":2,\"preemptCap\":\"MAY_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}"));
    CHECK(is_value(answer.body, DEC "qos-2.arp.priorityLevel", 11));
    CHECK(is_value(answer.body, DEC "qos-3.arp.priorityLevel", 15));
    CHECK(is_text(answer.body, "mbsPolicies.authMbsSessAmbr", "10 Mbps"));
    delete(path);
}

/* The filters are mandatory in the rule: without them, the only component takes the traffic of the multicast address */
static void test_component_without_filters(void)
{
    char path[200];

    create("{" SSM("7") "," SERV(COMP("1", "\"mbsMediaInfo\":{\"mbsMedType\":\"DATA\"}")) "}", path);
    CHECK(answer.status == 201);
    CHECK(is_json(answer.body, "mbsPolicies.mbsPccRules.pcc-1.mbsDlIpFlowInfo", "[\"permit out ip from 10.0.0.1 to 232.1.1.7\"]"));
    delete(path);
    check_rejected("{" SSM("7") "," SERV(COMP("1", "\"mbsMediaInfo\":{\"mbsMedType\":\"DATA\"}") "," COMP("2", FLOW("5002"))) "}",
            400, "INVALID_MBS_SERVICE_INFO");
}

/* TS 29.537 table 6.1.7.3-1 */
static void test_rejections(void)
{
#define ONE(__more) "{" TMGI("000004") "," SERV(COMP("1", __more)) "}"
#define FILTER(__rule) ONE("\"mbsFlowDescs\":[\"" __rule "\"]")
    check_rejected("[]", 400, "INVALID_MSG_FORMAT");
    check_rejected("{" SERV(COMP("1", FLOW("1"))) "}", 400, "MANDATORY_IE_MISSING");
    check_rejected("{\"mbsSessionId\":{\"nid\":\"000007ed9d5\"}," SERV(COMP("1", FLOW("1"))) "}", 400, "MANDATORY_IE_INCORRECT");
    check_rejected("{" TMGI("00000g") "," SERV(COMP("1", FLOW("1"))) "}", 400, "MANDATORY_IE_INCORRECT");
    check_rejected("{" TMGI("000004") ",\"dnn\":5}", 400, "OPTIONAL_IE_INCORRECT");
    check_rejected("{" TMGI("000004") ",\"suppFeat\":\"1\",\"areaSessPolId\":70000}", 400, "OPTIONAL_IE_INCORRECT");
    /* neither MBS service information nor MBS policies from before */
    check_rejected("{" TMGI("000004") "}", 400, "ERROR_INPUT_PARAMETERS");

    check_rejected("{" TMGI("000004") ",\"mbsServInfo\":{\"mbsMediaComps\":{}}}", 400, "INVALID_MBS_SERVICE_INFO");
    check_rejected("{" TMGI("000004") ",\"mbsServInfo\":{\"mbsMediaComps\":{\"2\":{\"mbsMedCompNum\":1}}}}", 400, "INVALID_MBS_SERVICE_INFO");
    check_rejected(ONE("\"qosRef\":\"none\""), 400, "INVALID_MBS_SERVICE_INFO");
    check_rejected(ONE("\"qosRef\":\"live\",\"mbsMediaInfo\":{}"), 400, "INVALID_MBS_SERVICE_INFO");
    check_rejected(ONE("\"mbsQoSReq\":{\"maxBitRate\":\"1 Mbps\"}"), 400, "INVALID_MBS_SERVICE_INFO");
    check_rejected(ONE("\"mbsQoSReq\":{\"5qi\":1,\"maxBitRate\":\"1Mbps\"}"), 400, "INVALID_MBS_SERVICE_INFO");
    check_rejected(ONE("\"mbsQoSReq\":{\"5qi\":1,\"maxBitRate\":\"1 Mbps\",\"guarBitRate\":\"2 Mbps\"}"), 400, "INVALID_MBS_SERVICE_INFO");
    check_rejected(ONE("\"mbsSdfResPrio\":\"PRIO_17\""), 400, "INVALID_MBS_SERVICE_INFO");
    /* a 5QI that is neither standardized nor configured */
    check_rejected(ONE("\"mbsQoSReq\":{\"5qi\":201}"), 403, "MBS_SERVICE_INFO_NOT_AUTHORIZED");

    check_rejected(FILTER("deny out 17 from 10.0.0.1 to 232.1.1.1 5004"), 400, "FILTER_RESTRICTIONS_NOT_RESPECTED");
    check_rejected(FILTER("permit out 17 from !10.0.0.1 to 232.1.1.1 5004"), 400, "FILTER_RESTRICTIONS_NOT_RESPECTED");
    check_rejected(FILTER("permit out 17 from any to assigned 5004"), 400, "FILTER_RESTRICTIONS_NOT_RESPECTED");
    check_rejected(FILTER("permit out 17 from 10.0.0.1 1-9 to 232.1.1.1 5004"), 400, "FILTER_RESTRICTIONS_NOT_RESPECTED");
    check_rejected(FILTER("permit out 17 from 10.0.0.1 to 232.1.1.1 5004,5005"), 400, "FILTER_RESTRICTIONS_NOT_RESPECTED");
    check_rejected(FILTER("permit out 6 from 10.0.0.1 to 232.1.1.1 5004 established"), 400, "FILTER_RESTRICTIONS_NOT_RESPECTED");
    check_rejected(FILTER("permit in 17 from 10.0.0.1 to 232.1.1.1 5004"), 400, "INVALID_MBS_SERVICE_INFO");
    check_rejected(FILTER("permit out 17 from 10.0.0.300 to 232.1.1.1 5004"), 400, "INVALID_MBS_SERVICE_INFO");
    check_rejected(FILTER("permit out 17 from 10.0.0.1/33 to 232.1.1.1 5004"), 400, "INVALID_MBS_SERVICE_INFO");
    check_rejected(FILTER("permit out 17 from 10.0.0.1 to 232.1.1.1 70000"), 400, "INVALID_MBS_SERVICE_INFO");
    check_rejected(FILTER("permit out 17 from 10.0.0.1"), 400, "INVALID_MBS_SERVICE_INFO");
}

/* The MBS session policy control data: allowed 5QIs, highest ARP, Session-AMBR and aggregated GBR; TS 29.537 table 6.1.6.2.12-1 */
static void test_policy_control_data(void)
{
#define LIMITED(__top, __comps) "{" TMGI("000005") ",\"mbsServInfo\":{\"afAppId\":\"limited\"," __top "\"mbsMediaComps\":{" __comps "}}}"
    char path[200];

    check_rejected(LIMITED("", COMP("1", "\"mbsQoSReq\":{\"5qi\":3,\"maxBitRate\":\"1 Mbps\"}")), 403, "MBS_SERVICE_INFO_NOT_AUTHORIZED");
    CHECK(!at(answer.body, "accMaxMbsBw"));
    check_rejected(LIMITED("\"mbsSdfResPrio\":\"PRIO_16\",", COMP("1", FLOW("1"))), 403, "MBS_SERVICE_INFO_NOT_AUTHORIZED");
    check_rejected(LIMITED("\"mbsSessionAmbr\":\"21 Mbps\",", COMP("1", FLOW("1"))), 403, "MBS_SERVICE_INFO_NOT_AUTHORIZED");
    CHECK(is_text(answer.body, "accMaxMbsBw", "20 Mbps"));
    check_rejected(LIMITED("", COMP("1", FLOW("1") ",\"mbsQoSReq\":{\"5qi\":1,\"guarBitRate\":\"4 Mbps\"}") ","
            COMP("2", FLOW("2") ",\"mbsQoSReq\":{\"5qi\":2,\"guarBitRate\":\"4 Mbps\"}")), 403, "MBS_SERVICE_INFO_NOT_AUTHORIZED");
    CHECK(is_text(answer.body, "accMaxMbsBw", "6 Mbps") && is_value(answer.body, "status", 403));

    create(LIMITED("", COMP("1", FLOW("1") ",\"mbsQoSReq\":{\"5qi\":1,\"guarBitRate\":\"6 Mbps\"}")), path);
    CHECK(answer.status == 201 && is_text(answer.body, "mbsPolicies.authMbsSessAmbr", "20 Mbps"));
    delete(path);

    /* those of the MBS Session ID go before those of the application */
    check_rejected("{" SSM("99") ",\"mbsServInfo\":{\"afAppId\":\"limited\",\"mbsMediaComps\":{"
            COMP("1", "\"mbsQoSReq\":{\"5qi\":1,\"guarBitRate\":\"1 Mbps\"}") "}}}", 403, "MBS_SERVICE_INFO_NOT_AUTHORIZED");
}

/* TS 29.537 clause 6.1.8: suppFeat has the features that both support, and the MBS charging data needs 5MBS2 */
static void test_feature_negotiation(void)
{
    char path[200];

    create("{" TMGI("000006") ",\"suppFeat\":\"7\",\"areaSessPolId\":3," SERV(COMP("1", FLOW("1"))) "}", path);
    CHECK(answer.status == 201 && is_text(answer.body, "suppFeat", "3"));
    CHECK(is_value(answer.body, "mbsPolicyCtxtData.areaSessPolId", 3));
    CHECK(is_json(answer.body, "mbsPolicies.mbsPccRules.pcc-1.refMbsChgData", "[\"chg-1\"]"));
    CHECK(is_json(answer.body, "mbsPolicies.mbsChargingData", "{\"chg-1\":{\"mbsChgId\":\"chg-1\",\"mbsRatingGrp\":77,\"meteringMethod\":\"VOLUME\"}}"));
    delete(path);
    create("{" TMGI("000006") ",\"suppFeat\":\"0\",\"areaSessPolId\":3," SERV(COMP("1", FLOW("1"))) "}", path);
    CHECK(answer.status == 201 && is_text(answer.body, "suppFeat", "0"));
    CHECK(!at(answer.body, "mbsPolicyCtxtData.areaSessPolId"));
    CHECK(!at(answer.body, "mbsPolicies.mbsChargingData") && !at(answer.body, "mbsPolicies.mbsPccRules.pcc-1.refMbsChgData"));
    delete(path);
}

/* TS 29.537 clause 5.2.3.2: the answer to an Update has what is new or changes, and null for a rule that is removed */
static void test_update(void)
{
    char path[200];

    create("{" TMGI("000007") "," SERV(COMP("1", FLOW("1")) "," COMP("2", FLOW("2")) "," COMP("3", FLOW("3"))) "}", path);
    CHECK(answer.status == 201);

    request("POST", sub(path, "/update"), "{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]," SERV(
            COMP("1", FLOW("1")) "," COMP("2", FLOW("22")) "," COMP("4", FLOW("4"))) "}");
    CHECK(answer.status == 200);
    CHECK(!answer.location[0]);
    CHECK(!at(answer.body, "mbsPolicies.mbsPccRules.pcc-1"));
    CHECK(is_json(answer.body, "mbsPolicies.mbsPccRules.pcc-2.mbsDlIpFlowInfo", "[\"permit out 17 from 10.0.0.1 to 232.1.1.1 22\"]"));
    CHECK(is_value(answer.body, "mbsPolicies.mbsPccRules.pcc-2.precedence", 2));
    CHECK(cJSON_IsNull(at(answer.body, "mbsPolicies.mbsPccRules.pcc-3")));
    CHECK(is_value(answer.body, "mbsPolicies.mbsPccRules.pcc-4.precedence", 4));
    CHECK(!at(answer.body, "mbsPolicies.mbsQosDecs.qos-1") && at(answer.body, "mbsPolicies.mbsQosDecs.qos-4"));
    CHECK(at(answer.body, "mbsPolicyCtxtData.mbsServInfo.mbsMediaComps.4") && !at(answer.body, "mbsPolicyCtxtData.mbsServInfo.mbsMediaComps.3"));

    /* the resource has the complete decision; the QoS decision of the rule that was removed stays */
    request("GET", path, NULL);
    CHECK(cJSON_GetArraySize(at(answer.body, "mbsPolicies.mbsPccRules")) == 3 && !at(answer.body, "mbsPolicies.mbsPccRules.pcc-3"));
    CHECK(at(answer.body, "mbsPolicies.mbsQosDecs.qos-3") != NULL);

    /* nothing changes */
    request("POST", sub(path, "/update"), "{" SERV(COMP("1", FLOW("1")) "," COMP("2", FLOW("22")) "," COMP("4", FLOW("4"))) "}");
    CHECK(answer.status == 200 && !at(answer.body, "mbsPolicies") && at(answer.body, "mbsPolicyCtxtData"));

    /* what is rejected leaves the association as it was */
    request("POST", sub(path, "/update"), "{" SERV(COMP("1", "\"qosRef\":\"none\"")) "}");
    CHECK(answer.status == 400 && is_text(answer.body, "cause", "INVALID_MBS_SERVICE_INFO"));
    request("POST", sub(path, "/update"), "{\"mbsErrorReport\":{\"mbsReports\":[{\"mbsPccRuleIds\":[1]}]}}");
    CHECK(answer.status == 400 && is_text(answer.body, "cause", "OPTIONAL_IE_INCORRECT"));
    request("GET", path, NULL);
    CHECK(cJSON_GetArraySize(at(answer.body, "mbsPolicies.mbsPccRules")) == 3);
    delete(path);
}

/* TS 29.537 clause 5.2.4.1 */
static void test_error_report(void)
{
    char path[200];

    create("{" TMGI("000008") "," SERV(COMP("1", FLOW("1")) "," COMP("2", FLOW("2"))) "}", path);
    request("POST", sub(path, "/update"), "{\"mbsErrorReport\":{\"mbsReports\":[{\"mbsPccRuleIds\":[\"pcc-2\",\"other\"],"
            "\"mbsPccRuleStatus\":\"INACTIVE\",\"failureCode\":\"RESOURCE_ALLOCATION_FAILURE\"}]}}");
    CHECK(answer.status == 200 && !at(answer.body, "mbsPolicies"));
    request("GET", path, NULL);
    CHECK(at(answer.body, "mbsPolicies.mbsPccRules.pcc-1") && !at(answer.body, "mbsPolicies.mbsPccRules.pcc-2"));

    /* it is not provisioned again as it was, however many times it is asked for, and there is nothing to remove in the MB-SMF */
    request("POST", sub(path, "/update"), "{" SERV(COMP("1", FLOW("1")) "," COMP("2", FLOW("2"))) "}");
    CHECK(answer.status == 200 && !at(answer.body, "mbsPolicies"));
    request("POST", sub(path, "/update"), "{" SERV(COMP("1", FLOW("1")) "," COMP("2", FLOW("2"))) "}");
    CHECK(answer.status == 200 && !at(answer.body, "mbsPolicies"));
    request("POST", sub(path, "/update"), "{" SERV(COMP("1", FLOW("1"))) "}");
    CHECK(answer.status == 200 && !at(answer.body, "mbsPolicies"));
    /* the application takes it out and puts it again: it is a new rule, also with the same content */
    request("POST", sub(path, "/update"), "{" SERV(COMP("1", FLOW("1")) "," COMP("2", FLOW("2"))) "}");
    CHECK(at(answer.body, "mbsPolicies.mbsPccRules.pcc-2") != NULL);
    request("POST", sub(path, "/update"), "{\"mbsErrorReport\":{\"mbsReports\":[{\"mbsPccRuleIds\":[\"pcc-2\"],\"mbsPccRuleStatus\":\"INACTIVE\"}]}}");
    /* with another content it is a new rule */
    request("POST", sub(path, "/update"), "{" SERV(COMP("1", FLOW("1")) "," COMP("2", FLOW("22"))) "}");
    CHECK(at(answer.body, "mbsPolicies.mbsPccRules.pcc-2") != NULL);

    /* the modification of an active rule fails: the MB-SMF keeps the version that it had */
    request("POST", sub(path, "/update"), "{" SERV(COMP("1", FLOW("11") ",\"mbsQoSReq\":{\"5qi\":5}") "," COMP("2", FLOW("22"))) "}");
    CHECK(at(answer.body, "mbsPolicies.mbsPccRules.pcc-1") != NULL && is_value(answer.body, "mbsPolicies.mbsQosDecs.qos-1.5qi", 5));
    /* an update that changes nothing in between does not take the place of that version */
    request("POST", sub(path, "/update"), "{" SERV(COMP("1", FLOW("11") ",\"mbsQoSReq\":{\"5qi\":5}") "," COMP("2", FLOW("22"))) "}");
    CHECK(answer.status == 200 && !at(answer.body, "mbsPolicies"));
    request("POST", sub(path, "/update"), "{\"mbsErrorReport\":{\"mbsReports\":[{\"mbsPccRuleIds\":[\"pcc-1\"],"
            "\"mbsPccRuleStatus\":\"ACTIVE\",\"failureCode\":\"NF_RESOURCES_UNAVAILABLE\"}]}}");
    CHECK(answer.status == 200);
    request("GET", path, NULL);
    CHECK(is_json(answer.body, "mbsPolicies.mbsPccRules.pcc-1.mbsDlIpFlowInfo", "[\"permit out 17 from 10.0.0.1 to 232.1.1.1 1\"]"));
    CHECK(is_value(answer.body, "mbsPolicies.mbsQosDecs.qos-1.5qi", 9));
    delete(path);
}

/* The answer to the report of a failure of pcc-1 */
static int parse_mbs(const char *yaml);

static void report_failure(const char *path, const char *status, const char *code)
{
    char body[256];

    snprintf(body, sizeof(body), "{\"mbsErrorReport\":{\"mbsReports\":[{\"mbsPccRuleIds\":[\"pcc-1\"],"
            "\"mbsPccRuleStatus\":\"%s\",\"failureCode\":\"%s\"}]}}", status, code);
    request("POST", sub(path, "/update"), body);
    CHECK(answer.status == 200);
}

/* TS 29.537 V19.4.0 clause 5.2.4.1: “Depending on the value of the "failureCode" attribute, the PCF may decide on the necessary updates to be applied to the MBS Policy Decision, if any, including whether to retain, re-install, modify or remove the existing MBS PCC rule(s), or any other action applies.” */
static void test_reaction_to_a_failure(void)
{
    static const char *invalid[] = {
        "    - failure_code: OTHER\n      action: remove\n",
        "    - failure_code: NF_MALFUNCTION\n",
        "    - failure_code: NF_MALFUNCTION\n      action: wait\n",
        "    - failure_code: NF_MALFUNCTION\n      action: reinstall\n      attempts: 11\n",
        "    - failure_code: NF_MALFUNCTION\n      action: remove\n      attempts: 1\n",
        "    - failure_code: NF_MALFUNCTION\n      action: modify\n",
        "    - failure_code: NF_MALFUNCTION\n      action: remove\n      qos_reference: live\n",
    };
    char path[200], config[300];
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(invalid); i++) {
        snprintf(config, sizeof(config), "mbs:\n  failure_handling:\n%s", invalid[i]);
        CHECK(parse_mbs(config) != OGS_OK);
    }
    CHECK(parse_mbs("mbs:\n  failure_handling:\n    - failure_code: NF_MALFUNCTION\n      action: modify\n      qos_reference: other\n") ==
            OGS_OK && !pcf_mbs_check_config());
    CHECK(parse_mbs("mbs:\n"
                "  default_arp:\n    priority_level: 11\n    pre_emption_capability: 1\n    pre_emption_vulnerability: 2\n"
                "  failure_handling:\n"
                "    - failure_code: NF_RESOURCES_UNAVAILABLE\n      action: reinstall\n      attempts: 2\n"
                "    - failure_code: RESOURCE_ALLOCATION_FAILURE\n      action: modify\n      qos_reference: live\n"
                "    - failure_code: MBS_QOS_VALIDATION_FAILURE\n      action: remove\n"
                "    - failure_code: NF_MALFUNCTION\n      action: modify\n      qos_reference: plain\n"
                "    - failure_code: NO_MBS_QOS_FLOW\n      action: retain\n") == OGS_OK && pcf_mbs_check_config());

#define RULE "mbsPolicies.mbsPccRules.pcc-1"
#define QOS "mbsPolicies.mbsQosDecs.qos-1"
#define ONE_RULE(__port, __more) "{" TMGI("00000e") "," SERV(COMP("1", FLOW(__port) __more) "," COMP("2", FLOW("2"))) "}"
#define UPDATE(__port, __more) request("POST", sub(path, "/update"), \
        "{" SERV(COMP("1", FLOW(__port) __more) "," COMP("2", FLOW("2"))) "}")
    /* it is installed again twice */
    create(ONE_RULE("1", ""), path);
    for (i = 0; i < 2; i++) {
        report_failure(path, "INACTIVE", "NF_RESOURCES_UNAVAILABLE");
        CHECK(at(answer.body, RULE ".mbsPccRuleId") && is_value(answer.body, QOS ".5qi", 9));
        CHECK(!at(answer.body, "mbsPolicies.mbsPccRules.pcc-2"));
    }
    request("GET", path, NULL);
    CHECK(at(answer.body, RULE ".mbsPccRuleId") != NULL);
    report_failure(path, "INACTIVE", "NF_RESOURCES_UNAVAILABLE");
    CHECK(!at(answer.body, "mbsPolicies"));
    UPDATE("1", "");
    CHECK(answer.status == 200 && !at(answer.body, "mbsPolicies"));
    /* another version has its own attempts; its modification fails and the earlier version is active */
    UPDATE("11", "");
    CHECK(at(answer.body, RULE ".mbsPccRuleId") != NULL);
    UPDATE("12", "");
    report_failure(path, "ACTIVE", "NF_RESOURCES_UNAVAILABLE");
    CHECK(is_json(answer.body, RULE ".mbsDlIpFlowInfo", "[\"permit out 17 from 10.0.0.1 to 232.1.1.1 12\"]"));
    report_failure(path, "ACTIVE", "NO_MBS_QOS_FLOW");
    CHECK(!at(answer.body, "mbsPolicies"));
    request("GET", path, NULL);
    CHECK(is_json(answer.body, RULE ".mbsDlIpFlowInfo", "[\"permit out 17 from 10.0.0.1 to 232.1.1.1 11\"]"));
    /* the report comes with other information for the rule */
    request("POST", sub(path, "/update"), "{" SERV(COMP("1", FLOW("13"))) ",\"mbsErrorReport\":{\"mbsReports\":[{"
            "\"mbsPccRuleIds\":[\"pcc-1\"],\"mbsPccRuleStatus\":\"INACTIVE\",\"failureCode\":\"RESOURCE_ALLOCATION_FAILURE\"}]}}");
    CHECK(is_json(answer.body, RULE ".mbsDlIpFlowInfo", "[\"permit out 17 from 10.0.0.1 to 232.1.1.1 13\"]"));
    CHECK(is_value(answer.body, QOS ".5qi", 9));
    delete(path);

    /* once, with the QoS of the reference, that stays while the MBS service information is the same */
    create(ONE_RULE("1", ",\"mbsQoSReq\":{\"5qi\":2,\"guarBitRate\":\"9 Mbps\"}"), path);
    report_failure(path, "INACTIVE", "RESOURCE_ALLOCATION_FAILURE");
    CHECK(at(answer.body, RULE ".mbsPccRuleId") && is_value(answer.body, QOS ".5qi", 4) && is_text(answer.body, QOS ".gbrDl", "3 Mbps"));
    CHECK(is_text(answer.body, QOS ".mbsQosId", "qos-1") && is_value(answer.body, QOS ".arp.priorityLevel", 6));
    UPDATE("1", ",\"mbsQoSReq\":{\"5qi\":2,\"guarBitRate\":\"9 Mbps\"}");
    CHECK(answer.status == 200 && !at(answer.body, "mbsPolicies"));
    request("GET", path, NULL);
    CHECK(at(answer.body, RULE ".mbsPccRuleId") && is_value(answer.body, QOS ".5qi", 4));
    report_failure(path, "INACTIVE", "RESOURCE_ALLOCATION_FAILURE");
    CHECK(!at(answer.body, "mbsPolicies"));
    UPDATE("1", ",\"mbsQoSReq\":{\"5qi\":2,\"guarBitRate\":\"9 Mbps\"}");
    CHECK(answer.status == 200 && !at(answer.body, "mbsPolicies"));
    request("GET", path, NULL);
    CHECK(!at(answer.body, RULE) && at(answer.body, "mbsPolicies.mbsPccRules.pcc-2"));

    /* an active rule is taken out of the MB-SMF, and an inactive one is not there */
    UPDATE("1", "");
    CHECK(at(answer.body, RULE ".mbsPccRuleId") != NULL);
    UPDATE("2", "");
    report_failure(path, "ACTIVE", "MBS_QOS_VALIDATION_FAILURE");
    CHECK(cJSON_IsNull(at(answer.body, RULE)));
    UPDATE("2", "");
    CHECK(answer.status == 200 && !at(answer.body, "mbsPolicies"));
    UPDATE("3", "");
    CHECK(at(answer.body, RULE ".mbsPccRuleId") != NULL);
    report_failure(path, "INACTIVE", "MBS_QOS_VALIDATION_FAILURE");
    CHECK(!at(answer.body, "mbsPolicies"));
    delete(path);

    /* the bit rate and the ARP that the reference does not have are those of the rule */
    create(ONE_RULE("1", ",\"mbsQoSReq\":{\"5qi\":2,\"maxBitRate\":\"4 Mbps\",\"guarBitRate\":\"2 Mbps\"}"), path);
    report_failure(path, "INACTIVE", "NF_MALFUNCTION");
    CHECK(is_value(answer.body, QOS ".5qi", 7) && is_text(answer.body, QOS ".mbrDl", "4 Mbps"));
    CHECK(is_value(answer.body, QOS ".arp.priorityLevel", 11));
    delete(path);
#undef RULE
#undef QOS
#undef ONE_RULE
#undef UPDATE
}

/* An MB-SMF that asks again has lost the earlier association; an instance of a location-dependent service has its own */
static void test_repeated_create(void)
{
    char first[200], second[200], area1[200], area2[200];

    create("{" TMGI("000009") "," SERV(COMP("1", FLOW("1"))) "}", first);
    create("{" TMGI("000009") "," SERV(COMP("1", FLOW("1"))) "}", second);
    CHECK(answer.status == 201 && strcmp(first, second));
    create("{" TMGI("000009") ",\"suppFeat\":\"1\",\"areaSessPolId\":1," SERV(COMP("1", FLOW("1"))) "}", area1);
    create("{" TMGI("000009") ",\"suppFeat\":\"1\",\"areaSessPolId\":2," SERV(COMP("1", FLOW("1"))) "}", area2);
    request("GET", first, NULL);
    CHECK(answer.status == 404);
    delete(second);
    delete(area1);
    delete(area2);
}

/* The policies that the AF, the NEF or the MBSF had authorized go to the MB-SMF that asks without MBS service information */
static void test_authorization(void)
{
    char context[200], newer[200], policy[200];

    request("POST", CONTEXTS, "{" TMGI("00000a") ",\"dnn\":\"mbs\",\"contactPcfInd\":true," SERV(COMP("1", FLOW("1"))) "}");
    CHECK(answer.status == 201 && !strncmp(answer.location, "http://127.0.0.13:7777/" CONTEXTS "/", 47));
    snprintf(context, sizeof(context), "%s", created());
    CHECK(is_text(answer.body, "dnn", "mbs") && at(answer.body, "mbsServInfo.mbsMediaComps.1"));
    CHECK(!at(answer.body, "areaSessPolId") && !at(answer.body, "contactPcfInd") && !at(answer.body, "suppFeat"));

    create("{" TMGI("00000A") "}", policy);
    CHECK(answer.status == 201 && at(answer.body, "mbsPolicies.mbsPccRules.pcc-1") && !at(answer.body, "mbsPolicyCtxtData.mbsServInfo"));

    /* a change: the consumer is told to have the MB-SMF contact the PCF, which then gives what changed, once */
    request("PATCH", context, "{\"mbsServInfo\":{\"mbsMediaComps\":{\"2\":{\"mbsMedCompNum\":2," FLOW("2") "}}}}");
    CHECK(answer.status == 200 && cJSON_IsTrue(at(answer.body, "contactPcfInd")));
    CHECK(at(answer.body, "mbsServInfo.mbsMediaComps.1") && at(answer.body, "mbsServInfo.mbsMediaComps.2"));
    request("GET", context, NULL);
    CHECK(answer.status == 200 && !at(answer.body, "contactPcfInd") && at(answer.body, "mbsServInfo.mbsMediaComps.2"));
    request("POST", sub(policy, "/update"), "{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}");
    CHECK(answer.status == 200 && at(answer.body, "mbsPolicies.mbsPccRules.pcc-2") && !at(answer.body, "mbsPolicies.mbsPccRules.pcc-1"));
    request("POST", sub(policy, "/update"), "{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}");
    CHECK(answer.status == 200 && !at(answer.body, "mbsPolicies"));

    /* null removes a media component; without a change there is nothing to contact the PCF for */
    request("PATCH", context, "{\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":null}}}");
    CHECK(answer.status == 200 && cJSON_IsTrue(at(answer.body, "contactPcfInd")) && !at(answer.body, "mbsServInfo.mbsMediaComps.1"));
    request("PATCH", context, "{\"mbsServInfo\":{\"mbsMediaComps\":{\"2\":{\"mbsMedCompNum\":2}}}}");
    CHECK(answer.status == 200 && !at(answer.body, "contactPcfInd"));
    request("PATCH", context, "{\"mbsServInfo\":{\"mbsMediaComps\":{\"2\":{\"qosRef\":\"none\"}}}}");
    CHECK(answer.status == 400 && is_text(answer.body, "cause", "INVALID_MBS_SERVICE_INFO"));
    request("GET", context, NULL);
    CHECK(!at(answer.body, "mbsServInfo.mbsMediaComps.2.qosRef"));

    /* the context that changed last is the one that applies; when it goes, the other one */
    request("POST", CONTEXTS, "{" TMGI("00000a") "," SERV(COMP("5", FLOW("5"))) "}");
    snprintf(newer, sizeof(newer), "%s", created());
    request("POST", sub(policy, "/update"), "{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}");
    CHECK(at(answer.body, "mbsPolicies.mbsPccRules.pcc-5") && cJSON_IsNull(at(answer.body, "mbsPolicies.mbsPccRules.pcc-2")));
    delete(newer);
    request("POST", sub(policy, "/update"), "{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}");
    CHECK(at(answer.body, "mbsPolicies.mbsPccRules.pcc-2") && cJSON_IsNull(at(answer.body, "mbsPolicies.mbsPccRules.pcc-5")));

    delete(context);
    request("GET", context, NULL);
    CHECK(answer.status == 404 && is_text(answer.body, "cause", "MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND"));
    request("PATCH", context, "{}");
    CHECK(answer.status == 404 && is_text(answer.body, "cause", "MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND"));
    delete(policy);
    request("PUT", context, "{}");
    CHECK(answer.status == 405);

    request("POST", CONTEXTS, "{" TMGI("00000a") "," SERV(COMP("1", "\"mbsQoSReq\":{\"5qi\":201}")) "}");
    CHECK(answer.status == 403 && is_text(answer.body, "cause", "MBS_SERVICE_INFO_NOT_AUTHORIZED"));
}

/* TS 29.537 clause 5.3.2.2.2: an Area Session Policy ID for each instance, by which the MB-SMF gets its policies */
static void test_location_dependent(void)
{
    char one[200], two[200], policy[200];
    int id;
    char body[256];

    request("POST", CONTEXTS, "{" TMGI("00000b") ",\"suppFeat\":\"1\",\"reqForLocDepMbs\":true," SERV(COMP("1", FLOW("1"))) "}");
    snprintf(one, sizeof(one), "%s", created());
    CHECK(answer.status == 201 && is_value(answer.body, "areaSessPolId", 1) && !at(answer.body, "reqForLocDepMbs"));
    CHECK(is_text(answer.body, "suppFeat", "1"));
    request("POST", CONTEXTS, "{" TMGI("00000b") ",\"suppFeat\":\"1\",\"reqForLocDepMbs\":true," SERV(COMP("2", FLOW("2"))) "}");
    snprintf(two, sizeof(two), "%s", created());
    CHECK(answer.status == 201 && cJSON_IsNumber(at(answer.body, "areaSessPolId")));
    id = at(answer.body, "areaSessPolId") ? at(answer.body, "areaSessPolId")->valueint : 0;
    CHECK(id != 1);

    snprintf(body, sizeof(body), "{" TMGI("00000b") ",\"suppFeat\":\"1\",\"areaSessPolId\":%d}", id);
    create(body, policy);
    CHECK(answer.status == 201 && at(answer.body, "mbsPolicies.mbsPccRules.pcc-2") && !at(answer.body, "mbsPolicies.mbsPccRules.pcc-1"));
    check_rejected("{" TMGI("00000b") ",\"suppFeat\":\"1\",\"areaSessPolId\":500}", 400, "ERROR_INPUT_PARAMETERS");
    check_rejected("{" TMGI("00000b") "}", 400, "ERROR_INPUT_PARAMETERS");
    delete(policy);
    delete(one);
    delete(two);

    /* the identifier of an MBS policy association of the MB-SMF is not given to another instance */
    create("{" TMGI("00000b") ",\"suppFeat\":\"1\",\"areaSessPolId\":1," SERV(COMP("1", FLOW("1"))) "}", policy);
    request("POST", CONTEXTS, "{" TMGI("00000b") ",\"suppFeat\":\"1\",\"reqForLocDepMbs\":true," SERV(COMP("1", FLOW("1"))) "}");
    CHECK(answer.status == 201 && is_value(answer.body, "areaSessPolId", 2));
    delete(created());
    delete(policy);

    /* without the feature the indication is not taken into account */
    request("POST", CONTEXTS, "{" TMGI("00000b") ",\"reqForLocDepMbs\":true," SERV(COMP("1", FLOW("1"))) "}");
    CHECK(answer.status == 201 && !at(answer.body, "areaSessPolId") && !at(answer.body, "reqForLocDepMbs"));
    delete(created());
}

static int parse_mbs(const char *yaml)
{
    yaml_parser_t parser;
    yaml_document_t document;
    ogs_yaml_iter_t iter;
    int rv;

    ogs_assert(yaml_parser_initialize(&parser));
    yaml_parser_set_input_string(&parser, (const unsigned char *)yaml, strlen(yaml));
    ogs_assert(yaml_parser_load(&parser, &document));
    ogs_yaml_iter_init(&iter, &document);
    ogs_assert(ogs_yaml_iter_next(&iter));
    rv = pcf_mbs_parse_config(&iter);
    yaml_document_delete(&document);
    yaml_parser_delete(&parser);
    return rv;
}

/* The TMGI and the multicast address name the same MBS session once a consumer gives both */
static void test_two_identities(void)
{
    static const char *const known[] = { "{" TMGI("00000d") ",", "{" SSM("70") "," }, *const other[] = { "{" SSM("70") "}", "{" TMGI("00000d") "}" };
    char one[200], two[200], policy[200], body[600];
    int i;

    for (i = 0; i < 2; i++) {
        check_rejected(other[i], 400, "ERROR_INPUT_PARAMETERS");
        snprintf(body, sizeof(body), "%s%s}", known[i], SERV(COMP("1", FLOW("1"))));
        request("POST", CONTEXTS, body);
        snprintf(one, sizeof(one), "%s", created());
        request("POST", CONTEXTS, "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"00000d\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}},"
                "\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.70\"}}}," SERV(COMP("2", FLOW("2"))) "}");
        snprintf(two, sizeof(two), "%s", created());
        delete(two);
        create(other[i], policy);
        CHECK(answer.status == 201 && at(answer.body, "mbsPolicies.mbsPccRules.pcc-1"));
        delete(policy);
        delete(one);
    }
}

static void test_configuration(void)
{
    char path[200];

    /* the rest of the tests use the defaults: no BSF, no UDR, no limits, no charging */
    CHECK(parse_mbs("mbs:\n  bsf: maybe\n") != OGS_OK);
    CHECK(parse_mbs("mbs:\n  other: 1\n") != OGS_OK);
    CHECK(parse_mbs("mbs:\n  default_max_bit_rate: 0\n") != OGS_OK);
    CHECK(parse_mbs("mbs:\n  default_arp:\n    priority_level: 16\n    pre_emption_capability: 1\n    pre_emption_vulnerability: 1\n") != OGS_OK);
    CHECK(parse_mbs("mbs:\n  reservation_priority:\n    - priority: 17\n") != OGS_OK);
    CHECK(parse_mbs("mbs:\n  policy_data:\n    - qos_index: [0]\n") != OGS_OK);
    CHECK(parse_mbs("mbs:\n  policy_data:\n    - mbs_session_id:\n        ssm:\n          source: 10.0.0.1\n") != OGS_OK);
    CHECK(parse_mbs("mbs:\n  charging:\n    rating_group: 1\n    metering_method: TIME\n") != OGS_OK);
    CHECK(parse_mbs("mbs:\n  qos_characteristics:\n    - qos_index: 9\n      resource_type: NON_GBR\n      priority_level: 1\n"
            "      packet_delay_budget: 100\n      packet_error_rate: 1E-2\n      max_data_burst_volume: 1\n") != OGS_OK);
    CHECK(parse_mbs("mbs:\n  qos_characteristics:\n    - qos_index: 201\n      resource_type: NON_GBR\n      priority_level: 1\n"
            "      packet_delay_budget: 100\n      packet_error_rate: 1E-2\n      max_data_burst_volume: 1\n") == OGS_OK);

    CHECK(parse_mbs("mbs:\n  policy_data_required: true\n  policy_data:\n    - af_app_id: known\n") == OGS_OK);
    check_rejected("{" TMGI("00000c") "," SERV(COMP("1", FLOW("1"))) "}", 403, "MBS_POLICY_CONTEXT_DENIED");
    create("{" TMGI("00000c") ",\"mbsServInfo\":{\"afAppId\":\"known\",\"mbsMediaComps\":{" COMP("1", FLOW("1")) "}}}", path);
    CHECK(answer.status == 201 && is_value(answer.body, DEC "qos-1.arp.priorityLevel", 9) && !at(answer.body, DEC "qos-1.mbrDl"));
    delete(path);

    /* the entry for any MBS session is for those that have no other */
    CHECK(parse_mbs("mbs:\n  policy_data:\n    - max_session_ambr: 1000000\n    - af_app_id: known\n      max_session_ambr: 2000000\n") == OGS_OK);
    create("{" TMGI("00000c") "," SERV(COMP("1", FLOW("1"))) "}", path);
    CHECK(is_text(answer.body, "mbsPolicies.authMbsSessAmbr", "1 Mbps"));
    delete(path);
    create("{" TMGI("00000c") ",\"mbsServInfo\":{\"afAppId\":\"known\",\"mbsMediaComps\":{" COMP("1", FLOW("1")) "}}}", path);
    CHECK(is_text(answer.body, "mbsPolicies.authMbsSessAmbr", "2 Mbps"));
    delete(path);
}

/* TS 29.537 V19.4.0 table 6.1.6.2.8-1: “This attribute is applicable only when a value different from the standardized 5QI values, defined in table 5.7.4-1 3GPP TS 23.501 [2], is provided.” (NOTE 1) */
static void test_changed_standardized_qos(void)
{
    char path[200];

    CHECK(parse_mbs("mbs:\n  standardized_qos:\n    - qos_index: 200\n      priority_level: 1\n") != OGS_OK);
    CHECK(parse_mbs("mbs:\n  standardized_qos:\n    - qos_index: 9\n") != OGS_OK);
    CHECK(parse_mbs("mbs:\n  standardized_qos:\n    - qos_index: 9\n      priority_level: 128\n") != OGS_OK);
    CHECK(parse_mbs("mbs:\n  standardized_qos:\n    - qos_index: 9\n      averaging_window: 1000\n") != OGS_OK);
    CHECK(parse_mbs("mbs:\n  standardized_qos:\n    - qos_index: 2\n      max_data_burst_volume: 1000\n") != OGS_OK);
    CHECK(parse_mbs("mbs:\n  standardized_qos:\n"
                "    - qos_index: 9\n      priority_level: 33\n"
                "    - qos_index: 2\n      priority_level: 40\n      averaging_window: 1000\n"
                "    - qos_index: 4\n      averaging_window: 2000\n"
                "    - qos_index: 82\n      priority_level: 20\n      averaging_window: 500\n      max_data_burst_volume: 600\n"
                "    - qos_index: 90\n      priority_level: 24\n      max_data_burst_volume: 63000\n") == OGS_OK);

#define REQ(__n, __qos) COMP(#__n, FLOW("500" #__n) ",\"mbsQoSReq\":{" __qos "}")
#define HAS_CHANGED(__n, __more) is_json(answer.body, DEC "qos-" #__n, "{\"mbsQosId\":\"qos-" #__n "\"," __more \
        ",\"arp\":{\"priorityLevel\":9,\"preemptCap\":\"NOT_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}}")
#define GBR ",\"mbrDl\":\"1 Mbps\",\"gbrDl\":\"1 Mbps\""
    create("{" TMGI("00000d") "," SERV(REQ(1, "\"5qi\":9") "," REQ(2, "\"5qi\":2,\"guarBitRate\":\"1 Mbps\"") ","
                REQ(3, "\"5qi\":2,\"guarBitRate\":\"1 Mbps\",\"averWindow\":2000") ","
                REQ(4, "\"5qi\":2,\"guarBitRate\":\"1 Mbps\",\"averWindow\":700") ","
                REQ(5, "\"5qi\":4,\"guarBitRate\":\"1 Mbps\"") "," REQ(6, "\"5qi\":82,\"guarBitRate\":\"1 Mbps\"") ","
                REQ(7, "\"5qi\":90,\"guarBitRate\":\"1 Mbps\"") "," REQ(8, "\"5qi\":7")) "}", path);
    CHECK(answer.status == 201);
    CHECK(HAS_CHANGED(1, "\"5qi\":9,\"priorityLevel\":33"));
    CHECK(HAS_CHANGED(2, "\"5qi\":2,\"averWindow\":1000" GBR));
    CHECK(HAS_CHANGED(3, "\"5qi\":2" GBR));
    CHECK(HAS_CHANGED(4, "\"5qi\":2,\"averWindow\":700" GBR));
    CHECK(HAS_CHANGED(5, "\"5qi\":4" GBR));
    CHECK(HAS_CHANGED(6, "\"5qi\":82,\"priorityLevel\":20,\"averWindow\":500,\"mbsMaxDataBurstVol\":600" GBR));
    CHECK(HAS_CHANGED(7, "\"5qi\":90,\"priorityLevel\":24" GBR));
    CHECK(HAS_CHANGED(8, "\"5qi\":7"));
    CHECK(!at(answer.body, "mbsPolicies.mbsQosChars"));
    delete(path);
#undef REQ
#undef HAS_CHANGED
#undef GBR
}

#define BINDING "http://127.0.0.15:7777/nbsf-management/v1/pcf-mbs-bindings/9"

/* TS 29.537 clause 5.2.2.2.2 and TS 29.521 clauses 4.2.2.4 and 4.2.3.4 */
static void test_bsf(void)
{
    ogs_sbi_nf_service_t *service =
        ogs_sbi_nf_service_find_by_name(ogs_sbi_self()->nf_instance, OpenAPI_service_name_npcf_mbspolicycontrol);
    char policy[200], other[200], *fqdn = service->fqdn;
    int before, i;

    ogs_assert(parse_mbs("mbs:\n  bsf: true\n") == OGS_OK);

    /* with MBS service information and no Area Session Policy ID there is no need to ask */
    create("{" TMGI("000010") "," SERV(COMP("1", FLOW("1"))) "}", policy);
    CHECK(answer.status == 201 && num_of_asked == 0);
    delete(policy);
    CHECK(num_of_asked == 0);

    /* the first instance of a location-dependent service registers, the second one does not, the last one deregisters */
    before = answer.num;
    request("POST", POLICIES, "{" TMGI("000010") ",\"suppFeat\":\"1\",\"areaSessPolId\":1," SERV(COMP("1", FLOW("1"))) "}");
    CHECK(answer.num == before && num_of_asked == 1);
    CHECK(asked[0].service == OpenAPI_service_name_nbsf_management && !strcmp(asked[0].method, "POST"));
    CHECK(strstr(asked[0].uri, "/nbsf-management/v1/pcf-mbs-bindings") != NULL);
    CHECK(is_text(asked[0].body, "mbsSessionId.tmgi.mbsServiceId", "000010") && at(asked[0].body, "recoveryTime"));
    CHECK(is_text(asked[0].body, "pcfId", ogs_sbi_self()->nf_instance->id));
    CHECK(is_text(asked[0].body, "pcfIpEndPoints.0.ipv4Address", "127.0.0.13") && is_value(asked[0].body, "pcfIpEndPoints.0.port", 7777));
    answer_asked(201, BINDING, "{" TMGI("000010") "}");
    CHECK(answer.num == before + 1 && answer.status == 201);
    snprintf(policy, sizeof(policy), "%s", created());
    create("{" TMGI("000010") ",\"suppFeat\":\"1\",\"areaSessPolId\":2," SERV(COMP("1", FLOW("1"))) "}", other);
    CHECK(answer.status == 201 && num_of_asked == 0);
    delete(policy);
    CHECK(num_of_asked == 0);
    delete(other);
    CHECK(num_of_asked == 1 && !strcmp(asked[0].method, "DELETE") && !strcmp(asked[0].uri, BINDING));

    /* a request that comes while the binding is being removed registers again */
    before = answer.num;
    request("POST", POLICIES, "{" TMGI("000010") ",\"suppFeat\":\"1\",\"areaSessPolId\":1," SERV(COMP("1", FLOW("1"))) "}");
    CHECK(answer.num == before);
    answer_asked(204, NULL, NULL);
    CHECK(answer.num == before && num_of_asked == 1 && !strcmp(asked[0].method, "POST"));

    /* another PCF serves the MBS session */
    answer_asked(403, NULL, "{\"status\":403,\"cause\":\"EXISTING_BINDING_INFO_FOUND\",\"pcfIpEndPoints\":[{\"ipv4Address\":\"127.0.1.13\",\"port\":7778}]}");
    /* whose NF Instance ID is in its binding */
    CHECK(answer.num == before && num_of_asked == 1 && !strcmp(asked[0].method, "GET"));
    CHECK(strstr(asked[0].uri, "/nbsf-management/v1/pcf-mbs-bindings") && strstr(asked[0].query, "mbs-session-id=") &&
            strstr(asked[0].query, "000010"));
    request("POST", POLICIES, "{" TMGI("000010") ",\"suppFeat\":\"1\",\"areaSessPolId\":2," SERV(COMP("1", FLOW("1"))) "}");
    CHECK(answer.num == before && num_of_asked == 1);
    answer_asked(200, NULL, "[{" TMGI("000010") ",\"pcfId\":\"54804518-4191-46b3-955c-ac631f953ed8\"}]");
    CHECK(answer.num == before + 2 && answer.status == 308 && !strcmp(answer.location, "http://127.0.1.13:7778"));
    CHECK(!strcmp(answer.target, "nfinst=54804518-4191-46b3-955c-ac631f953ed8"));
    CHECK(num_of_asked == 0);
    /* which can be missing: the binding goes in the meantime, the BSF does not answer, or it is not there */
    for (i = 0; i < 3; i++) {
        before = answer.num;
        request("POST", POLICIES, "{" TMGI("000010") ",\"suppFeat\":\"1\",\"areaSessPolId\":1," SERV(COMP("1", FLOW("1"))) "}");
        peer_unreachable = i == 2;
        answer_asked(403, NULL, "{\"status\":403,\"cause\":\"EXISTING_BINDING_INFO_FOUND\",\"pcfIpEndPoints\":[{\"ipv4Address\":\"127.0.1.13\",\"port\":7778}]}");
        peer_unreachable = false;
        if (i < 2)
            answer_asked(i ? 503 : 200, NULL, i ? NULL : "[]");
        CHECK(answer.num == before + 1 && answer.status == 308 && !strcmp(answer.location, "http://127.0.1.13:7778") && !answer.target[0]);
        CHECK(num_of_asked == 0);
    }

    /* two requests wait for the same answer; no MBS service information and no policies: the binding is removed again */
    before = answer.num;
    request("POST", POLICIES, "{" TMGI("000011") "}");
    request("POST", POLICIES, "{" TMGI("000011") "}");
    CHECK(num_of_asked == 1);
    answer_asked(201, BINDING, "{}");
    CHECK(answer.num == before + 2 && answer.status == 400 && is_text(answer.body, "cause", "ERROR_INPUT_PARAMETERS"));
    CHECK(num_of_asked == 1 && !strcmp(asked[0].method, "DELETE"));
    answer_asked(204, NULL, NULL);

    /* the application session context registers after the authorization, and not if there is none */
    request("POST", CONTEXTS, "{" TMGI("000012") "," SERV(COMP("1", "\"qosRef\":\"none\"")) "}");
    answer_asked(201, BINDING, "{}");
    CHECK(answer.status == 400);
    answer_asked(204, NULL, NULL);
    request("POST", CONTEXTS, "{" TMGI("000012") "," SERV(COMP("1", FLOW("1"))) "}");
    answer_asked(201, BINDING, "{}");
    CHECK(answer.status == 201);
    snprintf(other, sizeof(other), "%s", created());
    create("{" TMGI("000012") "}", policy);
    CHECK(answer.status == 201 && num_of_asked == 0);
    delete(other);
    delete(policy);
    CHECK(num_of_asked == 1);
    answer_asked(204, NULL, NULL);

    /* the consumer is gone when the BSF answers: there is no resource, and no binding */
    before = answer.num;
    request("POST", CONTEXTS, "{" TMGI("000013") "," SERV(COMP("1", FLOW("1"))) "}");
    peer_stream_closed = true;
    answer_asked(201, BINDING, "{}");
    peer_stream_closed = false;
    CHECK(answer.num == before && num_of_asked == 1 && !strcmp(asked[0].method, "DELETE"));
    answer_asked(204, NULL, NULL);

    /* no BSF: the PCF serves the MBS session */
    peer_unreachable = true;
    create("{" TMGI("000014") ",\"suppFeat\":\"1\",\"areaSessPolId\":1," SERV(COMP("1", FLOW("1"))) "}", policy);
    CHECK(answer.status == 201);
    peer_unreachable = false;
    delete(policy);
    CHECK(num_of_asked == 0);

    /* the BSF is not reached when the binding has to go: the next request for the MBS session registers again */
    request("POST", POLICIES, "{" TMGI("000014") ",\"suppFeat\":\"1\",\"areaSessPolId\":1," SERV(COMP("1", FLOW("1"))) "}");
    CHECK(!at(asked[0].body, "pcfFqdn"));
    answer_asked(201, BINDING, "{}");
    CHECK(answer.status == 201);
    peer_unreachable = true;
    delete(created());
    peer_unreachable = false;
    CHECK(num_of_asked == 0);
    service->fqdn = "pcf.example";
    before = answer.num;
    request("POST", POLICIES, "{" TMGI("000014") ",\"suppFeat\":\"1\",\"areaSessPolId\":1," SERV(COMP("1", FLOW("1"))) "}");
    CHECK(answer.num == before && num_of_asked == 1 && !strcmp(asked[0].method, "POST"));
    /* a PCF with an FQDN gives it, and it knows by it that the binding that there is is its own */
    CHECK(is_text(asked[0].body, "pcfFqdn", "pcf.example"));
    answer_asked(403, NULL, "{\"status\":403,\"cause\":\"EXISTING_BINDING_INFO_FOUND\",\"pcfFqdn\":\"PCF.example\"}");
    CHECK(answer.num == before + 1 && answer.status == 201);
    service->fqdn = fqdn;
    delete(created());
    num_of_asked = 0;
}

/* TS 29.519 clause 5.2.16: the data key is the source specific multicast address or, without data for it, the AF application identifier */
static void test_udr(void)
{
#define WITH_APP "\"mbsServInfo\":{\"afAppId\":\"a b\",\"mbsMediaComps\":{" COMP("1", FLOW("1") ",\"mbsQoSReq\":{\"5qi\":2,\"guarBitRate\":\"3 Mbps\"}") "}}"
    char policy[200], *decoded;
    int before = answer.num;

    ogs_assert(parse_mbs("mbs:\n  udr: true\n") == OGS_OK);

    request("POST", POLICIES, "{" SSM("20") "," WITH_APP "}");
    CHECK(answer.num == before && num_of_asked == 1 && asked[0].service == OpenAPI_service_name_nudr_dr && !strcmp(asked[0].method, "GET"));
    decoded = ogs_sbi_url_decode(asked[0].uri);
    CHECK(strstr(decoded, "/nudr-dr/v1/policy-data/mbs-session-pol-data/{\"mbsSessionId\":{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"}") != NULL);
    ogs_free(decoded);
    answer_asked(404, NULL, "{\"status\":404}");
    CHECK(answer.num == before && num_of_asked == 1 && strstr(asked[0].uri, "/mbs-session-pol-data/%7B%22afAppId%22%3A%22a%20b%22%7D"));
    answer_asked(200, NULL, "{\"maxGbr\":\"2 Mbps\"}");
    CHECK(answer.num == before + 1 && answer.status == 403 && is_text(answer.body, "accMaxMbsBw", "2 Mbps"));

    /* the UDR has nothing: the PCF decides with its own configuration */
    request("POST", POLICIES, "{" TMGI("000020") "," WITH_APP "}");
    CHECK(num_of_asked == 1 && strstr(asked[0].uri, "afAppId"));
    answer_asked(404, NULL, "{\"status\":404}");
    CHECK(answer.status == 201);
    snprintf(policy, sizeof(policy), "%s", created());

    /* the association goes while the update waits */
    request("POST", sub(policy, "/update"), "{" WITH_APP "}");
    CHECK(num_of_asked == 1);
    delete(policy);
    answer_asked(200, NULL, "{}");
    CHECK(answer.status == 404 && is_text(answer.body, "cause", "MBS_POLICY_ASSOCIATION_NOT_FOUND"));

    /* no key and no MBS service information: the UDR is not asked */
    request("POST", POLICIES, "{" TMGI("000021") "," SERV(COMP("1", FLOW("1"))) "}");
    CHECK(answer.status == 201 && num_of_asked == 0);
    delete(created());

    peer_unreachable = true;
    request("POST", POLICIES, "{" SSM("20") "," WITH_APP "}");
    CHECK(answer.status == 504);
    peer_unreachable = false;

    /* no answer comes */
    set_wait_time(1);
    request("POST", POLICIES, "{" SSM("20") "," WITH_APP "}");
    CHECK(answer.status == 0 && num_of_asked == 1 && ogs_sbi_xact_find_by_id(asked[0].xact_id));
    expire_timers();
    take_events();
    set_wait_time(0);
    CHECK(answer.status == 504);
    CHECK(ogs_sbi_xact_find_by_id(asked[0].xact_id) == NULL);
    num_of_asked = 0;
}

int main(void)
{
    if (configure("pcf", CONFIG_BASE CONFIG_POLICY) != OGS_OK) {
        fprintf(stderr, "cannot read the configuration\n");
        return 1;
    }
    pcf_metrics_init();
    ogs_sbi_context_init(OpenAPI_nf_type_PCF);
    pcf_context_init();
    ogs_assert(ogs_sbi_context_parse_config("pcf", "nrf", "scp") == OGS_OK);
    ogs_assert(pcf_context_parse_config() == OGS_OK);
    ogs_sbi_nf_instance_build_default(ogs_sbi_self()->nf_instance);
    ogs_assert(ogs_sbi_nf_service_build_default(ogs_sbi_self()->nf_instance, OpenAPI_service_name_npcf_mbspolicycontrol));
    peer_init("127.0.0.13", (ogs_fsm_handler_t)pcf_state_operational);

    test_association_lifecycle();
    test_qos_derivation();
    test_reservation_priority();
    test_component_without_filters();
    test_rejections();
    test_policy_control_data();
    test_feature_negotiation();
    test_update();
    test_error_report();
    test_repeated_create();
    test_authorization();
    test_location_dependent();
    test_two_identities();
    test_configuration();
    test_changed_standardized_qos();
    test_reaction_to_a_failure();
    test_bsf();
    test_udr();

    printf("pcf-mbs: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
