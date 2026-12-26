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

#ifndef OGS_SBI_COLLOCATED_NF_H
#define OGS_SBI_COLLOCATED_NF_H

#ifdef __cplusplus
extern "C" {
#endif

/* A second NF of this process, with its own nfInstanceId and NFProfile. It is registered in the NRF once the NF of the
 * process is, and shares its heartbeat. */
ogs_sbi_nf_instance_t *ogs_sbi_collocated_nf_add(OpenAPI_nf_type_e nf_type);

void ogs_sbi_collocated_nf_register(void);
void ogs_sbi_collocated_nf_heartbeat(void);
void ogs_sbi_collocated_nf_de_register(void);
/* An operation on its NFProfile, already done in the NF instance. \p value is taken; NULL is for a removal. */
void ogs_sbi_collocated_nf_patch(OpenAPI_patch_operation_e op, const char *path, cJSON *value);

/* Returns false when the response of the NRF is not for it */
bool ogs_sbi_collocated_nf_handle_response(ogs_sbi_message_t *message);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_COLLOCATED_NF_H */
