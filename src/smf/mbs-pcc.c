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
#include "mbs-update.h"

/* The binding parameters and the rates of the QoS Decision that an MBS PCC rule refers to (TS 29.537 clause 6.1.6.2.9,
 * TS 29.513 clause 6.5.3: the 5QI, ARP, Priority Level, Averaging Window and Maximum Data Burst Volume decide which MBS
 * QoS flow a rule is bound to) */
typedef struct pcc_qos_s {
    int five_qi;
    bool dynamic;               /* a 5QI of the non-standardised range, with MBS QoS Characteristics */
    bool gbr;                   /* of resource type GBR or Delay-critical GBR */
    bool delay_critical;
    bool has_arp;
    int arp_level;
    bool arp_may_preempt;
    bool arp_preemptable;
    bool has_priority_level;
    int priority_level;
    bool has_aver_window;
    int aver_window;
    bool has_max_data_burst_vol;
    int max_data_burst_vol;
    int packet_delay_budget;    /* dynamic: ms */
    int per_scalar;             /* dynamic: the packet error rate is scalar x 10^-exponent */
    int per_exponent;
    uint64_t gbr_dl;
    uint64_t mbr_dl;
} pcc_qos_t;

typedef struct pcc_rule_s {
    ogs_lnode_t lnode;
    char *id;
    bool has_precedence;
    int precedence;
    char *qos_dec_id;
    char *chg_id;
    uint32_t order;             /* arrival, for rules of the same precedence */
    uint32_t flow_key;          /* the MBS QoS flow the rule is bound to, 0 for none */
    bool inactive;              /* installed or received, but not enforced */
    bool touched;               /* in the decision being installed */
    bool qos_ok;
    pcc_qos_t qos;
} pcc_rule_t;

typedef struct pcc_entry_s {
    ogs_lnode_t lnode;
    char *id;
    void *obj;
} pcc_entry_t;

struct smf_mbs_pcc_s {
    ogs_list_t rules;           /* pcc_rule_t */
    ogs_list_t qos_decs;        /* pcc_entry_t of OpenAPI_mbs_qos_dec_t */
    ogs_list_t qos_chars;       /* pcc_entry_t of OpenAPI_mbs_qos_char_t */
    ogs_list_t charging;        /* pcc_entry_t of OpenAPI_mbs_charging_data_t */
    bool has_ambr;
    uint64_t ambr;
    bool has_pcrts;
    bool pcrt_session_update;
    uint32_t next_key;
    uint32_t next_order;
};

/* An MBS QoS flow of the binding: its key names the flow across decisions */
typedef struct pcc_flow_s {
    ogs_lnode_t lnode;
    uint32_t key;
    pcc_qos_t qos;
    uint64_t gbr_sum;
    uint64_t mbr_sum;
} pcc_flow_t;

/* the bound standardised 5QI and the 5QI of the range of dynamically assigned values (TS 23.501 clause 5.7.2.1) */
#define PCC_DYNAMIC_5QI_MIN 128
#define PCC_DYNAMIC_5QI_MAX 254

static void entry_free(pcc_entry_t *entry, void (*free_obj)(void *))
{
    if (entry->id)
        ogs_free(entry->id);
    if (entry->obj)
        free_obj(entry->obj);
    ogs_free(entry);
}

static void qos_dec_free(void *obj) { OpenAPI_mbs_qos_dec_free(obj); }
static void qos_char_free(void *obj) { OpenAPI_mbs_qos_char_free(obj); }
static void charging_free(void *obj) { OpenAPI_mbs_charging_data_free(obj); }

static void entries_clear(ogs_list_t *list, void (*free_obj)(void *))
{
    pcc_entry_t *entry, *next;

    ogs_list_for_each_safe(list, next, entry) {
        ogs_list_remove(list, entry);
        entry_free(entry, free_obj);
    }
}

static pcc_entry_t *entry_find(ogs_list_t *list, const char *id)
{
    pcc_entry_t *entry;

    if (!id)
        return NULL;
    ogs_list_for_each(list, entry)
        if (strcmp(entry->id, id) == 0)
            return entry;
    return NULL;
}

/* the entry of the id gets obj, which it owns from now on (NULL removes the entry) */
static void entry_put(ogs_list_t *list, const char *id, void *obj, void (*free_obj)(void *))
{
    pcc_entry_t *entry = entry_find(list, id);

    if (!obj) {
        if (entry) {
            ogs_list_remove(list, entry);
            entry_free(entry, free_obj);
        }
        return;
    }
    if (!entry) {
        entry = ogs_calloc(1, sizeof(*entry));
        ogs_assert(entry);
        entry->id = ogs_strdup(id);
        ogs_assert(entry->id);
        ogs_list_add(list, entry);
    } else if (entry->obj) {
        free_obj(entry->obj);
    }
    entry->obj = obj;
}

static void rule_free(pcc_rule_t *rule)
{
    if (rule->id)
        ogs_free(rule->id);
    if (rule->qos_dec_id)
        ogs_free(rule->qos_dec_id);
    if (rule->chg_id)
        ogs_free(rule->chg_id);
    ogs_free(rule);
}

static pcc_rule_t *rule_find(smf_mbs_pcc_t *pcc, const char *id)
{
    pcc_rule_t *rule;

    ogs_list_for_each(&pcc->rules, rule)
        if (strcmp(rule->id, id) == 0)
            return rule;
    return NULL;
}

static void pcc_clear(smf_mbs_pcc_t *pcc)
{
    pcc_rule_t *rule, *next;

    ogs_list_for_each_safe(&pcc->rules, next, rule) {
        ogs_list_remove(&pcc->rules, rule);
        rule_free(rule);
    }
    entries_clear(&pcc->qos_decs, qos_dec_free);
    entries_clear(&pcc->qos_chars, qos_char_free);
    entries_clear(&pcc->charging, charging_free);
}

static smf_mbs_pcc_t *pcc_copy(const smf_mbs_pcc_t *from)
{
    smf_mbs_pcc_t *pcc = ogs_calloc(1, sizeof(*pcc));
    pcc_rule_t *rule;
    pcc_entry_t *entry;

    ogs_assert(pcc);
    if (!from)
        return pcc;

    pcc->has_ambr = from->has_ambr;
    pcc->ambr = from->ambr;
    pcc->has_pcrts = from->has_pcrts;
    pcc->pcrt_session_update = from->pcrt_session_update;
    pcc->next_key = from->next_key;
    pcc->next_order = from->next_order;
    ogs_list_for_each(&from->rules, rule) {
        pcc_rule_t *copy = ogs_calloc(1, sizeof(*copy));

        ogs_assert(copy);
        *copy = *rule;
        memset(&copy->lnode, 0, sizeof(copy->lnode));
        copy->id = ogs_strdup(rule->id);
        copy->qos_dec_id = rule->qos_dec_id ? ogs_strdup(rule->qos_dec_id) : NULL;
        copy->chg_id = rule->chg_id ? ogs_strdup(rule->chg_id) : NULL;
        ogs_list_add(&pcc->rules, copy);
    }
    ogs_list_for_each(&from->qos_decs, entry)
        entry_put(&pcc->qos_decs, entry->id, OpenAPI_mbs_qos_dec_copy(NULL, entry->obj), qos_dec_free);
    ogs_list_for_each(&from->qos_chars, entry)
        entry_put(&pcc->qos_chars, entry->id, OpenAPI_mbs_qos_char_copy(NULL, entry->obj), qos_char_free);
    ogs_list_for_each(&from->charging, entry)
        entry_put(&pcc->charging, entry->id, OpenAPI_mbs_charging_data_copy(NULL, entry->obj), charging_free);
    return pcc;
}

static void pcc_destroy(smf_mbs_pcc_t *pcc)
{
    if (!pcc)
        return;
    pcc_clear(pcc);
    ogs_free(pcc);
}

void smf_mbs_pcc_free(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);
    pcc_destroy(mbs_sess->pcc);
    mbs_sess->pcc = NULL;
}

static void failure_add(smf_mbs_pcc_result_t *result, const char *rule_id, OpenAPI_mbs_pcc_rule_status_e status,
        OpenAPI_mbs_failure_code_e code)
{
    smf_mbs_pcc_failure_t *failure;

    if (!result)
        return;
    ogs_list_for_each(&result->failures, failure) {
        if (!failure->rule_id != !rule_id || (rule_id && strcmp(failure->rule_id, rule_id) != 0))
            continue;
        return;     /* one failure for a rule */
    }
    failure = ogs_calloc(1, sizeof(*failure));
    ogs_assert(failure);
    failure->rule_id = rule_id ? ogs_strdup(rule_id) : NULL;
    failure->status = status;
    failure->code = code;
    ogs_list_add(&result->failures, failure);
}

void smf_mbs_pcc_result_clear(smf_mbs_pcc_result_t *result)
{
    smf_mbs_pcc_failure_t *failure, *next;

    ogs_list_for_each_safe(&result->failures, next, failure) {
        ogs_list_remove(&result->failures, failure);
        if (failure->rule_id)
            ogs_free(failure->rule_id);
        ogs_free(failure);
    }
}

/* Why: the decision adds, modifies or removes rules and decisions; a map entry of null removes it.
 * Basis: 3GPP TS 29.537 V19.4.0, clauses 5.2.2.3.2 and 5.2.3.2.2. */
static void apply_decision(smf_mbs_pcc_t *pcc, OpenAPI_mbs_policy_decision_t *decision, smf_mbs_pcc_result_t *result,
        bool removals_only)
{
    OpenAPI_lnode_t *node;

    if (decision->is_mbs_pcc_rules_null) {
        pcc_rule_t *rule, *next;

        ogs_list_for_each_safe(&pcc->rules, next, rule) {
            ogs_list_remove(&pcc->rules, rule);
            rule_free(rule);
        }
    }
    if (removals_only) {
        /* only the removal of rules: nothing else of the decision is applied */
        if (decision->mbs_pcc_rules) {
            OpenAPI_list_for_each(decision->mbs_pcc_rules, node) {
                OpenAPI_map_t *pair = node->data;
                pcc_rule_t *rule;

                if (!pair || !pair->key || pair->value || !(rule = rule_find(pcc, pair->key)))
                    continue;
                ogs_list_remove(&pcc->rules, rule);
                rule_free(rule);
            }
        }
        return;
    }
    if (decision->mbs_qos_decs) {
        OpenAPI_list_for_each(decision->mbs_qos_decs, node) {
            OpenAPI_map_t *pair = node->data;

            if (!pair || !pair->key)
                continue;
            entry_put(&pcc->qos_decs, pair->key, pair->value ? OpenAPI_mbs_qos_dec_copy(NULL, pair->value) : NULL,
                    qos_dec_free);
        }
    }
    if (decision->mbs_qos_chars) {
        OpenAPI_list_for_each(decision->mbs_qos_chars, node) {
            OpenAPI_map_t *pair = node->data;

            if (!pair || !pair->key)
                continue;
            entry_put(&pcc->qos_chars, pair->key, pair->value ? OpenAPI_mbs_qos_char_copy(NULL, pair->value) : NULL,
                    qos_char_free);
        }
    }
    if (decision->mbs_charging_data) {
        OpenAPI_list_for_each(decision->mbs_charging_data, node) {
            OpenAPI_map_t *pair = node->data;

            if (!pair || !pair->key)
                continue;
            entry_put(&pcc->charging, pair->key,
                    pair->value ? OpenAPI_mbs_charging_data_copy(NULL, pair->value) : NULL, charging_free);
        }
    }
    if (decision->mbs_pcc_rules) {
        OpenAPI_list_for_each(decision->mbs_pcc_rules, node) {
            OpenAPI_map_t *pair = node->data;
            OpenAPI_mbs_pcc_rule_t *api_rule;
            pcc_rule_t *rule;

            if (!pair || !pair->key)
                continue;
            rule = rule_find(pcc, pair->key);
            api_rule = pair->value;
            if (!api_rule) {
                /* the removal of a rule does not fail (clause 5.2.4.1) */
                if (rule) {
                    ogs_list_remove(&pcc->rules, rule);
                    rule_free(rule);
                }
                continue;
            }
            if (!rule) {
                rule = ogs_calloc(1, sizeof(*rule));
                ogs_assert(rule);
                rule->id = ogs_strdup(pair->key);
                rule->order = ++pcc->next_order;
                ogs_list_add(&pcc->rules, rule);
            }
            rule->touched = true;
            rule->inactive = false;
            rule->has_precedence = api_rule->is_precedence;
            rule->precedence = api_rule->precedence;
            if (rule->qos_dec_id) {
                ogs_free(rule->qos_dec_id);
                rule->qos_dec_id = NULL;
            }
            if (api_rule->ref_mbs_qos_dec && api_rule->ref_mbs_qos_dec->first && api_rule->ref_mbs_qos_dec->first->data)
                rule->qos_dec_id = ogs_strdup(api_rule->ref_mbs_qos_dec->first->data);
            if (rule->chg_id) {
                ogs_free(rule->chg_id);
                rule->chg_id = NULL;
            }
            if (api_rule->ref_mbs_chg_data && api_rule->ref_mbs_chg_data->first &&
                    api_rule->ref_mbs_chg_data->first->data)
                rule->chg_id = ogs_strdup(api_rule->ref_mbs_chg_data->first->data);
        }
    }
    if (decision->auth_mbs_sess_ambr) {
        uint64_t ambr = 0;

        if (smf_mbs_bitrate_parse(decision->auth_mbs_sess_ambr, &ambr)) {
            pcc->has_ambr = true;
            pcc->ambr = ambr;
        } else {
            ogs_error("The authorized MBS Session-AMBR [%s] of the PCF is not a BitRate", decision->auth_mbs_sess_ambr);
            failure_add(result, NULL, OpenAPI_mbs_pcc_rule_status_NULL, OpenAPI_mbs_failure_code_MBS_POLICY_PARAM_ERROR);
        }
    }
    if (decision->mbs_pcrts) {
        pcc->has_pcrts = true;
        pcc->pcrt_session_update = false;
        OpenAPI_list_for_each(decision->mbs_pcrts, node)
            if ((OpenAPI_mbs_pcrt_e)(intptr_t)node->data == OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE)
                pcc->pcrt_session_update = true;
    }
}

/* The QoS of one rule: its QoS Decision, and the MBS QoS Characteristics of a dynamically assigned 5QI */
static bool rule_resolve_qos(smf_mbs_pcc_t *pcc, pcc_rule_t *rule, OpenAPI_mbs_failure_code_e *code)
{
    pcc_entry_t *entry;
    OpenAPI_mbs_qos_dec_t *dec;
    OpenAPI_mbs_qos_char_t *qchar = NULL;
    pcc_qos_t *q = &rule->qos;

    memset(q, 0, sizeof(*q));
    if (!rule->qos_dec_id) {
        /* a rule without the QoS to bind it with */
        *code = OpenAPI_mbs_failure_code_MBS_POLICY_PARAM_ERROR;
        return false;
    }
    entry = entry_find(&pcc->qos_decs, rule->qos_dec_id);
    if (!entry || !entry->obj) {
        *code = OpenAPI_mbs_failure_code_MBS_QOS_DECISION_ERROR;
        return false;
    }
    dec = entry->obj;
    if (!dec->is__5qi) {
        *code = OpenAPI_mbs_failure_code_MBS_QOS_DECISION_ERROR;
        return false;
    }
    q->five_qi = dec->_5qi;
    if (q->five_qi < 0 || q->five_qi > 255) {
        *code = OpenAPI_mbs_failure_code_MBS_QOS_VALIDATION_FAILURE;
        return false;
    }

    if (q->five_qi >= PCC_DYNAMIC_5QI_MIN && q->five_qi <= PCC_DYNAMIC_5QI_MAX) {
        pcc_entry_t *e;

        ogs_list_for_each(&pcc->qos_chars, e) {
            OpenAPI_mbs_qos_char_t *c = e->obj;

            if (c && c->_5qi == q->five_qi) {
                qchar = c;
                break;
            }
        }
        if (!qchar) {
            /* Why: a dynamic 5QI without its QoS Characteristics cannot be given to the NG-RAN.
             * Basis: 3GPP TS 29.537 V19.4.0, clause 6.1.6.2.9. */
            *code = OpenAPI_mbs_failure_code_MBS_QOS_DECISION_ERROR;
            return false;
        }
        q->dynamic = true;
        q->gbr = qchar->resource_type == OpenAPI_qos_resource_type_NON_CRITICAL_GBR ||
            qchar->resource_type == OpenAPI_qos_resource_type_CRITICAL_GBR;
        q->delay_critical = qchar->resource_type == OpenAPI_qos_resource_type_CRITICAL_GBR;
        q->packet_delay_budget = qchar->packet_delay_budget;
        if (!qchar->packet_error_rate || strlen(qchar->packet_error_rate) != 4 ||
                !isdigit((unsigned char)qchar->packet_error_rate[0]) || qchar->packet_error_rate[1] != 'E' ||
                qchar->packet_error_rate[2] != '-' || !isdigit((unsigned char)qchar->packet_error_rate[3]) ||
                qchar->priority_level < 1 || qchar->priority_level > 127 ||
                qchar->packet_delay_budget < 1) {
            *code = OpenAPI_mbs_failure_code_MBS_QOS_VALIDATION_FAILURE;
            return false;
        }
        q->per_scalar = qchar->packet_error_rate[0] - '0';
        q->per_exponent = qchar->packet_error_rate[3] - '0';
        q->has_priority_level = true;
        q->priority_level = qchar->priority_level;
        if (qchar->is_aver_window) {
            q->has_aver_window = true;
            q->aver_window = qchar->aver_window;
        }
        if (qchar->mbs_max_data_burst_vol) {
            q->has_max_data_burst_vol = true;
            q->max_data_burst_vol = qchar->mbs_max_data_burst_vol;
        }
    } else {
        q->gbr = smf_mbs_5qi_is_gbr(q->five_qi);
        q->delay_critical = q->five_qi >= 82 && q->five_qi <= 90;
    }

    /* the Priority Level, Averaging Window and Maximum Data Burst Volume of the decision override those of the 5QI */
    if (dec->is_priority_level) {
        q->has_priority_level = true;
        q->priority_level = dec->priority_level;
    }
    if (dec->is_aver_window) {
        q->has_aver_window = true;
        q->aver_window = dec->aver_window;
    }
    if (dec->is_mbs_max_data_burst_vol) {
        q->has_max_data_burst_vol = true;
        q->max_data_burst_vol = dec->mbs_max_data_burst_vol;
    }
    if ((q->has_priority_level && (q->priority_level < 1 || q->priority_level > 127)) ||
            (q->has_aver_window && (q->aver_window < 1 || q->aver_window > 4095)) ||
            (q->has_max_data_burst_vol && (q->max_data_burst_vol < 1 || q->max_data_burst_vol > 2000000))) {
        *code = OpenAPI_mbs_failure_code_MBS_QOS_VALIDATION_FAILURE;
        return false;
    }
    if (dec->arp) {
        q->has_arp = true;
        q->arp_level = dec->arp->priority_level;
        q->arp_may_preempt = dec->arp->preempt_cap == OpenAPI_preemption_capability_MAY_PREEMPT;
        q->arp_preemptable = dec->arp->preempt_vuln == OpenAPI_preemption_vulnerability_PREEMPTABLE;
        if (q->arp_level < 1 || q->arp_level > 15) {
            *code = OpenAPI_mbs_failure_code_MBS_QOS_VALIDATION_FAILURE;
            return false;
        }
    }

    if (dec->gbr_dl && !smf_mbs_bitrate_parse(dec->gbr_dl, &q->gbr_dl)) {
        *code = OpenAPI_mbs_failure_code_MBS_QOS_VALIDATION_FAILURE;
        return false;
    }
    if (dec->mbr_dl && !smf_mbs_bitrate_parse(dec->mbr_dl, &q->mbr_dl)) {
        *code = OpenAPI_mbs_failure_code_MBS_QOS_VALIDATION_FAILURE;
        return false;
    }
    if (q->gbr) {
        /* a GBR flow needs its guaranteed rate, and its maximum rate is not below it */
        if (!dec->gbr_dl || q->gbr_dl == 0 || q->gbr_dl > OGS_MAX_BITRATE_NGAP || q->mbr_dl > OGS_MAX_BITRATE_NGAP ||
                (dec->mbr_dl && q->mbr_dl < q->gbr_dl)) {
            *code = OpenAPI_mbs_failure_code_MBS_QOS_VALIDATION_FAILURE;
            return false;
        }
        if (!dec->mbr_dl)
            q->mbr_dl = q->gbr_dl;
    } else {
        if (dec->gbr_dl)
            ogs_warn("MBS PCC rule [%s]: a guaranteed bit rate belongs to a GBR QoS flow, 5QI %d is not one: it is left out",
                    rule->id, q->five_qi);
        q->gbr_dl = 0;
        q->mbr_dl = 0;
    }
    rule->qos_ok = true;
    return true;
}

static bool qos_same_binding(const pcc_qos_t *a, const pcc_qos_t *b)
{
    return a->five_qi == b->five_qi && a->has_arp == b->has_arp &&
        (!a->has_arp || (a->arp_level == b->arp_level && a->arp_may_preempt == b->arp_may_preempt &&
                         a->arp_preemptable == b->arp_preemptable)) &&
        a->has_priority_level == b->has_priority_level &&
        (!a->has_priority_level || a->priority_level == b->priority_level) &&
        a->has_aver_window == b->has_aver_window && (!a->has_aver_window || a->aver_window == b->aver_window) &&
        a->has_max_data_burst_vol == b->has_max_data_burst_vol &&
        (!a->has_max_data_burst_vol || a->max_data_burst_vol == b->max_data_burst_vol);
}

/* The rules in the order of their precedence (a lower value is evaluated first), those without one last */
static int rule_before(const pcc_rule_t *a, const pcc_rule_t *b)
{
    if (a->has_precedence != b->has_precedence)
        return a->has_precedence ? -1 : 1;
    if (a->has_precedence && a->precedence != b->precedence)
        return a->precedence < b->precedence ? -1 : 1;
    if (a->order != b->order)
        return a->order < b->order ? -1 : 1;
    return 0;
}

static int sorted_rules(smf_mbs_pcc_t *pcc, pcc_rule_t **out, int max)
{
    pcc_rule_t *rule;
    int n = 0, i, j;

    ogs_list_for_each(&pcc->rules, rule) {
        if (n >= max)
            break;
        out[n++] = rule;
    }
    for (i = 1; i < n; i++) {
        pcc_rule_t *key = out[i];

        for (j = i - 1; j >= 0 && rule_before(key, out[j]) < 0; j--)
            out[j + 1] = out[j];
        out[j + 1] = key;
    }
    return n;
}

#define PCC_MAX_RULES 256

static pcc_flow_t *flow_find_key(ogs_list_t *flows, uint32_t key)
{
    pcc_flow_t *flow;

    ogs_list_for_each(flows, flow)
        if (flow->key == key)
            return flow;
    return NULL;
}

static void flows_free(ogs_list_t *flows)
{
    pcc_flow_t *flow, *next;

    ogs_list_for_each_safe(flows, next, flow) {
        ogs_list_remove(flows, flow);
        ogs_free(flow);
    }
}

/* The MBS QoS flow binding of the rules (TS 23.247 clause 6.10.1, TS 29.513 clause 6.5.3): the rules are bound in the
 * order of their precedence. The rules bound to one flow that all get the same binding parameters keep the flow, whose
 * parameters change; otherwise the binding of the rules is re-evaluated: a rule is bound to the flow that has its
 * binding parameters, and to a new flow when there is none. The rules that are not valid are inactive and not bound. */
static void bind_rules(smf_mbs_pcc_t *pcc, smf_mbs_pcc_t *before, ogs_list_t *flows, smf_mbs_pcc_result_t *result)
{
    pcc_rule_t *sorted[PCC_MAX_RULES];
    int n, i, j;
    uint32_t old_key_value[PCC_MAX_RULES];
    int num_old = 0;

    n = sorted_rules(pcc, sorted, PCC_MAX_RULES);

    for (i = 0; i < n; i++) {
        pcc_rule_t *rule = sorted[i];
        OpenAPI_mbs_failure_code_e code = OpenAPI_mbs_failure_code_NULL;
        bool was_active = false;

        if (before) {
            pcc_rule_t *old = rule_find(before, rule->id);

            was_active = old && !old->inactive && old->qos_ok;
        }
        if (!rule_resolve_qos(pcc, rule, &code)) {
            if (rule->touched || was_active)
                failure_add(result, rule->id, OpenAPI_mbs_pcc_rule_status_INACTIVE, code);
            rule->inactive = true;
            rule->qos_ok = false;
            rule->flow_key = 0;
            continue;
        }
        rule->inactive = false;
    }

    /* the flows that the bound rules already have: kept when every rule that stays in the flow gets the same
     * binding parameters (the same change of all of them), else the first rule of the flow in precedence order keeps it */
    for (i = 0; i < n; i++) {
        pcc_rule_t *rule = sorted[i];
        bool seen = false;
        bool same = true;

        if (!rule->qos_ok || !rule->flow_key)
            continue;
        for (j = 0; j < num_old; j++)
            if (old_key_value[j] == rule->flow_key)
                seen = true;
        if (seen)
            continue;
        if (num_old < PCC_MAX_RULES)
            old_key_value[num_old++] = rule->flow_key;
        for (j = i + 1; j < n; j++)
            if (sorted[j]->qos_ok && sorted[j]->flow_key == rule->flow_key &&
                    !qos_same_binding(&sorted[j]->qos, &rule->qos))
                same = false;
        if (!same) {
            /* the rules with other parameters than the first are bound again below */
            for (j = i + 1; j < n; j++)
                if (sorted[j]->qos_ok && sorted[j]->flow_key == rule->flow_key &&
                        !qos_same_binding(&sorted[j]->qos, &rule->qos))
                    sorted[j]->flow_key = 0;
        }
        if (!flow_find_key(flows, rule->flow_key)) {
            pcc_flow_t *flow = ogs_calloc(1, sizeof(*flow));

            ogs_assert(flow);
            flow->key = rule->flow_key;
            flow->qos = rule->qos;
            ogs_list_add(flows, flow);
        }
    }
    for (i = 0; i < n; i++) {
        pcc_rule_t *rule = sorted[i];
        pcc_flow_t *flow;

        if (!rule->qos_ok)
            continue;
        if (rule->flow_key) {
            /* a rule of a kept flow with parameters other than the flow's is bound again */
            flow = flow_find_key(flows, rule->flow_key);
            if (flow && qos_same_binding(&flow->qos, &rule->qos))
                continue;
            rule->flow_key = 0;
        }
        ogs_list_for_each(flows, flow)
            if (qos_same_binding(&flow->qos, &rule->qos))
                break;
        if (!flow) {
            flow = ogs_calloc(1, sizeof(*flow));
            ogs_assert(flow);
            flow->key = ++pcc->next_key;
            flow->qos = rule->qos;
            ogs_list_add(flows, flow);
        }
        rule->flow_key = flow->key;
    }

    /* the rates of the flows: the sums of the rates of the rules bound to them (TS 29.537 clause 5.2.3.2.3) */
    for (i = 0; i < n; i++) {
        pcc_rule_t *rule = sorted[i];
        pcc_flow_t *flow;

        if (!rule->qos_ok || !(flow = flow_find_key(flows, rule->flow_key)))
            continue;
        if (flow->qos.gbr) {
            flow->gbr_sum += rule->qos.gbr_dl;
            flow->mbr_sum += rule->qos.mbr_dl;
        }
    }
}

bool smf_mbs_pcc_active(const smf_mbs_sess_t *mbs_sess)
{
    pcc_rule_t *rule;

    if (!mbs_sess->pcc)
        return false;
    ogs_list_for_each(&mbs_sess->pcc->rules, rule)
        if (rule->flow_key)
            return true;
    return false;
}

static void flow_from_binding(smf_mbs_qos_flow_t *flow, const pcc_flow_t *bound)
{
    const pcc_qos_t *q = &bound->qos;

    flow->five_qi = (uint8_t)q->five_qi;
    if (q->has_arp) {
        flow->arp_present = true;
        flow->arp_priority_level = (uint8_t)q->arp_level;
        flow->arp_may_preempt = q->arp_may_preempt;
        flow->arp_preemptable = q->arp_preemptable;
    }
    if (q->gbr) {
        flow->gbr = true;
        flow->gfbr = bound->gbr_sum;
        flow->mfbr = bound->mbr_sum < bound->gbr_sum ? bound->gbr_sum : bound->mbr_sum;
    }
    flow->has_priority_level = q->has_priority_level;
    flow->priority_level = (uint8_t)q->priority_level;
    /* the Averaging Window is for a GBR flow (TS 38.413 clause 9.3.1.28) */
    flow->has_aver_window = q->has_aver_window && q->gbr;
    flow->aver_window = (uint16_t)q->aver_window;
    flow->has_max_data_burst_vol = q->has_max_data_burst_vol;
    flow->max_data_burst_vol = (uint32_t)q->max_data_burst_vol;
    flow->dynamic_5qi = q->dynamic;
    flow->delay_critical = q->delay_critical;
    flow->packet_delay_budget = (uint16_t)q->packet_delay_budget;
    flow->per_scalar = (uint8_t)q->per_scalar;
    flow->per_exponent = (uint8_t)q->per_exponent;
    flow->med_comp_num = ogs_msprintf("pcc-%u", bound->key);
    ogs_assert(flow->med_comp_num);
}

static void derive_flows(smf_mbs_pcc_t *pcc, ogs_list_t *bound, ogs_list_t *flows)
{
    pcc_flow_t *b;
    smf_mbs_qos_flow_t *flow;

    ogs_list_for_each(bound, b) {
        flow = ogs_calloc(1, sizeof(*flow));
        ogs_assert(flow);
        flow_from_binding(flow, b);
        ogs_list_add(flows, flow);
    }
    /* Why: the authorized Session-AMBR is enforced at the MB-UPF only, on the QER of the non-GBR flow or, for two or more
     * of them, on a QER that all their PDRs name.
     * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.3.2.4. */
    if (pcc->has_ambr)
        smf_mbs_qos_flows_set_session_ambr(flows, pcc->ambr);
}

/* The QERs that the flows bound need: one each, and one more for the Session-AMBR of two or more non-GBR flows */
static int bound_num_qers(const smf_mbs_pcc_t *pcc, ogs_list_t *bound)
{
    pcc_flow_t *b;
    int num = 0, num_non_gbr = 0;

    ogs_list_for_each(bound, b) {
        num++;
        if (!b->qos.gbr)
            num_non_gbr++;
    }
    return num + ((pcc->has_ambr && pcc->ambr && num_non_gbr > 1) ? 1 : 0);
}

static void qos_flows_free(ogs_list_t *flows)
{
    smf_mbs_qos_flow_t *flow, *next;

    ogs_list_for_each_safe(flows, next, flow) {
        ogs_list_remove(flows, flow);
        if (flow->med_comp_num)
            ogs_free(flow->med_comp_num);
        ogs_free(flow);
    }
}

void smf_mbs_pcc_qos_flows(smf_mbs_sess_t *mbs_sess, ogs_list_t *flows)
{
    ogs_list_t bound;

    if (!smf_mbs_pcc_active(mbs_sess))
        return;
    ogs_list_init(&bound);
    bind_rules(mbs_sess->pcc, NULL, &bound, NULL);
    qos_flows_free(flows);
    ogs_list_init(flows);
    derive_flows(mbs_sess->pcc, &bound, flows);
    flows_free(&bound);
}

/* The MBS QoS flows of the MBS service information of the session, for when no rule is bound */
static void service_info_flows(smf_mbs_sess_t *mbs_sess, ogs_list_t *flows)
{
    OpenAPI_mbs_service_info_t *info = NULL;

    if (mbs_sess->mbs_serv_info_json) {
        cJSON *json = cJSON_Parse(mbs_sess->mbs_serv_info_json);

        if (json) {
            info = OpenAPI_mbs_service_info_parseFromJSON(json);
            cJSON_Delete(json);
        }
    }
    smf_mbs_qos_flows_from_service_info(info, flows);
    if (info)
        OpenAPI_mbs_service_info_free(info);
}

/* Why: a failed modification of an active rule leaves its current version active (its QoS Decision is kept under an own
 * identifier). Returns whether a rule was brought back.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.4.1. */
static bool restore_failed_rules(smf_mbs_pcc_t *work, smf_mbs_pcc_t *orig, smf_mbs_pcc_result_t *result)
{
    smf_mbs_pcc_failure_t *failure;
    bool restored = false;

    if (!orig)
        return false;
    ogs_list_for_each(&result->failures, failure) {
        pcc_rule_t *rule, *old;
        pcc_entry_t *dec;
        char *private_id;

        if (!failure->rule_id)
            continue;
        rule = rule_find(work, failure->rule_id);
        old = rule_find(orig, failure->rule_id);
        if (!rule || !old || old->inactive || !old->qos_ok || !old->flow_key || !old->qos_dec_id)
            continue;
        dec = entry_find(&orig->qos_decs, old->qos_dec_id);
        if (!dec || !dec->obj)
            continue;
        private_id = ogs_msprintf("%s#retained", failure->rule_id);
        ogs_assert(private_id);
        entry_put(&work->qos_decs, private_id, OpenAPI_mbs_qos_dec_copy(NULL, dec->obj), qos_dec_free);
        if (rule->qos_dec_id)
            ogs_free(rule->qos_dec_id);
        rule->qos_dec_id = private_id;
        rule->has_precedence = old->has_precedence;
        rule->precedence = old->precedence;
        rule->flow_key = old->flow_key;
        rule->inactive = false;
        failure->status = OpenAPI_mbs_pcc_rule_status_ACTIVE;
        restored = true;
    }
    return restored;
}

/* The flows fit the user plane rules of the session when the flows that go and those that come are in it together for
 * one N4mb message (smf_mbs_sess_replace_flows()); a session that the MB-UPF does not know yet has no flows that go */
static bool flows_fit(smf_mbs_sess_t *mbs_sess, ogs_list_t *new_flows, bool announced)
{
    return smf_mbs_sess_flows_fit(mbs_sess, new_flows, announced);
}

/* Installs the decision, or with \p removals_only only the removal of the rules that it asks for */
static bool install_attempt(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_policy_decision_t *decision,
        smf_mbs_pcc_result_t *result, bool replace_flows, bool removals_only)
{
    smf_mbs_pcc_t *work;
    ogs_list_t bound, flows;
    pcc_rule_t *rule;
    bool announced = mbs_sess->upf_n4mb_seid != 0;     /* the MB-UPF holds the session: it knows the flows */

    ogs_assert(mbs_sess);
    ogs_assert(result);
    memset(result, 0, sizeof(*result));
    if (!decision)
        return true;

    work = pcc_copy(mbs_sess->pcc);
    apply_decision(work, decision, result, removals_only);
    ogs_list_init(&bound);
    ogs_list_init(&flows);
    bind_rules(work, mbs_sess->pcc, &bound, result);
    if (restore_failed_rules(work, mbs_sess->pcc, result)) {
        flows_free(&bound);
        bind_rules(work, mbs_sess->pcc, &bound, result);
    }

    /* the flows that fit the user plane rules of the session: those of the rules with the lowest precedence do not */
    while (bound_num_qers(work, &bound) > OGS_MAX_NUM_OF_QER) {
        pcc_flow_t *last = ogs_list_last(&bound);

        ogs_list_for_each(&work->rules, rule) {
            if (rule->flow_key == last->key) {
                failure_add(result, rule->id, OpenAPI_mbs_pcc_rule_status_INACTIVE,
                        OpenAPI_mbs_failure_code_NF_RESOURCES_UNAVAILABLE);
                rule->flow_key = 0;
                rule->inactive = true;
            }
        }
        ogs_list_remove(&bound, last);
        ogs_free(last);
    }

    if (ogs_list_first(&bound)) {
        derive_flows(work, &bound, &flows);
    } else {
        service_info_flows(mbs_sess, &flows);
    }
    flows_free(&bound);

    /* Why: the removal of rules does not fail because the flows that the session returns to do not fit: the flows of the MBS service
     * information that the PFCP session can hold are made, those that it cannot are not, and the decision is reported as failed
     * for them.
     * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.4.1. */
    if (removals_only) {
        bool dropped = false;

        while (smf_mbs_qos_flows_num_qers(&flows) > OGS_MAX_NUM_OF_QER) {
            smf_mbs_qos_flow_t *last = ogs_list_last(&flows);

            ogs_list_remove(&flows, last);
            smf_mbs_qos_flow_free(last);
            dropped = true;
        }
        if (dropped)
            failure_add(result, NULL, OpenAPI_mbs_pcc_rule_status_NULL, OpenAPI_mbs_failure_code_NF_RESOURCES_UNAVAILABLE);
    }

    /* Why: the flows that go and those that come are in the PFCP session together for one N4mb message, so when they do not fit one
     * message but the flows that come fit alone, the change is made in two messages, in turn: the flows that go leave in the first
     * and those that come are made in the second.
     * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.4.1. */
    if (replace_flows && announced && !flows_fit(mbs_sess, &flows, true) && flows_fit(mbs_sess, &flows, false) &&
            smf_mbs_sess_split_flows(mbs_sess, &flows, &result->flow_change_first))
        result->has_flow_change_first = true;

    /* Why: the MB-UPF has not been told of the flows of the service information yet, so they leave before those of the
     * rules come, and the session holds no more flows than its user plane rules.
     * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.3.2.3. */
    if (replace_flows && !announced && flows_fit(mbs_sess, &flows, false)) {
        ogs_list_t none;
        smf_mbs_flow_change_t dropped;

        ogs_list_init(&none);
        smf_mbs_sess_replace_flows(mbs_sess, &none, &dropped);
    }
    if (!flows_fit(mbs_sess, &flows, announced) ||
            (replace_flows && !smf_mbs_sess_replace_flows(mbs_sess, &flows, &result->flow_change))) {
        /* the flows do not fit: the rules of the flows that are not there are not installed, the others stay as before */
        smf_mbs_pcc_failure_t *failure;

        ogs_list_for_each(&work->rules, rule) {
            smf_mbs_qos_flow_t *old;
            bool known = false;

            if (!rule->flow_key)
                continue;
            ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, old) {
                if (old->med_comp_num && strncmp(old->med_comp_num, "pcc-", 4) == 0 &&
                        (uint32_t)atoi(old->med_comp_num + 4) == rule->flow_key)
                    known = true;
            }
            if (!known)
                failure_add(result, rule->id, OpenAPI_mbs_pcc_rule_status_INACTIVE,
                        OpenAPI_mbs_failure_code_NF_RESOURCES_UNAVAILABLE);
        }
        if (!ogs_list_first(&result->failures))
            failure_add(result, NULL, OpenAPI_mbs_pcc_rule_status_NULL, OpenAPI_mbs_failure_code_NF_RESOURCES_UNAVAILABLE);
        ogs_list_for_each(&result->failures, failure)
            ogs_error("MBS PCC: the MBS QoS flows of the decision do not fit the MBS session (rule [%s])",
                    failure->rule_id ? failure->rule_id : "-");
        qos_flows_free(&flows);
        pcc_destroy(work);
        return false;
    }
    if (replace_flows)
        ogs_list_init(&flows);  /* the flows are the session's now */
    else
        qos_flows_free(&flows);

    result->flows_changed = result->flow_change.num_added || result->flow_change.num_removed ||
        result->flow_change.qos_changed ||
        (result->has_flow_change_first && (result->flow_change_first.num_added || result->flow_change_first.num_removed ||
            result->flow_change_first.qos_changed));
    ogs_list_for_each(&work->rules, rule)
        rule->touched = false;
    pcc_destroy(mbs_sess->pcc);
    mbs_sess->pcc = work;
    result->decision_applied = true;
    return true;
}

/* Whether the decision removes a rule that the session has */
static bool decision_removes_a_rule(const smf_mbs_pcc_t *pcc, const OpenAPI_mbs_policy_decision_t *decision)
{
    OpenAPI_lnode_t *node;

    if (!pcc)
        return false;
    if (decision->is_mbs_pcc_rules_null && ogs_list_first(&pcc->rules))
        return true;
    if (decision->mbs_pcc_rules)
        OpenAPI_list_for_each(decision->mbs_pcc_rules, node) {
            OpenAPI_map_t *pair = node->data;

            if (pair && pair->key && !pair->value && rule_find((smf_mbs_pcc_t *)pcc, pair->key))
                return true;
        }
    return false;
}

bool smf_mbs_pcc_install(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_policy_decision_t *decision,
        smf_mbs_pcc_result_t *result, bool replace_flows)
{
    smf_mbs_pcc_result_t kept;
    smf_mbs_pcc_failure_t *failure, *next;

    if (install_attempt(mbs_sess, decision, result, replace_flows, false))
        return true;
    if (!decision || !decision_removes_a_rule(mbs_sess->pcc, decision))
        return false;

    /* Why: the removal of a rule does not fail because the other rules of the decision do not fit, it is retained and done
     * with the rules that stay; the rules that do not fit are reported as failed (a removal that needs flows of the service
     * information that do not fit with the flows that go is not done, it is left as the decision as a whole).
     * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.4.1. */
    if (!install_attempt(mbs_sess, decision, &kept, replace_flows, true)) {
        smf_mbs_pcc_result_clear(&kept);
        return false;
    }
    result->flow_change = kept.flow_change;
    result->has_flow_change_first = kept.has_flow_change_first;
    result->flow_change_first = kept.flow_change_first;
    result->flows_changed = kept.flows_changed;
    result->decision_applied = true;
    ogs_list_for_each_safe(&kept.failures, next, failure)
        failure_add(result, failure->rule_id, failure->status, failure->code);
    smf_mbs_pcc_result_clear(&kept);
    return true;
}

bool smf_mbs_pcc_resync_flows(smf_mbs_sess_t *mbs_sess, smf_mbs_pcc_result_t *result)
{
    ogs_list_t flows;

    ogs_assert(mbs_sess);
    ogs_assert(result);
    memset(result, 0, sizeof(*result));
    ogs_list_init(&flows);
    service_info_flows(mbs_sess, &flows);
    smf_mbs_pcc_qos_flows(mbs_sess, &flows);
    if (!smf_mbs_sess_replace_flows(mbs_sess, &flows, &result->flow_change)) {
        qos_flows_free(&flows);
        return false;
    }
    result->flows_changed = result->flow_change.num_added || result->flow_change.num_removed ||
        result->flow_change.qos_changed;
    return true;
}

OpenAPI_list_t *smf_mbs_pcc_rule_ids_of_flow(const smf_mbs_sess_t *mbs_sess, const char *flow_key)
{
    OpenAPI_list_t *ids = NULL;
    pcc_rule_t *rule;
    uint32_t key;

    if (!mbs_sess->pcc || !flow_key || strncmp(flow_key, "pcc-", 4) != 0)
        return NULL;
    key = (uint32_t)atoi(flow_key + 4);
    ogs_list_for_each(&mbs_sess->pcc->rules, rule) {
        if (rule->flow_key != key)
            continue;
        if (!ids)
            ids = OpenAPI_list_create();
        OpenAPI_list_add(ids, ogs_strdup(rule->id));
    }
    return ids;
}

bool smf_mbs_pcc_charging(const smf_mbs_sess_t *mbs_sess, uint32_t *rating_group, OpenAPI_metering_method_e *method)
{
    pcc_rule_t *sorted[PCC_MAX_RULES];
    int n, i;

    if (!mbs_sess->pcc)
        return false;
    n = sorted_rules(mbs_sess->pcc, sorted, PCC_MAX_RULES);
    for (i = 0; i < n; i++) {
        pcc_entry_t *entry;
        OpenAPI_mbs_charging_data_t *chg;

        if (sorted[i]->inactive || !sorted[i]->chg_id)
            continue;
        entry = entry_find(&mbs_sess->pcc->charging, sorted[i]->chg_id);
        chg = entry ? entry->obj : NULL;
        if (!chg)
            continue;
        if (rating_group)
            *rating_group = chg->is_mbs_rating_grp ? (uint32_t)chg->mbs_rating_grp : 0;
        if (method)
            *method = chg->metering_method;
        return true;
    }
    return false;
}

bool smf_mbs_pcc_trigger_armed(const smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_pcrt_e trigger)
{
    if (!mbs_sess->pcc || !mbs_sess->pcc->has_pcrts)
        return true;
    return trigger == OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE ? mbs_sess->pcc->pcrt_session_update : false;
}

/* One MbsReport for the rules with the same status and failure code, one for a failure of the decision */
OpenAPI_mbs_error_report_t *smf_mbs_pcc_build_error_report(smf_mbs_pcc_result_t *result)
{
    OpenAPI_mbs_error_report_t *report = NULL;
    smf_mbs_pcc_failure_t *failure, *other;

    ogs_list_for_each(&result->failures, failure) {
        OpenAPI_mbs_report_t *mbs_report;
        bool first = true;

        /* the first failure of a status and code builds the report of all of them */
        ogs_list_for_each(&result->failures, other) {
            if (other == failure)
                break;
            if (other->rule_id && failure->rule_id && other->status == failure->status && other->code == failure->code)
                first = false;
        }
        if (!first)
            continue;
        mbs_report = ogs_calloc(1, sizeof(*mbs_report));
        ogs_assert(mbs_report);
        mbs_report->failure_code = failure->code;
        if (failure->rule_id) {
            mbs_report->mbs_pcc_rule_status = failure->status;
            mbs_report->mbs_pcc_rule_ids = OpenAPI_list_create();
            ogs_list_for_each(&result->failures, other)
                if (other->rule_id && other->status == failure->status && other->code == failure->code)
                    OpenAPI_list_add(mbs_report->mbs_pcc_rule_ids, ogs_strdup(other->rule_id));
        }
        if (!report) {
            report = ogs_calloc(1, sizeof(*report));
            ogs_assert(report);
            report->mbs_reports = OpenAPI_list_create();
        }
        OpenAPI_list_add(report->mbs_reports, mbs_report);
    }
    return report;
}

OpenAPI_mbs_error_report_t *smf_mbs_pcc_report_rules(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_failure_code_e code)
{
    smf_mbs_pcc_result_t result;
    OpenAPI_mbs_error_report_t *report;
    pcc_rule_t *rule;

    if (!mbs_sess->pcc)
        return NULL;
    memset(&result, 0, sizeof(result));
    ogs_list_for_each(&mbs_sess->pcc->rules, rule)
        if (rule->flow_key)
            failure_add(&result, rule->id, OpenAPI_mbs_pcc_rule_status_INACTIVE, code);
    report = smf_mbs_pcc_build_error_report(&result);
    smf_mbs_pcc_result_clear(&result);
    return report;
}
