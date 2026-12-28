/*
 * Copyright (C) 2026 by 5G-MAG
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
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * The MbSmfInfo of the NF profile of an MB-SMF. Its S-NSSAIs with DNNs and its TAIs are those an SmfInfo has, and are
 * kept in the same structure (ogs_sbi_mb_smf_info_t.served); the TMGI ranges are the MbSmfInfo's own.
 * The sessions currently served (mbsSessionList) are kept as they were registered (each MbsSession as its JSON text). They
 * change with every session of the MB-SMF, so the MB-SMF does not register the list again for each change: it sends an NFUpdate
 * (HTTP PATCH of the NF profile) that adds, replaces or deletes one entry of the map (or the whole list, which has 1..N entries),
 * and the NRF applies it to what it keeps (ogs_nnrf_handle_mb_smf_patch()). The MbSmfInfo is addressed by the key it has in the
 * mbSmfInfoList.
 * Basis: 3GPP TS 29.510 V19.8.0, clauses 5.2.2.3.1B, 6.1.6.2.2 and 6.1.6.2.85.
 */

#include "ogs-sbi.h"
#include "nnrf-mbsmf.h"

/* the key of a map entry: a valid JSON string of at most 32 characters (the ordinal of the entry in the list) */
static char *map_key(int ordinal)
{
    return ogs_msprintf("%d", ordinal);
}

static OpenAPI_map_t *map_entry(int ordinal, void *value)
{
    char *key = map_key(ordinal);
    OpenAPI_map_t *entry;

    if (!key)
        return NULL;
    entry = OpenAPI_map_create(key, value);
    if (!entry)
        ogs_free(key);
    return entry;
}

static OpenAPI_list_t *build_s_nssai_info_list(const ogs_sbi_smf_info_t *served)
{
    OpenAPI_list_t *list = NULL;
    int i, j, ordinal = 0;

    for (i = 0; i < served->num_of_slice; i++) {
        OpenAPI_list_t *dnn_list = NULL;
        OpenAPI_ext_snssai_t *s_nssai = NULL;
        OpenAPI_snssai_mb_smf_info_item_t *item = NULL;
        OpenAPI_map_t *entry = NULL;

        /* dnnInfoList is mandatory with at least one entry */
        if (served->slice[i].num_of_dnn == 0) {
            ogs_error("CHECK CONFIGURATION: No DNN for the MB-SMF S-NSSAI [SST:%d]", served->slice[i].s_nssai.sst);
            continue;
        }

        dnn_list = OpenAPI_list_create();
        ogs_assert(dnn_list);
        for (j = 0; j < served->slice[i].num_of_dnn; j++) {
            OpenAPI_dnn_mb_smf_info_item_t *dnn =
                OpenAPI_dnn_mb_smf_info_item_create(ogs_strdup(served->slice[i].dnn[j]));
            ogs_assert(dnn && dnn->dnn);
            OpenAPI_list_add(dnn_list, dnn);
        }

        s_nssai = ogs_sbi_snssai_ext_build(&served->slice[i].s_nssai, &served->slice[i].s_nssai_ext);
        ogs_assert(s_nssai);
        item = OpenAPI_snssai_mb_smf_info_item_create(s_nssai, dnn_list);
        ogs_assert(item);
        entry = map_entry(++ordinal, item);
        ogs_assert(entry);

        if (!list) {
            list = OpenAPI_list_create();
            ogs_assert(list);
        }
        OpenAPI_list_add(list, entry);
    }

    return list;
}

static OpenAPI_list_t *build_tmgi_range_list(const ogs_sbi_mb_smf_info_t *info)
{
    OpenAPI_list_t *list = NULL;
    int i;

    for (i = 0; i < info->num_of_tmgi_range; i++) {
        OpenAPI_tmgi_range_t *range = NULL;
        OpenAPI_map_t *entry = NULL;
        ogs_plmn_id_t plmn_id = info->tmgi_range[i].plmn_id;

        range = OpenAPI_tmgi_range_create(
                ogs_uint24_to_0string(info->tmgi_range[i].start),
                ogs_uint24_to_0string(info->tmgi_range[i].end),
                ogs_sbi_build_plmn_id(&plmn_id),
                info->tmgi_range[i].nid[0] ? ogs_strdup(info->tmgi_range[i].nid) : NULL);
        ogs_assert(range && range->mbs_service_id_start && range->mbs_service_id_end && range->plmn_id);
        entry = map_entry(i + 1, range);
        ogs_assert(entry);

        if (!list) {
            list = OpenAPI_list_create();
            ogs_assert(list);
        }
        OpenAPI_list_add(list, entry);
    }

    return list;
}

OpenAPI_list_t *ogs_nnrf_build_served_tai_list(const ogs_sbi_smf_info_t *served)
{
    OpenAPI_list_t *list = NULL;
    int i;

    for (i = 0; i < served->num_of_nr_tai; i++) {
        OpenAPI_tai_t *tai = OpenAPI_tai_create(
                ogs_sbi_build_plmn_id((ogs_plmn_id_t *)&served->nr_tai[i].plmn_id),
                ogs_uint24_to_0string(served->nr_tai[i].tac), NULL);

        ogs_assert(tai && tai->plmn_id && tai->tac);
        if (!list) {
            list = OpenAPI_list_create();
            ogs_assert(list);
        }
        OpenAPI_list_add(list, tai);
    }

    return list;
}

OpenAPI_list_t *ogs_nnrf_build_served_tai_range_list(const ogs_sbi_smf_info_t *served)
{
    OpenAPI_list_t *list = NULL;
    int i, j;

    for (i = 0; i < served->num_of_nr_tai_range; i++) {
        OpenAPI_list_t *tac_ranges = NULL;
        OpenAPI_tai_range_t *range = NULL;

        /* tacRangeList is mandatory with at least one entry */
        if (served->nr_tai_range[i].num_of_tac_range == 0) {
            ogs_error("CHECK CONFIGURATION: No Start/End in TacRange");
            continue;
        }

        tac_ranges = OpenAPI_list_create();
        ogs_assert(tac_ranges);
        for (j = 0; j < served->nr_tai_range[i].num_of_tac_range; j++) {
            OpenAPI_tac_range_t *tac = OpenAPI_tac_range_create(
                    ogs_uint24_to_0string(served->nr_tai_range[i].start[j]),
                    ogs_uint24_to_0string(served->nr_tai_range[i].end[j]), NULL);

            ogs_assert(tac && tac->start && tac->end);
            OpenAPI_list_add(tac_ranges, tac);
        }

        range = OpenAPI_tai_range_create(
                ogs_sbi_build_plmn_id((ogs_plmn_id_t *)&served->nr_tai_range[i].plmn_id), tac_ranges, NULL);
        ogs_assert(range && range->plmn_id);

        if (!list) {
            list = OpenAPI_list_create();
            ogs_assert(list);
        }
        OpenAPI_list_add(list, range);
    }

    return list;
}

/* the mbsSessionList of the MbSmfInfo, from the MbsSession texts kept; an entry that is no MbsSession is left out */
static OpenAPI_list_t *build_mbs_session_list(const ogs_sbi_mb_smf_info_t *info)
{
    OpenAPI_list_t *list = NULL;
    int i;

    for (i = 0; i < info->num_of_mbs_session; i++) {
        cJSON *json = cJSON_Parse(info->mbs_session[i].json);
        OpenAPI_mbs_session_t *session = json ? OpenAPI_mbs_session_parseFromJSON(json) : NULL;
        OpenAPI_map_t *entry = NULL;

        if (json)
            cJSON_Delete(json);
        if (!session) {
            ogs_error("The MbsSession [%s] is not kept in a form that can be built again", info->mbs_session[i].key);
            continue;
        }
        entry = OpenAPI_map_create(ogs_strdup(info->mbs_session[i].key), session);
        ogs_assert(entry && entry->key);

        if (!list) {
            list = OpenAPI_list_create();
            ogs_assert(list);
        }
        OpenAPI_list_add(list, entry);
    }

    return list;
}

OpenAPI_mb_smf_info_t *ogs_nnrf_build_mb_smf_info(ogs_sbi_nf_info_t *nf_info)
{
    OpenAPI_mb_smf_info_t *MbSmfInfo = NULL;

    ogs_assert(nf_info);
    ogs_assert(nf_info->nf_type == OpenAPI_nf_type_MB_SMF);

    MbSmfInfo = OpenAPI_mb_smf_info_create(
            build_s_nssai_info_list(&nf_info->mb_smf.served),
            build_tmgi_range_list(&nf_info->mb_smf),
            ogs_nnrf_build_served_tai_list(&nf_info->mb_smf.served),
            ogs_nnrf_build_served_tai_range_list(&nf_info->mb_smf.served),
            build_mbs_session_list(&nf_info->mb_smf));
    if (!MbSmfInfo)
        ogs_error("OpenAPI_mb_smf_info_create() failed");

    return MbSmfInfo;
}

/* The key of an MbSmfInfo in the mbSmfInfoList of the profile built for the NF instance: the key it was registered under, else its position */
char *ogs_nnrf_mb_smf_info_key(ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_nf_info_t *nf_info)
{
    ogs_sbi_nf_info_t *other = NULL;
    int ordinal = 0;

    ogs_assert(nf_instance);
    ogs_assert(nf_info);
    ogs_assert(nf_info->nf_type == OpenAPI_nf_type_MB_SMF);

    if (nf_info->mb_smf.key)
        return ogs_strdup(nf_info->mb_smf.key);

    ogs_list_for_each(&nf_instance->nf_info_list, other) {
        if (other->nf_type != OpenAPI_nf_type_MB_SMF)
            continue;
        ordinal++;
        if (other == nf_info)
            break;
    }
    return map_key(ordinal);
}

OpenAPI_list_t *ogs_nnrf_build_mb_smf_info_list(ogs_sbi_nf_instance_t *nf_instance)
{
    OpenAPI_list_t *list = NULL;
    ogs_sbi_nf_info_t *nf_info = NULL;

    ogs_assert(nf_instance);

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        OpenAPI_mb_smf_info_t *MbSmfInfo = NULL;
        OpenAPI_map_t *entry = NULL;
        char *key = NULL;

        if (nf_info->nf_type != OpenAPI_nf_type_MB_SMF)
            continue;

        MbSmfInfo = ogs_nnrf_build_mb_smf_info(nf_info);
        ogs_assert(MbSmfInfo);
        key = ogs_nnrf_mb_smf_info_key(nf_instance, nf_info);
        ogs_assert(key);
        entry = OpenAPI_map_create(key, MbSmfInfo);
        ogs_assert(entry);

        if (!list) {
            list = OpenAPI_list_create();
            ogs_assert(list);
        }
        OpenAPI_list_add(list, entry);
    }

    return list;
}

void ogs_nnrf_free_mb_smf_info_list(OpenAPI_list_t *MbSmfInfoList)
{
    OpenAPI_lnode_t *node = NULL;

    if (!MbSmfInfoList)
        return;

    OpenAPI_list_for_each(MbSmfInfoList, node) {
        OpenAPI_map_t *entry = node->data;

        if (!entry)
            continue;
        if (entry->value)
            OpenAPI_mb_smf_info_free(entry->value);
        if (entry->key)
            ogs_free(entry->key);
        OpenAPI_map_free(entry);
    }
    OpenAPI_list_free(MbSmfInfoList);
}

/* The MbsSession as the text it is kept in, to be released with cJSON_free() */
static char *mbs_session_text(OpenAPI_mbs_session_t *session)
{
    cJSON *json = OpenAPI_mbs_session_convertToJSON(session);
    char *text = json ? cJSON_PrintUnformatted(json) : NULL;

    if (json)
        cJSON_Delete(json);
    return text;
}

/* An entry of the sessions kept: added, or its MbsSession replaced when the key is there already */
static bool entries_set(ogs_sbi_mbs_session_entry_t **entries, int *num, const char *key, const char *json)
{
    ogs_sbi_mbs_session_entry_t *kept;
    char *copy = ogs_strdup(json);
    int i;

    if (!copy)
        return false;
    for (i = 0; i < *num; i++) {
        if (strcmp((*entries)[i].key, key) == 0) {
            ogs_free((*entries)[i].json);
            (*entries)[i].json = copy;
            return true;
        }
    }

    kept = ogs_realloc(*entries, sizeof(*kept) * (*num + 1));
    if (!kept) {
        ogs_free(copy);
        return false;
    }
    *entries = kept;
    kept[*num].key = ogs_strdup(key);
    kept[*num].json = copy;
    if (!kept[*num].key) {
        ogs_free(copy);
        return false;
    }
    (*num)++;
    return true;
}

static bool entries_remove(ogs_sbi_mbs_session_entry_t **entries, int *num, const char *key)
{
    int i;

    for (i = 0; i < *num; i++) {
        if (strcmp((*entries)[i].key, key) != 0)
            continue;
        ogs_free((*entries)[i].key);
        ogs_free((*entries)[i].json);
        memmove(&(*entries)[i], &(*entries)[i + 1], sizeof(**entries) * (*num - i - 1));
        (*num)--;
        if (*num == 0) {
            ogs_free(*entries);
            *entries = NULL;
        }
        return true;
    }
    return false;
}

static void entries_free(ogs_sbi_mbs_session_entry_t **entries, int *num)
{
    int i;

    for (i = 0; i < *num; i++) {
        ogs_free((*entries)[i].key);
        ogs_free((*entries)[i].json);
    }
    if (*entries)
        ogs_free(*entries);
    *entries = NULL;
    *num = 0;
}

static bool entries_copy(const ogs_sbi_mbs_session_entry_t *from, int num,
        ogs_sbi_mbs_session_entry_t **entries, int *kept)
{
    int i;

    *entries = NULL;
    *kept = 0;
    for (i = 0; i < num; i++) {
        if (!entries_set(entries, kept, from[i].key, from[i].json)) {
            entries_free(entries, kept);
            return false;
        }
    }
    return true;
}

bool ogs_nnrf_mb_smf_keep_mbs_session(ogs_sbi_mb_smf_info_t *info, const char *key, const char *json)
{
    ogs_assert(info);
    ogs_assert(key);
    ogs_assert(json);

    return entries_set(&info->mbs_session, &info->num_of_mbs_session, key, json);
}

bool ogs_nnrf_mb_smf_drop_mbs_session(ogs_sbi_mb_smf_info_t *info, const char *key)
{
    ogs_assert(info);
    ogs_assert(key);

    return entries_remove(&info->mbs_session, &info->num_of_mbs_session, key);
}

const ogs_sbi_mbs_session_entry_t *ogs_nnrf_mb_smf_find_mbs_session(const ogs_sbi_mb_smf_info_t *info, const char *key)
{
    int i;

    ogs_assert(info);
    ogs_assert(key);

    for (i = 0; i < info->num_of_mbs_session; i++)
        if (strcmp(info->mbs_session[i].key, key) == 0)
            return &info->mbs_session[i];
    return NULL;
}

/* a TMGI range limit is six hexadecimal digits, TS 29.510 V19.8.0 clause 6.1.6.2.86 */
static bool parse_service_id(const char *text, ogs_uint24_t *id)
{
    int i;

    if (!text || strlen(text) != 6)
        return false;
    for (i = 0; i < 6; i++)
        if (!isxdigit((unsigned char)text[i]))
            return false;
    *id = ogs_uint24_from_string_hexadecimal(text);
    return true;
}

/* The TAIs and the TAI ranges of an MbSmfInfo or MbUpfInfo into \p served. Returns false on an overflow. */
bool ogs_nnrf_handle_served_tai(ogs_sbi_smf_info_t *served, OpenAPI_list_t *tai_list, OpenAPI_list_t *tai_range_list)
{
    OpenAPI_lnode_t *node = NULL, *node2 = NULL;

    OpenAPI_list_for_each(tai_list, node) {
        OpenAPI_tai_t *tai = node->data;

        if (!tai || !tai->plmn_id || !tai->tac)
            continue;
        if (served->num_of_nr_tai >= OGS_MAX_NUM_OF_TAI) {
            ogs_error("OVERFLOW TAI [%d:%d]", served->num_of_nr_tai, OGS_MAX_NUM_OF_TAI);
            return false;
        }
        ogs_sbi_parse_plmn_id(&served->nr_tai[served->num_of_nr_tai].plmn_id, tai->plmn_id);
        served->nr_tai[served->num_of_nr_tai].tac = ogs_uint24_from_string_hexadecimal(tai->tac);
        served->num_of_nr_tai++;
    }

    OpenAPI_list_for_each(tai_range_list, node) {
        OpenAPI_tai_range_t *range = node->data;
        int r = served->num_of_nr_tai_range;

        if (!range || !range->plmn_id || !range->tac_range_list)
            continue;
        if (r >= OGS_MAX_NUM_OF_TAI) {
            ogs_error("OVERFLOW TaiRangeItem [%d:%d]", r, OGS_MAX_NUM_OF_TAI);
            return false;
        }
        ogs_sbi_parse_plmn_id(&served->nr_tai_range[r].plmn_id, range->plmn_id);

        OpenAPI_list_for_each(range->tac_range_list, node2) {
            OpenAPI_tac_range_t *tac = node2->data;
            int t = served->nr_tai_range[r].num_of_tac_range;

            if (!tac || !tac->start || !tac->end)
                continue;
            if (t >= OGS_MAX_NUM_OF_TAI) {
                ogs_error("OVERFLOW TAI [%d:%d]", t, OGS_MAX_NUM_OF_TAI);
                return false;
            }
            served->nr_tai_range[r].start[t] = ogs_uint24_from_string_hexadecimal(tac->start);
            served->nr_tai_range[r].end[t] = ogs_uint24_from_string_hexadecimal(tac->end);
            served->nr_tai_range[r].num_of_tac_range++;
        }
        served->num_of_nr_tai_range++;
    }

    return true;
}

bool ogs_nnrf_handle_mb_smf_info(
        ogs_sbi_nf_instance_t *nf_instance, const char *key, OpenAPI_mb_smf_info_t *MbSmfInfo)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    ogs_sbi_smf_info_t *served = NULL;
    OpenAPI_lnode_t *node = NULL, *node2 = NULL;
    bool rv = true;

    ogs_assert(nf_instance);
    ogs_assert(MbSmfInfo);

    nf_info = ogs_sbi_nf_info_add(&nf_instance->nf_info_list, OpenAPI_nf_type_MB_SMF);
    if (!nf_info) {
        ogs_error("Failed to add MB-SMF nfInfo");
        return false;
    }
    served = &nf_info->mb_smf.served;
    if (key)
        nf_info->mb_smf.key = ogs_strdup(key);

    OpenAPI_list_for_each(MbSmfInfo->s_nssai_info_list, node) {
        OpenAPI_map_t *entry = node->data;
        OpenAPI_snssai_mb_smf_info_item_t *item = entry ? entry->value : NULL;
        int slice;

        if (!item || !item->s_nssai)
            continue;
        if (served->num_of_slice >= OGS_MAX_NUM_OF_SLICE) {
            ogs_error("OVERFLOW Slice [%d:%d]", served->num_of_slice, OGS_MAX_NUM_OF_SLICE);
            rv = false;
            goto out;
        }

        slice = served->num_of_slice;
        OpenAPI_list_for_each(item->dnn_info_list, node2) {
            OpenAPI_dnn_mb_smf_info_item_t *dnn = node2->data;

            if (!dnn || !dnn->dnn)
                continue;
            if (served->slice[slice].num_of_dnn >= OGS_MAX_NUM_OF_DNN) {
                ogs_error("OVERFLOW DNN [%d:%d]", served->slice[slice].num_of_dnn, OGS_MAX_NUM_OF_DNN);
                rv = false;
                goto out;
            }
            served->slice[slice].dnn[served->slice[slice].num_of_dnn] = ogs_strdup(dnn->dnn);
            if (!served->slice[slice].dnn[served->slice[slice].num_of_dnn]) {
                ogs_error("No memory for DNN");
                rv = false;
                goto out;
            }
            served->slice[slice].num_of_dnn++;
        }

        if (served->slice[slice].num_of_dnn == 0) {
            ogs_error("No DNN in the MbSmfInfo S-NSSAI");
            continue;
        }

        ogs_sbi_snssai_ext_parse(&served->slice[slice].s_nssai, &served->slice[slice].s_nssai_ext, item->s_nssai);
        served->num_of_slice++;
    }

    OpenAPI_list_for_each(MbSmfInfo->tmgi_range_list, node) {
        OpenAPI_map_t *entry = node->data;
        OpenAPI_tmgi_range_t *range = entry ? entry->value : NULL;
        int n = nf_info->mb_smf.num_of_tmgi_range;

        if (!range || !range->plmn_id)
            continue;
        if (n >= OGS_SBI_MAX_NUM_OF_TMGI_RANGE) {
            ogs_error("OVERFLOW TmgiRange [%d:%d]", n, OGS_SBI_MAX_NUM_OF_TMGI_RANGE);
            rv = false;
            goto out;
        }
        if (!parse_service_id(range->mbs_service_id_start, &nf_info->mb_smf.tmgi_range[n].start) ||
                !parse_service_id(range->mbs_service_id_end, &nf_info->mb_smf.tmgi_range[n].end)) {
            ogs_error("Invalid MBS Service ID in a TmgiRange");
            continue;
        }
        ogs_sbi_parse_plmn_id(&nf_info->mb_smf.tmgi_range[n].plmn_id, range->plmn_id);
        memset(nf_info->mb_smf.tmgi_range[n].nid, 0, sizeof(nf_info->mb_smf.tmgi_range[n].nid));
        if (range->nid) {
            if (strlen(range->nid) >= sizeof(nf_info->mb_smf.tmgi_range[n].nid)) {
                ogs_error("Invalid NID in a TmgiRange");
                continue;
            }
            ogs_cpystrn(nf_info->mb_smf.tmgi_range[n].nid, range->nid, sizeof(nf_info->mb_smf.tmgi_range[n].nid));
        }
        nf_info->mb_smf.num_of_tmgi_range++;
    }

    if (!ogs_nnrf_handle_served_tai(served, MbSmfInfo->tai_list, MbSmfInfo->tai_range_list)) {
        rv = false;
        goto out;
    }

    /* the MBS sessions currently served, each with its MBS session ID (mandatory) and the MBS service areas of its area sessions */
    OpenAPI_list_for_each(MbSmfInfo->mbs_session_list, node) {
        OpenAPI_map_t *entry = node->data;
        OpenAPI_mbs_session_t *session = entry ? entry->value : NULL;
        char *text;

        if (!entry || !entry->key || !session || !session->mbs_session_id)
            continue;
        text = mbs_session_text(session);
        if (!text || !entries_set(&nf_info->mb_smf.mbs_session, &nf_info->mb_smf.num_of_mbs_session, entry->key, text)) {
            ogs_error("Failed to keep the MbsSession [%s]", entry->key);
            if (text)
                cJSON_free(text);
            rv = false;
            goto out;
        }
        cJSON_free(text);
    }

out:
    if (rv == false) {
        ogs_sbi_nf_info_remove(&nf_instance->nf_info_list, nf_info);
        return false;
    }

    return true;
}

/*
 * NFUpdate of the mbsSessionList: the PATCH an MB-SMF sends and the NRF applies.
 *
 * The paths are JSON pointers (IETF RFC 6901): /mbSmfInfoList/{key of the MbSmfInfo}/mbsSessionList for the whole list and
 * .../mbsSessionList/{key of the MbsSession} for one entry; in a key "~" is written "~0" and "/" is written "~1".
 * Basis: 3GPP TS 29.510 V19.8.0, clause 5.2.2.3.1B.
 */
#define PATH_MB_SMF_INFO_LIST   "mbSmfInfoList"
#define PATH_MBS_SESSION_LIST   "mbsSessionList"
#define MBS_SESSION_KEY_MAX     32

/* a path token of a key: "~" and "/" escaped */
static char *pointer_token(const char *key)
{
    size_t n = 0;
    const char *c;
    char *token, *t;

    for (c = key; *c; c++)
        n += (*c == '~' || *c == '/') ? 2 : 1;
    token = ogs_malloc(n + 1);
    if (!token)
        return NULL;
    for (c = key, t = token; *c; c++) {
        if (*c == '~') {
            *t++ = '~';
            *t++ = '0';
        } else if (*c == '/') {
            *t++ = '~';
            *t++ = '1';
        } else {
            *t++ = *c;
        }
    }
    *t = '\0';
    return token;
}

/* The tokens of a JSON pointer, unescaped, into \p token (at most \p max, each to be freed). Returns their number, or -1 when
 * the path is no JSON pointer or has more tokens than \p max. */
static int split_pointer(const char *path, char **token, int max)
{
    int n = 0;
    const char *c = path;

    if (!path || path[0] != '/')
        return -1;
    while (*c == '/') {
        const char *end = ++c;
        char *t, *w;

        while (*end && *end != '/')
            end++;
        if (n >= max) {
            while (n > 0)
                ogs_free(token[--n]);
            return -1;
        }
        t = ogs_malloc(end - c + 1);
        if (!t) {
            while (n > 0)
                ogs_free(token[--n]);
            return -1;
        }
        for (w = t; c < end; c++) {
            if (*c == '~' && c[1] == '0') {
                *w++ = '~';
                c++;
            } else if (*c == '~' && c[1] == '1') {
                *w++ = '/';
                c++;
            } else {
                *w++ = *c;
            }
        }
        *w = '\0';
        token[n++] = t;
    }
    return n;
}

bool ogs_nnrf_is_mb_smf_info_list_path(const char *path)
{
    size_t n = strlen("/" PATH_MB_SMF_INFO_LIST);

    return path && strncmp(path, "/" PATH_MB_SMF_INFO_LIST, n) == 0 && (path[n] == '\0' || path[n] == '/');
}

/* The sessions of one MbSmfInfo as an NFUpdate works on them: a copy, put in place when the whole request is accepted */
typedef struct mb_smf_work_s {
    ogs_sbi_nf_info_t *nf_info;
    char *key;
    ogs_sbi_mbs_session_entry_t *entry;
    int num;
} mb_smf_work_t;

/* The MbsSession of a value of the PATCH, as the text it is kept in; NULL when the value is not an MbsSession (the mbsSessionId is mandatory) */
static char *mbs_session_value(cJSON *json)
{
    OpenAPI_mbs_session_t *session = NULL;
    char *text = NULL;

    if (!cJSON_IsObject(json))
        return NULL;
    session = OpenAPI_mbs_session_parseFromJSON(json);
    if (!session)
        return NULL;
    if (session->mbs_session_id)
        text = mbs_session_text(session);
    OpenAPI_mbs_session_free(session);
    return text;
}

static bool session_key_valid(const char *key)
{
    size_t n = key ? strlen(key) : 0;

    return n >= 1 && n <= MBS_SESSION_KEY_MAX;
}

/* add and replace of the whole mbsSessionList, and remove of it */
static int apply_to_list(mb_smf_work_t *work, const OpenAPI_patch_item_t *item, const char **detail)
{
    ogs_sbi_mbs_session_entry_t *entry = NULL;
    int num = 0;
    cJSON *member;

    if (item->op == OpenAPI_patch_operation__remove) {
        if (work->num == 0) {
            *detail = "The MbSmfInfo has no mbsSessionList to delete";
            return OGS_SBI_HTTP_STATUS_CONFLICT;
        }
        entries_free(&work->entry, &work->num);
        return 0;
    }

    if (item->op != OpenAPI_patch_operation_add && item->op != OpenAPI_patch_operation_replace) {
        *detail = "Only add, replace and remove are applied to mbsSessionList";
        return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
    }
    if (item->op == OpenAPI_patch_operation_replace && work->num == 0) {
        *detail = "The MbSmfInfo has no mbsSessionList to replace";
        return OGS_SBI_HTTP_STATUS_CONFLICT;
    }
    if (!item->value || !cJSON_IsObject(item->value->json) || !item->value->json->child) {
        *detail = "The value of mbsSessionList is a map of at least one MbsSession";
        return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
    }

    cJSON_ArrayForEach(member, item->value->json) {
        char *text;
        bool ok;

        if (!session_key_valid(member->string)) {
            *detail = "The key of an MbsSession is a string of 1 to 32 characters";
            entries_free(&entry, &num);
            return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        }
        text = mbs_session_value(member);
        if (!text) {
            *detail = "The value of mbsSessionList holds what is not an MbsSession";
            entries_free(&entry, &num);
            return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        }
        ok = entries_set(&entry, &num, member->string, text);
        cJSON_free(text);
        if (!ok) {
            *detail = "No memory for the MbsSession";
            entries_free(&entry, &num);
            return OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR;
        }
    }

    entries_free(&work->entry, &work->num);
    work->entry = entry;
    work->num = num;
    return 0;
}

static bool work_has(const mb_smf_work_t *work, const char *key)
{
    int i;

    for (i = 0; i < work->num; i++)
        if (strcmp(work->entry[i].key, key) == 0)
            return true;
    return false;
}

/* add, replace and remove of one entry of the mbsSessionList */
static int apply_to_member(mb_smf_work_t *work, const OpenAPI_patch_item_t *item, const char *key, const char **detail)
{
    char *text;
    bool ok;

    if (!session_key_valid(key)) {
        *detail = "The key of an MbsSession is a string of 1 to 32 characters";
        return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
    }

    if (item->op == OpenAPI_patch_operation__remove) {
        if (!entries_remove(&work->entry, &work->num, key)) {
            *detail = "The mbsSessionList has no such MbsSession to delete";
            return OGS_SBI_HTTP_STATUS_CONFLICT;
        }
        return 0;
    }

    if (item->op != OpenAPI_patch_operation_add && item->op != OpenAPI_patch_operation_replace) {
        *detail = "Only add, replace and remove are applied to mbsSessionList";
        return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
    }
    /* an entry is added to a list that exists, and replaces one that does exist (IETF RFC 6902 clauses 4.1 and 4.3) */
    if (work->num == 0) {
        *detail = "The MbSmfInfo has no mbsSessionList to put the MbsSession in";
        return OGS_SBI_HTTP_STATUS_CONFLICT;
    }
    if (item->op == OpenAPI_patch_operation_replace && !work_has(work, key)) {
        *detail = "The mbsSessionList has no such MbsSession to replace";
        return OGS_SBI_HTTP_STATUS_CONFLICT;
    }
    if (!item->value) {
        *detail = "No value for the MbsSession";
        return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
    }
    text = mbs_session_value(item->value->json);
    if (!text) {
        *detail = "The value is not an MbsSession";
        return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
    }
    ok = entries_set(&work->entry, &work->num, key, text);
    cJSON_free(text);
    if (!ok) {
        *detail = "No memory for the MbsSession";
        return OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR;
    }
    return 0;
}

static int apply_item(mb_smf_work_t *work, int num_of_work, const OpenAPI_patch_item_t *item, const char **detail)
{
    char *token[5];
    int count, i, status;
    mb_smf_work_t *target = NULL;

    count = split_pointer(item->path, token, 5);
    if (count < 3 || count > 4 || strcmp(token[0], PATH_MB_SMF_INFO_LIST) != 0 || strcmp(token[2], PATH_MBS_SESSION_LIST) != 0) {
        *detail = "Of the mbSmfInfoList only the mbsSessionList of an MbSmfInfo can be updated";
        status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        goto out;
    }

    for (i = 0; i < num_of_work; i++) {
        if (strcmp(work[i].key, token[1]) == 0) {
            target = &work[i];
            break;
        }
    }
    if (!target) {
        *detail = "The profile has no such MbSmfInfo";
        status = OGS_SBI_HTTP_STATUS_CONFLICT;
        goto out;
    }

    status = count == 3 ? apply_to_list(target, item, detail) : apply_to_member(target, item, token[3], detail);

out:
    for (i = 0; i < count && i < 5; i++)
        ogs_free(token[i]);
    return status;
}

int ogs_nnrf_handle_mb_smf_patch(ogs_sbi_nf_instance_t *nf_instance, OpenAPI_list_t *PatchItemList, bool commit, const char **detail)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    OpenAPI_lnode_t *node = NULL;
    mb_smf_work_t *work = NULL;
    const char *why = NULL;
    int num = 0, status = 0, i;

    ogs_assert(nf_instance);

    if (detail)
        *detail = NULL;

    OpenAPI_list_for_each(PatchItemList, node) {
        const OpenAPI_patch_item_t *item = node->data;

        if (!item || !ogs_nnrf_is_mb_smf_info_list_path(item->path))
            continue;

        if (!work) {
            ogs_list_for_each(&nf_instance->nf_info_list, nf_info)
                if (nf_info->nf_type == OpenAPI_nf_type_MB_SMF)
                    num++;
            work = ogs_calloc(num ? num : 1, sizeof(*work));
            ogs_assert(work);
            num = 0;
            ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
                if (nf_info->nf_type != OpenAPI_nf_type_MB_SMF)
                    continue;
                work[num].nf_info = nf_info;
                work[num].key = ogs_nnrf_mb_smf_info_key(nf_instance, nf_info);
                if (!work[num].key || !entries_copy(nf_info->mb_smf.mbs_session, nf_info->mb_smf.num_of_mbs_session,
                            &work[num].entry, &work[num].num)) {
                    why = "No memory for the MbSmfInfo";
                    status = OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR;
                    num++;
                    break;
                }
                num++;
            }
            if (status)
                break;
        }

        status = apply_item(work, num, item, &why);
        if (status)
            break;
    }

    if (!status && commit) {
        for (i = 0; i < num; i++) {
            ogs_sbi_mb_smf_info_t *info = &work[i].nf_info->mb_smf;

            entries_free(&info->mbs_session, &info->num_of_mbs_session);
            info->mbs_session = work[i].entry;
            info->num_of_mbs_session = work[i].num;
            work[i].entry = NULL;
            work[i].num = 0;
        }
    }

    for (i = 0; i < num; i++) {
        entries_free(&work[i].entry, &work[i].num);
        if (work[i].key)
            ogs_free(work[i].key);
    }
    if (work)
        ogs_free(work);

    if (status && detail)
        *detail = why;
    return status;
}

ogs_sbi_request_t *ogs_nnrf_nfm_build_mb_smf_session_update_for(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_patch_operation_e op,
        const char *info_key, const char *session_key, const char *value)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_list_t *PatchItemList = NULL;
    OpenAPI_patch_item_t *item = NULL;
    OpenAPI_any_type_t *any = NULL;
    char *info_token = NULL, *session_token = NULL, *path = NULL;

    ogs_assert(nf_instance);
    ogs_assert(nf_instance->id);
    ogs_assert(info_key);
    ogs_assert(op == OpenAPI_patch_operation__remove || value);

    info_token = pointer_token(info_key);
    session_token = session_key ? pointer_token(session_key) : NULL;
    if (!info_token || (session_key && !session_token)) {
        ogs_error("No memory for the path of the NFUpdate");
        goto end;
    }
    path = session_key ?
        ogs_msprintf("/" PATH_MB_SMF_INFO_LIST "/%s/" PATH_MBS_SESSION_LIST "/%s", info_token, session_token) :
        ogs_msprintf("/" PATH_MB_SMF_INFO_LIST "/%s/" PATH_MBS_SESSION_LIST, info_token);
    ogs_assert(path);

    if (value) {
        cJSON *json = cJSON_Parse(value);

        if (!json) {
            ogs_error("The value of the NFUpdate is no JSON");
            goto end;
        }
        any = OpenAPI_any_type_create(json);
        cJSON_Delete(json);
        ogs_assert(any);
    }

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_PATCH;
    message.h.service.name = OpenAPI_service_name_ToString(OpenAPI_service_name_nnrf_nfm);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_NF_INSTANCES;
    message.h.resource.component[1] = nf_instance->id;
    message.http.content_type = (char *)OGS_SBI_CONTENT_PATCH_TYPE;

    PatchItemList = OpenAPI_list_create();
    ogs_assert(PatchItemList);
    item = OpenAPI_patch_item_create(op, path, NULL, false, any);
    ogs_assert(item);
    path = NULL;
    any = NULL;
    OpenAPI_list_add(PatchItemList, item);
    message.PatchItemList = PatchItemList;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

end:
    if (item)
        OpenAPI_patch_item_free(item);
    if (PatchItemList)
        OpenAPI_list_free(PatchItemList);
    if (any)
        OpenAPI_any_type_free(any);
    if (path)
        ogs_free(path);
    if (info_token)
        ogs_free(info_token);
    if (session_token)
        ogs_free(session_token);

    return request;
}
