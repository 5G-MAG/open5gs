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
 * The MbUpfInfo of the NF profile of an MB-UPF. Its S-NSSAIs with DNNs and its TAIs are those an SmfInfo has, and are kept
 * in the same structure (ogs_sbi_mb_upf_info_t.served); the MB-SMF service areas and the PFCP features are the MbUpfInfo's
 * own. The user plane interfaces (interfaceMbUpfInfoList) and the priority are not kept.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.94.
 */

#include "ogs-sbi.h"
#include "nnrf-mbsmf.h"
#include "nnrf-mbupf.h"

static OpenAPI_map_t *map_entry(int ordinal, void *value)
{
    char *key = ogs_msprintf("%d", ordinal);
    OpenAPI_map_t *entry;

    if (!key)
        return NULL;
    entry = OpenAPI_map_create(key, value);
    if (!entry)
        ogs_free(key);
    return entry;
}

static OpenAPI_list_t *build_s_nssai_upf_info_list(const ogs_sbi_smf_info_t *served)
{
    OpenAPI_list_t *list = NULL;
    int i, j;

    for (i = 0; i < served->num_of_slice; i++) {
        OpenAPI_list_t *dnn_list = NULL;
        OpenAPI_ext_snssai_t *s_nssai = NULL;
        OpenAPI_snssai_upf_info_item_t *item = NULL;

        /* the DNN list of an S-NSSAI is mandatory with at least one entry */
        if (served->slice[i].num_of_dnn == 0) {
            ogs_error("CHECK CONFIGURATION: No DNN for the MB-UPF S-NSSAI [SST:%d]", served->slice[i].s_nssai.sst);
            continue;
        }

        dnn_list = OpenAPI_list_create();
        ogs_assert(dnn_list);
        for (j = 0; j < served->slice[i].num_of_dnn; j++) {
            OpenAPI_dnn_upf_info_item_t *dnn = OpenAPI_dnn_upf_info_item_create(ogs_strdup(served->slice[i].dnn[j]),
                    NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);

            ogs_assert(dnn && dnn->dnn);
            OpenAPI_list_add(dnn_list, dnn);
        }

        s_nssai = ogs_sbi_snssai_ext_build(&served->slice[i].s_nssai, &served->slice[i].s_nssai_ext);
        ogs_assert(s_nssai);
        item = OpenAPI_snssai_upf_info_item_create(s_nssai, dnn_list, false, 0, NULL, false, 0);
        ogs_assert(item);

        if (!list) {
            list = OpenAPI_list_create();
            ogs_assert(list);
        }
        OpenAPI_list_add(list, item);
    }

    return list;
}

OpenAPI_mb_upf_info_t *ogs_nnrf_build_mb_upf_info(ogs_sbi_nf_info_t *nf_info)
{
    OpenAPI_mb_upf_info_t *MbUpfInfo = NULL;
    OpenAPI_list_t *s_nssai_list = NULL, *area_list = NULL;
    int i;

    ogs_assert(nf_info);
    ogs_assert(nf_info->nf_type == OpenAPI_nf_type_MB_UPF);

    s_nssai_list = build_s_nssai_upf_info_list(&nf_info->mb_upf.served);
    if (!s_nssai_list) {
        ogs_error("The MbUpfInfo needs at least one S-NSSAI");
        return NULL;
    }

    for (i = 0; i < nf_info->mb_upf.num_of_mb_smf_serving_area; i++) {
        if (!area_list) {
            area_list = OpenAPI_list_create();
            ogs_assert(area_list);
        }
        OpenAPI_list_add(area_list, ogs_strdup(nf_info->mb_upf.mb_smf_serving_area[i]));
    }

    MbUpfInfo = OpenAPI_mb_upf_info_create(
            s_nssai_list,
            area_list,
            NULL,
            ogs_nnrf_build_served_tai_list(&nf_info->mb_upf.served),
            ogs_nnrf_build_served_tai_range_list(&nf_info->mb_upf.served),
            false, 0,
            nf_info->mb_upf.supported_pfcp_features ? ogs_strdup(nf_info->mb_upf.supported_pfcp_features) : NULL);
    if (!MbUpfInfo)
        ogs_error("OpenAPI_mb_upf_info_create() failed");

    return MbUpfInfo;
}

OpenAPI_list_t *ogs_nnrf_build_mb_upf_info_list(ogs_sbi_nf_instance_t *nf_instance)
{
    OpenAPI_list_t *list = NULL;
    ogs_sbi_nf_info_t *nf_info = NULL;
    int ordinal = 0;

    ogs_assert(nf_instance);

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        OpenAPI_mb_upf_info_t *MbUpfInfo = NULL;
        OpenAPI_map_t *entry = NULL;

        if (nf_info->nf_type != OpenAPI_nf_type_MB_UPF)
            continue;

        MbUpfInfo = ogs_nnrf_build_mb_upf_info(nf_info);
        if (!MbUpfInfo)
            continue;
        entry = map_entry(++ordinal, MbUpfInfo);
        ogs_assert(entry);

        if (!list) {
            list = OpenAPI_list_create();
            ogs_assert(list);
        }
        OpenAPI_list_add(list, entry);
    }

    return list;
}

void ogs_nnrf_free_mb_upf_info_list(OpenAPI_list_t *MbUpfInfoList)
{
    OpenAPI_lnode_t *node = NULL;

    if (!MbUpfInfoList)
        return;

    OpenAPI_list_for_each(MbUpfInfoList, node) {
        OpenAPI_map_t *entry = node->data;

        if (!entry)
            continue;
        if (entry->value)
            OpenAPI_mb_upf_info_free(entry->value);
        if (entry->key)
            ogs_free(entry->key);
        OpenAPI_map_free(entry);
    }
    OpenAPI_list_free(MbUpfInfoList);
}

/* the PFCP features are two hexadecimal characters for each octet */
static bool is_pfcp_features(const char *text)
{
    size_t i;

    if (!text || text[0] == '\0' || strlen(text) % 2)
        return false;
    for (i = 0; text[i]; i++)
        if (!isxdigit((unsigned char)text[i]))
            return false;
    return true;
}

bool ogs_nnrf_handle_served_upf_snssai(ogs_sbi_smf_info_t *served, OpenAPI_list_t *items)
{
    OpenAPI_lnode_t *node = NULL, *node2 = NULL;

    OpenAPI_list_for_each(items, node) {
        OpenAPI_snssai_upf_info_item_t *item = node->data;
        int slice;

        if (!item || !item->s_nssai)
            continue;
        if (served->num_of_slice >= OGS_MAX_NUM_OF_SLICE) {
            ogs_error("OVERFLOW Slice [%d:%d]", served->num_of_slice, OGS_MAX_NUM_OF_SLICE);
            return false;
        }

        slice = served->num_of_slice;
        OpenAPI_list_for_each(item->dnn_upf_info_list, node2) {
            OpenAPI_dnn_upf_info_item_t *dnn = node2->data;

            if (!dnn || !dnn->dnn)
                continue;
            if (served->slice[slice].num_of_dnn >= OGS_MAX_NUM_OF_DNN) {
                ogs_error("OVERFLOW DNN [%d:%d]", served->slice[slice].num_of_dnn, OGS_MAX_NUM_OF_DNN);
                return false;
            }
            served->slice[slice].dnn[served->slice[slice].num_of_dnn] = ogs_strdup(dnn->dnn);
            if (!served->slice[slice].dnn[served->slice[slice].num_of_dnn]) {
                ogs_error("No memory for DNN");
                return false;
            }
            served->slice[slice].num_of_dnn++;
        }

        if (served->slice[slice].num_of_dnn == 0) {
            ogs_error("No DNN in the S-NSSAI of the UPF info");
            continue;
        }

        ogs_sbi_snssai_ext_parse(&served->slice[slice].s_nssai, &served->slice[slice].s_nssai_ext, item->s_nssai);
        served->num_of_slice++;
    }

    return true;
}

bool ogs_nnrf_handle_mb_upf_info(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_mb_upf_info_t *MbUpfInfo)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    ogs_sbi_smf_info_t *served = NULL;
    OpenAPI_lnode_t *node = NULL;
    bool rv = true;

    ogs_assert(nf_instance);
    ogs_assert(MbUpfInfo);

    nf_info = ogs_sbi_nf_info_add(&nf_instance->nf_info_list, OpenAPI_nf_type_MB_UPF);
    if (!nf_info) {
        ogs_error("Failed to add MB-UPF nfInfo");
        return false;
    }
    served = &nf_info->mb_upf.served;

    if (!ogs_nnrf_handle_served_upf_snssai(served, MbUpfInfo->s_nssai_mb_upf_info_list)) {
        rv = false;
        goto out;
    }

    OpenAPI_list_for_each(MbUpfInfo->mb_smf_serving_area, node) {
        const char *area = node->data;

        if (!area)
            continue;
        if (nf_info->mb_upf.num_of_mb_smf_serving_area >= OGS_SBI_MAX_NUM_OF_MB_SMF_SERVING_AREA) {
            ogs_error("OVERFLOW mbSmfServingArea [%d:%d]", nf_info->mb_upf.num_of_mb_smf_serving_area,
                    OGS_SBI_MAX_NUM_OF_MB_SMF_SERVING_AREA);
            rv = false;
            goto out;
        }
        nf_info->mb_upf.mb_smf_serving_area[nf_info->mb_upf.num_of_mb_smf_serving_area] = ogs_strdup(area);
        if (!nf_info->mb_upf.mb_smf_serving_area[nf_info->mb_upf.num_of_mb_smf_serving_area]) {
            ogs_error("No memory for mbSmfServingArea");
            rv = false;
            goto out;
        }
        nf_info->mb_upf.num_of_mb_smf_serving_area++;
    }

    if (!ogs_nnrf_handle_served_tai(served, MbUpfInfo->tai_list, MbUpfInfo->tai_range_list)) {
        rv = false;
        goto out;
    }

    if (MbUpfInfo->supported_pfcp_features) {
        if (is_pfcp_features(MbUpfInfo->supported_pfcp_features))
            nf_info->mb_upf.supported_pfcp_features = ogs_strdup(MbUpfInfo->supported_pfcp_features);
        else
            ogs_error("Invalid supportedPfcpFeatures [%s] of the MbUpfInfo", MbUpfInfo->supported_pfcp_features);
    }

out:
    if (rv == false) {
        ogs_sbi_nf_info_remove(&nf_instance->nf_info_list, nf_info);
        return false;
    }

    return true;
}
