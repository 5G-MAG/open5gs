
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "modify_subscription_request.h"

OpenAPI_modify_subscription_request_t *OpenAPI_modify_subscription_request_create(
    OpenAPI_list_t *amf_update_event_subscription_item_list,
    OpenAPI_list_t *amf_update_event_option_item_list
)
{
    OpenAPI_modify_subscription_request_t *modify_subscription_request_local_var = ogs_malloc(sizeof(OpenAPI_modify_subscription_request_t));
    ogs_assert(modify_subscription_request_local_var);

    modify_subscription_request_local_var->amf_update_event_subscription_item_list = amf_update_event_subscription_item_list;
    modify_subscription_request_local_var->amf_update_event_option_item_list = amf_update_event_option_item_list;

    return modify_subscription_request_local_var;
}

void OpenAPI_modify_subscription_request_free(OpenAPI_modify_subscription_request_t *modify_subscription_request)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == modify_subscription_request) {
        return;
    }
    if (modify_subscription_request->amf_update_event_subscription_item_list) {
        OpenAPI_list_for_each(modify_subscription_request->amf_update_event_subscription_item_list, node) {
            OpenAPI_amf_update_event_subscription_item_free(node->data);
        }
        OpenAPI_list_free(modify_subscription_request->amf_update_event_subscription_item_list);
        modify_subscription_request->amf_update_event_subscription_item_list = NULL;
    }
    if (modify_subscription_request->amf_update_event_option_item_list) {
        OpenAPI_list_for_each(modify_subscription_request->amf_update_event_option_item_list, node) {
            OpenAPI_amf_update_event_option_item_free(node->data);
        }
        OpenAPI_list_free(modify_subscription_request->amf_update_event_option_item_list);
        modify_subscription_request->amf_update_event_option_item_list = NULL;
    }
    ogs_free(modify_subscription_request);
}

cJSON *OpenAPI_modify_subscription_request_convertToJSON(OpenAPI_modify_subscription_request_t *modify_subscription_request)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (modify_subscription_request == NULL) {
        ogs_error("OpenAPI_modify_subscription_request_convertToJSON() failed [ModifySubscription_request]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (modify_subscription_request->amf_update_event_subscription_item_list) {
    cJSON *amf_update_event_subscription_item_listList = cJSON_AddArrayToObject(item, "AmfUpdateEventSubscriptionItemList");
    if (amf_update_event_subscription_item_listList == NULL) {
        ogs_error("OpenAPI_modify_subscription_request_convertToJSON() failed [amf_update_event_subscription_item_list]");
        goto end;
    }
    OpenAPI_list_for_each(modify_subscription_request->amf_update_event_subscription_item_list, node) {
        cJSON *itemLocal = OpenAPI_amf_update_event_subscription_item_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_modify_subscription_request_convertToJSON() failed [amf_update_event_subscription_item_list]");
            goto end;
        }
        cJSON_AddItemToArray(amf_update_event_subscription_item_listList, itemLocal);
    }
    }

    if (modify_subscription_request->amf_update_event_option_item_list) {
    cJSON *amf_update_event_option_item_listList = cJSON_AddArrayToObject(item, "AmfUpdateEventOptionItemList");
    if (amf_update_event_option_item_listList == NULL) {
        ogs_error("OpenAPI_modify_subscription_request_convertToJSON() failed [amf_update_event_option_item_list]");
        goto end;
    }
    OpenAPI_list_for_each(modify_subscription_request->amf_update_event_option_item_list, node) {
        cJSON *itemLocal = OpenAPI_amf_update_event_option_item_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_modify_subscription_request_convertToJSON() failed [amf_update_event_option_item_list]");
            goto end;
        }
        cJSON_AddItemToArray(amf_update_event_option_item_listList, itemLocal);
    }
    }

end:
    return item;
}

OpenAPI_modify_subscription_request_t *OpenAPI_modify_subscription_request_parseFromJSON(cJSON *modify_subscription_requestJSON)
{
    OpenAPI_modify_subscription_request_t *modify_subscription_request_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *amf_update_event_subscription_item_list = NULL;
    OpenAPI_list_t *amf_update_event_subscription_item_listList = NULL;
    cJSON *amf_update_event_option_item_list = NULL;
    OpenAPI_list_t *amf_update_event_option_item_listList = NULL;
    amf_update_event_subscription_item_list = cJSON_GetObjectItemCaseSensitive(modify_subscription_requestJSON, "AmfUpdateEventSubscriptionItemList");
    if (amf_update_event_subscription_item_list) {
        cJSON *amf_update_event_subscription_item_list_local = NULL;
        if (!cJSON_IsArray(amf_update_event_subscription_item_list)) {
            ogs_error("OpenAPI_modify_subscription_request_parseFromJSON() failed [amf_update_event_subscription_item_list]");
            goto end;
        }

        amf_update_event_subscription_item_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(amf_update_event_subscription_item_list_local, amf_update_event_subscription_item_list) {
            if (!cJSON_IsObject(amf_update_event_subscription_item_list_local)) {
                ogs_error("OpenAPI_modify_subscription_request_parseFromJSON() failed [amf_update_event_subscription_item_list]");
                goto end;
            }
            OpenAPI_amf_update_event_subscription_item_t *amf_update_event_subscription_item_listItem = OpenAPI_amf_update_event_subscription_item_parseFromJSON(amf_update_event_subscription_item_list_local);
            if (!amf_update_event_subscription_item_listItem) {
                ogs_error("No amf_update_event_subscription_item_listItem");
                goto end;
            }
            OpenAPI_list_add(amf_update_event_subscription_item_listList, amf_update_event_subscription_item_listItem);
        }
    }

    amf_update_event_option_item_list = cJSON_GetObjectItemCaseSensitive(modify_subscription_requestJSON, "AmfUpdateEventOptionItemList");
    if (amf_update_event_option_item_list) {
        cJSON *amf_update_event_option_item_list_local = NULL;
        if (!cJSON_IsArray(amf_update_event_option_item_list)) {
            ogs_error("OpenAPI_modify_subscription_request_parseFromJSON() failed [amf_update_event_option_item_list]");
            goto end;
        }

        amf_update_event_option_item_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(amf_update_event_option_item_list_local, amf_update_event_option_item_list) {
            if (!cJSON_IsObject(amf_update_event_option_item_list_local)) {
                ogs_error("OpenAPI_modify_subscription_request_parseFromJSON() failed [amf_update_event_option_item_list]");
                goto end;
            }
            OpenAPI_amf_update_event_option_item_t *amf_update_event_option_item_listItem = OpenAPI_amf_update_event_option_item_parseFromJSON(amf_update_event_option_item_list_local);
            if (!amf_update_event_option_item_listItem) {
                ogs_error("No amf_update_event_option_item_listItem");
                goto end;
            }
            OpenAPI_list_add(amf_update_event_option_item_listList, amf_update_event_option_item_listItem);
        }
    }

    modify_subscription_request_local_var = OpenAPI_modify_subscription_request_create (
        amf_update_event_subscription_item_list ? amf_update_event_subscription_item_listList : NULL,
        amf_update_event_option_item_list ? amf_update_event_option_item_listList : NULL
    );

    return modify_subscription_request_local_var;
end:
    if (amf_update_event_subscription_item_listList) {
        OpenAPI_list_for_each(amf_update_event_subscription_item_listList, node) {
            OpenAPI_amf_update_event_subscription_item_free(node->data);
        }
        OpenAPI_list_free(amf_update_event_subscription_item_listList);
        amf_update_event_subscription_item_listList = NULL;
    }
    if (amf_update_event_option_item_listList) {
        OpenAPI_list_for_each(amf_update_event_option_item_listList, node) {
            OpenAPI_amf_update_event_option_item_free(node->data);
        }
        OpenAPI_list_free(amf_update_event_option_item_listList);
        amf_update_event_option_item_listList = NULL;
    }
    return NULL;
}

OpenAPI_modify_subscription_request_t *OpenAPI_modify_subscription_request_copy(OpenAPI_modify_subscription_request_t *dst, OpenAPI_modify_subscription_request_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_modify_subscription_request_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_modify_subscription_request_convertToJSON() failed");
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

    OpenAPI_modify_subscription_request_free(dst);
    dst = OpenAPI_modify_subscription_request_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

