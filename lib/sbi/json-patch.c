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

#include <ctype.h>

#include "ogs-sbi.h"

/* The segment of a JSON pointer (RFC 6901): "~1" is "/" and "~0" is "~". */
static char *json_pointer_unescape(const char *segment, size_t len)
{
    char *out = ogs_malloc(len + 1);
    size_t i, n = 0;

    ogs_assert(out);
    for (i = 0; i < len; i++) {
        if (segment[i] == '~' && i + 1 < len && segment[i + 1] == '1') {
            out[n++] = '/';
            i++;
        } else if (segment[i] == '~' && i + 1 < len && segment[i + 1] == '0') {
            out[n++] = '~';
            i++;
        } else {
            out[n++] = segment[i];
        }
    }
    out[n] = '\0';
    return out;
}

/* An array index of RFC 6901: "0" or digits without a leading zero. */
static bool json_array_index(const char *segment, int *index)
{
    size_t i, len = strlen(segment);
    long v = 0;

    if (len == 0 || len > 9)
        return false;
    if (len > 1 && segment[0] == '0')
        return false;
    for (i = 0; i < len; i++) {
        if (segment[i] < '0' || segment[i] > '9')
            return false;
        v = v * 10 + (segment[i] - '0');
    }
    *index = (int)v;
    return true;
}

/* The parent of the value a pointer addresses and its last segment (allocated). NULL parent: the pointer is not
 * valid, or its parent does not exist. */
static cJSON *json_pointer_parent(cJSON *doc, const char *pointer, char **last)
{
    const char *p = pointer;
    cJSON *cur = doc;

    *last = NULL;
    if (!p || p[0] != '/')
        return NULL;

    while (1) {
        const char *next = strchr(p + 1, '/');
        size_t len = next ? (size_t)(next - (p + 1)) : strlen(p + 1);
        char *segment = json_pointer_unescape(p + 1, len);

        if (!next) {
            *last = segment;
            return cur;
        }

        if (cJSON_IsObject(cur)) {
            cur = cJSON_GetObjectItemCaseSensitive(cur, segment);
        } else if (cJSON_IsArray(cur)) {
            int index;
            cur = json_array_index(segment, &index) ? cJSON_GetArrayItem(cur, index) : NULL;
        } else {
            cur = NULL;
        }
        ogs_free(segment);
        if (!cur)
            return NULL;
        p = next;
    }
}

static cJSON *json_pointer_get(cJSON *doc, const char *pointer)
{
    char *last = NULL;
    cJSON *parent = json_pointer_parent(doc, pointer, &last);
    cJSON *item = NULL;

    if (!parent)
        return NULL;
    if (cJSON_IsObject(parent)) {
        item = cJSON_GetObjectItemCaseSensitive(parent, last);
    } else if (cJSON_IsArray(parent)) {
        int index;
        if (json_array_index(last, &index))
            item = cJSON_GetArrayItem(parent, index);
    }
    ogs_free(last);
    return item;
}

/* add of RFC 6902 4.1; takes item */
static const char *json_pointer_add(cJSON *doc, const char *pointer, cJSON *item)
{
    char *last = NULL;
    cJSON *parent = json_pointer_parent(doc, pointer, &last);
    const char *err = NULL;

    if (!parent) {
        cJSON_Delete(item);
        return "the parent of the path does not exist";
    }
    if (cJSON_IsObject(parent)) {
        if (cJSON_GetObjectItemCaseSensitive(parent, last))
            cJSON_ReplaceItemInObjectCaseSensitive(parent, last, item);
        else
            cJSON_AddItemToObject(parent, last, item);
    } else if (cJSON_IsArray(parent)) {
        int index, size = cJSON_GetArraySize(parent);
        if (strcmp(last, "-") == 0) {
            cJSON_AddItemToArray(parent, item);
        } else if (json_array_index(last, &index) && index <= size) {
            if (index == size)
                cJSON_AddItemToArray(parent, item);
            else
                cJSON_InsertItemInArray(parent, index, item);
        } else {
            cJSON_Delete(item);
            err = "the index of the path is not in the array";
        }
    } else {
        cJSON_Delete(item);
        err = "the parent of the path is neither an object nor an array";
    }
    ogs_free(last);
    return err;
}

/* remove of RFC 6902 4.2 */
static const char *json_pointer_remove(cJSON *doc, const char *pointer)
{
    char *last = NULL;
    cJSON *parent = json_pointer_parent(doc, pointer, &last);
    const char *err = NULL;

    if (!parent)
        return "the parent of the path does not exist";
    if (cJSON_IsObject(parent)) {
        if (cJSON_GetObjectItemCaseSensitive(parent, last))
            cJSON_DeleteItemFromObjectCaseSensitive(parent, last);
        else
            err = "the path does not exist";
    } else if (cJSON_IsArray(parent)) {
        int index;
        if (json_array_index(last, &index) && index < cJSON_GetArraySize(parent))
            cJSON_DeleteItemFromArray(parent, index);
        else
            err = "the index of the path is not in the array";
    } else {
        err = "the parent of the path is neither an object nor an array";
    }
    ogs_free(last);
    return err;
}

/* replace of RFC 6902 4.3, in place; takes item */
static const char *json_pointer_replace(cJSON *doc, const char *pointer, cJSON *item)
{
    char *last = NULL;
    cJSON *parent = json_pointer_parent(doc, pointer, &last);
    const char *err = NULL;

    if (!parent) {
        cJSON_Delete(item);
        return "the path to replace does not exist";
    }
    if (cJSON_IsObject(parent)) {
        if (cJSON_GetObjectItemCaseSensitive(parent, last))
            cJSON_ReplaceItemInObjectCaseSensitive(parent, last, item);
        else
            err = "the path to replace does not exist";
    } else if (cJSON_IsArray(parent)) {
        int index;
        if (json_array_index(last, &index) && index < cJSON_GetArraySize(parent))
            cJSON_ReplaceItemInArray(parent, index, item);
        else
            err = "the path to replace does not exist";
    } else {
        err = "the path to replace does not exist";
    }
    if (err)
        cJSON_Delete(item);
    ogs_free(last);
    return err;
}

/* Whether the pointer a names the value pointer b names or a part of it. */
static bool json_pointer_is_prefix(const char *a, const char *b)
{
    size_t len = strlen(a);

    return strncmp(a, b, len) == 0 && (b[len] == '\0' || b[len] == '/');
}

static int count_items(const cJSON *item, int max);
static bool is_deeper(const cJSON *item, int max);

bool ogs_sbi_json_patch_fits(const char *path, const cJSON *value, const cJSON *copied_from)
{
    int depth = 0;

    ogs_assert(path);
    ogs_assert(value);

    for (; *path; path++)
        if (*path == '/' && ++depth > CJSON_NESTING_LIMIT)
            return false;
    if (is_deeper(value, CJSON_NESTING_LIMIT - depth))
        return false;
    return !copied_from || count_items(value, OGS_SBI_MAX_NUM_OF_JSON_ITEM) + count_items(copied_from, OGS_SBI_MAX_NUM_OF_JSON_ITEM) <=
        OGS_SBI_MAX_NUM_OF_JSON_ITEM;
}

/* It stops when they are more than max */
static int count_items(const cJSON *item, int max)
{
    const cJSON *child = NULL;
    int num = 1;

    cJSON_ArrayForEach(child, item) {
        if (num > max)
            break;
        num += count_items(child, max - num);
    }
    return num;
}

/* The objects and the arrays inside each other are more than max */
static bool is_deeper(const cJSON *item, int max)
{
    const cJSON *child = NULL;

    if (!cJSON_IsObject(item) && !cJSON_IsArray(item))
        return false;
    if (max <= 0)
        return true;
    cJSON_ArrayForEach(child, item)
        if (is_deeper(child, max - 1))
            return true;
    return false;
}

const char *ogs_sbi_json_patch_apply(cJSON *doc, OpenAPI_list_t *patch_items)
{
    OpenAPI_lnode_t *node;

    ogs_assert(doc);

    if (!patch_items)
        return NULL;
    if (patch_items->count > OGS_SBI_MAX_NUM_OF_PATCH_ITEM)
        return "there are too many patch operations";

    OpenAPI_list_for_each(patch_items, node) {
        OpenAPI_patch_item_t *item = node->data;
        const char *err = NULL;
        cJSON *value = NULL;

        if (!item || !item->path)
            return "a patch operation has no path";

        switch (item->op) {
        case OpenAPI_patch_operation_add:
        case OpenAPI_patch_operation_replace:
        case OpenAPI_patch_operation_test:
            if (item->is_value_null)
                value = cJSON_CreateNull();
            else if (item->value && item->value->json)
                value = cJSON_Duplicate(item->value->json, 1);
            if (!value)
                return "a patch operation has no value";
            break;
        default:
            break;
        }

        if (value && item->op != OpenAPI_patch_operation_test && !ogs_sbi_json_patch_fits(item->path, value, NULL)) {
            cJSON_Delete(value);
            return "the value of a patch operation is too deep";
        }

        switch (item->op) {
        case OpenAPI_patch_operation_add:
            err = json_pointer_add(doc, item->path, value);
            break;
        case OpenAPI_patch_operation_replace:
            /* RFC 6902 4.3: "The target location MUST exist for the operation to be successful." */
            err = json_pointer_replace(doc, item->path, value);
            break;
        case OpenAPI_patch_operation__remove:
            err = json_pointer_remove(doc, item->path);
            break;
        case OpenAPI_patch_operation_test: {
            cJSON *target = json_pointer_get(doc, item->path);
            bool equal = target && ogs_sbi_json_is_equal(target, value);
            cJSON_Delete(value);
            if (!equal)
                return "a test operation does not hold";
            break;
        }
        case OpenAPI_patch_operation_move:
        case OpenAPI_patch_operation_copy: {
            cJSON *source, *copy;

            if (!item->from)
                return "a move or copy operation has no from";
            source = json_pointer_get(doc, item->from);
            if (!source)
                return "the from of a move or copy does not exist";
            if (item->op == OpenAPI_patch_operation_move &&
                    strcmp(item->from, item->path) != 0 && json_pointer_is_prefix(item->from, item->path))
                return "a value cannot be moved into itself";
            if (!ogs_sbi_json_patch_fits(item->path, source, item->op == OpenAPI_patch_operation_copy ? doc : NULL))
                return "the document would be too large or too deep";
            copy = cJSON_Duplicate(source, 1);
            if (item->op == OpenAPI_patch_operation_move) {
                err = json_pointer_remove(doc, item->from);
                if (err) {
                    cJSON_Delete(copy);
                    break;
                }
            }
            err = json_pointer_add(doc, item->path, copy);
            break;
        }
        default:
            return "a patch operation is not add, remove, replace, move, copy or test";
        }

        if (err)
            return err;
    }

    return NULL;
}
