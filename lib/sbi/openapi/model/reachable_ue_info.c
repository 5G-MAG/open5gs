
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "reachable_ue_info.h"

OpenAPI_reachable_ue_info_t *OpenAPI_reachable_ue_info_create(
    OpenAPI_list_t *ue_list,
    OpenAPI_user_location_t *user_location
)
{
    OpenAPI_reachable_ue_info_t *reachable_ue_info_local_var = ogs_malloc(sizeof(OpenAPI_reachable_ue_info_t));
    ogs_assert(reachable_ue_info_local_var);

    reachable_ue_info_local_var->ue_list = ue_list;
    reachable_ue_info_local_var->user_location = user_location;

    return reachable_ue_info_local_var;
}

void OpenAPI_reachable_ue_info_free(OpenAPI_reachable_ue_info_t *reachable_ue_info)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == reachable_ue_info) {
        return;
    }
    if (reachable_ue_info->ue_list) {
        OpenAPI_list_for_each(reachable_ue_info->ue_list, node) {
            ogs_free(node->data);
        }
        OpenAPI_list_free(reachable_ue_info->ue_list);
        reachable_ue_info->ue_list = NULL;
    }
    if (reachable_ue_info->user_location) {
        OpenAPI_user_location_free(reachable_ue_info->user_location);
        reachable_ue_info->user_location = NULL;
    }
    ogs_free(reachable_ue_info);
}

cJSON *OpenAPI_reachable_ue_info_convertToJSON(OpenAPI_reachable_ue_info_t *reachable_ue_info)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (reachable_ue_info == NULL) {
        ogs_error("OpenAPI_reachable_ue_info_convertToJSON() failed [ReachableUeInfo]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (!reachable_ue_info->ue_list) {
        ogs_error("OpenAPI_reachable_ue_info_convertToJSON() failed [ue_list]");
        return NULL;
    }
    cJSON *ue_listList = cJSON_AddArrayToObject(item, "ueList");
    if (ue_listList == NULL) {
        ogs_error("OpenAPI_reachable_ue_info_convertToJSON() failed [ue_list]");
        goto end;
    }
    OpenAPI_list_for_each(reachable_ue_info->ue_list, node) {
        if (cJSON_AddStringToObject(ue_listList, "", (char*)node->data) == NULL) {
            ogs_error("OpenAPI_reachable_ue_info_convertToJSON() failed [ue_list]");
            goto end;
        }
    }

    if (reachable_ue_info->user_location) {
    cJSON *user_location_local_JSON = OpenAPI_user_location_convertToJSON(reachable_ue_info->user_location);
    if (user_location_local_JSON == NULL) {
        ogs_error("OpenAPI_reachable_ue_info_convertToJSON() failed [user_location]");
        goto end;
    }
    cJSON_AddItemToObject(item, "userLocation", user_location_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_reachable_ue_info_convertToJSON() failed [user_location]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_reachable_ue_info_t *OpenAPI_reachable_ue_info_parseFromJSON(cJSON *reachable_ue_infoJSON)
{
    OpenAPI_reachable_ue_info_t *reachable_ue_info_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *ue_list = NULL;
    OpenAPI_list_t *ue_listList = NULL;
    cJSON *user_location = NULL;
    OpenAPI_user_location_t *user_location_local_nonprim = NULL;
    ue_list = cJSON_GetObjectItemCaseSensitive(reachable_ue_infoJSON, "ueList");
    if (!ue_list) {
        ogs_error("OpenAPI_reachable_ue_info_parseFromJSON() failed [ue_list]");
        goto end;
    }
        cJSON *ue_list_local = NULL;
        if (!cJSON_IsArray(ue_list)) {
            ogs_error("OpenAPI_reachable_ue_info_parseFromJSON() failed [ue_list]");
            goto end;
        }

        ue_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(ue_list_local, ue_list) {
            double *localDouble = NULL;
            int *localInt = NULL;
            if (!cJSON_IsString(ue_list_local)) {
                ogs_error("OpenAPI_reachable_ue_info_parseFromJSON() failed [ue_list]");
                goto end;
            }
            OpenAPI_list_add(ue_listList, ogs_strdup(ue_list_local->valuestring));
        }

    user_location = cJSON_GetObjectItemCaseSensitive(reachable_ue_infoJSON, "userLocation");
    if (user_location) {
    user_location_local_nonprim = OpenAPI_user_location_parseFromJSON(user_location);
    if (!user_location_local_nonprim) {
        ogs_error("OpenAPI_user_location_parseFromJSON failed [user_location]");
        goto end;
    }
    }

    reachable_ue_info_local_var = OpenAPI_reachable_ue_info_create (
        ue_listList,
        user_location ? user_location_local_nonprim : NULL
    );

    return reachable_ue_info_local_var;
end:
    if (ue_listList) {
        OpenAPI_list_for_each(ue_listList, node) {
            ogs_free(node->data);
        }
        OpenAPI_list_free(ue_listList);
        ue_listList = NULL;
    }
    if (user_location_local_nonprim) {
        OpenAPI_user_location_free(user_location_local_nonprim);
        user_location_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_reachable_ue_info_t *OpenAPI_reachable_ue_info_copy(OpenAPI_reachable_ue_info_t *dst, OpenAPI_reachable_ue_info_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_reachable_ue_info_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_reachable_ue_info_convertToJSON() failed");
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

    OpenAPI_reachable_ue_info_free(dst);
    dst = OpenAPI_reachable_ue_info_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

