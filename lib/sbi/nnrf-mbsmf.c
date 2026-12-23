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
 * The sessions currently served (mbsSessionList) are kept as they were registered (each MbsSession as its JSON text); the
 * MB-SMF of this library does not register them, as the list changes with every session and would need an NFUpdate of the
 * profile for each of them.
 * Basis: 3GPP TS 29.510 V19.8.0, clauses 6.1.6.2.2 and 6.1.6.2.85.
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

        s_nssai = OpenAPI_ext_snssai_create(served->slice[i].s_nssai.sst,
                ogs_s_nssai_sd_to_string(served->slice[i].s_nssai.sd), NULL, false, false);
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
                ogs_sbi_build_plmn_id(&plmn_id), NULL);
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

OpenAPI_list_t *ogs_nnrf_build_mb_smf_info_list(ogs_sbi_nf_instance_t *nf_instance)
{
    OpenAPI_list_t *list = NULL;
    ogs_sbi_nf_info_t *nf_info = NULL;
    int ordinal = 0;

    ogs_assert(nf_instance);

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        OpenAPI_mb_smf_info_t *MbSmfInfo = NULL;
        OpenAPI_map_t *entry = NULL;

        if (nf_info->nf_type != OpenAPI_nf_type_MB_SMF)
            continue;

        MbSmfInfo = ogs_nnrf_build_mb_smf_info(nf_info);
        ogs_assert(MbSmfInfo);
        entry = map_entry(++ordinal, MbSmfInfo);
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
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_mb_smf_info_t *MbSmfInfo)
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

        served->slice[slice].s_nssai.sst = item->s_nssai->sst;
        served->slice[slice].s_nssai.sd = ogs_s_nssai_sd_from_string(item->s_nssai->sd);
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
        ogs_sbi_mbs_session_entry_t *kept;
        cJSON *json;
        char *text;

        if (!entry || !entry->key || !session || !session->mbs_session_id)
            continue;
        json = OpenAPI_mbs_session_convertToJSON(session);
        text = json ? cJSON_PrintUnformatted(json) : NULL;
        if (json)
            cJSON_Delete(json);
        if (!text) {
            ogs_error("Failed to keep the MbsSession [%s]", entry->key);
            rv = false;
            goto out;
        }

        kept = ogs_realloc(nf_info->mb_smf.mbs_session,
                sizeof(*kept) * (nf_info->mb_smf.num_of_mbs_session + 1));
        if (!kept) {
            ogs_error("No memory for the MbsSession [%s]", entry->key);
            cJSON_free(text);
            rv = false;
            goto out;
        }
        nf_info->mb_smf.mbs_session = kept;
        kept = &nf_info->mb_smf.mbs_session[nf_info->mb_smf.num_of_mbs_session++];
        kept->key = ogs_strdup(entry->key);
        kept->json = ogs_strdup(text);
        cJSON_free(text);
    }

out:
    if (rv == false) {
        ogs_sbi_nf_info_remove(&nf_instance->nf_info_list, nf_info);
        return false;
    }

    return true;
}
