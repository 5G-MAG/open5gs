/*
 * 5G VN group communication of the SMF, without N6-based forwarding. The UPF has one internal interface ("5G VN Internal"), and the
 * forwarding in the UPF takes two steps. The packets of a group member that are for the group go to the internal interface (the
 * FAR names it, with the Network Instance that represents the group); the PDRs that have the internal interface as their Source
 * Interface detect the packet there and forward it to the member it is for.
 */

#include "context.h"
#include "vn-group.h"

static smf_vn_config_t config;

smf_vn_config_t *smf_vn_config(void)
{
    return &config;
}

void smf_vn_config_final(void)
{
    int i;

    for (i = 0; i < config.num_of_group; i++) {
        ogs_free(config.group[i].id);
        ogs_free(config.group[i].dnn);
        ogs_free(config.group[i].network_instance);
    }
    memset(&config, 0, sizeof(config));
}

/*
 * smf.vn_group: a list of 5G VN groups, each with an id, the dnn of its PDU sessions, optionally their s_nssai (sst and sd), and
 * optionally the network_instance that represents the group in the N4 rules (default: the id).
 */
int smf_vn_parse_config(ogs_yaml_iter_t *iter)
{
    ogs_yaml_iter_t array, item;

    smf_vn_config_final();

    ogs_yaml_iter_recurse(iter, &array);
    do {
        const char *id = NULL, *dnn = NULL, *ni = NULL, *sst = NULL, *sd = NULL;
        smf_vn_group_t *group = NULL;

        OGS_YAML_ARRAY_NEXT(&array, &item);
        while (ogs_yaml_iter_next(&item)) {
            const char *key = ogs_yaml_iter_key(&item);

            ogs_assert(key);
            if (!strcmp(key, "id")) {
                id = ogs_yaml_iter_value(&item);
            } else if (!strcmp(key, "dnn")) {
                dnn = ogs_yaml_iter_value(&item);
            } else if (!strcmp(key, "network_instance")) {
                ni = ogs_yaml_iter_value(&item);
            } else if (!strcmp(key, "s_nssai")) {
                ogs_yaml_iter_t s_nssai_iter;

                ogs_yaml_iter_recurse(&item, &s_nssai_iter);
                while (ogs_yaml_iter_next(&s_nssai_iter)) {
                    const char *k = ogs_yaml_iter_key(&s_nssai_iter);

                    ogs_assert(k);
                    if (!strcmp(k, "sst"))
                        sst = ogs_yaml_iter_value(&s_nssai_iter);
                    else if (!strcmp(k, "sd"))
                        sd = ogs_yaml_iter_value(&s_nssai_iter);
                    else
                        ogs_warn("unknown key `smf.vn_group.s_nssai.%s`", k);
                }
            } else {
                ogs_error("unknown key `smf.vn_group.%s`", key);
                return OGS_ERROR;
            }
        }

        if (!id || !*id || !dnn || !*dnn) {
            ogs_error("A `smf.vn_group` entry in '%s' has no id or no dnn", ogs_app()->file);
            return OGS_ERROR;
        }
        if (config.num_of_group >= SMF_VN_MAX_GROUP) {
            ogs_error("More than %d smf.vn_group in '%s'", SMF_VN_MAX_GROUP, ogs_app()->file);
            return OGS_ERROR;
        }

        group = &config.group[config.num_of_group++];
        group->id = ogs_strdup(id);
        group->dnn = ogs_strdup(dnn);
        group->network_instance = ogs_strdup(ni && *ni ? ni : id);
        if (sst) {
            group->has_s_nssai = true;
            group->s_nssai.sst = atoi(sst);
            if (sd)
                group->s_nssai.sd = ogs_s_nssai_sd_from_string(sd);
            else
                group->s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
        }
    } while (ogs_yaml_iter_type(&array) == YAML_SEQUENCE_NODE);

    return OGS_OK;
}

const smf_vn_group_t *smf_vn_group_of(smf_sess_t *sess)
{
    int i;

    ogs_assert(sess);

    if (sess->epc || !sess->session.name)
        return NULL;

    for (i = 0; i < config.num_of_group; i++) {
        const smf_vn_group_t *group = &config.group[i];

        if (ogs_strcasecmp(group->dnn, sess->session.name) != 0)
            continue;
        if (group->has_s_nssai && (group->s_nssai.sst != sess->s_nssai.sst || group->s_nssai.sd.v != sess->s_nssai.sd.v))
            continue;
        return group;
    }
    return NULL;
}

/* ---- the N4 rules --------------------------------------------------------------------------------------------------------- */

static const char *flow_add(smf_sess_t *sess, ogs_pfcp_pdr_t *pdr, const char *fmt, ...)
{
    smf_vn_sess_t *vn = &sess->vn;
    char text[128];
    va_list ap;

    if (vn->num_of_flow >= SMF_VN_MAX_FLOW_TEXT || pdr->num_of_flow >= OGS_MAX_NUM_OF_FLOW_IN_PDR) {
        ogs_error("[%s] No room for another SDF filter of the 5G VN group", sess->session.name);
        return NULL;
    }

    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);

    vn->flow[vn->num_of_flow] = ogs_strdup(text);
    ogs_assert(vn->flow[vn->num_of_flow]);
    pdr->flow[pdr->num_of_flow].fd = 1;
    pdr->flow[pdr->num_of_flow].description = vn->flow[vn->num_of_flow];
    pdr->num_of_flow++;
    vn->num_of_flow++;
    return vn->flow[vn->num_of_flow - 1];
}

static void address_text(int family, const uint32_t *addr, char *buf, size_t size)
{
    if (family == AF_INET)
        inet_ntop(AF_INET, addr, buf, size);
    else
        inet_ntop(AF_INET6, addr, buf, size);
}

/* The DNN is the Network Instance of the PDR of the traffic that comes in from the UE, the group is that of the PDR at the internal interface */
static ogs_pfcp_pdr_t *add_pdr(smf_sess_t *sess, smf_bearer_t *qos_flow, ogs_pfcp_interface_t src_if, const char *network_instance,
        ogs_pfcp_far_t *far, bool uplink)
{
    smf_vn_sess_t *vn = &sess->vn;
    ogs_pfcp_pdr_t *pdr = NULL, *ref = qos_flow->ul_pdr;

    if (vn->num_of_pdr >= SMF_VN_MAX_PDR) {
        ogs_error("[%s] No room for another PDR of the 5G VN group", sess->session.name);
        return NULL;
    }

    pdr = ogs_pfcp_pdr_add(&sess->pfcp);
    ogs_assert(pdr);
    pdr->apn = ogs_strdup(network_instance);
    ogs_assert(pdr->apn);
    pdr->src_if = src_if;
    pdr->precedence = SMF_VN_PDR_PRECEDENCE;

    if (uplink) {
        /* the tunnel of the PDU session: the same N3 F-TEID as the PDR of the default QoS flow */
        pdr->src_if_type_presence = ref->src_if_type_presence;
        pdr->src_if_type = ref->src_if_type;
        pdr->outer_header_removal_len = ref->outer_header_removal_len;
        pdr->outer_header_removal = ref->outer_header_removal;
        pdr->f_teid = ref->f_teid;
        pdr->f_teid_len = ref->f_teid_len;
    }

    ogs_pfcp_pdr_associate_far(pdr, far);
    if (qos_flow->qer)
        ogs_pfcp_pdr_associate_qer(pdr, qos_flow->qer);

    vn->pdr[vn->num_of_pdr++] = pdr;
    return pdr;
}

/* The multicast and broadcast addresses that a group member may send to and receive from, as SDF filters of the PDR */
static void flow_add_group_addresses(smf_sess_t *sess, ogs_pfcp_pdr_t *pdr, int family)
{
    if (family == AF_INET) {
        flow_add(sess, pdr, "permit out ip from any to 224.0.0.0/4");
        flow_add(sess, pdr, "permit out ip from any to 255.255.255.255");
    } else {
        flow_add(sess, pdr, "permit out ip from any to ff00::/8");
    }
}

/* The addresses of the UEs of the group: the address ranges of the PDU sessions of its DNN */
static void flow_add_group_subnets(smf_sess_t *sess, ogs_pfcp_pdr_t *pdr, int family)
{
    ogs_pfcp_subnet_t *subnet = NULL;

    ogs_list_for_each(&ogs_pfcp_self()->subnet_list, subnet) {
        char buf[INET6_ADDRSTRLEN];

        /* a subnet without a DNN serves every DNN */
        if (subnet->family != family || (subnet->dnn[0] && ogs_strcasecmp(subnet->dnn, sess->session.name) != 0))
            continue;
        address_text(family, subnet->sub.sub, buf, sizeof(buf));
        flow_add(sess, pdr, "permit out ip from any to %s/%d", buf, subnet->prefixlen);
    }
}

/*
 * The IGMP and MLD messages of the member are for the UPF to terminate, so that it knows which IP multicast groups the members join,
 * with the source of a Source Specific Multicast request, and exchanges the PIM signalling that follows from it: an UL PDR of a precedence
 * before that of the PDR of the group, with a FAR that has IP Multicast Accept and no group of its own, because the Multicast Access Control
 * does not apply to a 5G VN group (a member may receive any multicast traffic of its DNN and S-NSSAI). The rules are those of the IPTV
 * service for the IGMP and the MLD messages (an SDF filter on the IP protocol 2, the pre-defined PDR of MLD) and are given to a UPF that
 * has the IPTV feature.
 * Basis: 3GPP TS 23.501 V19.9.0, clause 5.8.2.13.3.1; 3GPP TS 29.244 V19.6.0, clause 5.25.
 */
static void provision_membership(smf_sess_t *sess, smf_bearer_t *qos_flow, int family)
{
    smf_vn_sess_t *vn = &sess->vn;
    ogs_pfcp_pdr_t *pdr = NULL;
    smf_iptv_config_t *cfg = smf_iptv_config();
    /* the pre-defined PDR of MLD is smf.iptv.mld_predefined_pdr, "mld" when the section is not there */
    const char *mld = cfg->mld_predefined_pdr ? cfg->mld_predefined_pdr : "mld";

    if (!sess->pfcp_node->up_function_features.iptv)
        return;
    if (family == AF_INET6 && !sess->pfcp_node->up_function_features.adpdp) {
        ogs_warn("[%s] The UPF has no ADPDP feature: no pre-defined PDR for the MLD messages of the member of the 5G VN group",
                sess->session.name);
        return;
    }

    if (!vn->control_far) {
        vn->control_far = ogs_pfcp_far_add(&sess->pfcp);
        ogs_assert(vn->control_far);
        vn->control_far->apn = ogs_strdup(sess->session.name);
        ogs_assert(vn->control_far->apn);
        /* the FAR of an IP multicast control rule has no destination */
        vn->control_far->dst_if = OGS_PFCP_INTERFACE_UNKNOWN;
        vn->control_far->apply_action = OGS_PFCP_APPLY_ACTION_IPMA;
    }

    pdr = add_pdr(sess, qos_flow, OGS_PFCP_INTERFACE_ACCESS, sess->session.name, vn->control_far, true);
    if (!pdr)
        return;
    pdr->precedence = SMF_VN_PDR_PRECEDENCE - 1;
    if (family == AF_INET)
        flow_add(sess, pdr, "permit out 2 from any to any");
    else
        ogs_pfcp_pdr_activate_predefined_rules(pdr, mld);
}

/*
 * For one IP version of the session: the UL PDR that sends the traffic of the group to the internal interface, and the DL PDRs at the
 * internal interface, one for the unicast traffic to this UE and one for the multicast and the broadcast traffic.
 */
static void provision_family(smf_sess_t *sess, smf_bearer_t *qos_flow, int family)
{
    smf_vn_sess_t *vn = &sess->vn;
    ogs_pfcp_pdr_t *ul = NULL, *dl = NULL, *dl_group = NULL;
    ogs_pfcp_ue_ip_t *ue_ip = family == AF_INET ? sess->ipv4 : sess->ipv6;
    char buf[INET6_ADDRSTRLEN];

    provision_membership(sess, qos_flow, family);

    ul = add_pdr(sess, qos_flow, OGS_PFCP_INTERFACE_ACCESS, sess->session.name, vn->far, true);
    if (!ul)
        return;
    flow_add_group_subnets(sess, ul, family);
    flow_add_group_addresses(sess, ul, family);

    dl = add_pdr(sess, qos_flow, OGS_PFCP_SRC_INTERFACE_5G_VN_INTERNAL, vn->group->network_instance, qos_flow->dl_far, false);
    if (!dl)
        return;
    address_text(family, ue_ip->addr, buf, sizeof(buf));
    if (family == AF_INET)
        flow_add(sess, dl, "permit out ip from any to %s", buf);
    else
        flow_add(sess, dl, "permit out ip from any to %s/64", buf);

    dl_group = add_pdr(sess, qos_flow, OGS_PFCP_SRC_INTERFACE_5G_VN_INTERNAL, vn->group->network_instance, qos_flow->dl_far, false);
    if (!dl_group)
        return;
    flow_add_group_addresses(sess, dl_group, family);
    /*
     * A broadcast or multicast packet reaches every member but its source, and the lookup goes on after this PDR.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 8.2.130.
     */
    dl_group->carry_on.presence = true;
    dl_group->carry_on.priueai = 1;
    dl_group->carry_on.dcaroni = 1;
}

bool smf_vn_provision(smf_sess_t *sess, smf_bearer_t *qos_flow)
{
    smf_vn_sess_t *vn = NULL;
    const smf_vn_group_t *group = NULL;

    ogs_assert(sess);
    ogs_assert(qos_flow);
    ogs_assert(qos_flow->ul_pdr);
    ogs_assert(qos_flow->dl_pdr);
    ogs_assert(qos_flow->dl_far);

    group = smf_vn_group_of(sess);
    if (!group)
        return false;

    if (HOME_ROUTED_ROAMING_IN_VSMF(sess) || HOME_ROUTED_ROAMING_IN_HSMF(sess)) {
        ogs_warn("[%s] 5G VN group communication is not provided for a home routed PDU session", sess->session.name);
        return false;
    }

    /*
     * The SMF instructs the UPF to forward the traffic of a 5G VN group if the UPF has indicated the support of it.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.23.1.
     */
    if (!sess->pfcp_node || !sess->pfcp_node->up_function_features.gcom) {
        ogs_warn("[%s] The UPF has no GCOM feature: no rules for the 5G VN group [%s]", sess->session.name, group->id);
        return false;
    }

    smf_vn_remove(sess);
    vn = &sess->vn;
    vn->group = group;

    /* the packets of the member that are for the group go to the UPF internal interface, to the group by its Network Instance */
    vn->far = ogs_pfcp_far_add(&sess->pfcp);
    ogs_assert(vn->far);
    vn->far->apn = ogs_strdup(group->network_instance);
    ogs_assert(vn->far->apn);
    vn->far->dst_if = OGS_PFCP_DST_INTERFACE_5G_VN_INTERNAL;
    vn->far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;

    if (sess->ipv4)
        provision_family(sess, qos_flow, AF_INET);
    if (sess->ipv6)
        provision_family(sess, qos_flow, AF_INET6);

    return true;
}

void smf_vn_remove(smf_sess_t *sess)
{
    smf_vn_sess_t *vn = NULL;
    int i;

    ogs_assert(sess);
    vn = &sess->vn;

    for (i = 0; i < vn->num_of_pdr; i++)
        ogs_pfcp_pdr_remove(vn->pdr[i]);
    if (vn->far)
        ogs_pfcp_far_remove(vn->far);
    if (vn->control_far)
        ogs_pfcp_far_remove(vn->control_far);
    for (i = 0; i < vn->num_of_flow; i++)
        ogs_free(vn->flow[i]);

    memset(vn, 0, sizeof(*vn));
}
