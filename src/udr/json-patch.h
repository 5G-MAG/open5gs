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

#ifndef UDR_JSON_PATCH_H
#define UDR_JSON_PATCH_H

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The operations of a JSON Patch (RFC 6902, the PatchItem of TS 29.571 clause 5.2.4.10) on a JSON document of objects and
 * arrays: "add", "replace", "remove" and "test". move and copy are not supported (false). Returns true when every
 * operation of the array patch was applied to doc; on false doc is unspecified (the caller applies the patch to a copy) and
 * *index is the index of the operation that failed.
 */
bool udr_json_patch_apply(cJSON *doc, const cJSON *patch, int *index);

#ifdef __cplusplus
}
#endif

#endif
