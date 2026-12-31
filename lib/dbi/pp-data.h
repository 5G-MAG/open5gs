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

#if !defined(OGS_DBI_INSIDE) && !defined(OGS_DBI_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_DBI_PP_DATA_H
#define OGS_DBI_PP_DATA_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The provisioned parameter data of a UE (PpData of TS 29.503 clause 6.5.6.2.2), the member "pp_data" of the subscriber
 * document (assumption A-D9). The UE is identified by its SUPI ("imsi-<digits>") or its GPSI ("msisdn-<digits>"); the
 * functions answer OGS_DONE for a UE that is not in the database, OGS_ERROR on a failure of the database.
 */

/* The data as JSON text in *json (NULL when the UE has none); the caller frees it with ogs_free() */
int ogs_dbi_pp_data_read(const char *ue_id, char **json);
/* Replaces the data of the UE; json NULL removes it */
int ogs_dbi_pp_data_write(const char *ue_id, const char *json);

#ifdef __cplusplus
}
#endif

#endif /* OGS_DBI_PP_DATA_H */
