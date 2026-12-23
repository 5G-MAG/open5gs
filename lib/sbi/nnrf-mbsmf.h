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

#if !defined(OGS_SBI_INSIDE) && !defined(OGS_SBI_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_NNRF_MBSMF_H
#define OGS_NNRF_MBSMF_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * MbSmfInfo of the NF profile of an MB-SMF, from the nf_info of type MB_SMF and back.
 *
 * ogs_nnrf_build_mb_smf_info() returns an MbSmfInfo that owns all its strings; it is released with
 * OpenAPI_mb_smf_info_free(). ogs_nnrf_handle_mb_smf_info() adds an nf_info of type MB_SMF to the NF instance, with the key
 * (NULL: none) the MbSmfInfo has in the mbSmfInfoList.
 */
OpenAPI_mb_smf_info_t *ogs_nnrf_build_mb_smf_info(ogs_sbi_nf_info_t *nf_info);
bool ogs_nnrf_handle_mb_smf_info(
        ogs_sbi_nf_instance_t *nf_instance, const char *key, OpenAPI_mb_smf_info_t *MbSmfInfo);

/* The map(MbSmfInfo) of an NF profile: built from the MB_SMF nf_info of the NF instance, and released */
OpenAPI_list_t *ogs_nnrf_build_mb_smf_info_list(ogs_sbi_nf_instance_t *nf_instance);
void ogs_nnrf_free_mb_smf_info_list(OpenAPI_list_t *MbSmfInfoList);

/*
 * The key of an MbSmfInfo in the mbSmfInfoList of the profile of the NF instance: the key it was registered under, or, for one built
 * here, its position (1, 2, ...). Returned allocated.
 */
char *ogs_nnrf_mb_smf_info_key(ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_nf_info_t *nf_info);

/*
 * The mbsSessionList of an MbSmfInfo, as the entries kept (each MbsSession as its JSON text): an entry put in (replacing the one
 * with the key, if any) or taken out, and found. True when it was kept, or taken out.
 */
bool ogs_nnrf_mb_smf_keep_mbs_session(ogs_sbi_mb_smf_info_t *info, const char *key, const char *json);
bool ogs_nnrf_mb_smf_drop_mbs_session(ogs_sbi_mb_smf_info_t *info, const char *key);
const ogs_sbi_mbs_session_entry_t *ogs_nnrf_mb_smf_find_mbs_session(const ogs_sbi_mb_smf_info_t *info, const char *key);

/*
 * NFUpdate of the mbsSessionList (HTTP PATCH of the NF profile, one item): \p op is add, replace or remove; \p session_key names one
 * entry of the list, or is NULL for the whole list, which \p value (the JSON text of an MbsSession, or of the map of the list when
 * the whole list is meant; NULL for remove) then holds. Returns the request, to be released with ogs_sbi_request_free().
 */
ogs_sbi_request_t *ogs_nnrf_nfm_build_mb_smf_session_update_for(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_patch_operation_e op,
        const char *info_key, const char *session_key, const char *value);

/*
 * What the NRF does with the items of an NFUpdate that address /mbSmfInfoList: they are applied together or not at all, to the
 * MbSmfInfo of the NF instance with the key in the path. Returns 0 when they were applied (when \p commit is false: could be
 * applied, nothing is changed), and 0 when no item addresses the mbSmfInfoList; else the HTTP status to answer (400 for what this
 * NRF does not apply or what is not an MbsSession, 409 for a change of what is not there) with the reason in \p detail. The other
 * items are the caller's.
 */
int ogs_nnrf_handle_mb_smf_patch(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_list_t *PatchItemList, bool commit, const char **detail);
bool ogs_nnrf_is_mb_smf_info_list_path(const char *path);

/* The TAIs and the TAI ranges of an MbSmfInfo or an MbUpfInfo, which are those of an SmfInfo, as the model and as \p served */
OpenAPI_list_t *ogs_nnrf_build_served_tai_list(const ogs_sbi_smf_info_t *served);
OpenAPI_list_t *ogs_nnrf_build_served_tai_range_list(const ogs_sbi_smf_info_t *served);
bool ogs_nnrf_handle_served_tai(
        ogs_sbi_smf_info_t *served, OpenAPI_list_t *tai_list, OpenAPI_list_t *tai_range_list);

#ifdef __cplusplus
}
#endif

#endif /* OGS_NNRF_MBSMF_H */
