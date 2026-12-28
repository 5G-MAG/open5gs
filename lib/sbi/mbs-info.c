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

#include <regex.h>

#include "ogs-sbi.h"

/* === MB-SMF ======================================================================================================= */

static bool snssai_list_is_matched(OpenAPI_list_t *list, bool is_map, const ogs_sbi_discovery_option_t *option,
        bool (*dnn_is_supported)(const void *item, const char *dnn), const OpenAPI_ext_snssai_t *(*snssai)(const void *item));
static const OpenAPI_ext_snssai_t *mb_smf_item_snssai(const void *item);
static bool mb_smf_item_has_dnn(const void *item, const char *dnn);
static const OpenAPI_ext_snssai_t *mb_upf_item_snssai(const void *item);
static bool mb_upf_item_has_dnn(const void *item, const char *dnn);
static bool mb_smf_supports_session(const OpenAPI_mb_smf_info_t *info, const OpenAPI_mbs_session_id_t *id,
        const ogs_sbi_discovery_option_t *option, const OpenAPI_tai_t *tai);
static bool area_is_served(OpenAPI_list_t *tai_list, OpenAPI_list_t *tai_range_list, const OpenAPI_tai_t *tai);
static OpenAPI_tai_t *option_tai(const ogs_sbi_discovery_option_t *option);

bool ogs_sbi_mb_smf_info_is_matched(
        const OpenAPI_mb_smf_info_t *info, const ogs_sbi_discovery_option_t *discovery_option)
{
    const ogs_sbi_discovery_option_t *option = discovery_option;
    OpenAPI_tai_t *tai = NULL;
    OpenAPI_lnode_t *node = NULL;
    bool matched = false;

    ogs_assert(info);
    ogs_assert(option);

    if (!snssai_list_is_matched(info->s_nssai_info_list, true, option, mb_smf_item_has_dnn, mb_smf_item_snssai))
        return false;

    OpenAPI_list_for_each(option->tai_list, node)
        if (!area_is_served(info->tai_list, info->tai_range_list, node->data))
            return false;

    tai = option_tai(option);
    if (option->mbs_session_id_list && option->mbs_session_id_list->count) {
        /* TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “for each mbs-session-id in the list, the NRF shall determine whether
         * an MB-SMF supporting the mbs-session-id and complying with the other query parameters (if any) exists.”
         * (mbs-session-id-list) */
        OpenAPI_list_for_each(option->mbs_session_id_list, node) {
            if (mb_smf_supports_session(info, node->data, option, tai)) {
                matched = true;
                break;
            }
        }
    } else {
        matched = !tai || area_is_served(info->tai_list, info->tai_range_list, tai);
    }
    if (tai)
        OpenAPI_tai_free(tai);

    return matched;
}

static bool tmgi_is_in_range(const OpenAPI_tmgi_range_t *range, const OpenAPI_mbs_session_id_t *id);
static bool nid_is_equal(const char *a, const char *b);
static bool plmn_id_is_equal(const OpenAPI_plmn_id_t *a, const OpenAPI_plmn_id_t *b);

static bool mb_smf_supports_session(const OpenAPI_mb_smf_info_t *info, const OpenAPI_mbs_session_id_t *id,
        const ogs_sbi_discovery_option_t *option, const OpenAPI_tai_t *tai)
{
    OpenAPI_lnode_t *node = NULL, *area_node = NULL;

    if (!id)
        return false;

    /* "the mbs-session-id contains a TMGI that is part of a TMGI range" and "the TAI indicated in the tai query parameter
     * can be served by the MB-SMF". An Area Session ID is only looked for in the MBS sessions currently served. */
    if (!option->area_session_id_presence && id->tmgi &&
            (!tai || area_is_served(info->tai_list, info->tai_range_list, tai))) {
        OpenAPI_list_for_each(info->tmgi_range_list, node) {
            OpenAPI_map_t *pair = node->data;

            if (pair && pair->value && tmgi_is_in_range(pair->value, id))
                return true;
        }
    }

    OpenAPI_list_for_each(info->mbs_session_list, node) {
        OpenAPI_map_t *pair = node->data;
        OpenAPI_mbs_session_t *session = pair ? pair->value : NULL;

        if (!session || !session->mbs_session_id || !ogs_sbi_mbs_session_id_is_equal(session->mbs_session_id, id))
            continue;
        if (!session->mbs_area_sessions || !session->mbs_area_sessions->count) {
            /* no MBS service area registered: the TAI is not looked at (TS 23.247 V19.3.0 clause 7.2.4.2.1) */
            if (!option->area_session_id_presence)
                return true;
            continue;
        }
        OpenAPI_list_for_each(session->mbs_area_sessions, area_node) {
            OpenAPI_map_t *area_pair = area_node->data;
            OpenAPI_mbs_service_area_info_t *area = area_pair ? area_pair->value : NULL;

            if (!area)
                continue;
            if (option->area_session_id_presence && area->area_session_id != option->area_session_id)
                continue;
            if (!tai || ogs_sbi_mbs_service_area_has_tai(area->mbs_service_area, tai))
                return true;
        }
    }

    return false;
}

static bool tmgi_is_in_range(const OpenAPI_tmgi_range_t *range, const OpenAPI_mbs_session_id_t *id)
{
    unsigned long value;

    if (!range->mbs_service_id_start || !range->mbs_service_id_end || !id->tmgi->mbs_service_id ||
            !plmn_id_is_equal(range->plmn_id, id->tmgi->plmn_id) || !nid_is_equal(range->nid, id->nid))
        return false;

    value = strtoul(id->tmgi->mbs_service_id, NULL, 16);
    return value >= strtoul(range->mbs_service_id_start, NULL, 16) &&
        value <= strtoul(range->mbs_service_id_end, NULL, 16);
}

/* === MB-UPF ======================================================================================================= */

static bool pfcp_features_are_supported(const char *supported, const char *required);

bool ogs_sbi_mb_upf_info_is_matched(
        const OpenAPI_mb_upf_info_t *info, const ogs_sbi_discovery_option_t *discovery_option)
{
    const ogs_sbi_discovery_option_t *option = discovery_option;
    OpenAPI_tai_t *tai = NULL;
    OpenAPI_lnode_t *node = NULL;
    bool matched = true;

    ogs_assert(info);
    ogs_assert(option);

    if (!snssai_list_is_matched(info->s_nssai_mb_upf_info_list, false, option, mb_upf_item_has_dnn,
                mb_upf_item_snssai))
        return false;

    /* mbSmfServingArea: "If not provided, the MB-UPF can serve any MB-SMF service area." */
    if (option->mbsmf_serving_area && info->mb_smf_serving_area && info->mb_smf_serving_area->count) {
        matched = false;
        OpenAPI_list_for_each(info->mb_smf_serving_area, node)
            if (node->data && strcmp(node->data, option->mbsmf_serving_area) == 0)
                matched = true;
        if (!matched)
            return false;
    }

    if (option->required_pfcp_features &&
            !pfcp_features_are_supported(info->supported_pfcp_features, option->required_pfcp_features))
        return false;

    OpenAPI_list_for_each(option->tai_list, node)
        if (!area_is_served(info->tai_list, info->tai_range_list, node->data))
            return false;

    tai = option_tai(option);
    if (tai) {
        matched = area_is_served(info->tai_list, info->tai_range_list, tai);
        OpenAPI_tai_free(tai);
    }

    return matched;
}

/* Both are the octets of the UP Function Features IE, two hexadecimal digits each */
static bool pfcp_features_are_supported(const char *supported, const char *required)
{
    size_t i, supported_len = supported ? strlen(supported) : 0;

    for (i = 0; required[i]; i++) {
        char need[2] = { required[i], '\0' }, have[2] = { i < supported_len ? supported[i] : '0', '\0' };
        unsigned long bits = strtoul(need, NULL, 16);

        if ((strtoul(have, NULL, 16) & bits) != bits)
            return false;
    }
    return true;
}

/* === Entries of an NF instance ==================================================================================== */

ogs_sbi_mb_smf_info_t *ogs_sbi_mb_smf_info_add(
        ogs_sbi_nf_instance_t *nf_instance, const char *key, const OpenAPI_mb_smf_info_t *info)
{
    ogs_sbi_nf_info_t *nf_info = NULL;

    ogs_assert(nf_instance);
    ogs_assert(key);
    ogs_assert(info);

    nf_info = ogs_sbi_nf_info_add(&nf_instance->nf_info_list, OpenAPI_nf_type_MB_SMF);
    if (!nf_info)
        return NULL;
    nf_info->mb_smf.key = ogs_strdup(key);
    ogs_assert(nf_info->mb_smf.key);
    nf_info->mb_smf.info = OpenAPI_mb_smf_info_copy(NULL, (OpenAPI_mb_smf_info_t *)info);
    ogs_assert(nf_info->mb_smf.info);
    return &nf_info->mb_smf;
}

ogs_sbi_mb_upf_info_t *ogs_sbi_mb_upf_info_add(
        ogs_sbi_nf_instance_t *nf_instance, const char *key, const OpenAPI_mb_upf_info_t *info)
{
    ogs_sbi_nf_info_t *nf_info = NULL;

    ogs_assert(nf_instance);
    ogs_assert(key);
    ogs_assert(info);

    nf_info = ogs_sbi_nf_info_add(&nf_instance->nf_info_list, OpenAPI_nf_type_MB_UPF);
    if (!nf_info)
        return NULL;
    nf_info->mb_upf.key = ogs_strdup(key);
    ogs_assert(nf_info->mb_upf.key);
    nf_info->mb_upf.info = OpenAPI_mb_upf_info_copy(NULL, (OpenAPI_mb_upf_info_t *)info);
    ogs_assert(nf_info->mb_upf.info);
    return &nf_info->mb_upf;
}

void ogs_sbi_mbs_info_to_nf_profile(ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_profile_t *NFProfile)
{
    ogs_sbi_nf_info_t *nf_info = NULL;

    ogs_assert(nf_instance);
    ogs_assert(NFProfile);

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type == OpenAPI_nf_type_MB_SMF) {
            if (!NFProfile->mb_smf_info_list)
                NFProfile->mb_smf_info_list = OpenAPI_list_create();
            ogs_assert(NFProfile->mb_smf_info_list);
            OpenAPI_list_add(NFProfile->mb_smf_info_list, OpenAPI_map_create(
                    ogs_strdup(nf_info->mb_smf.key), OpenAPI_mb_smf_info_copy(NULL, nf_info->mb_smf.info)));
        } else if (nf_info->nf_type == OpenAPI_nf_type_MB_UPF) {
            if (!NFProfile->mb_upf_info_list)
                NFProfile->mb_upf_info_list = OpenAPI_list_create();
            ogs_assert(NFProfile->mb_upf_info_list);
            OpenAPI_list_add(NFProfile->mb_upf_info_list, OpenAPI_map_create(
                    ogs_strdup(nf_info->mb_upf.key), OpenAPI_mb_upf_info_copy(NULL, nf_info->mb_upf.info)));
        }
    }
}

bool ogs_sbi_mbs_info_from_nf_profile(ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_profile_t *NFProfile)
{
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(nf_instance);
    ogs_assert(NFProfile);

    if (NFProfile->nf_type == OpenAPI_nf_type_MB_SMF) {
        OpenAPI_list_for_each(NFProfile->mb_smf_info_list, node) {
            OpenAPI_map_t *pair = node->data;

            if (pair && pair->key && pair->value &&
                    !ogs_sbi_mb_smf_info_add(nf_instance, pair->key, pair->value))
                return false;
        }
    } else if (NFProfile->nf_type == OpenAPI_nf_type_MB_UPF) {
        OpenAPI_list_for_each(NFProfile->mb_upf_info_list, node) {
            OpenAPI_map_t *pair = node->data;

            if (pair && pair->key && pair->value &&
                    !ogs_sbi_mb_upf_info_add(nf_instance, pair->key, pair->value))
                return false;
        }
    }
    return true;
}

void ogs_sbi_mbs_info_free_nf_profile(OpenAPI_nf_profile_t *NFProfile)
{
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(NFProfile);

    OpenAPI_list_for_each(NFProfile->mb_smf_info_list, node) {
        OpenAPI_map_t *pair = node->data;

        ogs_free(pair->key);
        OpenAPI_mb_smf_info_free(pair->value);
        OpenAPI_map_free(pair);
    }
    OpenAPI_list_free(NFProfile->mb_smf_info_list);
    OpenAPI_list_for_each(NFProfile->mb_upf_info_list, node) {
        OpenAPI_map_t *pair = node->data;

        ogs_free(pair->key);
        OpenAPI_mb_upf_info_free(pair->value);
        OpenAPI_map_free(pair);
    }
    OpenAPI_list_free(NFProfile->mb_upf_info_list);
}

bool ogs_sbi_discovery_option_mbs_info_is_matched(
        ogs_sbi_nf_instance_t *nf_instance, const ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    bool has_info = false;

    ogs_assert(nf_instance);
    ogs_assert(discovery_option);

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type == OpenAPI_nf_type_MB_SMF) {
            if (ogs_sbi_mb_smf_info_is_matched(nf_info->mb_smf.info, discovery_option))
                return true;
        } else if (nf_info->nf_type == OpenAPI_nf_type_MB_UPF) {
            if (ogs_sbi_mb_upf_info_is_matched(nf_info->mb_upf.info, discovery_option))
                return true;
        } else
            continue;
        has_info = true;
    }

    /* A profile without the information restricts nothing, but it does not say that an MBS session is supported */
    return !has_info && !discovery_option->mbs_session_id_list && !discovery_option->required_pfcp_features;
}

bool ogs_sbi_discovery_option_amf_tais_are_matched(
        ogs_sbi_nf_instance_t *nf_instance, const ogs_sbi_discovery_option_t *discovery_option)
{
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(nf_instance);
    ogs_assert(discovery_option);

    if (discovery_option->tai_presence && !ogs_sbi_amf_serves_tai(nf_instance, &discovery_option->tai))
        return false;

    /* TS 29.510 V19.8.0 clause 6.2.3.2.3.1: “The NRF shall return NFs which support all the TAIs in the list.”
     * (tai-list) */
    OpenAPI_list_for_each(discovery_option->tai_list, node) {
        OpenAPI_tai_t *Tai = node->data;
        ogs_5gs_tai_t tai;

        if (!Tai || !Tai->plmn_id || !Tai->tac)
            return false;
        memset(&tai, 0, sizeof(tai));
        ogs_sbi_parse_plmn_id(&tai.plmn_id, Tai->plmn_id);
        tai.tac = ogs_uint24_from_string_hexadecimal(Tai->tac);
        if (!ogs_sbi_amf_serves_tai(nf_instance, &tai))
            return false;
    }
    return true;
}

bool ogs_sbi_amf_serves_tai(ogs_sbi_nf_instance_t *nf_instance, const ogs_5gs_tai_t *tai)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    bool has_info = false;
    int i, j;

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        ogs_sbi_amf_info_t *amf_info = &nf_info->amf;

        if (nf_info->nf_type != OpenAPI_nf_type_AMF)
            continue;
        has_info = true;
        if (!amf_info->num_of_nr_tai && !amf_info->num_of_nr_tai_range)
            return true;
        for (i = 0; i < amf_info->num_of_nr_tai; i++)
            if (memcmp(&tai->plmn_id, &amf_info->nr_tai[i].plmn_id, OGS_PLMN_ID_LEN) == 0 &&
                    tai->tac.v == amf_info->nr_tai[i].tac.v)
                return true;
        for (i = 0; i < amf_info->num_of_nr_tai_range; i++) {
            if (memcmp(&tai->plmn_id, &amf_info->nr_tai_range[i].plmn_id, OGS_PLMN_ID_LEN) != 0)
                continue;
            for (j = 0; j < amf_info->nr_tai_range[i].num_of_tac_range; j++)
                if (tai->tac.v >= amf_info->nr_tai_range[i].start[j].v &&
                        tai->tac.v <= amf_info->nr_tai_range[i].end[j].v)
                    return true;
        }
    }
    return !has_info;
}

/* === MBS session ID and MBS service area ========================================================================== */

static bool ssm_is_equal(OpenAPI_ssm_t *a, OpenAPI_ssm_t *b);
static bool tac_is_equal(const char *a, const char *b);

bool ogs_sbi_mbs_session_id_is_equal(const OpenAPI_mbs_session_id_t *a, const OpenAPI_mbs_session_id_t *b)
{
    ogs_assert(a);
    ogs_assert(b);

    if (a->tmgi && b->tmgi && a->tmgi->mbs_service_id && b->tmgi->mbs_service_id &&
            ogs_strcasecmp(a->tmgi->mbs_service_id, b->tmgi->mbs_service_id) == 0 &&
            plmn_id_is_equal(a->tmgi->plmn_id, b->tmgi->plmn_id) && nid_is_equal(a->nid, b->nid))
        return true;

    return a->ssm && b->ssm && ssm_is_equal(a->ssm, b->ssm);
}

static bool ssm_is_equal(OpenAPI_ssm_t *a, OpenAPI_ssm_t *b)
{
    ogs_ssm_t ssm_a, ssm_b;

    if (!a->source_ip_addr || !a->dest_ip_addr || !b->source_ip_addr || !b->dest_ip_addr)
        return false;
    return ogs_sbi_parse_ssm(&ssm_a, a) && ogs_sbi_parse_ssm(&ssm_b, b) && memcmp(&ssm_a, &ssm_b, sizeof(ssm_a)) == 0;
}

bool ogs_sbi_mbs_service_area_has_tai(const OpenAPI_mbs_service_area_t *area, const OpenAPI_tai_t *tai)
{
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(tai);

    if (!area)
        return false;
    if (area->tai_list && area->tai_list->count && area_is_served(area->tai_list, NULL, tai))
        return true;
    OpenAPI_list_for_each(area->ncgi_list, node) {
        OpenAPI_ncgi_tai_t *cells = node->data;

        if (cells && cells->tai && tac_is_equal(cells->tai->tac, tai->tac) &&
                plmn_id_is_equal(cells->tai->plmn_id, tai->plmn_id) && nid_is_equal(cells->tai->nid, tai->nid))
            return true;
    }
    return false;
}

/* === Query parameters ============================================================================================= */

void ogs_sbi_discovery_option_add_mbs_session_id(
        ogs_sbi_discovery_option_t *discovery_option, const OpenAPI_mbs_session_id_t *mbs_session_id)
{
    ogs_assert(discovery_option);
    ogs_assert(mbs_session_id);

    if (!discovery_option->mbs_session_id_list)
        discovery_option->mbs_session_id_list = OpenAPI_list_create();
    ogs_assert(discovery_option->mbs_session_id_list);
    OpenAPI_list_add(discovery_option->mbs_session_id_list,
            OpenAPI_mbs_session_id_copy(NULL, (OpenAPI_mbs_session_id_t *)mbs_session_id));
}

void ogs_sbi_discovery_option_set_area_session_id(
        ogs_sbi_discovery_option_t *discovery_option, int area_session_id)
{
    ogs_assert(discovery_option);

    discovery_option->area_session_id_presence = true;
    discovery_option->area_session_id = area_session_id;
}

void ogs_sbi_discovery_option_add_tai(
        ogs_sbi_discovery_option_t *discovery_option, const OpenAPI_tai_t *tai)
{
    ogs_assert(discovery_option);
    ogs_assert(tai);

    if (!discovery_option->tai_list)
        discovery_option->tai_list = OpenAPI_list_create();
    ogs_assert(discovery_option->tai_list);
    OpenAPI_list_add(discovery_option->tai_list, OpenAPI_tai_copy(NULL, (OpenAPI_tai_t *)tai));
}

static char *build_json_array(OpenAPI_list_t *list, cJSON *(*convert)(void *item));
static cJSON *convert_mbs_session_id(void *item);
static cJSON *convert_tai(void *item);

void ogs_sbi_discovery_option_set_mbs_params(
        const ogs_sbi_discovery_option_t *discovery_option, ogs_hash_t *hash, const char *prefix)
{
    ogs_assert(discovery_option);
    ogs_assert(hash);

    if (discovery_option->mbs_session_id_list)
        ogs_sbi_discovery_option_set_param(hash, prefix, OGS_SBI_PARAM_MBS_SESSION_ID_LIST,
                build_json_array(discovery_option->mbs_session_id_list, convert_mbs_session_id));
    if (discovery_option->area_session_id_presence)
        ogs_sbi_discovery_option_set_param(hash, prefix, OGS_SBI_PARAM_AREA_SESSION_ID,
                ogs_msprintf("%d", discovery_option->area_session_id));
    if (discovery_option->tai_list)
        ogs_sbi_discovery_option_set_param(hash, prefix, OGS_SBI_PARAM_TAI_LIST,
                build_json_array(discovery_option->tai_list, convert_tai));
    if (discovery_option->mbsmf_serving_area)
        ogs_sbi_discovery_option_set_param(hash, prefix, OGS_SBI_PARAM_MBSMF_SERVING_AREA,
                ogs_strdup(discovery_option->mbsmf_serving_area));
    if (discovery_option->required_pfcp_features)
        ogs_sbi_discovery_option_set_param(hash, prefix, OGS_SBI_PARAM_REQUIRED_PFCP_FEATURES,
                ogs_strdup(discovery_option->required_pfcp_features));
}

static char *build_json_array(OpenAPI_list_t *list, cJSON *(*convert)(void *item))
{
    cJSON *array = cJSON_CreateArray();
    OpenAPI_lnode_t *node = NULL;
    char *v = NULL;

    ogs_assert(array);
    OpenAPI_list_for_each(list, node)
        cJSON_AddItemToArray(array, convert(node->data));
    v = cJSON_PrintUnformatted(array);
    cJSON_Delete(array);
    return v;
}

static cJSON *convert_mbs_session_id(void *item)
{
    return OpenAPI_mbs_session_id_convertToJSON(item);
}

static cJSON *convert_tai(void *item)
{
    return OpenAPI_tai_convertToJSON(item);
}

/* The value of an HTTP header is encoded here, that of a query parameter by the client. Takes \p v. */
void ogs_sbi_discovery_option_set_param(ogs_hash_t *hash, const char *prefix, const char *name, char *v)
{
    char *key = ogs_msprintf("%s%s", prefix ? prefix : "", name);

    ogs_assert(key);
    ogs_assert(v);
    if (prefix) {
        char *encoded = ogs_sbi_url_encode(v);

        ogs_assert(encoded);
        ogs_free(v);
        v = encoded;
    }
    ogs_sbi_header_set(hash, key, v);
    ogs_free(key);
    ogs_free(v);
}

static OpenAPI_list_t *parse_json_array(const char *v, void *(*parse)(cJSON *item), void (*release)(void *item));
static void *parse_mbs_session_id(cJSON *item);
static void free_mbs_session_id(void *item);
static void *parse_tai(cJSON *item);
static void free_tai(void *item);
static bool parse_area_session_id(ogs_sbi_discovery_option_t *discovery_option, const char *v);

bool ogs_sbi_discovery_option_parse_mbs_param(
        ogs_sbi_discovery_option_t *discovery_option, const char *name, char *v, bool *is_valid)
{
    ogs_assert(discovery_option);
    ogs_assert(name);
    ogs_assert(is_valid);

    *is_valid = v != NULL;
    if (ogs_strcasecmp(name, OGS_SBI_PARAM_MBS_SESSION_ID_LIST) == 0) {
        if (v && !discovery_option->mbs_session_id_list)
            discovery_option->mbs_session_id_list = parse_json_array(v, parse_mbs_session_id, free_mbs_session_id);
        *is_valid = discovery_option->mbs_session_id_list != NULL;
    } else if (ogs_strcasecmp(name, OGS_SBI_PARAM_AREA_SESSION_ID) == 0) {
        *is_valid = v && parse_area_session_id(discovery_option, v);
    } else if (ogs_strcasecmp(name, OGS_SBI_PARAM_TAI_LIST) == 0) {
        if (v && !discovery_option->tai_list)
            discovery_option->tai_list = parse_json_array(v, parse_tai, free_tai);
        *is_valid = discovery_option->tai_list != NULL;
    } else if (ogs_strcasecmp(name, OGS_SBI_PARAM_MBSMF_SERVING_AREA) == 0) {
        if (v && !discovery_option->mbsmf_serving_area)
            discovery_option->mbsmf_serving_area = ogs_sbi_url_decode(v);
    } else if (ogs_strcasecmp(name, OGS_SBI_PARAM_REQUIRED_PFCP_FEATURES) == 0) {
        *is_valid = v && *v && strspn(v, "0123456789abcdefABCDEF") == strlen(v);
        if (*is_valid && !discovery_option->required_pfcp_features)
            discovery_option->required_pfcp_features = ogs_strdup(v);
    } else
        return false;

    return true;
}

/* The items of the JSON array \p v, each through \p parse. NULL when it is not an array of 1..N of them. */
static OpenAPI_list_t *parse_json_array(const char *v, void *(*parse)(cJSON *item), void (*release)(void *item))
{
    char *decoded = ogs_sbi_url_decode((char *)v);
    cJSON *array = decoded ? cJSON_Parse(decoded) : NULL, *item = NULL;
    OpenAPI_list_t *list = NULL;
    OpenAPI_lnode_t *node = NULL;
    bool ok = cJSON_IsArray(array) && cJSON_GetArraySize(array) > 0;

    if (ok) {
        list = OpenAPI_list_create();
        ogs_assert(list);
        cJSON_ArrayForEach(item, array) {
            void *data = cJSON_IsObject(item) ? parse(item) : NULL;

            if (!data) {
                ok = false;
                break;
            }
            OpenAPI_list_add(list, data);
        }
    }
    if (decoded)
        ogs_free(decoded);
    if (array)
        cJSON_Delete(array);
    if (!ok && list) {
        OpenAPI_list_for_each(list, node)
            release(node->data);
        OpenAPI_list_free(list);
        list = NULL;
    }
    return list;
}

static void *parse_mbs_session_id(cJSON *item)
{
    OpenAPI_mbs_session_id_t *id = OpenAPI_mbs_session_id_parseFromJSON(item);

    /* TS 29.571 V19.8.0 clause 5.9.4.1: "At least one of the tmgi IE and ssm IE shall be present." */
    if (id && !id->tmgi && !id->ssm) {
        OpenAPI_mbs_session_id_free(id);
        return NULL;
    }
    return id;
}

static void free_mbs_session_id(void *item)
{
    OpenAPI_mbs_session_id_free(item);
}

static void *parse_tai(cJSON *item)
{
    return OpenAPI_tai_parseFromJSON(item);
}

static void free_tai(void *item)
{
    OpenAPI_tai_free(item);
}

static bool parse_area_session_id(ogs_sbi_discovery_option_t *discovery_option, const char *v)
{
    char *end = NULL;
    long value;

    value = strtol(v, &end, 10);
    if (end == v || *end != '\0' || value < 0 || value > 65535)
        return false;
    ogs_sbi_discovery_option_set_area_session_id(discovery_option, (int)value);
    return true;
}

void ogs_sbi_discovery_option_free_mbs(ogs_sbi_discovery_option_t *discovery_option)
{
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(discovery_option);

    if (discovery_option->mbs_session_id_list) {
        OpenAPI_list_for_each(discovery_option->mbs_session_id_list, node)
            OpenAPI_mbs_session_id_free(node->data);
        OpenAPI_list_free(discovery_option->mbs_session_id_list);
    }
    if (discovery_option->tai_list) {
        OpenAPI_list_for_each(discovery_option->tai_list, node)
            OpenAPI_tai_free(node->data);
        OpenAPI_list_free(discovery_option->tai_list);
    }
    if (discovery_option->mbsmf_serving_area)
        ogs_free(discovery_option->mbsmf_serving_area);
    if (discovery_option->required_pfcp_features)
        ogs_free(discovery_option->required_pfcp_features);
}

/* === S-NSSAI, DNN and TAI ========================================================================================= */

static bool dnn_is_equal(const char *supported, const char *dnn);
static bool snssai_is_supported(const OpenAPI_ext_snssai_t *supported, const ogs_s_nssai_t *s_nssai);

/* Whether an entry of the list has one of the S-NSSAIs and the DNN of the query. A list that is absent restricts nothing. */
static bool snssai_list_is_matched(OpenAPI_list_t *list, bool is_map, const ogs_sbi_discovery_option_t *option,
        bool (*dnn_is_supported)(const void *item, const char *dnn), const OpenAPI_ext_snssai_t *(*snssai)(const void *item))
{
    OpenAPI_lnode_t *node = NULL;
    int i;

    if (!list || !list->count || (!option->num_of_snssais && !option->dnn))
        return true;

    OpenAPI_list_for_each(list, node) {
        const void *item = is_map ? (node->data ? ((OpenAPI_map_t *)node->data)->value : NULL) : node->data;
        bool slice = option->num_of_snssais == 0;

        if (!item)
            continue;
        for (i = 0; i < option->num_of_snssais && !slice; i++)
            slice = snssai_is_supported(snssai(item), &option->snssais[i]);
        if (slice && (!option->dnn || dnn_is_supported(item, option->dnn)))
            return true;
    }
    return false;
}

static const OpenAPI_ext_snssai_t *mb_smf_item_snssai(const void *item)
{
    return ((const OpenAPI_snssai_mb_smf_info_item_t *)item)->s_nssai;
}

static bool mb_smf_item_has_dnn(const void *item, const char *dnn)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(((const OpenAPI_snssai_mb_smf_info_item_t *)item)->dnn_info_list, node) {
        OpenAPI_dnn_mb_smf_info_item_t *entry = node->data;

        if (entry && entry->dnn && dnn_is_equal(entry->dnn, dnn))
            return true;
    }
    return false;
}

static const OpenAPI_ext_snssai_t *mb_upf_item_snssai(const void *item)
{
    return ((const OpenAPI_snssai_upf_info_item_t *)item)->s_nssai;
}

static bool mb_upf_item_has_dnn(const void *item, const char *dnn)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(((const OpenAPI_snssai_upf_info_item_t *)item)->dnn_upf_info_list, node) {
        OpenAPI_dnn_upf_info_item_t *entry = node->data;

        if (entry && entry->dnn && dnn_is_equal(entry->dnn, dnn))
            return true;
    }
    return false;
}

static bool snssai_is_supported(const OpenAPI_ext_snssai_t *supported, const ogs_s_nssai_t *s_nssai)
{
    OpenAPI_lnode_t *node = NULL;
    uint32_t sd = s_nssai->sd.v;

    if (!supported || supported->sst != s_nssai->sst)
        return false;
    /* sdRanges and wildcardSd of the ExtSnssai (TS 29.571 V19.8.0 clause 5.4.4.66) */
    if (supported->is_wildcard_sd && supported->wildcard_sd)
        return true;
    if (supported->sd_ranges && supported->sd_ranges->count) {
        OpenAPI_list_for_each(supported->sd_ranges, node) {
            OpenAPI_sd_range_t *range = node->data;

            if (range && range->start && range->end && sd >= strtoul(range->start, NULL, 16) &&
                    sd <= strtoul(range->end, NULL, 16))
                return true;
        }
        if (!supported->sd)
            return false;
    }
    return ogs_s_nssai_sd_from_string(supported->sd).v == sd;
}

/* The length of the Network Identifier of a DNN: what is before the Operator Identifier (TS 23.003 clause 9.1) */
static size_t dnn_network_identifier_len(const char *dnn)
{
    size_t len = strlen(dnn);
    const char *mnc = NULL, *next = dnn;

    while ((next = strcasestr(next, ".mnc")) != NULL)
        mnc = next++;
    if (len > 5 && ogs_strcasecmp(dnn + len - 5, ".gprs") == 0 && mnc)
        return mnc - dnn;
    return len;
}

/* The supported DNN or the wildcard DNN, with the Operator Identifier in both or in one of them only */
static bool dnn_is_equal(const char *supported, const char *dnn)
{
    size_t supported_ni = dnn_network_identifier_len(supported), ni = dnn_network_identifier_len(dnn);

    if (strcmp(supported, "*") == 0 || ogs_strcasecmp(supported, dnn) == 0)
        return true;
    if (strlen(supported) != supported_ni && strlen(dnn) != ni)
        return false;
    return supported_ni == ni && ogs_strncasecmp(supported, dnn, ni) == 0;
}

static bool nid_is_equal(const char *a, const char *b)
{
    return (!a && !b) || (a && b && ogs_strcasecmp(a, b) == 0);
}

static bool plmn_id_is_equal(const OpenAPI_plmn_id_t *a, const OpenAPI_plmn_id_t *b)
{
    return a && b && a->mcc && b->mcc && a->mnc && b->mnc && strcmp(a->mcc, b->mcc) == 0 && strcmp(a->mnc, b->mnc) == 0;
}

/* A TAC is 4 or 6 hexadecimal digits (TS 29.571 clause 5.4.2) */
static bool tac_is_equal(const char *a, const char *b)
{
    return a && b && strtoul(a, NULL, 16) == strtoul(b, NULL, 16);
}

/* TS 29.510 V19.8.0 clause 6.1.6.2.28: "A TAC value is considered part of the range if and only if the TAC string fully
 * matches the regular expression." */
static bool tac_matches_pattern(const char *pattern, const char *tac)
{
    regex_t regex;
    regmatch_t match;
    bool matched;

    if (regcomp(&regex, pattern, REG_EXTENDED) != 0) {
        ogs_error("Invalid pattern of a TAC range [%s]", pattern);
        return false;
    }
    matched = regexec(&regex, tac, 1, &match, 0) == 0 && match.rm_so == 0 && tac[match.rm_eo] == '\0';
    regfree(&regex);
    return matched;
}

/* TS 29.510 V19.8.0 clauses 6.1.6.2.85 and 6.1.6.2.94: without taiList and taiRangeList, any TAI is served */
static bool area_is_served(OpenAPI_list_t *tai_list, OpenAPI_list_t *tai_range_list, const OpenAPI_tai_t *tai)
{
    OpenAPI_lnode_t *node = NULL, *tac_node = NULL;

    if (!tai)
        return false;
    if ((!tai_list || !tai_list->count) && (!tai_range_list || !tai_range_list->count))
        return true;

    OpenAPI_list_for_each(tai_list, node) {
        OpenAPI_tai_t *served = node->data;

        if (served && tac_is_equal(served->tac, tai->tac) && plmn_id_is_equal(served->plmn_id, tai->plmn_id) &&
                nid_is_equal(served->nid, tai->nid))
            return true;
    }
    OpenAPI_list_for_each(tai_range_list, node) {
        OpenAPI_tai_range_t *range = node->data;

        if (!range || !tai->tac || !plmn_id_is_equal(range->plmn_id, tai->plmn_id) ||
                !nid_is_equal(range->nid, tai->nid))
            continue;
        OpenAPI_list_for_each(range->tac_range_list, tac_node) {
            OpenAPI_tac_range_t *tacs = tac_node->data;
            unsigned long tac = strtoul(tai->tac, NULL, 16);

            if (tacs && tacs->start && tacs->end && tac >= strtoul(tacs->start, NULL, 16) &&
                    tac <= strtoul(tacs->end, NULL, 16))
                return true;
            if (tacs && tacs->pattern && tac_matches_pattern(tacs->pattern, tai->tac))
                return true;
        }
    }
    return false;
}

static OpenAPI_tai_t *option_tai(const ogs_sbi_discovery_option_t *option)
{
    if (!option->tai_presence)
        return NULL;
    return OpenAPI_tai_create(ogs_sbi_build_plmn_id((ogs_plmn_id_t *)&option->tai.plmn_id),
            ogs_uint24_to_0string(option->tai.tac), option->tai_nid ? ogs_strdup(option->tai_nid) : NULL);
}
