/*
 * Closed Access Group (CAG) control of the access of a UE, see cag.h.
 */

#include <ctype.h>

#include "cag.h"
#include "nas-path.h"
#include "ngap-path.h"

/* The PLMNs and the CAG Identifiers that the contents of a CAG information list can carry */
#define CAG_MAX_NUM_OF_PLMN 8
#define CAG_MAX_NUM_OF_ID   AMF_MAX_NUM_OF_CELL_CAG_ID

/* A PlmnId converted to string, when used as the key of a map: three digits of the MCC, "-", and two or three digits of the MNC
 * (TS 29.571 V19.8.0 clause 5.4.4.3) */
static bool key_is_plmn(const char *key, const ogs_plmn_id_t *plmn_id)
{
    char expected[OGS_PLMNIDSTRLEN + 2];

    if (!key)
        return false;
    if (ogs_plmn_id_mnc_len(plmn_id) == 2)
        ogs_snprintf(expected, sizeof(expected), "%03d-%02d", ogs_plmn_id_mcc(plmn_id), ogs_plmn_id_mnc(plmn_id));
    else
        ogs_snprintf(expected, sizeof(expected), "%03d-%03d", ogs_plmn_id_mcc(plmn_id), ogs_plmn_id_mnc(plmn_id));
    return strcmp(key, expected) == 0;
}

static bool plmn_from_key(const char *key, ogs_plmn_id_t *plmn_id)
{
    const char *dash = key ? strchr(key, '-') : NULL;
    size_t mnc_len, i;

    if (!dash || dash - key != 3)
        return false;
    mnc_len = strlen(dash + 1);
    if (mnc_len != 2 && mnc_len != 3)
        return false;
    for (i = 0; i < 3; i++)
        if (!isdigit((unsigned char)key[i]))
            return false;
    for (i = 0; i < mnc_len; i++)
        if (!isdigit((unsigned char)dash[1 + i]))
            return false;
    ogs_plmn_id_build(plmn_id, atoi(key), atoi(dash + 1), mnc_len);
    return true;
}

/* A CagId: a string of 8 hexadecimal digits (TS 29.571 V19.8.0 clause 5.4.4.7) */
static bool cag_id_from_string(const char *str, uint32_t *cag_id)
{
    uint32_t value = 0;
    int i;

    if (!str || strlen(str) != 8)
        return false;
    for (i = 0; i < 8; i++) {
        if (!isxdigit((unsigned char)str[i]))
            return false;
        value = (value << 4) | (isdigit((unsigned char)str[i]) ? str[i] - '0' : (tolower((unsigned char)str[i]) - 'a' + 10));
    }
    *cag_id = value;
    return true;
}

/* Whether now is within the time period; a period without its start or its end is open at that end */
static bool period_holds(OpenAPI_valid_time_period_t *period, ogs_time_t now)
{
    ogs_time_t time;

    if (!period || (!period->start_time && !period->end_time))
        return false;
    if (period->start_time && (!ogs_sbi_time_from_string(&time, period->start_time) || now < time))
        return false;
    if (period->end_time && (!ogs_sbi_time_from_string(&time, period->end_time) || now > time))
        return false;
    return true;
}

static bool any_period_holds(OpenAPI_list_t *periods, ogs_time_t now)
{
    OpenAPI_lnode_t *node = NULL;

    if (!periods)
        return false;
    OpenAPI_list_for_each(periods, node) {
        if (period_holds(node->data, now))
            return true;
    }
    return false;
}

/*
 * Whether the time validity information of the CAG Identifier \p cag_id in \p info holds at \p now.
 * Basis: 3GPP TS 29.503 V19.7.0, clause 6.1.6.2.94.
 */
static bool conditional_cag_id_holds(OpenAPI_conditional_cag_info_t *info, uint32_t cag_id, ogs_time_t now)
{
    OpenAPI_lnode_t *node = NULL;

    if (info->cag_specific_valid_time_period_list) {
        OpenAPI_list_for_each(info->cag_specific_valid_time_period_list, node) {
            OpenAPI_map_t *map = node->data;
            uint32_t key_id;

            if (map && cag_id_from_string(map->key, &key_id) && key_id == cag_id)
                return any_period_holds(map->value, now);
        }
        /* a CAG Identifier that is not associated to any validity time period is permanently allowed */
        return true;
    }
    if (info->valid_time_period)
        return period_holds(info->valid_time_period, now);
    return true;
}

static bool allowed_list_has(OpenAPI_list_t *allowed_cag_list, uint32_t cag_id)
{
    OpenAPI_lnode_t *node = NULL;
    uint32_t listed;

    if (!allowed_cag_list)
        return false;
    OpenAPI_list_for_each(allowed_cag_list, node) {
        if (cag_id_from_string(node->data, &listed) && listed == cag_id)
            return true;
    }
    return false;
}

void amf_ue_set_cag_data(amf_ue_t *amf_ue, OpenAPI_cag_data_t *cag_data)
{
    ogs_assert(amf_ue);

    if (amf_ue->cag_data)
        OpenAPI_cag_data_free(amf_ue->cag_data);
    amf_ue->cag_data = NULL;

    if (!cag_data)
        return;
    amf_ue->cag_data = OpenAPI_cag_data_copy(NULL, cag_data);
    if (!amf_ue->cag_data)
        ogs_error("[%s] Cannot keep the CAG information of the subscription", amf_ue->supi ? amf_ue->supi : "unknown");
}

bool amf_ue_cag_id_is_allowed(amf_ue_t *amf_ue, const ogs_plmn_id_t *plmn_id, uint32_t cag_id, ogs_time_t now)
{
    OpenAPI_lnode_t *node = NULL;
    OpenAPI_cag_data_t *data = NULL;

    ogs_assert(amf_ue);
    ogs_assert(plmn_id);

    data = amf_ue->cag_data;
    if (!data)
        return false;

    OpenAPI_list_for_each(data->cag_infos, node) {
        OpenAPI_map_t *map = node->data;
        OpenAPI_cag_info_t *info = map ? map->value : NULL;

        if (info && key_is_plmn(map->key, plmn_id) && allowed_list_has(info->allowed_cag_list, cag_id))
            return true;
    }
    OpenAPI_list_for_each(data->conditional_cag_infos, node) {
        OpenAPI_map_t *map = node->data;
        OpenAPI_conditional_cag_info_t *info = map ? map->value : NULL;

        if (info && key_is_plmn(map->key, plmn_id) && allowed_list_has(info->allowed_cag_list, cag_id) &&
                conditional_cag_id_holds(info, cag_id, now))
            return true;
    }
    return false;
}

bool amf_ue_cag_only(amf_ue_t *amf_ue, const ogs_plmn_id_t *plmn_id)
{
    OpenAPI_lnode_t *node = NULL;
    OpenAPI_cag_data_t *data = NULL;

    ogs_assert(amf_ue);
    ogs_assert(plmn_id);

    data = amf_ue->cag_data;
    if (!data)
        return false;

    OpenAPI_list_for_each(data->cag_infos, node) {
        OpenAPI_map_t *map = node->data;
        OpenAPI_cag_info_t *info = map ? map->value : NULL;

        if (info && key_is_plmn(map->key, plmn_id) && info->is_cag_only_indicator && info->cag_only_indicator)
            return true;
    }
    OpenAPI_list_for_each(data->conditional_cag_infos, node) {
        OpenAPI_map_t *map = node->data;
        OpenAPI_conditional_cag_info_t *info = map ? map->value : NULL;

        if (info && key_is_plmn(map->key, plmn_id) && info->is_cag_only_indicator && info->cag_only_indicator)
            return true;
    }
    return false;
}

ogs_nas_5gmm_cause_t amf_ue_check_cag_access(amf_ue_t *amf_ue, ran_ue_t *ran_ue, ogs_time_t now)
{
    const ogs_plmn_id_t *plmn_id = NULL;
    bool allowed = true;
    int i;

    ogs_assert(amf_ue);
    ogs_assert(ran_ue);

    /* A UE that receives Emergency Services is not restricted by the Mobility or Access Restrictions (here the CAG ones).
     * Basis: 3GPP TS 23.501 V19.9.0, clause 5.16.4.3. */
    if (amf_ue->nas.message_type == OGS_NAS_5GS_REGISTRATION_REQUEST &&
            amf_ue->nas.registration.value == OGS_NAS_5GS_REGISTRATION_TYPE_EMERGENCY)
        return OGS_5GMM_CAUSE_REQUEST_ACCEPTED;

    plmn_id = &ran_ue->saved.nr_tai.plmn_id;

    if (ran_ue->saved.num_of_cag_id) {
        /* a CAG cell: one of its CAG Identifiers shall be allowed */
        allowed = false;
        for (i = 0; i < ran_ue->saved.num_of_cag_id; i++) {
            if (amf_ue_cag_id_is_allowed(amf_ue, plmn_id, ran_ue->saved.cag_id[i], now)) {
                allowed = true;
                break;
            }
        }
    } else if (amf_ue_cag_only(amf_ue, plmn_id)) {
        /* a non-CAG cell, and the UE is only allowed to access 5GS via CAG cells */
        allowed = false;
    }

    if (allowed)
        return OGS_5GMM_CAUSE_REQUEST_ACCEPTED;

    ogs_warn("[%s] The access through the %s cell is not allowed by the CAG information",
            amf_ue->supi ? amf_ue->supi : "unknown", ran_ue->saved.num_of_cag_id ? "CAG" : "non-CAG");

    /* TS 24.501 V19.9.0 clause 5.5.1.2.8: the initial registration request from a UE not supporting CAG is rejected with a
     * 5GMM cause value other than #76 */
    return amf_ue->gmm_capability.closed_access_group ?
        OGS_5GMM_CAUSE_NOT_AUTHORIZED_FOR_THIS_CAG_OR_AUITHORIZED_FOR_CAG_CELLS_ONLY :
        OGS_5GMM_CAUSE_5GS_SERVICES_NOT_ALLOWED;
}

/* The distinct PLMN keys of the maps of the CAG information */
static int collect_plmn_keys(OpenAPI_cag_data_t *data, const char **keys, int max)
{
    OpenAPI_lnode_t *node = NULL;
    int num = 0, i;

#define ADD_KEYS(__list) \
    OpenAPI_list_for_each((__list), node) { \
        OpenAPI_map_t *map = node->data; \
        \
        if (!map || !map->key) \
            continue; \
        for (i = 0; i < num; i++) \
            if (strcmp(keys[i], map->key) == 0) \
                break; \
        if (i == num && num < max) \
            keys[num++] = map->key; \
    }
    ADD_KEYS(data->cag_infos)
    ADD_KEYS(data->conditional_cag_infos)
#undef ADD_KEYS
    return num;
}

static void add_allowed_ids(OpenAPI_list_t *allowed_cag_list, OpenAPI_conditional_cag_info_t *conditional, ogs_time_t now,
        uint32_t *ids, int *num)
{
    OpenAPI_lnode_t *node = NULL;

    if (!allowed_cag_list)
        return;
    OpenAPI_list_for_each(allowed_cag_list, node) {
        uint32_t id;
        int i;

        if (!cag_id_from_string(node->data, &id))
            continue;
        if (conditional && !conditional_cag_id_holds(conditional, id, now))
            continue;
        for (i = 0; i < *num; i++)
            if (ids[i] == id)
                break;
        if (i == *num && *num < CAG_MAX_NUM_OF_ID)
            ids[(*num)++] = id;
    }
}

int amf_ue_build_cag_information_list(amf_ue_t *amf_ue, ogs_time_t now, uint8_t *buf, int size)
{
    OpenAPI_cag_data_t *data = NULL;
    OpenAPI_lnode_t *node = NULL;
    const char *keys[CAG_MAX_NUM_OF_PLMN];
    int num_key, k, len = 0;

    ogs_assert(amf_ue);
    ogs_assert(buf);

    data = amf_ue->cag_data;
    /* TS 29.503 V19.7.0 clause 6.1.6.2.36: the complete map of CagInfo is present when provisioningTime is */
    if (!data || !data->provisioning_time)
        return -1;

    num_key = collect_plmn_keys(data, keys, CAG_MAX_NUM_OF_PLMN);

    for (k = 0; k < num_key; k++) {
        ogs_plmn_id_t plmn_id;
        ogs_nas_plmn_id_t nas_plmn_id;
        uint32_t ids[CAG_MAX_NUM_OF_ID];
        int num_id = 0, i;
        bool cag_only = false;

        if (!plmn_from_key(keys[k], &plmn_id)) {
            ogs_error("[%s] Invalid PlmnId [%s] in the CAG information", amf_ue->supi ? amf_ue->supi : "unknown", keys[k]);
            continue;
        }

        OpenAPI_list_for_each(data->cag_infos, node) {
            OpenAPI_map_t *map = node->data;
            OpenAPI_cag_info_t *info = map ? map->value : NULL;

            if (!info || !map->key || strcmp(map->key, keys[k]) != 0)
                continue;
            if (info->is_cag_only_indicator && info->cag_only_indicator)
                cag_only = true;
            add_allowed_ids(info->allowed_cag_list, NULL, now, ids, &num_id);
        }
        OpenAPI_list_for_each(data->conditional_cag_infos, node) {
            OpenAPI_map_t *map = node->data;
            OpenAPI_conditional_cag_info_t *info = map ? map->value : NULL;

            if (!info || !map->key || strcmp(map->key, keys[k]) != 0)
                continue;
            if (info->is_cag_only_indicator && info->cag_only_indicator)
                cag_only = true;
            add_allowed_ids(info->allowed_cag_list, info, now, ids, &num_id);
        }

        /* Entry: the length of the entry contents, the PLMN, the CAG-only indication (bit 1), and the 32 bit CAG-IDs */
        if (len + 1 + 4 + 4 * num_id > size) {
            ogs_error("[%s] The CAG information list does not fit", amf_ue->supi ? amf_ue->supi : "unknown");
            return -1;
        }
        buf[len++] = 4 + 4 * num_id;
        ogs_nas_from_plmn_id(&nas_plmn_id, &plmn_id);
        memcpy(&buf[len], &nas_plmn_id, sizeof(nas_plmn_id));
        len += sizeof(nas_plmn_id);
        buf[len++] = cag_only ? 0x01 : 0x00;
        for (i = 0; i < num_id; i++) {
            buf[len++] = (ids[i] >> 24) & 0xff;
            buf[len++] = (ids[i] >> 16) & 0xff;
            buf[len++] = (ids[i] >> 8) & 0xff;
            buf[len++] = ids[i] & 0xff;
        }
    }

    return len;
}

int amf_cag_reject_service_request(ran_ue_t *ran_ue, amf_ue_t *amf_ue, ogs_nas_5gmm_cause_t gmm_cause)
{
    int r;

    ogs_assert(ran_ue);
    ogs_assert(amf_ue);

    r = nas_5gs_send_service_reject(ran_ue, amf_ue, gmm_cause);
    ogs_expect(r == OGS_OK);
    if (r != OGS_OK)
        return r;

    /* The AMF releases the NAS signalling connection of the UE that it rejected, with the AN release procedure.
     * Basis: 3GPP TS 23.501 V19.9.0, clause 5.30.3.4. */
    r = ngap_send_ran_ue_context_release_command(ran_ue, NGAP_Cause_PR_nas, NGAP_CauseNas_normal_release,
            NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE, 0);
    ogs_expect(r == OGS_OK);
    return r;
}
