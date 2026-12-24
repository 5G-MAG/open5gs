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

#ifndef SMF_MBS_AOI_DELIVERY_H
#define SMF_MBS_AOI_DELIVERY_H

#include "mbs-aoi.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * What the multicast delivery of the UEs does about the location of the UE that the Area Of Interest (mbs-aoi.h) follows: the removal
 * of a UE that stayed outside all MBS service areas for the grace period, with the N1 and N2 messages of clause 7.2.2.3, and the 5GC
 * Individual MBS traffic delivery that follows the UE. Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.6 and 7.2.4.3.5.
 */

/* The SMF has the delivery do what the location of the UEs asks; the SMF does this at its start */
void smf_mbs_aoi_delivery_init(void);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_AOI_DELIVERY_H */
