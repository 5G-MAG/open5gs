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

#include "mbs-info.h"

#define MB_SMF_INFO_LIST "mbSmfInfoList"
#define MB_UPF_INFO_LIST "mbUpfInfoList"

static bool path_is_in(const char *path, const char *attribute)
{
    size_t len = strlen(attribute);

    return path && path[0] == '/' && strncmp(path + 1, attribute, len) == 0 &&
        (path[len + 1] == '\0' || path[len + 1] == '/');
}

bool nrf_mbs_info_path_is_in(const char *path)
{
    return path_is_in(path, MB_SMF_INFO_LIST) || path_is_in(path, MB_UPF_INFO_LIST);
}

static OpenAPI_list_t *operations_on_mbs_info(OpenAPI_list_t *patch_items);
static cJSON *build_document(ogs_sbi_nf_instance_t *nf_instance);
static const char *document_error(ogs_sbi_nf_instance_t *nf_instance, cJSON *document);
static void take_document(ogs_sbi_nf_instance_t *nf_instance, cJSON *document);

bool nrf_mbs_info_patch(ogs_sbi_nf_instance_t *nf_instance, OpenAPI_list_t *patch_items, const char **error)
{
    OpenAPI_list_t *operations = NULL;
    cJSON *document = NULL, *previous = NULL;
    bool changed = false;

    ogs_assert(nf_instance);
    ogs_assert(error);

    *error = NULL;
    operations = operations_on_mbs_info(patch_items);
    if (!operations->count) {
        OpenAPI_list_free(operations);
        return false;
    }

    document = build_document(nf_instance);
    previous = cJSON_Duplicate(document, true);
    ogs_assert(previous);

    *error = ogs_sbi_json_patch_apply(document, operations);
    if (!*error)
        *error = document_error(nf_instance, document);
    if (!*error && !ogs_sbi_json_is_equal(document, previous)) {
        take_document(nf_instance, document);
        changed = true;
    }

    cJSON_Delete(previous);
    cJSON_Delete(document);
    OpenAPI_list_free(operations);
    return changed;
}

static OpenAPI_list_t *operations_on_mbs_info(OpenAPI_list_t *patch_items)
{
    OpenAPI_list_t *operations = OpenAPI_list_create();
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(operations);
    OpenAPI_list_for_each(patch_items, node) {
        OpenAPI_patch_item_t *item = node->data;

        if (item && nrf_mbs_info_path_is_in(item->path))
            OpenAPI_list_add(operations, item);
    }
    return operations;
}

/* The two attributes of the NFProfile that the NF instance has */
static cJSON *build_document(ogs_sbi_nf_instance_t *nf_instance)
{
    cJSON *document = cJSON_CreateObject();
    ogs_sbi_nf_info_t *nf_info = NULL;

    ogs_assert(document);
    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        const char *attribute = NULL, *key = NULL;
        cJSON *map = NULL, *info = NULL;

        if (nf_info->nf_type == OpenAPI_nf_type_MB_SMF) {
            attribute = MB_SMF_INFO_LIST;
            key = nf_info->mb_smf.key;
            info = OpenAPI_mb_smf_info_convertToJSON(nf_info->mb_smf.info);
        } else if (nf_info->nf_type == OpenAPI_nf_type_MB_UPF) {
            attribute = MB_UPF_INFO_LIST;
            key = nf_info->mb_upf.key;
            info = OpenAPI_mb_upf_info_convertToJSON(nf_info->mb_upf.info);
        } else
            continue;

        ogs_assert(info);
        map = cJSON_GetObjectItemCaseSensitive(document, attribute);
        if (!map)
            map = cJSON_AddObjectToObject(document, attribute);
        ogs_assert(map);
        cJSON_AddItemToObject(map, key, info);
    }
    return document;
}

static bool is_complete(cJSON *value);
static bool has_null(const cJSON *value);

static const char *document_error(ogs_sbi_nf_instance_t *nf_instance, cJSON *document)
{
    cJSON *map = NULL, *entry = NULL;
    int count = 0;

    cJSON_ArrayForEach(map, document) {
        bool is_mb_smf = strcmp(map->string, MB_SMF_INFO_LIST) == 0;

        if (nf_instance->nf_type != (is_mb_smf ? OpenAPI_nf_type_MB_SMF : OpenAPI_nf_type_MB_UPF))
            return "not an attribute of this type of NF";
        if (!cJSON_IsObject(map))
            return "not a map";
        cJSON_ArrayForEach(entry, map) {
            if (!cJSON_IsObject(entry))
                return "an entry is not an object";
            if (is_mb_smf) {
                OpenAPI_mb_smf_info_t *info = OpenAPI_mb_smf_info_parseFromJSON(entry);
                cJSON *understood = info ? OpenAPI_mb_smf_info_convertToJSON(info) : NULL;

                OpenAPI_mb_smf_info_free(info);
                if (!is_complete(understood))
                    return "not a MbSmfInfo";
            } else {
                OpenAPI_mb_upf_info_t *info = OpenAPI_mb_upf_info_parseFromJSON(entry);
                cJSON *understood = info ? OpenAPI_mb_upf_info_convertToJSON(info) : NULL;

                OpenAPI_mb_upf_info_free(info);
                if (!is_complete(understood))
                    return "not a MbUpfInfo";
            }
            if (++count > OGS_MAX_NUM_OF_NF_INFO)
                return "too many entries";
        }
    }
    return NULL;
}

/* Whether nothing of a value was left out: an entry of a map that could not be parsed is null. \p value is freed. */
static bool is_complete(cJSON *value)
{
    bool complete = value && !has_null(value);

    if (value)
        cJSON_Delete(value);
    return complete;
}

static bool has_null(const cJSON *value)
{
    const cJSON *member = NULL;

    cJSON_ArrayForEach(member, value)
        if (cJSON_IsNull(member) || has_null(member))
            return true;
    return false;
}

static void take_document(ogs_sbi_nf_instance_t *nf_instance, cJSON *document)
{
    ogs_sbi_nf_info_t *nf_info = NULL, *next = NULL;
    cJSON *map = NULL, *entry = NULL;

    ogs_list_for_each_safe(&nf_instance->nf_info_list, next, nf_info)
        if (nf_info->nf_type == OpenAPI_nf_type_MB_SMF || nf_info->nf_type == OpenAPI_nf_type_MB_UPF)
            ogs_sbi_nf_info_remove(&nf_instance->nf_info_list, nf_info);

    cJSON_ArrayForEach(map, document) {
        cJSON_ArrayForEach(entry, map) {
            if (nf_instance->nf_type == OpenAPI_nf_type_MB_SMF) {
                OpenAPI_mb_smf_info_t *info = OpenAPI_mb_smf_info_parseFromJSON(entry);

                ogs_expect(ogs_sbi_mb_smf_info_add(nf_instance, entry->string, info) != NULL);
                OpenAPI_mb_smf_info_free(info);
            } else {
                OpenAPI_mb_upf_info_t *info = OpenAPI_mb_upf_info_parseFromJSON(entry);

                ogs_expect(ogs_sbi_mb_upf_info_add(nf_instance, entry->string, info) != NULL);
                OpenAPI_mb_upf_info_free(info);
            }
        }
    }
}
