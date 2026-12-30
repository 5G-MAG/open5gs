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
/* The restoration of the MBS sessions after the failure of an MB-UPF, of an NG-RAN node, of the N3mb path or of an AMF */

#include "smf-mbs-harness.h"
#include "ogs-ngap.h"
#include "mbs-restore.h"

static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 16\n    mbs:\n      mbs_sessions: 8\n"
    "smf:\n"
    "  sbi:\n    server:\n      - address: 127.0.0.4\n        port: 7777\n"
    "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
    "  pfcp:\n    server:\n      - address: 127.0.0.4\n    client:\n      upf:\n        - address: 127.0.0.7\n"
    "        - address: 127.0.0.8\n"
    "  gtpc:\n    server:\n      - address: 127.0.0.4\n"
    "  gtpu:\n    server:\n      - address: 127.0.0.4\n"
    "  session:\n    - subnet: 10.45.0.0/16\n      gateway: 10.45.0.1\n"
    "  dns:\n    - 8.8.8.8\n"
    "  serving:\n    - plmn_id:\n        mcc: 999\n        mnc: 70\n"
    "  info:\n    - s_nssai:\n        - sst: 1\n          dnn:\n            - internet\n"
    "  mbsAmfChangeWait: 1\n";

#define MBS_SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"
#define SUBSCRIPTIONS MBS_SESSIONS "/contexts/subscriptions"
#define UPDATE MBS_SESSIONS "/contexts/update"
#define NF_STATUS "/nnrf-nfm/v1/nf-status-notify"
#define TRANSFER "/namf-mbs-comm/v1/n2-messages/transfer"
#define CONTEXTS "/namf-mbs-bc/v1/mbs-contexts"
#define SMF_NOTIFY "http://127.0.0.55:7777/smf/context"

#define PLMN "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define AMF_ID(n) "00000000-aaaa-41ed-8000-00000000000" n
#define AMF_SERVICE(n, name) "\"" name "\":{\"serviceInstanceId\":\"" name "\",\"serviceName\":\"" name "\",\"versions\":[{" \
    "\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\"," \
    "\"ipEndPoints\":[{\"ipv4Address\":\"127.0.1." n "\",\"port\":7777}]}"
#define AMF(n, set) "{\"nfInstanceId\":\"" AMF_ID(n) "\",\"nfType\":\"AMF\",\"nfStatus\":\"REGISTERED\"," \
    "\"ipv4Addresses\":[\"127.0.1." n "\"],\"amfInfo\":{\"amfRegionId\":\"02\",\"amfSetId\":\"" set "\",\"guamiList\":[{" \
    PLMN ",\"amfId\":\"02004" n "\"}]},\"nfServiceList\":{" AMF_SERVICE(n, "namf-mbs-bc") "," \
    AMF_SERVICE(n, "namf-mbs-comm") "}}"

#define RAN(n) "{" PLMN ",\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"00000" n "\"}}"

#define RAN_ADDR "10.20.30.40"

typedef struct test_session_s {
    char service_id[8];
    char uri[128];
    ogs_pfcp_node_t *mb_upf;
    uint64_t seid;              /* that the MB-SMF gave */
} test_session_t;

static void nf_status(const char *event, const char *id, const char *profile)
{
    char body[2048];

    ogs_snprintf(body, sizeof(body), "{\"event\":\"%s\",\"nfInstanceUri\":"
            "\"http://127.0.0.10:7777/nnrf-nfm/v1/nf-instances/%s\"%s%s}", event, id, profile ? ",\"nfProfile\":" : "",
            profile ? profile : "");
    CHECK(receive_request("POST", NF_STATUS, body, NULL) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
}

static void amfs_register(void)
{
    nf_status("NF_REGISTERED", AMF_ID("1"), AMF("1", "001"));
    nf_status("NF_REGISTERED", AMF_ID("2"), AMF("2", "001"));
    nf_status("NF_REGISTERED", AMF_ID("3"), AMF("3", "003"));
}

/* The request of a type that the MB-UPF has to answer, NULL for none */
static pfcp_request_t *n4mb_request(uint8_t type)
{
    int i;

    for (i = 0; i < num_of_pfcp_sent; i++)
        if (!pfcp_sent[i].answered && pfcp_sent[i].message->h.type == type)
            return &pfcp_sent[i];
    return NULL;
}

static void create_session(test_session_t *session, const char *service_type, const char *rest)
{
    char body[768];
    cJSON *json = NULL;
    pfcp_request_t *request = NULL;
    ogs_pfcp_f_seid_t f_seid;

    memset(session, 0, sizeof(*session));
    ogs_snprintf(body, sizeof(body), "{\"mbsSession\":{\"tmgiAllocReq\":true,\"serviceType\":\"%s\","
            "\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}%s}}", service_type,
            rest);
    receive_request("POST", MBS_SESSIONS, body, NULL);
    request = n4mb_request(OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    ogs_assert(request);
    session->mb_upf = request->node;
    memcpy(&f_seid, request->message->pfcp_session_establishment_request.cp_f_seid.data, 9);
    session->seid = be64toh(f_seid.seid);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location);
    ogs_assert(answer.location);
    ogs_cpystrn(session->uri, strstr(answer.location, MBS_SESSIONS), sizeof(session->uri));
    json = answer_json();
    ogs_cpystrn(session->service_id, jpath(json, "mbsSession.mbsSessionId.tmgi.mbsServiceId")->valuestring,
            sizeof(session->service_id));
    cJSON_Delete(json);
}

static void release_session(test_session_t *session)
{
    receive_request("DELETE", session->uri, NULL, NULL);
    mb_upf_accept_all();
    forget_sent();
}

static NGAP_UPTransportLayerInformation_t *tunnel_to_asn(uint32_t teid)
{
    NGAP_UPTransportLayerInformation_t *up = CALLOC(1, sizeof(*up));
    ogs_ip_t ip;

    memset(&ip, 0, sizeof(ip));
    ip.ipv4 = 1;
    ip.len = OGS_IPV4_LEN;
    ip.addr = inet_addr(RAN_ADDR);
    up->present = NGAP_UPTransportLayerInformation_PR_gTPTunnel;
    up->choice.gTPTunnel = CALLOC(1, sizeof(*up->choice.gTPTunnel));
    ogs_asn_ip_to_BIT_STRING(&ip, &up->choice.gTPTunnel->transportLayerAddress);
    ogs_asn_uint32_to_OCTET_STRING(teid, &up->choice.gTPTunnel->gTP_TEID);
    return up;
}

/* The NG-RAN node \p ran asks for the shared delivery through the AMF \p amf, by unicast transport unless \p teid is 0 */
static void ask_for_delivery(const test_session_t *session, const char *amf, const char *ran, uint32_t teid)
{
    NGAP_MBS_DistributionSetupRequestTransfer_t transfer;
    ogs_tmgi_t tmgi;
    char body[512];

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)session->service_id;
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    memset(&transfer, 0, sizeof(transfer));
    transfer.mBS_SessionID = CALLOC(1, sizeof(*transfer.mBS_SessionID));
    ogs_ngap_5gs_tmgi_to_ASN(&tmgi, &transfer.mBS_SessionID->tMGI);
    if (teid)
        transfer.sharedNGU_UnicastTNLInformation = tunnel_to_asn(teid);

    ogs_snprintf(body, sizeof(body), "{\"nfcInstanceId\":\"%s\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\","
            "\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},\"ranNodeId\":%s,\"n2MbsSmInfo\":{\"ngapIeType\":"
            "\"MBS_DIS_SETUP_REQ\",\"ngapData\":{\"contentId\":\"ngap-sm\"}}}", amf, session->service_id, ran);
    receive_request_n2("POST", UPDATE, body, ogs_asn_encode(&asn_DEF_NGAP_MBS_DistributionSetupRequestTransfer, &transfer));
}

static void set_up_delivery(const test_session_t *session, const char *amf, const char *ran, uint32_t teid)
{
    ask_for_delivery(session, amf, ran, teid);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
}

/* What a Multicast Session Update Request Transfer has */
typedef struct update_transfer_s {
    bool decoded, failure;
    uint32_t c_teid;            /* of the MBS Session TNL Information 5GC, 0 without it */
    bool flows, area;
} update_transfer_t;

static update_transfer_t update_transfer(const sent_request_t *s)
{
    NGAP_MulticastSessionUpdateRequestTransfer_t transfer;
    update_transfer_t result;
    ogs_pkbuf_t *n2 = sent_n2(s);
    int i;

    memset(&result, 0, sizeof(result));
    if (!n2)
        return result;
    if (ogs_asn_decode(&asn_DEF_NGAP_MulticastSessionUpdateRequestTransfer, &transfer, sizeof(transfer), n2) == OGS_OK) {
        result.decoded = true;
        for (i = 0; i < OGS_ASN_LIST_COUNT(transfer.protocolIEs); i++) {
            NGAP_MulticastSessionUpdateRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(transfer.protocolIEs, i);

            switch (ie->id) {
            case NGAP_ProtocolIE_ID_id_MBS_SessionTNLInfo5GC:
                CHECK(ie->value.choice.MBS_SessionTNLInfo5GC->present == NGAP_MBS_SessionTNLInfo5GC_PR_locationindependent);
                ogs_asn_OCTET_STRING_to_uint32(
                        &ie->value.choice.MBS_SessionTNLInfo5GC->choice.locationindependent->gTP_TEID, &result.c_teid);
                break;
            case NGAP_ProtocolIE_ID_id_MBS_UP_FailureIndication:
                result.failure = *ie->value.choice.MBS_UP_FailureIndication ==
                    NGAP_MBS_UP_FailureIndication_ng_u_path_failure_detected;
                break;
            case NGAP_ProtocolIE_ID_id_MBS_ServiceArea:
                result.area = true;
                break;
            case NGAP_ProtocolIE_ID_id_MBS_QoSFlowsToBeSetupModList:
                result.flows = true;
                break;
            }
        }
        ogs_asn_free(&asn_DEF_NGAP_MulticastSessionUpdateRequestTransfer, &transfer);
    }
    ogs_pkbuf_free(n2);
    return result;
}

/* Whether the ranNodeIdList of an N2MessageTransfer, or the ranIdList of a ContextUpdate, are the nodes of \p rans */
static bool is_for(const sent_request_t *s, const char *list, const char *rans)
{
    cJSON *json = sent_json(s), *nodes = jpath(json, list), *node = NULL;
    char found[16] = "";

    cJSON_ArrayForEach(node, nodes) {
        const char *value = jpath(node, "gNbId.gNBValue") ? jpath(node, "gNbId.gNBValue")->valuestring : "?";

        strncat(found, value + strlen(value) - 1, 1);
    }
    cJSON_Delete(json);
    return strcmp(found, rans) == 0;
}

static ogs_pfcp_node_t *other_mb_upf(const ogs_pfcp_node_t *node)
{
    ogs_pfcp_node_t *other = NULL;

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, other)
        if (other != node)
            return other;
    return NULL;
}

/* The MB-UPF answers no heartbeat */
static void mb_upf_fails(ogs_pfcp_node_t *node)
{
    smf_event_t e;

    memset(&e, 0, sizeof(e));
    e.h.id = SMF_EVT_N4_NO_HEARTBEAT;
    e.pfcp_node = node;
    ogs_fsm_dispatch(&node->sm, &e);
    /* back for the next test */
    node->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
}

/* The MB-UPF is associated again after a restart */
static void mb_upf_restarts(ogs_pfcp_node_t *node)
{
    smf_event_t e;

    memset(&e, 0, sizeof(e));
    e.h.id = OGS_FSM_ENTRY_SIG;
    e.pfcp_node = node;
    node->restoration_required = true;
    smf_pfcp_state_associated(&node->sm, &e);
}

static void subscribe_to_the_context(const test_session_t *session)
{
    char body[768];

    ogs_snprintf(body, sizeof(body), "{\"subscription\":{\"nfcInstanceId\":\"00000000-0000-41ed-8000-000000000002\","
            "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
            "\"eventList\":[{\"eventType\":\"MULT_TRANS_ADD_CHANGE\"}],\"notifyUri\":\"" SMF_NOTIFY "\","
            "\"notifyCorrelationId\":\"c\"}}", session->service_id);
    receive_request("POST", SUBSCRIPTIONS, body, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
}

/* TS 23.527 V19.5.0 clause 8.2.3: the alternative MB-UPF gives another LL SSM and C-TEID, and the AMFs with their
 * NG-RAN nodes and the SMFs are told */
static void test_mb_upf_failure_multicast(void)
{
    test_session_t session;
    pfcp_request_t *request = NULL;
    sent_request_t *transfer = NULL, *notify = NULL;
    ogs_pfcp_mbsn4mbreq_flags_t flags;
    update_transfer_t update;
    cJSON *json = NULL;
    uint32_t old_c_teid = 0;

    create_session(&session, "MULTICAST", "");
    old_c_teid = mb_upf_c_teid;
    set_up_delivery(&session, AMF_ID("1"), RAN("1"), 0);
    set_up_delivery(&session, AMF_ID("1"), RAN("2"), 0x22);
    set_up_delivery(&session, AMF_ID("2"), RAN("3"), 0);
    subscribe_to_the_context(&session);
    forget_sent();

    mb_upf_fails(session.mb_upf);
    request = n4mb_request(OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    CHECK(request && request->node == other_mb_upf(session.mb_upf));
    if (!request)
        return;
    flags.value = ((uint8_t *)request->message->pfcp_session_establishment_request.mbs_session_n4mb_control_information
            .mbsn4mbreq_flags.data)[0];
    CHECK(flags.provide_lower_layer_ssm && !flags.restoration_indication);
    /* with the N3mb tunnels that the MB-UPF is to send to */
    CHECK(request->message->pfcp_session_establishment_request.create_far[0].add_mbs_unicast_parameters[0].presence);
    mb_upf_accept_all();
    CHECK(mb_upf_c_teid != old_c_teid);

    /* to each AMF, for the NG-RAN nodes that it has */
    transfer = find_sent("POST", "127.0.1.1:7777" TRANSFER);
    update = update_transfer(transfer);
    CHECK(update.decoded && update.c_teid == mb_upf_c_teid && !update.failure && !update.flows && !update.area);
    CHECK(is_for(transfer, "ranNodeIdList", "12"));
    transfer = find_sent("POST", "127.0.1.2:7777" TRANSFER);
    CHECK(update_transfer(transfer).c_teid == mb_upf_c_teid && is_for(transfer, "ranNodeIdList", "3"));
    notify = find_sent("POST", SMF_NOTIFY);
    json = sent_json(notify);
    CHECK(jstr_is(json, "reportList.0.eventType", "MULT_TRANS_ADD_CHANGE") &&
            jnum_is(json, "reportList.0.multicastTransAddInfo.cTeid", (int)mb_upf_c_teid));
    cJSON_Delete(json);
    release_session(&session);
}

/* TS 23.527 V19.5.0 clause 8.2.2: “the MB-SMF may start restoring the PFCP sessions of the affected MBS sessions in the
 * MB-UPF”, with the addresses that they had; without them, the MB-UPF gives others */
static void test_mb_upf_restart_multicast(void)
{
    test_session_t session;
    pfcp_request_t *request = NULL;
    ogs_pfcp_mbsn4mbreq_flags_t flags;
    int i;

    create_session(&session, "MULTICAST", "");
    set_up_delivery(&session, AMF_ID("1"), RAN("1"), 0);

    mb_upf_restarts(session.mb_upf);
    request = n4mb_request(OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    CHECK(request && request->node == session.mb_upf);
    if (!request)
        return;
    flags.value = ((uint8_t *)request->message->pfcp_session_establishment_request.mbs_session_n4mb_control_information
            .mbsn4mbreq_flags.data)[0];
    CHECK(!flags.provide_lower_layer_ssm && flags.restoration_indication);
    mb_upf_accept_all();
    CHECK(smf_mbs_upf_find_by_seid(session.seid) != NULL);

    /* "possibly using the same or a different MB-UPF": here another one, that takes the session */
    forget_sent();
    mb_upf_restarts(session.mb_upf);
    request = n4mb_request(OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    ogs_assert(request);
    mb_upf_answer(request, OGS_PFCP_CAUSE_RESTORATION_FAILURE_RESOURCE_NOT_AVAILABLE);
    request = n4mb_request(OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    CHECK(request && request->node == other_mb_upf(session.mb_upf));
    if (request) {
        flags.value = ((uint8_t *)request->message->pfcp_session_establishment_request.mbs_session_n4mb_control_information
                .mbsn4mbreq_flags.data)[0];
        CHECK(flags.provide_lower_layer_ssm && !flags.restoration_indication);
    }
    mb_upf_accept_all();
    CHECK(update_transfer(find_sent("POST", TRANSFER)).c_teid == mb_upf_c_teid);
    CHECK(smf_mbs_upf_find_by_seid(session.seid) != NULL);

    /* refused by the alternative as well: the session is lost */
    mb_upf_restarts(other_mb_upf(session.mb_upf));
    for (i = 0; i < 2; i++) {
        request = n4mb_request(OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
        CHECK(request != NULL);
        if (request)
            mb_upf_answer(request, OGS_PFCP_CAUSE_RESTORATION_FAILURE_RESOURCE_NOT_AVAILABLE);
    }
    CHECK(!n4mb_request(OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE));
    CHECK(receive_request("GET", session.uri, NULL, NULL) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    mb_upf_accept_all();
    forget_sent();
}

/* The MB-UPF reports a GTP-U Error Indication for the DL tunnel \p teid of the NG-RAN nodes; \p len of its Remote F-TEID */
/* The DL tunnels that an MB-UPF has, as the requests to it give them and take them away; none of these may name another one */
typedef struct mb_upf_tunnels_s {
    int num;
    uint16_t id[64];
    uint32_t teid[64];
} mb_upf_tunnels_t;

static void tunnel_added(mb_upf_tunnels_t *tunnels, const ogs_pfcp_tlv_add_mbs_unicast_parameters_t *add)
{
    const uint8_t *id = add->mbs_unicast_parameters_id.data, *ohc = add->outer_header_creation.data;

    ogs_assert(tunnels->num < OGS_ARRAY_SIZE(tunnels->id));
    tunnels->id[tunnels->num] = id[0] << 8 | id[1];
    tunnels->teid[tunnels->num] = (uint32_t)ohc[2] << 24 | ohc[3] << 16 | ohc[4] << 8 | ohc[5];
    tunnels->num++;
}

static bool tunnel_removed(mb_upf_tunnels_t *tunnels, const ogs_pfcp_tlv_mbs_unicast_parameters_id_t *ie)
{
    const uint8_t *id = ie->data;
    int i;

    for (i = 0; i < tunnels->num; i++) {
        if (tunnels->id[i] != (id[0] << 8 | id[1]))
            continue;
        tunnels->num--;
        tunnels->id[i] = tunnels->id[tunnels->num];
        tunnels->teid[i] = tunnels->teid[tunnels->num];
        return true;
    }
    return false;
}

static bool has_teid(const mb_upf_tunnels_t *tunnels, uint32_t teid)
{
    int i;

    for (i = 0; i < tunnels->num; i++)
        if (tunnels->teid[i] == teid)
            return true;
    return false;
}

/* The MB-UPF accepts the N4mb Session Modification Requests that it has not answered */
static void take_tunnel_changes(mb_upf_tunnels_t *tunnels)
{
    pfcp_request_t *request = NULL;

    while ((request = n4mb_request(OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE))) {
        ogs_pfcp_tlv_update_far_t *far = &request->message->pfcp_session_modification_request.update_far[0];
        int i;

        for (i = 0; far->presence && i < OGS_ARRAY_SIZE(far->remove_mbs_unicast_parameters) &&
                far->remove_mbs_unicast_parameters[i].presence; i++)
            CHECK(tunnel_removed(tunnels, &far->remove_mbs_unicast_parameters[i].mbs_unicast_parameters_id));
        for (i = 0; far->presence && i < OGS_ARRAY_SIZE(far->add_mbs_unicast_parameters) &&
                far->add_mbs_unicast_parameters[i].presence; i++)
            tunnel_added(tunnels, &far->add_mbs_unicast_parameters[i]);
        mb_upf_answer(request, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    }
}

static void amf_leaves(const test_session_t *session, const char *amf)
{
    char body[512];

    ogs_snprintf(body, sizeof(body), "{\"nfcInstanceId\":\"%s\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\","
            "\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},\"leaveInd\":true}", amf, session->service_id);
    receive_request("POST", UPDATE, body, NULL);
}

/* TS 23.527 V19.5.0 clause 8.2.3: “for each N3mb and/or N19mb endpoint expected to receice the MSB session data, the MB-SMF shall request the alternative MB-UPF to send data towards the N3mb and/or N19mb endpoint's DL F-TEID, if unicast transport is used over N3mb and/or N19mb.” Also those that do not fit in the
 * N4mb Session Establishment Request, and those that come, go or change until it is answered. */
static void test_tunnels_after_a_restoration(void)
{
    static const struct {
        int num;                /* of tunnels, with the TEIDs 1, 2... */
        bool alternative;       /* the MB-UPF fails, instead of being restarted */
        bool first_goes;
        int changed;            /* the number of the first tunnel that gets another TEID, 0 for none, and how many do */
        int num_of_changed;
    } cases[] = {
        { 25, false, false, 0, 0 },
        { 25, true, false, 0, 0 },
        { 9, false, true, 0, 0 },
        { 9, false, false, 9, 1 },
        { 30, true, true, 2, 29 },
    };
    int i, k;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        test_session_t session;
        mb_upf_tunnels_t tunnels;
        pfcp_request_t *request = NULL;
        ogs_pfcp_tlv_create_far_t *far = NULL;
        char ran[128];

        create_session(&session, "MULTICAST", "");
        for (k = 1; k <= cases[i].num; k++) {
            ogs_snprintf(ran, sizeof(ran), "{" PLMN ",\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"%06x\"}}", k);
            set_up_delivery(&session, k == 1 ? AMF_ID("2") : AMF_ID("1"), ran, k);
        }
        forget_sent();

        if (cases[i].alternative)
            mb_upf_fails(session.mb_upf);
        else
            mb_upf_restarts(session.mb_upf);
        request = n4mb_request(OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
        CHECK(request != NULL);
        ogs_assert(request);
        memset(&tunnels, 0, sizeof(tunnels));
        far = &request->message->pfcp_session_establishment_request.create_far[0];
        for (k = 0; k < OGS_ARRAY_SIZE(far->add_mbs_unicast_parameters) && far->add_mbs_unicast_parameters[k].presence; k++)
            tunnel_added(&tunnels, &far->add_mbs_unicast_parameters[k]);
        CHECK(tunnels.num == 8);

        if (cases[i].first_goes)
            amf_leaves(&session, AMF_ID("2"));
        for (k = cases[i].changed; k < cases[i].changed + cases[i].num_of_changed; k++) {
            ogs_snprintf(ran, sizeof(ran), "{" PLMN ",\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"%06x\"}}", k);
            ask_for_delivery(&session, AMF_ID("1"), ran, 100 + k);
            CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
        }
        CHECK(!n4mb_request(OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE));

        mb_upf_answer(request, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
        take_tunnel_changes(&tunnels);
        CHECK(tunnels.num == cases[i].num - (cases[i].first_goes ? 1 : 0));
        for (k = cases[i].first_goes ? 2 : 1; k <= cases[i].num; k++) {
            bool changed = k >= cases[i].changed && k < cases[i].changed + cases[i].num_of_changed;

            CHECK(has_teid(&tunnels, changed ? 100 + k : k));
        }
        forget_pfcp_sent();
        release_session(&session);
    }
}

static void error_indication(const test_session_t *session, uint32_t teid, int len)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_session_report_request_t *req = &message->pfcp_session_report_request;
    ogs_pfcp_report_type_t type;
    uint8_t f_teid[] = { 0x01, teid >> 24, teid >> 16, teid >> 8, teid, 10, 20, 30, 40 };

    type.value = 0;
    type.error_indication_report = 1;
    req->report_type.presence = 1;
    req->report_type.u8 = type.value;
    if (len) {
        req->error_indication_report.presence = 1;
        req->error_indication_report.remote_f_teid.presence = 1;
        req->error_indication_report.remote_f_teid.data = f_teid;
        req->error_indication_report.remote_f_teid.len = len;
    }
    mb_upf_report(session->mb_upf, session->seid, message);
}

static ogs_pfcp_tlv_update_far_t *update_far(void)
{
    static ogs_pfcp_tlv_update_far_t none;
    pfcp_request_t *request = n4mb_request(OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);

    return request ? &request->message->pfcp_session_modification_request.update_far[0] : &none;
}

static const ogs_pfcp_tlv_update_far_t *sent_far(int i)
{
    return &pfcp_sent[i].message->pfcp_session_modification_request.update_far[0];
}

/* TS 23.527 V19.5.0 clause 8.3.4 steps 2a, 6 and 7 */
static void test_error_indication_multicast(void)
{
    test_session_t session;

    create_session(&session, "MULTICAST", "");
    set_up_delivery(&session, AMF_ID("1"), RAN("1"), 0x11);
    set_up_delivery(&session, AMF_ID("1"), RAN("2"), 0x22);
    forget_sent();

    error_indication(&session, 0x11, 0);
    CHECK(mb_upf_report_cause == OGS_PFCP_CAUSE_MANDATORY_IE_MISSING && num_of_pfcp_sent == 0);
    error_indication(&session, 0x11, 7);
    CHECK(mb_upf_report_cause == OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT && num_of_pfcp_sent == 0);
    error_indication(&session, 0x33, 9);
    CHECK(mb_upf_report_cause == OGS_PFCP_CAUSE_REQUEST_ACCEPTED && num_of_pfcp_sent == 0);

    /* the DL TEID of the failed NG-RAN is removed */
    error_indication(&session, 0x11, 9);
    CHECK(mb_upf_report_cause == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(update_far()->remove_mbs_unicast_parameters[0].presence && !update_far()->remove_mbs_unicast_parameters[1].presence);
    mb_upf_accept_all();
    CHECK(num_of_sent == 0);

    /* clause 8.4.1.2: "the MB-SMF shall remove this NG RAN node from its MBS session context" */
    receive_request("PATCH", session.uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"INACTIVE\"}]",
            OGS_SBI_CONTENT_PATCH_TYPE);
    mb_upf_accept_all();
    CHECK(is_for(find_sent("POST", TRANSFER), "ranNodeIdList", "2"));
    release_session(&session);

    /* two nodes with the same user plane entity: only the tunnel is gone */
    create_session(&session, "MULTICAST", "");
    set_up_delivery(&session, AMF_ID("1"), RAN("1"), 0x11);
    set_up_delivery(&session, AMF_ID("1"), RAN("2"), 0x11);
    forget_sent();
    error_indication(&session, 0x11, 9);
    CHECK(update_far()->remove_mbs_unicast_parameters[0].presence);
    CHECK(update_far()->apply_action.presence && !(update_far()->apply_action.u16 & OGS_PFCP_APPLY_ACTION_MBSU));
    mb_upf_accept_all();
    receive_request("PATCH", session.uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"INACTIVE\"}]",
            OGS_SBI_CONTENT_PATCH_TYPE);
    mb_upf_accept_all();
    CHECK(is_for(find_sent("POST", TRANSFER), "ranNodeIdList", "12"));
    release_session(&session);
}

/* The transfer of a Setup or Modification Response, without a tunnel if \p teid is 0 */
static ogs_pkbuf_t *setup_response(uint32_t teid)
{
    NGAP_MBSSessionSetupOrModResponseTransfer_t transfer;

    memset(&transfer, 0, sizeof(transfer));
    if (!teid)
        return ogs_asn_encode(&asn_DEF_NGAP_MBSSessionSetupOrModResponseTransfer, &transfer);
    transfer.mBS_SessionTNLInfoNGRAN = CALLOC(1, sizeof(*transfer.mBS_SessionTNLInfoNGRAN));
    transfer.mBS_SessionTNLInfoNGRAN->present = NGAP_MBS_SessionTNLInfoNGRAN_PR_locationindependent;
    transfer.mBS_SessionTNLInfoNGRAN->choice.locationindependent = tunnel_to_asn(teid);
    return ogs_asn_encode(&asn_DEF_NGAP_MBSSessionSetupOrModResponseTransfer, &transfer);
}

/* TS 23.527 V19.5.0 clause 8.3.2.3 steps 3a, 5 and 6: the session is started again in the NG-RAN nodes that lost it, which may
 * be several with the same user plane entity; clause 8.5: they are told of a path failure */
static void test_n3mb_failures_broadcast(void)
{
    test_session_t session;
    sent_request_t *context = NULL;
    ogs_ip_t peer;
    char body[1024];

    create_session(&session, "BROADCAST", ",\"mbsServiceArea\":{\"taiList\":[{" PLMN ",\"tac\":\"000001\"}]}");
    context = find_sent("GET", "/nnrf-disc/v1/nf-instances");
    if (context)
        answer_sent(context, OGS_SBI_HTTP_STATUS_OK, NULL, "{\"validityPeriod\":3600,\"nfInstances\":[" AMF("1", "001") "]}");
    context = find_sent("POST", CONTEXTS);
    CHECK(context != NULL);
    if (!context)
        return;
    ogs_snprintf(body, sizeof(body), "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\","
            "\"mnc\":\"70\"}}},"
            "\"n2MbsSmInfoList\":[{\"ngapIeType\":\"MBS_SES_RSP\",\"ranId\":" RAN("1") ",\"ngapData\":{\"contentId\":"
            "\"ngap-sm\"}},{\"ngapIeType\":\"MBS_SES_RSP\",\"ranId\":" RAN("2") ",\"ngapData\":{\"contentId\":"
            "\"ngap-sm\"}}],\"operationStatus\":\"MBS_SESSION_START_COMPLETE\"}", session.service_id);
    answer_sent_n2(context, OGS_SBI_HTTP_STATUS_CREATED, "http://127.0.1.1:7777" CONTEXTS "/c1", body, setup_response(0x11));
    CHECK(update_far()->add_mbs_unicast_parameters[0].presence);
    mb_upf_accept_all();
    forget_sent();

    memset(&peer, 0, sizeof(peer));
    peer.ipv4 = 1;
    peer.len = OGS_IPV4_LEN;
    peer.addr = inet_addr(RAN_ADDR);
    CHECK(smf_mbs_node_report_path_failure(session.mb_upf, &peer) == 1);
    context = find_sent("POST", CONTEXTS "/c1/update");
    CHECK(is_for(context, "ranIdList", "12") && num_of_pfcp_sent == 0);
    CHECK(context && strstr(context->body, "\"n2MbsInfoChangeInd\":true"));

    /* step 6: “If a new DL F-TEID is received from the NG-RAN, the MB-SMF instructs the MB-UPF to start delivering MBS data
     * towards the new DL F-TEID and to stop doing so towards the old DL F-TEID.” */
    ogs_snprintf(body, sizeof(body), "{\"n2MbsSmInfoList\":[{\"ngapIeType\":\"MBS_SES_RSP\",\"ranId\":" RAN("1") ","
            "\"ngapData\":{\"contentId\":\"ngap-sm\"}},{\"ngapIeType\":\"MBS_SES_RSP\",\"ranId\":" RAN("2") ","
            "\"ngapData\":{\"contentId\":\"ngap-sm\"}}],\"operationStatus\":\"MBS_SESSION_UPDATE_COMPLETE\"}");
    answer_sent_n2(context, OGS_SBI_HTTP_STATUS_OK, NULL, body, setup_response(0x12));
    /* both nodes had the old one, which goes with the second answer */
    CHECK(num_of_pfcp_sent == 2);
    if (num_of_pfcp_sent != 2)
        return;
    CHECK(sent_far(0)->add_mbs_unicast_parameters[0].presence && !sent_far(0)->remove_mbs_unicast_parameters[0].presence);
    CHECK(!sent_far(1)->add_mbs_unicast_parameters[0].presence && sent_far(1)->remove_mbs_unicast_parameters[0].presence);
    mb_upf_accept_all();
    forget_sent();

    /* step 4: a node that takes the data from another 5GC gives none, and nothing changes */
    CHECK(smf_mbs_node_report_path_failure(session.mb_upf, &peer) == 1);
    answer_sent_n2(find_sent("POST", CONTEXTS "/c1/update"), OGS_SBI_HTTP_STATUS_OK, NULL, body, setup_response(0));
    CHECK(num_of_pfcp_sent == 0);
    forget_sent();

    error_indication(&session, 0x12, 9);
    CHECK(update_far()->remove_mbs_unicast_parameters[0].presence);
    mb_upf_accept_all();
    context = find_sent("POST", CONTEXTS "/c1/update");
    CHECK(is_for(context, "ranIdList", "12") && num_of_sent == 1);
    CHECK(context && !strstr(context->body, "n2MbsInfoChangeInd"));
    release_session(&session);
}

static void amf_2_starts_at(const char *time)
{
    static const char profile[] = AMF("2", "001");
    char text[2048];

    ogs_snprintf(text, sizeof(text), "{\"recoveryTime\":\"%s\",%s", time, profile + 1);
    nf_status("NF_PROFILE_CHANGED", AMF_ID("2"), text);
}

static void amf_starts_at(const char *time)
{
    static const char profile[] = AMF("1", "001");
    char text[2048];

    ogs_snprintf(text, sizeof(text), "{\"recoveryTime\":\"%s\",%s", time, profile + 1);
    nf_status("NF_PROFILE_CHANGED", AMF_ID("1"), text);
    if (find_sent("GET", "/nnrf-disc/v1/nf-instances"))
        answer_sent(find_sent("GET", "/nnrf-disc/v1/nf-instances"), OGS_SBI_HTTP_STATUS_OK, NULL,
                "{\"validityPeriod\":3600,\"nfInstances\":[" AMF("1", "001") "]}");
}

/* TS 23.527 V19.5.0 clause 6.2.3: “NF A may consider that all the resources created in the NF B before the NF B recovery time as
 * have been lost.” */
static void test_amf_restart_broadcast(void)
{
    test_session_t session;
    sent_request_t *context = NULL;
    char body[512];
    int i;

    create_session(&session, "BROADCAST", ",\"mbsServiceArea\":{\"taiList\":[{" PLMN ",\"tac\":\"000001\"}]}");
    context = find_sent("GET", "/nnrf-disc/v1/nf-instances");
    if (context)
        answer_sent(context, OGS_SBI_HTTP_STATUS_OK, NULL, "{\"validityPeriod\":3600,\"nfInstances\":[" AMF("1", "001") "]}");
    ogs_snprintf(body, sizeof(body), "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\","
            "\"mnc\":\"70\"}}},\"operationStatus\":\"MBS_SESSION_START_COMPLETE\"}", session.service_id);

    for (i = 0; i < 2; i++) {
        context = find_sent("POST", CONTEXTS);
        CHECK(context != NULL);
        if (!context)
            return;
        answer_sent(context, OGS_SBI_HTTP_STATUS_CREATED, i ? "http://127.0.1.1:7777" CONTEXTS "/c2" :
                "http://127.0.1.1:7777" CONTEXTS "/c1", body);
        mb_upf_accept_all();
        forget_sent();

        /* It started before the context was created */
        amf_starts_at("2020-01-01T00:00:00Z");
        CHECK(num_of_sent == 0);
        if (!i)
            amf_starts_at("2099-01-01T00:00:00Z");
    }
    receive_request("DELETE", session.uri, NULL, NULL);
    CHECK(find_sent("DELETE", CONTEXTS "/c2") && !find_sent("DELETE", CONTEXTS "/c1"));
    mb_upf_accept_all();
    forget_sent();
}

/* A broadcast session with a context, c1, in the AMF 1. Returns the notification URI of the context. */
static void create_in_amf_1(test_session_t *session, char *notify_uri, size_t size)
{
    sent_request_t *context = NULL;
    cJSON *json = NULL;
    char body[512];

    amfs_register();
    nf_status("NF_REGISTERED", AMF_ID("4"), AMF("4", "001"));
    create_session(session, "BROADCAST", ",\"mbsServiceArea\":{\"taiList\":[{" PLMN ",\"tac\":\"000001\"}]}");
    context = find_sent("GET", "/nnrf-disc/v1/nf-instances");
    if (context)
        answer_sent(context, OGS_SBI_HTTP_STATUS_OK, NULL, "{\"validityPeriod\":3600,\"nfInstances\":[" AMF("1", "001") "]}");
    context = find_sent("POST", CONTEXTS);
    ogs_assert(context);
    json = sent_json(context);
    ogs_cpystrn(notify_uri, strstr(jpath(json, "notifyUri")->valuestring, "/namf-mbs-bc"), size);
    cJSON_Delete(json);
    ogs_snprintf(body, sizeof(body), "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\","
            "\"mnc\":\"70\"}}},\"operationStatus\":\"MBS_SESSION_START_COMPLETE\"}", session->service_id);
    answer_sent(context, OGS_SBI_HTTP_STATUS_CREATED, "http://127.0.1.1:7777" CONTEXTS "/c1", body);
    mb_upf_accept_all();
    forget_sent();
}

/* An AMF tells that it has the context */
static int amf_takes(const test_session_t *session, const char *notify_uri, const char *amf_id)
{
    char body[512];

    ogs_snprintf(body, sizeof(body), "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\","
            "\"mnc\":\"70\"}}},\"operationEvents\":[{\"opEventType\":\"AMF_CHANGE\",\"amfId\":\"%s\"}]}", session->service_id, amf_id);
    return receive_request("POST", notify_uri, body, NULL);
}

/* TS 23.527 V19.5.0 clause 8.3.2.4 step 5: “The MB-SMF acknowledges the notification and will send subsequent signalling message
 * for this Broadcast MBS Session via the AMF2.” */
static void test_amf_that_takes_the_context(void)
{
    test_session_t session;
    sent_request_t *update = NULL;
    char notify_uri[128], *between = NULL;
    int i;

    /* Another AMF than the one that the MB-SMF gives it to: what the latter answers does not matter any more */
    for (i = 0; i < 3; i++) {
        create_in_amf_1(&session, notify_uri, sizeof(notify_uri));
        nf_status("NF_DEREGISTERED", AMF_ID("1"), NULL);
        update = find_sent("POST", "127.0.1.2:7777" CONTEXTS "/c1/update");
        CHECK(update && num_of_sent == 1);
        if (!update)
            return;
        CHECK(amf_takes(&session, notify_uri, AMF_ID("4")) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        if (i == 0)
            answer_sent(update, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, NULL);
        else if (i == 1)
            answer_sent(update, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL, NULL);
        else
            time_out_sent(update);
        CHECK(!find_sent("POST", CONTEXTS "/c1/update") && !find_sent("GET", "/nnrf-disc") && num_of_sent == 1);
        if (i < 2) {
            receive_request("DELETE", session.uri, NULL, NULL);
            CHECK(find_sent("DELETE", "127.0.1.4:7777" CONTEXTS "/c1") != NULL);
            mb_upf_accept_all();
            forget_sent();
            continue;
        }
        /* the answer about another one does */
        nf_status("NF_DEREGISTERED", AMF_ID("4"), NULL);
        update = find_sent("POST", "127.0.1.2:7777" CONTEXTS "/c1/update");
        CHECK(update && num_of_sent == 2);
        if (update)
            answer_sent(update, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, NULL);
        CHECK(num_of_sent > 2);
        release_session(&session);
    }

    /* The AMF started after the context was created, and it is not lost for that: that AMF has it since later */
    for (i = 0; i < 2; i++) {
        create_in_amf_1(&session, notify_uri, sizeof(notify_uri));
        ogs_usleep(2000);
        between = ogs_sbi_gmtime_string(ogs_time_now());
        ogs_usleep(2000);
        nf_status("NF_DEREGISTERED", AMF_ID("4"), NULL);
        nf_status("NF_DEREGISTERED", AMF_ID("1"), NULL);
        update = find_sent("POST", "127.0.1.2:7777" CONTEXTS "/c1/update");
        CHECK(update != NULL);
        if (i)
            answer_sent(update, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
        else
            CHECK(amf_takes(&session, notify_uri, AMF_ID("2")) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        forget_sent();
        amf_2_starts_at(between);
        CHECK(num_of_sent == 0);
        amf_2_starts_at("2099-01-01T00:00:00Z");
        CHECK(num_of_sent > 0);
        ogs_free(between);
        release_session(&session);
        nf_status("NF_DEREGISTERED", AMF_ID("2"), NULL);
    }
    amfs_register();
}

/* No other AMF of the set is known when the AMF fails, and the MB-SMF creates another context. An AMF of the set that takes the old
 * one learns whether it is the context or the MBS session that is not there. */
static void test_amf_that_takes_a_replaced_context(void)
{
    test_session_t session;
    cJSON *json = NULL;
    char notify_uri[128];

    create_in_amf_1(&session, notify_uri, sizeof(notify_uri));
    nf_status("NF_DEREGISTERED", AMF_ID("2"), NULL);
    nf_status("NF_DEREGISTERED", AMF_ID("4"), NULL);
    nf_status("NF_DEREGISTERED", AMF_ID("1"), NULL);
    CHECK(!find_sent("POST", CONTEXTS "/c1/update"));
    CHECK(amf_takes(&session, notify_uri, AMF_ID("4")) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    json = answer_json();
    CHECK(jstr_is(json, "cause", "RESOURCE_CONTEXT_NOT_FOUND"));
    cJSON_Delete(json);
    release_session(&session);
    CHECK(amf_takes(&session, notify_uri, AMF_ID("4")) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    amfs_register();
}

static void wait_is_over(void)
{
    ogs_msleep(1050);
    ogs_timer_mgr_expire(ogs_app()->timer_mgr);
    handle_events();
}

/* TS 23.527 V19.5.0 clause 8.3.2.4, step 6: “no Namf_MBSBroadcast_ContextStatusNotify Request is received from any AMF of the AMF set
 * as described in Alternative A” */
static void test_wait_for_the_amf_that_takes_the_context(void)
{
    enum { TAKEN, NOT_TAKEN, BACK, ENDED, WITHOUT_SET, NUM_OF_CASE } i;
    test_session_t session;
    smf_mbs_sess_t *mbs_sess = NULL;
    char notify_uri[128];

    smf_self()->mbs_amf_change_wait = 1;
    for (i = 0; i < NUM_OF_CASE; i++) {
        create_in_amf_1(&session, notify_uri, sizeof(notify_uri));
        mbs_sess = smf_mbs_sess_find_by_mbs_session_ref(strrchr(session.uri, '/') + 1);
        ogs_assert(mbs_sess && ogs_list_first(&mbs_sess->amf_list));
        if (i == WITHOUT_SET)
            ((smf_mbs_amf_t *)ogs_list_first(&mbs_sess->amf_list))->amf_set.known = false;
        nf_status("NF_DEREGISTERED", AMF_ID("1"), NULL);
        CHECK((num_of_sent > 0) == (i == WITHOUT_SET));

        if (i == TAKEN)
            CHECK(amf_takes(&session, notify_uri, AMF_ID("4")) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        else if (i == BACK)
            nf_status("NF_REGISTERED", AMF_ID("1"), AMF("1", "001"));
        else if (i == ENDED)
            release_session(&session);
        forget_sent();
        wait_is_over();
        CHECK(num_of_sent == (i == NOT_TAKEN ? 1 : 0));
        if (i == NOT_TAKEN)
            CHECK(find_sent("POST", CONTEXTS "/c1/update") && !find_sent("POST", "127.0.1.1:7777"));
        forget_sent();
        if (i == ENDED)
            continue;
        receive_request("DELETE", session.uri, NULL, NULL);
        if (i == TAKEN || i == BACK)
            CHECK(find_sent("DELETE", i == TAKEN ? "127.0.1.4:7777" CONTEXTS "/c1" : "127.0.1.1:7777" CONTEXTS "/c1") != NULL);
        mb_upf_accept_all();
        forget_sent();
    }
    smf_self()->mbs_amf_change_wait = 0;
    nf_status("NF_DEREGISTERED", AMF_ID("4"), NULL);
    amfs_register();
}

/* TS 23.527 V19.5.0 clause 8.6 */
static void test_path_failure_multicast(void)
{
    test_session_t session;
    sent_request_t *transfer = NULL;
    update_transfer_t update;
    ogs_ip_t peer;

    create_session(&session, "MULTICAST", "");
    set_up_delivery(&session, AMF_ID("1"), RAN("1"), 0x11);
    set_up_delivery(&session, AMF_ID("1"), RAN("2"), 0);
    forget_sent();

    memset(&peer, 0, sizeof(peer));
    peer.ipv4 = 1;
    peer.len = OGS_IPV4_LEN;
    peer.addr = inet_addr(RAN_ADDR);
    CHECK(smf_mbs_node_report_path_failure(session.mb_upf, &peer) == 1);
    CHECK(update_far()->remove_mbs_unicast_parameters[0].presence);
    mb_upf_accept_all();
    transfer = find_sent("POST", "127.0.1.1:7777" TRANSFER);
    update = update_transfer(transfer);
    CHECK(update.decoded && update.failure && !update.c_teid);
    CHECK(is_for(transfer, "ranNodeIdList", "1") && num_of_sent == 1);

    /* step 8b: the node gives another tunnel */
    set_up_delivery(&session, AMF_ID("1"), RAN("1"), 0x12);
    release_session(&session);
}

static void deactivate(const test_session_t *session, const char *status)
{
    char body[128];

    ogs_snprintf(body, sizeof(body), "[{\"op\":\"replace\",\"path\":\"/activityStatus\",\"value\":\"%s\"}]", status);
    forget_sent();
    receive_request("PATCH", session->uri, body, OGS_SBI_CONTENT_PATCH_TYPE);
    mb_upf_accept_all();
}

/* TS 23.527 V19.5.0 clause 8.4.1.2 */
static void test_amf_failure_multicast(void)
{
    test_session_t session;
    sent_request_t *transfer = NULL;

    create_session(&session, "MULTICAST", "");
    set_up_delivery(&session, AMF_ID("1"), RAN("1"), 0);
    set_up_delivery(&session, AMF_ID("2"), RAN("2"), 0);
    set_up_delivery(&session, AMF_ID("3"), RAN("3"), 0);

    /* step 5: to an alternative AMF of the set, with the NG-RAN nodes of the failed one */
    deactivate(&session, "INACTIVE");
    CHECK(num_of_sent == 3);
    transfer = find_sent("POST", "127.0.1.2:7777" TRANSFER);
    ogs_assert(transfer);
    time_out_sent(transfer);
    CHECK(num_of_sent == 4);
    transfer = &sent[3];
    CHECK(strstr(transfer->uri, "127.0.1.1:7777" TRANSFER) && is_for(transfer, "ranNodeIdList", "2"));
    /* not a second time */
    time_out_sent(transfer);
    CHECK(num_of_sent == 4);
    /* no other AMF in its set */
    transfer = find_sent("POST", "127.0.1.3:7777" TRANSFER);
    ogs_assert(transfer);
    answer_sent(transfer, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, NULL, NULL);
    CHECK(num_of_sent == 4);

    /* the next request finds the nodes of the two with the AMF that is left */
    deactivate(&session, "ACTIVE");
    CHECK(num_of_sent == 2 && is_for(find_sent("POST", "127.0.1.1:7777" TRANSFER), "ranNodeIdList", "12"));
    CHECK(is_for(find_sent("POST", "127.0.1.3:7777" TRANSFER), "ranNodeIdList", "3"));

    /* an AMF that says that it is not available */
    transfer = find_sent("POST", "127.0.1.1:7777" TRANSFER);
    answer_sent(transfer, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, NULL, NULL);
    CHECK(num_of_sent == 3 && strstr(sent[2].uri, "127.0.1.2:7777" TRANSFER) && is_for(&sent[2], "ranNodeIdList", "12"));

    /* "If the MB-SMF is already aware at the start of this procedure that AMF2 has failed, the MB-SMF may already include in
     * step 3 the list of NG RAN Node IDs" */
    nf_status("NF_DEREGISTERED", AMF_ID("2"), NULL);
    deactivate(&session, "INACTIVE");
    CHECK(num_of_sent == 2 && is_for(find_sent("POST", "127.0.1.1:7777" TRANSFER), "ranNodeIdList", "12"));
    nf_status("NF_REGISTERED", AMF_ID("2"), AMF("2", "001"));
    release_session(&session);
}

/* The requests of a type of N2 information that an AMF gets for \p rans */
static int count_transfers(const char *address, const char *type, const char *rans)
{
    int i, count = 0;

    for (i = 0; i < num_of_sent; i++) {
        cJSON *json = NULL;

        if (!strstr(sent[i].uri, TRANSFER) || !strstr(sent[i].uri, address))
            continue;
        json = sent_json(&sent[i]);
        if (jstr_is(json, "n2MbsSmInfo.ngapIeType", type) && is_for(&sent[i], "ranNodeIdList", rans))
            count++;
        cJSON_Delete(json);
    }
    return count;
}

/* TS 23.247 V19.3.0 clause 7.2.2.3: “For the active MBS session, to release radio resources as early as possible, the MB-SMF may trigger Multicast Session Deactivation towards the NG-RAN” */
static void test_release_with_deactivation(void)
{
    static const struct {
        bool on;
        const char *status;
        int count;
    } cases[] = { { true, NULL, 1 }, { true, "INACTIVE", 0 }, { false, NULL, 0 } };
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        test_session_t session;
        smf_mbs_sess_t *mbs_sess = NULL;

        create_session(&session, "MULTICAST", "");
        set_up_delivery(&session, AMF_ID("1"), RAN("1"), 0);
        set_up_delivery(&session, AMF_ID("1"), RAN("2"), 0x22);
        set_up_delivery(&session, AMF_ID("2"), RAN("3"), 0);
        mbs_sess = smf_mbs_upf_find_by_seid(session.seid)->mbs_sess;
        CHECK(mbs_sess && mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_ACTIVE);
        if (cases[i].status && mbs_sess)
            mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_FromString((char *)cases[i].status);
        forget_sent();

        smf_self()->mbs_deactivate_on_release = cases[i].on;
        receive_request("DELETE", session.uri, NULL, NULL);
        CHECK(count_transfers("127.0.1.1:7777", "MBS_SES_DEACT_REQ", "12") == cases[i].count);
        CHECK(count_transfers("127.0.1.2:7777", "MBS_SES_DEACT_REQ", "3") == cases[i].count);
        CHECK(num_of_sent == 2 * cases[i].count);
        mb_upf_accept_all();
        CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        forget_sent();
    }
    smf_self()->mbs_deactivate_on_release = false;

    CHECK(!smf_mbs_deactivate_on_release_configure("maybe") && !smf_self()->mbs_deactivate_on_release);
    CHECK(smf_mbs_deactivate_on_release_configure("true") && smf_self()->mbs_deactivate_on_release);
    CHECK(smf_mbs_deactivate_on_release_configure("false") && !smf_self()->mbs_deactivate_on_release);
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }
    CHECK(smf_self()->mbs_amf_change_wait == 1);
    smf_self()->mbs_amf_change_wait = 0;
    amfs_register();

    test_mb_upf_failure_multicast();
    test_mb_upf_restart_multicast();
    test_tunnels_after_a_restoration();
    test_error_indication_multicast();
    test_n3mb_failures_broadcast();
    test_amf_restart_broadcast();
    test_amf_that_takes_the_context();
    test_amf_that_takes_a_replaced_context();
    test_wait_for_the_amf_that_takes_the_context();
    test_path_failure_multicast();
    test_amf_failure_multicast();
    test_release_with_deactivation();

    printf("smf-mbs-restore: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
