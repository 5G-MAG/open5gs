/*
 * Copyright (C) 2026 by 5G-MAG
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

#ifndef NEF_NNEF_AREA_H
#define NEF_NNEF_AREA_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The MBS service area an AF gives is either MbsServiceArea (cells and tracking areas, the internal form) or ExternalMbsServiceArea
 * (geographical areas or civic addresses, the external form); the MB-SMF and the MBSF take the internal form only.
 */
typedef enum {
    NEF_AREA_FORM_INVALID = 0,      /* neither form, both forms, or both lists of the external form */
    NEF_AREA_FORM_INTERNAL,
    NEF_AREA_FORM_EXTERNAL,
} nef_area_form_e;

nef_area_form_e nef_area_form(cJSON *area);

/*
 * The table of the operator that tells the NEF which tracking areas and cells a geographical area or a civic address is
 * (nef.external_areas of the configuration). The specification names the translation and defines no algorithm for it:
 * an entry gives the civic address elements it stands for, or the bounding box in degrees it covers, and its TAIs and cells.
 */
int nef_area_table_parse(ogs_yaml_iter_t *parent);
void nef_area_table_clear(void);
int nef_area_table_count(void);

/*
 * The internal form of one element of an external area (a GeographicArea when \p geographic, else a CivicAddress): the union of
 * the entries of the table the element matches, as a new MbsServiceArea; NULL if no entry matches.
 */
cJSON *nef_area_translate_element(cJSON *element, bool geographic);

/*
 * The internal form of \p area as a new MbsServiceArea: a copy of an internal area, the translation of an external one (every
 * element of it has to match an entry of the table); NULL for an area that is invalid or cannot be translated.
 */
cJSON *nef_area_internal(cJSON *area);

#ifdef __cplusplus
}
#endif

#endif /* NEF_NNEF_AREA_H */
