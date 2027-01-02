/*
 * Unit test of the IPTV service of the SMF (src/smf/iptv.c): the N4 rules that the PFCP Session Establishment Request of a PDU session
 * used for IPTV has to control the UL IGMP and MLD traffic and the DL IP multicast traffic (TS 29.244 V19.6.0 clause 5.25), and the
 * Multicast Access Control PCC rules of the PCF (TS 29.512 V19.7.0 clause C.3.6.1) that decide them.
 * Cases of board 84: 0ad8ad2f192d, 14ad51d90ec2, 233cac89e686, 463bc2eb141f, e9a2c962af18, fd4cec29effe, 446c27eba50e, b30fa9fda00b,
 * 8c8b272a09da and 03d90dbb67f7. Runs on its own with `meson test smf-iptv`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "metrics.h"
#include "n4-build.h"
#include "npcf-build.h"
#include "npcf-handler.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_STR(got, expected) do { \
    checks++; \
    if (strcmp((got), (expected)) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: got [%s], expected [%s]\n", __FILE__, __LINE__, (got), (expected)); \
    } \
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
    "    dnn: iptv\n";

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
    if (ogs_pfcp_ue_pool_generate() != OGS_OK) return OGS_ERROR;

    {
        ogs_socknode_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_list);
        if (!node) return OGS_ERROR;
        ogs_pfcp_self()->pfcp_addr = node->addr;
    }
    return OGS_OK;
}

static ogs_pfcp_node_t upf_node;
static int ue_counter;

/* A PDU session of a UE with an IPv4 and an IPv6 address and the default QoS flow, as the SMF has it before the N4 establishment */
static smf_sess_t *make_session(const char *dnn, bool iptv_feature, bool adpdp_feature)
{
    char supi[32];
    smf_ue_t *ue = NULL;
    smf_sess_t *sess = NULL;
    smf_bearer_t *qos_flow = NULL;

    snprintf(supi, sizeof(supi), "imsi-00101%010d", ++ue_counter);
    ue = smf_ue_add_by_supi(supi);
    ogs_assert(ue);
    sess = smf_sess_add_by_psi(ue, 5);
    ogs_assert(sess);
    sess->session.name = ogs_strdup(dnn);
    sess->session.session_type = OGS_PDU_SESSION_TYPE_IPV4V6;
    ogs_assert(smf_sess_set_ue_ip(sess) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    sess->s_nssai.sst = 1;

    memset(&upf_node, 0, sizeof(upf_node));
    upf_node.up_function_features.iptv = iptv_feature;
    upf_node.up_function_features.adpdp = adpdp_feature;
    upf_node.up_function_features.ftup = 1;
    sess->pfcp_node = &upf_node;

    /* the default QoS flow with the UL PDR that has the N3 tunnel the UPF chooses */
    qos_flow = smf_qos_flow_add(sess);
    ogs_assert(qos_flow);
    qos_flow->ul_pdr->f_teid.ipv4 = 1;
    qos_flow->ul_pdr->f_teid.ipv6 = 1;
    qos_flow->ul_pdr->f_teid.ch = 1;
    qos_flow->ul_pdr->f_teid.chid = 1;
    qos_flow->ul_pdr->f_teid.choose_id = OGS_PFCP_DEFAULT_CHOOSE_ID;
    qos_flow->ul_pdr->f_teid_len = 2;
    qos_flow->dl_far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;
    return sess;
}

static ogs_pfcp_message_t *build_request(smf_sess_t *sess, ogs_pkbuf_t **pkbuf_out)
{
    ogs_pfcp_xact_t xact;
    ogs_pfcp_header_t h;
    ogs_pkbuf_t *pkbuf = NULL;

    memset(&xact, 0, sizeof(xact));
    pkbuf = smf_n4_build_session_establishment_request(OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE, sess, &xact);
    if (!pkbuf)
        return NULL;
    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.seid_presence = 1;
    h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
    h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
    *pkbuf_out = pkbuf;
    return ogs_pfcp_parse_msg(pkbuf);
}

/* An IP Multicast Addressing Info IE as text: the group or the range, "any", and the source of the flow */
static void describe(const ogs_pfcp_tlv_ip_multicast_addressing_info_within_pfcp_session_establishment_request_t *info, char *text, size_t size)
{
    ogs_pfcp_decoded_ip_multicast_address_t group;
    ogs_pfcp_decoded_source_ip_address_t source;
    char a[INET6_ADDRSTRLEN], b[INET6_ADDRSTRLEN];
    int family;

    text[0] = '\0';
    if (!info->presence || !info->ip_multicast_address.presence) {
        snprintf(text, size, "none");
        return;
    }
    if (ogs_pfcp_parse_ip_multicast_address(&group, &info->ip_multicast_address) < 0) {
        snprintf(text, size, "not valid");
        return;
    }
    if (group.any) {
        snprintf(text, size, "any");
        return;
    }
    family = group.start.ipv6 ? AF_INET6 : AF_INET;
    inet_ntop(family, family == AF_INET6 ? (void *)group.start.addr6 : (void *)&group.start.addr, a, sizeof(a));
    if (group.range) {
        inet_ntop(family, family == AF_INET6 ? (void *)group.end.addr6 : (void *)&group.end.addr, b, sizeof(b));
        snprintf(text, size, "%s-%s", a, b);
    } else {
        snprintf(text, size, "%s", a);
    }
    if (info->source_ip_address[0].presence &&
            ogs_pfcp_parse_source_ip_address(&source, &info->source_ip_address[0]) > 0) {
        family = source.addr.ipv6 ? AF_INET6 : AF_INET;
        inet_ntop(family, family == AF_INET6 ? (void *)source.addr.addr6 : (void *)&source.addr.addr, b, sizeof(b));
        snprintf(text + strlen(text), size - strlen(text), " from %s", b);
    }
}

static const ogs_pfcp_tlv_create_far_t *far_of(const ogs_pfcp_session_establishment_request_t *req, uint32_t id)
{
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(req->create_far) && req->create_far[i].presence; i++)
        if (req->create_far[i].far_id.u32 == id)
            return &req->create_far[i];
    return NULL;
}

/* The PDRs of the request that are for the IGMP or the MLD messages (source interface Access with an IPMA or IPMD FAR): in the order of the request */
typedef struct pdr_view_s {
    const ogs_pfcp_tlv_create_pdr_t *pdr;
    uint16_t action;
} pdr_view_t;

static int control_pdrs(const ogs_pfcp_session_establishment_request_t *req, pdr_view_t *views, int max)
{
    int i, n = 0;

    for (i = 0; i < OGS_ARRAY_SIZE(req->create_pdr) && req->create_pdr[i].presence && n < max; i++) {
        const ogs_pfcp_tlv_create_pdr_t *pdr = &req->create_pdr[i];
        const ogs_pfcp_tlv_create_far_t *far = pdr->far_id.presence ? far_of(req, pdr->far_id.u32) : NULL;

        if (!far || !(far->apply_action.u16 & (OGS_PFCP_APPLY_ACTION_IPMA | OGS_PFCP_APPLY_ACTION_IPMD)))
            continue;
        views[n].pdr = pdr;
        views[n].action = far->apply_action.u16 & (OGS_PFCP_APPLY_ACTION_IPMA | OGS_PFCP_APPLY_ACTION_IPMD);
        n++;
    }
    return n;
}

static bool has_sdf_protocol_2(const ogs_pfcp_tlv_create_pdr_t *pdr)
{
    const char text[] = "permit out 2 from any to any";
    int i, k;

    for (i = 0; i < OGS_ARRAY_SIZE(pdr->pdi.sdf_filter) && pdr->pdi.sdf_filter[i].presence; i++) {
        const uint8_t *d = pdr->pdi.sdf_filter[i].data;
        int len = pdr->pdi.sdf_filter[i].len;

        for (k = 0; k + (int)sizeof(text) - 1 <= len; k++)
            if (memcmp(d + k, text, sizeof(text) - 1) == 0)
                return true;
    }
    return false;
}

static bool predefined_is(const ogs_pfcp_tlv_create_pdr_t *pdr, const char *name)
{
    return pdr->activate_predefined_rules[0].presence &&
        pdr->activate_predefined_rules[0].len == strlen(name) &&
        memcmp(pdr->activate_predefined_rules[0].data, name, strlen(name)) == 0;
}

static void infos_of(const ogs_pfcp_tlv_create_pdr_t *pdr, bool in_pdi, char *text, size_t size)
{
    int i;
    char one[160];
    const ogs_pfcp_tlv_ip_multicast_addressing_info_within_pfcp_session_establishment_request_t *infos =
        in_pdi ? pdr->pdi.ip_multicast_addressing_info : pdr->ip_multicast_addressing_info;

    text[0] = '\0';
    for (i = 0; i < 8 && infos[i].presence; i++) {
        describe(&infos[i], one, sizeof(one));
        snprintf(text + strlen(text), size - strlen(text), "%s%s", i ? "; " : "", one);
    }
}

#define GROUPS_ALLOWED_1 "permit out ip from any to 232.9.0.0/16"
#define GROUPS_ALLOWED_2 "permit out ip from 10.0.0.1 to 233.1.1.1"
#define GROUPS_ALLOWED_3 "permit out ip from any to ff3e::/32"
#define GROUPS_DENIED_1  "permit out ip from any to 232.9.9.0/24"

static void allow_and_deny(smf_sess_t *sess)
{
    char *allowed[] = { (char *)GROUPS_ALLOWED_1, (char *)GROUPS_ALLOWED_2, (char *)GROUPS_ALLOWED_3 };
    char *denied[] = { (char *)GROUPS_DENIED_1 };

    smf_iptv_access_rule_set(sess, "mc-allow", true, allowed, 3);
    smf_iptv_access_rule_set(sess, "mc-deny", false, denied, 1);
}

/*
 * TS 29.244 V19.6.0 clause 5.25: “- with a PDI containing an SDF filter with a Flow Description identifying packets with IP Protocol number of 2, or with a pre-defined PDR matching the same, for IGMP traffic;”
 * TS 29.244 V19.6.0 clause 5.25: “- with a pre-defined PDR matching traffic with IPv6 Next Header type value 58 and ICMP Field Type value 131 or 143, for MLD traffic.”
 * TS 29.244 V19.6.0 clause 5.25: “an associated FAR containing the Apply Action IE with the IPMA (IP Multicast Accept) or the IPMD (IP Multicast Deny) flag set in order to request the UPF to accept or deny the UE requests to join the corresponding IP multicast group(s);”
 * TS 29.244 V19.6.0 clause 5.25: “this PDR may also contain IP Multicast Addressing Info IE(s) identifying (ranges of) IP multicast group(s); if no IP Multicast Addressing Info IE is included, the PDR is meant to match any IP multicast group.”
 * Cases 8c8b272a09da, e9a2c962af18, 14ad51d90ec2, 233cac89e686 and b30fa9fda00b: the UL rules for the groups that the PCF allows and denies.
 */
static void test_9c4c595754a8_92c1bbc3ca9f_uplink_rules(void)
{
    smf_sess_t *sess = make_session("iptv", true, true);
    smf_bearer_t *qos_flow = smf_default_bearer_in_sess(sess);
    ogs_pfcp_message_t *message = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    pdr_view_t v[8];
    char text[512];
    int n;

    allow_and_deny(sess);
    CHECK(smf_iptv_provision(sess, qos_flow) == true);

    message = build_request(sess, &pkbuf);
    CHECK(message != NULL);
    if (message) {
        const ogs_pfcp_session_establishment_request_t *req = &message->pfcp_session_establishment_request;

        n = control_pdrs(req, v, 8);
        CHECK(n == 5);
        if (n == 5) {
            /* IGMP: the groups denied, the groups allowed, any other group; each of the PDRs has the SDF filter of protocol 2 */
            CHECK(v[0].action == OGS_PFCP_APPLY_ACTION_IPMD && has_sdf_protocol_2(v[0].pdr));
            infos_of(v[0].pdr, false, text, sizeof(text));
            CHECK_STR(text, "232.9.9.0-232.9.9.255");
            CHECK(v[1].action == OGS_PFCP_APPLY_ACTION_IPMA && has_sdf_protocol_2(v[1].pdr));
            infos_of(v[1].pdr, false, text, sizeof(text));
            CHECK_STR(text, "232.9.0.0-232.9.255.255; 233.1.1.1 from 10.0.0.1");
            CHECK(v[2].action == OGS_PFCP_APPLY_ACTION_IPMD && has_sdf_protocol_2(v[2].pdr));
            infos_of(v[2].pdr, false, text, sizeof(text));
            CHECK_STR(text, "");
            CHECK(v[0].pdr->precedence.u32 < v[1].pdr->precedence.u32 && v[1].pdr->precedence.u32 < v[2].pdr->precedence.u32);

            /* MLD: the pre-defined PDR of MLD, no SDF filter; the groups allowed, any other group */
            CHECK(v[3].action == OGS_PFCP_APPLY_ACTION_IPMA && predefined_is(v[3].pdr, "mld") && !has_sdf_protocol_2(v[3].pdr));
            infos_of(v[3].pdr, false, text, sizeof(text));
            CHECK_STR(text, "ff3e::-ff3e:0:ffff:ffff:ffff:ffff:ffff:ffff");
            CHECK(v[4].action == OGS_PFCP_APPLY_ACTION_IPMD && predefined_is(v[4].pdr, "mld"));
            infos_of(v[4].pdr, false, text, sizeof(text));
            CHECK_STR(text, "");

            /* the PDRs take the N3 tunnel of the default QoS flow: the same UPF-chosen F-TEID, in the uplink direction */
            CHECK(v[0].pdr->pdi.source_interface.u8 == OGS_PFCP_INTERFACE_ACCESS);
            CHECK(v[0].pdr->pdi.local_f_teid.presence);
            CHECK(v[0].pdr->outer_header_removal.presence);
        }
        ogs_pfcp_message_free(message);
    }
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);

    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));
}

/*
 * TS 29.244 V19.6.0 clause 5.25: “- for the control of DL IP multicast traffic - a PDR including IP Multicast Addressing Info IE(s), identifying (ranges of) IP multicast addresses (DL IP multicast flows) or indicating any IP multicast address by the A (Any) flag set to "1";”
 * TS 29.244 V19.6.0 clause 5.25: “an associated FAR containing the Apply Action IE set to forward or buffer the packets, and in the former case with the Outer Header Creation IE set to add the remote N3 or N9 GTP-U tunnel IP address and TEID related with the PDU session;”
 * TS 29.244 V19.6.0 clause 5.25: “optionally an associated QER indicating the QoS to use for the PDU session for the IP Multicast traffic that has been replicated.”
 * Cases 0ad8ad2f192d, 463bc2eb141f, fd4cec29effe and 446c27eba50e: the DL rules of the flows that the PCF allows, and any flow when the configuration allows.
 */
static void test_9c4c595754a8_downlink_rules(void)
{
    smf_sess_t *sess = make_session("iptv", true, true);
    smf_bearer_t *qos_flow = smf_default_bearer_in_sess(sess);
    ogs_pfcp_message_t *message = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    char text[512];

    allow_and_deny(sess);
    CHECK(smf_iptv_provision(sess, qos_flow) == true);

    message = build_request(sess, &pkbuf);
    CHECK(message != NULL);
    if (message) {
        const ogs_pfcp_session_establishment_request_t *req = &message->pfcp_session_establishment_request;
        const ogs_pfcp_tlv_create_pdr_t *dl = NULL;
        int i, num_of_dl_multicast = 0;

        for (i = 0; i < OGS_ARRAY_SIZE(req->create_pdr) && req->create_pdr[i].presence; i++) {
            const ogs_pfcp_tlv_create_pdr_t *pdr = &req->create_pdr[i];

            if (pdr->pdi.source_interface.u8 == OGS_PFCP_INTERFACE_CORE && pdr->pdi.ip_multicast_addressing_info[0].presence) {
                dl = pdr;
                num_of_dl_multicast++;
            }
        }
        CHECK(num_of_dl_multicast == 1);
        if (dl) {
            infos_of(dl, true, text, sizeof(text));
            CHECK_STR(text, "232.9.0.0-232.9.255.255; 233.1.1.1 from 10.0.0.1; ff3e::-ff3e:0:ffff:ffff:ffff:ffff:ffff:ffff");
            /* the FAR and the QER of the default QoS flow: the forwarding to the N3 tunnel and the QoS of the flow */
            CHECK(dl->far_id.presence && dl->far_id.u32 == qos_flow->dl_far->id);
            CHECK(dl->qer_id[0].presence && dl->qer_id[0].u32 == qos_flow->qer->id);
        }
        ogs_pfcp_message_free(message);
    }
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));

    /* without a rule of the PCF no group is allowed, so no DL PDR: the groups are denied, whatever the configuration (the key default_access that allowed any is gone) */
    sess = make_session("iptv", true, true);
    qos_flow = smf_default_bearer_in_sess(sess);
    CHECK(smf_iptv_provision(sess, qos_flow) == true);
    message = build_request(sess, &pkbuf);
    CHECK(message != NULL);
    if (message) {
        const ogs_pfcp_session_establishment_request_t *req = &message->pfcp_session_establishment_request;
        pdr_view_t v[8];
        int i, n = control_pdrs(req, v, 8), num_of_dl_multicast = 0;

        CHECK(n == 2);      /* the groups denied by default: one PDR for IGMP and one for MLD, each of IPMD with no group */
        for (i = 0; i < n; i++)
            CHECK(v[i].action == OGS_PFCP_APPLY_ACTION_IPMD);
        for (i = 0; i < OGS_ARRAY_SIZE(req->create_pdr) && req->create_pdr[i].presence; i++)
            if (req->create_pdr[i].pdi.ip_multicast_addressing_info[0].presence)
                num_of_dl_multicast++;
        CHECK(num_of_dl_multicast == 0);
        ogs_pfcp_message_free(message);
    }
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));
}

/*
 * TS 29.244 V19.6.0 clause 5.25: “Additionally, the SMF may provision a URR, associated with the UL PDR controlling the IGMP or MLD traffic, with a Reporting trigger set to "IP multicast join/leave" to request the UPF to report to the SMF when it adds or remove the PDU session to/from the DL replication tree associated with an IP Multicast flow.”
 * Case 03d90dbb67f7.
 */
static void test_join_leave_urr(void)
{
    smf_sess_t *sess = make_session("iptv", true, true);
    smf_bearer_t *qos_flow = smf_default_bearer_in_sess(sess);
    ogs_pfcp_message_t *message = NULL;
    ogs_pkbuf_t *pkbuf = NULL;

    allow_and_deny(sess);
    CHECK(smf_iptv_provision(sess, qos_flow) == true);
    message = build_request(sess, &pkbuf);
    CHECK(message != NULL);
    if (message) {
        const ogs_pfcp_session_establishment_request_t *req = &message->pfcp_session_establishment_request;
        pdr_view_t v[8];
        int i, n = control_pdrs(req, v, 8), num_of_urr = 0;
        uint32_t urr_id = 0;

        for (i = 0; i < OGS_ARRAY_SIZE(req->create_urr) && req->create_urr[i].presence; i++) {
            /* octet 6 of the Reporting Triggers, bit 7: IPMJL */
            if (req->create_urr[i].reporting_triggers.presence && ((req->create_urr[i].reporting_triggers.u24 >> 8) & 0x40)) {
                num_of_urr++;
                urr_id = req->create_urr[i].urr_id.u32;
            }
        }
        CHECK(num_of_urr == 1);
        CHECK(n == 5);
        for (i = 0; i < n; i++)
            CHECK(v[i].pdr->urr_id[0].presence && v[i].pdr->urr_id[0].u32 == urr_id);
        ogs_pfcp_message_free(message);
    }
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));

    /* the report is a choice of the configuration: with join_leave_report off no PDR has the URR */
    smf_iptv_config()->join_leave_report = false;
    sess = make_session("iptv", true, true);
    qos_flow = smf_default_bearer_in_sess(sess);
    CHECK(smf_iptv_provision(sess, qos_flow) == true);
    message = build_request(sess, &pkbuf);
    CHECK(message != NULL);
    if (message) {
        const ogs_pfcp_session_establishment_request_t *req = &message->pfcp_session_establishment_request;
        pdr_view_t v[8];
        int i, n = control_pdrs(req, v, 8);

        CHECK(n == 2);
        for (i = 0; i < n; i++)
            CHECK(!v[i].pdr->urr_id[0].presence);
        ogs_pfcp_message_free(message);
    }
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));
    smf_iptv_config()->join_leave_report = true;
}

/*
 * TS 29.244 V19.6.0 clause 5.25: “Support of IPTV service is optional for the SMF and UPF. The following requirements shall apply for IPTV service if the UPF supports the IPTV feature (see clause 8.2.25).”
 * The rules are for the PDU session of the IPTV DNN, at a UPF that has the IPTV feature.
 */
static void test_session_used_for_iptv(void)
{
    smf_sess_t *sess = make_session("internet", true, true);
    smf_bearer_t *qos_flow = smf_default_bearer_in_sess(sess);

    CHECK(smf_iptv_provision(sess, qos_flow) == false);
    CHECK(sess->iptv.num_of_pdr == 0);
    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));

    sess = make_session("iptv", false, true);
    qos_flow = smf_default_bearer_in_sess(sess);
    CHECK(smf_iptv_provision(sess, qos_flow) == false);
    CHECK(sess->iptv.num_of_pdr == 0);
    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));

    /* a UPF without the pre-defined PDRs (ADPDP) cannot activate the one of MLD: the IGMP rules only */
    sess = make_session("IPTV", true, false);
    qos_flow = smf_default_bearer_in_sess(sess);
    allow_and_deny(sess);
    CHECK(smf_iptv_provision(sess, qos_flow) == true);
    CHECK(sess->iptv.num_of_pdr == 4);      /* three for IGMP and the DL PDR */
    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));
}

/*
 * TS 29.512 V19.7.0 clause C.3.6.1: “for the multicast channel(s) which is allowed indicated in the Multicast Access Control information, the PCF shall include the corresponding multicast address(es) within the "flowInfos" attribute of the PCC rule and include the "mulAccCtrl" attribute set to "ALLOWED" within a Traffic Control Data instance which the PCC rule refers to.”
 * The PCC rules of a decision of the PCF: the SMF reads the multicast access control from them, as for a rule of the QoS it reads the QoS data.
 */
static void test_pcc_rules_of_the_pcf(void)
{
    static const char *decision =
        "{\"pccRules\":{"
        "\"mc1\":{\"pccRuleId\":\"mc1\",\"flowInfos\":[{\"flowDescription\":\"permit out ip from any to 232.9.0.0/16\"},"
        "{\"flowDescription\":\"permit out ip from any to ff3e::/32\"}],\"refTcData\":[\"tc-allow\"],\"precedence\":10},"
        "\"mc2\":{\"pccRuleId\":\"mc2\",\"flowInfos\":[{\"flowDescription\":\"permit out ip from any to 232.9.9.0/24\"}],"
        "\"refTcData\":[\"tc-deny\"],\"precedence\":10},"
        "\"mc3\":{\"pccRuleId\":\"mc3\",\"flowInfos\":[{\"flowDescription\":\"permit out ip from any to 233.5.5.5\"}],"
        "\"refTcData\":[\"tc-none\"],\"precedence\":10},"
        "\"qos1\":{\"pccRuleId\":\"qos1\",\"flowInfos\":[{\"flowDescription\":\"permit out ip from any to assigned\"}],"
        "\"refQosData\":[\"q1\"],\"refTcData\":[\"tc-qos\"],\"precedence\":10}},"
        "\"traffContDecs\":{"
        "\"tc-allow\":{\"tcId\":\"tc-allow\",\"mulAccCtrl\":\"ALLOWED\"},"
        "\"tc-deny\":{\"tcId\":\"tc-deny\",\"mulAccCtrl\":\"NOT_ALLOWED\"},"
        "\"tc-none\":{\"tcId\":\"tc-none\"},"
        "\"tc-qos\":{\"tcId\":\"tc-qos\",\"flowStatus\":\"ENABLED\"}}}";
    smf_sess_t *sess = make_session("iptv", true, true);
    cJSON *json = cJSON_Parse(decision);
    OpenAPI_sm_policy_decision_t *SmPolicyDecision = NULL;
    OpenAPI_lnode_t *node = NULL;
    int i, num_of_multicast = 0;

    CHECK(json != NULL);
    SmPolicyDecision = json ? OpenAPI_sm_policy_decision_parseFromJSON(json) : NULL;
    CHECK(SmPolicyDecision != NULL);
    if (SmPolicyDecision) {
        OpenAPI_list_for_each(SmPolicyDecision->pcc_rules, node) {
            OpenAPI_map_t *map = node->data;
            OpenAPI_pcc_rule_t *rule = map ? map->value : NULL;
            bool is_multicast = rule && smf_iptv_pcc_rule(sess, SmPolicyDecision, rule);

            if (is_multicast)
                num_of_multicast++;
            /* a rule of QoS (refQosData and the gate of flowStatus) is not one of the multicast access control */
            CHECK(is_multicast == (strcmp(map->key, "qos1") != 0));
        }
        CHECK(num_of_multicast == 3);
        CHECK(sess->iptv.num_of_rule == 3);
        for (i = 0; i < sess->iptv.num_of_rule; i++) {
            const smf_iptv_access_rule_t *rule = &sess->iptv.rule[i];

            if (!strcmp(rule->id, "mc1")) {
                CHECK(rule->allowed && rule->num_of_flow == 2);
            } else if (!strcmp(rule->id, "mc2")) {
                CHECK(!rule->allowed && rule->num_of_flow == 1);
            } else if (!strcmp(rule->id, "mc3")) {
                /* mulAccCtrl not present and not supplied before: "NOT_ALLOWED" */
                CHECK(!rule->allowed && rule->num_of_flow == 1);
            } else {
                CHECK(0);
            }
        }
        OpenAPI_sm_policy_decision_free(SmPolicyDecision);
    }
    if (json)
        cJSON_Delete(json);

    /* a rule with a null value in a later decision is a rule that is removed */
    smf_iptv_access_rule_remove(sess, "mc2");
    CHECK(sess->iptv.num_of_rule == 2);
    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));
}

/* A change of the rules of the PCF replaces the N4 rules: the new ones have IDs of their own, the old ones go when the UPF has answered */
static void test_replacement_of_the_rules(void)
{
    smf_sess_t *sess = make_session("iptv", true, true);
    smf_bearer_t *qos_flow = smf_default_bearer_in_sess(sess);
    char *allowed[] = { (char *)GROUPS_ALLOWED_1 };
    uint16_t first_id;
    int i, num_of_pdr_before;

    smf_iptv_access_rule_set(sess, "mc-allow", true, allowed, 1);
    CHECK(smf_iptv_provision(sess, qos_flow) == true);
    num_of_pdr_before = sess->iptv.num_of_pdr;
    first_id = sess->iptv.pdr[0]->id;
    CHECK(num_of_pdr_before == 4);      /* IGMP: the group allowed and any other; MLD: any other (no group of its version); the DL PDR */

    smf_iptv_access_rule_set(sess, "mc-allow2", true, allowed, 1);
    CHECK(sess->iptv.rules_changed);
    CHECK(smf_iptv_provision(sess, qos_flow) == true);
    CHECK(!sess->iptv.rules_changed);
    CHECK(sess->iptv.num_of_old_pdr == num_of_pdr_before);
    for (i = 0; i < sess->iptv.num_of_pdr; i++)
        CHECK(sess->iptv.pdr[i]->id != first_id);

    /* the UPF refused: the rules of before are the rules, the change is still to be sent */
    smf_iptv_rollback(sess);
    CHECK(sess->iptv.num_of_pdr == num_of_pdr_before && sess->iptv.pdr[0]->id == first_id);
    CHECK(sess->iptv.num_of_old_pdr == 0 && sess->iptv.rules_changed);

    CHECK(smf_iptv_provision(sess, qos_flow) == true);
    smf_iptv_commit(sess);
    CHECK(sess->iptv.num_of_old_pdr == 0);
    smf_iptv_remove(sess);
    CHECK(sess->iptv.num_of_pdr == 0 && sess->iptv.num_of_far == 0 && sess->iptv.urr == NULL);
    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));
}

/*
 * TS 29.244 V19.6.0 clause 5.25: “Additionally, the SMF may provision a URR, associated with the UL PDR controlling the IGMP or MLD traffic, with a Reporting trigger set to "IP multicast join/leave" to request the UPF to report to the SMF when it adds or remove the PDU session to/from the DL replication tree associated with an IP Multicast flow.”
 * The Multicast Access Control rules of the PCF that change while the PDU session is up: a PFCP Session Modification Request removes
 * the PDRs, the FARs and the URR that the UPF has and creates the new ones, with IDs that are not those of the old rules.
 */
static void test_modification_request(void)
{
    smf_sess_t *sess = make_session("iptv", true, true);
    smf_bearer_t *qos_flow = smf_default_bearer_in_sess(sess);
    char *allowed[] = { (char *)GROUPS_ALLOWED_1 };
    char *denied[] = { (char *)GROUPS_DENIED_1 };
    ogs_pfcp_xact_t xact;
    ogs_pfcp_header_t h;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_pfcp_message_t *message = NULL;
    int i, j, num_of_old_pdr, num_of_old_far, num_of_pdr, num_of_far;
    uint32_t old_pdr_id[SMF_IPTV_MAX_PDR];

    smf_iptv_access_rule_set(sess, "mc-allow", true, allowed, 1);
    CHECK(smf_iptv_provision(sess, qos_flow) == true);
    num_of_old_pdr = sess->iptv.num_of_pdr;
    num_of_old_far = sess->iptv.num_of_far;
    for (i = 0; i < num_of_old_pdr; i++)
        old_pdr_id[i] = sess->iptv.pdr[i]->id;

    smf_iptv_access_rule_set(sess, "mc-deny", false, denied, 1);
    CHECK(smf_iptv_provision(sess, qos_flow) == true);
    num_of_pdr = sess->iptv.num_of_pdr;
    num_of_far = sess->iptv.num_of_far;

    memset(&xact, 0, sizeof(xact));
    pkbuf = smf_n4_build_iptv_request(OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE, sess, &xact);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        memset(&h, 0, sizeof(h));
        h.version = 1;
        h.seid_presence = 1;
        h.type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
        h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
        ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
        memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
        message = ogs_pfcp_parse_msg(pkbuf);
    }
    CHECK(message != NULL);
    if (message) {
        const ogs_pfcp_session_modification_request_t *req = &message->pfcp_session_modification_request;
        int removed = 0, created = 0, removed_far = 0, created_far = 0;

        for (i = 0; i < OGS_ARRAY_SIZE(req->remove_pdr) && req->remove_pdr[i].presence; i++)
            removed++;
        for (i = 0; i < OGS_ARRAY_SIZE(req->create_pdr) && req->create_pdr[i].presence; i++)
            created++;
        for (i = 0; i < OGS_ARRAY_SIZE(req->remove_far) && req->remove_far[i].presence; i++)
            removed_far++;
        for (i = 0; i < OGS_ARRAY_SIZE(req->create_far) && req->create_far[i].presence; i++)
            created_far++;
        CHECK(removed == num_of_old_pdr);
        CHECK(created == num_of_pdr);
        CHECK(removed_far == num_of_old_far);
        CHECK(created_far == num_of_far);
        CHECK(req->remove_urr[0].presence && req->create_urr[0].presence);
        CHECK(req->remove_urr[0].urr_id.u32 != req->create_urr[0].urr_id.u32);

        for (i = 0; i < removed && i < num_of_old_pdr; i++)
            CHECK(req->remove_pdr[i].pdr_id.u16 == old_pdr_id[i]);
        for (i = 0; i < created; i++)
            for (j = 0; j < num_of_old_pdr; j++)
                CHECK(req->create_pdr[i].pdr_id.u16 != old_pdr_id[j]);
        ogs_pfcp_message_free(message);
    }
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);

    smf_iptv_commit(sess);
    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));
}

/* The Join and Leave IP Multicast Information IEs of a usage report, in the wire form of clauses 8.2.137 and 8.2.138 */
static const uint8_t wire_group_232_1_2_3[] = { 0x02, 232, 1, 2, 3 };
static const uint8_t wire_group_239_9_9_9[] = { 0x02, 239, 9, 9, 9 };
static const uint8_t wire_group_ff3e_1234[] = { 0x01, 0xff, 0x3e, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x12, 0x34 };
static const uint8_t wire_source_10_0_0_1[] = { 0x02, 10, 0, 0, 1 };
static const uint8_t wire_source_10_0_0_2[] = { 0x02, 10, 0, 0, 2 };

static void set_octet(ogs_tlv_octet_t *octet, const uint8_t *data, size_t len)
{
    octet->presence = 1;
    octet->data = (void *)data;
    octet->len = len;
}

static OpenAPI_sm_policy_decision_t *decision_of(const char *json_text)
{
    cJSON *json = cJSON_Parse(json_text);
    OpenAPI_sm_policy_decision_t *decision = json ? OpenAPI_sm_policy_decision_parseFromJSON(json) : NULL;

    if (json)
        cJSON_Delete(json);
    return decision;
}

/*
 * TS 29.512 V19.7.0 clause C.3.4.2: “If the "WWC" feature is supported and "5G_RG_JOIN" and/or "5G_RG_LEAVE" are provisioned and when the SMF detects a 5G-RG has joined or left to an IP Multicast Group, the SMF shall send an HTTP POST message as defined in clause 4.2.4.2 and include the "5G_RG_JOIN" or "5G_RG_LEAVE" within the "repPolicyCtrlReqTriggers" attribute respectively and the received one or more IP multicast addressing information within the "mulAddrInfos" attribute.”
 * TS 29.512 V19.7.0 clause C.3.4.2: “Within each IpMulticastAddressInfo data structure, the SMF shall include the destination IPv4 multicast address of the DL multicast flow within the "ipv4MulAddr" attribute and the source IPv4 address of the DL multicast flow within the "srcIpv4Addr" attribute if available or the destination IPv6 multicast address of the DL multicast flow within the "ipv6MulAddr" attribute and the source IPv6 address of the DL multicast flow within the "srcIpv6Addr" attribute if available.”
 * TS 29.512 V19.7.0 clause 4.2.6.4: “In order to update the policy control request trigger, the PCF shall provide the new complete list of applicable policy control request triggers by including one or several policy control request trigger(s) within the "policyCtrlReqTriggers" attribute within the SmPolicyDecision data structure.”
 * Cases a0c9e2717ca2 and 175a70a39715 (the SMF side; 27cfc18daacb and 20e596a742e0 are the same text for the NF service consumer).
 */
static void test_join_and_leave_reports_to_the_pcf(void)
{
    smf_sess_t *sess = make_session("iptv", true, true);
    OpenAPI_sm_policy_decision_t *decision = NULL;
    ogs_pfcp_tlv_usage_report_session_report_request_t report;
    OpenAPI_list_t *flows = NULL;
    OpenAPI_lnode_t *node = NULL;
    OpenAPI_ip_multicast_address_info_t *info = NULL;
    smf_npcf_smpolicycontrol_ip_multicast_report_t *update = NULL;
    ogs_sbi_request_t *request = NULL;
    cJSON *body = NULL, *list = NULL, *item = NULL;
    int n;

    /* the triggers that the PCF provisions: a new list replaces the one before, a decision without the attribute leaves it */
    decision = decision_of("{\"policyCtrlReqTriggers\":[\"5G_RG_JOIN\"]}");
    CHECK(decision != NULL);
    if (decision) {
        smf_iptv_policy_triggers(sess, decision);
        CHECK(sess->iptv.rg_join_trigger && !sess->iptv.rg_leave_trigger);
        OpenAPI_sm_policy_decision_free(decision);
    }
    decision = decision_of("{\"sessRules\":{}}");
    CHECK(decision != NULL);
    if (decision) {
        smf_iptv_policy_triggers(sess, decision);
        CHECK(sess->iptv.rg_join_trigger && !sess->iptv.rg_leave_trigger);
        OpenAPI_sm_policy_decision_free(decision);
    }
    decision = decision_of("{\"policyCtrlReqTriggers\":[\"5G_RG_LEAVE\",\"RE_TIMEOUT\"]}");
    CHECK(decision != NULL);
    if (decision) {
        smf_iptv_policy_triggers(sess, decision);
        CHECK(!sess->iptv.rg_join_trigger && sess->iptv.rg_leave_trigger);
        OpenAPI_sm_policy_decision_free(decision);
    }

    /* a usage report with two flows joined (one group with two sources, one with none) and one flow left */
    memset(&report, 0, sizeof(report));
    report.presence = 1;
    set_octet(&report.join_ip_muticast_information[0].ip_multicast_address, wire_group_232_1_2_3, sizeof(wire_group_232_1_2_3));
    report.join_ip_muticast_information[0].presence = 1;
    set_octet(&report.join_ip_muticast_information[0].source_ip_address[0], wire_source_10_0_0_1, sizeof(wire_source_10_0_0_1));
    set_octet(&report.join_ip_muticast_information[0].source_ip_address[1], wire_source_10_0_0_2, sizeof(wire_source_10_0_0_2));
    report.join_ip_muticast_information[1].presence = 1;
    set_octet(&report.join_ip_muticast_information[1].ip_multicast_address, wire_group_ff3e_1234, sizeof(wire_group_ff3e_1234));
    report.leave_ip_muticast_information[0].presence = 1;
    set_octet(&report.leave_ip_muticast_information[0].ip_multicast_address, wire_group_239_9_9_9, sizeof(wire_group_239_9_9_9));

    flows = smf_iptv_report_flows(&report, true);
    CHECK(flows != NULL);
    n = 0;
    OpenAPI_list_for_each(flows, node) {
        info = node->data;
        if (n == 0) {
            CHECK(info->ipv4_mul_addr && !strcmp(info->ipv4_mul_addr, "232.1.2.3"));
            CHECK(info->src_ipv4_addr && !strcmp(info->src_ipv4_addr, "10.0.0.1"));
            CHECK(!info->ipv6_mul_addr && !info->src_ipv6_addr);
        } else if (n == 1) {
            CHECK(info->ipv4_mul_addr && !strcmp(info->ipv4_mul_addr, "232.1.2.3"));
            CHECK(info->src_ipv4_addr && !strcmp(info->src_ipv4_addr, "10.0.0.2"));
        } else if (n == 2) {
            CHECK(info->ipv6_mul_addr && !strcmp(info->ipv6_mul_addr, "ff3e::1234"));
            CHECK(!info->src_ipv6_addr && !info->ipv4_mul_addr && !info->src_ipv4_addr);
        }
        n++;
    }
    CHECK(n == 3);
    smf_iptv_mul_addr_infos_free(flows);

    flows = smf_iptv_report_flows(&report, false);
    CHECK(flows != NULL);
    n = 0;
    OpenAPI_list_for_each(flows, node) {
        info = node->data;
        CHECK(info->ipv4_mul_addr && !strcmp(info->ipv4_mul_addr, "239.9.9.9") && !info->src_ipv4_addr);
        n++;
    }
    CHECK(n == 1);

    /* the request to the PCF: a POST of the update of the SM policy, with the trigger and the flows */
    sess->policy_association.resource_uri = ogs_strdup("http://127.0.0.9:7777/npcf-smpolicycontrol/v1/sm-policies/1");
    update = ogs_calloc(1, sizeof(*update));
    ogs_assert(update);
    update->join = false;
    update->infos = flows;
    request = smf_npcf_smpolicycontrol_build_ip_multicast_update(sess, update);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->h.method && !strcmp(request->h.method, OGS_SBI_HTTP_METHOD_POST));
        CHECK(request->h.uri && strstr(request->h.uri, "/sm-policies/1/update"));
        body = request->http.content ? cJSON_Parse(request->http.content) : NULL;
        CHECK(body != NULL);
        if (body) {
            list = cJSON_GetObjectItem(body, "repPolicyCtrlReqTriggers");
            CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
            item = list ? cJSON_GetArrayItem(list, 0) : NULL;
            CHECK(item && cJSON_IsString(item) && !strcmp(item->valuestring, "5G_RG_LEAVE"));
            list = cJSON_GetObjectItem(body, "mulAddrInfos");
            CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 1);
            item = list ? cJSON_GetObjectItem(cJSON_GetArrayItem(list, 0), "ipv4MulAddr") : NULL;
            CHECK(item && cJSON_IsString(item) && !strcmp(item->valuestring, "239.9.9.9"));
            cJSON_Delete(body);
        }
        ogs_sbi_request_free(request);
    }

    /* a report that has no flow is not one of join and leave; one that has is, and without the PCF there is nothing to send */
    memset(&report, 0, sizeof(report));
    report.presence = 1;
    CHECK(smf_iptv_report_join_leave(sess, &report) == false);
    report.join_ip_muticast_information[0].presence = 1;
    set_octet(&report.join_ip_muticast_information[0].ip_multicast_address, wire_group_232_1_2_3, sizeof(wire_group_232_1_2_3));
    CHECK(smf_iptv_report_join_leave(sess, &report) == true);

    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));
}

/* The supported features that the request of the SMF to create an SM policy association offers */
static bool request_offers_wwc(smf_sess_t *sess)
{
    ogs_sbi_request_t *request = NULL;
    cJSON *json = NULL, *feat = NULL;
    uint64_t low = 0, high = 0;

    sess->sm_context_ref = ogs_strdup("1");
    sess->session.qos.arp.pre_emption_capability = OGS_5GC_PRE_EMPTION_DISABLED;
    sess->session.qos.arp.pre_emption_vulnerability = OGS_5GC_PRE_EMPTION_DISABLED;
    sess->session.qos.arp.priority_level = 8;
    sess->session.qos.index = 9;
    request = smf_npcf_smpolicycontrol_build_create(sess, NULL);
    CHECK(request != NULL);
    if (!request)
        return false;
    json = cJSON_Parse(request->http.content);
    CHECK(json != NULL);
    feat = json ? cJSON_GetObjectItem(json, "suppFeat") : NULL;
    CHECK(feat && feat->valuestring);
    if (feat && feat->valuestring)
        ogs_sbi_features_from_string(feat->valuestring, &low, &high);
    cJSON_Delete(json);
    ogs_sbi_request_free(request);
    return OGS_SBI_FEATURES_IS_SET(low, OGS_SBI_NPCF_SMPOLICYCONTROL_WWC);
}

/*
 * The SMF offers the WWC feature in the request to create an SM policy association of a PDU session of the IPTV service, so that the PCF
 * can use the Multicast Access Control information and the SMF reports the joins and the leaves; a session of another DNN does not offer it.
 * TS 29.512 V19.7.0 clause 5.8: “Indicates support of wireless and wireline convergence access as defined in annex C.”
 * TS 29.512 V19.7.0 clause C.3.4.2: “If the "WWC" feature is supported and "5G_RG_JOIN" and/or "5G_RG_LEAVE" are provisioned and when the SMF detects a 5G-RG has joined or left to an IP Multicast Group, the SMF shall send an HTTP POST message as defined in clause 4.2.4.2 and include the "5G_RG_JOIN" or "5G_RG_LEAVE" within the "repPolicyCtrlReqTriggers" attribute respectively and the received one or more IP multicast addressing information within the "mulAddrInfos" attribute.”
 */
static void test_wwc_is_offered_for_iptv_sessions(void)
{
    smf_sess_t *sess = make_session("iptv", true, true);

    CHECK(request_offers_wwc(sess) == true);
    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));

    sess = make_session("internet", true, true);
    CHECK(request_offers_wwc(sess) == false);
    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));
}

/* The Internal Group IDs of the subscription go to the PCF, that may have IPTV configurations for them.
 * TS 23.501 V19.9.0 clause 5.9.7: “The Internal-Group Identifier(s) corresponding to an UE are provided by the UDM to the SMF as part Session Management Subscription data and (when PCC applies to a PDU Session) by the SMF to the PCF.” */
static void test_groups(void)
{
    smf_sess_t *sess = make_session("iptv", true, true);
    ogs_sbi_request_t *request;
    cJSON *body;

    sess->sm_context_ref = ogs_strdup("1");
    sess->session.qos.arp.pre_emption_capability = OGS_5GC_PRE_EMPTION_DISABLED;
    sess->session.qos.arp.pre_emption_vulnerability = OGS_5GC_PRE_EMPTION_DISABLED;
    sess->session.qos.arp.priority_level = 8;
    sess->session.qos.index = 9;
    sess->internal_group_ids = OpenAPI_list_create();
    OpenAPI_list_add(sess->internal_group_ids, ogs_strdup("00000001-001-01-0a"));
    request = smf_npcf_smpolicycontrol_build_create(sess, NULL);
    CHECK(request != NULL);
    if (request) {
        body = cJSON_Parse(request->http.content);
        CHECK(body != NULL);
        CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(body, "interGrpIds")) == 1);
        CHECK(strstr(request->http.content, "00000001-001-01-0a") != NULL);
        cJSON_Delete(body);
        ogs_sbi_request_free(request);
    }
    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));
}

/* The answer of the PCF to a report of the SMF: status \p status with the decision \p decision (NULL: none) */
static void answer_report(smf_sess_t *sess, int status, const char *decision)
{
    ogs_sbi_message_t message;
    cJSON *json = decision ? cJSON_Parse(decision) : NULL;

    memset(&message, 0, sizeof(message));
    message.res_status = status;
    if (json) {
        message.SmPolicyDecision = OpenAPI_sm_policy_decision_parseFromJSON(json);
        CHECK(message.SmPolicyDecision != NULL);
    }
    smf_npcf_smpolicycontrol_handle_update_response(sess, &message);
    if (message.SmPolicyDecision)
        OpenAPI_sm_policy_decision_free(message.SmPolicyDecision);
    if (json)
        cJSON_Delete(json);
}

/* The PCF gives its policies with the answer to a report too: the SMF applies the decision of a 200 as that of a notification, and an
 * empty one (or no answer with a decision) changes nothing.
 * TS 29.512 V19.8.0 clause 4.2.4.2: “The PCF shall include in the "200 OK" response the representation of the updated policies within the SmPolicyDecision data structure.” */
static void test_decision_in_the_answer_to_a_report(void)
{
    static const char *const decision =
        "{\"pccRules\":{\"mc1\":{\"pccRuleId\":\"mc1\",\"flowInfos\":[{\"flowDescription\":\"permit out ip from any to 232.9.0.0/16\"}],"
        "\"refTcData\":[\"tc-allow\"],\"precedence\":10}},"
        "\"traffContDecs\":{\"tc-allow\":{\"tcId\":\"tc-allow\",\"mulAccCtrl\":\"ALLOWED\"}}}";
    smf_sess_t *sess = make_session("iptv", true, true);

    CHECK(sess->iptv.num_of_rule == 0);
    answer_report(sess, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
    answer_report(sess, OGS_SBI_HTTP_STATUS_OK, NULL);
    answer_report(sess, OGS_SBI_HTTP_STATUS_BAD_REQUEST, decision);
    CHECK(sess->iptv.num_of_rule == 0);

    answer_report(sess, OGS_SBI_HTTP_STATUS_OK, decision);
    CHECK(sess->iptv.num_of_rule == 1);
    CHECK(sess->iptv.rule[0].allowed && sess->iptv.rule[0].num_of_flow == 1);

    /* no change: the rule stays */
    answer_report(sess, OGS_SBI_HTTP_STATUS_OK, "{}");
    CHECK(sess->iptv.num_of_rule == 1);
    CHECK(sess->iptv.rule[0].allowed);

    /* a rule with a null value is a rule that is removed */
    answer_report(sess, OGS_SBI_HTTP_STATUS_OK, "{\"pccRules\":{\"mc1\":null}}");
    CHECK(sess->iptv.num_of_rule == 0);
    smf_ue_remove(smf_ue_find_by_id(sess->smf_ue_id));
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_9c4c595754a8_92c1bbc3ca9f_uplink_rules();
    test_9c4c595754a8_downlink_rules();
    test_join_leave_urr();
    test_session_used_for_iptv();
    test_pcc_rules_of_the_pcf();
    test_replacement_of_the_rules();
    test_modification_request();
    test_join_and_leave_reports_to_the_pcf();
    test_wwc_is_offered_for_iptv_sessions();
    test_groups();
    test_decision_in_the_answer_to_a_report();

    printf("smf-iptv: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
