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
#include "sbi-path.h"

/* The flows of a PCC rule that the SMF takes */
#define MAX_CHANNEL_PER_RULE 15

/*
 * [Implementation-defined] Jaime (UPV): the rule of a channel with its source goes before that of the group with any source. They are after
 * the rules of the operator, that have low numbers, and before those of the default QoS flow.
 */
#define PRECEDENCE_WITH_SOURCE 1000
#define PRECEDENCE_ANY_SOURCE 1001

#define TC_ALLOWED "iptv-allowed"
#define TC_NOT_ALLOWED "iptv-not-allowed"
#define QOS_ID "iptv"

#define DEFAULT_PREVIEW_DURATION 180

static struct {
    bool enabled;
    int preview_duration;       /* seconds */
    char *qos_reference;        /* of qos_profiles, NULL for the default QoS */
} conf = { .preview_duration = DEFAULT_PREVIEW_DURATION };

typedef enum {
    IDLE = 0,
    SUBSCRIBING,
    READING_USER,
    READING_GROUPS,
    UNSUBSCRIBING,
} step_e;

/* The time during which a UE can watch a channel */
typedef struct {
    ogs_lnode_t lnode;
    char *channel;
    ogs_time_t end;     /* 0 if the UE did not join it yet */
    bool is_over;
} preview_t;

typedef struct pcf_iptv_s {
    ogs_lnode_t lnode;
    ogs_sbi_object_t sbi;
    ogs_pool_id_t id;

    pcf_sess_t *sess;           /* NULL when the SM policy association ended */
    char *supi;
    char *sm_policy_id;

    step_e step;
    ogs_timer_t *response_timer;
    ogs_pool_id_t stream_id;    /* the creation that waits for the UDR */
    bool is_answered;           /* the creation was answered */
    bool is_loaded;             /* all that the UDR has was read */

    char *subscription_uri;
    cJSON *configurations;      /* the ones for this PDU session: resUri -> IptvConfigData */
    cJSON *notified;            /* the resUri of those that changed while they are read */

    ogs_list_t preview_list;
    ogs_timer_t *preview_timer;

    /* What the SMF has: PccRule, TrafficControlData and QosData by their identifier */
    cJSON *decision;
} pcf_iptv_t;

static ogs_list_t iptv_list;
static ogs_pool_id_t iptv_seq;

/* The parts of the SmPolicyDecision that IPTV has */
enum { PCC_RULES, TRAFF_CONT_DECS, QOS_DECS, NUM_OF_PART };
static const char *const parts[NUM_OF_PART] = { "pccRules", "traffContDecs", "qosDecs" };

/* === Configuration === */

static bool read_seconds(const char *str, int *value)
{
    char *end = NULL;
    long number = str && *str ? strtol(str, &end, 10) : 0;

    if (!str || !end || *end || number < 1 || number > 86400) {
        ogs_error("pcf.iptv: preview_duration [%s] is not a number of seconds from 1 to 86400", str ? str : "");
        return false;
    }
    *value = number;
    return true;
}

int pcf_iptv_parse_config(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t iter;

    ogs_assert(parent);

    ogs_yaml_iter_recurse(parent, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter);

        ogs_assert(key);
        if (!strcmp(key, "enabled")) {
            conf.enabled = ogs_yaml_iter_bool(&iter);
        } else if (!strcmp(key, "preview_duration")) {
            if (!read_seconds(ogs_yaml_iter_value(&iter), &conf.preview_duration))
                return OGS_ERROR;
        } else if (!strcmp(key, "qos_reference")) {
            if (conf.qos_reference)
                ogs_free(conf.qos_reference);
            conf.qos_reference = ogs_strdup(ogs_yaml_iter_value(&iter));
            ogs_assert(conf.qos_reference);
        } else
            ogs_warn("unknown key `%s`", key);
    }
    return OGS_OK;
}

bool pcf_iptv_check_config(void)
{
    if (!conf.qos_reference || pcf_qos_profile_dynamic_pcc_rule(conf.qos_reference))
        return true;
    ogs_error("pcf.iptv: qos_reference [%s] is not one of the qos_profiles with arp and precedence", conf.qos_reference);
    return false;
}

bool pcf_iptv_is_enabled(void)
{
    return conf.enabled;
}

/* === IPTV of a PDU session === */

static void response_timer_expired(void *data)
{
    pcf_event_t *e = pcf_event_new(PCF_EVENT_IPTV_NO_RESPONSE);

    ogs_assert(e);
    e->iptv_id = OGS_POINTER_TO_UINT(data);
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK)
        ogs_event_free(e);
}

static void preview_timer_expired(void *data)
{
    pcf_event_t *e = pcf_event_new(PCF_EVENT_IPTV_PREVIEW_END);

    ogs_assert(e);
    e->iptv_id = OGS_POINTER_TO_UINT(data);
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK)
        ogs_event_free(e);
}

static pcf_iptv_t *iptv_add(pcf_sess_t *sess)
{
    pcf_ue_sm_t *pcf_ue_sm = pcf_ue_sm_find_by_id(sess->pcf_ue_sm_id);
    pcf_iptv_t *iptv = ogs_calloc(1, sizeof(*iptv));

    ogs_assert(pcf_ue_sm && iptv);
    iptv->sbi.type = OGS_SBI_OBJ_IPTV_TYPE;
    if (++iptv_seq > OGS_MAX_POOL_ID)
        iptv_seq = OGS_MIN_POOL_ID;
    iptv->id = iptv_seq;
    iptv->sess = sess;
    iptv->supi = ogs_strdup(pcf_ue_sm->supi);
    iptv->sm_policy_id = ogs_strdup(sess->sm_policy_id);
    iptv->response_timer = ogs_timer_add(ogs_app()->timer_mgr, response_timer_expired, OGS_UINT_TO_POINTER(iptv->id));
    iptv->preview_timer = ogs_timer_add(ogs_app()->timer_mgr, preview_timer_expired, OGS_UINT_TO_POINTER(iptv->id));
    iptv->configurations = cJSON_CreateObject();
    iptv->notified = cJSON_CreateObject();
    iptv->decision = cJSON_CreateObject();
    ogs_assert(iptv->supi && iptv->sm_policy_id && iptv->response_timer && iptv->preview_timer);
    ogs_assert(iptv->configurations && iptv->notified && iptv->decision);
    ogs_list_init(&iptv->preview_list);
    ogs_list_add(&iptv_list, iptv);
    sess->iptv = iptv;
    return iptv;
}

static void preview_remove(pcf_iptv_t *iptv, preview_t *preview)
{
    ogs_list_remove(&iptv->preview_list, preview);
    ogs_free(preview->channel);
    ogs_free(preview);
}

static void iptv_free(pcf_iptv_t *iptv)
{
    preview_t *preview = NULL, *next = NULL;

    if (iptv->sess)
        iptv->sess->iptv = NULL;
    ogs_list_remove(&iptv_list, iptv);
    ogs_list_for_each_safe(&iptv->preview_list, next, preview)
        preview_remove(iptv, preview);
    ogs_timer_delete(iptv->response_timer);
    ogs_timer_delete(iptv->preview_timer);
    ogs_sbi_xact_remove_all(&iptv->sbi);
    ogs_sbi_object_free(&iptv->sbi);
    cJSON_Delete(iptv->configurations);
    cJSON_Delete(iptv->notified);
    cJSON_Delete(iptv->decision);
    if (iptv->subscription_uri)
        ogs_free(iptv->subscription_uri);
    ogs_free(iptv->supi);
    ogs_free(iptv->sm_policy_id);
    ogs_free(iptv);
}

static pcf_iptv_t *iptv_find(ogs_pool_id_t id)
{
    pcf_iptv_t *iptv = NULL;

    ogs_list_for_each(&iptv_list, iptv)
        if (iptv->id == id)
            return iptv;
    return NULL;
}

void pcf_iptv_final(void)
{
    pcf_iptv_t *iptv = NULL, *next = NULL;

    ogs_list_for_each_safe(&iptv_list, next, iptv)
        iptv_free(iptv);
    if (conf.qos_reference)
        ogs_free(conf.qos_reference);
    memset(&conf, 0, sizeof(conf));
    conf.preview_duration = DEFAULT_PREVIEW_DURATION;
}

/* === The IPTV configurations of the PDU session === */

static bool has_group(const pcf_sess_t *sess, const char *group)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(sess->internal_group_ids, node)
        if (!ogs_strcasecmp(node->data, group))
            return true;
    return false;
}

/* The DNN or the S-NSSAI that are not in the configuration can be any */
static bool is_for_session(const pcf_iptv_t *iptv, const cJSON *data)
{
    const pcf_sess_t *sess = iptv->sess;
    const char *supi = ogs_sbi_json_get_string(data, "supi"), *group = ogs_sbi_json_get_string(data, "interGroupId");
    const char *dnn = ogs_sbi_json_get_string(data, "dnn");
    const cJSON *snssai = ogs_sbi_json_get(data, "snssai");
    ogs_s_nssai_t s_nssai;

    if (supi ? strcmp(supi, iptv->supi) : !group || !has_group(sess, group))
        return false;
    if (dnn && ogs_strcasecmp(dnn, sess->dnn) && (!sess->full_dnn || ogs_strcasecmp(dnn, sess->full_dnn)))
        return false;
    return !snssai ||
        (ogs_sbi_snssai_parse(&s_nssai, snssai) && s_nssai.sst == sess->s_nssai.sst && s_nssai.sd.v == sess->s_nssai.sd.v);
}

/* A configuration as it is now, NULL if it was removed */
static void configuration_set(pcf_iptv_t *iptv, const char *uri, const cJSON *data)
{
    if (data && is_for_session(iptv, data))
        ogs_sbi_json_set(iptv->configurations, uri, cJSON_Duplicate(data, 1));
    else
        cJSON_DeleteItemFromObjectCaseSensitive(iptv->configurations, uri);
}

/* === Channels === */

/* "<group>" or "<group> <source>" */
static void channel_name(char *name, size_t size, const ogs_sbi_multicast_channel_t *channel)
{
    char group[INET6_ADDRSTRLEN], source[INET6_ADDRSTRLEN];
    int family = channel->group.ipv4 ? AF_INET : AF_INET6;

    ogs_assert(inet_ntop(family, family == AF_INET ? (const void *)&channel->group.addr : channel->group.addr6, group, sizeof(group)));
    if (!channel->source.len) {
        ogs_snprintf(name, size, "%s", group);
        return;
    }
    ogs_assert(inet_ntop(family, family == AF_INET ? (const void *)&channel->source.addr : channel->source.addr6, source, sizeof(source)));
    ogs_snprintf(name, size, "%s %s", group, source);
}

/* A higher value is less restrictive */
static int right_of(OpenAPI_access_right_status_e status)
{
    return status == OpenAPI_access_right_status_FULLY_ALLOWED ? 2 : status == OpenAPI_access_right_status_PREVIEW_ALLOWED ? 1 : 0;
}

static int compare_names(const void *a, const void *b)
{
    return strcmp((*(const cJSON *const *)a)->string, (*(const cJSON *const *)b)->string);
}

/*
 * The right for each channel, as an array of numbers with the name of the channel, in the order of their names
 *
 * [Implementation-defined] Jaime (UPV): when several configurations have the same channel, one for the UE goes before one for a group, and
 * then the most restrictive right applies. A right that is not known is as NO_ALLOWED.
 */
static cJSON *channel_rights(const pcf_iptv_t *iptv)
{
    cJSON *found[2] = { cJSON_CreateObject(), cJSON_CreateObject() }, *result = cJSON_CreateArray(), **items;
    const cJSON *data = NULL, *item = NULL;
    int i, num;

    ogs_assert(found[0] && found[1] && result);
    cJSON_ArrayForEach(data, iptv->configurations) {
        cJSON *rights = found[ogs_sbi_json_get(data, "supi") ? 0 : 1];

        cJSON_ArrayForEach(item, ogs_sbi_json_get(data, "multiAccCtrls")) {
            ogs_sbi_multicast_access_control_t control;

            if (!ogs_sbi_multicast_access_control_parse(&control, item)) {
                ogs_error("[%s] An access control of an IPTV configuration is not valid: it is ignored", iptv->supi);
                continue;
            }
            for (i = 0; i < control.num_of_channel; i++) {
                char name[2 * INET6_ADDRSTRLEN];
                const cJSON *other;

                channel_name(name, sizeof(name), &control.channel[i]);
                other = ogs_sbi_json_get(rights, name);
                if (!other || right_of(control.status) < (int)other->valuedouble)
                    ogs_sbi_json_set(rights, name, cJSON_CreateNumber(right_of(control.status)));
            }
        }
    }
    cJSON_ArrayForEach(item, found[1])
        if (!ogs_sbi_json_get(found[0], item->string))
            cJSON_AddNumberToObject(found[0], item->string, item->valuedouble);
    num = cJSON_GetArraySize(found[0]);
    items = ogs_calloc(num + 1, sizeof(*items));
    ogs_assert(items);
    for (i = 0; i < num; i++)
        items[i] = cJSON_DetachItemFromArray(found[0], 0);
    qsort(items, num, sizeof(*items), compare_names);
    for (i = 0; i < num; i++)
        cJSON_AddItemToArray(result, items[i]);
    ogs_free(items);
    cJSON_Delete(found[0]);
    cJSON_Delete(found[1]);
    return result;
}

/* === Previews === */

static preview_t *preview_find(pcf_iptv_t *iptv, const char *channel)
{
    preview_t *preview = NULL;

    ogs_list_for_each(&iptv->preview_list, preview)
        if (!strcmp(preview->channel, channel))
            return preview;
    return NULL;
}

static void preview_timer_update(pcf_iptv_t *iptv)
{
    preview_t *preview = NULL;
    ogs_time_t end = 0, now = ogs_get_monotonic_time();

    ogs_list_for_each(&iptv->preview_list, preview)
        if (preview->end && !preview->is_over && (!end || preview->end < end))
            end = preview->end;
    if (end)
        ogs_timer_start(iptv->preview_timer, end > now ? end - now : 1);
    else
        ogs_timer_stop(iptv->preview_timer);
}

/* There is a preview for each channel with that right, and for no other */
static void previews_update(pcf_iptv_t *iptv, const cJSON *rights)
{
    preview_t *preview = NULL, *next = NULL;
    const cJSON *right = NULL;

    ogs_list_for_each_safe(&iptv->preview_list, next, preview) {
        bool found = false;

        cJSON_ArrayForEach(right, rights)
            found = found || ((int)right->valuedouble == 1 && !strcmp(right->string, preview->channel));
        if (!found)
            preview_remove(iptv, preview);
    }
    cJSON_ArrayForEach(right, rights) {
        if ((int)right->valuedouble != 1 || preview_find(iptv, right->string))
            continue;
        preview = ogs_calloc(1, sizeof(*preview));
        ogs_assert(preview);
        preview->channel = ogs_strdup(right->string);
        ogs_assert(preview->channel);
        ogs_list_add(&iptv->preview_list, preview);
    }
    preview_timer_update(iptv);
}

/*
 * [Implementation-defined] Jaime (UPV): the preview of a channel starts when the UE joins it for the first time and lasts
 * pcf.iptv.preview_duration, whether the UE leaves the channel or not. There is another one only with another PDU session, or when the
 * configuration of the channel is removed and provisioned again.
 */
static void preview_start(pcf_iptv_t *iptv, const char *channel)
{
    preview_t *preview = preview_find(iptv, channel);

    if (!preview || preview->end)
        return;
    ogs_info("[%s] Preview of the channel [%s] for %d seconds", iptv->supi, channel, conf.preview_duration);
    preview->end = ogs_get_monotonic_time() + ogs_time_from_sec(conf.preview_duration);
    preview_timer_update(iptv);
}

/* === PCC rules (TS 29.512 V19.8.0 clause C.3.6.1) === */

static cJSON *part_of(cJSON *decision, int part)
{
    cJSON *item = ogs_sbi_json_get(decision, parts[part]);

    return item ? item : cJSON_AddObjectToObject(decision, parts[part]);
}

static cJSON *rule_add(cJSON *decision, const char *id, int precedence, bool is_allowed)
{
    cJSON *rule = cJSON_AddObjectToObject(part_of(decision, PCC_RULES), id), *control;
    const char *tc_id = is_allowed ? TC_ALLOWED : TC_NOT_ALLOWED;

    ogs_assert(rule);
    cJSON_AddStringToObject(rule, "pccRuleId", id);
    cJSON_AddNumberToObject(rule, "precedence", precedence);
    cJSON_AddItemToArray(cJSON_AddArrayToObject(rule, "refTcData"), cJSON_CreateString(tc_id));
    if (!ogs_sbi_json_get(part_of(decision, TRAFF_CONT_DECS), tc_id)) {
        control = cJSON_AddObjectToObject(part_of(decision, TRAFF_CONT_DECS), tc_id);
        ogs_assert(control);
        cJSON_AddStringToObject(control, "tcId", tc_id);
        cJSON_AddStringToObject(control, "mulAccCtrl", is_allowed ? "ALLOWED" : "NOT_ALLOWED");
    }
    if (is_allowed && conf.qos_reference) {
        cJSON_AddItemToArray(cJSON_AddArrayToObject(rule, "refQosData"), cJSON_CreateString(QOS_ID));
        if (!ogs_sbi_json_get(part_of(decision, QOS_DECS), QOS_ID)) {
            ogs_pcc_rule_t with_qos = *pcf_qos_profile_dynamic_pcc_rule(conf.qos_reference);
            OpenAPI_qos_data_t *qos_data;
            cJSON *item;

            with_qos.id = (char *)QOS_ID;
            qos_data = ogs_sbi_build_qos_data(&with_qos);
            item = OpenAPI_qos_data_convertToJSON(qos_data);
            ogs_assert(item);
            cJSON_AddItemToObject(part_of(decision, QOS_DECS), QOS_ID, item);
            ogs_sbi_free_qos_data(qos_data);
        }
    }
    cJSON_AddArrayToObject(rule, "flowInfos");
    return rule;
}

static void rule_add_channel(cJSON *rule, const char *channel)
{
    const char *source = strchr(channel, ' ');
    char *description = ogs_msprintf("permit out ip from %s to %.*s", source ? source + 1 : "any",
            source ? (int)(source - channel) : (int)strlen(channel), channel);
    cJSON *flow = cJSON_CreateObject();

    ogs_assert(description && flow);
    cJSON_AddStringToObject(flow, "flowDescription", description);
    cJSON_AddStringToObject(flow, "flowDirection", "DOWNLINK");
    cJSON_AddItemToArray(ogs_sbi_json_get(rule, "flowInfos"), flow);
    ogs_free(description);
}

/* The SmPolicyDecision for the configurations that there are now */
static cJSON *build_decision(pcf_iptv_t *iptv)
{
    static const struct {
        int right;
        bool has_source;
        const char *id;
    } kinds[] = {
        { 2, true, "iptv-allowed-source" }, { 2, false, "iptv-allowed" }, { 0, true, "iptv-not-allowed-source" }, { 0, false, "iptv-not-allowed" },
    };
    cJSON *decision = cJSON_CreateObject(), *rights = channel_rights(iptv), *rule;
    const cJSON *right = NULL;
    preview_t *preview = NULL;
    char id[2 * INET6_ADDRSTRLEN + 20];
    int i, num;

    ogs_assert(decision);
    previews_update(iptv, rights);
    for (i = 0; i < (int)OGS_ARRAY_SIZE(kinds); i++) {
        num = 0;
        rule = NULL;
        cJSON_ArrayForEach(right, rights) {
            if ((int)right->valuedouble != kinds[i].right || (strchr(right->string, ' ') != NULL) != kinds[i].has_source)
                continue;
            if (num % MAX_CHANNEL_PER_RULE == 0) {
                ogs_snprintf(id, sizeof(id), "%s-%d", kinds[i].id, num / MAX_CHANNEL_PER_RULE + 1);
                rule = rule_add(decision, id, kinds[i].has_source ? PRECEDENCE_WITH_SOURCE : PRECEDENCE_ANY_SOURCE, kinds[i].right == 2);
            }
            rule_add_channel(rule, right->string);
            num++;
        }
    }
    /* each one with its own rule, that is removed when the preview ends */
    ogs_list_for_each(&iptv->preview_list, preview) {
        if (preview->is_over)
            continue;
        ogs_snprintf(id, sizeof(id), "iptv-preview-%s", preview->channel);
        rule = rule_add(decision, id, strchr(preview->channel, ' ') ? PRECEDENCE_WITH_SOURCE : PRECEDENCE_ANY_SOURCE, true);
        rule_add_channel(rule, preview->channel);
    }
    cJSON_Delete(rights);
    return decision;
}

/* The decisions that a PCC rule refers to go with it, although the SMF may have them: not every SMF keeps those of before */
static void add_referred(cJSON *changes, cJSON *decision, const cJSON *rule)
{
    static const struct {
        const char *name;
        int part;
    } references[] = { { "refTcData", TRAFF_CONT_DECS }, { "refQosData", QOS_DECS } };
    const cJSON *id = NULL;
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(references); i++)
        cJSON_ArrayForEach(id, ogs_sbi_json_get(rule, references[i].name))
            ogs_sbi_json_set(part_of(changes, references[i].part), id->valuestring,
                    cJSON_Duplicate(ogs_sbi_json_get(ogs_sbi_json_get(decision, parts[references[i].part]), id->valuestring), 1));
}

/* The changes from a decision to another one, NULL if there are none */
static cJSON *decision_changes(cJSON *before, cJSON *after)
{
    cJSON *changes = cJSON_CreateObject();
    const cJSON *item = NULL;
    int i;

    ogs_assert(changes);
    for (i = 0; i < NUM_OF_PART; i++) {
        const cJSON *old = ogs_sbi_json_get(before, parts[i]), *new = ogs_sbi_json_get(after, parts[i]);

        cJSON_ArrayForEach(item, new) {
            const cJSON *other = ogs_sbi_json_get(old, item->string);

            if (!other || !ogs_sbi_json_is_equal(item, other))
                cJSON_AddItemToObject(part_of(changes, i), item->string, cJSON_Duplicate(item, 1));
        }
        cJSON_ArrayForEach(item, old)
            if (!ogs_sbi_json_get(new, item->string))
                cJSON_AddNullToObject(part_of(changes, i), item->string);
    }
    if (!cJSON_GetArraySize(changes)) {
        cJSON_Delete(changes);
        return NULL;
    }
    cJSON_ArrayForEach(item, ogs_sbi_json_get(changes, parts[PCC_RULES]))
        add_referred(changes, after, item);
    return changes;
}

/* The changes since the last decision, to be freed; NULL if there are none */
static OpenAPI_sm_policy_decision_t *next_decision(pcf_iptv_t *iptv)
{
    cJSON *decision = build_decision(iptv), *changes = decision_changes(iptv->decision, decision);
    OpenAPI_sm_policy_decision_t *result = NULL;

    cJSON_Delete(iptv->decision);
    iptv->decision = decision;
    if (changes) {
        result = OpenAPI_sm_policy_decision_parseFromJSON(changes);
        ogs_assert(result);
        cJSON_Delete(changes);
    }
    return result;
}

static void provision(pcf_iptv_t *iptv)
{
    OpenAPI_sm_policy_decision_t *decision = next_decision(iptv);

    if (decision) {
        pcf_sbi_send_smpolicycontrol_update_notify(iptv->sess, decision);
        OpenAPI_sm_policy_decision_free(decision);
    }
}

OpenAPI_sm_policy_decision_t *pcf_iptv_first_decision(pcf_sess_t *sess)
{
    ogs_assert(sess);

    if (!sess->iptv)
        return NULL;
    sess->iptv->is_answered = true;
    return next_decision(sess->iptv);
}

void pcf_iptv_add_triggers(pcf_sess_t *sess, OpenAPI_list_t *triggers)
{
    ogs_assert(sess);
    ogs_assert(triggers);

    if (sess->iptv)
        OpenAPI_list_add(triggers, (void *)OpenAPI_policy_control_request_trigger__5G_RG_JOIN);
}

/* === Dialogue with the UDR === */

static ogs_sbi_request_t *build_request(const char *method, const char *resource, cJSON *body)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;
    char *text;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)method;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_APPLICATION_DATA;
    message.h.resource.component[1] = (char *)resource;
    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);
    request = ogs_sbi_build_request(&message);
    if (request && body) {
        text = cJSON_PrintUnformatted(body);
        ogs_assert(text);
        request->http.content = ogs_strdup(text);
        ogs_assert(request->http.content);
        request->http.content_length = strlen(text);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
        cJSON_free(text);
    }
    cJSON_Delete(body);
    return request;
}

static cJSON *group_array(const pcf_sess_t *sess)
{
    cJSON *array = cJSON_CreateArray();
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(array);
    OpenAPI_list_for_each(sess->internal_group_ids, node)
        cJSON_AddItemToArray(array, cJSON_CreateString(node->data));
    return array;
}

/* The URI of this SM policy association for the notifications of the UDR */
static char *notification_uri(const pcf_iptv_t *iptv)
{
    ogs_sbi_server_t *server = ogs_sbi_server_first();
    ogs_sbi_header_t header;
    char *uri;

    ogs_assert(server);
    memset(&header, 0, sizeof(header));
    header.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_npcf_smpolicycontrol);
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_APPLICATION_DATA_NOTIFY;
    header.resource.component[1] = iptv->sm_policy_id;
    uri = ogs_sbi_server_uri(server, &header);
    ogs_assert(uri);
    return uri;
}

/*
 * One filter for the UE and another one for its groups, because an array of each in the same filter would not match any configuration. The DNN
 * and the S-NSSAI are not in the filters: a configuration without them, that is for any, would not match.
 */
static ogs_sbi_request_t *build_subscribe(void *context, void *data)
{
    pcf_iptv_t *iptv = context;
    cJSON *body = cJSON_CreateObject(), *filters, *filter;
    char *uri = notification_uri(iptv);

    ogs_assert(body);
    cJSON_AddStringToObject(body, "notificationUri", uri);
    ogs_free(uri);
    filters = cJSON_AddArrayToObject(body, "dataFilters");
    filter = cJSON_CreateObject();
    ogs_assert(filters && filter);
    cJSON_AddStringToObject(filter, "dataInd", "IPTV");
    cJSON_AddItemToArray(cJSON_AddArrayToObject(filter, "supis"), cJSON_CreateString(iptv->supi));
    cJSON_AddItemToArray(filters, filter);
    if (iptv->sess->internal_group_ids) {
        filter = cJSON_CreateObject();
        ogs_assert(filter);
        cJSON_AddStringToObject(filter, "dataInd", "IPTV");
        cJSON_AddItemToObject(filter, "internalGroupIds", group_array(iptv->sess));
        cJSON_AddItemToArray(filters, filter);
    }
    cJSON_AddStringToObject(body, "supportedFeatures", "0");
    return build_request(OGS_SBI_HTTP_METHOD_POST, OGS_SBI_RESOURCE_NAME_SUBS_TO_NOTIFY, body);
}

static ogs_sbi_request_t *build_read_user(void *context, void *data)
{
    pcf_iptv_t *iptv = context;
    ogs_sbi_request_t *request = build_request(OGS_SBI_HTTP_METHOD_GET, OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA, NULL);

    if (request)
        ogs_sbi_header_set(request->http.params, "supis", iptv->supi);
    return request;
}

static ogs_sbi_request_t *build_read_groups(void *context, void *data)
{
    pcf_iptv_t *iptv = context;
    ogs_sbi_request_t *request = build_request(OGS_SBI_HTTP_METHOD_GET, OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA, NULL);
    OpenAPI_lnode_t *node = NULL;
    char *value = NULL;

    if (!request)
        return NULL;
    OpenAPI_list_for_each(iptv->sess->internal_group_ids, node)
        value = value ? ogs_mstrcatf(value, ",%s", (char *)node->data) : ogs_strdup(node->data);
    ogs_assert(value);
    ogs_sbi_header_set(request->http.params, "inter-group-ids", value);
    ogs_free(value);
    return request;
}

static ogs_sbi_request_t *build_unsubscribe(void *context, void *data)
{
    pcf_iptv_t *iptv = context;
    ogs_sbi_message_t message;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_DELETE;
    message.h.uri = iptv->subscription_uri;
    message.http.accept = (char *)OGS_SBI_CONTENT_PROBLEM_TYPE;
    return ogs_sbi_build_request(&message);
}

static void step_done(pcf_iptv_t *iptv, int status, const char *location, const char *content);

/* If it cannot be sent, there will be no answer. A transport failure gives no event, hence the timer. */
static void step_start(pcf_iptv_t *iptv, step_e step)
{
    static const ogs_sbi_build_f build[] = {
        [SUBSCRIBING] = build_subscribe,
        [READING_USER] = build_read_user,
        [READING_GROUPS] = build_read_groups,
        [UNSUBSCRIBING] = build_unsubscribe,
    };
    ogs_sbi_xact_t *xact;

    iptv->step = step;
    xact = ogs_sbi_xact_add(iptv->id, &iptv->sbi, OpenAPI_service_name_nudr_dr, NULL, build[step], iptv, NULL);
    if (xact && ogs_sbi_discover_and_send(xact) == OGS_OK) {
        ogs_timer_start(iptv->response_timer, ogs_local_conf()->time.message.sbi.client_wait_duration);
        return;
    }
    ogs_error("[%s] Cannot send a request about IPTV to the UDR", iptv->supi);
    step_done(iptv, 0, NULL, NULL);
}

/* The configurations that the UDR gives; the notification of a change is at least as recent as they are */
static bool take_configurations(pcf_iptv_t *iptv, const char *content)
{
    cJSON *list = content ? cJSON_Parse(content) : NULL, *item = NULL;
    bool is_valid = cJSON_IsArray(list);

    cJSON_ArrayForEach(item, list) {
        const char *uri = ogs_sbi_json_get_string(item, "resUri");

        if (uri && !ogs_sbi_json_get(iptv->notified, uri))
            configuration_set(iptv, uri, item);
    }
    cJSON_Delete(list);
    return is_valid;
}

static void reading_start(pcf_iptv_t *iptv)
{
    iptv->is_loaded = true;
    step_start(iptv, READING_USER);
}

/*
 * [Implementation-defined] Jaime (UPV): the SM policy association is created without the IPTV configurations that cannot be read, because
 * the PDU session is also for other traffic. They are read again when the UDR notifies a change of one of them.
 */
static void reading_done(pcf_iptv_t *iptv)
{
    ogs_sbi_stream_t *stream;

    iptv->step = IDLE;
    cJSON_Delete(iptv->notified);
    iptv->notified = cJSON_CreateObject();
    ogs_assert(iptv->notified);
    if (!iptv->is_loaded)
        ogs_error("[%s:%d] The IPTV configurations cannot be read", iptv->supi, iptv->sess->psi);
    if (iptv->is_answered) {
        provision(iptv);
        return;
    }
    stream = ogs_sbi_stream_find_by_id(iptv->stream_id);
    if (stream)
        ogs_expect(true == pcf_sbi_send_smpolicycontrol_create_response(iptv->sess, stream));
    else
        ogs_error("[%s:%d] STREAM has already been removed [%d]", iptv->supi, iptv->sess->psi, iptv->stream_id);
}

/* The SM policy association ended */
static void unsubscribe(pcf_iptv_t *iptv)
{
    if (iptv->subscription_uri)
        step_start(iptv, UNSUBSCRIBING);
    else
        iptv_free(iptv);
}

/* The answer of the UDR, with a status of 0 if there is none */
static void step_done(pcf_iptv_t *iptv, int status, const char *location, const char *content)
{
    step_e step = iptv->step;

    ogs_timer_stop(iptv->response_timer);
    ogs_sbi_xact_remove_all(&iptv->sbi);

    switch (step) {
    case SUBSCRIBING:
        if (status == OGS_SBI_HTTP_STATUS_CREATED && location) {
            iptv->subscription_uri = ogs_strdup(location);
            ogs_assert(iptv->subscription_uri);
        } else {
            ogs_error("[%s] There is no subscription to the changes of the IPTV configurations [%d]", iptv->supi, status);
        }
        if (iptv->sess)
            reading_start(iptv);
        else
            unsubscribe(iptv);
        break;
    case READING_USER:
    case READING_GROUPS:
        if (status != OGS_SBI_HTTP_STATUS_OK || !take_configurations(iptv, content))
            iptv->is_loaded = false;
        if (step == READING_USER && iptv->sess->internal_group_ids)
            step_start(iptv, READING_GROUPS);
        else
            reading_done(iptv);
        break;
    case UNSUBSCRIBING:
        if (status != OGS_SBI_HTTP_STATUS_NO_CONTENT)
            ogs_warn("[%s] The subscription to the IPTV configurations is not deleted [%d]", iptv->supi, status);
        iptv_free(iptv);
        break;
    default:
        ogs_error("[%s] An answer of the UDR is not expected", iptv->supi);
        break;
    }
}

bool pcf_iptv_is_response(const ogs_sbi_message_t *recvmsg)
{
    ogs_assert(recvmsg);
    return recvmsg->h.resource.component[0] && !strcmp(recvmsg->h.resource.component[0], OGS_SBI_RESOURCE_NAME_APPLICATION_DATA);
}

void pcf_iptv_handle_response(ogs_sbi_xact_t *xact, ogs_sbi_message_t *recvmsg, const char *content)
{
    pcf_iptv_t *iptv;

    ogs_assert(xact);
    ogs_assert(recvmsg);
    iptv = iptv_find(xact->sbi_object_id);
    ogs_assert(iptv);
    step_done(iptv, recvmsg->res_status, recvmsg->http.location, content);
}

void pcf_iptv_handle_no_response(ogs_sbi_xact_t *xact)
{
    pcf_iptv_t *iptv;

    ogs_assert(xact);
    iptv = iptv_find(xact->sbi_object_id);
    ogs_assert(iptv);
    step_done(iptv, 0, NULL, NULL);
}

void pcf_iptv_handle_timeout(ogs_pool_id_t id, bool is_preview)
{
    pcf_iptv_t *iptv = iptv_find(id);
    preview_t *preview = NULL;
    ogs_time_t now = ogs_get_monotonic_time();

    /* the event can come after the answer, or after the end of the SM policy association */
    if (!iptv)
        return;
    if (!is_preview) {
        if (iptv->step != IDLE && !iptv->response_timer->running)
            step_done(iptv, 0, NULL, NULL);
        return;
    }
    if (!iptv->sess)
        return;
    ogs_list_for_each(&iptv->preview_list, preview)
        if (preview->end && preview->end <= now)
            preview->is_over = true;
    if (iptv->is_answered)
        provision(iptv);
}

/* === SM policy association === */

bool pcf_iptv_prepare(pcf_sess_t *sess, ogs_sbi_stream_t *stream)
{
    pcf_iptv_t *iptv;

    ogs_assert(sess);
    ogs_assert(stream);

    if (sess->iptv && !sess->iptv->is_answered && sess->iptv->step == IDLE)
        return false;
    /* a new creation for the same PDU session */
    pcf_iptv_stop(sess);
    if (!conf.enabled || !OGS_SBI_FEATURES_IS_SET(sess->smpolicycontrol_features, OGS_SBI_NPCF_SMPOLICYCONTROL_WWC))
        return false;
    iptv = iptv_add(sess);
    /* a visited PLMN has no IPTV configurations */
    if (ogs_sbi_supi_in_vplmn(iptv->supi)) {
        iptv_free(iptv);
        return false;
    }
    iptv->stream_id = ogs_sbi_id_from_stream(stream);
    step_start(iptv, SUBSCRIBING);
    return true;
}

void pcf_iptv_stop(pcf_sess_t *sess)
{
    pcf_iptv_t *iptv;

    ogs_assert(sess);

    iptv = sess->iptv;
    if (!iptv)
        return;
    sess->iptv = NULL;
    iptv->sess = NULL;
    ogs_timer_stop(iptv->preview_timer);
    /* the answer has what is to be deleted */
    if (iptv->step == SUBSCRIBING)
        return;
    ogs_timer_stop(iptv->response_timer);
    ogs_sbi_xact_remove_all(&iptv->sbi);
    unsubscribe(iptv);
}

static void take_join(pcf_iptv_t *iptv, const OpenAPI_ip_multicast_address_info_t *info)
{
    const char *group = info->ipv4_mul_addr ? info->ipv4_mul_addr : info->ipv6_mul_addr;
    const char *source = info->ipv4_mul_addr ? info->src_ipv4_addr : info->src_ipv6_addr;
    ogs_sbi_multicast_channel_t channel;
    int family = info->ipv4_mul_addr ? AF_INET : AF_INET6;
    char name[2 * INET6_ADDRSTRLEN];

    memset(&channel, 0, sizeof(channel));
    if (!group || inet_pton(family, group, family == AF_INET ? (void *)&channel.group.addr : channel.group.addr6) != 1 ||
        (source && inet_pton(family, source, family == AF_INET ? (void *)&channel.source.addr : channel.source.addr6) != 1)) {
        ogs_error("[%s] The channel that the UE joined is not valid", iptv->supi);
        return;
    }
    channel.group.ipv4 = channel.source.ipv4 = family == AF_INET;
    channel.group.ipv6 = channel.source.ipv6 = family == AF_INET6;
    if (source) {
        channel.source.len = family == AF_INET ? OGS_IPV4_LEN : OGS_IPV6_LEN;
        channel_name(name, sizeof(name), &channel);
        preview_start(iptv, name);
        channel.source.len = 0;
    }
    channel_name(name, sizeof(name), &channel);
    preview_start(iptv, name);
}

void pcf_iptv_handle_update(pcf_sess_t *sess, OpenAPI_sm_policy_update_context_data_t *update)
{
    pcf_iptv_t *iptv;
    OpenAPI_lnode_t *node = NULL, *id_node = NULL;
    bool is_join = false;

    ogs_assert(sess);
    ogs_assert(update);

    iptv = sess->iptv;
    if (!iptv)
        return;
    OpenAPI_list_for_each(update->rep_policy_ctrl_req_triggers, node)
        is_join = is_join || (OpenAPI_policy_control_request_trigger_e)(uintptr_t)node->data ==
            OpenAPI_policy_control_request_trigger__5G_RG_JOIN;
    if (is_join)
        OpenAPI_list_for_each(update->mul_addr_infos, node)
            if (node->data)
                take_join(iptv, node->data);
    OpenAPI_list_for_each(update->rule_reports, node) {
        OpenAPI_rule_report_t *report = node->data;

        if (!report || report->rule_status != OpenAPI_rule_status_INACTIVE)
            continue;
        OpenAPI_list_for_each(report->pcc_rule_ids, id_node)
            if (ogs_sbi_json_get(ogs_sbi_json_get(iptv->decision, parts[PCC_RULES]), id_node->data))
                ogs_error("[%s:%d] The SMF does not enforce the PCC rule [%s]: %s", iptv->supi, sess->psi, (char *)id_node->data,
                        OpenAPI_failure_code_ToString(report->failure_code));
    }
}

/* === Notifications of the UDR (TS 29.519 V19.9.0 clause 6.4.2.11) === */

void pcf_iptv_handle_notification(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, const char *content)
{
    pcf_sess_t *sess = NULL;
    pcf_iptv_t *iptv;
    cJSON *changes, *change = NULL;
    bool is_valid;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    if (strcmp(recvmsg->h.method, OGS_SBI_HTTP_METHOD_POST)) {
        ogs_assert(true == ogs_sbi_server_send_method_not_allowed(stream, recvmsg, "POST"));
        return;
    }
    if (recvmsg->h.resource.component[1])
        sess = pcf_sess_find_by_sm_policy_id(recvmsg->h.resource.component[1]);
    iptv = sess ? sess->iptv : NULL;
    if (!iptv) {
        ogs_warn("The notification is for no SM policy association [%s]", recvmsg->h.uri);
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, recvmsg, "Not found", recvmsg->h.uri,
                    "SUBSCRIPTION_NOT_FOUND"));
        return;
    }
    changes = content ? cJSON_Parse(content) : NULL;
    is_valid = cJSON_IsArray(changes) && cJSON_GetArraySize(changes);
    cJSON_ArrayForEach(change, changes)
        is_valid = is_valid && ogs_sbi_json_get_string(change, "resUri");
    if (!is_valid) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "The body is not an array of ApplicationDataChangeNotif", NULL, "INVALID_MSG_FORMAT"));
        cJSON_Delete(changes);
        return;
    }
    ogs_assert(true == ogs_sbi_send_http_status_no_content(stream));

    cJSON_ArrayForEach(change, changes) {
        const char *uri = ogs_sbi_json_get_string(change, "resUri");

        configuration_set(iptv, uri, ogs_sbi_json_get(change, "iptvConfigData"));
        if (iptv->step != IDLE)
            ogs_sbi_json_set(iptv->notified, uri, cJSON_CreateTrue());
    }
    cJSON_Delete(changes);
    if (iptv->step != IDLE || !iptv->is_answered)
        return;
    if (iptv->is_loaded)
        provision(iptv);
    else
        reading_start(iptv);
}
