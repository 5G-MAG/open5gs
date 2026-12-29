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

#include "json.h"

const char *nef_json_string(const cJSON *json, const char *name)
{
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, name));
}

bool nef_json_is_true(const cJSON *json, const char *name)
{
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, name));
}

void nef_json_set(cJSON *json, const char *name, cJSON *item)
{
    ogs_assert(json);
    ogs_assert(item);

    cJSON_DeleteItemFromObjectCaseSensitive(json, name);
    ogs_assert(cJSON_AddItemToObject(json, name, item));
}

void nef_json_set_string(cJSON *json, const char *name, const char *value)
{
    nef_json_set(json, name, cJSON_CreateString(value));
}

void nef_json_rename(cJSON *json, const char *from, const char *to)
{
    cJSON *item = cJSON_DetachItemFromObjectCaseSensitive(json, from);

    if (item)
        nef_json_set(json, to, item);
}

cJSON *nef_json_merge(cJSON *target, const cJSON *patch)
{
    const cJSON *member = NULL;

    if (!cJSON_IsObject(patch)) {
        cJSON_Delete(target);
        return cJSON_Duplicate(patch, true);
    }

    if (!cJSON_IsObject(target)) {
        cJSON_Delete(target);
        target = cJSON_CreateObject();
    }

    cJSON_ArrayForEach(member, patch) {
        cJSON *old =
            cJSON_DetachItemFromObjectCaseSensitive(target, member->string);

        if (cJSON_IsNull(member))
            cJSON_Delete(old);
        else
            nef_json_set(target, member->string, nef_json_merge(old, member));
    }

    return target;
}

cJSON *nef_json_merge_diff(const cJSON *from, const cJSON *to)
{
    const cJSON *member = NULL;
    cJSON *patch = NULL;

    if (!cJSON_IsObject(from) || !cJSON_IsObject(to))
        return cJSON_Duplicate(to, true);

    patch = cJSON_CreateObject();
    ogs_assert(patch);

    cJSON_ArrayForEach(member, from) {
        if (!cJSON_GetObjectItemCaseSensitive(to, member->string))
            cJSON_AddNullToObject(patch, member->string);
    }
    cJSON_ArrayForEach(member, to) {
        cJSON *old = cJSON_GetObjectItemCaseSensitive(from, member->string);

        if (!ogs_sbi_json_is_equal(old, member))
            nef_json_set(patch, member->string,
                    nef_json_merge_diff(old, member));
    }

    return patch;
}
