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

#ifndef NEF_INTENDED_AREA_H
#define NEF_INTENDED_AREA_H

#include "json.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The IntendedServiceArea of TS 29.571 for a GeographicArea of TS 29.572: the areaCoordinates of the RRC, that the NR NTN
 * cells broadcast to the UEs.
 */
cJSON *nef_intended_area_from_geographic(const cJSON *area);

#ifdef __cplusplus
}
#endif

#endif /* NEF_INTENDED_AREA_H */
