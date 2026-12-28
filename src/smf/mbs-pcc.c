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

#include "mbs-pcc.h"
#include "mbs-chf.h"
#include "mbs-update.h"
#include "nmbsmf-handler.h"

typedef struct rule_s {
    ogs_lnode_t lnode;
    char *id;
    uint32_t precedence;            /* of the PDR: the higher, the later */
    int num_of_filter;
    char *filter[OGS_MAX_NUM_OF_FLOW_IN_PDR];
    smf_mbs_qos_flow_t qos;         /* only its QoS parameters are used */
    bool charged;
    uint32_t rating_group;
    OpenAPI_metering_method_e metering_method;  /* NULL: that of the configuration */
} rule_t;

typedef struct failure_s {
    ogs_lnode_t lnode;
    char *rule_id;                  /* NULL: the failure is of the decision */
    OpenAPI_mbs_pcc_rule_status_e status;
    OpenAPI_mbs_failure_code_e code;
} failure_t;

typedef struct smf_mbs_pcc_s {
    cJSON *decision;                /* MbsPolicyDecision with every update merged */
    ogs_list_t rules;               /* the rules installed, by precedence */
    bool provisioned;               /* the PCF gave at least one rule */
    bool ambr_present;
    uint64_t ambr;
    cJSON *changed;                 /* the identifiers of the rules the last decision installed or modified */
    ogs_list_t failures;
    struct smf_mbs_pcc_s *previous;
} smf_mbs_pcc_t;

/* === Rules ================================================================ */

static void rule_free(rule_t *rule)
{
    int i;

    ogs_free(rule->id);
    for (i = 0; i < rule->num_of_filter; i++)
        ogs_free(rule->filter[i]);
    ogs_free(rule);
}

static void rules_free(ogs_list_t *rules)
{
    rule_t *rule = NULL, *next = NULL;

    ogs_list_for_each_safe(rules, next, rule) {
        ogs_list_remove(rules, rule);
        rule_free(rule);
    }
}

static rule_t *rule_find(ogs_list_t *rules, const char *id)
{
    rule_t *rule = NULL;

    ogs_list_for_each(rules, rule)
        if (strcmp(rule->id, id) == 0)
            return rule;
    return NULL;
}

static rule_t *rule_dup(const rule_t *rule)
{
    rule_t *copy = ogs_memdup(rule, sizeof(*rule));
    int i;

    ogs_assert(copy);
    memset(&copy->lnode, 0, sizeof(copy->lnode));
    copy->id = ogs_strdup(rule->id);
    for (i = 0; i < rule->num_of_filter; i++)
        copy->filter[i] = ogs_strdup(rule->filter[i]);
    return copy;
}

/* By precedence, and those of the same one in the order they came */
static void rule_insert(ogs_list_t *rules, rule_t *rule)
{
    rule_t *other = NULL;

    ogs_list_for_each(rules, other) {
        if (other->precedence > rule->precedence) {
            ogs_list_insert_prev(rules, other, rule);
            return;
        }
    }
    ogs_list_add(rules, rule);
}

static void *map_find(OpenAPI_list_t *map, const char *key)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(map, node) {
        OpenAPI_map_t *pair = node->data;

        if (pair && pair->key && strcmp(pair->key, key) == 0)
            return pair->value;
    }
    return NULL;
}

/* TS 23.501 V19.9.0 table 5.7.4-1, the values of resource type Non-GBR */
static bool is_non_gbr(int five_qi)
{
    return (five_qi >= 5 && five_qi <= 10) || five_qi == 69 || five_qi == 70 || five_qi == 79 || five_qi == 80;
}

static bool take_qos_characteristics(smf_mbs_qos_flow_t *qos, const OpenAPI_mbs_qos_char_t *characteristics)
{
    const char *per = characteristics->packet_error_rate;

    if (characteristics->resource_type == OpenAPI_qos_resource_type_NULL || !per ||
            strlen(per) != 4 || !isdigit((unsigned char)per[0]) || per[1] != 'E' || per[2] != '-' ||
            !isdigit((unsigned char)per[3]) || characteristics->packet_delay_budget < 1 ||
            characteristics->packet_delay_budget > UINT16_MAX / 2 ||
            characteristics->priority_level < 1 || characteristics->priority_level > 127)
        return false;

    qos->dynamic_5qi = true;
    qos->gbr = characteristics->resource_type != OpenAPI_qos_resource_type_NON_GBR;
    qos->delay_critical = characteristics->resource_type == OpenAPI_qos_resource_type_CRITICAL_GBR;
    qos->packet_delay_budget = characteristics->packet_delay_budget;
    qos->packet_error_scalar = per[0] - '0';
    qos->packet_error_exponent = per[3] - '0';
    qos->priority_level = characteristics->priority_level;
    if (qos->gbr) {
        /* TS 29.571 V19.8.0 AverWindow, default 2000 */
        qos->aver_window_present = true;
        qos->aver_window = characteristics->is_aver_window ? characteristics->aver_window : 2000;
    }
    qos->max_data_burst_vol_present = true;
    qos->max_data_burst_vol = characteristics->mbs_max_data_burst_vol;
    return true;
}

/* The QoS of the rule: the MBS QoS decision it refers to, and for a 5QI assigned dynamically its characteristics */
static OpenAPI_mbs_failure_code_e take_qos(rule_t *rule, const OpenAPI_mbs_pcc_rule_t *api_rule,
        const OpenAPI_mbs_policy_decision_t *decision)
{
    smf_mbs_qos_flow_t *qos = &rule->qos;
    const OpenAPI_mbs_qos_dec_t *dec = NULL;
    OpenAPI_lnode_t *node = NULL;

    /* TS 29.537 V19.4.0 table 6.1.6.2.7-1: “In this release of the specification, the maximum number of elements in the
     * array is 1.” (NOTE 2) */
    if (api_rule->ref_mbs_qos_dec && api_rule->ref_mbs_qos_dec->first && api_rule->ref_mbs_qos_dec->first->data)
        dec = map_find(decision->mbs_qos_decs, api_rule->ref_mbs_qos_dec->first->data);
    if (!dec || !dec->is__5qi || dec->_5qi < 0 || dec->_5qi > 255)
        return OpenAPI_mbs_failure_code_MBS_QOS_DECISION_ERROR;

    qos->five_qi = dec->_5qi;
    if (smf_mbs_5qi_is_gbr(qos->five_qi)) {
        qos->gbr = true;
    } else if (!is_non_gbr(qos->five_qi)) {
        const OpenAPI_mbs_qos_char_t *characteristics = NULL;

        OpenAPI_list_for_each(decision->mbs_qos_chars, node) {
            OpenAPI_map_t *pair = node->data;

            if (pair && pair->value && ((OpenAPI_mbs_qos_char_t *)pair->value)->_5qi == qos->five_qi)
                characteristics = pair->value;
        }
        if (!characteristics || !take_qos_characteristics(qos, characteristics))
            return OpenAPI_mbs_failure_code_MBS_QOS_DECISION_ERROR;
    }

    if (dec->arp) {
        if (dec->arp->priority_level < 1 || dec->arp->priority_level > 15)
            return OpenAPI_mbs_failure_code_MBS_QOS_DECISION_ERROR;
        qos->arp_present = true;
        qos->arp_priority_level = dec->arp->priority_level;
        qos->arp_may_preempt = dec->arp->preempt_cap == OpenAPI_preemption_capability_MAY_PREEMPT;
        qos->arp_preemptable = dec->arp->preempt_vuln == OpenAPI_preemption_vulnerability_PREEMPTABLE;
    }
    if ((dec->is_priority_level && (dec->priority_level < 1 || dec->priority_level > 127)) ||
            (dec->is_aver_window && (dec->aver_window < 1 || dec->aver_window > 4095)) ||
            (dec->is_mbs_max_data_burst_vol &&
             (dec->mbs_max_data_burst_vol < 1 || dec->mbs_max_data_burst_vol > 2000000)))
        return OpenAPI_mbs_failure_code_MBS_QOS_DECISION_ERROR;
    if (dec->is_priority_level)
        qos->priority_level = dec->priority_level;
    /* TS 38.413 V19.4.0 clause 9.3.1.82: "applies to GBR QoS flows only" */
    if (dec->is_aver_window && qos->gbr) {
        qos->aver_window_present = true;
        qos->aver_window = dec->aver_window;
    }
    if (dec->is_mbs_max_data_burst_vol) {
        qos->max_data_burst_vol_present = true;
        qos->max_data_burst_vol = dec->mbs_max_data_burst_vol;
    }

    if ((dec->mbr_dl && !smf_mbs_bitrate_parse(dec->mbr_dl, &qos->mfbr)) ||
            (dec->gbr_dl && !smf_mbs_bitrate_parse(dec->gbr_dl, &qos->gfbr)))
        return OpenAPI_mbs_failure_code_MBS_QOS_DECISION_ERROR;
    if (qos->gbr) {
        /* TS 23.501 clause 5.7.2.5: a GBR QoS flow has a GFBR and an MFBR */
        if (!qos->gfbr || (qos->mfbr && qos->mfbr < qos->gfbr))
            return OpenAPI_mbs_failure_code_MBS_QOS_VALIDATION_FAILURE;
        if (!qos->mfbr)
            qos->mfbr = qos->gfbr;
    } else {
        qos->mfbr = qos->gfbr = 0;
    }
    return OpenAPI_mbs_failure_code_NULL;
}

/* The rule of the decision, or NULL with why it cannot be installed */
static rule_t *rule_from_openapi(const OpenAPI_mbs_pcc_rule_t *api_rule, const OpenAPI_mbs_policy_decision_t *decision,
        OpenAPI_mbs_failure_code_e *code)
{
    rule_t *rule = ogs_calloc(1, sizeof(*rule));
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(rule);
    rule->id = ogs_strdup(api_rule->mbs_pcc_rule_id);
    ogs_assert(rule->id);

    *code = OpenAPI_mbs_failure_code_MBS_POLICY_PARAM_ERROR;

    /* TS 29.537 V19.4.0 table 6.1.6.2.7-1: “It includes an integer value in the range of 0 to 255 (decimal). The higher
     * the value of the "precedence" attribute, the lower the precedence of the MBS PCC rule to which it applies.” (NOTE
     * 1) */
    /* [Implementation-defined] Jaime (UPV): the attribute is optional; a rule without it comes after those that have it */
    if (api_rule->is_precedence && (api_rule->precedence < 0 || api_rule->precedence > 255))
        goto fail;
    /* The PDR needs a Precedence other than 0 */
    rule->precedence = (api_rule->is_precedence ? api_rule->precedence : 256) + 1;

    OpenAPI_list_for_each(api_rule->mbs_dl_ip_flow_info, node) {
        const char *fault = NULL;

        if (rule->num_of_filter == OGS_MAX_NUM_OF_FLOW_IN_PDR) {
            *code = OpenAPI_mbs_failure_code_NF_RESOURCES_UNAVAILABLE;
            goto fail;
        }
        if (!node->data || smf_nmbsmf_flow_description_check(node->data, &fault) != SMF_NMBSMF_FLOW_DESC_OK) {
            ogs_error("MBS PCC rule [%s]: %s", rule->id, fault ? fault : "an entry of [mbsDlIpFlowInfo] is not valid");
            goto fail;
        }
        rule->filter[rule->num_of_filter++] = ogs_strdup(node->data);
    }

    *code = take_qos(rule, api_rule, decision);
    if (*code != OpenAPI_mbs_failure_code_NULL)
        goto fail;

    if (api_rule->ref_mbs_chg_data && api_rule->ref_mbs_chg_data->first && api_rule->ref_mbs_chg_data->first->data) {
        const OpenAPI_mbs_charging_data_t *charging =
            map_find(decision->mbs_charging_data, api_rule->ref_mbs_chg_data->first->data);

        /* TS 32.279 V19.0.0 clause 5.2.1.3 has the duration and the volume of an MBS session, no events */
        if (!charging || !charging->is_mbs_rating_grp || charging->mbs_rating_grp < 0 ||
                charging->metering_method == OpenAPI_metering_method_EVENT) {
            *code = OpenAPI_mbs_failure_code_MBS_POLICY_PARAM_ERROR;
            goto fail;
        }
        rule->charged = true;
        rule->rating_group = charging->mbs_rating_grp;
        rule->metering_method = charging->metering_method;
    }
    return rule;

fail:
    rule_free(rule);
    return NULL;
}

/* === Binding ============================================================== */

static bool rule_fits_flow(const rule_t *rule, const smf_mbs_qos_flow_t *flow)
{
    return smf_mbs_qos_flow_same_binding(&rule->qos, flow) &&
        /* a rule without filters matches everything: one PDR cannot be both */
        rule->num_of_filter && flow->num_of_flow_desc &&
        flow->num_of_flow_desc + rule->num_of_filter <= OGS_MAX_NUM_OF_FLOW_IN_PDR;
}

static void bind_rule(rule_t *rule, smf_mbs_qos_flow_t *flow)
{
    int i;

    for (i = 0; i < rule->num_of_filter; i++)
        flow->flow_desc[flow->num_of_flow_desc++] = ogs_strdup(rule->filter[i]);
    if (flow->pcc_rules) {
        char *ids = ogs_msprintf("%s\n%s", flow->pcc_rules, rule->id);

        ogs_assert(ids);
        ogs_free(flow->pcc_rules);
        flow->pcc_rules = ids;
        /* TS 29.537 V19.4.0 clause 5.2.3.2.3: "should set the MBS QoS flow's GBR to the sum of the GBR(s) of all the MBS
         * PCC rule(s) that are active/installed and bound to that GBR MBS QoS flow, and the MBS QoS flow's MBR to the sum
         * of the MBR(s) of all the MBS PCC rule(s) that are active/installed and bound to that GBR MBS QoS flow." */
        flow->mfbr += rule->qos.mfbr;
        flow->gfbr += rule->qos.gfbr;
    } else {
        flow->pcc_rules = ogs_strdup(rule->id);
        ogs_assert(flow->pcc_rules);
        flow->precedence = rule->precedence;
    }
}

/* TS 23.503 V19.8.0 clause 6.1.3.2.4: "If a QoS Flow with QoS parameters identical to the binding parameters exists, the SMF
 * binds the PCC Rule to this QoS Flow and proceeds as described in clause 5.7.1.5 of TS 23.501 [2] to modify the QoS Flow
 * unless local policies or the below mentioned conditions (which QoS Flow binding shall ensure), require the establishment
 * of a new QoS Flow following the actions described above." */
/* [Implementation-defined] Jaime (UPV): the local policy is that a rule joins the flow of the rule before it only. A flow
 * has one PDR, with one precedence, and a rule of another flow in between would be looked up out of its order. */
static void bind_rules(ogs_list_t *rules, ogs_list_t *flows)
{
    smf_mbs_qos_flow_t *flow = NULL;
    rule_t *rule = NULL;

    ogs_list_init(flows);
    ogs_list_for_each(rules, rule) {
        if (!flow || !rule_fits_flow(rule, flow)) {
            flow = ogs_memdup(&rule->qos, sizeof(rule->qos));
            ogs_assert(flow);
            ogs_list_add(flows, flow);
        }
        bind_rule(rule, flow);
    }
}

static void flows_free(ogs_list_t *flows)
{
    smf_mbs_qos_flow_t *flow = NULL, *next = NULL;

    ogs_list_for_each_safe(flows, next, flow) {
        ogs_list_remove(flows, flow);
        smf_mbs_qos_flow_free(flow);
    }
}

/* Whether the flows of the rules fit a PFCP session */
static bool flows_fit(ogs_list_t *rules)
{
    ogs_list_t flows;
    bool fit;

    bind_rules(rules, &flows);
    fit = ogs_list_count(&flows) <= SMF_MBS_MAX_FLOWS;
    flows_free(&flows);
    return fit;
}

/* === Failures ============================================================= */

static void failure_add(smf_mbs_pcc_t *pcc, const char *rule_id, OpenAPI_mbs_pcc_rule_status_e status,
        OpenAPI_mbs_failure_code_e code)
{
    failure_t *failure = ogs_calloc(1, sizeof(*failure));

    ogs_assert(failure);
    ogs_warn("MBS policy decision of the PCF, %s [%s]: %s", rule_id ? "MBS PCC rule" : "not of a rule",
            rule_id ? rule_id : "", OpenAPI_mbs_failure_code_ToString(code));
    failure->rule_id = rule_id ? ogs_strdup(rule_id) : NULL;
    failure->status = rule_id ? status : OpenAPI_mbs_pcc_rule_status_NULL;
    failure->code = code;
    ogs_list_add(&pcc->failures, failure);
}

static void failure_free(failure_t *failure)
{
    if (failure->rule_id)
        ogs_free(failure->rule_id);
    ogs_free(failure);
}

bool smf_mbs_pcc_has_failures(const smf_mbs_sess_t *mbs_sess)
{
    return mbs_sess->pcc && ogs_list_first(&mbs_sess->pcc->failures);
}

OpenAPI_mbs_error_report_t *smf_mbs_pcc_take_error_report(smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_list_t *reports = NULL;
    failure_t *failure = NULL, *other = NULL, *next = NULL;

    if (!smf_mbs_pcc_has_failures(mbs_sess))
        return NULL;

    /* the rules with the same status and reason go in one MbsReport */
    reports = OpenAPI_list_create();
    while ((failure = ogs_list_first(&mbs_sess->pcc->failures))) {
        OpenAPI_list_t *ids = failure->rule_id ? OpenAPI_list_create() : NULL;
        OpenAPI_mbs_pcc_rule_status_e status = failure->status;
        OpenAPI_mbs_failure_code_e code = failure->code;

        ogs_list_for_each_safe(&mbs_sess->pcc->failures, next, other) {
            if (other->status != status || other->code != code)
                continue;
            if (other->rule_id)
                OpenAPI_list_add(ids, ogs_strdup(other->rule_id));
            ogs_list_remove(&mbs_sess->pcc->failures, other);
            failure_free(other);
        }
        OpenAPI_list_add(reports, OpenAPI_mbs_report_create(ids, status, code));
    }
    return OpenAPI_mbs_error_report_create(reports);
}

/* === Decision ============================================================= */

static void pcc_free(smf_mbs_pcc_t *pcc)
{
    failure_t *failure = NULL, *next = NULL;

    if (!pcc)
        return;
    pcc_free(pcc->previous);
    rules_free(&pcc->rules);
    ogs_list_for_each_safe(&pcc->failures, next, failure) {
        ogs_list_remove(&pcc->failures, failure);
        failure_free(failure);
    }
    cJSON_Delete(pcc->decision);
    cJSON_Delete(pcc->changed);
    ogs_free(pcc);
}

void smf_mbs_pcc_clear(smf_mbs_sess_t *mbs_sess)
{
    pcc_free(mbs_sess->pcc);
    mbs_sess->pcc = NULL;
}

/* What an answer of the PCF brings goes over what the session has: an attribute it does not bring stays, and a null one
 * is removed. TS 29.537 V19.4.0 clause 5.2.3.2.2: “For removing a previously provisioned MBS PCC rule, the
 * corresponding map entry value shall be set to "NULL"” */
static void merge(cJSON *target, const cJSON *patch)
{
    const cJSON *member = NULL;

    cJSON_ArrayForEach(member, patch) {
        cJSON *old = cJSON_GetObjectItemCaseSensitive(target, member->string);

        if (cJSON_IsNull(member)) {
            cJSON_DeleteItemFromObjectCaseSensitive(target, member->string);
        } else if (cJSON_IsObject(member)) {
            if (!cJSON_IsObject(old)) {
                cJSON_DeleteItemFromObjectCaseSensitive(target, member->string);
                old = cJSON_AddObjectToObject(target, member->string);
                ogs_assert(old);
            }
            merge(old, member);
        } else {
            cJSON_DeleteItemFromObjectCaseSensitive(target, member->string);
            cJSON_AddItemToObject(target, member->string, cJSON_Duplicate(member, true));
        }
    }
}

static bool names(const cJSON *map, const char *key)
{
    return cJSON_IsObject(map) && cJSON_GetObjectItemCaseSensitive(map, key);
}

static bool refers_to(OpenAPI_list_t *references, const cJSON *map)
{
    return references && references->first && references->first->data && names(map, references->first->data);
}

/* Whether the update brings something of the rule: itself, its QoS decision, its QoS characteristics or its charging data */
static bool rule_is_touched(const OpenAPI_mbs_pcc_rule_t *rule, const OpenAPI_mbs_policy_decision_t *decision,
        const cJSON *update)
{
    const OpenAPI_mbs_qos_dec_t *dec = NULL;
    char five_qi[16];

    if (names(cJSON_GetObjectItemCaseSensitive(update, "mbsPccRules"), rule->mbs_pcc_rule_id) ||
            refers_to(rule->ref_mbs_qos_dec, cJSON_GetObjectItemCaseSensitive(update, "mbsQosDecs")) ||
            refers_to(rule->ref_mbs_chg_data, cJSON_GetObjectItemCaseSensitive(update, "mbsChargingData")))
        return true;
    if (!rule->ref_mbs_qos_dec || !rule->ref_mbs_qos_dec->first || !rule->ref_mbs_qos_dec->first->data)
        return false;
    dec = map_find(decision->mbs_qos_decs, rule->ref_mbs_qos_dec->first->data);
    if (!dec)
        return false;
    snprintf(five_qi, sizeof(five_qi), "%d", dec->_5qi);
    return names(cJSON_GetObjectItemCaseSensitive(update, "mbsQosChars"), five_qi);
}

/* The JSON of the rule goes back to what it was before the update, or away */
static void revert_rule_json(cJSON *decision, const cJSON *old_decision, const char *id)
{
    const cJSON *old_rules = cJSON_GetObjectItemCaseSensitive(old_decision, "mbsPccRules");
    cJSON *rules = cJSON_GetObjectItemCaseSensitive(decision, "mbsPccRules");
    const cJSON *old = old_rules ? cJSON_GetObjectItemCaseSensitive(old_rules, id) : NULL;

    cJSON_DeleteItemFromObjectCaseSensitive(rules, id);
    if (old)
        cJSON_AddItemToObject(rules, id, cJSON_Duplicate(old, true));
}

/* TS 29.537 V19.4.0 clause 5.2.4.1: “retain the targeted existing MBS PCC rule(s) active in their current version (i.e.
 * without any modification)”, for a rule that changes; a new one is reported INACTIVE */
static void rule_failed(smf_mbs_pcc_t *pcc, smf_mbs_pcc_t *old, const char *id, OpenAPI_mbs_failure_code_e code)
{
    rule_t *current = old ? rule_find(&old->rules, id) : NULL;

    if (current)
        rule_insert(&pcc->rules, rule_dup(current));
    failure_add(pcc, id, current ? OpenAPI_mbs_pcc_rule_status_ACTIVE : OpenAPI_mbs_pcc_rule_status_INACTIVE, code);
    revert_rule_json(pcc->decision, old ? old->decision : NULL, id);
}

static void take_rules(smf_mbs_pcc_t *pcc, smf_mbs_pcc_t *old, const OpenAPI_mbs_policy_decision_t *decision,
        const cJSON *update)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(decision->mbs_pcc_rules, node) {
        OpenAPI_map_t *pair = node->data;
        const OpenAPI_mbs_pcc_rule_t *api_rule = pair ? pair->value : NULL;
        OpenAPI_mbs_failure_code_e code = OpenAPI_mbs_failure_code_NULL;
        rule_t *rule = NULL, *current = NULL;

        if (!api_rule || !api_rule->mbs_pcc_rule_id)
            continue;
        if (!rule_is_touched(api_rule, decision, update)) {
            current = old ? rule_find(&old->rules, api_rule->mbs_pcc_rule_id) : NULL;
            if (current)
                rule_insert(&pcc->rules, rule_dup(current));
            continue;
        }

        cJSON_AddItemToArray(pcc->changed, cJSON_CreateString(api_rule->mbs_pcc_rule_id));
        rule = rule_from_openapi(api_rule, decision, &code);
        if (rule) {
            rule_insert(&pcc->rules, rule);
            if (flows_fit(&pcc->rules))
                continue;
            ogs_list_remove(&pcc->rules, rule);
            rule_free(rule);
            code = OpenAPI_mbs_failure_code_NF_RESOURCES_UNAVAILABLE;
        }
        rule_failed(pcc, old, api_rule->mbs_pcc_rule_id, code);
    }
}

/* Returns how many rating groups the rules have; \p missed when one is not counted as the PCF wants.
 *
 * [Not implemented] Jaime (UPV): the volume of each one of several rating groups. A Create PDR has no URR ID over N4mb (TS
 * 29.244 V19.6.0 table 7.5.2.2-1), and the MB-UPF measures the volume of the whole MBS session: that of a rating group is
 * known only when it is the only one. With several, the duration is counted instead, and the PCF is told. */
static int rating_groups(const smf_mbs_pcc_t *pcc, smf_mbs_rating_group_t *groups, bool *missed)
{
    rule_t *rule = NULL;
    int i, n = 0;

    *missed = false;
    memset(groups, 0, SMF_MBS_MAX_RATING_GROUPS * sizeof(*groups));
    ogs_list_for_each(&pcc->rules, rule) {
        OpenAPI_metering_method_e method = rule->metering_method;

        if (!rule->charged)
            continue;
        for (i = 0; i < n && groups[i].id != rule->rating_group; i++);
        if (i == SMF_MBS_MAX_RATING_GROUPS) {
            *missed = true;
            break;
        }
        if (i == n)
            groups[n++].id = rule->rating_group;
        /* TS 29.537 V19.4.0 table 6.1.6.2.13-1: “If the attribute is not present, then the metering method pre-configured at
         * the MB-SMF shall be applicable as a default metering method.” */
        if (method == OpenAPI_metering_method_NULL)
            method = smf_mbs_chf_metering_method();
        groups[i].duration |= method != OpenAPI_metering_method_VOLUME;
        groups[i].volume |= method != OpenAPI_metering_method_DURATION;
    }
    for (i = 0; n > 1 && i < n; i++) {
        *missed |= groups[i].volume;
        groups[i].volume = false;
        groups[i].duration = true;
    }
    return n;
}

int smf_mbs_pcc_rating_groups(const smf_mbs_sess_t *mbs_sess, smf_mbs_rating_group_t groups[SMF_MBS_MAX_RATING_GROUPS])
{
    bool missed;

    return mbs_sess->pcc ? rating_groups(mbs_sess->pcc, groups, &missed) : 0;
}

static void check_rating_groups(smf_mbs_pcc_t *pcc)
{
    smf_mbs_rating_group_t groups[SMF_MBS_MAX_RATING_GROUPS];
    bool missed;

    rating_groups(pcc, groups, &missed);
    if (missed)
        failure_add(pcc, NULL, OpenAPI_mbs_pcc_rule_status_NULL, OpenAPI_mbs_failure_code_NF_RESOURCES_UNAVAILABLE);
}

static cJSON *decision_to_json(smf_mbs_sess_t *mbs_sess, const OpenAPI_mbs_policy_decision_t *decision);
static void take_json(smf_mbs_sess_t *mbs_sess, cJSON *json);
static cJSON *difference(const cJSON *old, const cJSON *new);

void smf_mbs_pcc_take(smf_mbs_sess_t *mbs_sess, const OpenAPI_mbs_policy_decision_t *update)
{
    cJSON *json = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(update);

    json = decision_to_json(mbs_sess, update);
    if (json)
        take_json(mbs_sess, json);
}

bool smf_mbs_pcc_take_whole(smf_mbs_sess_t *mbs_sess, const OpenAPI_mbs_policy_decision_t *decision)
{
    cJSON *json = NULL, *none = NULL, *update = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(decision);

    json = decision_to_json(mbs_sess, decision);
    if (!json)
        return false;
    none = cJSON_CreateObject();
    ogs_assert(none);
    update = difference(mbs_sess->pcc ? mbs_sess->pcc->decision : none, json);
    cJSON_Delete(none);
    cJSON_Delete(json);
    if (!update->child) {
        cJSON_Delete(update);
        return false;
    }
    take_json(mbs_sess, update);
    return true;
}

static cJSON *decision_to_json(smf_mbs_sess_t *mbs_sess, const OpenAPI_mbs_policy_decision_t *decision)
{
    cJSON *json = OpenAPI_mbs_policy_decision_convertToJSON((OpenAPI_mbs_policy_decision_t *)decision);

    if (!json)
        ogs_error("MBS session mbsSessionRef[%s]: the MBS policy decision of the PCF cannot be read",
                mbs_sess->mbs_session_ref);
    return json;
}

/* The update that makes \p new of \p old: what is not in \p new is a null */
static cJSON *difference(const cJSON *old, const cJSON *new)
{
    cJSON *update = cJSON_CreateObject();
    const cJSON *member = NULL;

    ogs_assert(update);
    cJSON_ArrayForEach(member, old)
        if (!cJSON_GetObjectItemCaseSensitive(new, member->string))
            cJSON_AddNullToObject(update, member->string);
    cJSON_ArrayForEach(member, new) {
        const cJSON *before = cJSON_GetObjectItemCaseSensitive(old, member->string);

        if (before && cJSON_Compare(before, member, true))
            continue;
        cJSON_AddItemToObject(update, member->string, cJSON_IsObject(before) && cJSON_IsObject(member) ?
                difference(before, member) : cJSON_Duplicate(member, true));
    }
    return update;
}

/* Takes \p json, a decision with what changes */
static void take_json(smf_mbs_sess_t *mbs_sess, cJSON *json)
{
    smf_mbs_pcc_t *pcc = NULL, *old = mbs_sess->pcc;
    OpenAPI_mbs_policy_decision_t *decision = NULL;

    pcc = ogs_calloc(1, sizeof(*pcc));
    ogs_assert(pcc);
    pcc->previous = old;
    pcc->decision = old ? cJSON_Duplicate(old->decision, true) : cJSON_CreateObject();
    pcc->changed = cJSON_CreateArray();
    ogs_assert(pcc->decision && pcc->changed);
    mbs_sess->pcc = pcc;

    /* TS 29.537 V19.4.0 clause 5.2.3.2.5: the only Policy Control Request Trigger is MBS_SESSION_UPDATE, which is
     * implicitly subscribed: what mbsPcrts brings or removes changes nothing. */
    merge(pcc->decision, json);

    decision = OpenAPI_mbs_policy_decision_parseFromJSON(pcc->decision);
    if (!decision) {
        /* nothing of the update is taken */
        cJSON_Delete(pcc->decision);
        pcc->decision = old ? cJSON_Duplicate(old->decision, true) : cJSON_CreateObject();
        decision = OpenAPI_mbs_policy_decision_parseFromJSON(pcc->decision);
        failure_add(pcc, NULL, OpenAPI_mbs_pcc_rule_status_NULL, OpenAPI_mbs_failure_code_MBS_POLICY_PARAM_ERROR);
        cJSON_Delete(json);
        json = cJSON_CreateObject();
    }
    ogs_assert(decision && json);

    pcc->provisioned = (old && old->provisioned) || decision->mbs_pcc_rules;
    take_rules(pcc, old, decision, json);

    /* TS 29.537 V19.4.0 clause 5.2.4.1: "the removal of MBS PCC rule(s) shall not fail. The NF service consumer (MB-SMF) shall
     * retain the MBS PCC rule(s) removal request and perform the related necessary actions/procedures in the network when it
     * is possible." */
    /* [Implementation-defined] Jaime (UPV): it is not possible for the last flow of a session, which cannot be without one
     * (TS 38.413 clause 9.3.5.3, MBS QoS Flows To Be Setup List): its rules stay until others come. */
    if (ogs_list_empty(&pcc->rules) && old) {
        rule_t *rule = NULL;

        ogs_list_for_each(&old->rules, rule)
            rule_insert(&pcc->rules, rule_dup(rule));
    }

    if (decision->auth_mbs_sess_ambr) {
        pcc->ambr_present = smf_mbs_bitrate_parse(decision->auth_mbs_sess_ambr, &pcc->ambr);
        if (!pcc->ambr_present)
            failure_add(pcc, NULL, OpenAPI_mbs_pcc_rule_status_NULL, OpenAPI_mbs_failure_code_MBS_POLICY_PARAM_ERROR);
    }
    if (json->child)
        check_rating_groups(pcc);

    OpenAPI_mbs_policy_decision_free(decision);
    cJSON_Delete(json);
}

/* The rules of the last decision, each as it was before it */
static void changed_failed(smf_mbs_pcc_t *pcc, const cJSON *changed, OpenAPI_mbs_pcc_rule_status_e status,
        OpenAPI_mbs_failure_code_e code)
{
    const cJSON *id = NULL;

    cJSON_ArrayForEach(id, changed) {
        failure_t *failure = NULL;

        ogs_list_for_each(&pcc->failures, failure)
            if (failure->rule_id && strcmp(failure->rule_id, id->valuestring) == 0)
                break;
        if (!failure)
            failure_add(pcc, id->valuestring, status != OpenAPI_mbs_pcc_rule_status_NULL ? status :
                    rule_find(&pcc->rules, id->valuestring) ? OpenAPI_mbs_pcc_rule_status_ACTIVE :
                    OpenAPI_mbs_pcc_rule_status_INACTIVE, code);
    }
}

void smf_mbs_pcc_confirm(smf_mbs_sess_t *mbs_sess, bool applied)
{
    smf_mbs_pcc_t *pcc = mbs_sess->pcc, *previous = NULL;

    if (!pcc)
        return;
    previous = pcc->previous;
    pcc->previous = NULL;
    if (applied) {
        pcc_free(previous);
        smf_mbs_chf_rating_groups_changed(mbs_sess);
        return;
    }

    if (!previous) {
        previous = ogs_calloc(1, sizeof(*previous));
        ogs_assert(previous);
        previous->decision = cJSON_CreateObject();
        previous->changed = cJSON_CreateArray();
        ogs_assert(previous->decision && previous->changed);
    }
    {
        failure_t *failure = NULL, *next = NULL;

        ogs_list_for_each_safe(&pcc->failures, next, failure) {
            ogs_list_remove(&pcc->failures, failure);
            ogs_list_add(&previous->failures, failure);
        }
    }
    changed_failed(previous, pcc->changed, OpenAPI_mbs_pcc_rule_status_NULL,
            OpenAPI_mbs_failure_code_NF_RESOURCES_UNAVAILABLE);
    pcc_free(pcc);
    mbs_sess->pcc = previous;
}

/* TS 29.537 V19.4.0 clause 5.2.4.1: “if one or more MBS PCC rule(s) were successfully installed but can no longer be
 * enforced by the NF service consumer (MB-SMF), the MB-SMF shall set the "mbsPccRuleStatus" attribute to "INACTIVE";”
 * */
void smf_mbs_pcc_not_enforced(smf_mbs_sess_t *mbs_sess)
{
    if (mbs_sess->pcc)
        changed_failed(mbs_sess->pcc, mbs_sess->pcc->changed, OpenAPI_mbs_pcc_rule_status_INACTIVE,
                OpenAPI_mbs_failure_code_RESOURCE_ALLOCATION_FAILURE);
}

/* === Enforcement ========================================================== */

bool smf_mbs_pcc_has_rules(const smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    return mbs_sess->pcc && !ogs_list_empty(&mbs_sess->pcc->rules);
}

void smf_mbs_pcc_qos_flows(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_service_info_t *mbs_serv_info, ogs_list_t *flows)
{
    smf_mbs_pcc_t *pcc = mbs_sess->pcc;

    ogs_assert(flows);

    if (!smf_mbs_pcc_has_rules(mbs_sess))
        smf_mbs_qos_flows_from_service_info(mbs_serv_info, flows);
    else
        bind_rules(&pcc->rules, flows);
    if (pcc && pcc->ambr_present)
        smf_mbs_qos_flows_set_session_ambr(flows, pcc->ambr);
}

bool smf_mbs_pcc_set_first_flows(smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_mbs_service_info_t *mbs_serv_info = NULL;
    ogs_list_t flows;

    ogs_assert(mbs_sess);
    if (!mbs_sess->pcc)
        return true;
    if (mbs_sess->pcc->provisioned && ogs_list_empty(&mbs_sess->pcc->rules))
        return false;

    if (mbs_sess->mbs_serv_info_json) {
        cJSON *json = cJSON_Parse(mbs_sess->mbs_serv_info_json);

        if (json)
            mbs_serv_info = OpenAPI_mbs_service_info_parseFromJSON(json);
        cJSON_Delete(json);
    }
    smf_mbs_pcc_qos_flows(mbs_sess, mbs_serv_info, &flows);
    smf_mbs_sess_set_first_flows(mbs_sess, &flows);
    if (mbs_serv_info)
        OpenAPI_mbs_service_info_free(mbs_serv_info);
    return true;
}
