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

/* === IETF RFC 6902 ======================================================== */

#define MAX_LEN_OF_REFERENCE_TOKEN 256

static bool resolve(cJSON *document, const char *path,
        cJSON **parent, char *last);
static cJSON *get(cJSON *parent, const char *token);
static cJSON *detach(cJSON *parent, const char *token);
static bool add(cJSON *parent, const char *token, cJSON *value);
static bool index_from_token(const char *token, int *index);

bool nef_json_patch(cJSON **document, const cJSON *item)
{
    const char *op = nef_json_string(item, "op");
    const char *path = nef_json_string(item, "path");
    const char *from = nef_json_string(item, "from");
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(item, "value");

    cJSON *work = NULL, *parent = NULL, *source = NULL, *old = NULL;
    char token[MAX_LEN_OF_REFERENCE_TOKEN];

    ogs_assert(document && *document);
    if (!op || !path) return false;

    if (!strcmp(op, "test"))
        return !*path ? ogs_sbi_json_is_equal(*document, value) :
            resolve(*document, path, &parent, token) &&
                ogs_sbi_json_is_equal(get(parent, token), value);

    work = cJSON_Duplicate(*document, true);
    ogs_assert(work);

    if (!strcmp(op, "move") || !strcmp(op, "copy")) {
        if (!from || !resolve(work, from, &parent, token)) goto failed;
        source = !strcmp(op, "move") ? detach(parent, token) :
            cJSON_Duplicate(get(parent, token), true);
        if (!source) goto failed;
    } else if (!strcmp(op, "add") || !strcmp(op, "replace")) {
        if (!value) goto failed;
        source = cJSON_Duplicate(value, true);
    } else if (strcmp(op, "remove") != 0) {
        goto failed;
    }

    if (!*path) {
        /* the whole document */
        if (!source) goto failed;
        cJSON_Delete(work);
        work = source;
    } else {
        if (!resolve(work, path, &parent, token)) goto failed;
        if (!strcmp(op, "remove") || !strcmp(op, "replace")) {
            old = detach(parent, token);
            if (!old) goto failed;
            cJSON_Delete(old);
        }
        if (source && !add(parent, token, source)) goto failed;
    }

    cJSON_Delete(*document);
    *document = work;
    return true;

failed:
    cJSON_Delete(source);
    cJSON_Delete(work);
    return false;
}

/* The container of the target location and the last reference token (IETF RFC 6901) */
static bool resolve(cJSON *document, const char *path,
        cJSON **parent, char *last)
{
    cJSON *container = document;

    if (*path != '/') return false;

    for (;;) {
        int len = 0;

        path++;
        for (; *path && *path != '/'; path++) {
            char c = *path;

            if (c == '~') {
                path++;
                if (*path == '0') c = '~';
                else if (*path == '1') c = '/';
                else return false;
            }
            if (len == MAX_LEN_OF_REFERENCE_TOKEN - 1) return false;
            last[len++] = c;
        }
        last[len] = 0;

        if (!cJSON_IsObject(container) && !cJSON_IsArray(container))
            return false;
        if (!*path) {
            *parent = container;
            return true;
        }
        container = get(container, last);
    }
}

static cJSON *get(cJSON *parent, const char *token)
{
    int index;

    if (cJSON_IsObject(parent))
        return cJSON_GetObjectItemCaseSensitive(parent, token);

    return index_from_token(token, &index) ?
        cJSON_GetArrayItem(parent, index) : NULL;
}

static cJSON *detach(cJSON *parent, const char *token)
{
    cJSON *item = get(parent, token);

    return item ? cJSON_DetachItemViaPointer(parent, item) : NULL;
}

/* value is taken when it is added */
static bool add(cJSON *parent, const char *token, cJSON *value)
{
    int index, size;

    if (cJSON_IsObject(parent)) {
        nef_json_set(parent, token, value);
        return true;
    }

    size = cJSON_GetArraySize(parent);
    if (!strcmp(token, "-"))
        index = size;
    else if (!index_from_token(token, &index) || index > size)
        return false;

    return index == size ? cJSON_AddItemToArray(parent, value) :
        cJSON_InsertItemInArray(parent, index, value);
}

static bool index_from_token(const char *token, int *index)
{
    size_t len = strlen(token);

    if (!len || len > 9 || strspn(token, "0123456789") != len ||
        (len > 1 && token[0] == '0'))
        return false;

    *index = atoi(token);
    return true;
}
