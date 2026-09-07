
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "reachability_notification_data.h"

OpenAPI_reachability_notification_data_t *OpenAPI_reachability_notification_data_create(
    OpenAPI_list_t *reachable_ue_list,
    OpenAPI_list_t *unreachable_ue_list
)
{
    OpenAPI_reachability_notification_data_t *reachability_notification_data_local_var = ogs_malloc(sizeof(OpenAPI_reachability_notification_data_t));
    ogs_assert(reachability_notification_data_local_var);

    reachability_notification_data_local_var->reachable_ue_list = reachable_ue_list;
    reachability_notification_data_local_var->unreachable_ue_list = unreachable_ue_list;

    return reachability_notification_data_local_var;
}

void OpenAPI_reachability_notification_data_free(OpenAPI_reachability_notification_data_t *reachability_notification_data)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == reachability_notification_data) {
        return;
    }
    if (reachability_notification_data->reachable_ue_list) {
        OpenAPI_list_for_each(reachability_notification_data->reachable_ue_list, node) {
            OpenAPI_reachable_ue_info_free(node->data);
        }
        OpenAPI_list_free(reachability_notification_data->reachable_ue_list);
        reachability_notification_data->reachable_ue_list = NULL;
    }
    if (reachability_notification_data->unreachable_ue_list) {
        OpenAPI_list_for_each(reachability_notification_data->unreachable_ue_list, node) {
            ogs_free(node->data);
        }
        OpenAPI_list_free(reachability_notification_data->unreachable_ue_list);
        reachability_notification_data->unreachable_ue_list = NULL;
    }
    ogs_free(reachability_notification_data);
}

cJSON *OpenAPI_reachability_notification_data_convertToJSON(OpenAPI_reachability_notification_data_t *reachability_notification_data)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (reachability_notification_data == NULL) {
        ogs_error("OpenAPI_reachability_notification_data_convertToJSON() failed [ReachabilityNotificationData]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (reachability_notification_data->reachable_ue_list) {
    cJSON *reachable_ue_listList = cJSON_AddArrayToObject(item, "reachableUeList");
    if (reachable_ue_listList == NULL) {
        ogs_error("OpenAPI_reachability_notification_data_convertToJSON() failed [reachable_ue_list]");
        goto end;
    }
    OpenAPI_list_for_each(reachability_notification_data->reachable_ue_list, node) {
        cJSON *itemLocal = OpenAPI_reachable_ue_info_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_reachability_notification_data_convertToJSON() failed [reachable_ue_list]");
            goto end;
        }
        cJSON_AddItemToArray(reachable_ue_listList, itemLocal);
    }
    }

    if (reachability_notification_data->unreachable_ue_list) {
    cJSON *unreachable_ue_listList = cJSON_AddArrayToObject(item, "unreachableUeList");
    if (unreachable_ue_listList == NULL) {
        ogs_error("OpenAPI_reachability_notification_data_convertToJSON() failed [unreachable_ue_list]");
        goto end;
    }
    OpenAPI_list_for_each(reachability_notification_data->unreachable_ue_list, node) {
        if (cJSON_AddStringToObject(unreachable_ue_listList, "", (char*)node->data) == NULL) {
            ogs_error("OpenAPI_reachability_notification_data_convertToJSON() failed [unreachable_ue_list]");
            goto end;
        }
    }
    }

end:
    return item;
}

OpenAPI_reachability_notification_data_t *OpenAPI_reachability_notification_data_parseFromJSON(cJSON *reachability_notification_dataJSON)
{
    OpenAPI_reachability_notification_data_t *reachability_notification_data_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *reachable_ue_list = NULL;
    OpenAPI_list_t *reachable_ue_listList = NULL;
    cJSON *unreachable_ue_list = NULL;
    OpenAPI_list_t *unreachable_ue_listList = NULL;
    reachable_ue_list = cJSON_GetObjectItemCaseSensitive(reachability_notification_dataJSON, "reachableUeList");
    if (reachable_ue_list) {
        cJSON *reachable_ue_list_local = NULL;
        if (!cJSON_IsArray(reachable_ue_list)) {
            ogs_error("OpenAPI_reachability_notification_data_parseFromJSON() failed [reachable_ue_list]");
            goto end;
        }

        reachable_ue_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(reachable_ue_list_local, reachable_ue_list) {
            if (!cJSON_IsObject(reachable_ue_list_local)) {
                ogs_error("OpenAPI_reachability_notification_data_parseFromJSON() failed [reachable_ue_list]");
                goto end;
            }
            OpenAPI_reachable_ue_info_t *reachable_ue_listItem = OpenAPI_reachable_ue_info_parseFromJSON(reachable_ue_list_local);
            if (!reachable_ue_listItem) {
                ogs_error("No reachable_ue_listItem");
                goto end;
            }
            OpenAPI_list_add(reachable_ue_listList, reachable_ue_listItem);
        }
    }

    unreachable_ue_list = cJSON_GetObjectItemCaseSensitive(reachability_notification_dataJSON, "unreachableUeList");
    if (unreachable_ue_list) {
        cJSON *unreachable_ue_list_local = NULL;
        if (!cJSON_IsArray(unreachable_ue_list)) {
            ogs_error("OpenAPI_reachability_notification_data_parseFromJSON() failed [unreachable_ue_list]");
            goto end;
        }

        unreachable_ue_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(unreachable_ue_list_local, unreachable_ue_list) {
            double *localDouble = NULL;
            int *localInt = NULL;
            if (!cJSON_IsString(unreachable_ue_list_local)) {
                ogs_error("OpenAPI_reachability_notification_data_parseFromJSON() failed [unreachable_ue_list]");
                goto end;
            }
            OpenAPI_list_add(unreachable_ue_listList, ogs_strdup(unreachable_ue_list_local->valuestring));
        }
    }

    reachability_notification_data_local_var = OpenAPI_reachability_notification_data_create (
        reachable_ue_list ? reachable_ue_listList : NULL,
        unreachable_ue_list ? unreachable_ue_listList : NULL
    );

    return reachability_notification_data_local_var;
end:
    if (reachable_ue_listList) {
        OpenAPI_list_for_each(reachable_ue_listList, node) {
            OpenAPI_reachable_ue_info_free(node->data);
        }
        OpenAPI_list_free(reachable_ue_listList);
        reachable_ue_listList = NULL;
    }
    if (unreachable_ue_listList) {
        OpenAPI_list_for_each(unreachable_ue_listList, node) {
            ogs_free(node->data);
        }
        OpenAPI_list_free(unreachable_ue_listList);
        unreachable_ue_listList = NULL;
    }
    return NULL;
}

OpenAPI_reachability_notification_data_t *OpenAPI_reachability_notification_data_copy(OpenAPI_reachability_notification_data_t *dst, OpenAPI_reachability_notification_data_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_reachability_notification_data_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_reachability_notification_data_convertToJSON() failed");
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

    OpenAPI_reachability_notification_data_free(dst);
    dst = OpenAPI_reachability_notification_data_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

