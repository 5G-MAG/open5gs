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

#ifndef OGS_SBI_JSON_PATCH_H
#define OGS_SBI_JSON_PATCH_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * [Implementation-defined] Jaime (UPV): the most operations of a JSON Patch, and the most items that a document may have after a copy. A few
 * copies of a value into itself would take all the memory.
 */
#define OGS_SBI_MAX_NUM_OF_PATCH_ITEM 1000
#define OGS_SBI_MAX_NUM_OF_JSON_ITEM 100000

/*
 * Whether the document may have the value at the path: it does not get deeper than what the parser reads. A value that is copied from the
 * document, copied_from, does not make it too large either; without it, the value is one of the request, whose size limits it.
 */
bool ogs_sbi_json_patch_fits(const char *path, const cJSON *value, const cJSON *copied_from);

/* RFC 6902 on a cJSON document. Returns NULL when every operation was applied, else a description of the first
 * that was not (the document is then partly modified). */
const char *ogs_sbi_json_patch_apply(cJSON *doc, OpenAPI_list_t *patch_items);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_JSON_PATCH_H */
