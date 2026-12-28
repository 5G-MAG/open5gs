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
/* The information that the Charging Data Requests of an MBS session carry about it (TS 32.279 V19.0.0) */

#include "smf-mbs-harness.h"
#include "ogs-ngap.h"
#include "mbs-chf.h"

static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 16\n    mbs:\n      mbs_sessions: 8\n"
    "smf:\n"
    "  mbsCharging:\n    enabled: true\n    volumeThreshold: 1000000\n    period: 3600\n"
    "    chf:\n      selection: local\n      uri: http://127.0.0.20:7790\n      ratingGroup: 4294967295\n"
    "      failureHandling: TERMINATE\n"
    "  sbi:\n    server:\n      - address: 127.0.0.4\n        port: 7777\n"
    "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
    "  pfcp:\n    server:\n      - address: 127.0.0.4\n    client:\n      upf:\n        - address: 127.0.0.7\n"
    "  gtpc:\n    server:\n      - address: 127.0.0.4\n"
    "  gtpu:\n    server:\n      - address: 127.0.0.4\n"
    "  session:\n    - subnet: 10.45.0.0/16\n      gateway: 10.45.0.1\n"
    "  dns:\n    - 8.8.8.8\n"
    "  serving:\n    - plmn_id:\n        mcc: 999\n        mnc: 70\n"
    "  info:\n    - s_nssai:\n        - sst: 1\n          dnn:\n            - internet\n";

#define MBS_SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"
#define UPDATE MBS_SESSIONS "/contexts/update"
#define CHARGING_DATA "/nchf-convergedcharging/v3/chargingdata"
#define CHARGING_SESSION "http://127.0.0.20:7790" CHARGING_DATA "/42"
#define CHF_ANSWER "{\"invocationTimeStamp\":\"2026-01-01T10:00:00Z\",\"invocationSequenceNumber\":1," \
    "\"supportedFeatures\":\"400000\"}"

#define PLMN "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define AMF_ID "00000000-aaaa-41ed-8000-000000000001"
#define AMF "{\"nfInstanceId\":\"" AMF_ID "\",\"nfType\":\"AMF\",\"nfStatus\":\"REGISTERED\"," \
    "\"ipv4Addresses\":[\"127.0.1.1\"],\"amfInfo\":{\"amfRegionId\":\"02\",\"amfSetId\":\"001\",\"guamiList\":[{" PLMN \
    ",\"amfId\":\"020041\"}]}}"
#define RAN "{" PLMN ",\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000001\"}}"
#define TAI "{" PLMN ",\"tac\":\"000001\"}"

#define CHF_ID "00000000-cccc-41ed-8000-000000000001"
#define CHF "{\"nfInstanceId\":\"" CHF_ID "\",\"nfType\":\"CHF\",\"nfStatus\":\"REGISTERED\"," \
    "\"ipv4Addresses\":[\"127.0.0.21\"],\"nfServices\":[{\"serviceInstanceId\":\"1\"," \
    "\"serviceName\":\"nchf-convergedcharging\",\"versions\":[{\"apiVersionInUri\":\"v3\"," \
    "\"apiFullVersion\":\"3.0.0\"}],\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\"," \
    "\"ipEndPoints\":[{\"ipv4Address\":\"127.0.0.21\",\"port\":7777}]}]}"

static char session_uri[128], service_id[8];
static uint64_t session_seid;

/* Creates an MBS session with the media components \p comps, and leaves the Charging Data Request [Initial] sent */
static sent_request_t *create_session(const char *service_type, const char *area, const char *comps)
{
    char body[1024];

    ogs_snprintf(body, sizeof(body), "{\"mbsSession\":{\"tmgiAllocReq\":true,\"serviceType\":\"%s\"%s,\"mbsServInfo\":{"
            "\"afAppId\":\"tenant-1\",\"mbsMediaComps\":{%s}}}}", service_type, area, comps);
    receive_request("POST", MBS_SESSIONS, body, NULL);
    return find_sent("POST", CHARGING_DATA);
}

static void accept_charging(sent_request_t *initial)
{
    pfcp_request_t *request = NULL;
    ogs_pfcp_f_seid_t f_seid;
    cJSON *json = NULL;

    answer_sent(initial, OGS_SBI_HTTP_STATUS_CREATED, CHARGING_SESSION, CHF_ANSWER);
    ogs_assert(num_of_pfcp_sent == 1);
    request = &pfcp_sent[0];
    CHECK(request->message->pfcp_session_establishment_request.create_urr[0].presence);
    memcpy(&f_seid, request->message->pfcp_session_establishment_request.cp_f_seid.data, 9);
    session_seid = be64toh(f_seid.seid);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    ogs_assert(answer.location);
    ogs_cpystrn(session_uri, strstr(answer.location, MBS_SESSIONS), sizeof(session_uri));
    json = answer_json();
    ogs_cpystrn(service_id, jpath(json, "mbsSession.mbsSessionId.tmgi.mbsServiceId")->valuestring, sizeof(service_id));
    cJSON_Delete(json);
    forget_sent();
}

/* A usage report of the MB-UPF: \p octets sent between \p first and \p last, 0 when nothing was */
static void usage_report(uint64_t octets, ogs_time_t first, ogs_time_t last)
{
    static uint32_t seqn = 0;
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_session_report_request_t *req = &message->pfcp_session_report_request;
    ogs_pfcp_node_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_peer_list);
    ogs_pfcp_report_type_t type;
    ogs_pfcp_volume_measurement_t volume;
    uint8_t buf[sizeof(volume)];

    type.value = 0;
    type.usage_report = 1;
    req->report_type.presence = 1;
    req->report_type.u8 = type.value;
    req->usage_report[0].presence = 1;
    req->usage_report[0].urr_id.presence = 1;
    req->usage_report[0].urr_id.u32 = 1;
    req->usage_report[0].ur_seqn.presence = 1;
    req->usage_report[0].ur_seqn.u32 = seqn++;
    req->usage_report[0].usage_report_trigger.presence = 1;
    memset(&volume, 0, sizeof(volume));
    volume.dlvol = 1;
    volume.downlink_volume = octets;
    req->usage_report[0].volume_measurement.presence = 1;
    ogs_pfcp_build_volume_measurement(&req->usage_report[0].volume_measurement, &volume, buf, sizeof(buf));
    if (first) {
        req->usage_report[0].time_of_first_packet.presence = 1;
        req->usage_report[0].time_of_first_packet.u32 = ogs_time_to_ntp32(first);
        req->usage_report[0].time_of_last_packet.presence = 1;
        req->usage_report[0].time_of_last_packet.u32 = ogs_time_to_ntp32(last);
    }
    mb_upf_report(node, session_seid, message);
    CHECK(mb_upf_report_cause == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
}

static bool jtime_is(cJSON *json, const char *path, ogs_time_t time)
{
    ogs_time_t value = 0;

    return cJSON_IsString(jpath(json, path)) && ogs_sbi_time_from_string(&value, jpath(json, path)->valuestring) &&
        ogs_time_sec(value) == ogs_time_sec(time);
}

static void release_session(void)
{
    sent_request_t *request = NULL;

    receive_request("DELETE", session_uri, NULL, NULL);
    mb_upf_accept_all();
    request = find_sent("POST", "/42/release");
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    mb_upf_accept_all();
    forget_sent();
}

/* Tables 6.1.1.2-1, 6.2.1.2-1 and 6.2.2-1 */
static void test_information_of_the_session(void)
{
    sent_request_t *request = create_session("MULTICAST", ",\"mbsServiceArea\":{\"taiList\":[" TAI "]}",
            "\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}");
    cJSON *json = sent_json(request);

    ogs_assert(request);
    CHECK(jstr_is(json, "tenantIdentifier", "tenant-1"));
    CHECK(jstr_is(json, "nfConsumerIdentification.nodeFunctionality", "MB_SMF"));
    CHECK(jstr_is(json, "nfConsumerIdentification.nFIPv4Address", "127.0.0.4"));
    CHECK(jstr_is(json, "serviceSpecificationInfo", "TS 32.279 Release 19"));
    CHECK(jpath(json, "retransmissionIndicator") == NULL);
    CHECK(jstr_is(json, "mBSSessionChargingInformation.serviceArea.mBSServiceArea.taiList.0.tac", "000001"));
    CHECK(jpath(json, "mBSSessionChargingInformation.serviceArea.ranNodeIDs") == NULL);
    /* "-UT-" */
    CHECK(jpath(json, "mBSSessionChargingInformation.mBSServiceActivityStatus") == NULL);
    CHECK(jpath(json, "mBSSessionChargingInformation.servingNetworkFunctionID") == NULL);
    cJSON_Delete(json);
    accept_charging(request);

    receive_request("PATCH", session_uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"INACTIVE\"}]",
            OGS_SBI_CONTENT_PATCH_TYPE);
    mb_upf_accept_all();
    request = find_sent("POST", "/42/update");
    json = sent_json(request);
    CHECK(jstr_is(json, "mBSSessionChargingInformation.mBSServiceActivityStatus", "INACTIVE"));
    CHECK(jstr_is(json, "tenantIdentifier", "tenant-1"));
    cJSON_Delete(json);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, CHF_ANSWER);
    release_session();
}

/* "a list of gNBs ... that have established tunnels" for a session without an MBS service area, and the AMF that serves it */
static void test_nodes_that_serve_the_session(void)
{
    NGAP_MBS_DistributionSetupRequestTransfer_t transfer;
    ogs_tmgi_t tmgi;
    char body[512];
    sent_request_t *request = NULL;
    cJSON *json = NULL;

    receive_request("POST", "/nnrf-nfm/v1/nf-status-notify", "{\"event\":\"NF_REGISTERED\",\"nfInstanceUri\":"
            "\"http://127.0.0.10:7777/nnrf-nfm/v1/nf-instances/" AMF_ID "\",\"nfProfile\":" AMF "}", NULL);
    accept_charging(create_session("MULTICAST", "", "\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}"));

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = service_id;
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    memset(&transfer, 0, sizeof(transfer));
    transfer.mBS_SessionID = CALLOC(1, sizeof(*transfer.mBS_SessionID));
    ogs_ngap_5gs_tmgi_to_ASN(&tmgi, &transfer.mBS_SessionID->tMGI);
    ogs_snprintf(body, sizeof(body), "{\"nfcInstanceId\":\"" AMF_ID "\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\","
            "\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},\"ranNodeId\":" RAN ",\"n2MbsSmInfo\":{\"ngapIeType\":"
            "\"MBS_DIS_SETUP_REQ\",\"ngapData\":{\"contentId\":\"ngap-sm\"}}}", service_id);
    receive_request_n2("POST", UPDATE, body, ogs_asn_encode(&asn_DEF_NGAP_MBS_DistributionSetupRequestTransfer, &transfer));
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);

    receive_request("DELETE", session_uri, NULL, NULL);
    mb_upf_accept_all();
    request = find_sent("POST", "/42/release");
    json = sent_json(request);
    CHECK(jstr_is(json, "mBSSessionChargingInformation.serviceArea.ranNodeIDs.0.gNbId.gNBValue", "000001"));
    CHECK(cJSON_GetArraySize(jpath(json, "mBSSessionChargingInformation.serviceArea.ranNodeIDs")) == 1);
    CHECK(jstr_is(json, "mBSSessionChargingInformation.servingNetworkFunctionID.servingNetworkFunctionInformation.nFName",
            AMF_ID));
    CHECK(jstr_is(json, "mBSSessionChargingInformation.servingNetworkFunctionID.aMFId", "020041"));
    cJSON_Delete(json);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    mb_upf_accept_all();
    forget_sent();
}

/* Table 6.2.1.3-1, of the usage before and after a change of the QoS */
static void test_information_of_the_usage(void)
{
    ogs_time_t first = ogs_time_now() - ogs_time_from_sec(100);
    sent_request_t *request = NULL;
    cJSON *json = NULL;

    accept_charging(create_session("MULTICAST", "", "\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}"));
    usage_report(1000, first, first + ogs_time_from_sec(10));
    usage_report(1000, first + ogs_time_from_sec(20), first + ogs_time_from_sec(30));
    usage_report(0, 0, 0);
    receive_request("PATCH", session_uri, "[{\"op\":\"replace\",\"path\":\"/mbsServInfo/mbsMediaComps/1/mbsQoSReq/5qi\","
            "\"value\":8}]", OGS_SBI_CONTENT_PATCH_TYPE);
    CHECK(num_of_pfcp_sent > 0);
    mb_upf_accept_all();

    receive_request("DELETE", session_uri, NULL, NULL);
    mb_upf_accept_all();
    request = find_sent("POST", "/42/release");
    json = sent_json(request);
    /* the first is that of the establishment in the MB-UPF */
#define CONTAINER(n, rest) "multipleUnitUsage.0.usedUnitContainer." n "." rest
    CHECK(cJSON_GetArraySize(jpath(json, "multipleUnitUsage.0.usedUnitContainer")) == 3);
    CHECK(jpath(json, "multipleUnitUsage.0.ratingGroup") &&
            (uint64_t)jpath(json, "multipleUnitUsage.0.ratingGroup")->valuedouble == 4294967295);
    CHECK(jnum_is(json, CONTAINER("1", "downlinkVolume"), 2000));
    CHECK(jtime_is(json, CONTAINER("1", "mBSContainerInformation.timeofFirstUsage"), first));
    CHECK(jtime_is(json, CONTAINER("1", "mBSContainerInformation.timeofLastUsage"), first + ogs_time_from_sec(30)));
    CHECK(jnum_is(json, CONTAINER("1", "mBSContainerInformation.qoSInformation.5qi"), 9));
    CHECK(jpath(json, CONTAINER("2", "mBSContainerInformation.timeofFirstUsage")) == NULL);
    CHECK(jnum_is(json, CONTAINER("2", "mBSContainerInformation.qoSInformation.5qi"), 8));
    cJSON_Delete(json);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    mb_upf_accept_all();
    forget_sent();

    /* the usage of two QoS flows is one: it has no QoS of its own */
    accept_charging(create_session("MULTICAST", "", "\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}},"
            "\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":5}}"));
    receive_request("DELETE", session_uri, NULL, NULL);
    mb_upf_accept_all();
    request = find_sent("POST", "/42/release");
    json = sent_json(request);
    CHECK(cJSON_GetArraySize(jpath(json, "multipleUnitUsage.0.usedUnitContainer")) == 2);
    CHECK(jpath(json, CONTAINER("0", "mBSContainerInformation")) == NULL);
    CHECK(jpath(json, CONTAINER("1", "mBSContainerInformation")) == NULL);
    cJSON_Delete(json);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    mb_upf_accept_all();
    forget_sent();
}

/* TS 32.290 V19.5.0 clause 5.5.2: “In case a NF consumer (CTF) does not receive a Charging Data Response, it may
 * retransmit the Charging Data Request message.” */
static void test_retransmission_to_another_chf(void)
{
    sent_request_t *request = NULL;
    cJSON *json = NULL;

    receive_request("POST", "/nnrf-nfm/v1/nf-status-notify", "{\"event\":\"NF_REGISTERED\",\"nfInstanceUri\":"
            "\"http://127.0.0.10:7777/nnrf-nfm/v1/nf-instances/" CHF_ID "\",\"nfProfile\":" CHF "}", NULL);
    CHECK(smf_mbs_chf_configure("nrf,local", "http://127.0.0.20:7790", "7", "TERMINATE"));
    request = create_session("MULTICAST", "", "\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}");
    ogs_assert(request);
    CHECK(strstr(request->uri, "127.0.0.21") != NULL);
    json = sent_json(request);
    CHECK(jpath(json, "retransmissionIndicator") == NULL);
    CHECK(jnum_is(json, "invocationSequenceNumber", 1));
    cJSON_Delete(json);
    forget_sent();

    smf_mbs_chf_timeout(((smf_mbs_sess_t *)ogs_list_first(&smf_self()->smf_mbs_sess_list))->id, 1);
    request = find_sent("POST", CHARGING_DATA);
    ogs_assert(request);
    CHECK(strstr(request->uri, "127.0.0.20") != NULL);
    json = sent_json(request);
    CHECK(cJSON_IsTrue(jpath(json, "retransmissionIndicator")));
    CHECK(jnum_is(json, "invocationSequenceNumber", 1));
    cJSON_Delete(json);
    accept_charging(request);

    /* the next request is a new one */
    receive_request("DELETE", session_uri, NULL, NULL);
    mb_upf_accept_all();
    request = find_sent("POST", "/42/release");
    ogs_assert(request);
    json = sent_json(request);
    CHECK(jpath(json, "retransmissionIndicator") == NULL);
    cJSON_Delete(json);
    answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    mb_upf_accept_all();
    forget_sent();
}

/* TS 29.500 V19.7.1 clause 6.4.2.1: “the former NF Service Producer shall reject the service request from the NF Service Consumer with a 502 Bad Gateway HTTP error response including the "problemDetails" with the "cause" attribute set to "INBOUND_SERVER_ERROR".” */
static void test_the_chf_is_overloaded(void)
{
    static const struct {
        int chf, consumer;
        const char *cause;
    } answers[] = {
        { 503, 502, "INBOUND_SERVER_ERROR" }, { 429, 502, "INBOUND_SERVER_ERROR" }, { 500, 502, "INBOUND_SERVER_ERROR" },
        { 400, 500, "SYSTEM_FAILURE" },
    };
    int i;

    CHECK(smf_mbs_chf_configure("local", "http://127.0.0.20:7790", "7", "TERMINATE"));
    for (i = 0; i < OGS_ARRAY_SIZE(answers); i++) {
        sent_request_t *request = create_session("MULTICAST", "", "\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}");
        cJSON *json = NULL;

        ogs_assert(request);
        answer_sent(request, answers[i].chf, NULL, NULL);
        json = answer_json();
        CHECK(answer.status == answers[i].consumer && jstr_is(json, "cause", answers[i].cause));
        CHECK(ogs_list_empty(&smf_self()->smf_mbs_sess_list) && num_of_pfcp_sent == 0);
        cJSON_Delete(json);
        forget_sent();
    }
}

int main(void)
{
    ogs_pfcp_node_t *node = NULL;

    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }
    node = ogs_list_first(&ogs_pfcp_self()->pfcp_peer_list);
    node->up_function_features.mbsch = 1;
    ogs_sbi_nf_instance_build_default(ogs_sbi_self()->nf_instance);

    test_information_of_the_session();
    test_nodes_that_serve_the_session();
    test_information_of_the_usage();
    test_retransmission_to_another_chf();
    test_the_chf_is_overloaded();

    printf("smf-mbs-chf: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
