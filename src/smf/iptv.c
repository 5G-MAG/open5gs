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

#include "iptv.h"
#include "mbs-assoc.h"
#include "npcf-build.h"
#include "pfcp-path.h"
#include "sbi-path.h"

#define MAX_NUM_OF_RULE 32

/* A PCC rule with Multicast Access Control */
typedef struct rule_s {
    ogs_lnode_t     lnode;
    char            *id;
    char            *tc_id;             /* of its Traffic Control Data */
    bool            allowed;
    bool            own_qos;            /* it has a QoS flow of its own */
    uint32_t        precedence;
    int             num_of_channel;
    ogs_pfcp_ip_multicast_flow_t channel[OGS_MAX_NUM_OF_FLOW_IN_PCC_RULE];
    bool            failed;             /* the PCF is to be told that it is not active */
} rule_t;

/* A Traffic Control Data with Multicast Access Control: a later decision can have a PCC rule that refers to it, without it */
typedef struct control_s {
    ogs_lnode_t     lnode;
    char            *id;
    bool            allowed;
} control_t;

/* A PDR, which has the channels of the PCC rules that are alike */
typedef struct entry_s {
    ogs_lnode_t     lnode;

    enum {
        ENTRY_IGMP,                     /* uplink, the joins and leaves */
        ENTRY_MLD,
        ENTRY_DATA,                     /* downlink */
        ENTRY_DROP,                     /* downlink, the data that the UE has from an MBS session */
    } kind;
    bool            allowed;
    bool            reported;           /* with the URR */
    uint32_t        precedence;
    ogs_pfcp_qer_id_t qer_id;           /* 0: none */
    int             num_of_channel;     /* 0: any */
    ogs_pfcp_ip_multicast_flow_t channel[OGS_PFCP_MAX_IP_MULTICAST_FLOW];

    ogs_pfcp_pdr_t  *pdr;
    enum {
        ENTRY_INSTALLED = 0,
        ENTRY_CREATING,                 /* the UPF has not answered yet */
        ENTRY_CHANGING,
        ENTRY_REMOVING,
    } state;
    int             num_of_old_channel; /* those that the UPF has while the state is ENTRY_CHANGING */
    ogs_pfcp_ip_multicast_flow_t old_channel[OGS_PFCP_MAX_IP_MULTICAST_FLOW];
} entry_t;

struct smf_iptv_s {
    ogs_list_t      control_list;
    ogs_list_t      rule_list;
    ogs_list_t      entry_list;
    bool            join_trigger, leave_trigger;    /* 5G_RG_JOIN and 5G_RG_LEAVE are provisioned */

    ogs_pfcp_far_t  *accept_far, *deny_far, *drop_far;
    ogs_pfcp_urr_t  *urr;
    bool            fars_installed;     /* and the URR */
    uint32_t        xid;                /* the request that is not answered, 0 if there is none */
    bool            refused;            /* the last one, for the rules that there still are */
};

/* === The configuration ================================================ */

int smf_iptv_parse_config(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t iter;

    ogs_assert(parent);

    ogs_yaml_iter_recurse(parent, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter);

        ogs_assert(key);
        if (!strcmp(key, "enabled")) {
            smf_self()->iptv.enabled = ogs_yaml_iter_bool(&iter);
        } else if (!strcmp(key, "mld_rule")) {
            const char *value = ogs_yaml_iter_value(&iter);

            if (!value || !strlen(value) || strlen(value) >= sizeof(smf_self()->iptv.mld_rule)) {
                ogs_error("smf.iptv.mld_rule is not the name of a predefined rule");
                return OGS_ERROR;
            }
            ogs_cpystrn(smf_self()->iptv.mld_rule, value, sizeof(smf_self()->iptv.mld_rule));
        } else {
            ogs_warn("unknown key `smf.iptv.%s`", key);
        }
    }
    return OGS_OK;
}

/* === The PCC rules ==================================================== */

static smf_iptv_t *iptv_of(smf_sess_t *sess)
{
    if (!sess->iptv) {
        sess->iptv = ogs_calloc(1, sizeof(*sess->iptv));
        ogs_assert(sess->iptv);
        ogs_list_init(&sess->iptv->control_list);
        ogs_list_init(&sess->iptv->rule_list);
        ogs_list_init(&sess->iptv->entry_list);
    }
    return sess->iptv;
}

static control_t *control_find(smf_iptv_t *iptv, const char *id)
{
    control_t *control = NULL;

    ogs_list_for_each(&iptv->control_list, control)
        if (!strcmp(control->id, id))
            return control;
    return NULL;
}

static void control_remove(smf_iptv_t *iptv, control_t *control)
{
    ogs_list_remove(&iptv->control_list, control);
    ogs_free(control->id);
    ogs_free(control);
}

static rule_t *rule_find(smf_iptv_t *iptv, const char *id)
{
    rule_t *rule = NULL;

    ogs_list_for_each(&iptv->rule_list, rule)
        if (!strcmp(rule->id, id))
            return rule;
    return NULL;
}

static void rule_remove(smf_iptv_t *iptv, rule_t *rule)
{
    ogs_list_remove(&iptv->rule_list, rule);
    ogs_free(rule->id);
    if (rule->tc_id)
        ogs_free(rule->tc_id);
    ogs_free(rule);
}

static void *decision_find(OpenAPI_list_t *map, const char *id)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(map, node) {
        OpenAPI_map_t *entry = node->data;

        if (entry && entry->key && !strcmp(entry->key, id))
            return entry->value;
    }
    return NULL;
}

/* TS 29.512 V19.8.0 table 5.6.2.10-1 has NOT_ALLOWED as the value of an absent mulAccCtrl */
static bool is_allowed(const OpenAPI_traffic_control_data_t *data)
{
    return data->mul_acc_ctrl == OpenAPI_npcf_multicast_access_control_ALLOWED;
}

static void take_control(smf_sess_t *sess, const char *id, const OpenAPI_traffic_control_data_t *data)
{
    control_t *control = sess->iptv ? control_find(sess->iptv, id) : NULL;

    if (!data) {
        if (control)
            control_remove(sess->iptv, control);
        return;
    }
    if (!control) {
        if (data->mul_acc_ctrl == OpenAPI_npcf_multicast_access_control_NULL)
            return;
        if (ogs_list_count(&iptv_of(sess)->control_list) == MAX_NUM_OF_RULE) {
            ogs_error("Traffic Control Data [%s] is one too many with Multicast Access Control", id);
            return;
        }
        control = ogs_calloc(1, sizeof(*control));
        ogs_assert(control);
        control->id = ogs_strdup(id);
        ogs_assert(control->id);
        ogs_list_add(&sess->iptv->control_list, control);
    }
    control->allowed = is_allowed(data);
}

void smf_iptv_take_decision(smf_sess_t *sess, OpenAPI_sm_policy_decision_t *decision)
{
    OpenAPI_lnode_t *node = NULL;
    rule_t *rule = NULL;

    ogs_assert(sess);
    ogs_assert(decision);

    if (!smf_self()->iptv.enabled)
        return;

    if (decision->policy_ctrl_req_triggers) {
        bool join = false, leave = false;

        OpenAPI_list_for_each(decision->policy_ctrl_req_triggers, node) {
            OpenAPI_policy_control_request_trigger_e trigger = (intptr_t)node->data;

            join |= trigger == OpenAPI_policy_control_request_trigger__5G_RG_JOIN;
            leave |= trigger == OpenAPI_policy_control_request_trigger__5G_RG_LEAVE;
        }
        if (join || leave || sess->iptv) {
            iptv_of(sess)->join_trigger = join;
            sess->iptv->leave_trigger = leave;
        }
    }
    OpenAPI_list_for_each(decision->traff_cont_decs, node) {
        OpenAPI_map_t *entry = node->data;

        if (entry && entry->key)
            take_control(sess, entry->key, entry->value);
    }
    if (!sess->iptv)
        return;
    /* an empty decision, which can be the answer to the report of the failure, is no reason to ask the UPF again */
    if (decision->pcc_rules || decision->traff_cont_decs || decision->qos_decs)
        sess->iptv->refused = false;
    ogs_list_for_each(&sess->iptv->rule_list, rule) {
        control_t *control = rule->tc_id ? control_find(sess->iptv, rule->tc_id) : NULL;

        if (control)
            rule->allowed = control->allowed;
    }
}

static bool is_full_mask(const uint32_t *mask, int len)
{
    int i;

    for (i = 0; i < len / 4; i++)
        if (mask[i] != 0xffffffff)
            return false;
    return true;
}

/* The multicast address of a flowDescription such as "permit out ip from 192.0.2.1 to 232.1.1.1" */
static bool read_channel(ogs_pfcp_ip_multicast_flow_t *channel, char *description)
{
    ogs_ipfw_rule_t ipfw;
    ogs_ip_t group, source;
    bool has_source;
    int len;

    memset(&ipfw, 0, sizeof(ipfw));
    if (!description || ogs_ipfw_compile_rule(&ipfw, description) != OGS_OK)
        return false;
    memset(&group, 0, sizeof(group));
    memset(&source, 0, sizeof(source));
    if (ipfw.ipv4_dst) {
        len = OGS_IPV4_LEN;
        group.ipv4 = source.ipv4 = 1;
        group.addr = ipfw.ip.dst.addr[0];
        source.addr = ipfw.ip.src.addr[0];
        has_source = ipfw.ipv4_src;
        if ((be32toh(group.addr) & 0xf0000000) != 0xe0000000)
            return false;
    } else if (ipfw.ipv6_dst) {
        len = OGS_IPV6_LEN;
        group.ipv6 = source.ipv6 = 1;
        memcpy(group.addr6, ipfw.ip.dst.addr, OGS_IPV6_LEN);
        memcpy(source.addr6, ipfw.ip.src.addr, OGS_IPV6_LEN);
        has_source = ipfw.ipv6_src;
        if (((uint8_t *)group.addr6)[0] != 0xff)
            return false;
    } else {
        return false;
    }
    group.len = source.len = len;
    if (!is_full_mask(ipfw.ip.dst.mask, len) || (has_source && !is_full_mask(ipfw.ip.src.mask, len)))
        return false;
    ogs_pfcp_ip_multicast_flow_set(channel, &group, has_source ? &source : NULL);
    return true;
}

static void read_channels(rule_t *rule, OpenAPI_list_t *flow_infos)
{
    OpenAPI_lnode_t *node = NULL;

    rule->num_of_channel = 0;
    OpenAPI_list_for_each(flow_infos, node) {
        OpenAPI_flow_information_t *info = node->data;

        if (rule->num_of_channel == OGS_ARRAY_SIZE(rule->channel)) {
            ogs_error("PCC rule [%s] has more than %d multicast channels", rule->id, rule->num_of_channel);
            break;
        }
        if (info && read_channel(&rule->channel[rule->num_of_channel], info->flow_description))
            rule->num_of_channel++;
        else
            ogs_error("PCC rule [%s] has a flow that is not a multicast channel [%s]", rule->id,
                    info && info->flow_description ? info->flow_description : "");
    }
}

/* The QoS that the rule refers to is not that of the default QoS flow (TS 23.503 V19.8.0 clause 6.1.3.2.4) */
static bool has_own_qos(smf_sess_t *sess, OpenAPI_sm_policy_decision_t *decision, OpenAPI_pcc_rule_t *pcc_rule)
{
    OpenAPI_qos_data_t *qos = NULL;

    if (!pcc_rule->ref_qos_data || !pcc_rule->ref_qos_data->first || !pcc_rule->ref_qos_data->first->data)
        return false;
    qos = decision_find(decision->qos_decs, pcc_rule->ref_qos_data->first->data);
    if (!qos || (qos->is_def_qos_flow_indication && qos->def_qos_flow_indication))
        return false;
    return (qos->is__5qi && qos->_5qi != sess->session.qos.index) ||
        (qos->arp && qos->arp->priority_level != sess->session.qos.arp.priority_level);
}

bool smf_iptv_take_rule(smf_sess_t *sess, OpenAPI_sm_policy_decision_t *decision, OpenAPI_map_t *entry)
{
    OpenAPI_pcc_rule_t *pcc_rule = NULL;
    control_t *control = NULL;
    const char *tc_id = NULL;
    rule_t *rule = NULL;

    ogs_assert(sess);
    ogs_assert(decision);
    ogs_assert(entry);

    if (!smf_self()->iptv.enabled || !entry->key)
        return false;
    rule = sess->iptv ? rule_find(sess->iptv, entry->key) : NULL;
    pcc_rule = entry->value;
    if (!pcc_rule) {
        bool own_qos = false;

        if (!rule)
            return false;
        own_qos = rule->own_qos;
        rule_remove(sess->iptv, rule);
        return !own_qos;
    }

    if (pcc_rule->ref_tc_data && pcc_rule->ref_tc_data->first)
        tc_id = pcc_rule->ref_tc_data->first->data;
    control = tc_id && sess->iptv ? control_find(sess->iptv, tc_id) : NULL;
    if (!rule) {
        if (!control)
            return false;
        if (ogs_list_count(&sess->iptv->rule_list) == MAX_NUM_OF_RULE) {
            ogs_error("PCC rule [%s] is one too many with Multicast Access Control", entry->key);
            return true;
        }
        rule = ogs_calloc(1, sizeof(*rule));
        ogs_assert(rule);
        rule->id = ogs_strdup(entry->key);
        ogs_assert(rule->id);
        ogs_list_add(&sess->iptv->rule_list, rule);
        sess->iptv->refused = false;
    }

    /* what is not in a PCC rule that is modified has not changed */
    if (tc_id) {
        if (rule->tc_id)
            ogs_free(rule->tc_id);
        rule->tc_id = ogs_strdup(tc_id);
        ogs_assert(rule->tc_id);
    }
    if (control)
        rule->allowed = control->allowed;
    if (pcc_rule->is_precedence)
        rule->precedence = pcc_rule->precedence;
    if (pcc_rule->flow_infos)
        read_channels(rule, pcc_rule->flow_infos);
    if (pcc_rule->ref_qos_data)
        rule->own_qos = has_own_qos(sess, decision, pcc_rule);
    return !rule->allowed || !rule->own_qos;
}

/* A PCC rule that is not active (TS 29.512 V19.8.0 clause 4.2.4.15) */
static void report_failed_rules(smf_sess_t *sess, OpenAPI_failure_code_e failure_code)
{
    smf_npcf_smpolicycontrol_rule_report_t *report = NULL;
    rule_t *rule = NULL;

    ogs_list_for_each(&sess->iptv->rule_list, rule) {
        if (!rule->failed)
            continue;
        ogs_warn("PCC rule [%s] with Multicast Access Control is not active", rule->id);
        rule->failed = false;
        if (!PCF_SM_POLICY_ASSOCIATED(sess))
            continue;
        if (!report) {
            report = ogs_calloc(1, sizeof(*report));
            ogs_assert(report);
            report->status = OpenAPI_rule_status_INACTIVE;
            report->failure_code = failure_code;
        }
        report->rule_id[report->num_of_rule++] = ogs_strdup(rule->id);
        if (report->num_of_rule == OGS_ARRAY_SIZE(report->rule_id)) {
            ogs_expect(OGS_OK == smf_sbi_discover_and_send(OpenAPI_service_name_npcf_smpolicycontrol, NULL,
                        smf_npcf_smpolicycontrol_build_update, sess, NULL, 0, report));
            report = NULL;
        }
    }
    if (report)
        ogs_expect(OGS_OK == smf_sbi_discover_and_send(OpenAPI_service_name_npcf_smpolicycontrol, NULL,
                    smf_npcf_smpolicycontrol_build_update, sess, NULL, 0, report));
}

/* === The PDRs that the PCC rules ask for ============================== */

static bool has_channel(const ogs_pfcp_ip_multicast_flow_t *list, int num, const ogs_pfcp_ip_multicast_flow_t *channel)
{
    int i;

    for (i = 0; i < num; i++)
        if (!memcmp(&list[i], channel, sizeof(*channel)))
            return true;
    return false;
}

static bool is_like(const entry_t *a, const entry_t *b)
{
    return a->kind == b->kind && a->allowed == b->allowed && a->reported == b->reported &&
        a->precedence == b->precedence && a->qer_id == b->qer_id && !a->num_of_channel == !b->num_of_channel;
}

/* Adds \p channel, NULL for any, to the PDR of \p like, or to another one when it is full */
static void want(ogs_list_t *wanted, const entry_t *like, const ogs_pfcp_ip_multicast_flow_t *channel)
{
    entry_t *entry = NULL;

    ogs_list_for_each(wanted, entry)
        if (channel && entry->num_of_channel && is_like(entry, &(entry_t){
                    .kind = like->kind, .allowed = like->allowed, .reported = like->reported,
                    .precedence = like->precedence, .qer_id = like->qer_id, .num_of_channel = 1 })) {
            if (has_channel(entry->channel, entry->num_of_channel, channel))
                return;
            if (entry->num_of_channel < OGS_ARRAY_SIZE(entry->channel))
                break;
        }
    if (!entry) {
        entry = ogs_memdup(like, sizeof(*like));
        ogs_assert(entry);
        ogs_list_add(wanted, entry);
    }
    if (channel)
        entry->channel[entry->num_of_channel++] = *channel;
}

static bool is_ipv6(const ogs_pfcp_ip_multicast_flow_t *channel)
{
    return channel->group.start.ipv6;
}

static ogs_pfcp_qer_id_t qer_of(smf_sess_t *sess, const rule_t *rule)
{
    smf_bearer_t *qos_flow = rule->own_qos ? smf_qos_flow_find_by_pcc_rule_id(sess, rule->id) : NULL;

    /* until the QoS flow is there, or if it is refused, the data goes on that of the default QoS rule */
    if (!qos_flow)
        qos_flow = smf_default_bearer_in_sess(sess);
    return qos_flow && qos_flow->qer ? qos_flow->qer->id : 0;
}

/* [Implementation-defined] Jaime (UPV): the data of a channel that is also a multicast MBS session which the UE joined with NAS is
 * not delivered over the PDU session: the UE has it from the MBS session. TS 23.247 has no relation between both. */
static void want_mbs_dropped(smf_sess_t *sess, ogs_list_t *wanted)
{
    smf_mbs_assoc_t *assoc = NULL;
    rule_t *rule = NULL;
    int i;

    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(assoc->mbs_sess_id);
        ogs_pfcp_ip_multicast_flow_t channel;
        const ogs_ip_t *group = NULL, *source = NULL;
        int family;

        if (!mbs_sess || !mbs_sess->ssm || assoc->leaving || assoc->outside)
            continue;
        group = &mbs_sess->ssm->dest_ip_addr;
        source = &mbs_sess->ssm->src_ip_addr;
        family = group->ipv6 ? AF_INET6 : AF_INET;
        ogs_pfcp_ip_multicast_flow_set(&channel, group, source);
        ogs_list_for_each(&sess->iptv->rule_list, rule)
            for (i = 0; rule->allowed && i < rule->num_of_channel; i++)
                if (ogs_pfcp_ip_multicast_flow_match(&rule->channel[i], family,
                            group->ipv6 ? (void *)group->addr6 : (void *)&group->addr,
                            group->ipv6 ? (void *)source->addr6 : (void *)&source->addr))
                    want(wanted, &(entry_t){ .kind = ENTRY_DROP }, &channel);
    }
}

static void make_wanted(smf_sess_t *sess, ogs_list_t *wanted)
{
    smf_iptv_t *iptv = sess->iptv;
    bool ipv4 = sess->ipv4 != NULL, ipv6 = sess->ipv6 != NULL, reported = iptv->join_trigger || iptv->leave_trigger;
    rule_t *rule = NULL;
    int i;

    ogs_list_init(wanted);
    if (ogs_list_empty(&iptv->rule_list))
        return;

    ogs_list_for_each(&iptv->rule_list, rule) {
        for (i = 0; i < rule->num_of_channel; i++) {
            const ogs_pfcp_ip_multicast_flow_t *channel = &rule->channel[i];
            entry_t like = {
                .kind = is_ipv6(channel) ? ENTRY_MLD : ENTRY_IGMP,
                .allowed = rule->allowed,
                .reported = rule->allowed && reported,
                .precedence = rule->precedence,
            };

            if (is_ipv6(channel) ? !ipv6 : !ipv4)
                continue;
            want(wanted, &like, channel);
            if (!rule->allowed)
                continue;
            like.kind = ENTRY_DATA;
            like.reported = false;
            like.qer_id = qer_of(sess, rule);
            want(wanted, &like, channel);
        }
    }
    want_mbs_dropped(sess, wanted);
    /* what no PCC rule allows is denied: the messages of the UE do not go to N6 either */
    if (ipv4)
        want(wanted, &(entry_t){ .kind = ENTRY_IGMP, .precedence = OGS_PFCP_DEFAULT_PDR_PRECEDENCE - 1 }, NULL);
    if (ipv6)
        want(wanted, &(entry_t){ .kind = ENTRY_MLD, .precedence = OGS_PFCP_DEFAULT_PDR_PRECEDENCE - 1 }, NULL);
}

/* === The PFCP rules =================================================== */

static ogs_pfcp_far_t *add_far(smf_sess_t *sess, uint16_t apply_action)
{
    ogs_pfcp_far_t *far = ogs_pfcp_far_add(&sess->pfcp);

    ogs_assert(far);
    far->apply_action = apply_action;
    /* it forwards nothing: it is not one of the FARs that the changes of the user plane are for */
    far->dst_if = OGS_PFCP_INTERFACE_UNKNOWN;
    return far;
}

static bool add_fars(smf_sess_t *sess)
{
    smf_iptv_t *iptv = sess->iptv;

    if (iptv->accept_far)
        return true;
    if (ogs_pool_avail(&sess->pfcp.far_id_pool) < 3 + ogs_list_count(&sess->bearer_list) || !ogs_pool_avail(&sess->pfcp.urr_id_pool))
        return false;
    iptv->accept_far = add_far(sess, OGS_PFCP_APPLY_ACTION_IPMA);
    iptv->deny_far = add_far(sess, OGS_PFCP_APPLY_ACTION_IPMD);
    iptv->drop_far = add_far(sess, OGS_PFCP_APPLY_ACTION_DROP);
    iptv->urr = ogs_pfcp_urr_add(&sess->pfcp);
    ogs_assert(iptv->urr);
    iptv->urr->meas_method = OGS_PFCP_MEASUREMENT_METHOD_EVENT;
    iptv->urr->rep_triggers.ip_multicast_join_leave = 1;
    return true;
}

static void remove_fars(smf_iptv_t *iptv)
{
    if (!iptv->accept_far)
        return;
    ogs_pfcp_far_remove(iptv->accept_far);
    ogs_pfcp_far_remove(iptv->deny_far);
    ogs_pfcp_far_remove(iptv->drop_far);
    ogs_pfcp_urr_remove(iptv->urr);
    iptv->accept_far = iptv->deny_far = iptv->drop_far = NULL;
    iptv->urr = NULL;
    iptv->fars_installed = false;
}

/* The PDR of an uplink entry has the F-TEID of the PDU session, and any QFI: the UE may send its messages on any QoS flow */
static void set_uplink(smf_sess_t *sess, entry_t *entry)
{
    static const char igmp[] = "permit out 2 from any to assigned";
    ogs_pfcp_pdr_t *pdr = entry->pdr;

    pdr->src_if = OGS_PFCP_INTERFACE_ACCESS;
    pdr->outer_header_removal_len = 1;
    pdr->outer_header_removal.description = OGS_PFCP_OUTER_HEADER_REMOVAL_GTPU_UDP_IP;
    ogs_assert(OGS_OK == ogs_pfcp_sockaddr_to_f_teid(sess->local_ul_addr, sess->local_ul_addr6, &pdr->f_teid, &pdr->f_teid_len));
    pdr->f_teid.teid = sess->local_ul_teid;
    if (entry->kind == ENTRY_IGMP) {
        pdr->flow[0].fd = 1;
        pdr->flow[0].description = ogs_strdup(igmp);
        ogs_assert(pdr->flow[0].description);
        pdr->num_of_flow = 1;
    } else {
        pdr->predefined_rule[0] = ogs_strdup(smf_self()->iptv.mld_rule);
        ogs_assert(pdr->predefined_rule[0]);
    }
    ogs_pfcp_pdr_associate_far(pdr, entry->allowed ? sess->iptv->accept_far : sess->iptv->deny_far);
    if (entry->reported)
        ogs_pfcp_pdr_associate_urr(pdr, sess->iptv->urr);
}

/* That of a downlink one has the tunnel of the PDU session, which the default QoS flow has the FAR of */
static bool set_downlink(smf_sess_t *sess, entry_t *entry)
{
    smf_bearer_t *qos_flow = smf_default_bearer_in_sess(sess);
    ogs_pfcp_pdr_t *pdr = entry->pdr;

    if (!qos_flow || !qos_flow->dl_far)
        return false;
    pdr->src_if = OGS_PFCP_INTERFACE_CORE;
    pdr->src_if_type_presence = true;
    pdr->src_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N6;
    if (entry->kind == ENTRY_DROP) {
        ogs_pfcp_pdr_associate_far(pdr, sess->iptv->drop_far);
        return true;
    }
    ogs_pfcp_pdr_associate_far(pdr, qos_flow->dl_far);
    if (qos_flow->urr)
        ogs_pfcp_pdr_associate_urr(pdr, qos_flow->urr);
    if (entry->qer_id) {
        ogs_pfcp_qer_t *qer = ogs_pfcp_qer_find(&sess->pfcp, entry->qer_id);

        ogs_assert(qer);
        ogs_pfcp_pdr_associate_qer(pdr, qer);
    }
    return true;
}

/* A PDR does not own the descriptions of its flows */
static void pdr_remove(ogs_pfcp_pdr_t *pdr)
{
    if (pdr->num_of_flow)
        ogs_free(pdr->flow[0].description);
    ogs_pfcp_pdr_remove(pdr);
}

static bool add_pdr(smf_sess_t *sess, entry_t *entry)
{
    /* those that a new QoS flow and the forwarding of data in a handover need are left */
    if (ogs_pfcp_pdr_avail(&sess->pfcp) <= ogs_list_count(&sess->bearer_list) + 3)
        return false;
    entry->pdr = ogs_pfcp_pdr_add(&sess->pfcp);
    ogs_assert(entry->pdr);
    entry->pdr->apn = ogs_strdup(sess->session.name);
    ogs_assert(entry->pdr->apn);
    entry->pdr->precedence = entry->precedence;
    ogs_pfcp_pdr_set_ip_multicast(entry->pdr, entry->channel, entry->num_of_channel);
    if (entry->kind == ENTRY_IGMP || entry->kind == ENTRY_MLD) {
        set_uplink(sess, entry);
    } else if (!set_downlink(sess, entry)) {
        pdr_remove(entry->pdr);
        entry->pdr = NULL;
        return false;
    }
    return true;
}

static void entry_remove(smf_iptv_t *iptv, entry_t *entry)
{
    ogs_list_remove(&iptv->entry_list, entry);
    pdr_remove(entry->pdr);
    ogs_free(entry);
}

/* Some channel of \p rule is in \p entry */
static bool is_in(const rule_t *rule, const entry_t *entry)
{
    int i;

    if (rule->allowed != entry->allowed || rule->precedence != entry->precedence || entry->kind == ENTRY_DROP)
        return false;
    for (i = 0; i < rule->num_of_channel; i++)
        if (has_channel(entry->channel, entry->num_of_channel, &rule->channel[i]))
            return true;
    return false;
}

static void entry_failed(smf_iptv_t *iptv, const entry_t *entry)
{
    rule_t *rule = NULL;

    ogs_list_for_each(&iptv->rule_list, rule)
        rule->failed |= is_in(rule, entry);
}

/* === The requests to the UPF ========================================== */

static bool is_served(smf_sess_t *sess)
{
    return sess->pfcp_node && sess->pfcp_node->up_function_features.iptv;
}

bool smf_iptv_has_rules(smf_sess_t *sess)
{
    ogs_assert(sess);

    return sess->iptv && !ogs_list_empty(&sess->iptv->rule_list);
}

void smf_iptv_update(smf_sess_t *sess)
{
    rule_t *rule = NULL;

    ogs_assert(sess);

    if (!sess->iptv || sess->iptv->xid || sess->iptv->refused || !sess->upf_n4_seid)
        return;
    if (!is_served(sess)) {
        if (!smf_iptv_has_rules(sess))
            return;
        ogs_error("The UPF of the PDU session has no support of IPTV");
        ogs_list_for_each(&sess->iptv->rule_list, rule)
            rule->failed = true;
        sess->iptv->refused = true;
        report_failed_rules(sess, OpenAPI_failure_code_NF_MAL);
        return;
    }
    ogs_expect(OGS_OK == smf_5gc_pfcp_send_iptv_request(sess));
}

ogs_pkbuf_t *smf_iptv_build_n4_request(uint8_t type, smf_sess_t *sess, ogs_pfcp_xact_t *xact)
{
    smf_iptv_t *iptv = NULL;
    ogs_pfcp_message_t *message = NULL;
    ogs_pfcp_session_modification_request_t *req = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_list_t wanted;
    entry_t *entry = NULL, *other = NULL, *next = NULL;
    int num_of_create = 0, num_of_update = 0, num_of_remove = 0;
    bool no_room = false;

    ogs_assert(sess);
    ogs_assert(xact);
    iptv = sess->iptv;
    ogs_assert(iptv);

    make_wanted(sess, &wanted);

    message = ogs_calloc(1, sizeof(*message));
    ogs_assert(message);
    req = &message->pfcp_session_modification_request;
    ogs_pfcp_pdrbuf_init();

    /* what the UPF has: it stays, with the same channels or with others, or it goes */
    ogs_list_for_each(&iptv->entry_list, entry) {
        ogs_list_for_each(&wanted, other)
            if (is_like(entry, other))
                break;
        /* a QoS flow that was released took its QER with it, and the identifier may be that of another one */
        if (entry->qer_id && !entry->pdr->qer)
            other = NULL;
        if (!other) {
            entry->state = ENTRY_REMOVING;
            req->remove_pdr[num_of_remove].presence = 1;
            req->remove_pdr[num_of_remove].pdr_id.presence = 1;
            req->remove_pdr[num_of_remove].pdr_id.u16 = entry->pdr->id;
            num_of_remove++;
            continue;
        }
        if (entry->num_of_channel != other->num_of_channel ||
                memcmp(entry->channel, other->channel, entry->num_of_channel * sizeof(entry->channel[0]))) {
            entry->state = ENTRY_CHANGING;
            entry->num_of_old_channel = entry->num_of_channel;
            memcpy(entry->old_channel, entry->channel, sizeof(entry->channel));
            entry->num_of_channel = other->num_of_channel;
            memcpy(entry->channel, other->channel, sizeof(entry->channel));
            ogs_pfcp_pdr_set_ip_multicast(entry->pdr, entry->channel, entry->num_of_channel);
            ogs_pfcp_build_update_pdr(&req->update_pdr[num_of_update], num_of_update, entry->pdr, OGS_PFCP_MODIFY_IP_MULTICAST);
            num_of_update++;
        }
        ogs_list_remove(&wanted, other);
        ogs_free(other);
    }
    ogs_list_for_each_safe(&wanted, next, entry) {
        ogs_list_remove(&wanted, entry);
        if (!add_fars(sess) || !add_pdr(sess, entry)) {
            entry_failed(iptv, entry);
            ogs_free(entry);
            no_room = true;
            continue;
        }
        entry->state = ENTRY_CREATING;
        ogs_list_add(&iptv->entry_list, entry);
        /* the buffers of the new PDRs follow those of the PDRs that change */
        ogs_pfcp_build_create_pdr(&req->create_pdr[num_of_create], num_of_update + num_of_create, entry->pdr);
        num_of_create++;
    }
    if (num_of_create && !iptv->fars_installed) {
        ogs_pfcp_build_create_far(&req->create_far[0], 0, iptv->accept_far);
        ogs_pfcp_build_create_far(&req->create_far[1], 1, iptv->deny_far);
        ogs_pfcp_build_create_far(&req->create_far[2], 2, iptv->drop_far);
        ogs_pfcp_build_create_urr(&req->create_urr[0], 0, iptv->urr);
    }

    if (no_room) {
        /* the removals may leave room */
        rule_t *rule = NULL;

        iptv->refused = !num_of_remove;
        if (iptv->refused)
            report_failed_rules(sess, OpenAPI_failure_code_RES_LIM);
        ogs_list_for_each(&iptv->rule_list, rule)
            rule->failed = false;
    }
    if (num_of_create || num_of_update || num_of_remove) {
        iptv->xid = xact->xid;
        message->h.type = type;
        pkbuf = ogs_pfcp_build_msg(message);
        ogs_expect(pkbuf);
    }
    ogs_pfcp_pdrbuf_clear();
    ogs_free(message);
    return pkbuf;
}

/* The FARs and the URR stay until the PDU session ends */
void smf_iptv_n4_answered(smf_sess_t *sess, uint32_t xid, bool accepted)
{
    smf_iptv_t *iptv = NULL;
    entry_t *entry = NULL, *next = NULL;

    ogs_assert(sess);

    iptv = sess->iptv;
    if (!iptv || iptv->xid != xid)
        return;
    iptv->xid = 0;
    ogs_list_for_each_safe(&iptv->entry_list, next, entry) {
        if (accepted) {
            iptv->fars_installed = true;
            if (entry->state == ENTRY_REMOVING) {
                entry_remove(iptv, entry);
                continue;
            }
        } else if (entry->state == ENTRY_CREATING) {
            entry_failed(iptv, entry);
            entry_remove(iptv, entry);
            continue;
        } else if (entry->state == ENTRY_CHANGING) {
            entry_failed(iptv, entry);
            entry->num_of_channel = entry->num_of_old_channel;
            memcpy(entry->channel, entry->old_channel, sizeof(entry->channel));
            ogs_pfcp_pdr_set_ip_multicast(entry->pdr, entry->channel, entry->num_of_channel);
        }
        entry->state = ENTRY_INSTALLED;
    }
    if (!accepted) {
        /* it is not asked for again until something changes */
        iptv->refused = true;
        if (!iptv->fars_installed)
            remove_fars(iptv);
        report_failed_rules(sess, OpenAPI_failure_code_NF_MAL);
    }
}

void smf_iptv_restored(smf_sess_t *sess)
{
    entry_t *entry = NULL;

    ogs_assert(sess);

    if (!sess->iptv)
        return;
    sess->iptv->xid = 0;
    sess->iptv->fars_installed = sess->iptv->accept_far != NULL;
    ogs_list_for_each(&sess->iptv->entry_list, entry)
        entry->state = ENTRY_INSTALLED;     /* one that was being removed is so again by smf_iptv_update() */
}

void smf_iptv_remove(smf_sess_t *sess)
{
    control_t *control = NULL, *next_control = NULL;
    rule_t *rule = NULL, *next_rule = NULL;
    entry_t *entry = NULL, *next = NULL;

    ogs_assert(sess);

    if (!sess->iptv)
        return;
    ogs_list_for_each_safe(&sess->iptv->control_list, next_control, control)
        control_remove(sess->iptv, control);
    ogs_list_for_each_safe(&sess->iptv->entry_list, next, entry)
        entry_remove(sess->iptv, entry);
    ogs_list_for_each_safe(&sess->iptv->rule_list, next_rule, rule)
        rule_remove(sess->iptv, rule);
    remove_fars(sess->iptv);
    ogs_free(sess->iptv);
    sess->iptv = NULL;
}

/* === The joins and leaves ============================================= */

static void add_to_report(smf_npcf_smpolicycontrol_multicast_report_t *report, const ogs_pfcp_ip_multicast_flow_t *flow)
{
    int i = 0;

    do {
        if (report->num_of_flow == OGS_ARRAY_SIZE(report->flow))
            return;
        report->flow[report->num_of_flow].group = flow->group.start;
        report->flow[report->num_of_flow].has_source = flow->num_of_source > 0;
        if (flow->num_of_source)
            report->flow[report->num_of_flow].source = flow->source[i].addr;
        report->num_of_flow++;
    } while (++i < flow->num_of_source);
}

/* TS 29.512 V19.8.0 clause C.3.4.2: “the SMF shall send an HTTP POST message as defined in clause 4.2.4.2 and include the "5G_RG_JOIN" or "5G_RG_LEAVE" within the "repPolicyCtrlReqTriggers" attribute respectively and the received one or more IP multicast addressing information within the "mulAddrInfos" attribute.” The joins and the leaves go in requests of their own, as mulAddrInfos does not tell them apart. */
static void send_report(smf_sess_t *sess, smf_npcf_smpolicycontrol_multicast_report_t *report)
{
    if (!report->num_of_flow || !PCF_SM_POLICY_ASSOCIATED(sess)) {
        ogs_free(report);
        return;
    }
    ogs_expect(OGS_OK == smf_sbi_discover_and_send(OpenAPI_service_name_npcf_smpolicycontrol, NULL,
                smf_npcf_smpolicycontrol_build_multicast_update, sess, NULL, 0, report));
}

bool smf_iptv_take_report(smf_sess_t *sess, uint32_t urr_id, ogs_pfcp_tlv_usage_report_session_report_request_t *usage)
{
    smf_npcf_smpolicycontrol_multicast_report_t *join = NULL, *leave = NULL;
    ogs_pfcp_ip_multicast_flow_t flow;
    uint16_t offending = 0;
    int i;

    ogs_assert(sess);
    ogs_assert(usage);

    if (!sess->iptv || !sess->iptv->urr || sess->iptv->urr->id != urr_id)
        return false;

    join = ogs_calloc(1, sizeof(*join));
    ogs_assert(join);
    join->join = true;
    leave = ogs_calloc(1, sizeof(*leave));
    ogs_assert(leave);
    for (i = 0; i < OGS_ARRAY_SIZE(usage->join_ip_muticast_information) && usage->join_ip_muticast_information[i].presence; i++)
        if (ogs_pfcp_parse_ip_multicast_flow(&flow, &usage->join_ip_muticast_information[i].ip_multicast_address,
                    usage->join_ip_muticast_information[i].source_ip_address, &offending) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
            add_to_report(join, &flow);
        else
            ogs_error("The UPF reports a join that is not valid, IE [%d]", offending);
    for (i = 0; i < OGS_ARRAY_SIZE(usage->leave_ip_muticast_information) && usage->leave_ip_muticast_information[i].presence; i++)
        if (ogs_pfcp_parse_ip_multicast_flow(&flow, &usage->leave_ip_muticast_information[i].ip_multicast_address,
                    usage->leave_ip_muticast_information[i].source_ip_address, &offending) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
            add_to_report(leave, &flow);
        else
            ogs_error("The UPF reports a leave that is not valid, IE [%d]", offending);

    if (!sess->iptv->join_trigger)
        join->num_of_flow = 0;
    if (!sess->iptv->leave_trigger)
        leave->num_of_flow = 0;
    send_report(sess, leave);
    send_report(sess, join);
    return true;
}
