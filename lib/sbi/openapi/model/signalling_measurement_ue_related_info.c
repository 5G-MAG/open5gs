
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "signalling_measurement_ue_related_info.h"

OpenAPI_signalling_measurement_ue_related_info_t *OpenAPI_signalling_measurement_ue_related_info_create(
    OpenAPI_list_t *ue_related_info_list
)
{
    OpenAPI_signalling_measurement_ue_related_info_t *signalling_measurement_ue_related_info_local_var = ogs_malloc(sizeof(OpenAPI_signalling_measurement_ue_related_info_t));
    ogs_assert(signalling_measurement_ue_related_info_local_var);

    signalling_measurement_ue_related_info_local_var->ue_related_info_list = ue_related_info_list;

    return signalling_measurement_ue_related_info_local_var;
}

void OpenAPI_signalling_measurement_ue_related_info_free(OpenAPI_signalling_measurement_ue_related_info_t *signalling_measurement_ue_related_info)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == signalling_measurement_ue_related_info) {
        return;
    }
    if (signalling_measurement_ue_related_info->ue_related_info_list) {
        OpenAPI_list_for_each(signalling_measurement_ue_related_info->ue_related_info_list, node) {
            OpenAPI_ue_related_info_free(node->data);
        }
        OpenAPI_list_free(signalling_measurement_ue_related_info->ue_related_info_list);
        signalling_measurement_ue_related_info->ue_related_info_list = NULL;
    }
    ogs_free(signalling_measurement_ue_related_info);
}

cJSON *OpenAPI_signalling_measurement_ue_related_info_convertToJSON(OpenAPI_signalling_measurement_ue_related_info_t *signalling_measurement_ue_related_info)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (signalling_measurement_ue_related_info == NULL) {
        ogs_error("OpenAPI_signalling_measurement_ue_related_info_convertToJSON() failed [SignallingMeasurementUeRelatedInfo]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (signalling_measurement_ue_related_info->ue_related_info_list) {
    cJSON *ue_related_info_listList = cJSON_AddArrayToObject(item, "ueRelatedInfoList");
    if (ue_related_info_listList == NULL) {
        ogs_error("OpenAPI_signalling_measurement_ue_related_info_convertToJSON() failed [ue_related_info_list]");
        goto end;
    }
    OpenAPI_list_for_each(signalling_measurement_ue_related_info->ue_related_info_list, node) {
        cJSON *itemLocal = OpenAPI_ue_related_info_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_signalling_measurement_ue_related_info_convertToJSON() failed [ue_related_info_list]");
            goto end;
        }
        cJSON_AddItemToArray(ue_related_info_listList, itemLocal);
    }
    }

end:
    return item;
}

OpenAPI_signalling_measurement_ue_related_info_t *OpenAPI_signalling_measurement_ue_related_info_parseFromJSON(cJSON *signalling_measurement_ue_related_infoJSON)
{
    OpenAPI_signalling_measurement_ue_related_info_t *signalling_measurement_ue_related_info_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *ue_related_info_list = NULL;
    OpenAPI_list_t *ue_related_info_listList = NULL;
    ue_related_info_list = cJSON_GetObjectItemCaseSensitive(signalling_measurement_ue_related_infoJSON, "ueRelatedInfoList");
    if (ue_related_info_list) {
        cJSON *ue_related_info_list_local = NULL;
        if (!cJSON_IsArray(ue_related_info_list)) {
            ogs_error("OpenAPI_signalling_measurement_ue_related_info_parseFromJSON() failed [ue_related_info_list]");
            goto end;
        }

        ue_related_info_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(ue_related_info_list_local, ue_related_info_list) {
            if (!cJSON_IsObject(ue_related_info_list_local)) {
                ogs_error("OpenAPI_signalling_measurement_ue_related_info_parseFromJSON() failed [ue_related_info_list]");
                goto end;
            }
            OpenAPI_ue_related_info_t *ue_related_info_listItem = OpenAPI_ue_related_info_parseFromJSON(ue_related_info_list_local);
            if (!ue_related_info_listItem) {
                ogs_error("No ue_related_info_listItem");
                goto end;
            }
            OpenAPI_list_add(ue_related_info_listList, ue_related_info_listItem);
        }
    }

    signalling_measurement_ue_related_info_local_var = OpenAPI_signalling_measurement_ue_related_info_create (
        ue_related_info_list ? ue_related_info_listList : NULL
    );

    return signalling_measurement_ue_related_info_local_var;
end:
    if (ue_related_info_listList) {
        OpenAPI_list_for_each(ue_related_info_listList, node) {
            OpenAPI_ue_related_info_free(node->data);
        }
        OpenAPI_list_free(ue_related_info_listList);
        ue_related_info_listList = NULL;
    }
    return NULL;
}

OpenAPI_signalling_measurement_ue_related_info_t *OpenAPI_signalling_measurement_ue_related_info_copy(OpenAPI_signalling_measurement_ue_related_info_t *dst, OpenAPI_signalling_measurement_ue_related_info_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_signalling_measurement_ue_related_info_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_signalling_measurement_ue_related_info_convertToJSON() failed");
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

    OpenAPI_signalling_measurement_ue_related_info_free(dst);
    dst = OpenAPI_signalling_measurement_ue_related_info_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

