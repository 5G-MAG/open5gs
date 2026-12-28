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

#include "ogs-sbi.h"

/* === Query parameters === */

static char *list_to_string(const OpenAPI_list_t *list);
static bool is_hexadecimal(const char *v, size_t length);
static OpenAPI_list_t *parse_list(const char *v);
static bool parse_preferred_tai(
        ogs_sbi_discovery_option_t *discovery_option, char *v);
static cJSON *parse_features(const char *v);

void ogs_sbi_discovery_option_set_more_params(
        const ogs_sbi_discovery_option_t *option,
        ogs_hash_t *hash, const char *prefix)
{
    ogs_hash_index_t *hi = NULL;
    char *features = NULL;

    ogs_assert(option);
    ogs_assert(hash);

    if (option->supported_features)
        ogs_sbi_discovery_option_set_param(hash, prefix,
                OGS_SBI_PARAM_SUPPORTED_FEATURES,
                ogs_strdup(option->supported_features));
    if (option->amf_region_id)
        ogs_sbi_discovery_option_set_param(hash, prefix,
                OGS_SBI_PARAM_AMF_REGION_ID, ogs_strdup(option->amf_region_id));
    if (option->amf_set_id)
        ogs_sbi_discovery_option_set_param(hash, prefix,
                OGS_SBI_PARAM_AMF_SET_ID, ogs_strdup(option->amf_set_id));
    if (option->preferred_tai)
        ogs_sbi_discovery_option_set_param(hash, prefix,
                OGS_SBI_PARAM_PREFERRED_TAI,
                ogs_sbi_discovery_option_build_tai(option->preferred_tai));
    if (option->preferred_locality)
        ogs_sbi_discovery_option_set_param(hash, prefix,
                OGS_SBI_PARAM_PREFERRED_LOCALITY,
                ogs_strdup(option->preferred_locality));
    if (option->preferred_nf_instances)
        ogs_sbi_discovery_option_set_param(hash, prefix,
                OGS_SBI_PARAM_PREFERRED_NF_INSTANCES,
                list_to_string(option->preferred_nf_instances));
    if (option->preferred_collocated_nf_types)
        ogs_sbi_discovery_option_set_param(hash, prefix,
                OGS_SBI_PARAM_PREFERRED_COLLOCATED_NF_TYPES,
                list_to_string(option->preferred_collocated_nf_types));
    if (option->preferred_features) {
        features = cJSON_PrintUnformatted(option->preferred_features);
        ogs_assert(features);
        ogs_sbi_discovery_option_set_param(hash, prefix,
                OGS_SBI_PARAM_PREFERRED_FEATURES, ogs_strdup(features));
        cJSON_free(features);
    }

    for (hi = option->other_params ? ogs_hash_first(option->other_params) :
            NULL; hi; hi = ogs_hash_next(hi))
        ogs_sbi_discovery_option_set_param(hash, prefix,
                ogs_hash_this_key(hi), ogs_strdup(ogs_hash_this_val(hi)));
}

static char *list_to_string(const OpenAPI_list_t *list)
{
    OpenAPI_lnode_t *node = NULL;
    char *v = NULL;

    OpenAPI_list_for_each(list, node)
        v = v ? ogs_mstrcatf(v, ",%s", (char *)node->data) :
            ogs_strdup(node->data);
    ogs_assert(v);
    return v;
}

bool ogs_sbi_discovery_option_parse_more_param(
        ogs_sbi_discovery_option_t *option,
        const char *name, char *v, bool *is_valid)
{
    ogs_assert(option);
    ogs_assert(name);
    ogs_assert(is_valid);

    *is_valid = false;
    if (!ogs_strcasecmp(name, OGS_SBI_PARAM_SUPPORTED_FEATURES)) {
        if (v && !option->supported_features && is_hexadecimal(v, strlen(v)))
            option->supported_features = ogs_strdup(v);
        *is_valid = option->supported_features != NULL;
    } else if (!ogs_strcasecmp(name, OGS_SBI_PARAM_AMF_REGION_ID)) {
        if (v && !option->amf_region_id && is_hexadecimal(v, 2))
            option->amf_region_id = ogs_strdup(v);
        *is_valid = option->amf_region_id != NULL;
    } else if (!ogs_strcasecmp(name, OGS_SBI_PARAM_AMF_SET_ID)) {
        if (v && !option->amf_set_id && is_hexadecimal(v, 3) && *v <= '3')
            option->amf_set_id = ogs_strdup(v);
        *is_valid = option->amf_set_id != NULL;
    } else if (!ogs_strcasecmp(name, OGS_SBI_PARAM_PREFERRED_TAI)) {
        *is_valid = option->preferred_tai || parse_preferred_tai(option, v);
    } else if (!ogs_strcasecmp(name, OGS_SBI_PARAM_PREFERRED_LOCALITY)) {
        if (v && !option->preferred_locality)
            option->preferred_locality = ogs_sbi_url_decode(v);
        *is_valid = option->preferred_locality != NULL;
    } else if (!ogs_strcasecmp(name, OGS_SBI_PARAM_PREFERRED_NF_INSTANCES)) {
        if (!option->preferred_nf_instances)
            option->preferred_nf_instances = parse_list(v);
        *is_valid = option->preferred_nf_instances != NULL;
    } else if (!ogs_strcasecmp(name,
                OGS_SBI_PARAM_PREFERRED_COLLOCATED_NF_TYPES)) {
        if (!option->preferred_collocated_nf_types)
            option->preferred_collocated_nf_types = parse_list(v);
        *is_valid = option->preferred_collocated_nf_types != NULL;
    } else if (!ogs_strcasecmp(name, OGS_SBI_PARAM_PREFERRED_FEATURES)) {
        if (!option->preferred_features)
            option->preferred_features = parse_features(v);
        *is_valid = option->preferred_features != NULL;
    } else
        return false;

    return true;
}

static bool is_hexadecimal(const char *v, size_t length)
{
    return strlen(v) == length &&
        strspn(v, "0123456789abcdefABCDEF") == length;
}

/* The items of 1..N separated by commas, or NULL */
static OpenAPI_list_t *parse_list(const char *v)
{
    char *decoded = v ? ogs_sbi_url_decode((char *)v) : NULL;
    char *token = NULL, *saveptr = NULL;
    OpenAPI_list_t *list = NULL;

    if (!decoded)
        return NULL;
    for (token = ogs_strtok_r(decoded, ",", &saveptr); token;
            token = ogs_strtok_r(NULL, ",", &saveptr)) {
        if (!list)
            list = OpenAPI_list_create();
        ogs_assert(list);
        OpenAPI_list_add(list, ogs_strdup(token));
    }
    ogs_free(decoded);
    return list;
}

static bool parse_preferred_tai(
        ogs_sbi_discovery_option_t *discovery_option, char *v)
{
    ogs_sbi_discovery_option_t *preferred = NULL;

    if (!v)
        return false;
    preferred = ogs_sbi_discovery_option_new();
    if (ogs_sbi_discovery_option_parse_tai(preferred, v) != OGS_OK) {
        ogs_sbi_discovery_option_free(preferred);
        return false;
    }
    discovery_option->preferred_tai = preferred;
    return true;
}

static cJSON *parse_features(const char *v)
{
    char *decoded = v ? ogs_sbi_url_decode((char *)v) : NULL;
    cJSON *map = decoded ? cJSON_Parse(decoded) : NULL, *item = NULL;
    bool is_valid = cJSON_IsObject(map) && map->child;

    if (is_valid)
        cJSON_ArrayForEach(item, map)
            if (!cJSON_IsString(item) || !is_hexadecimal(
                        item->valuestring, strlen(item->valuestring)))
                is_valid = false;
    if (decoded)
        ogs_free(decoded);
    if (!is_valid) {
        cJSON_Delete(map);
        return NULL;
    }
    return map;
}

/*
 * TS 29.500 V19.7.1 clause 6.10.3.2: “If the service request contains
 * "3gpp-Sbi-Discovery-*" request header(s) that are not supported by the SCP,
 * the latter should include the corresponding query parameters in the discovery
 * request to the NRF.” But not those about the answer that the consumer can
 * take, as its NOTE 4 says.
 */
void ogs_sbi_discovery_option_add_other_param(
        ogs_sbi_discovery_option_t *discovery_option,
        const char *name, char *v)
{
    static const char *not_for_the_nrf[] = { OGS_SBI_PARAM_LIMIT,
        "max-payload-size", "max-payload-size-ext", "complete-profile" };
    char *decoded = NULL;
    int i;

    ogs_assert(discovery_option);
    ogs_assert(name);

    for (i = 0; i < OGS_ARRAY_SIZE(not_for_the_nrf); i++)
        if (!ogs_strcasecmp(name, not_for_the_nrf[i]))
            return;
    decoded = v ? ogs_sbi_url_decode(v) : NULL;
    if (!decoded)
        return;
    if (!discovery_option->other_params)
        discovery_option->other_params = ogs_hash_make();
    ogs_assert(discovery_option->other_params);
    ogs_sbi_header_set(discovery_option->other_params, name, decoded);
    ogs_free(decoded);
}

static void free_strings(OpenAPI_list_t *list);

void ogs_sbi_discovery_option_free_more(
        ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_assert(discovery_option);

    if (discovery_option->supported_features)
        ogs_free(discovery_option->supported_features);
    if (discovery_option->amf_region_id)
        ogs_free(discovery_option->amf_region_id);
    if (discovery_option->amf_set_id)
        ogs_free(discovery_option->amf_set_id);
    if (discovery_option->preferred_tai)
        ogs_sbi_discovery_option_free(discovery_option->preferred_tai);
    if (discovery_option->preferred_locality)
        ogs_free(discovery_option->preferred_locality);
    free_strings(discovery_option->preferred_nf_instances);
    free_strings(discovery_option->preferred_collocated_nf_types);
    cJSON_Delete(discovery_option->preferred_features);
    if (discovery_option->other_params)
        ogs_sbi_http_hash_free(discovery_option->other_params);
    free_strings(discovery_option->returned_nf_instances);
}

static void free_strings(OpenAPI_list_t *list)
{
    OpenAPI_lnode_t *node = NULL;

    if (!list)
        return;
    OpenAPI_list_for_each(list, node)
        ogs_free(node->data);
    OpenAPI_list_free(list);
}

void ogs_sbi_discovery_option_set_preferred_locality(
        ogs_sbi_discovery_option_t *discovery_option, const char *locality)
{
    ogs_assert(discovery_option);
    ogs_assert(locality);

    if (discovery_option->preferred_locality)
        ogs_free(discovery_option->preferred_locality);
    discovery_option->preferred_locality = ogs_strdup(locality);
    ogs_assert(discovery_option->preferred_locality);
}

void ogs_sbi_discovery_option_add_preferred_features(
        ogs_sbi_discovery_option_t *discovery_option,
        OpenAPI_service_name_e service_name, const char *features)
{
    ogs_assert(discovery_option);
    ogs_assert(features);

    if (!discovery_option->preferred_features)
        discovery_option->preferred_features = cJSON_CreateObject();
    ogs_assert(discovery_option->preferred_features);
    cJSON_AddStringToObject(discovery_option->preferred_features,
            OpenAPI_service_name_ToString(service_name), features);
}

/* === What an NF instance must have === */

static bool has_features(ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_service_name_e service_name, const char *features);

/*
 * TS 29.510 V19.8.0 table 6.2.3.2.3.1-1: “This IE may be present only if the
 * service-names attribute is present and if it contains a single service-name.
 * It shall be ignored by the NRF otherwise.”
 */
bool ogs_sbi_discovery_option_features_are_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_assert(nf_instance);
    ogs_assert(discovery_option);

    return !discovery_option->supported_features ||
        discovery_option->num_of_service_names != 1 ||
        has_features(nf_instance, discovery_option->service_names[0],
                discovery_option->supported_features);
}

static bool includes_features(const char *supported, const char *wanted);

static bool has_features(ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_service_name_e service_name, const char *features)
{
    ogs_sbi_nf_service_t *nf_service = NULL;

    ogs_list_for_each(&nf_instance->nf_service_list, nf_service)
        if (nf_service->name == service_name &&
            includes_features(nf_service->supported_features, features))
            return true;
    return false;
}

static int hexadecimal_digit(const char *v, size_t from_the_right);

static bool includes_features(const char *supported, const char *wanted)
{
    size_t i;

    for (i = 0; i < strlen(wanted); i++)
        if (hexadecimal_digit(wanted, i) &
                ~hexadecimal_digit(supported ? supported : "", i))
            return false;
    return true;
}

static int hexadecimal_digit(const char *v, size_t from_the_right)
{
    char digit[2] = "";

    if (from_the_right >= strlen(v))
        return 0;
    digit[0] = v[strlen(v) - 1 - from_the_right];
    return strtol(digit, NULL, 16);
}

bool ogs_sbi_discovery_option_amf_set_is_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option)
{
    const char *region = NULL, *set = NULL;
    ogs_sbi_nf_info_t *nf_info = NULL;

    ogs_assert(nf_instance);
    ogs_assert(discovery_option);

    region = discovery_option->amf_region_id;
    set = discovery_option->amf_set_id;
    if ((!region && !set) || nf_instance->nf_type != OpenAPI_nf_type_AMF)
        return true;

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info)
        if (nf_info->nf_type == OpenAPI_nf_type_AMF &&
            (!region ||
             nf_info->amf.amf_region_id == strtol(region, NULL, 16)) &&
            (!set || nf_info->amf.amf_set_id == strtol(set, NULL, 16)))
            return true;
    return false;
}

/* === What an NF instance should have === */

static bool is_in(const OpenAPI_list_t *list, const char *v);
static bool serves_preferred_tai(ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option);
static bool has_preferred_features(ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option);
static bool is_collocated(
        ogs_sbi_nf_instance_t *nf_instance, const OpenAPI_list_t *nf_types);

bool ogs_sbi_preference_is_present(
        const ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_preference_e preference)
{
    ogs_assert(discovery_option);

    switch (preference) {
    case OGS_SBI_PREFERENCE_NF_INSTANCES:
        return discovery_option->preferred_nf_instances;
    case OGS_SBI_PREFERENCE_TAI:
        return discovery_option->preferred_tai;
    case OGS_SBI_PREFERENCE_FEATURES:
        return discovery_option->preferred_features;
    case OGS_SBI_PREFERENCE_COLLOCATED_NF_TYPES:
        return discovery_option->preferred_collocated_nf_types;
    case OGS_SBI_PREFERENCE_LOCALITY:
        return discovery_option->preferred_locality;
    default:
        return false;
    }
}

bool ogs_sbi_preference_is_matched(ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_preference_e preference)
{
    ogs_assert(nf_instance);
    ogs_assert(discovery_option);

    switch (preference) {
    case OGS_SBI_PREFERENCE_NF_INSTANCES:
        return is_in(discovery_option->preferred_nf_instances, nf_instance->id);
    case OGS_SBI_PREFERENCE_TAI:
        return serves_preferred_tai(nf_instance, discovery_option);
    case OGS_SBI_PREFERENCE_FEATURES:
        return has_preferred_features(nf_instance, discovery_option);
    case OGS_SBI_PREFERENCE_COLLOCATED_NF_TYPES:
        return is_collocated(nf_instance,
                discovery_option->preferred_collocated_nf_types);
    case OGS_SBI_PREFERENCE_LOCALITY:
        return nf_instance->locality && discovery_option->preferred_locality &&
            !strcmp(nf_instance->locality,
                    discovery_option->preferred_locality);
    default:
        return false;
    }
}

static bool is_in(const OpenAPI_list_t *list, const char *v)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(list, node)
        if (v && !ogs_strcasecmp(node->data, v))
            return true;
    return false;
}

static bool serves_preferred_tai(ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option)
{
    return discovery_option->preferred_tai &&
        ogs_sbi_discovery_option_is_matched(nf_instance,
                OpenAPI_nf_type_NRF, discovery_option->preferred_tai);
}

static bool has_preferred_features(ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option)
{
    cJSON *item = NULL;

    cJSON_ArrayForEach(item, discovery_option->preferred_features)
        if (!has_features(nf_instance,
                    ogs_sbi_service_name_id_from_string(item->string),
                    item->valuestring))
            return false;
    return discovery_option->preferred_features != NULL;
}

static bool is_collocated(
        ogs_sbi_nf_instance_t *nf_instance, const OpenAPI_list_t *nf_types)
{
    ogs_collocated_nf_instance_t *collocated = NULL;
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(nf_types, node) {
        OpenAPI_collocated_nf_type_e nf_type =
            OpenAPI_collocated_nf_type_FromString(node->data);

        ogs_list_for_each(&nf_instance->collocated_nf_list, collocated)
            if (nf_type && collocated->nf_type == nf_type)
                break;
        if (!collocated)
            return false;
    }
    return nf_types != NULL;
}

/* === Selection by priority and capacity === */

static bool is_better(
        const ogs_sbi_candidate_t *a, const ogs_sbi_candidate_t *b)
{
    if (a->priority != b->priority)
        return a->priority < b->priority;
    return a->info_priority < b->info_priority;
}

/*
 * TS 29.510 V19.8.0 clause 6.2.6.2.3: “The priority and capacity attributes
 * shall be used for NF selection in the same way that priority and weight are
 * used for server selection as defined in IETF RFC 2782 [23].”
 */
void *ogs_sbi_candidate_select(
        const ogs_sbi_candidate_t *candidates, int num, uint32_t random)
{
    const ogs_sbi_candidate_t *best = NULL;
    uint64_t sum = 0, target, running = 0;
    int i, num_of_zero = 0, zero;

    for (i = 0; i < num; i++)
        if (!best || is_better(&candidates[i], best))
            best = &candidates[i];
    if (!best)
        return NULL;

    for (i = 0; i < num; i++) {
        if (is_better(best, &candidates[i]))
            continue;
        sum += candidates[i].capacity;
        if (!candidates[i].capacity)
            num_of_zero++;
    }

    target = random % (sum + 1);
    if (target == 0 && num_of_zero) {
        zero = (random / (sum + 1)) % num_of_zero;
        for (i = 0; i < num; i++)
            if (!is_better(best, &candidates[i]) &&
                !candidates[i].capacity && zero-- == 0)
                return candidates[i].item;
    }
    for (i = 0; i < num; i++) {
        if (is_better(best, &candidates[i]) || !candidates[i].capacity)
            continue;
        running += candidates[i].capacity;
        if (running >= target)
            return candidates[i].item;
    }
    ogs_assert_if_reached();
    return NULL;
}

static int info_priority(ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option, int priority);

/*
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “Priority in the nfServiceList has
 * precedence over the priority in this attribute (NOTE 4). Priority in xxxInfo
 * parameter shall only be used to determine the relative priority among NF
 * instances with the same priority at NFProfile/NFService.”
 */
void ogs_sbi_candidate_from_nf_instance(ogs_sbi_candidate_t *candidate,
        ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_sbi_nf_service_t *nf_service = NULL;
    int i, num = discovery_option ? discovery_option->num_of_service_names : 0;
    bool found = false;

    ogs_assert(candidate);
    ogs_assert(nf_instance);

    candidate->item = nf_instance;
    candidate->priority = nf_instance->priority;
    candidate->capacity = nf_instance->capacity;

    ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
        for (i = 0; i < num; i++)
            if (discovery_option->service_names[i] == nf_service->name)
                break;
        if (i == num)
            continue;
        if (!found || nf_service->priority < candidate->priority) {
            candidate->priority = nf_service->priority;
            candidate->capacity = nf_service->capacity;
        } else if (nf_service->priority == candidate->priority)
            candidate->capacity += nf_service->capacity;
        found = true;
    }

    candidate->info_priority = discovery_option ? info_priority(
            nf_instance, discovery_option, candidate->priority) :
        candidate->priority;
}

/*
 * The best one of the xxxInfo that match the query. TS 29.510 V19.8.0 clause
 * 6.1.6.2.12: “Absence of this attribute equals to having the same smfInfo
 * priority as the priority defined at NFProfile/NFService level. (NOTE 2)”
 */
static int info_priority(ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option, int priority)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    bool found = false;
    int best = priority;

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        int value = priority;

        if (nf_info->nf_type == OpenAPI_nf_type_SMF) {
            if (!ogs_sbi_smf_info_is_matched(&nf_info->smf, discovery_option))
                continue;
            if (nf_info->smf.is_priority)
                value = nf_info->smf.priority;
        } else if (nf_info->nf_type == OpenAPI_nf_type_MB_UPF) {
            if (!ogs_sbi_mb_upf_info_is_matched(
                        nf_info->mb_upf.info, discovery_option))
                continue;
            if (nf_info->mb_upf.info->is_priority)
                value = nf_info->mb_upf.info->priority;
        }
        if (!found || value < best)
            best = value;
        found = true;
    }
    return best;
}

/*
 * [Implementation-defined] Jaime (UPV): when they cannot all be fulfilled, the
 * order of the preferences is the one of ogs_sbi_preference_e.
 */
int ogs_sbi_candidate_prefer(ogs_sbi_candidate_t *candidates, int num,
        const ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_preference_e last)
{
    ogs_sbi_preference_e preference;

    ogs_assert(discovery_option);

    for (preference = 0; preference <= last; preference++) {
        int i, matched = 0;

        if (!ogs_sbi_preference_is_present(discovery_option, preference))
            continue;
        for (i = 0; i < num; i++) {
            if (ogs_sbi_preference_is_matched(candidates[i].item,
                        discovery_option, preference)) {
                ogs_sbi_candidate_t candidate = candidates[i];

                candidates[i] = candidates[matched];
                candidates[matched++] = candidate;
            }
        }
        if (matched)
            num = matched;
    }
    return num;
}

ogs_sbi_nf_service_t *ogs_sbi_nf_service_select(
        ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_service_name_e service_name, const char *version)
{
    ogs_sbi_candidate_t *candidates = NULL;
    ogs_sbi_nf_service_t *nf_service = NULL;
    int i, num = 0;

    ogs_assert(nf_instance);
    ogs_assert(service_name);

    i = ogs_list_count(&nf_instance->nf_service_list);
    if (!i)
        return NULL;
    candidates = ogs_calloc(i, sizeof(*candidates));
    ogs_assert(candidates);

    ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
        if (nf_service->name != service_name || !nf_service->client)
            continue;
        for (i = 0; version && i < nf_service->num_of_version; i++)
            if (!strcmp(nf_service->version[i].in_uri, version))
                break;
        if (version && i == nf_service->num_of_version)
            continue;
        candidates[num].item = nf_service;
        candidates[num].priority = nf_service->priority;
        candidates[num].capacity = nf_service->capacity;
        num++;
    }

    /*
     * [Implementation-defined] Jaime (UPV): the requests for what the NF
     * instance has already go to the same service instance as the one that
     * created it, so the random number is one for each NF instance.
     */
    nf_service = ogs_sbi_candidate_select(candidates, num, nf_instance->lot);
    ogs_free(candidates);
    return nf_service;
}
