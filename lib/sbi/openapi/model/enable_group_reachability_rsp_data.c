
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "enable_group_reachability_rsp_data.h"

OpenAPI_enable_group_reachability_rsp_data_t *OpenAPI_enable_group_reachability_rsp_data_create(
    OpenAPI_list_t *ue_connected_list,
    char *supported_features
)
{
    OpenAPI_enable_group_reachability_rsp_data_t *enable_group_reachability_rsp_data_local_var = ogs_malloc(sizeof(OpenAPI_enable_group_reachability_rsp_data_t));
    ogs_assert(enable_group_reachability_rsp_data_local_var);

    enable_group_reachability_rsp_data_local_var->ue_connected_list = ue_connected_list;
    enable_group_reachability_rsp_data_local_var->supported_features = supported_features;

    return enable_group_reachability_rsp_data_local_var;
}

void OpenAPI_enable_group_reachability_rsp_data_free(OpenAPI_enable_group_reachability_rsp_data_t *enable_group_reachability_rsp_data)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == enable_group_reachability_rsp_data) {
        return;
    }
    if (enable_group_reachability_rsp_data->ue_connected_list) {
        OpenAPI_list_for_each(enable_group_reachability_rsp_data->ue_connected_list, node) {
            ogs_free(node->data);
        }
        OpenAPI_list_free(enable_group_reachability_rsp_data->ue_connected_list);
        enable_group_reachability_rsp_data->ue_connected_list = NULL;
    }
    if (enable_group_reachability_rsp_data->supported_features) {
        ogs_free(enable_group_reachability_rsp_data->supported_features);
        enable_group_reachability_rsp_data->supported_features = NULL;
    }
    ogs_free(enable_group_reachability_rsp_data);
}

cJSON *OpenAPI_enable_group_reachability_rsp_data_convertToJSON(OpenAPI_enable_group_reachability_rsp_data_t *enable_group_reachability_rsp_data)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (enable_group_reachability_rsp_data == NULL) {
        ogs_error("OpenAPI_enable_group_reachability_rsp_data_convertToJSON() failed [EnableGroupReachabilityRspData]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (enable_group_reachability_rsp_data->ue_connected_list) {
    cJSON *ue_connected_listList = cJSON_AddArrayToObject(item, "ueConnectedList");
    if (ue_connected_listList == NULL) {
        ogs_error("OpenAPI_enable_group_reachability_rsp_data_convertToJSON() failed [ue_connected_list]");
        goto end;
    }
    OpenAPI_list_for_each(enable_group_reachability_rsp_data->ue_connected_list, node) {
        if (cJSON_AddStringToObject(ue_connected_listList, "", (char*)node->data) == NULL) {
            ogs_error("OpenAPI_enable_group_reachability_rsp_data_convertToJSON() failed [ue_connected_list]");
            goto end;
        }
    }
    }

    if (enable_group_reachability_rsp_data->supported_features) {
    if (cJSON_AddStringToObject(item, "supportedFeatures", enable_group_reachability_rsp_data->supported_features) == NULL) {
        ogs_error("OpenAPI_enable_group_reachability_rsp_data_convertToJSON() failed [supported_features]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_enable_group_reachability_rsp_data_t *OpenAPI_enable_group_reachability_rsp_data_parseFromJSON(cJSON *enable_group_reachability_rsp_dataJSON)
{
    OpenAPI_enable_group_reachability_rsp_data_t *enable_group_reachability_rsp_data_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *ue_connected_list = NULL;
    OpenAPI_list_t *ue_connected_listList = NULL;
    cJSON *supported_features = NULL;
    ue_connected_list = cJSON_GetObjectItemCaseSensitive(enable_group_reachability_rsp_dataJSON, "ueConnectedList");
    if (ue_connected_list) {
        cJSON *ue_connected_list_local = NULL;
        if (!cJSON_IsArray(ue_connected_list)) {
            ogs_error("OpenAPI_enable_group_reachability_rsp_data_parseFromJSON() failed [ue_connected_list]");
            goto end;
        }

        ue_connected_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(ue_connected_list_local, ue_connected_list) {
            double *localDouble = NULL;
            int *localInt = NULL;
            if (!cJSON_IsString(ue_connected_list_local)) {
                ogs_error("OpenAPI_enable_group_reachability_rsp_data_parseFromJSON() failed [ue_connected_list]");
                goto end;
            }
            OpenAPI_list_add(ue_connected_listList, ogs_strdup(ue_connected_list_local->valuestring));
        }
    }

    supported_features = cJSON_GetObjectItemCaseSensitive(enable_group_reachability_rsp_dataJSON, "supportedFeatures");
    if (supported_features) {
    if (!cJSON_IsString(supported_features) && !cJSON_IsNull(supported_features)) {
        ogs_error("OpenAPI_enable_group_reachability_rsp_data_parseFromJSON() failed [supported_features]");
        goto end;
    }
    }

    enable_group_reachability_rsp_data_local_var = OpenAPI_enable_group_reachability_rsp_data_create (
        ue_connected_list ? ue_connected_listList : NULL,
        supported_features && !cJSON_IsNull(supported_features) ? ogs_strdup(supported_features->valuestring) : NULL
    );

    return enable_group_reachability_rsp_data_local_var;
end:
    if (ue_connected_listList) {
        OpenAPI_list_for_each(ue_connected_listList, node) {
            ogs_free(node->data);
        }
        OpenAPI_list_free(ue_connected_listList);
        ue_connected_listList = NULL;
    }
    return NULL;
}

OpenAPI_enable_group_reachability_rsp_data_t *OpenAPI_enable_group_reachability_rsp_data_copy(OpenAPI_enable_group_reachability_rsp_data_t *dst, OpenAPI_enable_group_reachability_rsp_data_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_enable_group_reachability_rsp_data_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_enable_group_reachability_rsp_data_convertToJSON() failed");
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

    OpenAPI_enable_group_reachability_rsp_data_free(dst);
    dst = OpenAPI_enable_group_reachability_rsp_data_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

