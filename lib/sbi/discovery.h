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

#ifndef OGS_SBI_DISCOVERY_H
#define OGS_SBI_DISCOVERY_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ogs_sbi_nf_instance_s ogs_sbi_nf_instance_t;
typedef struct ogs_sbi_nf_service_s ogs_sbi_nf_service_t;
typedef struct ogs_sbi_discovery_option_s ogs_sbi_discovery_option_t;

/* === Query parameters === */

/* Sets them in \p hash: the query, or the headers with that \p prefix */
void ogs_sbi_discovery_option_set_more_params(
        const ogs_sbi_discovery_option_t *discovery_option,
        ogs_hash_t *hash, const char *prefix);
/* Returns false when \p name is none of them */
bool ogs_sbi_discovery_option_parse_more_param(
        ogs_sbi_discovery_option_t *discovery_option,
        const char *name, char *v, bool *is_valid);
/* For the SCP: \p name without the prefix of the header */
void ogs_sbi_discovery_option_add_other_param(
        ogs_sbi_discovery_option_t *discovery_option,
        const char *name, char *v);
void ogs_sbi_discovery_option_free_more(
        ogs_sbi_discovery_option_t *discovery_option);

void ogs_sbi_discovery_option_set_preferred_locality(
        ogs_sbi_discovery_option_t *discovery_option, const char *locality);
void ogs_sbi_discovery_option_add_preferred_features(
        ogs_sbi_discovery_option_t *discovery_option,
        OpenAPI_service_name_e service_name, const char *features);

/* === What an NF instance must have === */

bool ogs_sbi_discovery_option_features_are_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option);
bool ogs_sbi_discovery_option_amf_set_is_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option);

/* === What an NF instance should have === */

/* From the one that decides the most to the one that decides the least */
typedef enum {
    OGS_SBI_PREFERENCE_NF_INSTANCES,
    OGS_SBI_PREFERENCE_TAI,
    OGS_SBI_PREFERENCE_FEATURES,
    OGS_SBI_PREFERENCE_COLLOCATED_NF_TYPES,
    OGS_SBI_PREFERENCE_LOCALITY,
    OGS_SBI_NUM_OF_PREFERENCE
} ogs_sbi_preference_e;

bool ogs_sbi_preference_is_present(
        const ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_preference_e preference);
bool ogs_sbi_preference_is_matched(ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_preference_e preference);

/* === Selection by priority and capacity === */

typedef struct ogs_sbi_candidate_s {
    void *item;
    int priority;
    int info_priority;      /* Among those with the same priority */
    int capacity;
} ogs_sbi_candidate_t;

/* The item that the random number selects, or NULL if there are none */
void *ogs_sbi_candidate_select(
        const ogs_sbi_candidate_t *candidates, int num, uint32_t random);

/* An NF instance, by what it registered for the services of the option */
void ogs_sbi_candidate_from_nf_instance(ogs_sbi_candidate_t *candidate,
        ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option);

/*
 * Leaves first, and returns how many they are, the NF instances that have what
 * is preferred, up to \p last; if none has a preference, this is ignored
 */
int ogs_sbi_candidate_prefer(ogs_sbi_candidate_t *candidates, int num,
        const ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_preference_e last);

/*
 * The service instance with that name, and that version if it is not NULL. It
 * is the same one for as long as the NF instance does not change them.
 */
ogs_sbi_nf_service_t *ogs_sbi_nf_service_select(
        ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_service_name_e service_name, const char *version);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_DISCOVERY_H */
