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
 * IP multicast over the PDU sessions at the SMF (TS 29.512 V19.8.0 clause C.3, TS 29.244 V19.6.0 clause 5.25): the policy decisions
 * of the PCF, the PFCP rules that the UPF gets, what it answers and reports, and what the PCF is told.
 */

#include <unistd.h>

#include "binding.h"
#include "gsm-build.h"
#include "iptv.h"
#include "mbs-assoc.h"
#include "metrics.h"
#include "n4-handler.h"
#include "npcf-build.h"
#include "npcf-handler.h"
#include "pfcp-path.h"
#include "sbi-path.h"
#include "smf-sm.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* The text of what was sent is the expected one */
#define IS(actual, expected) do { \
    const char *text = (actual); \
    CHECK(!strcmp(text, expected)); \
    if (strcmp(text, expected)) \
        fprintf(stderr, "     '%s'\n     instead of\n     '%s'\n", text, expected); \
} while (0)

static const char *test_config =
    "logger:\n"
    "  level: fatal\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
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
    "        - address: 127.0.0.8\n"
    "  gtpc:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  gtpu:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  session:\n"
    "    - subnet: 10.45.0.0/16\n"
    "      gateway: 10.45.0.1\n"
    "    - subnet: 2001:db8:cafe::/48\n"
    "      gateway: 2001:db8:cafe::1\n"
    "  dns:\n"
    "    - 8.8.8.8\n"
    "  iptv:\n"
    "    enabled: true\n"
    "    mld_rule: join-mld\n";

static ogs_pfcp_node_t *upf, *mb_upf;

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-iptv-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-iptv", "-c", path, NULL };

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
    smf_metrics_init();
    ogs_gtp_context_init(ogs_app()->pool.nf * OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    smf_context_init();
    if (ogs_gtp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_sbi_context_parse_config("smf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (smf_context_parse_config() != OGS_OK) return OGS_ERROR;

    ogs_assert(ogs_list_first(&ogs_pfcp_self()->pfcp_list));
    ogs_pfcp_self()->pfcp_addr = ((ogs_socknode_t *)ogs_list_first(&ogs_pfcp_self()->pfcp_list))->addr;
    upf = ogs_list_first(&ogs_pfcp_self()->pfcp_peer_list);
    ogs_assert(upf);
    mb_upf = ogs_list_next(upf);
    ogs_assert(mb_upf);
    mb_upf->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
    upf->up_function_features.ftup = 1;
    upf->up_function_features.iptv = 1;
    upf->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
    if (ogs_pfcp_ue_pool_generate() != OGS_OK) return OGS_ERROR;
    ogs_pfcp_xact_init();
    return OGS_OK;
}

/* === What the SMF sends =============================================== */

/* N4: the messages since the last forget_messages() */
typedef struct n4_message_s {
    ogs_pfcp_node_t *node;
    uint64_t seid;
    uint8_t type;
    ogs_pfcp_xact_t *xact;
    ogs_pfcp_message_t *message;
    ogs_pkbuf_t *pkbuf;
} n4_message_t;

static n4_message_t n4[16];
static int num_of_n4;

int __wrap_ogs_pfcp_xact_update_tx(ogs_pfcp_xact_t *xact, ogs_pfcp_header_t *hdesc, ogs_pkbuf_t *pkbuf);
int __wrap_ogs_pfcp_xact_update_tx(ogs_pfcp_xact_t *xact, ogs_pfcp_header_t *hdesc, ogs_pkbuf_t *pkbuf)
{
    n4_message_t *sent = &n4[num_of_n4++];
    ogs_pfcp_header_t *h = NULL;

    ogs_assert(num_of_n4 <= OGS_ARRAY_SIZE(n4));
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    h = (ogs_pfcp_header_t *)pkbuf->data;
    memset(h, 0, OGS_PFCP_HEADER_LEN);
    h->version = 1;
    h->seid_presence = 1;
    h->type = hdesc->type;
    sent->node = xact->node;
    sent->seid = hdesc->seid;
    sent->type = hdesc->type;
    sent->xact = xact;
    sent->pkbuf = pkbuf;
    sent->message = ogs_pfcp_parse_msg(pkbuf);
    ogs_assert(sent->message);
    return OGS_OK;
}

int __wrap_ogs_pfcp_xact_commit(ogs_pfcp_xact_t *xact);
int __wrap_ogs_pfcp_xact_commit(ogs_pfcp_xact_t *xact)
{
    return OGS_OK;
}

static int n1n2_count;

void __wrap_smf_namf_comm_send_n1_n2_message_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, smf_n1_n2_message_transfer_param_t *param);
void __wrap_smf_namf_comm_send_n1_n2_message_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, smf_n1_n2_message_transfer_param_t *param)
{
    n1n2_count++;
    if (param->n1smbuf)
        ogs_pkbuf_free(param->n1smbuf);
    if (param->n2smbuf)
        ogs_pkbuf_free(param->n2smbuf);
}

/* The bodies of the requests to the PCF, each followed by a line end */
static char to_pcf[4000];

int __wrap_smf_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(smf_sess_t *sess, void *data), smf_sess_t *sess, ogs_sbi_stream_t *to, int state, void *data);
int __wrap_smf_sbi_discover_and_send(OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(smf_sess_t *sess, void *data), smf_sess_t *sess, ogs_sbi_stream_t *to, int state, void *data)
{
    ogs_sbi_request_t *request = build(sess, data);
    cJSON *body = NULL;
    char *text = NULL;
    size_t len = strlen(to_pcf);

    ogs_assert(request);
    CHECK(service_name == OpenAPI_service_name_npcf_smpolicycontrol);
    CHECK(request->h.uri && !strcmp(request->h.uri, "http://127.0.0.13:7777/npcf-smpolicycontrol/v1/sm-policies/1/update"));
    body = cJSON_Parse(request->http.content);
    text = body ? cJSON_PrintUnformatted(body) : NULL;
    CHECK(text != NULL);
    snprintf(to_pcf + len, sizeof(to_pcf) - len, "%s\n", text ? text : "");
    cJSON_free(text);
    cJSON_Delete(body);
    ogs_sbi_request_free(request);
    return OGS_OK;
}

static int http_status;

static bool send_response(ogs_sbi_stream_t *to, ogs_sbi_response_t *response)
{
    http_status = response->status;
    ogs_sbi_response_free(response);
    return true;
}

static void forget_messages(void)
{
    int i;

    for (i = 0; i < num_of_n4; i++) {
        ogs_pfcp_message_free(n4[i].message);
        ogs_pkbuf_free(n4[i].pkbuf);
    }
    memset(n4, 0, sizeof(n4));
    num_of_n4 = 0;
    n1n2_count = 0;
    to_pcf[0] = 0;
}

/* === N4 as text ======================================================= */

static char text[4000];

static void add(const char *format, ...)
{
    size_t len = strlen(text);
    va_list ap;

    va_start(ap, format);
    vsnprintf(text + len, sizeof(text) - len, format, ap);
    va_end(ap);
}

static void add_channels(ogs_pfcp_tlv_ip_multicast_addressing_info_within_pfcp_session_establishment_request_t *info)
{
    ogs_pfcp_ip_multicast_flow_t flow;
    uint16_t offending = 0;
    char buf[OGS_ADDRSTRLEN];
    int i;

    for (i = 0; i < OGS_PFCP_MAX_IP_MULTICAST_FLOW && info[i].presence; i++) {
        CHECK(ogs_pfcp_parse_ip_multicast_flow(&flow, &info[i].ip_multicast_address, info[i].source_ip_address, &offending) ==
                OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
        add(" %s", flow.group.start.ipv6 ? OGS_INET6_NTOP(flow.group.start.addr6, buf) : OGS_INET_NTOP(&flow.group.start.addr, buf));
        if (flow.num_of_source)
            add("<%s", flow.source[0].addr.ipv6 ?
                    OGS_INET6_NTOP(flow.source[0].addr.addr6, buf) : OGS_INET_NTOP(&flow.source[0].addr.addr, buf));
    }
}

static const char *action_of(smf_sess_t *sess, uint32_t far_id)
{
    ogs_pfcp_far_t *far = ogs_pfcp_far_find(&sess->pfcp, far_id);

    if (!far)
        return "NO FAR";
    switch (far->apply_action) {
    case OGS_PFCP_APPLY_ACTION_IPMA: return "accept";
    case OGS_PFCP_APPLY_ACTION_IPMD: return "deny";
    case OGS_PFCP_APPLY_ACTION_DROP: return "drop";
    case OGS_PFCP_APPLY_ACTION_FORW: return "forward";
    default: return "OTHER";
    }
}

/* The rules of IPTV of the N4 message \p i, with a line for each PDR: "+" a new one with its precedence, "=" one that changes and
 * "-" one that is removed. QFI n and URR, if it has the one of the joins. */
static const char *rules(smf_sess_t *sess, int i)
{
    ogs_pfcp_session_modification_request_t *req = NULL;
    int j, k;

    text[0] = 0;
    if (i >= num_of_n4)
        return "NOTHING";
    CHECK(n4[i].type == OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE && n4[i].seid == sess->upf_n4_seid);
    req = &n4[i].message->pfcp_session_modification_request;
    for (j = 0; j < OGS_ARRAY_SIZE(req->create_pdr) && req->create_pdr[j].presence; j++) {
        ogs_pfcp_tlv_create_pdr_t *pdr = &req->create_pdr[j];

        add("+");
        if (pdr->pdi.source_interface.u8 == OGS_PFCP_INTERFACE_ACCESS) {
            ogs_pfcp_f_teid_t *f_teid = pdr->pdi.local_f_teid.data;

            CHECK(pdr->pdi.local_f_teid.presence && be32toh(f_teid->teid) == sess->local_ul_teid && !f_teid->ch);
            CHECK(!pdr->pdi.ip_multicast_addressing_info[0].presence);
            if (pdr->activate_predefined_rules[0].presence) {
                CHECK(pdr->activate_predefined_rules[0].len == 8 && !memcmp(pdr->activate_predefined_rules[0].data, "join-mld", 8));
                CHECK(!pdr->pdi.sdf_filter[0].presence);
                add("mld ");
            } else {
                ogs_pfcp_sdf_filter_t filter;

                CHECK(ogs_pfcp_parse_sdf_filter(&filter, &pdr->pdi.sdf_filter[0]) == pdr->pdi.sdf_filter[0].len);
                CHECK(filter.fd && !strncmp(filter.flow_description, "permit out 2 from any to assigned", filter.flow_description_len));
                add("igmp ");
            }
        } else {
            CHECK(!pdr->ip_multicast_addressing_info[0].presence && pdr->pdi.ip_multicast_addressing_info[0].presence);
            add("data ");
        }
        add("%s %u", action_of(sess, pdr->far_id.u32), pdr->precedence.u32);
        if (pdr->qer_id.presence) {
            ogs_pfcp_qer_t *qer = ogs_pfcp_qer_find(&sess->pfcp, pdr->qer_id.u32);

            add(" QFI %d", qer ? qer->qfi : -1);
        }
        for (k = 0; k < OGS_ARRAY_SIZE(pdr->urr_id) && pdr->urr_id[k].presence; k++) {
            ogs_pfcp_urr_t *urr = ogs_pfcp_urr_find(&sess->pfcp, pdr->urr_id[k].u32);

            if (urr && urr->rep_triggers.ip_multicast_join_leave)
                add(" URR");
        }
        add(":");
        add_channels(pdr->ip_multicast_addressing_info);
        add_channels(pdr->pdi.ip_multicast_addressing_info);
        add("\n");
    }
    for (j = 0; j < OGS_ARRAY_SIZE(req->update_pdr) && req->update_pdr[j].presence; j++) {
        add("=:");
        add_channels(req->update_pdr[j].ip_multicast_addressing_info);
        add_channels(req->update_pdr[j].pdi.ip_multicast_addressing_info);
        add("\n");
    }
    for (j = 0; j < OGS_ARRAY_SIZE(req->remove_pdr) && req->remove_pdr[j].presence; j++)
        add("-\n");
    for (j = 0; j < OGS_ARRAY_SIZE(req->create_far) && req->create_far[j].presence; j++)
        ;
    if (j)
        add("%d FARs%s\n", j, req->create_urr[0].presence ? " and a URR" : "");
    return text;
}

/* === The PDU session, the PCF and the UPF ============================= */

#define DEFAULT_QFI 1

static smf_sess_t *pdu_session(uint8_t type)
{
    smf_ue_t *smf_ue = smf_ue_add_by_supi("imsi-001011234567801");
    smf_sess_t *sess = NULL;
    smf_bearer_t *qos_flow = NULL;

    ogs_assert(smf_ue);
    sess = smf_sess_add_by_psi(smf_ue, 5);
    ogs_assert(sess);
    CHECK(OGS_SBI_FEATURES_IS_SET(sess->smpolicycontrol_features, OGS_SBI_NPCF_SMPOLICYCONTROL_WWC));
    sess->session.name = ogs_strdup("internet");
    sess->session.session_type = type;
    sess->session.qos.index = 9;
    sess->session.qos.arp.priority_level = 8;
    sess->session.qos.arp.pre_emption_capability = OGS_5GC_PRE_EMPTION_DISABLED;
    sess->session.qos.arp.pre_emption_vulnerability = OGS_5GC_PRE_EMPTION_DISABLED;
    CHECK(smf_sess_set_ue_ip(sess) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    PCF_SM_POLICY_STORE(sess, "http://127.0.0.13:7777/npcf-smpolicycontrol/v1/sm-policies/1", "1");
    sess->pfcp_node = upf;
    sess->upf_n4_seid = 0x1001;
    sess->up_cnx_state = OpenAPI_up_cnx_state_ACTIVATED;
    qos_flow = smf_qos_flow_add(sess);
    ogs_assert(qos_flow && qos_flow->qfi == DEFAULT_QFI);
    qos_flow->qos.index = 9;
    qos_flow->qos.arp.priority_level = 8;
    qos_flow->dl_far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;
    qos_flow->dl_pdr->precedence = 65535;
    ogs_assert(ogs_getaddrinfo(&sess->local_ul_addr, AF_INET, "127.0.0.7", OGS_GTPV1_U_UDP_PORT, 0) == OGS_OK);
    sess->local_ul_teid = 0x1234;
    return sess;
}

static void end(smf_sess_t *sess)
{
    smf_mbs_sess_t *mbs_sess = NULL, *next = NULL;

    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));
    ogs_list_for_each_safe(&smf_self()->smf_mbs_sess_list, next, mbs_sess)
        smf_mbs_sess_release(mbs_sess);
    forget_messages();
    ogs_pfcp_xact_delete_all(upf);
}

static struct {
    ogs_sbi_stream_common_t common;
} stream;
static ogs_sbi_server_t server;
static ogs_sbi_server_actions_t server_actions;

/* The PCF sends a decision, an SmPolicyDecision with \' instead of quotation marks */
static void decide(smf_sess_t *sess, const char *decision)
{
    ogs_sbi_message_t message;
    char *json = ogs_msprintf("{\"resourceUri\":\"http://pcf/1\",\"smPolicyDecision\":%s}", decision), *p = NULL;
    cJSON *item = NULL;

    ogs_assert(json);
    for (p = json; *p; p++)
        if (*p == '\'')
            *p = '"';
    item = cJSON_Parse(json);
    ogs_assert(item);
    memset(&message, 0, sizeof(message));
    message.SmPolicyNotification = OpenAPI_sm_policy_notification_parseFromJSON(item);
    ogs_assert(message.SmPolicyNotification);
    forget_messages();
    http_status = 0;
    CHECK(smf_npcf_smpolicycontrol_handle_update_notify(sess, (ogs_sbi_stream_t *)&stream, &message));
    CHECK(http_status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    OpenAPI_sm_policy_notification_free(message.SmPolicyNotification);
    cJSON_Delete(item);
    ogs_free(json);
}

/* The PCF answers a report of the SMF with a decision, "{}" when it does not change the policies */
static void answer_report(smf_sess_t *sess, const char *decision)
{
    ogs_sbi_message_t message;
    char *json = ogs_strdup(decision), *p = NULL;
    cJSON *item = NULL;
    smf_event_t e;

    ogs_assert(json);
    for (p = json; *p; p++)
        if (*p == '\'')
            *p = '"';
    item = cJSON_Parse(json);
    ogs_assert(item);
    memset(&message, 0, sizeof(message));
    message.h.service.name = OpenAPI_service_name_ToString(OpenAPI_service_name_npcf_smpolicycontrol);
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_SM_POLICIES;
    message.h.resource.component[1] = (char *)"1";
    message.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_UPDATE;
    message.res_status = OGS_SBI_HTTP_STATUS_OK;
    message.SmPolicyDecision = OpenAPI_sm_policy_decision_parseFromJSON(item);
    ogs_assert(message.SmPolicyDecision);
    forget_messages();
    memset(&e, 0, sizeof(e));
    e.h.id = OGS_EVENT_SBI_CLIENT;
    e.h.sbi.message = &message;
    e.sess_id = sess->id;
    sess->sm.state = (ogs_fsm_handler_t)smf_gsm_state_operational;
    ogs_fsm_dispatch(&sess->sm, &e);
    OpenAPI_sm_policy_decision_free(message.SmPolicyDecision);
    cJSON_Delete(item);
    ogs_free(json);
}

#define FLOW(source, group) "{'flowDescription':'permit out ip from " source " to " group "','flowDirection':'DOWNLINK'}"
#define ALLOW "'allow':{'tcId':'allow','mulAccCtrl':'ALLOWED'}"
#define DENY "'deny':{'tcId':'deny','mulAccCtrl':'NOT_ALLOWED'}"
#define RULE(id, tc, precedence, flows) \
    "'" id "':{'pccRuleId':'" id "','precedence':" precedence ",'refTcData':['" tc "'],'flowInfos':[" flows "]}"
#define TRIGGERS "'policyCtrlReqTriggers':['5G_RG_JOIN','5G_RG_LEAVE']"

/* The UPF answers the N4 message \p i; what the SMF sends then comes after it */
static void upf_answers(smf_sess_t *sess, int i, uint8_t cause)
{
    ogs_pfcp_session_modification_response_t rsp;

    CHECK(i < num_of_n4);
    if (i >= num_of_n4)
        return;
    memset(&rsp, 0, sizeof(rsp));
    rsp.cause.presence = 1;
    rsp.cause.u8 = cause;
    smf_5gc_n4_handle_session_modification_response(sess, n4[i].xact, &rsp);
    smf_iptv_update(sess);
}

#define ACCEPTED OGS_PFCP_CAUSE_REQUEST_ACCEPTED

/* === The tests ======================================================== */

static void test_rules_of_a_decision(void)
{
    smf_sess_t *sess = pdu_session(OGS_PDU_SESSION_TYPE_IPV4V6);

    decide(sess, "{'pccRules':{"
            RULE("one", "allow", "20", FLOW("any", "239.1.1.1") "," FLOW("192.0.2.1", "232.1.1.1") "," FLOW("any", "ff1e::1")) ","
            RULE("two", "deny", "10", FLOW("192.0.2.9", "239.1.1.1")) "},"
            "'traffContDecs':{" ALLOW "," DENY "}," TRIGGERS "}");
    CHECK(num_of_n4 == 1 && n1n2_count == 0);
    IS(rules(sess, 0),
            "+igmp accept 20 URR: 239.1.1.1 232.1.1.1<192.0.2.1\n"
            "+data forward 20 QFI 1: 239.1.1.1 232.1.1.1<192.0.2.1 ff1e::1\n"
            "+mld accept 20 URR: ff1e::1\n"
            "+igmp deny 10: 239.1.1.1<192.0.2.9\n"
            "+igmp deny 65534:\n"
            "+mld deny 65534:\n"
            "3 FARs and a URR\n");
    upf_answers(sess, 0, ACCEPTED);
    CHECK(num_of_n4 == 1);

    /* one more channel, and another one less: the PDRs change */
    decide(sess, "{'pccRules':{'one':{'pccRuleId':'one','flowInfos':["
            FLOW("any", "239.1.1.1") "," FLOW("any", "239.1.1.7") "," FLOW("any", "ff1e::1") "]}}}");
    IS(rules(sess, 0), "=: 239.1.1.1 239.1.1.7\n=: 239.1.1.1 239.1.1.7 ff1e::1\n");
    upf_answers(sess, 0, ACCEPTED);
    CHECK(num_of_n4 == 1);

    /* the same decision again changes nothing */
    decide(sess, "{'traffContDecs':{" ALLOW "}}");
    CHECK(num_of_n4 == 0);
    /* the Traffic Control Data changes alone */
    decide(sess, "{'traffContDecs':{'allow':{'tcId':'allow','mulAccCtrl':'NOT_ALLOWED'}}}");
    IS(rules(sess, 0), "+igmp deny 20: 239.1.1.1 239.1.1.7\n+mld deny 20: ff1e::1\n-\n-\n-\n");
    upf_answers(sess, 0, ACCEPTED);

    /* without rules there is no access control */
    decide(sess, "{'pccRules':{'one':null,'two':null}}");
    IS(rules(sess, 0), "-\n-\n-\n-\n-\n");
    upf_answers(sess, 0, ACCEPTED);
    CHECK(num_of_n4 == 1);
    IS(to_pcf, "");

    /* a rule that refers to the Traffic Control Data of an earlier decision */
    decide(sess, "{'pccRules':{" RULE("three", "deny", "30", FLOW("any", "239.1.1.9")) "}}");
    IS(rules(sess, 0), "+igmp deny 30: 239.1.1.9\n+igmp deny 65534:\n+mld deny 65534:\n");
    upf_answers(sess, 0, ACCEPTED);
    decide(sess, "{'pccRules':{'three':null},'traffContDecs':{'deny':null}}");
    IS(rules(sess, 0), "-\n-\n-\n");
    upf_answers(sess, 0, ACCEPTED);
    decide(sess, "{'pccRules':{" RULE("three", "deny", "30", FLOW("any", "239.1.1.9")) "}}");
    CHECK(num_of_n4 == 0);
    end(sess);
}

/* Only the rules for the address family of the PDU session, and none for what is not a multicast channel */
static void test_ipv4_only(void)
{
    smf_sess_t *sess = pdu_session(OGS_PDU_SESSION_TYPE_IPV4);

    decide(sess, "{'pccRules':{" RULE("one", "allow", "20", FLOW("any", "239.1.1.1") "," FLOW("any", "ff1e::1") ","
                FLOW("any", "192.0.2.7") "," FLOW("any", "239.1.0.0/16")) "},'traffContDecs':{" ALLOW "}}");
    IS(rules(sess, 0), "+igmp accept 20: 239.1.1.1\n+data forward 20 QFI 1: 239.1.1.1\n+igmp deny 65534:\n3 FARs and a URR\n");
    end(sess);
}

/* A PDU session that ends leaves nothing in memory */
static void test_memory(void)
{
    size_t blocks;

    test_ipv4_only();
    blocks = talloc_total_blocks(__ogs_talloc_core);
    test_ipv4_only();
    CHECK(talloc_total_blocks(__ogs_talloc_core) == blocks);
}

/* Decisions that come before the UPF answers, and answers that refuse */
static void test_crossing_and_refusal(void)
{
    smf_sess_t *sess = pdu_session(OGS_PDU_SESSION_TYPE_IPV4);
    ogs_pfcp_xact_t *xact = NULL;
    ogs_pfcp_session_modification_response_t rsp;

    decide(sess, "{'pccRules':{" RULE("one", "allow", "20", FLOW("any", "239.1.1.1")) "},'traffContDecs':{" ALLOW "}}");
    CHECK(num_of_n4 == 1);
    xact = n4[0].xact;
    decide(sess, "{'pccRules':{'one':{'pccRuleId':'one','flowInfos':[" FLOW("any", "239.1.1.2") "]}}}");
    CHECK(num_of_n4 == 0);
    memset(&rsp, 0, sizeof(rsp));
    rsp.cause.presence = 1;
    rsp.cause.u8 = ACCEPTED;
    smf_5gc_n4_handle_session_modification_response(sess, xact, &rsp);
    IS(rules(sess, 0), "=: 239.1.1.2\n=: 239.1.1.2\n");

    /* the UPF goes on with what it had, the PCF is told, and it is not asked for again */
    upf_answers(sess, 0, OGS_PFCP_CAUSE_REQUEST_REJECTED);
    CHECK(num_of_n4 == 1);
    IS(to_pcf, "{\"ruleReports\":[{\"pccRuleIds\":[\"one\"],\"ruleStatus\":\"INACTIVE\",\"failureCode\":\"NF_MAL\"}]}\n");
    smf_iptv_update(sess);
    CHECK(num_of_n4 == 1);
    /* until the policy changes: the difference is with what the UPF has */
    decide(sess, "{'pccRules':{'one':{'pccRuleId':'one','flowInfos':[" FLOW("any", "239.1.1.1") "]}}}");
    CHECK(num_of_n4 == 0);
    decide(sess, "{'pccRules':{" RULE("two", "allow", "30", FLOW("any", "239.1.1.3")) "},'traffContDecs':{" ALLOW "}}");
    IS(rules(sess, 0), "+igmp accept 30: 239.1.1.3\n+data forward 30 QFI 1: 239.1.1.3\n");
    /* no answer: smf_iptv_n4_answered() is what the timeout calls */
    smf_iptv_n4_answered(sess, n4[0].xact->xid, false);
    IS(to_pcf, "{\"ruleReports\":[{\"pccRuleIds\":[\"two\"],\"ruleStatus\":\"INACTIVE\",\"failureCode\":\"NF_MAL\"}]}\n");
    decide(sess, "{'pccRules':{'two':null}}");
    CHECK(num_of_n4 == 0);
    end(sess);
}

/* The PCF gives its policies with the answer to a report too */
static void test_decision_in_the_answer_to_a_report(void)
{
    smf_sess_t *sess = pdu_session(OGS_PDU_SESSION_TYPE_IPV4);

    decide(sess, "{'pccRules':{" RULE("one", "allow", "20", FLOW("any", "239.1.1.1")) "},'traffContDecs':{" ALLOW "}}");
    upf_answers(sess, 0, OGS_PFCP_CAUSE_REQUEST_REJECTED);
    IS(to_pcf, "{\"ruleReports\":[{\"pccRuleIds\":[\"one\"],\"ruleStatus\":\"INACTIVE\",\"failureCode\":\"NF_MAL\"}]}\n");

    /* no change: the rule that failed is not asked for again */
    answer_report(sess, "{}");
    CHECK(num_of_n4 == 0 && to_pcf[0] == '\0');

    answer_report(sess, "{'pccRules':{'one':null,"
            RULE("two", "allow", "30", FLOW("any", "239.1.1.3")) "},'traffContDecs':{" ALLOW "}}");
    CHECK(num_of_n4 == 1);
    /* with what the UPF refused before and is still needed */
    IS(rules(sess, 0), "+igmp accept 30: 239.1.1.3\n+data forward 30 QFI 1: 239.1.1.3\n+igmp deny 65534:\n3 FARs and a URR\n");
    upf_answers(sess, 0, ACCEPTED);
    end(sess);
}

/* The rule of a QoS flow in the answer to a report; then an answer without policies, which leaves the flow as it is */
static void test_qos_flow_in_the_answer_to_a_report(void)
{
    smf_sess_t *sess = pdu_session(OGS_PDU_SESSION_TYPE_IPV4);

    answer_report(sess, "{'pccRules':{'flow':{'pccRuleId':'flow','precedence':15,'refQosData':['q'],'flowInfos':[{"
            "'flowDescription':'permit out 17 from 192.0.2.1 to assigned','flowDirection':'DOWNLINK'}]}},"
            "'qosDecs':{'q':{'qosId':'q','5qi':2,'maxbrDl':'1 Mbps','maxbrUl':'1 Mbps','gbrDl':'1 Mbps','gbrUl':'1 Mbps'}}}");
    CHECK(num_of_n4 == 1);
    CHECK(smf_qos_flow_find_by_pcc_rule_id(sess, "flow") != NULL);
    answer_report(sess, "{}");
    CHECK(num_of_n4 == 0 && smf_qos_flow_find_by_pcc_rule_id(sess, "flow") != NULL);
    end(sess);
}

/* The rules from \p first to \p last, each with a channel */
static void decide_channels(smf_sess_t *sess, int first, int last)
{
    char *rules = ogs_strdup("");
    char *decision = NULL;
    int i;

    for (i = first; i <= last; i++)
        rules = ogs_mstrcatf(rules, "%s" RULE("r%d", "allow", "%d", FLOW("any", "239.1.1.%d")),
                i == first ? "" : ",", i, i, i, i);
    ogs_assert(rules);
    decision = ogs_msprintf("{'pccRules':{%s},'traffContDecs':{" ALLOW "}}", rules);
    ogs_assert(decision);
    decide(sess, decision);
    ogs_free(decision);
    ogs_free(rules);
}

static int created_pdrs(void)
{
    ogs_pfcp_session_modification_request_t *req = &n4[0].message->pfcp_session_modification_request;
    int created = 0;

    CHECK(num_of_n4 == 1);
    while (num_of_n4 && created < OGS_ARRAY_SIZE(req->create_pdr) && req->create_pdr[created].presence)
        created++;
    return created;
}

/* Channels that need more than 16 PDRs, and more rules than the PDRs of a PDU session */
static void test_more_rules_than_pdrs(void)
{
    smf_sess_t *sess = pdu_session(OGS_PDU_SESSION_TYPE_IPV4);

    decide_channels(sess, 1, 10);
    /* two for each rule, and that of the messages of other channels */
    CHECK(created_pdrs() == 21);
    CHECK(!strstr(to_pcf, "RES_LIM"));
    upf_answers(sess, 0, ACCEPTED);

    decide_channels(sess, 11, 20);
    CHECK(created_pdrs() >= 2);
    CHECK(strstr(to_pcf, "RES_LIM") && strstr(to_pcf, "\"r20\"") && !strstr(to_pcf, "\"r1\""));
    upf_answers(sess, 0, ACCEPTED);
    CHECK(num_of_n4 == 1);
    CHECK(smf_sess_has_pdrs_for_qos_flow(sess));
    end(sess);
}

static void test_upf_without_iptv(void)
{
    smf_sess_t *sess = pdu_session(OGS_PDU_SESSION_TYPE_IPV4);

    upf->up_function_features.iptv = 0;
    decide(sess, "{'pccRules':{" RULE("one", "allow", "20", FLOW("any", "239.1.1.1")) "},'traffContDecs':{" ALLOW "}}");
    CHECK(num_of_n4 == 0);
    IS(to_pcf, "{\"ruleReports\":[{\"pccRuleIds\":[\"one\"],\"ruleStatus\":\"INACTIVE\",\"failureCode\":\"NF_MAL\"}]}\n");

    /* another UPF, that has it, is the one of a new PDU session with these rules */
    mb_upf->up_function_features.iptv = 1;
    ogs_pfcp_self()->pfcp_node = mb_upf;
    smf_sess_select_upf(sess);
    CHECK(sess->pfcp_node == mb_upf);
    smf_sess_select_upf(sess);
    CHECK(sess->pfcp_node == mb_upf);
    mb_upf->up_function_features.iptv = 0;
    smf_sess_select_upf(sess);
    CHECK(sess->pfcp_node == upf);
    upf->up_function_features.iptv = 1;
    end(sess);
}

#define GBR_RULE "{'pccRules':{'one':{'pccRuleId':'one','precedence':20,'refTcData':['allow'],'refQosData':['q'],'flowInfos':[" \
    FLOW("any", "239.1.1.1") "]}},'traffContDecs':{" ALLOW "}," \
    "'qosDecs':{'q':{'qosId':'q','5qi':4,'arp':{'priorityLevel':5,'preemptCap':'NOT_PREEMPT','preemptVuln':'PREEMPTABLE'}," \
    "'gbrDl':'10 Mbps','maxbrDl':'10 Mbps','gbrUl':'1 Mbps','maxbrUl':'1 Mbps'}}}"

/* A rule with another QoS than the default one: its data goes on the QoS flow that is bound for it, while there is one */
static void test_qos_of_a_rule(void)
{
    smf_sess_t *sess = pdu_session(OGS_PDU_SESSION_TYPE_IPV4);
    smf_bearer_t *qos_flow = NULL;
    char expected[200];
    ogs_pfcp_qer_id_t qer_id = 0;

    decide(sess, GBR_RULE);
    qos_flow = smf_qos_flow_find_by_pcc_rule_id(sess, "one");
    CHECK(qos_flow != NULL && qos_flow->qfi != DEFAULT_QFI);
    /* the request of the QoS flow, and that of IPTV */
    CHECK(num_of_n4 == 2);
    snprintf(expected, sizeof(expected), "+igmp accept 20: 239.1.1.1\n+data forward 20 QFI %d: 239.1.1.1\n+igmp deny 65534:\n"
            "3 FARs and a URR\n", qos_flow ? qos_flow->qfi : 0);
    IS(rules(sess, 1), expected);
    smf_iptv_n4_answered(sess, n4[1].xact->xid, true);

    /* the QoS flow is released, and with it its QER; the QER of the next QoS flow has the same identifier */
    if (qos_flow) {
        int i;

        qer_id = qos_flow->qer->id;
        smf_bearer_remove(qos_flow);
        for (i = ogs_pool_avail(&sess->pfcp.qer_id_pool); i > 1; i--)
            ogs_pfcp_qer_remove(ogs_pfcp_qer_add(&sess->pfcp));
    }
    decide(sess, GBR_RULE);
    qos_flow = smf_qos_flow_find_by_pcc_rule_id(sess, "one");
    CHECK(qos_flow && qos_flow->qer->id == qer_id);
    CHECK(num_of_n4 == 2);
    snprintf(expected, sizeof(expected), "+data forward 20 QFI %d: 239.1.1.1\n-\n", qos_flow ? qos_flow->qfi : 0);
    IS(rules(sess, 1), expected);
    smf_iptv_n4_answered(sess, n4[1].xact->xid, true);

    /* there is no other one */
    if (qos_flow)
        smf_bearer_remove(qos_flow);
    forget_messages();
    smf_iptv_update(sess);
    IS(rules(sess, 0), "+data forward 20 QFI 1: 239.1.1.1\n-\n");
    end(sess);
}

/* The UE is in the multicast MBS session with the same SSM: the data is not delivered twice */
static void test_channel_of_an_mbs_session(void)
{
    smf_sess_t *sess = pdu_session(OGS_PDU_SESSION_TYPE_IPV4);
    smf_mbs_sess_create_result_e result;
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_assoc_t *assoc = NULL;
    ogs_ssm_t *ssm = ogs_calloc(1, sizeof(*ssm));
    ogs_tmgi_t *tmgi = ogs_calloc(1, sizeof(*tmgi));

    ogs_assert(ssm && tmgi);
    tmgi->mbs_service_id = ogs_strdup("000001");
    ssm->src_ip_addr.ipv4 = ssm->dest_ip_addr.ipv4 = 1;
    ssm->src_ip_addr.len = ssm->dest_ip_addr.len = OGS_IPV4_LEN;
    ssm->src_ip_addr.addr = inet_addr("192.0.2.1");
    ssm->dest_ip_addr.addr = inet_addr("232.1.1.1");
    mbs_sess = smf_mbs_sess_create(tmgi, false, ssm, "MULTICAST", NULL, NULL, false, &result);
    ogs_assert(mbs_sess);

    decide(sess, "{'pccRules':{" RULE("one", "allow", "20", FLOW("any", "232.1.1.1") "," FLOW("any", "232.1.1.2"))
            "},'traffContDecs':{" ALLOW "}}");
    upf_answers(sess, 0, ACCEPTED);
    CHECK(num_of_n4 == 1);
    forget_messages();
    assoc = smf_mbs_assoc_set(sess, mbs_sess);
    ogs_assert(assoc);
    smf_iptv_update(sess);
    IS(rules(sess, 0), "+data drop 0: 232.1.1.1<192.0.2.1\n");
    upf_answers(sess, 0, ACCEPTED);
    forget_messages();
    smf_mbs_assoc_leave(assoc);
    smf_iptv_update(sess);
    IS(rules(sess, 0), "-\n");
    end(sess);
}

/* The Create PDRs of an establishment after a restart of the UPF have the rules, and so does the UPF */
static void test_restoration_of_the_upf(void)
{
    smf_sess_t *sess = pdu_session(OGS_PDU_SESSION_TYPE_IPV4);
    ogs_pfcp_session_establishment_request_t *req = NULL;
    int i, num = 0;

    decide(sess, "{'pccRules':{" RULE("one", "allow", "20", FLOW("any", "239.1.1.1")) "},'traffContDecs':{" ALLOW "}}");
    CHECK(num_of_n4 == 1);
    CHECK(smf_5gc_pfcp_send_session_establishment_request(sess, NULL, OGS_PFCP_CREATE_RESTORATION_INDICATION) == OGS_OK);
    CHECK(num_of_n4 == 2);
    req = &n4[1].message->pfcp_session_establishment_request;
    for (i = 0; i < OGS_ARRAY_SIZE(req->create_pdr); i++)
        num += req->create_pdr[i].presence && (req->create_pdr[i].ip_multicast_addressing_info[0].presence ||
                req->create_pdr[i].pdi.ip_multicast_addressing_info[0].presence);
    CHECK(num == 2);
    smf_iptv_restored(sess);
    smf_iptv_update(sess);
    CHECK(num_of_n4 == 2);
    /* and the FARs, that are not created again */
    decide(sess, "{'pccRules':{" RULE("two", "allow", "30", FLOW("any", "239.1.1.3")) "}}");
    IS(rules(sess, 0), "+igmp accept 30: 239.1.1.3\n+data forward 30 QFI 1: 239.1.1.3\n");
    end(sess);
}

/* === The joins and leaves ============================================= */

static uint8_t report_from_upf(smf_sess_t *sess, uint32_t urr_id, const char *join, const char *source, const char *leave)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_session_report_request_t *req = &message->pfcp_session_report_request;
    ogs_pfcp_ip_multicast_flow_t flow;
    ogs_pfcp_ip_multicast_flow_buf_t buf[2];
    ogs_pfcp_report_type_t type;
    ogs_ip_t group_ip, source_ip;
    uint8_t cause;

    ogs_assert(message);
    memset(&type, 0, sizeof(type));
    type.usage_report = 1;
    req->report_type.presence = 1;
    req->report_type.u8 = type.value;
    req->usage_report[0].presence = 1;
    req->usage_report[0].urr_id.presence = 1;
    req->usage_report[0].urr_id.u32 = urr_id;
    memset(&group_ip, 0, sizeof(group_ip));
    group_ip.ipv4 = 1;
    group_ip.len = OGS_IPV4_LEN;
    source_ip = group_ip;
    if (join) {
        group_ip.addr = inet_addr(join);
        source_ip.addr = inet_addr(source);
        ogs_pfcp_ip_multicast_flow_set(&flow, &group_ip, &source_ip);
        flow.num_of_source = 2;
        flow.source[1] = flow.source[0];
        flow.source[1].addr.addr = inet_addr("192.0.2.200");
        req->usage_report[0].join_ip_muticast_information[0].presence = 1;
        ogs_pfcp_build_ip_multicast_flow(&req->usage_report[0].join_ip_muticast_information[0].ip_multicast_address,
                req->usage_report[0].join_ip_muticast_information[0].source_ip_address, &flow, &buf[0]);
    }
    if (leave) {
        group_ip.addr = inet_addr(leave);
        ogs_pfcp_ip_multicast_flow_set(&flow, &group_ip, NULL);
        req->usage_report[0].leave_ip_muticast_information[0].presence = 1;
        ogs_pfcp_build_ip_multicast_flow(&req->usage_report[0].leave_ip_muticast_information[0].ip_multicast_address,
                req->usage_report[0].leave_ip_muticast_information[0].source_ip_address, &flow, &buf[1]);
    }
    to_pcf[0] = 0;
    cause = smf_iptv_take_report(sess, urr_id, &req->usage_report[0]);
    ogs_free(message);
    return cause;
}

static void test_joins_and_leaves(void)
{
    smf_sess_t *sess = pdu_session(OGS_PDU_SESSION_TYPE_IPV4);
    uint32_t urr_id;

    CHECK(!report_from_upf(sess, 1, NULL, NULL, "239.1.1.1"));
    decide(sess, "{'pccRules':{" RULE("one", "allow", "20", FLOW("any", "239.1.1.1")) "},'traffContDecs':{" ALLOW "}," TRIGGERS "}");
    CHECK(num_of_n4 == 1);
    urr_id = n4[0].message->pfcp_session_modification_request.create_urr[0].urr_id.u32;
    upf_answers(sess, 0, ACCEPTED);
    CHECK(!report_from_upf(sess, urr_id + 1, NULL, NULL, "239.1.1.1"));
    IS(to_pcf, "");
    CHECK(report_from_upf(sess, urr_id, "232.1.1.1", "192.0.2.1", "239.1.1.1"));
    IS(to_pcf,
            "{\"repPolicyCtrlReqTriggers\":[\"5G_RG_LEAVE\"],\"mulAddrInfos\":[{\"ipv4MulAddr\":\"239.1.1.1\"}]}\n"
            "{\"repPolicyCtrlReqTriggers\":[\"5G_RG_JOIN\"],\"mulAddrInfos\":["
            "{\"srcIpv4Addr\":\"192.0.2.1\",\"ipv4MulAddr\":\"232.1.1.1\"},"
            "{\"srcIpv4Addr\":\"192.0.2.200\",\"ipv4MulAddr\":\"232.1.1.1\"}]}\n");

    /* only what is provisioned is reported */
    decide(sess, "{'policyCtrlReqTriggers':['5G_RG_JOIN']}");
    CHECK(report_from_upf(sess, urr_id, NULL, NULL, "239.1.1.1"));
    IS(to_pcf, "");
    /* with none, the PDRs have no URR */
    decide(sess, "{'policyCtrlReqTriggers':['PLMN_CH']}");
    IS(rules(sess, 0), "+igmp accept 20: 239.1.1.1\n-\n");
    end(sess);
}

/* The groups of the subscription go to the PCF, that may have IPTV configurations for them */
static void test_groups(void)
{
    smf_sess_t *sess = pdu_session(OGS_PDU_SESSION_TYPE_IPV4);
    ogs_sbi_request_t *request;
    cJSON *body;

    sess->internal_group_ids = OpenAPI_list_create();
    OpenAPI_list_add(sess->internal_group_ids, ogs_strdup("00000001-001-01-0a"));
    request = smf_npcf_smpolicycontrol_build_create(sess, NULL);
    ogs_assert(request);
    body = cJSON_Parse(request->http.content);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(body, "interGrpIds")) == 1);
    CHECK(strstr(request->http.content, "\"00000001-001-01-0a\"") != NULL);
    cJSON_Delete(body);
    ogs_sbi_request_free(request);
    end(sess);
}

/* Without smf.iptv nothing is offered, and a rule with Multicast Access Control is as any other */
static void test_disabled(void)
{
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *sess = pdu_session(OGS_PDU_SESSION_TYPE_IPV4);

    smf_self()->iptv.enabled = false;
    decide(sess, "{'pccRules':{" RULE("one", "allow", "20", FLOW("any", "239.1.1.1")) "},'traffContDecs':{" ALLOW "}," TRIGGERS "}");
    CHECK(num_of_n4 == 0 && !sess->iptv);
    end(sess);
    smf_ue = smf_ue_add_by_supi("imsi-001011234567801");
    sess = smf_sess_add_by_psi(smf_ue, 5);
    CHECK(!OGS_SBI_FEATURES_IS_SET(sess->smpolicycontrol_features, OGS_SBI_NPCF_SMPOLICYCONTROL_WWC));
    smf_self()->iptv.enabled = true;
    end(sess);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }
    server_actions.send_response = send_response;
    server.actions = &server_actions;
    stream.common.server = &server;
    stream.common.id = OGS_MIN_POOL_ID;

    test_rules_of_a_decision();
    test_ipv4_only();
    test_memory();
    test_crossing_and_refusal();
    test_decision_in_the_answer_to_a_report();
    test_qos_flow_in_the_answer_to_a_report();
    test_more_rules_than_pdrs();
    test_upf_without_iptv();
    test_qos_of_a_rule();
    test_channel_of_an_mbs_session();
    test_restoration_of_the_upf();
    test_joins_and_leaves();
    test_groups();
    test_disabled();

    printf("smf-iptv: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
