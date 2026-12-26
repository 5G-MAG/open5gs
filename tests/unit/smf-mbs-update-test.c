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
#include "mbs-context-update.h"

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
    "  info:\n    - s_nssai:\n        - sst: 1\n          dnn:\n            - internet\n";

#define MBS_SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"
#define UPDATE MBS_SESSIONS "/contexts/update"

/* The F-TEIDs of TS 29.274 V19.6.0 figure 8.22-1 with interface type 41 (N19mb), TEID 0x11223344, and the IPv4 address
 * 10.20.30.40 or the IPv6 address 2001:db8::1 */
#define F_TEID_V4 "VwAJAKkRIjNEChQeKA=="
#define F_TEID_V6 "VwAVAGkRIjNEIAENuAAAAAAAAAAAAAAAAQ=="
#define F_TEID_OF_ANOTHER_INTERFACE "VwAJAIARIjNEChQeKA=="   /* 0: S1-U eNodeB GTP-U interface */

static char service_id[8], session_uri[128];

static void create_session(const char *service_type)
{
    char body[768];
    cJSON *json = NULL;

    ogs_snprintf(body, sizeof(body), "{\"mbsSession\":{\"tmgiAllocReq\":true,\"serviceType\":\"%s\","
            "\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}},"
            "\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":5}}}}}}", service_type);
    receive_request("POST", MBS_SESSIONS, body, NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location);
    ogs_assert(answer.location);
    ogs_cpystrn(session_uri, strstr(answer.location, MBS_SESSIONS), sizeof(session_uri));
    json = answer_json();
    ogs_cpystrn(service_id, jpath(json, "mbsSession.mbsSessionId.tmgi.mbsServiceId")->valuestring, sizeof(service_id));
    cJSON_Delete(json);
}

static void release_session(void)
{
    receive_request("DELETE", session_uri, NULL, NULL);
    mb_upf_accept_all();
}

/* A ContextUpdate of an SMF; returns the status of its answer, 0 while it waits */
static int context_update(const char *id, const char *rest)
{
    char body[512];

    ogs_snprintf(body, sizeof(body), "{\"nfcInstanceId\":\"%s\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\","
            "\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}%s}", "smf-2", id, rest);
    return receive_request("POST", UPDATE, body, NULL);
}

/* The Update FAR of the only request that the MB-UPF has to answer */
static ogs_pfcp_tlv_update_far_t *update_far(int i)
{
    static ogs_pfcp_tlv_update_far_t none;

    CHECK(num_of_pfcp_sent == 1);
    if (num_of_pfcp_sent != 1 || pfcp_sent[0].message->h.type != OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE)
        return &none;
    return &pfcp_sent[0].message->pfcp_session_modification_request.update_far[i];
}

/* TS 23.247 V19.3.0 clause 7.2.1.3: “If the DL tunnel info of the UPF is received, the MB-SMF configures the MB-UPF to
 * transmit the multicast MBS session data towards UPF” (step 11c) */
static void test_unicast_transport(void)
{
    ogs_pfcp_tlv_update_far_t *far = NULL;
    static const uint8_t v4[] = { 0x01, 0x00, 0x11, 0x22, 0x33, 0x44, 10, 20, 30, 40 };
    static const uint8_t v6[] = { 0x02, 0x00, 0x11, 0x22, 0x33, 0x44, 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 1 };
    int i;

    create_session("MULTICAST");
    CHECK(context_update(service_id, ",\"requestedAction\":\"START\",\"dlTunnelInfo\":\"" F_TEID_V4 "\"") == 0);
    for (i = 0; i < 2; i++) {       /* in the FAR of each QoS flow */
        far = update_far(i);
        CHECK(far->presence && (far->apply_action.u16 & OGS_PFCP_APPLY_ACTION_MBSU));
        CHECK(far->add_mbs_unicast_parameters[0].outer_header_creation.len == sizeof(v4) &&
                !memcmp(far->add_mbs_unicast_parameters[0].outer_header_creation.data, v4, sizeof(v4)));
        CHECK(!far->add_mbs_unicast_parameters[1].presence);
    }
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);

    /* asked for again, e.g. by another SMF with the same UPF: the MB-UPF has it */
    CHECK(context_update(service_id, ",\"requestedAction\":\"START\",\"dlTunnelInfo\":\"" F_TEID_V4 "\"") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(num_of_pfcp_sent == 0);

    /* another UPF, by IPv6 */
    CHECK(context_update(service_id, ",\"requestedAction\":\"START\",\"dlTunnelInfo\":\"" F_TEID_V6 "\"") == 0);
    far = update_far(0);
    CHECK(far->add_mbs_unicast_parameters[0].outer_header_creation.len == sizeof(v6) &&
            !memcmp(far->add_mbs_unicast_parameters[0].outer_header_creation.data, v6, sizeof(v6)));
    CHECK(!far->remove_mbs_unicast_parameters[0].presence);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);

    /* the AMF that leaves takes the tunnels of its NG-RAN nodes, not those of the UPFs */
    CHECK(context_update(service_id, ",\"leaveInd\":true") == OGS_SBI_HTTP_STATUS_NO_CONTENT && num_of_pfcp_sent == 0);

    /* the UPF releases its tunnel (clause 7.2.2.2) */
    CHECK(context_update(service_id, ",\"requestedAction\":\"TERMINATE\",\"dlTunnelInfo\":\"" F_TEID_V4 "\"") == 0);
    far = update_far(0);
    CHECK(far->remove_mbs_unicast_parameters[0].presence && !far->add_mbs_unicast_parameters[0].presence);
    CHECK(!far->apply_action.presence);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(context_update(service_id, ",\"requestedAction\":\"TERMINATE\",\"dlTunnelInfo\":\"" F_TEID_V4 "\"") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(num_of_pfcp_sent == 0);
    CHECK(context_update(service_id, ",\"requestedAction\":\"TERMINATE\",\"dlTunnelInfo\":\"" F_TEID_V6 "\"") == 0);
    far = update_far(0);
    CHECK(far->apply_action.presence && !(far->apply_action.u16 & OGS_PFCP_APPLY_ACTION_MBSU));
    mb_upf_accept_all();
    release_session();
}

/* The MB-UPF does not take the tunnel: the SMF is told, and may ask again */
static void test_the_mb_upf_refuses(void)
{
    create_session("MULTICAST");
    CHECK(context_update(service_id, ",\"requestedAction\":\"START\",\"dlTunnelInfo\":\"" F_TEID_V4 "\"") == 0);
    ogs_assert(num_of_pfcp_sent == 1);
    mb_upf_answer(&pfcp_sent[0], OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE);
    forget_pfcp_sent();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(context_update(service_id, ",\"requestedAction\":\"START\",\"dlTunnelInfo\":\"" F_TEID_V4 "\"") == 0);
    CHECK(update_far(0)->add_mbs_unicast_parameters[0].presence);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    release_session();
}

/* Step 11d: "If the UPF DL tunnel info for unicast transport is not received by the MB-SMF, multicast transport between MB-UPF
 * and UPF is to be used" */
static void test_multicast_transport(void)
{
    cJSON *json = NULL;

    create_session("MULTICAST");
    CHECK(context_update(service_id, ",\"requestedAction\":\"START\"") == OGS_SBI_HTTP_STATUS_OK && num_of_pfcp_sent == 0);
    json = answer_json();
    CHECK(jnum_is(json, "cTeid", (int)mb_upf_c_teid) && jpath(json, "llSsm.destIpAddr.ipv4Addr"));
    CHECK(!jpath(json, "n2MbsSmInfo"));
    cJSON_Delete(json);
    CHECK(context_update(service_id, ",\"requestedAction\":\"TERMINATE\"") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    release_session();
}

static void test_requests_that_are_refused(void)
{
    create_session("MULTICAST");
    CHECK(context_update(service_id, ",\"dlTunnelInfo\":\"" F_TEID_V4 "\"") == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(answer.body && strstr(answer.body, "MANDATORY_IE_MISSING"));
    CHECK(context_update(service_id, ",\"requestedAction\":\"START\",\"dlTunnelInfo\":\"" F_TEID_OF_ANOTHER_INTERFACE "\"") ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(answer.body && strstr(answer.body, "MANDATORY_IE_INCORRECT"));
    /* shorter than its length says */
    CHECK(context_update(service_id, ",\"requestedAction\":\"START\",\"dlTunnelInfo\":\"VwAJAKkRIjNEChQe\"") ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(context_update("ABCDEF", ",\"requestedAction\":\"START\",\"dlTunnelInfo\":\"" F_TEID_V4 "\"") ==
            OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(answer.body && strstr(answer.body, "UNKNOWN_TMGI"));
    CHECK(num_of_pfcp_sent == 0);
    release_session();
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_unicast_transport();
    test_the_mb_upf_refuses();
    test_multicast_transport();
    test_requests_that_are_refused();

    printf("smf-mbs-update: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
