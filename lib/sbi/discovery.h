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
