
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "enable_group_reachability_req_data.h"

OpenAPI_enable_group_reachability_req_data_t *OpenAPI_enable_group_reachability_req_data_create(
    OpenAPI_list_t *ue_info_list,
    OpenAPI_tmgi_t *tmgi,
    char *reachability_notify_uri,
    bool is_mbs_service_area_null,
    OpenAPI_mbs_service_area_t *mbs_service_area,
    OpenAPI_list_t *mbs_service_area_info_list,
    OpenAPI_arp_t *arp,
    bool is__5qi,
    int _5qi,
    char *supported_features
)
{
    OpenAPI_enable_group_reachability_req_data_t *enable_group_reachability_req_data_local_var = ogs_malloc(sizeof(OpenAPI_enable_group_reachability_req_data_t));
    ogs_assert(enable_group_reachability_req_data_local_var);

    enable_group_reachability_req_data_local_var->ue_info_list = ue_info_list;
    enable_group_reachability_req_data_local_var->tmgi = tmgi;
    enable_group_reachability_req_data_local_var->reachability_notify_uri = reachability_notify_uri;
    enable_group_reachability_req_data_local_var->is_mbs_service_area_null = is_mbs_service_area_null;
    enable_group_reachability_req_data_local_var->mbs_service_area = mbs_service_area;
    enable_group_reachability_req_data_local_var->mbs_service_area_info_list = mbs_service_area_info_list;
    enable_group_reachability_req_data_local_var->arp = arp;
    enable_group_reachability_req_data_local_var->is__5qi = is__5qi;
    enable_group_reachability_req_data_local_var->_5qi = _5qi;
    enable_group_reachability_req_data_local_var->supported_features = supported_features;

    return enable_group_reachability_req_data_local_var;
}

void OpenAPI_enable_group_reachability_req_data_free(OpenAPI_enable_group_reachability_req_data_t *enable_group_reachability_req_data)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == enable_group_reachability_req_data) {
        return;
    }
    if (enable_group_reachability_req_data->ue_info_list) {
        OpenAPI_list_for_each(enable_group_reachability_req_data->ue_info_list, node) {
            OpenAPI_ue_info_free(node->data);
        }
        OpenAPI_list_free(enable_group_reachability_req_data->ue_info_list);
        enable_group_reachability_req_data->ue_info_list = NULL;
    }
    if (enable_group_reachability_req_data->tmgi) {
        OpenAPI_tmgi_free(enable_group_reachability_req_data->tmgi);
        enable_group_reachability_req_data->tmgi = NULL;
    }
    if (enable_group_reachability_req_data->reachability_notify_uri) {
        ogs_free(enable_group_reachability_req_data->reachability_notify_uri);
        enable_group_reachability_req_data->reachability_notify_uri = NULL;
    }
    if (enable_group_reachability_req_data->mbs_service_area) {
        OpenAPI_mbs_service_area_free(enable_group_reachability_req_data->mbs_service_area);
        enable_group_reachability_req_data->mbs_service_area = NULL;
    }
    if (enable_group_reachability_req_data->mbs_service_area_info_list) {
        OpenAPI_list_for_each(enable_group_reachability_req_data->mbs_service_area_info_list, node) {
            OpenAPI_mbs_service_area_info_free(node->data);
        }
        OpenAPI_list_free(enable_group_reachability_req_data->mbs_service_area_info_list);
        enable_group_reachability_req_data->mbs_service_area_info_list = NULL;
    }
    if (enable_group_reachability_req_data->arp) {
        OpenAPI_arp_free(enable_group_reachability_req_data->arp);
        enable_group_reachability_req_data->arp = NULL;
    }
    if (enable_group_reachability_req_data->supported_features) {
        ogs_free(enable_group_reachability_req_data->supported_features);
        enable_group_reachability_req_data->supported_features = NULL;
    }
    ogs_free(enable_group_reachability_req_data);
}

cJSON *OpenAPI_enable_group_reachability_req_data_convertToJSON(OpenAPI_enable_group_reachability_req_data_t *enable_group_reachability_req_data)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (enable_group_reachability_req_data == NULL) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [EnableGroupReachabilityReqData]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (!enable_group_reachability_req_data->ue_info_list) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [ue_info_list]");
        return NULL;
    }
    cJSON *ue_info_listList = cJSON_AddArrayToObject(item, "ueInfoList");
    if (ue_info_listList == NULL) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [ue_info_list]");
        goto end;
    }
    OpenAPI_list_for_each(enable_group_reachability_req_data->ue_info_list, node) {
        cJSON *itemLocal = OpenAPI_ue_info_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [ue_info_list]");
            goto end;
        }
        cJSON_AddItemToArray(ue_info_listList, itemLocal);
    }

    if (!enable_group_reachability_req_data->tmgi) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [tmgi]");
        return NULL;
    }
    cJSON *tmgi_local_JSON = OpenAPI_tmgi_convertToJSON(enable_group_reachability_req_data->tmgi);
    if (tmgi_local_JSON == NULL) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [tmgi]");
        goto end;
    }
    cJSON_AddItemToObject(item, "tmgi", tmgi_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [tmgi]");
        goto end;
    }

    if (enable_group_reachability_req_data->reachability_notify_uri) {
    if (cJSON_AddStringToObject(item, "reachabilityNotifyUri", enable_group_reachability_req_data->reachability_notify_uri) == NULL) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [reachability_notify_uri]");
        goto end;
    }
    }

    if (enable_group_reachability_req_data->mbs_service_area) {
    cJSON *mbs_service_area_local_JSON = OpenAPI_mbs_service_area_convertToJSON(enable_group_reachability_req_data->mbs_service_area);
    if (mbs_service_area_local_JSON == NULL) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [mbs_service_area]");
        goto end;
    }
    cJSON_AddItemToObject(item, "mbsServiceArea", mbs_service_area_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [mbs_service_area]");
        goto end;
    }
    } else if (enable_group_reachability_req_data->is_mbs_service_area_null) {
        if (cJSON_AddNullToObject(item, "mbsServiceArea") == NULL) {
            ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [mbs_service_area]");
            goto end;
        }
    }

    if (enable_group_reachability_req_data->mbs_service_area_info_list) {
    cJSON *mbs_service_area_info_listList = cJSON_AddArrayToObject(item, "mbsServiceAreaInfoList");
    if (mbs_service_area_info_listList == NULL) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [mbs_service_area_info_list]");
        goto end;
    }
    OpenAPI_list_for_each(enable_group_reachability_req_data->mbs_service_area_info_list, node) {
        cJSON *itemLocal = OpenAPI_mbs_service_area_info_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [mbs_service_area_info_list]");
            goto end;
        }
        cJSON_AddItemToArray(mbs_service_area_info_listList, itemLocal);
    }
    }

    if (enable_group_reachability_req_data->arp) {
    cJSON *arp_local_JSON = OpenAPI_arp_convertToJSON(enable_group_reachability_req_data->arp);
    if (arp_local_JSON == NULL) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [arp]");
        goto end;
    }
    cJSON_AddItemToObject(item, "arp", arp_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [arp]");
        goto end;
    }
    }

    if (enable_group_reachability_req_data->is__5qi) {
    if (cJSON_AddNumberToObject(item, "5qi", enable_group_reachability_req_data->_5qi) == NULL) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [_5qi]");
        goto end;
    }
    }

    if (enable_group_reachability_req_data->supported_features) {
    if (cJSON_AddStringToObject(item, "supportedFeatures", enable_group_reachability_req_data->supported_features) == NULL) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed [supported_features]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_enable_group_reachability_req_data_t *OpenAPI_enable_group_reachability_req_data_parseFromJSON(cJSON *enable_group_reachability_req_dataJSON)
{
    OpenAPI_enable_group_reachability_req_data_t *enable_group_reachability_req_data_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *ue_info_list = NULL;
    OpenAPI_list_t *ue_info_listList = NULL;
    cJSON *tmgi = NULL;
    OpenAPI_tmgi_t *tmgi_local_nonprim = NULL;
    cJSON *reachability_notify_uri = NULL;
    cJSON *mbs_service_area = NULL;
    OpenAPI_mbs_service_area_t *mbs_service_area_local_nonprim = NULL;
    cJSON *mbs_service_area_info_list = NULL;
    OpenAPI_list_t *mbs_service_area_info_listList = NULL;
    cJSON *arp = NULL;
    OpenAPI_arp_t *arp_local_nonprim = NULL;
    cJSON *_5qi = NULL;
    cJSON *supported_features = NULL;
    ue_info_list = cJSON_GetObjectItemCaseSensitive(enable_group_reachability_req_dataJSON, "ueInfoList");
    if (!ue_info_list) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_parseFromJSON() failed [ue_info_list]");
        goto end;
    }
        cJSON *ue_info_list_local = NULL;
        if (!cJSON_IsArray(ue_info_list)) {
            ogs_error("OpenAPI_enable_group_reachability_req_data_parseFromJSON() failed [ue_info_list]");
            goto end;
        }

        ue_info_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(ue_info_list_local, ue_info_list) {
            if (!cJSON_IsObject(ue_info_list_local)) {
                ogs_error("OpenAPI_enable_group_reachability_req_data_parseFromJSON() failed [ue_info_list]");
                goto end;
            }
            OpenAPI_ue_info_t *ue_info_listItem = OpenAPI_ue_info_parseFromJSON(ue_info_list_local);
            if (!ue_info_listItem) {
                ogs_error("No ue_info_listItem");
                goto end;
            }
            OpenAPI_list_add(ue_info_listList, ue_info_listItem);
        }

    tmgi = cJSON_GetObjectItemCaseSensitive(enable_group_reachability_req_dataJSON, "tmgi");
    if (!tmgi) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_parseFromJSON() failed [tmgi]");
        goto end;
    }
    tmgi_local_nonprim = OpenAPI_tmgi_parseFromJSON(tmgi);
    if (!tmgi_local_nonprim) {
        ogs_error("OpenAPI_tmgi_parseFromJSON failed [tmgi]");
        goto end;
    }

    reachability_notify_uri = cJSON_GetObjectItemCaseSensitive(enable_group_reachability_req_dataJSON, "reachabilityNotifyUri");
    if (reachability_notify_uri) {
    if (!cJSON_IsString(reachability_notify_uri) && !cJSON_IsNull(reachability_notify_uri)) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_parseFromJSON() failed [reachability_notify_uri]");
        goto end;
    }
    }

    mbs_service_area = cJSON_GetObjectItemCaseSensitive(enable_group_reachability_req_dataJSON, "mbsServiceArea");
    if (mbs_service_area) {
    if (!cJSON_IsNull(mbs_service_area)) {
    mbs_service_area_local_nonprim = OpenAPI_mbs_service_area_parseFromJSON(mbs_service_area);
    if (!mbs_service_area_local_nonprim) {
        ogs_error("OpenAPI_mbs_service_area_parseFromJSON failed [mbs_service_area]");
        goto end;
    }
    }
    }

    mbs_service_area_info_list = cJSON_GetObjectItemCaseSensitive(enable_group_reachability_req_dataJSON, "mbsServiceAreaInfoList");
    if (mbs_service_area_info_list) {
        cJSON *mbs_service_area_info_list_local = NULL;
        if (!cJSON_IsArray(mbs_service_area_info_list)) {
            ogs_error("OpenAPI_enable_group_reachability_req_data_parseFromJSON() failed [mbs_service_area_info_list]");
            goto end;
        }

        mbs_service_area_info_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(mbs_service_area_info_list_local, mbs_service_area_info_list) {
            if (!cJSON_IsObject(mbs_service_area_info_list_local)) {
                ogs_error("OpenAPI_enable_group_reachability_req_data_parseFromJSON() failed [mbs_service_area_info_list]");
                goto end;
            }
            OpenAPI_mbs_service_area_info_t *mbs_service_area_info_listItem = OpenAPI_mbs_service_area_info_parseFromJSON(mbs_service_area_info_list_local);
            if (!mbs_service_area_info_listItem) {
                ogs_error("No mbs_service_area_info_listItem");
                goto end;
            }
            OpenAPI_list_add(mbs_service_area_info_listList, mbs_service_area_info_listItem);
        }
    }

    arp = cJSON_GetObjectItemCaseSensitive(enable_group_reachability_req_dataJSON, "arp");
    if (arp) {
    arp_local_nonprim = OpenAPI_arp_parseFromJSON(arp);
    if (!arp_local_nonprim) {
        ogs_error("OpenAPI_arp_parseFromJSON failed [arp]");
        goto end;
    }
    }

    _5qi = cJSON_GetObjectItemCaseSensitive(enable_group_reachability_req_dataJSON, "5qi");
    if (_5qi) {
    if (!cJSON_IsNumber(_5qi)) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_parseFromJSON() failed [_5qi]");
        goto end;
    }
    }

    supported_features = cJSON_GetObjectItemCaseSensitive(enable_group_reachability_req_dataJSON, "supportedFeatures");
    if (supported_features) {
    if (!cJSON_IsString(supported_features) && !cJSON_IsNull(supported_features)) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_parseFromJSON() failed [supported_features]");
        goto end;
    }
    }

    enable_group_reachability_req_data_local_var = OpenAPI_enable_group_reachability_req_data_create (
        ue_info_listList,
        tmgi_local_nonprim,
        reachability_notify_uri && !cJSON_IsNull(reachability_notify_uri) ? ogs_strdup(reachability_notify_uri->valuestring) : NULL,
        mbs_service_area && cJSON_IsNull(mbs_service_area) ? true : false,
        mbs_service_area ? mbs_service_area_local_nonprim : NULL,
        mbs_service_area_info_list ? mbs_service_area_info_listList : NULL,
        arp ? arp_local_nonprim : NULL,
        _5qi ? true : false,
        _5qi ? _5qi->valuedouble : 0,
        supported_features && !cJSON_IsNull(supported_features) ? ogs_strdup(supported_features->valuestring) : NULL
    );

    return enable_group_reachability_req_data_local_var;
end:
    if (ue_info_listList) {
        OpenAPI_list_for_each(ue_info_listList, node) {
            OpenAPI_ue_info_free(node->data);
        }
        OpenAPI_list_free(ue_info_listList);
        ue_info_listList = NULL;
    }
    if (tmgi_local_nonprim) {
        OpenAPI_tmgi_free(tmgi_local_nonprim);
        tmgi_local_nonprim = NULL;
    }
    if (mbs_service_area_local_nonprim) {
        OpenAPI_mbs_service_area_free(mbs_service_area_local_nonprim);
        mbs_service_area_local_nonprim = NULL;
    }
    if (mbs_service_area_info_listList) {
        OpenAPI_list_for_each(mbs_service_area_info_listList, node) {
            OpenAPI_mbs_service_area_info_free(node->data);
        }
        OpenAPI_list_free(mbs_service_area_info_listList);
        mbs_service_area_info_listList = NULL;
    }
    if (arp_local_nonprim) {
        OpenAPI_arp_free(arp_local_nonprim);
        arp_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_enable_group_reachability_req_data_t *OpenAPI_enable_group_reachability_req_data_copy(OpenAPI_enable_group_reachability_req_data_t *dst, OpenAPI_enable_group_reachability_req_data_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_enable_group_reachability_req_data_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_enable_group_reachability_req_data_convertToJSON() failed");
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

    OpenAPI_enable_group_reachability_req_data_free(dst);
    dst = OpenAPI_enable_group_reachability_req_data_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

