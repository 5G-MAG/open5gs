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
#include "mbs-restore.h"
#include "mbs-upf-group.h"
#include "mbs-upf-nrf.h"

/* The MB-UPFs that the MB-SMF finds in the NRF: TS 23.247 V19.3.0 clause 7.1.3, and TS 29.510 V19.8.0 clause 6.1.6.2.94 */

/* The peer .7 is a UPF that the NRF does not know as an MB-UPF */
static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 16\n    mbs:\n      mbs_sessions: 8\n"
    "smf:\n"
    "  sbi:\n    server:\n      - address: 127.0.0.4\n        port: 7777\n"
    "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
    "  pfcp:\n    server:\n      - address: 127.0.0.4\n    client:\n      upf:\n        - address: 127.0.0.107\n"
    "  gtpc:\n    server:\n      - address: 127.0.0.4\n"
    "  gtpu:\n    server:\n      - address: 127.0.0.4\n"
    "  session:\n    - subnet: 10.45.0.0/16\n      gateway: 10.45.0.1\n"
    "  dns:\n    - 8.8.8.8\n"
    "  serving:\n    - plmn_id:\n        mcc: 001\n        mnc: 01\n"
    "  info:\n    - s_nssai:\n        - sst: 1\n          dnn:\n            - internet\n"
    "  mbUpfDiscovery:\n    enabled: true\n    servingArea: north\n";

#define MBS_SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"
#define NF_INSTANCES "/nnrf-nfm/v1/nf-instances"
#define SUBSCRIPTIONS "/nnrf-nfm/v1/subscriptions"
#define NRF "http://127.0.0.10:7777"

#define PLMN "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define TAI(tac) "{" PLMN ",\"tac\":\"" tac "\"}"
#define AREA(tais) ",\"mbsServiceArea\":{\"taiList\":[" tais "]}"
#define SST_2 ",\"snssai\":{\"sst\":2}"
#define DNN(dnn) ",\"dnn\":\"" dnn "\""

/* The MB-UPF number n, of two digits, has the address 127.0.0.1n */
#define MB_UPF_ID(n) "00000000-bbbb-41ed-8000-0000000000" n
#define INFO(key, sst, rest) "\"" key "\":{\"sNssaiMbUpfInfoList\":[{\"sNssai\":{\"sst\":" sst "}," \
    "\"dnnUpfInfoList\":[{\"dnn\":\"internet\"}]}]" rest "}"
#define PROFILE(n, status, rest, infos) "{\"nfInstanceId\":\"" MB_UPF_ID(n) "\",\"nfType\":\"MB_UPF\",\"nfStatus\":\"" status \
    "\",\"ipv4Addresses\":[\"127.0.0.1" n "\"]" rest ",\"mbUpfInfoList\":{" infos "}}"
#define TAIS(tais) ",\"taiList\":[" tais "]"
#define RANGE(first, last) ",\"taiRangeList\":[{" PLMN ",\"tacRangeList\":[{\"start\":\"" first "\",\"end\":\"" last "\"}]}]"

static char session_uri[128];

/* === The NRF === */

/* TS 23.502 V19.10.0 clause 4.17.6.2, steps 2 and 7 */
static void nrf_notifies(const char *event, const char *id, const char *profile)
{
    char body[2048];

    ogs_snprintf(body, sizeof(body), "{\"event\":\"%s\",\"nfInstanceUri\":\"" NRF NF_INSTANCES "/%s\"%s%s}", event, id,
            profile ? ",\"nfProfile\":" : "", profile ? profile : "");
    CHECK(receive_request("POST", "/nnrf-nfm/v1/nf-status-notify", body, NULL) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
}
#define REGISTERED(n, rest, infos) \
    nrf_notifies("NF_REGISTERED", MB_UPF_ID(n), PROFILE(n, "REGISTERED", rest, infos))
#define CHANGED(n, status, rest, infos) \
    nrf_notifies("NF_PROFILE_CHANGED", MB_UPF_ID(n), PROFILE(n, status, rest, infos))
#define DEREGISTERED(n) nrf_notifies("NF_DEREGISTERED", MB_UPF_ID(n), NULL)

/* === The MB-UPFs === */

static int upf_of(const ogs_pfcp_node_t *node)
{
    return node ? (be32toh(node->config_addr->sin.sin_addr.s_addr) & 0xff) % 100 : 0;
}

static void event_with(ogs_pfcp_node_t *node, ogs_pfcp_message_t *message)
{
    smf_event_t e;

    memset(&e, 0, sizeof(e));
    e.h.id = SMF_EVT_N4_MESSAGE;
    e.pfcp_node = node;
    e.pfcp_message = message;
    e.pkbuf = ogs_pkbuf_alloc(NULL, 8);
    smf_state_operational(&smf_test_sm, &e);
}

/* The MB-UPF that was asked for the PFCP association, 0 for none; it accepts, and has \p retained the PFCP sessions */
static int associate_with(bool retained)
{
    ogs_pfcp_node_t *node = association_asked_to;
    ogs_pfcp_message_t *message = NULL;
    ogs_pfcp_xact_t *xact = NULL;
    uint8_t flags = 0x01;       /* PSREI */

    association_asked_to = NULL;
    if (!node)
        return 0;
    message = ogs_calloc(1, sizeof(*message));
    ogs_assert(message);
    ogs_list_for_each(&node->local_list, xact)
        if (xact->seq[0].type == OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE)
            message->h.sqn = OGS_PFCP_XID_TO_SQN(xact->xid);
    message->h.type = OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE;
    message->pfcp_association_setup_response.cause.presence = 1;
    message->pfcp_association_setup_response.cause.u8 = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    if (retained) {
        message->pfcp_association_setup_response.pfcpasrsp_flags.presence = 1;
        message->pfcp_association_setup_response.pfcpasrsp_flags.data = &flags;
        message->pfcp_association_setup_response.pfcpasrsp_flags.len = 1;
    }
    event_with(node, message);
    return OGS_FSM_CHECK(&node->sm, smf_pfcp_state_associated) ? upf_of(node) : -1;
}

static int associate(void)
{
    return associate_with(false);
}

static void heartbeat(ogs_pfcp_node_t *node, uint32_t recovery_time_stamp)
{
    static uint32_t sequence_number = 0x100;
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));

    ogs_assert(message);
    message->h.type = OGS_PFCP_HEARTBEAT_REQUEST_TYPE;
    message->h.sqn = OGS_PFCP_XID_TO_SQN(++sequence_number);
    message->pfcp_heartbeat_request.recovery_time_stamp.presence = 1;
    message->pfcp_heartbeat_request.recovery_time_stamp.u32 = recovery_time_stamp;
    event_with(node, message);
}

static ogs_pfcp_node_t *peer(int n)
{
    ogs_pfcp_node_t *node = NULL;

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node)
        if (upf_of(node) == n)
            return node;
    return NULL;
}

static void event_of(ogs_pfcp_node_t *node, int id, int timer_id)
{
    smf_event_t e;

    memset(&e, 0, sizeof(e));
    e.h.id = id;
    e.h.timer_id = timer_id;
    e.pfcp_node = node;
    smf_state_operational(&smf_test_sm, &e);
}

/* === MBS sessions === */

/* The MB-UPFs that an MBS session gets, as a bitmap; 0 when it is refused */
static uint32_t create(const char *rest)
{
    uint32_t upfs = 0;
    char body[1024];
    int i;

    session_uri[0] = 0;
    answer.status = 0;
    ogs_snprintf(body, sizeof(body), "{\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":true,\"mbsServInfo\":{"
            "\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}%s}}", rest);
    receive_request("POST", MBS_SESSIONS, body, NULL);
    for (i = 0; i < num_of_pfcp_sent; i++)
        if (pfcp_sent[i].message->h.type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE)
            upfs |= 1u << upf_of(pfcp_sent[i].node);
    mb_upf_accept_all();
    if (answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location)
        ogs_cpystrn(session_uri, strstr(answer.location, MBS_SESSIONS), sizeof(session_uri));
    else
        CHECK(!upfs && answer.status >= 400);
    return upfs;
}

static void release(void)
{
    if (session_uri[0])
        receive_request("DELETE", session_uri, NULL, NULL);
    mb_upf_accept_all();
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == 0);
}

/* The MB-UPFs of an MBS session that is released */
static uint32_t selected(const char *rest)
{
    uint32_t upfs = create(rest);

    if (upfs)
        release();
    return upfs;
}
#define UPF(n) (1u << (n))

/* === Tests === */

/* TS 23.502 V19.10.0 clause 4.17.6.2: “The SMF issues a Nnrf_NFManagement_NFStatusSubscribe Service Operation providing the target
 * UPF Provisioning Information it is interested in.” */
static void test_mb_upf_that_is_registered_already(void)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    sent_request_t *request = NULL;
    bool subscribed = false;
    int i;

    /* a UPF that is not an MB-UPF of the NRF serves no MBS session */
    CHECK(selected("") == 0);

    ogs_sbi_nf_instance_build_default(self);
    ogs_sbi_nf_fsm_init(self);
    smf_mbs_upf_nrf_open();
    ogs_sbi_nf_fsm_init(ogs_sbi_self()->nrf_instance);
    request = find_sent("PUT", NF_INSTANCES);
    ogs_assert(request);
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, NULL, request->body);
    for (i = 0; i < num_of_sent; i++) {
        cJSON *json = strstr(sent[i].uri, SUBSCRIPTIONS) ? sent_json(&sent[i]) : NULL;

        subscribed |= json && jstr_is(json, "subscrCond.nfType", "MB_UPF");
        cJSON_Delete(json);
    }
    CHECK(subscribed);

    request = find_sent("GET", NF_INSTANCES);
    CHECK(request != NULL);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL,
                "{\"_links\":{\"item\":[{\"href\":\"" NRF NF_INSTANCES "/" MB_UPF_ID("08") "\"}],"
                "\"self\":{\"href\":\"" NRF NF_INSTANCES "\"}}}");
    request = find_sent("GET", NF_INSTANCES "/" MB_UPF_ID("08"));
    CHECK(request != NULL && association_asked_to == NULL);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL,
                PROFILE("08", "REGISTERED", "", INFO("1", "1", TAIS(TAI("000001")))));
    CHECK(upf_of(association_asked_to) == 8 && peer(8));
    /* it is not used before it is associated */
    CHECK(selected("") == 0);
    CHECK(associate() == 8);
    CHECK(selected("") == UPF(8));
    forget_sent();
}

/* TS 29.510 V19.8.0 clause 6.1.6.2.94: “List of parameters supported by the MB-UPF per S-NSSAI.” */
static void test_selection_by_the_profile(void)
{
    REGISTERED("09", ",\"priority\":1", INFO("1", "2", "") "," INFO("2", "1", TAIS(TAI("000002")) ",\"priority\":7"));
    CHECK(associate() == 9);

    CHECK(selected(SST_2 DNN("internet")) == UPF(9));
    CHECK(selected(DNN("other")) == 0);
    CHECK(selected(AREA(TAI("000001"))) == UPF(8));
    CHECK(selected(AREA(TAI("000002"))) == UPF(9));
    CHECK(selected(AREA(TAI("000001") "," TAI("000002"))) == (UPF(8) | UPF(9)));
    CHECK(selected(AREA(TAI("000001") "," TAI("000003"))) == 0);
    /* that of the S-NSSAI 2 is not limited; those of the S-NSSAI 1 are */
    CHECK(selected(SST_2 AREA(TAI("000009"))) == UPF(9));
    CHECK(selected("") == (UPF(8) | UPF(9)));

    /* a range of TAIs, and the MB-SMF serving area */
    REGISTERED("10", "", INFO("1", "1", RANGE("000010", "00001f") ",\"mbSmfServingArea\":[\"south\",\"north\"]"));
    CHECK(associate() == 10);
    REGISTERED("11", "", INFO("1", "1", RANGE("000010", "0000ff") ",\"mbSmfServingArea\":[\"south\"]"));
    CHECK(associate() == 11);
    CHECK(selected(AREA(TAI("000010") "," TAI("00001f"))) == UPF(10));
    CHECK(selected(AREA(TAI("000020"))) == 0);
    CHECK(selected("") == (UPF(8) | UPF(9) | UPF(10)));
}

/* TS 29.510 V19.8.0 clause 6.1.6.2.2: “lower values indicate a higher priority” (priority) */
static void test_selection_by_the_priority(void)
{
    int i;

    CHANGED("10", "REGISTERED", ",\"priority\":2", INFO("1", "3", ",\"priority\":1"));
    CHANGED("11", "REGISTERED", ",\"priority\":1", INFO("1", "3", ",\"priority\":6"));
    REGISTERED("12", ",\"priority\":1", INFO("1", "3", ",\"priority\":5"));
    CHECK(associate() == 12);
    for (i = 0; i < 3; i++)
        CHECK(selected(",\"snssai\":{\"sst\":3}") == UPF(12));
    DEREGISTERED("12");
    for (i = 0; i < 3; i++)
        CHECK(selected(",\"snssai\":{\"sst\":3}") == UPF(11));
    /* the same priority: by turns */
    CHANGED("10", "REGISTERED", ",\"priority\":1", INFO("1", "3", ",\"priority\":6"));
    CHECK((selected(",\"snssai\":{\"sst\":3}") | selected(",\"snssai\":{\"sst\":3}")) == (UPF(10) | UPF(11)));
    DEREGISTERED("10");
    DEREGISTERED("11");
    CHECK(selected(",\"snssai\":{\"sst\":3}") == 0);
}

/* The profile changes, and the MB-UPF leaves the NRF, while it has an MBS session */
static void test_changes_with_an_mbs_session(void)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    char uri[128];

    CHECK(create(AREA(TAI("000001"))) == UPF(8));
    ogs_cpystrn(uri, session_uri, sizeof(uri));
    mbs_sess = ogs_list_first(&smf_self()->smf_mbs_sess_list);
    ogs_assert(mbs_sess);

    CHANGED("08", "REGISTERED", "", INFO("1", "1", TAIS(TAI("000005"))));
    CHECK(num_of_pfcp_sent == 0 && smf_mbs_sess_find_by_mbs_session_ref(strrchr(uri, '/') + 1) == mbs_sess);
    CHECK(create(AREA(TAI("000001"))) == 0);
    CHECK(create(AREA(TAI("000005"))) == UPF(8));
    receive_request("DELETE", session_uri, NULL, NULL);
    mb_upf_accept_all();

    CHANGED("08", "UNDISCOVERABLE", "", INFO("1", "1", TAIS(TAI("000005"))));
    CHECK(create(AREA(TAI("000005"))) == 0);
    CHANGED("08", "REGISTERED", "", INFO("1", "1", TAIS(TAI("000005"))));

    /* the MBS session goes on without the NRF */
    DEREGISTERED("08");
    CHECK(create(AREA(TAI("000005"))) == 0);
    CHECK(num_of_pfcp_sent == 0 && smf_mbs_sess_find_by_mbs_session_ref(strrchr(uri, '/') + 1) == mbs_sess);
    ogs_cpystrn(session_uri, uri, sizeof(session_uri));
    release();
    forget_sent();
}

static void test_association_of_one_that_left(void)
{
    ogs_pfcp_node_t *node = peer(8);
    int num = ogs_list_count(&ogs_pfcp_self()->pfcp_peer_list);

    /* no answer to the heartbeats: it is not tried again while the NRF does not have it */
    association_asked_to = NULL;
    event_of(node, SMF_EVT_N4_NO_HEARTBEAT, 0);
    CHECK(OGS_FSM_CHECK(&node->sm, smf_pfcp_state_will_associate) && association_asked_to == NULL);
    REGISTERED("08", "", INFO("1", "1", ""));
    CHECK(association_asked_to == node && ogs_list_count(&ogs_pfcp_self()->pfcp_peer_list) == num);
    association_asked_to = NULL;
    event_of(node, SMF_EVT_N4_TIMER, SMF_TIMER_PFCP_ASSOCIATION);
    CHECK(association_asked_to == node);
    DEREGISTERED("08");
    association_asked_to = NULL;
    event_of(node, SMF_EVT_N4_TIMER, SMF_TIMER_PFCP_ASSOCIATION);
    CHECK(association_asked_to == NULL);
    REGISTERED("08", "", INFO("1", "1", ""));
    CHECK(associate() == 8);
    CHECK(selected(AREA(TAI("000001"))) == UPF(8));

    /* one that is a peer already, or has no address, adds none */
    REGISTERED("07", "", INFO("1", "1", ""));
    CHECK(association_asked_to == NULL && ogs_list_count(&ogs_pfcp_self()->pfcp_peer_list) == num);
    nrf_notifies("NF_REGISTERED", MB_UPF_ID("20"), "{\"nfInstanceId\":\"" MB_UPF_ID("20") "\",\"nfType\":\"MB_UPF\","
            "\"nfStatus\":\"REGISTERED\",\"ipv6Addresses\":[\"::20\"]}");
    CHECK(association_asked_to == NULL && ogs_list_count(&ogs_pfcp_self()->pfcp_peer_list) == num);
}

static int num_of_establishments(void)
{
    int i, num = 0;

    for (i = 0; i < num_of_pfcp_sent; i++)
        if (pfcp_sent[i].message->h.type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE)
            num++;
    return num;
}

static int num_of_association_requests(ogs_pfcp_node_t *node)
{
    ogs_pfcp_xact_t *xact = NULL;
    int num = 0;

    ogs_list_for_each(&node->local_list, xact)
        if (xact->seq[0].type == OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE)
            num++;
    return num;
}

/* TS 29.244 V19.6.0 clause 6.2.6.2.2: without the PFCP Session Retention Information IE, the UP function is to “delete the PFCP
 * sessions that were established with the existing PFCP association” */
static void test_association_again_with_sessions(void)
{
    ogs_pfcp_node_t *node = peer(8);
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *sess = NULL;

    CHANGED("07", "REGISTERED", "", INFO("1", "1", TAIS(TAI("000007"))));
    CHECK(create(AREA(TAI("000001"))) == UPF(8));
    mb_upf_accept_all();
    heartbeat(node, 10);
    forget_pfcp_sent();

    /* the MB-UPF has the N4mb session still */
    event_of(node, SMF_EVT_N4_NO_HEARTBEAT, 0);
    CHECK(association_asked_to == node && retention_asked_for == inet_addr("127.0.0.4"));
    event_of(node, SMF_EVT_N4_TIMER, SMF_TIMER_PFCP_ASSOCIATION);
    CHECK(retention_asked_for == inet_addr("127.0.0.4") && num_of_association_requests(node) == 2);
    CHECK(associate_with(true) == 8 && num_of_pfcp_sent == 0);
    /* a request that came later would end the N4mb session */
    CHECK(num_of_association_requests(node) == 0);
    heartbeat(node, 10);
    CHECK(OGS_FSM_CHECK(&node->sm, smf_pfcp_state_associated) && num_of_pfcp_sent == 0);

    /* it does not have it any more, as it has restarted: it is established again, once */
    event_of(node, SMF_EVT_N4_NO_HEARTBEAT, 0);
    CHECK(retention_asked_for == inet_addr("127.0.0.4"));
    CHECK(associate_with(false) == 8 && num_of_establishments() == 1);
    mb_upf_accept_all();
    heartbeat(node, 20);
    CHECK(OGS_FSM_CHECK(&node->sm, smf_pfcp_state_associated) && num_of_establishments() == 0);

    /* the heartbeats tell of the restart before */
    heartbeat(node, 30);
    CHECK(OGS_FSM_CHECK(&node->sm, smf_pfcp_state_will_associate) && association_asked_to == node && !retention_asked_for);
    CHECK(associate_with(false) == 8 && num_of_establishments() == 1);
    mb_upf_accept_all();
    release();

    /* nothing to retain, and a PDU session */
    event_of(node, SMF_EVT_N4_NO_HEARTBEAT, 0);
    CHECK(association_asked_to == node && !retention_asked_for);
    smf_ue = smf_ue_add_by_supi((char *)"imsi-001010000000008");
    ogs_assert(smf_ue);
    sess = smf_sess_add_by_psi(smf_ue, 5);
    ogs_assert(sess);
    sess->pfcp_node = node;
    event_of(node, SMF_EVT_N4_TIMER, SMF_TIMER_PFCP_ASSOCIATION);
    CHECK(retention_asked_for == inet_addr("127.0.0.4"));
    sess->pfcp_node = NULL;
    smf_sess_remove(sess);
    smf_ue_remove(smf_ue);
    CHECK(associate() == 8);
    CHANGED("07", "REGISTERED", "", INFO("1", "1", ""));
}

/* A PDU session goes to a UPF, not to an MB-UPF of the NRF */
static void test_pdu_session(void)
{
    smf_sess_t sess;
    int i;

    memset(&sess, 0, sizeof(sess));
    sess.session.name = (char *)"internet";
    for (i = 0; i < 4; i++) {
        smf_sess_select_upf(&sess);
        CHECK(upf_of(sess.pfcp_node) == 7);
    }
}

static bool parse(const char *yaml)
{
    yaml_document_t document;
    ogs_yaml_iter_t iter;
    yaml_parser_t parser;
    bool valid;

    ogs_assert(yaml_parser_initialize(&parser));
    yaml_parser_set_input_string(&parser, (const unsigned char *)yaml, strlen(yaml));
    ogs_assert(yaml_parser_load(&parser, &document));
    ogs_yaml_iter_init(&iter, &document);
    valid = smf_mbs_upf_nrf_parse_config(&iter);
    yaml_document_delete(&document);
    yaml_parser_delete(&parser);
    return valid;
}

static void test_configuration(void)
{
    smf_mbs_upf_nrf_final();
    CHECK(!smf_mbs_upf_nrf_enabled());
    CHECK(!parse("enabled: maybe\n"));
    CHECK(!parse("enable: true\n"));
    CHECK(!parse("enabled: true\nservingArea: ''\n"));
    CHECK(parse("enabled: false\n") && !smf_mbs_upf_nrf_enabled());
    /* without it, any peer is used */
    CHECK(selected("") != 0);
    CHECK(parse("enabled: true\n") && smf_mbs_upf_nrf_enabled());
    /* no serving area of its own */
    CHANGED("08", "REGISTERED", "", INFO("1", "1", ",\"mbSmfServingArea\":[\"north\"]"));
    CHECK(selected("") == UPF(7));
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF\n");
        return 2;
    }

    test_mb_upf_that_is_registered_already();
    test_selection_by_the_profile();
    test_selection_by_the_priority();
    test_changes_with_an_mbs_session();
    test_association_of_one_that_left();
    test_association_again_with_sessions();
    test_pdu_session();
    test_configuration();

    printf("smf-mbs-upf-nrf: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
