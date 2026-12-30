/*
 * Closed Access Group (CAG) control of the access of a UE, see cag.h.
 */

#include <ctype.h>

#include "cag.h"
#include "gmm-build.h"
#include "nas-path.h"
#include "ngap-path.h"
#include "nudm-build.h"
#include "sbi-path.h"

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

    if (cag_data) {
        amf_ue->cag_data = OpenAPI_cag_data_copy(NULL, cag_data);
        if (!amf_ue->cag_data)
            ogs_error("[%s] Cannot keep the CAG information of the subscription",
                    amf_ue->supi ? amf_ue->supi : "unknown");
    }
    amf_cag_schedule_validity(amf_ue);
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

/* The CAG Identifiers of the PLMN \p key that are allowed at \p now (an entry with time validity information that does not hold is
 * left out), and whether the UE is only allowed to access 5GS via CAG cells in it */
static int collect_allowed_ids(OpenAPI_cag_data_t *data, const char *key, ogs_time_t now, uint32_t *ids, bool *cag_only)
{
    OpenAPI_lnode_t *node = NULL;
    int num_id = 0;

    *cag_only = false;
    OpenAPI_list_for_each(data->cag_infos, node) {
        OpenAPI_map_t *map = node->data;
        OpenAPI_cag_info_t *info = map ? map->value : NULL;

        if (!info || !map->key || strcmp(map->key, key) != 0)
            continue;
        if (info->is_cag_only_indicator && info->cag_only_indicator)
            *cag_only = true;
        add_allowed_ids(info->allowed_cag_list, NULL, now, ids, &num_id);
    }
    OpenAPI_list_for_each(data->conditional_cag_infos, node) {
        OpenAPI_map_t *map = node->data;
        OpenAPI_conditional_cag_info_t *info = map ? map->value : NULL;

        if (!info || !map->key || strcmp(map->key, key) != 0)
            continue;
        if (info->is_cag_only_indicator && info->cag_only_indicator)
            *cag_only = true;
        add_allowed_ids(info->allowed_cag_list, info, now, ids, &num_id);
    }
    return num_id;
}

int amf_ue_build_cag_information_list(amf_ue_t *amf_ue, ogs_time_t now, uint8_t *buf, int size)
{
    OpenAPI_cag_data_t *data = NULL;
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
        int num_id, i;
        bool cag_only = false;

        if (!plmn_from_key(keys[k], &plmn_id)) {
            ogs_error("[%s] Invalid PlmnId [%s] in the CAG information", amf_ue->supi ? amf_ue->supi : "unknown", keys[k]);
            continue;
        }

        num_id = collect_allowed_ids(data, keys[k], now, ids, &cag_only);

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

/* The PLMN of the cell that the UE is registered through (the AMF's own PLMN when there is none yet), and its key in the maps of the
 * CAG information */
static const ogs_plmn_id_t *serving_plmn(amf_ue_t *amf_ue, char *key, size_t size)
{
    const ogs_plmn_id_t *plmn_id = ogs_plmn_id_mcc(&amf_ue->nr_tai.plmn_id) ? &amf_ue->nr_tai.plmn_id :
        (amf_ue->guami ? &amf_ue->guami->plmn_id : NULL);

    if (!plmn_id)
        return NULL;
    if (ogs_plmn_id_mnc_len(plmn_id) == 2)
        ogs_snprintf(key, size, "%03d-%02d", ogs_plmn_id_mcc(plmn_id), ogs_plmn_id_mnc(plmn_id));
    else
        ogs_snprintf(key, size, "%03d-%03d", ogs_plmn_id_mcc(plmn_id), ogs_plmn_id_mnc(plmn_id));
    return plmn_id;
}

/*
 * The Mobility Restriction List that gives the NG-RAN node the Allowed CAG list of the UE for its serving PLMN: the CAG Identifiers
 * that are allowed at \p now, and whether the UE is only allowed to access 5GS via CAG cells. The NG-RAN node allows a CAG cell only
 * when it has the list.
 * Basis: 3GPP TS 38.413 V19.4.0, clause 9.3.3.45, and 3GPP TS 23.501 V19.9.0, clause 5.30.3.4.
 */
NGAP_MobilityRestrictionList_t *amf_ue_build_mobility_restriction_list(amf_ue_t *amf_ue, ogs_time_t now)
{
    NGAP_MobilityRestrictionList_t *list = NULL;
    NGAP_ProtocolExtensionContainer_14713P220_t *extensions = NULL;
    NGAP_MobilityRestrictionList_ExtIEs_t *extension = NULL;
    NGAP_NPN_MobilityInformation_t *npn = NULL;
    NGAP_PNI_NPN_MobilityInformation_t *pni = NULL;
    NGAP_Allowed_PNI_NPN_Item_t *item = NULL;
    NGAP_Allowed_CAG_List_per_PLMN_t *allowed = NULL;
    const ogs_plmn_id_t *plmn_id = NULL;
    uint32_t ids[CAG_MAX_NUM_OF_ID];
    char key[OGS_PLMNIDSTRLEN + 2];
    bool cag_only = false;
    int num_id, i;

    ogs_assert(amf_ue);

    if (!amf_ue->cag_data)
        return NULL;

    plmn_id = serving_plmn(amf_ue, key, sizeof(key));
    if (!plmn_id)
        return NULL;

    num_id = collect_allowed_ids(amf_ue->cag_data, key, now, ids, &cag_only);

    /* what the NG-RAN node is given from now on, to find what a change of the time validity changes */
    amf_ue->cag.ran_known = true;
    amf_ue->cag.ran_only = cag_only;
    amf_ue->cag.num_of_ran_id = num_id;
    memcpy(amf_ue->cag.ran_id, ids, sizeof(uint32_t) * num_id);
    /* and the time at which the AMF has to evaluate it again */
    amf_cag_schedule_validity(amf_ue);

    /* an Allowed CAG List per PLMN has at least one CAG-ID: with none allowed there is no Allowed PNI-NPN List to give */
    if (num_id == 0)
        return NULL;

    list = CALLOC(1, sizeof(*list));
    ogs_assert(list);
    ogs_asn_buffer_to_OCTET_STRING((void *)plmn_id, OGS_PLMN_ID_LEN, &list->servingPLMN);

    extensions = CALLOC(1, sizeof(*extensions));
    ogs_assert(extensions);
    list->iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)extensions;
    extension = CALLOC(1, sizeof(*extension));
    ogs_assert(extension);
    ASN_SEQUENCE_ADD(&extensions->list, extension);
    extension->id = NGAP_ProtocolIE_ID_id_NPN_MobilityInformation;
    extension->criticality = NGAP_Criticality_reject;
    extension->extensionValue.present = NGAP_MobilityRestrictionList_ExtIEs__extensionValue_PR_NPN_MobilityInformation;

    npn = CALLOC(1, sizeof(*npn));
    ogs_assert(npn);
    extension->extensionValue.choice.NPN_MobilityInformation = npn;
    npn->present = NGAP_NPN_MobilityInformation_PR_pNI_NPN_MobilityInformation;
    pni = CALLOC(1, sizeof(*pni));
    ogs_assert(pni);
    npn->choice.pNI_NPN_MobilityInformation = pni;
    pni->allowed_PNI_NPI_List = CALLOC(1, sizeof(*pni->allowed_PNI_NPI_List));
    ogs_assert(pni->allowed_PNI_NPI_List);

    item = CALLOC(1, sizeof(*item));
    ogs_assert(item);
    ASN_SEQUENCE_ADD(&pni->allowed_PNI_NPI_List->list, item);
    ogs_asn_buffer_to_OCTET_STRING((void *)plmn_id, OGS_PLMN_ID_LEN, &item->pLMNIdentity);
    item->pNI_NPN_restricted = cag_only ? NGAP_Allowed_PNI_NPN_Item__pNI_NPN_restricted_restricted :
        NGAP_Allowed_PNI_NPN_Item__pNI_NPN_restricted_not_restricted;
    allowed = CALLOC(1, sizeof(*allowed));
    ogs_assert(allowed);
    item->allowed_CAG_List_per_PLMN = allowed;
    for (i = 0; i < num_id; i++) {
        NGAP_CAG_ID_t *cag_id = CALLOC(1, sizeof(*cag_id));

        ogs_assert(cag_id);
        ogs_asn_uint32_to_BIT_STRING(ids[i], 32, cag_id);
        ASN_SEQUENCE_ADD(&allowed->list, cag_id);
    }

    return list;
}

/* ---- the update of the UE and of the NG-RAN node when the CAG information changes ------------------------------------------- */

/* Whether the UE has an emergency PDU session: the CAG restrictions are not applied to it */
static bool has_emergency_pdu_session(amf_ue_t *amf_ue)
{
    amf_sess_t *sess = NULL;

    ogs_list_for_each(&amf_ue->sess_list, sess) {
        if (sess->request_type == OGS_NAS_5GS_REQUEST_TYPE_INITIAL_EMERGENCY_REQUEST ||
                sess->request_type == OGS_NAS_5GS_REQUEST_TYPE_EXISTING_EMERGENCY_PDU_SESSION)
            return true;
    }
    return false;
}

/* What the serving PLMN of the UE allows in \p data at \p now: the CAG Identifiers and the CAG-only indication */
static int serving_plmn_allowed(amf_ue_t *amf_ue, OpenAPI_cag_data_t *data, ogs_time_t now, uint32_t *ids, bool *cag_only)
{
    char key[OGS_PLMNIDSTRLEN + 2];

    *cag_only = false;
    if (!data || !serving_plmn(amf_ue, key, sizeof(key)))
        return 0;
    return collect_allowed_ids(data, key, now, ids, cag_only);
}

static bool id_in(const uint32_t *ids, int num_id, uint32_t id)
{
    int i;

    for (i = 0; i < num_id; i++)
        if (ids[i] == id)
            return true;
    return false;
}

bool amf_ue_cag_access_removed(amf_ue_t *amf_ue, OpenAPI_cag_data_t *new_data, ogs_time_t now)
{
    uint32_t old_ids[CAG_MAX_NUM_OF_ID], new_ids[CAG_MAX_NUM_OF_ID];
    bool old_only, new_only;
    int num_old, num_new, i;

    ogs_assert(amf_ue);

    num_old = serving_plmn_allowed(amf_ue, amf_ue->cag_data, now, old_ids, &old_only);
    num_new = serving_plmn_allowed(amf_ue, new_data, now, new_ids, &new_only);

    for (i = 0; i < num_old; i++)
        if (!id_in(new_ids, num_new, old_ids[i]))
            return true;
    return new_only && !old_only;
}

/* The earliest time after \p now at which the time validity of an entry of \p periods changes; \p *next is set if it is earlier */
static void earliest_change_of_period(OpenAPI_valid_time_period_t *period, ogs_time_t now, ogs_time_t *next)
{
    ogs_time_t time;

    if (!period)
        return;
    if (period->start_time && ogs_sbi_time_from_string(&time, period->start_time) && time > now && (!*next || time < *next))
        *next = time;
    /* a period holds up to and including its end time */
    if (period->end_time && ogs_sbi_time_from_string(&time, period->end_time) && time + 1 > now && (!*next || time + 1 < *next))
        *next = time + 1;
}

ogs_time_t amf_ue_cag_next_validity_change(amf_ue_t *amf_ue, ogs_time_t now)
{
    OpenAPI_lnode_t *node = NULL, *periods = NULL, *period = NULL;
    ogs_time_t next = 0;
    char key[OGS_PLMNIDSTRLEN + 2];

    ogs_assert(amf_ue);

    if (!amf_ue->cag_data || !serving_plmn(amf_ue, key, sizeof(key)))
        return 0;

    OpenAPI_list_for_each(amf_ue->cag_data->conditional_cag_infos, node) {
        OpenAPI_map_t *map = node->data;
        OpenAPI_conditional_cag_info_t *info = map ? map->value : NULL;

        if (!info || !map->key || strcmp(map->key, key) != 0)
            continue;
        earliest_change_of_period(info->valid_time_period, now, &next);
        OpenAPI_list_for_each(info->cag_specific_valid_time_period_list, periods) {
            OpenAPI_map_t *specific = periods->data;

            if (!specific || !specific->value)
                continue;
            OpenAPI_list_for_each((OpenAPI_list_t *)specific->value, period)
                earliest_change_of_period(period->data, now, &next);
        }
    }
    return next;
}

/*
 * The AMF acts when the evaluation of the time validity of an entry of the Allowed CAG list changes, so the timer runs to the next
 * time at which it does (the UE is in CM-CONNECTED or not: the timer is evaluated when it expires).
 * Basis: 3GPP TS 23.501 V19.9.0, clause 5.30.3.4.
 */
void amf_cag_schedule_validity(amf_ue_t *amf_ue)
{
    ogs_time_t now = ogs_time_now(), next;

    ogs_assert(amf_ue);
    ogs_assert(amf_ue->cag_validity.timer);

    ogs_timer_stop(amf_ue->cag_validity.timer);
    next = amf_ue_cag_next_validity_change(amf_ue, now);
    if (next)
        ogs_timer_start(amf_ue->cag_validity.timer, next - now);
}

/* The UE Configuration Update Command with the CAG information list, the acknowledgement requested; the Mobility Restriction List of
 * the NG-RAN node goes in the same N2 message.
 * Basis: 3GPP TS 23.502 V19.10.0, clause 4.2.4.2. */
static int send_configuration_update(amf_ue_t *amf_ue)
{
    gmm_configuration_update_command_param_t param;

    memset(&param, 0, sizeof(param));
    param.acknowledgement_requested = 1;
    param.cag_information_list = 1;
    amf_ue->cag_mrl_pending = true;
    return nas_5gs_send_configuration_update_command(amf_ue, &param);
}

static int release_nas_signalling_connection(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    if (!ran_ue)
        return OGS_OK;
    return ngap_send_ran_ue_context_release_command(ran_ue, NGAP_Cause_PR_nas, NGAP_CauseNas_normal_release,
            NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE, 0);
}

/* Whether the AMF has CAG information to give to the UE: the UDM indicated that it changed (it gave the provisioningTime) */
static bool has_cag_information_to_give(amf_ue_t *amf_ue)
{
    return amf_ue->cag_data && amf_ue->cag_data->provisioning_time;
}

/*
 * The AMF provides the UE with the CAG information when the UDM has indicated that it changed, with the UE Configuration Update
 * procedure (the UE acknowledges, and the AMF then tells the UDM). A CAG Identifier that was removed from the Allowed CAG list, or
 * the CAG-only indication that is newly set, ends the access of the UE that is not receiving emergency services: the AMF releases
 * the NAS signalling connection when the UE has acknowledged.
 * Basis: 3GPP TS 23.501 V19.9.0, clause 5.30.3.3, and 3GPP TS 23.502 V19.10.0, clause 4.2.4.2.
 */
int amf_cag_update_ue(amf_ue_t *amf_ue, bool access_removed)
{
    int r;

    ogs_assert(amf_ue);

    /* A UE in CM-IDLE is given the CAG information with the Registration Accept of its next registration (the UDM keeps the
     * indication until the UE has acknowledged it). A UE that does not support CAG has no CAG access to end. */
    if (!ran_ue_find_by_id(amf_ue->ran_ue_id) || !amf_ue->gmm_capability.closed_access_group)
        return OGS_OK;

    /* There is nothing to give the UE (the UDM did not indicate a change, or the CAG information is gone): an access that ended
     * is ended by the release of the NAS signalling connection. */
    if (!has_cag_information_to_give(amf_ue)) {
        if (access_removed && !has_emergency_pdu_session(amf_ue))
            return release_nas_signalling_connection(amf_ue);
        return OGS_OK;
    }

    if (amf_ue->cag.ack_provisioning_time)
        ogs_free(amf_ue->cag.ack_provisioning_time);
    amf_ue->cag.ack_provisioning_time = ogs_strdup(amf_ue->cag_data->provisioning_time);
    ogs_assert(amf_ue->cag.ack_provisioning_time);
    amf_ue->cag.release_after_update = access_removed && !has_emergency_pdu_session(amf_ue);

    r = send_configuration_update(amf_ue);
    ogs_expect(r == OGS_OK);
    return r;
}

/*
 * The UE has acknowledged what the AMF gave it (UE Configuration Update Complete, or Registration Complete after a Registration
 * Accept with the CAG information): the AMF informs the UDM that the UE received the CAG information, and releases the NAS signalling
 * connection if a CAG Identifier was removed.
 * Basis: 3GPP TS 23.502 V19.10.0, clause 4.2.4.2.
 */
int amf_cag_ue_acknowledged(amf_ue_t *amf_ue)
{
    int r = OGS_OK;

    ogs_assert(amf_ue);

    if (amf_ue->cag.ack_provisioning_time) {
        int rv = amf_ue_sbi_discover_and_send(OpenAPI_service_name_nudm_sdm, NULL, amf_nudm_sdm_build_cag_ack, amf_ue, 0,
                amf_ue->cag.ack_provisioning_time);

        ogs_expect(rv == OGS_OK);
        /* the request holds its own copy of the time stamp */
        ogs_free(amf_ue->cag.ack_provisioning_time);
        amf_ue->cag.ack_provisioning_time = NULL;
    }
    if (amf_ue->cag.release_after_update) {
        amf_ue->cag.release_after_update = false;
        r = release_nas_signalling_connection(amf_ue);
    }
    return r;
}

bool amf_cag_is_ack_response(const ogs_sbi_message_t *message)
{
    return message && message->h.method && strcmp(message->h.method, OGS_SBI_HTTP_METHOD_PUT) == 0 &&
        message->h.resource.component[1] && strcmp(message->h.resource.component[1], OGS_SBI_RESOURCE_NAME_AM_DATA) == 0 &&
        message->h.resource.component[2] && strcmp(message->h.resource.component[2], "cag-ack") == 0;
}

/*
 * The time validity of an entry of the Allowed CAG list changed. The AMF updates the NG-RAN node with the Allowed CAG list (and the UE
 * with the CAG information list): the CAG Identifier whose validity ended is revoked. When the NG-RAN node cannot be updated (the
 * Allowed CAG List per PLMN has at least one entry, and there is none left) or the UE cannot be (the AMF has no CAG information to
 * give it) the AMF releases the NAS signalling connection when an access ended.
 * Basis: 3GPP TS 23.501 V19.9.0, clause 5.30.3.4, and 3GPP TS 23.502 V19.10.0, clause 4.2.4.2.
 */
void amf_cag_validity_expired(amf_ue_t *amf_ue)
{
    uint32_t ids[CAG_MAX_NUM_OF_ID];
    bool only, removed = false, changed = false;
    int num_id, i, r;

    ogs_assert(amf_ue);

    /* a UE that does not support CAG has no CAG access, and no NAS message to carry the Allowed CAG list to the NG-RAN node */
    if (ran_ue_find_by_id(amf_ue->ran_ue_id) && amf_ue->gmm_capability.closed_access_group && amf_ue->cag.ran_known &&
            !has_emergency_pdu_session(amf_ue)) {
        num_id = serving_plmn_allowed(amf_ue, amf_ue->cag_data, ogs_time_now(), ids, &only);

        for (i = 0; i < amf_ue->cag.num_of_ran_id; i++) {
            if (!id_in(ids, num_id, amf_ue->cag.ran_id[i]))
                removed = true;
        }
        changed = removed || num_id != amf_ue->cag.num_of_ran_id || only != amf_ue->cag.ran_only;
        removed = removed || (only && !amf_ue->cag.ran_only);

        if (changed) {
            if (has_cag_information_to_give(amf_ue)) {
                /* the UE acknowledges what the AMF gave it; nothing is pending at the UDM */
                amf_ue->cag.release_after_update = removed && num_id == 0;
                r = send_configuration_update(amf_ue);
                ogs_expect(r == OGS_OK);
            } else if (removed) {
                ogs_info("[%s] The time validity of a CAG Identifier ended: the NAS signalling connection is released",
                        amf_ue->supi ? amf_ue->supi : "unknown");
                r = release_nas_signalling_connection(amf_ue);
                ogs_expect(r == OGS_OK);
            }
        }
    }
    amf_cag_schedule_validity(amf_ue);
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
