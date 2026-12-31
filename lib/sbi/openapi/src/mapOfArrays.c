#include <stdlib.h>
#include <string.h>
#include "../include/mapOfArrays.h"
#include "../model/vendor_specific_feature.h"

/*
 * The generated model took the value of such a member as one item (and added a NULL to the list, which aborts), so a registration with
 * these attributes failed or aborted. The values are arrays.
 * Basis: 3GPP TS 29.510 V19.8.0, clauses 6.1.6.2.2 and 6.1.6.2.3.
 */

static void free_items(OpenAPI_list_t *items, OpenAPI_map_of_arrays_e kind)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(items, node) {
        if (kind == OpenAPI_map_of_arrays_of_string)
            ogs_free(node->data);
        else
            OpenAPI_vendor_specific_feature_free(node->data);
    }
    OpenAPI_list_free(items);
}

void OpenAPI_map_of_arrays_free(OpenAPI_list_t *map, OpenAPI_map_of_arrays_e kind)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(map, node) {
        OpenAPI_map_t *pair = node->data;

        if (!pair)
            continue;
        if (pair->key)
            ogs_free(pair->key);
        free_items(pair->value, kind);
        OpenAPI_map_free(pair);
    }
    OpenAPI_list_free(map);
}

OpenAPI_list_t *OpenAPI_map_of_arrays_parseFromJSON(const cJSON *object, OpenAPI_map_of_arrays_e kind)
{
    OpenAPI_list_t *map = NULL;
    cJSON *member = NULL;

    if (!cJSON_IsObject(object))
        return NULL;
    map = OpenAPI_list_create();
    ogs_assert(map);

    cJSON_ArrayForEach(member, object) {
        OpenAPI_list_t *items = NULL;
        cJSON *entry = NULL;

        if (!member->string || !cJSON_IsArray(member)) {
            OpenAPI_map_of_arrays_free(map, kind);
            return NULL;
        }
        items = OpenAPI_list_create();
        ogs_assert(items);
        cJSON_ArrayForEach(entry, member) {
            void *item = NULL;

            if (kind == OpenAPI_map_of_arrays_of_string) {
                if (cJSON_IsString(entry) && entry->valuestring)
                    item = ogs_strdup(entry->valuestring);
            } else if (cJSON_IsObject(entry)) {
                item = OpenAPI_vendor_specific_feature_parseFromJSON(entry);
            }
            if (!item) {
                free_items(items, kind);
                OpenAPI_map_of_arrays_free(map, kind);
                return NULL;
            }
            OpenAPI_list_add(items, item);
        }
        OpenAPI_list_add(map, OpenAPI_map_create(ogs_strdup(member->string), items));
    }
    return map;
}

bool OpenAPI_map_of_arrays_addToJSON(cJSON *object, OpenAPI_list_t *map, OpenAPI_map_of_arrays_e kind)
{
    OpenAPI_lnode_t *node = NULL, *item_node = NULL;

    OpenAPI_list_for_each(map, node) {
        OpenAPI_map_t *pair = node->data;
        cJSON *array = NULL;

        if (!pair || !pair->key)
            return false;
        array = cJSON_AddArrayToObject(object, pair->key);
        if (!array)
            return false;
        OpenAPI_list_for_each((OpenAPI_list_t *)pair->value, item_node) {
            cJSON *item = kind == OpenAPI_map_of_arrays_of_string ?
                cJSON_CreateString((const char *)item_node->data) :
                OpenAPI_vendor_specific_feature_convertToJSON(item_node->data);

            if (!item)
                return false;
            cJSON_AddItemToArray(array, item);
        }
    }
    return true;
}
