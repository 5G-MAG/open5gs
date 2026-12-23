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
 * OpenAPI_mb_smf_info_free(). ogs_nnrf_handle_mb_smf_info() adds an nf_info of type MB_SMF to the NF instance.
 */
OpenAPI_mb_smf_info_t *ogs_nnrf_build_mb_smf_info(ogs_sbi_nf_info_t *nf_info);
bool ogs_nnrf_handle_mb_smf_info(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_mb_smf_info_t *MbSmfInfo);

/* The map(MbSmfInfo) of an NF profile: built from the MB_SMF nf_info of the NF instance, and released */
OpenAPI_list_t *ogs_nnrf_build_mb_smf_info_list(ogs_sbi_nf_instance_t *nf_instance);
void ogs_nnrf_free_mb_smf_info_list(OpenAPI_list_t *MbSmfInfoList);

/* The TAIs and the TAI ranges of an MbSmfInfo or an MbUpfInfo, which are those of an SmfInfo, as the model and as \p served */
OpenAPI_list_t *ogs_nnrf_build_served_tai_list(const ogs_sbi_smf_info_t *served);
OpenAPI_list_t *ogs_nnrf_build_served_tai_range_list(const ogs_sbi_smf_info_t *served);
bool ogs_nnrf_handle_served_tai(
        ogs_sbi_smf_info_t *served, OpenAPI_list_t *tai_list, OpenAPI_list_t *tai_range_list);

#ifdef __cplusplus
}
#endif

#endif /* OGS_NNRF_MBSMF_H */
