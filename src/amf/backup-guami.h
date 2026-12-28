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


#ifndef AMF_BACKUP_GUAMI_H
#define AMF_BACKUP_GUAMI_H

#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The GUAMIs of other AMFs for which this one is the backup: amf.backup_guami */
int amf_backup_guami_parse_config(ogs_yaml_iter_t *parent);
void amf_backup_guami_to_amf_info(ogs_sbi_amf_info_t *amf_info);

#ifdef __cplusplus
}
#endif

#endif /* AMF_BACKUP_GUAMI_H */
