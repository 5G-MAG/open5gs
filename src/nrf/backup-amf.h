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


#ifndef NRF_BACKUP_AMF_H
#define NRF_BACKUP_AMF_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* An AMF de-registers, or its heartbeats do not arrive */
void nrf_backup_amf_left(ogs_sbi_nf_instance_t *nf_instance, bool is_planned);

/* Which of the AMFs that act as a backup of this GUAMI are the ones to return */
ogs_sbi_backup_e nrf_backup_amf_of(const ogs_guami_t *guami);

void nrf_backup_amf_final(void);

#ifdef __cplusplus
}
#endif

#endif /* NRF_BACKUP_AMF_H */
