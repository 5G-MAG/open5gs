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

#include "mbs-qos.h"

/* The decision is built as JSON: the entries of its maps that are null, those that remove a rule, have no place in the generated models. */

#define MBS_MAX_COMPONENTS 64       /* an MBS session has up to 64 QoS flows, one per QFI */
#define MBS_MAX_PRECEDENCE 255
#define MBS_STANDARDIZED_AVER_WINDOW 2000   /* ms, that of all the GBR 5QIs of TS 23.501 table 5.7.4-1 */

static struct {
    bool bsf;
    bool udr;
    bool policy_data_required;
    uint64_t default_max_bit_rate;  /* 0 if not configured */
    cJSON *default_arp;             /* Arp */
    cJSON *reservation_priority;    /* map(Arp), by ReservPriority */
    cJSON *qos_chars;               /* map(MbsQosChar), by 5QI */
    cJSON *standardized_qos;        /* map(MbsQosDec), by 5QI: what the operator changes in the characteristics of a standardized one */
    cJSON *policy_data;             /* array of { mbsSessionId | afAppId, data: MbsSessPolCtrlData } */
    cJSON *charging;                /* MbsChargingData */
    cJSON *failure_handling;        /* map({ action, attempts, qosReference }), by failure code */
} conf;

bool pcf_mbs_use_bsf(void)
{
    return conf.bsf;
}

bool pcf_mbs_use_udr(void)
{
    return conf.udr;
}

/* === Configuration === */

/* A part of the configuration as JSON, with the scalars as strings */
static cJSON *yaml_to_json(yaml_document_t *document, yaml_node_t *node)
{
    cJSON *json = NULL;
    yaml_node_pair_t *pair;
    yaml_node_item_t *item;

    ogs_assert(node);
    switch (node->type) {
    case YAML_MAPPING_NODE:
        json = cJSON_CreateObject();
        ogs_assert(json);
        for (pair = node->data.mapping.pairs.start; pair < node->data.mapping.pairs.top; pair++) {
            yaml_node_t *key = yaml_document_get_node(document, pair->key);

            ogs_assert(key && key->type == YAML_SCALAR_NODE);
            ogs_sbi_json_set(json, (const char *)key->data.scalar.value,
                    yaml_to_json(document, yaml_document_get_node(document, pair->value)));
        }
        break;
    case YAML_SEQUENCE_NODE:
        json = cJSON_CreateArray();
        ogs_assert(json);
        for (item = node->data.sequence.items.start; item < node->data.sequence.items.top; item++)
            cJSON_AddItemToArray(json, yaml_to_json(document, yaml_document_get_node(document, *item)));
        break;
    default:
        json = cJSON_CreateString((const char *)node->data.scalar.value);
        ogs_assert(json);
        break;
    }
    return json;
}

static bool has_only(const cJSON *object, const char *where, const char *const *names, int num)
{
    const cJSON *item = NULL;
    int i;

    if (!cJSON_IsObject(object)) {
        ogs_error("pcf.mbs.%s is not a list of keys and values", where);
        return false;
    }
    cJSON_ArrayForEach(item, object) {
        for (i = 0; i < num && strcmp(item->string, names[i]); i++)
            ;
        if (i == num) {
            ogs_error("unknown key `%s` in pcf.mbs.%s", item->string, where);
            return false;
        }
    }
    return true;
}

#define HAS_ONLY(__object, __where, ...) \
    has_only(__object, __where, (const char *const []){ __VA_ARGS__ }, \
            OGS_ARRAY_SIZE(((const char *const []){ __VA_ARGS__ })))

/* An integer of the configuration from min to max; it is mandatory unless there is a place to say that it is absent */
static bool read_number(const cJSON *object, const char *name, uint64_t min, uint64_t max, uint64_t *value, bool *presence)
{
    const char *str = ogs_sbi_json_get_string(object, name);
    char *end = NULL;

    if (presence)
        *presence = ogs_sbi_json_get(object, name) != NULL;
    if (!ogs_sbi_json_get(object, name) && presence)
        return true;
    if (str && isdigit((unsigned char)*str)) {
        errno = 0;
        *value = strtoull(str, &end, 10);
        if (!errno && !*end && *value >= min && *value <= max)
            return true;
    }
    ogs_error("pcf.mbs: %s [%s] is not a number from %llu to %llu", name, str ? str : "",
            (unsigned long long)min, (unsigned long long)max);
    return false;
}

static bool read_bool(const cJSON *object, const char *name, bool *value)
{
    const char *str = ogs_sbi_json_get_string(object, name);

    if (!ogs_sbi_json_get(object, name))
        return true;
    if (str && (!strcmp(str, "true") || !strcmp(str, "false"))) {
        *value = !strcmp(str, "true");
        return true;
    }
    ogs_error("pcf.mbs: %s is not true or false", name);
    return false;
}

static cJSON *build_arp(int priority_level, bool may_preempt, bool preemptable)
{
    cJSON *arp = cJSON_CreateObject();

    ogs_assert(arp);
    cJSON_AddNumberToObject(arp, "priorityLevel", priority_level);
    cJSON_AddStringToObject(arp, "preemptCap", may_preempt ? "MAY_PREEMPT" : "NOT_PREEMPT");
    cJSON_AddStringToObject(arp, "preemptVuln", preemptable ? "PREEMPTABLE" : "NOT_PREEMPTABLE");
    return arp;
}

static cJSON *read_arp(const cJSON *arp, const char *where)
{
    uint64_t level, capability, vulnerability;

    if (!HAS_ONLY(arp, where, "priority_level", "pre_emption_capability", "pre_emption_vulnerability") ||
        !read_number(arp, "priority_level", 1, 15, &level, NULL) ||
        !read_number(arp, "pre_emption_capability", OGS_5GC_PRE_EMPTION_DISABLED, OGS_5GC_PRE_EMPTION_ENABLED, &capability, NULL) ||
        !read_number(arp, "pre_emption_vulnerability", OGS_5GC_PRE_EMPTION_DISABLED, OGS_5GC_PRE_EMPTION_ENABLED, &vulnerability, NULL))
        return NULL;
    return build_arp(level, capability == OGS_5GC_PRE_EMPTION_ENABLED, vulnerability == OGS_5GC_PRE_EMPTION_ENABLED);
}

static bool read_reservation_priority(const cJSON *list)
{
    const cJSON *item = NULL;

    conf.reservation_priority = cJSON_CreateObject();
    ogs_assert(conf.reservation_priority);
    cJSON_ArrayForEach(item, list) {
        uint64_t priority;
        char name[16];
        cJSON *arp;

        if (!HAS_ONLY(item, "reservation_priority", "priority", "arp") ||
            !read_number(item, "priority", 1, 16, &priority, NULL))
            return false;
        arp = read_arp(ogs_sbi_json_get(item, "arp"), "reservation_priority.arp");
        if (!arp)
            return false;
        ogs_snprintf(name, sizeof(name), "PRIO_%d", (int)priority);
        ogs_sbi_json_set(conf.reservation_priority, name, arp);
    }
    return true;
}

typedef enum {
    RESOURCE_NON_GBR,
    RESOURCE_GBR,           /* also the delay critical GBR */
} resource_type_e;

typedef struct standardized_5qi_s {
    int five_qi;
    resource_type_e type;
    int priority_level;
    int max_data_burst;     /* bytes, 0 if it is not a delay critical GBR 5QI */
} standardized_5qi_t;

/* TS 23.501 V19.9.0 table 5.7.4-1 */
static const standardized_5qi_t standardized_5qis[] = {
    { 1, RESOURCE_GBR, 20, 0 }, { 2, RESOURCE_GBR, 40, 0 }, { 3, RESOURCE_GBR, 30, 0 }, { 4, RESOURCE_GBR, 50, 0 },
    { 65, RESOURCE_GBR, 7, 0 }, { 66, RESOURCE_GBR, 20, 0 }, { 67, RESOURCE_GBR, 15, 0 }, { 75, RESOURCE_GBR, 25, 0 },
    { 71, RESOURCE_GBR, 56, 0 }, { 72, RESOURCE_GBR, 56, 0 }, { 73, RESOURCE_GBR, 56, 0 }, { 74, RESOURCE_GBR, 56, 0 }, { 76, RESOURCE_GBR, 56, 0 },
    { 5, RESOURCE_NON_GBR, 10, 0 }, { 6, RESOURCE_NON_GBR, 60, 0 }, { 7, RESOURCE_NON_GBR, 70, 0 }, { 8, RESOURCE_NON_GBR, 80, 0 },
    { 9, RESOURCE_NON_GBR, 90, 0 }, { 10, RESOURCE_NON_GBR, 90, 0 }, { 69, RESOURCE_NON_GBR, 5, 0 }, { 70, RESOURCE_NON_GBR, 55, 0 },
    { 79, RESOURCE_NON_GBR, 65, 0 }, { 80, RESOURCE_NON_GBR, 68, 0 },
    { 82, RESOURCE_GBR, 19, 255 }, { 83, RESOURCE_GBR, 22, 1354 }, { 84, RESOURCE_GBR, 24, 1354 }, { 85, RESOURCE_GBR, 21, 255 },
    { 86, RESOURCE_GBR, 18, 1354 }, { 87, RESOURCE_GBR, 25, 500 }, { 88, RESOURCE_GBR, 25, 1125 }, { 89, RESOURCE_GBR, 25, 17000 },
    { 90, RESOURCE_GBR, 25, 63000 },
};

static const standardized_5qi_t *standardized_5qi_find(int five_qi)
{
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(standardized_5qis); i++)
        if (standardized_5qis[i].five_qi == five_qi)
            return &standardized_5qis[i];
    return NULL;
}

/*
 * TS 29.537 V19.4.0 clause 5.2.3.2.3: “when the PCF provisions a standardized 5QI value, but the Priority Level, the Averaging Window and/or the Maximum Data Burst Volume shall be different from the standardized values defined in the table 5.7.4-1 of 3GPP TS 23.501 [2], the PCF shall include within the corresponding MbsQosDec data structure the required Priority Level within the "priorityLevel" attribute, the Averaging Window within the "averWindow" attribute and/or the MBS Maximum Data Burst Volume within the "mbsMaxDataBurstVol" attribute;”
 */
static bool read_standardized_qos(const cJSON *list)
{
    const cJSON *item = NULL;

    conf.standardized_qos = cJSON_CreateObject();
    ogs_assert(conf.standardized_qos);
    cJSON_ArrayForEach(item, list) {
        const standardized_5qi_t *standardized;
        uint64_t five_qi, priority, window, burst;
        bool has_priority, has_window, has_burst;
        cJSON *changed;
        char name[8];

        if (!HAS_ONLY(item, "standardized_qos", "qos_index", "priority_level", "averaging_window", "max_data_burst_volume") ||
            !read_number(item, "qos_index", 1, 254, &five_qi, NULL) ||
            !read_number(item, "priority_level", 1, 127, &priority, &has_priority) ||
            !read_number(item, "averaging_window", 1, 4095, &window, &has_window) ||
            !read_number(item, "max_data_burst_volume", 1, 2000000, &burst, &has_burst))
            return false;
        standardized = standardized_5qi_find(five_qi);
        if (!standardized) {
            ogs_error("pcf.mbs.standardized_qos: the 5QI %d is not a standardized one", (int)five_qi);
            return false;
        }
        if (!has_priority && !has_window && !has_burst) {
            ogs_error("pcf.mbs.standardized_qos: nothing changes in the 5QI %d", (int)five_qi);
            return false;
        }
        if ((has_window && standardized->type != RESOURCE_GBR) || (has_burst && !standardized->max_data_burst)) {
            ogs_error("pcf.mbs.standardized_qos: averaging_window is for a GBR 5QI, and max_data_burst_volume for a delay critical one");
            return false;
        }

        changed = cJSON_CreateObject();
        ogs_assert(changed);
        if (has_priority && priority != standardized->priority_level)
            cJSON_AddNumberToObject(changed, "priorityLevel", priority);
        if (has_window)
            cJSON_AddNumberToObject(changed, "averWindow", window);
        if (has_burst && burst != standardized->max_data_burst)
            cJSON_AddNumberToObject(changed, "mbsMaxDataBurstVol", burst);
        ogs_snprintf(name, sizeof(name), "%d", (int)five_qi);
        ogs_sbi_json_set(conf.standardized_qos, name, changed);
    }
    return true;
}

/* TS 29.537 V19.4.0 table 6.1.6.2.9-1 */
static bool read_qos_characteristics(const cJSON *list)
{
    const cJSON *item = NULL;

    conf.qos_chars = cJSON_CreateObject();
    ogs_assert(conf.qos_chars);
    cJSON_ArrayForEach(item, list) {
        const char *type = ogs_sbi_json_get_string(item, "resource_type"), *per = ogs_sbi_json_get_string(item, "packet_error_rate");
        uint64_t five_qi, priority, pdb, window = MBS_STANDARDIZED_AVER_WINDOW, burst;
        bool has_window;
        cJSON *qos_char;
        char name[8];

        if (!HAS_ONLY(item, "qos_characteristics", "qos_index", "resource_type", "priority_level", "packet_delay_budget",
                    "packet_error_rate", "averaging_window", "max_data_burst_volume") ||
            !read_number(item, "qos_index", 1, 254, &five_qi, NULL) ||
            !read_number(item, "priority_level", 1, 127, &priority, NULL) ||
            !read_number(item, "packet_delay_budget", 1, 1023, &pdb, NULL) ||
            !read_number(item, "averaging_window", 1, 4095, &window, &has_window) ||
            !read_number(item, "max_data_burst_volume", 1, 2000000, &burst, NULL))
            return false;
        if (standardized_5qi_find(five_qi)) {
            ogs_error("pcf.mbs.qos_characteristics: the 5QI %d is a standardized one", (int)five_qi);
            return false;
        }
        if (!type || (strcmp(type, "NON_GBR") && strcmp(type, "NON_CRITICAL_GBR") && strcmp(type, "CRITICAL_GBR"))) {
            ogs_error("pcf.mbs.qos_characteristics: resource_type is NON_GBR, NON_CRITICAL_GBR or CRITICAL_GBR");
            return false;
        }
        if (!per || strlen(per) != 4 || !isdigit((unsigned char)per[0]) || strncmp(per + 1, "E-", 2) || !isdigit((unsigned char)per[3])) {
            ogs_error("pcf.mbs.qos_characteristics: packet_error_rate is one digit, E- and one digit");
            return false;
        }
        if (has_window && !strcmp(type, "NON_GBR")) {
            ogs_error("pcf.mbs.qos_characteristics: a non-GBR 5QI has no averaging_window");
            return false;
        }

        qos_char = cJSON_CreateObject();
        ogs_assert(qos_char);
        cJSON_AddNumberToObject(qos_char, "5qi", five_qi);
        cJSON_AddStringToObject(qos_char, "resourceType", type);
        cJSON_AddNumberToObject(qos_char, "priorityLevel", priority);
        cJSON_AddNumberToObject(qos_char, "packetDelayBudget", pdb);
        cJSON_AddStringToObject(qos_char, "packetErrorRate", per);
        if (strcmp(type, "NON_GBR"))
            cJSON_AddNumberToObject(qos_char, "averWindow", window);
        cJSON_AddNumberToObject(qos_char, "mbsMaxDataBurstVol", burst);
        ogs_snprintf(name, sizeof(name), "%d", (int)five_qi);
        ogs_sbi_json_set(conf.qos_chars, name, qos_char);
    }
    return true;
}

static void copy_string(cJSON *to, const char *to_name, const cJSON *from, const char *from_name)
{
    const char *value = ogs_sbi_json_get_string(from, from_name);

    if (value)
        cJSON_AddStringToObject(to, to_name, value);
}

static cJSON *read_ip_addr(const cJSON *ssm, const char *name)
{
    const char *value = ogs_sbi_json_get_string(ssm, name);
    cJSON *ip_addr = cJSON_CreateObject();

    ogs_assert(ip_addr);
    if (value)
        cJSON_AddStringToObject(ip_addr, strchr(value, ':') ? "ipv6Addr" : "ipv4Addr", value);
    return ip_addr;
}

/* The MbsSessionId that the configuration names, NULL if it is not a valid one */
static cJSON *read_mbs_session_id(const cJSON *in)
{
    const cJSON *tmgi = ogs_sbi_json_get(in, "tmgi"), *ssm = ogs_sbi_json_get(in, "ssm");
    cJSON *id = cJSON_CreateObject();
    ogs_sbi_mbs_session_key_t key;

    ogs_assert(id);
    if (tmgi) {
        cJSON *out = cJSON_AddObjectToObject(id, "tmgi"), *plmn_id;

        copy_string(out, "mbsServiceId", tmgi, "mbs_service_id");
        plmn_id = cJSON_AddObjectToObject(out, "plmnId");
        copy_string(plmn_id, "mcc", ogs_sbi_json_get(tmgi, "plmn_id"), "mcc");
        copy_string(plmn_id, "mnc", ogs_sbi_json_get(tmgi, "plmn_id"), "mnc");
    }
    if (ssm) {
        cJSON *out = cJSON_AddObjectToObject(id, "ssm");

        cJSON_AddItemToObject(out, "sourceIpAddr", read_ip_addr(ssm, "source"));
        cJSON_AddItemToObject(out, "destIpAddr", read_ip_addr(ssm, "destination"));
    }
    copy_string(id, "nid", in, "nid");

    if (!HAS_ONLY(in, "policy_data.mbs_session_id", "tmgi", "ssm", "nid") || !ogs_sbi_mbs_session_key_parse(&key, id)) {
        ogs_error("pcf.mbs.policy_data: mbs_session_id has a tmgi (mbs_service_id and plmn_id), an ssm (source and destination) or both");
        cJSON_Delete(id);
        return NULL;
    }
    ogs_sbi_mbs_session_key_free(&key);
    return id;
}

/* TS 29.519 V19.9.0 table 5.4.2.31-1, from the configuration */
static bool read_policy_data(const cJSON *list)
{
    const cJSON *item = NULL, *index = NULL;

    conf.policy_data = cJSON_CreateArray();
    ogs_assert(conf.policy_data);
    cJSON_ArrayForEach(item, list) {
        uint64_t value;
        bool presence;
        cJSON *entry, *data;

        entry = cJSON_CreateObject();
        ogs_assert(entry);
        cJSON_AddItemToArray(conf.policy_data, entry);
        data = cJSON_AddObjectToObject(entry, "data");
        ogs_assert(data);

        if (!HAS_ONLY(item, "policy_data", "mbs_session_id", "af_app_id", "qos_index", "max_arp_level", "max_session_ambr", "max_gbr"))
            return false;
        if (ogs_sbi_json_get(item, "mbs_session_id") && ogs_sbi_json_get(item, "af_app_id")) {
            ogs_error("pcf.mbs.policy_data: an entry is for an mbs_session_id or for an af_app_id");
            return false;
        }
        if (ogs_sbi_json_get(item, "mbs_session_id")) {
            cJSON *id = read_mbs_session_id(ogs_sbi_json_get(item, "mbs_session_id"));

            if (!id)
                return false;
            cJSON_AddItemToObject(entry, "mbsSessionId", id);
        }
        copy_string(entry, "afAppId", item, "af_app_id");

        if (ogs_sbi_json_get(item, "qos_index")) {
            cJSON *five_qis = cJSON_AddArrayToObject(data, "5qis");

            ogs_assert(five_qis);
            cJSON_ArrayForEach(index, ogs_sbi_json_get(item, "qos_index")) {
                int five_qi = cJSON_IsString(index) ? atoi(index->valuestring) : 0;

                if (five_qi < 1 || five_qi > 254) {
                    ogs_error("pcf.mbs.policy_data: qos_index is a list of 5QIs from 1 to 254");
                    return false;
                }
                cJSON_AddItemToArray(five_qis, cJSON_CreateNumber(five_qi));
            }
            if (!cJSON_GetArraySize(five_qis)) {
                ogs_error("pcf.mbs.policy_data: qos_index is a list of 5QIs from 1 to 254");
                return false;
            }
        }
        if (!read_number(item, "max_arp_level", 1, 15, &value, &presence))
            return false;
        if (presence)
            cJSON_AddNumberToObject(data, "maxMbsArpLevel", value);
        if (!read_number(item, "max_session_ambr", 1, INT64_MAX, &value, &presence))
            return false;
        if (presence) {
            char *rate = ogs_sbi_bitrate_print(value);

            cJSON_AddStringToObject(data, "maxMbsSessionAmbr", rate);
            ogs_free(rate);
        }
        if (!read_number(item, "max_gbr", 1, INT64_MAX, &value, &presence))
            return false;
        if (presence) {
            char *rate = ogs_sbi_bitrate_print(value);

            cJSON_AddStringToObject(data, "maxGbr", rate);
            ogs_free(rate);
        }
    }
    return true;
}

static bool read_charging(const cJSON *charging)
{
    const char *method = ogs_sbi_json_get_string(charging, "metering_method");
    uint64_t rating_group;

    if (!HAS_ONLY(charging, "charging", "rating_group", "metering_method") ||
        !read_number(charging, "rating_group", 0, UINT32_MAX, &rating_group, NULL))
        return false;
    if (ogs_sbi_json_get(charging, "metering_method") &&
        (!method || (strcmp(method, "DURATION") && strcmp(method, "VOLUME") && strcmp(method, "DURATION_VOLUME") && strcmp(method, "EVENT")))) {
        ogs_error("pcf.mbs.charging: metering_method is DURATION, VOLUME, DURATION_VOLUME or EVENT");
        return false;
    }
    conf.charging = cJSON_CreateObject();
    ogs_assert(conf.charging);
    cJSON_AddStringToObject(conf.charging, "mbsChgId", "chg-1");
    cJSON_AddNumberToObject(conf.charging, "mbsRatingGrp", rating_group);
    if (method)
        cJSON_AddStringToObject(conf.charging, "meteringMethod", method);
    return true;
}

static bool read_failure_handling(const cJSON *list)
{
    const cJSON *item = NULL;

    conf.failure_handling = cJSON_CreateObject();
    ogs_assert(conf.failure_handling);
    cJSON_ArrayForEach(item, list) {
        const char *code = ogs_sbi_json_get_string(item, "failure_code"), *action = ogs_sbi_json_get_string(item, "action");
        const char *reference = ogs_sbi_json_get_string(item, "qos_reference");
        uint64_t attempts = 1;
        bool has_attempts;
        cJSON *reaction;

        if (!HAS_ONLY(item, "failure_handling", "failure_code", "action", "attempts", "qos_reference") ||
            !read_number(item, "attempts", 1, 10, &attempts, &has_attempts))
            return false;
        if (!code || OpenAPI_mbs_failure_code_FromString((char *)code) == OpenAPI_mbs_failure_code_NULL) {
            ogs_error("pcf.mbs.failure_handling: failure_code [%s] is not one of TS 29.537 table 6.1.6.3.4-1", code ? code : "");
            return false;
        }
        if (!action || (strcmp(action, "retain") && strcmp(action, "reinstall") && strcmp(action, "modify") && strcmp(action, "remove"))) {
            ogs_error("pcf.mbs.failure_handling: action is retain, reinstall, modify or remove");
            return false;
        }
        if ((has_attempts && strcmp(action, "reinstall")) || !reference != !!strcmp(action, "modify")) {
            ogs_error("pcf.mbs.failure_handling: attempts is only for reinstall, and qos_reference for modify, that needs it");
            return false;
        }
        reaction = cJSON_CreateObject();
        ogs_assert(reaction);
        cJSON_AddStringToObject(reaction, "action", action);
        cJSON_AddNumberToObject(reaction, "attempts", attempts);
        if (reference)
            cJSON_AddStringToObject(reaction, "qosReference", reference);
        ogs_sbi_json_set(conf.failure_handling, code, reaction);
    }
    return true;
}

static bool read_config(const cJSON *mbs)
{
    const cJSON *item;

    if (!HAS_ONLY(mbs, "", "bsf", "udr", "policy_data_required", "default_arp", "default_max_bit_rate", "reservation_priority",
                "qos_characteristics", "standardized_qos", "policy_data", "charging", "failure_handling") ||
        !read_bool(mbs, "bsf", &conf.bsf) || !read_bool(mbs, "udr", &conf.udr) ||
        !read_bool(mbs, "policy_data_required", &conf.policy_data_required))
        return false;
    if (ogs_sbi_json_get(mbs, "default_max_bit_rate") &&
        !read_number(mbs, "default_max_bit_rate", 1, INT64_MAX, &conf.default_max_bit_rate, NULL))
        return false;
    if ((item = ogs_sbi_json_get(mbs, "default_arp")) && !(conf.default_arp = read_arp(item, "default_arp")))
        return false;
    if ((item = ogs_sbi_json_get(mbs, "reservation_priority")) && !read_reservation_priority(item))
        return false;
    if ((item = ogs_sbi_json_get(mbs, "qos_characteristics")) && !read_qos_characteristics(item))
        return false;
    if ((item = ogs_sbi_json_get(mbs, "standardized_qos")) && !read_standardized_qos(item))
        return false;
    if ((item = ogs_sbi_json_get(mbs, "policy_data")) && !read_policy_data(item))
        return false;
    if ((item = ogs_sbi_json_get(mbs, "charging")) && !read_charging(item))
        return false;
    if ((item = ogs_sbi_json_get(mbs, "failure_handling")) && !read_failure_handling(item))
        return false;
    return true;
}

int pcf_mbs_parse_config(ogs_yaml_iter_t *parent)
{
    cJSON *mbs;
    bool ok;

    ogs_assert(parent);
    ogs_assert(parent->pair);

    pcf_mbs_config_final();
    mbs = yaml_to_json(parent->document, yaml_document_get_node(parent->document, parent->pair->value));
    ok = read_config(mbs);
    cJSON_Delete(mbs);
    if (!ok)
        pcf_mbs_config_final();
    return ok ? OGS_OK : OGS_ERROR;
}

void pcf_mbs_config_final(void)
{
    cJSON_Delete(conf.default_arp);
    cJSON_Delete(conf.reservation_priority);
    cJSON_Delete(conf.qos_chars);
    cJSON_Delete(conf.standardized_qos);
    cJSON_Delete(conf.policy_data);
    cJSON_Delete(conf.charging);
    cJSON_Delete(conf.failure_handling);
    memset(&conf, 0, sizeof(conf));
}

/* === Derivation of the policies === */

void pcf_mbs_reject_clear(pcf_mbs_reject_t *reject)
{
    ogs_assert(reject);
    if (reject->acc_max_mbs_bw)
        ogs_free(reject->acc_max_mbs_bw);
    memset(reject, 0, sizeof(*reject));
}

static bool fail(pcf_mbs_reject_t *reject, int status, const char *cause, const char *detail)
{
    reject->status = status;
    reject->cause = cause;
    reject->detail = detail;
    return false;
}

static bool fail_invalid(pcf_mbs_reject_t *reject, const char *detail)
{
    return fail(reject, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MBS_SERVICE_INFO", detail);
}

static bool fail_not_authorized(pcf_mbs_reject_t *reject, const char *detail)
{
    return fail(reject, OGS_SBI_HTTP_STATUS_FORBIDDEN, "MBS_SERVICE_INFO_NOT_AUTHORIZED", detail);
}

static bool fail_filter(pcf_mbs_reject_t *reject, const char *detail)
{
    return fail(reject, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "FILTER_RESTRICTIONS_NOT_RESPECTED", detail);
}

static bool is_number(const char *str, size_t max_digits)
{
    return *str && strspn(str, "0123456789") == strlen(str) && strlen(str) <= max_digits;
}

/* "any" or an IPv4 or IPv6 address, that may be masked */
static bool is_filter_address(const char *str)
{
    char addr[INET6_ADDRSTRLEN];
    const char *mask = str ? strchr(str, '/') : NULL;
    uint8_t buf[OGS_IPV6_LEN];
    int family, bits;

    if (!str)
        return false;
    if (!strcmp(str, "any"))
        return true;
    if (mask ? mask - str >= (int)sizeof(addr) : strlen(str) >= sizeof(addr))
        return false;
    ogs_cpystrn(addr, str, mask ? mask - str + 1 : sizeof(addr));
    family = strchr(addr, ':') ? AF_INET6 : AF_INET;
    bits = family == AF_INET6 ? 128 : 32;
    if (inet_pton(family, addr, buf) != 1)
        return false;
    return !mask || (is_number(mask + 1, 3) && atoi(mask + 1) <= bits);
}

/*
 * The restrictions of TS 29.214 V19.3.0 clause 5.3.8 on the description of an IP flow: only the action "permit", no "!", no "assigned", no
 * options, no lists or ranges of ports, and a single IP flow.
 */
static bool check_flow_description(const char *description, pcf_mbs_reject_t *reject)
{
    char *copy, *saveptr = NULL, *token[12] = { NULL };
    int num = 0, i = 4, side;
    bool ok = false;

    copy = ogs_strdup(description);
    ogs_assert(copy);
    /* the last place of token stays NULL */
    for (token[0] = ogs_strtok_r(copy, " ", &saveptr); token[num] && num < (int)OGS_ARRAY_SIZE(token) - 2;
            token[++num] = ogs_strtok_r(NULL, " ", &saveptr))
        ;

    if (num < 7 || strcmp(token[3], "from")) {
        fail_invalid(reject, "An entry of mbsFlowDescs is not an IPFilterRule");
        goto done;
    }
    if (strcmp(token[0], "permit")) {
        fail_filter(reject, "The action of an entry of mbsFlowDescs is not permit");
        goto done;
    }
    /* the packet filters of an MBS session are for downlink IP flows */
    if (strcmp(token[1], "out")) {
        fail_invalid(reject, "An entry of mbsFlowDescs is not for a downlink IP flow");
        goto done;
    }
    if (strcmp(token[2], "ip") && !(is_number(token[2], 3) && atoi(token[2]) <= 255)) {
        fail_invalid(reject, "The protocol of an entry of mbsFlowDescs is neither ip nor a number");
        goto done;
    }
    for (side = 0; side < 2; side++) {
        if (side == 1 && (!token[i] || strcmp(token[i++], "to"))) {
            fail_invalid(reject, "An entry of mbsFlowDescs is not an IPFilterRule");
            goto done;
        }
        if (token[i] && (token[i][0] == '!' || !strcmp(token[i], "assigned"))) {
            fail_filter(reject, "An address of mbsFlowDescs is inverted or assigned");
            goto done;
        }
        if (!is_filter_address(token[i])) {
            fail_invalid(reject, "An entry of mbsFlowDescs has no valid address");
            goto done;
        }
        i++;
        if (token[i] && isdigit((unsigned char)token[i][0])) {
            if (strpbrk(token[i], ",-")) {
                fail_filter(reject, "An entry of mbsFlowDescs has a list or a range of ports");
                goto done;
            }
            if (!is_number(token[i], 5) || atoi(token[i]) > 65535) {
                fail_invalid(reject, "An entry of mbsFlowDescs has no valid port");
                goto done;
            }
            i++;
        }
    }
    if (token[i]) {
        fail_filter(reject, "An entry of mbsFlowDescs has options");
        goto done;
    }
    ok = true;

done:
    ogs_free(copy);
    return ok;
}

/*
 * [Implementation-defined] Jaime (UPV): mbsFlowDescs is optional in the MBS service information but the filters are mandatory in the rule, and no
 * clause says what to do without them. The only component of an MBS session takes all its traffic: that of the multicast address, if the MBS
 * session has one, or any.
 */
static cJSON *session_flow_description(const cJSON *mbs_session_id)
{
    const cJSON *ssm = ogs_sbi_json_get(mbs_session_id, "ssm");
    const cJSON *source = ogs_sbi_json_get(ssm, "sourceIpAddr"), *dest = ogs_sbi_json_get(ssm, "destIpAddr");
    const char *source_addr = ogs_sbi_json_get_string(source, "ipv4Addr"), *dest_addr = ogs_sbi_json_get_string(dest, "ipv4Addr");
    cJSON *flows = cJSON_CreateArray();
    char *description;

    ogs_assert(flows);
    if (!source_addr)
        source_addr = ogs_sbi_json_get_string(source, "ipv6Addr");
    if (!dest_addr)
        dest_addr = ogs_sbi_json_get_string(dest, "ipv6Addr");
    description = ogs_msprintf("permit out ip from %s to %s", source_addr ? source_addr : "any", dest_addr ? dest_addr : "any");
    ogs_assert(description);
    cJSON_AddItemToArray(flows, cJSON_CreateString(description));
    ogs_free(description);
    return flows;
}

static bool is_arp(const cJSON *arp)
{
    const char *cap = ogs_sbi_json_get_string(arp, "preemptCap"), *vuln = ogs_sbi_json_get_string(arp, "preemptVuln");

    return ogs_sbi_json_is_integer(ogs_sbi_json_get(arp, "priorityLevel"), 1, 15) &&
        cap && (!strcmp(cap, "NOT_PREEMPT") || !strcmp(cap, "MAY_PREEMPT")) &&
        vuln && (!strcmp(vuln, "NOT_PREEMPTABLE") || !strcmp(vuln, "PREEMPTABLE"));
}

/* An optional BitRate; false if it is present and not valid. *bps is not changed if it is absent. */
static bool read_bitrate(const cJSON *object, const char *name, uint64_t *bps)
{
    const cJSON *item = ogs_sbi_json_get(object, name);

    return !item || (cJSON_IsString(item) && ogs_sbi_bitrate_parse(item->valuestring, bps));
}

/* The authorized QoS of a service data flow; a bit rate of 0 is one that is not derived */
typedef struct mbs_qos_s {
    int five_qi;
    bool gbr;
    uint64_t max_dl;
    uint64_t gua_dl;
    int aver_window;        /* 0 if the consumer asks for none */
    const cJSON *arp;       /* the requested one or that of the reference, NULL if none */
    const cJSON *qos_char;  /* of a 5QI that is not standardized */
    const cJSON *changed;   /* conf.standardized_qos of one that is, or NULL */
} mbs_qos_t;

/* mbsMediaInfo: the 5QI of the media type of TS 29.513 V19.7.0 table 7.5.2-1 ("application" is 1 or 2 there) and the requested bandwidth */
static bool qos_of_media_info(const cJSON *info, mbs_qos_t *qos, pcf_mbs_reject_t *reject)
{
    const cJSON *type = ogs_sbi_json_get(info, "mbsMedType");

    if (!cJSON_IsObject(info) || (type && !cJSON_IsString(type)))
        return fail_invalid(reject, "Invalid mbsMediaInfo");
    if (!type)
        qos->five_qi = 9;
    else if (!strcmp(type->valuestring, "AUDIO"))
        qos->five_qi = 1;
    else if (!strcmp(type->valuestring, "VIDEO") || !strcmp(type->valuestring, "APPLICATION"))
        qos->five_qi = 2;
    else
        qos->five_qi = 9;
    if (!read_bitrate(info, "maxReqMbsBwDl", &qos->max_dl) || !read_bitrate(info, "minReqMbsBwDl", &qos->gua_dl))
        return fail_invalid(reject, "Invalid bit rate in mbsMediaInfo");
    return true;
}

static bool qos_of_request(const cJSON *req, mbs_qos_t *qos, pcf_mbs_reject_t *reject)
{
    const cJSON *five_qi = ogs_sbi_json_get(req, "5qi"), *window = ogs_sbi_json_get(req, "averWindow");
    const cJSON *arp = ogs_sbi_json_get(req, "reqMbsArp");

    if (!ogs_sbi_json_is_integer(five_qi, 0, 255))
        return fail_invalid(reject, "No valid 5qi in mbsQoSReq");
    if (window && !ogs_sbi_json_is_integer(window, 1, 4095))
        return fail_invalid(reject, "Invalid averWindow in mbsQoSReq");
    if (arp && !is_arp(arp))
        return fail_invalid(reject, "Invalid reqMbsArp in mbsQoSReq");
    if (!read_bitrate(req, "maxBitRate", &qos->max_dl) || !read_bitrate(req, "guarBitRate", &qos->gua_dl))
        return fail_invalid(reject, "Invalid bit rate in mbsQoSReq");
    qos->five_qi = five_qi->valueint;
    qos->aver_window = window ? window->valueint : 0;
    qos->arp = arp;
    return true;
}

/* qosRef: a reference to QoS that the operator configures, in qos_profiles. The caller frees the ARP. */
static bool qos_of_reference(const cJSON *ref, mbs_qos_t *qos, cJSON **arp, pcf_mbs_reject_t *reject)
{
    pcf_qos_profile_t *profile = cJSON_IsString(ref) ? pcf_qos_profile_find(ref->valuestring) : NULL;

    /* TS 29.537 V19.4.0 table 6.1.7.3-1: “invalid QoS reference” is an example of INVALID_MBS_SERVICE_INFO */
    if (!profile)
        return fail_invalid(reject, "Unknown qosRef");
    qos->five_qi = profile->qos_index;
    qos->max_dl = profile->mbr_downlink;
    qos->gua_dl = profile->alt.gbr.downlink;
    if (profile->dynamic) {
        *arp = build_arp(profile->dynamic_rule.qos.arp.priority_level,
                profile->dynamic_rule.qos.arp.pre_emption_capability == OGS_5GC_PRE_EMPTION_ENABLED,
                profile->dynamic_rule.qos.arp.pre_emption_vulnerability == OGS_5GC_PRE_EMPTION_ENABLED);
        qos->arp = *arp;
    }
    return true;
}

/* What is common to the three ways of asking for QoS: the resource type of the 5QI and the bit rates of TS 29.513 V19.7.0 table 7.5.2-1 */
static bool complete_qos(mbs_qos_t *qos, pcf_mbs_reject_t *reject)
{
    const standardized_5qi_t *standardized = standardized_5qi_find(qos->five_qi);
    resource_type_e type;
    char name[8];

    ogs_snprintf(name, sizeof(name), "%d", qos->five_qi);
    if (standardized) {
        type = standardized->type;
        qos->changed = ogs_sbi_json_get(conf.standardized_qos, name);
    } else {
        const char *resource_type;

        qos->qos_char = ogs_sbi_json_get(conf.qos_chars, name);
        if (!qos->qos_char)
            return fail_not_authorized(reject, "The 5QI is neither standardized nor configured");
        resource_type = ogs_sbi_json_get_string(qos->qos_char, "resourceType");
        type = strcmp(resource_type, "NON_GBR") ? RESOURCE_GBR : RESOURCE_NON_GBR;
    }
    qos->gbr = type == RESOURCE_GBR;

    if (!qos->max_dl)
        qos->max_dl = conf.default_max_bit_rate;
    if (qos->max_dl && qos->gua_dl > qos->max_dl)
        return fail_invalid(reject, "The guaranteed bit rate is higher than the maximum one");
    if (qos->gbr) {
        if (!qos->max_dl)
            qos->max_dl = qos->gua_dl;
        if (!qos->max_dl)
            return fail_invalid(reject, "No bit rate for a GBR 5QI");
        if (!qos->gua_dl)
            qos->gua_dl = qos->max_dl;
    } else {
        /* TS 29.513 V19.7.0 clause 7.5.2: “Authorized Guaranteed Data Rate DL shall not be derived for non-GBR 5QI values.” */
        qos->gua_dl = 0;
        qos->aver_window = 0;
    }
    return true;
}

pcf_mbs_reaction_t pcf_mbs_reaction_to(const char *failure_code)
{
    const cJSON *configured = failure_code ? ogs_sbi_json_get(conf.failure_handling, failure_code) : NULL;
    const char *action = ogs_sbi_json_get_string(configured, "action");
    pcf_mbs_reaction_t reaction;

    memset(&reaction, 0, sizeof(reaction));
    if (!configured)
        return reaction;
    if (!strcmp(action, "reinstall"))
        reaction.type = PCF_MBS_REINSTALL;
    else if (!strcmp(action, "modify"))
        reaction.type = PCF_MBS_MODIFY;
    else if (!strcmp(action, "remove"))
        reaction.type = PCF_MBS_REMOVE;
    reaction.attempts = ogs_sbi_json_get(configured, "attempts")->valueint;
    reaction.qos_reference = ogs_sbi_json_get_string(configured, "qosReference");
    return reaction;
}

bool pcf_mbs_check_config(void)
{
    const cJSON *configured = NULL;

    cJSON_ArrayForEach(configured, conf.failure_handling) {
        const char *reference = ogs_sbi_json_get_string(configured, "qosReference");
        const cJSON *qos_char = NULL;
        cJSON *qos = cJSON_CreateObject(), *fallback;

        ogs_assert(qos);
        cJSON_AddStringToObject(qos, "mbsQosId", "check");
        fallback = reference ? pcf_mbs_qos_of_reference(reference, qos, &qos_char) : NULL;
        cJSON_Delete(qos);
        if (reference && !fallback) {
            ogs_error("pcf.mbs.failure_handling: qos_reference [%s] is not one of the qos_profiles, with a 5QI that is standardized or "
                    "in qos_characteristics and the bit rate of a GBR one", reference);
            return false;
        }
        cJSON_Delete(fallback);
    }
    return true;
}

static bool read_reservation(const cJSON *object, const cJSON **arp)
{
    const cJSON *priority = ogs_sbi_json_get(object, "mbsSdfResPrio");

    if (!priority)
        return true;
    if (!cJSON_IsString(priority) || OpenAPI_reserv_priority_FromString(priority->valuestring) == OpenAPI_reserv_priority_NULL)
        return false;
    *arp = ogs_sbi_json_get(conf.reservation_priority, priority->valuestring);
    return true;
}

static void add_bitrate(cJSON *object, const char *name, uint64_t bps)
{
    char *rate;

    if (!bps)
        return;
    rate = ogs_sbi_bitrate_print(bps);
    ogs_assert(rate);
    cJSON_AddStringToObject(object, name, rate);
    ogs_free(rate);
}

/*
 * [Implementation-defined] Jaime (UPV): an MBS PCC rule for each media component, "pcc-" and "qos-" with the number of the component as the
 * identifiers of the rule and of its QoS decision; TS 29.537 only asks for identifiers that are unique in the MBS session.
 */
static void rule_names(int number, char *rule_id, char *qos_id, size_t size)
{
    ogs_snprintf(rule_id, size, "pcc-%d", number);
    ogs_snprintf(qos_id, size, "qos-%d", number);
}

/* The precedence of a rule that continues does not change; a new rule takes the lowest one that is free */
static int select_precedence(const cJSON *rules, const cJSON *previous, const char *rule_id)
{
    const cJSON *before = ogs_sbi_json_get(ogs_sbi_json_get(ogs_sbi_json_get(previous, "mbsPccRules"), rule_id), "precedence"), *rule = NULL;
    bool used[MBS_MAX_PRECEDENCE + 1] = { false };
    int i;

    if (before)
        return before->valueint;
    cJSON_ArrayForEach(rule, rules)
        used[ogs_sbi_json_get(rule, "precedence")->valueint] = true;
    cJSON_ArrayForEach(rule, ogs_sbi_json_get(previous, "mbsPccRules"))
        used[ogs_sbi_json_get(rule, "precedence")->valueint] = true;
    for (i = 1; i < MBS_MAX_PRECEDENCE && used[i]; i++)
        ;
    return i;
}

/* The MbsQosDec of a QoS that is complete */
static cJSON *build_qos_dec(const char *qos_id, const mbs_qos_t *qos, const cJSON *arp)
{
    cJSON *dec = cJSON_CreateObject();
    const cJSON *item;
    int aver_window = qos->aver_window;

    ogs_assert(dec);
    cJSON_AddStringToObject(dec, "mbsQosId", qos_id);
    cJSON_AddNumberToObject(dec, "5qi", qos->five_qi);
    add_bitrate(dec, "mbrDl", qos->max_dl);
    add_bitrate(dec, "gbrDl", qos->gua_dl);
    cJSON_AddItemToObject(dec, "arp", arp ? cJSON_Duplicate(arp, 1) : build_arp(9, false, false));
    /* TS 29.537 V19.4.0 table 6.1.6.2.8-1, NOTE 1: only a value other than that of the 5QI. The averaging window that is asked for goes
     * before that of the operator. */
    if (!aver_window && (item = ogs_sbi_json_get(qos->changed, "averWindow")))
        aver_window = item->valueint;
    item = ogs_sbi_json_get(qos->qos_char, "averWindow");
    if (aver_window && aver_window != (item ? item->valueint : MBS_STANDARDIZED_AVER_WINDOW))
        cJSON_AddNumberToObject(dec, "averWindow", aver_window);
    if ((item = ogs_sbi_json_get(qos->changed, "priorityLevel")))
        cJSON_AddNumberToObject(dec, "priorityLevel", item->valueint);
    if ((item = ogs_sbi_json_get(qos->changed, "mbsMaxDataBurstVol")))
        cJSON_AddNumberToObject(dec, "mbsMaxDataBurstVol", item->valueint);
    return dec;
}

cJSON *pcf_mbs_qos_of_reference(const char *reference, const cJSON *qos, const cJSON **qos_char)
{
    cJSON *ref = cJSON_CreateString(reference), *arp = NULL, *dec = NULL;
    pcf_mbs_reject_t reject;
    mbs_qos_t next;

    ogs_assert(ref);
    ogs_assert(qos_char);
    memset(&next, 0, sizeof(next));
    memset(&reject, 0, sizeof(reject));
    *qos_char = NULL;
    if (qos_of_reference(ref, &next, &arp, &reject)) {
        /* what the reference does not have is that of the rule */
        if (!next.max_dl && !next.gua_dl)
            read_bitrate(qos, "mbrDl", &next.max_dl);
        if (complete_qos(&next, &reject)) {
            dec = build_qos_dec(ogs_sbi_json_get_string(qos, "mbsQosId"), &next, next.arp ? next.arp : ogs_sbi_json_get(qos, "arp"));
            *qos_char = next.qos_char;
        }
    }
    if (!dec)
        ogs_error("The QoS reference [%s] cannot be used: %s", reference, reject.detail ? reject.detail : "");
    cJSON_Delete(ref);
    cJSON_Delete(arp);
    return dec;
}

/* One media component: its MBS PCC rule and its QoS decision are added to the decision */
static bool derive_component(cJSON *decision, const cJSON *component, const cJSON *serv_info, const cJSON *mbs_session_id,
        const cJSON *policy_data, const cJSON *previous, uint64_t *total_gbr, pcf_mbs_reject_t *reject)
{
    const cJSON *number = ogs_sbi_json_get(component, "mbsMedCompNum"), *flows = ogs_sbi_json_get(component, "mbsFlowDescs");
    const cJSON *info = ogs_sbi_json_get(component, "mbsMediaInfo"), *ref = ogs_sbi_json_get(component, "qosRef");
    const cJSON *req = ogs_sbi_json_get(component, "mbsQoSReq"), *item = NULL, *limit;
    const cJSON *reservation_arp = NULL, *arp;
    cJSON *ref_arp = NULL, *rules, *rule;
    char rule_id[24], qos_id[24], key[16];
    mbs_qos_t qos;
    bool ok;

    if (!ogs_sbi_json_is_integer(number, 0, INT32_MAX))
        return fail_invalid(reject, "No valid mbsMedCompNum");
    ogs_snprintf(key, sizeof(key), "%d", number->valueint);
    if (strcmp(key, component->string))
        return fail_invalid(reject, "The key of mbsMediaComps is not the mbsMedCompNum");
    /* TS 29.571 V19.8.0 table 5.9.4.17-1: “Only one of these attributes may be present.” */
    if ((info ? 1 : 0) + (ref ? 1 : 0) + (req ? 1 : 0) > 1)
        return fail_invalid(reject, "More than one of mbsMediaInfo, qosRef and mbsQoSReq");

    if (flows && (!cJSON_IsArray(flows) || !cJSON_GetArraySize(flows)))
        return fail_invalid(reject, "Invalid mbsFlowDescs");
    cJSON_ArrayForEach(item, flows) {
        if (!cJSON_IsString(item))
            return fail_invalid(reject, "Invalid mbsFlowDescs");
        if (!check_flow_description(item->valuestring, reject))
            return false;
    }
    if (!flows && cJSON_GetArraySize(ogs_sbi_json_get(serv_info, "mbsMediaComps")) > 1)
        return fail_invalid(reject, "No mbsFlowDescs in one of several media components");

    /* the reservation priority of the component takes precedence over that of the service information */
    if (!read_reservation(serv_info, &reservation_arp) || !read_reservation(component, &reservation_arp))
        return fail_invalid(reject, "Invalid mbsSdfResPrio");

    memset(&qos, 0, sizeof(qos));
    if (info) {
        ok = qos_of_media_info(info, &qos, reject);
    } else if (req) {
        ok = qos_of_request(req, &qos, reject);
    } else if (ref) {
        ok = qos_of_reference(ref, &qos, &ref_arp, reject);
    } else {
        /* [Implementation-defined] Jaime (UPV): TS 29.513 table 7.5.2-1 has no rule for a component without QoS information: 5QI 9, non-GBR */
        qos.five_qi = 9;
        ok = true;
    }
    if (ok)
        ok = complete_qos(&qos, reject);

    /* TS 29.513 V19.7.0 table 7.5.2-2: the requested ARP, that of the reservation priority and that of the operator, in this order */
    arp = req && qos.arp ? qos.arp : reservation_arp ? reservation_arp : qos.arp ? qos.arp : conf.default_arp;

    limit = ogs_sbi_json_get(policy_data, "5qis");
    if (ok && limit) {
        cJSON_ArrayForEach(item, limit)
            if (cJSON_IsNumber(item) && item->valueint == qos.five_qi)
                break;
        if (!item)
            ok = fail_not_authorized(reject, "The 5QI is not allowed for the MBS session");
    }
    /* [Implementation-defined] Jaime (UPV): the default ARP is that of the lowest prioritized level (TS 29.513 table 7.5.2-2, NOTE 1) plus one */
    limit = ogs_sbi_json_get(policy_data, "maxMbsArpLevel");
    if (ok && cJSON_IsNumber(limit) && (arp ? ogs_sbi_json_get(arp, "priorityLevel")->valueint : 9) < limit->valueint)
        ok = fail_not_authorized(reject, "The ARP priority level is higher than the one allowed for the MBS session");
    if (!ok) {
        cJSON_Delete(ref_arp);
        return false;
    }
    *total_gbr += qos.gua_dl;

    rule_names(number->valueint, rule_id, qos_id, sizeof(rule_id));

    cJSON_AddItemToObject(ogs_sbi_json_get(decision, "mbsQosDecs"), qos_id, build_qos_dec(qos_id, &qos, arp));
    cJSON_Delete(ref_arp);

    if (qos.qos_char) {
        cJSON *chars = ogs_sbi_json_get(decision, "mbsQosChars");

        if (!chars) {
            chars = cJSON_AddObjectToObject(decision, "mbsQosChars");
            ogs_assert(chars);
        }
        ogs_sbi_json_set(chars, qos.qos_char->string, cJSON_Duplicate(qos.qos_char, 1));
    }

    rules = ogs_sbi_json_get(decision, "mbsPccRules");
    rule = cJSON_CreateObject();
    ogs_assert(rule);
    cJSON_AddStringToObject(rule, "mbsPccRuleId", rule_id);
    cJSON_AddItemToObject(rule, "mbsDlIpFlowInfo", flows ? cJSON_Duplicate(flows, 1) : session_flow_description(mbs_session_id));
    cJSON_AddNumberToObject(rule, "precedence", select_precedence(rules, previous, rule_id));
    cJSON_AddItemToObject(rule, "refMbsQosDec", cJSON_CreateStringArray((const char *const []){ qos_id }, 1));
    if (conf.charging)
        cJSON_AddItemToObject(rule, "refMbsChgData",
                cJSON_CreateStringArray((const char *const []){ ogs_sbi_json_get_string(conf.charging, "mbsChgId") }, 1));
    cJSON_AddItemToObject(rules, rule_id, rule);
    return true;
}

/* The policy control data that the configuration has for the MBS session, for the application, or for any */
static const cJSON *local_policy_data(const cJSON *mbs_session_id, const char *af_app_id)
{
    const cJSON *entry = NULL, *of_application = NULL, *of_any = NULL, *found;

    cJSON_ArrayForEach(entry, conf.policy_data) {
        const cJSON *id = ogs_sbi_json_get(entry, "mbsSessionId");
        const char *application = ogs_sbi_json_get_string(entry, "afAppId");

        if (id) {
            if (ogs_sbi_mbs_session_id_match(id, mbs_session_id))
                return ogs_sbi_json_get(entry, "data");
        } else if (application) {
            if (af_app_id && !of_application && !strcmp(application, af_app_id))
                of_application = entry;
        } else if (!of_any) {
            of_any = entry;
        }
    }
    found = of_application ? of_application : of_any;
    return found ? ogs_sbi_json_get(found, "data") : NULL;
}

static bool derive_session_ambr(cJSON *decision, const cJSON *serv_info, const cJSON *policy_data, pcf_mbs_reject_t *reject)
{
    uint64_t requested = 0, max = 0;

    if (!read_bitrate(serv_info, "mbsSessionAmbr", &requested))
        return fail_invalid(reject, "Invalid mbsSessionAmbr");
    read_bitrate(policy_data, "maxMbsSessionAmbr", &max);
    if (max && requested > max) {
        fail_not_authorized(reject, "The MBS Session-AMBR is higher than the one allowed for the MBS session");
        reject->acc_max_mbs_bw = ogs_sbi_bitrate_print(max);
        return false;
    }
    add_bitrate(decision, "authMbsSessAmbr", requested ? requested : max);
    return true;
}

cJSON *pcf_mbs_decision_derive(const cJSON *serv_info, const cJSON *mbs_session_id, const cJSON *policy_data,
        const cJSON *previous, pcf_mbs_reject_t *reject)
{
    const cJSON *components = ogs_sbi_json_get(serv_info, "mbsMediaComps"), *component = NULL, *app_id = ogs_sbi_json_get(serv_info, "afAppId");
    uint64_t max_gbr = 0, total_gbr = 0;
    cJSON *decision;
    bool ok = true;

    ogs_assert(reject);
    memset(reject, 0, sizeof(*reject));

    if (!cJSON_IsObject(components) || !cJSON_GetArraySize(components)) {
        fail_invalid(reject, "No mbsMediaComps");
        return NULL;
    }
    if (cJSON_GetArraySize(components) > MBS_MAX_COMPONENTS) {
        fail_not_authorized(reject, "Too many media components");
        return NULL;
    }
    if (app_id && !cJSON_IsString(app_id)) {
        fail_invalid(reject, "Invalid afAppId");
        return NULL;
    }
    if (!policy_data)
        policy_data = local_policy_data(mbs_session_id, app_id ? app_id->valuestring : NULL);
    if (!policy_data && conf.policy_data_required) {
        fail(reject, OGS_SBI_HTTP_STATUS_FORBIDDEN, "MBS_POLICY_CONTEXT_DENIED", "No policy control data for the MBS session");
        return NULL;
    }

    decision = cJSON_CreateObject();
    ogs_assert(decision);
    ogs_assert(cJSON_AddObjectToObject(decision, "mbsPccRules"));
    ogs_assert(cJSON_AddObjectToObject(decision, "mbsQosDecs"));

    cJSON_ArrayForEach(component, components) {
        ok = derive_component(decision, component, serv_info, mbs_session_id, policy_data, previous, &total_gbr, reject);
        if (!ok)
            break;
    }
    if (ok) {
        read_bitrate(policy_data, "maxGbr", &max_gbr);
        if (max_gbr && total_gbr > max_gbr) {
            ok = fail_not_authorized(reject, "The guaranteed bit rates add up to more than what is allowed for the MBS session");
            reject->acc_max_mbs_bw = ogs_sbi_bitrate_print(max_gbr);
        }
    }
    if (ok)
        ok = derive_session_ambr(decision, serv_info, policy_data, reject);
    if (!ok) {
        cJSON_Delete(decision);
        return NULL;
    }
    if (conf.charging) {
        cJSON *charging = cJSON_AddObjectToObject(decision, "mbsChargingData");

        ogs_assert(charging);
        cJSON_AddItemToObject(charging, ogs_sbi_json_get_string(conf.charging, "mbsChgId"), cJSON_Duplicate(conf.charging, 1));
    }
    return decision;
}

/* === Provisioning === */

static bool same(const cJSON *a, const cJSON *b)
{
    return a && b && ogs_sbi_json_is_equal(a, b);
}

static const char *qos_ref(const cJSON *rule)
{
    const cJSON *ref = cJSON_GetArrayItem(ogs_sbi_json_get(rule, "refMbsQosDec"), 0);

    return cJSON_IsString(ref) ? ref->valuestring : NULL;
}

static cJSON *member_of(cJSON *object, const char *name)
{
    cJSON *member = ogs_sbi_json_get(object, name);

    if (!member) {
        member = cJSON_AddObjectToObject(object, name);
        ogs_assert(member);
    }
    return member;
}

/* Put in current and in changes the entries of a map that are new or different */
static void provision_map(cJSON *current, cJSON *changes, const cJSON *decision, const char *name)
{
    const cJSON *entry = NULL;

    cJSON_ArrayForEach(entry, ogs_sbi_json_get(decision, name)) {
        if (same(ogs_sbi_json_get(ogs_sbi_json_get(current, name), entry->string), entry))
            continue;
        ogs_sbi_json_set(member_of(current, name), entry->string, cJSON_Duplicate(entry, 1));
        ogs_sbi_json_set(member_of(changes, name), entry->string, cJSON_Duplicate(entry, 1));
    }
}

cJSON *pcf_mbs_decision_provision(cJSON **current, cJSON *failed, const cJSON *decision)
{
    const cJSON *rules = ogs_sbi_json_get(decision, "mbsPccRules"), *decs = ogs_sbi_json_get(decision, "mbsQosDecs"), *rule = NULL, *ambr;
    cJSON *changes = cJSON_CreateObject(), *now_rules, *next;

    ogs_assert(current);
    ogs_assert(decision);
    ogs_assert(changes);
    if (!*current) {
        *current = cJSON_CreateObject();
        ogs_assert(*current);
    }
    now_rules = member_of(*current, "mbsPccRules");

    cJSON_ArrayForEach(rule, rules) {
        const cJSON *dec = ogs_sbi_json_get(decs, qos_ref(rule)), *failure = ogs_sbi_json_get(failed, rule->string);

        if (failure && same(ogs_sbi_json_get(failure, "rule"), rule) && same(ogs_sbi_json_get(failure, "qos"), dec))
            continue;
        if (failure)
            cJSON_DeleteItemFromObjectCaseSensitive(failed, rule->string);
        if (same(ogs_sbi_json_get(now_rules, rule->string), rule) &&
            same(ogs_sbi_json_get(ogs_sbi_json_get(*current, "mbsQosDecs"), qos_ref(rule)), dec))
            continue;
        ogs_sbi_json_set(now_rules, rule->string, cJSON_Duplicate(rule, 1));
        ogs_sbi_json_set(member_of(changes, "mbsPccRules"), rule->string, cJSON_Duplicate(rule, 1));
        ogs_sbi_json_set(member_of(*current, "mbsQosDecs"), qos_ref(rule), cJSON_Duplicate(dec, 1));
        ogs_sbi_json_set(member_of(changes, "mbsQosDecs"), qos_ref(rule), cJSON_Duplicate(dec, 1));
    }
    /*
     * TS 29.537 V19.4.0 clause 5.2.3.2.2: “For removing a previously provisioned MBS PCC rule, the corresponding map entry value shall be set to
     * "NULL"”. The QoS decisions and characteristics stay (table 6.1.6.2.3-1, NOTE).
     */
    for (rule = now_rules->child; rule; rule = next) {
        next = rule->next;
        if (ogs_sbi_json_get(rules, rule->string))
            continue;
        ogs_sbi_json_set(member_of(changes, "mbsPccRules"), rule->string, cJSON_CreateNull());
        cJSON_DeleteItemFromObjectCaseSensitive(now_rules, rule->string);
    }
    for (rule = failed ? failed->child : NULL; rule; rule = next) {
        next = rule->next;
        if (!ogs_sbi_json_get(rules, rule->string))
            cJSON_DeleteItemFromObjectCaseSensitive(failed, rule->string);
    }

    provision_map(*current, changes, decision, "mbsQosChars");
    provision_map(*current, changes, decision, "mbsChargingData");
    ambr = ogs_sbi_json_get(decision, "authMbsSessAmbr");
    if (ambr && !same(ogs_sbi_json_get(*current, "authMbsSessAmbr"), ambr)) {
        ogs_sbi_json_set(*current, "authMbsSessAmbr", cJSON_Duplicate(ambr, 1));
        ogs_sbi_json_set(changes, "authMbsSessAmbr", cJSON_Duplicate(ambr, 1));
    }

    if (!changes->child) {
        cJSON_Delete(changes);
        return NULL;
    }
    return changes;
}

void pcf_mbs_decision_strip(cJSON *decision, uint64_t features)
{
    cJSON *rule = NULL;

    if (OGS_SBI_FEATURES_IS_SET(features, PCF_MBS_FEATURE_5MBS2))
        return;
    cJSON_DeleteItemFromObjectCaseSensitive(decision, "mbsChargingData");
    cJSON_ArrayForEach(rule, ogs_sbi_json_get(decision, "mbsPccRules"))
        cJSON_DeleteItemFromObjectCaseSensitive(rule, "refMbsChgData");
}
