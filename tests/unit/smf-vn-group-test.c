/*
 * Unit test of case 0d15ca7cb0c4: the N4 rules that the SMF gives each PFCP session of a UE within a 5G VN group when the group has no
 * N6-based forwarding (src/smf/vn-group.c): the PDRs and FARs that send the 5G VN group traffic to the UPF internal interface, and those
 * that forward it from there to the UE.
 *
 * TS 29.244 V19.6.0 clause 5.23.2: "So, for each PFCP session of UEs within a 5G VN group, the SMF shall provide:"
 * TS 29.244 V19.6.0 clause 5.23.2: “different PDRs/FARs to only forward the 5G VN group communication traffic to the UPF internal interface ("5G VN Internal") based on the IP/MAC address(es) of all the UEs in SDF filter IE or multicast/broadcast IP/MAC address(es), and to send the non-5G VN communication traffic directly to DN with a match-all Packet Filter and a Precedence set to the lowest precedence value; and”
 * TS 29.244 V19.6.0 clause 5.23.2: “different PDRs/FARs to forward 5G VN group communication traffic from UPF internal interface ("5G VN Internal") to the UE, and to forward the non-5G VN group communication traffic from the DN directly to the UE.”
 *
 * Runs on its own with `meson test smf-vn-group`.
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

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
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
    "      dnn: vn\n"
    "    - subnet: 2001:db8:cafe::/48\n"
    "      gateway: 2001:db8:cafe::1\n"
    "      dnn: vn\n"
    "    - subnet: 10.46.0.0/16\n"
    "      gateway: 10.46.0.1\n"
    "      dnn: internet\n"
    "    - subnet: 10.47.0.0/16\n"
    "      gateway: 10.47.0.1\n"
    "      dnn: vn2\n"
    "    - subnet: 2001:db8:beef::/48\n"
    "      gateway: 2001:db8:beef::1\n"
    "      dnn: vn2\n"
    "    - subnet: 10.48.0.0/16\n"
    "      gateway: 10.48.0.1\n"
    "      dnn: vn3\n"
    "    - subnet: 2001:db8:f00d::/48\n"
    "      gateway: 2001:db8:f00d::1\n"
    "      dnn: vn3\n"
    "    - subnet: 10.49.0.0/16\n"
    "      gateway: 10.49.0.1\n"
    "      dnn: vn4\n"
    "    - subnet: 2001:db8:abba::/48\n"
    "      gateway: 2001:db8:abba::1\n"
    "      dnn: vn4\n"
    "  dns:\n"
    "    - 8.8.8.8\n"
    "  vn_group:\n"
    "    - id: group1\n"
    "      dnn: vn\n"
    "      network_instance: vn.group1\n"
    "      max_latency_ms: 180\n"
    "    - id: group2\n"
    "      dnn: vn2\n"
    "    - id: group3\n"
    "      dnn: vn3\n"
    "      max_latency_ms: 5\n"
    "    - id: group4\n"
    "      dnn: vn4\n"
    "      max_latency_ms: 300\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-vn-group-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-vn-group", "-c", path, NULL };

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
static smf_sess_t *make_session(const char *dnn, bool gcom_feature, smf_bearer_t **qos_flow_out)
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
    upf_node.up_function_features.gcom = gcom_feature;
    upf_node.up_function_features.ftup = 1;
    sess->pfcp_node = &upf_node;

    qos_flow = smf_qos_flow_add(sess);
    ogs_assert(qos_flow);
    qos_flow->ul_pdr->f_teid.ipv4 = 1;
    qos_flow->ul_pdr->f_teid.ipv6 = 1;
    qos_flow->ul_pdr->f_teid.ch = 1;
    qos_flow->ul_pdr->f_teid.chid = 1;
    qos_flow->ul_pdr->f_teid.choose_id = OGS_PFCP_DEFAULT_CHOOSE_ID;
    qos_flow->ul_pdr->f_teid_len = 2;
    qos_flow->dl_far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;
    qos_flow->dl_pdr->precedence = OGS_PFCP_DEFAULT_PDR_PRECEDENCE;
    qos_flow->ul_pdr->precedence = OGS_PFCP_DEFAULT_PDR_PRECEDENCE;
    *qos_flow_out = qos_flow;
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

static const ogs_pfcp_tlv_create_far_t *far_of(const ogs_pfcp_session_establishment_request_t *req, uint32_t id)
{
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(req->create_far) && req->create_far[i].presence; i++)
        if (req->create_far[i].far_id.u32 == id)
            return &req->create_far[i];
    return NULL;
}

static bool has_text(const ogs_pfcp_tlv_create_pdr_t *pdr, const char *text)
{
    int i, k, n = strlen(text);

    for (i = 0; i < OGS_ARRAY_SIZE(pdr->pdi.sdf_filter) && pdr->pdi.sdf_filter[i].presence; i++) {
        const uint8_t *d = pdr->pdi.sdf_filter[i].data;
        int len = pdr->pdi.sdf_filter[i].len;

        for (k = 0; k + n <= len; k++)
            if (memcmp(d + k, text, n) == 0)
                return true;
    }
    return false;
}

static bool network_instance_is(const ogs_tlv_octet_t *ni, const char *name)
{
    char buf[OGS_MAX_DNN_LEN + 1];

    return ni->presence && ogs_fqdn_parse(buf, ni->data, ogs_min(ni->len, OGS_MAX_DNN_LEN)) > 0 && strcmp(buf, name) == 0;
}

/* The PDRs of the request whose Source Interface is src_if, the ones that are for the group (the Network Instance names it) */
static int pdrs_at(const ogs_pfcp_session_establishment_request_t *req, uint8_t src_if, const char *network_instance,
        const ogs_pfcp_tlv_create_pdr_t **out, int max)
{
    int i, n = 0;

    for (i = 0; i < OGS_ARRAY_SIZE(req->create_pdr) && req->create_pdr[i].presence && n < max; i++) {
        const ogs_pfcp_tlv_create_pdr_t *pdr = &req->create_pdr[i];

        if (!pdr->pdi.source_interface.presence || pdr->pdi.source_interface.u8 != src_if)
            continue;
        if (network_instance && !network_instance_is(&pdr->pdi.network_instance, network_instance))
            continue;
        out[n++] = pdr;
    }
    return n;
}

/*
 * A member of the group, IPv4 and IPv6: the uplink PDR that has the addresses of the UEs of the group and the multicast and broadcast
 * addresses has a FAR that names the UPF internal interface (Destination Interface "5G VN Internal", 5) and the group (Network
 * Instance); the downlink PDRs have the internal interface as their Source Interface (4) and the group, one for the unicast traffic to
 * this UE and one for the multicast and the broadcast traffic that goes on with the other PDRs and skips the UE's own packets; the traffic
 * that is not for the group still goes to the DN by the PDR of the default QoS flow, which has no SDF filter and is the last.
 */
static void test_member_rules(void)
{
    smf_bearer_t *qos_flow = NULL;
    smf_sess_t *sess = make_session("vn", true, &qos_flow);
    ogs_pfcp_message_t *message = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    char ue4[INET_ADDRSTRLEN], text[128];

    CHECK(smf_vn_provision(sess, qos_flow));
    inet_ntop(AF_INET, sess->ipv4->addr, ue4, sizeof(ue4));

    message = build_request(sess, &pkbuf);
    CHECK(message != NULL);
    if (message) {
        ogs_pfcp_session_establishment_request_t *req = &message->pfcp_session_establishment_request;
        const ogs_pfcp_tlv_create_pdr_t *ul[8], *dl[8];
        const ogs_pfcp_tlv_create_far_t *far;
        int n_ul, n_dl, i, to_internal = 0, unicast = 0, group_pdrs = 0;

        /* the uplink PDRs: from the Access, one whose FAR goes to the internal interface for each IP version */
        n_ul = pdrs_at(req, OGS_PFCP_INTERFACE_ACCESS, NULL, ul, 8);
        for (i = 0; i < n_ul; i++) {
            far = ul[i]->far_id.presence ? far_of(req, ul[i]->far_id.u32) : NULL;
            if (!far || !far->forwarding_parameters.destination_interface.presence ||
                    far->forwarding_parameters.destination_interface.u8 != OGS_PFCP_DST_INTERFACE_5G_VN_INTERNAL)
                continue;
            to_internal++;
            CHECK(network_instance_is(&far->forwarding_parameters.network_instance, "vn.group1"));
            CHECK(ul[i]->precedence.presence && ul[i]->precedence.u32 == SMF_VN_PDR_PRECEDENCE);
            CHECK(ul[i]->pdi.local_f_teid.presence);
            if (has_text(ul[i], "to 224.0.0.0/4")) {
                snprintf(text, sizeof(text), "permit out ip from any to 10.45.0.0/16");
                CHECK(has_text(ul[i], text));
                CHECK(has_text(ul[i], "permit out ip from any to 255.255.255.255"));
                CHECK(!has_text(ul[i], "10.46.0.0"));
            } else {
                CHECK(has_text(ul[i], "to ff00::/8"));
                CHECK(has_text(ul[i], "permit out ip from any to 2001:db8:cafe::/48"));
            }
        }
        CHECK(to_internal == 2);

        /* the PDR of the default QoS flow: no SDF filter, the lowest precedence of the uplink PDRs, to the DN */
        for (i = 0; i < n_ul; i++) {
            far = ul[i]->far_id.presence ? far_of(req, ul[i]->far_id.u32) : NULL;
            if (far && far->forwarding_parameters.destination_interface.presence &&
                    far->forwarding_parameters.destination_interface.u8 == OGS_PFCP_INTERFACE_CORE) {
                CHECK(!ul[i]->pdi.sdf_filter[0].presence);
                CHECK(ul[i]->precedence.u32 == OGS_PFCP_DEFAULT_PDR_PRECEDENCE);
            }
        }

        /* the downlink PDRs at the internal interface */
        n_dl = pdrs_at(req, OGS_PFCP_SRC_INTERFACE_5G_VN_INTERNAL, "vn.group1", dl, 8);
        CHECK(n_dl == 4);
        for (i = 0; i < n_dl; i++) {
            far = dl[i]->far_id.presence ? far_of(req, dl[i]->far_id.u32) : NULL;

            CHECK(far && far->forwarding_parameters.destination_interface.presence &&
                far->forwarding_parameters.destination_interface.u8 == OGS_PFCP_INTERFACE_ACCESS);
            if (has_text(dl[i], "to 224.0.0.0/4") || has_text(dl[i], "to ff00::/8")) {
                group_pdrs++;
                /* PRIUEAI and DCARONI of the Packet Replication and Detection Carry-On Information */
                CHECK(dl[i]->packet_replication_and_detection_carry_on_information.presence &&
                    dl[i]->packet_replication_and_detection_carry_on_information.len == 1 &&
                    *(const uint8_t *)dl[i]->packet_replication_and_detection_carry_on_information.data == 0x09);
            } else {
                CHECK(!dl[i]->packet_replication_and_detection_carry_on_information.presence);
                snprintf(text, sizeof(text), "permit out ip from any to %s", ue4);
                if (has_text(dl[i], text))
                    unicast++;
            }
        }
        CHECK(group_pdrs == 2);
        CHECK(unicast == 1);
        ogs_pfcp_message_free(message);
    }
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
}

/* A PDU session of another DNN is not a member: no rule of the group */
static void test_a_session_of_another_dnn_has_no_rules(void)
{
    smf_bearer_t *qos_flow = NULL;
    smf_sess_t *sess = make_session("internet", true, &qos_flow);

    CHECK(!smf_vn_provision(sess, qos_flow));
    CHECK(sess->vn.num_of_pdr == 0 && sess->vn.far == NULL);
}

/* The SMF instructs the UPF only if the UPF has indicated the support of 5G VN group communication (the GCOM feature) */
static void test_no_rules_without_the_gcom_feature(void)
{
    smf_bearer_t *qos_flow = NULL;
    smf_sess_t *sess = make_session("vn", false, &qos_flow);

    CHECK(!smf_vn_provision(sess, qos_flow));
    CHECK(sess->vn.num_of_pdr == 0 && sess->vn.far == NULL);
}

/* The rules leave the PFCP session with the member, and are provided again for another request */
static void test_rules_leave_with_the_session(void)
{
    smf_bearer_t *qos_flow = NULL;
    smf_sess_t *sess = make_session("vn", true, &qos_flow);
    int before = ogs_list_count(&sess->pfcp.pdr_list);

    CHECK(smf_vn_provision(sess, qos_flow));
    CHECK(ogs_list_count(&sess->pfcp.pdr_list) == before + 6);
    smf_vn_remove(sess);
    CHECK(ogs_list_count(&sess->pfcp.pdr_list) == before);
    CHECK(sess->vn.num_of_pdr == 0);
    CHECK(smf_vn_provision(sess, qos_flow));
    CHECK(ogs_list_count(&sess->pfcp.pdr_list) == before + 6);
}

/*
 * Case 2ece36a9c461: the IGMP and MLD messages of the members of a 5G VN group are for the UPF to terminate, so that it identifies the
 * Source Specific Multicast requests and the PIM signalling goes towards the PDU session of the source.
 * TS 23.501 V19.9.0 clause 5.8.2.13.3.1: “PIM signalling is generally exchanged over N6 but may be sent towards the PDU Session supporting the source address of multicast traffic identified by IGMP / MLD signalling for Source Specific Multicast.”
 * TS 23.501 V19.9.0 clause 5.8.2.13.3.1: “IGMP /MLD signalling does not relate with STB or 5G-RG: Clauses 4.6.6 and 7.7.1 of TS 23.316 [84], apply to UE members of a 5G VN group instead of 5G-RG and”
 * TS 23.501 V19.9.0 clause 5.8.2.13.3.1: “Clauses 7.7.1.1.2 and 7.7.1.1.4 of TS 23.316 [84] are not applicable to 5G VN groups: members of the 5G VN groups may receive any multicast traffic associated with the (DNN, S-NSSAI) of the 5G VN group.”
 * TS 29.244 V19.6.0 clause 5.25: “an associated FAR containing the Apply Action IE with the IPMA (IP Multicast Accept) or the IPMD (IP Multicast Deny) flag set in order to request the UPF to accept or deny the UE requests to join the corresponding IP multicast group(s);”
 * Each IP version of a member has an UL PDR of the IGMP (an SDF filter on the IP protocol 2) or the MLD messages (the pre-defined PDR of MLD)
 * with a FAR of IP Multicast Accept, no group of its own (any group: no Multicast Access Control for a 5G VN group), and a precedence
 * before the PDR that sends the multicast traffic of the group to the internal interface. A UPF without the IPTV feature is given none.
 */
static void test_2ece36a9c461_the_igmp_and_mld_messages_of_a_member_are_for_the_upf_to_terminate(void)
{
    smf_bearer_t *qos_flow = NULL;
    smf_sess_t *sess = make_session("vn", true, &qos_flow);
    ogs_pfcp_message_t *message = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    int before = ogs_list_count(&sess->pfcp.pdr_list);

    upf_node.up_function_features.iptv = 1;
    upf_node.up_function_features.adpdp = 1;
    CHECK(smf_vn_provision(sess, qos_flow));
    CHECK(ogs_list_count(&sess->pfcp.pdr_list) == before + 8);

    message = build_request(sess, &pkbuf);
    CHECK(message != NULL);
    if (message) {
        ogs_pfcp_session_establishment_request_t *req = &message->pfcp_session_establishment_request;
        const ogs_pfcp_tlv_create_pdr_t *ul[10];
        int n_ul = pdrs_at(req, OGS_PFCP_INTERFACE_ACCESS, NULL, ul, 10), i, accept = 0, igmp = 0, mld = 0;
        uint32_t group_precedence = 0;

        for (i = 0; i < n_ul; i++) {
            const ogs_pfcp_tlv_create_far_t *far = ul[i]->far_id.presence ? far_of(req, ul[i]->far_id.u32) : NULL;

            if (far && far->forwarding_parameters.destination_interface.presence &&
                    far->forwarding_parameters.destination_interface.u8 == OGS_PFCP_DST_INTERFACE_5G_VN_INTERNAL)
                group_precedence = ul[i]->precedence.u32;
        }
        CHECK(group_precedence == SMF_VN_PDR_PRECEDENCE);
        for (i = 0; i < n_ul; i++) {
            const ogs_pfcp_tlv_create_far_t *far = ul[i]->far_id.presence ? far_of(req, ul[i]->far_id.u32) : NULL;

            if (!far || !(far->apply_action.u16 & OGS_PFCP_APPLY_ACTION_IPMA))
                continue;
            accept++;
            CHECK(ul[i]->precedence.presence && ul[i]->precedence.u32 < group_precedence);
            CHECK(ul[i]->pdi.local_f_teid.presence);
            CHECK(!ul[i]->pdi.ip_multicast_addressing_info[0].presence && !ul[i]->ip_multicast_addressing_info[0].presence);
            if (has_text(ul[i], "permit out 2 from any to any"))
                igmp++;
            if (ul[i]->activate_predefined_rules[0].presence && ul[i]->activate_predefined_rules[0].len == 3 &&
                    !memcmp(ul[i]->activate_predefined_rules[0].data, "mld", 3))
                mld++;
        }
        CHECK(accept == 2 && igmp == 1 && mld == 1);
        ogs_pfcp_message_free(message);
    }
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);

    /* the rules leave with the member */
    smf_vn_remove(sess);
    CHECK(ogs_list_count(&sess->pfcp.pdr_list) == before);

    /* a UPF without the IPTV feature has the rules of the group only, and one without ADPDP has the IGMP rule only */
    upf_node.up_function_features.iptv = 0;
    CHECK(smf_vn_provision(sess, qos_flow));
    CHECK(ogs_list_count(&sess->pfcp.pdr_list) == before + 6);
    smf_vn_remove(sess);
    upf_node.up_function_features.iptv = 1;
    upf_node.up_function_features.adpdp = 0;
    CHECK(smf_vn_provision(sess, qos_flow));
    CHECK(ogs_list_count(&sess->pfcp.pdr_list) == before + 7);
    smf_vn_remove(sess);
    CHECK(ogs_list_count(&sess->pfcp.pdr_list) == before);
}

#define CHECK_INT(expected, actual) do { \
    long e_ = (long)(expected), a_ = (long)(actual); \
    checks++; \
    if (e_ != a_) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected %ld got %ld\n", __FILE__, __LINE__, e_, a_); \
    } \
} while (0)

/* The 5QI that the default QoS flow of a session of \p dnn has after the rules of the group are provided, when the policy gave it \p qi */
static int qi_after_provision(const char *dnn, int qi)
{
    smf_bearer_t *qos_flow = NULL;
    smf_sess_t *sess = make_session(dnn, true, &qos_flow);

    sess->session.qos.index = qi;
    smf_vn_provision(sess, qos_flow);
    return sess->session.qos.index;
}

/*
 * TS 22.261 V19.15.0 clause 6.26.2.2: "The 5G network shall enable member UEs of a 5G LAN-VN to use multicast/broadcast over a 5G LAN-type service to communicate with required latency (e.g. 180 ms)."
 * The group asks for 180 ms (smf.vn_group.max_latency_ms) and the QoS flow that carries its traffic has a 5QI whose packet delay budget is not
 * above it: the 5QI that the policy gave is kept when it is, and replaced by the Non-GBR 5QI that meets it when it is not.
 */
static void test_c57b7d8083d1_a_5qi_slower_than_the_group_needs_is_replaced(void)
{
    /* the budgets of the 5QIs 9, 6, 8 and 10 (300 and 1100 ms) and of 4 (300 ms, GBR) are above 180 ms: 5QI 7 (100 ms) */
    CHECK_INT(7, qi_after_provision("vn", 9));
    CHECK_INT(7, qi_after_provision("vn", 6));
    CHECK_INT(7, qi_after_provision("vn", 8));
    CHECK_INT(7, qi_after_provision("vn", 10));
    CHECK_INT(7, qi_after_provision("vn", 4));
    /* 5QI 5 and 7 (100 ms), 3 (50 ms) and 80 (10 ms) meet it */
    CHECK_INT(5, qi_after_provision("vn", 5));
    CHECK_INT(7, qi_after_provision("vn", 7));
    CHECK_INT(3, qi_after_provision("vn", 3));
    CHECK_INT(80, qi_after_provision("vn", 80));
    /* 150 ms of 5QI 2 meets it, 150 ms of 5QI 71 as well */
    CHECK_INT(2, qi_after_provision("vn", 2));
    /* a 5QI that is not standardised (the policy gave it its characteristics) and the one that is not set are left */
    CHECK_INT(128, qi_after_provision("vn", 128));
    CHECK_INT(0, qi_after_provision("vn", 0));

    /* the group that asks for 300 ms: a budget of 300 ms meets it, 1100 ms does not (5QI 9, the 300 ms with the lowest priority) */
    CHECK_INT(6, qi_after_provision("vn4", 6));
    CHECK_INT(9, qi_after_provision("vn4", 9));
    CHECK_INT(9, qi_after_provision("vn4", 10));
    CHECK_INT(5, qi_after_provision("vn4", 5));

    /* the group that asks for no latency leaves the 5QI as it is */
    CHECK_INT(9, qi_after_provision("vn2", 9));
    /* the group that asks for 5 ms has no 5QI: the 5QI stays (and the SMF tells it in its log) */
    CHECK_INT(9, qi_after_provision("vn3", 9));
    /* a session that is no member of a group has its 5QI */
    CHECK_INT(9, qi_after_provision("internet", 9));
}

/*
 * The Non-GBR 5QI with the longest packet delay budget that is not above the latency (TS 23.501 V19.9.0 Table 5.7.4-1: 5QI 6, 8 and 9
 * have 300 ms, 7 has 100 ms, 10 has 1100 ms, 80 has 10 ms), the one of the lowest priority of those that have the same budget.
 */
static void test_c57b7d8083d1_the_5qi_for_a_latency(void)
{
    CHECK_INT(7, smf_vn_5qi_for_latency(180));
    CHECK_INT(7, smf_vn_5qi_for_latency(100));
    CHECK_INT(80, smf_vn_5qi_for_latency(99));
    CHECK_INT(9, smf_vn_5qi_for_latency(300));
    CHECK_INT(7, smf_vn_5qi_for_latency(299));
    CHECK_INT(10, smf_vn_5qi_for_latency(1100));
    CHECK_INT(9, smf_vn_5qi_for_latency(1099));
    CHECK_INT(10, smf_vn_5qi_for_latency(65535));
    CHECK_INT(80, smf_vn_5qi_for_latency(10));
    CHECK_INT(0, smf_vn_5qi_for_latency(9));
    CHECK_INT(0, smf_vn_5qi_for_latency(0));

    CHECK_INT(300, smf_vn_5qi_pdb(9));
    CHECK_INT(300, smf_vn_5qi_pdb(6));
    CHECK_INT(100, smf_vn_5qi_pdb(7));
    CHECK_INT(1100, smf_vn_5qi_pdb(10));
    CHECK_INT(10, smf_vn_5qi_pdb(80));
    CHECK_INT(100, smf_vn_5qi_pdb(1));
    CHECK_INT(20, smf_vn_5qi_pdb(90));
    CHECK_INT(0, smf_vn_5qi_pdb(128));
    CHECK_INT(0, smf_vn_5qi_pdb(0));

    /* what the configuration of the groups gave */
    CHECK_INT(180, smf_vn_config()->group[0].max_latency_ms);
    CHECK_INT(0, smf_vn_config()->group[1].max_latency_ms);
    CHECK_INT(5, smf_vn_config()->group[2].max_latency_ms);
    CHECK_INT(300, smf_vn_config()->group[3].max_latency_ms);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_member_rules();
    test_a_session_of_another_dnn_has_no_rules();
    test_no_rules_without_the_gcom_feature();
    test_rules_leave_with_the_session();
    test_2ece36a9c461_the_igmp_and_mld_messages_of_a_member_are_for_the_upf_to_terminate();
    test_c57b7d8083d1_a_5qi_slower_than_the_group_needs_is_replaced();
    test_c57b7d8083d1_the_5qi_for_a_latency();

    printf("smf-vn-group: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
