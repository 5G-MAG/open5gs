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

#ifndef NEF_AREA_H
#define NEF_AREA_H

#include "json.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The MBS service areas: an MbsServiceArea has tracking areas and cells, and an ExternalMbsServiceArea the places that
 * an AF knows, that the operator relates to its tracking areas in the configuration.
 */

/* NULL if the configuration is not correct */
cJSON *nef_area_list_from_conf(const cJSON *conf);

/* The MbsServiceArea of the places, NULL if the operator has none there */
cJSON *nef_area_from_external(const cJSON *external);
/* The same for a broadcast session, with the NR NTN Intended Service Areas */
cJSON *nef_area_for_broadcast(const cJSON *external);
/* What the places of the AF have in the area, never out of them, NULL if it is nothing */
cJSON *nef_area_to_external(const cJSON *external, const cJSON *area);

/* The places that the operator relates to no tracking area, NULL if there is none */
cJSON *nef_area_unknown_places(const cJSON *external);

/* What the area has and the part has not, NULL if it is nothing */
cJSON *nef_area_subtract(const cJSON *area, const cJSON *part);

/* The part of the area whose tracking areas are accepted, NULL if none is */
typedef bool (*nef_area_accept_f)(const cJSON *tai, const void *data);
cJSON *nef_area_filter(
        const cJSON *area, nef_area_accept_f accept, const void *data);
int nef_area_count(const cJSON *area);

bool nef_tai_is_equal(const cJSON *a, const cJSON *b);

#ifdef __cplusplus
}
#endif

#endif /* NEF_AREA_H */
