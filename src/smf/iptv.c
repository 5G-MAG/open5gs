/*
 * IPTV service of the SMF for a PDU session of a 5G-RG: the N4 rules that control the UL IGMP and MLD traffic and the DL IP multicast
 * traffic in the UPF.
 */

#include "context.h"
#include "iptv.h"
#include "sbi-path.h"

static smf_iptv_config_t config;

smf_iptv_config_t *smf_iptv_config(void)
{
    return &config;
}

void smf_iptv_config_final(void)
{
    int i;

    for (i = 0; i < config.num_of_dnn; i++)
        ogs_free(config.dnn[i]);
    if (config.igmp_predefined_pdr)
        ogs_free(config.igmp_predefined_pdr);
    if (config.mld_predefined_pdr)
        ogs_free(config.mld_predefined_pdr);
    memset(&config, 0, sizeof(config));
}

/*
 * smf.iptv: the DNNs of the PDU sessions that are used for IPTV (a 5G-RG establishes a PDU session with a specific DNN for it), the
 * names of the pre-defined PDRs of the UPF for IGMP (none: an SDF filter) and for MLD (default "mld"), whether the UPF reports the joins
 * and the leaves (default true) and whether a group that no Multicast Access Control rule of the PCF names is allowed (default
 * deny: NOT_ALLOWED is the value of mulAccCtrl that applies when it has not been supplied).
 * Basis: 3GPP TS 29.512 V19.7.0, clause 5.6.2.10.
 */
int smf_iptv_parse_config(ogs_yaml_iter_t *iter)
{
    ogs_yaml_iter_t iptv_iter;

    smf_iptv_config_final();
    config.join_leave_report = true;
    config.mld_predefined_pdr = ogs_strdup("mld");
    ogs_assert(config.mld_predefined_pdr);

    ogs_yaml_iter_recurse(iter, &iptv_iter);
    while (ogs_yaml_iter_next(&iptv_iter)) {
        const char *key = ogs_yaml_iter_key(&iptv_iter);

        ogs_assert(key);
        if (!strcmp(key, "dnn")) {
            ogs_yaml_iter_t dnn_array;

            ogs_yaml_iter_recurse(&iptv_iter, &dnn_array);
            do {
                const char *v = NULL;

                if (ogs_yaml_iter_type(&dnn_array) == YAML_SEQUENCE_NODE && !ogs_yaml_iter_next(&dnn_array))
                    break;
                v = ogs_yaml_iter_value(&dnn_array);
                if (!v)
                    continue;
                if (config.num_of_dnn >= SMF_IPTV_MAX_DNN) {
                    ogs_error("More than %d smf.iptv.dnn in '%s'", SMF_IPTV_MAX_DNN, ogs_app()->file);
                    return OGS_ERROR;
                }
                config.dnn[config.num_of_dnn++] = ogs_strdup(v);
            } while (ogs_yaml_iter_type(&dnn_array) == YAML_SEQUENCE_NODE);
        } else if (!strcmp(key, "igmp_predefined_pdr")) {
            const char *v = ogs_yaml_iter_value(&iptv_iter);

            if (config.igmp_predefined_pdr)
                ogs_free(config.igmp_predefined_pdr);
            config.igmp_predefined_pdr = v && *v ? ogs_strdup(v) : NULL;
        } else if (!strcmp(key, "mld_predefined_pdr")) {
            const char *v = ogs_yaml_iter_value(&iptv_iter);

            if (!v || !*v) {
                ogs_error("smf.iptv.mld_predefined_pdr in '%s' has no name", ogs_app()->file);
                return OGS_ERROR;
            }
            ogs_free(config.mld_predefined_pdr);
            config.mld_predefined_pdr = ogs_strdup(v);
        } else if (!strcmp(key, "join_leave_report")) {
            config.join_leave_report = ogs_yaml_iter_bool(&iptv_iter);
        } else if (!strcmp(key, "default_access")) {
            const char *v = ogs_yaml_iter_value(&iptv_iter);

            if (v && !strcmp(v, "allow")) {
                config.default_allow = true;
            } else if (v && !strcmp(v, "deny")) {
                config.default_allow = false;
            } else {
                ogs_error("smf.iptv.default_access in '%s' is allow or deny", ogs_app()->file);
                return OGS_ERROR;
            }
        } else {
            ogs_error("unknown key `smf.iptv.%s`", key);
            return OGS_ERROR;
        }
    }

    return OGS_OK;
}

static bool dnn_is_for_iptv(const char *dnn)
{
    int i;

    if (!dnn)
        return false;
    for (i = 0; i < config.num_of_dnn; i++)
        if (ogs_strcasecmp(config.dnn[i], dnn) == 0)
            return true;
    return false;
}

/*
 * The SM policy association of a PDU session of the IPTV service offers the WWC feature, so that the PCF gives the Multicast Access
 * Control rules and asks for the reports of the joins and the leaves.
 * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.4.2.
 */
void smf_iptv_offer_policy_features(smf_sess_t *sess)
{
    ogs_assert(sess);

    if (!sess->epc && dnn_is_for_iptv(sess->session.name))
        OGS_SBI_FEATURES_SET(sess->smpolicycontrol_features, OGS_SBI_NPCF_SMPOLICYCONTROL_WWC);
}

bool smf_iptv_is_used_for(smf_sess_t *sess)
{
    ogs_assert(sess);

    if (config.num_of_dnn == 0 || sess->epc || !sess->session.name)
        return false;

    if (!dnn_is_for_iptv(sess->session.name))
        return false;

    /* the IPTV service is for a PDU session of the 5G-RG at the PSA, not for a home routed one */
    if (HOME_ROUTED_ROAMING_IN_VSMF(sess) || HOME_ROUTED_ROAMING_IN_HSMF(sess)) {
        ogs_warn("[%s] The IPTV service is not provided for a home routed PDU session", sess->session.name);
        return false;
    }

    /* the rules are for a UPF that has the IPTV feature
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.25. */
    if (!sess->pfcp_node || !sess->pfcp_node->up_function_features.iptv) {
        ogs_warn("[%s] The UPF has no IPTV feature: no IGMP and MLD rules", sess->session.name);
        return false;
    }

    return true;
}

static int access_rule_find(smf_sess_t *sess, const char *id)
{
    int i;

    for (i = 0; i < sess->iptv.num_of_rule; i++)
        if (!strcmp(sess->iptv.rule[i].id, id))
            return i;
    return -1;
}

static void access_rule_free(smf_iptv_access_rule_t *rule)
{
    int i;

    for (i = 0; i < rule->num_of_flow; i++)
        ogs_free(rule->flow[i]);
    ogs_free(rule->id);
    memset(rule, 0, sizeof(*rule));
}

void smf_iptv_access_rule_remove(smf_sess_t *sess, const char *id)
{
    int idx;

    ogs_assert(sess);
    ogs_assert(id);

    idx = access_rule_find(sess, id);
    if (idx < 0)
        return;

    access_rule_free(&sess->iptv.rule[idx]);
    sess->iptv.num_of_rule--;
    for (; idx < sess->iptv.num_of_rule; idx++)
        sess->iptv.rule[idx] = sess->iptv.rule[idx + 1];
    memset(&sess->iptv.rule[sess->iptv.num_of_rule], 0, sizeof(sess->iptv.rule[0]));
    sess->iptv.rules_changed = true;
}

void smf_iptv_access_rule_set(smf_sess_t *sess, const char *id, bool allowed, char **flow, int num_of_flow)
{
    int idx, i;
    smf_iptv_access_rule_t *rule = NULL;

    ogs_assert(sess);
    ogs_assert(id);

    idx = access_rule_find(sess, id);
    if (idx < 0) {
        if (sess->iptv.num_of_rule >= SMF_IPTV_MAX_ACCESS_RULE) {
            ogs_error("More than %d Multicast Access Control rules of the PCF", SMF_IPTV_MAX_ACCESS_RULE);
            return;
        }
        idx = sess->iptv.num_of_rule++;
    } else {
        access_rule_free(&sess->iptv.rule[idx]);
    }

    rule = &sess->iptv.rule[idx];
    rule->id = ogs_strdup(id);
    ogs_assert(rule->id);
    rule->allowed = allowed;
    for (i = 0; i < num_of_flow && i < OGS_ARRAY_SIZE(rule->flow); i++) {
        rule->flow[rule->num_of_flow] = ogs_strdup(flow[i]);
        ogs_assert(rule->flow[rule->num_of_flow]);
        rule->num_of_flow++;
    }
    sess->iptv.rules_changed = true;
}

/*
 * A PCC rule for the IPTV service of the PDU session: its Traffic Control Data has mulAccCtrl and its flowInfos name the multicast
 * addresses of the channels that the 5G-RG may (ALLOWED) or may not (NOT_ALLOWED) receive; the rule has no QoS data and does not make a
 * QoS flow. The Traffic Control Data of such a rule that has no mulAccCtrl is NOT_ALLOWED, the default of the attribute.
 * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.6.1.
 */
bool smf_iptv_pcc_rule(smf_sess_t *sess,
        OpenAPI_sm_policy_decision_t *SmPolicyDecision, OpenAPI_pcc_rule_t *PccRule)
{
    OpenAPI_lnode_t *node = NULL;
    const char *TcId = NULL;
    OpenAPI_traffic_control_data_t *Tc = NULL;
    char *flow[OGS_MAX_NUM_OF_FLOW_IN_PCC_RULE];
    int num_of_flow = 0;
    bool allowed;

    if (!PccRule->pcc_rule_id || !PccRule->ref_tc_data || !PccRule->ref_tc_data->first ||
            !PccRule->ref_tc_data->first->data || !SmPolicyDecision->traff_cont_decs)
        return false;

    TcId = PccRule->ref_tc_data->first->data;
    OpenAPI_list_for_each(SmPolicyDecision->traff_cont_decs, node) {
        OpenAPI_map_t *TcMap = node->data;
        OpenAPI_traffic_control_data_t *TcData = TcMap ? TcMap->value : NULL;

        if (TcData && TcData->tc_id && strcmp(TcId, TcData->tc_id) == 0) {
            Tc = TcData;
            break;
        }
    }
    if (!Tc)
        return false;

    if (Tc->mul_acc_ctrl == OpenAPI_npcf_multicast_access_control_ALLOWED) {
        allowed = true;
    } else if (Tc->mul_acc_ctrl == OpenAPI_npcf_multicast_access_control_NOT_ALLOWED) {
        allowed = false;
    } else if (!PccRule->ref_qos_data && Tc->flow_status == OpenAPI_flow_status_NULL && smf_iptv_is_used_for(sess)) {
        allowed = false;
    } else {
        return false;
    }

    OpenAPI_list_for_each(PccRule->flow_infos, node) {
        OpenAPI_flow_information_t *FlowInformation = node->data;

        if (FlowInformation && FlowInformation->flow_description && num_of_flow < OGS_ARRAY_SIZE(flow))
            flow[num_of_flow++] = FlowInformation->flow_description;
    }
    smf_iptv_access_rule_set(sess, PccRule->pcc_rule_id, allowed, flow, num_of_flow);

    return true;
}

/* ---- the IP multicast groups of the rules --------------------------------------------------------------------------------- */

typedef struct group_set_s {
    bool                                    any;    /* any IP multicast address (a flow of no destination address) */
    int                                     num_of_info;
    ogs_pfcp_ip_multicast_addressing_info_t info[OGS_PFCP_MAX_NUM_OF_IP_MULTICAST_FLOW];
} group_set_t;

static int prefix_length(const uint32_t *mask, int words)
{
    int i, b, n = 0;

    for (i = 0; i < words; i++) {
        uint32_t m = be32toh(mask[i]);

        for (b = 31; b >= 0; b--) {
            if (!(m & (1u << b)))
                return n;
            n++;
        }
    }
    return n;
}

/* The source of an SSM flow: the Source IP Address IE of the flow, with the prefix length when the filter has a part of an address */
static void set_source(ogs_pfcp_ip_multicast_addressing_info_t *info, const ogs_ipfw_rule_t *rule, bool v6)
{
    ogs_pfcp_source_ip_address_t *addr = &info->source_ip_address[0].addr;
    int words = v6 ? 4 : 1, plen = prefix_length(rule->ip.src.mask, words);

    memset(addr, 0, sizeof(*addr));
    if (v6) {
        addr->v6 = 1;
        memcpy(addr->ipv6_addr, rule->ip.src.addr, OGS_IPV6_LEN);
        info->source_ip_address[0].len = 1 + OGS_IPV6_LEN;
    } else {
        addr->v4 = 1;
        addr->ipv4_addr = rule->ip.src.addr[0];
        info->source_ip_address[0].len = 1 + OGS_IPV4_LEN;
    }
    if (plen < (v6 ? 128 : 32)) {
        addr->mpl = 1;
        /* the mask or prefix length octet follows the address; in the encoder's structure it is after the IPv6 address */
        addr->mask_prefix_len = plen;
        info->source_ip_address[0].len += 1;
    }
    info->num_of_source_ip_address = 1;
}

/*
 * A flow of a Multicast Access Control PCC rule (flowInfos) names the multicast address(es) as the destination of the filter, the
 * source of an SSM flow as its source; "to any" is any IP multicast address.
 * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.6.1.
 */
static void group_set_add_flow(group_set_t *set, const char *flow_description)
{
    ogs_ipfw_rule_t rule;
    char *copy = ogs_strdup(flow_description);
    ogs_pfcp_ip_multicast_addressing_info_t *info = NULL;
    ogs_pfcp_ip_multicast_address_t *address = NULL;
    int i;

    ogs_assert(copy);
    memset(&rule, 0, sizeof(rule));
    if (ogs_ipfw_compile_rule(&rule, copy) != OGS_OK) {
        ogs_error("The flow description of a Multicast Access Control rule is not valid [%s]", flow_description);
        ogs_free(copy);
        return;
    }
    ogs_free(copy);

    if (!rule.ipv4_dst && !rule.ipv6_dst) {
        set->any = true;
        return;
    }

    if (set->num_of_info >= OGS_PFCP_MAX_NUM_OF_IP_MULTICAST_FLOW) {
        ogs_error("More than %d IP multicast flows in the rules of a PDR: [%s] is left out",
                OGS_PFCP_MAX_NUM_OF_IP_MULTICAST_FLOW, flow_description);
        return;
    }

    info = &set->info[set->num_of_info];
    memset(info, 0, sizeof(*info));
    address = &info->ip_multicast_address;

    if (rule.ipv4_dst) {
        uint32_t start = rule.ip.dst.addr[0] & rule.ip.dst.mask[0];
        uint32_t end = start | ~rule.ip.dst.mask[0];

        if ((be32toh(start) >> 28) != 0xe) {
            ogs_error("The destination of the flow [%s] is not an IPv4 multicast address", flow_description);
            return;
        }
        address->v4 = 1;
        address->s_ipv4_addr = start;
        info->ip_multicast_address_len = 1 + OGS_IPV4_LEN;
        if (end != start) {
            address->r = 1;
            address->e_ipv4_addr = end;
            info->ip_multicast_address_len += OGS_IPV4_LEN;
        }
        if (rule.ipv4_src)
            set_source(info, &rule, false);
    } else {
        uint32_t start[4], end[4];

        for (i = 0; i < 4; i++) {
            start[i] = rule.ip.dst.addr[i] & rule.ip.dst.mask[i];
            end[i] = start[i] | ~rule.ip.dst.mask[i];
        }
        if (((uint8_t *)start)[0] != 0xff) {
            ogs_error("The destination of the flow [%s] is not an IPv6 multicast address", flow_description);
            return;
        }
        address->v6 = 1;
        memcpy(address->s_ipv6_addr, start, OGS_IPV6_LEN);
        info->ip_multicast_address_len = 1 + OGS_IPV6_LEN;
        if (memcmp(start, end, sizeof(start)) != 0) {
            address->r = 1;
            memcpy(address->e_ipv6_addr, end, OGS_IPV6_LEN);
            info->ip_multicast_address_len += OGS_IPV6_LEN;
        }
        if (rule.ipv6_src)
            set_source(info, &rule, true);
    }
    set->num_of_info++;
}

/* The groups of the rules that allow, and of those that do not allow, the UE to join */
static void group_sets(smf_sess_t *sess, group_set_t *allow, group_set_t *deny)
{
    int i, j;

    memset(allow, 0, sizeof(*allow));
    memset(deny, 0, sizeof(*deny));

    for (i = 0; i < sess->iptv.num_of_rule; i++) {
        smf_iptv_access_rule_t *rule = &sess->iptv.rule[i];

        for (j = 0; j < rule->num_of_flow; j++)
            group_set_add_flow(rule->allowed ? allow : deny, rule->flow[j]);
    }

    /* Without a rule of the PCF the groups follow the configuration: allowed or, as the default of mulAccCtrl, not allowed */
    if (sess->iptv.num_of_rule == 0 && smf_iptv_config()->default_allow)
        allow->any = true;
}

/* ---- the N4 rules --------------------------------------------------------------------------------------------------------- */

static bool info_is_ip_version(const ogs_pfcp_ip_multicast_addressing_info_t *info, int version)
{
    return version == 4 ? info->ip_multicast_address.v4 : info->ip_multicast_address.v6;
}

static ogs_pfcp_far_t *control_far(smf_sess_t *sess, bool accept)
{
    ogs_pfcp_far_t *far = NULL;
    uint16_t action = accept ? OGS_PFCP_APPLY_ACTION_IPMA : OGS_PFCP_APPLY_ACTION_IPMD;
    int i;

    for (i = 0; i < sess->iptv.num_of_far; i++)
        if (sess->iptv.far[i]->apply_action == action)
            return sess->iptv.far[i];

    far = ogs_pfcp_far_add(&sess->pfcp);
    ogs_assert(far);
    far->apn = ogs_strdup(sess->session.name);
    ogs_assert(far->apn);
    /* the FAR of an IP multicast control rule has no destination: not the access or the core network */
    far->dst_if = OGS_PFCP_INTERFACE_UNKNOWN;
    far->apply_action = action;

    sess->iptv.far[sess->iptv.num_of_far++] = far;
    return far;
}

/* An uplink PDR for the IGMP or the MLD messages of the UE, with the F-TEID of the default QoS flow: the same N3 tunnel */
static ogs_pfcp_pdr_t *add_ul_pdr(smf_sess_t *sess, smf_bearer_t *qos_flow, int version, ogs_pfcp_far_t *far,
        int precedence, const group_set_t *groups)
{
    ogs_pfcp_pdr_t *pdr = NULL, *ref = qos_flow->ul_pdr;
    smf_iptv_config_t *cfg = smf_iptv_config();
    const char *predefined = version == 4 ? cfg->igmp_predefined_pdr : cfg->mld_predefined_pdr;
    int i;

    if (sess->iptv.num_of_pdr >= SMF_IPTV_MAX_PDR) {
        ogs_error("[%s] No room for another PDR of the IPTV service", sess->session.name);
        return NULL;
    }

    pdr = ogs_pfcp_pdr_add(&sess->pfcp);
    ogs_assert(pdr);
    pdr->apn = ogs_strdup(sess->session.name);
    ogs_assert(pdr->apn);

    pdr->src_if = OGS_PFCP_INTERFACE_ACCESS;
    pdr->src_if_type_presence = ref->src_if_type_presence;
    pdr->src_if_type = ref->src_if_type;
    pdr->outer_header_removal_len = ref->outer_header_removal_len;
    pdr->outer_header_removal = ref->outer_header_removal;
    pdr->f_teid = ref->f_teid;
    pdr->f_teid_len = ref->f_teid_len;
    pdr->precedence = precedence;

    if (predefined) {
        /* a pre-defined PDR matches the IPv6 Next Header 58 with the ICMP type of MLD */
        ogs_pfcp_pdr_activate_predefined_rules(pdr, predefined);
    } else {
        pdr->flow[0].fd = 1;
        pdr->flow[0].description = (char *)"permit out 2 from any to any";
        pdr->num_of_flow = 1;
    }

    ogs_pfcp_pdr_associate_far(pdr, far);
    if (sess->iptv.urr)
        ogs_pfcp_pdr_associate_urr(pdr, sess->iptv.urr);

    for (i = 0; groups && i < groups->num_of_info; i++) {
        ogs_pfcp_ip_multicast_addressing_info_t *flow = NULL;

        if (!info_is_ip_version(&groups->info[i], version))
            continue;
        flow = ogs_pfcp_pdr_add_ip_multicast_addressing_info(pdr);
        ogs_assert(flow);
        *flow = groups->info[i];
    }

    sess->iptv.pdr[sess->iptv.num_of_pdr++] = pdr;
    return pdr;
}

static int info_count(const group_set_t *set, int version)
{
    int i, n = 0;

    for (i = 0; i < set->num_of_info; i++)
        if (info_is_ip_version(&set->info[i], version))
            n++;
    return n;
}

/*
 * For the messages of one IP version: the PDRs, in the order of their precedence, of the groups that are not allowed (IP Multicast
 * Deny), of the groups that are (IP Multicast Accept) and of any other group (IP Multicast Deny): the UPF takes the first PDR that has
 * the group the UE asks for.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.25.
 */
static void provision_ul(smf_sess_t *sess, smf_bearer_t *qos_flow, int version, const group_set_t *allow, const group_set_t *deny)
{
    int precedence = SMF_IPTV_PDR_PRECEDENCE;

    if (deny->any) {
        add_ul_pdr(sess, qos_flow, version, control_far(sess, false), precedence, NULL);
        return;
    }
    if (info_count(deny, version))
        add_ul_pdr(sess, qos_flow, version, control_far(sess, false), precedence++, deny);

    if (allow->any) {
        add_ul_pdr(sess, qos_flow, version, control_far(sess, true), precedence, NULL);
        return;
    }
    if (info_count(allow, version))
        add_ul_pdr(sess, qos_flow, version, control_far(sess, true), precedence++, allow);

    add_ul_pdr(sess, qos_flow, version, control_far(sess, false), precedence, NULL);
}

/* The DL PDR of the IP multicast flows that are allowed, with the FAR and the QER of the default QoS flow: the same N3 tunnel */
static void provision_dl(smf_sess_t *sess, smf_bearer_t *qos_flow, const group_set_t *allow)
{
    ogs_pfcp_pdr_t *pdr = NULL;
    int i;

    if (!allow->any && allow->num_of_info == 0)
        return;
    if (sess->iptv.num_of_pdr >= SMF_IPTV_MAX_PDR) {
        ogs_error("[%s] No room for the DL PDR of the IPTV service", sess->session.name);
        return;
    }

    pdr = ogs_pfcp_pdr_add(&sess->pfcp);
    ogs_assert(pdr);
    pdr->apn = ogs_strdup(sess->session.name);
    ogs_assert(pdr->apn);
    pdr->src_if = OGS_PFCP_INTERFACE_CORE;
    pdr->src_if_type_presence = qos_flow->dl_pdr->src_if_type_presence;
    pdr->src_if_type = qos_flow->dl_pdr->src_if_type;
    pdr->precedence = SMF_IPTV_PDR_PRECEDENCE;

    ogs_pfcp_pdr_associate_far(pdr, qos_flow->dl_far);
    if (qos_flow->qer)
        ogs_pfcp_pdr_associate_qer(pdr, qos_flow->qer);

    if (allow->any) {
        ogs_pfcp_ip_multicast_addressing_info_t *flow = ogs_pfcp_pdr_add_ip_multicast_addressing_info(pdr);

        ogs_assert(flow);
        flow->ip_multicast_address.a = 1;
        flow->ip_multicast_address_len = 1;
    } else {
        for (i = 0; i < allow->num_of_info; i++) {
            ogs_pfcp_ip_multicast_addressing_info_t *flow = ogs_pfcp_pdr_add_ip_multicast_addressing_info(pdr);

            ogs_assert(flow);
            *flow = allow->info[i];
        }
    }

    sess->iptv.pdr[sess->iptv.num_of_pdr++] = pdr;
}

static void move_to_old(smf_sess_t *sess)
{
    smf_iptv_sess_t *iptv = &sess->iptv;
    int i;

    for (i = 0; i < iptv->num_of_pdr; i++)
        iptv->old_pdr[iptv->num_of_old_pdr++] = iptv->pdr[i];
    for (i = 0; i < iptv->num_of_far; i++)
        iptv->old_far[iptv->num_of_old_far++] = iptv->far[i];
    iptv->old_urr = iptv->urr;

    iptv->num_of_pdr = 0;
    iptv->num_of_far = 0;
    iptv->urr = NULL;
    memset(iptv->pdr, 0, sizeof(iptv->pdr));
    memset(iptv->far, 0, sizeof(iptv->far));
}

bool smf_iptv_provision(smf_sess_t *sess, smf_bearer_t *qos_flow)
{
    group_set_t allow, deny;

    ogs_assert(sess);
    ogs_assert(qos_flow);
    ogs_assert(qos_flow->ul_pdr);
    ogs_assert(qos_flow->dl_pdr);
    ogs_assert(qos_flow->dl_far);

    if (!smf_iptv_is_used_for(sess))
        return false;

    /* the rules that are there are replaced: a request that has both has the new ones with IDs that are not the old ones */
    move_to_old(sess);

    group_sets(sess, &allow, &deny);

    /*
     * Optionally a URR with the Reporting trigger "IP multicast join/leave", associated with the UL PDRs that control the IGMP and the
     * MLD traffic.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.25.
     */
    if (smf_iptv_config()->join_leave_report) {
        sess->iptv.urr = ogs_pfcp_urr_add(&sess->pfcp);
        ogs_assert(sess->iptv.urr);
        sess->iptv.urr->meas_method = OGS_PFCP_MEASUREMENT_METHOD_VOLUME;
        sess->iptv.urr->rep_triggers.ip_multicast_join_leave = 1;
    }

    if (sess->ipv4)
        provision_ul(sess, qos_flow, 4, &allow, &deny);
    if (sess->ipv6) {
        if (sess->pfcp_node->up_function_features.adpdp || !smf_iptv_config()->mld_predefined_pdr)
            provision_ul(sess, qos_flow, 6, &allow, &deny);
        else
            ogs_warn("[%s] The UPF has no ADPDP feature: no pre-defined PDR for MLD", sess->session.name);
    }
    provision_dl(sess, qos_flow, &allow);

    sess->iptv.rules_changed = false;
    return true;
}

void smf_iptv_commit(smf_sess_t *sess)
{
    smf_iptv_sess_t *iptv = &sess->iptv;
    int i;

    ogs_assert(sess);

    for (i = 0; i < iptv->num_of_old_pdr; i++)
        ogs_pfcp_pdr_remove(iptv->old_pdr[i]);
    for (i = 0; i < iptv->num_of_old_far; i++)
        ogs_pfcp_far_remove(iptv->old_far[i]);
    if (iptv->old_urr)
        ogs_pfcp_urr_remove(iptv->old_urr);

    iptv->num_of_old_pdr = 0;
    iptv->num_of_old_far = 0;
    iptv->old_urr = NULL;
    memset(iptv->old_pdr, 0, sizeof(iptv->old_pdr));
    memset(iptv->old_far, 0, sizeof(iptv->old_far));
}

void smf_iptv_rollback(smf_sess_t *sess)
{
    smf_iptv_sess_t *iptv = &sess->iptv;
    int i;

    ogs_assert(sess);

    for (i = 0; i < iptv->num_of_pdr; i++)
        ogs_pfcp_pdr_remove(iptv->pdr[i]);
    for (i = 0; i < iptv->num_of_far; i++)
        ogs_pfcp_far_remove(iptv->far[i]);
    if (iptv->urr)
        ogs_pfcp_urr_remove(iptv->urr);

    memcpy(iptv->pdr, iptv->old_pdr, sizeof(iptv->pdr));
    iptv->num_of_pdr = iptv->num_of_old_pdr;
    memcpy(iptv->far, iptv->old_far, sizeof(iptv->far));
    iptv->num_of_far = iptv->num_of_old_far;
    iptv->urr = iptv->old_urr;

    iptv->num_of_old_pdr = 0;
    iptv->num_of_old_far = 0;
    iptv->old_urr = NULL;
    memset(iptv->old_pdr, 0, sizeof(iptv->old_pdr));
    memset(iptv->old_far, 0, sizeof(iptv->old_far));
    iptv->rules_changed = true;
}

void smf_iptv_remove(smf_sess_t *sess)
{
    smf_iptv_sess_t *iptv = &sess->iptv;
    int i;

    ogs_assert(sess);

    for (i = 0; i < iptv->num_of_pdr; i++)
        ogs_pfcp_pdr_remove(iptv->pdr[i]);
    for (i = 0; i < iptv->num_of_far; i++)
        ogs_pfcp_far_remove(iptv->far[i]);
    if (iptv->urr)
        ogs_pfcp_urr_remove(iptv->urr);

    iptv->num_of_pdr = 0;
    iptv->num_of_far = 0;
    iptv->urr = NULL;
    memset(iptv->pdr, 0, sizeof(iptv->pdr));
    memset(iptv->far, 0, sizeof(iptv->far));

    smf_iptv_commit(sess);
}

void smf_iptv_sess_final(smf_sess_t *sess)
{
    int i;

    ogs_assert(sess);

    smf_iptv_remove(sess);
    for (i = 0; i < sess->iptv.num_of_rule; i++)
        access_rule_free(&sess->iptv.rule[i]);
    memset(&sess->iptv, 0, sizeof(sess->iptv));
}

/* ---- the joins and the leaves of the UE: to the PCF ------------------------------------------------------------------------- */

/*
 * The PCF subscribes to the reports of the joins and the leaves of a 5G-RG with the policy control request triggers 5G_RG_JOIN and
 * 5G_RG_LEAVE; a list that the PCF provides is the new complete list, one that it does not provide leaves the triggers as they are.
 * Basis: 3GPP TS 29.512 V19.7.0, clause 4.2.6.4.
 */
void smf_iptv_policy_triggers(smf_sess_t *sess, OpenAPI_sm_policy_decision_t *SmPolicyDecision)
{
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(sess);
    ogs_assert(SmPolicyDecision);

    if (!SmPolicyDecision->policy_ctrl_req_triggers)
        return;

    sess->iptv.rg_join_trigger = false;
    sess->iptv.rg_leave_trigger = false;
    OpenAPI_list_for_each(SmPolicyDecision->policy_ctrl_req_triggers, node) {
        OpenAPI_policy_control_request_trigger_e trigger = (OpenAPI_policy_control_request_trigger_e)(intptr_t)node->data;

        if (trigger == OpenAPI_policy_control_request_trigger__5G_RG_JOIN)
            sess->iptv.rg_join_trigger = true;
        else if (trigger == OpenAPI_policy_control_request_trigger__5G_RG_LEAVE)
            sess->iptv.rg_leave_trigger = true;
    }
}

static char *address_text(int family, const void *addr)
{
    char text[INET6_ADDRSTRLEN];

    if (!inet_ntop(family, addr, text, sizeof(text)))
        return NULL;
    return ogs_strdup(text);
}

/* One IpMulticastAddressInfo for each source of the flow, or one for the group alone */
static void add_flow(OpenAPI_list_t *list, const ogs_tlv_octet_t *group, const ogs_tlv_octet_t *sources, int max_sources)
{
    ogs_pfcp_decoded_ip_multicast_address_t decoded_group;
    int i, num_of_source = 0;
    bool v6;

    if (!group->presence || ogs_pfcp_parse_ip_multicast_address(&decoded_group, group) < 0)
        return;
    if (decoded_group.any || decoded_group.range) {
        /* IpMulticastAddressInfo names one address: a range or any group is not a flow that the UP function reports */
        ogs_warn("A join or leave of a range of IP multicast groups cannot be told to the PCF");
        return;
    }
    v6 = decoded_group.start.ipv6;

    for (i = 0; i < max_sources && sources[i].presence; i++) {
        ogs_pfcp_decoded_source_ip_address_t source;
        OpenAPI_ip_multicast_address_info_t *info = NULL;
        char *mul = NULL, *src = NULL;

        if (ogs_pfcp_parse_source_ip_address(&source, &sources[i]) < 0)
            continue;
        if (v6 ? !source.addr.ipv6 : !source.addr.ipv4)
            continue;
        mul = address_text(v6 ? AF_INET6 : AF_INET, v6 ? (void *)decoded_group.start.addr6 : (void *)&decoded_group.start.addr);
        src = address_text(v6 ? AF_INET6 : AF_INET, v6 ? (void *)source.addr.addr6 : (void *)&source.addr.addr);
        if (!mul || !src) {
            ogs_free(mul);
            ogs_free(src);
            continue;
        }
        info = v6 ? OpenAPI_ip_multicast_address_info_create(NULL, NULL, src, mul) :
                    OpenAPI_ip_multicast_address_info_create(src, mul, NULL, NULL);
        ogs_assert(info);
        OpenAPI_list_add(list, info);
        num_of_source++;
    }

    if (num_of_source == 0) {
        OpenAPI_ip_multicast_address_info_t *info = NULL;
        char *mul = address_text(v6 ? AF_INET6 : AF_INET, v6 ? (void *)decoded_group.start.addr6 : (void *)&decoded_group.start.addr);

        if (!mul)
            return;
        info = v6 ? OpenAPI_ip_multicast_address_info_create(NULL, NULL, NULL, mul) :
                    OpenAPI_ip_multicast_address_info_create(NULL, mul, NULL, NULL);
        ogs_assert(info);
        OpenAPI_list_add(list, info);
    }
}

OpenAPI_list_t *smf_iptv_report_flows(const ogs_pfcp_tlv_usage_report_session_report_request_t *report, bool join)
{
    OpenAPI_list_t *list = NULL;
    int i;

    ogs_assert(report);

    list = OpenAPI_list_create();
    ogs_assert(list);

    for (i = 0; i < OGS_ARRAY_SIZE(report->join_ip_muticast_information); i++) {
        if (join && report->join_ip_muticast_information[i].presence)
            add_flow(list, &report->join_ip_muticast_information[i].ip_multicast_address,
                    report->join_ip_muticast_information[i].source_ip_address,
                    OGS_ARRAY_SIZE(report->join_ip_muticast_information[i].source_ip_address));
        if (!join && report->leave_ip_muticast_information[i].presence)
            add_flow(list, &report->leave_ip_muticast_information[i].ip_multicast_address,
                    report->leave_ip_muticast_information[i].source_ip_address,
                    OGS_ARRAY_SIZE(report->leave_ip_muticast_information[i].source_ip_address));
    }

    if (list->count == 0) {
        OpenAPI_list_free(list);
        return NULL;
    }
    return list;
}

void smf_iptv_mul_addr_infos_free(OpenAPI_list_t *infos)
{
    OpenAPI_lnode_t *node = NULL;

    if (!infos)
        return;
    OpenAPI_list_for_each(infos, node)
        OpenAPI_ip_multicast_address_info_free(node->data);
    OpenAPI_list_free(infos);
}

/*
 * The usage report of the UPF with the join and leave IP multicast information: the SMF detects that a 5G-RG has joined or left
 * IP multicast groups and tells the PCF, when the PCF has subscribed to it.
 * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.4.2.
 */
bool smf_iptv_report_join_leave(smf_sess_t *sess, const ogs_pfcp_tlv_usage_report_session_report_request_t *report)
{
    bool has_join = false, has_leave = false;
    int i;

    ogs_assert(sess);
    ogs_assert(report);

    for (i = 0; i < OGS_ARRAY_SIZE(report->join_ip_muticast_information); i++) {
        if (report->join_ip_muticast_information[i].presence)
            has_join = true;
        if (report->leave_ip_muticast_information[i].presence)
            has_leave = true;
    }
    if (!has_join && !has_leave)
        return false;

    if (has_join && sess->iptv.rg_join_trigger)
        smf_sbi_send_smpolicycontrol_ip_multicast_report(sess, true, smf_iptv_report_flows(report, true));
    if (has_leave && sess->iptv.rg_leave_trigger)
        smf_sbi_send_smpolicycontrol_ip_multicast_report(sess, false, smf_iptv_report_flows(report, false));
    return true;
}
