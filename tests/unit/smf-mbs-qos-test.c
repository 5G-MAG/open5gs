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
/* The QoS parameters of the MBS QoS flows that the operator sets */

#include "smf-mbs-harness.h"
#include "ogs-ngap.h"
#include "ngap-build.h"
#include "mbs-qos.h"

static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 16\n    mbs:\n      mbs_sessions: 8\n      tmgis: 32\n"
    "smf:\n"
    "  mbsInfo:\n    tmgiRange:\n      start: \"100000\"\n      end: \"1fffff\"\n"
    "  sbi:\n    server:\n      - address: 127.0.0.4\n        port: 7777\n"
    "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
    "  pfcp:\n    server:\n      - address: 127.0.0.4\n    client:\n      upf:\n        - address: 127.0.0.7\n"
    "  gtpc:\n    server:\n      - address: 127.0.0.4\n"
    "  gtpu:\n    server:\n      - address: 127.0.0.4\n"
    "  session:\n    - subnet: 10.45.0.0/16\n      gateway: 10.45.0.1\n"
    "  dns:\n    - 8.8.8.8\n"
    "  serving:\n    - plmn_id:\n        mcc: 999\n        mnc: 70\n"
    "  mbsQos:\n"
    "    arp:\n"
    "      - mbsSdfResPrio: PRIO_5\n        priorityLevel: 3\n        mayPreempt: true\n"
    "      - mbsSdfResPrio: PRIO_16\n        priorityLevel: 1\n        mayPreempt: true\n        preemptable: false\n"
    "      - priorityLevel: 12\n        preemptable: true\n"
    "    maxPacketLossRate:\n"
    "      - 5qi: 1\n        downlink: 25\n"
    "      - 5qi: 9\n        downlink: 30\n"
    "      - 5qi: 65\n        downlink: 0\n"
    "  info:\n    - s_nssai:\n        - sst: 1\n          dnn:\n            - internet\n";

#define MBS_SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"
#define SUBSCRIPTIONS MBS_SESSIONS "/contexts/subscriptions"
#define AF_ARP "\"reqMbsArp\":{\"priorityLevel\":7,\"preemptCap\":\"NOT_PREEMPT\",\"preemptVuln\":\"PREEMPTABLE\"}"
#define RATES "\"guarBitRate\":\"1 Mbps\",\"maxBitRate\":\"2 Mbps\""

static char session_uri[128];

/* A session with \p info, that is its mbsServInfo and more */
static smf_mbs_sess_t *create_session(const char *info)
{
    char body[1024];

    ogs_snprintf(body, sizeof(body), "{\"mbsSession\":{\"tmgiAllocReq\":true,\"serviceType\":\"MULTICAST\"%s}}", info);
    receive_request("POST", MBS_SESSIONS, body, NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location);
    ogs_assert(answer.location);
    ogs_cpystrn(session_uri, strstr(answer.location, MBS_SESSIONS), sizeof(session_uri));
    return ogs_list_first(&smf_self()->smf_mbs_sess_list);
}

static void release_session(void)
{
    receive_request("DELETE", session_uri, NULL, NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    forget_sent();
}

/* The QoS parameters of the only QoS flow in the N2 information */
static bool n2_has(smf_mbs_sess_t *mbs_sess, int priority_level, bool may_preempt, bool preemptable, int max_packet_loss_rate)
{
    ogs_pkbuf_t *pkbuf = ngap_build_mbs_session_setup_or_modification_request_transfer(mbs_sess, NULL);
    NGAP_MBSSessionSetupOrModRequestTransfer_t transfer;
    bool has = false;
    int i;

    ogs_assert(pkbuf);
    ogs_assert(ogs_asn_decode(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &transfer, sizeof(transfer), pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);
    for (i = 0; i < OGS_ASN_LIST_COUNT(transfer.protocolIEs); i++) {
        NGAP_MBSSessionSetupOrModRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(transfer.protocolIEs, i);
        const NGAP_QosFlowLevelQosParameters_t *qos = NULL;
        const NGAP_PacketLossRate_t *rate = NULL;

        if (ie->id != NGAP_ProtocolIE_ID_id_MBS_QoSFlowsToBeSetupModList &&
                ie->id != NGAP_ProtocolIE_ID_id_MBS_QoSFlowsToBeSetupList)
            continue;
        qos = ((NGAP_MBS_QoSFlowsToBeSetupItem_t *)
                OGS_ASN_LIST_GET(ie->value.choice.MBS_QoSFlowsToBeSetupList, 0))->mBSqosFlowLevelQosParameters;
        rate = qos->gBR_QosInformation ? qos->gBR_QosInformation->maximumPacketLossRateDL : NULL;
        has = qos->allocationAndRetentionPriority->priorityLevelARP == priority_level &&
            (qos->allocationAndRetentionPriority->pre_emptionCapability ==
             NGAP_Pre_emptionCapability_may_trigger_pre_emption) == may_preempt &&
            (qos->allocationAndRetentionPriority->pre_emptionVulnerability ==
             NGAP_Pre_emptionVulnerability_pre_emptable) == preemptable &&
            (max_packet_loss_rate < 0 ? !rate : rate && *rate == max_packet_loss_rate) &&
            (!qos->gBR_QosInformation || !qos->gBR_QosInformation->maximumPacketLossRateUL);
    }
    ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &transfer);
    return has;
}

#define INFO(attributes, component) ",\"mbsServInfo\":{" attributes "\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1," component "}}}"

/* TS 29.513 V19.7.0 table 7.5.2-2: the ARP of the AF, or that of the reservation priority, or the one of the operator */
static void test_arp(void)
{
    static const struct {
        const char *info;
        int priority_level;
        bool may_preempt, preemptable;
    } cases[] = {
        { INFO("", "\"mbsQoSReq\":{\"5qi\":7," AF_ARP "},\"mbsSdfResPrio\":\"PRIO_5\""), 7, false, true },
        { INFO("", "\"mbsQoSReq\":{\"5qi\":7},\"mbsSdfResPrio\":\"PRIO_5\""), 3, true, false },
        { INFO("\"mbsSdfResPrio\":\"PRIO_16\",", "\"mbsQoSReq\":{\"5qi\":7}"), 1, true, false },
        { INFO("\"mbsSdfResPrio\":\"PRIO_16\",", "\"mbsQoSReq\":{\"5qi\":7},\"mbsSdfResPrio\":\"PRIO_5\""), 3, true, false },
        { INFO("", "\"mbsQoSReq\":{\"5qi\":7},\"mbsSdfResPrio\":\"PRIO_6\""), 12, false, true },
        { INFO("", "\"mbsQoSReq\":{\"5qi\":7}"), 12, false, true },
        { "", 12, false, true },
    };
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        CHECK(n2_has(create_session(cases[i].info), cases[i].priority_level, cases[i].may_preempt, cases[i].preemptable, -1));
        release_session();
    }
}

/* TS 23.501 V19.9.0 clause 5.7.1.2: the Maximum Packet Loss Rate is of a GBR QoS flow only */
static void test_max_packet_loss_rate(void)
{
    static const struct {
        const char *info;
        int rate;       /* -1: none */
    } cases[] = {
        { INFO("", "\"mbsQoSReq\":{\"5qi\":1," RATES "}"), 25 },
        { INFO("", "\"mbsQoSReq\":{\"5qi\":65," RATES "}"), 0 },
        { INFO("", "\"mbsQoSReq\":{\"5qi\":2," RATES "}"), -1 },
        { INFO("", "\"mbsQoSReq\":{\"5qi\":9}"), -1 },
    };
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        smf_mbs_sess_t *mbs_sess = create_session(cases[i].info);
        cJSON *json = NULL, *rate = NULL;
        char body[512];

        CHECK(n2_has(mbs_sess, 12, false, true, cases[i].rate));
        ogs_snprintf(body, sizeof(body), "{\"subscription\":{\"nfcInstanceId\":\"12345678-1234-41ef-8000-000000000001\","
                "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
                "\"eventList\":[{\"eventType\":\"QOS_INFO\",\"immediateReportInd\":true,\"reportingMode\":\"CONTINUOUS\"}],"
                "\"notifyUri\":\"http://127.0.0.5:7777/n\"}}", mbs_sess->tmgi->mbs_service_id);
        CHECK(receive_request("POST", SUBSCRIPTIONS, body, NULL) == OGS_SBI_HTTP_STATUS_CREATED);
        json = answer_json();
        CHECK(jpath(json, "reportList.0.qosInfo.qosFlowsAddModRequestList.0.qosFlowProfile") != NULL);
        rate = jpath(json, "reportList.0.qosInfo.qosFlowsAddModRequestList.0.qosFlowProfile.gbrQosFlowInfo.maxPacketLossRateDl");
        CHECK(cases[i].rate < 0 ? !rate : rate && rate->valueint == cases[i].rate);
        cJSON_Delete(json);
        release_session();
    }
}

static void test_configuration(void)
{
    static const char *const wrong[] = { "arp: 1\n", "arp:\n  - mbsSdfResPrio: PRIO_5\n", "arp:\n  - priorityLevel: 0\n",
        "arp:\n  - priorityLevel: 16\n", "arp:\n  - priorityLevel: 5\n    mbsSdfResPrio: PRIO_17\n",
        "arp:\n  - priorityLevel: 5\n    mayPreempt: 1\n", "arp:\n  - priorityLevel: 5\n  - priorityLevel: 6\n",
        "maxPacketLossRate:\n  - 5qi: 1\n", "maxPacketLossRate:\n  - downlink: 1\n",
        "maxPacketLossRate:\n  - 5qi: 0\n    downlink: 1\n", "maxPacketLossRate:\n  - 5qi: 256\n    downlink: 1\n",
        "maxPacketLossRate:\n  - 5qi: 1\n    downlink: 1001\n",
        "maxPacketLossRate:\n  - 5qi: 1\n    downlink: 1\n  - 5qi: 1\n    downlink: 2\n", "other: 1\n" };
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(wrong); i++) {
        smf_mbs_qos_final();
        CHECK(!parses(smf_mbs_qos_parse_config, wrong[i]));
    }

    /* without it, as before */
    smf_mbs_qos_final();
    CHECK(n2_has(create_session(INFO("", "\"mbsQoSReq\":{\"5qi\":1," RATES "},\"mbsSdfResPrio\":\"PRIO_5\"")), 8, false, false, -1));
    release_session();
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_arp();
    test_max_packet_loss_rate();
    test_configuration();

    printf("smf-mbs-qos: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
