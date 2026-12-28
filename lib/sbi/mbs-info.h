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

#if !defined(OGS_SBI_INSIDE) && !defined(OGS_SBI_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_SBI_MBS_INFO_H
#define OGS_SBI_MBS_INFO_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ogs_sbi_nf_instance_s ogs_sbi_nf_instance_t;
typedef struct ogs_sbi_discovery_option_s ogs_sbi_discovery_option_t;

/* An entry of mbSmfInfoList and one of mbUpfInfoList of an NFProfile (TS 29.510 V19.8.0 clauses 6.1.6.2.85 and
 * 6.1.6.2.94), kept as received with the key that a later NFUpdate names it by. */
typedef struct ogs_sbi_mb_smf_info_s {
    char *key;
    OpenAPI_mb_smf_info_t *info;
} ogs_sbi_mb_smf_info_t;

typedef struct ogs_sbi_mb_upf_info_s {
    char *key;
    OpenAPI_mb_upf_info_t *info;
} ogs_sbi_mb_upf_info_t;

/* Whether the query parameters of an NF discovery (TS 29.510 V19.8.0 clause 6.2.3.2.3.1) match the entry */
bool ogs_sbi_mb_smf_info_is_matched(
        const OpenAPI_mb_smf_info_t *info, const ogs_sbi_discovery_option_t *discovery_option);
bool ogs_sbi_mb_upf_info_is_matched(
        const OpenAPI_mb_upf_info_t *info, const ogs_sbi_discovery_option_t *discovery_option);

/* The entry of an NF instance is added with a copy of \p info. NULL when the NF instance has no room for it. */
ogs_sbi_mb_smf_info_t *ogs_sbi_mb_smf_info_add(
        ogs_sbi_nf_instance_t *nf_instance, const char *key, const OpenAPI_mb_smf_info_t *info);
ogs_sbi_mb_upf_info_t *ogs_sbi_mb_upf_info_add(
        ogs_sbi_nf_instance_t *nf_instance, const char *key, const OpenAPI_mb_upf_info_t *info);

/* mbSmfInfoList and mbUpfInfoList of the NFProfile, from the NF instance and into it */
void ogs_sbi_mbs_info_to_nf_profile(ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_profile_t *NFProfile);
bool ogs_sbi_mbs_info_from_nf_profile(ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_profile_t *NFProfile);
void ogs_sbi_mbs_info_free_nf_profile(OpenAPI_nf_profile_t *NFProfile);

/* Whether one of the entries of an MB-SMF or an MB-UPF matches the query */
bool ogs_sbi_discovery_option_mbs_info_is_matched(
        ogs_sbi_nf_instance_t *nf_instance, const ogs_sbi_discovery_option_t *discovery_option);
/* Whether the AMF serves the TAI and every TAI of the list of the query */
bool ogs_sbi_discovery_option_amf_tais_are_matched(
        ogs_sbi_nf_instance_t *nf_instance, const ogs_sbi_discovery_option_t *discovery_option);

/* Whether the AMF serves the TAI: one without taiList and taiRangeList in its amfInfo serves any TAI of the network */
bool ogs_sbi_amf_serves_tai(ogs_sbi_nf_instance_t *nf_instance, const ogs_5gs_tai_t *tai);

/* Whether the MBS session IDs name the same MBS session: the same TMGI (with the same NID or none) or the same SSM */
bool ogs_sbi_mbs_session_id_is_equal(const OpenAPI_mbs_session_id_t *a, const OpenAPI_mbs_session_id_t *b);
/* Whether the MBS service area has the TAI, as such or as the TAI of one of its cells */
bool ogs_sbi_mbs_service_area_has_tai(const OpenAPI_mbs_service_area_t *area, const OpenAPI_tai_t *tai);

/* The query parameters of Query-MBS and Query-TAI-LIST in the discovery option */
void ogs_sbi_discovery_option_add_mbs_session_id(
        ogs_sbi_discovery_option_t *discovery_option, const OpenAPI_mbs_session_id_t *mbs_session_id);
void ogs_sbi_discovery_option_set_area_session_id(
        ogs_sbi_discovery_option_t *discovery_option, int area_session_id);
void ogs_sbi_discovery_option_add_tai(
        ogs_sbi_discovery_option_t *discovery_option, const OpenAPI_tai_t *tai);
/* Those present are set in \p hash: the query parameters of a request, or with a \p prefix its HTTP headers */
void ogs_sbi_discovery_option_set_mbs_params(
        const ogs_sbi_discovery_option_t *discovery_option, ogs_hash_t *hash, const char *prefix);
/* One of them, with the value \p v, which it takes */
void ogs_sbi_discovery_option_set_param(ogs_hash_t *hash, const char *prefix, const char *name, char *v);
/* Returns false when \p name is none of them */
bool ogs_sbi_discovery_option_parse_mbs_param(
        ogs_sbi_discovery_option_t *discovery_option, const char *name, char *v, bool *is_valid);
void ogs_sbi_discovery_option_free_mbs(ogs_sbi_discovery_option_t *discovery_option);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_MBS_INFO_H */
