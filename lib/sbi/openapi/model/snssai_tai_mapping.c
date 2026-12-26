
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "snssai_tai_mapping.h"

OpenAPI_snssai_tai_mapping_t *OpenAPI_snssai_tai_mapping_create(
    OpenAPI_target_area_t *reporting_area,
    OpenAPI_list_t *access_type_list,
    OpenAPI_list_t *supported_snssai_list
)
{
    OpenAPI_snssai_tai_mapping_t *snssai_tai_mapping_local_var = ogs_malloc(sizeof(OpenAPI_snssai_tai_mapping_t));
    ogs_assert(snssai_tai_mapping_local_var);

    snssai_tai_mapping_local_var->reporting_area = reporting_area;
    snssai_tai_mapping_local_var->access_type_list = access_type_list;
    snssai_tai_mapping_local_var->supported_snssai_list = supported_snssai_list;

    return snssai_tai_mapping_local_var;
}

void OpenAPI_snssai_tai_mapping_free(OpenAPI_snssai_tai_mapping_t *snssai_tai_mapping)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == snssai_tai_mapping) {
        return;
    }
    if (snssai_tai_mapping->reporting_area) {
        OpenAPI_target_area_free(snssai_tai_mapping->reporting_area);
        snssai_tai_mapping->reporting_area = NULL;
    }
    if (snssai_tai_mapping->access_type_list) {
        OpenAPI_list_free(snssai_tai_mapping->access_type_list);
        snssai_tai_mapping->access_type_list = NULL;
    }
    if (snssai_tai_mapping->supported_snssai_list) {
        OpenAPI_list_for_each(snssai_tai_mapping->supported_snssai_list, node) {
            OpenAPI_supported_snssai_free(node->data);
        }
        OpenAPI_list_free(snssai_tai_mapping->supported_snssai_list);
        snssai_tai_mapping->supported_snssai_list = NULL;
    }
    ogs_free(snssai_tai_mapping);
}

cJSON *OpenAPI_snssai_tai_mapping_convertToJSON(OpenAPI_snssai_tai_mapping_t *snssai_tai_mapping)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (snssai_tai_mapping == NULL) {
        ogs_error("OpenAPI_snssai_tai_mapping_convertToJSON() failed [SnssaiTaiMapping]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (!snssai_tai_mapping->reporting_area) {
        ogs_error("OpenAPI_snssai_tai_mapping_convertToJSON() failed [reporting_area]");
        return NULL;
    }
    cJSON *reporting_area_local_JSON = OpenAPI_target_area_convertToJSON(snssai_tai_mapping->reporting_area);
    if (reporting_area_local_JSON == NULL) {
        ogs_error("OpenAPI_snssai_tai_mapping_convertToJSON() failed [reporting_area]");
        goto end;
    }
    cJSON_AddItemToObject(item, "reportingArea", reporting_area_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_snssai_tai_mapping_convertToJSON() failed [reporting_area]");
        goto end;
    }

    if (snssai_tai_mapping->access_type_list != OpenAPI_access_type_NULL) {
    cJSON *access_type_listList = cJSON_AddArrayToObject(item, "accessTypeList");
    if (access_type_listList == NULL) {
        ogs_error("OpenAPI_snssai_tai_mapping_convertToJSON() failed [access_type_list]");
        goto end;
    }
    OpenAPI_list_for_each(snssai_tai_mapping->access_type_list, node) {
        if (cJSON_AddStringToObject(access_type_listList, "", OpenAPI_access_type_ToString((intptr_t)node->data)) == NULL) {
            ogs_error("OpenAPI_snssai_tai_mapping_convertToJSON() failed [access_type_list]");
            goto end;
        }
    }
    }

    if (snssai_tai_mapping->supported_snssai_list) {
    cJSON *supported_snssai_listList = cJSON_AddArrayToObject(item, "supportedSnssaiList");
    if (supported_snssai_listList == NULL) {
        ogs_error("OpenAPI_snssai_tai_mapping_convertToJSON() failed [supported_snssai_list]");
        goto end;
    }
    OpenAPI_list_for_each(snssai_tai_mapping->supported_snssai_list, node) {
        cJSON *itemLocal = OpenAPI_supported_snssai_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_snssai_tai_mapping_convertToJSON() failed [supported_snssai_list]");
            goto end;
        }
        cJSON_AddItemToArray(supported_snssai_listList, itemLocal);
    }
    }

end:
    return item;
}

OpenAPI_snssai_tai_mapping_t *OpenAPI_snssai_tai_mapping_parseFromJSON(cJSON *snssai_tai_mappingJSON)
{
    OpenAPI_snssai_tai_mapping_t *snssai_tai_mapping_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *reporting_area = NULL;
    OpenAPI_target_area_t *reporting_area_local_nonprim = NULL;
    cJSON *access_type_list = NULL;
    OpenAPI_list_t *access_type_listList = NULL;
    cJSON *supported_snssai_list = NULL;
    OpenAPI_list_t *supported_snssai_listList = NULL;
    reporting_area = cJSON_GetObjectItemCaseSensitive(snssai_tai_mappingJSON, "reportingArea");
    if (!reporting_area) {
        ogs_error("OpenAPI_snssai_tai_mapping_parseFromJSON() failed [reporting_area]");
        goto end;
    }
    reporting_area_local_nonprim = OpenAPI_target_area_parseFromJSON(reporting_area);
    if (!reporting_area_local_nonprim) {
        ogs_error("OpenAPI_target_area_parseFromJSON failed [reporting_area]");
        goto end;
    }

    access_type_list = cJSON_GetObjectItemCaseSensitive(snssai_tai_mappingJSON, "accessTypeList");
    if (access_type_list) {
        cJSON *access_type_list_local = NULL;
        if (!cJSON_IsArray(access_type_list)) {
            ogs_error("OpenAPI_snssai_tai_mapping_parseFromJSON() failed [access_type_list]");
            goto end;
        }

        access_type_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(access_type_list_local, access_type_list) {
            OpenAPI_access_type_e localEnum = OpenAPI_access_type_NULL;
            if (!cJSON_IsString(access_type_list_local)) {
                ogs_error("OpenAPI_snssai_tai_mapping_parseFromJSON() failed [access_type_list]");
                goto end;
            }
            localEnum = OpenAPI_access_type_FromString(access_type_list_local->valuestring);
            if (!localEnum) {
                ogs_info("Enum value \"%s\" for field \"access_type_list\" is not supported. Ignoring it ...",
                         access_type_list_local->valuestring);
            } else {
                OpenAPI_list_add(access_type_listList, (void *)localEnum);
            }
        }
        if (access_type_listList->count == 0) {
            ogs_error("OpenAPI_snssai_tai_mapping_parseFromJSON() failed: Expected access_type_listList to not be empty (after ignoring unsupported enum values).");
            goto end;
        }
    }

    supported_snssai_list = cJSON_GetObjectItemCaseSensitive(snssai_tai_mappingJSON, "supportedSnssaiList");
    if (supported_snssai_list) {
        cJSON *supported_snssai_list_local = NULL;
        if (!cJSON_IsArray(supported_snssai_list)) {
            ogs_error("OpenAPI_snssai_tai_mapping_parseFromJSON() failed [supported_snssai_list]");
            goto end;
        }

        supported_snssai_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(supported_snssai_list_local, supported_snssai_list) {
            if (!cJSON_IsObject(supported_snssai_list_local)) {
                ogs_error("OpenAPI_snssai_tai_mapping_parseFromJSON() failed [supported_snssai_list]");
                goto end;
            }
            OpenAPI_supported_snssai_t *supported_snssai_listItem = OpenAPI_supported_snssai_parseFromJSON(supported_snssai_list_local);
            if (!supported_snssai_listItem) {
                ogs_error("No supported_snssai_listItem");
                goto end;
            }
            OpenAPI_list_add(supported_snssai_listList, supported_snssai_listItem);
        }
    }

    snssai_tai_mapping_local_var = OpenAPI_snssai_tai_mapping_create (
        reporting_area_local_nonprim,
        access_type_list ? access_type_listList : NULL,
        supported_snssai_list ? supported_snssai_listList : NULL
    );

    return snssai_tai_mapping_local_var;
end:
    if (reporting_area_local_nonprim) {
        OpenAPI_target_area_free(reporting_area_local_nonprim);
        reporting_area_local_nonprim = NULL;
    }
    if (access_type_listList) {
        OpenAPI_list_free(access_type_listList);
        access_type_listList = NULL;
    }
    if (supported_snssai_listList) {
        OpenAPI_list_for_each(supported_snssai_listList, node) {
            OpenAPI_supported_snssai_free(node->data);
        }
        OpenAPI_list_free(supported_snssai_listList);
        supported_snssai_listList = NULL;
    }
    return NULL;
}

OpenAPI_snssai_tai_mapping_t *OpenAPI_snssai_tai_mapping_copy(OpenAPI_snssai_tai_mapping_t *dst, OpenAPI_snssai_tai_mapping_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_snssai_tai_mapping_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_snssai_tai_mapping_convertToJSON() failed");
        return NULL;
    }

    content = cJSON_Print(item);
    cJSON_Delete(item);

    if (!content) {
        ogs_error("cJSON_Print() failed");
        return NULL;
    }

    item = cJSON_Parse(content);
    ogs_free(content);
    if (!item) {
        ogs_error("cJSON_Parse() failed");
        return NULL;
    }

    OpenAPI_snssai_tai_mapping_free(dst);
    dst = OpenAPI_snssai_tai_mapping_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

