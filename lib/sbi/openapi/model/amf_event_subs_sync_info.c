
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "amf_event_subs_sync_info.h"

OpenAPI_amf_event_subs_sync_info_t *OpenAPI_amf_event_subs_sync_info_create(
    OpenAPI_list_t *subscription_list
)
{
    OpenAPI_amf_event_subs_sync_info_t *amf_event_subs_sync_info_local_var = ogs_malloc(sizeof(OpenAPI_amf_event_subs_sync_info_t));
    ogs_assert(amf_event_subs_sync_info_local_var);

    amf_event_subs_sync_info_local_var->subscription_list = subscription_list;

    return amf_event_subs_sync_info_local_var;
}

void OpenAPI_amf_event_subs_sync_info_free(OpenAPI_amf_event_subs_sync_info_t *amf_event_subs_sync_info)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == amf_event_subs_sync_info) {
        return;
    }
    if (amf_event_subs_sync_info->subscription_list) {
        OpenAPI_list_for_each(amf_event_subs_sync_info->subscription_list, node) {
            OpenAPI_amf_event_subscription_info_free(node->data);
        }
        OpenAPI_list_free(amf_event_subs_sync_info->subscription_list);
        amf_event_subs_sync_info->subscription_list = NULL;
    }
    ogs_free(amf_event_subs_sync_info);
}

cJSON *OpenAPI_amf_event_subs_sync_info_convertToJSON(OpenAPI_amf_event_subs_sync_info_t *amf_event_subs_sync_info)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (amf_event_subs_sync_info == NULL) {
        ogs_error("OpenAPI_amf_event_subs_sync_info_convertToJSON() failed [AmfEventSubsSyncInfo]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (!amf_event_subs_sync_info->subscription_list) {
        ogs_error("OpenAPI_amf_event_subs_sync_info_convertToJSON() failed [subscription_list]");
        return NULL;
    }
    cJSON *subscription_listList = cJSON_AddArrayToObject(item, "subscriptionList");
    if (subscription_listList == NULL) {
        ogs_error("OpenAPI_amf_event_subs_sync_info_convertToJSON() failed [subscription_list]");
        goto end;
    }
    OpenAPI_list_for_each(amf_event_subs_sync_info->subscription_list, node) {
        cJSON *itemLocal = OpenAPI_amf_event_subscription_info_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_amf_event_subs_sync_info_convertToJSON() failed [subscription_list]");
            goto end;
        }
        cJSON_AddItemToArray(subscription_listList, itemLocal);
    }

end:
    return item;
}

OpenAPI_amf_event_subs_sync_info_t *OpenAPI_amf_event_subs_sync_info_parseFromJSON(cJSON *amf_event_subs_sync_infoJSON)
{
    OpenAPI_amf_event_subs_sync_info_t *amf_event_subs_sync_info_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *subscription_list = NULL;
    OpenAPI_list_t *subscription_listList = NULL;
    subscription_list = cJSON_GetObjectItemCaseSensitive(amf_event_subs_sync_infoJSON, "subscriptionList");
    if (!subscription_list) {
        ogs_error("OpenAPI_amf_event_subs_sync_info_parseFromJSON() failed [subscription_list]");
        goto end;
    }
        cJSON *subscription_list_local = NULL;
        if (!cJSON_IsArray(subscription_list)) {
            ogs_error("OpenAPI_amf_event_subs_sync_info_parseFromJSON() failed [subscription_list]");
            goto end;
        }

        subscription_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(subscription_list_local, subscription_list) {
            if (!cJSON_IsObject(subscription_list_local)) {
                ogs_error("OpenAPI_amf_event_subs_sync_info_parseFromJSON() failed [subscription_list]");
                goto end;
            }
            OpenAPI_amf_event_subscription_info_t *subscription_listItem = OpenAPI_amf_event_subscription_info_parseFromJSON(subscription_list_local);
            if (!subscription_listItem) {
                ogs_error("No subscription_listItem");
                goto end;
            }
            OpenAPI_list_add(subscription_listList, subscription_listItem);
        }

    amf_event_subs_sync_info_local_var = OpenAPI_amf_event_subs_sync_info_create (
        subscription_listList
    );

    return amf_event_subs_sync_info_local_var;
end:
    if (subscription_listList) {
        OpenAPI_list_for_each(subscription_listList, node) {
            OpenAPI_amf_event_subscription_info_free(node->data);
        }
        OpenAPI_list_free(subscription_listList);
        subscription_listList = NULL;
    }
    return NULL;
}

OpenAPI_amf_event_subs_sync_info_t *OpenAPI_amf_event_subs_sync_info_copy(OpenAPI_amf_event_subs_sync_info_t *dst, OpenAPI_amf_event_subs_sync_info_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_amf_event_subs_sync_info_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_amf_event_subs_sync_info_convertToJSON() failed");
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

    OpenAPI_amf_event_subs_sync_info_free(dst);
    dst = OpenAPI_amf_event_subs_sync_info_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

