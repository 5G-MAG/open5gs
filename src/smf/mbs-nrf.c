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

#include "context.h"
#include "mbs-nrf.h"
#include "nmbsmf-handler.h"

/* mbSmfInfoList has one entry */
#define MB_SMF_INFO_KEY "1"
#define SESSION_LIST_PATH "/mbSmfInfoList/" MB_SMF_INFO_KEY "/mbsSessionList"

#define MAX_SHARED_TMGIS 32

typedef struct shared_tmgis_s {
    uint32_t first, last;
    bool has_plmn_id;           /* that of this MB-SMF without one */
    ogs_plmn_id_t plmn_id;
} shared_tmgis_t;

static struct {
    bool has_tmgi_range;
    uint32_t tmgi_first, tmgi_last;
    shared_tmgis_t shared[MAX_SHARED_TMGIS];
    int num_of_shared;
    cJSON *snssai_info_list;    /* sNssaiInfoList of the MbSmfInfo */
    bool has_first_s_nssai;
    ogs_s_nssai_t first_s_nssai;
} config;

/* === Configuration ================================================================================================ */

static bool parse_shared_tmgis(ogs_yaml_iter_t *iter);
static bool parse_s_nssai_list(ogs_yaml_iter_t *iter);

bool smf_mbs_nrf_parse_config(ogs_yaml_iter_t *iter)
{
    ogs_assert(iter);

    while (ogs_yaml_iter_next(iter)) {
        const char *key = ogs_yaml_iter_key(iter);
        ogs_yaml_iter_t value;

        ogs_assert(key);
        ogs_yaml_iter_recurse(iter, &value);
        if (!strcmp(key, "tmgiRange")) {
            if (!smf_mbs_nrf_parse_tmgi_range(&value, "smf.mbsInfo.tmgiRange", &config.tmgi_first, &config.tmgi_last))
                return false;
            config.has_tmgi_range = true;
        } else if (!strcmp(key, "sharedTmgis")) {
            if (!parse_shared_tmgis(&value))
                return false;
        } else if (!strcmp(key, "s_nssai")) {
            if (!parse_s_nssai_list(&value))
                return false;
        } else {
            ogs_error("unknown key `smf.mbsInfo.%s`", key);
            return false;
        }
    }
    return true;
}

/* An MBS Service ID, TS 29.571 clause 5.9.4.2: 6 hexadecimal digits */
static bool parse_mbs_service_id(const char *value, uint32_t *id)
{
    if (!value || strlen(value) != OGS_MAX_MBS_SERVICE_ID_LEN ||
            strspn(value, "0123456789abcdefABCDEF") != OGS_MAX_MBS_SERVICE_ID_LEN)
        return false;
    *id = strtoul(value, NULL, 16);
    return true;
}

bool smf_mbs_nrf_parse_tmgi_range(ogs_yaml_iter_t *iter, const char *name, uint32_t *first, uint32_t *last)
{
    const char *start = NULL, *end = NULL;

    while (ogs_yaml_iter_next(iter)) {
        const char *key = ogs_yaml_iter_key(iter);

        ogs_assert(key);
        if (!strcmp(key, "start"))
            start = ogs_yaml_iter_value(iter);
        else if (!strcmp(key, "end"))
            end = ogs_yaml_iter_value(iter);
        else
            ogs_warn("unknown key `%s.%s`", name, key);
    }
    if (!parse_mbs_service_id(start, first) || !parse_mbs_service_id(end, last) || *first > *last) {
        ogs_error("`%s` [%s, %s] is not a range of MBS Service IDs of 6 hexadecimal digits", name,
                start ? start : "", end ? end : "");
        return false;
    }
    return true;
}

static bool parse_shared_tmgis(ogs_yaml_iter_t *iter)
{
    if (ogs_yaml_iter_type(iter) != YAML_SEQUENCE_NODE) {
        ogs_error("`smf.mbsInfo.sharedTmgis` is not a list");
        return false;
    }
    while (ogs_yaml_iter_next(iter)) {
        const char *start = NULL, *end = NULL, *mcc = NULL, *mnc = NULL;
        ogs_yaml_iter_t item, plmn;
        shared_tmgis_t *shared = NULL;

        if (config.num_of_shared == MAX_SHARED_TMGIS) {
            ogs_error("`smf.mbsInfo.sharedTmgis` has more than %d ranges", MAX_SHARED_TMGIS);
            return false;
        }
        shared = &config.shared[config.num_of_shared];
        ogs_yaml_iter_recurse(iter, &item);
        while (ogs_yaml_iter_type(&item) == YAML_MAPPING_NODE && ogs_yaml_iter_next(&item)) {
            const char *key = ogs_yaml_iter_key(&item);

            ogs_assert(key);
            if (!strcmp(key, "start")) {
                start = ogs_yaml_iter_value(&item);
            } else if (!strcmp(key, "end")) {
                end = ogs_yaml_iter_value(&item);
            } else if (!strcmp(key, "plmn_id")) {
                shared->has_plmn_id = true;
                ogs_yaml_iter_recurse(&item, &plmn);
                while (ogs_yaml_iter_type(&plmn) == YAML_MAPPING_NODE && ogs_yaml_iter_next(&plmn)) {
                    const char *plmn_key = ogs_yaml_iter_key(&plmn);

                    ogs_assert(plmn_key);
                    if (!strcmp(plmn_key, "mcc"))
                        mcc = ogs_yaml_iter_value(&plmn);
                    else if (!strcmp(plmn_key, "mnc"))
                        mnc = ogs_yaml_iter_value(&plmn);
                }
            } else {
                ogs_warn("unknown key `smf.mbsInfo.sharedTmgis.%s`", key);
            }
        }
        if (!parse_mbs_service_id(start, &shared->first) || !parse_mbs_service_id(end, &shared->last) ||
                shared->first > shared->last || (shared->has_plmn_id && (!mcc || !mnc))) {
            ogs_error("`smf.mbsInfo.sharedTmgis` [%s, %s] is not a range of MBS Service IDs of 6 hexadecimal digits, or its "
                    "plmn_id has no mcc and mnc", start ? start : "", end ? end : "");
            return false;
        }
        if (shared->has_plmn_id)
            ogs_plmn_id_build(&shared->plmn_id, atoi(mcc), atoi(mnc), strlen(mnc));
        config.num_of_shared++;
    }
    return true;
}

static bool parse_s_nssai_list(ogs_yaml_iter_t *iter)
{
    int count = 0;

    if (!config.snssai_info_list)
        config.snssai_info_list = cJSON_CreateObject();
    ogs_assert(config.snssai_info_list);

    if (ogs_yaml_iter_type(iter) != YAML_SEQUENCE_NODE) {
        ogs_error("`smf.mbsInfo.s_nssai` is not a list");
        return false;
    }
    while (ogs_yaml_iter_next(iter)) {
        const char *sst = NULL, *sd = NULL;
        cJSON *item = cJSON_CreateObject(), *s_nssai = NULL, *dnn_list = NULL;
        ogs_yaml_iter_t slice, dnn_array;
        char *key = ogs_msprintf("%d", ++count);

        ogs_assert(item);
        ogs_assert(key);
        cJSON_AddItemToObject(config.snssai_info_list, key, item);
        ogs_free(key);
        s_nssai = cJSON_AddObjectToObject(item, "sNssai");
        dnn_list = cJSON_AddArrayToObject(item, "dnnInfoList");

        ogs_yaml_iter_recurse(iter, &slice);
        while (ogs_yaml_iter_next(&slice)) {
            const char *slice_key = ogs_yaml_iter_key(&slice);

            ogs_assert(slice_key);
            if (!strcmp(slice_key, "sst"))
                sst = ogs_yaml_iter_value(&slice);
            else if (!strcmp(slice_key, "sd"))
                sd = ogs_yaml_iter_value(&slice);
            else if (!strcmp(slice_key, "dnn")) {
                ogs_yaml_iter_recurse(&slice, &dnn_array);
                do {
                    const char *dnn = NULL;
                    cJSON *entry = NULL;

                    if (ogs_yaml_iter_type(&dnn_array) == YAML_SEQUENCE_NODE && !ogs_yaml_iter_next(&dnn_array))
                        break;
                    dnn = ogs_yaml_iter_value(&dnn_array);
                    if (!dnn)
                        break;
                    entry = cJSON_CreateObject();
                    ogs_assert(entry);
                    cJSON_AddStringToObject(entry, "dnn", dnn);
                    cJSON_AddItemToArray(dnn_list, entry);
                } while (ogs_yaml_iter_type(&dnn_array) == YAML_SEQUENCE_NODE);
            } else
                ogs_warn("unknown key `smf.mbsInfo.s_nssai.%s`", slice_key);
        }
        if (!sst || atoi(sst) < 0 || atoi(sst) > 255 || !cJSON_GetArraySize(dnn_list) ||
                (sd && (strlen(sd) != 6 || strspn(sd, "0123456789abcdefABCDEF") != 6))) {
            ogs_error("`smf.mbsInfo.s_nssai` needs an sst of 0 to 255, an sd (if any) of 6 hexadecimal digits "
                    "and a dnn");
            return false;
        }
        if (!config.has_first_s_nssai) {
            config.has_first_s_nssai = true;
            config.first_s_nssai.sst = atoi(sst);
            config.first_s_nssai.sd = ogs_s_nssai_sd_from_string(sd);
        }
        cJSON_AddNumberToObject(s_nssai, "sst", atoi(sst));
        if (sd)
            cJSON_AddStringToObject(s_nssai, "sd", sd);
    }
    return true;
}

void smf_mbs_nrf_final(void)
{
    if (config.snssai_info_list)
        cJSON_Delete(config.snssai_info_list);
    memset(&config, 0, sizeof(config));
}

void smf_mbs_nrf_tmgi_range(uint32_t *first, uint32_t *last)
{
    ogs_assert(first);
    ogs_assert(last);

    *first = config.has_tmgi_range ? config.tmgi_first : 0;
    *last = config.has_tmgi_range ? config.tmgi_last : OGS_MAX_MBS_SERVICE_ID;
}

bool smf_mbs_nrf_tmgi_is_of_own_range(const ogs_tmgi_t *tmgi)
{
    return config.has_tmgi_range && smf_mbs_nrf_tmgi_is_of_range(tmgi, config.tmgi_first, config.tmgi_last);
}

bool smf_mbs_nrf_tmgi_is_shared(const ogs_plmn_id_t *plmn_id, const char *mbs_service_id)
{
    ogs_plmn_id_t own;
    bool has_own = smf_tmgi_own_plmn(&own);
    uint32_t id = 0;
    int i;

    ogs_assert(plmn_id);

    if (!parse_mbs_service_id(mbs_service_id, &id))
        return false;
    for (i = 0; i < config.num_of_shared; i++) {
        const shared_tmgis_t *shared = &config.shared[i];
        const ogs_plmn_id_t *of_shared = shared->has_plmn_id ? &shared->plmn_id : has_own ? &own : NULL;

        if (of_shared && id >= shared->first && id <= shared->last && !memcmp(of_shared, plmn_id, OGS_PLMN_ID_LEN))
            return true;
    }
    return false;
}

bool smf_mbs_nrf_tmgi_is_of_range(const ogs_tmgi_t *tmgi, uint32_t first, uint32_t last)
{
    ogs_plmn_id_t plmn_id;
    uint32_t id = 0;

    ogs_assert(tmgi);

    return smf_tmgi_own_plmn(&plmn_id) &&
        !memcmp(&plmn_id, &tmgi->plmn_id, OGS_PLMN_ID_LEN) &&
        parse_mbs_service_id(tmgi->mbs_service_id, &id) && id >= first && id <= last;
}

const ogs_s_nssai_t *smf_mbs_nrf_first_s_nssai(void)
{
    return config.has_first_s_nssai ? &config.first_s_nssai : NULL;
}

/* === NF instance of the MB-SMF ==================================================================================== */

static void add_service(ogs_sbi_nf_instance_t *nf_instance, OpenAPI_service_name_e name, bool for_smf_and_amf,
        uint64_t features);
static OpenAPI_mb_smf_info_t *build_mb_smf_info(void);

void smf_mbs_nrf_open(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    OpenAPI_mb_smf_info_t *info = NULL;

    if (!ogs_sbi_nf_service_is_available(OpenAPI_service_name_nmbsmf_tmgi) &&
            !ogs_sbi_nf_service_is_available(OpenAPI_service_name_nmbsmf_mbssession))
        return;

    nf_instance = ogs_sbi_collocated_nf_add(OpenAPI_nf_type_MB_SMF);
    ogs_assert(nf_instance);
    ogs_sbi_nf_fsm_init(nf_instance);

    /* The consumers of the MBS services of the MB-SMF: TS 29.532 V19.3.0 clause 5.2.2.2, "The NF Service Consumer
     * (e.g. NEF, MBSF and AF)" */
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_SCP);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_AMF);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_SMF);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_NEF);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_MBSF);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_AF);

    add_service(nf_instance, OpenAPI_service_name_nmbsmf_tmgi, false, 0);
    /* The AMF and the SMF consume ContextUpdate: TS 29.532 V19.3.0 clause 5.3.2.5.1, "The NF Service Consumer
     * (e.g. AMF or SMF) shall update the MBS session context" */
    add_service(nf_instance, OpenAPI_service_name_nmbsmf_mbssession, true, NMBSMF_MBSSESSION_FEATURES);

    info = build_mb_smf_info();
    ogs_assert(ogs_sbi_mb_smf_info_add(nf_instance, MB_SMF_INFO_KEY, info));
    OpenAPI_mb_smf_info_free(info);
}

static void add_service(ogs_sbi_nf_instance_t *nf_instance, OpenAPI_service_name_e name, bool for_smf_and_amf,
        uint64_t features)
{
    ogs_sbi_nf_service_t *service = NULL;

    if (!ogs_sbi_nf_service_is_available(name))
        return;

    service = ogs_sbi_nf_service_build_default(nf_instance, name);
    ogs_assert(service);
    ogs_sbi_nf_service_add_version(service, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0, NULL);
    ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_NEF);
    ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_MBSF);
    ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_AF);
    if (features)
        service->supported_features = ogs_uint64_to_string(features);
    if (for_smf_and_amf) {
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_AMF);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_SMF);
    }
}

/* TS 23.247 V19.3.0 clause 7.1.2: "The MB-SMF registers its capability related to Multicast/Broadcast Service session
 * management (e.g. S-NSSAI(s) and the associated NSI ID(s) (if available), DNN(s), TMGI range, service area) as part of
 * its profile to the NRF" */
static cJSON *build_tmgi_range_list(void);

static OpenAPI_mb_smf_info_t *build_mb_smf_info(void)
{
    cJSON *json = cJSON_CreateObject();
    OpenAPI_mb_smf_info_t *info = NULL;
    ogs_mbs_service_area_t *area = smf_mbs_own_service_area();

    ogs_assert(json);
    if (config.snssai_info_list)
        cJSON_AddItemToObject(json, "sNssaiInfoList", cJSON_Duplicate(config.snssai_info_list, true));
    if (config.has_tmgi_range || config.num_of_shared)
        cJSON_AddItemToObject(json, "tmgiRangeList", build_tmgi_range_list());
    info = OpenAPI_mb_smf_info_parseFromJSON(json);
    ogs_assert(info);
    cJSON_Delete(json);

    if (area) {
        OpenAPI_mbs_service_area_t *api_area = ogs_sbi_build_mbs_service_area(area);

        info->tai_list = api_area->tai_list;
        api_area->tai_list = NULL;
        OpenAPI_mbs_service_area_free(api_area);
        ogs_mbs_service_area_free(area);
    }
    return info;
}

static void add_tmgi_range(cJSON *list, uint32_t first, uint32_t last, const ogs_plmn_id_t *plmn_id);

/* The TMGIs that this MB-SMF allocates, all those of its PLMN without a range, and the shared ones */
static cJSON *build_tmgi_range_list(void)
{
    cJSON *list = cJSON_CreateObject();
    ogs_plmn_id_t own;
    bool has_own = smf_tmgi_own_plmn(&own);
    uint32_t first, last;
    int i;

    ogs_assert(list);
    smf_mbs_nrf_tmgi_range(&first, &last);
    if (has_own)
        add_tmgi_range(list, first, last, &own);
    for (i = 0; i < config.num_of_shared; i++)
        if (config.shared[i].has_plmn_id || has_own)
            add_tmgi_range(list, config.shared[i].first, config.shared[i].last,
                    config.shared[i].has_plmn_id ? &config.shared[i].plmn_id : &own);
    return list;
}

static void add_tmgi_range(cJSON *list, uint32_t first, uint32_t last, const ogs_plmn_id_t *plmn_id)
{
    OpenAPI_tmgi_range_t *range = OpenAPI_tmgi_range_create(ogs_msprintf("%06X", first), ogs_msprintf("%06X", last),
            ogs_sbi_build_plmn_id((ogs_plmn_id_t *)plmn_id), smf_own_nid() ? ogs_strdup(smf_own_nid()) : NULL);
    char key[12];

    ogs_snprintf(key, sizeof(key), "%d", cJSON_GetArraySize(list) + 1);
    cJSON_AddItemToObject(list, key, OpenAPI_tmgi_range_convertToJSON(range));
    OpenAPI_tmgi_range_free(range);
}

/* === MBS sessions served ========================================================================================== */

static cJSON *build_session_list(void);
static ogs_sbi_mb_smf_info_t *own_mb_smf_info(void);
static cJSON *registered_session_list(const OpenAPI_mb_smf_info_t *info);
static void take_session_list(ogs_sbi_mb_smf_info_t *entry, cJSON *list);
static void patch_session(OpenAPI_patch_operation_e op, const char *key, cJSON *session);

void smf_mbs_nrf_session_created(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    /* TS 23.247 V19.3.0 clause 7.1.2: "when a Multicast MBS session is created and the MBS Session ID is not yet included
     * in the MB-SMF profile, the MB-SMF updates its profile towards the NRF with the MB Session ID" */
    if (!mbs_sess->service_type || ogs_strcasecmp(mbs_sess->service_type, "MULTICAST") != 0)
        return;

    mbs_sess->served = true;
    smf_mbs_nrf_sessions_changed();
}

void smf_mbs_nrf_sessions_changed(void)
{
    ogs_sbi_mb_smf_info_t *entry = own_mb_smf_info();
    cJSON *list = NULL, *before = NULL, *session = NULL;

    if (!entry)
        return;

    list = build_session_list();
    before = registered_session_list(entry->info);
    take_session_list(entry, list);

    if (!cJSON_GetArraySize(before)) {
        /* mbsSessionList is a map(1..N): it is not there without sessions */
        if (cJSON_GetArraySize(list))
            ogs_sbi_collocated_nf_patch(OpenAPI_patch_operation_add, SESSION_LIST_PATH, cJSON_Duplicate(list, true));
    } else if (!cJSON_GetArraySize(list)) {
        ogs_sbi_collocated_nf_patch(OpenAPI_patch_operation__remove, SESSION_LIST_PATH, NULL);
    } else {
        cJSON_ArrayForEach(session, list) {
            cJSON *old = cJSON_GetObjectItemCaseSensitive(before, session->string);

            if (!old || !cJSON_Compare(old, session, true))
                patch_session(OpenAPI_patch_operation_add, session->string, cJSON_Duplicate(session, true));
        }
        cJSON_ArrayForEach(session, before)
            if (!cJSON_GetObjectItemCaseSensitive(list, session->string))
                patch_session(OpenAPI_patch_operation__remove, session->string, NULL);
    }
    cJSON_Delete(list);
    cJSON_Delete(before);
}

static ogs_sbi_mb_smf_info_t *own_mb_smf_info(void)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_self()->collocated_instance;
    ogs_sbi_nf_info_t *nf_info = NULL;

    if (nf_instance)
        ogs_list_for_each(&nf_instance->nf_info_list, nf_info)
            if (nf_info->nf_type == OpenAPI_nf_type_MB_SMF)
                return &nf_info->mb_smf;
    return NULL;
}

static cJSON *registered_session_list(const OpenAPI_mb_smf_info_t *info)
{
    cJSON *list = cJSON_CreateObject();
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(list);
    OpenAPI_list_for_each(info->mbs_session_list, node) {
        OpenAPI_map_t *pair = node->data;

        cJSON_AddItemToObject(list, pair->key, OpenAPI_mbs_session_convertToJSON(pair->value));
    }
    return list;
}

static void take_session_list(ogs_sbi_mb_smf_info_t *entry, cJSON *list)
{
    cJSON *json = OpenAPI_mb_smf_info_convertToJSON(entry->info);

    ogs_assert(json);
    cJSON_DeleteItemFromObjectCaseSensitive(json, "mbsSessionList");
    if (cJSON_GetArraySize(list))
        cJSON_AddItemToObject(json, "mbsSessionList", cJSON_Duplicate(list, true));
    OpenAPI_mb_smf_info_free(entry->info);
    entry->info = OpenAPI_mb_smf_info_parseFromJSON(json);
    ogs_assert(entry->info);
    cJSON_Delete(json);
}

static void patch_session(OpenAPI_patch_operation_e op, const char *key, cJSON *session)
{
    char *path = ogs_msprintf(SESSION_LIST_PATH "/%s", key);

    ogs_assert(path);
    ogs_sbi_collocated_nf_patch(op, path, session);
    ogs_free(path);
}

/* The served sessions as mbsSessionList: the parts of a location dependent MBS session are the mbsAreaSessions of one
 * entry, whose key is the MBS session of the first of them. */
static cJSON *build_session_list(void)
{
    cJSON *list = cJSON_CreateObject();
    smf_mbs_sess_t *mbs_sess = NULL, *first = NULL;

    ogs_assert(list);
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        cJSON *session = NULL, *areas = NULL;
        char key[16];

        if (!mbs_sess->served)
            continue;
        ogs_list_for_each(&smf_self()->smf_mbs_sess_list, first)
            if (first->served && (first == mbs_sess || (first->tmgi && first->tmgi == mbs_sess->tmgi)))
                break;
        ogs_assert(first);
        ogs_snprintf(key, sizeof(key), "%d", (int)first->id);

        session = cJSON_GetObjectItemCaseSensitive(list, key);
        if (!session) {
            OpenAPI_mbs_session_id_t *id = OpenAPI_mbs_session_id_create(
                    mbs_sess->tmgi ? ogs_sbi_build_tmgi(mbs_sess->tmgi) : NULL,
                    mbs_sess->ssm ? ogs_sbi_build_ssm(mbs_sess->ssm) : NULL,
                    mbs_sess->mbs_session_id.nid ? ogs_strdup(mbs_sess->mbs_session_id.nid) : NULL);

            session = cJSON_AddObjectToObject(list, key);
            cJSON_AddItemToObject(session, "mbsSessionId", OpenAPI_mbs_session_id_convertToJSON(id));
            OpenAPI_mbs_session_id_free(id);
        }
        if (mbs_sess->location_dependent && mbs_sess->mbs_service_area) {
            OpenAPI_mbs_service_area_info_t *area = OpenAPI_mbs_service_area_info_create(
                    mbs_sess->area_session_id, ogs_sbi_build_mbs_service_area(mbs_sess->mbs_service_area));
            char area_key[8];

            areas = cJSON_GetObjectItemCaseSensitive(session, "mbsAreaSessions");
            if (!areas)
                areas = cJSON_AddObjectToObject(session, "mbsAreaSessions");
            ogs_snprintf(area_key, sizeof(area_key), "%u", mbs_sess->area_session_id);
            cJSON_AddItemToObject(areas, area_key, OpenAPI_mbs_service_area_info_convertToJSON(area));
            OpenAPI_mbs_service_area_info_free(area);
        }
    }
    return list;
}
