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

/* The answers of the choice of the MB-SMF for a service area (TS 29.522 clause 4.4.29.2.2) */
typedef enum {
    NEF_AREA_COVERED = 0,           /* one MB-SMF serves all of the area */
    NEF_AREA_TOO_LARGE,             /* the MB-SMFs together serve it, no single one does */
    NEF_AREA_NOT_SUPPORTED,         /* some of it no MB-SMF serves, or it cannot be translated */
} nef_area_cover_e;

/*
 * Choose among the MB-SMF \p candidates (the NF instances the NRF returned) the one that serves all of \p area, in either form.
 * COVERED sets \p selected to its index. TOO_LARGE sets \p reduced, if it can, to a new ReducedMbsServArea: the part of the area
 * the first MB-SMF serves (reducedMbsServArea or reducedExtMbsServArea, in the form of the request) and further parts, each of
 * which one MB-SMF serves (reducedMbsServAreas or reducedExtMbsServAreas).
 */
nef_area_cover_e nef_area_select_mb_smf(cJSON *area, ogs_sbi_nf_instance_t *const *candidates, int num, int *selected,
        cJSON **reduced);

/*
 * What of the internal MbsServiceArea \p area the internal area \p retained does not have, as a new MbsServiceArea: the tracking
 * areas it does not list, and the cells of a tracking area that \p retained does not list as a whole and does not have them of;
 * NULL if nothing is left.
 */
cJSON *nef_area_subtract(cJSON *area, cJSON *retained);

/*
 * The part of the external area \p requested (geographical areas or civic addresses) that the internal area \p reduced has as a
 * whole, as a new ExternalMbsServiceArea of the same form: the elements whose translation (see nef_area_translate_element()) has
 * nothing outside \p reduced. An element that \p reduced has only a part of cannot be said in that form and is left out. NULL if
 * \p requested is not an external area or no element is kept whole.
 */
cJSON *nef_area_reduced_external(cJSON *requested, cJSON *reduced);

/* The first TAI of \p area (in either form, an external one translated); false if it has none */
bool nef_area_first_tai(cJSON *area, ogs_5gs_tai_t *tai);

/* The application error (cause) of a refusal, NULL for COVERED */
const char *nef_area_cause(nef_area_cover_e cover);

/*
 * The body of the 403 answer for \p cover: the ProblemDetails with the cause, and the reduced area (ProblemDetailsTmgiAlloc)
 * when \p reduced is not NULL. A new string; NULL for COVERED.
 */
char *nef_area_problem(nef_area_cover_e cover, cJSON *reduced);
/* The 403 answer to the AF for \p cover (see nef_area_problem()) */
void nef_area_send_refusal(ogs_sbi_stream_t *stream, nef_area_cover_e cover, cJSON *reduced);

#ifdef __cplusplus
}
#endif

#endif /* NEF_NNEF_AREA_H */
