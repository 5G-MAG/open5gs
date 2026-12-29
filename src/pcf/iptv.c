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

#include <arpa/inet.h>

#include "context.h"
#include "iptv.h"

/* A multicast channel of the Multicast Access Control information: the group, its source when it has one, and the status */
typedef struct channel_s {
    char    *src;
    char    *group;
    bool    allowed;
} channel_t;

typedef struct channels_s {
    int         num;
    int         size;
    channel_t   *item;
} channels_t;

static void channels_clear(channels_t *channels)
{
    int i;

    for (i = 0; i < channels->num; i++) {
        if (channels->item[i].src)
            ogs_free(channels->item[i].src);
        ogs_free(channels->item[i].group);
    }
    if (channels->item)
        ogs_free(channels->item);
    memset(channels, 0, sizeof(*channels));
}

/* A channel that a configuration gives another status than an earlier one has is not allowed */
static void channels_add(channels_t *channels, const char *src, const char *group, bool allowed)
{
    int i;

    for (i = 0; i < channels->num; i++) {
        channel_t *channel = &channels->item[i];

        if (strcmp(channel->group, group) == 0 &&
                ((!channel->src && !src) || (channel->src && src && strcmp(channel->src, src) == 0))) {
            channel->allowed = channel->allowed && allowed;
            return;
        }
    }

    if (channels->num == channels->size) {
        channels->size = channels->size ? channels->size * 2 : 16;
        channels->item = ogs_realloc(channels->item, channels->size * sizeof(channel_t));
        ogs_assert(channels->item);
    }
    channels->item[channels->num].src = src ? ogs_strdup(src) : NULL;
    channels->item[channels->num].group = ogs_strdup(group);
    ogs_assert(channels->item[channels->num].group);
    channels->item[channels->num].allowed = allowed;
    channels->num++;
}

static char *flow_description(const char *src, const char *group)
{
    char *text = ogs_msprintf("permit out ip from %s to %s", src ? src : "any", group);

    ogs_assert(text);
    return text;
}

/* The rules of the channels of one status, OGS_MAX_NUM_OF_FLOW_IN_PCC_RULE flows each */
static void rules_add(pcf_iptv_rules_t *rules, const channels_t *channels, bool allowed)
{
    pcf_iptv_rule_t *rule = NULL;
    int i, count = 0;

    for (i = 0; i < channels->num; i++) {
        const channel_t *channel = &channels->item[i];

        if (channel->allowed != allowed)
            continue;
        if (!rule || rule->num_of_flow == OGS_MAX_NUM_OF_FLOW_IN_PCC_RULE) {
            rules->rule = ogs_realloc(rules->rule, (rules->num_of_rule + 1) * sizeof(pcf_iptv_rule_t));
            ogs_assert(rules->rule);
            rule = &rules->rule[rules->num_of_rule++];
            memset(rule, 0, sizeof(*rule));
            rule->id = ogs_msprintf("iptv-%s-%d", allowed ? "allowed" : "notallowed", ++count);
            ogs_assert(rule->id);
            rule->allowed = allowed;
        }
        rule->flow[rule->num_of_flow++] = flow_description(channel->src, channel->group);
    }
}

/*
 * The channel of an entry of the Multicast Access Control information: its addresses are the multicast addresses of the channel and the
 * source of each. Only FULLY_ALLOWED allows the channel; with PREVIEW_ALLOWED the user is allowed once a preview begins, not before.
 * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.6.1.
 */
void pcf_iptv_rules_from_config(pcf_iptv_rules_t *rules, const OpenAPI_list_t *configs)
{
    channels_t channels;
    OpenAPI_lnode_t *node = NULL, *entry = NULL;

    ogs_assert(rules);
    pcf_iptv_rules_clear(rules);
    memset(&channels, 0, sizeof(channels));

    OpenAPI_list_for_each((OpenAPI_list_t *)configs, node) {
        OpenAPI_iptv_config_data_t *config = node->data;

        if (!config)
            continue;
        OpenAPI_list_for_each(config->multi_acc_ctrls, entry) {
            OpenAPI_map_t *map = entry->data;
            OpenAPI_multicast_access_control_t *control = map ? map->value : NULL;
            bool allowed;

            if (!control)
                continue;
            allowed = control->acc_status == OpenAPI_access_right_status_FULLY_ALLOWED;
            if (control->multicast_v4_addr)
                channels_add(&channels, control->src_ipv4_addr, control->multicast_v4_addr, allowed);
            if (control->multicast_v6_addr)
                channels_add(&channels, control->src_ipv6_addr, control->multicast_v6_addr, allowed);
        }
    }

    /* separate PCC rules for the channels that are allowed and those that are not */
    rules_add(rules, &channels, true);
    rules_add(rules, &channels, false);
    channels_clear(&channels);
}

bool pcf_iptv_rules_find(const pcf_iptv_rules_t *rules, const char *src, const char *group, bool *allowed)
{
    char *text = NULL;
    int i, j;
    bool found = false;

    ogs_assert(rules);
    ogs_assert(group);

    text = flow_description(src, group);
    for (i = 0; i < rules->num_of_rule && !found; i++) {
        for (j = 0; j < rules->rule[i].num_of_flow; j++) {
            if (strcmp(rules->rule[i].flow[j], text) == 0) {
                if (allowed)
                    *allowed = rules->rule[i].allowed;
                found = true;
                break;
            }
        }
    }
    ogs_free(text);
    return found;
}

static bool rules_have(const pcf_iptv_rules_t *rules, const char *id)
{
    int i;

    for (i = 0; i < rules->num_of_rule; i++)
        if (strcmp(rules->rule[i].id, id) == 0)
            return true;
    return false;
}

static void tc_decs_add(OpenAPI_sm_policy_decision_t *decision, const char *id, OpenAPI_traffic_control_data_t *tc)
{
    OpenAPI_map_t *map = NULL;

    if (!decision->traff_cont_decs) {
        decision->traff_cont_decs = OpenAPI_list_create();
        ogs_assert(decision->traff_cont_decs);
    }
    map = OpenAPI_map_create((char *)id, tc);
    ogs_assert(map);
    OpenAPI_list_add(decision->traff_cont_decs, map);
}

/*
 * A PCC rule for the channels of one status and the Traffic Control Data instance that it refers to: mulAccCtrl says whether the flows
 * are allowed (the gate function is not used, so there is no flowStatus), and the rule has no QoS data, as it makes no QoS flow.
 * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.6.1.
 */
void pcf_iptv_rules_to_decision(const pcf_iptv_rules_t *rules, const pcf_iptv_rules_t *old,
        OpenAPI_list_t *pcc_rules, OpenAPI_sm_policy_decision_t *decision)
{
    int i, j;
    OpenAPI_map_t *map = NULL;

    ogs_assert(rules);
    ogs_assert(pcc_rules);
    ogs_assert(decision);

    for (i = 0; i < rules->num_of_rule; i++) {
        const pcf_iptv_rule_t *rule = &rules->rule[i];
        OpenAPI_pcc_rule_t *PccRule = ogs_calloc(1, sizeof(*PccRule));
        OpenAPI_traffic_control_data_t *Tc = ogs_calloc(1, sizeof(*Tc));

        ogs_assert(PccRule);
        ogs_assert(Tc);

        PccRule->pcc_rule_id = rule->id;
        PccRule->is_precedence = true;
        PccRule->precedence = rule->allowed ? PCF_IPTV_PRECEDENCE_ALLOWED : PCF_IPTV_PRECEDENCE_NOT_ALLOWED;
        PccRule->flow_infos = OpenAPI_list_create();
        ogs_assert(PccRule->flow_infos);
        for (j = 0; j < rule->num_of_flow; j++) {
            OpenAPI_flow_information_t *Flow = ogs_calloc(1, sizeof(*Flow));

            ogs_assert(Flow);
            Flow->flow_description = rule->flow[j];
            Flow->flow_direction = OpenAPI_flow_direction_DOWNLINK;
            OpenAPI_list_add(PccRule->flow_infos, Flow);
        }
        PccRule->ref_tc_data = OpenAPI_list_create();
        ogs_assert(PccRule->ref_tc_data);
        OpenAPI_list_add(PccRule->ref_tc_data, rule->id);
        map = OpenAPI_map_create(rule->id, PccRule);
        ogs_assert(map);
        OpenAPI_list_add(pcc_rules, map);

        Tc->tc_id = rule->id;
        Tc->mul_acc_ctrl = rule->allowed ? OpenAPI_npcf_multicast_access_control_ALLOWED :
                OpenAPI_npcf_multicast_access_control_NOT_ALLOWED;
        tc_decs_add(decision, rule->id, Tc);
    }

    /* what the earlier decision had and this one has not: removed */
    for (i = 0; old && i < old->num_of_rule; i++) {
        if (rules_have(rules, old->rule[i].id))
            continue;
        map = OpenAPI_map_create(old->rule[i].id, NULL);
        ogs_assert(map);
        OpenAPI_list_add(pcc_rules, map);
        tc_decs_add(decision, old->rule[i].id, NULL);
    }
}

void pcf_iptv_rules_clear(pcf_iptv_rules_t *rules)
{
    int i, j;

    ogs_assert(rules);
    for (i = 0; i < rules->num_of_rule; i++) {
        ogs_free(rules->rule[i].id);
        for (j = 0; j < rules->rule[i].num_of_flow; j++)
            ogs_free(rules->rule[i].flow[j]);
    }
    if (rules->rule)
        ogs_free(rules->rule);
    memset(rules, 0, sizeof(*rules));
}

/* ---- the SM policy association of a PDU session ---------------------------------------------------------------------------- */

bool pcf_iptv_is_wanted(const pcf_sess_t *sess)
{
    ogs_assert(sess);

    return OGS_SBI_FEATURES_IS_SET(sess->smpolicycontrol_features, OGS_SBI_NPCF_SMPOLICYCONTROL_WWC);
}

pcf_iptv_query_e pcf_iptv_sess_next_query(pcf_sess_t *sess)
{
    ogs_assert(sess);

    if (!pcf_iptv_is_wanted(sess))
        return PCF_IPTV_QUERY_NONE;
    if (!sess->iptv.supi_fetched) {
        sess->iptv.supi_fetched = true;
        /* Why: a session whose first query goes while the subscription is active is told of every change after that; one that
         * is queried without it has to be queried again once the subscription is made.
         * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.6.1. */
        sess->iptv.watched = pcf_iptv_subs_is_active();
        return PCF_IPTV_QUERY_SUPI;
    }
    if (!sess->iptv.group_fetched && sess->iptv.inter_grp_ids) {
        sess->iptv.group_fetched = true;
        return PCF_IPTV_QUERY_GROUPS;
    }
    return PCF_IPTV_QUERY_NONE;
}

void pcf_iptv_sess_set_groups(pcf_sess_t *sess, const OpenAPI_list_t *inter_grp_ids)
{
    OpenAPI_lnode_t *node = NULL;
    char *text = NULL;

    ogs_assert(sess);

    if (sess->iptv.inter_grp_ids)
        ogs_free(sess->iptv.inter_grp_ids);
    sess->iptv.inter_grp_ids = NULL;

    OpenAPI_list_for_each((OpenAPI_list_t *)inter_grp_ids, node) {
        char *joined = NULL;

        if (!node->data)
            continue;
        joined = text ? ogs_msprintf("%s,%s", text, (char *)node->data) : ogs_strdup(node->data);
        ogs_assert(joined);
        if (text)
            ogs_free(text);
        text = joined;
    }
    sess->iptv.inter_grp_ids = text;
}

void pcf_iptv_sess_add_configs(pcf_sess_t *sess, OpenAPI_list_t *configs)
{
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(sess);

    if (!sess->iptv.configs) {
        sess->iptv.configs = OpenAPI_list_create();
        ogs_assert(sess->iptv.configs);
    }
    OpenAPI_list_for_each(configs, node) {
        if (node->data) {
            OpenAPI_list_add(sess->iptv.configs, node->data);
            node->data = NULL;
        }
    }
}

/* A configuration applies to the PDU session when the DNN and the S-NSSAI that it names, if it names them, are those of the session */
static bool config_applies(const pcf_sess_t *sess, const OpenAPI_iptv_config_data_t *config)
{
    if (config->dnn && sess->dnn && ogs_strcasecmp(config->dnn, sess->dnn) != 0 &&
            !(sess->full_dnn && ogs_strcasecmp(config->dnn, sess->full_dnn) == 0))
        return false;
    if (config->snssai) {
        ogs_s_nssai_t s_nssai;

        s_nssai.sst = config->snssai->sst;
        s_nssai.sd = ogs_s_nssai_sd_from_string(config->snssai->sd);
        if (s_nssai.sst != sess->s_nssai.sst || s_nssai.sd.v != sess->s_nssai.sd.v)
            return false;
    }
    return true;
}

static bool apply_change(pcf_sess_t *sess, const char *supi, const OpenAPI_application_data_change_notif_t *notif);

/* The configurations that the queries returned and that apply to the session become the ones it keeps; the others are freed */
static void take_configs(pcf_sess_t *sess)
{
    OpenAPI_lnode_t *node = NULL;

    if (!sess->iptv.kept) {
        sess->iptv.kept = OpenAPI_list_create();
        ogs_assert(sess->iptv.kept);
    }
    OpenAPI_list_for_each(sess->iptv.configs, node) {
        OpenAPI_iptv_config_data_t *config = node->data;

        if (config && config_applies(sess, config))
            OpenAPI_list_add(sess->iptv.kept, config);
        else if (config)
            OpenAPI_iptv_config_data_free(config);
    }
    if (sess->iptv.configs)
        OpenAPI_list_free(sess->iptv.configs);
    sess->iptv.configs = NULL;
}

/* The changes that the UDR notified while the configurations were fetched go over what is kept, in the order they came */
static void apply_pending(pcf_sess_t *sess)
{
    OpenAPI_lnode_t *node = NULL;
    pcf_ue_sm_t *pcf_ue_sm = NULL;

    if (!sess->iptv.pending)
        return;
    pcf_ue_sm = pcf_ue_sm_find_by_id(sess->pcf_ue_sm_id);

    OpenAPI_list_for_each(sess->iptv.pending, node) {
        if (pcf_ue_sm)
            apply_change(sess, pcf_ue_sm->supi, node->data);
        OpenAPI_application_data_change_notif_free(node->data);
    }
    OpenAPI_list_free(sess->iptv.pending);
    sess->iptv.pending = NULL;
}

/*
 * The Multicast Access Control information of the configurations for the SUPI and the Internal Group Ids of the PDU session is
 * authorized when the session is established; a configuration that names a DNN or an S-NSSAI is for the sessions of that one only.
 * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.6.1.
 */
void pcf_iptv_sess_make_rules(pcf_sess_t *sess)
{
    ogs_assert(sess);

    take_configs(sess);

    /* Why: a change that the UDR notified while the configurations were fetched is newer than, or the same as, what the fetch returned,
     * so it goes over the fetched information before the rules are made; the response to the creation then has the rules of now.
     * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.6.1. */
    sess->iptv.rules_made = true;
    apply_pending(sess);
    pcf_iptv_rules_from_config(&sess->iptv.rules, sess->iptv.kept);
}

/*
 * With Multicast Access Control rules the PCF subscribes to the reports of the joins and the leaves of the 5G-RG, as it has to know
 * them to give the rights of a preview.
 * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.4.2.
 */
void pcf_iptv_sess_to_decision(pcf_sess_t *sess, OpenAPI_list_t *pcc_rules, OpenAPI_sm_policy_decision_t *decision,
        OpenAPI_list_t *triggers)
{
    ogs_assert(sess);
    ogs_assert(triggers);

    sess->iptv.established = pcf_iptv_is_wanted(sess);
    if (!sess->iptv.rules.num_of_rule)
        return;

    pcf_iptv_rules_to_decision(&sess->iptv.rules, NULL, pcc_rules, decision);
    pcf_iptv_sess_change_triggers(sess, triggers);
}

void pcf_iptv_sess_change_triggers(const pcf_sess_t *sess, OpenAPI_list_t *triggers)
{
    ogs_assert(sess);
    ogs_assert(triggers);

    if (!sess->iptv.rules.num_of_rule)
        return;
    OpenAPI_list_add(triggers, (void *)OpenAPI_policy_control_request_trigger__5G_RG_JOIN);
    OpenAPI_list_add(triggers, (void *)OpenAPI_policy_control_request_trigger__5G_RG_LEAVE);
}

/* ---- the changes of the IPTV configurations at the UDR --------------------------------------------------------------------- */

static bool text_in_list(const char *list, const char *text)
{
    char *copy, *token, *saveptr = NULL;
    bool found = false;

    if (!list || !text)
        return false;
    copy = ogs_strdup(list);
    ogs_assert(copy);
    for (token = strtok_r(copy, ",", &saveptr); token && !found; token = strtok_r(NULL, ",", &saveptr))
        found = strcmp(token, text) == 0;
    ogs_free(copy);
    return found;
}

/* A configuration is for the session when it is for the SUPI of the user or for one of the groups of the user */
static bool config_is_for(const pcf_sess_t *sess, const char *supi, const OpenAPI_iptv_config_data_t *config)
{
    if (config->supi && supi && strcmp(config->supi, supi) == 0)
        return config_applies(sess, config);
    if (config->inter_group_id && text_in_list(sess->iptv.inter_grp_ids, config->inter_group_id))
        return config_applies(sess, config);
    return false;
}

static bool rules_equal(const pcf_iptv_rules_t *a, const pcf_iptv_rules_t *b)
{
    int i, j, k;

    if (a->num_of_rule != b->num_of_rule)
        return false;
    for (i = 0; i < a->num_of_rule; i++) {
        bool same = false;

        for (j = 0; j < b->num_of_rule && !same; j++) {
            if (strcmp(a->rule[i].id, b->rule[j].id) != 0 || a->rule[i].allowed != b->rule[j].allowed ||
                    a->rule[i].num_of_flow != b->rule[j].num_of_flow)
                continue;
            same = true;
            for (k = 0; k < a->rule[i].num_of_flow; k++)
                if (strcmp(a->rule[i].flow[k], b->rule[j].flow[k]) != 0)
                    same = false;
        }
        if (!same)
            return false;
    }
    return true;
}

/* The configuration of the resource that changed is taken out of the information of the session, and the new data, when the session is
 * one that it is for, comes in; true when the information of the session is not what it was */
static bool apply_change(pcf_sess_t *sess, const char *supi, const OpenAPI_application_data_change_notif_t *notif)
{
    OpenAPI_lnode_t *node = NULL;
    bool changed = false;

    OpenAPI_list_for_each(sess->iptv.kept, node) {
        OpenAPI_iptv_config_data_t *config = node->data;

        if (config && config->res_uri && strcmp(config->res_uri, notif->res_uri) == 0) {
            OpenAPI_iptv_config_data_free(config);
            OpenAPI_list_remove(sess->iptv.kept, node);
            changed = true;
            break;
        }
    }
    if (notif->iptv_config_data && config_is_for(sess, supi, notif->iptv_config_data)) {
        cJSON *json = OpenAPI_iptv_config_data_convertToJSON(notif->iptv_config_data);
        OpenAPI_iptv_config_data_t *copy = json ? OpenAPI_iptv_config_data_parseFromJSON(json) : NULL;

        if (json)
            cJSON_Delete(json);
        ogs_assert(copy);
        if (copy->res_uri)
            ogs_free(copy->res_uri);
        copy->res_uri = ogs_strdup(notif->res_uri);
        ogs_assert(copy->res_uri);
        if (!sess->iptv.kept) {
            sess->iptv.kept = OpenAPI_list_create();
            ogs_assert(sess->iptv.kept);
        }
        OpenAPI_list_add(sess->iptv.kept, copy);
        changed = true;
    }
    return changed;
}

/* A change that arrives while the configurations of the session are still fetched is kept, in the order it came, for pcf_iptv_sess_make_rules() */
static void keep_change(pcf_sess_t *sess, const OpenAPI_application_data_change_notif_t *notif)
{
    cJSON *json = OpenAPI_application_data_change_notif_convertToJSON((OpenAPI_application_data_change_notif_t *)notif);
    OpenAPI_application_data_change_notif_t *copy = json ? OpenAPI_application_data_change_notif_parseFromJSON(json) : NULL;

    if (json)
        cJSON_Delete(json);
    ogs_assert(copy);
    if (!sess->iptv.pending) {
        sess->iptv.pending = OpenAPI_list_create();
        ogs_assert(sess->iptv.pending);
    }
    OpenAPI_list_add(sess->iptv.pending, copy);
}

/*
 * The notification of the UDR that Multicast Access Control information changed is authorized again for each impacted PDU session:
 * the configuration of the change replaces the one of the same resUri in the information of the session, or is taken out of it for
 * a deletion, and the PCC rules are those of the information that remains. A session whose response to the creation is not sent yet
 * is not told: the change goes into its information (when the configurations are still fetched, once they are in) and the response has
 * the rules of the information that results.
 * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.6.1.
 */
bool pcf_iptv_sess_change(pcf_sess_t *sess, const OpenAPI_application_data_change_notif_t *notif, pcf_iptv_rules_t *old)
{
    pcf_ue_sm_t *pcf_ue_sm = NULL;

    ogs_assert(sess);
    ogs_assert(notif);
    ogs_assert(old);
    memset(old, 0, sizeof(*old));

    if (!notif->res_uri || !pcf_iptv_is_wanted(sess))
        return false;
    pcf_ue_sm = pcf_ue_sm_find_by_id(sess->pcf_ue_sm_id);
    if (!pcf_ue_sm)
        return false;

    /* a change while the configurations are fetched again is kept, as at the establishment, and goes over what the fetch returns */
    if (sess->iptv.refreshing) {
        keep_change(sess, notif);
        return false;
    }

    if (!sess->iptv.established) {
        if (!sess->iptv.rules_made) {
            keep_change(sess, notif);
        } else if (apply_change(sess, pcf_ue_sm->supi, notif)) {
            pcf_iptv_rules_from_config(&sess->iptv.rules, sess->iptv.kept);
        }
        return false;
    }

    if (!apply_change(sess, pcf_ue_sm->supi, notif))
        return false;

    *old = sess->iptv.rules;
    memset(&sess->iptv.rules, 0, sizeof(sess->iptv.rules));
    pcf_iptv_rules_from_config(&sess->iptv.rules, sess->iptv.kept);
    if (rules_equal(old, &sess->iptv.rules)) {
        pcf_iptv_rules_clear(old);
        return false;
    }
    return true;
}

/* ---- the configurations fetched again for a session that had no subscription --------------------------------------------------- */

bool pcf_iptv_sess_needs_refresh(const pcf_sess_t *sess)
{
    ogs_assert(sess);

    return pcf_iptv_is_wanted(sess) && sess->iptv.established && !sess->iptv.watched && !sess->iptv.refreshing &&
        pcf_iptv_subs_is_active();
}

bool pcf_iptv_sess_waits_for_subscription(const pcf_sess_t *sess)
{
    ogs_assert(sess);

    return pcf_iptv_is_wanted(sess) && sess->iptv.established && !sess->iptv.watched;
}

/*
 * Why: a session whose configurations were fetched while the PCF had no subscription to the changes at the UDR could have missed
 * changes, so once the subscription is made they are fetched again and authorized again; the queries go as at the establishment.
 * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.6.1.
 */
void pcf_iptv_sess_refresh_begin(pcf_sess_t *sess)
{
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(sess);

    OpenAPI_list_for_each(sess->iptv.configs, node)
        OpenAPI_iptv_config_data_free(node->data);
    if (sess->iptv.configs)
        OpenAPI_list_free(sess->iptv.configs);
    sess->iptv.configs = NULL;
    sess->iptv.supi_fetched = false;
    sess->iptv.group_fetched = false;
    sess->iptv.refreshing = true;
}

/*
 * The fetch is over: with its configurations (\p fetched) they replace the ones that the session keeps, without them (the UDR did not
 * answer) the session keeps its own; the changes that came in the meantime go over either, and the rules that result are those of the
 * information of now. True when they are not the rules the session had (\p old then has them, to be freed with pcf_iptv_rules_clear()).
 */
bool pcf_iptv_sess_refresh_end(pcf_sess_t *sess, bool fetched, pcf_iptv_rules_t *old)
{
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(sess);
    ogs_assert(old);
    memset(old, 0, sizeof(*old));

    if (fetched) {
        OpenAPI_list_for_each(sess->iptv.kept, node)
            OpenAPI_iptv_config_data_free(node->data);
        if (sess->iptv.kept)
            OpenAPI_list_free(sess->iptv.kept);
        sess->iptv.kept = NULL;
        take_configs(sess);
    } else {
        OpenAPI_list_for_each(sess->iptv.configs, node)
            OpenAPI_iptv_config_data_free(node->data);
        if (sess->iptv.configs)
            OpenAPI_list_free(sess->iptv.configs);
        sess->iptv.configs = NULL;
        sess->iptv.watched = false;
    }
    sess->iptv.refreshing = false;
    apply_pending(sess);

    *old = sess->iptv.rules;
    memset(&sess->iptv.rules, 0, sizeof(sess->iptv.rules));
    pcf_iptv_rules_from_config(&sess->iptv.rules, sess->iptv.kept);
    if (rules_equal(old, &sess->iptv.rules)) {
        pcf_iptv_rules_clear(old);
        return false;
    }
    return true;
}

/* ---- the subscription of the PCF to the changes ----------------------------------------------------------------------------- */

static struct {
    enum { SUBS_NONE = 0, SUBS_PENDING, SUBS_ACTIVE } state;
    ogs_time_t since;
    char *location;
    int failures;               /* the refusals and the silences since the subscription was last active */
} subs;

/*
 * Why: the PCF learns of the changes of the Multicast Access Control information of the UDR from one subscription of its own, for the
 * IPTV configuration data, made before the first configurations are queried so that no change is missed; a subscription that did not
 * come (the UDR did not answer) is made again by the next association, and by the PCF itself after a wait.
 * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.6.1.
 */
bool pcf_iptv_subs_begin(void)
{
    ogs_time_t now = ogs_get_monotonic_time();

    if (subs.state == SUBS_ACTIVE)
        return false;
    if (subs.state == SUBS_PENDING && now - subs.since < ogs_local_conf()->time.message.duration)
        return false;
    subs.state = SUBS_PENDING;
    subs.since = now;
    return true;
}

bool pcf_iptv_subs_needed(const pcf_sess_t *sess)
{
    if (!pcf_iptv_is_wanted(sess))
        return false;
    return pcf_iptv_subs_begin();
}

void pcf_iptv_subs_done(const char *location)
{
    if (subs.location)
        ogs_free(subs.location);
    subs.location = location ? ogs_strdup(location) : NULL;
    subs.state = SUBS_ACTIVE;
    subs.failures = 0;
}

void pcf_iptv_subs_failed(void)
{
    subs.state = SUBS_NONE;
    subs.failures++;
}

/* No clause gives the wait: it doubles from the first value up to the last, as the wait after an overload answer of the BSF does */
int pcf_iptv_subs_retry_delay(void)
{
    int delay = PCF_IPTV_SUBS_RETRY_FIRST_SECONDS, i;

    for (i = 1; i < subs.failures && delay < PCF_IPTV_SUBS_RETRY_MAX_SECONDS; i++)
        delay *= 2;
    return delay > PCF_IPTV_SUBS_RETRY_MAX_SECONDS ? PCF_IPTV_SUBS_RETRY_MAX_SECONDS : delay;
}

bool pcf_iptv_subs_is_active(void)
{
    return subs.state == SUBS_ACTIVE;
}

char *pcf_iptv_subs_notification_uri(void)
{
    ogs_sbi_server_t *server = ogs_sbi_server_first();
    ogs_sbi_header_t header;

    if (!server)
        return NULL;
    memset(&header, 0, sizeof(header));
    header.service.name = (char *)OGS_SBI_SERVICE_NAME_NPCF_CALLBACK;
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_APPLICATION_DATA_NOTIFY;
    return ogs_sbi_server_uri(server, &header);
}

void pcf_iptv_subs_final(void)
{
    if (subs.location)
        ogs_free(subs.location);
    memset(&subs, 0, sizeof(subs));
}

/* An IP address of the family that the text is in, and the destination of a flow an IP multicast address */
static bool address_is_valid(const char *text, bool v6, bool multicast)
{
    unsigned char addr[sizeof(struct in6_addr)];

    if (!text || inet_pton(v6 ? AF_INET6 : AF_INET, text, addr) != 1)
        return false;
    if (!multicast)
        return true;
    return v6 ? addr[0] == 0xff : (addr[0] >= 224 && addr[0] <= 239);
}

/* The flows of a report: the destination and the source of an IPv4 flow, then those of an IPv6 flow; NULL when the one is not there */
static bool report_flows(const OpenAPI_ip_multicast_address_info_t *info, const char *src[2], const char *group[2])
{
    src[0] = src[1] = group[0] = group[1] = NULL;
    if (!info)
        return false;
    group[0] = info->ipv4_mul_addr;
    src[0] = info->ipv4_mul_addr ? info->src_ipv4_addr : NULL;
    group[1] = info->ipv6_mul_addr;
    src[1] = info->ipv6_mul_addr ? info->src_ipv6_addr : NULL;
    return group[0] || group[1];
}

static void joined_set(pcf_sess_t *sess, const char *src, const char *group, bool join)
{
    OpenAPI_lnode_t *node = NULL;
    char *text = flow_description(src, group);

    if (!sess->iptv.joined) {
        sess->iptv.joined = OpenAPI_list_create();
        ogs_assert(sess->iptv.joined);
    }
    OpenAPI_list_for_each(sess->iptv.joined, node) {
        if (strcmp(node->data, text) == 0) {
            if (!join) {
                ogs_free(node->data);
                OpenAPI_list_remove(sess->iptv.joined, node);
            }
            ogs_free(text);
            return;
        }
    }
    if (join)
        OpenAPI_list_add(sess->iptv.joined, text);
    else
        ogs_free(text);
}

/*
 * The destination of a flow of a report is the IPv4 or the IPv6 multicast address of the DL multicast flow, one of the two at least,
 * and the source (for the address of its family only) is an address of the flow too; a join or a leave is what the trigger of the
 * update says.
 * Basis: 3GPP TS 29.512 V19.7.0, clause 5.6.2.46.
 */
pcf_iptv_report_e pcf_iptv_sess_report(pcf_sess_t *sess, const OpenAPI_sm_policy_update_context_data_t *update)
{
    OpenAPI_lnode_t *node = NULL;
    bool join = false, leave = false;
    int i;

    ogs_assert(sess);
    ogs_assert(update);

    if (!update->mul_addr_infos || !pcf_iptv_is_wanted(sess))
        return PCF_IPTV_REPORT_NONE;

    /* all the flows are checked before one is noted, so that a refused request changes nothing */
    OpenAPI_list_for_each(update->mul_addr_infos, node) {
        const char *src[2], *group[2];

        if (!report_flows(node->data, src, group))
            return PCF_IPTV_REPORT_INCOMPLETE;
        for (i = 0; i < 2; i++) {
            if (!group[i])
                continue;
            if (!address_is_valid(group[i], i == 1, true) || (src[i] && !address_is_valid(src[i], i == 1, false)))
                return PCF_IPTV_REPORT_INVALID;
        }
    }

    OpenAPI_list_for_each(update->rep_policy_ctrl_req_triggers, node) {
        OpenAPI_policy_control_request_trigger_e trigger = (OpenAPI_policy_control_request_trigger_e)(intptr_t)node->data;

        if (trigger == OpenAPI_policy_control_request_trigger__5G_RG_JOIN)
            join = true;
        else if (trigger == OpenAPI_policy_control_request_trigger__5G_RG_LEAVE)
            leave = true;
    }
    if (!join && !leave)
        return PCF_IPTV_REPORT_NONE;

    OpenAPI_list_for_each(update->mul_addr_infos, node) {
        const char *src[2], *group[2];

        report_flows(node->data, src, group);
        for (i = 0; i < 2; i++) {
            if (!group[i])
                continue;
            if (join)
                joined_set(sess, src[i], group[i], true);
            if (leave)
                joined_set(sess, src[i], group[i], false);
        }
    }
    return PCF_IPTV_REPORT_OK;
}

bool pcf_iptv_sess_has_joined(const pcf_sess_t *sess, const char *src, const char *group)
{
    OpenAPI_lnode_t *node = NULL;
    char *text = NULL;
    bool found = false;

    ogs_assert(sess);
    ogs_assert(group);

    text = flow_description(src, group);
    OpenAPI_list_for_each(sess->iptv.joined, node) {
        if (strcmp(node->data, text) == 0) {
            found = true;
            break;
        }
    }
    ogs_free(text);
    return found;
}

void pcf_iptv_sess_clear(pcf_sess_t *sess)
{
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(sess);

    OpenAPI_list_for_each(sess->iptv.joined, node)
        ogs_free(node->data);
    if (sess->iptv.joined)
        OpenAPI_list_free(sess->iptv.joined);
    pcf_iptv_rules_clear(&sess->iptv.rules);
    OpenAPI_list_for_each(sess->iptv.configs, node)
        OpenAPI_iptv_config_data_free(node->data);
    if (sess->iptv.configs)
        OpenAPI_list_free(sess->iptv.configs);
    OpenAPI_list_for_each(sess->iptv.kept, node)
        OpenAPI_iptv_config_data_free(node->data);
    if (sess->iptv.kept)
        OpenAPI_list_free(sess->iptv.kept);
    OpenAPI_list_for_each(sess->iptv.pending, node)
        OpenAPI_application_data_change_notif_free(node->data);
    if (sess->iptv.pending)
        OpenAPI_list_free(sess->iptv.pending);
    if (sess->iptv.inter_grp_ids)
        ogs_free(sess->iptv.inter_grp_ids);
    memset(&sess->iptv, 0, sizeof(sess->iptv));
}
