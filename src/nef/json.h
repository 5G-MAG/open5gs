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

#ifndef NEF_JSON_H
#define NEF_JSON_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The value of a member, NULL if there is no such member or it is not a string */
const char *nef_json_string(const cJSON *json, const char *name);
bool nef_json_is_true(const cJSON *json, const char *name);

/* Puts a member in place of the one there may be with that name; item is taken */
void nef_json_set(cJSON *json, const char *name, cJSON *item);
void nef_json_set_string(cJSON *json, const char *name, const char *value);
/* Takes a member out of the object and gives it another name */
void nef_json_rename(cJSON *json, const char *from, const char *to);

/* IETF RFC 7396; returns the result, target is taken */
cJSON *nef_json_merge(cJSON *target, const cJSON *patch);
/* The merge patch that makes "from" into "to" */
cJSON *nef_json_merge_diff(const cJSON *from, const cJSON *to);

/*
 * One operation of IETF RFC 6902 on the document, that may be replaced. False, and the document is not changed, if the
 * operation cannot be done.
 */
bool nef_json_patch(cJSON **document, const cJSON *item);

#ifdef __cplusplus
}
#endif

#endif /* NEF_JSON_H */
