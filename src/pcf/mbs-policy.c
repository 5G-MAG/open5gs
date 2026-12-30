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

#include <ctype.h>
#include "mbs-policy.h"
#include "ogs-app.h"

static ogs_list_t policy_list;
static ogs_list_t appctx_list;
static int area_sess_pol_id_last;

typedef struct authorized_s {
    ogs_lnode_t lnode;
    char *key;
    OpenAPI_mbs_policy_decision_t *decision;
} authorized_t;
static ogs_list_t authorized_list;

static pcf_mbs_config_t self_config;

/* A copy of a model object through its JSON form, which every generated model supports */
#define DUP(name, src) ({ \
    cJSON *json_ = (src) ? OpenAPI_##name##_convertToJSON((OpenAPI_##name##_t *)(src)) : NULL; \
    OpenAPI_##name##_t *copy_ = json_ ? OpenAPI_##name##_parseFromJSON(json_) : NULL; \
    if (json_) cJSON_Delete(json_); \
    copy_; })

static void config_clear(pcf_mbs_config_t *config)
{
    int i;

    if (config->session_ambr)
        ogs_free(config->session_ambr);
    if (config->alt_api_root)
        ogs_free(config->alt_api_root);
    if (config->alt_nf_id)
        ogs_free(config->alt_nf_id);
    for (i = 0; i < config->num_qos_char; i++)
        if (config->qos_char[i].packet_error_rate)
            ogs_free(config->qos_char[i].packet_error_rate);
    memset(config, 0, sizeof(*config));
}

void pcf_mbs_config_default(pcf_mbs_config_t *config)
{
    ogs_assert(config);
    config_clear(config);

    /* "as set by the operator": the values below are the operator's when pcf.yaml gives none */
    config->default_max_bitrate = 10 * 1000 * 1000;
    config->qi_audio = 1;           /* TS 29.513 V19.7.0 table 7.5.2-1: audio 5QI 1, video 5QI 2, others 5QI 9 */
    config->qi_video = 2;
    /* The table allows two 5QIs for an application component and the operator chooses (pcf.mbsPolicy.qi.application); 2 is not its value.
     * Basis: 3GPP TS 29.513 V19.7.0, clause 7.5.2. */
    config->qi_application = 2;
    config->qi_other = 9;
    config->qi_qos_ref = 9;
    /* The ARP is as configured by the operator and no value is given; 9 is the first level outside the levels 1 to 8 for prioritized services.
     * Basis: 3GPP TS 29.513 V19.7.0, clause 7.5.2. */
    config->arp_priority_level = 9;
    config->arp_preempt_cap = OpenAPI_preemption_capability_NOT_PREEMPT;
    config->arp_preempt_vuln = OpenAPI_preemption_vulnerability_PREEMPTABLE;
    /* A failure leaves the rules as they are unless the operator chose, and a reinstall that fails again is reported again.
     * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.4.1. */
    config->failure_retries = PCF_MBS_FAILURE_RETRIES_DEFAULT;
}

pcf_mbs_config_t *pcf_mbs_config(void)
{
    return &self_config;
}

void pcf_mbs_policy_init(void)
{
    ogs_list_init(&policy_list);
    ogs_list_init(&appctx_list);
    ogs_list_init(&authorized_list);
    area_sess_pol_id_last = 0;
    pcf_mbs_config_default(&self_config);
}

static void policy_free(pcf_mbs_policy_t *policy)
{
    if (policy->id) ogs_free(policy->id);
    if (policy->session_key) ogs_free(policy->session_key);
    if (policy->ctxt) OpenAPI_mbs_policy_ctxt_data_free(policy->ctxt);
    if (policy->decision) OpenAPI_mbs_policy_decision_free(policy->decision);
    ogs_free(policy);
}

static void appctx_free(pcf_mbs_appctx_t *appctx)
{
    if (appctx->id) ogs_free(appctx->id);
    if (appctx->session_key) ogs_free(appctx->session_key);
    if (appctx->ctxt) OpenAPI_mbs_app_session_ctxt_free(appctx->ctxt);
    if (appctx->decision) OpenAPI_mbs_policy_decision_free(appctx->decision);
    ogs_free(appctx);
}

void pcf_mbs_policy_final(void)
{
    pcf_mbs_policy_t *policy, *next;
    pcf_mbs_appctx_t *appctx, *actx_next;
    authorized_t *authorized, *anext;

    ogs_list_for_each_safe(&appctx_list, actx_next, appctx) {
        ogs_list_remove(&appctx_list, appctx);
        appctx_free(appctx);
    }

    ogs_list_for_each_safe(&policy_list, next, policy) {
        ogs_list_remove(&policy_list, policy);
        policy_free(policy);
    }
    ogs_list_for_each_safe(&authorized_list, anext, authorized) {
        ogs_list_remove(&authorized_list, authorized);
        ogs_free(authorized->key);
        OpenAPI_mbs_policy_decision_free(authorized->decision);
        ogs_free(authorized);
    }
    config_clear(&self_config);
}

/* The MBS Session ID as a string key: a TMGI, or a source specific IP multicast address.
 * Basis: 3GPP TS 29.571 V19.7.0, clause 5.9.4.1. */
char *pcf_mbs_session_key(const OpenAPI_mbs_session_id_t *id, bool is_area, int area_sess_pol_id)
{
    char *key = NULL;
    const char *nid = (id && id->nid) ? id->nid : "";

    if (!id) return NULL;
    if (id->tmgi && id->tmgi->mbs_service_id && id->tmgi->plmn_id &&
            id->tmgi->plmn_id->mcc && id->tmgi->plmn_id->mnc) {
        key = ogs_msprintf("tmgi-%s-%s%s-%s", id->tmgi->mbs_service_id, id->tmgi->plmn_id->mcc,
                id->tmgi->plmn_id->mnc, nid);
    } else if (id->ssm && id->ssm->dest_ip_addr) {
        OpenAPI_ip_addr_t *src = id->ssm->source_ip_addr, *dst = id->ssm->dest_ip_addr;
        key = ogs_msprintf("ssm-%s-%s-%s",
                src ? (src->ipv4_addr ? src->ipv4_addr : (src->ipv6_addr ? src->ipv6_addr : "")) : "",
                dst->ipv4_addr ? dst->ipv4_addr : (dst->ipv6_addr ? dst->ipv6_addr : ""), nid);
    }
    if (key && is_area) {
        char *with_area = ogs_msprintf("%s#%d", key, area_sess_pol_id);
        ogs_free(key);
        key = with_area;
    }
    return key;
}

bool pcf_mbs_session_in_use(const char *base_key)
{
    pcf_mbs_policy_t *policy;
    pcf_mbs_appctx_t *appctx;
    size_t len;

    if (!base_key) return false;
    len = strlen(base_key);
    /* the key of a location-dependent session is the key of the MBS session with "#" and the Area Session Policy ID */
    ogs_list_for_each(&policy_list, policy)
        if (!strncmp(policy->session_key, base_key, len) && (!policy->session_key[len] || policy->session_key[len] == '#'))
            return true;
    ogs_list_for_each(&appctx_list, appctx)
        if (!strncmp(appctx->session_key, base_key, len) && (!appctx->session_key[len] || appctx->session_key[len] == '#'))
            return true;
    return false;
}

/* The key of the MBS Session policy control data: the source specific multicast address that is the MBS session ID, or the
 * AF application identifier of the service information.
 * Basis: 3GPP TS 29.519 V19.9.0, clause 5.4.2.32. */
char *pcf_mbs_udr_key(const OpenAPI_mbs_session_id_t *id, const char *af_app_id, int which)
{
    OpenAPI_mbs_sess_pol_data_id_t key;
    OpenAPI_mbs_session_id_t session;
    cJSON *json;
    char *text;

    memset(&key, 0, sizeof(key));
    if (which == 0) {
        if (!id || !id->ssm || !id->ssm->dest_ip_addr ||
                (!id->ssm->dest_ip_addr->ipv4_addr && !id->ssm->dest_ip_addr->ipv6_addr))
            return NULL;
        /* only the source specific multicast address names the session, not the TMGI or the NID that may come with it */
        memset(&session, 0, sizeof(session));
        session.ssm = id->ssm;
        key.mbs_session_id = &session;
    } else {
        if (!af_app_id || !af_app_id[0]) return NULL;
        key.af_app_id = (char *)af_app_id;
    }
    json = OpenAPI_mbs_sess_pol_data_id_convertToJSON(&key);
    if (!json) return NULL;
    text = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    if (text) {
        char *copy = ogs_strdup(text);

        cJSON_free(text);
        return copy;
    }
    return NULL;
}

pcf_mbs_policy_t *pcf_mbs_policy_find(const char *id)
{
    pcf_mbs_policy_t *policy;

    if (!id) return NULL;
    ogs_list_for_each(&policy_list, policy)
        if (!strcmp(policy->id, id)) return policy;
    return NULL;
}

pcf_mbs_policy_t *pcf_mbs_policy_find_by_session(const char *session_key)
{
    pcf_mbs_policy_t *policy;

    if (!session_key) return NULL;
    ogs_list_for_each(&policy_list, policy)
        if (!strcmp(policy->session_key, session_key)) return policy;
    return NULL;
}

const OpenAPI_mbs_policy_decision_t *pcf_mbs_authorized_decision(const char *session_key)
{
    authorized_t *authorized;

    if (!session_key) return NULL;
    ogs_list_for_each(&authorized_list, authorized)
        if (!strcmp(authorized->key, session_key)) return authorized->decision;
    return NULL;
}

void pcf_mbs_authorized_decision_set(const char *session_key, OpenAPI_mbs_policy_decision_t *decision)
{
    authorized_t *authorized;

    ogs_assert(session_key);
    ogs_list_for_each(&authorized_list, authorized) {
        if (strcmp(authorized->key, session_key)) continue;
        OpenAPI_mbs_policy_decision_free(authorized->decision);
        if (decision) {
            authorized->decision = decision;
        } else {
            ogs_list_remove(&authorized_list, authorized);
            ogs_free(authorized->key);
            ogs_free(authorized);
        }
        return;
    }
    if (!decision) return;
    authorized = ogs_calloc(1, sizeof(*authorized));
    ogs_assert(authorized);
    authorized->key = ogs_strdup(session_key);
    authorized->decision = decision;
    ogs_list_add(&authorized_list, authorized);
}

/* TS 23.501 V19.9.0 table 5.7.4-1: the 5QIs of the GBR and the delay critical GBR resource types */
static bool qi_is_gbr(int qi)
{
    switch (qi) {
    case 1: case 2: case 3: case 4: case 65: case 66: case 67: case 71: case 72: case 73: case 74: case 75: case 76:
        return true;
    default:
        return qi >= 82 && qi <= 90;
    }
}

/* TS 23.501 V19.9.0 table 5.7.4-1: the 5QIs that are standardized, with the characteristics in the table */
static bool qi_is_standardized(int qi)
{
    switch (qi) {
    case 5: case 6: case 7: case 8: case 9: case 10: case 69: case 70: case 79: case 80:
        return true;
    default:
        return qi_is_gbr(qi);
    }
}

/* The set of MBS QoS characteristics that the operator configured for a dynamically assigned 5QI, NULL for any other 5QI */
static const pcf_mbs_qos_char_t *config_qos_char(const pcf_mbs_config_t *config, int qi)
{
    int i;

    for (i = 0; i < config->num_qos_char; i++)
        if (config->qos_char[i].qi == qi) return &config->qos_char[i];
    return NULL;
}

/* A dynamically assigned 5QI is a GBR one when the resource type of its set says so, a standardized one when the table says so */
static bool config_qi_is_gbr(const pcf_mbs_config_t *config, int qi)
{
    const pcf_mbs_qos_char_t *chr = config_qos_char(config, qi);

    return chr ? chr->resource_type != OpenAPI_qos_resource_type_NON_GBR : qi_is_gbr(qi);
}

/* The values that the operator configured for a standardized 5QI instead of those of the table, NULL when there are none */
static const pcf_mbs_qos_override_t *config_qos_override(const pcf_mbs_config_t *config, int qi)
{
    int i;

    for (i = 0; i < config->num_qos_override; i++)
        if (config->qos_override[i].qi == qi) return &config->qos_override[i];
    return NULL;
}

/* The entry of a map list with the key, NULL when there is none */
static OpenAPI_map_t *map_entry(OpenAPI_list_t *list, const char *key)
{
    OpenAPI_lnode_t *node;

    if (!list || !key) return NULL;
    OpenAPI_list_for_each(list, node) {
        OpenAPI_map_t *kv = node->data;
        if (kv->key && !strcmp(kv->key, key)) return kv;
    }
    return NULL;
}

/* A flow description that the PCF cannot handle is rejected, so only a "permit out" filter that compiles is accepted.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.2.2.2. */
static bool flow_description_ok(const char *description)
{
    ogs_ipfw_rule_t rule;

    if (!description || ogs_strncasecmp(description, "permit out ", 11)) return false;
    memset(&rule, 0, sizeof(rule));
    return ogs_ipfw_compile_rule(&rule, (char *)description) == OGS_OK;
}

typedef struct comp_qos_s {
    int num;
    int qi;
    uint64_t max;
    uint64_t gbr;
    bool has_gbr;
    bool has_aver_window;
    int aver_window;
    bool has_priority_level;
    int priority_level;
    bool has_max_data_burst_vol;
    int max_data_burst_vol;
    OpenAPI_arp_t arp;
} comp_qos_t;

/* The 5QI of a component that is already in the session, or of any component of it */
static int previous_qi(const OpenAPI_mbs_policy_decision_t *previous, int num, bool *found)
{
    OpenAPI_map_t *kv;
    OpenAPI_mbs_qos_dec_t *dec = NULL;
    char id[32];

    *found = false;
    if (!previous || !previous->mbs_qos_decs) return 0;
    snprintf(id, sizeof(id), "qos-%d", num);
    kv = map_entry(previous->mbs_qos_decs, id);
    if (kv) dec = kv->value;
    if (!dec && previous->mbs_qos_decs->first)
        dec = ((OpenAPI_map_t *)previous->mbs_qos_decs->first->data)->value;
    if (dec && dec->is__5qi) {
        *found = true;
        return dec->_5qi;
    }
    return 0;
}

/* The 5QI, the data rates and the ARP of a media component come from its service information, else from the operator.
 * Basis: 3GPP TS 29.513 V19.7.0, clause 7.5.2. */
static void derive_component(const pcf_mbs_config_t *config, const OpenAPI_mbs_service_info_t *service_info,
        const OpenAPI_mbs_media_comp_t *comp, const OpenAPI_mbs_policy_decision_t *previous, comp_qos_t *qos)
{
    OpenAPI_reserv_priority_e res_prio;

    memset(qos, 0, sizeof(*qos));
    qos->num = comp->mbs_med_comp_num;

    if (comp->mbs_media_info) {
        const OpenAPI_mbs_media_info_t *info = comp->mbs_media_info;
        bool found;
        int prev;

        switch (info->mbs_med_type) {
        case OpenAPI_media_type_AUDIO: qos->qi = config->qi_audio; break;
        case OpenAPI_media_type_VIDEO: qos->qi = config->qi_video; break;
        case OpenAPI_media_type_APPLICATION:
            /* A flow that stays keeps its 5QI, and a flow that is added is derived with the flows of the session in mind.
             * Basis: 3GPP TS 29.513 V19.7.0, clause 7.5.2. */
            prev = previous_qi(previous, comp->mbs_med_comp_num, &found);
            qos->qi = found ? prev : config->qi_application;
            break;
        default: qos->qi = config->qi_other; break;
        }
        qos->max = info->max_req_mbs_bw_dl ? ogs_sbi_bitrate_from_string(info->max_req_mbs_bw_dl) :
                config->default_max_bitrate;
        if (config_qi_is_gbr(config, qos->qi)) {
            qos->has_gbr = true;
            if (info->min_req_mbs_bw_dl) qos->gbr = ogs_sbi_bitrate_from_string(info->min_req_mbs_bw_dl);
            else if (config->gbr_bitrate) qos->gbr = config->gbr_bitrate;
            else qos->gbr = qos->max;
        }
    } else if (comp->mbs_qo_s_req) {
        const OpenAPI_mbs_qo_s_req_t *req = comp->mbs_qo_s_req;

        qos->qi = req->_5qi;
        qos->max = req->max_bit_rate ? ogs_sbi_bitrate_from_string(req->max_bit_rate) : config->default_max_bitrate;
        if (config_qi_is_gbr(config, qos->qi)) {
            qos->has_gbr = true;
            if (req->guar_bit_rate) qos->gbr = ogs_sbi_bitrate_from_string(req->guar_bit_rate);
            else if (config->gbr_bitrate) qos->gbr = config->gbr_bitrate;
            else qos->gbr = qos->max;
        }
        if (req->is_aver_window) {
            qos->has_aver_window = true;
            qos->aver_window = req->aver_window;
        }
    } else {
        /* A component that cites only a qosRef takes the 5QI and the rates that the operator configured.
         * Basis: 3GPP TS 29.513 V19.7.0, clause 7.5.2. */
        qos->qi = config->qi_qos_ref;
        qos->max = config->default_max_bitrate;
        if (config_qi_is_gbr(config, qos->qi)) {
            qos->has_gbr = true;
            qos->gbr = config->gbr_bitrate ? config->gbr_bitrate : qos->max;
        }
    }

    /* The guaranteed rate stays within the limit that the network supports, so it is never above the maximum.
     * Basis: 3GPP TS 29.513 V19.7.0, clause 7.5.2. */
    if (qos->has_gbr && qos->gbr > qos->max) qos->gbr = qos->max;

    /* A standardized 5QI whose priority level, averaging window or maximum data burst volume the operator wants different from the
     * table gets them in the QoS decision; an averaging window of the request stays.
     * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.3.2.3. */
    if (qi_is_standardized(qos->qi)) {
        const pcf_mbs_qos_override_t *over = config_qos_override(config, qos->qi);

        if (over) {
            qos->has_priority_level = over->has_priority_level;
            qos->priority_level = over->priority_level;
            qos->has_max_data_burst_vol = over->has_max_data_burst_vol;
            qos->max_data_burst_vol = over->max_data_burst_vol;
            if (over->has_aver_window && !qos->has_aver_window) {
                qos->has_aver_window = true;
                qos->aver_window = over->aver_window;
            }
        }
    }

    /* The reservation priority of the component takes precedence over that of the MBS service information.
     * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.17. */
    res_prio = comp->mbs_sdf_res_prio != OpenAPI_reserv_priority_NULL ? comp->mbs_sdf_res_prio :
            service_info->mbs_sdf_res_prio;
    if (comp->mbs_qo_s_req && comp->mbs_qo_s_req->req_mbs_arp) {
        qos->arp = *comp->mbs_qo_s_req->req_mbs_arp;
    } else if (res_prio > OpenAPI_reserv_priority_NULL && res_prio <= PCF_MBS_MAX_RES_PRIO &&
            config->sdf_res_prio[res_prio].set) {
        /* Why: the operator's algorithm for a reservation priority is its table; the priority with no entry keeps the operator's ARP.
         * Basis: 3GPP TS 29.513 V19.7.0, clause 7.5.2. */
        qos->arp.priority_level = config->sdf_res_prio[res_prio].priority_level;
        qos->arp.preempt_cap = config->sdf_res_prio[res_prio].preempt_cap;
        qos->arp.preempt_vuln = config->sdf_res_prio[res_prio].preempt_vuln;
    } else {
        qos->arp.priority_level = config->arp_priority_level;
        qos->arp.preempt_cap = config->arp_preempt_cap;
        qos->arp.preempt_vuln = config->arp_preempt_vuln;
    }
}

/* Service information that the PCF cannot authorize from is rejected as invalid, and a bad flow description is its own cause.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.2.2.2. */
static bool service_info_valid(const OpenAPI_mbs_service_info_t *info, pcf_mbs_result_e *result)
{
    OpenAPI_lnode_t *node;

    if (!info->mbs_media_comps || !info->mbs_media_comps->count) {
        *result = PCF_MBS_INVALID_MBS_SERVICE_INFO;
        return false;
    }
    OpenAPI_list_for_each(info->mbs_media_comps, node) {
        OpenAPI_map_t *kv = node->data;
        OpenAPI_mbs_media_comp_t *comp = kv->value;
        char key[32];

        if (!comp || comp->mbs_med_comp_num < 0) {
            *result = PCF_MBS_INVALID_MBS_SERVICE_INFO;
            return false;
        }
        /* the key of the map is the mbsMedCompNum of its value */
        snprintf(key, sizeof(key), "%d", comp->mbs_med_comp_num);
        if (!kv->key || strcmp(kv->key, key)) {
            *result = PCF_MBS_INVALID_MBS_SERVICE_INFO;
            return false;
        }
        /* nothing to derive the QoS of the component from: insufficient */
        if (!comp->mbs_media_info && !comp->mbs_qo_s_req && !comp->qos_ref) {
            *result = PCF_MBS_INVALID_MBS_SERVICE_INFO;
            return false;
        }
        if (comp->mbs_qo_s_req && (comp->mbs_qo_s_req->_5qi < 0 || comp->mbs_qo_s_req->_5qi > 255)) {
            *result = PCF_MBS_INVALID_MBS_SERVICE_INFO;
            return false;
        }
    }
    /* the flow descriptions are checked after the rest, so that a bad component is reported as invalid first */
    OpenAPI_list_for_each(info->mbs_media_comps, node) {
        OpenAPI_mbs_media_comp_t *comp = ((OpenAPI_map_t *)node->data)->value;
        OpenAPI_lnode_t *flow;

        if (!comp->mbs_flow_descs) continue;
        OpenAPI_list_for_each(comp->mbs_flow_descs, flow) {
            if (!flow_description_ok(flow->data)) {
                *result = PCF_MBS_FILTER_RESTRICTIONS_NOT_RESPECTED;
                return false;
            }
        }
    }
    return true;
}

static void decision_add_comp(OpenAPI_mbs_policy_decision_t *decision, const comp_qos_t *qos,
        const OpenAPI_mbs_media_comp_t *comp)
{
    OpenAPI_mbs_pcc_rule_t *rule;
    OpenAPI_mbs_qos_dec_t *dec;
    OpenAPI_list_t *flows, *refs;
    OpenAPI_lnode_t *node;
    char id[32];

    snprintf(id, sizeof(id), "qos-%d", qos->num);
    dec = ogs_calloc(1, sizeof(*dec));
    ogs_assert(dec);
    dec->mbs_qos_id = ogs_strdup(id);
    dec->is__5qi = true;
    dec->_5qi = qos->qi;
    dec->mbr_dl = ogs_sbi_bitrate_to_string(qos->max, OGS_SBI_BITRATE_BPS);
    if (qos->has_gbr)
        dec->gbr_dl = ogs_sbi_bitrate_to_string(qos->gbr, OGS_SBI_BITRATE_BPS);
    dec->arp = ogs_calloc(1, sizeof(*dec->arp));
    ogs_assert(dec->arp);
    *dec->arp = qos->arp;
    if (qos->has_aver_window) {
        dec->is_aver_window = true;
        dec->aver_window = qos->aver_window;
    }
    if (qos->has_priority_level) {
        dec->is_priority_level = true;
        dec->priority_level = qos->priority_level;
    }
    if (qos->has_max_data_burst_vol) {
        dec->is_mbs_max_data_burst_vol = true;
        dec->mbs_max_data_burst_vol = qos->max_data_burst_vol;
    }
    OpenAPI_list_add(decision->mbs_qos_decs, OpenAPI_map_create(ogs_strdup(id), dec));

    flows = OpenAPI_list_create();
    ogs_assert(flows);
    if (comp->mbs_flow_descs)
        OpenAPI_list_for_each(comp->mbs_flow_descs, node)
            OpenAPI_list_add(flows, ogs_strdup(node->data));
    refs = OpenAPI_list_create();
    ogs_assert(refs);
    OpenAPI_list_add(refs, ogs_strdup(id));
    snprintf(id, sizeof(id), "rule-%d", qos->num);
    rule = ogs_calloc(1, sizeof(*rule));
    ogs_assert(rule);
    rule->mbs_pcc_rule_id = ogs_strdup(id);
    rule->mbs_dl_ip_flow_info = flows;
    rule->is_precedence = true;
    /* The precedence is the number of the media component, kept in the range that the attribute has: a component number above 255
     * gets 255, the lowest precedence.
     * Basis: TS 29.537 V19.3.0 clause 6.1.6.2.7: "It includes an integer value in the range of 0 to 255 (decimal)." */
    rule->precedence = qos->num > 255 ? 255 : qos->num;
    rule->ref_mbs_qos_dec = refs;
    OpenAPI_list_add(decision->mbs_pcc_rules, OpenAPI_map_create(ogs_strdup(id), rule));
}

static OpenAPI_mbs_policy_decision_t *decision_new(void)
{
    OpenAPI_mbs_policy_decision_t *decision = ogs_calloc(1, sizeof(*decision));

    ogs_assert(decision);
    decision->mbs_pcc_rules = OpenAPI_list_create();
    decision->mbs_qos_decs = OpenAPI_list_create();
    ogs_assert(decision->mbs_pcc_rules && decision->mbs_qos_decs);
    return decision;
}

static OpenAPI_map_t *qos_char_entry(const pcf_mbs_qos_char_t *chr)
{
    OpenAPI_mbs_qos_char_t *out;
    char key[16];

    out = OpenAPI_mbs_qos_char_create(chr->qi, chr->priority_level, chr->resource_type, chr->packet_delay_budget,
            ogs_strdup(chr->packet_error_rate), chr->has_aver_window, chr->aver_window, chr->max_data_burst_vol);
    ogs_assert(out);
    snprintf(key, sizeof(key), "%d", chr->qi);
    return OpenAPI_map_create(ogs_strdup(key), out);
}

/* The sets of MBS QoS characteristics that the decision needs: the ones provisioned to the association before stay as they were,
 * and the one of every dynamically assigned 5QI that the QoS decisions name and the association has none for is added.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.3.2.3. */
static void decision_provision_chars(const pcf_mbs_config_t *config, OpenAPI_mbs_policy_decision_t *decision,
        const OpenAPI_mbs_policy_decision_t *previous)
{
    OpenAPI_lnode_t *node;

    if (previous && previous->mbs_qos_chars)
        OpenAPI_list_for_each(previous->mbs_qos_chars, node) {
            OpenAPI_map_t *kv = node->data;

            if (!kv->value || map_entry(decision->mbs_qos_chars, kv->key)) continue;
            if (!decision->mbs_qos_chars) decision->mbs_qos_chars = OpenAPI_list_create();
            ogs_assert(decision->mbs_qos_chars);
            OpenAPI_list_add(decision->mbs_qos_chars,
                    OpenAPI_map_create(ogs_strdup(kv->key), DUP(mbs_qos_char, kv->value)));
        }

    if (!decision->mbs_qos_decs) return;
    OpenAPI_list_for_each(decision->mbs_qos_decs, node) {
        const OpenAPI_mbs_qos_dec_t *dec = ((OpenAPI_map_t *)node->data)->value;
        const pcf_mbs_qos_char_t *chr;
        OpenAPI_map_t *entry;

        if (!dec || !dec->is__5qi) continue;
        chr = config_qos_char(config, dec->_5qi);
        if (!chr) continue;
        entry = qos_char_entry(chr);
        if (map_entry(decision->mbs_qos_chars, entry->key)) {
            OpenAPI_mbs_qos_char_free(entry->value);
            ogs_free(entry->key);
            OpenAPI_map_free(entry);
            continue;
        }
        if (!decision->mbs_qos_chars) decision->mbs_qos_chars = OpenAPI_list_create();
        ogs_assert(decision->mbs_qos_chars);
        OpenAPI_list_add(decision->mbs_qos_chars, entry);
    }
}

/* The highest ARP level of the UDR data bounds the ARP priority level of a component. A level that the request asks for and the data does
 * not allow is not authorized; the one that the operator gives is brought to the level.
 * Basis: 3GPP TS 29.519 V19.9.0, clause 5.4.2.31. */
static bool arp_level_respected(const pcf_mbs_config_t *config, const OpenAPI_mbs_sess_pol_ctrl_data_t *udr,
        const OpenAPI_mbs_media_comp_t *comp, comp_qos_t *qos)
{
    int max;

    if (!udr || !udr->is_max_mbs_arp_level) return true;
    max = udr->max_mbs_arp_level;
    if (config->max_arp_is_value ? qos->arp.priority_level <= max : qos->arp.priority_level >= max) return true;
    if (comp->mbs_qo_s_req && comp->mbs_qo_s_req->req_mbs_arp) return false;
    qos->arp.priority_level = max;
    return true;
}

/* The MBS Session policy control data of the UDR bound the authorization next to the operator policies: the 5QI of every QoS
 * decision is one of the allowed 5QIs, the guaranteed bit rates of the GBR QoS decisions add up to no more than the maximum
 * aggregated bit rate of the GBR QoS flows, and the MBS Session-AMBR is not above the maximum one.
 * Basis: 3GPP TS 29.519 V19.9.0, clause 5.4.2.31. */
static bool udr_data_respected(const OpenAPI_mbs_sess_pol_ctrl_data_t *udr, OpenAPI_mbs_policy_decision_t *out,
        const char *requested_ambr)
{
    OpenAPI_lnode_t *node;
    uint64_t gbr_total = 0;

    if (!udr) return true;
    if (out->mbs_qos_decs) {
        OpenAPI_list_for_each(out->mbs_qos_decs, node) {
            const OpenAPI_mbs_qos_dec_t *dec = ((OpenAPI_map_t *)node->data)->value;

            if (!dec) continue;
            if (udr->_5qis && udr->_5qis->count && dec->is__5qi) {
                OpenAPI_lnode_t *allowed;
                bool found = false;

                OpenAPI_list_for_each(udr->_5qis, allowed)
                    if (allowed->data && (int)*(double *)allowed->data == dec->_5qi) found = true;
                if (!found) return false;
            }
            if (dec->gbr_dl) gbr_total += ogs_sbi_bitrate_from_string(dec->gbr_dl);
        }
    }
    /* The guaranteed rates of the GBR QoS flows are checked against the maximum aggregated bit rate of the GBR QoS flows.
     * Basis: 3GPP TS 29.513 V19.7.0, clause 7.5.2. */
    if (udr->max_gbr && gbr_total > ogs_sbi_bitrate_from_string(udr->max_gbr)) return false;

    if (udr->max_mbs_session_ambr) {
        uint64_t max = ogs_sbi_bitrate_from_string(udr->max_mbs_session_ambr);

        /* An AMBR that the request asks for and the data does not allow is not authorized; one that the operator configured is
         * kept within what the data allows. */
        if (requested_ambr && ogs_sbi_bitrate_from_string((char *)requested_ambr) > max) return false;
        if (out->auth_mbs_sess_ambr && ogs_sbi_bitrate_from_string(out->auth_mbs_sess_ambr) > max) {
            ogs_free(out->auth_mbs_sess_ambr);
            out->auth_mbs_sess_ambr = ogs_sbi_bitrate_to_string(max, OGS_SBI_BITRATE_BPS);
        }
    }
    return true;
}

pcf_mbs_result_e pcf_mbs_policy_authorize(const OpenAPI_mbs_service_info_t *info,
        const OpenAPI_mbs_policy_decision_t *previous, OpenAPI_mbs_policy_decision_t **decision, cJSON **acceptable)
{
    return pcf_mbs_policy_authorize_with(info, NULL, previous, decision, acceptable);
}

pcf_mbs_result_e pcf_mbs_policy_authorize_with(const OpenAPI_mbs_service_info_t *info,
        const OpenAPI_mbs_sess_pol_ctrl_data_t *udr, const OpenAPI_mbs_policy_decision_t *previous,
        OpenAPI_mbs_policy_decision_t **decision, cJSON **acceptable)
{
    const pcf_mbs_config_t *config = pcf_mbs_config();
    pcf_mbs_result_e result = PCF_MBS_OK;
    OpenAPI_mbs_policy_decision_t *out;
    OpenAPI_lnode_t *node;
    uint64_t total = 0;

    ogs_assert(info);
    ogs_assert(decision);
    *decision = NULL;
    if (acceptable) *acceptable = NULL;

    if (!service_info_valid(info, &result)) return result;

    out = decision_new();
    OpenAPI_list_for_each(info->mbs_media_comps, node) {
        OpenAPI_mbs_media_comp_t *comp = ((OpenAPI_map_t *)node->data)->value;
        comp_qos_t qos;

        derive_component(config, info, comp, previous, &qos);
        if (!arp_level_respected(config, udr, comp, &qos)) {
            OpenAPI_mbs_policy_decision_free(out);
            return PCF_MBS_SERVICE_INFO_NOT_AUTHORIZED;
        }
        total += qos.max;
        decision_add_comp(out, &qos, comp);
    }

    decision_provision_chars(config, out, previous);

    /* The service information is not authorized beyond what the operator allows, and the acceptable value is returned.
     * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.2.2.2. */
    if (config->max_bitrate && total > config->max_bitrate) {
        if (acceptable) {
            char *rate = ogs_sbi_bitrate_to_string(config->max_bitrate, OGS_SBI_BITRATE_BPS);

            *acceptable = cJSON_CreateObject();
            ogs_assert(*acceptable);
            cJSON_AddStringToObject(*acceptable, "accMaxMbsBw", rate);
            ogs_free(rate);
        }
        OpenAPI_mbs_policy_decision_free(out);
        return PCF_MBS_SERVICE_INFO_NOT_AUTHORIZED;
    }

    /* The MBS Session-AMBR is not derived from the mapping tables but from the operator's policy.
     * Basis: 3GPP TS 29.513 V19.7.0, clause 7.5.2. */
    if (config->session_ambr) out->auth_mbs_sess_ambr = ogs_strdup(config->session_ambr);
    else if (info->mbs_session_ambr) out->auth_mbs_sess_ambr = ogs_strdup(info->mbs_session_ambr);

    if (!udr_data_respected(udr, out, config->session_ambr ? NULL : info->mbs_session_ambr)) {
        OpenAPI_mbs_policy_decision_free(out);
        return PCF_MBS_SERVICE_INFO_NOT_AUTHORIZED;
    }

    *decision = out;
    return PCF_MBS_OK;
}

/* The entries of "next" that are not in "previous" or differ from it, and a NULL entry for what "previous" has and
 * "next" has not. NULL when nothing changed.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.3.2.2. */
static bool same_entry(OpenAPI_map_t *a, OpenAPI_map_t *b, bool rule)
{
    cJSON *ja = rule ? OpenAPI_mbs_pcc_rule_convertToJSON(a->value) : OpenAPI_mbs_qos_dec_convertToJSON(a->value);
    cJSON *jb = rule ? OpenAPI_mbs_pcc_rule_convertToJSON(b->value) : OpenAPI_mbs_qos_dec_convertToJSON(b->value);
    char *ta = ja ? cJSON_PrintUnformatted(ja) : NULL, *tb = jb ? cJSON_PrintUnformatted(jb) : NULL;
    bool same = ta && tb && !strcmp(ta, tb);

    if (ja) cJSON_Delete(ja);
    if (jb) cJSON_Delete(jb);
    if (ta) cJSON_free(ta);
    if (tb) cJSON_free(tb);
    return same;
}

static void diff_maps(OpenAPI_list_t *previous, OpenAPI_list_t *next, OpenAPI_list_t *out, bool rule)
{
    OpenAPI_lnode_t *node;

    if (next)
        OpenAPI_list_for_each(next, node) {
            OpenAPI_map_t *kv = node->data, *old = map_entry(previous, kv->key);

            if (old && same_entry(old, kv, rule)) continue;
            if (rule)
                OpenAPI_list_add(out, OpenAPI_map_create(ogs_strdup(kv->key), DUP(mbs_pcc_rule, kv->value)));
            else
                OpenAPI_list_add(out, OpenAPI_map_create(ogs_strdup(kv->key), DUP(mbs_qos_dec, kv->value)));
        }
    if (previous)
        OpenAPI_list_for_each(previous, node) {
            OpenAPI_map_t *kv = node->data;

            if (!map_entry(next, kv->key))
                OpenAPI_list_add(out, OpenAPI_map_create(ogs_strdup(kv->key), NULL));
        }
}

/* A delta without a change is none, and a list of it that has no entry is not sent */
static OpenAPI_mbs_policy_decision_t *decision_trim(OpenAPI_mbs_policy_decision_t *delta)
{
    if (!delta) return NULL;
    if ((!delta->mbs_pcc_rules || !delta->mbs_pcc_rules->count) && (!delta->mbs_qos_decs || !delta->mbs_qos_decs->count) &&
            !delta->auth_mbs_sess_ambr && !delta->mbs_qos_chars) {
        OpenAPI_mbs_policy_decision_free(delta);
        return NULL;
    }
    if (delta->mbs_pcc_rules && !delta->mbs_pcc_rules->count) { OpenAPI_list_free(delta->mbs_pcc_rules); delta->mbs_pcc_rules = NULL; }
    if (delta->mbs_qos_decs && !delta->mbs_qos_decs->count) { OpenAPI_list_free(delta->mbs_qos_decs); delta->mbs_qos_decs = NULL; }
    return delta;
}

static OpenAPI_mbs_policy_decision_t *decision_diff(const OpenAPI_mbs_policy_decision_t *previous,
        const OpenAPI_mbs_policy_decision_t *next)
{
    OpenAPI_mbs_policy_decision_t *delta = decision_new();

    diff_maps(previous ? previous->mbs_pcc_rules : NULL, next ? next->mbs_pcc_rules : NULL, delta->mbs_pcc_rules, true);
    diff_maps(previous ? previous->mbs_qos_decs : NULL, next ? next->mbs_qos_decs : NULL, delta->mbs_qos_decs, false);
    if (next && next->auth_mbs_sess_ambr &&
            (!previous || !previous->auth_mbs_sess_ambr || strcmp(previous->auth_mbs_sess_ambr, next->auth_mbs_sess_ambr)))
        delta->auth_mbs_sess_ambr = ogs_strdup(next->auth_mbs_sess_ambr);

    /* A set of MBS QoS characteristics is provisioned once: one that the association has is neither updated nor removed.
     * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.3.2.3. */
    if (next && next->mbs_qos_chars) {
        OpenAPI_lnode_t *node;

        OpenAPI_list_for_each(next->mbs_qos_chars, node) {
            OpenAPI_map_t *kv = node->data;

            if (!kv->value || (previous && map_entry(previous->mbs_qos_chars, kv->key))) continue;
            if (!delta->mbs_qos_chars) delta->mbs_qos_chars = OpenAPI_list_create();
            ogs_assert(delta->mbs_qos_chars);
            OpenAPI_list_add(delta->mbs_qos_chars,
                    OpenAPI_map_create(ogs_strdup(kv->key), DUP(mbs_qos_char, kv->value)));
        }
    }

    /* A rule whose MBS QoS decision changed is provisioned again, so that the MB-SMF binds it again.
     * Basis: 3GPP TS 29.513 V19.7.0, clause 6.5.3. */
    if (next && next->mbs_pcc_rules) {
        OpenAPI_lnode_t *node;

        OpenAPI_list_for_each(next->mbs_pcc_rules, node) {
            OpenAPI_map_t *kv = node->data;
            OpenAPI_mbs_pcc_rule_t *rule = kv->value;
            OpenAPI_lnode_t *ref;

            if (!rule || !rule->ref_mbs_qos_dec || map_entry(delta->mbs_pcc_rules, kv->key)) continue;
            OpenAPI_list_for_each(rule->ref_mbs_qos_dec, ref) {
                OpenAPI_map_t *changed = map_entry(delta->mbs_qos_decs, ref->data);

                if (changed && changed->value) {
                    OpenAPI_list_add(delta->mbs_pcc_rules,
                            OpenAPI_map_create(ogs_strdup(kv->key), DUP(mbs_pcc_rule, rule)));
                    break;
                }
            }
        }
    }

    return decision_trim(delta);
}

/* The rule is one of those that the report names; a report that names none is about the decision as a whole, so it names them all */
static bool report_names(const OpenAPI_mbs_report_t *report, const char *key)
{
    OpenAPI_lnode_t *node;

    if (!report->mbs_pcc_rule_ids || !report->mbs_pcc_rule_ids->count) return true;
    OpenAPI_list_for_each(report->mbs_pcc_rule_ids, node)
        if (node->data && !strcmp(node->data, key)) return true;
    return false;
}

/* The key goes into the delta as a removal; an entry that the delta holds for it is a removal from then on */
static void delta_remove(OpenAPI_list_t *list, const char *key, void (*free_value)(void *))
{
    OpenAPI_map_t *kv = map_entry(list, key);

    if (kv) {
        if (kv->value) free_value(kv->value);
        kv->value = NULL;
        return;
    }
    OpenAPI_list_add(list, OpenAPI_map_create(ogs_strdup(key), NULL));
}

static void free_rule(void *rule) { OpenAPI_mbs_pcc_rule_free(rule); }
static void free_qos_dec(void *qos_dec) { OpenAPI_mbs_qos_dec_free(qos_dec); }

/* The MBS QoS decisions that a rule refers to join the delta, so that the consumer binds the rule again */
static void delta_add_rule(OpenAPI_mbs_policy_decision_t *delta, const OpenAPI_mbs_policy_decision_t *decision,
        const char *key, const OpenAPI_mbs_pcc_rule_t *rule)
{
    OpenAPI_lnode_t *ref;

    if (!map_entry(delta->mbs_pcc_rules, key))
        OpenAPI_list_add(delta->mbs_pcc_rules, OpenAPI_map_create(ogs_strdup(key), DUP(mbs_pcc_rule, rule)));
    if (!rule->ref_mbs_qos_dec) return;
    OpenAPI_list_for_each(rule->ref_mbs_qos_dec, ref) {
        OpenAPI_map_t *qos_dec = map_entry(decision->mbs_qos_decs, ref->data);

        if (qos_dec && qos_dec->value && !map_entry(delta->mbs_qos_decs, ref->data))
            OpenAPI_list_add(delta->mbs_qos_decs, OpenAPI_map_create(ogs_strdup(ref->data), DUP(mbs_qos_dec, qos_dec->value)));
    }
}

static bool qos_dec_referred(const OpenAPI_mbs_policy_decision_t *decision, const char *key)
{
    OpenAPI_lnode_t *node, *ref;

    OpenAPI_list_for_each(decision->mbs_pcc_rules, node) {
        OpenAPI_mbs_pcc_rule_t *rule = ((OpenAPI_map_t *)node->data)->value;

        if (!rule) continue;
        OpenAPI_list_for_each(rule->ref_mbs_qos_dec, ref)
            if (ref->data && !strcmp(ref->data, key)) return true;
    }
    return false;
}

/* The entry leaves the map list; the caller has its key and value, which this frees */
static void map_drop(OpenAPI_list_t *list, OpenAPI_map_t *kv, void (*free_value)(void *))
{
    OpenAPI_lnode_t *node;

    for (node = list->first; node; node = node->next)
        if (node->data == kv) break;
    ogs_assert(node);
    OpenAPI_list_remove(list, node);
    ogs_free(kv->key);
    if (kv->value) free_value(kv->value);
    OpenAPI_map_free(kv);
}

/* A failure that the consumer reported: what the operator chose for its failure code is done to the rules that the report names.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.4.1. */
static OpenAPI_mbs_policy_decision_t *decision_react(pcf_mbs_policy_t *policy, const OpenAPI_mbs_error_report_t *error,
        OpenAPI_mbs_policy_decision_t *delta)
{
    const pcf_mbs_config_t *config = pcf_mbs_config();
    OpenAPI_mbs_policy_decision_t *decision = policy->decision;
    OpenAPI_lnode_t *node, *rule_node;
    bool reinstalled = false;

    if (!error || !error->mbs_reports) {
        policy->reinstalls = 0;
        return delta;
    }
    if (!decision || !decision->mbs_pcc_rules) return delta;

    OpenAPI_list_for_each(error->mbs_reports, node) {
        const OpenAPI_mbs_report_t *report = node->data;
        int action = (report && report->failure_code > OpenAPI_mbs_failure_code_NULL &&
                report->failure_code < PCF_MBS_FAILURE_CODES) ? config->failure_action[report->failure_code] : PCF_MBS_FAILURE_RETAIN;
        OpenAPI_list_t *keys;

        if (action == PCF_MBS_FAILURE_RETAIN) continue;
        if (action == PCF_MBS_FAILURE_REINSTALL && policy->reinstalls >= config->failure_retries) {
            ogs_warn("MBS policy association [%s]: not reinstalling again after %d failure reports in a row", policy->id, policy->reinstalls);
            continue;
        }
        if (!delta) delta = decision_new();
        if (!delta->mbs_pcc_rules) delta->mbs_pcc_rules = OpenAPI_list_create();
        if (!delta->mbs_qos_decs) delta->mbs_qos_decs = OpenAPI_list_create();

        /* the keys first: a removal changes the list that is walked */
        keys = OpenAPI_list_create();
        ogs_assert(keys);
        OpenAPI_list_for_each(decision->mbs_pcc_rules, rule_node) {
            OpenAPI_map_t *kv = rule_node->data;

            if (kv->value && report_names(report, kv->key)) OpenAPI_list_add(keys, kv->key);
        }
        OpenAPI_list_for_each(keys, rule_node) {
            char *key = ogs_strdup(rule_node->data);
            OpenAPI_map_t *kv = map_entry(decision->mbs_pcc_rules, key);

            ogs_assert(key && kv);
            if (action == PCF_MBS_FAILURE_REINSTALL) {
                delta_add_rule(delta, decision, key, kv->value);
                reinstalled = true;
            } else {
                map_drop(decision->mbs_pcc_rules, kv, free_rule);
                delta_remove(delta->mbs_pcc_rules, key, free_rule);
            }
            ogs_free(key);
        }
        OpenAPI_list_free(keys);

        /* the MBS QoS decisions that no rule refers to go with the rules */
        if (action == PCF_MBS_FAILURE_REMOVE && decision->mbs_qos_decs) {
            keys = OpenAPI_list_create();
            ogs_assert(keys);
            OpenAPI_list_for_each(decision->mbs_qos_decs, rule_node) {
                OpenAPI_map_t *kv = rule_node->data;

                if (!qos_dec_referred(decision, kv->key)) OpenAPI_list_add(keys, kv->key);
            }
            OpenAPI_list_for_each(keys, rule_node) {
                char *key = ogs_strdup(rule_node->data);
                OpenAPI_map_t *kv = map_entry(decision->mbs_qos_decs, key);

                ogs_assert(key && kv);
                map_drop(decision->mbs_qos_decs, kv, free_qos_dec);
                delta_remove(delta->mbs_qos_decs, key, free_qos_dec);
                ogs_free(key);
            }
            OpenAPI_list_free(keys);
        }
    }
    if (reinstalled) policy->reinstalls++;
    return decision_trim(delta);
}

void pcf_mbs_answer_clear(pcf_mbs_answer_t *answer)
{
    ogs_assert(answer);
    if (answer->data) OpenAPI_mbs_policy_data_free(answer->data);
    if (answer->app_data) OpenAPI_mbs_app_session_ctxt_free(answer->app_data);
    if (answer->acceptable) cJSON_Delete(answer->acceptable);
    if (answer->location) ogs_free(answer->location);
    if (answer->target_nf_id) ogs_free(answer->target_nf_id);
    memset(answer, 0, sizeof(*answer));
}

static void fail(pcf_mbs_answer_t *answer, pcf_mbs_result_e result, cJSON *acceptable)
{
    /* Each failure has its own status and cause, and a 403 for service information not authorized carries the acceptable one.
     * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.2.2.2. */
    switch (result) {
    case PCF_MBS_INVALID_MBS_SERVICE_INFO:
        answer->status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        answer->cause = "INVALID_MBS_SERVICE_INFO";
        answer->title = "Invalid MBS service information";
        break;
    case PCF_MBS_FILTER_RESTRICTIONS_NOT_RESPECTED:
        answer->status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        answer->cause = "FILTER_RESTRICTIONS_NOT_RESPECTED";
        answer->title = "Filter restrictions not respected";
        break;
    case PCF_MBS_ERROR_INPUT_PARAMETERS:
        answer->status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        answer->cause = "ERROR_INPUT_PARAMETERS";
        answer->title = "Error input parameters";
        break;
    case PCF_MBS_SERVICE_INFO_NOT_AUTHORIZED:
        answer->status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
        answer->cause = "MBS_SERVICE_INFO_NOT_AUTHORIZED";
        answer->title = "MBS service information not authorized";
        answer->acceptable = acceptable;
        return;
    case PCF_MBS_POLICY_CONTEXT_DENIED:
        answer->status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
        answer->cause = "MBS_POLICY_CONTEXT_DENIED";
        answer->title = "MBS policy context denied";
        break;
    case PCF_MBS_MANDATORY_IE_INCORRECT:
        /* A mandatory attribute with a value that cannot be handled is the incorrect mandatory IE of a 400 answer.
         * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
        answer->status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        answer->cause = "MANDATORY_IE_INCORRECT";
        answer->title = "Mandatory IE incorrect";
        break;
    case PCF_MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND:
        /* The cause of a context that does not exist is its own.
         * Basis: 3GPP TS 29.537 V19.4.0, clause 5.3.2.3.2. */
        answer->status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
        answer->cause = "MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND";
        answer->title = "MBS application session context not found";
        break;
    default:
        answer->status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
        answer->cause = "MBS_POLICY_ASSOCIATION_NOT_FOUND";
        answer->title = "MBS policy association not found";
        break;
    }
    if (acceptable) cJSON_Delete(acceptable);
}

static bool session_id_ok(const OpenAPI_mbs_session_id_t *id)
{
    if (!id) return false;
    if (id->tmgi) return id->tmgi->mbs_service_id && strlen(id->tmgi->mbs_service_id) == OGS_MAX_MBS_SERVICE_ID_LEN &&
            id->tmgi->plmn_id && id->tmgi->plmn_id->mcc && id->tmgi->plmn_id->mnc;
    if (id->ssm) return id->ssm->dest_ip_addr &&
            (id->ssm->dest_ip_addr->ipv4_addr || id->ssm->dest_ip_addr->ipv6_addr);
    return false;
}

/* A body that lacks a mandatory attribute is input that is incomplete for MBS policy control: its own cause, not a bare 400.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.2.2.2. */
const char *pcf_mbs_unparsed_cause(const char *method, const char *uri)
{
    if (!method || !uri) return NULL;
    if (strcmp(method, OGS_SBI_HTTP_METHOD_POST)) return NULL;
    if (!strstr(uri, "/npcf-mbspolicycontrol/")) return NULL;
    return "ERROR_INPUT_PARAMETERS";
}

bool pcf_mbs_session_id_valid(const OpenAPI_mbs_session_id_t *id)
{
    return session_id_ok(id);
}

/* The features of the answer are those of the request that this PCF supports.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 6.6.2. */
static uint64_t negotiate(const char *requested, uint64_t supported)
{
    if (!requested) return 0;
    return ogs_uint64_from_string_hexadecimal((char *)requested) & supported;
}

/* The MBS Charging Data is offered only when the operator set the rating group to provision.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.3.2.6. */
static uint64_t control_features(void)
{
    return PCF_MBS_FEATURES_SUPPORTED | (pcf_mbs_config()->charging ? PCF_MBS_FEATURE_5MBS2 : 0);
}

/* With the 5MBS2 feature negotiated every MBS PCC rule of the decision refers to the one MBS Charging Data of the operator.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.3.2.6. */
static void decision_charge(OpenAPI_mbs_policy_decision_t *decision, uint64_t features)
{
    const pcf_mbs_config_t *config = pcf_mbs_config();
    OpenAPI_mbs_charging_data_t *chg;
    OpenAPI_lnode_t *node;
    bool any = false;

    if (!decision || !config->charging || !(features & PCF_MBS_FEATURE_5MBS2) || !decision->mbs_pcc_rules) return;
    OpenAPI_list_for_each(decision->mbs_pcc_rules, node) {
        OpenAPI_mbs_pcc_rule_t *rule = ((OpenAPI_map_t *)node->data)->value;

        if (!rule) continue;
        any = true;
        if (rule->ref_mbs_chg_data) continue;
        rule->ref_mbs_chg_data = OpenAPI_list_create();
        ogs_assert(rule->ref_mbs_chg_data);
        OpenAPI_list_add(rule->ref_mbs_chg_data, ogs_strdup("chg-1"));
    }
    if (!any || decision->mbs_charging_data) return;

    chg = ogs_calloc(1, sizeof(*chg));
    ogs_assert(chg);
    chg->mbs_chg_id = ogs_strdup("chg-1");
    chg->is_mbs_rating_grp = true;
    chg->mbs_rating_grp = config->charging_rating_group;
    chg->metering_method = config->charging_metering;
    decision->mbs_charging_data = OpenAPI_list_create();
    ogs_assert(decision->mbs_charging_data);
    OpenAPI_list_add(decision->mbs_charging_data, OpenAPI_map_create(ogs_strdup("chg-1"), chg));
}

/* The MBS Policy Control Request Triggers that the decision subscribes: the complete list of the wanted set, or "NULL" when the
 * set that the consumer holds is to go. The decision is made when the answer has no other policies to carry them.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.3.2.5. */
static OpenAPI_mbs_policy_decision_t *decision_triggers(OpenAPI_mbs_policy_decision_t *decision, uint32_t wanted, bool remove)
{
    OpenAPI_mbs_pcrt_e trigger;

    if (!decision) {
        decision = ogs_calloc(1, sizeof(*decision));
        ogs_assert(decision);
    }
    if (remove) {
        decision->is_mbs_pcrts_null = true;
        return decision;
    }
    decision->mbs_pcrts = OpenAPI_list_create();
    ogs_assert(decision->mbs_pcrts);
    for (trigger = OpenAPI_mbs_pcrt_NULL + 1; trigger <= OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE; trigger++)
        if (wanted & (1u << trigger))
            OpenAPI_list_add(decision->mbs_pcrts, (void *)(intptr_t)trigger);
    return decision;
}

/* What the PCF subscribes from the consumer is the set of the operator; the consumer is told when its set differs from it */
static OpenAPI_mbs_policy_decision_t *decision_sync_triggers(pcf_mbs_policy_t *policy, OpenAPI_mbs_policy_decision_t *decision)
{
    uint32_t wanted = pcf_mbs_config()->pcrts;

    if (wanted == policy->pcrts) return decision;
    decision = decision_triggers(decision, wanted, wanted == 0);
    policy->pcrts = wanted;
    return decision;
}

static OpenAPI_mbs_policy_data_t *policy_data(const pcf_mbs_policy_t *policy, OpenAPI_mbs_policy_decision_t *decisions)
{
    OpenAPI_mbs_policy_data_t *data = ogs_calloc(1, sizeof(*data));

    ogs_assert(data);
    data->mbs_policy_ctxt_data = DUP(mbs_policy_ctxt_data, policy->ctxt);
    decision_charge(decisions, policy->features);
    data->mbs_policies = decisions;
    if (policy->ctxt->supp_feat)
        data->supp_feat = ogs_msprintf("%llx", (unsigned long long)policy->features);
    return data;
}

void pcf_mbs_policy_create(const OpenAPI_mbs_policy_ctxt_data_t *request, pcf_mbs_answer_t *answer)
{
    pcf_mbs_policy_create_with(request, NULL, answer);
}

void pcf_mbs_policy_create_with(const OpenAPI_mbs_policy_ctxt_data_t *request, const OpenAPI_mbs_sess_pol_ctrl_data_t *udr,
        pcf_mbs_answer_t *answer)
{
    const pcf_mbs_config_t *config = pcf_mbs_config();
    OpenAPI_mbs_policy_decision_t *decision = NULL;
    pcf_mbs_policy_t *policy;
    pcf_mbs_result_e result;
    cJSON *acceptable = NULL;
    ogs_uuid_t uuid;
    char id[OGS_UUID_FORMATTED_LENGTH + 1];
    bool is_area;

    ogs_assert(request);
    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    if (!session_id_ok(request->mbs_session_id)) {
        fail(answer, PCF_MBS_ERROR_INPUT_PARAMETERS, NULL);
        return;
    }
    if (config->deny) {
        fail(answer, PCF_MBS_POLICY_CONTEXT_DENIED, NULL);
        return;
    }

    policy = ogs_calloc(1, sizeof(*policy));
    ogs_assert(policy);
    policy->features = negotiate(request->supp_feat, control_features());
    is_area = request->is_area_sess_pol_id && (policy->features & PCF_MBS_FEATURE_AREA_SESS_POLICY);
    policy->session_key = pcf_mbs_session_key(request->mbs_session_id, is_area, request->area_sess_pol_id);
    ogs_assert(policy->session_key);

    if (request->mbs_serv_info) {
        result = pcf_mbs_policy_authorize_with(request->mbs_serv_info, udr, NULL, &decision, &acceptable);
        if (result != PCF_MBS_OK) {
            fail(answer, result, acceptable);
            ogs_free(policy->session_key);
            ogs_free(policy);
            return;
        }
    } else {
        /* the policies that an MBS Application Session Context derived for the session, if any */
        decision = DUP(mbs_policy_decision, pcf_mbs_authorized_decision(policy->session_key));
    }

    ogs_uuid_get(&uuid);
    ogs_uuid_format(id, &uuid);
    policy->id = ogs_strdup(id);
    policy->ctxt = DUP(mbs_policy_ctxt_data, request);
    policy->decision = decision;
    ogs_list_add(&policy_list, policy);

    answer->status = OGS_SBI_HTTP_STATUS_CREATED;
    answer->policy = policy;
    answer->data = policy_data(policy, decision_sync_triggers(policy, DUP(mbs_policy_decision, decision)));
}

void pcf_mbs_policy_update(const char *id, const OpenAPI_mbs_policy_ctxt_data_update_t *request,
        pcf_mbs_answer_t *answer)
{
    pcf_mbs_policy_update_with(id, request, NULL, answer);
}

void pcf_mbs_policy_update_with(const char *id, const OpenAPI_mbs_policy_ctxt_data_update_t *request,
        const OpenAPI_mbs_sess_pol_ctrl_data_t *udr, pcf_mbs_answer_t *answer)
{
    pcf_mbs_policy_t *policy = pcf_mbs_policy_find(id);
    OpenAPI_mbs_policy_decision_t *next = NULL, *delta;
    pcf_mbs_result_e result;
    cJSON *acceptable = NULL;

    ogs_assert(request);
    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    if (!policy) {
        fail(answer, PCF_MBS_POLICY_ASSOCIATION_NOT_FOUND, NULL);
        return;
    }
    if (pcf_mbs_config()->deny) {
        fail(answer, PCF_MBS_POLICY_CONTEXT_DENIED, NULL);
        return;
    }

    if (request->mbs_serv_info) {
        result = pcf_mbs_policy_authorize_with(request->mbs_serv_info, udr, policy->decision, &next, &acceptable);
        if (result != PCF_MBS_OK) {
            fail(answer, result, acceptable);
            return;
        }
        if (policy->ctxt->mbs_serv_info) OpenAPI_mbs_service_info_free(policy->ctxt->mbs_serv_info);
        policy->ctxt->mbs_serv_info = DUP(mbs_service_info, request->mbs_serv_info);
    } else {
        /* no updated service information: the policies that an MBS Application Session Context holds, if they changed */
        next = DUP(mbs_policy_decision, pcf_mbs_authorized_decision(policy->session_key));
        if (!next) next = DUP(mbs_policy_decision, policy->decision);
        else decision_provision_chars(pcf_mbs_config(), next, policy->decision);
    }

    delta = decision_diff(policy->decision, next);
    if (policy->decision) OpenAPI_mbs_policy_decision_free(policy->decision);
    policy->decision = next;
    delta = decision_react(policy, request->mbs_error_report, delta);

    answer->status = OGS_SBI_HTTP_STATUS_OK;
    answer->policy = policy;
    answer->data = policy_data(policy, decision_sync_triggers(policy, delta));
}

void pcf_mbs_policy_delete(const char *id, pcf_mbs_answer_t *answer)
{
    pcf_mbs_policy_t *policy = pcf_mbs_policy_find(id);

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));
    if (!policy) {
        fail(answer, PCF_MBS_POLICY_ASSOCIATION_NOT_FOUND, NULL);
        return;
    }
    ogs_list_remove(&policy_list, policy);
    policy_free(policy);
    answer->status = OGS_SBI_HTTP_STATUS_NO_CONTENT;
}

/* An NF instance ID is a UUID in its text form (TS 29.571 clause 5.3.2, NfInstanceId) */
static bool is_nf_instance_id(const char *text)
{
    size_t i;

    if (!text || strlen(text) != 36) return false;
    for (i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (text[i] != '-') return false;
        } else if (!isxdigit((unsigned char)text[i])) {
            return false;
        }
    }
    return true;
}

bool pcf_mbs_config_set_alternative(pcf_mbs_config_t *config, const char *api_root, const char *nf_instance_id, bool permanent)
{
    char *root = NULL, *id = NULL;
    const char *host;
    size_t len;

    ogs_assert(config);
    if (api_root) {
        if (!strncmp(api_root, "https://", 8)) host = api_root + 8;
        else if (!strncmp(api_root, "http://", 7)) host = api_root + 7;
        else return false;
        if (!*host || *host == '/' || strpbrk(api_root, " \t\r\n")) return false;
        if (nf_instance_id && !is_nf_instance_id(nf_instance_id)) return false;
        root = ogs_strdup(api_root);
        ogs_assert(root);
        for (len = strlen(root); len > 0 && root[len - 1] == '/'; len--)
            root[len - 1] = '\0';
        if (nf_instance_id) {
            id = ogs_strdup(nf_instance_id);
            ogs_assert(id);
        }
    }
    if (config->alt_api_root) ogs_free(config->alt_api_root);
    if (config->alt_nf_id) ogs_free(config->alt_nf_id);
    config->alt_api_root = root;
    config->alt_nf_id = id;
    config->alt_permanent = root ? permanent : false;
    return true;
}

/* Why: the PCF that does not hold the Individual MBS Policy redirects the request to the alternative PCF instance that the
 * operator named, with the URI of the resource there and, when known, the instance ID of that PCF.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 6.1.3.3.3.1. */
static void redirect_to_alternative(const char *id, pcf_mbs_answer_t *answer)
{
    answer->status = self_config.alt_permanent ? OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT :
        OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT;
    answer->location = ogs_msprintf("%s/%s/%s/%s/%s", self_config.alt_api_root,
            OpenAPI_service_name_ToString(OpenAPI_service_name_npcf_mbspolicycontrol), OGS_SBI_API_V1,
            OGS_SBI_RESOURCE_NAME_MBS_POLICIES, id);
    ogs_assert(answer->location);
    if (self_config.alt_nf_id) {
        answer->target_nf_id = ogs_msprintf("nfinst=%s", self_config.alt_nf_id);
        ogs_assert(answer->target_nf_id);
    }
}

void pcf_mbs_policy_get(const char *id, pcf_mbs_answer_t *answer)
{
    pcf_mbs_policy_t *policy = pcf_mbs_policy_find(id);

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));
    if (!policy) {
        if (self_config.alt_api_root && id) {
            redirect_to_alternative(id, answer);
            return;
        }
        fail(answer, PCF_MBS_POLICY_ASSOCIATION_NOT_FOUND, NULL);
        return;
    }
    answer->status = OGS_SBI_HTTP_STATUS_OK;
    answer->policy = policy;
    answer->data = policy_data(policy, policy->pcrts ?
            decision_triggers(DUP(mbs_policy_decision, policy->decision), policy->pcrts, false) :
            DUP(mbs_policy_decision, policy->decision));
}

/* pcf.mbsPolicy: what "as set by the operator" means in TS 29.513 V19.7.0 clause 7.5.2 (see configs/open5gs/pcf.yaml.in) */
static bool parse_rate(const char *value, uint64_t *rate)
{
    if (!value || !strchr(value, ' ')) return false;
    *rate = ogs_sbi_bitrate_from_string((char *)value);
    return *rate > 0;
}

/* A whole number of a key of pcf.mbsPolicy.qosChar within its range */
static bool parse_whole(const char *value, long min, long max, int *out)
{
    char *end = NULL;
    long number;

    if (!value || !*value) return false;
    number = strtol(value, &end, 10);
    if (*end || number < min || number > max) return false;
    *out = (int)number;
    return true;
}

/* pcf.mbsPolicy.triggers: the MBS Policy Control Request Triggers that the PCF subscribes explicitly, as a comma separated list of
 * values of the MbsPcrt enumeration; an empty text subscribes none and leaves the consumer to its pre-configured ones (the default).
 * Basis: 3GPP TS 29.537 V19.4.0, clause 6.1.6.3.3. */
static int parse_triggers(const char *value, uint32_t *mask)
{
    char *text, *token, *save = NULL;
    uint32_t parsed = 0;

    if (!value) {
        ogs_error("`pcf.mbsPolicy.triggers` has no value");
        return OGS_ERROR;
    }
    text = ogs_strdup(value);
    ogs_assert(text);
    for (token = strtok_r(text, ", ", &save); token; token = strtok_r(NULL, ", ", &save)) {
        OpenAPI_mbs_pcrt_e trigger = OpenAPI_mbs_pcrt_FromString(token);

        if (trigger == OpenAPI_mbs_pcrt_NULL || !strcmp(token, "NULL")) {
            ogs_error("`pcf.mbsPolicy.triggers` [%s] is not an MBS Policy Control Request Trigger (MBS_SESSION_UPDATE)", token);
            ogs_free(text);
            return OGS_ERROR;
        }
        parsed |= 1u << trigger;
    }
    ogs_free(text);
    *mask = parsed;
    return OGS_OK;
}

/* pcf.mbsPolicy.failureAction: for a value of the MbsFailureCode the action that the PCF takes for the rules of a failure report,
 * retain, reinstall or remove (retain is the default of every value).
 * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.4.1. */
static int parse_failure_action(ogs_yaml_iter_t *map, pcf_mbs_config_t *config)
{
    while (ogs_yaml_iter_next(map)) {
        const char *name = ogs_yaml_iter_key(map), *value = ogs_yaml_iter_value(map);
        OpenAPI_mbs_failure_code_e code = name ? OpenAPI_mbs_failure_code_FromString((char *)name) : OpenAPI_mbs_failure_code_NULL;
        int action;

        if (code == OpenAPI_mbs_failure_code_NULL || !strcmp(name, "NULL")) {
            ogs_error("`pcf.mbsPolicy.failureAction` [%s] is not a value of the MbsFailureCode (NF_MALFUNCTION, NF_RESOURCES_UNAVAILABLE, "
                    "RESOURCE_ALLOCATION_FAILURE, MBS_QOS_VALIDATION_FAILURE, NO_MBS_QOS_FLOW, MBS_QOS_DECISION_ERROR, "
                    "MBS_POLICY_PARAM_ERROR)", name ? name : "");
            return OGS_ERROR;
        }
        if (value && !strcmp(value, "retain")) action = PCF_MBS_FAILURE_RETAIN;
        else if (value && !strcmp(value, "reinstall")) action = PCF_MBS_FAILURE_REINSTALL;
        else if (value && !strcmp(value, "remove")) action = PCF_MBS_FAILURE_REMOVE;
        else {
            ogs_error("`pcf.mbsPolicy.failureAction.%s` [%s] is retain, reinstall or remove", name, value ? value : "");
            return OGS_ERROR;
        }
        ogs_assert(code < PCF_MBS_FAILURE_CODES);
        config->failure_action[code] = action;
    }
    return OGS_OK;
}

/* One set of MBS QoS characteristics of pcf.mbsPolicy.qosChar. The attributes and their value ranges are those of the MbsQosChar.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 6.1.6.2.9. */
static int parse_qos_char(ogs_yaml_iter_t *item, pcf_mbs_qos_char_t *chr)
{
    bool has_qi = false, has_type = false, has_priority = false, has_delay = false, has_error = false, has_burst = false;

    while (ogs_yaml_iter_next(item)) {
        const char *key = ogs_yaml_iter_key(item), *value = ogs_yaml_iter_value(item);

        ogs_assert(key);
        if (!strcmp(key, "5qi")) {
            has_qi = parse_whole(value, 0, 255, &chr->qi);
            if (!has_qi) {
                ogs_error("`pcf.mbsPolicy.qosChar[].5qi` [%s] is not a 5QI (0 to 255)", value ? value : "");
                return OGS_ERROR;
            }
        } else if (!strcmp(key, "resourceType")) {
            if (value && !strcmp(value, "NON_GBR")) chr->resource_type = OpenAPI_qos_resource_type_NON_GBR;
            else if (value && !strcmp(value, "NON_CRITICAL_GBR")) chr->resource_type = OpenAPI_qos_resource_type_NON_CRITICAL_GBR;
            else if (value && !strcmp(value, "CRITICAL_GBR")) chr->resource_type = OpenAPI_qos_resource_type_CRITICAL_GBR;
            else {
                ogs_error("`pcf.mbsPolicy.qosChar[].resourceType` [%s] is NON_GBR, NON_CRITICAL_GBR or CRITICAL_GBR",
                        value ? value : "");
                return OGS_ERROR;
            }
            has_type = true;
        } else if (!strcmp(key, "priorityLevel")) {
            has_priority = parse_whole(value, 1, 127, &chr->priority_level);
            if (!has_priority) {
                ogs_error("`pcf.mbsPolicy.qosChar[].priorityLevel` [%s] is not 1 to 127", value ? value : "");
                return OGS_ERROR;
            }
        } else if (!strcmp(key, "packetDelayBudget")) {
            has_delay = parse_whole(value, 1, 2147483647L, &chr->packet_delay_budget);
            if (!has_delay) {
                ogs_error("`pcf.mbsPolicy.qosChar[].packetDelayBudget` [%s] is not a number of milliseconds, 1 or more",
                        value ? value : "");
                return OGS_ERROR;
            }
        } else if (!strcmp(key, "packetErrorRate")) {
            /* the pattern of the PacketErrRate: one decimal digit, "E-", one decimal digit */
            if (!value || strlen(value) != 4 || !isdigit((unsigned char)value[0]) || value[1] != 'E' || value[2] != '-' ||
                    !isdigit((unsigned char)value[3])) {
                ogs_error("`pcf.mbsPolicy.qosChar[].packetErrorRate` [%s] is not a digit, E-, and a digit, for example 1E-2",
                        value ? value : "");
                return OGS_ERROR;
            }
            if (chr->packet_error_rate) ogs_free(chr->packet_error_rate);
            chr->packet_error_rate = ogs_strdup(value);
            has_error = true;
        } else if (!strcmp(key, "averWindow")) {
            chr->has_aver_window = parse_whole(value, 1, 4095, &chr->aver_window);
            if (!chr->has_aver_window) {
                ogs_error("`pcf.mbsPolicy.qosChar[].averWindow` [%s] is not 1 to 4095 milliseconds", value ? value : "");
                return OGS_ERROR;
            }
        } else if (!strcmp(key, "maxDataBurstVol")) {
            has_burst = parse_whole(value, 1, 2000000, &chr->max_data_burst_vol);
            if (!has_burst) {
                ogs_error("`pcf.mbsPolicy.qosChar[].maxDataBurstVol` [%s] is not 1 to 2000000 bytes", value ? value : "");
                return OGS_ERROR;
            }
        } else {
            ogs_error("unknown key `pcf.mbsPolicy.qosChar[].%s`", key);
            return OGS_ERROR;
        }
    }
    if (!has_qi || !has_type || !has_priority || !has_delay || !has_error || !has_burst) {
        ogs_error("`pcf.mbsPolicy.qosChar[]` needs 5qi, resourceType, priorityLevel, packetDelayBudget, packetErrorRate and "
                "maxDataBurstVol");
        return OGS_ERROR;
    }
    /* the averaging window is for a GBR or a delay critical GBR QoS flow only */
    if (chr->has_aver_window && chr->resource_type == OpenAPI_qos_resource_type_NON_GBR) {
        ogs_error("`pcf.mbsPolicy.qosChar[].averWindow` is for a GBR or a delay critical GBR 5QI, not for 5QI %d", chr->qi);
        return OGS_ERROR;
    }
    /* a standardized 5QI has its characteristics in the table, so a set is for a dynamically assigned 5QI only */
    if (qi_is_standardized(chr->qi)) {
        ogs_error("`pcf.mbsPolicy.qosChar[].5qi` [%d] is a standardized 5QI, and a set is for a dynamically assigned one", chr->qi);
        return OGS_ERROR;
    }
    return OGS_OK;
}

/* One entry of pcf.mbsPolicy.qosOverride: a standardized 5QI and the values that differ from the table.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 6.1.6.2.8. */
static int parse_qos_override(ogs_yaml_iter_t *item, pcf_mbs_qos_override_t *over)
{
    bool has_qi = false;

    while (ogs_yaml_iter_next(item)) {
        const char *key = ogs_yaml_iter_key(item), *value = ogs_yaml_iter_value(item);

        ogs_assert(key);
        if (!strcmp(key, "5qi")) {
            has_qi = parse_whole(value, 0, 255, &over->qi);
            if (!has_qi) {
                ogs_error("`pcf.mbsPolicy.qosOverride[].5qi` [%s] is not a 5QI (0 to 255)", value ? value : "");
                return OGS_ERROR;
            }
        } else if (!strcmp(key, "priorityLevel")) {
            over->has_priority_level = parse_whole(value, 1, 127, &over->priority_level);
            if (!over->has_priority_level) {
                ogs_error("`pcf.mbsPolicy.qosOverride[].priorityLevel` [%s] is not 1 to 127", value ? value : "");
                return OGS_ERROR;
            }
        } else if (!strcmp(key, "averWindow")) {
            over->has_aver_window = parse_whole(value, 1, 4095, &over->aver_window);
            if (!over->has_aver_window) {
                ogs_error("`pcf.mbsPolicy.qosOverride[].averWindow` [%s] is not 1 to 4095 milliseconds", value ? value : "");
                return OGS_ERROR;
            }
        } else if (!strcmp(key, "maxDataBurstVol")) {
            over->has_max_data_burst_vol = parse_whole(value, 1, 2000000, &over->max_data_burst_vol);
            if (!over->has_max_data_burst_vol) {
                ogs_error("`pcf.mbsPolicy.qosOverride[].maxDataBurstVol` [%s] is not 1 to 2000000 bytes", value ? value : "");
                return OGS_ERROR;
            }
        } else {
            ogs_error("unknown key `pcf.mbsPolicy.qosOverride[].%s`", key);
            return OGS_ERROR;
        }
    }
    if (!has_qi || (!over->has_priority_level && !over->has_aver_window && !over->has_max_data_burst_vol)) {
        ogs_error("`pcf.mbsPolicy.qosOverride[]` needs 5qi and at least one of priorityLevel, averWindow and maxDataBurstVol");
        return OGS_ERROR;
    }
    /* a value that differs is for a standardized 5QI; any other 5QI has its set in qosChar */
    if (!qi_is_standardized(over->qi)) {
        ogs_error("`pcf.mbsPolicy.qosOverride[].5qi` [%d] is not a standardized 5QI; a dynamically assigned one has its set in qosChar",
                over->qi);
        return OGS_ERROR;
    }
    /* the averaging window is for a GBR or a delay critical GBR QoS flow only */
    if (over->has_aver_window && !qi_is_gbr(over->qi)) {
        ogs_error("`pcf.mbsPolicy.qosOverride[].averWindow` is for a GBR or a delay critical GBR 5QI, not for 5QI %d", over->qi);
        return OGS_ERROR;
    }
    return OGS_OK;
}

static int parse_qos_overrides(pcf_mbs_config_t *config, ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t array, item;

    config->num_qos_override = 0;
    ogs_yaml_iter_recurse(parent, &array);
    do {
        pcf_mbs_qos_override_t over;

        OGS_YAML_ARRAY_NEXT(&array, &item);
        memset(&over, 0, sizeof(over));
        if (parse_qos_override(&item, &over) != OGS_OK) return OGS_ERROR;
        if (config_qos_override(config, over.qi)) {
            ogs_error("`pcf.mbsPolicy.qosOverride[]` has two entries for 5QI %d", over.qi);
            return OGS_ERROR;
        }
        if (config->num_qos_override >= PCF_MBS_MAX_QOS_OVERRIDE) {
            ogs_error("`pcf.mbsPolicy.qosOverride[]` has more than %d entries", PCF_MBS_MAX_QOS_OVERRIDE);
            return OGS_ERROR;
        }
        config->qos_override[config->num_qos_override++] = over;
    } while (ogs_yaml_iter_type(&array) == YAML_SEQUENCE_NODE);
    return OGS_OK;
}

/* One entry of pcf.mbsPolicy.sdfResPrio: the reservation priority 1 to 16 (PRIO_n) and the ARP that it gets */
static int parse_sdf_res_prio(ogs_yaml_iter_t *item, pcf_mbs_config_t *config)
{
    int number = 0;
    bool has_number = false, has_cap = false, has_vuln = false;
    pcf_mbs_res_prio_t entry;

    memset(&entry, 0, sizeof(entry));
    while (ogs_yaml_iter_next(item)) {
        const char *key = ogs_yaml_iter_key(item), *value = ogs_yaml_iter_value(item);

        ogs_assert(key);
        if (!strcmp(key, "resPrio")) {
            has_number = parse_whole(value, 1, PCF_MBS_MAX_RES_PRIO, &number);
            if (!has_number) {
                ogs_error("`pcf.mbsPolicy.sdfResPrio[].resPrio` [%s] is not 1 to %d (PRIO_1 to PRIO_%d)", value ? value : "",
                        PCF_MBS_MAX_RES_PRIO, PCF_MBS_MAX_RES_PRIO);
                return OGS_ERROR;
            }
        } else if (!strcmp(key, "priorityLevel")) {
            if (!parse_whole(value, 1, 15, &entry.priority_level)) {
                ogs_error("`pcf.mbsPolicy.sdfResPrio[].priorityLevel` [%s] is not 1 to 15", value ? value : "");
                return OGS_ERROR;
            }
        } else if (!strcmp(key, "preemptCap")) {
            has_cap = value && (!strcmp(value, "NOT_PREEMPT") || !strcmp(value, "MAY_PREEMPT"));
            if (!has_cap) {
                ogs_error("`pcf.mbsPolicy.sdfResPrio[].preemptCap` [%s] is NOT_PREEMPT or MAY_PREEMPT", value ? value : "");
                return OGS_ERROR;
            }
            entry.preempt_cap = !strcmp(value, "MAY_PREEMPT") ? OpenAPI_preemption_capability_MAY_PREEMPT :
                    OpenAPI_preemption_capability_NOT_PREEMPT;
        } else if (!strcmp(key, "preemptVuln")) {
            has_vuln = value && (!strcmp(value, "NOT_PREEMPTABLE") || !strcmp(value, "PREEMPTABLE"));
            if (!has_vuln) {
                ogs_error("`pcf.mbsPolicy.sdfResPrio[].preemptVuln` [%s] is NOT_PREEMPTABLE or PREEMPTABLE",
                        value ? value : "");
                return OGS_ERROR;
            }
            entry.preempt_vuln = !strcmp(value, "PREEMPTABLE") ? OpenAPI_preemption_vulnerability_PREEMPTABLE :
                    OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE;
        } else {
            ogs_error("unknown key `pcf.mbsPolicy.sdfResPrio[].%s`", key);
            return OGS_ERROR;
        }
    }
    if (!has_number || !entry.priority_level || !has_cap || !has_vuln) {
        ogs_error("`pcf.mbsPolicy.sdfResPrio[]` needs resPrio, priorityLevel, preemptCap and preemptVuln");
        return OGS_ERROR;
    }
    if (config->sdf_res_prio[number].set) {
        ogs_error("`pcf.mbsPolicy.sdfResPrio[]` has two entries for resPrio %d", number);
        return OGS_ERROR;
    }
    entry.set = true;
    config->sdf_res_prio[number] = entry;
    return OGS_OK;
}

static int parse_sdf_res_prios(pcf_mbs_config_t *config, ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t array, item;

    memset(config->sdf_res_prio, 0, sizeof(config->sdf_res_prio));
    ogs_yaml_iter_recurse(parent, &array);
    do {
        OGS_YAML_ARRAY_NEXT(&array, &item);
        if (parse_sdf_res_prio(&item, config) != OGS_OK) return OGS_ERROR;
    } while (ogs_yaml_iter_type(&array) == YAML_SEQUENCE_NODE);
    return OGS_OK;
}

static int parse_qos_chars(pcf_mbs_config_t *config, ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t array, item;
    int i;

    for (i = 0; i < config->num_qos_char; i++)
        if (config->qos_char[i].packet_error_rate) ogs_free(config->qos_char[i].packet_error_rate);
    config->num_qos_char = 0;

    ogs_yaml_iter_recurse(parent, &array);
    do {
        pcf_mbs_qos_char_t chr;

        OGS_YAML_ARRAY_NEXT(&array, &item);
        memset(&chr, 0, sizeof(chr));
        if (parse_qos_char(&item, &chr) != OGS_OK) {
            if (chr.packet_error_rate) ogs_free(chr.packet_error_rate);
            return OGS_ERROR;
        }
        if (config_qos_char(config, chr.qi)) {
            ogs_error("`pcf.mbsPolicy.qosChar[]` has two sets for 5QI %d", chr.qi);
            ogs_free(chr.packet_error_rate);
            return OGS_ERROR;
        }
        if (config->num_qos_char >= PCF_MBS_MAX_QOS_CHAR) {
            ogs_error("`pcf.mbsPolicy.qosChar[]` has more than %d sets", PCF_MBS_MAX_QOS_CHAR);
            ogs_free(chr.packet_error_rate);
            return OGS_ERROR;
        }
        config->qos_char[config->num_qos_char++] = chr;
    } while (ogs_yaml_iter_type(&array) == YAML_SEQUENCE_NODE);
    return OGS_OK;
}

int pcf_mbs_policy_parse_config(ogs_yaml_iter_t *parent)
{
    pcf_mbs_config_t *config = pcf_mbs_config();
    ogs_yaml_iter_t iter;

    ogs_yaml_iter_recurse(parent, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter);
        const char *value;

        ogs_assert(key);
        if (!strcmp(key, "defaultMaxBitRate") || !strcmp(key, "maxBitRate") || !strcmp(key, "guaranteedBitRate")) {
            uint64_t rate = 0;

            value = ogs_yaml_iter_value(&iter);
            if (!parse_rate(value, &rate)) {
                ogs_error("`pcf.mbsPolicy.%s` [%s] is not a bit rate with its unit, for example 10 Mbps", key,
                        value ? value : "");
                return OGS_ERROR;
            }
            if (!strcmp(key, "defaultMaxBitRate")) config->default_max_bitrate = rate;
            else if (!strcmp(key, "maxBitRate")) config->max_bitrate = rate;
            else config->gbr_bitrate = rate;
        } else if (!strcmp(key, "sessionAmbr")) {
            uint64_t rate = 0;

            value = ogs_yaml_iter_value(&iter);
            if (!parse_rate(value, &rate)) {
                ogs_error("`pcf.mbsPolicy.sessionAmbr` [%s] is not a bit rate with its unit", value ? value : "");
                return OGS_ERROR;
            }
            if (config->session_ambr) ogs_free(config->session_ambr);
            config->session_ambr = ogs_strdup(value);
        } else if (!strcmp(key, "deny")) {
            config->deny = ogs_yaml_iter_bool(&iter);
        } else if (!strcmp(key, "bsfBinding")) {
            config->bsf_binding = ogs_yaml_iter_bool(&iter);
        } else if (!strcmp(key, "udrPolicyData")) {
            config->udr_policy_data = ogs_yaml_iter_bool(&iter);
        } else if (!strcmp(key, "triggers")) {
            if (parse_triggers(ogs_yaml_iter_value(&iter), &config->pcrts) != OGS_OK) return OGS_ERROR;
        } else if (!strcmp(key, "maxMbsArpLevel")) {
            value = ogs_yaml_iter_value(&iter);
            if (value && !strcmp(value, "priority")) config->max_arp_is_value = false;
            else if (value && !strcmp(value, "value")) config->max_arp_is_value = true;
            else {
                ogs_error("`pcf.mbsPolicy.maxMbsArpLevel` [%s] is priority or value", value ? value : "");
                return OGS_ERROR;
            }
        } else if (!strcmp(key, "failureAction")) {
            ogs_yaml_iter_t action_iter;

            ogs_yaml_iter_recurse(&iter, &action_iter);
            if (parse_failure_action(&action_iter, config) != OGS_OK) return OGS_ERROR;
        } else if (!strcmp(key, "failureRetries")) {
            int retries;

            value = ogs_yaml_iter_value(&iter);
            if (!parse_whole(value, 0, 100, &retries)) {
                ogs_error("`pcf.mbsPolicy.failureRetries` [%s] is not a whole number (0 to 100)", value ? value : "");
                return OGS_ERROR;
            }
            config->failure_retries = retries;
        } else if (!strcmp(key, "alternative")) {
            ogs_yaml_iter_t alt_iter;
            const char *api_root = NULL, *nf_id = NULL;
            bool permanent = false;

            ogs_yaml_iter_recurse(&iter, &alt_iter);
            while (ogs_yaml_iter_next(&alt_iter)) {
                const char *alt_key = ogs_yaml_iter_key(&alt_iter);

                value = ogs_yaml_iter_value(&alt_iter);
                if (!strcmp(alt_key, "apiRoot")) {
                    api_root = value;
                } else if (!strcmp(alt_key, "nfInstanceId")) {
                    nf_id = value;
                } else if (!strcmp(alt_key, "redirect")) {
                    if (value && !strcmp(value, "permanent")) permanent = true;
                    else if (value && !strcmp(value, "temporary")) permanent = false;
                    else {
                        ogs_error("`pcf.mbsPolicy.alternative.redirect` [%s] is temporary or permanent", value ? value : "");
                        return OGS_ERROR;
                    }
                } else {
                    ogs_error("unknown key `pcf.mbsPolicy.alternative.%s`", alt_key);
                    return OGS_ERROR;
                }
            }
            if (!api_root || !pcf_mbs_config_set_alternative(config, api_root, nf_id, permanent)) {
                ogs_error("`pcf.mbsPolicy.alternative` needs an apiRoot that is an HTTP or HTTPS URI, and its nfInstanceId, when given, "
                        "is a UUID");
                return OGS_ERROR;
            }
        } else if (!strcmp(key, "qi")) {
            ogs_yaml_iter_t qi_iter;

            ogs_yaml_iter_recurse(&iter, &qi_iter);
            while (ogs_yaml_iter_next(&qi_iter)) {
                const char *qi_key = ogs_yaml_iter_key(&qi_iter);
                int qi;

                value = ogs_yaml_iter_value(&qi_iter);
                qi = value ? atoi(value) : -1;
                if (qi < 0 || qi > 255) {
                    ogs_error("`pcf.mbsPolicy.qi.%s` [%s] is not a 5QI", qi_key, value ? value : "");
                    return OGS_ERROR;
                }
                if (!strcmp(qi_key, "audio")) config->qi_audio = qi;
                else if (!strcmp(qi_key, "video")) config->qi_video = qi;
                else if (!strcmp(qi_key, "application")) config->qi_application = qi;
                else if (!strcmp(qi_key, "other")) config->qi_other = qi;
                else if (!strcmp(qi_key, "qosRef")) config->qi_qos_ref = qi;
                else {
                    ogs_error("unknown key `pcf.mbsPolicy.qi.%s`", qi_key);
                    return OGS_ERROR;
                }
            }
        } else if (!strcmp(key, "qosChar")) {
            if (parse_qos_chars(config, &iter) != OGS_OK) return OGS_ERROR;
        } else if (!strcmp(key, "qosOverride")) {
            if (parse_qos_overrides(config, &iter) != OGS_OK) return OGS_ERROR;
        } else if (!strcmp(key, "sdfResPrio")) {
            if (parse_sdf_res_prios(config, &iter) != OGS_OK) return OGS_ERROR;
        } else if (!strcmp(key, "charging")) {
            ogs_yaml_iter_t chg_iter;

            ogs_yaml_iter_recurse(&iter, &chg_iter);
            while (ogs_yaml_iter_next(&chg_iter)) {
                const char *chg_key = ogs_yaml_iter_key(&chg_iter);

                value = ogs_yaml_iter_value(&chg_iter);
                if (!strcmp(chg_key, "ratingGroup")) {
                    long group = value ? atol(value) : -1;

                    if (!value || group < 0 || group > 2147483647L) {
                        ogs_error("`pcf.mbsPolicy.charging.ratingGroup` [%s] is not a rating group", value ? value : "");
                        return OGS_ERROR;
                    }
                    config->charging_rating_group = (int)group;
                    config->charging = true;
                } else if (!strcmp(chg_key, "meteringMethod")) {
                    OpenAPI_metering_method_e method = value ? OpenAPI_metering_method_FromString((char *)value) : 0;

                    if (!method) {
                        ogs_error("`pcf.mbsPolicy.charging.meteringMethod` [%s] is DURATION, VOLUME, DURATION_VOLUME or EVENT",
                                value ? value : "");
                        return OGS_ERROR;
                    }
                    config->charging_metering = method;
                } else {
                    ogs_error("unknown key `pcf.mbsPolicy.charging.%s`", chg_key);
                    return OGS_ERROR;
                }
            }
        } else if (!strcmp(key, "arp")) {
            ogs_yaml_iter_t arp_iter;

            ogs_yaml_iter_recurse(&iter, &arp_iter);
            while (ogs_yaml_iter_next(&arp_iter)) {
                const char *arp_key = ogs_yaml_iter_key(&arp_iter);

                value = ogs_yaml_iter_value(&arp_iter);
                if (!strcmp(arp_key, "priorityLevel")) {
                    int level = value ? atoi(value) : 0;

                    if (level < 1 || level > 15) {
                        ogs_error("`pcf.mbsPolicy.arp.priorityLevel` [%s] is not 1 to 15", value ? value : "");
                        return OGS_ERROR;
                    }
                    config->arp_priority_level = level;
                } else if (!strcmp(arp_key, "preemptCap")) {
                    if (value && !strcmp(value, "NOT_PREEMPT"))
                        config->arp_preempt_cap = OpenAPI_preemption_capability_NOT_PREEMPT;
                    else if (value && !strcmp(value, "MAY_PREEMPT"))
                        config->arp_preempt_cap = OpenAPI_preemption_capability_MAY_PREEMPT;
                    else {
                        ogs_error("`pcf.mbsPolicy.arp.preemptCap` [%s] is NOT_PREEMPT or MAY_PREEMPT", value ? value : "");
                        return OGS_ERROR;
                    }
                } else if (!strcmp(arp_key, "preemptVuln")) {
                    if (value && !strcmp(value, "NOT_PREEMPTABLE"))
                        config->arp_preempt_vuln = OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE;
                    else if (value && !strcmp(value, "PREEMPTABLE"))
                        config->arp_preempt_vuln = OpenAPI_preemption_vulnerability_PREEMPTABLE;
                    else {
                        ogs_error("`pcf.mbsPolicy.arp.preemptVuln` [%s] is NOT_PREEMPTABLE or PREEMPTABLE",
                                value ? value : "");
                        return OGS_ERROR;
                    }
                } else {
                    ogs_error("unknown key `pcf.mbsPolicy.arp.%s`", arp_key);
                    return OGS_ERROR;
                }
            }
        } else {
            ogs_error("unknown key `pcf.mbsPolicy.%s`", key);
            return OGS_ERROR;
        }
    }
    return OGS_OK;
}

/* An MBS Application Session Context (Npcf_MBSPolicyAuthorization) */

pcf_mbs_appctx_t *pcf_mbs_appctx_find(const char *id)
{
    pcf_mbs_appctx_t *appctx;

    if (!id) return NULL;
    ogs_list_for_each(&appctx_list, appctx)
        if (!strcmp(appctx->id, id)) return appctx;
    return NULL;
}

/* The representation of a context: reqForLocDepMbs is only in a request, areaSessPolId only in the answer to the
 * creation and contactPcfInd only in the answer to an update.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 6.2.6.2.2. */
static OpenAPI_mbs_app_session_ctxt_t *appctx_representation(const pcf_mbs_appctx_t *appctx, bool created, bool contact)
{
    OpenAPI_mbs_app_session_ctxt_t *copy = DUP(mbs_app_session_ctxt, appctx->ctxt);

    ogs_assert(copy);
    copy->is_req_for_loc_dep_mbs = false;
    copy->is_area_sess_pol_id = created && appctx->is_area_sess_pol_id;
    copy->area_sess_pol_id = copy->is_area_sess_pol_id ? appctx->area_sess_pol_id : 0;
    copy->is_contact_pcf_ind = contact;
    copy->contact_pcf_ind = contact;
    return copy;
}

/* RFC 7396: the members of the patch replace those of the target, an object is merged, a null removes */
static void json_merge_patch(cJSON *target, const cJSON *patch)
{
    const cJSON *member;

    cJSON_ArrayForEach(member, patch) {
        cJSON *current = cJSON_GetObjectItemCaseSensitive(target, member->string);

        if (cJSON_IsNull(member)) {
            if (current) cJSON_DeleteItemFromObjectCaseSensitive(target, member->string);
        } else if (cJSON_IsObject(member) && cJSON_IsObject(current)) {
            json_merge_patch(current, member);
        } else if (current) {
            cJSON_ReplaceItemInObjectCaseSensitive(target, member->string, cJSON_Duplicate(member, 1));
        } else {
            cJSON_AddItemToObject(target, member->string, cJSON_Duplicate(member, 1));
        }
    }
}

/* The service information that a patch makes of the stored one: the requested modifications, as a merge patch, so that
 * a media component that the patch does not mention stays.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 5.3.2.3.2. */
static OpenAPI_mbs_service_info_t *service_info_patched(const OpenAPI_mbs_service_info_t *stored,
        const OpenAPI_mbs_service_info_t *patch)
{
    cJSON *target, *modifications;
    OpenAPI_mbs_service_info_t *merged;

    if (!stored) return DUP(mbs_service_info, patch);
    target = OpenAPI_mbs_service_info_convertToJSON((OpenAPI_mbs_service_info_t *)stored);
    modifications = OpenAPI_mbs_service_info_convertToJSON((OpenAPI_mbs_service_info_t *)patch);
    ogs_assert(target && modifications);
    json_merge_patch(target, modifications);
    merged = OpenAPI_mbs_service_info_parseFromJSON(target);
    cJSON_Delete(target);
    cJSON_Delete(modifications);
    return merged;
}

/* The MBS policies of the context are those that the MB-SMF is given for the MBS session, so another context of the
 * same MBS session leaves them as they are */
static void appctx_policies_hold(pcf_mbs_appctx_t *appctx, OpenAPI_mbs_policy_decision_t *decision)
{
    if (appctx->decision) OpenAPI_mbs_policy_decision_free(appctx->decision);
    appctx->decision = decision;
    pcf_mbs_authorized_decision_set(appctx->session_key, DUP(mbs_policy_decision, decision));
}

void pcf_mbs_appctx_create(const OpenAPI_mbs_app_session_ctxt_t *request, pcf_mbs_answer_t *answer)
{
    pcf_mbs_appctx_create_with(request, NULL, answer);
}

void pcf_mbs_appctx_create_with(const OpenAPI_mbs_app_session_ctxt_t *request, const OpenAPI_mbs_sess_pol_ctrl_data_t *udr,
        pcf_mbs_answer_t *answer)
{
    OpenAPI_mbs_policy_decision_t *decision = NULL;
    pcf_mbs_appctx_t *appctx;
    pcf_mbs_result_e result;
    cJSON *acceptable = NULL;
    ogs_uuid_t uuid;
    char id[OGS_UUID_FORMATTED_LENGTH + 1];
    uint64_t features;
    bool is_area;

    ogs_assert(request);
    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    if (!session_id_ok(request->mbs_session_id)) {
        fail(answer, PCF_MBS_MANDATORY_IE_INCORRECT, NULL);
        return;
    }
    if (request->mbs_serv_info) {
        result = pcf_mbs_policy_authorize_with(request->mbs_serv_info, udr, NULL, &decision, &acceptable);
        if (result != PCF_MBS_OK) {
            fail(answer, result, acceptable);
            return;
        }
    }

    features = negotiate(request->supp_feat, PCF_MBS_FEATURES_SUPPORTED);
    /* An Area Session Policy ID is assigned to an instance of a location-dependent MBS service.
     * Basis: 3GPP TS 29.537 V19.4.0, clause 5.3.2.2.2. */
    is_area = (features & PCF_MBS_FEATURE_AREA_SESS_POLICY) && request->is_req_for_loc_dep_mbs &&
            request->req_for_loc_dep_mbs;

    appctx = ogs_calloc(1, sizeof(*appctx));
    ogs_assert(appctx);
    appctx->features = features;
    if (is_area) {
        appctx->is_area_sess_pol_id = true;
        appctx->area_sess_pol_id = ++area_sess_pol_id_last;
    }
    appctx->session_key = pcf_mbs_session_key(request->mbs_session_id, is_area, appctx->area_sess_pol_id);
    ogs_assert(appctx->session_key);
    ogs_uuid_get(&uuid);
    ogs_uuid_format(id, &uuid);
    appctx->id = ogs_strdup(id);

    /* what is stored is the request without what only a request or an answer carries, and with the negotiated features */
    appctx->ctxt = DUP(mbs_app_session_ctxt, request);
    ogs_assert(appctx->ctxt);
    appctx->ctxt->is_req_for_loc_dep_mbs = false;
    appctx->ctxt->is_area_sess_pol_id = false;
    appctx->ctxt->is_contact_pcf_ind = false;
    if (appctx->ctxt->supp_feat) ogs_free(appctx->ctxt->supp_feat);
    appctx->ctxt->supp_feat = request->supp_feat ? ogs_msprintf("%llx", (unsigned long long)features) : NULL;

    ogs_list_add(&appctx_list, appctx);
    if (decision) appctx_policies_hold(appctx, decision);

    answer->status = OGS_SBI_HTTP_STATUS_CREATED;
    answer->appctx = appctx;
    answer->app_data = appctx_representation(appctx, true, false);
}

void pcf_mbs_appctx_update(const char *id, const OpenAPI_mbs_app_session_ctxt_patch_t *request,
        pcf_mbs_answer_t *answer)
{
    pcf_mbs_appctx_update_with(id, request, NULL, answer);
}

void pcf_mbs_appctx_update_with(const char *id, const OpenAPI_mbs_app_session_ctxt_patch_t *request,
        const OpenAPI_mbs_sess_pol_ctrl_data_t *udr, pcf_mbs_answer_t *answer)
{
    pcf_mbs_appctx_t *appctx = pcf_mbs_appctx_find(id);
    OpenAPI_mbs_service_info_t *info;
    OpenAPI_mbs_policy_decision_t *next = NULL, *delta;
    pcf_mbs_result_e result;
    cJSON *acceptable = NULL;

    ogs_assert(request);
    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    if (!appctx) {
        fail(answer, PCF_MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND, NULL);
        return;
    }
    answer->appctx = appctx;
    if (!request->mbs_serv_info) {
        answer->status = OGS_SBI_HTTP_STATUS_NO_CONTENT;
        return;
    }

    info = service_info_patched(appctx->ctxt->mbs_serv_info, request->mbs_serv_info);
    if (!info) {
        fail(answer, PCF_MBS_INVALID_MBS_SERVICE_INFO, NULL);
        return;
    }
    result = pcf_mbs_policy_authorize_with(info, udr, appctx->decision, &next, &acceptable);
    if (result != PCF_MBS_OK) {
        OpenAPI_mbs_service_info_free(info);
        fail(answer, result, acceptable);
        return;
    }

    if (appctx->ctxt->mbs_serv_info) OpenAPI_mbs_service_info_free(appctx->ctxt->mbs_serv_info);
    appctx->ctxt->mbs_serv_info = info;
    delta = decision_diff(appctx->decision, next);
    appctx_policies_hold(appctx, next);

    /* The consumer is told to contact the PCF when the authorized MBS policies have been changed.
     * Basis: 3GPP TS 29.537 V19.4.0, clause 5.3.2.3.2. */
    if (delta) {
        OpenAPI_mbs_policy_decision_free(delta);
        answer->status = OGS_SBI_HTTP_STATUS_OK;
        answer->app_data = appctx_representation(appctx, false, true);
    } else {
        answer->status = OGS_SBI_HTTP_STATUS_NO_CONTENT;
    }
}

void pcf_mbs_appctx_delete(const char *id, pcf_mbs_answer_t *answer)
{
    pcf_mbs_appctx_t *appctx = pcf_mbs_appctx_find(id), *other;
    bool shared = false;

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));
    if (!appctx) {
        fail(answer, PCF_MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND, NULL);
        return;
    }
    ogs_list_remove(&appctx_list, appctx);
    /* the policies that the context derived for the MBS session go with it, unless another context holds the same session */
    ogs_list_for_each(&appctx_list, other)
        if (!strcmp(other->session_key, appctx->session_key)) shared = true;
    if (!shared) pcf_mbs_authorized_decision_set(appctx->session_key, NULL);
    appctx_free(appctx);
    answer->status = OGS_SBI_HTTP_STATUS_NO_CONTENT;
}

void pcf_mbs_appctx_get(const char *id, pcf_mbs_answer_t *answer)
{
    pcf_mbs_appctx_t *appctx = pcf_mbs_appctx_find(id);

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));
    if (!appctx) {
        fail(answer, PCF_MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND, NULL);
        return;
    }
    answer->status = OGS_SBI_HTTP_STATUS_OK;
    answer->appctx = appctx;
    answer->app_data = appctx_representation(appctx, false, false);
}
