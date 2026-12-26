
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "amf_event_subscription_info.h"

OpenAPI_amf_event_subscription_info_t *OpenAPI_amf_event_subscription_info_create(
    char *sub_id,
    char *notify_correlation_id,
    OpenAPI_list_t *ref_id_list,
    char *old_sub_id
)
{
    OpenAPI_amf_event_subscription_info_t *amf_event_subscription_info_local_var = ogs_malloc(sizeof(OpenAPI_amf_event_subscription_info_t));
    ogs_assert(amf_event_subscription_info_local_var);

    amf_event_subscription_info_local_var->sub_id = sub_id;
    amf_event_subscription_info_local_var->notify_correlation_id = notify_correlation_id;
    amf_event_subscription_info_local_var->ref_id_list = ref_id_list;
    amf_event_subscription_info_local_var->old_sub_id = old_sub_id;

    return amf_event_subscription_info_local_var;
}

void OpenAPI_amf_event_subscription_info_free(OpenAPI_amf_event_subscription_info_t *amf_event_subscription_info)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == amf_event_subscription_info) {
        return;
    }
    if (amf_event_subscription_info->sub_id) {
        ogs_free(amf_event_subscription_info->sub_id);
        amf_event_subscription_info->sub_id = NULL;
    }
    if (amf_event_subscription_info->notify_correlation_id) {
        ogs_free(amf_event_subscription_info->notify_correlation_id);
        amf_event_subscription_info->notify_correlation_id = NULL;
    }
    if (amf_event_subscription_info->ref_id_list) {
        OpenAPI_list_for_each(amf_event_subscription_info->ref_id_list, node) {
            ogs_free(node->data);
        }
        OpenAPI_list_free(amf_event_subscription_info->ref_id_list);
        amf_event_subscription_info->ref_id_list = NULL;
    }
    if (amf_event_subscription_info->old_sub_id) {
        ogs_free(amf_event_subscription_info->old_sub_id);
        amf_event_subscription_info->old_sub_id = NULL;
    }
    ogs_free(amf_event_subscription_info);
}

cJSON *OpenAPI_amf_event_subscription_info_convertToJSON(OpenAPI_amf_event_subscription_info_t *amf_event_subscription_info)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (amf_event_subscription_info == NULL) {
        ogs_error("OpenAPI_amf_event_subscription_info_convertToJSON() failed [AmfEventSubscriptionInfo]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (!amf_event_subscription_info->sub_id) {
        ogs_error("OpenAPI_amf_event_subscription_info_convertToJSON() failed [sub_id]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "subId", amf_event_subscription_info->sub_id) == NULL) {
        ogs_error("OpenAPI_amf_event_subscription_info_convertToJSON() failed [sub_id]");
        goto end;
    }

    if (amf_event_subscription_info->notify_correlation_id) {
    if (cJSON_AddStringToObject(item, "notifyCorrelationId", amf_event_subscription_info->notify_correlation_id) == NULL) {
        ogs_error("OpenAPI_amf_event_subscription_info_convertToJSON() failed [notify_correlation_id]");
        goto end;
    }
    }

    if (!amf_event_subscription_info->ref_id_list) {
        ogs_error("OpenAPI_amf_event_subscription_info_convertToJSON() failed [ref_id_list]");
        return NULL;
    }
    cJSON *ref_id_listList = cJSON_AddArrayToObject(item, "refIdList");
    if (ref_id_listList == NULL) {
        ogs_error("OpenAPI_amf_event_subscription_info_convertToJSON() failed [ref_id_list]");
        goto end;
    }
    OpenAPI_list_for_each(amf_event_subscription_info->ref_id_list, node) {
        if (node->data == NULL) {
            ogs_error("OpenAPI_amf_event_subscription_info_convertToJSON() failed [ref_id_list]");
            goto end;
        }
        if (cJSON_AddNumberToObject(ref_id_listList, "", *(double *)node->data) == NULL) {
            ogs_error("OpenAPI_amf_event_subscription_info_convertToJSON() failed [ref_id_list]");
            goto end;
        }
    }

    if (amf_event_subscription_info->old_sub_id) {
    if (cJSON_AddStringToObject(item, "oldSubId", amf_event_subscription_info->old_sub_id) == NULL) {
        ogs_error("OpenAPI_amf_event_subscription_info_convertToJSON() failed [old_sub_id]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_amf_event_subscription_info_t *OpenAPI_amf_event_subscription_info_parseFromJSON(cJSON *amf_event_subscription_infoJSON)
{
    OpenAPI_amf_event_subscription_info_t *amf_event_subscription_info_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *sub_id = NULL;
    cJSON *notify_correlation_id = NULL;
    cJSON *ref_id_list = NULL;
    OpenAPI_list_t *ref_id_listList = NULL;
    cJSON *old_sub_id = NULL;
    sub_id = cJSON_GetObjectItemCaseSensitive(amf_event_subscription_infoJSON, "subId");
    if (!sub_id) {
        ogs_error("OpenAPI_amf_event_subscription_info_parseFromJSON() failed [sub_id]");
        goto end;
    }
    if (!cJSON_IsString(sub_id)) {
        ogs_error("OpenAPI_amf_event_subscription_info_parseFromJSON() failed [sub_id]");
        goto end;
    }

    notify_correlation_id = cJSON_GetObjectItemCaseSensitive(amf_event_subscription_infoJSON, "notifyCorrelationId");
    if (notify_correlation_id) {
    if (!cJSON_IsString(notify_correlation_id) && !cJSON_IsNull(notify_correlation_id)) {
        ogs_error("OpenAPI_amf_event_subscription_info_parseFromJSON() failed [notify_correlation_id]");
        goto end;
    }
    }

    ref_id_list = cJSON_GetObjectItemCaseSensitive(amf_event_subscription_infoJSON, "refIdList");
    if (!ref_id_list) {
        ogs_error("OpenAPI_amf_event_subscription_info_parseFromJSON() failed [ref_id_list]");
        goto end;
    }
        cJSON *ref_id_list_local = NULL;
        if (!cJSON_IsArray(ref_id_list)) {
            ogs_error("OpenAPI_amf_event_subscription_info_parseFromJSON() failed [ref_id_list]");
            goto end;
        }

        ref_id_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(ref_id_list_local, ref_id_list) {
            double *localDouble = NULL;
            int *localInt = NULL;
            if (!cJSON_IsNumber(ref_id_list_local)) {
                ogs_error("OpenAPI_amf_event_subscription_info_parseFromJSON() failed [ref_id_list]");
                goto end;
            }
            localDouble = (double *)ogs_calloc(1, sizeof(double));
            if (!localDouble) {
                ogs_error("OpenAPI_amf_event_subscription_info_parseFromJSON() failed [ref_id_list]");
                goto end;
            }
            *localDouble = ref_id_list_local->valuedouble;
            OpenAPI_list_add(ref_id_listList, localDouble);
        }

    old_sub_id = cJSON_GetObjectItemCaseSensitive(amf_event_subscription_infoJSON, "oldSubId");
    if (old_sub_id) {
    if (!cJSON_IsString(old_sub_id) && !cJSON_IsNull(old_sub_id)) {
        ogs_error("OpenAPI_amf_event_subscription_info_parseFromJSON() failed [old_sub_id]");
        goto end;
    }
    }

    amf_event_subscription_info_local_var = OpenAPI_amf_event_subscription_info_create (
        ogs_strdup(sub_id->valuestring),
        notify_correlation_id && !cJSON_IsNull(notify_correlation_id) ? ogs_strdup(notify_correlation_id->valuestring) : NULL,
        ref_id_listList,
        old_sub_id && !cJSON_IsNull(old_sub_id) ? ogs_strdup(old_sub_id->valuestring) : NULL
    );

    return amf_event_subscription_info_local_var;
end:
    if (ref_id_listList) {
        OpenAPI_list_for_each(ref_id_listList, node) {
            ogs_free(node->data);
        }
        OpenAPI_list_free(ref_id_listList);
        ref_id_listList = NULL;
    }
    return NULL;
}

OpenAPI_amf_event_subscription_info_t *OpenAPI_amf_event_subscription_info_copy(OpenAPI_amf_event_subscription_info_t *dst, OpenAPI_amf_event_subscription_info_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_amf_event_subscription_info_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_amf_event_subscription_info_convertToJSON() failed");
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

    OpenAPI_amf_event_subscription_info_free(dst);
    dst = OpenAPI_amf_event_subscription_info_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

