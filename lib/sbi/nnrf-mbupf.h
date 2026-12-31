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

#ifndef OGS_NNRF_MBUPF_H
#define OGS_NNRF_MBUPF_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * MbUpfInfo of the NF profile of an MB-UPF, from the nf_info of type MB_UPF and back.
 *
 * ogs_nnrf_build_mb_upf_info() returns an MbUpfInfo that owns all its strings; it is released with
 * OpenAPI_mb_upf_info_free(); NULL when the nf_info has no S-NSSAI (the list is mandatory). ogs_nnrf_handle_mb_upf_info()
 * adds an nf_info of type MB_UPF to the NF instance.
 */
OpenAPI_mb_upf_info_t *ogs_nnrf_build_mb_upf_info(ogs_sbi_nf_info_t *nf_info);
bool ogs_nnrf_handle_mb_upf_info(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_mb_upf_info_t *MbUpfInfo);

/* The S-NSSAIs with their DNNs of an MbUpfInfo or an UpfInfo (sNssaiUpfInfoList), added to \p served; false on an overflow */
bool ogs_nnrf_handle_served_upf_snssai(ogs_sbi_smf_info_t *served, OpenAPI_list_t *items);

/* The map(MbUpfInfo) of an NF profile: built from the MB_UPF nf_info of the NF instance, and released */
OpenAPI_list_t *ogs_nnrf_build_mb_upf_info_list(ogs_sbi_nf_instance_t *nf_instance);
void ogs_nnrf_free_mb_upf_info_list(OpenAPI_list_t *MbUpfInfoList);

#ifdef __cplusplus
}
#endif

#endif /* OGS_NNRF_MBUPF_H */
