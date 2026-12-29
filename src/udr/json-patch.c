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

#include "json-patch.h"

/* The unescaped reference token (RFC 6901: ~1 is /, ~0 is ~) at the start of *pointer; the caller frees it */
static char *next_token(const char **pointer)
{
    const char *start = *pointer + 1, *end = start;
    char *token, *out;

    while (*end && *end != '/') end++;
    token = ogs_malloc(end - start + 1);
    ogs_assert(token);
    for (out = token; start < end; start++) {
        if (*start == '~' && start[1] == '1') { *out++ = '/'; start++; }
        else if (*start == '~' && start[1] == '0') { *out++ = '~'; start++; }
        else *out++ = *start;
    }
    *out = 0;
    *pointer = end;
    return token;
}

/* -1: the end of the array ("-"); -2: not an index */
static int array_index(const char *token)
{
    char *end = NULL;
    long n;

    if (strcmp(token, "-") == 0) return -1;
    if (!*token || !isdigit((unsigned char)token[0])) return -2;
    n = strtol(token, &end, 10);
    if (*end || n > 100000) return -2;
    return (int)n;
}

static bool operation(cJSON *doc, const char *op, const char *path, const cJSON *value)
{
    cJSON *parent = doc, *child;
    const char *p = path;
    char *token = NULL;
    bool ok = false;
    bool is_add = !strcmp(op, "add"), is_replace = !strcmp(op, "replace"), is_remove = !strcmp(op, "remove"), is_test = !strcmp(op, "test");

    if (!is_add && !is_replace && !is_remove && !is_test) return false;
    if (!is_remove && !value) return false;
    if (*p != '/') return false;     /* the whole document is not a target here */

    /* walk to the parent of the last token */
    for (;;) {
        token = next_token(&p);
        if (*p != '/') break;       /* the last token */
        if (cJSON_IsObject(parent)) child = cJSON_GetObjectItemCaseSensitive(parent, token);
        else if (cJSON_IsArray(parent)) {
            int i = array_index(token);
            child = (i >= 0) ? cJSON_GetArrayItem(parent, i) : NULL;
        } else child = NULL;
        ogs_free(token);
        token = NULL;
        if (!child) return false;
        parent = child;
    }

    if (cJSON_IsObject(parent)) {
        cJSON *existing = cJSON_GetObjectItemCaseSensitive(parent, token);

        if (is_test) ok = existing && ogs_sbi_json_is_equal(existing, value);
        else if (is_remove) { if (existing) { cJSON_DeleteItemFromObjectCaseSensitive(parent, token); ok = true; } }
        else if (is_replace) { if (existing) { cJSON_ReplaceItemInObjectCaseSensitive(parent, token, cJSON_Duplicate(value, 1)); ok = true; } }
        else { /* add: a member that is there is replaced */
            if (existing) cJSON_ReplaceItemInObjectCaseSensitive(parent, token, cJSON_Duplicate(value, 1));
            else cJSON_AddItemToObject(parent, token, cJSON_Duplicate(value, 1));
            ok = true;
        }
    } else if (cJSON_IsArray(parent)) {
        int size = cJSON_GetArraySize(parent), i = array_index(token);

        if (i == -2) ok = false;
        else if (is_add) {
            if (i == -1 || i == size) { cJSON_AddItemToArray(parent, cJSON_Duplicate(value, 1)); ok = true; }
            else if (i < size) { cJSON_InsertItemInArray(parent, i, cJSON_Duplicate(value, 1)); ok = true; }
        } else if (i >= 0 && i < size) {
            if (is_test) ok = ogs_sbi_json_is_equal(cJSON_GetArrayItem(parent, i), value);
            else if (is_remove) { cJSON_DeleteItemFromArray(parent, i); ok = true; }
            else { cJSON_ReplaceItemInArray(parent, i, cJSON_Duplicate(value, 1)); ok = true; }
        }
    }
    ogs_free(token);
    return ok;
}

bool udr_json_patch_apply(cJSON *doc, const cJSON *patch, int *index)
{
    const cJSON *item;
    int i = 0;

    ogs_assert(doc);
    if (index) *index = 0;
    if (!cJSON_IsArray(patch)) return false;
    cJSON_ArrayForEach(item, patch) {
        const cJSON *op = cJSON_GetObjectItemCaseSensitive(item, "op");
        const cJSON *path = cJSON_GetObjectItemCaseSensitive(item, "path");
        const cJSON *value = cJSON_GetObjectItemCaseSensitive(item, "value");

        if (!cJSON_IsString(op) || !cJSON_IsString(path) || !operation(doc, op->valuestring, path->valuestring, value)) {
            if (index) *index = i;
            return false;
        }
        i++;
    }
    return true;
}
