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

#ifndef NRF_MBS_INFO_H
#define NRF_MBS_INFO_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Whether a path of an NFUpdate is of mbSmfInfoList or mbUpfInfoList */
bool nrf_mbs_info_path_is_in(const char *path);

/* Applies the operations of an NFUpdate on mbSmfInfoList and mbUpfInfoList to the NF instance. Returns whether they
 * changed. When one of them cannot be applied none is, and \p *error says why. */
bool nrf_mbs_info_patch(ogs_sbi_nf_instance_t *nf_instance, OpenAPI_list_t *patch_items, const char **error);

#ifdef __cplusplus
}
#endif

#endif /* NRF_MBS_INFO_H */
