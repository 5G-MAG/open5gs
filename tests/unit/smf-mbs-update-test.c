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

/* The same tunnel is asked for again before the MB-UPF answers, e.g. by another SMF with the same UPF: everyone gets the answer */
static void test_setup_asked_for_twice(void)
{
    static const char start[] = ",\"requestedAction\":\"START\",\"dlTunnelInfo\":\"" F_TEID_V4 "\"";
    int count, i;

    create_session("MULTICAST");
    count = answer.count;
    CHECK(context_update(service_id, start) == 0 && context_update(service_id, start) == 0);
    CHECK(num_of_pfcp_sent == 1 && answer.count == count);
    mb_upf_accept_all();
    CHECK(answer.count == count + 2 && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(context_update(service_id, start) == OGS_SBI_HTTP_STATUS_NO_CONTENT && num_of_pfcp_sent == 0);
    release_session();

    /* more than those that can wait: the oldest one is refused */
    create_session("MULTICAST");
    count = answer.count;
    for (i = 0; i < SMF_MBS_MAX_NUM_OF_WAITING; i++)
        CHECK(context_update(service_id, start) == 0);
    context_update(service_id, start);
    CHECK(answer.count == count + 1 && answer.status == OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE);
    ogs_assert(num_of_pfcp_sent == 1);
    mb_upf_answer(&pfcp_sent[0], OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE);
    forget_pfcp_sent();
    CHECK(answer.count == count + 1 + SMF_MBS_MAX_NUM_OF_WAITING &&
            answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    release_session();
}

static bool cause_is(const char *cause)
{
    cJSON *json = answer_json();
    bool is = json && jstr_is(json, "cause", cause);

    cJSON_Delete(json);
    return is;
}

/* The tunnel ends, or the MBS session is released, before the MB-UPF answers: the SMFs get an answer all the same */
static void test_setup_that_is_overtaken(void)
{
    static const char start[] = ",\"requestedAction\":\"START\",\"dlTunnelInfo\":\"" F_TEID_V4 "\"";
    static const char terminate[] = ",\"requestedAction\":\"TERMINATE\",\"dlTunnelInfo\":\"" F_TEID_V4 "\"";
    int count;

    create_session("MULTICAST");
    count = answer.count;
    CHECK(context_update(service_id, start) == 0 && context_update(service_id, start) == 0);
    context_update(service_id, terminate);
    CHECK(answer.count == count + 2 && answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR &&
            cause_is("UNSPECIFIED_NF_FAILURE"));
    CHECK(context_update(service_id, start) == 0 && num_of_pfcp_sent == 3);
    ogs_assert(num_of_pfcp_sent == 3);
    mb_upf_answer(&pfcp_sent[0], OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(answer.count == count + 2);
    mb_upf_answer(&pfcp_sent[1], OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(answer.count == count + 3 && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    answer.status = 0;
    mb_upf_answer(&pfcp_sent[2], OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(answer.count == count + 4 && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    forget_pfcp_sent();

    /* the MB-UPF answers the deletion of the PFCP session alone: the end of the tunnel is done then */
    CHECK(context_update(service_id, terminate) == 0);
    receive_request("DELETE", session_uri, NULL, NULL);
    CHECK(answer.count == count + 5 && num_of_pfcp_sent == 2);
    answer.status = 0;
    ogs_assert(num_of_pfcp_sent == 2);
    mb_upf_answer(&pfcp_sent[1], OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(answer.count == count + 6 && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    forget_pfcp_sent();

    create_session("MULTICAST");
    count = answer.count;
    CHECK(context_update(service_id, start) == 0);
    receive_request("DELETE", session_uri, NULL, NULL);
    CHECK(answer.count == count + 1 && num_of_pfcp_sent == 2);
    ogs_assert(num_of_pfcp_sent == 2);
    mb_upf_answer(&pfcp_sent[1], OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(answer.count == count + 2 && answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND && cause_is("UNKNOWN_MBS_SESSION"));
    /* too late */
    mb_upf_answer(&pfcp_sent[0], OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(answer.count == count + 2);
    forget_pfcp_sent();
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

/* A UPF with an address of its own; returns the status of the answer, 0 while it waits */
static int upf_tunnel(const char *action, uint8_t host)
{
    const uint8_t f_teid[] = { 0x57, 0x00, 0x09, 0x00, 0xa9, 0x11, 0x22, 0x33, 0x44, 10, 20, 30, host };
    char encoded[32], rest[128];

    ogs_base64_encode_from_buffer(encoded, sizeof(encoded), f_teid, sizeof(f_teid));
    ogs_snprintf(rest, sizeof(rest), ",\"requestedAction\":\"%s\",\"dlTunnelInfo\":\"%s\"", action, encoded);
    return context_update(service_id, rest);
}

/* The Add MBS Unicast Parameters of the Update FAR of the first QoS flow, of all the requests to the MB-UPF */
static int tunnels_given(void)
{
    int i, k, n = 0;

    for (i = 0; i < num_of_pfcp_sent; i++) {
        ogs_pfcp_tlv_update_far_t *far = &pfcp_sent[i].message->pfcp_session_modification_request.update_far[0];

        for (k = 0; k < (int)OGS_ARRAY_SIZE(far->add_mbs_unicast_parameters); k++)
            if (far->add_mbs_unicast_parameters[k].presence)
                n++;
    }
    return n;
}

static bool deletes_tunnels(void)
{
    const ogs_pfcp_tlv_pfcpsmreq_flags_t *flags = &pfcp_sent[0].message->pfcp_session_modification_request.pfcpsmreq_flags;

    return num_of_pfcp_sent > 0 && flags->presence && (flags->u8 & 0x20);      /* DETEID, bit 6 */
}

#define PATCH_STATUS(status) receive_request("PATCH", session_uri, "[{\"op\":\"replace\",\"path\":\"/activityStatus\"," \
            "\"value\":\"" status "\"}]", OGS_SBI_CONTENT_PATCH_TYPE)

/* At the deactivation, TS 29.244 V19.6.0 clause 5.34.2.4: “optionally, to delete all unicast DL N3mb F-TEIDs and all unicast DL
 * N19mb F-TEIDs”, “by setting the "DETEID" flag to "1" in the PFCPSMReq-Flags”.
 * At the activation, TS 29.244 V19.6.0 clause 5.34.2.4: “provisioning all unicast NG-RAN DL N3mb F-TEIDs and UPF
 * N19mb F-TEID (which are stored and were possibly updated in the MB-SMF)” */
static void test_tunnels_of_an_inactive_session(void)
{
    int host;

    /* not configured: “Otherwise, MB-UPF will keep all unicast DL N3mb F-TEIDs and all unicast DL N19mb F-TEIDs” */
    create_session("MULTICAST");
    CHECK(upf_tunnel("START", 1) == 0);
    mb_upf_accept_all();
    PATCH_STATUS("INACTIVE");
    CHECK(update_far(0)->apply_action.u16 == OGS_PFCP_APPLY_ACTION_DROP && !deletes_tunnels());
    mb_upf_accept_all();
    PATCH_STATUS("ACTIVE");
    CHECK(update_far(0)->apply_action.u16 == (OGS_PFCP_APPLY_ACTION_FSSM | OGS_PFCP_APPLY_ACTION_MBSU));
    CHECK(tunnels_given() == 0);
    mb_upf_accept_all();
    release_session();

    smf_self()->mbs_delete_inactive_tunnels = true;
    create_session("MULTICAST");
    for (host = 1; host <= 9; host++) {
        CHECK(upf_tunnel("START", host) == 0);
        mb_upf_accept_all();
    }
    PATCH_STATUS("INACTIVE");
    CHECK(update_far(0)->apply_action.u16 == OGS_PFCP_APPLY_ACTION_DROP && deletes_tunnels());
    /* refused: asked for once more */
    mb_upf_answer(&pfcp_sent[0], OGS_PFCP_CAUSE_SYSTEM_FAILURE);
    CHECK(num_of_pfcp_sent == 2);
    CHECK(num_of_pfcp_sent == 2 && pfcp_sent[1].message->pfcp_session_modification_request.pfcpsmreq_flags.u8 == 0x20);
    mb_upf_accept_all();

    /* the tunnels that change meanwhile are answered at once and stay in the MB-SMF */
    CHECK(upf_tunnel("START", 10) == OGS_SBI_HTTP_STATUS_NO_CONTENT && num_of_pfcp_sent == 0);
    CHECK(upf_tunnel("TERMINATE", 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT && num_of_pfcp_sent == 0);
    CHECK(upf_tunnel("START", 11) == OGS_SBI_HTTP_STATUS_NO_CONTENT && num_of_pfcp_sent == 0);

    /* ten tunnels: eight fit in the Update FAR of the activation */
    PATCH_STATUS("ACTIVE");
    CHECK(num_of_pfcp_sent == 3 && tunnels_given() == 10);
    CHECK(pfcp_sent[0].message->pfcp_session_modification_request.update_far[0].apply_action.u16 ==
            (OGS_PFCP_APPLY_ACTION_FSSM | OGS_PFCP_APPLY_ACTION_MBSU));
    CHECK(pfcp_sent[0].message->pfcp_session_modification_request.update_far[1].add_mbs_unicast_parameters[7].presence);
    CHECK(!deletes_tunnels());
    mb_upf_accept_all();

    /* all of them end while it is inactive */
    PATCH_STATUS("INACTIVE");
    CHECK(deletes_tunnels());
    mb_upf_accept_all();
    for (host = 2; host <= 11; host++)
        CHECK(upf_tunnel("TERMINATE", host) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    PATCH_STATUS("ACTIVE");
    CHECK(update_far(0)->apply_action.u16 == OGS_PFCP_APPLY_ACTION_FSSM && tunnels_given() == 0);
    mb_upf_accept_all();
    release_session();
    smf_self()->mbs_delete_inactive_tunnels = false;
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_unicast_transport();
    test_setup_asked_for_twice();
    test_setup_that_is_overtaken();
    test_the_mb_upf_refuses();
    test_multicast_transport();
    test_requests_that_are_refused();
    test_tunnels_of_an_inactive_session();

    printf("smf-mbs-update: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
